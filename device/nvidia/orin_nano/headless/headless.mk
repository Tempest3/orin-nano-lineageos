#
# Copyright (C) 2026 orin-lineage
#
# SPDX-License-Identifier: Apache-2.0
#

# Headless layer ("Headless Phone Control", lineage_orin_nano_headless): the Jetson runs as a remote-controlled
# phone. Display mode "auto" (drm_hwcomposer-upstream 0004): a monitor connected when the composer starts gives
# a monitor session, otherwise the headless display (0003). persist.vendor.hwc.drm.force_headless=1 set on the
# device still forces headless (notes: roadmap Phase 5 "First-boot access without adb").

# Headless display mode, density and the phone-style navigation (init.orin_headless.rc).
PRODUCT_COPY_FILES += \
    device/nvidia/orin_nano/headless/init.orin_headless.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.orin_headless.rc

# orinvnc: native VNC server (vnc/; LibVNCServer from external/libvncserver, local manifest orin-vnc.xml), on from
# the first boot: default login tempest3 / Orin-Lineage-VNC, LAN access on, limited control until the user changes
# the password and turns LAN access off (Remote access settings app). Notes: findings/first-boot-access.md.
PRODUCT_PACKAGES += \
    orinvnc \
    OrinRemoteAccess

PRODUCT_SYSTEM_EXT_PROPERTIES += \
    persist.orinvnc.enable=1
