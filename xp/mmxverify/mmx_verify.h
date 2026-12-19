/*
 * Y2KBox Two-Stage MMX Verification Harness — Shared Binary Protocol
 *
 * Stage 0: Verifier self-test + independent x87/SSE2 fast-path isolation check
 * Stage 1: Physical x86 MMX/SSE/SSE2 Hardware (x86-64 / IA-32 Pentium 4 Northwood)
 *          vs QEMU SoftFloat/TCG (Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1)
 * Stage 2: Y2KBox Fast-Path Matrix (hx87-only, sse2-only, combined fast)
 *          vs QEMU SoftFloat (100% bit-exact) + deterministic replay
 *
 * Covers the complete 32-bit IA-32 Pentium 4 Northwood (xp-p4) MMX ISA:
 *   - Core MMX data movement, packed arithmetic (wrap + signed/unsigned sat),
 *     multiplies (PMULLW/PMULHW/PMADDWD), logical, compare, pack/unpack (incl.
 *     exact 32-bit memory operands for PUNPCKL*), and shifts (reg/mem/imm8)
 *   - SSE1 MMX extensions (PAVGB/W, PMIN/PMAX, PMULHUW, PSADBW, PSHUFW,
 *     PINSRW, PEXTRW, PMOVMSKB, MOVNTQ, MASKMOVQ, CVTPI2PS/CVTPS2PI/CVTTPS2PI)
 *   - SSE2 MMX extensions (PADDQ, PSUBQ, PMULUDQ, MOVQ2DQ, MOVDQ2Q,
 *     CVTPI2PD/CVTPD2PI/CVTTPD2PI)
 *   - Architectural x87/MMX aliasing (0xFFFF exponent fill, TOP=0, FTW=0xFF,
 *     TW=0x0000, untouched x87 register preservation, deferred enter_mmx, EMMS)
 *   - Multi-register XMM cache pressure (xmm0..xmm7) interleaved with MMX & x87
 *
 * Strictly Pentium 4 Northwood ISA (MMX + SSE + SSE2 only; NO SSE3+/AVX).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef Y2KBOX_MMX_VERIFY_H
#define Y2KBOX_MMX_VERIFY_H

#include <stdint.h>
#include <stddef.h>

#define MMXV_CASE_MAGIC   "MMXCAS01"
#define MMXV_RES_MAGIC    "MMXRES01"
#define MMXV_END_MAGIC    "MMXEND01"
#define MMXV_CPU_MAGIC    "MMXCPU01"

/* Case flags */
#define MMX_CASE_DIRECTED     (1u << 0)
#define MMX_CASE_RANDOM       (1u << 1)
#define MMX_CASE_PRELOAD_X87  (1u << 2) /* Preload x87 stack before MMX op */

/* Default control words */
#define MMX_X87_CW_DEFAULT    0x037Fu
#define MMX_MXCSR_DEFAULT     0x00001F80u

/* Result comparison field masks (prefixed MMX_CHK_ to avoid Windows SDK clashes) */
#define MMX_CHK_ST_ALL        0x0001u /* Full 8x10-byte ST0..ST7 / MM0..MM7 + 0xFFFF exp */
#define MMX_CHK_MM0_ONLY      0x0002u /* Low 8 bytes of ST0 (MM0) + 0xFFFF exp */
#define MMX_CHK_XMM_ALL       0x0004u /* Full 8x16-byte XMM0..XMM7 */
#define MMX_CHK_XMM01         0x0008u /* XMM0 and XMM1 */
#define MMX_CHK_MXCSR         0x0010u /* MXCSR after */
#define MMX_CHK_X87_STATE     0x0020u /* CW, SW, TOP, FTW, 16-bit TW */
#define MMX_CHK_GPR           0x0040u /* gpr_out */
#define MMX_CHK_MEM           0x0080u /* 16-byte mem_out */
#define MMX_CHK_EMMS          0x0100u /* Post-EMMS tag/x87 roundtrip word */

