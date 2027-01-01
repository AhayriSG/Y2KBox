/* SPDX-License-Identifier: MIT */
/*
 * Target independent opcode generation functions.
 *
 * Copyright (c) 2008 Fabrice Bellard
 */

#ifndef TCG_TCG_OP_COMMON_H
#define TCG_TCG_OP_COMMON_H

#include "tcg/tcg.h"
#include "exec/helper-proto-common.h"
#include "exec/helper-gen-common.h"

QEMU_RET_NONNULL
TCGv_i32 tcg_constant_i32(int32_t val);
QEMU_RET_NONNULL
TCGv_i64 tcg_constant_i64(int64_t val);
QEMU_RET_NONNULL
TCGv_vaddr tcg_constant_vaddr(uintptr_t val);
QEMU_RET_NONNULL
TCGv_vec tcg_constant_vec(TCGType type, unsigned vece, int64_t val);
QEMU_RET_NONNULL
TCGv_vec tcg_constant_vec_matching(TCGv_vec match, unsigned vece, int64_t val);

QEMU_RET_NONNULL
TCGv_i128 tcg_zero_i128(void);

QEMU_RET_NONNULL
TCGv_i32 tcg_temp_new_i32(void);
QEMU_RET_NONNULL
TCGv_i64 tcg_temp_new_i64(void);
QEMU_RET_NONNULL
TCGv_ptr tcg_temp_new_ptr(void);
QEMU_RET_NONNULL
TCGv_i128 tcg_temp_new_i128(void);
QEMU_RET_NONNULL
TCGv_vec tcg_temp_new_vec(TCGType type);
QEMU_RET_NONNULL
TCGv_vec tcg_temp_new_vec_matching(TCGv_vec match);

QEMU_RET_NONNULL
TCGv_i32 tcg_global_mem_new_i32(TCGv_ptr reg, intptr_t off, const char *name);
QEMU_RET_NONNULL
TCGv_i64 tcg_global_mem_new_i64(TCGv_ptr reg, intptr_t off, const char *name);
QEMU_RET_NONNULL
TCGv_ptr tcg_global_mem_new_ptr(TCGv_ptr reg, intptr_t off, const char *name);

/* Generic ops.  */
static inline void tcg_gen_insn_start(uint64_t pc, uint64_t a1,
                                      uint64_t a2)
{
    TCGOp *op = tcg_emit_op(INDEX_op_insn_start, INSN_START_WORDS);
    tcg_set_insn_start_param(op, 0, pc);
    tcg_set_insn_start_param(op, 1, a1);
    tcg_set_insn_start_param(op, 2, a2);
}

QEMU_ARG_NONNULL void gen_set_label(TCGLabel *l);
QEMU_ARG_NONNULL void tcg_gen_br(TCGLabel *l);
void tcg_gen_mb(TCGBar);

/**
 * tcg_gen_exit_tb() - output exit_tb TCG operation
 * @tb: The TranslationBlock from which we are exiting
 * @idx: Direct jump slot index, or exit request
 *
 * See tcg/README for more info about this TCG operation.
 * See also tcg.h and the block comment above TB_EXIT_MASK.
 *
 * For a normal exit from the TB, back to the main loop, @tb should
 * be NULL and @idx should be 0.  Otherwise, @tb should be valid and
 * @idx should be one of the TB_EXIT_ values.
 */
void tcg_gen_exit_tb(const TranslationBlock *tb, unsigned idx);

/**
 * tcg_gen_goto_tb() - output goto_tb TCG operation
 * @idx: Direct jump slot index (0 or 1)
 *
 * See tcg/README for more info about this TCG operation.
 *
 * NOTE: In system emulation, direct jumps with goto_tb are only safe within
 * the pages this TB resides in because we don't take care of direct jumps when
 * address mapping changes, e.g. in tlb_flush(). In user mode, there's only a
 * static address translation, so the destination address is always valid, TBs
 * are always invalidated properly, and direct jumps are reset when mapping
 * changes.
 */
void tcg_gen_goto_tb(unsigned idx);

/**
 * tcg_gen_lookup_and_goto_ptr() - look up the current TB, jump to it if valid
 * @addr: Guest address of the target TB
 *
 * If the TB is not valid, jump to the epilogue.
 *
 * This operation is optional. If the TCG backend does not implement goto_ptr,
 * this op is equivalent to calling tcg_gen_exit_tb() with 0 as the argument.
 */
