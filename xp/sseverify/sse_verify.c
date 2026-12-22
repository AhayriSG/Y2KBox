/*
 * Y2KBox Two-Stage SSE/SSE2 Verification Harness
 *
 * Modes:
 *   --cpu-info                         Print host CPU identity & hardware provenance
 *   --gen-cases OUT [--tier fast|ci|nightly] [--trials N] [--seed HEX]
 *                    [--op NAME] [--case-id N]
 *   --run-hw CASES OUT_BIN [--ref-json OUT.json] [--require-northwood]
 *   --compare-stage1 CASES HW_BIN SOFT_BIN [--strict-hw] [--summary-md FILE]
 *   --compare-stage2 CASES FAST_BIN SOFT_BIN [--label TEXT] [--summary-md FILE]
 *   --compare-ref REF_JSON CURR_JSON [--summary-md FILE]
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#if !defined(_WIN32)
#  define _GNU_SOURCE
#endif

#include "sse_verify.h"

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
#elif defined(__linux__)
#  include <signal.h>
#  include <ucontext.h>
#  include <unistd.h>
#  include <sys/utsname.h>
#endif

/* ============================================================================
 * Guarded hardware trap handlers (#GP, #XM, #MF)
 * Only intercepts traps whose faulting IP lies strictly inside the explicit
 * guarded instruction windows reported by sse_hw_get_trap_addrs().
 * ============================================================================ */

static SseTrapAddrs g_traps;

#if defined(_WIN32)
static PVOID g_veh_handle = NULL;

static bool is_win_flt_code(DWORD code)
{
    return code == EXCEPTION_FLT_DENORMAL_OPERAND ||
           code == EXCEPTION_FLT_DIVIDE_BY_ZERO ||
           code == EXCEPTION_FLT_INEXACT_RESULT ||
           code == EXCEPTION_FLT_INVALID_OPERATION ||
           code == EXCEPTION_FLT_OVERFLOW ||
           code == EXCEPTION_FLT_STACK_CHECK ||
           code == EXCEPTION_FLT_UNDERFLOW ||
           code == (DWORD)0xC00002B5u /* STATUS_FLOAT_MULTIPLE_TRAPS */ ||
           code == (DWORD)0xC00002B4u /* STATUS_FLOAT_MULTIPLE_FAULTS */;
}

static bool is_win_gp_code(DWORD code)
{
    return code == EXCEPTION_ACCESS_VIOLATION ||
           code == EXCEPTION_DATATYPE_MISALIGNMENT ||
           code == EXCEPTION_PRIV_INSTRUCTION ||
           code == EXCEPTION_ILLEGAL_INSTRUCTION;
}

