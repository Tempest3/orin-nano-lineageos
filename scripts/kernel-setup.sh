#!/usr/bin/env bash
# Install orin-lineage's tegra234 Kleaf glue into $LOS/kernel/platform/kernel-6.18 (idempotent).
#   - vendor/nvidia/tegra234/        our platform package (BUILD generated from tegra-build)
#   - nvidia-build/kleaf/            stand-in for NVIDIA's private package
#   - nvgpu/BUILD.bazel              targets nvgpu's own BUILD references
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
    ("drivers/misc/Makefile", "obj-m += nvsciipc/", "drivers/misc/nvsciipc/"),       # NvSci (NVIDIA mm stacks)
    ("drivers/net/can/Makefile", "obj-m += mttcan/", "drivers/net/can/mttcan/"),     # CAN
    ("drivers/tty/serial/Makefile", "obj-m += wch_35x/", "drivers/tty/serial/wch_35x/"),  # WCH PCIe serial cards
    # Wi-Fi: concord uses in-tree rtw88_8822ce for the dev kit's RTL8822CE (not in nvoot outs anyway).
    ("drivers/net/wireless/realtek/Makefile", "obj-m += rtl8822ce/", "drivers/net/wireless/realtek/rtl8822ce/"),
    ("drivers/net/wireless/realtek/Makefile", "obj-m += rtl8852ce/", "drivers/net/wireless/realtek/rtl8852ce/"),
]
build = open(root + "/BUILD.bazel").read().split("\n")
for mk, line, prefix in DROP:
    p = "%s/%s" % (root, mk)
    s = open(p).read().split("\n")
    s = ["# %s  # orin-lineage: dropped" % l if l.strip() == line else l for l in s]
    open(p, "w").write("\n".join(s))
    build = [l for l in build if not l.strip().startswith('"%s' % prefix)]
open(root + "/BUILD.bazel", "w").write("\n".join(build))
print("dropped %d driver groups from nvidia-oot" % len(DROP))
PY
echo "kernel glue installed in $K"
