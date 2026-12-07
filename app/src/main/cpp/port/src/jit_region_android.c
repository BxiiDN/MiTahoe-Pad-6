/*
 * MiTahoe Android port of Henge's host/jit_region.c (same API, jit_region.h).
 *
 * Shape: a memfd mapped twice, an RW view for the translator and an RX view
 * that runs (W^X, the shape SELinux's untrusted_app domain always allows). If
 * the dual mapping is refused the region falls back to one RWX anonymous
 * mapping (allowed for apps through `execmem`).
 *
 * Cache maintenance differs from Apple silicon: Snapdragon 870's Cortex-A55
 * cores report CTR_EL0.IDC = 0, so data written for the instruction stream
 * must be cleaned to the point of unification (DC CVAU) before the
 * instruction cache line is invalidated. Guest CPU threads move between the
 * A77 and A55 clusters, so the stricter rule applies whenever any core needs
 * it; CTR_EL0 as read at EL0 is the system-wide safe value on Linux.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "jit_region.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif

static int ctr_idc = -1, ctr_dic = -1;
static unsigned dline = 64, iline = 64;

static void read_ctr(void) {
    if (ctr_idc >= 0) return;
    uint64_t ctr = 0;
#if defined(__aarch64__)
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
#endif
    ctr_idc = (int)((ctr >> 28) & 1);
    ctr_dic = (int)((ctr >> 29) & 1);
    dline = 4u << ((ctr >> 16) & 15);
    iline = 4u << (ctr & 15);
    if (dline < 16) dline = 64;
    if (iline < 16) iline = 64;
}

int mitahoe_jit_ctr_idc(void) { read_ctr(); return ctr_idc; }
int mitahoe_jit_ctr_dic(void) { read_ctr(); return ctr_dic; }

static int open_dual(HvJitRegion *region, size_t bytes) {
    int fd = (int)syscall(SYS_memfd_create, "mitahoe-jit", MFD_CLOEXEC);
    if (fd < 0) return -1;
    if (ftruncate(fd, (off_t)bytes) != 0) { close(fd); return -1; }
    void *rw = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (rw == MAP_FAILED) { close(fd); return -1; }
    void *rx = mmap(NULL, bytes, PROT_READ | PROT_EXEC, MAP_SHARED, fd, 0);
    close(fd);
    if (rx == MAP_FAILED) { munmap(rw, bytes); return -1; }
    if (hv_jit_region_attach(region, rx, rw, bytes) != 0) { munmap(rw, bytes); munmap(rx, bytes); return -1; }
    region->owned = 1;
    return 0;
}

static int open_rwx(HvJitRegion *region, size_t bytes) {
    void *p = mmap(NULL, bytes, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return -1;
    region->base = p;
    region->rw_diff = 0;
    region->capacity = bytes / sizeof(uint32_t);
    region->owned = 1;
    return 0;
}

int hv_jit_region_open(HvJitRegion *region, size_t bytes) {
    memset(region, 0, sizeof *region);
    read_ctr();
    const char *mode = getenv("MITAHOE_JIT_MODE"); /* "rwx" forces the single mapping */
    if (!(mode && !strcmp(mode, "rwx")) && open_dual(region, bytes) == 0) return 0;
    memset(region, 0, sizeof *region);
    return open_rwx(region, bytes);
}

int hv_jit_region_attach(HvJitRegion *region, void *rx, void *rw, size_t bytes) {
    /* The machine's own code cache comes here (henge_android_jit.c), not through hv_jit_region_open: without this
       CTR_EL0 was never read, IDC/DIC stayed -1 (true), and no clean or invalidate ran. On the Pad 6 (IDC = DIC = 0)
       the boot ROM's first translated block was then fetched as stale zeros: SIGILL on a valid instruction. */
    read_ctr();
    memset(region, 0, sizeof *region);
    if (!rx || !rw || bytes < 4096) return -1;
    region->base = rx;
    region->rw_diff = (intptr_t)((uint8_t *)rw - (uint8_t *)rx);
    region->capacity = bytes / sizeof(uint32_t);
    return 0;
}