typedef enum MmxOpId {
    /* A. Data Movement & Masked/Non-Temporal Stores (0..5) */
    MMX_OP_MOVD = 0,        /* extra: 0=gpr->mm0->gpr, 1=[m32]->mm0, 2=mm0->[m32] */
    MMX_OP_MOVQ,            /* extra: 0=reg, 1=[m64]->mm0, 2=mm0->[m64], 3=self */
    MMX_OP_MOVNTQ,          /* movntq [mem_out], mm0 + sfence */
    MMX_OP_MOVQ2DQ,         /* movq2dq xmm0, mm0 */
    MMX_OP_MOVDQ2Q,         /* movdq2q mm0, xmm0 */
    MMX_OP_MASKMOVQ,        /* maskmovq mm0, mm1 -> mem_out (selective byte store) */

    /* B. Packed Add & Subtract — reg, [m64], self-alias (6..21) */
    MMX_OP_PADDB,
    MMX_OP_PADDW,
    MMX_OP_PADDD,
    MMX_OP_PADDQ,           /* SSE2 64-bit MMX add */
    MMX_OP_PADDSB,
    MMX_OP_PADDSW,
    MMX_OP_PADDUSB,
    MMX_OP_PADDUSW,
    MMX_OP_PSUBB,
    MMX_OP_PSUBW,
    MMX_OP_PSUBD,
    MMX_OP_PSUBQ,           /* SSE2 64-bit MMX sub */
    MMX_OP_PSUBSB,
    MMX_OP_PSUBSW,
    MMX_OP_PSUBUSB,
    MMX_OP_PSUBUSW,

    /* C. Packed Multiply & Multiply-Add — reg, [m64], self-alias (22..26) */
    MMX_OP_PMULLW,
    MMX_OP_PMULHW,
    MMX_OP_PMULHUW,         /* SSE1 unsigned high word multiply */
    MMX_OP_PMULUDQ,         /* SSE2 unsigned 32x32->64 multiply */
    MMX_OP_PMADDWD,

    /* D. Logical & Compare — reg, [m64], self-alias (27..36) */
    MMX_OP_PAND,
    MMX_OP_PANDN,
    MMX_OP_POR,
    MMX_OP_PXOR,
    MMX_OP_PCMPEQB,
    MMX_OP_PCMPEQW,
    MMX_OP_PCMPEQD,
    MMX_OP_PCMPGTB,
    MMX_OP_PCMPGTW,
    MMX_OP_PCMPGTD,

    /* E. Pack & Unpack — reg, [mem], self-alias (37..45) */
    MMX_OP_PACKSSWB,
    MMX_OP_PACKUSWB,
    MMX_OP_PACKSSDW,
    MMX_OP_PUNPCKLBW,       /* extra: 0=reg, 1=[m32], 2=self */
    MMX_OP_PUNPCKLWD,       /* extra: 0=reg, 1=[m32], 2=self */
    MMX_OP_PUNPCKLDQ,       /* extra: 0=reg, 1=[m32], 2=self */
    MMX_OP_PUNPCKHBW,       /* extra: 0=reg, 1=[m64], 2=self */
    MMX_OP_PUNPCKHWD,       /* extra: 0=reg, 1=[m64], 2=self */
    MMX_OP_PUNPCKHDQ,       /* extra: 0=reg, 1=[m64], 2=self */

    /* F. Packed Shifts — reg, [m64], and imm8 counts (46..53) */
    MMX_OP_PSLLW,           /* extra: 0=reg, 1=[m64], 2..7=imm8 */
    MMX_OP_PSLLD,
    MMX_OP_PSLLQ,
    MMX_OP_PSRLW,
    MMX_OP_PSRLD,
    MMX_OP_PSRLQ,
    MMX_OP_PSRAW,
    MMX_OP_PSRAD,

    /* G. SSE1-MMX Integer Extensions (54..64) */
    MMX_OP_PAVGB,
    MMX_OP_PAVGW,
    MMX_OP_PMINUB,
    MMX_OP_PMAXUB,
    MMX_OP_PMINSW,
    MMX_OP_PMAXSW,
    MMX_OP_PSADBW,
    MMX_OP_PSHUFW,          /* extra: 0..5=reg imm8, 6=[m64] 0x39, 7=self 0xC6 */
    MMX_OP_PINSRW,          /* extra: 0..3=GPR lane 0..3, 4..7=[m16] lane 0..3 */
    MMX_OP_PEXTRW,          /* extra: 0..3=lane 0..3 -> gpr_out */
    MMX_OP_PMOVMSKB,        /* pmovmskb eax, mm0 -> gpr_out */

    /* H. MMX <-> SSE/SSE2 FP Conversions across all MXCSR RCs/DAZ/FTZ (65..70) */
    MMX_OP_CVTPI2PS,        /* extra: 0=reg, 1=[m64] */
    MMX_OP_CVTPS2PI,        /* extra: 0=reg, 1=[m64] */
    MMX_OP_CVTTPS2PI,       /* extra: 0=reg, 1=[m64] */
    MMX_OP_CVTPI2PD,        /* extra: 0=reg, 1=[m64] */
    MMX_OP_CVTPD2PI,        /* extra: 0=reg, 1=[m64] */
    MMX_OP_CVTTPD2PI,       /* extra: 0=reg, 1=[m64] */

    /* I. Architectural x87 Aliasing, EMMS, 8-Reg Pipelines & XMM Cache (71..75) */
    MMX_OP_SEQ_X87_ALIAS,       /* x87 stack preload -> MMX write -> full ST0..7 0xFFFF + untouched check */
    MMX_OP_SEQ_EMMS_X87_CHAIN,  /* MMX -> EMMS -> x87 FLDCW + arithmetic + FSIN + FISTP */
    MMX_OP_SEQ_XMM_CACHE_MIX,   /* 8-reg xmm0..7 cache eviction + MMX PMULHW/PMADDWD/MOVQ2DQ/MOVDQ2Q + EMMS + x87 */
    MMX_OP_SEQ_8REG_PIPELINE,   /* Full mm0..mm7 8-register pixel/DSP pipeline */
    MMX_OP_SEQ_DEFER_ENTER_MMX, /* Non-zero x87 TOP -> read-only vs write MMX -> exact TOP/FTW/TW/ST0..7 */

    MMX_OP_COUNT = 76
} MmxOpId;

