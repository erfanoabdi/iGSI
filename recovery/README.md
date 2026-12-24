# iGSI Recovery

First-run setup and recovery for iGSI (based on iDroid), with no Android framework.

| Part | What it is | Built from |
|---|---|---|
| `idroid-recovery` | the UI (LVGL) on its own SurfaceFlinger layer | `ui/`, `host/`, `third_party/lvgl` |
| `idroid-wifi` | Wi-Fi HAL, wpa_supplicant, DHCP, netd, DNS, clock; runs at every boot | `wifi/` |
| `idroid-setup` | downloads the firmware from Apple and runs `fwprep` | `setup/` (Go, `setup/build.sh`) |
| `fwprep`, `guest.tar` | iDroid's own, out of the release APK | `guest-files.sh` |

`init.idroid.rc` starts `idroid-recovery` at every boot and iOS once it has ended. With iOS
installed it shows "Press Volume Down for Recovery" for four seconds and ends. A phone that fails
the checks (no LSE atomics, a kernel that is too old or cannot turn off PAC keys, too little room
for an install) is told so and iOS is not offered.

The menu: Wi-Fi; software update (the firmware this build pins, `kBuild` in `ui/main.cpp` and
`setup/main.go`) and reinstall; storage (delete downloads, clear caches, erase iOS); the phone's
checks (`ui/checks.cpp`, iDroid's rules); power (restart, power off, bootloader, Android
recovery). Nothing is removed from `/data/idroid` while iOS is running.

**Developer Options** switches ADB, which `rootdir/init.idroid.rc` applies from
`persist.idroid.adb` (unset: `ro.idroid.adb.default`, 1 in development builds and 0 with
`IDROID_RELEASE=true`), `.wifi` (port 5555) and `.root`. Where `ro.adb.secure=1`, **Trust a
Computer** does system_server's part on adbd's socket and keeps the key in
`/data/misc/adb/adb_keys`; a computer is only asked about while that screen is open.

## Testing from adb

    adb -s SERIAL shell setprop idroid.recovery.show 1     # show the menu at the next start
    adb -s SERIAL shell /system_ext/bin/idroid-recovery --dir /data/idroid-test --show
    adb -s SERIAL logcat -s idroid-recovery idroid-wifi

`--dir` must exist and belong to uid 2900; no iOS is then installed under `/data/idroid`
(`idroid-wifi` still writes its `network-*` files there). `--bin` and `--fonts` take
`idroid-setup`, `fwprep`, `ikernel` and the fonts from elsewhere, to try builds that are not
flashed.

### Without downloading from Apple

Serve the same archive from a machine nearby, with a server that answers `Range` requests, and,
on a debuggable build only:

    adb -s SERIAL shell setprop persist.idroid.ipsw_url http://HOST:8000/iPhone14,7_27.2.1_24B156_Restore.ipsw
    adb -s SERIAL shell setprop persist.idroid.ipsw_url "''"    # back to Apple

(`idroid-setup -url` does the same by hand.) The archive's size and each file's CRC are checked,
the CRC against the archive itself, so the server is trusted. Never set it in a build.

## Third-party code

- LVGL 9.5.0 (MIT, `third_party/lvgl/LICENCE.txt`), `src/libs/thorvg` removed.
- Inter 4.1 (SIL OFL 1.1, `third_party/inter/LICENSE.txt`).
- From the AOSP tree, linked: libnetutils' DHCP client, netd's and DnsResolver's AIDL, the
  Wi-Fi HAL's AIDL, libgui (Apache-2.0). The vendor's wpa_supplicant is run, not linked.
- iDroid v0.12.0's binaries (GPL-3.0); `setup/` is a Go port of its `FirmwareDownload.java`.