void hv_jit_region_close(HvJitRegion *region) {
    if (region->owned && region->base) {
        size_t bytes = region->capacity * sizeof(uint32_t);
        if (region->rw_diff) munmap((uint8_t *)region->base + region->rw_diff, bytes);
        munmap(region->base, bytes);
    }
    memset(region, 0, sizeof *region);
}

void hv_jit_write(HvJitRegion *region, uint32_t *start, const void *src, size_t bytes) {
    /* A single word may be rewritten while other CPUs run it (chaining): one atomic store, never a split copy. */
    if (bytes == 4) {
        uint32_t word;
        memcpy(&word, src, 4);
        __atomic_store_n((uint32_t *)((uint8_t *)start + region->rw_diff), word, __ATOMIC_RELEASE);
        return;
    }
    memcpy((uint8_t *)start + region->rw_diff, src, bytes);
}

#if defined(__aarch64__)
static void dc_lines(const HvJitRegion *region, uint32_t *start, size_t words) {
    if (!start || !words || ctr_idc) return;
    uintptr_t a = ((uintptr_t)start + (uintptr_t)region->rw_diff) & ~(uintptr_t)(dline - 1);
    uintptr_t end = (uintptr_t)(start + words) + (uintptr_t)region->rw_diff;
    for (; a < end; a += dline) __asm__ volatile("dc cvau, %0" ::"r"(a) : "memory");
}

static void ic_lines(uint32_t *start, size_t words) {
    if (!start || !words || ctr_dic) return;
    uintptr_t a = (uintptr_t)start & ~(uintptr_t)(iline - 1), end = (uintptr_t)(start + words);
    for (; a < end; a += iline) __asm__ volatile("ic ivau, %0" ::"r"(a) : "memory");
}
#endif

void hv_jit_finish2(HvJitRegion *region, uint32_t *a, size_t na, uint32_t *b, size_t nb) {
#if defined(__aarch64__)
    read_ctr(); /* whatever way the region was made */
    dc_lines(region, a, na);
    dc_lines(region, b, nb);
    __asm__ volatile("dsb ish" ::: "memory");
    ic_lines(a, na);
    ic_lines(b, nb);
    __asm__ volatile("dsb ish\n\tisb" ::: "memory");
#else
    (void)region; (void)a; (void)na; (void)b; (void)nb;
#endif
}

void hv_jit_finish(HvJitRegion *region, uint32_t *start, size_t words) {
    hv_jit_finish2(region, start, words, NULL, 0);
}

void hv_jit_finish_branch(HvJitRegion *region, uint32_t *word) {
#if defined(__aarch64__)
    read_ctr();
    /* The store first, then (where needed) the clean, then the line, without waiting for every CPU's cache. */
    if (!ctr_idc) {
        uintptr_t d = ((uintptr_t)word + (uintptr_t)region->rw_diff) & ~(uintptr_t)(dline - 1);
        __asm__ volatile("dc cvau, %0\n\tdsb ish" ::"r"(d) : "memory");
    } else {
        __asm__ volatile("dsb ish" ::: "memory");
    }
    /* The invalidate completes before this thread goes on (it may run the word next): 1 in 2001 patches ran the
       old branch on the Pad 6 without the barrier (code_cache suite). */
    if (!ctr_dic) __asm__ volatile("ic ivau, %0\n\tdsb ish" ::"r"((uintptr_t)word & ~(uintptr_t)(iline - 1)) : "memory");
#else
    (void)region; (void)word;
#endif
}

uint32_t *hv_jit_reserve(HvJitRegion *region, size_t words) {
    words = (words + 1) & ~(size_t)1;
    size_t at = __atomic_fetch_add(&region->used, words, __ATOMIC_RELAXED);
    size_t cap = region->limit && region->limit < region->capacity ? region->limit : region->capacity;
    if (at + words > cap) return NULL;
    return region->base + at;
}

void hv_jit_reset(HvJitRegion *region) { region->used = 0; }
