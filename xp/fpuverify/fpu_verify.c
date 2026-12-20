/*
 * Y2KBox Unified Cross-Unit x87/MMX/SSE/SSE2 Verification Driver (PR #21)
 *
 * Implements:
 *   - CPUID provenance collector (--cpu-info)
 *   - Deterministic corpus generator (--gen-cases) covering:
 *       * Stage 0 Executor & Capture Self-Validation (non-contamination, #PF/#GP/#MF/#XM)
 *       * All 12 Mixed-Instruction Interaction Families (2.B)
 *       * Exception, Recovery & Host-State Preservation Suite (2.C / 2.D)
 *       * 4-Page Memory-Boundary, Crossing, #PF/#GP & Canary Suite (2.E)
 *       * Long-Running 32..256-Step Numerical Accumulation/Drift Sequences (2.F)
 *       * Metamorphic & Invariant Pairs (2.G)
 *       * Deterministic Seeded Randomized Sequence Generator (fast/ci/nightly/extended)
 *   - Stage 0 Independent Self-Validation Verifier (--self-validate)
 *   - Stage 1 Native Hardware Runner (--run-hw) with 4-page arena (RW|RW|Guard|RO)
 *     and isolated child subprocesses for faulting cases (Linux fork/pipe + sigaction,
 *     Windows CreateProcessA + VEH)
 *   - Stage 1 Comparator (--compare-stage1) checking complete IA-32 FP/SIMD state
 *     with preserved known-gap discipline and hard-fail on any unexpected fault
 *   - Stage 2 Comparator (--compare-stage2) enforcing 100% bit-exact equivalence across
 *     all 4 QEMU configurations + metamorphic pair checking
 *   - Case decoder/replayer (--replay-case) and Delta-Debugging Minimizer (--minimize-case)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#if !defined(_WIN32)
#  define _GNU_SOURCE
#endif

#include "fpu_seq_verify.h"

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <io.h>
#  include <process.h>
#else
#  include <fcntl.h>
#  include <signal.h>
#  include <sys/mman.h>
#  include <sys/types.h>
#  include <sys/wait.h>
#  include <ucontext.h>
#  include <unistd.h>
#endif

#if defined(__GNUC__) || defined(__clang__)
#  include <cpuid.h>
#endif

/* ============================================================================
 * Utilities: SplitMix64 PRNG, float/ext80/XMM encoding helpers
 * ============================================================================ */

static uint64_t g_rng_state = 0x21B0C7A593E4D81FULL;

static uint64_t sm64_next(uint64_t *s)
{
    uint64_t z = (*s += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static uint32_t rng_u32(void) { return (uint32_t)sm64_next(&g_rng_state); }
static uint32_t rng_range(uint32_t n) { return n ? (rng_u32() % n) : 0u; }

static uint32_t f32_to_u32(float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

static uint64_t f64_to_u64(double d)
{
    uint64_t u;
    memcpy(&u, &d, 8);
    return u;
}

/* Encode an IEEE-754 double into 80-bit x87 extended precision (10 bytes LE) */
static void f64_to_ext80(double d, uint8_t out[10])
{
    uint64_t bits = f64_to_u64(d);
    uint16_t sign = (uint16_t)((bits >> 63) & 1u);
    uint16_t exp11 = (uint16_t)((bits >> 52) & 0x7FFu);
    uint64_t frac = bits & ((1ULL << 52) - 1ULL);
    uint16_t exp15 = 0;
    uint64_t sig64 = 0;

    if (exp11 == 0) {
        if (frac == 0) {
            exp15 = 0;
            sig64 = 0;
        } else {
            /* Subnormal double -> normal 80-bit extended */
            int shift = 0;
            while ((frac & (1ULL << 52)) == 0) {
                frac <<= 1;
                shift++;
            }
            exp15 = (uint16_t)(16383 - 1022 - shift);
            sig64 = frac << 11;
        }
    } else if (exp11 == 0x7FFu) {
        exp15 = 0x7FFFu;
        if (frac == 0) {
            sig64 = 0x8000000000000000ULL; /* Inf */
        } else {
            sig64 = 0x8000000000000000ULL | (frac << 11); /* NaN */
        }
    } else {
        exp15 = (uint16_t)(exp11 - 1023 + 16383);
        sig64 = 0x8000000000000000ULL | (frac << 11);
    }

    uint16_t se = (uint16_t)((sign << 15) | exp15);
    memcpy(out, &sig64, 8);
    memcpy(out + 8, &se, 2);
}

static void ext80_set_raw(uint8_t out[10], uint64_t sig, uint16_t se)
{
    memcpy(out, &sig, 8);
    memcpy(out + 8, &se, 2);
}

static void xmm_set_f32x4(uint8_t out[16], float a, float b, float c, float d)
{
    uint32_t v[4] = { f32_to_u32(a), f32_to_u32(b), f32_to_u32(c), f32_to_u32(d) };
    memcpy(out, v, 16);
}

static void xmm_set_f64x2(uint8_t out[16], double a, double b)
{
    uint64_t v[2] = { f64_to_u64(a), f64_to_u64(b) };
    memcpy(out, v, 16);
}

static void xmm_set_u32x4(uint8_t out[16], uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    uint32_t v[4] = { a, b, c, d };
    memcpy(out, v, 16);
}

static void xmm_set_u64x2(uint8_t out[16], uint64_t a, uint64_t b)
{
    uint64_t v[2] = { a, b };
    memcpy(out, v, 16);
}

/* ============================================================================
 * Human-readable names for categories, opcodes, fault classes
 * ============================================================================ */

static const char *cat_name(uint16_t c)
{
    static const char *const names[FPU_CAT_COUNT] = {
        "SELF_VALIDATE", "MIX_LD_ARITH_ST", "MIX_RC_SWITCH", "MIX_PC_SWITCH",
        "MIX_ARITH_FIST", "MIX_CMP_BRANCH", "MIX_STACK_ARITH", "MIX_MMX_EMMS_X87",
        "MIX_SSE_MXCSR", "MIX_SSE_X87_CVT", "MIX_X87_SSE_INDEP", "MIX_FAST_SOFT",
        "MIX_ENV_ARITH", "EXCP_RECOVERY", "MEM_BOUNDARY", "LONG_NUMERICAL",
        "METAMORPHIC", "RANDOM_SEQ"
    };
    return (c < FPU_CAT_COUNT) ? names[c] : "UNKNOWN_CAT";
}

static const char *op_name(uint8_t op)
{
    static const char *const names[FSEQ_OP_COUNT] = {
        "NOP", "FLDCW_ALT", "LDMXCSR_ALT", "SNAP_MID", "FNCLEX", "FWAIT",
        "X87_FADD", "X87_FSUB", "X87_FMUL", "X87_FDIV", "X87_UNARY", "X87_STACK",
        "X87_MEM_LD", "X87_MEM_ST", "X87_CMP_BR", "X87_ENV_RT", "MMX_ALU",
        "MMX_XMM_CVT", "EMMS", "SSE_ADD", "SSE_SUB", "SSE_MUL", "SSE_DIV_SQRT",
        "SSE_MINMAX_CMP", "SSE_CVT_FP", "SSE_CVT_GPR", "SSE_SHUF_INT",
        "SSE_MEM_LD", "SSE_MEM_ST", "SSE_X87_BRIDGE", "X87_TRIG"
    };
    return (op < FSEQ_OP_COUNT) ? names[op] : "UNKNOWN_OP";
}

static const char *fault_name(uint8_t f)
{
    switch (f) {
    case FPU_FAULT_NONE:             return "NONE";
    case FPU_FAULT_GP:               return "GP(#13)";
    case FPU_FAULT_PF_NP_READ:       return "PF_NP_READ(#14)";
    case FPU_FAULT_PF_NP_WRITE:      return "PF_NP_WRITE(#14)";
    case FPU_FAULT_PF_RO_WRITE:      return "PF_RO_WRITE(#14)";
    case FPU_FAULT_MF:               return "MF(#16)";
    case FPU_FAULT_XM:               return "XM(#19)";
    case FPU_FAULT_OTHER_UNEXPECTED: return "OTHER_UNEXPECTED";
    default:                         return "INVALID_FAULT";
    }
}

static const char *origin_name(uint8_t o)
{
    switch (o) {
    case FPU_ORIGIN_GUEST_QEMU:   return "guest-qemu";
    case FPU_ORIGIN_HOST_LINUX:   return "host-linux";
    case FPU_ORIGIN_HOST_WINDOWS: return "host-windows";
    default:                      return "unknown";
    }
}

/* ============================================================================
 * CPUID Hardware Provenance Probe
 * ============================================================================ */

static void probe_cpu_info(FPUCpuInfo *ci)
{
    memset(ci, 0, sizeof(*ci));
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;

    __cpuid(0, eax, ebx, ecx, edx);
    memcpy(ci->vendor + 0, &ebx, 4);
    memcpy(ci->vendor + 4, &edx, 4);
    memcpy(ci->vendor + 8, &ecx, 4);
    ci->vendor[12] = '\0';

    __cpuid(1, eax, ebx, ecx, edx);
    ci->raw_eax = eax;
    uint32_t base_fam = (eax >> 8) & 0xFu;
    uint32_t base_mod = (eax >> 4) & 0xFu;
    uint32_t ext_fam  = (eax >> 20) & 0xFFu;
    uint32_t ext_mod  = (eax >> 16) & 0xFu;
    ci->family   = (base_fam == 0xFu) ? (base_fam + ext_fam) : base_fam;
    ci->model    = (base_fam == 6u || base_fam == 0xFu) ? ((ext_mod << 4) | base_mod) : base_mod;
    ci->stepping = eax & 0xFu;
    ci->has_fpu  = (edx & (1u << 0)) ? 1 : 0;
    ci->has_mmx  = (edx & (1u << 23)) ? 1 : 0;
    ci->has_sse  = (edx & (1u << 25)) ? 1 : 0;
    ci->has_sse2 = (edx & (1u << 26)) ? 1 : 0;
    ci->hypervisor = (ecx & (1u << 31)) ? 1 : 0;

    if (ci->hypervisor) {
        __cpuid(0x40000000u, eax, ebx, ecx, edx);
        memcpy(ci->hypervisor_vendor + 0, &ebx, 4);
        memcpy(ci->hypervisor_vendor + 4, &ecx, 4);
        memcpy(ci->hypervisor_vendor + 8, &edx, 4);
        ci->hypervisor_vendor[12] = '\0';
    } else {
        snprintf(ci->hypervisor_vendor, sizeof(ci->hypervisor_vendor), "none");
    }

    uint32_t max_ext = 0;
    __cpuid(0x80000000u, max_ext, ebx, ecx, edx);
    if (max_ext >= 0x80000004u) {
        uint32_t b[12];
        __cpuid(0x80000002u, b[0], b[1], b[2], b[3]);
        __cpuid(0x80000003u, b[4], b[5], b[6], b[7]);
        __cpuid(0x80000004u, b[8], b[9], b[10], b[11]);
        memcpy(ci->brand, b, 48);
        ci->brand[48] = '\0';
    } else {
        snprintf(ci->brand, sizeof(ci->brand), "unknown");
    }

    ci->is_northwood = (strcmp(ci->vendor, "GenuineIntel") == 0 &&
                        ci->family == 15 && ci->model == 2 && !ci->hypervisor) ? 1 : 0;

    if (ci->is_northwood) {
        snprintf(ci->hw_class, sizeof(ci->hw_class), "physical-northwood-p4");
    } else if (ci->hypervisor) {
        snprintf(ci->hw_class, sizeof(ci->hw_class), "modern-x86-virtualized");
    } else {
        snprintf(ci->hw_class, sizeof(ci->hw_class), "modern-x86-baremetal");
    }

#if defined(_WIN32)
    snprintf(ci->platform, sizeof(ci->platform), "windows-%s",
             sizeof(void *) == 8 ? "x86_64" : "i386");
#else
    snprintf(ci->platform, sizeof(ci->platform), "linux-%s",
             sizeof(void *) == 8 ? "x86_64" : "i386");
#endif

    snprintf(ci->microcode, sizeof(ci->microcode), "unknown");
#if !defined(_WIN32)
    FILE *fp = fopen("/proc/cpuinfo", "r");
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "microcode", 9) == 0) {
                char *colon = strchr(line, ':');
                if (colon) {
                    colon++;
                    while (*colon == ' ' || *colon == '\t') colon++;
                    char *nl = strpbrk(colon, "\r\n");
                    if (nl) *nl = '\0';
                    snprintf(ci->microcode, sizeof(ci->microcode), "%.31s", colon);
                    break;
                }
            }
        }
        fclose(fp);
    }
#endif
    ci->mxcsr_mask = 0x0000FFFFu;
}

static void write_cpu_info_json(const char *path, const FPUCpuInfo *ci)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "error: cannot write %s: %s\n", path, strerror(errno));
        exit(1);
    }
    fprintf(f,
            "{\n"
            "  \"magic\": \"%s\",\n"
            "  \"vendor\": \"%s\",\n"
            "  \"brand\": \"%s\",\n"
            "  \"family\": %u,\n"
            "  \"model\": %u,\n"
            "  \"stepping\": %u,\n"
            "  \"raw_eax\": \"0x%08X\",\n"
            "  \"hypervisor\": %s,\n"
            "  \"hypervisor_vendor\": \"%s\",\n"
            "  \"hw_class\": \"%s\",\n"
            "  \"is_northwood\": %s,\n"
            "  \"platform\": \"%s\",\n"
            "  \"microcode\": \"%s\",\n"
            "  \"has_fpu\": %s,\n"
            "  \"has_mmx\": %s,\n"
            "  \"has_sse\": %s,\n"
            "  \"has_sse2\": %s\n"
            "}\n",
            FPUV_CPU_MAGIC, ci->vendor, ci->brand, ci->family, ci->model, ci->stepping,
            ci->raw_eax, ci->hypervisor ? "true" : "false", ci->hypervisor_vendor,
            ci->hw_class, ci->is_northwood ? "true" : "false", ci->platform, ci->microcode,
            ci->has_fpu ? "true" : "false", ci->has_mmx ? "true" : "false",
            ci->has_sse ? "true" : "false", ci->has_sse2 ? "true" : "false");
    fclose(f);
}

/* ============================================================================
 * Case Builder & Dynamic Corpus Vector
 * ============================================================================ */

typedef struct CaseVec {
    FPUSeqCase *items;
    uint32_t    count;
    uint32_t    cap;
} CaseVec;

static void cv_init(CaseVec *v)
{
    v->items = NULL;
    v->count = 0;
    v->cap = 0;
}

static void cv_push(CaseVec *v, const FPUSeqCase *c)
{
    if (v->count >= v->cap) {
        uint32_t ncap = v->cap ? v->cap * 2u : 1024u;
        FPUSeqCase *ni = (FPUSeqCase *)realloc(v->items, (size_t)ncap * sizeof(FPUSeqCase));
        if (!ni) {
            fprintf(stderr, "error: out of memory allocating %u cases\n", ncap);
            exit(1);
        }
        v->items = ni;
        v->cap = ncap;
    }
    FPUSeqCase copy = *c;
    copy.case_id = v->count;
    v->items[v->count++] = copy;
}

static void case_init_default(FPUSeqCase *c, uint16_t cat, uint64_t seed)
{
    memset(c, 0, sizeof(*c));
    c->category       = cat;
    c->repeat_count   = 1;
    c->flags          = FPU_CASE_DIRECTED | FPU_CASE_CHECK_CANARIES;
    c->expected_fault = FPU_FAULT_NONE;
    c->mem_mode       = FPU_MEM_PAGE0_ALIGNED;
    c->init_x87_depth = 4;
    c->init_x87_cw    = FPU_X87_CW_DEFAULT;
    c->alt_x87_cw     = 0x077Fu;
    c->init_mxcsr     = FPU_MXCSR_DEFAULT;
    c->alt_mxcsr      = 0x00003F80u;
    c->int32_val      = -123456;
    c->mem_f64        = f64_to_u64(3.25);
    c->mem_f32        = f32_to_u32(1.75f);
    c->mem_i16        = 1234;
    c->mem_offset     = 0x0040u;
    c->seed           = seed;

    /* Distinct initial ST0..ST7 values to verify full 8-register stack capture */
    static const double st_def[8] = {
        1.5, 2.25, -3.5, 4.125, 5.75, -6.5, 7.25, 8.5
    };
    for (int i = 0; i < 8; i++) {
        f64_to_ext80(st_def[i], c->init_st[i]);
    }
    /* Distinct initial XMM0..XMM7 values to verify full 8-XMM capture */
    xmm_set_f32x4(c->init_xmm[0], 1.5f, -2.25f, 3.75f, -4.5f);
    xmm_set_f32x4(c->init_xmm[1], 0.5f,  1.25f, -0.75f, 2.5f);
    xmm_set_f64x2(c->init_xmm[2], 10.25, -20.5);
    xmm_set_f64x2(c->init_xmm[3],  3.5,    4.25);
    xmm_set_f64x2(c->init_xmm[4], -7.125, 11.75);
    xmm_set_f64x2(c->init_xmm[5],  2.5,   -3.25);
    xmm_set_f32x4(c->init_xmm[6], 9.5f, -8.25f, 7.125f, -6.5f);
    xmm_set_f32x4(c->init_xmm[7], 1.25f, 2.75f, -3.5f,   4.125f);
    xmm_set_f32x4(c->mem_128, 12.5f, -13.25f, 14.75f, -15.5f);
}

static void case_add_step(FPUSeqCase *c, uint8_t op, uint8_t a, uint8_t b)
{
    if (c->step_count < FPU_MAX_STEPS) {
        c->steps[c->step_count].op = op;
        c->steps[c->step_count].a = a;
        c->steps[c->step_count].b = b;
        c->steps[c->step_count].flags = 0;
        c->step_count++;
    }
}

/* ============================================================================
 * Stage 0: Executor & Capture Self-Validation Suite (Requirements #1, #2, #3)
 * ============================================================================ */

static void gen_stage0_self_validation(CaseVec *v, uint64_t seed)
{
    FPUSeqCase c;

    /* SV-0: FXSAVE + FNSTENV non-contamination check!
     * Set unmasked IM (CW=0x037E) and run NOP; verify cw_after == 0x037E (NOT 0x037F!). */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST;
    c.init_x87_cw = 0x037Eu;
    case_add_step(&c, FSEQ_OP_NOP, 0, 0);
    cv_push(v, &c);

    /* SV-1: SNAP_MID non-contamination check!
     * Set unmasked IM (CW=0x037E), take SNAP_MID, verify cw_mid == 0x037E AND cw_after == 0x037E. */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST;
    c.init_x87_cw = 0x037Eu;
    case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
    case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0); /* 1.5 + 2.25 = 3.75 (no invalid exc) */
    cv_push(v, &c);

    /* SV-2: Exact hand-computed full 8-register ST0..ST7 and XMM0..XMM7 preservation + arithmetic */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST;
    c.init_x87_depth = 8;
    case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0); /* ST0 = 1.5 + 2.25 = 3.75 */
    case_add_step(&c, FSEQ_OP_SSE_ADD, 0, 0);  /* XMM0 = XMM0 + XMM1 (f32x4) */
    case_add_step(&c, FSEQ_OP_SSE_ADD, 5, 0);  /* XMM4 = XMM4 + XMM5 (f64x2) */
    case_add_step(&c, FSEQ_OP_SSE_ADD, 6, 0);  /* XMM6 = XMM6 + XMM7 (f32 scalar) */
    cv_push(v, &c);

    /* SV-3: Positive #PF: Unmapped Guard Page 2 READ (0x2000) */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST | FPU_CASE_ISOLATE_HOST;
    c.mem_mode = FPU_MEM_PAGE2_GUARD;
    c.mem_offset = 0x2000u;
    c.expected_fault = FPU_FAULT_PF_NP_READ;
    c.expected_cr2_off = 0x2000u;
    c.expected_pf_write = 0;
    c.expected_pf_present = 0;
    case_add_step(&c, FSEQ_OP_X87_MEM_LD, 1, 0); /* fld qword [ARENA+0x2000] */
    cv_push(v, &c);

    /* SV-4: Positive #PF: Unmapped Guard Page 2 WRITE (0x2000) */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST | FPU_CASE_ISOLATE_HOST;
    c.mem_mode = FPU_MEM_PAGE2_GUARD;
    c.mem_offset = 0x2000u;
    c.expected_fault = FPU_FAULT_PF_NP_WRITE;
    c.expected_cr2_off = 0x2000u;
    c.expected_pf_write = 1;
    c.expected_pf_present = 0;
    case_add_step(&c, FSEQ_OP_SSE_MEM_ST, 0, 0); /* movaps [ARENA+0x2000], xmm0 */
    cv_push(v, &c);

    /* SV-5: Positive #PF: Page 1 (RW) -> Page 2 (Guard) crossing READ (0x1FFC, 8B -> CR2=0x2000) */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST | FPU_CASE_ISOLATE_HOST;
    c.mem_mode = FPU_MEM_PAGE12_CROSS;
    c.mem_offset = 0x1FFCu;
    c.expected_fault = FPU_FAULT_PF_NP_READ;
    c.expected_cr2_off = 0x2000u;
    c.expected_pf_write = 0;
    c.expected_pf_present = 0;
    case_add_step(&c, FSEQ_OP_X87_MEM_LD, 1, 0); /* fld qword [ARENA+0x1FFC] */
    cv_push(v, &c);

    /* SV-6: Positive #PF: Read-Only Page 3 WRITE (0x3000, CR0.WP=1 -> P=1, W=1) */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST | FPU_CASE_ISOLATE_HOST;
    c.mem_mode = FPU_MEM_PAGE3_RO;
    c.mem_offset = 0x3000u;
    c.expected_fault = FPU_FAULT_PF_RO_WRITE;
    c.expected_cr2_off = 0x3000u;
    c.expected_pf_write = 1;
    c.expected_pf_present = 1;
    case_add_step(&c, FSEQ_OP_SSE_MEM_ST, 0, 0); /* movaps [ARENA+0x3000], xmm0 */
    cv_push(v, &c);

    /* SV-7: Negative #PF control: Read-Only Page 3 READ (0x3000) MUST succeed */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST;
    c.mem_mode = FPU_MEM_PAGE3_RO;
    c.mem_offset = 0x3000u;
    c.expected_fault = FPU_FAULT_NONE;
    case_add_step(&c, FSEQ_OP_SSE_MEM_LD, 0, 0); /* movaps xmm0, [ARENA+0x3000] -> all 0x3C */
    cv_push(v, &c);

    /* SV-8: Negative #PF control: Valid Page 0 -> Page 1 crossing (0x0FFC) MUST succeed */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST;
    c.mem_mode = FPU_MEM_PAGE01_CROSS;
    c.mem_offset = 0x0FFCu;
    c.expected_fault = FPU_FAULT_NONE;
    case_add_step(&c, FSEQ_OP_SSE_MEM_ST, 1, 0); /* movups [ARENA+0x0FFC], xmm0 */
    case_add_step(&c, FSEQ_OP_SSE_MEM_LD, 3, 0); /* movupd xmm1, [ARENA+0x0FFC] */
    cv_push(v, &c);

    /* SV-9: Positive #GP: Unaligned 16-byte MOVAPS load (0x0041) */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST | FPU_CASE_ISOLATE_HOST;
    c.mem_mode = FPU_MEM_PAGE0_UNALIGNED;
    c.mem_offset = 0x0041u;
    c.expected_fault = FPU_FAULT_GP;
    case_add_step(&c, FSEQ_OP_SSE_MEM_LD, 0, 0); /* movaps xmm0, [ARENA+0x0041] */
    cv_push(v, &c);

    /* SV-10: Negative #GP control: Unaligned MOVUPS load (0x0041) MUST succeed */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST;
    c.mem_mode = FPU_MEM_PAGE0_UNALIGNED;
    c.mem_offset = 0x0041u;
    c.expected_fault = FPU_FAULT_NONE;
    case_add_step(&c, FSEQ_OP_SSE_MEM_LD, 1, 0); /* movups xmm0, [ARENA+0x0041] */
    cv_push(v, &c);

    /* SV-11: Positive #MF: Unmasked x87 divide-by-zero (CW=0x037B) + FWAIT */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST | FPU_CASE_ISOLATE_HOST;
    c.init_x87_cw = 0x037Bu; /* ZM unmasked */
    f64_to_ext80(1.0, c.init_st[0]);
    f64_to_ext80(0.0, c.init_st[1]);
    c.expected_fault = FPU_FAULT_MF;
    case_add_step(&c, FSEQ_OP_X87_FDIV, 0, 0); /* 1.0 / 0.0 sets ZE & ES */
    case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);    /* triggers #MF(16)! */
    cv_push(v, &c);

    /* SV-12: Negative #MF control: Masked x87 divide-by-zero (CW=0x037F) + FWAIT succeeds */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST;
    c.init_x87_cw = 0x037Fu;
    f64_to_ext80(1.0, c.init_st[0]);
    f64_to_ext80(0.0, c.init_st[1]);
    c.expected_fault = FPU_FAULT_NONE;
    case_add_step(&c, FSEQ_OP_X87_FDIV, 0, 0);
    case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
    cv_push(v, &c);

    /* SV-13: Positive #XM: Unmasked SSE2 divsd by zero (MXCSR=0x1D80, ZM unmasked)
     * Both native HW and QEMU SoftFloat must raise #XM (PR #25 fixed SSE-GAP-002). */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST | FPU_CASE_ISOLATE_HOST;
    c.init_mxcsr = 0x00001D80u;
    xmm_set_f64x2(c.init_xmm[0], 1.0, 2.0);
    xmm_set_f64x2(c.init_xmm[1], 0.0, 3.0);
    c.expected_fault = FPU_FAULT_XM;
    case_add_step(&c, FSEQ_OP_SSE_DIV_SQRT, 3, 0); /* divsd xmm0, xmm1 */
    cv_push(v, &c);

    /* SV-14: Negative #XM control: Masked SSE2 divsd by zero (MXCSR=0x1F80) succeeds */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST;
    c.init_mxcsr = 0x00001F80u;
    xmm_set_f64x2(c.init_xmm[0], 1.0, 2.0);
    xmm_set_f64x2(c.init_xmm[1], 0.0, 3.0);
    c.expected_fault = FPU_FAULT_NONE;
    case_add_step(&c, FSEQ_OP_SSE_DIV_SQRT, 3, 0);
    cv_push(v, &c);

    /* SV-15: Canary & aligned write integrity positive check */
    case_init_default(&c, FPU_CAT_SELF_VALIDATE, seed);
    c.flags |= FPU_CASE_SELF_TEST;
    c.mem_mode = FPU_MEM_PAGE0_ALIGNED;
    c.mem_offset = 0x0040u;
    case_add_step(&c, FSEQ_OP_SSE_MEM_ST, 0, 0);
    case_add_step(&c, FSEQ_OP_X87_MEM_ST, 4, 16);
    cv_push(v, &c);
}

/* ============================================================================
 * 2.B Directed Matrices: All 12 Mixed-Instruction Interaction Families
 * ============================================================================ */

