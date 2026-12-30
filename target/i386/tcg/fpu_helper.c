/*
 *  x86 FPU, MMX/3DNow!/SSE/SSE2/SSE3/SSSE3/SSE4/PNI helpers
 *
 *  Copyright (c) 2003 Fabrice Bellard
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, see <http://www.gnu.org/licenses/>.
 */

#include "qemu/osdep.h"
#include <math.h>
#if defined(__x86_64__) && defined(__SSE2__)
#include <emmintrin.h>
#ifdef __SSE4_1__
#include <smmintrin.h>
#endif
#endif
#include "cpu.h"
#include "tcg-cpu.h"
#include "exec/cputlb.h"
#include "exec/tlb-flags.h"
#include "accel/tcg/cpu-ldst.h"
#include "accel/tcg/probe.h"
#include "exec/target_page.h"
#include "exec/helper-proto.h"
#include "fpu/softfloat.h"
#include "fpu/softfloat-macros.h"
#include "helper-tcg.h"
#include "access.h"

/* float macros */
#define FT0    (env->ft0)
#define ST0    (env->fpregs[env->fpstt].d)
#define ST(n)  (env->fpregs[(env->fpstt + (n)) & 7].d)
#define ST1    ST(1)

#define FPU_RC_SHIFT        10
#define FPU_RC_MASK         (3 << FPU_RC_SHIFT)
#define FPU_RC_NEAR         0x000
#define FPU_RC_DOWN         0x400
#define FPU_RC_UP           0x800
#define FPU_RC_CHOP         0xc00

/* the following deal with x86 long double-precision numbers */
#define MAXEXPD 0x7fff
#define EXPBIAS 16383
#define EXPD(fp)        (fp.l.upper & 0x7fff)
#define SIGND(fp)       ((fp.l.upper) & 0x8000)
#define MANTD(fp)       (fp.l.lower)
#define BIASEXPONENT(fp) fp.l.upper = (fp.l.upper & ~(0x7fff)) | EXPBIAS

#define FPUS_IE (1 << 0)
#define FPUS_DE (1 << 1)
#define FPUS_ZE (1 << 2)
#define FPUS_OE (1 << 3)
#define FPUS_UE (1 << 4)
#define FPUS_PE (1 << 5)
#define FPUS_SF (1 << 6)
#define FPUS_SE (1 << 7)
#define FPUS_B  (1 << 15)

#define FPUC_EM 0x3f

#define floatx80_lg2 make_floatx80(0x3ffd, 0x9a209a84fbcff799LL)
#define floatx80_lg2_d make_floatx80(0x3ffd, 0x9a209a84fbcff798LL)
#define floatx80_l2e make_floatx80(0x3fff, 0xb8aa3b295c17f0bcLL)
#define floatx80_l2e_d make_floatx80(0x3fff, 0xb8aa3b295c17f0bbLL)
#define floatx80_l2t make_floatx80(0x4000, 0xd49a784bcd1b8afeLL)
#define floatx80_l2t_u make_floatx80(0x4000, 0xd49a784bcd1b8affLL)
#define floatx80_ln2_d make_floatx80(0x3ffe, 0xb17217f7d1cf79abLL)
#define floatx80_pi_d make_floatx80(0x4000, 0xc90fdaa22168c234LL)

static inline void fpush(CPUX86State *env)
{
    env->fpstt = (env->fpstt - 1) & 7;
    env->fptags[env->fpstt] = 0; /* validate stack entry */
}

static inline void fpop(CPUX86State *env)
{
    env->fptags[env->fpstt] = 1; /* invalidate stack entry */
    env->fpstt = (env->fpstt + 1) & 7;
}

static floatx80 do_fldt(X86Access *ac, target_ulong ptr)
{
    CPU_LDoubleU temp;

    temp.l.lower = access_ldq(ac, ptr);
    temp.l.upper = access_ldw(ac, ptr + 8);
    return temp.d;
}

static void do_fstt(X86Access *ac, target_ulong ptr, floatx80 f)
{
    CPU_LDoubleU temp;

    temp.d = f;
    access_stq(ac, ptr, temp.l.lower);
    access_stw(ac, ptr + 8, temp.l.upper);
}

/* x87 FPU helpers */

static void fpu_update_es_b(CPUX86State *env)
{
    if (env->fpus & (~env->fpuc & FPUC_EM)) {
        env->fpus |= FPUS_SE | FPUS_B;
    } else {
        env->fpus &= ~(FPUS_SE | FPUS_B);
#if !defined(CONFIG_USER_ONLY)
        cpu_clear_ignne();
#endif
    }
}

static void fpu_set_exception(CPUX86State *env, int mask)
{
    env->fpus |= mask;
    if (env->fpus & (~env->fpuc & FPUC_EM)) {
        env->fpus |= FPUS_SE | FPUS_B;
    }
}

/*
 * IA-32 x87 stack fault (#IS) helpers (Intel SDM Vol. 1 Section 8.5.1.1).
 * Sets IE|SF and C1=1 (overflow) or C1=0 (underflow). Returns true when IE is
 * masked (CW.IM == 1) so the caller should write the masked indefinite result
 * and perform any stack push/pop; returns false when unmasked (CW.IM == 0) so
 * destination registers, memory, and TOP remain preserved.
 */
static __attribute__((noinline, cold)) bool
fpu_stack_fault(CPUX86State *env, bool is_overflow)
{
    if (is_overflow) {
        env->fpus |= 0x0200; /* C1 = 1: stack overflow */
    } else {
        env->fpus &= ~0x0200; /* C1 = 0: stack underflow */
    }
    fpu_set_exception(env, FPUS_IE | FPUS_SF);
    return (env->fpuc & FPUS_IE) != 0;
}

static __attribute__((noinline, cold)) void
fpu_stack_overflow_push(CPUX86State *env)
{
    if (fpu_stack_fault(env, true)) {
        int new_fpstt = (env->fpstt - 1) & 7;
        env->fpstt = new_fpstt;
        env->fpregs[new_fpstt].d = floatx80_default_nan(&env->fp_status);
        env->fptags[new_fpstt] = 0;
    }
}

static __attribute__((noinline, cold)) void
fpu_stack_underflow_dest(CPUX86State *env, int dest_slot, bool do_pop)
{
    if (fpu_stack_fault(env, false)) {
        env->fpregs[dest_slot].d = floatx80_default_nan(&env->fp_status);
        env->fptags[dest_slot] = 0;
        if (do_pop) {
            fpop(env);
        }
    }
}

static __attribute__((noinline, cold)) void
fpu_stack_fault_2out(CPUX86State *env, bool is_overflow)
{
    if (fpu_stack_fault(env, is_overflow)) {
        floatx80 qnan = floatx80_default_nan(&env->fp_status);
        int top = env->fpstt;
        int new_top = (top - 1) & 7;
        env->fpregs[top].d = qnan;
        env->fptags[top] = 0;
        env->fpstt = new_top;
        env->fpregs[new_top].d = qnan;
        env->fptags[new_top] = 0;
    }
}

static inline void fpu_push_val(CPUX86State *env, floatx80 val)
{
    int new_fpstt = (env->fpstt - 1) & 7;

    if (unlikely(env->fptags[new_fpstt] == 0)) {
        fpu_stack_overflow_push(env);
        return;
    }
    env->fpstt = new_fpstt;
    env->fpregs[new_fpstt].d = val;
    env->fptags[new_fpstt] = 0;
    env->fpus &= ~0x0200; /* C1 = 0 */
}

void cpu_init_fp_statuses(CPUX86State *env)
{
    /*
     * Initialise the non-runtime-varying fields of the various
     * float_status words to x86 behaviour. This must be called at
     * CPU reset because the float_status words are in the
     * "zeroed on reset" portion of the CPU state struct.
     * Fields in float_status that vary under guest control are set
     * via the codepath for setting that register, eg cpu_set_fpuc().
     */
    /*
     * Use x87 NaN propagation rules:
     * SNaN + QNaN => return the QNaN
     * two SNaNs => return the one with the larger significand, silenced
     * two QNaNs => return the one with the larger significand
     * SNaN and a non-NaN => return the SNaN, silenced
     * QNaN and a non-NaN => return the QNaN
     *
     * If we get down to comparing significands and they are the same,
     * return the NaN with the positive sign bit (if any).
     */
    set_float_2nan_prop_rule(float_2nan_prop_x87, &env->fp_status);
    /*
     * Intel SDM Vol. 1 Section 4.8.3.5 "Operating on SNaNs and QNaNs":
     * For SSE/SSE2 binary floating-point instructions, when both operands
     * are NaNs, the first (destination) operand's NaN is returned (quietened
     * if SNaN), which is float_2nan_prop_ab.
     *
     * mmx_status is used only for AMD 3DNow! instructions; keep its rule
     * unchanged.
     */
    set_float_2nan_prop_rule(float_2nan_prop_x87, &env->mmx_status);
    set_float_2nan_prop_rule(float_2nan_prop_ab, &env->sse_status);
    /*
     * Only SSE has multiply-add instructions. In the SDM Section 14.5.2
     * "Fused-Multiply-ADD (FMA) Numeric Behavior" the NaN handling is
     * specified -- for 0 * inf + NaN the input NaN is selected, and if
     * there are multiple input NaNs they are selected in the order a, b, c.
     * We also do not raise Invalid for the 0 * inf + (Q)NaN case.
     */
    set_float_infzeronan_rule(float_infzeronan_dnan_never |
                              float_infzeronan_suppress_invalid,
                              &env->sse_status);
    set_float_3nan_prop_rule(float_3nan_prop_abc, &env->sse_status);
    /* Default NaN: sign bit set, most significant frac bit set */
    set_float_default_nan_pattern(0b11000000, &env->fp_status);
    set_float_default_nan_pattern(0b11000000, &env->mmx_status);
    set_float_default_nan_pattern(0b11000000, &env->sse_status);
    /*
     * x86 does flush-to-zero detection after rounding (the SDM
     * section 10.2.3.3 on the FTZ bit of MXCSR says that we flush
     * when we detect underflow, which x86 does after rounding).
     */
    set_float_ftz_detection(float_ftz_after_rounding, &env->fp_status);
    set_float_ftz_detection(float_ftz_after_rounding, &env->mmx_status);
    set_float_ftz_detection(float_ftz_after_rounding, &env->sse_status);
}

static inline int save_exception_flags(CPUX86State *env)
{
    int old_flags = get_float_exception_flags(&env->fp_status);
    set_float_exception_flags(0, &env->fp_status);
    return old_flags;
}

static void fpu_raise_softfloat_flags(CPUX86State *env, int new_flags)
{
    if (new_flags & float_flag_round_up) {
        env->fpus |= 0x0200; /* C1 = 1 (rounded up) */
    }
    fpu_set_exception(env,
                      ((new_flags & float_flag_invalid ? FPUS_IE : 0) |
                       (new_flags & float_flag_divbyzero ? FPUS_ZE : 0) |
                       (new_flags & float_flag_overflow ? FPUS_OE : 0) |
                       (new_flags & float_flag_underflow ? FPUS_UE : 0) |
                       (new_flags & float_flag_inexact ? FPUS_PE : 0) |
                       (new_flags & float_flag_input_denormal_used ? FPUS_DE : 0)));
}

static void merge_exception_flags(CPUX86State *env, int old_flags)
{
    int new_flags = get_float_exception_flags(&env->fp_status);
    set_float_exception_flags(old_flags | (new_flags & ~float_flag_round_up),
                              &env->fp_status);
    fpu_raise_softfloat_flags(env, new_flags);
}

static inline bool fx_is_denorm_or_pseudodenorm(floatx80 x)
{
    return (x.high & 0x7fff) == 0 && x.low != 0;
}

static inline bool fx_is_nan_or_invalid(CPUX86State *env, floatx80 x)
{
    return floatx80_invalid_encoding(x, &env->fp_status) ||
           floatx80_is_any_nan(x);
}

/*
 * Intel SDM Vol. 1 Table 4-7 x87 two-NaN propagation rule (mirrors
 * softfloat's float_2nan_prop_x87 for instructions handled outside softfloat):
 *   - SNaN + QNaN -> QNaN (with IE raised)
 *   - two SNaNs or two QNaNs -> larger significand; on tie, positive sign wins
 *   - single NaN -> that NaN (silenced if SNaN, with IE raised)
 */
static floatx80 floatx80_pick_nan_x87(floatx80 a, floatx80 b, float_status *s)
{
    bool a_nan = floatx80_is_any_nan(a);
    bool b_nan = floatx80_is_any_nan(b);
    bool a_snan = a_nan && floatx80_is_signaling_nan(a, s);
    bool b_snan = b_nan && floatx80_is_signaling_nan(b, s);
    floatx80 ret;

    if (a_snan || b_snan) {
        float_raise(float_flag_invalid, s);
    }
    if (a_nan && !b_nan) {
        ret = a;
    } else if (!a_nan && b_nan) {
        ret = b;
    } else if (a_snan && !b_snan) {
        ret = b;
    } else if (!a_snan && b_snan) {
        ret = a;
    } else if (a.low > b.low) {
        ret = a;
    } else if (b.low > a.low) {
        ret = b;
    } else {
        ret = ((a.high & 0x8000) == 0) ? a : b;
    }
    return floatx80_silence_nan(ret, s);
}

/*
 * Check for unmasked pre-computation x87 exceptions (#I, #Z, #D in priority
 * order). Per IA-32 SDM Vol. 1 section 8.5, when any of these is unmasked,
 * the destination operand and stack pointer are preserved and only the
 * highest-priority unmasked pre-computation flag (without PE/OE/UE) is raised.
 */
static inline bool fx_unmasked_pre_excp(CPUX86State *env, int new_flags,
                                        int *out_flags)
{
    if (unlikely((env->fpuc & (FPUS_IE | FPUS_ZE | FPUS_DE)) !=
                 (FPUS_IE | FPUS_ZE | FPUS_DE))) {
        if ((new_flags & float_flag_invalid) && !(env->fpuc & FPUS_IE)) {
            *out_flags = float_flag_invalid;
            return true;
        }
        if ((new_flags & float_flag_divbyzero) && !(env->fpuc & FPUS_ZE)) {
            *out_flags = float_flag_divbyzero;
            return true;
        }
        if ((new_flags & float_flag_input_denormal_used) &&
            !(env->fpuc & FPUS_DE)) {
            *out_flags = float_flag_input_denormal_used;
            return true;
        }
    }
    return false;
}

static inline void fx_enable_unmasked_rebias(CPUX86State *env)
{
    if (unlikely((env->fpuc & (FPUS_OE | FPUS_UE)) != (FPUS_OE | FPUS_UE))) {
        set_float_rebias_overflow(!(env->fpuc & FPUS_OE), &env->fp_status);
        set_float_rebias_underflow(!(env->fpuc & FPUS_UE), &env->fp_status);
    }
}

static inline void fx_disable_rebias(CPUX86State *env)
{
    set_float_rebias_overflow(false, &env->fp_status);
    set_float_rebias_underflow(false, &env->fp_status);
}


/*
 * XP fork (T13a / T13e-F1): host x87 fast path.
 *
 * x86-64 hosts have a real x87 unit with exactly the guest's semantics, so for
 * normal finite and +/-0.0 operands (non-zero normal divisor for division) we
 * run add/sub/mul/div/sqrt and normal float32/float64 stores directly in-place
 * on &ST(i) instead of softfloat. Denormal, NaN, infinity and unnormal inputs,
 * division by zero, out-of-range stores, any guest-unmasked exception, and the
 * reserved precision value fall back to cold softfloat helpers.
 *
 * Exception flags: host SW flags (bits 0..5) are sticky and accumulate across
 * fast-path ops while all guest exceptions are masked (fpuc & 0x3f == 0x3f).
 * Instead of running fnstsw + fpu_set_exception after every operation, we mark
 * hx87.sw_dirty = true and merge host SW lazily at guest-observable sync points
 * (fnstsw, fldcw, fwait, fstenv/fsave, fxsave/xsave, cpu_exec_exit, vmstate,
 * gdbstub, or owner switch). Whenever the guest clears/loads its exception
 * flags (fnclex, fninit, fldenv, frstor, fxrstor, reset, vmstate load),
 * x86_hx87_flags_changed() clears hx87.sw_dirty and bumps hx87_epoch so host
 * threads discard stale bits and run fnclex lazily on next fast-path entry.
 */
typedef struct HostX87 {
    CPUX86State *owner;     /* guest CPU whose flags the host SW currently tracks */
    uint32_t epoch;
    uint16_t cw;            /* host control word currently loaded (when cw_valid) */
    bool sw_dirty;          /* host SW has exception bits not yet merged into owner->fpus */
    bool cw_valid;          /* false until fldcw loads cw in the current exec epoch */
} HostX87;

static __thread HostX87 hx87;
static uint32_t hx87_epoch_gen;
/*
 * Independent floating-point fast-path controls:
 *   Y2KBOX_NO_HX87=1      disables native host-x87 fast paths ONLY
 *                         (legacy XPQEMU_NO_HX87=1 is honored as an x87-only
 *                         fallback when Y2KBOX_NO_HX87 is unset).
 *   Y2KBOX_NO_HX87_JIT=1  disables only the 30-op host-x87 JIT trampolines
 *                         while leaving C-helper host-x87 and SSE2 active.
 *   Y2KBOX_NO_SSE_FAST=1  disables native host-SSE2 fast paths ONLY.
 *   Y2KBOX_FP_PATH_STATS=1 enables opt-in execution-path counters printed on
 *                         process exit (to Y2KBOX_FP_PATH_STATS_FILE or stderr)
 *                         so tests can verify which path actually executed.
 */
static bool hx87_off;
static bool hx87_jit_off;
static bool hx87_jit_active;
static bool sse_fast_off;
static bool hsse_jit_off;
static bool hsse_jit_active;
static bool fp_path_stats_on;
static uint64_t fp_hx87_fast_hits;
static uint64_t fp_hx87_jit_fast_hits;
static uint64_t fp_hx87_soft_hits;
static uint64_t fp_sse_fast_hits;
static uint64_t fp_hsse_jit_fast_hits;
static uint64_t fp_sse_soft_hits;

static bool fp_env_flag_enabled(const char *val)
{
    if (!val || val[0] == '\0') {
        return false;
    }
    if (strcmp(val, "0") == 0 ||
        g_ascii_strcasecmp(val, "false") == 0 ||
        g_ascii_strcasecmp(val, "no") == 0 ||
        g_ascii_strcasecmp(val, "off") == 0) {
        return false;
    }
    return true;
}

static void fp_path_stats_report(void)
{
    const char *path;
    FILE *fp = stderr;
    bool close_fp = false;

    if (!fp_path_stats_on) {
        return;
    }
    path = getenv("Y2KBOX_FP_PATH_STATS_FILE");
    if (path && path[0] != '\0') {
        FILE *f = fopen(path, "w");
        if (f) {
            fp = f;
            close_fp = true;
        }
    }
    fprintf(fp,
            "Y2KBOX_FP_PATH_STATS hx87_enabled=%d sse_fast_enabled=%d "
            "hx87_fast=%" PRIu64 " hx87_soft=%" PRIu64 " "
            "sse_fast=%" PRIu64 " sse_soft=%" PRIu64 " "
            "hx87_jit_enabled=%d hx87_jit_fast=%" PRIu64 " "
            "hsse_jit_enabled=%d hsse_jit_fast=%" PRIu64 "\n",
            hx87_off ? 0 : 1,
            sse_fast_off ? 0 : 1,
            qatomic_read(&fp_hx87_fast_hits),
            qatomic_read(&fp_hx87_soft_hits),
            qatomic_read(&fp_sse_fast_hits),
            qatomic_read(&fp_sse_soft_hits),
            hx87_jit_active ? 1 : 0,
            qatomic_read(&fp_hx87_jit_fast_hits),
            hsse_jit_active ? 1 : 0,
            qatomic_read(&fp_hsse_jit_fast_hits));
    fflush(fp);
    if (close_fp) {
        fclose(fp);
    }
}

static inline void fp_note_hx87_fast(void)
{
    if (unlikely(fp_path_stats_on)) {
        qatomic_inc(&fp_hx87_fast_hits);
    }
}

static inline void fp_note_hx87_soft(void)
{
    if (unlikely(fp_path_stats_on)) {
        qatomic_inc(&fp_hx87_soft_hits);
    }
}

static inline void fp_note_sse_fast(void)
{
    if (unlikely(fp_path_stats_on)) {
        qatomic_inc(&fp_sse_fast_hits);
    }
}

static inline void fp_note_sse_soft(void)
{
    if (unlikely(fp_path_stats_on)) {
        qatomic_inc(&fp_sse_soft_hits);
    }
}

static uint32_t hx87_jit_mask = HX87_JIT_GRP_ALL;
static int try_fst_diag_mode;
static int try_fst_diag_logs;
#if !defined(CONFIG_USER_ONLY)
static int fstl_store_diag_logs;
static int fstl_mmio_diag_logs;
static int fstl_xpage_diag_logs;
#endif

bool x86_hx87_jit_enabled(void)
{
    return !hx87_off && !hx87_jit_off;
}

bool x86_hx87_jit_group_enabled(unsigned int group_bit)
{
    return !hx87_off && !hx87_jit_off &&
           group_bit < 32 && (hx87_jit_mask & (1U << group_bit)) != 0;
}

int x86_try_fst_diag(void)
{
    return try_fst_diag_mode;
}

void x86_hx87_jit_set_active(bool active)
{
    hx87_jit_active = active;
}

void x86_hx87_jit_get_stats_ptrs(uint64_t **fast_hits_ptr,
                                 uint64_t **jit_fast_hits_ptr)
{
    if (fp_path_stats_on) {
        *fast_hits_ptr = &fp_hx87_fast_hits;
        *jit_fast_hits_ptr = &fp_hx87_jit_fast_hits;
    } else {
        *fast_hits_ptr = NULL;
        *jit_fast_hits_ptr = NULL;
    }
}

bool x86_hsse_jit_enabled(void)
{
    return !sse_fast_off && !hsse_jit_off;
}

void x86_hsse_jit_set_active(bool active)
{
    hsse_jit_active = active;
}

void x86_hsse_jit_get_stats_ptrs(uint64_t **fast_hits_ptr,
                                 uint64_t **jit_fast_hits_ptr)
{
    if (fp_path_stats_on) {
        *fast_hits_ptr = &fp_sse_fast_hits;
        *jit_fast_hits_ptr = &fp_hsse_jit_fast_hits;
    } else {
        *fast_hits_ptr = NULL;
        *jit_fast_hits_ptr = NULL;
    }
}

static void __attribute__((constructor)) hx87_init(void)
{
    const char *no_hx87 = getenv("Y2KBOX_NO_HX87");
    const char *no_hx87_jit = getenv("Y2KBOX_NO_HX87_JIT");
    const char *jit_mask_env = getenv("Y2KBOX_HX87_JIT_MASK");
    const char *try_fst_diag_env = getenv("Y2KBOX_TRY_FST_DIAG");
    const char *no_sse = getenv("Y2KBOX_NO_SSE_FAST");
    const char *no_hsse_jit = getenv("Y2KBOX_NO_HSSE_JIT");
    const char *stats = getenv("Y2KBOX_FP_PATH_STATS");

    QEMU_BUILD_BUG_ON(offsetof(floatx80, low) != 0 ||
                      offsetof(floatx80, high) != 8);
    if (no_hx87 != NULL) {
        hx87_off = fp_env_flag_enabled(no_hx87);
    } else {
        hx87_off = fp_env_flag_enabled(getenv("XPQEMU_NO_HX87"));
    }
    hx87_jit_off = fp_env_flag_enabled(no_hx87_jit);
    if (jit_mask_env != NULL && jit_mask_env[0] != '\0') {
        char *end = NULL;
        unsigned long val = strtoul(jit_mask_env, &end, 0);
        if (end != jit_mask_env && *end == '\0') {
            hx87_jit_mask = (uint32_t)(val & HX87_JIT_GRP_ALL);
            fprintf(stderr, "y2kbox: Y2KBOX_HX87_JIT_MASK=0x%03x\n",
                    hx87_jit_mask);
        } else {
            fprintf(stderr, "y2kbox: ignoring invalid Y2KBOX_HX87_JIT_MASK=%s\n",
                    jit_mask_env);
        }
    }
    if (try_fst_diag_env != NULL && try_fst_diag_env[0] != '\0') {
        char *end = NULL;
        unsigned long val = strtoul(try_fst_diag_env, &end, 0);
        if (end != try_fst_diag_env && *end == '\0' && val <= 19) {
            try_fst_diag_mode = (int)val;
            fprintf(stderr, "y2kbox: Y2KBOX_TRY_FST_DIAG=%d\n",
                    try_fst_diag_mode);
        } else {
            fprintf(stderr, "y2kbox: ignoring invalid Y2KBOX_TRY_FST_DIAG=%s\n",
                    try_fst_diag_env);
        }
    }
    sse_fast_off = fp_env_flag_enabled(no_sse);
    hsse_jit_off = fp_env_flag_enabled(no_hsse_jit);
    fp_path_stats_on = fp_env_flag_enabled(stats);
    if (fp_path_stats_on) {
        atexit(fp_path_stats_report);
    }
}

void x86_hx87_flags_changed(CPUX86State *env)
{
    env->hx87_sw_dirty = 0;
    env->hx87_epoch = qatomic_fetch_inc(&hx87_epoch_gen) + 1;
    if (hx87.owner == env) {
        hx87.sw_dirty = false;
    }
}

void x86_hx87_invalidate_cw(void)
{
    hx87.cw_valid = false;
}

void x86_hx87_sync_sw(CPUX86State *env)
{
    env->hx87_sw_dirty = 0;
    if (likely(!hx87.sw_dirty) || hx87.owner != env) {
        return;
    }
    hx87.sw_dirty = false;
    if (hx87.epoch == env->hx87_epoch) {
        uint16_t sw;
        asm volatile("fnstsw %0" : "=a"(sw));
        fpu_set_exception(env, sw & 0x3f);
    }
}

static inline void x86_hx87_peek_sw(CPUX86State *env)
{
    env->hx87_sw_dirty = 0;
    if (hx87.sw_dirty && hx87.owner == env) {
        hx87.sw_dirty = false;
        if (likely(hx87.epoch == env->hx87_epoch)) {
            uint16_t sw;
            asm volatile("fnstsw %0" : "=a"(sw));
            fpu_set_exception(env, sw & 0x3f);
        }
    }
}

/*
 * Invariant: env->hx87_sw_dirty == 1 iff on the current host thread:
 *   !hx87_off, hx87.owner == env, hx87.epoch == env->hx87_epoch,
 *   hx87.sw_dirty == true, hx87.cw_valid == true, (env->fpuc & 0x3f) == 0x3f,
 *   (env->fpuc & 0x300) != 0x100, and hx87.cw == ((env->fpuc & 0xf00) | 0x3f).
 *
 * Cleared whenever env->fpuc changes (cpu_set_fpuc), exception flags are
 * cleared/loaded (x86_hx87_flags_changed), host SW is synced (x86_hx87_sync_sw
 * / cpu_exec_exit / cpu_exec_longjmp_cleanup), or another vCPU claims this host
 * thread's x87 unit.
 *
 * hx87.cw_valid starts false on every thread (Windows x64 UCRT threads start
 * with FPUCW 0x027F rather than 0x037F) and is invalidated on cpu_exec_enter,
 * cpu_exec_exit, and cpu_exec_longjmp_cleanup because Windows x64 longjmp
 * restores _JUMP_BUFFER.FpCsr and external host code may alter host FPUCW.
 */
static __attribute__((noinline, cold)) bool
hx87_prepare_cold(CPUX86State *env)
{
    uint16_t fpuc = env->fpuc;
    uint16_t want;
    uint32_t ep;

    if (unlikely(hx87_off || (fpuc & 0x3f) != 0x3f || (fpuc & 0x300) == 0x100)) {
        return false;                       /* unmasked exception or reserved precision: softfloat */
    }
    want = (fpuc & 0xf00) | 0x3f;
    ep = env->hx87_epoch;
    if (hx87.owner != env || hx87.epoch != ep) {
        if (hx87.owner != NULL) {
            hx87.owner->hx87_sw_dirty = 0;
            if (hx87.sw_dirty && hx87.epoch == hx87.owner->hx87_epoch) {
                uint16_t sw;
                asm volatile("fnstsw %0" : "=a"(sw));
                fpu_set_exception(hx87.owner, sw & 0x3f);
            }
        }
        asm volatile("fnclex");
        hx87.owner = env;
        hx87.epoch = ep;
    }
    if (!hx87.cw_valid || hx87.cw != want) {
        asm volatile("fldcw %0" : : "m"(want));
        hx87.cw = want;
        hx87.cw_valid = true;
    }
    hx87.sw_dirty = true;
    env->hx87_sw_dirty = 1;
    return true;
}

static inline bool hx87_prepare(CPUX86State *env)
{
    if (likely(env->hx87_sw_dirty)) {
        return true;
    }
    return hx87_prepare_cold(env);
}

static inline bool fx_normal(floatx80 v)
{
    return (uint16_t)((v.high & 0x7fff) - 1) < 0x7ffe && (int64_t)v.low < 0;
}

static inline bool fx_normal_or_zero(floatx80 v)
{
    uint16_t e = v.high & 0x7fff;

    return ((uint16_t)(e - 1) < 0x7ffe && (int64_t)v.low < 0) ||
           (e == 0 && v.low == 0);
}

static inline bool fx_f64_normal(uint64_t i)
{
    return (uint64_t)((i << 1) - (1ULL << 53)) < (0x7feULL << 53);
}

static inline bool fx_f64_noz(uint64_t i)
{
    uint64_t a = i << 1;

    return (uint64_t)(a - (1ULL << 53)) < (0x7feULL << 53) || a == 0;
}

static inline bool fx_f32_normal(uint32_t i)
{
    return (uint32_t)((i << 1) - (1U << 24)) < (0xfeU << 24);
}

static inline bool fx_f32_noz(uint32_t i)
{
    uint32_t a = i << 1;

    return (uint32_t)(a - (1U << 24)) < (0xfeU << 24) || a == 0;
}

enum { HX_ADD, HX_SUB, HX_SUBR, HX_MUL, HX_DIV, HX_DIVR };

/*
 * Real x87 loads (fld m32/m64) are exact: precision control affects arithmetic only. Upstream's
 * float{32,64}_to_floatx80 round to the status precision (24/53-bit PC => wrong value + spurious
 * inexact), which matters for XP (Direct3D runs with 24-bit PC). Convert with full precision.
 */
static floatx80 fx_exact_conv64(CPUX86State *env, float64 f)
{
    float_status st = env->fp_status;
    floatx80 r;

    st.floatx80_rounding_precision = floatx80_precision_x;
    st.float_exception_flags = 0;
    r = float64_to_floatx80(f, &st);
    float_raise(st.float_exception_flags, &env->fp_status);
    return r;
}

static floatx80 fx_exact_conv32(CPUX86State *env, float32 f)
{
    float_status st = env->fp_status;
    floatx80 r;

    st.floatx80_rounding_precision = floatx80_precision_x;
    st.float_exception_flags = 0;
    r = float32_to_floatx80(f, &st);
    float_raise(st.float_exception_flags, &env->fp_status);
    return r;
}

/* exact, flag-free conversions for normal and zero inputs (integer only) */
static inline floatx80 fx_ld64_noz(uint64_t i)
{
    uint32_t e = (i >> 52) & 0x7ff;
    floatx80 r;

    if (likely(e != 0)) {
        r.low = (1ULL << 63) | ((i & 0xfffffffffffffULL) << 11);
        r.high = ((i >> 63) << 15) | (e - 1023 + 16383);
    } else {
        r.low = 0;
        r.high = (i >> 63) << 15;
    }
    return r;
}

static inline floatx80 fx_ld32_noz(uint32_t i)
{
    uint32_t e = (i >> 23) & 0xff;
    floatx80 r;

    if (likely(e != 0)) {
        r.low = (1ULL << 63) | ((uint64_t)(i & 0x7fffff) << 40);
        r.high = ((i >> 31) << 15) | (e - 127 + 16383);
    } else {
        r.low = 0;
        r.high = (i >> 31) << 15;
    }
    return r;
}

static inline floatx80 fx_from_i32(int32_t val)
{
    floatx80 r;
    uint32_t neg;
    uint32_t mag;
    int lz;

    if (val == 0) {
        r.low = 0;
        r.high = 0;
        return r;
    }
    neg = (uint32_t)val >> 31;
    mag = neg ? (0U - (uint32_t)val) : (uint32_t)val;
    lz = __builtin_clz(mag);
    r.low = (uint64_t)mag << (lz + 32);
    r.high = (neg << 15) | (uint16_t)(16383 + 31 - lz);
    return r;
}

static __attribute__((noinline, cold)) bool
fx_arith_slow(CPUX86State *env, int op, floatx80 *res,
              const floatx80 *a, const floatx80 *b)
{
    int old_flags = save_exception_flags(env);
    floatx80 va = *a;
    floatx80 vb = *b;
    floatx80 out;
    int new_flags, pre_flags;

    fx_enable_unmasked_rebias(env);
    switch (op) {
    case HX_ADD:
        out = floatx80_add(va, vb, &env->fp_status);
        break;
    case HX_SUB:
        out = floatx80_sub(va, vb, &env->fp_status);
        break;
    case HX_MUL:
        out = floatx80_mul(va, vb, &env->fp_status);
        break;
    default:
        out = floatx80_div(va, vb, &env->fp_status);
        break;
    }
    fx_disable_rebias(env);
    new_flags = get_float_exception_flags(&env->fp_status);
    if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
        set_float_exception_flags(pre_flags, &env->fp_status);
        merge_exception_flags(env, old_flags);
        return false;
    }
    *res = out;
    merge_exception_flags(env, old_flags);
    return true;
}

