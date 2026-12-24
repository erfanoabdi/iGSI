#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds iDroid's ikernel and fwprep from source, with the patches in this directory.
#
#   build.sh [--no-patches] [--install] WORKDIR
#
# WORKDIR gets a clone of iDroid (made again on each run). --install copies the two programs
# over the ones in prebuilt/. IDROID_SRC is where to clone from (default: GitHub).
# Needs git, cmake, ninja, Go (tools/fwprep/go.mod), patch, and ANDROID_NDK set to NDK r29,
# which upstream's release was built with.
set -eu
commit=b0020f9358e0116c90ffadd4305cf24b28d32db3
here=$(cd "$(dirname "$0")" && pwd)
patches=yes install=
while [ $# -gt 1 ]; do
    case $1 in
        --no-patches) patches= ;;
        --install) install=yes ;;
        *) break ;;
    esac
    shift
done
[ $# -eq 1 ] || { echo "usage: $0 [--no-patches] [--install] WORKDIR" >&2; exit 2; }
: "${ANDROID_NDK:?set ANDROID_NDK to NDK r29}"
grep -q '^Pkg.Revision *= *29\.' "$ANDROID_NDK/source.properties" ||
    echo "$0: $ANDROID_NDK is not NDK r29: the result will differ from upstream's" >&2

mkdir -p "$1"
src=$(cd "$1" && pwd)/idroid
rm -rf "$src"
git clone -q "${IDROID_SRC:-https://github.com/tiann/idroid}" "$src"
git -C "$src" checkout -q "$commit"
if [ -n "$patches" ]; then
    for p in "$here"/*.patch; do
        echo "applying ${p##*/}"
        git -C "$src" apply "$p"
    done
fi
"$src/scripts/build.sh"
"$src/scripts/build-fwprep.sh" android
ls -l "$src/build/android/ikernel" "$src/build/android/fwprep"
if [ -n "$install" ]; then
    cp "$src/build/android/ikernel" "$here/../../prebuilt/libikernel.so"
    cp "$src/build/android/fwprep" "$here/../../prebuilt/libfwprep.so"
    echo "installed into prebuilt/: update the README's \"Source of iDroid's binaries\""
fi
