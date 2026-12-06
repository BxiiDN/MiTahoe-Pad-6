// MiTahoe: guest code doing what FEAT_LSE2 allows: atomics and acquire/release accesses that are not naturally
// aligned but stay inside one 16-byte block. Run through the JIT only (the Snapdragon 870 faults on these
// natively); test_lse2_guest.c checks the results against a model. x0: a 16 KB-aligned data buffer.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "harness.h"

    .arch armv8.4-a
    .text
    .p2align 14
    .globl lse2_programs_begin
    .hidden lse2_programs_begin
    .globl lse2_programs_finish
    .hidden lse2_programs_finish
lse2_programs_begin:

PROGRAM lse2_unaligned
    add x1, x0, #3          // +3: an 8-byte access over bytes 3..10, inside block 0..15
    mov x3, #5
    ldaddal x3, x4, [x1]    // x4 = old, mem += 5
    add x2, x0, #18         // +18: a 4-byte access, bytes 18..21
    mov w5, #0x77
    swpal w5, w6, [x2]      // w6 = old, mem = 0x77
    add x7, x0, #37         // +37: 2 bytes at 37..38
    ldarh w8, [x7]
    mov w9, #0xbeef
    stlrh w9, [x7]
    add x10, x0, #49        // +49: CAS of 8 bytes at 49..56
    ldr x11, [x10]          // plain load (unaligned plain loads are fine everywhere)
    mov x12, x11
    mov x13, #0x1234
    casal x12, x13, [x10]   // equal: stored, x12 = old
    add x14, x0, #66        // +66: LDAPR of 8 bytes at 66..73
    ldapr x15, [x14]
    add x16, x0, #84        // +84: STLR of 8 bytes at 84..91
    mov x17, #0x5a5a
    stlr x17, [x16]
    add x19, x0, #99        // +99: LDCLRAL of 4 bytes at 99..102
    mov w20, #0xff
    ldclral w20, w21, [x19]
END lse2_unaligned

PROGRAM lse2_crossing
    add x1, x0, #12         // bytes 12..19 cross 16: LSE2 still faults (alignment)
    mov x3, #1
    ldaddal x3, x4, [x1]
END lse2_crossing

// Four guest CPUs at once (test_smp in test_lse2_guest.c): each adds 1 to an aligned 8-byte counter and to an
// unaligned 4-byte one (LSE2) 20000 times. Any lost update shows in the totals.
PROGRAM smp_counter
    mov x2, #20000
    mov x3, #1
    add x5, x0, #19
1:
    ldaddal x3, x4, [x0]
    ldaddal w3, w6, [x5]
    subs x2, x2, #1
    b.ne 1b
END smp_counter

lse2_programs_finish:
    .section .note.GNU-stack,"",%progbits
