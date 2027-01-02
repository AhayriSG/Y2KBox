/*
 *  i386 translation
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

#include "qemu/host-utils.h"
#include "cpu.h"
#include "accel/tcg/cpu-mmu-index.h"
#include "exec/translation-block.h"
#include "tcg/tcg-op.h"
#include "tcg/tcg-op-gvec.h"
#include "tcg/tcg-temp-internal.h"
#include "exec/translator.h"
#include "exec/target_page.h"
#include "fpu/softfloat.h"

#include "exec/helper-proto.h"
#include "exec/helper-gen.h"
#include "helper-tcg.h"
#include "decode-new.h"

#include "exec/log.h"

#define HELPER_H "helper.h"
#include "exec/helper-info.c.inc"
#undef  HELPER_H

/* Fixes for Windows namespace pollution.  */
#undef IN
#undef OUT

#define PREFIX_REPZ   0x01
#define PREFIX_REPNZ  0x02
#define PREFIX_LOCK   0x04
#define PREFIX_DATA   0x08
#define PREFIX_ADR    0x10
#define PREFIX_VEX    0x20
#define PREFIX_REX    0x40
#define PREFIX_REX2   0x80
#define PREFIX_EVEX   0x100

#define X86_MAX_INSN_LENGTH 15

#ifdef TARGET_X86_64
# define ctztl  ctz64
# define clztl  clz64
# define XMM_CACHE_REGS 16
#else
# define ctztl  ctz32
# define clztl  clz32
# define XMM_CACHE_REGS 8
#endif

/* For a switch indexed by MODRM, match all memory operands for a given OP.  */
#define CASE_MODRM_MEM_OP(OP) \
    case (0 << 6) | (OP << 3) | 0 ... (0 << 6) | (OP << 3) | 7: \
    case (1 << 6) | (OP << 3) | 0 ... (1 << 6) | (OP << 3) | 7: \
    case (2 << 6) | (OP << 3) | 0 ... (2 << 6) | (OP << 3) | 7

#define CASE_MODRM_OP(OP) \
    case (0 << 6) | (OP << 3) | 0 ... (0 << 6) | (OP << 3) | 7: \
    case (1 << 6) | (OP << 3) | 0 ... (1 << 6) | (OP << 3) | 7: \
    case (2 << 6) | (OP << 3) | 0 ... (2 << 6) | (OP << 3) | 7: \
    case (3 << 6) | (OP << 3) | 0 ... (3 << 6) | (OP << 3) | 7

//#define MACRO_TEST   1

/* global register indexes */
static TCGv cpu_cc_dst, cpu_cc_src, cpu_cc_src2;
static TCGv cpu_eip;
static TCGv_i32 cpu_cc_op;
static TCGv cpu_regs[CPU_NB_EREGS];
static TCGv cpu_seg_base[6];
static TCGv_i64 cpu_bndl[4];
static TCGv_i64 cpu_bndu[4];

typedef struct DisasContext {
    DisasContextBase base;

    target_ulong pc;       /* pc = eip + cs_base */
    target_ulong cs_base;  /* base of CS segment */
    target_ulong pc_save;

    MemOp aflag;
    MemOp dflag;

    uint16_t prefix;
    int8_t override; /* -1 if no override, else R_CS, R_DS, etc */

    bool has_modrm;
    uint8_t modrm;

#ifndef CONFIG_USER_ONLY
    uint8_t cpl;   /* code priv level */
    uint8_t iopl;  /* i/o priv level */
#endif
    uint8_t vex_l;  /* vex vector length */
    uint8_t vex_v;  /* vex vvvv register, without 1's complement.  */
    bool vex_ndd; /* is this a 3-operand instruction? */
    bool vex_w; /* used by AVX even on 32-bit processors */
    uint8_t rip_offset; /* only used in x86_64, but left for simplicity */

    uint8_t rex_r; /* 0 for i386, but left for simplicity */
    uint8_t rex_x;
    uint8_t rex_b;

    uint8_t evex2;
    uint8_t evex3;
    uint8_t evex4;
    bool jmp_opt; /* use direct block chaining for direct jumps */
    bool cc_op_dirty;

    CCOp cc_op;  /* current CC operation */
    int mem_index; /* select memory access functions */
    int a0_seg;    /* segment associated with s->A0, or -1 */
    int t0_seg;    /* segment associated with s->T0, or -1 */
    uint32_t flags; /* all execution flags */
    int cpuid_features;
    int cpuid_ext_features;
    int cpuid_ext2_features;
    int cpuid_ext3_features;
    int cpuid_7_0_ebx_features;
    int cpuid_7_0_ecx_features;
    int cpuid_7_1_eax_features;
    int cpuid_xsave_features;

    /* TCG local temps */
    TCGv_vec xmm_cache[XMM_CACHE_REGS];
    uint32_t xmm_cache_valid;
    uint32_t xmm_cache_dirty;
    bool xmm_cache_insn;

    CPUX86State *env;
    bool hx87_live_active;
    uint8_t hx87_live_c1_state;
    bool hx87_live_fpcs_written;
    bool hx87_live_fpip_dirty;
    int8_t hx87_live_last_fpds_seg;
    int8_t hx87_live_rel_top;
    int8_t hx87_live_synced_rel_top;
    uint8_t hx87_live_depth;
    uint8_t hx87_live_arith_count;
    uint8_t hx87_live_insns_left;
    target_ulong hx87_live_pending_pc_next;
    target_ulong hx87_live_loop_jcc_pc;
    TCGLabel *hx87_live_deopt_label;
    TCGLabel *hx87_live_loop_start;
    TCGv_i32 hx87_live_loop_budget;
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
    uint16_t hx87_live_deopt_count;
    struct {
        TCGLabel *label;
        uint32_t eip;
        uint32_t hi;
        uint32_t fpip_val;
        bool fpip_dirty;
    } hx87_live_deopt_stubs[196];
#endif

    TCGv cc_srcT;
    TCGv A0;
    TCGv T0;
    TCGv T1;

    sigjmp_buf jmpbuf;
    TCGOp *prev_insn_start;
    TCGOp *prev_insn_end;
} DisasContext;

static void xmm_cache_flush(DisasContext *s);
static void hx87_live_flush(DisasContext *s);
static void hx87_live_flush_post_insn(DisasContext *s);
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
static void hx87_live_finish_self_loop(DisasContext *s, int b, target_long diff);
#endif

/*
 * Point EIP to next instruction before ending translation.
 * For instructions that can change hflags.
 */
#define DISAS_EOB_NEXT         DISAS_TARGET_0

/*
 * Point EIP to next instruction and set HF_INHIBIT_IRQ if not
 * already set.  For instructions that activate interrupt shadow.
 */
#define DISAS_EOB_INHIBIT_IRQ  DISAS_TARGET_1

/*
 * Return to the main loop; EIP might have already been updated
 * but even in that case do not use lookup_and_goto_ptr().
 */
#define DISAS_EOB_ONLY         DISAS_TARGET_2

/*
 * EIP has already been updated.  For jumps that wish to use
 * lookup_and_goto_ptr()
 */
#define DISAS_JUMP             DISAS_TARGET_3

/*
 * EIP has already been updated.  Use updated value of
 * EFLAGS.TF to determine singlestep trap (SYSCALL/SYSRET).
 */
#define DISAS_EOB_RECHECK_TF   DISAS_TARGET_4

/*
 * XP fork: point EIP to next instruction, then use guarded
 * lookup_and_goto_ptr_state (exiting to main loop only when
 * cpu->interrupt_request != 0 or TF/CF_NO_GOTO_PTR).
 */
#define DISAS_EOB_NEXT_FAST    DISAS_TARGET_5

/*
 * XP fork: EIP already updated; use guarded lookup_and_goto_ptr_state
 * (exiting to main loop only when cpu->interrupt_request != 0 or
 * TF/CF_NO_GOTO_PTR).
 */
#define DISAS_EOB_ONLY_FAST    DISAS_TARGET_6

/* The environment in which user-only runs is constrained. */
#ifdef CONFIG_USER_ONLY
#define PE(S)     true
#define CPL(S)    3
#define IOPL(S)   0
#define SVME(S)   false
#define GUEST(S)  false
#else
#define PE(S)     (((S)->flags & HF_PE_MASK) != 0)
#define CPL(S)    ((S)->cpl)
#define IOPL(S)   ((S)->iopl)
#define SVME(S)   (((S)->flags & HF_SVME_MASK) != 0)
#define GUEST(S)  (((S)->flags & HF_GUEST_MASK) != 0)
#endif
#if defined(CONFIG_USER_ONLY) && defined(TARGET_X86_64)
#define VM86(S)   false
#define CODE32(S) true
#define SS32(S)   true
#define ADDSEG(S) false
#else
#define VM86(S)   (((S)->flags & HF_VM_MASK) != 0)
#define CODE32(S) (((S)->flags & HF_CS32_MASK) != 0)
#define SS32(S)   (((S)->flags & HF_SS32_MASK) != 0)
#define ADDSEG(S) (((S)->flags & HF_ADDSEG_MASK) != 0)
#define SEGLIM(S) (((S)->flags & HF_SEGLIM_MASK) != 0)
#define AC_CHECK(S) (CPL(S) == 3 && \
                     (((S)->flags & (HF_AM_MASK | HF_AC_MASK)) == \
                      (HF_AM_MASK | HF_AC_MASK)))
#endif
#if !defined(TARGET_X86_64)
#define CODE64(S) false
#elif defined(CONFIG_USER_ONLY)
#define CODE64(S) true
#else
#define CODE64(S) (((S)->flags & HF_CS64_MASK) != 0)
#endif
#if defined(CONFIG_USER_ONLY) || defined(TARGET_X86_64)
#define LMA(S)    (((S)->flags & HF_LMA_MASK) != 0)
#else
#define LMA(S)    false
#endif

#ifdef TARGET_X86_64
#define REX_PREFIX(S)  (((S)->prefix & (PREFIX_REX | PREFIX_REX2 | PREFIX_VEX | PREFIX_EVEX)) != 0)
#define REX_W(S)       ((S)->vex_w)
#define REX_R(S)       ((S)->rex_r + 0)
#define REX_X(S)       ((S)->rex_x + 0)
#define REX_B(S)       ((S)->rex_b + 0)
#define EVEX_APX_ND(S) (((S)->evex4 & 0x10) != 0)
#define EVEX_APX_NF(S) (((S)->evex4 & 0x04) != 0)
#else
#define REX_PREFIX(S)  false
#define REX_W(S)       false
#define REX_R(S)       0
#define REX_X(S)       0
#define REX_B(S)       0
#define EVEX_APX_ND(S) 0
#define EVEX_APX_NF(S) 0
#endif

/*
 * Many system-only helpers are not reachable for user-only.
 * Define stub generators here, so that we need not either sprinkle
 * ifdefs through the translator, nor provide the helper function.
 */
#define STUB_HELPER(NAME, ...) \
    static inline void gen_helper_##NAME(__VA_ARGS__) \
    { qemu_build_not_reached(); }

#ifdef CONFIG_USER_ONLY
STUB_HELPER(clgi, TCGv_env env)
STUB_HELPER(flush_page, TCGv_env env, TCGv addr)
STUB_HELPER(inb, TCGv ret, TCGv_env env, TCGv_i32 port)
STUB_HELPER(inw, TCGv ret, TCGv_env env, TCGv_i32 port)
STUB_HELPER(inl, TCGv ret, TCGv_env env, TCGv_i32 port)
STUB_HELPER(monitor, TCGv_env env, TCGv addr)
STUB_HELPER(mwait, TCGv_env env, TCGv_i32 pc_ofs)
STUB_HELPER(outb, TCGv_env env, TCGv_i32 port, TCGv_i32 val)
STUB_HELPER(outw, TCGv_env env, TCGv_i32 port, TCGv_i32 val)
STUB_HELPER(outl, TCGv_env env, TCGv_i32 port, TCGv_i32 val)
STUB_HELPER(stgi, TCGv_env env)
STUB_HELPER(svm_check_intercept, TCGv_env env, TCGv_i32 type)
STUB_HELPER(vmload, TCGv_env env, TCGv_i32 aflag)
STUB_HELPER(vmmcall, TCGv_env env)
STUB_HELPER(vmrun, TCGv_env env, TCGv_i32 aflag, TCGv_i32 pc_ofs)
STUB_HELPER(vmsave, TCGv_env env, TCGv_i32 aflag)
STUB_HELPER(write_crN, TCGv_env env, TCGv_i32 reg, TCGv val)
#endif

static void gen_jmp_rel(DisasContext *s, MemOp ot, int diff, int tb_num);
static void gen_jmp_rel_csize(DisasContext *s, int diff, int tb_num);
static void gen_exception_gpf(DisasContext *s);

/* i386 shift ops */
enum {
    OP_ROL,
    OP_ROR,
    OP_RCL,
    OP_RCR,
    OP_SHL,
    OP_SHR,
    OP_SHL1, /* undocumented */
    OP_SAR = 7,
};

enum {
    JCC_O,
    JCC_B,
    JCC_Z,
    JCC_BE,
    JCC_S,
    JCC_P,
    JCC_L,
    JCC_LE,
};

enum {
    CCMP_T = JCC_P << 1,
    CCMP_F,
};

enum {
    USES_CC_DST  = 1,
    USES_CC_SRC  = 2,
    USES_CC_SRC2 = 4,
    USES_CC_SRCT = 8,
};

/* Bit set if the global variable is live after setting CC_OP to X.  */
static const uint8_t cc_op_live_[] = {
    [CC_OP_DYNAMIC] = USES_CC_DST | USES_CC_SRC | USES_CC_SRC2,
    [CC_OP_EFLAGS] = USES_CC_SRC,
    [CC_OP_MULB ... CC_OP_MULQ] = USES_CC_DST | USES_CC_SRC,
    [CC_OP_ADDB ... CC_OP_ADDQ] = USES_CC_DST | USES_CC_SRC,
    [CC_OP_ADCB ... CC_OP_ADCQ] = USES_CC_DST | USES_CC_SRC | USES_CC_SRC2,
    [CC_OP_SUBB ... CC_OP_SUBQ] = USES_CC_DST | USES_CC_SRC | USES_CC_SRCT,
    [CC_OP_SBBB ... CC_OP_SBBQ] = USES_CC_DST | USES_CC_SRC | USES_CC_SRC2,
    [CC_OP_LOGICB ... CC_OP_LOGICQ] = USES_CC_DST,
    [CC_OP_INCB ... CC_OP_INCQ] = USES_CC_DST | USES_CC_SRC,
    [CC_OP_DECB ... CC_OP_DECQ] = USES_CC_DST | USES_CC_SRC,
    [CC_OP_SHLB ... CC_OP_SHLQ] = USES_CC_DST | USES_CC_SRC,
    [CC_OP_SARB ... CC_OP_SARQ] = USES_CC_DST | USES_CC_SRC,
    [CC_OP_BMILGB ... CC_OP_BMILGQ] = USES_CC_DST | USES_CC_SRC,
    [CC_OP_BLSIB ... CC_OP_BLSIQ] = USES_CC_DST | USES_CC_SRC,
    [CC_OP_CCMPB ... CC_OP_CCMPQ] = USES_CC_DST | USES_CC_SRC | USES_CC_SRC2,
    [CC_OP_ADCX] = USES_CC_DST | USES_CC_SRC,
    [CC_OP_ADOX] = USES_CC_SRC | USES_CC_SRC2,
    [CC_OP_ADCOX] = USES_CC_DST | USES_CC_SRC | USES_CC_SRC2,
    [CC_OP_POPCNT] = USES_CC_DST,
    [CC_OP_SBB_SELF] = USES_CC_DST,
};

static uint8_t cc_op_live(CCOp op)
{
    uint8_t result;
    assert(op >= 0 && op < ARRAY_SIZE(cc_op_live_));

    /*
     * Check that the array is fully populated.  A zero entry would correspond
     * to a fixed value of EFLAGS, which can be obtained with CC_OP_EFLAGS
     * as well.
     */
    result = cc_op_live_[op];
    assert(result);
    return result;
}

static void set_cc_op_1(DisasContext *s, CCOp op, bool dirty)
{
    int dead;

    if (s->cc_op == op) {
        return;
    }

    /* Discard CC computation that will no longer be used.  */
    dead = cc_op_live(s->cc_op) & ~cc_op_live(op);
    if (dead & USES_CC_DST) {
        tcg_gen_discard_tl(cpu_cc_dst);
    }
    if (dead & USES_CC_SRC) {
        tcg_gen_discard_tl(cpu_cc_src);
    }
    if (dead & USES_CC_SRC2) {
        tcg_gen_discard_tl(cpu_cc_src2);
    }
    if (dead & USES_CC_SRCT) {
        s->cc_srcT = NULL;
    }

    if (dirty && s->cc_op == CC_OP_DYNAMIC) {
        tcg_gen_discard_i32(cpu_cc_op);
    }
    s->cc_op_dirty = dirty;
    s->cc_op = op;
}

static void set_cc_op(DisasContext *s, CCOp op)
{
    /*
     * The DYNAMIC setting is translator only, everything else
     * will be spilled later.
     */
    set_cc_op_1(s, op, op != CC_OP_DYNAMIC);
}

static void assume_cc_op(DisasContext *s, CCOp op)
{
    set_cc_op_1(s, op, false);
}

static void gen_update_cc_op(DisasContext *s)
{
    if (s->cc_op_dirty) {
        tcg_gen_movi_i32(cpu_cc_op, s->cc_op);
        s->cc_op_dirty = false;
    }
}

/* In instruction encodings for byte register accesses the
 * register number usually indicates "low 8 bits of register N";
 * however there are some special cases where N 4..7 indicates
 * [AH, CH, DH, BH], ie "bits 15..8 of register N-4". Return
 * true for this special case, false otherwise.
 */
static inline bool byte_reg_is_xH(DisasContext *s, int reg)
{
    /* Any time the REX prefix is present, byte registers are uniform */
    if (reg < 4 || REX_PREFIX(s)) {
        return false;
    }
    return true;
}

/* Select the size of an INS/OUTS operation ("z" operand size).  */
static inline MemOp mo_ins_outs(DisasContext *s)
{
    return s->dflag == MO_16 ? MO_16 : MO_32;
}

/* Select the size of a push/pop operation.  */
static inline MemOp mo_pushpop(DisasContext *s, MemOp ot)
{
    if (CODE64(s)) {
        return ot == MO_16 ? MO_16 : MO_64;
    } else {
        return ot;
    }
}

/* Select the size of the stack pointer.  */
static inline MemOp mo_stacksize(DisasContext *s)
{
    return CODE64(s) ? MO_64 : SS32(s) ? MO_32 : MO_16;
}

/* Compute the result of writing t0 to the OT-sized register REG.
 *
 * If DEST is NULL, store the result into the register and return the
 * register's TCGv.
 *
 * If DEST is not NULL, store the result into DEST and return the
 * register's TCGv.
 */
static TCGv gen_op_deposit_reg_v(DisasContext *s, MemOp ot, int reg, TCGv dest, TCGv t0)
{
    switch(ot) {
    case MO_8:
        if (byte_reg_is_xH(s, reg)) {
            dest = dest ? dest : cpu_regs[reg - 4];
            tcg_gen_deposit_tl(dest, cpu_regs[reg - 4], t0, 8, 8);
            return cpu_regs[reg - 4];
        }
        dest = dest ? dest : cpu_regs[reg];
        tcg_gen_deposit_tl(dest, cpu_regs[reg], t0, 0, 8);
        break;
    case MO_16:
        dest = dest ? dest : cpu_regs[reg];
        tcg_gen_deposit_tl(dest, cpu_regs[reg], t0, 0, 16);
        break;
    case MO_32:
#ifdef TARGET_X86_64
        dest = dest ? dest : cpu_regs[reg];
        tcg_gen_ext32u_tl(dest, t0);
        break;
    case MO_64:
#endif
        dest = dest ? dest : cpu_regs[reg];
        tcg_gen_mov_tl(dest, t0);
        break;
    default:
        g_assert_not_reached();
    }
    return cpu_regs[reg];
}

static void gen_op_mov_reg_v(DisasContext *s, MemOp ot, int reg, TCGv t0)
{
    gen_op_deposit_reg_v(s, ot, reg, NULL, t0);
}

static inline
void gen_op_mov_v_reg(DisasContext *s, MemOp ot, TCGv t0, int reg)
{
    if (ot == MO_8 && byte_reg_is_xH(s, reg)) {
        tcg_gen_shri_tl(t0, cpu_regs[reg - 4], 8);
    } else {
        tcg_gen_mov_tl(t0, cpu_regs[reg]);
    }
}

static void gen_add_A0_im(DisasContext *s, int val)
{
    tcg_gen_addi_tl(s->A0, s->A0, val);
    if (!CODE64(s)) {
        tcg_gen_ext32u_tl(s->A0, s->A0);
    }
}

static inline void gen_op_jmp_v(DisasContext *s, TCGv dest)
{
    tcg_gen_mov_tl(cpu_eip, dest);
    s->pc_save = -1;
}

static inline void gen_op_add_reg(DisasContext *s, MemOp size, int reg, TCGv val)
{
    /* Using cpu_regs[reg] does not work for xH registers.  */
    assert(size >= MO_16);
    if (size == MO_16) {
        TCGv temp = tcg_temp_new();
        tcg_gen_add_tl(temp, cpu_regs[reg], val);
        gen_op_mov_reg_v(s, size, reg, temp);
    } else {
        tcg_gen_add_tl(cpu_regs[reg], cpu_regs[reg], val);
        tcg_gen_ext_tl(cpu_regs[reg], cpu_regs[reg], size);
    }
}

static inline
void gen_op_add_reg_im(DisasContext *s, MemOp size, int reg, int32_t val)
{
    gen_op_add_reg(s, size, reg, tcg_constant_tl(val));
}

static void gen_check_seg_limit(DisasContext *s, int seg, TCGv addr,
                                int size, bool is_write)
{
#ifndef CONFIG_USER_ONLY
    if (!PE(s) || VM86(s) || CODE64(s) || (s->flags & HF_SMM_MASK) ||
        seg < 0 || seg > R_GS) {
        return;
    }
    if (seg != R_CS && seg != R_FS && seg != R_GS && !SEGLIM(s)) {
        return;
    }
    TCGLabel *l_slow = gen_new_label();
    TCGLabel *l_done = gen_new_label();
    TCGv_i32 flags = tcg_temp_new_i32();
    TCGv_i32 lim = tcg_temp_new_i32();
    TCGv off = tcg_temp_new();
    TCGv_i32 off32 = tcg_temp_new_i32();
    uint32_t fmask = DESC_P_MASK | DESC_S_MASK | DESC_CS_MASK |
                     DESC_E_MASK | (is_write ? DESC_W_MASK : 0);
    uint32_t fwant = DESC_P_MASK | DESC_S_MASK |
                     (is_write ? DESC_W_MASK : 0);

    tcg_gen_ld_i32(flags, tcg_env,
                   offsetof(CPUX86State, segs[seg].flags));
    tcg_gen_andi_i32(flags, flags, fmask);
    tcg_gen_brcondi_i32(TCG_COND_NE, flags, fwant, l_slow);

    tcg_gen_sub_tl(off, addr, cpu_seg_base[seg]);
    tcg_gen_trunc_tl_i32(off32, off);
    tcg_gen_ld_i32(lim, tcg_env,
                   offsetof(CPUX86State, segs[seg].limit));
    if (size > 1) {
        TCGv_i32 end32 = tcg_temp_new_i32();
        tcg_gen_addi_i32(end32, off32, size - 1);
        tcg_gen_brcond_i32(TCG_COND_LTU, end32, off32, l_slow);
        tcg_gen_brcond_i32(TCG_COND_GTU, end32, lim, l_slow);
    } else {
        tcg_gen_brcond_i32(TCG_COND_GTU, off32, lim, l_slow);
    }
    tcg_gen_br(l_done);

    gen_set_label(l_slow);
    gen_helper_seg_check(tcg_env, tcg_constant_i32(seg), addr,
                         tcg_constant_i32(size),
                         tcg_constant_i32(is_write));
    gen_set_label(l_done);
#endif
}

static void gen_check_ac(DisasContext *s, TCGv addr, unsigned align_mask)
{
#ifndef CONFIG_USER_ONLY
    if (AC_CHECK(s) && align_mask != 0) {
        TCGLabel *l_ok = gen_new_label();
        TCGv tmp = tcg_temp_new();
        tcg_gen_andi_tl(tmp, addr, align_mask);
        tcg_gen_brcondi_tl(TCG_COND_EQ, tmp, 0, l_ok);
        gen_helper_raise_ac(tcg_env);
        gen_set_label(l_ok);
    }
#endif
}

static inline int gen_addr_seg(DisasContext *s, TCGv a0)
{
    return (a0 == s->A0) ? s->a0_seg : (a0 == s->T0) ? s->t0_seg : -1;
}

static inline void gen_op_ld_v(DisasContext *s, int idx, TCGv t0, TCGv a0)
{
    unsigned size = 1u << (idx & MO_SIZE);
    gen_check_seg_limit(s, gen_addr_seg(s, a0), a0, size, false);
    gen_check_ac(s, a0, size - 1);
    tcg_gen_qemu_ld_tl(t0, a0, s->mem_index, idx | MO_LE);
}

static inline void gen_op_st_v(DisasContext *s, int idx, TCGv t0, TCGv a0)
{
    unsigned size = 1u << (idx & MO_SIZE);
    gen_check_seg_limit(s, gen_addr_seg(s, a0), a0, size, true);
    gen_check_ac(s, a0, size - 1);
    tcg_gen_qemu_st_tl(t0, a0, s->mem_index, idx | MO_LE);
}

static inline void gen_op_st_v_ac2(DisasContext *s, int idx, TCGv t0, TCGv a0)
{
    unsigned size = 1u << (idx & MO_SIZE);
    gen_check_seg_limit(s, gen_addr_seg(s, a0), a0, size, true);
    gen_check_ac(s, a0, 1);
    tcg_gen_qemu_st_tl(t0, a0, s->mem_index, idx | MO_LE);
}

static void gen_update_eip_next(DisasContext *s)
{
    assert(s->pc_save != -1);
    if (tb_cflags(s->base.tb) & CF_PCREL) {
        tcg_gen_addi_tl(cpu_eip, cpu_eip, s->pc - s->pc_save);
    } else if (CODE64(s)) {
        tcg_gen_movi_tl(cpu_eip, s->pc);
    } else {
        tcg_gen_movi_tl(cpu_eip, (uint32_t)(s->pc - s->cs_base));
    }
    s->pc_save = s->pc;
}

static void gen_update_eip_cur(DisasContext *s)
{
    assert(s->pc_save != -1);
    if (tb_cflags(s->base.tb) & CF_PCREL) {
        tcg_gen_addi_tl(cpu_eip, cpu_eip, s->base.pc_next - s->pc_save);
    } else if (CODE64(s)) {
        tcg_gen_movi_tl(cpu_eip, s->base.pc_next);
    } else {
        tcg_gen_movi_tl(cpu_eip, (uint32_t)(s->base.pc_next - s->cs_base));
    }
    s->pc_save = s->base.pc_next;
}

static int cur_insn_len(DisasContext *s)
{
    return s->pc - s->base.pc_next;
}

static TCGv_i32 cur_insn_len_i32(DisasContext *s)
{
    return tcg_constant_i32(cur_insn_len(s));
}

static TCGv_i32 eip_next_i32(DisasContext *s)
{
    assert(s->pc_save != -1);
    /*
     * This function has two users: lcall_real (always 16-bit mode), and
     * iret_protected (16, 32, or 64-bit mode).  IRET only uses the value
     * when EFLAGS.NT is set, which is illegal in 64-bit mode, which is
     * why passing a 32-bit value isn't broken.  To avoid using this where
     * we shouldn't, return -1 in 64-bit mode so that execution goes into
     * the weeds quickly.
     */
    if (CODE64(s)) {
        return tcg_constant_i32(-1);
    }
    if (tb_cflags(s->base.tb) & CF_PCREL) {
        TCGv_i32 ret = tcg_temp_new_i32();
        tcg_gen_trunc_tl_i32(ret, cpu_eip);
        tcg_gen_addi_i32(ret, ret, s->pc - s->pc_save);
        return ret;
    } else {
        return tcg_constant_i32(s->pc - s->cs_base);
    }
}

static TCGv eip_next_tl(DisasContext *s)
{
    assert(s->pc_save != -1);
    if (tb_cflags(s->base.tb) & CF_PCREL) {
        TCGv ret = tcg_temp_new();
        tcg_gen_addi_tl(ret, cpu_eip, s->pc - s->pc_save);
        return ret;
    } else if (CODE64(s)) {
        return tcg_constant_tl(s->pc);
    } else {
        return tcg_constant_tl((uint32_t)(s->pc - s->cs_base));
    }
}

static TCGv eip_cur_tl(DisasContext *s)
{
    assert(s->pc_save != -1);
    if (tb_cflags(s->base.tb) & CF_PCREL) {
        TCGv ret = tcg_temp_new();
        tcg_gen_addi_tl(ret, cpu_eip, s->base.pc_next - s->pc_save);
        return ret;
    } else if (CODE64(s)) {
        return tcg_constant_tl(s->base.pc_next);
    } else {
        return tcg_constant_tl((uint32_t)(s->base.pc_next - s->cs_base));
    }
}

/* Compute SEG:REG into DEST.  SEG is selected from the override segment
   (OVR_SEG) and the default segment (DEF_SEG).  OVR_SEG may be -1 to
   indicate no override.  */
static void gen_lea_v_seg_dest(DisasContext *s, MemOp aflag, TCGv dest, TCGv a0,
                               int def_seg, int ovr_seg)
{
    int easize;
    bool has_base;

    if (ovr_seg < 0) {
        ovr_seg = def_seg;
    }
    if (dest == s->A0) {
        s->a0_seg = ovr_seg;
    } else if (dest == s->T0) {
        s->t0_seg = ovr_seg;
    }
    has_base = ovr_seg >= R_FS || (ovr_seg >= 0 && ADDSEG(s));
    easize = CODE64(s) ? MO_64 : MO_32;

    if (has_base) {
        if (aflag < easize) {
            /* Truncate before summing base.  */
            tcg_gen_ext_tl(dest, a0, aflag);
            a0 = dest;
        }
        tcg_gen_add_tl(dest, a0, cpu_seg_base[ovr_seg]);
        a0 = dest;
    } else {
        /* Possibly one extension, but that's it.  */
        easize = aflag;
    }

    tcg_gen_ext_tl(dest, a0, easize);
}

static void gen_lea_v_seg(DisasContext *s, TCGv a0,
                          int def_seg, int ovr_seg)
{
    gen_lea_v_seg_dest(s, s->aflag, s->A0, a0, def_seg, ovr_seg);
}

static inline void gen_string_movl_A0_ESI(DisasContext *s)
{
    gen_lea_v_seg(s, cpu_regs[R_ESI], R_DS, s->override);
}

static inline void gen_string_movl_A0_EDI(DisasContext *s)
{
    gen_lea_v_seg(s, cpu_regs[R_EDI], R_ES, -1);
}

static void gen_op_j_ecx(DisasContext *s, TCGCond cond, TCGLabel *label1)
{
    TCGv cmpval;
    if (s->aflag == MO_TL) {
        cmpval = cpu_regs[R_ECX];
    } else {
        cmpval = tcg_temp_new();
        tcg_gen_ext_tl(cmpval, cpu_regs[R_ECX], s->aflag);
    }

    tcg_gen_brcondi_tl(cond, cmpval, 0, label1);
}

static inline void gen_op_jz_ecx(DisasContext *s, TCGLabel *label1)
{
    gen_op_j_ecx(s, TCG_COND_EQ, label1);
}

static inline void gen_op_jnz_ecx(DisasContext *s, TCGLabel *label1)
{
    gen_op_j_ecx(s, TCG_COND_NE, label1);
}

static void gen_set_hflag(DisasContext *s, uint32_t mask)
{
    if ((s->flags & mask) == 0) {
        TCGv_i32 t = tcg_temp_new_i32();
        tcg_gen_ld_i32(t, tcg_env, offsetof(CPUX86State, hflags));
        tcg_gen_ori_i32(t, t, mask);
        tcg_gen_st_i32(t, tcg_env, offsetof(CPUX86State, hflags));
        s->flags |= mask;
    }
}

static void gen_reset_hflag(DisasContext *s, uint32_t mask)
{
    if (s->flags & mask) {
        TCGv_i32 t = tcg_temp_new_i32();
        tcg_gen_ld_i32(t, tcg_env, offsetof(CPUX86State, hflags));
        tcg_gen_andi_i32(t, t, ~mask);
        tcg_gen_st_i32(t, tcg_env, offsetof(CPUX86State, hflags));
        s->flags &= ~mask;
    }
}

static void gen_set_eflags(DisasContext *s, target_ulong mask)
{
    TCGv t = tcg_temp_new();

    tcg_gen_ld_tl(t, tcg_env, offsetof(CPUX86State, eflags));
    tcg_gen_ori_tl(t, t, mask);
    tcg_gen_st_tl(t, tcg_env, offsetof(CPUX86State, eflags));
}

