# Generic arm64 GSI that boots into iDroid with no zygote. Runs on the device's own vendor.
# The name must match lineage_gsi_% for LineageOS to treat it as a GSI.
$(call inherit-product, vendor/lineage/build/target/product/lineage_gsi_arm64.mk)
$(call inherit-product, device/idroid/device.mk)

PRODUCT_NAME := lineage_gsi_idroid_arm64
