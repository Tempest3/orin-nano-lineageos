#!/usr/bin/env bash
# Install orin-lineage's tegra234 Kleaf glue into $LOS/kernel/platform/kernel-6.18 (idempotent).
#   - vendor/nvidia/tegra234/        our platform package (BUILD generated from tegra-build)
#   - nvidia-build/kleaf/            stand-in for NVIDIA's private package
#   - nvgpu/BUILD.bazel              targets nvgpu's own BUILD references
#   - nvdisplay/{BUILD.bazel,GNUmakefile}  Kleaf package for the open display driver (nvidia{,-modeset,-drm}.ko)
#   - ootm/nvidia-public/scripts/conftest/kleaf-gen.mk + an include of it in the NVIDIA Kleaf Makefiles
# Edits inside synced repos are marked "orin-lineage" and listed by `repo diff`.
set -euo pipefail
. "$(dirname "$0")/env.sh"
O=$PROJ/orin-lineage/kernel
K=$LOS/kernel/platform/kernel-6.18

mkdir -p "$K/vendor/nvidia/tegra234" "$K/nvidia-build/kleaf"
cp "$O/tegra234/build.config.tegra234" "$O/tegra234/tegra234.fragment" "$K/vendor/nvidia/tegra234/"
python3 "$O/gen-tegra234-build.py" "$K/vendor/nvidia/tegra/BUILD.bazel" "$K/vendor/nvidia/tegra234/BUILD.bazel"
cp "$O/nvidia-build/kleaf/BUILD.bazel" "$K/nvidia-build/kleaf/BUILD.bazel"
cp "$O/nvgpu-root/BUILD.bazel" "$K/nvgpu/BUILD.bazel"
cp "$O/nvdisplay/BUILD.bazel" "$O/nvdisplay/GNUmakefile" "$O/nvdisplay/kcfi-core-ignorelist.txt" "$K/nvdisplay/"   # nvdisplay Kleaf package
cp "$O/t23x/BUILD.bazel" "$K/hardware/nvidia/t23x/nv-public/"   # T23x device trees
cp "$O/conftest/kleaf-gen.mk" "$K/ootm/nvidia-public/scripts/conftest/kleaf-gen.mk"

INC='ifeq ($(CONFIG_TEGRA_KLEAF_BUILD),y)
include $(ROOT_DIR)/ootm/nvidia-public/scripts/conftest/kleaf-gen.mk # orin-lineage
endif
'
for mk in ootm/nvidia-public/Makefile.kleaf nvgpu/drivers/gpu/nvgpu/Makefile.kleaf hwpm/drivers/tegra/hwpm/Makefile; do
  f=$K/$mk
  grep -q 'kleaf-gen.mk # orin-lineage' "$f" && continue
  python3 - "$f" "$INC" <<'PY'
import sys
p, inc = sys.argv[1], sys.argv[2]
lines = open(p).read().split("\n")
i = 0
while i < len(lines) and (lines[i].startswith("#") or not lines[i].strip()):   # after the license header
    i += 1
lines[i:i] = inc.rstrip("\n").split("\n") + [""]
open(p, "w").write("\n".join(lines))
PY
  echo "patched $mk"
done
# NVIDIA's layout has the kernel one level below the workspace root ($(KERNEL_SRC)/../hwpm, $(OUT_DIR)/../hwpm);
# ours is vendor/nvidia/kernel. Kleaf exports ROOT_DIR (workspace) and COMMON_OUT_DIR (module outputs live there).
for mk in ootm/nvidia-public/Makefile.kleaf nvgpu/drivers/gpu/nvgpu/Makefile.kleaf; do
  sed -i -e 's|$(KERNEL_SRC)/\.\./|$(ROOT_DIR)/|g' -e 's|$(OUT_DIR)/\.\./|$(COMMON_OUT_DIR)/|g' "$K/$mk"
done
# nvidia-oot's BUILD globs header dirs that no longer exist (e.g. drivers/gpu/host1x/include) → allow empty.
python3 - "$K/ootm/nvidia-public/BUILD.bazel" <<'PY'
import re, sys
p = sys.argv[1]; s = open(p).read()
n = re.sub(r"glob\(\[([^\]]*)\]\)", r"glob([\1], allow_empty = True)  # orin-lineage", s)
if n != s:
    open(p, "w").write(n); print("patched ootm/nvidia-public/BUILD.bazel (allow_empty globs)")
