#!/usr/bin/env python3
"""Repack a LineageOS build (boot v4 + init_boot + vendor_boot) into Android boot images the *stock* L4T UEFI boots.

The stock L4TLauncher boots an Android image from a `kernel_a` partition through edk2 AndroidBootImgLib, which
understands boot header v0-v2 only: one kernel, one ramdisk, a 512-byte cmdline, no vendor_boot/init_boot, no
bootconfig section. So we do what a v4 bootloader would do and bake the result into a v0 image:
  kernel   = boot.img kernel (GKI Image, EFI stub)
  ramdisk  = vendor_boot ramdisk (all fragments, as loaded for a normal boot) ++ init_boot generic ramdisk
             ++ bootconfig trailer (vendor_boot bootconfig + ours; kernel finds it at the end of the initrd)
  cmdline  = NVIDIA's ANDROID_BOOTARGS (t23x tegra234-android-bootargs.h) + vendor_boot cmdline + boot cmdline
The DTB is not in the image: L4TLauncher takes it from kernel-dtb_a (the stock nv-super DTB).

Outputs <out>/boot-stockuefi.img (normal boot) and <out>/recovery-stockuefi.img (same, without
androidboot.force_normal_boot=1: first-stage init then starts the recovery in the vendor ramdisk).

usage: repack-stockuefi.py <PRODUCT_OUT> <out dir> [--selinux enforcing|permissive]
"""
import argparse
import os
import struct
import subprocess
import sys

PAGE = 4096  # fixed page size of boot/vendor_boot v3+

# ANDROID_BOOTARGS from hardware/nvidia/t23x/nv-public/include/platforms/dt-bindings/tegra234-android-bootargs.h
BASE_CMDLINE = ("bootconfig console=ttyTCU0,115200 rootfstype=ext4 mminit_loglevel=4 loop.max_part=7 "
                "firmware_class.path=/vendor/firmware")
# Bring-up without a serial console: reboot 10 s after a kernel panic (instead of hanging) so the log survives in
# RAM (ramoops_carveout in the L4T DTB, CONFIG_PSTORE_RAM=y) and the next boot (Ubuntu on the SD, BootNext was
# used up) can read it from /sys/fs/pstore. A power cut loses it.
# printk.devkmsg=on: /dev/kmsg is rate-limited to 10 lines per 5 s, which dropped first-stage init's error (boot 1).
# softlockup_panic=1: a CPU stuck in the kernel panics (→ reboot, log kept) instead of hanging (boot 6 hung).
# pd_ignore_unused: keep power domains the firmware left on. The display's "disp" domain was switched off as unused
# at 3 s; on L4T HDMI audio (3510000.hda, same domain) keeps it on, but on Android snd-hda-tegra binds only at
# ~34 s, after nvidia's DCE read display registers (boot 5: dce-fabric TIMEOUT_ERR @0x1380c01c). Test, not the fix.
# hung_task_panic (120 s in D state) + hardlockup_panic (perf NMI detector needs gicv3 pseudo-NMI): boot 8 hung
# past the userspace reboot timer and the power cut lost its log.
DEBUG_CMDLINE = ("panic=10 printk.devkmsg=on softlockup_panic=1 pd_ignore_unused hung_task_panic=1"
                 " hardlockup_panic=1 nmi_watchdog=1 irqchip.gicv3_pseudo_nmi=1"
                 # boot 10: keep firmware-enabled clocks (display) on, together with the sync unpowergate fix
                 " clk_ignore_unused"
                 # boot 11: RM info-level messages (clock/reset/DCE steps) + a big enough log buffer to keep them
                 " nvidia.NVreg_ResmanDebugLevel=0 log_buf_len=16M"
                 # boot 12: GKI defaults to protected KVM (pKVM); L4T runs without it. Last kvm-arm.mode= wins.
                 " kvm-arm.mode=nvhe"
                 # boot 13: who turns the HDMI (sor0/sf0) clocks off before nvidia loads? Boot-time clk trace with a
                 # stack per disable; orin_debug_dump copies /sys/kernel/tracing/trace to /metadata at ~25 s.
                 " trace_event=clk:clk_disable,clk:clk_unprepare,clk:clk_set_parent trace_trigger=clk_disable.stacktrace"
                 " trace_buf_size=16M")

# ANDROID_BOOTCONFIG from the same header, adapted: hardware = concord's init table name for the Orin Nano
# (fstab.arvala, init.arvala.rc), boot device = the NVMe's PCIe controller (C4, 14160000.pcie) instead of eMMC.
BOOTCONFIG = {
    "androidboot.hardware": "arvala",
    "androidboot.boot_devices": "bus@0/14160000.pcie",
    "androidboot.hypervisor": "disabled",
    "androidboot.xudc": "3550000.usb",
    "androidboot.slot_suffix": "_a",
    "androidboot.verifiedbootstate": "orange",   # no verified boot with the stock firmware (unlocked device)
    "androidboot.vbmeta.device_state": "unlocked",
}


def rd(path):
    with open(path, "rb") as f:
        return f.read()


def pages(n, page=PAGE):
    return (n + page - 1) // page


def cstr(b):
    return b.split(b"\0", 1)[0].decode()