static void gen_reset_eflags(DisasContext *s, target_ulong mask)
{
    TCGv t = tcg_temp_new();

    tcg_gen_ld_tl(t, tcg_env, offsetof(CPUX86State, eflags));
    tcg_gen_andi_tl(t, t, ~mask);
    tcg_gen_st_tl(t, tcg_env, offsetof(CPUX86State, eflags));
}

static void gen_helper_in_func(MemOp ot, TCGv v, TCGv_i32 n)
{
    switch (ot) {
    case MO_8:
        gen_helper_inb(v, tcg_env, n);
        break;
    case MO_16:
        gen_helper_inw(v, tcg_env, n);
        break;
    case MO_32:
        gen_helper_inl(v, tcg_env, n);
        break;
    default:
        g_assert_not_reached();
    }
}

static void gen_helper_out_func(MemOp ot, TCGv_i32 v, TCGv_i32 n)
{
    switch (ot) {
    case MO_8:
        gen_helper_outb(tcg_env, v, n);
        break;
    case MO_16:
        gen_helper_outw(tcg_env, v, n);
        break;
    case MO_32:
        gen_helper_outl(tcg_env, v, n);
        break;
    default:
        g_assert_not_reached();
    }
}

/*
 * Validate that access to [port, port + 1<<ot) is allowed.
 * Raise #GP, or VMM exit if not.
 */
static bool gen_check_io(DisasContext *s, MemOp ot, TCGv_i32 port,
                         uint32_t svm_flags)
{
#ifdef CONFIG_USER_ONLY
    /*
     * We do not implement the ioperm(2) syscall, so the TSS check
     * will always fail.
     */
    gen_exception_gpf(s);
    return false;
#else
    if (PE(s) && (CPL(s) > IOPL(s) || VM86(s))) {
        gen_helper_check_io(tcg_env, port, tcg_constant_i32(1 << ot));
    }
    if (GUEST(s)) {
        gen_update_cc_op(s);
        gen_update_eip_cur(s);
        if (s->prefix & (PREFIX_REPZ | PREFIX_REPNZ)) {
            svm_flags |= SVM_IOIO_REP_MASK;
        }
        svm_flags |= 1 << (SVM_IOIO_SIZE_SHIFT + ot);
        gen_helper_svm_check_io(tcg_env, port,
                                tcg_constant_i32(svm_flags),
                                cur_insn_len_i32(s));
    }
    return true;
#endif
}

static void gen_movs(DisasContext *s, MemOp ot, TCGv dshift)
{
    gen_string_movl_A0_ESI(s);
    gen_op_ld_v(s, ot, s->T0, s->A0);
    gen_string_movl_A0_EDI(s);
    gen_op_st_v(s, ot, s->T0, s->A0);

    gen_op_add_reg(s, s->aflag, R_ESI, dshift);
    gen_op_add_reg(s, s->aflag, R_EDI, dshift);
}

/* compute all eflags to reg */
static void gen_mov_eflags(DisasContext *s, TCGv reg)
{
    TCGv dst, src1, src2;
    TCGv_i32 cc_op;
    int live, dead;

    if (s->cc_op == CC_OP_EFLAGS) {
        tcg_gen_mov_tl(reg, cpu_cc_src);
        return;
    }

    dst = cpu_cc_dst;
    src1 = cpu_cc_src;
    src2 = cpu_cc_src2;

    /* Take care to not read values that are not live.  */
    live = cc_op_live(s->cc_op) & ~USES_CC_SRCT;
    dead = live ^ (USES_CC_DST | USES_CC_SRC | USES_CC_SRC2);
    if (dead) {
        TCGv zero = tcg_constant_tl(0);
        if (dead & USES_CC_DST) {
            dst = zero;
        }
        if (dead & USES_CC_SRC) {
            src1 = zero;
        }
        if (dead & USES_CC_SRC2) {
            src2 = zero;
        }
    }

    if (s->cc_op != CC_OP_DYNAMIC) {
        cc_op = tcg_constant_i32(s->cc_op);
    } else {
        cc_op = cpu_cc_op;
    }
    gen_helper_cc_compute_all(reg, dst, src1, src2, cc_op);
}

/* compute all eflags to cc_src */
static void gen_compute_eflags(DisasContext *s)
{
    gen_mov_eflags(s, cpu_cc_src);
    set_cc_op(s, CC_OP_EFLAGS);
}

typedef enum {
    /* imm is valid and reg2 is a constant */
    CC_PREPARE_IMM,
    /* imm is invalid */
    CC_PREPARE_REG,
    /* imm and reg2 are 0, and reg is known to be 0/1 */
    CC_PREPARE_DIRECT,
} CCPrepareRHS;

typedef struct CCPrepare {
    TCGCond cond;
    TCGv reg;
    TCGv reg2;
    target_ulong imm;
    CCPrepareRHS rhs_type;
} CCPrepare;

static CCPrepare gen_prepare_sign_nz(TCGv src, MemOp size)
{
    if (size == MO_TL) {
        return (CCPrepare) { .cond = TCG_COND_LT, .reg = src };
    } else {
        return (CCPrepare) { .cond = TCG_COND_TSTNE, .reg = src,
                             .imm = 1ull << ((8 << size) - 1) };
    }
}

static CCPrepare gen_prepare_val_nz(TCGv src, MemOp size, bool eqz)
{
    if (size == MO_TL) {
        return (CCPrepare) { .cond = eqz ? TCG_COND_EQ : TCG_COND_NE,
                             .reg = src };
    } else {
        return (CCPrepare) { .cond = eqz ? TCG_COND_TSTEQ : TCG_COND_TSTNE,
                             .imm = MAKE_64BIT_MASK(0, 8 << size),
                             .reg = src };
    }
}

/* compute eflags.C, trying to store it in reg if not NULL */
static CCPrepare gen_prepare_eflags_c(DisasContext *s, TCGv reg)
{
    MemOp size;

    switch (s->cc_op) {
    case CC_OP_SUBB ... CC_OP_SUBQ:
        /* (DATA_TYPE)CC_SRCT < (DATA_TYPE)CC_SRC */
        size = s->cc_op - CC_OP_SUBB;
        tcg_gen_ext_tl(s->cc_srcT, s->cc_srcT, size);
        tcg_gen_ext_tl(cpu_cc_src, cpu_cc_src, size);
        return (CCPrepare) { .cond = TCG_COND_LTU, .reg = s->cc_srcT,
                             .reg2 = cpu_cc_src, .rhs_type = CC_PREPARE_REG };

    case CC_OP_ADDB ... CC_OP_ADDQ:
        /* (DATA_TYPE)CC_DST < (DATA_TYPE)CC_SRC */
        size = cc_op_size(s->cc_op);
        tcg_gen_ext_tl(cpu_cc_dst, cpu_cc_dst, size);
        tcg_gen_ext_tl(cpu_cc_src, cpu_cc_src, size);
        return (CCPrepare) { .cond = TCG_COND_LTU, .reg = cpu_cc_dst,
                             .reg2 = cpu_cc_src, .rhs_type = CC_PREPARE_REG };

    case CC_OP_LOGICB ... CC_OP_LOGICQ:
    case CC_OP_POPCNT:
        return (CCPrepare) { .cond = TCG_COND_NEVER, .reg = cpu_cc_dst };

    case CC_OP_INCB ... CC_OP_INCQ:
    case CC_OP_DECB ... CC_OP_DECQ:
        return (CCPrepare) { .cond = TCG_COND_NE, .reg = cpu_cc_src,
                             .rhs_type = CC_PREPARE_DIRECT };

    case CC_OP_SHLB ... CC_OP_SHLQ:
    case CC_OP_CCMPB ... CC_OP_CCMPQ:
        /* (CC_SRC >> (DATA_BITS - 1)) & 1 */
        size = cc_op_size(s->cc_op);
        return gen_prepare_sign_nz(cpu_cc_src, size);

    case CC_OP_MULB ... CC_OP_MULQ:
        return (CCPrepare) { .cond = TCG_COND_NE,
                             .reg = cpu_cc_src };

    case CC_OP_BMILGB ... CC_OP_BMILGQ:
        size = cc_op_size(s->cc_op);
        return gen_prepare_val_nz(cpu_cc_src, size, true);

    case CC_OP_BLSIB ... CC_OP_BLSIQ:
        size = cc_op_size(s->cc_op);
        return gen_prepare_val_nz(cpu_cc_src, size, false);

    case CC_OP_SBB_SELF:
        return (CCPrepare) { .cond = TCG_COND_NE, .reg = cpu_cc_dst };

    case CC_OP_ADCX:
    case CC_OP_ADCOX:
        return (CCPrepare) { .cond = TCG_COND_NE, .reg = cpu_cc_dst,
                             .rhs_type = CC_PREPARE_DIRECT };

    case CC_OP_EFLAGS:
    case CC_OP_ADOX:
    case CC_OP_SARB ... CC_OP_SARQ:
        /* CC_SRC & 1 */
        return (CCPrepare) { .cond = TCG_COND_TSTNE,
                             .reg = cpu_cc_src, .imm = CC_C };

    default:
        {
            /*
             * The need to compute only C from CC_OP_DYNAMIC is important
             * in efficiently implementing e.g. INC/DEC at the start of a TB
             * or carry-dependent ops after cross-TB jumps.  Inline the hot
             * 32-bit CC_OP cases before falling back to helper_cc_compute_c.
             */
            TCGLabel *l_not_incdec = gen_new_label();
            TCGLabel *l_not_logic = gen_new_label();
            TCGLabel *l_not_subl = gen_new_label();
            TCGLabel *l_not_addl = gen_new_label();
            TCGLabel *l_not_eflags = gen_new_label();
            TCGLabel *l_not_shll = gen_new_label();
            TCGLabel *l_slow = gen_new_label();
            TCGLabel *l_done = gen_new_label();
            TCGv_i32 tmp_op = tcg_temp_new_i32();
            TCGv tmp_a = tcg_temp_new();
            TCGv tmp_b = tcg_temp_new();

            QEMU_BUILD_BUG_ON(CC_OP_LOGICQ - CC_OP_LOGICB != 3);
            QEMU_BUILD_BUG_ON(CC_OP_DECQ - CC_OP_INCB != 7);
            QEMU_BUILD_BUG_ON(CC_OP_SARQ - CC_OP_SARB != 3);

            gen_update_cc_op(s);
            if (!reg) {
                reg = tcg_temp_new();
            }

            /* CC_OP_INCB .. CC_OP_DECQ: carry is already 0/1 in cpu_cc_src */
            tcg_gen_subi_i32(tmp_op, cpu_cc_op, CC_OP_INCB);
            tcg_gen_brcondi_i32(TCG_COND_GTU, tmp_op,
                                CC_OP_DECQ - CC_OP_INCB, l_not_incdec);
            tcg_gen_mov_tl(reg, cpu_cc_src);
            tcg_gen_br(l_done);

            /* CC_OP_LOGICB .. CC_OP_LOGICQ: carry is always 0 */
            gen_set_label(l_not_incdec);
            tcg_gen_subi_i32(tmp_op, cpu_cc_op, CC_OP_LOGICB);
            tcg_gen_brcondi_i32(TCG_COND_GTU, tmp_op,
                                CC_OP_LOGICQ - CC_OP_LOGICB, l_not_logic);
            tcg_gen_movi_tl(reg, 0);
            tcg_gen_br(l_done);

            /* CC_OP_SUBL: (uint32_t)(dst + src) < (uint32_t)src */
            gen_set_label(l_not_logic);
            tcg_gen_brcondi_i32(TCG_COND_NE, cpu_cc_op, CC_OP_SUBL,
                                l_not_subl);
            tcg_gen_add_tl(tmp_a, cpu_cc_dst, cpu_cc_src);
            tcg_gen_ext32u_tl(tmp_a, tmp_a);
            tcg_gen_ext32u_tl(tmp_b, cpu_cc_src);
            tcg_gen_setcond_tl(TCG_COND_LTU, reg, tmp_a, tmp_b);
            tcg_gen_br(l_done);

            /* CC_OP_ADDL: (uint32_t)dst < (uint32_t)src */
            gen_set_label(l_not_subl);
            tcg_gen_brcondi_i32(TCG_COND_NE, cpu_cc_op, CC_OP_ADDL,
                                l_not_addl);
            tcg_gen_ext32u_tl(tmp_a, cpu_cc_dst);
            tcg_gen_ext32u_tl(tmp_b, cpu_cc_src);
            tcg_gen_setcond_tl(TCG_COND_LTU, reg, tmp_a, tmp_b);
            tcg_gen_br(l_done);

            /* CC_OP_EFLAGS: cpu_cc_src & 1 */
            gen_set_label(l_not_addl);
            tcg_gen_brcondi_i32(TCG_COND_NE, cpu_cc_op, CC_OP_EFLAGS,
                                l_not_eflags);
            tcg_gen_andi_tl(reg, cpu_cc_src, CC_C);
            tcg_gen_br(l_done);

            /* CC_OP_SHLL: (cpu_cc_src >> 31) & 1 */
            gen_set_label(l_not_eflags);
            tcg_gen_brcondi_i32(TCG_COND_NE, cpu_cc_op, CC_OP_SHLL,
                                l_not_shll);
            tcg_gen_extract_tl(reg, cpu_cc_src, 31, 1);
            tcg_gen_br(l_done);

            /* CC_OP_SARB .. CC_OP_SARQ: cpu_cc_src & 1 */
            gen_set_label(l_not_shll);
            tcg_gen_subi_i32(tmp_op, cpu_cc_op, CC_OP_SARB);
            tcg_gen_brcondi_i32(TCG_COND_GTU, tmp_op,
                                CC_OP_SARQ - CC_OP_SARB, l_slow);
            tcg_gen_andi_tl(reg, cpu_cc_src, CC_C);
            tcg_gen_br(l_done);

            gen_set_label(l_slow);
            gen_helper_cc_compute_c(reg, cpu_cc_dst, cpu_cc_src,
                                    cpu_cc_src2, cpu_cc_op);

            gen_set_label(l_done);
            return (CCPrepare) { .cond = TCG_COND_NE, .reg = reg,
                                 .rhs_type = CC_PREPARE_DIRECT };
        }
    }
}

/* compute eflags.P, trying to store it in reg if not NULL */
static CCPrepare gen_prepare_eflags_p(DisasContext *s, TCGv reg)
{
    gen_compute_eflags(s);
    return (CCPrepare) { .cond = TCG_COND_TSTNE, .reg = cpu_cc_src,
                         .imm = CC_P };
}

/* compute eflags.S, trying to store it in reg if not NULL */
static CCPrepare gen_prepare_eflags_s(DisasContext *s, TCGv reg)
{
    switch (s->cc_op) {
    case CC_OP_DYNAMIC:
        gen_compute_eflags(s);
        /* FALLTHRU */
    case CC_OP_EFLAGS:
    case CC_OP_ADCX:
    case CC_OP_ADOX:
    case CC_OP_ADCOX:
        return (CCPrepare) { .cond = TCG_COND_TSTNE, .reg = cpu_cc_src,
                             .imm = CC_S };
    case CC_OP_POPCNT:
        return (CCPrepare) { .cond = TCG_COND_NEVER, .reg = cpu_cc_dst };
    case CC_OP_CCMPB ... CC_OP_CCMPQ:
        return gen_prepare_sign_nz(cpu_cc_src2, cc_op_size(s->cc_op));
    default:
        return gen_prepare_sign_nz(cpu_cc_dst, cc_op_size(s->cc_op));
    }
}

/* compute eflags.O, trying to store it in reg if not NULL */
static CCPrepare gen_prepare_eflags_o(DisasContext *s, TCGv reg)
{
    switch (s->cc_op) {
    case CC_OP_ADOX:
    case CC_OP_ADCOX:
        return (CCPrepare) { .cond = TCG_COND_NE, .reg = cpu_cc_src2,
                             .rhs_type = CC_PREPARE_DIRECT };
    case CC_OP_SBB_SELF:
    case CC_OP_LOGICB ... CC_OP_LOGICQ:
    case CC_OP_POPCNT:
        return (CCPrepare) { .cond = TCG_COND_NEVER, .reg = cpu_cc_dst };
    case CC_OP_MULB ... CC_OP_MULQ:
        return (CCPrepare) { .cond = TCG_COND_NE, .reg = cpu_cc_src };

    case CC_OP_CCMPB ... CC_OP_CCMPQ:
        if (!reg) {
            reg = tcg_temp_new();
        }
        /*
         * Sum the carry-out vector and the value of the bit below the MSB;
         * the XOR of the top two carry bits ends up in the sign bit.
         */
        int size = cc_op_size(s->cc_op);
        target_ulong adj = 1ull << ((8 << size) - 2);
        tcg_gen_add_tl(reg, cpu_cc_src, tcg_constant_tl(adj));
        return gen_prepare_sign_nz(reg, size);

    default:
        gen_compute_eflags(s);
        /* fallthrough */

    case CC_OP_EFLAGS:
    case CC_OP_ADCX:
        return (CCPrepare) { .cond = TCG_COND_TSTNE, .reg = cpu_cc_src,
                             .imm = CC_O };
    }
}

/* compute eflags.Z, trying to store it in reg if not NULL */
static CCPrepare gen_prepare_eflags_z(DisasContext *s, TCGv reg)
{
    switch (s->cc_op) {
    case CC_OP_EFLAGS:
    case CC_OP_ADCX:
    case CC_OP_ADOX:
    case CC_OP_ADCOX:
        return (CCPrepare) { .cond = TCG_COND_TSTNE, .reg = cpu_cc_src,
                             .imm = CC_Z };
    case CC_OP_DYNAMIC:
        gen_update_cc_op(s);
        if (!reg) {
            reg = tcg_temp_new();
        }
        gen_helper_cc_compute_nz(reg, cpu_cc_dst, cpu_cc_src, cpu_cc_op);
        return (CCPrepare) { .cond = TCG_COND_EQ, .reg = reg, .imm = 0 };
    case CC_OP_POPCNT:
        return (CCPrepare) { .cond = TCG_COND_EQ, .reg = cpu_cc_dst };
    default:
        {
            MemOp size = cc_op_size(s->cc_op);
            return gen_prepare_val_nz(cpu_cc_dst, size, true);
        }
    }
}

/* return how to compute jump opcode 'b'.  'reg' can be clobbered
 * if needed; it may be used for CCPrepare.reg if that will
 * provide more freedom in the translation of a subsequent setcond. */
static CCPrepare gen_prepare_cc(DisasContext *s, int b, TCGv reg)
{
    int inv, jcc_op, cond;
    MemOp size;
    CCPrepare cc;

    inv = b & 1;
    jcc_op = (b >> 1) & 7;

    switch (s->cc_op) {
    case CC_OP_SUBB ... CC_OP_SUBQ:
        /* We optimize relational operators for the cmp/jcc case.  */
        size = cc_op_size(s->cc_op);
        switch (jcc_op) {
        case JCC_BE:
            tcg_gen_ext_tl(s->cc_srcT, s->cc_srcT, size);
            tcg_gen_ext_tl(cpu_cc_src, cpu_cc_src, size);
            cc = (CCPrepare) { .cond = TCG_COND_LEU, .reg = s->cc_srcT,
                               .reg2 = cpu_cc_src, .rhs_type = CC_PREPARE_REG };
            break;
        case JCC_L:
            cond = TCG_COND_LT;
            goto fast_jcc_l;
        case JCC_LE:
            cond = TCG_COND_LE;
        fast_jcc_l:
            tcg_gen_ext_tl(s->cc_srcT, s->cc_srcT, size | MO_SIGN);
            tcg_gen_ext_tl(cpu_cc_src, cpu_cc_src, size | MO_SIGN);
            cc = (CCPrepare) { .cond = cond, .reg = s->cc_srcT,
                               .reg2 = cpu_cc_src, .rhs_type = CC_PREPARE_REG };
            break;

        default:
            goto slow_jcc;
        }
        break;

    case CC_OP_SBB_SELF:
        /* checking for nonzero is usually the most efficient */
        if (jcc_op == JCC_L || jcc_op == JCC_B || jcc_op == JCC_S) {
            jcc_op = JCC_Z;
            inv = !inv;
        }
        goto slow_jcc;

    case CC_OP_CCMPB ... CC_OP_CCMPQ:
        size = cc_op_size(s->cc_op);
        switch (jcc_op) {
            CCPrepare zf;

        case JCC_L:
        case JCC_LE:
            if (!reg) {
                reg = tcg_temp_new();
            }
            /*
             * Sum the carry-out vector and the value of the bit below the MSB;
             * the XOR of the top two carry bits ends up in the sign bit.
             */
            size = s->cc_op - CC_OP_CCMPB;
            target_ulong adj = 1ull << ((8 << size) - 2);
            tcg_gen_add_tl(reg, cpu_cc_src, tcg_constant_tl(adj));
            /* Now XOR in SF too.  */
            tcg_gen_xor_tl(reg, reg, cpu_cc_src2);
            /* And possibly OR the zero flag...  */
            if (jcc_op == JCC_LE) {
                goto ccmp_or_zf;
            }
            cc = gen_prepare_sign_nz(reg, size);
            break;

        case JCC_BE:
            if (!reg) {
                reg = tcg_temp_new();
            }
            tcg_gen_mov_tl(reg, cpu_cc_src);
        ccmp_or_zf:
            /* OR ZF into CF: if CPU_CC_DST is zero, set reg to all ones.  */
            zf = gen_prepare_val_nz(cpu_cc_dst, size, true);
            if (zf.rhs_type != CC_PREPARE_REG) {
                zf.reg2 = tcg_constant_tl(zf.imm);
            }
            tcg_gen_movcond_tl(zf.cond, reg, zf.reg, zf.reg2, tcg_constant_tl(-1), reg);
            cc = gen_prepare_sign_nz(reg, size);
            break;

        default:
            goto slow_jcc;
        }
        break;

    case CC_OP_LOGICB ... CC_OP_LOGICQ:
        /* Mostly used for test+jump */
        size = s->cc_op - CC_OP_LOGICB;
        switch (jcc_op) {
        case JCC_BE:
            /* CF = 0, becomes jz/je */
            jcc_op = JCC_Z;
            goto slow_jcc;
        case JCC_L:
            /* OF = 0, becomes js/jns */
            jcc_op = JCC_S;
            goto slow_jcc;
        case JCC_LE:
            /* SF or ZF, becomes signed <= 0 */
            tcg_gen_ext_tl(cpu_cc_dst, cpu_cc_dst, size | MO_SIGN);
            cc = (CCPrepare) { .cond = TCG_COND_LE, .reg = cpu_cc_dst };
            break;
        default:
            goto slow_jcc;
        }
        break;

    default:
    slow_jcc:
        /* This actually generates good code for JC, JZ and JS.  */
        switch (jcc_op) {
        case JCC_O:
            cc = gen_prepare_eflags_o(s, reg);
            break;
        case JCC_B:
            cc = gen_prepare_eflags_c(s, reg);
            break;
        case JCC_Z:
            cc = gen_prepare_eflags_z(s, reg);
            break;
        case JCC_BE:
            gen_compute_eflags(s);
            cc = (CCPrepare) { .cond = TCG_COND_TSTNE, .reg = cpu_cc_src,
                               .imm = CC_Z | CC_C };
            break;
        case JCC_S:
            cc = gen_prepare_eflags_s(s, reg);
            break;
        case JCC_P:
            cc = gen_prepare_eflags_p(s, reg);
            break;
        case JCC_L:
            gen_compute_eflags(s);
            if (!reg || reg == cpu_cc_src) {
                reg = tcg_temp_new();
            }
            tcg_gen_addi_tl(reg, cpu_cc_src, CC_O - CC_S);
            cc = (CCPrepare) { .cond = TCG_COND_TSTNE, .reg = reg,
                               .imm = CC_O };
            break;
        default:
        case JCC_LE:
            gen_compute_eflags(s);
            if (!reg || reg == cpu_cc_src) {
                reg = tcg_temp_new();
            }
            tcg_gen_addi_tl(reg, cpu_cc_src, CC_O - CC_S);
            cc = (CCPrepare) { .cond = TCG_COND_TSTNE, .reg = reg,
                               .imm = CC_O | CC_Z };
            break;
        }
        break;
    }

    if (cc.rhs_type != CC_PREPARE_REG) {
        cc.reg2 = tcg_constant_tl(cc.imm);
    }
    if (inv) {
        cc.cond = tcg_invert_cond(cc.cond);
    }
    return cc;
}

static void gen_neg_setcc(DisasContext *s, int b, TCGv reg)
{
    CCPrepare cc = gen_prepare_cc(s, b, reg);

    if (cc.rhs_type == CC_PREPARE_DIRECT) {
        if (cc.cond == TCG_COND_EQ) {
            tcg_gen_addi_tl(reg, cc.reg, -1);
        } else {
            tcg_gen_neg_tl(reg, cc.reg);
        }
        return;
    }

    tcg_gen_negsetcond_tl(cc.cond, reg, cc.reg, cc.reg2);
}

static void gen_setcc(DisasContext *s, int b, TCGv reg)
{
    CCPrepare cc = gen_prepare_cc(s, b, reg);

    if (cc.rhs_type == CC_PREPARE_DIRECT) {
        if (cc.cond == TCG_COND_EQ) {
            tcg_gen_xori_tl(reg, cc.reg, 1);
        } else {
            tcg_gen_mov_tl(reg, cc.reg);
        }
        return;
    }

    tcg_gen_setcond_tl(cc.cond, reg, cc.reg, cc.reg2);
}

static inline void gen_compute_eflags_c(DisasContext *s, TCGv reg)
{
    gen_setcc(s, JCC_B << 1, reg);
}

/* generate a conditional jump to label 'l1' according to jump opcode
   value 'b'. In the fast case, T0 is guaranteed not to be used. */
static inline void gen_jcc_noeob(DisasContext *s, int b, TCGLabel *l1)
{
    CCPrepare cc = gen_prepare_cc(s, b, NULL);

    tcg_gen_brcond_tl(cc.cond, cc.reg, cc.reg2, l1);
}

/* Generate a conditional jump to label 'l1' according to jump opcode
   value 'b'. In the fast case, T0 is guaranteed not to be used.
   One or both of the branches will call gen_jmp_rel, so ensure
   cc_op is clean.  */
static inline void gen_jcc(DisasContext *s, int b, TCGLabel *l1)
{
    CCPrepare cc = gen_prepare_cc(s, b, NULL);

    /*
     * Note that this must be _after_ gen_prepare_cc, because it can change
     * the cc_op to CC_OP_EFLAGS (because it's CC_OP_DYNAMIC or because
     * it's cheaper to just compute the flags)!
     */
    gen_update_cc_op(s);
    tcg_gen_brcond_tl(cc.cond, cc.reg, cc.reg2, l1);
}

static void gen_stos(DisasContext *s, MemOp ot, TCGv dshift)
{
    gen_string_movl_A0_EDI(s);
    gen_op_st_v(s, ot, s->T0, s->A0);
    gen_op_add_reg(s, s->aflag, R_EDI, dshift);
}

static void gen_lods(DisasContext *s, MemOp ot, TCGv dshift)
{
    gen_string_movl_A0_ESI(s);
    gen_op_ld_v(s, ot, s->T0, s->A0);
    gen_op_mov_reg_v(s, ot, R_EAX, s->T0);
    gen_op_add_reg(s, s->aflag, R_ESI, dshift);
}

static void gen_scas(DisasContext *s, MemOp ot, TCGv dshift)
{
    s->cc_srcT = tcg_temp_new();
    gen_string_movl_A0_EDI(s);
    gen_op_ld_v(s, ot, s->T1, s->A0);
    tcg_gen_mov_tl(cpu_cc_src, s->T1);
    tcg_gen_mov_tl(s->cc_srcT, s->T0);
    tcg_gen_sub_tl(cpu_cc_dst, s->T0, s->T1);
    set_cc_op(s, CC_OP_SUBB + ot);

    gen_op_add_reg(s, s->aflag, R_EDI, dshift);
}

static void gen_cmps(DisasContext *s, MemOp ot, TCGv dshift)
{
    s->cc_srcT = tcg_temp_new();
    gen_string_movl_A0_EDI(s);
    gen_op_ld_v(s, ot, s->T1, s->A0);
    gen_string_movl_A0_ESI(s);
    gen_op_ld_v(s, ot, s->T0, s->A0);
    tcg_gen_mov_tl(cpu_cc_src, s->T1);
    tcg_gen_mov_tl(s->cc_srcT, s->T0);
    tcg_gen_sub_tl(cpu_cc_dst, s->T0, s->T1);
    set_cc_op(s, CC_OP_SUBB + ot);

    gen_op_add_reg(s, s->aflag, R_ESI, dshift);
    gen_op_add_reg(s, s->aflag, R_EDI, dshift);
}

static void gen_bpt_io(DisasContext *s, TCGv_i32 t_port, int ot)
{
    if (s->flags & HF_IOBPT_MASK) {
#ifdef CONFIG_USER_ONLY
        /* user-mode cpu should not be in IOBPT mode */
        g_assert_not_reached();
#else
        TCGv_i32 t_size = tcg_constant_i32(1 << ot);
        TCGv t_next = eip_next_tl(s);
        gen_helper_bpt_io(tcg_env, t_port, t_size, t_next);
#endif /* CONFIG_USER_ONLY */
    }
}

static void gen_ins(DisasContext *s, MemOp ot, TCGv dshift)
{
    TCGv_i32 port = tcg_temp_new_i32();

    gen_string_movl_A0_EDI(s);
    /* Note: we must do this dummy write first to be restartable in
       case of page fault. */
    tcg_gen_movi_tl(s->T0, 0);
    gen_op_st_v(s, ot, s->T0, s->A0);
    tcg_gen_trunc_tl_i32(port, cpu_regs[R_EDX]);
    tcg_gen_andi_i32(port, port, 0xffff);
    gen_helper_in_func(ot, s->T0, port);
    gen_op_st_v(s, ot, s->T0, s->A0);
    gen_op_add_reg(s, s->aflag, R_EDI, dshift);
    gen_bpt_io(s, port, ot);
}

static void gen_outs(DisasContext *s, MemOp ot, TCGv dshift)
{
    TCGv_i32 port = tcg_temp_new_i32();
    TCGv_i32 value = tcg_temp_new_i32();

    gen_string_movl_A0_ESI(s);
    gen_op_ld_v(s, ot, s->T0, s->A0);

    tcg_gen_trunc_tl_i32(port, cpu_regs[R_EDX]);
    tcg_gen_andi_i32(port, port, 0xffff);
    tcg_gen_trunc_tl_i32(value, s->T0);
    gen_helper_out_func(ot, port, value);
    gen_op_add_reg(s, s->aflag, R_ESI, dshift);
    gen_bpt_io(s, port, ot);
}

#define REP_MAX 65535

static void do_gen_rep(DisasContext *s, MemOp ot, TCGv dshift,
                       void (*fn)(DisasContext *s, MemOp ot, TCGv dshift),
                       bool is_repz_nz)
{
    TCGLabel *last = gen_new_label();
    TCGLabel *loop = gen_new_label();
    TCGLabel *done = gen_new_label();

    target_ulong cx_mask = MAKE_64BIT_MASK(0, 8 << s->aflag);
    TCGv cx_next = tcg_temp_new();

    /*
     * Check if we must translate a single iteration only.  Normally, HF_RF_MASK
     * would also limit translation blocks to one instruction, so that gen_eob
     * can reset the flag; here however RF is set throughout the repetition, so
     * we can plow through until CX/ECX/RCX is zero.
     */
    bool can_loop =
        (!(tb_cflags(s->base.tb) & (CF_USE_ICOUNT | CF_SINGLE_STEP))
	 && !(s->flags & (HF_TF_MASK | HF_INHIBIT_IRQ_MASK)));
    bool had_rf = s->flags & HF_RF_MASK;

    /*
     * Even if EFLAGS.RF was set on entry (such as if we're on the second or
     * later iteration and an exception or interrupt happened), force gen_eob()
     * not to clear the flag.  We do that ourselves after the last iteration.
     */
    s->flags &= ~HF_RF_MASK;

    /*
     * For CMPS/SCAS, the CC_OP after a memory fault could come from either
     * the previous instruction or the string instruction; but because we
     * arrange to keep CC_OP up to date all the time, just mark the whole
     * insn as CC_OP_DYNAMIC.
     *
     * It's not a problem to do this even for instructions that do not
     * modify the flags, so do it unconditionally.
     */
    gen_update_cc_op(s);
    tcg_set_insn_start_param(s->base.insn_start, 1, CC_OP_DYNAMIC);

    /* Any iteration at all?  */
    tcg_gen_brcondi_tl(TCG_COND_TSTEQ, cpu_regs[R_ECX], cx_mask, done);

    /*
     * From now on we operate on the value of CX/ECX/RCX that will be written
     * back, which is stored in cx_next.  There can be no carry, so we can zero
     * extend here if needed and not do any expensive deposit operations later.
     */
    tcg_gen_subi_tl(cx_next, cpu_regs[R_ECX], 1);
#ifdef TARGET_X86_64
    if (s->aflag == MO_32) {
        tcg_gen_ext32u_tl(cx_next, cx_next);
        cx_mask = ~0;
    }
#endif

    /*
     * The last iteration is handled outside the loop, so that cx_next
     * can never underflow.
     */
    if (can_loop) {
        tcg_gen_brcondi_tl(TCG_COND_TSTEQ, cx_next, cx_mask, last);
    }

    gen_set_label(loop);
    fn(s, ot, dshift);
    tcg_gen_mov_tl(cpu_regs[R_ECX], cx_next);
    gen_update_cc_op(s);

    /* Leave if REP condition fails.  */
    if (is_repz_nz) {
        int nz = (s->prefix & PREFIX_REPNZ) ? 1 : 0;
        gen_jcc_noeob(s, (JCC_Z << 1) | (nz ^ 1), done);
        /* gen_prepare_eflags_z never changes cc_op.  */
	assert(!s->cc_op_dirty);
    }

    if (can_loop) {
        tcg_gen_subi_tl(cx_next, cx_next, 1);
        tcg_gen_brcondi_tl(TCG_COND_TSTNE, cx_next, REP_MAX, loop);
        tcg_gen_brcondi_tl(TCG_COND_TSTEQ, cx_next, cx_mask, last);
    }

    /*
     * Traps or interrupts set RF_MASK if they happen after any iteration
     * but the last.  Set it here before giving the main loop a chance to
     * execute.  (For faults, seg_helper.c sets the flag as usual).
     */
    if (!had_rf) {
        gen_set_eflags(s, RF_MASK);
    }

    /* Go to the main loop but reenter the same instruction.  */
    gen_jmp_rel_csize(s, -cur_insn_len(s), 0);

    if (can_loop) {
        /*
         * The last iteration needs no conditional jump, even if is_repz_nz,
         * because the repeats are ending anyway.
         */
        gen_set_label(last);
        set_cc_op(s, CC_OP_DYNAMIC);
        fn(s, ot, dshift);
        tcg_gen_mov_tl(cpu_regs[R_ECX], cx_next);
        gen_update_cc_op(s);
    }

    /* CX/ECX/RCX is zero, or REPZ/REPNZ broke the repetition.  */
    gen_set_label(done);
    set_cc_op(s, CC_OP_DYNAMIC);
    if (had_rf) {
        gen_reset_eflags(s, RF_MASK);
    }
    gen_jmp_rel_csize(s, 0, 1);
}

