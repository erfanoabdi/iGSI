#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# igsi-boot_test.sh [igsi-boot.sh]: runs igsi-boot on a computer, with stand-ins for all it
# starts, and checks what it gives ikernel and gpuhost and what it does to /data/igsi, for
# each system. Prints the command lines. TOYBOX=PATH: a toybox to unpack with.
here=$(cd "$(dirname "$0")" && pwd)
boot=${1:-$here/igsi-boot.sh}
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
failed=0
fail() { echo "FAIL: $*"; failed=1; }

mkdir -p "$t/bin" "$t/system_ext/bin/igsi" "$t/system_ext/etc/igsi"
cp "$here"/../prebuilt/guest*.tar "$t/system_ext/etc/igsi/"
sed "s|/system_ext/|$t/system_ext/|g; s|^D=/data/igsi|D=$t/data|; s|/proc/|$t/proc/|g; s|/sys/fs|$t/sys/fs|g" \
    "$boot" >"$t/boot.sh"
# The launcher, with stand-ins for the phone's GPU nodes and the bundled drivers.
sed "1s|.*|#!/bin/sh|; s|/system_ext/|$t/system_ext/|g; s|/dev/|$t/dev/|g; s|$t/dev/null|/dev/null|g" \
    "$here/igsi-gpuhost.sh" >"$t/system_ext/bin/igsi-gpuhost"
chmod 755 "$t/system_ext/bin/igsi-gpuhost"
mkdir -p "$t/dev"
stub() { cat >"$1"; chmod 755 "$1"; }
stub "$t/bin/getprop" <<EOF
#!/bin/sh
case \$1 in persist.igsi.system) echo "\$SYSTEM" ;; persist.sys.timezone) echo Europe/Berlin ;;
persist.igsi.mode) echo "\$MODE" ;; persist.igsi.gpu_driver) echo "\$CHOICE" ;;
ro.vendor.build.fingerprint) echo "\${FP:-vendor/1}" ;; esac
EOF
stub "$t/bin/setprop" <<EOF
#!/bin/sh
echo "setprop \$*" >>"$t/props"
EOF
stub "$t/bin/inotifyd" <<EOF
#!/bin/sh
echo "inotifyd \$*" | sed "s|$t/system_ext|/system_ext|g; s|$t/data|/data/igsi|g" >>"$t/calls"
EOF
stub "$t/bin/toybox" <<EOF
#!/bin/sh
if [ -n "$TOYBOX" ]; then exec "$TOYBOX" "\$@"; fi
exec "\$@"
EOF
stub "$t/system_ext/bin/igsi-display" <<EOF
#!/bin/sh
case \$1 in --print-mode) echo 1170x2600 ;; --print-refresh) echo 120 ;;
--print-mac-panel) echo 2560x1152@480 ;; esac
EOF
# gpuhost: the drivers named in REFUSE lack something, those in CRASH end otherwise, any other
# "listens" and then ends.
stub "$t/system_ext/bin/igsi/gpuhost" <<EOF
#!/bin/sh
echo "gpuhost \$*" | sed "s|$t/system_ext|/system_ext|g; s|$t/data|/data/igsi|g" >>"$t/calls"
d=system
case \${IDROID_VULKAN_DRIVER_NAME:-} in *freedreno*) d=turnip ;; *panfrost*) d=panvk ;; esac
[ -z "\${M2V_SMALL_FLOOR:-}" ] || d=panvk-small
echo "env \$d TU=\${TU_DEBUG:-} PAN=\${PAN_I_WANT_A_BROKEN_VULKAN_DRIVER:-} LD=\${LD_LIBRARY_PATH:-}" |
    sed "s|$t/system_ext|/system_ext|g" >>"$t/calls"
case " \${REFUSE:-} " in *" \$d "*)
    echo "2026-12-25T00:00:00.000000Z reims-vgpu: newDevice: metal2vulkan-runtime refused it (GPU: the device is below the runtime's floor: it lacks VkPhysicalDeviceFeatures.shaderInt64); refused (rt-refused-no-device), the first of its kind"
    echo "gpu-host: no graphics device (status 6)"
    exit 1 ;;
