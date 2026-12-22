/*
 * Host SSE2/AVX register-preserving JIT trampolines for x86-64 TCG backend.
 *
 * Emits compact, L1i-resident shared "try" trampolines once into the permanent
 * TCG prologue region for legacy 128-bit SSE/SSE2 FP arithmetic (ADD/SUB/MUL/DIV
 * x PS/SS/PD/SD). Each trampoline returns EAX=1 on fast-path completion or
 * EAX=0 on fallback so the TB branches directly to the existing C helper
 * (keeping GETPC() inside the real TB for exact #XM exception delivery).
 *
 * Preserves every host GPR (except RAX) and every host XMM/YMM register it
 * touches (full 256-bit YMM save/restore and VEX 128-bit ops when use_avx=true,
 * avoiding AVX-SSE transition penalties and upper-128b clobbering).
 *
 * Fast-path predicate matches target/i386/tcg/fpu_helper.c sse_fast_ready()
 * and sse_f32/f64 range guards exactly:
 *   - (env->mxcsr & 0x7f80) == 0x1f80 (RN, all masked; safe ranges are immune to DAZ/FTZ)
 *   - (env->sse_status.float_exception_flags & float_flag_inexact) != 0
 *   - ADD/SUB f32: +/-0.0 or biased exp in [25, 253]
 *   - MUL f32:     +/-0.0 or biased exp in [65, 189]
 *   - DIV f32:     lhs +/-0.0 or [65, 189]; rhs strictly [65, 189] (no zero)
 *   - ADD/SUB f64: +/-0.0 or biased exp in [54, 2044]
 *   - MUL f64:     +/-0.0 or biased exp in [514, 1533]
 *   - DIV f64:     lhs +/-0.0 or [514, 1533]; rhs strictly [514, 1533] (no zero)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

typedef struct HSSEConstPool {
    const uint8_t *abs32;
    const uint8_t *add32_lo;
    const uint8_t *add32_hi;
    const uint8_t *mul32_lo;
    const uint8_t *mul32_hi;
    const uint8_t *abs64;
    const uint8_t *hi64_mask;
    const uint8_t *add64_lo;
    const uint8_t *add64_hi;
    const uint8_t *mul64_lo;
    const uint8_t *mul64_hi;
} HSSEConstPool;

static const uint8_t *hsse_emit_const16(HX87EmitBuf *b,
                                        uint32_t d0, uint32_t d1,
                                        uint32_t d2, uint32_t d3)
{
    const uint8_t *p;
    hx87_align16(b);
    p = b->ptr;
    hx87_e32(b, d0);
    hx87_e32(b, d1);
    hx87_e32(b, d2);
    hx87_e32(b, d3);
    return p;
}

/* Emit RIP-relative disp32 referencing `target` inside the same buffer. */
static void hsse_emit_rip_disp32(HX87EmitBuf *b, const uint8_t *target)
{
    intptr_t disp = target - (b->ptr + 4);
    if (disp < INT32_MIN || disp > INT32_MAX) {
        b->overflow = true;
        hx87_e32(b, 0);
        return;
    }
    hx87_e32(b, (uint32_t)(int32_t)disp);
}

/*
 * Emit 2-byte VEX prefix for L=0 (128-bit), R=1 (reg < 8), mm=0F.
 * pp: 0=none, 1=66, 2=F3, 3=F2.
 */
static inline void hsse_vex2(HX87EmitBuf *b, int vvvv_reg, int pp)
{
    uint8_t byte2 = (uint8_t)(0x80 | (((~vvvv_reg) & 0xf) << 3) | (pp & 3));
    hx87_e8(b, 0xc5);
    hx87_e8(b, byte2);
}

/* (v)movdqu xmm_dst, [rbp + idx_reg] (idx_reg is RCX=1 or RAX=0) */
static void hsse_load_v128_rbp_idx(HX87EmitBuf *b, int dst, int idx_reg,
                                   bool use_avx)
{
    if (use_avx) {
        hsse_vex2(b, 0, 2); /* VEX.128.F3.0F (vvvv=1111 unused -> ~0) */
        hx87_e8(b, 0x6f);
    } else {
        hx87_e8(b, 0xf3);
        hx87_e8(b, 0x0f);
        hx87_e8(b, 0x6f);
    }
    /* ModRM: mod=01 (disp8=0), reg=dst, rm=100 (SIB); SIB: scale=0, idx=idx_reg, base=rbp(5) */
    hx87_e8(b, (uint8_t)(0x44 | ((dst & 7) << 3)));
    hx87_e8(b, (uint8_t)((idx_reg << 3) | 5));
    hx87_e8(b, 0x00);
}

