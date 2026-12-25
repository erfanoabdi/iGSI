# iGSI

A generic arm64 Android GSI that boots straight into iOS, with no zygote and no Android apps.
It keeps only enough of Android to run the device's own vendor HALs.

**iGSI is based on [iDroid](https://github.com/tiann/idroid).** It is a changed version and is
not made or endorsed by the iDroid project. The programs `ikernel`, `gpuhost`, `libreims_vgpu`,
`libreims_vgpu_compile`, `fwprep` and the files in `guest*.tar` are iDroid's binaries, some with [our patches](patches/idroid/README.md).

The image holds no Apple software. iGSI Recovery downloads the iOS firmware from Apple on the
phone itself. Apple's license limits iOS to Apple devices: using it here is your own risk.

## Status

Experimental. iOS boots, draws and reaches Wi-Fi on the one phone it was developed on. Much of
it has not been tried on real hardware. Not supported yet: camera.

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

## Build

This tree goes in `device/igsi` of a LineageOS 24.0 checkout.

    export WITH_ADB_INSECURE=true
    source build/envsetup.sh
    source vendor/lineage/vars/aosp_target_release
    lunch lineage_gsi_igsi_arm64-$aosp_target_release-userdebug
    m systemimage

Build `userdebug`; `user` builds are not supported.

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

## SIM cards

iOS's status bar shows the signal and carrier of a card that is in the phone, and mobile data is
used while there is no Wi-Fi: **your carrier may charge for it**. Untested on hardware. To turn
them off, as root:

    setprop persist.igsi.cellular.data 0     # no mobile data
    setprop persist.igsi.cellular 0          # neither, and the radio off (next start of the phone)

With two SIM cards mobile data also needs `persist.igsi.cellular.slot` (1 or 2). It stays off while
roaming unless `persist.igsi.cellular.roaming` is 1, and `.apn` replaces the carrier's APN
([`cellular/main.cpp`](cellular/main.cpp)). iOS and its apps may use a lot of data by themselves.
A SIM card locked by a PIN stays locked: nothing here asks for it. Turned off again, the radio
stays on until the phone restarts, and a text message sent to the phone meanwhile may be lost.

iOS has no modem here: there are **no calls, not even emergency calls, and no SMS**, and Settings
and apps find no SIM card. Mobile data needs an AIDL radio HAL (with HIDL only the status bar
works) and an APN that gives an IPv4 address.

## Location

The phone's GPS as iOS's location, untested on hardware. The receiver runs while iOS's screen is on
and iOS asks for the location, or whenever the screen is on until iOS has said. To turn it off, as
root:

    setprop persist.igsi.location 0

There is no network location: the first position can take minutes, outdoors.

## Bluetooth

iOS's own Bluetooth on the phone's controller, only for the iPhone's iOS. The controller runs and
scans on the test phone; not yet seen working in iOS. Where it does not start, Bluetooth is on in
iOS and finds nothing. Call audio is not carried. To turn it off, as root, from the next start of
iOS:

    setprop persist.igsi.bluetooth 0

## Sleep

With iOS's screen off the phone suspends, as it does under Android, and wakes for the power key and
iOS's alarms and timers. Untested on hardware. It stays awake on a charger, with adb connected, with
a Bluetooth device connected, and while there is sound or a download. Notifications wait until it
wakes. An alarm set by an app other than Clock keeps it awake for good. To turn it off, as root:

    setprop persist.igsi.sleep 0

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
| `haptics/` | iOS's haptics on the vibrator HAL (AIDL or HIDL) |
| `sensors/` | motion, light and proximity sensors for iOS, through AOSP's sensor service |
| `patches/idroid/` | our changes to iDroid and how to build it ([README](patches/idroid/README.md)) |
| `sleep/` | suspends the phone while iOS's screen is off |
| `perf/` | power HAL hints (AIDL or HIDL) |
| `hidl/` | HIDL interfaces AOSP has removed, for older vendors; Apache-2.0 ([README](hidl/README.md)) |
| `rootdir/` | init scripts |
| `prebuilt/` | iDroid's binaries and the download tool |
| `slim/` | optional removal of unused parts, off by default |

## Source of iDroid's binaries

`ikernel`, `gpuhost` and `fwprep` in `prebuilt/`, and `idroid-location` in `guest.tar`, are built with the
changes in [`patches/idroid/`](patches/idroid/README.md), which says how. The other iDroid binaries there and in
`cellular/prebuilt/` are unmodified, built by the iDroid project. All are from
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
