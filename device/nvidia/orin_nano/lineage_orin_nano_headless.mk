#
# Copyright (C) 2026 orin-lineage
#
# SPDX-License-Identifier: Apache-2.0
#

# "Headless Phone Control": the standard build plus the headless layer (virtual 1080x2400@120 phone display,
# 3-button nav for remote use, orinvnc). Build: breakfast orin_nano_headless.
$(call inherit-product, device/nvidia/orin_nano/lineage_orin_nano.mk)
$(call inherit-product, device/nvidia/orin_nano/headless/headless.mk)

# Private layer, never published: device/nvidia/orin_nano/private/ is gitignored (template: private.mk.example).
# Holds what only our own device gets: the build host's adb key, built-in GApps. Absent → a clean public build.
$(call inherit-product-if-exists, device/nvidia/orin_nano/private/private.mk)

PRODUCT_NAME := lineage_orin_nano_headless
PRODUCT_MODEL := Jetson Orin Nano (Headless)