/* (v)movdqu [rbp + idx_reg], xmm_src */
static void hsse_store_v128_rbp_idx(HX87EmitBuf *b, int src, int idx_reg,
                                    bool use_avx)
{
    if (use_avx) {
        hsse_vex2(b, 0, 2);
        hx87_e8(b, 0x7f);
    } else {
        hx87_e8(b, 0xf3);
        hx87_e8(b, 0x0f);
        hx87_e8(b, 0x7f);
    }
    hx87_e8(b, (uint8_t)(0x44 | ((src & 7) << 3)));
    hx87_e8(b, (uint8_t)((idx_reg << 3) | 5));
    hx87_e8(b, 0x00);
}

/* (v)movdqa xmm_dst, [rip + target] */
static void hsse_load_const_rip(HX87EmitBuf *b, int dst, const uint8_t *target,
                                bool use_avx)
{
    if (use_avx) {
        hsse_vex2(b, 0, 1); /* 66 0F 6F */
        hx87_e8(b, 0x6f);
    } else {
        hx87_e8(b, 0x66);
        hx87_e8(b, 0x0f);
        hx87_e8(b, 0x6f);
    }
    hx87_e8(b, (uint8_t)(0x05 | ((dst & 7) << 3)));
    hsse_emit_rip_disp32(b, target);
}

/* (v)movdqa xmm_dst, xmm_src */
static void hsse_mov_v128(HX87EmitBuf *b, int dst, int src, bool use_avx)
{
    if (use_avx) {
        hsse_vex2(b, 0, 1);
        hx87_e8(b, 0x6f);
    } else {
        hx87_e8(b, 0x66);
        hx87_e8(b, 0x0f);
        hx87_e8(b, 0x6f);
    }
    hx87_e8(b, (uint8_t)(0xc0 | ((dst & 7) << 3) | (src & 7)));
}

/* Binary 66 0F <opc> dst, src1, src2 (in SSE2: dst==src1) */
static void hsse_bin_66_rr(HX87EmitBuf *b, uint8_t opc, int dst, int src1,
                           int src2, bool use_avx)
{
    if (use_avx) {
        hsse_vex2(b, src1, 1);
        hx87_e8(b, opc);
    } else {
        if (dst != src1) {
            hsse_mov_v128(b, dst, src1, false);
        }
        hx87_e8(b, 0x66);
        hx87_e8(b, 0x0f);
        hx87_e8(b, opc);
    }
    hx87_e8(b, (uint8_t)(0xc0 | ((dst & 7) << 3) | (src2 & 7)));
}

/* Binary 66 0F <opc> dst, src1, [rip + target] */
static void hsse_bin_66_rm_rip(HX87EmitBuf *b, uint8_t opc, int dst, int src1,
                               const uint8_t *target, bool use_avx)
{
    if (use_avx) {
        hsse_vex2(b, src1, 1);
        hx87_e8(b, opc);
    } else {
        if (dst != src1) {
            hsse_mov_v128(b, dst, src1, false);
        }
        hx87_e8(b, 0x66);
        hx87_e8(b, 0x0f);
        hx87_e8(b, opc);
    }
    hx87_e8(b, (uint8_t)(0x05 | ((dst & 7) << 3)));
    hsse_emit_rip_disp32(b, target);
}

/* (v)pshufd dst, src, imm8 */
static void hsse_pshufd(HX87EmitBuf *b, int dst, int src, uint8_t imm8,
                        bool use_avx)
{
    if (use_avx) {
        hsse_vex2(b, 0, 1);
        hx87_e8(b, 0x70);
    } else {
        hx87_e8(b, 0x66);
        hx87_e8(b, 0x0f);
        hx87_e8(b, 0x70);
    }
    hx87_e8(b, (uint8_t)(0xc0 | ((dst & 7) << 3) | (src & 7)));
    hx87_e8(b, imm8);
}

