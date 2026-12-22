/*
 * Y2KBox two-stage x87/FPU hardware verification and differential test driver.
 *
 * Capabilities:
 *   --cpu-info                         Print host CPUID identity & hardware class
 *   --gen-cases FILE                   Generate directed + deterministic random corpus
 *   --run-hw CASES RES [--ref-out J]   Execute corpus natively on physical x87 silicon
 *   --compare-stage1 CASES HW SOFT     Compare physical hardware vs QEMU SoftFloat
 *   --compare-stage2 CASES SOFT FAST   Compare QEMU SoftFloat vs host-x87 fast path
 *   --compare-ref REF_A REF_B          Compare two versioned hardware reference files
 *
 * Options:
 *   --tier fast|ci|nightly   Preset trial count (default: ci)
 *   --trials N               Override randomized trial count per operation
 *   --seed HEX               Deterministic 64-bit PRNG seed (default: 0x59324B4258383701)
 *   --op NAME                Filter corpus to a single operation name
 *   --case-id N              Filter corpus to a single test case ID (for repro)
 *   --strict-hw              Treat documented known QEMU SoftFloat gaps as failures
 *   --max-diffs N            Maximum detailed mismatch reports to print (default: 10)
 *   --summary-md FILE        Write Markdown summary suitable for GitHub Actions Job Summary
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "x87_verify.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__linux__)
#include <signal.h>
#include <ucontext.h>
#include <unistd.h>
#endif

/* ============================================================================
 * Safe, scoped host #MF trap handler for guarded FWAIT/FINIT verification
 * ============================================================================ */
static uintptr_t g_fwait_begin = 0;
static uintptr_t g_fwait_end = 0;
static uintptr_t g_trap_recover = 0;

#if defined(_WIN32)
static PVOID g_veh_handle = NULL;

