# SPDX-License-Identifier: GPL-3.0-or-later
# iGSI for tablets: lineage_gsi_igsi_arm64, with a Recovery that offers iPadOS first. Every other
# system can still be installed.
$(call inherit-product, device/igsi/lineage_gsi_igsi_arm64.mk)

PRODUCT_NAME := lineage_gsi_igsi_pad_arm64
PRODUCT_MODEL := iGSI for tablets on ARM64
PRODUCT_SYSTEM_MODEL := iGSI for tablets

# The key of a system in recovery/ui/systems.h.
PRODUCT_SYSTEM_EXT_PROPERTIES += ro.igsi.system.default=pad