void tcg_gen_lookup_and_goto_ptr(void);
void tcg_gen_lookup_and_goto_ptr_state(TCGv_i64 pc, TCGv_i64 cs_base,
                                       TCGv_i32 flags);

void tcg_gen_plugin_cb(unsigned from);
QEMU_ARG_NONNULL
void tcg_gen_plugin_mem_cb(TCGv_i64 addr, unsigned meminfo);

/*
 * Construct operations from templates.
 */

#define DEF1(NAME, T1) \
    QEMU_ARG_NONNULL void glue(glue(tcg_gen_,NAME),TExt)(T1);
#define DEF2(NAME, T1, T2) \
    QEMU_ARG_NONNULL void glue(glue(tcg_gen_,NAME),TExt)(T1, T2);
#define DEF3(NAME, T1, T2, T3) \
    QEMU_ARG_NONNULL void glue(glue(tcg_gen_,NAME),TExt)(T1, T2, T3);
#define DEF4(NAME, T1, T2, T3, T4) \
    QEMU_ARG_NONNULL void glue(glue(tcg_gen_,NAME),TExt)(T1, T2, T3, T4);
#define DEF5(NAME, T1, T2, T3, T4, T5) \
    QEMU_ARG_NONNULL void glue(glue(tcg_gen_,NAME),TExt)(T1, T2, T3, T4, T5);
#define DEF6(NAME, T1, T2, T3, T4, T5, T6) \
    QEMU_ARG_NONNULL void glue(glue(tcg_gen_,NAME),TExt)(T1, T2, T3, T4, T5, T6);
#define DEF7(NAME, T1, T2, T3, T4, T5, T6, T7) \
    QEMU_ARG_NONNULL void glue(glue(tcg_gen_,NAME),TExt)(T1, T2, T3, T4, T5, T6, T7);

#define TCGV  glue(TCGv,TExt)
#define TExt  _i32
#define TINT  int32_t

#include "tcg-op-def.h.inc"

#undef TExt
#undef TINT

#define TExt  _i64
#define TINT  int64_t

#include "tcg-op-def.h.inc"

#undef TExt
#undef TINT
#undef TCGV

#undef DEF1
#undef DEF2
#undef DEF3
#undef DEF4
#undef DEF5
#undef DEF6
#undef DEF7

/* 32 bit ops */

QEMU_ARG_NONNULL
void tcg_gen_mulsu2_i32(TCGv_i32 rl, TCGv_i32 rh, TCGv_i32 arg1, TCGv_i32 arg2);
QEMU_ARG_NONNULL
void tcg_gen_bswap32_i32(TCGv_i32 ret, TCGv_i32 arg);
QEMU_ARG_NONNULL
void tcg_gen_hswap_i32(TCGv_i32 ret, TCGv_i32 arg);
QEMU_ARG_NONNULL
void tcg_gen_revbit32_i32(TCGv_i32 ret, TCGv_i32 arg);

/* 64 bit ops */

QEMU_ARG_NONNULL
void tcg_gen_addN_i64(int n, TCGv_i64 *r, TCGv_i64 *a, TCGv_i64 *b);
QEMU_ARG_NONNULL
void tcg_gen_mulsu2_i64(TCGv_i64 rl, TCGv_i64 rh, TCGv_i64 arg1, TCGv_i64 arg2);
QEMU_ARG_NONNULL
void tcg_gen_ext32s_i64(TCGv_i64 ret, TCGv_i64 arg);
QEMU_ARG_NONNULL
void tcg_gen_ext32u_i64(TCGv_i64 ret, TCGv_i64 arg);
QEMU_ARG_NONNULL
void tcg_gen_bswap32_i64(TCGv_i64 ret, TCGv_i64 arg, unsigned flags);
QEMU_ARG_NONNULL
void tcg_gen_bswap64_i64(TCGv_i64 ret, TCGv_i64 arg);
QEMU_ARG_NONNULL
void tcg_gen_hswap_i64(TCGv_i64 ret, TCGv_i64 arg);
QEMU_ARG_NONNULL
void tcg_gen_wswap_i64(TCGv_i64 ret, TCGv_i64 arg);
QEMU_ARG_NONNULL
void tcg_gen_revbit32_i64(TCGv_i64 ret, TCGv_i64 arg, unsigned flags);
QEMU_ARG_NONNULL
void tcg_gen_revbit64_i64(TCGv_i64 ret, TCGv_i64 arg);

