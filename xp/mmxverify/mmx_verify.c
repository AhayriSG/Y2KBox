/*
 * Y2KBox Two-Stage MMX Verification Harness (Stage 0 / Stage 1 / Stage 2)
 *
 * Generates deterministic directed + randomized MMX/SSE1-MMX/SSE2-MMX test
 * corpora covering all 76 operation IDs (core MMX ALU/multiply/pack/unpack/
 * shift, SSE1/SSE2 MMX extensions, MMX<->XMM FP conversions, x87 aliasing &
 * 0xFFFF exponent fill, deferred enter_mmx, EMMS cleanup, 8-register MMX
 * pipelines, and 8-register XMM-cache interleaving), executes them on native
 * x86 hardware via mmx_hw_ops.S, and compares Stage 1 (HW vs SoftFloat) and
 * Stage 2 (Fast-Path Matrix vs SoftFloat) with full 256-byte state capture.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define _POSIX_C_SOURCE 200809L

#include "mmx_verify.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/utsname.h>
#endif

/* -------------------------------------------------------------------------
 * Deterministic SplitMix64 PRNG
 * ------------------------------------------------------------------------- */
typedef struct Rng {
    uint64_t state;
} Rng;

static uint64_t rng_next(Rng *r)
{
    uint64_t z = (r->state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static uint32_t rng_u32(Rng *r) { return (uint32_t)rng_next(r); }

/* -------------------------------------------------------------------------
 * Operation metadata table
 * ------------------------------------------------------------------------- */
typedef struct MmxOpDesc {
    MmxOpId     id;
    const char *name;
    const char *group;
    int         submodes;   /* Number of extra submodes */
    bool        uses_mxcsr; /* Sweeps MXCSR RCs/DAZ/FTZ */
    bool        is_seq;     /* Multi-instruction sequence */
} MmxOpDesc;

static const MmxOpDesc kOps[MMX_OP_COUNT] = {
    { MMX_OP_MOVD,                "MOVD",               "move",    3, false, false },
    { MMX_OP_MOVQ,                "MOVQ",               "move",    4, false, false },
    { MMX_OP_MOVNTQ,              "MOVNTQ",             "move",    1, false, false },
    { MMX_OP_MOVQ2DQ,             "MOVQ2DQ",            "move",    1, false, false },
    { MMX_OP_MOVDQ2Q,             "MOVDQ2Q",            "move",    1, false, false },
    { MMX_OP_MASKMOVQ,            "MASKMOVQ",           "move",    1, false, false },

    { MMX_OP_PADDB,               "PADDB",              "addsub",  3, false, false },
    { MMX_OP_PADDW,               "PADDW",              "addsub",  3, false, false },
    { MMX_OP_PADDD,               "PADDD",              "addsub",  3, false, false },
    { MMX_OP_PADDQ,               "PADDQ",              "addsub",  3, false, false },
    { MMX_OP_PADDSB,              "PADDSB",             "addsub",  3, false, false },
    { MMX_OP_PADDSW,              "PADDSW",             "addsub",  3, false, false },
    { MMX_OP_PADDUSB,             "PADDUSB",            "addsub",  3, false, false },
    { MMX_OP_PADDUSW,             "PADDUSW",            "addsub",  3, false, false },
    { MMX_OP_PSUBB,               "PSUBB",              "addsub",  3, false, false },
    { MMX_OP_PSUBW,               "PSUBW",              "addsub",  3, false, false },
    { MMX_OP_PSUBD,               "PSUBD",              "addsub",  3, false, false },
    { MMX_OP_PSUBQ,               "PSUBQ",              "addsub",  3, false, false },
    { MMX_OP_PSUBSB,              "PSUBSB",             "addsub",  3, false, false },
    { MMX_OP_PSUBSW,              "PSUBSW",             "addsub",  3, false, false },
    { MMX_OP_PSUBUSB,             "PSUBUSB",            "addsub",  3, false, false },
    { MMX_OP_PSUBUSW,             "PSUBUSW",            "addsub",  3, false, false },

    { MMX_OP_PMULLW,              "PMULLW",             "mul",     3, false, false },
    { MMX_OP_PMULHW,              "PMULHW",             "mul",     3, false, false },
    { MMX_OP_PMULHUW,             "PMULHUW",            "mul",     3, false, false },
    { MMX_OP_PMULUDQ,             "PMULUDQ",            "mul",     3, false, false },
    { MMX_OP_PMADDWD,             "PMADDWD",            "mul",     3, false, false },

    { MMX_OP_PAND,                "PAND",               "logic",   3, false, false },
    { MMX_OP_PANDN,               "PANDN",              "logic",   3, false, false },
    { MMX_OP_POR,                 "POR",                "logic",   3, false, false },
    { MMX_OP_PXOR,                "PXOR",               "logic",   3, false, false },
    { MMX_OP_PCMPEQB,             "PCMPEQB",            "cmp",     3, false, false },
    { MMX_OP_PCMPEQW,             "PCMPEQW",            "cmp",     3, false, false },
    { MMX_OP_PCMPEQD,             "PCMPEQD",            "cmp",     3, false, false },
    { MMX_OP_PCMPGTB,             "PCMPGTB",            "cmp",     3, false, false },
    { MMX_OP_PCMPGTW,             "PCMPGTW",            "cmp",     3, false, false },
    { MMX_OP_PCMPGTD,             "PCMPGTD",            "cmp",     3, false, false },

    { MMX_OP_PACKSSWB,            "PACKSSWB",           "pack",    3, false, false },
    { MMX_OP_PACKUSWB,            "PACKUSWB",           "pack",    3, false, false },
    { MMX_OP_PACKSSDW,            "PACKSSDW",           "pack",    3, false, false },
    { MMX_OP_PUNPCKLBW,           "PUNPCKLBW",          "pack",    3, false, false },
    { MMX_OP_PUNPCKLWD,           "PUNPCKLWD",          "pack",    3, false, false },
    { MMX_OP_PUNPCKLDQ,           "PUNPCKLDQ",          "pack",    3, false, false },
    { MMX_OP_PUNPCKHBW,           "PUNPCKHBW",          "pack",    3, false, false },
    { MMX_OP_PUNPCKHWD,           "PUNPCKHWD",          "pack",    3, false, false },
    { MMX_OP_PUNPCKHDQ,           "PUNPCKHDQ",          "pack",    3, false, false },

    { MMX_OP_PSLLW,               "PSLLW",              "shift",   8, false, false },
    { MMX_OP_PSLLD,               "PSLLD",              "shift",   8, false, false },
    { MMX_OP_PSLLQ,               "PSLLQ",              "shift",   8, false, false },
    { MMX_OP_PSRLW,               "PSRLW",              "shift",   8, false, false },
    { MMX_OP_PSRLD,               "PSRLD",              "shift",   8, false, false },
    { MMX_OP_PSRLQ,               "PSRLQ",              "shift",   8, false, false },
    { MMX_OP_PSRAW,               "PSRAW",              "shift",   8, false, false },
    { MMX_OP_PSRAD,               "PSRAD",              "shift",   8, false, false },

    { MMX_OP_PAVGB,               "PAVGB",              "sse1mmx", 3, false, false },
    { MMX_OP_PAVGW,               "PAVGW",              "sse1mmx", 3, false, false },
    { MMX_OP_PMINUB,              "PMINUB",             "sse1mmx", 3, false, false },
    { MMX_OP_PMAXUB,              "PMAXUB",             "sse1mmx", 3, false, false },
    { MMX_OP_PMINSW,              "PMINSW",             "sse1mmx", 3, false, false },
    { MMX_OP_PMAXSW,              "PMAXSW",             "sse1mmx", 3, false, false },
    { MMX_OP_PSADBW,              "PSADBW",             "sse1mmx", 3, false, false },
    { MMX_OP_PSHUFW,              "PSHUFW",             "sse1mmx", 8, false, false },
    { MMX_OP_PINSRW,              "PINSRW",             "sse1mmx", 8, false, false },
    { MMX_OP_PEXTRW,              "PEXTRW",             "sse1mmx", 4, false, false },
    { MMX_OP_PMOVMSKB,            "PMOVMSKB",           "sse1mmx", 1, false, false },

    { MMX_OP_CVTPI2PS,            "CVTPI2PS",           "cvt",     2, true,  false },
    { MMX_OP_CVTPS2PI,            "CVTPS2PI",           "cvt",     2, true,  false },
    { MMX_OP_CVTTPS2PI,           "CVTTPS2PI",          "cvt",     2, true,  false },
    { MMX_OP_CVTPI2PD,            "CVTPI2PD",           "cvt",     2, true,  false },
    { MMX_OP_CVTPD2PI,            "CVTPD2PI",           "cvt",     2, true,  false },
    { MMX_OP_CVTTPD2PI,           "CVTTPD2PI",          "cvt",     2, true,  false },

    { MMX_OP_SEQ_X87_ALIAS,       "SEQ_X87_ALIAS",      "seq",     8, false, true  },
    { MMX_OP_SEQ_EMMS_X87_CHAIN,  "SEQ_EMMS_X87_CHAIN", "seq",     4, false, true  },
    { MMX_OP_SEQ_XMM_CACHE_MIX,   "SEQ_XMM_CACHE_MIX",  "seq",     4, true,  true  },
    { MMX_OP_SEQ_8REG_PIPELINE,   "SEQ_8REG_PIPELINE",  "seq",     1, false, true  },
    { MMX_OP_SEQ_DEFER_ENTER_MMX, "SEQ_DEFER_ENTER_MMX","seq",     4, false, true  },
};

static const char *op_name(uint16_t id)
{
    return id < MMX_OP_COUNT ? kOps[id].name : "UNKNOWN";
}

static int find_op_by_name(const char *s)
{
    for (int i = 0; i < MMX_OP_COUNT; i++) {
        if (strcmp(kOps[i].name, s) == 0) {
            return i;
        }
    }
    return -1;
}

/* -------------------------------------------------------------------------
 * CPUID & Host Hardware Provenance Detection
 * ------------------------------------------------------------------------- */
static void do_cpuid(uint32_t leaf, uint32_t subleaf,
                     uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx)
{
#if defined(__x86_64__) || defined(__i386__)
    uint32_t a, b, c, d;
#if defined(__i386__) && defined(__PIC__)
    __asm__ __volatile__(
        "xchgl %%ebx, %1\n\t"
        "cpuid\n\t"
        "xchgl %%ebx, %1\n\t"
        : "=a"(a), "=r"(b), "=c"(c), "=d"(d)
        : "a"(leaf), "c"(subleaf));
#else
    __asm__ __volatile__(
        "cpuid"
        : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
        : "a"(leaf), "c"(subleaf));
#endif
    *eax = a; *ebx = b; *ecx = c; *edx = d;
#else
    (void)leaf; (void)subleaf;
    *eax = *ebx = *ecx = *edx = 0;
#endif
}

static uint32_t detect_mxcsr_mask(void)
{
    uint8_t buf[512] __attribute__((aligned(16)));
    memset(buf, 0, sizeof(buf));
#if defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("fxsave %0" : "=m"(buf));
#endif
    uint32_t m = 0;
    memcpy(&m, buf + 28, 4);
    return m ? m : 0x0000FFBFu;
}

static bool detect_cpu_info(MmxCpuInfo *info)
{
    memset(info, 0, sizeof(*info));
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
    do_cpuid(0, 0, &eax, &ebx, &ecx, &edx);
    uint32_t max_leaf = eax;
    memcpy(info->vendor + 0, &ebx, 4);
    memcpy(info->vendor + 4, &edx, 4);
    memcpy(info->vendor + 8, &ecx, 4);
    info->vendor[12] = '\0';

    if (max_leaf >= 1) {
        do_cpuid(1, 0, &eax, &ebx, &ecx, &edx);
        info->raw_eax = eax;
        uint32_t base_fam = (eax >> 8) & 0xFu;
        uint32_t ext_fam  = (eax >> 20) & 0xFFu;
        uint32_t base_mod = (eax >> 4) & 0xFu;
        uint32_t ext_mod  = (eax >> 16) & 0xFu;
        info->family = (base_fam == 0xFu) ? (base_fam + ext_fam) : base_fam;
        info->model  = (base_fam == 0x6u || base_fam == 0xFu)
                       ? ((ext_mod << 4) | base_mod) : base_mod;
        info->stepping = eax & 0xFu;
        info->has_mmx  = (edx & (1u << 23)) ? 1 : 0;
        info->has_sse  = (edx & (1u << 25)) ? 1 : 0;
        info->has_sse2 = (edx & (1u << 26)) ? 1 : 0;
        info->hypervisor = (ecx & (1u << 31)) ? 1 : 0;
    }

    if (info->hypervisor) {
        do_cpuid(0x40000000u, 0, &eax, &ebx, &ecx, &edx);
        memcpy(info->hypervisor_vendor + 0, &ebx, 4);
        memcpy(info->hypervisor_vendor + 4, &ecx, 4);
        memcpy(info->hypervisor_vendor + 8, &edx, 4);
        info->hypervisor_vendor[12] = '\0';
    } else {
        snprintf(info->hypervisor_vendor, sizeof(info->hypervisor_vendor), "none");
    }

    do_cpuid(0x80000000u, 0, &eax, &ebx, &ecx, &edx);
    if (eax >= 0x80000004u) {
        uint32_t b[12];
        for (int i = 0; i < 3; i++) {
            do_cpuid(0x80000002u + (uint32_t)i, 0,
                     &b[i * 4 + 0], &b[i * 4 + 1], &b[i * 4 + 2], &b[i * 4 + 3]);
        }
        memcpy(info->brand, b, 48);
        info->brand[48] = '\0';
        char *p = info->brand;
        while (*p == ' ') p++;
        if (p != info->brand) memmove(info->brand, p, strlen(p) + 1);
    } else {
        snprintf(info->brand, sizeof(info->brand), "%s", info->vendor);
    }

#if defined(_WIN32)
    snprintf(info->platform, sizeof(info->platform), "Windows-%s",
#if defined(__x86_64__)
             "x86_64"
#else
             "i386"
#endif
    );
#else
    struct utsname u;
    if (uname(&u) == 0) {
        snprintf(info->platform, sizeof(info->platform), "%.30s-%.30s", u.sysname, u.machine);
    } else {
        snprintf(info->platform, sizeof(info->platform), "POSIX-x86");
    }
#endif

    snprintf(info->microcode, sizeof(info->microcode), "unknown");
    info->mxcsr_mask = detect_mxcsr_mask();
    info->is_northwood = (strcmp(info->vendor, "GenuineIntel") == 0 &&
                          info->family == 15 && info->model == 2 &&
                          !info->hypervisor) ? 1 : 0;

    if (info->is_northwood) {
        snprintf(info->hw_class, sizeof(info->hw_class), "northwood-bare-metal");
    } else if (info->hypervisor) {
        snprintf(info->hw_class, sizeof(info->hw_class), "modern-x86-vm");
    } else {
        snprintf(info->hw_class, sizeof(info->hw_class), "modern-x86-bare-metal");
    }

    return info->has_mmx && info->has_sse && info->has_sse2;
}

static void print_cpu_info(const MmxCpuInfo *c)
{
    printf("CPU_VENDOR=%s\n", c->vendor);
    printf("CPU_BRAND=%s\n", c->brand);
    printf("CPU_FAMILY=%u\n", c->family);
    printf("CPU_MODEL=%u\n", c->model);
    printf("CPU_STEPPING=%u\n", c->stepping);
    printf("CPU_HAS_MMX=%d\n", c->has_mmx);
    printf("CPU_HAS_SSE=%d\n", c->has_sse);
    printf("CPU_HAS_SSE2=%d\n", c->has_sse2);
    printf("CPU_MXCSR_MASK=0x%08X\n", c->mxcsr_mask);
    printf("CPU_HYPERVISOR=%d\n", c->hypervisor);
    printf("CPU_HYPERVISOR_VENDOR=%s\n", c->hypervisor_vendor);
    printf("CPU_PLATFORM=%s\n", c->platform);
    printf("CPU_HW_CLASS=%s\n", c->hw_class);
    printf("CPU_IS_NORTHWOOD=%d\n", c->is_northwood);
}

/* -------------------------------------------------------------------------
 * Byte / Float / 80-bit Helpers
 * ------------------------------------------------------------------------- */
static void put_u64(uint8_t dst[8], uint64_t v) { memcpy(dst, &v, 8); }
static void put_u32(uint8_t *dst, uint32_t v) { memcpy(dst, &v, 4); }
static uint64_t get_u64(const uint8_t src[8]) { uint64_t v; memcpy(&v, src, 8); return v; }
static uint16_t get_u16(const uint8_t *src)   { uint16_t v; memcpy(&v, src, 2); return v; }

static void put_f32_lane(uint8_t dst[16], int lane, float f)
{
    uint32_t bits;
    memcpy(&bits, &f, 4);
    memcpy(dst + lane * 4, &bits, 4);
}

static void put_f64_lane(uint8_t dst[16], int lane, double d)
{
    uint64_t bits;
    memcpy(&bits, &d, 8);
    memcpy(dst + lane * 8, &bits, 8);
}

static void put_f80_from_double(uint8_t dst[10], double d)
{
    /* Convert double to exact 80-bit extended IEEE-754 representation */
    uint64_t bits;
    memcpy(&bits, &d, 8);
    uint16_t sign = (uint16_t)((bits >> 63) & 1u);
    int32_t  exp  = (int32_t)((bits >> 52) & 0x7FFu);
    uint64_t frac = bits & ((1ULL << 52) - 1ULL);
    uint64_t sig80 = 0;
    uint16_t exp80 = 0;

    if (exp == 0) {
        if (frac == 0) {
            exp80 = (uint16_t)(sign << 15);
            sig80 = 0;
        } else {
            int shift = 0;
            while ((frac & (1ULL << 52)) == 0) {
                frac <<= 1;
                shift++;
            }
            exp80 = (uint16_t)((sign << 15) | (uint16_t)(16383 - 1022 - shift));
            sig80 = frac << 11;
        }
    } else if (exp == 0x7FF) {
        exp80 = (uint16_t)((sign << 15) | 0x7FFFu);
        sig80 = (1ULL << 63) | (frac << 11);
    } else {
        exp80 = (uint16_t)((sign << 15) | (uint16_t)(exp - 1023 + 16383));
        sig80 = (1ULL << 63) | (frac << 11);
    }
    memcpy(dst, &sig80, 8);
    memcpy(dst + 8, &exp80, 2);
}

/* 80-bit ULP distance (only used for FSIN in SEQ_EMMS_X87_CHAIN Stage 1) */
static uint64_t f80_ulp_diff(const uint8_t a[10], const uint8_t b[10])
{
    if (memcmp(a, b, 10) == 0) return 0;
    uint64_t sa = get_u64(a), sb = get_u64(b);
    uint16_t ea = get_u16(a + 8), eb = get_u16(b + 8);
    if ((ea & 0x7FFFu) == 0x7FFFu || (eb & 0x7FFFu) == 0x7FFFu) return UINT64_MAX;
    if ((ea >> 15) != (eb >> 15)) {
        if (((ea & 0x7FFFu) == 0 && sa == 0) && ((eb & 0x7FFFu) == 0 && sb == 0)) return 0;
        return UINT64_MAX;
    }
    int32_t exp_a = (int32_t)(ea & 0x7FFFu);
    int32_t exp_b = (int32_t)(eb & 0x7FFFu);
    if (exp_a == exp_b) {
        return sa >= sb ? (sa - sb) : (sb - sa);
    }
    if (exp_a == exp_b + 1) {
        /* a just above power of 2, b just below */
        uint64_t dist_a = sa - (1ULL << 63);
        uint64_t dist_b = (UINT64_MAX - sb) + 1ULL;
        return dist_a + dist_b;
    }
    if (exp_b == exp_a + 1) {
        uint64_t dist_b = sb - (1ULL << 63);
        uint64_t dist_a = (UINT64_MAX - sa) + 1ULL;
        return dist_a + dist_b;
    }
    return UINT64_MAX;
}

/* -------------------------------------------------------------------------
 * Dynamic Case Array & Deterministic Corpus Generator
 * ------------------------------------------------------------------------- */
typedef struct CaseVec {
    MmxTestCase *data;
    size_t       len;
    size_t       cap;
} CaseVec;

static void cv_push(CaseVec *v, const MmxTestCase *tc)
{
    if (v->len == v->cap) {
        size_t ncap = v->cap ? v->cap * 2 : 1024;
        MmxTestCase *nd = (MmxTestCase *)realloc(v->data, ncap * sizeof(MmxTestCase));
        if (!nd) { fprintf(stderr, "OOM\n"); exit(1); }
        v->data = nd;
        v->cap = ncap;
    }
    MmxTestCase c = *tc;
    c.case_id = (uint32_t)v->len;
    v->data[v->len++] = c;
}

/* Curated 64-bit MMX corner patterns */
static const uint64_t kMmxEdge64[] = {
    0x0000000000000000ULL,
    0xFFFFFFFFFFFFFFFFULL,
    0x7F7F7F7F7F7F7F7FULL,
    0x8080808080808080ULL,
    0x7FFF7FFF7FFF7FFFULL,
    0x8000800080008000ULL,
    0x7FFFFFFF7FFFFFFFULL,
    0x8000000080000000ULL,
    0x0001000100010001ULL,
    0x0101010101010101ULL,
    0xFEFEFEFEFEFEFEFEULL,
    0x5555555555555555ULL,
    0xAAAAAAAAAAAAAAAAULL,
    0x0123456789ABCDEFULL,
    0xFEDCBA9876543210ULL,
    0x80007FFF0001FFFFULL,
    0x00FF807FFF007F80ULL,
    0x0000000000000007ULL,
    0x000000000000000FULL,
    0x0000000000000010ULL,
    0x000000000000001FULL,
    0x0000000000000020ULL,
    0x000000000000003FULL,
    0x0000000000000040ULL,
    0x0000000100000001ULL, /* Shift count > 63 via upper 32 bits! */
};
static const size_t kNumEdge64 = sizeof(kMmxEdge64) / sizeof(kMmxEdge64[0]);

/* Curated 32-bit float edges for CVTPI2PS / CVTPS2PI / CVTTPS2PI / XMM-cache mix */
static const uint32_t kF32Edges[] = {
    0x00000000u, /* +0.0 */
    0x80000000u, /* -0.0 */
    0x3F800000u, /* +1.0 */
    0xBF800000u, /* -1.0 */
    0x3F000000u, /* +0.5 (ties-to-even edge) */
    0xBF000000u, /* -0.5 */
    0x3FC00000u, /* +1.5 */
    0xBFC00000u, /* -1.5 */
    0x40200000u, /* +2.5 */
    0xC0200000u, /* -2.5 */
    0x40490FDBu, /* +pi */
    0x4EFFFFFFu, /* large positive fits in int32 */
    0x4F000000u, /* +2^31 -> overflow -> 0x80000000 */
    0xCF000000u, /* -2^31 -> exact INT32_MIN */
    0xCF000001u, /* < -2^31 -> overflow */
    0x00000001u, /* +min subnormal (DAZ/FTZ edge) */
    0x80000001u, /* -min subnormal */
    0x7F800000u, /* +Inf */
    0xFF800000u, /* -Inf */
    0x7FC00001u, /* QNaN */
    0x7F800001u, /* SNaN */
};
static const size_t kNumF32Edges = sizeof(kF32Edges) / sizeof(kF32Edges[0]);

/* Curated 64-bit double edges for CVTPI2PD / CVTPD2PI / CVTTPD2PI */
static const uint64_t kF64Edges[] = {
    0x0000000000000000ULL, /* +0.0 */
    0x8000000000000000ULL, /* -0.0 */
    0x3FF0000000000000ULL, /* +1.0 */
    0xBFF0000000000000ULL, /* -1.0 */
    0x3FE0000000000000ULL, /* +0.5 */
    0xBFE0000000000000ULL, /* -0.5 */
    0x3FF8000000000000ULL, /* +1.5 */
    0xBFF8000000000000ULL, /* -1.5 */
    0x41DFFFFFFFC00000ULL, /* +2147483647.0 (INT32_MAX) */
    0x41DFFFFFFFE00000ULL, /* +2147483647.5 (RC-dependent overflow!) */
    0x41E0000000000000ULL, /* +2147483648.0 (overflow) */
    0xC1E0000000000000ULL, /* -2147483648.0 (exact INT32_MIN) */
    0xC1E0000000200000ULL, /* -2147483649.0 (overflow) */
    0x0000000000000001ULL, /* +min subnormal */
    0x7FF0000000000000ULL, /* +Inf */
    0xFFF0000000000000ULL, /* -Inf */
    0x7FF8000000000001ULL, /* QNaN */
    0x7FF0000000000001ULL, /* SNaN */
};
static const size_t kNumF64Edges = sizeof(kF64Edges) / sizeof(kF64Edges[0]);

/* Safe preload angles for SEQ_EMMS_X87_CHAIN (sin(x) far from half-integers) */
static const double kSafeTrigPreloads[] = {
    0.0, 0.25, -0.25, 0.5, -0.5, 1.0, -1.0, 2.0, -2.0, 3.0, -3.0, 0.125
};

static const uint32_t kMxcsrModes[] = {
    0x00001F80u, /* RN */
    0x00003F80u, /* RD */
    0x00005F80u, /* RU */
    0x00007F80u, /* RZ */
    0x00009FC0u, /* RN + DAZ + FTZ */
    0x0000BFC0u, /* RD + DAZ + FTZ */
    0x0000DFC0u, /* RU + DAZ + FTZ */
    0x0000FFC0u, /* RZ + DAZ + FTZ */
};

static const uint16_t kX87Cws[] = {
    0x037Fu, /* 64-bit RN */
    0x077Fu, /* 64-bit RD */
    0x0B7Fu, /* 64-bit RU */
    0x0F7Fu, /* 64-bit RZ */
    0x027Fu, /* 53-bit RN */
    0x007Fu, /* 24-bit RN */
};

static MmxTestCase make_base_case(MmxOpId op, uint16_t extra, uint16_t flags)
{
    MmxTestCase tc;
    memset(&tc, 0, sizeof(tc));
    tc.op_id = (uint16_t)op;
    tc.extra = extra;
    tc.flags = flags;
    tc.x87_cw = MMX_X87_CW_DEFAULT;
    tc.mxcsr  = MMX_MXCSR_DEFAULT;
    put_f80_from_double(tc.x87_preload, 0.5);
    /* Non-zero sentinel bytes in mem_in for MASKMOVQ / partial store verification */
    for (int i = 0; i < 16; i++) tc.mem_in[i] = (uint8_t)(0xA0u + i);
    return tc;
}

static void fill_random_mmx_inputs(MmxTestCase *tc, Rng *rng)
{
    for (int i = 0; i < 4; i++) put_u64(tc->mm_in[i], rng_next(rng));
    for (int i = 0; i < 2; i++) {
        put_u64(tc->xmm_in[i] + 0, rng_next(rng));
        put_u64(tc->xmm_in[i] + 8, rng_next(rng));
    }
    put_u64(tc->mem_in + 0, rng_next(rng));
    put_u64(tc->mem_in + 8, rng_next(rng));
    tc->gpr_in = rng_u32(rng);
}

static void generate_corpus(CaseVec *out, const char *tier, uint64_t seed,
                            int trials_override, int op_filter)
{
    int rand_per_op = 220;
    int seq_rand    = 500;
    if (strcmp(tier, "fast") == 0) {
        rand_per_op = 16;
        seq_rand    = 32;
    } else if (strcmp(tier, "nightly") == 0) {
        rand_per_op = 500;
        seq_rand    = 1000;
    }
    if (trials_override > 0) {
        rand_per_op = trials_override;
        seq_rand    = trials_override * 2;
    }

    Rng rng = { seed ^ 0x4D4D585645524946ULL };

    for (int oi = 0; oi < MMX_OP_COUNT; oi++) {
        if (op_filter >= 0 && oi != op_filter) continue;
        MmxOpId op = (MmxOpId)oi;
        const MmxOpDesc *d = &kOps[oi];

        /* 1. Directed edge cases for every op & every submode */
        if (op >= MMX_OP_CVTPI2PS && op <= MMX_OP_CVTTPD2PI) {
            /* Exhaustive MXCSR RC/DAZ/FTZ x ALL curated edge inputs x reg/mem */
            size_t n_edges = (op == MMX_OP_CVTPD2PI || op == MMX_OP_CVTTPD2PI)
                             ? kNumF64Edges : kNumF32Edges;
            for (int m = 0; m < 8; m++) {
                for (int sub = 0; sub < 2; sub++) {
                    for (size_t e = 0; e < n_edges; e++) {
                        MmxTestCase tc = make_base_case(op, (uint16_t)sub, MMX_CASE_DIRECTED);
                        tc.mxcsr = kMxcsrModes[m];
                        put_u64(tc.mm_in[0], kMmxEdge64[e % kNumEdge64]);
                        put_u32(tc.xmm_in[0] + 0, kF32Edges[(e * 2 + 0) % kNumF32Edges]);
                        put_u32(tc.xmm_in[0] + 4, kF32Edges[(e * 2 + 1) % kNumF32Edges]);
                        put_u32(tc.xmm_in[0] + 8, 0xDEADBEEFu);
                        put_u32(tc.xmm_in[0] + 12, 0xCAFEBABEu);
                        if (op == MMX_OP_CVTPD2PI || op == MMX_OP_CVTTPD2PI) {
                            put_u64(tc.xmm_in[0] + 0, kF64Edges[(e * 2 + 0) % kNumF64Edges]);
                            put_u64(tc.xmm_in[0] + 8, kF64Edges[(e * 2 + 1) % kNumF64Edges]);
                            put_u64(tc.mem_in + 0,    kF64Edges[(e * 2 + 1) % kNumF64Edges]);
                            put_u64(tc.mem_in + 8,    kF64Edges[(e * 2 + 2) % kNumF64Edges]);
                        } else if (op == MMX_OP_CVTPS2PI || op == MMX_OP_CVTTPS2PI) {
                            put_u32(tc.mem_in + 0, kF32Edges[(e * 2 + 3) % kNumF32Edges]);
                            put_u32(tc.mem_in + 4, kF32Edges[(e * 2 + 4) % kNumF32Edges]);
                        } else {
                            put_u64(tc.mem_in + 0, kMmxEdge64[(e + 3) % kNumEdge64]);
                        }
                        if (e % 3 == 0) tc.flags |= MMX_CASE_PRELOAD_X87;
                        cv_push(out, &tc);
                    }
                }
            }
        } else if (op == MMX_OP_SEQ_X87_ALIAS) {
            for (int sub = 0; sub < 8; sub++) {
                for (size_t e = 0; e < 16; e++) {
                    MmxTestCase tc = make_base_case(op, (uint16_t)sub, MMX_CASE_DIRECTED);
                    put_f80_from_double(tc.x87_preload, kSafeTrigPreloads[e % 12]);
                    put_u64(tc.mm_in[0], kMmxEdge64[e % kNumEdge64]);
                    put_u64(tc.mm_in[1], kMmxEdge64[(e + 5) % kNumEdge64]);
                    put_u64(tc.mem_in + 0, kMmxEdge64[(e + 7) % kNumEdge64]);
                    put_u32(tc.xmm_in[0] + 0, kF32Edges[e % kNumF32Edges]);
                    put_u32(tc.xmm_in[0] + 4, kF32Edges[(e + 2) % kNumF32Edges]);
                    put_u64(tc.xmm_in[1] + 0, kF64Edges[e % kNumF64Edges]);
                    put_u64(tc.xmm_in[1] + 8, kF64Edges[(e + 3) % kNumF64Edges]);
                    cv_push(out, &tc);
                }
            }
        } else if (op == MMX_OP_SEQ_EMMS_X87_CHAIN) {
            for (size_t ci = 0; ci < sizeof(kX87Cws) / sizeof(kX87Cws[0]); ci++) {
                for (size_t pi = 0; pi < sizeof(kSafeTrigPreloads) / sizeof(kSafeTrigPreloads[0]); pi++) {
                    MmxTestCase tc = make_base_case(op, (uint16_t)(pi & 3), MMX_CASE_DIRECTED);
                    tc.x87_cw = kX87Cws[ci];
                    put_f80_from_double(tc.x87_preload, kSafeTrigPreloads[pi]);
                    put_u64(tc.mm_in[0], kMmxEdge64[(ci + pi) % kNumEdge64]);
                    put_u64(tc.mm_in[1], kMmxEdge64[(ci * 3 + pi + 2) % kNumEdge64]);
                    put_u64(tc.mm_in[2], kMmxEdge64[(pi + 7) % kNumEdge64]);
                    put_u64(tc.mm_in[3], kMmxEdge64[(pi + 11) % kNumEdge64]);
                    cv_push(out, &tc);
                }
            }
        } else if (op == MMX_OP_SEQ_XMM_CACHE_MIX) {
            for (int sub = 0; sub < 4; sub++) {
                for (int m = 0; m < 4; m++) {
                    for (int e = 0; e < 14; e++) {
                        MmxTestCase tc = make_base_case(op, (uint16_t)sub, MMX_CASE_DIRECTED);
                        tc.mxcsr = kMxcsrModes[m];
                        tc.x87_cw = kX87Cws[m];
                        put_f80_from_double(tc.x87_preload, kSafeTrigPreloads[e % 12]);
                        for (int k = 0; k < 4; k++) {
                            put_u64(tc.mm_in[k], kMmxEdge64[(e * 3 + k + sub) % kNumEdge64]);
                        }
                        for (int lane = 0; lane < 4; lane++) {
                            put_f32_lane(tc.xmm_in[0], lane, (float)((e - 3) * 1.25f + lane * 0.5f));
                            put_f32_lane(tc.xmm_in[1], lane, (float)((lane + 1) * 0.75f - e * 0.25f));
                        }
                        if (e >= 5) {
                            /* Also stress raw integer edge patterns inside XMM cache */
                            put_u64(tc.xmm_in[0] + 0, kMmxEdge64[(e + 0) % kNumEdge64]);
                            put_u64(tc.xmm_in[0] + 8, kMmxEdge64[(e + 4) % kNumEdge64]);
                            put_u64(tc.xmm_in[1] + 0, kMmxEdge64[(e + 8) % kNumEdge64]);
                            put_u64(tc.xmm_in[1] + 8, kMmxEdge64[(e + 12) % kNumEdge64]);
                        }
                        cv_push(out, &tc);
                    }
                }
            }
        } else if (op == MMX_OP_SEQ_8REG_PIPELINE) {
            for (size_t e = 0; e < 32; e++) {
                MmxTestCase tc = make_base_case(op, 0, MMX_CASE_DIRECTED);
                for (int k = 0; k < 4; k++) {
                    put_u64(tc.mm_in[k], kMmxEdge64[(e + k * 5) % kNumEdge64]);
                }
                if (e & 1) tc.flags |= MMX_CASE_PRELOAD_X87;
                cv_push(out, &tc);
            }
        } else if (op == MMX_OP_SEQ_DEFER_ENTER_MMX) {
            for (int sub = 0; sub < 4; sub++) {
                for (size_t pi = 0; pi < 12; pi++) {
                    MmxTestCase tc = make_base_case(op, (uint16_t)sub, MMX_CASE_DIRECTED);
                    put_f80_from_double(tc.x87_preload, kSafeTrigPreloads[pi]);
                    cv_push(out, &tc);
                }
            }
        } else {
            /* Standard MMX / SSE1-MMX / SSE2-MMX ops: sweep every submode x curated edges */
            int pairs = (d->submodes >= 8) ? 10 : 16;
            for (int sub = 0; sub < d->submodes; sub++) {
                for (int p = 0; p < pairs; p++) {
                    MmxTestCase tc = make_base_case(op, (uint16_t)sub, MMX_CASE_DIRECTED);
                    uint64_t a = kMmxEdge64[(p * 2 + sub) % kNumEdge64];
                    uint64_t b = kMmxEdge64[(p * 3 + sub + 1) % kNumEdge64];
                    if (op == MMX_OP_PMADDWD && p == 0) {
                        /* Classic PMADDWD 0x8000*0x8000 + 0x8000*0x8000 = 0x80000000 wrap! */
                        a = 0x8000800080008000ULL;
                        b = 0x8000800080008000ULL;
                    } else if (op == MMX_OP_MASKMOVQ) {
                        /* Selective high-bit byte masks */
                        b = (p == 0) ? 0x0000000000000000ULL :
                            (p == 1) ? 0x8080808080808080ULL :
                            (p == 2) ? 0x8000800080008000ULL :
                            (p == 3) ? 0x0080008000800080ULL :
                            (p == 4) ? 0xFF007F8001FE807FULL : b;
                    } else if (op >= MMX_OP_PSLLW && op <= MMX_OP_PSRAD && sub <= 1) {
                        /* Shift count edges: 0, 1, 7, 15, 16, 31, 32, 63, 64, 2^32+1 */
                        static const uint64_t kShiftCnts[10] = {
                            0, 1, 7, 15, 16, 31, 32, 63, 64, 0x0000000100000001ULL
                        };
                        b = kShiftCnts[p % 10];
                    }
                    put_u64(tc.mm_in[0], a);
                    put_u64(tc.mm_in[1], b);
                    put_u64(tc.mem_in + 0, b);
                    put_u64(tc.mem_in + 8, a ^ 0xA5A5A5A5A5A5A5A5ULL);
                    put_u64(tc.xmm_in[0] + 0, a);
                    put_u64(tc.xmm_in[0] + 8, b);
                    tc.gpr_in = (uint32_t)(a ^ (b >> 17));
                    if (p == 0) tc.flags |= MMX_CASE_PRELOAD_X87;
                    cv_push(out, &tc);
                }
            }
        }

        /* 2. Deterministic randomized trials per op */
        int nrand = d->is_seq ? seq_rand : rand_per_op;
        for (int r = 0; r < nrand; r++) {
            uint16_t sub = (uint16_t)(rng_u32(&rng) % (uint32_t)d->submodes);
            MmxTestCase tc = make_base_case(op, sub, MMX_CASE_RANDOM);
            fill_random_mmx_inputs(&tc, &rng);
            if ((rng_u32(&rng) & 3u) == 0u) {
                tc.flags |= MMX_CASE_PRELOAD_X87;
            }
            if (d->uses_mxcsr) {
                tc.mxcsr = kMxcsrModes[rng_u32(&rng) & 7u];
            }
            if (op == MMX_OP_SEQ_EMMS_X87_CHAIN) {
                tc.x87_cw = kX87Cws[rng_u32(&rng) % 6u];
                put_f80_from_double(tc.x87_preload,
                                    kSafeTrigPreloads[rng_u32(&rng) % 12u]);
            } else if (op == MMX_OP_SEQ_XMM_CACHE_MIX) {
                tc.x87_cw = kX87Cws[rng_u32(&rng) % 6u];
                put_f80_from_double(tc.x87_preload,
                                    kSafeTrigPreloads[rng_u32(&rng) % 12u]);
                /* Keep half of random XMM inputs finite floats so addps/mulps/cvtps2pi hit normal ranges */
                if ((r & 1) == 0) {
                    for (int lane = 0; lane < 4; lane++) {
                        float f0 = (float)((int32_t)(rng_u32(&rng) % 2001u) - 1000) * 0.125f;
                        float f1 = (float)((int32_t)(rng_u32(&rng) % 2001u) - 1000) * 0.125f;
                        put_f32_lane(tc.xmm_in[0], lane, f0);
                        put_f32_lane(tc.xmm_in[1], lane, f1);
                    }
                }
            } else if (op >= MMX_OP_PSLLW && op <= MMX_OP_PSRAD && sub <= 1) {
                /* Bias shift counts toward 0..70 (not just 2^64-1!) */
                uint64_t cnt = (rng_u32(&rng) & 3u) ? (rng_u32(&rng) % 72u) : rng_next(&rng);
                put_u64(tc.mm_in[1], cnt);
                put_u64(tc.mem_in + 0, cnt);
            } else if (op >= MMX_OP_CVTPS2PI && op <= MMX_OP_CVTTPD2PI) {
                /* Mix finite values in int32 range with random bit patterns */
                if ((r & 1) == 0) {
                    if (op == MMX_OP_CVTPD2PI || op == MMX_OP_CVTTPD2PI) {
                        double d0 = (double)((int32_t)(rng_u32(&rng) % 400001u) - 200000) * 0.25;
                        double d1 = (double)((int32_t)(rng_u32(&rng) % 400001u) - 200000) * 0.25;
                        put_f64_lane(tc.xmm_in[0], 0, d0);
                        put_f64_lane(tc.xmm_in[0], 1, d1);
                        put_f64_lane(tc.mem_in, 0, d1);
                        put_f64_lane(tc.mem_in, 1, d0);
                    } else {
                        float f0 = (float)((int32_t)(rng_u32(&rng) % 400001u) - 200000) * 0.25f;
                        float f1 = (float)((int32_t)(rng_u32(&rng) % 400001u) - 200000) * 0.25f;
                        put_f32_lane(tc.xmm_in[0], 0, f0);
                        put_f32_lane(tc.xmm_in[0], 1, f1);
                        put_f32_lane(tc.mem_in, 0, f1);
                        put_f32_lane(tc.mem_in, 1, f0);
                    }
                }
            }
            cv_push(out, &tc);
        }
    }
}

/* -------------------------------------------------------------------------
 * Binary I/O
 * ------------------------------------------------------------------------- */
static void write_cases_file(const char *path, const CaseVec *v, uint64_t seed)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    MmxCaseFileHeader hdr;
    memcpy(hdr.magic, MMXV_CASE_MAGIC, 8);
    hdr.count = (uint32_t)v->len;
    hdr.reserved = 0;
    hdr.seed = seed;
    if (fwrite(&hdr, sizeof(hdr), 1, f) != 1 ||
        (v->len > 0 && fwrite(v->data, sizeof(MmxTestCase), v->len, f) != v->len)) {
        fprintf(stderr, "Failed writing cases file %s\n", path);
        exit(1);
    }
    fclose(f);
}

static MmxTestCase *read_cases_file(const char *path, uint32_t *out_count, uint64_t *out_seed)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    MmxCaseFileHeader hdr;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1 || memcmp(hdr.magic, MMXV_CASE_MAGIC, 8) != 0) {
        fprintf(stderr, "Invalid MMX case file header in %s\n", path);
        exit(1);
    }
    MmxTestCase *arr = (MmxTestCase *)malloc((size_t)hdr.count * sizeof(MmxTestCase));
    if (!arr && hdr.count > 0) { fprintf(stderr, "OOM\n"); exit(1); }
    if (hdr.count > 0 && fread(arr, sizeof(MmxTestCase), hdr.count, f) != hdr.count) {
        fprintf(stderr, "Truncated MMX case file %s\n", path);
        exit(1);
    }
    fclose(f);
    *out_count = hdr.count;
    if (out_seed) *out_seed = hdr.seed;
    return arr;
}

