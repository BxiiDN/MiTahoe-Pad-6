/*
 * MiTahoe: emulation of Apple-silicon instructions the host lacks.
 * See include/mitahoe_hostemu.h. Encodings follow QEMU's target/arm/tcg/a64.decode
 * and the semantics QEMU's helpers implement (crypto_helper.c, vec_helper.c,
 * vfp_helper.c, translate-a64.c; GPL-2.0-or-later), checked against the Arm ARM.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "mitahoe_hostemu.h"

#include "cpu.h"
#include "exception.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__)
#include <sys/auxv.h>
#endif

#ifndef AT_HWCAP2
#define AT_HWCAP2 26
#endif
/* arch/arm64/include/uapi/asm/hwcap.h */
#define HW_JSCVT (1ul << 13)
#define HW_FCMA (1ul << 14)
#define HW_SHA3 (1ul << 17)
#define HW_SHA512 (1ul << 21)
#define HW_ASIMDFHM (1ul << 23)
#define HW_ILRCPC (1ul << 26)
#define HW_FLAGM (1ul << 27)
#define HW_SB (1ul << 29)
#define HW2_FLAGM2 (1ul << 7)
#define HW2_FRINT (1ul << 8)

/* FEAT_FP16 on the host (Cortex-A55/A77 have it): half-precision arithmetic in hardware, under the guest's FPCR
   (live during a helper), so FZ16, the rounding mode, default NaN and the FPSR flags are exactly the guest's. */
#define HW_ASIMDHP_FPHP ((1ul << 9) | (1ul << 10)) /* HWCAP_FPHP | HWCAP_ASIMDHP */
static int host_fp16;
static uint32_t missing = ~0u; /* until init: assume nothing, so nothing faults */
static int inited;
static uint64_t counts[MITAHOE_FEAT_COUNT];

static const char *const names[MITAHOE_FEAT_COUNT] = {"FlagM", "FlagM2", "JSCVT", "FCMA", "LRCPC2",
                                                       "FRINTTS", "SB", "SHA3", "SHA512", "FHM"};

#include <fenv.h>

/* a + b in half precision, rounded once. */
static _Float16 h_add(_Float16 a, _Float16 b) {
#if defined(__aarch64__)
    if (host_fp16) {
        _Float16 r;
        __asm__(".arch_extension fp16\n\tfadd %h0, %h1, %h2" : "=w"(r) : "w"(a), "w"(b));
        return r;
    }
#endif
    return (_Float16)((float)a + (float)b); /* float's 24 bits make this one rounding too (all but FZ16) */
}

/* a * b + c fused, in half precision, rounded once. Without FP16 hardware: the product is exact in double, the
   sum is taken rounding to odd (toward zero, then the last bit set if anything was lost), and one conversion to
   half rounds that correctly; float FMA then a conversion would round twice. */
static _Float16 h_fma(_Float16 a, _Float16 b, _Float16 c) {
#if defined(__aarch64__)
    if (host_fp16) {
        _Float16 r;
        __asm__(".arch_extension fp16\n\tfmadd %h0, %h1, %h2, %h3" : "=w"(r) : "w"(a), "w"(b), "w"(c));
        return r;
    }
#endif
    fenv_t env;
    fegetenv(&env); /* the guest's rounding mode and its accumulated flags */
    fesetround(FE_TOWARDZERO);
    feclearexcept(FE_INEXACT);
    double s = (double)a * (double)b + (double)c;
    int lost = fetestexcept(FE_INEXACT) != 0;
    fesetenv(&env);
    if (lost && s == s && s - s == 0) { /* finite */
        uint64_t bits;
        memcpy(&bits, &s, 8);
        bits |= 1;
        memcpy(&s, &bits, 8);
    }
    return (_Float16)s;
}

