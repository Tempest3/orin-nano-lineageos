# shellcheck shell=bash
# Source inside the lineage-build distrobox (Ubuntu 24.04):  . $PROJ/orin-lineage/scripts/env.sh
# Then: cd $LOS && . build/envsetup.sh && breakfast $ORIN_DEVICE && m -j$J
export PROJ=${PROJ:-/run/media/tempest3/android_drive/main}
export LOS=$PROJ/src/lineage
export PATH=$PROJ/tools/bin:$PATH                       # repo launcher
export GIT_CONFIG_GLOBAL=$PROJ/src/lineage-gitconfig    # identity for repo/git in the tree
export USE_CCACHE=1 CCACHE_EXEC=/usr/bin/ccache CCACHE_DIR=$PROJ/ccache/lineage
export J=${J:-12}                                       # 16 threads / 30 GB RAM host
mkdir -p "$CCACHE_DIR"
# Build target: ORIN_TARGET=headless (default; lineage_orin_nano_headless, plus private/ if present) or standard
# (lineage_orin_nano). Each target has its own output folder (relative to $LOS), so switching targets does not
# re-run the ~58 GB soong analysis; only config changes do, per folder. Then: breakfast $ORIN_DEVICE && m.
export ORIN_TARGET=${ORIN_TARGET:-headless}
case $ORIN_TARGET in
  headless) export ORIN_DEVICE=orin_nano_headless OUT_DIR=out ;;
  standard) export ORIN_DEVICE=orin_nano OUT_DIR=out-standard ;;
  *) echo "env.sh: ORIN_TARGET must be headless or standard, not '$ORIN_TARGET'" >&2; return 1 ;;
esac
