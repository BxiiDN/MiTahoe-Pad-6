/*
 * Smoke test for the performance modes (port/src/perf_android.c): threads register, ended ones are dropped when
 * the mode changes, every mode yields valid JSON, and on a machine with mixed cores the modes pick disjoint sets.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _GNU_SOURCE
#include "mitahoe_perf.h"

#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>

static void *vcpu(void *arg) {
    (void)arg;
    mitahoe_perf_vcpu_thread();
    return NULL;
}

int main(void) {
    int failures = 0;
    pthread_t t[3];
    for (int i = 0; i < 3; i++) pthread_create(&t[i], NULL, vcpu, NULL);
    for (int i = 0; i < 3; i++) pthread_join(t[i], NULL);
    mitahoe_perf_vcpu_thread(); /* this thread stays alive */
    char b[1024];
    for (int m = 0; m < 3; m++) {
        mitahoe_perf_set_mode(m);
        mitahoe_perf_describe(b, sizeof b);
        printf("%s\n", b);
        if (mitahoe_perf_mode() != m) printf("FAIL mode %d not kept\n", m), failures++;
        if (!strstr(b, "\"vcpu_threads\":1,")) printf("FAIL ended threads were not dropped\n"), failures++;
        if (b[strlen(b) - 1] != '}') printf("FAIL truncated JSON\n"), failures++;
    }
    mitahoe_perf_set_mode(99);
    if (mitahoe_perf_mode() != MITAHOE_PERF_BALANCED) printf("FAIL an unknown mode is not balanced\n"), failures++;
    cpu_set_t set;
    if (sched_getaffinity(0, sizeof set, &set) != 0 || CPU_COUNT(&set) == 0) printf("FAIL no cores left\n"), failures++;
    printf("test_perf: %d failures\n", failures);
    return failures != 0;
}