static LONG CALLBACK sse_veh_handler(EXCEPTION_POINTERS *ep)
{
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    DWORD code = ep->ExceptionRecord->ExceptionCode;
#if defined(__x86_64__)
    uintptr_t ip = (uintptr_t)ep->ContextRecord->Rip;
#elif defined(__i386__)
    uintptr_t ip = (uintptr_t)ep->ContextRecord->Eip;
#else
    uintptr_t ip = 0;
#endif

    uintptr_t recover = 0;
    if (is_win_gp_code(code) && ip >= g_traps.gp_begin && ip < g_traps.gp_end) {
        recover = g_traps.gp_recover;
    } else if (is_win_flt_code(code) && ip >= g_traps.xm_begin && ip < g_traps.xm_end) {
        recover = g_traps.xm_recover;
    } else if (is_win_flt_code(code) && ip >= g_traps.mf_begin && ip < g_traps.mf_end) {
        recover = g_traps.mf_recover;
    }

    if (recover != 0) {
#if defined(__x86_64__)
        ep->ContextRecord->Rip = (DWORD64)recover;
#elif defined(__i386__)
        ep->ContextRecord->Eip = (DWORD)recover;
#endif
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static bool install_hw_traps(void)
{
    sse_hw_get_trap_addrs(&g_traps);
    g_veh_handle = AddVectoredExceptionHandler(1, sse_veh_handler);
    if (!g_veh_handle) {
        fprintf(stderr, "sse_verify: UNAVAILABLE — AddVectoredExceptionHandler failed\n");
        return false;
    }
    return true;
}

static void uninstall_hw_traps(void)
{
    if (g_veh_handle) {
        RemoveVectoredExceptionHandler(g_veh_handle);
        g_veh_handle = NULL;
    }
}

#elif defined(__linux__)
static struct sigaction g_old_sigfpe;
static struct sigaction g_old_sigsegv;
static struct sigaction g_old_sigbus;
static struct sigaction g_old_sigill;
static bool g_traps_installed = false;

static void sse_sig_handler(int sig, siginfo_t *si, void *uctx)
{
    (void)si;
    ucontext_t *uc = (ucontext_t *)uctx;
#if defined(__x86_64__)
    uintptr_t ip = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
#elif defined(__i386__)
    uintptr_t ip = (uintptr_t)uc->uc_mcontext.gregs[REG_EIP];
#else
    uintptr_t ip = 0;
#endif

    uintptr_t recover = 0;
    if ((sig == SIGSEGV || sig == SIGBUS || sig == SIGILL) &&
        ip >= g_traps.gp_begin && ip < g_traps.gp_end) {
        recover = g_traps.gp_recover;
    } else if (sig == SIGFPE && ip >= g_traps.xm_begin && ip < g_traps.xm_end) {
        recover = g_traps.xm_recover;
    } else if (sig == SIGFPE && ip >= g_traps.mf_begin && ip < g_traps.mf_end) {
        recover = g_traps.mf_recover;
    }

    if (recover != 0) {
#if defined(__x86_64__)
        uc->uc_mcontext.gregs[REG_RIP] = (greg_t)recover;
#elif defined(__i386__)
        uc->uc_mcontext.gregs[REG_EIP] = (greg_t)recover;
#endif
        return;
    }
    /* Never swallow unexpected signals outside guarded windows */
    _exit(128 + sig);
}

static bool install_hw_traps(void)
{
    sse_hw_get_trap_addrs(&g_traps);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = sse_sig_handler;
    sa.sa_flags = SA_SIGINFO;
    if (sigaction(SIGFPE, &sa, &g_old_sigfpe) != 0 ||
        sigaction(SIGSEGV, &sa, &g_old_sigsegv) != 0 ||
        sigaction(SIGBUS, &sa, &g_old_sigbus) != 0 ||
        sigaction(SIGILL, &sa, &g_old_sigill) != 0) {
        fprintf(stderr, "sse_verify: UNAVAILABLE — sigaction failed: %s\n",
                strerror(errno));
        return false;
    }
    g_traps_installed = true;
    return true;
}

static void uninstall_hw_traps(void)
{
    if (g_traps_installed) {
        sigaction(SIGFPE, &g_old_sigfpe, NULL);
        sigaction(SIGSEGV, &g_old_sigsegv, NULL);
        sigaction(SIGBUS, &g_old_sigbus, NULL);
        sigaction(SIGILL, &g_old_sigill, NULL);
        g_traps_installed = false;
    }
}

#else
static bool install_hw_traps(void)
{
    fprintf(stderr, "sse_verify: UNAVAILABLE — guarded host trap handler unsupported on this OS\n");
    return false;
}
static void uninstall_hw_traps(void) {}
#endif

/* ============================================================================
 * Operation metadata table (117 ops, 1:1 with SseOpId in sse_verify.h)
 * ============================================================================ */

typedef struct SseOpMeta {
    SseOpId     id;
    const char *name;
    const char *group;
    SseCmpClass cmp_class;
    uint16_t    chk_mask;
    uint8_t     is_fast_path;
    uint8_t     is_scalar;    /* 1 = f32 scalar (lane 0), 2 = f64 scalar (low 64b) */
} SseOpMeta;

#define CHK_FP      (SSE_CHK_XMM0 | SSE_CHK_XMM1 | SSE_CHK_MXCSR)
#define CHK_COMIS   (SSE_CHK_XMM0 | SSE_CHK_XMM1 | SSE_CHK_MXCSR | SSE_CHK_EFLAGS)
#define CHK_GPR     (SSE_CHK_XMM0 | SSE_CHK_XMM1 | SSE_CHK_MXCSR | SSE_CHK_GPR)
#define CHK_INT     (SSE_CHK_XMM0 | SSE_CHK_XMM1 | SSE_CHK_MXCSR)

static const SseOpMeta OP_META[SSE_OP_COUNT] = {
    /* A. Native Host-SSE2 Fast-Path Arithmetic (0..11) */
    { SSE_OP_ADDPS,             "ADDPS",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 0 },
    { SSE_OP_SUBPS,             "SUBPS",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 0 },
    { SSE_OP_MULPS,             "MULPS",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 0 },
    { SSE_OP_ADDSS,             "ADDSS",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 1 },
    { SSE_OP_SUBSS,             "SUBSS",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 1 },
    { SSE_OP_MULSS,             "MULSS",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 1 },
    { SSE_OP_ADDPD,             "ADDPD",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 0 },
    { SSE_OP_SUBPD,             "SUBPD",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 0 },
    { SSE_OP_MULPD,             "MULPD",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 0 },
    { SSE_OP_ADDSD,             "ADDSD",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 2 },
    { SSE_OP_SUBSD,             "SUBSD",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 2 },
    { SSE_OP_MULSD,             "MULSD",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 2 },
    /* B. Native Host-SSE2 Div/Sqrt Fast Paths + SoftFloat Min/Max & 12-bit Approx (12..31) */
    { SSE_OP_DIVPS,             "DIVPS",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 0 },
    { SSE_OP_DIVSS,             "DIVSS",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 1 },
    { SSE_OP_DIVPD,             "DIVPD",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 0 },
    { SSE_OP_DIVSD,             "DIVSD",             "fast", SSE_CMP_EXACT,       CHK_FP,  1, 2 },
    { SSE_OP_SQRTPS,            "SQRTPS",            "fast", SSE_CMP_EXACT,       CHK_FP,  1, 0 },
    { SSE_OP_SQRTSS,            "SQRTSS",            "fast", SSE_CMP_EXACT,       CHK_FP,  1, 1 },
    { SSE_OP_SQRTPD,            "SQRTPD",            "fast", SSE_CMP_EXACT,       CHK_FP,  1, 0 },
    { SSE_OP_SQRTSD,            "SQRTSD",            "fast", SSE_CMP_EXACT,       CHK_FP,  1, 2 },
    { SSE_OP_MINPS,             "MINPS",             "fp",   SSE_CMP_EXACT,       CHK_FP,  0, 0 },
    { SSE_OP_MINSS,             "MINSS",             "fp",   SSE_CMP_EXACT,       CHK_FP,  0, 1 },
    { SSE_OP_MINPD,             "MINPD",             "fp",   SSE_CMP_EXACT,       CHK_FP,  0, 0 },
    { SSE_OP_MINSD,             "MINSD",             "fp",   SSE_CMP_EXACT,       CHK_FP,  0, 2 },
    { SSE_OP_MAXPS,             "MAXPS",             "fp",   SSE_CMP_EXACT,       CHK_FP,  0, 0 },
    { SSE_OP_MAXSS,             "MAXSS",             "fp",   SSE_CMP_EXACT,       CHK_FP,  0, 1 },
    { SSE_OP_MAXPD,             "MAXPD",             "fp",   SSE_CMP_EXACT,       CHK_FP,  0, 0 },
    { SSE_OP_MAXSD,             "MAXSD",             "fp",   SSE_CMP_EXACT,       CHK_FP,  0, 2 },
    { SSE_OP_RCPPS,             "RCPPS",             "fp",   SSE_CMP_APPROX_12BIT,CHK_FP,  0, 0 },
    { SSE_OP_RCPSS,             "RCPSS",             "fp",   SSE_CMP_APPROX_12BIT,CHK_FP,  0, 1 },
    { SSE_OP_RSQRTPS,           "RSQRTPS",           "fp",   SSE_CMP_APPROX_12BIT,CHK_FP,  0, 0 },
    { SSE_OP_RSQRTSS,           "RSQRTSS",           "fp",   SSE_CMP_APPROX_12BIT,CHK_FP,  0, 1 },
    /* C. SSE/SSE2 FP Comparisons (32..39) */
    { SSE_OP_CMPPS,             "CMPPS",             "cmp",  SSE_CMP_EXACT,       CHK_FP,  0, 0 },
    { SSE_OP_CMPSS,             "CMPSS",             "cmp",  SSE_CMP_EXACT,       CHK_FP,  0, 1 },
    { SSE_OP_CMPPD,             "CMPPD",             "cmp",  SSE_CMP_EXACT,       CHK_FP,  0, 0 },
    { SSE_OP_CMPSD,             "CMPSD",             "cmp",  SSE_CMP_EXACT,       CHK_FP,  0, 2 },
    { SSE_OP_COMISS,            "COMISS",            "cmp",  SSE_CMP_EXACT,       CHK_COMIS,0,1 },
    { SSE_OP_UCOMISS,           "UCOMISS",           "cmp",  SSE_CMP_EXACT,       CHK_COMIS,0,1 },
    { SSE_OP_COMISD,            "COMISD",            "cmp",  SSE_CMP_EXACT,       CHK_COMIS,0,2 },
    { SSE_OP_UCOMISD,           "UCOMISD",           "cmp",  SSE_CMP_EXACT,       CHK_COMIS,0,2 },
    /* D. SSE/SSE2 Conversions (40..57) */
    { SSE_OP_CVTPS2PD,          "CVTPS2PD",          "cvt",  SSE_CMP_EXACT,       CHK_FP,  0, 0 },
    { SSE_OP_CVTPD2PS,          "CVTPD2PS",          "cvt",  SSE_CMP_EXACT,       CHK_FP,  0, 0 },
    { SSE_OP_CVTSS2SD,          "CVTSS2SD",          "cvt",  SSE_CMP_EXACT,       CHK_FP,  0, 2 },
    { SSE_OP_CVTSD2SS,          "CVTSD2SS",          "cvt",  SSE_CMP_EXACT,       CHK_FP,  0, 1 },
    { SSE_OP_CVTDQ2PS,          "CVTDQ2PS",          "cvt",  SSE_CMP_EXACT,       CHK_FP,  0, 0 },
    { SSE_OP_CVTDQ2PD,          "CVTDQ2PD",          "cvt",  SSE_CMP_EXACT,       CHK_FP,  0, 0 },
    { SSE_OP_CVTSI2SS,          "CVTSI2SS",          "cvt",  SSE_CMP_EXACT,       CHK_FP,  0, 1 },
    { SSE_OP_CVTSI2SD,          "CVTSI2SD",          "cvt",  SSE_CMP_EXACT,       CHK_FP,  0, 2 },
    { SSE_OP_CVTPS2DQ,          "CVTPS2DQ",          "cvt",  SSE_CMP_EXACT,       CHK_FP,  0, 0 },
    { SSE_OP_CVTPD2DQ,          "CVTPD2DQ",          "cvt",  SSE_CMP_EXACT,       CHK_FP,  0, 0 },
    { SSE_OP_CVTSS2SI,          "CVTSS2SI",          "cvt",  SSE_CMP_EXACT,       CHK_GPR, 0, 1 },
    { SSE_OP_CVTSD2SI,          "CVTSD2SI",          "cvt",  SSE_CMP_EXACT,       CHK_GPR, 0, 2 },
    { SSE_OP_CVTTPS2DQ,         "CVTTPS2DQ",         "cvt",  SSE_CMP_EXACT,       CHK_FP,  0, 0 },
    { SSE_OP_CVTTPD2DQ,         "CVTTPD2DQ",         "cvt",  SSE_CMP_EXACT,       CHK_FP,  0, 0 },
    { SSE_OP_CVTTSS2SI,         "CVTTSS2SI",         "cvt",  SSE_CMP_EXACT,       CHK_GPR, 0, 1 },
    { SSE_OP_CVTTSD2SI,         "CVTTSD2SI",         "cvt",  SSE_CMP_EXACT,       CHK_GPR, 0, 2 },
    { SSE_OP_CVTPI2PS,          "CVTPI2PS",          "cvt",  SSE_CMP_EXACT,       CHK_GPR, 0, 0 },
    { SSE_OP_CVTPS2PI,          "CVTPS2PI",          "cvt",  SSE_CMP_EXACT,       CHK_GPR, 0, 0 },
    /* E. Logical, Shuffles, Unpacks, Loads/Stores & Sign Masks (58..77) */
    { SSE_OP_ANDPS,             "ANDPS",             "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_ANDNPS,            "ANDNPS",            "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_ORPS,              "ORPS",              "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_XORPS,             "XORPS",             "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_SHUFPS,            "SHUFPS",            "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_SHUFPD,            "SHUFPD",            "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_UNPCKLPS,          "UNPCKLPS",          "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_UNPCKHPS,          "UNPCKHPS",          "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_UNPCKLPD,          "UNPCKLPD",          "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_UNPCKHPD,          "UNPCKHPD",          "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_MOVAPS_ALN,        "MOVAPS_ALN",        "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_MOVUPS_UNALN,      "MOVUPS_UNALN",      "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_MOVAPD_ALN,        "MOVAPD_ALN",        "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_MOVUPD_UNALN,      "MOVUPD_UNALN",      "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_MOVDQA_ALN,        "MOVDQA_ALN",        "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_MOVDQU_UNALN,      "MOVDQU_UNALN",      "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_MOVSS_MOVSD,       "MOVSS_MOVSD",       "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_MOV_HALF,          "MOV_HALF",          "mov",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_MOVMSKPS,          "MOVMSKPS",          "mov",  SSE_CMP_EXACT,       CHK_GPR, 0, 0 },
    { SSE_OP_MOVMSKPD,          "MOVMSKPD",          "mov",  SSE_CMP_EXACT,       CHK_GPR, 0, 0 },
    /* F. SSE2 128-bit Packed Integer Operations (78..97) */
    { SSE_OP_PADDB,             "PADDB",             "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PADDW,             "PADDW",             "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PADDD,             "PADDD",             "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PADDQ,             "PADDQ",             "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PADDS_SAT,         "PADDS_SAT",         "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PSUB_INT,          "PSUB_INT",          "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PSUBS_SAT,         "PSUBS_SAT",         "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PMUL_W,            "PMUL_W",            "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PMULUDQ,           "PMULUDQ",           "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PMADDWD,           "PMADDWD",           "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PSADBW,            "PSADBW",            "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PAVG,              "PAVG",              "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PMINMAX_INT,       "PMINMAX_INT",       "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PCMP_INT,          "PCMP_INT",          "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PLOGIC_INT,        "PLOGIC_INT",        "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PSHIFT_INT,        "PSHIFT_INT",        "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PACK_UNPCK,        "PACK_UNPCK",        "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_PSHUF_INT,         "PSHUF_INT",         "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    { SSE_OP_INT_XFER,          "INT_XFER",          "int",  SSE_CMP_EXACT,       CHK_GPR, 0, 0 },
    { SSE_OP_ANDPD_XORPD,       "ANDPD_XORPD",       "int",  SSE_CMP_EXACT,       CHK_INT, 0, 0 },
    /* G. MXCSR, Alignment/Exception Traps & Cross-Unit Sequences (98..107) */
    { SSE_OP_SEQ_MXCSR_RT,      "SEQ_MXCSR_RT",      "seq",  SSE_CMP_EXACT,
      SSE_CHK_MXCSR | SSE_CHK_MXCSR_MID, 0, 0 },
    { SSE_OP_SEQ_MXCSR_STICKY,  "SEQ_MXCSR_STICKY",  "seq",  SSE_CMP_EXACT,
      CHK_FP | SSE_CHK_MXCSR_MID, 0, 0 },
    { SSE_OP_SEQ_MXCSR_VS_X87CW,"SEQ_MXCSR_VS_X87CW","seq",  SSE_CMP_EXACT,
      CHK_GPR | SSE_CHK_X87, 0, 0 },
    { SSE_OP_SEQ_DAZ_FTZ,       "SEQ_DAZ_FTZ",       "seq",  SSE_CMP_EXACT,       CHK_FP,  0, 0 },
    { SSE_OP_SEQ_FAST_TRANS,    "SEQ_FAST_TRANS",    "seq",  SSE_CMP_EXACT,
      CHK_FP | SSE_CHK_MXCSR_MID, 0, 0 },
    { SSE_OP_SEQ_ALIGN_GP,      "SEQ_ALIGN_GP",      "seq",  SSE_CMP_FAULT_CHECK,
      SSE_CHK_MXCSR, 0, 0 },
    { SSE_OP_SEQ_MXCSR_RES_GP,  "SEQ_MXCSR_RES_GP",  "seq",  SSE_CMP_FAULT_CHECK,
      SSE_CHK_MXCSR, 0, 0 },
    { SSE_OP_SEQ_UNMASKED_XM,   "SEQ_UNMASKED_XM",   "seq",  SSE_CMP_FAULT_CHECK,
      SSE_CHK_MXCSR, 0, 0 },
    { SSE_OP_SEQ_X87_MF_SSE2,   "SEQ_X87_MF_SSE2",   "seq",  SSE_CMP_EXACT,
      CHK_FP | SSE_CHK_MXCSR_MID | SSE_CHK_X87, 0, 0 },
    { SSE_OP_SEQ_FXSAVE_XMM,    "SEQ_FXSAVE_XMM",    "seq",  SSE_CMP_EXACT,
      CHK_FP | SSE_CHK_MXCSR_MID, 0, 0 },
    /* H. Additional MMX/XMM Conversions, Non-Temporal/Masked Stores, Fences & Prefetch (108..116) */
    { SSE_OP_CVTTPS2PI,         "CVTTPS2PI",         "cvt",  SSE_CMP_EXACT,       CHK_GPR,   0, 0 },
    { SSE_OP_CVTPI2PD,          "CVTPI2PD",          "cvt",  SSE_CMP_EXACT,       CHK_GPR,   0, 0 },
    { SSE_OP_CVTPD2PI,          "CVTPD2PI",          "cvt",  SSE_CMP_EXACT,       CHK_GPR,   0, 0 },
    { SSE_OP_CVTTPD2PI,         "CVTTPD2PI",         "cvt",  SSE_CMP_EXACT,       CHK_GPR,   0, 0 },
    { SSE_OP_MOVNT,             "MOVNT",             "mov",  SSE_CMP_EXACT,       CHK_GPR,   0, 0 },
    { SSE_OP_MASKMOVDQU,        "MASKMOVDQU",        "mov",  SSE_CMP_EXACT,       CHK_INT,   0, 0 },
    { SSE_OP_MASKMOVQ,          "MASKMOVQ",          "mov",  SSE_CMP_EXACT,       CHK_GPR,   0, 0 },
    { SSE_OP_FENCE,             "FENCE",             "seq",  SSE_CMP_EXACT,       CHK_COMIS, 0, 0 },
    { SSE_OP_PREFETCH,          "PREFETCH",          "seq",  SSE_CMP_EXACT,       CHK_COMIS, 0, 0 },
    /* I. Memory-Operand FP, Immediate Shifts, Self-Aliasing, XMM Cache Pressure & SSE1/2 MMX (117..122) */
    { SSE_OP_MEM_FP_ARITH,          "MEM_FP_ARITH",          "fp",  SSE_CMP_EXACT, CHK_FP,    0, 0 },
    { SSE_OP_MEM_FP_CMP,            "MEM_FP_CMP",            "cmp", SSE_CMP_EXACT, CHK_COMIS, 0, 0 },
    { SSE_OP_PSHIFT_IMM,            "PSHIFT_IMM",            "int", SSE_CMP_EXACT, CHK_INT,   0, 0 },
    { SSE_OP_SHUF_ALIAS_MEM,        "SHUF_ALIAS_MEM",        "int", SSE_CMP_EXACT, CHK_INT,   0, 0 },
    { SSE_OP_SEQ_XMM_CACHE_PRESSURE,"SEQ_XMM_CACHE_PRESSURE","seq", SSE_CMP_EXACT, CHK_FP,    0, 0 },
    { SSE_OP_MMX_SSE_INT,           "MMX_SSE_INT",           "int", SSE_CMP_EXACT, CHK_GPR,   0, 0 },
    /* J. Exhaustive XMM Cache Op-Mix, Scalar Upper-Lane Preservation & Unaligned Mem Ops (123..125) */
    { SSE_OP_XMM_CACHE_ALL_OPS,     "XMM_CACHE_ALL_OPS",     "seq", SSE_CMP_EXACT, CHK_FP,    0, 0 },
    { SSE_OP_SCALAR_UPPER_PRESERVE, "SCALAR_UPPER_PRESERVE", "fp",  SSE_CMP_EXACT, CHK_FP,    0, 0 },
    { SSE_OP_UNALIGNED_MEM_OPS,     "UNALIGNED_MEM_OPS",     "mov", SSE_CMP_EXACT, CHK_INT,   0, 0 },
};

static int find_op_by_name(const char *name)
{
    for (int i = 0; i < SSE_OP_COUNT; i++) {
        if (strcmp(OP_META[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

/* ============================================================================
 * CPUID & Hardware Provenance Detection (PIC-safe on IA-32 and x86-64)
 * ============================================================================ */

static void run_cpuid(uint32_t leaf, uint32_t subleaf,
                      uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx)
{
#if defined(__i386__)
    uint32_t a, b, c, d;
    __asm__ __volatile__(
        "pushl %%ebx\n\t"
        "cpuid\n\t"
        "movl %%ebx, %1\n\t"
        "popl %%ebx\n\t"
        : "=a"(a), "=r"(b), "=c"(c), "=d"(d)
        : "a"(leaf), "c"(subleaf));
    *eax = a; *ebx = b; *ecx = c; *edx = d;
#else
    __asm__ __volatile__(
        "cpuid"
        : "=a"(*eax), "=b"(*ebx), "=c"(*ecx), "=d"(*edx)
        : "a"(leaf), "c"(subleaf));
#endif
}

static uint32_t read_fxsave_mxcsr_mask(void)
{
    _Alignas(16) uint8_t buf[512];
    memset(buf, 0, sizeof(buf));
    __asm__ __volatile__("fxsave %0" : "=m"(buf));
    uint32_t mask = 0;
    memcpy(&mask, buf + 28, 4);
    return mask ? mask : 0x0000FFBFu;
}

static void trim_spaces(char *s)
{
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) {
        s[--n] = '\0';
    }
    char *p = s;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (p != s) {
        memmove(s, p, strlen(p) + 1);
    }
}

static void detect_cpu_info(SseCpuInfo *ci)
{
    memset(ci, 0, sizeof(*ci));
    uint32_t a = 0, b = 0, c = 0, d = 0;
    run_cpuid(0, 0, &a, &b, &c, &d);
    memcpy(ci->vendor + 0, &b, 4);
    memcpy(ci->vendor + 4, &d, 4);
    memcpy(ci->vendor + 8, &c, 4);
    ci->vendor[12] = '\0';

    run_cpuid(1, 0, &a, &b, &c, &d);
    ci->raw_eax = a;
    uint32_t base_fam = (a >> 8) & 0xFu;
    uint32_t base_mod = (a >> 4) & 0xFu;
    uint32_t ext_fam  = (a >> 20) & 0xFFu;
    uint32_t ext_mod  = (a >> 16) & 0xFu;
    ci->stepping = a & 0xFu;
    ci->family = (base_fam == 0xFu) ? (base_fam + ext_fam) : base_fam;
    ci->model  = (base_fam == 0x6u || base_fam == 0xFu) ? ((ext_mod << 4) | base_mod) : base_mod;
    ci->has_sse  = (d & (1u << 25)) ? 1 : 0;
    ci->has_sse2 = (d & (1u << 26)) ? 1 : 0;
    ci->hypervisor = (c & (1u << 31)) ? 1 : 0;

    if (ci->has_sse) {
        ci->mxcsr_mask = read_fxsave_mxcsr_mask();
    }

    if (ci->hypervisor) {
        run_cpuid(0x40000000u, 0, &a, &b, &c, &d);
        memcpy(ci->hypervisor_vendor + 0, &b, 4);
        memcpy(ci->hypervisor_vendor + 4, &c, 4);
        memcpy(ci->hypervisor_vendor + 8, &d, 4);
        ci->hypervisor_vendor[12] = '\0';
        trim_spaces(ci->hypervisor_vendor);
    }

    uint32_t max_ext = 0;
    run_cpuid(0x80000000u, 0, &max_ext, &b, &c, &d);
    if (max_ext >= 0x80000004u) {
        char brand[49];
        memset(brand, 0, sizeof(brand));
        for (uint32_t i = 0; i < 3; i++) {
            run_cpuid(0x80000002u + i, 0, &a, &b, &c, &d);
            memcpy(brand + i * 16 + 0,  &a, 4);
            memcpy(brand + i * 16 + 4,  &b, 4);
            memcpy(brand + i * 16 + 8,  &c, 4);
            memcpy(brand + i * 16 + 12, &d, 4);
        }
        trim_spaces(brand);
        snprintf(ci->brand, sizeof(ci->brand), "%s", brand);
    } else {
        snprintf(ci->brand, sizeof(ci->brand), "unknown");
    }

    snprintf(ci->microcode, sizeof(ci->microcode), "unknown");
#if defined(__linux__)
    FILE *f = fopen("/proc/cpuinfo", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "microcode", 9) == 0) {
                char *colon = strchr(line, ':');
                if (colon) {
                    colon++;
                    trim_spaces(colon);
                    snprintf(ci->microcode, sizeof(ci->microcode), "%s", colon);
                    break;
                }
            }
        }
        fclose(f);
    }
    struct utsname uts;
    if (uname(&uts) == 0) {
        snprintf(ci->platform, sizeof(ci->platform), "%.16s %.16s (%.24s)",
                 uts.sysname, uts.machine, uts.release);
    } else {
        snprintf(ci->platform, sizeof(ci->platform), "Linux");
    }
#elif defined(_WIN32)
#  if defined(__x86_64__)
    snprintf(ci->platform, sizeof(ci->platform), "Windows x86_64 (MinGW-w64)");
#  else
    snprintf(ci->platform, sizeof(ci->platform), "Windows i386 (MinGW-w64)");
#  endif
#else
    snprintf(ci->platform, sizeof(ci->platform), "unknown");
#endif

    ci->is_northwood = (!ci->hypervisor &&
                        strcmp(ci->vendor, "GenuineIntel") == 0 &&
                        ci->family == 15 && ci->model == 2) ? 1 : 0;

    if (ci->is_northwood) {
        snprintf(ci->hw_class, sizeof(ci->hw_class), "p4-northwood-physical");
    } else if (ci->hypervisor) {
        snprintf(ci->hw_class, sizeof(ci->hw_class), "modern-x86-virtualized");
    } else {
        snprintf(ci->hw_class, sizeof(ci->hw_class), "modern-x86-physical");
    }
}

static void print_cpu_info(const SseCpuInfo *ci)
{
    printf("CPU_VENDOR=%s\n", ci->vendor);
    printf("CPU_BRAND=%s\n", ci->brand);
    printf("CPU_FAMILY=%u\n", ci->family);
    printf("CPU_MODEL=%u\n", ci->model);
    printf("CPU_STEPPING=%u\n", ci->stepping);
    printf("CPU_RAW_EAX=0x%08x\n", ci->raw_eax);
    printf("CPU_HAS_SSE=%d\n", ci->has_sse);
    printf("CPU_HAS_SSE2=%d\n", ci->has_sse2);
    printf("CPU_MXCSR_MASK=0x%08x\n", ci->mxcsr_mask);
    printf("CPU_HYPERVISOR=%d\n", ci->hypervisor);
    printf("CPU_HYPERVISOR_VENDOR=%s\n", ci->hypervisor_vendor[0] ? ci->hypervisor_vendor : "none");
    printf("CPU_MICROCODE=%s\n", ci->microcode);
    printf("CPU_PLATFORM=%s\n", ci->platform);
    printf("CPU_HW_CLASS=%s\n", ci->hw_class);
    printf("CPU_IS_NORTHWOOD=%d\n", ci->is_northwood);
}

/* ============================================================================
 * Raw-Bit Helpers & Deterministic SplitMix64 PRNG
 * ============================================================================ */

static uint64_t splitmix64(uint64_t *state)
{
    uint64_t z = (*state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static uint64_t fnv1a_update(uint64_t h, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= 0x100000001B3ULL;
    }
    return h;
}

static void put_u32x4(uint8_t dst[16], uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    memcpy(dst + 0,  &a, 4);
    memcpy(dst + 4,  &b, 4);
    memcpy(dst + 8,  &c, 4);
    memcpy(dst + 12, &d, 4);
}

static void put_u64x2(uint8_t dst[16], uint64_t lo, uint64_t hi)
{
    memcpy(dst + 0, &lo, 8);
    memcpy(dst + 8, &hi, 8);
}

static uint32_t get_u32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static void fmt_xmm_hex(const uint8_t v[16], char out[40])
{
    snprintf(out, 40, "%08x_%08x_%08x_%08x",
             get_u32(v + 12), get_u32(v + 8), get_u32(v + 4), get_u32(v + 0));
}

/* Raw IEEE-754 float32 edge-value bank (ZERO host FP arithmetic!) */
static const uint32_t F32_BANK[] = {
    0x00000000u, /* +0.0 */
    0x80000000u, /* -0.0 */
    0x3F800000u, /* +1.0 */
    0xBF800000u, /* -1.0 */
    0x40000000u, /* +2.0 */
    0xC0000000u, /* -2.0 */
    0x3F000000u, /* +0.5 */
    0xBF000000u, /* -0.5 */
    0x40400000u, /* +3.0 */
    0x3FC00000u, /* +1.5 (RN tie) */
    0xBFC00000u, /* -1.5 (RN tie) */
    0x40200000u, /* +2.5 (RN tie) */
    0xC0200000u, /* -2.5 (RN tie) */
    0x3EAAAAABu, /* ~1/3 */
    0x3F800001u, /* 1.0 + 1 ULP */
    0x33800000u, /* 2^-24 (half-ULP at 1.0) */
    0x00800000u, /* +min_normal (e=1) */
    0x80800000u, /* -min_normal */
    0x7F7FFFFFu, /* +max_normal (e=254) */
    0xFF7FFFFFu, /* -max_normal */
    0x00000001u, /* +min_subnormal */
    0x80000001u, /* -min_subnormal */
    0x007FFFFFu, /* +max_subnormal */
    0x807FFFFFu, /* -max_subnormal */
    0x7F800000u, /* +Inf */
    0xFF800000u, /* -Inf */
    0xFFC00000u, /* canonical indefinite QNaN */
    0x7FC12345u, /* +QNaN payload */
    0xFFC54321u, /* -QNaN payload */
    0x7F800001u, /* +SNaN */
    0xFF812345u, /* -SNaN */
    0x4EFFFFFFu, /* 2^31 - 128 (largest f32 < INT32_MAX) */
    0x4F000000u, /* +2^31 (overflows signed int32!) */
    0xCF000000u, /* -2^31 (exact INT32_MIN) */
    0xCF000001u, /* -2^31 - 256 (below INT32_MIN!) */
    /* Exact Y2KBox sse_fast exponent boundary probes */
    (24u << 23) | 0x2AAAAA,  /* e=24: just below f32 add/sub fast band [25,253] */
    (25u << 23) | 0x355555,  /* e=25: lower bound of f32 add/sub fast band */
    (64u << 23) | 0x123456,  /* e=64: just below f32 mul fast band [65,189] */
    (65u << 23) | 0x654321,  /* e=65: lower bound of f32 mul fast band */
    (189u << 23) | 0x7FFFFF, /* e=189: upper bound of f32 mul fast band */
    (190u << 23) | 0x000001, /* e=190: just above f32 mul fast band */
    (253u << 23) | 0x7FFFFF, /* e=253: upper bound of f32 add/sub fast band */
    (254u << 23) | 0x000001, /* e=254: just above f32 add/sub fast band */
};
#define F32_BANK_N (sizeof(F32_BANK) / sizeof(F32_BANK[0]))

/* Raw IEEE-754 float64 edge-value bank */
static const uint64_t F64_BANK[] = {
    0x0000000000000000ULL, /* +0.0 */
    0x8000000000000000ULL, /* -0.0 */
    0x3FF0000000000000ULL, /* +1.0 */
    0xBFF0000000000000ULL, /* -1.0 */
    0x4000000000000000ULL, /* +2.0 */
    0xC000000000000000ULL, /* -2.0 */
    0x3FE0000000000000ULL, /* +0.5 */
    0xBFE0000000000000ULL, /* -0.5 */
    0x4008000000000000ULL, /* +3.0 */
    0x3FF8000000000000ULL, /* +1.5 */
    0xBFF8000000000000ULL, /* -1.5 */
    0x4004000000000000ULL, /* +2.5 */
    0xC004000000000000ULL, /* -2.5 */
    0x3FD5555555555555ULL, /* ~1/3 */
    0x3FF0000000000001ULL, /* 1.0 + 1 ULP */
    0x3CA0000000000000ULL, /* 2^-53 (half-ULP at 1.0) */
    0x0010000000000000ULL, /* +min_normal (e=1) */
    0x8010000000000000ULL, /* -min_normal */
    0x7FEFFFFFFFFFFFFFULL, /* +max_normal (e=2046) */
    0xFFEFFFFFFFFFFFFFULL, /* -max_normal */
    0x0000000000000001ULL, /* +min_subnormal */
    0x8000000000000001ULL, /* -min_subnormal */
    0x000FFFFFFFFFFFFFULL, /* +max_subnormal */
    0x800FFFFFFFFFFFFFULL, /* -max_subnormal */
    0x7FF0000000000000ULL, /* +Inf */
    0xFFF0000000000000ULL, /* -Inf */
    0xFFF8000000000000ULL, /* canonical indefinite QNaN */
    0x7FF8123456789ABCULL, /* +QNaN payload */
    0xFFF8FEDCBA987654ULL, /* -QNaN payload */
    0x7FF0000000000001ULL, /* +SNaN */
    0xFFF0123456789ABCULL, /* -SNaN */
    0x41DFFFFFFFC00000ULL, /* +2^31 - 1 (exact INT32_MAX) */
    0x41DFFFFFFFE00000ULL, /* +2^31 - 0.5 (rounds to 2^31 in RN -> overflow!) */
    0x41E0000000000000ULL, /* +2^31 (overflows int32) */
    0xC1E0000000000000ULL, /* -2^31 (exact INT32_MIN) */
    0xC1E0000000100000ULL, /* -2^31 - 0.5 (RN rounds to -2^31, RD overflows!) */
    0xC1E0000000200000ULL, /* -2^31 - 1 (below INT32_MIN) */
    /* Exact Y2KBox sse_fast exponent boundary probes */
    (53ULL << 52) | 0x5555555555555ULL,   /* e=53: below f64 add/sub fast [54,2044] */
    (54ULL << 52) | 0xAAAAAAAAAAAAAULL,   /* e=54: lower bound f64 add/sub fast */
    (513ULL << 52) | 0x123456789ABCDULL,  /* e=513: below f64 mul fast [514,1533] */
    (514ULL << 52) | 0xFEDCBA9876543ULL,  /* e=514: lower bound f64 mul fast */
    (1533ULL << 52) | 0xFFFFFFFFFFFFFULL, /* e=1533: upper bound f64 mul fast */
    (1534ULL << 52) | 0x0000000000001ULL, /* e=1534: above f64 mul fast */
    (2044ULL << 52) | 0xFFFFFFFFFFFFFULL, /* e=2044: upper bound f64 add/sub fast */
    (2045ULL << 52) | 0x0000000000001ULL, /* e=2045: above f64 add/sub fast */
};
#define F64_BANK_N (sizeof(F64_BANK) / sizeof(F64_BANK[0]))

static const uint32_t RC_MODES[4] = {
    SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_RN,
    SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_DOWN,
    SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_UP,
    SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_ZERO,
};

static const uint32_t DAZ_FTZ_MODES[4] = {
    SSE_MXCSR_DEFAULT,
    SSE_MXCSR_DEFAULT | SSE_MXCSR_DAZ,
    SSE_MXCSR_DEFAULT | SSE_MXCSR_FTZ,
    SSE_MXCSR_DEFAULT | SSE_MXCSR_DAZ | SSE_MXCSR_FTZ,
};

/* ============================================================================
 * Test Case Builder
 * ============================================================================ */

typedef struct CaseVec {
    SseTestCase *items;
    size_t       count;
    size_t       cap;
    uint32_t     next_id;
    int          op_filter;     /* -1 = all */
    int64_t      case_id_filter;/* -1 = all */
} CaseVec;

static void cv_init(CaseVec *v, int op_filter, int64_t case_id_filter)
{
    memset(v, 0, sizeof(*v));
    v->op_filter = op_filter;
    v->case_id_filter = case_id_filter;
}

static void cv_free(CaseVec *v)
{
    free(v->items);
    memset(v, 0, sizeof(*v));
}

static void cv_push(CaseVec *v, const SseTestCase *src)
{
    SseTestCase tc = *src;
    tc.case_id = v->next_id++;
    if (v->op_filter >= 0 && (int)tc.op_id != v->op_filter) {
        return;
    }
    if (v->case_id_filter >= 0 && (int64_t)tc.case_id != v->case_id_filter) {
        return;
    }
    if (v->count == v->cap) {
        size_t ncap = v->cap ? v->cap * 2 : 4096;
        SseTestCase *p = (SseTestCase *)realloc(v->items, ncap * sizeof(SseTestCase));
        if (!p) {
            fprintf(stderr, "sse_verify: out of memory\n");
            exit(1);
        }
        v->items = p;
        v->cap = ncap;
    }
    v->items[v->count++] = tc;
}

static SseTestCase make_base_case(SseOpId op, uint16_t flags, uint32_t mxcsr, uint16_t extra)
{
    SseTestCase tc;
    memset(&tc, 0, sizeof(tc));
    tc.op_id = (uint16_t)op;
    tc.flags = flags;
    tc.mxcsr = mxcsr;
    tc.x87_cw = 0x037Fu;
    tc.extra = extra;
    return tc;
}

static uint32_t rand_f32(uint64_t *rng, bool bias_fast)
{
    uint64_t r = splitmix64(rng);
    unsigned bucket = (unsigned)(r & 15u);
    if (bias_fast && bucket < 8u) {
        /* Safe fast-path exponent band [65, 189] */
        uint32_t sign = (uint32_t)((r >> 63) << 31);
        uint32_t exp  = 65u + (uint32_t)((r >> 32) % 125u);
        uint32_t frac = (uint32_t)((r >> 8) & 0x7FFFFFu);
        return sign | (exp << 23) | frac;
    }
    if (bucket < 4u) {
        return F32_BANK[(r >> 8) % F32_BANK_N];
    }
    if (bucket < 10u) {
        /* Normal float across full exponent range [1, 254] */
        uint32_t sign = (uint32_t)((r >> 63) << 31);
        uint32_t exp  = 1u + (uint32_t)((r >> 32) % 254u);
        uint32_t frac = (uint32_t)((r >> 8) & 0x7FFFFFu);
        return sign | (exp << 23) | frac;
    }
    if (bucket < 13u) {
        /* Subnormal */
        uint32_t sign = (uint32_t)((r >> 63) << 31);
        uint32_t frac = 1u + (uint32_t)((r >> 8) % 0x7FFFFFu);
        return sign | frac;
    }
    return (uint32_t)(r >> 16);
}

static uint64_t rand_f64(uint64_t *rng, bool bias_fast)
{
    uint64_t r = splitmix64(rng);
    unsigned bucket = (unsigned)(r & 15u);
    if (bias_fast && bucket < 8u) {
        /* Safe fast-path exponent band [514, 1533] */
        uint64_t sign = (r & (1ULL << 63));
        uint64_t exp  = 514ULL + ((r >> 32) % 1020ULL);
        uint64_t frac = splitmix64(rng) & 0x000FFFFFFFFFFFFFULL;
        return sign | (exp << 52) | frac;
    }
    if (bucket < 4u) {
        return F64_BANK[(r >> 8) % F64_BANK_N];
    }
    if (bucket < 10u) {
        uint64_t sign = (r & (1ULL << 63));
        uint64_t exp  = 1ULL + ((r >> 32) % 2046ULL);
        uint64_t frac = splitmix64(rng) & 0x000FFFFFFFFFFFFFULL;
        return sign | (exp << 52) | frac;
    }
    if (bucket < 13u) {
        uint64_t sign = (r & (1ULL << 63));
        uint64_t frac = 1ULL + (splitmix64(rng) % 0x000FFFFFFFFFFFFFULL);
        return sign | frac;
    }
    return splitmix64(rng);
}

static void fill_rand_f32x4(uint8_t dst[16], uint64_t *rng, bool bias_fast)
{
    put_u32x4(dst, rand_f32(rng, bias_fast), rand_f32(rng, bias_fast),
              rand_f32(rng, bias_fast), rand_f32(rng, bias_fast));
}

static void fill_rand_f64x2(uint8_t dst[16], uint64_t *rng, bool bias_fast)
{
    put_u64x2(dst, rand_f64(rng, bias_fast), rand_f64(rng, bias_fast));
}

static uint32_t rand_f32_safe_fast(uint64_t *rng, bool is_mul)
{
    uint64_t r = splitmix64(rng);
    if ((r & 31u) == 0u) {
        return (uint32_t)((r >> 63) << 31); /* +/-0.0 is also safe-band eligible */
    }
    uint32_t lo = is_mul ? 65u : 25u;
    uint32_t hi = is_mul ? 189u : 253u;
    uint32_t sign = (uint32_t)((r >> 63) << 31);
    uint32_t exp  = lo + (uint32_t)((r >> 32) % (hi - lo + 1u));
    uint32_t frac = (uint32_t)((r >> 8) & 0x7FFFFFu);
    return sign | (exp << 23) | frac;
}

static uint64_t rand_f64_safe_fast(uint64_t *rng, bool is_mul)
{
    uint64_t r = splitmix64(rng);
    if ((r & 31u) == 0u) {
        return (r & (1ULL << 63)); /* +/-0.0 is also safe-band eligible */
    }
    uint64_t lo = is_mul ? 514ULL : 54ULL;
    uint64_t hi = is_mul ? 1533ULL : 2044ULL;
    uint64_t sign = (r & (1ULL << 63));
    uint64_t exp  = lo + ((r >> 32) % (hi - lo + 1ULL));
    uint64_t frac = splitmix64(rng) & 0x000FFFFFFFFFFFFFULL;
    return sign | (exp << 52) | frac;
}

static void fill_rand_f32x4_safe_fast(uint8_t dst[16], uint64_t *rng, bool is_mul)
{
    put_u32x4(dst, rand_f32_safe_fast(rng, is_mul), rand_f32_safe_fast(rng, is_mul),
              rand_f32_safe_fast(rng, is_mul), rand_f32_safe_fast(rng, is_mul));
}

static void fill_rand_f64x2_safe_fast(uint8_t dst[16], uint64_t *rng, bool is_mul)
{
    put_u64x2(dst, rand_f64_safe_fast(rng, is_mul), rand_f64_safe_fast(rng, is_mul));
}

static void fill_rand_bytes16(uint8_t dst[16], uint64_t *rng)
{
    uint64_t lo = splitmix64(rng);
    uint64_t hi = splitmix64(rng);
    put_u64x2(dst, lo, hi);
}

/* Directed corpus generation covering every SSE/SSE2 category & edge case */
static void generate_directed(CaseVec *cv)
{
    /* --------------------------------------------------------------------
     * A. 12 Native Host-SSE2 Fast-Path Arithmetic Ops (0..11)
     * -------------------------------------------------------------------- */
    const uint32_t f32_pairs[][2] = {
        /* Signed zero & cancellation */
        { 0x00000000u, 0x00000000u },
        { 0x00000000u, 0x80000000u },
        { 0x80000000u, 0x00000000u },
        { 0x80000000u, 0x80000000u },
        { 0x3F800000u, 0xBF800000u }, /* +1, -1 */
        { 0x3F800000u, 0x3F800000u }, /* +1, +1 */
        /* Rounding tie & half-ULP */
        { 0x3F800000u, 0x33800000u }, /* 1.0 + 2^-24 */
        { 0x3F800001u, 0x33800000u }, /* (1+ulp) + 2^-24 */
        { 0xBF800000u, 0xB3800000u }, /* -1.0 + -2^-24 */
        { 0x3EAAAAABu, 0x40400000u }, /* (1/3) * 3.0 */
        /* Overflow / underflow / subnormals */
        { 0x7F7FFFFFu, 0x7F7FFFFFu }, /* max + max -> Inf */
        { 0x7F7FFFFFu, 0x40000000u }, /* max * 2 -> Inf */
        { 0x00800000u, 0x3F000000u }, /* min_normal * 0.5 -> subnormal */
        { 0x00000001u, 0x00000001u }, /* min_sub + min_sub / min_sub * min_sub */
        { 0x007FFFFFu, 0x00000001u }, /* max_sub + min_sub -> min_normal */
        { 0x00800000u, 0x007FFFFFu }, /* min_normal - max_sub -> min_sub */
        /* Infinities & NaNs (payload & SNaN ordering!) */
        { 0x7F800000u, 0xFF800000u }, /* +Inf, -Inf */
        { 0x7F800000u, 0x00000000u }, /* +Inf, +0 */
        { 0x7FC12345u, 0xFFC54321u }, /* QNaN1, QNaN2 -> must preserve first NaN */
        { 0x7F800001u, 0xFFC54321u }, /* SNaN, QNaN -> quieted SNaN + IE */
        { 0x7FC12345u, 0xFF812345u }, /* QNaN, SNaN -> first QNaN + IE */
        { 0x3F800000u, 0xFF812345u }, /* normal, SNaN -> quieted SNaN + IE */
        { 0x7F800001u, 0x3F800000u }, /* SNaN, normal -> quieted SNaN + IE */
        /* Exact Y2KBox sse_fast exponent boundary probes (e=24/25, 64/65, 189/190, 253/254) */
        { (24u << 23) | 0x2AAAAA, (24u << 23) | 0x555555 },
        { (25u << 23) | 0x355555, (25u << 23) | 0x1AAAAA },
        { (64u << 23) | 0x123456, (64u << 23) | 0x654321 },
        { (65u << 23) | 0x654321, (65u << 23) | 0x123456 },
        { (189u << 23) | 0x7FFFFF, (189u << 23) | 0x7FFFFF },
        { (190u << 23) | 0x000001, (190u << 23) | 0x000001 },
        { (253u << 23) | 0x7FFFFF, (253u << 23) | 0x7FFFFF },
        { (254u << 23) | 0x000001, (254u << 23) | 0x000001 },
        /* Safe fast-path middle band */
        { 0x42F6E979u, 0xC1480000u }, /* 123.456, -12.5 */
        { 0x3F3504F3u, 0x3F3504F3u }, /* sqrt(0.5), sqrt(0.5) */
    };
    const size_t n_f32p = sizeof(f32_pairs) / sizeof(f32_pairs[0]);

    for (SseOpId op = SSE_OP_ADDPS; op <= SSE_OP_MULSS; op++) {
        for (size_t i = 0; i < n_f32p; i++) {
            uint32_t a0 = f32_pairs[i][0], b0 = f32_pairs[i][1];
            uint32_t a1 = f32_pairs[(i + 5) % n_f32p][0];
            uint32_t b1 = f32_pairs[(i + 5) % n_f32p][1];
            uint32_t a2 = f32_pairs[(i + 11) % n_f32p][0];
            uint32_t b2 = f32_pairs[(i + 11) % n_f32p][1];
            uint32_t a3 = f32_pairs[(i + 17) % n_f32p][0];
            uint32_t b3 = f32_pairs[(i + 17) % n_f32p][1];
            /* Test with BOTH PE=1 (fast-path eligible!) and PE=0 (slow-path) */
            const uint32_t mxs[] = {
                SSE_MXCSR_DEFAULT | SSE_MXCSR_PE,
                SSE_MXCSR_DEFAULT,
                SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_DOWN,
                SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_UP,
                SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_ZERO,
            };
            for (size_t m = 0; m < sizeof(mxs) / sizeof(mxs[0]); m++) {
                SseTestCase tc = make_base_case(op, SSE_CASE_DIRECTED, mxs[m], 0);
                /* Put distinct sentinel upper lanes for scalar ops to verify preservation */
                if (OP_META[op].is_scalar == 1) {
                    put_u32x4(tc.op_a, a0, 0xDEADBEEFu, 0xCAFEBABEu, 0x13579BDFu);
                    put_u32x4(tc.op_b, b0, 0xA5A5A5A5u, 0x5A5A5A5Au, 0x0F0F0F0Fu);
                } else {
                    put_u32x4(tc.op_a, a0, a1, a2, a3);
                    put_u32x4(tc.op_b, b0, b1, b2, b3);
                }
                cv_push(cv, &tc);
            }
        }
    }

    const uint64_t f64_pairs[][2] = {
        { 0x0000000000000000ULL, 0x0000000000000000ULL },
        { 0x0000000000000000ULL, 0x8000000000000000ULL },
        { 0x8000000000000000ULL, 0x0000000000000000ULL },
        { 0x8000000000000000ULL, 0x8000000000000000ULL },
        { 0x3FF0000000000000ULL, 0xBFF0000000000000ULL },
        { 0x3FF0000000000000ULL, 0x3CA0000000000000ULL },
        { 0x3FF0000000000001ULL, 0x3CA0000000000000ULL },
        { 0xBFF0000000000000ULL, 0xBCA0000000000000ULL },
        { 0x3FD5555555555555ULL, 0x4008000000000000ULL },
        { 0x7FEFFFFFFFFFFFFFULL, 0x7FEFFFFFFFFFFFFFULL },
        { 0x7FEFFFFFFFFFFFFFULL, 0x4000000000000000ULL },
        { 0x0010000000000000ULL, 0x3FE0000000000000ULL },
        { 0x0000000000000001ULL, 0x0000000000000001ULL },
        { 0x000FFFFFFFFFFFFFULL, 0x0000000000000001ULL },
        { 0x0010000000000000ULL, 0x000FFFFFFFFFFFFFULL },
        { 0x7FF0000000000000ULL, 0xFFF0000000000000ULL },
        { 0x7FF0000000000000ULL, 0x0000000000000000ULL },
        { 0x7FF8123456789ABCULL, 0xFFF8FEDCBA987654ULL },
        { 0x7FF0000000000001ULL, 0xFFF8FEDCBA987654ULL },
        { 0x7FF8123456789ABCULL, 0xFFF0123456789ABCULL },
        { 0x3FF0000000000000ULL, 0xFFF0123456789ABCULL },
        { 0x7FF0000000000001ULL, 0x3FF0000000000000ULL },
        /* Exact Y2KBox sse_fast f64 exponent boundary probes */
        { (53ULL << 52) | 0x5555555555555ULL, (53ULL << 52) | 0xAAAAAAAAAAAAAULL },
        { (54ULL << 52) | 0xAAAAAAAAAAAAAULL, (54ULL << 52) | 0x5555555555555ULL },
        { (513ULL << 52) | 0x123456789ABCDULL, (513ULL << 52) | 0xFEDCBA9876543ULL },
        { (514ULL << 52) | 0xFEDCBA9876543ULL, (514ULL << 52) | 0x123456789ABCDULL },
        { (1533ULL << 52) | 0xFFFFFFFFFFFFFULL, (1533ULL << 52) | 0xFFFFFFFFFFFFFULL },
        { (1534ULL << 52) | 0x0000000000001ULL, (1534ULL << 52) | 0x0000000000001ULL },
        { (2044ULL << 52) | 0xFFFFFFFFFFFFFULL, (2044ULL << 52) | 0xFFFFFFFFFFFFFULL },
        { (2045ULL << 52) | 0x0000000000001ULL, (2045ULL << 52) | 0x0000000000001ULL },
        /* Safe fast-path middle band */
        { 0x405EDD2F1A9FBE77ULL, 0xC029000000000000ULL },
        { 0x3FE6A09E667F3BCDULL, 0x3FE6A09E667F3BCDULL },
    };
    const size_t n_f64p = sizeof(f64_pairs) / sizeof(f64_pairs[0]);

    for (SseOpId op = SSE_OP_ADDPD; op <= SSE_OP_MULSD; op++) {
        for (size_t i = 0; i < n_f64p; i++) {
            uint64_t a0 = f64_pairs[i][0], b0 = f64_pairs[i][1];
            uint64_t a1 = f64_pairs[(i + 7) % n_f64p][0];
            uint64_t b1 = f64_pairs[(i + 7) % n_f64p][1];
            const uint32_t mxs[] = {
                SSE_MXCSR_DEFAULT | SSE_MXCSR_PE,
                SSE_MXCSR_DEFAULT,
                SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_DOWN,
                SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_UP,
                SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_ZERO,
            };
            for (size_t m = 0; m < sizeof(mxs) / sizeof(mxs[0]); m++) {
                SseTestCase tc = make_base_case(op, SSE_CASE_DIRECTED, mxs[m], 0);
                if (OP_META[op].is_scalar == 2) {
                    put_u64x2(tc.op_a, a0, 0xDEADBEEFCAFEBABEULL);
                    put_u64x2(tc.op_b, b0, 0xA5A5A5A55A5A5A5AULL);
                } else {
                    put_u64x2(tc.op_a, a0, a1);
                    put_u64x2(tc.op_b, b0, b1);
                }
                cv_push(cv, &tc);
            }
        }
    }

    /* Dedicated directed native-fast-path batch: every lane of both operands is
     * strictly inside Y2KBox's sse_fast safe band with MXCSR = 0x1F80 | PE so all
     * 12 native host-SSE2 fast-path ops are heavily exercised on exact boundaries,
     * signed zeros, rounding ties, and opposite-sign cancellation. */
    const uint32_t f32_safe_add[][2] = {
        { 0x00000000u, 0x00000000u },
        { 0x00000000u, 0x80000000u },
        { 0x80000000u, 0x80000000u },
        { 0x3F800000u, 0xBF800000u },
        { 0x3F800000u, 0x33800000u },
        { 0x3F800001u, 0x33800000u },
        { 0xBF800000u, 0xB3800000u },
        { 0x3EAAAAABu, 0x40400000u },
        { 0x42F6E979u, 0xC1480000u },
        { 0x3F3504F3u, 0x3F3504F3u },
        { (25u << 23) | 0x000000u, (25u << 23) | 0x000001u },
        { (25u << 23) | 0x355555u, (25u << 23) | 0x1AAAAAu },
        { (65u << 23) | 0x654321u, (65u << 23) | 0x123456u },
        { (189u << 23) | 0x7FFFFFu, (189u << 23) | 0x7FFFFFu },
        { (253u << 23) | 0x7FFFFFu, (253u << 23) | 0x000001u },
        { (253u << 23) | 0x7FFFFFu, 0x80000000u | (253u << 23) | 0x7FFFFFu },
    };
    const uint32_t f32_safe_mul[][2] = {
        { 0x00000000u, 0x3F800000u },
        { 0x80000000u, 0xBF800000u },
        { 0x3F800000u, 0xBF800000u },
        { 0x3F800001u, 0x3F800001u },
        { 0x3EAAAAABu, 0x40400000u },
        { 0x42F6E979u, 0xC1480000u },
        { 0x3F3504F3u, 0xBF3504F3u },
        { 0x40490FDBu, 0x3E800000u },
        { (65u << 23) | 0x000000u, (65u << 23) | 0x000001u },
        { (65u << 23) | 0x654321u, (65u << 23) | 0x123456u },
        { (100u << 23) | 0x2AAAAA, (150u << 23) | 0x555555 },
        { (127u << 23) | 0x7FFFFF, (127u << 23) | 0x7FFFFF },
        { (189u << 23) | 0x000001, (65u << 23) | 0x7FFFFF },
        { (189u << 23) | 0x7FFFFF, (189u << 23) | 0x7FFFFF },
        { 0x80000000u | (189u << 23) | 0x7FFFFF, (189u << 23) | 0x555555 },
        { 0x80000000u | (65u << 23) | 0x123456, 0x80000000u | (189u << 23) | 0x654321 },
    };
    const size_t n_f32s = sizeof(f32_safe_add) / sizeof(f32_safe_add[0]);
    for (SseOpId op = SSE_OP_ADDPS; op <= SSE_OP_MULSS; op++) {
        bool is_mul = (op == SSE_OP_MULPS || op == SSE_OP_MULSS);
        const uint32_t (*tbl)[2] = is_mul ? f32_safe_mul : f32_safe_add;
        for (size_t i = 0; i < n_f32s; i++) {
            SseTestCase tc = make_base_case(op, SSE_CASE_DIRECTED,
                                            SSE_MXCSR_DEFAULT | SSE_MXCSR_PE, 0);
            if (OP_META[op].is_scalar == 1) {
                put_u32x4(tc.op_a, tbl[i][0], 0xDEADBEEFu, 0xCAFEBABEu, 0x13579BDFu);
                put_u32x4(tc.op_b, tbl[i][1], 0xA5A5A5A5u, 0x5A5A5A5Au, 0x0F0F0F0Fu);
            } else {
                put_u32x4(tc.op_a, tbl[i][0], tbl[(i + 3) % n_f32s][0],
                          tbl[(i + 7) % n_f32s][0], tbl[(i + 11) % n_f32s][0]);
                put_u32x4(tc.op_b, tbl[i][1], tbl[(i + 3) % n_f32s][1],
                          tbl[(i + 7) % n_f32s][1], tbl[(i + 11) % n_f32s][1]);
            }
            cv_push(cv, &tc);
        }
    }

    const uint64_t f64_safe_add[][2] = {
        { 0x0000000000000000ULL, 0x0000000000000000ULL },
        { 0x0000000000000000ULL, 0x8000000000000000ULL },
        { 0x8000000000000000ULL, 0x8000000000000000ULL },
        { 0x3FF0000000000000ULL, 0xBFF0000000000000ULL },
        { 0x3FF0000000000000ULL, 0x3CA0000000000000ULL },
        { 0x3FF0000000000001ULL, 0x3CA0000000000000ULL },
        { 0xBFF0000000000000ULL, 0xBCA0000000000000ULL },
        { 0x3FD5555555555555ULL, 0x4008000000000000ULL },
        { 0x405EDD2F1A9FBE77ULL, 0xC029000000000000ULL },
        { 0x3FE6A09E667F3BCDULL, 0x3FE6A09E667F3BCDULL },
        { (54ULL << 52) | 0x0000000000000ULL, (54ULL << 52) | 0x0000000000001ULL },
        { (54ULL << 52) | 0xAAAAAAAAAAAAAULL, (54ULL << 52) | 0x5555555555555ULL },
        { (514ULL << 52) | 0xFEDCBA9876543ULL, (514ULL << 52) | 0x123456789ABCDULL },
        { (1533ULL << 52) | 0xFFFFFFFFFFFFFULL, (1533ULL << 52) | 0xFFFFFFFFFFFFFULL },
        { (2044ULL << 52) | 0xFFFFFFFFFFFFFULL, (2044ULL << 52) | 0x0000000000001ULL },
        { (2044ULL << 52) | 0xFFFFFFFFFFFFFULL, 0x8000000000000000ULL | (2044ULL << 52) | 0xFFFFFFFFFFFFFULL },
    };
    const uint64_t f64_safe_mul[][2] = {
        { 0x0000000000000000ULL, 0x3FF0000000000000ULL },
        { 0x8000000000000000ULL, 0xBFF0000000000000ULL },
        { 0x3FF0000000000000ULL, 0xBFF0000000000000ULL },
        { 0x3FF0000000000001ULL, 0x3FF0000000000001ULL },
        { 0x3FD5555555555555ULL, 0x4008000000000000ULL },
        { 0x405EDD2F1A9FBE77ULL, 0xC029000000000000ULL },
        { 0x3FE6A09E667F3BCDULL, 0xBFE6A09E667F3BCDULL },
        { 0x400921FB54442D18ULL, 0x3FD0000000000000ULL },
        { (514ULL << 52) | 0x0000000000000ULL, (514ULL << 52) | 0x0000000000001ULL },
        { (514ULL << 52) | 0xFEDCBA9876543ULL, (514ULL << 52) | 0x123456789ABCDULL },
        { (800ULL << 52) | 0x5555555555555ULL, (1200ULL << 52) | 0xAAAAAAAAAAAAAULL },
        { (1023ULL << 52) | 0xFFFFFFFFFFFFFULL, (1023ULL << 52) | 0xFFFFFFFFFFFFFULL },
        { (1533ULL << 52) | 0x0000000000001ULL, (514ULL << 52) | 0xFFFFFFFFFFFFFULL },
        { (1533ULL << 52) | 0xFFFFFFFFFFFFFULL, (1533ULL << 52) | 0xFFFFFFFFFFFFFULL },
        { 0x8000000000000000ULL | (1533ULL << 52) | 0xFFFFFFFFFFFFFULL, (1533ULL << 52) | 0x5555555555555ULL },
        { 0x8000000000000000ULL | (514ULL << 52) | 0x123456789ABCDULL, 0x8000000000000000ULL | (1533ULL << 52) | 0xFEDCBA9876543ULL },
    };
    const size_t n_f64s = sizeof(f64_safe_add) / sizeof(f64_safe_add[0]);
    for (SseOpId op = SSE_OP_ADDPD; op <= SSE_OP_MULSD; op++) {
        bool is_mul = (op == SSE_OP_MULPD || op == SSE_OP_MULSD);
        const uint64_t (*tbl)[2] = is_mul ? f64_safe_mul : f64_safe_add;
        for (size_t i = 0; i < n_f64s; i++) {
            SseTestCase tc = make_base_case(op, SSE_CASE_DIRECTED,
                                            SSE_MXCSR_DEFAULT | SSE_MXCSR_PE, 0);
            if (OP_META[op].is_scalar == 2) {
                put_u64x2(tc.op_a, tbl[i][0], 0xDEADBEEFCAFEBABEULL);
                put_u64x2(tc.op_b, tbl[i][1], 0xA5A5A5A55A5A5A5AULL);
            } else {
                put_u64x2(tc.op_a, tbl[i][0], tbl[(i + 5) % n_f64s][0]);
                put_u64x2(tc.op_b, tbl[i][1], tbl[(i + 5) % n_f64s][1]);
            }
            cv_push(cv, &tc);
        }
    }

    /* --------------------------------------------------------------------
     * B. Div, Sqrt, Min/Max & 12-bit Approx (12..31)
     * -------------------------------------------------------------------- */
    for (SseOpId op = SSE_OP_DIVPS; op <= SSE_OP_MAXSD; op++) {
        bool is_f64 = (op == SSE_OP_DIVPD || op == SSE_OP_DIVSD ||
                       op == SSE_OP_SQRTPD || op == SSE_OP_SQRTSD ||
                       op == SSE_OP_MINPD || op == SSE_OP_MINSD ||
                       op == SSE_OP_MAXPD || op == SSE_OP_MAXSD);
        bool is_unary = (op >= SSE_OP_SQRTPS && op <= SSE_OP_SQRTSD);
        if (!is_f64) {
            for (size_t i = 0; i < (is_unary ? F32_BANK_N : n_f32p); i++) {
                for (size_t r = 0; r < 4; r++) {
                    SseTestCase tc = make_base_case(op, SSE_CASE_DIRECTED, RC_MODES[r], 0);
                    if (is_unary) {
                        uint32_t v = F32_BANK[i];
                        if (OP_META[op].is_scalar == 1) {
                            put_u32x4(tc.op_a, 0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u);
                            put_u32x4(tc.op_b, v, 0xAAAAAAAAu, 0xBBBBBBBBu, 0xCCCCCCCCu);
                        } else {
                            put_u32x4(tc.op_a, v, F32_BANK[(i + 3) % F32_BANK_N],
                                      F32_BANK[(i + 9) % F32_BANK_N], F32_BANK[(i + 17) % F32_BANK_N]);
                        }
                    } else {
                        uint32_t a0 = f32_pairs[i][0], b0 = f32_pairs[i][1];
                        if (OP_META[op].is_scalar == 1) {
                            put_u32x4(tc.op_a, a0, 0xDEADBEEFu, 0xCAFEBABEu, 0x13579BDFu);
                            put_u32x4(tc.op_b, b0, 0xA5A5A5A5u, 0x5A5A5A5Au, 0x0F0F0F0Fu);
                        } else {
                            put_u32x4(tc.op_a, a0, f32_pairs[(i + 4) % n_f32p][0],
                                      f32_pairs[(i + 8) % n_f32p][0], f32_pairs[(i + 12) % n_f32p][0]);
                            put_u32x4(tc.op_b, b0, f32_pairs[(i + 4) % n_f32p][1],
                                      f32_pairs[(i + 8) % n_f32p][1], f32_pairs[(i + 12) % n_f32p][1]);
                        }
                    }
                    cv_push(cv, &tc);
                }
            }
        } else {
            for (size_t i = 0; i < (is_unary ? F64_BANK_N : n_f64p); i++) {
                for (size_t r = 0; r < 4; r++) {
                    SseTestCase tc = make_base_case(op, SSE_CASE_DIRECTED, RC_MODES[r], 0);
                    if (is_unary) {
                        uint64_t v = F64_BANK[i];
                        if (OP_META[op].is_scalar == 2) {
                            put_u64x2(tc.op_a, 0x1111111122222222ULL, 0xDEADBEEFCAFEBABEULL);
                            put_u64x2(tc.op_b, v, 0xA5A5A5A55A5A5A5AULL);
                        } else {
                            put_u64x2(tc.op_a, v, F64_BANK[(i + 5) % F64_BANK_N]);
                        }
                    } else {
                        uint64_t a0 = f64_pairs[i][0], b0 = f64_pairs[i][1];
                        if (OP_META[op].is_scalar == 2) {
                            put_u64x2(tc.op_a, a0, 0xDEADBEEFCAFEBABEULL);
                            put_u64x2(tc.op_b, b0, 0xA5A5A5A55A5A5A5AULL);
                        } else {
                            put_u64x2(tc.op_a, a0, f64_pairs[(i + 6) % n_f64p][0]);
                            put_u64x2(tc.op_b, b0, f64_pairs[(i + 6) % n_f64p][1]);
                        }
                    }
                    cv_push(cv, &tc);
                }
            }
        }
    }

    /* RCPPS/RCPSS/RSQRTPS/RSQRTSS (28..31) */
    for (SseOpId op = SSE_OP_RCPPS; op <= SSE_OP_RSQRTSS; op++) {
        for (size_t i = 0; i < F32_BANK_N; i++) {
            SseTestCase tc = make_base_case(op, SSE_CASE_DIRECTED, SSE_MXCSR_DEFAULT, 0);
            uint32_t v = F32_BANK[i];
            if (OP_META[op].is_scalar == 1) {
                put_u32x4(tc.op_a, 0x11223344u, 0xDEADBEEFu, 0xCAFEBABEu, 0x55667788u);
                put_u32x4(tc.op_b, v, 0x99AABBCCu, 0xDDEEFF00u, 0x12345678u);
            } else {
                put_u32x4(tc.op_a, v, F32_BANK[(i + 2) % F32_BANK_N],
                          F32_BANK[(i + 7) % F32_BANK_N], F32_BANK[(i + 15) % F32_BANK_N]);
            }
            cv_push(cv, &tc);
        }
    }

    /* --------------------------------------------------------------------
     * C. Comparisons: CMPPS/SS/PD/SD (all 8 preds) & COMIS/UCOMIS (32..39)
     * -------------------------------------------------------------------- */
    const uint32_t cmp32[][2] = {
        { 0x3F800000u, 0x40000000u }, /* 1 < 2 */
        { 0x40000000u, 0x40000000u }, /* 2 == 2 */
        { 0x40000000u, 0x3F800000u }, /* 2 > 1 */
        { 0x00000000u, 0x80000000u }, /* +0 == -0 */
        { 0x80000000u, 0x00000000u }, /* -0 == +0 */
        { 0x7F800000u, 0xFF800000u }, /* +Inf > -Inf */
        { 0x7FC12345u, 0x3F800000u }, /* QNaN vs 1 */
        { 0x3F800000u, 0xFFC54321u }, /* 1 vs QNaN */
        { 0x7F800001u, 0x3F800000u }, /* SNaN vs 1 */
        { 0x3F800000u, 0xFF812345u }, /* 1 vs SNaN */
        { 0x7FC12345u, 0xFFC54321u }, /* QNaN vs QNaN */
        { 0x00000001u, 0x00000000u }, /* subnormal vs +0 (DAZ check!) */
    };
    const uint64_t cmp64[][2] = {
        { 0x3FF0000000000000ULL, 0x4000000000000000ULL },
        { 0x4000000000000000ULL, 0x4000000000000000ULL },
        { 0x4000000000000000ULL, 0x3FF0000000000000ULL },
        { 0x0000000000000000ULL, 0x8000000000000000ULL },
        { 0x8000000000000000ULL, 0x0000000000000000ULL },
        { 0x7FF0000000000000ULL, 0xFFF0000000000000ULL },
        { 0x7FF8123456789ABCULL, 0x3FF0000000000000ULL },
        { 0x3FF0000000000000ULL, 0xFFF8FEDCBA987654ULL },
        { 0x7FF0000000000001ULL, 0x3FF0000000000000ULL },
        { 0x3FF0000000000000ULL, 0xFFF0123456789ABCULL },
        { 0x7FF8123456789ABCULL, 0xFFF8FEDCBA987654ULL },
        { 0x0000000000000001ULL, 0x0000000000000000ULL },
    };
    for (uint16_t pred = 0; pred < 8; pred++) {
        for (size_t i = 0; i < sizeof(cmp32) / sizeof(cmp32[0]); i++) {
            SseTestCase tc = make_base_case(SSE_OP_CMPPS, SSE_CASE_DIRECTED, SSE_MXCSR_DEFAULT, pred);
            put_u32x4(tc.op_a, cmp32[i][0], cmp32[(i + 1) % 12][0], cmp32[(i + 2) % 12][0], cmp32[(i + 3) % 12][0]);
            put_u32x4(tc.op_b, cmp32[i][1], cmp32[(i + 1) % 12][1], cmp32[(i + 2) % 12][1], cmp32[(i + 3) % 12][1]);
            cv_push(cv, &tc);

            tc = make_base_case(SSE_OP_CMPSS, SSE_CASE_DIRECTED, SSE_MXCSR_DEFAULT, pred);
            put_u32x4(tc.op_a, cmp32[i][0], 0xDEADBEEFu, 0xCAFEBABEu, 0x12345678u);
            put_u32x4(tc.op_b, cmp32[i][1], 0xAAAAAAAAu, 0xBBBBBBBBu, 0xCCCCCCCCu);
            cv_push(cv, &tc);

            tc = make_base_case(SSE_OP_CMPPD, SSE_CASE_DIRECTED, SSE_MXCSR_DEFAULT, pred);
            put_u64x2(tc.op_a, cmp64[i][0], cmp64[(i + 5) % 12][0]);
            put_u64x2(tc.op_b, cmp64[i][1], cmp64[(i + 5) % 12][1]);
            cv_push(cv, &tc);

            tc = make_base_case(SSE_OP_CMPSD, SSE_CASE_DIRECTED, SSE_MXCSR_DEFAULT, pred);
            put_u64x2(tc.op_a, cmp64[i][0], 0xDEADBEEFCAFEBABEULL);
            put_u64x2(tc.op_b, cmp64[i][1], 0xA5A5A5A55A5A5A5AULL);
            cv_push(cv, &tc);
        }
    }
    for (size_t i = 0; i < 12; i++) {
        for (size_t d = 0; d < 2; d++) {
            uint32_t mx = d ? (SSE_MXCSR_DEFAULT | SSE_MXCSR_DAZ) : SSE_MXCSR_DEFAULT;
            SseTestCase tc = make_base_case(SSE_OP_COMISS, SSE_CASE_DIRECTED, mx, 0);
            put_u32x4(tc.op_a, cmp32[i][0], 0x11111111u, 0x22222222u, 0x33333333u);
            put_u32x4(tc.op_b, cmp32[i][1], 0x44444444u, 0x55555555u, 0x66666666u);
            cv_push(cv, &tc);
            tc.op_id = SSE_OP_UCOMISS;
            cv_push(cv, &tc);

            tc = make_base_case(SSE_OP_COMISD, SSE_CASE_DIRECTED, mx, 0);
            put_u64x2(tc.op_a, cmp64[i][0], 0x1122334455667788ULL);
            put_u64x2(tc.op_b, cmp64[i][1], 0x8877665544332211ULL);
            cv_push(cv, &tc);
            tc.op_id = SSE_OP_UCOMISD;
            cv_push(cv, &tc);
        }
    }

    /* --------------------------------------------------------------------
     * D. All 22 IA-32 SSE/SSE2 Conversions (40..57, 108..111)
     * -------------------------------------------------------------------- */
    const int32_t i32_bank[] = {
        0, 1, -1, 2, -2, 42, -42, 16777215, 16777216, 16777217,
        -16777217, 2147483647, -2147483647 - 1, 2147483584, -2147483584
    };
    const size_t n_i32 = sizeof(i32_bank) / sizeof(i32_bank[0]);

    for (size_t r = 0; r < 4; r++) {
        uint32_t mx = RC_MODES[r];
        for (size_t i = 0; i < F32_BANK_N; i++) {
            uint32_t v0 = F32_BANK[i];
            uint32_t v1 = F32_BANK[(i + 5) % F32_BANK_N];
            uint32_t v2 = F32_BANK[(i + 11) % F32_BANK_N];
            uint32_t v3 = F32_BANK[(i + 19) % F32_BANK_N];
            SseOpId f32_cvts[] = {
                SSE_OP_CVTPS2PD, SSE_OP_CVTSS2SD, SSE_OP_CVTPS2DQ,
                SSE_OP_CVTSS2SI, SSE_OP_CVTTPS2DQ, SSE_OP_CVTTSS2SI,
                SSE_OP_CVTPS2PI, SSE_OP_CVTTPS2PI
            };
            for (size_t k = 0; k < sizeof(f32_cvts) / sizeof(f32_cvts[0]); k++) {
                SseTestCase tc = make_base_case(f32_cvts[k], SSE_CASE_DIRECTED, mx, 0);
                if (f32_cvts[k] == SSE_OP_CVTSS2SD) {
                    put_u64x2(tc.op_a, 0x1111111122222222ULL, 0xDEADBEEFCAFEBABEULL);
                    put_u32x4(tc.op_b, v0, v1, v2, v3);
                } else {
                    put_u32x4(tc.op_a, v0, v1, v2, v3);
                }
                cv_push(cv, &tc);
            }
        }
        for (size_t i = 0; i < F64_BANK_N; i++) {
            uint64_t v0 = F64_BANK[i];
            uint64_t v1 = F64_BANK[(i + 7) % F64_BANK_N];
            SseOpId f64_cvts[] = {
                SSE_OP_CVTPD2PS, SSE_OP_CVTSD2SS, SSE_OP_CVTPD2DQ,
                SSE_OP_CVTSD2SI, SSE_OP_CVTTPD2DQ, SSE_OP_CVTTSD2SI,
                SSE_OP_CVTPD2PI, SSE_OP_CVTTPD2PI
            };
            for (size_t k = 0; k < sizeof(f64_cvts) / sizeof(f64_cvts[0]); k++) {
                SseTestCase tc = make_base_case(f64_cvts[k], SSE_CASE_DIRECTED, mx, 0);
                if (f64_cvts[k] == SSE_OP_CVTSD2SS) {
                    put_u32x4(tc.op_a, 0x11111111u, 0xDEADBEEFu, 0xCAFEBABEu, 0x13579BDFu);
                    put_u64x2(tc.op_b, v0, v1);
                } else {
                    put_u64x2(tc.op_a, v0, v1);
                }
                cv_push(cv, &tc);
            }
        }
        for (size_t i = 0; i < n_i32; i++) {
            SseTestCase tc = make_base_case(SSE_OP_CVTDQ2PS, SSE_CASE_DIRECTED, mx, 0);
            put_u32x4(tc.op_a, (uint32_t)i32_bank[i], (uint32_t)i32_bank[(i + 3) % n_i32],
                      (uint32_t)i32_bank[(i + 6) % n_i32], (uint32_t)i32_bank[(i + 9) % n_i32]);
            cv_push(cv, &tc);

            tc.op_id = SSE_OP_CVTDQ2PD;
            cv_push(cv, &tc);

            tc = make_base_case(SSE_OP_CVTSI2SS, SSE_CASE_DIRECTED, mx, 0);
            put_u32x4(tc.op_a, 0x11111111u, 0xDEADBEEFu, 0xCAFEBABEu, 0x13579BDFu);
            tc.gpr_in = i32_bank[i];
            cv_push(cv, &tc);

            tc = make_base_case(SSE_OP_CVTSI2SD, SSE_CASE_DIRECTED, mx, 0);
            put_u64x2(tc.op_a, 0x1111111122222222ULL, 0xDEADBEEFCAFEBABEULL);
            tc.gpr_in = i32_bank[i];
            cv_push(cv, &tc);

            tc = make_base_case(SSE_OP_CVTPI2PS, SSE_CASE_DIRECTED, mx, 0);
            put_u32x4(tc.op_a, 0x11111111u, 0x22222222u, 0xDEADBEEFu, 0xCAFEBABEu);
            put_u32x4(tc.op_b, (uint32_t)i32_bank[i], (uint32_t)i32_bank[(i + 5) % n_i32], 0, 0);
            cv_push(cv, &tc);

            tc = make_base_case(SSE_OP_CVTPI2PD, SSE_CASE_DIRECTED, mx, 0);
            put_u64x2(tc.op_a, 0x1111111122222222ULL, 0xDEADBEEFCAFEBABEULL);
            put_u32x4(tc.op_b, (uint32_t)i32_bank[i], (uint32_t)i32_bank[(i + 5) % n_i32],
                      0xAAAAAAAAu, 0xBBBBBBBBu);
            cv_push(cv, &tc);
        }
        /* Targeted INT32_MAX / INT32_MIN / tie / out-of-range / NaN probes for CVTPD2PI & CVTTPD2PI */
        const uint64_t f64_int_edges[][2] = {
            { 0x41DFFFFFFFC00000ULL, 0xC1E0000000000000ULL }, /* +2147483647.0, -2147483648.0 (exact bounds) */
            { 0x41DFFFFFFFE00000ULL, 0xC1E0000000100000ULL }, /* +2147483647.5, -2147483648.5 (RN overflow vs trunc) */
            { 0x41DFFFFFFFFFFFFFULL, 0xC1E00000001FFFFFULL }, /* +2147483647.9999998, -2147483648.9999998 */
            { 0x41E0000000000000ULL, 0xC1E0000000200000ULL }, /* +2147483648.0, -2147483649.0 (indefinite 0x80000000) */
            { 0x3FE0000000000000ULL, 0xBFE0000000000000ULL }, /* +0.5, -0.5 (ties to even -> 0) */
            { 0x3FF8000000000000ULL, 0xBFF8000000000000ULL }, /* +1.5, -1.5 (ties to even -> +-2) */
            { 0x4004000000000000ULL, 0xC004000000000000ULL }, /* +2.5, -2.5 (ties to even -> +-2) */
            { 0x3FEFFFFFFFFFFFFFULL, 0xBFEFFFFFFFFFFFFFULL }, /* +1-eps, -1+eps (trunc -> 0) */
            { 0x7FF0000000000000ULL, 0xFFF0000000000000ULL }, /* +Inf, -Inf -> 0x80000000 + IE */
            { 0x7FF8123456789ABCULL, 0x7FF0000000000001ULL }, /* QNaN, SNaN -> 0x80000000 + IE */
            { 0x0000000000000000ULL, 0x8000000000000000ULL }, /* +0.0, -0.0 */
            { 0x0000000000000001ULL, 0x8000000000000001ULL }, /* +min_sub, -min_sub */
        };
        for (size_t i = 0; i < sizeof(f64_int_edges) / sizeof(f64_int_edges[0]); i++) {
            SseTestCase tc = make_base_case(SSE_OP_CVTPD2PI, SSE_CASE_DIRECTED, mx, 0);
            put_u64x2(tc.op_a, f64_int_edges[i][0], f64_int_edges[i][1]);
            cv_push(cv, &tc);
            tc.op_id = SSE_OP_CVTTPD2PI;
            cv_push(cv, &tc);
        }
    }

    /* --------------------------------------------------------------------
     * E. Logical, Shuffles, Unpacks, Loads/Stores & Sign Masks (58..77)
     * -------------------------------------------------------------------- */
    const uint64_t pat_a[][2] = {
        { 0x0123456789ABCDEFULL, 0xFEDCBA9876543210ULL },
        { 0x8000000000000000ULL, 0x7FFFFFFF80000000ULL },
        { 0x0000000000000000ULL, 0xFFFFFFFFFFFFFFFFULL },
        { 0xAAAA5555FFFF0000ULL, 0x5555AAAA0000FFFFULL },
    };
    const uint64_t pat_b[][2] = {
        { 0x1122334455667788ULL, 0x99AABBCCDDEEFF00ULL },
        { 0x8000000080000000ULL, 0x0000000080000000ULL },
        { 0xFFFFFFFFFFFFFFFFULL, 0x0000000000000000ULL },
        { 0x0F0F0F0FF0F0F0F0ULL, 0xF0F0F0F00F0F0F0FULL },
    };
    for (SseOpId op = SSE_OP_ANDPS; op <= SSE_OP_MOVMSKPD; op++) {
        uint16_t max_e = 1;
        if (op == SSE_OP_SHUFPS || op == SSE_OP_SHUFPD ||
            op == SSE_OP_MOVUPS_UNALN || op == SSE_OP_MOVUPD_UNALN ||
            op == SSE_OP_MOVDQU_UNALN || op == SSE_OP_MOVSS_MOVSD) {
            max_e = 4;
        } else if (op == SSE_OP_MOV_HALF) {
            max_e = 6;
        }
        for (uint16_t e = 0; e < max_e; e++) {
            for (size_t p = 0; p < 4; p++) {
                SseTestCase tc = make_base_case(op, SSE_CASE_DIRECTED, SSE_MXCSR_DEFAULT, e);
                put_u64x2(tc.op_a, pat_a[p][0], pat_a[p][1]);
                put_u64x2(tc.op_b, pat_b[p][0], pat_b[p][1]);
                cv_push(cv, &tc);
            }
        }
    }

    /* --------------------------------------------------------------------
     * F. SSE2 128-bit Packed Integer Operations (78..97)
     * -------------------------------------------------------------------- */
    const uint64_t ipat_a[][2] = {
        { 0x007F80FF017E81FEULL, 0x7FFF8000FFFF0000ULL },
        { 0x8000800080008000ULL, 0x7FFF7FFF7FFF7FFFULL },
        { 0x0123456789ABCDEFULL, 0xFEDCBA9876543210ULL },
        { 0xFFFFFFFFFFFFFFFFULL, 0x0000000000000000ULL },
    };
    const uint64_t ipat_b[][2] = {
        { 0x010180807F7FFFFFULL, 0x00018000FFFF7FFFULL },
        { 0x8000800080008000ULL, 0x80007FFF0001FFFFULL },
        { 0x0000000000000003ULL, 0x0000000000000000ULL }, /* shift count 3 */
        { 0x0000000000000020ULL, 0x0000000000000000ULL }, /* shift count 32 */
        { 0x0000000000000040ULL, 0x0000000000000000ULL }, /* shift count 64 */
    };
    for (SseOpId op = SSE_OP_PADDB; op <= SSE_OP_ANDPD_XORPD; op++) {
        uint16_t max_e = 1;
        switch (op) {
        case SSE_OP_PADDS_SAT:
        case SSE_OP_PSUB_INT:
        case SSE_OP_PSUBS_SAT:
        case SSE_OP_PMINMAX_INT:
        case SSE_OP_PLOGIC_INT:
        case SSE_OP_PSHUF_INT:
        case SSE_OP_ANDPD_XORPD: max_e = 4; break;
        case SSE_OP_PMUL_W:      max_e = 3; break;
        case SSE_OP_PAVG:        max_e = 2; break;
        case SSE_OP_PCMP_INT:    max_e = 6; break;
        case SSE_OP_PSHIFT_INT:  max_e = 10; break;
        case SSE_OP_PACK_UNPCK:  max_e = 11; break;
        case SSE_OP_INT_XFER:    max_e = 7; break;
        default: break;
        }
        for (uint16_t e = 0; e < max_e; e++) {
            for (size_t a = 0; a < 4; a++) {
                size_t b = (op == SSE_OP_PSHIFT_INT) ? (a % 5) : (a % 3);
                SseTestCase tc = make_base_case(op, SSE_CASE_DIRECTED, SSE_MXCSR_DEFAULT, e);
                put_u64x2(tc.op_a, ipat_a[a][0], ipat_a[a][1]);
                put_u64x2(tc.op_b, ipat_b[b][0], ipat_b[b][1]);
                tc.gpr_in = (int32_t)(0x12345678u ^ (uint32_t)(a * 0x11111111u));
                tc.extra2 = 0xBEEF0000u | (uint32_t)(a * 0x1234u);
                cv_push(cv, &tc);
            }
        }
    }

    /* --------------------------------------------------------------------
     * G. MXCSR, Alignment/Exception Traps & Cross-Unit Sequences (98..107)
     * -------------------------------------------------------------------- */
    /* 98: SEQ_MXCSR_RT — valid MXCSR round-trips + FXSAVE mxcsr_mask */
    const uint32_t valid_mxcsrs[] = {
        0x1F80u, 0x3F80u, 0x5F80u, 0x7F80u,
        0x1FC0u, 0x9F80u, 0x9FC0u, 0xFFBFu,
        0xFFFFu, 0x1FA0u, 0x1FBFu, 0x0000u,
    };
    for (size_t i = 0; i < sizeof(valid_mxcsrs) / sizeof(valid_mxcsrs[0]); i++) {
        SseTestCase tc = make_base_case(SSE_OP_SEQ_MXCSR_RT, SSE_CASE_DIRECTED,
                                        valid_mxcsrs[i], 0);
        tc.mxcsr2 = valid_mxcsrs[(i + 3) % (sizeof(valid_mxcsrs) / sizeof(valid_mxcsrs[0]))];
        cv_push(cv, &tc);
    }

    /* 99: SEQ_MXCSR_STICKY — accumulate sticky flags, preserve, and clear via LDMXCSR */
    for (uint16_t e = 0; e < 2; e++) {
        /* 1.0 / 3.0 -> PE */
        SseTestCase tc = make_base_case(SSE_OP_SEQ_MXCSR_STICKY, SSE_CASE_DIRECTED,
                                        SSE_MXCSR_DEFAULT, e);
        put_u32x4(tc.op_a, 0x3F800000u, 0, 0, 0);
        put_u32x4(tc.op_b, 0x40400000u, 0, 0, 0);
        tc.mxcsr2 = SSE_MXCSR_DEFAULT;
        cv_push(cv, &tc);
        /* 1.0 / 0.0 -> ZE */
        put_u32x4(tc.op_b, 0x00000000u, 0, 0, 0);
        cv_push(cv, &tc);
        /* 0.0 / 0.0 -> IE */
        put_u32x4(tc.op_a, 0x00000000u, 0, 0, 0);
        cv_push(cv, &tc);
    }

    /* 100: SEQ_MXCSR_VS_X87CW — opposing x87 CW vs MXCSR rounding/precision */
    const uint16_t x87_cws[] = { 0x007Fu, 0x047Fu, 0x087Fu, 0x0C7Fu, 0x027Fu, 0x037Fu };
    for (size_t c = 0; c < sizeof(x87_cws) / sizeof(x87_cws[0]); c++) {
        for (size_t r = 0; r < 4; r++) {
            for (uint16_t e = 0; e < 6; e++) {
                SseTestCase tc = make_base_case(SSE_OP_SEQ_MXCSR_VS_X87CW, SSE_CASE_DIRECTED,
                                                RC_MODES[r] | SSE_MXCSR_PE, e);
                tc.x87_cw = x87_cws[c];
                if (e <= 1) {
                    put_u32x4(tc.op_a, 0x3F800000u, 0xBF800000u, 0x3EAAAAABu, 0x40400000u);
                    put_u32x4(tc.op_b, 0x33800000u, 0xB3800000u, 0x40400000u, 0x3EAAAAABu);
                } else if (e <= 4) {
                    put_u64x2(tc.op_a, 0x3FF0000000000000ULL, 0xBFF0000000000000ULL);
                    put_u64x2(tc.op_b, 0x3CA0000000000000ULL, 0x4008000000000000ULL);
                } else {
                    put_u64x2(tc.op_a, 0x3FF8000000000000ULL, 0xBFF8000000000000ULL);
                    put_u64x2(tc.op_b, 0, 0);
                }
                cv_push(cv, &tc);
            }
        }
    }

    /* 101: SEQ_DAZ_FTZ — full 4-way DAZ/FTZ matrix on subnormals & underflows */
    for (size_t df = 0; df < 4; df++) {
        for (size_t r = 0; r < 4; r++) {
            uint32_t mx = (DAZ_FTZ_MODES[df] & ~0x6000u) | (RC_MODES[r] & 0x6000u);
            for (uint16_t e = 0; e < 8; e++) {
                SseTestCase tc = make_base_case(SSE_OP_SEQ_DAZ_FTZ, SSE_CASE_DIRECTED, mx, e);
                if (e == 2 || e == 3 || e == 5) {
                    /* f64 subnormals & underflow */
                    put_u64x2(tc.op_a, 0x0000000000000001ULL, 0x0010000000000000ULL);
                    put_u64x2(tc.op_b, 0x000FFFFFFFFFFFFFULL, 0x3FE0000000000000ULL);
                } else {
                    /* f32 subnormals & underflow */
                    put_u32x4(tc.op_a, 0x00000001u, 0x80000001u, 0x00800000u, 0x007FFFFFu);
                    put_u32x4(tc.op_b, 0x00000000u, 0x00000001u, 0x3F000000u, 0x3F000000u);
                }
                cv_push(cv, &tc);
            }
        }
    }

    /* 102: SEQ_FAST_TRANS — PE=1 fast -> slow -> PE=1 fast transitions */
    const uint32_t slow_mxcsrs[] = {
        SSE_MXCSR_DEFAULT,                      /* PE=0 -> exits fast path */
        SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_DOWN,  /* RD -> exits fast path */
        SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_UP,    /* RU -> exits fast path */
        SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_ZERO,  /* RZ -> exits fast path */
        SSE_MXCSR_DEFAULT | SSE_MXCSR_DAZ | SSE_MXCSR_FTZ,
    };
    for (uint16_t e = 0; e < 2; e++) {
        for (size_t s = 0; s < sizeof(slow_mxcsrs) / sizeof(slow_mxcsrs[0]); s++) {
            SseTestCase tc = make_base_case(SSE_OP_SEQ_FAST_TRANS, SSE_CASE_DIRECTED,
                                            SSE_MXCSR_DEFAULT | SSE_MXCSR_PE, e);
            tc.mxcsr2 = slow_mxcsrs[s];
            if (e == 0) {
                put_u32x4(tc.op_a, 0x3F800000u, 0x40400000u, 0xC1480000u, 0x42F6E979u);
                put_u32x4(tc.op_b, 0x33800000u, 0x3EAAAAABu, 0x3F3504F3u, 0x40200000u);
            } else {
                put_u64x2(tc.op_a, 0x3FF0000000000000ULL, 0x405EDD2F1A9FBE77ULL);
                put_u64x2(tc.op_b, 0x3CA0000000000000ULL, 0x3FD5555555555555ULL);
            }
            cv_push(cv, &tc);
        }
    }

    /* 103: SEQ_ALIGN_GP — all 9 unaligned aligned/non-temporal moves -> #GP(13) */
    for (uint16_t e = 0; e < 9; e++) {
        SseTestCase tc = make_base_case(SSE_OP_SEQ_ALIGN_GP, SSE_CASE_DIRECTED,
                                        SSE_MXCSR_DEFAULT, e);
        put_u64x2(tc.op_a, 0x0123456789ABCDEFULL, 0xFEDCBA9876543210ULL);
        cv_push(cv, &tc);
    }

    /* 104: SEQ_MXCSR_RES_GP — reserved high MXCSR bits -> #GP(13) */
    const uint32_t res_mxcsrs[] = { 0x00011F80u, 0x00041F80u, 0x80001F80u, 0xFFFF1F80u };
    for (size_t i = 0; i < sizeof(res_mxcsrs) / sizeof(res_mxcsrs[0]); i++) {
        SseTestCase tc = make_base_case(SSE_OP_SEQ_MXCSR_RES_GP, SSE_CASE_DIRECTED,
                                        res_mxcsrs[i], 0);
        cv_push(cv, &tc);
    }

    /* 105: SEQ_UNMASKED_XM — unmasked IE, DE, ZE, OE, UE, PE -> #XM(19) */
    {
        /* ZE (bit 9 = 0x0200 unmasked): 1.0f / 0.0f */
        SseTestCase tc = make_base_case(SSE_OP_SEQ_UNMASKED_XM, SSE_CASE_DIRECTED,
                                        SSE_MXCSR_DEFAULT & ~0x0200u, 0);
        put_u32x4(tc.op_a, 0x3F800000u, 0, 0, 0);
        put_u32x4(tc.op_b, 0x00000000u, 0, 0, 0);
        cv_push(cv, &tc);
        /* IE (bit 7 = 0x0080 unmasked): 0.0f / 0.0f */
        tc = make_base_case(SSE_OP_SEQ_UNMASKED_XM, SSE_CASE_DIRECTED,
                            SSE_MXCSR_DEFAULT & ~0x0080u, 0);
        put_u32x4(tc.op_a, 0x00000000u, 0, 0, 0);
        put_u32x4(tc.op_b, 0x00000000u, 0, 0, 0);
        cv_push(cv, &tc);
        /* DE (bit 8 = 0x0100 unmasked): min_subnormal + 1.0f */
        tc = make_base_case(SSE_OP_SEQ_UNMASKED_XM, SSE_CASE_DIRECTED,
                            SSE_MXCSR_DEFAULT & ~0x0100u, 1);
        put_u32x4(tc.op_a, 0x00000001u, 0, 0, 0);
        put_u32x4(tc.op_b, 0x3F800000u, 0, 0, 0);
        cv_push(cv, &tc);
        /* OE (bit 10 = 0x0400 unmasked): max_f32 * 2.0f */
        tc = make_base_case(SSE_OP_SEQ_UNMASKED_XM, SSE_CASE_DIRECTED,
                            SSE_MXCSR_DEFAULT & ~0x0400u, 2);
        put_u32x4(tc.op_a, 0x7F7FFFFFu, 0, 0, 0);
        put_u32x4(tc.op_b, 0x40000000u, 0, 0, 0);
        cv_push(cv, &tc);
        /* UE (bit 11 = 0x0800 unmasked): (min_normal + 1 ULP) * 0.5f (inexact underflow) */
        tc = make_base_case(SSE_OP_SEQ_UNMASKED_XM, SSE_CASE_DIRECTED,
                            SSE_MXCSR_DEFAULT & ~0x0800u, 2);
        put_u32x4(tc.op_a, 0x00800001u, 0, 0, 0);
        put_u32x4(tc.op_b, 0x3F000000u, 0, 0, 0);
        cv_push(cv, &tc);
        /* PE (bit 12 = 0x1000 unmasked): 1.0 / 3.0 (f64) */
        tc = make_base_case(SSE_OP_SEQ_UNMASKED_XM, SSE_CASE_DIRECTED,
                            SSE_MXCSR_DEFAULT & ~0x1000u, 3);
        put_u64x2(tc.op_a, 0x3FF0000000000000ULL, 0);
        put_u64x2(tc.op_b, 0x4008000000000000ULL, 0);
        cv_push(cv, &tc);
        /* IE via CVTSS2SI(NaN) */
        tc = make_base_case(SSE_OP_SEQ_UNMASKED_XM, SSE_CASE_DIRECTED,
                            SSE_MXCSR_DEFAULT & ~0x0080u, 5);
        put_u32x4(tc.op_a, 0x7FC00000u, 0, 0, 0);
        cv_push(cv, &tc);
    }

    /* 106: SEQ_X87_MF_SSE2 — SSE2 fast -> x87 #MF trap -> SSE2 fast persistence */
    const uint16_t mf_cws[] = { 0x037Bu, 0x007Bu, 0x027Bu, 0x037Fu };
    for (size_t c = 0; c < sizeof(mf_cws) / sizeof(mf_cws[0]); c++) {
        for (uint16_t e = 0; e < 2; e++) {
            SseTestCase tc = make_base_case(SSE_OP_SEQ_X87_MF_SSE2, SSE_CASE_DIRECTED,
                                            SSE_MXCSR_DEFAULT | SSE_MXCSR_PE, e);
            tc.x87_cw = mf_cws[c];
            tc.mxcsr2 = SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_DOWN;
            put_u64x2(tc.op_a, 0x405EDD2F1A9FBE77ULL, 0x3FF0000000000000ULL);
            put_u64x2(tc.op_b, 0x3FD5555555555555ULL, 0x3CA0000000000000ULL);
            cv_push(cv, &tc);
        }
    }

    /* 107: SEQ_FXSAVE_XMM — full xmm0..xmm7 + MXCSR preservation */
    for (size_t i = 0; i < 4; i++) {
        SseTestCase tc = make_base_case(SSE_OP_SEQ_FXSAVE_XMM, SSE_CASE_DIRECTED,
                                        RC_MODES[i] | SSE_MXCSR_PE, 0);
        put_u64x2(tc.op_a, pat_a[i][0], pat_a[i][1]);
        put_u64x2(tc.op_b, pat_b[i][0], pat_b[i][1]);
        cv_push(cv, &tc);
    }

    /* --------------------------------------------------------------------
     * H. Non-Temporal Stores, Masked Stores, Memory Fences & Prefetch (112..116)
     * -------------------------------------------------------------------- */
    for (uint16_t e = 0; e < 6; e++) {
        for (size_t i = 0; i < 4; i++) {
            SseTestCase tc = make_base_case(SSE_OP_MOVNT, SSE_CASE_DIRECTED,
                                            SSE_MXCSR_DEFAULT, e);
            put_u64x2(tc.op_a, pat_a[i][0], pat_a[i][1]);
            put_u64x2(tc.op_b, pat_b[i][0], pat_b[i][1]);
            tc.gpr_in = (int32_t)(0xDEADBEEFu ^ (uint32_t)(i * 0x13579BDFu));
            cv_push(cv, &tc);
        }
    }

    const uint64_t mask_pats[][2] = {
        { 0x0000000000000000ULL, 0x0000000000000000ULL },
        { 0xFFFFFFFFFFFFFFFFULL, 0xFFFFFFFFFFFFFFFFULL },
        { 0x7F7F7F7F7F7F7F7FULL, 0x7F7F7F7F7F7F7F7FULL },
        { 0x8080808080808080ULL, 0x8080808080808080ULL },
        { 0x807F807F807F807FULL, 0x7F807F807F807F80ULL },
        { 0x0000000000000080ULL, 0x8000000000000000ULL },
        { 0x0080000000000000ULL, 0x0000000000000080ULL },
        { 0x8100FF7E807F01FEULL, 0xFE017F807EFF0081ULL },
    };
    for (size_t m = 0; m < sizeof(mask_pats) / sizeof(mask_pats[0]); m++) {
        for (uint16_t aln = 0; aln < 4; aln++) {
            SseTestCase tc = make_base_case(SSE_OP_MASKMOVDQU, SSE_CASE_DIRECTED,
                                            SSE_MXCSR_DEFAULT, aln);
            put_u64x2(tc.op_a, pat_a[m & 3u][0], pat_a[m & 3u][1]);
            put_u64x2(tc.op_b, mask_pats[m][0], mask_pats[m][1]);
            tc.extra2 = 0xA55A1234u ^ (uint32_t)(m * 0x01010101u + aln * 0x11111111u);
            cv_push(cv, &tc);

            tc.op_id = SSE_OP_MASKMOVQ;
            cv_push(cv, &tc);
        }
    }

    for (uint16_t e = 0; e < 3; e++) {
        for (size_t i = 0; i < 4; i++) {
            SseTestCase tc = make_base_case(SSE_OP_FENCE, SSE_CASE_DIRECTED,
                                            RC_MODES[i], e);
            put_u64x2(tc.op_a, pat_a[i][0], pat_a[i][1]);
            put_u64x2(tc.op_b, pat_b[i][0], pat_b[i][1]);
            cv_push(cv, &tc);
        }
    }

    for (uint16_t e = 0; e < 4; e++) {
        for (uint32_t addr_kind = 0; addr_kind < 3; addr_kind++) {
            SseTestCase tc = make_base_case(SSE_OP_PREFETCH, SSE_CASE_DIRECTED,
                                            RC_MODES[(e + addr_kind) & 3u], e);
            put_u64x2(tc.op_a, pat_a[addr_kind & 3u][0], pat_a[addr_kind & 3u][1]);
            put_u64x2(tc.op_b, pat_b[addr_kind & 3u][0], pat_b[addr_kind & 3u][1]);
            tc.extra2 = addr_kind;
            cv_push(cv, &tc);
        }
    }
}

/* PR #21 directed edge-case matrix expansion (Section 2.A):
 *   1. +/-1 ULP representability & halfway-tie boundaries across all 4 MXCSR
 *      rounding modes plus FTZ / DAZ / FTZ|DAZ combinations.
 *   2. Signed 32-bit integer conversion limits (+/-0.5, +/-1.5, INT32_MIN,
 *      INT32_MIN-1, INT32_MAX, INT32_MAX+/-0.5, Inf, QNaN, SNaN) across all 4 RCs.
 *   3. Float64 <-> Float32 narrowing/widening representability boundaries.
 *
 * Appended after generate_random() so all pre-existing PR #17 case IDs remain
 * unchanged.
 */
static void generate_pr21_edge_cases(CaseVec *cv)
{
    static const uint32_t mxcsr_modes[7] = {
        SSE_MXCSR_DEFAULT,                   /* RN */
        SSE_MXCSR_DEFAULT | (1u << 13),      /* RD */
        SSE_MXCSR_DEFAULT | (2u << 13),      /* RU */
        SSE_MXCSR_DEFAULT | (3u << 13),      /* RZ */
        SSE_MXCSR_DEFAULT | (1u << 15),      /* RN + FTZ */
        SSE_MXCSR_DEFAULT | (1u << 6),       /* RN + DAZ */
        SSE_MXCSR_DEFAULT | (1u << 15) | (1u << 6) /* RN + FTZ + DAZ */
    };

    /* 1. Float32 +/-1 ULP halfway ties, subnormal/normal, overflow edges */
    {
        static const uint32_t f32_edges[][2] = {
            /* Halfway -1 ULP, exact halfway (even/odd), halfway +1 ULP */
            { 0x3F800000u, 0x337FFFFFu },
            { 0x3F800000u, 0x33800000u },
            { 0x3F800000u, 0x33800001u },
            { 0x3F800001u, 0x33800000u },
            /* Subnormal / normal threshold */
            { 0x007FFFFFu, 0x00000001u },
            { 0x00800000u, 0x80000001u },
            { 0x00800001u, 0x3F000000u },
            /* Overflow boundary */
            { 0x7F7FFFFEu, 0x73800000u },
            { 0x7F7FFFFFu, 0x73800000u },
            { 0xFF7FFFFFu, 0xF3800000u },
        };
        static const SseOpId ops32[6] = {
            SSE_OP_ADDPS, SSE_OP_SUBPS, SSE_OP_MULPS,
            SSE_OP_ADDSS, SSE_OP_DIVPS, SSE_OP_SQRTPS
        };
        for (size_t oi = 0; oi < 6; oi++) {
            for (size_t pi = 0; pi < sizeof(f32_edges) / sizeof(f32_edges[0]); pi++) {
                for (size_t mi = 0; mi < 7; mi++) {
                    SseTestCase tc = make_base_case(ops32[oi], SSE_CASE_DIRECTED,
                                                    mxcsr_modes[mi], 0);
                    uint32_t a = f32_edges[pi][0];
                    uint32_t b = f32_edges[pi][1];
                    put_u32x4(tc.op_a, a, a ^ 0x80000000u, b, 0x3F800000u);
                    put_u32x4(tc.op_b, b, b, a, 0x40000000u);
                    cv_push(cv, &tc);
                }
            }
        }
    }

    /* 2. Float64 +/-1 ULP halfway ties, subnormal/normal, overflow edges */
    {
        static const uint64_t f64_edges[][2] = {
            { 0x3FF0000000000000ULL, 0x3CAFFFFFFFFFFFFFULL },
            { 0x3FF0000000000000ULL, 0x3CB0000000000000ULL },
            { 0x3FF0000000000000ULL, 0x3CB0000000000001ULL },
            { 0x3FF0000000000001ULL, 0x3CB0000000000000ULL },
            { 0x000FFFFFFFFFFFFFULL, 0x0000000000000001ULL },
            { 0x0010000000000000ULL, 0x8000000000000001ULL },
            { 0x7FEFFFFFFFFFFFFEULL, 0x7C90000000000000ULL },
            { 0x7FEFFFFFFFFFFFFFULL, 0x7C90000000000000ULL },
        };
        static const SseOpId ops64[6] = {
            SSE_OP_ADDPD, SSE_OP_SUBPD, SSE_OP_MULPD,
            SSE_OP_ADDSD, SSE_OP_DIVPD, SSE_OP_SQRTPD
        };
        for (size_t oi = 0; oi < 6; oi++) {
            for (size_t pi = 0; pi < sizeof(f64_edges) / sizeof(f64_edges[0]); pi++) {
                for (size_t mi = 0; mi < 7; mi++) {
                    SseTestCase tc = make_base_case(ops64[oi], SSE_CASE_DIRECTED,
                                                    mxcsr_modes[mi], 0);
                    put_u64x2(tc.op_a, f64_edges[pi][0], f64_edges[pi][0] ^ (1ULL << 63));
                    put_u64x2(tc.op_b, f64_edges[pi][1], f64_edges[pi][1]);
                    cv_push(cv, &tc);
                }
            }
        }
    }

    /* 3. Signed int32 conversion limits across all 4 MXCSR rounding modes */
    {
        static const uint64_t cvt64_vals[] = {
            0x0000000000000000ULL, /* +0.0 */
            0x8000000000000000ULL, /* -0.0 */
            0x3FE0000000000000ULL, /* +0.5 */
            0xBFE0000000000000ULL, /* -0.5 */
            0x3FF8000000000000ULL, /* +1.5 */
            0xBFF8000000000000ULL, /* -1.5 */
            0x41DFFFFFFFC00000ULL, /* +2147483647.0 (INT32_MAX exact) */
            0x41DFFFFFFFE00000ULL, /* +2147483647.5 (overflows in RN/RU!) */
            0x41E0000000000000ULL, /* +2147483648.0 (out of range -> 0x80000000) */
            0xC1E0000000000000ULL, /* -2147483648.0 (INT32_MIN exact) */
            0xC1E0000000100000ULL, /* -2147483648.5 (overflows in RD!) */
            0xC1E0000000200000ULL, /* -2147483649.0 (out of range -> 0x80000000) */
            0x7FF0000000000000ULL, /* +Inf */
            0x7FF8000012345678ULL, /* +QNaN */
            0xFFF0000000000001ULL, /* -SNaN */
        };
        static const SseOpId cvt64_ops[6] = {
            SSE_OP_CVTPD2DQ, SSE_OP_CVTTPD2DQ,
            SSE_OP_CVTSD2SI, SSE_OP_CVTTSD2SI,
            SSE_OP_CVTPD2PI, SSE_OP_CVTTPD2PI
        };
        for (size_t oi = 0; oi < 6; oi++) {
            for (size_t vi = 0; vi < sizeof(cvt64_vals) / sizeof(cvt64_vals[0]); vi++) {
                for (size_t rc = 0; rc < 4; rc++) {
                    SseTestCase tc = make_base_case(cvt64_ops[oi], SSE_CASE_DIRECTED,
                                                    RC_MODES[rc], 0);
                    put_u64x2(tc.op_a, 0x3FF0000000000000ULL, 0xBFF0000000000000ULL);
                    put_u64x2(tc.op_b, cvt64_vals[vi], cvt64_vals[(vi + 1u) % 15u]);
                    cv_push(cv, &tc);
                }
            }
        }
    }

    /* 4. Float64 -> Float32 narrowing representability edges across 4 RCs + FTZ/DAZ */
    {
        static const uint64_t narrow_vals[] = {
            0x369FFFFFFFFFFFFFULL, /* just below float32 min subnormal / 2 */
            0x36A0000000000000ULL, /* exact float32 min subnormal (2^-149) */
            0x380FFFFFE0000000ULL, /* float32 max subnormal */
            0x380FFFFFF0000000ULL, /* float32 max subnormal + 0.5 ULP (rounds to min_norm) */
            0x3810000000000000ULL, /* float32 min normal (2^-126) */
            0x47EFFFFFE0000000ULL, /* float32 max finite */
            0x47EFFFFFF0000000ULL, /* float32 max finite + 0.5 ULP (overflows in RN/RU) */
            0xC7EFFFFFF0000000ULL, /* -float32 max finite - 0.5 ULP */
        };
        static const SseOpId narrow_ops[2] = { SSE_OP_CVTPD2PS, SSE_OP_CVTSD2SS };
        for (size_t oi = 0; oi < 2; oi++) {
            for (size_t vi = 0; vi < sizeof(narrow_vals) / sizeof(narrow_vals[0]); vi++) {
                for (size_t mi = 0; mi < 7; mi++) {
                    SseTestCase tc = make_base_case(narrow_ops[oi], SSE_CASE_DIRECTED,
                                                    mxcsr_modes[mi], 0);
                    put_u64x2(tc.op_a, 0x3FF0000000000000ULL, 0x4000000000000000ULL);
                    put_u64x2(tc.op_b, narrow_vals[vi], narrow_vals[vi] ^ (1ULL << 63));
                    cv_push(cv, &tc);
                }
            }
        }
    }
}

/* PR #25 directed regression suite covering all five resolved SSE/SSE2
 * architectural correctness gaps (appended after existing cases so every
 * historical case_id 0..21129 remains unchanged):
 *   - SSE-GAP-001: reserved MXCSR bit validation & #GP(0)
 *   - SSE-GAP-002: unmasked SIMD #XM(19), OM=0/UM=0 exactness, FTZ=1+UM=0,
 *                  pre-existing sticky non-trap, and destination preservation
 *   - SSE-GAP-003: 2-NaN first-operand propagation across all 16 binary FP ops
 *   - SSE-GAP-004: DAZ=1 subnormal flushing in MIN/MAX across all 8 ops
 *   - SSE-GAP-005: RCP/RSQRT unconditional subnormal flush & zero MXCSR impact
 */
static void generate_pr25_sse_regression_cases(CaseVec *cv)
{
    /* 1. SSE-GAP-001: additional reserved MXCSR bit patterns */
    {
        static const uint32_t res_patterns[] = {
            /* Avoid bit 17 alone (0x00020000): AMD EPYC defines it as MisalignSSE (MXCSR_MASK=0x0002FFFF) */
            0x00010000u, 0x00040000u, 0x00080000u,
            0x40000000u, 0xFFFF0000u, 0x00019FC0u,
        };
        for (size_t i = 0; i < sizeof(res_patterns) / sizeof(res_patterns[0]); i++) {
            SseTestCase tc = make_base_case(SSE_OP_SEQ_MXCSR_RES_GP, SSE_CASE_DIRECTED,
                                            res_patterns[i], 0);
            put_u32x4(tc.op_a, 0xDEADBEEFu, 0xCAFEBABEu, 0x12345678u, 0x55AA33CCu);
            put_u32x4(tc.op_b, 0x01020304u, 0x05060708u, 0x090A0B0Cu, 0x0D0E0F10u);
            cv_push(cv, &tc);
        }
    }

    /* 2. SSE-GAP-002: unmasked #XM edge cases + destination preservation */
    {
        /* OM=0 exact overflow: ADDSS(FLT_MAX, FLT_MAX) -> OE only (0x08), no PE */
        SseTestCase tc = make_base_case(SSE_OP_SEQ_UNMASKED_XM, SSE_CASE_DIRECTED,
                                        SSE_MXCSR_DEFAULT & ~0x0400u, 1);
        put_u32x4(tc.op_a, 0x7F7FFFFFu, 0xDEADBEEFu, 0xCAFEBABEu, 0x55AA33CCu);
        put_u32x4(tc.op_b, 0x7F7FFFFFu, 0x11111111u, 0x22222222u, 0x33333333u);
        cv_push(cv, &tc);

        /* OM=0 inexact overflow: MULSS(FLT_MAX, 1.3f) -> OE|PE (0x28) */
        tc = make_base_case(SSE_OP_SEQ_UNMASKED_XM, SSE_CASE_DIRECTED,
                            SSE_MXCSR_DEFAULT & ~0x0400u, 2);
        put_u32x4(tc.op_a, 0x7F7FFFFFu, 0xDEADBEEFu, 0xCAFEBABEu, 0x55AA33CCu);
        put_u32x4(tc.op_b, 0x3FA66666u, 0x11111111u, 0x22222222u, 0x33333333u);
        cv_push(cv, &tc);

        /* UM=0 exact underflow: MULSS(min_norm_f32, 0.5f) -> UE only (0x10), no PE */
        tc = make_base_case(SSE_OP_SEQ_UNMASKED_XM, SSE_CASE_DIRECTED,
                            SSE_MXCSR_DEFAULT & ~0x0800u, 2);
        put_u32x4(tc.op_a, 0x00800000u, 0xDEADBEEFu, 0xCAFEBABEu, 0x55AA33CCu);
        put_u32x4(tc.op_b, 0x3F000000u, 0x11111111u, 0x22222222u, 0x33333333u);
        cv_push(cv, &tc);

        /* UM=0 + FTZ=1 exact underflow: FTZ MUST be ignored when UM=0 -> UE only (0x10) */
        tc = make_base_case(SSE_OP_SEQ_UNMASKED_XM, SSE_CASE_DIRECTED,
                            (SSE_MXCSR_DEFAULT | SSE_MXCSR_FTZ) & ~0x0800u, 2);
        put_u32x4(tc.op_a, 0x00800000u, 0xDEADBEEFu, 0xCAFEBABEu, 0x55AA33CCu);
        put_u32x4(tc.op_b, 0x3F000000u, 0x11111111u, 0x22222222u, 0x33333333u);
        cv_push(cv, &tc);

        /* UM=0 exact f64 underflow: MULSD(min_norm_f64, 0.5) -> UE only (0x10) */
        tc = make_base_case(SSE_OP_SEQ_UNMASKED_XM, SSE_CASE_DIRECTED,
                            SSE_MXCSR_DEFAULT & ~0x0800u, 4);
        put_u64x2(tc.op_a, 0x0010000000000000ULL, 0xDEADBEEFCAFEBABEULL);
        put_u64x2(tc.op_b, 0x3FE0000000000000ULL, 0x1122334455667788ULL);
        cv_push(cv, &tc);

        /* UM=0 inexact f64 underflow: MULSD(min_norm_f64 + 1ulp, 0.5) -> UE|PE (0x30) */
        tc = make_base_case(SSE_OP_SEQ_UNMASKED_XM, SSE_CASE_DIRECTED,
                            SSE_MXCSR_DEFAULT & ~0x0800u, 4);
        put_u64x2(tc.op_a, 0x0010000000000001ULL, 0xDEADBEEFCAFEBABEULL);
        put_u64x2(tc.op_b, 0x3FE0000000000000ULL, 0x1122334455667788ULL);
        cv_push(cv, &tc);

        /* PM=0 via CVTSS2SI(1.5f) -> PE, destination GPR untouched */
        tc = make_base_case(SSE_OP_SEQ_UNMASKED_XM, SSE_CASE_DIRECTED,
                            SSE_MXCSR_DEFAULT & ~0x1000u, 5);
        put_u32x4(tc.op_a, 0x3FC00000u, 0xDEADBEEFu, 0xCAFEBABEu, 0x55AA33CCu);
        cv_push(cv, &tc);

        /* Non-trapping PM=0 with pre-existing sticky PE=1 on exact ADDSS(1.0f, 2.0f) */
        tc = make_base_case(SSE_OP_ADDSS, SSE_CASE_DIRECTED,
                            (SSE_MXCSR_DEFAULT & ~0x1000u) | SSE_MXCSR_PE, 0);
        put_u32x4(tc.op_a, 0x3F800000u, 0xDEADBEEFu, 0xCAFEBABEu, 0x55AA33CCu);
        put_u32x4(tc.op_b, 0x40000000u, 0x11111111u, 0x22222222u, 0x33333333u);
        cv_push(cv, &tc);

        /* Non-trapping UM=0 boundary round-up to min_normal: max_sub * (1 + 2^-23) */
        tc = make_base_case(SSE_OP_MULSS, SSE_CASE_DIRECTED,
                            SSE_MXCSR_DEFAULT & ~0x0800u, 0);
        put_u32x4(tc.op_a, 0x007FFFFFu, 0xDEADBEEFu, 0xCAFEBABEu, 0x55AA33CCu);
        put_u32x4(tc.op_b, 0x3F800001u, 0x11111111u, 0x22222222u, 0x33333333u);
        cv_push(cv, &tc);
    }

    /* 3. SSE-GAP-003: 2-NaN first-operand selection across all 16 binary FP ops */
    {
        static const uint32_t nan32_pairs[][2] = {
            { 0x7FC00001u, 0x7FC00002u }, /* qNaN_small vs qNaN_big */
            { 0x7F800001u, 0x7FC00002u }, /* sNaN_small vs qNaN_big */
            { 0x7FC00001u, 0x7F800002u }, /* qNaN_small vs sNaN_big */
            { 0x7F800001u, 0x7F800002u }, /* sNaN_small vs sNaN_big */
            { 0xFFC00001u, 0x7FC00001u }, /* -qNaN vs +qNaN (equal payload) */
        };
        static const uint64_t nan64_pairs[][2] = {
            { 0x7FF8000000000001ULL, 0x7FF8000000000002ULL },
            { 0x7FF0000000000001ULL, 0x7FF8000000000002ULL },
            { 0x7FF8000000000001ULL, 0x7FF0000000000002ULL },
            { 0x7FF0000000000001ULL, 0x7FF0000000000002ULL },
            { 0xFFF8000000000001ULL, 0x7FF8000000000001ULL },
        };
        static const SseOpId bin32_ops[8] = {
            SSE_OP_ADDPS, SSE_OP_SUBPS, SSE_OP_MULPS, SSE_OP_DIVPS,
            SSE_OP_ADDSS, SSE_OP_SUBSS, SSE_OP_MULSS, SSE_OP_DIVSS
        };
        static const SseOpId bin64_ops[8] = {
            SSE_OP_ADDPD, SSE_OP_SUBPD, SSE_OP_MULPD, SSE_OP_DIVPD,
            SSE_OP_ADDSD, SSE_OP_SUBSD, SSE_OP_MULSD, SSE_OP_DIVSD
        };
        for (size_t oi = 0; oi < 8; oi++) {
            for (size_t pi = 0; pi < 5; pi++) {
                SseTestCase tc = make_base_case(bin32_ops[oi], SSE_CASE_DIRECTED,
                                                SSE_MXCSR_DEFAULT, 0);
                put_u32x4(tc.op_a, nan32_pairs[pi][0], nan32_pairs[(pi + 1) % 5][0],
                          nan32_pairs[(pi + 2) % 5][0], 0xDEADBEEFu);
                put_u32x4(tc.op_b, nan32_pairs[pi][1], nan32_pairs[(pi + 1) % 5][1],
                          nan32_pairs[(pi + 2) % 5][1], 0xCAFEBABEu);
                cv_push(cv, &tc);

                tc = make_base_case(bin64_ops[oi], SSE_CASE_DIRECTED,
                                    SSE_MXCSR_DEFAULT, 0);
                put_u64x2(tc.op_a, nan64_pairs[pi][0], nan64_pairs[(pi + 1) % 5][0]);
                put_u64x2(tc.op_b, nan64_pairs[pi][1], nan64_pairs[(pi + 1) % 5][1]);
                cv_push(cv, &tc);
            }
        }
    }

    /* 4. SSE-GAP-004: DAZ=1 MIN/MAX subnormal flush matrix across all 8 ops */
    {
        static const uint32_t daz32_pairs[][2] = {
            { 0x7FC00001u, 0x00000001u }, /* qNaN vs +sub -> +0.0 */
            { 0x7FC00001u, 0x80000001u }, /* qNaN vs -sub -> -0.0 */
            { 0x00000001u, 0x80000001u }, /* +sub vs -sub -> -0.0 */
            { 0x80000001u, 0x00000001u }, /* -sub vs +sub -> +0.0 */
            { 0x00000001u, 0x7F800001u }, /* +sub vs sNaN -> raw sNaN */
            { 0x7F800001u, 0x807FFFFFu }, /* sNaN vs -max_sub -> -0.0 */
            { 0x00000000u, 0x80000001u }, /* +0.0 vs -sub -> -0.0 */
            { 0x80000000u, 0x007FFFFFu }, /* -0.0 vs +max_sub -> +0.0 */
        };
        static const uint64_t daz64_pairs[][2] = {
            { 0x7FF8000000000001ULL, 0x0000000000000001ULL },
            { 0x7FF8000000000001ULL, 0x8000000000000001ULL },
            { 0x0000000000000001ULL, 0x8000000000000001ULL },
            { 0x8000000000000001ULL, 0x0000000000000001ULL },
            { 0x0000000000000001ULL, 0x7FF0000000000001ULL },
            { 0x7FF0000000000001ULL, 0x800FFFFFFFFFFFFFULL },
            { 0x0000000000000000ULL, 0x8000000000000001ULL },
            { 0x8000000000000000ULL, 0x000FFFFFFFFFFFFFULL },
        };
        static const SseOpId mm32_ops[4] = {
            SSE_OP_MINPS, SSE_OP_MINSS, SSE_OP_MAXPS, SSE_OP_MAXSS
        };
        static const SseOpId mm64_ops[4] = {
            SSE_OP_MINPD, SSE_OP_MINSD, SSE_OP_MAXPD, SSE_OP_MAXSD
        };
        for (size_t oi = 0; oi < 4; oi++) {
            for (size_t pi = 0; pi < 8; pi++) {
                SseTestCase tc = make_base_case(mm32_ops[oi], SSE_CASE_DIRECTED,
                                                SSE_MXCSR_DEFAULT | SSE_MXCSR_DAZ, 0);
                put_u32x4(tc.op_a, daz32_pairs[pi][0], daz32_pairs[(pi + 1) % 8][0],
                          daz32_pairs[(pi + 2) % 8][0], 0xDEADBEEFu);
                put_u32x4(tc.op_b, daz32_pairs[pi][1], daz32_pairs[(pi + 1) % 8][1],
                          daz32_pairs[(pi + 2) % 8][1], 0xCAFEBABEu);
                cv_push(cv, &tc);

                tc = make_base_case(mm64_ops[oi], SSE_CASE_DIRECTED,
                                    SSE_MXCSR_DEFAULT | SSE_MXCSR_DAZ, 0);
                put_u64x2(tc.op_a, daz64_pairs[pi][0], daz64_pairs[(pi + 1) % 8][0]);
                put_u64x2(tc.op_b, daz64_pairs[pi][1], daz64_pairs[(pi + 1) % 8][1]);
                cv_push(cv, &tc);
            }
        }
    }

    /* 5. SSE-GAP-005: RCP/RSQRT subnormal, sign, NaN, and all-unmasked MXCSR=0x0000 */
    {
        static const uint32_t rcp_vals[] = {
            0x00000001u, 0x80000001u, 0x007FFFFFu, 0x807FFFFFu,
            0x7F7FFFFFu, 0xFF7FFFFFu, 0x7F800001u, 0xFF800001u,
        };
        static const uint32_t rcp_mxcsrs[] = {
            SSE_MXCSR_DEFAULT, 0x00000000u,
            SSE_MXCSR_DEFAULT | SSE_MXCSR_DAZ,
            SSE_MXCSR_DEFAULT | SSE_MXCSR_FTZ,
            SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_ZERO,
        };
        for (SseOpId op = SSE_OP_RCPPS; op <= SSE_OP_RSQRTSS; op++) {
            for (size_t mi = 0; mi < 5; mi++) {
                for (size_t vi = 0; vi < 8; vi++) {
                    SseTestCase tc = make_base_case(op, SSE_CASE_DIRECTED, rcp_mxcsrs[mi], 0);
                    if (OP_META[op].is_scalar == 1) {
                        put_u32x4(tc.op_a, 0x11223344u, 0xDEADBEEFu, 0xCAFEBABEu, 0x55667788u);
                        put_u32x4(tc.op_b, rcp_vals[vi], 0x99AABBCCu, 0xDDEEFF00u, 0x12345678u);
                    } else {
                        put_u32x4(tc.op_a, rcp_vals[vi], rcp_vals[(vi + 1) % 8],
                                  rcp_vals[(vi + 2) % 8], rcp_vals[(vi + 3) % 8]);
                    }
                    cv_push(cv, &tc);
                }
            }
        }
    }
}

/* Deterministic randomized trial generator */
static void generate_random(CaseVec *cv, uint32_t trials_per_op, uint64_t seed)
{
    uint64_t rng = seed;
    for (SseOpId op = 0; op < SSE_OP_BASE_COUNT; op++) {
        /* Fault-trap sequences are fully covered by directed tests */
        if (op == SSE_OP_SEQ_ALIGN_GP || op == SSE_OP_SEQ_MXCSR_RES_GP ||
            op == SSE_OP_SEQ_UNMASKED_XM || op == SSE_OP_SEQ_MXCSR_RT) {
            continue;
        }
        uint32_t n = trials_per_op;
        if ((op >= SSE_OP_SEQ_MXCSR_RT && op <= SSE_OP_SEQ_FXSAVE_XMM) ||
            op == SSE_OP_FENCE || op == SSE_OP_PREFETCH) {
            n = (trials_per_op < 20u) ? trials_per_op : 20u;
        }
        for (uint32_t t = 0; t < n; t++) {
            uint64_t r = splitmix64(&rng);
            uint32_t mx = RC_MODES[r & 3u];
            if (op <= SSE_OP_MULSD && OP_META[op].is_fast_path && ((r >> 2) & 3u) < 2u) {
                /* Strongly bias fast-path ops toward PE=1 RN so sse_fast triggers heavily */
                mx = SSE_MXCSR_DEFAULT | SSE_MXCSR_PE;
            } else if (((r >> 4) & 7u) == 0u && op < SSE_OP_ANDPS) {
                mx |= ((r >> 7) & 1u ? SSE_MXCSR_DAZ : 0u) |
                      ((r >> 8) & 1u ? SSE_MXCSR_FTZ : 0u);
            }
            uint16_t extra = 0;
            if (op >= SSE_OP_CMPPS && op <= SSE_OP_CMPSD) {
                extra = (uint16_t)((r >> 10) & 7u);
            } else if (op == SSE_OP_SHUFPS || op == SSE_OP_SHUFPD ||
                       op == SSE_OP_MOVUPS_UNALN || op == SSE_OP_MOVUPD_UNALN ||
                       op == SSE_OP_MOVDQU_UNALN || op == SSE_OP_MOVSS_MOVSD ||
                       op == SSE_OP_PADDS_SAT || op == SSE_OP_PSUB_INT ||
                       op == SSE_OP_PSUBS_SAT || op == SSE_OP_PMINMAX_INT ||
                       op == SSE_OP_PLOGIC_INT || op == SSE_OP_PSHUF_INT ||
                       op == SSE_OP_ANDPD_XORPD) {
                extra = (uint16_t)((r >> 10) & 3u);
            } else if (op == SSE_OP_MOV_HALF || op == SSE_OP_PCMP_INT ||
                       op == SSE_OP_SEQ_MXCSR_VS_X87CW) {
                extra = (uint16_t)((r >> 10) % 6u);
            } else if (op == SSE_OP_PMUL_W) {
                extra = (uint16_t)((r >> 10) % 3u);
            } else if (op == SSE_OP_PAVG || op == SSE_OP_SEQ_MXCSR_STICKY ||
                       op == SSE_OP_SEQ_FAST_TRANS || op == SSE_OP_SEQ_X87_MF_SSE2) {
                extra = (uint16_t)((r >> 10) & 1u);
            } else if (op == SSE_OP_PSHIFT_INT) {
                extra = (uint16_t)((r >> 10) % 10u);
            } else if (op == SSE_OP_PACK_UNPCK) {
                extra = (uint16_t)((r >> 10) % 11u);
            } else if (op == SSE_OP_INT_XFER) {
                extra = (uint16_t)((r >> 10) % 7u);
            } else if (op == SSE_OP_MOVNT) {
                extra = (uint16_t)((r >> 10) % 6u);
            } else if (op == SSE_OP_MASKMOVDQU || op == SSE_OP_MASKMOVQ ||
                       op == SSE_OP_PREFETCH) {
                extra = (uint16_t)((r >> 10) & 3u);
            } else if (op == SSE_OP_FENCE) {
                extra = (uint16_t)((r >> 10) % 3u);
            } else if (op == SSE_OP_SEQ_DAZ_FTZ) {
                extra = (uint16_t)((r >> 10) & 7u);
                mx = DAZ_FTZ_MODES[(r >> 14) & 3u] | (RC_MODES[(r >> 16) & 3u] & 0x6000u);
            }

            SseTestCase tc = make_base_case(op, SSE_CASE_RANDOM, mx, extra);
            tc.mxcsr2 = RC_MODES[(r >> 18) & 3u];
            tc.gpr_in = (int32_t)splitmix64(&rng);
            tc.extra2 = (uint32_t)splitmix64(&rng);
            if (op == SSE_OP_SEQ_X87_MF_SSE2) {
                tc.mxcsr = SSE_MXCSR_DEFAULT | SSE_MXCSR_PE;
                tc.x87_cw = ((r >> 20) & 1u) ? 0x037Bu : 0x007Bu;
            } else if (op == SSE_OP_SEQ_MXCSR_VS_X87CW) {
                const uint16_t cws[4] = { 0x007Fu, 0x047Fu, 0x087Fu, 0x0C7Fu };
                tc.x87_cw = cws[(r >> 20) & 3u];
            }

            if (op == SSE_OP_PREFETCH) {
                tc.extra2 = (uint32_t)((r >> 22) % 3u);
            }
            bool bias_fast = (op <= SSE_OP_MULSD) && (OP_META[op].is_fast_path != 0);
            bool force_safe_fast = bias_fast && (mx == (SSE_MXCSR_DEFAULT | SSE_MXCSR_PE));
            bool is_mul_op = (op == SSE_OP_MULPS || op == SSE_OP_MULSS ||
                              op == SSE_OP_MULPD || op == SSE_OP_MULSD);
            bool is_f64 = (op >= SSE_OP_ADDPD && op <= SSE_OP_MULSD) ||
                          op == SSE_OP_DIVPD || op == SSE_OP_DIVSD ||
                          op == SSE_OP_SQRTPD || op == SSE_OP_SQRTSD ||
                          op == SSE_OP_MINPD || op == SSE_OP_MINSD ||
                          op == SSE_OP_MAXPD || op == SSE_OP_MAXSD ||
                          op == SSE_OP_CMPPD || op == SSE_OP_CMPSD ||
                          op == SSE_OP_COMISD || op == SSE_OP_UCOMISD ||
                          op == SSE_OP_CVTPD2PS || op == SSE_OP_CVTSD2SS ||
                          op == SSE_OP_CVTPD2DQ || op == SSE_OP_CVTSD2SI ||
                          op == SSE_OP_CVTTPD2DQ || op == SSE_OP_CVTTSD2SI ||
                          op == SSE_OP_CVTPD2PI || op == SSE_OP_CVTTPD2PI ||
                          op == SSE_OP_SEQ_X87_MF_SSE2 ||
                          (op == SSE_OP_SEQ_FAST_TRANS && (extra & 1u));
            bool is_int = (op >= SSE_OP_ANDPS && op <= SSE_OP_ANDPD_XORPD) ||
                          op == SSE_OP_CVTDQ2PS || op == SSE_OP_CVTDQ2PD ||
                          op == SSE_OP_CVTPI2PS || op == SSE_OP_CVTPI2PD ||
                          op == SSE_OP_SEQ_FXSAVE_XMM ||
                          op == SSE_OP_MOVNT || op == SSE_OP_MASKMOVDQU ||
                          op == SSE_OP_MASKMOVQ || op == SSE_OP_FENCE ||
                          op == SSE_OP_PREFETCH;

            if (is_int) {
                fill_rand_bytes16(tc.op_a, &rng);
                fill_rand_bytes16(tc.op_b, &rng);
                if (op == SSE_OP_PSHIFT_INT && extra < 8) {
                    put_u64x2(tc.op_b, (splitmix64(&rng) % 70ULL), 0);
                }
            } else if (is_f64) {
                if (force_safe_fast) {
                    fill_rand_f64x2_safe_fast(tc.op_a, &rng, is_mul_op);
                    fill_rand_f64x2_safe_fast(tc.op_b, &rng, is_mul_op);
                } else {
                    fill_rand_f64x2(tc.op_a, &rng, bias_fast);
                    fill_rand_f64x2(tc.op_b, &rng, bias_fast);
                }
            } else {
                if (force_safe_fast) {
                    fill_rand_f32x4_safe_fast(tc.op_a, &rng, is_mul_op);
                    fill_rand_f32x4_safe_fast(tc.op_b, &rng, is_mul_op);
                } else {
                    fill_rand_f32x4(tc.op_a, &rng, bias_fast);
                    fill_rand_f32x4(tc.op_b, &rng, bias_fast);
                }
            }
            cv_push(cv, &tc);
        }
    }
}

/* ============================================================================
 * T35 SSE/SSE2 verification extension (ops 117..122):
 *   - Memory-operand FP arithmetic (add/sub/mul/div ps/ss/pd/sd [mem])
 *   - Memory-operand FP min/max & comiss/ucomiss/comisd/ucomisd [mem]
 *   - Immediate-count packed shifts (including >=width saturation & gen_PSRLD_i)
 *   - Self-aliasing & memory-operand shufps/pshuf/punpck/pack (T04 inline TCG)
 *   - 8-register xmm0..xmm7 cache-pressure & barrier chains (Win64 5-reg cap)
 *   - SSE1/SSE2 64-bit MMX integer instructions (incl. PSHUFW) + EMMS verify
 * Appended after legacy generators with an independent SplitMix64 stream so all
 * 117 legacy op hashes in references/intel_f6_m85_s7_xeon8273cl_ci.json stay
 * 100% bit-identical.
 * ============================================================================ */
static void generate_t35_sse_extension_cases(CaseVec *cv, uint32_t trials_per_op, uint64_t seed)
{
    static const uint32_t f32_edges[] = {
        0x00000000u, /* +0.0 */
        0x80000000u, /* -0.0 */
        0x3F800000u, /* +1.0 */
        0xBF800000u, /* -1.0 */
        0x40400000u, /* +3.0 */
        0x00000001u, /* +min subnorm */
        0x00800000u, /* +min normal */
        0x7F7FFFFFu, /* +max finite */
        0x7F800000u, /* +Inf */
        0xFF800000u, /* -Inf */
        0x7FC00123u, /* +QNaN */
        0x7F800456u, /* +SNaN */
    };
    static const uint64_t f64_edges[] = {
        0x0000000000000000ULL, /* +0.0 */
        0x8000000000000000ULL, /* -0.0 */
        0x3FF0000000000000ULL, /* +1.0 */
        0xBFF0000000000000ULL, /* -1.0 */
        0x4008000000000000ULL, /* +3.0 */
        0x0000000000000001ULL, /* +min subnorm */
        0x0010000000000000ULL, /* +min normal */
        0x7FEFFFFFFFFFFFFFULL, /* +max finite */
        0x7FF0000000000000ULL, /* +Inf */
        0xFFF0000000000000ULL, /* -Inf */
        0x7FF8000000000123ULL, /* +QNaN */
        0x7FF0000000000456ULL, /* +SNaN */
    };
    static const uint32_t fp_mxcsrs[] = {
        SSE_MXCSR_DEFAULT,
        SSE_MXCSR_DEFAULT | SSE_MXCSR_PE,          /* native fast-path band */
        SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_DOWN,
        SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_UP,
        SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_ZERO,
        SSE_MXCSR_DEFAULT | SSE_MXCSR_DAZ | SSE_MXCSR_FTZ,
    };

    /* 1. Memory-operand FP arithmetic (16 variants x edges & MXCSR modes) */
    for (uint16_t extra = 0; extra < 16; extra++) {
        bool is_f64 = (extra >= 8);
        for (size_t mi = 0; mi < 6; mi++) {
            for (size_t i = 0; i < 12; i++) {
                size_t j = (i * 5 + 3) % 12;
                SseTestCase tc = make_base_case(SSE_OP_MEM_FP_ARITH, SSE_CASE_DIRECTED,
                                                fp_mxcsrs[mi], extra);
                if (is_f64) {
                    put_u64x2(tc.op_a, f64_edges[i], f64_edges[(i + 1) % 12]);
                    put_u64x2(tc.op_b, f64_edges[j], f64_edges[(j + 2) % 12]);
                } else {
                    put_u32x4(tc.op_a, f32_edges[i], f32_edges[(i + 1) % 12],
                              f32_edges[(i + 2) % 12], f32_edges[(i + 3) % 12]);
                    put_u32x4(tc.op_b, f32_edges[j], f32_edges[(j + 1) % 12],
                              f32_edges[(j + 2) % 12], f32_edges[(j + 3) % 12]);
                }
                cv_push(cv, &tc);
            }
        }
    }

    /* 2. Memory-operand FP min/max & comiss/ucomiss/comisd/ucomisd (8 variants) */
    for (uint16_t extra = 0; extra < 8; extra++) {
        bool is_f64 = (extra == 2 || extra == 3 || extra == 6 || extra == 7);
        for (size_t i = 0; i < 12; i++) {
            for (size_t k = 0; k < 4; k++) {
                size_t j = (i + k * 3) % 12;
                uint32_t mx = (k == 3) ? (SSE_MXCSR_DEFAULT | SSE_MXCSR_DAZ) : SSE_MXCSR_DEFAULT;
                SseTestCase tc = make_base_case(SSE_OP_MEM_FP_CMP, SSE_CASE_DIRECTED, mx, extra);
                if (is_f64) {
                    put_u64x2(tc.op_a, f64_edges[i], f64_edges[(i + 1) % 12]);
                    put_u64x2(tc.op_b, f64_edges[j], f64_edges[(j + 1) % 12]);
                } else {
                    put_u32x4(tc.op_a, f32_edges[i], f32_edges[(i + 1) % 12],
                              f32_edges[(i + 2) % 12], f32_edges[(i + 3) % 12]);
                    put_u32x4(tc.op_b, f32_edges[j], f32_edges[(j + 1) % 12],
                              f32_edges[(j + 2) % 12], f32_edges[(j + 3) % 12]);
                }
                cv_push(cv, &tc);
            }
        }
    }

    /* 3. Immediate-count packed integer shifts (all 18 variants x sign/boundary patterns) */
    static const uint32_t int_pats[][4] = {
        { 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u },
        { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu },
        { 0x80000000u, 0x7FFFFFFFu, 0x80008000u, 0x7FFF7FFFu },
        { 0x01234567u, 0x89ABCDEFu, 0xFEDCBA98u, 0x76543210u },
        { 0x00010001u, 0xFFFEFFFEu, 0x5555AAAAu, 0xAAAA5555u },
    };
    for (uint16_t extra = 0; extra < 18; extra++) {
        for (size_t pi = 0; pi < 5; pi++) {
            SseTestCase tc = make_base_case(SSE_OP_PSHIFT_IMM, SSE_CASE_DIRECTED,
                                            SSE_MXCSR_DEFAULT, extra);
            put_u32x4(tc.op_a, int_pats[pi][0], int_pats[pi][1], int_pats[pi][2], int_pats[pi][3]);
            put_u32x4(tc.op_b, int_pats[(pi + 1) % 5][0], int_pats[(pi + 1) % 5][1],
                      int_pats[(pi + 1) % 5][2], int_pats[(pi + 1) % 5][3]);
            cv_push(cv, &tc);
        }
    }

    /* 4. Self-aliasing & memory-operand T04 inline shuffles/unpacks/packs (12 variants) */
    for (uint16_t extra = 0; extra < 12; extra++) {
        for (size_t pi = 0; pi < 5; pi++) {
            SseTestCase tc = make_base_case(SSE_OP_SHUF_ALIAS_MEM, SSE_CASE_DIRECTED,
                                            SSE_MXCSR_DEFAULT, extra);
            put_u32x4(tc.op_a, int_pats[pi][0], int_pats[pi][1], int_pats[pi][2], int_pats[pi][3]);
            put_u32x4(tc.op_b, int_pats[(pi + 2) % 5][0], int_pats[(pi + 2) % 5][1],
                      int_pats[(pi + 2) % 5][2], int_pats[(pi + 2) % 5][3]);
            cv_push(cv, &tc);
        }
    }

    /* 5. 8-register xmm_cache pressure & barrier chains (modes 0 & 1) */
    for (uint16_t mode = 0; mode < 2; mode++) {
        for (size_t pi = 0; pi < 5; pi++) {
            SseTestCase tc = make_base_case(SSE_OP_SEQ_XMM_CACHE_PRESSURE, SSE_CASE_DIRECTED,
                                            SSE_MXCSR_DEFAULT | SSE_MXCSR_PE, mode);
            if (mode == 1) {
                put_u32x4(tc.op_a, f32_edges[pi], f32_edges[pi + 2], f32_edges[pi + 4], f32_edges[pi + 6]);
                put_u32x4(tc.op_b, f32_edges[pi + 1], f32_edges[pi + 3], f32_edges[pi + 5], f32_edges[pi + 7]);
            } else {
                put_u32x4(tc.op_a, int_pats[pi][0], int_pats[pi][1], int_pats[pi][2], int_pats[pi][3]);
                put_u32x4(tc.op_b, int_pats[(pi + 1) % 5][0], int_pats[(pi + 1) % 5][1],
                          int_pats[(pi + 1) % 5][2], int_pats[(pi + 1) % 5][3]);
            }
            cv_push(cv, &tc);
        }
    }

    /* 6. SSE1/SSE2 64-bit MMX integer ops (incl. PSHUFW) + EMMS cleanup verify (16 variants) */
    for (uint16_t extra = 0; extra < 16; extra++) {
        for (size_t pi = 0; pi < 5; pi++) {
            SseTestCase tc = make_base_case(SSE_OP_MMX_SSE_INT, SSE_CASE_DIRECTED,
                                            SSE_MXCSR_DEFAULT, extra);
            put_u32x4(tc.op_a, int_pats[pi][0], int_pats[pi][1], int_pats[pi][2], int_pats[pi][3]);
            put_u32x4(tc.op_b, int_pats[(pi + 1) % 5][0], int_pats[(pi + 1) % 5][1],
                      int_pats[(pi + 1) % 5][2], int_pats[(pi + 1) % 5][3]);
            tc.gpr_in = (int32_t)(0x12345678u ^ (uint32_t)(pi * 0x11111111u));
            cv_push(cv, &tc);
        }
    }

    /* 7. Deterministic randomized trials for ops 117..122 (preserves PRNG stream) */
    uint64_t rng = seed ^ 0x5433355353454558ULL;
    uint32_t n = (trials_per_op <= 32u) ? (trials_per_op * 2u) : (trials_per_op * 14u);
    if (n > 2400u) n = 2400u;
    for (SseOpId op = SSE_OP_BASE_COUNT; op < SSE_OP_XMM_CACHE_ALL_OPS; op++) {
        for (uint32_t t = 0; t < n; t++) {
            uint64_t r = splitmix64(&rng);
            uint32_t mx = RC_MODES[r & 3u];
            uint16_t extra = 0;
            if (op == SSE_OP_MEM_FP_ARITH) {
                extra = (uint16_t)((r >> 8) & 15u);
                if (((r >> 2) & 1u) != 0) {
                    mx = SSE_MXCSR_DEFAULT | SSE_MXCSR_PE;
                }
            } else if (op == SSE_OP_MEM_FP_CMP) {
                extra = (uint16_t)((r >> 8) & 7u);
            } else if (op == SSE_OP_PSHIFT_IMM) {
                extra = (uint16_t)((r >> 8) % 18u);
            } else if (op == SSE_OP_SHUF_ALIAS_MEM) {
                extra = (uint16_t)((r >> 8) % 12u);
            } else if (op == SSE_OP_SEQ_XMM_CACHE_PRESSURE) {
                extra = (uint16_t)((r >> 8) & 1u);
                mx = SSE_MXCSR_DEFAULT | SSE_MXCSR_PE;
            } else if (op == SSE_OP_MMX_SSE_INT) {
                extra = (uint16_t)((r >> 8) & 15u);
            }

            SseTestCase tc = make_base_case(op, SSE_CASE_RANDOM, mx, extra);
            tc.gpr_in = (int32_t)(splitmix64(&rng) & 0xFFFFFFFFu);

            if (op == SSE_OP_MEM_FP_ARITH) {
                bool is_f64 = (extra >= 8);
                bool safe_fast = ((extra & 3u) != 3u) && (mx == (SSE_MXCSR_DEFAULT | SSE_MXCSR_PE));
                bool is_mul = ((extra & 3u) == 2u);
                if (is_f64) {
                    if (safe_fast) {
                        fill_rand_f64x2_safe_fast(tc.op_a, &rng, is_mul);
                        fill_rand_f64x2_safe_fast(tc.op_b, &rng, is_mul);
                    } else {
                        fill_rand_f64x2(tc.op_a, &rng, false);
                        fill_rand_f64x2(tc.op_b, &rng, false);
                    }
                } else {
                    if (safe_fast) {
                        fill_rand_f32x4_safe_fast(tc.op_a, &rng, is_mul);
                        fill_rand_f32x4_safe_fast(tc.op_b, &rng, is_mul);
                    } else {
                        fill_rand_f32x4(tc.op_a, &rng, false);
                        fill_rand_f32x4(tc.op_b, &rng, false);
                    }
                }
            } else if (op == SSE_OP_MEM_FP_CMP) {
                bool is_f64 = (extra == 2 || extra == 3 || extra == 6 || extra == 7);
                if (is_f64) {
                    fill_rand_f64x2(tc.op_a, &rng, false);
                    fill_rand_f64x2(tc.op_b, &rng, false);
                } else {
                    fill_rand_f32x4(tc.op_a, &rng, false);
                    fill_rand_f32x4(tc.op_b, &rng, false);
                }
            } else if (op == SSE_OP_SEQ_XMM_CACHE_PRESSURE && (extra & 1u)) {
                fill_rand_f32x4_safe_fast(tc.op_a, &rng, true);
                fill_rand_f32x4_safe_fast(tc.op_b, &rng, true);
            } else {
                fill_rand_bytes16(tc.op_a, &rng);
                fill_rand_bytes16(tc.op_b, &rng);
            }
            cv_push(cv, &tc);
        }
    }

    /* 8. Session 205 ops 123..125 (separate PRNG stream so ops 0..122 stay bit-identical) */
    {
        /* 8A. XMM_CACHE_ALL_OPS: all 4 modes x 5 boundary patterns + FP/MXCSR mixes */
        for (uint16_t mode = 0; mode < 4; mode++) {
            for (size_t pi = 0; pi < 5; pi++) {
                uint32_t mx = (mode == 3) ? (SSE_MXCSR_DEFAULT | SSE_MXCSR_PE) : SSE_MXCSR_DEFAULT;
                SseTestCase tc = make_base_case(SSE_OP_XMM_CACHE_ALL_OPS, SSE_CASE_DIRECTED, mx, mode);
                if (mode == 3) {
                    put_u32x4(tc.op_a, f32_edges[pi], f32_edges[pi + 2], f32_edges[pi + 4], f32_edges[pi + 6]);
                    put_u32x4(tc.op_b, f32_edges[pi + 1], f32_edges[pi + 3], f32_edges[pi + 5], f32_edges[pi + 7]);
                } else {
                    put_u32x4(tc.op_a, int_pats[pi][0], int_pats[pi][1], int_pats[pi][2], int_pats[pi][3]);
                    put_u32x4(tc.op_b, int_pats[(pi + 1) % 5][0], int_pats[(pi + 1) % 5][1],
                              int_pats[(pi + 1) % 5][2], int_pats[(pi + 1) % 5][3]);
                }
                cv_push(cv, &tc);
            }
        }

        /* 8B. SCALAR_UPPER_PRESERVE: all 16 ops x sentinel upper lanes x edge scalar values x RC/DAZ/FTZ */
        static const uint32_t scalar_f32[] = {
            0x3F800000u, /* +1.0 */
            0xBF800000u, /* -1.0 */
            0x00000000u, /* +0.0 */
            0x80000000u, /* -0.0 */
            0x00000001u, /* min subnormal */
            0x7F800000u, /* +Inf */
            0x7FC12345u, /* qNaN payload */
            0x40490FDBu, /* pi */
        };
        static const uint64_t scalar_f64[] = {
            0x3FF0000000000000ULL, /* +1.0 */
            0xBFF0000000000000ULL, /* -1.0 */
            0x0000000000000000ULL, /* +0.0 */
            0x8000000000000000ULL, /* -0.0 */
            0x0000000000000001ULL, /* min subnormal */
            0x7FF0000000000000ULL, /* +Inf */
            0x7FF8000012345678ULL, /* qNaN payload */
            0x400921FB54442D18ULL, /* pi */
        };
        static const uint32_t sup_mxcsrs[] = {
            SSE_MXCSR_DEFAULT,
            SSE_MXCSR_DEFAULT | SSE_MXCSR_PE,
            SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_DOWN,
            SSE_MXCSR_DEFAULT | SSE_MXCSR_DAZ | SSE_MXCSR_FTZ,
        };
        for (uint16_t extra = 0; extra < 16; extra++) {
            for (size_t ei = 0; ei < 8; ei++) {
                uint32_t mx = sup_mxcsrs[(extra + ei) & 3u];
                SseTestCase tc = make_base_case(SSE_OP_SCALAR_UPPER_PRESERVE, SSE_CASE_DIRECTED, mx, extra);
                if (extra < 8) {
                    /* Sentinel non-zero lanes 1..3 in op_a and op_b */
                    put_u32x4(tc.op_a, scalar_f32[ei], 0xDEADBEEFu, 0xCAFEBABEu, 0xA5A55A5Au);
                    put_u32x4(tc.op_b, scalar_f32[(ei + 3) & 7u], 0x11223344u, 0x55667788u, 0x99AABBCCu);
                } else {
                    put_u64x2(tc.op_a, scalar_f64[ei], 0xDEADBEEFCAFEBABEULL);
                    put_u64x2(tc.op_b, scalar_f64[(ei + 3) & 7u], 0x0123456789ABCDEFULL);
                }
                cv_push(cv, &tc);
            }
        }

        /* 8C. UNALIGNED_MEM_OPS: all 16 variants x 5 distinct byte patterns */
        for (uint16_t extra = 0; extra < 16; extra++) {
            for (size_t pi = 0; pi < 5; pi++) {
                SseTestCase tc = make_base_case(SSE_OP_UNALIGNED_MEM_OPS, SSE_CASE_DIRECTED,
                                                SSE_MXCSR_DEFAULT, extra);
                put_u32x4(tc.op_a, int_pats[pi][0], int_pats[pi][1], int_pats[pi][2], int_pats[pi][3]);
                put_u32x4(tc.op_b, int_pats[(pi + 2) % 5][0], int_pats[(pi + 2) % 5][1],
                          int_pats[(pi + 2) % 5][2], int_pats[(pi + 2) % 5][3]);
                cv_push(cv, &tc);
            }
        }

        /* 8D. Deterministic randomized trials for ops 123..125 */
        uint64_t rng2 = seed ^ 0x5332303553534532ULL;
        for (SseOpId op = SSE_OP_XMM_CACHE_ALL_OPS; op < SSE_OP_COUNT; op++) {
            for (uint32_t t = 0; t < n; t++) {
                uint64_t r = splitmix64(&rng2);
                uint32_t mx = RC_MODES[r & 3u];
                uint16_t extra = 0;
                if (op == SSE_OP_XMM_CACHE_ALL_OPS) {
                    extra = (uint16_t)((r >> 8) & 3u);
                    if (extra == 3) {
                        mx = SSE_MXCSR_DEFAULT | SSE_MXCSR_PE;
                    }
                } else {
                    extra = (uint16_t)((r >> 8) & 15u);
                    if (op == SSE_OP_SCALAR_UPPER_PRESERVE && ((r >> 2) & 1u)) {
                        mx = SSE_MXCSR_DEFAULT | SSE_MXCSR_PE;
                    }
                }
                SseTestCase tc = make_base_case(op, SSE_CASE_RANDOM, mx, extra);
                if (op == SSE_OP_XMM_CACHE_ALL_OPS && extra == 3) {
                    fill_rand_f32x4_safe_fast(tc.op_a, &rng2, true);
                    fill_rand_f32x4_safe_fast(tc.op_b, &rng2, true);
                } else if (op == SSE_OP_SCALAR_UPPER_PRESERVE) {
                    if (extra < 8) {
                        fill_rand_f32x4(tc.op_a, &rng2, false);
                        fill_rand_f32x4(tc.op_b, &rng2, false);
                    } else {
                        fill_rand_f64x2(tc.op_a, &rng2, false);
                        fill_rand_f64x2(tc.op_b, &rng2, false);
                    }
                } else {
                    fill_rand_bytes16(tc.op_a, &rng2);
                    fill_rand_bytes16(tc.op_b, &rng2);
                }
                cv_push(cv, &tc);
            }
        }

        /* 8E. Session 208 directed DAZ/FTZ/all-4-RC x edge matrix on extended ops 117..125 */
        {
            static const uint32_t s208_mxcsrs[8] = {
                SSE_MXCSR_DEFAULT,
                SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_DOWN,
                SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_UP,
                SSE_MXCSR_DEFAULT | SSE_MXCSR_RC_ZERO,
                SSE_MXCSR_DEFAULT | SSE_MXCSR_PE,
                SSE_MXCSR_DEFAULT | SSE_MXCSR_DAZ,
                SSE_MXCSR_DEFAULT | SSE_MXCSR_FTZ,
                SSE_MXCSR_DEFAULT | SSE_MXCSR_DAZ | SSE_MXCSR_FTZ | SSE_MXCSR_RC_DOWN,
            };
            static const uint32_t s208_f32[12] = {
                0x00000000u, 0x80000000u, 0x00000001u, 0x80000001u,
                0x007FFFFFu, 0x3F800000u, 0xBF800000u, 0x3F000001u,
                0x7F7FFFFFu, 0x7F800000u, 0x7FC01234u, 0x7F801234u
            };
            static const uint64_t s208_f64[12] = {
                0x0000000000000000ULL, 0x8000000000000000ULL,
                0x0000000000000001ULL, 0x8000000000000001ULL,
                0x000FFFFFFFFFFFFFULL, 0x3FF0000000000000ULL,
                0xBFF0000000000000ULL, 0x3FE0000000000001ULL,
                0x7FEFFFFFFFFFFFFFULL, 0x7FF0000000000000ULL,
                0x7FF8000000001234ULL, 0x7FF0000000001234ULL
            };
            /* Exhaustive 16 MEM_FP_ARITH ops x 8 MXCSR modes x 6 edge pairs = 768 cases */
            for (uint16_t extra = 0; extra < 16; extra++) {
                for (size_t mi = 0; mi < 8; mi++) {
                    for (size_t ei = 0; ei < 6; ei++) {
                        SseTestCase tc = make_base_case(SSE_OP_MEM_FP_ARITH, SSE_CASE_DIRECTED,
                                                        s208_mxcsrs[mi], extra);
                        if (extra >= 8) {
                            put_u64x2(tc.op_a, s208_f64[(ei * 2) % 12], s208_f64[(ei * 2 + 1) % 12]);
                            put_u64x2(tc.op_b, s208_f64[(ei * 2 + 3) % 12], s208_f64[(ei * 2 + 5) % 12]);
                        } else {
                            put_u32x4(tc.op_a, s208_f32[(ei * 2) % 12], s208_f32[(ei * 2 + 1) % 12],
                                      s208_f32[(ei * 2 + 2) % 12], s208_f32[(ei * 2 + 3) % 12]);
                            put_u32x4(tc.op_b, s208_f32[(ei * 2 + 4) % 12], s208_f32[(ei * 2 + 5) % 12],
                                      s208_f32[(ei * 2 + 6) % 12], s208_f32[(ei * 2 + 7) % 12]);
                        }
                        cv_push(cv, &tc);
                    }
                }
            }
            /* Exhaustive 16 SCALAR_UPPER_PRESERVE ops x 8 MXCSR modes x 6 edge pairs = 768 cases */
            for (uint16_t extra = 0; extra < 16; extra++) {
                for (size_t mi = 0; mi < 8; mi++) {
                    for (size_t ei = 0; ei < 6; ei++) {
                        SseTestCase tc = make_base_case(SSE_OP_SCALAR_UPPER_PRESERVE, SSE_CASE_DIRECTED,
                                                        s208_mxcsrs[mi], extra);
                        if (extra < 8) {
                            put_u32x4(tc.op_a, s208_f32[(ei * 2) % 12], 0xDEADBEEFu, 0xCAFEBABEu, 0x55AA33CCu);
                            put_u32x4(tc.op_b, s208_f32[(ei * 2 + 5) % 12], 0x11223344u, 0x55667788u, 0x99AABBCCu);
                        } else {
                            put_u64x2(tc.op_a, s208_f64[(ei * 2) % 12], 0xDEADBEEFCAFEBABEULL);
                            put_u64x2(tc.op_b, s208_f64[(ei * 2 + 5) % 12], 0x0123456789ABCDEFULL);
                        }
                        cv_push(cv, &tc);
                    }
                }
            }
            /* Exhaustive 8 MEM_FP_CMP ops x 8 MXCSR modes x 6 edge pairs = 384 cases */
            for (uint16_t extra = 0; extra < 8; extra++) {
                for (size_t mi = 0; mi < 8; mi++) {
                    for (size_t ei = 0; ei < 6; ei++) {
                        SseTestCase tc = make_base_case(SSE_OP_MEM_FP_CMP, SSE_CASE_DIRECTED,
                                                        s208_mxcsrs[mi], extra);
                        bool is_f64 = (extra == 2 || extra == 3 || extra == 6 || extra == 7);
                        if (is_f64) {
                            put_u64x2(tc.op_a, s208_f64[(ei * 2) % 12], s208_f64[(ei * 2 + 1) % 12]);
                            put_u64x2(tc.op_b, s208_f64[(ei * 2 + 2) % 12], s208_f64[(ei * 2 + 7) % 12]);
                        } else {
                            put_u32x4(tc.op_a, s208_f32[(ei * 2) % 12], s208_f32[(ei * 2 + 1) % 12],
                                      s208_f32[(ei * 2 + 2) % 12], s208_f32[(ei * 2 + 3) % 12]);
                            put_u32x4(tc.op_b, s208_f32[(ei * 2 + 2) % 12], s208_f32[(ei * 2 + 7) % 12],
                                      s208_f32[(ei * 2 + 4) % 12], s208_f32[(ei * 2 + 9) % 12]);
                        }
                        cv_push(cv, &tc);
                    }
                }
            }
        }
    }
}

/* ============================================================================
 * T37/T38 Native Host-SSE2 DIV* (hsse_try JIT) & SQRT* (helper fast path)
 * directed boundary + randomized safe-band corpus (ops 12..19).
 *
 * Uses an independent SplitMix64 stream so all other op hashes in
 * references/intel_f6_m85_s7_xeon8273cl_ci.json remain 100% bit-identical.
 * ============================================================================ */
static void generate_div_sqrt_fast_path_cases(CaseVec *cv, uint32_t trials_per_op, uint64_t seed)
{
    /* f32 safe-div pairs: lhs in [65..189] or +/-0.0, rhs in [65..189] non-zero,
     * plus explicit PE=1 boundary-rejection pairs (rhs=+/-0.0, exp=64/190). */
    static const uint32_t f32_div_pairs[][2] = {
        { 0x00000000u, 0x3F800000u }, /* +0.0 / +1.0 */
        { 0x80000000u, 0xBF800000u }, /* -0.0 / -1.0 */
        { 0x3F800000u, 0x40400000u }, /* +1.0 / +3.0 (inexact repeating) */
        { 0xBF800000u, 0x40E00000u }, /* -1.0 / +7.0 */
        { 0x3F800001u, 0x3F800001u }, /* exact 1.0 */
        { 0x42F6E979u, 0xC1480000u }, /* +123.456 / -12.5 */
        { (65u << 23) | 0x000000u, (189u << 23) | 0x7FFFFFu }, /* min/max safe band */
        { (189u << 23) | 0x7FFFFFu, (65u << 23) | 0x000001u }, /* max/min safe band */
        { (65u << 23) | 0x654321u, (65u << 23) | 0x123456u },
        { (189u << 23) | 0x555555u, (189u << 23) | 0x2AAAAAu },
        { 0x80000000u | (127u << 23) | 0x355555u, (127u << 23) | 0x1AAAAAu },
        { (100u << 23) | 0x7FFFFFu, 0x80000000u | (150u << 23) | 0x000001u },
        /* PE=1 fallback-boundary probes (must fall back cleanly and match SoftFloat) */
        { 0x3F800000u, 0x00000000u }, /* +1.0 / +0.0 -> +Inf + ZE */
        { 0xBF800000u, 0x80000000u }, /* -1.0 / -0.0 -> +Inf + ZE */
        { (64u << 23) | 0x7FFFFFu, (127u << 23) | 0x000000u }, /* lhs exp=64 (below band) */
        { (127u << 23) | 0x000000u, (190u << 23) | 0x000000u }, /* rhs exp=190 (above band) */
    };
    const size_t n_f32d = sizeof(f32_div_pairs) / sizeof(f32_div_pairs[0]);

    for (SseOpId op = SSE_OP_DIVPS; op <= SSE_OP_DIVSS; op++) {
        for (size_t i = 0; i < n_f32d; i++) {
            SseTestCase tc = make_base_case(op, SSE_CASE_DIRECTED,
                                            SSE_MXCSR_DEFAULT | SSE_MXCSR_PE, 0);
            if (OP_META[op].is_scalar == 1) {
                put_u32x4(tc.op_a, f32_div_pairs[i][0], 0xDEADBEEFu, 0xCAFEBABEu, 0x13579BDFu);
                put_u32x4(tc.op_b, f32_div_pairs[i][1], 0xA5A5A5A5u, 0x5A5A5A5Au, 0x0F0F0F0Fu);
            } else {
                /* Keep first 12 cases all-safe across all 4 lanes so packed hsse_try fires! */
                size_t span = (i < 12) ? 12 : n_f32d;
                size_t base_i = (i < 12) ? 0 : 0;
                (void)base_i;
                put_u32x4(tc.op_a,
                          f32_div_pairs[i][0],
                          f32_div_pairs[(i + 3) % span][0],
                          f32_div_pairs[(i + 5) % span][0],
                          f32_div_pairs[(i + 7) % span][0]);
                put_u32x4(tc.op_b,
                          f32_div_pairs[i][1],
                          f32_div_pairs[(i + 3) % span][1],
                          f32_div_pairs[(i + 5) % span][1],
                          f32_div_pairs[(i + 7) % span][1]);
            }
            cv_push(cv, &tc);
        }
    }

    static const uint64_t f64_div_pairs[][2] = {
        { 0x0000000000000000ULL, 0x3FF0000000000000ULL },
        { 0x8000000000000000ULL, 0xBFF0000000000000ULL },
        { 0x3FF0000000000000ULL, 0x4008000000000000ULL }, /* 1.0 / 3.0 */
        { 0xBFF0000000000000ULL, 0x401C000000000000ULL }, /* -1.0 / 7.0 */
        { 0x3FF0000000000001ULL, 0x3FF0000000000001ULL },
        { 0x405EDD2F1A9FBE77ULL, 0xC029000000000000ULL },
        { (514ULL << 52) | 0x0000000000000ULL, (1533ULL << 52) | 0xFFFFFFFFFFFFFULL },
        { (1533ULL << 52) | 0xFFFFFFFFFFFFFULL, (514ULL << 52) | 0x0000000000001ULL },
        { (514ULL << 52) | 0xFEDCBA9876543ULL, (514ULL << 52) | 0x123456789ABCDULL },
        { (1533ULL << 52) | 0xAAAAAAAAAAAAAULL, (1533ULL << 52) | 0x5555555555555ULL },
        { 0x8000000000000000ULL | (1023ULL << 52) | 0x3555555555555ULL, (1023ULL << 52) | 0x1AAAAAAAAAAAAULL },
        { (800ULL << 52) | 0xFFFFFFFFFFFFFULL, 0x8000000000000000ULL | (1200ULL << 52) | 0x0000000000001ULL },
        /* PE=1 fallback-boundary probes */
        { 0x3FF0000000000000ULL, 0x0000000000000000ULL },
        { 0xBFF0000000000000ULL, 0x8000000000000000ULL },
        { (513ULL << 52) | 0xFFFFFFFFFFFFFULL, (1023ULL << 52) | 0x0000000000000ULL },
        { (1023ULL << 52) | 0x0000000000000ULL, (1534ULL << 52) | 0x0000000000000ULL },
    };
    const size_t n_f64d = sizeof(f64_div_pairs) / sizeof(f64_div_pairs[0]);

    for (SseOpId op = SSE_OP_DIVPD; op <= SSE_OP_DIVSD; op++) {
        for (size_t i = 0; i < n_f64d; i++) {
            SseTestCase tc = make_base_case(op, SSE_CASE_DIRECTED,
                                            SSE_MXCSR_DEFAULT | SSE_MXCSR_PE, 0);
            if (OP_META[op].is_scalar == 2) {
                put_u64x2(tc.op_a, f64_div_pairs[i][0], 0xDEADBEEFCAFEBABEULL);
                put_u64x2(tc.op_b, f64_div_pairs[i][1], 0xA5A5A5A55A5A5A5AULL);
            } else {
                size_t span = (i < 12) ? 12 : n_f64d;
                put_u64x2(tc.op_a, f64_div_pairs[i][0], f64_div_pairs[(i + 5) % span][0]);
                put_u64x2(tc.op_b, f64_div_pairs[i][1], f64_div_pairs[(i + 5) % span][1]);
            }
            cv_push(cv, &tc);
        }
    }

    /* SQRT* safe-fast directed batch (+0.0, -0.0, positive normals [1..254]/[1..2046],
     * plus PE=1 fallback probes: -1.0, +min subnorm, +Inf, QNaN). */
    static const uint32_t f32_sqrt_vals[] = {
        0x00000000u, /* +0.0 */
        0x80000000u, /* -0.0 -> -0.0 */
        0x00800000u, /* +min normal (exp=1) */
        0x00800001u,
        0x3F800000u, /* +1.0 */
        0x40000000u, /* +2.0 */
        0x40400000u, /* +3.0 */
        0x40800000u, /* +4.0 */
        0x40490FDBu, /* +pi */
        0x42F6E979u, /* +123.456 */
        0x7F7FFFFEu, /* near +max finite */
        0x7F7FFFFFu, /* +max finite (exp=254) */
        /* PE=1 fallback probes */
        0xBF800000u, /* -1.0 -> QNaN + IE */
        0x00000001u, /* +min subnorm -> DE */
        0x7F800000u, /* +Inf */
        0x7FC00123u, /* QNaN */
    };
    const size_t n_f32q = sizeof(f32_sqrt_vals) / sizeof(f32_sqrt_vals[0]);

    for (SseOpId op = SSE_OP_SQRTPS; op <= SSE_OP_SQRTSS; op++) {
        for (size_t i = 0; i < n_f32q; i++) {
            SseTestCase tc = make_base_case(op, SSE_CASE_DIRECTED,
                                            SSE_MXCSR_DEFAULT | SSE_MXCSR_PE, 0);
            if (OP_META[op].is_scalar == 1) {
                put_u32x4(tc.op_a, 0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u);
                put_u32x4(tc.op_b, f32_sqrt_vals[i], 0xAAAAAAAAu, 0xBBBBBBBBu, 0xCCCCCCCCu);
            } else {
                size_t span = (i < 12) ? 12 : n_f32q;
                put_u32x4(tc.op_a,
                          f32_sqrt_vals[i],
                          f32_sqrt_vals[(i + 3) % span],
                          f32_sqrt_vals[(i + 5) % span],
                          f32_sqrt_vals[(i + 7) % span]);
            }
            cv_push(cv, &tc);
        }
    }

    static const uint64_t f64_sqrt_vals[] = {
        0x0000000000000000ULL, /* +0.0 */
        0x8000000000000000ULL, /* -0.0 -> -0.0 */
        0x0010000000000000ULL, /* +min normal (exp=1) */
        0x0010000000000001ULL,
        0x3FF0000000000000ULL, /* +1.0 */
        0x4000000000000000ULL, /* +2.0 */
        0x4008000000000000ULL, /* +3.0 */
        0x4010000000000000ULL, /* +4.0 */
        0x400921FB54442D18ULL, /* +pi */
        0x405EDD2F1A9FBE77ULL, /* +123.456 */
        0x7FEFFFFFFFFFFFFEULL,
        0x7FEFFFFFFFFFFFFFULL, /* +max finite (exp=2046) */
        /* PE=1 fallback probes */
        0xBFF0000000000000ULL, /* -1.0 -> QNaN + IE */
        0x0000000000000001ULL, /* +min subnorm -> DE */
        0x7FF0000000000000ULL, /* +Inf */
        0x7FF8000000000123ULL, /* QNaN */
    };
    const size_t n_f64q = sizeof(f64_sqrt_vals) / sizeof(f64_sqrt_vals[0]);

    for (SseOpId op = SSE_OP_SQRTPD; op <= SSE_OP_SQRTSD; op++) {
        for (size_t i = 0; i < n_f64q; i++) {
            SseTestCase tc = make_base_case(op, SSE_CASE_DIRECTED,
                                            SSE_MXCSR_DEFAULT | SSE_MXCSR_PE, 0);
            if (OP_META[op].is_scalar == 2) {
                put_u64x2(tc.op_a, 0x1111111122222222ULL, 0x3333333344444444ULL);
                put_u64x2(tc.op_b, f64_sqrt_vals[i], 0xAAAAAAAABBBBBBBBULL);
            } else {
                size_t span = (i < 12) ? 12 : n_f64q;
                put_u64x2(tc.op_a, f64_sqrt_vals[i], f64_sqrt_vals[(i + 5) % span]);
            }
            cv_push(cv, &tc);
        }
    }

    /* Randomized PE=1 safe-band batch for DIV* (hsse_try) and SQRT* (helper fast path) */
    uint64_t rng = seed ^ 0x4449565351525401ULL;
    uint32_t n_rand = (trials_per_op + 1u) / 2u;
    if (n_rand < 16u) {
        n_rand = 16u;
    }
    for (SseOpId op = SSE_OP_DIVPS; op <= SSE_OP_SQRTSD; op++) {
        bool is_f64 = (op == SSE_OP_DIVPD || op == SSE_OP_DIVSD ||
                       op == SSE_OP_SQRTPD || op == SSE_OP_SQRTSD);
        bool is_sqrt = (op >= SSE_OP_SQRTPS && op <= SSE_OP_SQRTSD);
        for (uint32_t t = 0; t < n_rand; t++) {
            SseTestCase tc = make_base_case(op, SSE_CASE_RANDOM,
                                            SSE_MXCSR_DEFAULT | SSE_MXCSR_PE, 0);
            if (!is_f64) {
                if (!is_sqrt) {
                    fill_rand_f32x4_safe_fast(tc.op_a, &rng, true);
                    fill_rand_f32x4_safe_fast(tc.op_b, &rng, true);
                } else {
                    uint32_t v[4];
                    for (int k = 0; k < 4; k++) {
                        uint64_t r = splitmix64(&rng);
                        uint32_t exp = 1u + (uint32_t)((r >> 32) % 254u);
                        uint32_t frac = (uint32_t)((r >> 8) & 0x7FFFFFu);
                        v[k] = ((r & 31u) == 0u) ? (uint32_t)((r >> 63) << 31) : ((exp << 23) | frac);
                    }
                    if (OP_META[op].is_scalar == 1) {
                        fill_rand_bytes16(tc.op_a, &rng);
                        put_u32x4(tc.op_b, v[0], v[1], v[2], v[3]);
                    } else {
                        put_u32x4(tc.op_a, v[0], v[1], v[2], v[3]);
                    }
                }
            } else {
                if (!is_sqrt) {
                    fill_rand_f64x2_safe_fast(tc.op_a, &rng, true);
                    fill_rand_f64x2_safe_fast(tc.op_b, &rng, true);
                } else {
                    uint64_t v[2];
                    for (int k = 0; k < 2; k++) {
                        uint64_t r = splitmix64(&rng);
                        uint64_t exp = 1ULL + ((r >> 32) % 2046ULL);
                        uint64_t frac = splitmix64(&rng) & 0x000FFFFFFFFFFFFFULL;
                        v[k] = ((r & 31u) == 0u) ? (r & (1ULL << 63)) : ((exp << 52) | frac);
                    }
                    if (OP_META[op].is_scalar == 2) {
                        fill_rand_bytes16(tc.op_a, &rng);
                        put_u64x2(tc.op_b, v[0], v[1]);
                    } else {
                        put_u64x2(tc.op_a, v[0], v[1]);
                    }
                }
            }
            cv_push(cv, &tc);
        }
    }
}

/* ============================================================================
 * Binary Corpus I/O
 * ============================================================================ */

static bool write_cases_file(const char *path, const CaseVec *cv, uint64_t seed)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "sse_verify: cannot open %s for write: %s\n", path, strerror(errno));
        return false;
    }
    SseCaseFileHeader hdr;
    memcpy(hdr.magic, SSEV_CASE_MAGIC, 8);
    hdr.count = (uint32_t)cv->count;
    hdr.reserved = 0;
    hdr.seed = seed;
    bool ok = (fwrite(&hdr, sizeof(hdr), 1, f) == 1) &&
              (cv->count == 0 || fwrite(cv->items, sizeof(SseTestCase), cv->count, f) == cv->count);
    fclose(f);
    return ok;
}

static bool read_cases_file(const char *path, SseTestCase **out_cases,
                            uint32_t *out_count, uint64_t *out_seed)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "sse_verify: cannot open %s: %s\n", path, strerror(errno));
        return false;
    }
    SseCaseFileHeader hdr;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1 || memcmp(hdr.magic, SSEV_CASE_MAGIC, 8) != 0) {
        fprintf(stderr, "sse_verify: invalid case file header in %s\n", path);
        fclose(f);
        return false;
    }
    SseTestCase *arr = (SseTestCase *)malloc((size_t)hdr.count * sizeof(SseTestCase));
    if (!arr && hdr.count > 0) {
        fclose(f);
        return false;
    }
    if (hdr.count > 0 && fread(arr, sizeof(SseTestCase), hdr.count, f) != hdr.count) {
        fprintf(stderr, "sse_verify: truncated case file %s\n", path);
        free(arr);
        fclose(f);
        return false;
    }
    fclose(f);
    *out_cases = arr;
    *out_count = hdr.count;
    if (out_seed) {
        *out_seed = hdr.seed;
    }
    return true;
}

