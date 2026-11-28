# orin-lineage: generate NVIDIA conftest headers inside a Kleaf kernel_module action.
# NVIDIA's internal build provides them via NV_BUILD_KERNEL_NVCONFTEST_OUT; without it, run the conftest
# Makefile here, against this action's kernel tree (KERNEL_SRC) and build output (OUT_DIR).
# Installed as ootm/nvidia-public/scripts/conftest/kleaf-gen.mk (that directory is an input of every NVIDIA
# OOT kernel_module) and included at parse time by the Kleaf-mode Makefiles of nvidia-oot, hwpm and nvgpu.
#
# EXTRA_CFLAGS=-Wno-return-type: conftest's "functions" probes look like `int f(void) { fn(); }` and count a
# compile FAILURE as "fn present". Clang enables -Wreturn-type by default and conftest adds -Werror, so every
# such probe failed → every missing function was reported present (e.g. v7.2 tegra_pmc_powergate_power_off on
# 6.18). GCC (L4T's compiler) does not warn there by default. Same for -Wpointer-sign: clang-default, hit by
# 6.18 include/linux/gpio/driver.h, so every probe including it failed (e.g. pwm_chip_struct_has_struct_device).
# cd before running: tracepoint probes write conftest$$.h to the cwd and include it via ${PWD}, which must agree
# (else e.g. __assign_str_has_no_src_arg fails → nvmap trace events use the pre-6.10 2-arg form).
# -Ulinux: that probe stringifies its include path; Bazel's sandbox dir is "linux-sandbox" and `linux` is a
# GNU C predefined macro (=1) → "1-sandbox/..." not found.
# IGNORE_CC_MISMATCH=1: same hermetic clang, but the kernel's recorded version string carries an "LLD x.y"
# suffix, so conftest's cc_sanity_check reports a false mismatch.
nvconftest_self := $(lastword $(MAKEFILE_LIST))
nvconftest_gen_src := $(abspath $(dir $(nvconftest_self)))
ifeq ($(NV_BUILD_KERNEL_NVCONFTEST_OUT),)
nvconftest_out := $(abspath $(OUT_DIR))/nvconftest/$(notdir $(abspath $(M)))
nvconftest_cc := clang --target=aarch64-linux-gnu
# kbuild's clang warning relaxations (scripts/Makefile.extrawarn, unconditional ones) — conftest compiles with
# -Werror, so a clang-default warning inside a kernel header (e.g. -Wgnu-variable-sized-type-not-at-end in
# cgroup-defs.h) fails the probe. Plus -Wno-return-type and -Ulinux (see above).
nvconftest_cflags := -Wno-return-type -Ulinux -Wno-gnu -Wno-pointer-sign -Wno-format-security -Wno-trigraphs \
  -Wno-frame-address -Wno-address-of-packed-member -Wno-default-const-init-unsafe -Wno-main \
  -Wno-unterminated-string-initialization -Wno-format -Wno-pointer-to-enum-cast \
  -Wno-tautological-constant-out-of-range-compare -Wno-unaligned-access -Wno-enum-compare-conditional \
  -Wno-initializer-overrides
ifeq ($(wildcard $(nvconftest_out)/nvidia/conftest/headers.h),)
$(info orin-lineage: generating conftest headers in $(nvconftest_out))
nvconftest_rc := $(shell mkdir -p $(nvconftest_out)/nvidia && \
  cp -a $(nvconftest_gen_src)/. $(nvconftest_out)/nvidia/ && \
  cd $(nvconftest_out)/nvidia && \
  MAKEFLAGS= MAKELEVEL= IGNORE_CC_MISMATCH=1 $(MAKE) -j$$(nproc) ARCH=arm64 src=$(nvconftest_out)/nvidia obj=$(nvconftest_out)/nvidia \
    CC="$(nvconftest_cc)" LD=ld.lld EXTRA_CFLAGS="$(nvconftest_cflags)" NV_KERNEL_SOURCES=$(abspath $(KERNEL_SRC)) \
    NV_KERNEL_OUTPUT=$(abspath $(OUT_DIR)) -f $(nvconftest_out)/nvidia/Makefile >&2 && echo ok)
ifneq ($(nvconftest_rc),ok)
$(error orin-lineage: conftest generation failed)
endif
endif
export NV_BUILD_KERNEL_NVCONFTEST_OUT := $(nvconftest_out)
endif
# The including Makefiles locate themselves with $(lastword $(MAKEFILE_LIST)): drop this file from the list.
MAKEFILE_LIST := $(filter-out $(nvconftest_self),$(MAKEFILE_LIST))
