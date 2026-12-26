# SPDX-License-Identifier: GPL-3.0-or-later
# iDroid itself.
PRODUCT_PACKAGES += \
    init.igsi.rc \
    igsi-boot \
    igsi-watch \
    ikernel \
    gpuhost \
    libreims_vgpu \
    libreims_vgpu_compile

# Fallback graphics drivers (gpu/fetch-drivers.sh first) and the script gpuhost is started by.
PRODUCT_PACKAGES += \
    igsi-gpuhost \
    igsi-gpu-idroid-vulkan \
    igsi-gpu-hook-impl \
    igsi-gpu-main-hook \
    igsi-gpu-file-redirect-hook \
    igsi-gpu-gsl-alloc-hook \
    igsi-gpu-vulkan-freedreno \
    igsi-gpu-vulkan-panfrost

# First-run setup and recovery (recovery/), and what it and each boot need.
PRODUCT_PACKAGES += \
    igsi-recovery \
    igsi-recovery-wait \
    igsi-wifi \
    igsi-setup \
    fwprep \
    igsi-guest.tar \
    igsi-guest-mac.tar \
    igsi-guest-watch.tar \
    igsi-notices.txt

# iOS on the device's own screen, with its touches and buttons (display/).
PRODUCT_PACKAGES += \
    igsi-display \
    igsi-display-relay

# The phone's battery for iOS (battery/).
PRODUCT_PACKAGES += igsi-battery

# The phone's Bluetooth controller for iOS's own stack (bluetooth/).
PRODUCT_PACKAGES += igsi-bluetooth

# Wi-Fi's state and nearby networks for iOS (wifilink/).
PRODUCT_PACKAGES += igsi-wifilink

# The SIM cards in iOS's status bar and mobile data while there is no Wi-Fi (cellular/), and
# location (location/).
PRODUCT_PACKAGES += igsi-cellular

# Sound without the framework (audio/): what audioserver waits for, and iOS's speaker,
# volume and microphone over AAudio.
PRODUCT_PACKAGES += \
    igsi-audio-services \
    igsi-audio

# Video decoding on the phone's hardware codecs (codecs/).
PRODUCT_PACKAGES += igsi-codecs

# iOS's Always-On display, StandBy and Action button (ambient/).
PRODUCT_PACKAGES += igsi-ambient-prepare

# iOS's haptics on the vibrator HAL (haptics/).
PRODUCT_PACKAGES += igsi-haptics

# iOS's flashlight on the camera LED (torch/).
PRODUCT_PACKAGES += igsi-torch

# The phone's GNSS receiver for iOS (location/).
PRODUCT_PACKAGES += igsi-location

# The sensors' service, in system_server's place; igsi-display takes iOS what it asks for
# (sensors/).
PRODUCT_PACKAGES += \
    sensorservice \
    igsi-sensorservice.rc

# The phone's cameras for iOS, over AOSP's camera service (camera/).
PRODUCT_PACKAGES += \
    igsi-camera \
    igsi-camera-services \
    igsi-isp.mediacapture

# The power HAL's hints while the screen is touched (perf/).
PRODUCT_PACKAGES += igsi-power

# CPU suspend while iOS's screen is off (sleep/).
PRODUCT_PACKAGES += igsi-sleep

# iOS's passcode on the phone's gatekeeper and KeyMint (security/).
PRODUCT_PACKAGES += igsi-keys

# The Android apps nothing can run without zygote (remove_packages/Android.mk).
PRODUCT_PACKAGES += IdroidRemovePackages

# Opt-in slimming: nothing unless the build has IGSI_SLIM set (slim/slim.mk).
$(call inherit-product, device/igsi/slim/slim.mk)

# No Android boot animation: the screen stays on the bootloader's picture until Recovery or iOS
# draws.
PRODUCT_SYSTEM_EXT_PROPERTIES += debug.sf.nobootanimation=1

# Android 17's SurfaceFlinger composes a second screen that is slower than the panel with the GPU.
# Some composers then asks for the planes back, frames are lost, and a 30 Hz monitor
# stays black. Off: the composer shows it as it does the panel (extdisplay/).
PRODUCT_SYSTEM_EXT_PROPERTIES += debug.sf.force_slower_follower_gpu_composition_platform=false

# A Mali vendor service logs every query about compression, over a thousand lines a second
# while iOS draws, pushing everything else out of logcat. Nothing on other GPUs uses the tag.
PRODUCT_SYSTEM_EXT_PROPERTIES += log.tag.mali_platform_hal=W

# ADB (rootdir/init.igsi.rc): off until turned on in Recovery's Developer Options. Once on,
# every computer is trusted: no framework means no "allow USB debugging" prompt, and the image
# holds no keys. Not on user builds, which keep adb's authorisation.
PRODUCT_SYSTEM_EXT_PROPERTIES += ro.igsi.adb.default=0
ifneq ($(TARGET_BUILD_VARIANT),user)
# Root too, always (the owner's choice): a plain "adb root" would be refused, as LineageOS asks
# for a switch in the Settings app, which is not here.
PRODUCT_SYSTEM_EXT_PROPERTIES += ro.adb.secure=0 service.adb.root=1
endif