static void do_gen_string(DisasContext *s, MemOp ot,
                          void (*fn)(DisasContext *s, MemOp ot, TCGv dshift),
                          bool is_repz_nz)
{
    TCGv dshift = tcg_temp_new();
    tcg_gen_ld32s_tl(dshift, tcg_env, offsetof(CPUX86State, df));
    tcg_gen_shli_tl(dshift, dshift, ot);

    if (s->prefix & (PREFIX_REPZ | PREFIX_REPNZ)) {
        do_gen_rep(s, ot, dshift, fn, is_repz_nz);
    } else {
        fn(s, ot, dshift);
    }
}

static void gen_repz(DisasContext *s, MemOp ot,
                     void (*fn)(DisasContext *s, MemOp ot, TCGv dshift))
{
    do_gen_string(s, ot, fn, false);
}

static void gen_repz_nz(DisasContext *s, MemOp ot,
                        void (*fn)(DisasContext *s, MemOp ot, TCGv dshift))
{
    do_gen_string(s, ot, fn, true);
}

enum {
    FST_EMPTY_M32 = 0,
    FST_EMPTY_M64 = 1,
    FST_EMPTY_M80 = 2,
    FST_EMPTY_I16 = 3,
    FST_EMPTY_I32 = 4,
    FST_EMPTY_I64 = 5,
    FST_EMPTY_BCD = 6,
};

static void gen_fpu_clear_c1(void)
{
    TCGv_i32 fpus = tcg_temp_new_i32();

    tcg_gen_ld16u_i32(fpus, tcg_env, offsetof(CPUX86State, fpus));
    tcg_gen_andi_i32(fpus, fpus, ~0x0200);
    tcg_gen_st16_i32(fpus, tcg_env, offsetof(CPUX86State, fpus));
}

static void gen_fptag_ld(TCGv_i32 tag, TCGv_i32 idx)
{
    TCGv_ptr ptr = tcg_temp_new_ptr();

    tcg_gen_ext_i32_ptr(ptr, idx);
    tcg_gen_add_ptr(ptr, tcg_env, ptr);
    tcg_gen_ld8u_i32(tag, ptr, offsetof(CPUX86State, fptags));
}

static void gen_brcond_st0_empty(TCGLabel *l_empty)
{
    TCGv_i32 stt = tcg_temp_new_i32();
    TCGv_i32 tag = tcg_temp_new_i32();

    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    gen_fptag_ld(tag, stt);
    tcg_gen_brcondi_i32(TCG_COND_NE, tag, 0, l_empty);
}

static void gen_fpop(void)
{
    TCGv_i32 stt = tcg_temp_new_i32();
    TCGv_ptr ptr = tcg_temp_new_ptr();

    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    tcg_gen_ext_i32_ptr(ptr, stt);
    tcg_gen_add_ptr(ptr, tcg_env, ptr);
    tcg_gen_st8_i32(tcg_constant_i32(1), ptr, offsetof(CPUX86State, fptags));
    tcg_gen_addi_i32(stt, stt, 1);
    tcg_gen_andi_i32(stt, stt, 7);
    tcg_gen_st_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
}

static void gen_fpreg_ptr(TCGv_ptr ptr, TCGv_i32 idx)
{
    TCGv_i32 off = tcg_temp_new_i32();

    QEMU_BUILD_BUG_ON(sizeof(FPReg) != 16 ||
                      offsetof(FPReg, d.low) != 0 ||
                      offsetof(FPReg, d.high) != 8);
    tcg_gen_shli_i32(off, idx, 4);
    tcg_gen_ext_i32_ptr(ptr, off);
    tcg_gen_add_ptr(ptr, tcg_env, ptr);
}

/*
 * XP fork: branchless inline int32 -> floatx80 conversion (fildl/filds/fixxx).
 * Exact for all 2^32 signed 32-bit integers regardless of x87 PC/RC, with no
 * exception flags raised. Uses host lzcnt via tcg_gen_clzi_i32.
 */
static void gen_int32_to_floatx80(TCGv_i32 val, TCGv_i64 out_low,
                                  TCGv_i32 out_high)
{
    TCGv_i32 sign_mask = tcg_temp_new_i32();
    TCGv_i32 abs32 = tcg_temp_new_i32();
    TCGv_i32 lz = tcg_temp_new_i32();
    TCGv_i32 exp = tcg_temp_new_i32();
    TCGv_i32 sign16 = tcg_temp_new_i32();
    TCGv_i64 abs64 = tcg_temp_new_i64();
    TCGv_i64 lz64 = tcg_temp_new_i64();

    tcg_gen_sari_i32(sign_mask, val, 31);
    tcg_gen_xor_i32(abs32, val, sign_mask);
    tcg_gen_sub_i32(abs32, abs32, sign_mask);
    tcg_gen_clzi_i32(lz, abs32, 32);

    /*
     * 0 <= lz <= 32, so 64-bit shift count is strictly < 64.
     * When val == 0, abs64 == 0 so out_low is already 0.
     */
    tcg_gen_extu_i32_i64(abs64, abs32);
    tcg_gen_extu_i32_i64(lz64, lz);
    tcg_gen_shl_i64(out_low, abs64, lz64);
    tcg_gen_shli_i64(out_low, out_low, 32);

    tcg_gen_subfi_i32(exp, 16383 + 31, lz);
    tcg_gen_andi_i32(sign16, sign_mask, 0x8000);
    tcg_gen_or_i32(exp, exp, sign16);
    tcg_gen_movcond_i32(TCG_COND_EQ, out_high, val, tcg_constant_i32(0),
                        tcg_constant_i32(0), exp);
}

static void gen_fildl_FT0(TCGv_i32 val)
{
    TCGv_i64 low = tcg_temp_new_i64();
    TCGv_i32 high = tcg_temp_new_i32();

    gen_int32_to_floatx80(val, low, high);
    tcg_gen_st_i64(low, tcg_env, offsetof(CPUX86State, ft0.low));
    tcg_gen_st16_i32(high, tcg_env, offsetof(CPUX86State, ft0.high));
}

static void gen_fildl_ST0(TCGv_i32 val)
{
    TCGLabel *l_overflow = gen_new_label();
    TCGLabel *l_done = gen_new_label();
    TCGv_i64 low = tcg_temp_new_i64();
    TCGv_i32 high = tcg_temp_new_i32();
    TCGv_i32 stt = tcg_temp_new_i32();
    TCGv_i32 tag = tcg_temp_new_i32();
    TCGv_ptr ptr = tcg_temp_new_ptr();
    TCGv_ptr tag_ptr = tcg_temp_new_ptr();

    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    tcg_gen_subi_i32(stt, stt, 1);
    tcg_gen_andi_i32(stt, stt, 7);
    tcg_gen_ext_i32_ptr(tag_ptr, stt);
    tcg_gen_add_ptr(tag_ptr, tcg_env, tag_ptr);
    tcg_gen_ld8u_i32(tag, tag_ptr, offsetof(CPUX86State, fptags));
    tcg_gen_brcondi_i32(TCG_COND_EQ, tag, 0, l_overflow);

    gen_int32_to_floatx80(val, low, high);
    tcg_gen_st_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    gen_fpreg_ptr(ptr, stt);
    tcg_gen_st_i64(low, ptr, offsetof(CPUX86State, fpregs[0].d.low));
    tcg_gen_st16_i32(high, ptr, offsetof(CPUX86State, fpregs[0].d.high));
    tcg_gen_st8_i32(tcg_constant_i32(0), tag_ptr, offsetof(CPUX86State, fptags));
    gen_fpu_clear_c1();
    tcg_gen_br(l_done);

    gen_set_label(l_overflow);
    gen_helper_fpush_overflow(tcg_env);

    gen_set_label(l_done);
}

static void gen_flds_ST0(TCGv_i32 val)
{
    TCGLabel *l_zero_or_slow = gen_new_label();
    TCGLabel *l_slow = gen_new_label();
    TCGLabel *l_store = gen_new_label();
    TCGLabel *l_done = gen_new_label();
    TCGv_i32 exp = tcg_temp_new_i32();
    TCGv_i32 tmp = tcg_temp_new_i32();
    TCGv_i32 high = tcg_temp_new_i32();
    TCGv_i64 low = tcg_temp_new_i64();
    TCGv_i32 stt = tcg_temp_new_i32();
    TCGv_i32 tag = tcg_temp_new_i32();
    TCGv_ptr ptr = tcg_temp_new_ptr();
    TCGv_ptr tag_ptr = tcg_temp_new_ptr();

    /* Normal float32: 1 <= exp <= 254 (exact, flag-free across all PC/RC) */
    tcg_gen_extract_i32(exp, val, 23, 8);
    tcg_gen_subi_i32(tmp, exp, 1);
    tcg_gen_brcondi_i32(TCG_COND_GEU, tmp, 254, l_zero_or_slow);

    tcg_gen_shri_i32(tmp, val, 16);
    tcg_gen_andi_i32(tmp, tmp, 0x8000);
    tcg_gen_addi_i32(high, exp, 16383 - 127);
    tcg_gen_or_i32(high, high, tmp);

    tcg_gen_andi_i32(tmp, val, 0x7fffff);
    tcg_gen_extu_i32_i64(low, tmp);
    tcg_gen_shli_i64(low, low, 40);
    tcg_gen_ori_i64(low, low, 1ULL << 63);
    tcg_gen_br(l_store);

    gen_set_label(l_zero_or_slow);
    /* Signed zero: (val & 0x7fffffff) == 0 */
    tcg_gen_andi_i32(tmp, val, 0x7fffffff);
    tcg_gen_brcondi_i32(TCG_COND_NE, tmp, 0, l_slow);
    tcg_gen_shri_i32(high, val, 16);
    tcg_gen_movi_i64(low, 0);

    gen_set_label(l_store);
    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    tcg_gen_subi_i32(stt, stt, 1);
    tcg_gen_andi_i32(stt, stt, 7);
    tcg_gen_ext_i32_ptr(tag_ptr, stt);
    tcg_gen_add_ptr(tag_ptr, tcg_env, tag_ptr);
    tcg_gen_ld8u_i32(tag, tag_ptr, offsetof(CPUX86State, fptags));
    tcg_gen_brcondi_i32(TCG_COND_EQ, tag, 0, l_slow);
    tcg_gen_st_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    gen_fpreg_ptr(ptr, stt);
    tcg_gen_st_i64(low, ptr, offsetof(CPUX86State, fpregs[0].d.low));
    tcg_gen_st16_i32(high, ptr, offsetof(CPUX86State, fpregs[0].d.high));
    tcg_gen_st8_i32(tcg_constant_i32(0), tag_ptr, offsetof(CPUX86State, fptags));
    gen_fpu_clear_c1();
    tcg_gen_br(l_done);

    gen_set_label(l_slow);
    gen_helper_flds_ST0(tcg_env, val);

    gen_set_label(l_done);
}

static void gen_fldl_ST0(TCGv_i64 val)
{
    TCGLabel *l_zero_or_slow = gen_new_label();
    TCGLabel *l_slow = gen_new_label();
    TCGLabel *l_store = gen_new_label();
    TCGLabel *l_done = gen_new_label();
    TCGv_i64 exp64 = tcg_temp_new_i64();
    TCGv_i64 tmp64 = tcg_temp_new_i64();
    TCGv_i32 high = tcg_temp_new_i32();
    TCGv_i64 low = tcg_temp_new_i64();
    TCGv_i32 stt = tcg_temp_new_i32();
    TCGv_i32 tag = tcg_temp_new_i32();
    TCGv_ptr ptr = tcg_temp_new_ptr();
    TCGv_ptr tag_ptr = tcg_temp_new_ptr();

    /* Normal float64: 1 <= exp <= 2046 (exact, flag-free across all PC/RC) */
    tcg_gen_extract_i64(exp64, val, 52, 11);
    tcg_gen_subi_i64(tmp64, exp64, 1);
    tcg_gen_brcondi_i64(TCG_COND_GEU, tmp64, 2046, l_zero_or_slow);

    tcg_gen_shri_i64(tmp64, val, 48);
    tcg_gen_andi_i64(tmp64, tmp64, 0x8000);
    tcg_gen_addi_i64(exp64, exp64, 16383 - 1023);
    tcg_gen_or_i64(tmp64, tmp64, exp64);
    tcg_gen_extrl_i64_i32(high, tmp64);

    tcg_gen_andi_i64(low, val, 0xfffffffffffffULL);
    tcg_gen_shli_i64(low, low, 11);
    tcg_gen_ori_i64(low, low, 1ULL << 63);
    tcg_gen_br(l_store);

    gen_set_label(l_zero_or_slow);
    /* Signed zero: (val & 0x7fffffffffffffffULL) == 0 */
    tcg_gen_andi_i64(tmp64, val, 0x7fffffffffffffffULL);
    tcg_gen_brcondi_i64(TCG_COND_NE, tmp64, 0, l_slow);
    tcg_gen_shri_i64(tmp64, val, 48);
    tcg_gen_extrl_i64_i32(high, tmp64);
    tcg_gen_movi_i64(low, 0);

    gen_set_label(l_store);
    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    tcg_gen_subi_i32(stt, stt, 1);
    tcg_gen_andi_i32(stt, stt, 7);
    tcg_gen_ext_i32_ptr(tag_ptr, stt);
    tcg_gen_add_ptr(tag_ptr, tcg_env, tag_ptr);
    tcg_gen_ld8u_i32(tag, tag_ptr, offsetof(CPUX86State, fptags));
    tcg_gen_brcondi_i32(TCG_COND_EQ, tag, 0, l_slow);
    tcg_gen_st_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    gen_fpreg_ptr(ptr, stt);
    tcg_gen_st_i64(low, ptr, offsetof(CPUX86State, fpregs[0].d.low));
    tcg_gen_st16_i32(high, ptr, offsetof(CPUX86State, fpregs[0].d.high));
    tcg_gen_st8_i32(tcg_constant_i32(0), tag_ptr, offsetof(CPUX86State, fptags));
    gen_fpu_clear_c1();
    tcg_gen_br(l_done);

    gen_set_label(l_slow);
    gen_helper_fldl_ST0(tcg_env, val);

    gen_set_label(l_done);
}

static void gen_fsts_mem(DisasContext *s, bool do_pop)
{
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
    if (tcg_x86_hx87_enabled()) {
        TCGLabel *l_slow = gen_new_label();
        TCGLabel *l_done = gen_new_label();
        TCGv_i32 res = tcg_temp_new_i32();
        TCGv_i32 status = tcg_temp_new_i32();
        TCGv_i32 fpus = tcg_temp_new_i32();

        tcg_gen_x86_hx87_try_fsts(res, status);
        tcg_gen_brcondi_i32(TCG_COND_EQ, status, 0, l_slow);

        /* Store BEFORE popping or updating C1 so #PF is 100% atomic. */
        tcg_gen_qemu_st_i32(res, s->A0, s->mem_index, MO_LEUL);
        if (do_pop) {
            gen_fpop();
        }
        tcg_gen_ld16u_i32(fpus, tcg_env, offsetof(CPUX86State, fpus));
        tcg_gen_andi_i32(fpus, fpus, ~0x0200);
        tcg_gen_andi_i32(status, status, 0x0200);
        tcg_gen_or_i32(fpus, fpus, status);
        tcg_gen_st16_i32(fpus, tcg_env, offsetof(CPUX86State, fpus));
        tcg_gen_br(l_done);

        gen_set_label(l_slow);
        gen_helper_fsts_mem(tcg_env, s->A0, tcg_constant_i32(do_pop));

        gen_set_label(l_done);
        return;
    }
#endif
    TCGLabel *l_zero_or_slow = gen_new_label();
    TCGLabel *l_store = gen_new_label();
    TCGLabel *l_slow = gen_new_label();
    TCGLabel *l_done = gen_new_label();
    TCGv_i32 res = tcg_temp_new_i32();
    TCGv_i32 stt = tcg_temp_new_i32();
    TCGv_ptr ptr = tcg_temp_new_ptr();
    TCGv_i32 high = tcg_temp_new_i32();
    TCGv_i32 exp = tcg_temp_new_i32();
    TCGv_i32 tmp = tcg_temp_new_i32();
    TCGv_i64 low = tcg_temp_new_i64();
    TCGv_i64 mask = tcg_temp_new_i64();

    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    gen_fpreg_ptr(ptr, stt);
    tcg_gen_ld_i64(low, ptr, offsetof(CPUX86State, fpregs[0].d.low));
    tcg_gen_ld16u_i32(high, ptr, offsetof(CPUX86State, fpregs[0].d.high));

    /*
     * Exact normal float32 fast path (zero rounding, zero exceptions,
     * independent of RC/PC and exception masks):
     *   16257 <= exp <= 16510 (unbiased [-126, 127])
     *   low bit 63 == 1 (normal) and low bits 39..0 == 0 (exact in float32)
     */
    tcg_gen_andi_i32(exp, high, 0x7fff);
    tcg_gen_subi_i32(tmp, exp, 16257);
    tcg_gen_brcondi_i32(TCG_COND_GEU, tmp, 254, l_zero_or_slow);

    tcg_gen_andi_i64(mask, low, 0x800000ffffffffffULL);
    tcg_gen_brcondi_i64(TCG_COND_NE, mask, 0x8000000000000000ULL, l_slow);

    tcg_gen_shri_i64(mask, low, 40);
    tcg_gen_extrl_i64_i32(res, mask);
    tcg_gen_andi_i32(res, res, 0x7fffff);
    tcg_gen_addi_i32(tmp, tmp, 1);
    tcg_gen_shli_i32(tmp, tmp, 23);
    tcg_gen_or_i32(res, res, tmp);
    tcg_gen_andi_i32(tmp, high, 0x8000);
    tcg_gen_shli_i32(tmp, tmp, 16);
    tcg_gen_or_i32(res, res, tmp);
    tcg_gen_br(l_store);

    gen_set_label(l_zero_or_slow);
    /* Signed zero: exp == 0 && low == 0 */
    tcg_gen_brcondi_i32(TCG_COND_NE, exp, 0, l_slow);
    tcg_gen_brcondi_i64(TCG_COND_NE, low, 0, l_slow);
    tcg_gen_shli_i32(res, high, 16);

    gen_set_label(l_store);
    tcg_gen_qemu_st_i32(res, s->A0, s->mem_index, MO_LEUL);
    if (do_pop) {
        gen_fpop();
    }
    gen_fpu_clear_c1();
    tcg_gen_br(l_done);

    gen_set_label(l_slow);
    gen_helper_fsts_mem(tcg_env, s->A0, tcg_constant_i32(do_pop));

    gen_set_label(l_done);
}

static void gen_fstl_mem(DisasContext *s, bool do_pop)
{
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
    if (tcg_x86_hx87_enabled()) {
        TCGLabel *l_slow = gen_new_label();
        TCGLabel *l_done = gen_new_label();
        TCGv_i64 res = tcg_temp_new_i64();
        TCGv_i64 status = tcg_temp_new_i64();
        TCGv_i32 status32 = tcg_temp_new_i32();
        TCGv_i32 fpus = tcg_temp_new_i32();

        tcg_gen_x86_hx87_try_fstl(res, status);
        tcg_gen_brcondi_i64(TCG_COND_EQ, status, 0, l_slow);

        /* Store BEFORE popping or updating C1 so #PF is 100% atomic. */
        tcg_gen_qemu_st_i64(res, s->A0, s->mem_index, MO_LEUQ);
        if (do_pop) {
            gen_fpop();
        }
        tcg_gen_extrl_i64_i32(status32, status);
        tcg_gen_ld16u_i32(fpus, tcg_env, offsetof(CPUX86State, fpus));
        tcg_gen_andi_i32(fpus, fpus, ~0x0200);
        tcg_gen_andi_i32(status32, status32, 0x0200);
        tcg_gen_or_i32(fpus, fpus, status32);
        tcg_gen_st16_i32(fpus, tcg_env, offsetof(CPUX86State, fpus));
        tcg_gen_br(l_done);

        gen_set_label(l_slow);
        gen_helper_fstl_mem(tcg_env, s->A0, tcg_constant_i32(do_pop));

        gen_set_label(l_done);
        return;
    }
#endif
    TCGLabel *l_zero_or_slow = gen_new_label();
    TCGLabel *l_store = gen_new_label();
    TCGLabel *l_slow = gen_new_label();
    TCGLabel *l_done = gen_new_label();
    TCGv_i64 res = tcg_temp_new_i64();
    TCGv_i32 stt = tcg_temp_new_i32();
    TCGv_ptr ptr = tcg_temp_new_ptr();
    TCGv_i32 high = tcg_temp_new_i32();
    TCGv_i32 exp = tcg_temp_new_i32();
    TCGv_i32 tmp = tcg_temp_new_i32();
    TCGv_i64 low = tcg_temp_new_i64();
    TCGv_i64 tmp64 = tcg_temp_new_i64();

    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    gen_fpreg_ptr(ptr, stt);
    tcg_gen_ld_i64(low, ptr, offsetof(CPUX86State, fpregs[0].d.low));
    tcg_gen_ld16u_i32(high, ptr, offsetof(CPUX86State, fpregs[0].d.high));

    /*
     * Exact normal float64 fast path (zero rounding, zero exceptions,
     * independent of RC/PC and exception masks):
     *   15361 <= exp <= 17406 (unbiased [-1022, 1023])
     *   low bit 63 == 1 (normal) and low bits 10..0 == 0 (exact in float64)
     */
    tcg_gen_andi_i32(exp, high, 0x7fff);
    tcg_gen_subi_i32(tmp, exp, 15361);
    tcg_gen_brcondi_i32(TCG_COND_GEU, tmp, 2046, l_zero_or_slow);

    tcg_gen_andi_i64(tmp64, low, 0x80000000000007ffULL);
    tcg_gen_brcondi_i64(TCG_COND_NE, tmp64, 0x8000000000000000ULL, l_slow);

    tcg_gen_shri_i64(res, low, 11);
    tcg_gen_andi_i64(res, res, 0xfffffffffffffULL);
    tcg_gen_addi_i32(tmp, tmp, 1);
    tcg_gen_extu_i32_i64(tmp64, tmp);
    tcg_gen_shli_i64(tmp64, tmp64, 52);
    tcg_gen_or_i64(res, res, tmp64);
    tcg_gen_andi_i32(tmp, high, 0x8000);
    tcg_gen_extu_i32_i64(tmp64, tmp);
    tcg_gen_shli_i64(tmp64, tmp64, 48);
    tcg_gen_or_i64(res, res, tmp64);
    tcg_gen_br(l_store);

    gen_set_label(l_zero_or_slow);
    /* Signed zero: exp == 0 && low == 0 */
    tcg_gen_brcondi_i32(TCG_COND_NE, exp, 0, l_slow);
    tcg_gen_brcondi_i64(TCG_COND_NE, low, 0, l_slow);
    tcg_gen_extu_i32_i64(res, high);
    tcg_gen_shli_i64(res, res, 48);

    gen_set_label(l_store);
    tcg_gen_qemu_st_i64(res, s->A0, s->mem_index, MO_LEUQ);
    if (do_pop) {
        gen_fpop();
    }
    gen_fpu_clear_c1();
    tcg_gen_br(l_done);

    gen_set_label(l_slow);
    gen_helper_fstl_mem(tcg_env, s->A0, tcg_constant_i32(do_pop));

    gen_set_label(l_done);
}

static void gen_fld_STN(int st_index)
{
    TCGLabel *l_slow = gen_new_label();
    TCGLabel *l_done = gen_new_label();
    TCGv_i32 stt = tcg_temp_new_i32();
    TCGv_i32 src_idx = tcg_temp_new_i32();
    TCGv_i32 new_stt = tcg_temp_new_i32();
    TCGv_i32 tag = tcg_temp_new_i32();
    TCGv_i32 high = tcg_temp_new_i32();
    TCGv_i64 low = tcg_temp_new_i64();
    TCGv_ptr dst_ptr = tcg_temp_new_ptr();
    TCGv_ptr src_ptr = tcg_temp_new_ptr();
    TCGv_ptr dst_tag_ptr = tcg_temp_new_ptr();

    st_index &= 7;
    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    if (st_index != 0) {
        tcg_gen_addi_i32(src_idx, stt, st_index);
        tcg_gen_andi_i32(src_idx, src_idx, 7);
    } else {
        tcg_gen_mov_i32(src_idx, stt);
    }
    gen_fptag_ld(tag, src_idx);
    tcg_gen_brcondi_i32(TCG_COND_NE, tag, 0, l_slow);

    tcg_gen_subi_i32(new_stt, stt, 1);
    tcg_gen_andi_i32(new_stt, new_stt, 7);
    tcg_gen_ext_i32_ptr(dst_tag_ptr, new_stt);
    tcg_gen_add_ptr(dst_tag_ptr, tcg_env, dst_tag_ptr);
    tcg_gen_ld8u_i32(tag, dst_tag_ptr, offsetof(CPUX86State, fptags));
    tcg_gen_brcondi_i32(TCG_COND_EQ, tag, 0, l_slow);

    gen_fpreg_ptr(src_ptr, src_idx);
    gen_fpreg_ptr(dst_ptr, new_stt);
    tcg_gen_ld_i64(low, src_ptr, offsetof(CPUX86State, fpregs[0].d.low));
    tcg_gen_ld16u_i32(high, src_ptr, offsetof(CPUX86State, fpregs[0].d.high));
    tcg_gen_st_i32(new_stt, tcg_env, offsetof(CPUX86State, fpstt));
    tcg_gen_st_i64(low, dst_ptr, offsetof(CPUX86State, fpregs[0].d.low));
    tcg_gen_st16_i32(high, dst_ptr, offsetof(CPUX86State, fpregs[0].d.high));
    tcg_gen_st8_i32(tcg_constant_i32(0), dst_tag_ptr,
                    offsetof(CPUX86State, fptags));
    gen_fpu_clear_c1();
    tcg_gen_br(l_done);

    gen_set_label(l_slow);
    gen_helper_fld_STN(tcg_env, tcg_constant_i32(st_index));

    gen_set_label(l_done);
}

static void gen_fcmov_ST0_STN(DisasContext *s, int op1, int st_index)
{
    TCGLabel *l_underflow = gen_new_label();
    TCGLabel *l_done = gen_new_label();
    TCGv_i32 stt = tcg_temp_new_i32();
    TCGv_i32 src_idx = tcg_temp_new_i32();
    TCGv_i32 t0 = tcg_temp_new_i32();
    TCGv_i32 t1 = tcg_temp_new_i32();
    CCPrepare cc = { 0 };

    st_index &= 7;
    if (st_index != 0) {
        /* Prepare CC unconditionally before branching so DisasContext cc_op stays linear. */
        cc = gen_prepare_cc(s, op1, NULL);
    }
    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    gen_fptag_ld(t0, stt);
    if (st_index != 0) {
        tcg_gen_addi_i32(src_idx, stt, st_index);
        tcg_gen_andi_i32(src_idx, src_idx, 7);
        gen_fptag_ld(t1, src_idx);
        tcg_gen_or_i32(t0, t0, t1);
    }
    /* FCMOVcc raises #IS if either ST(0) or ST(i) is empty, regardless of condition. */
    tcg_gen_brcondi_i32(TCG_COND_NE, t0, 0, l_underflow);

    if (st_index != 0) {
        TCGv_i32 high = tcg_temp_new_i32();
        TCGv_i64 low = tcg_temp_new_i64();
        TCGv_ptr dst_ptr = tcg_temp_new_ptr();
        TCGv_ptr src_ptr = tcg_temp_new_ptr();

        tcg_gen_brcond_tl(cc.cond, cc.reg, cc.reg2, l_done);
        gen_fpreg_ptr(dst_ptr, stt);
        gen_fpreg_ptr(src_ptr, src_idx);
        tcg_gen_ld_i64(low, src_ptr, offsetof(CPUX86State, fpregs[0].d.low));
        tcg_gen_ld16u_i32(high, src_ptr, offsetof(CPUX86State, fpregs[0].d.high));
        tcg_gen_st_i64(low, dst_ptr, offsetof(CPUX86State, fpregs[0].d.low));
        tcg_gen_st16_i32(high, dst_ptr, offsetof(CPUX86State, fpregs[0].d.high));
    }
    tcg_gen_br(l_done);

    gen_set_label(l_underflow);
    gen_helper_fcmov_underflow(tcg_env);

    gen_set_label(l_done);
}

static void gen_fst_STN_ST0(int st_index, bool do_pop)
{
    TCGLabel *l_slow = gen_new_label();
    TCGLabel *l_done = gen_new_label();
    TCGv_i32 stt = tcg_temp_new_i32();
    TCGv_i32 tag = tcg_temp_new_i32();
    TCGv_i32 dst_idx = tcg_temp_new_i32();
    TCGv_ptr tag_ptr = tcg_temp_new_ptr();

    st_index &= 7;
    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    gen_fptag_ld(tag, stt);
    tcg_gen_brcondi_i32(TCG_COND_NE, tag, 0, l_slow);

    if (st_index != 0) {
        TCGv_i32 high = tcg_temp_new_i32();
        TCGv_i64 low = tcg_temp_new_i64();
        TCGv_ptr src_ptr = tcg_temp_new_ptr();
        TCGv_ptr dst_ptr = tcg_temp_new_ptr();

        tcg_gen_addi_i32(dst_idx, stt, st_index);
        tcg_gen_andi_i32(dst_idx, dst_idx, 7);
        gen_fpreg_ptr(src_ptr, stt);
        gen_fpreg_ptr(dst_ptr, dst_idx);

        tcg_gen_ld_i64(low, src_ptr, offsetof(CPUX86State, fpregs[0].d.low));
        tcg_gen_ld16u_i32(high, src_ptr, offsetof(CPUX86State, fpregs[0].d.high));
        tcg_gen_st_i64(low, dst_ptr, offsetof(CPUX86State, fpregs[0].d.low));
        tcg_gen_st16_i32(high, dst_ptr, offsetof(CPUX86State, fpregs[0].d.high));

        tcg_gen_ext_i32_ptr(tag_ptr, dst_idx);
        tcg_gen_add_ptr(tag_ptr, tcg_env, tag_ptr);
        tcg_gen_st8_i32(tcg_constant_i32(0), tag_ptr,
                        offsetof(CPUX86State, fptags));
    }
    if (do_pop) {
        tcg_gen_ext_i32_ptr(tag_ptr, stt);
        tcg_gen_add_ptr(tag_ptr, tcg_env, tag_ptr);
        tcg_gen_st8_i32(tcg_constant_i32(1), tag_ptr,
                        offsetof(CPUX86State, fptags));
        tcg_gen_addi_i32(stt, stt, 1);
        tcg_gen_andi_i32(stt, stt, 7);
        tcg_gen_st_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    }
    gen_fpu_clear_c1();
    tcg_gen_br(l_done);

    gen_set_label(l_slow);
    if (do_pop) {
        gen_helper_fstp_STN_ST0(tcg_env, tcg_constant_i32(st_index));
    } else {
        gen_helper_fmov_STN_ST0(tcg_env, tcg_constant_i32(st_index));
    }

    gen_set_label(l_done);
}

