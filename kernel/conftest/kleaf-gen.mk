# orin-lineage: generate NVIDIA conftest headers inside a Kleaf kernel_module action.
# NVIDIA's internal build provides them via NV_BUILD_KERNEL_NVCONFTEST_OUT; without it, run the conftest
# Makefile here, against this action's kernel tree (KERNEL_SRC) and build output (OUT_DIR).
# Installed as ootm/nvidia-public/scripts/conftest/kleaf-gen.mk (that directory is an input of every NVIDIA
# OOT kernel_module) and included at parse time by the Kleaf-mode Makefiles of nvidia-oot, hwpm and nvgpu.
nvconftest_self := $(lastword $(MAKEFILE_LIST))
nvconftest_gen_src := $(abspath $(dir $(nvconftest_self)))
ifeq ($(NV_BUILD_KERNEL_NVCONFTEST_OUT),)
nvconftest_out := $(abspath $(OUT_DIR))/nvconftest/$(notdir $(abspath $(M)))
nvconftest_cc := clang --target=aarch64-linux-gnu
ifeq ($(wildcard $(nvconftest_out)/nvidia/conftest/headers.h),)
$(info orin-lineage: generating conftest headers in $(nvconftest_out))
nvconftest_rc := $(shell mkdir -p $(nvconftest_out)/nvidia && \
  cp -a $(nvconftest_gen_src)/. $(nvconftest_out)/nvidia/ && \
  MAKEFLAGS= MAKELEVEL= $(MAKE) -j$$(nproc) ARCH=arm64 src=$(nvconftest_out)/nvidia obj=$(nvconftest_out)/nvidia \
    CC="$(nvconftest_cc)" LD=ld.lld NV_KERNEL_SOURCES=$(abspath $(KERNEL_SRC)) \
    NV_KERNEL_OUTPUT=$(abspath $(OUT_DIR)) -f $(nvconftest_out)/nvidia/Makefile >&2 && echo ok)
ifneq ($(nvconftest_rc),ok)
$(error orin-lineage: conftest generation failed)
endif
endif
export NV_BUILD_KERNEL_NVCONFTEST_OUT := $(nvconftest_out)
endif
# The including Makefiles locate themselves with $(lastword $(MAKEFILE_LIST)): drop this file from the list.
MAKEFILE_LIST := $(filter-out $(nvconftest_self),$(MAKEFILE_LIST))