static bool read_results_file(const char *path, SseTestResult **out_res,
                              uint32_t *out_count, SseCpuInfo *out_cpu, bool *has_cpu)
{
    if (has_cpu) {
        *has_cpu = false;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "sse_verify: cannot open %s: %s\n", path, strerror(errno));
        return false;
    }
    /* Scan forward for SSERES01 header (QEMU debugcon captures SeaBIOS banner first) */
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long fsize = ftell(f);
    if (fsize < (long)sizeof(SseResultFileHeader)) {
        fprintf(stderr, "sse_verify: result file too small: %s\n", path);
        fclose(f);
        return false;
    }
    rewind(f);
    long scan_max = (fsize < 131072L) ? fsize : 131072L;
    uint8_t *scan_buf = (uint8_t *)malloc((size_t)scan_max);
    if (!scan_buf) { fclose(f); return false; }
    size_t scan_rd = fread(scan_buf, 1, (size_t)scan_max, f);
    long found_off = -1;
    for (size_t k = 0; k + 8 <= scan_rd; k++) {
        if (memcmp(scan_buf + k, SSEV_RES_MAGIC, 8) == 0) {
            found_off = (long)k;
            break;
        }
    }
    free(scan_buf);
    if (found_off < 0 || fseek(f, found_off, SEEK_SET) != 0) {
        fprintf(stderr, "sse_verify: SSERES01 magic not found in %s\n", path);
        fclose(f);
        return false;
    }
    SseResultFileHeader hdr;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1 || memcmp(hdr.magic, SSEV_RES_MAGIC, 8) != 0) {
        fprintf(stderr, "sse_verify: invalid result file header in %s\n", path);
        fclose(f);
        return false;
    }
    SseTestResult *arr = (SseTestResult *)malloc((size_t)hdr.count * sizeof(SseTestResult));
    if (!arr && hdr.count > 0) {
        fclose(f);
        return false;
    }
    if (hdr.count > 0 && fread(arr, sizeof(SseTestResult), hdr.count, f) != hdr.count) {
        fprintf(stderr, "sse_verify: truncated result file %s\n", path);
        free(arr);
        fclose(f);
        return false;
    }
    char end_magic[8];
    if (fread(end_magic, 1, 8, f) != 8 || memcmp(end_magic, SSEV_END_MAGIC, 8) != 0) {
        fprintf(stderr, "sse_verify: missing SSEEND01 trailer in %s\n", path);
        free(arr);
        fclose(f);
        return false;
    }
    char cpu_magic[8];
    if (fread(cpu_magic, 1, 8, f) == 8 && memcmp(cpu_magic, SSEV_CPU_MAGIC, 8) == 0) {
        SseCpuInfo tmp;
        if (fread(&tmp, sizeof(tmp), 1, f) == 1) {
            if (out_cpu) {
                *out_cpu = tmp;
            }
            if (has_cpu) {
                *has_cpu = true;
            }
        }
    }
    fclose(f);
    *out_res = arr;
    *out_count = hdr.count;
    return true;
}

