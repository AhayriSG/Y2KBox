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
    HX87_CC_A  = 0x7,
    HX87_CC_NS = 0x9,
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

static void hx87_jcc32_back(HX87EmitBuf *b, int cc, const uint8_t *target)
{
    intptr_t disp = target - (b->ptr + 6);
    hx87_e8(b, 0x0f);
    hx87_e8(b, (uint8_t)(0x80 + cc));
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
 * kind == 0: m32/m64 (entry pushed rax, rcx, rdx; rsp%16==0; val at [rsp+16]; returns via ret)
 * kind == 1: reg     (entry pushed rax, rcx, rdx, r8; rsp%16==0; st_index at [rsp+40]; ret 8)
 * kind == 2: op0     (entry pushed rax, rcx, rdx; rsp%16==0; 1-arg fn(env); ret)
 * kind == 3: to_int  (entry pushed rcx, rdx; rsp%16==8; 1-arg int32/64 fn(env); ret in rax)
 * kind == 4: fcomi   (entry pushed rcx, rdx, r8; rsp%16==8; st_index at [rsp+32]; reloads eax=cc_src; ret 8)
 */
static uint8_t *hx87_emit_slow_stub(HX87EmitBuf *b, int kind,
                                    bool win64_abi, bool use_avx,
                                    size_t ofs_cc_src)
{
    uint8_t *entry;
    bool tramp_saved_r8 = (kind == 1 || kind == 4);
    uint32_t vec_stride = use_avx ? 32 : 16;
    /* Win64 only preserves XMM6..15 low 128b; YMM6..15 upper 128b are volatile. */
    uint32_t vec_count = (win64_abi && !use_avx) ? 6 : 16;
    uint32_t shadow = win64_abi ? 32 : 0;
    uint32_t align_pad = (kind == 1 || kind == 3) ? 8 : 0;
    uint32_t frame = shadow + vec_count * vec_stride + align_pad;
    uint32_t pushed_here;
    uint32_t arg2_ofs = 0;
    uint32_t i;

    hx87_align16(b);
    entry = b->ptr;

    if (win64_abi) {
        if (tramp_saved_r8) {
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
        if (!tramp_saved_r8) {
            hx87_push(b, HX87_R8);
        }
        hx87_push(b, HX87_R9);
        hx87_push(b, HX87_R10);
        hx87_push(b, HX87_R11);
        pushed_here = tramp_saved_r8 ? 40 : 48;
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
    } else if (kind == 1) {
        arg2_ofs = frame + pushed_here + 40; /* pushed imm8 = st_index */
    } else if (kind == 4) {
        arg2_ofs = frame + pushed_here + 32; /* pushed imm8 = st_index (no rax push) */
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
        } else if (kind == 1 || kind == 4) {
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
        } else if (kind == 1 || kind == 4) {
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

    if (kind == 4) {
        /* mov eax, dword ptr [rbp + ofs_cc_src] */
        hx87_e8(b, 0x8b);
        hx87_e8(b, 0x85);
        hx87_e32(b, (uint32_t)ofs_cc_src);
    }

    for (i = 0; i < vec_count; i++) {
        hx87_vec_rsp(b, (int)i, shadow + i * vec_stride, false, use_avx);
    }

    hx87_add_rsp(b, frame);

    if (win64_abi) {
        hx87_pop(b, HX87_R11);
        hx87_pop(b, HX87_R10);
        hx87_pop(b, HX87_R9);
        if (!tramp_saved_r8) {
            hx87_pop(b, HX87_R8);
        }
    } else {
        hx87_pop(b, HX87_R11);
        hx87_pop(b, HX87_R10);
        hx87_pop(b, HX87_R9);
        if (!tramp_saved_r8) {
            hx87_pop(b, HX87_R8);
        }
        hx87_pop(b, HX87_RDI);
        hx87_pop(b, HX87_RSI);
    }

    if (kind == 0 || kind == 2) {
        hx87_pop(b, HX87_RDX);
        hx87_pop(b, HX87_RCX);
        hx87_pop(b, HX87_RAX);
        hx87_e8(b, 0xc3); /* ret */
    } else if (kind == 3) {
        hx87_pop(b, HX87_RDX);
        hx87_pop(b, HX87_RCX);
        hx87_e8(b, 0xc3); /* ret (rax holds return value) */
    } else if (kind == 4) {
        hx87_pop(b, HX87_R8);
        hx87_pop(b, HX87_RDX);
        hx87_pop(b, HX87_RCX);
        hx87_e8(b, 0xc2); /* ret 8 (eax holds cc_src) */
        hx87_e8(b, 0x08);
        hx87_e8(b, 0x00);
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
 * Per-vCPU lock-free counter increment directly into CPUX86State [rbp + ofs].
 * Emits zero bytes when ofs == 0. Preserves all GPRs.
 */
static void hx87_emit_inc_env_counter(HX87EmitBuf *b, size_t ofs)
{
    if (!ofs) {
        return;
    }
    /* inc qword ptr [rbp + ofs] */
    hx87_e8(b, 0x48);
    hx87_e8(b, 0xff);
    hx87_e8(b, 0x85);
    hx87_e32(b, (uint32_t)ofs);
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

    hx87_emit_inc_env_counter(b, cfg->ofs_jit_fast_hits);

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

    hx87_emit_inc_env_counter(b, cfg->ofs_jit_fast_hits);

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

    hx87_emit_inc_env_counter(b, cfg->ofs_jit_fast_hits);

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

    hx87_emit_inc_env_counter(b, cfg->ofs_jit_fast_hits);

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

    hx87_emit_inc_env_counter(b, cfg->ofs_jit_fast_hits);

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
 * Emit trampoline for FTST (compare ST(0) against +0.0).
 * Preserves all host GPRs and XMM/YMM registers.
 */
static uint8_t *hx87_emit_ftst(HX87EmitBuf *b, const TCGX86Hx87Config *cfg,
                               const uint8_t *slow_stub, void *helper_fn)
{
    uint8_t *slow_patches[8];
    int nslow = 0;
    uint8_t *entry;
    int i;

    hx87_align16(b);
    entry = b->ptr;

    hx87_push(b, HX87_RAX);
    hx87_push(b, HX87_RCX);
    hx87_push(b, HX87_RDX);

    /* cmp byte ptr [rbp + ofs_hx87_sw_dirty], 0; je slow */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbd);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_sw_dirty);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_E);

    /* eax = env->fpstt & 7 */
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

    /* Validate ST0 (normal or zero) */
    hx87_emit_check_f80(b, HX87_RCX, true, slow_patches, &nslow);

    /* fldz; fldt [rcx]; fcompp (compares ST0 vs +0.0, pops both) */
    hx87_e8(b, 0xd9);
    hx87_e8(b, 0xee);
    hx87_emit_fldt(b, HX87_RCX);
    hx87_e8(b, 0xde);
    hx87_e8(b, 0xd9);

    hx87_emit_update_fcom_cc(b, cfg);

    hx87_emit_inc_env_counter(b, cfg->ofs_jit_fast_hits);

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
 * Emit trampoline for FCOMPP / FUCOMPP (compare ST(0) vs ST(1), pop twice).
 * Preserves all host GPRs and XMM/YMM registers.
 */
static uint8_t *hx87_emit_fcompp(HX87EmitBuf *b, const TCGX86Hx87Config *cfg,
                                 const uint8_t *slow_stub, void *helper_fn)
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

    /* cmp byte ptr [rbp + ofs_hx87_sw_dirty], 0; je slow */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbd);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_sw_dirty);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_E);

    /* eax = env->fpstt & 7 */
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

    /* rcx = &env->fpregs[eax]; validate ST0 */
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
    hx87_emit_check_f80(b, HX87_RCX, true, slow_patches, &nslow);

    /* edx = (eax + 1) & 7 */
    hx87_e8(b, 0x8d);
    hx87_e8(b, 0x50);
    hx87_e8(b, 0x01);
    hx87_e8(b, 0x83);
    hx87_e8(b, 0xe2);
    hx87_e8(b, 0x07);

    /* Stack-underflow guard for ST1 */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbc);
    hx87_e8(b, 0x15);
    hx87_e32(b, (uint32_t)cfg->ofs_fptags);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_NE);

    /* rcx = &env->fpregs[edx]; validate ST1 */
    hx87_e8(b, 0x89);
    hx87_e8(b, 0xd1);
    hx87_e8(b, 0xc1);
    hx87_e8(b, 0xe1);
    hx87_e8(b, 0x04);
    hx87_e8(b, 0x48);
    hx87_e8(b, 0x8d);
    hx87_e8(b, 0x8c);
    hx87_e8(b, 0x0d);
    hx87_e32(b, (uint32_t)cfg->ofs_fpregs);
    hx87_emit_check_f80(b, HX87_RCX, true, slow_patches, &nslow);

    /* Both ST0 and ST1 validated: fldt [ST1]; fldt [ST0]; fcompp */
    hx87_emit_fldt(b, HX87_RCX);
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
    hx87_emit_fldt(b, HX87_RCX);
    hx87_e8(b, 0xde);
    hx87_e8(b, 0xd9);

    /* Pop twice: fptags[s0]=1, fptags[(s0+1)&7]=1, fpstt=(s0+2)&7 */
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

    hx87_emit_update_fcom_cc(b, cfg);

    hx87_emit_inc_env_counter(b, cfg->ofs_jit_fast_hits);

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
 * Emit trampoline for FCOMI/FCOMIP/FUCOMI/FUCOMIP ST(0), ST(i).
 * Input: [rsp + 8] = st_index (popped via ret 8), rbp = env.
 * Output: eax = CC_SRC (CC_C=0x01, CC_Z=0x40, CC_P=0x04).
 */