static void gen_mixed_interaction_families(CaseVec *v, uint64_t seed)
{
    FPUSeqCase c;
    static const uint16_t rc_cws[4] = { 0x037F, 0x077F, 0x0B7F, 0x0F7F };
    static const uint16_t pc_cws[3] = { 0x007F, 0x027F, 0x037F };

    /* 2.B.1: x87 load -> arith -> store -> reload -> compare (across f32/f64/f80/i32) */
    for (int fmt = 0; fmt < 4; fmt++) {
        for (int rc = 0; rc < 4; rc++) {
            case_init_default(&c, FPU_CAT_MIX_LD_ARITH_ST, seed);
            c.init_x87_cw = rc_cws[rc];
            f64_to_ext80(1.0 / 3.0, c.init_st[0]);
            f64_to_ext80(7.0 / 11.0, c.init_st[1]);
            case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0);
            case_add_step(&c, FSEQ_OP_X87_FMUL, 3, 0);
            uint8_t st_op = (fmt == 0) ? 1 : (fmt == 1) ? 3 : (fmt == 2) ? 4 : 8;
            uint8_t ld_op = (fmt == 0) ? 0 : (fmt == 1) ? 1 : (fmt == 2) ? 2 : 4;
            case_add_step(&c, FSEQ_OP_X87_MEM_ST, st_op, 0);
            case_add_step(&c, FSEQ_OP_X87_MEM_LD, ld_op, 0);
            case_add_step(&c, FSEQ_OP_X87_CMP_BR, (uint8_t)(rc & 3), 1);
            cv_push(v, &c);
        }
    }

    /* 2.B.2: x87 CW rounding-mode switch -> arith -> restore -> repeat */
    for (int rc1 = 0; rc1 < 4; rc1++) {
        for (int rc2 = 0; rc2 < 4; rc2++) {
            if (rc1 == rc2) continue;
            case_init_default(&c, FPU_CAT_MIX_RC_SWITCH, seed);
            c.init_x87_cw = rc_cws[rc1];
            c.alt_x87_cw  = rc_cws[rc2];
            f64_to_ext80(1.0, c.init_st[0]);
            f64_to_ext80(3.0, c.init_st[1]);
            c.mem_f64 = f64_to_u64(1e-16);
            case_add_step(&c, FSEQ_OP_X87_FDIV, 0, 0);
            case_add_step(&c, FSEQ_OP_FLDCW_ALT, 0, 0);
            case_add_step(&c, FSEQ_OP_X87_FADD, 3, 0);
            case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
            case_add_step(&c, FSEQ_OP_FLDCW_ALT, 1, 0);
            case_add_step(&c, FSEQ_OP_X87_FSUB, 3, 0);
            case_add_step(&c, FSEQ_OP_X87_FMUL, 0, 0);
            cv_push(v, &c);
        }
    }

    /* 2.B.3: x87 PC transitions (24/53/64-bit) mid-chain */
    for (int p1 = 0; p1 < 3; p1++) {
        for (int p2 = 0; p2 < 3; p2++) {
            case_init_default(&c, FPU_CAT_MIX_PC_SWITCH, seed);
            c.init_x87_cw = pc_cws[p1];
            c.alt_x87_cw  = pc_cws[p2];
            f64_to_ext80(1.0, c.init_st[0]);
            f64_to_ext80(7.0, c.init_st[1]);
            case_add_step(&c, FSEQ_OP_X87_FDIV, 0, 0);
            case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
            case_add_step(&c, FSEQ_OP_FLDCW_ALT, 0, 0);
            case_add_step(&c, FSEQ_OP_X87_UNARY, 0, 0); /* fsqrt under new PC */
            case_add_step(&c, FSEQ_OP_X87_FMUL, 0, 0);
            case_add_step(&c, FSEQ_OP_FLDCW_ALT, 1, 0);
            case_add_step(&c, FSEQ_OP_X87_FADD, 3, 0);
            cv_push(v, &c);
        }
    }

    /* 2.B.4: x87 arithmetic -> integer conversion (FIST/FISTP 16/32/64) across 4 RCs */
    static const double int_edges[6] = {
        2.5, -2.5, 32767.49, -32768.49, 2147483647.0, -2147483648.0
    };
    for (int i = 0; i < 6; i++) {
        for (int rc = 0; rc < 4; rc++) {
            case_init_default(&c, FPU_CAT_MIX_ARITH_FIST, seed);
            c.init_x87_cw = rc_cws[rc];
            f64_to_ext80(int_edges[i], c.init_st[0]);
            f64_to_ext80(0.25, c.init_st[1]);
            case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0);
            case_add_step(&c, FSEQ_OP_X87_MEM_ST, 5, 0);  /* fist m16 */
            case_add_step(&c, FSEQ_OP_X87_MEM_ST, 7, 8);  /* fist m32 */
            case_add_step(&c, FSEQ_OP_X87_MEM_ST, 9, 16); /* fistp m64 */
            cv_push(v, &c);
        }
    }

    /* 2.B.5: x87 compare -> conditional control-flow branch trace (LT, EQ, GT, UNORD, -0==+0) */
    static const double cmp_pairs[6][2] = {
        { 1.5, 2.5 }, { 2.5, 2.5 }, { 3.5, 2.5 },
        { -0.0, +0.0 }, { 1.0, NAN }, { -INFINITY, INFINITY }
    };
    for (int p = 0; p < 6; p++) {
        for (int mode = 0; mode < 6; mode++) {
            case_init_default(&c, FPU_CAT_MIX_CMP_BRANCH, seed);
            f64_to_ext80(cmp_pairs[p][0], c.init_st[0]);
            f64_to_ext80(cmp_pairs[p][1], c.init_st[1]);
            case_add_step(&c, FSEQ_OP_X87_CMP_BR, (uint8_t)mode, 1);
            case_add_step(&c, FSEQ_OP_X87_FADD, 3, 0);
            case_add_step(&c, FSEQ_OP_X87_CMP_BR, (uint8_t)((mode + 1) % 6), 1);
            cv_push(v, &c);
        }
    }

    /* 2.B.6: x87 stack ops (FXCH, FLD STi, FST, FSTP, FFREE, FINCSTP, FDECSTP) + arith + stores */
    for (int variant = 0; variant < 8; variant++) {
        case_init_default(&c, FPU_CAT_MIX_STACK_ARITH, seed);
        c.init_x87_depth = 6;
        case_add_step(&c, FSEQ_OP_X87_STACK, (uint8_t)(variant % 4), 0);
        case_add_step(&c, FSEQ_OP_X87_STACK, 11, 0); /* fxch st4 */
        case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0);
        case_add_step(&c, FSEQ_OP_X87_STACK, 2, 0);  /* fld st0 */
        case_add_step(&c, FSEQ_OP_X87_FMUL, 2, 0);  /* fmulp */
        case_add_step(&c, FSEQ_OP_X87_STACK, (uint8_t)(4 + (variant % 5)), 0);
        case_add_step(&c, FSEQ_OP_X87_MEM_ST, 2, 0);
        cv_push(v, &c);
    }

    /* 2.B.7: MMX -> EMMS -> x87 tag/stack verification (and MMX without EMMS transition) */
    for (int emms_flag = 0; emms_flag < 2; emms_flag++) {
        for (int alu = 0; alu < 4; alu++) {
            case_init_default(&c, FPU_CAT_MIX_MMX_EMMS_X87, seed);
            c.init_x87_depth = 4;
            case_add_step(&c, FSEQ_OP_MMX_ALU, 6, 0); /* movq mm1, mem_f64 */
            case_add_step(&c, FSEQ_OP_MMX_ALU, 7, 0); /* mm0/mm4 + paddd */
            case_add_step(&c, FSEQ_OP_MMX_ALU, (uint8_t)alu, 0);
            case_add_step(&c, FSEQ_OP_MMX_ALU, 5, 0); /* movq [arena], mm0 */
            case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0); /* verify TW == 0x0000 in MMX mode! */
            if (emms_flag) {
                case_add_step(&c, FSEQ_OP_EMMS, 0, 0);
                case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0); /* fld1 */
                case_add_step(&c, FSEQ_OP_X87_FADD, 3, 0);
            }
            cv_push(v, &c);
        }
    }
    /* Targeted FPU-GAP-001 regressions: verify 0xFFFF exponent fill on written MMX regs only */
    {
        /* 1. Single-register movq mm1 write: R1 gets 0xFFFF; untouched x87 R4..R7 keep exponents */
        case_init_default(&c, FPU_CAT_MIX_MMX_EMMS_X87, seed);
        c.init_x87_depth = 4;
        c.mem_f64 = 0x0123456789ABCDEFULL;
        case_add_step(&c, FSEQ_OP_MMX_ALU, 6, 0); /* movq mm1, mem_f64 */
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
        cv_push(v, &c);

        /* 2. movd mm3 + pinsrw mm5: R3 & R5 get 0xFFFF; untouched x87 slots keep exponents */
        case_init_default(&c, FPU_CAT_MIX_MMX_EMMS_X87, seed);
        c.init_x87_depth = 4;
        c.mem_offset = 0x0040u;
        case_add_step(&c, FSEQ_OP_MMX_ALU, 10, 0); /* movd mm3, dword [arena+0x40] */
        case_add_step(&c, FSEQ_OP_MMX_ALU, 11, 0); /* pinsrw mm5, word [arena+0x40], 1 */
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
        cv_push(v, &c);

        /* 3. SSE-to-MMX conversions without EMMS: cvtps2pi/cvttpd2pi/movdq2q set 0xFFFF on R0..R2 */
        case_init_default(&c, FPU_CAT_MIX_MMX_EMMS_X87, seed);
        c.init_x87_depth = 4;
        case_add_step(&c, FSEQ_OP_MMX_XMM_CVT, 1, 0); /* cvtps2pi mm0, xmm0 */
        case_add_step(&c, FSEQ_OP_MMX_XMM_CVT, 5, 0); /* cvttpd2pi mm1, xmm1 */
        case_add_step(&c, FSEQ_OP_MMX_XMM_CVT, 7, 0); /* movdq2q mm2, xmm2 */
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
        cv_push(v, &c);

        /* 4. Read-only MMX stores (movq/movntq/movd): TOP=0, FTW=0xFF, NO register exponent clobbered */
        case_init_default(&c, FPU_CAT_MIX_MMX_EMMS_X87, seed);
        c.init_x87_depth = 4;
        c.mem_offset = 0x0040u;
        case_add_step(&c, FSEQ_OP_MMX_ALU, 5, 0);  /* movq [arena+0x40], mm0 */
        case_add_step(&c, FSEQ_OP_MMX_ALU, 8, 8);  /* movntq [arena+0x48], mm0 */
        case_add_step(&c, FSEQ_OP_MMX_ALU, 9, 16); /* movd [arena+0x50], mm0 */
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
        cv_push(v, &c);
    }

    /* 2.B.8: SSE arith -> LDMXCSR RC/FTZ/DAZ changes -> SSE arith */
    static const uint32_t mx_modes[8] = {
        0x1F80, 0x3F80, 0x5F80, 0x7F80, 0x9F80, 0x1FC0, 0x9FC0, 0xBF80
    };
    for (int m1 = 0; m1 < 8; m1++) {
        case_init_default(&c, FPU_CAT_MIX_SSE_MXCSR, seed);
        c.init_mxcsr = mx_modes[m1];
        c.alt_mxcsr  = mx_modes[(m1 + 3) & 7];
        xmm_set_f32x4(c.init_xmm[0], 1.0f, 1e-38f, -1.0f / 3.0f, 1e-40f);
        xmm_set_f32x4(c.init_xmm[1], 3.0f, 0.5f,    1e-7f,       2.0f);
        xmm_set_f64x2(c.init_xmm[2], 1e-308, 1.0 / 7.0);
        xmm_set_f64x2(c.init_xmm[3], 0.25,   1e-16);
        case_add_step(&c, FSEQ_OP_SSE_DIV_SQRT, 0, 0);
        case_add_step(&c, FSEQ_OP_SSE_MUL, 4, 0);
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
        case_add_step(&c, FSEQ_OP_LDMXCSR_ALT, 0, 0);
        case_add_step(&c, FSEQ_OP_SSE_ADD, 0, 0);
        case_add_step(&c, FSEQ_OP_SSE_SUB, 2, 0);
        case_add_step(&c, FSEQ_OP_LDMXCSR_ALT, 1, 0);
        case_add_step(&c, FSEQ_OP_SSE_MUL, 2, 0);
        cv_push(v, &c);
    }

    /* 2.B.9: SSE/SSE2 conversions mixed with x87 + MMX conversions */
    for (int cvt = 0; cvt < 10; cvt++) {
        case_init_default(&c, FPU_CAT_MIX_SSE_X87_CVT, seed);
        c.init_mxcsr = mx_modes[cvt & 3];
        case_add_step(&c, FSEQ_OP_SSE_X87_BRIDGE, 0, 0); /* x87 -> f32 -> xmm0 */
        case_add_step(&c, FSEQ_OP_SSE_CVT_FP, (uint8_t)cvt, 0);
        case_add_step(&c, FSEQ_OP_SSE_CVT_GPR, (uint8_t)(cvt % 6), 0);
        case_add_step(&c, FSEQ_OP_SSE_X87_BRIDGE, 3, 0); /* xmm0 -> f64 -> x87 */
        case_add_step(&c, FSEQ_OP_X87_FADD, 2, 0);
        cv_push(v, &c);
    }
    for (int mxc = 0; mxc < 8; mxc++) {
        case_init_default(&c, FPU_CAT_MIX_SSE_X87_CVT, seed);
        case_add_step(&c, FSEQ_OP_MMX_ALU, 6, 0);
        case_add_step(&c, FSEQ_OP_MMX_XMM_CVT, (uint8_t)mxc, 0);
        case_add_step(&c, FSEQ_OP_EMMS, 0, 0);
        case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0);
        case_add_step(&c, FSEQ_OP_SSE_ADD, 0, 0);
        cv_push(v, &c);
    }

    /* 2.B.10: Interleaved x87 and SSE2 state-independence checks across all 8 ST + 8 XMM */
    for (int k = 0; k < 8; k++) {
        case_init_default(&c, FPU_CAT_MIX_X87_SSE_INDEP, seed);
        c.init_x87_depth = 8;
        c.init_x87_cw = rc_cws[k & 3];
        c.init_mxcsr  = mx_modes[(k + 2) & 7];
        case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0);
        case_add_step(&c, FSEQ_OP_SSE_MUL, (uint8_t)k, 0);
        case_add_step(&c, FSEQ_OP_X87_FMUL, 1, 0);
        case_add_step(&c, FSEQ_OP_SSE_ADD, (uint8_t)((k + 1) & 7), 0);
        case_add_step(&c, FSEQ_OP_X87_FDIV, 3, 0);
        case_add_step(&c, FSEQ_OP_SSE_SHUF_INT, (uint8_t)(k & 7), 0);
        case_add_step(&c, FSEQ_OP_X87_UNARY, 0, 0);
        case_add_step(&c, FSEQ_OP_SSE_MINMAX_CMP, (uint8_t)(k & 7), 0);
        cv_push(v, &c);
    }

    /* 2.B.11: Mixed fast-path + SoftFloat sequences (FADD/FMUL + FSIN/FCOS/FPREM/FSCALE + SSE2) */
    for (int sfop = 3; sfop <= 7; sfop++) {
        for (int rc = 0; rc < 2; rc++) {
            case_init_default(&c, FPU_CAT_MIX_FAST_SOFT, seed);
            c.init_x87_cw = rc_cws[rc];
            f64_to_ext80(0.75, c.init_st[0]);
            f64_to_ext80(2.0, c.init_st[1]);
            case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0);      /* fast-path */
            case_add_step(&c, FSEQ_OP_X87_UNARY, (uint8_t)sfop, 0); /* SoftFloat (frndint/fscale/fprem/fsin/fcos) */
            case_add_step(&c, FSEQ_OP_SSE_MUL, 2, 0);       /* SSE2 fast-path */
            case_add_step(&c, FSEQ_OP_X87_FMUL, 3, 0);      /* x87 fast-path */
            case_add_step(&c, FSEQ_OP_SSE_DIV_SQRT, 7, 0);  /* sqrtsd */
            cv_push(v, &c);
        }
    }

    /* 2.B.12: FNSTENV / FNSAVE / FXSAVE round-trip + continued arithmetic */
    for (int env_kind = 0; env_kind < 3; env_kind++) {
        for (int cw_i = 0; cw_i < 4; cw_i++) {
            case_init_default(&c, FPU_CAT_MIX_ENV_ARITH, seed);
            c.init_x87_depth = 6;
            c.init_x87_cw = rc_cws[cw_i];
            c.init_mxcsr  = mx_modes[cw_i];
            case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0);
            case_add_step(&c, FSEQ_OP_SSE_ADD, 0, 0);
            case_add_step(&c, FSEQ_OP_X87_ENV_RT, (uint8_t)env_kind, 0);
            case_add_step(&c, FSEQ_OP_X87_FMUL, 3, 0);
            case_add_step(&c, FSEQ_OP_SSE_MUL, 2, 0);
            case_add_step(&c, FSEQ_OP_X87_FSUB, 0, 0);
            cv_push(v, &c);
        }
    }
}

/* ============================================================================
 * 2.C & 2.D: Exception, Recovery & Host-State Preservation Suite
 * ============================================================================ */

static void gen_exception_and_host_state_suite(CaseVec *v, uint64_t seed)
{
    FPUSeqCase c;

    /* 1. PR #16 regression scenario: 24-bit PC -> unmasked #MF -> recovery + subsequent x87 CW sync */
    static const uint16_t unmasked_cws[4] = { 0x007E, 0x027B, 0x037E, 0x037B };
    for (int i = 0; i < 4; i++) {
        case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed);
        c.flags |= FPU_CASE_ISOLATE_HOST;
        c.init_x87_cw = unmasked_cws[i];
        c.expected_fault = FPU_FAULT_MF;
        if ((unmasked_cws[i] & 0x01u) == 0) {
            /* Invalid op: sqrt(-1.0) */
            f64_to_ext80(-1.0, c.init_st[0]);
            case_add_step(&c, FSEQ_OP_X87_UNARY, 0, 0);
        } else {
            /* Zero divide: 1.0 / 0.0 */
            f64_to_ext80(1.0, c.init_st[0]);
            f64_to_ext80(0.0, c.init_st[1]);
            case_add_step(&c, FSEQ_OP_X87_FDIV, 0, 0);
        }
        case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
        cv_push(v, &c);

        /* Immediately follow with a 24-bit PC exact rounding case (verifies host CW did NOT drift!) */
        case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed);
        c.init_x87_cw = 0x007Fu; /* 24-bit PC RN */
        f64_to_ext80(1.0, c.init_st[0]);
        f64_to_ext80(3.0, c.init_st[1]);
        case_add_step(&c, FSEQ_OP_X87_FDIV, 0, 0);
        case_add_step(&c, FSEQ_OP_X87_FMUL, 3, 0);
        cv_push(v, &c);
    }

    /* 2. Masked x87 sticky flag accumulation & FNCLEX clearing */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed);
    f64_to_ext80(1.0, c.init_st[0]);
    f64_to_ext80(0.0, c.init_st[1]);
    case_add_step(&c, FSEQ_OP_X87_FDIV, 0, 0); /* sets ZE */
    case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0); /* sw_mid has ZE=1 */
    case_add_step(&c, FSEQ_OP_FNCLEX, 0, 0);
    case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0); /* fld1 */
    case_add_step(&c, FSEQ_OP_X87_FADD, 3, 0);  /* clean result */
    cv_push(v, &c);

    /* 3. x87 stack overflow (depth=8, FLD -> IE+SF+C1=1) and stack underflow (depth=0, FADD -> IE+SF+C1=0) */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed);
    c.init_x87_depth = 8;
    case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0); /* fld1 -> stack overflow! */
    case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
    cv_push(v, &c);

    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed);
    c.init_x87_depth = 0;
    case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0); /* empty register op -> stack underflow! */
    case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
    cv_push(v, &c);

    /* 4. Unmasked #XM (invalid, zero-divide) & masked MXCSR sticky flag persistence + clearing */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed);
    c.flags |= FPU_CASE_ISOLATE_HOST;
    c.init_mxcsr = 0x00001F00u; /* IM unmasked */
    xmm_set_f64x2(c.init_xmm[0], -4.0, 9.0);
    c.expected_fault = FPU_FAULT_XM;
    case_add_step(&c, FSEQ_OP_SSE_DIV_SQRT, 7, 0); /* sqrtsd(-4.0) -> #XM */
    cv_push(v, &c);

    /* Reserved-bit LDMXCSR -> #GP (tracked as SSE-GAP-001 on QEMU SoftFloat) */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed);
    c.flags |= FPU_CASE_ISOLATE_HOST;
    c.expected_fault = FPU_FAULT_GP;
    case_add_step(&c, FSEQ_OP_LDMXCSR_ALT, 2, 15); /* preset 15 = 0x00011F80 */
    cv_push(v, &c);

    /* MXCSR sticky flags persist across normal ops and clear on LDMXCSR */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed);
    c.init_mxcsr = 0x00001F80u;
    c.alt_mxcsr  = 0x00001F80u;
    xmm_set_f64x2(c.init_xmm[0], 1.0, 2.0);
    xmm_set_f64x2(c.init_xmm[1], 0.0, 3.0);
    case_add_step(&c, FSEQ_OP_SSE_DIV_SQRT, 3, 0); /* sets ZE */
    case_add_step(&c, FSEQ_OP_SSE_ADD, 5, 0);      /* sticky ZE persists */
    case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
    case_add_step(&c, FSEQ_OP_LDMXCSR_ALT, 0, 0);  /* clears sticky flags */
    case_add_step(&c, FSEQ_OP_SSE_ADD, 5, 0);
    cv_push(v, &c);

    /* 4b. Explicit 80-bit pseudo-denormal/denormal & NaN payload propagation */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed);
    ext80_set_raw(c.init_st[0], 0x8000000000000001ULL, 0x0000u); /* 80-bit pseudo-denormal */
    ext80_set_raw(c.init_st[1], 0x0000000000000001ULL, 0x0000u); /* 80-bit true denormal */
    xmm_set_u32x4(c.init_xmm[0], 0x7FC12345u, 0xFFC54321u, 0x00000001u, 0x80000001u);
    xmm_set_u64x2(c.init_xmm[2], 0x7FF8123456789ABCULL, 0x0000000000000001ULL);
    case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0);
    case_add_step(&c, FSEQ_OP_SSE_ADD, 0, 0);
    case_add_step(&c, FSEQ_OP_SSE_ADD, 2, 0);
    cv_push(v, &c);

    /* 5. Environment save/restore across exception state transitions */
    for (int ek = 0; ek < 3; ek++) {
        case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed);
        f64_to_ext80(1.0, c.init_st[0]);
        f64_to_ext80(0.0, c.init_st[1]);
        case_add_step(&c, FSEQ_OP_X87_FDIV, 0, 0); /* sets ZE */
        case_add_step(&c, FSEQ_OP_X87_ENV_RT, (uint8_t)ek, 0);
        case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0);
        case_add_step(&c, FSEQ_OP_X87_FADD, 3, 0);
        cv_push(v, &c);
    }
}

/* Session 208: high-density multi-cycle MMX/EMMS/x87/SSE2, 8-deep x87 stack +
 * FLDCW mid-chain toggle, exact Page 1->2 guard edges, and extra cross-unit
 * randomized stress sequences (appended after Session 205 to preserve IDs). */
static void gen_session208_verification_expansion(CaseVec *v, uint64_t seed, const char *tier)
{
    FPUSeqCase c;
    static const uint16_t s208_cws[4] = { 0x037Fu, 0x0F7Fu, 0x027Fu, 0x077Fu };
    static const uint32_t s208_mx[4]  = { 0x1F80u, 0x3F80u, 0x5F80u, 0x9FC0u };
    static const double   s208_ang[8] = {
        0.0, 0.375, -0.625, 1.0, -1.25, 2.0, -2.75, 4.5
    };

    /* 1. Multi-cycle MMX -> EMMS -> x87 -> FSTP -> SSE2 -> MMX -> EMMS -> x87 (4x4x8 = 128 cases) */
    for (uint8_t cwi = 0; cwi < 4; cwi++) {
        for (uint8_t mxi = 0; mxi < 4; mxi++) {
            for (uint8_t cvt = 0; cvt < 8; cvt++) {
                case_init_default(&c, FPU_CAT_MIX_MMX_EMMS_X87,
                                  seed + 0x208000u + (uint64_t)cwi * 64u + (uint64_t)mxi * 16u + cvt);
                c.flags = FPU_CASE_DIRECTED | FPU_CASE_CHECK_CANARIES;
                c.init_x87_cw = s208_cws[cwi];
                c.alt_x87_cw  = s208_cws[(cwi + 1u) & 3u];
                c.init_mxcsr  = s208_mx[mxi];
                c.alt_mxcsr   = s208_mx[(mxi + 1u) & 3u];
                c.mem_mode    = FPU_MEM_PAGE0_ALIGNED;
                c.mem_offset  = 0x0040u;
                /* Cycle 1: MMX + 8-reg xmm_cache burst -> EMMS -> x87 hx87 arith + FSTP */
                case_add_step(&c, FSEQ_OP_MMX_ALU, (uint8_t)(12u + (cvt % 10u)), 0);
                case_add_step(&c, FSEQ_OP_SSE_SHUF_INT, (uint8_t)(8u + (mxi & 3u)), 0);
                case_add_step(&c, FSEQ_OP_EMMS, 0, 0);
                case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0);
                case_add_step(&c, FSEQ_OP_X87_FMUL, 3, 0);
                case_add_step(&c, FSEQ_OP_X87_MEM_ST, 1, 0);
                /* Cycle 2: LDMXCSR + SSE_FAST + MMX_XMM_CVT -> EMMS -> FLDCW + x87 FADD */
                case_add_step(&c, FSEQ_OP_LDMXCSR_ALT, 0, 0);
                case_add_step(&c, FSEQ_OP_SSE_ADD, cvt, 0);
                case_add_step(&c, FSEQ_OP_MMX_XMM_CVT, cvt, 0);
                case_add_step(&c, FSEQ_OP_EMMS, 0, 0);
                case_add_step(&c, FSEQ_OP_FLDCW_ALT, 0, 0);
                case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0);
                case_add_step(&c, FSEQ_OP_X87_FADD, 2, 0);
                case_add_step(&c, FSEQ_OP_SSE_SHUF_INT, (uint8_t)(8u + ((mxi + 2u) & 3u)), 0);
                cv_push(v, &c);
            }
        }
    }

    /* 2. Exact Page 1->2 legal vs #PF guard-edge sweep for x87 m32/m64 & SSE unaligned m128 */
    static const struct {
        uint8_t  op;
        uint8_t  arg;
        uint16_t legal_off;
        uint16_t fault_off;
        uint8_t  fault_kind;
    } guard_probes[] = {
        { FSEQ_OP_X87_MEM_LD, 0, 0x1FFCu, 0x1FFDu, FPU_FAULT_PF_NP_READ  }, /* fld m32 (4B) */
        { FSEQ_OP_X87_MEM_LD, 1, 0x1FF8u, 0x1FF9u, FPU_FAULT_PF_NP_READ  }, /* fld m64 (8B) */
        { FSEQ_OP_X87_MEM_ST, 1, 0x1FFCu, 0x1FFDu, FPU_FAULT_PF_NP_WRITE }, /* fstp m32 (4B) */
        { FSEQ_OP_X87_MEM_ST, 2, 0x1FF8u, 0x1FF9u, FPU_FAULT_PF_NP_WRITE }, /* fstp m64 (8B) */
        { FSEQ_OP_SSE_MEM_LD, 1, 0x1FF0u, 0x1FF1u, FPU_FAULT_PF_NP_READ  }, /* movups ld (16B) */
        { FSEQ_OP_SSE_MEM_LD, 3, 0x1FF0u, 0x1FF1u, FPU_FAULT_PF_NP_READ  }, /* movdqu ld (16B) */
        { FSEQ_OP_SSE_MEM_ST, 1, 0x1FF0u, 0x1FF1u, FPU_FAULT_PF_NP_WRITE }, /* movups st (16B) */
        { FSEQ_OP_SSE_MEM_ST, 3, 0x1FF0u, 0x1FF1u, FPU_FAULT_PF_NP_WRITE }, /* movdqu st (16B) */
    };
    for (size_t gi = 0; gi < sizeof(guard_probes) / sizeof(guard_probes[0]); gi++) {
        /* Legal exact-edge access */
        case_init_default(&c, FPU_CAT_MEM_BOUNDARY, seed + 0x208400u + gi * 2u);
        c.flags = FPU_CASE_DIRECTED | FPU_CASE_CHECK_CANARIES;
        c.init_x87_depth = 3;
        c.mem_mode = FPU_MEM_PAGE12_CROSS;
        c.mem_offset = guard_probes[gi].legal_off;
        case_add_step(&c, FSEQ_OP_SSE_ADD, (uint8_t)(gi & 7u), 0);
        case_add_step(&c, guard_probes[gi].op, guard_probes[gi].arg, 0);
        case_add_step(&c, FSEQ_OP_X87_FADD, 2, 0);
        cv_push(v, &c);

        /* Faulting 1-byte-over guard-page access */
        case_init_default(&c, FPU_CAT_MEM_BOUNDARY, seed + 0x208400u + gi * 2u + 1u);
        c.flags = FPU_CASE_DIRECTED | FPU_CASE_CHECK_CANARIES;
        c.init_x87_depth = 3;
        c.mem_mode = FPU_MEM_PAGE12_CROSS;
        c.mem_offset = guard_probes[gi].fault_off;
        c.expected_fault = guard_probes[gi].fault_kind;
        c.expected_cr2_off = 0x2000u;
        case_add_step(&c, FSEQ_OP_SSE_ADD, (uint8_t)(gi & 7u), 0);
        case_add_step(&c, guard_probes[gi].op, guard_probes[gi].arg, 0);
        cv_push(v, &c);
    }

    /* 3. High-density cross-unit randomized stress sequences (scaled cleanly by tier) */
    uint32_t extra_rand = 1500u;
    if (strcmp(tier, "fast") == 0)          extra_rand = 200u;
    else if (strcmp(tier, "ci") == 0)       extra_rand = 1500u;
    else if (strcmp(tier, "nightly") == 0)  extra_rand = 3000u;
    else if (strcmp(tier, "extended") == 0) extra_rand = 4000u;

    uint64_t rstate = seed ^ 0x5332303846505552ULL;
    for (uint32_t i = 0; i < extra_rand; i++) {
        uint64_t cs = sm64_next(&rstate);
        case_init_default(&c, FPU_CAT_RANDOM_SEQ, cs);
        c.flags = FPU_CASE_RANDOM | FPU_CASE_CHECK_CANARIES;
        c.init_x87_depth = (uint8_t)(2u + (sm64_next(&rstate) % 5u));
        c.init_x87_cw = s208_cws[sm64_next(&rstate) & 3u];
        c.alt_x87_cw  = s208_cws[sm64_next(&rstate) & 3u];
        c.init_mxcsr  = s208_mx[sm64_next(&rstate) & 3u];
        c.alt_mxcsr   = s208_mx[sm64_next(&rstate) & 3u];
        uint32_t mm = (uint32_t)(sm64_next(&rstate) % 8u);
        if (mm < 5u) {
            c.mem_mode = FPU_MEM_PAGE0_ALIGNED;
            c.mem_offset = (uint16_t)(0x0040u + ((sm64_next(&rstate) & 3u) * 16u));
        } else {
            c.mem_mode = FPU_MEM_PAGE01_CROSS;
            c.mem_offset = (uint16_t)(0x0FF0u + (sm64_next(&rstate) % 12u));
        }
        f64_to_ext80(s208_ang[sm64_next(&rstate) & 7u], c.init_st[0]);
        bool in_mmx = false;
        uint32_t nsteps = 10u + (uint32_t)(sm64_next(&rstate) % 12u);
        for (uint32_t s = 0; s < nsteps && c.step_count + 3u < FPU_MAX_STEPS; s++) {
            uint32_t b = (uint32_t)(sm64_next(&rstate) % 100u);
            if (in_mmx) {
                if (b < 35u) {
                    case_add_step(&c, FSEQ_OP_MMX_ALU, (uint8_t)(sm64_next(&rstate) % 22u), 0);
                } else if (b < 55u) {
                    case_add_step(&c, FSEQ_OP_MMX_XMM_CVT, (uint8_t)(sm64_next(&rstate) & 7u), 0);
                } else if (b < 75u) {
                    case_add_step(&c, FSEQ_OP_SSE_SHUF_INT, (uint8_t)(8u + (sm64_next(&rstate) & 3u)), 0);
                } else {
                    case_add_step(&c, FSEQ_OP_EMMS, 0, 0);
                    case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0);
                    case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0);
                    in_mmx = false;
                }
            } else {
                if (b < 20u) {
                    case_add_step(&c, FSEQ_OP_SSE_SHUF_INT, (uint8_t)(8u + (sm64_next(&rstate) & 3u)), 0);
                } else if (b < 38u) {
                    case_add_step(&c, FSEQ_OP_FLDCW_ALT, (uint8_t)(sm64_next(&rstate) & 1u), 0);
                    case_add_step(&c, (uint8_t)(FSEQ_OP_X87_FADD + (sm64_next(&rstate) % 4u)),
                                  (uint8_t)(sm64_next(&rstate) % 5u), 0);
                } else if (b < 50u) {
                    /* Keep chained random sequences strictly bit-exact across Intel/AMD/SoftFloat
                     * (transcendental FSIN/FCOS 1-2 ULP tolerance is covered in dedicated trig suites). */
                    if (sm64_next(&rstate) & 1u) {
                        case_add_step(&c, FSEQ_OP_X87_CMP_BR, (uint8_t)(sm64_next(&rstate) % 6u), 0);
                    } else {
                        case_add_step(&c, FSEQ_OP_SSE_CVT_FP, (uint8_t)(sm64_next(&rstate) % 10u), 0);
                    }
                } else if (b < 65u) {
                    case_add_step(&c, FSEQ_OP_LDMXCSR_ALT, (uint8_t)(sm64_next(&rstate) & 1u), 0);
                    case_add_step(&c, (uint8_t)(FSEQ_OP_SSE_ADD + (sm64_next(&rstate) % 4u)),
                                  (uint8_t)(sm64_next(&rstate) & 7u), 0);
                } else if (b < 82u) {
                    case_add_step(&c, FSEQ_OP_MMX_ALU, (uint8_t)(sm64_next(&rstate) % 22u), 0);
                    in_mmx = true;
                } else {
                    case_add_step(&c, FSEQ_OP_SSE_X87_BRIDGE, (uint8_t)(sm64_next(&rstate) & 3u), 0);
                }
            }
        }
        cv_push(v, &c);
    }
}

/* ============================================================================
 * 2.E: Full 4-Page Memory-Boundary, Crossing, #PF/#GP & Canary Suite
 * ============================================================================ */

