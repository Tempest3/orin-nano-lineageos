#!/usr/bin/env bash
# ON HOST. Apply orin-lineage source patches to Lineage trees that have no setup script of their own
# (kernel: kernel-setup.sh; mesa: mesa-setup.sh). Idempotent (reverse-check). Content-only changes: no re-analysis.
#   bash orin-lineage/scripts/tree-patches.sh
set -euo pipefail
PROJ=/run/media/tempest3/android_drive/main
LOS=$PROJ/src/lineage
for tree in minigbm-upstream:external/minigbm-upstream t234-common:device/nvidia/t234-common \
            drm_hwcomposer-upstream:external/drm_hwcomposer-upstream Launcher3:packages/apps/Launcher3 \
            frameworks-native:frameworks/native; do
  for p in "$PROJ/orin-lineage/patches/${tree%%:*}"/*.patch; do
    [ -e "$p" ] || continue
    d="$LOS/${tree#*:}"
    if git -C "$d" apply --reverse --check "$p" 2>/dev/null; then echo "already applied: ${p##*/}"
    else git -C "$d" apply "$p" && echo "applied: ${p##*/}"; fi
  done
done