int mitahoe_hostemu_fp16_selftest(void) {
    mitahoe_hostemu_init();
    /* a*b + c whose exact value lies just under the tie between two halves: float FMA rounds it onto the tie and
       the conversion to half then rounds to even, one ulp off. Each must come out as `want`. */
    static const struct { uint16_t a, b, c, want; } cases[] = {
        {0x1001, 0x3bfe, 0x3c01, 0x3c01}, /* 2^-11(1+2^-10) * (1-2^-10) + (1+2^-10) = 1 + 3*2^-11 - 2^-31 */
        {0x1001, 0x3bfe, 0xbc01, 0xbc01}, /* 2^-11 - 2^-31 - (1+2^-10) = -(1 + 2^-11 + 2^-31): past the tie */
        {0x3c00, 0x3c00, 0x3c00, 0x4000}, /* 1*1+1 = 2, exact */
    };
    int bad = 0;
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        _Float16 a, b, c, r;
        memcpy(&a, &cases[i].a, 2), memcpy(&b, &cases[i].b, 2), memcpy(&c, &cases[i].c, 2);
        r = h_fma(a, b, c);
        uint16_t got;
        memcpy(&got, &r, 2);
        if (got != cases[i].want) {
            fprintf(stderr, "fp16 fma case %u: got %#06x, want %#06x\n", i, got, cases[i].want);
            bad++;
        }
    }
    return bad;
}

void mitahoe_hostemu_init(void) {
    if (__atomic_load_n(&inited, __ATOMIC_ACQUIRE)) return;
    unsigned long h1 = 0, h2 = 0;
#if defined(__linux__) && defined(__aarch64__)
    h1 = getauxval(AT_HWCAP);
    h2 = getauxval(AT_HWCAP2);
#endif
    uint32_t m = 0;
    if (!(h1 & HW_FLAGM)) m |= MITAHOE_FEAT_FLAGM;
    if (!(h2 & HW2_FLAGM2)) m |= MITAHOE_FEAT_FLAGM2;
    if (!(h1 & HW_JSCVT)) m |= MITAHOE_FEAT_JSCVT;
    if (!(h1 & HW_FCMA)) m |= MITAHOE_FEAT_FCMA;
    if (!(h1 & HW_ILRCPC)) m |= MITAHOE_FEAT_LRCPC2;
    if (!(h2 & HW2_FRINT)) m |= MITAHOE_FEAT_FRINTTS;
    if (!(h1 & HW_SB)) m |= MITAHOE_FEAT_SB;
    if (!(h1 & HW_SHA3)) m |= MITAHOE_FEAT_SHA3;
    if (!(h1 & HW_SHA512)) m |= MITAHOE_FEAT_SHA512;
    if (!(h1 & HW_ASIMDFHM)) m |= MITAHOE_FEAT_FHM;
    host_fp16 = (h1 & HW_ASIMDHP_FPHP) == HW_ASIMDHP_FPHP;
    const char *force = getenv("MITAHOE_HOSTEMU");
    if (force && !strcmp(force, "all")) m = (1u << MITAHOE_FEAT_COUNT) - 1;
    missing = m;
    __atomic_store_n(&inited, 1, __ATOMIC_RELEASE);
}

uint32_t mitahoe_hostemu_missing(void) {
    mitahoe_hostemu_init();
    return missing;
}

const char *mitahoe_hostemu_feature_name(int bit) { return bit >= 0 && bit < MITAHOE_FEAT_COUNT ? names[bit] : "?"; }

void mitahoe_hostemu_counts(uint64_t out[MITAHOE_FEAT_COUNT]) {
    for (int i = 0; i < MITAHOE_FEAT_COUNT; i++) out[i] = __atomic_load_n(&counts[i], __ATOMIC_RELAXED);
}

/* ---- Decoding ---------------------------------------------------------- */

typedef enum {
    OP_NONE,
    OP_CFINV, OP_RMIF, OP_SETF8, OP_SETF16, /* FlagM */
    OP_AXFLAG, OP_XAFLAG,                   /* FlagM2 */
    OP_FJCVTZS,                             /* JSCVT */
    OP_FCADD, OP_FCMLA, OP_FCMLA_IDX,       /* FCMA */
    OP_FRINT_S, OP_FRINT_V,                 /* FRINTTS */
    OP_EOR3, OP_BCAX, OP_RAX1, OP_XAR,      /* SHA3 */
    OP_SHA512H, OP_SHA512H2, OP_SHA512SU0, OP_SHA512SU1,
    OP_FMLAL_V, OP_FMLAL_IDX,               /* FHM */
} Op;

static int feature_of(Op op) {
    switch (op) {
    case OP_CFINV: case OP_RMIF: case OP_SETF8: case OP_SETF16: return 0;
    case OP_AXFLAG: case OP_XAFLAG: return 1;
    case OP_FJCVTZS: return 2;
    case OP_FCADD: case OP_FCMLA: case OP_FCMLA_IDX: return 3;
    case OP_FRINT_S: case OP_FRINT_V: return 5;
    case OP_EOR3: case OP_BCAX: case OP_RAX1: case OP_XAR: return 7;
    case OP_SHA512H: case OP_SHA512H2: case OP_SHA512SU0: case OP_SHA512SU1: return 8;
    case OP_FMLAL_V: case OP_FMLAL_IDX: return 9;
    default: return -1;
    }
}