QEMU_ARG_NONNULL
void tcg_gen_st32_i64(TCGv_i64 arg1, TCGv_ptr arg2, tcg_target_long offset);

QEMU_ARG_NONNULL
void tcg_gen_ld32u_i64(TCGv_i64 ret, TCGv_ptr arg2, tcg_target_long offset);
QEMU_ARG_NONNULL
void tcg_gen_ld32s_i64(TCGv_i64 ret, TCGv_ptr arg2, tcg_target_long offset);

/* Size changing operations.  */

QEMU_ARG_NONNULL
void tcg_gen_extu_i32_i64(TCGv_i64 ret, TCGv_i32 arg);
QEMU_ARG_NONNULL
void tcg_gen_ext_i32_i64(TCGv_i64 ret, TCGv_i32 arg);
QEMU_ARG_NONNULL
void tcg_gen_concat_i32_i64(TCGv_i64 dest, TCGv_i32 low, TCGv_i32 high);
QEMU_ARG_NONNULL
void tcg_gen_extrl_i64_i32(TCGv_i32 ret, TCGv_i64 arg);
QEMU_ARG_NONNULL
void tcg_gen_extrh_i64_i32(TCGv_i32 ret, TCGv_i64 arg);
QEMU_ARG_NONNULL
void tcg_gen_extr_i64_i32(TCGv_i32 lo, TCGv_i32 hi, TCGv_i64 arg);
QEMU_ARG_NONNULL
void tcg_gen_extr32_i64(TCGv_i64 lo, TCGv_i64 hi, TCGv_i64 arg);
QEMU_ARG_NONNULL
void tcg_gen_concat32_i64(TCGv_i64 ret, TCGv_i64 lo, TCGv_i64 hi);

QEMU_ARG_NONNULL
void tcg_gen_extr_i128_i64(TCGv_i64 lo, TCGv_i64 hi, TCGv_i128 arg);
QEMU_ARG_NONNULL
void tcg_gen_concat_i64_i128(TCGv_i128 ret, TCGv_i64 lo, TCGv_i64 hi);

/* 128 bit ops */

QEMU_ARG_NONNULL
void tcg_gen_mov_i128(TCGv_i128 dst, TCGv_i128 src);
QEMU_ARG_NONNULL
void tcg_gen_ld_i128(TCGv_i128 ret, TCGv_ptr base, tcg_target_long offset);
QEMU_ARG_NONNULL
void tcg_gen_st_i128(TCGv_i128 val, TCGv_ptr base, tcg_target_long offset);

QEMU_ARG_NONNULL
void tcg_gen_qemu_ld_chk_i128(TCGv_i128, TCGTemp *, TCGArg, MemOp, TCGType);
QEMU_ARG_NONNULL
void tcg_gen_qemu_st_chk_i128(TCGv_i128, TCGTemp *, TCGArg, MemOp, TCGType);
void tcg_gen_qemu_ld_chk_v128(TCGv_vec, TCGTemp *, TCGArg, MemOp, TCGType);
void tcg_gen_qemu_st_chk_v128(TCGv_vec, TCGTemp *, TCGArg, MemOp, TCGType);

QEMU_ARG_NONNULL
void tcg_gen_atomic_cmpxchg_chk_i128(TCGv_i128, TCGTemp *, TCGv_i128,
                                     TCGv_i128, TCGArg, MemOp, TCGType);
QEMU_ARG_NONNULL
void tcg_gen_nonatomic_cmpxchg_chk_i128(TCGv_i128, TCGTemp *, TCGv_i128,
                                        TCGv_i128, TCGArg, MemOp, TCGType);
QEMU_ARG_NONNULL
void tcg_gen_atomic_xchg_chk_i128(TCGv_i128, TCGTemp *, TCGv_i128,
                                  TCGArg, MemOp, TCGType);
QEMU_ARG_NONNULL
void tcg_gen_atomic_fetch_and_chk_i128(TCGv_i128, TCGTemp *, TCGv_i128,
                                       TCGArg, MemOp, TCGType);