static uint8_t *hx87_emit_fcomi_reg(HX87EmitBuf *b, const TCGX86Hx87Config *cfg,
                                    const uint8_t *slow_stub, bool do_pop,
                                    void *helper_fn)
{
    uint8_t *slow_patches[12];
    int nslow = 0;
    uint8_t *entry;
    int i;

    hx87_align16(b);
    entry = b->ptr;

    hx87_push(b, HX87_RCX);
    hx87_push(b, HX87_RDX);
    hx87_push(b, HX87_R8);
    /* [rsp + 32] = st_index */

    /* cmp byte ptr [rbp + ofs_hx87_sw_dirty], 0; je slow */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbd);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_sw_dirty);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_E);

    /* eax = env->fpstt & 7 */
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

    /* edx = (eax + [rsp + 32]) & 7 */
    hx87_e8(b, 0x8b);
    hx87_e8(b, 0x54);
    hx87_e8(b, 0x24);
    hx87_e8(b, 32);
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

    /* fldt [r8]; fldt [rcx]; fcomip st(0), st(1); fstp st(0) */
    hx87_emit_fldt(b, HX87_R8);
    hx87_emit_fldt(b, HX87_RCX);
    hx87_e8(b, 0xdf);
    hx87_e8(b, 0xf1);
    hx87_e8(b, 0xdd);
    hx87_e8(b, 0xd8);

    /* Branchlessly pack CF (bit 0) and ZF (bit 6) into edx; PF is 0 */
    hx87_e8(b, 0x0f); hx87_e8(b, 0x92); hx87_e8(b, 0xc2); /* setb dl */
    hx87_e8(b, 0x0f); hx87_e8(b, 0x94); hx87_e8(b, 0xc1); /* sete cl */
    hx87_e8(b, 0x0f); hx87_e8(b, 0xb6); hx87_e8(b, 0xd2); /* movzx edx, dl */
    hx87_e8(b, 0x0f); hx87_e8(b, 0xb6); hx87_e8(b, 0xc9); /* movzx ecx, cl */
    hx87_e8(b, 0xc1); hx87_e8(b, 0xe1); hx87_e8(b, 0x06); /* shl ecx, 6 */
    hx87_e8(b, 0x09); hx87_e8(b, 0xca);                   /* or edx, ecx */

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

    /* mov eax, edx (return CC_SRC in eax before inc_counter clobbers rdx) */
    hx87_e8(b, 0x89);
    hx87_e8(b, 0xd0);

    hx87_emit_inc_env_counter(b, cfg->ofs_jit_fast_hits);

    hx87_pop(b, HX87_R8);
    hx87_pop(b, HX87_RDX);
    hx87_pop(b, HX87_RCX);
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
 * Emit trampoline for FIST (width=2) / FISTL (width=4) / FISTLL (width=8).
 * Output: rax = converted signed integer (sign-extended to 32-bit for width=2).
 * Updates env->fpus C1 from host x87 SW.
 */
static uint8_t *hx87_emit_fist(HX87EmitBuf *b, const TCGX86Hx87Config *cfg,
                               const uint8_t *slow_stub, int width,
                               void *helper_fn)
{
    uint8_t *slow_patches[8];
    int nslow = 0;
    uint8_t *entry;
    int i;

    hx87_align16(b);
    entry = b->ptr;

    hx87_push(b, HX87_RCX);
    hx87_push(b, HX87_RDX);

    /* cmp byte ptr [rbp + ofs_hx87_sw_dirty], 0; je slow */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbd);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_sw_dirty);
    hx87_e8(b, 0x00);
    slow_patches[nslow++] = hx87_jcc32_fwd(b, HX87_CC_E);

    /* eax = env->fpstt & 7 */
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

    /* Validate ST0 (normal or zero) */
    hx87_emit_check_f80(b, HX87_RCX, true, slow_patches, &nslow);

    /* sub rsp, 8; fldt [rcx]; fistp[s/l/q] [rsp]; fnstsw ax; load rcx; add rsp, 8 */
    hx87_sub_rsp(b, 8);
    hx87_emit_fldt(b, HX87_RCX);
    if (width == 2) {
        hx87_e8(b, 0xdf); hx87_e8(b, 0x1c); hx87_e8(b, 0x24); /* fistps [rsp] */
        hx87_e8(b, 0xdf); hx87_e8(b, 0xe0);                   /* fnstsw ax */
        hx87_e8(b, 0x0f); hx87_e8(b, 0xbf); hx87_e8(b, 0x0c); hx87_e8(b, 0x24); /* movsx ecx, word [rsp] */
    } else if (width == 4) {
        hx87_e8(b, 0xdb); hx87_e8(b, 0x1c); hx87_e8(b, 0x24); /* fistpl [rsp] */
        hx87_e8(b, 0xdf); hx87_e8(b, 0xe0);                   /* fnstsw ax */
        hx87_e8(b, 0x8b); hx87_e8(b, 0x0c); hx87_e8(b, 0x24); /* mov ecx, dword [rsp] */
    } else {
        hx87_e8(b, 0xdf); hx87_e8(b, 0x3c); hx87_e8(b, 0x24); /* fistpq [rsp] */
        hx87_e8(b, 0xdf); hx87_e8(b, 0xe0);                   /* fnstsw ax */
        hx87_e8(b, 0x48); hx87_e8(b, 0x8b); hx87_e8(b, 0x0c); hx87_e8(b, 0x24); /* mov rcx, qword [rsp] */
    }
    hx87_add_rsp(b, 8);

    /* Update env->fpus C1 (bit 9) from ax */
    hx87_e8(b, 0x25);
    hx87_e32(b, 0x0200U);
    hx87_e8(b, 0x0f);
    hx87_e8(b, 0xb7);
    hx87_e8(b, 0x95);
    hx87_e32(b, (uint32_t)cfg->ofs_fpus);
    hx87_e8(b, 0x81);
    hx87_e8(b, 0xe2);
    hx87_e32(b, 0xfffffdffU);
    hx87_e8(b, 0x09);
    hx87_e8(b, 0xc2);
    hx87_e8(b, 0x66);
    hx87_e8(b, 0x89);
    hx87_e8(b, 0x95);
    hx87_e32(b, (uint32_t)cfg->ofs_fpus);

    /* mov rax, rcx */
    hx87_e8(b, 0x48);
    hx87_e8(b, 0x89);
    hx87_e8(b, 0xc8);

    hx87_emit_inc_env_counter(b, cfg->ofs_jit_fast_hits);

    hx87_pop(b, HX87_RDX);
    hx87_pop(b, HX87_RCX);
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
 * Emit trampoline for TRY_FSTS (is_f64=false) / TRY_FSTL (is_f64=true).
 * Does NOT mutate env->fpstt, env->fptags, env->fpus, or sticky PE unless PE
 * is ALREADY sticky in (host SW | env->fpus), guaranteeing 100% #PF atomicity
 * when the TB executes tcg_gen_qemu_st_* before popping and updating C1.
 *
 * Output: rax = IEEE-754 float32/float64 bits (valid iff edx != 0)
 *         edx = 0 on miss, or (0x10000 | (sw & 0x0200)) on hit.
 */
