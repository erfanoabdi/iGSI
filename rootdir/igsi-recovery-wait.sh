#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Starts igsi-recovery once the phone has a touchscreen. Recovery looks for input devices only as
# it starts, in post-fs-data; Pixels load their touch driver later, from early-boot (insmod.sh).
# Without a touchscreen it starts all the same, after LIMIT tenths of a second.
LIST=${IGSI_INPUT_LIST:-/proc/bus/input/devices}
NODES=${IGSI_INPUT_NODES:-/dev/input}
RECOVERY=${IGSI_RECOVERY:-/system_ext/bin/igsi-recovery}
LIMIT=${IGSI_WAIT_LIMIT:-200}

# A device with INPUT_PROP_DIRECT (bit 1) and ABS_MT_POSITION_X (bit 53: bit 1 of the 14th hex
# digit from the right), whose node ueventd has made.
touchscreen() {
    node= direct=
    while read -r kind rest; do
        case "$kind $rest" in
            "I: "*) node= direct= ;;
            "H: Handlers="*)
                for h in ${rest#Handlers=}; do
                    case $h in event*) node=$h ;; esac
                done ;;
            "B: PROP="*[2367abef]) direct=1 ;;
            "B: ABS="*[2367abef]?????????????)
                # The 13 digits have to be of one word, the last.
                word=${rest##* }
                word=${word#ABS=}
                case $word in
                    *[2367abef]?????????????)
                        [ -n "$direct" ] && [ -n "$node" ] && [ -e "$NODES/$node" ] && return 0 ;;
                esac ;;
        esac
    done < "$LIST"
    return 1
}

n=0
while [ $n -lt $LIMIT ] && ! touchscreen; do
    sleep 0.1
    n=$((n + 1))
done
echo "igsi-recovery-wait: started after $n tenths of a second" 2>/dev/null > /dev/kmsg
exec "$RECOVERY" "$@"
