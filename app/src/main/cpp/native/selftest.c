/*
 * MiTahoe: Henge's own instruction-level test suites, run on this device.
 *
 * Each suite runs guest programs natively and through the JIT and compares
 * every register (tests/harness.S). They run in a forked child, so a program
 * the host CPU cannot run natively (an Armv8.4+ instruction on Snapdragon
 * 870) ends that child with SIGILL instead of the app; the report says so.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "mitahoe_native.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#if defined(__ANDROID__)
#include <malloc.h>
#endif

void mitahoe_crash_report_install(void);

int mitahoe_test_classify_main(void);
int mitahoe_test_operands_main(void);
int mitahoe_test_jit_main(void);
int mitahoe_test_mem_main(void);
int mitahoe_test_mmu_main(void);
int mitahoe_test_exc_main(void);
int mitahoe_test_jit_region_main(void);
int mitahoe_test_dt_fixup_main(void);
int mitahoe_test_lse2_main(void);
int mitahoe_test_smp_main(void);
int mitahoe_test_code_cache_main(void);

typedef struct { const char *name, *what; int (*fn)(void); } Suite;
static const Suite suites[] = {
    {"classify", "instruction classifier", mitahoe_test_classify_main},
    {"operands", "operand decoder", mitahoe_test_operands_main},
    {"jit_region", "JIT memory (W^X dual mapping, cache maintenance)", mitahoe_test_jit_region_main},
    {"code_cache", "the machine's code cache: written, cleaned, invalidated, run (as a real VM does)", mitahoe_test_code_cache_main},
    {"jit", "translated blocks vs native (CPU)", mitahoe_test_jit_main},
    {"mem", "loads, stores, atomics (RAM)", mitahoe_test_mem_main},
    {"mmu", "guest MMU and TLB", mitahoe_test_mmu_main},
    {"exc", "exceptions and system registers", mitahoe_test_exc_main},
    {"dt_fixup", "device-tree identity rewrite", mitahoe_test_dt_fixup_main},
    {"lse2", "unaligned atomics inside 16 bytes (LSE2), as the guest sees them", mitahoe_test_lse2_main},
    {"smp", "four guest CPUs at once: shared translation, atomics without lost updates", mitahoe_test_smp_main},
};

typedef struct { int (*fn)(void); int rc; } Run;
static void *run_thread(void *arg) {
    Run *r = arg;
    r->rc = r->fn();
    return NULL;
}

static void json_str(char **out, size_t *n, size_t *cap, const char *s, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (*n + 8 >= *cap) { *cap = *cap * 2 + 1024; *out = realloc(*out, *cap); }
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') (*out)[(*n)++] = '\\', (*out)[(*n)++] = (char)c;
        else if (c == '\n') (*out)[(*n)++] = '\\', (*out)[(*n)++] = 'n';
        else if (c < 0x20) (*out)[(*n)++] = ' ';
        else (*out)[(*n)++] = (char)c;
    }
}

static void append(char **out, size_t *n, size_t *cap, const char *s) {
    size_t L = strlen(s);
    if (*n + L + 1 >= *cap) { *cap = (*n + L) * 2 + 1024; *out = realloc(*out, *cap); }
    memcpy(*out + *n, s, L);
    *n += L;
    (*out)[*n] = 0;
}

char *mitahoe_selftest_json(const char *which) {
    size_t n = 0, cap = 4096;
    char *out = malloc(cap);
    out[0] = 0;
    append(&out, &n, &cap, "{\"suites\":[");
    int first = 1;
    for (size_t s = 0; s < sizeof suites / sizeof *suites; s++) {
        if (which && *which && strcmp(which, "all") && strcmp(which, suites[s].name)) continue;
        int pipefd[2];
        if (pipe(pipefd) != 0) break;
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        pid_t pid = fork();
        if (pid == 0) {
            close(pipefd[0]);
            dup2(pipefd[1], 1);
            dup2(pipefd[1], 2);
            setvbuf(stdout, NULL, _IONBF, 0);
            mitahoe_crash_report_install(); /* a SIGILL/SIGSEGV says where (pc, instruction) in the report */
#if defined(__ANDROID__) && defined(M_BIONIC_SET_HEAP_TAGGING_LEVEL)
            /* Untagged heap pointers: the suites map heap memory into the guest at PA = host address. */
            mallopt(M_BIONIC_SET_HEAP_TAGGING_LEVEL, M_HEAP_TAGGING_LEVEL_NONE);