static inline bool fx_arith_do(CPUX86State *env, int op, floatx80 *res,
                               const floatx80 *a, const floatx80 *b)
{
    bool ok = (op == HX_DIV)
        ? (fx_normal_or_zero(*a) && fx_normal(*b))
        : (fx_normal_or_zero(*a) && fx_normal_or_zero(*b));

    if (likely(ok && hx87_prepare(env))) {
        uint16_t sw;
        fp_note_hx87_fast();
        switch (op) {
        case HX_ADD:
            asm volatile("fldt %[b]\n\tfldt %[a]\n\tfaddp %%st, %%st(1)\n\tfnstsw %[sw]\n\tfstpt %[r]"
                         : [r] "=m"(*res), [sw] "=a"(sw) : [a] "m"(*a), [b] "m"(*b) : "st", "st(1)");
            break;
        case HX_SUB:
            asm volatile("fldt %[b]\n\tfldt %[a]\n\tfsubp %%st, %%st(1)\n\tfnstsw %[sw]\n\tfstpt %[r]"
                         : [r] "=m"(*res), [sw] "=a"(sw) : [a] "m"(*a), [b] "m"(*b) : "st", "st(1)");
            break;
        case HX_MUL:
            asm volatile("fldt %[b]\n\tfldt %[a]\n\tfmulp %%st, %%st(1)\n\tfnstsw %[sw]\n\tfstpt %[r]"
                         : [r] "=m"(*res), [sw] "=a"(sw) : [a] "m"(*a), [b] "m"(*b) : "st", "st(1)");
            break;
        default:
            asm volatile("fldt %[b]\n\tfldt %[a]\n\tfdivp %%st, %%st(1)\n\tfnstsw %[sw]\n\tfstpt %[r]"
                         : [r] "=m"(*res), [sw] "=a"(sw) : [a] "m"(*a), [b] "m"(*b) : "st", "st(1)");
            break;
        }
        env->fpus = (env->fpus & ~0x0200) | (sw & 0x0200);
        return true;
    }
    env->fpus &= ~0x0200; /* C1 = 0 */
    fp_note_hx87_soft();
    return fx_arith_slow(env, op, res, a, b);
}

/*
 * Convert an IEEE binary64/binary32 memory operand to floatx80 for x87 memory
 * arithmetic (FADD/FSUB/FSUBR/FMUL/FDIV/FDIVR m32/m64) without prematurely
 * silencing an SNaN. Real x87 hardware passes the memory operand's SNaN class
 * into the binary op so NaN propagation follows Intel SDM Table 4-7 (QNaN +
 * SNaN -> QNaN; two SNaNs -> larger significand silenced; unnormal + SNaN ->
 * QNaN Indefinite) and raises #IA inside the operation itself.
 */
static inline floatx80 fx_arith_conv64_raw_nan(uint64_t val,
                                               float_status *conv_st)
{
    uint32_t e = (val >> 52) & 0x7ff;
    uint64_t frac = val & 0x000fffffffffffffULL;

    if (unlikely(e == 0x7ff && frac != 0)) {
        floatx80 r;
        r.high = ((val >> 63) << 15) | 0x7fff;
        r.low = (1ULL << 63) | (frac << 11);
        return r;
    }
    return float64_to_floatx80(make_float64(val), conv_st);
}

static inline floatx80 fx_arith_conv32_raw_nan(uint32_t val,
                                               float_status *conv_st)
{
    uint32_t e = (val >> 23) & 0xff;
    uint32_t frac = val & 0x007fffffU;

    if (unlikely(e == 0xff && frac != 0)) {
        floatx80 r;
        r.high = ((val >> 31) << 15) | 0x7fff;
        r.low = (1ULL << 63) | ((uint64_t)frac << 40);
        return r;
    }
    return float32_to_floatx80(make_float32(val), conv_st);
}

static __attribute__((noinline, cold)) void
fx_arith_m64_slow(CPUX86State *env, int op, uint64_t val)
{
    int old_flags = save_exception_flags(env);
    float_status conv_st = env->fp_status;
    floatx80 va = ST0;
    floatx80 b, out;
    int conv_flags, new_flags, pre_flags;

    conv_st.floatx80_rounding_precision = floatx80_precision_x;
    conv_st.float_exception_flags = 0;
    b = fx_arith_conv64_raw_nan(val, &conv_st);
    conv_flags = conv_st.float_exception_flags;

    fx_enable_unmasked_rebias(env);
    switch (op) {
    case HX_ADD:
        out = floatx80_add(va, b, &env->fp_status);
        break;
    case HX_SUB:
        out = floatx80_sub(va, b, &env->fp_status);
        break;
    case HX_SUBR:
        out = floatx80_sub(b, va, &env->fp_status);
        break;
    case HX_MUL:
        out = floatx80_mul(va, b, &env->fp_status);
        break;
    case HX_DIV:
        out = floatx80_div(va, b, &env->fp_status);
        break;
    default:
        out = floatx80_div(b, va, &env->fp_status);
        break;
    }
    fx_disable_rebias(env);

    new_flags = get_float_exception_flags(&env->fp_status);
    if (conv_flags & float_flag_invalid) {
        new_flags |= float_flag_invalid;
    }
    if ((conv_flags & float_flag_input_denormal_used) &&
        !(new_flags & (float_flag_invalid | float_flag_divbyzero)) &&
        !fx_is_nan_or_invalid(env, va)) {
        new_flags |= float_flag_input_denormal_used;
    }
    if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
        set_float_exception_flags(pre_flags, &env->fp_status);
        merge_exception_flags(env, old_flags);
        return;
    }
    set_float_exception_flags(new_flags, &env->fp_status);
    ST0 = out;
    merge_exception_flags(env, old_flags);
}

static inline void fx_arith_m64(CPUX86State *env, int op, uint64_t val)
{
    floatx80 *a;
    bool ok;

    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_stack_underflow_dest(env, env->fpstt, false);
        return;
    }
    a = &ST0;
    if (op == HX_DIV) {
        ok = fx_normal_or_zero(*a) && fx_f64_normal(val);
    } else if (op == HX_DIVR) {
        ok = fx_normal(*a) && fx_f64_noz(val);
    } else {
        ok = fx_normal_or_zero(*a) && fx_f64_noz(val);
    }

    if (likely(ok && hx87_prepare(env))) {
        uint16_t sw;
        fp_note_hx87_fast();
        switch (op) {
        case HX_ADD:
            asm volatile("fldt %[a]\n\tfaddl %[b]\n\tfnstsw %[sw]\n\tfstpt %[a]"
                         : [a] "+m"(*a), [sw] "=a"(sw) : [b] "m"(val) : "st");
            break;
        case HX_SUB:
            asm volatile("fldt %[a]\n\tfsubl %[b]\n\tfnstsw %[sw]\n\tfstpt %[a]"
                         : [a] "+m"(*a), [sw] "=a"(sw) : [b] "m"(val) : "st");
            break;
        case HX_SUBR:
            asm volatile("fldt %[a]\n\tfsubrl %[b]\n\tfnstsw %[sw]\n\tfstpt %[a]"
                         : [a] "+m"(*a), [sw] "=a"(sw) : [b] "m"(val) : "st");
            break;
        case HX_MUL:
            asm volatile("fldt %[a]\n\tfmull %[b]\n\tfnstsw %[sw]\n\tfstpt %[a]"
                         : [a] "+m"(*a), [sw] "=a"(sw) : [b] "m"(val) : "st");
            break;
        case HX_DIV:
            asm volatile("fldt %[a]\n\tfdivl %[b]\n\tfnstsw %[sw]\n\tfstpt %[a]"
                         : [a] "+m"(*a), [sw] "=a"(sw) : [b] "m"(val) : "st");
            break;
        default:
            asm volatile("fldt %[a]\n\tfdivrl %[b]\n\tfnstsw %[sw]\n\tfstpt %[a]"
                         : [a] "+m"(*a), [sw] "=a"(sw) : [b] "m"(val) : "st");
            break;
        }
        env->fpus = (env->fpus & ~0x0200) | (sw & 0x0200);
        return;
    }
    env->fpus &= ~0x0200; /* C1 = 0 */
    fp_note_hx87_soft();
    fx_arith_m64_slow(env, op, val);
}

static __attribute__((noinline, cold)) void
fx_arith_m32_slow(CPUX86State *env, int op, uint32_t val)
{
    int old_flags = save_exception_flags(env);
    float_status conv_st = env->fp_status;
    floatx80 va = ST0;
    floatx80 b, out;
    int conv_flags, new_flags, pre_flags;

    conv_st.floatx80_rounding_precision = floatx80_precision_x;
    conv_st.float_exception_flags = 0;
    b = fx_arith_conv32_raw_nan(val, &conv_st);
    conv_flags = conv_st.float_exception_flags;

    fx_enable_unmasked_rebias(env);
    switch (op) {
    case HX_ADD:
        out = floatx80_add(va, b, &env->fp_status);
        break;
    case HX_SUB:
        out = floatx80_sub(va, b, &env->fp_status);
        break;
    case HX_SUBR:
        out = floatx80_sub(b, va, &env->fp_status);
        break;
    case HX_MUL:
        out = floatx80_mul(va, b, &env->fp_status);
        break;
    case HX_DIV:
        out = floatx80_div(va, b, &env->fp_status);
        break;
    default:
        out = floatx80_div(b, va, &env->fp_status);
        break;
    }
    fx_disable_rebias(env);

    new_flags = get_float_exception_flags(&env->fp_status);
    if (conv_flags & float_flag_invalid) {
        new_flags |= float_flag_invalid;
    }
    if ((conv_flags & float_flag_input_denormal_used) &&
        !(new_flags & (float_flag_invalid | float_flag_divbyzero)) &&
        !fx_is_nan_or_invalid(env, va)) {
        new_flags |= float_flag_input_denormal_used;
    }
    if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
        set_float_exception_flags(pre_flags, &env->fp_status);
        merge_exception_flags(env, old_flags);
        return;
    }
    set_float_exception_flags(new_flags, &env->fp_status);
    ST0 = out;
    merge_exception_flags(env, old_flags);
}

static inline void fx_arith_m32(CPUX86State *env, int op, uint32_t val)
{
    floatx80 *a;
    bool ok;

    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_stack_underflow_dest(env, env->fpstt, false);
        return;
    }
    a = &ST0;
    if (op == HX_DIV) {
        ok = fx_normal_or_zero(*a) && fx_f32_normal(val);
    } else if (op == HX_DIVR) {
        ok = fx_normal(*a) && fx_f32_noz(val);
    } else {
        ok = fx_normal_or_zero(*a) && fx_f32_noz(val);
    }

    if (likely(ok && hx87_prepare(env))) {
        uint16_t sw;
        fp_note_hx87_fast();
        switch (op) {
        case HX_ADD:
            asm volatile("fldt %[a]\n\tfadds %[b]\n\tfnstsw %[sw]\n\tfstpt %[a]"
                         : [a] "+m"(*a), [sw] "=a"(sw) : [b] "m"(val) : "st");
            break;
        case HX_SUB:
            asm volatile("fldt %[a]\n\tfsubs %[b]\n\tfnstsw %[sw]\n\tfstpt %[a]"
                         : [a] "+m"(*a), [sw] "=a"(sw) : [b] "m"(val) : "st");
            break;
        case HX_SUBR:
            asm volatile("fldt %[a]\n\tfsubrs %[b]\n\tfnstsw %[sw]\n\tfstpt %[a]"
                         : [a] "+m"(*a), [sw] "=a"(sw) : [b] "m"(val) : "st");
            break;
        case HX_MUL:
            asm volatile("fldt %[a]\n\tfmuls %[b]\n\tfnstsw %[sw]\n\tfstpt %[a]"
                         : [a] "+m"(*a), [sw] "=a"(sw) : [b] "m"(val) : "st");
            break;
        case HX_DIV:
            asm volatile("fldt %[a]\n\tfdivs %[b]\n\tfnstsw %[sw]\n\tfstpt %[a]"
                         : [a] "+m"(*a), [sw] "=a"(sw) : [b] "m"(val) : "st");
            break;
        default:
            asm volatile("fldt %[a]\n\tfdivrs %[b]\n\tfnstsw %[sw]\n\tfstpt %[a]"
                         : [a] "+m"(*a), [sw] "=a"(sw) : [b] "m"(val) : "st");
            break;
        }
        env->fpus = (env->fpus & ~0x0200) | (sw & 0x0200);
        return;
    }
    env->fpus &= ~0x0200; /* C1 = 0 */
    fp_note_hx87_soft();
    fx_arith_m32_slow(env, op, val);
}

static inline FloatRelation fx_cmp_noz_fast(floatx80 a, floatx80 b)
{
    uint16_t ae = a.high & 0x7fff;
    uint16_t be = b.high & 0x7fff;
    uint16_t as;
    uint16_t bs;

    if (ae == 0 && be == 0) {
        return float_relation_equal;
    }
    as = a.high >> 15;
    bs = b.high >> 15;
    if (ae == 0) {
        return bs ? float_relation_greater : float_relation_less;
    }
    if (be == 0) {
        return as ? float_relation_less : float_relation_greater;
    }
    if (as != bs) {
        return as ? float_relation_less : float_relation_greater;
    }
    if (ae != be) {
        return ((ae > be) ^ as) ? float_relation_greater : float_relation_less;
    }
    if (a.low != b.low) {
        return ((a.low > b.low) ^ as) ? float_relation_greater : float_relation_less;
    }
    return float_relation_equal;
}

static void fpu_raise_exception(CPUX86State *env, uintptr_t retaddr)
{
    if (env->cr[0] & CR0_NE_MASK) {
        raise_exception_ra(env, EXCP10_COPR, retaddr);
    }
#if !defined(CONFIG_USER_ONLY)
    else {
        fpu_check_raise_ferr_irq(env);
    }
#endif
}

static __attribute__((noinline, cold)) void
fx_flds_FT0_slow(CPUX86State *env, uint32_t val)
{
    int old_flags = save_exception_flags(env);
    union {
        float32 f;
        uint32_t i;
    } u;

    u.i = val;
    FT0 = fx_exact_conv32(env, u.f);
    merge_exception_flags(env, old_flags);
}

void HELPER(flds_FT0)(CPUX86State *env, uint32_t val)
{
    if (likely(!hx87_off && fx_f32_noz(val))) {
        FT0 = fx_ld32_noz(val);
        return;
    }
    fx_flds_FT0_slow(env, val);
}

static __attribute__((noinline, cold)) void
fx_fldl_FT0_slow(CPUX86State *env, uint64_t val)
{
    int old_flags = save_exception_flags(env);
    union {
        float64 f;
        uint64_t i;
    } u;

    u.i = val;
    FT0 = fx_exact_conv64(env, u.f);
    merge_exception_flags(env, old_flags);
}

void HELPER(fldl_FT0)(CPUX86State *env, uint64_t val)
{
    if (likely(!hx87_off && fx_f64_noz(val))) {
        FT0 = fx_ld64_noz(val);
        return;
    }
    fx_fldl_FT0_slow(env, val);
}

static FloatX80RoundPrec tmp_maximise_precision(float_status *st)
{
    FloatX80RoundPrec old = get_floatx80_rounding_precision(st);
    set_floatx80_rounding_precision(floatx80_precision_x, st);
    return old;
}

void HELPER(fildl_FT0)(CPUX86State *env, int32_t val)
{
    if (likely(!hx87_off)) {
        FT0 = fx_from_i32(val);
        return;
    }
    FloatX80RoundPrec old = tmp_maximise_precision(&env->fp_status);
    FT0 = int32_to_floatx80(val, &env->fp_status);
    set_floatx80_rounding_precision(old, &env->fp_status);
}

static __attribute__((noinline, cold)) void
fx_flds_ST0_slow(CPUX86State *env, uint32_t val)
{
    int old_flags;
    int new_fpstt = (env->fpstt - 1) & 7;
    union {
        float32 f;
        uint32_t i;
    } u;

    if (unlikely(env->fptags[new_fpstt] == 0)) {
        fpu_stack_overflow_push(env);
        return;
    }
    {
        floatx80 res;
        int new_flags, pre_flags;

        old_flags = save_exception_flags(env);
        u.i = val;
        res = fx_exact_conv32(env, u.f);
        new_flags = get_float_exception_flags(&env->fp_status);
        if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
            set_float_exception_flags(pre_flags, &env->fp_status);
            env->fpus &= ~0x0200; /* C1 = 0 */
            merge_exception_flags(env, old_flags);
            return;
        }
        env->fpregs[new_fpstt].d = res;
        env->fpstt = new_fpstt;
        env->fptags[new_fpstt] = 0; /* validate stack entry */
        env->fpus &= ~0x0200; /* C1 = 0 */
        merge_exception_flags(env, old_flags);
    }
}

void HELPER(flds_ST0)(CPUX86State *env, uint32_t val)
{
    int new_fpstt = (env->fpstt - 1) & 7;

    if (unlikely(env->fptags[new_fpstt] == 0)) {
        fpu_stack_overflow_push(env);
        return;
    }
    if (likely(!hx87_off && fx_f32_noz(val))) {
        env->fpregs[new_fpstt].d = fx_ld32_noz(val);
        env->fpstt = new_fpstt;
        env->fptags[new_fpstt] = 0; /* validate stack entry */
        env->fpus &= ~0x0200; /* C1 = 0 */
        return;
    }
    fx_flds_ST0_slow(env, val);
}

static __attribute__((noinline, cold)) void
fx_fldl_ST0_slow(CPUX86State *env, uint64_t val)
{
    int old_flags;
    int new_fpstt = (env->fpstt - 1) & 7;
    union {
        float64 f;
        uint64_t i;
    } u;

    if (unlikely(env->fptags[new_fpstt] == 0)) {
        fpu_stack_overflow_push(env);
        return;
    }
    {
        floatx80 res;
        int new_flags, pre_flags;

        old_flags = save_exception_flags(env);
        u.i = val;
        res = fx_exact_conv64(env, u.f);
        new_flags = get_float_exception_flags(&env->fp_status);
        if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
            set_float_exception_flags(pre_flags, &env->fp_status);
            env->fpus &= ~0x0200; /* C1 = 0 */
            merge_exception_flags(env, old_flags);
            return;
        }
        env->fpregs[new_fpstt].d = res;
        env->fpstt = new_fpstt;
        env->fptags[new_fpstt] = 0; /* validate stack entry */
        env->fpus &= ~0x0200; /* C1 = 0 */
        merge_exception_flags(env, old_flags);
    }
}

void HELPER(fldl_ST0)(CPUX86State *env, uint64_t val)
{
    int new_fpstt = (env->fpstt - 1) & 7;

    if (unlikely(env->fptags[new_fpstt] == 0)) {
        fpu_stack_overflow_push(env);
        return;
    }
    if (likely(!hx87_off && fx_f64_noz(val))) {
        env->fpregs[new_fpstt].d = fx_ld64_noz(val);
        env->fpstt = new_fpstt;
        env->fptags[new_fpstt] = 0; /* validate stack entry */
        env->fpus &= ~0x0200; /* C1 = 0 */
        return;
    }
    fx_fldl_ST0_slow(env, val);
}

void HELPER(fildl_ST0)(CPUX86State *env, int32_t val)
{
    int new_fpstt = (env->fpstt - 1) & 7;

    if (unlikely(env->fptags[new_fpstt] == 0)) {
        fpu_stack_overflow_push(env);
        return;
    }
    if (likely(!hx87_off)) {
        env->fpregs[new_fpstt].d = fx_from_i32(val);
        env->fpstt = new_fpstt;
        env->fptags[new_fpstt] = 0; /* validate stack entry */
        env->fpus &= ~0x0200; /* C1 = 0 */
        return;
    }
    FloatX80RoundPrec old = tmp_maximise_precision(&env->fp_status);

    env->fpregs[new_fpstt].d = int32_to_floatx80(val, &env->fp_status);
    env->fpstt = new_fpstt;
    env->fptags[new_fpstt] = 0; /* validate stack entry */
    env->fpus &= ~0x0200; /* C1 = 0 */

    set_floatx80_rounding_precision(old, &env->fp_status);
}

void HELPER(fildll_ST0)(CPUX86State *env, int64_t val)
{
    int new_fpstt = (env->fpstt - 1) & 7;
    FloatX80RoundPrec old;

    if (unlikely(env->fptags[new_fpstt] == 0)) {
        fpu_stack_overflow_push(env);
        return;
    }
    old = tmp_maximise_precision(&env->fp_status);
    env->fpregs[new_fpstt].d = int64_to_floatx80(val, &env->fp_status);
    env->fpstt = new_fpstt;
    env->fptags[new_fpstt] = 0; /* validate stack entry */
    env->fpus &= ~0x0200; /* C1 = 0 */

    set_floatx80_rounding_precision(old, &env->fp_status);
}

static __attribute__((noinline, cold)) void
fx_store32_slow(CPUX86State *env, target_ulong ptr, int do_pop, uintptr_t ra)
{
    int old_flags = save_exception_flags(env);
    union {
        float32 f;
        uint32_t i;
    } u;
    int new_flags, unm_suppress = 0;
    X86Access ac;

    /*
     * When UM=0, x87 raises #U on any tiny float32 result (including exact
     * float32 subnormals). Temporarily enabling rebias_underflow causes
     * SoftFloat to flag tininess unconditionally without affecting masked runs.
     */
    if (unlikely(!(env->fpuc & FPUS_UE))) {
        set_float_rebias_underflow(true, &env->fp_status);
    }
    u.f = floatx80_to_float32(ST0, &env->fp_status);
    set_float_rebias_underflow(false, &env->fp_status);

    /* IA-32 FST/FSTP m32 never raises #D on 80-bit denormals or pseudo-denormals. */
    new_flags = get_float_exception_flags(&env->fp_status) &
                ~float_flag_input_denormal_used;
    set_float_exception_flags(old_flags, &env->fp_status);

    if ((new_flags & float_flag_invalid) && !(env->fpuc & FPUS_IE)) {
        unm_suppress = float_flag_invalid;
    } else if ((new_flags & float_flag_overflow) && !(env->fpuc & FPUS_OE)) {
        unm_suppress = float_flag_overflow;
    } else if ((new_flags & float_flag_underflow) && !(env->fpuc & FPUS_UE)) {
        unm_suppress = float_flag_underflow;
    }

    if (unlikely(unm_suppress != 0)) {
        /* Unmasked #I/#O/#U on memory store: leave memory and stack unchanged. */
        env->fpus &= ~0x0200; /* C1 = 0 */
        float_raise(unm_suppress, &env->fp_status);
        fpu_raise_softfloat_flags(env, unm_suppress);
        return;
    }

    access_prepare(&ac, env, ptr, 4, MMU_DATA_STORE, ra);
    access_stl(&ac, ptr, u.i);
    if (do_pop) {
        fpop(env);
    }
    env->fpus &= ~0x0200; /* C1 = 0 */
    float_raise(new_flags & ~float_flag_round_up, &env->fp_status);
    fpu_raise_softfloat_flags(env, new_flags);
}

static void hx87_diag_check_state(CPUX86State *env, const char *name,
                                  uint32_t status, uint64_t got,
                                  uint64_t exp, bool bits_mismatch)
{
    unsigned int stt = env->fpstt & 7;
    const floatx80 *st0 = &env->fpregs[stt].d;
    bool is_zero = ((st0->high & 0x7fff) == 0 && st0->low == 0);
    uint16_t want_cw = (env->fpuc & 0xf00) | 0x3f;
    uint16_t host_cw = want_cw;
    bool bad_status = (status & ~0x0200U) != 0x10000U;
    bool bad_tag = env->fptags[stt] != 0;
    bool bad_fpuc = ((env->fpuc & 0x3f) != 0x3f) ||
                    ((env->fpuc & 0x300) == 0x100);
    bool bad_state;

#if defined(__x86_64__)
    asm volatile("fnstcw %0" : "=m"(host_cw));
#endif
    if (is_zero) {
        bad_state = bad_tag || bad_status;
    } else {
        bad_state = !env->hx87_sw_dirty || !hx87.sw_dirty ||
                    hx87.owner != env || hx87.epoch != env->hx87_epoch ||
                    !hx87.cw_valid || hx87.cw != want_cw ||
                    host_cw != want_cw || bad_fpuc || bad_tag || bad_status;
    }

    if (unlikely(bad_state || bits_mismatch)) {
        int n = qatomic_fetch_inc(&try_fst_diag_logs);
        if (n < 32) {
            const floatx80 *p = &env->fpregs[stt].d;
            fprintf(stderr,
                    "y2kbox: TRY_FST_DIAG %s mismatch #%d: "
                    "bits=%d state=%d got=0x%016" PRIx64 " exp=0x%016" PRIx64 " "
                    "st0=%04x:%016" PRIx64 " tag=%u status=0x%x "
                    "fpuc=0x%04x want_cw=0x%04x cached_cw=0x%04x host_cw=0x%04x "
                    "env_dirty=%u tls_dirty=%d owner_ok=%d epoch_ok=%d cw_valid=%d\n",
                    name, n + 1, bits_mismatch ? 1 : 0, bad_state ? 1 : 0,
                    got, exp, (unsigned)p->high, p->low,
                    (unsigned)env->fptags[stt], status,
                    (unsigned)env->fpuc, (unsigned)want_cw,
                    (unsigned)hx87.cw, (unsigned)host_cw,
                    (unsigned)env->hx87_sw_dirty, hx87.sw_dirty ? 1 : 0,
                    hx87.owner == env ? 1 : 0,
                    hx87.epoch == env->hx87_epoch ? 1 : 0,
                    hx87.cw_valid ? 1 : 0);
            fflush(stderr);
        }
    }
}

void HELPER(hx87_check_fsts)(CPUX86State *env, uint32_t got, uint32_t status)
{
    unsigned int stt = env->fpstt & 7;
    int old_flags = get_float_exception_flags(&env->fp_status);
    union {
        float32 f;
        uint32_t i;
    } u;

    u.f = floatx80_to_float32(env->fpregs[stt].d, &env->fp_status);
    set_float_exception_flags(old_flags, &env->fp_status);
    hx87_diag_check_state(env, "fsts", status, got, u.i, got != u.i);
}

void HELPER(hx87_check_fstl)(CPUX86State *env, uint64_t got, uint32_t status)
{
    unsigned int stt = env->fpstt & 7;
    int old_flags = get_float_exception_flags(&env->fp_status);
    union {
        float64 f;
        uint64_t i;
    } u;

    u.f = floatx80_to_float64(env->fpregs[stt].d, &env->fp_status);
    set_float_exception_flags(old_flags, &env->fp_status);
    hx87_diag_check_state(env, "fstl", status, got, u.i, got != u.i);
}

void HELPER(hx87_fstl_finish)(CPUX86State *env, uint32_t status, int do_pop)
{
    if (do_pop) {
        fpop(env);
    }
    env->fpus = (env->fpus & ~0x0200) | (status & 0x0200);
}

void HELPER(hx87_fstl_store)(CPUX86State *env, target_ulong ptr, uint64_t res)
{
    X86Access ac;

    access_prepare(&ac, env, ptr, 8, MMU_DATA_STORE, GETPC());
    access_stq(&ac, ptr, res);
}

void HELPER(hx87_fstl_commit)(CPUX86State *env, target_ulong ptr, uint64_t res,
                              uint32_t status, int do_pop)
{
    X86Access ac;

    access_prepare(&ac, env, ptr, 8, MMU_DATA_STORE, GETPC());
    access_stq(&ac, ptr, res);
    if (do_pop) {
        fpop(env);
    }
    env->fpus = (env->fpus & ~0x0200) | (status & 0x0200);
}

void HELPER(hx87_fstl_verify_store)(CPUX86State *env, target_ulong ptr,
                                    uint64_t exp, int mem_index)
{
#if !defined(CONFIG_USER_ONLY)
    int cur_mmu = cpu_mmu_index(env_cpu(env), false);
    vaddr rem = -(ptr | TARGET_PAGE_MASK);

    if (unlikely(cur_mmu != mem_index)) {
        int n = qatomic_fetch_inc(&fstl_store_diag_logs);
        if (n < 32) {
            fprintf(stderr,
                    "y2kbox: FSTL_STORE_DIAG #%d MMU mismatch ptr=0x%08" PRIx64
                    " exp=0x%016" PRIx64 " tb_mmu=%d cur_mmu=%d eip=0x%08" PRIx64 "\n",
                    n + 1, (uint64_t)ptr, exp, mem_index, cur_mmu,
                    (uint64_t)env->eip);
            fflush(stderr);
        }
        return;
    }

    if (unlikely(rem < 8)) {
        int n = qatomic_fetch_inc(&fstl_xpage_diag_logs);
        if (n < 8) {
            fprintf(stderr,
                    "y2kbox: FSTL_STORE_DIAG xpage #%d ptr=0x%08" PRIx64
                    " rem=%" PRIu64 " exp=0x%016" PRIx64 " eip=0x%08" PRIx64 "\n",
                    n + 1, (uint64_t)ptr, (uint64_t)rem, exp,
                    (uint64_t)env->eip);
            fflush(stderr);
        }
        return;
    }

    {
        void *host = NULL;
        int flags = probe_access_flags(env, ptr, 8, MMU_DATA_LOAD, mem_index,
                                       true, &host, 0);
        if (unlikely(flags & (TLB_MMIO | TLB_DISCARD_WRITE))) {
            int n = qatomic_fetch_inc(&fstl_mmio_diag_logs);
            if (n < 16) {
                fprintf(stderr,
                        "y2kbox: FSTL_STORE_DIAG special #%d ptr=0x%08" PRIx64
                        " flags=0x%x exp=0x%016" PRIx64 " eip=0x%08" PRIx64 "\n",
                        n + 1, (uint64_t)ptr, flags, exp, (uint64_t)env->eip);
                fflush(stderr);
            }
        } else if (likely(host != NULL && !(flags & TLB_INVALID_MASK))) {
            uint64_t got = ldq_le_p(host);
            if (unlikely(got != exp)) {
                int n = qatomic_fetch_inc(&fstl_store_diag_logs);
                if (n < 32) {
                    fprintf(stderr,
                            "y2kbox: FSTL_STORE_DIAG #%d VALUE mismatch ptr=0x%08" PRIx64
                            " exp=0x%016" PRIx64 " got=0x%016" PRIx64
                            " flags=0x%x mmu=%d eip=0x%08" PRIx64 "\n",
                            n + 1, (uint64_t)ptr, exp, got, flags, mem_index,
                            (uint64_t)env->eip);
                    fflush(stderr);
                }
            }
        }
    }
#endif
}

void HELPER(hx87_fstl_store_raw)(CPUX86State *env, target_ulong ptr,
                                 uint64_t res, int mem_index)
{
    cpu_stq_le_mmuidx_ra(env, ptr, res, mem_index, GETPC());
}

void HELPER(hx87_fstl_store_mmuidx)(CPUX86State *env, target_ulong ptr,
                                    uint64_t res, int mem_index)
{
    X86Access ac;
#if !defined(CONFIG_USER_ONLY)
    int cur_mmu = cpu_mmu_index(env_cpu(env), false);

    if (unlikely(cur_mmu != mem_index)) {
        int n = qatomic_fetch_inc(&fstl_store_diag_logs);
        if (n < 32) {
            fprintf(stderr,
                    "y2kbox: FSTL_MMU_DIAG #%d ptr=0x%08" PRIx64
                    " tb_mmu=%d cur_mmu=%d eip=0x%08" PRIx64 "\n",
                    n + 1, (uint64_t)ptr, mem_index, cur_mmu,
                    (uint64_t)env->eip);
            fflush(stderr);
        }
    }
#endif
    access_prepare_mmu(&ac, env, ptr, 8, MMU_DATA_STORE, mem_index, GETPC());
    access_stq(&ac, ptr, res);
}

void HELPER(hx87_fstl_store_split)(CPUX86State *env, target_ulong ptr,
                                   uint64_t res, int mem_index)
{
    uintptr_t ra = GETPC();
#if !defined(CONFIG_USER_ONLY)
    vaddr rem = -(ptr | TARGET_PAGE_MASK);

    if (unlikely(rem < 8)) {
        int n = qatomic_fetch_inc(&fstl_xpage_diag_logs);
        if (n < 8) {
            fprintf(stderr,
                    "y2kbox: FSTL_SPLIT_DIAG xpage #%d ptr=0x%08" PRIx64
                    " rem=%" PRIu64 " exp=0x%016" PRIx64
                    " eip=0x%08" PRIx64 "\n",
                    n + 1, (uint64_t)ptr, (uint64_t)rem, res,
                    (uint64_t)env->eip);
            fflush(stderr);
        }
        cpu_stq_le_mmuidx_ra(env, ptr, res, mem_index, ra);
        return;
    }
#endif
    {
        X86Access ac;

        access_prepare_mmu(&ac, env, ptr, 8, MMU_DATA_STORE, mem_index, ra);
        access_stq(&ac, ptr, res);
    }
}

void HELPER(hx87_fstl_store_xlog)(CPUX86State *env, target_ulong ptr,
                                  uint64_t res, int mem_index)
{
    X86Access ac;
    uintptr_t ra = GETPC();

    access_prepare_mmu(&ac, env, ptr, 8, MMU_DATA_STORE, mem_index, ra);
#if !defined(CONFIG_USER_ONLY)
    if (unlikely(-(ptr | TARGET_PAGE_MASK) < 8 && ac.size1 != 8)) {
        int n = qatomic_fetch_inc(&fstl_xpage_diag_logs);
        if (n < 16) {
            fprintf(stderr,
                    "y2kbox: FSTL_XPAGE_NONCONTIG #%d ptr=0x%08" PRIx64
                    " size1=%u h1=%p h2=%p exp=0x%016" PRIx64
                    " eip=0x%08" PRIx64 "\n",
                    n + 1, (uint64_t)ptr, (unsigned)ac.size1,
                    ac.haddr1, ac.haddr2, res, (uint64_t)env->eip);
            fflush(stderr);
        }
    }
#endif
    access_stq(&ac, ptr, res);
}

