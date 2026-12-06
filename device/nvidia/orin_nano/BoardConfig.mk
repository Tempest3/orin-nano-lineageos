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

# Graphics: Mesa NVK (Vulkan "nouveau", with the nvgpu backend from MR 34914 + our patches) and Zink (GLES on
# Vulkan) instead of concord's gallium nouveau + tegra. Mesa = our tree in external/mesa; its meson options live in
# its android/ glue, not here, so tuning them later re-runs only kati, not the ~58 GB soong analysis.
BOARD_MESA3D_GALLIUM_DRIVERS := zink
BOARD_MESA3D_VULKAN_DRIVERS := nouveau

TARGET_OTA_ASSERT_DEVICE := orin_nano,arvala
TARGET_RECOVERY_FSTAB := device/nvidia/orin_nano/initfiles/fstab.orin_nano

# orinvnc (native VNC server, system_ext): its domain, password dir and persist.orinvnc.* settings. The domain type
# is public so vendor policy can grant it vendor props.
SYSTEM_EXT_PRIVATE_SEPOLICY_DIRS += device/nvidia/orin_nano/sepolicy/private
SYSTEM_EXT_PUBLIC_SEPOLICY_DIRS += device/nvidia/orin_nano/sepolicy/public
# Vendor policy: GPU device nodes (gpu_device), M.2 + microSD partition labels, orinvnc's vendor prop reads.
BOARD_VENDOR_SEPOLICY_DIRS += device/nvidia/orin_nano/sepolicy/vendor

# Free space for GApps flashed from recovery (published builds ship without GApps: MindTheGapps zip before the
# first boot). Without it system/product/system_ext are built ~3 MB from full. GApps footprint, measured from
# build 84's built-in MindTheGapps (2026-12-06): product 207 MiB, system_ext 19 MiB, system 0 (the zip adds
# addon.d and small files there). Build 84's dynamic partitions total 2868 MiB of the 5024 MiB
# nvidia_dynamic_partitions group; +768 MiB reserves leaves ~1.4 GB.
BOARD_PRODUCTIMAGE_PARTITION_RESERVED_SIZE    := 536870912
BOARD_SYSTEM_EXTIMAGE_PARTITION_RESERVED_SIZE := 134217728
BOARD_SYSTEMIMAGE_PARTITION_RESERVED_SIZE     := 134217728