static void write_results_file(const char *path, const MmxTestResult *res, uint32_t count)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    MmxResultFileHeader hdr;
    memcpy(hdr.magic, MMXV_RES_MAGIC, 8);
    hdr.count = count;
    hdr.reserved = 0;
    if (fwrite(&hdr, sizeof(hdr), 1, f) != 1 ||
        (count > 0 && fwrite(res, sizeof(MmxTestResult), count, f) != count) ||
        fwrite(MMXV_END_MAGIC, 1, 8, f) != 8) {
        fprintf(stderr, "Failed writing results file %s\n", path);
        exit(1);
    }
    fclose(f);
}

static MmxTestResult *read_results_file(const char *path, uint32_t *out_count)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    /* Scan forward for MMXRES01 header (QEMU isa-debugcon captures SeaBIOS banner first) */
    if (fseek(f, 0, SEEK_END) != 0) { perror(path); exit(1); }
    long fsize = ftell(f);
    if (fsize < (long)sizeof(MmxResultFileHeader)) {
        fprintf(stderr, "MMX result file too small (%ld bytes): %s\n", fsize, path);
        exit(1);
    }
    rewind(f);
    long scan_max = (fsize < 131072L) ? fsize : 131072L;
    uint8_t *scan_buf = (uint8_t *)malloc((size_t)scan_max);
    if (!scan_buf) { fprintf(stderr, "OOM\n"); exit(1); }
    size_t scan_rd = fread(scan_buf, 1, (size_t)scan_max, f);
    long found_off = -1;
    for (size_t k = 0; k + 8 <= scan_rd; k++) {
        if (memcmp(scan_buf + k, MMXV_RES_MAGIC, 8) == 0) {
            found_off = (long)k;
            break;
        }
    }
    free(scan_buf);
    if (found_off < 0 || fseek(f, found_off, SEEK_SET) != 0) {
        fprintf(stderr, "MMXRES01 magic not found in %s (file size=%ld)\n", path, fsize);
        exit(1);
    }
    MmxResultFileHeader hdr;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1 || memcmp(hdr.magic, MMXV_RES_MAGIC, 8) != 0) {
        fprintf(stderr, "Invalid MMX result file header in %s\n", path);
        exit(1);
    }
    MmxTestResult *arr = (MmxTestResult *)malloc((size_t)hdr.count * sizeof(MmxTestResult));
    if (!arr && hdr.count > 0) { fprintf(stderr, "OOM\n"); exit(1); }
    if (hdr.count > 0 && fread(arr, sizeof(MmxTestResult), hdr.count, f) != hdr.count) {
        fprintf(stderr, "Truncated MMX result file %s\n", path);
        exit(1);
    }
    char endm[8];
    if (fread(endm, 1, 8, f) != 8 || memcmp(endm, MMXV_END_MAGIC, 8) != 0) {
        fprintf(stderr, "Missing MMXEND01 trailer in %s\n", path);
        exit(1);
    }
    fclose(f);
    *out_count = hdr.count;
    return arr;
}