static void gen_memory_boundary_suite(CaseVec *v, uint64_t seed)
{
    FPUSeqCase c;

    /* 1. Valid Page 0 aligned & unaligned across 16/32/64/80/128-bit widths */
    static const uint16_t p0_offs[5] = { 0x0040, 0x0041, 0x0042, 0x0044, 0x0047 };
    for (int oi = 0; oi < 5; oi++) {
        /* x87 f32/f64/f80/i16/i32/i64 load & store */
        for (int fmt = 0; fmt < 6; fmt++) {
            case_init_default(&c, FPU_CAT_MEM_BOUNDARY, seed);
            c.mem_mode = (oi == 0) ? FPU_MEM_PAGE0_ALIGNED : FPU_MEM_PAGE0_UNALIGNED;
            c.mem_offset = p0_offs[oi];
            case_add_step(&c, FSEQ_OP_X87_MEM_LD, (uint8_t)fmt, 0);
            case_add_step(&c, FSEQ_OP_X87_FADD, 3, 0);
            uint8_t st_a = (fmt == 0) ? 1 : (fmt == 1) ? 3 : (fmt == 2) ? 4 :
                           (fmt == 3) ? 6 : (fmt == 4) ? 8 : 9;
            case_add_step(&c, FSEQ_OP_X87_MEM_ST, st_a, 16);
            cv_push(v, &c);
        }
        /* SSE unaligned-safe loads/stores (movups/movupd/movdqu/movss/movsd) */
        static const uint8_t sse_safe[5] = { 1, 3, 5, 6, 7 };
        for (int si = 0; si < 5; si++) {
            case_init_default(&c, FPU_CAT_MEM_BOUNDARY, seed);
            c.mem_mode = (oi == 0) ? FPU_MEM_PAGE0_ALIGNED : FPU_MEM_PAGE0_UNALIGNED;
            c.mem_offset = p0_offs[oi];
            case_add_step(&c, FSEQ_OP_SSE_MEM_ST, sse_safe[si], 0);
            case_add_step(&c, FSEQ_OP_SSE_MEM_LD, sse_safe[si], 0);
            cv_push(v, &c);
        }
    }

    /* 2. Valid Page 0 -> Page 1 crossing accesses (16/32/64/80/128-bit) */
    static const struct { uint16_t off; uint8_t op_ld; uint8_t a_ld; uint8_t op_st; uint8_t a_st; } cross_ok[] = {
        { 0x0FFFu, FSEQ_OP_X87_MEM_LD, 3, FSEQ_OP_X87_MEM_ST, 6 }, /* 16-bit crossing */
        { 0x0FFEu, FSEQ_OP_X87_MEM_LD, 0, FSEQ_OP_X87_MEM_ST, 1 }, /* 32-bit crossing */
        { 0x0FFCu, FSEQ_OP_X87_MEM_LD, 1, FSEQ_OP_X87_MEM_ST, 3 }, /* 64-bit crossing */
        { 0x0FFAu, FSEQ_OP_X87_MEM_LD, 2, FSEQ_OP_X87_MEM_ST, 4 }, /* 80-bit crossing */
        { 0x0FF8u, FSEQ_OP_SSE_MEM_LD, 1, FSEQ_OP_SSE_MEM_ST, 1 }, /* 128-bit MOVUPS crossing */
        { 0x0FF4u, FSEQ_OP_SSE_MEM_LD, 3, FSEQ_OP_SSE_MEM_ST, 3 }, /* 128-bit MOVUPD crossing */
        { 0x0FF1u, FSEQ_OP_SSE_MEM_LD, 5, FSEQ_OP_SSE_MEM_ST, 5 }, /* 128-bit MOVDQU crossing */
        { 0x0FFCu, FSEQ_OP_MMX_ALU,    4, FSEQ_OP_MMX_ALU,    5 }, /* 64-bit MMX MOVQ crossing */
    };
    for (size_t i = 0; i < sizeof(cross_ok) / sizeof(cross_ok[0]); i++) {
        case_init_default(&c, FPU_CAT_MEM_BOUNDARY, seed);
        c.mem_mode = FPU_MEM_PAGE01_CROSS;
        c.mem_offset = cross_ok[i].off;
        if (cross_ok[i].op_st == FSEQ_OP_MMX_ALU) {
            case_add_step(&c, FSEQ_OP_MMX_ALU, 6, 0); /* seed mm1 */
            case_add_step(&c, FSEQ_OP_MMX_ALU, 7, 0); /* seed mm0 = mm0 + mm1 */
        }
        case_add_step(&c, cross_ok[i].op_st, cross_ok[i].a_st, 0);
        case_add_step(&c, cross_ok[i].op_ld, cross_ok[i].a_ld, 0);
        cv_push(v, &c);
    }

    /* 3. Unaligned 16-byte SSE/SSE2 #GP(13) matrix (movaps/movapd/movdqa/movntps/movntdq) */
    static const struct { uint8_t op; uint8_t a; uint16_t off; } gp_cases[] = {
        { FSEQ_OP_SSE_MEM_LD, 0, 0x0041 }, /* movaps ld +1 */
        { FSEQ_OP_SSE_MEM_ST, 0, 0x0044 }, /* movaps st +4 */
        { FSEQ_OP_SSE_MEM_LD, 2, 0x0048 }, /* movapd ld +8 */
        { FSEQ_OP_SSE_MEM_ST, 2, 0x0042 }, /* movapd st +2 */
        { FSEQ_OP_SSE_MEM_LD, 4, 0x004F }, /* movdqa ld +15 */
        { FSEQ_OP_SSE_MEM_ST, 4, 0x0041 }, /* movdqa st +1 */
        { FSEQ_OP_SSE_MEM_ST, 8, 0x0044 }, /* movntps st +4 */
        { FSEQ_OP_SSE_MEM_ST, 9, 0x0048 }, /* movntdq st +8 */
    };
    for (size_t i = 0; i < sizeof(gp_cases) / sizeof(gp_cases[0]); i++) {
        case_init_default(&c, FPU_CAT_MEM_BOUNDARY, seed);
        c.flags |= FPU_CASE_ISOLATE_HOST;
        c.mem_mode = FPU_MEM_PAGE0_UNALIGNED;
        c.mem_offset = gp_cases[i].off;
        c.expected_fault = FPU_FAULT_GP;
        /* Run a valid x87 op BEFORE the faulting SSE op to verify architectural state preserved */
        case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0);
        case_add_step(&c, gp_cases[i].op, gp_cases[i].a, 0);
        cv_push(v, &c);
    }

    /* 4. Guard Page 2 (#PF Not Present) & Page 1->2 Crossing (#PF) & RO Page 3 (#PF Write) */
    static const struct {
        uint8_t mode; uint16_t off; uint32_t cr2; uint8_t pf_w; uint8_t pf_p;
        uint8_t fault; uint8_t op; uint8_t a;
    } pf_cases[] = {
        { FPU_MEM_PAGE2_GUARD,  0x2000, 0x2000, 0, 0, FPU_FAULT_PF_NP_READ,  FSEQ_OP_X87_MEM_LD, 0 },
        { FPU_MEM_PAGE2_GUARD,  0x2000, 0x2000, 0, 0, FPU_FAULT_PF_NP_READ,  FSEQ_OP_X87_MEM_LD, 2 },
        { FPU_MEM_PAGE2_GUARD,  0x2000, 0x2000, 1, 0, FPU_FAULT_PF_NP_WRITE, FSEQ_OP_X87_MEM_ST, 3 },
        { FPU_MEM_PAGE2_GUARD,  0x2000, 0x2000, 0, 0, FPU_FAULT_PF_NP_READ,  FSEQ_OP_SSE_MEM_LD, 0 },
        { FPU_MEM_PAGE2_GUARD,  0x2000, 0x2000, 1, 0, FPU_FAULT_PF_NP_WRITE, FSEQ_OP_SSE_MEM_ST, 4 },
        { FPU_MEM_PAGE12_CROSS, 0x1FF8, 0x2000, 0, 0, FPU_FAULT_PF_NP_READ,  FSEQ_OP_SSE_MEM_LD, 1 },
        { FPU_MEM_PAGE12_CROSS, 0x1FF8, 0x2000, 1, 0, FPU_FAULT_PF_NP_WRITE, FSEQ_OP_SSE_MEM_ST, 1 },
        { FPU_MEM_PAGE12_CROSS, 0x1FFA, 0x2000, 0, 0, FPU_FAULT_PF_NP_READ,  FSEQ_OP_X87_MEM_LD, 2 },
        { FPU_MEM_PAGE3_RO,     0x3000, 0x3000, 1, 1, FPU_FAULT_PF_RO_WRITE, FSEQ_OP_X87_MEM_ST, 1 },
        { FPU_MEM_PAGE3_RO,     0x3000, 0x3000, 1, 1, FPU_FAULT_PF_RO_WRITE, FSEQ_OP_SSE_MEM_ST, 0 },
        { FPU_MEM_PAGE3_RO,     0x3000, 0x3000, 1, 1, FPU_FAULT_PF_RO_WRITE, FSEQ_OP_MMX_ALU,    5 },
        /* Targeted FPU-GAP-002 regressions: precise #PF across MMX store & load variants */
        { FPU_MEM_PAGE3_RO,     0x3000, 0x3000, 1, 1, FPU_FAULT_PF_RO_WRITE, FSEQ_OP_MMX_ALU,    8 }, /* movntq [ro] */
        { FPU_MEM_PAGE3_RO,     0x3000, 0x3000, 1, 1, FPU_FAULT_PF_RO_WRITE, FSEQ_OP_MMX_ALU,    9 }, /* movd [ro] */
        { FPU_MEM_PAGE2_GUARD,  0x2000, 0x2000, 1, 0, FPU_FAULT_PF_NP_WRITE, FSEQ_OP_MMX_ALU,    5 }, /* movq [guard] */
        { FPU_MEM_PAGE12_CROSS, 0x1FFC, 0x2000, 1, 0, FPU_FAULT_PF_NP_WRITE, FSEQ_OP_MMX_ALU,    5 }, /* movq cross #PF */
        { FPU_MEM_PAGE2_GUARD,  0x2000, 0x2000, 0, 0, FPU_FAULT_PF_NP_READ,  FSEQ_OP_MMX_ALU,    4 }, /* movq ld [guard] */
        { FPU_MEM_PAGE2_GUARD,  0x2000, 0x2000, 0, 0, FPU_FAULT_PF_NP_READ,  FSEQ_OP_MMX_ALU,   10 }, /* movd ld [guard] */
    };
    for (size_t i = 0; i < sizeof(pf_cases) / sizeof(pf_cases[0]); i++) {
        case_init_default(&c, FPU_CAT_MEM_BOUNDARY, seed);
        c.flags |= FPU_CASE_ISOLATE_HOST;
        c.mem_mode = pf_cases[i].mode;
        c.mem_offset = pf_cases[i].off;
        c.expected_fault = pf_cases[i].fault;
        c.expected_cr2_off = pf_cases[i].cr2;
        c.expected_pf_write = pf_cases[i].pf_w;
        c.expected_pf_present = pf_cases[i].pf_p;
        /* Non-faulting arithmetic before the faulting memory step: verify registers NOT corrupted */
        case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0);
        case_add_step(&c, FSEQ_OP_SSE_ADD, 0, 0);
        case_add_step(&c, pf_cases[i].op, pf_cases[i].a, 0);
        cv_push(v, &c);
    }

    /* 5. Read-Only Page 3 READS must succeed across x87/MMX/SSE */
    case_init_default(&c, FPU_CAT_MEM_BOUNDARY, seed);
    c.mem_mode = FPU_MEM_PAGE3_RO;
    c.mem_offset = 0x3000u;
    case_add_step(&c, FSEQ_OP_X87_MEM_LD, 1, 0);
    case_add_step(&c, FSEQ_OP_SSE_MEM_LD, 0, 0);
    case_add_step(&c, FSEQ_OP_SSE_MEM_LD, 4, 0);
    cv_push(v, &c);
}

/* ============================================================================
 * 2.F: Long-Running Numerical Sequences (32..256 steps via repeat_count)
 * ============================================================================ */

static void gen_long_numerical_suite(CaseVec *v, uint64_t seed)
{
    FPUSeqCase c;

    /* 1. Repeated accumulation & rounding drift (128 ops: 16 repeats x 8 steps) */
    for (int rc = 0; rc < 4; rc++) {
        case_init_default(&c, FPU_CAT_LONG_NUMERICAL, seed);
        c.init_x87_cw = (uint16_t)(0x037Fu | (rc << 10));
        c.init_mxcsr  = (uint32_t)(0x1F80u | (rc << 13));
        c.repeat_count = 16;
        f64_to_ext80(1.0, c.init_st[0]);
        f64_to_ext80(1e-7, c.init_st[1]);
        c.mem_f64 = f64_to_u64(1.0 / 3.0);
        c.mem_f32 = f32_to_u32(1.0f / 7.0f);
        xmm_set_f32x4(c.init_xmm[0], 1.0f, 1.0f, 1.0f, 1.0f);
        xmm_set_f32x4(c.init_xmm[1], 1e-6f, -1e-6f, 1.0f / 3.0f, -1.0f / 7.0f);
        case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0);
        case_add_step(&c, FSEQ_OP_X87_FADD, 3, 0);
        case_add_step(&c, FSEQ_OP_X87_FSUB, 4, 0);
        case_add_step(&c, FSEQ_OP_SSE_ADD, 0, 0);
        case_add_step(&c, FSEQ_OP_SSE_ADD, 2, 0);
        case_add_step(&c, FSEQ_OP_X87_MEM_ST, 2, 0);
        case_add_step(&c, FSEQ_OP_X87_MEM_LD, 1, 0);
        case_add_step(&c, FSEQ_OP_X87_FADD, 2, 0);
        cv_push(v, &c);
    }

    /* 2. Catastrophic cancellation chain (64 ops) */
    case_init_default(&c, FPU_CAT_LONG_NUMERICAL, seed);
    c.repeat_count = 8;
    f64_to_ext80(1e15, c.init_st[0]);
    f64_to_ext80(1e15 + 0.125, c.init_st[1]);
    c.mem_f64 = f64_to_u64(1e15);
    xmm_set_f64x2(c.init_xmm[0], 1e15, -1e15);
    xmm_set_f64x2(c.init_xmm[1], 0.125, 0.125);
    case_add_step(&c, FSEQ_OP_X87_FSUB, 0, 0);
    case_add_step(&c, FSEQ_OP_X87_FADD, 3, 0);
    case_add_step(&c, FSEQ_OP_X87_FSUB, 3, 0);
    case_add_step(&c, FSEQ_OP_X87_FMUL, 0, 0);
    case_add_step(&c, FSEQ_OP_SSE_ADD, 2, 0);
    case_add_step(&c, FSEQ_OP_SSE_SUB, 2, 0);
    case_add_step(&c, FSEQ_OP_SSE_X87_BRIDGE, 1, 0);
    case_add_step(&c, FSEQ_OP_SSE_X87_BRIDGE, 3, 0);
    case_add_step(&c, FSEQ_OP_X87_STACK, 5, 0);
    cv_push(v, &c);

    /* 3. Gradual underflow / subnormal approach & overflow approach (128 ops) */
    case_init_default(&c, FPU_CAT_LONG_NUMERICAL, seed);
    c.repeat_count = 16;
    f64_to_ext80(1e-290, c.init_st[0]);
    f64_to_ext80(0.0625, c.init_st[1]);
    xmm_set_f32x4(c.init_xmm[0], 1e-30f, -1e-30f, 1e30f, -1e30f);
    xmm_set_f32x4(c.init_xmm[1], 0.0625f, 0.0625f, 4.0f, 4.0f);
    case_add_step(&c, FSEQ_OP_X87_FMUL, 0, 0);
    case_add_step(&c, FSEQ_OP_SSE_MUL, 0, 0);
    case_add_step(&c, FSEQ_OP_SSE_MUL, 2, 0);
    case_add_step(&c, FSEQ_OP_X87_MEM_ST, 2, 0);
    cv_push(v, &c);

    /* 4. Rounding-mode & precision-mode cycling over 256 steps (16 repeats x 16 steps) */
    case_init_default(&c, FPU_CAT_LONG_NUMERICAL, seed);
    c.repeat_count = 16;
    f64_to_ext80(1.234567890123456, c.init_st[0]);
    f64_to_ext80(0.987654321098765, c.init_st[1]);
    for (int i = 0; i < 4; i++) {
        case_add_step(&c, FSEQ_OP_FLDCW_ALT, 2, (uint8_t)(i * 3));
        case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0);
        case_add_step(&c, FSEQ_OP_LDMXCSR_ALT, 2, (uint8_t)i);
        case_add_step(&c, FSEQ_OP_SSE_MUL, 2, 0);
    }
    cv_push(v, &c);
}

/* ============================================================================
 * 2.G: Metamorphic & Invariant Pairs
 *   meta_pair_kind:
 *     1 = base of save/restore pair (paired with immediately following case_id+1, kind=2)
 *     3 = unrelated-register preservation check (XMM untouched by x87-only, ST untouched by SSE-only)
 *     4 = base of exact algebraic equivalence pair (paired with immediately following case_id+1, kind=5)
 * ============================================================================ */

static void gen_metamorphic_suite(CaseVec *v, uint64_t seed)
{
    FPUSeqCase a, b;

    /* Pair 1 & 2: Save/restore identity (FXSAVE+FXRSTOR and FNSAVE+FRSTOR) */
    for (int rt = 1; rt <= 2; rt++) {
        case_init_default(&a, FPU_CAT_METAMORPHIC, seed);
        a.flags |= FPU_CASE_METAMORPHIC;
        a.meta_pair_kind = 1;
        case_add_step(&a, FSEQ_OP_X87_FADD, 0, 0);
        case_add_step(&a, FSEQ_OP_SSE_MUL, 0, 0);
        case_add_step(&a, FSEQ_OP_X87_FMUL, 3, 0);
        case_add_step(&a, FSEQ_OP_SSE_ADD, 2, 0);

        b = a;
        b.meta_pair_kind = 2;
        b.step_count = 0;
        case_add_step(&b, FSEQ_OP_X87_FADD, 0, 0);
        case_add_step(&b, FSEQ_OP_SSE_MUL, 0, 0);
        case_add_step(&b, FSEQ_OP_X87_ENV_RT, (uint8_t)rt, 0);
        case_add_step(&b, FSEQ_OP_X87_FMUL, 3, 0);
        case_add_step(&b, FSEQ_OP_SSE_ADD, 2, 0);

        cv_push(v, &a);
        cv_push(v, &b);
    }

    /* Preservation check 3A: x87-only sequence MUST preserve all XMM0..XMM7 & MXCSR bit-for-bit */
    case_init_default(&a, FPU_CAT_METAMORPHIC, seed);
    a.flags |= FPU_CASE_METAMORPHIC;
    a.meta_pair_kind = 3;
    case_add_step(&a, FSEQ_OP_X87_FADD, 0, 0);
    case_add_step(&a, FSEQ_OP_X87_FMUL, 1, 0);
    case_add_step(&a, FSEQ_OP_X87_UNARY, 0, 0);
    case_add_step(&a, FSEQ_OP_X87_MEM_ST, 2, 0);
    cv_push(v, &a);

    /* Preservation check 3B: SSE-only sequence MUST preserve all ST0..ST7, CW, SW, TW bit-for-bit */
    case_init_default(&a, FPU_CAT_METAMORPHIC, seed);
    a.flags |= FPU_CASE_METAMORPHIC;
    a.meta_pair_kind = 6; /* SSE-only preserves x87 */
    a.init_x87_depth = 8;
    case_add_step(&a, FSEQ_OP_SSE_ADD, 0, 0);
    case_add_step(&a, FSEQ_OP_SSE_MUL, 4, 0);
    case_add_step(&a, FSEQ_OP_SSE_SUB, 5, 0);
    case_add_step(&a, FSEQ_OP_SSE_DIV_SQRT, 7, 0);
    cv_push(v, &a);

    /* Algebraic exact pair 4/5A: double FCHS identity (x == --x) */
    case_init_default(&a, FPU_CAT_METAMORPHIC, seed);
    a.flags |= FPU_CASE_METAMORPHIC;
    a.meta_pair_kind = 4;
    case_add_step(&a, FSEQ_OP_X87_FADD, 0, 0);
    case_add_step(&a, FSEQ_OP_X87_FMUL, 3, 0);

    b = a;
    b.meta_pair_kind = 5;
    case_add_step(&b, FSEQ_OP_X87_UNARY, 1, 0); /* fchs */
    case_add_step(&b, FSEQ_OP_X87_UNARY, 1, 0); /* fchs */
    cv_push(v, &a);
    cv_push(v, &b);

    /* Algebraic exact pair 4/5B: exact commutativity (a + b == b + a for finite operands) */
    case_init_default(&a, FPU_CAT_METAMORPHIC, seed);
    a.flags |= FPU_CASE_METAMORPHIC;
    a.meta_pair_kind = 4;
    f64_to_ext80(13.375, a.init_st[0]);
    f64_to_ext80(-4.625, a.init_st[1]);
    xmm_set_f64x2(a.init_xmm[0], 13.375, -4.625);
    xmm_set_f64x2(a.init_xmm[1], -4.625, 13.375);
    case_add_step(&a, FSEQ_OP_X87_FADD, 2, 0); /* faddp -> single sum in ST0 */
    case_add_step(&a, FSEQ_OP_SSE_ADD, 2, 0);  /* addpd -> both lanes equal */

    b = a;
    b.meta_pair_kind = 5;
    f64_to_ext80(-4.625, b.init_st[0]);
    f64_to_ext80(13.375, b.init_st[1]);
    xmm_set_f64x2(b.init_xmm[0], -4.625, 13.375);
    xmm_set_f64x2(b.init_xmm[1], 13.375, -4.625);
    b.step_count = 0;
    case_add_step(&b, FSEQ_OP_X87_FADD, 2, 0);
    case_add_step(&b, FSEQ_OP_SSE_ADD, 2, 0);
    cv_push(v, &a);
    cv_push(v, &b);
}

/* ============================================================================
 * 2.H: Directed x87 Stack Underflow & Overflow Regression Suite (Strict HW)
 *   Covers masked (CW.IM=1) and unmasked (CW.IM=0) #IS across loads, stores,
 *   arithmetic, unary, compares, FXCH, FLD ST(i) UF-over-OF precedence,
 *   MMX-without-EMMS -> push overflow, MMX -> EMMS -> underflow, post-overflow
 *   C1 clearing, FNCLEX recovery, and #PF-before-#IS atomicity.
 * ============================================================================ */

static void gen_x87_stack_fault_suite(CaseVec *v, uint64_t seed)
{
    FPUSeqCase c;

    /* 1. Stack overflow at depth=8 across all pushing opcodes (masked CW=0x037F) */
    static const struct { uint8_t op; uint8_t a; } push_ops[] = {
        { FSEQ_OP_X87_STACK,      9 }, /* fld1 */
        { FSEQ_OP_X87_STACK,     10 }, /* fldz */
        { FSEQ_OP_X87_STACK,      2 }, /* fld st(0) */
        { FSEQ_OP_X87_STACK,      3 }, /* fld st(1) */
        { FSEQ_OP_X87_MEM_LD,     0 }, /* fld m32 */
        { FSEQ_OP_X87_MEM_LD,     1 }, /* fld m64 */
        { FSEQ_OP_X87_MEM_LD,     2 }, /* fld m80 */
        { FSEQ_OP_X87_MEM_LD,     3 }, /* fild m16 */
        { FSEQ_OP_X87_MEM_LD,     4 }, /* fild m32 */
        { FSEQ_OP_X87_MEM_LD,     5 }, /* fild m64 */
        { FSEQ_OP_SSE_X87_BRIDGE, 2 }, /* xmm0 -> f32 -> fld */
        { FSEQ_OP_SSE_X87_BRIDGE, 3 }, /* xmm0 -> f64 -> fld */
    };
    for (size_t i = 0; i < sizeof(push_ops) / sizeof(push_ops[0]); i++) {
        case_init_default(&c, FPU_CAT_MIX_STACK_ARITH, seed);
        c.flags |= FPU_CASE_STACK_STRICT;
        c.init_x87_depth = 8;
        case_add_step(&c, push_ops[i].op, push_ops[i].a, 0);
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
        cv_push(v, &c);
    }

    /* 2. Unmasked stack overflow (CW=0x037E): preserves TOP & all 8 slots, raises #MF on FWAIT */
    for (size_t i = 0; i < 6; i++) {
        case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed);
        c.flags |= FPU_CASE_STACK_STRICT | FPU_CASE_ISOLATE_HOST;
        c.init_x87_depth = 8;
        c.init_x87_cw = 0x037Eu; /* IM unmasked */
        c.expected_fault = FPU_FAULT_MF;
        case_add_step(&c, push_ops[i].op, push_ops[i].a, 0);
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
        case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
        cv_push(v, &c);
    }

    /* 3. MMX-without-EMMS -> x87 push => immediate stack overflow (masked & unmasked) */
    for (int um = 0; um < 2; um++) {
        case_init_default(&c, FPU_CAT_MIX_MMX_EMMS_X87, seed);
        c.flags |= FPU_CASE_STACK_STRICT;
        c.init_x87_depth = 2;
        if (um) {
            c.flags |= FPU_CASE_ISOLATE_HOST;
            c.init_x87_cw = 0x037Eu;
            c.expected_fault = FPU_FAULT_MF;
        }
        case_add_step(&c, FSEQ_OP_MMX_ALU, 0, 0);    /* paddd mm0, mm1 -> TOP=0, all valid */
        case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0);  /* fld1 without EMMS -> overflow! */
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
        if (um) case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
        cv_push(v, &c);

        case_init_default(&c, FPU_CAT_MIX_MMX_EMMS_X87, seed);
        c.flags |= FPU_CASE_STACK_STRICT;
        c.init_x87_depth = 0;
        if (um) {
            c.flags |= FPU_CASE_ISOLATE_HOST;
            c.init_x87_cw = 0x037Eu;
            c.expected_fault = FPU_FAULT_MF;
        }
        case_add_step(&c, FSEQ_OP_MMX_ALU, 6, 0);    /* movq mm1, [mem] -> TOP=0, all valid */
        case_add_step(&c, FSEQ_OP_X87_MEM_LD, 1, 0); /* fld m64 without EMMS -> overflow! */
        if (um) case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
        cv_push(v, &c);
    }

    /* 4. MMX -> EMMS -> x87 op => immediate stack underflow (masked & unmasked) */
    static const struct { uint8_t op; uint8_t a; } emms_uf_ops[] = {
        { FSEQ_OP_X87_FADD,   0 }, /* fadd st0, st1 */
        { FSEQ_OP_X87_MEM_ST, 3 }, /* fstp m64 */
        { FSEQ_OP_X87_CMP_BR, 2 }, /* fcomip st0, st1 */
        { FSEQ_OP_X87_UNARY,  0 }, /* fsqrt */
    };
    for (size_t i = 0; i < sizeof(emms_uf_ops) / sizeof(emms_uf_ops[0]); i++) {
        for (int um = 0; um < 2; um++) {
            case_init_default(&c, FPU_CAT_MIX_MMX_EMMS_X87, seed);
            c.flags |= FPU_CASE_STACK_STRICT;
            c.init_x87_depth = 4;
            if (um) {
                c.flags |= FPU_CASE_ISOLATE_HOST;
                c.init_x87_cw = 0x037Eu;
                c.expected_fault = FPU_FAULT_MF;
            }
            case_add_step(&c, FSEQ_OP_MMX_ALU, 0, 0);
            case_add_step(&c, FSEQ_OP_EMMS, 0, 0);
            case_add_step(&c, emms_uf_ops[i].op, emms_uf_ops[i].a, 0);
            case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
            if (um) case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
            cv_push(v, &c);
        }
    }

    /* 5. Stack underflow at depth=0 and depth=1 across all x87 instruction families (masked) */
    static const struct { uint8_t op; uint8_t a; uint8_t depth; } uf_ops[] = {
        { FSEQ_OP_X87_FADD,       0, 0 }, { FSEQ_OP_X87_FADD,       0, 1 },
        { FSEQ_OP_X87_FADD,       1, 1 }, { FSEQ_OP_X87_FADD,       2, 1 },
        { FSEQ_OP_X87_FADD,       3, 0 }, { FSEQ_OP_X87_FADD,       4, 0 },
        { FSEQ_OP_X87_FSUB,       2, 1 }, { FSEQ_OP_X87_FSUB,       5, 1 },
        { FSEQ_OP_X87_FMUL,       2, 1 }, { FSEQ_OP_X87_FMUL,       3, 0 },
        { FSEQ_OP_X87_FDIV,       2, 1 }, { FSEQ_OP_X87_FDIV,       5, 1 },
        { FSEQ_OP_X87_UNARY,      0, 0 }, /* fsqrt */
        { FSEQ_OP_X87_UNARY,      1, 0 }, /* fchs */
        { FSEQ_OP_X87_UNARY,      2, 0 }, /* fabs */
        { FSEQ_OP_X87_UNARY,      3, 0 }, /* frndint */
        { FSEQ_OP_X87_UNARY,      4, 1 }, /* fscale (ST1 empty) */
        { FSEQ_OP_X87_UNARY,      5, 1 }, /* fprem  (ST1 empty) */
        { FSEQ_OP_X87_STACK,      0, 1 }, /* fxch st1 (ST1 empty) */
        { FSEQ_OP_X87_STACK,      1, 1 }, /* fxch st2 (ST2 empty) */
        { FSEQ_OP_X87_STACK,      2, 0 }, /* fld st0 (ST0 empty) */
        { FSEQ_OP_X87_STACK,      3, 1 }, /* fld st1 (ST1 empty) */
        { FSEQ_OP_X87_STACK,      4, 0 }, /* fst st1 (ST0 empty) */
        { FSEQ_OP_X87_STACK,      5, 0 }, /* fstp st0 (ST0 empty) */
        { FSEQ_OP_X87_MEM_ST,     0, 0 }, /* fst m32 */
        { FSEQ_OP_X87_MEM_ST,     1, 0 }, /* fstp m32 */
        { FSEQ_OP_X87_MEM_ST,     2, 0 }, /* fst m64 */
        { FSEQ_OP_X87_MEM_ST,     3, 0 }, /* fstp m64 */
        { FSEQ_OP_X87_MEM_ST,     4, 0 }, /* fstp m80 */
        { FSEQ_OP_X87_MEM_ST,     5, 0 }, /* fist m16 */
        { FSEQ_OP_X87_MEM_ST,     6, 0 }, /* fistp m16 */
        { FSEQ_OP_X87_MEM_ST,     7, 0 }, /* fist m32 */
        { FSEQ_OP_X87_MEM_ST,     8, 0 }, /* fistp m32 */
        { FSEQ_OP_X87_MEM_ST,     9, 0 }, /* fistp m64 */
        { FSEQ_OP_X87_CMP_BR,     0, 1 }, /* fcomi st1 */
        { FSEQ_OP_X87_CMP_BR,     1, 1 }, /* fucomi st1 */
        { FSEQ_OP_X87_CMP_BR,     2, 1 }, /* fcomip st1 */
        { FSEQ_OP_X87_CMP_BR,     3, 1 }, /* fucomip st1 */
        { FSEQ_OP_X87_CMP_BR,     4, 1 }, /* fcom st1 */
        { FSEQ_OP_X87_CMP_BR,     5, 0 }, /* ftst */
        { FSEQ_OP_SSE_X87_BRIDGE, 0, 0 }, /* x87->f32->xmm0 */
        { FSEQ_OP_SSE_X87_BRIDGE, 1, 0 }, /* x87->f64->xmm0 */
    };
    for (size_t i = 0; i < sizeof(uf_ops) / sizeof(uf_ops[0]); i++) {
        case_init_default(&c, FPU_CAT_MIX_STACK_ARITH, seed);
        c.flags |= FPU_CASE_STACK_STRICT;
        c.init_x87_depth = uf_ops[i].depth;
        case_add_step(&c, uf_ops[i].op, uf_ops[i].a, 0);
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
        cv_push(v, &c);
    }

    /* 6. Unmasked stack underflow (CW=0x037E): preserves dest, memory, and TOP (no pop!) */
    static const struct { uint8_t op; uint8_t a; uint8_t depth; } um_uf_ops[] = {
        { FSEQ_OP_X87_FADD,   2, 1 }, /* faddp (no pop on unmasked #IS) */
        { FSEQ_OP_X87_STACK,  0, 1 }, /* fxch st1 (preserves ST0) */
        { FSEQ_OP_X87_STACK,  5, 0 }, /* fstp st0 (no pop) */
        { FSEQ_OP_X87_MEM_ST, 1, 0 }, /* fstp m32 (no mem write, no pop) */
        { FSEQ_OP_X87_MEM_ST, 3, 0 }, /* fstp m64 (no mem write, no pop) */
        { FSEQ_OP_X87_MEM_ST, 4, 0 }, /* fstp m80 (no mem write, no pop) */
        { FSEQ_OP_X87_MEM_ST, 8, 0 }, /* fistp m32 (no mem write, no pop) */
        { FSEQ_OP_X87_MEM_ST, 9, 0 }, /* fistp m64 (no mem write, no pop) */
        { FSEQ_OP_X87_CMP_BR, 2, 1 }, /* fcomip (unordered EFLAGS, no pop) */
        { FSEQ_OP_X87_CMP_BR, 3, 1 }, /* fucomip (unordered EFLAGS, no pop) */
    };
    for (size_t i = 0; i < sizeof(um_uf_ops) / sizeof(um_uf_ops[0]); i++) {
        case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed);
        c.flags |= FPU_CASE_STACK_STRICT | FPU_CASE_ISOLATE_HOST;
        c.init_x87_depth = um_uf_ops[i].depth;
        c.init_x87_cw = 0x037Eu;
        c.expected_fault = FPU_FAULT_MF;
        case_add_step(&c, um_uf_ops[i].op, um_uf_ops[i].a, 0);
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
        case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
        cv_push(v, &c);
    }

    /* 7. FLD ST(1) precedence: dest (top-1)&7 occupied AND source ST(1) empty -> UF (C1=0) wins over OF (C1=1) */
    for (int um = 0; um < 2; um++) {
        case_init_default(&c, FPU_CAT_MIX_STACK_ARITH, seed);
        c.flags |= FPU_CASE_STACK_STRICT;
        c.init_x87_depth = 8;
        if (um) {
            c.flags |= FPU_CASE_ISOLATE_HOST;
            c.init_x87_cw = 0x037Eu;
            c.expected_fault = FPU_FAULT_MF;
        }
        /* Free ST(0), then FDECSTP so old ST(0) becomes ST(1) (empty) while (top-1)&7 is occupied */
        case_add_step(&c, FSEQ_OP_X87_STACK, 6, 0); /* ffree st0 */
        case_add_step(&c, FSEQ_OP_X87_STACK, 8, 0); /* fdecstp -> ST(1) is empty, (top-1)&7 is valid */
        case_add_step(&c, FSEQ_OP_X87_STACK, 3, 0); /* fld st(1) -> underflow (C1=0), NOT overflow! */
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
        if (um) case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
        cv_push(v, &c);
    }

    /* 8. Overflow sets C1=1, then valid non-rounding ops MUST clear C1=0 while SF remains sticky=1 */
    static const struct { uint8_t op; uint8_t a; } c1_clear_ops[] = {
        { FSEQ_OP_X87_UNARY, 1 }, /* fchs */
        { FSEQ_OP_X87_UNARY, 2 }, /* fabs */
        { FSEQ_OP_X87_STACK, 0 }, /* fxch st1 */
        { FSEQ_OP_X87_STACK, 6 }, /* ffree st0 */
        { FSEQ_OP_X87_STACK, 7 }, /* fincstp */
        { FSEQ_OP_X87_STACK, 8 }, /* fdecstp */
    };
    for (size_t i = 0; i < sizeof(c1_clear_ops) / sizeof(c1_clear_ops[0]); i++) {
        case_init_default(&c, FPU_CAT_MIX_STACK_ARITH, seed);
        c.flags |= FPU_CASE_STACK_STRICT;
        c.init_x87_depth = 8;
        case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0); /* fld1 -> overflow (SF=1, C1=1) */
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);  /* sw_mid has SF=1, C1=1 */
        case_add_step(&c, c1_clear_ops[i].op, c1_clear_ops[i].a, 0); /* clears C1=0 */
        cv_push(v, &c);
    }

    /* 8b. Overflow sets C1=1, then valid FCOMI/FUCOMI MUST preserve C1=1 */
    for (uint8_t ca = 0; ca < 2; ca++) {
        case_init_default(&c, FPU_CAT_MIX_STACK_ARITH, seed);
        c.flags |= FPU_CASE_STACK_STRICT;
        c.init_x87_depth = 8;
        case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0); /* fld1 -> overflow (SF=1, C1=1) */
        case_add_step(&c, FSEQ_OP_X87_CMP_BR, ca, 0); /* fcomi/fucomi preserves C1=1 */
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
        cv_push(v, &c);
    }

    /* 9. Unmasked #IS cleared by FNCLEX -> subsequent FWAIT & arithmetic succeed without #MF */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed);
    c.flags |= FPU_CASE_STACK_STRICT;
    c.init_x87_depth = 8;
    c.init_x87_cw = 0x037Eu;
    case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0); /* unmasked overflow (no trap yet) */
    case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);  /* sw_mid has IE|SF|C1|ES */
    case_add_step(&c, FSEQ_OP_FNCLEX, 0, 0);    /* clear pending #IS */
    case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);     /* must NOT fault */
    case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0);
    cv_push(v, &c);

    /* 10. Memory #PF precedence over masked stack underflow on FSTP m64 [RO page] */
    case_init_default(&c, FPU_CAT_MEM_BOUNDARY, seed);
    c.flags |= FPU_CASE_STACK_STRICT | FPU_CASE_ISOLATE_HOST;
    c.init_x87_depth = 0;
    c.mem_mode = FPU_MEM_PAGE3_RO;
    c.mem_offset = 0x3000u;
    c.expected_fault = FPU_FAULT_PF_RO_WRITE;
    c.expected_cr2_off = 0x3000u;
    c.expected_pf_write = 1;
    c.expected_pf_present = 1;
    case_add_step(&c, FSEQ_OP_X87_MEM_ST, 3, 0); /* fstp qword [RO] on empty stack -> #PF, SW.SF stays 0! */
    cv_push(v, &c);
}

