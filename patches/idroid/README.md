# Our patches to iDroid

iDroid is GPL-3.0; these are changes to it, under the same license. They apply to
[b0020f9](https://github.com/tiann/iDroid/tree/b0020f9358e0116c90ffadd4305cf24b28d32db3)
with `git apply`, one patch per feature.

## Building

    ANDROID_NDK=/path/to/android-ndk-r29 patches/idroid/build.sh --install /tmp/idroid-build

This clones iDroid, applies every `*.patch` here, builds `ikernel` and `fwprep` and copies
them into `prebuilt/`. `--no-patches` builds upstream as it is: with NDK r29 its `.text`,
`.rodata` and `.data` are byte for byte those of the v0.12.0 release's programs (checked
2026-12-25 on Linux x86-64, Go 1.26.0). The graphics host (`gpuhost`, `libreims_vgpu`) is not
built by this script (`scripts/build-gpu.sh`).

## proximity.patch: the proximity sensor

`ikernel` gets panel link sensor 8 (`kernel/hostlink.h`) and reports it on a HID service of
usage 0xFF00/8, as the phone's DeviceTree names its sensor; `fwprep` publishes the service
where the tree has one (registry version `21-prox`). backboardd says when to detect with the
`ProxDetectionMode` it sends the service. `sensors/link.cpp` is the host's side.

Builds; untested on a device. The service's matching and properties and the event's layout
were read from iOS 27.2.1's backboardd and IOKit.