static Op decode(uint32_t i) {
    if (i == 0xd500401fu) return OP_CFINV;
    if (i == 0xd500403fu) return OP_XAFLAG;
    if (i == 0xd500405fu) return OP_AXFLAG;
    if ((i & 0xffe07c10u) == 0xba000400u) return OP_RMIF;
    if ((i & 0xfffffc1fu) == 0x3a00080du) return OP_SETF8;
    if ((i & 0xfffffc1fu) == 0x3a00480du) return OP_SETF16;
    if ((i & 0xfffffc00u) == 0x1e7e0000u) return OP_FJCVTZS;
    if ((i & 0xbf20ec00u) == 0x2e00e400u) return OP_FCADD;
    if ((i & 0xbf20e400u) == 0x2e00c400u) return OP_FCMLA;
    if ((i & 0xbf009400u) == 0x2f001000u) return OP_FCMLA_IDX;
    if ((i & 0xffbe7c00u) == 0x1e284000u) return OP_FRINT_S; /* FRINT32Z/32X/64Z/64X, single or double */
    if ((i & 0x9fbfec00u) == 0x0e21e800u) return OP_FRINT_V; /* bit 29 = X, bit 12 = 64 */
    if ((i & 0xffe08000u) == 0xce000000u) return OP_EOR3;
    if ((i & 0xffe08000u) == 0xce200000u) return OP_BCAX;
    if ((i & 0xffe0fc00u) == 0xce608c00u) return OP_RAX1;
    if ((i & 0xffe00000u) == 0xce800000u) return OP_XAR;
    if ((i & 0xffe0fc00u) == 0xce608000u) return OP_SHA512H;
    if ((i & 0xffe0fc00u) == 0xce608400u) return OP_SHA512H2;
    if ((i & 0xffe0fc00u) == 0xce608800u) return OP_SHA512SU1;
    if ((i & 0xfffffc00u) == 0xcec08000u) return OP_SHA512SU0;
    if ((i & 0x9f60fc00u) == 0x0e20ec00u || (i & 0x9f60fc00u) == 0x0e20cc00u) {
        /* FMLAL/FMLSL (U=0, 11101) and FMLAL2/FMLSL2 (U=1, 11001) */
        uint32_t u = (i >> 29) & 1, op1511 = (i >> 11) & 0x1f;
        if ((u == 0 && op1511 == 0x1d) || (u == 1 && op1511 == 0x19)) return OP_FMLAL_V;
    }
    if ((i & 0x9fc03400u) == 0x0f800000u) {
        /* FMLAL(2)/FMLSL(2) by element: bits 15..12 = 0000, 0100 (U=0) or 1000, 1100 (U=1) */
        uint32_t u = (i >> 29) & 1, o = (i >> 12) & 0xf;
        if ((u == 0 && (o == 0 || o == 4)) || (u == 1 && (o == 8 || o == 12))) return OP_FMLAL_IDX;
    }
    return OP_NONE;
}

int mitahoe_hostemu_wants(uint32_t insn) {
    if (!missing) return 0;
    if (__builtin_expect(!inited, 0)) mitahoe_hostemu_init();
    Op op = decode(insn);
    if (op == OP_NONE) return 0;
    return (missing >> feature_of(op)) & 1;
}

int mitahoe_hostemu_rewrite(uint32_t insn, uint32_t out[2]) {
    if (__builtin_expect(!inited, 0)) mitahoe_hostemu_init();
    if (insn == 0xd50330ffu && (missing & MITAHOE_FEAT_SB)) { /* SB: a full barrier and a context sync are stronger */
        out[0] = 0xd5033f9fu; /* DSB SY */
        out[1] = 0xd5033fdfu; /* ISB */
        return 2;
    }
    if ((insn & 0xfffff3ffu) == 0xd503323fu) { /* DSB <option>nXS (FEAT_XS): the plain DSB waits for at least as much */
        static const uint32_t crm[4] = {0x3, 0x7, 0xb, 0xf}; /* OSH, NSH, ISH, SY */
        out[0] = 0xd503309fu | crm[(insn >> 10) & 3] << 8;
        return 1;
    }
    return 0;
}

