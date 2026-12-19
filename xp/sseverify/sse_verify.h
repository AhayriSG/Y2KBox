/*
 * Y2KBox Two-Stage SSE/SSE2 Verification Harness — Shared Binary Protocol
 *
 * Stage 1: Physical SSE/SSE2 Hardware (x86-64 / IA-32 Pentium 4 Northwood)
 *          vs QEMU SoftFloat/TCG (Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1)
 * Stage 2: Y2KBox Native Host-SSE2 Fast Path
 *          (Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=0) vs QEMU SoftFloat
 *
 * Target baseline: Intel Pentium 4 Northwood (xp-p4, Family 15, Model 2) —
 * strictly SSE + SSE2 only (no SSE3/SSSE3/SSE4/AVX/FISTTP).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef Y2KBOX_SSE_VERIFY_H
#define Y2KBOX_SSE_VERIFY_H

#include <stdint.h>
#include <stddef.h>

#define SSEV_CASE_MAGIC   "SSECAS01"
#define SSEV_RES_MAGIC    "SSERES01"
#define SSEV_END_MAGIC    "SSEEND01"
#define SSEV_CPU_MAGIC    "SSECPU01"

/* Case flags */
#define SSE_CASE_DIRECTED 0x0001u
#define SSE_CASE_RANDOM   0x0002u

/* Fault codes in SseTestResult.faulted */
#define SSE_FAULT_NONE    0u
#define SSE_FAULT_GP      1u  /* #GP(13): unaligned MOVAPS/APD/DQA or reserved MXCSR */
#define SSE_FAULT_XM      2u  /* #XM(19): unmasked SSE/SSE2 SIMD FP exception */
#define SSE_FAULT_MF      3u  /* #MF(16): x87 FPU exception in interleave sequence */

/* Result comparison field masks (prefixed SSE_CHK_ to avoid Windows SDK collisions) */
#define SSE_CHK_XMM0      0x0001u
#define SSE_CHK_XMM1      0x0002u
#define SSE_CHK_MXCSR     0x0004u
#define SSE_CHK_EFLAGS    0x0008u
#define SSE_CHK_GPR       0x0010u
#define SSE_CHK_MXCSR_MID 0x0020u
#define SSE_CHK_X87       0x0040u

/* EFLAGS bits defined by COMISS/UCOMISS/COMISD/UCOMISD: OF|SF|ZF|AF|PF|CF */
#define SSE_COMIS_EFLAGS_MASK 0x08D5u

/* MXCSR bit definitions */
#define SSE_MXCSR_IE      0x0001u
#define SSE_MXCSR_DE      0x0002u
#define SSE_MXCSR_ZE      0x0004u
#define SSE_MXCSR_OE      0x0008u
#define SSE_MXCSR_UE      0x0010u
#define SSE_MXCSR_PE      0x0020u
#define SSE_MXCSR_FLAGS   0x003Fu
#define SSE_MXCSR_DAZ     0x0040u
#define SSE_MXCSR_MASKS   0x1F80u
#define SSE_MXCSR_RC_RN   0x0000u
#define SSE_MXCSR_RC_DOWN 0x2000u
#define SSE_MXCSR_RC_UP   0x4000u
#define SSE_MXCSR_RC_ZERO 0x6000u
#define SSE_MXCSR_FTZ     0x8000u
#define SSE_MXCSR_DEFAULT 0x1F80u

/* Stage 1 architectural comparison classes */
typedef enum {
    SSE_CMP_EXACT = 0,       /* Bit-identical XMM, MXCSR, EFLAGS, GPR, faulted */
    SSE_CMP_APPROX_12BIT,    /* RCPPS/RCPSS/RSQRTPS/RSQRTSS: rel err <= 1.5*2^-12 */
    SSE_CMP_FAULT_CHECK,     /* Guarded #GP / #XM fault verification */
} SseCmpClass;

