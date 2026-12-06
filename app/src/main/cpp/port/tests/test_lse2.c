/*
 * Known-answer tests for the LSE2 unaligned-atomic emulation (port/src/lse2_emu.c), at every offset inside a
 * 16-byte block, and a concurrency check: four threads add to an unaligned counter and none of the increments
 * is lost. Encodings are from llvm-mc -triple=aarch64 -mattr=+lse,+rcpc.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "mitahoe_lse2.h"

#include <pthread.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* Rt = x1, Rn = x2, Rs = x3 */
enum {
    LDAR_X = 0xc8dffc41, LDAR_W = 0x88dffc41, LDARH = 0x48dffc41, LDAPR_X = 0xf8bfc041, LDAPRB = 0x38bfc041,
    STLR_X = 0xc89ffc41, STLRH = 0x489ffc41,
    LDADDAL_X = 0xf8e30041, LDADDAL_W = 0xb8e30041, LDCLRAL_X = 0xf8e31041, LDEORAL_W = 0xb8e32041,
    LDSETAL_X = 0xf8e33041, LDSMAXAL_W = 0xb8e34041, LDSMINALH = 0x78e35041, LDUMAXAL_X = 0xf8e36041,
    LDUMINAL_X = 0xf8e37041, SWPAL_X = 0xf8e38041, SWPALB = 0x38e38041,
    CASAL_X = 0xc8e3fc41, CASAL_W = 0x88e3fc41, CASH = 0x48a37c41,
    LDXR_X = 0xc85f7c41, LDR_X = 0xf9400041,
};

static _Alignas(16) uint8_t mem[64];
static uint64_t regs[32];

static void fill(void) { for (int i = 0; i < 64; i++) mem[i] = (uint8_t)(0x10 + i); }
static uint64_t rd(unsigned at, unsigned n) { uint64_t v = 0; memcpy(&v, mem + at, n); return v; }
static int run(uint32_t insn, unsigned at, uint64_t x1, uint64_t x3) {
    memset(regs, 0, sizeof regs);
    regs[1] = x1, regs[2] = (uint64_t)(uintptr_t)(mem + at), regs[3] = x3;
    return mitahoe_lse2_emulate(insn, regs, 0);
}