void HELPER(fsts_mem)(CPUX86State *env, target_ulong ptr, int do_pop)
{
    const floatx80 *p = &ST0;
    uint16_t e = p->high & 0x7fff;
    uintptr_t ra = GETPC();

    if (likely(!hx87_off)) {
        /* Unbiased exponent in [-126, 126]: normal float32, no overflow/underflow possible */
        if (likely((uint32_t)(e - 16257) <= (16509 - 16257) &&
                   (p->low >> 63) && hx87_prepare(env))) {
            X86Access ac;
            uint32_t r;
            uint16_t sw;
            access_prepare(&ac, env, ptr, 4, MMU_DATA_STORE, ra);
            fp_note_hx87_fast();
            asm volatile("fldt %[a]\n\tfstps %[r]\n\tfnstsw %[sw]"
                         : [r] "=m"(r), [sw] "=a"(sw) : [a] "m"(*p) : "st");
            access_stl(&ac, ptr, r);
            if (do_pop) {
                fpop(env);
            }
            env->fpus = (env->fpus & ~0x0200) | (sw & 0x0200);
            return;
        }
        if (e == 0 && p->low == 0) {
            X86Access ac;
            access_prepare(&ac, env, ptr, 4, MMU_DATA_STORE, ra);
            access_stl(&ac, ptr, (uint32_t)(p->high & 0x8000) << 16);
            if (do_pop) {
                fpop(env);
            }
            env->fpus &= ~0x0200; /* C1 = 0 */
            return;
        }
    }
    fp_note_hx87_soft();
    fx_store32_slow(env, ptr, do_pop, ra);
}

static __attribute__((noinline, cold)) void
fx_store64_slow(CPUX86State *env, target_ulong ptr, int do_pop, uintptr_t ra)
{
    int old_flags = save_exception_flags(env);
    union {
        float64 f;
        uint64_t i;
    } u;
    int new_flags, unm_suppress = 0;
    X86Access ac;

    if (unlikely(!(env->fpuc & FPUS_UE))) {
        set_float_rebias_underflow(true, &env->fp_status);
    }
    u.f = floatx80_to_float64(ST0, &env->fp_status);
    set_float_rebias_underflow(false, &env->fp_status);

    /* IA-32 FST/FSTP m64 never raises #D on 80-bit denormals or pseudo-denormals. */
    new_flags = get_float_exception_flags(&env->fp_status) &
                ~float_flag_input_denormal_used;
    set_float_exception_flags(old_flags, &env->fp_status);

    if ((new_flags & float_flag_invalid) && !(env->fpuc & FPUS_IE)) {
        unm_suppress = float_flag_invalid;
    } else if ((new_flags & float_flag_overflow) && !(env->fpuc & FPUS_OE)) {
        unm_suppress = float_flag_overflow;
    } else if ((new_flags & float_flag_underflow) && !(env->fpuc & FPUS_UE)) {
        unm_suppress = float_flag_underflow;
    }

    if (unlikely(unm_suppress != 0)) {
        env->fpus &= ~0x0200; /* C1 = 0 */
        float_raise(unm_suppress, &env->fp_status);
        fpu_raise_softfloat_flags(env, unm_suppress);
        return;
    }

    access_prepare(&ac, env, ptr, 8, MMU_DATA_STORE, ra);
    access_stq(&ac, ptr, u.i);
    if (do_pop) {
        fpop(env);
    }
    env->fpus &= ~0x0200; /* C1 = 0 */
    float_raise(new_flags & ~float_flag_round_up, &env->fp_status);
    fpu_raise_softfloat_flags(env, new_flags);
}

void HELPER(fstl_mem)(CPUX86State *env, target_ulong ptr, int do_pop)
{
    const floatx80 *p = &ST0;
    uint16_t e = p->high & 0x7fff;
    uintptr_t ra = GETPC();

    if (likely(!hx87_off)) {
        /* Unbiased exponent in [-1022, 1022]: normal float64, no overflow/underflow possible */
        if (likely((uint32_t)(e - 15361) <= (17405 - 15361) &&
                   (p->low >> 63) && hx87_prepare(env))) {
            X86Access ac;
            uint64_t r;
            uint16_t sw;
            access_prepare(&ac, env, ptr, 8, MMU_DATA_STORE, ra);
            fp_note_hx87_fast();
            asm volatile("fldt %[a]\n\tfstpl %[r]\n\tfnstsw %[sw]"
                         : [r] "=m"(r), [sw] "=a"(sw) : [a] "m"(*p) : "st");
            access_stq(&ac, ptr, r);
            if (do_pop) {
                fpop(env);
            }
            env->fpus = (env->fpus & ~0x0200) | (sw & 0x0200);
            return;
        }
        if (e == 0 && p->low == 0) {
            X86Access ac;
            access_prepare(&ac, env, ptr, 8, MMU_DATA_STORE, ra);
            access_stq(&ac, ptr, (uint64_t)(p->high & 0x8000) << 48);
            if (do_pop) {
                fpop(env);
            }
            env->fpus &= ~0x0200; /* C1 = 0 */
            return;
        }
    }
    fp_note_hx87_soft();
    fx_store64_slow(env, ptr, do_pop, ra);
}

int32_t HELPER(fist_ST0)(CPUX86State *env)
{
#if defined(__x86_64__)
    if (likely(!hx87_off && env->fptags[env->fpstt] == 0 && fx_normal_or_zero(ST0) && hx87_prepare(env))) {
        int16_t r;
        uint16_t sw;
        fp_note_hx87_fast();
        asm volatile("fldt %[a]\n\tfistps %[r]\n\tfnstsw %[sw]"
                     : [r] "=m"(r), [sw] "=a"(sw) : [a] "m"(ST0) : "st");
        env->fpus = (env->fpus & ~0x0200) | (sw & 0x0200);
        return (int32_t)r;
    }
    fp_note_hx87_soft();
#endif
    int old_flags = save_exception_flags(env);
    int32_t val;

    env->fpus &= ~0x0200; /* C1 = 0 */
    val = floatx80_to_int32(ST0, &env->fp_status);
    if (val != (int16_t)val) {
        set_float_exception_flags(float_flag_invalid, &env->fp_status);
        val = -32768;
    }
    merge_exception_flags(env, old_flags);
    return val;
}

int32_t HELPER(fistl_ST0)(CPUX86State *env)
{
#if defined(__x86_64__)
    if (likely(!hx87_off && env->fptags[env->fpstt] == 0 && fx_normal_or_zero(ST0) && hx87_prepare(env))) {
        int32_t r;
        uint16_t sw;
        fp_note_hx87_fast();
        asm volatile("fldt %[a]\n\tfistpl %[r]\n\tfnstsw %[sw]"
                     : [r] "=m"(r), [sw] "=a"(sw) : [a] "m"(ST0) : "st");
        env->fpus = (env->fpus & ~0x0200) | (sw & 0x0200);
        return r;
    }
    fp_note_hx87_soft();
#endif
    int old_flags = save_exception_flags(env);
    int32_t val;

    env->fpus &= ~0x0200; /* C1 = 0 */
    val = floatx80_to_int32(ST0, &env->fp_status);
    if (get_float_exception_flags(&env->fp_status) & float_flag_invalid) {
        val = 0x80000000;
    }
    merge_exception_flags(env, old_flags);
    return val;
}

int64_t HELPER(fistll_ST0)(CPUX86State *env)
{
#if defined(__x86_64__)
    if (likely(!hx87_off && env->fptags[env->fpstt] == 0 && fx_normal_or_zero(ST0) && hx87_prepare(env))) {
        int64_t r;
        uint16_t sw;
        fp_note_hx87_fast();
        asm volatile("fldt %[a]\n\tfistpq %[r]\n\tfnstsw %[sw]"
                     : [r] "=m"(r), [sw] "=a"(sw) : [a] "m"(ST0) : "st");
        env->fpus = (env->fpus & ~0x0200) | (sw & 0x0200);
        return r;
    }
    fp_note_hx87_soft();
#endif
    int old_flags = save_exception_flags(env);
    int64_t val;

    env->fpus &= ~0x0200; /* C1 = 0 */
    val = floatx80_to_int64(ST0, &env->fp_status);
    if (get_float_exception_flags(&env->fp_status) & float_flag_invalid) {
        val = 0x8000000000000000ULL;
    }
    merge_exception_flags(env, old_flags);
    return val;
}

int32_t HELPER(fistt_ST0)(CPUX86State *env)
{
    int old_flags = save_exception_flags(env);
    int32_t val;

    env->fpus &= ~0x0200; /* C1 = 0 */
    val = floatx80_to_int32_round_to_zero(ST0, &env->fp_status);
    if (val != (int16_t)val) {
        set_float_exception_flags(float_flag_invalid, &env->fp_status);
        val = -32768;
    }
    merge_exception_flags(env, old_flags);
    return val;
}

int32_t HELPER(fisttl_ST0)(CPUX86State *env)
{
    int old_flags = save_exception_flags(env);
    int32_t val;

    env->fpus &= ~0x0200; /* C1 = 0 */
    val = floatx80_to_int32_round_to_zero(ST0, &env->fp_status);
    if (get_float_exception_flags(&env->fp_status) & float_flag_invalid) {
        val = 0x80000000;
    }
    merge_exception_flags(env, old_flags);
    return val;
}

int64_t HELPER(fisttll_ST0)(CPUX86State *env)
{
    int old_flags = save_exception_flags(env);
    int64_t val;

    env->fpus &= ~0x0200; /* C1 = 0 */
    val = floatx80_to_int64_round_to_zero(ST0, &env->fp_status);
    if (get_float_exception_flags(&env->fp_status) & float_flag_invalid) {
        val = 0x8000000000000000ULL;
    }
    merge_exception_flags(env, old_flags);
    return val;
}

void HELPER(fldt_ST0)(CPUX86State *env, target_ulong ptr)
{
    floatx80 val;
    X86Access ac;

    access_prepare(&ac, env, ptr, 10, MMU_DATA_LOAD, GETPC());
    val = do_fldt(&ac, ptr);
    fpu_push_val(env, val);
}

void HELPER(fstt_ST0)(CPUX86State *env, target_ulong ptr)
{
    X86Access ac;

    access_prepare(&ac, env, ptr, 10, MMU_DATA_STORE, GETPC());
    do_fstt(&ac, ptr, ST0);
    env->fpus &= ~0x0200; /* C1 = 0 */
}

/*
 * Cold path for x87 memory stores when ST(0) is empty (#IS stack underflow).
 * kind: 0=m32f, 1=m64f, 2=m80f, 3=m16i, 4=m32i, 5=m64i, 6=m80bcd.
 * When masked (CW.IM == 1), write the architectural indefinite value BEFORE
 * modifying x87 SW/TOP so any memory #PF preserves x87 state atomically.
 * When unmasked (CW.IM == 0), neither memory nor TOP is modified.
 */
void HELPER(fst_empty_mem)(CPUX86State *env, target_ulong ptr,
                           int kind, int do_pop)
{
    if (env->fpuc & FPUS_IE) {
        X86Access ac;
        int i;

        switch (kind) {
        case 0: /* float32 QNaN indefinite */
            access_prepare(&ac, env, ptr, 4, MMU_DATA_STORE, GETPC());
            access_stl(&ac, ptr, 0xffc00000U);
            break;
        case 1: /* float64 QNaN indefinite */
            access_prepare(&ac, env, ptr, 8, MMU_DATA_STORE, GETPC());
            access_stq(&ac, ptr, 0xfff8000000000000ULL);
            break;
        case 2: /* floatx80 QNaN indefinite */
            access_prepare(&ac, env, ptr, 10, MMU_DATA_STORE, GETPC());
            do_fstt(&ac, ptr, floatx80_default_nan(&env->fp_status));
            break;
        case 3: /* int16 indefinite */
            access_prepare(&ac, env, ptr, 2, MMU_DATA_STORE, GETPC());
            access_stw(&ac, ptr, 0x8000U);
            break;
        case 4: /* int32 indefinite */
            access_prepare(&ac, env, ptr, 4, MMU_DATA_STORE, GETPC());
            access_stl(&ac, ptr, 0x80000000U);
            break;
        case 5: /* int64 indefinite */
            access_prepare(&ac, env, ptr, 8, MMU_DATA_STORE, GETPC());
            access_stq(&ac, ptr, 0x8000000000000000ULL);
            break;
        default: /* BCD indefinite (FFFFC000000000000000) */
            access_prepare(&ac, env, ptr, 10, MMU_DATA_STORE, GETPC());
            for (i = 0; i < 7; i++) {
                access_stb(&ac, ptr + i, 0);
            }
            access_stb(&ac, ptr + 7, 0xc0);
            access_stb(&ac, ptr + 8, 0xff);
            access_stb(&ac, ptr + 9, 0xff);
            break;
        }
        fpu_stack_fault(env, false);
        if (do_pop) {
            fpop(env);
        }
    } else {
        fpu_stack_fault(env, false);
    }
}

void HELPER(fpush)(CPUX86State *env)
{
    fpush(env);
}

void HELPER(fpush_overflow)(CPUX86State *env)
{
    fpu_stack_overflow_push(env);
}

void HELPER(fpop)(CPUX86State *env)
{
    fpop(env);
}

void HELPER(fdecstp)(CPUX86State *env)
{
    env->fpstt = (env->fpstt - 1) & 7;
    env->fpus &= ~0x0200; /* C1 = 0 */
}

void HELPER(fincstp)(CPUX86State *env)
{
    env->fpstt = (env->fpstt + 1) & 7;
    env->fpus &= ~0x0200; /* C1 = 0 */
}

/* FPU move */

void HELPER(ffree_STN)(CPUX86State *env, int st_index)
{
    env->fptags[(env->fpstt + st_index) & 7] = 1;
    env->fpus &= ~0x0200; /* C1 = 0 */
}

void HELPER(fmov_ST0_FT0)(CPUX86State *env)
{
    ST0 = FT0;
}

void HELPER(fmov_FT0_STN)(CPUX86State *env, int st_index)
{
    FT0 = ST(st_index);
}

void HELPER(fmov_ST0_STN)(CPUX86State *env, int st_index)
{
    ST0 = ST(st_index);
}

void HELPER(fld_STN)(CPUX86State *env, int st_index)
{
    int src = (env->fpstt + (st_index & 7)) & 7;
    int new_fpstt = (env->fpstt - 1) & 7;

    /* Hardware checks empty source (underflow, C1=0) before occupied dest (overflow, C1=1). */
    if (unlikely(env->fptags[src] != 0)) {
        if (fpu_stack_fault(env, false)) {
            env->fpstt = new_fpstt;
            env->fpregs[new_fpstt].d = floatx80_default_nan(&env->fp_status);
            env->fptags[new_fpstt] = 0;
        }
        return;
    }
    if (unlikely(env->fptags[new_fpstt] == 0)) {
        fpu_stack_overflow_push(env);
        return;
    }
    {
        floatx80 val = env->fpregs[src].d;
        env->fpstt = new_fpstt;
        env->fpregs[new_fpstt].d = val;
        env->fptags[new_fpstt] = 0;
        env->fpus &= ~0x0200; /* C1 = 0 */
    }
}

void HELPER(fcmov_underflow)(CPUX86State *env)
{
    fpu_stack_underflow_dest(env, env->fpstt, false);
}

void HELPER(fmov_STN_ST0)(CPUX86State *env, int st_index)
{
    int dest = (env->fpstt + (st_index & 7)) & 7;

    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_stack_underflow_dest(env, dest, false);
        return;
    }
    env->fpregs[dest].d = ST0;
    env->fptags[dest] = 0;
    env->fpus &= ~0x0200; /* C1 = 0 */
}

void HELPER(fstp_STN_ST0)(CPUX86State *env, int st_index)
{
    int dest = (env->fpstt + (st_index & 7)) & 7;

    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_stack_underflow_dest(env, dest, true);
        return;
    }
    env->fpregs[dest].d = ST0;
    env->fptags[dest] = 0;
    fpop(env);
    env->fpus &= ~0x0200; /* C1 = 0 */
}

void HELPER(fxchg_ST0_STN)(CPUX86State *env, int st_index)
{
    int s0 = env->fpstt;
    int si = (s0 + (st_index & 7)) & 7;
    floatx80 tmp;

    if (unlikely(env->fptags[s0] != 0 || env->fptags[si] != 0)) {
        if (fpu_stack_fault(env, false)) {
            floatx80 qnan = floatx80_default_nan(&env->fp_status);
            if (env->fptags[s0] != 0) {
                env->fpregs[s0].d = qnan;
                env->fptags[s0] = 0;
            }
            if (env->fptags[si] != 0) {
                env->fpregs[si].d = qnan;
                env->fptags[si] = 0;
            }
            tmp = env->fpregs[si].d;
            env->fpregs[si].d = env->fpregs[s0].d;
            env->fpregs[s0].d = tmp;
        }
        return;
    }

    tmp = env->fpregs[si].d;
    env->fpregs[si].d = env->fpregs[s0].d;
    env->fpregs[s0].d = tmp;

    /* C1 is unconditionally cleared to 0 */
    env->fpus &= ~0x0200;
}

/* FPU operations */

static const int fcom_ccval[4] = {0x0100, 0x4000, 0x0000, 0x4500};
static const int fcomi_ccval[4] = {CC_C, CC_Z, 0, CC_Z | CC_P | CC_C};

static __attribute__((noinline, cold)) bool
fx_fcom_slow(CPUX86State *env, floatx80 a, floatx80 b, bool quiet)
{
    int old_flags = save_exception_flags(env);
    FloatRelation ret = quiet ? floatx80_compare_quiet(a, b, &env->fp_status)
                              : floatx80_compare(a, b, &env->fp_status);
    int new_flags = get_float_exception_flags(&env->fp_status);
    int pre_flags;

    /* C1 is unconditionally cleared to 0; CC updated even on unmasked #I/#D */
    env->fpus = (env->fpus & ~0x4700) | fcom_ccval[ret + 1];
    if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
        set_float_exception_flags(pre_flags, &env->fp_status);
        merge_exception_flags(env, old_flags);
        return false;
    }
    merge_exception_flags(env, old_flags);
    return true;
}

static __attribute__((noinline, cold)) bool
fx_fcomi_slow(CPUX86State *env, floatx80 a, floatx80 b, bool quiet)
{
    int old_flags = save_exception_flags(env);
    FloatRelation ret = quiet ? floatx80_compare_quiet(a, b, &env->fp_status)
                              : floatx80_compare(a, b, &env->fp_status);
    int new_flags = get_float_exception_flags(&env->fp_status);
    int pre_flags;

    /* OF, SF, and AF are unconditionally cleared to 0 */
    CC_SRC = fcomi_ccval[ret + 1];
    CC_OP = CC_OP_EFLAGS;
    if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
        set_float_exception_flags(pre_flags, &env->fp_status);
        merge_exception_flags(env, old_flags);
        return false;
    }
    merge_exception_flags(env, old_flags);
    return true;
}

static inline bool fx_fcom_do(CPUX86State *env, floatx80 a, floatx80 b, bool quiet)
{
    if (likely(!hx87_off && fx_normal_or_zero(a) && fx_normal_or_zero(b))) {
        FloatRelation ret = fx_cmp_noz_fast(a, b);
        env->fpus = (env->fpus & ~0x4700) | fcom_ccval[ret + 1];
        return true;
    }
    return fx_fcom_slow(env, a, b, quiet);
}

static inline bool fx_fcomi_do(CPUX86State *env, floatx80 a, floatx80 b, bool quiet)
{
    if (likely(!hx87_off && fx_normal_or_zero(a) && fx_normal_or_zero(b))) {
        FloatRelation ret = fx_cmp_noz_fast(a, b);
        CC_SRC = fcomi_ccval[ret + 1];
        CC_OP = CC_OP_EFLAGS;
        return true;
    }
    return fx_fcomi_slow(env, a, b, quiet);
}

static __attribute__((noinline, cold)) void
fpu_fcom_underflow(CPUX86State *env, int pop_count)
{
    /* Unordered (C3=1, C2=1, C1=0, C0=1); pop only if CW.IM == 1 */
    env->fpus = (env->fpus & ~0x4700) | 0x4500;
    if (fpu_stack_fault(env, false)) {
        while (pop_count-- > 0) {
            fpop(env);
        }
    }
}

static __attribute__((noinline, cold)) void
fpu_fcomi_underflow(CPUX86State *env, int pop_count)
{
    /* Unordered (ZF=1, PF=1, CF=1, OF=SF=AF=0); pop only if CW.IM == 1 */
    CC_SRC = CC_Z | CC_P | CC_C;
    CC_OP = CC_OP_EFLAGS;
    if (fpu_stack_fault(env, false)) {
        while (pop_count-- > 0) {
            fpop(env);
        }
    }
}

void HELPER(fcom_ST0_FT0)(CPUX86State *env)
{
    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_fcom_underflow(env, 0);
        return;
    }
    fx_fcom_do(env, ST0, FT0, false);
}

void HELPER(fcomp_ST0_FT0)(CPUX86State *env)
{
    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_fcom_underflow(env, 1);
        return;
    }
    if (fx_fcom_do(env, ST0, FT0, false)) {
        fpop(env);
    }
}

void HELPER(fucom_ST0_FT0)(CPUX86State *env)
{
    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_fcom_underflow(env, 0);
        return;
    }
    fx_fcom_do(env, ST0, FT0, true);
}

void HELPER(fcomi_ST0_FT0)(CPUX86State *env)
{
    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_fcomi_underflow(env, 0);
        return;
    }
    fx_fcomi_do(env, ST0, FT0, false);
}

void HELPER(fucomi_ST0_FT0)(CPUX86State *env)
{
    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_fcomi_underflow(env, 0);
        return;
    }
    fx_fcomi_do(env, ST0, FT0, true);
}

void HELPER(fcom_ST0_STN)(CPUX86State *env, int st_index)
{
    int si = (env->fpstt + (st_index & 7)) & 7;
    if (unlikely(env->fptags[env->fpstt] != 0 || env->fptags[si] != 0)) {
        fpu_fcom_underflow(env, 0);
        return;
    }
    fx_fcom_do(env, ST0, env->fpregs[si].d, false);
}

void HELPER(fcomp_ST0_STN)(CPUX86State *env, int st_index)
{
    int si = (env->fpstt + (st_index & 7)) & 7;
    if (unlikely(env->fptags[env->fpstt] != 0 || env->fptags[si] != 0)) {
        fpu_fcom_underflow(env, 1);
        return;
    }
    if (fx_fcom_do(env, ST0, env->fpregs[si].d, false)) {
        fpop(env);
    }
}

void HELPER(fcompp_ST0_ST1)(CPUX86State *env)
{
    int s1 = (env->fpstt + 1) & 7;
    if (unlikely(env->fptags[env->fpstt] != 0 || env->fptags[s1] != 0)) {
        fpu_fcom_underflow(env, 2);
        return;
    }
    if (fx_fcom_do(env, ST0, env->fpregs[s1].d, false)) {
        fpop(env);
        fpop(env);
    }
}

void HELPER(ftst_ST0)(CPUX86State *env)
{
    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_fcom_underflow(env, 0);
        return;
    }
    fx_fcom_do(env, ST0, floatx80_zero, false);
}

void HELPER(fucom_ST0_STN)(CPUX86State *env, int st_index)
{
    int si = (env->fpstt + (st_index & 7)) & 7;
    if (unlikely(env->fptags[env->fpstt] != 0 || env->fptags[si] != 0)) {
        fpu_fcom_underflow(env, 0);
        return;
    }
    fx_fcom_do(env, ST0, env->fpregs[si].d, true);
}

void HELPER(fucomp_ST0_STN)(CPUX86State *env, int st_index)
{
    int si = (env->fpstt + (st_index & 7)) & 7;
    if (unlikely(env->fptags[env->fpstt] != 0 || env->fptags[si] != 0)) {
        fpu_fcom_underflow(env, 1);
        return;
    }
    if (fx_fcom_do(env, ST0, env->fpregs[si].d, true)) {
        fpop(env);
    }
}

void HELPER(fucompp_ST0_ST1)(CPUX86State *env)
{
    int s1 = (env->fpstt + 1) & 7;
    if (unlikely(env->fptags[env->fpstt] != 0 || env->fptags[s1] != 0)) {
        fpu_fcom_underflow(env, 2);
        return;
    }
    if (fx_fcom_do(env, ST0, env->fpregs[s1].d, true)) {
        fpop(env);
        fpop(env);
    }
}

void HELPER(fcomi_ST0_STN)(CPUX86State *env, int st_index)
{
    int si = (env->fpstt + (st_index & 7)) & 7;
    if (unlikely(env->fptags[env->fpstt] != 0 || env->fptags[si] != 0)) {
        fpu_fcomi_underflow(env, 0);
        return;
    }
    fx_fcomi_do(env, ST0, env->fpregs[si].d, false);
}

void HELPER(fcomip_ST0_STN)(CPUX86State *env, int st_index)
{
    int si = (env->fpstt + (st_index & 7)) & 7;
    if (unlikely(env->fptags[env->fpstt] != 0 || env->fptags[si] != 0)) {
        fpu_fcomi_underflow(env, 1);
        return;
    }
    if (fx_fcomi_do(env, ST0, env->fpregs[si].d, false)) {
        fpop(env);
    }
}

void HELPER(fucomi_ST0_STN)(CPUX86State *env, int st_index)
{
    int si = (env->fpstt + (st_index & 7)) & 7;
    if (unlikely(env->fptags[env->fpstt] != 0 || env->fptags[si] != 0)) {
        fpu_fcomi_underflow(env, 0);
        return;
    }
    fx_fcomi_do(env, ST0, env->fpregs[si].d, true);
}

void HELPER(fucomip_ST0_STN)(CPUX86State *env, int st_index)
{
    int si = (env->fpstt + (st_index & 7)) & 7;
    if (unlikely(env->fptags[env->fpstt] != 0 || env->fptags[si] != 0)) {
        fpu_fcomi_underflow(env, 1);
        return;
    }
    if (fx_fcomi_do(env, ST0, env->fpregs[si].d, true)) {
        fpop(env);
    }
}

static __attribute__((noinline, cold)) bool
fx_fcoms_slow(CPUX86State *env, uint32_t val)
{
    int old_flags = save_exception_flags(env);
    float_status conv_st = env->fp_status;
    union {
        float32 f;
        uint32_t i;
    } u;
    floatx80 a = ST0;
    floatx80 b;
    FloatRelation ret;
    int conv_flags, new_flags, pre_flags;

    u.i = val;
    conv_st.floatx80_rounding_precision = floatx80_precision_x;
    conv_st.float_exception_flags = 0;
    b = float32_to_floatx80(u.f, &conv_st);
    conv_flags = conv_st.float_exception_flags;

    ret = floatx80_compare(a, b, &env->fp_status);
    env->fpus = (env->fpus & ~0x4700) | fcom_ccval[ret + 1];

    new_flags = get_float_exception_flags(&env->fp_status);
    if (conv_flags & float_flag_invalid) {
        new_flags |= float_flag_invalid;
    }
    if ((conv_flags & float_flag_input_denormal_used) &&
        !(new_flags & float_flag_invalid) && !fx_is_nan_or_invalid(env, a)) {
        new_flags |= float_flag_input_denormal_used;
    }
    if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
        set_float_exception_flags(pre_flags, &env->fp_status);
        merge_exception_flags(env, old_flags);
        return false;
    }
    set_float_exception_flags(new_flags, &env->fp_status);
    merge_exception_flags(env, old_flags);
    return true;
}

static inline bool fx_fcoms_do(CPUX86State *env, uint32_t val)
{
    floatx80 a = ST0;
    if (likely(!hx87_off && fx_normal_or_zero(a) && fx_f32_noz(val))) {
        FloatRelation ret = fx_cmp_noz_fast(a, fx_ld32_noz(val));
        env->fpus = (env->fpus & ~0x4700) | fcom_ccval[ret + 1];
        return true;
    }
    return fx_fcoms_slow(env, val);
}

void HELPER(fcoms_ST0)(CPUX86State *env, uint32_t val)
{
    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_fcom_underflow(env, 0);
        return;
    }
    fx_fcoms_do(env, val);
}

void HELPER(fcomps_ST0)(CPUX86State *env, uint32_t val)
{
    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_fcom_underflow(env, 1);
        return;
    }
    if (fx_fcoms_do(env, val)) {
        fpop(env);
    }
}

static __attribute__((noinline, cold)) bool
fx_fcoml_slow(CPUX86State *env, uint64_t val)
{
    int old_flags = save_exception_flags(env);
    float_status conv_st = env->fp_status;
    union {
        float64 f;
        uint64_t i;
    } u;
    floatx80 a = ST0;
    floatx80 b;
    FloatRelation ret;
    int conv_flags, new_flags, pre_flags;

    u.i = val;
    conv_st.floatx80_rounding_precision = floatx80_precision_x;
    conv_st.float_exception_flags = 0;
    b = float64_to_floatx80(u.f, &conv_st);
    conv_flags = conv_st.float_exception_flags;

    ret = floatx80_compare(a, b, &env->fp_status);
    env->fpus = (env->fpus & ~0x4700) | fcom_ccval[ret + 1];

    new_flags = get_float_exception_flags(&env->fp_status);
    if (conv_flags & float_flag_invalid) {
        new_flags |= float_flag_invalid;
    }
    if ((conv_flags & float_flag_input_denormal_used) &&
        !(new_flags & float_flag_invalid) && !fx_is_nan_or_invalid(env, a)) {
        new_flags |= float_flag_input_denormal_used;
    }
    if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
        set_float_exception_flags(pre_flags, &env->fp_status);
        merge_exception_flags(env, old_flags);
        return false;
    }
    set_float_exception_flags(new_flags, &env->fp_status);
    merge_exception_flags(env, old_flags);
    return true;
}

static inline bool fx_fcoml_do(CPUX86State *env, uint64_t val)
{
    floatx80 a = ST0;
    if (likely(!hx87_off && fx_normal_or_zero(a) && fx_f64_noz(val))) {
        FloatRelation ret = fx_cmp_noz_fast(a, fx_ld64_noz(val));
        env->fpus = (env->fpus & ~0x4700) | fcom_ccval[ret + 1];
        return true;
    }
    return fx_fcoml_slow(env, val);
}

void HELPER(fcoml_ST0)(CPUX86State *env, uint64_t val)
{
    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_fcom_underflow(env, 0);
        return;
    }
    fx_fcoml_do(env, val);
}

void HELPER(fcompl_ST0)(CPUX86State *env, uint64_t val)
{
    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_fcom_underflow(env, 1);
        return;
    }
    if (fx_fcoml_do(env, val)) {
        fpop(env);
    }
}

static inline void fx_arith_st0_ft0(CPUX86State *env, int op, bool rev)
{
    floatx80 *p;
    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_stack_underflow_dest(env, env->fpstt, false);
        return;
    }
    p = &ST0;
    fx_arith_do(env, op, p, rev ? &FT0 : p, rev ? p : &FT0);
}

void HELPER(fadd_ST0_FT0)(CPUX86State *env)
{
    fx_arith_st0_ft0(env, HX_ADD, false);
}

void HELPER(fmul_ST0_FT0)(CPUX86State *env)
{
    fx_arith_st0_ft0(env, HX_MUL, false);
}

void HELPER(fsub_ST0_FT0)(CPUX86State *env)
{
    fx_arith_st0_ft0(env, HX_SUB, false);
}

void HELPER(fsubr_ST0_FT0)(CPUX86State *env)
{
    fx_arith_st0_ft0(env, HX_SUB, true);
}

void HELPER(fdiv_ST0_FT0)(CPUX86State *env)
{
    fx_arith_st0_ft0(env, HX_DIV, false);
}

void HELPER(fdivr_ST0_FT0)(CPUX86State *env)
{
    fx_arith_st0_ft0(env, HX_DIV, true);
}

void HELPER(fiaddl_ST0)(CPUX86State *env, int32_t val)
{
    HELPER(fildl_FT0)(env, val);
    fx_arith_st0_ft0(env, HX_ADD, false);
}

void HELPER(fimull_ST0)(CPUX86State *env, int32_t val)
{
    HELPER(fildl_FT0)(env, val);
    fx_arith_st0_ft0(env, HX_MUL, false);
}

void HELPER(fisubl_ST0)(CPUX86State *env, int32_t val)
{
    HELPER(fildl_FT0)(env, val);
    fx_arith_st0_ft0(env, HX_SUB, false);
}

void HELPER(fisubrl_ST0)(CPUX86State *env, int32_t val)
{
    HELPER(fildl_FT0)(env, val);
    fx_arith_st0_ft0(env, HX_SUB, true);
}

void HELPER(fidivl_ST0)(CPUX86State *env, int32_t val)
{
    HELPER(fildl_FT0)(env, val);
    fx_arith_st0_ft0(env, HX_DIV, false);
}

void HELPER(fidivrl_ST0)(CPUX86State *env, int32_t val)
{
    HELPER(fildl_FT0)(env, val);
    fx_arith_st0_ft0(env, HX_DIV, true);
}

void HELPER(ficoml_ST0)(CPUX86State *env, int32_t val)
{
    HELPER(fildl_FT0)(env, val);
    HELPER(fcom_ST0_FT0)(env);
}

void HELPER(ficompl_ST0)(CPUX86State *env, int32_t val)
{
    HELPER(fildl_FT0)(env, val);
    HELPER(fcomp_ST0_FT0)(env);
}

/* fused fp operations between ST0 and STN */