def parse_boot(img):
    # boot_img_hdr_v4: magic[8] kernel_size ramdisk_size os_version header_size reserved[4] header_version
    #                  cmdline[1536] signature_size
    if img[:8] != b"ANDROID!":
        sys.exit("boot image: bad magic")
    kernel_size, ramdisk_size, _osv, _hs = struct.unpack_from("<4I", img, 8)
    (ver,) = struct.unpack_from("<I", img, 40)
    if ver < 3:
        sys.exit("boot image: header v%d, expected v3/v4" % ver)
    cmdline = cstr(img[44:44 + 1536])
    k0 = PAGE
    r0 = k0 + pages(kernel_size) * PAGE
    return img[k0:k0 + kernel_size], img[r0:r0 + ramdisk_size], cmdline


def parse_vendor_boot(img):
    # vendor_boot_img_hdr_v4: magic[8] header_version page_size kernel_addr ramdisk_addr vendor_ramdisk_size
    #   cmdline[2048] tags_addr name[16] header_size dtb_size dtb_addr(u64)
    #   vendor_ramdisk_table_size vendor_ramdisk_table_entry_num vendor_ramdisk_table_entry_size bootconfig_size
    if img[:8] != b"VNDRBOOT":
        sys.exit("vendor_boot: bad magic")
    ver, page, _ka, _ra, vr_size = struct.unpack_from("<5I", img, 8)
    # unlike boot v3+, vendor_boot keeps a page_size field (BOARD_KERNEL_PAGESIZE, default 2048): use it
    if ver != 4 or page not in (2048, 4096, 16384):
        sys.exit("vendor_boot: header v%d page %d, expected v4 with page 2048/4096/16384" % (ver, page))
    o = 28
    cmdline = cstr(img[o:o + 2048]); o += 2048
    o += 4 + 16  # tags_addr, name
    hdr_size, dtb_size = struct.unpack_from("<2I", img, o); o += 8 + 8
    tbl_size, _n, _es, bc_size = struct.unpack_from("<4I", img, o)
    vr0 = pages(hdr_size, page) * page
    dtb0 = vr0 + pages(vr_size, page) * page
    tbl0 = dtb0 + pages(dtb_size, page) * page
    bc0 = tbl0 + pages(tbl_size, page) * page
    return img[vr0:vr0 + vr_size], cmdline, img[bc0:bc0 + bc_size].decode()


def bootconfig_trailer(params):
    """Linux bootconfig appended to the initrd: data, u32 size, u32 checksum (byte sum), "#BOOTCONFIG\\n"."""
    data = "".join("%s = \"%s\"\n" % kv for kv in params.items()).encode() + b"\0"
    data += b"\0" * (-len(data) % 4)
    return data + struct.pack("<2I", len(data), sum(data) & 0xFFFFFFFF) + b"#BOOTCONFIG\n"


def parse_bootconfig(text):
    out = {}
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        k, _, v = line.partition("=")
        out[k.strip()] = v.strip().strip('"')
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("product_out")
    ap.add_argument("out")
    ap.add_argument("--selinux", choices=["enforcing", "permissive"], default="permissive")
    a = ap.parse_args()
    po = a.product_out
    kernel, boot_rd, boot_cmd = parse_boot(rd(os.path.join(po, "boot.img")))
    if boot_rd:
        sys.exit("boot.img has a ramdisk (expected it in init_boot)")
    _k, generic_rd, _c = parse_boot(rd(os.path.join(po, "init_boot.img")))
    vendor_rd, vendor_cmd, vendor_bc = parse_vendor_boot(rd(os.path.join(po, "vendor_boot.img")))
    cmdline = " ".join(x for x in (BASE_CMDLINE, DEBUG_CMDLINE, vendor_cmd, boot_cmd) if x)
    if len(cmdline) >= 512:
        sys.exit("cmdline is %d bytes, v0 header holds 511: %s" % (len(cmdline), cmdline))

    os.makedirs(a.out, exist_ok=True)
    kpath = os.path.join(a.out, "Image")
    with open(kpath, "wb") as f:
        f.write(kernel)
    mkbootimg = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "src", "lineage",
                             "system", "tools", "mkbootimg", "mkbootimg.py")
    for name, normal in (("boot-stockuefi.img", True), ("recovery-stockuefi.img", False)):
        params = parse_bootconfig(vendor_bc)
        params.update(BOOTCONFIG)
        if a.selinux == "permissive":
            params["androidboot.selinux"] = "permissive"
        if normal:
            params["androidboot.force_normal_boot"] = "1"
        rpath = os.path.join(a.out, name + ".ramdisk")
        with open(rpath, "wb") as f:
            f.write(vendor_rd + generic_rd + bootconfig_trailer(params))
        subprocess.run([sys.executable, mkbootimg, "--header_version", "0", "--kernel", kpath,
                        "--ramdisk", rpath, "--cmdline", cmdline, "-o", os.path.join(a.out, name)], check=True)
        os.unlink(rpath)
        print("%s: kernel %d, ramdisk %d (vendor %d + generic %d + bootconfig), %d bytes total"
              % (name, len(kernel), len(vendor_rd) + len(generic_rd), len(vendor_rd), len(generic_rd),
                 os.path.getsize(os.path.join(a.out, name))))
        print("  bootconfig: " + " ".join("%s=%s" % kv for kv in params.items()))
    os.unlink(kpath)
    print("cmdline (%d bytes): %s" % (len(cmdline), cmdline))


if __name__ == "__main__":
    main()
