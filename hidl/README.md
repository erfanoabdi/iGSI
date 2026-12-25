# Removed HIDL interfaces

AOSP has removed these HIDL interfaces, and the framework's use of them. A GSI may still meet a
vendor that has nothing newer, so they are kept here, unmodified, for the clients in `haptics/`
and `display/`. Only the client side is used, linked statically.

| Interface | Last in `hardware/interfaces` before |
| --- | --- |
| `android.hardware.vibrator@1.0` to `@1.2` (a HAL of 1.3 is one of these too) | d54cc04b49 |
| `android.hardware.light@2.0` | 1ce1c37218 |

`current.txt` holds AOSP's hashes of the files: the build fails if one is changed. They are under
Apache-2.0 ([NOTICE](NOTICE)), unlike the rest of this repository.
