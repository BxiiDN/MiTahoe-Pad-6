/*
 * MiTahoe: unaligned atomics within 16 bytes (FEAT_LSE2) on a host without them. See port/src/lse2_emu.c.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef MITAHOE_LSE2_H
#define MITAHOE_LSE2_H
#include <stdint.h>

enum { MITAHOE_LSE2_LOAD, MITAHOE_LSE2_STORE, MITAHOE_LSE2_RMW, MITAHOE_LSE2_CAS };
/* One single-copy-atomic access of `bytes` (1, 2, 4, 8) at `host`, which must not cross a 16-byte boundary but
   need not be aligned. LOAD returns the value; STORE writes t; RMW applies LD<op> `op` (0 ADD .. 7 UMIN, 8 SWP)
   with operand s and returns the old value; CAS stores t if the old value equals s and returns the old value. */
uint64_t mitahoe_lse2_access(void *host, unsigned bytes, int kind, unsigned op, uint64_t s, uint64_t t);
/* Performs the host instruction `insn` (LDAR, LDAPR, STLR, LD<op>/SWP, CAS of 1-8 bytes) atomically on
   registers regs[0..30] (regs[31] reads as zero), when its access stays inside one aligned 16-byte block.
   1: done (destination registers written); 0: not one of these, or it crosses 16 bytes. */
int mitahoe_lse2_emulate(uint32_t insn, uint64_t regs[32], uint64_t sp);
/* From a SIGBUS handler: handles an alignment fault on such an instruction inside [rx, rx + rx_size),
   writing the registers back and stepping past it. 1 if handled. */
int mitahoe_lse2_fixup(void *ucontext, const void *siginfo, uint64_t rx, uint64_t rx_size);
uint64_t mitahoe_lse2_fixups(void);

#endif
