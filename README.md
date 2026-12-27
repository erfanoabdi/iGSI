# iGSI

A generic arm64 Android GSI that boots straight into iOS, with no zygote and no Android apps.
It keeps only enough of Android to run the device's own vendor HALs.

**iGSI is based on [iDroid](https://github.com/tiann/idroid).** It is a changed version and is
not made or endorsed by the iDroid project. The programs `ikernel`, `gpuhost`, `libreims_vgpu`,
`libreims_vgpu_compile`, `fwprep` and the files in `guest*.tar` are iDroid's binaries, some with [our patches](patches/idroid/README.md).

The image holds no Apple software. iGSI Recovery downloads the iOS firmware from Apple on the
phone itself. Apple's license limits iOS to Apple devices: using it here is your own risk.

## Status

Experimental. iOS boots, draws and reaches Wi-Fi on the hardware it was developed on. Much of
it has not been tried on real hardware.

## Required patch

Apply to the LineageOS tree before building, and again after a `repo sync`:

| Patch | Tree | What it does |
| --- | --- | --- |
| [`patches/system_core/0001-init-force-permissive.patch`](patches/system_core/0001-init-force-permissive.patch) | `system/core` | init boots SELinux permissive on every build variant |

    cd <tree>/system/core
    git apply <tree>/device/igsi/patches/system_core/*.patch

    # check that it is applied
    git apply --check -R <tree>/device/igsi/patches/system_core/*.patch

Without it the product's `libinit.force_permissive` setting does nothing. It was made on
LineageOS 24.0 (`system/core` 65d661b1a).

## Fallback graphics drivers

iOS is drawn with the phone's own Vulkan driver. Where that lacks something iOS needs, iGSI uses
Mesa's **Turnip** (Adreno) or **PanVK** (Mali) instead, and Recovery's **Graphics Driver** chooses
by hand (automatic, the phone's own, Turnip, PanVK). They are the binaries iDroid's v0.12.0
release APK carries, unmodified: Mesa (`mesa/mesa`, and `JimVulkan/mali-panvk` for PanVK), MIT;
[libadrenotools](https://github.com/bylaws/libadrenotools) with linkernsbypass, BSD-2-Clause; and
iDroid's Vulkan shim, GPL-3.0. The exact sources are iDroid's `gpu/sources.lock`; the license
texts are in the image (`/system_ext/etc/igsi/NOTICES.txt`). They are not committed here:
`gpu/fetch-drivers.sh` downloads them, with pinned checksums. Both have run on real
hardware; most GPUs are untried.

## Build

This tree goes in `device/igsi` of a LineageOS 24.0 checkout. First fetch the fallback drivers,
once:

    gpu/fetch-drivers.sh

    export WITH_ADB_INSECURE=true
    source build/envsetup.sh
    source vendor/lineage/vars/aosp_target_release
    lunch lineage_gsi_igsi_arm64-$aosp_target_release-userdebug
    m systemimage

Build `userdebug`; `user` builds are not supported.

### Tablets and watches

Two more products are the same image with another system first in Recovery (`ro.igsi.system.default`).
Any of the systems can be installed from each. **Neither has been built or run on a device yet.**

| Product | For | First |
| --- | --- | --- |
| `lineage_gsi_igsi_arm64` | phones | iOS |
| `lineage_gsi_igsi_pad_arm64` | tablets | iPadOS |
| `lineage_gsi_igsi_watch_arm64` | watches | watchOS |

    lunch lineage_gsi_igsi_pad_arm64-$aosp_target_release-userdebug

**Tablets.** iPadOS is an iPad mini's and keeps its shape, with thin bars on a 16:10 screen. On a
tablet whose own way up is landscape its picture is turned to fill the screen.

**Watches.** Few can run it. It needs what every iGSI does, a 64-bit vendor that takes a GSI and a
processor with LSE atomics, and 24 GB of free storage. The Cortex-A53 of the Snapdragon W5 and older
has no LSE atomics: Recovery refuses such a watch. On a square panel the picture is made small enough
for a round screen (`persist.igsi.round` 0 or 1 says which it is). The watch's own crown or bezel
turns the Digital Crown. With no volume keys, hold a finger on the screen while "Hold for Recovery"
is on it to open Recovery.

## Flash

Needs an unlocked bootloader and a phone that takes a GSI. Keep your stock firmware at hand.
Verified boot has to be off for `system`; flash your device's `vbmeta` from the bootloader with
`--disable-verity --disable-verification`. Then:

    adb reboot fastboot
    fastboot flash system system.img
    fastboot reboot

The first boot opens iGSI Recovery: join Wi-Fi and install iOS, or another of iDroid's systems
(iPadOS, macOS, watchOS, tvOS, HomeView Software; [which and how](recovery/README.md#systems);
only iOS has been run on a device). Later boots go straight to the system in use.
Press Volume Down while "Press Volume Down for Recovery" is on screen to open it again.

## SIM cards, calls and messages

iOS drives a modem of iGSI's own, which asks the phone's radio HAL: registration and signal,
Settings' modem lines (firmware, IMEI), SIM PIN and PUK, calls, SMS and mobile data. **Apart from
the modem lines none of this has been tried with a SIM card**. Do not rely
on it for any call that matters. **There are no emergency calls.** There is no IMS (VoLTE, VoWiFi,
RCS), so a network without circuit-switched calls gives no calls.

Mobile data is on until iOS's Cellular Data switch says otherwise, and is used while there is no
Wi-Fi: **your carrier may charge for it**. It stays off while roaming unless iOS's Data Roaming is
on (or `persist.igsi.cellular.roaming` is 1). With two SIM cards it uses iOS's data line
(`persist.igsi.cellular.slot` picks one until iOS says). It needs an APN that gives an IPv4
address; `persist.igsi.cellular.apn` replaces the carrier's
([`cellular/main.cpp`](cellular/main.cpp)). A PIN or PUK goes to the card only as typed into iOS.

A call's sound stays in the vendor's audio path (untested); mute and the speaker button are not
carried.

## Older vendors

The oldest vendor the image's framework compatibility matrices take is FCM level 7 (Android 13).
HIDL is used only where such a vendor may still have it: Wi-Fi 1.3-1.6, radio 1.5 and 1.6, GNSS
2.0 and 2.1, Bluetooth and gatekeeper 1.0. Vibrator, lights, power and health are AIDL there.
The HIDL paths have never run on a phone.

## Location

The phone's GPS as iOS's location, untested on hardware. The receiver runs while iOS's screen is on
and iOS asks for the location, or whenever the screen is on until iOS has said.

There is no network location: the first position can take minutes, outdoors.

## Bluetooth

iOS's own Bluetooth on the phone's controller, only for the iPhone's iOS. The controller runs and
scans; not yet seen working in iOS. Where it does not start, Bluetooth is on in
iOS and finds nothing. A headset's call audio goes over the controller's PCM lines, never tried with
a headset; voice over HCI is not carried.

## Sleep

With iOS's screen off the phone suspends, as it does under Android, and wakes for the power key and
iOS's alarms and timers. Untested on hardware. It stays awake with adb connected, with
a Bluetooth device connected, and while there is sound or a download. Notifications wait until it
wakes. An alarm set by an app other than Clock keeps it awake for good.

## ADB

**Off** until you turn it on in Recovery, under Developer Options. While it is on there is no
"allow this computer" question: anyone who can plug into the phone gets a shell.

That shell is **root**: `adbd` always runs as root here, so there is nothing to switch on.

## Layout

| Path | What |
| --- | --- |
| `recovery/` | setup and recovery screens, Wi-Fi, firmware download ([README](recovery/README.md)) |
| `display/` | puts iOS's picture on the screen; touch, keys, brightness (composer, else lights HAL) |
| `audio/`, `battery/`, `wifilink/` | iOS's sound, battery and network, on Android's HALs |
| `cellular/` | SIM signal in iOS's status bar and mobile data, on the radio HAL ([below](#sim-cards)) |
| `location/` | the phone's GNSS receiver as iOS's location |
| `ambient/` | iOS's Always-On display, StandBy and Action button: changes to the installed iOS, undone when turned off |
| `bluetooth/` | the phone's Bluetooth controller, through its HCI HAL, for iOS's own stack |
| `haptics/` | iOS's haptics on the vibrator HAL |
| `sensors/` | motion, light and proximity sensors for iOS, through AOSP's sensor service |
| `patches/idroid/` | our changes to iDroid and how to build it ([README](patches/idroid/README.md)) |
| `sleep/` | suspends the phone while iOS's screen is off |
| `perf/` | power HAL hints |
| `rootdir/` | init scripts |
| `prebuilt/` | iDroid's binaries and the download tool |
| `slim/` | optional removal of unused parts, off by default |

## Source of iDroid's binaries

`ikernel`, `fwprep`, `gpuhost`, `libreims_vgpu`, `libreims_vgpu_compile` and the camera provider
`ISP.mediacapture` in `prebuilt/`, and `idroid-location` and `iDroidAudio.driver` in `guest.tar`, are built with the changes in [`patches/idroid/`](patches/idroid/README.md), which says how. The other
iDroid binaries there and in `cellular/prebuilt/` are unmodified, built by the iDroid project. All are from
[this source](https://github.com/tiann/idroid/tree/b0020f9358e0116c90ffadd4305cf24b28d32db3), which is under GPL-3.0. Its
[`gpu/sources.lock`](https://github.com/tiann/idroid/blob/b0020f9358e0116c90ffadd4305cf24b28d32db3/gpu/sources.lock) names the exact
sources of the graphics libraries. If you update the binaries, update these links with them.

## License

GPL-3.0-or-later, see [`LICENSE`](LICENSE). iDroid is GPL-3.0; its notices are in
`prebuilt/NOTICES.iDroid.txt`.

## Tuning iDroid

`/data/igsi/ikernel.args` (`/data/igsi/<system>/` for the others) adds options to `ikernel`, one
argument a line, at its next start: iDroid's `--adaptive-phase`, `--home-cores`,
`--rcv-spin`, `--log frames` (its `docs/development.md`). Delete the file to return to the
defaults. Our changes to iDroid's source are in [`patches/idroid`](patches/idroid/README.md).