uint32_t mitahoe_hostemu_rcpc2(uint32_t h, uint32_t *ext) {
    *ext = 0;
    if (!(missing & MITAHOE_FEAT_LRCPC2) || (h & 0x3f200c00u) != 0x19000000u) return h;
    uint32_t size = h >> 30, opc = (h >> 22) & 3, rn = (h >> 5) & 31, rt = h & 31;
    __atomic_fetch_add(&counts[4], 1, __ATOMIC_RELAXED); /* counted at translation */
    if (opc == 0) return size << 30 | 0x089ffc00u | rn << 5 | rt; /* STLUR -> STLR: both store-release */
    uint32_t ldapr = size << 30 | 0x38bfc000u | rn << 5 | rt;        /* LDAPUR -> LDAPR (Armv8.3 LRCPC, which the host has) */
    if (opc == 2 || opc == 3) {                                      /* the sign-extending forms, then SXT */
        static const uint32_t imms[3] = {7, 15, 31};
        if (size > 2) return h;
        uint32_t sf = opc == 2; /* 10: to X, 11: to W */
        *ext = (sf ? 0x93400000u : 0x13000000u) | imms[size] << 10 | rt << 5 | rt;
    }
    return ldapr;
}

/* ---- Helpers on the saved guest state ---------------------------------- */

#define NF (1ull << 31)
#define ZF (1ull << 30)
#define CF (1ull << 29)
#define VF (1ull << 28)

static inline uint64_t xreg(struct HvCpu *c, unsigned r) { return r == 31 ? 0 : c->x[r]; }

static inline uint64_t fpsr_get(void) {
    uint64_t v = 0;
#if defined(__aarch64__)
    __asm__ volatile("mrs %0, fpsr" : "=r"(v));
#endif
    return v;
}
static inline void fpsr_or(uint64_t bits) {
#if defined(__aarch64__)
    uint64_t v = fpsr_get() | bits;
    __asm__ volatile("msr fpsr, %0" ::"r"(v));
#else
    (void)bits;
#endif
}
#define FPSR_IOC 1u
#define FPSR_IXC 16u

typedef union {
    __uint128_t q;
    uint64_t d[2];
    uint32_t s[4];
    uint16_t h[8];
    double fd[2];
    float fs[4];
    _Float16 fh[8];
} Vec;

static inline Vec vget(struct HvCpu *c, unsigned r) { Vec v; v.q = c->v[r]; return v; }
static inline void vset(struct HvCpu *c, unsigned r, Vec v, int q) {
    if (!q) v.d[1] = 0;
    c->v[r] = v.q;
}

static inline uint64_t ror64(uint64_t x, unsigned n) { n &= 63; return n ? (x >> n) | (x << (64 - n)) : x; }
static inline uint64_t rol64(uint64_t x, unsigned n) { return ror64(x, 64 - (n & 63)); }

/* FJCVTZS: double to int32, toward zero, modulo 2^32; Z set only for an exact conversion in range (and not -0). */
static uint32_t fjcvtzs(uint64_t bits, int *exact) {
    uint32_t sign = (uint32_t)(bits >> 63), e = (uint32_t)(bits >> 52) & 0x7ff;
    uint64_t frac = bits & ((1ull << 52) - 1);
    *exact = 0;
    if (e == 0x7ff) { fpsr_or(FPSR_IOC); return 0; }      /* NaN or infinity */
    if (e == 0) {                                          /* zero or subnormal */
        if (frac) fpsr_or(FPSR_IXC);
        *exact = !frac && !sign;
        return 0;
    }
    uint64_t m = frac | 1ull << 52;
    int sh = (int)e - 1075;
    uint64_t ip;      /* integer part, modulo 2^64 */
    int inexact = 0, big = 0;
    if (sh >= 0) {
        ip = sh < 64 ? m << sh : 0;
        big = sh > 10 || (m << sh) >> 31; /* value >= 2^31 */
    } else if (sh > -64) {
        ip = m >> -sh;
        inexact = (m & ((1ull << -sh) - 1)) != 0;
        big = (ip >> 31) != 0;
    } else {
        ip = 0;
        inexact = 1;
    }
    uint32_t r = (uint32_t)ip;
    if (sign) r = 0u - r;
    int in_range = !big || (sign && ip == (1ull << 31) && sh <= 31); /* exactly -2^31 fits */
    if (!in_range) fpsr_or(FPSR_IOC);
    else if (inexact) fpsr_or(FPSR_IXC);
    *exact = in_range && !inexact && !(sign && ip == 0);
    return r;
}

