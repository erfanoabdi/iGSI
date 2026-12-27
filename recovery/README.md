# iGSI Recovery

First-run setup and recovery for iGSI (based on iDroid), with no Android framework.

| Part | What it is | Built from |
|---|---|---|
| `igsi-recovery` | the UI (LVGL) on its own SurfaceFlinger layer | `ui/`, `host/`, `third_party/lvgl` |
| `igsi-wifi` | Wi-Fi HAL, wpa_supplicant, DHCP, netd, DNS, clock; runs at every boot | `wifi/` |
| `igsi-setup` | downloads the firmware from Apple and runs `fwprep` | `setup/` (Go, `setup/build.sh`) |
| `fwprep`, `guest*.tar` | iDroid's own, out of the release APK | `guest-files.sh` |

`init.igsi.rc` starts `igsi-recovery` at every boot and iOS once it has ended. With iOS
installed it shows "Press Volume Down for Recovery" for four seconds and ends. A phone that fails
the checks (no LSE atomics, a kernel that is too old or cannot turn off PAC keys, too little room
for an install) is told so and iOS is not offered.

## Systems

The systems are iDroid's: iOS, iPadOS, macOS, watchOS, tvOS and HomeView Software
(`ui/systems.h`; what each downloads, `setup/main.go`, as iDroid's `Device.java` pins it). iOS
lies in `/data/igsi`, each other in `/data/igsi/{pad,mac,watch,tv,homeview}`, side by side; one
runs, `persist.igsi.system` (empty: iOS). Only iOS has been run on a device.
`ro.igsi.system.default` is the one the image is made for (`pad` and `watch` in the products for
tablets and watches), which the list and the welcome screen name first; it installs nothing itself.
On the image for watches Recovery's pages scroll as a whole and are drawn larger, and a finger held
on the screen for a second opens it, as Volume Down does (`ui/ui.cpp`, not yet run).

`rootdir/igsi-boot.sh` gives each system its arguments and `igsi-display` its input: a
landscape picture is turned a quarter on a screen held upright, and an iPad's on a tablet whose own
way up is landscape (`display/fit.h`); a TV takes a swipe as an arrow,
a tap as Select, a held finger as Home, Volume Down as Back and Volume Up as Play/Pause; a
watch's crown is turned by the volume keys, or the device's own crown or bezel, and pressed by a tap below the picture; on a Mac,
Volume Up held for two seconds types the login password, `darwin`.
A watch is told it runs on its battery, or a phone on a cable would leave it in Nightstand mode.

The menu: Wi-Fi; the systems; software update (the firmware this build pins) and reinstall;
storage (delete downloads, clear caches, erase the system in use, and only that); the phone's
checks (`ui/checks.cpp`, iDroid's rules); power (restart, power off, bootloader, Android
recovery). Nothing is removed from `/data/igsi` while iOS is running.

**Jailbreak** (with iOS installed) is iDroid's opt-in "Sileo and rootless bootstrap" setting:
Procursus's rootless bootstrap and Sileo 2.5.1 in iOS's `/var/jb`. Neither is in the image or this
repository: they are downloaded (about 23 MB) from apt.procurs.us and github.com/Sileo, under their
own licenses, when the user asks. Which files, their SHA-256 and what goes into `/var/jb` are the
prebuilt `fwprep`'s to say (`fwprep sileo list` / `tar`); the rest, iDroid's `SileoDownload.java`
and `SileoBootstrap.java`, is ported in `setup/jailbreak.go`. Recovery downloads and installs;
every boot after refreshes iDroid's commands, runs `fwprep job -packages` and gives `ikernel`
`--sileo`. Tweak injection (`--tweaks`) is its own switch, as in iDroid, and loads only what the
user installed from Sileo. Turning the jailbreak off keeps the packages and icons, as iDroid does;
only reinstalling iOS removes them. The switches are `/data/igsi/jailbreak`. iPhone's iOS only.

**Graphics Driver** (`persist.igsi.gpu_driver`; unset: automatic) picks what gpuhost draws with
(`rootdir/igsi-gpuhost.sh`). The check tries the drivers in order, the phone's own first, goes to
the next only where one lacks what iOS needs, shows what is missing, and records the one that came
up in `/data/igsi/gpu-driver`, which every boot starts with. Graphics Driver, Developer Options
and Restart or Power Off are also on the first two setup screens, and the power key opens the
restart choices on any screen.

**Developer Options** switches ADB, which `rootdir/init.igsi.rc` applies from
`persist.igsi.adb` (unset: `ro.igsi.adb.default`, off) and `.wifi` (port 5555); adbd is always root. Where `ro.adb.secure=1`, **Trust a
Computer** does system_server's part on adbd's socket and keeps the key in
`/data/misc/adb/adb_keys`; a computer is only asked about while that screen is open.

A download goes on from where it stopped, and stays until the new root is in its place; the old
one is there until then. A file with a wrong checksum is downloaded again.

`igsi-wifi` takes the vendor's Wi-Fi HAL as AIDL, else HIDL 1.3 to 1.6 (`wifi/hidl.cpp`; compiled,
never run on a device), else hopes that the interface is there already.

## Testing on a computer

    cd recovery/setup && go test .        # Linux only: download, resume, checksums, reinstall,
                                          # each system, the jailbreak, and that ui/systems.h agrees
    rootdir/igsi-boot_test.sh             # what igsi-boot starts for each system, and touches

`setup/build.sh` gives the same `prebuilt/igsi-setup` from the same source, Go and NDK (the one
here: Go 1.27.0, NDK 30.0.16138531).

## Testing from adb

    adb -s SERIAL shell setprop igsi.recovery.show 1     # show the menu at the next start
    adb -s SERIAL shell /system_ext/bin/igsi-recovery --dir /data/igsi-test --show
    adb -s SERIAL logcat -s igsi-recovery igsi-wifi

`--dir` must exist and belong to uid 2900; no iOS is then installed under `/data/igsi`
(`igsi-wifi` still writes its `network-*` files there). `--bin` and `--fonts` take
`igsi-setup`, `fwprep`, `ikernel` and the fonts from elsewhere, to try builds that are not
flashed.

### Without downloading from Apple

Serve the same archive from a machine nearby, with a server that answers `Range` requests, and,
on a debuggable build only:

    adb -s SERIAL shell setprop persist.igsi.ipsw_url http://HOST:8000/iPhone14,7_27.2.1_24B156_Restore.ipsw
    adb -s SERIAL shell setprop persist.igsi.ipsw_url "''"    # back to Apple

(`igsi-setup -url` does the same by hand.) The archive's size and each file's CRC are checked,
the CRC against the archive itself, so the server is trusted. Never set it in a build.

## Third-party code

- LVGL 9.5.0 (MIT, `third_party/lvgl/LICENCE.txt`), `src/libs/thorvg` removed.
- Inter 4.1 (SIL OFL 1.1, `third_party/inter/LICENSE.txt`).
- From the AOSP tree, linked: libnetutils' DHCP client, netd's and DnsResolver's AIDL, the
  Wi-Fi HAL's AIDL and HIDL, libgui (Apache-2.0). The vendor's wpa_supplicant is run, not linked.
- iDroid's binaries (GPL-3.0), from its beta build 0.12.0-193-gb0020f93; `setup/` is a Go port of its `FirmwareDownload.java`.