static uint8_t *hx87_emit_try_fst(HX87EmitBuf *b, const TCGX86Hx87Config *cfg,
                                  bool is_f64)
{
    uint8_t *miss_patches[8];
    int nmiss = 0;
    uint8_t *j_check_zero;
    uint8_t *entry;
    uint32_t min_exp = is_f64 ? 15361U : 16257U;
    uint32_t span = is_f64 ? (17405U - 15361U) : (16509U - 16257U);
    int i;

    hx87_align16(b);
    entry = b->ptr;

    hx87_push(b, HX87_RCX);

    /* eax = env->fpstt & 7 */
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
    miss_patches[nmiss++] = hx87_jcc32_fwd(b, HX87_CC_NE);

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

    /* edx = high = word ptr [rcx + 8]; eax = (edx & 0x7fff) - min_exp */
    hx87_e8(b, 0x0f);
    hx87_e8(b, 0xb7);
    hx87_e8(b, 0x51);
    hx87_e8(b, 0x08);
    hx87_e8(b, 0x89);
    hx87_e8(b, 0xd0);
    hx87_e8(b, 0x25);
    hx87_e32(b, 0x7fffU);
    hx87_e8(b, 0x2d);
    hx87_e32(b, min_exp);
    hx87_e8(b, 0x3d);
    hx87_e32(b, span);
    j_check_zero = hx87_jcc32_fwd(b, HX87_CC_A);

    /* Normal bit 63 must be set */
    hx87_e8(b, 0xf6);
    hx87_e8(b, 0x41);
    hx87_e8(b, 0x07);
    hx87_e8(b, 0x80);
    miss_patches[nmiss++] = hx87_jcc32_fwd(b, HX87_CC_E);

    /* Must have hx87_sw_dirty != 0 (host FCW matches guest RC, all masked) */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbd);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_sw_dirty);
    hx87_e8(b, 0x00);
    miss_patches[nmiss++] = hx87_jcc32_fwd(b, HX87_CC_E);

    /*
     * #PF atomicity: require PE (0x20) already sticky in (host SW | env->fpus).
     * Check env->fpus first; when PE is found in host SW (with hx87_sw_dirty!=0),
     * mirror bit 0x20 into env->fpus so subsequent TRY_FST calls skip this fnstsw.
     */
    {
        uint8_t *j_pe_ok;
        /* test byte ptr [rbp + ofs_fpus], 0x20 */
        hx87_e8(b, 0xf6);
        hx87_e8(b, 0x85);
        hx87_e32(b, (uint32_t)cfg->ofs_fpus);
        hx87_e8(b, 0x20);
        j_pe_ok = hx87_jcc32_fwd(b, HX87_CC_NE);
        hx87_e8(b, 0xdf);
        hx87_e8(b, 0xe0); /* fnstsw ax */
        hx87_e8(b, 0xa8);
        hx87_e8(b, 0x20); /* test al, 0x20 */
        miss_patches[nmiss++] = hx87_jcc32_fwd(b, HX87_CC_E);
        /* or byte ptr [rbp + ofs_fpus], 0x20 */
        hx87_e8(b, 0x80);
        hx87_e8(b, 0x8d);
        hx87_e32(b, (uint32_t)cfg->ofs_fpus);
        hx87_e8(b, 0x20);
        hx87_patch32(b, j_pe_ok);
    }

    /* Convert via host x87: sub rsp, 8; fldt [rcx]; fstp[s/l] [rsp]; fnstsw ax */
    hx87_sub_rsp(b, 8);
    hx87_emit_fldt(b, HX87_RCX);
    if (!is_f64) {
        hx87_e8(b, 0xd9); hx87_e8(b, 0x1c); hx87_e8(b, 0x24); /* fstps [rsp] */
        hx87_e8(b, 0xdf); hx87_e8(b, 0xe0);                   /* fnstsw ax */
        hx87_e8(b, 0x89); hx87_e8(b, 0xc1);                   /* mov ecx, eax */
        hx87_e8(b, 0x8b); hx87_e8(b, 0x04); hx87_e8(b, 0x24); /* mov eax, dword [rsp] */
    } else {
        hx87_e8(b, 0xdd); hx87_e8(b, 0x1c); hx87_e8(b, 0x24); /* fstpl [rsp] */
        hx87_e8(b, 0xdf); hx87_e8(b, 0xe0);                   /* fnstsw ax */
        hx87_e8(b, 0x89); hx87_e8(b, 0xc1);                   /* mov ecx, eax */
        hx87_e8(b, 0x48); hx87_e8(b, 0x8b); hx87_e8(b, 0x04); hx87_e8(b, 0x24); /* mov rax, qword [rsp] */
    }
    hx87_add_rsp(b, 8);

    /* ecx = 0x10000 | (ecx & 0x0200) */
    hx87_e8(b, 0x81); hx87_e8(b, 0xe1); hx87_e32(b, 0x0200U);
    hx87_e8(b, 0x81); hx87_e8(b, 0xc9); hx87_e32(b, 0x10000U);

    hx87_emit_inc_env_counter(b, cfg->ofs_jit_fast_hits);

    /* mov edx, ecx; pop rcx; ret */
    hx87_e8(b, 0x89);
    hx87_e8(b, 0xca);
    hx87_pop(b, HX87_RCX);
    hx87_e8(b, 0xc3);

    /* check_zero: edx still holds high */
    hx87_patch32(b, j_check_zero);
    hx87_e8(b, 0xf7);
    hx87_e8(b, 0xc2);
    hx87_e32(b, 0x7fffU); /* test edx, 0x7fff */
    miss_patches[nmiss++] = hx87_jcc32_fwd(b, HX87_CC_NE);
    hx87_e8(b, 0x48);
    hx87_e8(b, 0x83);
    hx87_e8(b, 0x39);
    hx87_e8(b, 0x00); /* cmp qword ptr [rcx], 0 */
    miss_patches[nmiss++] = hx87_jcc32_fwd(b, HX87_CC_NE);

    /* Signed zero: eax/rax = (high & 0x8000) << (16 or 48), edx = 0x10000 (C1=0) */
    hx87_e8(b, 0x89);
    hx87_e8(b, 0xd0); /* mov eax, edx */
    if (!is_f64) {
        hx87_e8(b, 0xc1); hx87_e8(b, 0xe0); hx87_e8(b, 16); /* shl eax, 16 */
    } else {
        hx87_e8(b, 0x48); hx87_e8(b, 0xc1); hx87_e8(b, 0xe0); hx87_e8(b, 48); /* shl rax, 48 */
    }
    hx87_emit_inc_env_counter(b, cfg->ofs_jit_fast_hits);
    hx87_e8(b, 0xba);
    hx87_e32(b, 0x10000U); /* mov edx, 0x10000 */
    hx87_pop(b, HX87_RCX);
    hx87_e8(b, 0xc3);

    /* miss: */
    for (i = 0; i < nmiss; i++) {
        hx87_patch32(b, miss_patches[i]);
    }
    hx87_e8(b, 0x31);
    hx87_e8(b, 0xd2); /* xor edx, edx */
    hx87_pop(b, HX87_RCX);
    hx87_e8(b, 0xc3);
    return entry;
}

