#!/usr/bin/env bash
# Fetch device dependencies (roomservice) for a target and select it. Run inside the lineage-build distrobox.
#   scripts/breakfast.sh [device]   (default concord)
set -euo pipefail
. "$(dirname "$0")/env.sh"
ccache -M 100G >/dev/null
cd "$LOS"
set +u; . build/envsetup.sh; breakfast "${1:-concord}"
