#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Derived from iDroid (https://github.com/tiann/idroid); changed 2026-12.
# guest-files.sh iDroid.apk: takes out of the release APK what the app does outside
# Java: fwprep, and iDroid's own files for the guest's side, which the app puts into the root
# before each boot. The latter become prebuilt/guest*.tar, laid out as in the root.
set -eu
apk=$1
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
unzip -q "$apk" 'assets/*' lib/arm64-v8a/libfwprep.so -d "$tmp/apk"
cp "$tmp/apk/lib/arm64-v8a/libfwprep.so" "$here/../prebuilt/libfwprep.so"
a=$tmp/apk/assets
r=$tmp/root
put() {  # put FROM-DIR TO-DIR
    mkdir -p "$r/$2"
    cp -R "$a/$1/." "$r/$2/"
}
pack() {  # pack NAME: what was put there becomes prebuilt/NAME
    find "$r" -type f -exec chmod 755 {} +
    find "$r" -type f \( -name '*.plist' -o -name CodeResources -o -name 'wire-version-*' \) -exec chmod 644 {} +
    # Files only: the directories of the root keep their own modes.
    (cd "$r" && find . -type f | sed 's|^\./||' | LC_ALL=C sort |
        COPYFILE_DISABLE=1 tar --format=ustar --uid 2900 --gid 2900 -cf "$here/../prebuilt/$1" -T -)
    rm -rf "$r"
}
# iOS's, for the iPhone and the iPad.
put gpu/reims-graphics.bundle System/Library/Extensions/reims-graphics.bundle
put audio/iDroidAudio.driver Library/Audio/Plug-Ins/HAL/iDroidAudio.driver
put daemons usr/libexec
put airplay System/Library/VideoEncoders
put gamepad System/Library/HIDPlugins/ServiceFilters
pack guest.tar
# macOS's.
put gpu-mac/reims-graphics.bundle System/Library/Extensions/reims-graphics.bundle
put audio-mac/iDroidAudio.driver Library/Audio/Plug-Ins/HAL/iDroidAudio.driver
put daemons-mac usr/libexec
pack guest-mac.tar
# The watch's Metal client, which tvOS's and HomeView's is made of at boot.
put gpu-watch/reims-graphics.bundle System/Library/Extensions/reims-graphics.bundle
pack guest-watch.tar
# The camera provider, which "fwprep camera" puts into the root itself (camera/).
cp "$a/camera/ISP.mediacapture" "$here/../prebuilt/ISP.mediacapture"
cp "$a/NOTICES.txt" "$here/../prebuilt/NOTICES.iDroid.txt"
