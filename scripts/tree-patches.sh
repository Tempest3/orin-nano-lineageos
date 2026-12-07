#!/usr/bin/env bash
# ON HOST. Apply orin-lineage source patches to Lineage trees that have no setup script of their own
# (kernel: kernel-setup.sh; mesa: mesa-setup.sh). Idempotent (reverse-check). Content-only changes: no re-analysis.
#   bash orin-lineage/scripts/tree-patches.sh
set -euo pipefail
PROJ=/run/media/tempest3/android_drive/main
LOS=$PROJ/src/lineage
for tree in minigbm-upstream:external/minigbm-upstream t234-common:device/nvidia/t234-common \
            drm_hwcomposer-upstream:external/drm_hwcomposer-upstream Launcher3:packages/apps/Launcher3 \
            frameworks-native:frameworks/native frameworks-base:frameworks/base \
            libvncserver:external/libvncserver mainline-common:device/mainline/common \
            system-core:system/core tegra-common:device/nvidia/tegra-common; do
  # Ordered series: a later patch may rewrite lines of an earlier one (minigbm 0004 over 0003), so the
  # earlier one no longer reverse-applies alone. The last patch that reverse-applies marks the series
  # applied up to there; the rest are applied in order (same logic as kernel-setup.sh).
  d="$LOS/${tree#*:}"
  ps=("$PROJ/orin-lineage/patches/${tree%%:*}"/*.patch)
  [ -e "${ps[0]}" ] || continue
  last=-1
  for i in "${!ps[@]}"; do git -C "$d" apply --reverse --check "${ps[$i]}" 2>/dev/null && last=$i; done
  for i in "${!ps[@]}"; do
    p=${ps[$i]}
    if [ "$i" -le "$last" ]; then echo "already applied: ${p##*/}"
    else git -C "$d" apply "$p" && echo "applied: ${p##*/}"; fi
  done
done