QEMU_ARG_NONNULL
void tcg_gen_atomic_fetch_or_chk_i128(TCGv_i128, TCGTemp *, TCGv_i128,
                                      TCGArg, MemOp, TCGType);

/* Vector ops */

QEMU_ARG_NONNULL
void tcg_gen_mov_vec(TCGv_vec, TCGv_vec);
QEMU_ARG_NONNULL
void tcg_gen_dup_i32_vec(unsigned vece, TCGv_vec, TCGv_i32);
QEMU_ARG_NONNULL
void tcg_gen_dup_i64_vec(unsigned vece, TCGv_vec, TCGv_i64);
QEMU_ARG_NONNULL
void tcg_gen_dup_mem_vec(unsigned vece, TCGv_vec, TCGv_ptr, tcg_target_long);
QEMU_ARG_NONNULL
void tcg_gen_dupi_vec(unsigned vece, TCGv_vec, uint64_t);
QEMU_ARG_NONNULL
void tcg_gen_add_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_sub_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_mul_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_and_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_or_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_xor_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_andc_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_orc_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_nand_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_nor_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_eqv_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_not_vec(unsigned vece, TCGv_vec r, TCGv_vec a);

/* x86-64 TCG target operations used by the XP guest translator. */
QEMU_ARG_NONNULL
void tcg_gen_x86_pshufd_vec(TCGv_vec r, TCGv_vec a, int64_t imm);
QEMU_ARG_NONNULL
void tcg_gen_x86_pshuflw_vec(TCGv_vec r, TCGv_vec a, int64_t imm);
QEMU_ARG_NONNULL
void tcg_gen_x86_pshufhw_vec(TCGv_vec r, TCGv_vec a, int64_t imm);
QEMU_ARG_NONNULL
void tcg_gen_neg_vec(unsigned vece, TCGv_vec r, TCGv_vec a);
QEMU_ARG_NONNULL
void tcg_gen_abs_vec(unsigned vece, TCGv_vec r, TCGv_vec a);
QEMU_ARG_NONNULL
void tcg_gen_ssadd_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_usadd_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_sssub_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_ussub_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_smin_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_umin_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_smax_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);
QEMU_ARG_NONNULL
void tcg_gen_umax_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec b);

QEMU_ARG_NONNULL
void tcg_gen_shli_vec(unsigned vece, TCGv_vec r, TCGv_vec a, int64_t i);
QEMU_ARG_NONNULL
void tcg_gen_shri_vec(unsigned vece, TCGv_vec r, TCGv_vec a, int64_t i);
QEMU_ARG_NONNULL
void tcg_gen_sari_vec(unsigned vece, TCGv_vec r, TCGv_vec a, int64_t i);
QEMU_ARG_NONNULL
void tcg_gen_rotli_vec(unsigned vece, TCGv_vec r, TCGv_vec a, int64_t i);
QEMU_ARG_NONNULL
void tcg_gen_rotri_vec(unsigned vece, TCGv_vec r, TCGv_vec a, int64_t i);

QEMU_ARG_NONNULL
void tcg_gen_shls_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_i32 s);
QEMU_ARG_NONNULL
void tcg_gen_shrs_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_i32 s);
QEMU_ARG_NONNULL
void tcg_gen_sars_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_i32 s);
QEMU_ARG_NONNULL
void tcg_gen_rotls_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_i32 s);

QEMU_ARG_NONNULL
void tcg_gen_shlv_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec s);
QEMU_ARG_NONNULL
void tcg_gen_shrv_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec s);
QEMU_ARG_NONNULL
void tcg_gen_sarv_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec s);
QEMU_ARG_NONNULL
void tcg_gen_rotlv_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec s);
QEMU_ARG_NONNULL
void tcg_gen_rotrv_vec(unsigned vece, TCGv_vec r, TCGv_vec a, TCGv_vec s);

QEMU_ARG_NONNULL
void tcg_gen_cmp_vec(TCGCond cond, unsigned vece, TCGv_vec r,
                     TCGv_vec a, TCGv_vec b);

QEMU_ARG_NONNULL
void tcg_gen_bitsel_vec(unsigned vece, TCGv_vec r, TCGv_vec a,
                        TCGv_vec b, TCGv_vec c);
