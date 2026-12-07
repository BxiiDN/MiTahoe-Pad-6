#!/usr/bin/env bash
# The engine's own test suites (CPU, JIT, MMU, exceptions, LSE2, SMP), built for Linux on a real arm64 machine
# (GitHub's ubuntu-24.04-arm runner) from the same sources the Android app compiles, and run there.
# A pass here is the JIT translating and running real ARM code; it is not the Snapdragon 870 (which only the
# app's Diagnostics on the tablet can show).
# usage: build-engine-tests-linux.sh <out-binary>        SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
OUT=$(realpath -m "$1")
R=$(cd "$(dirname "$0")/.." && pwd)
S=$R/app/src/main/cpp
H=$R/third_party/henge
B=$(mktemp -d)
CC=${CC:-clang}
INC="-I$S/port/compat -I$S/port/include -I$H/core -I$H/host -I$H/devices -I$H/ios/Henge/Native -I$S/native -I$S/selftest/gen -I$R/third_party/blocksruntime"
CFLAGS="-std=gnu11 -O2 -g -fblocks -w -DMITAHOE_HOSTEMU -include $S/port/compat/mitahoe_compat.h $INC"
objs=()
cc1() { # file [extra flags...]
  local f=$1; shift
  local o=$B/$(echo "$f" | tr '/' '_').o
  $CC $CFLAGS "$@" -c "$f" -o "$o"
  objs+=("$o")
}
for f in "$H"/core/*.c; do
  if [ "$(basename "$f")" = mmu.c ]; then cc1 "$f" -mgeneral-regs-only; else cc1 "$f"; fi
done
for f in mach_compat jit_region_android dispatch_compat posix_compat henge_android_jit hostemu lse2_emu crash_report; do cc1 "$S/port/src/$f.c"; done
cc1 "$H/host/dt_fixup.c"
for f in harness.S jit_programs.S mem_programs.S exc_programs.S classify_cases.s operand_cases.s; do
  $CC -c -march=armv8.5-a+sha3+fp16fml+fp16+sb+flagm -I"$S/selftest/gen" "$S/selftest/gen/$f" -o "$B/$f.o"; objs+=("$B/$f.o")
done
$CC -c -march=armv8.5-a+sha3+fp16fml+fp16+sb+flagm -I"$S/selftest/gen" "$S/selftest/lse2/lse2_programs.S" -o "$B/lse2_programs.o"
# The JIT's entry and exit thunks (hv_enter, hv_exit, helper thunks), the ELF version of Henge's enter.S.
$CC -c $INC "$S/port/src/enter_elf.S" -o "$B/enter_elf.o"
objs+=("$B/enter_elf.o")
objs+=("$B/lse2_programs.o")
for t in classify operands jit mem mmu exc jit_region dt_fixup; do cc1 "$H/tests/test_$t.c" -Dmain=mitahoe_test_${t}_main; done
cc1 "$S/selftest/lse2/test_lse2_guest.c" -Dmain=mitahoe_test_lse2_main
cc1 "$S/selftest/code_cache/test_code_cache.c" -Dmain=mitahoe_test_code_cache_main
cc1 "$S/native/selftest.c"
$CC -std=gnu11 -O2 -w -c "$R/third_party/blocksruntime/runtime.c" -o "$B/br1.o"
$CC -std=gnu11 -O2 -w -c "$R/third_party/blocksruntime/data.c" -o "$B/br2.o"
cat > "$B/main.c" <<'MAIN'
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
char *mitahoe_selftest_json(const char *which);
size_t pvg_vulkan_mitahoe_gpu_selftest(uint8_t *out, size_t cap) { (void)out; (void)cap; return 0; } /* no GPU here */
int mitahoe_test_exc_main(void);
int main(int argc, char **argv) {
    /* "exc direct": the suite in this process, for a debugger's backtrace. */
    if (argc > 2 && !strcmp(argv[2], "direct") && !strcmp(argv[1], "exc")) return mitahoe_test_exc_main();
    char *r = mitahoe_selftest_json(argc > 1 ? argv[1] : "all");
    puts(r);
    return strstr(r, "\"result\":\"pass\"") && !strstr(r, "\"result\":\"fail\"") && !strstr(r, "\"result\":\"crashed\"") &&
           !strstr(r, "\"result\":\"timeout\"") ? 0 : 1;
}
MAIN
$CC -c "$B/main.c" -o "$B/main.o"
# Engine code the suites never reach (devices, the VM host) is not built here: the symbols it would define get
# placeholders (writable data, so a stray call faults at once instead of running something else).
if ! $CC "${objs[@]}" "$B/br1.o" "$B/br2.o" "$B/main.o" -o "$OUT" -lpthread -lm -lz -ldl 2> "$B/link.err"; then
  python3 - "$B/link.err" > "$B/missing.txt" <<'PY'
import re, sys
text = open(sys.argv[1], errors="replace").read()
names = set(re.findall(r"undefined reference to [`\u2018']([A-Za-z0-9_]+)['\u2019]", text))
names |= set(re.findall(r"undefined symbol: ([A-Za-z0-9_]+)", text))
if names:
    print("\n".join(sorted(names)))
PY
  if ! grep -q . "$B/missing.txt"; then echo "link failed:"; tail -60 "$B/link.err"; exit 1; fi
  echo "placeholders for $(wc -l < "$B/missing.txt") symbols the suites do not use:"; tr '\n' ' ' < "$B/missing.txt"; echo
  sed -E 's/.*/__attribute__((aligned(64))) char &[256];/' "$B/missing.txt" > "$B/placeholders.c"
  $CC -c -w "$B/placeholders.c" -o "$B/placeholders.o"
  $CC "${objs[@]}" "$B/br1.o" "$B/br2.o" "$B/main.o" "$B/placeholders.o" -o "$OUT" -lpthread -lm -lz -ldl
fi
echo "built $OUT"
