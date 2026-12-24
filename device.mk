# iDroid itself.
PRODUCT_PACKAGES += \
    init.idroid.rc \
    idroid-boot \
    ikernel \
    gpuhost \
    libreims_vgpu \
    libreims_vgpu_compile

# The Android apps nothing can run without zygote (remove_packages/Android.mk).
PRODUCT_PACKAGES += IdroidRemovePackages

# No framework means no "allow USB debugging" prompt: ship the developer's key.
PRODUCT_ADB_KEYS := device/idroid/adbkey.pub
PRODUCT_PRODUCT_PROPERTIES += persist.sys.usb.config=adb
PRODUCT_SYSTEM_EXT_PROPERTIES += ro.adb.secure=0
