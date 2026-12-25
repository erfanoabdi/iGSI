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

Stage 1: Settings shows the modem's firmware and IMEIs (checked 2026-12-25 on the test phone).
Network status, SMS, call control and SIM card reads are in `igsi-cellular` (host tests only, never run
on a phone). Data and call audio are not implemented. `ikernel` and `fwprep` belong together here.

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

Calls, SMS and data are not implemented. `ikernel` and `fwprep` belong together here.

## display-layers.patch: iOS's planes as layers of the display's

The framebuffer service says it has one plane (fwprep), so iOS composites everything on the GPU
and hands over one picture. With `ikernel --display-layers N` (2 to 4; `igsi-boot` passes 4 for
the iPhone's iOS) it says N, and each plane of a swap goes to `igsi-display` as a
SurfaceFlinger layer of its own, which the display hardware composes. The idea is UniXNU's 4-layer
scanout (github.com/UniXNU/GopFramebuffer); none of its code or register work is used.

Without zero-copy.patch each plane that changed is drawn once into a buffer the size of the
panel; unchanged planes are not drawn again. A swap with a plane the GPU has no picture of (YCbCr
video, a surface the CPU drew) is put together by the CPU and goes over the panel link, which is
likely slower than today for video.

On the MT6897 the build runs and the one layer iOS gave on the lock screen, home, Maps and the
Camera preview was DEVICE; no swap with more than one layer was seen, so layers are untested. To check first, with `--log` in `ikernel.args`: which planes
iOS gives in a swap, the update bits at 0x14c (`framebuffer: swap N updates planes` with
`frames` logged; `ikernel` keeps a plane a swap neither names nor marks updated), and that
`dumpsys SurfaceFlinger` says DEVICE for each layer. `tools/scanout-probe.cpp` asks a phone
whether iOS's surfaces could be scanned out with no copy.

## zero-copy.patch: iOS's surfaces to SurfaceFlinger with no copy

The GPU library (reims-vgpu, patched by the file this adds to gpu/patches) makes the image of a
BGRA8 surface (256x32 or larger) linear over an AHardwareBuffer of its own: gralloc's dma-buf
imported into Vulkan. A present of such a surface hands that buffer to gpuhost once a command
buffer behind the surface's writers has finished, and gpuhost sends it to igsi-display, with no
draw into the window. Single pictures (where the surface is the panel's size) and layers alike.

Drawn as before: a surface of another format or too small, one whose buffer gralloc or the driver
does not give (each surface on its own), a display colour transform, a guest cursor, PanVK
untested. YCbCr video planes are still converted by the GPU: this phone's gralloc gives 4:2:0 as
NV21 (V first) where iOS writes NV12. Planes of a swap are still presented one after another,
because the library draws only the latest of the presents it has.

Checked on the MT6897 (Mali): lock screen, home, a long-press menu, Maps and the Camera preview
look right, and every frame gpuhost sent was in a surface's own buffer (its frame line counts
them), up to 80 a second. The import asks no host coherence (a metal2vulkan patch here): Mali's
imported memory is not coherent with cached host mappings, and nothing maps these. Not checked:
by eye for tearing, power, frame times against drawing into the window.

Frame order, from 8 s screenrecords of a Safari page with a muted H.264 video and a canvas that
each draw a frame counter: drawing into the window went backwards in none of 570 frames; zero copy
at first in 11 of 876 (an empty command buffer did not wait for the surface's writes), and with a
texel read in it in 1 of 492 (both counters; cause not found: two presents out of order, or iOS
reusing a surface still on screen). **Not ready to merge** until that is 0. A scrolled recording
had no black frame. The camera was only looked at in one screenshot.

Tried and taken out: reporting a surface in its own buffer as held until the next swap, and
waiting for the app to release the one replaced. A still page then went backwards in none of 287
recorded frames, but the video changed 124 times in 8 s against 392 drawn into the window, the
Camera preview ran at about 13 frames a second, and a scrolled recording still had one partly
drawn frame. iOS's compositor has two surfaces here, so one the screen scans out until the next
swap leaves it nothing to draw into: zero copy of these surfaces needs a third, or stays off.
Still in: an older present finishing after a newer one is not shown (it never logged).

Asked of one phone (MT6897, Mali) with tools/scanout-probe.cpp: a BGRA 1170x2598 buffer's dma-buf
imports, and what the GPU writes lands linear at gralloc's stride (4736 bytes). Vulkan's own AHB
import is no use there: BGRA is an external format only.

Later runs (2026-12-25), 8 s of video in Safari, frames going backwards as recorded: present
order guard alone 5, the same with `CA_FORCE_TRIPLE_BUFFERED_LATENCY` and
`CA_ENABLE_PREFERS_TRIPLE_BUFFERED_LATENCY` 3, holding the swap until SurfaceFlinger releases
(those two set) 3, at about a quarter of the frames shown. Zero copy off: 0. The two variables
made no clear difference to the number of buffers presented. Zero copy is not ready to merge.

Cause found later the same day (from a logging build): the compositor uses three surfaces, its
swaps carry one wait event and one signal event (the surface's release), and `ikernel` let go of the surface before as the
next present started. The display releases a surface's buffer about 8 ms after it is given the
next one, so the compositor could draw into what was on the screen. The patch now lets go only
after the display has released it (`ikernel` holds it until the present returns, `gpuhost`
returns after the release), and keeps layers' surfaces off the direct path. This builds; it has
not been measured with video. The user saw black flicker while test builds were on the phone.

Current design: a direct present is answered when its copy work is submitted (the frame goes to
the display from the completion handler), and `ikernel` hands a replaced swap's release event to
`gpuhost` (`kSignalReplaced`), which signals it once the display has released that surface's
buffer and its fence has passed.

Not merged: too slow, and flickering is reported. Measured 2026-12-25 on the dev 25d43ed image
without screen recording (SurfaceFlinger timestats, Safari with a video and a rAF counter, 10 s;
composition was DEVICE in every run):

| | frames/s on the layer | frame interval p95 |
| --- | --- | --- |
| dev (copy) | 114 | 16 ms |
| the same linear AHardwareBuffer images, copied | 107 | 16 ms |
| zero copy | 44 | 58 ms |
| zero copy, surface given back at once (stale frames expected) | 77 | 24 ms |

So rendering into the linear buffers costs little; the direct path does, twice over. Waiting for
the display to release a surface takes it from 77 to 43 frames/s, and even with the surface given
back at once it stays well under the copy's 114 (checked on the test page, one 10 s window each).
Both have to go:

1. The frame is sent from the GPU's completion callback with no acquire fence, where the copy's
   swapchain hands SurfaceFlinger a fence at submission. That needs a SYNC_FD of the present's
   submission out of metal2vulkan's runtime.
2. iOS has three surfaces and needs one back at once: spare `AHardwareBuffer`s bound to a surface
   when iOS starts a frame on one whose buffer is still queued or on screen, copying when none is
   free. Feasible as far as measured: of 3,500 first render passes into a surface after its
   present, 3,493 cleared it and 7 loaded the old contents, so a new backing needs no copy of the
   old. Not checked: sampled, blit and CPU reads of the surfaces, which would have to follow.

The rates from screen recordings (about 30 against 47 changes/s) understate both.

Known problems of this patch:
- `gpuhost` matches frames to presents by order. A present `takes_direct` accepted whose frame
  never comes (a failed or dropped command buffer) leaves the next releases matched to the wrong
  surface for a few frames, so iOS could draw into what is on the screen.
- A surface's buffer goes to the display with no release of the image to an external consumer
  (no queue family transfer or flush for the dma-buf), unlike a swapchain image. Not checked;
  a candidate for the flicker.
- Not checked whether iOS's compositor loads the old contents when it starts a frame (that
  decides whether spare buffers can be bound without a copy).
- Releases tried and rejected: waiting inside the present, a thread in `ikernel` (stopped
  compositing), `CA_FORCE_TRIPLE_BUFFERED_LATENCY=1`, no desired present time.
