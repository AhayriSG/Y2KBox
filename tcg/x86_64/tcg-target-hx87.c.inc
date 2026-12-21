/*
 * Host x87 register-preserving JIT trampolines for x86-64 TCG backend.
 *
 * Emits compact, L1i-resident shared trampolines once into the permanent TCG
 * prologue region so guest x87 arithmetic TBs emit a single 5-to-7-byte call
 * without spilling host GPR/XMM registers or splitting extended basic blocks.
 *
 * Fast path runs native 80-bit x87 instructions when env->hx87_sw_dirty != 0,
 * referenced stack slots are valid (env->fptags[...] == 0), and operands
 * satisfy the exact fpu_helper.c normal/zero predicates. It captures the x87
 * SW.C1 round-up bit via fnstsw before fstpt, updates env->fpus bit 9, and
 * optionally increments Y2KBOX_FP_PATH_STATS counters when enabled at startup.
 *
 * Otherwise jumps to a shared slow-path stub that preserves all caller-saved
 * GPR and XMM/YMM registers and invokes the existing C helper (preserving
 * SoftFloat behavior, stack-underflow handling, unmasked exceptions, NaN,
 * denormal/unnormal, and C1 rules).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

typedef struct HX87EmitBuf {
    uint8_t *ptr;
    uint8_t *end;
    bool overflow;
} HX87EmitBuf;

static inline void hx87_e8(HX87EmitBuf *b, uint8_t v)
{
    if (b->ptr < b->end) {
        *b->ptr++ = v;
    } else {
        b->overflow = true;
    }
}

static inline void hx87_e32(HX87EmitBuf *b, uint32_t v)
{
    if ((size_t)(b->end - b->ptr) >= 4) {
        memcpy(b->ptr, &v, 4);
        b->ptr += 4;
    } else {
        b->overflow = true;
    }
}

static inline void hx87_e64(HX87EmitBuf *b, uint64_t v)
{
    if ((size_t)(b->end - b->ptr) >= 8) {
        memcpy(b->ptr, &v, 8);
        b->ptr += 8;
    } else {
        b->overflow = true;
    }
}

static inline void hx87_align16(HX87EmitBuf *b)
{
    while (((uintptr_t)b->ptr & 15) != 0) {
        hx87_e8(b, 0x90);
    }
}

/* GPR indices matching x86-64 hardware encoding */
enum {
    HX87_RAX = 0, HX87_RCX = 1, HX87_RDX = 2, HX87_RBX = 3,
    HX87_RSP = 4, HX87_RBP = 5, HX87_RSI = 6, HX87_RDI = 7,
    HX87_R8  = 8, HX87_R9  = 9, HX87_R10 = 10, HX87_R11 = 11,
};

/* Condition codes */
enum {
    HX87_CC_AE = 0x3,
    HX87_CC_E  = 0x4,
    HX87_CC_NE = 0x5,
};

static void hx87_push(HX87EmitBuf *b, int reg)
{
    if (reg >= 8) {
        hx87_e8(b, 0x41);
    }
    hx87_e8(b, (uint8_t)(0x50 + (reg & 7)));
}

static void hx87_pop(HX87EmitBuf *b, int reg)
{
    if (reg >= 8) {
        hx87_e8(b, 0x41);
    }
    hx87_e8(b, (uint8_t)(0x58 + (reg & 7)));
}

static void hx87_sub_rsp(HX87EmitBuf *b, uint32_t imm)
{
    if (imm <= 127) {
        hx87_e8(b, 0x48);
        hx87_e8(b, 0x83);
        hx87_e8(b, 0xec);
        hx87_e8(b, (uint8_t)imm);
    } else {
        hx87_e8(b, 0x48);
        hx87_e8(b, 0x81);
        hx87_e8(b, 0xec);
        hx87_e32(b, imm);
    }
}

static void hx87_add_rsp(HX87EmitBuf *b, uint32_t imm)
{
    if (imm <= 127) {
        hx87_e8(b, 0x48);
        hx87_e8(b, 0x83);
        hx87_e8(b, 0xc4);
        hx87_e8(b, (uint8_t)imm);
    } else {
        hx87_e8(b, 0x48);
        hx87_e8(b, 0x81);
        hx87_e8(b, 0xc4);
        hx87_e32(b, imm);
    }
}

/* Emit (v)movdqu [rsp + disp], xmm/ymm_reg (store=true) or load (store=false). */
static void hx87_vec_rsp(HX87EmitBuf *b, int reg, uint32_t disp,
                         bool store, bool use_avx)
{
    uint8_t mod;

    if (use_avx) {
        /* 2-byte VEX (C5) when reg < 8, 3-byte VEX (C4) when reg >= 8 */
        if (reg < 8) {
            /* C5 [R=1 vvvv=1111 L=1 pp=10 (F3)] -> 0xfe */
            hx87_e8(b, 0xc5);
            hx87_e8(b, 0xfe);
        } else {
            /* C4 [R=0 X=1 B=1 mmmmm=00001] [W=0 vvvv=1111 L=1 pp=10] */
            hx87_e8(b, 0xc4);
            hx87_e8(b, 0x61);
            hx87_e8(b, 0x7e);
        }
        hx87_e8(b, store ? 0x7f : 0x6f);
    } else {
        hx87_e8(b, 0xf3);
        if (reg >= 8) {
            hx87_e8(b, 0x44);
        }
        hx87_e8(b, 0x0f);
        hx87_e8(b, store ? 0x7f : 0x6f);
    }

    if (disp == 0) {
        mod = 0x00;
    } else if (disp <= 127) {
        mod = 0x40;
    } else {
        mod = 0x80;
    }
    hx87_e8(b, (uint8_t)(mod | ((reg & 7) << 3) | 4));
    hx87_e8(b, 0x24); /* SIB: [rsp] */
    if (disp > 0 && disp <= 127) {
        hx87_e8(b, (uint8_t)disp);
    } else if (disp > 127) {
        hx87_e32(b, disp);
    }
}

static void hx87_vzeroupper(HX87EmitBuf *b)
{
    hx87_e8(b, 0xc5);
    hx87_e8(b, 0xf8);
    hx87_e8(b, 0x77);
}

static uint8_t *hx87_jcc32_fwd(HX87EmitBuf *b, int cc)
{
    uint8_t *patch;
    hx87_e8(b, 0x0f);
    hx87_e8(b, (uint8_t)(0x80 + cc));
    patch = b->ptr;
    hx87_e32(b, 0);
    return patch;
}

static void hx87_patch32(HX87EmitBuf *b, uint8_t *patch)
{
    if (!b->overflow) {
        intptr_t disp = b->ptr - (patch + 4);
        int32_t d32 = (int32_t)disp;
        memcpy(patch, &d32, 4);
    }
}