/* ============================================================================
 * Reference JSON Export & Comparison
 * ============================================================================ */

static void json_escape(FILE *f, const char *s)
{
    fputc('"', f);
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') {
            fputc('\\', f);
        }
        fputc(*s, f);
    }
    fputc('"', f);
}

static bool write_ref_json(const char *path, const SseCpuInfo *ci, uint64_t seed,
                           uint32_t count, const SseTestResult *res)
{
    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "sse_verify: cannot write %s: %s\n", path, strerror(errno));
        return false;
    }
    uint64_t op_hash[SSE_OP_COUNT];
    uint32_t op_cnt[SSE_OP_COUNT];
    for (int i = 0; i < SSE_OP_COUNT; i++) {
        op_hash[i] = 0xCBF29CE484222325ULL;
        op_cnt[i] = 0;
    }
    uint64_t all_hash = 0xCBF29CE484222325ULL;
    for (uint32_t i = 0; i < count; i++) {
        all_hash = fnv1a_update(all_hash, &res[i], sizeof(SseTestResult));
        if (res[i].op_id < SSE_OP_COUNT) {
            op_hash[res[i].op_id] = fnv1a_update(op_hash[res[i].op_id], &res[i], sizeof(SseTestResult));
            op_cnt[res[i].op_id]++;
        }
    }
    fprintf(f, "{\n");
    fprintf(f, "  \"format\": \"y2kbox-sse-hw-ref-v1\",\n");
    fprintf(f, "  \"seed\": \"0x%016" PRIx64 "\",\n", seed);
    fprintf(f, "  \"total_cases\": %u,\n", count);
    fprintf(f, "  \"overall_fnv1a64\": \"0x%016" PRIx64 "\",\n", all_hash);
    fprintf(f, "  \"cpu\": {\n");
    fprintf(f, "    \"vendor\": "); json_escape(f, ci->vendor); fprintf(f, ",\n");
    fprintf(f, "    \"brand\": "); json_escape(f, ci->brand); fprintf(f, ",\n");
    fprintf(f, "    \"family\": %u,\n", ci->family);
    fprintf(f, "    \"model\": %u,\n", ci->model);
    fprintf(f, "    \"stepping\": %u,\n", ci->stepping);
    fprintf(f, "    \"raw_eax\": \"0x%08x\",\n", ci->raw_eax);
    fprintf(f, "    \"mxcsr_mask\": \"0x%08x\",\n", ci->mxcsr_mask);
    fprintf(f, "    \"hypervisor\": %s,\n", ci->hypervisor ? "true" : "false");
    fprintf(f, "    \"hypervisor_vendor\": "); json_escape(f, ci->hypervisor_vendor[0] ? ci->hypervisor_vendor : "none"); fprintf(f, ",\n");
    fprintf(f, "    \"microcode\": "); json_escape(f, ci->microcode); fprintf(f, ",\n");
    fprintf(f, "    \"platform\": "); json_escape(f, ci->platform); fprintf(f, ",\n");
    fprintf(f, "    \"hw_class\": "); json_escape(f, ci->hw_class); fprintf(f, ",\n");
    fprintf(f, "    \"is_northwood\": %s\n", ci->is_northwood ? "true" : "false");
    fprintf(f, "  },\n");
    fprintf(f, "  \"ops\": {\n");
    for (int i = 0; i < SSE_OP_COUNT; i++) {
        fprintf(f, "    \"%s\": { \"cases\": %u, \"fnv1a64\": \"0x%016" PRIx64 "\" }%s\n",
                OP_META[i].name, op_cnt[i], op_hash[i], (i + 1 < SSE_OP_COUNT) ? "," : "");
    }
    fprintf(f, "  }\n");
    fprintf(f, "}\n");
    fclose(f);
    return true;
}

