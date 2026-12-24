#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Tries a daemon group on a running phone, without building or flashing. A reboot undoes it.
#   live.sh SERIAL stop|start GROUP      live.sh SERIAL status
# Groups and services are init.idroid-slim.rc's. Needs adb as root (eng).
rc=$(dirname "$0")/init.idroid-slim.rc
serial=$1
cmd=$2
services() { # group, or every group if empty
    awk -v g="$1" '/^on /{on = $0 ~ "^on property:persist\\.idroid\\.slim\\." (g == "" ? "[a-z]+" : g) "=1$"}
        on && $1 == "stop" {print $2}' "$rc"
}
case $cmd in
stop | start)
    list=$(services "${3:?group}")
    [ -n "$list" ] || { echo "no group $3" >&2; exit 1; }
    for s in $list; do
        adb -s "$serial" shell "$cmd $s"
    done
    ;;
status) ;;
*) echo "usage: live.sh SERIAL stop|start GROUP | SERIAL status" >&2; exit 1 ;;
esac
for s in $(services ''); do
    echo "$s $(adb -s "$serial" shell "getprop init.svc.$s" </dev/null)"
done
adb -s "$serial" shell 'ps -A -o RSS,NAME | sort -rn | head -40; grep -E "MemAvail|SwapFree" /proc/meminfo'