static inline void fx_arith_st0_stn(CPUX86State *env, int op, int st_index,
                                    bool rev)
{
    int s0 = env->fpstt;
    int si = (s0 + (st_index & 7)) & 7;
    floatx80 *p0, *pi;

    if (unlikely(env->fptags[s0] != 0 || env->fptags[si] != 0)) {
        fpu_stack_underflow_dest(env, s0, false);
        return;
    }
    p0 = &env->fpregs[s0].d;
    pi = &env->fpregs[si].d;
    fx_arith_do(env, op, p0, rev ? pi : p0, rev ? p0 : pi);
}

void HELPER(fadd_ST0_STN)(CPUX86State *env, int st_index)
{
    fx_arith_st0_stn(env, HX_ADD, st_index, false);
}

void HELPER(fmul_ST0_STN)(CPUX86State *env, int st_index)
{
    fx_arith_st0_stn(env, HX_MUL, st_index, false);
}

void HELPER(fsub_ST0_STN)(CPUX86State *env, int st_index)
{
    fx_arith_st0_stn(env, HX_SUB, st_index, false);
}

void HELPER(fsubr_ST0_STN)(CPUX86State *env, int st_index)
{
    fx_arith_st0_stn(env, HX_SUB, st_index, true);
}

void HELPER(fdiv_ST0_STN)(CPUX86State *env, int st_index)
{
    fx_arith_st0_stn(env, HX_DIV, st_index, false);
}

void HELPER(fdivr_ST0_STN)(CPUX86State *env, int st_index)
{
    fx_arith_st0_stn(env, HX_DIV, st_index, true);
}

/* fused fp operations between ST0 and float32 memory operand */

void HELPER(fadds_ST0)(CPUX86State *env, uint32_t val)
{
    fx_arith_m32(env, HX_ADD, val);
}

void HELPER(fmuls_ST0)(CPUX86State *env, uint32_t val)
{
    fx_arith_m32(env, HX_MUL, val);
}

void HELPER(fsubs_ST0)(CPUX86State *env, uint32_t val)
{
    fx_arith_m32(env, HX_SUB, val);
}

void HELPER(fsubrs_ST0)(CPUX86State *env, uint32_t val)
{
    fx_arith_m32(env, HX_SUBR, val);
}

void HELPER(fdivs_ST0)(CPUX86State *env, uint32_t val)
{
    fx_arith_m32(env, HX_DIV, val);
}

void HELPER(fdivrs_ST0)(CPUX86State *env, uint32_t val)
{
    fx_arith_m32(env, HX_DIVR, val);
}

/* fused fp operations between ST0 and float64 memory operand */

void HELPER(faddl_ST0)(CPUX86State *env, uint64_t val)
{
    fx_arith_m64(env, HX_ADD, val);
}

void HELPER(fmull_ST0)(CPUX86State *env, uint64_t val)
{
    fx_arith_m64(env, HX_MUL, val);
}

void HELPER(fsubl_ST0)(CPUX86State *env, uint64_t val)
{
    fx_arith_m64(env, HX_SUB, val);
}

void HELPER(fsubrl_ST0)(CPUX86State *env, uint64_t val)
{
    fx_arith_m64(env, HX_SUBR, val);
}

void HELPER(fdivl_ST0)(CPUX86State *env, uint64_t val)
{
    fx_arith_m64(env, HX_DIV, val);
}

void HELPER(fdivrl_ST0)(CPUX86State *env, uint64_t val)
{
    fx_arith_m64(env, HX_DIVR, val);
}

/* fp operations between STN and ST0 */

static inline void fx_arith_stn_st0(CPUX86State *env, int op, int st_index,
                                    bool rev, bool do_pop)
{
    int s0 = env->fpstt;
    int si = (s0 + (st_index & 7)) & 7;
    floatx80 *p0, *pi;

    if (unlikely(env->fptags[s0] != 0 || env->fptags[si] != 0)) {
        fpu_stack_underflow_dest(env, si, do_pop);
        return;
    }
    p0 = &env->fpregs[s0].d;
    pi = &env->fpregs[si].d;
    if (fx_arith_do(env, op, pi, rev ? p0 : pi, rev ? pi : p0) && do_pop) {
        fpop(env);
    }
}

void HELPER(fadd_STN_ST0)(CPUX86State *env, int st_index)
{
    fx_arith_stn_st0(env, HX_ADD, st_index, false, false);
}

void HELPER(fmul_STN_ST0)(CPUX86State *env, int st_index)
{
    fx_arith_stn_st0(env, HX_MUL, st_index, false, false);
}

void HELPER(fsub_STN_ST0)(CPUX86State *env, int st_index)
{
    fx_arith_stn_st0(env, HX_SUB, st_index, false, false);
}

void HELPER(fsubr_STN_ST0)(CPUX86State *env, int st_index)
{
    fx_arith_stn_st0(env, HX_SUB, st_index, true, false);
}

void HELPER(fdiv_STN_ST0)(CPUX86State *env, int st_index)
{
    fx_arith_stn_st0(env, HX_DIV, st_index, false, false);
}

void HELPER(fdivr_STN_ST0)(CPUX86State *env, int st_index)
{
    fx_arith_stn_st0(env, HX_DIV, st_index, true, false);
}

/* fused popping fp operations between STN and ST0 */

void HELPER(faddp_STN_ST0)(CPUX86State *env, int st_index)
{
    fx_arith_stn_st0(env, HX_ADD, st_index, false, true);
}

void HELPER(fmulp_STN_ST0)(CPUX86State *env, int st_index)
{
    fx_arith_stn_st0(env, HX_MUL, st_index, false, true);
}

void HELPER(fsubp_STN_ST0)(CPUX86State *env, int st_index)
{
    fx_arith_stn_st0(env, HX_SUB, st_index, false, true);
}

void HELPER(fsubrp_STN_ST0)(CPUX86State *env, int st_index)
{
    fx_arith_stn_st0(env, HX_SUB, st_index, true, true);
}

void HELPER(fdivp_STN_ST0)(CPUX86State *env, int st_index)
{
    fx_arith_stn_st0(env, HX_DIV, st_index, false, true);
}

void HELPER(fdivrp_STN_ST0)(CPUX86State *env, int st_index)
{
    fx_arith_stn_st0(env, HX_DIV, st_index, true, true);
}

/* misc FPU operations */
void HELPER(fchs_ST0)(CPUX86State *env)
{
    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_stack_underflow_dest(env, env->fpstt, false);
        return;
    }
    ST0 = floatx80_chs(ST0);
    env->fpus &= ~0x0200; /* C1 = 0 */
}

void HELPER(fabs_ST0)(CPUX86State *env)
{
    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_stack_underflow_dest(env, env->fpstt, false);
        return;
    }
    ST0 = floatx80_abs(ST0);
    env->fpus &= ~0x0200; /* C1 = 0 */
}

void HELPER(fld1_ST0)(CPUX86State *env)
{
    fpu_push_val(env, floatx80_one);
}

void HELPER(fldl2t_ST0)(CPUX86State *env)
{
    fpu_push_val(env, (env->fpuc & FPU_RC_MASK) == FPU_RC_UP ?
                      floatx80_l2t_u : floatx80_l2t);
}

void HELPER(fldl2e_ST0)(CPUX86State *env)
{
    switch (env->fpuc & FPU_RC_MASK) {
    case FPU_RC_DOWN:
    case FPU_RC_CHOP:
        fpu_push_val(env, floatx80_l2e_d);
        break;
    default:
        fpu_push_val(env, floatx80_l2e);
        break;
    }
}

void HELPER(fldpi_ST0)(CPUX86State *env)
{
    switch (env->fpuc & FPU_RC_MASK) {
    case FPU_RC_DOWN:
    case FPU_RC_CHOP:
        fpu_push_val(env, floatx80_pi_d);
        break;
    default:
        fpu_push_val(env, floatx80_pi);
        break;
    }
}

void HELPER(fldlg2_ST0)(CPUX86State *env)
{
    switch (env->fpuc & FPU_RC_MASK) {
    case FPU_RC_DOWN:
    case FPU_RC_CHOP:
        fpu_push_val(env, floatx80_lg2_d);
        break;
    default:
        fpu_push_val(env, floatx80_lg2);
        break;
    }
}

void HELPER(fldln2_ST0)(CPUX86State *env)
{
    switch (env->fpuc & FPU_RC_MASK) {
    case FPU_RC_DOWN:
    case FPU_RC_CHOP:
        fpu_push_val(env, floatx80_ln2_d);
        break;
    default:
        fpu_push_val(env, floatx80_ln2);
        break;
    }
}

void HELPER(fldz_ST0)(CPUX86State *env)
{
    fpu_push_val(env, floatx80_zero);
}

void HELPER(fldz_FT0)(CPUX86State *env)
{
    FT0 = floatx80_zero;
}

uint32_t HELPER(fnstsw)(CPUX86State *env)
{
    x86_hx87_peek_sw(env);
    return (env->fpus & ~0x3800) | (env->fpstt & 0x7) << 11;
}

uint32_t HELPER(fnstcw)(CPUX86State *env)
{
    return env->fpuc;
}

static void set_x86_rounding_mode(unsigned mode, float_status *status)
{
    static FloatRoundMode x86_round_mode[4] = {
        float_round_nearest_even,
        float_round_down,
        float_round_up,
        float_round_to_zero
    };
    assert(mode < ARRAY_SIZE(x86_round_mode));
    set_float_rounding_mode(x86_round_mode[mode], status);
}

void update_fp_status(CPUX86State *env)
{
    int rnd_mode;
    FloatX80RoundPrec rnd_prec;

    /* set rounding mode */
    rnd_mode = (env->fpuc & FPU_RC_MASK) >> FPU_RC_SHIFT;
    set_x86_rounding_mode(rnd_mode, &env->fp_status);

    switch ((env->fpuc >> 8) & 3) {
    case 0:
        rnd_prec = floatx80_precision_s;
        break;
    case 2:
        rnd_prec = floatx80_precision_d;
        break;
    case 3:
    default:
        rnd_prec = floatx80_precision_x;
        break;
    }
    set_floatx80_rounding_precision(rnd_prec, &env->fp_status);
}

void HELPER(fldcw)(CPUX86State *env, uint32_t val)
{
    uint16_t fpuc = (uint16_t)val;

    if (unlikely(fpuc == env->fpuc)) {
        return;
    }
#if defined(__x86_64__)
    /*
     * Fast path for MSVC _ftol() / Direct3D rounding-mode toggles when all
     * x87 exceptions remain masked and precision is not reserved: update the
     * host x87 control word in place and keep env->hx87_sw_dirty == 1 so the
     * next host-x87 JIT trampoline stays on its fast path.
     *
     * Requires hx87.owner == env, matching epoch, and hx87.cw_valid (preserving
     * Win64 longjmp / UCRT control-word invalidation semantics). Updates
     * SoftFloat fp_status and ES/B so any subsequent slow-path fallback sees
     * exact architectural state.
     */
    if (likely(env->hx87_sw_dirty && !hx87_off &&
               hx87.owner == env && hx87.epoch == env->hx87_epoch &&
               hx87.cw_valid &&
               (fpuc & 0x3f) == 0x3f && (fpuc & 0x300) != 0x100)) {
        uint16_t want = (fpuc & 0xf00) | 0x3f;
        env->fpuc = fpuc;
        update_fp_status(env);
        fpu_update_es_b(env);
        if (hx87.cw != want) {
            asm volatile("fldcw %0" : : "m"(want));
            hx87.cw = want;
        }
        return;
    }
#endif
    x86_hx87_sync_sw(env);
    cpu_set_fpuc(env, fpuc);
    fpu_update_es_b(env);
}

void HELPER(fclex)(CPUX86State *env)
{
    env->fpus &= 0x7f00;
    x86_hx87_flags_changed(env);
}

void HELPER(fwait)(CPUX86State *env)
{
    x86_hx87_sync_sw(env);
    if (env->fpus & FPUS_SE) {
        fpu_raise_exception(env, GETPC());
    }
}

static void do_fninit(CPUX86State *env)
{
    env->fpus = 0;
    x86_hx87_flags_changed(env);
    env->fpstt = 0;
    env->fpcs = 0;
    env->fpds = 0;
    env->fpip = 0;
    env->fpdp = 0;
    cpu_set_fpuc(env, 0x37f);
    env->fptags[0] = 1;
    env->fptags[1] = 1;
    env->fptags[2] = 1;
    env->fptags[3] = 1;
    env->fptags[4] = 1;
    env->fptags[5] = 1;
    env->fptags[6] = 1;
    env->fptags[7] = 1;
}

void HELPER(fninit)(CPUX86State *env)
{
    do_fninit(env);
}

/* BCD ops */

void HELPER(fbld_ST0)(CPUX86State *env, target_ulong ptr)
{
    X86Access ac;
    floatx80 tmp;
    uint64_t val;
    unsigned int v;
    int i;

    access_prepare(&ac, env, ptr, 10, MMU_DATA_LOAD, GETPC());

    val = 0;
    for (i = 8; i >= 0; i--) {
        v = access_ldb(&ac, ptr + i);
        val = (val * 100) + ((v >> 4) * 10) + (v & 0xf);
    }
    if (unlikely(env->fptags[(env->fpstt - 1) & 7] == 0)) {
        fpu_stack_overflow_push(env);
        return;
    }
    {
        FloatX80RoundPrec old_prec = tmp_maximise_precision(&env->fp_status);
        tmp = int64_to_floatx80(val, &env->fp_status);
        set_floatx80_rounding_precision(old_prec, &env->fp_status);
    }
    if (access_ldb(&ac, ptr + 9) & 0x80) {
        tmp = floatx80_chs(tmp);
    }
    fpu_push_val(env, tmp);
}

void HELPER(fbst_ST0)(CPUX86State *env, target_ulong ptr)
{
    int old_flags = save_exception_flags(env);
    int v;
    target_ulong mem_ref, mem_end;
    int64_t val;
    CPU_LDoubleU temp;
    X86Access ac;

    access_prepare(&ac, env, ptr, 10, MMU_DATA_STORE, GETPC());
    temp.d = ST0;

    env->fpus &= ~0x0200; /* C1 = 0 */
    val = floatx80_to_int64(ST0, &env->fp_status);
    mem_ref = ptr;
    if (val >= 1000000000000000000LL || val <= -1000000000000000000LL) {
        set_float_exception_flags(float_flag_invalid, &env->fp_status);
        while (mem_ref < ptr + 7) {
            access_stb(&ac, mem_ref++, 0);
        }
        access_stb(&ac, mem_ref++, 0xc0);
        access_stb(&ac, mem_ref++, 0xff);
        access_stb(&ac, mem_ref++, 0xff);
        merge_exception_flags(env, old_flags);
        return;
    }
    mem_end = mem_ref + 9;
    if (SIGND(temp)) {
        access_stb(&ac, mem_end, 0x80);
        val = -val;
    } else {
        access_stb(&ac, mem_end, 0x00);
    }
    while (mem_ref < mem_end) {
        if (val == 0) {
            break;
        }
        v = val % 100;
        val = val / 100;
        v = ((v / 10) << 4) | (v % 10);
        access_stb(&ac, mem_ref++, v);
    }
    while (mem_ref < mem_end) {
        access_stb(&ac, mem_ref++, 0);
    }
    env->fpus &= ~0x0200; /* C1 = 0 */
    merge_exception_flags(env, old_flags);
}

/* 128-bit significand of log(2).  */
#define ln2_sig_high 0xb17217f7d1cf79abULL
#define ln2_sig_low 0xc9e3b39803f2f6afULL

/*
 * Polynomial coefficients for an approximation to (2^x - 1) / x, on
 * the interval [-1/64, 1/64].
 */
#define f2xm1_coeff_0 make_floatx80(0x3ffe, 0xb17217f7d1cf79acULL)
#define f2xm1_coeff_0_low make_floatx80(0xbfbc, 0xd87edabf495b3762ULL)
#define f2xm1_coeff_1 make_floatx80(0x3ffc, 0xf5fdeffc162c7543ULL)
#define f2xm1_coeff_2 make_floatx80(0x3ffa, 0xe35846b82505fcc7ULL)
#define f2xm1_coeff_3 make_floatx80(0x3ff8, 0x9d955b7dd273b899ULL)
#define f2xm1_coeff_4 make_floatx80(0x3ff5, 0xaec3ff3c4ef4ac0cULL)
#define f2xm1_coeff_5 make_floatx80(0x3ff2, 0xa184897c3a7f0de9ULL)
#define f2xm1_coeff_6 make_floatx80(0x3fee, 0xffe634d0ec30d504ULL)
#define f2xm1_coeff_7 make_floatx80(0x3feb, 0xb160111d2db515e4ULL)

struct f2xm1_data {
    /*
     * A value very close to a multiple of 1/32, such that 2^t and 2^t - 1
     * are very close to exact floatx80 values.
     */
    floatx80 t;
    /* The value of 2^t.  */
    floatx80 exp2;
    /* The value of 2^t - 1.  */
    floatx80 exp2m1;
};

static const struct f2xm1_data f2xm1_table[65] = {
    { make_floatx80_init(0xbfff, 0x8000000000000000ULL),
      make_floatx80_init(0x3ffe, 0x8000000000000000ULL),
      make_floatx80_init(0xbffe, 0x8000000000000000ULL) },
    { make_floatx80_init(0xbffe, 0xf800000000002e7eULL),
      make_floatx80_init(0x3ffe, 0x82cd8698ac2b9160ULL),
      make_floatx80_init(0xbffd, 0xfa64f2cea7a8dd40ULL) },
    { make_floatx80_init(0xbffe, 0xefffffffffffe960ULL),
      make_floatx80_init(0x3ffe, 0x85aac367cc488345ULL),
      make_floatx80_init(0xbffd, 0xf4aa7930676ef976ULL) },
    { make_floatx80_init(0xbffe, 0xe800000000006f10ULL),
      make_floatx80_init(0x3ffe, 0x88980e8092da5c14ULL),
      make_floatx80_init(0xbffd, 0xeecfe2feda4b47d8ULL) },
    { make_floatx80_init(0xbffe, 0xe000000000008a45ULL),
      make_floatx80_init(0x3ffe, 0x8b95c1e3ea8ba2a5ULL),
      make_floatx80_init(0xbffd, 0xe8d47c382ae8bab6ULL) },
    { make_floatx80_init(0xbffe, 0xd7ffffffffff8a9eULL),
      make_floatx80_init(0x3ffe, 0x8ea4398b45cd8116ULL),
      make_floatx80_init(0xbffd, 0xe2b78ce97464fdd4ULL) },
    { make_floatx80_init(0xbffe, 0xd0000000000019a0ULL),
      make_floatx80_init(0x3ffe, 0x91c3d373ab11b919ULL),
      make_floatx80_init(0xbffd, 0xdc785918a9dc8dceULL) },
    { make_floatx80_init(0xbffe, 0xc7ffffffffff14dfULL),
      make_floatx80_init(0x3ffe, 0x94f4efa8fef76836ULL),
      make_floatx80_init(0xbffd, 0xd61620ae02112f94ULL) },
    { make_floatx80_init(0xbffe, 0xc000000000006530ULL),
      make_floatx80_init(0x3ffe, 0x9837f0518db87fbbULL),
      make_floatx80_init(0xbffd, 0xcf901f5ce48f008aULL) },
    { make_floatx80_init(0xbffe, 0xb7ffffffffff1723ULL),
      make_floatx80_init(0x3ffe, 0x9b8d39b9d54eb74cULL),
      make_floatx80_init(0xbffd, 0xc8e58c8c55629168ULL) },
    { make_floatx80_init(0xbffe, 0xb00000000000b5e1ULL),
      make_floatx80_init(0x3ffe, 0x9ef5326091a0c366ULL),
      make_floatx80_init(0xbffd, 0xc2159b3edcbe7934ULL) },
    { make_floatx80_init(0xbffe, 0xa800000000006f8aULL),
      make_floatx80_init(0x3ffe, 0xa27043030c49370aULL),
      make_floatx80_init(0xbffd, 0xbb1f79f9e76d91ecULL) },
    { make_floatx80_init(0xbffe, 0x9fffffffffff816aULL),
      make_floatx80_init(0x3ffe, 0xa5fed6a9b15171cfULL),
      make_floatx80_init(0xbffd, 0xb40252ac9d5d1c62ULL) },
    { make_floatx80_init(0xbffe, 0x97ffffffffffb621ULL),
      make_floatx80_init(0x3ffe, 0xa9a15ab4ea7c30e6ULL),
      make_floatx80_init(0xbffd, 0xacbd4a962b079e34ULL) },
    { make_floatx80_init(0xbffe, 0x8fffffffffff162bULL),
      make_floatx80_init(0x3ffe, 0xad583eea42a1b886ULL),
      make_floatx80_init(0xbffd, 0xa54f822b7abc8ef4ULL) },
    { make_floatx80_init(0xbffe, 0x87ffffffffff4d34ULL),
      make_floatx80_init(0x3ffe, 0xb123f581d2ac7b51ULL),
      make_floatx80_init(0xbffd, 0x9db814fc5aa7095eULL) },
    { make_floatx80_init(0xbffe, 0x800000000000227dULL),
      make_floatx80_init(0x3ffe, 0xb504f333f9de539dULL),
      make_floatx80_init(0xbffd, 0x95f619980c4358c6ULL) },
    { make_floatx80_init(0xbffd, 0xefffffffffff3978ULL),
      make_floatx80_init(0x3ffe, 0xb8fbaf4762fbd0a1ULL),
      make_floatx80_init(0xbffd, 0x8e08a1713a085ebeULL) },
    { make_floatx80_init(0xbffd, 0xe00000000000df81ULL),
      make_floatx80_init(0x3ffe, 0xbd08a39f580bfd8cULL),
      make_floatx80_init(0xbffd, 0x85eeb8c14fe804e8ULL) },
    { make_floatx80_init(0xbffd, 0xd00000000000bccfULL),
      make_floatx80_init(0x3ffe, 0xc12c4cca667062f6ULL),
      make_floatx80_init(0xbffc, 0xfb4eccd6663e7428ULL) },
    { make_floatx80_init(0xbffd, 0xc00000000000eff0ULL),
      make_floatx80_init(0x3ffe, 0xc5672a1155069abeULL),
      make_floatx80_init(0xbffc, 0xea6357baabe59508ULL) },
    { make_floatx80_init(0xbffd, 0xb000000000000fe6ULL),
      make_floatx80_init(0x3ffe, 0xc9b9bd866e2f234bULL),
      make_floatx80_init(0xbffc, 0xd91909e6474372d4ULL) },
    { make_floatx80_init(0xbffd, 0x9fffffffffff2172ULL),
      make_floatx80_init(0x3ffe, 0xce248c151f84bf00ULL),
      make_floatx80_init(0xbffc, 0xc76dcfab81ed0400ULL) },
    { make_floatx80_init(0xbffd, 0x8fffffffffffafffULL),
      make_floatx80_init(0x3ffe, 0xd2a81d91f12afb2bULL),
      make_floatx80_init(0xbffc, 0xb55f89b83b541354ULL) },
    { make_floatx80_init(0xbffc, 0xffffffffffff81a3ULL),
      make_floatx80_init(0x3ffe, 0xd744fccad69d7d5eULL),
      make_floatx80_init(0xbffc, 0xa2ec0cd4a58a0a88ULL) },
    { make_floatx80_init(0xbffc, 0xdfffffffffff1568ULL),
      make_floatx80_init(0x3ffe, 0xdbfbb797daf25a44ULL),
      make_floatx80_init(0xbffc, 0x901121a0943696f0ULL) },
    { make_floatx80_init(0xbffc, 0xbfffffffffff68daULL),
      make_floatx80_init(0x3ffe, 0xe0ccdeec2a94f811ULL),
      make_floatx80_init(0xbffb, 0xf999089eab583f78ULL) },
    { make_floatx80_init(0xbffc, 0x9fffffffffff4690ULL),
      make_floatx80_init(0x3ffe, 0xe5b906e77c83657eULL),
      make_floatx80_init(0xbffb, 0xd237c8c41be4d410ULL) },
    { make_floatx80_init(0xbffb, 0xffffffffffff8aeeULL),
      make_floatx80_init(0x3ffe, 0xeac0c6e7dd24427cULL),
      make_floatx80_init(0xbffb, 0xa9f9c8c116ddec20ULL) },
    { make_floatx80_init(0xbffb, 0xbfffffffffff2d18ULL),
      make_floatx80_init(0x3ffe, 0xefe4b99bdcdb06ebULL),
      make_floatx80_init(0xbffb, 0x80da33211927c8a8ULL) },
    { make_floatx80_init(0xbffa, 0xffffffffffff8ccbULL),
      make_floatx80_init(0x3ffe, 0xf5257d152486d0f4ULL),
      make_floatx80_init(0xbffa, 0xada82eadb792f0c0ULL) },
    { make_floatx80_init(0xbff9, 0xffffffffffff11feULL),
      make_floatx80_init(0x3ffe, 0xfa83b2db722a0846ULL),
      make_floatx80_init(0xbff9, 0xaf89a491babef740ULL) },
    { floatx80_zero_init,
      make_floatx80_init(0x3fff, 0x8000000000000000ULL),
      floatx80_zero_init },
    { make_floatx80_init(0x3ff9, 0xffffffffffff2680ULL),
      make_floatx80_init(0x3fff, 0x82cd8698ac2b9f6fULL),
      make_floatx80_init(0x3ff9, 0xb361a62b0ae7dbc0ULL) },
    { make_floatx80_init(0x3ffb, 0x800000000000b500ULL),
      make_floatx80_init(0x3fff, 0x85aac367cc488345ULL),
      make_floatx80_init(0x3ffa, 0xb5586cf9891068a0ULL) },
    { make_floatx80_init(0x3ffb, 0xbfffffffffff4b67ULL),
      make_floatx80_init(0x3fff, 0x88980e8092da7cceULL),
      make_floatx80_init(0x3ffb, 0x8980e8092da7cce0ULL) },
    { make_floatx80_init(0x3ffb, 0xffffffffffffff57ULL),
      make_floatx80_init(0x3fff, 0x8b95c1e3ea8bd6dfULL),
      make_floatx80_init(0x3ffb, 0xb95c1e3ea8bd6df0ULL) },
    { make_floatx80_init(0x3ffc, 0x9fffffffffff811fULL),
      make_floatx80_init(0x3fff, 0x8ea4398b45cd4780ULL),
      make_floatx80_init(0x3ffb, 0xea4398b45cd47800ULL) },
    { make_floatx80_init(0x3ffc, 0xbfffffffffff9980ULL),
      make_floatx80_init(0x3fff, 0x91c3d373ab11b919ULL),
      make_floatx80_init(0x3ffc, 0x8e1e9b9d588dc8c8ULL) },
    { make_floatx80_init(0x3ffc, 0xdffffffffffff631ULL),
      make_floatx80_init(0x3fff, 0x94f4efa8fef70864ULL),
      make_floatx80_init(0x3ffc, 0xa7a77d47f7b84320ULL) },
    { make_floatx80_init(0x3ffc, 0xffffffffffff2499ULL),
      make_floatx80_init(0x3fff, 0x9837f0518db892d4ULL),
      make_floatx80_init(0x3ffc, 0xc1bf828c6dc496a0ULL) },
    { make_floatx80_init(0x3ffd, 0x8fffffffffff80fbULL),
      make_floatx80_init(0x3fff, 0x9b8d39b9d54e3a79ULL),
      make_floatx80_init(0x3ffc, 0xdc69cdceaa71d3c8ULL) },
    { make_floatx80_init(0x3ffd, 0x9fffffffffffbc23ULL),
      make_floatx80_init(0x3fff, 0x9ef5326091a10313ULL),
      make_floatx80_init(0x3ffc, 0xf7a993048d081898ULL) },
    { make_floatx80_init(0x3ffd, 0xafffffffffff20ecULL),
      make_floatx80_init(0x3fff, 0xa27043030c49370aULL),
      make_floatx80_init(0x3ffd, 0x89c10c0c3124dc28ULL) },
    { make_floatx80_init(0x3ffd, 0xc00000000000fd2cULL),
      make_floatx80_init(0x3fff, 0xa5fed6a9b15171cfULL),
      make_floatx80_init(0x3ffd, 0x97fb5aa6c545c73cULL) },
    { make_floatx80_init(0x3ffd, 0xd0000000000093beULL),
      make_floatx80_init(0x3fff, 0xa9a15ab4ea7c30e6ULL),
      make_floatx80_init(0x3ffd, 0xa6856ad3a9f0c398ULL) },
    { make_floatx80_init(0x3ffd, 0xe00000000000c2aeULL),
      make_floatx80_init(0x3fff, 0xad583eea42a17876ULL),
      make_floatx80_init(0x3ffd, 0xb560fba90a85e1d8ULL) },
    { make_floatx80_init(0x3ffd, 0xefffffffffff1e3fULL),
      make_floatx80_init(0x3fff, 0xb123f581d2abef6cULL),
      make_floatx80_init(0x3ffd, 0xc48fd6074aafbdb0ULL) },
    { make_floatx80_init(0x3ffd, 0xffffffffffff1c23ULL),
      make_floatx80_init(0x3fff, 0xb504f333f9de2cadULL),
      make_floatx80_init(0x3ffd, 0xd413cccfe778b2b4ULL) },
    { make_floatx80_init(0x3ffe, 0x8800000000006344ULL),
      make_floatx80_init(0x3fff, 0xb8fbaf4762fbd0a1ULL),
      make_floatx80_init(0x3ffd, 0xe3eebd1d8bef4284ULL) },
    { make_floatx80_init(0x3ffe, 0x9000000000005d67ULL),
      make_floatx80_init(0x3fff, 0xbd08a39f580c668dULL),
      make_floatx80_init(0x3ffd, 0xf4228e7d60319a34ULL) },
    { make_floatx80_init(0x3ffe, 0x9800000000009127ULL),
      make_floatx80_init(0x3fff, 0xc12c4cca6670e042ULL),
      make_floatx80_init(0x3ffe, 0x82589994cce1c084ULL) },
    { make_floatx80_init(0x3ffe, 0x9fffffffffff06f9ULL),
      make_floatx80_init(0x3fff, 0xc5672a11550655c3ULL),
      make_floatx80_init(0x3ffe, 0x8ace5422aa0cab86ULL) },
    { make_floatx80_init(0x3ffe, 0xa7fffffffffff80dULL),
      make_floatx80_init(0x3fff, 0xc9b9bd866e2f234bULL),
      make_floatx80_init(0x3ffe, 0x93737b0cdc5e4696ULL) },
    { make_floatx80_init(0x3ffe, 0xafffffffffff1470ULL),
      make_floatx80_init(0x3fff, 0xce248c151f83fd69ULL),
      make_floatx80_init(0x3ffe, 0x9c49182a3f07fad2ULL) },
    { make_floatx80_init(0x3ffe, 0xb800000000000e0aULL),
      make_floatx80_init(0x3fff, 0xd2a81d91f12aec5cULL),
      make_floatx80_init(0x3ffe, 0xa5503b23e255d8b8ULL) },
    { make_floatx80_init(0x3ffe, 0xc00000000000b7faULL),
      make_floatx80_init(0x3fff, 0xd744fccad69dd630ULL),
      make_floatx80_init(0x3ffe, 0xae89f995ad3bac60ULL) },
    { make_floatx80_init(0x3ffe, 0xc800000000003aa6ULL),
      make_floatx80_init(0x3fff, 0xdbfbb797daf25a44ULL),
      make_floatx80_init(0x3ffe, 0xb7f76f2fb5e4b488ULL) },
    { make_floatx80_init(0x3ffe, 0xd00000000000a6aeULL),
      make_floatx80_init(0x3fff, 0xe0ccdeec2a954685ULL),
      make_floatx80_init(0x3ffe, 0xc199bdd8552a8d0aULL) },
    { make_floatx80_init(0x3ffe, 0xd800000000004165ULL),
      make_floatx80_init(0x3fff, 0xe5b906e77c837155ULL),
      make_floatx80_init(0x3ffe, 0xcb720dcef906e2aaULL) },
    { make_floatx80_init(0x3ffe, 0xe00000000000582cULL),
      make_floatx80_init(0x3fff, 0xeac0c6e7dd24713aULL),
      make_floatx80_init(0x3ffe, 0xd5818dcfba48e274ULL) },
    { make_floatx80_init(0x3ffe, 0xe800000000001a5dULL),
      make_floatx80_init(0x3fff, 0xefe4b99bdcdb06ebULL),
      make_floatx80_init(0x3ffe, 0xdfc97337b9b60dd6ULL) },
    { make_floatx80_init(0x3ffe, 0xefffffffffffc1efULL),
      make_floatx80_init(0x3fff, 0xf5257d152486a2faULL),
      make_floatx80_init(0x3ffe, 0xea4afa2a490d45f4ULL) },
    { make_floatx80_init(0x3ffe, 0xf800000000001069ULL),
      make_floatx80_init(0x3fff, 0xfa83b2db722a0e5cULL),
      make_floatx80_init(0x3ffe, 0xf50765b6e4541cb8ULL) },
    { make_floatx80_init(0x3fff, 0x8000000000000000ULL),
      make_floatx80_init(0x4000, 0x8000000000000000ULL),
      make_floatx80_init(0x3fff, 0x8000000000000000ULL) },
};

