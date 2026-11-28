# orin-lineage: Kleaf entry point for nvdisplay. GNU make reads GNUmakefile before NVIDIA's Makefile (untouched).
# Kleaf runs: make -C nvdisplay M=<rel> O=<kernel out> MO=<module out> KERNEL_SRC=<kernel src> <goal>
#  1. OS-agnostic cores nv-kernel.o / nv-modeset-kernel.o, cross-built with the hermetic clang (they are not
#     kbuild objects). Kleaf's command-line variables (CC=clang, O=, M=, ...) must not reach these makes.
#  2. kbuild on kernel-open/ → nvidia.ko, nvidia-modeset.ko, nvidia-drm.ko (as kernel-open/Makefile would).
nvd_core_vars := TARGET_ARCH=aarch64 CC="clang --target=aarch64-linux-gnu" CXX="clang++ --target=aarch64-linux-gnu" \
  LD=ld.lld AR=llvm-ar OBJCOPY=llvm-objcopy HOST_CC=clang
nvd_core_make = env -u MAKEFLAGS -u MFLAGS -u MAKELEVEL -u MAKEOVERRIDES make -j$(shell nproc) $(nvd_core_vars) -C
# CC with --target: kernel-open's conftest calls "$(CC)" with flags that lack kbuild's --target → probes compiled
# for x86 all fail → wrong answers (mmap_sem, vm_fault_t, ...). Same compiler, so kbuild itself is unaffected.
nvd_kbuild = $(MAKE) -C $(KERNEL_SRC) M=$(M)/kernel-open MO=$(MO)/kernel-open CC="clang --target=aarch64-linux-gnu" \
  NV_KERNEL_SOURCES=$(abspath $(KERNEL_SRC)) NV_KERNEL_OUTPUT=$(abspath $(O)) \
  NV_KERNEL_MODULES="nvidia nvidia-modeset nvidia-drm" NV_SPECTRE_V2=0 \
  PLATFORM_IS_ANDROID=1 SYSSRCNVOOT=$(ROOT_DIR)/ootm/nvidia-public \
  SYSSRCHOST1X=$(ROOT_DIR)/ootm/nvidia-public/drivers/gpu/host1x/include \
  KBUILD_EXTRA_SYMBOLS=$(COMMON_OUT_DIR)/ootm/nvidia-public/Module.symvers
# PLATFORM_IS_ANDROID=1: no filp_open/kernel_read (GKI doesn't export them). SYSSRCNVOOT/-HOST1X: Tegra builds
# include nvidia-oot headers; its Module.symvers is where Kleaf put nvoot's (command line overrides Kbuild's).

.PHONY: modules modules_install clean cores
# Kleaf reads $(MO)/Module.symvers (the package root); kbuild wrote it for kernel-open/.
modules: cores
	$(nvd_kbuild) modules
	cp $(MO)/kernel-open/Module.symvers $(MO)/Module.symvers

cores:
	$(nvd_core_make) src/nvidia
	$(nvd_core_make) src/nvidia-modeset
	ln -sf ../../src/nvidia/_out/Linux_aarch64/nv-kernel.o kernel-open/nvidia/nv-kernel.o_binary
	ln -sf ../../src/nvidia-modeset/_out/Linux_aarch64/nv-modeset-kernel.o kernel-open/nvidia-modeset/nv-modeset-kernel.o_binary

modules_install clean:
	$(nvd_kbuild) $@