static void hx87_jmp_target(HX87EmitBuf *b, const uint8_t *target)
{
    intptr_t disp = target - (b->ptr + 5);
    hx87_e8(b, 0xe9);
    hx87_e32(b, (uint32_t)(int32_t)disp);
}

static uint8_t *hx87_jcc8_fwd(HX87EmitBuf *b, int cc)
{
    uint8_t *patch;
    hx87_e8(b, (uint8_t)(0x70 + cc));
    patch = b->ptr;
    hx87_e8(b, 0);
    return patch;
}

static uint8_t *hx87_jmp8_fwd(HX87EmitBuf *b)
{
    uint8_t *patch;
    hx87_e8(b, 0xeb);
    patch = b->ptr;
    hx87_e8(b, 0);
    return patch;
}

static void hx87_patch8(HX87EmitBuf *b, uint8_t *patch)
{
    if (!b->overflow) {
        intptr_t disp = b->ptr - (patch + 1);
        if (disp < -128 || disp > 127) {
            b->overflow = true;
            return;
        }
        *patch = (uint8_t)(int8_t)disp;
    }
}

/*
 * Emit one shared slow-path tail stub.
 *
 * kind == 0: m32/m64 (entry pushed rax, rcx, rdx; val at [rsp+16]; returns via ret)
 * kind == 1: reg     (entry pushed rax, rcx, rdx, r8; st_index at [rsp+40]; returns via ret 8)
 *
 * On entry to stub: %rsp % 16 == 0, rax = helper function pointer, rbp = env (TCG_AREG0).
 */
static uint8_t *hx87_emit_slow_stub(HX87EmitBuf *b, int kind,
                                    bool win64_abi, bool use_avx)
{
    uint8_t *entry;
    uint32_t vec_stride = use_avx ? 32 : 16;
    /* Win64 only preserves XMM6..15 low 128b; YMM6..15 upper 128b are volatile. */
    uint32_t vec_count = (win64_abi && !use_avx) ? 6 : 16;
    uint32_t shadow = win64_abi ? 32 : 0;
    uint32_t align_pad = (kind == 1) ? 8 : 0;
    uint32_t frame = shadow + vec_count * vec_stride + align_pad;
    uint32_t pushed_here;
    uint32_t arg2_ofs = 0;
    uint32_t i;

    hx87_align16(b);
    entry = b->ptr;

    if (win64_abi) {
        if (kind == 1) {
            hx87_push(b, HX87_R9);
            hx87_push(b, HX87_R10);
            hx87_push(b, HX87_R11);
            pushed_here = 24;
        } else {
            hx87_push(b, HX87_R8);
            hx87_push(b, HX87_R9);
            hx87_push(b, HX87_R10);
            hx87_push(b, HX87_R11);
            pushed_here = 32;
        }
    } else {
        hx87_push(b, HX87_RSI);
        hx87_push(b, HX87_RDI);
        if (kind != 1) {
            hx87_push(b, HX87_R8);
        }
        hx87_push(b, HX87_R9);
        hx87_push(b, HX87_R10);
        hx87_push(b, HX87_R11);
        pushed_here = (kind == 1) ? 40 : 48;
    }

    hx87_sub_rsp(b, frame);

    for (i = 0; i < vec_count; i++) {
        hx87_vec_rsp(b, (int)i, shadow + i * vec_stride, true, use_avx);
    }
    if (use_avx) {
        hx87_vzeroupper(b);
    }

    if (kind == 0) {
        arg2_ofs = frame + pushed_here + 16; /* saved rax = val */
    } else {
        arg2_ofs = frame + pushed_here + 40; /* pushed imm8 = st_index */
    }

    if (win64_abi) {
        /* mov rcx, rbp */
        hx87_e8(b, 0x48);
        hx87_e8(b, 0x89);
        hx87_e8(b, 0xe9);
        if (kind == 0) {
            /* mov rdx, [rsp + arg2_ofs] */
            hx87_e8(b, 0x48);
            hx87_e8(b, 0x8b);
            hx87_e8(b, 0x94);
            hx87_e8(b, 0x24);
            hx87_e32(b, arg2_ofs);
        } else {
            /* mov edx, [rsp + arg2_ofs] */
            hx87_e8(b, 0x8b);
            hx87_e8(b, 0x94);
            hx87_e8(b, 0x24);
            hx87_e32(b, arg2_ofs);
        }
    } else {
        /* mov rdi, rbp */
        hx87_e8(b, 0x48);
        hx87_e8(b, 0x89);
        hx87_e8(b, 0xef);
        if (kind == 0) {
            /* mov rsi, [rsp + arg2_ofs] */
            hx87_e8(b, 0x48);
            hx87_e8(b, 0x8b);
            hx87_e8(b, 0xb4);
            hx87_e8(b, 0x24);
            hx87_e32(b, arg2_ofs);
        } else {
            /* mov esi, [rsp + arg2_ofs] */
            hx87_e8(b, 0x8b);
            hx87_e8(b, 0xb4);
            hx87_e8(b, 0x24);
            hx87_e32(b, arg2_ofs);
        }
    }

    /* call rax */
    hx87_e8(b, 0xff);
    hx87_e8(b, 0xd0);

    for (i = 0; i < vec_count; i++) {
        hx87_vec_rsp(b, (int)i, shadow + i * vec_stride, false, use_avx);
    }

    hx87_add_rsp(b, frame);

    if (win64_abi) {
        hx87_pop(b, HX87_R11);
        hx87_pop(b, HX87_R10);
        hx87_pop(b, HX87_R9);
        if (kind != 1) {
            hx87_pop(b, HX87_R8);
        }
    } else {
        hx87_pop(b, HX87_R11);
        hx87_pop(b, HX87_R10);
        hx87_pop(b, HX87_R9);
        if (kind != 1) {
            hx87_pop(b, HX87_R8);
        }
        hx87_pop(b, HX87_RDI);
        hx87_pop(b, HX87_RSI);
    }

    if (kind == 0) {
        hx87_pop(b, HX87_RDX);
        hx87_pop(b, HX87_RCX);
        hx87_pop(b, HX87_RAX);
        hx87_e8(b, 0xc3); /* ret */
    } else {
        hx87_pop(b, HX87_R8);
        hx87_pop(b, HX87_RDX);
        hx87_pop(b, HX87_RCX);
        hx87_pop(b, HX87_RAX);
        hx87_e8(b, 0xc2); /* ret 8 */
        hx87_e8(b, 0x08);
        hx87_e8(b, 0x00);
    }
    return entry;
}

/*
 * Emit check that floatx80 at [ptr_reg] (rcx or r8) is normal (or zero).
 * Matches fpu_helper.c fx_normal / fx_normal_or_zero exactly:
 *   normal: ((exp & 0x7fff) - 1) < 0x7ffe && (low >> 63) != 0
 *   zero:   (exp & 0x7fff) == 0 && low == 0
 * Clobbers edx; appends slow-branch patch pointers to slow_patches[*nslow].
 */
