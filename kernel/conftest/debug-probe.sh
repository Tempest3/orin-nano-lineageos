#!/bin/sh
# orin-lineage debug: compile one conftest-style snippet with conftest's own CFLAGS and print the errors.
# usage (from kleaf-gen.mk): debug-probe.sh <conftest dir> "<cc>" <kernel src> <kernel out> <snippet file>
D=$1; CC=$2; SRC=$3; OUT=$4; SNIP=$5
cd "$D" || exit 1
CFLAGS=$(sh ./conftest.sh "$CC" arm64 "$SRC" "$OUT" build_cflags)
{ echo '#include "conftest/headers.h"'; echo '#include <linux/kconfig.h>'; echo '#include <generated/autoconf.h>'; cat "$SNIP"; } > dbgprobe.c
$CC $CFLAGS -std=gnu11 -fno-pie -Werror -Wno-address-of-packed-member -fms-extensions -Wno-return-type -Wno-pointer-sign \
  -c dbgprobe.c -o /dev/null 2>&1 | grep -E "error|warning" | head -5