static LONG CALLBACK x87_veh_handler(EXCEPTION_POINTERS *ep)
{
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_FLT_DENORMAL_OPERAND ||
        code == EXCEPTION_FLT_DIVIDE_BY_ZERO ||
        code == EXCEPTION_FLT_INEXACT_RESULT ||
        code == EXCEPTION_FLT_INVALID_OPERATION ||
        code == EXCEPTION_FLT_OVERFLOW ||
        code == EXCEPTION_FLT_STACK_CHECK ||
        code == EXCEPTION_FLT_UNDERFLOW ||
        code == (DWORD)0xC00002B5u /* STATUS_FLOAT_MULTIPLE_TRAPS */ ||
        code == (DWORD)0xC00002B4u /* STATUS_FLOAT_MULTIPLE_FAULTS */) {
#if defined(__x86_64__)
        uintptr_t ip = (uintptr_t)ep->ContextRecord->Rip;
        if (ip >= g_fwait_begin && ip < g_fwait_end) {
            ep->ContextRecord->Rip = (DWORD64)g_trap_recover;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
#elif defined(__i386__)
        uintptr_t ip = (uintptr_t)ep->ContextRecord->Eip;
        if (ip >= g_fwait_begin && ip < g_fwait_end) {
            ep->ContextRecord->Eip = (DWORD)g_trap_recover;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
#endif
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static bool install_hw_fpe_trap(void)
{
    x87_hw_get_trap_addrs(&g_fwait_begin, &g_fwait_end, &g_trap_recover);
    g_veh_handle = AddVectoredExceptionHandler(1, x87_veh_handler);
    if (!g_veh_handle) {
        fprintf(stderr, "x87_verify: UNAVAILABLE — AddVectoredExceptionHandler failed\n");
        return false;
    }
    return true;
}

static void uninstall_hw_fpe_trap(void)
{
    if (g_veh_handle) {
        RemoveVectoredExceptionHandler(g_veh_handle);
        g_veh_handle = NULL;
    }
}

#elif defined(__linux__)
static struct sigaction g_old_sigfpe;
static bool g_sigfpe_installed = false;

static void x87_sigfpe_handler(int sig, siginfo_t *si, void *uctx)
{
    (void)sig;
    (void)si;
    ucontext_t *uc = (ucontext_t *)uctx;
#if defined(__x86_64__)
    uintptr_t ip = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    if (ip >= g_fwait_begin && ip < g_fwait_end) {
        uc->uc_mcontext.gregs[REG_RIP] = (greg_t)g_trap_recover;
        return;
    }
#elif defined(__i386__)
    uintptr_t ip = (uintptr_t)uc->uc_mcontext.gregs[REG_EIP];
    if (ip >= g_fwait_begin && ip < g_fwait_end) {
        uc->uc_mcontext.gregs[REG_EIP] = (greg_t)g_trap_recover;
        return;
    }
#endif
    /* Never swallow unexpected SIGFPE outside guarded FWAIT/FINIT */
    _exit(136);
}

static bool install_hw_fpe_trap(void)
{
    x87_hw_get_trap_addrs(&g_fwait_begin, &g_fwait_end, &g_trap_recover);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = x87_sigfpe_handler;
    sa.sa_flags = SA_SIGINFO;
    if (sigaction(SIGFPE, &sa, &g_old_sigfpe) != 0) {
        fprintf(stderr, "x87_verify: UNAVAILABLE — sigaction(SIGFPE) failed: %s\n",
                strerror(errno));
        return false;
    }
    g_sigfpe_installed = true;
    return true;
}

static void uninstall_hw_fpe_trap(void)
{
    if (g_sigfpe_installed) {
        sigaction(SIGFPE, &g_old_sigfpe, NULL);
        g_sigfpe_installed = false;
    }
}

#else
static bool install_hw_fpe_trap(void)
{
    fprintf(stderr, "x87_verify: UNAVAILABLE — recoverable host #MF trap handler not implemented on this OS\n");
    return false;
}

static void uninstall_hw_fpe_trap(void)
{
}
#endif

/* ============================================================================
 * Operation metadata table
 * ============================================================================ */
typedef struct X87OpMeta {
    X87OpId id;
    const char *name;
    X87CompareClass cmp_class;
    uint8_t has_mem_out;   /* bytes of mem_out that are meaningful (0,2,4,8,10) */
    uint8_t has_eflags;    /* 1 if FCOMI/FUCOMI eflags meaningful */
    uint8_t has_mid_sw;    /* 1 if sw_mid1/sw_mid2 meaningful */
    uint8_t cc_mask;       /* bitmask of architecturally defined C0..C3 bits:
                              bit0=C0(0x0100), bit1=C1(0x0200), bit2=C2(0x0400), bit3=C3(0x4000) */
    uint8_t check_st1;     /* 1 if ST1 is architecturally meaningful */
    uint8_t uses_m64;      /* 1 if op reads mem64 */
    uint8_t uses_m32;      /* 1 if op reads mem32 */
    uint8_t has_mid_env;   /* 1=check cw_mid1, 2=check cw_mid1 and tw_mid1 */
} X87OpMeta;

/* Condition code bit masks (C0=1, C1=2, C2=4, C3=8) */
#define X87_CC_NONE   0x00
#define X87_CC_C1     0x02
#define X87_CC_C2     0x04
#define X87_CC_FCOM   0x0D /* C0, C2, C3 (C1=0) */
#define X87_CC_ALL    0x0F /* C0, C1, C2, C3 */

static const X87OpMeta OP_META[OP_COUNT] = {
    /* Core reg-reg arithmetic */
    { OP_FADD_ST0_ST1,  "fadd_st0_st1",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FADD_ST1_ST0,  "fadd_st1_st0",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FADDP_ST1_ST0, "faddp_st1_st0", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 0, 0, 0, 0 },
    { OP_FSUB_ST0_ST1,  "fsub_st0_st1",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FSUB_ST1_ST0,  "fsub_st1_st0",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FSUBR_ST0_ST1, "fsubr_st0_st1", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FSUBR_ST1_ST0, "fsubr_st1_st0", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FSUBP_ST1_ST0, "fsubp_st1_st0", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 0, 0, 0, 0 },
    { OP_FMUL_ST0_ST1,  "fmul_st0_st1",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FMUL_ST1_ST0,  "fmul_st1_st0",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FMULP_ST1_ST0, "fmulp_st1_st0", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 0, 0, 0, 0 },
    { OP_FDIV_ST0_ST1,  "fdiv_st0_st1",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FDIV_ST1_ST0,  "fdiv_st1_st0",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FDIVR_ST0_ST1, "fdivr_st0_st1", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FDIVR_ST1_ST0, "fdivr_st1_st0", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FDIVP_ST1_ST0, "fdivp_st1_st0", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 0, 0, 0, 0 },

    /* Memory arithmetic */
    { OP_FADD_M64,  "fadd_m64",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 1, 0, 0 },
    { OP_FSUB_M64,  "fsub_m64",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 1, 0, 0 },
    { OP_FSUBR_M64, "fsubr_m64", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 1, 0, 0 },
    { OP_FMUL_M64,  "fmul_m64",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 1, 0, 0 },
    { OP_FDIV_M64,  "fdiv_m64",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 1, 0, 0 },
    { OP_FDIVR_M64, "fdivr_m64", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 1, 0, 0 },
    { OP_FADD_M32,  "fadd_m32",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 1, 0 },
    { OP_FSUB_M32,  "fsub_m32",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 1, 0 },
    { OP_FSUBR_M32, "fsubr_m32", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 1, 0 },
    { OP_FMUL_M32,  "fmul_m32",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 1, 0 },
    { OP_FDIV_M32,  "fdiv_m32",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 1, 0 },
    { OP_FDIVR_M32, "fdivr_m32", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 1, 0 },

    /* Sqrt & unary */
    { OP_FSQRT, "fsqrt", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FCHS,  "fchs",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_NONE, 1, 0, 0, 0 },
    { OP_FABS,  "fabs",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_NONE, 1, 0, 0, 0 },

    /* Rounding & remainder */
    { OP_FRNDINT, "frndint", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FPREM,   "fprem",   CMP_CLASS_EXACT, 0, 0, 0, X87_CC_ALL, 1, 0, 0, 0 },
    { OP_FPREM1,  "fprem1",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_ALL, 1, 0, 0, 0 },

    /* Transcendentals & scaling */
    { OP_FSIN,    "fsin",    CMP_CLASS_TRANSCENDENTAL_ULP, 0, 0, 0, X87_CC_C1 | X87_CC_C2, 1, 0, 0, 0 },
    { OP_FCOS,    "fcos",    CMP_CLASS_TRANSCENDENTAL_ULP, 0, 0, 0, X87_CC_C1 | X87_CC_C2, 1, 0, 0, 0 },
    { OP_FSINCOS, "fsincos", CMP_CLASS_TRANSCENDENTAL_ULP, 0, 0, 0, X87_CC_C1 | X87_CC_C2, 1, 0, 0, 0 },
    { OP_FPTAN,   "fptan",   CMP_CLASS_TRANSCENDENTAL_ULP, 0, 0, 0, X87_CC_C1 | X87_CC_C2, 1, 0, 0, 0 },
    { OP_FPATAN,  "fpatan",  CMP_CLASS_TRANSCENDENTAL_ULP, 0, 0, 0, X87_CC_C1, 0, 0, 0, 0 },
    { OP_F2XM1,   "f2xm1",   CMP_CLASS_TRANSCENDENTAL_ULP, 0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FYL2X,   "fyl2x",   CMP_CLASS_TRANSCENDENTAL_ULP, 0, 0, 0, X87_CC_C1, 0, 0, 0, 0 },
    { OP_FYL2XP1, "fyl2xp1", CMP_CLASS_TRANSCENDENTAL_ULP, 0, 0, 0, X87_CC_C1, 0, 0, 0, 0 },
    { OP_FSCALE,  "fscale",  CMP_CLASS_EXACT,              0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FXTRACT, "fxtract", CMP_CLASS_EXACT,              0, 0, 0, X87_CC_C1, 1, 0, 0, 0 },

    /* Loads, stores, integer & BCD conversions, constants */
    { OP_FLD_M64,   "fld_m64",   CMP_CLASS_EXACT, 0, 0, 0, X87_CC_NONE, 0, 1, 0, 0 },
    { OP_FLD_M32,   "fld_m32",   CMP_CLASS_EXACT, 0, 0, 0, X87_CC_NONE, 0, 0, 1, 0 },
    { OP_FLD_M80,   "fld_m80",   CMP_CLASS_EXACT, 0, 0, 0, X87_CC_NONE, 0, 0, 0, 0 },
    { OP_FLD_ST1,   "fld_st1",   CMP_CLASS_EXACT, 0, 0, 0, X87_CC_NONE, 1, 0, 0, 0 },
    { OP_FST_M64,   "fst_m64",   CMP_CLASS_EXACT, 8, 0, 0, X87_CC_C1,   1, 0, 0, 0 },
    { OP_FST_M32,   "fst_m32",   CMP_CLASS_EXACT, 4, 0, 0, X87_CC_C1,   1, 0, 0, 0 },
    { OP_FSTP_M80,  "fstp_m80",  CMP_CLASS_EXACT, 10, 0, 0, X87_CC_NONE, 0, 0, 0, 0 },
    { OP_FST_ST1,   "fst_st1",   CMP_CLASS_EXACT, 0, 0, 0, X87_CC_NONE, 1, 0, 0, 0 },
    { OP_FILD_M16,  "fild_m16",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_NONE, 0, 0, 0, 0 },
    { OP_FILD_M32,  "fild_m32",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_NONE, 0, 0, 1, 0 },
    { OP_FILD_M64,  "fild_m64",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_NONE, 0, 1, 0, 0 },
    { OP_FIADD_M32, "fiadd_m32", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   1, 0, 1, 0 },
    { OP_FISTP_M16, "fistp_m16", CMP_CLASS_EXACT, 2, 0, 0, X87_CC_C1,   0, 0, 0, 0 },
    { OP_FISTP_M32, "fistp_m32", CMP_CLASS_EXACT, 4, 0, 0, X87_CC_C1,   0, 0, 0, 0 },
    { OP_FISTP_M64, "fistp_m64", CMP_CLASS_EXACT, 8, 0, 0, X87_CC_C1,   0, 0, 0, 0 },
    { OP_FBLD,      "fbld",      CMP_CLASS_EXACT, 0, 0, 0, X87_CC_NONE, 0, 0, 0, 0 },
    { OP_FBSTP,     "fbstp",     CMP_CLASS_EXACT, 10, 0, 0, X87_CC_C1,  0, 0, 0, 0 },
    { OP_FLD_CONST, "fld_const", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_NONE, 0, 0, 0, 0 },

    /* Comparisons, classification, stack operations */
    { OP_FXAM,           "fxam",           CMP_CLASS_EXACT, 0, 0, 0, X87_CC_ALL,  0, 0, 0, 0 },
    { OP_FCOM_ST1,       "fcom_st1",       CMP_CLASS_EXACT, 0, 0, 0, X87_CC_FCOM, 1, 0, 0, 0 },
    { OP_FUCOM_ST1,      "fucom_st1",      CMP_CLASS_EXACT, 0, 0, 0, X87_CC_FCOM, 1, 0, 0, 0 },
    { OP_FCOM_M64,       "fcom_m64",       CMP_CLASS_EXACT, 0, 0, 0, X87_CC_FCOM, 1, 1, 0, 0 },
    { OP_FCOM_M32,       "fcom_m32",       CMP_CLASS_EXACT, 0, 0, 0, X87_CC_FCOM, 1, 0, 1, 0 },
    { OP_FTST,           "ftst",           CMP_CLASS_EXACT, 0, 0, 0, X87_CC_FCOM, 1, 0, 0, 0 },
    { OP_FCOMI_ST1,      "fcomi_st1",      CMP_CLASS_EXACT, 0, 1, 0, X87_CC_NONE, 1, 0, 0, 0 },
    { OP_FUCOMI_ST1,     "fucomi_st1",     CMP_CLASS_EXACT, 0, 1, 0, X87_CC_NONE, 1, 0, 0, 0 },
    { OP_FXCH_ST1,       "fxch_st1",       CMP_CLASS_EXACT, 0, 0, 0, X87_CC_NONE, 1, 0, 0, 0 },
    { OP_STACK_WRAP,     "stack_wrap",     CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   1, 0, 0, 0 },
    { OP_STACK_OVERFLOW, "stack_overflow", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   1, 0, 0, 0 },

    /* Multi-step sequences */
    { OP_SEQ_LAZY_SW,       "seq_lazy_sw",       CMP_CLASS_EXACT, 0,  0, 1, X87_CC_C1, 1, 1, 1, 0 },
    { OP_SEQ_CW_TRANSITION, "seq_cw_transition", CMP_CLASS_EXACT, 0,  0, 1, X87_CC_C1, 1, 1, 1, 0 },
    { OP_SEQ_FLD_PC_ARITH,  "seq_fld_pc_arith",  CMP_CLASS_EXACT, 10, 0, 1, X87_CC_C1, 0, 1, 1, 0 },
    { OP_SEQ_REPEAT_CHAIN,  "seq_repeat_chain",  CMP_CLASS_EXACT, 0,  0, 1, X87_CC_C1, 1, 1, 1, 0 },

    /* Extended arithmetic pop variants (77..78) */
    { OP_FSUBRP_ST1_ST0, "fsubrp_st1_st0", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   0, 0, 0, 0 },
    { OP_FDIVRP_ST1_ST0, "fdivrp_st1_st0", CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   0, 0, 0, 0 },

    /* Extended data movement, store-pop, stack-relative & stack control (79..88) */
    { OP_FSTP_M64,        "fstp_m64",        CMP_CLASS_EXACT, 8,  0, 0, X87_CC_C1,   0, 0, 0, 0 },
    { OP_FSTP_M32,        "fstp_m32",        CMP_CLASS_EXACT, 4,  0, 0, X87_CC_C1,   0, 0, 0, 0 },
    { OP_FSTP_ST1,        "fstp_st1",        CMP_CLASS_EXACT, 0,  0, 0, X87_CC_NONE, 0, 0, 0, 0 },
    { OP_FLD_ST2,         "fld_st2",         CMP_CLASS_EXACT, 0,  0, 0, X87_CC_NONE, 1, 0, 0, 0 },
    { OP_FST_ST2,         "fst_st2",         CMP_CLASS_EXACT, 0,  0, 0, X87_CC_NONE, 1, 0, 0, 0 },
    { OP_FXCH_ST2,        "fxch_st2",        CMP_CLASS_EXACT, 0,  0, 0, X87_CC_NONE, 1, 0, 0, 0 },
    { OP_FFREE_ST0,       "ffree_st0",       CMP_CLASS_EXACT, 0,  0, 0, X87_CC_NONE, 1, 0, 0, 0 },
    { OP_FINCSTP,         "fincstp",         CMP_CLASS_EXACT, 0,  0, 0, X87_CC_NONE, 1, 0, 0, 0 },
    { OP_FDECSTP,         "fdecstp",         CMP_CLASS_EXACT, 0,  0, 0, X87_CC_NONE, 1, 0, 0, 0 },
    { OP_STACK_UNDERFLOW, "stack_underflow", CMP_CLASS_EXACT, 10, 0, 0, X87_CC_C1,   0, 0, 0, 0 },

    /* Extended comparison & pop-comparison variants (89..96) */
    { OP_FCOMP_ST1,   "fcomp_st1",   CMP_CLASS_EXACT, 0, 0, 0, X87_CC_FCOM, 0, 0, 0, 0 },
    { OP_FCOMPP,      "fcompp",      CMP_CLASS_EXACT, 0, 0, 0, X87_CC_FCOM, 0, 0, 0, 0 },
    { OP_FCOMP_M64,   "fcomp_m64",   CMP_CLASS_EXACT, 0, 0, 0, X87_CC_FCOM, 0, 1, 0, 0 },
    { OP_FCOMP_M32,   "fcomp_m32",   CMP_CLASS_EXACT, 0, 0, 0, X87_CC_FCOM, 0, 0, 1, 0 },
    { OP_FUCOMP_ST1,  "fucomp_st1",  CMP_CLASS_EXACT, 0, 0, 0, X87_CC_FCOM, 0, 0, 0, 0 },
    { OP_FUCOMPP,     "fucompp",     CMP_CLASS_EXACT, 0, 0, 0, X87_CC_FCOM, 0, 0, 0, 0 },
    { OP_FCOMIP_ST1,  "fcomip_st1",  CMP_CLASS_EXACT, 0, 1, 0, X87_CC_NONE, 0, 0, 0, 0 },
    { OP_FUCOMIP_ST1, "fucomip_st1", CMP_CLASS_EXACT, 0, 1, 0, X87_CC_NONE, 0, 0, 0, 0 },

    /* Non-popping integer stores (97..98) */
    { OP_FIST_M16, "fist_m16", CMP_CLASS_EXACT, 2, 0, 0, X87_CC_C1, 1, 0, 0, 0 },
    { OP_FIST_M32, "fist_m32", CMP_CLASS_EXACT, 4, 0, 0, X87_CC_C1, 1, 0, 0, 0 },

    /* Raw 80-bit load/store round-trip vs PC-affected arithmetic (99..100) */
    { OP_FLD_FSTP_M80_RT, "fld_fstp_m80_rt", CMP_CLASS_EXACT, 10, 0, 0, X87_CC_NONE, 0, 0, 0, 0 },
    { OP_FLD_M80_ARITH,   "fld_m80_arith",   CMP_CLASS_EXACT, 0,  0, 0, X87_CC_C1,   1, 0, 0, 0 },

    /* Exception lifecycle, environment save/restore, FINIT/FNINIT, FWAIT (101..109) */
    { OP_SEQ_STICKY_FNCLEX,       "seq_sticky_fnclex",       CMP_CLASS_EXACT, 0, 0, 1, X87_CC_C1,   1, 1, 0, 0 },
    { OP_SEQ_FNSTENV_FLDENV,      "seq_fnstenv_fldenv",      CMP_CLASS_EXACT, 0, 0, 1, X87_CC_C1,   1, 0, 0, 1 },
    { OP_SEQ_FNSAVE_FRSTOR,       "seq_fnsave_frstor",       CMP_CLASS_EXACT, 0, 0, 1, X87_CC_C1,   1, 0, 0, 2 },
    { OP_SEQ_STACK_FNSAVE_FRSTOR, "seq_stack_fnsave_frstor", CMP_CLASS_EXACT, 0, 0, 1, X87_CC_NONE, 1, 0, 0, 2 },
    { OP_SEQ_FNINIT_RESET,        "seq_fninit_reset",        CMP_CLASS_EXACT, 0, 0, 1, X87_CC_ALL,  0, 0, 0, 0 },
    { OP_SEQ_FINIT_CLEAN,         "seq_finit_clean",         CMP_CLASS_EXACT, 0, 0, 1, X87_CC_ALL,  0, 0, 0, 0 },
    { OP_SEQ_FWAIT_NO_PENDING,    "seq_fwait_no_pending",    CMP_CLASS_EXACT, 0, 0, 1, X87_CC_C1,   1, 0, 0, 0 },
    { OP_SEQ_FWAIT_PENDING_TRAP,  "seq_fwait_pending_trap",  CMP_CLASS_EXACT, 0, 0, 1, X87_CC_C1,   1, 0, 0, 0 },
    { OP_SEQ_FINIT_PENDING_TRAP,  "seq_finit_pending_trap",  CMP_CLASS_EXACT, 0, 0, 1, X87_CC_C1,   1, 0, 0, 0 },

    /* Conditional moves (all 8 IA-32 FCMOVcc variants) (110) */
    { OP_FCMOVCC_ST0_ST1,         "fcmovcc_st0_st1",         CMP_CLASS_EXACT, 0, 1, 0, X87_CC_C1,   1, 0, 0, 0 },

    /* Complete integer-memory arithmetic (m16 & m32) (111..121) */
    { OP_FIADD_M16,               "fiadd_m16",               CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   1, 0, 0, 0 },
    { OP_FISUB_M32,               "fisub_m32",               CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   1, 0, 1, 0 },
    { OP_FISUB_M16,               "fisub_m16",               CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   1, 0, 0, 0 },
    { OP_FISUBR_M32,              "fisubr_m32",              CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   1, 0, 1, 0 },
    { OP_FISUBR_M16,              "fisubr_m16",              CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   1, 0, 0, 0 },
    { OP_FIMUL_M32,               "fimul_m32",               CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   1, 0, 1, 0 },
    { OP_FIMUL_M16,               "fimul_m16",               CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   1, 0, 0, 0 },
    { OP_FIDIV_M32,               "fidiv_m32",               CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   1, 0, 1, 0 },
    { OP_FIDIV_M16,               "fidiv_m16",               CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   1, 0, 0, 0 },
    { OP_FIDIVR_M32,              "fidivr_m32",              CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   1, 0, 1, 0 },
    { OP_FIDIVR_M16,              "fidivr_m16",              CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   1, 0, 0, 0 },

    /* Complete integer-memory comparisons (m16 & m32) (122..125) */
    { OP_FICOM_M32,               "ficom_m32",               CMP_CLASS_EXACT, 0, 0, 0, X87_CC_FCOM, 1, 0, 1, 0 },
    { OP_FICOM_M16,               "ficom_m16",               CMP_CLASS_EXACT, 0, 0, 0, X87_CC_FCOM, 1, 0, 0, 0 },
    { OP_FICOMP_M32,              "ficomp_m32",              CMP_CLASS_EXACT, 0, 0, 0, X87_CC_FCOM, 0, 0, 1, 0 },
    { OP_FICOMP_M16,              "ficomp_m16",              CMP_CLASS_EXACT, 0, 0, 0, X87_CC_FCOM, 0, 0, 0, 0 },

    /* Self-aliasing ST(0) & live FCOMI/FCMOV + FNSTSW/SAHF pipelines (126..128) */
    { OP_SELF_ALIAS_ST0,          "self_alias_st0",          CMP_CLASS_EXACT, 0, 0, 0, X87_CC_C1,   1, 0, 0, 0 },
    { OP_SEQ_FCOMI_FCMOV,         "seq_fcomi_fcmov",         CMP_CLASS_EXACT, 0, 1, 1, X87_CC_C1,   1, 1, 0, 0 },
    { OP_SEQ_FNSTSW_SAHF,         "seq_fnstsw_sahf",         CMP_CLASS_EXACT, 0, 1, 1, X87_CC_ALL,  1, 0, 0, 0 },

    /* Extended trig quadrant/boundary, FLDCW toggle, FPREM loop & wide-conv chains (129..132) */
    { OP_TRIG_QUADRANT_STRESS,     "trig_quadrant_stress",    CMP_CLASS_TRANSCENDENTAL_ULP, 0,  0, 0, X87_CC_C1 | X87_CC_C2, 1, 0, 0, 0 },
    { OP_SEQ_FLDCW_TOGGLE_CHAIN,   "seq_fldcw_toggle_chain",  CMP_CLASS_EXACT,              8,  0, 1, X87_CC_C1,             1, 1, 1, 0 },
    { OP_SEQ_FPREM_REDUCTION_CHAIN,"seq_fprem_reduction_chain",CMP_CLASS_EXACT,             0,  0, 1, X87_CC_ALL,            1, 0, 0, 0 },
    { OP_SEQ_WIDE_CONV_CHAIN,      "seq_wide_conv_chain",     CMP_CLASS_EXACT,              10, 0, 0, X87_CC_C1,             0, 1, 0, 0 },
};

static const char *cmp_class_name(X87CompareClass c)
{
    switch (c) {
    case CMP_CLASS_EXACT: return "EXACT";
    case CMP_CLASS_IMPL_DEPENDENT: return "IMPL_DEPENDENT";
    case CMP_CLASS_TRANSCENDENTAL_ULP: return "TRANSCENDENTAL_ULP";
    case CMP_CLASS_CPU_SPECIFIC: return "CPU_SPECIFIC";
    default: return "UNKNOWN";
    }
}

/* ============================================================================
 * CPUID / hardware provenance detection
 * ============================================================================ */
static void do_cpuid(uint32_t leaf, uint32_t subleaf,
                     uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx)
{
#if defined(__x86_64__)
    __asm__ volatile("cpuid"
                     : "=a"(*eax), "=b"(*ebx), "=c"(*ecx), "=d"(*edx)
                     : "a"(leaf), "c"(subleaf));
#elif defined(__i386__)
    /* Preserve EBX explicitly so 32-bit IA-32 builds work under both -fPIC and non-PIC */
    uint32_t b_out = 0;
    __asm__ volatile("pushl %%ebx\n\t"
                     "cpuid\n\t"
                     "movl %%ebx, %1\n\t"
                     "popl %%ebx"
                     : "=a"(*eax), "=r"(b_out), "=c"(*ecx), "=d"(*edx)
                     : "a"(leaf), "c"(subleaf));
    *ebx = b_out;
#else
    (void)leaf; (void)subleaf;
    *eax = *ebx = *ecx = *edx = 0;
#endif
}

static void detect_cpu_info(X87CpuInfo *info)
{
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
    uint32_t max_basic, max_ext;

    memset(info, 0, sizeof(*info));
    snprintf(info->microcode, sizeof(info->microcode), "unknown");
#if defined(_WIN32) && defined(__i386__)
    snprintf(info->platform, sizeof(info->platform), "windows-i386");
#elif defined(_WIN32)
    snprintf(info->platform, sizeof(info->platform), "windows-x86_64");
#elif defined(__linux__) && defined(__i386__)
    snprintf(info->platform, sizeof(info->platform), "linux-i386");
#elif defined(__linux__)
    snprintf(info->platform, sizeof(info->platform), "linux-x86_64");
#else
    snprintf(info->platform, sizeof(info->platform), "unknown");
#endif

#if !defined(__x86_64__) && !defined(__i386__)
    snprintf(info->vendor, sizeof(info->vendor), "non-x86");
    snprintf(info->brand, sizeof(info->brand), "non-x86");
    snprintf(info->hw_class, sizeof(info->hw_class), "unavailable");
    return;
#endif

    do_cpuid(0, 0, &max_basic, &ebx, &ecx, &edx);
    memcpy(info->vendor + 0, &ebx, 4);
    memcpy(info->vendor + 4, &edx, 4);
    memcpy(info->vendor + 8, &ecx, 4);
    info->vendor[12] = '\0';

    if (max_basic >= 1) {
        do_cpuid(1, 0, &eax, &ebx, &ecx, &edx);
        info->raw_eax = eax;
        uint32_t base_family = (eax >> 8) & 0xf;
        uint32_t base_model  = (eax >> 4) & 0xf;
        uint32_t ext_family  = (eax >> 20) & 0xff;
        uint32_t ext_model   = (eax >> 16) & 0xf;
        info->stepping = eax & 0xf;
        info->family = (base_family == 0xf) ? (base_family + ext_family) : base_family;
        info->model = (base_family == 6 || base_family == 0xf)
                          ? ((ext_model << 4) | base_model)
                          : base_model;
        info->has_fpu = (edx & 1u) != 0;
        info->has_sse2 = (edx & (1u << 26)) != 0;
        info->hypervisor = (ecx & (1u << 31)) != 0;
    }

    if (info->hypervisor) {
        do_cpuid(0x40000000u, 0, &eax, &ebx, &ecx, &edx);
        memcpy(info->hypervisor_vendor + 0, &ebx, 4);
        memcpy(info->hypervisor_vendor + 4, &ecx, 4);
        memcpy(info->hypervisor_vendor + 8, &edx, 4);
        info->hypervisor_vendor[12] = '\0';
        for (int i = 0; i < 12; i++) {
            if (!isprint((unsigned char)info->hypervisor_vendor[i])) {
                info->hypervisor_vendor[i] = '\0';
                break;
            }
        }
        if (info->hypervisor_vendor[0] == '\0') {
            snprintf(info->hypervisor_vendor, sizeof(info->hypervisor_vendor), "unknown-hv");
        }
    } else {
        snprintf(info->hypervisor_vendor, sizeof(info->hypervisor_vendor), "none");
    }

    do_cpuid(0x80000000u, 0, &max_ext, &ebx, &ecx, &edx);
    if (max_ext >= 0x80000004u) {
        uint32_t brand[12];
        for (uint32_t i = 0; i < 3; i++) {
            do_cpuid(0x80000002u + i, 0,
                     &brand[i * 4 + 0], &brand[i * 4 + 1],
                     &brand[i * 4 + 2], &brand[i * 4 + 3]);
        }
        memcpy(info->brand, brand, 48);
        info->brand[48] = '\0';
        /* Trim leading spaces */
        char *p = info->brand;
        while (*p == ' ') {
            p++;
        }
        if (p != info->brand) {
            memmove(info->brand, p, strlen(p) + 1);
        }
    }
    if (info->brand[0] == '\0') {
        snprintf(info->brand, sizeof(info->brand), "%s family=%u model=%u stepping=%u",
                 info->vendor, info->family, info->model, info->stepping);
    }

#if defined(__linux__)
    {
        FILE *f = fopen("/proc/cpuinfo", "r");
        if (f) {
            char line[256];
            while (fgets(line, sizeof(line), f)) {
                if (strncmp(line, "microcode", 9) == 0) {
                    char *colon = strchr(line, ':');
                    if (colon) {
                        colon++;
                        while (*colon == ' ' || *colon == '\t') {
                            colon++;
                        }
                        char *nl = strpbrk(colon, "\r\n");
                        if (nl) {
                            *nl = '\0';
                        }
                        if (colon[0] != '\0') {
                            snprintf(info->microcode, sizeof(info->microcode), "%s", colon);
                        }
                    }
                    break;
                }
            }
            fclose(f);
        }
    }
#endif

    info->is_northwood = (strcmp(info->vendor, "GenuineIntel") == 0 &&
                          info->family == 15 && info->model == 2 &&
                          !info->hypervisor);

    if (!info->has_fpu) {
        snprintf(info->hw_class, sizeof(info->hw_class), "unavailable");
    } else if (info->is_northwood) {
        snprintf(info->hw_class, sizeof(info->hw_class), "northwood-baremetal");
    } else if (!info->hypervisor) {
        snprintf(info->hw_class, sizeof(info->hw_class), "modern-x86-baremetal");
    } else {
        snprintf(info->hw_class, sizeof(info->hw_class), "modern-x86-virtualized");
    }
}

static void print_cpu_info(const X87CpuInfo *c)
{
    printf("CPU_VENDOR=%s\n", c->vendor);
    printf("CPU_FAMILY=%u\n", c->family);
    printf("CPU_MODEL=%u\n", c->model);
    printf("CPU_STEPPING=%u\n", c->stepping);
    printf("CPU_RAW_EAX=0x%08X\n", c->raw_eax);
    printf("CPU_BRAND=%s\n", c->brand);
    printf("CPU_MICROCODE=%s\n", c->microcode);
    printf("CPU_PLATFORM=%s\n", c->platform);
    printf("CPU_HYPERVISOR=%d\n", c->hypervisor);
    printf("CPU_HYPERVISOR_VENDOR=%s\n", c->hypervisor_vendor);
    printf("CPU_IS_NORTHWOOD=%d\n", c->is_northwood);
    printf("CPU_HW_CLASS=%s\n", c->hw_class);
}

/* ============================================================================
 * 80-bit encoding & formatting helpers
 * ============================================================================ */
static void make_x80(uint8_t out[10], uint16_t sign_exp, uint64_t sig)
{
    memcpy(out, &sig, 8);
    memcpy(out + 8, &sign_exp, 2);
}

static uint64_t x80_sig(const uint8_t v[10])
{
    uint64_t s;
    memcpy(&s, v, 8);
    return s;
}

static uint16_t x80_se(const uint8_t v[10])
{
    uint16_t se;
    memcpy(&se, v + 8, 2);
    return se;
}

static void fmt_x80(const uint8_t v[10], char buf[32])
{
    snprintf(buf, 32, "%04X_%016" PRIX64, (unsigned)x80_se(v), x80_sig(v));
}

static void fmt_bytes(const uint8_t *v, size_t n, char *buf, size_t bsz)
{
    size_t pos = 0;
    for (size_t i = 0; i < n && pos + 3 < bsz; i++) {
        pos += (size_t)snprintf(buf + pos, bsz - pos, "%02X", (unsigned)v[i]);
    }
    if (pos < bsz) {
        buf[pos] = '\0';
    }
}

static void fmt_cw(uint16_t cw, char *buf, size_t bsz)
{
    static const char *pc_names[4] = { "24b", "RSVD", "53b", "64b" };
    static const char *rc_names[4] = { "RN", "RD", "RU", "RZ" };
    snprintf(buf, bsz, "0x%04X(PC=%s,RC=%s,EM=0x%02X)",
             (unsigned)cw,
             pc_names[(cw >> 8) & 3],
             rc_names[(cw >> 10) & 3],
             (unsigned)(cw & 0x3F));
}

static void fmt_sw(uint16_t sw, char *buf, size_t bsz)
{
    snprintf(buf, bsz,
             "0x%04X(TOP=%u,C3=%u,C2=%u,C1=%u,C0=%u,B=%u,ES=%u,SF=%u,FLAGS=%s%s%s%s%s%s)",
             (unsigned)sw,
             (unsigned)((sw >> 11) & 7),
             (unsigned)((sw >> 14) & 1),
             (unsigned)((sw >> 10) & 1),
             (unsigned)((sw >> 9) & 1),
             (unsigned)((sw >> 8) & 1),
             (unsigned)((sw >> 15) & 1),
             (unsigned)((sw >> 7) & 1),
             (unsigned)((sw >> 6) & 1),
             (sw & 0x01) ? "I" : "-",
             (sw & 0x02) ? "D" : "-",
             (sw & 0x04) ? "Z" : "-",
             (sw & 0x08) ? "O" : "-",
             (sw & 0x10) ? "U" : "-",
             (sw & 0x20) ? "P" : "-");
}

static bool x80_is_nan(const uint8_t v[10])
{
    uint16_t exp = x80_se(v) & 0x7FFF;
    uint64_t sig = x80_sig(v);
    return exp == 0x7FFF && (sig & 0x8000000000000000ULL) &&
           (sig & 0x7FFFFFFFFFFFFFFFULL) != 0;
}

static bool x80_is_inf(const uint8_t v[10])
{
    return (x80_se(v) & 0x7FFF) == 0x7FFF && x80_sig(v) == 0x8000000000000000ULL;
}

static bool x80_is_zero(const uint8_t v[10])
{
    return (x80_se(v) & 0x7FFF) == 0 && x80_sig(v) == 0;
}

static bool x80_is_unsupported(const uint8_t v[10])
{
    uint16_t exp = x80_se(v) & 0x7FFF;
    uint64_t sig = x80_sig(v);
    /* Non-zero exponent with integer bit == 0: unnormal, pseudo-inf, pseudo-NaN */
    return exp != 0 && (sig & 0x8000000000000000ULL) == 0;
}

/* Compute unsigned ULP distance between two finite normal 80-bit values */
static uint64_t x80_ulp_distance(const uint8_t a[10], const uint8_t b[10], bool *comparable)
{
    *comparable = false;
    if (memcmp(a, b, 10) == 0) {
        *comparable = true;
        return 0;
    }
    if (x80_is_nan(a) || x80_is_nan(b) || x80_is_inf(a) || x80_is_inf(b) ||
        x80_is_unsupported(a) || x80_is_unsupported(b)) {
        return UINT64_MAX;
    }
    uint16_t sea = x80_se(a), seb = x80_se(b);
    uint64_t siga = x80_sig(a), sigb = x80_sig(b);
    if ((sea >> 15) != (seb >> 15)) {
        /* Different signs: only close if both near zero */
        if (x80_is_zero(a) && x80_is_zero(b)) {
            return UINT64_MAX; /* sign of zero must match! */
        }
        return UINT64_MAX;
    }
    int ea = sea & 0x7FFF;
    int eb = seb & 0x7FFF;
    int diff = ea - eb;
    if (diff == 0) {
        *comparable = true;
        return (siga > sigb) ? (siga - sigb) : (sigb - siga);
    }
    if (diff == 1) {
        /* a has exponent +1: distance = (siga - 2^63) + (2^64 - sigb) */
        uint64_t lo_a = siga - 0x8000000000000000ULL;
        uint64_t hi_b = (0ULL - sigb); /* 2^64 - sigb (wrapping) */
        if (lo_a < (UINT64_MAX - hi_b)) {
            *comparable = true;
            return lo_a + hi_b;
        }
    } else if (diff == -1) {
        uint64_t lo_b = sigb - 0x8000000000000000ULL;
        uint64_t hi_a = (0ULL - siga);
        if (lo_b < (UINT64_MAX - hi_a)) {
            *comparable = true;
            return lo_b + hi_a;
        }
    }
    return UINT64_MAX;
}

static uint64_t f64_bits(double d)
{
    uint64_t u;
    memcpy(&u, &d, sizeof(u));
    return u;
}

static uint32_t f32_bits(float f)
{
    uint32_t u;
    memcpy(&u, &f, sizeof(u));
    return u;
}

static void f64_to_x80(double d, uint8_t out[10])
{
    uint64_t u = f64_bits(d);
    uint16_t sign = (uint16_t)((u >> 48) & 0x8000u);
    uint32_t exp  = (uint32_t)((u >> 52) & 0x7FFu);
    uint64_t frac = u & 0x000FFFFFFFFFFFFFULL;
    if (exp == 0u) {
        if (frac == 0u) {
            make_x80(out, sign, 0ULL);
            return;
        }
        int shift = 0;
        while ((frac & (1ULL << 52)) == 0ULL) {
            frac <<= 1;
            shift++;
        }
        uint16_t e80 = (uint16_t)(16383 - 1022 - shift);
        make_x80(out, (uint16_t)(sign | e80), frac << 11);
        return;
    }
    if (exp == 0x7FFu) {
        uint64_t sig = 0x8000000000000000ULL | (frac << 11);
        make_x80(out, (uint16_t)(sign | 0x7FFFu), sig);
        return;
    }
    uint16_t e80 = (uint16_t)(exp - 1023u + 16383u);
    uint64_t sig = 0x8000000000000000ULL | (frac << 11);
    make_x80(out, (uint16_t)(sign | e80), sig);
}

/* ============================================================================
 * Deterministic SplitMix64 PRNG
 * ============================================================================ */
typedef struct Prng {
    uint64_t state;
} Prng;

static uint64_t prng_next(Prng *p)
{
    uint64_t z = (p->state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static void prng_x80(Prng *p, uint8_t out[10], bool allow_special)
{
    uint64_t r1 = prng_next(p);
    uint64_t r2 = prng_next(p);
    uint16_t sign = (uint16_t)((r2 & 1ULL) << 15);
    uint32_t kind = (uint32_t)((r2 >> 1) & 31u);

    if (!allow_special) {
        /* Normal mid-range finite value */
        uint16_t exp = (uint16_t)(0x3FFF + (int)((r2 >> 8) & 0x3F) - 32);
        make_x80(out, sign | exp, r1 | 0x8000000000000000ULL);
        return;
    }

    switch (kind) {
    case 0: /* +/- 0 */
        make_x80(out, sign, 0);
        break;
    case 1: /* denormal */
        make_x80(out, sign, r1 & 0x7FFFFFFFFFFFFFFFULL);
        break;
    case 2: /* pseudo-denormal */
        make_x80(out, sign, r1 | 0x8000000000000000ULL);
        break;
    case 3: /* unnormal */
        make_x80(out, sign | (uint16_t)(1 + ((r2 >> 8) % 0x7FFE)),
                 r1 & 0x7FFFFFFFFFFFFFFFULL);
        break;
    case 4: /* +/- Inf */
        make_x80(out, sign | 0x7FFF, 0x8000000000000000ULL);
        break;
    case 5: /* QNaN */
        make_x80(out, sign | 0x7FFF, r1 | 0xC000000000000000ULL);
        break;
    case 6: /* SNaN */
        make_x80(out, sign | 0x7FFF,
                 (r1 & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000001ULL);
        break;
    case 7: /* min normal */
        make_x80(out, sign | 0x0001, r1 | 0x8000000000000000ULL);
        break;
    case 8: /* max normal */
        make_x80(out, sign | 0x7FFE, r1 | 0x8000000000000000ULL);
        break;
    case 9: /* float64 high/low boundary */
        make_x80(out, sign | ((r2 & 0x100) ? 0x43FE : 0x3BFF),
                 r1 | 0x8000000000000000ULL);
        break;
    case 10: /* float32 high/low boundary */
        make_x80(out, sign | ((r2 & 0x100) ? 0x407E : 0x3F81),
                 r1 | 0x8000000000000000ULL);
        break;
    case 11: /* rounding boundary (halfway bits at 24/53/64) */
    {
        static const uint64_t masks[3] = {
            0x8000008000000000ULL,
            0x8000000000000400ULL,
            0x8000000000000001ULL
        };
        uint16_t exp = (uint16_t)(0x3FFF + (int)((r2 >> 10) & 31) - 16);
        make_x80(out, sign | exp,
                 (r1 & 0xFFFFFF0000000000ULL) | masks[(r2 >> 6) % 3] | 0x8000000000000000ULL);
        break;
    }
    default: /* general normal */
    {
        uint16_t exp = (uint16_t)(0x3FFF + (int)((r2 >> 8) & 0xFF) - 128);
        uint64_t sig = (kind == 12) ? 0x8000000000000000ULL : (r1 | 0x8000000000000000ULL);
        make_x80(out, sign | exp, sig);
        break;
    }
    }
}

static void prng_bcd(Prng *p, uint8_t bcd[10])
{
    uint64_t v = prng_next(p) % 1000000000000000000ULL;
    for (int i = 0; i < 9; i++) {
        unsigned d = (unsigned)(v % 100ULL);
        v /= 100ULL;
        bcd[i] = (uint8_t)(((d / 10u) << 4) | (d % 10u));
    }
    bcd[9] = (prng_next(p) & 1u) ? 0x80u : 0x00u;
}

static uint64_t prng_f64_special(Prng *p)
{
    uint64_t r1 = prng_next(p);
    uint64_t r2 = prng_next(p);
    uint64_t sign = (r2 & 1ULL) << 63;
    switch ((r2 >> 1) & 15u) {
    case 0: /* +/- 0.0 */
        return sign;
    case 1: /* smallest subnormal */
        return sign | 1ULL;
    case 2: /* general subnormal */
        return sign | (r1 & 0x000FFFFFFFFFFFFFULL);
    case 3: /* min normal (2^-1022) */
        return sign | 0x0010000000000000ULL;
    case 4: /* max finite normal */
        return sign | 0x7FEFFFFFFFFFFFFFULL;
    case 5: /* +/- Inf */
        return sign | 0x7FF0000000000000ULL;
    case 6: /* QNaN with payload */
        return sign | 0x7FF8000000000000ULL | (r1 & 0x0007FFFFFFFFFFFFULL);
    case 7: /* SNaN with payload */
        return sign | 0x7FF0000000000000ULL | (r1 & 0x0007FFFFFFFFFFFFULL) | 1ULL;
    case 8: /* rounding-boundary mantissa (24-bit/53-bit ties) */
    {
        uint64_t exp = (uint64_t)(0x3FF + (int)((r2 >> 8) & 31u) - 16) << 52;
        uint64_t frac = ((r2 & 0x20u) ? 0x0000000010000000ULL : 0x0000000000000001ULL) |
                        (r1 & 0x000FFFFFE0000000ULL);
        return sign | exp | frac;
    }
    default: /* mid-range normal */
    {
        uint64_t exp = (uint64_t)(0x3FF + (int)((r2 >> 8) & 63u) - 32) << 52;
        return sign | exp | (r1 & 0x000FFFFFFFFFFFFFULL);
    }
    }
}

static uint32_t prng_f32_special(Prng *p)
{
    uint64_t r1 = prng_next(p);
    uint64_t r2 = prng_next(p);
    uint32_t sign = (uint32_t)((r2 & 1ULL) << 31);
    switch ((r2 >> 1) & 15u) {
    case 0: /* +/- 0.0f */
        return sign;
    case 1: /* smallest subnormal */
        return sign | 1u;
    case 2: /* general subnormal */
        return sign | ((uint32_t)r1 & 0x007FFFFFu);
    case 3: /* min normal (2^-126) */
        return sign | 0x00800000u;
    case 4: /* max finite normal */
        return sign | 0x7F7FFFFFu;
    case 5: /* +/- Inf */
        return sign | 0x7F800000u;
    case 6: /* QNaN with payload */
        return sign | 0x7FC00000u | ((uint32_t)r1 & 0x003FFFFFu);
    case 7: /* SNaN with payload */
        return sign | 0x7F800000u | ((uint32_t)r1 & 0x003FFFFFu) | 1u;
    case 8: /* rounding-boundary mantissa */
    {
        uint32_t exp = (uint32_t)(0x7F + (int)((r2 >> 8) & 31u) - 16) << 23;
        uint32_t frac = ((uint32_t)r1 & 0x007FFFFEu) | 1u;
        return sign | exp | frac;
    }
    default: /* mid-range normal */
    {
        uint32_t exp = (uint32_t)(0x7F + (int)((r2 >> 8) & 63u) - 32) << 23;
        return sign | exp | ((uint32_t)r1 & 0x007FFFFFu);
    }
    }
}

static uint32_t prng_i32_special(Prng *p)
{
    static const uint32_t edges[10] = {
        0x00000000u, /* 0 */
        0x00000001u, /* +1 */
        0xFFFFFFFFu, /* -1 */
        0x7FFFFFFFu, /* INT32_MAX */
        0x80000000u, /* INT32_MIN */
        0x7FFFFF00u, /* near INT32_MAX (24-bit rounding boundary) */
        0x80000001u, /* INT32_MIN + 1 */
        0x01000001u, /* 2^24 + 1 (exact in 53b/64b, inexact in 24b) */
        0xFF000001u, /* -(2^24 - 1) */
        0x40000000u  /* 2^30 */
    };
    uint64_t r = prng_next(p);
    return edges[r % 10u];
}

/* ============================================================================
 * Corpus Builder (Directed Edge Cases + Deterministic Random Stress)
 * ============================================================================ */
typedef struct CaseVec {
    X87TestCase *data;
    size_t len;
    size_t cap;
    uint32_t next_id;
    int filter_op;      /* -1 for all */
    int64_t filter_id;  /* -1 for all */
} CaseVec;

static void cv_push(CaseVec *cv, const X87TestCase *in)
{
    uint32_t cid = cv->next_id++;
    if (cv->filter_op >= 0 && (int)in->op_id != cv->filter_op) {
        return;
    }
    if (cv->filter_id >= 0 && (int64_t)cid != cv->filter_id) {
        return;
    }
    if (cv->len == cv->cap) {
        cv->cap = cv->cap ? cv->cap * 2 : 1024;
        cv->data = (X87TestCase *)realloc(cv->data, cv->cap * sizeof(X87TestCase));
        if (!cv->data) {
            fprintf(stderr, "x87_verify: out of memory\n");
            exit(2);
        }
    }
    cv->data[cv->len] = *in;
    cv->data[cv->len].case_id = cid;
    cv->len++;
}

static void make_bcd_from_i64(uint8_t bcd[10], int64_t v, bool force_neg_zero)
{
    memset(bcd, 0, 10);
    uint64_t mag;
    if (v < 0) {
        bcd[9] = 0x80;
        mag = (uint64_t)(-(v + 1)) + 1ULL;
    } else {
        bcd[9] = force_neg_zero ? 0x80 : 0x00;
        mag = (uint64_t)v;
    }
    for (int i = 0; i < 9; i++) {
        unsigned d = (unsigned)(mag % 100ULL);
        mag /= 100ULL;
        bcd[i] = (uint8_t)(((d / 10u) << 4) | (d % 10u));
    }
}

/* Curated 80-bit operand bank covering every IEEE-754 and Intel x87 encoding class */
typedef struct EdgeX80 {
    uint16_t se;
    uint64_t sig;
} EdgeX80;

static const EdgeX80 EDGE_BANK[] = {
    { 0x0000, 0x0000000000000000ULL }, /* +0.0 */
    { 0x8000, 0x0000000000000000ULL }, /* -0.0 */
    { 0x3FFF, 0x8000000000000000ULL }, /* +1.0 */
    { 0xBFFF, 0x8000000000000000ULL }, /* -1.0 */
    { 0x4000, 0x8000000000000000ULL }, /* +2.0 */
    { 0x3FFE, 0x8000000000000000ULL }, /* +0.5 */
    { 0xBFFE, 0x8000000000000000ULL }, /* -0.5 */
    { 0x3FFF, 0xC000000000000000ULL }, /* +1.5 (exact halfway) */
    { 0xBFFF, 0xC000000000000000ULL }, /* -1.5 (exact halfway) */
    { 0x4000, 0xA000000000000000ULL }, /* +2.5 (exact halfway even) */
    { 0x4000, 0xC90FDAA22168C235ULL }, /* +pi */
    { 0x3FFF, 0x8000008000000000ULL }, /* 1 + 2^-24 (PC=24 halfway!) */
    { 0x3FFF, 0x8000000000000400ULL }, /* 1 + 2^-53 (PC=53 halfway!) */
    { 0x3FFF, 0x8000000000000001ULL }, /* 1 + 2^-63 (PC=64 ULP!) */
    { 0x4017, 0x8000000000000000ULL }, /* 2^24 = 16777216.0 */
    { 0x4034, 0x8000000000000000ULL }, /* 2^53 */
    { 0x403E, 0x8000000000000000ULL }, /* 2^63 (trig C2 boundary!) */
    { 0x0001, 0x8000000000000000ULL }, /* min positive normal */
    { 0x7FFE, 0xFFFFFFFFFFFFFFFFULL }, /* max finite normal */
    { 0x0000, 0x0000000000000001ULL }, /* smallest positive denormal */
    { 0x8000, 0x7FFFFFFFFFFFFFFFULL }, /* largest negative denormal */
    { 0x0000, 0x8000000000000000ULL }, /* positive pseudo-denormal */
    { 0x8000, 0x8000000000000001ULL }, /* negative pseudo-denormal */
    { 0x3FFF, 0x4000000000000000ULL }, /* unnormal encoding (unsupported!) */
    { 0x7FFF, 0x0000000000000000ULL }, /* pseudo-infinity (unsupported!) */
    { 0x7FFF, 0x4000000000000001ULL }, /* pseudo-NaN (unsupported!) */
    { 0x7FFF, 0x8000000000000000ULL }, /* +Inf */
    { 0xFFFF, 0x8000000000000000ULL }, /* -Inf */
    { 0xFFFF, 0xC000000000000000ULL }, /* canonical indefinite QNaN */
    { 0x7FFF, 0xC000123456789ABCULL }, /* +QNaN with payload */
    { 0x7FFF, 0x8000000000000001ULL }, /* +SNaN */
    { 0xFFFF, 0xA5A5A5A5A5A5A5A5ULL }, /* -SNaN with payload */
    /* Extended 80-bit boundary & non-canonical corpus (indices 32..47) */
    { 0x8001, 0x8000000000000000ULL }, /* min negative normal (-2^-16382) */
    { 0xFFFE, 0xFFFFFFFFFFFFFFFFULL }, /* max negative finite normal */
    { 0x0000, 0x7FFFFFFFFFFFFFFFULL }, /* largest positive subnormal (min_normal - 1 ULP) */
    { 0x8000, 0x0000000000000001ULL }, /* smallest negative subnormal */
    { 0x3C01, 0x8000000000000000ULL }, /* 2^-1022 (float64 min normal boundary) */
    { 0x3C00, 0xFFFFFFFFFFFFF800ULL }, /* float64 max subnormal boundary */
    { 0x43FE, 0xFFFFFFFFFFFFF800ULL }, /* float64 max finite normal */
    { 0x3F81, 0x8000000000000000ULL }, /* 2^-126 (float32 min normal boundary) */
    { 0x407E, 0xFFFFFF0000000000ULL }, /* float32 max finite normal */
    { 0x8000, 0xFFFFFFFFFFFFFFFFULL }, /* negative pseudo-denormal (all-ones sig) */
    { 0x0001, 0x0000000000000001ULL }, /* smallest-exponent unnormal (J=0, exp=1) */
    { 0x7FFE, 0x0000000000000000ULL }, /* max-exponent unnormal zero (J=0, sig=0) */
    { 0xFFFF, 0x0000000000000000ULL }, /* negative pseudo-infinity (unsupported) */
    { 0xFFFF, 0x0000000000000001ULL }, /* negative pseudo-SNaN (unsupported) */
    { 0x7FFF, 0xFFFFFFFFFFFFFFFFULL }, /* +QNaN with all-ones payload */
    { 0xFFFF, 0xC000DEADBEEFCAFEULL }, /* -QNaN with distinct payload */
};
#define EDGE_BANK_LEN (sizeof(EDGE_BANK) / sizeof(EDGE_BANK[0]))

static const uint16_t ALL_12_CW[12] = {
    0x007F, 0x047F, 0x087F, 0x0C7F, /* PC=24b x RN,RD,RU,RZ */
    0x027F, 0x067F, 0x0A7F, 0x0E7F, /* PC=53b x RN,RD,RU,RZ */
    0x037F, 0x077F, 0x0B7F, 0x0F7F  /* PC=64b x RN,RD,RU,RZ */
};

static const uint16_t REP_CWS[6] = {
    0x007F, /* PC=24, RN */
    0x047F, /* PC=24, RD */
    0x027F, /* PC=53, RN */
    0x0B7F, /* PC=64, RU */
    0x0F7F, /* PC=64, RZ */
    0x037F  /* PC=64, RN */
};

static void generate_directed_cases(CaseVec *cv)
{
    X87TestCase tc;

    /* 1. Xemu-Symphony #2883 exact FLD m64 + PC=24 arithmetic regressions (all 12 CWs) */
    for (int ci = 0; ci < 12; ci++) {
        memset(&tc, 0, sizeof(tc));
        tc.op_id = OP_FLD_M64;
        tc.cw = ALL_12_CW[ci];
        tc.flags = X87_CASE_DIRECTED;
        tc.mem64 = f64_bits(314159265.35897934); /* exact double: must NEVER round to 24b! */
        cv_push(cv, &tc);

        tc.op_id = OP_SEQ_FLD_PC_ARITH;
        tc.mem64 = f64_bits(314159265.35897934);
        tc.mem32 = f32_bits(1.0f);
        cv_push(cv, &tc);

        tc.mem64 = f64_bits(16777216.0); /* 2^24 + 1.0: rounds to 2^24 under PC=24 RN/RD/RZ! */
        tc.mem32 = f32_bits(1.0f);
        cv_push(cv, &tc);

        /* Also test exact FLD m32 under all 12 CWs with subnormal/normal/special float32 */
        tc.op_id = OP_FLD_M32;
        tc.mem32 = 0x3F800001u; /* 1 + 2^-23 */
        cv_push(cv, &tc);
        tc.mem32 = 0x00000001u; /* smallest float32 subnormal */
        cv_push(cv, &tc);
        tc.mem32 = 0x7FC01234u; /* float32 QNaN */
        cv_push(cv, &tc);
        tc.mem32 = 0x7F800001u; /* float32 SNaN */
        cv_push(cv, &tc);
    }

    /* 2. Reserved PC=01 (0x013F..0x0D3F) & unmasked exception CWs (safe non-faulting + FNSTENV-captured) */
    {
        static const uint16_t special_cws[] = {
            0x017F, 0x057F, 0x097F, 0x0D7F, /* Reserved PC=01 */
            0x0340, /* all exceptions unmasked */
            0x037E, /* IE unmasked */
            0x037B, /* ZE unmasked */
            0x035F  /* PE unmasked */
        };
        for (size_t i = 0; i < sizeof(special_cws) / sizeof(special_cws[0]); i++) {
            /* Exact non-faulting 1.0 + 2.0 = 3.0 */
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_FADD_ST0_ST1;
            tc.cw = special_cws[i];
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x3FFF, 0x8000000000000000ULL);
            make_x80(tc.op_b, 0x4000, 0x8000000000000000ULL);
            cv_push(cv, &tc);

            /* Unmasked exception capture via FNSTENV (1.0 / 0.0 -> ZE + ES + B when ZE unmasked) */
            tc.op_id = OP_FDIV_ST0_ST1;
            tc.flags = X87_CASE_DIRECTED | X87_CASE_UNMASKED_NOFSTP;
            make_x80(tc.op_a, 0x3FFF, 0x8000000000000000ULL);
            make_x80(tc.op_b, 0x0000, 0x0000000000000000ULL);
            cv_push(cv, &tc);

            /* 0.0 / 0.0 -> IE + ES + B when IE unmasked */
            make_x80(tc.op_a, 0x0000, 0x0000000000000000ULL);
            make_x80(tc.op_b, 0x0000, 0x0000000000000000ULL);
            cv_push(cv, &tc);

            /* 1.0 / 3.0 -> PE + ES + B when PE unmasked */
            make_x80(tc.op_a, 0x3FFF, 0x8000000000000000ULL);
            make_x80(tc.op_b, 0x4000, 0xC000000000000000ULL);
            cv_push(cv, &tc);
        }
    }

    /* 3. Directed operand-class matrix across core arithmetic & comparisons */
    {
        static const X87OpId bin_ops[] = {
            OP_FADD_ST0_ST1, OP_FSUB_ST0_ST1, OP_FMUL_ST0_ST1, OP_FDIV_ST0_ST1,
            OP_FCOM_ST1, OP_FUCOM_ST1, OP_FCOMI_ST1, OP_FUCOMI_ST1
        };
        /* Key representative indices into EDGE_BANK covering all classes */
        static const size_t key_idx[] = {
            0, 1, 2, 3, 11, 12, 13, 17, 18, 19, 21, 23, 24, 25, 26, 27, 28, 29, 30, 31
        };
        for (size_t oi = 0; oi < sizeof(bin_ops) / sizeof(bin_ops[0]); oi++) {
            for (size_t i = 0; i < sizeof(key_idx) / sizeof(key_idx[0]); i++) {
                size_t j = (i * 7 + 3) % (sizeof(key_idx) / sizeof(key_idx[0]));
                for (int ci = 0; ci < 3; ci++) {
                    static const uint16_t cws3[3] = { 0x007F, 0x027F, 0x037F };
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = bin_ops[oi];
                    tc.cw = cws3[ci];
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, EDGE_BANK[key_idx[i]].se, EDGE_BANK[key_idx[i]].sig);
                    make_x80(tc.op_b, EDGE_BANK[key_idx[j]].se, EDGE_BANK[key_idx[j]].sig);
                    cv_push(cv, &tc);
                }
            }
        }
        /* Symmetric edge pairs for FADD/FMUL/FDIV under all 4 rounding modes */
        static const size_t sym_idx[] = { 0, 1, 2, 3, 11, 12, 13, 19, 21, 26, 28, 30 };
        for (size_t i = 0; i < sizeof(sym_idx) / sizeof(sym_idx[0]); i++) {
            for (size_t j = 0; j < sizeof(sym_idx) / sizeof(sym_idx[0]); j++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_FADD_ST0_ST1;
                tc.cw = ALL_12_CW[(i + j) % 12];
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, EDGE_BANK[sym_idx[i]].se, EDGE_BANK[sym_idx[i]].sig);
                make_x80(tc.op_b, EDGE_BANK[sym_idx[j]].se, EDGE_BANK[sym_idx[j]].sig);
                cv_push(cv, &tc);
            }
        }
    }

    /* 4. Directed unary, FSQRT, FRNDINT, FXAM, stores, integer conversions across ENTIRE EDGE_BANK */
    {
        static const X87OpId unary_ops[] = {
            OP_FSQRT, OP_FCHS, OP_FABS, OP_FRNDINT, OP_FXAM, OP_FTST, OP_FXTRACT,
            OP_FST_M64, OP_FST_M32, OP_FSTP_M80, OP_FISTP_M16, OP_FISTP_M32, OP_FISTP_M64
        };
        for (size_t oi = 0; oi < sizeof(unary_ops) / sizeof(unary_ops[0]); oi++) {
            for (size_t i = 0; i < EDGE_BANK_LEN; i++) {
                int cw_count = (unary_ops[oi] == OP_FRNDINT || unary_ops[oi] == OP_FSQRT ||
                                unary_ops[oi] == OP_FST_M64 || unary_ops[oi] == OP_FST_M32)
                                   ? 6 : 2;
                for (int ci = 0; ci < cw_count; ci++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = unary_ops[oi];
                    tc.cw = REP_CWS[ci];
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, EDGE_BANK[i].se, EDGE_BANK[i].sig);
                    make_x80(tc.op_b, 0x3FFF, 0x8000000000000000ULL);
                    cv_push(cv, &tc);
                }
            }
        }
        /* FXAM on empty register slot */
        memset(&tc, 0, sizeof(tc));
        tc.op_id = OP_FXAM;
        tc.cw = 0x037F;
        tc.flags = X87_CASE_DIRECTED | X87_CASE_EMPTY_ST0;
        cv_push(cv, &tc);
    }

    /* 5. Directed FPREM & FPREM1 (complete & partial reduction, all PCs, edges) */
    {
        static const EdgeX80 prem_a[] = {
            { 0x0000, 0x0000000000000000ULL }, /* +0 */
            { 0x8000, 0x0000000000000000ULL }, /* -0 */
            { 0x4001, 0xB000000000000000ULL }, /* 5.5 */
            { 0xC001, 0xB000000000000000ULL }, /* -5.5 */
            { 0x4010, 0xC90FDAA22168C235ULL }, /* large normal */
            { 0x4100, 0x923456789ABCDEF1ULL }, /* expdiff > 63 => partial reduction C2=1! */
            { 0x0000, 0x0000000000000005ULL }, /* denormal */
            { 0x7FFF, 0x8000000000000000ULL }, /* +Inf */
            { 0xFFFF, 0xC000000000000000ULL }, /* QNaN */
        };
        static const EdgeX80 prem_b[] = {
            { 0x4000, 0x8000000000000000ULL }, /* 2.0 */
            { 0x3FFF, 0xC000000000000000ULL }, /* 1.5 */
            { 0x3FFF, 0x8000000000000001ULL }, /* 1 + 2^-63 (PC sensitivity!) */
            { 0x0000, 0x0000000000000000ULL }, /* 0.0 => IE */
            { 0x7FFF, 0x8000000000000000ULL }, /* +Inf */
        };
        for (int op = OP_FPREM; op <= OP_FPREM1; op++) {
            for (size_t i = 0; i < sizeof(prem_a) / sizeof(prem_a[0]); i++) {
                for (size_t j = 0; j < sizeof(prem_b) / sizeof(prem_b[0]); j++) {
                    for (int ci = 0; ci < 3; ci++) {
                        static const uint16_t pcs[3] = { 0x007F, 0x027F, 0x037F };
                        memset(&tc, 0, sizeof(tc));
                        tc.op_id = (uint16_t)op;
                        tc.cw = pcs[ci];
                        tc.flags = X87_CASE_DIRECTED;
                        make_x80(tc.op_a, prem_a[i].se, prem_a[i].sig);
                        make_x80(tc.op_b, prem_b[j].se, prem_b[j].sig);
                        cv_push(cv, &tc);
                    }
                }
            }
        }
    }

    /* 6. Directed Transcendentals (FSIN, FCOS, FSINCOS, FPTAN, FPATAN, F2XM1, FYL2X, FYL2XP1, FSCALE) */
    {
        static const EdgeX80 trig_vals[] = {
            { 0x0000, 0x0000000000000000ULL }, /* +0 */
            { 0x8000, 0x0000000000000000ULL }, /* -0 */
            { 0x3FFE, 0xC90FDAA22168C235ULL }, /* pi/4 */
            { 0x3FFF, 0xC90FDAA22168C235ULL }, /* pi/2 */
            { 0x4000, 0xC90FDAA22168C235ULL }, /* pi */
            { 0xC000, 0xC90FDAA22168C235ULL }, /* -pi */
            { 0x3FFF, 0x8000000000000000ULL }, /* +1.0 */
            { 0xBFFF, 0x8000000000000000ULL }, /* -1.0 */
            { 0x3FFE, 0x8000000000000000ULL }, /* +0.5 */
            { 0xBFFE, 0x8000000000000000ULL }, /* -0.5 */
            { 0x3FED, 0xA000000000000000ULL }, /* tiny normal ~1e-5 */
            { 0x403D, 0x8000000000000000ULL }, /* 2^62 (in-range) */
            { 0x403E, 0x8000000000000000ULL }, /* 2^63 (out-of-range => C2=1!) */
            { 0xC03E, 0x8000000000000000ULL }, /* -2^63 (out-of-range => C2=1!) */
            { 0x0000, 0x0000000000000001ULL }, /* denormal */
            { 0x7FFF, 0x8000000000000000ULL }, /* +Inf */
            { 0xFFFF, 0xC000000000000000ULL }, /* QNaN */
            { 0x7FFF, 0x8000000000000001ULL }, /* SNaN */
        };
        static const X87OpId trig_ops[] = {
            OP_FSIN, OP_FCOS, OP_FSINCOS, OP_FPTAN, OP_F2XM1
        };
        for (size_t oi = 0; oi < sizeof(trig_ops) / sizeof(trig_ops[0]); oi++) {
            for (size_t i = 0; i < sizeof(trig_vals) / sizeof(trig_vals[0]); i++) {
                /* F2XM1 architecturally defined ONLY for [-1.0, +1.0] + special values */
                if (trig_ops[oi] == OP_F2XM1 && i != 0 && i != 1 && i != 6 &&
                    i != 7 && i != 8 && i != 9 && i != 10 && i != 14 && i != 16 && i != 17) {
                    continue;
                }
                for (int ci = 0; ci < 3; ci++) {
                    static const uint16_t pcs[3] = { 0x007F, 0x027F, 0x037F };
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = trig_ops[oi];
                    tc.cw = pcs[ci];
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, trig_vals[i].se, trig_vals[i].sig);
                    make_x80(tc.op_b, 0x3FFF, 0x8000000000000000ULL);
                    cv_push(cv, &tc);
                }
            }
        }
        /* Two-operand transcendentals: FPATAN, FYL2X, FYL2XP1, FSCALE */
        static const EdgeX80 log_x[] = {
            { 0x3FFF, 0x8000000000000000ULL }, /* 1.0 */
            { 0x4000, 0x8000000000000000ULL }, /* 2.0 */
            { 0x3FFE, 0x8000000000000000ULL }, /* 0.5 */
            { 0x3FFD, 0x8000000000000000ULL }, /* 0.25 (valid for fyl2xp1!) */
            { 0xBFFD, 0x8000000000000000ULL }, /* -0.25 (valid for fyl2xp1!) */
            { 0x0000, 0x0000000000000000ULL }, /* +0.0 */
            { 0x8000, 0x0000000000000000ULL }, /* -0.0 */
            { 0xBFFF, 0x8000000000000000ULL }, /* -1.0 */
            { 0x7FFF, 0x8000000000000000ULL }, /* +Inf */
            { 0xFFFF, 0xC000000000000000ULL }, /* QNaN */
        };
        static const EdgeX80 log_y[] = {
            { 0x3FFF, 0x8000000000000000ULL }, /* +1.0 */
            { 0xBFFF, 0x8000000000000000ULL }, /* -1.0 */
            { 0x4001, 0xC000000000000000ULL }, /* +6.0 */
            { 0x0000, 0x0000000000000000ULL }, /* +0.0 */
            { 0x7FFF, 0x8000000000000000ULL }, /* +Inf */
        };
        static const X87OpId bin_trans[] = { OP_FPATAN, OP_FYL2X, OP_FYL2XP1, OP_FSCALE };
        for (size_t oi = 0; oi < 4; oi++) {
            for (size_t i = 0; i < sizeof(log_x) / sizeof(log_x[0]); i++) {
                /* FYL2XP1 domain is -(1 - sqrt(2)/2) .. +(1 - sqrt(2)/2) ~ [-0.2928, +0.2928] */
                if (bin_trans[oi] == OP_FYL2XP1 && i != 3 && i != 4 && i != 5 && i != 6 && i != 9) {
                    continue;
                }
                for (size_t j = 0; j < sizeof(log_y) / sizeof(log_y[0]); j++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = bin_trans[oi];
                    tc.cw = (j & 1) ? 0x007F : 0x037F;
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, log_x[i].se, log_x[i].sig);
                    make_x80(tc.op_b, log_y[j].se, log_y[j].sig);
                    cv_push(cv, &tc);
                }
            }
        }
    }

    /* 7. Directed BCD (FBLD & FBSTP) */
    {
        static const int64_t bcd_vals[] = {
            0, 1, -1, 42, -999999,
            123456789012345678LL,
            -123456789012345678LL,
            999999999999999999LL,
            -999999999999999999LL
        };
        for (size_t i = 0; i < sizeof(bcd_vals) / sizeof(bcd_vals[0]); i++) {
            for (int ci = 0; ci < 3; ci++) {
                static const uint16_t pcs[3] = { 0x007F, 0x027F, 0x037F };
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_FBLD;
                tc.cw = pcs[ci];
                tc.flags = X87_CASE_DIRECTED;
                make_bcd_from_i64(tc.bcd, bcd_vals[i], false);
                cv_push(cv, &tc);
            }
        }
        /* Negative zero BCD */
        memset(&tc, 0, sizeof(tc));
        tc.op_id = OP_FBLD;
        tc.cw = 0x037F;
        tc.flags = X87_CASE_DIRECTED;
        make_bcd_from_i64(tc.bcd, 0, true);
        cv_push(cv, &tc);

        /* FBSTP directed: exact, fractional in all 4 RCs, overflow >= 10^18, NaN, Inf, +/-0 */
        static const EdgeX80 fbstp_in[] = {
            { 0x0000, 0x0000000000000000ULL }, /* +0 */
            { 0x8000, 0x0000000000000000ULL }, /* -0 */
            { 0x3FFF, 0xC000000000000000ULL }, /* +1.5 */
            { 0xBFFF, 0xC000000000000000ULL }, /* -1.5 */
            { 0x4000, 0xA000000000000000ULL }, /* +2.5 */
            { 0x403A, 0xDE0B6B3A763FFFF8ULL }, /* near 10^18 - 1 */
            { 0x403A, 0xDE0B6B3A76400000ULL }, /* exactly 10^18 => invalid BCD! */
            { 0x7FFF, 0x8000000000000000ULL }, /* +Inf => invalid BCD */
            { 0xFFFF, 0xC000000000000000ULL }, /* QNaN => invalid BCD */
        };
        for (size_t i = 0; i < sizeof(fbstp_in) / sizeof(fbstp_in[0]); i++) {
            for (int rci = 0; rci < 4; rci++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_FBSTP;
                tc.cw = (uint16_t)(0x037F | (rci << 10));
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, fbstp_in[i].se, fbstp_in[i].sig);
                make_x80(tc.op_b, 0x3FFF, 0x8000000000000000ULL);
                cv_push(cv, &tc);
            }
        }
    }

    /* 8. Directed constants (FLD1/FLDZ/FLDPI/FLDL2T/FLDL2E/FLDLG2/FLDLN2) x all 4 rounding modes x 3 PCs */
    for (uint16_t k = 0; k < 7; k++) {
        for (int ci = 0; ci < 12; ci++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_FLD_CONST;
            tc.cw = ALL_12_CW[ci];
            tc.extra = k;
            tc.flags = X87_CASE_DIRECTED;
            cv_push(cv, &tc);
        }
    }

    /* 9. Directed integer loads (FILD m16/m32/m64) & stack wrap/overflow & CW transitions */
    {
        static const int16_t i16s[] = { 0, 1, -1, 32767, -32768 };
        for (size_t i = 0; i < 5; i++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_FILD_M16;
            tc.cw = 0x007F; /* verify PC=24 does not truncate integer loads! */
            tc.mem16 = (uint16_t)i16s[i];
            tc.flags = X87_CASE_DIRECTED;
            cv_push(cv, &tc);
        }
        static const int32_t i32s[] = { 0, 1, -1, 0x7FFFFFFF, (int32_t)0x80000000u, 16777217 };
        for (size_t i = 0; i < 6; i++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_FILD_M32;
            tc.cw = 0x007F;
            tc.mem32 = (uint32_t)i32s[i];
            tc.flags = X87_CASE_DIRECTED;
            cv_push(cv, &tc);
        }
        static const int64_t i64s[] = {
            0, 1, -1, INT64_MAX, INT64_MIN, 0x123456789ABCDEF1LL
        };
        for (size_t i = 0; i < 6; i++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_FILD_M64;
            tc.cw = 0x007F;
            tc.mem64 = (uint64_t)i64s[i];
            tc.flags = X87_CASE_DIRECTED;
            cv_push(cv, &tc);
        }

        /* Stack wrap and stack overflow */
        for (int ci = 0; ci < 3; ci++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_STACK_WRAP;
            tc.cw = REP_CWS[ci];
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x4000, 0xC000000000000000ULL);
            make_x80(tc.op_b, 0x3FFF, 0xA000000000000000ULL);
            cv_push(cv, &tc);

            tc.op_id = OP_STACK_OVERFLOW;
            cv_push(cv, &tc);
        }

        /* CW transitions & lazy SW sequences */
        for (int ci = 0; ci < 12; ci++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_SEQ_CW_TRANSITION;
            tc.cw = ALL_12_CW[ci];
            tc.cw2 = ALL_12_CW[(ci + 5) % 12];
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x4000, 0xC90FDAA22168C235ULL);
            make_x80(tc.op_b, 0x3FFF, 0x999999999999999AULL);
            tc.mem64 = f64_bits(1.2345678901234567);
            tc.mem32 = f32_bits(0.33333334f);
            cv_push(cv, &tc);

            tc.op_id = OP_SEQ_LAZY_SW;
            cv_push(cv, &tc);

            tc.op_id = OP_SEQ_REPEAT_CHAIN;
            cv_push(cv, &tc);
        }
    }

    /* 10. Raw 80-bit load/store round-trip vs PC-affected arithmetic & PC-invariant ops */
    {
        static const uint16_t pc3[3] = { 0x007F, 0x027F, 0x037F };
        for (size_t i = 0; i < EDGE_BANK_LEN; i++) {
            for (int ci = 0; ci < 3; ci++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_FLD_FSTP_M80_RT;
                tc.cw = pc3[ci];
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, EDGE_BANK[i].se, EDGE_BANK[i].sig);
                cv_push(cv, &tc);
            }
            /* Contrast raw load/store with PC-affected arithmetic (op_a + 1.0) */
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_FLD_M80_ARITH;
            tc.cw = 0x007F; /* PC=24 */
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, EDGE_BANK[i].se, EDGE_BANK[i].sig);
            make_x80(tc.op_b, 0x3FFF, 0x8000000000000000ULL);
            cv_push(cv, &tc);
        }
        /* Verify PC=24/53 does NOT round non-arithmetic data-move/unary ops on 1 + 2^-63 */
        static const X87OpId pc_invar_ops[] = {
            OP_FCHS, OP_FABS, OP_FLD_ST1, OP_FST_ST1, OP_FSTP_ST1, OP_FXCH_ST1,
            OP_FLD_ST2, OP_FST_ST2, OP_FXCH_ST2
        };
        for (size_t oi = 0; oi < sizeof(pc_invar_ops) / sizeof(pc_invar_ops[0]); oi++) {
            for (int ci = 0; ci < 4; ci++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = pc_invar_ops[oi];
                tc.cw = ALL_12_CW[ci]; /* PC=24 x all 4 RCs */
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, 0x3FFF, 0x8000000000000001ULL); /* 1 + 2^-63 */
                make_x80(tc.op_b, 0x4000, 0xC90FDAA22168C235ULL); /* pi */
                cv_push(cv, &tc);
            }
        }
    }

    /* 11. Extended arithmetic pop (FSUBRP/FDIVRP), store-pop (FSTP m64/m32/st1),
     *     stack control (FFREE/FINCSTP/FDECSTP) & stack underflow */
    {
        static const X87OpId ext_bin[] = { OP_FSUBRP_ST1_ST0, OP_FDIVRP_ST1_ST0 };
        static const size_t kidx[] = { 0, 1, 2, 3, 11, 13, 17, 18, 19, 26, 27, 28, 30, 32, 33, 34 };
        for (size_t oi = 0; oi < 2; oi++) {
            for (size_t i = 0; i < sizeof(kidx) / sizeof(kidx[0]); i++) {
                size_t j = (i * 5 + 1) % (sizeof(kidx) / sizeof(kidx[0]));
                for (int ci = 0; ci < 3; ci++) {
                    static const uint16_t pc3[3] = { 0x007F, 0x027F, 0x037F };
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = ext_bin[oi];
                    tc.cw = pc3[ci];
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, EDGE_BANK[kidx[i]].se, EDGE_BANK[kidx[i]].sig);
                    make_x80(tc.op_b, EDGE_BANK[kidx[j]].se, EDGE_BANK[kidx[j]].sig);
                    cv_push(cv, &tc);
                }
            }
        }
        /* FSTP m64 / FSTP m32 across all 48 EDGE_BANK encodings & representative CWs */
        for (size_t i = 0; i < EDGE_BANK_LEN; i++) {
            for (int ci = 0; ci < 4; ci++) {
                uint16_t cw_rc = (uint16_t)(0x037F | (ci << 10)); /* all 4 RCs */
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_FSTP_M64;
                tc.cw = cw_rc;
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, EDGE_BANK[i].se, EDGE_BANK[i].sig);
                make_x80(tc.op_b, 0x3FFF, 0x8000000000000000ULL);
                cv_push(cv, &tc);

                tc.op_id = OP_FSTP_M32;
                cv_push(cv, &tc);
            }
        }
        /* FFREE ST0, FINCSTP, FDECSTP */
        static const X87OpId stk_ops[] = { OP_FFREE_ST0, OP_FINCSTP, OP_FDECSTP };
        for (size_t oi = 0; oi < 3; oi++) {
            for (size_t i = 0; i < 6; i++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = stk_ops[oi];
                tc.cw = REP_CWS[i];
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, EDGE_BANK[i * 5].se, EDGE_BANK[i * 5].sig);
                make_x80(tc.op_b, EDGE_BANK[(i * 5 + 2) % EDGE_BANK_LEN].se,
                         EDGE_BANK[(i * 5 + 2) % EDGE_BANK_LEN].sig);
                cv_push(cv, &tc);
            }
        }
        /* Stack underflow across 4 underflowing instructions x 3 CWs */
        for (uint16_t mode = 0; mode < 4; mode++) {
            for (int ci = 0; ci < 3; ci++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_STACK_UNDERFLOW;
                tc.cw = REP_CWS[ci];
                tc.extra = mode;
                tc.flags = X87_CASE_DIRECTED;
                cv_push(cv, &tc);
            }
        }
    }

    /* 12. Extended comparisons (FCOMP/FCOMPP/FUCOMP/FUCOMPP/FCOMIP/FUCOMIP + empty stack) */
    {
        static const X87OpId cmp_ops[] = {
            OP_FCOMP_ST1, OP_FCOMPP, OP_FUCOMP_ST1, OP_FUCOMPP,
            OP_FCOMIP_ST1, OP_FUCOMIP_ST1
        };
        static const size_t cidx[] = { 0, 1, 2, 3, 4, 19, 26, 27, 28, 29, 30, 31 };
        for (size_t oi = 0; oi < sizeof(cmp_ops) / sizeof(cmp_ops[0]); oi++) {
            for (size_t i = 0; i < sizeof(cidx) / sizeof(cidx[0]); i++) {
                size_t j = (i * 5 + 3) % (sizeof(cidx) / sizeof(cidx[0]));
                memset(&tc, 0, sizeof(tc));
                tc.op_id = cmp_ops[oi];
                tc.cw = 0x037F;
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, EDGE_BANK[cidx[i]].se, EDGE_BANK[cidx[i]].sig);
                make_x80(tc.op_b, EDGE_BANK[cidx[j]].se, EDGE_BANK[cidx[j]].sig);
                cv_push(cv, &tc);
            }
        }
        /* FCOMP m64 / m32 with +/-0, normals, +/-Inf, QNaN, SNaN */
        static const uint64_t cmp_m64[] = {
            0x0000000000000000ULL, 0x8000000000000000ULL,
            0x3FF0000000000000ULL, 0xBFF0000000000000ULL,
            0x7FF0000000000000ULL, 0xFFF0000000000000ULL,
            0x7FF8000000000001ULL, 0x7FF0000000000001ULL
        };
        static const uint32_t cmp_m32[] = {
            0x00000000u, 0x80000000u, 0x3F800000u, 0xBF800000u,
            0x7F800000u, 0xFF800000u, 0x7FC00001u, 0x7F800001u
        };
        for (size_t i = 0; i < 8; i++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_FCOMP_M64;
            tc.cw = 0x037F;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, EDGE_BANK[i % 4].se, EDGE_BANK[i % 4].sig);
            make_x80(tc.op_b, 0x3FFF, 0x8000000000000000ULL);
            tc.mem64 = cmp_m64[i];
            cv_push(cv, &tc);

            tc.op_id = OP_FCOMP_M32;
            tc.mem32 = cmp_m32[i];
            cv_push(cv, &tc);
        }
        /* Empty-stack comparisons (must trigger IE + SF + unordered CC/EFLAGS) */
        static const X87OpId empty_cmps[] = {
            OP_FCOM_ST1, OP_FUCOM_ST1, OP_FCOMI_ST1, OP_FUCOMI_ST1,
            OP_FCOMP_ST1, OP_FUCOMP_ST1
        };
        for (size_t oi = 0; oi < sizeof(empty_cmps) / sizeof(empty_cmps[0]); oi++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = empty_cmps[oi];
            tc.cw = 0x037F;
            tc.flags = X87_CASE_DIRECTED | X87_CASE_EMPTY_ST0;
            cv_push(cv, &tc);
        }
    }

    /* 13. Non-popping FIST m16/m32 & signed boundary values across all 4 rounding modes */
    {
        static const EdgeX80 int_bounds[] = {
            { 0x0000, 0x0000000000000000ULL }, /* +0.0 */
            { 0x8000, 0x0000000000000000ULL }, /* -0.0 */
            { 0x3FFE, 0x8000000000000000ULL }, /* +0.5 */
            { 0xBFFE, 0x8000000000000000ULL }, /* -0.5 */
            { 0x3FFF, 0xC000000000000000ULL }, /* +1.5 */
            { 0xBFFF, 0xC000000000000000ULL }, /* -1.5 */
            { 0x400D, 0xFFFE000000000000ULL }, /* +32767.0 (INT16_MAX) */
            { 0x400D, 0xFFFF000000000000ULL }, /* +32767.5 (INT16_MAX + 0.5 -> RC-dependent!) */
            { 0x400E, 0x8000000000000000ULL }, /* +32768.0 (INT16 overflow -> 0x8000 + IE) */
            { 0xC00E, 0x8000000000000000ULL }, /* -32768.0 (INT16_MIN) */
            { 0xC00E, 0x8000800000000000ULL }, /* -32768.5 (INT16_MIN - 0.5 -> RC-dependent!) */
            { 0xC00E, 0x8001000000000000ULL }, /* -32769.0 (INT16 underflow -> 0x8000 + IE) */
            { 0x401D, 0xFFFFFFFE00000000ULL }, /* +2147483647.0 (INT32_MAX) */
            { 0x401D, 0xFFFFFFFF00000000ULL }, /* +2147483647.5 (INT32_MAX + 0.5) */
            { 0x401E, 0x8000000000000000ULL }, /* +2147483648.0 (INT32 overflow) */
            { 0xC01E, 0x8000000000000000ULL }, /* -2147483648.0 (INT32_MIN) */
            { 0x403D, 0xFFFFFFFFFFFFFFFFULL }, /* +2^63 - 1 (INT64_MAX) */
            { 0x403E, 0x8000000000000000ULL }, /* +2^63 (INT64 overflow) */
            { 0xC03E, 0x8000000000000000ULL }, /* -2^63 (INT64_MIN) */
            { 0x7FFF, 0x8000000000000000ULL }, /* +Inf */
            { 0xFFFF, 0xC000000000000000ULL }, /* QNaN */
        };
        static const X87OpId fist_ops[] = {
            OP_FIST_M16, OP_FIST_M32, OP_FISTP_M16, OP_FISTP_M32, OP_FISTP_M64
        };
        for (size_t oi = 0; oi < sizeof(fist_ops) / sizeof(fist_ops[0]); oi++) {
            for (size_t i = 0; i < sizeof(int_bounds) / sizeof(int_bounds[0]); i++) {
                for (int rci = 0; rci < 4; rci++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = fist_ops[oi];
                    tc.cw = (uint16_t)(0x037F | (rci << 10));
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, int_bounds[i].se, int_bounds[i].sig);
                    make_x80(tc.op_b, 0x3FFF, 0x8000000000000000ULL);
                    cv_push(cv, &tc);
                }
            }
        }
    }

    /* 14. All 6 x87 exception classes independently & combined + sticky/FNCLEX lifecycle */
    {
        typedef struct ExcpCase {
            X87OpId  op;
            EdgeX80  a;
            EdgeX80  b;
            uint16_t unmask_cw; /* CW unmasking the primary exception */
        } ExcpCase;
        static const ExcpCase excp_cases[] = {
            /* IE: 0/0 (also proves IE priority over ZE) */
            { OP_FDIV_ST0_ST1, { 0x0000, 0x0000000000000000ULL }, { 0x0000, 0x0000000000000000ULL }, 0x037E },
            /* IE: Inf - Inf */
            { OP_FSUB_ST0_ST1, { 0x7FFF, 0x8000000000000000ULL }, { 0x7FFF, 0x8000000000000000ULL }, 0x037E },
            /* IE: 0 * Inf */
            { OP_FMUL_ST0_ST1, { 0x0000, 0x0000000000000000ULL }, { 0x7FFF, 0x8000000000000000ULL }, 0x037E },
            /* IE: sqrt(-1) */
            { OP_FSQRT,        { 0xBFFF, 0x8000000000000000ULL }, { 0x3FFF, 0x8000000000000000ULL }, 0x037E },
            /* DE: denormal * 2.0 (exact, DE only) */
            { OP_FMUL_ST0_ST1, { 0x0000, 0x0000000000000001ULL }, { 0x4000, 0x8000000000000000ULL }, 0x037D },
            /* ZE: 1.0 / 0.0 */
            { OP_FDIV_ST0_ST1, { 0x3FFF, 0x8000000000000000ULL }, { 0x0000, 0x0000000000000000ULL }, 0x037B },
            /* OE + PE: max_normal * 2.0 */
            { OP_FMUL_ST0_ST1, { 0x7FFE, 0xFFFFFFFFFFFFFFFFULL }, { 0x4000, 0x8000000000000000ULL }, 0x0377 },
            /* UE + PE: min_normal / 3.0 */
            { OP_FDIV_ST0_ST1, { 0x0001, 0x8000000000000000ULL }, { 0x4000, 0xC000000000000000ULL }, 0x036F },
            /* PE: 1.0 / 3.0 */
            { OP_FDIV_ST0_ST1, { 0x3FFF, 0x8000000000000000ULL }, { 0x4000, 0xC000000000000000ULL }, 0x035F },
            /* DE + PE: denormal + 1.0 */
            { OP_FADD_ST0_ST1, { 0x0000, 0x0000000000000001ULL }, { 0x3FFF, 0x8000000000000000ULL }, 0x037D },
            /* DE + ZE: denormal / 0.0 */
            { OP_FDIV_ST0_ST1, { 0x0000, 0x0000000000000001ULL }, { 0x0000, 0x0000000000000000ULL }, 0x037B },
            /* IE + DE: SNaN + denormal */
            { OP_FADD_ST0_ST1, { 0x7FFF, 0x8000000000000001ULL }, { 0x0000, 0x0000000000000001ULL }, 0x037E },
        };
        for (size_t i = 0; i < sizeof(excp_cases) / sizeof(excp_cases[0]); i++) {
            /* Masked run */
            memset(&tc, 0, sizeof(tc));
            tc.op_id = excp_cases[i].op;
            tc.cw = 0x037F;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, excp_cases[i].a.se, excp_cases[i].a.sig);
            make_x80(tc.op_b, excp_cases[i].b.se, excp_cases[i].b.sig);
            cv_push(cv, &tc);

            /* Unmasked non-waiting capture via FNSTENV */
            tc.cw = excp_cases[i].unmask_cw;
            tc.flags = X87_CASE_DIRECTED | X87_CASE_UNMASKED_NOFSTP;
            cv_push(cv, &tc);
        }
        /* Sticky flags + FNCLEX lifecycle */
        static const EdgeX80 sf_a[] = {
            { 0x3FFF, 0x8000000000000000ULL }, /* 1/3 -> PE */
            { 0x3FFF, 0x8000000000000000ULL }, /* 1/0 -> ZE */
            { 0x0000, 0x0000000000000000ULL }, /* 0/0 -> IE */
            { 0x7FFE, 0xFFFFFFFFFFFFFFFFULL }, /* max/0.5 -> OE+PE */
        };
        static const EdgeX80 sf_b[] = {
            { 0x4000, 0xC000000000000000ULL }, /* 3.0 */
            { 0x0000, 0x0000000000000000ULL }, /* 0.0 */
            { 0x0000, 0x0000000000000000ULL }, /* 0.0 */
            { 0x3FFE, 0x8000000000000000ULL }, /* 0.5 */
        };
        for (size_t i = 0; i < 4; i++) {
            for (int ci = 0; ci < 3; ci++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_SEQ_STICKY_FNCLEX;
                tc.cw = REP_CWS[ci];
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, sf_a[i].se, sf_a[i].sig);
                make_x80(tc.op_b, sf_b[i].se, sf_b[i].sig);
                tc.mem64 = f64_bits(2.0);
                cv_push(cv, &tc);
            }
        }
    }

    /* 15. Environment & State Save/Restore (FNSTENV/FLDENV, FNSAVE/FRSTOR),
     *     FNINIT vs FINIT, and Recoverable #MF FWAIT/FINIT Trap Verification */
    {
        /* FNSTENV / FLDENV across masked (ALL_12_CW) and unmasked CWs */
        for (int ci = 0; ci < 12; ci++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_SEQ_FNSTENV_FLDENV;
            tc.cw = ALL_12_CW[ci];
            tc.cw2 = ALL_12_CW[(ci + 7) % 12];
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x3FFF, 0x8000000000000000ULL); /* 1.0 / 3.0 -> PE */
            make_x80(tc.op_b, 0x4000, 0xC000000000000000ULL);
            cv_push(cv, &tc);

            tc.op_id = OP_SEQ_FNSAVE_FRSTOR;
            make_x80(tc.op_a, 0x4000, 0xC90FDAA22168C235ULL); /* pi + 1.5 */
            make_x80(tc.op_b, 0x3FFF, 0xC000000000000000ULL);
            cv_push(cv, &tc);

            tc.op_id = OP_SEQ_STACK_FNSAVE_FRSTOR;
            make_x80(tc.op_a, (ci & 1) ? 0x0000 : 0x3FFF, (ci & 1) ? 0ULL : 0xC000000000000000ULL);
            make_x80(tc.op_b, 0x4000, 0xA000000000000000ULL);
            cv_push(cv, &tc);
        }
        /* Unmasked CW FNSTENV/FLDENV (verifies FNSTENV exception-masking side effect CW |= 0x3F) */
        static const uint16_t unmask_env_cws[] = { 0x037E, 0x037B, 0x035F, 0x0340 };
        for (size_t i = 0; i < 4; i++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_SEQ_FNSTENV_FLDENV;
            tc.cw = unmask_env_cws[i];
            tc.cw2 = 0x007F;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x3FFF, 0x8000000000000000ULL); /* 1.0 / 0.0 -> ZE */
            make_x80(tc.op_b, 0x0000, 0x0000000000000000ULL);
            cv_push(cv, &tc);
        }
        /* FNINIT reset (both masked and pending unmasked exception — must NOT fault!) */
        for (size_t i = 0; i < 4; i++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_SEQ_FNINIT_RESET;
            tc.cw = (i == 0) ? 0x007F : unmask_env_cws[i];
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x3FFF, 0x8000000000000000ULL);
            make_x80(tc.op_b, 0x0000, 0x0000000000000000ULL);
            cv_push(cv, &tc);
        }
        /* FINIT clean reset (masked CWs — must reset cleanly without faulting) */
        for (int ci = 0; ci < 6; ci++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_SEQ_FINIT_CLEAN;
            tc.cw = REP_CWS[ci];
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x3FFF, 0x8000000000000000ULL);
            make_x80(tc.op_b, 0x0000, 0x0000000000000000ULL);
            cv_push(cv, &tc);
        }
        /* FWAIT with unmasked CW but NO pending exception (1.0 + 2.0 = 3.0 -> faulted=0) */
        for (size_t i = 0; i < 4; i++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_SEQ_FWAIT_NO_PENDING;
            tc.cw = unmask_env_cws[i];
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x3FFF, 0x8000000000000000ULL);
            make_x80(tc.op_b, 0x4000, 0x8000000000000000ULL);
            cv_push(cv, &tc);
        }
        /* Guarded FWAIT & FINIT with pending unmasked exceptions across all 6 exception classes */
        typedef struct TrapCase {
            uint16_t extra;
            uint16_t cw;
            EdgeX80  a;
            EdgeX80  b;
        } TrapCase;
        static const TrapCase trap_cases[] = {
            /* IE: 0/0 with IE unmasked */
            { 0, 0x037E, { 0x0000, 0x0000000000000000ULL }, { 0x0000, 0x0000000000000000ULL } },
            /* IE: sqrt(-1) with IE unmasked */
            { 3, 0x037E, { 0xBFFF, 0x8000000000000000ULL }, { 0x3FFF, 0x8000000000000000ULL } },
            /* DE: denormal + 1.0 with DE unmasked */
            { 2, 0x037D, { 0x0000, 0x0000000000000001ULL }, { 0x3FFF, 0x8000000000000000ULL } },
            /* ZE: 1.0 / 0.0 with ZE unmasked */
            { 0, 0x037B, { 0x3FFF, 0x8000000000000000ULL }, { 0x0000, 0x0000000000000000ULL } },
            /* OE: max_normal * 2.0 with OE unmasked */
            { 1, 0x0377, { 0x7FFE, 0xFFFFFFFFFFFFFFFFULL }, { 0x4000, 0x8000000000000000ULL } },
            /* UE (exact subnormal tininess): min_normal * 0.5 with UE unmasked */
            { 1, 0x036F, { 0x0001, 0x8000000000000000ULL }, { 0x3FFE, 0x8000000000000000ULL } },
            /* UE (inexact underflow): min_normal * min_normal with UE unmasked */
            { 1, 0x036F, { 0x0001, 0x8000000000000000ULL }, { 0x0001, 0x8000000000000000ULL } },
            /* PE: 1.0 / 3.0 with PE unmasked */
            { 0, 0x035F, { 0x3FFF, 0x8000000000000000ULL }, { 0x4000, 0xC000000000000000ULL } },
            /* All unmasked: 1.0 / 0.0 */
            { 0, 0x0340, { 0x3FFF, 0x8000000000000000ULL }, { 0x0000, 0x0000000000000000ULL } },
        };
        for (size_t i = 0; i < sizeof(trap_cases) / sizeof(trap_cases[0]); i++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_SEQ_FWAIT_PENDING_TRAP;
            tc.cw = trap_cases[i].cw;
            tc.extra = trap_cases[i].extra;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, trap_cases[i].a.se, trap_cases[i].a.sig);
            make_x80(tc.op_b, trap_cases[i].b.se, trap_cases[i].b.sig);
            cv_push(cv, &tc);

            tc.op_id = OP_SEQ_FINIT_PENDING_TRAP;
            cv_push(cv, &tc);
        }
    }

    /* 16. Transcendental & Remainder Boundary Expansion */
    {
        /* FPREM / FPREM1 exact quotient-bit patterns q = 0..7 (all C0/C3/C1 combinations) + signed zero */
        static const uint64_t q_sigs[8] = {
            0x8000000000000000ULL, /* 1.0 */
            0xA000000000000000ULL, /* 2.5 */
            0x9000000000000000ULL, /* 4.5 */
            0xD000000000000000ULL, /* 6.5 */
            0x8800000000000000ULL, /* 8.5 */
            0xA800000000000000ULL, /* 10.5 */
            0xC800000000000000ULL, /* 12.5 */
            0xE800000000000000ULL, /* 14.5 */
        };
        static const uint16_t q_exps[8] = {
            0x3FFF, 0x4000, 0x4001, 0x4001, 0x4002, 0x4002, 0x4002, 0x4002
        };
        for (int op = OP_FPREM; op <= OP_FPREM1; op++) {
            for (int q = 0; q < 8; q++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = (uint16_t)op;
                tc.cw = 0x037F;
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, q_exps[q], q_sigs[q]);
                make_x80(tc.op_b, 0x4000, 0x8000000000000000ULL); /* divisor 2.0 */
                cv_push(cv, &tc);
            }
            /* Negative exact multiple -> signed zero remainder (-0.0) */
            memset(&tc, 0, sizeof(tc));
            tc.op_id = (uint16_t)op;
            tc.cw = 0x037F;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0xC001, 0x8000000000000000ULL); /* -4.0 */
            make_x80(tc.op_b, 0x4000, 0x8000000000000000ULL); /*  2.0 */
            cv_push(cv, &tc);
        }
        /* FYL2XP1 near +/- (1 - sqrt(2)/2) ~= +/- 0.2928932188134524756 */
        static const EdgeX80 yl2xp1_bounds[] = {
            { 0x3FFD, 0x95F619980C4336F7ULL }, /* +(1 - sqrt(2)/2) */
            { 0xBFFD, 0x95F619980C4336F7ULL }, /* -(1 - sqrt(2)/2) */
            { 0x3FC0, 0x8000000000000000ULL }, /* 2^-63 (tiny positive) */
            { 0xBFC0, 0x8000000000000000ULL }, /* -2^-63 (tiny negative) */
        };
        for (size_t i = 0; i < 4; i++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_FYL2XP1;
            tc.cw = 0x037F;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, yl2xp1_bounds[i].se, yl2xp1_bounds[i].sig);
            make_x80(tc.op_b, 0x4000, 0xC90FDAA22168C235ULL); /* y = pi */
            cv_push(cv, &tc);
        }
        /* FSCALE extreme exponents, fractional truncation toward zero, overflow/underflow */
        static const EdgeX80 scale_exp[] = {
            { 0x4000, 0xB000000000000000ULL }, /* +2.75 -> truncates to +2 */
            { 0xC000, 0xB000000000000000ULL }, /* -2.75 -> truncates to -2 */
            { 0x400D, 0x8000000000000000ULL }, /* +16384 -> overflow */
            { 0xC00D, 0x8000000000000000ULL }, /* -16384 -> underflow */
            { 0x400F, 0x8000000000000000ULL }, /* +65536 */
            { 0xC00F, 0x8000000000000000ULL }, /* -65536 */
        };
        for (size_t i = 0; i < sizeof(scale_exp) / sizeof(scale_exp[0]); i++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_FSCALE;
            tc.cw = 0x037F;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x3FFF, 0xC000000000000000ULL); /* 1.5 */
            make_x80(tc.op_b, scale_exp[i].se, scale_exp[i].sig);
            cv_push(cv, &tc);
        }
    }
}

