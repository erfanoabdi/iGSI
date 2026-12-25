#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Derived from iDroid (https://github.com/tiann/idroid); changed 2026-12.
# igsi-boot gpu|kernel: runs one of iDroid's two processes, as init.igsi.rc starts it.
# igsi-boot y DIR NAME: what its own watcher of the guest's restart note runs.
# toybox inotifyd's (below): a file moved into $2, named $3. Nothing else here is for it.
if [ "$1" = y ]; then
    [ "$3" != reboot-request ] || { rm -f "$2/$3" && setprop igsi.ended "reboot:0:$$"; }
    exit
fi
D=/data/igsi
B=/system_ext/bin/igsi
LOG=$D/tmp
# The system to run (iGSI Recovery, recovery/ui/systems.h): the iPhone's iOS lies in $D
# itself, another in a directory of its own in it, as in the app's files.
S=$(getprop persist.igsi.system)
case $S in
pad | mac | watch | tv | homeview) H=$D/$S ;;
*) S= H=$D ;;
esac
export HOME=$H/gpu XDG_CACHE_HOME=$H/gpu/.cache TMPDIR=$D/tmp
export LD_LIBRARY_PATH=/system_ext/lib64
# 1170 wide is the iPhone 14's panel; the height follows the screen's aspect.
mode=$(getprop persist.igsi.mode)
mode=${mode:-$(/system_ext/bin/igsi-display --print-mode)}
mode=${mode:-1170x2532}
# ikernel takes a height for 1170 only as a multiple of 6 from 2532 to 2928.
if [ "${mode%x*}" = 1170 ]; then
    h=$(((${mode#*x} + 3) / 6 * 6))
    [ $h -lt 2532 ] && h=2532
    [ $h -gt 2928 ] && h=2928
    mode=1170x$h
fi

# iOS's beat: the panel's own rate. A phone's 120 Hz panel drawn at ikernel's default of 60
# halves the frame rate.
hz=$(/system_ext/bin/igsi-display --print-refresh)

# The guest's root is prepared firmware; nothing in the image creates it yet.
while [ ! -e $H/root/sbin/launchd ]; do sleep 5; done

# The other systems' pictures (Gpu.java): a Mac's panel takes the screen's shape lying down,
# the rest have the panel their firmware was installed with. So has a watch here: the app
# leaves its frames an iPhone's size and squeezes them into the watch's shape itself.
identity() { sed -n "s/^$1=//p" $H/root/System/Library/Caches/idroid/identity; }
case $S in
"") gpu_mode="--mode $mode" ;;
mac)
    panel=$(/system_ext/bin/igsi-display --print-mac-panel)
    panel=${panel:-1920x1080@160}
    gpu_mode="--mode ${panel%@*}"
    ;;
*)
    w=$(identity panel_width)
    h=$(identity panel_height)
    gpu_mode=${w:+${h:+--mode ${w}x$h}}
    ;;
esac

# iOS's capture profile made of the phone's lenses, and iDroid's provider (camera/). Where
# Android's camera service gives none this time, the last boot's lenses are used.
camera() {
    lenses=$H/camera-capabilities.json
    # The first boot has no earlier lenses: give a slow camera HAL some more time.
    for i in 1 2 3 4 5; do
        timeout 20 /system_ext/bin/igsi-camera --capabilities $lenses && break
        [ ! -s $lenses ] || break
        sleep 1
    done
    [ -s $lenses ] || return 0
    $B/fwprep camera $H/root /system_ext/etc/igsi/ISP.mediacapture $lenses -microphone
}

# The jailbreak (iGSI Recovery; recovery/setup/jailbreak.go): iDroid's rootless bootstrap and
# Sileo in /var/jb, the iPhone's alone. It is on where the switch is and the bootstrap is whole.
bootstrap() {
    jb=$H/root/private/var/jb
    [ -f $jb/Library/dpkg/status ] || [ -f $jb/.installed_dopamine ]
}
switch() { grep -qx $1 $H/jailbreak 2>/dev/null; }
jailbroken() { [ -z "$S" ] && switch on && [ ! -e $H/.sileo-installing ] && bootstrap; }

# iDroid's files into a root: unpack TAR DIR [tar's options]. An image before this one left the
# directories it made for them to root alone, and tar leaves a directory's mode as it is.
unpack() {
    tar=$1 to=$2
    shift 2
    toybox tar -xf $tar "$@" -C $to
    toybox tar -tf $tar | sed -n 's|/[^/]*$||p' | sort -u | while read -r d; do
        while :; do
            [ "$(stat -c %a "$to/$d" 2>/dev/null)" != 700 ] || chmod 755 "$to/$d"
            case $d in */*) d=${d%/*} ;; *) break ;; esac
        done
    done
}

# What the app does to the root before every boot (GuestFiles.java): iDroid's own files of
# iOS's side, their launch daemons, the IOKit registry and the time zone.
prepare() {
    # init starts services with umask 077, and iOS goes by a file's mode: what is made here is
    # for all its users to read, or they find no Metal driver and draw on the CPU.
    mask=$(umask)
    umask 022
    etc=/system_ext/etc/igsi
    case $S in
    "")
        unpack $etc/guest.tar $H/root
        # The last boot's: iOS writes it anew once its Home Screen is up (igsi-haptics).
        rm -f $H/root/private/var/idroid/home-ready
        # iGSI itself puts nothing in /var/jb: apps take it for a jailbreak. What earlier
        # images made there goes, with the directories if nothing else is in them.
        jb=$H/root/private/var/jb
        rm -f $jb/Library/LaunchDaemons/dev.igsi.commcenter.plist \
            $jb/Library/LaunchDaemons/dev.igsi.ambient.plist
        bootstrap || rmdir $jb/Library/LaunchDaemons $jb/Library $jb 2>/dev/null
        # The SIM cards in the status bar, where turned on (cellular/).
        /system_ext/bin/igsi-cellular-prepare $H/root
        # StandBy and the Always-On display (ambient/).
        /system_ext/bin/igsi-ambient-prepare job $H
        # iDroid's runtime for the jailbreak, anew at every boot (after guest.tar, which has
        # the commands it copies). A failure is logged, and iOS starts all the same.
        [ ! -f $H/jailbreak ] || $B/igsi-setup -jailbreak refresh -dir $H -bin $B
        # -lockscreen yes: the power key locks iOS only with its lock screen on. -packages:
        # the launch daemons of the bootstrap's packages, taken out again without it.
        packages=
        ! jailbroken || packages=-packages
        # -carplay: the iPhone's CarPlay daemons, which iOS starts for a head unit. Should that
        # fail, the rest of the job's work must still be done (GuestFiles.java).
        $B/fwprep job -root $H/root -island-fill no -lockscreen yes -carplay $packages ||
            $B/fwprep job -root $H/root -island-fill no -lockscreen yes $packages
        ;;
    pad)
        # The video encoders' cache patch is the phone's alone (GuestFiles.java).
        unpack $etc/guest.tar $H/root --exclude '*.videoencoder'
        $B/fwprep job -root $H/root
        ;;
    mac)
        unpack $etc/guest-mac.tar $H/root
        echo $panel >$H/mac-panel  # fwprep job writes macOS's display override from it
        $B/fwprep job -root $H/root
        ;;
    watch)
        unpack $etc/guest-watch.tar $H/root
        $B/fwprep job -root $H/root
        ;;
    tv | homeview)
        # Or an interrupted boot's count sends it into hardware recovery.
        rm -f $H/root/private/var/mobile/Library/Caches/com.apple.PreBoard/BootCount
        # tvOS's Metal client is made of the watch's (Gpu.java, installTvBundle).
        mkdir -p $H/gpu/watch
        unpack $etc/guest-watch.tar $H/gpu/watch
        bundle=System/Library/Extensions/reims-graphics.bundle
        $B/fwprep tv-graphics $H/gpu/watch/$bundle $H/root/$bundle
        $B/fwprep job -root $H/root
        ;;
    esac
    $B/fwprep registry -root $H/root
    # The Always-On display and the Action button. After the registry, which can drop the cache
    # this changes.
    [ -n "$S" ] || /system_ext/bin/igsi-ambient-prepare gestalt $H
    # After the registry, which it adds the cameras to (GuestFiles.java, camera).
    case $S in "" | pad) camera ;; esac
    zone=$(getprop persist.sys.timezone)
    if [ -n "$zone" ] && [ -f $H/root/usr/share/zoneinfo.default/$zone ]; then
        ln -sfn /var/db/timezone/zoneinfo/$zone $H/root/private/var/db/timezone/localtime
        # macOS's menu bar reads a second link.
        [ "$S" != mac ] || ln -sfn /var/db/timezone/zoneinfo/$zone $H/root/private/etc/localtime
    fi
    umask $mask
}

# gpuhost keeps what iOS asks it to compile in precompile/ and, when its libraries or the
# vendor's build change, makes it all again while idle instead of at each screen's first
# open. As the app does (Gpu.java, updateCaches), the old compiled shaders go then.
gpu_cache() {
    export REIMS_VGPU_PRECOMPILE=$H/gpu/precompile
    mkdir -p $REIMS_VGPU_PRECOMPILE
    key="$(getprop ro.vendor.build.fingerprint) $(cat $B/gpuhost \
        /system_ext/lib64/libreims_vgpu.so /system_ext/lib64/libreims_vgpu_compile.so | cksum)"
    # Another driver than the phone's own has its own shaders.
    [ "$1" = system ] || key="$key $1"
    old=$(cat $H/gpu/.igsi-cache-key 2>/dev/null)
    [ "$key" != "$old" ] || return 0
    if [ -n "$old" ]; then
        rt=$H/gpu/.cache/reims-vgpu-rt
        # The same vendor build: the driver's own caches (pipelines-*) stay usable.
        if [ "${old%% *}" = "${key%% *}" ]; then
            [ ! -d $rt ] || find $rt -mindepth 1 -maxdepth 1 ! -name 'pipelines-*' -exec rm -rf {} +
        else
            rm -rf $rt
        fi
        rm -rf $H/gpu/.cache/mesa
        touch $REIMS_VGPU_PRECOMPILE/force
    fi
    echo "$key" >$H/gpu/.igsi-cache-key
}

# The graphics driver (igsi-gpuhost): persist.igsi.gpu_driver is Recovery's choice (unset:
# automatic). $D/gpu-driver names the one that last came up, on which vendor build.
record=$D/gpu-driver
recorded() {  # the recorded driver, where it is this vendor build's and the choice allows it
    [ -f $record ] || return 1
    { read -r d && read -r fp; } <$record || return 1
    [ "$fp" = "$(getprop ro.vendor.build.fingerprint)" ] || return 1
    case " $(/system_ext/bin/igsi-gpuhost --attempts "$(getprop persist.igsi.gpu_driver)") " in
    *" $d "*) echo $d ;;
    *) return 1 ;;
    esac
}
remember() {
    printf '%s\n%s\n' $1 "$(getprop ro.vendor.build.fingerprint)" >$record.new &&
        mv -f $record.new $record
}

# The logs of the three runs before are kept: FILE.1 is the last one's.
keep() {
    for f in 2.3 1.2; do [ -e $1.${f%.*} ] && mv -f $1.${f%.*} $1.${f#*.}; done
    [ -e $1 ] && mv -f $1 $1.1
}

# The program ended by itself (a stop kills this shell with it). Ends what it left in the
# service's cgroup, which init does not do for a oneshot, and has init decide (igsi-watch).
ended() {
    cg=$(sed -n 's/^0:://p' /proc/$$/cgroup)
    case $cg in
    */pid_*) for p in $(cat /sys/fs/cgroup$cg/cgroup.procs); do
            [ $p = $$ ] || kill -9 $p 2>/dev/null
        done ;;
    esac
    setprop igsi.ended "$1:$2:$$"
}