/* (v)pmovmskb edx, xmm_src */
static void hsse_pmovmskb_edx(HX87EmitBuf *b, int src, bool use_avx)
{
    if (use_avx) {
        hsse_vex2(b, 0, 1);
        hx87_e8(b, 0xd7);
    } else {
        hx87_e8(b, 0x66);
        hx87_e8(b, 0x0f);
        hx87_e8(b, 0xd7);
    }
    hx87_e8(b, (uint8_t)(0xc0 | (HX87_RDX << 3) | (src & 7)));
}

/* Emit sse_fast_ready(env) guard; jumps to miss_patches on failure. Clobbers eax. */
static void hsse_emit_ready_guard(HX87EmitBuf *b, const TCGX86HsseConfig *cfg,
                                  uint8_t **miss_patches, int *nmiss)
{
    /* mov eax, dword ptr [rbp + ofs_mxcsr] */
    hx87_e8(b, 0x8b);
    hx87_e8(b, 0x85);
    hx87_e32(b, (uint32_t)cfg->ofs_mxcsr);
    /* and eax, 0x7f80; cmp eax, 0x1f80; jne miss */
    hx87_e8(b, 0x25);
    hx87_e32(b, 0x7f80U);
    hx87_e8(b, 0x3d);
    hx87_e32(b, 0x1f80U);
    miss_patches[(*nmiss)++] = hx87_jcc32_fwd(b, HX87_CC_NE);

    /* test word ptr [rbp + ofs_sse_status], inexact_mask; je miss */
    hx87_e8(b, 0x66);
    hx87_e8(b, 0xf7);
    hx87_e8(b, 0x85);
    hx87_e32(b, (uint32_t)cfg->ofs_sse_status);
    hx87_e8(b, (uint8_t)(cfg->inexact_mask & 0xff));
    hx87_e8(b, (uint8_t)((cfg->inexact_mask >> 8) & 0xff));
    miss_patches[(*nmiss)++] = hx87_jcc32_fwd(b, HX87_CC_E);
}

/*
 * Emit scalar try trampoline (ADDSS/SUBSS/MULSS/DIVSS/ADDSD/SUBSD/MULSD/DIVSD).
 * Input: [rsp + 8] = (s_ofs << 16) | d_ofs (popped via ret 8), rbp = env.
 * Output: eax = 1 (hit) or 0 (miss).
 */
