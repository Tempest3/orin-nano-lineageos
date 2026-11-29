#!/usr/bin/env bash
# ON HOST. Replace Lineage's external/mesa (26.2.x) with our Mesa: the orin-waydroid tree (MR 34914 NVK nvgpu
# backend + patches 0001–00xx, branch nvk-nvgpu-rebased in $PROJ/src/mesa) plus patches/mesa/*.patch (Android glue
# for Lineage 24 + NVK). It is a git worktree of $PROJ/src/mesa, branch lineage-24.
#   bash orin-lineage/scripts/mesa-setup.sh        idempotent
# Lineage's tree is moved OUT of the source tree ($PROJ/src/lineage-mesa-orig), so kati never sees two Android.mk.
# Neither tree has an Android.bp → no soong re-analysis; only kati re-runs on the next build.
# Prerequisite: $PROJ/tools/mesa-native/bin/{mesa_clc,vtn_bindgen2} from this tree (notes/scripts/build-mesa.sh native).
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
for t in mesa_clc vtn_bindgen2; do
  [ -x "$PROJ/tools/mesa-native/bin/$t" ] || { echo "missing $PROJ/tools/mesa-native/bin/$t"; exit 1; }
done
# They are Fedora host builds (linked to the host's libLLVM.so.23.1); the build runs in the Ubuntu distrobox →
# wrappers that run them on the host (distrobox-host-exec keeps the working directory; paths are the same).
W=$PROJ/tools/mesa-native/hostwrap; mkdir -p "$W"
for t in mesa_clc vtn_bindgen2; do
  # Absolute path + own PATH: the AOSP build's PATH does not reach /usr/bin tools (exit 127 inside the build).
  printf '#!/bin/sh\nPATH=/usr/bin:/bin; export PATH\nexec /usr/bin/distrobox-host-exec %s "$@"\n' "$PROJ/tools/mesa-native/bin/$t" > "$W/$t"; chmod +x "$W/$t"
done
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
