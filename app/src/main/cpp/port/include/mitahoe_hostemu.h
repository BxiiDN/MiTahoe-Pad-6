/*
 * MiTahoe: Apple-silicon instructions the host CPU lacks.
 *
 * Henge's CPU model (core/sysreg.c) tells macOS it has FlagM, FlagM2, JSCVT,
 * FCMA, LRCPC2, FRINTTS, SB, SHA3, SHA512 and FHM, as every Apple A14/M1 or
 * newer does, and its translator copies those instructions to the host
 * unchanged. Snapdragon 870 (Cortex-A77 + Cortex-A55, Armv8.2) has none of
 * them, so on that host each one would be SIGILL in translated code.
 *
 * This module decides, per instruction, how the host runs it:
 *  - a one-for-one rewrite to an equivalent the host has (SB, DSB nXS,
 *    LDAPUR/STLUR), emitted inline;
 *  - otherwise a helper call (HV_OP_HOSTEMU) that executes the instruction in
 *    C on the guest's saved registers. Guest FPCR/FPSR stay live in the host
 *    registers during helpers, so host FP arithmetic follows the guest's
 *    rounding mode and its exception flags accumulate where the guest reads them.
 * Which features the host has comes from AT_HWCAP/AT_HWCAP2.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef MITAHOE_HOSTEMU_H
#define MITAHOE_HOSTEMU_H

#include <stdint.h>

struct HvCpu;

enum {
    MITAHOE_FEAT_FLAGM = 1u << 0,
    MITAHOE_FEAT_FLAGM2 = 1u << 1,
    MITAHOE_FEAT_JSCVT = 1u << 2,
    MITAHOE_FEAT_FCMA = 1u << 3,
    MITAHOE_FEAT_LRCPC2 = 1u << 4,
    MITAHOE_FEAT_FRINTTS = 1u << 5,
    MITAHOE_FEAT_SB = 1u << 6,
    MITAHOE_FEAT_SHA3 = 1u << 7,
    MITAHOE_FEAT_SHA512 = 1u << 8,
    MITAHOE_FEAT_FHM = 1u << 9,
    MITAHOE_FEAT_COUNT = 10
};

/* Reads the host's HWCAPs once. MITAHOE_HOSTEMU=all (environment) treats the
   host as having none of the features, to exercise the emulation anywhere. */
void mitahoe_hostemu_init(void);
/* Features the guest is told about that the host does not have (MITAHOE_FEAT_*). */
uint32_t mitahoe_hostemu_missing(void);
const char *mitahoe_hostemu_feature_name(int bit);

/* Inline replacement: writes up to 2 host words to out and returns how many,
   or 0 if the instruction runs as it is. */
int mitahoe_hostemu_rewrite(uint32_t insn, uint32_t out[2]);
/* The translator's final LDAPUR/STLUR on the host address (imm9 already 0):
   returns the host instruction and, in *ext, a sign extension to emit after
   it (0 if none). Unchanged if the host has LRCPC2. */
uint32_t mitahoe_hostemu_rcpc2(uint32_t host_insn, uint32_t *ext);
/* Whether the instruction has to run in the helper on this host. */
int mitahoe_hostemu_wants(uint32_t insn);
/* The helper (HV_OP_HOSTEMU). Returns 0: the block carries on. */
uint32_t mitahoe_hostemu_exec(struct HvCpu *cpu, uint32_t insn, uint64_t pc);

/* Instructions run by the helper since start, per feature (for the Performance Monitor). */
void mitahoe_hostemu_counts(uint64_t out[MITAHOE_FEAT_COUNT]);

/* Half-precision fused multiply-add rounding cases (FCMLA's arithmetic): how many came out wrong. */
int mitahoe_hostemu_fp16_selftest(void);

#endif
