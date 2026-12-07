/*
 * MiTahoe: FEAT_LSE2 as the guest sees it, through Henge's JIT and memory helper (core/memop.c): unaligned
 * atomics and acquire/release accesses inside 16 bytes give the right values, and one that crosses 16 bytes
 * takes an alignment fault, as on Apple silicon. Runs on the tablet (Diagnostics), where native execution of
 * these instructions would fault, so the reference is a model, not the CPU.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "harness.h"

#include <stdlib.h>

DECLARE_PROGRAM(lse2_unaligned);
DECLARE_PROGRAM(lse2_crossing);
DECLARE_PROGRAM(smp_counter);
extern const char lse2_programs_begin[], lse2_programs_finish[];

#define DATA_SIZE 16384
#define STACK_SIZE 16384

static uint8_t *data, *stack;
static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint64_t ld(const uint8_t *p, int n) { uint64_t v = 0; memcpy(&v, p, n); return v; }

/* A vector table in the data buffer whose synchronous-exception entry (VBAR + 0x200) jumps to the program's end:
   a fault stops the run there with ESR/FAR/ELR still those of the fault itself, so the report can name it. */
static uint64_t stop_at;
static void trap_to_end(HvCpu *cpu) {
    static const uint32_t tramp[] = {0x58000050u /* ldr x16, #8 */, 0xd61f0200u /* br x16 */};
    uint8_t *v = data + 0x800;
    memcpy(v + 0x200, tramp, sizeof tramp);
    memcpy(v + 0x208, &stop_at, 8);
    cpu->vbar_el1 = (uint64_t)(uintptr_t)v;
}
static int faulted(const char *what, const HvCpu *c) {
    if (!c->esr_el1) return 0;
    uint32_t insn = 0;
    if (c->elr_el1) memcpy(&insn, (const void *)(uintptr_t)c->elr_el1, 4);
    printf("  %s: exception ESR %llx (EC %#llx) FAR %llx at ELR %llx (insn %08x)\n", what, (unsigned long long)c->esr_el1,
           (unsigned long long)(c->esr_el1 >> 26), (unsigned long long)c->far_el1, (unsigned long long)c->elr_el1, insn);
    return 1;
}

static void fill(void) { for (int i = 0; i < DATA_SIZE; i++) data[i] = (uint8_t)(i * 37 + 11); }

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    static HvMachine m;
    if (hv_machine_init(&m, 8 << 20) != 0) return 1;
    data = aligned_alloc(16384, DATA_SIZE);
    stack = aligned_alloc(16384, STACK_SIZE);
    hv_machine_add_ram(&m, (uint64_t)(uintptr_t)lse2_programs_begin, lse2_programs_finish - lse2_programs_begin,
                       (void *)lse2_programs_begin, 1);
    hv_machine_add_ram(&m, (uint64_t)(uintptr_t)stack, STACK_SIZE, stack, 0);
    hv_machine_add_ram(&m, (uint64_t)(uintptr_t)data, DATA_SIZE, data, 0);
    static const char *modes[] = {"C slow path", "fast path"};
    for (int mode = 0; mode < 2; mode++) {
        m.slow_mem = mode == 0;
        hv_flush_blocks(&m);
        static uint8_t before[DATA_SIZE];
        fill();
        memcpy(before, data, DATA_SIZE);
        static HvCpu init, jit;
        memset(&init, 0, sizeof init);
        seed_cpu(&init, 7, (uint64_t)(uintptr_t)stack + STACK_SIZE / 2);
        init.x[0] = (uint64_t)(uintptr_t)data;
        const TestProgram p = TEST_PROGRAM(lse2_unaligned);
        stop_at = (uint64_t)(uintptr_t)p.end;
        int bad = run_jit(&m, &p, &init, &jit, trap_to_end);
        if (!bad && faulted(modes[mode], &jit)) bad = 1;
        CHECK(!bad, "%s: the program did not run to the end (an alignment fault?)", modes[mode]);
        if (!bad) {
            CHECK(jit.x[4] == ld(before + 3, 8) && ld(data + 3, 8) == ld(before + 3, 8) + 5, "%s: LDADDAL +3", modes[mode]);
            CHECK(jit.x[6] == ld(before + 18, 4) && ld(data + 18, 4) == 0x77, "%s: SWPAL w +18", modes[mode]);
            CHECK(jit.x[8] == ld(before + 37, 2) && ld(data + 37, 2) == 0xbeef, "%s: LDARH/STLRH +37", modes[mode]);
            CHECK(jit.x[12] == ld(before + 49, 8) && ld(data + 49, 8) == 0x1234, "%s: CASAL +49", modes[mode]);
            CHECK(jit.x[15] == ld(before + 66, 8), "%s: LDAPR +66", modes[mode]);
            CHECK(ld(data + 84, 8) == 0x5a5a, "%s: STLR +84", modes[mode]);
            CHECK(jit.x[21] == ld(before + 99, 4) && ld(data + 99, 4) == (ld(before + 99, 4) & ~0xffull), "%s: LDCLRAL w +99", modes[mode]);
            CHECK(data[2] == before[2] && data[11] == before[11] && data[91 + 1] == before[92], "%s: neighbours untouched", modes[mode]);
        }
        /* Crossing 16 bytes: an alignment fault (the dispatcher stops with the exception, not at the end). Once: the
           helper raises it the same way in either mode, and with no vector table the fast path would keep taking
           the resulting instruction abort instead of returning. */
        if (mode == 0) {
            const TestProgram c = TEST_PROGRAM(lse2_crossing);
            fill();
            stop_at = (uint64_t)(uintptr_t)c.end;
            int crossed = run_jit(&m, &c, &init, &jit, trap_to_end);
            /* An alignment fault is a data abort (EC 0x25 at EL1) with DFSC 0x21. */
            CHECK(crossed == 0 && (jit.esr_el1 >> 26) == 0x25 && (jit.esr_el1 & 0x3f) == 0x21,
                  "%s: an access across 16 bytes did not take an alignment fault (ESR %llx)", modes[mode], (unsigned long long)jit.esr_el1);
        }
        printf("lse2 %-11s: %s\n", modes[mode], failures ? "FAIL" : "ok");
    }
    printf("lse2 guest test: %d failures\n", failures);
    return failures != 0;
}