/*
 * Regression suite: host x87 control-word persistence across guest #MF /
 * non-local cpu_loop_exit() -> siglongjmp() (Windows x64 UCRT longjmp restores
 * _JUMP_BUFFER.FpCsr, e.g. 0x027F, without exiting cpu_exec()).
 *
 * Appended after generate_random_cases() so all pre-existing directed and
 * random case IDs (including the original failing case_id=6803) remain
 * unchanged while still executing in every tier (--tier fast, ci, nightly).
 */
static void generate_mf_cw_regression_cases(CaseVec *cv)
{
    X87TestCase tc;
    const uint16_t probe_se  = 0xC055u; /* exact case_id=6803 operand A */
    const uint64_t probe_sig = 0x8F4DED61287C0508ULL;
    const uint16_t neg0_se   = 0x8000u; /* exact case_id=6803 operand B (-0.0) */
    const uint64_t neg0_sig  = 0x0000000000000000ULL;

    /* Helper macros local to this regression builder */
#define PUSH_OP(op, cw_val, ase, asig, bse, bsig, ext) do {         memset(&tc, 0, sizeof(tc));         tc.op_id = (op);         tc.cw = (cw_val);         tc.extra = (ext);         tc.flags = X87_CASE_DIRECTED;         make_x80(tc.op_a, (ase), (asig));         make_x80(tc.op_b, (bse), (bsig));         cv_push(cv, &tc);     } while (0)

    /* A. Exact case_id=6803 failure sequence:
     *    prime CW=0x007F (24-bit) -> single #MF trap via FWAIT ->
     *    resume at CW=0x007F with fadd/fmul/fdiv/fsqrt host fast-path ops. */
    PUSH_OP(OP_FADD_ST0_ST1, 0x007Fu, 0x3FFFu, 0xC000000000000000ULL,
            0x3FFDu, 0x8000000000000000ULL, 0);
    PUSH_OP(OP_SEQ_FWAIT_PENDING_TRAP, 0x037Bu, 0x3FFFu, 0x8000000000000000ULL,
            0x0000u, 0x0000000000000000ULL, 0);
    PUSH_OP(OP_FADD_ST0_ST1, 0x007Fu, probe_se, probe_sig, neg0_se, neg0_sig, 0);
    PUSH_OP(OP_FMUL_ST0_ST1, 0x007Fu, probe_se, probe_sig,
            0x3FFFu, 0x8000000000000000ULL, 0);
    PUSH_OP(OP_FDIV_ST0_ST1, 0x007Fu, probe_se, probe_sig,
            0x3FFFu, 0x8000000000000000ULL, 0);
    PUSH_OP(OP_FSQRT, 0x007Fu, 0x4055u, probe_sig, 0x0000u, 0x0000000000000000ULL, 0);

    /* B. Repeated #MF exits (FWAIT + FINIT traps back-to-back) -> same CW=0x007F */
    PUSH_OP(OP_FMUL_ST0_ST1, 0x007Fu, 0x3FFFu, 0xC000000000000000ULL,
            0x4000u, 0xA000000000000000ULL, 0);
    PUSH_OP(OP_SEQ_FWAIT_PENDING_TRAP, 0x037Bu, 0x3FFFu, 0x8000000000000000ULL,
            0x0000u, 0x0000000000000000ULL, 0);
    PUSH_OP(OP_SEQ_FINIT_PENDING_TRAP, 0x037Eu, 0x0000u, 0x0000000000000000ULL,
            0x0000u, 0x0000000000000000ULL, 0);
    PUSH_OP(OP_FADD_ST0_ST1, 0x007Fu, probe_se, probe_sig, neg0_se, neg0_sig, 0);

    /* C. Precision-control persistence & transitions across #MF:
     *    C1: 0x037F (64-bit) -> #MF -> 0x037F (catches Win64 0x027F 53-bit restore!)
     *    C2: 0x007F (24-bit) -> #MF -> 0x027F (53-bit)
     *    C3: 0x027F (53-bit) -> #MF -> 0x037F (64-bit)
     *    C4: 0x037F (64-bit) -> #MF -> 0x007F (24-bit) */
    PUSH_OP(OP_FADD_ST0_ST1, 0x037Fu, 0x3FFFu, 0xC000000000000000ULL,
            0x3FFDu, 0x8000000000000000ULL, 0);
    PUSH_OP(OP_SEQ_FWAIT_PENDING_TRAP, 0x037Bu, 0x3FFFu, 0x8000000000000000ULL,
            0x0000u, 0x0000000000000000ULL, 0);
    PUSH_OP(OP_FADD_ST0_ST1, 0x037Fu, probe_se, probe_sig, neg0_se, neg0_sig, 0);
    PUSH_OP(OP_FDIV_ST0_ST1, 0x037Fu, 0x3FFFu, 0x8000000000000000ULL,
            0x4000u, 0xC000000000000000ULL, 0); /* 1.0 / 3.0 */

    PUSH_OP(OP_FADD_ST0_ST1, 0x007Fu, 0x3FFFu, 0xC000000000000000ULL,
            0x3FFDu, 0x8000000000000000ULL, 0);
    PUSH_OP(OP_SEQ_FWAIT_PENDING_TRAP, 0x037Bu, 0x3FFFu, 0x8000000000000000ULL,
            0x0000u, 0x0000000000000000ULL, 0);
    PUSH_OP(OP_FADD_ST0_ST1, 0x027Fu, probe_se, probe_sig, neg0_se, neg0_sig, 0);

    PUSH_OP(OP_FADD_ST0_ST1, 0x027Fu, 0x3FFFu, 0xC000000000000000ULL,
            0x3FFDu, 0x8000000000000000ULL, 0);
    PUSH_OP(OP_SEQ_FINIT_PENDING_TRAP, 0x037Bu, 0x3FFFu, 0x8000000000000000ULL,
            0x0000u, 0x0000000000000000ULL, 0);
    PUSH_OP(OP_FADD_ST0_ST1, 0x037Fu, probe_se, probe_sig, neg0_se, neg0_sig, 0);

    PUSH_OP(OP_FADD_ST0_ST1, 0x037Fu, 0x3FFFu, 0xC000000000000000ULL,
            0x3FFDu, 0x8000000000000000ULL, 0);
    PUSH_OP(OP_SEQ_FWAIT_PENDING_TRAP, 0x037Bu, 0x3FFFu, 0x8000000000000000ULL,
            0x0000u, 0x0000000000000000ULL, 0);
    PUSH_OP(OP_FADD_ST0_ST1, 0x007Fu, probe_se, probe_sig, neg0_se, neg0_sig, 0);

    /* D. Rounding-control persistence across #MF (floor/ceil/trunc at 24-bit & 64-bit) */
    PUSH_OP(OP_FADD_ST0_ST1, 0x047Fu, 0x3FFFu, 0xC000000000000000ULL,
            0x3FFDu, 0x8000000000000000ULL, 0);
    PUSH_OP(OP_SEQ_FWAIT_PENDING_TRAP, 0x037Bu, 0x3FFFu, 0x8000000000000000ULL,
            0x0000u, 0x0000000000000000ULL, 0);
    PUSH_OP(OP_FADD_ST0_ST1, 0x047Fu, probe_se, probe_sig, neg0_se, neg0_sig, 0);

    PUSH_OP(OP_FADD_ST0_ST1, 0x087Fu, 0x3FFFu, 0xC000000000000000ULL,
            0x3FFDu, 0x8000000000000000ULL, 0);
    PUSH_OP(OP_SEQ_FWAIT_PENDING_TRAP, 0x037Bu, 0x3FFFu, 0x8000000000000000ULL,
            0x0000u, 0x0000000000000000ULL, 0);
    /* Positive operand so CEIL rounds up to 8F4DEE (distinct from RN 8F4DED and 53-bit) */
    PUSH_OP(OP_FADD_ST0_ST1, 0x087Fu, 0x4055u, probe_sig, 0x0000u, 0x0000000000000000ULL, 0);

    PUSH_OP(OP_FADD_ST0_ST1, 0x0C7Fu, 0x3FFFu, 0xC000000000000000ULL,
            0x3FFDu, 0x8000000000000000ULL, 0);
    PUSH_OP(OP_SEQ_FWAIT_PENDING_TRAP, 0x037Bu, 0x3FFFu, 0x8000000000000000ULL,
            0x0000u, 0x0000000000000000ULL, 0);
    /* Tail > 0.5 ULP so TRUNC keeps 8F4DED (distinct from RN 8F4DEE and 53-bit) */
    PUSH_OP(OP_FADD_ST0_ST1, 0x0C7Fu, probe_se, 0x8F4DED91287C0508ULL, neg0_se, neg0_sig, 0);

    PUSH_OP(OP_FDIV_ST0_ST1, 0x077Fu, 0x3FFFu, 0x8000000000000000ULL,
            0x4000u, 0xC000000000000000ULL, 0);
    PUSH_OP(OP_SEQ_FWAIT_PENDING_TRAP, 0x037Bu, 0x3FFFu, 0x8000000000000000ULL,
            0x0000u, 0x0000000000000000ULL, 0);
    PUSH_OP(OP_FDIV_ST0_ST1, 0x077Fu, 0x3FFFu, 0x8000000000000000ULL,
            0x4000u, 0xC000000000000000ULL, 0);

    PUSH_OP(OP_FDIV_ST0_ST1, 0x0B7Fu, 0xBFFFu, 0x8000000000000000ULL,
            0x4000u, 0xC000000000000000ULL, 0);
    PUSH_OP(OP_SEQ_FWAIT_PENDING_TRAP, 0x037Bu, 0x3FFFu, 0x8000000000000000ULL,
            0x0000u, 0x0000000000000000ULL, 0);
    PUSH_OP(OP_FDIV_ST0_ST1, 0x0B7Fu, 0xBFFFu, 0x8000000000000000ULL,
            0x4000u, 0xC000000000000000ULL, 0);

    /* E. No-exception control sequence: unmasked CW with exact op (no #MF) */
    PUSH_OP(OP_FADD_ST0_ST1, 0x007Fu, 0x3FFFu, 0xC000000000000000ULL,
            0x3FFDu, 0x8000000000000000ULL, 0);
    PUSH_OP(OP_SEQ_FWAIT_NO_PENDING, 0x037Bu, 0x3FFFu, 0x8000000000000000ULL,
            0x3FFFu, 0x8000000000000000ULL, 0);
    PUSH_OP(OP_FADD_ST0_ST1, 0x007Fu, probe_se, probe_sig, neg0_se, neg0_sig, 0);

#undef PUSH_OP
}