/* -------------------------------------------------------------------------
 * Stage 1 & Stage 2 Comparison Engine
 * ------------------------------------------------------------------------- */
typedef struct DiffInfo {
    bool        match;
    const char *field;
    int         index;
    char        detail[256];
} DiffInfo;

static DiffInfo compare_one(const MmxTestCase *tc,
                            const MmxTestResult *ref,
                            const MmxTestResult *got,
                            bool is_stage1)
{
    DiffInfo d;
    memset(&d, 0, sizeof(d));
    d.match = true;

    if (ref->case_id != got->case_id || ref->op_id != got->op_id) {
        d.match = false; d.field = "header";
        snprintf(d.detail, sizeof(d.detail), "id/op ref=(%u,%u) got=(%u,%u)",
                 ref->case_id, ref->op_id, got->case_id, got->op_id);
        return d;
    }
    if (ref->faulted != got->faulted) {
        d.match = false; d.field = "faulted";
        snprintf(d.detail, sizeof(d.detail), "ref=%u got=%u", ref->faulted, got->faulted);
        return d;
    }
    if (ref->cw_after != got->cw_after) {
        d.match = false; d.field = "cw_after";
        snprintf(d.detail, sizeof(d.detail), "ref=0x%04X got=0x%04X", ref->cw_after, got->cw_after);
        return d;
    }
    /* Ignore C1 round-up bit ONLY on FSIN in Stage 1 (CPU microcode vs 128-bit SoftFloat) */
    uint16_t sw_mask = (is_stage1 && tc->op_id == MMX_OP_SEQ_EMMS_X87_CHAIN) ? 0xFDFFu : 0xFFFFu;
    if ((ref->sw_after & sw_mask) != (got->sw_after & sw_mask)) {
        d.match = false; d.field = "sw_after";
        snprintf(d.detail, sizeof(d.detail), "ref=0x%04X got=0x%04X", ref->sw_after, got->sw_after);
        return d;
    }
    if (ref->top_after != got->top_after) {
        d.match = false; d.field = "top_after";
        snprintf(d.detail, sizeof(d.detail), "ref=%u got=%u", ref->top_after, got->top_after);
        return d;
    }
    if (ref->ftw_after != got->ftw_after) {
        d.match = false; d.field = "ftw_after";
        snprintf(d.detail, sizeof(d.detail), "ref=0x%02X got=0x%02X", ref->ftw_after, got->ftw_after);
        return d;
    }
    if (ref->tw_after != got->tw_after) {
        d.match = false; d.field = "tw_after";
        snprintf(d.detail, sizeof(d.detail), "ref=0x%04X got=0x%04X", ref->tw_after, got->tw_after);
        return d;
    }
    if (ref->mxcsr_after != got->mxcsr_after) {
        d.match = false; d.field = "mxcsr_after";
        snprintf(d.detail, sizeof(d.detail), "ref=0x%08X got=0x%08X", ref->mxcsr_after, got->mxcsr_after);
        return d;
    }
    if (ref->gpr_out != got->gpr_out) {
        d.match = false; d.field = "gpr_out";
        snprintf(d.detail, sizeof(d.detail), "ref=0x%08X got=0x%08X", ref->gpr_out, got->gpr_out);
        return d;
    }
    if (ref->emms_check != got->emms_check) {
        d.match = false; d.field = "emms_check";
        snprintf(d.detail, sizeof(d.detail), "ref=0x%08X got=0x%08X", ref->emms_check, got->emms_check);
        return d;
    }
    if (memcmp(ref->mem_out, got->mem_out, 16) != 0) {
        d.match = false; d.field = "mem_out";
        snprintf(d.detail, sizeof(d.detail), "ref=%016" PRIX64 ":%016" PRIX64 " got=%016" PRIX64 ":%016" PRIX64,
                 get_u64(ref->mem_out + 8), get_u64(ref->mem_out),
                 get_u64(got->mem_out + 8), get_u64(got->mem_out));
        return d;
    }

    /* Full 8x10-byte ST(0..7)/MM(0..7) comparison (catches 0xFFFF exponent bugs!) */
    for (int i = 0; i < 8; i++) {
        if (memcmp(ref->st[i], got->st[i], 10) != 0) {
            if (is_stage1 && tc->op_id == MMX_OP_SEQ_EMMS_X87_CHAIN && i == 0) {
                uint64_t ulp = f80_ulp_diff(ref->st[0], got->st[0]);
                if (ulp <= 2ULL) continue;
            }
            d.match = false; d.field = "st_mm"; d.index = i;
            snprintf(d.detail, sizeof(d.detail),
                     "ST%d/MM%d ref=%04X:%016" PRIX64 " got=%04X:%016" PRIX64,
                     i, i, get_u16(ref->st[i] + 8), get_u64(ref->st[i]),
                     get_u16(got->st[i] + 8), get_u64(got->st[i]));
            return d;
        }
    }

    /* Full 8x16-byte XMM(0..7) comparison (catches xmm_cache eviction/aliasing bugs!) */
    for (int i = 0; i < 8; i++) {
        if (memcmp(ref->xmm[i], got->xmm[i], 16) != 0) {
            d.match = false; d.field = "xmm"; d.index = i;
            snprintf(d.detail, sizeof(d.detail),
                     "XMM%d ref=%016" PRIX64 "_%016" PRIX64 " got=%016" PRIX64 "_%016" PRIX64,
                     i, get_u64(ref->xmm[i] + 8), get_u64(ref->xmm[i]),
                     get_u64(got->xmm[i] + 8), get_u64(got->xmm[i]));
            return d;
        }
    }

    return d;
}

