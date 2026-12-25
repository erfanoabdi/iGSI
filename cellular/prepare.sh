#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# igsi-cellular-prepare ROOT: what iDroid's app does to iOS's root before a boot for its "Mobile
# signal" setting (GuestFiles.java): puts its daemon there, which `fwprep job` then registers,
# and drops what SpringBoard kept of it.
daemon=$1/usr/libexec/idroid-cellular
rm -f $1/private/var/mobile/Library/SpringBoard/StatusBarOverrides.archive
cp /system_ext/etc/igsi/idroid-cellular $daemon && chmod 755 $daemon
