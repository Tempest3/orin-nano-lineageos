#!/usr/bin/env bash
# Install orin-lineage's device tree(s) into $LOS/device (idempotent; a copy, not a symlink: the Android build's
# finders do not follow symlinks out of the source tree).
#   device/nvidia/orin_nano  Jetson Orin Nano dev kit, LineageOS on NVMe with the stock L4T UEFI
set -euo pipefail
. "$(dirname "$0")/env.sh"
rsync -a --delete "$PROJ/orin-lineage/device/nvidia/orin_nano/" "$LOS/device/nvidia/orin_nano/"
echo "installed $LOS/device/nvidia/orin_nano"
# Source fixes for other Lineage projects (patches/lineage/<project path>/*.patch), applied once (reverse-check
# makes this idempotent; `repo sync` would drop them, so rerun this script after syncing).
# Any depth: patches/lineage/external/efivar/, patches/lineage/hardware/linaro/libpm/, ...
find "$PROJ"/orin-lineage/patches/lineage -name '*.patch' | sort | while read -r p; do
  d=${p%/*}; d="$LOS/${d#"$PROJ"/orin-lineage/patches/lineage/}"
  if git -C "$d" apply --reverse --check "$p" 2>/dev/null; then echo "already applied: ${p#"$PROJ"/orin-lineage/patches/lineage/}"
  else git -C "$d" apply "$p" && echo "applied: ${p#"$PROJ"/orin-lineage/patches/lineage/}"; fi
done
