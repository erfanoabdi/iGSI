# iDroid itself.
PRODUCT_PACKAGES += \
    init.idroid.rc \
    idroid-boot \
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

# The Android apps nothing can run without zygote (remove_packages/Android.mk).
PRODUCT_PACKAGES += IdroidRemovePackages

# No framework means no "allow USB debugging" prompt: ship the developer's key.
PRODUCT_ADB_KEYS := device/idroid/adbkey.pub
PRODUCT_PRODUCT_PROPERTIES += persist.sys.usb.config=adb
PRODUCT_SYSTEM_EXT_PROPERTIES += ro.adb.secure=0