/*
 * Verified 32-bit IA-32 SSE + SSE2 operation inventory (Pentium 4 Northwood ISA).
 * Ops 0..11 are the 12 instructions with Y2KBox native host-SSE2 fast paths
 * (SSE_HELPER_S_FAST in target/i386/ops_sse.h).
 * See xp/sseverify/README.md for exact verified coverage and explicit exclusions.
 */
typedef enum {
    /* A. Native Host-SSE2 Fast-Path Arithmetic (0..11) */
    SSE_OP_ADDPS = 0,
    SSE_OP_SUBPS,
    SSE_OP_MULPS,
    SSE_OP_ADDSS,
    SSE_OP_SUBSS,
    SSE_OP_MULSS,
    SSE_OP_ADDPD,
    SSE_OP_SUBPD,
    SSE_OP_MULPD,
    SSE_OP_ADDSD,
    SSE_OP_SUBSD,
    SSE_OP_MULSD,

    /* B. SoftFloat SSE/SSE2 Div, Sqrt, Min/Max & 12-bit Approx (12..31) */
    SSE_OP_DIVPS,
    SSE_OP_DIVSS,
    SSE_OP_DIVPD,
    SSE_OP_DIVSD,
    SSE_OP_SQRTPS,
    SSE_OP_SQRTSS,
    SSE_OP_SQRTPD,
    SSE_OP_SQRTSD,
    SSE_OP_MINPS,
    SSE_OP_MINSS,
    SSE_OP_MINPD,
    SSE_OP_MINSD,
    SSE_OP_MAXPS,
    SSE_OP_MAXSS,
    SSE_OP_MAXPD,
    SSE_OP_MAXSD,
    SSE_OP_RCPPS,
    SSE_OP_RCPSS,
    SSE_OP_RSQRTPS,
    SSE_OP_RSQRTSS,

    /* C. SSE/SSE2 FP Comparisons (32..39) */
    SSE_OP_CMPPS,         /* extra[2:0] selects predicate 0..7 */
    SSE_OP_CMPSS,         /* extra[2:0] selects predicate 0..7 */
    SSE_OP_CMPPD,         /* extra[2:0] selects predicate 0..7 */
    SSE_OP_CMPSD,         /* extra[2:0] selects predicate 0..7 */
    SSE_OP_COMISS,
    SSE_OP_UCOMISS,
    SSE_OP_COMISD,
    SSE_OP_UCOMISD,

    /* D. SSE/SSE2 Conversions (40..57) */
    SSE_OP_CVTPS2PD,
    SSE_OP_CVTPD2PS,
    SSE_OP_CVTSS2SD,
    SSE_OP_CVTSD2SS,
    SSE_OP_CVTDQ2PS,
    SSE_OP_CVTDQ2PD,
    SSE_OP_CVTSI2SS,
    SSE_OP_CVTSI2SD,
    SSE_OP_CVTPS2DQ,
    SSE_OP_CVTPD2DQ,
    SSE_OP_CVTSS2SI,
    SSE_OP_CVTSD2SI,
    SSE_OP_CVTTPS2DQ,
    SSE_OP_CVTTPD2DQ,
    SSE_OP_CVTTSS2SI,
    SSE_OP_CVTTSD2SI,
    SSE_OP_CVTPI2PS,      /* MMX->XMM with EMMS cleanup */
    SSE_OP_CVTPS2PI,      /* XMM->MMX (out in xmm1[0..7]) with EMMS cleanup */

    /* E. Logical, Shuffles, Unpacks, Loads/Stores & Sign Masks (58..77) */
    SSE_OP_ANDPS,
    SSE_OP_ANDNPS,
    SSE_OP_ORPS,
    SSE_OP_XORPS,
    SSE_OP_SHUFPS,        /* extra[1:0] selects 4 imm8 shuffle patterns */
    SSE_OP_SHUFPD,        /* extra[1:0] selects imm8 0..3 */
    SSE_OP_UNPCKLPS,
    SSE_OP_UNPCKHPS,
    SSE_OP_UNPCKLPD,
    SSE_OP_UNPCKHPD,
    SSE_OP_MOVAPS_ALN,    /* 16B aligned load+store */
    SSE_OP_MOVUPS_UNALN,  /* unaligned (+1/+4/+8 via extra) load+store */
    SSE_OP_MOVAPD_ALN,    /* 16B aligned double load+store */
    SSE_OP_MOVUPD_UNALN,  /* unaligned (+1/+4/+8 via extra) double load+store */
    SSE_OP_MOVDQA_ALN,    /* 16B aligned integer load+store */
    SSE_OP_MOVDQU_UNALN,  /* unaligned (+1/+4/+8 via extra) integer load+store */
    SSE_OP_MOVSS_MOVSD,   /* extra=0: reg movss, 1: mem movss, 2: reg movsd, 3: mem movsd */
    SSE_OP_MOV_HALF,      /* extra=0: movlps, 1: movhps, 2: movlhps, 3: movhlps, 4: movlpd, 5: movhpd */
    SSE_OP_MOVMSKPS,
    SSE_OP_MOVMSKPD,

    /* F. SSE2 128-bit Packed Integer Operations (78..97) */
    SSE_OP_PADDB,
    SSE_OP_PADDW,
    SSE_OP_PADDD,
    SSE_OP_PADDQ,
    SSE_OP_PADDS_SAT,     /* extra=0: paddsb, 1: paddsw, 2: paddusb, 3: paddusw */
    SSE_OP_PSUB_INT,      /* extra=0: psubb, 1: psubw, 2: psubd, 3: psubq */
    SSE_OP_PSUBS_SAT,     /* extra=0: psubsb, 1: psubsw, 2: psubusb, 3: psubusw */
    SSE_OP_PMUL_W,        /* extra=0: pmullw, 1: pmulhw, 2: pmulhuw */
    SSE_OP_PMULUDQ,
    SSE_OP_PMADDWD,
    SSE_OP_PSADBW,
    SSE_OP_PAVG,          /* extra=0: pavgb, 1: pavgw */
    SSE_OP_PMINMAX_INT,   /* extra=0: pminub, 1: pmaxub, 2: pminsw, 3: pmaxsw */
    SSE_OP_PCMP_INT,      /* extra=0..2: pcmpeqb/w/d, 3..5: pcmpgtb/w/d */
    SSE_OP_PLOGIC_INT,    /* extra=0: pand, 1: pandn, 2: por, 3: pxor */
    SSE_OP_PSHIFT_INT,    /* extra=0..2: psllw/d/q, 3..5: psrlw/d/q, 6..7: psraw/d, 8..9: pslldq/psrldq */
    SSE_OP_PACK_UNPCK,    /* extra=0..2: packsswb/uswb/ssdw, 3..6: punpcklbw/wd/dq/qdq, 7..10: punpckhbw/wd/dq/qdq */
    SSE_OP_PSHUF_INT,     /* extra=0: pshufd(0x1B), 1: pshufd(0xB1), 2: pshuflw(0x1B), 3: pshufhw(0x1B) */
    SSE_OP_INT_XFER,      /* extra=0: movd, 1: movq, 2: pmovmskb, 3: pextrw, 4: pinsrw, 5: movq2dq, 6: movdq2q */
    SSE_OP_ANDPD_XORPD,   /* extra=0: andpd, 1: andnpd, 2: orpd, 3: xorpd */

    /* G. MXCSR, Alignment/Exception Traps & Cross-Unit Sequences (98..107) */
    SSE_OP_SEQ_MXCSR_RT,       /* ldmxcsr -> stmxcsr + fxsave mxcsr_mask in mxcsr_mid */
    SSE_OP_SEQ_MXCSR_STICKY,   /* accumulate sticky flags across ops until ldmxcsr clears */
    SSE_OP_SEQ_MXCSR_VS_X87CW, /* opposing x87 CW vs MXCSR: proves SSE follows MXCSR only */
    SSE_OP_SEQ_DAZ_FTZ,        /* DAZ/FTZ matrix on subnormals & underflows (f32/f64) */
    SSE_OP_SEQ_FAST_TRANS,     /* MXCSR PE=1 fast -> RC/PE=0 slow -> PE=1 fast transition */
    SSE_OP_SEQ_ALIGN_GP,       /* guarded unaligned movaps/movapd/movdqa/movntps/movntpd/movntdq -> #GP(13) */
    SSE_OP_SEQ_MXCSR_RES_GP,   /* guarded ldmxcsr with reserved bits -> #GP(13) */
    SSE_OP_SEQ_UNMASKED_XM,    /* guarded unmasked IE/DE/ZE/OE/UE/PE -> #XM(19) */
    SSE_OP_SEQ_X87_MF_SSE2,    /* SSE2 fast -> recoverable x87 #MF -> SSE2 fast + x87 check */
    SSE_OP_SEQ_FXSAVE_XMM,     /* fxsave/fxrstor full xmm0..xmm7 + MXCSR preservation */

    /* H. Additional MMX/XMM Conversions, Non-Temporal/Masked Stores, Fences & Prefetch (108..116) */
    SSE_OP_CVTTPS2PI,          /* SSE1 truncated xmm0->mm0 (2xf32->2xi32) + MMX/EMMS verify */
    SSE_OP_CVTPI2PD,           /* SSE2 mm0->xmm0 (2xi32->2xf64) + MMX/EMMS verify */
    SSE_OP_CVTPD2PI,           /* SSE2 rounded xmm0->mm0 (2xf64->2xi32) + MMX/EMMS verify */
    SSE_OP_CVTTPD2PI,          /* SSE2 truncated xmm0->mm0 (2xf64->2xi32) + MMX/EMMS verify */
    SSE_OP_MOVNT,              /* extra=0: movntps, 1: movntpd, 2: movntdq, 3: movntq, 4/5: movnti */
    SSE_OP_MASKMOVDQU,         /* SSE2 16B selective masked byte store to [edi/rdi] */
    SSE_OP_MASKMOVQ,           /* SSE1 8B MMX selective masked byte store + MMX/EMMS verify */
    SSE_OP_FENCE,              /* extra=0: sfence, 1: lfence, 2: mfence (decode + coherence) */
    SSE_OP_PREFETCH,           /* extra=0..3: prefetchnta/t0/t1/t2 (non-faulting hint) */

    SSE_OP_BASE_COUNT,

    /* I. Memory-Operand FP, Immediate Shifts, Self-Aliasing, XMM Cache Pressure & SSE1/2 MMX (117..122) */
    SSE_OP_MEM_FP_ARITH = SSE_OP_BASE_COUNT, /* extra=0..15: add/sub/mul/div ps/ss/pd/sd [mem] */
    SSE_OP_MEM_FP_CMP,         /* extra=0..7: min/max ps/pd [mem], comis/ucomis s/d [mem] */
    SSE_OP_PSHIFT_IMM,         /* extra=0..17: psll/psrl/psra w/d/q + pslldq/psrldq imm (incl. >=width) */
    SSE_OP_SHUF_ALIAS_MEM,     /* extra=0..11: self-alias & [mem] shufps/pshufd/lw/hw/punpck/pack */
    SSE_OP_SEQ_XMM_CACHE_PRESSURE, /* extra=0..1: 8-reg xmm0..xmm7 cache eviction & barrier chain */
    SSE_OP_MMX_SSE_INT,        /* extra=0..15: pshufw/pavg/pmin/pmax/pmulhuw/psadbw/paddq/psubq/pmuludq/pmovmskb/pextrw/pinsrw + EMMS */

    /* J. Exhaustive XMM Cache Op-Mix, Scalar Upper-Lane Preservation & Unaligned Mem Ops (123..125) */
    SSE_OP_XMM_CACHE_ALL_OPS,      /* extra=0..3: every xmm_cacheable_insn op across xmm0..xmm7 + Win64 eviction & MMX/FP barriers */
    SSE_OP_SCALAR_UPPER_PRESERVE,  /* extra=0..15: scalar ss/sd/cvt upper-lane [127:32]/[127:64] preservation under edge inputs */
    SSE_OP_UNALIGNED_MEM_OPS,      /* extra=0..15: unaligned +1/+3/+5/+7 movups/upd/dqu/ss/sd/lps/hps/lpd/hpd/movq/movd */

    SSE_OP_COUNT
} SseOpId;