/*
 * Emit trampoline for TB-local resident host x87 stack entry:
 *   Stack arg [rsp + 8] = packed byte: need_in (bits 0..3, 0..8) |
 *                                      (max_push << 4) (bits 4..7, 0..8).
 *   Returns eax = 1 on success (need_in slots loaded onto host x87 stack,
 *   hx87_live_depth = need_in, hx87_c1_in_host = 0) or eax = 0 on miss.
 *   Preserves all GPRs except rax and all XMM/YMM registers. Returns via ret 8.
 */
static uint8_t *hx87_emit_live_enter(HX87EmitBuf *b,
                                     const TCGX86Hx87Config *cfg,
                                     bool win64_abi, bool use_avx)
{
    uint8_t *fail_patches[12];
    int nfail = 0;
    uint8_t *j_cold_prep, *j_skip_push, *j_skip_in, *j_check_zero, *j_slot_ok;
    const uint8_t *sw_dirty_ok, *fail_target;
    const uint8_t *loop_push, *loop_check, *loop_load;
    uint8_t *entry;
    int i;

    hx87_align16(b);
    entry = b->ptr;

    hx87_push(b, HX87_RCX);
    hx87_push(b, HX87_RDX);
    hx87_push(b, HX87_R8);
    hx87_push(b, HX87_R9);
    /* [rsp + 40] = pushed packed arg; rsp % 16 == 0 */

    /*
     * Fast check: env->hx87_sw_dirty != 0. When 0 (e.g. right after an IRQ or
     * exception synced host SW), branch out-of-line to call live_prepare_helper
     * so we arm host FPUCW without deopting or creating 1-insn TBs.
     */
    hx87_e8(b, 0x80);
    hx87_e8(b, 0xbd);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_sw_dirty);
    hx87_e8(b, 0x00);
    j_cold_prep = hx87_jcc32_fwd(b, HX87_CC_E);
    sw_dirty_ok = b->ptr;

    /* Require FPUS_SE (bit 7 = 0x80) == 0 so fwait is a no-op for the run */
    hx87_e8(b, 0xf6);
    hx87_e8(b, 0x85);
    hx87_e32(b, (uint32_t)cfg->ofs_fpus);
    hx87_e8(b, 0x80);
    fail_patches[nfail++] = hx87_jcc32_fwd(b, HX87_CC_NE);

    /* movzx r8d, byte ptr [rsp + 40]; r9d = max_push; r8d = need_in */
    hx87_e8(b, 0x44); hx87_e8(b, 0x0f); hx87_e8(b, 0xb6);
    hx87_e8(b, 0x44); hx87_e8(b, 0x24); hx87_e8(b, 0x28);
    hx87_e8(b, 0x45); hx87_e8(b, 0x89); hx87_e8(b, 0xc1); /* mov r9d, r8d */
    hx87_e8(b, 0x41); hx87_e8(b, 0xc1); hx87_e8(b, 0xe9); hx87_e8(b, 0x04); /* shr r9d, 4 */
    hx87_e8(b, 0x41); hx87_e8(b, 0x83); hx87_e8(b, 0xe0); hx87_e8(b, 0x0f); /* and r8d, 0x0f */

    /* Verify max_push empty slots above fpstt: fptags[(fpstt - 1..max_push) & 7] != 0 */
    hx87_e8(b, 0x45); hx87_e8(b, 0x85); hx87_e8(b, 0xc9); /* test r9d, r9d */
    j_skip_push = hx87_jcc32_fwd(b, HX87_CC_E);

    hx87_e8(b, 0x8b); hx87_e8(b, 0x85); hx87_e32(b, (uint32_t)cfg->ofs_fpstt);
    loop_push = b->ptr;
    hx87_e8(b, 0xff); hx87_e8(b, 0xc8); /* dec eax */
    hx87_e8(b, 0x83); hx87_e8(b, 0xe0); hx87_e8(b, 0x07); /* and eax, 7 */
    /* cmp byte ptr [rbp + rax + ofs_fptags], 0; je fail */
    hx87_e8(b, 0x80); hx87_e8(b, 0xbc); hx87_e8(b, 0x05);
    hx87_e32(b, (uint32_t)cfg->ofs_fptags);
    hx87_e8(b, 0x00);
    fail_patches[nfail++] = hx87_jcc32_fwd(b, HX87_CC_E);
    hx87_e8(b, 0x41); hx87_e8(b, 0xff); hx87_e8(b, 0xc9); /* dec r9d */
    hx87_jcc32_back(b, HX87_CC_NE, loop_push);

    hx87_patch32(b, j_skip_push);

    /* Verify need_in valid slots [0..need_in-1] with |unbiased_exp| <= 1023 or +/-0.0 */
    hx87_e8(b, 0x45); hx87_e8(b, 0x85); hx87_e8(b, 0xc0); /* test r8d, r8d */
    j_skip_in = hx87_jcc32_fwd(b, HX87_CC_E);

    hx87_e8(b, 0x8b); hx87_e8(b, 0x85); hx87_e32(b, (uint32_t)cfg->ofs_fpstt);
    hx87_e8(b, 0x83); hx87_e8(b, 0xe0); hx87_e8(b, 0x07); /* and eax, 7 */
    hx87_e8(b, 0x44); hx87_e8(b, 0x89); hx87_e8(b, 0xc2); /* mov edx, r8d */

    loop_check = b->ptr;
    /* cmp byte ptr [rbp + rax + ofs_fptags], 0; jne fail */
    hx87_e8(b, 0x80); hx87_e8(b, 0xbc); hx87_e8(b, 0x05);
    hx87_e32(b, (uint32_t)cfg->ofs_fptags);
    hx87_e8(b, 0x00);
    fail_patches[nfail++] = hx87_jcc32_fwd(b, HX87_CC_NE);

    /* rcx = &env->fpregs[eax] */
    hx87_e8(b, 0x89); hx87_e8(b, 0xc1); /* mov ecx, eax */
    hx87_e8(b, 0xc1); hx87_e8(b, 0xe1); hx87_e8(b, 0x04); /* shl ecx, 4 */
    hx87_e8(b, 0x48); hx87_e8(b, 0x8d); hx87_e8(b, 0x8c); hx87_e8(b, 0x0d);
    hx87_e32(b, (uint32_t)cfg->ofs_fpregs);

    /* movzx r9d, word ptr [rcx + 8]; exp in [15360..17406] (|unbiased| <= 1023) */
    hx87_e8(b, 0x44); hx87_e8(b, 0x0f); hx87_e8(b, 0xb7);
    hx87_e8(b, 0x49); hx87_e8(b, 0x08);
    hx87_e8(b, 0x41); hx87_e8(b, 0x81); hx87_e8(b, 0xe1); hx87_e32(b, 0x7fffU);
    hx87_e8(b, 0x41); hx87_e8(b, 0x81); hx87_e8(b, 0xe9); hx87_e32(b, 15360U);
    hx87_e8(b, 0x41); hx87_e8(b, 0x81); hx87_e8(b, 0xf9); hx87_e32(b, 2047U);
    j_check_zero = hx87_jcc32_fwd(b, HX87_CC_AE);

    /* Explicit integer bit 63 must be set (normal) */
    hx87_e8(b, 0xf6); hx87_e8(b, 0x41); hx87_e8(b, 0x07); hx87_e8(b, 0x80);
    fail_patches[nfail++] = hx87_jcc32_fwd(b, HX87_CC_E);
    j_slot_ok = hx87_jmp8_fwd(b);

    /* check_zero: require (high & 0x7fff) == 0 && low == 0 */
    hx87_patch32(b, j_check_zero);
    hx87_e8(b, 0x66); hx87_e8(b, 0xf7); hx87_e8(b, 0x41); hx87_e8(b, 0x08);
    hx87_e8(b, 0xff); hx87_e8(b, 0x7f); /* test word ptr [rcx + 8], 0x7fff */
    fail_patches[nfail++] = hx87_jcc32_fwd(b, HX87_CC_NE);
    hx87_e8(b, 0x48); hx87_e8(b, 0x83); hx87_e8(b, 0x39); hx87_e8(b, 0x00);
    fail_patches[nfail++] = hx87_jcc32_fwd(b, HX87_CC_NE);

    hx87_patch8(b, j_slot_ok);
    hx87_e8(b, 0xff); hx87_e8(b, 0xc0); /* inc eax */
    hx87_e8(b, 0x83); hx87_e8(b, 0xe0); hx87_e8(b, 0x07); /* and eax, 7 */
    hx87_e8(b, 0xff); hx87_e8(b, 0xca); /* dec edx */
    hx87_jcc32_back(b, HX87_CC_NE, loop_check);

    /* Load need_in slots onto host x87 stack in reverse order (need_in-1 .. 0) */
    hx87_e8(b, 0x8b); hx87_e8(b, 0x85); hx87_e32(b, (uint32_t)cfg->ofs_fpstt);
    hx87_e8(b, 0x44); hx87_e8(b, 0x01); hx87_e8(b, 0xc0); /* add eax, r8d */
    hx87_e8(b, 0x44); hx87_e8(b, 0x89); hx87_e8(b, 0xc2); /* mov edx, r8d */

    loop_load = b->ptr;
    hx87_e8(b, 0xff); hx87_e8(b, 0xc8); /* dec eax */
    hx87_e8(b, 0x83); hx87_e8(b, 0xe0); hx87_e8(b, 0x07); /* and eax, 7 */
    hx87_e8(b, 0x89); hx87_e8(b, 0xc1); /* mov ecx, eax */
    hx87_e8(b, 0xc1); hx87_e8(b, 0xe1); hx87_e8(b, 0x04); /* shl ecx, 4 */
    hx87_e8(b, 0x48); hx87_e8(b, 0x8d); hx87_e8(b, 0x8c); hx87_e8(b, 0x0d);
    hx87_e32(b, (uint32_t)cfg->ofs_fpregs);
    hx87_emit_fldt(b, HX87_RCX);
    hx87_e8(b, 0xff); hx87_e8(b, 0xca); /* dec edx */
    hx87_jcc32_back(b, HX87_CC_NE, loop_load);

    hx87_patch32(b, j_skip_in);

    /* mov byte ptr [rbp + ofs_hx87_live_depth], r8b */
    hx87_e8(b, 0x44); hx87_e8(b, 0x88); hx87_e8(b, 0x85);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_live_depth);
    /* mov byte ptr [rbp + ofs_hx87_c1_in_host], 0 */
    hx87_e8(b, 0xc6); hx87_e8(b, 0x85);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_c1_in_host);
    hx87_e8(b, 0x00);

    hx87_e8(b, 0xb8); hx87_e32(b, 1); /* mov eax, 1 */
    hx87_pop(b, HX87_R9);
    hx87_pop(b, HX87_R8);
    hx87_pop(b, HX87_RDX);
    hx87_pop(b, HX87_RCX);
    hx87_e8(b, 0xc2); hx87_e8(b, 0x08); hx87_e8(b, 0x00); /* ret 8 */

    fail_target = b->ptr;
    for (i = 0; i < nfail; i++) {
        hx87_patch32(b, fail_patches[i]);
    }
    hx87_e8(b, 0x31); hx87_e8(b, 0xc0); /* xor eax, eax */
    hx87_pop(b, HX87_R9);
    hx87_pop(b, HX87_R8);
    hx87_pop(b, HX87_RDX);
    hx87_pop(b, HX87_RCX);
    hx87_e8(b, 0xc2); hx87_e8(b, 0x08); hx87_e8(b, 0x00); /* ret 8 */

    /* Cold path: env->hx87_sw_dirty == 0; call cfg->live_prepare_helper(env) */
    hx87_patch32(b, j_cold_prep);
    {
        uint32_t vec_stride = use_avx ? 32 : 16;
        uint32_t vec_count = (win64_abi && !use_avx) ? 6 : 16;
        uint32_t shadow = win64_abi ? 32 : 0;
        uint32_t frame = shadow + vec_count * vec_stride;
        uint32_t v;

        /* rsp % 16 == 0 here; push even number of remaining volatile GPRs */
        if (win64_abi) {
            hx87_push(b, HX87_R10);
            hx87_push(b, HX87_R11);
        } else {
            hx87_push(b, HX87_RSI);
            hx87_push(b, HX87_RDI);
            hx87_push(b, HX87_R10);
            hx87_push(b, HX87_R11);
        }
        hx87_sub_rsp(b, frame);
        for (v = 0; v < vec_count; v++) {
            hx87_vec_rsp(b, (int)v, shadow + v * vec_stride, true, use_avx);
        }
        if (use_avx) {
            hx87_vzeroupper(b);
        }
        if (win64_abi) {
            /* mov rcx, rbp */
            hx87_e8(b, 0x48); hx87_e8(b, 0x89); hx87_e8(b, 0xe9);
        } else {
            /* mov rdi, rbp */
            hx87_e8(b, 0x48); hx87_e8(b, 0x89); hx87_e8(b, 0xef);
        }
        /* mov rax, imm64(live_prepare_helper); call rax */
        hx87_e8(b, 0x48); hx87_e8(b, 0xb8);
        hx87_e64(b, (uint64_t)(uintptr_t)cfg->live_prepare_helper);
        hx87_e8(b, 0xff); hx87_e8(b, 0xd0);
        for (v = 0; v < vec_count; v++) {
            hx87_vec_rsp(b, (int)v, shadow + v * vec_stride, false, use_avx);
        }
        hx87_add_rsp(b, frame);
        if (win64_abi) {
            hx87_pop(b, HX87_R11);
            hx87_pop(b, HX87_R10);
        } else {
            hx87_pop(b, HX87_R11);
            hx87_pop(b, HX87_R10);
            hx87_pop(b, HX87_RDI);
            hx87_pop(b, HX87_RSI);
        }
        hx87_e8(b, 0x85); hx87_e8(b, 0xc0); /* test eax, eax */
        hx87_jcc32_back(b, HX87_CC_E, fail_target);
        hx87_jmp_target(b, sw_dirty_ok);
    }
    return entry;
}