static void hx87_emit_check_f80(HX87EmitBuf *b, int ptr_reg, bool allow_zero,
                                uint8_t **slow_patches, int *nslow)
{
    /* movzx edx, word ptr [ptr_reg + 8] */
    if (ptr_reg >= 8) {
        hx87_e8(b, 0x41);
    }
    hx87_e8(b, 0x0f);
    hx87_e8(b, 0xb7);
    hx87_e8(b, (uint8_t)(0x40 | (HX87_RDX << 3) | (ptr_reg & 7)));
    hx87_e8(b, 0x08);
    /* and edx, 0x7fff */
    hx87_e8(b, 0x81);
    hx87_e8(b, 0xe2);
    hx87_e32(b, 0x7fff);

    if (allow_zero) {
        uint8_t *j_check_zero;
        uint8_t *j_ok;

        /* sub edx, 1; cmp edx, 0x7ffe; jae check_zero */
        hx87_e8(b, 0x83);
        hx87_e8(b, 0xea);
        hx87_e8(b, 0x01);
        hx87_e8(b, 0x81);
        hx87_e8(b, 0xfa);
        hx87_e32(b, 0x7ffe);
        j_check_zero = hx87_jcc8_fwd(b, HX87_CC_AE);

        /* test byte ptr [ptr_reg + 7], 0x80; je slow; jmp ok */
        if (ptr_reg >= 8) {
            hx87_e8(b, 0x41);
        }
        hx87_e8(b, 0xf6);
        hx87_e8(b, (uint8_t)(0x40 | (ptr_reg & 7)));
        hx87_e8(b, 0x07);
        hx87_e8(b, 0x80);
        slow_patches[(*nslow)++] = hx87_jcc32_fwd(b, HX87_CC_E);
        j_ok = hx87_jmp8_fwd(b);

        /* check_zero: cmp edx, -1 (exp was 0); jne slow */
        hx87_patch8(b, j_check_zero);
        hx87_e8(b, 0x83);
        hx87_e8(b, 0xfa);
        hx87_e8(b, 0xff);
        slow_patches[(*nslow)++] = hx87_jcc32_fwd(b, HX87_CC_NE);
        /* cmp qword ptr [ptr_reg], 0; jne slow */
        hx87_e8(b, (ptr_reg >= 8) ? 0x49 : 0x48);
        hx87_e8(b, 0x83);
        hx87_e8(b, (uint8_t)(0x38 | (ptr_reg & 7)));
        hx87_e8(b, 0x00);
        slow_patches[(*nslow)++] = hx87_jcc32_fwd(b, HX87_CC_NE);

        hx87_patch8(b, j_ok);
    } else {
        /* Strictly normal (non-zero): (exp - 1) < 0x7ffe && (low >> 63) != 0 */
        hx87_e8(b, 0x83);
        hx87_e8(b, 0xea);
        hx87_e8(b, 0x01);
        hx87_e8(b, 0x81);
        hx87_e8(b, 0xfa);
        hx87_e32(b, 0x7ffe);
        slow_patches[(*nslow)++] = hx87_jcc32_fwd(b, HX87_CC_AE);

        if (ptr_reg >= 8) {
            hx87_e8(b, 0x41);
        }
        hx87_e8(b, 0xf6);
        hx87_e8(b, (uint8_t)(0x40 | (ptr_reg & 7)));
        hx87_e8(b, 0x07);
        hx87_e8(b, 0x80);
        slow_patches[(*nslow)++] = hx87_jcc32_fwd(b, HX87_CC_E);
    }
}

static void hx87_emit_fldt(HX87EmitBuf *b, int ptr_reg)
{
    if (ptr_reg >= 8) {
        hx87_e8(b, 0x41);
    }
    hx87_e8(b, 0xdb);
    hx87_e8(b, (uint8_t)(0x28 | (ptr_reg & 7)));
}

static void hx87_emit_fstpt(HX87EmitBuf *b, int ptr_reg)
{
    if (ptr_reg >= 8) {
        hx87_e8(b, 0x41);
    }
    hx87_e8(b, 0xdb);
    hx87_e8(b, (uint8_t)(0x38 | (ptr_reg & 7)));
}

/*
 * Capture hardware x87 SW.C1 (bit 9, round-up indicator) into env->fpus
 * at natural 16-bit width, preserving all other env->fpus bits.
 * Clobbers eax and edx; must run immediately after the x87 arithmetic op
 * and before fstpt.
 */
static void hx87_emit_update_c1(HX87EmitBuf *b, const TCGX86Hx87Config *cfg)
{
    /* fnstsw ax */
    hx87_e8(b, 0xdf);
    hx87_e8(b, 0xe0);
    /* and eax, 0x0200 */
    hx87_e8(b, 0x25);
    hx87_e32(b, 0x0200U);
    /* movzx edx, word ptr [rbp + ofs_fpus] */
    hx87_e8(b, 0x0f);
    hx87_e8(b, 0xb7);
    hx87_e8(b, 0x95);
    hx87_e32(b, (uint32_t)cfg->ofs_fpus);
    /* and edx, ~0x0200 */
    hx87_e8(b, 0x81);
    hx87_e8(b, 0xe2);
    hx87_e32(b, 0xfffffdffU);
    /* or edx, eax */
    hx87_e8(b, 0x09);
    hx87_e8(b, 0xc2);
    /* mov word ptr [rbp + ofs_fpus], dx */
    hx87_e8(b, 0x66);
    hx87_e8(b, 0x89);
    hx87_e8(b, 0x95);
    hx87_e32(b, (uint32_t)cfg->ofs_fpus);
}

/*
 * Capture hardware x87 comparison condition codes C3, C2, C0 (0x4500) into
 * env->fpus and clear C1 (mask ~0x4700), matching architectural FCOM/FCOMP.
 * Clobbers eax and edx.
 */
static void hx87_emit_update_fcom_cc(HX87EmitBuf *b,
                                     const TCGX86Hx87Config *cfg)
{
    /* fnstsw ax */
    hx87_e8(b, 0xdf);
    hx87_e8(b, 0xe0);
    /* and eax, 0x4500 */
    hx87_e8(b, 0x25);
    hx87_e32(b, 0x4500U);
    /* movzx edx, word ptr [rbp + ofs_fpus] */
    hx87_e8(b, 0x0f);
    hx87_e8(b, 0xb7);
    hx87_e8(b, 0x95);
    hx87_e32(b, (uint32_t)cfg->ofs_fpus);
    /* and edx, ~0x4700 */
    hx87_e8(b, 0x81);
    hx87_e8(b, 0xe2);
    hx87_e32(b, 0xffffb8ffU);
    /* or edx, eax */
    hx87_e8(b, 0x09);
    hx87_e8(b, 0xc2);
    /* mov word ptr [rbp + ofs_fpus], dx */
    hx87_e8(b, 0x66);
    hx87_e8(b, 0x89);
    hx87_e8(b, 0x95);
    hx87_e32(b, (uint32_t)cfg->ofs_fpus);
}