/*
 * Directed edge coverage migrated during the PR #18 audit of the retired
 * legacy 46-op differential test (xp/bench/x87cmp.sh / x87diff_ops.asm):
 *
 *  A. Non-empty-stack load verification (X87_CASE_NONEMPTY_STACK) for
 *     FLD m64, FLD m32, FILD m32, FLD1, FLDZ across all 12 CW modes,
 *     verifying TOP=6->5, ST0 exact load, and ST1 preservation.
 *  B. Directed edge cases across all 12 CW modes for the 8 reg-reg ops
 *     that previously had 0 directed cases (fadd/fsub/fsubr/fmul/fdiv/fdivr
 *     st1,st0 and fsubr/fdivr st0,st1).
 *  C. Directed edge cases across all 12 CW modes for all 12 memory arithmetic
 *     ops (m64/m32) that previously had 0 directed cases, including zero,
 *     subnormal, max/min finite, rounding boundaries, Inf, QNaN, and SNaN.
 *  D. Directed edge cases for FCOM m64/m32 (previously 0 directed cases).
 *  E. Directed edge cases for FIADD m32 across all 12 CW modes (previously 0).
 *
 * Appended after generate_mf_cw_regression_cases() so all pre-existing
 * directed, random, and regression case IDs remain unchanged.
 */
static void generate_migrated_legacy_cases(CaseVec *cv)
{
    X87TestCase tc;
    const uint16_t pi_se  = 0x4000u;
    const uint64_t pi_sig = 0xC90FDAA22168C235ULL; /* +pi */
    const uint16_t n25_se = 0xC000u;
    const uint64_t n25_sig = 0xA000000000000000ULL; /* -2.5 */

    /* A. Non-empty-stack loads (TOP=6 -> TOP=5, verify ST0 and preserved ST1) */
    {
        static const uint64_t m64_vals[4] = {
            0x3FF0000040000001ULL, /* 1.0 + 2^-30 + 2^-52 (exact load, >24b mantissa) */
            0x8000000000000000ULL, /* -0.0 */
            0x0000000000000001ULL, /* smallest float64 subnormal */
            0x7FF8000012345678ULL  /* +QNaN with payload */
        };
        for (size_t i = 0; i < 4; i++) {
            for (int ci = 0; ci < 12; ci++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_FLD_M64;
                tc.cw = ALL_12_CW[ci];
                tc.flags = X87_CASE_DIRECTED | X87_CASE_NONEMPTY_STACK;
                make_x80(tc.op_a, pi_se, pi_sig);
                make_x80(tc.op_b, n25_se, n25_sig);
                tc.mem64 = m64_vals[i];
                cv_push(cv, &tc);
            }
        }
        static const uint32_t m32_vals[4] = {
            0x3FC00001u, /* 1.5f + 1 ULP */
            0x80000000u, /* -0.0f */
            0x00000001u, /* smallest float32 subnormal */
            0x7FC01234u  /* +QNaN with payload */
        };
        for (size_t i = 0; i < 4; i++) {
            for (int ci = 0; ci < 12; ci++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_FLD_M32;
                tc.cw = ALL_12_CW[ci];
                tc.flags = X87_CASE_DIRECTED | X87_CASE_NONEMPTY_STACK;
                make_x80(tc.op_a, pi_se, pi_sig);
                make_x80(tc.op_b, n25_se, n25_sig);
                tc.mem32 = m32_vals[i];
                cv_push(cv, &tc);
            }
        }
        static const uint32_t i32_vals[4] = {
            0x00000000u, /* 0 */
            0xFFFFFFFFu, /* -1 */
            0x80000000u, /* INT32_MIN */
            0x7FFFFFFFu  /* INT32_MAX */
        };
        for (size_t i = 0; i < 4; i++) {
            for (int ci = 0; ci < 12; ci++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_FILD_M32;
                tc.cw = ALL_12_CW[ci];
                tc.flags = X87_CASE_DIRECTED | X87_CASE_NONEMPTY_STACK;
                make_x80(tc.op_a, pi_se, pi_sig);
                make_x80(tc.op_b, n25_se, n25_sig);
                tc.mem32 = i32_vals[i];
                cv_push(cv, &tc);
            }
        }
        for (uint16_t ex = 0; ex < 2; ex++) { /* 0=fld1, 1=fldz */
            for (int ci = 0; ci < 12; ci++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_FLD_CONST;
                tc.cw = ALL_12_CW[ci];
                tc.flags = X87_CASE_DIRECTED | X87_CASE_NONEMPTY_STACK;
                tc.extra = ex;
                make_x80(tc.op_a, pi_se, pi_sig);
                make_x80(tc.op_b, n25_se, n25_sig);
                cv_push(cv, &tc);
            }
        }
    }

    /* B. Directed edge cases for the 8 previously Dir=0 reg-reg ops */
    {
        static const uint16_t rr_ops[8] = {
            OP_FADD_ST1_ST0, OP_FSUB_ST1_ST0,
            OP_FSUBR_ST0_ST1, OP_FSUBR_ST1_ST0,
            OP_FMUL_ST1_ST0, OP_FDIV_ST1_ST0,
            OP_FDIVR_ST0_ST1, OP_FDIVR_ST1_ST0
        };
        static const struct {
            EdgeX80 a;
            EdgeX80 b;
        } rr_pairs[8] = {
            /* 0: rounding tie across 24/53/64-bit precision */
            { { 0x3FFF, 0x8000008000000401ULL }, { 0x3FF9, 0xC000000000000001ULL } },
            /* 1: exact cancellation / signed zero */
            { { 0xBFFFu, 0xC000000000000000ULL }, { 0x3FFFu, 0xC000000000000000ULL } },
            /* 2: overflow boundary */
            { { 0x7FFEu, 0xFFFFFFFFFFFFFFFFULL }, { 0x4001u, 0xC000000000000000ULL } },
            /* 3: underflow / tiny normal */
            { { 0x0001u, 0x8000000000000001ULL }, { 0x3FFDu, 0xC000000000000000ULL } },
            /* 4: zero operand (div-by-zero / 0*x / x+0) */
            { { 0x3FFFu, 0xC000000000000000ULL }, { 0x8000u, 0x0000000000000000ULL } },
            /* 5: +/- Inf interaction */
            { { 0x7FFFu, 0x8000000000000000ULL }, { 0xC000u, 0xC000000000000000ULL } },
            /* 6: QNaN + SNaN propagation */
            { { 0x7FFFu, 0xC000123456789ABCULL }, { 0xFFFFu, 0x8000000000000001ULL } },
            /* 7: denormal operand */
            { { 0x0000u, 0x0000000000000001ULL }, { 0x3FFFu, 0x8000000000000000ULL } }
        };
        for (size_t oi = 0; oi < 8; oi++) {
            for (size_t pi = 0; pi < 8; pi++) {
                for (int ci = 0; ci < 12; ci++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = rr_ops[oi];
                    tc.cw = ALL_12_CW[ci];
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, rr_pairs[pi].a.se, rr_pairs[pi].a.sig);
                    make_x80(tc.op_b, rr_pairs[pi].b.se, rr_pairs[pi].b.sig);
                    cv_push(cv, &tc);
                }
            }
        }
    }

    /* C. Directed edge cases for the 12 previously Dir=0 m64/m32 memory arithmetic ops */
    {
        static const uint16_t m64_ops[6] = {
            OP_FADD_M64, OP_FSUB_M64, OP_FSUBR_M64,
            OP_FMUL_M64, OP_FDIV_M64, OP_FDIVR_M64
        };
        static const struct {
            EdgeX80 a;
            uint64_t m64;
        } m64_cases[8] = {
            /* 0: normal rounding boundary (>24b mantissa in m64) */
            { { 0x3FFFu, 0x8000008000000401ULL }, 0x3FF0000040000001ULL },
            /* 1: -0.0 in m64 */
            { { 0x3FFFu, 0xC000000000000000ULL }, 0x8000000000000000ULL },
            /* 2: smallest float64 subnormal */
            { { 0x3FFFu, 0x8000000000000000ULL }, 0x0000000000000001ULL },
            /* 3: max finite float64 (overflow trigger on mul/add) */
            { { 0x7FFEu, 0xFFFFFFFFFFFFFFFFULL }, 0x7FEFFFFFFFFFFFFFULL },
            /* 4: min normal float64 (underflow trigger on mul/div) */
            { { 0x0001u, 0x8000000000000001ULL }, 0x0010000000000000ULL },
            /* 5: -Inf in m64 */
            { { 0x4000u, 0xC000000000000000ULL }, 0xFFF0000000000000ULL },
            /* 6: +QNaN in m64 */
            { { 0x3FFFu, 0x8000000000000000ULL }, 0x7FF8000012345678ULL },
            /* 7: -SNaN in m64 */
            { { 0x3FFFu, 0x8000000000000000ULL }, 0xFFF0000000000001ULL }
        };
        for (size_t oi = 0; oi < 6; oi++) {
            for (size_t pi = 0; pi < 8; pi++) {
                for (int ci = 0; ci < 12; ci++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = m64_ops[oi];
                    tc.cw = ALL_12_CW[ci];
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, m64_cases[pi].a.se, m64_cases[pi].a.sig);
                    make_x80(tc.op_b, n25_se, n25_sig);
                    tc.mem64 = m64_cases[pi].m64;
                    cv_push(cv, &tc);
                }
            }
        }

        static const uint16_t m32_ops[6] = {
            OP_FADD_M32, OP_FSUB_M32, OP_FSUBR_M32,
            OP_FMUL_M32, OP_FDIV_M32, OP_FDIVR_M32
        };
        static const struct {
            EdgeX80 a;
            uint32_t m32;
        } m32_cases[8] = {
            /* 0: normal rounding boundary */
            { { 0x3FFFu, 0x8000008000000401ULL }, 0x3FC00001u },
            /* 1: -0.0f in m32 */
            { { 0x3FFFu, 0xC000000000000000ULL }, 0x80000000u },
            /* 2: smallest float32 subnormal */
            { { 0x3FFFu, 0x8000000000000000ULL }, 0x00000001u },
            /* 3: max finite float32 */
            { { 0x7FFEu, 0xFFFFFFFFFFFFFFFFULL }, 0x7F7FFFFFu },
            /* 4: min normal float32 */
            { { 0x0001u, 0x8000000000000001ULL }, 0x00800000u },
            /* 5: -Inf in m32 */
            { { 0x4000u, 0xC000000000000000ULL }, 0xFF800000u },
            /* 6: +QNaN in m32 */
            { { 0x3FFFu, 0x8000000000000000ULL }, 0x7FC01234u },
            /* 7: -SNaN in m32 */
            { { 0x3FFFu, 0x8000000000000000ULL }, 0xFF800001u }
        };
        for (size_t oi = 0; oi < 6; oi++) {
            for (size_t pi = 0; pi < 8; pi++) {
                for (int ci = 0; ci < 12; ci++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = m32_ops[oi];
                    tc.cw = ALL_12_CW[ci];
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, m32_cases[pi].a.se, m32_cases[pi].a.sig);
                    make_x80(tc.op_b, n25_se, n25_sig);
                    tc.mem32 = m32_cases[pi].m32;
                    cv_push(cv, &tc);
                }
            }
        }
    }

    /* D. Directed edge cases for FCOM m64 and FCOM m32 (previously Dir=0) */
    {
        static const struct {
            EdgeX80 a;
            uint64_t m64;
        } fcom64_cases[8] = {
            { { 0x3FFFu, 0x8000000000000000ULL }, 0x4000000000000000ULL }, /* 1.0 < 2.0 */
            { { 0x4000u, 0xC000000000000000ULL }, 0x3FF0000000000000ULL }, /* 3.0 > 1.0 */
            { { 0x3FFFu, 0xC000000000000000ULL }, 0x3FF8000000000000ULL }, /* 1.5 == 1.5 */
            { { 0x0000u, 0x0000000000000000ULL }, 0x8000000000000000ULL }, /* +0.0 == -0.0 */
            { { 0x0000u, 0x0000000000000000ULL }, 0x0000000000000001ULL }, /* 0.0 < subnorm */
            { { 0x7FFFu, 0x8000000000000000ULL }, 0xFFF0000000000000ULL }, /* +Inf > -Inf */
            { { 0x3FFFu, 0x8000000000000000ULL }, 0x7FF8000000000001ULL }, /* QNaN unordered */
            { { 0x3FFFu, 0x8000000000000000ULL }, 0x7FF0000000000001ULL }  /* SNaN unordered */
        };
        for (size_t i = 0; i < 8; i++) {
            for (int ci = 0; ci < 6; ci++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_FCOM_M64;
                tc.cw = REP_CWS[ci];
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, fcom64_cases[i].a.se, fcom64_cases[i].a.sig);
                make_x80(tc.op_b, n25_se, n25_sig);
                tc.mem64 = fcom64_cases[i].m64;
                cv_push(cv, &tc);
            }
        }
        static const struct {
            EdgeX80 a;
            uint32_t m32;
        } fcom32_cases[8] = {
            { { 0x3FFFu, 0x8000000000000000ULL }, 0x40000000u }, /* 1.0 < 2.0f */
            { { 0x4000u, 0xC000000000000000ULL }, 0x3F800000u }, /* 3.0 > 1.0f */
            { { 0x3FFFu, 0xC000000000000000ULL }, 0x3FC00000u }, /* 1.5 == 1.5f */
            { { 0x0000u, 0x0000000000000000ULL }, 0x80000000u }, /* +0.0 == -0.0f */
            { { 0x0000u, 0x0000000000000000ULL }, 0x00000001u }, /* 0.0 < subnorm */
            { { 0x7FFFu, 0x8000000000000000ULL }, 0xFF800000u }, /* +Inf > -Inf */
            { { 0x3FFFu, 0x8000000000000000ULL }, 0x7FC00001u }, /* QNaN unordered */
            { { 0x3FFFu, 0x8000000000000000ULL }, 0x7F800001u }  /* SNaN unordered */
        };
        for (size_t i = 0; i < 8; i++) {
            for (int ci = 0; ci < 6; ci++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_FCOM_M32;
                tc.cw = REP_CWS[ci];
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, fcom32_cases[i].a.se, fcom32_cases[i].a.sig);
                make_x80(tc.op_b, n25_se, n25_sig);
                tc.mem32 = fcom32_cases[i].m32;
                cv_push(cv, &tc);
            }
        }
    }

    /* E. Directed edge cases for FIADD m32 across all 12 CW modes (previously Dir=0) */
    {
        static const struct {
            EdgeX80 a;
            uint32_t i32;
        } fiadd_cases[6] = {
            { { 0x8000u, 0x0000000000000000ULL }, 0x00000000u }, /* -0.0 + 0 (RC=RD -> -0.0!) */
            { { 0x3FFFu, 0x8000008000000401ULL }, 0x00000001u }, /* rounding tie + 1 */
            { { 0x3FFFu, 0x8000000000000000ULL }, 0xFFFFFFFFu }, /* 1.0 + (-1) -> +0.0/-0.0 */
            { { 0x3FFFu, 0x8000000000000000ULL }, 0x7FFFFFFFu }, /* 1.0 + INT32_MAX (24b rounding) */
            { { 0xBFFFu, 0x8000000000000000ULL }, 0x80000000u }, /* -1.0 + INT32_MIN */
            { { 0x7FFFu, 0xC000123456789ABCULL }, 0x0000002Au }  /* QNaN + 42 */
        };
        for (size_t i = 0; i < 6; i++) {
            for (int ci = 0; ci < 12; ci++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_FIADD_M32;
                tc.cw = ALL_12_CW[ci];
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, fiadd_cases[i].a.se, fiadd_cases[i].a.sig);
                make_x80(tc.op_b, n25_se, n25_sig);
                tc.mem32 = fiadd_cases[i].i32;
                cv_push(cv, &tc);
            }
        }
    }
}


/*
 * PR #21 directed edge-case matrix expansion (Section 2.A):
 *   1. Representability +/-1 ULP & halfway rounding-tie boundaries across all
 *      4 RC x 3 PC modes for arithmetic and narrowing stores (m32/m64).
 *   2. Signed integer conversion boundaries (FIST/FISTP m16/m32/m64) immediately
 *      below, at, halfway, and above INT16/INT32/INT64 limits across all 4 RCs.
 *   3. Pop-variant arithmetic (FADDP/FSUBP/FSUBRP/FMULP/FDIVP/FDIVRP) across
 *      all 12 CW modes with boundary, signed-zero, Inf, NaN, and denormal edges.
 *
 * Appended after generate_migrated_legacy_cases() so all pre-existing PR #15-18
 * case IDs remain bit-for-bit identical.
 */