QEMU_ARG_NONNULL
void tcg_gen_cmpsel_vec(TCGCond cond, unsigned vece, TCGv_vec r,
                        TCGv_vec a, TCGv_vec b, TCGv_vec c, TCGv_vec d);

QEMU_ARG_NONNULL
void tcg_gen_ld_vec(TCGv_vec r, TCGv_ptr base, TCGArg offset);
QEMU_ARG_NONNULL
void tcg_gen_st_vec(TCGv_vec r, TCGv_ptr base, TCGArg offset);
QEMU_ARG_NONNULL
void tcg_gen_stl_vec(TCGv_vec r, TCGv_ptr base, TCGArg offset, TCGType t);

QEMU_ARG_NONNULL
void tcg_gen_x86_punpckl_vec(TCGv_vec r, TCGv_vec a, TCGv_vec b, unsigned vece);
QEMU_ARG_NONNULL
void tcg_gen_x86_punpckh_vec(TCGv_vec r, TCGv_vec a, TCGv_vec b, unsigned vece);
QEMU_ARG_NONNULL
void tcg_gen_x86_packss_vec(TCGv_vec r, TCGv_vec a, TCGv_vec b, unsigned vece);
QEMU_ARG_NONNULL
void tcg_gen_x86_packus_vec(TCGv_vec r, TCGv_vec a, TCGv_vec b, unsigned vece);
QEMU_ARG_NONNULL
void tcg_gen_x86_shufps_vec(TCGv_vec r, TCGv_vec a, TCGv_vec b, int64_t imm);
QEMU_ARG_NONNULL
void tcg_gen_x86_fnstsw_i32(TCGv_i32 ret);

typedef enum TCGX86Hx87Op {
    TCG_X86_HX87_FADDS = 0,
    TCG_X86_HX87_FMULS,
    TCG_X86_HX87_FSUBS,
    TCG_X86_HX87_FSUBRS,
    TCG_X86_HX87_FDIVS,
    TCG_X86_HX87_FDIVRS,
    TCG_X86_HX87_FADDL,
    TCG_X86_HX87_FMULL,
    TCG_X86_HX87_FSUBL,
    TCG_X86_HX87_FSUBRL,
    TCG_X86_HX87_FDIVL,
    TCG_X86_HX87_FDIVRL,
    TCG_X86_HX87_FADD_ST0_STN,
    TCG_X86_HX87_FMUL_ST0_STN,
    TCG_X86_HX87_FSUB_ST0_STN,
    TCG_X86_HX87_FSUBR_ST0_STN,
    TCG_X86_HX87_FDIV_ST0_STN,
    TCG_X86_HX87_FDIVR_ST0_STN,
    TCG_X86_HX87_FADD_STN_ST0,
    TCG_X86_HX87_FMUL_STN_ST0,
    TCG_X86_HX87_FSUB_STN_ST0,
    TCG_X86_HX87_FSUBR_STN_ST0,
    TCG_X86_HX87_FDIV_STN_ST0,
    TCG_X86_HX87_FDIVR_STN_ST0,
    TCG_X86_HX87_FADDP_STN_ST0,
    TCG_X86_HX87_FMULP_STN_ST0,
    TCG_X86_HX87_FSUBP_STN_ST0,
    TCG_X86_HX87_FSUBRP_STN_ST0,
    TCG_X86_HX87_FDIVP_STN_ST0,
    TCG_X86_HX87_FDIVRP_STN_ST0,
    TCG_X86_HX87_FIADDL,
    TCG_X86_HX87_FIMULL,
    TCG_X86_HX87_FISUBL,
    TCG_X86_HX87_FISUBRL,
    TCG_X86_HX87_FIDIVL,
    TCG_X86_HX87_FIDIVRL,
    TCG_X86_HX87_FCOMS,
    TCG_X86_HX87_FCOMPS,
    TCG_X86_HX87_FCOML,
    TCG_X86_HX87_FCOMPL,
    TCG_X86_HX87_FICOML,
    TCG_X86_HX87_FICOMPL,
    TCG_X86_HX87_FCOM_ST0_STN,
    TCG_X86_HX87_FCOMP_ST0_STN,
    TCG_X86_HX87_FTST,
    TCG_X86_HX87_FCOMPP,
    TCG_X86_HX87_FUCOM_ST0_STN,
    TCG_X86_HX87_FUCOMP_ST0_STN,
    TCG_X86_HX87_FUCOMPP,
    TCG_X86_HX87_FCOMI_ST0_STN,
    TCG_X86_HX87_FCOMIP_ST0_STN,
    TCG_X86_HX87_FUCOMI_ST0_STN,
    TCG_X86_HX87_FUCOMIP_ST0_STN,
    TCG_X86_HX87_FIST,
    TCG_X86_HX87_FISTL,
    TCG_X86_HX87_FISTLL,
    TCG_X86_HX87_TRY_FSTS,
    TCG_X86_HX87_TRY_FSTL,
    TCG_X86_HX87_LIVE_ENTER,
    TCG_X86_HX87_LIVE_FLUSH,
    TCG_X86_HX87_LIVE_TRY_FSTS,
    TCG_X86_HX87_LIVE_TRY_FSTPS,
    TCG_X86_HX87_LIVE_TRY_FSTL,
    TCG_X86_HX87_LIVE_TRY_FSTPL,
    TCG_X86_HX87_OP_COUNT,
} TCGX86Hx87Op;

