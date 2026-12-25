# Our patches to iDroid

iDroid is GPL-3.0; these are changes to it, under the same license. They apply to
[b0020f9](https://github.com/tiann/idroid/tree/b0020f9358e0116c90ffadd4305cf24b28d32db3)
with `git apply`, one patch per feature, in the order of [`series`](series). The binaries in
`prebuilt/` have them (2026-12-25), except passcode.patch.

## Building

    ANDROID_NDK=/path/to/android-ndk-r29 patches/idroid/build.sh /tmp/idroid-build

This clones iDroid, applies the patches of `series` and builds all five programs into
`/tmp/idroid-build/patched-out`, with their checksums. `--install` also copies them over the ones
in `prebuilt/`. The first build downloads a Rust toolchain. `build.sh` says what it needs.

A patch not named in `series` stops the build: add new ones there.

`--no-patches` builds upstream as it is, to compare with its v0.12.0 release:

- `libgpuhost.so`, `libreims_vgpu.so` and `libreims_vgpu_compile.so` come out byte for byte the
  release's (checked 2026-12-25 on Linux x86-64). They depend on the build's path, which
  `build.sh` therefore makes the release's.
- `libikernel.so` and `libfwprep.so` have the release's code and data; only the build IDs and, in
  `ikernel`, debug information and symbols differ (Go 1.26.0).

## gpu-direct-display.patch: gpuhost to igsi-display without the relay

Removes the relay process between them: one socket hop fewer for each frame and each release
fence. `rootdir/igsi-boot.sh` already asks for it; an unpatched gpuhost ignores the value.

Gain not measured. Upstream's own opt-in for the same hop saves too little to stand out from
run-to-run noise in its scroll latency measurements (docs/gpu/scroll-latency-handoff.md on
its branch `perf/home-frame-spike`), so expect well under a millisecond.

To measure: the same scroll with and without the variable, comparing the time from a swap to
its frame on the glass (`persist.igsi.panel_tcp` not needed; add `--log` and `frames` as two
lines of `ikernel.args`), and the context switches of the two processes. `gpu.log` says
`the display: direct link`, and `igsi-display-relay` is not in `ps`.

Risk: there is no fall back to the relay. A display socket not owned by root means no
zero-copy frames. A new gpuhost must keep the change.

## proximity.patch: the proximity sensor

`ikernel` gets panel link sensor 8 (`kernel/hostlink.h`) and reports it on a HID service of
usage 0xFF00/8, as the phone's DeviceTree names its sensor; `fwprep` publishes the service
where the tree has one (registry version `21-prox`). backboardd says when to detect with the
`ProxDetectionMode` it sends the service. `sensors/link.cpp` is the host's side.

Untested on a device. The service's matching and properties and the event's layout were read
from iOS 27.2.1's backboardd and IOKit. `ikernel` and `fwprep` belong together here.

Going back to an unpatched `fwprep` is safe only where the root keeps its `DeviceTree`
(`System/Library/Caches/idroid/DeviceTree`): it then makes the registry again. Without that
file it refuses the version `21-prox`.

## bluetooth-hci.patch: a real Bluetooth controller

`ikernel --bluetooth-hci PATH` passes iOS's HCI traffic to the phone's controller. The patch's
head says how. Without the option nothing changes. On the test phone its relay started the
controller and scanned, driven by a test program; not run under iOS.

It belongs together with `igsi-bluetooth`, whose first message it waits for: with an older one
iOS gets a controller that finds nothing.

## trackpad-pointer.patch: a connected trackpad's pointer

A trackpad's touches go to the mouse that is connected for it, for which iOS draws a pointer,
and to the built-in pointer where there is none. Untested on a device.

## location.patch: when iOS wants the location

`idroid-location` (`guest.tar`) tells `ikernel` whether an app or iOS wants fixes, and
`--location-wanted-socket` passes it on, so that the receiver is off otherwise (`location/`).
`idroid-location` is built on a Mac, in the patched source: `scripts/build-location.sh` (built here
with Xcode 26.6; upstream's was built with the iOS 27.2 SDK).

## passcode.patch: a real passcode

`ikernel --passcode-socket PATH` gives iOS a passcode that igsi-keys (security/) checks on the
phone's gatekeeper and KeyMint, and wraps `aks.key` with it. Builds; its host test passes
(`passcodetest` in scripts/test-host.sh); not run on a device.