static void generate_pr21_edge_cases(CaseVec *cv)
{
    X87TestCase tc;

    /* 1. Representability +/-1 ULP & halfway-tie boundaries across ALL_12_CW */
    {
        static const struct {
            EdgeX80 a;
            EdgeX80 b;
        } ulp_pairs[] = {
            /* 24-bit halfway -1 ULP, exact halfway, +1 ULP (even & odd LSB) */
            { { 0x3FFFu, 0x8000000000000000ULL }, { 0x3FE7u, 0x7FFFFFFFFFFFFFFFULL } },
            { { 0x3FFFu, 0x8000000000000000ULL }, { 0x3FE7u, 0x8000000000000000ULL } },
            { { 0x3FFFu, 0x8000000000000000ULL }, { 0x3FE7u, 0x8000000000000001ULL } },
            { { 0x3FFFu, 0x8000010000000000ULL }, { 0x3FE7u, 0x8000000000000000ULL } },
            /* 53-bit halfway -1 ULP, exact halfway, +1 ULP (even & odd LSB) */
            { { 0x3FFFu, 0x8000000000000000ULL }, { 0x3FCAu, 0x7FFFFFFFFFFFFFFFULL } },
            { { 0x3FFFu, 0x8000000000000000ULL }, { 0x3FCAu, 0x8000000000000000ULL } },
            { { 0x3FFFu, 0x8000000000000000ULL }, { 0x3FCAu, 0x8000000000000001ULL } },
            { { 0x3FFFu, 0x8000000000000800ULL }, { 0x3FCAu, 0x8000000000000000ULL } },
            /* 64-bit halfway & sticky bit boundaries */
            { { 0x3FFFu, 0x8000000000000000ULL }, { 0x3FBFu, 0x8000000000000000ULL } },
            { { 0x3FFFu, 0x8000000000000001ULL }, { 0x3FBFu, 0x8000000000000000ULL } },
            /* Subnormal / normal representability boundary (extended 80-bit) */
            { { 0x0000u, 0x7FFFFFFFFFFFFFFFULL }, { 0x0000u, 0x0000000000000001ULL } },
            { { 0x0001u, 0x8000000000000000ULL }, { 0x8000u, 0x0000000000000001ULL } },
        };
        static const uint16_t arith_ops[4] = {
            OP_FADD_ST0_ST1, OP_FSUB_ST0_ST1, OP_FMUL_ST0_ST1, OP_FDIV_ST0_ST1
        };
        for (size_t oi = 0; oi < 4; oi++) {
            for (size_t pi = 0; pi < sizeof(ulp_pairs) / sizeof(ulp_pairs[0]); pi++) {
                for (int ci = 0; ci < 12; ci++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = arith_ops[oi];
                    tc.cw = ALL_12_CW[ci];
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, ulp_pairs[pi].a.se, ulp_pairs[pi].a.sig);
                    make_x80(tc.op_b, ulp_pairs[pi].b.se, ulp_pairs[pi].b.sig);
                    cv_push(cv, &tc);
                }
            }
        }
        /* Narrowing store representability boundaries (m32 & m64) across 4 RCs */
        static const EdgeX80 store_edges[] = {
            /* float32 boundaries: max_sub, min_norm-0.5ulp, min_norm, max_fin, overflow */
            { 0x3F80u, 0xFFFFFE0000000000ULL },
            { 0x3F80u, 0xFFFFFF0000000000ULL },
            { 0x3F81u, 0x8000000000000000ULL },
            { 0x407Eu, 0xFFFFFF0000000000ULL },
            { 0x407Eu, 0xFFFFFF8000000000ULL },
            { 0xC07Eu, 0xFFFFFF8000000000ULL },
            /* float64 boundaries: max_sub, min_norm-0.5ulp, min_norm, max_fin, overflow */
            { 0x3C00u, 0xFFFFFFFFFFFFF000ULL },
            { 0x3C00u, 0xFFFFFFFFFFFFF800ULL },
            { 0x3C01u, 0x8000000000000000ULL },
            { 0x43FEu, 0xFFFFFFFFFFFFF800ULL },
            { 0x43FEu, 0xFFFFFFFFFFFFFC00ULL },
            { 0xC3FEu, 0xFFFFFFFFFFFFFC00ULL },
        };
        static const uint16_t rc4[4] = { 0x037Fu, 0x077Fu, 0x0B7Fu, 0x0F7Fu };
        static const uint16_t st_ops[4] = { OP_FST_M32, OP_FSTP_M32, OP_FST_M64, OP_FSTP_M64 };
        for (size_t oi = 0; oi < 4; oi++) {
            for (size_t ei = 0; ei < sizeof(store_edges) / sizeof(store_edges[0]); ei++) {
                for (int ci = 0; ci < 4; ci++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = st_ops[oi];
                    tc.cw = rc4[ci];
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, store_edges[ei].se, store_edges[ei].sig);
                    make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
                    cv_push(cv, &tc);
                }
            }
        }
    }

    /* 2. Integer conversion boundaries (FIST/FISTP m16/m32/m64) across 4 RCs */
    {
        static const EdgeX80 int_edges[] = {
            { 0x0000u, 0x0000000000000000ULL }, /* +0.0 */
            { 0x8000u, 0x0000000000000000ULL }, /* -0.0 */
            { 0x3FFEu, 0x8000000000000000ULL }, /* +0.5 (tie to even 0) */
            { 0xBFFEu, 0x8000000000000000ULL }, /* -0.5 (tie to even 0) */
            { 0x3FFFu, 0xC000000000000000ULL }, /* +1.5 (tie to even 2) */
            { 0xBFFFu, 0xC000000000000000ULL }, /* -1.5 (tie to even -2) */
            { 0x4000u, 0xA000000000000000ULL }, /* +2.5 (tie to even 2) */
            /* INT16 boundaries: +32767, +32767.5, +32768, -32768, -32768.5, -32769 */
            { 0x400Du, 0xFFFE000000000000ULL },
            { 0x400Du, 0xFFFF000000000000ULL },
            { 0x400Eu, 0x8000000000000000ULL },
            { 0xC00Eu, 0x8000000000000000ULL },
            { 0xC00Eu, 0x8000800000000000ULL },
            { 0xC00Eu, 0x8001000000000000ULL },
            /* INT32 boundaries: +2147483647, +2147483647.5, +2^31, -2^31, -2^31-0.5, -2^31-1 */
            { 0x401Du, 0xFFFFFFFE00000000ULL },
            { 0x401Du, 0xFFFFFFFF00000000ULL },
            { 0x401Eu, 0x8000000000000000ULL },
            { 0xC01Eu, 0x8000000000000000ULL },
            { 0xC01Eu, 0x8000000080000000ULL },
            { 0xC01Eu, 0x8000000100000000ULL },
            /* INT64 boundaries: +(2^63-1), +2^63, -2^63, -(2^63+2), +Inf, QNaN */
            { 0x403Du, 0xFFFFFFFFFFFFFFFFULL },
            { 0x403Eu, 0x8000000000000000ULL },
            { 0xC03Eu, 0x8000000000000000ULL },
            { 0xC03Eu, 0x8000000000000001ULL },
            { 0x7FFFu, 0x8000000000000000ULL },
            { 0x7FFFu, 0xC000123456789ABCULL },
        };
        static const uint16_t rc4[4] = { 0x037Fu, 0x077Fu, 0x0B7Fu, 0x0F7Fu };
        static const uint16_t int_ops[5] = {
            OP_FIST_M16, OP_FISTP_M16, OP_FIST_M32, OP_FISTP_M32, OP_FISTP_M64
        };
        for (size_t oi = 0; oi < 5; oi++) {
            for (size_t ei = 0; ei < sizeof(int_edges) / sizeof(int_edges[0]); ei++) {
                for (int ci = 0; ci < 4; ci++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = int_ops[oi];
                    tc.cw = rc4[ci];
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, int_edges[ei].se, int_edges[ei].sig);
                    make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
                    cv_push(cv, &tc);
                }
            }
        }
    }

    /* 3. Pop-variant arithmetic (FADDP/FSUBP/FSUBRP/FMULP/FDIVP/FDIVRP) across ALL_12_CW */
    {
        static const uint16_t pop_ops[6] = {
            OP_FADDP_ST1_ST0, OP_FSUBP_ST1_ST0, OP_FSUBRP_ST1_ST0,
            OP_FMULP_ST1_ST0, OP_FDIVP_ST1_ST0, OP_FDIVRP_ST1_ST0
        };
        static const struct {
            EdgeX80 a;
            EdgeX80 b;
        } pop_pairs[6] = {
            { { 0x3FFFu, 0x8000008000000401ULL }, { 0x3FF9u, 0xC000000000000001ULL } },
            { { 0xBFFFu, 0xC000000000000000ULL }, { 0x3FFFu, 0xC000000000000000ULL } },
            { { 0x7FFEu, 0xFFFFFFFFFFFFFFFFULL }, { 0x4001u, 0xC000000000000000ULL } },
            { { 0x0001u, 0x8000000000000001ULL }, { 0x3FFDu, 0xC000000000000000ULL } },
            { { 0x3FFFu, 0xC000000000000000ULL }, { 0x8000u, 0x0000000000000000ULL } },
            { { 0x7FFFu, 0xC000123456789ABCULL }, { 0xFFFFu, 0x8000000000000001ULL } },
        };
        for (size_t oi = 0; oi < 6; oi++) {
            for (size_t pi = 0; pi < 6; pi++) {
                for (int ci = 0; ci < 12; ci++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = pop_ops[oi];
                    tc.cw = ALL_12_CW[ci];
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, pop_pairs[pi].a.se, pop_pairs[pi].a.sig);
                    make_x80(tc.op_b, pop_pairs[pi].b.se, pop_pairs[pi].b.sig);
                    cv_push(cv, &tc);
                }
            }
        }
    }
}

/* Directed x87 stack underflow/overflow regression cases (masked & unmasked CW.IM=0)
 * appended after generate_pr21_edge_cases() so all pre-existing case IDs are preserved. */
static void generate_x87_stack_regression_cases(CaseVec *cv)
{
    X87TestCase tc;
    static const uint16_t stack_cws[] = { 0x037Fu, 0x027Fu, 0x007Fu, 0x037Eu, 0x007Eu };

    /* 1. OP_STACK_OVERFLOW masked & unmasked */
    for (size_t ci = 0; ci < sizeof(stack_cws) / sizeof(stack_cws[0]); ci++) {
        memset(&tc, 0, sizeof(tc));
        tc.op_id = OP_STACK_OVERFLOW;
        tc.cw = stack_cws[ci];
        tc.flags = X87_CASE_DIRECTED;
        make_x80(tc.op_a, 0x4000u, 0xC000000000000000ULL);
        cv_push(cv, &tc);
    }

    /* 2. OP_STACK_UNDERFLOW modes 0..3 masked & unmasked */
    for (uint16_t mode = 0; mode < 4; mode++) {
        for (size_t ci = 0; ci < sizeof(stack_cws) / sizeof(stack_cws[0]); ci++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_STACK_UNDERFLOW;
            tc.cw = stack_cws[ci];
            tc.extra = mode;
            tc.flags = X87_CASE_DIRECTED;
            cv_push(cv, &tc);
        }
    }

    /* 3. Empty-stack (X87_CASE_EMPTY_ST0) across all major x87 instruction families (masked & unmasked) */
    static const X87OpId empty_ops[] = {
        OP_FADD_ST0_ST1, OP_FADDP_ST1_ST0, OP_FADD_M64, OP_FADD_M32,
        OP_FSUB_ST0_ST1, OP_FSUBP_ST1_ST0, OP_FMUL_ST0_ST1, OP_FMULP_ST1_ST0,
        OP_FDIV_ST0_ST1, OP_FDIVP_ST1_ST0,
        OP_FCHS, OP_FABS, OP_FSQRT, OP_FRNDINT, OP_FSIN, OP_FCOS,
        OP_FPTAN, OP_FSINCOS, OP_FXTRACT, OP_F2XM1, OP_FYL2X, OP_FYL2XP1,
        OP_FPATAN, OP_FSCALE, OP_FPREM, OP_FPREM1,
        OP_FXCH_ST1, OP_FST_M32, OP_FSTP_M32, OP_FST_M64, OP_FSTP_M64,
        OP_FIST_M16, OP_FISTP_M16, OP_FIST_M32, OP_FISTP_M32, OP_FISTP_M64,
        OP_FBSTP,
        OP_FCOM_ST1, OP_FUCOM_ST1, OP_FTST, OP_FCOMI_ST1, OP_FUCOMI_ST1,
        OP_FCOMP_ST1, OP_FCOMPP, OP_FCOMP_M64, OP_FCOMP_M32,
        OP_FUCOMP_ST1, OP_FUCOMPP, OP_FCOMIP_ST1, OP_FUCOMIP_ST1,
        OP_FLD_ST1, OP_FLD_ST2, OP_FST_ST1, OP_FSTP_ST1, OP_FST_ST2, OP_FSTP_M80
    };
    for (size_t oi = 0; oi < sizeof(empty_ops) / sizeof(empty_ops[0]); oi++) {
        for (int um = 0; um < 2; um++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = empty_ops[oi];
            tc.cw = um ? 0x037Eu : 0x037Fu;
            tc.flags = X87_CASE_DIRECTED | X87_CASE_EMPTY_ST0;
            tc.mem64 = f64_bits(2.5);
            tc.mem32 = f32_bits(1.25f);
            tc.extra = (uint16_t)(oi & 1u);
            cv_push(cv, &tc);
        }
    }
}

/* Directed PR #24 x87 architectural regression cases (precision control, FPREM/FPREM1
 * quotient & partial steps, FBLD PC, FNSTENV masking, unmasked #I/#D/#Z/#O/#U state &
 * exact subnormal underflow, denormal #D & 2-NaN propagation, FSQRT(-1) C2=0).
 * Appended after generate_x87_stack_regression_cases() so all pre-existing case IDs stay intact. */