static uint64_t fnv1a_results(const MmxTestResult *res, uint32_t count)
{
    uint64_t h = 0xCBF29CE484222325ULL;
    const uint8_t *p = (const uint8_t *)res;
    size_t n = (size_t)count * sizeof(MmxTestResult);
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 0x100000001B3ULL;
    }
    return h;
}

static void write_ref_json(const char *path, const MmxCpuInfo *cpu,
                           const MmxTestCase *cases, const MmxTestResult *res,
                           uint32_t count, uint64_t seed)
{
    FILE *f = fopen(path, "w");
    if (!f) { perror(path); exit(1); }
    uint32_t per_op[MMX_OP_COUNT];
    uint64_t op_hash[MMX_OP_COUNT];
    memset(per_op, 0, sizeof(per_op));
    for (int i = 0; i < MMX_OP_COUNT; i++) op_hash[i] = 0xCBF29CE484222325ULL;

    for (uint32_t i = 0; i < count; i++) {
        uint16_t op = cases[i].op_id;
        if (op < MMX_OP_COUNT) {
            per_op[op]++;
            const uint8_t *p = (const uint8_t *)&res[i];
            for (size_t b = 0; b < sizeof(MmxTestResult); b++) {
                op_hash[op] ^= p[b];
                op_hash[op] *= 0x100000001B3ULL;
            }
        }
    }

    fprintf(f, "{\n");
    fprintf(f, "  \"format\": \"y2kbox-mmx-hw-ref-v1\",\n");
    fprintf(f, "  \"seed\": \"0x%016" PRIX64 "\",\n", seed);
    fprintf(f, "  \"total_cases\": %u,\n", count);
    fprintf(f, "  \"corpus_fnv1a\": \"0x%016" PRIX64 "\",\n", fnv1a_results(res, count));
    fprintf(f, "  \"cpu\": {\n");
    fprintf(f, "    \"vendor\": \"%s\",\n", cpu->vendor);
    fprintf(f, "    \"brand\": \"%s\",\n", cpu->brand);
    fprintf(f, "    \"family\": %u,\n", cpu->family);
    fprintf(f, "    \"model\": %u,\n", cpu->model);
    fprintf(f, "    \"stepping\": %u,\n", cpu->stepping);
    fprintf(f, "    \"mxcsr_mask\": \"0x%08X\",\n", cpu->mxcsr_mask);
    fprintf(f, "    \"hw_class\": \"%s\",\n", cpu->hw_class);
    fprintf(f, "    \"is_northwood\": %d\n", cpu->is_northwood);
    fprintf(f, "  },\n");
    fprintf(f, "  \"ops\": {\n");
    bool first = true;
    for (int i = 0; i < MMX_OP_COUNT; i++) {
        if (per_op[i] == 0) continue;
        fprintf(f, "%s    \"%s\": {\"cases\": %u, \"fnv1a\": \"0x%016" PRIX64 "\"}",
                first ? "" : ",\n", kOps[i].name, per_op[i], op_hash[i]);
        first = false;
    }
    fprintf(f, "\n  }\n}\n");
    fclose(f);
}