static void gen_fxchg_ST0_STN(int st_index)
{
    TCGLabel *l_slow = gen_new_label();
    TCGLabel *l_done = gen_new_label();
    TCGv_i32 stt = tcg_temp_new_i32();
    TCGv_i32 oth_idx = tcg_temp_new_i32();
    TCGv_i32 t0 = tcg_temp_new_i32();
    TCGv_i32 t1 = tcg_temp_new_i32();

    st_index &= 7;
    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    gen_fptag_ld(t0, stt);
    if (st_index != 0) {
        tcg_gen_addi_i32(oth_idx, stt, st_index);
        tcg_gen_andi_i32(oth_idx, oth_idx, 7);
        gen_fptag_ld(t1, oth_idx);
        tcg_gen_or_i32(t0, t0, t1);
    }
    tcg_gen_brcondi_i32(TCG_COND_NE, t0, 0, l_slow);

    if (st_index != 0) {
        TCGv_i32 h0 = tcg_temp_new_i32();
        TCGv_i32 h1 = tcg_temp_new_i32();
        TCGv_i64 l0 = tcg_temp_new_i64();
        TCGv_i64 l1 = tcg_temp_new_i64();
        TCGv_ptr p0 = tcg_temp_new_ptr();
        TCGv_ptr p1 = tcg_temp_new_ptr();

        gen_fpreg_ptr(p0, stt);
        gen_fpreg_ptr(p1, oth_idx);

        tcg_gen_ld_i64(l0, p0, offsetof(CPUX86State, fpregs[0].d.low));
        tcg_gen_ld16u_i32(h0, p0, offsetof(CPUX86State, fpregs[0].d.high));
        tcg_gen_ld_i64(l1, p1, offsetof(CPUX86State, fpregs[0].d.low));
        tcg_gen_ld16u_i32(h1, p1, offsetof(CPUX86State, fpregs[0].d.high));

        tcg_gen_st_i64(l1, p0, offsetof(CPUX86State, fpregs[0].d.low));
        tcg_gen_st16_i32(h1, p0, offsetof(CPUX86State, fpregs[0].d.high));
        tcg_gen_st_i64(l0, p1, offsetof(CPUX86State, fpregs[0].d.low));
        tcg_gen_st16_i32(h0, p1, offsetof(CPUX86State, fpregs[0].d.high));
    }

    /* C1 is unconditionally cleared to 0 */
    gen_fpu_clear_c1();
    tcg_gen_br(l_done);

    gen_set_label(l_slow);
    gen_helper_fxchg_ST0_STN(tcg_env, tcg_constant_i32(st_index));

    gen_set_label(l_done);
}

static void gen_fchs_ST0(void)
{
    TCGLabel *l_slow = gen_new_label();
    TCGLabel *l_done = gen_new_label();
    TCGv_i32 stt = tcg_temp_new_i32();
    TCGv_i32 tag = tcg_temp_new_i32();
    TCGv_i32 high = tcg_temp_new_i32();
    TCGv_ptr ptr = tcg_temp_new_ptr();

    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    gen_fptag_ld(tag, stt);
    tcg_gen_brcondi_i32(TCG_COND_NE, tag, 0, l_slow);

    gen_fpreg_ptr(ptr, stt);
    tcg_gen_ld16u_i32(high, ptr, offsetof(CPUX86State, fpregs[0].d.high));
    tcg_gen_xori_i32(high, high, 0x8000);
    tcg_gen_st16_i32(high, ptr, offsetof(CPUX86State, fpregs[0].d.high));
    gen_fpu_clear_c1();
    tcg_gen_br(l_done);

    gen_set_label(l_slow);
    gen_helper_fchs_ST0(tcg_env);

    gen_set_label(l_done);
}

static void gen_fabs_ST0(void)
{
    TCGLabel *l_slow = gen_new_label();
    TCGLabel *l_done = gen_new_label();
    TCGv_i32 stt = tcg_temp_new_i32();
    TCGv_i32 tag = tcg_temp_new_i32();
    TCGv_i32 high = tcg_temp_new_i32();
    TCGv_ptr ptr = tcg_temp_new_ptr();

    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    gen_fptag_ld(tag, stt);
    tcg_gen_brcondi_i32(TCG_COND_NE, tag, 0, l_slow);

    gen_fpreg_ptr(ptr, stt);
    tcg_gen_ld16u_i32(high, ptr, offsetof(CPUX86State, fpregs[0].d.high));
    tcg_gen_andi_i32(high, high, 0x7fff);
    tcg_gen_st16_i32(high, ptr, offsetof(CPUX86State, fpregs[0].d.high));
    gen_fpu_clear_c1();
    tcg_gen_br(l_done);

    gen_set_label(l_slow);
    gen_helper_fabs_ST0(tcg_env);

    gen_set_label(l_done);
}

static void gen_fld_const_ST0(uint64_t low, uint16_t high)
{
    TCGLabel *l_overflow = gen_new_label();
    TCGLabel *l_done = gen_new_label();
    TCGv_i32 stt = tcg_temp_new_i32();
    TCGv_i32 tag = tcg_temp_new_i32();
    TCGv_ptr ptr = tcg_temp_new_ptr();
    TCGv_ptr tag_ptr = tcg_temp_new_ptr();

    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    tcg_gen_subi_i32(stt, stt, 1);
    tcg_gen_andi_i32(stt, stt, 7);
    tcg_gen_ext_i32_ptr(tag_ptr, stt);
    tcg_gen_add_ptr(tag_ptr, tcg_env, tag_ptr);
    tcg_gen_ld8u_i32(tag, tag_ptr, offsetof(CPUX86State, fptags));
    tcg_gen_brcondi_i32(TCG_COND_EQ, tag, 0, l_overflow);

    tcg_gen_st_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    gen_fpreg_ptr(ptr, stt);
    tcg_gen_st_i64(tcg_constant_i64(low), ptr,
                   offsetof(CPUX86State, fpregs[0].d.low));
    tcg_gen_st16_i32(tcg_constant_i32(high), ptr,
                     offsetof(CPUX86State, fpregs[0].d.high));
    tcg_gen_st8_i32(tcg_constant_i32(0), tag_ptr,
                    offsetof(CPUX86State, fptags));
    gen_fpu_clear_c1();
    tcg_gen_br(l_done);

    gen_set_label(l_overflow);
    gen_helper_fpush_overflow(tcg_env);

    gen_set_label(l_done);
}

static void gen_helper_fp_arith_ST0_FT0(int op)
{
    switch (op) {
    case 0:
        gen_helper_fadd_ST0_FT0(tcg_env);
        break;
    case 1:
        gen_helper_fmul_ST0_FT0(tcg_env);
        break;
    case 2:
        gen_helper_fcom_ST0_FT0(tcg_env);
        break;
    case 3:
        gen_helper_fcomp_ST0_FT0(tcg_env);
        break;
    case 4:
        gen_helper_fsub_ST0_FT0(tcg_env);
        break;
    case 5:
        gen_helper_fsubr_ST0_FT0(tcg_env);
        break;
    case 6:
        gen_helper_fdiv_ST0_FT0(tcg_env);
        break;
    case 7:
        gen_helper_fdivr_ST0_FT0(tcg_env);
        break;
    }
}

/*
 * XP fork: inline TCG fnstsw fast path.
 * When env->hx87_sw_dirty == 1, the host x87 unit is owned by this vCPU with
 * all exceptions masked ((env->fpuc & 0x3f) == 0x3f), so host fnstsw bits 0..5
 * can be ORed directly into env->fpus inline without calling helper_fnstsw()
 * and without disarming hx87_sw_dirty.
 */
static void gen_fnstsw(TCGv_i32 res)
{
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER)
    TCGLabel *l_merge_done = gen_new_label();
    TCGv_i32 dirty = tcg_temp_new_i32();
    TCGv_i32 fpus = tcg_temp_new_i32();
    TCGv_i32 stt = tcg_temp_new_i32();

    tcg_gen_ld16u_i32(fpus, tcg_env, offsetof(CPUX86State, fpus));
    tcg_gen_ld8u_i32(dirty, tcg_env, offsetof(CPUX86State, hx87_sw_dirty));
    tcg_gen_brcondi_i32(TCG_COND_EQ, dirty, 0, l_merge_done);
    {
        TCGv_i32 hsw = tcg_temp_new_i32();
        tcg_gen_x86_fnstsw_i32(hsw);
        tcg_gen_andi_i32(hsw, hsw, 0x3f);
        tcg_gen_or_i32(fpus, fpus, hsw);
        tcg_gen_st16_i32(fpus, tcg_env, offsetof(CPUX86State, fpus));
    }
    gen_set_label(l_merge_done);

    tcg_gen_andi_i32(fpus, fpus, ~0x3800);
    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    tcg_gen_andi_i32(stt, stt, 7);
    tcg_gen_shli_i32(stt, stt, 11);
    tcg_gen_or_i32(res, fpus, stt);
#else
    TCGLabel *l_slow = gen_new_label();
    TCGLabel *l_done = gen_new_label();
    TCGv_i32 dirty = tcg_temp_new_i32();
    TCGv_i32 fpus = tcg_temp_new_i32();
    TCGv_i32 stt = tcg_temp_new_i32();

    tcg_gen_ld8u_i32(dirty, tcg_env, offsetof(CPUX86State, hx87_sw_dirty));
    tcg_gen_brcondi_i32(TCG_COND_NE, dirty, 0, l_slow);

    tcg_gen_ld16u_i32(fpus, tcg_env, offsetof(CPUX86State, fpus));
    tcg_gen_andi_i32(fpus, fpus, ~0x3800);
    tcg_gen_ld_i32(stt, tcg_env, offsetof(CPUX86State, fpstt));
    tcg_gen_andi_i32(stt, stt, 7);
    tcg_gen_shli_i32(stt, stt, 11);
    tcg_gen_or_i32(res, fpus, stt);
    tcg_gen_br(l_done);

    gen_set_label(l_slow);
    gen_helper_fnstsw(res, tcg_env);
    gen_set_label(l_done);
#endif
}


/*
 * XP fork: inline TCG fwait fast path.
 * When env->hx87_sw_dirty == 1, all x87 exceptions are guaranteed masked
 * ((env->fpuc & 0x3f) == 0x3f), so merging host SW bits can never set FPUS_SE.
 * Thus fwait only needs to invoke helper_fwait() when FPUS_SE is already set.
 */
static void gen_fwait(void)
{
    TCGLabel *l_done = gen_new_label();
    TCGv_i32 fpus = tcg_temp_new_i32();

    tcg_gen_ld16u_i32(fpus, tcg_env, offsetof(CPUX86State, fpus));
    tcg_gen_andi_i32(fpus, fpus, 0x0080 /* FPUS_SE */);
    tcg_gen_brcondi_i32(TCG_COND_EQ, fpus, 0, l_done);
    gen_helper_fwait(tcg_env);
    gen_set_label(l_done);
}

static void gen_helper_fp_arith_ST0_m32(int op, TCGv_i32 val)
{
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
    if (tcg_x86_hx87_enabled()) {
        switch (op) {
        case 0:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FADDS, val);
            return;
        case 1:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FMULS, val);
            return;
        case 2:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FCOMS, val);
            return;
        case 3:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FCOMPS, val);
            return;
        case 4:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FSUBS, val);
            return;
        case 5:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FSUBRS, val);
            return;
        case 6:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FDIVS, val);
            return;
        case 7:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FDIVRS, val);
            return;
        }
    }
#endif
    switch (op) {
    case 0:
        gen_helper_fadds_ST0(tcg_env, val);
        break;
    case 1:
        gen_helper_fmuls_ST0(tcg_env, val);
        break;
    case 2:
        gen_helper_fcoms_ST0(tcg_env, val);
        break;
    case 3:
        gen_helper_fcomps_ST0(tcg_env, val);
        break;
    case 4:
        gen_helper_fsubs_ST0(tcg_env, val);
        break;
    case 5:
        gen_helper_fsubrs_ST0(tcg_env, val);
        break;
    case 6:
        gen_helper_fdivs_ST0(tcg_env, val);
        break;
    case 7:
        gen_helper_fdivrs_ST0(tcg_env, val);
        break;
    }
}

static void gen_helper_fp_arith_ST0_i32(int op, TCGv_i32 val)
{
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
    if (tcg_x86_hx87_enabled()) {
        switch (op) {
        case 0:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FIADDL, val);
            return;
        case 1:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FIMULL, val);
            return;
        case 2:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FICOML, val);
            return;
        case 3:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FICOMPL, val);
            return;
        case 4:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FISUBL, val);
            return;
        case 5:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FISUBRL, val);
            return;
        case 6:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FIDIVL, val);
            return;
        case 7:
            tcg_gen_x86_hx87_m32(TCG_X86_HX87_FIDIVRL, val);
            return;
        }
    }
#endif
    gen_fildl_FT0(val);
    gen_helper_fp_arith_ST0_FT0(op);
}

static void gen_helper_fp_arith_ST0_m64(int op, TCGv_i64 val)
{
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
    if (tcg_x86_hx87_enabled()) {
        switch (op) {
        case 0:
            tcg_gen_x86_hx87_m64(TCG_X86_HX87_FADDL, val);
            return;
        case 1:
            tcg_gen_x86_hx87_m64(TCG_X86_HX87_FMULL, val);
            return;
        case 2:
            tcg_gen_x86_hx87_m64(TCG_X86_HX87_FCOML, val);
            return;
        case 3:
            tcg_gen_x86_hx87_m64(TCG_X86_HX87_FCOMPL, val);
            return;
        case 4:
            tcg_gen_x86_hx87_m64(TCG_X86_HX87_FSUBL, val);
            return;
        case 5:
            tcg_gen_x86_hx87_m64(TCG_X86_HX87_FSUBRL, val);
            return;
        case 6:
            tcg_gen_x86_hx87_m64(TCG_X86_HX87_FDIVL, val);
            return;
        case 7:
            tcg_gen_x86_hx87_m64(TCG_X86_HX87_FDIVRL, val);
            return;
        }
    }
#endif
    switch (op) {
    case 0:
        gen_helper_faddl_ST0(tcg_env, val);
        break;
    case 1:
        gen_helper_fmull_ST0(tcg_env, val);
        break;
    case 2:
        gen_helper_fcoml_ST0(tcg_env, val);
        break;
    case 3:
        gen_helper_fcompl_ST0(tcg_env, val);
        break;
    case 4:
        gen_helper_fsubl_ST0(tcg_env, val);
        break;
    case 5:
        gen_helper_fsubrl_ST0(tcg_env, val);
        break;
    case 6:
        gen_helper_fdivl_ST0(tcg_env, val);
        break;
    case 7:
        gen_helper_fdivrl_ST0(tcg_env, val);
        break;
    }
}

static void gen_helper_fp_arith_ST0_STN(int op, int opreg)
{
    TCGv_i32 tmp;
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
    if (tcg_x86_hx87_enabled()) {
        switch (op) {
        case 0:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FADD_ST0_STN, opreg);
            return;
        case 1:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FMUL_ST0_STN, opreg);
            return;
        case 2:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FCOM_ST0_STN, opreg);
            return;
        case 3:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FCOMP_ST0_STN, opreg);
            return;
        case 4:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FSUB_ST0_STN, opreg);
            return;
        case 5:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FSUBR_ST0_STN, opreg);
            return;
        case 6:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FDIV_ST0_STN, opreg);
            return;
        case 7:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FDIVR_ST0_STN, opreg);
            return;
        }
    }
#endif
    tmp = tcg_constant_i32(opreg);

    switch (op) {
    case 0:
        gen_helper_fadd_ST0_STN(tcg_env, tmp);
        break;
    case 1:
        gen_helper_fmul_ST0_STN(tcg_env, tmp);
        break;
    case 2:
        gen_helper_fcom_ST0_STN(tcg_env, tmp);
        break;
    case 3:
        gen_helper_fcomp_ST0_STN(tcg_env, tmp);
        break;
    case 4:
        gen_helper_fsub_ST0_STN(tcg_env, tmp);
        break;
    case 5:
        gen_helper_fsubr_ST0_STN(tcg_env, tmp);
        break;
    case 6:
        gen_helper_fdiv_ST0_STN(tcg_env, tmp);
        break;
    case 7:
        gen_helper_fdivr_ST0_STN(tcg_env, tmp);
        break;
    }
}

/* NOTE the exception in "r" op ordering */
static void gen_helper_fp_arith_STN_ST0(int op, int opreg)
{
    TCGv_i32 tmp;
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
    if (tcg_x86_hx87_enabled()) {
        switch (op) {
        case 0:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FADD_STN_ST0, opreg);
            return;
        case 1:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FMUL_STN_ST0, opreg);
            return;
        case 4:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FSUBR_STN_ST0, opreg);
            return;
        case 5:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FSUB_STN_ST0, opreg);
            return;
        case 6:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FDIVR_STN_ST0, opreg);
            return;
        case 7:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FDIV_STN_ST0, opreg);
            return;
        }
    }
#endif
    tmp = tcg_constant_i32(opreg);

    switch (op) {
    case 0:
        gen_helper_fadd_STN_ST0(tcg_env, tmp);
        break;
    case 1:
        gen_helper_fmul_STN_ST0(tcg_env, tmp);
        break;
    case 4:
        gen_helper_fsubr_STN_ST0(tcg_env, tmp);
        break;
    case 5:
        gen_helper_fsub_STN_ST0(tcg_env, tmp);
        break;
    case 6:
        gen_helper_fdivr_STN_ST0(tcg_env, tmp);
        break;
    case 7:
        gen_helper_fdiv_STN_ST0(tcg_env, tmp);
        break;
    }
}

/* NOTE the exception in "r" op ordering (popping variants) */
static void gen_helper_fp_arith_STN_ST0_pop(int op, int opreg)
{
    TCGv_i32 tmp;
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
    if (tcg_x86_hx87_enabled()) {
        switch (op) {
        case 0:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FADDP_STN_ST0, opreg);
            return;
        case 1:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FMULP_STN_ST0, opreg);
            return;
        case 4:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FSUBRP_STN_ST0, opreg);
            return;
        case 5:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FSUBP_STN_ST0, opreg);
            return;
        case 6:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FDIVRP_STN_ST0, opreg);
            return;
        case 7:
            tcg_gen_x86_hx87_reg(TCG_X86_HX87_FDIVP_STN_ST0, opreg);
            return;
        }
    }
#endif
    tmp = tcg_constant_i32(opreg);

    switch (op) {
    case 0:
        gen_helper_faddp_STN_ST0(tcg_env, tmp);
        break;
    case 1:
        gen_helper_fmulp_STN_ST0(tcg_env, tmp);
        break;
    case 4:
        gen_helper_fsubrp_STN_ST0(tcg_env, tmp);
        break;
    case 5:
        gen_helper_fsubp_STN_ST0(tcg_env, tmp);
        break;
    case 6:
        gen_helper_fdivrp_STN_ST0(tcg_env, tmp);
        break;
    case 7:
        gen_helper_fdivp_STN_ST0(tcg_env, tmp);
        break;
    }
}

static void gen_exception(DisasContext *s, int trapno)
{
    xmm_cache_flush(s);
    hx87_live_flush(s);
    gen_update_cc_op(s);
    gen_update_eip_cur(s);
    gen_helper_raise_exception(tcg_env, tcg_constant_i32(trapno));
    s->base.is_jmp = DISAS_NORETURN;
}

/* Generate #UD for the current instruction.  The assumption here is that
   the instruction is known, but it isn't allowed in the current cpu mode.  */
static void gen_illegal_opcode(DisasContext *s)
{
    gen_exception(s, EXCP06_ILLOP);
}

/* Generate #GP for the current instruction. */
static void gen_exception_gpf(DisasContext *s)
{
    gen_exception(s, EXCP0D_GPF);
}

/* Check for cpl == 0; if not, raise #GP and return false. */
static bool check_cpl0(DisasContext *s)
{
    if (CPL(s) == 0) {
        return true;
    }
    gen_exception_gpf(s);
    return false;
}

/* XXX: add faster immediate case */
static TCGv gen_shiftd_rm_T1(DisasContext *s, MemOp ot,
                             bool is_right, TCGv count)
{
    target_ulong mask = (ot == MO_64 ? 63 : 31);
    TCGv cc_src = tcg_temp_new();
    TCGv tmp = tcg_temp_new();
    TCGv hishift;

    switch (ot) {
    case MO_16:
        /* Note: we implement the Intel behaviour for shift count > 16.
           This means "shrdw C, B, A" shifts A:B:A >> C.  Build the B:A
           portion by constructing it as a 32-bit value.  */
        if (is_right) {
            tcg_gen_deposit_tl(tmp, s->T0, s->T1, 16, 16);
            tcg_gen_mov_tl(s->T1, s->T0);
            tcg_gen_mov_tl(s->T0, tmp);
        } else {
            tcg_gen_deposit_tl(s->T1, s->T0, s->T1, 16, 16);
        }
        /*
         * If TARGET_X86_64 defined then fall through into MO_32 case,
         * otherwise fall through default case.
         */
    case MO_32:
#ifdef TARGET_X86_64
        /* Concatenate the two 32-bit values and use a 64-bit shift.  */
        tcg_gen_subi_tl(tmp, count, 1);
        if (is_right) {
            tcg_gen_concat_tl_i64(s->T0, s->T0, s->T1);
            tcg_gen_shr_i64(cc_src, s->T0, tmp);
            tcg_gen_shr_i64(s->T0, s->T0, count);
        } else {
            tcg_gen_concat_tl_i64(s->T0, s->T1, s->T0);
            tcg_gen_shl_i64(cc_src, s->T0, tmp);
            tcg_gen_shl_i64(s->T0, s->T0, count);
            tcg_gen_shri_i64(cc_src, cc_src, 32);
            tcg_gen_shri_i64(s->T0, s->T0, 32);
        }
        break;
    case MO_64:
#endif
        hishift = tcg_temp_new();
        tcg_gen_subi_tl(tmp, count, 1);
        if (is_right) {
            tcg_gen_shr_tl(cc_src, s->T0, tmp);

            /* mask + 1 - count = mask - tmp = mask ^ tmp */
            tcg_gen_xori_tl(hishift, tmp, mask);
            tcg_gen_shr_tl(s->T0, s->T0, count);
            tcg_gen_shl_tl(s->T1, s->T1, hishift);
        } else {
            tcg_gen_shl_tl(cc_src, s->T0, tmp);

            /* mask + 1 - count = mask - tmp = mask ^ tmp */
            tcg_gen_xori_tl(hishift, tmp, mask);
            tcg_gen_shl_tl(s->T0, s->T0, count);
            tcg_gen_shr_tl(s->T1, s->T1, hishift);

            if (ot == MO_16) {
                /* Only needed if count > 16, for Intel behaviour.  */
                tcg_gen_shri_tl(tmp, s->T1, 1);
                tcg_gen_or_tl(cc_src, cc_src, tmp);
            }
        }
        tcg_gen_movcond_tl(TCG_COND_EQ, s->T1,
                           count, tcg_constant_tl(0),
                           tcg_constant_tl(0), s->T1);
        tcg_gen_or_tl(s->T0, s->T0, s->T1);
        break;

    default:
	g_assert_not_reached();
    }

    return cc_src;
}

/* Compute the address, with a minimum number of TCG ops.  */
static TCGv gen_lea_modrm_1(DisasContext *s, AddressParts a, bool is_vsib)
{
    TCGv ea = (a.base >= 0 ? cpu_regs[a.base] : NULL);

    if (a.index >= 0 && !is_vsib) {
        TCGv index = cpu_regs[a.index];

        if (ea) {
            tcg_gen_lea_tl(s->A0, ea, index, a.scale, a.disp);
            return s->A0;
        }
        if (a.scale == 0) {
            ea = index;
        } else {
            tcg_gen_shli_tl(s->A0, index, a.scale);
            ea = s->A0;
        }
    } else if (!ea) {
        if (tb_cflags(s->base.tb) & CF_PCREL && a.base == -2) {
            /* With cpu_eip ~= pc_save, the expression is pc-relative. */
            tcg_gen_addi_tl(s->A0, cpu_eip, a.disp - s->pc_save);
        } else {
            tcg_gen_movi_tl(s->A0, a.disp);
        }
        return s->A0;
    }

    if (a.disp != 0) {
        tcg_gen_addi_tl(s->A0, ea, a.disp);
        ea = s->A0;
    }

    return ea;
}

/* Used for BNDCL, BNDCU, BNDCN.  */
static void gen_bndck(DisasContext *s, X86DecodedInsn *decode,
                      TCGCond cond, TCGv_i64 bndv)
{
    TCGv ea = gen_lea_modrm_1(s, decode->mem, false);
    TCGv_i32 t32 = tcg_temp_new_i32();
    TCGv_i64 t64 = tcg_temp_new_i64();

    tcg_gen_extu_tl_i64(t64, ea);
    if (!CODE64(s)) {
        tcg_gen_ext32u_i64(t64, t64);
    }
    tcg_gen_setcond_i64(cond, t64, t64, bndv);
    tcg_gen_extrl_i64_i32(t32, t64);
    gen_helper_bndck(tcg_env, t32);
}

/* generate modrm load of memory or register. */
static void gen_ld_modrm(DisasContext *s, X86DecodedInsn *decode, MemOp ot)
{
    int modrm = s->modrm;
    int mod, rm;

    mod = (modrm >> 6) & 3;
    rm = (modrm & 7) | REX_B(s);
    if (mod == 3) {
        gen_op_mov_v_reg(s, ot, s->T0, rm);
    } else {
        gen_lea_modrm(s, decode);
        gen_op_ld_v(s, ot, s->T0, s->A0);
    }
}

/* generate modrm store of memory or register. */
static void gen_st_modrm(DisasContext *s, X86DecodedInsn *decode, MemOp ot)
{
    int modrm = s->modrm;
    int mod, rm;

    mod = (modrm >> 6) & 3;
    rm = (modrm & 7) | REX_B(s);
    if (mod == 3) {
        gen_op_mov_reg_v(s, ot, rm, s->T0);
    } else {
        gen_lea_modrm(s, decode);
        gen_op_st_v(s, ot, s->T0, s->A0);
    }
}

static void gen_conditional_jump_labels(DisasContext *s, target_long diff,
                                        TCGLabel *not_taken, TCGLabel *taken)
{
    if (not_taken) {
        gen_set_label(not_taken);
    }
    gen_jmp_rel_csize(s, 0, 1);

    gen_set_label(taken);
    gen_jmp_rel(s, s->dflag, diff, 0);
}

static void gen_cmovcc(DisasContext *s, int b, TCGv dest, TCGv src)
{
    CCPrepare cc = gen_prepare_cc(s, b, NULL);

    tcg_gen_movcond_tl(cc.cond, dest, cc.reg, cc.reg2, src, dest);
}

static void gen_op_movl_seg_real(DisasContext *s, X86Seg seg_reg, TCGv seg)
{
    TCGv selector = tcg_temp_new();
    tcg_gen_ext16u_tl(selector, seg);
    tcg_gen_st32_tl(selector, tcg_env,
                    offsetof(CPUX86State,segs[seg_reg].selector));
    tcg_gen_shli_tl(cpu_seg_base[seg_reg], selector, 4);
}

/* move SRC to seg_reg and compute if the CPU state may change. Never
   call this function with seg_reg == R_CS */
static void gen_movl_seg(DisasContext *s, X86Seg seg_reg, TCGv src, bool inhibit_irq)
{
    if (PE(s) && !VM86(s)) {
        TCGv_i32 sel = tcg_temp_new_i32();

        tcg_gen_trunc_tl_i32(sel, src);
        gen_helper_load_seg(tcg_env, tcg_constant_i32(seg_reg), sel);

        /*
         * For moves to SS, the SS32 flag may change. For CODE32 only, changes
         * to SS, DS and ES may change the ADDSEG flags.
         */
        if (seg_reg < R_FS) {
            s->base.is_jmp = DISAS_EOB_NEXT_FAST;
        }
    } else {
        gen_op_movl_seg_real(s, seg_reg, src);
    }

    /*
     * For MOV or POP to SS (but not LSS) translation must always
     * stop as a special handling must be done to disable hardware
     * interrupts for the next instruction.
     *
     * This is the last instruction, so it's okay to overwrite
     * HF_TF_MASK; the next TB will start with the flag set.
     *
     * DISAS_EOB_INHIBIT_IRQ is a superset of DISAS_EOB_NEXT which
     * might have been set above.
     */
    if (inhibit_irq) {
        s->base.is_jmp = DISAS_EOB_INHIBIT_IRQ;
        s->flags &= ~HF_TF_MASK;
    }
}

static void gen_far_call(DisasContext *s)
{
    TCGv_i32 new_cs = tcg_temp_new_i32();
    tcg_gen_trunc_tl_i32(new_cs, s->T1);
    if (PE(s) && !VM86(s)) {
        gen_helper_lcall_protected(tcg_env, new_cs, s->T0,
                                   tcg_constant_i32(s->dflag - 1),
                                   eip_next_tl(s));
    } else {
        TCGv_i32 new_eip = tcg_temp_new_i32();
        tcg_gen_trunc_tl_i32(new_eip, s->T0);
        gen_helper_lcall_real(tcg_env, new_cs, new_eip,
                              tcg_constant_i32(s->dflag - 1),
                              eip_next_i32(s));
    }
    s->base.is_jmp = DISAS_JUMP;
}

static void gen_far_jmp(DisasContext *s)
{
    if (PE(s) && !VM86(s)) {
        TCGv_i32 new_cs = tcg_temp_new_i32();
        tcg_gen_trunc_tl_i32(new_cs, s->T1);
        gen_helper_ljmp_protected(tcg_env, new_cs, s->T0,
                                  eip_next_tl(s));
    } else {
        gen_op_movl_seg_real(s, R_CS, s->T1);
        gen_op_jmp_v(s, s->T0);
    }
    s->base.is_jmp = DISAS_JUMP;
}

static void gen_svm_check_intercept(DisasContext *s, uint32_t type)
{
    /* no SVM activated; fast case */
    if (likely(!GUEST(s))) {
        return;
    }
    gen_helper_svm_check_intercept(tcg_env, tcg_constant_i32(type));
}

static inline void gen_stack_update(DisasContext *s, int addend)
{
    gen_op_add_reg_im(s, mo_stacksize(s), R_ESP, addend);
}

static void gen_lea_ss_ofs(DisasContext *s, TCGv dest, TCGv src, target_ulong offset)
{
    if (offset) {
        tcg_gen_addi_tl(dest, src, offset);
        src = dest;
    }
    gen_lea_v_seg_dest(s, mo_stacksize(s), dest, src, R_SS, -1);
}

/* Generate a push. It depends on ss32, addseg and dflag.  */
static void gen_push_v(DisasContext *s, TCGv val)
{
    MemOp d_ot = mo_pushpop(s, s->dflag);
    MemOp a_ot = mo_stacksize(s);
    int size = 1 << d_ot;
    TCGv new_esp = tcg_temp_new();

    tcg_gen_subi_tl(new_esp, cpu_regs[R_ESP], size);

    /* Now reduce the value to the address size and apply SS base.  */
    gen_lea_ss_ofs(s, s->A0, new_esp, 0);
    gen_op_st_v(s, d_ot, val, s->A0);
    gen_op_mov_reg_v(s, a_ot, R_ESP, new_esp);
}

/* two step pop is necessary for precise exceptions */
static MemOp gen_pop_T0(DisasContext *s)
{
    MemOp d_ot = mo_pushpop(s, s->dflag);

    gen_lea_ss_ofs(s, s->T0, cpu_regs[R_ESP], 0);
    gen_op_ld_v(s, d_ot, s->T0, s->T0);

    return d_ot;
}

static inline void gen_pop_update(DisasContext *s, MemOp ot)
{
    gen_stack_update(s, 1 << ot);
}

static void gen_pusha(DisasContext *s)
{
    MemOp d_ot = s->dflag;
    int size = 1 << d_ot;
    int i;

    for (i = 0; i < 8; i++) {
        gen_lea_ss_ofs(s, s->A0, cpu_regs[R_ESP], (i - 8) * size);
        gen_op_st_v(s, d_ot, cpu_regs[7 - i], s->A0);
    }

    gen_stack_update(s, -8 * size);
}

static void gen_popa(DisasContext *s)
{
    MemOp d_ot = s->dflag;
    int size = 1 << d_ot;
    int i;

    for (i = 0; i < 8; i++) {
        /* ESP is not reloaded */
        if (7 - i == R_ESP) {
            continue;
        }
        gen_lea_ss_ofs(s, s->A0, cpu_regs[R_ESP], i * size);
        gen_op_ld_v(s, d_ot, s->T0, s->A0);
        gen_op_mov_reg_v(s, d_ot, 7 - i, s->T0);
    }

    gen_stack_update(s, 8 * size);
}

