# Our patches to iDroid

iDroid is GPL-3.0; these are changes to it, under the same license. They apply to
[b0020f9](https://github.com/tiann/idroid/tree/b0020f9358e0116c90ffadd4305cf24b28d32db3)
with `git apply`, one patch per feature, in the order of [`series`](series). The binaries in
`prebuilt/` have all of them (2026-12-25).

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
phone's gatekeeper and KeyMint, and wraps `aks.key` with it. Host tests pass (`passcodetest`,
`acmtest`). Run on the Pixel test phone (AIDL; HIDL untested), 6-digit code: set from Settings,
wrong code refused, unlock from the lock screen, unlock after a restart of iOS.

Not working yet:
- iOS shows the full keyboard instead of the number pad. The kind is stored right
  (`systembag.kb` OpaqueStuff: keyboardType 0, simpleType 1) and iOS asks usermanagerd for it,
  which only answers from its user session. usermanagerd copies it there at start only on the
  path for an encrypted data volume. We report no "Encrypted" property on the
  AppleAPFSVolume, so (by the disassembly) it takes the "IS Encrypted FALSE" path. Seen on the
  Pixel with a passcode saved: it makes no AKS calls, never opens `systembag.kb`, and
  `usersession.kb` gets no `MKBUserSessionKeybagOpaqueData`. Reporting the volume as encrypted
  would send usermanagerd into AKS identity setup, which we do not emulate.
- Settings > Turn Passcode Off stops at "Face ID Is Set Up" (no Face ID was set up).
  LocalAuthentication allows removal only when the biometrics-only policy fails as "not
  enrolled" or "not available". Answering that policy with a biometry requirement (ACM type 3)
  instead of the passcode one was tried on the device and changed nothing. coreauthd's error
  is not known: we do not see its log.

## gpu-compute-pipelines.patch: Metal's compute kernels on ARM's r44p1

Adds three patches to iDroid's `gpu/patches/metal2vulkan`; `libreims_vgpu.so` and
`libreims_vgpu_compile.so` change, and belong together.

- ARM's r44p1 (seen on a Mali-G615, MT6897) writes a pipeline's stage creation feedback even when
  asked for none, through a null pointer: `vkCreateComputePipelines` crashed for every kernel, an
  empty one's too, so nothing iOS computes on the GPU ran. We now ask for the stage's feedback,
  which is valid on every driver: no driver or phone is named. Same chip:
  [tiann/iDroid#4630](https://github.com/tiann/iDroid/issues/4630).
- A compute pipeline the driver refuses is not asked for again at each dispatch. Upstream's
  patch did this for render pipelines only. Its work is lost all the same: a kernel that iOS runs
  once to fill a texture leaves it empty.
- A compute pipeline that fails is described in `gpu.log`, and `M2V_DUMP_SPIRV` keeps its module.

`gpu-compute-pipelines-repro.c` shows the driver's bug without iDroid.

Checked on the phone in a program of its own, not in iOS: Core Animation's `compute_average_luma`
equals a CPU's sums in all 10,554 threadgroups tried. All 29 of SceneKit's `compute_*`
kernels are made, where none was before; what they compute was not checked. Of the workloads of metal2vulkan's own
harness, `texel_buffer_r8_write` and `texel_buffer_b5g6r5_write` give wrong values (writes to a
texture buffer); the cause is not known, and nothing says that iOS uses them.

## video-decoder-open.patch: iOS reaches the hardware video decoders

Upstream's decoder factory, code of `ikernel` that runs as the guest's, opened
`/dev/idroid-avc` (and `-hevc`) with the name in `ikernel`'s own image, below the guest's 4 GiB.
`open` refused it with `EFAULT`, the factory fell back to iOS's software decoder without a word,
and `--avc-decoder` and `--hevc-decoder` did nothing. It now passes a copy on the guest's stack.
Not in `prebuilt/` yet.

## modem.patch: an iPhone's modem (stage 1)

`fwprep` keeps the `baseband` node of an iPhone's DeviceTree and leaves CommCenter's job
enabled; `ikernel` publishes `AppleBasebandPCIControl` and one `AppleBasebandPCIInterface` for
each of libPCITransport's channels, and passes their user clients, asynchronous methods
included, to `igsi-cellular`'s socket (`cellular/modem/`). `kernel/modem.h` has the protocol.
The selectors and layouts were read from iOS 27.2's libIOABP and libPCITransport.

Not run on a device. `ikernel` and `fwprep` belong together here.