/* -------------------------------------------------------------------------
 * Stage 0: Verifier Self-Test (proves comparator catches 7 synthetic MMX bugs)
 * ------------------------------------------------------------------------- */
static int run_verifier_self_test(void)
{
    printf("mmx-verifier-self-test: running 7 negative regression probes against live HW kernel...\n");

    struct Probe {
        const char *id;
        MmxOpId     op;
        uint16_t    extra;
        int         mutation;
    } probes[] = {
        { "MMX-REGR-001 (missing 0xFFFF x87 exponent fill)",  MMX_OP_SEQ_X87_ALIAS,       0, 1 },
        { "MMX-REGR-002 (deferred enter_mmx wrong TOP/FTW)",  MMX_OP_SEQ_DEFER_ENTER_MMX, 0, 2 },
        { "MMX-REGR-003 (xmm_cache eviction XMM4 corruption)",MMX_OP_SEQ_XMM_CACHE_MIX,   0, 3 },
        { "MMX-REGR-004 (PMULHW wrong high-word lane)",       MMX_OP_PMULHW,              0, 4 },
        { "MMX-REGR-005 (MASKMOVQ selective byte clobber)",   MMX_OP_MASKMOVQ,            0, 5 },
        { "MMX-REGR-006 (post-EMMS x87 #IS stack fault)",     MMX_OP_SEQ_EMMS_X87_CHAIN,  0, 6 },
        { "MMX-REGR-007 (CVTPS2PI MXCSR sticky PE/IE loss)",  MMX_OP_CVTPS2PI,            0, 7 },
    };

    for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); i++) {
        MmxTestCase tc = make_base_case(probes[i].op, probes[i].extra, MMX_CASE_DIRECTED);
        put_u64(tc.mm_in[0], 0x7FFF800012345678ULL);
        put_u64(tc.mm_in[1], 0x80007FFF80008000ULL);
        put_u32(tc.xmm_in[0] + 0, 0x3FC00000u); /* 1.5 */
        put_u32(tc.xmm_in[0] + 4, 0x7F800000u); /* +Inf */

        MmxTestResult hw, buggy;
        mmx_hw_exec_case(&tc, &hw);

        /* First prove identical result passes */
        DiffInfo ok = compare_one(&tc, &hw, &hw, true);
        if (!ok.match) {
            fprintf(stderr, "mmx-verifier-self-test: FAIL — identity check failed for %s (%s)\n",
                    probes[i].id, ok.detail);
            return 1;
        }

        /* Now inject targeted emulator regression */
        buggy = hw;
        switch (probes[i].mutation) {
        case 1: buggy.st[0][8] = 0x00; buggy.st[0][9] = 0x40; break; /* forgot 0xFFFF exp */
        case 2: buggy.top_after ^= 3; buggy.ftw_after = 0xE0; break; /* deferred enter_mmx skipped */
        case 3: buggy.xmm[4][0] ^= 0x01; break;                      /* XMM4 cache clobber */
        case 4: buggy.st[0][1] ^= 0x80; break;                       /* PMULHW sign bug */
        case 5: buggy.mem_out[2] ^= 0xFF; break;                     /* MASKMOVQ clobbered unmasked byte */
        case 6: buggy.emms_check |= 0x00410000u; break;              /* post-EMMS #IS SF+IE */
        case 7: buggy.mxcsr_after &= ~0x003Fu; buggy.mxcsr_after ^= 0x20u; break;
        }

        DiffInfo caught = compare_one(&tc, &hw, &buggy, true);
        if (caught.match) {
            fprintf(stderr, "mmx-verifier-self-test: FAIL — failed to catch %s!\n", probes[i].id);
            return 1;
        }
        printf("  [OK] caught %-52s -> field=%s (%s)\n",
               probes[i].id, caught.field, caught.detail);
    }

    /* Also check architectural invariant on live HW for SEQ_X87_ALIAS */
    {
        MmxTestCase tc = make_base_case(MMX_OP_SEQ_X87_ALIAS, 0, MMX_CASE_DIRECTED);
        put_u64(tc.mm_in[0], 0x1122334455667788ULL);
        put_u64(tc.mm_in[1], 0x99AABBCCDDEEFF00ULL);
        MmxTestResult hw;
        mmx_hw_exec_case(&tc, &hw);
        if (hw.top_after != 0 || hw.ftw_after != 0xFF || hw.tw_after != 0x0096 ||
            get_u16(hw.st[0] + 8) != 0xFFFF || get_u16(hw.st[3] + 8) != 0xFFFF ||
            get_u16(hw.st[4] + 8) == 0xFFFF) {
            fprintf(stderr, "mmx-verifier-self-test: FAIL — HW x87/MMX alias invariant failed "
                    "(top=%u ftw=0x%02X tw=0x%04X exp0=0x%04X exp3=0x%04X exp4=0x%04X)\n",
                    hw.top_after, hw.ftw_after, hw.tw_after,
                    get_u16(hw.st[0] + 8), get_u16(hw.st[3] + 8), get_u16(hw.st[4] + 8));
            return 1;
        }
        printf("  [OK] live HW x87/MMX alias invariant verified (TOP=0 FTW=0xFF TW=0x%04X exp0/3=0xFFFF exp4=0x%04X)\n",
               hw.tw_after, get_u16(hw.st[4] + 8));
    }

    printf("mmx-verifier-self-test: PASS (all 7 synthetic regressions + live HW invariant verified)\n");
    return 0;
}