/* ---- SMP: four guest CPUs translating and running the same code at once, sharing memory ---- */

#include <pthread.h>

#define SMP_CPUS 4
static HvMachine smp_m;
static int smp_rc[SMP_CPUS];

static void *smp_cpu(void *arg) {
    int i = (int)(intptr_t)arg;
    HvCpu *cpu = calloc(1, sizeof *cpu);
    HvCpu init;
    memset(&init, 0, sizeof init);
    seed_cpu(&init, 100 + i, (uint64_t)(uintptr_t)stack + 1024 + (uint64_t)i * 2048);
    init.x[0] = (uint64_t)(uintptr_t)data;
    const TestProgram p = TEST_PROGRAM(smp_counter);
    smp_rc[i] = run_jit(&smp_m, &p, &init, cpu, NULL);
    free(cpu);
    return NULL;
}

int mitahoe_test_smp_main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (hv_machine_init(&smp_m, 8 << 20) != 0) return 1;
    data = aligned_alloc(16384, DATA_SIZE);
    stack = aligned_alloc(16384, STACK_SIZE);
    memset(data, 0, DATA_SIZE);
    hv_machine_add_ram(&smp_m, (uint64_t)(uintptr_t)lse2_programs_begin, lse2_programs_finish - lse2_programs_begin,
                       (void *)lse2_programs_begin, 1);
    hv_machine_add_ram(&smp_m, (uint64_t)(uintptr_t)stack, STACK_SIZE, stack, 0);
    hv_machine_add_ram(&smp_m, (uint64_t)(uintptr_t)data, DATA_SIZE, data, 0);
    pthread_t t[SMP_CPUS];
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 64u << 20); /* an HvCpu's TLB on the stack in run_jit's callees */
    for (int i = 0; i < SMP_CPUS; i++) pthread_create(&t[i], &a, smp_cpu, (void *)(intptr_t)i);
    for (int i = 0; i < SMP_CPUS; i++) pthread_join(t[i], NULL);
    uint64_t aligned = ld(data, 8), unaligned = ld(data + 19, 4);
    int failures = 0;
    for (int i = 0; i < SMP_CPUS; i++)
        if (smp_rc[i]) printf("FAIL cpu %d did not finish\n", i), failures++;
    if (aligned != SMP_CPUS * 20000ull) printf("FAIL aligned counter %llu, want %u\n", (unsigned long long)aligned, SMP_CPUS * 20000), failures++;
    if (unaligned != SMP_CPUS * 20000ull) printf("FAIL unaligned (LSE2) counter %llu, want %u\n", (unsigned long long)unaligned, SMP_CPUS * 20000), failures++;
    printf("smp: %d guest CPUs x 20000 LDADDAL, aligned %llu, unaligned %llu, %d failures\n", SMP_CPUS,
           (unsigned long long)aligned, (unsigned long long)unaligned, failures);
    return failures != 0;
}