static uint8_t *hsse_emit_scalar(HX87EmitBuf *b, const TCGX86HsseConfig *cfg,
                                 bool use_avx, bool is_f64, int op_kind)
{
    /* op_kind: 0=add(0x58), 1=sub(0x5c), 2=mul(0x59), 3=div(0x5e) */
    static const uint8_t opcodes[4] = { 0x58, 0x5c, 0x59, 0x5e };
    uint8_t opc = opcodes[op_kind];
    bool is_addsub = (op_kind <= 1);
    bool is_div = (op_kind == 3);
    uint32_t lo_exp = is_f64 ? (is_addsub ? 54U : 514U) : (is_addsub ? 25U : 65U);
    uint32_t hi_exp = is_f64 ? (is_addsub ? 2044U : 1533U) : (is_addsub ? 253U : 189U);
    uint32_t span = hi_exp - lo_exp;
    uint32_t vec_stride = use_avx ? 32 : 16;
    uint8_t *miss_patches[8];
    int nmiss = 0;
    uint8_t *j_a_ok;
    uint8_t *j_b_ok = NULL;
    uint8_t *entry;
    int i;

    hx87_align16(b);
    entry = b->ptr;

    hx87_push(b, HX87_RCX);
    hx87_push(b, HX87_RDX);
    /* [rsp + 24] = (s_ofs << 16) | d_ofs */

    hsse_emit_ready_guard(b, cfg, miss_patches, &nmiss);

    /* Unpack rcx = d_ofs (low 16), rax = s_ofs (high 16) */
    hx87_e8(b, 0x8b); hx87_e8(b, 0x44); hx87_e8(b, 0x24); hx87_e8(b, 24); /* mov eax, [rsp+24] */
    hx87_e8(b, 0x0f); hx87_e8(b, 0xb7); hx87_e8(b, 0xc8);                 /* movzx ecx, ax */
    hx87_e8(b, 0xc1); hx87_e8(b, 0xe8); hx87_e8(b, 16);                   /* shr eax, 16 */

    /* Check operand a at [rbp + rcx] (allows +/-0.0) */
    if (!is_f64) {
        hx87_e8(b, 0x8b); hx87_e8(b, 0x54); hx87_e8(b, 0x0d); hx87_e8(b, 0x00); /* mov edx, [rbp+rcx] */
        hx87_e8(b, 0xd1); hx87_e8(b, 0xe2);                                     /* shl edx, 1 */
        j_a_ok = hx87_jcc8_fwd(b, HX87_CC_E);
        hx87_e8(b, 0xc1); hx87_e8(b, 0xea); hx87_e8(b, 24);                     /* shr edx, 24 */
        hx87_e8(b, 0x83); hx87_e8(b, 0xea); hx87_e8(b, (uint8_t)lo_exp);        /* sub edx, lo_exp */
        hx87_e8(b, 0x81); hx87_e8(b, 0xfa); hx87_e32(b, span);                  /* cmp edx, span */
        miss_patches[nmiss++] = hx87_jcc32_fwd(b, HX87_CC_A);
        hx87_patch8(b, j_a_ok);
    } else {
        hx87_e8(b, 0x48); hx87_e8(b, 0x8b); hx87_e8(b, 0x54); hx87_e8(b, 0x0d); hx87_e8(b, 0x00); /* mov rdx, [rbp+rcx] */
        hx87_e8(b, 0x48); hx87_e8(b, 0xd1); hx87_e8(b, 0xe2);                   /* shl rdx, 1 */
        j_a_ok = hx87_jcc8_fwd(b, HX87_CC_E);
        hx87_e8(b, 0x48); hx87_e8(b, 0xc1); hx87_e8(b, 0xea); hx87_e8(b, 53);   /* shr rdx, 53 */
        hx87_e8(b, 0x81); hx87_e8(b, 0xea); hx87_e32(b, lo_exp);                /* sub edx, lo_exp */
        hx87_e8(b, 0x81); hx87_e8(b, 0xfa); hx87_e32(b, span);                  /* cmp edx, span */
        miss_patches[nmiss++] = hx87_jcc32_fwd(b, HX87_CC_A);
        hx87_patch8(b, j_a_ok);
    }

    /* Check operand b at [rbp + rax] (rejects +/-0.0 for DIV) */
    if (!is_f64) {
        hx87_e8(b, 0x8b); hx87_e8(b, 0x54); hx87_e8(b, 0x05); hx87_e8(b, 0x00); /* mov edx, [rbp+rax] */
        hx87_e8(b, 0xd1); hx87_e8(b, 0xe2);                                     /* shl edx, 1 */
        if (!is_div) {
            j_b_ok = hx87_jcc8_fwd(b, HX87_CC_E);
        }
        hx87_e8(b, 0xc1); hx87_e8(b, 0xea); hx87_e8(b, 24);                     /* shr edx, 24 */
        hx87_e8(b, 0x83); hx87_e8(b, 0xea); hx87_e8(b, (uint8_t)lo_exp);        /* sub edx, lo_exp */
        hx87_e8(b, 0x81); hx87_e8(b, 0xfa); hx87_e32(b, span);                  /* cmp edx, span */
        miss_patches[nmiss++] = hx87_jcc32_fwd(b, HX87_CC_A);
        if (!is_div) {
            hx87_patch8(b, j_b_ok);
        }
    } else {
        hx87_e8(b, 0x48); hx87_e8(b, 0x8b); hx87_e8(b, 0x54); hx87_e8(b, 0x05); hx87_e8(b, 0x00); /* mov rdx, [rbp+rax] */
        hx87_e8(b, 0x48); hx87_e8(b, 0xd1); hx87_e8(b, 0xe2);                   /* shl rdx, 1 */
        if (!is_div) {
            j_b_ok = hx87_jcc8_fwd(b, HX87_CC_E);
        }
        hx87_e8(b, 0x48); hx87_e8(b, 0xc1); hx87_e8(b, 0xea); hx87_e8(b, 53);   /* shr rdx, 53 */
        hx87_e8(b, 0x81); hx87_e8(b, 0xea); hx87_e32(b, lo_exp);                /* sub edx, lo_exp */
        hx87_e8(b, 0x81); hx87_e8(b, 0xfa); hx87_e32(b, span);                  /* cmp edx, span */
        miss_patches[nmiss++] = hx87_jcc32_fwd(b, HX87_CC_A);
        if (!is_div) {
            hx87_patch8(b, j_b_ok);
        }
    }

    /* Save xmm0/ymm0, run native scalar op, store low lane to [rbp + rcx], restore */
    hx87_sub_rsp(b, vec_stride);
    hx87_vec_rsp(b, 0, 0, true, use_avx);

    if (use_avx) {
        int pp = is_f64 ? 3 : 2; /* F2 for sd, F3 for ss */
        /* vmovss/sd xmm0, [rbp + rcx] */
        hsse_vex2(b, 0, pp);
        hx87_e8(b, 0x10);
        hx87_e8(b, 0x44); hx87_e8(b, 0x0d); hx87_e8(b, 0x00);
        /* v<op>ss/sd xmm0, xmm0, [rbp + rax] */
        hsse_vex2(b, 0, pp);
        hx87_e8(b, opc);
        hx87_e8(b, 0x44); hx87_e8(b, 0x05); hx87_e8(b, 0x00);
        /* vmovss/sd [rbp + rcx], xmm0 */
        hsse_vex2(b, 0, pp);
        hx87_e8(b, 0x11);
        hx87_e8(b, 0x44); hx87_e8(b, 0x0d); hx87_e8(b, 0x00);
    } else {
        uint8_t pfx = is_f64 ? 0xf2 : 0xf3;
        /* movss/sd xmm0, [rbp + rcx] */
        hx87_e8(b, pfx); hx87_e8(b, 0x0f); hx87_e8(b, 0x10);
        hx87_e8(b, 0x44); hx87_e8(b, 0x0d); hx87_e8(b, 0x00);
        /* <op>ss/sd xmm0, [rbp + rax] */
        hx87_e8(b, pfx); hx87_e8(b, 0x0f); hx87_e8(b, opc);
        hx87_e8(b, 0x44); hx87_e8(b, 0x05); hx87_e8(b, 0x00);
        /* movss/sd [rbp + rcx], xmm0 */
        hx87_e8(b, pfx); hx87_e8(b, 0x0f); hx87_e8(b, 0x11);
        hx87_e8(b, 0x44); hx87_e8(b, 0x0d); hx87_e8(b, 0x00);
    }

    hx87_vec_rsp(b, 0, 0, false, use_avx);
    hx87_add_rsp(b, vec_stride);

    hx87_emit_inc_counter(b, cfg->fast_hits_ptr);
    hx87_emit_inc_counter(b, cfg->jit_fast_hits_ptr);

    /* mov eax, 1; pop rdx; pop rcx; ret 8 */
    hx87_e8(b, 0xb8); hx87_e32(b, 1);
    hx87_pop(b, HX87_RDX);
    hx87_pop(b, HX87_RCX);
    hx87_e8(b, 0xc2); hx87_e8(b, 0x08); hx87_e8(b, 0x00);

    /* miss: */
    for (i = 0; i < nmiss; i++) {
        hx87_patch32(b, miss_patches[i]);
    }
    hx87_e8(b, 0x31); hx87_e8(b, 0xc0); /* xor eax, eax */
    hx87_pop(b, HX87_RDX);
    hx87_pop(b, HX87_RCX);
    hx87_e8(b, 0xc2); hx87_e8(b, 0x08); hx87_e8(b, 0x00);
    return entry;
}