static int compare_files(const char *cases_path, const char *ref_path,
                         const char *got_path, bool is_stage1,
                         const char *label, const char *summary_md)
{
    uint32_t nc = 0, nr = 0, ng = 0;
    uint64_t seed = 0;
    MmxTestCase   *cases = read_cases_file(cases_path, &nc, &seed);
    MmxTestResult *ref   = read_results_file(ref_path, &nr);
    MmxTestResult *got   = read_results_file(got_path, &ng);

    if (nc != nr || nc != ng) {
        fprintf(stderr, "compare(%s): FAIL — count mismatch cases=%u ref=%u got=%u\n",
                label, nc, nr, ng);
        free(cases); free(ref); free(got);
        return 1;
    }

    uint32_t diffs = 0;
    uint32_t per_op_total[MMX_OP_COUNT];
    uint32_t per_op_fail[MMX_OP_COUNT];
    memset(per_op_total, 0, sizeof(per_op_total));
    memset(per_op_fail, 0, sizeof(per_op_fail));

    for (uint32_t i = 0; i < nc; i++) {
        uint16_t op = cases[i].op_id;
        if (op < MMX_OP_COUNT) per_op_total[op]++;
        DiffInfo d = compare_one(&cases[i], &ref[i], &got[i], is_stage1);
        if (!d.match) {
            diffs++;
            if (op < MMX_OP_COUNT) per_op_fail[op]++;
            if (diffs <= 20) {
                fprintf(stderr, "  DIFF case=%u op=%s(%u) extra=%u flags=0x%X field=%s: %s\n",
                        cases[i].case_id, op_name(op), op, cases[i].extra,
                        cases[i].flags, d.field, d.detail);
            }
        }
    }

    int ops_tested = 0;
    for (int i = 0; i < MMX_OP_COUNT; i++) {
        if (per_op_total[i] > 0) ops_tested++;
    }

    printf("%s: %s — %u/%u cases bit-exact across %d MMX ops (diffs=%u, seed=0x%016" PRIX64 ")\n",
           label, diffs == 0 ? "PASS" : "FAIL", nc - diffs, nc, ops_tested, diffs, seed);

    if (summary_md && summary_md[0]) {
        FILE *sf = fopen(summary_md, "a");
        if (sf) {
            fprintf(sf, "### %s\n\n", label);
            fprintf(sf, "- **Result:** %s (`%u / %u` cases exact across `%d` MMX/XMM-cache ops, `diffs=%u`)\n",
                    diffs == 0 ? "PASS" : "FAIL", nc - diffs, nc, ops_tested, diffs);
            fprintf(sf, "- **Seed:** `0x%016" PRIX64 "`\n\n", seed);
            fclose(sf);
        }
    }

    free(cases); free(ref); free(got);
    return diffs == 0 ? 0 : 1;
}

