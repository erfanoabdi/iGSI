# Settings scroll with one set of power HAL hints: "sh idroid-hints.sh NAME [idroid-power options]",
# with idroid-bench and idroid-power in /data/local/tmp. The panel link's touches are not input
# events, so idroid-power is told to act as if touched (--active). The GPU and CPU clocks it prints
# are read, never written; the GPU one is MediaTek's file and prints empty elsewhere.
B=/data/local/tmp/idroid-bench
name=$1; shift
i=0; while ! mkdir /data/local/tmp/screen.lock 2>/dev/null; do sleep 4; i=$((i+1)); [ $i -gt 150 ] && { echo "$name lock busy"; exit 1; }; done
trap '$B home >/dev/null 2>&1; rmdir /data/local/tmp/screen.lock' EXIT
trap 'exit 1' INT TERM HUP
clocks() { echo "gpu=$(cut -d' ' -f2 /sys/kernel/ged/hal/current_freqency 2>/dev/null) cpu=$(cat /sys/devices/system/cpu/cpufreq/policy*/scaling_cur_freq | tr '\n' ,)"; }
$B home >/dev/null; $B launch 0.615 0.697 >/dev/null || exit 1
[ $# -gt 0 ] && { /data/local/tmp/idroid-power "$@" --proc Preferences --active 12 2>/data/local/tmp/idroid-power.log & sleep 0.3; }
$B scroll 0.5 0.75 0.5 0.3 8 > /data/local/tmp/idroid-scroll.txt &
s=; for t in 1 2 3; do sleep 2.5; s="$s [$(clocks)]"; done
wait
echo "$name $(tr '\n' ' ' </data/local/tmp/idroid-scroll.txt) $s"
[ $# -gt 0 ] && grep -E "sessions|reports|EX_|Status" /data/local/tmp/idroid-power.log | head -4
rm -f /data/local/tmp/idroid-scroll.txt /data/local/tmp/idroid-power.log