/*
 * Emit f32x4 range check on `src` into `dst` (clobbering t1, t2; preserving src).
 * Leaves non-zero bytes in `dst` iff any lane violates [lo, hi] (or +/-0.0 when allow_zero).
 */
static void hsse_emit_bad_f32x4(HX87EmitBuf *b, const HSSEConstPool *pool,
                                int src, int dst, int t1, int t2,
                                const uint8_t *lo_ptr, const uint8_t *hi_ptr,
                                bool allow_zero, bool use_avx)
{
    /* dst = ma = src & abs32 */
    hsse_bin_66_rm_rip(b, 0xdb, dst, src, pool->abs32, use_avx);
    /* t1 = v_lo; t1 = cmpgt_epi32(t1, ma) -> too_lo */
    hsse_load_const_rip(b, t1, lo_ptr, use_avx);
    hsse_bin_66_rr(b, 0x66, t1, t1, dst, use_avx);
    if (allow_zero) {
        /* t2 = (ma == 0); t2 = (~t2) & t1 = too_lo_masked */
        hsse_bin_66_rr(b, 0xef, t2, t2, t2, use_avx); /* pxor t2, t2 */
        hsse_bin_66_rr(b, 0x76, t2, t2, dst, use_avx); /* pcmpeqd t2, ma */
        hsse_bin_66_rr(b, 0xdf, t2, t2, t1, use_avx);  /* t2 = (~t2) & t1 */
    }
    /* dst = cmpgt_epi32(ma, v_hi_m1) -> too_hi */
    hsse_bin_66_rm_rip(b, 0x66, dst, dst, hi_ptr, use_avx);
    /* dst = too_hi | too_lo */
    hsse_bin_66_rr(b, 0xeb, dst, dst, allow_zero ? t2 : t1, use_avx);
}