typedef struct TCGX86Hx87Config {
    size_t ofs_hx87_sw_dirty;
    size_t ofs_hx87_live_depth;
    size_t ofs_hx87_c1_in_host;
    size_t ofs_hx87_scratch;
    size_t ofs_fpstt;
    size_t ofs_fpus;
    size_t ofs_fpregs;
    size_t ofs_fptags;
    size_t ofs_cc_src;
    size_t ofs_jit_fast_hits;
    void *live_prepare_helper;
    void *helpers[TCG_X86_HX87_OP_COUNT];
} TCGX86Hx87Config;

void tcg_x86_hx87_init(const TCGX86Hx87Config *cfg);
bool tcg_x86_hx87_enabled(void);
QEMU_ARG_NONNULL
void tcg_gen_x86_hx87_m32(TCGX86Hx87Op op, TCGv_i32 val);
QEMU_ARG_NONNULL
void tcg_gen_x86_hx87_m64(TCGX86Hx87Op op, TCGv_i64 val);
void tcg_gen_x86_hx87_reg(TCGX86Hx87Op op, int st_index);
void tcg_gen_x86_hx87_op0(TCGX86Hx87Op op);
QEMU_ARG_NONNULL
void tcg_gen_x86_hx87_to_i32(TCGv_i32 ret, TCGX86Hx87Op op);
QEMU_ARG_NONNULL
void tcg_gen_x86_hx87_to_i64(TCGv_i64 ret, TCGX86Hx87Op op);
QEMU_ARG_NONNULL
void tcg_gen_x86_hx87_fcomi(TCGv_i32 ret, TCGX86Hx87Op op, int st_index);
QEMU_ARG_NONNULL
void tcg_gen_x86_hx87_try_fsts(TCGv_i32 bits, TCGv_i32 status);
QEMU_ARG_NONNULL
void tcg_gen_x86_hx87_try_fstl(TCGv_i64 bits, TCGv_i64 status);
QEMU_ARG_NONNULL
void tcg_gen_x86_hx87_live_enter(TCGv_i32 ok, uint8_t need_in,
                                 uint8_t max_push, uint32_t deopt_eip,
                                 uint32_t deopt_hi);
void tcg_gen_x86_hx87_live_flush(uint8_t arith_count);
void tcg_gen_x86_hx87_live_reg(uint16_t op16, bool set_c1);
QEMU_ARG_NONNULL
void tcg_gen_x86_hx87_live_reg_pop(TCGv_i32 tmp, uint16_t op16, bool set_c1,
                                   bool is_fstp_st, int rel_delta);
QEMU_ARG_NONNULL
void tcg_gen_x86_hx87_live_m32(TCGv_i32 ok, TCGv_i32 val, uint16_t op16,
                               bool set_c1, uint32_t deopt_eip,
                               uint32_t deopt_hi);
QEMU_ARG_NONNULL
void tcg_gen_x86_hx87_live_m64(TCGv_i64 ok, TCGv_i64 val, uint16_t op16,
                               bool set_c1, uint32_t deopt_eip,
                               uint32_t deopt_hi);