/* ============================================================================
 * Stage 1 Comparison: Physical SSE/SSE2 Hardware vs QEMU SoftFloat
 * ============================================================================ */

static bool f32_is_nan(uint32_t u)  { return ((u & 0x7F800000u) == 0x7F800000u) && ((u & 0x007FFFFFu) != 0); }
static bool f32_is_inf(uint32_t u)  { return (u & 0x7FFFFFFFu) == 0x7F800000u; }
static bool f32_is_zero(uint32_t u) { return (u & 0x7FFFFFFFu) == 0; }
/* All SSE-GAP-001..005 exemptions removed in PR #25. */

/* Architectural 12-bit approximation check for RCPPS/RCPSS/RSQRTPS/RSQRTSS:
 * Intel SDM Vol. 2 specifies |approx - exact| / |exact| <= 1.5 * 2^-12.
 * Hardware uses a 12-bit lookup table; QEMU SoftFloat computes exact f32. */
static bool check_approx_12bit_lane(uint32_t hw_u, uint32_t sf_u, double *out_rel_err)
{
    *out_rel_err = 0.0;
    if (hw_u == sf_u) {
        return true;
    }
    if (f32_is_nan(hw_u) && f32_is_nan(sf_u)) {
        return true;
    }
    if (f32_is_inf(hw_u) && f32_is_inf(sf_u)) {
        return (hw_u >> 31) == (sf_u >> 31);
    }
    if (f32_is_zero(hw_u) && f32_is_zero(sf_u)) {
        return (hw_u >> 31) == (sf_u >> 31);
    }
    if (f32_is_nan(hw_u) || f32_is_nan(sf_u) ||
        f32_is_inf(hw_u) || f32_is_inf(sf_u)) {
        return false;
    }
    /* Subnormal underflow to zero for RCP of very large inputs ([2^126, max_normal]) */
    if ((hw_u & 0x7F800000u) == 0 && (sf_u & 0x7F800000u) == 0) {
        return (hw_u >> 31) == (sf_u >> 31);
    }
    float hw_f, sf_f;
    memcpy(&hw_f, &hw_u, 4);
    memcpy(&sf_f, &sf_u, 4);
    double h = (double)hw_f;
    double s = (double)sf_f;
    if ((hw_u >> 31) != (sf_u >> 31) && (h != 0.0 || s != 0.0)) {
        return false;
    }
    double denom = fabs(s);
    if (denom == 0.0) {
        return false;
    }
    double rel = fabs(h - s) / denom;
    *out_rel_err = rel;
    return rel <= (1.5005 / 4096.0);
}