static void per_offset(unsigned at) {
    fill();
    uint64_t v8 = rd(at, 8);
    if ((at & 15) + 8 <= 16) {
        CHECK(run(LDAR_X, at, 0, 0) && regs[1] == v8, "ldar x at +%u", at);
        CHECK(run(LDAPR_X, at, 0, 0) && regs[1] == v8, "ldapr x at +%u", at);
        CHECK(run(STLR_X, at, 0x1122334455667788ull, 0) && rd(at, 8) == 0x1122334455667788ull, "stlr x at +%u", at);
        CHECK(at == 0 || rd(at - 1, 1) == (uint8_t)(0x10 + at - 1), "stlr x at +%u spills before", at);
        CHECK(rd(at + 8, 1) == (uint8_t)(0x10 + at + 8), "stlr x at +%u spills after", at);
        fill();
        CHECK(run(LDADDAL_X, at, 0, 5) && regs[1] == v8 && rd(at, 8) == v8 + 5, "ldaddal x at +%u", at);
        fill();
        CHECK(run(LDCLRAL_X, at, 0, 0xff) && regs[1] == v8 && rd(at, 8) == (v8 & ~0xffull), "ldclral x at +%u", at);
        fill();
        CHECK(run(LDSETAL_X, at, 0, 1ull << 63) && rd(at, 8) == (v8 | 1ull << 63), "ldsetal x at +%u", at);
        fill();
        CHECK(run(LDUMAXAL_X, at, 0, ~0ull) && rd(at, 8) == ~0ull, "ldumaxal x at +%u", at);
        fill();
        CHECK(run(LDUMINAL_X, at, 0, 1) && rd(at, 8) == 1 && regs[1] == v8, "lduminal x at +%u", at);
        fill();
        CHECK(run(SWPAL_X, at, 0, 42) && regs[1] == v8 && rd(at, 8) == 42, "swpal x at +%u", at);
        fill();
        CHECK(run(CASAL_X, at, 7, v8) && regs[3] == v8 && rd(at, 8) == 7, "casal x hit at +%u", at);
        fill();
        CHECK(run(CASAL_X, at, 7, v8 + 1) && regs[3] == v8 && rd(at, 8) == v8, "casal x miss at +%u", at);
    } else {
        CHECK(!run(LDAR_X, at, 0, 0), "ldar x across 16 bytes at +%u is refused", at);
        CHECK(!run(CASAL_X, at, 0, 0), "casal x across 16 bytes at +%u is refused", at);
    }
    if ((at & 15) + 4 <= 16) {
        fill();
        uint64_t v4 = rd(at, 4);
        regs[1] = ~0ull;
        CHECK(run(LDAR_W, at, ~0ull, 0) && regs[1] == v4, "ldar w zero-extends at +%u", at);
        fill();
        CHECK(run(LDADDAL_W, at, 0, 0xffffffffull) && regs[1] == v4 && rd(at, 4) == ((v4 - 1) & 0xffffffff) &&
                  rd(at + 4, 1) == (uint8_t)(0x10 + at + 4), "ldaddal w wraps in 32 bits at +%u", at);
        fill();
        CHECK(run(LDEORAL_W, at, 0, 0xff00ff00) && rd(at, 4) == (v4 ^ 0xff00ff00), "ldeoral w at +%u", at);
        fill();
        /* signed max: -1 (0xffffffff) loses to the positive old value */
        CHECK(run(LDSMAXAL_W, at, 0, 0xffffffff) && rd(at, 4) == v4, "ldsmaxal w at +%u", at);
        fill();
        CHECK(run(CASAL_W, at, 0xabcdef01, v4 | 0xffffffff00000000ull) && rd(at, 4) == 0xabcdef01 && regs[3] == v4,
              "casal w compares only 32 bits at +%u", at);
    }
    if ((at & 15) + 2 <= 16) {
        fill();
        uint64_t v2 = rd(at, 2);
        CHECK(run(LDARH, at, 0, 0) && regs[1] == v2, "ldarh at +%u", at);
        CHECK(run(STLRH, at, 0xbeef, 0) && rd(at, 2) == 0xbeef, "stlrh at +%u", at);
        fill();
        CHECK(run(LDSMINALH, at, 0, 0x8000) && rd(at, 2) == 0x8000, "ldsminalh: -32768 is the minimum at +%u", at);
        fill();
        CHECK(run(CASH, at, 0x1234, v2) && rd(at, 2) == 0x1234, "cash at +%u", at);
    }
    fill();
    CHECK(run(LDAPRB, at, 0, 0) && regs[1] == rd(at, 1), "ldaprb at +%u", at);
    CHECK(run(SWPALB, at, 0, 0x99) && rd(at, 1) == 0x99, "swpalb at +%u", at);
}

static _Alignas(16) uint8_t shared[32];
enum { THREADS = 4, ADDS = 100000 };
static void *adder(void *arg) {
    unsigned at = (unsigned)(uintptr_t)arg;
    uint64_t r[32] = {0};
    for (int i = 0; i < ADDS; i++) {
        r[2] = (uint64_t)(uintptr_t)(shared + at), r[3] = 1;
        if (!mitahoe_lse2_emulate(LDADDAL_X, r, 0)) return (void *)1;
    }
    return NULL;
}

int main(void) {
    for (unsigned at = 0; at < 16; at++) per_offset(16 + at);
    CHECK(!run(LDXR_X, 17, 0, 0), "an exclusive load is not emulated (it must be aligned even with LSE2)");
    CHECK(!run(LDR_X, 17, 0, 0), "a plain load is not one of these");

    for (unsigned at = 3; at <= 8; at += 5) { /* inside one doubleword, and straddling two inside 16 bytes */
        memset(shared, 0, sizeof shared);
        pthread_t t[THREADS];
        for (int i = 0; i < THREADS; i++) pthread_create(&t[i], NULL, adder, (void *)(uintptr_t)at);
        int bad = 0;
        for (int i = 0; i < THREADS; i++) { void *rv; pthread_join(t[i], &rv); bad |= rv != NULL; }
        uint64_t total;
        memcpy(&total, shared + at, 8);
        CHECK(!bad && total == (uint64_t)THREADS * ADDS, "%d threads x %d ldaddal at +%u: %llu", THREADS, ADDS, at,
              (unsigned long long)total);
    }
    printf("test_lse2: %d checks, %d failures, %llu emulated\n", checks, failures, (unsigned long long)mitahoe_lse2_fixups());
    return failures != 0;
}
