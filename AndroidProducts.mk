# SPDX-License-Identifier: GPL-3.0-or-later
PRODUCT_MAKEFILES := \
    $(LOCAL_DIR)/lineage_gsi_igsi_arm64.mk \
    $(LOCAL_DIR)/lineage_gsi_igsi_pad_arm64.mk \
    $(LOCAL_DIR)/lineage_gsi_igsi_watch_arm64.mk
COMMON_LUNCH_CHOICES := \
    lineage_gsi_igsi_arm64-userdebug \
    lineage_gsi_igsi_pad_arm64-userdebug \
    lineage_gsi_igsi_watch_arm64-userdebug