static void gen_enter(DisasContext *s, int esp_addend, int level)
{
    MemOp d_ot = mo_pushpop(s, s->dflag);
    MemOp a_ot = mo_stacksize(s);
    int size = 1 << d_ot;

    /* Push BP; compute FrameTemp into T1.  */
    tcg_gen_subi_tl(s->T1, cpu_regs[R_ESP], size);
    gen_lea_ss_ofs(s, s->A0, s->T1, 0);
    gen_op_st_v(s, d_ot, cpu_regs[R_EBP], s->A0);

    level &= 31;
    if (level != 0) {
        int i;
        if (level > 1) {
            TCGv fp = tcg_temp_new();

            /* Copy level-1 pointers from the previous frame.  */
            for (i = 1; i < level; ++i) {
                gen_lea_ss_ofs(s, s->A0, cpu_regs[R_EBP], -size * i);
                gen_op_ld_v(s, d_ot, fp, s->A0);

                gen_lea_ss_ofs(s, s->A0, s->T1, -size * i);
                gen_op_st_v(s, d_ot, fp, s->A0);
            }
        }

        /* Push the current FrameTemp as the last level.  */
        gen_lea_ss_ofs(s, s->A0, s->T1, -size * level);
        gen_op_st_v(s, d_ot, s->T1, s->A0);
    }

    /* Copy the FrameTemp value to EBP.  */
    gen_op_mov_reg_v(s, d_ot, R_EBP, s->T1);

    /* Compute the final value of ESP.  */
    tcg_gen_subi_tl(s->T1, s->T1, esp_addend + size * level);
    gen_op_mov_reg_v(s, a_ot, R_ESP, s->T1);
}

/* an interrupt is different from an exception because of the
   privilege checks */
static void gen_interrupt(DisasContext *s, uint8_t intno)
{
    gen_update_cc_op(s);
    gen_update_eip_cur(s);
    gen_helper_raise_interrupt(tcg_env, tcg_constant_i32(intno),
                               cur_insn_len_i32(s));
    s->base.is_jmp = DISAS_NORETURN;
}

/* Clear BND registers during legacy branches.  */
static void gen_bnd_jmp(DisasContext *s)
{
    /* Clear the registers only if BND prefix is missing, MPX is enabled,
       and if the BNDREGs are known to be in use (non-zero) already.
       The helper itself will check BNDPRESERVE at runtime.  */
    if ((s->prefix & PREFIX_REPNZ) == 0
        && (s->flags & HF_MPX_EN_MASK) != 0
        && (s->flags & HF_MPX_IU_MASK) != 0) {
        gen_helper_bnd_jmp(tcg_env);
    }
}

/*
 * Generate an end of block, including common tasks such as generating
 * single step traps, resetting the RF flag, and handling the interrupt
 * shadow.
 */
static void
gen_eob(DisasContext *s, int mode)
{
    bool inhibit_reset;

    gen_update_cc_op(s);

    /* If several instructions disable interrupts, only the first does it.  */
    inhibit_reset = false;
    if (s->flags & HF_INHIBIT_IRQ_MASK) {
        gen_reset_hflag(s, HF_INHIBIT_IRQ_MASK);
        inhibit_reset = true;
    } else if (mode == DISAS_EOB_INHIBIT_IRQ) {
        gen_set_hflag(s, HF_INHIBIT_IRQ_MASK);
    }

    if (s->flags & HF_RF_MASK) {
        gen_reset_eflags(s, RF_MASK);
    }
    if (mode == DISAS_EOB_RECHECK_TF) {
        gen_helper_rechecking_single_step(tcg_env);
        tcg_gen_exit_tb(NULL, 0);
    } else if (s->flags & HF_TF_MASK) {
        gen_helper_single_step(tcg_env);
    } else if ((mode == DISAS_JUMP ||
                mode == DISAS_EOB_INHIBIT_IRQ ||
                mode == DISAS_EOB_NEXT_FAST ||
                mode == DISAS_EOB_ONLY_FAST) &&
               !(tb_cflags(s->base.tb) & CF_NO_GOTO_PTR)) {
#ifndef TARGET_X86_64
        bool check_irq = (inhibit_reset ||
                          mode == DISAS_EOB_NEXT_FAST ||
                          mode == DISAS_EOB_ONLY_FAST);
        TCGLabel *l_exit = NULL;
        TCGv_i32 cs_base32, pc32, hflags, eflags;
        TCGv_i64 pc64, cs_base64;

        QEMU_BUILD_BUG_ON(sizeof(target_ulong) != 4);
        if (check_irq) {
            TCGv_i32 irq = tcg_temp_new_i32();
            l_exit = gen_new_label();
            tcg_gen_ld_i32(irq, tcg_env,
                           (intptr_t)offsetof(X86CPU,
                                              parent_obj.interrupt_request) -
                           (intptr_t)offsetof(X86CPU, env));
            tcg_gen_brcondi_i32(TCG_COND_NE, irq, 0, l_exit);
        }

        cs_base32 = tcg_temp_new_i32();
        pc32 = tcg_temp_new_i32();
        hflags = tcg_temp_new_i32();
        eflags = tcg_temp_new_i32();
        pc64 = tcg_temp_new_i64();
        cs_base64 = tcg_temp_new_i64();

        tcg_gen_ld_i32(cs_base32, tcg_env,
                       offsetof(CPUX86State, segs[R_CS].base));
        tcg_gen_add_i32(pc32, cs_base32, cpu_eip);
        tcg_gen_extu_i32_i64(pc64, pc32);
        tcg_gen_extu_i32_i64(cs_base64, cs_base32);
        tcg_gen_ld_i32(hflags, tcg_env, offsetof(CPUX86State, hflags));
        tcg_gen_ld_i32(eflags, tcg_env, offsetof(CPUX86State, eflags));
        tcg_gen_andi_i32(eflags, eflags,
                         IOPL_MASK | TF_MASK | RF_MASK | VM_MASK | AC_MASK);
        tcg_gen_or_i32(hflags, hflags, eflags);
        tcg_gen_lookup_and_goto_ptr_state(pc64, cs_base64, hflags);

        if (check_irq) {
            gen_set_label(l_exit);
            tcg_gen_exit_tb(NULL, 0);
        }
#else
        if (mode == DISAS_JUMP && !inhibit_reset) {
            tcg_gen_lookup_and_goto_ptr();
        } else {
            tcg_gen_exit_tb(NULL, 0);
        }
#endif
    } else {
        tcg_gen_exit_tb(NULL, 0);
    }
    s->base.is_jmp = DISAS_NORETURN;
}

/* Jump to eip+diff, truncating the result to OT. */
static void gen_jmp_rel(DisasContext *s, MemOp ot, int diff, int tb_num)
{
    bool use_goto_tb = s->jmp_opt;
    target_ulong mask = -1;
    target_ulong new_pc = s->pc + diff;
    target_ulong new_eip = new_pc - s->cs_base;

    assert(!s->cc_op_dirty);

    /* In 64-bit mode, operand size is fixed at 64 bits. */
    if (!CODE64(s)) {
        if (ot == MO_16) {
            mask = 0xffff;
            if (tb_cflags(s->base.tb) & CF_PCREL && CODE32(s)) {
                use_goto_tb = false;
            }
        } else {
            mask = 0xffffffff;
        }
    }
    new_eip &= mask;

    if (tb_cflags(s->base.tb) & CF_PCREL) {
        tcg_gen_addi_tl(cpu_eip, cpu_eip, new_pc - s->pc_save);
        /*
         * If we can prove the branch does not leave the page and we have
         * no extra masking to apply (data16 branch in code32, see above),
         * then we have also proven that the addition does not wrap.
         */
        if (!use_goto_tb || !translator_is_same_page(&s->base, new_pc)) {
            tcg_gen_andi_tl(cpu_eip, cpu_eip, mask);
            use_goto_tb = false;
        }
    } else if (!CODE64(s)) {
        new_pc = (uint32_t)(new_eip + s->cs_base);
    }

#ifndef CONFIG_USER_ONLY
    /*
     * System-mode cpu_exec_loop() refuses to chain goto_tb into any TB that
     * spans two guest pages (tb_page_addr1(tb) != -1), leaving the goto_tb
     * slot permanently unpatched and bouncing out of JIT on every execution.
     * Because advance_pc() stops multi-instruction TBs before a page-crossing
     * instruction, any valid cross-page target starts within the final
     * X86_MAX_INSN_LENGTH bytes of a page. Route those targets through
     * lookup_and_goto_ptr instead: its inline 2-way tb_jmp_cache is flushed
     * across TLB/page invalidations (including INVLPG of page+1) and keeps
     * page-crossing loops inside JIT.
     */
    if (use_goto_tb &&
        !(tb_cflags(s->base.tb) & CF_NO_GOTO_PTR) &&
        (new_pc & ~TARGET_PAGE_MASK) >=
        (target_ulong)(TARGET_PAGE_SIZE - X86_MAX_INSN_LENGTH)) {
        use_goto_tb = false;
    }
#endif

    if (use_goto_tb && translator_use_goto_tb(&s->base, new_pc)) {
        /* jump to same page: we can use a direct jump */
        tcg_gen_goto_tb(tb_num);
        if (!(tb_cflags(s->base.tb) & CF_PCREL)) {
            tcg_gen_movi_tl(cpu_eip, new_eip);
        }
        tcg_gen_exit_tb(s->base.tb, tb_num);
        s->base.is_jmp = DISAS_NORETURN;
    } else {
        if (!(tb_cflags(s->base.tb) & CF_PCREL)) {
            tcg_gen_movi_tl(cpu_eip, new_eip);
        }
        if (s->jmp_opt) {
            gen_eob(s, DISAS_JUMP);   /* jump to another page */
        } else {
            gen_eob(s, DISAS_EOB_ONLY);  /* exit to main loop */
        }
    }
}

/* Jump to eip+diff, truncating to the current code size. */
static void gen_jmp_rel_csize(DisasContext *s, int diff, int tb_num)
{
    /* CODE64 ignores the OT argument, so we need not consider it. */
    gen_jmp_rel(s, CODE32(s) ? MO_32 : MO_16, diff, tb_num);
}

static inline void gen_ldq_env_A0(DisasContext *s, int offset)
{
    TCGv_i64 t = tcg_temp_new_i64();
    gen_check_seg_limit(s, s->a0_seg, s->A0, 8, false);
    gen_check_ac(s, s->A0, 7);
    tcg_gen_qemu_ld_i64(t, s->A0, s->mem_index, MO_LEUQ);
    tcg_gen_st_i64(t, tcg_env, offset);
}

static inline void gen_stq_env_A0(DisasContext *s, int offset)
{
    TCGv_i64 t = tcg_temp_new_i64();
    gen_check_seg_limit(s, s->a0_seg, s->A0, 8, true);
    gen_check_ac(s, s->A0, 7);
    tcg_gen_ld_i64(t, tcg_env, offset);
    tcg_gen_qemu_st_i64(t, s->A0, s->mem_index, MO_LEUQ);
}

/*
 * XP fork: 128-bit XMM loads/stores go straight between guest memory and a
 * host vector register (qemu_ld_vec/qemu_st_vec). The previous i128 path went
 * through an integer register pair and caused a store-forwarding stall when
 * the value was reloaded from env as a vector.
 */
static inline void gen_ldo_env_A0(DisasContext *s, int offset, bool align)
{
    MemOp atom = (s->cpuid_ext_features & CPUID_EXT_AVX
                  ? MO_ATOM_IFALIGN : MO_ATOM_IFALIGN_PAIR);
    MemOp mop = MO_128 | MO_LE | atom | (align ? MO_ALIGN_16 : 0);
    TCGv_vec t;

    gen_check_seg_limit(s, s->a0_seg, s->A0, 16, false);
    t = tcg_temp_new_vec(TCG_TYPE_V128);
    tcg_gen_qemu_ld_v128(t, s->A0, s->mem_index, mop);
    tcg_gen_st_vec(t, tcg_env, offset);
    tcg_temp_free_vec(t);
}

static inline void gen_sto_env_A0(DisasContext *s, int offset, bool align)
{
    MemOp atom = (s->cpuid_ext_features & CPUID_EXT_AVX
                  ? MO_ATOM_IFALIGN : MO_ATOM_IFALIGN_PAIR);
    MemOp mop = MO_128 | MO_LE | atom | (align ? MO_ALIGN_16 : 0);
    TCGv_vec t;

    gen_check_seg_limit(s, s->a0_seg, s->A0, 16, true);
    t = tcg_temp_new_vec(TCG_TYPE_V128);
    tcg_gen_ld_vec(t, tcg_env, offset);
    tcg_gen_qemu_st_v128(t, s->A0, s->mem_index, mop);
    tcg_temp_free_vec(t);
}

static void gen_ldy_env_A0(DisasContext *s, int offset, bool align)
{
    MemOp mop = MO_128 | MO_LE | MO_ATOM_IFALIGN_PAIR;
    int mem_index = s->mem_index;
    TCGv_i128 t0 = tcg_temp_new_i128();
    TCGv_i128 t1 = tcg_temp_new_i128();
    TCGv a0_hi = tcg_temp_new();

    tcg_gen_qemu_ld_i128(t0, s->A0, mem_index, mop | (align ? MO_ALIGN_32 : 0));
    tcg_gen_addi_tl(a0_hi, s->A0, 16);
    tcg_gen_qemu_ld_i128(t1, a0_hi, mem_index, mop);

    tcg_gen_st_i128(t0, tcg_env, offset + offsetof(YMMReg, YMM_X(0)));
    tcg_gen_st_i128(t1, tcg_env, offset + offsetof(YMMReg, YMM_X(1)));
}

static void gen_sty_env_A0(DisasContext *s, int offset, bool align)
{
    MemOp mop = MO_128 | MO_LE | MO_ATOM_IFALIGN_PAIR;
    int mem_index = s->mem_index;
    TCGv_i128 t = tcg_temp_new_i128();
    TCGv a0_hi = tcg_temp_new();

    tcg_gen_ld_i128(t, tcg_env, offset + offsetof(YMMReg, YMM_X(0)));
    tcg_gen_qemu_st_i128(t, s->A0, mem_index, mop | (align ? MO_ALIGN_32 : 0));
    tcg_gen_addi_tl(a0_hi, s->A0, 16);
    tcg_gen_ld_i128(t, tcg_env, offset + offsetof(YMMReg, YMM_X(1)));
    tcg_gen_qemu_st_i128(t, a0_hi, mem_index, mop);
}

#include "emit.c.inc"

/*
 * Return true iff a decoded x87 (0xD8..0xDF) instruction is a valid *waiting*
 * x87 instruction that must check for pending unmasked #MF (FPUS_SE) before
 * executing (Intel SDM Vol. 1 Section 8.6.1).
 *
 * Non-waiting control ops (FNSTENV, FNSTCW, FNSAVE, FNSTSW, FLDENV, FRSTOR,
 * FNCLEX, FNINIT, FENI/FDISI/FSETPM) and illegal encodings return false so #UD
 * retains priority over #MF and non-waiting ops never fault #MF. FLDCW (0x0d)
 * IS a waiting op (verified on Intel/AMD silicon via KVM): it faults #MF if ES
 * is already set prior to execution, while unmasking a flag when ES==0 leaves
 * #MF pending for the next waiting op. FNOP (mod == 3, op == 0x0a, rm == 0) is
 * excluded here because its case emits translator_io_start() + gen_fwait().
 */
static bool x87_is_waiting_op(DisasContext *s, int mod, int op, int rm)
{
    if (mod != 3) {
        switch (op) {
        case 0x00 ... 0x08:
        case 0x0a ... 0x0b:
        case 0x0d:
        case 0x10 ... 0x1b:
        case 0x1d:
        case 0x1f:
        case 0x20 ... 0x2b:
        case 0x30 ... 0x3f:
            return true;
        default:
            return false;
        }
    }

    switch (op) {
    case 0x00 ... 0x09:
    case 0x0b:
    case 0x0e ... 0x0f:
    case 0x20 ... 0x2d:
    case 0x30 ... 0x32:
    case 0x34 ... 0x3b:
        return true;
    case 0x0c: /* fchs, fabs, ftst, fxam */
        return rm == 0 || rm == 1 || rm == 4 || rm == 5;
    case 0x0d: /* fld1..fldz */
        return rm <= 6;
    case 0x15: /* fucompp */
    case 0x33: /* fcompp */
        return rm == 1;
    case 0x10 ... 0x13: /* fcmovxx */
    case 0x18 ... 0x1b:
    case 0x1d: /* fucomi */
    case 0x3d: /* fucomip */
    case 0x1e: /* fcomi */
    case 0x3e: /* fcomip */
        return (s->cpuid_features & CPUID_CMOV) != 0;
    default:
        return false;
    }
}

#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
#define HX87_LIVE_MAX_SCAN 192
#define HX87_LIVE_MAX_DEOPT_STUBS 196

static uint32_t hx87_live_pack_insn_meta(DisasContext *dc)
{
    int net_delta = (int)dc->hx87_live_rel_top -
                    (int)dc->hx87_live_synced_rel_top;
    uint32_t m = ((uint32_t)(dc->hx87_live_depth & 0x0fU)) |
                 (((uint32_t)((net_delta + 16) & 0x1fU)) << 4) |
                 (((uint32_t)(dc->hx87_live_c1_state & 0x03U)) << 9) |
                 (1U << 24);
    if (dc->hx87_live_fpip_dirty) {
        m |= (1U << 11) |
             (((uint32_t)(dc->hx87_live_pending_pc_next & 0xfffU)) << 12);
    }
    return m;
}

static void hx87_live_sync_meta(DisasContext *s)
{
    int delta = (int)s->hx87_live_rel_top - (int)s->hx87_live_synced_rel_top;
    if (delta != 0) {
        TCGv_i32 tmp = tcg_temp_new_i32();
        tcg_gen_x86_hx87_live_sync_meta(tmp, delta, s->hx87_live_depth);
        s->hx87_live_synced_rel_top = s->hx87_live_rel_top;
    }
}

static void hx87_live_sync_fpip(DisasContext *s)
{
    if (s->hx87_live_fpip_dirty) {
        if (tb_cflags(s->base.tb) & CF_PCREL) {
            TCGv t = tcg_temp_new();
            tcg_gen_addi_tl(t, cpu_eip,
                            s->hx87_live_pending_pc_next - s->pc_save);
            tcg_gen_st_tl(t, tcg_env, offsetof(CPUX86State, fpip));
        } else {
            tcg_gen_st_tl(
                tcg_constant_tl((uint32_t)(s->hx87_live_pending_pc_next -
                                           s->cs_base)),
                tcg_env, offsetof(CPUX86State, fpip));
        }
        s->hx87_live_fpip_dirty = false;
    }
}

static void hx87_live_write_fpcs(DisasContext *s)
{
    if (!s->hx87_live_fpcs_written) {
        TCGv_i32 t32 = tcg_temp_new_i32();
        tcg_gen_ld_i32(t32, tcg_env,
                       offsetof(CPUX86State, segs[R_CS].selector));
        tcg_gen_st16_i32(t32, tcg_env, offsetof(CPUX86State, fpcs));
        s->hx87_live_fpcs_written = true;
    }
}

static void hx87_live_mark_fpcs_fpip(DisasContext *s)
{
    hx87_live_write_fpcs(s);
    s->hx87_live_pending_pc_next = s->base.pc_next;
    s->hx87_live_fpip_dirty = true;
}

static void hx87_live_deopt_args(DisasContext *s,
                                 uint32_t *eip_out, uint32_t *hi_out,
                                 uint32_t *fpip_val_out, bool *fpip_dirty_out)
{
    uint32_t hi = (uint32_t)s->hx87_live_arith_count & 0xffU;

    if (tb_cflags(s->base.tb) & CF_PCREL) {
        *eip_out = (uint32_t)(s->base.pc_next - s->pc_save);
        hi |= 0x80000000U;
    } else {
        *eip_out = (uint32_t)(s->base.pc_next - s->cs_base);
    }
    if (s->hx87_live_active) {
        int net_delta = (int)s->hx87_live_rel_top -
                        (int)s->hx87_live_synced_rel_top;
        hi |= (((uint32_t)s->cc_op & 0x7fU) << 8) |
              (((uint32_t)s->hx87_live_depth & 0x0fU) << 15) |
              (((uint32_t)((net_delta + 16) & 0x1fU)) << 19) |
              (((uint32_t)s->hx87_live_c1_state & 0x03U) << 24) |
              (1U << 26);
        *fpip_dirty_out = s->hx87_live_fpip_dirty;
        if (s->hx87_live_fpip_dirty) {
            if (tb_cflags(s->base.tb) & CF_PCREL) {
                *fpip_val_out = (uint32_t)(s->hx87_live_pending_pc_next -
                                           s->pc_save);
            } else {
                *fpip_val_out = (uint32_t)(s->hx87_live_pending_pc_next -
                                           s->cs_base);
            }
        } else {
            *fpip_val_out = 0;
        }
    } else {
        *fpip_dirty_out = false;
        *fpip_val_out = 0;
    }
    *hi_out = hi;
}

static TCGLabel *hx87_live_add_deopt_stub(DisasContext *s)
{
    TCGLabel *lbl = gen_new_label();
    uint32_t deopt_eip, deopt_hi, deopt_fpip;
    bool deopt_fpip_dirty;

    g_assert(s->hx87_live_deopt_count < HX87_LIVE_MAX_DEOPT_STUBS);
    hx87_live_deopt_args(s, &deopt_eip, &deopt_hi, &deopt_fpip,
                         &deopt_fpip_dirty);
    s->hx87_live_deopt_stubs[s->hx87_live_deopt_count].label = lbl;
    s->hx87_live_deopt_stubs[s->hx87_live_deopt_count].eip = deopt_eip;
    s->hx87_live_deopt_stubs[s->hx87_live_deopt_count].hi = deopt_hi;
    s->hx87_live_deopt_stubs[s->hx87_live_deopt_count].fpip_val = deopt_fpip;
    s->hx87_live_deopt_stubs[s->hx87_live_deopt_count].fpip_dirty =
        deopt_fpip_dirty;
    s->hx87_live_deopt_count++;
    return lbl;
}

static void hx87_live_emit_flush_ops(DisasContext *s)
{
    if (s->hx87_live_depth == 0 &&
        (s->hx87_live_c1_state == TCG_X86_HX87_C1_MODE_ENV ||
         s->hx87_live_c1_state == TCG_X86_HX87_C1_MODE_ZERO)) {
        if (s->hx87_live_c1_state == TCG_X86_HX87_C1_MODE_ZERO) {
            TCGv_i32 t = tcg_temp_new_i32();
            tcg_gen_ld8u_i32(t, tcg_env, offsetof(CPUX86State, fpus) + 1);
            tcg_gen_andi_i32(t, t, 0xfd);
            tcg_gen_st8_i32(t, tcg_env, offsetof(CPUX86State, fpus) + 1);
        }
        if (s->hx87_live_loop_start != NULL) {
            tcg_gen_st8_i32(tcg_constant_i32(0), tcg_env,
                            offsetof(CPUX86State, hx87_c1_in_host));
        }
        if (s->hx87_live_arith_count > 0) {
            TCGv_i64 hits = tcg_temp_new_i64();
            tcg_gen_ld_i64(hits, tcg_env,
                           offsetof(CPUX86State, fp_hx87_jit_fast_hits));
            tcg_gen_addi_i64(hits, hits, s->hx87_live_arith_count);
            tcg_gen_st_i64(hits, tcg_env,
                           offsetof(CPUX86State, fp_hx87_jit_fast_hits));
        }
    } else {
        tcg_gen_x86_hx87_live_flush(s->hx87_live_arith_count,
                                    s->hx87_live_c1_state);
    }
}

static void hx87_live_emit_deopt_stubs(DisasContext *s)
{
    uint16_t i;

    if (!s->hx87_live_deopt_label) {
        return;
    }
    for (i = 0; i < s->hx87_live_deopt_count; i++) {
        gen_set_label(s->hx87_live_deopt_stubs[i].label);
        if (s->hx87_live_deopt_stubs[i].fpip_dirty) {
            if (tb_cflags(s->base.tb) & CF_PCREL) {
                TCGv t = tcg_temp_new();
                tcg_gen_addi_tl(t, cpu_eip,
                                (target_long)(int32_t)s->hx87_live_deopt_stubs[i].fpip_val);
                tcg_gen_st_tl(t, tcg_env, offsetof(CPUX86State, fpip));
            } else {
                tcg_gen_st_tl(
                    tcg_constant_tl(s->hx87_live_deopt_stubs[i].fpip_val),
                    tcg_env, offsetof(CPUX86State, fpip));
            }
        }
        tcg_gen_st_i32(tcg_constant_i32(s->hx87_live_deopt_stubs[i].eip),
                       tcg_env, offsetof(CPUX86State, hx87_scratch));
        tcg_gen_st_i32(tcg_constant_i32(s->hx87_live_deopt_stubs[i].hi),
                       tcg_env, offsetof(CPUX86State, hx87_scratch) + 4);
        if (i + 1 < s->hx87_live_deopt_count) {
            tcg_gen_br(s->hx87_live_deopt_label);
        }
    }
    gen_set_label(s->hx87_live_deopt_label);
    gen_helper_hx87_live_deopt_scratch(tcg_env);
    tcg_gen_exit_tb(NULL, 0);
}

static void hx87_live_reset_state(DisasContext *s)
{
    s->hx87_live_active = false;
    s->hx87_live_c1_state = TCG_X86_HX87_C1_MODE_ENV;
    s->hx87_live_fpcs_written = false;
    s->hx87_live_fpip_dirty = false;
    s->hx87_live_last_fpds_seg = -1;
    s->hx87_live_rel_top = 0;
    s->hx87_live_synced_rel_top = 0;
    s->hx87_live_depth = 0;
    s->hx87_live_arith_count = 0;
    s->hx87_live_insns_left = 0;
    s->hx87_live_pending_pc_next = 0;
    s->hx87_live_loop_jcc_pc = 0;
    s->hx87_live_deopt_label = NULL;
    s->hx87_live_loop_start = NULL;
    s->hx87_live_loop_budget = NULL;
    s->hx87_live_deopt_count = 0;
}

static void hx87_live_finish_self_loop(DisasContext *s, int b, target_long diff)
{
    TCGLabel *l_taken = gen_new_label();
    TCGLabel *l_flush_taken = gen_new_label();
    TCGv_i32 decr;
    CCPrepare cc;

    hx87_live_sync_meta(s);
    hx87_live_sync_fpip(s);

    cc = gen_prepare_cc(s, b, NULL);
    gen_update_cc_op(s);
    tcg_gen_brcond_tl(cc.cond, cc.reg, cc.reg2, l_taken);

    /* Not-taken path: loop completed; flush host x87 stack and exit TB */
    hx87_live_emit_flush_ops(s);
    gen_jmp_rel_csize(s, 0, 1);

    /* Taken path: keep host x87 stack resident if budget > 0 and no IRQ */
    gen_set_label(l_taken);
    tcg_gen_subi_i32(s->hx87_live_loop_budget, s->hx87_live_loop_budget, 1);
    tcg_gen_brcondi_i32(TCG_COND_EQ, s->hx87_live_loop_budget, 0,
                        l_flush_taken);
    decr = tcg_temp_new_i32();
    tcg_gen_ld_i32(decr, tcg_env,
                   (intptr_t)offsetof(X86CPU, parent_obj.neg.icount_decr.u32) -
                   (intptr_t)offsetof(X86CPU, env));
    tcg_gen_brcondi_i32(TCG_COND_LT, decr, 0, l_flush_taken);
    /*
     * Synchronize runtime hx87_c1_in_host for iteration 1..N loop_start so
     * instruction #0 (whose insn_start has data[2]==0) has exact C1 state on
     * #PF or deopt.
     */
    if (s->hx87_live_c1_state == TCG_X86_HX87_C1_MODE_HOST) {
        tcg_gen_st8_i32(tcg_constant_i32(1), tcg_env,
                        offsetof(CPUX86State, hx87_c1_in_host));
    } else if (s->hx87_live_c1_state == TCG_X86_HX87_C1_MODE_ZERO) {
        TCGv_i32 t = tcg_temp_new_i32();
        tcg_gen_ld8u_i32(t, tcg_env, offsetof(CPUX86State, fpus) + 1);
        tcg_gen_andi_i32(t, t, 0xfd);
        tcg_gen_st8_i32(t, tcg_env, offsetof(CPUX86State, fpus) + 1);
        tcg_gen_st8_i32(tcg_constant_i32(0), tcg_env,
                        offsetof(CPUX86State, hx87_c1_in_host));
    } else if (s->hx87_live_c1_state == TCG_X86_HX87_C1_MODE_ENV) {
        tcg_gen_st8_i32(tcg_constant_i32(0), tcg_env,
                        offsetof(CPUX86State, hx87_c1_in_host));
    }
    if (s->hx87_live_arith_count > 0) {
        TCGv_i64 hits = tcg_temp_new_i64();
        tcg_gen_ld_i64(hits, tcg_env,
                       offsetof(CPUX86State, fp_hx87_jit_fast_hits));
        tcg_gen_addi_i64(hits, hits, s->hx87_live_arith_count);
        tcg_gen_st_i64(hits, tcg_env,
                       offsetof(CPUX86State, fp_hx87_jit_fast_hits));
    }
    tcg_gen_br(s->hx87_live_loop_start);

    /* Budget exhausted or exit request pending: flush and re-enter TB */
    gen_set_label(l_flush_taken);
    hx87_live_emit_flush_ops(s);
    gen_jmp_rel(s, s->dflag, diff, 0);

    /* Cold out-of-line deopt stubs */
    hx87_live_emit_deopt_stubs(s);
    hx87_live_reset_state(s);
}

static bool hx87_live_next_insn_overwrites_c1(DisasContext *s)
{
    target_ulong next_pc = s->pc;
    uint8_t b1, b2;

    if (s->hx87_live_insns_left <= 1 ||
        s->base.num_insns >= s->base.max_insns ||
        (next_pc & TARGET_PAGE_MASK) != (s->base.pc_first & TARGET_PAGE_MASK) ||
        ((next_pc & ~TARGET_PAGE_MASK) + 2 > TARGET_PAGE_SIZE)) {
        return false;
    }
    b1 = translator_ldub(s->env, &s->base, next_pc);
    b2 = translator_ldub(s->env, &s->base, next_pc + 1);
    if (b2 < 0xc0) {
        return false;
    }
    if (b1 == 0xd8 || b1 == 0xdc || b1 == 0xde) {
        uint8_t reg = (b2 >> 3) & 7;
        return reg == 0 || reg == 1 || reg == 4 || reg == 5;
    }
    if (b1 == 0xd9) {
        return b2 <= 0xcf || b2 == 0xe0 || b2 == 0xe1 ||
               b2 == 0xe8 || b2 == 0xee;
    }
    if (b1 == 0xdd) {
        return b2 >= 0xd0 && b2 <= 0xdf;
    }
    return false;
}

static void hx87_live_flush_common(DisasContext *s, bool clear_insn_meta)
{
    if (s->hx87_live_active) {
        hx87_live_sync_meta(s);
        hx87_live_sync_fpip(s);
        hx87_live_emit_flush_ops(s);
        if (s->hx87_live_deopt_label) {
            TCGLabel *l_done = gen_new_label();
            tcg_gen_br(l_done);
            hx87_live_emit_deopt_stubs(s);
            gen_set_label(l_done);
        }
        hx87_live_reset_state(s);
        if (clear_insn_meta && s->base.insn_start) {
            tcg_set_insn_start_param(s->base.insn_start, 2, 0);
        }
    }
}
#endif

static void hx87_live_flush(DisasContext *s)
{
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
    hx87_live_flush_common(s, true);
#endif
}

static void hx87_live_flush_post_insn(DisasContext *s)
{
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
    hx87_live_flush_common(s, false);
#endif
}

#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
typedef struct HX87LiveRun {
    uint8_t need_in;
    uint8_t max_push;
    uint8_t x87_count;
    uint8_t arith_count;
    uint8_t total_insns;
    uint8_t self_loop_max_iters;
    target_ulong self_loop_jcc_pc;
} HX87LiveRun;

static int hx87_scan_modrm32_len(CPUX86State *env, DisasContextBase *db,
                                 target_ulong page_base, size_t off,
                                 uint8_t *modrm_out)
{
    uint8_t modrm, mod, rm;
    size_t len = 1;

    if (off >= TARGET_PAGE_SIZE) {
        return -1;
    }
    modrm = translator_ldub(env, db, page_base + off);
    *modrm_out = modrm;
    mod = modrm >> 6;
    rm = modrm & 7;
    if (mod == 3) {
        return 1;
    }
    if (rm == 4) {
        uint8_t sib;
        if (off + 1 >= TARGET_PAGE_SIZE) {
            return -1;
        }
        sib = translator_ldub(env, db, page_base + off + 1);
        len++;
        if (mod == 0 && (sib & 7) == 5) {
            len += 4;
        }
    } else if (mod == 0 && rm == 5) {
        len += 4;
    }
    if (mod == 1) {
        len += 1;
    } else if (mod == 2) {
        len += 4;
    }
    if (off + len > TARGET_PAGE_SIZE) {
        return -1;
    }
    return (int)len;
}

/*
 * Check if a 32-bit x86 instruction at `page_base + off` is a safe integer op
 * that cannot branch, touch FPU/MMX/SSE, or alter CPU mode. Memory loads/stores
 * and 32-bit pushes sync stack metadata/fpip before executing so #PF/SMC stays
 * 100% atomic. Returns total instruction length (>0) or 0 if not whitelisted.
 */
