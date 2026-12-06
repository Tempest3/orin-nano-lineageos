#
# Copyright (C) 2026 orin-lineage
#
# SPDX-License-Identifier: Apache-2.0
#

# Two builds from one tree (notes decisions.md 2026-12-06):
#   lineage_orin_nano           standard Android on the Jetson (HDMI, no VNC / virtual display)
#   lineage_orin_nano_headless  "Headless Phone Control": standard + headless/ (virtual phone display, orinvnc)
# Each target builds into its own output folder (OUT_DIR, orin-lineage scripts/env.sh), so switching targets
# does not re-run the soong analysis.
PRODUCT_MAKEFILES := \
    $(LOCAL_DIR)/full_orin_nano.mk \
    $(LOCAL_DIR)/lineage_orin_nano.mk \
    $(LOCAL_DIR)/lineage_orin_nano_headless.mk

COMMON_LUNCH_CHOICES := \
    lineage_orin_nano-userdebug \
    lineage_orin_nano_headless-userdebug
