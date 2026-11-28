#
# Copyright (C) 2026 orin-lineage
#
# SPDX-License-Identifier: Apache-2.0
#

# Jetson Orin Nano dev kit (p3767-0005 + p3768), LineageOS on NVMe, booted by the stock L4T UEFI.
$(call inherit-product, vendor/lineage/config/common_full_tablet_wifionly.mk)

include device/nvidia/concord/lineage.mk
$(call soong_config_set,libinit,vendor_init_lib,//device/nvidia/orin_nano:libinit_orin_nano)

$(call inherit-product, device/nvidia/orin_nano/full_orin_nano.mk)

PRODUCT_NAME := lineage_orin_nano
PRODUCT_DEVICE := orin_nano
