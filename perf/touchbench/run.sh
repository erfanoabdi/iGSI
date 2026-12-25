#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# "sh run.sh [gpumax]" on the phone, from the Home Screen's first page, unlocked: app launch and close,
# Settings scrolled, Home Screen pages. 0.61 0.705 is the Settings icon on the test phone.
B=/data/local/tmp/igsi-touchbench
i=0; while ! mkdir /data/local/tmp/screen.lock 2>/dev/null; do sleep 3; i=$((i+1)); [ $i -gt 100 ] && { echo "lock busy" >&2; exit 1; }; done
trap 'rmdir /data/local/tmp/screen.lock' EXIT
trap 'exit 1' INT TERM HUP
# Diagnosis only (MediaTek): holds the GPU at its fastest clock for this run.
if [ "$1" = gpumax ]; then
  G=/proc/gpufreqv2/fix_target_opp_index
  echo 0 >$G
  trap 'echo -1 >$G; rmdir /data/local/tmp/screen.lock' EXIT
fi
home=swipe:0.5,0.998,0.5,0.6,150
up=swipe:0.5,0.75,0.5,0.3,250; down=swipe:0.5,0.35,0.5,0.8,250
left=swipe:0.85,0.5,0.15,0.5,250; right=swipe:0.15,0.5,0.85,0.5,250
s=sleep:1500
$B $home $s $home $s \
  mark:launch tap:0.61,0.705 sleep:2500 \
  mark:scroll $up $s $up $s $down $s $up $s $down $s $down $s \
  mark:close $home sleep:2000 \
  mark:launch tap:0.61,0.705 sleep:2000 mark:close $home sleep:2000 \
  mark:launch tap:0.61,0.705 sleep:2000 mark:close $home sleep:2000 \
  mark:pages $left $s $right $s $left $s $right $s $left $s $right $s
