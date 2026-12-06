/*
 * MiTahoe: unaligned atomics within 16 bytes (FEAT_LSE2) on a host without them. See port/src/lse2_emu.c.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef MITAHOE_LSE2_H
#define MITAHOE_LSE2_H
#include <stdint.h>

/* Performs the host instruction `insn` (LDAR, LDAPR, STLR, LD<op>/SWP, CAS of 1-8 bytes) atomically on
   registers regs[0..30] (regs[31] reads as zero), when its access stays inside one aligned 16-byte block.
   1: done (destination registers written); 0: not one of these, or it crosses 16 bytes. */
int mitahoe_lse2_emulate(uint32_t insn, uint64_t regs[32], uint64_t sp);
/* From a SIGBUS handler: handles an alignment fault on such an instruction inside [rx, rx + rx_size),
   writing the registers back and stepping past it. 1 if handled. */
int mitahoe_lse2_fixup(void *ucontext, const void *siginfo, uint64_t rx, uint64_t rx_size);
uint64_t mitahoe_lse2_fixups(void);

#endif
