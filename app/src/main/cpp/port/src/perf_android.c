/*
 * MiTahoe: performance/power modes for the guest's CPU threads.
 *
 * The Snapdragon 870 has three clusters: four Cortex-A55 (little), three Cortex-A77 and one faster A77 (prime).
 * Cores are classed by /sys/devices/system/cpu/cpuN/cpu_capacity (or, without it, cpuinfo_max_freq), so this
 * works on any big.LITTLE device, not only on the Pad 6.
 *
 *   performance: vCPU threads on the big and prime cores, highest priority an app may take.
 *   balanced:    vCPU threads on the big and prime cores, moderate priority; the little cores stay free for
 *                Android, the display and the GPU driver's threads.
 *   powersave:   vCPU threads on the little cores, normal priority (the screen is also capped at 30 Hz by the app).
 *
 * The mode can change while the machine runs: every registered vCPU thread is moved at once.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _GNU_SOURCE
#include "mitahoe_perf.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#define MAX_CPUS 32
#define MAX_THREADS 64

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static int mode = MITAHOE_PERF_BALANCED;
static pid_t tids[MAX_THREADS];
static int ntids;
static int probed, ncpus;
static long capacity[MAX_CPUS];

static long read_long(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    long v = -1;
    if (fscanf(f, "%ld", &v) != 1) v = -1;
    fclose(f);
    return v;
}

static void probe(void) {
    if (probed) return;
    probed = 1;
    long n = sysconf(_SC_NPROCESSORS_CONF);
    ncpus = n > 0 && n <= MAX_CPUS ? (int)n : 0;
    for (int i = 0; i < ncpus; i++) {
        char p[96];
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpu_capacity", i);
        long c = read_long(p);
        if (c <= 0) {
            snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", i);
            c = read_long(p);
        }
        capacity[i] = c;
    }
}

/* The set of cores for a mode. Empty (no topology) means: leave the affinity alone. */
static int cores_for(int m, cpu_set_t *set) {
    probe();
    CPU_ZERO(set);
    long lo = -1, hi = -1;
    for (int i = 0; i < ncpus; i++) {
        if (capacity[i] <= 0) continue;
        if (lo < 0 || capacity[i] < lo) lo = capacity[i];
        if (capacity[i] > hi) hi = capacity[i];
    }
    if (lo < 0 || lo == hi) return 0; /* unknown, or all cores alike: nothing to choose */
    int count = 0;
    for (int i = 0; i < ncpus; i++) {
        if (capacity[i] <= 0) continue;
        int little = capacity[i] == lo;
        if (m == MITAHOE_PERF_POWERSAVE ? little : !little) {
            CPU_SET(i, set);
            count++;
        }
    }
    return count;
}

static int nice_for(int m) { return m == MITAHOE_PERF_PERFORMANCE ? -10 : m == MITAHOE_PERF_BALANCED ? -4 : 0; }

static void apply(pid_t tid, int m) {
    cpu_set_t set;
    if (cores_for(m, &set)) sched_setaffinity(tid, sizeof set, &set);
    else {
        /* No topology: allow every core. */
        CPU_ZERO(&set);
        for (int i = 0; i < (ncpus ? ncpus : MAX_CPUS); i++) CPU_SET(i, &set);
        sched_setaffinity(tid, sizeof set, &set);
    }
    /* An app may raise its own threads' priority only so far; the closest allowed value is kept. */
    for (int nice = nice_for(m); nice <= 0; nice++)
        if (setpriority(PRIO_PROCESS, tid, nice) == 0) break;
}

void mitahoe_perf_vcpu_thread(void) {
    pid_t tid = (pid_t)syscall(SYS_gettid);
    pthread_mutex_lock(&mu);
    int known = 0;
    for (int i = 0; i < ntids; i++) known |= tids[i] == tid;
    if (!known && ntids < MAX_THREADS) tids[ntids++] = tid;
    int m = mode;
    pthread_mutex_unlock(&mu);
    apply(tid, m);
}

void mitahoe_perf_set_mode(int m) {
    if (m < MITAHOE_PERF_POWERSAVE || m > MITAHOE_PERF_PERFORMANCE) m = MITAHOE_PERF_BALANCED;
    pthread_mutex_lock(&mu);
    mode = m;
    /* Threads that have ended fail with ESRCH and are dropped. */
    int keep = 0;
    for (int i = 0; i < ntids; i++) {
        if (syscall(SYS_tgkill, getpid(), tids[i], 0) == 0) {
            apply(tids[i], m);
            tids[keep++] = tids[i];
        }
    }
    ntids = keep;
    pthread_mutex_unlock(&mu);
}

int mitahoe_perf_mode(void) { return mode; }

int mitahoe_perf_describe(char *out, size_t len) {
    cpu_set_t set;
    pthread_mutex_lock(&mu);
    int m = mode, n = ntids;
    pthread_mutex_unlock(&mu);
    int count = cores_for(m, &set);
    int w = snprintf(out, len, "{\"mode\":%d,\"vcpu_threads\":%d,\"cores\":[", m, n);
    int first = 1;
    for (int i = 0; i < ncpus && w < (int)len; i++)
        if (count && CPU_ISSET(i, &set)) w += snprintf(out + w, len - (size_t)w, "%s%d", first ? "" : ",", i), first = 0;
    if (w < (int)len) w += snprintf(out + w, len - (size_t)w, "],\"capacity\":[");
    for (int i = 0; i < ncpus && w < (int)len; i++) w += snprintf(out + w, len - (size_t)w, "%s%ld", i ? "," : "", capacity[i]);
    if (w < (int)len) w += snprintf(out + w, len - (size_t)w, "]}");
    return w;
}