static int hx87_scan_safe_int32(CPUX86State *env, DisasContext *s,
                                target_ulong page_base, size_t off)
{
    DisasContextBase *db = &s->base;
    uint8_t b, modrm;
    int mlen, len;

    if (off >= TARGET_PAGE_SIZE) {
        return 0;
    }
    b = translator_ldub(env, db, page_base + off);
    switch (b) {
    case 0x90: /* nop */
    case 0x40 ... 0x4f: /* inc/dec r32 */
        return 1;
    case 0x50 ... 0x57: /* push r32 (only when SS32) */
        return (s->flags & HF_SS32_MASK) ? 1 : 0;
    case 0xb8 ... 0xbf: /* mov r32, imm32 */
    case 0x05: case 0x0d: /* add/or eax, imm32 */
    case 0x25: case 0x2d: case 0x35: case 0x3d: /* and/sub/xor/cmp eax, imm32 */
        return (off + 5 <= TARGET_PAGE_SIZE) ? 5 : 0;
    case 0x8d: /* lea r32, [mem] */
        mlen = hx87_scan_modrm32_len(env, db, page_base, off + 1, &modrm);
        if (mlen <= 0 || (modrm >> 6) == 3) {
            return 0;
        }
        len = 1 + mlen;
        return (len <= 15 && off + (size_t)len <= TARGET_PAGE_SIZE) ? len : 0;
    case 0x89: case 0x8b:
    case 0x03: case 0x2b: case 0x3b: /* mov/add/sub/cmp r32, r/m32 or mov [mem], r32 */
        mlen = hx87_scan_modrm32_len(env, db, page_base, off + 1, &modrm);
        if (mlen <= 0) {
            return 0;
        }
        len = 1 + mlen;
        return (len <= 15 && off + (size_t)len <= TARGET_PAGE_SIZE) ? len : 0;
    case 0x01: case 0x09: case 0x0b:
    case 0x21: case 0x23: case 0x29:
    case 0x31: case 0x33: case 0x39:
    case 0x85: /* reg-reg ALU (no adc/sbb)/test */
        if (off + 2 > TARGET_PAGE_SIZE) {
            return 0;
        }
        modrm = translator_ldub(env, db, page_base + off + 1);
        return ((modrm >> 6) == 3) ? 2 : 0;
    case 0x83: /* alu r32, imm8 (no adc/sbb) */
        if (off + 3 > TARGET_PAGE_SIZE) {
            return 0;
        }
        modrm = translator_ldub(env, db, page_base + off + 1);
        if ((modrm >> 6) == 3) {
            uint8_t reg = (modrm >> 3) & 7;
            if (reg != 2 && reg != 3) {
                return 3;
            }
        }
        return 0;
    case 0x81: /* alu r32, imm32 (no adc/sbb) */
        if (off + 6 > TARGET_PAGE_SIZE) {
            return 0;
        }
        modrm = translator_ldub(env, db, page_base + off + 1);
        if ((modrm >> 6) == 3) {
            uint8_t reg = (modrm >> 3) & 7;
            if (reg != 2 && reg != 3) {
                return 6;
            }
        }
        return 0;
    case 0xc1: /* shift r32, imm8 (shl/shr/sar only) */
        if (off + 3 > TARGET_PAGE_SIZE) {
            return 0;
        }
        modrm = translator_ldub(env, db, page_base + off + 1);
        if ((modrm >> 6) == 3) {
            uint8_t reg = (modrm >> 3) & 7;
            if (reg == 4 || reg == 5 || reg == 7) {
                return 3;
            }
        }
        return 0;
    case 0xd1: /* shift r32, 1 (shl/shr/sar only) */
        if (off + 2 > TARGET_PAGE_SIZE) {
            return 0;
        }
        modrm = translator_ldub(env, db, page_base + off + 1);
        if ((modrm >> 6) == 3) {
            uint8_t reg = (modrm >> 3) & 7;
            if (reg == 4 || reg == 5 || reg == 7) {
                return 2;
            }
        }
        return 0;
    default:
        return 0;
    }
}

/*
 * Read-only same-page pre-scanner for straight-line (and tight self-looping)
 * 32-bit x87 compute runs whose inputs and intermediate exponents are
 * mathematically guaranteed to stay within the 80-bit normal range
 * (|unbiased_exp| <= 15000 < 16382) and within the 8-register host x87 stack.
 */
static bool hx87_scan_run(CPUX86State *env, DisasContext *s,
                          target_ulong start_pc, HX87LiveRun *out)
{
    target_ulong page_base = s->base.pc_first & TARGET_PAGE_MASK;
    size_t off = (size_t)(start_pc - page_base);
    int max_scan = MIN(HX87_LIVE_MAX_SCAN,
                       s->base.max_insns - s->base.num_insns + 1);
    int need_in = 0;
    int max_push = 0;
    int rel_top = 0;
    int max_abs_exp = 1023;
    bool need_spare_slot = false;
    bool has_reg_fmul = false;
    int x87_count = 0;
    int real_arith_count = 0;
    int arith_count = 0;
    int insns = 0;
    int last_x87_insns = 0;

    if ((start_pc & TARGET_PAGE_MASK) != page_base || max_scan < 2) {
        return false;
    }

    while (insns < max_scan && off < TARGET_PAGE_SIZE) {
        size_t cur = off;
        uint8_t b;
        int npfx = 0;

        /* Allow segment override prefixes only (guaranteed 32-bit addr/op) */
        while (npfx < 4 && cur < TARGET_PAGE_SIZE) {
            b = translator_ldub(env, &s->base, page_base + cur);
            if (b == 0x26 || b == 0x2e || b == 0x36 ||
                b == 0x3e || b == 0x64 || b == 0x65) {
                cur++;
                npfx++;
            } else {
                break;
            }
        }
        if (cur >= TARGET_PAGE_SIZE) {
            break;
        }
        b = translator_ldub(env, &s->base, page_base + cur);

        if (b >= 0xd8 && b <= 0xdf) {
            uint8_t modrm, mod, reg, rm;
            int op, mlen, total_len;
            int delta = 0;
            int read_max = -1;
            int is_arith = 0;
            int is_real_arith = 0;
            bool new_need_spare_slot = need_spare_slot;
            bool new_has_reg_fmul = has_reg_fmul;
            int new_need_in = need_in;
            int new_rel_top = rel_top;
            int new_max_push = max_push;
            int new_exp = max_abs_exp;
            int max_depth;

            mlen = hx87_scan_modrm32_len(env, &s->base, page_base, cur + 1,
                                         &modrm);
            if (mlen <= 0) {
                break;
            }
            total_len = npfx + 1 + mlen;
            if (total_len > 15 || off + (size_t)total_len > TARGET_PAGE_SIZE) {
                break;
            }
            mod = modrm >> 6;
            reg = (modrm >> 3) & 7;
            rm = modrm & 7;
            op = ((b & 7) << 3) | reg;

            if (mod != 3) {
                if (op == 0x08 || op == 0x28) {
                    /* fld m32 / fld m64 */
                    delta = 1;
                } else if (op == 0x0a || op == 0x2a) {
                    /* fst m32 / fst m64 */
                    read_max = 0;
                    is_arith = 1;
                    new_need_spare_slot = true;
                } else if (op == 0x0b || op == 0x2b) {
                    /* fstp m32 / fstp m64 */
                    read_max = 0;
                    delta = -1;
                    is_arith = 1;
                    new_need_spare_slot = true;
                } else if (op == 0x00 || op == 0x01 || op == 0x04 || op == 0x05) {
                    /* fadd/fmul/fsub/fsubr m32 */
                    read_max = 0;
                    is_arith = 1;
                    is_real_arith = 1;
                    new_exp += (reg == 1) ? 128 : 64;
                } else if (op == 0x20 || op == 0x21 || op == 0x24 || op == 0x25) {
                    /* fadd/fmul/fsub/fsubr m64 */
                    read_max = 0;
                    is_arith = 1;
                    is_real_arith = 1;
                    new_exp += (reg == 1) ? 1024 : 64;
                } else {
                    break;
                }
            } else {
                if (op == 0x08) {
                    /* fld st(i) */
                    delta = 1;
                    read_max = rm;
                } else if (op == 0x09 || op == 0x29 || op == 0x39) {
                    /* fxch st(i) */
                    read_max = rm;
                } else if (op == 0x0c && (rm == 0 || rm == 1)) {
                    /* fchs / fabs */
                    read_max = 0;
                } else if (op == 0x0d && (rm == 0 || rm == 6)) {
                    /* fld1 / fldz */
                    delta = 1;
                } else if (op == 0x2a) {
                    /* fst st(i) */
                    read_max = rm;
                } else if (op == 0x2b || op == 0x0b || op == 0x3a || op == 0x3b) {
                    /* fstp st(i) */
                    delta = -1;
                    read_max = rm;
                } else if (op == 0x00 || op == 0x01 || op == 0x04 || op == 0x05 ||
                           op == 0x20 || op == 0x21 || op == 0x24 || op == 0x25) {
                    /* fadd/fmul/fsub/fsubr reg-reg */
                    read_max = rm;
                    is_arith = 1;
                    is_real_arith = 1;
                    if (reg == 1) {
                        new_has_reg_fmul = true;
                        new_exp = new_exp * 2 + 1;
                    } else {
                        new_exp += 64;
                    }
                } else if (op == 0x30 || op == 0x31 || op == 0x34 || op == 0x35) {
                    /* faddp/fmulp/fsubrp/fsubp */
                    delta = -1;
                    read_max = rm;
                    is_arith = 1;
                    is_real_arith = 1;
                    new_need_spare_slot = true;
                    if (reg == 1) {
                        new_has_reg_fmul = true;
                        new_exp = new_exp * 2 + 1;
                    } else {
                        new_exp += 64;
                    }
                } else {
                    break;
                }
            }

            if (read_max >= 0) {
                int max_slot = rel_top + read_max;
                if (max_slot >= 0 && max_slot + 1 > new_need_in) {
                    new_need_in = max_slot + 1;
                }
            }
            if (delta == 1) {
                new_rel_top--;
                if (-new_rel_top > new_max_push) {
                    new_max_push = -new_rel_top;
                }
            } else if (delta == -1) {
                if (rel_top >= 0 && rel_top + 1 > new_need_in) {
                    new_need_in = rel_top + 1;
                }
                new_rel_top++;
            }
            max_depth = new_need_spare_slot ? 7 : 8;
            if (new_need_in + new_max_push > max_depth || new_exp > 15000 ||
                arith_count + is_arith > 250) {
                break;
            }
            need_in = new_need_in;
            rel_top = new_rel_top;
            max_push = new_max_push;
            max_abs_exp = new_exp;
            need_spare_slot = new_need_spare_slot;
            has_reg_fmul = new_has_reg_fmul;
            x87_count++;
            arith_count += is_arith;
            real_arith_count += is_real_arith;
            off += (size_t)total_len;
            insns++;
            last_x87_insns = insns;
        } else if (x87_count > 0 && npfx == 0) {
            int ilen = hx87_scan_safe_int32(env, s, page_base, off);
            if (ilen <= 0) {
                break;
            }
            off += (size_t)ilen;
            insns++;
        } else {
            break;
        }
    }

    if (x87_count < 2 || real_arith_count < 1) {
        return false;
    }

    out->need_in = (uint8_t)need_in;
    out->max_push = (uint8_t)max_push;
    out->x87_count = (uint8_t)x87_count;
    out->arith_count = (uint8_t)arith_count;
    out->total_insns = (uint8_t)last_x87_insns;
    out->self_loop_max_iters = 0;
    out->self_loop_jcc_pc = 0;

    /*
     * Detect a stack-balanced self-looping TB (e.g. MP3 polyphase synthesis
     * dot-product loop) ending in a conditional branch back to pc_first.
     * Keep ST(0)..ST(depth-1) resident across up to self_loop_max_iters
     * iterations while preserving exact 80-bit exponent bounds and IRQ checks.
     */
    if (start_pc == s->base.pc_first && rel_top == 0 && !has_reg_fmul &&
        s->jmp_opt && !(s->flags & HF_MPX_EN_MASK) &&
        !(tb_cflags(s->base.tb) & CF_NOIRQ) &&
        insns + 1 <= max_scan && off < TARGET_PAGE_SIZE) {
        uint8_t jb = translator_ldub(env, &s->base, page_base + off);
        target_ulong jcc_pc = page_base + off;
        target_ulong target_pc = 0;
        int jlen = 0;

        if (jb >= 0x70 && jb <= 0x7f && off + 2 <= TARGET_PAGE_SIZE) {
            int8_t disp8 = (int8_t)translator_ldub(env, &s->base,
                                                   page_base + off + 1);
            target_pc = (target_ulong)(jcc_pc + 2 + (target_long)disp8);
            jlen = 2;
        } else if (jb == 0x0f && off + 6 <= TARGET_PAGE_SIZE) {
            uint8_t jb2 = translator_ldub(env, &s->base, page_base + off + 1);
            if (jb2 >= 0x80 && jb2 <= 0x8f) {
                uint32_t u32 =
                    (uint32_t)translator_ldub(env, &s->base, page_base + off + 2) |
                    ((uint32_t)translator_ldub(env, &s->base, page_base + off + 3) << 8) |
                    ((uint32_t)translator_ldub(env, &s->base, page_base + off + 4) << 16) |
                    ((uint32_t)translator_ldub(env, &s->base, page_base + off + 5) << 24);
                target_pc = (target_ulong)(jcc_pc + 6 +
                                           (target_long)(int32_t)u32);
                jlen = 6;
            }
        }
        if (jlen > 0 && target_pc == s->base.pc_first) {
            int exp_growth = max_abs_exp - 1023;
            int max_iters = (exp_growth > 0) ? ((15000 - 1023) / exp_growth)
                                             : 32;
            if (max_iters > 32) {
                max_iters = 32;
            }
            if (max_iters >= 2) {
                out->total_insns = (uint8_t)(insns + 1);
                out->self_loop_max_iters = (uint8_t)max_iters;
                out->self_loop_jcc_pc = jcc_pc;
            }
        }
    }

    return true;
}

static void hx87_live_try_enter(DisasContext *s)
{
    HX87LiveRun run;
    TCGv_i32 ok;
    TCGLabel *enter_fail;

    if (s->hx87_live_active || !tcg_x86_hx87_enabled() ||
        !x86_hx87_live_enabled() || !CODE32(s) || CODE64(s) ||
        (s->flags & (HF_EM_MASK | HF_TS_MASK | HF_TF_MASK | HF_RF_MASK |
                     HF_INHIBIT_IRQ_MASK)) ||
        (tb_cflags(s->base.tb) & (CF_USE_ICOUNT | CF_SINGLE_STEP |
                                  CF_BP_PAGE | CF_STEP_ATOMIC | CF_MEMI_ONLY)) ||
        s->base.plugin_enabled ||
        s->base.is_jmp != DISAS_NEXT) {
        return;
    }
    if (!hx87_scan_run(s->env, s, s->base.pc_next, &run)) {
        return;
    }

    gen_update_cc_op(s);
    s->hx87_live_deopt_label = gen_new_label();
    s->hx87_live_deopt_count = 0;
    s->hx87_live_arith_count = 0;
    enter_fail = hx87_live_add_deopt_stub(s);

    ok = tcg_temp_new_i32();
    tcg_gen_x86_hx87_live_enter(ok, run.need_in, run.max_push);
    tcg_gen_brcondi_i32(TCG_COND_EQ, ok, 0, enter_fail);

    s->hx87_live_active = true;
    s->hx87_live_c1_state = TCG_X86_HX87_C1_MODE_ENV;
    s->hx87_live_fpcs_written = false;
    s->hx87_live_fpip_dirty = false;
    s->hx87_live_last_fpds_seg = -1;
    s->hx87_live_rel_top = 0;
    s->hx87_live_synced_rel_top = 0;
    s->hx87_live_depth = run.need_in;
    s->hx87_live_insns_left = run.total_insns;
    s->hx87_live_pending_pc_next = 0;
    s->hx87_live_loop_jcc_pc = 0;
    s->hx87_live_loop_start = NULL;
    s->hx87_live_loop_budget = NULL;

    if (run.self_loop_max_iters >= 2) {
        hx87_live_write_fpcs(s);
        s->hx87_live_loop_budget = tcg_temp_new_i32();
        tcg_gen_movi_i32(s->hx87_live_loop_budget, run.self_loop_max_iters);
        s->hx87_live_loop_start = gen_new_label();
        gen_set_label(s->hx87_live_loop_start);
        s->hx87_live_loop_jcc_pc = run.self_loop_jcc_pc;
        s->hx87_live_c1_state = TCG_X86_HX87_C1_MODE_LOOP_ENTRY;
    }
}

static bool gen_x87_live(DisasContext *s, X86DecodedInsn *decode,
                         int b, int modrm, int mod, int rm, int op)
{
    if (mod != 3) {
        TCGv ea = gen_lea_modrm_1(s, decode->mem, false);
        int last_seg = s->override >= 0 ? s->override : decode->mem.def_seg;
        bool flat_fpdp = !ADDSEG(s) && last_seg != R_FS && last_seg != R_GS;
        TCGv last_addr = flat_fpdp ? NULL : tcg_temp_new();
        int x87_sz;
        bool is_fst = (op == 0x0a || op == 0x0b || op == 0x2a || op == 0x2b);
        bool do_pop = (op == 0x0b || op == 0x2b);
        TCGLabel *fail_label;

        if (op == 0x08 || op == 0x0a || op == 0x0b ||
            op == 0x00 || op == 0x01 || op == 0x04 || op == 0x05) {
            x87_sz = 4;
        } else if (op == 0x28 || op == 0x2a || op == 0x2b ||
                   op == 0x20 || op == 0x21 || op == 0x24 || op == 0x25) {
            x87_sz = 8;
        } else {
            return false;
        }

        /*
         * Deferred metadata (fpstt/fptags/depth/c1/fpip/cc_op) is recovered
         * in x86_restore_state_to_opc on #PF/#GP/#AC and in cold deopt stubs
         * on fail_label: ZERO mid-run sync_meta/sync_fpip/cc_op on hot path!
         */
        fail_label = hx87_live_add_deopt_stub(s);

        if (!flat_fpdp) {
            tcg_gen_mov_tl(last_addr, ea);
        }
        gen_lea_v_seg(s, ea, decode->mem.def_seg, s->override);
        gen_check_seg_limit(s, s->a0_seg, s->A0, x87_sz, is_fst);
        gen_check_ac(s, s->A0, x87_sz - 1);

        if (is_fst) {
            TCGv_i32 addr32 = tcg_temp_new_i32();
            TCGv_i32 ok = tcg_temp_new_i32();
            int rel_delta = (int)s->hx87_live_rel_top -
                            (int)s->hx87_live_synced_rel_top;

            tcg_gen_trunc_tl_i32(addr32, s->A0);
            tcg_gen_x86_hx87_live_fst_direct(ok, addr32, s->mem_index,
                                             x87_sz == 8, do_pop, rel_delta);
            tcg_gen_brcondi_i32(TCG_COND_EQ, ok, 0, fail_label);
            s->hx87_live_c1_state = TCG_X86_HX87_C1_MODE_HOST;
            if (do_pop) {
                s->hx87_live_rel_top++;
                s->hx87_live_depth--;
            }
            s->hx87_live_arith_count++;
        } else if (x87_sz == 4) {
            TCGv_i32 val = tcg_temp_new_i32();
            TCGv_i32 ok = tcg_temp_new_i32();
            bool is_fld = (op == 0x08);

            tcg_gen_qemu_ld_i32(val, s->A0, s->mem_index, MO_LEUL);
            tcg_gen_x86_hx87_live_m32(ok, val,
                                      (uint16_t)(b | (((modrm >> 3) & 7) << 8)));
            tcg_gen_brcondi_i32(TCG_COND_GEU, ok, 0xfe000000U, fail_label);
            s->hx87_live_c1_state = is_fld ? TCG_X86_HX87_C1_MODE_ZERO
                                           : TCG_X86_HX87_C1_MODE_HOST;
            if (is_fld) {
                s->hx87_live_rel_top--;
                s->hx87_live_depth++;
            } else {
                s->hx87_live_arith_count++;
            }
        } else {
            TCGv_i64 val = tcg_temp_new_i64();
            TCGv_i64 ok = tcg_temp_new_i64();
            bool is_fld = (op == 0x28);

            tcg_gen_qemu_ld_i64(val, s->A0, s->mem_index, MO_LEUQ);
            tcg_gen_x86_hx87_live_m64(ok, val,
                                      (uint16_t)(b | (((modrm >> 3) & 7) << 8)));
            tcg_gen_brcondi_i64(TCG_COND_GEU, ok, 0x7feULL, fail_label);
            s->hx87_live_c1_state = is_fld ? TCG_X86_HX87_C1_MODE_ZERO
                                           : TCG_X86_HX87_C1_MODE_HOST;
            if (is_fld) {
                s->hx87_live_rel_top--;
                s->hx87_live_depth++;
            } else {
                s->hx87_live_arith_count++;
            }
        }
        if (last_seg != s->hx87_live_last_fpds_seg) {
            TCGv_i32 t32 = tcg_temp_new_i32();
            tcg_gen_ld_i32(t32, tcg_env,
                           offsetof(CPUX86State, segs[last_seg].selector));
            tcg_gen_st16_i32(t32, tcg_env, offsetof(CPUX86State, fpds));
            s->hx87_live_last_fpds_seg = (int8_t)last_seg;
        }
        tcg_gen_st_tl(flat_fpdp ? s->A0 : last_addr,
                      tcg_env, offsetof(CPUX86State, fpdp));
    } else {
        uint16_t op16;
        int delta = 0;
        bool is_arith = false;

        if (op == 0x08) {
            op16 = (uint16_t)(0xd9 | ((0xc0 + rm) << 8));
            delta = 1;
        } else if (op == 0x09 || op == 0x29 || op == 0x39) {
            op16 = (uint16_t)(0xd9 | ((0xc8 + rm) << 8));
        } else if (op == 0x0c && (rm == 0 || rm == 1)) {
            op16 = (uint16_t)(0xd9 | ((0xe0 + rm) << 8));
        } else if (op == 0x0d && (rm == 0 || rm == 6)) {
            op16 = (uint16_t)(0xd9 | (modrm << 8));
            delta = 1;
        } else if (op == 0x2a) {
            op16 = (uint16_t)(0xdd | ((0xd0 + rm) << 8));
        } else if (op == 0x2b || op == 0x0b || op == 0x3a || op == 0x3b) {
            op16 = (uint16_t)(0xdd | ((0xd8 + rm) << 8));
            delta = -1;
        } else if (op == 0x00 || op == 0x01 || op == 0x04 || op == 0x05 ||
                   op == 0x20 || op == 0x21 || op == 0x24 || op == 0x25) {
            op16 = (uint16_t)(b | (modrm << 8));
            is_arith = true;
        } else if (op == 0x30 || op == 0x31 || op == 0x34 || op == 0x35) {
            op16 = (uint16_t)(b | (modrm << 8));
            delta = -1;
            is_arith = true;
        } else {
            return false;
        }
        if (delta == -1) {
            TCGv_i32 tmp = tcg_temp_new_i32();
            int rel_delta = (int)s->hx87_live_rel_top -
                            (int)s->hx87_live_synced_rel_top;
            bool c1_dead = is_arith && rm != 0 &&
                           hx87_live_next_insn_overwrites_c1(s);
            tcg_gen_x86_hx87_live_reg_pop(tmp, op16, !is_arith, c1_dead,
                                          rel_delta);
        } else {
            tcg_gen_x86_hx87_live_reg(op16);
        }
        s->hx87_live_c1_state = is_arith ? TCG_X86_HX87_C1_MODE_HOST
                                         : TCG_X86_HX87_C1_MODE_ZERO;
        if (is_arith) {
            s->hx87_live_arith_count++;
        }
        if (delta == 1) {
            s->hx87_live_rel_top--;
            s->hx87_live_depth++;
        } else if (delta == -1) {
            s->hx87_live_rel_top++;
            s->hx87_live_depth--;
        }
    }

    hx87_live_mark_fpcs_fpip(s);
    return true;
}
#endif

