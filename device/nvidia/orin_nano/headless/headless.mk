#
# Copyright (C) 2026 orin-lineage
#
# SPDX-License-Identifier: Apache-2.0
#

# Headless layer ("Headless Phone Control", lineage_orin_nano_headless): the Jetson runs without a monitor as a
# remote-controlled phone. drm_hwcomposer-upstream 0003 provides the headless display; it is used when no monitor
# is connected, and always while persist.vendor.hwc.drm.force_headless=1 (default here; a value set on the device
# in /data wins).
PRODUCT_VENDOR_PROPERTIES += \
    persist.vendor.hwc.drm.force_headless=1

# Headless display mode, density and the phone-style navigation (init.orin_headless.rc).
PRODUCT_COPY_FILES += \
    device/nvidia/orin_nano/headless/init.orin_headless.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.orin_headless.rc

# orinvnc: native VNC server (vnc/; LibVNCServer from external/libvncserver, local manifest orin-vnc.xml).
# Off until persist.orinvnc.enable=1 and a password file exist; Tailscale + localhost only.
PRODUCT_PACKAGES += orinvnc