/* ============================================================================
 * 3. Deterministic Seeded Randomized Sequence Generator
 * ============================================================================ */

static double pick_rand_f64(bool boundary_mode)
{
    static const double normals[] = {
        0.0, -0.0, 1.0, -1.0, 0.5, -0.5, 2.0, -2.0, 3.0, -3.0,
        0.25, 0.125, 1.5, -2.25, 7.125, 100.5, -42.75, 1.0 / 3.0,
        1.0 / 7.0, 1.0 / 10.0, 3.141592653589793, 2.718281828459045
    };
    static const double boundaries[] = {
        0.0, -0.0, 1.0, -1.0, 1e-308, -1e-308, 5e-324, -5e-324,
        1e307, -1e307, 1.7976931348623157e308, -1.7976931348623157e308,
        1e-38, 1e38, 32767.5, -32768.5, 2147483647.5, -2147483648.5,
        0.5, -0.5, 1.5, -1.5, 2.5, -2.5, INFINITY, -INFINITY, NAN
    };
    if (boundary_mode && (rng_u32() & 1u)) {
        return boundaries[rng_range((uint32_t)(sizeof(boundaries) / sizeof(boundaries[0])))];
    }
    return normals[rng_range((uint32_t)(sizeof(normals) / sizeof(normals[0])))];
}

static float pick_rand_f32(bool boundary_mode)
{
    static const float normals[] = {
        0.0f, -0.0f, 1.0f, -1.0f, 0.5f, 2.5f, -3.25f, 1.0f / 3.0f,
        1.0f / 7.0f, 16.75f, -128.125f, 1024.5f
    };
    static const float boundaries[] = {
        0.0f, -0.0f, 1e-38f, -1e-38f, 1.4e-45f, -1.4e-45f,
        3.4028234e38f, -3.4028234e38f, 16777215.0f, 16777216.0f,
        2.5f, -2.5f, INFINITY, -INFINITY, NAN
    };
    if (boundary_mode && (rng_u32() & 1u)) {
        return boundaries[rng_range((uint32_t)(sizeof(boundaries) / sizeof(boundaries[0])))];
    }
    return normals[rng_range((uint32_t)(sizeof(normals) / sizeof(normals[0])))];
}

static void gen_pr24_x87_arch_suite(CaseVec *v, uint64_t seed)
{
    FPUSeqCase c;

    /* 1. FRNDINT under PC=24 (0x007F) and PC=53 (0x027F) across all 4 RCs on >2^53 & denorm */
    static const uint16_t pc_cws[8] = {
        0x007Fu, 0x047Fu, 0x087Fu, 0x0C7Fu,
        0x027Fu, 0x067Fu, 0x0A7Fu, 0x0E7Fu
    };
    for (int i = 0; i < 8; i++) {
        case_init_default(&c, FPU_CAT_MIX_PC_SWITCH, seed + (uint64_t)i);
        c.init_x87_cw = pc_cws[i];
        c.init_x87_depth = 2;
        ext80_set_raw(c.init_st[0], 0x8000000000000070ULL, 0x4036u);
        f64_to_ext80(1.25, c.init_st[1]);
        case_add_step(&c, FSEQ_OP_X87_UNARY, 3, 0); /* frndint */
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
        case_add_step(&c, FSEQ_OP_X87_UNARY, 5, 0); /* fprem */
        cv_push(v, &c);
    }

    /* 2. FRNDINT on 80-bit subnormal (must set DE + exact rounded int under all RCs/PCs) */
    for (int i = 0; i < 4; i++) {
        case_init_default(&c, FPU_CAT_MIX_PC_SWITCH, seed + 100u + (uint64_t)i);
        c.init_x87_cw = pc_cws[i];
        c.init_x87_depth = 1;
        ext80_set_raw(c.init_st[0], 0x0000000000000001ULL, 0x0000u); /* +min subnormal */
        case_add_step(&c, FSEQ_OP_X87_UNARY, 3, 0); /* frndint */
        cv_push(v, &c);
    }

    /* 3. FPREM under PC=24/53 with exact 64-bit quotient & subnormal operand */
    for (int i = 0; i < 4; i++) {
        case_init_default(&c, FPU_CAT_MIX_PC_SWITCH, seed + 200u + (uint64_t)i);
        c.init_x87_cw = (i < 2) ? 0x007Fu : 0x027Fu;
        c.init_x87_depth = 2;
        if ((i & 1) == 0) {
            ext80_set_raw(c.init_st[0], 0x8000000000000005ULL, 0x403Eu);
            f64_to_ext80(3.0, c.init_st[1]);
        } else {
            ext80_set_raw(c.init_st[0], 0x0000000000000007ULL, 0x0000u);
            ext80_set_raw(c.init_st[1], 0x0000000000000003ULL, 0x0000u);
        }
        case_add_step(&c, FSEQ_OP_X87_UNARY, 5, 0); /* fprem */
        cv_push(v, &c);
    }

    /* 4. FSCALE 2-NaN tie-break (formerly fpuverify GAP-013) */
    static const struct { uint64_t s0; uint16_t e0; uint64_t s1; uint16_t e1; } fscale_nans[5] = {
        { 0xC000000000000001ULL, 0x7FFFu, 0xC000000000000001ULL, 0xFFFFu },
        { 0xC000000000000001ULL, 0xFFFFu, 0xC000000000000001ULL, 0x7FFFu },
        { 0xC000000000000010ULL, 0x7FFFu, 0xC000000000000002ULL, 0x7FFFu },
        { 0xC000000000000002ULL, 0x7FFFu, 0xC000000000000010ULL, 0x7FFFu },
        { 0x8000000000000005ULL, 0x7FFFu, 0xC000000000000001ULL, 0x7FFFu },
    };
    for (int i = 0; i < 5; i++) {
        case_init_default(&c, FPU_CAT_MIX_FAST_SOFT, seed + 300u + (uint64_t)i);
        c.init_x87_depth = 2;
        ext80_set_raw(c.init_st[0], fscale_nans[i].s0, fscale_nans[i].e0);
        ext80_set_raw(c.init_st[1], fscale_nans[i].s1, fscale_nans[i].e1);
        case_add_step(&c, FSEQ_OP_X87_UNARY, 4, 0); /* fscale */
        cv_push(v, &c);
    }

    /* 5. Unmasked x87 #MF destination & stack preservation (formerly fpuverify GAP-007) */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 400u);
    c.init_x87_cw = 0x037Bu; /* ZM=0 */
    c.init_x87_depth = 2;
    c.expected_fault = FPU_FAULT_MF;
    f64_to_ext80(0.0, c.init_st[0]);
    f64_to_ext80(7.5, c.init_st[1]);
    case_add_step(&c, FSEQ_OP_X87_FDIV, 2, 0); /* fdivp st1, st0 */
    case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
    cv_push(v, &c);

    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 401u);
    c.init_x87_cw = 0x037Eu; /* IM=0 */
    c.init_x87_depth = 2;
    c.expected_fault = FPU_FAULT_MF;
    ext80_set_raw(c.init_st[0], 0x8000000000000000ULL, 0x7FFFu);
    ext80_set_raw(c.init_st[1], 0x8000000000000000ULL, 0xFFFFu);
    case_add_step(&c, FSEQ_OP_X87_FADD, 2, 0); /* faddp st1, st0 */
    case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
    cv_push(v, &c);

    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 402u);
    c.init_x87_cw = 0x0377u; /* OM=0 */
    c.init_x87_depth = 1;
    c.expected_fault = FPU_FAULT_MF;
    ext80_set_raw(c.init_st[0], 0x8000000000000000ULL, 0x5000u);
    case_add_step(&c, FSEQ_OP_X87_MEM_ST, 1, 0); /* fstp dword [mem] */
    case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
    cv_push(v, &c);

    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 403u);
    c.init_x87_cw = 0x036Fu; /* UM=0 */
    c.init_x87_depth = 1;
    c.expected_fault = FPU_FAULT_MF;
    ext80_set_raw(c.init_st[0], 0x8000000000000000ULL, 0x3F7Du); /* 2^-130 exact subnormal */
    case_add_step(&c, FSEQ_OP_X87_MEM_ST, 1, 0); /* fstp dword [mem] */
    case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
    cv_push(v, &c);

    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 404u);
    c.init_x87_cw = 0x037Eu; /* IM=0 */
    c.init_x87_depth = 2;
    c.expected_fault = FPU_FAULT_MF;
    ext80_set_raw(c.init_st[0], 0x8000000000000001ULL, 0x7FFFu); /* SNaN */
    f64_to_ext80(1.0, c.init_st[1]);
    case_add_step(&c, FSEQ_OP_X87_CMP_BR, 2, 0); /* fcomip */
    case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
    cv_push(v, &c);

    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 405u);
    c.init_x87_cw = 0x037Eu; /* IM=0 */
    c.init_x87_depth = 1;
    c.expected_fault = FPU_FAULT_MF;
    f64_to_ext80(-1.0, c.init_st[0]);
    case_add_step(&c, FSEQ_OP_X87_UNARY, 0, 0); /* fsqrt */
    case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
    cv_push(v, &c);

    case_init_default(&c, FPU_CAT_MIX_FAST_SOFT, seed + 406u);
    c.init_x87_cw = 0x037Fu;
    c.init_x87_depth = 1;
    f64_to_ext80(-1.0, c.init_st[0]);
    case_add_step(&c, FSEQ_OP_X87_UNARY, 0, 0); /* fsqrt */
    cv_push(v, &c);

    /* 6. Unmasked #O / #U catastrophic FSCALE rebiasing */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 500u);
    c.init_x87_cw = 0x0377u; /* OM=0 */
    c.init_x87_depth = 2;
    c.expected_fault = FPU_FAULT_MF;
    f64_to_ext80(1.5, c.init_st[0]);
    f64_to_ext80(100000.0, c.init_st[1]);
    case_add_step(&c, FSEQ_OP_X87_UNARY, 4, 0); /* fscale */
    case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
    cv_push(v, &c);

    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 501u);
    c.init_x87_cw = 0x036Fu; /* UM=0 */
    c.init_x87_depth = 2;
    c.expected_fault = FPU_FAULT_MF;
    f64_to_ext80(1.5, c.init_st[0]);
    f64_to_ext80(-100000.0, c.init_st[1]);
    case_add_step(&c, FSEQ_OP_X87_UNARY, 4, 0); /* fscale */
    case_add_step(&c, FSEQ_OP_FWAIT, 0, 0);
    cv_push(v, &c);

    /* 7. Subnormal m32/m64 + QNaN in ST0: DE must NOT be raised when ST0 is QNaN */
    case_init_default(&c, FPU_CAT_MIX_LD_ARITH_ST, seed + 600u);
    c.init_x87_cw = 0x037Fu;
    c.init_x87_depth = 1;
    ext80_set_raw(c.init_st[0], 0xC000000000000123ULL, 0x7FFFu); /* QNaN */
    c.mem_f32 = 0x00000001u;
    c.mem_f64 = 0x0000000000000001ULL;
    case_add_step(&c, FSEQ_OP_X87_FADD, 4, 0); /* fadd dword [mem] */
    case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
    case_add_step(&c, FSEQ_OP_X87_FMUL, 3, 0); /* fmul qword [mem] */
    cv_push(v, &c);

    /* 8. FNSTENV roundtrip under unmasked CW */
    case_init_default(&c, FPU_CAT_MIX_ENV_ARITH, seed + 700u);
    c.init_x87_cw = 0x0370u;
    c.init_x87_depth = 2;
    f64_to_ext80(1.5, c.init_st[0]);
    f64_to_ext80(2.25, c.init_st[1]);
    case_add_step(&c, FSEQ_OP_X87_ENV_RT, 0, 0);
    case_add_step(&c, FSEQ_OP_X87_FADD, 0, 0);
    cv_push(v, &c);
}

/* ============================================================================
 * PR #25 Directed SSE/SSE2 Architectural Correctness Regression Suite
 *   Covers: SSE-GAP-001 (reserved MXCSR #GP), SSE-GAP-002 (unmasked #XM across
 *   arithmetic, packed pre-comp vs post-comp precedence, OM/UM rebias/FTZ,
 *   conversions, compares, MMX/x87 transitions, non-trapping sticky flags),
 *   SSE-GAP-003 (2-NaN first-operand propagation + XMM->x87/cross-width),
 *   and SSE-GAP-004 (DAZ=1 MIN/MAX + store).
 *   Appended after random cases in --gen-cases to preserve historical case_ids.
 * ============================================================================ */
static void gen_pr25_sse_arch_suite(CaseVec *v, uint64_t seed)
{
    FPUSeqCase c;

    /* A. SSE-GAP-001: Reserved-bit LDMXCSR -> #GP(0) preserving XMM, MXCSR, and x87 */
    static const uint32_t res_mxcsr[4] = {
        0x00011F80u, 0x00010000u, 0x80001F80u, 0xFFFF1F80u
    };
    for (int i = 0; i < 4; i++) {
        case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 0x250000u + (uint64_t)i);
        c.flags |= FPU_CASE_ISOLATE_HOST;
        c.init_mxcsr = 0x00001F80u;
        c.alt_mxcsr  = res_mxcsr[i];
        c.init_x87_depth = 2;
        f64_to_ext80(3.5, c.init_st[0]);
        f64_to_ext80(-1.25, c.init_st[1]);
        xmm_set_f32x4(c.init_xmm[0], 1.0f, 2.0f, 3.0f, 4.0f);
        xmm_set_f32x4(c.init_xmm[1], 3.0f, 7.0f, 11.0f, 13.0f);
        c.expected_fault = FPU_FAULT_GP;
        if (i == 0) {
            /* Set sticky PE via divps, snapshot mid, then fault on reserved LDMXCSR */
            case_add_step(&c, FSEQ_OP_SSE_DIV_SQRT, 0, 0); /* divps xmm0, xmm1 */
            case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
        }
        case_add_step(&c, FSEQ_OP_LDMXCSR_ALT, 0, 0); /* ldmxcsr alt_mxcsr -> #GP */
        cv_push(v, &c);
    }

    /* B1. SSE-GAP-002: Unmasked #XM across DIVPS, ADDPS (DE vs PE precedence), MULPS (OM, UM+FTZ) */
    /* B1a: DIVPS ZM=0 -> #XM, preserves XMM0 and x87 */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 0x250100u);
    c.flags |= FPU_CASE_ISOLATE_HOST;
    c.init_mxcsr = 0x00001D80u; /* ZM=0 */
    c.init_x87_depth = 2;
    f64_to_ext80(2.25, c.init_st[0]);
    f64_to_ext80(-8.5, c.init_st[1]);
    xmm_set_f32x4(c.init_xmm[0], 1.0f, 2.0f, 3.0f, 4.0f);
    xmm_set_f32x4(c.init_xmm[1], 2.0f, 0.0f, 4.0f, 5.0f);
    c.expected_fault = FPU_FAULT_XM;
    case_add_step(&c, FSEQ_OP_SSE_DIV_SQRT, 0, 0); /* divps xmm0, xmm1 */
    cv_push(v, &c);

    /* B1b: ADDPS packed pre-comp (DE) vs post-comp (PE) precedence: DM=0, PM=0 -> DE only! */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 0x250101u);
    c.flags |= FPU_CASE_ISOLATE_HOST;
    c.init_mxcsr = 0x00000E80u; /* DM=0, PM=0 */
    xmm_set_u32x4(c.init_xmm[0], 0x3F800000u, 0x00000001u, 0x40000000u, 0x40400000u);
    xmm_set_u32x4(c.init_xmm[1], 0x34000000u, 0x3F800000u, 0x3F800000u, 0x3F800000u);
    c.expected_fault = FPU_FAULT_XM;
    case_add_step(&c, FSEQ_OP_SSE_ADD, 0, 0); /* addps xmm0, xmm1 -> lane0 PE, lane1 DE */
    cv_push(v, &c);

    /* B1c: MULPS OM=0 overflow -> #XM with OE, dest preserved */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 0x250102u);
    c.flags |= FPU_CASE_ISOLATE_HOST;
    c.init_mxcsr = 0x00001B80u; /* OM=0 */
    xmm_set_u32x4(c.init_xmm[0], 0x7F000000u, 0x3F800000u, 0x40000000u, 0x40400000u);
    xmm_set_u32x4(c.init_xmm[1], 0x40000000u, 0x3F800000u, 0x3F800000u, 0x3F800000u);
    c.expected_fault = FPU_FAULT_XM;
    case_add_step(&c, FSEQ_OP_SSE_MUL, 0, 0); /* mulps xmm0, xmm1 */
    cv_push(v, &c);

    /* B1d: MULPS UM=0 + FTZ=1 (0x9780): unmasked UM=0 MUST override FTZ and raise #XM! */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 0x250103u);
    c.flags |= FPU_CASE_ISOLATE_HOST;
    c.init_mxcsr = 0x00009780u; /* FTZ=1, UM=0 */
    xmm_set_u32x4(c.init_xmm[0], 0x00800000u, 0x3F800000u, 0x40000000u, 0x40400000u);
    xmm_set_u32x4(c.init_xmm[1], 0x3F000000u, 0x3F800000u, 0x3F800000u, 0x3F800000u);
    c.expected_fault = FPU_FAULT_XM;
    case_add_step(&c, FSEQ_OP_SSE_MUL, 0, 0); /* mulps xmm0, xmm1 */
    cv_push(v, &c);

    /* B2. SSE-GAP-002: CVTSD2SS severe overflow/underflow exact vs inexact (rebias significand) */
    static const struct { uint32_t mxcsr; uint64_t val; } cvtsd2ss_cases[4] = {
        { 0x00001B80u, 0x5F30000000000000ULL }, /* OM=0, 2^500 exact -> OE only */
        { 0x00001B80u, 0x5F30000000000001ULL }, /* OM=0, (1+2^-52)*2^500 -> OE|PE */
        { 0x00001780u, 0x20B0000000000000ULL }, /* UM=0, 2^-500 exact -> UE only */
        { 0x00001780u, 0x20B0000000000001ULL }, /* UM=0, (1+2^-52)*2^-500 -> UE|PE */
    };
    for (int i = 0; i < 4; i++) {
        case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 0x250200u + (uint64_t)i);
        c.flags |= FPU_CASE_ISOLATE_HOST;
        c.init_mxcsr = cvtsd2ss_cases[i].mxcsr;
        xmm_set_u64x2(c.init_xmm[4], cvtsd2ss_cases[i].val, 0x3FF0000000000000ULL);
        xmm_set_u32x4(c.init_xmm[5], 0xDEADBEEFu, 0x11223344u, 0x55667788u, 0x99AABBCCu);
        c.expected_fault = FPU_FAULT_XM;
        case_add_step(&c, FSEQ_OP_SSE_CVT_FP, 3, 0); /* cvtsd2ss xmm5, xmm4 */
        cv_push(v, &c);
    }

    /* B3. SSE-GAP-002: COMISS / UCOMISD #XM preserves EFLAGS; CVTSS2SI / CVTPS2DQ preserve GPR/XMM */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 0x250300u);
    c.flags |= FPU_CASE_ISOLATE_HOST;
    c.init_mxcsr = 0x00001F00u; /* IM=0 */
    xmm_set_u32x4(c.init_xmm[0], 0x7F800001u, 0x3F800000u, 0x40000000u, 0x40400000u); /* sNaN */
    xmm_set_f32x4(c.init_xmm[1], 1.0f, 2.0f, 3.0f, 4.0f);
    c.expected_fault = FPU_FAULT_XM;
    case_add_step(&c, FSEQ_OP_SSE_MINMAX_CMP, 4, 0); /* comiss xmm0, xmm1 */
    cv_push(v, &c);

    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 0x250301u);
    c.flags |= FPU_CASE_ISOLATE_HOST;
    c.init_mxcsr = 0x00001F00u; /* IM=0 */
    xmm_set_u64x2(c.init_xmm[0], 0x7FF0000000000001ULL, 0x3FF0000000000000ULL); /* sNaN */
    xmm_set_f64x2(c.init_xmm[1], 1.0, 2.0);
    c.expected_fault = FPU_FAULT_XM;
    case_add_step(&c, FSEQ_OP_SSE_MINMAX_CMP, 7, 0); /* ucomisd xmm0, xmm1 */
    cv_push(v, &c);

    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 0x250302u);
    c.flags |= FPU_CASE_ISOLATE_HOST;
    c.init_mxcsr = 0x00001F00u; /* IM=0 */
    xmm_set_u32x4(c.init_xmm[0], 0x7FC00001u, 0x3F800000u, 0x40000000u, 0x40400000u); /* qNaN */
    c.expected_fault = FPU_FAULT_XM;
    case_add_step(&c, FSEQ_OP_SSE_CVT_GPR, 0, 0); /* cvtss2si eax, xmm0 */
    cv_push(v, &c);

    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 0x250303u);
    c.flags |= FPU_CASE_ISOLATE_HOST;
    c.init_mxcsr = 0x00001F00u; /* IM=0 */
    xmm_set_u32x4(c.init_xmm[0], 0x3F800000u, 0x7FC00001u, 0x40000000u, 0x40400000u);
    xmm_set_u32x4(c.init_xmm[2], 0xCAFEBABEu, 0x12345678u, 0x9ABCDEF0u, 0x0F1E2D3Cu);
    c.expected_fault = FPU_FAULT_XM;
    case_add_step(&c, FSEQ_OP_SSE_CVT_FP, 5, 0); /* cvtps2dq xmm2, xmm0 */
    cv_push(v, &c);

    /* B4. SSE-GAP-002 + MMX/x87 transition: CVTPS2PI / CVTPD2PI #XM must enter MMX (TOP=0, FTW=0xFF)
     * while preserving MM0 payload! */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 0x250400u);
    c.flags |= FPU_CASE_ISOLATE_HOST;
    c.init_mxcsr = 0x00001F00u; /* IM=0 */
    c.init_x87_depth = 2;
    f64_to_ext80(1.5, c.init_st[0]);
    f64_to_ext80(-2.5, c.init_st[1]);
    xmm_set_u32x4(c.init_xmm[0], 0x7FC00001u, 0x3F800000u, 0x40000000u, 0x40400000u);
    c.expected_fault = FPU_FAULT_XM;
    case_add_step(&c, FSEQ_OP_MMX_XMM_CVT, 1, 0); /* cvtps2pi mm0, xmm0 */
    cv_push(v, &c);

    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 0x250401u);
    c.flags |= FPU_CASE_ISOLATE_HOST;
    c.init_mxcsr = 0x00001F00u; /* IM=0 */
    c.init_x87_depth = 2;
    f64_to_ext80(3.25, c.init_st[0]);
    f64_to_ext80(4.75, c.init_st[1]);
    xmm_set_u64x2(c.init_xmm[1], 0x7FF8000000000001ULL, 0x3FF0000000000000ULL);
    c.expected_fault = FPU_FAULT_XM;
    case_add_step(&c, FSEQ_OP_MMX_XMM_CVT, 4, 0); /* cvtpd2pi mm0, xmm1 */
    cv_push(v, &c);

    /* B5. Non-trapping control: pre-existing sticky PE with PM=0 on exact ADDPS must NOT trap */
    case_init_default(&c, FPU_CAT_EXCP_RECOVERY, seed + 0x250500u);
    c.init_mxcsr = 0x00000FA0u; /* PM=0, PE=1 already set */
    xmm_set_f32x4(c.init_xmm[0], 1.0f, 2.0f, 3.0f, 4.0f);
    xmm_set_f32x4(c.init_xmm[1], 5.0f, 6.0f, 7.0f, 8.0f);
    c.expected_fault = FPU_FAULT_NONE;
    case_add_step(&c, FSEQ_OP_SSE_ADD, 0, 0); /* addps xmm0, xmm1 (exact) */
    cv_push(v, &c);

    /* C. SSE-GAP-003: 2-NaN first-operand selection across PS/PD + XMM->x87 bridge & reinterp */
    for (int op = 0; op < 4; op++) {
        case_init_default(&c, FPU_CAT_MIX_SSE_X87_CVT, seed + 0x250600u + (uint64_t)op);
        c.init_mxcsr = 0x00001F80u;
        c.init_x87_depth = 1;
        f64_to_ext80(1.0, c.init_st[0]);
        /* dst has smaller payload than src: SSE MUST pick dst, x87 would pick src */
        xmm_set_u32x4(c.init_xmm[0], 0x7FC00001u, 0xFFC00002u, 0x7F800003u, 0x7FC00004u);
        xmm_set_u32x4(c.init_xmm[1], 0x7FC000FFu, 0x7FC000EEu, 0x7FC000DDu, 0x7F8000CCu);
        if (op == 0) case_add_step(&c, FSEQ_OP_SSE_ADD, 0, 0);      /* addps */
        else if (op == 1) case_add_step(&c, FSEQ_OP_SSE_SUB, 0, 0); /* subps */
        else if (op == 2) case_add_step(&c, FSEQ_OP_SSE_MUL, 0, 0); /* mulps */
        else case_add_step(&c, FSEQ_OP_SSE_DIV_SQRT, 0, 0);         /* divps */
        case_add_step(&c, FSEQ_OP_SSE_X87_BRIDGE, 2, 0);            /* xmm0->f32->x87 */
        case_add_step(&c, FSEQ_OP_SSE_MEM_ST, 0, 0);                /* movaps store */
        cv_push(v, &c);
    }
    for (int op = 0; op < 4; op++) {
        case_init_default(&c, FPU_CAT_MIX_SSE_X87_CVT, seed + 0x250610u + (uint64_t)op);
        c.init_mxcsr = 0x00001F80u;
        c.init_x87_depth = 1;
        f64_to_ext80(1.0, c.init_st[0]);
        xmm_set_u64x2(c.init_xmm[0], 0x7FF8000000000001ULL, 0x7FF0000000000003ULL);
        xmm_set_u64x2(c.init_xmm[1], 0x7FF80000000000FFULL, 0x7FF80000000000EEULL);
        if (op == 0) case_add_step(&c, FSEQ_OP_SSE_ADD, 2, 0);      /* addpd */
        else if (op == 1) case_add_step(&c, FSEQ_OP_SSE_SUB, 2, 0); /* subpd */
        else if (op == 2) case_add_step(&c, FSEQ_OP_SSE_MUL, 2, 0); /* mulpd */
        else case_add_step(&c, FSEQ_OP_SSE_DIV_SQRT, 2, 0);         /* divpd */
        case_add_step(&c, FSEQ_OP_SSE_X87_BRIDGE, 3, 0);            /* xmm0->f64->x87 */
        case_add_step(&c, FSEQ_OP_SSE_MEM_ST, 0, 0);                /* movaps store */
        cv_push(v, &c);
    }

    /* D. SSE-GAP-004: DAZ=1 MINPS/MAXPS/MINPD/MAXPD with subnormals vs +-0.0 + store */
    for (int mm = 0; mm < 4; mm++) {
        case_init_default(&c, FPU_CAT_MIX_SSE_MXCSR, seed + 0x250700u + (uint64_t)mm);
        c.init_mxcsr = 0x00001FC0u; /* DAZ=1 */
        if (mm < 2) {
            xmm_set_u32x4(c.init_xmm[0], 0x00000001u, 0x80000001u, 0x00000000u, 0x80000000u);
            xmm_set_u32x4(c.init_xmm[1], 0x80000000u, 0x00000000u, 0x00000001u, 0x80000001u);
        } else {
            xmm_set_u64x2(c.init_xmm[0], 0x0000000000000001ULL, 0x8000000000000001ULL);
            xmm_set_u64x2(c.init_xmm[1], 0x8000000000000000ULL, 0x0000000000000000ULL);
        }
        case_add_step(&c, FSEQ_OP_SSE_MINMAX_CMP, (uint8_t)mm, 0);
        case_add_step(&c, FSEQ_OP_SSE_MEM_ST, 0, 0);
        cv_push(v, &c);
    }
}

/* PR #28 directed precision suite (appended after gen_pr25_sse_arch_suite to preserve case_ids 0..50149):
 *   A. GAP-001: SW.C1 round-up set/clear across hx87 fast-path, SoftFloat, FST/FISTP, SNAP_MID + SSE2
 *   B. GAP-005: 80-bit FSIN/FCOS under PC=24/53/64, 66-bit pi reduction (2^62-38912), C2=1 (2^63) + SSE2 */