typedef enum {
    S1_PASS = 0,
    S1_GAP_001, /* ldmxcsr reserved high bits do not raise #GP(0) */
    S1_GAP_002, /* unmasked SSE/SSE2 exceptions do not deliver #XM(19) */
    S1_GAP_003, /* dual-NaN selection uses x87 larger-significand rule (fpu_helper.c:181 TODO) */
    S1_GAP_004, /* MIN/MAX under MXCSR.DAZ=1 returns raw un-flushed subnormal */
    S1_GAP_005, /* RCP/RSQRT does not flush subnormal inputs to +/-0.0 -> +/-Inf */
    S1_FAIL
} Stage1Outcome;

static Stage1Outcome classify_stage1_case(const SseTestCase *tc,
                                          const SseTestResult *hw,
                                          const SseTestResult *sf,
                                          bool strict_hw,
                                          const char **reason_out,
                                          double *max_approx_err)
{
    const SseOpMeta *m = &OP_META[tc->op_id];
    (void)strict_hw; /* PR #25: all SSE-GAP-001..005 fixed and strictly enforced */
    *reason_out = "";

    /* Guarded fault checks */
    if (m->cmp_class == SSE_CMP_FAULT_CHECK) {
        if (tc->op_id == SSE_OP_SEQ_ALIGN_GP) {
            if (hw->faulted != SSE_FAULT_GP || sf->faulted != SSE_FAULT_GP) {
                *reason_out = "aligned MOVAPS/MOVAPD/MOVDQA failed to raise #GP(13)";
                return S1_FAIL;
            }
            if (hw->mxcsr_after != sf->mxcsr_after) {
                *reason_out = "MXCSR changed across #GP";
                return S1_FAIL;
            }
            return S1_PASS;
        }
        if (tc->op_id == SSE_OP_SEQ_MXCSR_RES_GP) {
            if (hw->faulted != SSE_FAULT_GP) {
                *reason_out = "host hardware did not raise #GP on reserved MXCSR bits";
                return S1_FAIL;
            }
            if (sf->faulted != SSE_FAULT_GP) {
                *reason_out = "SSE-GAP-001 regression: LDMXCSR with reserved bits did not raise #GP(0)";
                return S1_FAIL;
            }
            if (hw->mxcsr_after != sf->mxcsr_after) {
                *reason_out = "SSE-GAP-001 regression: MXCSR modified across reserved-bit #GP(0)";
                return S1_FAIL;
            }
            if (memcmp(hw->xmm0, sf->xmm0, 16) != 0 || memcmp(hw->xmm1, sf->xmm1, 16) != 0) {
                *reason_out = "SSE-GAP-001 regression: XMM modified across reserved-bit #GP(0)";
                return S1_FAIL;
            }
            return S1_PASS;
        }
        if (tc->op_id == SSE_OP_SEQ_UNMASKED_XM) {
            if (hw->faulted != SSE_FAULT_XM) {
                *reason_out = "host hardware did not raise #XM on unmasked SIMD exception";
                return S1_FAIL;
            }
            if (sf->faulted != SSE_FAULT_XM) {
                *reason_out = "SSE-GAP-002 regression: unmasked SIMD exception did not deliver #XM(19)";
                return S1_FAIL;
            }
            if (hw->mxcsr_after != sf->mxcsr_after) {
                *reason_out = "SSE-GAP-002 regression: MXCSR_after mismatch on #XM(19)";
                return S1_FAIL;
            }
            if (memcmp(hw->xmm0, sf->xmm0, 16) != 0 || memcmp(hw->xmm1, sf->xmm1, 16) != 0) {
                *reason_out = "SSE-GAP-002 regression: XMM destination not preserved on #XM(19)";
                return S1_FAIL;
            }
            if (hw->gpr_out != sf->gpr_out) {
                *reason_out = "SSE-GAP-002 regression: GPR destination not preserved on #XM(19)";
                return S1_FAIL;
            }
            return S1_PASS;
        }
    }

    if (hw->faulted != sf->faulted) {
        *reason_out = "faulted mismatch";
        return S1_FAIL;
    }

    /* 12-bit approximation instructions (RCPPS/RCPSS/RSQRTPS/RSQRTSS) */
    if (m->cmp_class == SSE_CMP_APPROX_12BIT) {
        if (hw->mxcsr_after != sf->mxcsr_after) {
            *reason_out = "MXCSR mismatch on RCP/RSQRT";
            return S1_FAIL;
        }
        if (memcmp(hw->xmm1, sf->xmm1, 16) != 0) {
            *reason_out = "xmm1 modified unexpectedly on RCP/RSQRT";
            return S1_FAIL;
        }
        int active_lanes = (m->is_scalar == 1) ? 1 : 4;
        if (active_lanes == 1 && memcmp(hw->xmm0 + 4, sf->xmm0 + 4, 12) != 0) {
            *reason_out = "scalar RCPSS/RSQRTSS upper lanes not preserved";
            return S1_FAIL;
        }
        for (int lane = 0; lane < active_lanes; lane++) {
            uint32_t hu = get_u32(hw->xmm0 + lane * 4);
            uint32_t su = get_u32(sf->xmm0 + lane * 4);
            double rel = 0.0;
            if (!check_approx_12bit_lane(hu, su, &rel)) {
                *reason_out = "RCP/RSQRT exceeded architectural 1.5*2^-12 bound or special-case mismatch";
                return S1_FAIL;
            }
            if (rel > *max_approx_err) {
                *max_approx_err = rel;
            }
        }
        return S1_PASS;
    }

    /* Check non-xmm0 fields first (must ALWAYS match bit-for-bit!) */
    if ((m->chk_mask & SSE_CHK_XMM1) && memcmp(hw->xmm1, sf->xmm1, 16) != 0) {
        *reason_out = "xmm1 bit mismatch";
        return S1_FAIL;
    }
    if ((m->chk_mask & SSE_CHK_MXCSR) && hw->mxcsr_after != sf->mxcsr_after) {
        *reason_out = "MXCSR_after mismatch";
        return S1_FAIL;
    }
    if ((m->chk_mask & SSE_CHK_EFLAGS) &&
        (hw->eflags & SSE_COMIS_EFLAGS_MASK) != (sf->eflags & SSE_COMIS_EFLAGS_MASK)) {
        *reason_out = "EFLAGS mismatch";
        return S1_FAIL;
    }
    if ((m->chk_mask & SSE_CHK_GPR) && hw->gpr_out != sf->gpr_out) {
        *reason_out = "gpr_out mismatch";
        return S1_FAIL;
    }
    if ((m->chk_mask & SSE_CHK_MXCSR_MID) && hw->mxcsr_mid != sf->mxcsr_mid) {
        *reason_out = "mxcsr_mid mismatch";
        return S1_FAIL;
    }
    if (m->chk_mask & SSE_CHK_X87) {
        if (hw->x87_cw_after != sf->x87_cw_after || hw->x87_sw != sf->x87_sw) {
            *reason_out = "x87 SW/CW mismatch";
            return S1_FAIL;
        }
    }
    if ((m->chk_mask & SSE_CHK_XMM0) && memcmp(hw->xmm0, sf->xmm0, 16) != 0) {
        *reason_out = "xmm0 bit mismatch";
        return S1_FAIL;
    }
    return S1_PASS;
}

