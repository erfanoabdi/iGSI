#!/system/bin/sh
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

# The guest's root is prepared firmware; nothing in the image creates it yet.
while [ ! -e $D/root/sbin/launchd ]; do sleep 5; done

# What the app does to the root before every boot (GuestFiles.java): iDroid's own files of
# iOS's side, their launch daemons, the IOKit registry and the time zone.
prepare() {
    toybox tar -xf /system_ext/etc/idroid/guest.tar -C $D/root
    $B/fwprep job -root $D/root -island-fill no
    # The power key locks iOS only with its lock screen on. job turns it off (SBDontLockEver)
    # and the release's has no flag to keep it, so where that is all the file says, say false,
    # which job leaves as it is.
    p="$D/root/private/var/Managed Preferences/mobile/com.apple.springboard.plist"
    if [ "$(toybox stat -c %s "$p")" = 62 ] && grep -q SBDontLockEver "$p"; then
        printf '%s\n' '<?xml version="1.0" encoding="UTF-8"?>' \
            '<plist version="1.0"><dict><key>SBDontLockEver</key><false/></dict></plist>' >"$p"
    fi
    $B/fwprep registry -root $D/root
    zone=$(getprop persist.sys.timezone)
    if [ -n "$zone" ] && [ -f $D/root/usr/share/zoneinfo.default/$zone ]; then
        ln -sfn /var/db/timezone/zoneinfo/$zone $D/root/private/var/db/timezone/localtime
    fi
}

case $1 in
gpu)
    cd $D/gpu
    # --display: frames go to idroid-display as the GPU drew them, with no copy.
    # --no-frame-hint: Android's performance hints are system_server's, which does not run
    # here, and gpuhost would wait for them forever in its first swap.
    exec $B/gpuhost --no-frame-hint --mode $mode --display /system_ext/bin/idroid-display-relay \
        @idroid.gpu >$LOG/gpu.log 2>&1
    ;;
kernel)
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
    exec $B/ikernel --root $D/root --panel-port 27042 --audio-socket $LOG/audio.sock \
        --battery-socket $LOG/battery.sock \
        --wifi-socket $LOG/wifi.sock \
        --gpu @idroid.gpu $env_args --refresh 60 --phone-display $mode@3 \
        /sbin/launchd >$LOG/ikernel.log 2>&1
    ;;
esac
