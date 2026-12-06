/* Host-side test of port/src/hostemu.c (runs on the build machine, x86-64 or arm64).
   1. Decoding: every instruction in hostemu_cases.inc (assembled by LLVM from hostemu_cases.s) is recognised, and
      none in hostemu_negative.inc is.
   2. Semantics: known answers for FlagM/FlagM2, FJCVTZS, FCADD, FCMLA, SHA3, FRINT32/64, FMLAL.
   3. Rewrites: SB, DSB nXS and LDAPUR/STLUR give host instructions that exist on Armv8.3.
   SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "../src/hostemu.c"

void hv_raise_undef(HvCpu *cpu, uint64_t pc) { (void)cpu; fprintf(stderr, "undef at %llx\n", (unsigned long long)pc); }

typedef struct { uint32_t w; const char *text; } Case;
static const Case yes[] = {
#include "hostemu_cases.inc"
};
static const Case no[] = {
#include "hostemu_negative.inc"
};

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t enc(const char *mn) { for (size_t i = 0; i < sizeof yes / sizeof *yes; i++) if (!strncmp(yes[i].text, mn, strlen(mn))) return yes[i].w; return 0; }

int main(void) {
    setenv("MITAHOE_HOSTEMU", "all", 1);
    mitahoe_hostemu_init();
    for (size_t i = 0; i < sizeof yes / sizeof *yes; i++) CHECK(mitahoe_hostemu_wants(yes[i].w), "not recognised: %08x %s", yes[i].w, yes[i].text);
    for (size_t i = 0; i < sizeof no / sizeof *no; i++) CHECK(!mitahoe_hostemu_wants(no[i].w), "taken by mistake: %08x %s", no[i].w, no[i].text);

    CHECK(mitahoe_hostemu_fp16_selftest() == 0, "half-precision FMA rounds once");

    static HvCpu cpu;
    HvCpu *c = &cpu;
    /* CFINV, AXFLAG, XAFLAG */
    c->nzcv = CF; mitahoe_hostemu_exec(c, 0xd500401f, 0); CHECK(c->nzcv == 0, "cfinv %llx", (unsigned long long)c->nzcv);
    c->nzcv = VF | CF; mitahoe_hostemu_exec(c, 0xd500405f, 0); CHECK(c->nzcv == ZF, "axflag V,C -> Z: %llx", (unsigned long long)c->nzcv);
    c->nzcv = 0; mitahoe_hostemu_exec(c, 0xd500403f, 0); CHECK(c->nzcv == NF, "xaflag none -> N: %llx", (unsigned long long)c->nzcv);
    c->nzcv = ZF | CF; mitahoe_hostemu_exec(c, 0xd500403f, 0); CHECK(c->nzcv == (ZF | CF), "xaflag Z,C -> Z,C: %llx", (unsigned long long)c->nzcv);
    c->nzcv = ZF; mitahoe_hostemu_exec(c, 0xd500403f, 0); CHECK(c->nzcv == (CF | VF), "xaflag Z -> C,V: %llx", (unsigned long long)c->nzcv);
    /* RMIF x3, #5, #0xb: rotate x3 right by 5, take N, C, V from bits 3, 1, 0 */
    c->x[3] = 0x1b << 5; c->nzcv = ZF; mitahoe_hostemu_exec(c, enc("rmif"), 0);
    CHECK(c->nzcv == (NF | ZF | CF | VF), "rmif %llx", (unsigned long long)c->nzcv);
    /* SETF8 w7 */
    c->x[7] = 0x180; c->nzcv = CF; mitahoe_hostemu_exec(c, enc("setf8"), 0);
    CHECK(c->nzcv == (NF | CF), "setf8 0x180: %llx", (unsigned long long)c->nzcv);
    c->x[7] = 0x100; c->nzcv = 0; mitahoe_hostemu_exec(c, enc("setf8"), 0);
    CHECK(c->nzcv == (ZF | VF), "setf8 0x100: %llx", (unsigned long long)c->nzcv);
    /* FJCVTZS w1, d2 */
    struct { double in; uint32_t out; int z; } js[] = {
        {3.7, 3, 0}, {-3.0, 0xfffffffdu, 1}, {2147483647.0, 0x7fffffff, 1}, {-2147483648.0, 0x80000000u, 1},
        {2147483648.0, 0x80000000u, 0}, {4294967301.0, 5, 0}, {-0.0, 0, 0}, {0.0, 0, 1}, {NAN, 0, 0}, {INFINITY, 0, 0},
        {-0.5, 0, 0}, {1e300, 0, 0}, {-2147483648.5, 0x80000000u, 0}, {5e-324, 0, 0}};
    for (size_t k = 0; k < sizeof js / sizeof *js; k++) {
        Vec v; v.q = 0; v.fd[0] = js[k].in; c->v[2] = v.q; c->x[1] = 0xdead;
        mitahoe_hostemu_exec(c, enc("fjcvtzs"), 0);
        CHECK(c->x[1] == js[k].out && !!(c->nzcv & ZF) == js[k].z && !(c->nzcv & (NF | CF | VF)),
              "fjcvtzs(%g) = %llx Z=%d, want %x Z=%d", js[k].in, (unsigned long long)c->x[1], !!(c->nzcv & ZF), js[k].out, js[k].z);
    }
    /* FCADD #90: n + i*m; #270: n - i*m. (1+2i), (3+4i) */
    Vec n, m, d;
    memset(&n, 0, sizeof n); memset(&m, 0, sizeof m);
    n.fs[0] = 1, n.fs[1] = 2, m.fs[0] = 3, m.fs[1] = 4;
    c->v[1] = n.q, c->v[2] = m.q;
    mitahoe_hostemu_exec(c, enc("fcadd v0.4s"), 0); d.q = c->v[0];
    CHECK(d.fs[0] == -3 && d.fs[1] == 5, "fcadd 90: %g %g", d.fs[0], d.fs[1]);
    n.fd[0] = 1, n.fd[1] = 2, m.fd[0] = 3, m.fd[1] = 4; c->v[1] = n.q, c->v[2] = m.q;
    mitahoe_hostemu_exec(c, enc("fcadd v0.2d"), 0); d.q = c->v[0];
    CHECK(d.fd[0] == 5 && d.fd[1] == -1, "fcadd 270 (2d): %g %g", d.fd[0], d.fd[1]);
    /* FCMLA #0 then #90 into zero: (1+2i)*(3+4i) = -5+10i; the 2d form (#180 alone) gives -(re*re) and -(re*im) */
    memset(&n, 0, sizeof n); memset(&m, 0, sizeof m);
    n.fs[0] = 1, n.fs[1] = 2, m.fs[0] = 3, m.fs[1] = 4; c->v[1] = n.q, c->v[2] = m.q; c->v[0] = 0;
    uint32_t fc0 = enc("fcmla v0.4s, v1.4s, v2.4s, #0");
    mitahoe_hostemu_exec(c, fc0, 0);
    mitahoe_hostemu_exec(c, (fc0 & ~(3u << 11)) | 1u << 11, 0); /* the same with #90 */
    d.q = c->v[0];
    CHECK(d.fs[0] == -5 && d.fs[1] == 10, "fcmla 0+90: %g %g", d.fs[0], d.fs[1]);
    /* FCMLA by element: v2.s[1] picks pair 1 (5+6i) for every pair */
    memset(&m, 0, sizeof m); m.fs[0] = 9, m.fs[1] = 9, m.fs[2] = 5, m.fs[3] = 6;
    memset(&n, 0, sizeof n); n.fs[0] = 1, n.fs[1] = 0, n.fs[2] = 2, n.fs[3] = 0;
    c->v[1] = n.q, c->v[2] = m.q, c->v[0] = 0;
    mitahoe_hostemu_exec(c, enc("fcmla v0.4s, v1.4s, v2.s[1]"), 0); /* #90: re -= n.im*m.im, im += n.im*m.re; n.im = 0 */
    d.q = c->v[0];
    CHECK(d.fs[0] == 0 && d.fs[1] == 0 && d.fs[2] == 0 && d.fs[3] == 0, "fcmla idx #90 with real n: %g %g %g %g", d.fs[0], d.fs[1], d.fs[2], d.fs[3]);
    n.fs[1] = 1; c->v[1] = n.q; c->v[0] = 0; /* n0 = 1+i: re = -6, im = 5 */
    mitahoe_hostemu_exec(c, enc("fcmla v0.4s, v1.4s, v2.s[1]"), 0); d.q = c->v[0];
    CHECK(d.fs[0] == -6 && d.fs[1] == 5, "fcmla idx #90: %g %g", d.fs[0], d.fs[1]);
    /* EOR3, BCAX, RAX1, XAR */
    Vec a; a.d[0] = 0xff00ff00ff00ff00ull, a.d[1] = 1; n.d[0] = 0x0f0f0f0f0f0f0f0full, n.d[1] = 2; m.d[0] = 0x3333333333333333ull, m.d[1] = 4;
    c->v[1] = n.q, c->v[2] = m.q, c->v[3] = a.q;
    mitahoe_hostemu_exec(c, enc("eor3"), 0); d.q = c->v[0];
    CHECK(d.d[0] == (n.d[0] ^ m.d[0] ^ a.d[0]) && d.d[1] == 7, "eor3");
    mitahoe_hostemu_exec(c, enc("bcax"), 0); d.q = c->v[0];
    CHECK(d.d[0] == (n.d[0] ^ (m.d[0] & ~a.d[0])), "bcax");
    mitahoe_hostemu_exec(c, enc("rax1"), 0); d.q = c->v[0];
    CHECK(d.d[0] == (n.d[0] ^ (m.d[0] << 1 | m.d[0] >> 63)) && d.d[1] == (2 ^ 8), "rax1");
    mitahoe_hostemu_exec(c, enc("xar"), 0); d.q = c->v[0];
    CHECK(d.d[0] == ror64(n.d[0] ^ m.d[0], 13), "xar");
    /* FRINT32Z s0, s1 and FRINT64X d0, d1 */
    memset(&n, 0, sizeof n); n.fs[0] = -2.75f; c->v[1] = n.q;
    mitahoe_hostemu_exec(c, enc("frint32z s0"), 0); d.q = c->v[0];
    CHECK(d.fs[0] == -2.0f && d.d[1] == 0, "frint32z -2.75: %g", d.fs[0]);
    n.fs[0] = 3e9f; c->v[1] = n.q;
    mitahoe_hostemu_exec(c, enc("frint32z s0"), 0); d.q = c->v[0];
    CHECK(d.fs[0] == -2147483648.0f, "frint32z 3e9 -> INT32_MIN: %g", d.fs[0]);
    memset(&n, 0, sizeof n); n.fd[0] = 2.5; c->v[1] = n.q;
    mitahoe_hostemu_exec(c, enc("frint64x d0"), 0); d.q = c->v[0];
    CHECK(d.fd[0] == 2.0, "frint64x 2.5 (ties to even): %g", d.fd[0]);
    /* FMLAL v0.2s, v1.2h, v2.2h and FMLSL2 by element */
    memset(&n, 0, sizeof n); memset(&m, 0, sizeof m); memset(&d, 0, sizeof d);
    n.fh[0] = 1.5, n.fh[1] = 2, n.fh[2] = 3, n.fh[3] = 4; m.fh[0] = 2, m.fh[1] = 0.5; d.fs[0] = 1, d.fs[1] = 1;
    c->v[1] = n.q, c->v[2] = m.q, c->v[0] = d.q;
    mitahoe_hostemu_exec(c, enc("fmlal v0.2s"), 0); d.q = c->v[0];
    CHECK(d.fs[0] == 4 && d.fs[1] == 2 && d.d[1] == 0, "fmlal: %g %g", d.fs[0], d.fs[1]);
    memset(&m, 0, sizeof m); m.fh[2] = 10; c->v[15] = m.q; c->v[0] = 0;
    mitahoe_hostemu_exec(c, enc("fmlsl2 v0.2s, v1.2h, v15.h[2]"), 0); d.q = c->v[0];
    CHECK(d.fs[0] == -30 && d.fs[1] == -40, "fmlsl2 idx: %g %g", d.fs[0], d.fs[1]);
    /* Rewrites */
    uint32_t out[2];
    CHECK(mitahoe_hostemu_rewrite(0xd50330ff, out) == 2 && out[0] == 0xd5033f9f && out[1] == 0xd5033fdf, "sb");
    CHECK(mitahoe_hostemu_rewrite(0xd5033a3f, out) == 1 && out[0] == 0xd5033b9f, "dsb ishnxs -> dsb ish: %08x", out[0]);
    uint32_t ext;
    /* ldapur w0, [x1] -> ldapr w0, [x1]; ldapursb x2, [x3] -> ldaprb w2, [x3]; sxtb x2, w2; stlur x4, [x5] -> stlr */
    CHECK(mitahoe_hostemu_rcpc2(0x99400020, &ext) == 0xb8bfc020 && !ext, "ldapur w0");
    CHECK(mitahoe_hostemu_rcpc2(0x19800062, &ext) == 0x38bfc062 && ext == 0x93401c42, "ldapursb x2: ext %08x", ext);
    CHECK(mitahoe_hostemu_rcpc2(0xd90000a4, &ext) == 0xc89ffca4 && !ext, "stlur x4");
    CHECK(mitahoe_hostemu_rcpc2(0x59c000e6 & ~(0x1ffu << 12), &ext) == 0x78bfc0e6 && ext == 0x13003cc6, "ldapursh w6: ext %08x", ext);
    CHECK(mitahoe_hostemu_rcpc2(0x99800128, &ext) == 0xb8bfc128 && ext == 0x93407d08, "ldapursw x8: ext %08x", ext);
    printf("%s: %zu recognised, %zu neighbours left alone, %d failures\n", failures ? "FAIL" : "PASS",
           sizeof yes / sizeof *yes, sizeof no / sizeof *no, failures);
    return failures != 0;
}