/* ============================================================================
 * Stage 0 Verifier Self-Test: Prove Stage 1 Comparator Rejects All Fixed
 * SSE-GAP-001..005 Regressions (Zero Silent Masking!)
 * ============================================================================ */
static int cmd_verifier_self_test(void)
{
    uint32_t total = 0, passed = 0, failed = 0;
    const char *reason = "";
    double rel = 0.0;

#define CHECK_SVST(label, tc_ptr, hw_r, sf_r, expect_out) do { \
    total++; \
    reason = ""; \
    rel = 0.0; \
    Stage1Outcome got = classify_stage1_case((tc_ptr), &(hw_r), &(sf_r), false, &reason, &rel); \
    if (got == (expect_out)) { \
        passed++; \
    } else { \
        failed++; \
        fprintf(stderr, "SSE_VERIFIER_SELF_TEST_FAIL [%s]: expected=%d got=%d reason=%s\n", \
                (label), (int)(expect_out), (int)got, reason); \
    } \
} while (0)

    /* 1. Positive control: matching ADDPS passes */
    {
        SseTestCase tc = make_base_case(SSE_OP_ADDPS, SSE_CASE_DIRECTED, SSE_MXCSR_DEFAULT, 0);
        SseTestResult r;
        memset(&r, 0, sizeof(r));
        r.op_id = tc.op_id;
        r.mxcsr_after = SSE_MXCSR_DEFAULT;
        put_u32x4(r.xmm0, 0x40400000u, 0, 0, 0);
        CHECK_SVST("positive_addps_pass", &tc, r, r, S1_PASS);
    }

    /* 2. SSE-GAP-001: missing #GP on reserved MXCSR must S1_FAIL */
    {
        SseTestCase tc = make_base_case(SSE_OP_SEQ_MXCSR_RES_GP, SSE_CASE_DIRECTED, 0x00011F80u, 0);
        SseTestResult hw, sf;
        memset(&hw, 0, sizeof(hw));
        hw.op_id = tc.op_id;
        hw.faulted = SSE_FAULT_GP;
        hw.mxcsr_after = SSE_MXCSR_DEFAULT;
        sf = hw;
        CHECK_SVST("gap001_matching_gp_pass", &tc, hw, sf, S1_PASS);
        sf.faulted = SSE_FAULT_NONE;
        CHECK_SVST("gap001_missing_gp_fails", &tc, hw, sf, S1_FAIL);
        sf = hw;
        sf.mxcsr_after = 0x00011F80u;
        CHECK_SVST("gap001_mxcsr_mutated_fails", &tc, hw, sf, S1_FAIL);
    }

    /* 3. SSE-GAP-002: missing #XM, wrong MXCSR, or clobbered dest must S1_FAIL */
    {
        SseTestCase tc = make_base_case(SSE_OP_SEQ_UNMASKED_XM, SSE_CASE_DIRECTED,
                                        SSE_MXCSR_DEFAULT & ~0x0200u, 0);
        SseTestResult hw, sf;
        memset(&hw, 0, sizeof(hw));
        hw.op_id = tc.op_id;
        hw.faulted = SSE_FAULT_XM;
        hw.mxcsr_after = (SSE_MXCSR_DEFAULT & ~0x0200u) | SSE_MXCSR_ZE;
        put_u32x4(hw.xmm0, 0x3F800000u, 0xDEADBEEFu, 0, 0);
        sf = hw;
        CHECK_SVST("gap002_matching_xm_pass", &tc, hw, sf, S1_PASS);
        sf.faulted = SSE_FAULT_NONE;
        CHECK_SVST("gap002_missing_xm_fails", &tc, hw, sf, S1_FAIL);
        sf = hw;
        sf.mxcsr_after |= SSE_MXCSR_PE;
        CHECK_SVST("gap002_wrong_mxcsr_fails", &tc, hw, sf, S1_FAIL);
        sf = hw;
        put_u32x4(sf.xmm0, 0x7F800000u, 0xDEADBEEFu, 0, 0);
        CHECK_SVST("gap002_clobbered_dest_fails", &tc, hw, sf, S1_FAIL);
    }

    /* 4. SSE-GAP-003: 2-NaN x87 larger-significand selection must S1_FAIL */
    {
        SseTestCase tc = make_base_case(SSE_OP_ADDSS, SSE_CASE_DIRECTED, SSE_MXCSR_DEFAULT, 0);
        put_u32x4(tc.op_a, 0x7FC00001u, 0, 0, 0);
        put_u32x4(tc.op_b, 0x7FC00002u, 0, 0, 0);
        SseTestResult hw, sf;
        memset(&hw, 0, sizeof(hw));
        hw.op_id = tc.op_id;
        hw.mxcsr_after = SSE_MXCSR_DEFAULT;
        put_u32x4(hw.xmm0, 0x7FC00001u, 0, 0, 0);
        sf = hw;
        put_u32x4(sf.xmm0, 0x7FC00002u, 0, 0, 0);
        CHECK_SVST("gap003_dual_nan_x87_fails", &tc, hw, sf, S1_FAIL);
    }

    /* 5. SSE-GAP-004: DAZ=1 MINSS un-flushed subnormal must S1_FAIL */
    {
        SseTestCase tc = make_base_case(SSE_OP_MINSS, SSE_CASE_DIRECTED,
                                        SSE_MXCSR_DEFAULT | SSE_MXCSR_DAZ, 0);
        put_u32x4(tc.op_a, 0x7FC00001u, 0, 0, 0);
        put_u32x4(tc.op_b, 0x00000001u, 0, 0, 0);
        SseTestResult hw, sf;
        memset(&hw, 0, sizeof(hw));
        hw.op_id = tc.op_id;
        hw.mxcsr_after = SSE_MXCSR_DEFAULT | SSE_MXCSR_DAZ | SSE_MXCSR_IE;
        put_u32x4(hw.xmm0, 0x00000000u, 0, 0, 0);
        sf = hw;
        put_u32x4(sf.xmm0, 0x00000001u, 0, 0, 0);
        CHECK_SVST("gap004_daz_minmax_subnorm_fails", &tc, hw, sf, S1_FAIL);
    }

    /* 6. SSE-GAP-005: RCPSS/RSQRTSS un-flushed subnormal input must S1_FAIL */
    {
        SseTestCase tc = make_base_case(SSE_OP_RCPSS, SSE_CASE_DIRECTED, SSE_MXCSR_DEFAULT, 0);
        put_u32x4(tc.op_b, 0x00000001u, 0, 0, 0);
        SseTestResult hw, sf;
        memset(&hw, 0, sizeof(hw));
        hw.op_id = tc.op_id;
        hw.mxcsr_after = SSE_MXCSR_DEFAULT;
        put_u32x4(hw.xmm0, 0x7F800000u, 0, 0, 0);
        sf = hw;
        put_u32x4(sf.xmm0, 0x7F7FFFFFu, 0, 0, 0);
        CHECK_SVST("gap005_rcpss_subnorm_fails", &tc, hw, sf, S1_FAIL);

        tc = make_base_case(SSE_OP_RSQRTSS, SSE_CASE_DIRECTED, SSE_MXCSR_DEFAULT, 0);
        put_u32x4(tc.op_b, 0x80000001u, 0, 0, 0);
        hw.op_id = tc.op_id;
        put_u32x4(hw.xmm0, 0xFF800000u, 0, 0, 0);
        sf = hw;
        put_u32x4(sf.xmm0, 0xFFC00000u, 0, 0, 0);
        CHECK_SVST("gap005_rsqrtss_neg_subnorm_fails", &tc, hw, sf, S1_FAIL);
    }

    /* 7. COMISS EFLAGS mismatch must S1_FAIL */
    {
        SseTestCase tc = make_base_case(SSE_OP_COMISS, SSE_CASE_DIRECTED, SSE_MXCSR_DEFAULT, 0);
        SseTestResult hw, sf;
        memset(&hw, 0, sizeof(hw));
        hw.op_id = tc.op_id;
        hw.mxcsr_after = SSE_MXCSR_DEFAULT;
        hw.eflags = 0x0045u;
        sf = hw;
        sf.eflags = 0x0000u;
        CHECK_SVST("comiss_eflags_mismatch_fails", &tc, hw, sf, S1_FAIL);
    }