typedef struct __attribute__((packed)) SseTestCase {
    uint32_t case_id;     /* offset  0 */
    uint16_t op_id;       /* offset  4 */
    uint16_t flags;       /* offset  6 */
    uint32_t mxcsr;       /* offset  8 */
    uint16_t x87_cw;      /* offset 12 */
    uint16_t extra;       /* offset 14 */
    uint8_t  op_a[16];    /* offset 16 */
    uint8_t  op_b[16];    /* offset 32 */
    uint32_t mxcsr2;      /* offset 48 */
    int32_t  gpr_in;      /* offset 52 */
    uint32_t extra2;      /* offset 56 */
    uint32_t pad;         /* offset 60..63 */
} SseTestCase;

typedef struct __attribute__((packed)) SseTestResult {
    uint32_t case_id;      /* offset  0 */
    uint16_t op_id;        /* offset  4 */
    uint16_t eflags;       /* offset  6 */
    uint32_t mxcsr_before; /* offset  8 */
    uint32_t mxcsr_after;  /* offset 12 */
    uint8_t  xmm0[16];     /* offset 16 */
    uint8_t  xmm1[16];     /* offset 32 */
    uint32_t gpr_out;      /* offset 48 */
    uint32_t mxcsr_mid;    /* offset 52 */
    uint16_t x87_sw;       /* offset 56 */
    uint16_t x87_cw_after; /* offset 58 */
    uint8_t  faulted;      /* offset 60 */
    uint8_t  pad[3];       /* offset 61..63 */
} SseTestResult;