/*
 * Emit f64x2 range check on `src` into `dst` (clobbering t1, t2, t3; preserving src).
 * Leaves non-zero bytes in `dst` iff any lane violates [lo, hi] (or +/-0.0 when allow_zero).
 */
static void hsse_emit_bad_f64x2(HX87EmitBuf *b, const HSSEConstPool *pool,
                                int src, int dst, int t1, int t2, int t3,
                                const uint8_t *lo_ptr, const uint8_t *hi_ptr,
                                bool allow_zero, bool use_avx)
{
    /* dst = ma = src & abs64 */
    hsse_bin_66_rm_rip(b, 0xdb, dst, src, pool->abs64, use_avx);
    /* t1 = v_lo; t1 = cmpgt_epi32(t1, ma) -> too_lo */
    hsse_load_const_rip(b, t1, lo_ptr, use_avx);
    hsse_bin_66_rr(b, 0x66, t1, t1, dst, use_avx);
    if (allow_zero) {
        /* t2 = eq0 = (ma == 0); t3 = pshufd(t2, 0xb1); t2 = t2 & t3 = is_zero64 */
        hsse_bin_66_rr(b, 0xef, t2, t2, t2, use_avx);
        hsse_bin_66_rr(b, 0x76, t2, t2, dst, use_avx);
        hsse_pshufd(b, t3, t2, 0xb1, use_avx);
        hsse_bin_66_rr(b, 0xdb, t2, t2, t3, use_avx);
        /* t2 = (~t2) & t1 */
        hsse_bin_66_rr(b, 0xdf, t2, t2, t1, use_avx);
    }
    /* dst = cmpgt_epi32(ma, v_hi_m1) -> too_hi */
    hsse_bin_66_rm_rip(b, 0x66, dst, dst, hi_ptr, use_avx);
    /* dst = (too_hi | too_lo) & hi64_mask */
    hsse_bin_66_rr(b, 0xeb, dst, dst, allow_zero ? t2 : t1, use_avx);
    hsse_bin_66_rm_rip(b, 0xdb, dst, dst, pool->hi64_mask, use_avx);
}

/*
 * Emit packed try trampoline (ADDPS/SUBPS/MULPS/DIVPS/ADDPD/SUBPD/MULPD/DIVPD).
 * Input: [rsp + 8] = (s_ofs << 16) | d_ofs (popped via ret 8), rbp = env.
 * Output: eax = 1 (hit) or 0 (miss).
 */
