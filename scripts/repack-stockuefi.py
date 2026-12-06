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
--drive sd: the same for an install on the microSD card, written as <out>/boot-stockuefi-sd.img and
<out>/recovery-stockuefi-sd.img. Only the boot device differs (SD controller 3400000.mmc, whose driver
sdhci-tegra is a first-stage module): first-stage init and ueventd create /dev/block/by-name only for the boot
device, so the M.2 and the card can carry the same partition names. Both variants set androidboot.orin_drive
(nvme|sd → ro.boot.orin_drive) so rc scripts can tell which drive booted.

usage: repack-stockuefi.py <PRODUCT_OUT> <out dir> [--selinux enforcing|permissive] [--drive nvme|sd]
"""
import argparse
import os
import struct
import subprocess
import sys

PAGE = 4096  # fixed page size of boot/vendor_boot v3+

# ANDROID_BOOTARGS from hardware/nvidia/t23x/nv-public/include/platforms/dt-bindings/tegra234-android-bootargs.h
BASE_CMDLINE = ("bootconfig console=ttyTCU0,115200 rootfstype=ext4 mminit_loglevel=4 loop.max_part=7 "
                "firmware_class.path=/vendor/firmware rtw88_pci.disable_aspm=1")
# rtw88_pci.disable_aspm=1: the M.2 RTL8822CE (rtw88) wedged after a Passpoint ANQP off-channel query in boot 38
# (every scan EBUSY, connects time out) with 302 correctable PCIe RxErr on its link; ASPM is its known weak spot.
# Bring-up without a serial console: reboot 10 s after a kernel panic (instead of hanging) so the log survives in
# RAM (ramoops_carveout in the L4T DTB, CONFIG_PSTORE_RAM=y) and the next boot (Ubuntu on the SD, BootNext was
# used up) can read it from /sys/fs/pstore. A power cut loses it.
# printk.devkmsg=on: /dev/kmsg is rate-limited to 10 lines per 5 s, which dropped first-stage init's error (boot 1).
# Bring-up options (no serial console). History in notes/docs/findings/lineage-concord.md (boots 1-13); dropped
# once ruled out: pd_ignore_unused, clk_ignore_unused, kvm-arm.mode=nvhe (no effect on the DCE timeout), the NMI
# hard-lockup set (the userspace reboot timer works), the clk trace (all display clocks hardware-enabled).
#   softlockup_panic/hung_task_panic: a hang still reboots with the log kept in ramoops.
#   NVreg_ResmanDebugLevel=0 + log_buf_len: NVIDIA RM info messages, kept in the log.
#   boot 14: kprobes on the BPMP reset ops (display resets: nvdisplay 16, dpaux0 8, dsi_core 3, mipi_cal 37) with a
#   stack per event; orin_debug_dump copies /sys/kernel/tracing/trace to /metadata at ~25 s.
#   nvidia.skip_uefi_console=1 (patch nvdisplay/0003): RM ignores the console UEFI lit (DP plugged at power-on).
DEBUG_CMDLINE = ("panic=10 printk.devkmsg=on softlockup_panic=1 hung_task_panic=1"
                 " nvidia.NVreg_ResmanDebugLevel=0 log_buf_len=16M"
                 " kprobe_event=p:rst_module,tegra_bpmp_reset_module,id=%x1:u32;"
                 "p:rst_assert,tegra_bpmp_reset_assert,id=%x1:u32;"
                 "p:rst_deassert,tegra_bpmp_reset_deassert,id=%x1:u32"
                 " trace_options=stacktrace trace_buf_size=16M"
                 " print-fatal-signals=1")  # boot 70: pc/regs of the zygote64 SIGSEGV into dmesg
# drm.debug=0x16 dropped after boot 31: once frames commit it floods printk (~400 lines per 0.25 s, ramoops console)
# and boots 30/31 froze hard ~1-2 min after boot_completed (softlockup/hung_task panics never fired).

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
    "androidboot.orin_drive": "nvme",
    # Opt-in debug auto-reboot: "androidboot.orin_dbg_reboot": "<s>" makes the debug service (concord rc patch
    # 0002) dump state and reboot after <s> seconds. Off since boot 55: the device runs 24/7 (a 900 s timer cut
    # the boot 54 game session); hard hangs are covered by the Tegra watchdog (orin_watchdogd).
}
# --drive sd: boot device = the microSD controller (SDMMC1, /sys/block/mmcblk0 → bus@0/3400000.mmc)
SD_BOOTCONFIG = {"androidboot.boot_devices": "bus@0/3400000.mmc", "androidboot.orin_drive": "sd",
                 # SD test boots: dump logs to /metadata and reboot after 15 min (the one-time BootNext=SD is
                 # used up, so the reboot lands on the M.2). Boot 70 hung unreachable until a power cut.
                 "androidboot.orin_dbg_reboot": "900"}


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
    ap.add_argument("--drive", choices=["nvme", "sd"], default="nvme")
    a = ap.parse_args()
    sfx = "-sd" if a.drive == "sd" else ""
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
    kpath = os.path.join(a.out, "Image" + sfx)
    with open(kpath, "wb") as f:
        f.write(kernel)
    mkbootimg = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "src", "lineage",
                             "system", "tools", "mkbootimg", "mkbootimg.py")
    for name, normal in (("boot-stockuefi%s.img" % sfx, True), ("recovery-stockuefi%s.img" % sfx, False)):
        params = parse_bootconfig(vendor_bc)
        params.update(BOOTCONFIG)
        if a.drive == "sd":
            params.update(SD_BOOTCONFIG)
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