static void gen_pr28_precision_suite(CaseVec *v, uint64_t seed)
{
    FPUSeqCase c;
    static const uint16_t pc_cws[3] = { 0x007Fu, 0x027Fu, 0x037Fu }; /* PC=24, 53, 64 (RN) */
    static const uint16_t rc_cws[4] = { 0x037Fu, 0x077Fu, 0x0B7Fu, 0x0F7Fu }; /* RN, RD, RU, RZ */

    /* A. GAP-001: C1 round-up on fast-path FDIV/FADD/FMUL + SNAP_MID + SSE2 + exact clear */
    for (int ri = 0; ri < 4; ri++) {
        case_init_default(&c, FPU_CAT_MIX_RC_SWITCH, seed + 0x280100u + (uint64_t)ri);
        c.init_x87_depth = 3;
        c.init_x87_cw = rc_cws[ri];
        f64_to_ext80(1.0, c.init_st[0]);
        f64_to_ext80(3.0, c.init_st[1]);
        f64_to_ext80(2.0, c.init_st[2]);
        case_add_step(&c, FSEQ_OP_X87_FDIV, 0, 0);     /* 1/3 -> C1 depends on RC (hx87 fast path) */
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);     /* verify mid SW.C1 */
        case_add_step(&c, FSEQ_OP_SSE_ADD, 2, 0);      /* SSE2 must preserve x87 SW.C1 */
        case_add_step(&c, FSEQ_OP_X87_MEM_ST, 0, 0);   /* fst m64 (hx87 fast path C1) */
        cv_push(v, &c);

        /* Set C1=1 then clear via exact op + verify */
        case_init_default(&c, FPU_CAT_MIX_ARITH_FIST, seed + 0x280200u + (uint64_t)ri);
        c.init_x87_depth = 3;
        c.init_x87_cw = rc_cws[ri];
        f64_to_ext80(1.5, c.init_st[0]);
        f64_to_ext80(2.5, c.init_st[1]);
        f64_to_ext80(1.0, c.init_st[2]);
        case_add_step(&c, FSEQ_OP_X87_MEM_ST, 7, 0);   /* fistp m32 of 1.5 (C1 depends on RC) */
        case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
        case_add_step(&c, FSEQ_OP_SSE_MUL, 0, 0);
        case_add_step(&c, FSEQ_OP_X87_UNARY, 3, 0);    /* frndint(2.5) */
        cv_push(v, &c);
    }

    /* B. GAP-005: 80-bit FSIN/FCOS across PC=24/53/64 on 80-bit distinguishing input + SSE2 */
    for (int op = 6; op <= 7; op++) {
        for (int pi = 0; pi < 3; pi++) {
            case_init_default(&c, FPU_CAT_MIX_PC_SWITCH, seed + 0x280300u + (uint64_t)(op * 8 + pi));
            c.init_x87_depth = 2;
            c.init_x87_cw = pc_cws[pi];
            ext80_set_raw(c.init_st[0], 0x8000000000000100ULL, 0x3FFFu); /* 1.0 + 2^-55 */
            f64_to_ext80(1.5, c.init_st[1]);
            case_add_step(&c, FSEQ_OP_X87_UNARY, (uint8_t)op, 0); /* fsin or fcos */
            case_add_step(&c, FSEQ_OP_SSE_ADD, 2, 0);
            cv_push(v, &c);
        }

        /* Large 66-bit pi argument reduction (2^62 - 38912) */
        case_init_default(&c, FPU_CAT_MIX_FAST_SOFT, seed + 0x280400u + (uint64_t)op);
        c.init_x87_depth = 2;
        c.init_x87_cw = 0x037Fu;
        ext80_set_raw(c.init_st[0], 0xFFFFFFFFFFFD6000ULL, 0x403Du); /* 2^62 - 38912 */
        f64_to_ext80(2.0, c.init_st[1]);
        case_add_step(&c, FSEQ_OP_X87_UNARY, (uint8_t)op, 0);
        case_add_step(&c, FSEQ_OP_SSE_MUL, 2, 0);
        cv_push(v, &c);

        /* Out-of-range |x| = 2^63 -> C2=1, C1=0, ST0 unchanged */
        case_init_default(&c, FPU_CAT_MIX_FAST_SOFT, seed + 0x280500u + (uint64_t)op);
        c.init_x87_depth = 2;
        c.init_x87_cw = 0x037Fu;
        ext80_set_raw(c.init_st[0], 0x8000000000000000ULL, 0x403Eu); /* +2^63 */
        f64_to_ext80(2.0, c.init_st[1]);
        case_add_step(&c, FSEQ_OP_X87_UNARY, (uint8_t)op, 0);
        case_add_step(&c, FSEQ_OP_SSE_ADD, 0, 0);
        cv_push(v, &c);

        /* Exact ±0.0 -> PE=0, C2=0, C1=0 */
        case_init_default(&c, FPU_CAT_MIX_FAST_SOFT, seed + 0x280600u + (uint64_t)op);
        c.init_x87_depth = 2;
        c.init_x87_cw = 0x037Fu;
        ext80_set_raw(c.init_st[0], 0x0000000000000000ULL, 0x8000u); /* -0.0 */
        f64_to_ext80(2.0, c.init_st[1]);
        case_add_step(&c, FSEQ_OP_X87_UNARY, (uint8_t)op, 0);
        case_add_step(&c, FSEQ_OP_SSE_ADD, 0, 0);
        cv_push(v, &c);
    }
}

/* Session 205 directed + randomized JOTR/MMX/xmm_cache suite (appended after gen_pr28_precision_suite):
 *   1. Exact 4-byte Page 1->2 guard-edge proof for PUNPCKL{BW,WD,DQ} m32:
 *      - 0x1FFC MUST succeed with 0 fault (reads bytes 0x1FFC..0x1FFF only)
 *      - 0x1FFD MUST #PF at CR2=0x2000 (crosses into guard Page 2)
 *   2. Expanded MMX ALU matrix (pmulhw/pmulhuw/pmaddwd/packuswb/pshufw/psraw/psrad/pmovmskb)
 *   3. JOTR hot-profile mixed FLDCW + x87 trig (fsin/fcos/fsincos/fptan) + MMX + EMMS + 8-reg xmm_cache bursts
 *   4. 400 extra cross-unit randomized sequences exercising all new opcodes & subops. */
static void gen_session205_jotr_and_mmx_suite(CaseVec *v, uint64_t seed)
{
    FPUSeqCase c;

    /* 1. Exact 4-byte Page 1->2 guard-edge proof for PUNPCKL{BW,WD,DQ} m32 (a=17,18,19) */
    for (uint8_t a = 17; a <= 19; a++) {
        /* 0x1FFC: last 4 bytes of writable Page 1 -> MUST NOT fault! */
        case_init_default(&c, FPU_CAT_MEM_BOUNDARY, seed + 0x205000u + a);
        c.flags = FPU_CASE_DIRECTED | FPU_CASE_CHECK_CANARIES;
        c.mem_mode = FPU_MEM_PAGE12_CROSS;
        c.mem_offset = 0x1FFCu;
        case_add_step(&c, FSEQ_OP_MMX_ALU, 6, 0);
        case_add_step(&c, FSEQ_OP_MMX_ALU, a, 0);
        case_add_step(&c, FSEQ_OP_MMX_ALU, 12, 0);
        case_add_step(&c, FSEQ_OP_EMMS, 0, 0);
        cv_push(v, &c);

        /* 0x1FFD: crosses 1 byte into unmapped Page 2 -> MUST #PF at CR2=0x2000! */
        case_init_default(&c, FPU_CAT_MEM_BOUNDARY, seed + 0x205010u + a);
        c.flags = FPU_CASE_DIRECTED | FPU_CASE_CHECK_CANARIES;
        c.mem_mode = FPU_MEM_PAGE12_CROSS;
        c.mem_offset = 0x1FFDu;
        c.expected_fault = FPU_FAULT_PF_NP_READ;
        c.expected_cr2_off = 0x2000u;
        case_add_step(&c, FSEQ_OP_MMX_ALU, 6, 0);
        case_add_step(&c, FSEQ_OP_MMX_ALU, a, 0);
        cv_push(v, &c);
    }

    /* 2. Expanded MMX ALU matrix + 8-reg xmm_cache eviction bursts */
    for (uint8_t a = 12; a <= 21; a++) {
        for (uint8_t ssi = 8; ssi <= 11; ssi++) {
            case_init_default(&c, FPU_CAT_MIX_MMX_EMMS_X87, seed + 0x205100u + (uint64_t)a * 16u + ssi);
            c.flags = FPU_CASE_DIRECTED | FPU_CASE_CHECK_CANARIES;
            c.mem_mode = FPU_MEM_PAGE0_ALIGNED;
            c.mem_offset = 0x0040u;
            case_add_step(&c, FSEQ_OP_SSE_SHUF_INT, ssi, 0);
            case_add_step(&c, FSEQ_OP_MMX_ALU, 7, 0);
            case_add_step(&c, FSEQ_OP_MMX_ALU, a, 0);
            case_add_step(&c, FSEQ_OP_MMX_XMM_CVT, (uint8_t)(a & 7u), 0);
            case_add_step(&c, FSEQ_OP_SSE_SHUF_INT, (uint8_t)(8u + ((ssi + 1u) & 3u)), 0);
            case_add_step(&c, FSEQ_OP_EMMS, 0, 0);
            case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0);
            case_add_step(&c, FSEQ_OP_X87_FADD, 3, 0);
            cv_push(v, &c);
        }
    }

    /* 3. JOTR hot-profile mixed FLDCW + trig (fsin/fcos/fsincos/fptan) + MMX + EMMS + 8-reg xmm_cache */
    static const double jotr_angles[8] = {
        0.0, 0.25, -0.5, 0.7853981633974483, 1.5, -2.25, 3.0, 6.0
    };
    static const uint16_t jotr_cws[4] = { 0x037Fu, 0x0F7Fu, 0x027Fu, 0x077Fu };
    for (uint8_t trig = 0; trig < 4; trig++) {
        for (uint8_t ai = 0; ai < 8; ai++) {
            case_init_default(&c, FPU_CAT_MIX_FAST_SOFT, seed + 0x205200u + (uint64_t)trig * 16u + ai);
            c.flags = FPU_CASE_DIRECTED | FPU_CASE_CHECK_CANARIES;
            c.init_x87_depth = 3;
            c.init_x87_cw = jotr_cws[ai & 3u];
            c.alt_x87_cw  = jotr_cws[(ai + 1u) & 3u];
            f64_to_ext80(jotr_angles[ai], c.init_st[0]);
            f64_to_ext80(1.25, c.init_st[1]);
            f64_to_ext80(-0.75, c.init_st[2]);
            case_add_step(&c, FSEQ_OP_SSE_SHUF_INT, (uint8_t)(8u + (trig & 3u)), 0);
            case_add_step(&c, FSEQ_OP_FLDCW_ALT, 0, 0);
            case_add_step(&c, FSEQ_OP_X87_TRIG, trig, 0);
            if (trig == 2u || trig == 3u) {
                /* fsincos / fptan push 1 value -> combine ST0 & ST1 then store f32 */
                case_add_step(&c, FSEQ_OP_X87_FADD, 2, 0);
            }
            case_add_step(&c, FSEQ_OP_X87_MEM_ST, 1, 0); /* fstp m32 */
            case_add_step(&c, FSEQ_OP_FLDCW_ALT, 1, 0);
            case_add_step(&c, FSEQ_OP_SSE_MUL, (uint8_t)(ai & 7u), 0);
            case_add_step(&c, FSEQ_OP_MMX_ALU, (uint8_t)(12u + (ai % 10u)), 0);
            case_add_step(&c, FSEQ_OP_EMMS, 0, 0);
            case_add_step(&c, FSEQ_OP_SSE_SHUF_INT, (uint8_t)(8u + ((trig + 2u) & 3u)), 0);
            cv_push(v, &c);
        }
    }

    /* 4. 400 extra deterministic cross-unit randomized sequences exercising new MMX/SSE/trig ops */
    uint64_t rstate = seed ^ 0x5332303546505551ULL;
    for (uint32_t i = 0; i < 400u; i++) {
        uint64_t cs = sm64_next(&rstate);
        case_init_default(&c, FPU_CAT_RANDOM_SEQ, cs);
        c.flags = FPU_CASE_RANDOM | FPU_CASE_CHECK_CANARIES;
        c.init_x87_depth = (uint8_t)(2u + (sm64_next(&rstate) % 4u));
        c.init_x87_cw = jotr_cws[sm64_next(&rstate) & 3u];
        c.alt_x87_cw  = jotr_cws[sm64_next(&rstate) & 3u];
        c.mem_mode = FPU_MEM_PAGE0_ALIGNED;
        c.mem_offset = (uint16_t)(0x0040u + ((sm64_next(&rstate) & 3u) * 16u));
        f64_to_ext80(jotr_angles[sm64_next(&rstate) & 7u], c.init_st[0]);
        bool in_mmx = false;
        uint32_t nsteps = 8u + (uint32_t)(sm64_next(&rstate) % 10u);
        for (uint32_t s = 0; s < nsteps && c.step_count + 3u < FPU_MAX_STEPS; s++) {
            uint32_t b = (uint32_t)(sm64_next(&rstate) % 100u);
            if (in_mmx) {
                if (b < 45u) {
                    case_add_step(&c, FSEQ_OP_MMX_ALU, (uint8_t)(12u + (sm64_next(&rstate) % 10u)), 0);
                } else if (b < 75u) {
                    case_add_step(&c, FSEQ_OP_SSE_SHUF_INT, (uint8_t)(8u + (sm64_next(&rstate) & 3u)), 0);
                } else {
                    case_add_step(&c, FSEQ_OP_EMMS, 0, 0);
                    case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0);
                    case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0);
                    in_mmx = false;
                }
            } else {
                if (b < 25u) {
                    case_add_step(&c, FSEQ_OP_SSE_SHUF_INT, (uint8_t)(8u + (sm64_next(&rstate) & 3u)), 0);
                } else if (b < 45u) {
                    case_add_step(&c, FSEQ_OP_FLDCW_ALT, (uint8_t)(sm64_next(&rstate) & 1u), 0);
                    case_add_step(&c, FSEQ_OP_X87_FADD, (uint8_t)(sm64_next(&rstate) % 5u), 0);
                } else if (b < 60u) {
                    uint8_t tr = (uint8_t)(sm64_next(&rstate) & 1u); /* fsin/fcos */
                    case_add_step(&c, FSEQ_OP_X87_TRIG, tr, 0);
                } else if (b < 80u) {
                    case_add_step(&c, FSEQ_OP_MMX_ALU, (uint8_t)(12u + (sm64_next(&rstate) % 10u)), 0);
                    in_mmx = true;
                } else {
                    case_add_step(&c, (uint8_t)(FSEQ_OP_SSE_ADD + (sm64_next(&rstate) % 3u)),
                                  (uint8_t)(sm64_next(&rstate) & 7u), 0);
                }
            }
        }
        cv_push(v, &c);
    }
}

static void gen_random_sequences(CaseVec *v, uint32_t count, uint64_t seed)
{
    static const uint16_t masked_cws[12] = {
        0x037F, 0x077F, 0x0B7F, 0x0F7F,
        0x027F, 0x067F, 0x0A7F, 0x0E7F,
        0x007F, 0x047F, 0x087F, 0x0C7F
    };
    static const uint32_t masked_mx[12] = {
        0x1F80, 0x3F80, 0x5F80, 0x7F80,
        0x9F80, 0x1FC0, 0x9FC0, 0xBF80,
        0xDF80, 0xFF80, 0x3FC0, 0x5FC0
    };

    g_rng_state = seed ^ 0x5A17C0DE21ULL;
    for (uint32_t i = 0; i < count; i++) {
        FPUSeqCase c;
        bool boundary = (i % 10u) >= 7u; /* 70% normal fast-path-heavy, 30% boundary/exceptional */
        uint64_t cseed = sm64_next(&g_rng_state);
        case_init_default(&c, FPU_CAT_RANDOM_SEQ, cseed);
        c.flags = FPU_CASE_RANDOM | FPU_CASE_CHECK_CANARIES;

        c.init_x87_depth = (uint8_t)(2u + rng_range(6u)); /* 2..7 */
        c.init_x87_cw    = masked_cws[rng_range(12u)];
        c.alt_x87_cw     = masked_cws[rng_range(12u)];
        c.init_mxcsr     = masked_mx[rng_range(12u)];
        c.alt_mxcsr      = masked_mx[rng_range(12u)];
        c.int32_val      = (int32_t)rng_u32();
        c.mem_f64        = f64_to_u64(pick_rand_f64(boundary));
        c.mem_f32        = f32_to_u32(pick_rand_f32(boundary));
        c.mem_i16        = (uint16_t)rng_u32();

        /* Valid RW memory offsets: aligned Page 0, unaligned Page 0, or valid Page 0->1 crossing */
        uint32_t mm = rng_range(10u);
        if (mm < 6u) {
            c.mem_mode = FPU_MEM_PAGE0_ALIGNED;
            c.mem_offset = 0x0040u;
        } else if (mm < 8u) {
            c.mem_mode = FPU_MEM_PAGE0_UNALIGNED;
            c.mem_offset = (uint16_t)(0x0041u + rng_range(7u));
        } else {
            c.mem_mode = FPU_MEM_PAGE01_CROSS;
            c.mem_offset = (uint16_t)(0x0FF8u + rng_range(5u));
        }

        for (int r = 0; r < 8; r++) {
            f64_to_ext80(pick_rand_f64(boundary), c.init_st[r]);
            if (r & 1) {
                xmm_set_f64x2(c.init_xmm[r], pick_rand_f64(boundary), pick_rand_f64(boundary));
            } else {
                xmm_set_f32x4(c.init_xmm[r], pick_rand_f32(boundary), pick_rand_f32(boundary),
                              pick_rand_f32(boundary), pick_rand_f32(boundary));
            }
        }
        xmm_set_f32x4(c.mem_128, pick_rand_f32(boundary), pick_rand_f32(boundary),
                      pick_rand_f32(boundary), pick_rand_f32(boundary));

        uint32_t nsteps = 8u + rng_range(17u); /* 8..24 steps */
        bool in_mmx = false;
        for (uint32_t s = 0; s < nsteps; s++) {
            uint32_t bucket = rng_range(100u);
            if (in_mmx) {
                /* Keep MMX/x87 architectural discipline: execute MMX/SSE or cleanly EMMS before x87 */
                if (bucket < 70u) {
                    case_add_step(&c, FSEQ_OP_EMMS, 0, 0);
                    case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0);
                    case_add_step(&c, FSEQ_OP_X87_STACK, 9, 0);
                    in_mmx = false;
                } else if (bucket < 85u) {
                    case_add_step(&c, FSEQ_OP_MMX_ALU, (uint8_t)rng_range(4u), 0);
                } else {
                    uint8_t op = (uint8_t)(FSEQ_OP_SSE_ADD + rng_range(4u));
                    case_add_step(&c, op, (uint8_t)rng_range(8u), 0);
                }
                if (c.step_count >= FPU_MAX_STEPS) break;
                continue;
            }
            if (bucket < 24u) {
                /* Fast-path x87 binary arith */
                uint8_t op = (uint8_t)(FSEQ_OP_X87_FADD + rng_range(4u));
                uint8_t a  = (uint8_t)rng_range(5u);
                if (a == 2 && (rng_u32() & 1u)) a = 0; /* keep stack depth healthy */
                case_add_step(&c, op, a, 0);
            } else if (bucket < 48u) {
                /* Fast-path SSE/SSE2 arith */
                uint8_t op = (uint8_t)(FSEQ_OP_SSE_ADD + rng_range(4u));
                uint8_t a  = (uint8_t)rng_range(8u);
                case_add_step(&c, op, a, 0);
            } else if (bucket < 56u) {
                /* x87 unary (avoid FSIN/FCOS in random unless boundary to keep exact Stage 1 tight) */
                uint8_t a = (uint8_t)rng_range(boundary ? 6u : 5u);
                case_add_step(&c, FSEQ_OP_X87_UNARY, a, 0);
            } else if (bucket < 64u) {
                /* CW / MXCSR transitions (masked presets 0..11 ONLY so random never faults unexpectedly) */
                if (rng_u32() & 1u) {
                    case_add_step(&c, FSEQ_OP_FLDCW_ALT, 2, (uint8_t)rng_range(12u));
                } else {
                    case_add_step(&c, FSEQ_OP_LDMXCSR_ALT, 2, (uint8_t)rng_range(12u));
                }
            } else if (bucket < 72u) {
                /* SSE conversions / shuffles / minmax / cmp (avoid DAZ+minmax known gap in random) */
                uint32_t k = rng_range(3u);
                if (k == 0) {
                    case_add_step(&c, FSEQ_OP_SSE_CVT_FP, (uint8_t)rng_range(10u), 0);
                } else if (k == 1) {
                    case_add_step(&c, FSEQ_OP_SSE_CVT_GPR, (uint8_t)rng_range(6u), 0);
                } else {
                    case_add_step(&c, FSEQ_OP_SSE_SHUF_INT, (uint8_t)rng_range(8u), 0);
                }
            } else if (bucket < 79u) {
                /* x87 compare -> branch trace */
                case_add_step(&c, FSEQ_OP_X87_CMP_BR, (uint8_t)rng_range(6u), (uint8_t)(rng_u32() & 1u));
            } else if (bucket < 86u) {
                /* Valid RW memory load/store (always unaligned-safe for unaligned/crossing modes!) */
                bool aligned = (c.mem_mode == FPU_MEM_PAGE0_ALIGNED);
                if (rng_u32() & 1u) {
                    if (rng_u32() & 1u) {
                        case_add_step(&c, FSEQ_OP_X87_MEM_LD, (uint8_t)rng_range(6u), 0);
                    } else {
                        case_add_step(&c, FSEQ_OP_X87_MEM_ST, (uint8_t)rng_range(10u), 0);
                    }
                } else {
                    static const uint8_t safe_sse[5] = { 1, 3, 5, 6, 7 };
                    uint8_t a = aligned ? (uint8_t)rng_range(8u) : safe_sse[rng_range(5u)];
                    case_add_step(&c, (rng_u32() & 1u) ? FSEQ_OP_SSE_MEM_LD : FSEQ_OP_SSE_MEM_ST, a, 0);
                }
            } else if (bucket < 91u) {
                /* x87 <-> SSE bridge or stack manipulation */
                if (rng_u32() & 1u) {
                    case_add_step(&c, FSEQ_OP_SSE_X87_BRIDGE, (uint8_t)rng_range(4u), 0);
                } else {
                    case_add_step(&c, FSEQ_OP_X87_STACK, (uint8_t)rng_range(12u), 0);
                }
            } else if (bucket < 95u) {
                /* MMX ALU / MMX-XMM convert */
                case_add_step(&c, FSEQ_OP_MMX_ALU, 6, 0);
                case_add_step(&c, FSEQ_OP_MMX_ALU, (uint8_t)rng_range(4u), 0);
                in_mmx = true;
            } else {
                /* Mid-sequence snapshot or ENV round-trip */
                if (rng_u32() & 1u) {
                    case_add_step(&c, FSEQ_OP_SNAP_MID, 0, 0);
                } else {
                    case_add_step(&c, FSEQ_OP_X87_ENV_RT, (uint8_t)rng_range(3u), 0);
                }
            }
            if (c.step_count >= FPU_MAX_STEPS) break;
        }
        cv_push(v, &c);
    }
}

/* ============================================================================
 * Binary File I/O Helpers
 * ============================================================================ */

static void write_case_file(const char *path, const CaseVec *v, uint64_t seed)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "error: cannot write %s: %s\n", path, strerror(errno));
        exit(1);
    }
    FPUCaseFileHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, FPUV_CASE_MAGIC, 8);
    hdr.count = v->count;
    hdr.seed = seed;
    if (fwrite(&hdr, sizeof(hdr), 1, f) != 1 ||
        (v->count > 0 && fwrite(v->items, sizeof(FPUSeqCase), v->count, f) != v->count)) {
        fprintf(stderr, "error: failed writing %s\n", path);
        fclose(f);
        exit(1);
    }
    fclose(f);
}

static FPUSeqCase *read_case_file(const char *path, uint32_t *out_count, uint64_t *out_seed)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "error: cannot read %s: %s\n", path, strerror(errno));
        exit(1);
    }
    FPUCaseFileHeader hdr;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1 || memcmp(hdr.magic, FPUV_CASE_MAGIC, 8) != 0) {
        fprintf(stderr, "error: invalid case header in %s\n", path);
        fclose(f);
        exit(1);
    }
    FPUSeqCase *arr = (FPUSeqCase *)calloc(hdr.count ? hdr.count : 1u, sizeof(FPUSeqCase));
    if (!arr) { fprintf(stderr, "error: OOM\n"); exit(1); }
    if (hdr.count > 0 && fread(arr, sizeof(FPUSeqCase), hdr.count, f) != hdr.count) {
        fprintf(stderr, "error: truncated case file %s\n", path);
        fclose(f);
        exit(1);
    }
    fclose(f);
    *out_count = hdr.count;
    if (out_seed) *out_seed = hdr.seed;
    return arr;
}

static void write_result_file(const char *path, const FPUSeqResult *res, uint32_t count)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "error: cannot write %s: %s\n", path, strerror(errno));
        exit(1);
    }
    FPUResultFileHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, FPUV_RES_MAGIC, 8);
    hdr.count = count;
    if (fwrite(&hdr, sizeof(hdr), 1, f) != 1 ||
        (count > 0 && fwrite(res, sizeof(FPUSeqResult), count, f) != count) ||
        fwrite(FPUV_END_MAGIC, 8, 1, f) != 1) {
        fprintf(stderr, "error: failed writing results to %s\n", path);
        fclose(f);
        exit(1);
    }
    fclose(f);
}

static FPUSeqResult *read_result_file(const char *path, uint32_t *out_count)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "error: cannot read %s: %s\n", path, strerror(errno));
        exit(1);
    }
    /* Scan forward for FPURES01 header (QEMU isa-debugcon captures SeaBIOS banner first) */
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); exit(1); }
    long fsize = ftell(f);
    if (fsize < (long)sizeof(FPUResultFileHeader)) {
        fprintf(stderr, "error: result file too small: %s\n", path);
        fclose(f);
        exit(1);
    }
    rewind(f);
    long scan_max = (fsize < 131072L) ? fsize : 131072L;
    uint8_t *scan_buf = (uint8_t *)malloc((size_t)scan_max);
    if (!scan_buf) { fprintf(stderr, "error: OOM\n"); fclose(f); exit(1); }
    size_t scan_rd = fread(scan_buf, 1, (size_t)scan_max, f);
    long found_off = -1;
    for (size_t k = 0; k + 8 <= scan_rd; k++) {
        if (memcmp(scan_buf + k, FPUV_RES_MAGIC, 8) == 0) {
            found_off = (long)k;
            break;
        }
    }
    free(scan_buf);
    if (found_off < 0 || fseek(f, found_off, SEEK_SET) != 0) {
        fprintf(stderr, "error: FPURES01 magic not found in %s\n", path);
        fclose(f);
        exit(1);
    }
    FPUResultFileHeader hdr;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1 || memcmp(hdr.magic, FPUV_RES_MAGIC, 8) != 0) {
        fprintf(stderr, "error: invalid result header in %s\n", path);
        fclose(f);
        exit(1);
    }
    FPUSeqResult *arr = (FPUSeqResult *)calloc(hdr.count ? hdr.count : 1u, sizeof(FPUSeqResult));
    if (!arr) { fprintf(stderr, "error: OOM\n"); exit(1); }
    if (hdr.count > 0 && fread(arr, sizeof(FPUSeqResult), hdr.count, f) != hdr.count) {
        fprintf(stderr, "error: truncated result file %s\n", path);
        fclose(f);
        exit(1);
    }
    char endm[8];
    if (fread(endm, 8, 1, f) != 1 || memcmp(endm, FPUV_END_MAGIC, 8) != 0) {
        fprintf(stderr, "error: missing end sentinel FPUEND01 in %s\n", path);
        fclose(f);
        exit(1);
    }
    fclose(f);
    *out_count = hdr.count;
    return arr;
}

/* ============================================================================
 * 4-Page Host Arena Allocator & Subprocess-Isolated Native Runner
 *   Page 0 (+0x0000): RW
 *   Page 1 (+0x1000): RW (adjacent for valid crossing)
 *   Page 2 (+0x2000): Guard (PROT_NONE / PAGE_NOACCESS)
 *   Page 3 (+0x3000): Read-Only (PROT_READ / PAGE_READONLY, pre-filled with 0x3C)
 * ============================================================================ */

static FPUTrapAddrs      g_trap_addrs;
static uint8_t          *g_arena_base = NULL;
static FPUActiveFault    g_active_fault;
#if !defined(_WIN32)
static const FPUSeqCase *g_active_case = NULL;
#endif

static uint8_t *alloc_host_arena(void)
{
#if defined(_WIN32)
    uint8_t *p = (uint8_t *)VirtualAlloc(NULL, FPU_ARENA_SIZE,
                                         MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!p) {
        fprintf(stderr, "error: VirtualAlloc failed (%lu)\n", (unsigned long)GetLastError());
        exit(1);
    }
    memset(p + 0x3000, FPU_CANARY_RO_BYTE, FPU_PAGE_SIZE);
    DWORD oldp = 0;
    if (!VirtualProtect(p + 0x2000, FPU_PAGE_SIZE, PAGE_NOACCESS, &oldp) ||
        !VirtualProtect(p + 0x3000, FPU_PAGE_SIZE, PAGE_READONLY, &oldp)) {
        fprintf(stderr, "error: VirtualProtect failed (%lu)\n", (unsigned long)GetLastError());
        exit(1);
    }
    return p;
#else
    void *p = mmap(NULL, FPU_ARENA_SIZE, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        fprintf(stderr, "error: mmap arena failed: %s\n", strerror(errno));
        exit(1);
    }
    uint8_t *b = (uint8_t *)p;
    memset(b + 0x3000, FPU_CANARY_RO_BYTE, FPU_PAGE_SIZE);
    if (mprotect(b + 0x2000, FPU_PAGE_SIZE, PROT_NONE) != 0 ||
        mprotect(b + 0x3000, FPU_PAGE_SIZE, PROT_READ) != 0) {
        fprintf(stderr, "error: mprotect arena failed: %s\n", strerror(errno));
        exit(1);
    }
    return b;
#endif
}

static void free_host_arena(uint8_t *p)
{
    if (!p) return;
#if defined(_WIN32)
    VirtualFree(p, 0, MEM_RELEASE);
#else
    munmap(p, FPU_ARENA_SIZE);
#endif
}

#if defined(_WIN32)

static LONG CALLBACK win_fpu_veh(EXCEPTION_POINTERS *ep)
{
    PEXCEPTION_RECORD er = ep->ExceptionRecord;
    PCONTEXT ctx = ep->ContextRecord;
#if defined(__x86_64__)
    uintptr_t ip = (uintptr_t)ctx->Rip;
#else
    uintptr_t ip = (uintptr_t)ctx->Eip;
#endif
    if (ip < g_trap_addrs.exec_begin || ip >= g_trap_addrs.exec_end) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    DWORD code = er->ExceptionCode;
    g_active_fault.raw_vec_or_sig = (uint32_t)code;
    g_active_fault.raw_err        = 0;
    g_active_fault.raw_addr_off   = 0;

    if (code == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2) {
        ULONG_PTR rw   = er->ExceptionInformation[0]; /* 0=read, 1=write */
        ULONG_PTR addr = er->ExceptionInformation[1];
        g_active_fault.raw_err = (uint32_t)rw;
        if (g_arena_base &&
            addr >= (ULONG_PTR)g_arena_base &&
            addr < (ULONG_PTR)(g_arena_base + FPU_ARENA_SIZE)) {
            uint32_t off = (uint32_t)(addr - (ULONG_PTR)g_arena_base);
            g_active_fault.raw_addr_off = off;
            if (off >= 0x2000u && off < 0x3000u) {
                g_active_fault.fault_class = (rw == 1) ? FPU_FAULT_PF_NP_WRITE : FPU_FAULT_PF_NP_READ;
            } else if (off >= 0x3000u && off < 0x4000u && rw == 1) {
                g_active_fault.fault_class = FPU_FAULT_PF_RO_WRITE;
            } else {
                g_active_fault.fault_class = FPU_FAULT_OTHER_UNEXPECTED;
            }
        } else {
            /* Unaligned 16B MOVAPS/MOVDQA or reserved LDMXCSR -> #GP(13) arrives as AV with addr ~0 */
            g_active_fault.fault_class = FPU_FAULT_GP;
        }
    } else if (code == EXCEPTION_PRIV_INSTRUCTION || code == EXCEPTION_ILLEGAL_INSTRUCTION) {
        g_active_fault.fault_class = FPU_FAULT_GP;
    } else if (code == (DWORD)0xC00002B4u /* STATUS_FLOAT_MULTIPLE_FAULTS */ ||
               code == (DWORD)0xC00002B5u /* STATUS_FLOAT_MULTIPLE_TRAPS */ ||
               code == EXCEPTION_FLT_DIVIDE_BY_ZERO || code == EXCEPTION_FLT_INVALID_OPERATION ||
               code == EXCEPTION_FLT_OVERFLOW || code == EXCEPTION_FLT_UNDERFLOW ||
               code == EXCEPTION_FLT_INEXACT_RESULT || code == EXCEPTION_FLT_DENORMAL_OPERAND ||
               code == EXCEPTION_FLT_STACK_CHECK) {
        /* Distinguish SSE #XM from x87 #MF via faulting thread MXCSR unmasked exception flags */
        uint32_t mx = 0;
#if defined(__x86_64__)
        mx = ctx->MxCsr;
#else
        memcpy(&mx, ctx->ExtendedRegisters + 24, 4);
#endif
        uint32_t unmasked = (~(mx >> 7)) & 0x3Fu;
        g_active_fault.fault_class = ((mx & unmasked) != 0) ? FPU_FAULT_XM : FPU_FAULT_MF;
    } else {
        g_active_fault.fault_class = FPU_FAULT_OTHER_UNEXPECTED;
    }

#if defined(__x86_64__)
    ctx->Rip = (DWORD64)g_trap_addrs.fault_recover;
#else
    ctx->Eip = (DWORD)g_trap_addrs.fault_recover;
#endif
    return EXCEPTION_CONTINUE_EXECUTION;
}