esac
case " \${CRASH:-} " in *" \$d "*) echo crashed; exit 139 ;; esac
echo "gpu-host: listening on @igsi.gpu"
# STAY: a host that is still running, for the record to be made meanwhile.
[ -z "\${STAY:-}" ] || { /bin/sleep 2; echo "host ends: \$(cat "$t/data/gpu-driver" 2>/dev/null | head -n 1)" >>"$t/calls"; }
EOF
stub "$t/bin/sleep" </dev/null
for p in ikernel fwprep igsi-setup; do
    stub "$t/system_ext/bin/igsi/$p" <<EOF
#!/bin/sh
echo "$p \$*" | sed "s|$t/system_ext|/system_ext|g; s|$t/data|/data/igsi|g" >>"$t/calls"
EOF
done

stub "$t/system_ext/bin/igsi-camera" <<EOF
#!/bin/sh
echo '{}' >"\$2"
EOF
stub "$t/bin/timeout" <<EOF
#!/bin/sh
shift
exec "\$@"
EOF

stub "$t/system_ext/bin/igsi-cellular-prepare" <<EOF
#!/bin/sh
exec sh "$here/../cellular/prepare.sh" "\$@"
EOF

stub "$t/system_ext/bin/igsi-ambient-prepare" <<EOF
#!/bin/sh
PATH=$t/bin:\$PATH exec sh "$t/ambient.sh" "\$@"
EOF
sed "s|/system_ext/|$t/system_ext/|g" "$here/../ambient/prepare.sh" >"$t/ambient.sh"
cp "$here/../ambient/prebuilt/igsi-ambient" "$t/system_ext/etc/igsi/"
stub "$t/system_ext/bin/igsi-gestalt" <<EOF
#!/bin/sh
echo "igsi-gestalt \$*" | sed "s|$t/data|/data/igsi|g" >>"$t/calls"
EOF

stub "$t/system_ext/bin/igsi-usdz" <<EOF
#!/bin/sh
echo "igsi-usdz \$#" >>"$t/calls"
EOF

# As the release (one iOS at the top) leaves it.
data() {  # data DIR [WIDTH HEIGHT]
    mkdir -p "$1/root/sbin" "$1/root/usr/share/zoneinfo.default/Europe" "$1/root/private/etc" \
        "$1/root/private/var/db/timezone" "$1/disks" "$1/gpu/.cache" "$1/root/System/Library/Caches/idroid"
    for f in root/sbin/launchd root/usr/share/zoneinfo.default/Europe/Berlin disks/disk0s1 aks.key camera-capabilities.json \
        device-identity.applied display-mode root/private/var/photo gpu/.cache/shader; do
        echo kept >"$1/$f"
    done
    [ -z "$2" ] || printf 'panel_width=%s\npanel_height=%s\n' $2 $3 >"$1/root/System/Library/Caches/idroid/identity"
}
# What is the user's, or is made only once: no boot may change it.
sums() { (cd "$1" && for f in disks/disk0s1 aks.key device-identity.applied display-mode \
    root/sbin/launchd root/private/var/photo gpu/.cache/shader; do echo "$f $(cat $f)"; done); }

run() {  # run SYSTEM: both of igsi-boot's halves
    : >"$t/calls"
    for half in gpu kernel; do
        SYSTEM=$1 MODE=$MODE PATH=$t/bin:$PATH sh "$t/boot.sh" $half 2>>"$t/errors"
    done
    echo "== ${1:-iOS}"
    cat "$t/calls"
}
has() { grep -q -e "$1" "$t/calls" || fail "$2: no '$1'"; }
hasnt() { ! grep -q -e "$1" "$t/calls" || fail "$2: '$1'"; }

mkdir -p "$t/data/tmp"
data "$t/data"
for f in network-v4 network-dns network-dns.lock; do echo net >"$t/data/$f"; done
before=$(sums "$t/data")
listed=$(ls -A "$t/data")
for unknown in "" nonsense; do
    run "$unknown"
    has '^gpuhost .*--mode 1170x2598 ' iOS
    has '^ikernel --root /data/igsi/root ' iOS
    has '--phone-display 1170x2598@3 ' iOS
    has 'CA_VIBRANT_CLAMP_LIMIT=1' iOS
    has '^fwprep job -root /data/igsi/root -island-fill no -lockscreen yes -carplay$' iOS
    hasnt '--panel [0-9]\|--keyboard\|--gpu-not\|--bluetooth-hci' iOS