QEMU_ARG_NONNULL
void tcg_gen_x86_hx87_live_sync_meta(TCGv_i32 tmp, int net_delta,
                                     uint8_t new_depth);
QEMU_ARG_NONNULL
void tcg_gen_x86_hx87_live_try_fsts(TCGv_i32 bits, TCGv_i32 status,
                                    bool do_pop, uint32_t deopt_eip,
                                    uint32_t deopt_hi);
QEMU_ARG_NONNULL
void tcg_gen_x86_hx87_live_try_fstl(TCGv_i64 bits, TCGv_i64 status,
                                    bool do_pop, uint32_t deopt_eip,
                                    uint32_t deopt_hi);
QEMU_ARG_NONNULL
void tcg_gen_x86_hx87_live_fst_commit(TCGv_i32 status, bool do_pop);

typedef enum TCGX86HsseOp {
    TCG_X86_HSSE_ADDPS = 0,
    TCG_X86_HSSE_SUBPS,
    TCG_X86_HSSE_MULPS,
    TCG_X86_HSSE_DIVPS,
    TCG_X86_HSSE_ADDSS,
    TCG_X86_HSSE_SUBSS,
    TCG_X86_HSSE_MULSS,
    TCG_X86_HSSE_DIVSS,
    TCG_X86_HSSE_ADDPD,
    TCG_X86_HSSE_SUBPD,
    TCG_X86_HSSE_MULPD,
    TCG_X86_HSSE_DIVPD,
    TCG_X86_HSSE_ADDSD,
    TCG_X86_HSSE_SUBSD,
    TCG_X86_HSSE_MULSD,
    TCG_X86_HSSE_DIVSD,
    TCG_X86_HSSE_OP_COUNT,
} TCGX86HsseOp;

typedef struct TCGX86HsseConfig {
    size_t ofs_mxcsr;
    size_t ofs_sse_status;
    uint16_t inexact_mask;
    size_t ofs_jit_fast_hits;
} TCGX86HsseConfig;

void tcg_x86_hsse_init(const TCGX86HsseConfig *cfg);
bool tcg_x86_hsse_enabled(void);
QEMU_ARG_NONNULL
void tcg_gen_x86_hsse_try(TCGv_i32 ok, TCGX86HsseOp op,
                          uint16_t d_ofs, uint16_t s_ofs);

/* Host pointer ops */

TCGv_ptr tcg_constant_ptr_int(intptr_t x);
#define tcg_constant_ptr(X)  tcg_constant_ptr_int((intptr_t)(X))

QEMU_ARG_NONNULL void tcg_gen_ld_ptr(TCGv_ptr r, TCGv_ptr a, intptr_t o);
QEMU_ARG_NONNULL void tcg_gen_st_ptr(TCGv_ptr r, TCGv_ptr a, intptr_t o);
QEMU_ARG_NONNULL void tcg_gen_discard_ptr(TCGv_ptr a);
QEMU_ARG_NONNULL void tcg_gen_add_ptr(TCGv_ptr r, TCGv_ptr a, TCGv_ptr b);
QEMU_ARG_NONNULL void tcg_gen_addi_ptr(TCGv_ptr r, TCGv_ptr a, intptr_t b);
QEMU_ARG_NONNULL void tcg_gen_mov_ptr(TCGv_ptr d, TCGv_ptr s);
QEMU_ARG_NONNULL void tcg_gen_movi_ptr(TCGv_ptr d, intptr_t s);
QEMU_ARG_NONNULL void tcg_gen_brcondi_ptr(TCGCond cond, TCGv_ptr a,
                                          intptr_t b, TCGLabel *label);
QEMU_ARG_NONNULL void tcg_gen_ext_i32_ptr(TCGv_ptr r, TCGv_i32 a);
QEMU_ARG_NONNULL void tcg_gen_trunc_i64_ptr(TCGv_ptr r, TCGv_i64 a);
QEMU_ARG_NONNULL void tcg_gen_extu_ptr_i64(TCGv_i64 r, TCGv_ptr a);
QEMU_ARG_NONNULL void tcg_gen_trunc_ptr_i32(TCGv_i32 r, TCGv_ptr a);

#endif /* TCG_TCG_OP_COMMON_H */