static uint8_t *hsse_emit_packed(HX87EmitBuf *b, const TCGX86HsseConfig *cfg,
                                 const HSSEConstPool *pool, bool use_avx,
                                 bool is_f64, int op_kind)
{
    static const uint8_t opcodes[4] = { 0x58, 0x5c, 0x59, 0x5e };
    uint8_t opc = opcodes[op_kind];
    bool is_addsub = (op_kind <= 1);
    bool is_div = (op_kind == 3);
    const uint8_t *lo_ptr = is_f64 ? (is_addsub ? pool->add64_lo : pool->mul64_lo)
                                   : (is_addsub ? pool->add32_lo : pool->mul32_lo);
    const uint8_t *hi_ptr = is_f64 ? (is_addsub ? pool->add64_hi : pool->mul64_hi)
                                   : (is_addsub ? pool->add32_hi : pool->mul32_hi);
    uint32_t vec_stride = use_avx ? 32 : 16;
    uint32_t vec_regs = is_f64 ? 6 : 5; /* xmm0..xmm5 for f64, xmm0..xmm4 for f32 */
    uint32_t frame = vec_regs * vec_stride;
    uint8_t *early_miss[4];
    int nearly = 0;
    uint8_t *vec_miss[4];
    int nvecmiss = 0;
    uint8_t *entry;
    uint32_t u;
    int i;

    hx87_align16(b);
    entry = b->ptr;

    hx87_push(b, HX87_RCX);
    hx87_push(b, HX87_RDX);
    /* [rsp + 24] = (s_ofs << 16) | d_ofs */

    hsse_emit_ready_guard(b, cfg, early_miss, &nearly);

    /* Unpack rcx = d_ofs (low 16), rax = s_ofs (high 16) */
    hx87_e8(b, 0x8b); hx87_e8(b, 0x44); hx87_e8(b, 0x24); hx87_e8(b, 24);
    hx87_e8(b, 0x0f); hx87_e8(b, 0xb7); hx87_e8(b, 0xc8);
    hx87_e8(b, 0xc1); hx87_e8(b, 0xe8); hx87_e8(b, 16);

    /* Save xmm0..xmm{vec_regs-1} (full ymm when use_avx) */
    hx87_sub_rsp(b, frame);
    for (u = 0; u < vec_regs; u++) {
        hx87_vec_rsp(b, (int)u, u * vec_stride, true, use_avx);
    }

    /* Load a into xmm0 and validate */
    hsse_load_v128_rbp_idx(b, 0, HX87_RCX, use_avx);
    if (!is_f64) {
        hsse_emit_bad_f32x4(b, pool, 0, 1, 2, 3, lo_ptr, hi_ptr, true, use_avx);
    } else {
        hsse_emit_bad_f64x2(b, pool, 0, 1, 2, 3, 4, lo_ptr, hi_ptr, true, use_avx);
    }
    hsse_pmovmskb_edx(b, 1, use_avx);
    hx87_e8(b, 0x85); hx87_e8(b, 0xd2); /* test edx, edx */
    vec_miss[nvecmiss++] = hx87_jcc32_fwd(b, HX87_CC_NE);

    /* Load b into xmm1 and validate (reject zero for DIV) */
    hsse_load_v128_rbp_idx(b, 1, HX87_RAX, use_avx);
    if (!is_f64) {
        hsse_emit_bad_f32x4(b, pool, 1, 2, 3, 4, lo_ptr, hi_ptr, !is_div, use_avx);
    } else {
        hsse_emit_bad_f64x2(b, pool, 1, 2, 3, 4, 5, lo_ptr, hi_ptr, !is_div, use_avx);
    }
    hsse_pmovmskb_edx(b, 2, use_avx);
    hx87_e8(b, 0x85); hx87_e8(b, 0xd2); /* test edx, edx */
    vec_miss[nvecmiss++] = hx87_jcc32_fwd(b, HX87_CC_NE);

    /* Execute native packed FP op: xmm0 = op(xmm0, xmm1) */
    if (use_avx) {
        hsse_vex2(b, 0, is_f64 ? 1 : 0); /* 66 0F <opc> for pd, 0F <opc> for ps */
        hx87_e8(b, opc);
        hx87_e8(b, 0xc1); /* mod=11, reg=xmm0, rm=xmm1 */
    } else {
        if (is_f64) {
            hx87_e8(b, 0x66);
        }
        hx87_e8(b, 0x0f);
        hx87_e8(b, opc);
        hx87_e8(b, 0xc1);
    }

    /* Store 128-bit result to [rbp + rcx] */
    hsse_store_v128_rbp_idx(b, 0, HX87_RCX, use_avx);

    /* Restore saved vector regs */
    for (u = 0; u < vec_regs; u++) {
        hx87_vec_rsp(b, (int)u, u * vec_stride, false, use_avx);
    }
    hx87_add_rsp(b, frame);

    hx87_emit_inc_counter(b, cfg->fast_hits_ptr);
    hx87_emit_inc_counter(b, cfg->jit_fast_hits_ptr);

    /* mov eax, 1; pop rdx; pop rcx; ret 8 */
    hx87_e8(b, 0xb8); hx87_e32(b, 1);
    hx87_pop(b, HX87_RDX);
    hx87_pop(b, HX87_RCX);
    hx87_e8(b, 0xc2); hx87_e8(b, 0x08); hx87_e8(b, 0x00);

    /* vec_miss: restore saved vector regs and return 0 */
    for (i = 0; i < nvecmiss; i++) {
        hx87_patch32(b, vec_miss[i]);
    }
    for (u = 0; u < vec_regs; u++) {
        hx87_vec_rsp(b, (int)u, u * vec_stride, false, use_avx);
    }
    hx87_add_rsp(b, frame);

    /* early_miss: */
    for (i = 0; i < nearly; i++) {
        hx87_patch32(b, early_miss[i]);
    }
    hx87_e8(b, 0x31); hx87_e8(b, 0xc0); /* xor eax, eax */
    hx87_pop(b, HX87_RDX);
    hx87_pop(b, HX87_RCX);
    hx87_e8(b, 0xc2); hx87_e8(b, 0x08); hx87_e8(b, 0x00);
    return entry;
}

