/*
 * MiTahoe: a last-chance report for a fatal signal (SIGILL, SIGSEGV, SIGBUS, SIGFPE, SIGTRAP), written with
 * write(2) to stderr: where the host was (pc, lr, the instruction words around pc, x0..x30, the fault address).
 * Henge's own handler (host/vm.c, on_ill) runs first when a machine exists and hands the signal back here.
 * After the report the default action is restored and the instruction runs again, so the process still ends
 * with the same signal. SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <ucontext.h>
#include <unistd.h>

static volatile int crash_fd = 2;
static void put(const char *s) { (void)!write(crash_fd, s, strlen(s)); }

/* Where the report goes: stderr by default; the app's log file when stderr is a pipe a dying process cannot drain. */
void mitahoe_crash_report_fd(int fd) { crash_fd = fd >= 0 ? fd : 2; }
static void hex(uint64_t v) {
    char b[19] = "0x";
    int n = 2;
    for (int i = 60; i >= 0; i -= 4) {
        int d = (int)(v >> i) & 15;
        if (n == 2 && d == 0 && i) continue;
        b[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
    }
    b[n] = 0;
    put(b);
}

/* Readable: inside a mapping we can read without faulting again (checked with a pipe write, no signal). */
static int readable(uint64_t at) {
    int p[2];
    if (pipe(p) != 0) return 0;
    int ok = write(p[1], (const void *)(uintptr_t)at, 4) == 4;
    close(p[0]);
    close(p[1]);
    return ok;
}

static void on_fatal(int sig, siginfo_t *info, void *ctx) {
    ucontext_t *uc = ctx;
    uint64_t pc = uc->uc_mcontext.pc;
    put("\n[crash] signal ");
    hex((uint64_t)sig);
    put(" code ");
    hex((uint64_t)(unsigned)info->si_code);
    put(" pc ");
    hex(pc);
    put(" lr ");
    hex(uc->uc_mcontext.regs[30]);
    put(" sp ");
    hex(uc->uc_mcontext.sp);
    put(" addr ");
    hex((uint64_t)(uintptr_t)info->si_addr);
    put("\n[crash] words from pc-32:");
    for (int k = -8; k <= 4; k++) {
        uint64_t at = pc + (uint64_t)(int64_t)(k * 4);
        put(k == 0 ? " [" : " ");
        if (readable(at)) hex(*(const uint32_t *)(uintptr_t)at);
        else put("?");
        if (k == 0) put("]");
    }
    put("\n[crash]");
    for (int i = 0; i < 31; i++) {
        put(" x");
        hex((uint64_t)i);
        put("=");
        hex(uc->uc_mcontext.regs[i]);
        if (i % 6 == 5) put("\n[crash]");
    }
    put("\n");
    signal(sig, SIG_DFL); /* the instruction runs again and the process ends with this signal */
}

void mitahoe_crash_report_install(void) {
    static int done;
    if (done) return;
    done = 1;
    static uint8_t alt[64 * 1024];
    stack_t ss = {.ss_sp = alt, .ss_size = sizeof alt};
    sigaltstack(&ss, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_fatal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    int sigs[] = {SIGILL, SIGSEGV, SIGBUS, SIGFPE, SIGTRAP};
    for (unsigned i = 0; i < sizeof sigs / sizeof *sigs; i++) sigaction(sigs[i], &sa, NULL);
}
