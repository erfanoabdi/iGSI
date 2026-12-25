#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# What init.igsi.rc runs, as root, to look after iOS:
#   igsi-watch ended gpu|kernel:STATUS:PID   that process of igsi-boot's ended by itself
#   igsi-watch ended reboot:0:PID            a package in iOS asked for a restart (jailbreak)
#   igsi-watch healthy                       something is on the screen: is it still there
#                                              in a minute? Then this boot slot works.
# Restart counts are in /dev: root's own, and gone with the boot.
RUN=/dev/igsi-watch
mkdir -p $RUN
say() { log -t igsi-watch "$*"; }

healthy() {
    pids() { echo "$(getprop init.svc_debug_pid.igsi-gpu):$(getprop init.svc_debug_pid.igsi-kernel)"; }
    before=$(pids)
    sleep 60
    # Recovery's screens still up (a long setup), or iOS drew and neither process has ended.
    if [ "$(getprop init.svc.igsi-recovery)" != running ]; then
        [ "$(getprop init.svc.igsi-gpu)" = running ] &&
            [ "$(getprop init.svc.igsi-kernel)" = running ] && [ "$(pids)" = "$before" ] || return
    fi
    /system/bin/bootctl mark-boot-successful && say "boot marked successful"
}

ended() {
    what=${1%%:*}
    status=${1#*:}
    status=${status%%:*}
    # Shutting down: the services end because they are told to.
    [ -z "$(getprop sys.powerctl)" ] || return
    # One at a time: the other process often ends because this one did.
    mkdir $RUN/lock 2>/dev/null || return
    trap 'rmdir $RUN/lock' EXIT
    say "$what ended, status $status"
    # ikernel keeps its GPU host for the whole boot: the two start again together.
    stop igsi-kernel
    stop igsi-gpu

    # Asked for: not a failure to count, and no wait.
    if [ $what = reboot ]; then
        rmdir $RUN/lock
        trap - EXIT
        start igsi-gpu
        start igsi-kernel
        # As below: a restart within the first minute must not leave the boot unmarked.
        [ -n "$(getprop igsi.boot.ok)" ] && healthy
        return
    fi

    # iOS's own Shut Down and Restart (kernel/bsd_misc.cpp): 'H', 'R' and a marker.
    if [ $what = kernel ]; then
        marker=/data/igsi/$(getprop persist.igsi.system)/ikernel.reboot
        how=$(head -c 7 $marker 2>/dev/null)
        rm -f $marker
        case "$status $how" in
        "72 "* | *" halt"*)
            say "iOS shut down"
            setprop sys.powerctl shutdown,userrequested
            return
            ;;
        esac
    fi

    # Three restarts in ten minutes, then iGSI Recovery: its "Start iOS" tries again.
    now=$(cut -d. -f1 /proc/uptime)
    recent=
    n=1
    for t in $(cat $RUN/restarts 2>/dev/null); do
        [ $((now - t)) -lt 600 ] && recent="$recent $t" && n=$((n + 1))
    done
    if [ $n -gt 3 ]; then
        say "keeps ending: giving up, logs are in /data/igsi/tmp"
        rm -f $RUN/restarts
        setprop igsi.recovery.show 1
        # It reads which system runs once, and Recovery may change that. First it turns the
        # panel on again, once ikernel is gone.
        sleep 1
        stop igsi-display
        start igsi-recovery
        return
    fi
    echo $recent $now >$RUN/restarts
    sleep $((n * n * 3))
    [ -z "$(getprop sys.powerctl)" ] || return
    # Unlocked before the start: either may end at once, and is then to be heard.
    rmdir $RUN/lock
    trap - EXIT
    start igsi-gpu
    start igsi-kernel
    # If the first start never got its minute, this one may.
    [ -n "$(getprop igsi.boot.ok)" ] && healthy
}

case $1 in
ended) ended "$2" ;;
healthy) healthy ;;
esac