static void exec_hw_single_inproc(const FPUSeqCase *tc, FPUSeqResult *res)
{
    memset(&g_active_fault, 0, sizeof(g_active_fault));
    PVOID h = AddVectoredExceptionHandler(1, win_fpu_veh);
    fpu_hw_exec_seq(tc, res, g_arena_base, &g_active_fault);
    if (h) RemoveVectoredExceptionHandler(h);
    res->env_origin = FPU_ORIGIN_HOST_WINDOWS;
}

static void exec_hw_isolated_subprocess(const char *self_exe, const FPUSeqCase *tc, FPUSeqResult *res)
{
    char tmp_dir[MAX_PATH], in_path[MAX_PATH + 64], out_path[MAX_PATH + 64];
    if (!GetTempPathA(sizeof(tmp_dir), tmp_dir)) {
        snprintf(tmp_dir, sizeof(tmp_dir), ".");
    }
    DWORD pid = GetCurrentProcessId();
    snprintf(in_path, sizeof(in_path), "%sfpu_iso_in_%lu_%u.bin",
             tmp_dir, (unsigned long)pid, tc->case_id);
    snprintf(out_path, sizeof(out_path), "%sfpu_iso_out_%lu_%u.bin",
             tmp_dir, (unsigned long)pid, tc->case_id);

    FILE *fi = fopen(in_path, "wb");
    if (!fi || fwrite(tc, sizeof(*tc), 1, fi) != 1) {
        if (fi) fclose(fi);
        memset(res, 0, sizeof(*res));
        res->case_id = tc->case_id;
        res->category = tc->category;
        res->fault_class = FPU_FAULT_OTHER_UNEXPECTED;
        res->env_origin = FPU_ORIGIN_HOST_WINDOWS;
        return;
    }
    fclose(fi);

    char exe_buf[MAX_PATH];
    const char *exe_path = self_exe;
    if (GetModuleFileNameA(NULL, exe_buf, sizeof(exe_buf)) > 0) {
        exe_path = exe_buf;
    }
    char cmd[MAX_PATH * 4 + 192];
    snprintf(cmd, sizeof(cmd), "\"%s\" --run-hw-isolated-case \"%s\" \"%s\"",
             exe_path, in_path, out_path);

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);

    BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    DWORD exit_code = 1;
    if (ok) {
        WaitForSingleObject(pi.hProcess, 15000);
        GetExitCodeProcess(pi.hProcess, &exit_code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }

    FILE *fo = (ok && exit_code == 0) ? fopen(out_path, "rb") : NULL;
    if (fo && fread(res, sizeof(*res), 1, fo) == 1) {
        fclose(fo);
    } else {
        if (fo) fclose(fo);
        memset(res, 0, sizeof(*res));
        res->case_id = tc->case_id;
        res->category = tc->category;
        res->fault_class = FPU_FAULT_OTHER_UNEXPECTED;
        res->raw_fault_vec_or_sig = (uint32_t)exit_code;
        res->env_origin = FPU_ORIGIN_HOST_WINDOWS;
    }
    DeleteFileA(in_path);
    DeleteFileA(out_path);
}

#else /* POSIX / Linux */

static void posix_fpu_sighandler(int sig, siginfo_t *si, void *uctx)
{
    ucontext_t *uc = (ucontext_t *)uctx;
#if defined(__x86_64__)
    uintptr_t ip     = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    uint32_t  err    = (uint32_t)uc->uc_mcontext.gregs[REG_ERR];
    uint32_t  trapno = (uint32_t)uc->uc_mcontext.gregs[REG_TRAPNO];
#else
    uintptr_t ip     = (uintptr_t)uc->uc_mcontext.gregs[REG_EIP];
    uint32_t  err    = (uint32_t)uc->uc_mcontext.gregs[REG_ERR];
    uint32_t  trapno = (uint32_t)uc->uc_mcontext.gregs[REG_TRAPNO];
#endif

    if (ip < g_trap_addrs.exec_begin || ip >= g_trap_addrs.exec_end) {
        _exit(128 + sig);
    }

    g_active_fault.raw_vec_or_sig = (uint32_t)sig;
    g_active_fault.raw_err        = err;
    g_active_fault.raw_addr_off   = 0;

    if (sig == SIGSEGV) {
        if (trapno == 13u || si->si_code == SI_KERNEL) {
            g_active_fault.fault_class = FPU_FAULT_GP;
        } else if (trapno == 14u || si->si_code == SEGV_ACCERR || si->si_code == SEGV_MAPERR) {
            uintptr_t addr = (uintptr_t)si->si_addr;
            if (g_arena_base &&
                addr >= (uintptr_t)g_arena_base &&
                addr < (uintptr_t)(g_arena_base + FPU_ARENA_SIZE)) {
                uint32_t off = (uint32_t)(addr - (uintptr_t)g_arena_base);
                g_active_fault.raw_addr_off = off;
                bool is_write = false;
                if (trapno == 14u) {
                    is_write = (err & 2u) != 0;
                } else if (g_active_case && g_active_fault.fault_step < g_active_case->step_count) {
                    /* Containerized kernel (e.g. gVisor) omits REG_ERR; infer R/W from faulting op */
                    FPUSeqStep st = g_active_case->steps[g_active_fault.fault_step];
                    is_write = (st.op == FSEQ_OP_X87_MEM_ST || st.op == FSEQ_OP_SSE_MEM_ST ||
                                (st.op == FSEQ_OP_MMX_ALU && (st.a == 5 || st.a == 8 || st.a == 9)));
                }
                if (off >= 0x2000u && off < 0x3000u) {
                    g_active_fault.fault_class = is_write ? FPU_FAULT_PF_NP_WRITE : FPU_FAULT_PF_NP_READ;
                } else if (off >= 0x3000u && off < 0x4000u && is_write) {
                    g_active_fault.fault_class = FPU_FAULT_PF_RO_WRITE;
                } else {
                    g_active_fault.fault_class = FPU_FAULT_OTHER_UNEXPECTED;
                }
            } else {
                g_active_fault.fault_class = FPU_FAULT_OTHER_UNEXPECTED;
            }
        } else {
            g_active_fault.fault_class = FPU_FAULT_OTHER_UNEXPECTED;
        }
    } else if (sig == SIGFPE) {
        if (trapno == 19u) {
            g_active_fault.fault_class = FPU_FAULT_XM;
        } else if (trapno == 16u) {
            g_active_fault.fault_class = FPU_FAULT_MF;
        } else {
            /* Read faulting thread MXCSR from ucontext fpregs (signal entry resets live MXCSR) */
            uint32_t mx = 0;
#if defined(__x86_64__)
            if (uc->uc_mcontext.fpregs) {
                mx = uc->uc_mcontext.fpregs->mxcsr;
            }
#elif defined(__i386__)
            if (uc->uc_mcontext.fpregs) {
                /* Linux i386 UAPI struct _fpstate_32: magic at +110 (0 = FXSR), mxcsr at +136 */
                const uint8_t *fp = (const uint8_t *)uc->uc_mcontext.fpregs;
                uint16_t magic = 0xFFFFu;
                memcpy(&magic, fp + 110, sizeof(magic));
                if (magic == 0) {
                    memcpy(&mx, fp + 136, sizeof(mx));
                }
            }
#endif
            uint32_t unmasked = (~(mx >> 7)) & 0x3Fu;
            g_active_fault.fault_class = ((mx & unmasked) != 0) ? FPU_FAULT_XM : FPU_FAULT_MF;
        }
    } else if (sig == SIGBUS) {
        g_active_fault.fault_class = FPU_FAULT_GP;
    } else {
        g_active_fault.fault_class = FPU_FAULT_OTHER_UNEXPECTED;
    }

#if defined(__x86_64__)
    uc->uc_mcontext.gregs[REG_RIP] = (greg_t)g_trap_addrs.fault_recover;
#else
    uc->uc_mcontext.gregs[REG_EIP] = (greg_t)g_trap_addrs.fault_recover;
#endif
}

static void install_posix_handlers(struct sigaction old_sa[4])
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = posix_fpu_sighandler;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, &old_sa[0]);
    sigaction(SIGFPE,  &sa, &old_sa[1]);
    sigaction(SIGBUS,  &sa, &old_sa[2]);
    sigaction(SIGILL,  &sa, &old_sa[3]);
}

static void restore_posix_handlers(struct sigaction old_sa[4])
{
    sigaction(SIGSEGV, &old_sa[0], NULL);
    sigaction(SIGFPE,  &old_sa[1], NULL);
    sigaction(SIGBUS,  &old_sa[2], NULL);
    sigaction(SIGILL,  &old_sa[3], NULL);
}

static void exec_hw_single_inproc(const FPUSeqCase *tc, FPUSeqResult *res)
{
    struct sigaction old_sa[4];
    memset(&g_active_fault, 0, sizeof(g_active_fault));
    g_active_case = tc;
    install_posix_handlers(old_sa);
    fpu_hw_exec_seq(tc, res, g_arena_base, &g_active_fault);
    restore_posix_handlers(old_sa);
    g_active_case = NULL;
    res->env_origin = FPU_ORIGIN_HOST_LINUX;
}

static void exec_hw_isolated_subprocess(const char *self_exe, const FPUSeqCase *tc, FPUSeqResult *res)
{
    (void)self_exe;
    int pfd[2];
    if (pipe(pfd) != 0) {
        fprintf(stderr, "error: pipe() failed: %s\n", strerror(errno));
        exit(1);
    }
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "error: fork() failed: %s\n", strerror(errno));
        exit(1);
    }
    if (pid == 0) {
        /* Isolated child process: run single potentially-faulting native test */
        close(pfd[0]);
        FPUSeqResult child_res;
        memset(&child_res, 0, sizeof(child_res));
        exec_hw_single_inproc(tc, &child_res);
        ssize_t nw = write(pfd[1], &child_res, sizeof(child_res));
        close(pfd[1]);
        _exit((nw == (ssize_t)sizeof(child_res)) ? 0 : 2);
    }

    close(pfd[1]);
    size_t got = 0;
    uint8_t *dst = (uint8_t *)res;
    while (got < sizeof(*res)) {
        ssize_t n = read(pfd[0], dst + got, sizeof(*res) - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(pfd[0]);

    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 || got != sizeof(*res)) {
        memset(res, 0, sizeof(*res));
        res->case_id = tc->case_id;
        res->category = tc->category;
        res->fault_class = FPU_FAULT_OTHER_UNEXPECTED;
        res->raw_fault_vec_or_sig = WIFSIGNALED(status) ? (uint32_t)WTERMSIG(status)
                                                        : (uint32_t)WEXITSTATUS(status);
        res->env_origin = FPU_ORIGIN_HOST_LINUX;
    }
}

#endif

static void run_hw_corpus(const char *self_exe, const char *cases_path, const char *out_path)
{
    uint32_t n = 0;
    FPUSeqCase *cases = read_case_file(cases_path, &n, NULL);
    FPUSeqResult *results = (FPUSeqResult *)calloc(n ? n : 1u, sizeof(FPUSeqResult));
    if (!results) { fprintf(stderr, "error: OOM\n"); exit(1); }

    fpu_hw_get_trap_addrs(&g_trap_addrs);
    g_arena_base = alloc_host_arena();

    uint32_t isolated_cnt = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (cases[i].flags & FPU_CASE_ISOLATE_HOST) {
            exec_hw_isolated_subprocess(self_exe, &cases[i], &results[i]);
            isolated_cnt++;
        } else {
            exec_hw_single_inproc(&cases[i], &results[i]);
        }
    }

    write_result_file(out_path, results, n);
    printf("RUN_HW_OK total=%u isolated_subprocesses=%u\n", n, isolated_cnt);

    free_host_arena(g_arena_base);
    g_arena_base = NULL;
    free(cases);
    free(results);
}

/* ============================================================================
 * Stage 0: Independent Executor & Capture Self-Validation
 * ============================================================================ */

static int run_verifier_self_test(void);

static int run_self_validation(const char *cases_path, const char *hw_path, const char *soft_path)
{
    uint32_t nc = 0, nh = 0, ns = 0;
    FPUSeqCase *cases = read_case_file(cases_path, &nc, NULL);
    FPUSeqResult *hw = read_result_file(hw_path, &nh);
    FPUSeqResult *sf = soft_path ? read_result_file(soft_path, &ns) : NULL;

    if (nc != nh || (sf && nc != ns)) {
        fprintf(stderr, "SELF_VALIDATE_FAIL: count mismatch nc=%u nh=%u ns=%u\n", nc, nh, ns);
        return 1;
    }

    uint32_t sv_total = 0, sv_fail = 0;
    for (uint32_t i = 0; i < nc; i++) {
        if (cases[i].category != FPU_CAT_SELF_VALIDATE) continue;
        sv_total++;
        const FPUSeqCase *tc = &cases[i];
        const FPUSeqResult *hr = &hw[i];
        const FPUSeqResult *sr = sf ? &sf[i] : NULL;
        bool ok = true;
        const char *why = "";

        /* Universal checks: host_clean == 3, canaries intact == 7 */
        if (hr->host_clean != 3) { ok = false; why = "hw host_clean != 3 (host CW/MXCSR polluted)"; }
        if (ok && hr->canary_ok != 7) { ok = false; why = "hw canary_ok != 7"; }
        if (ok && sr && sr->host_clean != 3) { ok = false; why = "qemu host_clean != 3"; }
        if (ok && sr && sr->canary_ok != 7) { ok = false; why = "qemu canary_ok != 7"; }

        /* SV-0: FXSAVE + FNSTENV non-contamination (CW=0x037E MUST remain 0x037E!) */
        if (ok && i == 0) {
            if (hr->cw_after != 0x037Eu) { ok = false; why = "hw CW contaminated by FNSTENV (expected 0x037E)"; }
            if (ok && sr && sr->cw_after != 0x037Eu) { ok = false; why = "qemu CW contaminated by FNSTENV"; }
        }
        /* SV-1: SNAP_MID non-contamination (cw_mid == 0x037E AND cw_after == 0x037E) */
        if (ok && i == 1) {
            if (hr->cw_mid != 0x037Eu || hr->cw_after != 0x037Eu) {
                ok = false; why = "hw SNAP_MID contaminated CW";
            }
            if (ok && sr && (sr->cw_mid != 0x037Eu || sr->cw_after != 0x037Eu)) {
                ok = false; why = "qemu SNAP_MID contaminated CW";
            }
        }
        /* SV-2: Exact hand-computed arithmetic (1.5 + 2.25 = 3.75 in ST0) */
        if (ok && i == 2) {
            uint8_t exp_st0[10];
            f64_to_ext80(3.75, exp_st0);
            if (memcmp(hr->st[0], exp_st0, 10) != 0) { ok = false; why = "hw SV-2 ST0 != 3.75"; }
            if (ok && sr && memcmp(sr->st[0], exp_st0, 10) != 0) { ok = false; why = "qemu SV-2 ST0 != 3.75"; }
        }
        /* SV-7: RO Page 3 READ returns 0x3C3C3C3C in XMM0 */
        if (ok && i == 7) {
            uint8_t exp_ro[16];
            memset(exp_ro, FPU_CANARY_RO_BYTE, 16);
            if (memcmp(hr->xmm[0], exp_ro, 16) != 0) { ok = false; why = "hw RO read != 0x3C"; }
            if (ok && sr && memcmp(sr->xmm[0], exp_ro, 16) != 0) { ok = false; why = "qemu RO read != 0x3C"; }
        }

        /* Fault delivery & attribution check (Requirement #3) */
        if (ok) {
            if (hr->fault_class != tc->expected_fault) {
                ok = false; why = "hw fault_class != expected_fault";
            }
            if (ok && (tc->expected_fault == FPU_FAULT_PF_NP_READ ||
                       tc->expected_fault == FPU_FAULT_PF_NP_WRITE ||
                       tc->expected_fault == FPU_FAULT_PF_RO_WRITE)) {
                if (hr->raw_fault_addr_off != tc->expected_cr2_off) {
                    ok = false; why = "hw #PF faulting addr offset != expected_cr2_off";
                }
            }
            if (ok && sr) {
                if (sr->fault_class != tc->expected_fault) {
                    ok = false; why = "qemu guest fault_class != expected_fault";
                }
                if (ok && (tc->expected_fault == FPU_FAULT_PF_NP_READ ||
                           tc->expected_fault == FPU_FAULT_PF_NP_WRITE ||
                           tc->expected_fault == FPU_FAULT_PF_RO_WRITE)) {
                    uint32_t exp_err = (tc->expected_pf_present ? 1u : 0u) |
                                       (tc->expected_pf_write ? 2u : 0u);
                    if (sr->raw_fault_vec_or_sig != 14u ||
                        sr->raw_fault_addr_off != tc->expected_cr2_off ||
                        (sr->raw_fault_err & 3u) != exp_err) {
                        ok = false; why = "qemu #PF CR2 or error code mismatch";
                    }
                }
            }
        }

        if (!ok) {
            sv_fail++;
            fprintf(stderr,
                    "SELF_VALIDATE_FAIL case=%u expected=%s hw_fault=%s(vec=%u err=0x%x off=0x%x cw=0x%04x) "
                    "qemu_fault=%s(vec=%u err=0x%x off=0x%x cw=0x%04x) reason=%s\n",
                    i, fault_name(tc->expected_fault),
                    fault_name(hr->fault_class), hr->raw_fault_vec_or_sig, hr->raw_fault_err, hr->raw_fault_addr_off, hr->cw_after,
                    sr ? fault_name(sr->fault_class) : "N/A",
                    sr ? sr->raw_fault_vec_or_sig : 0u, sr ? sr->raw_fault_err : 0u,
                    sr ? sr->raw_fault_addr_off : 0u, sr ? sr->cw_after : 0u, why);
        }
    }

    printf("STAGE0_SELF_VALIDATE total=%u passed=%u failed=%u\n",
           sv_total, sv_total - sv_fail, sv_fail);
    int vst_rc = run_verifier_self_test();
    free(cases);
    free(hw);
    free(sf);
    return (sv_fail || vst_rc) ? 1 : 0;
}

/* ============================================================================
 * Detailed Failure Printer (with decoded bytecode & replay command)
 * ============================================================================ */

static void print_case_decode(const FPUSeqCase *tc)
{
    printf("  case_id=%u cat=%s seed=0x%016" PRIx64 " steps=%u repeat=%u depth=%u "
           "cw=0x%04X alt_cw=0x%04X mxcsr=0x%08X alt_mx=0x%08X mem_mode=%u off=0x%04X exp_fault=%s\n",
           tc->case_id, cat_name(tc->category), tc->seed, tc->step_count, tc->repeat_count,
           tc->init_x87_depth, tc->init_x87_cw, tc->alt_x87_cw, tc->init_mxcsr, tc->alt_mxcsr,
           tc->mem_mode, tc->mem_offset, fault_name(tc->expected_fault));
    printf("  steps:");
    for (uint16_t s = 0; s < tc->step_count && s < FPU_MAX_STEPS; s++) {
        printf(" [%u:%s(a=%u,b=%u)]", s, op_name(tc->steps[s].op), tc->steps[s].a, tc->steps[s].b);
    }
    printf("\n");
}

/* ============================================================================
 * Stage 1 Comparator: Complete Architectural State (Native HW vs QEMU SoftFloat)
 *   - Unexpected faults ALWAYS FAIL!
 *   - Compares all 8 ST0..ST7 (for non-empty TW slots), all 8 XMM0..XMM7,
 *     cw_after, defined sw_after, tw_after, ftw_after, top_after, mxcsr_after,
 *     mid snapshots, eflags, branch_trace, gpr_out, mem_out, canaries, host_clean.
 *   - Strictly scoped known upstream QEMU SoftFloat gaps only.
 * ============================================================================ */

static bool seq_has_op(const FPUSeqCase *tc, uint8_t op, int a_match)
{
    for (uint16_t s = 0; s < tc->step_count && s < FPU_MAX_STEPS; s++) {
        if (tc->steps[s].op == op && (a_match < 0 || tc->steps[s].a == (uint8_t)a_match)) {
            return true;
        }
    }
    return false;
}

static bool ext80_within_ulp(const uint8_t a[10], const uint8_t b[10], uint64_t max_ulp)
{
    uint64_t sa, sb;
    uint16_t ea, eb;
    memcpy(&sa, a, 8); memcpy(&ea, a + 8, 2);
    memcpy(&sb, b, 8); memcpy(&eb, b + 8, 2);
    if (ea != eb) return false;
    uint64_t diff = (sa >= sb) ? (sa - sb) : (sb - sa);
    return diff <= max_ulp;
}

typedef enum S1Verdict {
    S1_OK = 0,
    S1_GAP_LDMXCSR_GP = 1,
    S1_GAP_UNMASKED_XM = 2,
    S1_GAP_DUAL_NAN = 3,
    S1_GAP_DAZ_MINMAX = 4,
    S1_GAP_TRANS_ULP = 5,
    S1_GAP_X87_UNMASKED_DEST = 6,
    S1_GAP_X87_STACK_FAULT = 7,
    S1_GAP_X87_DE_FLAG = 10,
    S1_GAP_X87_PC_ROUND_REM = 11,
    S1_GAP_X87_FSCALE_NAN = 12,
    S1_GAP_X87_C1_ROUNDUP = 13,
    S1_FAIL = 14
} S1Verdict;

/* ============================================================================
 * Independent Architectural IA-32 x87 Stack Model (TOP + valid[0..7] + CW.IM)
 *   Independently simulates x87 stack occupancy across every FPUSeqCase step
 *   to classify underflow-first vs overflow-first sequences and cross-check
 *   hardware SW.SF with zero false positives / zero false negatives.
 * ============================================================================ */

typedef struct X87StackModel {
    bool ever_uf;
    bool ever_of;
    bool uf_first;
    bool of_first;
    bool sf_live;
    bool last_c1_from_of;
    bool last_c1_may_roundup;
    bool last_c1_from_trans;
    bool mid_last_c1_from_of;
    bool mid_last_c1_may_roundup;
    bool mid_last_c1_from_trans;
} X87StackModel;

static void simulate_x87_stack_model(const FPUSeqCase *tc, int stop_step, X87StackModel *out)
{
    static const uint16_t cw_presets[16] = {
        0x037Fu, 0x077Fu, 0x0B7Fu, 0x0F7Fu,
        0x027Fu, 0x067Fu, 0x0A7Fu, 0x0E7Fu,
        0x007Fu, 0x047Fu, 0x087Fu, 0x0C7Fu,
        0x037Eu, 0x037Bu, 0x0377u, 0x035Fu
    };
    memset(out, 0, sizeof(*out));
    uint8_t depth = tc->init_x87_depth > 8u ? 8u : tc->init_x87_depth;
    uint8_t top = (uint8_t)((8u - depth) & 7u);
    bool valid[8] = { false, false, false, false, false, false, false, false };
    for (uint8_t i = 0; i < depth; i++) {
        valid[(top + i) & 7u] = true;
    }
    uint16_t cw = tc->init_x87_cw;
    uint16_t reps = tc->repeat_count ? tc->repeat_count : 1u;
    uint16_t scnt = tc->step_count > FPU_MAX_STEPS ? FPU_MAX_STEPS : tc->step_count;

#define ST_PHYS(idx)  ((uint8_t)((top + (idx)) & 7u))
#define RECORD_UF() do {     if (!out->ever_uf && !out->ever_of) out->uf_first = true;     out->ever_uf = true; out->sf_live = true;     out->last_c1_from_of = false; out->last_c1_may_roundup = false; out->last_c1_from_trans = false; } while (0)
#define RECORD_OF() do {     if (!out->ever_uf && !out->ever_of) out->of_first = true;     out->ever_of = true; out->sf_live = true;     out->last_c1_from_of = true; out->last_c1_may_roundup = false; out->last_c1_from_trans = false; } while (0)

    for (uint16_t r = 0; r < reps; r++) {
        for (uint16_t s = 0; s < scnt; s++) {
            if (stop_step >= 0 && r == 0 && (int)s == stop_step) {
                goto done;
            }
            uint8_t op = tc->steps[s].op;
            uint8_t a  = tc->steps[s].a;
            uint8_t b  = tc->steps[s].b;
            bool im_masked = (cw & 0x0001u) != 0u;

            switch (op) {
            case FSEQ_OP_FLDCW_ALT:
                if (a == 0u) cw = tc->alt_x87_cw;
                else if (a == 1u) cw = tc->init_x87_cw;
                else cw = cw_presets[b & 15u];
                break;

            case FSEQ_OP_SNAP_MID:
                out->mid_last_c1_from_of = out->last_c1_from_of;
                out->mid_last_c1_may_roundup = out->last_c1_may_roundup;
                out->mid_last_c1_from_trans = out->last_c1_from_trans;
                break;

            case FSEQ_OP_FNCLEX:
                out->sf_live = false;
                break;

            case FSEQ_OP_X87_FADD:
            case FSEQ_OP_X87_FSUB:
            case FSEQ_OP_X87_FMUL:
            case FSEQ_OP_X87_FDIV: {
                if (a == 3u || a == 4u) { /* m64 / m32 */
                    if (!valid[ST_PHYS(0)]) {
                        RECORD_UF();
                        if (im_masked) valid[ST_PHYS(0)] = true;
                    } else {
                        out->last_c1_from_of = false;
                        out->last_c1_may_roundup = true;
                        out->last_c1_from_trans = false;
                    }
                } else {
                    bool pop = (a == 2u || a == 5u);
                    if (!valid[ST_PHYS(0)] || !valid[ST_PHYS(1)]) {
                        RECORD_UF();
                        if (im_masked) {
                            if (a == 0u) valid[ST_PHYS(0)] = true;
                            else valid[ST_PHYS(1)] = true;
                            if (pop) {
                                valid[ST_PHYS(0)] = false;
                                top = (uint8_t)((top + 1u) & 7u);
                            }
                        }
                    } else {
                        out->last_c1_from_of = false;
                        out->last_c1_may_roundup = true;
                        out->last_c1_from_trans = false;
                        if (pop) {
                            valid[ST_PHYS(0)] = false;
                            top = (uint8_t)((top + 1u) & 7u);
                        }
                    }
                }
                break;
            }

            case FSEQ_OP_X87_UNARY: {
                bool need_st1 = (a == 4u || a == 5u); /* fscale / fprem */
                if (!valid[ST_PHYS(0)] || (need_st1 && !valid[ST_PHYS(1)])) {
                    RECORD_UF();
                    if (im_masked) valid[ST_PHYS(0)] = true;
                } else {
                    out->last_c1_from_of = false;
                    /* fsqrt(0)/frndint(3)/fscale(4) set C1=round-up; fchs(1)/fabs(2) clear C1=0;
                     * fprem(5) sets C1=q0; fsin(6)/fcos(7) are transcendentals. */
                    out->last_c1_may_roundup = (a == 0u || a == 3u || a == 4u);
                    out->last_c1_from_trans = (a == 6u || a == 7u);
                }
                break;
            }

            case FSEQ_OP_X87_STACK: {
                if (a == 0u || a == 1u || a == 11u) { /* fxch st1/st2/st4 */
                    uint8_t idx = (a == 0u) ? 1u : (a == 1u ? 2u : 4u);
                    if (!valid[ST_PHYS(0)] || !valid[ST_PHYS(idx)]) {
                        RECORD_UF();
                        if (im_masked) {
                            valid[ST_PHYS(0)] = true;
                            valid[ST_PHYS(idx)] = true;
                        }
                    } else {
                        out->last_c1_from_of = false;
                        out->last_c1_may_roundup = false;
                        out->last_c1_from_trans = false;
                    }
                } else if (a == 2u || a == 3u) { /* fld st0 / fld st1 */
                    uint8_t src = (a == 2u) ? 0u : 1u;
                    uint8_t next_top = (uint8_t)((top - 1u) & 7u);
                    if (!valid[ST_PHYS(src)]) {
                        RECORD_UF();
                        if (im_masked) {
                            top = next_top;
                            valid[top] = true;
                        }
                    } else if (valid[next_top]) {
                        RECORD_OF();
                        if (im_masked) {
                            top = next_top;
                            valid[top] = true;
                        }
                    } else {
                        top = next_top;
                        valid[top] = true;
                        out->last_c1_from_of = false;
                        out->last_c1_may_roundup = false;
                        out->last_c1_from_trans = false;
                    }
                } else if (a == 4u) { /* fst st1 */
                    if (!valid[ST_PHYS(0)]) {
                        RECORD_UF();
                        if (im_masked) valid[ST_PHYS(1)] = true;
                    } else {
                        valid[ST_PHYS(1)] = true;
                        out->last_c1_from_of = false;
                        out->last_c1_may_roundup = false;
                        out->last_c1_from_trans = false;
                    }
                } else if (a == 5u) { /* fstp st0 */
                    if (!valid[ST_PHYS(0)]) {
                        RECORD_UF();
                        if (im_masked) {
                            valid[ST_PHYS(0)] = false;
                            top = (uint8_t)((top + 1u) & 7u);
                        }
                    } else {
                        valid[ST_PHYS(0)] = false;
                        top = (uint8_t)((top + 1u) & 7u);
                        out->last_c1_from_of = false;
                        out->last_c1_may_roundup = false;
                        out->last_c1_from_trans = false;
                    }
                } else if (a == 6u) { /* ffree st0: clears C1=0 on x86 hardware */
                    valid[ST_PHYS(0)] = false;
                    out->last_c1_from_of = false;
                    out->last_c1_may_roundup = false;
                    out->last_c1_from_trans = false;
                } else if (a == 7u) { /* fincstp */
                    top = (uint8_t)((top + 1u) & 7u);
                    out->last_c1_from_of = false;
                    out->last_c1_may_roundup = false;
                    out->last_c1_from_trans = false;
                } else if (a == 8u) { /* fdecstp */
                    top = (uint8_t)((top - 1u) & 7u);
                    out->last_c1_from_of = false;
                    out->last_c1_may_roundup = false;
                    out->last_c1_from_trans = false;
                } else if (a == 9u || a == 10u) { /* fld1 / fldz */
                    uint8_t next_top = (uint8_t)((top - 1u) & 7u);
                    if (valid[next_top]) {
                        RECORD_OF();
                        if (im_masked) {
                            top = next_top;
                            valid[top] = true;
                        }
                    } else {
                        top = next_top;
                        valid[top] = true;
                        out->last_c1_from_of = false;
                        out->last_c1_may_roundup = false;
                        out->last_c1_from_trans = false;
                    }
                }
                break;
            }

            case FSEQ_OP_X87_MEM_LD: {
                uint8_t next_top = (uint8_t)((top - 1u) & 7u);
                if (valid[next_top]) {
                    RECORD_OF();
                    if (im_masked) {
                        top = next_top;
                        valid[top] = true;
                    }
                } else {
                    top = next_top;
                    valid[top] = true;
                    out->last_c1_from_of = false;
                    out->last_c1_may_roundup = false;
                    out->last_c1_from_trans = false;
                }
                break;
            }

            case FSEQ_OP_X87_MEM_ST: {
                bool pop = (a == 1u || a == 3u || a == 4u || a == 6u || a == 8u || a == 9u);
                if (!valid[ST_PHYS(0)]) {
                    RECORD_UF();
                    if (im_masked && pop) {
                        valid[ST_PHYS(0)] = false;
                        top = (uint8_t)((top + 1u) & 7u);
                    }
                } else {
                    if (pop) {
                        valid[ST_PHYS(0)] = false;
                        top = (uint8_t)((top + 1u) & 7u);
                    }
                    out->last_c1_from_of = false;
                    out->last_c1_may_roundup = (a != 4u); /* fstp m80 never rounds */
                    out->last_c1_from_trans = false;
                }
                break;
            }

            case FSEQ_OP_X87_CMP_BR: {
                bool need_st1 = (a != 5u);
                bool pop = (a == 2u || a == 3u);
                if (!valid[ST_PHYS(0)] || (need_st1 && !valid[ST_PHYS(1)])) {
                    RECORD_UF();
                    if (im_masked && pop) {
                        valid[ST_PHYS(0)] = false;
                        top = (uint8_t)((top + 1u) & 7u);
                    }
                } else {
                    if (pop) {
                        valid[ST_PHYS(0)] = false;
                        top = (uint8_t)((top + 1u) & 7u);
                    }
                    /* FCOMI/FUCOMI/FCOMIP/FUCOMIP (a=0..3) preserve SW.C1 on hardware;
                     * FCOM/FTST (a=4..5) clear SW.C1=0. */
                    if (a >= 4u) {
                        out->last_c1_from_of = false;
                        out->last_c1_may_roundup = false;
                        out->last_c1_from_trans = false;
                    }
                }
                break;
            }

            case FSEQ_OP_X87_ENV_RT:
                out->last_c1_from_of = false;
                out->last_c1_may_roundup = false;
                out->last_c1_from_trans = false;
                break;

            case FSEQ_OP_MMX_ALU:
            case FSEQ_OP_MMX_XMM_CVT:
                top = 0u;
                for (int k = 0; k < 8; k++) valid[k] = true;
                out->last_c1_from_of = false;
                out->last_c1_may_roundup = false;
                break;

            case FSEQ_OP_EMMS:
                for (int k = 0; k < 8; k++) valid[k] = false;
                out->last_c1_from_of = false;
                out->last_c1_may_roundup = false;
                break;

            case FSEQ_OP_SSE_X87_BRIDGE:
                if (a == 0u || a == 1u) { /* fst m32/m64 -> xmm0 */
                    if (!valid[ST_PHYS(0)]) {
                        RECORD_UF();
                    } else {
                        out->last_c1_from_of = false;
                        out->last_c1_may_roundup = true;
                        out->last_c1_from_trans = false;
                    }
                } else { /* xmm0 -> fld m32/m64 */
                    uint8_t next_top = (uint8_t)((top - 1u) & 7u);
                    if (valid[next_top]) {
                        RECORD_OF();
                        if (im_masked) {
                            top = next_top;
                            valid[top] = true;
                        }
                    } else {
                        top = next_top;
                        valid[top] = true;
                        out->last_c1_from_of = false;
                        out->last_c1_may_roundup = false;
                        out->last_c1_from_trans = false;
                    }
                }
                break;

            case FSEQ_OP_X87_TRIG: {
                bool pushes = (a == 2u || a == 3u); /* fsincos / fptan push 1 slot */
                if (!valid[ST_PHYS(0)]) {
                    RECORD_UF();
                    if (im_masked) valid[ST_PHYS(0)] = true;
                } else if (pushes) {
                    uint8_t next_top = (uint8_t)((top - 1u) & 7u);
                    if (valid[next_top]) {
                        RECORD_OF();
                        if (im_masked) {
                            top = next_top;
                            valid[top] = true;
                        }
                    } else {
                        top = next_top;
                        valid[top] = true;
                        out->last_c1_from_of = false;
                        out->last_c1_may_roundup = false;
                        out->last_c1_from_trans = true;
                    }
                } else {
                    out->last_c1_from_of = false;
                    out->last_c1_may_roundup = false;
                    out->last_c1_from_trans = true;
                }
                break;
            }

            default:
                break;
            }
        }
    }
done:
#undef ST_PHYS
#undef RECORD_UF
#undef RECORD_OF
    return;
}


