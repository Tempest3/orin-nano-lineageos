# orin-nano-lineageos

LineageOS 24.0 (Android 17) on the **NVIDIA Jetson Orin Nano dev kit** (module p3767-0005 + carrier p3768,
"Super" DTB), with a GPU-accelerated graphics stack:

- **NVK** (Mesa Vulkan) on NVIDIA's **nvgpu** kernel driver (the nvgpu backend from
  [Mesa MR 34914](https://gitlab.freedesktop.org/mesa/mesa/-/merge_requests/34914) plus our fixes), and **Zink**
  for GL/GLES (SurfaceFlinger, apps);
- **minigbm-upstream** gralloc with Mesa's GBM backend (`gbm_mesa`) on the `nvidia-drm` render node;
- upstream **drm_hwcomposer** on **nvidia-drm** (open nvdisplay, 595.108);
- L4T **R39.2** (rel-39) out-of-tree kernel modules (nvidia-oot, nvgpu, hwpm, nvdisplay) on the LineageOS
  android17-6.18 GKI kernel.

Device codename: `orin_nano` (product `lineage_orin_nano`), layered on the LineageOS `concord` tree
(`device/nvidia/concord`, `t234-common`, `tegra-common`). Branch: `debug`.

**Audience.** This README is written for the LineageOS concord maintainer and reviewers, who would maintain anything
from here that gets upstreamed. It explains what the tree inherits from concord, what it overrides, why every patch
exists, what was tested on hardware, and the status of each change. The author contributes patches and testing.

> Status (2026-11-30): a **development build**. Android boots from the NVMe through the *stock* L4T UEFI, with a
> GPU-accelerated display, USB input, Ethernet, Wi-Fi, Google sign-in and the Play Store. SELinux is permissive,
> a bring-up debug rc and DEBUG patches are still in, and there is no fan control or suspend yet. The latest test
> boot (48) shows a display regression that is under investigation. See
> [Open issues](#6-open-issues-and-things-to-test).

---

## Contents

1. [Relationship to concord](#1-relationship-to-concord)
2. [Repository layout](#2-repository-layout)
3. [Patches and changes, by tree](#3-patches-and-changes-by-tree)
4. [What was tested on hardware](#4-what-was-tested-on-hardware)
5. [Upstream candidates (summary)](#5-upstream-candidates-summary)
6. [Open issues and things to test](#6-open-issues-and-things-to-test)
7. [Build and install](#7-build-and-install)

Status legend used below:

| Tag | Meaning |
|---|---|
| **working** | in the current build, tested on hardware, needed |
| **workaround** | works around a bug that needs a real fix elsewhere |
| **debug** | DEBUG/bring-up only; to be dropped |
| **drop?** | probably no longer needed; drop after confirming |
| **upstream → X** | candidate for upstream project X |
| **unverified** | in the build, but its effect is not yet confirmed |

Boot numbers ("boot 37") refer to the project's test-boot log, which is kept in a separate, private notes repo.

---

## 1. Relationship to concord

`orin_nano` follows the `concord_tab` pattern: it inherits concord's `device.mk` and `BoardConfig.mk` and then
overrides. Everything below is in [`device/nvidia/orin_nano/`](device/nvidia/orin_nano).

### Inherited unchanged
- `device/nvidia/concord/device.mk`, `BoardConfig.mk`, `lineage.mk` (T234, GKI 6.18, dynamic partitions, Virtual
  A/B layout, boot control `msc`, `TARGET_GRAPHICS ?= mesa` from tegra-common).
- t234-common / tegra-common / shield-common (rc files, ueventd, firmware extraction, HALs), except where patched
  (see [3.6](#36-devicenvidiat234-common) and [3.7](#37-devicenvidiaconcord)).
- Product: `common_full_tablet_wifionly` (tablet UI, like concord_tab, so the Play Store offers phone/tablet apps).

### Overridden
| What | concord | orin_nano | Why |
|---|---|---|---|
| Reference device / init table | concord | `TARGET_REFERENCE_DEVICE := orin_nano`, own `init_orin_nano.cpp` with concord's three Orin Nano rows (p3767 SKU 3/4/5 → hardware `arvala`) | `TARGET_TEGRA_MODELS` is parsed from the reference device's init; this also keeps concord's `build/tasks` (BUP from AGX DTBs, signed BCTs, flash packages) out of the build |
| Boot path | Lineage edk2 (QSPI flash), boot header v4 | **Stock L4T R39.2.2 UEFI** (QSPI untouched); repacked **header v0** image in NVMe `kernel_a`, DTB in `kernel-dtb_a` | L4TLauncher's fallback boots an Android image through AndroidBootImgLib, which only reads header v0–v2. See [7](#7-build-and-install) |
| AVB | on | `BOARD_AVB_ENABLE := false` | the stock UEFI does not verify Android images |
| fstab | eMMC | NVMe by-name (`androidboot.boot_devices=bus@0/14160000.pcie`), no AVB flags, installed as `fstab.arvala` before the concord inherit (the first `PRODUCT_COPY_FILES` entry wins) | |
| Kernel modules | concord `modules.mk` | own [`modules.mk`](device/nvidia/orin_nano/modules.mk): OOT `host1x`/`tegra-drm` names (no `-next`), without the modules we don't build | a `BOOT_KERNEL_MODULES` entry missing from the dist is a hard error |
| Kernel build | `vendor/nvidia/tegra234` (not public) | our own Kleaf package of that name, generated from tegra-build, see [3.1](#31-kernel-build-glue-kernel) | |
| GPU userspace | Mesa 26.2.3 gallium nouveau+tegra, minigbm `nouveau` | `BOARD_MESA3D_GALLIUM_DRIVERS := zink`, `BOARD_MESA3D_VULKAN_DRIVERS := nouveau` (NVK); our Mesa tree replaces `external/mesa` | concord's stack needs upstream nouveau; this kernel runs nvgpu, and stock Mesa has no nvgpu backend |
| Allocator | minigbm (APEX) | `TARGET_GRAPHICS_ALLOCATOR_HAL := minigbm-upstream`, `TARGET_MINIGBM_PLATFORM := gbm_mesa`, `TARGET_MINIGBM_UPSTREAM_INSIDE_APEX := false` | the APEX namespace can't load NVK's dependencies and ignores `LD_LIBRARY_PATH` (boots 20–27) |
| Vendor props | – | `ro.hardware.vulkan=nouveau`, `debug.mesa.loader.driver.override=zink`, `debug.mesa.nvk.on.nvgpu=1`, `debug.mesa.nvk.i.want.a.broken.vulkan.driver=1` | NVK is non-conformant; the last prop acknowledges that |
| Vulkan feature XMLs | – | level 0, version 1.3, compute 0 | |
| adb | – | `PRODUCT_ADB_KEYS` from a local, gitignored key file | headless bring-up; the key is never committed |
| GApps | – | MindTheGapps `vendor/gapps` (branch `cinnamonbun`, Android 17), inherited at the end of `device.mk` | Play Store |
| OTA assert | `concord,arvala` | `orin_nano,arvala` | |

`arvala` is also the Orin Nano/NX target name in the LineageOS Gerrit topic
[tegra-kernel-c](https://review.lineageos.org/q/topic:tegra-kernel-c). Aligning `orin_nano` with that `arvala`
layout is the natural path to upstreaming; it has not been done yet.

---

## 2. Repository layout

| Path | Contents |
|---|---|
| `device/nvidia/orin_nano/` | the device tree (copied into `$LOS/device/nvidia/orin_nano` by `scripts/device-setup.sh`) |
| `manifests/` | local manifests: `orin-kernel-6.18.xml` (kernel sources), `orin-device.xml` (`external/efivar`, `vendor/gapps`) |
| `kernel/` | Kleaf glue for our `tegra234` kernel package (BUILD files, build.config, conftest fixes, nvdisplay GNUmakefile) |
| `patches/kernel/{nvdisplay,nvgpu,nvidia-oot}/` | kernel module source patches (applied by `scripts/kernel-setup.sh`) |
| `patches/mesa/` | Mesa patches on top of our NVK/nvgpu tree (applied by `scripts/mesa-setup.sh` with `git am`) |
| `patches/minigbm-upstream/`, `patches/t234-common/` | applied by `scripts/tree-patches.sh` |
| `patches/lineage/<project path>/` | other LineageOS projects (concord, efivar, libpm), applied by `scripts/device-setup.sh` |
| `debug/init.concord-debug.rc` | bring-up debug services; `scripts/debug-rc-patch.sh` turns it into concord patch 0002 |
| `scripts/` | build environment, setup scripts and the boot image repack (see [7](#7-build-and-install)) |

Not in this repo: the Mesa base tree (see [3.3](#33-mesa-patchesmesa)), the NVMe install script and the boot logs.

---

## 3. Patches and changes, by tree

### 3.1 Kernel build glue (`kernel/`)
concord's `TARGET_KERNEL_SOURCE := vendor/nvidia/tegra234` is not a public repo, so we assemble it:
`scripts/kernel-setup.sh` generates `vendor/nvidia/tegra234/BUILD.bazel` from LineageOS tegra-build, adds a stand-in
for NVIDIA's private `//nvidia-build/kleaf`, BUILD files for nvgpu, nvdisplay (a GNUmakefile wrapper; it has no
Kleaf rules) and the T23x device trees, and conftest fixes for clang/Kleaf (`kernel/conftest/kleaf-gen.mk`).
Notes:
- Mixed GKI, base kernel untouched (no symbol-list additions). OOT modules that need unexported symbols and aren't
  used on the dev kits are dropped (e.g. cpuidle-tegra-auto, nv-p2p, pcie-tegra-vf, nvdla, nvethernet, r8125,
  NVIDIA's own rtl8822ce/8852ce; the in-tree rtw88 drives the kit's Wi-Fi).
- In-tree `tegra-drm`/`host1x`/`tegra_cec`/`spi-tegra210-quad` clash by name with nvidia-oot's; they are built but
  kept out of the dist (`module_implicit_outs`).
- The DTB (`tegra234-p3768-0000+p3767-0005-nv-super.dtb`) decompiles identical to L4T R39.2.2's.
- The Gerrit topic tegra-kernel-c builds the same stack upstream; once it lands, this glue should be replaced by it.

### 3.2 Kernel module patches (`patches/kernel/`)

| Patch | Why (symptom → cause), evidence | Status |
|---|---|---|
| nvdisplay 0001 kernel-open `-I$(abspath $(obj))` | conftest headers not found with Kleaf's separate module output dir | **working**; the same fix is in Gerrit #515126, rebase onto it when merged |
| nvdisplay 0002 unpowergate with `pm_runtime_get_sync` | DCE register reads before the DISP domain is up (dce-fabric TIMEOUT_ERR). Alone it did not fix the DCE timeout (the real fix was 0005/0010) | **unverified** whether still needed; harmless. upstream → nvidia (nvdisplay) if confirmed |
| nvdisplay 0003 `nvidia.skip_uefi_console` parameter (default off) | bring-up experiment for the DCE timeout (boot 18: did not help) | **drop?** (unused since boot 23) |
| nvdisplay 0004 `mode_valid` returns `enum drm_mode_status` | kCFI panic on the first DP hotplug probe (boot 19) | **working**; upstream → nvidia (open-gpu-kernel-modules) / LineageOS display repo |
| nvdisplay 0005 hold the UEFI boot-fb clocks + DISP power domain during RM init | with DP plugged at power-on, RmInitAdapter failed (DCE timeout). Cause: GKI has no simpledrm, so nothing holds `/chosen/framebuffer`'s 62 clocks and power domain while RM takes over the UEFI console (Ubuntu's simpledrm does). Fixed in boot 23 | **working**; upstream → LineageOS display repo / nvidia (affects any T234 GKI build where UEFI lit the display) |
| nvdisplay 0006 / 0007 / 0009 | log modeset validation failures; tag every nvkms flip-validation `return FALSE` with its line; log HW mode timings | **debug** (drop). 0007 found the root causes of boots 26 and 47 |
| nvdisplay 0008 SDR-EOTF HDR metadata blob is not an HDR override | drm_hwcomposer sets a zeroed `HDR_OUTPUT_METADATA` (EOTF SDR) on non-HDR sinks; nvidia-drm turned any blob into an HDR infoframe → nvkms INVALID_FLIP → every modeset EINVAL (boots 23–26) | **working**; upstream → nvidia / LineageOS display repo. Narrower than Gerrit #515128, which drops the HDR properties |
| nvdisplay 0010 release the held boot-fb clocks after RmInitAdapter | after 0005: signal but black, monitor "Not Optimum Mode" (boots 30–36). Releasing the clocks (as simpledrm does at handover; the domain stays held) fixed it in boot 37. Mechanism not proven | **working**; upstream together with 0005. `nvidia.hold_boot_fb=0/1/2` = off / release (default) / hold forever |
| nvgpu 0001 remove path not `__exit` | GKI modpost section mismatch (fatal) | **working**; upstream → LineageOS nvgpu / nvidia |
| nvgpu 0002 gpccs dump: NULL check before use | kernel panic in `ga10b_gr_falcon_gpccs_dump_stats` when a PMU fault happens before gr init (boot 18; the fault itself was R36 firmware, see 3.6) | **working**; upstream → LineageOS nvgpu / nvidia |
| nvidia-oot 0001 nvmap `MODULE_IMPORT_NS` string form | android17-6.18 exports `close_fd` under `ANDROID_GKI_VFS_internal_...` | **working**; **replace with Gerrit #497188** in the next kernel rebuild (same fix + nvscic2c-pcie) |
| nvidia-oot 0002 real r8168 driver on 6.18, ASPM off | in-tree r8169 hits TX timeouts under load (SMMU faults from the NIC, then `transmit queue 0 timed out`), also with ASPM off. NVIDIA builds r8168 as an empty dummy on Linux ≥ 6.9; the patch builds the real one (EEE ops, no MWI calls), and `modules.mk` loads it instead of r8169 | boots, 1 Gbit/s, short load test OK (build 93); **long test pending** |

### 3.3 Mesa (`patches/mesa/`)
Base tree: Mesa main (`edce88a39ed`) + MR 34914 (NVK nvgpu backend) + the
[orin-waydroid](https://github.com/Tempest3/Orin-Waydroid) Mesa patches 0001–0033 (`patches/mesa` there: dma-buf
import, fence and GPU-L2 fixes, sync_file via `/dev/host1x-fence`, block-linear present, the nvmap free fix, ZCULL,
compression, NAK tuning). That tree already ran Android 13 in Waydroid on the same Jetson (The Tower ~117 FPS at
its 120 FPS setting). The patches below go on top, in a worktree that replaces Lineage's `external/mesa` (26.2.3).
Neither tree has an `Android.bp`, so swapping Mesa only re-runs kati.

| Patch | Why | Status |
|---|---|---|
| 0001–0012 Android build glue | Lineage 24 glue ported to Mesa 27-devel + NVK in the AOSP build: Rust (panic=abort, armv7 triple), bindgen 0.72.1 with AOSP libclang, no ccache or sanity checks in the meson cross files, `-L` symlinks for libc++, native `mesa_clc`/`vtn_bindgen2`, `MESA_VK_LIB_SUFFIX_nouveau` (0012: otherwise the module is `vulkan.` and empty) | **working**; 0008/0009 (native tools built in an Ubuntu container on a Fedora host) are host-specific. Upstream → LineageOS `external/mesa` only if NVK is adopted there, reworked |
| 0013 zink: load the Vulkan ICD directly when `libvulkan.so` isn't loadable | the allocator APEX could not dlopen the loader (boot 20) | **drop?** the allocator now runs outside the APEX |
| 0014 zink: log why the direct ICD load failed | diagnostics for 0013 | **drop?** with 0013 |
| 0015 u_gralloc: `MESA_GRALLOC` env override of the AUTO backend | inside the allocator service, Mesa's IMapper u_gralloc backend asks GraphicBufferMapper for the allocator service from within that service → `gralloc-mapper is missing` abort (boot 28). minigbm 0001 sets `MESA_GRALLOC=fallback` | **working / workaround**; upstream → Mesa (small and generic), or detect the case inside u_gralloc |
| 0016 zink: don't import a sync file into a NULL semaphore | SF SIGSEGV loop when the driver can't create SYNC_FD semaphores (boot 29; the trigger was the missing `/dev/host1x-fence` permission) | **working**; upstream → Mesa (zink) |
| 0017 nvk: DEBUG log ANB imports, linear render copies, last pushes on failure | Android loses stderr, so push dumps were invisible; this found the 0018 bug (boot 44) | **debug** (drop) |
| 0018 nvk: set up the tiled shadow for linear Android native buffers | The Tower (Unity, Vulkan): black screen, then crash. ANB swapchain images (tiling OPTIMAL, gralloc modifier LINEAR) never got their tiled-shadow layout (it was only set up in the `DRM_FORMAT_MODIFIER_EXT` branch of `nvk_image.c`); rendering with depth → shadow copy with row stride 0 → CE launch error 0x4 (SRC_LINE_EXCEEDS_PITCH) → channel killed → DEVICE_LOST loop → OOM → SIGSEGV (boots 40–44). Fixed in boot 45 | **working**; **upstream → Mesa/NVK** (not nvgpu-specific: any linear ANB) |
| 0019 nvk/nvgpu: bound the CPU wait on foreign sync_file imports (100 ms) + fence logging | `nvkmd_nvgpu_sync_import_sync_file` waited forever on a sync_file that isn't a single host1x syncpoint; in boot 46 SF's RenderEngine blocked there. Boot 47 showed that fence was nvidia-drm's out-fence after the wedge (see t234-common 0003), so it was a symptom | **working** as a robustness fix, not a root-cause fix. Real fix: pass foreign sync_files to the submit as a pre-fence instead of waiting on the CPU. Upstream → MR 34914 follow-up |
| 0021 nvk: emulate a second graphics queue for Android (0020 was the dropped thread-affinity patch) | HWUI's skiavk renderer aborts unless the graphics queue family has ≥2 queues; NVK has 1. For the Android framework only, a second queue aliases the first (`vk_queue_set_emulated`). Port of LineageOS Gerrit 517564 | **built, not device-tested**; from the maintainer's chain |
| 0022 nvk/android: support AHardwareBuffer import/export | Skia's Vulkan backends (SurfaceFlinger RenderEngine and HWUI skiavk) abort without `VK_ANDROID_external_memory_android_hardware_buffer`; this was the boot 42 framework crash loop. AHB images get gralloc's layout at bind time as an explicit DRM modifier. Port of Gerrit 517565 (Mauro Rossi), reworked because its deferred-image path never ran. Off switch `debug.mesa.nvk.android.ahb=false` | **built, not device-tested**; feedback for 517565 → maintainer |

### 3.4 minigbm-upstream (`patches/minigbm-upstream/`)

| Patch | Why | Status |
|---|---|---|
| 0001 allocator rc: `setenv MESA_GRALLOC fallback` | pairs with Mesa 0015 (boot 28) | **working / workaround** |
| 0002 gbm_mesa: allocate NVIDIA block-linear for GPU-only RGB buffers | native buffers were all LINEAR (Waydroid's are block-linear): gbm_mesa calls plain `gbm_bo_create`, so zink reallocates exported buffers as LINEAR. NVK then renders through tiled shadows + copy-engine copies, and composition is slow. 0002 calls `gbm_bo_create_with_modifiers2` with `BLOCK_LINEAR_2D(c0,s1,g2,k=0x06,h=5..0)` then LINEAR for non-SW, non-cursor RGB buffers (not R8/GR88), and falls back to `gbm_bo_create` | **working** (boot 46: app/system buffers get modifier `0x0300000000606015`, the cursor stays LINEAR, no alloc or FB errors). Upstream → minigbm, or superseded by the nvmap backend (see 6.1) |

### 3.5 Other LineageOS projects (`patches/lineage/`)

| Patch | Why | Status |
|---|---|---|
| `hardware/linaro/libpm` 0001 thermal AIDL V3 | `check_vintf_all` fails: shipping API 37 → FCM 202604 requires `android.hardware.thermal` ≥ 3; libpm implements V1. Bumps to V3; the new methods return `EX_UNSUPPORTED_OPERATION` | **working** (build fix). Upstream → LineageOS libpm, unless concord ships another thermal HAL |
| `external/efivar` 0001 makeguids alloc size | clang `-Walloc-size` error with Lineage 24.0's clang (`malloc(1)` for a struct). efivar comes from `lineage-23.2` via our local manifest (needed by `nv_bootloader_payload_updater-efi`; no 24.0 branch yet) | **working**; upstream → LineageOS efivar |

### 3.6 `device/nvidia/t234-common`

| Patch / change | Why | Status |
|---|---|---|
| 0001 ueventd: `/dev/host1x-fence 0666` | NVK converts syncpoint fences ↔ sync_file through NVIDIA's OOT host1x-fence driver; the node was root 0600, so NVK silently lost SYNC_FD support → SF crash in Zink (boot 29). 0666 as on L4T Ubuntu | **working**; upstream → LineageOS t234-common, together with sepolicy (SF/bootanim/system_app get avc denials; permissive today) |
| 0002 GPU ELPG/AELPG off at boot | the graphics engine power-gated ~76×/s between frames; first suspected for the UI latency (boot 41), but boot 42 showed it isn't the main cause | **working**, harmless; better: tune `aelpg_param` thresholds instead of turning it off. Not an upstream candidate as is |
| 0003 `vendor.hwc.drm.scale_with_gpu=1` | display freeze on Settings › Safety & emergency (boots 46–47). A scaled layer went to a plane; nvkms rejects that flip (`nvkms-hw-flip.c:920`, `ComputeWindowScalingTaps`), but nvidia-drm's TEST_ONLY commit doesn't run nvkms flip validation, so the test passes and the real flip fails. nvidia-drm then wedges ("Flip event timeout on head 0", EBUSY forever), drm_hwcomposer gives up ("Could not recover from kernel EBUSY ... Shutting down") and SF hangs in presentDisplay. Not caused by block-linear buffers or NVK | **workaround, not verified. Boot 48: regression under investigation** (a fully white screen after unlock that doesn't recover; cause not yet known). Real fix in nvidia-drm (see 6.2) |
| GPU firmware R39 (`scripts/gpu-fw-r39.sh`) | `t234.mk` hard-codes `DOWNSTREAM_BRANCH := r36`: R36 ga10b firmware with rel-39 nvgpu → PMU memerr/iopmp errors on the first GPU power-on, then the panic nvgpu 0002 fixes (boot 18). The script copies the r39 blobs over the r36 copies in the vendor tree | **workaround**; real fix: `DOWNSTREAM_BRANCH := r39` (or an override) in t234-common → upstream |

### 3.7 `device/nvidia/concord`

| Patch | Why | Status |
|---|---|---|
| 0001 `init.concord.rc`: `mount_all /vendor/etc/fstab.${ro.hardware}` | the rc hard-codes `fstab.concord`, but for other hardware names (here `arvala`) only `fstab.$(model)` is installed → `/data` never mounted (boot 5) | **working**; upstream → LineageOS concord (relevant to any `arvala` target) |
| 0002 bring-up debug services (from `debug/init.concord-debug.rc`) | no serial console: periodic dmesg/logcat/state dumps to `/metadata`, a timed reboot back to Ubuntu (`androidboot.orin_dbg_reboot`), a no-suspend wakelock + `watchdogd` (Tegra WDT, 30 s), screen kept on, adb over TCP 5555 | **debug** (drop). The wakelock and watchdog must become real policy first (see 6.5) |

### 3.8 Boot image and kernel command line
`scripts/repack-stockuefi.py` turns the v4 boot + init_boot + vendor_boot into a **header v0** image the stock UEFI
boots: ramdisk = vendor ramdisk ++ generic ramdisk ++ bootconfig trailer; cmdline (≤ 511 bytes) = NVIDIA's
`ANDROID_BOOTARGS` + `rtw88_pci.disable_aspm=1` + debug options. Bootconfig: `hardware=arvala`,
`boot_devices=bus@0/14160000.pcie`, `slot_suffix=_a`, `verifiedbootstate=orange`, `selinux=permissive`,
`force_normal_boot=1` (a recovery image is produced without it).

| Option | Why | Status |
|---|---|---|
| `rtw88_pci.disable_aspm=1` | RTL8822CE (rtw88) wedged after a Passpoint ANQP query: every later scan EBUSY, connects time out (boot 38) | **working** (boot 39); whether ASPM-off or unplugging Ethernet mattered more was not separated |
| `panic=10 printk.devkmsg=on softlockup_panic=1 hung_task_panic=1 nvidia.NVreg_ResmanDebugLevel=0 log_buf_len=16M`, BPMP-reset kprobes + trace | bring-up without a serial console (logs survive in ramoops) | **debug** (drop or trim) |

---

## 4. What was tested on hardware

All on one Orin Nano dev kit (8 GB, NVMe), DP output through a DP→HDMI cable (active converter inside) to a 1080p60
HDMI monitor. Android is installed as a one-shot boot (UEFI BootNext); Ubuntu on the SD card stays the default.

### Boot history highlights

| Boots | Milestone / finding |
|---|---|
| 1–5 | the stock L4T UEFI boots the repacked v0 image from NVMe `kernel_a`; first-stage mount fixed (fstab in the vendor ramdisk); concord 0001 mounts `/data` |
| 7–22 | DCE timeout / RmInitAdapter failure whenever UEFI lit the display (DP plugged at power-on) |
| 18 | first image with NVK/Zink/minigbm: R36 GPU firmware → PMU errors + panic (fixed: R39 firmware, nvgpu 0002) |
| 19 | kCFI panic on DP hotplug (nvdisplay 0004) |
| 20–29 | allocator: the APEX can't load NVK (→ outside the APEX); `gralloc-mapper is missing` (Mesa 0015 + minigbm 0001); host1x-fence permission (t234-common 0001 + Mesa 0016) |
| 21 | SurfaceFlinger's GLES runs on Zink → NVK → nvgpu |
| 23 | DCE takeover fixed (nvdisplay 0005) |
| 26–27 | hwc modeset EINVAL root cause = SDR HDR-metadata blob (nvdisplay 0008); modeset accepted |
| 30–31 | Android boots to the setup wizard on NVK (screencap correct), but the monitor is black; hard "freeze" after 1–2 min |
| 32–33 | the freeze is autosuspend into SC7 that never resumes (fan stops, board overheats); wakelock + watchdog → no freeze |
| 37 | **picture on the monitor** (nvdisplay 0010) |
| 38–39 | overlay planes on; USB keyboard/mouse; Ethernet; Wi-Fi (rtw88 ASPM off); adb over USB and TCP |
| 40 | MindTheGapps: Google sign-in and the Play Store work; The Tower installs but crashes (CE error 0x4) |
| 41–43 | UI latency investigation (ELPG, client composition, cursor plane) |
| 44–45 | The Tower root cause + **Mesa 0018: The Tower runs at 60 FPS** |
| 46 | minigbm 0002: block-linear buffers in use; display freeze on Settings › Safety & emergency |
| 47 | freeze root cause = a scaled layer on a plane wedges nvidia-drm (t234-common 0003) |
| 48 | with t234-common 0003: fully white screen after unlock that doesn't recover — **regression under investigation** |

### Results by area

| Area | Result | Evidence |
|---|---|---|
| Boot (stock UEFI, NVMe) | works, one-shot | boots 1–48 |
| Display | 1920x1080@60 on DP (SOR_DP_A, 148.5 MHz, RGB 8 bpc), boot animation, UI; works with DP plugged at power-on. DP hotplug after boot was exercised only in boots 19/22, before the later display fixes; not re-tested | boot 37+ |
| Display stability | freeze with scaled layers on planes (boots 46–47); white screen after unlock with `scale_with_gpu` (boot 48), under investigation | boots 46–48 |
| GPU rendering | SurfaceFlinger RenderEngine (Skia GL) on Zink/NVK; apps on Zink (GLES) and NVK (Vulkan); screencap correct | boots 21, 31, 37+ |
| RenderEngine on Vulkan (`skiavkthreaded`) | **hangs the framework** (black screen; a power cut was needed); don't use | boot 42 |
| hwc planes | primary + 1 overlay + cursor per head on nvidia-drm (no zpos); overlay planes on since boot 38 | boots 34, 38 |
| Hardware cursor | works only with a 64x64 sprite (the T234 cursor must be a 32/64/128/256 square, pitch AR24); tested with `pointer_scale 1.3333334` (48 → 64): 1442 cursor-plane frames, 0 failed | boot 43 |
| Block-linear buffers | minigbm 0002: app/wallpaper/framebuffer buffers get `0x0300000000606015`; cursor LINEAR; no alloc or FB errors; nothing garbled. Not the cause of the boot 46–47 freeze | boots 46–47 |
| UI latency | the home screen still stutters: more layers than planes → CLIENT composition on Zink (launcher p50 73 ms, dequeueBuffer ~37 ms, boot 42). Full-screen single-layer apps are fast (browser p50 25 ms). Video playback is smooth | boots 40–46 |
| The Tower (Unity 6, Vulkan) | crashed natively until Mesa 0018; now **60 FPS** (display-limited), GPU ~13%, no CE errors | boot 45 |
| Input | USB keyboard and mouse | boot 38 |
| Ethernet | works (DHCP, browsing) | boot 38 |
| Wi-Fi (RTL8822CE, rtw88) | WPA3-SAE, 11ac 866 Mbps, RSSI −40, with `disable_aspm=1`. Android keeps one network: Ethernet wins and Wi-Fi is torn down while it's up (standard behavior). PCIe RxErr still logged. Leftover bcmdhd private commands fail harmlessly | boots 38–39 |
| GApps | MindTheGapps (Android 17): setup, Google sign-in, Play Store, app installs | boot 40 |
| adb | USB; TCP 5555 via the debug rc; `adb root` (userdebug) | boots 38–40 |
| Suspend | SC7 entry never resumes → kept awake by a wakelock (debug rc) | boots 30–33 |
| Watchdog | `watchdogd` arms the Tegra WDT, but no real kernel hang has exercised it yet (boot 42's framework hang was not a kernel hang and got no reset) | boot 33+ |
| Not tested | audio (incl. HDMI/DP audio), Bluetooth, camera, hardware video decode, recovery boot, OTA, SELinux enforcing, 120 Hz, multi-hour soak | |

---

## 5. Upstream candidates (summary)

| Target | Changes |
|---|---|
| **Mesa / NVK** | 0018 (tiled shadow for linear ANB images; not nvgpu-specific); 0016 (zink NULL semaphore); 0015 (u_gralloc override, or better in-process detection); 0019 → a proper pre-fence fix in the nvgpu backend (MR 34914 follow-up) |
| **minigbm** | 0002 (block-linear on nvidia-drm), unless the nvmap backend wins the A/B (6.1) |
| **drm_hwcomposer** | nothing yet. Possibly: fall back to client composition after a real commit fails that passed TEST_ONLY, instead of retrying until shutdown (not investigated) |
| **nvidia (open nvdisplay / LineageOS display repo)** | 0004 (kCFI enum), 0005 + 0010 (boot-fb clocks/power domain on GKI), 0008 (SDR HDR blob), the nvidia-drm flip-validation/wedge fix still to be written (6.2); 0002 if confirmed |
| **nvidia / LineageOS nvgpu** | nvgpu 0001, 0002 |
| **LineageOS Gerrit, device trees** | concord 0001 (fstab by `ro.hardware`); t234-common 0001 (host1x-fence + sepolicy) and `DOWNSTREAM_BRANCH r39`; libpm thermal V3; efivar alloc size; an `arvala`-aligned Orin Nano dev kit target |
| **To take from Gerrit** | #497188 (replaces nvidia-oot 0001) and #497187 (nvmap: no file open from the kernel on ACK) in the next kernel rebuild. Avoid #515125 (mainline host1x) for now: nvgpu uses the OOT host1x syncpoints |

---

## 6. Open issues and things to test

### 6.1 nvmap gralloc backend (Gerrit 515849 + 515850)
The concord maintainer asked for a test of minigbm-upstream's nouveau back-end (515849) + nvmap backend (515850)
with `TARGET_MINIGBM_PLATFORM := nvmap` (reported as "half works, something out of sync, probably tiling; should be
notably faster"). Both apply cleanly on our minigbm-upstream, and the headers match R39.2. **Not yet built or
booted here.**

Intended design: the backend binds the **display** node — tegra-drm on T194 and older, nvidia-drm on T234 and newer
— and ignores host1x. We checked that minigbm's driver probe walks render nodes first, then card nodes, and moves
on to the next node when `drv_create` fails, so the design works as intended on T234 (renderD128 is the host1x
"tegra" node, renderD129 is nvidia-drm). The one real bug: on the tegra fail path, `nv_device_destroy(drv->priv)`
is called while `priv` is still NULL → NULL dereference in the allocator. Fix: destroy the local `nvdev` instead.

Review notes to check during the test (hypotheses, not confirmed): `supports_alloc` from `DRM_NVIDIA_GET_DEV_INFO`
isn't checked (0 → legacy modifiers NVK rejects); YUV/R8 get block-linear, but NVK accepts only LINEAR for
multi-planar images; CPU maps are write-combined with no begin/end-access sync while NVK imports as cacheable;
CPU locks of block-linear buffers return swizzled data (no detiling); linear pitch alignment is 128 B vs the
display's 256 B.

Plan: a separate `concord-test` branch and checkout, built with `nvmap` plus `gbm_mesa` kept as the runtime
fallback (`vendor.minigbm.generic_backend=gbm_mesa`); this needs a full soong re-analysis. Check the "Loaded driver
nvidia-drm on node" log, SF buffer modifiers, nvidia-drm FB errors and nvgpu MMU faults (launcher MMU faults were
reported with this backend), visual checks (launcher, NV12 video, screenshots, scrolling), then an A/B against
`gbm_mesa` for UI latency and The Tower.

### 6.2 nvidia-drm wedges after a failed flip
Worked around by t234-common 0003 (itself now under investigation, 6.3). The real fix belongs in nvidia-drm:
(a) run nvkms flip validation (scaler taps etc.) in `atomic_check` for TEST_ONLY commits, so drm_hwcomposer can
fall back before the real commit; (b) recover after a failed flip instead of leaving the CRTC in "flip event
timeout / EBUSY forever". Not started.

### 6.3 Boot 48: `scale_with_gpu` regression
Boot 48 was meant to verify t234-common 0003. Instead the screen turned fully white after unlock and did not
recover. **Under investigation; cause not known yet** (not yet established whether 0003 itself or something else
in that build is responsible). Until it's resolved, treat 0003 as unverified.

### 6.4 Cursor sprite padding
The pointer only uses the cursor plane when its surface is 64x64. Today that is done by hand with
`pointer_scale 1.3333334` (a bigger pointer). Permanent fix: pad the sprite surface to the next supported size in
frameworks/base `SpriteController` (content-only change), then drop the scale workaround.

### 6.5 Fan control, suspend, watchdog
- **Fan control on Android is missing.** During the suspend freezes the fan stopped while the SoC stayed powered,
  and the board overheated. Required before any unattended use.
- **Suspend:** SC7 suspend never resumes. Either fix suspend/resume or make "never suspend" a real policy (the dev
  kit has no battery); today it is a wakelock in the debug rc.
- **Watchdog:** `watchdogd` (Tegra WDT, 30 s) runs from the debug rc; it must move into the real build, and no real
  hang has exercised it yet.

### 6.6 120 Hz (display or headless)
Android paces apps at the main display's refresh rate (virtual displays can't exceed it), so 120 FPS needs a real
120 Hz main display. Options: a 120 Hz DP sink or DP EDID dummy plug (check which modes nvidia-drm offers), or a
headless 120 Hz primary display in drm_hwcomposer (software vsync, no scanout). Neither has been tested; the
current monitor tops out at 1080p60.

### 6.7 Next kernel rebuild
Take Gerrit **#497188** (nvidia-oot "Android changed the vfs namespace again"; drop our nvidia-oot 0001) and
**#497187** (nvmap: don't open files from the kernel on ACK; `compute_memory_stat` → -EINVAL). Kernel-only rebuild.

### 6.8 Other
- UI latency: wallpaper/status bar can't go on planes (one overlay per head; nvkms window assignment in
  `nvkms-rm.c:1118`); faster SF composition on Zink; re-enable ELPG with tuned thresholds.
- SELinux enforcing: policy for `/dev/host1x-fence`, the allocator and the nvgpu nodes; drop the `su` debug services.
- Wi-Fi config still says bcmdhd (concord/tegra-common); move to rtw88 settings and set a country code.
- `DOWNSTREAM_BRANCH r39` (retires `gpu-fw-r39.sh`); `prng_seeder` hwrng.
- The Tower in physics-heavy states (CPU-bound on one A78AE core): governor, thread placement, power HAL hints.
- Audio, Bluetooth, recovery, OTA; cleanup of the DEBUG patches, debug rc and debug cmdline.

---

## 7. Build and install

The scripts assume the layout they were written for (`PROJ` = the project root, LineageOS tree in
`$PROJ/src/lineage`, Mesa tree in `$PROJ/src/mesa`); adjust the variables at their top for another machine. Builds
run in an Ubuntu 24.04 distrobox with the LineageOS build dependencies (+ python3-mako, python3-yaml and ninja-build
for Mesa). A soong analysis of this product needs ~58 GB of RAM + swap.

```sh
# inside the build container
. orin-lineage/scripts/env.sh                      # repo, ccache, $LOS, $J
# sync lineage-24.0, then add our local manifests
cp orin-lineage/manifests/*.xml $LOS/.repo/local_manifests/ && repo sync
bash orin-lineage/scripts/device-setup.sh          # device tree + patches/lineage/*
bash orin-lineage/scripts/kernel-setup.sh          # tegra234 Kleaf package + kernel patches
bash orin-lineage/scripts/mesa-setup.sh            # our Mesa as external/mesa (+ host tools)
bash orin-lineage/scripts/tree-patches.sh          # minigbm-upstream + t234-common patches
bash orin-lineage/scripts/debug-rc-patch.sh        # (bring-up) concord debug rc
bash orin-lineage/scripts/gpu-fw-r39.sh            # interim R39 GPU firmware
cd $LOS && . build/envsetup.sh && breakfast orin_nano && m -j$J && m -j$J superimage
python3 orin-lineage/scripts/repack-stockuefi.py $OUT <dir>   # boot-stockuefi.img, recovery-stockuefi.img
```

Vendor blobs: `device/nvidia/concord/extract-files.sh` from the L4T releases (needs `TMPDIR` on disk; ~12 GB).

**Install (script not in this repo yet).** From the Jetson's Ubuntu (SD card), the NVMe gets this GPT: `esp`
(L4TLauncher), `kernel_a` (boot-stockuefi.img), `kernel-dtb_a` (the stock nv-super DTB), `recovery_a`, `MSC`,
`metadata` (ext4), `super` (10G), `userdata`. Use `kernel_a`/`kernel-dtb_a`, never `A_kernel`: L4T's partition tools
rename a plain `kernel` partition on every Ubuntu boot, and `A_kernel` on two disks makes `/dev/disk/by-partlabel`
point at the wrong one. The SD card stays first in BootOrder; Android is booted once with
`efibootmgr -n <NVMe entry>`, and the next boot returns to Ubuntu. Never replace the stock kernel, extlinux entry
or UEFI.
