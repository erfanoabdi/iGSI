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
stub() { cat >"$1"; chmod 755 "$1"; }
stub "$t/bin/getprop" <<EOF
#!/bin/sh
case \$1 in persist.igsi.system) echo "\$SYSTEM" ;; persist.sys.timezone) echo Europe/Berlin ;;
persist.igsi.mode) echo "\$MODE" ;; persist.igsi.always_on) echo "\$AOD" ;;
persist.igsi.standby) echo "\$STANDBY" ;; persist.igsi.actionbutton) echo "\$BUTTON" ;; esac
EOF
stub "$t/bin/setprop" </dev/null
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
for p in ikernel gpuhost fwprep; do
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
    has '^fwprep job -root /data/igsi/root -island-fill no -lockscreen yes -packages' iOS
    hasnt '--panel [0-9]\|--keyboard\|--gpu-not\|--bluetooth-hci' iOS
done
[ "$(sums "$t/data")" = "$before" ] || fail "iOS: its data changed"
[ "$(ls -A "$t/data")" = "$listed" ] || fail "iOS: new names in /data/igsi: $(ls -A "$t/data")"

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
job=$t/data/root/private/var/jb/Library/LaunchDaemons/dev.igsi.ambient.plist
export AOD STANDBY BUTTON
while read AOD STANDBY BUTTON want gestalt; do
    [ "$want" != none ] || want=
    run "" >/dev/null
    has "^igsi-gestalt /data/igsi/root/.*MobileGestalt.plist /data/igsi/gestalt.igsi${gestalt:+ $gestalt}$" "always-on $AOD, button $BUTTON"
    has "^igsi-usdz $((BUTTON * 3 + 1))$" "the page's model, button $BUTTON"
    got=$(sed -n '/ProgramArguments/,$s/.*<string>\([a-z-]*\)<.string>$/\1/p' "$job" 2>/dev/null | tr '\n' ,)
    [ "$got" = "$want" ] || fail "always-on $AOD, standby $STANDBY: '$got'"
    [ -n "$want" ] || [ ! -e "$t/data/root/usr/libexec/igsi-ambient" ] || fail "igsi-ambient is left"
done <<EOF
1 1 1 standby,always-on, always-on action-button
1 0 0 always-on, always-on
0 1 1 standby, action-button
0 0 0 none
EOF
[ $failed = 0 ] && echo PASS
exit $failed
