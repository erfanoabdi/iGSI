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
head says how. Without the option nothing changes. In a test its relay started the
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
`acmtest`). Run on hardware (AIDL; HIDL untested), 6-digit code: set from Settings,
wrong code refused, unlock from the lock screen, unlock after a restart of iOS.

Turn Passcode Off works (Settings > Face ID & Passcode; on the Pixel: the passcode is gone,
`aks.key` back to 32 bytes, no key record). LocalAuthentication allows removal only when the
biometrics-only policy fails as "not enrolled" or "not available". With a passcode set we answer
that policy with a biometry requirement (ACM type 3) whose data is the 221 bytes ACMLib expects
(shorter: -16, which also reads as Face ID being set up), and coreauthd then reports -7, "No
identities are enrolled". Before, the passcode requirement made it -1004 ("User interaction is
required").

## multiuser-config.patch: the passcode's number pad

usermanagerd tells the kernel who is in the foreground (`host_set_multiuser_config_flags`), and
libraries read that word back from the commpage (0x108). Unanswered, UserManagement's current uid
is -1, usermanagerd refuses SpringBoard's request for the passcode's kind ("USESSION_SET_UID was
set but no UserSessionID was given!") and iOS shows the full keyboard. Goes after
`passcode.patch`.

Seen on the Pixel (AIDL; HIDL untested): the 6-digit pad on the lock screen after a restart and
after locking, and in Settings; unlocking with it; a code set while iOS runs gets the pad at once;
Turn Passcode Off.

## gpu-compute-pipelines.patch: Metal's compute kernels on ARM's r44p1

Adds three patches to iDroid's `gpu/patches/metal2vulkan`; `libreims_vgpu.so` and
`libreims_vgpu_compile.so` change, and belong together.

- ARM's r44p1 driver writes a pipeline's stage creation feedback even when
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

## video-surfaces.patch: decoded pictures straight into iOS's surfaces

macOS's side of upstream already passes the pool buffer's surface to the decoder's end, which
writes into the surfaces' RAM; the iPhone's pictures went through the socket. The patch lets the
iPhone's factory ask for surfaces too, and `ikernel` answer it without the macOS-only checks.
`igsi-codecs` (`codecs/surface.h`) is the other end.

It removes the two copies through the socket. One CPU copy stays, from the codec's buffer into
the surface: this is not zero copy. The camera still goes through its socket: its guest half is
upstream's prebuilt provider (`guest/camera`), which would need the same request.

## modem.patch: an iPhone's modem

`fwprep` keeps the `baseband` node of an iPhone's DeviceTree, leaves CommCenter's job enabled
and patches two functions of the shared cache: `capabilities::abs::shouldBoot` answers no, so
the baseband manager fakes the boot, and its "Baseband Crash Recovery" handler does nothing.
Both fit only the cache of the iPhone14,7 build they were read from. `ikernel` publishes the
baseband's IOKit services and one `AppleBasebandPCIInterface` for each of libPCITransport's
channels, and passes their user clients, asynchronous methods included, to `igsi-cellular`'s
socket (`cellular/modem/`). `kernel/modem.h` has the protocol.

Stage 1: Settings shows the modem's firmware and IMEIs (checked 2026-12-25).
Network status, SMS, call control and SIM card reads are in `igsi-cellular` (host tests only, never run
on a phone). Data is not implemented. A call's sound needs nothing here (`audio/call.h`). `ikernel`
and `fwprep` belong together here.

## ambient-job.patch: igsi-ambient's job without /var/jb

`fwprep` registers `/usr/libexec/igsi-ambient` (StandBy and the Always-On display, `ambient/`)
with iDroid's own daemons wherever the program is. As a package's job it needed
`/var/jb/Library/LaunchDaemons` in iOS, which apps take for a jailbreak.

## wifi-join.patch: joining a network from iOS's Settings

An association request for another network than the one in use goes to the host over
`--wifi-socket`, with its passphrase or derived key; `igsi-wifilink` has `igsi-wifi` join it
(`JOIN`), which replaces what was saved only when the new one works and else goes back to the
saved networks. The request's layout was read from 24B156's `Apple80211AssociateAsync`
(IO80211.framework). Open, WPA2 and WPA3 personal; not enterprise or WEP. Passwords are not
logged. Untested on a device, as are the result codes iOS is given for a failure.

## bluetooth-sco.patch: a headset's voice link

With `--bluetooth-hci` the commands and features bluetoothd reads are the virtual controller's,
which had no synchronous links: the patch adds SCO, eSCO, CVSD, transparent data, the
synchronous connection commands and the voice setting. `igsi-bluetooth` tells
`igsi-audio-services` when the link is up, which routes the phone's audio DSP to it: the voice
goes over the controller's PCM lines. Voice over HCI is not carried. Host test (`bluetoothtest`,
run on x86-64 with `signals.h`'s arm64 layout checks taken out); never tried with a headset.

## call-volume.patch: the call volume to the host

The volume keys in a call change iOS's level for the category PhoneCall, not the media volume
the guest's audio driver read. The driver now reports that level too, on the same link as
2 + level. It is read from `com.apple.mediaexperience`'s `volumes`, as the media level is; that
iOS stores it there during a call is inferred. It changes `guest.tar`'s `iDroidAudio.driver` only: build it on a Mac
with `scripts/build-audio.sh` in the patched source and replace that one file in the archive.
Never run on a phone.

