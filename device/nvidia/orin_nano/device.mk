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
#    First stage mount reads it from the vendor ramdisk's first_stage_ramdisk/: with androidboot.force_normal_boot=1
#    (recovery ramdisk included in the boot image) init switches root there first, so a ramdisk-root fstab is not
#    found ("ReadDefaultFstab(): failed to find device default fstab", boot 2, 2026-11-28).
TARGET_REFERENCE_DEVICE := orin_nano

PRODUCT_COPY_FILES += \
    device/nvidia/orin_nano/initfiles/fstab.orin_nano:$(TARGET_COPY_OUT_VENDOR)/etc/fstab.arvala \
    device/nvidia/orin_nano/initfiles/fstab.orin_nano:$(TARGET_COPY_OUT_RAMDISK)/fstab.arvala \
    device/nvidia/orin_nano/initfiles/fstab.orin_nano:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/first_stage_ramdisk/fstab.arvala

PRODUCT_SOONG_NAMESPACES += device/nvidia/orin_nano

# Graphics: NVK on nvgpu + Zink, as in orin-waydroid (notes: docs/findings/waydroid.md, decisions 2026-11-29).
# concord's stack (minigbm "nouveau" + Mesa gallium nouveau/tegra) needs the upstream nouveau kernel driver; we run
# NVIDIA's nvgpu + nvidia-drm. Allocator: minigbm-upstream with Mesa's GBM (gbm_mesa) on the nvidia-drm render
# node (card1 → renderD129; card0/renderD128 is the host1x "tegra" DRM). Set before the concord inherit: tegra.mk
# only sets these with ?=.
TARGET_GRAPHICS_ALLOCATOR_HAL := minigbm-upstream
TARGET_MINIGBM_PLATFORM := gbm_mesa
# Plain /vendor/bin/hw service, not the APEX: the APEX namespace only searches its own lib64 and only links the
# LLNDK libs in its manifest, so NVK (vulkan.nouveau.so → libz, libhardware, libui…) cannot load there and every
# allocation fails (boot 27: SF "output buffer not gpu writeable" loop). LD_LIBRARY_PATH is ignored for it.
TARGET_MINIGBM_UPSTREAM_INSIDE_APEX := false

PRODUCT_VENDOR_PROPERTIES += \
    ro.hardware.vulkan=nouveau \
    debug.mesa.loader.driver.override=zink \
    debug.mesa.nvk.on.nvgpu=1 \
    debug.mesa.nvk.i.want.a.broken.vulkan.driver=1

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.vulkan.level-0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.level.xml \
    frameworks/native/data/etc/android.hardware.vulkan.version-1_3.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.version.xml \
    frameworks/native/data/etc/android.hardware.vulkan.compute-0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.compute.xml

# GPU firmware (ga10b) from NVIDIA's r39 drop: our nvgpu is L4T rel-39, and R36 firmware fails on the first GPU
# power-on (boot 18). t234-common's t234.mk defaults to r36 (our patch t234-common 0004 makes it ?=). Must be set
# before the concord inherit. Retires scripts/gpu-fw-r39.sh.
DOWNSTREAM_BRANCH := r39

$(call inherit-product, device/nvidia/concord/device.mk)

PRODUCT_CHARACTERISTICS := tablet

# Touch features: no touchscreen, but mouse/VNC input must count as touch ("faketouch"): without it
# WindowManagerService isTouchOrFaketouchDevice() is false, accessibility dispatchGesture throws, and Play filters
# apps that mark touchscreen optional. jazzhand.xml declares touchscreen.multitouch.jazzhand + faketouch.
# Replaces the INTERIM frameworks-native 0001 patch of tablet_core_hardware.xml (dropped in build 85).
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/tablet_core_hardware.xml:system/etc/permissions/tablet_core_hardware.xml \
    frameworks/native/data/etc/android.hardware.touchscreen.multitouch.jazzhand.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.touchscreen.multitouch.jazzhand.xml

# Framework overrides (both builds): navigation bar on (config_showNavigationBar).
PRODUCT_PACKAGES += OrinNanoFrameworksOverlay

# Headless layer (orinvnc, virtual phone display): headless/headless.mk, lineage_orin_nano_headless only.
# adb key + built-in GApps: private layer (private/, gitignored), lineage_orin_nano_headless only.