typedef struct __attribute__((packed)) MmxTestCase {
    uint32_t case_id;         /* offset   0 */
    uint16_t op_id;           /* offset   4 */
    uint16_t extra;           /* offset   6 */
    uint16_t flags;           /* offset   8 */
    uint16_t x87_cw;          /* offset  10 */
    uint32_t mxcsr;           /* offset  12 */
    uint8_t  mm_in[4][8];     /* offset  16..47  (mm0..mm3 inputs) */
    uint8_t  xmm_in[2][16];   /* offset  48..79  (xmm0..xmm1 inputs) */
    uint8_t  mem_in[16];      /* offset  80..95  (memory operand / maskmovq init) */
    uint32_t gpr_in;          /* offset  96..99  */
    uint32_t extra2;          /* offset 100..103 */
    uint8_t  x87_preload[10]; /* offset 104..113 (80-bit preload for x87-alias/EMMS) */
    uint8_t  pad[14];         /* offset 114..127 */
} MmxTestCase;

typedef struct __attribute__((packed)) MmxTestResult {
    uint32_t case_id;         /* offset   0 */
    uint16_t op_id;           /* offset   4 */
    uint16_t cw_after;        /* offset   6 (from FXSAVE) */
    uint16_t sw_after;        /* offset   8 (from FXSAVE) */
    uint16_t tw_after;        /* offset  10 (full 16-bit TW from FNSTENV) */
    uint8_t  ftw_after;       /* offset  12 (abridged 8-bit FTW from FXSAVE) */
    uint8_t  top_after;       /* offset  13 */
    uint8_t  faulted;         /* offset  14 */
    uint8_t  flags_out;       /* offset  15 */
    uint32_t mxcsr_before;    /* offset  16 */
    uint32_t mxcsr_after;     /* offset  20 */
    uint32_t gpr_out;         /* offset  24 */
    uint32_t emms_check;      /* offset  28: ftw_pre | (ftw_post<<8) | ((x87_sw&0x387F)<<16) */
    uint8_t  st[8][10];       /* offset  32..111 (ST0..ST7 / MM0..MM7 raw 80-bit from FXSAVE) */
    uint8_t  xmm[8][16];      /* offset 112..239 (XMM0..XMM7 raw 128-bit from FXSAVE) */
    uint8_t  mem_out[16];     /* offset 240..255 */
} MmxTestResult;

typedef struct __attribute__((packed)) MmxCaseFileHeader {
    char     magic[8];        /* "MMXCAS01" */
    uint32_t count;
    uint32_t reserved;
    uint64_t seed;
} MmxCaseFileHeader;

typedef struct __attribute__((packed)) MmxResultFileHeader {
    char     magic[8];        /* "MMXRES01" */
    uint32_t count;
    uint32_t reserved;
} MmxResultFileHeader;

typedef struct MmxCpuInfo {
    char     vendor[16];
    char     brand[64];
    char     hypervisor_vendor[16];
    char     microcode[32];
    char     platform[64];
    char     hw_class[32];
    uint32_t raw_eax;
    uint32_t family;
    uint32_t model;
    uint32_t stepping;
    uint32_t mxcsr_mask;
    int32_t  has_mmx;
    int32_t  has_sse;
    int32_t  has_sse2;
    int32_t  hypervisor;
    int32_t  is_northwood;
} MmxCpuInfo;

_Static_assert(sizeof(MmxTestCase) == 128, "MmxTestCase must be 128 bytes");
_Static_assert(sizeof(MmxTestResult) == 256, "MmxTestResult must be 256 bytes");
_Static_assert(sizeof(MmxCaseFileHeader) == 24, "MmxCaseFileHeader must be 24 bytes");
_Static_assert(sizeof(MmxResultFileHeader) == 16, "MmxResultFileHeader must be 16 bytes");

#ifdef __cplusplus
extern "C" {
#endif

void mmx_hw_exec_case(const MmxTestCase *tc, MmxTestResult *res);

#ifdef __cplusplus
}
#endif

#endif /* Y2KBOX_MMX_VERIFY_H */