static void gen_x87(DisasContext *s, X86DecodedInsn *decode)
{
    bool update_fip = true;
    int b = decode->b;
    int modrm = s->modrm;
    int mod, rm, op;

    if (s->flags & (HF_EM_MASK | HF_TS_MASK)) {
        /* if CR0.EM or CR0.TS are set, generate an FPU exception */
        /* XXX: what to do if illegal op ? */
        gen_exception(s, EXCP07_PREX);
        return;
    }
    mod = (modrm >> 6) & 3;
    rm = modrm & 7;
    op = ((b & 7) << 3) | ((modrm >> 3) & 7);
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
    if (!s->hx87_live_active) {
        hx87_live_try_enter(s);
    }
    if (s->hx87_live_active) {
        if (gen_x87_live(s, decode, b, modrm, mod, rm, op)) {
            return;
        }
        hx87_live_flush(s);
    }
#endif
    if (x87_is_waiting_op(s, mod, op, rm)) {
        gen_fwait();
    }
    if (mod != 3) {
        /* memory op */
        TCGv ea = gen_lea_modrm_1(s, decode->mem, false);
        TCGv last_addr = tcg_temp_new();
        bool update_fdp = true;
        TCGv_i32 t32;
        TCGv_i64 t64;

        tcg_gen_mov_tl(last_addr, ea);
        gen_lea_v_seg(s, ea, decode->mem.def_seg, s->override);
        {
            int x87_sz = 0;
            bool x87_wr = false;
            switch (op) {
            case 0x00 ... 0x07: case 0x08: case 0x10 ... 0x17: case 0x18:
                x87_sz = 4; x87_wr = false; break;
            case 0x20 ... 0x27: case 0x28: case 0x3d:
                x87_sz = 8; x87_wr = false; break;
            case 0x30 ... 0x37: case 0x38: case 0x0d:
                x87_sz = 2; x87_wr = false; break;
            case 0x0a: case 0x0b: case 0x19: case 0x1a: case 0x1b:
                x87_sz = 4; x87_wr = true; break;
            case 0x29: case 0x2a: case 0x2b: case 0x3f:
                x87_sz = 8; x87_wr = true; break;
            case 0x0f: case 0x2f: case 0x39: case 0x3a: case 0x3b:
                x87_sz = 2; x87_wr = true; break;
            default:
                break;
            }
            if (x87_sz > 0) {
                gen_check_seg_limit(s, s->a0_seg, s->A0, x87_sz, x87_wr);
                gen_check_ac(s, s->A0, x87_sz - 1);
            }
        }
        switch (op) {
        case 0x00 ... 0x07: /* fxxxs */
            t32 = tcg_temp_new_i32();
            tcg_gen_qemu_ld_i32(t32, s->A0,
                                s->mem_index, MO_LEUL);
            gen_helper_fp_arith_ST0_m32(op & 7, t32);
            break;

        case 0x10 ... 0x17: /* fixxxl */
            t32 = tcg_temp_new_i32();
            tcg_gen_qemu_ld_i32(t32, s->A0,
                                s->mem_index, MO_LEUL);
            gen_helper_fp_arith_ST0_i32(op & 7, t32);
            break;

        case 0x20 ... 0x27: /* fxxxl */
            t64 = tcg_temp_new_i64();
            tcg_gen_qemu_ld_i64(t64, s->A0,
                                s->mem_index, MO_LEUQ);
            gen_helper_fp_arith_ST0_m64(op & 7, t64);
            break;

        case 0x30 ... 0x37: /* fixxx */
            t32 = tcg_temp_new_i32();
            tcg_gen_qemu_ld_i32(t32, s->A0,
                                s->mem_index, MO_LESW);
            gen_helper_fp_arith_ST0_i32(op & 7, t32);
            break;

        case 0x08: /* flds */
            t32 = tcg_temp_new_i32();
            tcg_gen_qemu_ld_i32(t32, s->A0,
                                s->mem_index, MO_LEUL);
            gen_flds_ST0(t32);
            break;
        case 0x18: /* fildl */
            t32 = tcg_temp_new_i32();
            tcg_gen_qemu_ld_i32(t32, s->A0,
                                s->mem_index, MO_LEUL);
            gen_fildl_ST0(t32);
            break;
        case 0x28: /* fldl */
            t64 = tcg_temp_new_i64();
            tcg_gen_qemu_ld_i64(t64, s->A0,
                                s->mem_index, MO_LEUQ);
            gen_fldl_ST0(t64);
            break;
        case 0x38: /* filds */
            t32 = tcg_temp_new_i32();
            tcg_gen_qemu_ld_i32(t32, s->A0,
                                s->mem_index, MO_LESW);
            gen_fildl_ST0(t32);
            break;

        case 0x19: /* fisttpl */
            {
                TCGLabel *l_empty = gen_new_label();
                TCGLabel *l_done = gen_new_label();
                gen_brcond_st0_empty(l_empty);
                t32 = tcg_temp_new_i32();
                gen_helper_fisttl_ST0(t32, tcg_env);
                tcg_gen_qemu_st_i32(t32, s->A0,
                                    s->mem_index, MO_LEUL);
                gen_fpop();
                gen_fpu_clear_c1();
                tcg_gen_br(l_done);
                gen_set_label(l_empty);
                gen_helper_fst_empty_mem(tcg_env, s->A0,
                                         tcg_constant_i32(FST_EMPTY_I32),
                                         tcg_constant_i32(1));
                gen_set_label(l_done);
            }
            break;
        case 0x29: /* fisttpll */
            {
                TCGLabel *l_empty = gen_new_label();
                TCGLabel *l_done = gen_new_label();
                gen_brcond_st0_empty(l_empty);
                t64 = tcg_temp_new_i64();
                gen_helper_fisttll_ST0(t64, tcg_env);
                tcg_gen_qemu_st_i64(t64, s->A0,
                                    s->mem_index, MO_LEUQ);
                gen_fpop();
                gen_fpu_clear_c1();
                tcg_gen_br(l_done);
                gen_set_label(l_empty);
                gen_helper_fst_empty_mem(tcg_env, s->A0,
                                         tcg_constant_i32(FST_EMPTY_I64),
                                         tcg_constant_i32(1));
                gen_set_label(l_done);
            }
            break;
        case 0x39: /* fisttps */
            {
                TCGLabel *l_empty = gen_new_label();
                TCGLabel *l_done = gen_new_label();
                gen_brcond_st0_empty(l_empty);
                t32 = tcg_temp_new_i32();
                gen_helper_fistt_ST0(t32, tcg_env);
                tcg_gen_qemu_st_i32(t32, s->A0,
                                    s->mem_index, MO_LEUW);
                gen_fpop();
                gen_fpu_clear_c1();
                tcg_gen_br(l_done);
                gen_set_label(l_empty);
                gen_helper_fst_empty_mem(tcg_env, s->A0,
                                         tcg_constant_i32(FST_EMPTY_I16),
                                         tcg_constant_i32(1));
                gen_set_label(l_done);
            }
            break;

        case 0x0a: case 0x0b: /* fsts, fstps */
            {
                TCGLabel *l_empty = gen_new_label();
                TCGLabel *l_done = gen_new_label();
                bool do_pop = ((op & 7) == 3);
                gen_brcond_st0_empty(l_empty);
                gen_fsts_mem(s, do_pop);
                tcg_gen_br(l_done);
                gen_set_label(l_empty);
                gen_helper_fst_empty_mem(tcg_env, s->A0,
                                         tcg_constant_i32(FST_EMPTY_M32),
                                         tcg_constant_i32(do_pop));
                gen_set_label(l_done);
            }
            break;
        case 0x1a: case 0x1b: /* fistl, fistpl */
            {
                TCGLabel *l_empty = gen_new_label();
                TCGLabel *l_done = gen_new_label();
                bool do_pop = ((op & 7) == 3);
                gen_brcond_st0_empty(l_empty);
                t32 = tcg_temp_new_i32();
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
                if (tcg_x86_hx87_enabled()) {
                    tcg_gen_x86_hx87_to_i32(t32, TCG_X86_HX87_FISTL);
                } else
#endif
                {
                    gen_helper_fistl_ST0(t32, tcg_env);
                }
                tcg_gen_qemu_st_i32(t32, s->A0,
                                    s->mem_index, MO_LEUL);
                if (do_pop) {
                    gen_fpop();
                }
                tcg_gen_br(l_done);
                gen_set_label(l_empty);
                gen_helper_fst_empty_mem(tcg_env, s->A0,
                                         tcg_constant_i32(FST_EMPTY_I32),
                                         tcg_constant_i32(do_pop));
                gen_set_label(l_done);
            }
            break;
        case 0x2a: case 0x2b: /* fstl, fstpl */
            {
                TCGLabel *l_empty = gen_new_label();
                TCGLabel *l_done = gen_new_label();
                bool do_pop = ((op & 7) == 3);
                gen_brcond_st0_empty(l_empty);
                gen_fstl_mem(s, do_pop);
                tcg_gen_br(l_done);
                gen_set_label(l_empty);
                gen_helper_fst_empty_mem(tcg_env, s->A0,
                                         tcg_constant_i32(FST_EMPTY_M64),
                                         tcg_constant_i32(do_pop));
                gen_set_label(l_done);
            }
            break;

        case 0x3a: case 0x3b: /* fists, fistps */
            {
                TCGLabel *l_empty = gen_new_label();
                TCGLabel *l_done = gen_new_label();
                bool do_pop = ((op & 7) == 3);
                gen_brcond_st0_empty(l_empty);
                t32 = tcg_temp_new_i32();
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
                if (tcg_x86_hx87_enabled()) {
                    tcg_gen_x86_hx87_to_i32(t32, TCG_X86_HX87_FIST);
                } else
#endif
                {
                    gen_helper_fist_ST0(t32, tcg_env);
                }
                tcg_gen_qemu_st_i32(t32, s->A0,
                                    s->mem_index, MO_LEUW);
                if (do_pop) {
                    gen_fpop();
                }
                tcg_gen_br(l_done);
                gen_set_label(l_empty);
                gen_helper_fst_empty_mem(tcg_env, s->A0,
                                         tcg_constant_i32(FST_EMPTY_I16),
                                         tcg_constant_i32(do_pop));
                gen_set_label(l_done);
            }
            break;
        case 0x0c: /* fldenv mem */
            gen_helper_fldenv(tcg_env, s->A0,
                              tcg_constant_i32(s->dflag - 1));
            update_fip = update_fdp = false;
            break;
        case 0x0d: /* fldcw mem */
            t32 = tcg_temp_new_i32();
            tcg_gen_qemu_ld_i32(t32, s->A0,
                                s->mem_index, MO_LEUW);
            gen_helper_fldcw(tcg_env, t32);
            update_fip = update_fdp = false;
            break;
        case 0x0e: /* fnstenv mem */
            gen_helper_fstenv(tcg_env, s->A0,
                              tcg_constant_i32(s->dflag - 1));
            update_fip = update_fdp = false;
            break;
        case 0x0f: /* fnstcw mem */
            t32 = tcg_temp_new_i32();
            tcg_gen_ld16u_i32(t32, tcg_env, offsetof(CPUX86State, fpuc));
            tcg_gen_qemu_st_i32(t32, s->A0,
                                s->mem_index, MO_LEUW);
            update_fip = update_fdp = false;
            break;
        case 0x1d: /* fldt mem */
            gen_helper_fldt_ST0(tcg_env, s->A0);
            break;
        case 0x1f: /* fstpt mem */
            {
                TCGLabel *l_empty = gen_new_label();
                TCGLabel *l_done = gen_new_label();
                gen_brcond_st0_empty(l_empty);
                gen_helper_fstt_ST0(tcg_env, s->A0);
                gen_fpop();
                tcg_gen_br(l_done);
                gen_set_label(l_empty);
                gen_helper_fst_empty_mem(tcg_env, s->A0,
                                         tcg_constant_i32(FST_EMPTY_M80),
                                         tcg_constant_i32(1));
                gen_set_label(l_done);
            }
            break;
        case 0x2c: /* frstor mem */
            gen_helper_frstor(tcg_env, s->A0,
                              tcg_constant_i32(s->dflag - 1));
            update_fip = update_fdp = false;
            break;
        case 0x2e: /* fnsave mem */
            gen_helper_fsave(tcg_env, s->A0,
                             tcg_constant_i32(s->dflag - 1));
            update_fip = update_fdp = false;
            break;
        case 0x2f: /* fnstsw mem */
            t32 = tcg_temp_new_i32();
            gen_fnstsw(t32);
            tcg_gen_qemu_st_i32(t32, s->A0,
                                s->mem_index, MO_LEUW);
            update_fip = update_fdp = false;
            break;
        case 0x3c: /* fbld */
            gen_helper_fbld_ST0(tcg_env, s->A0);
            break;
        case 0x3e: /* fbstp */
            {
                TCGLabel *l_empty = gen_new_label();
                TCGLabel *l_done = gen_new_label();
                gen_brcond_st0_empty(l_empty);
                gen_helper_fbst_ST0(tcg_env, s->A0);
                gen_fpop();
                tcg_gen_br(l_done);
                gen_set_label(l_empty);
                gen_helper_fst_empty_mem(tcg_env, s->A0,
                                         tcg_constant_i32(FST_EMPTY_BCD),
                                         tcg_constant_i32(1));
                gen_set_label(l_done);
            }
            break;
        case 0x3d: /* fildll */
            t64 = tcg_temp_new_i64();
            tcg_gen_qemu_ld_i64(t64, s->A0,
                                s->mem_index, MO_LEUQ);
            gen_helper_fildll_ST0(tcg_env, t64);
            break;
        case 0x3f: /* fistpll */
            {
                TCGLabel *l_empty = gen_new_label();
                TCGLabel *l_done = gen_new_label();
                gen_brcond_st0_empty(l_empty);
                t64 = tcg_temp_new_i64();
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
                if (tcg_x86_hx87_enabled()) {
                    tcg_gen_x86_hx87_to_i64(t64, TCG_X86_HX87_FISTLL);
                } else
#endif
                {
                    gen_helper_fistll_ST0(t64, tcg_env);
                }
                tcg_gen_qemu_st_i64(t64, s->A0,
                                    s->mem_index, MO_LEUQ);
                gen_fpop();
                tcg_gen_br(l_done);
                gen_set_label(l_empty);
                gen_helper_fst_empty_mem(tcg_env, s->A0,
                                         tcg_constant_i32(FST_EMPTY_I64),
                                         tcg_constant_i32(1));
                gen_set_label(l_done);
            }
            break;
        default:
            goto illegal_op;
        }

        if (update_fdp) {
            int last_seg = s->override >= 0 ? s->override : decode->mem.def_seg;

            t32 = tcg_temp_new_i32();
            tcg_gen_ld_i32(t32, tcg_env,
                           offsetof(CPUX86State,
                                    segs[last_seg].selector));
            tcg_gen_st16_i32(t32, tcg_env,
                             offsetof(CPUX86State, fpds));
            tcg_gen_st_tl(last_addr, tcg_env,
                          offsetof(CPUX86State, fpdp));
        }
    } else {
        /* register float ops */
        int opreg = rm;
        TCGv_i32 t32;

        switch (op) {
        case 0x08: /* fld sti */
            gen_fld_STN(opreg);
            break;
        case 0x09: /* fxchg sti */
        case 0x29: /* fxchg4 sti, undocumented op */
        case 0x39: /* fxchg7 sti, undocumented op */
            gen_fxchg_ST0_STN(opreg);
            break;
        case 0x0a: /* grp d9/2 */
            switch (rm) {
            case 0: /* fnop */
                /*
                 * check exceptions (FreeBSD FPU probe)
                 * needs to be treated as I/O because of ferr_irq
                 */
                translator_io_start(&s->base);
                gen_fwait();
                update_fip = false;
                break;
            default:
                goto illegal_op;
            }
            break;
        case 0x0c: /* grp d9/4 */
            switch (rm) {
            case 0: /* fchs */
                gen_fchs_ST0();
                break;
            case 1: /* fabs */
                gen_fabs_ST0();
                break;
            case 4: /* ftst */
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
                if (tcg_x86_hx87_enabled()) {
                    tcg_gen_x86_hx87_op0(TCG_X86_HX87_FTST);
                } else
#endif
                {
                    gen_helper_ftst_ST0(tcg_env);
                }
                break;
            case 5: /* fxam */
                gen_helper_fxam_ST0(tcg_env);
                break;
            default:
                goto illegal_op;
            }
            break;
        case 0x0d: /* grp d9/5 */
            switch (rm) {
            case 0:
                gen_fld_const_ST0(0x8000000000000000ULL, 0x3fff);
                break;
            case 1:
                gen_helper_fldl2t_ST0(tcg_env);
                break;
            case 2:
                gen_helper_fldl2e_ST0(tcg_env);
                break;
            case 3:
                gen_helper_fldpi_ST0(tcg_env);
                break;
            case 4:
                gen_helper_fldlg2_ST0(tcg_env);
                break;
            case 5:
                gen_helper_fldln2_ST0(tcg_env);
                break;
            case 6:
                gen_fld_const_ST0(0, 0);
                break;
            default:
                goto illegal_op;
            }
            break;
        case 0x0e: /* grp d9/6 */
            switch (rm) {
            case 0: /* f2xm1 */
                gen_helper_f2xm1(tcg_env);
                break;
            case 1: /* fyl2x */
                gen_helper_fyl2x(tcg_env);
                break;
            case 2: /* fptan */
                gen_helper_fptan(tcg_env);
                break;
            case 3: /* fpatan */
                gen_helper_fpatan(tcg_env);
                break;
            case 4: /* fxtract */
                gen_helper_fxtract(tcg_env);
                break;
            case 5: /* fprem1 */
                gen_helper_fprem1(tcg_env);
                break;
            case 6: /* fdecstp */
                gen_helper_fdecstp(tcg_env);
                break;
            default:
            case 7: /* fincstp */
                gen_helper_fincstp(tcg_env);
                break;
            }
            break;
        case 0x0f: /* grp d9/7 */
            switch (rm) {
            case 0: /* fprem */
                gen_helper_fprem(tcg_env);
                break;
            case 1: /* fyl2xp1 */
                gen_helper_fyl2xp1(tcg_env);
                break;
            case 2: /* fsqrt */
                gen_helper_fsqrt(tcg_env);
                break;
            case 3: /* fsincos */
                gen_helper_fsincos(tcg_env);
                break;
            case 5: /* fscale */
                gen_helper_fscale(tcg_env);
                break;
            case 4: /* frndint */
                gen_helper_frndint(tcg_env);
                break;
            case 6: /* fsin */
                gen_helper_fsin(tcg_env);
                break;
            default:
            case 7: /* fcos */
                gen_helper_fcos(tcg_env);
                break;
            }
            break;
        case 0x00 ... 0x07: /* fxxx st, sti */
        case 0x22 ... 0x23: /* fcom2 and fcomp3, undocumented ops */
            gen_helper_fp_arith_ST0_STN(op & 7, opreg);
            break;
        case 0x32: /* fcomp5, undocumented op */
            gen_helper_fcomp_ST0_STN(tcg_env, tcg_constant_i32(opreg));
            break;

        case 0x20: case 0x21: case 0x24 ... 0x27: /* fxxx sti, st */
            gen_helper_fp_arith_STN_ST0(op & 7, opreg);
            break;
        case 0x30: case 0x31: case 0x34 ... 0x37: /* fxxxp sti, st */
            gen_helper_fp_arith_STN_ST0_pop(op & 7, opreg);
            break;
        case 0x15: /* da/5 */
            switch (rm) {
            case 1: /* fucompp */
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
                if (tcg_x86_hx87_enabled()) {
                    tcg_gen_x86_hx87_op0(TCG_X86_HX87_FUCOMPP);
                } else
#endif
                {
                    gen_helper_fucompp_ST0_ST1(tcg_env);
                }
                break;
            default:
                goto illegal_op;
            }
            break;
        case 0x1c:
            switch (rm) {
            case 0: /* feni (287 only, just do nop here) */
                break;
            case 1: /* fdisi (287 only, just do nop here) */
                break;
            case 2: /* fclex */
                gen_helper_fclex(tcg_env);
                update_fip = false;
                break;
            case 3: /* fninit */
                gen_helper_fninit(tcg_env);
                update_fip = false;
                break;
            case 4: /* fsetpm (287 only, just do nop here) */
                break;
            default:
                goto illegal_op;
            }
            break;
        case 0x1d: /* fucomi */
        case 0x3d: /* fucomip */
            if (!(s->cpuid_features & CPUID_CMOV)) {
                goto illegal_op;
            }
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
            if (tcg_x86_hx87_enabled()) {
                TCGv_i32 cc = tcg_temp_new_i32();
                tcg_gen_x86_hx87_fcomi(cc,
                    op >= 0x30 ? TCG_X86_HX87_FUCOMIP_ST0_STN
                               : TCG_X86_HX87_FUCOMI_ST0_STN,
                    opreg);
                tcg_gen_extu_i32_tl(cpu_cc_src, cc);
                set_cc_op(s, CC_OP_EFLAGS);
                break;
            }
#endif
            gen_update_cc_op(s);
            if (op >= 0x30) {
                gen_helper_fucomip_ST0_STN(tcg_env, tcg_constant_i32(opreg));
            } else {
                gen_helper_fucomi_ST0_STN(tcg_env, tcg_constant_i32(opreg));
            }
            assume_cc_op(s, CC_OP_EFLAGS);
            break;
        case 0x1e: /* fcomi */
        case 0x3e: /* fcomip */
            if (!(s->cpuid_features & CPUID_CMOV)) {
                goto illegal_op;
            }
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
            if (tcg_x86_hx87_enabled()) {
                TCGv_i32 cc = tcg_temp_new_i32();
                tcg_gen_x86_hx87_fcomi(cc,
                    op >= 0x30 ? TCG_X86_HX87_FCOMIP_ST0_STN
                               : TCG_X86_HX87_FCOMI_ST0_STN,
                    opreg);
                tcg_gen_extu_i32_tl(cpu_cc_src, cc);
                set_cc_op(s, CC_OP_EFLAGS);
                break;
            }
#endif
            gen_update_cc_op(s);
            if (op >= 0x30) {
                gen_helper_fcomip_ST0_STN(tcg_env, tcg_constant_i32(opreg));
            } else {
                gen_helper_fcomi_ST0_STN(tcg_env, tcg_constant_i32(opreg));
            }
            assume_cc_op(s, CC_OP_EFLAGS);
            break;
        case 0x28: /* ffree sti */
        case 0x38: /* ffreep sti, undocumented op */
            gen_helper_ffree_STN(tcg_env, tcg_constant_i32(opreg));
            if (op >= 0x30) {
                gen_fpop();
            }
            break;
        case 0x2a: /* fst sti */
        case 0x2b: /* fstp sti */
        case 0x0b: /* fstp1 sti, undocumented op */
        case 0x3a: /* fstp8 sti, undocumented op */
        case 0x3b: /* fstp9 sti, undocumented op */
            gen_fst_STN_ST0(opreg, op != 0x2a);
            break;
        case 0x2c: /* fucom st(i) */
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
            if (tcg_x86_hx87_enabled()) {
                tcg_gen_x86_hx87_reg(TCG_X86_HX87_FUCOM_ST0_STN, opreg);
            } else
#endif
            {
                gen_helper_fucom_ST0_STN(tcg_env, tcg_constant_i32(opreg));
            }
            break;
        case 0x2d: /* fucomp st(i) */
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
            if (tcg_x86_hx87_enabled()) {
                tcg_gen_x86_hx87_reg(TCG_X86_HX87_FUCOMP_ST0_STN, opreg);
            } else
#endif
            {
                gen_helper_fucomp_ST0_STN(tcg_env, tcg_constant_i32(opreg));
            }
            break;
        case 0x33: /* de/3 */
	    /*
	     * TODO: does 0x32 also have the same limitation of requiring
	     * rm == 1?  If so, worth bundling it here and switch the fcom
	     * helper to gen_helper_fp_arith_ST0_FT0(op & 7).
	     */
            switch (rm) {
            case 1: /* fcompp */
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
                if (tcg_x86_hx87_enabled()) {
                    tcg_gen_x86_hx87_op0(TCG_X86_HX87_FCOMPP);
                } else
#endif
                {
                    gen_helper_fcompp_ST0_ST1(tcg_env);
                }
                break;
            default:
                goto illegal_op;
            }
            break;
        case 0x3c: /* df/4 */
            switch (rm) {
            case 0:
                t32 = tcg_temp_new_i32();
                gen_fnstsw(t32);
                tcg_gen_extu_i32_tl(s->T0, t32);
                gen_op_mov_reg_v(s, MO_16, R_EAX, s->T0);
                break;
            default:
                goto illegal_op;
            }
            break;
        case 0x10 ... 0x13: /* fcmovxx */
        case 0x18 ... 0x1b:
            {
                int op1;
                static const uint8_t fcmov_cc[8] = {
                    (JCC_B << 1),
                    (JCC_Z << 1),
                    (JCC_BE << 1),
                    (JCC_P << 1),
                };

                if (!(s->cpuid_features & CPUID_CMOV)) {
                    goto illegal_op;
                }
                op1 = fcmov_cc[op & 3] | (((op >> 3) & 1) ^ 1);
                gen_fcmov_ST0_STN(s, op1, opreg);
            }
            break;
        default:
            goto illegal_op;
        }
    }

    if (update_fip) {
        TCGv_i32 t32 = tcg_temp_new_i32();
        tcg_gen_ld_i32(t32, tcg_env,
                       offsetof(CPUX86State, segs[R_CS].selector));
        tcg_gen_st16_i32(t32, tcg_env,
                         offsetof(CPUX86State, fpcs));
        tcg_gen_st_tl(eip_cur_tl(s),
                      tcg_env, offsetof(CPUX86State, fpip));
    }
    return;

 illegal_op:
    gen_illegal_opcode(s);
}

static void gen_multi0F(DisasContext *s, X86DecodedInsn *decode)
{
    int prefixes = s->prefix;
    MemOp dflag = s->dflag;
    int b = decode->b + 0x100;
    int modrm = s->modrm;
    MemOp ot;
    int reg, rm, mod, op;
    TCGv_i32 t32;
    TCGv_i64 t64;

    /* now check op code */
    switch (b) {
    case 0x1c7: /* RDSEED, RDPID with f3 prefix */
        mod = (modrm >> 6) & 3;
        switch ((modrm >> 3) & 7) {
        case 7:
            if (mod != 3 ||
                (s->prefix & PREFIX_REPNZ)) {
                goto illegal_op;
            }
            if (s->prefix & PREFIX_REPZ) {
                if (!(s->cpuid_7_0_ecx_features & CPUID_7_0_ECX_RDPID)) {
                    goto illegal_op;
                }
                gen_helper_rdpid(s->T0, tcg_env);
                rm = (modrm & 7) | REX_B(s);
                gen_op_mov_reg_v(s, dflag, rm, s->T0);
                break;
            } else {
                if (!(s->cpuid_7_0_ebx_features & CPUID_7_0_EBX_RDSEED)) {
                    goto illegal_op;
                }
                goto do_rdrand;
            }

        case 6: /* RDRAND */
            if (mod != 3 ||
                (s->prefix & (PREFIX_REPZ | PREFIX_REPNZ)) ||
                !(s->cpuid_ext_features & CPUID_EXT_RDRAND)) {
                goto illegal_op;
            }
        do_rdrand:
            translator_io_start(&s->base);
            gen_helper_rdrand(s->T0, tcg_env);
            rm = (modrm & 7) | REX_B(s);
            gen_op_mov_reg_v(s, dflag, rm, s->T0);
            assume_cc_op(s, CC_OP_EFLAGS);
            break;

        default:
            goto illegal_op;
        }
        break;

    case 0x100:
        mod = (modrm >> 6) & 3;
        op = (modrm >> 3) & 7;
        switch(op) {
        case 0: /* sldt */
            if (!PE(s) || VM86(s))
                goto illegal_op;
            if (s->flags & HF_UMIP_MASK && !check_cpl0(s)) {
                break;
            }
            gen_svm_check_intercept(s, SVM_EXIT_LDTR_READ);
            tcg_gen_ld32u_tl(s->T0, tcg_env,
                             offsetof(CPUX86State, ldt.selector));
            ot = mod == 3 ? dflag : MO_16;
            gen_st_modrm(s, decode, ot);
            break;
        case 2: /* lldt */
            if (!PE(s) || VM86(s))
                goto illegal_op;
            if (check_cpl0(s)) {
                t32 = tcg_temp_new_i32();
                gen_svm_check_intercept(s, SVM_EXIT_LDTR_WRITE);
                gen_ld_modrm(s, decode, MO_16);
                tcg_gen_trunc_tl_i32(t32, s->T0);
                gen_helper_lldt(tcg_env, t32);
            }
            break;
        case 1: /* str */
            if (!PE(s) || VM86(s))
                goto illegal_op;
            if (s->flags & HF_UMIP_MASK && !check_cpl0(s)) {
                break;
            }
            gen_svm_check_intercept(s, SVM_EXIT_TR_READ);
            tcg_gen_ld32u_tl(s->T0, tcg_env,
                             offsetof(CPUX86State, tr.selector));
            ot = mod == 3 ? dflag : MO_16;
            gen_st_modrm(s, decode, ot);
            break;
        case 3: /* ltr */
            if (!PE(s) || VM86(s))
                goto illegal_op;
            if (check_cpl0(s)) {
                t32 = tcg_temp_new_i32();
                gen_svm_check_intercept(s, SVM_EXIT_TR_WRITE);
                gen_ld_modrm(s, decode, MO_16);
                tcg_gen_trunc_tl_i32(t32, s->T0);
                gen_helper_ltr(tcg_env, t32);
            }
            break;
        case 4: /* verr */
        case 5: /* verw */
            if (!PE(s) || VM86(s))
                goto illegal_op;
            gen_ld_modrm(s, decode, MO_16);
            gen_update_cc_op(s);
            if (op == 4) {
                gen_helper_verr(tcg_env, s->T0);
            } else {
                gen_helper_verw(tcg_env, s->T0);
            }
            assume_cc_op(s, CC_OP_EFLAGS);
            break;
        default:
            goto illegal_op;
        }
        break;

    case 0x101:
        switch (modrm) {
        CASE_MODRM_MEM_OP(0): /* sgdt */
            if (s->flags & HF_UMIP_MASK && !check_cpl0(s)) {
                break;
            }
            gen_svm_check_intercept(s, SVM_EXIT_GDTR_READ);
            gen_lea_modrm(s, decode);
            tcg_gen_ld32u_tl(s->T0,
                             tcg_env, offsetof(CPUX86State, gdt.limit));
            gen_op_st_v(s, MO_16, s->T0, s->A0);
            gen_add_A0_im(s, 2);
            tcg_gen_ld_tl(s->T0, tcg_env, offsetof(CPUX86State, gdt.base));
            /*
             * NB: Despite a confusing description in Intel CPU documentation,
             *     all 32-bits are written regardless of operand size.
             */
            gen_op_st_v_ac2(s, CODE64(s) + MO_32, s->T0, s->A0);
            break;

        case 0xc8: /* monitor */
            if (!(s->cpuid_ext_features & CPUID_EXT_MONITOR) || CPL(s) != 0) {
                goto illegal_op;
            }
            gen_update_cc_op(s);
            gen_update_eip_cur(s);
            gen_lea_v_seg(s, cpu_regs[R_EAX], R_DS, s->override);
            gen_helper_monitor(tcg_env, s->A0);
            break;

        case 0xc9: /* mwait */
            if (!(s->cpuid_ext_features & CPUID_EXT_MONITOR) || CPL(s) != 0) {
                goto illegal_op;
            }
            gen_update_cc_op(s);
            gen_update_eip_cur(s);
            gen_helper_mwait(tcg_env, cur_insn_len_i32(s));
            s->base.is_jmp = DISAS_NORETURN;
            break;

        case 0xca: /* clac */
            if (!(s->cpuid_7_0_ebx_features & CPUID_7_0_EBX_SMAP)
                || CPL(s) != 0) {
                goto illegal_op;
            }
            gen_reset_eflags(s, AC_MASK);
            s->base.is_jmp = DISAS_EOB_NEXT;
            break;

        case 0xcb: /* stac */
            if (!(s->cpuid_7_0_ebx_features & CPUID_7_0_EBX_SMAP)
                || CPL(s) != 0) {
                goto illegal_op;
            }
            gen_set_eflags(s, AC_MASK);
            s->base.is_jmp = DISAS_EOB_NEXT;
            break;

        CASE_MODRM_MEM_OP(1): /* sidt */
            if (s->flags & HF_UMIP_MASK && !check_cpl0(s)) {
                break;
            }
            gen_svm_check_intercept(s, SVM_EXIT_IDTR_READ);
            gen_lea_modrm(s, decode);
            tcg_gen_ld32u_tl(s->T0, tcg_env, offsetof(CPUX86State, idt.limit));
            gen_op_st_v(s, MO_16, s->T0, s->A0);
            gen_add_A0_im(s, 2);
            tcg_gen_ld_tl(s->T0, tcg_env, offsetof(CPUX86State, idt.base));
            /*
             * NB: Despite a confusing description in Intel CPU documentation,
             *     all 32-bits are written regardless of operand size.
             */
            gen_op_st_v_ac2(s, CODE64(s) + MO_32, s->T0, s->A0);
            break;

        case 0xd0: /* xgetbv */
            if ((s->cpuid_ext_features & CPUID_EXT_XSAVE) == 0
                || (s->prefix & (PREFIX_DATA | PREFIX_REPZ | PREFIX_REPNZ))) {
                goto illegal_op;
            }
            t32 = tcg_temp_new_i32();
            t64 = tcg_temp_new_i64();
            tcg_gen_trunc_tl_i32(t32, cpu_regs[R_ECX]);
            gen_helper_xgetbv(t64, tcg_env, t32);
            tcg_gen_extr_i64_tl(cpu_regs[R_EAX], cpu_regs[R_EDX], t64);
            break;

        case 0xd1: /* xsetbv */
            if ((s->cpuid_ext_features & CPUID_EXT_XSAVE) == 0
                || (s->prefix & (PREFIX_DATA | PREFIX_REPZ | PREFIX_REPNZ))) {
                goto illegal_op;
            }
            gen_svm_check_intercept(s, SVM_EXIT_XSETBV);
            if (!check_cpl0(s)) {
                break;
            }
            t32 = tcg_temp_new_i32();
            t64 = tcg_temp_new_i64();
            tcg_gen_concat_tl_i64(t64, cpu_regs[R_EAX],
                                  cpu_regs[R_EDX]);
            tcg_gen_trunc_tl_i32(t32, cpu_regs[R_ECX]);
            gen_helper_xsetbv(tcg_env, t32, t64);
            /* End TB because translation flags may change.  */
            s->base.is_jmp = DISAS_EOB_NEXT;
            break;

        case 0xd8: /* VMRUN */
            if (!SVME(s) || !PE(s)) {
                goto illegal_op;
            }
            if (!check_cpl0(s)) {
                break;
            }
            gen_update_cc_op(s);
            gen_update_eip_cur(s);
            /*
             * Reloads INHIBIT_IRQ mask as well as TF and RF with guest state.
             * The usual gen_eob() handling is performed on vmexit after
             * host state is reloaded.
             */
            gen_helper_vmrun(tcg_env, tcg_constant_i32(s->aflag - 1),
                             cur_insn_len_i32(s));
            tcg_gen_exit_tb(NULL, 0);
            s->base.is_jmp = DISAS_NORETURN;
            break;

        case 0xd9: /* VMMCALL */
            if (!SVME(s)) {
                goto illegal_op;
            }
            gen_update_cc_op(s);
            gen_update_eip_cur(s);
            gen_helper_vmmcall(tcg_env);
            break;

        case 0xda: /* VMLOAD */
            if (!SVME(s) || !PE(s)) {
                goto illegal_op;
            }
            if (!check_cpl0(s)) {
                break;
            }
            gen_update_cc_op(s);
            gen_update_eip_cur(s);
            gen_helper_vmload(tcg_env, tcg_constant_i32(s->aflag - 1));
            break;

        case 0xdb: /* VMSAVE */
            if (!SVME(s) || !PE(s)) {
                goto illegal_op;
            }
            if (!check_cpl0(s)) {
                break;
            }
            gen_update_cc_op(s);
            gen_update_eip_cur(s);
            gen_helper_vmsave(tcg_env, tcg_constant_i32(s->aflag - 1));
            break;

        case 0xdc: /* STGI */
            if ((!SVME(s) && !(s->cpuid_ext3_features & CPUID_EXT3_SKINIT))
                || !PE(s)) {
                goto illegal_op;
            }
            if (!check_cpl0(s)) {
                break;
            }
            gen_update_cc_op(s);
            gen_helper_stgi(tcg_env);
            s->base.is_jmp = DISAS_EOB_NEXT;
            break;

        case 0xdd: /* CLGI */
            if (!SVME(s) || !PE(s)) {
                goto illegal_op;
            }
            if (!check_cpl0(s)) {
                break;
            }
            gen_update_cc_op(s);
            gen_update_eip_cur(s);
            gen_helper_clgi(tcg_env);
            break;

        case 0xde: /* SKINIT */
            if ((!SVME(s) && !(s->cpuid_ext3_features & CPUID_EXT3_SKINIT))
                || !PE(s)) {
                goto illegal_op;
            }
            gen_svm_check_intercept(s, SVM_EXIT_SKINIT);
            /* If not intercepted, not implemented -- raise #UD. */
            goto illegal_op;

        case 0xdf: /* INVLPGA */
            if (!SVME(s) || !PE(s)) {
                goto illegal_op;
            }
            if (!check_cpl0(s)) {
                break;
            }
            gen_svm_check_intercept(s, SVM_EXIT_INVLPGA);
            if (s->aflag == MO_64) {
                tcg_gen_mov_tl(s->A0, cpu_regs[R_EAX]);
            } else {
                tcg_gen_ext32u_tl(s->A0, cpu_regs[R_EAX]);
            }
            gen_helper_flush_page(tcg_env, s->A0);
            s->base.is_jmp = DISAS_EOB_NEXT;
            break;

        CASE_MODRM_MEM_OP(2): /* lgdt */
            if (!check_cpl0(s)) {
                break;
            }
            gen_svm_check_intercept(s, SVM_EXIT_GDTR_WRITE);
            gen_lea_modrm(s, decode);
            gen_op_ld_v(s, MO_16, s->T1, s->A0);
            gen_add_A0_im(s, 2);
            gen_op_ld_v(s, CODE64(s) + MO_32, s->T0, s->A0);
            if (dflag == MO_16) {
                tcg_gen_andi_tl(s->T0, s->T0, 0xffffff);
            }
            tcg_gen_st_tl(s->T0, tcg_env, offsetof(CPUX86State, gdt.base));
            tcg_gen_st32_tl(s->T1, tcg_env, offsetof(CPUX86State, gdt.limit));
            break;

        CASE_MODRM_MEM_OP(3): /* lidt */
            if (!check_cpl0(s)) {
                break;
            }
            gen_svm_check_intercept(s, SVM_EXIT_IDTR_WRITE);
            gen_lea_modrm(s, decode);
            gen_op_ld_v(s, MO_16, s->T1, s->A0);
            gen_add_A0_im(s, 2);
            gen_op_ld_v(s, CODE64(s) + MO_32, s->T0, s->A0);
            if (dflag == MO_16) {
                tcg_gen_andi_tl(s->T0, s->T0, 0xffffff);
            }
            tcg_gen_st_tl(s->T0, tcg_env, offsetof(CPUX86State, idt.base));
            tcg_gen_st32_tl(s->T1, tcg_env, offsetof(CPUX86State, idt.limit));
            break;

        CASE_MODRM_OP(4): /* smsw */
            if (s->flags & HF_UMIP_MASK && !check_cpl0(s)) {
                break;
            }
            gen_svm_check_intercept(s, SVM_EXIT_READ_CR0);
            tcg_gen_ld_tl(s->T0, tcg_env, offsetof(CPUX86State, cr[0]));
            /*
             * In 32-bit mode, the higher 16 bits of the destination
             * register are undefined.  In practice CR0[31:0] is stored
             * just like in 64-bit mode.
             */
            mod = (modrm >> 6) & 3;
            ot = (mod != 3 ? MO_16 : s->dflag);
            gen_st_modrm(s, decode, ot);
            break;
        case 0xee: /* rdpkru */
            if (s->prefix & (PREFIX_DATA | PREFIX_REPZ | PREFIX_REPNZ)) {
                goto illegal_op;
            }
            t32 = tcg_temp_new_i32();
            t64 = tcg_temp_new_i64();
            tcg_gen_trunc_tl_i32(t32, cpu_regs[R_ECX]);
            gen_helper_rdpkru(t64, tcg_env, t32);
            tcg_gen_extr_i64_tl(cpu_regs[R_EAX], cpu_regs[R_EDX], t64);
            break;
        case 0xef: /* wrpkru */
            if (s->prefix & (PREFIX_DATA | PREFIX_REPZ | PREFIX_REPNZ)) {
                goto illegal_op;
            }
            t32 = tcg_temp_new_i32();
            t64 = tcg_temp_new_i64();
            tcg_gen_concat_tl_i64(t64, cpu_regs[R_EAX],
                                  cpu_regs[R_EDX]);
            tcg_gen_trunc_tl_i32(t32, cpu_regs[R_ECX]);
            gen_helper_wrpkru(tcg_env, t32, t64);
            break;

        CASE_MODRM_OP(6): /* lmsw */
            if (!check_cpl0(s)) {
                break;
            }
            gen_svm_check_intercept(s, SVM_EXIT_WRITE_CR0);
            gen_ld_modrm(s, decode, MO_16);
            /*
             * Only the 4 lower bits of CR0 are modified.
             * PE cannot be set to zero if already set to one.
             */
            tcg_gen_ld_tl(s->T1, tcg_env, offsetof(CPUX86State, cr[0]));
            tcg_gen_andi_tl(s->T0, s->T0, 0xf);
            tcg_gen_andi_tl(s->T1, s->T1, ~0xe);
            tcg_gen_or_tl(s->T0, s->T0, s->T1);
            gen_helper_write_crN(tcg_env, tcg_constant_i32(0), s->T0);
            s->base.is_jmp = DISAS_EOB_NEXT;
            break;

        CASE_MODRM_MEM_OP(7): /* invlpg */
            if (!check_cpl0(s)) {
                break;
            }
            gen_svm_check_intercept(s, SVM_EXIT_INVLPG);
            gen_lea_modrm(s, decode);
            gen_helper_flush_page(tcg_env, s->A0);
            s->base.is_jmp = DISAS_EOB_NEXT;
            break;

        case 0xf8: /* swapgs */
#ifdef TARGET_X86_64
            if (CODE64(s)) {
                if (check_cpl0(s)) {
                    tcg_gen_mov_tl(s->T0, cpu_seg_base[R_GS]);
                    tcg_gen_ld_tl(cpu_seg_base[R_GS], tcg_env,
                                  offsetof(CPUX86State, kernelgsbase));
                    tcg_gen_st_tl(s->T0, tcg_env,
                                  offsetof(CPUX86State, kernelgsbase));
                }
                break;
            }
#endif
            goto illegal_op;

        case 0xf9: /* rdtscp */
            if (!(s->cpuid_ext2_features & CPUID_EXT2_RDTSCP)) {
                goto illegal_op;
            }
            gen_update_cc_op(s);
            gen_update_eip_cur(s);
            translator_io_start(&s->base);
            gen_helper_rdtsc(tcg_env);
            gen_helper_rdpid(s->T0, tcg_env);
            gen_op_mov_reg_v(s, dflag, R_ECX, s->T0);
            break;

        default:
            goto illegal_op;
        }
        break;

    case 0x11a:
        if (s->flags & HF_MPX_EN_MASK) {
            mod = (modrm >> 6) & 3;
            reg = ((modrm >> 3) & 7) | REX_R(s);
            if (prefixes & PREFIX_REPZ) {
                /* bndcl */
                if (reg >= 4
                    || s->aflag == MO_16) {
                    goto illegal_op;
                }
                gen_bndck(s, decode, TCG_COND_LTU, cpu_bndl[reg]);
            } else if (prefixes & PREFIX_REPNZ) {
                /* bndcu */
                if (reg >= 4
                    || s->aflag == MO_16) {
                    goto illegal_op;
                }
                TCGv_i64 notu = tcg_temp_new_i64();
                tcg_gen_not_i64(notu, cpu_bndu[reg]);
                gen_bndck(s, decode, TCG_COND_GTU, notu);
            } else if (prefixes & PREFIX_DATA) {
                /* bndmov -- from reg/mem */
                if (reg >= 4 || s->aflag == MO_16) {
                    goto illegal_op;
                }
                if (mod == 3) {
                    int reg2 = (modrm & 7) | REX_B(s);
                    if (reg2 >= 4) {
                        goto illegal_op;
                    }
                    if (s->flags & HF_MPX_IU_MASK) {
                        tcg_gen_mov_i64(cpu_bndl[reg], cpu_bndl[reg2]);
                        tcg_gen_mov_i64(cpu_bndu[reg], cpu_bndu[reg2]);
                    }
                } else {
                    gen_lea_modrm(s, decode);
                    if (CODE64(s)) {
                        tcg_gen_qemu_ld_i64(cpu_bndl[reg], s->A0,
                                            s->mem_index, MO_LEUQ);
                        tcg_gen_addi_tl(s->A0, s->A0, 8);
                        tcg_gen_qemu_ld_i64(cpu_bndu[reg], s->A0,
                                            s->mem_index, MO_LEUQ);
                    } else {
                        tcg_gen_qemu_ld_i64(cpu_bndl[reg], s->A0,
                                            s->mem_index, MO_LEUL);
                        tcg_gen_addi_tl(s->A0, s->A0, 4);
                        tcg_gen_qemu_ld_i64(cpu_bndu[reg], s->A0,
                                            s->mem_index, MO_LEUL);
                    }
                    /* bnd registers are now in-use */
                    gen_set_hflag(s, HF_MPX_IU_MASK);
                }
            } else if (mod != 3) {
                /* bndldx */
                AddressParts a = decode->mem;
                if (reg >= 4
                    || s->aflag == MO_16
                    || a.base < -1) {
                    goto illegal_op;
                }
                if (a.base >= 0) {
                    tcg_gen_addi_tl(s->A0, cpu_regs[a.base], a.disp);
                } else {
                    tcg_gen_movi_tl(s->A0, 0);
                }
                gen_lea_v_seg(s, s->A0, a.def_seg, s->override);
                if (a.index >= 0) {
                    tcg_gen_mov_tl(s->T0, cpu_regs[a.index]);
                } else {
                    tcg_gen_movi_tl(s->T0, 0);
                }
                if (CODE64(s)) {
                    gen_helper_bndldx64(cpu_bndl[reg], tcg_env, s->A0, s->T0);
                    tcg_gen_ld_i64(cpu_bndu[reg], tcg_env,
                                   offsetof(CPUX86State, mmx_t0.MMX_Q(0)));
                } else {
                    gen_helper_bndldx32(cpu_bndu[reg], tcg_env, s->A0, s->T0);
                    tcg_gen_ext32u_i64(cpu_bndl[reg], cpu_bndu[reg]);
                    tcg_gen_shri_i64(cpu_bndu[reg], cpu_bndu[reg], 32);
                }
                gen_set_hflag(s, HF_MPX_IU_MASK);
            }
        }
        break;
    case 0x11b:
        if (s->flags & HF_MPX_EN_MASK) {
            mod = (modrm >> 6) & 3;
            reg = ((modrm >> 3) & 7) | REX_R(s);
            if (mod != 3 && (prefixes & PREFIX_REPZ)) {
                /* bndmk */
                if (reg >= 4
                    || s->aflag == MO_16) {
                    goto illegal_op;
                }
                AddressParts a = decode->mem;
                if (a.base >= 0) {
                    tcg_gen_extu_tl_i64(cpu_bndl[reg], cpu_regs[a.base]);
                    if (!CODE64(s)) {
                        tcg_gen_ext32u_i64(cpu_bndl[reg], cpu_bndl[reg]);
                    }
                } else if (a.base == -1) {
                    /* no base register has lower bound of 0 */
                    tcg_gen_movi_i64(cpu_bndl[reg], 0);
                } else {
                    /* rip-relative generates #ud */
                    goto illegal_op;
                }
                tcg_gen_not_tl(s->A0, gen_lea_modrm_1(s, decode->mem, false));
                if (!CODE64(s)) {
                    tcg_gen_ext32u_tl(s->A0, s->A0);
                }
                tcg_gen_extu_tl_i64(cpu_bndu[reg], s->A0);
                /* bnd registers are now in-use */
                gen_set_hflag(s, HF_MPX_IU_MASK);
                break;
            } else if (prefixes & PREFIX_REPNZ) {
                /* bndcn */
                if (reg >= 4
                    || s->aflag == MO_16) {
                    goto illegal_op;
                }
                gen_bndck(s, decode, TCG_COND_GTU, cpu_bndu[reg]);
            } else if (prefixes & PREFIX_DATA) {
                /* bndmov -- to reg/mem */
                if (reg >= 4 || s->aflag == MO_16) {
                    goto illegal_op;
                }
                if (mod == 3) {
                    int reg2 = (modrm & 7) | REX_B(s);
                    if (reg2 >= 4) {
                        goto illegal_op;
                    }
                    if (s->flags & HF_MPX_IU_MASK) {
                        tcg_gen_mov_i64(cpu_bndl[reg2], cpu_bndl[reg]);
                        tcg_gen_mov_i64(cpu_bndu[reg2], cpu_bndu[reg]);
                    }
                } else {
                    gen_lea_modrm(s, decode);
                    if (CODE64(s)) {
                        tcg_gen_qemu_st_i64(cpu_bndl[reg], s->A0,
                                            s->mem_index, MO_LEUQ);
                        tcg_gen_addi_tl(s->A0, s->A0, 8);
                        tcg_gen_qemu_st_i64(cpu_bndu[reg], s->A0,
                                            s->mem_index, MO_LEUQ);
                    } else {
                        tcg_gen_qemu_st_i64(cpu_bndl[reg], s->A0,
                                            s->mem_index, MO_LEUL);
                        tcg_gen_addi_tl(s->A0, s->A0, 4);
                        tcg_gen_qemu_st_i64(cpu_bndu[reg], s->A0,
                                            s->mem_index, MO_LEUL);
                    }
                }
            } else if (mod != 3) {
                /* bndstx */
                AddressParts a = decode->mem;
                if (reg >= 4
                    || s->aflag == MO_16
                    || a.base < -1) {
                    goto illegal_op;
                }
                if (a.base >= 0) {
                    tcg_gen_addi_tl(s->A0, cpu_regs[a.base], a.disp);
                } else {
                    tcg_gen_movi_tl(s->A0, 0);
                }
                gen_lea_v_seg(s, s->A0, a.def_seg, s->override);
                if (a.index >= 0) {
                    tcg_gen_mov_tl(s->T0, cpu_regs[a.index]);
                } else {
                    tcg_gen_movi_tl(s->T0, 0);
                }
                if (CODE64(s)) {
                    gen_helper_bndstx64(tcg_env, s->A0, s->T0,
                                        cpu_bndl[reg], cpu_bndu[reg]);
                } else {
                    gen_helper_bndstx32(tcg_env, s->A0, s->T0,
                                        cpu_bndl[reg], cpu_bndu[reg]);
                }
            }
        }
        break;
    default:
        g_assert_not_reached();
    }
    return;
 illegal_op:
    gen_illegal_opcode(s);
}