/*
 * Opt-in atomic counter increment for Y2KBOX_FP_PATH_STATS=1.
 * Emits zero bytes when ptr == NULL (default production configuration).
 * Clobbers rdx.
 */
static void hx87_emit_inc_counter(HX87EmitBuf *b, uint64_t *ptr)
{
    if (!ptr) {
        return;
    }
    /* movabs rdx, imm64 */
    hx87_e8(b, 0x48);
    hx87_e8(b, 0xba);
    hx87_e64(b, (uintptr_t)ptr);
    /* lock inc qword ptr [rdx] */
    hx87_e8(b, 0xf0);
    hx87_e8(b, 0x48);
    hx87_e8(b, 0xff);
    hx87_e8(b, 0x02);
}

/*
 * Emit trampoline for m32/m64 arithmetic:
 *   op_idx: 0=add, 1=mul, 2=sub (ST0-mem), 3=subr (mem-ST0),
 *           4=div (ST0/mem), 5=divr (mem/ST0).
 * Input: eax/rax = float32/float64 bits, rbp = env. Preserves ALL GPRs/YMMs.
 */
static uint8_t *hx87_emit_m32_m64(HX87EmitBuf *b, const TCGX86Hx87Config *cfg,
                                  const uint8_t *slow_stub, int op_idx,
                                  bool is_f64, void *helper_fn)
{
    static const uint8_t mem_modrm_ext[6] = { 0, 1, 4, 5, 6, 7 };
    uint8_t *slow_patches[10];
    int nslow = 0;
    uint8_t *entry;
    int i;

    hx87_align16(b);
    entry = b->ptr;

    hx87_push(b, HX87_RAX); /* [rsp + 16] = val */
    hx87_push(b, HX87_RCX);
    hx87_push(b, HX87_RDX);

    /* cmp byte ptr [rbp + ofs_hx87_sw_dirty], 0; je slow */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbd);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_sw_dirty);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_E);

    /* Validate mem operand in eax/rax: normal (or zero unless op_idx == 4 div) */
    if (!is_f64) {
        /* mov edx, eax; and edx, 0x7fffffff */
        hx87_e8(b, 0x89);
        hx87_e8(b, 0xc2);
        hx87_e8(b, 0x81);
        hx87_e8(b, 0xe2);
        hx87_e32(b, 0x7fffffffU);
        if (op_idx == 4) {
            /* Must be normal: (abs - 0x00800000) < (0x7f800000 - 0x00800000) */
            hx87_e8(b, 0x81);
            hx87_e8(b, 0xea);
            hx87_e32(b, 0x00800000U);
            hx87_e8(b, 0x81);
            hx87_e8(b, 0xfa);
            hx87_e32(b, 0x7f000000U);
            slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_AE);
        } else {
            uint8_t *j_ok;
            /* test edx, edx; je ok */
            hx87_e8(b, 0x85);
            hx87_e8(b, 0xd2);
            j_ok = hx87_jcc8_fwd(b, HX87_CC_E);
            hx87_e8(b, 0x81);
            hx87_e8(b, 0xea);
            hx87_e32(b, 0x00800000U);
            hx87_e8(b, 0x81);
            hx87_e8(b, 0xfa);
            hx87_e32(b, 0x7f000000U);
            slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_AE);
            hx87_patch8(b, j_ok);
        }
    } else {
        /* mov rdx, rax; shl rdx, 1 */
        hx87_e8(b, 0x48);
        hx87_e8(b, 0x89);
        hx87_e8(b, 0xc2);
        hx87_e8(b, 0x48);
        hx87_e8(b, 0xd1);
        hx87_e8(b, 0xe2);
        if (op_idx == 4) {
            /* shr rdx, 53; sub edx, 1; cmp edx, 0x7fe; jae slow */
            hx87_e8(b, 0x48);
            hx87_e8(b, 0xc1);
            hx87_e8(b, 0xea);
            hx87_e8(b, 53);
            hx87_e8(b, 0x83);
            hx87_e8(b, 0xea);
            hx87_e8(b, 0x01);
            hx87_e8(b, 0x81);
            hx87_e8(b, 0xfa);
            hx87_e32(b, 0x7feU);
            slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_AE);
        } else {
            uint8_t *j_ok;
            /* test rdx, rdx; je ok */
            hx87_e8(b, 0x48);
            hx87_e8(b, 0x85);
            hx87_e8(b, 0xd2);
            j_ok = hx87_jcc8_fwd(b, HX87_CC_E);
            hx87_e8(b, 0x48);
            hx87_e8(b, 0xc1);
            hx87_e8(b, 0xea);
            hx87_e8(b, 53);
            hx87_e8(b, 0x83);
            hx87_e8(b, 0xea);
            hx87_e8(b, 0x01);
            hx87_e8(b, 0x81);
            hx87_e8(b, 0xfa);
            hx87_e32(b, 0x7feU);
            slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_AE);
            hx87_patch8(b, j_ok);
        }
    }

    /* ecx = env->fpstt & 7 */
    hx87_e8(b, 0x8b);
    hx87_e8(b, 0x8d);
    hx87_e32(b, (uint32_t)cfg->ofs_fpstt);
    hx87_e8(b, 0x83);
    hx87_e8(b, 0xe1);
    hx87_e8(b, 0x07);

    /* Stack-underflow guard: cmp byte ptr [rbp + rcx + ofs_fptags], 0; jne slow */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbc);
    hx87_e8(b, 0x0d);
    hx87_e32(b, (uint32_t)cfg->ofs_fptags);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_NE);

    /* rcx = &env->fpregs[ecx] */
    hx87_e8(b, 0xc1);
    hx87_e8(b, 0xe1);
    hx87_e8(b, 0x04);
    hx87_e8(b, 0x48);
    hx87_e8(b, 0x8d);
    hx87_e8(b, 0x8c);
    hx87_e8(b, 0x0d);
    hx87_e32(b, (uint32_t)cfg->ofs_fpregs);

    /* Validate ST0: normal (or zero unless op_idx == 5 divr where ST0 is divisor) */
    hx87_emit_check_f80(b, HX87_RCX, op_idx != 5, slow_patches, &nslow);

    /* fldt [rcx]; f<op>s/l [rsp + 16]; update SW.C1; fstpt [rcx] */
    hx87_emit_fldt(b, HX87_RCX);
    hx87_e8(b, is_f64 ? 0xdc : 0xd8);
    hx87_e8(b, (uint8_t)(0x44 | (mem_modrm_ext[op_idx] << 3)));
    hx87_e8(b, 0x24);
    hx87_e8(b, 16);
    hx87_emit_update_c1(b, cfg);
    hx87_emit_fstpt(b, HX87_RCX);

    hx87_emit_inc_counter(b, cfg->fast_hits_ptr);
    hx87_emit_inc_counter(b, cfg->jit_fast_hits_ptr);

    hx87_pop(b, HX87_RDX);
    hx87_pop(b, HX87_RCX);
    hx87_pop(b, HX87_RAX);
    hx87_e8(b, 0xc3);

    /* slow: */
    for (i = 0; i < nslow; i++) {
        hx87_patch32(b, slow_patches[i]);
    }
    /* movabs rax, helper_fn; jmp slow_stub */
    hx87_e8(b, 0x48);
    hx87_e8(b, 0xb8);
    hx87_e64(b, (uintptr_t)helper_fn);
    hx87_jmp_target(b, slow_stub);
    return entry;
}

