/*
 * MiTahoe: FEAT_LSE2's unaligned atomics on a host without it.
 *
 * Apple silicon has LSE2: a load-acquire, store-release or LSE atomic whose
 * bytes lie inside one 16-byte-aligned block may be unaligned, and is still
 * single-copy atomic. macOS is built for that. Snapdragon 870 (Armv8.2) takes
 * an alignment fault instead, which in translated code reaches the host as
 * SIGBUS (BUS_ADRALN) on the instruction Henge emitted.
 *
 * This decodes that host instruction and performs it with a 128-bit
 * compare-and-swap on the aligned 16 bytes that contain it (LDXP/STXP or CASP,
 * atomic on Armv8.0), so the result is the atomic access LSE2 promises: other
 * CPUs' aligned atomics on the same bytes see all of it or none of it. Then
 * the destination registers are written and the instruction is skipped.
 *
 * Exclusives (LDXR/STXR) keep faulting: they must be aligned even with LSE2.
 * An access that crosses a 16-byte boundary is not covered by LSE2 either.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "mitahoe_lse2.h"

#include <stdint.h>
#include <string.h>

static uint64_t fixups;
uint64_t mitahoe_lse2_fixups(void) { return __atomic_load_n(&fixups, __ATOMIC_RELAXED); }

typedef unsigned __int128 u128;

/* The aligned container: 8 bytes when the access fits in one aligned doubleword (a plain 64-bit CAS), else 16.
   Both are read and replaced with compare-and-swap only, so all of the access lands at once. */
typedef struct {
    int wide;
    void *p;
} Block;

static u128 block_load(Block b) {
    if (!b.wide) return __atomic_load_n((uint64_t *)b.p, __ATOMIC_SEQ_CST);
    return __atomic_load_n((u128 *)b.p, __ATOMIC_SEQ_CST);
}