void HELPER(f2xm1)(CPUX86State *env)
{
    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_stack_underflow_dest(env, env->fpstt, false);
        return;
    }
    env->fpus &= ~0x0200; /* C1 = 0 */
    int old_flags = save_exception_flags(env);
    floatx80 orig_st0 = ST0;
    uint64_t sig = extractFloatx80Frac(ST0);
    int32_t exp = extractFloatx80Exp(ST0);
    bool sign = extractFloatx80Sign(ST0);

    if (floatx80_invalid_encoding(ST0, &env->fp_status)) {
        float_raise(float_flag_invalid, &env->fp_status);
        ST0 = floatx80_default_nan(&env->fp_status);
    } else if (floatx80_is_any_nan(ST0)) {
        if (floatx80_is_signaling_nan(ST0, &env->fp_status)) {
            float_raise(float_flag_invalid, &env->fp_status);
            ST0 = floatx80_silence_nan(ST0, &env->fp_status);
        }
    } else if (exp > 0x3fff ||
               (exp == 0x3fff && sig != (0x8000000000000000ULL))) {
        /* Out of range for the instruction, treat as invalid.  */
        float_raise(float_flag_invalid, &env->fp_status);
        ST0 = floatx80_default_nan(&env->fp_status);
    } else if (exp == 0x3fff) {
        /* Argument 1 or -1: x87 hardware raises PE on non-zero finite F2XM1. */
        float_raise(float_flag_inexact, &env->fp_status);
        if (sign) {
            ST0 = make_floatx80(0xbffe, 0x8000000000000000ULL);
        }
    } else if (exp < 0x3fb0) {
        if (!floatx80_is_zero(ST0)) {
            /*
             * Multiplying the argument by an extra-precision version
             * of log(2) is sufficiently precise.  Zero arguments are
             * returned unchanged.
             */
            uint64_t sig0, sig1, sig2;
            if (exp == 0) {
                float_raise(float_flag_input_denormal_used, &env->fp_status);
                normalizeFloatx80Subnormal(sig, &exp, &sig);
            }
            mul128By64To192(ln2_sig_high, ln2_sig_low, sig, &sig0, &sig1,
                            &sig2);
            /* This result is inexact.  */
            sig1 |= 1;
            ST0 = normalizeRoundAndPackFloatx80(floatx80_precision_x,
                                                sign, exp, sig0, sig1,
                                                &env->fp_status);
        }
    } else {
        floatx80 tmp, y, accum;
        bool asign, bsign;
        int32_t n, aexp, bexp;
        uint64_t asig0, asig1, asig2, bsig0, bsig1;
        FloatRoundMode save_mode = get_float_rounding_mode(&env->fp_status);
        FloatX80RoundPrec save_prec =
            get_floatx80_rounding_precision(&env->fp_status);
        set_float_rounding_mode(float_round_nearest_even, &env->fp_status);
        set_floatx80_rounding_precision(floatx80_precision_x, &env->fp_status);

        /* Find the nearest multiple of 1/32 to the argument.  */
        tmp = floatx80_scalbn(ST0, 5, &env->fp_status);
        n = 32 + floatx80_to_int32(tmp, &env->fp_status);
        y = floatx80_sub(ST0, f2xm1_table[n].t, &env->fp_status);

        if (floatx80_is_zero(y)) {
            /*
             * Use the value of 2^t - 1 from the table, to avoid
             * needing to special-case zero as a result of
             * multiplication below.
             */
            ST0 = f2xm1_table[n].t;
            set_float_exception_flags(float_flag_inexact, &env->fp_status);
            set_float_rounding_mode(save_mode, &env->fp_status);
        } else {
            /*
             * Compute the lower parts of a polynomial expansion for
             * (2^y - 1) / y.
             */
            accum = floatx80_mul(f2xm1_coeff_7, y, &env->fp_status);
            accum = floatx80_add(f2xm1_coeff_6, accum, &env->fp_status);
            accum = floatx80_mul(accum, y, &env->fp_status);
            accum = floatx80_add(f2xm1_coeff_5, accum, &env->fp_status);
            accum = floatx80_mul(accum, y, &env->fp_status);
            accum = floatx80_add(f2xm1_coeff_4, accum, &env->fp_status);
            accum = floatx80_mul(accum, y, &env->fp_status);
            accum = floatx80_add(f2xm1_coeff_3, accum, &env->fp_status);
            accum = floatx80_mul(accum, y, &env->fp_status);
            accum = floatx80_add(f2xm1_coeff_2, accum, &env->fp_status);
            accum = floatx80_mul(accum, y, &env->fp_status);
            accum = floatx80_add(f2xm1_coeff_1, accum, &env->fp_status);
            accum = floatx80_mul(accum, y, &env->fp_status);
            accum = floatx80_add(f2xm1_coeff_0_low, accum, &env->fp_status);

            /*
             * The full polynomial expansion is f2xm1_coeff_0 + accum
             * (where accum has much lower magnitude, and so, in
             * particular, carry out of the addition is not possible).
             * (This expansion is only accurate to about 70 bits, not
             * 128 bits.)
             */
            aexp = extractFloatx80Exp(f2xm1_coeff_0);
            asign = extractFloatx80Sign(f2xm1_coeff_0);
            shift128RightJamming(extractFloatx80Frac(accum), 0,
                                 aexp - extractFloatx80Exp(accum),
                                 &asig0, &asig1);
            bsig0 = extractFloatx80Frac(f2xm1_coeff_0);
            bsig1 = 0;
            if (asign == extractFloatx80Sign(accum)) {
                add128(bsig0, bsig1, asig0, asig1, &asig0, &asig1);
            } else {
                sub128(bsig0, bsig1, asig0, asig1, &asig0, &asig1);
            }
            /* And thus compute an approximation to 2^y - 1.  */
            mul128By64To192(asig0, asig1, extractFloatx80Frac(y),
                            &asig0, &asig1, &asig2);
            aexp += extractFloatx80Exp(y) - 0x3ffe;
            asign ^= extractFloatx80Sign(y);
            if (n != 32) {
                /*
                 * Multiply this by the precomputed value of 2^t and
                 * add that of 2^t - 1.
                 */
                mul128By64To192(asig0, asig1,
                                extractFloatx80Frac(f2xm1_table[n].exp2),
                                &asig0, &asig1, &asig2);
                aexp += extractFloatx80Exp(f2xm1_table[n].exp2) - 0x3ffe;
                bexp = extractFloatx80Exp(f2xm1_table[n].exp2m1);
                bsig0 = extractFloatx80Frac(f2xm1_table[n].exp2m1);
                bsig1 = 0;
                if (bexp < aexp) {
                    shift128RightJamming(bsig0, bsig1, aexp - bexp,
                                         &bsig0, &bsig1);
                } else if (aexp < bexp) {
                    shift128RightJamming(asig0, asig1, bexp - aexp,
                                         &asig0, &asig1);
                    aexp = bexp;
                }
                /* The sign of 2^t - 1 is always that of the result.  */
                bsign = extractFloatx80Sign(f2xm1_table[n].exp2m1);
                if (asign == bsign) {
                    /* Avoid possible carry out of the addition.  */
                    shift128RightJamming(asig0, asig1, 1,
                                         &asig0, &asig1);
                    shift128RightJamming(bsig0, bsig1, 1,
                                         &bsig0, &bsig1);
                    ++aexp;
                    add128(asig0, asig1, bsig0, bsig1, &asig0, &asig1);
                } else {
                    sub128(bsig0, bsig1, asig0, asig1, &asig0, &asig1);
                    asign = bsign;
                }
            }
            set_float_rounding_mode(save_mode, &env->fp_status);
            set_float_exception_flags(get_float_exception_flags(&env->fp_status) &
                                      ~float_flag_round_up, &env->fp_status);
            /* This result is inexact.  */
            asig1 |= 1;
            ST0 = normalizeRoundAndPackFloatx80(floatx80_precision_x,
                                                asign, aexp, asig0, asig1,
                                                &env->fp_status);
        }

        set_floatx80_rounding_precision(save_prec, &env->fp_status);
    }
    {
        int new_flags = get_float_exception_flags(&env->fp_status);
        int pre_flags;
        if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
            ST0 = orig_st0;
            set_float_exception_flags(pre_flags, &env->fp_status);
        }
    }
    merge_exception_flags(env, old_flags);
}

/*
 * Deterministic 80-bit SoftFloat x87 trigonometry (FSIN, FCOS, FSINCOS, FPTAN).
 *
 * Implements IA-32 architectural semantics independent of host libm and CW.PC:
 *  - Domain check: |ST(0)| >= 2^63 sets C2=1, C1=0, leaves stack untouched.
 *  - Argument reduction modulo P/2 using the IA-32 66-bit pi constant
 *    (P/2 = 0x3243f6a8885a308d3 * 2^-65), exact across (-2^63, 2^63).
 *  - 128-bit unsigned fixed-point Horner evaluation on |r| <= P/4 (>110 bits
 *    internal accuracy) rounded to 64-bit extended precision (PC=64) under
 *    current CW.RC with exact PE, UE, DE, IE, C1, C2, and 2-result stack rules.
 */
enum {
    X87_TRIG_SIN = 0,
    X87_TRIG_COS = 1,
    X87_TRIG_SINCOS = 2,
    X87_TRIG_TAN = 3,
};

static inline void x87_mul128_q128(uint64_t a0, uint64_t a1,
                                   uint64_t b0, uint64_t b1,
                                   uint64_t *z0, uint64_t *z1)
{
#ifdef __SIZEOF_INT128__
    __uint128_t p00 = (__uint128_t)a0 * b0;
    __uint128_t p01 = (__uint128_t)a0 * b1;
    __uint128_t p10 = (__uint128_t)a1 * b0;
    __uint128_t p11 = (__uint128_t)a1 * b1;
    uint64_t mid1 = (uint64_t)p01 + (uint64_t)p10;
    uint64_t carry = (mid1 < (uint64_t)p01);
    uint64_t p11h = (uint64_t)(p11 >> 64);
    __uint128_t res;

    mid1 += p11h;
    carry += (mid1 < p11h);
    res = p00 + (p01 >> 64) + (p10 >> 64) + carry;
    *z0 = (uint64_t)(res >> 64);
    *z1 = (uint64_t)res;
#else
    uint64_t p00h, p00l, p01h, p01l, p10h, p10l, p11h, p11l;
    uint64_t mid0, mid1, carry, c2;

    mul64To128(a0, b0, &p00h, &p00l);
    mul64To128(a0, b1, &p01h, &p01l);
    mul64To128(a1, b0, &p10h, &p10l);
    mul64To128(a1, b1, &p11h, &p11l);

    mid1 = p01l + p10l;
    carry = (mid1 < p01l);
    mid1 += p11h;
    carry += (mid1 < p11h);

    mid0 = p00l + p01h;
    c2 = (mid0 < p00l);
    mid0 += p10h;
    c2 += (mid0 < p10h);
    mid0 += carry;
    c2 += (mid0 < carry);

    *z1 = mid0;
    *z0 = p00h + c2;
#endif
}

typedef struct {
    uint64_t hi;
    uint64_t lo;
} X87TrigQ128;

/* Exact Q0.128 Taylor coefficients floor(2^128 / (2k+1)!) for k = 1..14. */
static const X87TrigQ128 x87_sin_taylor_q128[15] = {
    { 0ULL, 0ULL },
    { 0x2aaaaaaaaaaaaaaaULL, 0xaaaaaaaaaaaaaaaaULL },
    { 0x0222222222222222ULL, 0x2222222222222222ULL },
    { 0x000d00d00d00d00dULL, 0x00d00d00d00d00d0ULL },
    { 0x00002e3bc74aad8eULL, 0x671f5583911ca002ULL },
    { 0x0000006b99159fd5ULL, 0x138e3f9d1f92e0dfULL },
    { 0x00000000b092309dULL, 0x43684be51c198e91ULL },
    { 0x0000000000d73f9fULL, 0x399dc0f88ec32b58ULL },
    { 0x000000000000ca96ULL, 0x3b81856a53593028ULL },
    { 0x0000000000000097ULL, 0xa4da340a0ab92650ULL },
    { 0x0000000000000000ULL, 0x5c6e3bdb73d5c62fULL },
    { 0x0000000000000000ULL, 0x002ec368262c7033ULL },
    { 0x0000000000000000ULL, 0x000013f3ccdd165fULL },
    { 0x0000000000000000ULL, 0x0000000746ac70b7ULL },
    { 0x0000000000000000ULL, 0x00000000024b3f31ULL },
};

/* Exact Q0.128 Taylor coefficients floor(2^128 / (2k)!) for k = 1..14. */
static const X87TrigQ128 x87_cos_taylor_q128[15] = {
    { 0ULL, 0ULL },
    { 0x8000000000000000ULL, 0x0000000000000000ULL },
    { 0x0aaaaaaaaaaaaaaaULL, 0xaaaaaaaaaaaaaaaaULL },
    { 0x005b05b05b05b05bULL, 0x05b05b05b05b05b0ULL },
    { 0x0001a01a01a01a01ULL, 0xa01a01a01a01a01aULL },
    { 0x0000049f93edde27ULL, 0xd71cbbc05b4fa999ULL },
    { 0x00000008f76c77fcULL, 0x6c4bdaa26d4c3d67ULL },
    { 0x000000000c9cba54ULL, 0x603e4e905d6f8a2eULL },
    { 0x00000000000d73f9ULL, 0xf399dc0f88ec32b5ULL },
    { 0x0000000000000b41ULL, 0x3c31dcbecbbdd802ULL },
    { 0x0000000000000007ULL, 0x950ae900808941eaULL },
    { 0x0000000000000000ULL, 0x04338e5b6dfe14a5ULL },
    { 0x0000000000000000ULL, 0x0001f2cf01972f57ULL },
    { 0x0000000000000000ULL, 0x000000c4742fe352ULL },
    { 0x0000000000000000ULL, 0x0000000042862898ULL },
};

static void x87_div128_norm(uint64_t n0, uint64_t n1,
                            uint64_t d0, uint64_t d1,
                            uint64_t *q0_out, uint64_t *q1_out, int *exp_adj)
{
    uint64_t r0 = n0, r1 = n1;
    uint64_t r_carry = 0;
    uint64_t q[2] = { 0, 0 };
    int w, b;

    if (r0 > d0 || (r0 == d0 && r1 >= d1)) {
        *exp_adj = 0;
    } else {
        r_carry = r0 >> 63;
        r0 = (r0 << 1) | (r1 >> 63);
        r1 <<= 1;
        *exp_adj = -1;
    }

    for (w = 0; w < 2; w++) {
        uint64_t qw = 0;
        for (b = 63; b >= 0; b--) {
            if (r_carry || r0 > d0 || (r0 == d0 && r1 >= d1)) {
                uint64_t borrow = (r0 < d0) || (r0 == d0 && r1 < d1);
                qw |= (1ULL << b);
                sub128(r0, r1, d0, d1, &r0, &r1);
                r_carry -= borrow;
            }
            r_carry = r0 >> 63;
            r0 = (r0 << 1) | (r1 >> 63);
            r1 <<= 1;
        }
        q[w] = qw;
    }

    *q0_out = q[0];
    *q1_out = q[1] | ((r_carry | r0 | r1) != 0);
}

static void x87_trig_eval_128(int kind, bool sign, int32_t exp, uint64_t sig,
                              bool *sin_sign_out, int32_t *sin_exp_out,
                              uint64_t *sin_sig0_out, uint64_t *sin_sig1_out,
                              bool *cos_sign_out, int32_t *cos_exp_out,
                              uint64_t *cos_sig0_out, uint64_t *cos_sig1_out)
{
    /* Exact IA-32 66-bit pi/2: M_PIO2 = 0x3243f6a8885a308d3 * 2^-65 */
    const uint64_t M_HI = 3ULL;
    const uint64_t M_LO = 0x243f6a8885a308d3ULL;
    /* floor(M_PIO2 / 2) = (1 << 64) | 0x921fb54442d18469 */
    const uint64_t HM_HI = 1ULL;
    const uint64_t HM_LO = 0x921fb54442d18469ULL;
    /* floor(2^128 * 2 / pi_66) */
    const uint64_t INV_HI = 0xa2f9836e4e441529ULL;
    const uint64_t INV_LO = 0xf9a65391e4115727ULL;

    int32_t e = exp - 0x3fff;
    uint64_t q = 0;
    bool r_neg = false;
    int32_t r_exp;
    uint64_t r_sig0, r_sig1;
    int32_t s_exp = 0, c_exp = 0;
    uint64_t s_sig0 = 0, s_sig1 = 0, c_sig0 = 0, c_sig1 = 0;

    if (e < -1 || (e == -1 && sig <= 0xc90fdaa22168c234ULL)) {
        r_exp = exp;
        r_sig0 = sig;
        r_sig1 = 0;
    } else {
        /* X_int = |x| * 2^65 = sig << (e + 2), with s = e + 2 in [1, 64] */
        int s = e + 2;
        uint64_t x_hi, x_lo, p0h, p0l, p1h, p1l, pm_hi, pm_lo, d_hi, d_lo;
        bool neg;
        int sh = 127 - e;

        if (s == 64) {
            x_hi = sig;
            x_lo = 0;
        } else {
            x_hi = sig >> (64 - s);
            x_lo = sig << s;
        }

        mul64To128(sig, INV_HI, &p0h, &p0l);
        mul64To128(sig, INV_LO, &p1h, &p1l);
        p0l += p1h;
        p0h += (p0l < p1h);

        if (sh == 128) {
            q = p0h >> 63;
        } else {
            int k = sh - 64; /* in [1, 63] */
            q = p0h >> k;
            if ((p0h >> (k - 1)) & 1) {
                q++;
            }
        }

        mul64To128(q, M_LO, &pm_hi, &pm_lo);
        pm_hi += q * M_HI;

        sub128(x_hi, x_lo, pm_hi, pm_lo, &d_hi, &d_lo);
        neg = ((int64_t)d_hi < 0);
        if (neg) {
            sub128(0, 0, d_hi, d_lo, &d_hi, &d_lo);
        }

        while (d_hi > HM_HI || (d_hi == HM_HI && d_lo > HM_LO)) {
            if (!neg) {
                q++;
                if (d_hi > M_HI || (d_hi == M_HI && d_lo >= M_LO)) {
                    sub128(d_hi, d_lo, M_HI, M_LO, &d_hi, &d_lo);
                } else {
                    sub128(M_HI, M_LO, d_hi, d_lo, &d_hi, &d_lo);
                    neg = true;
                }
            } else {
                q--;
                if (d_hi > M_HI || (d_hi == M_HI && d_lo >= M_LO)) {
                    sub128(d_hi, d_lo, M_HI, M_LO, &d_hi, &d_lo);
                } else {
                    sub128(M_HI, M_LO, d_hi, d_lo, &d_hi, &d_lo);
                    neg = false;
                }
            }
        }
        r_neg = neg;

        if (d_hi != 0) {
            int lz = clz64(d_hi);
            r_sig0 = (d_hi << lz) | (lz ? (d_lo >> (64 - lz)) : 0);
            r_sig1 = lz ? (d_lo << lz) : d_lo;
            r_exp = 0x3fff + (62 - lz);
        } else if (d_lo != 0) {
            int lz = clz64(d_lo);
            r_sig0 = d_lo << lz;
            r_sig1 = 0;
            r_exp = 0x3fff + (-2 - lz);
        } else {
            r_sig0 = 0;
            r_sig1 = 0;
            r_exp = 0;
        }
    }

    if (r_sig0 == 0 && r_sig1 == 0) {
        s_exp = 0;
        s_sig0 = 0;
        s_sig1 = 0;
        c_exp = 0x3fff;
        c_sig0 = 1ULL << 63;
        c_sig1 = 0;
    } else if (r_exp < 0x3fff - 40) {
        /* |r| < 2^-40: sin(|r|) = |r| - eps, cos(|r|) = 1 - eps */
        s_exp = r_exp;
        s_sig0 = r_sig0;
        s_sig1 = r_sig1;
        sub128(s_sig0, s_sig1, 0, 1, &s_sig0, &s_sig1);
        if ((s_sig0 >> 63) == 0) {
            s_sig0 = (s_sig0 << 1) | (s_sig1 >> 63);
            s_sig1 = (s_sig1 << 1) | 1;
            s_exp--;
        }
        c_exp = 0x3ffe;
        c_sig0 = ~0ULL;
        c_sig1 = ~0ULL;
    } else {
        /*
         * Division-free Q0.128 Taylor Horner for sin(|r|)/|r| and cos(|r|),
         * |r| <= pi/4 (u = r^2 < 0.617, truncation error < 2^-123).
         * Only evaluate the series needed for (kind, quadrant).
         */
        bool want_s = (kind == X87_TRIG_SINCOS || kind == X87_TRIG_TAN ||
                       (kind == X87_TRIG_SIN ? ((q & 1) == 0) : ((q & 1) != 0)));
        bool want_c = (kind == X87_TRIG_SINCOS || kind == X87_TRIG_TAN ||
                       (kind == X87_TRIG_COS ? ((q & 1) == 0) : ((q & 1) != 0)));
        int sh = 0x3ffe - r_exp;
        uint64_t rq0, rq1, u0, u1;
        int k;

        shift128RightJamming(r_sig0, r_sig1, sh, &rq0, &rq1);
        x87_mul128_q128(rq0, rq1, rq0, rq1, &u0, &u1);

        if (want_s) {
            uint64_t a0 = x87_sin_taylor_q128[14].hi;
            uint64_t a1 = x87_sin_taylor_q128[14].lo;
            uint64_t p0, p1, ts0, ts1;

            for (k = 13; k >= 1; k--) {
                x87_mul128_q128(u0, u1, a0, a1, &p0, &p1);
                sub128(x87_sin_taylor_q128[k].hi, x87_sin_taylor_q128[k].lo,
                       p0, p1, &a0, &a1);
            }
            x87_mul128_q128(u0, u1, a0, a1, &p0, &p1);
            sub128(0, 0, p0, p1, &ts0, &ts1);

            x87_mul128_q128(r_sig0, r_sig1, ts0, ts1, &s_sig0, &s_sig1);
            s_exp = r_exp;
            while ((s_sig0 >> 63) == 0 && (s_sig0 | s_sig1) != 0) {
                s_sig0 = (s_sig0 << 1) | (s_sig1 >> 63);
                s_sig1 <<= 1;
                s_exp--;
            }
        }

        if (want_c) {
            uint64_t a0 = x87_cos_taylor_q128[14].hi;
            uint64_t a1 = x87_cos_taylor_q128[14].lo;
            uint64_t p0, p1;

            for (k = 13; k >= 1; k--) {
                x87_mul128_q128(u0, u1, a0, a1, &p0, &p1);
                sub128(x87_cos_taylor_q128[k].hi, x87_cos_taylor_q128[k].lo,
                       p0, p1, &a0, &a1);
            }
            x87_mul128_q128(u0, u1, a0, a1, &p0, &p1);
            sub128(0, 0, p0, p1, &c_sig0, &c_sig1);
            c_exp = 0x3ffe;
        }
    }

    switch (q & 3) {
    case 0:
        *sin_sign_out = r_neg ^ sign;
        *sin_exp_out = s_exp;
        *sin_sig0_out = s_sig0;
        *sin_sig1_out = s_sig1;
        *cos_sign_out = false;
        *cos_exp_out = c_exp;
        *cos_sig0_out = c_sig0;
        *cos_sig1_out = c_sig1;
        break;
    case 1:
        *sin_sign_out = sign;
        *sin_exp_out = c_exp;
        *sin_sig0_out = c_sig0;
        *sin_sig1_out = c_sig1;
        *cos_sign_out = !r_neg;
        *cos_exp_out = s_exp;
        *cos_sig0_out = s_sig0;
        *cos_sig1_out = s_sig1;
        break;
    case 2:
        *sin_sign_out = (!r_neg) ^ sign;
        *sin_exp_out = s_exp;
        *sin_sig0_out = s_sig0;
        *sin_sig1_out = s_sig1;
        *cos_sign_out = true;
        *cos_exp_out = c_exp;
        *cos_sig0_out = c_sig0;
        *cos_sig1_out = c_sig1;
        break;
    default:
        *sin_sign_out = !sign;
        *sin_exp_out = c_exp;
        *sin_sig0_out = c_sig0;
        *sin_sig1_out = c_sig1;
        *cos_sign_out = r_neg;
        *cos_exp_out = s_exp;
        *cos_sig0_out = s_sig0;
        *cos_sig1_out = s_sig1;
        break;
    }
}

static void x87_trig_helper(CPUX86State *env, int kind)
{
    bool two_out = (kind == X87_TRIG_SINCOS || kind == X87_TRIG_TAN);
    int old_flags;
    floatx80 x;
    bool sign;
    int32_t exp;
    uint64_t sig;

    if (unlikely(env->fptags[env->fpstt] != 0)) {
        env->fpus &= ~0x0400; /* C2 = 0 */
        if (two_out) {
            fpu_stack_fault_2out(env, false);
        } else {
            fpu_stack_underflow_dest(env, env->fpstt, false);
        }
        return;
    }
    if (two_out && unlikely(env->fptags[(env->fpstt - 1) & 7] == 0)) {
        env->fpus &= ~0x0400; /* C2 = 0 */
        fpu_stack_fault_2out(env, true);
        return;
    }

    old_flags = save_exception_flags(env);
    x = ST0;
    sign = extractFloatx80Sign(x);
    exp = extractFloatx80Exp(x);
    sig = extractFloatx80Frac(x);

    /* Invalid encodings (unnormal/pseudo-Inf/pseudo-NaN) and +/-Inf -> #I */
    if (floatx80_invalid_encoding(x, &env->fp_status) ||
        floatx80_is_infinity(x, &env->fp_status)) {
        env->fpus &= ~0x0600; /* C2 = 0, C1 = 0 */
        float_raise(float_flag_invalid, &env->fp_status);
        if (env->fpuc & FPUS_IE) {
            floatx80 qnan = floatx80_default_nan(&env->fp_status);
            ST0 = qnan;
            if (two_out) {
                fpush(env);
                ST0 = qnan;
            }
        }
        merge_exception_flags(env, old_flags);
        return;
    }

    /* SNaN / QNaN */
    if (floatx80_is_any_nan(x)) {
        floatx80 res = x;
        env->fpus &= ~0x0600; /* C2 = 0, C1 = 0 */
        if (floatx80_is_signaling_nan(x, &env->fp_status)) {
            float_raise(float_flag_invalid, &env->fp_status);
            if (!(env->fpuc & FPUS_IE)) {
                merge_exception_flags(env, old_flags);
                return;
            }
            res = floatx80_silence_nan(x, &env->fp_status);
        }
        ST0 = res;
        if (two_out) {
            fpush(env);
            ST0 = res;
        }
        merge_exception_flags(env, old_flags);
        return;
    }

    /* Out of architectural range: |x| >= 2^63 -> C2=1, C1=0, stack untouched */
    if (exp >= 0x403e) {
        env->fpus = (env->fpus & ~0x0200) | 0x0400; /* C2 = 1, C1 = 0 */
        merge_exception_flags(env, old_flags);
        return;
    }

    env->fpus &= ~0x0600; /* C2 = 0, C1 = 0 */

    /* Exact +/-0.0 */
    if (exp == 0 && sig == 0) {
        if (kind == X87_TRIG_COS) {
            ST0 = floatx80_one;
        } else if (two_out) {
            ST0 = x;
            fpush(env);
            ST0 = floatx80_one;
        } else {
            ST0 = x;
        }
        merge_exception_flags(env, old_flags);
        return;
    }

    /* Denormal or pseudo-denormal input */
    if (exp == 0) {
        floatx80 sin_res;
        float_raise(float_flag_input_denormal_used, &env->fp_status);
        if (!(env->fpuc & FPUS_DE)) {
            merge_exception_flags(env, old_flags);
            return;
        }
        float_raise(float_flag_inexact, &env->fp_status);
        if ((sig >> 63) == 0) {
            if (kind != X87_TRIG_COS) {
                float_raise(float_flag_underflow, &env->fp_status);
            }
            if (!(env->fpuc & FPUS_UE)) {
                int32_t nexp;
                uint64_t nsig;
                normalizeFloatx80Subnormal(sig, &nexp, &nsig);
                sin_res = make_floatx80((sign << 15) | (uint16_t)(nexp + 24576),
                                        nsig);
            } else {
                sin_res = x;
            }
        } else {
            sin_res = make_floatx80((sign << 15) | 1, sig);
        }
        if (kind == X87_TRIG_COS) {
            ST0 = floatx80_one;
        } else if (two_out) {
            ST0 = sin_res;
            fpush(env);
            ST0 = floatx80_one;
        } else {
            ST0 = sin_res;
        }
        merge_exception_flags(env, old_flags);
        return;
    }

    /* Tiny normal input (|x| <= 2^-68): sin(x) ~= tan(x) ~= x, cos(x) ~= 1.0 */
    if (exp <= 0x3fff - 68) {
        float_raise(float_flag_inexact, &env->fp_status);
        if (kind == X87_TRIG_COS) {
            ST0 = floatx80_one;
        } else if (two_out) {
            ST0 = x;
            fpush(env);
            ST0 = floatx80_one;
        } else {
            ST0 = x;
        }
        merge_exception_flags(env, old_flags);
        return;
    }

    /* Normal in-range input (2^-67 <= |x| < 2^63) */
    {
        bool sin_sign, cos_sign;
        int32_t sin_exp, cos_exp;
        uint64_t sin_sig0, sin_sig1, cos_sig0, cos_sig1;

        x87_trig_eval_128(kind, sign, exp, sig,
                          &sin_sign, &sin_exp, &sin_sig0, &sin_sig1,
                          &cos_sign, &cos_exp, &cos_sig0, &cos_sig1);

        switch (kind) {
        case X87_TRIG_SIN:
            ST0 = normalizeRoundAndPackFloatx80(floatx80_precision_x,
                                                sin_sign, sin_exp,
                                                sin_sig0, sin_sig1 | 1,
                                                &env->fp_status);
            break;
        case X87_TRIG_COS:
            ST0 = normalizeRoundAndPackFloatx80(floatx80_precision_x,
                                                cos_sign, cos_exp,
                                                cos_sig0, cos_sig1 | 1,
                                                &env->fp_status);
            break;
        case X87_TRIG_SINCOS: {
            floatx80 sin_res = normalizeRoundAndPackFloatx80(
                floatx80_precision_x, sin_sign, sin_exp,
                sin_sig0, sin_sig1 | 1, &env->fp_status);
            floatx80 cos_res;
            /* C1 reflects the final pushed result (cos) */
            set_float_exception_flags(get_float_exception_flags(&env->fp_status) &
                                      ~float_flag_round_up, &env->fp_status);
            cos_res = normalizeRoundAndPackFloatx80(
                floatx80_precision_x, cos_sign, cos_exp,
                cos_sig0, cos_sig1 | 1, &env->fp_status);
            ST0 = sin_res;
            fpush(env);
            ST0 = cos_res;
            break;
        }
        default: { /* X87_TRIG_TAN */
            uint64_t tq0, tq1;
            int adj;
            floatx80 tan_res;
            x87_div128_norm(sin_sig0, sin_sig1, cos_sig0, cos_sig1,
                            &tq0, &tq1, &adj);
            tan_res = normalizeRoundAndPackFloatx80(
                floatx80_precision_x, sin_sign ^ cos_sign,
                sin_exp - cos_exp + 0x3fff + adj,
                tq0, tq1 | 1, &env->fp_status);
            ST0 = tan_res;
            fpush(env);
            ST0 = floatx80_one;
            break;
        }
        }
    }
    merge_exception_flags(env, old_flags);
}

void HELPER(fptan)(CPUX86State *env)
{
    x87_trig_helper(env, X87_TRIG_TAN);
}

/* Values of pi/4, pi/2, 3pi/4 and pi, with 128-bit precision.  */
#define pi_4_exp 0x3ffe
#define pi_4_sig_high 0xc90fdaa22168c234ULL
#define pi_4_sig_low 0xc4c6628b80dc1cd1ULL
#define pi_2_exp 0x3fff
#define pi_2_sig_high 0xc90fdaa22168c234ULL
#define pi_2_sig_low 0xc4c6628b80dc1cd1ULL
#define pi_34_exp 0x4000
#define pi_34_sig_high 0x96cbe3f9990e91a7ULL
#define pi_34_sig_low 0x9394c9e8a0a5159dULL
#define pi_exp 0x4000
#define pi_sig_high 0xc90fdaa22168c234ULL
#define pi_sig_low 0xc4c6628b80dc1cd1ULL

/*
 * Polynomial coefficients for an approximation to atan(x), with only
 * odd powers of x used, for x in the interval [-1/16, 1/16].  (Unlike
 * for some other approximations, no low part is needed for the first
 * coefficient here to achieve a sufficiently accurate result, because
 * the coefficient in this minimax approximation is very close to
 * exactly 1.)
 */
#define fpatan_coeff_0 make_floatx80(0x3fff, 0x8000000000000000ULL)
#define fpatan_coeff_1 make_floatx80(0xbffd, 0xaaaaaaaaaaaaaa43ULL)
#define fpatan_coeff_2 make_floatx80(0x3ffc, 0xccccccccccbfe4f8ULL)
#define fpatan_coeff_3 make_floatx80(0xbffc, 0x92492491fbab2e66ULL)
#define fpatan_coeff_4 make_floatx80(0x3ffb, 0xe38e372881ea1e0bULL)
#define fpatan_coeff_5 make_floatx80(0xbffb, 0xba2c0104bbdd0615ULL)
#define fpatan_coeff_6 make_floatx80(0x3ffb, 0x9baf7ebf898b42efULL)

struct fpatan_data {
    /* High and low parts of atan(x).  */
    floatx80 atan_high, atan_low;
};

