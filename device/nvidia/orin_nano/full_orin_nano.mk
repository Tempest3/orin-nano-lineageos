#
# Copyright (C) 2026 orin-lineage
#
# SPDX-License-Identifier: Apache-2.0
#

$(call inherit-product, $(SRC_TARGET_DIR)/product/core_64_bit.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/full_base.mk)
$(call inherit-product, device/nvidia/orin_nano/device.mk)

PRODUCT_NAME := full_orin_nano
PRODUCT_DEVICE := orin_nano
PRODUCT_BRAND := NVIDIA
PRODUCT_MANUFACTURER := NVIDIA
PRODUCT_MODEL := Jetson Orin Nano