/*
 * Emit trampoline for register-register arithmetic:
 *   mode == 0: ST0 = ST0 op STN
 *   mode == 1: STN = STN op ST0
 *   mode == 2: STN = STN op ST0; fpop(env)
 *   op_idx: 0=add, 1=mul, 2=sub (dst-src), 3=subr (src-dst),
 *           4=div (dst/src), 5=divr (src/dst).
 *
 * After fldt [b]; fldt [a] (st(0)=a, st(1)=b):
 *   DE C1 (faddp):  st(1) = b + a = a + b
 *   DE C9 (fmulp):  st(1) = b * a = a * b
 *   DE E1 (fsubrp): st(1) = a - b  (Intel encoding: DE E0+i is FSUBRP ST(i),ST(0))
 *   DE F1 (fdivrp): st(1) = a / b  (Intel encoding: DE F0+i is FDIVRP ST(i),ST(0))
 */
static uint8_t *hx87_emit_reg(HX87EmitBuf *b, const TCGX86Hx87Config *cfg,
                              const uint8_t *slow_stub, int mode, int op_idx,
                              void *helper_fn)
{
    uint8_t *slow_patches[12];
    int nslow = 0;
    uint8_t *entry;
    int p_dst = (mode == 0) ? HX87_RCX : HX87_R8;
    int p_src = (mode == 0) ? HX87_R8 : HX87_RCX;
    bool rev = (op_idx == 3 || op_idx == 5);
    bool is_div = (op_idx == 4 || op_idx == 5);
    int p_a = rev ? p_src : p_dst;
    int p_b = rev ? p_dst : p_src;
    uint8_t op2;
    int i;

    switch (op_idx) {
    case 0: op2 = 0xc1; break; /* faddp  st(1), st(0) -> a + b */
    case 1: op2 = 0xc9; break; /* fmulp  st(1), st(0) -> a * b */
    case 2:
    case 3: op2 = 0xe1; break; /* fsubrp st(1), st(0) -> a - b */
    default: op2 = 0xf1; break; /* fdivrp st(1), st(0) -> a / b */
    }

    hx87_align16(b);
    entry = b->ptr;

    hx87_push(b, HX87_RAX);
    hx87_push(b, HX87_RCX);
    hx87_push(b, HX87_RDX);
    hx87_push(b, HX87_R8);
    /* [rsp + 40] = st_index */

    /* cmp byte ptr [rbp + ofs_hx87_sw_dirty], 0; je slow */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbd);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_sw_dirty);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_E);

    /* eax = env->fpstt & 7 (preserved across checks for fpop) */
    hx87_e8(b, 0x8b);
    hx87_e8(b, 0x85);
    hx87_e32(b, (uint32_t)cfg->ofs_fpstt);
    hx87_e8(b, 0x83);
    hx87_e8(b, 0xe0);
    hx87_e8(b, 0x07);

    /* Stack-underflow guard for ST0: cmp byte ptr [rbp + rax + ofs_fptags], 0; jne slow */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbc);
    hx87_e8(b, 0x05);
    hx87_e32(b, (uint32_t)cfg->ofs_fptags);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_NE);

    /* rcx = &env->fpregs[eax] */
    hx87_e8(b, 0x89);
    hx87_e8(b, 0xc1); /* mov ecx, eax */
    hx87_e8(b, 0xc1);
    hx87_e8(b, 0xe1);
    hx87_e8(b, 0x04); /* shl ecx, 4 */
    hx87_e8(b, 0x48);
    hx87_e8(b, 0x8d);
    hx87_e8(b, 0x8c);
    hx87_e8(b, 0x0d);
    hx87_e32(b, (uint32_t)cfg->ofs_fpregs);

    /* edx = (eax + st_index) & 7 */
    hx87_e8(b, 0x8b);
    hx87_e8(b, 0x54);
    hx87_e8(b, 0x24);
    hx87_e8(b, 40);   /* mov edx, [rsp + 40] */
    hx87_e8(b, 0x01);
    hx87_e8(b, 0xc2); /* add edx, eax */
    hx87_e8(b, 0x83);
    hx87_e8(b, 0xe2);
    hx87_e8(b, 0x07); /* and edx, 7 */

    /* Stack-underflow guard for STN: cmp byte ptr [rbp + rdx + ofs_fptags], 0; jne slow */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbc);
    hx87_e8(b, 0x15);
    hx87_e32(b, (uint32_t)cfg->ofs_fptags);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_NE);

    /* r8 = &env->fpregs[edx] */
    hx87_e8(b, 0xc1);
    hx87_e8(b, 0xe2);
    hx87_e8(b, 0x04); /* shl edx, 4 */
    hx87_e8(b, 0x4c);
    hx87_e8(b, 0x8d);
    hx87_e8(b, 0x84);
    hx87_e8(b, 0x15);
    hx87_e32(b, (uint32_t)cfg->ofs_fpregs);

    /* Validate *p_a (normal or zero) and *p_b (normal if div, else normal or zero) */
    hx87_emit_check_f80(b, p_a, true, slow_patches, &nslow);
    hx87_emit_check_f80(b, p_b, !is_div, slow_patches, &nslow);

    /* fldt [p_b]; fldt [p_a]; op */
    hx87_emit_fldt(b, p_b);
    hx87_emit_fldt(b, p_a);
    hx87_e8(b, 0xde);
    hx87_e8(b, op2);

    if (mode == 2) {
        /*
         * fpop(env): env->fptags[eax] = 1; env->fpstt = (eax + 1) & 7;
         * Integer-only update before hx87_emit_update_c1 (which clobbers eax)
         * and fstpt [p_dst] (p_dst = r8, disjoint from fptags/fpstt).
         */
        /* mov byte ptr [rbp + rax + ofs_fptags], 1 */
        hx87_e8(b, 0xc6);
        hx87_e8(b, 0x84);
        hx87_e8(b, 0x05);
        hx87_e32(b, (uint32_t)cfg->ofs_fptags);
        hx87_e8(b, 0x01);
        /* add eax, 1; and eax, 7; mov [rbp + ofs_fpstt], eax */
        hx87_e8(b, 0x83);
        hx87_e8(b, 0xc0);
        hx87_e8(b, 0x01);
        hx87_e8(b, 0x83);
        hx87_e8(b, 0xe0);
        hx87_e8(b, 0x07);
        hx87_e8(b, 0x89);
        hx87_e8(b, 0x85);
        hx87_e32(b, (uint32_t)cfg->ofs_fpstt);
    }

    /* Capture SW.C1 before fstpt, then store result into [p_dst] */
    hx87_emit_update_c1(b, cfg);
    hx87_emit_fstpt(b, p_dst);

    hx87_emit_inc_counter(b, cfg->fast_hits_ptr);
    hx87_emit_inc_counter(b, cfg->jit_fast_hits_ptr);

    hx87_pop(b, HX87_R8);
    hx87_pop(b, HX87_RDX);
    hx87_pop(b, HX87_RCX);
    hx87_pop(b, HX87_RAX);
    hx87_e8(b, 0xc2); /* ret 8 */
    hx87_e8(b, 0x08);
    hx87_e8(b, 0x00);

    /* slow: */
    for (i = 0; i < nslow; i++) {
        hx87_patch32(b, slow_patches[i]);
    }
    hx87_e8(b, 0x48);
    hx87_e8(b, 0xb8);
    hx87_e64(b, (uintptr_t)helper_fn);
    hx87_jmp_target(b, slow_stub);
    return entry;
}

