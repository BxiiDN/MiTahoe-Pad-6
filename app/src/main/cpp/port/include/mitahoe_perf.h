/*
 * MiTahoe: performance/power modes for the guest's CPU threads. See port/src/perf_android.c.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef MITAHOE_PERF_H
#define MITAHOE_PERF_H
#include <stddef.h>

enum { MITAHOE_PERF_POWERSAVE = 0, MITAHOE_PERF_BALANCED = 1, MITAHOE_PERF_PERFORMANCE = 2 };

/* Called by each guest CPU thread as it starts: places it per the current mode. */
void mitahoe_perf_vcpu_thread(void);
/* Changes the mode and moves every running guest CPU thread. */
void mitahoe_perf_set_mode(int mode);
int mitahoe_perf_mode(void);
/* JSON: mode, number of vCPU threads, the cores they may use, every core's capacity. */
int mitahoe_perf_describe(char *out, size_t len);

#endif