case $1 in
gpu)
    mkdir -p $H/gpu
    cd $H/gpu
    rm -f $LOG/gpu-attempts.log
    # --display: frames go to igsi-display as the GPU drew them, with no copy.
    # --no-frame-hint: Android's performance hints are system_server's, which does not run
    # here, and gpuhost would wait for them forever in its first swap.
    keep $LOG/gpu.log
    # Frames straight to igsi-display, without the relay: only a gpuhost with
    # patches/idroid/gpu-direct-display.patch knows "root", any other goes on using the relay.
    export IDROID_DISPLAY_DIRECT=root
    # The recorded driver, or else each in turn, the phone's own first: the next only where
    # gpuhost ends saying that the driver lacks what iOS needs.
    drivers=$(recorded) ||
        drivers=$(/system_ext/bin/igsi-gpuhost --attempts "$(getprop persist.igsi.gpu_driver)")
    for d in $drivers; do
        gpu_cache $d
        /system_ext/bin/igsi-gpuhost $d --no-frame-hint $gpu_mode \
            --display /system_ext/bin/igsi-display-relay @igsi.gpu >$LOG/gpu.log 2>&1 &
        host=$!
        # Recorded once it listens, which a driver it refuses never does.
        if [ "$(recorded)" != $d ]; then
            while kill -0 $host 2>/dev/null; do
                if grep -q 'gpu-host: listening on ' $LOG/gpu.log; then
                    remember $d
                    break
                fi
                sleep 1
            done
        fi
        wait $host
        status=$?
        if grep -q 'gpu-host: listening on ' $LOG/gpu.log; then
            # It may have ended before the loop above saw it.
            [ "$(recorded)" = $d ] || remember $d
            break
        fi
        grep -q "below the runtime.*floor" $LOG/gpu.log || break
        # A record that no longer holds: all of them again, on the next start.
        rm -f $record
        echo "the driver $d cannot draw for iOS" >>$LOG/gpu-attempts.log
    done
    ended gpu $status
    ;;