PY
# Drivers not used on Orin dev kits that don't compile against 6.18 (NVIDIA targets 6.8 on L4T): drop their
# obj-m lines and their outs from nvidia-oot's BUILD. Format: <Makefile>|<obj-m line>|<outs path prefix>
python3 - "$K/ootm/nvidia-public" <<'PY'
import sys
root = sys.argv[1]
DROP = [
    ("Makefile", "obj-m += sound/soc/tegra/", "sound/soc/tegra/"),            # APE/ASoC (HDMI audio = in-tree hda)
    ("Makefile", "obj-m += sound/soc/tegra-virt-alt/", "sound/soc/tegra-virt-alt/"),   # hypervisor audio
    ("drivers/Makefile", "obj-m += block/tegra_virt_storage/", "drivers/block/tegra_virt_storage/"),  # hypervisor
    ("drivers/crypto/Makefile", "obj-m += tegra-nvvse-cryptodev.o", "drivers/crypto/tegra-nvvse-cryptodev"),
    ("drivers/crypto/Makefile", "obj-m += nvvse/", "drivers/crypto/nvvse/"),
    ("drivers/crypto/Makefile", "obj-m += tegra-hv-vse-safety.o", "drivers/crypto/tegra-hv-vse-safety"),  # hypervisor
    ("drivers/gpio/Makefile", "obj-m += gpio-max77851.o", "drivers/gpio/gpio-max77851"),   # PMIC of other boards
    ("drivers/i2c/busses/Makefile", "obj-m += i2c-nvvrs11.o", "drivers/i2c/busses/i2c-nvvrs11"),  # VRS11 regulator
    ("drivers/mfd/Makefile", "obj-m += max77851.o", "drivers/mfd/max77851"),
    ("drivers/mfd/Makefile", "obj-m += nvidia-vrs-pseq.o", "drivers/mfd/nvidia-vrs-pseq"),
    ("drivers/net/can/Makefile", "obj-m += mttcan/", "drivers/net/can/mttcan/"),     # CAN
    ("drivers/tty/serial/Makefile", "obj-m += wch_35x/", "drivers/tty/serial/wch_35x/"),  # WCH PCIe serial cards
    # Wi-Fi: concord uses in-tree rtw88_8822ce for the dev kit's RTL8822CE (not in nvoot outs anyway).
    ("drivers/net/wireless/realtek/Makefile", "obj-m += rtl8822ce/", "drivers/net/wireless/realtek/rtl8822ce/"),
    ("drivers/net/wireless/realtek/Makefile", "obj-m += rtl8852ce/", "drivers/net/wireless/realtek/rtl8852ce/"),
    # 6.18 API drift in drivers a tablet doesn't need: SHIELD TV remote (timer API), virtual webcam (v4l2_fh_add).
    # MGBE/EQOS MAC of AGX/industrial modules; needs the separate nvethernetrm repo. Orin Nano kit = r8168.
    ("drivers/net/ethernet/nvidia/Makefile", "obj-m += nvethernet/", "drivers/net/ethernet/nvidia/nvethernet/"),
    # Automotive cpuidle driver + cpuidle debug tool: use symbols GKI doesn't export (cpuidle_register, ...).
    ("drivers/cpuidle/Makefile", "obj-m += cpuidle-tegra-auto.o", "drivers/cpuidle/cpuidle-tegra-auto"),
    ("drivers/cpuidle/Makefile", "obj-m += cpuidle-debugfs.o", "drivers/cpuidle/cpuidle-debugfs"),
    # Use symbols GKI doesn't export, and aren't on the Orin Nano kit: emulated host1x (non-Tegra/safety),
    # 2.5GbE r8125 (kit NIC = r8168), hypervisor vsock transport.
    ("drivers/Makefile", "obj-m += gpu/host1x-emu/", "drivers/gpu/host1x-emu/"),
    ("drivers/net/ethernet/realtek/Makefile", "obj-m += r8125/", "drivers/net/ethernet/realtek/r8125/"),
    ("drivers/net/Makefile", "obj-m += nv_vsock_transport.o", "drivers/net/nv_vsock_transport"),
    ("drivers/Makefile", "obj-m += nv-p2p/", "drivers/nv-p2p/"),               # GPUDirect RDMA (mmu_notifier_*)
    ("drivers/pci/controller/Makefile", "obj-m += pcie-tegra-vf.o", "drivers/pci/controller/pcie-tegra-vf"),  # hypervisor
    # T264 (Thor) PCIe RP/EP: not on T234.
    ("drivers/pci/controller/Makefile", "obj-$(CONFIG_PCIE_TEGRA264) += pcie-tegra264.o", "drivers/pci/controller/pcie-tegra264"),
    ("drivers/pci/controller/Makefile", "obj-$(CONFIG_PCIE_TEGRA264_EP) += pcie-tegra264-ep.o", "drivers/pci/controller/pcie-tegra264-ep"),
    ("drivers/video/tegra/Makefile", "obj-m += host/nvdla/", "drivers/video/tegra/host/nvdla/"),   # DLA accelerator
    ("drivers/watchdog/Makefile", "obj-m += watchdog-tegra-t18x.o", "drivers/watchdog/watchdog-tegra-t18x"),  # adjust_resource
    # Camera CDI/ISC GPIO helpers (gpio_device_put not exported). CSI cameras: revisit.
    ("drivers/media/platform/tegra/cdi/Makefile", "obj-m	+= cdi_gpio.o", "drivers/media/platform/tegra/cdi/cdi_gpio"),
    ("drivers/media/platform/tegra/isc/Makefile", "obj-m	+= isc_gpio.o", "drivers/media/platform/tegra/isc/isc_gpio"),
    ("drivers/media/platform/tegra/Makefile", "obj-m += cam_fsync/", "drivers/media/platform/tegra/cam_fsync/"),  # lcm_not_zero
    (None, None, "drivers/bluetooth/realtek/btrtlusb"),   # skipped via NV_OOT_REALTEK_BTUSB_SKIP_BUILD (outs only)
    # Not built on GKI (their Makefiles depend on options GKI lacks: I2C slave, PCI endpoint, ...): outs only.
    (None, None, "drivers/i2c/busses/i2c-tegra-slave-byte"),
    (None, None, "drivers/net/ethernet/microchip/lan743x"),
    (None, None, "drivers/misc/nvscic2c-pcie/nvscic2c-pcie-ep"),
    (None, None, "drivers/pci/endpoint/functions/pci-epf-dma-test"),
    (None, None, "drivers/pci/endpoint/functions/pci-epf-tegra-vnet"),
    ("drivers/hid/Makefile", "obj-m += hid-jarvis-remote.o", "drivers/hid/hid-jarvis-remote"),
    ("drivers/media/platform/tegra/Makefile", "obj-m += v4l2loopback/", "drivers/media/platform/tegra/v4l2loopback/"),
]
build = open(root + "/BUILD.bazel").read().split("\n")
for mk, line, prefix in DROP:
    if mk:
        p = "%s/%s" % (root, mk)
        s = open(p).read().split("\n")
        s = ["# %s  # orin-lineage: dropped" % l if l.strip() == line else l for l in s]
        open(p, "w").write("\n".join(s))
    build = [l for l in build if not l.strip().startswith('"%s' % prefix)]
