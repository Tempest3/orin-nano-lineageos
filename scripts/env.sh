# shellcheck shell=bash
# Source inside the lineage-build distrobox (Ubuntu 24.04):  . $PROJ/orin-lineage/scripts/env.sh
# Then: cd $LOS && . build/envsetup.sh && breakfast concord && m -j$J
export PROJ=${PROJ:-/run/media/tempest3/android_drive/main}
export LOS=$PROJ/src/lineage
export PATH=$PROJ/tools/bin:$PATH                       # repo launcher
export GIT_CONFIG_GLOBAL=$PROJ/src/lineage-gitconfig    # identity for repo/git in the tree
export USE_CCACHE=1 CCACHE_EXEC=/usr/bin/ccache CCACHE_DIR=$PROJ/ccache/lineage
export J=${J:-12}                                       # 16 threads / 30 GB RAM host
mkdir -p "$CCACHE_DIR"
