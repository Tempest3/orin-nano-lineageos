#
# Copyright (C) 2026 orin-lineage
#
# SPDX-License-Identifier: Apache-2.0
#

# concord's board config, then the Orin Nano / stock-firmware overrides.
# The stock L4T UEFI boots Android images unverified: no AVB, no vbmeta partitions.
BOARD_AVB_ENABLE := false

include device/nvidia/concord/BoardConfig.mk

# Kernel modules: our list (concord's names differ from the tegra234 dist we build).
BOARD_VENDOR_KERNEL_MODULES_LOAD :=
BOARD_VENDOR_RAMDISK_KERNEL_MODULES_LOAD :=
BOARD_RECOVERY_KERNEL_MODULES_LOAD :=
BOOT_KERNEL_MODULES :=
RECOVERY_KERNEL_MODULES :=
include device/nvidia/orin_nano/modules.mk

TARGET_OTA_ASSERT_DEVICE := orin_nano,arvala
TARGET_RECOVERY_FSTAB := device/nvidia/orin_nano/initfiles/fstab.orin_nano