static S1Verdict compare_stage1_case(const FPUSeqCase *tc,
                                     const FPUSeqResult *hw,
                                     const FPUSeqResult *sf,
                                     bool strict_hw,
                                     char *reason, size_t rsz,
                                     bool *out_intel_mmx_pf_quirk)
{
    /* 1. Unexpected faults ALWAYS fail! */
    if (hw->fault_class == FPU_FAULT_OTHER_UNEXPECTED ||
        sf->fault_class == FPU_FAULT_OTHER_UNEXPECTED) {
        snprintf(reason, rsz, "unexpected fault hw=%s(%s) sf=%s(%s)",
                 fault_name(hw->fault_class), origin_name(hw->env_origin),
                 fault_name(sf->fault_class), origin_name(sf->env_origin));
        return S1_FAIL;
    }
    if (hw->fault_class != tc->expected_fault) {
        snprintf(reason, rsz, "hw fault %s != expected %s (step=%u)",
                 fault_name(hw->fault_class), fault_name(tc->expected_fault), hw->fault_step);
        return S1_FAIL;
    }

    /* 2. Host cleanliness & arena canaries MUST hold */
    if (hw->host_clean != 3 || sf->host_clean != 3) {
        snprintf(reason, rsz, "host_clean mismatch hw=%u sf=%u", hw->host_clean, sf->host_clean);
        return S1_FAIL;
    }
    if ((tc->flags & FPU_CASE_CHECK_CANARIES) && (hw->canary_ok != 7 || sf->canary_ok != 7)) {
        snprintf(reason, rsz, "canary_ok mismatch hw=%u sf=%u", hw->canary_ok, sf->canary_ok);
        return S1_FAIL;
    }

    /* 3. Fault class comparison — PR #25 fixed SSE-GAP-001 (#GP on reserved LDMXCSR)
     * and SSE-GAP-002 (#XM on unmasked SIMD FP exceptions); both are strictly enforced. */
    if (hw->fault_class != sf->fault_class) {
        snprintf(reason, rsz, "fault_class mismatch hw=%s(%s) sf=%s(%s)",
                 fault_name(hw->fault_class), origin_name(hw->env_origin),
                 fault_name(sf->fault_class), origin_name(sf->env_origin));
        return S1_FAIL;
    }

    if (hw->fault_class != FPU_FAULT_NONE && hw->fault_step != sf->fault_step) {
        snprintf(reason, rsz, "fault_step mismatch hw=%u sf=%u", hw->fault_step, sf->fault_step);
        return S1_FAIL;
    }
    bool is_pf = (sf->fault_class == FPU_FAULT_PF_NP_READ ||
                  sf->fault_class == FPU_FAULT_PF_NP_WRITE ||
                  sf->fault_class == FPU_FAULT_PF_RO_WRITE);
    if (is_pf) {
        if (sf->raw_fault_addr_off != tc->expected_cr2_off ||
            hw->raw_fault_addr_off != tc->expected_cr2_off) {
            snprintf(reason, rsz, "#PF CR2 offset mismatch hw=0x%x sf=0x%x exp=0x%x",
                     hw->raw_fault_addr_off, sf->raw_fault_addr_off, tc->expected_cr2_off);
            return S1_FAIL;
        }
    }

    /* 4. Unaffected control/SSE state MUST ALWAYS match */
    if (hw->cw_after != sf->cw_after) {
        snprintf(reason, rsz, "cw_after hw=0x%04X sf=0x%04X", hw->cw_after, sf->cw_after);
        return S1_FAIL;
    }

    /* x87 stack underflow/overflow (formerly GAP-012) is now implemented in Y2KBox.
     * PR #25 also fixed SSE-GAP-003 (2-NaN first-operand propagation) and SSE-GAP-004
     * (DAZ=1 MIN/MAX); MXCSR and XMM0..7 are strictly enforced with zero SSE exemptions. */
    X87StackModel stk_model;
    simulate_x87_stack_model(tc, (hw->fault_class != FPU_FAULT_NONE) ? (int)hw->fault_step : -1,
                             &stk_model);

    if (hw->mxcsr_after != sf->mxcsr_after) {
        snprintf(reason, rsz, "mxcsr_after hw=0x%08X sf=0x%08X", hw->mxcsr_after, sf->mxcsr_after);
        return S1_FAIL;
    }

    for (int i = 0; i < 8; i++) {
        if (memcmp(hw->xmm[i], sf->xmm[i], 16) != 0) {
            snprintf(reason, rsz, "XMM%d mismatch", i);
            return S1_FAIL;
        }
    }

    /* PR #24: fpuverify GAP-007 (unmasked x87 #MF dest/stack preservation) is fixed and strictly enforced. */

    /* Documented Intel silicon erratum (AAJ40/BS12/BV19/BA49 family, observed on
     * Intel Xeon 6973P-C / Granite Rapids): faulting MMX stores (movq/movntq/movd [mem], mm)
     * clear SW.TOP[13:11] to 0 while leaving FTW, TW, SW[10:0], and physical R0..R7 untouched.
     * AMD EPYC (9V45/9V74) and the Intel SDM spec preserve TOP, FTW, and TW unchanged on #PF.
     * Unpatched QEMU (FPU-GAP-002) corrupted FTW=0xFF and TW=0x0000 and STILL FAILS here. */
    bool intel_mmx_store_pf_top0 = false;
    if ((hw->fault_class == FPU_FAULT_PF_RO_WRITE || hw->fault_class == FPU_FAULT_PF_NP_WRITE) &&
        hw->fault_step < tc->step_count &&
        tc->steps[hw->fault_step].op == FSEQ_OP_MMX_ALU &&
        (tc->steps[hw->fault_step].a == 5u ||
         tc->steps[hw->fault_step].a == 8u ||
         tc->steps[hw->fault_step].a == 9u) &&
        hw->ftw_after == sf->ftw_after && hw->ftw_after != 0xFFu &&
        hw->tw_after == sf->tw_after &&
        hw->top_after == 0u && sf->top_after != 0u &&
        ((hw->sw_after ^ sf->sw_after) & ~0x3800u) == 0u) {
        intel_mmx_store_pf_top0 = true;
    }

    (void)strict_hw; /* PR #28 resolved the final remaining GAP-001 and GAP-005 exemptions: all checks are strict. */
    bool has_trans = seq_has_op(tc, FSEQ_OP_X87_UNARY, 6) ||
                     seq_has_op(tc, FSEQ_OP_X87_UNARY, 7) ||
                     seq_has_op(tc, FSEQ_OP_X87_TRIG, 0) ||
                     seq_has_op(tc, FSEQ_OP_X87_TRIG, 1) ||
                     seq_has_op(tc, FSEQ_OP_X87_TRIG, 2) ||
                     seq_has_op(tc, FSEQ_OP_X87_TRIG, 3);

    if ((!intel_mmx_store_pf_top0 && hw->top_after != sf->top_after) ||
        hw->ftw_after != sf->ftw_after || hw->tw_after != sf->tw_after) {
        snprintf(reason, rsz, "x87 top/tw/ftw hw=(%u,0x%04X,0x%02X) sf=(%u,0x%04X,0x%02X)",
                 hw->top_after, hw->tw_after, hw->ftw_after,
                 sf->top_after, sf->tw_after, sf->ftw_after);
        return S1_FAIL;
    }

    /* Defined SW bits: TOP[13:11] | ES[7] | SF[6] | PE..IE[5:0];
     * plus C2[10] on FSIN/FCOS sequences;
     * plus C1[9] when SF=1 OR when the last x87 op defines C1 round-up (PR #28 GAP-001 enforcement). */
    uint16_t sw_mask = intel_mmx_store_pf_top0 ? 0x00FFu : 0x38FFu;
    if (has_trans) {
        sw_mask |= 0x0400u;
    }
    if ((((hw->sw_after & 0x0040u) || (sf->sw_after & 0x0040u)) && !stk_model.last_c1_from_trans) ||
        (!has_trans && stk_model.last_c1_may_roundup && hw->fault_class == FPU_FAULT_NONE)) {
        sw_mask |= 0x0200u;
    }
    if ((hw->sw_after & sw_mask) != (sf->sw_after & sw_mask)) {
        snprintf(reason, rsz, "sw_after(mask 0x%04X) hw=0x%04X sf=0x%04X",
                 sw_mask, hw->sw_after, sf->sw_after);
        return S1_FAIL;
    }

    if (hw->cw_mid != sf->cw_mid || hw->mxcsr_mid != sf->mxcsr_mid) {
        snprintf(reason, rsz, "mid-snapshot cw/mx mismatch hw=(cw=%04X,mx=%08X) sf=(cw=%04X,mx=%08X)",
                 hw->cw_mid, hw->mxcsr_mid, sf->cw_mid, sf->mxcsr_mid);
        return S1_FAIL;
    }
    uint16_t sw_mid_mask = 0x38FFu;
    if (has_trans) {
        sw_mid_mask |= 0x0400u;
    }
    if ((((hw->sw_mid & 0x0040u) || (sf->sw_mid & 0x0040u)) && !stk_model.mid_last_c1_from_trans) ||
        (!has_trans && stk_model.mid_last_c1_may_roundup)) {
        sw_mid_mask |= 0x0200u;
    }
    if ((hw->sw_mid & sw_mid_mask) != (sf->sw_mid & sw_mid_mask)) {
        snprintf(reason, rsz, "mid-snapshot sw(mask 0x%04X) mismatch hw=0x%04X sf=0x%04X",
                 sw_mid_mask, hw->sw_mid, sf->sw_mid);
        return S1_FAIL;
    }
    if (hw->tw_mid != sf->tw_mid) {
        snprintf(reason, rsz, "mid-snapshot tw mismatch hw=%04X sf=%04X",
                 hw->tw_mid, sf->tw_mid);
        return S1_FAIL;
    }

    if (hw->eflags != sf->eflags || hw->branch_trace != sf->branch_trace || hw->gpr_out != sf->gpr_out) {
        snprintf(reason, rsz, "eflags/btrace/gpr hw=(0x%02X,0x%08X,0x%08X) sf=(0x%02X,0x%08X,0x%08X)",
                 hw->eflags, hw->branch_trace, hw->gpr_out,
                 sf->eflags, sf->branch_trace, sf->gpr_out);
        return S1_FAIL;
    }

    /* 5. All 8 x87/MMX registers ST0..ST7 (skipping empty slots when FTW agrees empty) */
    bool trans_finite_inexact = has_trans &&
                                ((hw->sw_after & 0x0020u) != 0u) &&
                                ((sf->sw_after & 0x0020u) != 0u) &&
                                ((hw->sw_after & 0x0400u) == 0u) &&
                                ((sf->sw_after & 0x0400u) == 0u) &&
                                ((hw->sw_after & 0x0041u) != 0x0001u) &&
                                ((sf->sw_after & 0x0041u) != 0x0001u) &&
                                (hw->fault_class == FPU_FAULT_NONE);
    for (int i = 0; i < 8; i++) {
        uint8_t phys = (uint8_t)((sf->top_after + i) & 7u);
        if (((sf->ftw_after >> phys) & 1u) == 0u) continue; /* Both sides agree slot is empty */
        uint8_t hw_idx = intel_mmx_store_pf_top0 ? (uint8_t)((phys - hw->top_after) & 7u) : (uint8_t)i;
        if (memcmp(hw->st[hw_idx], sf->st[i], 10) != 0) {
            if (trans_finite_inexact && ext80_within_ulp(hw->st[hw_idx], sf->st[i], 2u)) {
                continue; /* Architecturally compliant 80-bit transcendental (<= 2 extended ULPs) */
            }
            snprintf(reason, rsz, "ST(%d) mismatch (phys=%u hw_exp=%02X%02X sf_exp=%02X%02X)",
                     i, phys, hw->st[hw_idx][9], hw->st[hw_idx][8], sf->st[i][9], sf->st[i][8]);
            return S1_FAIL;
        }
    }

    /* 6. Output memory window (64 bytes) */
    if (memcmp(hw->mem_out, sf->mem_out, 64) != 0) {
        snprintf(reason, rsz, "mem_out[64] mismatch");
        return S1_FAIL;
    }
    if (intel_mmx_store_pf_top0 && out_intel_mmx_pf_quirk) {
        *out_intel_mmx_pf_quirk = true;
    }
    return S1_OK;
}

/* ============================================================================
 * Stage 0 Verifier Self-Test: Prove Stage 1 Comparator Rejects Stack-Fault
 * Regressions (Zero Short-Circuit / Zero Silent Masking!)
 * ============================================================================ */

static int run_verifier_self_test(void)
{
    uint32_t total = 0, passed = 0, failed = 0;
    char reason[256];

    /* Build synthetic stack-underflow case (depth=0, FADD st0,st1) */
    FPUSeqCase tc_uf;
    case_init_default(&tc_uf, FPU_CAT_MIX_STACK_ARITH, 0x12345678ULL);
    tc_uf.init_x87_depth = 0;
    case_add_step(&tc_uf, FSEQ_OP_X87_FADD, 0, 0);
    case_add_step(&tc_uf, FSEQ_OP_SNAP_MID, 0, 0);

    FPUSeqResult base_uf;
    memset(&base_uf, 0, sizeof(base_uf));
    base_uf.cw_before = 0x037Fu;
    base_uf.cw_after  = 0x037Fu;
    base_uf.sw_after  = 0x0041u; /* TOP=0, SF=1, IE=1, C1=0 */
    base_uf.tw_after  = 0xFFFEu; /* ST0 valid (Indef QNaN) */
    base_uf.ftw_after = 0x01u;
    base_uf.top_after = 0u;
    base_uf.cw_mid    = 0x037Fu;
    base_uf.sw_mid    = 0x0041u;
    base_uf.tw_mid    = 0xFFFEu;
    base_uf.mxcsr_before = FPU_MXCSR_DEFAULT;
    base_uf.mxcsr_mid    = FPU_MXCSR_DEFAULT;
    base_uf.mxcsr_after  = FPU_MXCSR_DEFAULT;
    base_uf.canary_ok = 7u;
    base_uf.host_clean = 3u;
    ext80_set_raw(base_uf.st[0], 0xC000000000000000ULL, 0xFFFFu);

    /* Build synthetic stack-overflow case (depth=8, FLD1) */
    FPUSeqCase tc_of;
    case_init_default(&tc_of, FPU_CAT_MIX_STACK_ARITH, 0x87654321ULL);
    tc_of.init_x87_depth = 8;
    case_add_step(&tc_of, FSEQ_OP_X87_STACK, 9, 0);
    case_add_step(&tc_of, FSEQ_OP_SNAP_MID, 0, 0);

    FPUSeqResult base_of = base_uf;
    base_of.sw_after  = 0x3A41u; /* TOP=7, C1=1, SF=1, IE=1 */
    base_of.tw_after  = 0x0002u; /* ST0=Indef(special), ST1..7=normal */
    base_of.ftw_after = 0xFFu;
    base_of.top_after = 7u;
    base_of.sw_mid    = 0x3A41u;
    base_of.tw_mid    = 0x0002u;
    for (int r = 1; r < 8; r++) f64_to_ext80(1.0, base_of.st[r]);

    /* Build synthetic unmasked #IS stack-underflow case (depth=0, FSTP m64, FWAIT -> #MF) */
    FPUSeqCase tc_um;
    case_init_default(&tc_um, FPU_CAT_EXCP_RECOVERY, 0xCAFE1234ULL);
    tc_um.init_x87_depth = 0;
    tc_um.init_x87_cw = 0x037Eu;
    tc_um.expected_fault = FPU_FAULT_MF;
    case_add_step(&tc_um, FSEQ_OP_X87_MEM_ST, 3, 0);
    case_add_step(&tc_um, FSEQ_OP_FWAIT, 0, 0);

    FPUSeqResult base_um = base_uf;
    base_um.cw_before = 0x037Eu;
    base_um.cw_after  = 0x037Eu;
    base_um.sw_after  = 0x80C1u; /* B|ES|SF|IE, C1=0 */
    base_um.tw_after  = 0xFFFFu; /* all empty preserved */
    base_um.ftw_after = 0x00u;
    base_um.sw_mid    = 0u;
    base_um.tw_mid    = 0u;
    base_um.fault_class = FPU_FAULT_MF;
    base_um.fault_step  = 1u;

#define CHECK_VST(label, tc_ptr, hw_r, sf_r, expect_verdict) do {     total++;     reason[0] = '\0';     S1Verdict got = compare_stage1_case((tc_ptr), &(hw_r), &(sf_r), false, reason, sizeof(reason), NULL);     if (got == (expect_verdict)) { passed++; }     else {         failed++;         fprintf(stderr, "VERIFIER_SELF_TEST_FAIL [%s]: expected=%d got=%d reason=%s\n",                 (label), (int)(expect_verdict), (int)got, reason);     } } while (0)

    /* 1-2: Identical baselines MUST return S1_OK */
    CHECK_VST("baseline_uf_ok", &tc_uf, base_uf, base_uf, S1_OK);
    CHECK_VST("baseline_of_ok", &tc_of, base_of, base_of, S1_OK);

    /* 3-19: Single-field corruptions on stack-fault cases MUST ALL return S1_FAIL! */
    FPUSeqResult mut;
    mut = base_uf; mut.sw_after &= (uint16_t)~0x0040u;
    CHECK_VST("uf_missing_sf", &tc_uf, base_uf, mut, S1_FAIL);

    mut = base_uf; mut.sw_after &= (uint16_t)~0x0001u;
    CHECK_VST("uf_missing_ie", &tc_uf, base_uf, mut, S1_FAIL);

    mut = base_of; mut.sw_after ^= 0x0200u; /* wrong C1=0 on overflow */
    CHECK_VST("of_wrong_c1", &tc_of, base_of, mut, S1_FAIL);

    mut = base_uf; mut.sw_after ^= 0x0200u; /* wrong C1=1 on underflow */
    CHECK_VST("uf_wrong_c1", &tc_uf, base_uf, mut, S1_FAIL);

    mut = base_uf; mut.st[0][0] ^= 0x01u; /* wrong ST0 mantissa */
    CHECK_VST("uf_wrong_st0", &tc_uf, base_uf, mut, S1_FAIL);

    mut = base_of; mut.st[1][8] ^= 0x01u; /* wrong ST1 exponent */
    CHECK_VST("of_wrong_st1", &tc_of, base_of, mut, S1_FAIL);

    mut = base_uf; mut.tw_after ^= 0x0003u; /* wrong TW */
    CHECK_VST("uf_wrong_tw", &tc_uf, base_uf, mut, S1_FAIL);

    mut = base_uf; mut.ftw_after ^= 0x01u; /* wrong FTW */
    CHECK_VST("uf_wrong_ftw", &tc_uf, base_uf, mut, S1_FAIL);

    mut = base_of; mut.top_after = 0u; /* wrong TOP */
    CHECK_VST("of_wrong_top", &tc_of, base_of, mut, S1_FAIL);

    mut = base_of; mut.sw_mid ^= 0x0200u; /* wrong mid SW.C1 */
    CHECK_VST("of_wrong_sw_mid_c1", &tc_of, base_of, mut, S1_FAIL);

    mut = base_uf; mut.tw_mid ^= 0x0001u; /* wrong mid TW */
    CHECK_VST("uf_wrong_tw_mid", &tc_uf, base_uf, mut, S1_FAIL);

    mut = base_uf; mut.eflags ^= 0x45u; /* wrong EFLAGS */
    CHECK_VST("uf_wrong_eflags", &tc_uf, base_uf, mut, S1_FAIL);

    mut = base_uf; mut.branch_trace ^= 0x01u; /* wrong branch_trace */
    CHECK_VST("uf_wrong_btrace", &tc_uf, base_uf, mut, S1_FAIL);

    mut = base_uf; mut.gpr_out ^= 0x01u; /* wrong gpr_out */
    CHECK_VST("uf_wrong_gpr", &tc_uf, base_uf, mut, S1_FAIL);

    mut = base_uf; mut.mem_out[0] ^= 0xFFu; /* wrong mem_out */
    CHECK_VST("uf_wrong_mem_out", &tc_uf, base_uf, mut, S1_FAIL);

    mut = base_uf; mut.xmm[0][0] ^= 0x01u; /* wrong XMM0 */
    CHECK_VST("uf_wrong_xmm0", &tc_uf, base_uf, mut, S1_FAIL);

    mut = base_um; mut.tw_after = 0xFFFEu; /* unmasked #IS must NOT hide under GAP-007 */
    CHECK_VST("unmasked_is_not_gap007", &tc_um, base_um, mut, S1_FAIL);

    /* 20-23 (PR #24): Fixed x87 gaps MUST now hard-fail (NEVER silently classify as known gap!) */
    {
        /* 20: Former fpuverify GAP-007 (unmasked #MF ST0 overwrite) */
        FPUSeqCase tc_g7;
        case_init_default(&tc_g7, FPU_CAT_EXCP_RECOVERY, 0x24000007ULL);
        tc_g7.init_x87_depth = 2;
        tc_g7.init_x87_cw = 0x037Bu; /* ZM=0 */
        tc_g7.expected_fault = FPU_FAULT_MF;
        case_add_step(&tc_g7, FSEQ_OP_X87_FDIV, 0, 0);
        case_add_step(&tc_g7, FSEQ_OP_FWAIT, 0, 0);
        FPUSeqResult b_g7 = base_um;
        b_g7.cw_before = 0x037Bu; b_g7.cw_after = 0x037Bu;
        b_g7.sw_after = 0x8084u; /* B|ES|ZE */
        b_g7.tw_after = 0xFFF0u; b_g7.ftw_after = 0x03u;
        f64_to_ext80(1.0, b_g7.st[0]);
        f64_to_ext80(0.0, b_g7.st[1]);
        mut = b_g7;
        ext80_set_raw(mut.st[0], 0x8000000000000000ULL, 0x7FFFu);
        CHECK_VST("pr24_unmasked_mf_dest_fails", &tc_g7, b_g7, mut, S1_FAIL);

        /* 21: Former fpuverify GAP-002/003 (FRNDINT under PC=24) */
        FPUSeqCase tc_g2;
        case_init_default(&tc_g2, FPU_CAT_MIX_PC_SWITCH, 0x24000002ULL);
        tc_g2.init_x87_depth = 1;
        tc_g2.init_x87_cw = 0x007Fu; /* PC=24 */
        case_add_step(&tc_g2, FSEQ_OP_X87_UNARY, 3, 0); /* frndint */
        FPUSeqResult b_g2 = base_uf;
        b_g2.cw_before = 0x007Fu; b_g2.cw_after = 0x007Fu;
        b_g2.sw_after = 0x0020u; b_g2.sw_mid = 0; b_g2.cw_mid = 0; b_g2.tw_mid = 0;
        b_g2.tw_after = 0xFFFCu; b_g2.ftw_after = 0x01u;
        f64_to_ext80(42.0, b_g2.st[0]);
        mut = b_g2;
        f64_to_ext80(40.0, mut.st[0]);
        CHECK_VST("pr24_frndint_pc24_fails", &tc_g2, b_g2, mut, S1_FAIL);

        /* 22: Former fpuverify GAP-006 (SW.DE denormal flag mismatch) */
        mut = b_g2;
        mut.sw_after |= 0x0002u; /* DE mismatch */
        CHECK_VST("pr24_de_flag_fails", &tc_g2, b_g2, mut, S1_FAIL);

        /* 23: Former fpuverify GAP-013 (FSCALE 2-NaN tie-break mismatch) */
        FPUSeqCase tc_g13;
        case_init_default(&tc_g13, FPU_CAT_MIX_FAST_SOFT, 0x24000013ULL);
        tc_g13.init_x87_depth = 2;
        case_add_step(&tc_g13, FSEQ_OP_X87_UNARY, 4, 0); /* fscale */
        FPUSeqResult b_g13 = b_g2;
        b_g13.cw_before = 0x037Fu; b_g13.cw_after = 0x037Fu;
        b_g13.sw_after = 0x0000u;
        b_g13.tw_after = 0xFFFAu; b_g13.ftw_after = 0x03u;
        ext80_set_raw(b_g13.st[0], 0xC000000000000001ULL, 0x7FFFu);
        ext80_set_raw(b_g13.st[1], 0xC000000000000001ULL, 0xFFFFu);
        mut = b_g13;
        ext80_set_raw(mut.st[0], 0xC000000000000001ULL, 0xFFFFu);
        CHECK_VST("pr24_fscale_2nan_fails", &tc_g13, b_g13, mut, S1_FAIL);

        /* PR #25: Former fpuverify SSE-GAP-001..004 MUST hard-fail (S1_FAIL), never exempt */
        /* 24: Former fpuverify SSE-GAP-001 (reserved LDMXCSR missing #GP) */
        FPUSeqCase tc_s1;
        case_init_default(&tc_s1, FPU_CAT_EXCP_RECOVERY, 0x25000001ULL);
        tc_s1.expected_fault = FPU_FAULT_GP;
        case_add_step(&tc_s1, FSEQ_OP_LDMXCSR_ALT, 2, 15);
        FPUSeqResult b_s1 = b_g2;
        b_s1.cw_before = 0x037Fu; b_s1.cw_after = 0x037Fu;
        b_s1.sw_after = 0x0000u; b_s1.tw_after = 0xFFFFu; b_s1.ftw_after = 0x00u;
        b_s1.fault_class = FPU_FAULT_GP; b_s1.fault_step = 0;
        mut = b_s1;
        mut.fault_class = FPU_FAULT_NONE;
        CHECK_VST("pr25_ldmxcsr_gp_fails", &tc_s1, b_s1, mut, S1_FAIL);

        /* 25: Former fpuverify SSE-GAP-002 (unmasked SSE missing #XM) */
        FPUSeqCase tc_s2;
        case_init_default(&tc_s2, FPU_CAT_EXCP_RECOVERY, 0x25000002ULL);
        tc_s2.init_mxcsr = 0x00001D80u;
        tc_s2.expected_fault = FPU_FAULT_XM;
        case_add_step(&tc_s2, FSEQ_OP_SSE_DIV_SQRT, 3, 0);
        FPUSeqResult b_s2 = b_s1;
        b_s2.mxcsr_before = 0x00001D80u; b_s2.mxcsr_after = 0x00001D84u;
        b_s2.fault_class = FPU_FAULT_XM; b_s2.fault_step = 0;
        mut = b_s2;
        mut.fault_class = FPU_FAULT_NONE;
        CHECK_VST("pr25_unmasked_xm_fails", &tc_s2, b_s2, mut, S1_FAIL);

        /* 26: Former fpuverify SSE-GAP-003 (2-NaN x87 larger-significand selection) */
        FPUSeqCase tc_s3;
        case_init_default(&tc_s3, FPU_CAT_MIX_SSE_MXCSR, 0x25000003ULL);
        xmm_set_u32x4(tc_s3.init_xmm[0], 0x7FC00001u, 0x3F800000u, 0x3F800000u, 0x3F800000u);
        xmm_set_u32x4(tc_s3.init_xmm[1], 0x7FC000FFu, 0x3F800000u, 0x3F800000u, 0x3F800000u);
        case_add_step(&tc_s3, FSEQ_OP_SSE_ADD, 0, 0);
        FPUSeqResult b_s3 = b_s1;
        b_s3.fault_class = FPU_FAULT_NONE;
        xmm_set_u32x4(b_s3.xmm[0], 0x7FC00001u, 0x40000000u, 0x40000000u, 0x40000000u);
        mut = b_s3;
        xmm_set_u32x4(mut.xmm[0], 0x7FC000FFu, 0x40000000u, 0x40000000u, 0x40000000u);
        CHECK_VST("pr25_dual_nan_fails", &tc_s3, b_s3, mut, S1_FAIL);

        /* 27: Former fpuverify SSE-GAP-004 (DAZ=1 MINPS subnormal mismatch) */
        FPUSeqCase tc_s4;
        case_init_default(&tc_s4, FPU_CAT_MIX_SSE_MXCSR, 0x25000004ULL);
        tc_s4.init_mxcsr = 0x00001FC0u;
        xmm_set_u32x4(tc_s4.init_xmm[0], 0x00000001u, 0x3F800000u, 0x3F800000u, 0x3F800000u);
        xmm_set_u32x4(tc_s4.init_xmm[1], 0x80000000u, 0x3F800000u, 0x3F800000u, 0x3F800000u);
        case_add_step(&tc_s4, FSEQ_OP_SSE_MINMAX_CMP, 0, 0);
        FPUSeqResult b_s4 = b_s3;
        b_s4.mxcsr_before = 0x00001FC0u; b_s4.mxcsr_after = 0x00001FC0u;
        xmm_set_u32x4(b_s4.xmm[0], 0x80000000u, 0x3F800000u, 0x3F800000u, 0x3F800000u);
        mut = b_s4;
        xmm_set_u32x4(mut.xmm[0], 0x00000001u, 0x3F800000u, 0x3F800000u, 0x3F800000u);
        CHECK_VST("pr25_daz_minmax_fails", &tc_s4, b_s4, mut, S1_FAIL);

        /* PR #28: Former fpuverify GAP-001 (SW.C1 round-up) and GAP-005 (FSIN/FCOS 53-bit double)
         * MUST hard-fail (S1_FAIL), never silently exempt! */
        /* 28: Former fpuverify GAP-001 (missing SW.C1=1 on inexact FADD) */
        FPUSeqCase tc_g1;
        case_init_default(&tc_g1, FPU_CAT_MIX_RC_SWITCH, 0x28000001ULL);
        tc_g1.init_x87_depth = 2;
        tc_g1.init_x87_cw = 0x0B7Fu; /* PC=64, RC=RU */
        case_add_step(&tc_g1, FSEQ_OP_X87_FDIV, 0, 0);
        FPUSeqResult b_g1 = b_g2;
        b_g1.cw_before = 0x0B7Fu; b_g1.cw_after = 0x0B7Fu;
        b_g1.sw_after = 0x0220u; /* C1=1, PE=1 */
        b_g1.tw_after = 0xFFF0u; b_g1.ftw_after = 0x03u;
        f64_to_ext80(1.0 / 3.0, b_g1.st[0]);
        f64_to_ext80(3.0, b_g1.st[1]);
        mut = b_g1;
        mut.sw_after = 0x0020u; /* C1=0 -> MUST hard-fail! */
        CHECK_VST("pr28_c1_roundup_fails", &tc_g1, b_g1, mut, S1_FAIL);

        /* 29: Former fpuverify GAP-005 (FSIN/FCOS > 2 extended ULPs / missing SW.PE) */
        FPUSeqCase tc_g5;
        case_init_default(&tc_g5, FPU_CAT_MIX_FAST_SOFT, 0x28000005ULL);
        tc_g5.init_x87_depth = 1;
        tc_g5.init_x87_cw = 0x037Fu;
        case_add_step(&tc_g5, FSEQ_OP_X87_UNARY, 6, 0); /* fsin */
        FPUSeqResult b_g5 = b_g2;
        b_g5.cw_before = 0x037Fu; b_g5.cw_after = 0x037Fu;
        b_g5.sw_after = 0x0020u; /* PE=1, C2=0 */
        b_g5.tw_after = 0xFFFCu; b_g5.ftw_after = 0x01u;
        ext80_set_raw(b_g5.st[0], 0xD76AA47848677021ULL, 0x3FFEu);
        mut = b_g5;
        ext80_set_raw(mut.st[0], 0xD76AA47848677000ULL, 0x3FFEu); /* 33 ULP error -> MUST hard-fail! */
        CHECK_VST("pr28_trig_double_fails", &tc_g5, b_g5, mut, S1_FAIL);
    }

#undef CHECK_VST

    printf("STAGE0_VERIFIER_SELF_TEST total=%u passed=%u failed=%u\n", total, passed, failed);
    return failed ? 1 : 0;
}

