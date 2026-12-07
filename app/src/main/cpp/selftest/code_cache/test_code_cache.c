/*
 * MiTahoe: the code cache as the machine uses it. A memfd mapped RW and RX, handed to hv_jit_region_attach
 * (as henge_android_jit.c does for a real machine), small functions written through the RW view with
 * hv_jit_write, made visible with hv_jit_finish and run from the RX view.
 *
 * 1. fresh: 4096 functions at fresh places across the region, each run once;
 * 2. rewrite: one place rewritten 20000 times with a new constant and run after each rewrite (an instruction
 *    cache that still holds the old line gives the old constant, or a SIGILL);
 * 3. branch: one word patched with hv_jit_finish_branch, as chaining does.
 * On a CPU with CTR_EL0.IDC = DIC = 0 (Snapdragon 870) this fails without the clean and invalidate.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "jit_region.h"

int mitahoe_jit_ctr_idc(void);
int mitahoe_jit_ctr_dic(void);

static uint32_t movz_x0(unsigned k) { return 0xd2800000u | (k & 0xffff) << 5; }
#define RET 0xd65f03c0u

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    const size_t bytes = 16u << 20;
    int fd = (int)syscall(SYS_memfd_create, "mitahoe-cc-test", 0);
    if (fd < 0 || ftruncate(fd, (off_t)bytes) != 0) { printf("memfd failed\n"); return 1; }
    void *rw = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    void *rx = mmap(NULL, bytes, PROT_READ | PROT_EXEC, MAP_SHARED, fd, 0);
    close(fd);
    if (rw == MAP_FAILED || rx == MAP_FAILED) { printf("mmap failed\n"); return 1; }
    HvJitRegion r;
    if (hv_jit_region_attach(&r, rx, rw, bytes) != 0) { printf("attach failed\n"); return 1; }
    printf("CTR_EL0 after attach: IDC %d DIC %d\n", mitahoe_jit_ctr_idc(), mitahoe_jit_ctr_dic());
    int bad = 0;

    /* 1. fresh places */
    uint32_t *base = (uint32_t *)rx;
    size_t words = bytes / 4, step = words / 4096;
    int fresh_bad = 0;
    for (unsigned i = 0; i < 4096; i++) {
        uint32_t *at = base + i * step;
        uint32_t code[2] = {movz_x0(i * 7 + 1), RET};
        hv_jit_write(&r, at, code, sizeof code);
        hv_jit_finish(&r, at, 2);
        unsigned long (*fn)(void) = (unsigned long (*)(void))(uintptr_t)at;
        if (fn() != (unsigned long)((i * 7 + 1) & 0xffff)) fresh_bad++;
    }
    printf("fresh   : %s (%d of 4096 wrong)\n", fresh_bad ? "FAIL" : "ok", fresh_bad);
    bad += fresh_bad != 0;

    /* 2. one place, rewritten and run again */
    uint32_t *at = base + 64;
    int stale = 0;
    for (unsigned i = 0; i < 20000; i++) {
        uint32_t code[2] = {movz_x0(i), RET};
        hv_jit_write(&r, at, code, sizeof code);
        hv_jit_finish(&r, at, 2);
        if (((unsigned long (*)(void))(uintptr_t)at)() != (i & 0xffff)) stale++;
    }
    printf("rewrite : %s (%d of 20000 ran old code)\n", stale ? "FAIL" : "ok", stale);
    bad += stale != 0;

    /* 3. a branch word patched in place: B +8 skips to the second function, B +16 to the third */
    uint32_t *b = base + 4096;
    uint32_t code[8] = {0x14000002u, 0, movz_x0(11), RET, movz_x0(22), RET, 0, 0};
    hv_jit_write(&r, b, code, sizeof code);
    hv_jit_finish(&r, b, 8);
    int br_bad = ((unsigned long (*)(void))(uintptr_t)b)() != 11;
    for (unsigned i = 0; i < 2000; i++) {
        uint32_t w = (i & 1) ? 0x14000002u : 0x14000004u; /* B +8 (11), B +16 (22) */
        hv_jit_write(&r, b, &w, 4);
        hv_jit_finish_branch(&r, b);
        __asm__ volatile("isb" ::: "memory"); /* this thread runs it next: the context sync a CPU switch gives */
        unsigned long want = (i & 1) ? 11 : 22;
        if (((unsigned long (*)(void))(uintptr_t)b)() != want) br_bad++;
    }
    printf("branch  : %s (%d of 2001 wrong)\n", br_bad ? "FAIL" : "ok", br_bad);
    bad += br_bad != 0;
    printf("code cache: %d failures\n", bad);
    return bad != 0;
}
