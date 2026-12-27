# SPDX-License-Identifier: GPL-3.0-or-later
# iGSI for watches: lineage_gsi_igsi_arm64, with a Recovery that offers watchOS first. Every other
# system can still be installed.
$(call inherit-product, device/igsi/lineage_gsi_igsi_arm64.mk)

PRODUCT_NAME := lineage_gsi_igsi_watch_arm64
PRODUCT_MODEL := iGSI for watches on ARM64
PRODUCT_SYSTEM_MODEL := iGSI for watches

# The key of a system in recovery/ui/systems.h.
PRODUCT_SYSTEM_EXT_PROPERTIES += ro.igsi.system.default=watch