static const struct fpatan_data fpatan_table[9] = {
    { floatx80_zero_init,
      floatx80_zero_init },
    { make_floatx80_init(0x3ffb, 0xfeadd4d5617b6e33ULL),
      make_floatx80_init(0xbfb9, 0xdda19d8305ddc420ULL) },
    { make_floatx80_init(0x3ffc, 0xfadbafc96406eb15ULL),
      make_floatx80_init(0x3fbb, 0xdb8f3debef442fccULL) },
    { make_floatx80_init(0x3ffd, 0xb7b0ca0f26f78474ULL),
      make_floatx80_init(0xbfbc, 0xeab9bdba460376faULL) },
    { make_floatx80_init(0x3ffd, 0xed63382b0dda7b45ULL),
      make_floatx80_init(0x3fbc, 0xdfc88bd978751a06ULL) },
    { make_floatx80_init(0x3ffe, 0x8f005d5ef7f59f9bULL),
      make_floatx80_init(0x3fbd, 0xb906bc2ccb886e90ULL) },
    { make_floatx80_init(0x3ffe, 0xa4bc7d1934f70924ULL),
      make_floatx80_init(0x3fbb, 0xcd43f9522bed64f8ULL) },
    { make_floatx80_init(0x3ffe, 0xb8053e2bc2319e74ULL),
      make_floatx80_init(0xbfbc, 0xd3496ab7bd6eef0cULL) },
    { make_floatx80_init(0x3ffe, 0xc90fdaa22168c235ULL),
      make_floatx80_init(0xbfbc, 0xece675d1fc8f8cbcULL) },
};

void HELPER(fpatan)(CPUX86State *env)
{
    int s1 = (env->fpstt + 1) & 7;
    if (unlikely(env->fptags[env->fpstt] != 0 || env->fptags[s1] != 0)) {
        fpu_stack_underflow_dest(env, s1, true);
        return;
    }
    env->fpus &= ~0x0200; /* C1 = 0 */
    int old_flags = save_exception_flags(env);
    floatx80 orig_st1 = ST1;
    bool input_denorm = fx_is_denorm_or_pseudodenorm(ST0) ||
                        fx_is_denorm_or_pseudodenorm(ST1);
    uint64_t arg0_sig = extractFloatx80Frac(ST0);
    int32_t arg0_exp = extractFloatx80Exp(ST0);
    bool arg0_sign = extractFloatx80Sign(ST0);
    uint64_t arg1_sig = extractFloatx80Frac(ST1);
    int32_t arg1_exp = extractFloatx80Exp(ST1);
    bool arg1_sign = extractFloatx80Sign(ST1);

    if (floatx80_invalid_encoding(ST0, &env->fp_status) ||
        floatx80_invalid_encoding(ST1, &env->fp_status)) {
        float_raise(float_flag_invalid, &env->fp_status);
        ST1 = floatx80_default_nan(&env->fp_status);
    } else if (floatx80_is_any_nan(ST0) || floatx80_is_any_nan(ST1)) {
        ST1 = floatx80_pick_nan_x87(ST0, ST1, &env->fp_status);
    } else {
        if (input_denorm) {
            float_raise(float_flag_input_denormal_used, &env->fp_status);
        }
        if (floatx80_is_zero(ST1) && !arg0_sign) {
        /* Pass this zero through.  */
    } else if (((floatx80_is_infinity(ST0, &env->fp_status) &&
                 !floatx80_is_infinity(ST1, &env->fp_status)) ||
                 arg0_exp - arg1_exp >= 80) &&
               !arg0_sign) {
        /*
         * Dividing ST1 by ST0 gives the correct result up to
         * rounding, and avoids spurious underflow exceptions that
         * might result from passing some small values through the
         * polynomial approximation, but if a finite nonzero result of
         * division is exact, the result of fpatan is still inexact
         * (and underflowing where appropriate).
         */
        FloatX80RoundPrec save_prec =
            get_floatx80_rounding_precision(&env->fp_status);
        set_floatx80_rounding_precision(floatx80_precision_x, &env->fp_status);
        ST1 = floatx80_div(ST1, ST0, &env->fp_status);
        set_floatx80_rounding_precision(save_prec, &env->fp_status);
        if (!floatx80_is_zero(ST1) &&
            !(get_float_exception_flags(&env->fp_status) &
              float_flag_inexact)) {
            /*
             * The mathematical result is very slightly closer to zero
             * than this exact result.  Round a value with the
             * significand adjusted accordingly to get the correct
             * exceptions, and possibly an adjusted result depending
             * on the rounding mode.
             */
            uint64_t sig = extractFloatx80Frac(ST1);
            int32_t exp = extractFloatx80Exp(ST1);
            bool sign = extractFloatx80Sign(ST1);
            if (exp == 0) {
                normalizeFloatx80Subnormal(sig, &exp, &sig);
            }
            ST1 = normalizeRoundAndPackFloatx80(floatx80_precision_x,
                                                sign, exp, sig - 1,
                                                -1, &env->fp_status);
        }
    } else {
        /* The result is inexact.  */
        bool rsign = arg1_sign;
        int32_t rexp;
        uint64_t rsig0, rsig1;
        if (floatx80_is_zero(ST1)) {
            /*
             * ST0 is negative.  The result is pi with the sign of
             * ST1.
             */
            rexp = pi_exp;
            rsig0 = pi_sig_high;
            rsig1 = pi_sig_low;
        } else if (floatx80_is_infinity(ST1, &env->fp_status)) {
            if (floatx80_is_infinity(ST0, &env->fp_status)) {
                if (arg0_sign) {
                    rexp = pi_34_exp;
                    rsig0 = pi_34_sig_high;
                    rsig1 = pi_34_sig_low;
                } else {
                    rexp = pi_4_exp;
                    rsig0 = pi_4_sig_high;
                    rsig1 = pi_4_sig_low;
                }
            } else {
                rexp = pi_2_exp;
                rsig0 = pi_2_sig_high;
                rsig1 = pi_2_sig_low;
            }
        } else if (floatx80_is_zero(ST0) || arg1_exp - arg0_exp >= 80) {
            rexp = pi_2_exp;
            rsig0 = pi_2_sig_high;
            rsig1 = pi_2_sig_low;
        } else if (floatx80_is_infinity(ST0, &env->fp_status) ||
                   arg0_exp - arg1_exp >= 80) {
            /* ST0 is negative.  */
            rexp = pi_exp;
            rsig0 = pi_sig_high;
            rsig1 = pi_sig_low;
        } else {
            /*
             * ST0 and ST1 are finite, nonzero and with exponents not
             * too far apart.
             */
            int32_t adj_exp, num_exp, den_exp, xexp, yexp, n, texp, zexp, aexp;
            int32_t azexp, axexp;
            bool adj_sub, ysign, zsign;
            uint64_t adj_sig0, adj_sig1, num_sig, den_sig, xsig0, xsig1;
            uint64_t msig0, msig1, msig2, remsig0, remsig1, remsig2;
            uint64_t ysig0, ysig1, tsig, zsig0, zsig1, asig0, asig1;
            uint64_t azsig0, azsig1;
            uint64_t azsig2, azsig3, axsig0, axsig1;
            floatx80 x8;
            FloatRoundMode save_mode = get_float_rounding_mode(&env->fp_status);
            FloatX80RoundPrec save_prec =
                get_floatx80_rounding_precision(&env->fp_status);
            set_float_rounding_mode(float_round_nearest_even, &env->fp_status);
            set_floatx80_rounding_precision(floatx80_precision_x,
                                            &env->fp_status);

            if (arg0_exp == 0) {
                normalizeFloatx80Subnormal(arg0_sig, &arg0_exp, &arg0_sig);
            }
            if (arg1_exp == 0) {
                normalizeFloatx80Subnormal(arg1_sig, &arg1_exp, &arg1_sig);
            }
            if (arg0_exp > arg1_exp ||
                (arg0_exp == arg1_exp && arg0_sig >= arg1_sig)) {
                /* Work with abs(ST1) / abs(ST0).  */
                num_exp = arg1_exp;
                num_sig = arg1_sig;
                den_exp = arg0_exp;
                den_sig = arg0_sig;
                if (arg0_sign) {
                    /* The result is subtracted from pi.  */
                    adj_exp = pi_exp;
                    adj_sig0 = pi_sig_high;
                    adj_sig1 = pi_sig_low;
                    adj_sub = true;
                } else {
                    /* The result is used as-is.  */
                    adj_exp = 0;
                    adj_sig0 = 0;
                    adj_sig1 = 0;
                    adj_sub = false;
                }
            } else {
                /* Work with abs(ST0) / abs(ST1).  */
                num_exp = arg0_exp;
                num_sig = arg0_sig;
                den_exp = arg1_exp;
                den_sig = arg1_sig;
                /* The result is added to or subtracted from pi/2.  */
                adj_exp = pi_2_exp;
                adj_sig0 = pi_2_sig_high;
                adj_sig1 = pi_2_sig_low;
                adj_sub = !arg0_sign;
            }

            /*
             * Compute x = num/den, where 0 < x <= 1 and x is not too
             * small.
             */
            xexp = num_exp - den_exp + 0x3ffe;
            remsig0 = num_sig;
            remsig1 = 0;
            if (den_sig <= remsig0) {
                shift128Right(remsig0, remsig1, 1, &remsig0, &remsig1);
                ++xexp;
            }
            xsig0 = estimateDiv128To64(remsig0, remsig1, den_sig);
            mul64To128(den_sig, xsig0, &msig0, &msig1);
            sub128(remsig0, remsig1, msig0, msig1, &remsig0, &remsig1);
            while ((int64_t) remsig0 < 0) {
                --xsig0;
                add128(remsig0, remsig1, 0, den_sig, &remsig0, &remsig1);
            }
            xsig1 = estimateDiv128To64(remsig1, 0, den_sig);
            /*
             * No need to correct any estimation error in xsig1; even
             * with such error, it is accurate enough.
             */

            /*
             * Split x as x = t + y, where t = n/8 is the nearest
             * multiple of 1/8 to x.
             */
            x8 = normalizeRoundAndPackFloatx80(floatx80_precision_x,
                                               false, xexp + 3, xsig0,
                                               xsig1, &env->fp_status);
            n = floatx80_to_int32(x8, &env->fp_status);
            if (n == 0) {
                ysign = false;
                yexp = xexp;
                ysig0 = xsig0;
                ysig1 = xsig1;
                texp = 0;
                tsig = 0;
            } else {
                int shift = clz32(n) + 32;
                texp = 0x403b - shift;
                tsig = n;
                tsig <<= shift;
                if (texp == xexp) {
                    sub128(xsig0, xsig1, tsig, 0, &ysig0, &ysig1);
                    if ((int64_t) ysig0 >= 0) {
                        ysign = false;
                        if (ysig0 == 0) {
                            if (ysig1 == 0) {
                                yexp = 0;
                            } else {
                                shift = clz64(ysig1) + 64;
                                yexp = xexp - shift;
                                shift128Left(ysig0, ysig1, shift,
                                             &ysig0, &ysig1);
                            }
                        } else {
                            shift = clz64(ysig0);
                            yexp = xexp - shift;
                            shift128Left(ysig0, ysig1, shift, &ysig0, &ysig1);
                        }
                    } else {
                        ysign = true;
                        sub128(0, 0, ysig0, ysig1, &ysig0, &ysig1);
                        if (ysig0 == 0) {
                            shift = clz64(ysig1) + 64;
                        } else {
                            shift = clz64(ysig0);
                        }
                        yexp = xexp - shift;
                        shift128Left(ysig0, ysig1, shift, &ysig0, &ysig1);
                    }
                } else {
                    /*
                     * t's exponent must be greater than x's because t
                     * is positive and the nearest multiple of 1/8 to
                     * x, and if x has a greater exponent, the power
                     * of 2 with that exponent is also a multiple of
                     * 1/8.
                     */
                    uint64_t usig0, usig1;
                    shift128RightJamming(xsig0, xsig1, texp - xexp,
                                         &usig0, &usig1);
                    ysign = true;
                    sub128(tsig, 0, usig0, usig1, &ysig0, &ysig1);
                    if (ysig0 == 0) {
                        shift = clz64(ysig1) + 64;
                    } else {
                        shift = clz64(ysig0);
                    }
                    yexp = texp - shift;
                    shift128Left(ysig0, ysig1, shift, &ysig0, &ysig1);
                }
            }

            /*
             * Compute z = y/(1+tx), so arctan(x) = arctan(t) +
             * arctan(z).
             */
            zsign = ysign;
            if (texp == 0 || yexp == 0) {
                zexp = yexp;
                zsig0 = ysig0;
                zsig1 = ysig1;
            } else {
                /*
                 * t <= 1, x <= 1 and if both are 1 then y is 0, so tx < 1.
                 */
                int32_t dexp = texp + xexp - 0x3ffe;
                uint64_t dsig0, dsig1, dsig2;
                mul128By64To192(xsig0, xsig1, tsig, &dsig0, &dsig1, &dsig2);
                /*
                 * dexp <= 0x3fff (and if equal, dsig0 has a leading 0
                 * bit).  Add 1 to produce the denominator 1+tx.
                 */
                shift128RightJamming(dsig0, dsig1, 0x3fff - dexp,
                                     &dsig0, &dsig1);
                dsig0 |= 0x8000000000000000ULL;
                zexp = yexp - 1;
                remsig0 = ysig0;
                remsig1 = ysig1;
                remsig2 = 0;
                if (dsig0 <= remsig0) {
                    shift128Right(remsig0, remsig1, 1, &remsig0, &remsig1);
                    ++zexp;
                }
                zsig0 = estimateDiv128To64(remsig0, remsig1, dsig0);
                mul128By64To192(dsig0, dsig1, zsig0, &msig0, &msig1, &msig2);
                sub192(remsig0, remsig1, remsig2, msig0, msig1, msig2,
                       &remsig0, &remsig1, &remsig2);
                while ((int64_t) remsig0 < 0) {
                    --zsig0;
                    add192(remsig0, remsig1, remsig2, 0, dsig0, dsig1,
                           &remsig0, &remsig1, &remsig2);
                }
                zsig1 = estimateDiv128To64(remsig1, remsig2, dsig0);
                /* No need to correct any estimation error in zsig1.  */
            }

            if (zexp == 0) {
                azexp = 0;
                azsig0 = 0;
                azsig1 = 0;
            } else {
                floatx80 z2, accum;
                uint64_t z2sig0, z2sig1, z2sig2, z2sig3;
                /* Compute z^2.  */
                mul128To256(zsig0, zsig1, zsig0, zsig1,
                            &z2sig0, &z2sig1, &z2sig2, &z2sig3);
                z2 = normalizeRoundAndPackFloatx80(floatx80_precision_x, false,
                                                   zexp + zexp - 0x3ffe,
                                                   z2sig0, z2sig1,
                                                   &env->fp_status);

                /* Compute the lower parts of the polynomial expansion.  */
                accum = floatx80_mul(fpatan_coeff_6, z2, &env->fp_status);
                accum = floatx80_add(fpatan_coeff_5, accum, &env->fp_status);
                accum = floatx80_mul(accum, z2, &env->fp_status);
                accum = floatx80_add(fpatan_coeff_4, accum, &env->fp_status);
                accum = floatx80_mul(accum, z2, &env->fp_status);
                accum = floatx80_add(fpatan_coeff_3, accum, &env->fp_status);
                accum = floatx80_mul(accum, z2, &env->fp_status);
                accum = floatx80_add(fpatan_coeff_2, accum, &env->fp_status);
                accum = floatx80_mul(accum, z2, &env->fp_status);
                accum = floatx80_add(fpatan_coeff_1, accum, &env->fp_status);
                accum = floatx80_mul(accum, z2, &env->fp_status);

                /*
                 * The full polynomial expansion is z*(fpatan_coeff_0 + accum).
                 * fpatan_coeff_0 is 1, and accum is negative and much smaller.
                 */
                aexp = extractFloatx80Exp(fpatan_coeff_0);
                shift128RightJamming(extractFloatx80Frac(accum), 0,
                                     aexp - extractFloatx80Exp(accum),
                                     &asig0, &asig1);
                sub128(extractFloatx80Frac(fpatan_coeff_0), 0, asig0, asig1,
                       &asig0, &asig1);
                /* Multiply by z to compute arctan(z).  */
                azexp = aexp + zexp - 0x3ffe;
                mul128To256(asig0, asig1, zsig0, zsig1, &azsig0, &azsig1,
                            &azsig2, &azsig3);
            }

            /* Add arctan(t) (positive or zero) and arctan(z) (sign zsign).  */
            if (texp == 0) {
                /* z is positive.  */
                axexp = azexp;
                axsig0 = azsig0;
                axsig1 = azsig1;
            } else {
                bool low_sign = extractFloatx80Sign(fpatan_table[n].atan_low);
                int32_t low_exp = extractFloatx80Exp(fpatan_table[n].atan_low);
                uint64_t low_sig0 =
                    extractFloatx80Frac(fpatan_table[n].atan_low);
                uint64_t low_sig1 = 0;
                axexp = extractFloatx80Exp(fpatan_table[n].atan_high);
                axsig0 = extractFloatx80Frac(fpatan_table[n].atan_high);
                axsig1 = 0;
                shift128RightJamming(low_sig0, low_sig1, axexp - low_exp,
                                     &low_sig0, &low_sig1);
                if (low_sign) {
                    sub128(axsig0, axsig1, low_sig0, low_sig1,
                           &axsig0, &axsig1);
                } else {
                    add128(axsig0, axsig1, low_sig0, low_sig1,
                           &axsig0, &axsig1);
                }
                if (azexp >= axexp) {
                    shift128RightJamming(axsig0, axsig1, azexp - axexp + 1,
                                         &axsig0, &axsig1);
                    axexp = azexp + 1;
                    shift128RightJamming(azsig0, azsig1, 1,
                                         &azsig0, &azsig1);
                } else {
                    shift128RightJamming(axsig0, axsig1, 1,
                                         &axsig0, &axsig1);
                    shift128RightJamming(azsig0, azsig1, axexp - azexp + 1,
                                         &azsig0, &azsig1);
                    ++axexp;
                }
                if (zsign) {
                    sub128(axsig0, axsig1, azsig0, azsig1,
                           &axsig0, &axsig1);
                } else {
                    add128(axsig0, axsig1, azsig0, azsig1,
                           &axsig0, &axsig1);
                }
            }

            if (adj_exp == 0) {
                rexp = axexp;
                rsig0 = axsig0;
                rsig1 = axsig1;
            } else {
                /*
                 * Add or subtract arctan(x) (exponent axexp,
                 * significand axsig0 and axsig1, positive, not
                 * necessarily normalized) to the number given by
                 * adj_exp, adj_sig0 and adj_sig1, according to
                 * adj_sub.
                 */
                if (adj_exp >= axexp) {
                    shift128RightJamming(axsig0, axsig1, adj_exp - axexp + 1,
                                         &axsig0, &axsig1);
                    rexp = adj_exp + 1;
                    shift128RightJamming(adj_sig0, adj_sig1, 1,
                                         &adj_sig0, &adj_sig1);
                } else {
                    shift128RightJamming(axsig0, axsig1, 1,
                                         &axsig0, &axsig1);
                    shift128RightJamming(adj_sig0, adj_sig1,
                                         axexp - adj_exp + 1,
                                         &adj_sig0, &adj_sig1);
                    rexp = axexp + 1;
                }
                if (adj_sub) {
                    sub128(adj_sig0, adj_sig1, axsig0, axsig1,
                           &rsig0, &rsig1);
                } else {
                    add128(adj_sig0, adj_sig1, axsig0, axsig1,
                           &rsig0, &rsig1);
                }
            }

            set_float_rounding_mode(save_mode, &env->fp_status);
            set_floatx80_rounding_precision(save_prec, &env->fp_status);
        }
        set_float_exception_flags(get_float_exception_flags(&env->fp_status) &
                                  ~float_flag_round_up, &env->fp_status);
        /* This result is inexact.  */
        rsig1 |= 1;
        ST1 = normalizeRoundAndPackFloatx80(floatx80_precision_x, rsign, rexp,
                                            rsig0, rsig1, &env->fp_status);
        }
    }

    {
        int new_flags = get_float_exception_flags(&env->fp_status);
        int pre_flags;
        if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
            ST1 = orig_st1;
            set_float_exception_flags(pre_flags, &env->fp_status);
            merge_exception_flags(env, old_flags);
            return;
        }
    }
    fpop(env);
    merge_exception_flags(env, old_flags);
}

/* fpush() only validates the new top. FXTRACT also needs ST(1) validated. */
static inline void fpush_fxtract(CPUX86State *env)
{
    fpush(env);
    env->fptags[(env->fpstt + 1) & 7] = 0;
}

void HELPER(fxtract)(CPUX86State *env)
{
    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_stack_fault_2out(env, false);
        return;
    }
    if (unlikely(env->fptags[(env->fpstt - 1) & 7] == 0)) {
        fpu_stack_fault_2out(env, true);
        return;
    }
    env->fpus &= ~0x0200; /* C1 = 0 */
    int old_flags = save_exception_flags(env);
    CPU_LDoubleU temp;

    temp.d = ST0;

    if (floatx80_is_zero(ST0)) {
        /* Easy way to generate -inf and raising division by 0 exception */
        floatx80 exp_val = floatx80_div(floatx80_chs(floatx80_one),
                                        floatx80_zero, &env->fp_status);
        if (env->fpuc & FPUS_ZE) {
            ST0 = exp_val;
            fpush_fxtract(env);
            ST0 = temp.d;
        }
    } else if (floatx80_invalid_encoding(ST0, &env->fp_status)) {
        float_raise(float_flag_invalid, &env->fp_status);
        if (env->fpuc & FPUS_IE) {
            ST0 = floatx80_default_nan(&env->fp_status);
            fpush_fxtract(env);
            ST0 = ST1;
        }
    } else if (floatx80_is_any_nan(ST0)) {
        if (floatx80_is_signaling_nan(ST0, &env->fp_status)) {
            float_raise(float_flag_invalid, &env->fp_status);
            if (!(env->fpuc & FPUS_IE)) {
                merge_exception_flags(env, old_flags);
                return;
            }
            ST0 = floatx80_silence_nan(ST0, &env->fp_status);
        }
        fpush_fxtract(env);
        ST0 = ST1;
    } else if (floatx80_is_infinity(ST0, &env->fp_status)) {
        fpush_fxtract(env);
        ST0 = ST1;
        ST1 = floatx80_default_inf(0, &env->fp_status);
    } else {
        int expdif;

        if (EXPD(temp) == 0) {
            int shift = clz64(temp.l.lower);
            temp.l.lower <<= shift;
            expdif = 1 - EXPBIAS - shift;
            float_raise(float_flag_input_denormal_used, &env->fp_status);
            if (!(env->fpuc & FPUS_DE)) {
                merge_exception_flags(env, old_flags);
                return;
            }
        } else {
            expdif = EXPD(temp) - EXPBIAS;
        }
        /* DP exponent bias */
        ST0 = int32_to_floatx80(expdif, &env->fp_status);
        fpush_fxtract(env);
        BIASEXPONENT(temp);
        ST0 = temp.d;
    }
    merge_exception_flags(env, old_flags);
}

static void helper_fprem_common(CPUX86State *env, bool mod)
{
    int s1 = (env->fpstt + 1) & 7;
    if (unlikely(env->fptags[env->fpstt] != 0 || env->fptags[s1] != 0)) {
        env->fpus &= ~0x0400; /* C2 = 0 */
        fpu_stack_underflow_dest(env, env->fpstt, false);
        return;
    }
    int old_flags = save_exception_flags(env);
    FloatX80RoundPrec old_prec = tmp_maximise_precision(&env->fp_status);
    uint64_t quotient = 0;
    CPU_LDoubleU temp0, temp1;
    floatx80 res;
    uint16_t cc_bits = 0;
    int exp0, exp1, expdiff, new_flags, pre_flags;

    temp0.d = ST0;
    temp1.d = ST1;
    exp0 = EXPD(temp0);
    exp1 = EXPD(temp1);

    if (unlikely(!(env->fpuc & FPUS_UE))) {
        set_float_rebias_underflow(true, &env->fp_status);
    }

    if (floatx80_is_zero(ST0) || floatx80_is_zero(ST1) ||
        exp0 == 0x7fff || exp1 == 0x7fff ||
        floatx80_invalid_encoding(ST0, &env->fp_status) ||
        floatx80_invalid_encoding(ST1, &env->fp_status)) {
        res = floatx80_modrem(ST0, ST1, mod, &quotient, &env->fp_status);
    } else {
        if (exp0 == 0) {
            exp0 = 1 - clz64(temp0.l.lower);
        }
        if (exp1 == 0) {
            exp1 = 1 - clz64(temp1.l.lower);
        }
        expdiff = exp0 - exp1;
        if (expdiff < 64) {
            res = floatx80_modrem(ST0, ST1, mod, &quotient, &env->fp_status);
            cc_bits |= (quotient & 0x4) << (8 - 2);  /* (C0) <-- q2 */
            cc_bits |= (quotient & 0x2) << (14 - 1); /* (C3) <-- q1 */
            cc_bits |= (quotient & 0x1) << (9 - 0);  /* (C1) <-- q0 */
        } else {
            /*
             * Partial remainder.  This choice of how many bits to
             * process at once is specified in AMD instruction set
             * manuals, and empirically is followed by Intel
             * processors as well; it ensures that the final remainder
             * operation in a loop does produce the correct low three
             * bits of the quotient.  AMD manuals specify that the
             * flags other than C2 are cleared, and empirically Intel
             * processors clear them as well.
             */
            int n = 32 + (expdiff % 32);
            temp1.d = floatx80_scalbn(temp1.d, expdiff - n, &env->fp_status);
            res = floatx80_mod(ST0, temp1.d, &env->fp_status);
            cc_bits |= 0x400;  /* C2 <-- 1 */
        }
    }

    set_float_rebias_underflow(false, &env->fp_status);
    set_floatx80_rounding_precision(old_prec, &env->fp_status);

    new_flags = get_float_exception_flags(&env->fp_status);
    if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
        env->fpus &= ~0x4700; /* (C3,C2,C1,C0) <-- 0000 */
        set_float_exception_flags(pre_flags, &env->fp_status);
    } else {
        ST0 = res;
        env->fpus = (env->fpus & ~0x4700) | cc_bits;
    }
    merge_exception_flags(env, old_flags);
}

void HELPER(fprem1)(CPUX86State *env)
{
    helper_fprem_common(env, false);
}

void HELPER(fprem)(CPUX86State *env)
{
    helper_fprem_common(env, true);
}

/* 128-bit significand of log2(e).  */
#define log2_e_sig_high 0xb8aa3b295c17f0bbULL
#define log2_e_sig_low 0xbe87fed0691d3e89ULL

/*
 * Polynomial coefficients for an approximation to log2((1+x)/(1-x)),
 * with only odd powers of x used, for x in the interval [2*sqrt(2)-3,
 * 3-2*sqrt(2)], which corresponds to logarithms of numbers in the
 * interval [sqrt(2)/2, sqrt(2)].
 */
#define fyl2x_coeff_0 make_floatx80(0x4000, 0xb8aa3b295c17f0bcULL)
#define fyl2x_coeff_0_low make_floatx80(0xbfbf, 0x834972fe2d7bab1bULL)
#define fyl2x_coeff_1 make_floatx80(0x3ffe, 0xf6384ee1d01febb8ULL)
#define fyl2x_coeff_2 make_floatx80(0x3ffe, 0x93bb62877cdfa2e3ULL)
#define fyl2x_coeff_3 make_floatx80(0x3ffd, 0xd30bb153d808f269ULL)
#define fyl2x_coeff_4 make_floatx80(0x3ffd, 0xa42589eaf451499eULL)
#define fyl2x_coeff_5 make_floatx80(0x3ffd, 0x864d42c0f8f17517ULL)
#define fyl2x_coeff_6 make_floatx80(0x3ffc, 0xe3476578adf26272ULL)
#define fyl2x_coeff_7 make_floatx80(0x3ffc, 0xc506c5f874e6d80fULL)
#define fyl2x_coeff_8 make_floatx80(0x3ffc, 0xac5cf50cc57d6372ULL)
#define fyl2x_coeff_9 make_floatx80(0x3ffc, 0xb1ed0066d971a103ULL)

/*
 * Compute an approximation of log2(1+arg), where 1+arg is in the
 * interval [sqrt(2)/2, sqrt(2)].  It is assumed that when this
 * function is called, rounding precision is set to 80 and the
 * round-to-nearest mode is in effect.  arg must not be exactly zero,
 * and must not be so close to zero that underflow might occur.
 */
static void helper_fyl2x_common(CPUX86State *env, floatx80 arg, int32_t *exp,
                                uint64_t *sig0, uint64_t *sig1)
{
    uint64_t arg0_sig = extractFloatx80Frac(arg);
    int32_t arg0_exp = extractFloatx80Exp(arg);
    bool arg0_sign = extractFloatx80Sign(arg);
    bool asign;
    int32_t dexp, texp, aexp;
    uint64_t dsig0, dsig1, tsig0, tsig1, rsig0, rsig1, rsig2;
    uint64_t msig0, msig1, msig2, t2sig0, t2sig1, t2sig2, t2sig3;
    uint64_t asig0, asig1, asig2, asig3, bsig0, bsig1;
    floatx80 t2, accum;

    /*
     * Compute an approximation of arg/(2+arg), with extra precision,
     * as the argument to a polynomial approximation.  The extra
     * precision is only needed for the first term of the
     * approximation, with subsequent terms being significantly
     * smaller; the approximation only uses odd exponents, and the
     * square of arg/(2+arg) is at most 17-12*sqrt(2) = 0.029....
     */
    if (arg0_sign) {
        dexp = 0x3fff;
        shift128RightJamming(arg0_sig, 0, dexp - arg0_exp, &dsig0, &dsig1);
        sub128(0, 0, dsig0, dsig1, &dsig0, &dsig1);
    } else {
        dexp = 0x4000;
        shift128RightJamming(arg0_sig, 0, dexp - arg0_exp, &dsig0, &dsig1);
        dsig0 |= 0x8000000000000000ULL;
    }
    texp = arg0_exp - dexp + 0x3ffe;
    rsig0 = arg0_sig;
    rsig1 = 0;
    rsig2 = 0;
    if (dsig0 <= rsig0) {
        shift128Right(rsig0, rsig1, 1, &rsig0, &rsig1);
        ++texp;
    }
    tsig0 = estimateDiv128To64(rsig0, rsig1, dsig0);
    mul128By64To192(dsig0, dsig1, tsig0, &msig0, &msig1, &msig2);
    sub192(rsig0, rsig1, rsig2, msig0, msig1, msig2,
           &rsig0, &rsig1, &rsig2);
    while ((int64_t) rsig0 < 0) {
        --tsig0;
        add192(rsig0, rsig1, rsig2, 0, dsig0, dsig1,
               &rsig0, &rsig1, &rsig2);
    }
    tsig1 = estimateDiv128To64(rsig1, rsig2, dsig0);
    /*
     * No need to correct any estimation error in tsig1; even with
     * such error, it is accurate enough.  Now compute the square of
     * that approximation.
     */
    mul128To256(tsig0, tsig1, tsig0, tsig1,
                &t2sig0, &t2sig1, &t2sig2, &t2sig3);
    t2 = normalizeRoundAndPackFloatx80(floatx80_precision_x, false,
                                       texp + texp - 0x3ffe,
                                       t2sig0, t2sig1, &env->fp_status);

    /* Compute the lower parts of the polynomial expansion.  */
    accum = floatx80_mul(fyl2x_coeff_9, t2, &env->fp_status);
    accum = floatx80_add(fyl2x_coeff_8, accum, &env->fp_status);
    accum = floatx80_mul(accum, t2, &env->fp_status);
    accum = floatx80_add(fyl2x_coeff_7, accum, &env->fp_status);
    accum = floatx80_mul(accum, t2, &env->fp_status);
    accum = floatx80_add(fyl2x_coeff_6, accum, &env->fp_status);
    accum = floatx80_mul(accum, t2, &env->fp_status);
    accum = floatx80_add(fyl2x_coeff_5, accum, &env->fp_status);
    accum = floatx80_mul(accum, t2, &env->fp_status);
    accum = floatx80_add(fyl2x_coeff_4, accum, &env->fp_status);
    accum = floatx80_mul(accum, t2, &env->fp_status);
    accum = floatx80_add(fyl2x_coeff_3, accum, &env->fp_status);
    accum = floatx80_mul(accum, t2, &env->fp_status);
    accum = floatx80_add(fyl2x_coeff_2, accum, &env->fp_status);
    accum = floatx80_mul(accum, t2, &env->fp_status);
    accum = floatx80_add(fyl2x_coeff_1, accum, &env->fp_status);
    accum = floatx80_mul(accum, t2, &env->fp_status);
    accum = floatx80_add(fyl2x_coeff_0_low, accum, &env->fp_status);

    /*
     * The full polynomial expansion is fyl2x_coeff_0 + accum (where
     * accum has much lower magnitude, and so, in particular, carry
     * out of the addition is not possible), multiplied by t.  (This
     * expansion is only accurate to about 70 bits, not 128 bits.)
     */
    aexp = extractFloatx80Exp(fyl2x_coeff_0);
    asign = extractFloatx80Sign(fyl2x_coeff_0);
    shift128RightJamming(extractFloatx80Frac(accum), 0,
                         aexp - extractFloatx80Exp(accum),
                         &asig0, &asig1);
    bsig0 = extractFloatx80Frac(fyl2x_coeff_0);
    bsig1 = 0;
    if (asign == extractFloatx80Sign(accum)) {
        add128(bsig0, bsig1, asig0, asig1, &asig0, &asig1);
    } else {
        sub128(bsig0, bsig1, asig0, asig1, &asig0, &asig1);
    }
    /* Multiply by t to compute the required result.  */
    mul128To256(asig0, asig1, tsig0, tsig1,
                &asig0, &asig1, &asig2, &asig3);
    aexp += texp - 0x3ffe;
    *exp = aexp;
    *sig0 = asig0;
    *sig1 = asig1;
}