/*
 * Emit trampoline for TB-local resident host x87 stack flush:
 *   Stack arg [rsp + 8] = arith_count (0..127) added to fp_hx87_jit_fast_hits.
 *   Captures host SW.C1 before fstpt pops, pops hx87_live_depth slots back into
 *   env->fpregs[(fpstt + 0..depth-1) & 7], and clears hx87_live_depth/c1_in_host.
 *   Preserves all GPRs and XMM/YMM registers. Returns via ret 8.
 */
static uint8_t *hx87_emit_live_flush(HX87EmitBuf *b,
                                     const TCGX86Hx87Config *cfg)
{
    uint8_t *j_skip_c1, *j_store_done;
    const uint8_t *loop_store;
    uint8_t *entry;

    hx87_align16(b);
    entry = b->ptr;

    hx87_push(b, HX87_RAX);
    hx87_push(b, HX87_RCX);
    hx87_push(b, HX87_RDX);
    /* [rsp + 32] = pushed arith_count */

    /* If hx87_c1_in_host != 0, sync SW.C1 into env->fpus BEFORE fstpt pops */
    hx87_e8(b, 0x80); hx87_e8(b, 0xbd);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_c1_in_host);
    hx87_e8(b, 0x00);
    j_skip_c1 = hx87_jcc32_fwd(b, HX87_CC_E);

    hx87_e8(b, 0xc6); hx87_e8(b, 0x85);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_c1_in_host);
    hx87_e8(b, 0x00);
    hx87_emit_update_c1(b, cfg);

    hx87_patch32(b, j_skip_c1);

    /* movzx ecx, byte ptr [rbp + ofs_hx87_live_depth] */
    hx87_e8(b, 0x0f); hx87_e8(b, 0xb6); hx87_e8(b, 0x8d);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_live_depth);
    hx87_e8(b, 0x85); hx87_e8(b, 0xc9); /* test ecx, ecx */
    j_store_done = hx87_jcc32_fwd(b, HX87_CC_E);

    hx87_e8(b, 0xc6); hx87_e8(b, 0x85);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_live_depth);
    hx87_e8(b, 0x00);

    hx87_e8(b, 0x8b); hx87_e8(b, 0x85); hx87_e32(b, (uint32_t)cfg->ofs_fpstt);
    hx87_e8(b, 0x83); hx87_e8(b, 0xe0); hx87_e8(b, 0x07); /* and eax, 7 */

    loop_store = b->ptr;
    hx87_e8(b, 0x89); hx87_e8(b, 0xc2); /* mov edx, eax */
    hx87_e8(b, 0xc1); hx87_e8(b, 0xe2); hx87_e8(b, 0x04); /* shl edx, 4 */
    hx87_e8(b, 0x48); hx87_e8(b, 0x8d); hx87_e8(b, 0x94); hx87_e8(b, 0x15);
    hx87_e32(b, (uint32_t)cfg->ofs_fpregs);
    hx87_emit_fstpt(b, HX87_RDX);
    hx87_e8(b, 0xff); hx87_e8(b, 0xc0); /* inc eax */
    hx87_e8(b, 0x83); hx87_e8(b, 0xe0); hx87_e8(b, 0x07); /* and eax, 7 */
    hx87_e8(b, 0xff); hx87_e8(b, 0xc9); /* dec ecx */
    hx87_jcc32_back(b, HX87_CC_NE, loop_store);

    hx87_patch32(b, j_store_done);

    if (cfg->ofs_jit_fast_hits) {
        /* movzx edx, byte ptr [rsp + 32]; add qword ptr [rbp + ofs], rdx */
        hx87_e8(b, 0x0f); hx87_e8(b, 0xb6); hx87_e8(b, 0x54);
        hx87_e8(b, 0x24); hx87_e8(b, 0x20);
        hx87_e8(b, 0x48); hx87_e8(b, 0x01); hx87_e8(b, 0x95);
        hx87_e32(b, (uint32_t)cfg->ofs_jit_fast_hits);
    }

    hx87_pop(b, HX87_RDX);
    hx87_pop(b, HX87_RCX);
    hx87_pop(b, HX87_RAX);
    hx87_e8(b, 0xc2); hx87_e8(b, 0x08); hx87_e8(b, 0x00); /* ret 8 */
    return entry;
}

