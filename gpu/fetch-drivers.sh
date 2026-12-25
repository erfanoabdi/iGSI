#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# fetch-drivers.sh: the fallback graphics drivers into prebuilt/gpu/ (not committed), before a
# build. They are the binaries iDroid's release APK carries, unmodified: Mesa's Turnip and
# PanVK (JimVulkan/mali-panvk), libadrenotools and the Vulkan shim (README.md, "Fallback
# graphics drivers"). Each file's checksum is pinned. APK=FILE takes a downloaded one.
set -eu
url=https://github.com/tiann/iDroid/releases/download/v0.12.0/iDroid-v0.12.0.apk
here=$(cd "$(dirname "$0")" && pwd)
out=$here/../prebuilt/gpu
sha() { if command -v sha256sum >/dev/null; then sha256sum "$@"; else shasum -a 256 "$@"; fi; }
if (cd "$out" 2>/dev/null && sha -c "$here/drivers.sha256" >/dev/null 2>&1); then
    echo "prebuilt/gpu is up to date"
    exit 0
fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
apk=${APK:-$tmp/idroid.apk}
[ -n "${APK:-}" ] || curl -fL --retry 3 -o "$apk" "$url"
echo "3990d036f47aebf5391faa9812a79b5ca5a536f70c7f93c8b4c9f528ff3fada8  $apk" | sha -c - >/dev/null
for f in $(awk '{print $2}' "$here/drivers.sha256"); do
    unzip -q -j -o "$apk" "lib/arm64-v8a/$f" -d "$tmp/lib"
done
(cd "$tmp/lib" && sha -c "$here/drivers.sha256")
mkdir -p "$out"
cp "$tmp"/lib/*.so "$out/"