open(root + "/BUILD.bazel", "w").write("\n".join(build))
print("dropped %d driver groups from nvidia-oot" % len(DROP))
PY
# nvgpu compiles against nvidia-oot headers (-I$(srctree.nvidia)/include, host1x, nvmap) that its BUILD
# doesn't list as srcs (NVIDIA's internal tree presumably isn't sandboxed the same way): add the filegroups.
python3 - "$K/nvgpu/drivers/gpu/nvgpu/BUILD.bazel" <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
if "orin-lineage: nvidia-oot headers" not in s:
    a = '        "//nvgpu:nvgpu.headers",\n'
    assert a in s
    s = s.replace(a, a + "".join('        "//ootm/nvidia-public:%s",  # orin-lineage: nvidia-oot headers\n' % g
                                 for g in ("oot.includes", "host1x.includes", "nvmap.includes",
                                           "virt.tegra.includes", "pci.includes")), 1)
    open(p, "w").write(s); print("patched nvgpu BUILD.bazel (nvidia-oot headers)")
PY
# Source fixes (patches/kernel/<tree>/*.patch), applied once, in order. Idempotent as a series: the last patch that
# reverse-applies marks everything up to it as applied (an earlier patch can fail its own reverse-check when a later
# one edits the same lines, e.g. nvdisplay 0005 under 0010).
for tree in nvidia-oot:ootm/nvidia-public nvgpu:nvgpu nvdisplay:nvdisplay gki:vendor/nvidia/kernel; do
  d="$K/${tree#*:}"
  ps=("$PROJ/orin-lineage/patches/kernel/${tree%%:*}"/*.patch)
  [ -e "${ps[0]}" ] || continue
  last=-1
  for ((i = ${#ps[@]} - 1; i >= 0; i--)); do
    if git -C "$d" apply --reverse --check "${ps[i]}" 2>/dev/null; then last=$i; break; fi
  done
  for ((i = 0; i < ${#ps[@]}; i++)); do
    p=${ps[i]}
    if [ $i -le $last ]; then echo "already applied: ${p##*/}"
    else git -C "$d" apply "$p" && echo "applied: ${p##*/}"; fi
  done
done
echo "kernel glue installed in $K"
