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

# adb without a screen to accept the RSA prompt: the build host's public key (~/.android/adbkey.pub).
PRODUCT_ADB_KEYS := device/nvidia/orin_nano/security/adb_keys

$(call inherit-product, device/nvidia/concord/device.mk)

PRODUCT_CHARACTERISTICS := tablet

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/tablet_core_hardware.xml:system/etc/permissions/tablet_core_hardware.xml

# GApps: MindTheGapps build-time package for Android 17 (vendor/gapps, branch cinnamonbun; local manifest
# orin-lineage/manifests/orin-device.xml). Installs to product; first boot needs a wiped userdata (nvme-install
# formats it). Play certification: register the GSF ID at google.com/android/uncertified (2026-11-29).
$(call inherit-product, vendor/gapps/arm64/arm64-vendor.mk)

# orinvnc: native VNC server (vnc/; LibVNCServer from external/libvncserver, local manifest orin-vnc.xml).
# Off until persist.orinvnc.enable=1 and a password file exist; Tailscale + localhost only.
PRODUCT_PACKAGES += orinvnc
