#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds iDroid's five programs from source, with the patches `series` lists, in its order:
# ikernel, fwprep, gpuhost, libreims_vgpu and its compile helper.
#
#   build.sh [--no-patches] [--install] WORKDIR
#
# The results, named and stripped as in prebuilt/, go to WORKDIR/patched-out (or
# WORKDIR/unpatched-out) with SHA256SUMS; --install copies them into prebuilt/ too. WORKDIR
# keeps the source, the Rust toolchain and the builds between runs (about 5 GB).
# JOBS limits the CPUs used; IDROID_SRC is where to clone iDroid from (default: GitHub).
#
# Needs Linux on x86-64 with user namespaces, git, cmake, ninja, python3, patch, rustup, Go
# (tools/fwprep/go.mod's version) and ANDROID_NDK set to NDK r29.
#
# Upstream's release was built in /home/runner/work/iDroid/iDroid, and the programs and the
# order of the library's functions depend on the path. So the build runs in a mount namespace
# where WORKDIR is /home/runner: it matches upstream, and no path of this computer gets in.
set -eu
commit=b0020f9358e0116c90ffadd4305cf24b28d32db3
runner=/home/runner

if [ "${1:-}" != --inside ]; then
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
    mkdir -p "$1/work/iDroid" "$1/ndk"
    work=$(cd "$1" && pwd)
    src=$work/work/iDroid/iDroid
    if [ ! -d "$src/.git" ]; then
        git clone -q "${IDROID_SRC:-https://github.com/tiann/idroid}" "$src"
    fi
    # The last run's patches go; what git ignores (work/, build/) stays.
    git -C "$src" checkout -q -f "$commit"
    git -C "$src" clean -qfd
    if [ -n "$patches" ]; then
        for p in "$here"/*.patch; do
            grep -qx "${p##*/}" "$here/series" || { echo "$0: ${p##*/} is not in series" >&2; exit 1; }
        done
        while read -r p; do
            echo "applying $p"
            git -C "$src" apply "$here/$p"
        done <"$here/series"
    fi
    # A build of the other kind must not be taken for this one.
    rm -rf "$src/build/android" "$src/build/gpu/host"
    limit=
    [ -z "${JOBS:-}" ] || limit="taskset -c 0-$((JOBS - 1))"
    # shellcheck disable=SC2086
    $limit unshare -Urm "$0" --inside "$work" "$(cd "$ANDROID_NDK" && pwd)"

    out=$work/${patches:-un}
    out=${out%yes}patched-out
    strip=$(echo "$ANDROID_NDK"/toolchains/llvm/prebuilt/*/bin/llvm-strip)
    b=$src/build
    rm -rf "$out"
    mkdir -p "$out"
    # As upstream's build-apk.sh: ikernel as built, the graphics programs stripped.
    cp "$b/android/ikernel" "$out/libikernel.so"
    cp "$b/android/fwprep" "$out/libfwprep.so"
    "$strip" -o "$out/libgpuhost.so" "$b/gpu/host/bin/gpu-host"
    "$strip" -o "$out/libreims_vgpu.so" "$b/gpu/dist/lib/libreims_vgpu.so"
    "$strip" -o "$out/libreims_vgpu_compile.so" "$b/gpu/dist/bin/reims-vgpu-compile"
    if grep -laF -e "$HOME/" -e "$work/" "$out"/*.so; then
        echo "$0: the files above contain paths of this computer" >&2
        exit 1
    fi
    (cd "$out" && sha256sum ./*.so | sed 's|\./||' | tee SHA256SUMS)
    if [ -n "$install" ]; then
        cp "$out"/*.so "$here/../../prebuilt/"
        echo "installed into prebuilt/: update the README's \"Source of iDroid's binaries\""
    fi
    exit 0
fi

# In the namespace: /home anew, with the homes that were there and WORKDIR as /home/runner.
work=$2 ndk=$3
old=$(mktemp -d /tmp/idroid-home.XXXXXX)
mount --rbind /home "$old"
exec 8<"$work" 9<"$ndk"
mount -t tmpfs tmpfs /home
for h in "$old"/*/; do
    [ "$(basename "$h")" != runner ] || continue
    mkdir "/home/$(basename "$h")"
    mount --rbind "$h" "/home/$(basename "$h")"
done
mkdir $runner
mount --bind /proc/self/fd/8 $runner
mount --bind /proc/self/fd/9 $runner/ndk
exec 8<&- 9<&-
umount -l "$old" && rmdir "$old"

export HOME=$runner CARGO_HOME=$runner/.cargo RUSTUP_HOME=$runner/.rustup ANDROID_NDK=$runner/ndk
cd $runner/work/iDroid/iDroid
scripts/build.sh
scripts/build-fwprep.sh android
scripts/gpu-sources.sh reims-vgpu metal2vulkan
(cd work/src/reims-vgpu && rustup toolchain install --no-self-update && rustup target add aarch64-linux-android)
scripts/build-gpu.sh lib
strip=$(echo "$ANDROID_NDK"/toolchains/llvm/prebuilt/*/bin/llvm-strip)
"$strip" --strip-debug build/gpu/dist/lib/libreims_vgpu.so build/gpu/dist/bin/reims-vgpu-compile
scripts/build-gpu.sh host