/* FRINT32/FRINT64: round (toward zero, or by FPCR for the X forms) to an integral value that fits intN; else
   Invalid and INTN_MIN. rint() follows the current rounding mode, which during a helper is the guest's FPCR. */
static double frint_n(double x, int x_form, int bits, int *invalid) {
    *invalid = 0;
    if (isnan(x) || isinf(x)) { *invalid = 1; return -ldexp(1.0, bits - 1); }
    double r = x_form ? nearbyint(x) : trunc(x);
    double lim = ldexp(1.0, bits - 1);
    if (r >= lim || r < -lim) { *invalid = 1; return -lim; }
    return r;
}

static void flags_set(struct HvCpu *c, int n, int z, int cf, int v) {
    c->nzcv = (n ? NF : 0) | (z ? ZF : 0) | (cf ? CF : 0) | (v ? VF : 0);
}

uint32_t mitahoe_hostemu_exec(struct HvCpu *c, uint32_t i, uint64_t pc) {
    Op op = decode(i);
    int feat = feature_of(op);
    if (feat >= 0) __atomic_fetch_add(&counts[feat], 1, __ATOMIC_RELAXED);
    unsigned rd = i & 31, rn = (i >> 5) & 31, rm = (i >> 16) & 31, q = (i >> 30) & 1;
    uint64_t f = c->nzcv;
    int N = !!(f & NF), Z = !!(f & ZF), C = !!(f & CF), V = !!(f & VF);

    switch (op) {
    case OP_CFINV: c->nzcv = f ^ CF; return 0;
    case OP_RMIF: {
        uint64_t t = ror64(xreg(c, rn), (i >> 15) & 63);
        uint32_t mask = i & 15;
        if (mask & 8) N = (t >> 3) & 1;
        if (mask & 4) Z = (t >> 2) & 1;
        if (mask & 2) C = (t >> 1) & 1;
        if (mask & 1) V = t & 1;
        flags_set(c, N, Z, C, V);
        return 0;
    }
    case OP_SETF8:
    case OP_SETF16: {
        uint32_t w = (uint32_t)xreg(c, rn), top = op == OP_SETF8 ? 7 : 15;
        N = (w >> top) & 1;
        Z = (w & ((2u << top) - 1)) == 0;
        V = ((w >> (top + 1)) ^ (w >> top)) & 1;
        flags_set(c, N, Z, C, V);
        return 0;
    }
    case OP_AXFLAG: flags_set(c, 0, Z | V, C & !V, 0); return 0;
    case OP_XAFLAG: flags_set(c, !C && !Z, Z && C, C || Z, !C && Z); return 0;
    case OP_FJCVTZS: {
        int exact;
        Vec n = vget(c, rn);
        uint32_t r = fjcvtzs(n.d[0], &exact);
        if (rd != 31) c->x[rd] = r;
        flags_set(c, 0, exact, 0, 0);
        return 0;
    }
    case OP_FCADD: {
        unsigned size = (i >> 22) & 3;
        int rot270 = (i >> 12) & 1;
        Vec n = vget(c, rn), m = vget(c, rm), d;
        d.q = 0;
        if (size == 1) {
            for (int e = 0; e < (q ? 8 : 4); e += 2) {
                _Float16 e1 = rot270 ? m.fh[e + 1] : (_Float16)-m.fh[e + 1];
                _Float16 e3 = rot270 ? (_Float16)-m.fh[e] : m.fh[e];
                d.fh[e] = h_add(n.fh[e], e1);
                d.fh[e + 1] = h_add(n.fh[e + 1], e3);
            }
        } else if (size == 2) {
            for (int e = 0; e < (q ? 4 : 2); e += 2) {
                float e1 = rot270 ? m.fs[e + 1] : -m.fs[e + 1], e3 = rot270 ? -m.fs[e] : m.fs[e];
                d.fs[e] = n.fs[e] + e1;
                d.fs[e + 1] = n.fs[e + 1] + e3;
            }
        } else if (size == 3 && q) {
            double e1 = rot270 ? m.fd[1] : -m.fd[1], e3 = rot270 ? -m.fd[0] : m.fd[0];
            d.fd[0] = n.fd[0] + e1;
            d.fd[1] = n.fd[1] + e3;
        } else {
            hv_raise_undef(c, pc);
            return 1;
        }
        vset(c, rd, d, q);
        return 0;
    }
    case OP_FCMLA:
    case OP_FCMLA_IDX: {
        unsigned size = (i >> 22) & 3, rot = op == OP_FCMLA ? (i >> 11) & 3 : (i >> 13) & 3;
        int idx = -1;
        unsigned mreg = rm;
        if (op == OP_FCMLA_IDX) {
            unsigned h = (i >> 11) & 1, l = (i >> 21) & 1;
            if (size == 1) {
                idx = (int)(h << 1 | l);
                if (!q && h) { hv_raise_undef(c, pc); return 1; }
            } else if (size == 2 && q && !l) {
                idx = (int)h;
            } else {
                hv_raise_undef(c, pc);
                return 1;
            }
        }
        Vec n = vget(c, rn), m = vget(c, mreg), d = vget(c, rd);
        int lanes = size == 1 ? (q ? 8 : 4) : size == 2 ? (q ? 4 : 2) : (q ? 2 : 0);
        if (!lanes || (size == 3 && op == OP_FCMLA_IDX)) { hv_raise_undef(c, pc); return 1; }
        for (int e = 0; e < lanes; e += 2) {
            int me = idx >= 0 ? 2 * idx : e; /* by element: one pair of Vm for every pair */
            double nr, ni, mr, mi, dr, di;
            if (size == 1) nr = n.fh[e], ni = n.fh[e + 1], mr = m.fh[me], mi = m.fh[me + 1], dr = d.fh[e], di = d.fh[e + 1];
            else if (size == 2) nr = n.fs[e], ni = n.fs[e + 1], mr = m.fs[me], mi = m.fs[me + 1], dr = d.fs[e], di = d.fs[e + 1];
            else nr = n.fd[e], ni = n.fd[e + 1], mr = m.fd[me], mi = m.fd[me + 1], dr = d.fd[e], di = d.fd[e + 1];
            double e1, e2, e3, e4;
            switch (rot) {
            case 0: e1 = mr; e2 = nr; e3 = mi; e4 = nr; break;
            case 1: e1 = -mi; e2 = ni; e3 = mr; e4 = ni; break;
            case 2: e1 = -mr; e2 = nr; e3 = -mi; e4 = nr; break;
            default: e1 = mi; e2 = ni; e3 = -mr; e4 = ni; break;
            }
            if (size == 1) {
                d.fh[e] = h_fma((_Float16)e2, (_Float16)e1, (_Float16)dr);
                d.fh[e + 1] = h_fma((_Float16)e4, (_Float16)e3, (_Float16)di);
            } else if (size == 2) {
                d.fs[e] = fmaf((float)e2, (float)e1, (float)dr);
                d.fs[e + 1] = fmaf((float)e4, (float)e3, (float)di);
            } else {
                d.fd[e] = fma(e2, e1, dr);
                d.fd[e + 1] = fma(e4, e3, di);
            }
        }
        vset(c, rd, d, q);
        return 0;
    }
    case OP_FRINT_S: {
        int dbl = (i >> 22) & 1, x_form = (i >> 15) & 1, bits = (i >> 16) & 1 ? 64 : 32, inv;
        Vec n = vget(c, rn), d;
        d.q = 0;
        if (dbl) d.fd[0] = frint_n(n.fd[0], x_form, bits, &inv);
        else d.fs[0] = (float)frint_n(n.fs[0], x_form, bits, &inv);
        if (inv) fpsr_or(FPSR_IOC);
        else if (dbl ? d.fd[0] != n.fd[0] : d.fs[0] != n.fs[0]) fpsr_or(FPSR_IXC);
        c->v[rd] = d.q; /* scalar: the rest of the register is zeroed */
        return 0;
    }
    case OP_FRINT_V: {
        int dbl = (i >> 22) & 1, x_form = (i >> 29) & 1, bits = (i >> 12) & 1 ? 64 : 32, inv, any_inv = 0, any_x = 0;
        if (dbl && !q) { hv_raise_undef(c, pc); return 1; }
        Vec n = vget(c, rn), d;
        d.q = 0;
        for (int e = 0; e < (dbl ? 2 : (q ? 4 : 2)); e++) {
            if (dbl) { d.fd[e] = frint_n(n.fd[e], x_form, bits, &inv); any_x |= !inv && d.fd[e] != n.fd[e]; }
            else { d.fs[e] = (float)frint_n(n.fs[e], x_form, bits, &inv); any_x |= !inv && d.fs[e] != n.fs[e]; }
            any_inv |= inv;
        }
        if (any_inv) fpsr_or(FPSR_IOC);
        if (any_x) fpsr_or(FPSR_IXC);
        vset(c, rd, d, q);
        return 0;
    }
    case OP_EOR3:
    case OP_BCAX: {
        unsigned ra = (i >> 10) & 31;
        Vec n = vget(c, rn), m = vget(c, rm), a = vget(c, ra), d;
        d.q = op == OP_EOR3 ? n.q ^ m.q ^ a.q : n.q ^ (m.q & ~a.q);
        vset(c, rd, d, 1);
        return 0;
    }
    case OP_RAX1: {
        Vec n = vget(c, rn), m = vget(c, rm), d;
        d.d[0] = n.d[0] ^ rol64(m.d[0], 1);
        d.d[1] = n.d[1] ^ rol64(m.d[1], 1);
        vset(c, rd, d, 1);
        return 0;
    }
    case OP_XAR: {
        unsigned imm = (i >> 10) & 63;
        Vec n = vget(c, rn), m = vget(c, rm), d;
        d.d[0] = ror64(n.d[0] ^ m.d[0], imm);
        d.d[1] = ror64(n.d[1] ^ m.d[1], imm);
        vset(c, rd, d, 1);
        return 0;
    }
    case OP_SHA512H:
    case OP_SHA512H2:
    case OP_SHA512SU0:
    case OP_SHA512SU1: {
        Vec n = vget(c, rn), m = vget(c, rm), d = vget(c, rd);
#define S0(x) (ror64(x, 28) ^ ror64(x, 34) ^ ror64(x, 39))
#define S1(x) (ror64(x, 14) ^ ror64(x, 18) ^ ror64(x, 41))
#define s0(x) (ror64(x, 1) ^ ror64(x, 8) ^ ((x) >> 7))
#define s1(x) (ror64(x, 19) ^ ror64(x, 61) ^ ((x) >> 6))
#define CHO(x, y, z) (((x) & ((y) ^ (z))) ^ (z))
#define MAJ(x, y, z) (((x) & (y)) | (((x) | (y)) & (z)))
        uint64_t d0 = d.d[0], d1 = d.d[1];
        if (op == OP_SHA512H) {
            d1 += S1(m.d[1]) + CHO(m.d[1], n.d[0], n.d[1]);
            d0 += S1(d1 + m.d[0]) + CHO(d1 + m.d[0], m.d[1], n.d[0]);
        } else if (op == OP_SHA512H2) {
            d1 += S0(m.d[0]) + MAJ(n.d[0], m.d[1], m.d[0]);
            d0 += S0(d1) + MAJ(d1, m.d[0], m.d[1]);
        } else if (op == OP_SHA512SU0) {
            d0 += s0(d.d[1]);
            d1 += s0(n.d[0]);
        } else {
            d0 += s1(n.d[0]) + m.d[0];
            d1 += s1(n.d[1]) + m.d[1];
        }
        d.d[0] = d0, d.d[1] = d1;
        vset(c, rd, d, 1);
        return 0;
    }
    case OP_FMLAL_V:
    case OP_FMLAL_IDX: {
        int is2 = (i >> 29) & 1, sub, lanes = q ? 4 : 2, idx = -1;
        unsigned mreg = rm;
        if (op == OP_FMLAL_V) {
            sub = (i >> 23) & 1;
        } else {
            sub = (i >> 14) & 1;
            idx = (int)(((i >> 11) & 1) << 2 | ((i >> 21) & 1) << 1 | ((i >> 20) & 1));
            mreg = (i >> 16) & 15;
        }
        Vec n = vget(c, rn), m = vget(c, mreg), d = vget(c, rd);
        int base = is2 ? lanes : 0;
        for (int e = 0; e < lanes; e++) {
            float a = (float)n.fh[base + e], b = (float)m.fh[idx >= 0 ? idx : base + e];
            if (sub) a = -a;
            d.fs[e] = fmaf(a, b, d.fs[e]);
        }
        vset(c, rd, d, q);
        return 0;
    }
    default:
        hv_raise_undef(c, pc);
        return 1;
    }
}
