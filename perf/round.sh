# One benchmark round: push idroid-bench and this to /data/local/tmp, then "sh idroid-round.sh NAME".
# It changes no tuning. 0.615 0.697 is the Settings icon on the test phone's first Home Screen page.
B=/data/local/tmp/idroid-bench
i=0; while ! mkdir /data/local/tmp/screen.lock 2>/dev/null; do sleep 3; i=$((i+1)); [ $i -gt 40 ] && { echo lock busy; exit 1; }; done
trap 'rmdir /data/local/tmp/screen.lock' EXIT
trap 'exit 1' INT TERM HUP
P=/sys/devices/system/cpu/cpufreq
echo "== $1 boot_completed=$(getprop sys.boot_completed) max=$(cat $P/policy*/scaling_max_freq | tr '\n' ,) min=$(cat $P/policy*/scaling_min_freq | tr '\n' ,) kernel_pid=$(getprop init.svc_debug_pid.idroid-kernel) load=$(cut -d' ' -f1 /proc/loadavg) $($B temp)"
$B cpu
killpref() { for p in /proc/[0-9]*; do [ "$(cat $p/comm 2>/dev/null)" = Preferences ] && kill -9 ${p#/proc/}; done; sleep 1.5; }
$B home >/dev/null; killpref
echo "cold $($B launch 0.615 0.697 | tr '\n' ' ')"
echo "set $($B scroll 0.5 0.75 0.5 0.3 8 | tr '\n' ' ')"
$B home >/dev/null
echo "warm $($B launch 0.615 0.697 | tr '\n' ' ')"
$B home >/dev/null
