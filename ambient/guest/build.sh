#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds ../prebuilt/igsi-ambient, iOS's side of ambient/. Needs a Mac with Xcode's iOS SDK.
set -e
cd "$(dirname "$0")"
out=../prebuilt/igsi-ambient
xcrun -sdk iphoneos clang -arch arm64e -miphoneos-version-min=26.0 -Os -Wall -Wextra -Werror \
    -Wno-unused-parameter -fobjc-arc -framework Foundation -framework CoreMotion \
    igsi-ambient.m -o $out.new
codesign -f -s - -i dev.igsi.ambient --entitlements entitlements.plist $out.new
mv $out.new $out
ls -l $out
