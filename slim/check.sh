#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Run on the build server, in the Android tree, after a build without IDROID_SLIM:
#   device/idroid/slim/check.sh            (SHOW="framework" lists that group's files)
# An argument is a slimmed build's file_list.txt to check (check.py).
set -e
here=$(cd "$(dirname "$0")" && pwd)
export TARGET_PRODUCT=lineage_gsi_idroid_arm64 TARGET_BUILD_VARIANT=eng
source vendor/lineage/vars/aosp_target_release
export TARGET_RELEASE=$aosp_target_release
vars=$(mktemp)
build/soong/soong_ui.bash --dumpvars-mode --vars="PRODUCT_PACKAGES PRODUCT_PACKAGES_ENG \
PRODUCT_PACKAGES_DEBUG PRODUCT_PACKAGES_ARM64 PRODUCT_PACKAGES_SHIPPING_API_LEVEL_34 \
PRODUCT_EXTRA_VNDK_VERSIONS" >"$vars" 2>/dev/null
python3 -I "$here/check.py" "$PWD" "$vars" "$@"
