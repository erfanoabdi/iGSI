#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Derived from iDroid (https://github.com/tiann/idroid), Gpu.java; changed 2026-12.
# gpuhost with a graphics driver: the phone's own, or one of the Mesa drivers the image carries
# for phones whose own cannot draw for iOS. Recovery's check and every boot go through here, so
# that both give gpuhost the same.
#   igsi-gpuhost --attempts auto|system|turnip|panvk   the drivers to try, in order
#   igsi-gpuhost system|turnip|panvk|panvk-small ARGS  gpuhost ARGS with that driver
# Turnip is for an Adreno (the kernel's KGSL), PanVK for a Mali (kbase); panvk-small is PanVK
# with the reduced needs (M2V_SMALL_FLOOR) of small Malis.
B=${IGSI_BIN:-/system_ext/bin/igsi}

turnip() { [ -e /dev/kgsl-3d0 ] && [ -e $B/libvulkan_freedreno.so ]; }
panvk() { { [ -e /dev/mali0 ] || [ -e /dev/mali ]; } && [ -e $B/libvulkan_panfrost.so ]; }

if [ "$1" = --attempts ]; then
    a=
    case $2 in
    system) a=system ;;
    turnip) turnip && a=turnip ;;
    panvk) panvk && a="panvk panvk-small" ;;
    *)
        a=system
        turnip && a="$a turnip"
        panvk && a="$a panvk panvk-small"
        ;;
    esac
    # A choice made on other hardware (restored data): the phone's own.
    echo "${a:-system}"
    exit 0
fi

driver=$1
shift
case $driver in
system) exec $B/gpuhost "$@" ;;
turnip)
    export IDROID_VULKAN_DRIVER_NAME=libvulkan_freedreno.so
    # No UBWC: it must match what the system's driver does with it, which cannot be asked
    # (iDroid's docs/gpu/adreno-740-turnip.md).
    export TU_DEBUG=noubwc
    # On the Adreno 6xx, tiles of what iOS draws come out wrong (broken corners of icons)
    # unless Turnip flushes its caches.
    case $(cat /sys/class/kgsl/kgsl-3d0/gpu_model 2>/dev/null) in
    Adreno6*) export TU_DEBUG=noubwc,flushall ;;
    esac
    ;;
panvk | panvk-small)
    export IDROID_VULKAN_DRIVER_NAME=libvulkan_panfrost.so
    export PAN_I_WANT_A_BROKEN_VULKAN_DRIVER=1 MESA_VK_ENABLE_SUBMIT_THREAD=1
    [ $driver = panvk ] || export M2V_SMALL_FLOOR=1
    ;;
*)
    echo "igsi-gpuhost: no driver $driver" >&2
    exit 2
    ;;
esac
export MESA_SHADER_CACHE_DIR=$XDG_CACHE_HOME/mesa MESA_SHADER_CACHE_MAX_SIZE=512M
mkdir -p $MESA_SHADER_CACHE_DIR
# gpuhost's linker namespace is closed to bin/: this lets it load the Vulkan shim there, and
# the shim its hooks.
export LD_LIBRARY_PATH=/system_ext/lib64:$B
exec $B/gpuhost --driver $B "$@"
