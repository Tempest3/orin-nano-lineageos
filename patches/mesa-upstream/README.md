# Mesa NVK/NAK patches offered upstream

Performance patches for NVK on nvgpu (Tegra) and for NAK (sm70+), written
on a Jetson Orin Nano (GA10B). They are part of the Mesa tree this project
builds, but they are not applied by `scripts/mesa-setup.sh`: that tree is
branch `nvk-nvgpu-rebased` (Mesa main 27.0.0-devel, base commit
edce88a39ed from 2026-11-25, plus Mesa MR 34914 and our nvgpu fixes), and
these files are copies of three of its commits, published for review.

Verified: they apply with `git am`, in this order, on our branch up to
"nvkmd/nvgpu: enable ZCULL" (patch 0025), i.e. without the NVK compression
patches 0027-0031. Not yet tested on top of LineageOS Gerrit change
517591 (Mesa 26.2.3).

| File | Subject |
|---|---|
| 0026-nak-reuse-legalizer-copies-of-immediates-cbufs-withi.patch | nak: reuse legalizer copies within a block |
| 0032-nak-sm70-set-operand-reuse-flags-keep-issuing-yield-.patch | nak/sm70: set reuse flags, opt-in yield bit |
| 0033-nvk-nvgpu-don-t-serialize-CPU-and-GPU-on-syncpoint-w.patch | nvk/nvgpu: stop serializing CPU and GPU on waits |