static void generate_pr24_arch_regression_cases(CaseVec *cv)
{
    X87TestCase tc;
    static const uint16_t pcs3[3] = { 0x007Fu, 0x027Fu, 0x037Fu };

    /* 1. FBLD precision-control invariance (PC=24, 53, 64) on 18-digit BCD values */
    {
        static const uint8_t bcd_vals[4][10] = {
            { 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x00 },
            { 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x80 },
            { 0x78, 0x56, 0x34, 0x12, 0x90, 0x78, 0x56, 0x34, 0x12, 0x00 },
            { 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x80 },
        };
        for (int bi = 0; bi < 4; bi++) {
            for (int ci = 0; ci < 3; ci++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_FBLD;
                tc.cw = pcs3[ci];
                tc.flags = X87_CASE_DIRECTED;
                memcpy(tc.bcd, bcd_vals[bi], 10);
                cv_push(cv, &tc);
            }
        }
    }

    /* 2. FRNDINT precision-control invariance + denormal/pseudo-denormal DE (masked & DM=0) */
    {
        static const EdgeX80 frnd_vals[] = {
            { 0x403Bu, 0x8000000000000001ULL }, /* 2^60 + 1 (low bit lost under PC=24/53) */
            { 0xC03Bu, 0x8000000000000003ULL }, /* -(2^60 + 3) */
            { 0x4036u, 0x8000000000000005ULL }, /* 2^55 + fractional */
            { 0x0000u, 0x0000000000000001ULL }, /* +min subnormal */
            { 0x8000u, 0x7FFFFFFFFFFFFFFFULL }, /* -max subnormal */
            { 0x0000u, 0x8000000000000001ULL }, /* +pseudo-denormal */
        };
        for (size_t vi = 0; vi < sizeof(frnd_vals) / sizeof(frnd_vals[0]); vi++) {
            for (int ci = 0; ci < 3; ci++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_FRNDINT;
                tc.cw = pcs3[ci];
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, frnd_vals[vi].se, frnd_vals[vi].sig);
                cv_push(cv, &tc);
            }
        }
        /* Unmasked DM=0 on denormal FRNDINT: preserve ST0, DE=1, PE=0 */
        memset(&tc, 0, sizeof(tc));
        tc.op_id = OP_FRNDINT;
        tc.cw = 0x037Du;
        tc.flags = X87_CASE_DIRECTED;
        make_x80(tc.op_a, 0x0000u, 0x0000000000000001ULL);
        cv_push(cv, &tc);
    }

    /* 3. FPREM & FPREM1: all 8 quotient bit patterns q mod 8 = 0..7, ties-to-even,
     *    signed operands, PC=24/53/64 invariance, partial C2=1, unmasked IM=0/DM=0/UM=0 */
    {
        static const struct { EdgeX80 a; EdgeX80 b; } rem_pairs[] = {
            /* q = 0..7 with divisor = 1.0 */
            { { 0x3FFEu, 0x8000000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* 0.5 % 1.0 (tie -> even q=0) */
            { { 0x3FFFu, 0xC000000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* 1.5 % 1.0 (tie -> even q=2) */
            { { 0x4000u, 0xA000000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* 2.5 % 1.0 (tie -> even q=2) */
            { { 0x4000u, 0xE000000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* 3.5 % 1.0 (tie -> even q=4) */
            { { 0x4001u, 0xA400000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* 5.125 % 1.0 (q=5) */
            { { 0x4001u, 0xC400000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* 6.125 % 1.0 (q=6) */
            { { 0x4001u, 0xE400000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* 7.125 % 1.0 (q=7) */
            { { 0x3FFEu, 0xC000000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* 0.75 % 1.0 (exp_diff=-1 -> q=1) */
            /* Negative dividend / negative divisor */
            { { 0xC001u, 0xB800000000000000ULL }, { 0x4000u, 0x8000000000000000ULL } }, /* -5.75 % 2.0 */
            { { 0x4001u, 0xB800000000000000ULL }, { 0xC000u, 0x8000000000000000ULL } }, /* 5.75 % -2.0 */
            { { 0xC001u, 0xB800000000000000ULL }, { 0xC000u, 0x8000000000000000ULL } }, /* -5.75 % -2.0 */
            /* 64-bit precision sensitivity (must NOT truncate under PC=24/53) */
            { { 0x4001u, 0xB000000000000001ULL }, { 0x3FFFu, 0x8000000000000003ULL } },
            /* Partial remainder (expdiff >= 64 -> C2=1) */
            { { 0x4080u, 0xA5A5A5A5A5A5A5A5ULL }, { 0x3FFFu, 0x8000000000000003ULL } },
        };
        for (int opi = 0; opi < 2; opi++) {
            uint16_t op = opi ? OP_FPREM1 : OP_FPREM;
            for (size_t pi = 0; pi < sizeof(rem_pairs) / sizeof(rem_pairs[0]); pi++) {
                for (int ci = 0; ci < 3; ci++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = op;
                    tc.cw = pcs3[ci];
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, rem_pairs[pi].a.se, rem_pairs[pi].a.sig);
                    make_x80(tc.op_b, rem_pairs[pi].b.se, rem_pairs[pi].b.sig);
                    cv_push(cv, &tc);
                }
            }
            /* Unmasked IM=0 (+Inf % 1.0) and UM=0 (subnormal remainder rebias) */
            memset(&tc, 0, sizeof(tc));
            tc.op_id = op; tc.cw = 0x037Eu; tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x7FFFu, 0x8000000000000000ULL);
            make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
            cv_push(cv, &tc);

            memset(&tc, 0, sizeof(tc));
            tc.op_id = op; tc.cw = 0x036Fu; tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x0001u, 0x8000000000000001ULL);
            make_x80(tc.op_b, 0x0001u, 0x8000000000000000ULL);
            cv_push(cv, &tc);
        }
    }

    /* 4. FNSTENV exception-masking (CW |= 0x3F) across all 6 individual & combined masks */
    {
        static const uint16_t env_cws[] = { 0x037Eu, 0x037Du, 0x037Bu, 0x0377u, 0x036Fu, 0x035Fu, 0x0340u };
        for (size_t i = 0; i < sizeof(env_cws) / sizeof(env_cws[0]); i++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_SEQ_FNSTENV_FLDENV;
            tc.cw = env_cws[i];
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x3FFFu, 0x8000000000000000ULL);
            make_x80(tc.op_b, 0x0000u, 0x0000000000000000ULL);
            cv_push(cv, &tc);
        }
    }

    /* 5. Unmasked exception state & stack/memory preservation + rebias + catastrophic FSCALE */
    {
        /* Popping reg ops: unmasked #I/#Z/#D preserve dest & TOP; unmasked #O/#U rebias & pop */
        static const struct { uint16_t op; uint16_t cw; EdgeX80 a; EdgeX80 b; } um_reg[] = {
            { OP_FDIVP_ST1_ST0, 0x037Bu, { 0x0000u, 0x0000000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* 1/0 ZM=0 */
            { OP_FDIVP_ST1_ST0, 0x037Eu, { 0x0000u, 0x0000000000000000ULL }, { 0x0000u, 0x0000000000000000ULL } }, /* 0/0 IM=0 */
            { OP_FADDP_ST1_ST0, 0x037Du, { 0x0000u, 0x0000000000000001ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* denorm DM=0 */
            { OP_FMULP_ST1_ST0, 0x0377u, { 0x6FFFu, 0x8000000000000000ULL }, { 0x6FFFu, 0x8000000000000000ULL } }, /* big*big OM=0 */
            { OP_FMULP_ST1_ST0, 0x036Fu, { 0x0001u, 0x8000000000000000ULL }, { 0x3FFEu, 0x8000000000000000ULL } }, /* exact tiny UM=0 */
            { OP_FMUL_ST0_ST1,  0x036Fu, { 0x0001u, 0xFFFFFFFFFFFFFFFFULL }, { 0x3FFEu, 0x8000000000000000ULL } }, /* boundary tiny UM=0 */
            { OP_FSQRT,         0x037Fu, { 0xBFFFu, 0x8000000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* fsqrt(-1) masked C2=0 */
            { OP_FSQRT,         0x037Eu, { 0xBFFFu, 0x8000000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* fsqrt(-1) IM=0 C2=0 */
            { OP_FXTRACT,       0x037Du, { 0x0000u, 0x0000000000000001ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* fxtract denorm DM=0 */
            { OP_FXTRACT,       0x037Bu, { 0x0000u, 0x0000000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* fxtract 0 ZM=0 */
            { OP_FXTRACT,       0x037Eu, { 0x7FFFu, 0x8000000000000001ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* fxtract SNaN IM=0 */
            { OP_FSCALE,        0x0377u, { 0x3FFFu, 0x8000000000000000ULL }, { 0x400Fu, 0xC350000000000000ULL } }, /* 1*2^+100000 OM=0 */
            { OP_FSCALE,        0x036Fu, { 0x3FFFu, 0x8000000000000000ULL }, { 0xC00Fu, 0xC350000000000000ULL } }, /* 1*2^-100000 UM=0 */
            { OP_FCOMP_ST1,     0x037Eu, { 0x7FFFu, 0xC000000000000001ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* fcomp QNaN IM=0 */
            { OP_FCOMPP,        0x037Du, { 0x0000u, 0x0000000000000001ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* fcompp denorm DM=0 */
            { OP_FCOMIP_ST1,    0x037Eu, { 0x7FFFu, 0xC000000000000001ULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* fcomip QNaN IM=0 */
        };
        for (size_t i = 0; i < sizeof(um_reg) / sizeof(um_reg[0]); i++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = um_reg[i].op;
            tc.cw = um_reg[i].cw;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, um_reg[i].a.se, um_reg[i].a.sig);
            make_x80(tc.op_b, um_reg[i].b.se, um_reg[i].b.sig);
            cv_push(cv, &tc);
        }

        /* Unmasked FST/FSTP m32 & m64: #O, exact/inexact #U, #I preserve mem & stack */
        static const struct { uint16_t op; uint16_t cw; EdgeX80 a; } um_st[] = {
            { OP_FSTP_M32, 0x0377u, { 0x5000u, 0x8000000000000000ULL } }, /* huge OM=0 */
            { OP_FSTP_M32, 0x036Fu, { 0x3F80u, 0x8000000000000000ULL } }, /* exact f32 subnorm UM=0 */
            { OP_FSTP_M32, 0x036Fu, { 0x3F80u, 0x8000000000000001ULL } }, /* inexact f32 subnorm UM=0 */
            { OP_FSTP_M32, 0x036Fu, { 0x3000u, 0x8000000000000000ULL } }, /* tiny->0 UM=0 */
            { OP_FSTP_M32, 0x037Eu, { 0x7FFFu, 0x8000000000000001ULL } }, /* SNaN IM=0 */
            { OP_FSTP_M64, 0x0377u, { 0x5000u, 0x8000000000000000ULL } }, /* huge OM=0 */
            { OP_FSTP_M64, 0x036Fu, { 0x3C00u, 0x8000000000000000ULL } }, /* exact f64 subnorm UM=0 */
            { OP_FSTP_M64, 0x036Fu, { 0x3C00u, 0x8000000000000001ULL } }, /* inexact f64 subnorm UM=0 */
            { OP_FSTP_M64, 0x037Eu, { 0x7FFFu, 0x8000000000000001ULL } }, /* SNaN IM=0 */
            /* Masked denormal FST/FSTP m32/m64 must NOT raise DE */
            { OP_FST_M32,  0x037Fu, { 0x0000u, 0x0000000000000001ULL } },
            { OP_FSTP_M32, 0x037Fu, { 0x0000u, 0x8000000000000001ULL } },
            { OP_FST_M64,  0x037Fu, { 0x0000u, 0x0000000000000001ULL } },
            { OP_FSTP_M64, 0x037Fu, { 0x0000u, 0x8000000000000001ULL } },
        };
        for (size_t i = 0; i < sizeof(um_st) / sizeof(um_st[0]); i++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = um_st[i].op;
            tc.cw = um_st[i].cw;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, um_st[i].a.se, um_st[i].a.sig);
            make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
            cv_push(cv, &tc);
        }

        /* Exact subnormal underflow pending #MF delivery via FWAIT and FINIT */
        for (int fi = 0; fi < 2; fi++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = fi ? OP_SEQ_FINIT_PENDING_TRAP : OP_SEQ_FWAIT_PENDING_TRAP;
            tc.cw = 0x036Fu;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x0001u, 0x8000000000000000ULL);
            make_x80(tc.op_b, 0x3FFEu, 0x8000000000000000ULL);
            cv_push(cv, &tc);
        }
    }

    /* 6. 2-NaN propagation (FSCALE/FPATAN/FYL2X/FYL2XP1), denormal DE, and m32/m64 NaN+subnormal */
    {
        static const uint16_t two_nan_ops[4] = { OP_FSCALE, OP_FPATAN, OP_FYL2X, OP_FYL2XP1 };
        static const struct { EdgeX80 a; EdgeX80 b; } nan_pairs[] = {
            { { 0x7FFFu, 0x8000000000000005ULL }, { 0x7FFFu, 0xC000000000000001ULL } }, /* SNaN5 vs QNaN1 -> QNaN1 */
            { { 0xFFFFu, 0xC000000000000001ULL }, { 0x7FFFu, 0xC000000000000001ULL } }, /* -QNaN1 vs +QNaN1 -> +QNaN1 */
            { { 0x7FFFu, 0xC000000000000001ULL }, { 0xFFFFu, 0xC000000000000001ULL } }, /* +QNaN1 vs -QNaN1 -> +QNaN1 */
            { { 0x7FFFu, 0xC000000000000001ULL }, { 0xFFFFu, 0xC000000000000005ULL } }, /* +QNaN1 vs -QNaN5 -> -QNaN5 */
            { { 0x7FFFu, 0xC000000000000005ULL }, { 0xFFFFu, 0xC000000000000001ULL } }, /* +QNaN5 vs -QNaN1 -> +QNaN5 */
        };
        for (int oi = 0; oi < 4; oi++) {
            for (size_t pi = 0; pi < sizeof(nan_pairs) / sizeof(nan_pairs[0]); pi++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = two_nan_ops[oi];
                tc.cw = 0x037Fu;
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, nan_pairs[pi].a.se, nan_pairs[pi].a.sig);
                make_x80(tc.op_b, nan_pairs[pi].b.se, nan_pairs[pi].b.sig);
                cv_push(cv, &tc);
            }
        }
        /* FSCALE denormal ST1 with ST0=0, +Inf, normal (DE=1); FYL2X(+Inf, denorm) (DE=1) */
        static const struct { uint16_t op; EdgeX80 a; EdgeX80 b; } den_cases[] = {
            { OP_FSCALE,  { 0x0000u, 0x0000000000000000ULL }, { 0x0000u, 0x0000000000000001ULL } },
            { OP_FSCALE,  { 0x7FFFu, 0x8000000000000000ULL }, { 0x0000u, 0x0000000000000001ULL } },
            { OP_FSCALE,  { 0x3FFFu, 0x8000000000000000ULL }, { 0x0000u, 0x0000000000000001ULL } },
            { OP_FXTRACT, { 0x0000u, 0x0000000000000001ULL }, { 0x3FFFu, 0x8000000000000000ULL } },
            { OP_F2XM1,   { 0x0000u, 0x0000000000000001ULL }, { 0x3FFFu, 0x8000000000000000ULL } },
            { OP_F2XM1,   { 0x3FFFu, 0x8000000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } },
            { OP_F2XM1,   { 0xBFFFu, 0x8000000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } },
            { OP_FYL2X,   { 0x7FFFu, 0x8000000000000000ULL }, { 0x0000u, 0x0000000000000001ULL } },
            { OP_FYL2X,   { 0x4000u, 0x8000000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } },
            { OP_FYL2XP1, { 0x3FF0u, 0x8000000000000000ULL }, { 0x0000u, 0x0000000000000001ULL } },
            { OP_FPATAN,  { 0x3FFFu, 0x8000000000000000ULL }, { 0x0000u, 0x0000000000000001ULL } },
        };
        for (size_t i = 0; i < sizeof(den_cases) / sizeof(den_cases[0]); i++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = den_cases[i].op;
            tc.cw = 0x037Fu;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, den_cases[i].a.se, den_cases[i].a.sig);
            make_x80(tc.op_b, den_cases[i].b.se, den_cases[i].b.sig);
            cv_push(cv, &tc);
        }
        /* m32/m64 subnormal with ST0=SNaN/QNaN must NOT raise spurious DE */
        static const uint16_t mem_nan_ops[] = {
            OP_FADD_M32, OP_FMUL_M32, OP_FCOM_M32, OP_FCOMP_M32,
            OP_FADD_M64, OP_FMUL_M64, OP_FCOM_M64, OP_FCOMP_M64
        };
        for (size_t i = 0; i < sizeof(mem_nan_ops) / sizeof(mem_nan_ops[0]); i++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = mem_nan_ops[i];
            tc.cw = 0x037Fu;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x7FFFu, 0x8000000000000001ULL); /* SNaN */
            make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
            tc.mem32 = 0x00000001u; /* f32 subnormal */
            tc.mem64 = 0x0000000000000001ULL; /* f64 subnormal */
            cv_push(cv, &tc);
        }
    }
}

/* PR #28 directed precision regression suite (appended after PR #24 to preserve historical case_ids):
 *   1. GAP-001: x87 SW.C1 round-up bit across FADD/FSUB/FMUL/FDIV/FSQRT/FRNDINT/FSCALE/FST/FISTP/FBSTP,
 *      all 3 PCs (24/53/64) x 4 RCs (RN/RD/RU/RZ), pos/neg, tie-to-even up/down, exact (C1=0),
 *      masked overflow (±Inf C1=1 vs ±MAX C1=0), masked subnormal underflow, and unmasked #O/#U.
 *   2. GAP-005: 80-bit SoftFloat FSIN/FCOS/FSINCOS/FPTAN with 66-bit pi argument reduction,
 *      53-bit vs 80-bit distinguishing inputs across all 3 PCs x 4 RCs, boundary reduction
 *      (pi/2, pi, 3pi/2, 2pi, 2^20, 2^40, 2^62, 2^62-38912, 2^63-0.5, ±2^63 C2=1, 2^100 C2=1),
 *      sign symmetry, special values (±0, ±Inf, QNaN, SNaN, unnormal, subnormals, pseudo-denormal),
 *      and unmasked #D/#I/#U. */
static void generate_pr28_precision_regression_cases(CaseVec *cv)
{
    X87TestCase tc;
    static const uint16_t pcs[3] = { 0x0000u, 0x0200u, 0x0300u }; /* PC=24, 53, 64 */
    static const uint16_t rcs[4] = { 0x0000u, 0x0400u, 0x0800u, 0x0C00u }; /* RN, RD, RU, RZ */

    /* 1A. GAP-001: Binary arithmetic & FSQRT C1 round-up across PC x RC (fast-path + SoftFloat) */
    {
        static const struct { uint16_t op; EdgeX80 a; EdgeX80 b; } c1_bin[] = {
            /* 1.0 + 2^-63 (RN tie-even down -> C1=0; RU -> C1=1) and (1+2^-63)+2^-64 (tie-even up -> C1=1) */
            { OP_FADD_ST0_ST1, { 0x3FFFu, 0x8000000000000000ULL }, { 0x3FC0u, 0x8000000000000000ULL } },
            { OP_FADD_ST0_ST1, { 0x3FFFu, 0x8000000000000001ULL }, { 0x3FBFu, 0x8000000000000000ULL } },
            /* Negative tie-to-even up/down (magnitude rounding!) */
            { OP_FADD_ST0_ST1, { 0xBFFFu, 0x8000000000000000ULL }, { 0xBFC0u, 0x8000000000000000ULL } },
            { OP_FADD_ST0_ST1, { 0xBFFFu, 0x8000000000000001ULL }, { 0xBFBFu, 0x8000000000000000ULL } },
            /* Exact addition -> C1=0 across all RCs */
            { OP_FADD_ST0_ST1, { 0x3FFFu, 0x8000000000000000ULL }, { 0x4000u, 0x8000000000000000ULL } },
            /* 1/3 (RN rounds down C1=0, RU rounds up C1=1) and 2/3 (RN rounds up C1=1, RD rounds down C1=0) */
            { OP_FDIV_ST0_ST1, { 0x3FFFu, 0x8000000000000000ULL }, { 0x4000u, 0xC000000000000000ULL } },
            { OP_FDIV_ST0_ST1, { 0x4000u, 0x8000000000000000ULL }, { 0x4000u, 0xC000000000000000ULL } },
            { OP_FDIV_ST0_ST1, { 0xBFFFu, 0x8000000000000000ULL }, { 0x4000u, 0xC000000000000000ULL } },
            { OP_FDIV_ST0_ST1, { 0xC000u, 0x8000000000000000ULL }, { 0x4000u, 0xC000000000000000ULL } },
            /* Multiplication inexact (pos & neg) and masked overflow (±Inf C1=1 vs ±MAX C1=0) */
            { OP_FMUL_ST0_ST1, { 0x3FFFu, 0x8000000000000003ULL }, { 0x3FFFu, 0x8000000000000005ULL } },
            { OP_FMUL_ST0_ST1, { 0xBFFFu, 0x8000000000000003ULL }, { 0x3FFFu, 0x8000000000000005ULL } },
            { OP_FMUL_ST0_ST1, { 0x7FFEu, 0xFFFFFFFFFFFFFFFFULL }, { 0x4000u, 0x8000000000000000ULL } },
            { OP_FMUL_ST0_ST1, { 0xFFFEu, 0xFFFFFFFFFFFFFFFFULL }, { 0x4000u, 0x8000000000000000ULL } },
            /* Masked subnormal underflow (round-up vs round-down) */
            { OP_FMUL_ST0_ST1, { 0x0001u, 0x8000000000000003ULL }, { 0x3FFEu, 0x8000000000000000ULL } },
            { OP_FMUL_ST0_ST1, { 0x8001u, 0x8000000000000003ULL }, { 0x3FFEu, 0x8000000000000000ULL } },
            /* FSQRT(2), FSQRT(3), FSQRT(4 exact) */
            { OP_FSQRT,        { 0x4000u, 0x8000000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } },
            { OP_FSQRT,        { 0x4000u, 0xC000000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } },
            { OP_FSQRT,        { 0x4001u, 0x8000000000000000ULL }, { 0x3FFFu, 0x8000000000000000ULL } },
        };
        for (size_t i = 0; i < sizeof(c1_bin) / sizeof(c1_bin[0]); i++) {
            for (int pi = 0; pi < 3; pi++) {
                for (int ri = 0; ri < 4; ri++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = c1_bin[i].op;
                    tc.cw = (uint16_t)(0x007Fu | pcs[pi] | rcs[ri]);
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, c1_bin[i].a.se, c1_bin[i].a.sig);
                    make_x80(tc.op_b, c1_bin[i].b.se, c1_bin[i].b.sig);
                    cv_push(cv, &tc);
                }
            }
        }
    }

    /* 1B. GAP-001: FRNDINT, FSCALE, FST/FSTP m32/m64, FISTP m16/m32/m64, FBSTP C1 across all 4 RCs */
    {
        static const EdgeX80 round_inputs[] = {
            { 0x3FFEu, 0x8000000000000000ULL }, /* +0.5 (tie-even -> 0, C1=0) */
            { 0xBFFEu, 0x8000000000000000ULL }, /* -0.5 */
            { 0x3FFFu, 0xC000000000000000ULL }, /* +1.5 (tie-even -> 2, C1=1) */
            { 0xBFFFu, 0xC000000000000000ULL }, /* -1.5 (tie-even -> -2, C1=1) */
            { 0x4000u, 0xA000000000000000ULL }, /* +2.5 (tie-even -> 2, C1=0) */
            { 0xC000u, 0xA000000000000000ULL }, /* -2.5 (tie-even -> -2, C1=0) */
            { 0x3FFFu, 0xA000000000000000ULL }, /* +1.25 */
            { 0xBFFFu, 0xE000000000000000ULL }, /* -1.75 */
            { 0x4001u, 0xA000000000000000ULL }, /* +5.0 exact -> C1=0 */
            { 0x5000u, 0x8000000000000000ULL }, /* huge overflow -> FISTP/FBSTP #I, C1=0 */
        };
        static const uint16_t int_ops[] = {
            OP_FRNDINT, OP_FISTP_M16, OP_FISTP_M32, OP_FISTP_M64, OP_FBSTP
        };
        for (size_t oi = 0; oi < sizeof(int_ops) / sizeof(int_ops[0]); oi++) {
            for (size_t xi = 0; xi < sizeof(round_inputs) / sizeof(round_inputs[0]); xi++) {
                for (int ri = 0; ri < 4; ri++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = int_ops[oi];
                    tc.cw = (uint16_t)(0x037Fu | rcs[ri]);
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, round_inputs[xi].se, round_inputs[xi].sig);
                    make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
                    cv_push(cv, &tc);
                }
            }
        }

        /* FST/FSTP m32/m64: fast-path normal (round-up vs down), exact, subnormal, masked overflow */
        static const EdgeX80 store_inputs[] = {
            { 0x3FFFu, 0x8000008000000000ULL }, /* f32 exact half-ULP tie-even down */
            { 0x3FFFu, 0x8000018000000000ULL }, /* f32 exact half-ULP tie-even up */
            { 0xBFFFu, 0x8000018000000000ULL }, /* neg f32 tie-even up */
            { 0x3FFFu, 0x8000000000000400ULL }, /* f64 exact half-ULP tie-even down */
            { 0x3FFFu, 0x8000000000000C00ULL }, /* f64 exact half-ULP tie-even up */
            { 0xBFFFu, 0x8000000000000C00ULL }, /* neg f64 tie-even up */
            { 0x3FFFu, 0x8000000000000000ULL }, /* +1.0 exact */
            { 0x0000u, 0x0000000000000000ULL }, /* +0.0 exact */
            { 0x3F80u, 0x8000018000000000ULL }, /* f32 subnormal round-up */
            { 0x3C00u, 0x8000000000000C00ULL }, /* f64 subnormal round-up */
            { 0x5000u, 0x8000000000000000ULL }, /* +overflow (±Inf C1=1 vs ±MAX C1=0) */
            { 0xD000u, 0x8000000000000000ULL }, /* -overflow */
        };
        static const uint16_t st_ops[] = { OP_FST_M32, OP_FSTP_M32, OP_FST_M64, OP_FSTP_M64 };
        for (size_t oi = 0; oi < sizeof(st_ops) / sizeof(st_ops[0]); oi++) {
            for (size_t xi = 0; xi < sizeof(store_inputs) / sizeof(store_inputs[0]); xi++) {
                for (int ri = 0; ri < 4; ri++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = st_ops[oi];
                    tc.cw = (uint16_t)(0x037Fu | rcs[ri]);
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, store_inputs[xi].se, store_inputs[xi].sig);
                    make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
                    cv_push(cv, &tc);
                }
            }
        }

        /* FSCALE C1 on subnormal round-up/down and overflow */
        static const struct { EdgeX80 a; EdgeX80 b; } fscale_c1[] = {
            { { 0x0001u, 0x8000000000000003ULL }, { 0xBFFFu, 0x8000000000000000ULL } }, /* *2^-1 subnorm */
            { { 0x8001u, 0x8000000000000003ULL }, { 0xBFFFu, 0x8000000000000000ULL } }, /* neg *2^-1 subnorm */
            { { 0x7FFEu, 0xFFFFFFFFFFFFFFFFULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* *2^+1 overflow */
            { { 0xFFFEu, 0xFFFFFFFFFFFFFFFFULL }, { 0x3FFFu, 0x8000000000000000ULL } }, /* neg overflow */
        };
        for (size_t i = 0; i < sizeof(fscale_c1) / sizeof(fscale_c1[0]); i++) {
            for (int ri = 0; ri < 4; ri++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_FSCALE;
                tc.cw = (uint16_t)(0x037Fu | rcs[ri]);
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, fscale_c1[i].a.se, fscale_c1[i].a.sig);
                make_x80(tc.op_b, fscale_c1[i].b.se, fscale_c1[i].b.sig);
                cv_push(cv, &tc);
            }
        }
    }

    /* 2. GAP-005: 80-bit FSIN/FCOS/FSINCOS/FPTAN precision, PC independence, 66-bit pi reduction, specials */
    {
        static const uint16_t trig_ops[4] = { OP_FSIN, OP_FCOS, OP_FSINCOS, OP_FPTAN };

        /* 2A. 80-bit vs 53-bit distinguishing inputs across all 3 PCs x 4 RCs */
        static const EdgeX80 trig_pc_inputs[] = {
            { 0x3FFFu, 0x8000000000000100ULL }, /* 1.0 + 2^-55 (invisible to double!) */
            { 0xBFFFu, 0x8000000000000100ULL }, /* -(1.0 + 2^-55) */
            { 0x3FFEu, 0xC90FDAA22168C235ULL }, /* ~pi/4 (full 64-bit) */
            { 0x3FFFu, 0xC90FDAA22168C235ULL }, /* ~pi/2 (near-zero cos, huge tan) */
            { 0x4000u, 0xC90FDAA22168C235ULL }, /* ~pi (near-zero sin & tan) */
        };
        for (int oi = 0; oi < 4; oi++) {
            for (size_t xi = 0; xi < sizeof(trig_pc_inputs) / sizeof(trig_pc_inputs[0]); xi++) {
                for (int pi = 0; pi < 3; pi++) {
                    for (int ri = 0; ri < 4; ri++) {
                        memset(&tc, 0, sizeof(tc));
                        tc.op_id = trig_ops[oi];
                        tc.cw = (uint16_t)(0x007Fu | pcs[pi] | rcs[ri]);
                        tc.flags = X87_CASE_DIRECTED;
                        make_x80(tc.op_a, trig_pc_inputs[xi].se, trig_pc_inputs[xi].sig);
                        make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
                        cv_push(cv, &tc);
                    }
                }
            }
        }

        /* 2B. Argument reduction boundaries (small, quadrant multiples, large up to 2^63-0.5, out-of-range >= 2^63)
         *     plus specials (±0, ±Inf, QNaN, SNaN, unnormal, ±min_subnormal, pseudo-denormal, min_normal) */
        static const EdgeX80 trig_edge_inputs[] = {
            { 0x0000u, 0x0000000000000000ULL }, /* +0.0 */
            { 0x8000u, 0x0000000000000000ULL }, /* -0.0 */
            { 0x0000u, 0x0000000000000001ULL }, /* +min_subnormal */
            { 0x8000u, 0x0000000000000001ULL }, /* -min_subnormal */
            { 0x0000u, 0x8000000000000001ULL }, /* pseudo-denormal */
            { 0x0001u, 0x8000000000000000ULL }, /* +min_normal (2^-16382) */
            { 0x3FBFu, 0x8000000000000000ULL }, /* +2^-64 */
            { 0xBFBFu, 0x8000000000000000ULL }, /* -2^-64 */
            { 0x3FDCu, 0x8000000000000000ULL }, /* +2^-35 */
            { 0xBFDCu, 0x8000000000000000ULL }, /* -2^-35 */
            { 0x4001u, 0x96CBE3F9990E91A8ULL }, /* ~3*pi/2 */
            { 0xC001u, 0x96CBE3F9990E91A8ULL }, /* -3*pi/2 */
            { 0x4001u, 0xC90FDAA22168C235ULL }, /* ~2*pi */
            { 0x4013u, 0x8000000000000000ULL }, /* 2^20 */
            { 0x4027u, 0x8000000000000000ULL }, /* 2^40 */
            { 0x403Du, 0x8000000000000000ULL }, /* +2^62 */
            { 0xC03Du, 0x8000000000000000ULL }, /* -2^62 */
            { 0x403Du, 0xFFFFFFFFFFFD6000ULL }, /* 2^62 - 38912 (FPUPROBE classic) */
            { 0x403Du, 0xFFFFFFFFFFFFFFFFULL }, /* 2^63 - 0.5 (largest in-range) */
            { 0xC03Du, 0xFFFFFFFFFFFFFFFFULL }, /* -(2^63 - 0.5) */
            { 0x403Eu, 0x8000000000000000ULL }, /* +2^63 (out-of-range -> C2=1) */
            { 0xC03Eu, 0x8000000000000000ULL }, /* -2^63 (out-of-range -> C2=1) */
            { 0x4063u, 0x8000000000000000ULL }, /* +2^100 (out-of-range -> C2=1) */
            { 0x7FFFu, 0x8000000000000000ULL }, /* +Inf -> #I, QNaN Indef */
            { 0xFFFFu, 0x8000000000000000ULL }, /* -Inf -> #I, QNaN Indef */
            { 0x7FFFu, 0xC000000000000123ULL }, /* +QNaN */
            { 0x7FFFu, 0x8000000000000123ULL }, /* +SNaN -> #I, silenced */
            { 0x3FFFu, 0x0000000000000001ULL }, /* unsupported unnormal -> #I, QNaN Indef */
        };
        for (int oi = 0; oi < 4; oi++) {
            for (size_t xi = 0; xi < sizeof(trig_edge_inputs) / sizeof(trig_edge_inputs[0]); xi++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = trig_ops[oi];
                tc.cw = 0x037Fu;
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, trig_edge_inputs[xi].se, trig_edge_inputs[xi].sig);
                make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
                cv_push(cv, &tc);
            }
        }

        /* 2C. Unmasked exceptions on FSIN/FCOS/FSINCOS/FPTAN (#D, #I, #U) */
        static const struct { uint16_t cw; EdgeX80 a; } trig_um[] = {
            { 0x037Du, { 0x0000u, 0x0000000000000001ULL } }, /* DM=0 on subnormal */
            { 0x037Eu, { 0x7FFFu, 0x8000000000000000ULL } }, /* IM=0 on +Inf */
            { 0x037Eu, { 0x7FFFu, 0x8000000000000001ULL } }, /* IM=0 on SNaN */
            { 0x036Fu, { 0x0000u, 0x0000000000000001ULL } }, /* UM=0 on subnormal (rebias +24576 on sin/tan) */
        };
        for (int oi = 0; oi < 4; oi++) {
            for (size_t i = 0; i < sizeof(trig_um) / sizeof(trig_um[0]); i++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = trig_ops[oi];
                tc.cw = trig_um[i].cw;
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, trig_um[i].a.se, trig_um[i].a.sig);
                make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
                cv_push(cv, &tc);
            }
        }
    }
}

static void generate_random_cases(CaseVec *cv, uint64_t seed, int trials)
{
    Prng prng = { .state = seed };
    Prng mem_prng = { .state = seed ^ 0x4D454D3634333221ULL };
    X87TestCase tc;

    for (int t = 0; t < trials; t++) {
        uint8_t opa[10], opb[10], bcd[10];
        prng_x80(&prng, opa, true);
        prng_x80(&prng, opb, true);
        prng_bcd(&prng, bcd);

        uint64_t m64 = prng_next(&prng);
        if ((m64 & 3) == 0) {
            /* Mid-range double */
            m64 = (m64 & 0x800FFFFFFFFFFFFFULL) | 0x3FF0000000000000ULL;
        }
        uint32_t m32 = (uint32_t)prng_next(&prng);
        if ((m32 & 3) == 0) {
            m32 = (m32 & 0x807FFFFFu) | 0x3F800000u;
        }
        uint32_t i32_override = 0;
        bool use_i32_override = false;
        if ((t & 3) == 0) {
            /* Inject special IEEE-754 m64/m32 (+/-0, subnorm, min/max, Inf, NaN)
             * and boundary int32 values using an independent PRNG stream so the
             * primary x80/CW random sequence and historical case IDs stay intact. */
            m64 = prng_f64_special(&mem_prng);
            m32 = prng_f32_special(&mem_prng);
            i32_override = prng_i32_special(&mem_prng);
            use_i32_override = true;
        }
        uint16_t m16 = (uint16_t)prng_next(&prng);
        uint16_t cw = ALL_12_CW[prng_next(&prng) % 12];
        uint16_t cw2 = ALL_12_CW[prng_next(&prng) % 12];

        for (int op = 0; op < OP_LEGACY_BASE_COUNT; op++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = (uint16_t)op;
            tc.cw = cw;
            tc.cw2 = cw2;
            tc.flags = X87_CASE_RANDOM;
            memcpy(tc.op_a, opa, 10);
            memcpy(tc.op_b, opb, 10);
            tc.mem64 = m64;
            tc.mem32 = (use_i32_override && (op == OP_FILD_M32 || op == OP_FIADD_M32))
                       ? i32_override : m32;
            tc.mem16 = m16;
            tc.extra = (uint16_t)(t % 7);
            memcpy(tc.bcd, bcd, 10);

            /* Keep F2XM1 / FYL2XP1 random inputs within their architectural domains
               so we do not test Intel-undefined out-of-range behavior! */
            if (op == OP_F2XM1) {
                uint64_t r = prng_next(&prng);
                uint16_t s = (uint16_t)((r & 1ULL) << 15);
                uint16_t e = (uint16_t)(0x3FFE - ((r >> 1) & 15u)); /* |x| < 1.0 */
                make_x80(tc.op_a, s | e, prng_next(&prng) | 0x8000000000000000ULL);
            } else if (op == OP_FYL2XP1) {
                uint64_t r = prng_next(&prng);
                uint16_t s = (uint16_t)((r & 1ULL) << 15);
                uint16_t e = (uint16_t)(0x3FFC - ((r >> 1) & 15u)); /* |x| < 0.25 < 1-sqrt(2)/2 */
                make_x80(tc.op_a, s | e, prng_next(&prng) | 0x8000000000000000ULL);
            } else if (op == OP_FSIN || op == OP_FCOS || op == OP_FSINCOS || op == OP_FPTAN) {
                /* Mix mostly in-range angles with occasional large/special inputs */
                if ((t & 3) != 0) {
                    uint64_t r = prng_next(&prng);
                    uint16_t s = (uint16_t)((r & 1ULL) << 15);
                    uint16_t e = (uint16_t)(0x3FFF + (int)((r >> 1) & 15u) - 8);
                    make_x80(tc.op_a, s | e, prng_next(&prng) | 0x8000000000000000ULL);
                }
            } else if (op == OP_STACK_UNDERFLOW) {
                tc.extra = (uint16_t)(t & 3);
            } else if (op == OP_SEQ_FWAIT_NO_PENDING) {
                /* Unmasked CW with exact non-faulting operands (2^k + 2^k) */
                static const uint16_t um_cws[4] = { 0x037E, 0x037B, 0x035F, 0x0340 };
                tc.cw = um_cws[t & 3];
                uint16_t e = (uint16_t)(0x3FFF + (t & 7));
                make_x80(tc.op_a, e, 0x8000000000000000ULL);
                make_x80(tc.op_b, e, 0x8000000000000000ULL);
            } else if (op == OP_SEQ_FWAIT_PENDING_TRAP || op == OP_SEQ_FINIT_PENDING_TRAP) {
                /* Deterministic cycle of unmasked exception triggers so traps are always reproducible */
                switch (t % 7) {
                case 0: /* IE: 0/0 */
                    tc.extra = 0; tc.cw = 0x037E;
                    make_x80(tc.op_a, 0x0000, 0x0000000000000000ULL);
                    make_x80(tc.op_b, 0x0000, 0x0000000000000000ULL);
                    break;
                case 1: /* DE: denorm + 1 */
                    tc.extra = 2; tc.cw = 0x037D;
                    make_x80(tc.op_a, 0x0000, 1ULL + (uint64_t)(t & 0xFF));
                    make_x80(tc.op_b, 0x3FFF, 0x8000000000000000ULL);
                    break;
                case 2: /* ZE: normal / 0 */
                    tc.extra = 0; tc.cw = 0x037B;
                    make_x80(tc.op_a, (uint16_t)(0x3FFF + (t & 7)), 0x8000000000000000ULL);
                    make_x80(tc.op_b, 0x0000, 0x0000000000000000ULL);
                    break;
                case 3: /* OE: max * 2 */
                    tc.extra = 1; tc.cw = 0x0377;
                    make_x80(tc.op_a, 0x7FFE, 0xFFFFFFFFFFFFFFFFULL);
                    make_x80(tc.op_b, 0x4000, 0x8000000000000000ULL);
                    break;
                case 4: /* UE (exact tiny): min * 0.5 */
                    tc.extra = 1; tc.cw = 0x036F;
                    make_x80(tc.op_a, 0x0001, 0x8000000000000000ULL);
                    make_x80(tc.op_b, 0x3FFE, 0x8000000000000000ULL);
                    break;
                case 5: /* UE (inexact tiny): min * min */
                    tc.extra = 1; tc.cw = 0x036F;
                    make_x80(tc.op_a, 0x0001, 0x8000000000000000ULL);
                    make_x80(tc.op_b, 0x0001, 0x8000000000000000ULL);
                    break;
                default: /* PE: 1 / 3 */
                    tc.extra = 0; tc.cw = 0x035F;
                    make_x80(tc.op_a, 0x3FFF, 0x8000000000000000ULL);
                    make_x80(tc.op_b, 0x4000, 0xC000000000000000ULL);
                    break;
                }
            }
            cv_push(cv, &tc);
        }
    }
}

/* ============================================================================
 * T35 x87 verification extension (ops 110..128):
 *   - All 8 IA-32 FCMOVcc instructions (taken/not-taken, NaN/denorm, empty ST0/ST1)
 *   - All 11 missing integer-memory arithmetic ops (FIADD m16, FISUB/FISUBR/FIMUL/
 *     FIDIV/FIDIVR m16 & m32) across INT16/INT32 boundaries & all 12 PC/RC CWs
 *   - All 4 integer-memory compare ops (FICOM/FICOMP m16 & m32)
 *   - Self-aliasing ST(0) ops (FADD/FSUB/FMUL/FDIV/FLD/FXCH/FST/FSUBR st0,st0)
 *   - Live FCOMI/FUCOMI -> FCMOVcc -> FADD m64 & FNSTSW AX -> SAHF pipelines
 * Appended after legacy generators with an independent PRNG stream so historical
 * case IDs (ops 0..109) remain 100% invariant.
 * ============================================================================ */
static void generate_t35_x87_extension_cases(CaseVec *cv, uint64_t seed, int trials)
{
    X87TestCase tc;
    static const struct { uint16_t se; uint64_t sig; } edge_x80[] = {
        { 0x0000u, 0x0000000000000000ULL }, /* +0.0 */
        { 0x8000u, 0x0000000000000000ULL }, /* -0.0 */
        { 0x3FFFu, 0x8000000000000000ULL }, /* +1.0 */
        { 0xBFFFu, 0x8000000000000000ULL }, /* -1.0 */
        { 0x4000u, 0xC000000000000000ULL }, /* +3.0 */
        { 0xC00Eu, 0x8000000000000000ULL }, /* -32768.0 */
        { 0x400Du, 0xFFFE000000000000ULL }, /* +32767.0 */
        { 0xC01Eu, 0x8000000000000000ULL }, /* -2147483648.0 */
        { 0x401Du, 0xFFFFFFFE00000000ULL }, /* +2147483647.0 */
        { 0x0000u, 0x0000000000000001ULL }, /* +min subnormal */
        { 0x7FFEu, 0xFFFFFFFFFFFFFFFFULL }, /* +max finite */
        { 0x7FFFu, 0x8000000000000000ULL }, /* +Inf */
        { 0xFFFFu, 0x8000000000000000ULL }, /* -Inf */
        { 0x7FFFu, 0xC000000000000123ULL }, /* +QNaN */
        { 0x7FFFu, 0x8000000000000456ULL }, /* +SNaN */
    };
    static const uint32_t edge_i32[] = {
        0u, 1u, 0xFFFFFFFFu, 2u, 3u, 0xFFFFFFFDu,
        32767u, 0xFFFF8000u, 0x7FFFFFFFu, 0x80000000u,
    };
    static const uint16_t edge_i16[] = {
        0u, 1u, 0xFFFFu, 2u, 3u, 0xFFFDu, 0x7FFFu, 0x8000u,
    };

    /* 1. All 8 FCMOVcc x all 8 CF/PF/ZF EFLAGS patterns (64 directed cases)
     *    + NaN/subnormal/signed-zero + empty ST(0) & single-element empty ST(1) */
    for (int cond = 0; cond < 8; cond++) {
        for (int fpat = 0; fpat < 8; fpat++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_FCMOVCC_ST0_ST1;
            tc.cw = 0x037Fu;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x3FFFu, 0x921FB54442D18469ULL); /* ~1.14159 */
            make_x80(tc.op_b, 0xC001u, 0xC90FDAA22168C235ULL); /* ~-6.28318 */
            tc.extra = (uint16_t)(cond | (fpat << 3));
            cv_push(cv, &tc);
        }
        /* SNaN/denormal/signed-zero source preservation (FCMOVcc must NOT silence SNaN or set #I/#D) */
        for (int special = 0; special < 4; special++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_FCMOVCC_ST0_ST1;
            tc.cw = 0x037Fu;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x8000u, 0x0000000000000000ULL);
            if (special == 0) {
                make_x80(tc.op_b, 0x7FFFu, 0x8000000000000456ULL); /* +SNaN */
            } else if (special == 1) {
                make_x80(tc.op_b, 0x0000u, 0x0000000000000001ULL); /* +min subnorm */
            } else if (special == 2) {
                make_x80(tc.op_b, 0x0000u, 0x0000000000000000ULL); /* +0.0 vs -0.0 */
            } else {
                make_x80(tc.op_b, 0xFFFFu, 0xC000000000000789ULL); /* -QNaN */
            }
            /* Pick taken pattern (0x07 for 0..3, 0x00 for 4..7) */
            int fpat = (cond < 4) ? 7 : 0;
            tc.extra = (uint16_t)(cond | (fpat << 3));
            cv_push(cv, &tc);
        }
        /* Stack underflow (#IS): empty ST(0)+ST(1) and valid ST(0)+empty ST(1) (taken & not-taken) */
        for (int taken = 0; taken < 2; taken++) {
            int fpat = ((cond < 4) == (taken != 0)) ? 7 : 0;
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_FCMOVCC_ST0_ST1;
            tc.cw = 0x037Fu;
            tc.flags = X87_CASE_DIRECTED | X87_CASE_EMPTY_ST0;
            tc.extra = (uint16_t)(cond | (fpat << 3));
            cv_push(cv, &tc);

            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_FCMOVCC_ST0_ST1;
            tc.cw = 0x037Fu;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x3FFFu, 0x8000000000000000ULL);
            make_x80(tc.op_b, 0x4000u, 0xA000000000000000ULL);
            tc.extra = (uint16_t)(cond | (fpat << 3) | 64); /* ST1 empty */
            cv_push(cv, &tc);
        }
    }

    /* 2. All 11 missing integer-memory arithmetic ops (m32 & m16) */
    static const X87OpId fi_m32_ops[] = {
        OP_FISUB_M32, OP_FISUBR_M32, OP_FIMUL_M32, OP_FIDIV_M32, OP_FIDIVR_M32
    };
    static const X87OpId fi_m16_ops[] = {
        OP_FIADD_M16, OP_FISUB_M16, OP_FISUBR_M16, OP_FIMUL_M16, OP_FIDIV_M16, OP_FIDIVR_M16
    };
    for (size_t oi = 0; oi < sizeof(fi_m32_ops) / sizeof(fi_m32_ops[0]); oi++) {
        for (size_t xi = 0; xi < sizeof(edge_x80) / sizeof(edge_x80[0]); xi++) {
            for (size_t ii = 0; ii < sizeof(edge_i32) / sizeof(edge_i32[0]); ii++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = (uint16_t)fi_m32_ops[oi];
                tc.cw = ALL_12_CW[(oi + xi + ii) % 12];
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, edge_x80[xi].se, edge_x80[xi].sig);
                make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
                tc.mem32 = edge_i32[ii];
                cv_push(cv, &tc);
            }
        }
        /* All 12 PC/RC CWs on inexact boundary (3.0 op 2147483647) + empty stack #IS */
        for (int ci = 0; ci < 12; ci++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = (uint16_t)fi_m32_ops[oi];
            tc.cw = ALL_12_CW[ci];
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x4000u, 0xC000000000000001ULL);
            make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
            tc.mem32 = 0x7FFFFFFFu;
            cv_push(cv, &tc);
        }
        memset(&tc, 0, sizeof(tc));
        tc.op_id = (uint16_t)fi_m32_ops[oi];
        tc.cw = 0x037Fu;
        tc.flags = X87_CASE_DIRECTED | X87_CASE_EMPTY_ST0;
        tc.mem32 = 7u;
        cv_push(cv, &tc);
    }
    for (size_t oi = 0; oi < sizeof(fi_m16_ops) / sizeof(fi_m16_ops[0]); oi++) {
        for (size_t xi = 0; xi < sizeof(edge_x80) / sizeof(edge_x80[0]); xi++) {
            for (size_t ii = 0; ii < sizeof(edge_i16) / sizeof(edge_i16[0]); ii++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = (uint16_t)fi_m16_ops[oi];
                tc.cw = ALL_12_CW[(oi + xi + ii) % 12];
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, edge_x80[xi].se, edge_x80[xi].sig);
                make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
                tc.mem16 = edge_i16[ii];
                cv_push(cv, &tc);
            }
        }
        for (int ci = 0; ci < 12; ci++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = (uint16_t)fi_m16_ops[oi];
            tc.cw = ALL_12_CW[ci];
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, 0x4000u, 0xC000000000000001ULL);
            make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
            tc.mem16 = 0x7FFFu;
            cv_push(cv, &tc);
        }
        memset(&tc, 0, sizeof(tc));
        tc.op_id = (uint16_t)fi_m16_ops[oi];
        tc.cw = 0x037Fu;
        tc.flags = X87_CASE_DIRECTED | X87_CASE_EMPTY_ST0;
        tc.mem16 = 7u;
        cv_push(cv, &tc);
    }

    /* 3. All 4 integer-memory comparisons (FICOM/FICOMP m32 & m16) */
    static const X87OpId ficom_ops[] = {
        OP_FICOM_M32, OP_FICOM_M16, OP_FICOMP_M32, OP_FICOMP_M16
    };
    for (size_t oi = 0; oi < 4; oi++) {
        bool is_m32 = (ficom_ops[oi] == OP_FICOM_M32 || ficom_ops[oi] == OP_FICOMP_M32);
        size_t n_int = is_m32 ? (sizeof(edge_i32) / sizeof(edge_i32[0]))
                              : (sizeof(edge_i16) / sizeof(edge_i16[0]));
        for (size_t xi = 0; xi < sizeof(edge_x80) / sizeof(edge_x80[0]); xi++) {
            for (size_t ii = 0; ii < n_int; ii++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = (uint16_t)ficom_ops[oi];
                tc.cw = 0x037Fu;
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, edge_x80[xi].se, edge_x80[xi].sig);
                make_x80(tc.op_b, 0x4001u, 0x9000000000000000ULL);
                if (is_m32) tc.mem32 = edge_i32[ii];
                else tc.mem16 = edge_i16[ii];
                cv_push(cv, &tc);
            }
        }
        memset(&tc, 0, sizeof(tc));
        tc.op_id = (uint16_t)ficom_ops[oi];
        tc.cw = 0x037Fu;
        tc.flags = X87_CASE_DIRECTED | X87_CASE_EMPTY_ST0;
        tc.mem32 = 1u;
        tc.mem16 = 1u;
        cv_push(cv, &tc);
    }

    /* 4. Self-aliasing ST(0) ops (all 8 variants x all edge inputs x RC modes) */
    for (int sub = 0; sub < 8; sub++) {
        for (size_t xi = 0; xi < sizeof(edge_x80) / sizeof(edge_x80[0]); xi++) {
            for (int rc = 0; rc < 4; rc++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_SELF_ALIAS_ST0;
                tc.cw = ALL_12_CW[8 + rc]; /* PC=64, RC=0..3 */
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, edge_x80[xi].se, edge_x80[xi].sig);
                make_x80(tc.op_b, 0x4002u, 0xA000000000000000ULL);
                tc.extra = (uint16_t)sub;
                cv_push(cv, &tc);
            }
        }
    }

    /* 5. Live FCOMI/FUCOMI -> FCMOVcc -> FADD m64 pipeline (all 8 conds x <,=,>,unord + direct) */
    static const struct { uint16_t a_se; uint64_t a_sig; uint16_t b_se; uint64_t b_sig; } cmp_pairs[] = {
        { 0x3FFFu, 0x8000000000000000ULL, 0x4000u, 0x8000000000000000ULL }, /* 1.0 < 2.0 */
        { 0x4000u, 0x8000000000000000ULL, 0x4000u, 0x8000000000000000ULL }, /* 2.0 == 2.0 */
        { 0x4001u, 0xC000000000000000ULL, 0x4000u, 0x8000000000000000ULL }, /* 6.0 > 2.0 */
        { 0x0000u, 0x0000000000000000ULL, 0x8000u, 0x0000000000000000ULL }, /* +0.0 == -0.0 */
        { 0x7FFFu, 0xC000000000000123ULL, 0x3FFFu, 0x8000000000000000ULL }, /* QNaN ? 1.0 */
        { 0x7FFFu, 0x8000000000000456ULL, 0x3FFFu, 0x8000000000000000ULL }, /* SNaN ? 1.0 */
        { 0xFFFFu, 0x8000000000000000ULL, 0x7FFFu, 0x8000000000000000ULL }, /* -Inf < +Inf */
        { 0x0000u, 0x0000000000000001ULL, 0x0000u, 0x0000000000000002ULL }, /* subnorm < subnorm */
    };
    for (size_t pi = 0; pi < sizeof(cmp_pairs) / sizeof(cmp_pairs[0]); pi++) {
        for (int fu = 0; fu < 2; fu++) {
            for (int cond = 0; cond < 8; cond++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_SEQ_FCOMI_FCMOV;
                tc.cw = 0x037Fu;
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, cmp_pairs[pi].a_se, cmp_pairs[pi].a_sig);
                make_x80(tc.op_b, cmp_pairs[pi].b_se, cmp_pairs[pi].b_sig);
                tc.mem64 = 0x3FD0000000000000ULL; /* +0.25 */
                tc.extra = (uint16_t)(cond | (fu << 3));
                cv_push(cv, &tc);
            }
        }
        /* Direct back-to-back FCOMI->FCMOVB and FUCOMI->FCMOVNB */
        for (int d = 0; d < 2; d++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = OP_SEQ_FCOMI_FCMOV;
            tc.cw = 0x037Fu;
            tc.flags = X87_CASE_DIRECTED;
            make_x80(tc.op_a, cmp_pairs[pi].a_se, cmp_pairs[pi].a_sig);
            make_x80(tc.op_b, cmp_pairs[pi].b_se, cmp_pairs[pi].b_sig);
            tc.mem64 = 0xBFE0000000000000ULL; /* -0.5 */
            tc.extra = (uint16_t)(16 | d);
            cv_push(cv, &tc);
        }
    }

    /* 6. Classic Win32/D3D9 compare -> FNSTSW AX -> SAHF sequence */
    for (size_t pi = 0; pi < sizeof(cmp_pairs) / sizeof(cmp_pairs[0]); pi++) {
        for (int pre = 0; pre < 2; pre++) {
            for (int sub = 0; sub < 4; sub++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = OP_SEQ_FNSTSW_SAHF;
                tc.cw = 0x037Fu;
                tc.flags = X87_CASE_DIRECTED;
                make_x80(tc.op_a, cmp_pairs[pi].a_se, cmp_pairs[pi].a_sig);
                make_x80(tc.op_b, cmp_pairs[pi].b_se, cmp_pairs[pi].b_sig);
                tc.extra = (uint16_t)(sub | (pre << 2));
                cv_push(cv, &tc);
            }
        }
    }

    /* 7. Deterministic randomized trials for all 19 new ops (110..128) */
    Prng ext_prng = { .state = seed ^ 0x5433355838374558ULL };
    int ext_trials = (trials < 120) ? trials : 120;
    for (int t = 0; t < ext_trials; t++) {
        uint8_t opa[10], opb[10];
        prng_x80(&ext_prng, opa, true);
        prng_x80(&ext_prng, opb, true);
        uint32_t i32 = ((t & 3) == 0) ? prng_i32_special(&ext_prng)
                                      : (uint32_t)prng_next(&ext_prng);
        uint16_t i16 = (uint16_t)prng_next(&ext_prng);
        uint64_t m64 = ((t & 3) == 0) ? prng_f64_special(&ext_prng)
                                      : ((prng_next(&ext_prng) & 0x800FFFFFFFFFFFFFULL) | 0x3FF0000000000000ULL);
        uint16_t cw = ALL_12_CW[prng_next(&ext_prng) % 12];

        for (int op = OP_LEGACY_BASE_COUNT; op < OP_TRIG_QUADRANT_STRESS; op++) {
            memset(&tc, 0, sizeof(tc));
            tc.op_id = (uint16_t)op;
            tc.cw = cw;
            tc.flags = X87_CASE_RANDOM;
            memcpy(tc.op_a, opa, 10);
            memcpy(tc.op_b, opb, 10);
            tc.mem64 = m64;
            tc.mem32 = i32;
            tc.mem16 = i16;
            if (op == OP_FCMOVCC_ST0_ST1) {
                tc.extra = (uint16_t)(prng_next(&ext_prng) & 0x3Fu);
            } else if (op == OP_SELF_ALIAS_ST0) {
                tc.extra = (uint16_t)(prng_next(&ext_prng) & 7u);
            } else if (op == OP_SEQ_FCOMI_FCMOV) {
                tc.extra = (uint16_t)(prng_next(&ext_prng) & 0x1Fu);
            } else if (op == OP_SEQ_FNSTSW_SAHF) {
                tc.extra = (uint16_t)(prng_next(&ext_prng) & 7u);
            }
            cv_push(cv, &tc);
        }
    }

    /* 8. Extended ops 129..132 (Session 205: trig quadrants, FLDCW toggle, FPREM loop, wide conv) */
    {
        /* 8A. OP_TRIG_QUADRANT_STRESS: k*pi/2 ± offsets, tiny, large, and out-of-range across all 4 ops x 12 CWs */
        static const double kHalfPi = 1.57079632679489661923;
        static const int kMults[] = { 0, 1, 2, 3, 4, 5, 7, 8, 15, 16, 63, 64, 127, 255, 256 };
        static const double kOffsets[] = { 0.0, 1e-6, -1e-6, 1e-3, -1e-3 };
        for (size_t mi = 0; mi < sizeof(kMults) / sizeof(kMults[0]); mi++) {
            for (size_t oi = 0; oi < sizeof(kOffsets) / sizeof(kOffsets[0]); oi++) {
                double val = (double)kMults[mi] * kHalfPi + kOffsets[oi];
                for (int sign = 0; sign < 2; sign++) {
                    double v = sign ? -val : val;
                    uint8_t x80[10];
                    f64_to_x80(v, x80);
                    for (uint16_t sub = 0; sub < 4; sub++) {
                        memset(&tc, 0, sizeof(tc));
                        tc.op_id = OP_TRIG_QUADRANT_STRESS;
                        tc.cw = ALL_12_CW[(mi + oi + sub + (size_t)sign) % 12];
                        tc.flags = X87_CASE_DIRECTED;
                        memcpy(tc.op_a, x80, 10);
                        make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
                        tc.extra = sub;
                        cv_push(cv, &tc);
                    }
                }
            }
        }
        static const struct { uint16_t se; uint64_t sig; } trig_bounds[] = {
            { 0x3FBBu, 0x8000000000000000ULL }, /* +2^-68 */
            { 0xBFBBu, 0x8000000000000000ULL }, /* -2^-68 */
            { 0x3FD7u, 0x8000000000000000ULL }, /* +2^-40 */
            { 0xBFD7u, 0x8000000000000000ULL }, /* -2^-40 */
            { 0x4009u, 0xA2F9836E4E44152AULL }, /* ~2^10 * 1.273 */
            { 0x401Eu, 0x921FB54442D18469ULL }, /* ~2^31 * 1.14 */
            { 0x4031u, 0xC90FDAA22168C235ULL }, /* ~2^50 * 1.57 */
            { 0x403Du, 0x8000000000000001ULL }, /* +2^62 + ulp */
            { 0x403Eu, 0x8000000000000000ULL }, /* +2^63 (C2=1) */
            { 0xC03Eu, 0x8000000000000000ULL }, /* -2^63 (C2=1) */
            { 0x403Fu, 0x8000000000000000ULL }, /* +2^64 (C2=1) */
        };
        for (size_t bi = 0; bi < sizeof(trig_bounds) / sizeof(trig_bounds[0]); bi++) {
            for (uint16_t sub = 0; sub < 4; sub++) {
                for (int cwi = 0; cwi < 4; cwi++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = OP_TRIG_QUADRANT_STRESS;
                    tc.cw = ALL_12_CW[8 + cwi];
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, trig_bounds[bi].se, trig_bounds[bi].sig);
                    make_x80(tc.op_b, 0x3FFFu, 0x8000000000000000ULL);
                    tc.extra = sub;
                    cv_push(cv, &tc);
                }
            }
        }

        /* 8B. OP_SEQ_FLDCW_TOGGLE_CHAIN: all 4 modes x CW/CW2 pairs x edge values */
        static const uint16_t cw_pairs[][2] = {
            { 0x037Fu, 0x0F7Fu }, /* 64b RN <-> 64b RZ (classic C/DirectX float-to-int!) */
            { 0x027Fu, 0x0E7Fu }, /* 53b RN <-> 53b RZ (Direct3D FPU_PRESERVE=0 default!) */
            { 0x007Fu, 0x0C7Fu }, /* 24b RN <-> 24b RZ (D3D9 single-precision mode!) */
            { 0x037Fu, 0x077Fu }, /* 64b RN <-> 64b RD */
            { 0x037Fu, 0x0B7Fu }, /* 64b RN <-> 64b RU */
            { 0x027Fu, 0x007Fu }, /* 53b RN <-> 24b RN (PC downgrade mid-chain!) */
        };
        static const double fldcw_vals[] = {
            1.5, -1.5, 2.5, -2.5, 0.125, -3.75, 1024.375, -0.0, 1e-6, 65535.75
        };
        for (uint16_t mode = 0; mode < 4; mode++) {
            for (size_t ci = 0; ci < sizeof(cw_pairs) / sizeof(cw_pairs[0]); ci++) {
                for (size_t vi = 0; vi < sizeof(fldcw_vals) / sizeof(fldcw_vals[0]); vi++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = OP_SEQ_FLDCW_TOGGLE_CHAIN;
                    tc.cw = cw_pairs[ci][0];
                    tc.cw2 = cw_pairs[ci][1];
                    tc.flags = X87_CASE_DIRECTED;
                    f64_to_x80(fldcw_vals[vi], tc.op_a);
                    f64_to_x80(fldcw_vals[(vi + 3) % 10], tc.op_b);
                    double m64d = fldcw_vals[(vi + 1) % 10];
                    float  m32f = (float)fldcw_vals[(vi + 2) % 10];
                    memcpy(&tc.mem64, &m64d, 8);
                    memcpy(&tc.mem32, &m32f, 4);
                    tc.extra = mode;
                    cv_push(cv, &tc);
                }
            }
        }

        /* 8C. OP_SEQ_FPREM_REDUCTION_CHAIN: huge exponent gaps for FPREM & FPREM1 */
        static const struct { uint16_t a_se; uint64_t a_sig; uint16_t b_se; uint64_t b_sig; } prem_pairs[] = {
            { 0x4063u, 0x8000000000000000ULL, 0x4000u, 0xC000000000000000ULL }, /* 2^100 / 3.0 */
            { 0xC063u, 0xFEDCBA9876543210ULL, 0x4000u, 0xC90FDAA22168C235ULL }, /* -~2^101 / pi */
            { 0x4080u, 0x921FB54442D18469ULL, 0x3FFEu, 0xA000000000000000ULL }, /* 2^129 / 0.625 */
            { 0x4040u, 0x8000000000000000ULL, 0x4001u, 0x8000000000000000ULL }, /* 2^65 / 4.0 (exact) */
            { 0x4050u, 0xFFFFFFFFFFFFFFFFULL, 0xBFFFu, 0xC000000000000000ULL }, /* 2^81 / -1.5 */
            { 0x40C0u, 0x8000000000000001ULL, 0x3F80u, 0x8000000000000000ULL }, /* 2^193 / 2^-127 (stays C2=1 after 4 steps) */
            { 0x3FFFu, 0xE000000000000000ULL, 0x3FFEu, 0xC000000000000000ULL }, /* 1.75 / 0.75 */
            { 0x0000u, 0x0000000000000001ULL, 0x0000u, 0x0000000000000002ULL }, /* subnorm / subnorm */
        };
        for (uint16_t sub = 0; sub < 2; sub++) {
            for (size_t pi = 0; pi < sizeof(prem_pairs) / sizeof(prem_pairs[0]); pi++) {
                for (int rc = 0; rc < 4; rc++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = OP_SEQ_FPREM_REDUCTION_CHAIN;
                    tc.cw = ALL_12_CW[8 + rc];
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, prem_pairs[pi].a_se, prem_pairs[pi].a_sig);
                    make_x80(tc.op_b, prem_pairs[pi].b_se, prem_pairs[pi].b_sig);
                    tc.extra = sub;
                    cv_push(cv, &tc);
                }
            }
        }

        /* 8D. OP_SEQ_WIDE_CONV_CHAIN: m64 integer, 80-bit BCD, FSCALE, FXTRACT */
        static const uint64_t wide_i64[] = {
            0ULL, 1ULL, 0xFFFFFFFFFFFFFFFFULL, 0x7FFFFFFFFFFFFFFFULL, 0x8000000000000000ULL,
            0x0000000100000000ULL, 0xFFFFFFFFFFF00001ULL, 0x123456789ABCDEF0ULL
        };
        static const uint8_t bcd_edges[4][10] = {
            { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, /* +0 */
            { 0x78, 0x56, 0x34, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, /* +12345678 */
            { 0x78, 0x56, 0x34, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80 }, /* -12345678 */
            { 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x00 }, /* +999999999999999999 */
        };
        for (uint16_t mode = 0; mode < 4; mode++) {
            for (size_t wi = 0; wi < sizeof(wide_i64) / sizeof(wide_i64[0]); wi++) {
                for (int rc = 0; rc < 4; rc++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = OP_SEQ_WIDE_CONV_CHAIN;
                    tc.cw = ALL_12_CW[8 + rc];
                    tc.flags = X87_CASE_DIRECTED;
                    f64_to_x80((wi & 1) ? -0.5 : 0.5, tc.op_a);
                    f64_to_x80((double)((int)wi - 3), tc.op_b);
                    tc.mem64 = wide_i64[wi];
                    memcpy(tc.bcd, bcd_edges[wi & 3], 10);
                    tc.extra = mode;
                    cv_push(cv, &tc);
                }
            }
        }

        /* 8E. Session 208 extra directed FLDCW all-PC/RC tie sweep & FPREM exact-quotient edges */
        {
            static const double tie_vals[] = {
                0.5, -0.5, 1.5, -1.5, 2.5, -2.5, 3.5, -3.5,
                0.25, -0.25, 1e-12, -1e-12, 16777215.5, -16777215.5
            };
            for (int c0 = 0; c0 < 12; c0++) {
                for (int c1 = 0; c1 < 12; c1++) {
                    if (c0 == c1) continue;
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = OP_SEQ_FLDCW_TOGGLE_CHAIN;
                    tc.cw = ALL_12_CW[c0];
                    tc.cw2 = ALL_12_CW[c1];
                    tc.flags = X87_CASE_DIRECTED;
                    double va = tie_vals[(size_t)(c0 + c1) % (sizeof(tie_vals) / sizeof(tie_vals[0]))];
                    double vb = tie_vals[(size_t)(c0 * 3 + c1 + 1) % (sizeof(tie_vals) / sizeof(tie_vals[0]))];
                    f64_to_x80(va, tc.op_a);
                    f64_to_x80(vb, tc.op_b);
                    double m64d = va + 0.125;
                    float  m32f = (float)vb;
                    memcpy(&tc.mem64, &m64d, 8);
                    memcpy(&tc.mem32, &m32f, 4);
                    tc.extra = (uint16_t)((c0 + c1) & 3);
                    cv_push(cv, &tc);
                }
            }
        }

        /* 8E2. Session 208 directed x87 memory-operand SNaN propagation matrix
         *      (QNaN + m64/m32 SNaN -> QNaN; SNaN + m64/m32 SNaN -> larger sig;
         *       unnormal + m64/m32 SNaN -> QNaN Indefinite; 1.0 + SNaN -> silenced SNaN) */
        {
            static const EdgeX80 nan_st0[] = {
                { 0xFFFF, 0xC000000000000000ULL }, /* QNaN Indefinite (smaller than quietened SNaN) */
                { 0x7FFF, 0xDDE299DD07778800ULL }, /* QNaN (smaller than quietened f32 SNaN 0xEA0F...) */
                { 0x7FFF, 0x8000000000000001ULL }, /* tiny SNaN */
                { 0x7FFF, 0xBFFFFFFFFFFFFFFFULL }, /* max SNaN */
                { 0x052C, 0x49500B535D06079DULL }, /* unsupported unnormal */
            };
            for (int op = OP_FADD_M64; op <= OP_FDIVR_M64; op++) {
                for (size_t i = 0; i < 5; i++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = (uint16_t)op;
                    tc.cw = 0x037F;
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, nan_st0[i].se, nan_st0[i].sig);
                    tc.mem64 = 0x7FF636635F4DB521ULL; /* f64 SNaN */
                    cv_push(cv, &tc);
                }
            }
            for (int op = OP_FADD_M32; op <= OP_FDIVR_M32; op++) {
                for (size_t i = 0; i < 5; i++) {
                    memset(&tc, 0, sizeof(tc));
                    tc.op_id = (uint16_t)op;
                    tc.cw = 0x0A7F;
                    tc.flags = X87_CASE_DIRECTED;
                    make_x80(tc.op_a, nan_st0[i].se, nan_st0[i].sig);
                    tc.mem32 = 0xFFAA0F1FU; /* f32 SNaN */
                    cv_push(cv, &tc);
                }
            }
        }

        /* 8F. Randomized trials for ops 129..132 (separate PRNG stream) */
        Prng ext2_prng = { .state = seed ^ 0x5332303558383732ULL };
        int ext2_trials = (trials < 600) ? (trials * 2) : 600;
        for (int t = 0; t < ext2_trials; t++) {
            for (int op = OP_TRIG_QUADRANT_STRESS; op < OP_COUNT; op++) {
                memset(&tc, 0, sizeof(tc));
                tc.op_id = (uint16_t)op;
                tc.cw = ALL_12_CW[prng_next(&ext2_prng) % 12];
                tc.cw2 = ALL_12_CW[prng_next(&ext2_prng) % 12];
                tc.flags = X87_CASE_RANDOM;
                prng_x80(&ext2_prng, tc.op_a, true);
                prng_x80(&ext2_prng, tc.op_b, true);
                tc.mem64 = prng_next(&ext2_prng);
                tc.mem32 = (uint32_t)prng_next(&ext2_prng);
                if (op == OP_TRIG_QUADRANT_STRESS) {
                    /* Bias 75% toward in-range angles so FSIN/FCOS/FSINCOS/FPTAN actually evaluate */
                    if ((t & 3) != 0) {
                        double ang = ((double)((int64_t)(prng_next(&ext2_prng) % 200001ULL) - 100000)) * 0.0157079632679;
                        f64_to_x80(ang, tc.op_a);
                    }
                    tc.extra = (uint16_t)(prng_next(&ext2_prng) & 3u);
                } else if (op == OP_SEQ_FLDCW_TOGGLE_CHAIN) {
                    double m64d = ((double)((int32_t)(prng_next(&ext2_prng) % 2001u) - 1000)) * 0.125;
                    float  m32f = (float)(((int32_t)(prng_next(&ext2_prng) % 2001u) - 1000) * 0.125);
                    memcpy(&tc.mem64, &m64d, 8);
                    memcpy(&tc.mem32, &m32f, 4);
                    tc.extra = (uint16_t)(prng_next(&ext2_prng) & 3u);
                } else if (op == OP_SEQ_FPREM_REDUCTION_CHAIN) {
                    tc.extra = (uint16_t)(prng_next(&ext2_prng) & 1u);
                } else {
                    memcpy(tc.bcd, bcd_edges[prng_next(&ext2_prng) & 3u], 10);
                    tc.extra = (uint16_t)(prng_next(&ext2_prng) & 3u);
                }
                cv_push(cv, &tc);
            }
        }
    }
}

/* ============================================================================
 * File I/O helpers
 * ============================================================================ */
static bool write_cases_file(const char *path, const X87TestCase *cases, size_t count, uint64_t seed)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "x87_verify: cannot open %s for write: %s\n", path, strerror(errno));
        return false;
    }
    X87CaseFileHeader hdr;
    memcpy(hdr.magic, X87V_CASE_MAGIC, 8);
    hdr.count = (uint32_t)count;
    hdr.reserved = 0;
    hdr.seed = seed;
    if (fwrite(&hdr, sizeof(hdr), 1, f) != 1 ||
        (count > 0 && fwrite(cases, sizeof(X87TestCase), count, f) != count)) {
        fprintf(stderr, "x87_verify: write failed for %s\n", path);
        fclose(f);
        return false;
    }
    fclose(f);
    return true;
}

static bool read_cases_file(const char *path, X87TestCase **out_cases, size_t *out_count, uint64_t *out_seed)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "x87_verify: cannot open %s: %s\n", path, strerror(errno));
        return false;
    }
    X87CaseFileHeader hdr;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1 || memcmp(hdr.magic, X87V_CASE_MAGIC, 8) != 0) {
        fprintf(stderr, "x87_verify: invalid case file header in %s\n", path);
        fclose(f);
        return false;
    }
    X87TestCase *arr = (X87TestCase *)malloc((size_t)hdr.count * sizeof(X87TestCase));
    if (!arr && hdr.count > 0) {
        fclose(f);
        return false;
    }
    if (hdr.count > 0 && fread(arr, sizeof(X87TestCase), hdr.count, f) != hdr.count) {
        fprintf(stderr, "x87_verify: truncated case file %s\n", path);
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

static bool write_results_file(const char *path, const X87TestResult *res, size_t count,
                               const X87CpuInfo *cpu)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "x87_verify: cannot open %s for write: %s\n", path, strerror(errno));
        return false;
    }
    X87ResultFileHeader hdr;
    memcpy(hdr.magic, X87V_MAGIC_START, 8);
    hdr.count = (uint32_t)count;
    hdr.reserved = 0;
    if (fwrite(&hdr, sizeof(hdr), 1, f) != 1 ||
        (count > 0 && fwrite(res, sizeof(X87TestResult), count, f) != count) ||
        fwrite(X87V_MAGIC_END, 8, 1, f) != 1) {
        fprintf(stderr, "x87_verify: write failed for %s\n", path);
        fclose(f);
        return false;
    }
    if (cpu &&
        (fwrite(X87V_MAGIC_CPU, 8, 1, f) != 1 ||
         fwrite(cpu, sizeof(*cpu), 1, f) != 1)) {
        fprintf(stderr, "x87_verify: failed writing CPU provenance trailer for %s\n", path);
        fclose(f);
        return false;
    }
    fclose(f);
    return true;
}

/* Reads framed results (tolerates any leading SeaBIOS text before X87RES01 magic
 * and optionally parses trailing X87CPU01 hardware provenance block if present). */
static bool read_results_file(const char *path, X87TestResult **out_res, size_t *out_count,
                              X87CpuInfo *out_cpu, bool *out_has_cpu)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "x87_verify: cannot open %s: %s\n", path, strerror(errno));
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    long fsz = ftell(f);
    if (fsz < (long)(sizeof(X87ResultFileHeader) + 8)) {
        fprintf(stderr, "x87_verify: result file too small (%ld bytes): %s\n", fsz, path);
        fclose(f);
        return false;
    }
    rewind(f);
    uint8_t *buf = (uint8_t *)malloc((size_t)fsz);
    if (!buf) {
        fclose(f);
        return false;
    }
    if (fread(buf, 1, (size_t)fsz, f) != (size_t)fsz) {
        free(buf);
        fclose(f);
        return false;
    }
    fclose(f);

    /* Seek framing magic X87RES01 */
    size_t start = (size_t)-1;
    for (size_t i = 0; i + sizeof(X87ResultFileHeader) + 8 <= (size_t)fsz; i++) {
        if (memcmp(buf + i, X87V_MAGIC_START, 8) == 0) {
            start = i;
            break;
        }
    }
    if (start == (size_t)-1) {
        fprintf(stderr, "x87_verify: missing start marker %s in %s\n", X87V_MAGIC_START, path);
        free(buf);
        return false;
    }

    X87ResultFileHeader hdr;
    memcpy(&hdr, buf + start, sizeof(hdr));
    size_t body_off = start + sizeof(hdr);
    size_t max_records = ((size_t)fsz - body_off - 8) / sizeof(X87TestResult);
    if ((size_t)hdr.count > max_records) {
        fprintf(stderr, "x87_verify: truncated result stream in %s (expected %u records)\n",
                path, hdr.count);
        free(buf);
        return false;
    }
    size_t body_len = (size_t)hdr.count * sizeof(X87TestResult);
    if (memcmp(buf + body_off + body_len, X87V_MAGIC_END, 8) != 0) {
        fprintf(stderr, "x87_verify: missing end marker %s in %s\n", X87V_MAGIC_END, path);
        free(buf);
        return false;
    }

    if (out_has_cpu) {
        *out_has_cpu = false;
    }
    size_t meta_off = body_off + body_len + 8;
    if ((size_t)fsz - meta_off >= 8 + sizeof(X87CpuInfo) &&
        memcmp(buf + meta_off, X87V_MAGIC_CPU, 8) == 0) {
        if (out_cpu) {
            memcpy(out_cpu, buf + meta_off + 8, sizeof(X87CpuInfo));
            out_cpu->vendor[sizeof(out_cpu->vendor) - 1] = '\0';
            out_cpu->brand[sizeof(out_cpu->brand) - 1] = '\0';
            out_cpu->hypervisor_vendor[sizeof(out_cpu->hypervisor_vendor) - 1] = '\0';
            out_cpu->microcode[sizeof(out_cpu->microcode) - 1] = '\0';
            out_cpu->platform[sizeof(out_cpu->platform) - 1] = '\0';
            out_cpu->hw_class[sizeof(out_cpu->hw_class) - 1] = '\0';
        }
        if (out_has_cpu) {
            *out_has_cpu = true;
        }
    }

    X87TestResult *arr = (X87TestResult *)malloc(body_len ? body_len : 1);
    if (!arr) {
        free(buf);
        return false;
    }
    if (body_len > 0) {
        memcpy(arr, buf + body_off, body_len);
    }
    free(buf);
    *out_res = arr;
    *out_count = hdr.count;
    return true;
}

