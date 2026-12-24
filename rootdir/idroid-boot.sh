#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Derived from iDroid (https://github.com/tiann/idroid); changed 2026-12.
# idroid-boot gpu|kernel: runs one of iDroid's two processes, as init.idroid.rc starts it.
D=/data/idroid
B=/system_ext/bin/idroid
LOG=$D/tmp
export HOME=$D/gpu XDG_CACHE_HOME=$D/gpu/.cache TMPDIR=$D/tmp
export LD_LIBRARY_PATH=/system_ext/lib64
# 1170 wide is the iPhone 14's panel; the height follows the screen's aspect.
mode=$(getprop persist.idroid.mode)
mode=${mode:-$(/system_ext/bin/idroid-display --print-mode)}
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
hz=$(/system_ext/bin/idroid-display --print-refresh)

# The guest's root is prepared firmware; nothing in the image creates it yet.
while [ ! -e $D/root/sbin/launchd ]; do sleep 5; done

# What the app does to the root before every boot (GuestFiles.java): iDroid's own files of
# iOS's side, their launch daemons, the IOKit registry and the time zone.
prepare() {
    toybox tar -xf /system_ext/etc/idroid/guest.tar -C $D/root
    # -lockscreen yes: the power key locks iOS only with its lock screen on.
    $B/fwprep job -root $D/root -island-fill no -lockscreen yes
    $B/fwprep registry -root $D/root
    zone=$(getprop persist.sys.timezone)
    if [ -n "$zone" ] && [ -f $D/root/usr/share/zoneinfo.default/$zone ]; then
        ln -sfn /var/db/timezone/zoneinfo/$zone $D/root/private/var/db/timezone/localtime
    fi
}

# The logs of the three runs before are kept: FILE.1 is the last one's.
keep() {
    for f in 2.3 1.2; do [ -e $1.${f%.*} ] && mv -f $1.${f%.*} $1.${f#*.}; done
    [ -e $1 ] && mv -f $1 $1.1
}

# The program ended by itself (a stop kills this shell with it). Ends what it left in the
# service's cgroup, which init does not do for a oneshot, and has init decide (idroid-watch).
ended() {
    cg=$(sed -n 's/^0:://p' /proc/$$/cgroup)
    case $cg in
    */pid_*) for p in $(cat /sys/fs/cgroup$cg/cgroup.procs); do
            [ $p = $$ ] || kill -9 $p 2>/dev/null
        done ;;
    esac
    setprop idroid.ended "$1:$2:$$"
}

case $1 in
gpu)
    cd $D/gpu
    # --display: frames go to idroid-display as the GPU drew them, with no copy.
    # --no-frame-hint: Android's performance hints are system_server's, which does not run
    # here, and gpuhost would wait for them forever in its first swap.
    keep $LOG/gpu.log
    $B/gpuhost --no-frame-hint --mode $mode --display /system_ext/bin/idroid-display-relay \
        @idroid.gpu >$LOG/gpu.log 2>&1
    ended gpu $?
    ;;
kernel)
    keep $LOG/prepare.log
    keep $LOG/ikernel.log
    rm -f $D/ikernel.reboot  # an end that was never read (idroid-watch)
    prepare >$LOG/prepare.log 2>&1
    # The app's flags for an iPhone on the phone's own Vulkan driver (Gpu.java,
    # addRenderingEnvironment). A driver below metal2vulkan's floor is not handled.
    env_args=
    for e in CA_DISABLE_PRECOMPILED_PIPELINES=1 CA_DISABLE_COMPRESSED_CG_IMAGES=1 \
        CA_VIBRANT_CLAMP_LIMIT=1 RB_DISABLE_GPU=0 CA_DISABLE_COMPUTE_BLUR=1 \
        CA_DISABLE_BACKDROP_COMPUTE=1 CA_DISABLE_COMPUTE_COPY_BASE_MIP=1 \
        CA_DISABLE_COMPUTE_DOWNSAMPLE_BLUR=1; do
        env_args="$env_args --system-env $e"
    done
    cd $D
    # The panel link reads and drives the screen: a socket only ikernel's user gets through
    # (kernel/hostlink.h). persist.idroid.panel_tcp=1 opens TCP 127.0.0.1:27042 as well (and
    # the speaker on 27043) to any program on the phone: for tools/panel.py, development only.
    port=0
    [ "$(getprop persist.idroid.panel_tcp)" = 1 ] && port=27042
    $B/ikernel --root $D/root --panel-socket $LOG/panel.sock --panel-port $port --audio-socket $LOG/audio.sock \
        --battery-socket $LOG/battery.sock \
        --wifi-socket $LOG/wifi.sock \
        --gpu @idroid.gpu $env_args --refresh ${hz:-60} --phone-display $mode@3 \
        /sbin/launchd >$LOG/ikernel.log 2>&1
    ended kernel $?
    ;;
esac