void HELPER(fyl2xp1)(CPUX86State *env)
{
    int s1 = (env->fpstt + 1) & 7;
    if (unlikely(env->fptags[env->fpstt] != 0 || env->fptags[s1] != 0)) {
        fpu_stack_underflow_dest(env, s1, true);
        return;
    }
    env->fpus &= ~0x0200; /* C1 = 0 */
    int old_flags = save_exception_flags(env);
    floatx80 orig_st1 = ST1;
    uint64_t arg0_sig = extractFloatx80Frac(ST0);
    int32_t arg0_exp = extractFloatx80Exp(ST0);
    bool arg0_sign = extractFloatx80Sign(ST0);
    uint64_t arg1_sig = extractFloatx80Frac(ST1);
    int32_t arg1_exp = extractFloatx80Exp(ST1);
    bool arg1_sign = extractFloatx80Sign(ST1);

    if (floatx80_invalid_encoding(ST0, &env->fp_status) ||
        floatx80_invalid_encoding(ST1, &env->fp_status)) {
        float_raise(float_flag_invalid, &env->fp_status);
        ST1 = floatx80_default_nan(&env->fp_status);
    } else if (floatx80_is_any_nan(ST0) || floatx80_is_any_nan(ST1)) {
        ST1 = floatx80_pick_nan_x87(ST0, ST1, &env->fp_status);
    } else if (arg0_exp > 0x3ffd ||
               (arg0_exp == 0x3ffd && arg0_sig > (arg0_sign ?
                                                  0x95f619980c4336f7ULL :
                                                  0xd413cccfe7799211ULL))) {
        /*
         * Out of range for the instruction (ST0 must have absolute
         * value less than 1 - sqrt(2)/2 = 0.292..., according to
         * Intel manuals; AMD manuals allow a range from sqrt(2)/2 - 1
         * to sqrt(2) - 1, which we allow here), treat as invalid.
         */
        float_raise(float_flag_invalid, &env->fp_status);
        ST1 = floatx80_default_nan(&env->fp_status);
    } else if (floatx80_is_zero(ST0) || floatx80_is_zero(ST1) ||
               arg1_exp == 0x7fff) {
        /*
         * One argument is zero, or multiplying by infinity; correct
         * result is exact and can be obtained by multiplying the
         * arguments.
         */
        ST1 = floatx80_mul(ST0, ST1, &env->fp_status);
    } else if (arg0_exp < 0x3fb0) {
        /*
         * Multiplying both arguments and an extra-precision version
         * of log2(e) is sufficiently precise.
         */
        uint64_t sig0, sig1, sig2;
        int32_t exp;
        if (arg0_exp == 0) {
            float_raise(float_flag_input_denormal_used, &env->fp_status);
            normalizeFloatx80Subnormal(arg0_sig, &arg0_exp, &arg0_sig);
        }
        if (arg1_exp == 0) {
            float_raise(float_flag_input_denormal_used, &env->fp_status);
            normalizeFloatx80Subnormal(arg1_sig, &arg1_exp, &arg1_sig);
        }
        mul128By64To192(log2_e_sig_high, log2_e_sig_low, arg0_sig,
                        &sig0, &sig1, &sig2);
        exp = arg0_exp + 1;
        mul128By64To192(sig0, sig1, arg1_sig, &sig0, &sig1, &sig2);
        exp += arg1_exp - 0x3ffe;
        /* This result is inexact.  */
        sig1 |= 1;
        ST1 = normalizeRoundAndPackFloatx80(floatx80_precision_x,
                                            arg0_sign ^ arg1_sign, exp,
                                            sig0, sig1, &env->fp_status);
    } else {
        int32_t aexp;
        uint64_t asig0, asig1, asig2;
        FloatRoundMode save_mode = get_float_rounding_mode(&env->fp_status);
        FloatX80RoundPrec save_prec =
            get_floatx80_rounding_precision(&env->fp_status);
        set_float_rounding_mode(float_round_nearest_even, &env->fp_status);
        set_floatx80_rounding_precision(floatx80_precision_x, &env->fp_status);

        helper_fyl2x_common(env, ST0, &aexp, &asig0, &asig1);
        /*
         * Multiply by the second argument to compute the required
         * result.
         */
        if (arg1_exp == 0) {
            float_raise(float_flag_input_denormal_used, &env->fp_status);
            normalizeFloatx80Subnormal(arg1_sig, &arg1_exp, &arg1_sig);
        }
        mul128By64To192(asig0, asig1, arg1_sig, &asig0, &asig1, &asig2);
        aexp += arg1_exp - 0x3ffe;
        /* This result is inexact.  */
        asig1 |= 1;
        set_float_rounding_mode(save_mode, &env->fp_status);
        set_float_exception_flags(get_float_exception_flags(&env->fp_status) &
                                  ~float_flag_round_up, &env->fp_status);
        ST1 = normalizeRoundAndPackFloatx80(floatx80_precision_x,
                                            arg0_sign ^ arg1_sign, aexp,
                                            asig0, asig1, &env->fp_status);
        set_floatx80_rounding_precision(save_prec, &env->fp_status);
    }
    {
        int new_flags = get_float_exception_flags(&env->fp_status);
        int pre_flags;
        if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
            ST1 = orig_st1;
            set_float_exception_flags(pre_flags, &env->fp_status);
            merge_exception_flags(env, old_flags);
            return;
        }
    }
    fpop(env);
    merge_exception_flags(env, old_flags);
}

void HELPER(fyl2x)(CPUX86State *env)
{
    int s1 = (env->fpstt + 1) & 7;
    if (unlikely(env->fptags[env->fpstt] != 0 || env->fptags[s1] != 0)) {
        fpu_stack_underflow_dest(env, s1, true);
        return;
    }
    env->fpus &= ~0x0200; /* C1 = 0 */
    int old_flags = save_exception_flags(env);
    floatx80 orig_st1 = ST1;
    uint64_t arg0_sig = extractFloatx80Frac(ST0);
    int32_t arg0_exp = extractFloatx80Exp(ST0);
    bool arg0_sign = extractFloatx80Sign(ST0);
    uint64_t arg1_sig = extractFloatx80Frac(ST1);
    int32_t arg1_exp = extractFloatx80Exp(ST1);
    bool arg1_sign = extractFloatx80Sign(ST1);

    if (floatx80_invalid_encoding(ST0, &env->fp_status) ||
        floatx80_invalid_encoding(ST1, &env->fp_status)) {
        float_raise(float_flag_invalid, &env->fp_status);
        ST1 = floatx80_default_nan(&env->fp_status);
    } else if (floatx80_is_any_nan(ST0) || floatx80_is_any_nan(ST1)) {
        ST1 = floatx80_pick_nan_x87(ST0, ST1, &env->fp_status);
    } else if (arg0_sign && !floatx80_is_zero(ST0)) {
        float_raise(float_flag_invalid, &env->fp_status);
        ST1 = floatx80_default_nan(&env->fp_status);
    } else if (floatx80_is_infinity(ST1, &env->fp_status)) {
        FloatRelation cmp = floatx80_compare(ST0, floatx80_one,
                                             &env->fp_status);
        switch (cmp) {
        case float_relation_less:
            ST1 = floatx80_chs(ST1);
            break;
        case float_relation_greater:
            /* Result is infinity of the same sign as ST1.  */
            break;
        default:
            float_raise(float_flag_invalid, &env->fp_status);
            ST1 = floatx80_default_nan(&env->fp_status);
            break;
        }
    } else if (floatx80_is_infinity(ST0, &env->fp_status)) {
        if (floatx80_is_zero(ST1)) {
            float_raise(float_flag_invalid, &env->fp_status);
            ST1 = floatx80_default_nan(&env->fp_status);
        } else {
            if (fx_is_denorm_or_pseudodenorm(ST1)) {
                float_raise(float_flag_input_denormal_used, &env->fp_status);
            }
            if (arg1_sign) {
                ST1 = floatx80_chs(ST0);
            } else {
                ST1 = ST0;
            }
        }
    } else if (floatx80_is_zero(ST0)) {
        if (floatx80_is_zero(ST1)) {
            float_raise(float_flag_invalid, &env->fp_status);
            ST1 = floatx80_default_nan(&env->fp_status);
        } else {
            /* Result is infinity with opposite sign to ST1.  */
            float_raise(float_flag_divbyzero, &env->fp_status);
            ST1 = make_floatx80(arg1_sign ? 0x7fff : 0xffff,
                                0x8000000000000000ULL);
        }
    } else if (floatx80_is_zero(ST1)) {
        if (floatx80_lt(ST0, floatx80_one, &env->fp_status)) {
            ST1 = floatx80_chs(ST1);
        }
        /* Otherwise, ST1 is already the correct result.  */
    } else if (floatx80_eq(ST0, floatx80_one, &env->fp_status)) {
        if (fx_is_denorm_or_pseudodenorm(ST1)) {
            float_raise(float_flag_input_denormal_used, &env->fp_status);
        }
        if (arg1_sign) {
            ST1 = floatx80_chs(floatx80_zero);
        } else {
            ST1 = floatx80_zero;
        }
    } else {
        int32_t int_exp;
        floatx80 arg0_m1;
        FloatRoundMode save_mode = get_float_rounding_mode(&env->fp_status);
        FloatX80RoundPrec save_prec =
            get_floatx80_rounding_precision(&env->fp_status);
        set_float_rounding_mode(float_round_nearest_even, &env->fp_status);
        set_floatx80_rounding_precision(floatx80_precision_x, &env->fp_status);

        if (arg0_exp == 0) {
            float_raise(float_flag_input_denormal_used, &env->fp_status);
            normalizeFloatx80Subnormal(arg0_sig, &arg0_exp, &arg0_sig);
        }
        if (arg1_exp == 0) {
            float_raise(float_flag_input_denormal_used, &env->fp_status);
            normalizeFloatx80Subnormal(arg1_sig, &arg1_exp, &arg1_sig);
        }
        int_exp = arg0_exp - 0x3fff;
        if (arg0_sig > 0xb504f333f9de6484ULL) {
            ++int_exp;
        }
        arg0_m1 = floatx80_sub(floatx80_scalbn(ST0, -int_exp,
                                               &env->fp_status),
                               floatx80_one, &env->fp_status);
        if (floatx80_is_zero(arg0_m1)) {
            /* Exact power of 2 (k != 0): x87 hardware raises PE on FYL2X. */
            set_float_rounding_mode(save_mode, &env->fp_status);
            set_float_exception_flags(get_float_exception_flags(&env->fp_status) &
                                      ~float_flag_round_up, &env->fp_status);
            fx_enable_unmasked_rebias(env);
            ST1 = floatx80_mul(int32_to_floatx80(int_exp, &env->fp_status),
                               ST1, &env->fp_status);
            fx_disable_rebias(env);
            float_raise(float_flag_inexact, &env->fp_status);
        } else {
            bool asign = extractFloatx80Sign(arg0_m1);
            int32_t aexp;
            uint64_t asig0, asig1, asig2;
            helper_fyl2x_common(env, arg0_m1, &aexp, &asig0, &asig1);
            if (int_exp != 0) {
                bool isign = (int_exp < 0);
                int32_t iexp;
                uint64_t isig;
                int shift;
                int_exp = isign ? -int_exp : int_exp;
                shift = clz32(int_exp) + 32;
                isig = int_exp;
                isig <<= shift;
                iexp = 0x403e - shift;
                shift128RightJamming(asig0, asig1, iexp - aexp,
                                     &asig0, &asig1);
                if (asign == isign) {
                    add128(isig, 0, asig0, asig1, &asig0, &asig1);
                } else {
                    sub128(isig, 0, asig0, asig1, &asig0, &asig1);
                }
                aexp = iexp;
                asign = isign;
            }
            /*
             * Multiply by the second argument to compute the required
             * result. (arg1 was already normalized above if arg1_exp == 0.)
             */
            mul128By64To192(asig0, asig1, arg1_sig, &asig0, &asig1, &asig2);
            aexp += arg1_exp - 0x3ffe;
            /* This result is inexact.  */
            asig1 |= 1;
            set_float_rounding_mode(save_mode, &env->fp_status);
            set_float_exception_flags(get_float_exception_flags(&env->fp_status) &
                                      ~float_flag_round_up, &env->fp_status);
            ST1 = normalizeRoundAndPackFloatx80(floatx80_precision_x,
                                                asign ^ arg1_sign, aexp,
                                                asig0, asig1, &env->fp_status);
        }

        set_floatx80_rounding_precision(save_prec, &env->fp_status);
    }
    {
        int new_flags = get_float_exception_flags(&env->fp_status);
        int pre_flags;
        if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
            ST1 = orig_st1;
            set_float_exception_flags(pre_flags, &env->fp_status);
            merge_exception_flags(env, old_flags);
            return;
        }
    }
    fpop(env);
    merge_exception_flags(env, old_flags);
}

static __attribute__((noinline, cold)) void fx_sqrt_slow(CPUX86State *env)
{
    int old_flags = save_exception_flags(env);
    floatx80 out = floatx80_sqrt(ST0, &env->fp_status);
    int new_flags = get_float_exception_flags(&env->fp_status);
    int pre_flags;

    if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
        set_float_exception_flags(pre_flags, &env->fp_status);
    } else {
        ST0 = out;
    }
    merge_exception_flags(env, old_flags);
}

void HELPER(fsqrt)(CPUX86State *env)
{
    floatx80 *p;

    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_stack_underflow_dest(env, env->fpstt, false);
        return;
    }
    p = &ST0;
    if (likely(!hx87_off)) {
        if (likely(fx_normal(*p) && !(p->high & 0x8000) && hx87_prepare(env))) {
            uint16_t sw;
            fp_note_hx87_fast();
            asm volatile("fldt %[a]\n\tfsqrt\n\tfnstsw %[sw]\n\tfstpt %[a]"
                         : [a] "+m"(*p), [sw] "=a"(sw) : : "st");
            env->fpus = (env->fpus & ~0x0200) | (sw & 0x0200);
            return;
        }
        if (p->high == 0 && p->low == 0) {
            env->fpus &= ~0x0200; /* C1 = 0 */
            return;
        }
    }
    env->fpus &= ~0x0200; /* C1 = 0 */
    fp_note_hx87_soft();
    fx_sqrt_slow(env);
}

void HELPER(fsincos)(CPUX86State *env)
{
    x87_trig_helper(env, X87_TRIG_SINCOS);
}

void HELPER(frndint)(CPUX86State *env)
{
    int old_flags, new_flags, pre_flags;
    FloatX80RoundPrec old_prec;
    bool is_denorm;
    floatx80 res;

    if (unlikely(env->fptags[env->fpstt] != 0)) {
        fpu_stack_underflow_dest(env, env->fpstt, false);
        return;
    }
    env->fpus &= ~0x0200; /* C1 = 0 */
    old_flags = save_exception_flags(env);
    old_prec = tmp_maximise_precision(&env->fp_status);
    is_denorm = fx_is_denorm_or_pseudodenorm(ST0);
    res = floatx80_round_to_int(ST0, &env->fp_status);
    set_floatx80_rounding_precision(old_prec, &env->fp_status);
    if (is_denorm) {
        float_raise(float_flag_input_denormal_used, &env->fp_status);
    }
    new_flags = get_float_exception_flags(&env->fp_status);
    if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
        set_float_exception_flags(pre_flags, &env->fp_status);
    } else {
        ST0 = res;
    }
    merge_exception_flags(env, old_flags);
}

void HELPER(fscale)(CPUX86State *env)
{
    int s1 = (env->fpstt + 1) & 7;
    int old_flags, new_flags, pre_flags;
    floatx80 res;

    if (unlikely(env->fptags[env->fpstt] != 0 || env->fptags[s1] != 0)) {
        fpu_stack_underflow_dest(env, env->fpstt, false);
        return;
    }
    env->fpus &= ~0x0200; /* C1 = 0 */
    old_flags = save_exception_flags(env);
    if (floatx80_invalid_encoding(ST1, &env->fp_status) ||
        floatx80_invalid_encoding(ST0, &env->fp_status)) {
        float_raise(float_flag_invalid, &env->fp_status);
        res = floatx80_default_nan(&env->fp_status);
    } else if (floatx80_is_any_nan(ST0) || floatx80_is_any_nan(ST1)) {
        res = floatx80_pick_nan_x87(ST0, ST1, &env->fp_status);
    } else if (floatx80_is_infinity(ST1, &env->fp_status)) {
        if (floatx80_is_neg(ST1)) {
            if (floatx80_is_infinity(ST0, &env->fp_status)) {
                float_raise(float_flag_invalid, &env->fp_status);
                res = floatx80_default_nan(&env->fp_status);
            } else {
                if (fx_is_denorm_or_pseudodenorm(ST0)) {
                    float_raise(float_flag_input_denormal_used,
                                &env->fp_status);
                }
                res = (floatx80_is_neg(ST0) ?
                       floatx80_chs(floatx80_zero) :
                       floatx80_zero);
            }
        } else {
            if (floatx80_is_zero(ST0)) {
                float_raise(float_flag_invalid, &env->fp_status);
                res = floatx80_default_nan(&env->fp_status);
            } else {
                if (fx_is_denorm_or_pseudodenorm(ST0)) {
                    float_raise(float_flag_input_denormal_used,
                                &env->fp_status);
                }
                res = floatx80_default_inf(floatx80_is_neg(ST0),
                                           &env->fp_status);
            }
        }
    } else {
        int n;
        bool st1_denorm = fx_is_denorm_or_pseudodenorm(ST1);
        FloatX80RoundPrec save = get_floatx80_rounding_precision(&env->fp_status);
        int save_flags = get_float_exception_flags(&env->fp_status);
        set_float_exception_flags(0, &env->fp_status);
        n = floatx80_to_int32_round_to_zero(ST1, &env->fp_status);
        set_float_exception_flags(save_flags, &env->fp_status);
        if (st1_denorm) {
            float_raise(float_flag_input_denormal_used, &env->fp_status);
        }
        set_floatx80_rounding_precision(floatx80_precision_x, &env->fp_status);
        fx_enable_unmasked_rebias(env);
        res = floatx80_scalbn(ST0, n, &env->fp_status);
        fx_disable_rebias(env);
        set_floatx80_rounding_precision(save, &env->fp_status);
    }
    new_flags = get_float_exception_flags(&env->fp_status);
    if (fx_unmasked_pre_excp(env, new_flags, &pre_flags)) {
        set_float_exception_flags(pre_flags, &env->fp_status);
    } else {
        ST0 = res;
    }
    merge_exception_flags(env, old_flags);
}

void HELPER(fsin)(CPUX86State *env)
{
    x87_trig_helper(env, X87_TRIG_SIN);
}

void HELPER(fcos)(CPUX86State *env)
{
    x87_trig_helper(env, X87_TRIG_COS);
}

void HELPER(fxam_ST0)(CPUX86State *env)
{
    CPU_LDoubleU temp;
    int expdif;

    temp.d = ST0;

    env->fpus &= ~0x4700; /* (C3,C2,C1,C0) <-- 0000 */
    if (SIGND(temp)) {
        env->fpus |= 0x200; /* C1 <-- 1 */
    }

    if (env->fptags[env->fpstt]) {
        env->fpus |= 0x4100; /* Empty */
        return;
    }

    expdif = EXPD(temp);
    if (expdif == MAXEXPD) {
        if (MANTD(temp) == 0x8000000000000000ULL) {
            env->fpus |= 0x500; /* Infinity */
        } else if (MANTD(temp) & 0x8000000000000000ULL) {
            env->fpus |= 0x100; /* NaN */
        }
    } else if (expdif == 0) {
        if (MANTD(temp) == 0) {
            env->fpus |=  0x4000; /* Zero */
        } else {
            env->fpus |= 0x4400; /* Denormal */
        }
    } else if (MANTD(temp) & 0x8000000000000000ULL) {
        env->fpus |= 0x400;
    }
}

static void do_fstenv(X86Access *ac, target_ulong ptr, int data32)
{
    CPUX86State *env = ac->env;
    int fpus, fptag, exp, i;
    uint64_t mant;
    CPU_LDoubleU tmp;

    x86_hx87_sync_sw(env);
    fpus = (env->fpus & ~0x3800) | (env->fpstt & 0x7) << 11;
    fptag = 0;
    for (i = 7; i >= 0; i--) {
        fptag <<= 2;
        if (env->fptags[i]) {
            fptag |= 3;
        } else {
            tmp.d = env->fpregs[i].d;
            exp = EXPD(tmp);
            mant = MANTD(tmp);
            if (exp == 0 && mant == 0) {
                /* zero */
                fptag |= 1;
            } else if (exp == 0 || exp == MAXEXPD
                       || (mant & (1LL << 63)) == 0) {
                /* NaNs, infinity, denormal */
                fptag |= 2;
            }
        }
    }
    if (data32) {
        /* 32 bit */
        access_stl(ac, ptr, env->fpuc);
        access_stl(ac, ptr + 4, fpus);
        access_stl(ac, ptr + 8, fptag);
        access_stl(ac, ptr + 12, env->fpip); /* fpip */
        access_stl(ac, ptr + 16, env->fpcs); /* fpcs */
        access_stl(ac, ptr + 20, env->fpdp); /* fpoo */
        access_stl(ac, ptr + 24, env->fpds); /* fpos */
    } else {
        /* 16 bit */
        access_stw(ac, ptr, env->fpuc);
        access_stw(ac, ptr + 2, fpus);
        access_stw(ac, ptr + 4, fptag);
        access_stw(ac, ptr + 6, env->fpip);
        access_stw(ac, ptr + 8, env->fpcs);
        access_stw(ac, ptr + 10, env->fpdp);
        access_stw(ac, ptr + 12, env->fpds);
    }
}

void HELPER(fstenv)(CPUX86State *env, target_ulong ptr, int data32)
{
    X86Access ac;

    access_prepare(&ac, env, ptr, 14 << data32, MMU_DATA_STORE, GETPC());
    do_fstenv(&ac, ptr, data32);
    /*
     * IA-32 FNSTENV/FSTENV masks all x87 exceptions after saving the
     * environment, which also clears SW.ES and SW.B.
     */
    cpu_set_fpuc(env, env->fpuc | 0x3f);
    fpu_update_es_b(env);
}

static void cpu_set_fpus(CPUX86State *env, uint16_t fpus)
{
    env->fpstt = (fpus >> 11) & 7;
    env->fpus = fpus & ~0x3800 & ~FPUS_B;
    x86_hx87_flags_changed(env);
    env->fpus |= env->fpus & FPUS_SE ? FPUS_B : 0;
#if !defined(CONFIG_USER_ONLY)
    if (!(env->fpus & FPUS_SE)) {
        /*
         * Here the processor deasserts FERR#; in response, the chipset deasserts
         * IGNNE#.
         */
        cpu_clear_ignne();
    }
#endif
}

static void do_fldenv(X86Access *ac, target_ulong ptr, int data32)
{
    int i, fpus, fptag;
    CPUX86State *env = ac->env;

    cpu_set_fpuc(env, access_ldw(ac, ptr));
    fpus = access_ldw(ac, ptr + (2 << data32));
    fptag = access_ldw(ac, ptr + (4 << data32));

    cpu_set_fpus(env, fpus);
    for (i = 0; i < 8; i++) {
        env->fptags[i] = ((fptag & 3) == 3);
        fptag >>= 2;
    }
}

void HELPER(fldenv)(CPUX86State *env, target_ulong ptr, int data32)
{
    X86Access ac;

    access_prepare(&ac, env, ptr, 14 << data32, MMU_DATA_STORE, GETPC());
    do_fldenv(&ac, ptr, data32);
}

/*
 * Store the environment and the register stack, as FSAVE does, but
 * without the FNINIT that FSAVE performs afterward.
 */
static void do_fsave(X86Access *ac, target_ulong ptr, int data32)
{
    CPUX86State *env = ac->env;

    do_fstenv(ac, ptr, data32);
    ptr += 14 << data32;

    for (int i = 0; i < 8; i++) {
        floatx80 tmp = ST(i);
        do_fstt(ac, ptr, tmp);
        ptr += 10;
    }
}

void HELPER(fsave)(CPUX86State *env, target_ulong ptr, int data32)
{
    int size = (14 << data32) + 80;
    X86Access ac;

    access_prepare(&ac, env, ptr, size, MMU_DATA_STORE, GETPC());
    do_fsave(&ac, ptr, data32);
    do_fninit(env);
}

static void do_frstor(X86Access *ac, target_ulong ptr, int data32)
{
    CPUX86State *env = ac->env;

    do_fldenv(ac, ptr, data32);
    ptr += 14 << data32;

    for (int i = 0; i < 8; i++) {
        floatx80 tmp = do_fldt(ac, ptr);
        ST(i) = tmp;
        ptr += 10;
    }
}

void HELPER(frstor)(CPUX86State *env, target_ulong ptr, int data32)
{
    int size = (14 << data32) + 80;
    X86Access ac;

    access_prepare(&ac, env, ptr, size, MMU_DATA_LOAD, GETPC());
    do_frstor(&ac, ptr, data32);
}

#define XO(X)  offsetof(X86XSaveArea, X)

static void do_xsave_fpu(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;
    int fpus, fptag, i;
    target_ulong addr;

    x86_hx87_sync_sw(env);
    fpus = (env->fpus & ~0x3800) | (env->fpstt & 0x7) << 11;
    fptag = 0;
    for (i = 0; i < 8; i++) {
        fptag |= (env->fptags[i] << i);
    }

    access_stw(ac, ptr + XO(legacy.fcw), env->fpuc);
    access_stw(ac, ptr + XO(legacy.fsw), fpus);
    access_stw(ac, ptr + XO(legacy.ftw), fptag ^ 0xff);
    access_stw(ac, ptr + XO(legacy.fpop), 0);

    /* In 32-bit mode this is eip, sel, dp, sel.
       In 64-bit mode this is rip, rdp.
       But in either case we don't write actual data, just zeros.  */
    access_stq(ac, ptr + XO(legacy.fpip), 0); /* eip+sel; rip */
    access_stq(ac, ptr + XO(legacy.fpdp), 0); /* edp+sel; rdp */

    addr = ptr + XO(legacy.fpregs);

    for (i = 0; i < 8; i++) {
        floatx80 tmp = ST(i);
        do_fstt(ac, addr, tmp);
        access_stw(ac, addr + 10, 0);
        access_stl(ac, addr + 12, 0);
        addr += 16;
    }
}

#define SSE_MXCSR_MASK      0x0000ffffu

static void do_xsave_mxcsr(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;

    update_mxcsr_from_sse_status(env);
    access_stl(ac, ptr + XO(legacy.mxcsr), env->mxcsr);
    access_stl(ac, ptr + XO(legacy.mxcsr_mask), SSE_MXCSR_MASK);
}

static void do_xsave_sse(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;
    int i, nb_xmm_regs;
    target_ulong addr;

    if (env->hflags & HF_CS64_MASK) {
        nb_xmm_regs = 16;
    } else {
        nb_xmm_regs = 8;
    }

    addr = ptr + XO(legacy.xmm_regs);
    for (i = 0; i < nb_xmm_regs; i++) {
        access_stq(ac, addr, env->xmm_regs[i].ZMM_Q(0));
        access_stq(ac, addr + 8, env->xmm_regs[i].ZMM_Q(1));
        addr += 16;
    }
}

static void do_xsave_ymmh(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;
    int i, nb_xmm_regs;

    if (env->hflags & HF_CS64_MASK) {
        nb_xmm_regs = 16;
    } else {
        nb_xmm_regs = 8;
    }

    for (i = 0; i < nb_xmm_regs; i++, ptr += 16) {
        access_stq(ac, ptr, env->xmm_regs[i].ZMM_Q(2));
        access_stq(ac, ptr + 8, env->xmm_regs[i].ZMM_Q(3));
    }
}

static void do_xsave_bndregs(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;
    target_ulong addr = ptr + offsetof(XSaveBNDREG, bnd_regs);
    int i;

    for (i = 0; i < 4; i++, addr += 16) {
        access_stq(ac, addr, env->bnd_regs[i].lb);
        access_stq(ac, addr + 8, env->bnd_regs[i].ub);
    }
}

static void do_xsave_bndcsr(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;

    access_stq(ac, ptr + offsetof(XSaveBNDCSR, bndcsr.cfgu),
               env->bndcs_regs.cfgu);
    access_stq(ac, ptr + offsetof(XSaveBNDCSR, bndcsr.sts),
               env->bndcs_regs.sts);
}

static void do_xsave_pkru(X86Access *ac, target_ulong ptr)
{
    access_stq(ac, ptr, ac->env->pkru);
}

#ifdef TARGET_X86_64
static void do_xsave_apx(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;
    int i;

    for (i = 16; i < 32; i++) {
        access_stq(ac, ptr, env->regs[i]);
        ptr += 8;
    }
}
#endif

static void do_fxsave(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;

    do_xsave_fpu(ac, ptr);
    if (env->cr[4] & CR4_OSFXSR_MASK) {
        do_xsave_mxcsr(ac, ptr);
        /* Fast FXSAVE leaves out the XMM registers */
        if (!(env->efer & MSR_EFER_FFXSR)
            || (env->hflags & HF_CPL_MASK)
            || !(env->hflags & HF_LMA_MASK)) {
            do_xsave_sse(ac, ptr);
        }
    }
}

void HELPER(fxsave)(CPUX86State *env, target_ulong ptr)
{
    uintptr_t ra = GETPC();
    X86Access ac;

    /* The operand must be 16 byte aligned */
    if (ptr & 0xf) {
        raise_exception_ra(env, EXCP0D_GPF, ra);
    }

    access_prepare(&ac, env, ptr, sizeof(X86LegacyXSaveArea),
                   MMU_DATA_STORE, ra);
    do_fxsave(&ac, ptr);
}

static uint64_t get_xinuse(CPUX86State *env)
{
    uint64_t inuse = -1;

    /* For the most part, we don't track XINUSE.  We could calculate it
       here for all components, but it's probably less work to simply
       indicate in use.  That said, the state of BNDREGS is important
       enough to track in HFLAGS, so we might as well use that here.  */
    if ((env->hflags & HF_MPX_IU_MASK) == 0) {
       inuse &= ~XSTATE_BNDREGS_MASK;
    }
    return inuse;
}

static void do_xsave_access(X86Access *ac, target_ulong ptr, uint64_t rfbm,
                            uint64_t inuse, uint64_t opt)
{
    uint64_t old_bv, new_bv;

    if (opt & XSTATE_FP_MASK) {
        do_xsave_fpu(ac, ptr);
    }
    if (rfbm & XSTATE_SSE_MASK) {
        /* Note that saving MXCSR is not suppressed by XSAVEOPT.  */
        do_xsave_mxcsr(ac, ptr);
    }
    if (opt & XSTATE_SSE_MASK) {
        do_xsave_sse(ac, ptr);
    }
    if (opt & XSTATE_YMM_MASK) {
        do_xsave_ymmh(ac, ptr + XO(avx_state));
    }
    if (opt & XSTATE_BNDREGS_MASK) {
        do_xsave_bndregs(ac, ptr + XO(mpx_state.bndreg));
    }
    if (opt & XSTATE_BNDCSR_MASK) {
        do_xsave_bndcsr(ac, ptr + XO(mpx_state.bndcsr));
    }
    if (opt & XSTATE_PKRU_MASK) {
        do_xsave_pkru(ac, ptr + XO(pkru_state));
    }
#ifdef TARGET_X86_64
    if (opt & XSTATE_APX_MASK) {
        do_xsave_apx(ac, ptr + XO(apx_state));
    }
#endif

    /* Update the XSTATE_BV field.  */
    old_bv = access_ldq(ac, ptr + XO(header.xstate_bv));
    new_bv = (old_bv & ~rfbm) | (inuse & rfbm);
    access_stq(ac, ptr + XO(header.xstate_bv), new_bv);
}

static void do_xsave_chk(CPUX86State *env, target_ulong ptr, uintptr_t ra)
{
    /* The OS must have enabled XSAVE.  */
    if (!(env->cr[4] & CR4_OSXSAVE_MASK)) {
        raise_exception_ra(env, EXCP06_ILLOP, ra);
    }

    if (env->hflags & HF_TS_MASK) {
        raise_exception_ra(env, EXCP07_PREX, ra);
    }

    /* The operand must be 64 byte aligned.  */
    if (ptr & 63) {
        raise_exception_ra(env, EXCP0D_GPF, ra);
    }
}

static void do_xsave(CPUX86State *env, target_ulong ptr, uint64_t rfbm,
                     uint64_t inuse, uint64_t opt, uintptr_t ra)
{
    X86Access ac;
    unsigned size;

    do_xsave_chk(env, ptr, ra);

    /* Never save anything not enabled by XCR0.  */
    rfbm &= env->xcr0;
    opt &= rfbm;
    size = xsave_area_size(opt, false);

    access_prepare(&ac, env, ptr, size, MMU_DATA_STORE, ra);
    do_xsave_access(&ac, ptr, rfbm, inuse, opt);
}

void HELPER(xsave)(CPUX86State *env, target_ulong ptr, uint64_t rfbm)
{
    do_xsave(env, ptr, rfbm, get_xinuse(env), rfbm, GETPC());
}

void HELPER(xsaveopt)(CPUX86State *env, target_ulong ptr, uint64_t rfbm)
{
    uint64_t inuse = get_xinuse(env);
    do_xsave(env, ptr, rfbm, inuse, inuse, GETPC());
}