/*
 * Emit trampoline for 32-bit signed integer memory arithmetic (DA /op):
 *   op_idx: 0=fiaddl, 1=fimull, 2=fisubl, 3=fisubrl, 4=fidivl, 5=fidivrl.
 * Input: eax = signed int32, rbp = env. Preserves ALL GPRs/YMMs.
 */
static uint8_t *hx87_emit_fi32(HX87EmitBuf *b, const TCGX86Hx87Config *cfg,
                               const uint8_t *slow_stub, int op_idx,
                               void *helper_fn)
{
    static const uint8_t mem_modrm_ext[6] = { 0, 1, 4, 5, 6, 7 };
    uint8_t *slow_patches[10];
    int nslow = 0;
    uint8_t *entry;
    int i;

    hx87_align16(b);
    entry = b->ptr;

    hx87_push(b, HX87_RAX); /* [rsp + 16] = int32 val */
    hx87_push(b, HX87_RCX);
    hx87_push(b, HX87_RDX);

    /* cmp byte ptr [rbp + ofs_hx87_sw_dirty], 0; je slow */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbd);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_sw_dirty);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_E);

    if (op_idx == 4) {
        /* fidivl: divisor == 0 -> slow (#Z / #I) */
        hx87_e8(b, 0x85);
        hx87_e8(b, 0xc0);
        slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_E);
    }

    /* ecx = env->fpstt & 7 */
    hx87_e8(b, 0x8b);
    hx87_e8(b, 0x8d);
    hx87_e32(b, (uint32_t)cfg->ofs_fpstt);
    hx87_e8(b, 0x83);
    hx87_e8(b, 0xe1);
    hx87_e8(b, 0x07);

    /* Stack-underflow guard: cmp byte ptr [rbp + rcx + ofs_fptags], 0; jne slow */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbc);
    hx87_e8(b, 0x0d);
    hx87_e32(b, (uint32_t)cfg->ofs_fptags);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_NE);

    /* rcx = &env->fpregs[ecx] */
    hx87_e8(b, 0xc1);
    hx87_e8(b, 0xe1);
    hx87_e8(b, 0x04);
    hx87_e8(b, 0x48);
    hx87_e8(b, 0x8d);
    hx87_e8(b, 0x8c);
    hx87_e8(b, 0x0d);
    hx87_e32(b, (uint32_t)cfg->ofs_fpregs);

    /* Validate ST0: normal (or zero unless op_idx == 5 fidivrl) */
    hx87_emit_check_f80(b, HX87_RCX, op_idx != 5, slow_patches, &nslow);

    /* fldt [rcx]; fi<op>l [rsp + 16]; update SW.C1; fstpt [rcx] */
    hx87_emit_fldt(b, HX87_RCX);
    hx87_e8(b, 0xda);
    hx87_e8(b, (uint8_t)(0x44 | (mem_modrm_ext[op_idx] << 3)));
    hx87_e8(b, 0x24);
    hx87_e8(b, 16);
    hx87_emit_update_c1(b, cfg);
    hx87_emit_fstpt(b, HX87_RCX);

    hx87_emit_inc_counter(b, cfg->fast_hits_ptr);
    hx87_emit_inc_counter(b, cfg->jit_fast_hits_ptr);

    hx87_pop(b, HX87_RDX);
    hx87_pop(b, HX87_RCX);
    hx87_pop(b, HX87_RAX);
    hx87_e8(b, 0xc3);

    /* slow: */
    for (i = 0; i < nslow; i++) {
        hx87_patch32(b, slow_patches[i]);
    }
    hx87_e8(b, 0x48);
    hx87_e8(b, 0xb8);
    hx87_e64(b, (uintptr_t)helper_fn);
    hx87_jmp_target(b, slow_stub);
    return entry;
}

/*
 * Emit trampoline for memory compare:
 *   mem_kind: 0=f32 (fcoms/fcomps), 1=f64 (fcoml/fcompl), 2=i32 (ficoml/ficompl).
 * Input: eax/rax = operand bits, rbp = env. Preserves ALL GPRs/YMMs.
 */
