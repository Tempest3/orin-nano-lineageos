#!/usr/bin/env bash
# Install orin-lineage's device tree(s) into $LOS/device (idempotent; a copy, not a symlink: the Android build's
# finders do not follow symlinks out of the source tree).
#   device/nvidia/orin_nano  Jetson Orin Nano dev kit, LineageOS on NVMe with the stock L4T UEFI
set -euo pipefail
. "$(dirname "$0")/env.sh"
rsync -a --delete "$PROJ/orin-lineage/device/nvidia/orin_nano/" "$LOS/device/nvidia/orin_nano/"
echo "installed $LOS/device/nvidia/orin_nano"