static uint32_t fnv1a_update(uint32_t h, const void *data, size_t n)
{
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

/* ============================================================================
 * Versioned hardware reference corpus writer & comparer
 * ============================================================================ */
static bool write_hw_reference_json(const char *path, const X87CpuInfo *cpu,
                                    uint64_t seed, const X87TestResult *res, size_t count)
{
    uint32_t op_hash[OP_COUNT];
    uint32_t op_cnt[OP_COUNT];
    uint32_t total_hash = 2166136261u;

    for (int i = 0; i < OP_COUNT; i++) {
        op_hash[i] = 2166136261u;
        op_cnt[i] = 0;
    }
    for (size_t i = 0; i < count; i++) {
        uint16_t op = res[i].op_id;
        if (op < OP_COUNT) {
            op_hash[op] = fnv1a_update(op_hash[op], &res[i], sizeof(X87TestResult));
            op_cnt[op]++;
        }
        total_hash = fnv1a_update(total_hash, &res[i], sizeof(X87TestResult));
    }

    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "x87_verify: cannot write reference JSON %s: %s\n", path, strerror(errno));
        return false;
    }
    fprintf(f, "{\n");
    fprintf(f, "  \"format_version\": 1,\n");
    fprintf(f, "  \"cpu\": {\n");
    fprintf(f, "    \"vendor\": \"%s\",\n", cpu->vendor);
    fprintf(f, "    \"family\": %u,\n", cpu->family);
    fprintf(f, "    \"model\": %u,\n", cpu->model);
    fprintf(f, "    \"stepping\": %u,\n", cpu->stepping);
    fprintf(f, "    \"raw_eax\": \"0x%08X\",\n", cpu->raw_eax);
    fprintf(f, "    \"brand\": \"%s\",\n", cpu->brand);
    fprintf(f, "    \"microcode\": \"%s\",\n", cpu->microcode);
    fprintf(f, "    \"platform\": \"%s\",\n", cpu->platform);
    fprintf(f, "    \"hypervisor\": %s,\n", cpu->hypervisor ? "true" : "false");
    fprintf(f, "    \"hypervisor_vendor\": \"%s\",\n", cpu->hypervisor_vendor);
    fprintf(f, "    \"is_northwood\": %s,\n", cpu->is_northwood ? "true" : "false");
    fprintf(f, "    \"hw_class\": \"%s\"\n", cpu->hw_class);
    fprintf(f, "  },\n");
    fprintf(f, "  \"corpus\": {\n");
    fprintf(f, "    \"seed\": \"0x%016" PRIX64 "\",\n", seed);
    fprintf(f, "    \"total_cases\": %zu,\n", count);
    fprintf(f, "    \"aggregate_fnv1a\": \"%08X\"\n", total_hash);
    fprintf(f, "  },\n");
    fprintf(f, "  \"operations\": {\n");
    for (int i = 0; i < OP_COUNT; i++) {
        fprintf(f, "    \"%s\": { \"count\": %u, \"fnv1a\": \"%08X\", \"class\": \"%s\" }%s\n",
                OP_META[i].name, op_cnt[i], op_hash[i],
                cmp_class_name(OP_META[i].cmp_class),
                (i + 1 < OP_COUNT) ? "," : "");
    }
    fprintf(f, "  }\n");
    fprintf(f, "}\n");
    fclose(f);
    return true;
}

/* ============================================================================
 * Stage 1 Known QEMU SoftFloat Baseline Gap Classification
 *
 * IMPORTANT:
 *   We NEVER hide SoftFloat bugs behind broad tolerances or alter x87
 *   semantics just to make tests pass. Every known gap below corresponds to
 *   an audited, documented upstream QEMU SoftFloat / fpu_helper.c limitation
 *   present on Y2KBox main. Each matched case is explicitly counted and
 *   reported in the Stage 1 report, and --strict-hw fails on them.
 * ============================================================================ */
typedef enum KnownGapId {
    GAP_NONE = 0,
    GAP_C1_ROUNDUP_ONLY = 1,          /* SoftFloat does not track x87 SW.C1 round-up/stack bits */
    GAP_FRNDINT_PC_OR_DE = 2,         /* HELPER(frndint) rounds to PC!=64 and omits DE on denormals */
    GAP_FPREM_PC_OR_STEPS = 3,        /* HELPER(fprem_common) affected by PC!=64 or partial step/flag edge */
    GAP_FBLD_PC_TRUNC = 4,            /* HELPER(fbld_ST0) calls int64_to_floatx80 under PC!=64 */
    GAP_TRIG_DOUBLE_OR_PC = 5,        /* HELPER(fsin/fcos/fsincos/fptan) uses double + PC!=64 + flags */
    GAP_UNSUPPORTED_ENCODING = 6,     /* Pseudo-denormal/unnormal/pseudo-inf/pseudo-NaN flag or NaN quirks */
    GAP_UNMASKED_EXCP_STATE = 7,      /* Unmasked exception ES/B or flag timing difference */
    GAP_STACK_OVERFLOW_C1_TAG = 8,    /* Stack overflow / FXAM empty-slot C1 or tag behavior */
    GAP_TRANS_EXCP_FLAGS = 9,         /* Transcendental (fpatan/f2xm1/fyl2x/fyl2xp1) PE/UE/DE flag edge */
    GAP_FPREM1_MISSING_QUOTIENT = 10, /* Upstream QEMU fpu/softfloat.c:2359 passes NULL quotient for FPREM1 */
    GAP_STACK_UNDERFLOW_UNCHECKED = 11, /* Upstream QEMU fpu_helper.c omits env->fptags empty-slot check */
    GAP_FNSTENV_MISSING_MASK = 12,    /* Upstream QEMU HELPER(fstenv) omits live CW[5:0] |= 0x3F masking */
    GAP_UNMASKED_EXACT_UNDERFLOW_NO_TRAP = 13, /* Upstream QEMU SoftFloat misses tininess-only UE/#MF when UM=0 */
    GAP_COUNT = 14
} KnownGapId;

static const char *GAP_NAMES[GAP_COUNT] = {
    "none",
    "GAP-001:softfloat_c1_roundup_bit",
    "GAP-002:frndint_pc_truncation_and_denormal_de",
    "GAP-003:fprem_fprem1_pc_or_partial_flags",
    "GAP-004:fbld_pc_truncation",
    "GAP-005:fsin_fcos_fsincos_fptan_double_and_pc",
    "GAP-006:noncanonical_80bit_encoding_edge",
    "GAP-007:unmasked_exception_state_edge",
    "GAP-008:stack_overflow_or_empty_fxam_edge",
    "GAP-009:transcendental_flags_or_ulp_edge",
    "GAP-011:fprem1_softfloat_missing_quotient_bits",
    "GAP-012:stack_underflow_unchecked",
    "GAP-013:fnstenv_missing_exception_mask",
    "GAP-014:unmasked_exact_underflow_missing_trap"
};

static uint16_t build_cc_sw_mask(uint8_t cc_mask)
{
    /* Always compare: TOP(0x3800), B(0x8000), ES(0x0080), SF(0x0040), FLAGS(0x003F) */
    uint16_t m = 0xB8FFu;
    if (cc_mask & 0x01) m |= 0x0100u; /* C0 */
    if (cc_mask & 0x02) m |= 0x0200u; /* C1 */
    if (cc_mask & 0x04) m |= 0x0400u; /* C2 */
    if (cc_mask & 0x08) m |= 0x4000u; /* C3 */
    return m;
}

static void print_detailed_diff(const char *stage_label, const X87CpuInfo *cpu,
                                uint64_t seed, const X87TestCase *tc,
                                const X87TestResult *exp, const X87TestResult *act,
                                const char *reason)
{
    char sa[32], sb[32], cw1[64], cw2[64];
    char est0[32], ast0[32], est1[32], ast1[32];
    char emem[32], amem[32], esw[128], asw[128];

    fmt_x80(tc->op_a, sa);
    fmt_x80(tc->op_b, sb);
    fmt_cw(tc->cw, cw1, sizeof(cw1));
    fmt_cw(tc->cw2, cw2, sizeof(cw2));
    fmt_x80(exp->st0, est0);
    fmt_x80(act->st0, ast0);
    fmt_x80(exp->st1, est1);
    fmt_x80(act->st1, ast1);
    fmt_bytes(exp->mem_out, 10, emem, sizeof(emem));
    fmt_bytes(act->mem_out, 10, amem, sizeof(amem));
    fmt_sw(exp->sw_after, esw, sizeof(esw));
    fmt_sw(act->sw_after, asw, sizeof(asw));

    const char *opname = (tc->op_id < OP_COUNT) ? OP_META[tc->op_id].name : "invalid";
    const char *cname = (tc->op_id < OP_COUNT) ? cmp_class_name(OP_META[tc->op_id].cmp_class) : "?";

    printf("\n--- %s MISMATCH [case_id=%u, %s] ---\n",
           stage_label, tc->case_id,
           (tc->flags & X87_CASE_DIRECTED) ? "DIRECTED" : "RANDOM");
    printf("  Reason       : %s\n", reason);
    printf("  Instruction  : %s (op_id=%u, class=%s)\n", opname, tc->op_id, cname);
    printf("  Control Word : %s  (cw2=%s)\n", cw1, cw2);
    printf("  Inputs       : op_a=%s  op_b=%s\n", sa, sb);
    printf("                 mem64=0x%016" PRIX64 "  mem32=0x%08X  mem16=0x%04X  extra=%u\n",
           tc->mem64, tc->mem32, tc->mem16, tc->extra);
    printf("  ST0          : exp=%s  act=%s%s\n", est0, ast0,
           memcmp(exp->st0, act->st0, 10) ? "  <-- DIFF" : "");
    printf("  ST1          : exp=%s  act=%s%s\n", est1, ast1,
           memcmp(exp->st1, act->st1, 10) ? "  <-- DIFF" : "");
    printf("  MEM_OUT      : exp=%s  act=%s%s\n", emem, amem,
           memcmp(exp->mem_out, act->mem_out, 10) ? "  <-- DIFF" : "");
    printf("  CW_BEFORE/AF : exp=%04X/%04X  act=%04X/%04X\n",
           exp->cw_before, exp->cw_after, act->cw_before, act->cw_after);
    printf("  SW_AFTER     : exp=%s\n", esw);
    printf("                 act=%s\n", asw);
    printf("  TW/TOP/EFL   : exp=(TW=%04X TOP=%u->%u EFL=%02X mid_sw=%04X,%04X cw_m1=%04X tw_m1=%04X fault=%u)\n",
           exp->tw_after, exp->top_before, exp->top_after, exp->eflags,
           exp->sw_mid1, exp->sw_mid2, exp->cw_mid1, exp->tw_mid1, exp->faulted);
    printf("                 act=(TW=%04X TOP=%u->%u EFL=%02X mid_sw=%04X,%04X cw_m1=%04X tw_m1=%04X fault=%u)\n",
           act->tw_after, act->top_before, act->top_after, act->eflags,
           act->sw_mid1, act->sw_mid2, act->cw_mid1, act->tw_mid1, act->faulted);
    printf("  Host CPU     : %s F=%u M=%u S=%u (%s) [%s]\n",
           cpu->vendor, cpu->family, cpu->model, cpu->stepping, cpu->brand, cpu->hw_class);
    printf("  Random Seed  : 0x%016" PRIX64 "\n", seed);
    printf("  Rerun Single : xp/x87verify/run_x87_verify.sh --case-id %u --seed 0x%016" PRIX64 "\n",
           tc->case_id, seed);
}

