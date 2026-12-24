# SPDX-License-Identifier: GPL-3.0-or-later
# iDroid itself.
PRODUCT_PACKAGES += \
    init.idroid.rc \
    idroid-boot \
    idroid-watch \
    ikernel \
    gpuhost \
    libreims_vgpu \
    libreims_vgpu_compile

# First-run setup and recovery (recovery/), and what it and each boot need.
PRODUCT_PACKAGES += \
    idroid-recovery \
    idroid-wifi \
    idroid-setup \
    fwprep \
    idroid-guest.tar \
    idroid-notices.txt

# iOS on the device's own screen, with its touches and buttons (display/).
PRODUCT_PACKAGES += \
    idroid-display \
    idroid-display-relay

# The phone's battery for iOS (battery/).
PRODUCT_PACKAGES += idroid-battery

# Wi-Fi's state and nearby networks for iOS (wifilink/).
PRODUCT_PACKAGES += idroid-wifilink

# Sound without the framework (audio/): what audioserver waits for, and iOS's speaker,
# volume and microphone over AAudio.
PRODUCT_PACKAGES += \
    idroid-audio-services \
    idroid-audio

# The power HAL's hints while the screen is touched (perf/).
PRODUCT_PACKAGES += idroid-power

# The Android apps nothing can run without zygote (remove_packages/Android.mk).
PRODUCT_PACKAGES += IdroidRemovePackages

# Opt-in slimming: nothing unless the build has IDROID_SLIM set (slim/slim.mk).
$(call inherit-product, device/idroid/slim/slim.mk)

# No Android boot animation: the screen stays on the bootloader's picture until Recovery or iOS
# draws.
PRODUCT_SYSTEM_EXT_PROPERTIES += debug.sf.nobootanimation=1

# A Mali vendor service logs every query about compression, over a thousand lines a second
# while iOS draws, pushing everything else out of logcat. Nothing on other GPUs uses the tag.
PRODUCT_SYSTEM_EXT_PROPERTIES += log.tag.mali_platform_hal=W

# ADB (rootdir/init.idroid.rc, Recovery's Developer screen).
ifneq ($(IDROID_RELEASE),true)
# Development: on. No framework means no "allow USB debugging" prompt: ship the developer's key.
PRODUCT_ADB_KEYS := device/idroid/adbkey.pub
PRODUCT_PRODUCT_PROPERTIES += persist.sys.usb.config=adb
PRODUCT_SYSTEM_EXT_PROPERTIES += ro.idroid.adb.default=1
# Not on user builds, which keep adb's authorisation (WITH_ADB_INSECURE=true lifts it).
ifneq ($(TARGET_BUILD_VARIANT),user)
PRODUCT_SYSTEM_EXT_PROPERTIES += ro.adb.secure=0
endif
else
# Release (IDROID_RELEASE=true): off until turned on in Recovery, no key in the image, and every
# computer has to be trusted there.
PRODUCT_SYSTEM_EXT_PROPERTIES += ro.adb.secure=1 ro.idroid.adb.default=0
endif