done
[ "$(sums "$t/data")" = "$before" ] || fail "iOS: its data changed"
# The graphics driver's record is the one new name.
[ "$(ls -A "$t/data" | grep -v '^gpu-driver$')" = "$listed" ] || fail "iOS: new names in /data/igsi: $(ls -A "$t/data")"

# init starts services with umask 077, and iOS goes by a file's mode. What a boot unpacks is for
# all to read, also where an earlier image left a directory closed.
if ! stat -c %a / >/dev/null 2>&1; then  # macOS's stat
    stub "$t/bin/stat" <<'EOF'
#!/bin/sh
exec /usr/bin/stat -f %Lp "$3"
EOF
fi
metal=$t/data/root/System/Library/Extensions/reims-graphics.bundle
chmod 700 $metal $metal/_CodeSignature
(umask 077; run "" >/dev/null)
closed=$(for f in $(tar -tf "$here/../prebuilt/guest.tar"); do
    while :; do
        [ -z "$(find "$t/data/root/$f" -prune ! -perm -004)" ] || echo "$f"
        case $f in (*/*) f=${f%/*} ;; (*) break ;; esac
    done
done | sort -u)
[ -z "$closed" ] || fail "iOS: closed to iOS's users: $closed"

while read s w h; do
    data "$t/data/$s" $w $h
    before=$(sums "$t/data") own=$(sums "$t/data/$s")
    run $s
    has "^ikernel --root /data/igsi/$s/root " $s
    has "^fwprep job -root /data/igsi/$s/root$" $s
    has "^fwprep registry -root /data/igsi/$s/root$" $s
    has '--gpu-not cameracaptured' $s
    hasnt 'phone-display\|/data/igsi/root' $s
    case $s in
    mac) has '--mode 2560x1152 ' $s; has '--panel 2560x1152@480 --touch-rotate 0 --keyboard 0 ' $s ;;
    *) has "^gpuhost .*--mode ${w}x$h " $s; hasnt '--panel [0-9]\|--keyboard' $s ;;
    esac
    case $s in
    pad) has CA_VIBRANT_CLAMP_LIMIT=1 $s ;;
    *) hasnt CA_VIBRANT_CLAMP_LIMIT $s ;;
    esac
    case $s in
    pad | mac) has '--wifi-socket' $s ;;
    *) hasnt '--wifi-socket' $s ;;
    esac
    case $s in
    tv | homeview) has '^fwprep tv-graphics ' $s ;;
    *) [ -d "$t/data/$s/root/System/Library/Extensions/reims-graphics.bundle" ] || fail "$s: no Metal bundle" ;;
    esac
    [ "$(cat "$t/data/$s/network-v4")" = net ] || fail "$s: no network-v4"
    [ "$(readlink "$t/data/volume.sock")" = $s/volume.sock ] || fail "$s: volume.sock"
    [ "$(sums "$t/data")" = "$before" ] && [ "$(sums "$t/data/$s")" = "$own" ] || fail "$s: data changed"
done <<EOF
pad 1488 2266
mac 2560 1600
watch 352 430
tv 3840 2160
homeview 1088 1088
EOF
[ ! -e "$t/data/pad/root/System/Library/VideoEncoders" ] || fail "pad: the iPhone's video encoder"
[ -e "$t/data/root/System/Library/VideoEncoders" ] || fail "iOS: no video encoder"
# Bluetooth: with a patched ikernel and a HAL, or the flag is not there.
echo '# --bluetooth-hci' >>"$t/system_ext/bin/igsi/ikernel"
run "" >/dev/null
hasnt '--bluetooth-hci' 'iOS with no Bluetooth HAL'
stub "$t/system_ext/bin/igsi-bluetooth" <<EOF
#!/bin/sh
[ "\$1" = --check ]
EOF
run pad >/dev/null
hasnt '--bluetooth-hci' pad
run "" >/dev/null
has '--bluetooth-hci /data/igsi/tmp/bluetooth.sock' iOS
# The planes as layers: the iPhone's, with a patched ikernel.
hasnt '--display-layers' 'iOS with an ikernel without layers'
echo '# --display-layers' >>"$t/system_ext/bin/igsi/ikernel"
run pad >/dev/null
hasnt '--display-layers' pad
run "" >/dev/null
has '--display-layers 4' iOS
# The keychain stays with its key, and goes without it.
keys=$t/data/root/private/var/Keychains
mkdir -p "$keys"
echo kept >"$keys/keychain-2.db"
echo kept >"$keys/keychain-2.db-wal"
run "" >/dev/null
[ -e "$keys/keychain-2.db" ] || fail "iOS: the keychain is gone"
mv "$t/data/aks.key" "$t/aks.key"
run "" >/dev/null
[ ! -e "$keys/keychain-2.db" ] && [ -e "$keys/keychain-2.db.lost" ] &&
    [ -e "$keys/keychain-2.db-wal.lost" ] || fail "iOS: a keychain without its key is left"
run "" >/dev/null
[ ! -e "$keys/keychain-2.db.lost.lost" ] || fail "iOS: a lost keychain is moved again"
mv "$t/aks.key" "$t/data/aks.key"
[ ! -L "$t/data/volume.sock" ] || fail "iOS: another system's volume.sock is left"
# Nothing in /var/jb: what an earlier image made there goes, anything else stays.
jb=$t/data/root/private/var/jb
mkdir -p "$jb/Library/LaunchDaemons"
: >"$jb/Library/LaunchDaemons/dev.igsi.ambient.plist"
run "" >/dev/null
has "^igsi-gestalt /data/igsi/root/.*MobileGestalt.plist /data/igsi/gestalt.igsi always-on action-button$" "gestalt"
has "^igsi-usdz 4$" "the Action Button page's model"
[ -x "$t/data/root/usr/libexec/igsi-ambient" ] || fail "no igsi-ambient"
[ ! -e "$jb" ] || fail "iOS: /var/jb is there"
mkdir -p "$jb/usr"
run "" >/dev/null
[ -d "$jb/usr" ] || fail "iOS: someone else's /var/jb is gone"
# The jailbreak (recovery/setup/jailbreak.go): on only where switched on and installed whole.
rm -rf "$jb"
off() {  # off WHY
    hasnt '--sileo\|--tweaks\|-packages\|inotifyd' "$1"
}
switch() { printf '%s\n' "$@" >"$t/data/jailbreak"; }
installed() { mkdir -p "$jb/Library/dpkg" "$jb/Library/LaunchDaemons"; : >"$jb/Library/dpkg/status"; }
run "" >/dev/null; off "no jailbreak"; hasnt '^igsi-setup' "no switch"
installed
run "" >/dev/null; off "installed, switched off"
[ -d "$jb/Library/LaunchDaemons" ] || fail "jailbreak off: the bootstrap's LaunchDaemons is gone"
rm -rf "$jb"; switch on
run "" >/dev/null; off "switched on, not installed"
installed
: >"$t/data/.sileo-installing"
run "" >/dev/null; off "cut short"
rm "$t/data/.sileo-installing"
note=$t/data/root/private/var/idroid
mkdir -p "$note"
: >"$note/reboot-request"
run "" >/dev/null
has '^igsi-setup -jailbreak refresh -dir /data/igsi -bin /system_ext/bin/igsi$' "jailbroken"
has '^fwprep job -root /data/igsi/root -island-fill no -lockscreen yes -carplay -packages$' "jailbroken"
has '^ikernel .*--sileo' "jailbroken"
has '^inotifyd /system_ext/bin/igsi-boot /data/igsi/root/private/var/idroid:y$' "jailbroken"
hasnt '--tweaks' "tweaks not switched on"
[ -d "$jb/Library/LaunchDaemons" ] || fail "jailbroken: LaunchDaemons is gone"
[ ! -e "$note/reboot-request" ] || fail "an old restart note is left"
switch on tweaks
run "" >/dev/null; has '^ikernel .*--sileo --tweaks' tweaks
run pad >/dev/null; off "the iPad with the iPhone's switch"
# The watcher's event: only the restart note asks for a restart.
: >"$t/props"
: >"$note/other"; PATH=$t/bin:$PATH sh "$t/boot.sh" y "$note" other
[ ! -s "$t/props" ] && [ -e "$note/other" ] || fail "another file restarts iOS"
: >"$note/reboot-request"; PATH=$t/bin:$PATH sh "$t/boot.sh" y "$note" reboot-request
grep -q '^setprop igsi.ended reboot:0:' "$t/props" && [ ! -e "$note/reboot-request" ] ||
    fail "no restart for the note"

# ---- the graphics drivers ----
# drivers NAME CHOICE: a boot's gpu half, leaving in $got the drivers started, in order.
half() { SYSTEM= MODE= CHOICE=$2 PATH=$t/bin:$PATH sh "$t/boot.sh" $1 2>>"$t/errors"; }
drivers() {
    : >"$t/calls"
    half gpu "$2"
    got=$(sed -n 's/^env \([a-z-]*\) .*/\1/p' "$t/calls" | tr '\n' ' ')
    echo "== drivers, $1: $got"
}
kernel() { : >"$t/calls"; half kernel "$1"; }
expect() { [ "$got" = "$1 " ] || fail "$2: started '$got', not '$1'"; }
recorded() { head -n 1 "$t/data/gpu-driver" 2>/dev/null; }
fresh() { rm -rf "$t/data" "$t/dev"; mkdir -p "$t/data/tmp" "$t/dev"; data "$t/data"; }
for f in libvulkan_freedreno.so libvulkan_panfrost.so; do : >"$t/system_ext/bin/igsi/$f"; done

fresh; : >"$t/dev/kgsl-3d0"
drivers "own passes" ""
expect system "own passes"
has '^gpuhost --no-frame-hint --mode 1170x2598 --display /system_ext/bin/igsi-display-relay @igsi.gpu$' "own passes"
has '^env system TU= PAN= LD=/system_ext/lib64$' "own passes"
[ "$(recorded)" = system ] || fail "own passes: record $(recorded)"

fresh; : >"$t/dev/kgsl-3d0"
export REFUSE=system
drivers "Adreno below" ""
expect "system turnip" "Adreno below"
has '^gpuhost --driver /system_ext/bin/igsi --no-frame-hint ' "Adreno below"
has '^env turnip TU=noubwc PAN= LD=/system_ext/lib64:/system_ext/bin/igsi$' "Adreno below"
[ "$(recorded)" = turnip ] || fail "Adreno below: record $(recorded)"
drivers "Adreno, next boot" ""
expect turnip "Adreno, next boot"
kernel ""
has 'RB_DISABLE_GPU=1' "Adreno, kernel"
export FP=vendor/2
drivers "Adreno, new vendor" ""
expect "system turnip" "Adreno, new vendor"
unset FP
drivers "phone's own chosen" system
expect system "phone's own chosen"
export REFUSE=

fresh; : >"$t/dev/mali0"
export REFUSE="system panvk"
drivers "small Mali" ""
expect "system panvk panvk-small" "small Mali"
has '^env panvk-small TU= PAN=1 ' "small Mali"
[ "$(recorded)" = panvk-small ] || fail "small Mali: record $(recorded)"
kernel ""
has '--refresh 60 ' "small Mali, kernel"

fresh; : >"$t/dev/mali0"
export REFUSE= CRASH=system
drivers "a crash" ""
expect system "a crash"
[ ! -e "$t/data/gpu-driver" ] || fail "a crash: recorded"
export CRASH=

fresh; : >"$t/dev/kgsl-3d0"
export REFUSE=system STAY=1
drivers "recorded while running" ""
has '^host ends: turnip$' "recorded while running"
export REFUSE= STAY=

fresh; : >"$t/dev/mali0"
drivers "PanVK chosen" panvk
expect panvk "PanVK chosen"
fresh; : >"$t/dev/mali0"
drivers "Turnip chosen on a Mali" turnip
expect system "Turnip chosen on a Mali"

fresh; : >"$t/dev/kgsl-3d0"
drivers "Turnip chosen" turnip
expect turnip "Turnip chosen"
kernel turnip
has 'RB_DISABLE_GPU=1' "Turnip chosen, kernel"

[ $failed = 0 ] && echo PASS
exit $failed
