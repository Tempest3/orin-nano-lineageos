#
# Copyright (C) 2026 orin-lineage
#
# SPDX-License-Identifier: Apache-2.0
#

# Based on concord_tab (tablet UI on concord). Differences, all for the stock-firmware NVMe boot
# (docs/findings/lineage-concord.md in the notes repo):
#  - TARGET_REFERENCE_DEVICE := orin_nano: our init table (Orin Nano rows); also keeps concord's build/tasks
#    (bootloader BUP, flash packages: AGX/-android DTBs + signed BCTs we don't have) out of the build.
#  - our fstab: NVMe by-name partitions, no AVB (the stock L4T UEFI does not verify Android images).
#    Copied before the concord inherit: for one destination the first PRODUCT_COPY_FILES entry wins.
TARGET_REFERENCE_DEVICE := orin_nano

PRODUCT_COPY_FILES += \
    device/nvidia/orin_nano/initfiles/fstab.orin_nano:$(TARGET_COPY_OUT_VENDOR)/etc/fstab.arvala \
    device/nvidia/orin_nano/initfiles/fstab.orin_nano:$(TARGET_COPY_OUT_RAMDISK)/fstab.arvala

PRODUCT_SOONG_NAMESPACES += device/nvidia/orin_nano

$(call inherit-product, device/nvidia/concord/device.mk)

PRODUCT_CHARACTERISTICS := tablet

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/tablet_core_hardware.xml:system/etc/permissions/tablet_core_hardware.xml