static uint8_t *hx87_emit_fcom_m(HX87EmitBuf *b, const TCGX86Hx87Config *cfg,
                                 const uint8_t *slow_stub, int mem_kind,
                                 bool do_pop, void *helper_fn)
{
    uint8_t *slow_patches[10];
    int nslow = 0;
    uint8_t *entry;
    int i;

    hx87_align16(b);
    entry = b->ptr;

    hx87_push(b, HX87_RAX); /* [rsp + 16] = val */
    hx87_push(b, HX87_RCX);
    hx87_push(b, HX87_RDX);

    /* cmp byte ptr [rbp + ofs_hx87_sw_dirty], 0; je slow */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbd);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_sw_dirty);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_E);

    if (mem_kind == 0) {
        uint8_t *j_ok;
        /* f32 normal or zero */
        hx87_e8(b, 0x89);
        hx87_e8(b, 0xc2);
        hx87_e8(b, 0x81);
        hx87_e8(b, 0xe2);
        hx87_e32(b, 0x7fffffffU);
        hx87_e8(b, 0x85);
        hx87_e8(b, 0xd2);
        j_ok = hx87_jcc8_fwd(b, HX87_CC_E);
        hx87_e8(b, 0x81);
        hx87_e8(b, 0xea);
        hx87_e32(b, 0x00800000U);
        hx87_e8(b, 0x81);
        hx87_e8(b, 0xfa);
        hx87_e32(b, 0x7f000000U);
        slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_AE);
        hx87_patch8(b, j_ok);
    } else if (mem_kind == 1) {
        uint8_t *j_ok;
        /* f64 normal or zero */
        hx87_e8(b, 0x48);
        hx87_e8(b, 0x89);
        hx87_e8(b, 0xc2);
        hx87_e8(b, 0x48);
        hx87_e8(b, 0xd1);
        hx87_e8(b, 0xe2);
        hx87_e8(b, 0x48);
        hx87_e8(b, 0x85);
        hx87_e8(b, 0xd2);
        j_ok = hx87_jcc8_fwd(b, HX87_CC_E);
        hx87_e8(b, 0x48);
        hx87_e8(b, 0xc1);
        hx87_e8(b, 0xea);
        hx87_e8(b, 53);
        hx87_e8(b, 0x83);
        hx87_e8(b, 0xea);
        hx87_e8(b, 0x01);
        hx87_e8(b, 0x81);
        hx87_e8(b, 0xfa);
        hx87_e32(b, 0x7feU);
        slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_AE);
        hx87_patch8(b, j_ok);
    }

    /* eax = env->fpstt & 7 (preserved across check_f80 for fpop) */
    hx87_e8(b, 0x8b);
    hx87_e8(b, 0x85);
    hx87_e32(b, (uint32_t)cfg->ofs_fpstt);
    hx87_e8(b, 0x83);
    hx87_e8(b, 0xe0);
    hx87_e8(b, 0x07);

    /* Stack-underflow guard: cmp byte ptr [rbp + rax + ofs_fptags], 0; jne slow */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbc);
    hx87_e8(b, 0x05);
    hx87_e32(b, (uint32_t)cfg->ofs_fptags);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_NE);

    /* rcx = &env->fpregs[eax] */
    hx87_e8(b, 0x89);
    hx87_e8(b, 0xc1);
    hx87_e8(b, 0xc1);
    hx87_e8(b, 0xe1);
    hx87_e8(b, 0x04);
    hx87_e8(b, 0x48);
    hx87_e8(b, 0x8d);
    hx87_e8(b, 0x8c);
    hx87_e8(b, 0x0d);
    hx87_e32(b, (uint32_t)cfg->ofs_fpregs);

    /* Validate ST0: normal or zero */
    hx87_emit_check_f80(b, HX87_RCX, true, slow_patches, &nslow);

    /* fldt [rcx]; fcomp(s|l)/ficompl [rsp + 16] (pops host st(0)) */
    hx87_emit_fldt(b, HX87_RCX);
    hx87_e8(b, mem_kind == 0 ? 0xd8 : (mem_kind == 1 ? 0xdc : 0xda));
    hx87_e8(b, 0x5c);
    hx87_e8(b, 0x24);
    hx87_e8(b, 16);

    if (do_pop) {
        /* fpop(env) before hx87_emit_update_fcom_cc clobbers eax */
        hx87_e8(b, 0xc6);
        hx87_e8(b, 0x84);
        hx87_e8(b, 0x05);
        hx87_e32(b, (uint32_t)cfg->ofs_fptags);
        hx87_e8(b, 0x01);
        hx87_e8(b, 0x83);
        hx87_e8(b, 0xc0);
        hx87_e8(b, 0x01);
        hx87_e8(b, 0x83);
        hx87_e8(b, 0xe0);
        hx87_e8(b, 0x07);
        hx87_e8(b, 0x89);
        hx87_e8(b, 0x85);
        hx87_e32(b, (uint32_t)cfg->ofs_fpstt);
    }

    hx87_emit_update_fcom_cc(b, cfg);

    hx87_emit_inc_counter(b, cfg->fast_hits_ptr);
    hx87_emit_inc_counter(b, cfg->jit_fast_hits_ptr);

    hx87_pop(b, HX87_RDX);
    hx87_pop(b, HX87_RCX);
    hx87_pop(b, HX87_RAX);
    hx87_e8(b, 0xc3);

    /* slow: */
    for (i = 0; i < nslow; i++) {
        hx87_patch32(b, slow_patches[i]);
    }
    hx87_e8(b, 0x48);
    hx87_e8(b, 0xb8);
    hx87_e64(b, (uintptr_t)helper_fn);
    hx87_jmp_target(b, slow_stub);
    return entry;
}

/*
 * Emit trampoline for register-register compare (FCOM / FCOMP ST(0), ST(i)).
 * Input: [rsp + 8] = st_index (popped via ret 8), rbp = env.
 */