static int block_cas(Block b, u128 *expected, u128 desired) {
    if (!b.wide) {
        uint64_t e = (uint64_t)*expected;
        int ok = __atomic_compare_exchange_n((uint64_t *)b.p, &e, (uint64_t)desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        *expected = e;
        return ok;
    }
    return __atomic_compare_exchange_n((u128 *)b.p, expected, desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

static uint64_t get_bytes(u128 v, unsigned off, unsigned n) {
    uint8_t b[16];
    memcpy(b, &v, 16);
    uint64_t r = 0;
    memcpy(&r, b + off, n); /* little-endian */
    return r;
}

static u128 put_bytes(u128 v, unsigned off, unsigned n, uint64_t x) {
    uint8_t b[16];
    memcpy(b, &v, 16);
    memcpy(b + off, &x, n);
    memcpy(&v, b, 16);
    return v;
}

static uint64_t sext(uint64_t v, unsigned bytes) {
    unsigned sh = 64 - bytes * 8;
    return bytes == 8 ? v : (uint64_t)((int64_t)(v << sh) >> sh);
}

static uint64_t atomic_op(unsigned op, unsigned bytes, uint64_t old, uint64_t s) {
    uint64_t mask = bytes == 8 ? ~0ull : (1ull << (bytes * 8)) - 1;
    old &= mask, s &= mask;
    switch (op) {
    case 0: return (old + s) & mask;               /* LDADD */
    case 1: return old & ~s;                       /* LDCLR */
    case 2: return old ^ s;                        /* LDEOR */
    case 3: return old | s;                        /* LDSET */
    case 4: return (int64_t)sext(old, bytes) > (int64_t)sext(s, bytes) ? old : s; /* LDSMAX */
    case 5: return (int64_t)sext(old, bytes) < (int64_t)sext(s, bytes) ? old : s; /* LDSMIN */
    case 6: return old > s ? old : s;              /* LDUMAX */
    case 7: return old < s ? old : s;              /* LDUMIN */
    default: return s;                             /* SWP */
    }
}

uint64_t mitahoe_lse2_access(void *host, unsigned bytes, int kind, unsigned op, uint64_t s, uint64_t t) {
    uintptr_t addr = (uintptr_t)host;
    Block block = {.wide = (addr & 7) + bytes > 8};
    block.p = (void *)(addr & ~(uintptr_t)(block.wide ? 15 : 7));
    unsigned off = (unsigned)(addr & (block.wide ? 15 : 7));
    uint64_t mask = bytes == 8 ? ~0ull : (1ull << (bytes * 8)) - 1;
    uint64_t prev;
    u128 old = block_load(block);
    switch (kind) {
    case MITAHOE_LSE2_LOAD:
        prev = get_bytes(old, off, bytes);
        break;
    case MITAHOE_LSE2_STORE:
        while (!block_cas(block, &old, put_bytes(old, off, bytes, t & mask))) {}
        prev = 0;
        break;
    case MITAHOE_LSE2_RMW:
        for (;;) {
            prev = get_bytes(old, off, bytes);
            if (block_cas(block, &old, put_bytes(old, off, bytes, atomic_op(op, bytes, prev, s)))) break;
        }
        break;
    default: /* CAS: compare with s, store t if equal */
        for (;;) {
            prev = get_bytes(old, off, bytes);
            if (prev != (s & mask)) break; /* no store: the one atomic read was the access */
            if (block_cas(block, &old, put_bytes(old, off, bytes, t & mask))) break;
        }
        break;
    }
    __atomic_fetch_add(&fixups, 1, __ATOMIC_RELAXED);
    return prev;
}

int mitahoe_lse2_emulate(uint32_t insn, uint64_t regs[32], uint64_t sp) {
    unsigned rt = insn & 31, rn = (insn >> 5) & 31, rs = (insn >> 16) & 31;
    unsigned bytes = 1u << (insn >> 30);
    int kind;
    unsigned op = 0;
    if ((insn & 0x3ffffc00u) == 0x08dffc00u || (insn & 0x3ffffc00u) == 0x38bfc000u) kind = MITAHOE_LSE2_LOAD; /* LDAR, LDAPR */
    else if ((insn & 0x3ffffc00u) == 0x089ffc00u) kind = MITAHOE_LSE2_STORE;                                 /* STLR */
    else if ((insn & 0x3f200c00u) == 0x38200000u && ((insn >> 12) & 0xf) <= 8) {                              /* LD<op>, SWP */
        kind = MITAHOE_LSE2_RMW;
        op = (insn >> 12) & 0xf; /* o3:opc; 8 is SWP */
    } else if ((insn & 0x3fa07c00u) == 0x08a07c00u) kind = MITAHOE_LSE2_CAS;                                 /* CAS{A}{L}{B,H} */
    else return 0;

    uint64_t addr = rn == 31 ? sp : regs[rn];
    if ((addr & 15) + bytes > 16) return 0; /* crosses 16 bytes: LSE2 does not cover it */
    uint64_t xs = rs == 31 ? 0 : regs[rs], xt = rt == 31 ? 0 : regs[rt];
    uint64_t prev = mitahoe_lse2_access((void *)(uintptr_t)addr, bytes, kind, op, kind == MITAHOE_LSE2_STORE ? 0 : xs, xt);
    if (kind == MITAHOE_LSE2_CAS) {
        if (rs != 31) regs[rs] = prev;
    } else if (kind != MITAHOE_LSE2_STORE && rt != 31) regs[rt] = prev; /* W forms zero-extend, as bytes < 8 already are */
    return 1;
}

#if defined(__linux__) && defined(__aarch64__)
#include <signal.h>
#include <ucontext.h>

int mitahoe_lse2_fixup(void *ucontext, const void *siginfo, uint64_t rx, uint64_t rx_size) {
    ucontext_t *uc = ucontext;
    const siginfo_t *si = siginfo;
    uint64_t pc = uc->uc_mcontext.pc;
    if (si->si_signo != SIGBUS || si->si_code != BUS_ADRALN) return 0;
    if (pc < rx || pc >= rx + rx_size) return 0; /* only the code Henge translated */
    uint32_t insn = *(const uint32_t *)(uintptr_t)pc;
    uint64_t regs[32];
    memcpy(regs, uc->uc_mcontext.regs, 31 * sizeof(uint64_t));
    regs[31] = 0;
    if (!mitahoe_lse2_emulate(insn, regs, uc->uc_mcontext.sp)) return 0;
    memcpy(uc->uc_mcontext.regs, regs, 31 * sizeof(uint64_t));
    uc->uc_mcontext.pc = pc + 4;
    return 1;
}
#endif