/*
 * Emit trampoline for resident live-stack fst/fstp m32/m64 conversion.
 * Precondition: ST(0) is resident on top of the host x87 stack with at least
 * 1 free host x87 slot (depth <= 7) and env->hx87_sw_dirty != 0.
 *
 * #PF atomicity:
 *   1. Flushes any pending hx87_c1_in_host (and opportunistically mirrors SW.PE
 *      into env->fpus) BEFORE executing fld/fstps so a later #PF in qemu_st
 *      leaves env->fpus.C1 at its exact pre-instruction value.
 *   2. Never pops the guest's ST(0) (duplicates via fld st(0)), so ST(0) stays
 *      intact on the host stack until AFTER qemu_st succeeds.
 *   3. Rejects values outside strict f32/f64 normal range [min_exp..max_exp]
 *      unless exact +/-0.0, and requires PE already sticky for non-zero normals.
 *
 * Output: eax/rax = IEEE-754 float32/float64 bits (valid iff edx != 0)
 *         edx = 0 on miss;
 *               1 on hit when !do_pop (host SW.C1 already holds exact new C1);
 *               0x100 | ((new_c1 >> 8) & 0x02) on hit when do_pop.
 */
static uint8_t *hx87_emit_live_try_fst(HX87EmitBuf *b,
                                       const TCGX86Hx87Config *cfg,
                                       bool is_f64, bool do_pop)
{
    uint8_t *miss_patches[6];
    int nmiss = 0;
    uint8_t *j_c1_synced, *j_check_zero, *j_pe_ok;
    const uint8_t *do_convert;
    uint8_t *entry;
    uint32_t min_exp = is_f64 ? 15361U : 16257U;
    uint32_t span = is_f64 ? (17405U - 15361U) : (16509U - 16257U);
    int i;

    hx87_align16(b);
    entry = b->ptr;

    hx87_push(b, HX87_RCX);

    /* Flush pending host SW.C1 (and mirror PE) before touching host x87/SW */
    hx87_e8(b, 0x80); hx87_e8(b, 0xbd);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_c1_in_host);
    hx87_e8(b, 0x00);
    j_c1_synced = hx87_jcc32_fwd(b, HX87_CC_E);
    hx87_e8(b, 0xc6); hx87_e8(b, 0x85);
    hx87_e32(b, (uint32_t)cfg->ofs_hx87_c1_in_host);
    hx87_e8(b, 0x00);
    hx87_e8(b, 0xdf); hx87_e8(b, 0xe0); /* fnstsw ax */
    hx87_e8(b, 0x89); hx87_e8(b, 0xc1); /* mov ecx, eax */
    /* and byte ptr [rbp + ofs_fpus + 1], 0xfd */
    hx87_e8(b, 0x80); hx87_e8(b, 0xa5);
    hx87_e32(b, (uint32_t)(cfg->ofs_fpus + 1));
    hx87_e8(b, 0xfd);
    /* and ah, 0x02; or byte ptr [rbp + ofs_fpus + 1], ah */
    hx87_e8(b, 0x80); hx87_e8(b, 0xe4); hx87_e8(b, 0x02);
    hx87_e8(b, 0x08); hx87_e8(b, 0xa5);
    hx87_e32(b, (uint32_t)(cfg->ofs_fpus + 1));
    /* and cl, 0x20; or byte ptr [rbp + ofs_fpus], cl */
    hx87_e8(b, 0x80); hx87_e8(b, 0xe1); hx87_e8(b, 0x20);
    hx87_e8(b, 0x08); hx87_e8(b, 0x8d);
    hx87_e32(b, (uint32_t)cfg->ofs_fpus);
    hx87_patch32(b, j_c1_synced);

    /*
     * Inspect ST(0) via 10-byte fstpt (0 exceptions, preserves ST(0)).
     * When do_pop is true, store directly into env->fpregs[fpstt & 7] so
     * FXSAVE/FSAVE/MMX reads of popped empty slots remain 100% bit-exact
     * with zero stack frame or 10-byte copy (#PF-atomic: ST(0) is already
     * the architectural value of env->fpregs[fpstt & 7] and fpstt is synced).
     */
    if (do_pop) {
        /* mov ecx, [rbp + ofs_fpstt] ; and ecx, 7 ; shl ecx, 4 */
        hx87_e8(b, 0x8b); hx87_e8(b, 0x8d); hx87_e32(b, (uint32_t)cfg->ofs_fpstt);
        hx87_e8(b, 0x83); hx87_e8(b, 0xe1); hx87_e8(b, 0x07);
        hx87_e8(b, 0xc1); hx87_e8(b, 0xe1); hx87_e8(b, 0x04);
        /* lea rcx, [rbp + rcx + ofs_fpregs] */
        hx87_e8(b, 0x48); hx87_e8(b, 0x8d); hx87_e8(b, 0x8c); hx87_e8(b, 0x0d);
        hx87_e32(b, (uint32_t)cfg->ofs_fpregs);
        hx87_e8(b, 0xd9); hx87_e8(b, 0xc0); /* fld st(0) */
        hx87_emit_fstpt(b, HX87_RCX);       /* fstpt [rcx] */
        /* Aligned 8B mantissa + 2B sign|exp loads (width-matched forwarding) */
        hx87_e8(b, 0x48); hx87_e8(b, 0x8b); hx87_e8(b, 0x01); /* mov rax, [rcx] */
        hx87_e8(b, 0x0f); hx87_e8(b, 0xb7); hx87_e8(b, 0x51); hx87_e8(b, 0x08); /* movzx edx, word [rcx + 8] */
    } else {
        hx87_sub_rsp(b, 16);
        hx87_e8(b, 0xd9); hx87_e8(b, 0xc0);                   /* fld st(0) */
        hx87_e8(b, 0xdb); hx87_e8(b, 0x3c); hx87_e8(b, 0x24); /* fstpt [rsp] */
        hx87_e8(b, 0x48); hx87_e8(b, 0x8b); hx87_e8(b, 0x04); hx87_e8(b, 0x24); /* mov rax, [rsp] */
        hx87_e8(b, 0x0f); hx87_e8(b, 0xb7); hx87_e8(b, 0x54); hx87_e8(b, 0x24); hx87_e8(b, 0x08); /* movzx edx, word [rsp + 8] */
    }

    /* ecx = (edx & 0x7fff) - min_exp; unsigned <= span iff strict normal */
    hx87_e8(b, 0x89); hx87_e8(b, 0xd1); /* mov ecx, edx */
    hx87_e8(b, 0x81); hx87_e8(b, 0xe1); hx87_e32(b, 0x7fffU);
    hx87_e8(b, 0x81); hx87_e8(b, 0xe9); hx87_e32(b, min_exp);
    hx87_e8(b, 0x81); hx87_e8(b, 0xf9); hx87_e32(b, span);
    j_check_zero = hx87_jcc32_fwd(b, HX87_CC_A);

    /* Explicit integer bit 63 must be set (rax < 0 signed) */
    hx87_e8(b, 0x48); hx87_e8(b, 0x85); hx87_e8(b, 0xc0); /* test rax, rax */
    miss_patches[nmiss++] = hx87_jcc32_fwd(b, HX87_CC_NS);

    /* Require PE (0x20) already sticky in env->fpus or host SW */
    hx87_e8(b, 0xf6); hx87_e8(b, 0x85);
    hx87_e32(b, (uint32_t)cfg->ofs_fpus);
    hx87_e8(b, 0x20);
    j_pe_ok = hx87_jcc32_fwd(b, HX87_CC_NE);
    hx87_e8(b, 0xdf); hx87_e8(b, 0xe0); /* fnstsw ax */
    hx87_e8(b, 0xa8); hx87_e8(b, 0x20); /* test al, 0x20 */
    miss_patches[nmiss++] = hx87_jcc32_fwd(b, HX87_CC_E);
    hx87_e8(b, 0x80); hx87_e8(b, 0x8d);
    hx87_e32(b, (uint32_t)cfg->ofs_fpus);
    hx87_e8(b, 0x20);
    hx87_patch32(b, j_pe_ok);

    /* Convert duplicate of ST(0) to f32/f64 */
    do_convert = b->ptr;
    hx87_e8(b, 0xd9); hx87_e8(b, 0xc0); /* fld st(0) */
    if (!do_pop) {
        if (!is_f64) {
            hx87_e8(b, 0xd9); hx87_e8(b, 0x1c); hx87_e8(b, 0x24); /* fstps [rsp] */
            hx87_e8(b, 0x8b); hx87_e8(b, 0x04); hx87_e8(b, 0x24); /* mov eax, [rsp] */
        } else {
            hx87_e8(b, 0xdd); hx87_e8(b, 0x1c); hx87_e8(b, 0x24); /* fstpl [rsp] */
            hx87_e8(b, 0x48); hx87_e8(b, 0x8b); hx87_e8(b, 0x04); hx87_e8(b, 0x24); /* mov rax, [rsp] */
        }
        hx87_add_rsp(b, 16);
        hx87_e8(b, 0xba); hx87_e32(b, 1U); /* mov edx, 1 */
        hx87_pop(b, HX87_RCX);
        hx87_e8(b, 0xc3);
    } else {
        if (!is_f64) {
            /* fstps dword ptr [rbp + ofs_hx87_scratch] */
            hx87_e8(b, 0xd9); hx87_e8(b, 0x9d);
            hx87_e32(b, (uint32_t)cfg->ofs_hx87_scratch);
        } else {
            /* fstpl qword ptr [rbp + ofs_hx87_scratch] */
            hx87_e8(b, 0xdd); hx87_e8(b, 0x9d);
            hx87_e32(b, (uint32_t)cfg->ofs_hx87_scratch);
        }
        hx87_e8(b, 0xdf); hx87_e8(b, 0xe0); /* fnstsw ax */
        hx87_e8(b, 0x0f); hx87_e8(b, 0xb6); hx87_e8(b, 0xd4); /* movzx edx, ah */
        hx87_e8(b, 0x83); hx87_e8(b, 0xe2); hx87_e8(b, 0x02); /* and edx, 2 */
        hx87_e8(b, 0x81); hx87_e8(b, 0xca); hx87_e32(b, 0x100U); /* or edx, 0x100 */
        if (!is_f64) {
            hx87_e8(b, 0x8b); hx87_e8(b, 0x85);
            hx87_e32(b, (uint32_t)cfg->ofs_hx87_scratch);
        } else {
            hx87_e8(b, 0x48); hx87_e8(b, 0x8b); hx87_e8(b, 0x85);
            hx87_e32(b, (uint32_t)cfg->ofs_hx87_scratch);
        }
        hx87_pop(b, HX87_RCX);
        hx87_e8(b, 0xc3);
    }

    /* check_zero: edx holds sign|exp, rax holds 64-bit mantissa */
    hx87_patch32(b, j_check_zero);
    hx87_e8(b, 0xf7); hx87_e8(b, 0xc2); hx87_e32(b, 0x7fffU);
    miss_patches[nmiss++] = hx87_jcc32_fwd(b, HX87_CC_NE);
    hx87_e8(b, 0x48); hx87_e8(b, 0x85); hx87_e8(b, 0xc0); /* test rax, rax */
    miss_patches[nmiss++] = hx87_jcc32_fwd(b, HX87_CC_NE);
    if (!do_pop) {
        /* Exact +/-0.0: fld st(0) + fstps/l sets host SW.C1=0, 0 exceptions */
        hx87_jmp_target(b, do_convert);
    } else {
        hx87_e8(b, 0x89); hx87_e8(b, 0xd0); /* mov eax, edx */
        if (!is_f64) {
            hx87_e8(b, 0xc1); hx87_e8(b, 0xe0); hx87_e8(b, 16);
        } else {
            hx87_e8(b, 0x48); hx87_e8(b, 0xc1); hx87_e8(b, 0xe0); hx87_e8(b, 48);
        }
        hx87_e8(b, 0xba); hx87_e32(b, 0x10000U); /* mov edx, 0x10000 (C1=0) */
        hx87_pop(b, HX87_RCX);
        hx87_e8(b, 0xc3);
    }

    for (i = 0; i < nmiss; i++) {
        hx87_patch32(b, miss_patches[i]);
    }
    if (!do_pop) {
        hx87_add_rsp(b, 16);
    }
    hx87_e8(b, 0x31); hx87_e8(b, 0xd2); /* xor edx, edx */
    hx87_pop(b, HX87_RCX);
    hx87_e8(b, 0xc3);
    return entry;
}