static int run_compare_stage1(const char *cases_path, const char *hw_path,
                              const char *soft_path, bool strict_hw)
{
    uint32_t nc = 0, nh = 0, ns = 0;
    FPUSeqCase *cases = read_case_file(cases_path, &nc, NULL);
    FPUSeqResult *hw  = read_result_file(hw_path, &nh);
    FPUSeqResult *sf  = read_result_file(soft_path, &ns);
    if (nc != nh || nc != ns) {
        fprintf(stderr, "error: Stage 1 count mismatch nc=%u nh=%u ns=%u\n", nc, nh, ns);
        return 1;
    }

    uint32_t passed = 0, failed = 0;
    uint32_t mmx_strict_total = 0, mmx_strict_passed = 0, mmx_strict_failed = 0;
    uint32_t stk_strict_total = 0, stk_strict_passed = 0, stk_strict_failed = 0;
    uint32_t mdl_pred_sf = 0, mdl_hw_sf = 0, mdl_uf_first = 0, mdl_of_first = 0;
    uint32_t mdl_uf_only = 0, mdl_of_only = 0, mdl_both = 0, mdl_fp = 0, mdl_fn = 0;
    uint32_t g_ldmx = 0, g_xm = 0, g_nan = 0, g_daz = 0, g_trans = 0;
    uint32_t g_mf_dest = 0, g_stk = 0;
    uint32_t g_de = 0, g_pc_rr = 0, g_fscale = 0, g_c1 = 0;
    uint32_t host_intel_mmx_pf_quirk = 0;
    uint32_t cat_total[FPU_CAT_COUNT] = {0}, cat_fail[FPU_CAT_COUNT] = {0};

    for (uint32_t i = 0; i < nc; i++) {
        char reason[256] = {0};
        bool iq = false;
        uint16_t cat = cases[i].category;
        if (cat < FPU_CAT_COUNT) cat_total[cat]++;
        bool is_mmx_reg = (cat == FPU_CAT_MIX_MMX_EMMS_X87) ||
                          (cat == FPU_CAT_MEM_BOUNDARY && seq_has_op(&cases[i], FSEQ_OP_MMX_ALU, -1));
        bool is_stk_reg = (cases[i].flags & FPU_CASE_STACK_STRICT) != 0u;

        /* Independent architectural x87 stack model validation against HW SW.SF */
        X87StackModel mdl;
        simulate_x87_stack_model(&cases[i],
                                 (hw[i].fault_class != FPU_FAULT_NONE) ? (int)hw[i].fault_step : -1,
                                 &mdl);
        bool hw_sf = (hw[i].sw_after & 0x0040u) != 0u;
        if (mdl.sf_live) mdl_pred_sf++;
        if (hw_sf) mdl_hw_sf++;
        if (mdl.sf_live && mdl.uf_first) mdl_uf_first++;
        if (mdl.sf_live && mdl.of_first) mdl_of_first++;
        if (mdl.sf_live && mdl.ever_uf && !mdl.ever_of) mdl_uf_only++;
        if (mdl.sf_live && !mdl.ever_uf && mdl.ever_of) mdl_of_only++;
        if (mdl.sf_live && mdl.ever_uf && mdl.ever_of) mdl_both++;
        if (mdl.sf_live && !hw_sf) {
            mdl_fp++;
            if (mdl_fp <= 10u) {
                printf("STACK_MODEL_FP case=%u hw_sw=0x%04X fault=%s\n",
                       i, hw[i].sw_after, fault_name(hw[i].fault_class));
                print_case_decode(&cases[i]);
            }
        } else if (!mdl.sf_live && hw_sf) {
            mdl_fn++;
            if (mdl_fn <= 10u) {
                printf("STACK_MODEL_FN case=%u hw_sw=0x%04X fault=%s\n",
                       i, hw[i].sw_after, fault_name(hw[i].fault_class));
                print_case_decode(&cases[i]);
            }
        }

        S1Verdict v = compare_stage1_case(&cases[i], &hw[i], &sf[i],
                                          strict_hw || is_mmx_reg || is_stk_reg,
                                          reason, sizeof(reason), &iq);
        if (iq) host_intel_mmx_pf_quirk++;
        if (is_mmx_reg) {
            mmx_strict_total++;
            if (v == S1_OK) mmx_strict_passed++;
            else mmx_strict_failed++;
        }
        if (is_stk_reg) {
            stk_strict_total++;
            if (v == S1_OK) stk_strict_passed++;
            else stk_strict_failed++;
        }
        switch (v) {
        case S1_OK:                   passed++; break;
        case S1_GAP_LDMXCSR_GP:       g_ldmx++; break;
        case S1_GAP_UNMASKED_XM:      g_xm++; break;
        case S1_GAP_DUAL_NAN:         g_nan++; break;
        case S1_GAP_DAZ_MINMAX:       g_daz++; break;
        case S1_GAP_TRANS_ULP:        g_trans++; break;
        case S1_GAP_X87_UNMASKED_DEST:g_mf_dest++; break;
        case S1_GAP_X87_STACK_FAULT:  g_stk++; break;
        case S1_GAP_X87_DE_FLAG:      g_de++; break;
        case S1_GAP_X87_PC_ROUND_REM: g_pc_rr++; break;
        case S1_GAP_X87_FSCALE_NAN:   g_fscale++; break;
        case S1_GAP_X87_C1_ROUNDUP:   g_c1++; break;
        case S1_FAIL:
            failed++;
            if (cat < FPU_CAT_COUNT) cat_fail[cat]++;
            if (failed <= 30u) {
                printf("STAGE1_MISMATCH case=%u reason=%s\n", i, reason);
                print_case_decode(&cases[i]);
            }
            break;
        }
    }

    uint32_t known = g_ldmx + g_xm + g_nan + g_daz + g_trans + g_mf_dest + g_stk + g_de + g_pc_rr + g_fscale + g_c1;
    printf("STAGE1_SUMMARY total=%u passed=%u known_gaps=%u failed=%u strict_hw=%d\n",
           nc, passed, known, failed, strict_hw ? 1 : 0);
    printf("STAGE1_MMX_STRICT total=%u passed=%u failed=%u\n",
           mmx_strict_total, mmx_strict_passed, mmx_strict_failed);
    printf("STAGE1_STACK_STRICT total=%u passed=%u failed=%u\n",
           stk_strict_total, stk_strict_passed, stk_strict_failed);
    printf("STAGE1_STACK_MODEL predicted=%u hw_sf=%u uf_first=%u of_first=%u "
           "uf_only=%u of_only=%u both=%u fp=%u fn=%u\n",
           mdl_pred_sf, mdl_hw_sf, mdl_uf_first, mdl_of_first,
           mdl_uf_only, mdl_of_only, mdl_both, mdl_fp, mdl_fn);
    if (host_intel_mmx_pf_quirk > 0) {
        printf("STAGE1_HOST_QUIRKS intel_mmx_store_pf_top0=%u\n", host_intel_mmx_pf_quirk);
    }
    if (known > 0) {
        printf("STAGE1_KNOWN_GAPS SSE-GAP-001(ldmxcsr_gp)=%u SSE-GAP-002(unmasked_xm)=%u "
               "SSE-GAP-003(dual_nan)=%u SSE-GAP-004(daz_minmax)=%u GAP-001(c1_roundup)=%u "
               "GAP-002/003(pc_rnd_rem)=%u GAP-005/009(trans)=%u GAP-006(de_flag)=%u "
               "GAP-007(mf_dest)=%u GAP-012(x87_stack)=%u GAP-013(fscale_nan)=%u\n",
               g_ldmx, g_xm, g_nan, g_daz, g_c1, g_pc_rr, g_trans, g_de, g_mf_dest, g_stk, g_fscale);
    }
    for (int c = 0; c < FPU_CAT_COUNT; c++) {
        if (cat_total[c] > 0) {
            printf("  [%-18s] total=%5u failed=%u\n", cat_name((uint16_t)c), cat_total[c], cat_fail[c]);
        }
    }

    free(cases);
    free(hw);
    free(sf);
    return (failed || mdl_fp || mdl_fn) ? 1 : 0;
}

/* ============================================================================
 * Stage 2 Comparator: 100% Bit-Exact Differential + Metamorphic Invariants
 * ============================================================================ */

static int run_compare_stage2(const char *cases_path, const char *ref_path,
                              const char *cand_path, const char *label, bool check_meta)
{
    uint32_t nc = 0, nr = 0, nd = 0;
    FPUSeqCase *cases = read_case_file(cases_path, &nc, NULL);
    FPUSeqResult *ref = read_result_file(ref_path, &nr);
    FPUSeqResult *cnd = read_result_file(cand_path, &nd);
    if (nc != nr || nc != nd) {
        fprintf(stderr, "error: Stage 2 count mismatch nc=%u nr=%u nd=%u\n", nc, nr, nd);
        return 1;
    }

    uint32_t failed = 0;
    for (uint32_t i = 0; i < nc; i++) {
        if (memcmp(&ref[i], &cnd[i], sizeof(FPUSeqResult)) != 0) {
            failed++;
            if (failed <= 20u) {
                printf("STAGE2_MISMATCH[%s] case=%u\n", label, i);
                print_case_decode(&cases[i]);
                if (ref[i].cw_after != cnd[i].cw_after || ref[i].sw_after != cnd[i].sw_after ||
                    ref[i].tw_after != cnd[i].tw_after || ref[i].mxcsr_after != cnd[i].mxcsr_after) {
                    printf("  ref: cw=%04X sw=%04X tw=%04X mx=%08X fault=%s\n",
                           ref[i].cw_after, ref[i].sw_after, ref[i].tw_after,
                           ref[i].mxcsr_after, fault_name(ref[i].fault_class));
                    printf("  cnd: cw=%04X sw=%04X tw=%04X mx=%08X fault=%s\n",
                           cnd[i].cw_after, cnd[i].sw_after, cnd[i].tw_after,
                           cnd[i].mxcsr_after, fault_name(cnd[i].fault_class));
                }
                for (int r = 0; r < 8; r++) {
                    if (memcmp(ref[i].st[r], cnd[i].st[r], 10) != 0) {
                        printf("  diff ST(%d)\n", r);
                    }
                    if (memcmp(ref[i].xmm[r], cnd[i].xmm[r], 16) != 0) {
                        printf("  diff XMM%d\n", r);
                    }
                }
                if (memcmp(ref[i].mem_out, cnd[i].mem_out, 64) != 0) {
                    printf("  diff mem_out[64]\n");
                }
            }
        }
    }

    uint32_t meta_checked = 0, meta_failed = 0;
    if (check_meta) {
        for (uint32_t i = 0; i < nc; i++) {
            const FPUSeqCase *tc = &cases[i];
            if (tc->category != FPU_CAT_METAMORPHIC) continue;
            if (tc->meta_pair_kind == 1 && i + 1 < nc && cases[i + 1].meta_pair_kind == 2) {
                /* Save/restore round-trip pair: ALL architectural outputs must match bit-for-bit */
                meta_checked++;
                const FPUSeqResult *r1 = &cnd[i], *r2 = &cnd[i + 1];
                if (r1->cw_after != r2->cw_after || r1->sw_after != r2->sw_after ||
                    r1->tw_after != r2->tw_after || r1->mxcsr_after != r2->mxcsr_after ||
                    memcmp(r1->st, r2->st, sizeof(r1->st)) != 0 ||
                    memcmp(r1->xmm, r2->xmm, sizeof(r1->xmm)) != 0 ||
                    memcmp(r1->mem_out, r2->mem_out, 64) != 0) {
                    meta_failed++;
                    printf("META_FAIL[%s] save/restore pair (%u, %u) diverged\n", label, i, i + 1);
                }
            } else if (tc->meta_pair_kind == 3) {
                /* x87-only MUST preserve all XMM0..XMM7 and MXCSR bit-for-bit */
                meta_checked++;
                if (memcmp(tc->init_xmm, cnd[i].xmm, sizeof(tc->init_xmm)) != 0 ||
                    cnd[i].mxcsr_after != tc->init_mxcsr) {
                    meta_failed++;
                    printf("META_FAIL[%s] x87-only case %u clobbered XMM/MXCSR\n", label, i);
                }
            } else if (tc->meta_pair_kind == 6) {
                /* SSE-only MUST preserve all ST0..ST7 and CW/SW/TW bit-for-bit */
                meta_checked++;
                if (memcmp(tc->init_st, cnd[i].st, sizeof(tc->init_st)) != 0 ||
                    cnd[i].cw_after != tc->init_x87_cw || cnd[i].sw_after != 0) {
                    meta_failed++;
                    printf("META_FAIL[%s] SSE-only case %u clobbered x87 state\n", label, i);
                }
            } else if (tc->meta_pair_kind == 4 && i + 1 < nc && cases[i + 1].meta_pair_kind == 5) {
                /* Exact algebraic equivalence pair */
                meta_checked++;
                const FPUSeqResult *r1 = &cnd[i], *r2 = &cnd[i + 1];
                if (memcmp(r1->st[0], r2->st[0], 10) != 0 ||
                    memcmp(r1->xmm[0], r2->xmm[0], 16) != 0) {
                    meta_failed++;
                    printf("META_FAIL[%s] algebraic pair (%u, %u) diverged\n", label, i, i + 1);
                }
            }
        }
    }

    printf("STAGE2_SUMMARY[%s] total=%u exact=%u mismatched=%u meta_checked=%u meta_failed=%u\n",
           label, nc, nc - failed, failed, meta_checked, meta_failed);

    free(cases);
    free(ref);
    free(cnd);
    return (failed || meta_failed) ? 1 : 0;
}

/* ============================================================================
 * Delta-Debugging Sequence Minimizer (--minimize-case)
 *   Given a failing case, shrinks repeat_count, deletes irrelevant steps, and
 *   zeros irrelevant initial registers while failure continues to reproduce.
 * ============================================================================ */

static int run_qemu_one_case(const char *qemu_bin, const char *guest_bin,
                             const FPUSeqCase *tc, int no_x87, int no_sse,
                             FPUSeqResult *out_res)
{
    char cpath[512], rpath[512], cmd[2048];
#if defined(_WIN32)
    snprintf(cpath, sizeof(cpath), "min_case_%lu.bin", (unsigned long)GetCurrentProcessId());
    snprintf(rpath, sizeof(rpath), "min_res_%lu.bin", (unsigned long)GetCurrentProcessId());
#else
    snprintf(cpath, sizeof(cpath), "/tmp/fpu_min_case_%d.bin", (int)getpid());
    snprintf(rpath, sizeof(rpath), "/tmp/fpu_min_res_%d.bin", (int)getpid());
#endif
    CaseVec cv;
    cv_init(&cv);
    cv_push(&cv, tc);
    write_case_file(cpath, &cv, tc->seed);
    free(cv.items);

#if defined(_WIN32)
    snprintf(cmd, sizeof(cmd),
             "set Y2KBOX_NO_HX87=%d&& set Y2KBOX_NO_SSE_FAST=%d&& "
             "\"%s\" -accel tcg -cpu xp-p4 -m 256 -display none -serial none -monitor none "
             "-kernel \"%s\" -initrd \"%s\" -chardev file,id=dbg,path=\"%s\" "
             "-device isa-debugcon,iobase=0x402,chardev=dbg -device isa-debug-exit,iobase=0xf4,iosize=0x04",
             no_x87, no_sse, qemu_bin, guest_bin, cpath, rpath);
#else
    snprintf(cmd, sizeof(cmd),
             "Y2KBOX_NO_HX87=%d Y2KBOX_NO_SSE_FAST=%d "
             "\"%s\" -accel tcg -cpu xp-p4 -m 256 -display none -serial none -monitor none "
             "-kernel \"%s\" -initrd \"%s\" -chardev file,id=dbg,path=\"%s\" "
             "-device isa-debugcon,iobase=0x402,chardev=dbg -device isa-debug-exit,iobase=0xf4,iosize=0x04 >/dev/null 2>&1",
             no_x87, no_sse, qemu_bin, guest_bin, cpath, rpath);
#endif
    int sys_rc = system(cmd);
    (void)sys_rc;

    uint32_t nr = 0;
    FILE *chk = fopen(rpath, "rb");
    if (!chk) {
        remove(cpath);
        return -1;
    }
    fclose(chk);
    FPUSeqResult *arr = read_result_file(rpath, &nr);
    int rc = (nr == 1) ? 0 : -1;
    if (rc == 0) *out_res = arr[0];
    free(arr);
    remove(cpath);
    remove(rpath);
    return rc;
}

static bool test_case_reproduces(const char *self_exe, const char *qemu_bin,
                                 const char *guest_bin, const char *mode,
                                 const FPUSeqCase *tc)
{
    FPUSeqResult r_ref, r_cand;
    if (strcmp(mode, "stage1") == 0) {
        if (tc->flags & FPU_CASE_ISOLATE_HOST) {
            exec_hw_isolated_subprocess(self_exe, tc, &r_ref);
        } else {
            exec_hw_single_inproc(tc, &r_ref);
        }
        if (run_qemu_one_case(qemu_bin, guest_bin, tc, 1, 1, &r_cand) != 0) return true;
        char reason[256];
        return compare_stage1_case(tc, &r_ref, &r_cand, false, reason, sizeof(reason), NULL) == S1_FAIL;
    }
    int no_x87 = (strcmp(mode, "stage2-sse") == 0) ? 1 : 0;
    int no_sse = (strcmp(mode, "stage2-x87") == 0) ? 1 : 0;
    if (run_qemu_one_case(qemu_bin, guest_bin, tc, 1, 1, &r_ref) != 0) return true;
    if (run_qemu_one_case(qemu_bin, guest_bin, tc, no_x87, no_sse, &r_cand) != 0) return true;
    return memcmp(&r_ref, &r_cand, sizeof(FPUSeqResult)) != 0;
}

static int run_minimize_case(const char *self_exe, const char *cases_path, uint32_t case_id,
                             const char *qemu_bin, const char *guest_bin,
                             const char *mode, const char *out_path)
{
    uint32_t nc = 0;
    FPUSeqCase *cases = read_case_file(cases_path, &nc, NULL);
    if (case_id >= nc) {
        fprintf(stderr, "error: case_id %u out of range (count=%u)\n", case_id, nc);
        free(cases);
        return 1;
    }

    fpu_hw_get_trap_addrs(&g_trap_addrs);
    g_arena_base = alloc_host_arena();

    FPUSeqCase cur = cases[case_id];
    free(cases);

    printf("MINIMIZE start: case_id=%u steps=%u repeat=%u mode=%s\n",
           cur.case_id, cur.step_count, cur.repeat_count, mode);
    if (!test_case_reproduces(self_exe, qemu_bin, guest_bin, mode, &cur)) {
        printf("MINIMIZE: case %u currently PASSES in mode=%s (nothing to minimize)\n", case_id, mode);
        free_host_arena(g_arena_base);
        return 0;
    }

    /* Phase 1: Binary-shrink repeat_count toward 1 */
    if (cur.repeat_count > 1) {
        uint16_t lo = 1, hi = cur.repeat_count;
        while (lo < hi) {
            uint16_t mid = (uint16_t)(lo + (hi - lo) / 2u);
            FPUSeqCase cand = cur;
            cand.repeat_count = mid;
            if (test_case_reproduces(self_exe, qemu_bin, guest_bin, mode, &cand)) {
                hi = mid;
                cur = cand;
            } else {
                lo = (uint16_t)(mid + 1u);
            }
        }
    }

    /* Phase 2: 1-minimal step deletion loop */
    bool changed = true;
    while (changed && cur.step_count > 1) {
        changed = false;
        for (int s = (int)cur.step_count - 1; s >= 0; s--) {
            FPUSeqCase cand = cur;
            for (int k = s; k + 1 < cand.step_count; k++) {
                cand.steps[k] = cand.steps[k + 1];
            }
            cand.step_count--;
            if (test_case_reproduces(self_exe, qemu_bin, guest_bin, mode, &cand)) {
                cur = cand;
                changed = true;
                break;
            }
        }
    }

    /* Phase 3: Simplify unused initial XMM registers to zero */
    uint8_t zero16[16] = {0};
    for (int r = 7; r >= 0; r--) {
        if (memcmp(cur.init_xmm[r], zero16, 16) == 0) continue;
        FPUSeqCase cand = cur;
        memset(cand.init_xmm[r], 0, 16);
        if (test_case_reproduces(self_exe, qemu_bin, guest_bin, mode, &cand)) {
            cur = cand;
        }
    }

    CaseVec outv;
    cv_init(&outv);
    cv_push(&outv, &cur);
    write_case_file(out_path, &outv, cur.seed);
    free(outv.items);

    printf("MINIMIZE_DONE steps=%u repeat=%u saved=%s\n", cur.step_count, cur.repeat_count, out_path);
    print_case_decode(&cur);
    free_host_arena(g_arena_base);
    return 0;
}

/* ============================================================================
 * CLI Entry Point
 * ============================================================================ */

static void usage(const char *prog)
{
    fprintf(stderr,
            "Usage:\n"
            "  %s --cpu-info <out.json>\n"
            "  %s --gen-cases <out.bin> [--tier fast|ci|nightly|extended] [--seed 0xHEX] [--extra-seeds N]\n"
            "  %s --run-hw <cases.bin> <out_res.bin>\n"
            "  %s --run-hw-isolated-case <in_case.bin> <out_res.bin>\n"
            "  %s --self-validate <cases.bin> <hw_res.bin> [qemu_soft_res.bin]\n"
            "  %s --compare-stage1 <cases.bin> <hw_res.bin> <soft_res.bin> [--strict]\n"
            "  %s --compare-stage2 <cases.bin> <ref_res.bin> <cand_res.bin> [--label NAME] [--check-meta]\n"
            "  %s --replay-case <cases.bin> --case-id N [--out single.bin]\n"
            "  %s --minimize-case <cases.bin> --case-id N --qemu <bin> --guest <bin> --mode <stage2-x87|stage2-sse|stage2-comb|stage1> --out <min.bin>\n",
            prog, prog, prog, prog, prog, prog, prog, prog, prog);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage(argv[0]);
        return 1;
    }

    if (strcmp(argv[1], "--cpu-info") == 0 && argc >= 3) {
        FPUCpuInfo ci;
        probe_cpu_info(&ci);
        write_cpu_info_json(argv[2], &ci);
        printf("CPU_INFO vendor=%s family=%u model=%u stepping=%u hw_class=%s brand=\"%s\"\n",
               ci.vendor, ci.family, ci.model, ci.stepping, ci.hw_class, ci.brand);
        return 0;
    }

    if (strcmp(argv[1], "--gen-cases") == 0 && argc >= 3) {
        const char *out_path = argv[2];
        const char *tier = "ci";
        uint64_t seed = 0x20260421CAFEBABEULL;
        uint32_t extra_seeds = 0;

        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--tier") == 0 && i + 1 < argc) {
                tier = argv[++i];
            } else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
                seed = strtoull(argv[++i], NULL, 0);
            } else if (strcmp(argv[i], "--extra-seeds") == 0 && i + 1 < argc) {
                extra_seeds = (uint32_t)strtoul(argv[++i], NULL, 0);
            }
        }

        uint32_t rand_per_seed = 1680u;
        if (strcmp(tier, "fast") == 0)          rand_per_seed = 250u;
        else if (strcmp(tier, "ci") == 0)       rand_per_seed = 1680u;
        else if (strcmp(tier, "nightly") == 0)  rand_per_seed = 9680u;
        else if (strcmp(tier, "extended") == 0) rand_per_seed = 49680u;
        else {
            fprintf(stderr, "error: unknown tier '%s' (expected fast|ci|nightly|extended)\n", tier);
            return 1;
        }

        CaseVec v;
        cv_init(&v);
        gen_stage0_self_validation(&v, seed);
        gen_mixed_interaction_families(&v, seed);
        gen_exception_and_host_state_suite(&v, seed);
        gen_memory_boundary_suite(&v, seed);
        gen_long_numerical_suite(&v, seed);
        gen_metamorphic_suite(&v, seed);
        gen_x87_stack_fault_suite(&v, seed);
        gen_pr24_x87_arch_suite(&v, seed);
        uint32_t directed_cnt = v.count;

        for (uint32_t es = 0; es <= extra_seeds; es++) {
            uint64_t s_i = seed + (uint64_t)es * 0x9E3779B97F4A7C15ULL;
            gen_random_sequences(&v, rand_per_seed, s_i);
        }
        uint32_t random_cnt = v.count - directed_cnt;
        gen_pr25_sse_arch_suite(&v, seed);
        gen_pr28_precision_suite(&v, seed);
        gen_session205_jotr_and_mmx_suite(&v, seed);
        gen_session208_verification_expansion(&v, seed, tier);
        directed_cnt = v.count - random_cnt;

        write_case_file(out_path, &v, seed);
        printf("GEN_CASES_OK tier=%s seed=0x%016" PRIx64 " extra_seeds=%u directed=%u random=%u total=%u\n",
               tier, seed, extra_seeds, directed_cnt, random_cnt, v.count);
        free(v.items);
        return 0;
    }

    if (strcmp(argv[1], "--run-hw") == 0 && argc >= 4) {
        run_hw_corpus(argv[0], argv[2], argv[3]);
        return 0;
    }

    if (strcmp(argv[1], "--run-hw-isolated-case") == 0 && argc >= 4) {
        FILE *fi = fopen(argv[2], "rb");
        FPUSeqCase tc;
        if (!fi || fread(&tc, sizeof(tc), 1, fi) != 1) {
            if (fi) fclose(fi);
            return 2;
        }
        fclose(fi);
        fpu_hw_get_trap_addrs(&g_trap_addrs);
        g_arena_base = alloc_host_arena();
        FPUSeqResult res;
        memset(&res, 0, sizeof(res));
        exec_hw_single_inproc(&tc, &res);
        free_host_arena(g_arena_base);
        FILE *fo = fopen(argv[3], "wb");
        if (!fo || fwrite(&res, sizeof(res), 1, fo) != 1) {
            if (fo) fclose(fo);
            return 3;
        }
        fclose(fo);
        return 0;
    }

    if (strcmp(argv[1], "--verifier-self-test") == 0) {
        return run_verifier_self_test();
    }

    if (strcmp(argv[1], "--self-validate") == 0 && argc >= 4) {
        const char *soft_path = (argc >= 5) ? argv[4] : NULL;
        return run_self_validation(argv[2], argv[3], soft_path);
    }

    if (strcmp(argv[1], "--compare-stage1") == 0 && argc >= 5) {
        bool strict = false;
        for (int i = 5; i < argc; i++) {
            if (strcmp(argv[i], "--strict") == 0) strict = true;
        }
        return run_compare_stage1(argv[2], argv[3], argv[4], strict);
    }

    if (strcmp(argv[1], "--compare-stage2") == 0 && argc >= 5) {
        const char *label = "fast-vs-soft";
        bool check_meta = false;
        for (int i = 5; i < argc; i++) {
            if (strcmp(argv[i], "--label") == 0 && i + 1 < argc) label = argv[++i];
            else if (strcmp(argv[i], "--check-meta") == 0) check_meta = true;
        }
        return run_compare_stage2(argv[2], argv[3], argv[4], label, check_meta);
    }

    if (strcmp(argv[1], "--replay-case") == 0 && argc >= 3) {
        uint32_t cid = 0;
        int32_t prefix_end = -1;
        const char *out_path = NULL;
        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--case-id") == 0 && i + 1 < argc) cid = (uint32_t)strtoul(argv[++i], NULL, 0);
            else if (strcmp(argv[i], "--prefix-end") == 0 && i + 1 < argc) prefix_end = (int32_t)strtol(argv[++i], NULL, 0);
            else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) out_path = argv[++i];
        }
        uint32_t nc = 0;
        FPUSeqCase *cases = read_case_file(argv[2], &nc, NULL);
        if (prefix_end >= 0) {
            uint32_t end_id = (uint32_t)prefix_end;
            if (end_id >= nc) {
                fprintf(stderr, "error: prefix_end %u out of range (%u)\n", end_id, nc);
                free(cases);
                return 1;
            }
            if (out_path) {
                CaseVec cv;
                cv_init(&cv);
                for (uint32_t k = 0; k <= end_id; k++) cv_push(&cv, &cases[k]);
                write_case_file(out_path, &cv, cases[0].seed);
                free(cv.items);
                printf("Wrote prefix replay file (0..%u, count=%u): %s\n", end_id, end_id + 1u, out_path);
            }
            free(cases);
            return 0;
        }
        if (cid >= nc) {
            fprintf(stderr, "error: case_id %u out of range (%u)\n", cid, nc);
            free(cases);
            return 1;
        }
        printf("REPLAY_CASE:\n");
        print_case_decode(&cases[cid]);
        if (out_path) {
            CaseVec cv;
            cv_init(&cv);
            cv_push(&cv, &cases[cid]);
            write_case_file(out_path, &cv, cases[cid].seed);
            free(cv.items);
            printf("Wrote single-case replay file: %s\n", out_path);
        }
        free(cases);
        return 0;
    }

    if (strcmp(argv[1], "--minimize-case") == 0 && argc >= 3) {
        uint32_t cid = 0;
        const char *qemu_bin = NULL, *guest_bin = NULL, *mode = "stage2-comb", *out_path = "minimized_case.bin";
        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--case-id") == 0 && i + 1 < argc) cid = (uint32_t)strtoul(argv[++i], NULL, 0);
            else if (strcmp(argv[i], "--qemu") == 0 && i + 1 < argc) qemu_bin = argv[++i];
            else if (strcmp(argv[i], "--guest") == 0 && i + 1 < argc) guest_bin = argv[++i];
            else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) mode = argv[++i];
            else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) out_path = argv[++i];
        }
        if (!qemu_bin || !guest_bin) {
            fprintf(stderr, "error: --minimize-case requires --qemu and --guest\n");
            return 1;
        }
        return run_minimize_case(argv[0], argv[2], cid, qemu_bin, guest_bin, mode, out_path);
    }

    usage(argv[0]);
    return 1;
}