#undef CHECK_SVST

    printf("STAGE0_VERIFIER_SELF_TEST total=%u passed=%u failed=%u\n", total, passed, failed);
    return failed ? 1 : 0;
}

static int cmd_compare_stage1(const char *cases_path, const char *hw_path,
                              const char *sf_path, bool strict_hw, const char *summary_md)
{
    SseTestCase *cases = NULL;
    SseTestResult *hw = NULL, *sf = NULL;
    uint32_t n_cases = 0, n_hw = 0, n_sf = 0;
    uint64_t seed = 0;
    SseCpuInfo hw_cpu;
    bool has_cpu = false;

    if (!read_cases_file(cases_path, &cases, &n_cases, &seed) ||
        !read_results_file(hw_path, &hw, &n_hw, &hw_cpu, &has_cpu) ||
        !read_results_file(sf_path, &sf, &n_sf, NULL, NULL)) {
        free(cases); free(hw); free(sf);
        return 1;
    }
    if (n_cases != n_hw || n_cases != n_sf) {
        fprintf(stderr, "sse_verify: Stage 1 count mismatch (cases=%u hw=%u soft=%u)\n",
                n_cases, n_hw, n_sf);
        free(cases); free(hw); free(sf);
        return 1;
    }

    uint32_t passed = 0, known_gaps = 0, failed = 0;
    uint32_t g1 = 0, g2 = 0, g3 = 0, g4 = 0, g5 = 0;
    double max_approx_err = 0.0;
    uint32_t printed_fails = 0;

    for (uint32_t i = 0; i < n_cases; i++) {
        if (hw[i].case_id != cases[i].case_id || sf[i].case_id != cases[i].case_id ||
            hw[i].op_id != cases[i].op_id || sf[i].op_id != cases[i].op_id) {
            fprintf(stderr, "sse_verify: Stage 1 record alignment mismatch at index %u\n", i);
            free(cases); free(hw); free(sf);
            return 1;
        }
        const char *reason = "";
        Stage1Outcome out = classify_stage1_case(&cases[i], &hw[i], &sf[i],
                                                 strict_hw, &reason, &max_approx_err);
        uint16_t op = cases[i].op_id;
        if (out == S1_PASS) {
            passed++;
        } else if (out != S1_FAIL) {
            known_gaps++;
            if (out == S1_GAP_001) g1++;
            else if (out == S1_GAP_002) g2++;
            else if (out == S1_GAP_003) g3++;
            else if (out == S1_GAP_004) g4++;
            else if (out == S1_GAP_005) g5++;
        } else {
            failed++;
            if (printed_fails < 25u) {
                char ha[40], hb[40], h0[40], s0[40];
                fmt_xmm_hex(cases[i].op_a, ha);
                fmt_xmm_hex(cases[i].op_b, hb);
                fmt_xmm_hex(hw[i].xmm0, h0);
                fmt_xmm_hex(sf[i].xmm0, s0);
                fprintf(stderr,
                        "STAGE1 FAIL case=%u op=%s(%u) extra=%u mxcsr=0x%08x x87cw=0x%04x: %s\n"
                        "  in_a=%s  in_b=%s\n"
                        "  HW: xmm0=%s mxcsr=0x%08x mid=0x%08x ef=0x%04x gpr=0x%08x x87=%04x/%04x fault=%u\n"
                        "  SF: xmm0=%s mxcsr=0x%08x mid=0x%08x ef=0x%04x gpr=0x%08x x87=%04x/%04x fault=%u\n",
                        cases[i].case_id, OP_META[op].name, op, cases[i].extra,
                        cases[i].mxcsr, cases[i].x87_cw, reason,
                        ha, hb,
                        h0, hw[i].mxcsr_after, hw[i].mxcsr_mid, hw[i].eflags, hw[i].gpr_out,
                        hw[i].x87_cw_after, hw[i].x87_sw, hw[i].faulted,
                        s0, sf[i].mxcsr_after, sf[i].mxcsr_mid, sf[i].eflags, sf[i].gpr_out,
                        sf[i].x87_cw_after, sf[i].x87_sw, sf[i].faulted);
                printed_fails++;
            }
        }
    }

    printf("STAGE1_SUMMARY total=%u passed=%u known_gaps=%u failed=%u strict_hw=%d max_12bit_rel_err=%.6e\n",
           n_cases, passed, known_gaps, failed, strict_hw ? 1 : 0, max_approx_err);
    if (known_gaps > 0) {
        printf("STAGE1_KNOWN_GAPS SSE-GAP-001(ldmxcsr_gp)=%u SSE-GAP-002(unmasked_xm)=%u "
               "SSE-GAP-003(dual_nan_x87)=%u SSE-GAP-004(daz_minmax)=%u SSE-GAP-005(rcp_subnormal)=%u\n",
               g1, g2, g3, g4, g5);
    }

    if (summary_md && summary_md[0]) {
        FILE *md = fopen(summary_md, "a");
        if (md) {
            fprintf(md, "### Stage 1: Physical SSE/SSE2 Hardware vs QEMU SoftFloat/TCG\n\n");
            if (has_cpu) {
                fprintf(md, "- **Host Silicon:** `%s` (`%s`, Family %u Model %u Stepping %u, MXCSR_MASK=`0x%08x`, class=`%s`, northwood=`%s`)\n",
                        hw_cpu.brand, hw_cpu.vendor, hw_cpu.family, hw_cpu.model,
                        hw_cpu.stepping, hw_cpu.mxcsr_mask, hw_cpu.hw_class,
                        hw_cpu.is_northwood ? "YES" : "NO");
            }
            fprintf(md, "- **Corpus:** %u cases across %d SSE/SSE2 ops (seed `0x%016" PRIx64 "`)\n",
                    n_cases, SSE_OP_COUNT, seed);
            fprintf(md, "- **Result:** **%s** — %u passed, %u documented upstream QEMU gaps, %u unexpected failures (max RCP/RSQRT rel err `%.3e` <= `3.662e-04`)\n",
                    failed == 0 ? "PASS" : "FAIL", passed, known_gaps, failed, max_approx_err);
            if (known_gaps > 0) {
                fprintf(md, "- **Documented Upstream QEMU SoftFloat/TCG Gaps (fail under `--strict-hw`):**\n");
                fprintf(md, "  - `SSE-GAP-001` (`HELPER(ldmxcsr)` reserved-bit `#GP`): %u cases\n", g1);
                fprintf(md, "  - `SSE-GAP-002` (unmasked `#XM` trap delivery): %u cases\n", g2);
                fprintf(md, "  - `SSE-GAP-003` (`fpu_helper.c:181` `float_2nan_prop_x87` dual-NaN rule): %u cases\n", g3);
                fprintf(md, "  - `SSE-GAP-004` (`ops_sse.h` `FPU_MIN/MAX` un-flushed subnormal under `DAZ=1`): %u cases\n", g4);
                fprintf(md, "  - `SSE-GAP-005` (`ops_sse.h` `RCP*/RSQRT*` un-flushed subnormal input): %u cases\n", g5);
            }
            fprintf(md, "\n");
            fclose(md);
        }
    }

    free(cases); free(hw); free(sf);
    return (failed == 0) ? 0 : 1;
}

/* ============================================================================
 * Stage 2 Comparison: Native Host-SSE2 Fast Path vs QEMU SoftFloat (100% exact)
 * ============================================================================ */

static int cmd_compare_stage2(const char *cases_path, const char *fast_path,
                              const char *sf_path, const char *label, const char *summary_md)
{
    SseTestCase *cases = NULL;
    SseTestResult *fast = NULL, *sf = NULL;
    uint32_t n_cases = 0, n_fast = 0, n_sf = 0;
    uint64_t seed = 0;

    if (!read_cases_file(cases_path, &cases, &n_cases, &seed) ||
        !read_results_file(fast_path, &fast, &n_fast, NULL, NULL) ||
        !read_results_file(sf_path, &sf, &n_sf, NULL, NULL)) {
        free(cases); free(fast); free(sf);
        return 1;
    }
    if (n_cases != n_fast || n_cases != n_sf) {
        fprintf(stderr, "sse_verify: Stage 2 count mismatch (cases=%u fast=%u soft=%u)\n",
                n_cases, n_fast, n_sf);
        free(cases); free(fast); free(sf);
        return 1;
    }

    uint32_t passed = 0, failed = 0, printed = 0;
    uint64_t fast_hash = 0xCBF29CE484222325ULL;
    uint64_t sf_hash   = 0xCBF29CE484222325ULL;

    for (uint32_t i = 0; i < n_cases; i++) {
        fast_hash = fnv1a_update(fast_hash, &fast[i], sizeof(SseTestResult));
        sf_hash   = fnv1a_update(sf_hash, &sf[i], sizeof(SseTestResult));
        if (memcmp(&fast[i], &sf[i], sizeof(SseTestResult)) == 0) {
            passed++;
        } else {
            failed++;
            if (printed < 25u) {
                uint16_t op = cases[i].op_id;
                char ha[40], hb[40], f0[40], s0[40];
                fmt_xmm_hex(cases[i].op_a, ha);
                fmt_xmm_hex(cases[i].op_b, hb);
                fmt_xmm_hex(fast[i].xmm0, f0);
                fmt_xmm_hex(sf[i].xmm0, s0);
                fprintf(stderr,
                        "STAGE2 FAIL (%s) case=%u op=%s(%u) extra=%u mxcsr=0x%08x x87cw=0x%04x\n"
                        "  in_a=%s  in_b=%s\n"
                        "  FAST: xmm0=%s mxcsr=0x%08x mid=0x%08x ef=0x%04x gpr=0x%08x x87=%04x/%04x fault=%u\n"
                        "  SOFT: xmm0=%s mxcsr=0x%08x mid=0x%08x ef=0x%04x gpr=0x%08x x87=%04x/%04x fault=%u\n",
                        label, cases[i].case_id,
                        (op < SSE_OP_COUNT) ? OP_META[op].name : "INVALID", op,
                        cases[i].extra, cases[i].mxcsr, cases[i].x87_cw,
                        ha, hb,
                        f0, fast[i].mxcsr_after, fast[i].mxcsr_mid, fast[i].eflags, fast[i].gpr_out,
                        fast[i].x87_cw_after, fast[i].x87_sw, fast[i].faulted,
                        s0, sf[i].mxcsr_after, sf[i].mxcsr_mid, sf[i].eflags, sf[i].gpr_out,
                        sf[i].x87_cw_after, sf[i].x87_sw, sf[i].faulted);
                printed++;
            }
        }
    }

    printf("STAGE2_SUMMARY label=\"%s\" total=%u passed=%u failed=%u fnv1a64=0x%016" PRIx64 "\n",
           label, n_cases, passed, failed, fast_hash);

    if (summary_md && summary_md[0]) {
        FILE *md = fopen(summary_md, "a");
        if (md) {
            fprintf(md, "### Stage 2 (%s)\n\n", label);
            fprintf(md, "- **Result:** **%s** — %u / %u cases 100%% bit-exact (FNV-1a64 `0x%016" PRIx64 "` vs `0x%016" PRIx64 "`)\n\n",
                    failed == 0 ? "PASS" : "FAIL", passed, n_cases, fast_hash, sf_hash);
            fclose(md);
        }
    }

    free(cases); free(fast); free(sf);
    return (failed == 0) ? 0 : 1;
}

/* ============================================================================
 * Reference JSON Cross-Silicon Comparison
 * ============================================================================ */

static bool extract_json_str(const char *buf, const char *key, char *out, size_t out_sz)
{
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(buf, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return false;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < out_sz) {
        out[i++] = *p++;
    }
    out[i] = '\0';
    return true;
}

static char *slurp_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    rewind(f);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    buf[rd] = '\0';
    fclose(f);
    return buf;
}

static int cmd_compare_ref(const char *ref_path, const char *curr_path, const char *summary_md)
{
    char *a = slurp_file(ref_path);
    char *b = slurp_file(curr_path);
    if (!a || !b) {
        fprintf(stderr, "sse_verify: cannot read reference JSON files (%s, %s)\n", ref_path, curr_path);
        free(a); free(b);
        return 1;
    }
    int exact_diffs = 0, approx_diffs = 0;
    for (int i = 0; i < SSE_OP_COUNT; i++) {
        char pat[128];
        snprintf(pat, sizeof(pat), "\"%s\":", OP_META[i].name);
        const char *pa = strstr(a, pat);
        const char *pb = strstr(b, pat);
        if (!pa || !pb) continue;
        char ha[64] = "", hb[64] = "";
        if (!extract_json_str(pa, "fnv1a64", ha, sizeof(ha)) ||
            !extract_json_str(pb, "fnv1a64", hb, sizeof(hb))) {
            continue;
        }
        if (strcmp(ha, hb) != 0) {
            if (OP_META[i].cmp_class == SSE_CMP_APPROX_12BIT) {
                approx_diffs++;
                printf("REF_NOTE op=%s differs across microarchitectures (expected for 12-bit approx: ref=%s curr=%s)\n",
                       OP_META[i].name, ha, hb);
            } else {
                exact_diffs++;
                fprintf(stderr, "REF_DIFF op=%s ref=%s curr=%s\n", OP_META[i].name, ha, hb);
            }
        }
    }
    printf("REF_COMPARE exact_diffs=%d approx_diffs=%d\n", exact_diffs, approx_diffs);
    if (summary_md && summary_md[0]) {
        FILE *md = fopen(summary_md, "a");
        if (md) {
            fprintf(md, "- **Reference Corpus Comparison (`%s`):** %d exact op diffs, %d expected 12-bit approx diffs\n\n",
                    ref_path, exact_diffs, approx_diffs);
            fclose(md);
        }
    }
    free(a); free(b);
    return (exact_diffs == 0) ? 0 : 1;
}

/* ============================================================================
 * Stage 1 Native Hardware Execution Driver
 * ============================================================================ */

static int cmd_run_hw(const char *cases_path, const char *out_bin,
                      const char *ref_json, bool require_northwood)
{
    SseCpuInfo ci;
    detect_cpu_info(&ci);
    if (!ci.has_sse || !ci.has_sse2) {
        fprintf(stderr, "sse_verify: UNAVAILABLE — host CPU lacks SSE/SSE2\n");
        return 3;
    }
    if (require_northwood && !ci.is_northwood) {
        fprintf(stderr, "sse_verify: UNAVAILABLE — --require-northwood requested, but host is %s (F%u M%u S%u, hypervisor=%d)\n",
                ci.brand, ci.family, ci.model, ci.stepping, ci.hypervisor);
        return 3;
    }

    SseTestCase *cases = NULL;
    uint32_t count = 0;
    uint64_t seed = 0;
    if (!read_cases_file(cases_path, &cases, &count, &seed)) {
        return 1;
    }

    SseTestResult *res = (SseTestResult *)calloc(count ? count : 1, sizeof(SseTestResult));
    if (!res) {
        free(cases);
        return 1;
    }

    if (!install_hw_traps()) {
        free(cases);
        free(res);
        return 3;
    }

    uint32_t gp_traps = 0, xm_traps = 0, mf_traps = 0;
    for (uint32_t i = 0; i < count; i++) {
        sse_hw_exec_case(&cases[i], &res[i]);
        if (res[i].faulted == SSE_FAULT_GP) gp_traps++;
        else if (res[i].faulted == SSE_FAULT_XM) xm_traps++;
        else if (res[i].faulted == SSE_FAULT_MF) mf_traps++;
    }

    uninstall_hw_traps();

    FILE *f = fopen(out_bin, "wb");
    if (!f) {
        fprintf(stderr, "sse_verify: cannot open %s for write: %s\n", out_bin, strerror(errno));
        free(cases); free(res);
        return 1;
    }
    SseResultFileHeader hdr;
    memcpy(hdr.magic, SSEV_RES_MAGIC, 8);
    hdr.count = count;
    hdr.reserved = 0;
    bool ok = (fwrite(&hdr, sizeof(hdr), 1, f) == 1) &&
              (count == 0 || fwrite(res, sizeof(SseTestResult), count, f) == count) &&
              (fwrite(SSEV_END_MAGIC, 1, 8, f) == 8) &&
              (fwrite(SSEV_CPU_MAGIC, 1, 8, f) == 8) &&
              (fwrite(&ci, sizeof(ci), 1, f) == 1);
    fclose(f);
    if (!ok) {
        fprintf(stderr, "sse_verify: failed writing %s\n", out_bin);
        free(cases); free(res);
        return 1;
    }

    if (ref_json && ref_json[0]) {
        if (!write_ref_json(ref_json, &ci, seed, count, res)) {
            free(cases); free(res);
            return 1;
        }
    }

    printf("HW_RUN_OK cases=%u gp_traps=%u xm_traps=%u mf_traps=%u cpu=\"%s\" class=%s northwood=%d\n",
           count, gp_traps, xm_traps, mf_traps, ci.brand, ci.hw_class, ci.is_northwood);

    free(cases);
    free(res);
    return 0;
}

/* ============================================================================
 * CLI Entry Point
 * ============================================================================ */

static bool write_results_bin(const char *path, const SseTestResult *res, uint32_t count)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "sse_verify: cannot open %s for write: %s\n", path, strerror(errno));
        return false;
    }
    SseResultFileHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, SSEV_RES_MAGIC, 8);
    hdr.count = count;
    bool ok = (fwrite(&hdr, sizeof(hdr), 1, f) == 1) &&
              (count == 0 || fwrite(res, sizeof(SseTestResult), count, f) == count) &&
              (fwrite(SSEV_END_MAGIC, 1, 8, f) == 8);
    fclose(f);
    return ok;
}

static int cmd_extract_op(const char *in_cases_path, const char *in_res_path,
                          const char *op_name, const char *out_cases_path,
                          const char *out_res_path)
{
    int target_op = find_op_by_name(op_name);
    if (target_op < 0) {
        fprintf(stderr, "sse_verify: unknown op '%s'\n", op_name);
        return 2;
    }
    SseTestCase *cases = NULL;
    SseTestResult *res = NULL;
    uint32_t n_cases = 0, n_res = 0;
    uint64_t seed = 0;
    if (!read_cases_file(in_cases_path, &cases, &n_cases, &seed)) {
        return 1;
    }
    if (!read_results_file(in_res_path, &res, &n_res, NULL, NULL)) {
        free(cases);
        return 1;
    }
    if (n_cases != n_res) {
        fprintf(stderr, "sse_verify: extract-op count mismatch (cases=%u res=%u)\n",
                n_cases, n_res);
        free(cases);
        free(res);
        return 1;
    }
    CaseVec out_cv;
    cv_init(&out_cv, -1, -1);
    SseTestResult *out_res = (SseTestResult *)malloc((size_t)n_cases * sizeof(SseTestResult));
    if (!out_res) {
        fprintf(stderr, "sse_verify: out of memory\n");
        free(cases);
        free(res);
        return 1;
    }
    uint32_t out_n = 0;
    for (uint32_t i = 0; i < n_cases; i++) {
        if (cases[i].op_id == (uint16_t)target_op) {
            if (cases[i].case_id != res[i].case_id) {
                fprintf(stderr, "sse_verify: extract-op case_id mismatch at %u\n", i);
                free(out_res);
                cv_free(&out_cv);
                free(cases);
                free(res);
                return 1;
            }
            if (out_cv.count == out_cv.cap) {
                size_t ncap = out_cv.cap ? out_cv.cap * 2 : 512;
                SseTestCase *p2 = (SseTestCase *)realloc(out_cv.items, ncap * sizeof(SseTestCase));
                if (!p2) {
                    fprintf(stderr, "sse_verify: out of memory\n");
                    free(out_res);
                    cv_free(&out_cv);
                    free(cases);
                    free(res);
                    return 1;
                }
                out_cv.items = p2;
                out_cv.cap = ncap;
            }
            out_cv.items[out_cv.count++] = cases[i];
            out_res[out_n++] = res[i];
        }
    }
    bool ok = write_cases_file(out_cases_path, &out_cv, seed) &&
              write_results_bin(out_res_path, out_res, out_n);
    printf("EXTRACT_OP_OK op=%s count=%u\n", op_name, out_n);
    free(out_res);
    cv_free(&out_cv);
    free(cases);
    free(res);
    return ok ? 0 : 1;
}

static void usage(void)
{
    fprintf(stderr,
            "Usage:\n"
            "  sse_verify --cpu-info\n"
            "  sse_verify --verifier-self-test\n"
            "  sse_verify --gen-cases OUT [--tier fast|ci|nightly] [--trials N] [--seed HEX] [--op NAME] [--case-id N]\n"
            "  sse_verify --run-hw CASES OUT_BIN [--ref-json OUT.json] [--require-northwood]\n"
            "  sse_verify --compare-stage1 CASES HW_BIN SOFT_BIN [--strict-hw] [--summary-md FILE]\n"
            "  sse_verify --compare-stage2 CASES FAST_BIN SOFT_BIN [--label TEXT] [--summary-md FILE]\n"
            "  sse_verify --compare-ref REF_JSON CURR_JSON [--summary-md FILE]\n");
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage();
        return 2;
    }

    if (strcmp(argv[1], "--cpu-info") == 0) {
        SseCpuInfo ci;
        detect_cpu_info(&ci);
        print_cpu_info(&ci);
        return (ci.has_sse && ci.has_sse2) ? 0 : 3;
    }

    if (strcmp(argv[1], "--verifier-self-test") == 0) {
        return cmd_verifier_self_test();
    }

    if (strcmp(argv[1], "--gen-cases") == 0) {
        if (argc < 3) { usage(); return 2; }
        const char *out_path = argv[2];
        uint32_t trials = 100u; /* ci default */
        uint64_t seed = 0x59324B4253534501ULL;
        int op_filter = -1;
        int64_t case_id_filter = -1;

        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--tier") == 0 && i + 1 < argc) {
                const char *t = argv[++i];
                if (strcmp(t, "fast") == 0) trials = 25u;
                else if (strcmp(t, "ci") == 0) trials = 100u;
                else if (strcmp(t, "nightly") == 0) trials = 1000u;
                else { fprintf(stderr, "sse_verify: unknown tier '%s'\n", t); return 2; }
            } else if (strcmp(argv[i], "--trials") == 0 && i + 1 < argc) {
                trials = (uint32_t)strtoul(argv[++i], NULL, 0);
            } else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
                seed = strtoull(argv[++i], NULL, 0);
            } else if (strcmp(argv[i], "--op") == 0 && i + 1 < argc) {
                const char *name = argv[++i];
                op_filter = find_op_by_name(name);
                if (op_filter < 0) {
                    fprintf(stderr, "sse_verify: unknown op '%s'\n", name);
                    return 2;
                }
            } else if (strcmp(argv[i], "--case-id") == 0 && i + 1 < argc) {
                case_id_filter = strtoll(argv[++i], NULL, 0);
            } else {
                usage();
                return 2;
            }
        }

        CaseVec cv;
        cv_init(&cv, op_filter, case_id_filter);
        generate_directed(&cv);
        size_t n_dir = cv.count;
        generate_random(&cv, trials, seed);
        size_t n_rnd = cv.count - n_dir;
        generate_pr21_edge_cases(&cv);
        generate_pr25_sse_regression_cases(&cv);
        generate_t35_sse_extension_cases(&cv, trials, seed);
        generate_div_sqrt_fast_path_cases(&cv, trials, seed);
        n_dir += cv.count - (n_dir + n_rnd);

        if (!write_cases_file(out_path, &cv, seed)) {
            cv_free(&cv);
            return 1;
        }
        printf("GEN_CASES_OK total=%zu directed=%zu random=%zu ops=%d seed=0x%016" PRIx64 "\n",
               cv.count, n_dir, n_rnd, SSE_OP_COUNT, seed);
        cv_free(&cv);
        return 0;
    }

    if (strcmp(argv[1], "--run-hw") == 0) {
        if (argc < 4) { usage(); return 2; }
        const char *cases_path = argv[2];
        const char *out_bin = argv[3];
        const char *ref_json = NULL;
        bool require_northwood = false;
        for (int i = 4; i < argc; i++) {
            if (strcmp(argv[i], "--ref-json") == 0 && i + 1 < argc) {
                ref_json = argv[++i];
            } else if (strcmp(argv[i], "--require-northwood") == 0) {
                require_northwood = true;
            } else {
                usage();
                return 2;
            }
        }
        return cmd_run_hw(cases_path, out_bin, ref_json, require_northwood);
    }

    if (strcmp(argv[1], "--compare-stage1") == 0) {
        if (argc < 5) { usage(); return 2; }
        bool strict_hw = false;
        const char *summary_md = NULL;
        for (int i = 5; i < argc; i++) {
            if (strcmp(argv[i], "--strict-hw") == 0) {
                strict_hw = true;
            } else if (strcmp(argv[i], "--summary-md") == 0 && i + 1 < argc) {
                summary_md = argv[++i];
            } else {
                usage();
                return 2;
            }
        }
        return cmd_compare_stage1(argv[2], argv[3], argv[4], strict_hw, summary_md);
    }

    if (strcmp(argv[1], "--compare-stage2") == 0) {
        if (argc < 5) { usage(); return 2; }
        const char *label = "Native Host-SSE2 Fast Path vs SoftFloat";
        const char *summary_md = NULL;
        for (int i = 5; i < argc; i++) {
            if (strcmp(argv[i], "--label") == 0 && i + 1 < argc) {
                label = argv[++i];
            } else if (strcmp(argv[i], "--summary-md") == 0 && i + 1 < argc) {
                summary_md = argv[++i];
            } else {
                usage();
                return 2;
            }
        }
        return cmd_compare_stage2(argv[2], argv[3], argv[4], label, summary_md);
    }

    if (strcmp(argv[1], "--extract-op") == 0) {
        if (argc != 7) { usage(); return 2; }
        return cmd_extract_op(argv[2], argv[3], argv[4], argv[5], argv[6]);
    }

    if (strcmp(argv[1], "--compare-ref") == 0) {
        if (argc < 4) { usage(); return 2; }
        const char *summary_md = NULL;
        for (int i = 4; i < argc; i++) {
            if (strcmp(argv[i], "--summary-md") == 0 && i + 1 < argc) {
                summary_md = argv[++i];
            } else {
                usage();
                return 2;
            }
        }
        return cmd_compare_ref(argv[2], argv[3], summary_md);
    }

    usage();
    return 2;
}
