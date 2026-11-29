#!/usr/bin/env bash
# ON HOST. Interim fix, no soong re-analysis: t234-common/vendor/linux-firmware/t234.mk hard-codes
# DOWNSTREAM_BRANCH := r36, so the image ships R36 ga10b GPU firmware, but our nvgpu is L4T rel-39 (boot 18: PMU
# memerr/iopmp illegal access on first GPU power-on). r39/firmware/ga10b = byte-identical to Ubuntu R39.2.2's
# /lib/firmware/nvidia/ga10b. Overwrites the r36 copies (originals kept in $PROJ/src/lineage-fw-r36-orig).
# Proper fix at the next re-analysis: DOWNSTREAM_BRANCH r39 (or PRODUCT_COPY_FILES override in orin_nano device.mk).
#   bash orin-lineage/scripts/gpu-fw-r39.sh        idempotent
set -euo pipefail
PROJ=/run/media/tempest3/android_drive/main
V=$PROJ/src/lineage/vendor/nvidia/t234
BK=$PROJ/src/lineage-fw-r36-orig/ga10b
if [ ! -d "$BK" ]; then mkdir -p "$BK"; cp -a "$V/r36/firmware/ga10b/." "$BK/"; echo "r36 originals saved in $BK"; fi
n=0
for f in "$V"/r39/firmware/ga10b/*; do
  t=$V/r36/firmware/ga10b/${f##*/}
  cmp -s "$f" "$t" || { cp "$f" "$t"; n=$((n + 1)); }
done
echo "ga10b firmware: $n file(s) replaced with r39"