static bool hx87_emit_all_trampolines(HX87EmitBuf *b,
                                      const TCGX86Hx87Config *cfg,
                                      bool win64_abi, bool use_avx,
                                      uint8_t *entries[TCG_X86_HX87_OP_COUNT])
{
    uint8_t *slow_m = hx87_emit_slow_stub(b, 0, win64_abi, use_avx, cfg->ofs_cc_src);
    uint8_t *slow_r = hx87_emit_slow_stub(b, 1, win64_abi, use_avx, cfg->ofs_cc_src);
    uint8_t *slow_op0 = hx87_emit_slow_stub(b, 2, win64_abi, use_avx, cfg->ofs_cc_src);
    uint8_t *slow_ret = hx87_emit_slow_stub(b, 3, win64_abi, use_avx, cfg->ofs_cc_src);
    uint8_t *slow_fcomi = hx87_emit_slow_stub(b, 4, win64_abi, use_avx, cfg->ofs_cc_src);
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
    entries[TCG_X86_HX87_FTST] = hx87_emit_ftst(
        b, cfg, slow_op0, cfg->helpers[TCG_X86_HX87_FTST]);
    entries[TCG_X86_HX87_FCOMPP] = hx87_emit_fcompp(
        b, cfg, slow_op0, cfg->helpers[TCG_X86_HX87_FCOMPP]);
    entries[TCG_X86_HX87_FUCOM_ST0_STN] = hx87_emit_fcom_reg(
        b, cfg, slow_r, false, cfg->helpers[TCG_X86_HX87_FUCOM_ST0_STN]);
    entries[TCG_X86_HX87_FUCOMP_ST0_STN] = hx87_emit_fcom_reg(
        b, cfg, slow_r, true, cfg->helpers[TCG_X86_HX87_FUCOMP_ST0_STN]);
    entries[TCG_X86_HX87_FUCOMPP] = hx87_emit_fcompp(
        b, cfg, slow_op0, cfg->helpers[TCG_X86_HX87_FUCOMPP]);
    entries[TCG_X86_HX87_FCOMI_ST0_STN] = hx87_emit_fcomi_reg(
        b, cfg, slow_fcomi, false, cfg->helpers[TCG_X86_HX87_FCOMI_ST0_STN]);
    entries[TCG_X86_HX87_FCOMIP_ST0_STN] = hx87_emit_fcomi_reg(
        b, cfg, slow_fcomi, true, cfg->helpers[TCG_X86_HX87_FCOMIP_ST0_STN]);
    entries[TCG_X86_HX87_FUCOMI_ST0_STN] = hx87_emit_fcomi_reg(
        b, cfg, slow_fcomi, false, cfg->helpers[TCG_X86_HX87_FUCOMI_ST0_STN]);
    entries[TCG_X86_HX87_FUCOMIP_ST0_STN] = hx87_emit_fcomi_reg(
        b, cfg, slow_fcomi, true, cfg->helpers[TCG_X86_HX87_FUCOMIP_ST0_STN]);
    entries[TCG_X86_HX87_FIST] = hx87_emit_fist(
        b, cfg, slow_ret, 2, cfg->helpers[TCG_X86_HX87_FIST]);
    entries[TCG_X86_HX87_FISTL] = hx87_emit_fist(
        b, cfg, slow_ret, 4, cfg->helpers[TCG_X86_HX87_FISTL]);
    entries[TCG_X86_HX87_FISTLL] = hx87_emit_fist(
        b, cfg, slow_ret, 8, cfg->helpers[TCG_X86_HX87_FISTLL]);
    entries[TCG_X86_HX87_TRY_FSTS] = hx87_emit_try_fst(b, cfg, false);
    entries[TCG_X86_HX87_TRY_FSTL] = hx87_emit_try_fst(b, cfg, true);
    entries[TCG_X86_HX87_LIVE_ENTER] = hx87_emit_live_enter(
        b, cfg, win64_abi, use_avx);
    entries[TCG_X86_HX87_LIVE_FLUSH] = hx87_emit_live_flush(b, cfg);
    entries[TCG_X86_HX87_LIVE_TRY_FSTS] = hx87_emit_live_try_fst(
        b, cfg, false, false);
    entries[TCG_X86_HX87_LIVE_TRY_FSTPS] = hx87_emit_live_try_fst(
        b, cfg, false, true);
    entries[TCG_X86_HX87_LIVE_TRY_FSTL] = hx87_emit_live_try_fst(
        b, cfg, true, false);
    entries[TCG_X86_HX87_LIVE_TRY_FSTPL] = hx87_emit_live_try_fst(
        b, cfg, true, true);

    hx87_align16(b);
    return !b->overflow;
}
