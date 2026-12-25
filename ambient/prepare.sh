#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# igsi-ambient-prepare job|gestalt DIR: iOS's StandBy, Always-On display and Action button, in the
# iOS that lies in DIR, before it boots (igsi-boot). persist.igsi.standby, persist.igsi.always_on
# and persist.igsi.actionbutton: 0 is off, which puts back what was there.
root=$2/root
always_on=$(getprop persist.igsi.always_on)
standby=$(getprop persist.igsi.standby)
case $1 in
job)
    # iOS's side (guest/igsi-ambient.m) and its job, which `fwprep job -packages` registers.
    daemon=$root/usr/libexec/igsi-ambient
    job=$root/private/var/jb/Library/LaunchDaemons/dev.igsi.ambient.plist
    rm -f $root/private/var/idroid/always-on  # the last boot's
    if [ "$standby" != 1 ] && [ "$always_on" != 1 ]; then
        rm -f $daemon $job
        exit 0
    fi
    cp /system_ext/etc/igsi/igsi-ambient $daemon && chmod 755 $daemon || exit 1
    mkdir -p ${job%/*}
    {
        echo '<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict>'
        echo '<key>Label</key><string>dev.igsi.ambient</string>'
        echo '<key>UserName</key><string>root</string>'
        echo '<key>RunAtLoad</key><true/><key>KeepAlive</key><true/>'
        echo '<key>ProcessType</key><string>Background</string>'
        echo '<key>ProgramArguments</key><array><string>/usr/libexec/igsi-ambient</string>'
        [ "$standby" != 1 ] || echo '<string>standby</string>'
        [ "$always_on" != 1 ] || echo '<string>always-on</string>'
        echo '</array></dict></plist>'
    } >$job
    ;;
gestalt)
    on=
    [ "$always_on" != 1 ] || on="$on always-on"
    [ "$(getprop persist.igsi.actionbutton)" != 1 ] || on="$on action-button"
    /system_ext/bin/igsi-gestalt \
        $root/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist \
        $2/gestalt.igsi $on
    # The phone its page in Settings shows. An iPhone without the button lacks that model; made of
    # the one its Camera app has (model/).
    frameworks=$root/System/Library/PrivateFrameworks
    model=$frameworks/ActionButtonSelector.framework/iPhone15_Pro_NaturalTitanium_v0006-D47-D48-D93-D94.usdz
    case $on in
    *action-button*)
        /system_ext/bin/igsi-usdz $frameworks/CameraUI.framework/BuddyDeviceModel-alt.usdz \
            /system_ext/etc/igsi/action-button.usda $model TonTpXiIYiwazjS.usdc
        ;;
    *) /system_ext/bin/igsi-usdz $model ;;
    esac
    ;;
esac