kernel)
    keep $LOG/prepare.log
    keep $LOG/ikernel.log
    rm -f $H/ikernel.reboot  # an end that was never read (igsi-watch)
    # What iDroid's app forgets at each start: the last boot's notes to it.
    rm -f $H/root/private/var/idroid/reboot-request $H/root/private/var/idroid/safe-mode.txt
    prepare >$LOG/prepare.log 2>&1
    # What the network's and the volume's ends put in $D is looked for beside the root.
    if [ -n "$S" ]; then
        for f in network-v4 network-dns network-dns.lock; do ln -sfn ../$f $H/$f; done
        ln -sfn $S/volume.sock $D/volume.sock
    elif [ -L $D/volume.sock ]; then
        rm -f $D/volume.sock  # ikernel replaces a stale socket, not a link
    fi
    # The graphics driver, as the gpu half found it: its record, or else (the first start since
    # it changed) wait a while for it.
    driver=$(recorded)
    if [ -z "$driver" ]; then
        for i in $(seq 40); do
            sleep 1
            driver=$(recorded) && break
        done
    fi
    # The app's flags for an iPhone (Gpu.java, addRenderingEnvironment). RenderBox draws on the
    # GPU with the phone's own driver alone, and small Malis are kept to 60 Hz.
    rb=0
    case $driver in "" | system) ;; *) rb=1 ;; esac
    [ "$driver" != panvk-small ] || [ "${hz:-60}" -le 60 ] || hz=60
    env_args=
    case $S in
    "" | pad) first="CA_DISABLE_PRECOMPILED_PIPELINES=1 CA_DISABLE_COMPRESSED_CG_IMAGES=1 CA_VIBRANT_CLAMP_LIMIT=1" ;;
    mac) first= ;;
    *) first="CA_DISABLE_PRECOMPILED_PIPELINES=1 CA_DISABLE_COMPRESSED_CG_IMAGES=1" ;;
    esac
    for e in $first RB_DISABLE_GPU=$rb CA_DISABLE_COMPUTE_BLUR=1 \
        CA_DISABLE_BACKDROP_COMPUTE=1 CA_DISABLE_COMPUTE_COPY_BASE_MIP=1 \
        CA_DISABLE_COMPUTE_DOWNSAMPLE_BLUR=1; do
        env_args="$env_args --system-env $e"
    done
    # The camera's end (camera/) listens in $D; ikernel looks beside the root.
    [ -z "$S" ] || ln -sfn ../camera.sock $H/camera.sock
    cd $D
    # The panel link reads and drives the screen: a socket only ikernel's user gets through
    # (kernel/hostlink.h). persist.igsi.panel_tcp=1 opens TCP 127.0.0.1:27042 as well (and
    # the speaker on 27043) to any program on the phone: for tools/panel.py, development only.
    port=0
    [ "$(getprop persist.igsi.panel_tcp)" = 1 ] && port=27042
    # Kernel.java: only the iPhone is told a display; a Mac gets its panel, the Wi-Fi state
    # goes to iOS and macOS. The Mac's keyboard is igsi-display's (display/host.cpp).
    args=
    case $S in
    "") args="--wifi-socket $LOG/wifi.sock --phone-display $mode@3" ;;
    pad) args="--wifi-socket $LOG/wifi.sock" ;;
    mac)
        args="--wifi-socket $LOG/wifi.sock --panel $panel --touch-rotate 0"
        # igsi-display types the login password on it.
        args="$args --keyboard 0 4617 1 65289 00000000-0000-4000-8000-696753490001 iGSI"
        ;;
    esac
    # Bluetooth (bluetooth/): only an ikernel built with patches/idroid takes a real
    # controller, and only the iPhone's iOS gets one. Not without a HAL for it: iOS's bluetoothd
    # is then restarted forever, where without the flag it stays idle.
    if [ -z "$S" ] &&
        grep -qF -e --bluetooth-hci $B/ikernel &&
        timeout 5 /system_ext/bin/igsi-bluetooth --check; then
        args="$args --bluetooth-hci $LOG/bluetooth.sock"
    fi
    # The flashlight (torch/), for the iPhone and the iPad.
    case $S in "" | pad) args="$args --torch-socket $LOG/torch.sock" ;; esac
    # iOS's video decoding on the phone's codecs (igsi-codecs): the iPhone's VideoToolbox only.
    [ -n "$S" ] ||
        args="$args --avc-decoder --hevc-decoder"
    # As the app does where no camera is set up; the iPhone's is left as it was.
    [ -z "$S" ] || [ -f $H/root/System/Library/MediaCapture/ISP.mediacapture ] ||
        args="$args --gpu-not cameracaptured"
    # igsi-location learns whether iOS wants fixes, from an ikernel with that patch.
    case $S in
    "" | pad) grep -q -e --location-wanted-socket $B/ikernel &&
        args="$args --location-wanted-socket $LOG/location.sock" ;;
    esac
    # A passcode on the phone's secure hardware (security/), for the iPhone, where the phone can
    # keep one. Never start on a set one (an aks.key of 160 bytes) without igsi-keys: iOS's
    # keychain stays shut, and iOS could delete what it cannot open.
    if [ -z "$S" ]; then
        locked=
        [ "$(stat -c %s $H/aks.key 2>/dev/null)" != 160 ] || locked=yes
        if ! grep -qF -e --passcode-socket $B/ikernel; then
            if [ -n "$locked" ]; then
                echo "this ikernel cannot open the passcode's aks.key" >$LOG/ikernel.log
                ended kernel 1
                exit 1
            fi
        elif [ -n "$locked" ] || timeout 10 /system_ext/bin/igsi-keys --check; then
            setprop igsi.keys 1
            args="$args --passcode-socket /dev/socket/igsi-keys"
        fi
    fi
    # ikernel makes a new aks.key where there is none, as after iOS's files were restored without
    # it, and nothing in the keychain opens with that: bluetoothd then ends at every start. Such
    # a keychain is of no use; iOS makes a new one.
    if [ ! -e $H/aks.key ]; then
        for f in $H/root/private/var/Keychains/keychain-2.db*; do
            case $f in *.lost) ;; *) [ ! -e $f ] || mv -f $f $f.lost ;; esac
        done
    fi
    # iOS's planes as layers of SurfaceFlinger's, for the display hardware to put together: the
    # iPhone's, with an ikernel built with patches/idroid/display-layers.patch.
    [ -n "$S" ] || ! grep -qF -e --display-layers $B/ikernel || args="$args --display-layers 4"
    if jailbroken; then
        args="$args --sileo"
        ! switch tweaks || args="$args --tweaks"
        # A package's Restart (ldrestart, reboot): idroid-installd leaves a note, which the
        # app watches for. This watcher ends with the service.
        mkdir -p $H/root/private/var/idroid
        toybox inotifyd /system_ext/bin/igsi-boot $H/root/private/var/idroid:y &
    fi
    # More ikernel options, an argument a line, as the app's ikernel.args: for measurements.
    set --
    if [ -f $H/ikernel.args ]; then
        while IFS= read -r arg || [ -n "$arg" ]; do
            [ -z "$arg" ] || set -- "$@" "$arg"
        done <$H/ikernel.args
    fi
    $B/ikernel --root $H/root --panel-socket $LOG/panel.sock --panel-port $port --audio-socket $LOG/audio.sock \
        --battery-socket $LOG/battery.sock \
        --gpu @igsi.gpu $env_args --refresh ${hz:-60} $args "$@" \
        /sbin/launchd >$LOG/ikernel.log 2>&1
    ended kernel $?
    ;;
esac