static uint8_t *hx87_emit_fcom_reg(HX87EmitBuf *b, const TCGX86Hx87Config *cfg,
                                   const uint8_t *slow_stub, bool do_pop,
                                   void *helper_fn)
{
    uint8_t *slow_patches[12];
    int nslow = 0;
    uint8_t *entry;
    int i;

    hx87_align16(b);
    entry = b->ptr;

    hx87_push(b, HX87_RAX);
    hx87_push(b, HX87_RCX);
    hx87_push(b, HX87_RDX);
    hx87_push(b, HX87_R8);
    /* [rsp + 40] = st_index */

    /* cmp byte ptr [rbp + ofs_hx87_sw_dirty], 0; je slow */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbd);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_sw_dirty);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_E);

    /* eax = env->fpstt & 7 (preserved across checks for fpop) */
    hx87_e8(b, 0x8b);
    hx87_e8(b, 0x85);
    hx87_e32(b, (uint32_t)cfg->ofs_fpstt);
    hx87_e8(b, 0x83);
    hx87_e8(b, 0xe0);
    hx87_e8(b, 0x07);

    /* Stack-underflow guard for ST0 */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbc);
    hx87_e8(b, 0x05);
    hx87_e32(b, (uint32_t)cfg->ofs_fptags);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_NE);

    /* rcx = &env->fpregs[eax] */
    hx87_e8(b, 0x89);
    hx87_e8(b, 0xc1);
    hx87_e8(b, 0xc1);
    hx87_e8(b, 0xe1);
    hx87_e8(b, 0x04);
    hx87_e8(b, 0x48);
    hx87_e8(b, 0x8d);
    hx87_e8(b, 0x8c);
    hx87_e8(b, 0x0d);
    hx87_e32(b, (uint32_t)cfg->ofs_fpregs);

    /* edx = (eax + [rsp + 40]) & 7 */
    hx87_e8(b, 0x8b);
    hx87_e8(b, 0x54);
    hx87_e8(b, 0x24);
    hx87_e8(b, 40);
    hx87_e8(b, 0x01);
    hx87_e8(b, 0xc2);
    hx87_e8(b, 0x83);
    hx87_e8(b, 0xe2);
    hx87_e8(b, 0x07);

    /* Stack-underflow guard for STN */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbc);
    hx87_e8(b, 0x15);
    hx87_e32(b, (uint32_t)cfg->ofs_fptags);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_NE);

    /* r8 = &env->fpregs[edx] */
    hx87_e8(b, 0xc1);
    hx87_e8(b, 0xe2);
    hx87_e8(b, 0x04);
    hx87_e8(b, 0x4c);
    hx87_e8(b, 0x8d);
    hx87_e8(b, 0x84);
    hx87_e8(b, 0x15);
    hx87_e32(b, (uint32_t)cfg->ofs_fpregs);

    /* Validate ST0 and STN (normal or zero) */
    hx87_emit_check_f80(b, HX87_RCX, true, slow_patches, &nslow);
    hx87_emit_check_f80(b, HX87_R8, true, slow_patches, &nslow);

    /* fldt [r8]; fldt [rcx]; fcompp (compares ST0 vs STN, pops both) */
    hx87_emit_fldt(b, HX87_R8);
    hx87_emit_fldt(b, HX87_RCX);
    hx87_e8(b, 0xde);
    hx87_e8(b, 0xd9);

    if (do_pop) {
        hx87_e8(b, 0xc6);
        hx87_e8(b, 0x84);
        hx87_e8(b, 0x05);
        hx87_e32(b, (uint32_t)cfg->ofs_fptags);
        hx87_e8(b, 0x01);
        hx87_e8(b, 0x83);
        hx87_e8(b, 0xc0);
        hx87_e8(b, 0x01);
        hx87_e8(b, 0x83);
        hx87_e8(b, 0xe0);
        hx87_e8(b, 0x07);
        hx87_e8(b, 0x89);
        hx87_e8(b, 0x85);
        hx87_e32(b, (uint32_t)cfg->ofs_fpstt);
    }

    hx87_emit_update_fcom_cc(b, cfg);

    hx87_emit_inc_counter(b, cfg->fast_hits_ptr);
    hx87_emit_inc_counter(b, cfg->jit_fast_hits_ptr);

    hx87_pop(b, HX87_R8);
    hx87_pop(b, HX87_RDX);
    hx87_pop(b, HX87_RCX);
    hx87_pop(b, HX87_RAX);
    hx87_e8(b, 0xc2); /* ret 8 */
    hx87_e8(b, 0x08);
    hx87_e8(b, 0x00);

    /* slow: */
    for (i = 0; i < nslow; i++) {
        hx87_patch32(b, slow_patches[i]);
    }
    hx87_e8(b, 0x48);
    hx87_e8(b, 0xb8);
    hx87_e64(b, (uintptr_t)helper_fn);
    hx87_jmp_target(b, slow_stub);
    return entry;
}

static bool hx87_emit_all_trampolines(HX87EmitBuf *b,
                                      const TCGX86Hx87Config *cfg,
                                      bool win64_abi, bool use_avx,
                                      uint8_t *entries[TCG_X86_HX87_OP_COUNT])
{
    uint8_t *slow_m = hx87_emit_slow_stub(b, 0, win64_abi, use_avx);
    uint8_t *slow_r = hx87_emit_slow_stub(b, 1, win64_abi, use_avx);
    int i;

    for (i = 0; i < 6; i++) {
        int op = TCG_X86_HX87_FADDS + i;
        entries[op] = hx87_emit_m32_m64(b, cfg, slow_m, i, false,
                                        cfg->helpers[op]);
    }
    for (i = 0; i < 6; i++) {
        int op = TCG_X86_HX87_FADDL + i;
        entries[op] = hx87_emit_m32_m64(b, cfg, slow_m, i, true,
                                        cfg->helpers[op]);
    }
    for (i = 0; i < 6; i++) {
        int op = TCG_X86_HX87_FADD_ST0_STN + i;
        entries[op] = hx87_emit_reg(b, cfg, slow_r, 0, i, cfg->helpers[op]);
    }
    for (i = 0; i < 6; i++) {
        int op = TCG_X86_HX87_FADD_STN_ST0 + i;
        entries[op] = hx87_emit_reg(b, cfg, slow_r, 1, i, cfg->helpers[op]);
    }
    for (i = 0; i < 6; i++) {
        int op = TCG_X86_HX87_FADDP_STN_ST0 + i;
        entries[op] = hx87_emit_reg(b, cfg, slow_r, 2, i, cfg->helpers[op]);
    }
    for (i = 0; i < 6; i++) {
        int op = TCG_X86_HX87_FIADDL + i;
        entries[op] = hx87_emit_fi32(b, cfg, slow_m, i, cfg->helpers[op]);
    }
    entries[TCG_X86_HX87_FCOMS] = hx87_emit_fcom_m(
        b, cfg, slow_m, 0, false, cfg->helpers[TCG_X86_HX87_FCOMS]);
    entries[TCG_X86_HX87_FCOMPS] = hx87_emit_fcom_m(
        b, cfg, slow_m, 0, true, cfg->helpers[TCG_X86_HX87_FCOMPS]);
    entries[TCG_X86_HX87_FCOML] = hx87_emit_fcom_m(
        b, cfg, slow_m, 1, false, cfg->helpers[TCG_X86_HX87_FCOML]);
    entries[TCG_X86_HX87_FCOMPL] = hx87_emit_fcom_m(
        b, cfg, slow_m, 1, true, cfg->helpers[TCG_X86_HX87_FCOMPL]);
    entries[TCG_X86_HX87_FICOML] = hx87_emit_fcom_m(
        b, cfg, slow_m, 2, false, cfg->helpers[TCG_X86_HX87_FICOML]);
    entries[TCG_X86_HX87_FICOMPL] = hx87_emit_fcom_m(
        b, cfg, slow_m, 2, true, cfg->helpers[TCG_X86_HX87_FICOMPL]);
    entries[TCG_X86_HX87_FCOM_ST0_STN] = hx87_emit_fcom_reg(
        b, cfg, slow_r, false, cfg->helpers[TCG_X86_HX87_FCOM_ST0_STN]);
    entries[TCG_X86_HX87_FCOMP_ST0_STN] = hx87_emit_fcom_reg(
        b, cfg, slow_r, true, cfg->helpers[TCG_X86_HX87_FCOMP_ST0_STN]);

    hx87_align16(b);
    return !b->overflow;
}
