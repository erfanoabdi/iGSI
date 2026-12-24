# SPDX-License-Identifier: GPL-3.0-or-later
# iGSI: a generic arm64 GSI that boots into iOS (based on
# iDroid) with no zygote. Runs on the device's own vendor.
# The name must match lineage_gsi_% for LineageOS to treat it as a GSI.
# userdebug: Lineage would ask for adb authorisation, and nothing here can answer the prompt.
# A release (IDROID_RELEASE=true) does ask: Recovery answers (device.mk).
ifeq ($(TARGET_BUILD_VARIANT),userdebug)
ifneq ($(IDROID_RELEASE),true)
WITH_ADB_INSECURE := true
endif
endif
$(call inherit-product, vendor/lineage/build/target/product/lineage_gsi_arm64.mk)
$(call inherit-product, device/idroid/device.mk)

PRODUCT_NAME := lineage_gsi_idroid_arm64

# What the system calls itself. The product name above is internal (the lunch target).
PRODUCT_BRAND := iGSI
PRODUCT_MODEL := iGSI on ARM64
PRODUCT_SYSTEM_BRAND := iGSI
PRODUCT_SYSTEM_MODEL := iGSI
PRODUCT_SYSTEM_NAME := igsi
# ro.product.name and, on eng builds, ro.build.display.id.
PRODUCT_BUILD_PROP_OVERRIDES += \
    DeviceProduct=igsi_arm64 \
    LineageDesc="iGSI $(PLATFORM_VERSION) $(BUILD_ID)"

# Nothing here runs Android apps or framework: SELinux is permissive on every build variant.
# Needs patches/system_core applied to the source tree (patches/README).
$(call soong_config_set,libinit,force_permissive,true)