#include "decode-new.c.inc"

void tcg_x86_init(void)
{
    static const char reg_names[CPU_NB_EREGS][4] = {
#ifdef TARGET_X86_64
        [R_EAX] = "rax",
        [R_EBX] = "rbx",
        [R_ECX] = "rcx",
        [R_EDX] = "rdx",
        [R_ESI] = "rsi",
        [R_EDI] = "rdi",
        [R_EBP] = "rbp",
        [R_ESP] = "rsp",
        [8]  = "r8",
        [9]  = "r9",
        [10] = "r10",
        [11] = "r11",
        [12] = "r12",
        [13] = "r13",
        [14] = "r14",
        [15] = "r15",
        [16] = "r16",
        [17] = "r17",
        [18] = "r18",
        [19] = "r19",
        [20] = "r20",
        [21] = "r21",
        [22] = "r22",
        [23] = "r23",
        [24] = "r24",
        [25] = "r25",
        [26] = "r26",
        [27] = "r27",
        [28] = "r28",
        [29] = "r29",
        [30] = "r30",
        [31] = "r31",
#else
        [R_EAX] = "eax",
        [R_EBX] = "ebx",
        [R_ECX] = "ecx",
        [R_EDX] = "edx",
        [R_ESI] = "esi",
        [R_EDI] = "edi",
        [R_EBP] = "ebp",
        [R_ESP] = "esp",
#endif
    };
    static const char eip_name[] = {
#ifdef TARGET_X86_64
        "rip"
#else
        "eip"
#endif
    };
    static const char seg_base_names[6][8] = {
        [R_CS] = "cs_base",
        [R_DS] = "ds_base",
        [R_ES] = "es_base",
        [R_FS] = "fs_base",
        [R_GS] = "gs_base",
        [R_SS] = "ss_base",
    };
    static const char bnd_regl_names[4][8] = {
        "bnd0_lb", "bnd1_lb", "bnd2_lb", "bnd3_lb"
    };
    static const char bnd_regu_names[4][8] = {
        "bnd0_ub", "bnd1_ub", "bnd2_ub", "bnd3_ub"
    };
    int i;

    cpu_cc_op = tcg_global_mem_new_i32(tcg_env,
                                       offsetof(CPUX86State, cc_op), "cc_op");
    cpu_cc_dst = tcg_global_mem_new(tcg_env, offsetof(CPUX86State, cc_dst),
                                    "cc_dst");
    cpu_cc_src = tcg_global_mem_new(tcg_env, offsetof(CPUX86State, cc_src),
                                    "cc_src");
    cpu_cc_src2 = tcg_global_mem_new(tcg_env, offsetof(CPUX86State, cc_src2),
                                     "cc_src2");
    cpu_eip = tcg_global_mem_new(tcg_env, offsetof(CPUX86State, eip), eip_name);

    for (i = 0; i < CPU_NB_EREGS; ++i) {
        cpu_regs[i] = tcg_global_mem_new(tcg_env,
                                         offsetof(CPUX86State, regs[i]),
                                         reg_names[i]);
    }

    for (i = 0; i < 6; ++i) {
        cpu_seg_base[i]
            = tcg_global_mem_new(tcg_env,
                                 offsetof(CPUX86State, segs[i].base),
                                 seg_base_names[i]);
    }

    for (i = 0; i < 4; ++i) {
        cpu_bndl[i]
            = tcg_global_mem_new_i64(tcg_env,
                                     offsetof(CPUX86State, bnd_regs[i].lb),
                                     bnd_regl_names[i]);
        cpu_bndu[i]
            = tcg_global_mem_new_i64(tcg_env,
                                     offsetof(CPUX86State, bnd_regs[i].ub),
                                     bnd_regu_names[i]);
    }

#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
    if (x86_hx87_jit_enabled()) {
        TCGX86Hx87Config hx87_cfg = {
            .ofs_hx87_sw_dirty = offsetof(CPUX86State, hx87_sw_dirty),
            .ofs_hx87_live_depth = offsetof(CPUX86State, hx87_live_depth),
            .ofs_hx87_c1_in_host = offsetof(CPUX86State, hx87_c1_in_host),
            .ofs_hx87_scratch = offsetof(CPUX86State, hx87_scratch),
            .ofs_fpstt = offsetof(CPUX86State, fpstt),
            .ofs_fpus = offsetof(CPUX86State, fpus),
            .ofs_fpregs = offsetof(CPUX86State, fpregs),
            .ofs_fptags = offsetof(CPUX86State, fptags),
            .ofs_cc_src = offsetof(CPUX86State, cc_src),
            .ofs_jit_fast_hits = offsetof(CPUX86State, fp_hx87_jit_fast_hits),
            .live_prepare_helper = (void *)x86_hx87_live_prepare_cold,
            .helpers = {
                [TCG_X86_HX87_FADDS] = (void *)HELPER(fadds_ST0),
                [TCG_X86_HX87_FMULS] = (void *)HELPER(fmuls_ST0),
                [TCG_X86_HX87_FSUBS] = (void *)HELPER(fsubs_ST0),
                [TCG_X86_HX87_FSUBRS] = (void *)HELPER(fsubrs_ST0),
                [TCG_X86_HX87_FDIVS] = (void *)HELPER(fdivs_ST0),
                [TCG_X86_HX87_FDIVRS] = (void *)HELPER(fdivrs_ST0),
                [TCG_X86_HX87_FADDL] = (void *)HELPER(faddl_ST0),
                [TCG_X86_HX87_FMULL] = (void *)HELPER(fmull_ST0),
                [TCG_X86_HX87_FSUBL] = (void *)HELPER(fsubl_ST0),
                [TCG_X86_HX87_FSUBRL] = (void *)HELPER(fsubrl_ST0),
                [TCG_X86_HX87_FDIVL] = (void *)HELPER(fdivl_ST0),
                [TCG_X86_HX87_FDIVRL] = (void *)HELPER(fdivrl_ST0),
                [TCG_X86_HX87_FADD_ST0_STN] = (void *)HELPER(fadd_ST0_STN),
                [TCG_X86_HX87_FMUL_ST0_STN] = (void *)HELPER(fmul_ST0_STN),
                [TCG_X86_HX87_FSUB_ST0_STN] = (void *)HELPER(fsub_ST0_STN),
                [TCG_X86_HX87_FSUBR_ST0_STN] = (void *)HELPER(fsubr_ST0_STN),
                [TCG_X86_HX87_FDIV_ST0_STN] = (void *)HELPER(fdiv_ST0_STN),
                [TCG_X86_HX87_FDIVR_ST0_STN] = (void *)HELPER(fdivr_ST0_STN),
                [TCG_X86_HX87_FADD_STN_ST0] = (void *)HELPER(fadd_STN_ST0),
                [TCG_X86_HX87_FMUL_STN_ST0] = (void *)HELPER(fmul_STN_ST0),
                [TCG_X86_HX87_FSUB_STN_ST0] = (void *)HELPER(fsub_STN_ST0),
                [TCG_X86_HX87_FSUBR_STN_ST0] = (void *)HELPER(fsubr_STN_ST0),
                [TCG_X86_HX87_FDIV_STN_ST0] = (void *)HELPER(fdiv_STN_ST0),
                [TCG_X86_HX87_FDIVR_STN_ST0] = (void *)HELPER(fdivr_STN_ST0),
                [TCG_X86_HX87_FADDP_STN_ST0] = (void *)HELPER(faddp_STN_ST0),
                [TCG_X86_HX87_FMULP_STN_ST0] = (void *)HELPER(fmulp_STN_ST0),
                [TCG_X86_HX87_FSUBP_STN_ST0] = (void *)HELPER(fsubp_STN_ST0),
                [TCG_X86_HX87_FSUBRP_STN_ST0] = (void *)HELPER(fsubrp_STN_ST0),
                [TCG_X86_HX87_FDIVP_STN_ST0] = (void *)HELPER(fdivp_STN_ST0),
                [TCG_X86_HX87_FDIVRP_STN_ST0] = (void *)HELPER(fdivrp_STN_ST0),
                [TCG_X86_HX87_FIADDL] = (void *)HELPER(fiaddl_ST0),
                [TCG_X86_HX87_FIMULL] = (void *)HELPER(fimull_ST0),
                [TCG_X86_HX87_FISUBL] = (void *)HELPER(fisubl_ST0),
                [TCG_X86_HX87_FISUBRL] = (void *)HELPER(fisubrl_ST0),
                [TCG_X86_HX87_FIDIVL] = (void *)HELPER(fidivl_ST0),
                [TCG_X86_HX87_FIDIVRL] = (void *)HELPER(fidivrl_ST0),
                [TCG_X86_HX87_FCOMS] = (void *)HELPER(fcoms_ST0),
                [TCG_X86_HX87_FCOMPS] = (void *)HELPER(fcomps_ST0),
                [TCG_X86_HX87_FCOML] = (void *)HELPER(fcoml_ST0),
                [TCG_X86_HX87_FCOMPL] = (void *)HELPER(fcompl_ST0),
                [TCG_X86_HX87_FICOML] = (void *)HELPER(ficoml_ST0),
                [TCG_X86_HX87_FICOMPL] = (void *)HELPER(ficompl_ST0),
                [TCG_X86_HX87_FCOM_ST0_STN] = (void *)HELPER(fcom_ST0_STN),
                [TCG_X86_HX87_FCOMP_ST0_STN] = (void *)HELPER(fcomp_ST0_STN),
                [TCG_X86_HX87_FTST] = (void *)HELPER(ftst_ST0),
                [TCG_X86_HX87_FCOMPP] = (void *)HELPER(fcompp_ST0_ST1),
                [TCG_X86_HX87_FUCOM_ST0_STN] = (void *)HELPER(fucom_ST0_STN),
                [TCG_X86_HX87_FUCOMP_ST0_STN] = (void *)HELPER(fucomp_ST0_STN),
                [TCG_X86_HX87_FUCOMPP] = (void *)HELPER(fucompp_ST0_ST1),
                [TCG_X86_HX87_FCOMI_ST0_STN] = (void *)HELPER(fcomi_ST0_STN),
                [TCG_X86_HX87_FCOMIP_ST0_STN] = (void *)HELPER(fcomip_ST0_STN),
                [TCG_X86_HX87_FUCOMI_ST0_STN] = (void *)HELPER(fucomi_ST0_STN),
                [TCG_X86_HX87_FUCOMIP_ST0_STN] = (void *)HELPER(fucomip_ST0_STN),
                [TCG_X86_HX87_FIST] = (void *)HELPER(fist_ST0),
                [TCG_X86_HX87_FISTL] = (void *)HELPER(fistl_ST0),
                [TCG_X86_HX87_FISTLL] = (void *)HELPER(fistll_ST0),
                [TCG_X86_HX87_TRY_FSTS] = (void *)HELPER(fsts_mem),
                [TCG_X86_HX87_TRY_FSTL] = (void *)HELPER(fstl_mem),
            },
        };
        QEMU_BUILD_BUG_ON(sizeof(FPReg) != 16);
        QEMU_BUILD_BUG_ON(offsetof(FPReg, d) != 0);
        QEMU_BUILD_BUG_ON(offsetof(floatx80, low) != 0);
        QEMU_BUILD_BUG_ON(offsetof(floatx80, high) != 8);
        QEMU_BUILD_BUG_ON(sizeof(((CPUX86State *)0)->fpus) != 2);
        QEMU_BUILD_BUG_ON(sizeof(((CPUX86State *)0)->fptags[0]) != 1);
        QEMU_BUILD_BUG_ON(sizeof(((CPUX86State *)0)->hx87_sw_dirty) != 1);
        QEMU_BUILD_BUG_ON(sizeof(((CPUX86State *)0)->hx87_live_depth) != 1);
        QEMU_BUILD_BUG_ON(sizeof(((CPUX86State *)0)->hx87_c1_in_host) != 1);
        QEMU_BUILD_BUG_ON(sizeof(((CPUX86State *)0)->hx87_scratch) != 8);
        QEMU_BUILD_BUG_ON(sizeof(((CPUX86State *)0)->fp_hx87_jit_fast_hits) != 8);
        QEMU_BUILD_BUG_ON(sizeof(((CPUX86State *)0)->cc_src) < 4);
        tcg_x86_hx87_init(&hx87_cfg);
        x86_hx87_jit_set_active(tcg_x86_hx87_enabled());
    }
    if (x86_hsse_jit_enabled()) {
        float_status probe_st;
        uint16_t probe_word = 0;

        memset(&probe_st, 0, sizeof(probe_st));
        probe_st.float_exception_flags = float_flag_inexact;
        memcpy(&probe_word, &probe_st, sizeof(probe_word));
        if (probe_word == float_flag_inexact) {
            TCGX86HsseConfig hsse_cfg = {
                .ofs_mxcsr = offsetof(CPUX86State, mxcsr),
                .ofs_sse_status = offsetof(CPUX86State, sse_status),
                .inexact_mask = probe_word,
                .ofs_jit_fast_hits = offsetof(CPUX86State, fp_hsse_jit_fast_hits),
            };
            QEMU_BUILD_BUG_ON(sizeof(((CPUX86State *)0)->mxcsr) != 4);
            QEMU_BUILD_BUG_ON(sizeof(((CPUX86State *)0)->fp_hsse_jit_fast_hits) != 8);
            tcg_x86_hsse_init(&hsse_cfg);
            x86_hsse_jit_set_active(tcg_x86_hsse_enabled());
        }
    }
#endif
}

static void i386_tr_init_disas_context(DisasContextBase *dcbase, CPUState *cpu)
{
    DisasContext *dc = container_of(dcbase, DisasContext, base);
    CPUX86State *env = cpu_env(cpu);
    uint32_t flags = dc->base.tb->flags;
    uint32_t cflags = tb_cflags(dc->base.tb);
    int cpl = (flags >> HF_CPL_SHIFT) & 3;
    int iopl = (flags >> IOPL_SHIFT) & 3;

    /*
     * Flush lazy host-x87 SW bits and invalidate cached host CW before TB
     * translation (cold TB-miss path only). Translation may invoke siglongjmp()
     * (e.g. advance_pc() on a page-crossing subsequent insn, >15-byte #GP,
     * tb_lock_page1(), or TCG code-gen restart). On Windows x64, longjmp()
     * unwinds via RtlRestoreContext(), which clears host FPUSW and restores
     * FpCsr from the jump buffer — wiping any unsynced hx87 exception bits.
     */
    x86_hx87_sync_sw(env);
    x86_hx87_invalidate_cw();

    dc->cs_base = dc->base.tb->cs_base;
    dc->pc_save = dc->base.pc_next;
    dc->flags = flags;
#ifndef CONFIG_USER_ONLY
    dc->cpl = cpl;
    dc->iopl = iopl;
#endif

    /* We make some simplifying assumptions; validate they're correct. */
    g_assert(PE(dc) == ((flags & HF_PE_MASK) != 0));
    g_assert(CPL(dc) == cpl);
    g_assert(IOPL(dc) == iopl);
    g_assert(VM86(dc) == ((flags & HF_VM_MASK) != 0));
    g_assert(CODE32(dc) == ((flags & HF_CS32_MASK) != 0));
    g_assert(CODE64(dc) == ((flags & HF_CS64_MASK) != 0));
    g_assert(SS32(dc) == ((flags & HF_SS32_MASK) != 0));
    g_assert(LMA(dc) == ((flags & HF_LMA_MASK) != 0));
    g_assert(ADDSEG(dc) == ((flags & HF_ADDSEG_MASK) != 0));
    g_assert(SVME(dc) == ((flags & HF_SVME_MASK) != 0));
    g_assert(GUEST(dc) == ((flags & HF_GUEST_MASK) != 0));

    dc->cc_op = CC_OP_DYNAMIC;
    dc->cc_op_dirty = false;
    memset(dc->xmm_cache, 0, sizeof(dc->xmm_cache));
    dc->xmm_cache_valid = 0;
    dc->xmm_cache_dirty = 0;
    dc->xmm_cache_insn = false;
    dc->env = env;
    dc->hx87_live_active = false;
    dc->hx87_live_c1_state = 0;
    dc->hx87_live_fpcs_written = false;
    dc->hx87_live_fpip_dirty = false;
    dc->hx87_live_last_fpds_seg = -1;
    dc->hx87_live_rel_top = 0;
    dc->hx87_live_synced_rel_top = 0;
    dc->hx87_live_depth = 0;
    dc->hx87_live_arith_count = 0;
    dc->hx87_live_insns_left = 0;
    dc->hx87_live_pending_pc_next = 0;
    dc->hx87_live_loop_jcc_pc = 0;
    dc->hx87_live_deopt_label = NULL;
    dc->hx87_live_loop_start = NULL;
    dc->hx87_live_loop_budget = NULL;
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
    dc->hx87_live_deopt_count = 0;
#endif
    /* select memory access functions */
    dc->mem_index = cpu_mmu_index(cpu, false);
    dc->cpuid_features = env->features[FEAT_1_EDX];
    dc->cpuid_ext_features = env->features[FEAT_1_ECX];
    dc->cpuid_ext2_features = env->features[FEAT_8000_0001_EDX];
    dc->cpuid_ext3_features = env->features[FEAT_8000_0001_ECX];
    dc->cpuid_7_0_ebx_features = env->features[FEAT_7_0_EBX];
    dc->cpuid_7_0_ecx_features = env->features[FEAT_7_0_ECX];
    dc->cpuid_7_1_eax_features = env->features[FEAT_7_1_EAX];
    dc->cpuid_xsave_features = env->features[FEAT_XSAVE];
    dc->jmp_opt = !((cflags & CF_NO_GOTO_TB) ||
                    (flags & (HF_RF_MASK | HF_TF_MASK | HF_INHIBIT_IRQ_MASK)));

    dc->T0 = tcg_temp_new();
    dc->T1 = tcg_temp_new();
    dc->A0 = tcg_temp_new();

    dc->cc_srcT = NULL;
}

static void i386_tr_tb_start(DisasContextBase *db, CPUState *cpu)
{
}

static void i386_tr_insn_start(DisasContextBase *dcbase, CPUState *cpu)
{
    DisasContext *dc = container_of(dcbase, DisasContext, base);
    target_ulong pc_arg = dc->base.pc_next;

    if (dcbase->plugin_enabled) {
        gen_update_cc_op(dc);
    }
    dc->prev_insn_start = dc->base.insn_start;
    dc->prev_insn_end = tcg_last_op();
    if (tb_cflags(dcbase->tb) & CF_PCREL) {
        pc_arg &= ~TARGET_PAGE_MASK;
    }
#if defined(__x86_64__) && !defined(CONFIG_TCG_INTERPRETER) && !defined(CONFIG_USER_ONLY)
    tcg_gen_insn_start(pc_arg, dc->cc_op,
                       dc->hx87_live_active ? hx87_live_pack_insn_meta(dc) : 0);
#else
    tcg_gen_insn_start(pc_arg, dc->cc_op, 0);
#endif
}

static void i386_tr_translate_insn(DisasContextBase *dcbase, CPUState *cpu)
{
    DisasContext *dc = container_of(dcbase, DisasContext, base);
    bool orig_cc_op_dirty = dc->cc_op_dirty;
    CCOp orig_cc_op = dc->cc_op;
    target_ulong orig_pc_save = dc->pc_save;

#ifdef TARGET_VSYSCALL_PAGE
    /*
     * Detect entry into the vsyscall page and invoke the syscall.
     */
    if ((dc->base.pc_next & TARGET_PAGE_MASK) == TARGET_VSYSCALL_PAGE) {
        gen_exception(dc, EXCP_VSYSCALL);
        dc->base.pc_next = dc->pc + 1;
        return;
    }
#endif

    switch (sigsetjmp(dc->jmpbuf, 0)) {
    case 0:
        disas_insn(dc, cpu);
        break;
    case 1:
        gen_exception_gpf(dc);
        break;
    case 2:
        /* Restore state that may affect the next instruction. */
        dc->pc = dc->base.pc_next;
        assert(dc->cc_op_dirty == orig_cc_op_dirty);
        assert(dc->cc_op == orig_cc_op);
        assert(dc->pc_save == orig_pc_save);
        dc->base.num_insns--;
        tcg_remove_ops_after(dc->prev_insn_end);
        dc->base.insn_start = dc->prev_insn_start;
        dc->base.is_jmp = DISAS_TOO_MANY;
        return;
    default:
        g_assert_not_reached();
    }

    /*
     * Instruction decoding completed (possibly with #GP if the
     * 15-byte boundary was exceeded).
     */
    if (dc->hx87_live_active) {
        if (dc->hx87_live_insns_left > 0) {
            dc->hx87_live_insns_left--;
        }
        if (dc->hx87_live_insns_left == 0 || dc->base.is_jmp != DISAS_NEXT) {
            hx87_live_flush_post_insn(dc);
        }
    }
    dc->base.pc_next = dc->pc;
    if (dc->base.is_jmp == DISAS_NEXT) {
        if (dc->flags & (HF_TF_MASK | HF_INHIBIT_IRQ_MASK)) {
            /*
             * If single step mode, we generate only one instruction and
             * generate an exception.
             * If irq were inhibited with HF_INHIBIT_IRQ_MASK, we clear
             * the flag and check for pending interrupts in gen_eob().
             */
            dc->base.is_jmp = (dc->flags & HF_TF_MASK) ?
                DISAS_EOB_NEXT : DISAS_EOB_NEXT_FAST;
        } else if (!translator_is_same_page(&dc->base, dc->base.pc_next)) {
            dc->base.is_jmp = DISAS_TOO_MANY;
        }
    }
}

static void i386_tr_tb_stop(DisasContextBase *dcbase, CPUState *cpu)
{
    DisasContext *dc = container_of(dcbase, DisasContext, base);

    xmm_cache_flush(dc);
    hx87_live_flush_post_insn(dc);
    switch (dc->base.is_jmp) {
    case DISAS_NORETURN:
        /*
         * Most instructions should not use DISAS_NORETURN, as that suppresses
         * the handling of hflags normally done by gen_eob().  We can
         * get here:
         * - for exception and interrupts
         * - for jump optimization (which is disabled by INHIBIT_IRQ/RF/TF)
         * - for VMRUN because RF/TF handling for the host is done after vmexit,
         *   and INHIBIT_IRQ is loaded from the VMCB
         * - for HLT/PAUSE/MWAIT to exit the main loop with specific EXCP_* values;
         *   the helpers handle themselves the tasks normally done by gen_eob().
         */
        break;
    case DISAS_TOO_MANY:
        gen_update_cc_op(dc);
        gen_jmp_rel_csize(dc, 0, 0);
        break;
    case DISAS_EOB_NEXT:
    case DISAS_EOB_NEXT_FAST:
    case DISAS_EOB_INHIBIT_IRQ:
        assert(dc->base.pc_next == dc->pc);
        gen_update_eip_cur(dc);
        /* fall through */
    case DISAS_EOB_ONLY:
    case DISAS_EOB_ONLY_FAST:
    case DISAS_EOB_RECHECK_TF:
    case DISAS_JUMP:
        gen_eob(dc, dc->base.is_jmp);
        break;
    default:
        g_assert_not_reached();
    }
}

static const TranslatorOps i386_tr_ops = {
    .init_disas_context = i386_tr_init_disas_context,
    .tb_start           = i386_tr_tb_start,
    .insn_start         = i386_tr_insn_start,
    .translate_insn     = i386_tr_translate_insn,
    .tb_stop            = i386_tr_tb_stop,
};

void x86_translate_code(CPUState *cpu, TranslationBlock *tb,
                        int *max_insns, vaddr pc, void *host_pc)
{
    DisasContext dc;

    translator_loop(cpu, tb, max_insns, pc, host_pc, &i386_tr_ops, &dc.base,
                    TCG_TYPE_VA);
}
