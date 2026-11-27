# orin-lineage

LineageOS (lineage-24.0) natively on the **NVIDIA Jetson Orin Nano** dev kit, with GPU acceleration through
Mesa NVK on NVIDIA's `nvgpu` driver + Zink. A separate effort from
[orin-waydroid](https://github.com/Tempest3/Orin-Waydroid); it borrows that project's Mesa patches.

Base: LineageOS `concord` (AGX Orin): kernel 6.18 GKI + nvgpu (L4T r39.2) + Mesa graphics. Concord's Mesa has no
nvgpu backend; this project adds an Orin Nano variant and our Mesa (MR 34914 + patches 0001–0032).

Status: planning. Layout (planned): `manifests/` (repo local_manifests), `device/` (Orin Nano variant), `patches/`
(per-project patches against lineage-24.0), `scripts/` (build env, sync, build, flash).