#endif
            /* A test keeps a whole HvCpu (megabytes of TLB) on its stack. */
            pthread_attr_t a;
            pthread_attr_init(&a);
            pthread_attr_setstacksize(&a, 96u << 20);
            Run r = {suites[s].fn, 99};
            pthread_t t;
            if (pthread_create(&t, &a, run_thread, &r) != 0) _exit(98);
            pthread_join(t, NULL);
            fflush(stdout);
            _exit(r.rc & 0x7f);
        }
        close(pipefd[1]);
        char *log = NULL;
        size_t ln = 0, lcap = 0;
        char buf[4096];
        int status = 0, done = 0, timed_out = 0;
        for (;;) {
            struct pollfd p = {pipefd[0], POLLIN, 0};
            int r = poll(&p, 1, 1000);
            if (r > 0) {
                ssize_t k = read(pipefd[0], buf, sizeof buf);
                if (k <= 0) break;
                if (ln + (size_t)k + 1 > lcap) { lcap = (ln + (size_t)k) * 2 + 4096; log = realloc(log, lcap); }
                memcpy(log + ln, buf, (size_t)k);
                ln += (size_t)k;
            }
            clock_gettime(CLOCK_MONOTONIC, &t1);
            if (t1.tv_sec - t0.tv_sec > 300) { kill(pid, SIGKILL); timed_out = 1; break; }
        }
        close(pipefd[0]);
        if (waitpid(pid, &status, 0) == pid) done = 1;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double secs = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
        char head[512];
        const char *result;
        int sig = 0;
        if (timed_out) result = "timeout";
        else if (done && WIFEXITED(status)) result = WEXITSTATUS(status) == 0 ? "pass" : "fail";
        else if (done && WIFSIGNALED(status)) { result = "crashed"; sig = WTERMSIG(status); }
        else result = "unknown";
        snprintf(head, sizeof head, "%s{\"name\":\"%s\",\"what\":\"%s\",\"result\":\"%s\",\"exit\":%d,\"signal\":%d,\"seconds\":%.2f,\"log\":\"",
                 first ? "" : ",", suites[s].name, suites[s].what, result, done && WIFEXITED(status) ? WEXITSTATUS(status) : -1,
                 sig, secs);
        append(&out, &n, &cap, head);
        /* the last 6 KB of output is what matters */
        size_t from = ln > 6144 ? ln - 6144 : 0;
        if (log) json_str(&out, &n, &cap, log + from, ln - from);
        out[n] = 0;
        append(&out, &n, &cap, "\"}");
        free(log);
        first = 0;
    }
    append(&out, &n, &cap, "]}");
    return out;
}

/* ---- The GPU self-test (pvg-vulkan's mitahoe_selftest), in a child process per driver ----
   A child, so each driver gets a fresh Vulkan instance and a crashing driver cannot take the app with it. */
size_t pvg_vulkan_mitahoe_gpu_selftest(uint8_t *out, size_t cap);

char *mitahoe_gpu_selftest_json(const char *icd_path) {
    int pipefd[2];
    if (pipe(pipefd) != 0) return strdup("{\"passed\":0,\"of\":3,\"error\":\"pipe\"}");
    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        if (icd_path && *icd_path) setenv("MITAHOE_VK_ICD", icd_path, 1);
        else unsetenv("MITAHOE_VK_ICD");
        static uint8_t buf[8192];
        size_t n = pvg_vulkan_mitahoe_gpu_selftest(buf, sizeof buf);
        if (n >= sizeof buf) n = sizeof buf - 1;
        ssize_t w = write(pipefd[1], buf, n);
        (void)w;
        _exit(0);
    }
    close(pipefd[1]);
    if (pid < 0) {
        close(pipefd[0]);
        return strdup("{\"passed\":0,\"of\":3,\"error\":\"fork\"}");
    }
    char *res = calloc(1, 8192);
    size_t got = 0;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        struct pollfd p = {pipefd[0], POLLIN, 0};
        int r = poll(&p, 1, 1000);
        if (r > 0) {
            ssize_t k = read(pipefd[0], res + got, 8191 - got);
            if (k <= 0) break;
            got += (size_t)k;
        }
        clock_gettime(CLOCK_MONOTONIC, &t1);
        if (t1.tv_sec - t0.tv_sec > 120) {
            kill(pid, SIGKILL);
            break;
        }
    }
    close(pipefd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (!got) {
        snprintf(res, 8192, "{\"passed\":0,\"of\":3,\"error\":\"the test process %s\"}",
                 WIFSIGNALED(status) ? "crashed (in the driver?)" : "gave no report (timed out?)");
    }
    return res;
}