static void usage(void)
{
    fprintf(stderr,
        "Usage:\n"
        "  mmx_verify --verifier-self-test\n"
        "  mmx_verify --cpu-info\n"
        "  mmx_verify --gen-cases OUT.bin [--tier fast|ci|nightly] [--trials N] [--seed HEX] [--op NAME] [--case-id N]\n"
        "  mmx_verify --run-hw CASES.bin OUT.bin [--ref-json FILE] [--require-northwood]\n"
        "  mmx_verify --compare-stage1 CASES.bin HW.bin SOFT.bin [--summary-md FILE]\n"
        "  mmx_verify --compare-stage2 CASES.bin FAST.bin SOFT.bin [--label TEXT] [--summary-md FILE]\n");
}

int main(int argc, char **argv)
{
    if (argc < 2) { usage(); return 2; }

    if (strcmp(argv[1], "--verifier-self-test") == 0) {
        return run_verifier_self_test();
    }

    if (strcmp(argv[1], "--cpu-info") == 0) {
        MmxCpuInfo info;
        bool ok = detect_cpu_info(&info);
        print_cpu_info(&info);
        return ok ? 0 : 3;
    }

    if (strcmp(argv[1], "--gen-cases") == 0) {
        if (argc < 3) { usage(); return 2; }
        const char *out_path = argv[2];
        const char *tier = "ci";
        uint64_t seed = 0x59324B424D4D5801ULL;
        int trials = 0;
        int op_filter = -1;
        int64_t case_id_filter = -1;

        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--tier") == 0 && i + 1 < argc) tier = argv[++i];
            else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) seed = strtoull(argv[++i], NULL, 0);
            else if (strcmp(argv[i], "--trials") == 0 && i + 1 < argc) trials = atoi(argv[++i]);
            else if (strcmp(argv[i], "--op") == 0 && i + 1 < argc) {
                op_filter = find_op_by_name(argv[++i]);
                if (op_filter < 0) { fprintf(stderr, "Unknown MMX op '%s'\n", argv[i]); return 2; }
            } else if (strcmp(argv[i], "--case-id") == 0 && i + 1 < argc) {
                case_id_filter = strtoll(argv[++i], NULL, 0);
            } else {
                fprintf(stderr, "Unknown option '%s'\n", argv[i]); return 2;
            }
        }

        CaseVec vec = {0};
        generate_corpus(&vec, tier, seed, trials, op_filter);
        if (case_id_filter >= 0) {
            if ((uint64_t)case_id_filter >= vec.len) {
                fprintf(stderr, "case-id %" PRId64 " out of range (0..%zu)\n", case_id_filter, vec.len);
                free(vec.data);
                return 2;
            }
            MmxTestCase one = vec.data[case_id_filter];
            vec.data[0] = one;
            vec.len = 1;
        }
        write_cases_file(out_path, &vec, seed);
        printf("mmx-gen-cases: wrote %zu cases (tier=%s, seed=0x%016" PRIX64 ", ops=%d) -> %s\n",
               vec.len, tier, seed, op_filter >= 0 ? 1 : MMX_OP_COUNT, out_path);
        free(vec.data);
        return 0;
    }

    if (strcmp(argv[1], "--run-hw") == 0) {
        if (argc < 4) { usage(); return 2; }
        const char *cases_path = argv[2];
        const char *out_path   = argv[3];
        const char *ref_json   = NULL;
        bool req_nw = false;
        for (int i = 4; i < argc; i++) {
            if (strcmp(argv[i], "--ref-json") == 0 && i + 1 < argc) ref_json = argv[++i];
            else if (strcmp(argv[i], "--require-northwood") == 0) req_nw = true;
            else { fprintf(stderr, "Unknown option '%s'\n", argv[i]); return 2; }
        }

        MmxCpuInfo cpu;
        if (!detect_cpu_info(&cpu)) {
            fprintf(stderr, "mmx-run-hw: host CPU lacks physical MMX/SSE/SSE2 support\n");
            return 3;
        }
        if (req_nw && !cpu.is_northwood) {
            fprintf(stderr, "mmx-run-hw: --require-northwood requested, host is %s\n", cpu.brand);
            return 3;
        }

        uint32_t count = 0;
        uint64_t seed = 0;
        MmxTestCase *cases = read_cases_file(cases_path, &count, &seed);
        MmxTestResult *res = (MmxTestResult *)calloc(count ? count : 1, sizeof(MmxTestResult));
        if (!res) { fprintf(stderr, "OOM\n"); exit(1); }

        for (uint32_t i = 0; i < count; i++) {
            mmx_hw_exec_case(&cases[i], &res[i]);
        }
        write_results_file(out_path, res, count);
        if (ref_json) write_ref_json(ref_json, &cpu, cases, res, count, seed);
        printf("mmx-run-hw: executed %u cases on physical hardware (%s, %s, fnv1a=0x%016" PRIX64 ") -> %s\n",
               count, cpu.brand, cpu.hw_class, fnv1a_results(res, count), out_path);
        free(cases); free(res);
        return 0;
    }

    if (strcmp(argv[1], "--compare-stage1") == 0 || strcmp(argv[1], "--compare-stage2") == 0) {
        if (argc < 5) { usage(); return 2; }
        bool is_s1 = (strcmp(argv[1], "--compare-stage1") == 0);
        const char *cases_path = argv[2];
        const char *ref_path   = argv[3];
        const char *got_path   = argv[4];
        const char *label      = is_s1 ? "Stage 1: Physical MMX Hardware vs QEMU SoftFloat"
                                       : "Stage 2: Fast Path vs QEMU SoftFloat";
        const char *summary_md = NULL;
        for (int i = 5; i < argc; i++) {
            if (strcmp(argv[i], "--label") == 0 && i + 1 < argc) label = argv[++i];
            else if (strcmp(argv[i], "--summary-md") == 0 && i + 1 < argc) summary_md = argv[++i];
            else { fprintf(stderr, "Unknown option '%s'\n", argv[i]); return 2; }
        }
        return compare_files(cases_path, ref_path, got_path, is_s1, label, summary_md);
    }

    usage();
    return 2;
}