/* Classify a Stage 1 (Physical Hardware vs QEMU SoftFloat) pair */
static int eval_stage1_case(const X87TestCase *tc, const X87TestResult *hw,
                            const X87TestResult *soft, KnownGapId *out_gap,
                            char *reason, size_t rsz)
{
    const X87OpMeta *m = &OP_META[tc->op_id];
    uint16_t sw_mask = build_cc_sw_mask(m->cc_mask);
    *out_gap = GAP_NONE;

    /* Only compare ST(0)/ST(1) bytes when at least one side reports the slot non-empty in TW.
     * When both sides agree a slot is architecturally EMPTY (tag == 3), the harness epilogue's
     * unconditional FSTP readout triggers an epilogue-only underflow and is not an output of the op. */
    unsigned hw_tag0   = (hw->tw_after   >> (2u * (hw->top_after & 7u))) & 3u;
    unsigned soft_tag0 = (soft->tw_after >> (2u * (soft->top_after & 7u))) & 3u;
    unsigned hw_tag1   = (hw->tw_after   >> (2u * ((hw->top_after + 1u) & 7u))) & 3u;
    unsigned soft_tag1 = (soft->tw_after >> (2u * ((soft->top_after + 1u) & 7u))) & 3u;
    bool st0_eq = (hw_tag0 == 3u && soft_tag0 == 3u) ||
                  (memcmp(hw->st0, soft->st0, 10) == 0);
    bool st1_eq = !m->check_st1 ||
                  (hw_tag1 == 3u && soft_tag1 == 3u) ||
                  (memcmp(hw->st1, soft->st1, 10) == 0);
    bool mem_eq = (m->has_mem_out == 0) ||
                  (memcmp(hw->mem_out, soft->mem_out, m->has_mem_out) == 0);
    bool cw_eq  = (hw->cw_before == soft->cw_before) && (hw->cw_after == soft->cw_after);
    bool tw_eq  = (hw->tw_after == soft->tw_after);
    bool top_eq = (hw->top_before == soft->top_before) && (hw->top_after == soft->top_after);
    bool efl_eq = !m->has_eflags || (hw->eflags == soft->eflags);
    bool sw_eq  = ((hw->sw_after & sw_mask) == (soft->sw_after & sw_mask));
    bool mid_eq = !m->has_mid_sw ||
                  (((hw->sw_mid1 & 0xB83Fu) == (soft->sw_mid1 & 0xB83Fu)) &&
                   ((hw->sw_mid2 & 0xB83Fu) == (soft->sw_mid2 & 0xB83Fu)));
    bool env_eq = (m->has_mid_env == 0) ||
                  ((hw->cw_mid1 == soft->cw_mid1) &&
                   (m->has_mid_env < 2 || hw->tw_mid1 == soft->tw_mid1));
    bool flt_eq = (hw->faulted == soft->faulted);

    if (st0_eq && st1_eq && mem_eq && cw_eq && tw_eq && top_eq && efl_eq && sw_eq &&
        mid_eq && env_eq && flt_eq) {
        return 0; /* Bit-exact match! */
    }

    /* PR #28 resolved x87verify GAP-001 (SW.C1 round-up bit) and GAP-005 (80-bit FSIN/FCOS/FSINCOS/FPTAN).
     * All EXACT ops must match SW.C1 and every other architectural bit strictly (zero GAP-001 exemption).
     * For finite, inexact transcendental outputs (PE=1, C2=0, IE=0), IA-32 hardware itself permits <= 2 extended
     * ULPs and Intel vs AMD silicon disagree on SW.C1; exact/special/out-of-range transcendental outputs (PE=0,
     * C2=1, IE=1, or faulted) must still match bit-for-bit including SW.C1 above. */
    if (m->cmp_class == CMP_CLASS_TRANSCENDENTAL_ULP) {
        bool finite_inexact = ((hw->sw_after & 0x0020u) != 0u) &&
                              ((soft->sw_after & 0x0020u) != 0u) &&
                              ((hw->sw_after & 0x0401u) == 0u) &&
                              ((soft->sw_after & 0x0401u) == 0u) &&
                              !hw->faulted && !soft->faulted;
        bool core_sw_eq = ((hw->sw_after & (sw_mask & ~0x0200u)) ==
                           (soft->sw_after & (sw_mask & ~0x0200u)));
        if (finite_inexact && cw_eq && tw_eq && top_eq && env_eq && flt_eq && core_sw_eq) {
            if (tc->op_id == OP_FSINCOS ||
                (tc->op_id == OP_TRIG_QUADRANT_STRESS && (tc->extra & 3u) == 2u)) {
                bool comp0 = false, comp1 = false;
                uint64_t ulp0 = x80_ulp_distance(hw->st0, soft->st0, &comp0);
                uint64_t ulp1 = x80_ulp_distance(hw->st1, soft->st1, &comp1);
                if (comp0 && ulp0 <= 2 && comp1 && ulp1 <= 2) {
                    return 0; /* Architecturally compliant (<= 2 extended ULPs on cos & sin, exact flags) */
                }
            } else if (tc->op_id == OP_FPTAN ||
                       (tc->op_id == OP_TRIG_QUADRANT_STRESS && (tc->extra & 3u) == 3u)) {
                bool comp1 = false;
                uint64_t ulp1 = x80_ulp_distance(hw->st1, soft->st1, &comp1);
                if (st0_eq && comp1 && ulp1 <= 2) {
                    return 0; /* Architecturally compliant (exact ST0=+1.0, <= 2 extended ULPs on tan, exact flags) */
                }
            } else {
                bool comp0 = false;
                uint64_t ulp0 = x80_ulp_distance(hw->st0, soft->st0, &comp0);
                if (st1_eq && comp0 && ulp0 <= 2) {
                    return 0; /* Architecturally compliant (<= 2 extended ULPs, exact flags) */
                }
            }
        }
    }

    if (!flt_eq) {
        snprintf(reason, rsz,
                 "UNEXPECTED #MF trap mismatch (hw fault=%u soft fault=%u, SW hw=0x%04X soft=0x%04X)",
                 hw->faulted, soft->faulted, hw->sw_after, soft->sw_after);
        return -1;
    }

    if (!env_eq) {
        snprintf(reason, rsz,
                 "UNEXPECTED intermediate environment mismatch (cw_m1 hw=%04X soft=%04X tw_m1 hw=%04X soft=%04X)",
                 hw->cw_mid1, soft->cw_mid1, hw->tw_mid1, soft->tw_mid1);
        return -1;
    }

    /* GAP-008: Empty-slot FXAM C1/tag nuance only (OP_STACK_OVERFLOW now enforced strictly) */
    if (tc->op_id == OP_FXAM && (tc->flags & X87_CASE_EMPTY_ST0)) {
        *out_gap = GAP_STACK_OVERFLOW_C1_TAG;
        snprintf(reason, rsz, "empty-slot FXAM C1/tag behavior");
        return 1;
    }

    /* Anything else is a genuine UNEXPECTED discrepancy -> HARD FAILURE! */
    snprintf(reason, rsz, "UNEXPECTED architectural discrepancy (st0=%d st1=%d mem=%d cw=%d sw=%d tw=%d top=%d efl=%d mid=%d env=%d flt=%d)",
             st0_eq, st1_eq, mem_eq, cw_eq, sw_eq, tw_eq, top_eq, efl_eq, mid_eq, env_eq, flt_eq);
    return -1;
}

/* ============================================================================
 * Stage 1 and Stage 2 Comparison Drivers
 * ============================================================================ */
static int run_compare_stage1(const char *cases_path, const char *hw_path,
                              const char *soft_path, bool strict_hw,
                              int max_diffs, const char *summary_md)
{
    X87CpuInfo cpu;
    bool has_embedded_cpu = false;

    X87TestCase *cases = NULL;
    X87TestResult *hw = NULL, *soft = NULL;
    size_t n_cases = 0, n_hw = 0, n_soft = 0;
    uint64_t seed64 = 0;

    if (!read_cases_file(cases_path, &cases, &n_cases, &seed64) ||
        !read_results_file(hw_path, &hw, &n_hw, &cpu, &has_embedded_cpu) ||
        !read_results_file(soft_path, &soft, &n_soft, NULL, NULL)) {
        free(cases); free(hw); free(soft);
        return 2;
    }
    if (!has_embedded_cpu) {
        detect_cpu_info(&cpu);
    }
    if (n_cases != n_hw || n_cases != n_soft) {
        fprintf(stderr, "x87_verify: record count mismatch (cases=%zu hw=%zu soft=%zu)\n",
                n_cases, n_hw, n_soft);
        free(cases); free(hw); free(soft);
        return 2;
    }

    size_t exact_pass = 0;
    size_t known_gap_total = 0;
    size_t unexpected_fail = 0;
    size_t gap_counts[GAP_COUNT] = { 0 };
    size_t op_total[OP_COUNT] = { 0 };
    size_t op_pass[OP_COUNT] = { 0 };
    size_t op_gap[OP_COUNT] = { 0 };
    size_t op_fail[OP_COUNT] = { 0 };
    uint32_t hw_hash[OP_COUNT], soft_hash[OP_COUNT];
    for (int i = 0; i < OP_COUNT; i++) {
        hw_hash[i] = soft_hash[i] = 2166136261u;
    }

    int printed_unexpected = 0;
    int printed_gaps = 0;
    int64_t first_unexpected_id = -1;

    for (size_t i = 0; i < n_cases; i++) {
        const X87TestCase *tc = &cases[i];
        const X87TestResult *r_hw = &hw[i];
        const X87TestResult *r_sf = &soft[i];

        if (tc->op_id >= OP_COUNT) {
            fprintf(stderr, "x87_verify: invalid op_id %u at index %zu\n", tc->op_id, i);
            free(cases); free(hw); free(soft);
            return 2;
        }
        if (r_hw->case_id != tc->case_id || r_sf->case_id != tc->case_id ||
            r_hw->op_id != tc->op_id || r_sf->op_id != tc->op_id) {
            fprintf(stderr,
                    "x87_verify: record desync at index %zu (tc=%u/%u hw=%u/%u soft=%u/%u)\n",
                    i, tc->case_id, tc->op_id,
                    r_hw->case_id, r_hw->op_id, r_sf->case_id, r_sf->op_id);
            free(cases); free(hw); free(soft);
            return 2;
        }
        uint16_t op = tc->op_id;
        op_total[op]++;
        hw_hash[op] = fnv1a_update(hw_hash[op], r_hw, sizeof(*r_hw));
        soft_hash[op] = fnv1a_update(soft_hash[op], r_sf, sizeof(*r_sf));

        KnownGapId gap = GAP_NONE;
        char reason[256] = { 0 };
        int rc = eval_stage1_case(tc, r_hw, r_sf, &gap, reason, sizeof(reason));
        if (rc == 0) {
            exact_pass++;
            op_pass[op]++;
        } else if (rc == 1) {
            known_gap_total++;
            gap_counts[gap]++;
            op_gap[op]++;
            if (strict_hw && printed_gaps < max_diffs) {
                print_detailed_diff("STAGE1-STRICT-GAP", &cpu, seed64, tc, r_hw, r_sf, reason);
                printed_gaps++;
            }
        } else {
            unexpected_fail++;
            op_fail[op]++;
            if (first_unexpected_id < 0) {
                first_unexpected_id = tc->case_id;
            }
            if (printed_unexpected < max_diffs) {
                print_detailed_diff("STAGE1-UNEXPECTED", &cpu, seed64, tc, r_hw, r_sf, reason);
                printed_unexpected++;
            }
        }
    }

    printf("\n====================================================================\n");
    printf("STAGE 1 SUMMARY: Physical x87 Hardware vs QEMU SoftFloat\n");
    printf("====================================================================\n");
    printf("Hardware Reference : %s (Family %u, Model %u, Stepping %u) [%s]\n",
           cpu.brand, cpu.family, cpu.model, cpu.stepping,
           has_embedded_cpu ? "embedded in hw capture" : "detected on comparison host");
    printf("Hardware Class     : %s (hypervisor=%s, northwood=%s)\n",
           cpu.hw_class, cpu.hypervisor ? cpu.hypervisor_vendor : "none",
           cpu.is_northwood ? "YES" : "NO");
    if (!cpu.is_northwood) {
        printf("NOTE               : Modern x86 silicon reference ONLY; does NOT establish\n");
        printf("                     Intel Pentium 4 Northwood (Family 15, Model 2) equivalence.\n");
    }
    printf("Total Cases        : %zu\n", n_cases);
    printf("Exact / ULP Pass   : %zu\n", exact_pass);
    printf("Known SoftFloat Gap: %zu (tracked transparently; NOT hidden)\n", known_gap_total);
    printf("Unexpected Fail    : %zu%s\n", unexpected_fail,
           (first_unexpected_id >= 0) ? " (FIRST MISMATCH ABOVE)" : "");

    if (known_gap_total > 0) {
        printf("\nTracked Known QEMU SoftFloat Baseline Gaps:\n");
        for (int g = 1; g < GAP_COUNT; g++) {
            if (gap_counts[g] > 0) {
                printf("  %-46s : %zu case(s)\n", GAP_NAMES[g], gap_counts[g]);
            }
        }
    }

    printf("\nPer-Operation Breakdown (total / pass / known_gap / unexpected_fail | hw_fnv soft_fnv):\n");
    for (int op = 0; op < OP_COUNT; op++) {
        if (op_total[op] == 0) continue;
        printf("  %-18s %-18s %5zu / %5zu / %5zu / %4zu | %08X %08X\n",
               OP_META[op].name, cmp_class_name(OP_META[op].cmp_class),
               op_total[op], op_pass[op], op_gap[op], op_fail[op],
               hw_hash[op], soft_hash[op]);
    }

    if (summary_md && summary_md[0] != '\0') {
        FILE *md = fopen(summary_md, "a");
        if (md) {
            fprintf(md, "## Stage 1: Physical x87 Hardware vs QEMU SoftFloat\n\n");
            fprintf(md, "- **Reference CPU:** `%s` (Vendor `%s`, Family `%u`, Model `%u`, Stepping `%u`, Microcode `%s`)\n",
                    cpu.brand, cpu.vendor, cpu.family, cpu.model, cpu.stepping, cpu.microcode);
            fprintf(md, "- **Hardware Provenance:** `%s` (Hypervisor: `%s`, Source: `%s`, Pentium 4 Northwood: **%s**)\n",
                    cpu.hw_class, cpu.hypervisor ? cpu.hypervisor_vendor : "none",
                    has_embedded_cpu ? "embedded in hw capture" : "comparison host",
                    cpu.is_northwood ? "YES" : "NO — modern x86 silicon only");
            fprintf(md, "- **Cases Executed:** `%zu` (`%zu` exact/ULP pass, `%zu` documented known SoftFloat gaps, `%zu` unexpected failures)\n\n",
                    n_cases, exact_pass, known_gap_total, unexpected_fail);
            if (known_gap_total > 0) {
                fprintf(md, "| Tracked Known SoftFloat Gap | Cases |\n|---|---:|\n");
                for (int g = 1; g < GAP_COUNT; g++) {
                    if (gap_counts[g] > 0) {
                        fprintf(md, "| `%s` | %zu |\n", GAP_NAMES[g], gap_counts[g]);
                    }
                }
                fprintf(md, "\n");
            }
            fclose(md);
        }
    }

    free(cases);
    free(hw);
    free(soft);

    if (unexpected_fail > 0) {
        return 1;
    }
    if (strict_hw && known_gap_total > 0) {
        printf("\nSTAGE 1 STRICT MODE FAILED: %zu known SoftFloat gap(s) remain.\n", known_gap_total);
        return 1;
    }
    printf("\nSTAGE 1 RESULT: PASS (0 unexpected discrepancies against %s).\n", cpu.hw_class);
    return 0;
}

static int run_compare_stage2(const char *cases_path, const char *soft_path,
                              const char *fast_path, int max_diffs,
                              const char *summary_md)
{
    X87CpuInfo cpu;
    detect_cpu_info(&cpu);

    X87TestCase *cases = NULL;
    X87TestResult *soft = NULL, *fast = NULL;
    size_t n_cases = 0, n_soft = 0, n_fast = 0;
    uint64_t seed64 = 0;

    if (!read_cases_file(cases_path, &cases, &n_cases, &seed64) ||
        !read_results_file(soft_path, &soft, &n_soft, NULL, NULL) ||
        !read_results_file(fast_path, &fast, &n_fast, NULL, NULL)) {
        free(cases); free(soft); free(fast);
        return 2;
    }
    if (n_cases != n_soft || n_cases != n_fast) {
        fprintf(stderr, "x87_verify: Stage 2 record count mismatch (cases=%zu soft=%zu fast=%zu)\n",
                n_cases, n_soft, n_fast);
        free(cases); free(soft); free(fast);
        return 2;
    }

    size_t exact_pass = 0;
    size_t diffs = 0;
    int printed = 0;
    int64_t first_diff_id = -1;
    size_t op_total[OP_COUNT] = { 0 };
    size_t op_diffs[OP_COUNT] = { 0 };
    uint32_t soft_hash[OP_COUNT], fast_hash[OP_COUNT];
    for (int i = 0; i < OP_COUNT; i++) {
        soft_hash[i] = fast_hash[i] = 2166136261u;
    }

    for (size_t i = 0; i < n_cases; i++) {
        const X87TestCase *tc = &cases[i];
        const X87TestResult *r_sf = &soft[i];
        const X87TestResult *r_fa = &fast[i];
        if (tc->op_id >= OP_COUNT) {
            fprintf(stderr, "x87_verify: Stage 2 invalid op_id %u at index %zu\n",
                    tc->op_id, i);
            free(cases); free(soft); free(fast);
            return 2;
        }
        if (r_sf->case_id != tc->case_id || r_fa->case_id != tc->case_id ||
            r_sf->op_id != tc->op_id || r_fa->op_id != tc->op_id) {
            fprintf(stderr,
                    "x87_verify: Stage 2 record desync at index %zu (tc=%u/%u soft=%u/%u fast=%u/%u)\n",
                    i, tc->case_id, tc->op_id,
                    r_sf->case_id, r_sf->op_id, r_fa->case_id, r_fa->op_id);
            free(cases); free(soft); free(fast);
            return 2;
        }
        uint16_t op = tc->op_id;
        op_total[op]++;
        soft_hash[op] = fnv1a_update(soft_hash[op], r_sf, sizeof(*r_sf));
        fast_hash[op] = fnv1a_update(fast_hash[op], r_fa, sizeof(*r_fa));

        /* Stage 2 requires 100% bit-exact agreement across the entire 64-byte X87TestResult. */
        if (memcmp(r_sf, r_fa, sizeof(X87TestResult)) == 0) {
            exact_pass++;
        } else {
            diffs++;
            op_diffs[op]++;
            if (first_diff_id < 0) {
                first_diff_id = tc->case_id;
            }
            if (printed < max_diffs) {
                print_detailed_diff("STAGE2-DIFF", &cpu, seed64, tc, r_sf, r_fa,
                                    "Host-x87 fast path differs from QEMU SoftFloat");
                printed++;
            }
        }
    }

    /* Also verify aggregate per-op checksums */
    size_t hash_diffs = 0;
    for (int op = 0; op < OP_COUNT; op++) {
        if (soft_hash[op] != fast_hash[op]) {
            hash_diffs++;
        }
    }

    printf("\n====================================================================\n");
    printf("STAGE 2 SUMMARY: QEMU SoftFloat vs Native Host-x87 Fast Path\n");
    printf("====================================================================\n");
    printf("Host CPU       : %s (F=%u M=%u S=%u, %s)\n",
           cpu.brand, cpu.family, cpu.model, cpu.stepping, cpu.hw_class);
    printf("Total Cases    : %zu\n", n_cases);
    printf("Bit-Exact Match: %zu\n", exact_pass);
    printf("Mismatches     : %zu (per-op checksum diffs: %zu)\n", diffs, hash_diffs);
    if (first_diff_id >= 0) {
        printf("First Mismatch : case_id=%" PRId64 "\n", first_diff_id);
    }

    printf("\nPer-Operation Checksums (total / diffs | soft_fnv fast_fnv):\n");
    for (int op = 0; op < OP_COUNT; op++) {
        if (op_total[op] == 0) continue;
        printf("  %-18s %5zu / %4zu | %08X %08X%s\n",
               OP_META[op].name, op_total[op], op_diffs[op],
               soft_hash[op], fast_hash[op],
               (op_diffs[op] || soft_hash[op] != fast_hash[op]) ? "  <-- DIFF" : "");
    }

    if (summary_md && summary_md[0] != '\0') {
        FILE *md = fopen(summary_md, "a");
        if (md) {
            fprintf(md, "## Stage 2: Native Host-x87 Fast Path vs QEMU SoftFloat\n\n");
            fprintf(md, "- **Total Cases:** `%zu` across `%d` x87 operations/sequences\n",
                    n_cases, OP_COUNT);
            fprintf(md, "- **Bit-Exact Matches:** `%zu` / `%zu` (`%zu` mismatches)\n\n",
                    exact_pass, n_cases, diffs);
            fclose(md);
        }
    }

    free(cases);
    free(soft);
    free(fast);

    if (diffs > 0 || hash_diffs > 0) {
        return 1;
    }
    printf("\nSTAGE 2 RESULT: PASS (all %zu cases bit-identical: host-x87 fast path == SoftFloat).\n",
           n_cases);
    return 0;
}

static int run_compare_ref(const char *path_a, const char *path_b)
{
    X87TestResult *ra = NULL, *rb = NULL;
    size_t na = 0, nb = 0;
    X87CpuInfo cpu_a, cpu_b;
    bool has_a = false, has_b = false;
    if (!read_results_file(path_a, &ra, &na, &cpu_a, &has_a) ||
        !read_results_file(path_b, &rb, &nb, &cpu_b, &has_b)) {
        free(ra); free(rb);
        return 2;
    }
    if (has_a) {
        printf("Reference A CPU : %s (F=%u M=%u S=%u, class=%s, northwood=%s)\n",
               cpu_a.brand, cpu_a.family, cpu_a.model, cpu_a.stepping,
               cpu_a.hw_class, cpu_a.is_northwood ? "YES" : "NO");
    }
    if (has_b) {
        printf("Reference B CPU : %s (F=%u M=%u S=%u, class=%s, northwood=%s)\n",
               cpu_b.brand, cpu_b.family, cpu_b.model, cpu_b.stepping,
               cpu_b.hw_class, cpu_b.is_northwood ? "YES" : "NO");
    }
    if (na != nb) {
        fprintf(stderr, "x87_verify: reference record count mismatch (%zu vs %zu)\n", na, nb);
        free(ra); free(rb);
        return 2;
    }
    size_t exact = 0, diffs = 0;
    size_t op_diffs[OP_COUNT] = { 0 };
    for (size_t i = 0; i < na; i++) {
        if (memcmp(&ra[i], &rb[i], sizeof(X87TestResult)) == 0) {
            exact++;
        } else {
            diffs++;
            if (ra[i].op_id < OP_COUNT) {
                op_diffs[ra[i].op_id]++;
            }
            if (diffs <= 10) {
                char sa[32], sb[32];
                fmt_x80(ra[i].st0, sa);
                fmt_x80(rb[i].st0, sb);
                printf("REF_DIFF case_id=%u op=%s st0_a=%s st0_b=%s sw_a=%04X sw_b=%04X\n",
                       ra[i].case_id,
                       (ra[i].op_id < OP_COUNT) ? OP_META[ra[i].op_id].name : "?",
                       sa, sb, ra[i].sw_after, rb[i].sw_after);
            }
        }
    }
    printf("REFERENCE COMPARE: %zu / %zu bit-identical (%zu diffs)\n", exact, na, diffs);
    for (int op = 0; op < OP_COUNT; op++) {
        if (op_diffs[op] > 0) {
            printf("  %-18s : %zu diff(s)\n", OP_META[op].name, op_diffs[op]);
        }
    }
    free(ra); free(rb);
    return diffs == 0 ? 0 : 1;
}

static int find_op_by_name(const char *name)
{
    for (int i = 0; i < OP_COUNT; i++) {
        if (strcmp(OP_META[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static int cmd_extract_op(const char *in_cases_path, const char *in_res_path,
                          const char *op_name, const char *out_cases_path,
                          const char *out_res_path, int warm_jit)
{
    int target_op = find_op_by_name(op_name);
    if (target_op < 0) {
        fprintf(stderr, "x87_verify: unknown op '%s'\n", op_name);
        return 2;
    }
    X87TestCase *cases = NULL;
    X87TestResult *res = NULL;
    size_t n_cases = 0, n_res = 0;
    uint64_t seed = 0;
    if (!read_cases_file(in_cases_path, &cases, &n_cases, &seed)) {
        return 1;
    }
    if (!read_results_file(in_res_path, &res, &n_res, NULL, NULL)) {
        free(cases);
        return 1;
    }
    if (n_cases != n_res) {
        fprintf(stderr, "x87_verify: extract-op count mismatch (%zu vs %zu)\n", n_cases, n_res);
        free(cases);
        free(res);
        return 1;
    }
    size_t out_n = 0;
    for (size_t i = 0; i < n_cases; i++) {
        if (cases[i].op_id == (uint16_t)target_op) {
            out_n++;
        }
    }
    X87TestCase *oc = (X87TestCase *)malloc((out_n ? out_n : 1) * sizeof(X87TestCase));
    X87TestResult *ores = (X87TestResult *)malloc((out_n ? out_n : 1) * sizeof(X87TestResult));
    if (!oc || !ores) {
        free(cases); free(res); free(oc); free(ores);
        return 1;
    }
    size_t k = 0;
    for (size_t i = 0; i < n_cases; i++) {
        if (cases[i].op_id == (uint16_t)target_op) {
            oc[k] = cases[i];
            if (warm_jit) {
                oc[k].flags |= X87_CASE_WARM_HX87_JIT;
            }
            ores[k] = res[i];
            k++;
        }
    }
    bool ok = write_cases_file(out_cases_path, oc, out_n, seed) &&
              write_results_file(out_res_path, ores, out_n, NULL);
    free(cases); free(res); free(oc); free(ores);
    if (!ok) {
        return 1;
    }
    printf("EXTRACT_OP_OK op=%s count=%zu\n", op_name, out_n);
    return 0;
}

int main(int argc, char **argv)
{
    const char *mode = NULL;
    const char *arg1 = NULL;
    const char *arg2 = NULL;
    const char *arg3 = NULL;
    const char *arg4 = NULL;
    const char *arg5 = NULL;
    const char *ref_out = NULL;
    const char *summary_md = NULL;
    const char *op_filter = NULL;
    int warm_jit = 0;
    int trials = 380; /* default ci tier */
    uint64_t seed = 0x59324B4258383701ULL;
    int64_t case_id_filter = -1;
    bool strict_hw = false;
    int max_diffs = 10;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--cpu-info") == 0) {
            mode = "cpu-info";
        } else if (strcmp(argv[i], "--list-ops") == 0) {
            mode = "list-ops";
        } else if (strcmp(argv[i], "--gen-cases") == 0 && i + 1 < argc) {
            mode = "gen-cases";
            arg1 = argv[++i];
        } else if (strcmp(argv[i], "--run-hw") == 0 && i + 2 < argc) {
            mode = "run-hw";
            arg1 = argv[++i];
            arg2 = argv[++i];
        } else if (strcmp(argv[i], "--compare-stage1") == 0 && i + 3 < argc) {
            mode = "compare-stage1";
            arg1 = argv[++i];
            arg2 = argv[++i];
            arg3 = argv[++i];
        } else if (strcmp(argv[i], "--compare-stage2") == 0 && i + 3 < argc) {
            mode = "compare-stage2";
            arg1 = argv[++i];
            arg2 = argv[++i];
            arg3 = argv[++i];
        } else if (strcmp(argv[i], "--extract-op") == 0 && i + 5 < argc) {
            mode = "extract-op";
            arg1 = argv[++i];
            arg2 = argv[++i];
            arg3 = argv[++i];
            arg4 = argv[++i];
            arg5 = argv[++i];
        } else if (strcmp(argv[i], "--warm-jit") == 0) {
            warm_jit = 1;
        } else if (strcmp(argv[i], "--compare-ref") == 0 && i + 2 < argc) {
            mode = "compare-ref";
            arg1 = argv[++i];
            arg2 = argv[++i];
        } else if (strcmp(argv[i], "--ref-out") == 0 && i + 1 < argc) {
            ref_out = argv[++i];
        } else if (strcmp(argv[i], "--summary-md") == 0 && i + 1 < argc) {
            summary_md = argv[++i];
        } else if (strcmp(argv[i], "--tier") == 0 && i + 1 < argc) {
            const char *t = argv[++i];
            if (strcmp(t, "fast") == 0) trials = 50;
            else if (strcmp(t, "ci") == 0) trials = 380;
            else if (strcmp(t, "nightly") == 0) trials = 2500;
            else {
                fprintf(stderr, "x87_verify: unknown tier '%s' (use fast|ci|nightly)\n", t);
                return 2;
            }
        } else if (strcmp(argv[i], "--trials") == 0 && i + 1 < argc) {
            trials = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            seed = strtoull(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--op") == 0 && i + 1 < argc) {
            op_filter = argv[++i];
        } else if (strcmp(argv[i], "--case-id") == 0 && i + 1 < argc) {
            case_id_filter = strtoll(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--strict-hw") == 0) {
            strict_hw = true;
        } else if (strcmp(argv[i], "--max-diffs") == 0 && i + 1 < argc) {
            max_diffs = atoi(argv[++i]);
        } else {
            fprintf(stderr, "x87_verify: unknown or incomplete argument '%s'\n", argv[i]);
            return 2;
        }
    }

    if (!mode) {
        fprintf(stderr,
                "Usage: x87_verify [--cpu-info | --list-ops | --gen-cases F |\n"
                "                   --run-hw CASES RES [--ref-out JSON] |\n"
                "                   --compare-stage1 CASES HW SOFT |\n"
                "                   --compare-stage2 CASES SOFT FAST]\n");
        return 2;
    }

    if (strcmp(mode, "cpu-info") == 0) {
        X87CpuInfo cpu;
        detect_cpu_info(&cpu);
        print_cpu_info(&cpu);
        return cpu.has_fpu ? 0 : 1;
    }

    if (strcmp(mode, "list-ops") == 0) {
        for (int i = 0; i < OP_COUNT; i++) {
            printf("%2d  %-18s  %s\n", OP_META[i].id, OP_META[i].name,
                   cmp_class_name(OP_META[i].cmp_class));
        }
        return 0;
    }

    if (strcmp(mode, "gen-cases") == 0) {
        int fop = -1;
        if (op_filter) {
            fop = find_op_by_name(op_filter);
            if (fop < 0) {
                fprintf(stderr, "x87_verify: unknown operation '%s'\n", op_filter);
                return 2;
            }
        }
        CaseVec cv = { 0 };
        cv.filter_op = fop;
        cv.filter_id = case_id_filter;
        generate_directed_cases(&cv);
        size_t n_dir = cv.len;
        generate_random_cases(&cv, seed, trials);
        size_t n_rnd = cv.len - n_dir;
        generate_mf_cw_regression_cases(&cv);
        generate_migrated_legacy_cases(&cv);
        generate_pr21_edge_cases(&cv);
        generate_x87_stack_regression_cases(&cv);
        generate_pr24_arch_regression_cases(&cv);
        generate_pr28_precision_regression_cases(&cv);
        generate_t35_x87_extension_cases(&cv, seed, trials);
        n_dir += cv.len - (n_dir + n_rnd);
        if (!write_cases_file(arg1, cv.data, cv.len, seed)) {
            free(cv.data);
            return 2;
        }
        printf("x87_verify: generated %zu cases (%zu directed + %zu random, trials=%d, seed=0x%016" PRIX64 ") -> %s\n",
               cv.len, n_dir, n_rnd, trials, seed, arg1);
        free(cv.data);
        return 0;
    }

    if (strcmp(mode, "run-hw") == 0) {
        X87CpuInfo cpu;
        detect_cpu_info(&cpu);
        if (!cpu.has_fpu) {
            fprintf(stderr, "x87_verify: UNAVAILABLE — host CPU lacks physical x87 FPU\n");
            return 3;
        }
        X87TestCase *cases = NULL;
        size_t n_cases = 0;
        uint64_t seed64 = 0;
        if (!read_cases_file(arg1, &cases, &n_cases, &seed64)) {
            return 2;
        }
        X87TestResult *res = (X87TestResult *)calloc(n_cases ? n_cases : 1, sizeof(X87TestResult));
        if (!res) {
            free(cases);
            return 2;
        }
        if (!install_hw_fpe_trap()) {
            free(cases);
            free(res);
            return 3;
        }
        for (size_t i = 0; i < n_cases; i++) {
            x87_hw_exec_case(&cases[i], &res[i]);
        }
        uninstall_hw_fpe_trap();
        bool ok = write_results_file(arg2, res, n_cases, &cpu);
        if (ok && ref_out) {
            ok = write_hw_reference_json(ref_out, &cpu, seed64, res, n_cases);
        }
        printf("x87_verify: executed %zu cases on physical x87 hardware (%s, F=%u M=%u S=%u, class=%s)\n",
               n_cases, cpu.brand, cpu.family, cpu.model, cpu.stepping, cpu.hw_class);
        free(cases);
        free(res);
        return ok ? 0 : 2;
    }

    if (strcmp(mode, "compare-stage1") == 0) {
        return run_compare_stage1(arg1, arg2, arg3, strict_hw, max_diffs, summary_md);
    }

    if (strcmp(mode, "compare-stage2") == 0) {
        return run_compare_stage2(arg1, arg2, arg3, max_diffs, summary_md);
    }

    if (strcmp(mode, "extract-op") == 0) {
        return cmd_extract_op(arg1, arg2, arg3, arg4, arg5, warm_jit);
    }
    if (strcmp(mode, "compare-ref") == 0) {
        return run_compare_ref(arg1, arg2);
    }

    return 2;
}
