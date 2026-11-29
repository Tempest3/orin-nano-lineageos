#!/usr/bin/env bash
# ON HOST. Replace Lineage's external/mesa (26.2.x) with our Mesa: the orin-waydroid tree (MR 34914 NVK nvgpu
# backend + patches 0001–00xx, branch nvk-nvgpu-rebased in $PROJ/src/mesa) plus patches/mesa/*.patch (Android glue
# for Lineage 24 + NVK). It is a git worktree of $PROJ/src/mesa, branch lineage-24.
#   bash orin-lineage/scripts/mesa-setup.sh        idempotent
# Lineage's tree is moved OUT of the source tree ($PROJ/src/lineage-mesa-orig), so kati never sees two Android.mk.
# Neither tree has an Android.bp → no soong re-analysis; only kati re-runs on the next build.
# Also builds the host tools it needs into $PROJ/tools: mesa-native-ubuntu (mesa_clc, vtn_bindgen2), bindgen, cbindgen.
set -euo pipefail
PROJ=/run/media/tempest3/android_drive/main
MESA=$PROJ/src/mesa
DST=$PROJ/src/lineage/external/mesa
ORIG=$PROJ/src/lineage-mesa-orig
BR=lineage-24
BASE=nvk-nvgpu-rebased
PATCHES=$PROJ/orin-lineage/patches/mesa

if [ -f "$DST/.git" ] && grep -q "$MESA/.git/worktrees" "$DST/.git"; then
  echo "external/mesa is already our worktree ($(git -C "$DST" log --oneline -1 | cut -c1-70))"
else
  if [ -e "$DST" ]; then
    [ -e "$ORIG" ] && { echo "$ORIG exists but external/mesa is not our worktree: check by hand"; exit 1; }
    echo "moving Lineage's external/mesa ($(cat "$DST/VERSION")) to $ORIG"
    mv "$DST" "$ORIG"
  fi
  # The Lineage tree is on another filesystem (SSD): worktree move can't cross it → remove + re-add (branch kept).
  old=$(git -C "$MESA" worktree list | awk -v b="[$BR]" '$3 == b {print $1}')
  [ -n "$old" ] && git -C "$MESA" worktree remove "$old"
  if git -C "$MESA" rev-parse -q --verify "refs/heads/$BR" >/dev/null; then
    git -C "$MESA" worktree add "$DST" "$BR"
  else
    git -C "$MESA" worktree add -b "$BR" "$DST" "$BASE"
    git -C "$DST" -c user.name=tempest3 -c user.email=konrad_f22@hotmail.com am -q "$PATCHES"/*.patch
  fi
fi
# Offline Rust crates (meson wraps; untracked in git) from the main tree.
for d in "$MESA"/subprojects/packagecache "$MESA"/subprojects/*-[0-9]*/; do
  d=${d%/}; [ -e "$DST/subprojects/$(basename "$d")" ] || cp -a "$d" "$DST/subprojects/"
done
# mesa_clc + vtn_bindgen2 built from THIS tree inside the Ubuntu build container (Ubuntu LLVM 18). The AOSP build
# runs commands as "nobody" in a sandbox: Fedora host builds (host libLLVM) and distrobox-host-exec both fail there.
N=$PROJ/tools/mesa-native-ubuntu
if [ ! -x "$N/bin/mesa_clc" ] || [ ! -x "$N/bin/vtn_bindgen2" ]; then
  printf "[binaries]\nllvm-config = '/usr/bin/llvm-config-18'\n" > "$PROJ/build/mesa-native-ubuntu.ini"
  distrobox enter lineage-build -- bash -c "set -e; export PATH=/usr/bin:/bin
    sudo -n apt-get install -y -q llvm-18-dev libclang-18-dev clang-18 libclc-18-dev libclc-18 libllvmspirvlib-18-dev \
      spirv-tools bison flex python3-yaml python3-ply pkg-config zlib1g-dev libexpat1-dev >/dev/null
    $PROJ/src/lineage/prebuilts/mesa-build-dep/bin/meson setup --wipe $PROJ/build/mesa-native-ubuntu $MESA \
      --native-file $PROJ/build/mesa-native-ubuntu.ini --prefix=$N -Dbuildtype=release -Dmesa-clc=enabled \
      -Dinstall-mesa-clc=true -Dmesa-clc-bundle-headers=auto -Dgallium-drivers= -Dvulkan-drivers= -Dplatforms= \
      -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dllvm=enabled \
      -Dshared-llvm=enabled -Dvalgrind=disabled -Dlibunwind=disabled -Dzstd=disabled >/dev/null
    ninja -C $PROJ/build/mesa-native-ubuntu && ninja -C $PROJ/build/mesa-native-ubuntu install >/dev/null"
fi
# bindgen-cli 0.72.1 (AOSP's prebuilt 0.72.0 is on Mesa's known-buggy list), built with our cargo; runtime libclang = AOSP's.
if [ ! -x "$PROJ/tools/bindgen/bin/bindgen" ]; then
  T=$PROJ/tools
  distrobox enter lineage-build -- bash -c "export RUSTUP_HOME=$T/rustup CARGO_HOME=$T/cargo PATH=$T/cargo/bin:\$PATH; cargo install --locked --root $T/bindgen bindgen-cli@0.72.1"
fi
if [ ! -x "$PROJ/tools/bindgen/bin/cbindgen" ]; then   # NVK's nil (cbindgen 0.29.4 = what Fedora ships)
  T=$PROJ/tools
  distrobox enter lineage-build -- bash -c "export RUSTUP_HOME=$T/rustup CARGO_HOME=$T/cargo PATH=$T/cargo/bin:\$PATH; cargo install --locked --root $T/bindgen cbindgen@0.29.4"
fi
echo "external/mesa: $(cat "$DST/VERSION"), $(git -C "$DST" log --oneline -1 | cut -c1-70)"