static bool hsse_emit_all_trampolines(HX87EmitBuf *b,
                                      const TCGX86HsseConfig *cfg,
                                      bool use_avx,
                                      uint8_t *entries[TCG_X86_HSSE_OP_COUNT])
{
    HSSEConstPool pool;
    int i;

    pool.abs32 = hsse_emit_const16(b, 0x7fffffffU, 0x7fffffffU,
                                      0x7fffffffU, 0x7fffffffU);
    pool.add32_lo = hsse_emit_const16(b, 25U << 23, 25U << 23,
                                         25U << 23, 25U << 23);
    pool.add32_hi = hsse_emit_const16(b, (254U << 23) - 1U, (254U << 23) - 1U,
                                         (254U << 23) - 1U, (254U << 23) - 1U);
    pool.mul32_lo = hsse_emit_const16(b, 65U << 23, 65U << 23,
                                         65U << 23, 65U << 23);
    pool.mul32_hi = hsse_emit_const16(b, (190U << 23) - 1U, (190U << 23) - 1U,
                                         (190U << 23) - 1U, (190U << 23) - 1U);
    pool.abs64 = hsse_emit_const16(b, 0xffffffffU, 0x7fffffffU,
                                      0xffffffffU, 0x7fffffffU);
    pool.hi64_mask = hsse_emit_const16(b, 0U, 0xffffffffU,
                                          0U, 0xffffffffU);
    pool.add64_lo = hsse_emit_const16(b, 54U << 20, 54U << 20,
                                         54U << 20, 54U << 20);
    pool.add64_hi = hsse_emit_const16(b, (2045U << 20) - 1U, (2045U << 20) - 1U,
                                         (2045U << 20) - 1U, (2045U << 20) - 1U);
    pool.mul64_lo = hsse_emit_const16(b, 514U << 20, 514U << 20,
                                         514U << 20, 514U << 20);
    pool.mul64_hi = hsse_emit_const16(b, (1534U << 20) - 1U, (1534U << 20) - 1U,
                                         (1534U << 20) - 1U, (1534U << 20) - 1U);

    for (i = 0; i < 4; i++) {
        entries[TCG_X86_HSSE_ADDPS + i] = hsse_emit_packed(
            b, cfg, &pool, use_avx, false, i);
        entries[TCG_X86_HSSE_ADDSS + i] = hsse_emit_scalar(
            b, cfg, use_avx, false, i);
        entries[TCG_X86_HSSE_ADDPD + i] = hsse_emit_packed(
            b, cfg, &pool, use_avx, true, i);
        entries[TCG_X86_HSSE_ADDSD + i] = hsse_emit_scalar(
            b, cfg, use_avx, true, i);
    }

    hx87_align16(b);
    return !b->overflow;
}