typedef struct __attribute__((packed)) SseCaseFileHeader {
    char     magic[8];     /* "SSECAS01" */
    uint32_t count;
    uint32_t reserved;
    uint64_t seed;
} SseCaseFileHeader;

typedef struct __attribute__((packed)) SseResultFileHeader {
    char     magic[8];     /* "SSERES01" */
    uint32_t count;
    uint32_t reserved;
} SseResultFileHeader;

typedef struct SseCpuInfo {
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
    int32_t  has_sse;
    int32_t  has_sse2;
    int32_t  hypervisor;
    int32_t  is_northwood;
} SseCpuInfo;

typedef struct SseTrapAddrs {
    uintptr_t gp_begin;
    uintptr_t gp_end;
    uintptr_t gp_recover;
    uintptr_t xm_begin;
    uintptr_t xm_end;
    uintptr_t xm_recover;
    uintptr_t mf_begin;
    uintptr_t mf_end;
    uintptr_t mf_recover;
} SseTrapAddrs;

_Static_assert(sizeof(SseTestCase) == 64, "SseTestCase must be 64 bytes");
_Static_assert(sizeof(SseTestResult) == 64, "SseTestResult must be 64 bytes");
_Static_assert(sizeof(SseCaseFileHeader) == 24, "SseCaseFileHeader must be 24 bytes");
_Static_assert(sizeof(SseResultFileHeader) == 16, "SseResultFileHeader must be 16 bytes");
_Static_assert(sizeof(SseCpuInfo) == 260, "SseCpuInfo must be 260 bytes");

#ifdef __cplusplus
extern "C" {
#endif

void sse_hw_exec_case(const SseTestCase *tc, SseTestResult *res);
void sse_hw_get_trap_addrs(SseTrapAddrs *out);

#ifdef __cplusplus
}
#endif

#endif /* Y2KBOX_SSE_VERIFY_H */
