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
echo "kernel glue installed in $K"