static void do_xrstor_fpu(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;
    int i, fpuc, fpus, fptag;
    target_ulong addr;

    fpuc = access_ldw(ac, ptr + XO(legacy.fcw));
    fpus = access_ldw(ac, ptr + XO(legacy.fsw));
    fptag = access_ldw(ac, ptr + XO(legacy.ftw));
    cpu_set_fpuc(env, fpuc);
    cpu_set_fpus(env, fpus);

    fptag ^= 0xff;
    for (i = 0; i < 8; i++) {
        env->fptags[i] = ((fptag >> i) & 1);
    }

    addr = ptr + XO(legacy.fpregs);

    for (i = 0; i < 8; i++) {
        floatx80 tmp = do_fldt(ac, addr);
        ST(i) = tmp;
        addr += 16;
    }
}

static void do_xrstor_mxcsr(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;
    cpu_set_mxcsr(env, access_ldl(ac, ptr + XO(legacy.mxcsr)));
}

static void do_xrstor_sse(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;
    int i, nb_xmm_regs;
    target_ulong addr;

    if (env->hflags & HF_CS64_MASK) {
        nb_xmm_regs = 16;
    } else {
        nb_xmm_regs = 8;
    }

    addr = ptr + XO(legacy.xmm_regs);
    for (i = 0; i < nb_xmm_regs; i++) {
        env->xmm_regs[i].ZMM_Q(0) = access_ldq(ac, addr);
        env->xmm_regs[i].ZMM_Q(1) = access_ldq(ac, addr + 8);
        addr += 16;
    }
}

static void do_clear_sse(CPUX86State *env)
{
    int i, nb_xmm_regs;

    if (env->hflags & HF_CS64_MASK) {
        nb_xmm_regs = 16;
    } else {
        nb_xmm_regs = 8;
    }

    for (i = 0; i < nb_xmm_regs; i++) {
        env->xmm_regs[i].ZMM_Q(0) = 0;
        env->xmm_regs[i].ZMM_Q(1) = 0;
    }
}

static void do_xrstor_ymmh(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;
    int i, nb_xmm_regs;

    if (env->hflags & HF_CS64_MASK) {
        nb_xmm_regs = 16;
    } else {
        nb_xmm_regs = 8;
    }

    for (i = 0; i < nb_xmm_regs; i++, ptr += 16) {
        env->xmm_regs[i].ZMM_Q(2) = access_ldq(ac, ptr);
        env->xmm_regs[i].ZMM_Q(3) = access_ldq(ac, ptr + 8);
    }
}

static void do_clear_ymmh(CPUX86State *env)
{
    int i, nb_xmm_regs;

    if (env->hflags & HF_CS64_MASK) {
        nb_xmm_regs = 16;
    } else {
        nb_xmm_regs = 8;
    }

    for (i = 0; i < nb_xmm_regs; i++) {
        env->xmm_regs[i].ZMM_Q(2) = 0;
        env->xmm_regs[i].ZMM_Q(3) = 0;
    }
}

static void do_xrstor_bndregs(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;
    target_ulong addr = ptr + offsetof(XSaveBNDREG, bnd_regs);
    int i;

    for (i = 0; i < 4; i++, addr += 16) {
        env->bnd_regs[i].lb = access_ldq(ac, addr);
        env->bnd_regs[i].ub = access_ldq(ac, addr + 8);
    }
}

static void do_xrstor_bndcsr(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;

    /* FIXME: Extend highest implemented bit of linear address.  */
    env->bndcs_regs.cfgu
        = access_ldq(ac, ptr + offsetof(XSaveBNDCSR, bndcsr.cfgu));
    env->bndcs_regs.sts
        = access_ldq(ac, ptr + offsetof(XSaveBNDCSR, bndcsr.sts));
}

static void do_xrstor_pkru(X86Access *ac, target_ulong ptr)
{
    ac->env->pkru = access_ldq(ac, ptr);
}

static void do_fxrstor(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;

    x86_hx87_flags_changed(env);

    do_xrstor_fpu(ac, ptr);
    if (env->cr[4] & CR4_OSFXSR_MASK) {
        do_xrstor_mxcsr(ac, ptr);
        /* Fast FXRSTOR leaves out the XMM registers */
        if (!(env->efer & MSR_EFER_FFXSR)
            || (env->hflags & HF_CPL_MASK)
            || !(env->hflags & HF_LMA_MASK)) {
            do_xrstor_sse(ac, ptr);
        }
    }
}

#ifdef TARGET_X86_64
static void do_xrstor_apx(X86Access *ac, target_ulong ptr)
{
    CPUX86State *env = ac->env;
    int i;

    for (i = 16; i < 32; i++) {
        env->regs[i] = access_ldq(ac, ptr);
        ptr += 8;
    }
}

static void do_clear_apx(X86Access *ac)
{
    CPUX86State *env = ac->env;
    int i;

    for (i = 16; i < 32; i++) {
        env->regs[i] = 0;
    }
}
#endif

void HELPER(fxrstor)(CPUX86State *env, target_ulong ptr)
{
    uintptr_t ra = GETPC();
    X86Access ac;

    /* The operand must be 16 byte aligned */
    if (ptr & 0xf) {
        raise_exception_ra(env, EXCP0D_GPF, ra);
    }

    access_prepare(&ac, env, ptr, sizeof(X86LegacyXSaveArea),
                   MMU_DATA_LOAD, ra);
    if (env->cr[4] & CR4_OSFXSR_MASK) {
        uint32_t mxcsr = access_ldl(&ac, ptr + offsetof(X86XSaveArea,
                                                        legacy.mxcsr));
        if (unlikely(mxcsr & ~SSE_MXCSR_MASK)) {
            raise_exception_ra(env, EXCP0D_GPF, ra);
        }
    }
    do_fxrstor(&ac, ptr);
}

static bool valid_xrstor_header(X86Access *ac, uint64_t *pxsbv,
                                target_ulong ptr)
{
    uint64_t xstate_bv, xcomp_bv, reserve0;

    xstate_bv = access_ldq(ac, ptr + XO(header.xstate_bv));
    xcomp_bv = access_ldq(ac, ptr + XO(header.xcomp_bv));
    reserve0 = access_ldq(ac, ptr + XO(header.reserve0));
    *pxsbv = xstate_bv;

    /*
     * XCOMP_BV bit 63 indicates compact form, which we do not support,
     * and thus must raise #GP.  That leaves us in standard form.
     * In standard form, bytes 23:8 must be zero -- which is both
     * XCOMP_BV and the following 64-bit field.
     */
    if (xcomp_bv || reserve0) {
        return false;
    }

    /* The XSTATE_BV field must not set bits not present in XCR0.  */
    return (xstate_bv & ~ac->env->xcr0) == 0;
}

static void do_xrstor(X86Access *ac, target_ulong ptr,
                      uint64_t rfbm, uint64_t xstate_bv)
{
    CPUX86State *env = ac->env;

    if (rfbm & XSTATE_FP_MASK) {
        if (xstate_bv & XSTATE_FP_MASK) {
            do_xrstor_fpu(ac, ptr);
        } else {
            do_fninit(env);
            memset(env->fpregs, 0, sizeof(env->fpregs));
        }
    }
    if (rfbm & XSTATE_SSE_MASK) {
        /* Note that the standard form of XRSTOR loads MXCSR from memory
           whether or not the XSTATE_BV bit is set.  */
        do_xrstor_mxcsr(ac, ptr);
        if (xstate_bv & XSTATE_SSE_MASK) {
            do_xrstor_sse(ac, ptr);
        } else {
            do_clear_sse(env);
        }
    }
    if (rfbm & XSTATE_YMM_MASK) {
        if (xstate_bv & XSTATE_YMM_MASK) {
            do_xrstor_ymmh(ac, ptr + XO(avx_state));
        } else {
            do_clear_ymmh(env);
        }
    }
    if (rfbm & XSTATE_BNDREGS_MASK) {
        if (xstate_bv & XSTATE_BNDREGS_MASK) {
            do_xrstor_bndregs(ac, ptr + XO(mpx_state.bndreg));
            env->hflags |= HF_MPX_IU_MASK;
        } else {
            memset(env->bnd_regs, 0, sizeof(env->bnd_regs));
            env->hflags &= ~HF_MPX_IU_MASK;
        }
    }
    if (rfbm & XSTATE_BNDCSR_MASK) {
        if (xstate_bv & XSTATE_BNDCSR_MASK) {
            do_xrstor_bndcsr(ac, ptr + XO(mpx_state.bndcsr));
        } else {
            memset(&env->bndcs_regs, 0, sizeof(env->bndcs_regs));
        }
        cpu_sync_bndcs_hflags(env);
    }
    if (rfbm & XSTATE_PKRU_MASK) {
        uint64_t old_pkru = env->pkru;
        if (xstate_bv & XSTATE_PKRU_MASK) {
            do_xrstor_pkru(ac, ptr + XO(pkru_state));
        } else {
            env->pkru = 0;
        }
        if (env->pkru != old_pkru) {
            CPUState *cs = env_cpu(env);
            tlb_flush(cs);
        }
    }
#ifdef TARGET_X86_64
    if (rfbm & XSTATE_APX_MASK) {
        if (xstate_bv & XSTATE_APX_MASK) {
            do_xrstor_apx(ac, ptr + XO(apx_state));
        } else {
            do_clear_apx(ac);
        }
    }
#endif
}

#undef XO

void HELPER(xrstor)(CPUX86State *env, target_ulong ptr, uint64_t rfbm)
{
    uintptr_t ra = GETPC();
    X86Access ac;
    uint64_t xstate_bv;
    unsigned size, size_ext;

    do_xsave_chk(env, ptr, ra);

    /* Begin with just the minimum size to validate the header. */
    size = sizeof(X86LegacyXSaveArea) + sizeof(X86XSaveHeader);
    access_prepare(&ac, env, ptr, size, MMU_DATA_LOAD, ra);
    if (!valid_xrstor_header(&ac, &xstate_bv, ptr)) {
        raise_exception_ra(env, EXCP0D_GPF, ra);
    }

    rfbm &= env->xcr0;
    size_ext = xsave_area_size(rfbm & xstate_bv, false);
    if (size < size_ext) {
        /* TODO: See if existing page probe has covered extra size. */
        access_prepare(&ac, env, ptr, size_ext, MMU_DATA_LOAD, ra);
    }

    if (rfbm & XSTATE_SSE_MASK) {
        uint32_t mxcsr = access_ldl(&ac, ptr + offsetof(X86XSaveArea,
                                                        legacy.mxcsr));
        if (unlikely(mxcsr & ~SSE_MXCSR_MASK)) {
            raise_exception_ra(env, EXCP0D_GPF, ra);
        }
    }

    do_xrstor(&ac, ptr, rfbm, xstate_bv);
}

#if defined(CONFIG_USER_ONLY)
void cpu_x86_fsave(CPUX86State *env, void *host, size_t len)
{
    cpu_x86_fsave_noinit(env, host, len);
    do_fninit(env);
}

void cpu_x86_fsave_noinit(CPUX86State *env, void *host, size_t len)
{
    X86Access ac = {
        .haddr1 = host,
        .size = 4 * 7 + 8 * 10,
        .env = env,
    };

    assert(ac.size <= len);
    do_fsave(&ac, 0, true);
}

void cpu_x86_frstor(CPUX86State *env, void *host, size_t len)
{
    X86Access ac = {
        .haddr1 = host,
        .size = 4 * 7 + 8 * 10,
        .env = env,
    };

    assert(ac.size <= len);
    do_frstor(&ac, 0, true);
}

void cpu_x86_fxsave(CPUX86State *env, void *host, size_t len)
{
    X86Access ac = {
        .haddr1 = host,
        .size = sizeof(X86LegacyXSaveArea),
        .env = env,
    };

    assert(ac.size <= len);
    do_fxsave(&ac, 0);
}

void cpu_x86_fxrstor(CPUX86State *env, void *host, size_t len)
{
    X86Access ac = {
        .haddr1 = host,
        .size = sizeof(X86LegacyXSaveArea),
        .env = env,
    };

    assert(ac.size <= len);
    do_fxrstor(&ac, 0);
}

void cpu_x86_xsave(CPUX86State *env, void *host, size_t len, uint64_t rfbm)
{
    X86Access ac = {
        .haddr1 = host,
        .env = env,
    };

    /*
     * Since this is only called from user-level signal handling,
     * we should have done the job correctly there.
     */
    assert((rfbm & ~env->xcr0) == 0);
    ac.size = xsave_area_size(rfbm, false);
    assert(ac.size <= len);
    do_xsave_access(&ac, 0, rfbm, get_xinuse(env), rfbm);
}

bool cpu_x86_xrstor(CPUX86State *env, void *host, size_t len, uint64_t rfbm)
{
    X86Access ac = {
        .haddr1 = host,
        .env = env,
    };
    uint64_t xstate_bv;

    /*
     * Since this is only called from user-level signal handling,
     * we should have done the job correctly there.
     */
    assert((rfbm & ~env->xcr0) == 0);
    ac.size = xsave_area_size(rfbm, false);
    assert(ac.size <= len);

    if (!valid_xrstor_header(&ac, &xstate_bv, 0)) {
        return false;
    }
    do_xrstor(&ac, 0, rfbm, xstate_bv);
    return true;
}
#endif

uint64_t HELPER(xgetbv)(CPUX86State *env, uint32_t ecx)
{
    /* The OS must have enabled XSAVE.  */
    if (!(env->cr[4] & CR4_OSXSAVE_MASK)) {
        raise_exception_ra(env, EXCP06_ILLOP, GETPC());
    }

    switch (ecx) {
    case 0:
        return env->xcr0;
    case 1:
        if (env->features[FEAT_XSAVE] & CPUID_XSAVE_XGETBV1) {
            return env->xcr0 & get_xinuse(env);
        }
        break;
    }
    raise_exception_ra(env, EXCP0D_GPF, GETPC());
}

void HELPER(xsetbv)(CPUX86State *env, uint32_t ecx, uint64_t mask)
{
    uint32_t dummy, ena_lo, ena_hi;
    uint64_t ena;

    /* The OS must have enabled XSAVE.  */
    if (!(env->cr[4] & CR4_OSXSAVE_MASK)) {
        raise_exception_ra(env, EXCP06_ILLOP, GETPC());
    }

    /* Only XCR0 is defined at present; the FPU may not be disabled.  */
    if (ecx != 0 || (mask & XSTATE_FP_MASK) == 0) {
        goto do_gpf;
    }

    /* SSE can be disabled, but only if AVX is disabled too.  */
    if ((mask & (XSTATE_SSE_MASK | XSTATE_YMM_MASK)) == XSTATE_YMM_MASK) {
        goto do_gpf;
    }

    /* Disallow enabling unimplemented features.  */
    cpu_x86_cpuid(env, 0x0d, 0, &ena_lo, &dummy, &dummy, &ena_hi);
    ena = ((uint64_t)ena_hi << 32) | ena_lo;
    if (mask & ~ena) {
        goto do_gpf;
    }

    /* Disallow enabling only half of MPX.  */
    if ((mask ^ (mask * (XSTATE_BNDCSR_MASK / XSTATE_BNDREGS_MASK)))
        & XSTATE_BNDCSR_MASK) {
        goto do_gpf;
    }

    env->xcr0 = mask;
    cpu_sync_bndcs_hflags(env);
    cpu_sync_avx_hflag(env);
    cpu_sync_apx_hflag(env);
    return;

 do_gpf:
    raise_exception_ra(env, EXCP0D_GPF, GETPC());
}

/* MMX/SSE */
/* XXX: optimize by storing fptt and fptags in the static cpu state */

#define SSE_DAZ             0x0040
#define SSE_MXCSR_OM        0x0400
#define SSE_MXCSR_UM        0x0800
#define SSE_MXCSR_EXCP_MASK 0x1f80
#define SSE_RC_SHIFT        13
#define SSE_RC_MASK         (3 << SSE_RC_SHIFT)
#define SSE_FZ              0x8000

void update_mxcsr_status(CPUX86State *env)
{
    uint32_t mxcsr = env->mxcsr;
    int rnd_type;
    bool om = (mxcsr & SSE_MXCSR_OM) != 0;
    bool um = (mxcsr & SSE_MXCSR_UM) != 0;

    /* set rounding mode */
    rnd_type = (mxcsr & SSE_RC_MASK) >> SSE_RC_SHIFT;
    set_x86_rounding_mode(rnd_type, &env->sse_status);

    /* Set exception flags.  */
    set_float_exception_flags((mxcsr & FPUS_IE ? float_flag_invalid : 0) |
                              (mxcsr & FPUS_DE ? float_flag_input_denormal_used : 0) |
                              (mxcsr & FPUS_ZE ? float_flag_divbyzero : 0) |
                              (mxcsr & FPUS_OE ? float_flag_overflow : 0) |
                              (mxcsr & FPUS_UE ? float_flag_underflow : 0) |
                              (mxcsr & FPUS_PE ? float_flag_inexact : 0),
                              &env->sse_status);

    /* set denormals are zero */
    set_flush_inputs_to_zero((mxcsr & SSE_DAZ) ? 1 : 0, &env->sse_status);

    /*
     * Intel SDM Vol. 1 Sec. 10.2.3.3: Flush-to-zero (FTZ) only applies when
     * underflow is masked (UM=1). When OM=0 or UM=0, enable SoftFloat exponent
     * rebiasing so exactness (PE) reflects unbounded-exponent significand
     * rounding rather than masked overflow saturation or denormal shifting.
     */
    set_flush_to_zero(((mxcsr & SSE_FZ) && um) ? 1 : 0, &env->sse_status);
    set_float_rebias_overflow(!om, &env->sse_status);
    set_float_rebias_underflow(!um, &env->sse_status);
}

static inline uint32_t sse_softfloat_flags_to_mxcsr(int flags)
{
    return (flags & float_flag_invalid ? FPUS_IE : 0) |
           (flags & float_flag_input_denormal_used ? FPUS_DE : 0) |
           (flags & float_flag_divbyzero ? FPUS_ZE : 0) |
           (flags & float_flag_overflow ? FPUS_OE : 0) |
           (flags & float_flag_underflow ? FPUS_UE : 0) |
           (flags & float_flag_inexact ? FPUS_PE : 0) |
           (flags & float_flag_output_denormal_flushed ? FPUS_UE | FPUS_PE :
            0);
}

void update_mxcsr_from_sse_status(CPUX86State *env)
{
    int flags = get_float_exception_flags(&env->sse_status);
    env->mxcsr |= sse_softfloat_flags_to_mxcsr(flags);
}

void HELPER(update_mxcsr)(CPUX86State *env)
{
    update_mxcsr_from_sse_status(env);
}

void HELPER(ldmxcsr)(CPUX86State *env, uint32_t val)
{
    if (unlikely(val & ~SSE_MXCSR_MASK)) {
        raise_exception_ra(env, EXCP0D_GPF, GETPC());
    }
    cpu_set_mxcsr(env, val);
}

void HELPER(enter_mmx)(CPUX86State *env)
{
    env->fpstt = 0;
    *(uint32_t *)(env->fptags) = 0;
    *(uint32_t *)(env->fptags + 4) = 0;
}

void HELPER(emms)(CPUX86State *env)
{
    /* set to empty state */
    *(uint32_t *)(env->fptags) = 0x01010101;
    *(uint32_t *)(env->fptags + 4) = 0x01010101;
}

#if defined(__x86_64__) && defined(__SSE2__)
/*
 * Native host SSE2 fast-path predicates for add/sub/mul (ss/ps/sd/pd).
 *
 * When guest MXCSR has all exceptions masked + round-to-nearest-even
 * ((mxcsr & 0x7f80) == 0x1f80) and the sticky inexact flag (PE) is already
 * set in env->sse_status, operations whose inputs lie strictly within safe
 * normal-or-zero exponent ranges cannot raise IE/DE/ZE/OE/UE and cannot be
 * affected by DAZ/FTZ. Native SSE2 instructions therefore produce bit-exact
 * IEEE-754 results and preserve env->sse_status without stmxcsr/ldmxcsr.
 * Controlled independently via Y2KBOX_NO_SSE_FAST (sse_fast_off) so SSE2
 * and host-x87 fast paths can be isolated independently in diagnostics and CI.
 */
static inline bool sse_fast_ready(CPUX86State *env)
{
    return !sse_fast_off &&
           (env->mxcsr & 0x7f80) == 0x1f80 &&
           (env->sse_status.float_exception_flags & float_flag_inexact) != 0;
}

static inline bool sse_f32_safe_add(uint32_t u)
{
    uint32_t e = (u >> 23) & 0xff;
    return (uint32_t)(e - 25) <= (253 - 25) || (u << 1) == 0;
}

static inline bool sse_f32_safe_mul(uint32_t u)
{
    uint32_t e = (u >> 23) & 0xff;
    return (uint32_t)(e - 65) <= (189 - 65) || (u << 1) == 0;
}

static inline bool sse_f64_safe_add(uint64_t u)
{
    uint32_t e = (uint32_t)((u >> 52) & 0x7ff);
    return (uint32_t)(e - 54) <= (2044 - 54) || (u << 1) == 0;
}

static inline bool sse_f64_safe_mul(uint64_t u)
{
    uint32_t e = (uint32_t)((u >> 52) & 0x7ff);
    return (uint32_t)(e - 514) <= (1533 - 514) || (u << 1) == 0;
}

static inline bool sse_v128_is_zero(__m128i v)
{
#ifdef __SSE4_1__
    return _mm_testz_si128(v, v) != 0;
#else
    return _mm_movemask_epi8(v) == 0;
#endif
}

/*
 * Return a non-zero mask in any float32 lane that is neither +/-0.0 nor
 * a normal float32 with biased exponent in [lo_exp, hi_exp].
 * Since ma = v & 0x7fffffff is non-negative as int32, signed _mm_cmpgt_epi32
 * provides exact unsigned range checks on pure SSE2.
 */
static inline __m128i sse_f32x4_bad_range(__m128i v, int lo_exp, int hi_exp)
{
    __m128i ma = _mm_and_si128(v, _mm_set1_epi32(0x7fffffff));
    __m128i zero = _mm_setzero_si128();
    __m128i is_zero = _mm_cmpeq_epi32(ma, zero);
    __m128i v_lo = _mm_set1_epi32(lo_exp << 23);
    __m128i v_hi_m1 = _mm_set1_epi32(((hi_exp + 1) << 23) - 1);
    __m128i too_lo = _mm_andnot_si128(is_zero, _mm_cmpgt_epi32(v_lo, ma));
    __m128i too_hi = _mm_cmpgt_epi32(ma, v_hi_m1);
    return _mm_or_si128(too_lo, too_hi);
}

static inline __m128i sse_f32x4_bad_add(__m128i v)
{
    return sse_f32x4_bad_range(v, 25, 253);
}

static inline __m128i sse_f32x4_bad_mul(__m128i v)
{
    return sse_f32x4_bad_range(v, 65, 189);
}

/*
 * Return a non-zero mask in the high dword of any float64 lane that is
 * neither +/-0.0 nor a normal float64 with biased exponent in [lo_exp, hi_exp].
 * Uses 32-bit SSE2 compares on high dwords plus pairwise zero detection so
 * 64-bit subnormals with non-zero low dwords are rejected accurately.
 */
static inline __m128i sse_f64x2_bad_range(__m128i v, int lo_exp, int hi_exp)
{
    __m128i abs_mask = _mm_set_epi32(0x7fffffff, -1, 0x7fffffff, -1);
    __m128i hi_mask = _mm_set_epi32(-1, 0, -1, 0);
    __m128i ma = _mm_and_si128(v, abs_mask);
    __m128i eq0 = _mm_cmpeq_epi32(ma, _mm_setzero_si128());
    __m128i is_zero64 = _mm_and_si128(eq0, _mm_shuffle_epi32(eq0, 0xb1));
    __m128i v_lo = _mm_set1_epi32(lo_exp << 20);
    __m128i v_hi_m1 = _mm_set1_epi32(((hi_exp + 1) << 20) - 1);
    __m128i too_lo = _mm_andnot_si128(is_zero64, _mm_cmpgt_epi32(v_lo, ma));
    __m128i too_hi = _mm_cmpgt_epi32(ma, v_hi_m1);
    return _mm_and_si128(_mm_or_si128(too_lo, too_hi), hi_mask);
}

static inline __m128i sse_f64x2_bad_add(__m128i v)
{
    return sse_f64x2_bad_range(v, 54, 2044);
}

static inline __m128i sse_f64x2_bad_mul(__m128i v)
{
    return sse_f64x2_bad_range(v, 514, 1533);
}

static inline bool sse_f32_safe_div_rhs(uint32_t u)
{
    uint32_t e = (u >> 23) & 0xff;
    return (uint32_t)(e - 65) <= (189 - 65);
}

static inline bool sse_f64_safe_div_rhs(uint64_t u)
{
    uint32_t e = (uint32_t)((u >> 52) & 0x7ff);
    return (uint32_t)(e - 514) <= (1533 - 514);
}

static inline bool sse_f32_safe_sqrt(uint32_t u)
{
    return (uint32_t)(u - 0x00800000U) < 0x7f000000U || (u << 1) == 0;
}

static inline bool sse_f64_safe_sqrt(uint64_t u)
{
    return (uint64_t)(u - (1ULL << 52)) < (2046ULL << 52) || (u << 1) == 0;
}

static inline __m128i sse_f32x4_bad_range_nz(__m128i v, int lo_exp, int hi_exp)
{
    __m128i ma = _mm_and_si128(v, _mm_set1_epi32(0x7fffffff));
    __m128i v_lo = _mm_set1_epi32(lo_exp << 23);
    __m128i v_hi_m1 = _mm_set1_epi32(((hi_exp + 1) << 23) - 1);
    __m128i too_lo = _mm_cmpgt_epi32(v_lo, ma);
    __m128i too_hi = _mm_cmpgt_epi32(ma, v_hi_m1);
    return _mm_or_si128(too_lo, too_hi);
}

static inline __m128i sse_f32x4_bad_div_rhs(__m128i v)
{
    return sse_f32x4_bad_range_nz(v, 65, 189);
}

static inline __m128i sse_f64x2_bad_range_nz(__m128i v, int lo_exp, int hi_exp)
{
    __m128i abs_mask = _mm_set_epi32(0x7fffffff, -1, 0x7fffffff, -1);
    __m128i hi_mask = _mm_set_epi32(-1, 0, -1, 0);
    __m128i ma = _mm_and_si128(v, abs_mask);
    __m128i v_lo = _mm_set1_epi32(lo_exp << 20);
    __m128i v_hi_m1 = _mm_set1_epi32(((hi_exp + 1) << 20) - 1);
    __m128i too_lo = _mm_cmpgt_epi32(v_lo, ma);
    __m128i too_hi = _mm_cmpgt_epi32(ma, v_hi_m1);
    return _mm_and_si128(_mm_or_si128(too_lo, too_hi), hi_mask);
}

static inline __m128i sse_f64x2_bad_div_rhs(__m128i v)
{
    return sse_f64x2_bad_range_nz(v, 514, 1533);
}

static inline __m128i sse_f32x4_bad_sqrt(__m128i v)
{
    __m128i ma = _mm_and_si128(v, _mm_set1_epi32(0x7fffffff));
    __m128i is_zero = _mm_cmpeq_epi32(ma, _mm_setzero_si128());
    __m128i too_lo = _mm_andnot_si128(
        is_zero, _mm_cmpgt_epi32(_mm_set1_epi32(0x00800000), v));
    __m128i too_hi = _mm_cmpgt_epi32(v, _mm_set1_epi32(0x7f7fffff));
    return _mm_or_si128(too_lo, too_hi);
}

static inline __m128i sse_f64x2_bad_sqrt(__m128i v)
{
    __m128i abs_mask = _mm_set_epi32(0x7fffffff, -1, 0x7fffffff, -1);
    __m128i hi_mask = _mm_set_epi32(-1, 0, -1, 0);
    __m128i ma = _mm_and_si128(v, abs_mask);
    __m128i eq0 = _mm_cmpeq_epi32(ma, _mm_setzero_si128());
    __m128i is_zero64 = _mm_and_si128(eq0, _mm_shuffle_epi32(eq0, 0xb1));
    __m128i too_lo = _mm_andnot_si128(
        is_zero64, _mm_cmpgt_epi32(_mm_set1_epi32(1 << 20), v));
    __m128i too_hi = _mm_cmpgt_epi32(v, _mm_set1_epi32((2047 << 20) - 1));
    return _mm_and_si128(_mm_or_si128(too_lo, too_hi), hi_mask);
}
#endif

static inline bool sse_has_unmasked_excp(const CPUX86State *env)
{
    return (env->mxcsr & SSE_MXCSR_EXCP_MASK) != SSE_MXCSR_EXCP_MASK;
}

static __attribute__((noinline, cold)) void
sse_raise_xm_if_unmasked(CPUX86State *env, int old_flags, uintptr_t ra)
{
    int new_sf = get_float_exception_flags(&env->sse_status);
    uint32_t new_mx = sse_softfloat_flags_to_mxcsr(new_sf);
    uint32_t unmasked = (~(env->mxcsr >> 7)) & 0x3fu;
    uint32_t pre_mx = new_mx & (FPUS_IE | FPUS_DE | FPUS_ZE);

    if (unlikely((pre_mx & unmasked) != 0)) {
        /*
         * Intel SDM Vol. 1 Sec. 4.9.2 & 11.5.1: Pre-computation SIMD
         * exceptions (IE/DE/ZE) take precedence over post-computation
         * exceptions (OE/UE/PE) across all lanes of packed instructions.
         * Record only pre-computation flags from this instruction and
         * preserve the destination operand.
         */
        int pre_sf = new_sf & (float_flag_invalid |
                               float_flag_input_denormal_used |
                               float_flag_divbyzero);
        set_float_exception_flags(old_flags | pre_sf, &env->sse_status);
        update_mxcsr_from_sse_status(env);
        raise_exception_ra(env,
                           (env->cr[4] & CR4_OSXMMEXCPT_MASK) ?
                           EXCP13_XM : EXCP06_ILLOP,
                           ra);
    }

    set_float_exception_flags(old_flags | new_sf, &env->sse_status);

    if (unlikely((new_mx & unmasked) != 0)) {
        update_mxcsr_from_sse_status(env);
        raise_exception_ra(env,
                           (env->cr[4] & CR4_OSXMMEXCPT_MASK) ?
                           EXCP13_XM : EXCP06_ILLOP,
                           ra);
    }
}

/*
 * Intel SDM Vol. 2 MINPS/MINSS/MINPD/MINSD and MAXPS/MAXSS/MAXPD/MAXSD:
 * When MXCSR.DAZ=1, denormal source operands are flushed to signed zero
 * BEFORE comparison and BEFORE selecting the operand to return.
 */
static inline float32 sse_fpu_min32(float32 a, float32 b, float_status *s)
{
    if (unlikely(get_flush_inputs_to_zero(s))) {
        if (float32_is_denormal(a)) {
            a = float32_set_sign(float32_zero, float32_is_neg(a));
        }
        if (float32_is_denormal(b)) {
            b = float32_set_sign(float32_zero, float32_is_neg(b));
        }
    }
    return float32_lt(a, b, s) ? a : b;
}

static inline float32 sse_fpu_max32(float32 a, float32 b, float_status *s)
{
    if (unlikely(get_flush_inputs_to_zero(s))) {
        if (float32_is_denormal(a)) {
            a = float32_set_sign(float32_zero, float32_is_neg(a));
        }
        if (float32_is_denormal(b)) {
            b = float32_set_sign(float32_zero, float32_is_neg(b));
        }
    }
    return float32_lt(b, a, s) ? a : b;
}

static inline float64 sse_fpu_min64(float64 a, float64 b, float_status *s)
{
    if (unlikely(get_flush_inputs_to_zero(s))) {
        if (float64_is_denormal(a)) {
            a = float64_set_sign(float64_zero, float64_is_neg(a));
        }
        if (float64_is_denormal(b)) {
            b = float64_set_sign(float64_zero, float64_is_neg(b));
        }
    }
    return float64_lt(a, b, s) ? a : b;
}

static inline float64 sse_fpu_max64(float64 a, float64 b, float_status *s)
{
    if (unlikely(get_flush_inputs_to_zero(s))) {
        if (float64_is_denormal(a)) {
            a = float64_set_sign(float64_zero, float64_is_neg(a));
        }
        if (float64_is_denormal(b)) {
            b = float64_set_sign(float64_zero, float64_is_neg(b));
        }
    }
    return float64_lt(b, a, s) ? a : b;
}

/*
 * Intel SDM Vol. 2 RCPPS/RCPSS and RSQRTPS/RSQRTSS:
 * Source denormals are always treated as signed zero (+/-0.0 -> +/-Inf),
 * subnormal reciprocal outputs flush to signed zero, and MXCSR flags/rounding
 * are never affected or consulted.
 */
static inline float32 sse_rcp_f32(float32 a, const CPUX86State *env)
{
    float_status st = env->sse_status;

    st.float_exception_flags = 0;
    st.float_rounding_mode = float_round_nearest_even;
    st.flush_inputs_to_zero = 0;
    st.flush_to_zero = 1;
    st.rebias_overflow = 0;
    st.rebias_underflow = 0;
    if (float32_is_denormal(a)) {
        a = float32_set_sign(float32_zero, float32_is_neg(a));
    }
    return float32_div(float32_one, a, &st);
}

static inline float32 sse_rsqrt_f32(float32 a, const CPUX86State *env)
{
    float_status st = env->sse_status;

    st.float_exception_flags = 0;
    st.float_rounding_mode = float_round_nearest_even;
    st.flush_inputs_to_zero = 0;
    st.flush_to_zero = 0;
    st.rebias_overflow = 0;
    st.rebias_underflow = 0;
    if (float32_is_denormal(a)) {
        a = float32_set_sign(float32_zero, float32_is_neg(a));
    }
    return float32_div(float32_one, float32_sqrt(a, &st), &st);
}

#define SHIFT 0
#include "ops_sse.h"

#define SHIFT 1
#include "ops_sse.h"

#define SHIFT 2
#include "ops_sse.h"
