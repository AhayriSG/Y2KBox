/*
 * Y2KBox unified cross-unit x87/MMX/SSE/SSE2 interaction, memory-boundary,
 * and deterministic randomized sequence verification ABI (PR #21).
 *
 * Fits directly into the PR #15-18 verification build & execution model:
 *   - Stage 0: Executor self-validation (capture non-contamination, #PF/#GP/#MF/#XM
 *              delivery & recovery, canary integrity, host-state cleanliness)
 *   - Stage 1: Native physical silicon (fpu_hw_ops.S + isolated subprocesses for
 *              faulting cases) vs QEMU SoftFloat
 *   - Stage 2: 4-configuration QEMU differential (SoftFloat, x87-fast-only,
 *              SSE2-fast-only, combined fast) with 100% bit-exact comparison
 *              and runtime fast-path counter verification
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef Y2KBOX_FPU_SEQ_VERIFY_H
#define Y2KBOX_FPU_SEQ_VERIFY_H

#include <stdint.h>
#include <stddef.h>

#define FPUV_CASE_MAGIC  "FPUCAS01"
#define FPUV_RES_MAGIC   "FPURES01"
#define FPUV_END_MAGIC   "FPUEND01"
#define FPUV_CPU_MAGIC   "FPUCPU01"

#define FPU_MAX_STEPS    32u
#define FPU_ARENA_PAGES  4u
#define FPU_PAGE_SIZE    4096u
#define FPU_ARENA_SIZE   (FPU_ARENA_PAGES * FPU_PAGE_SIZE)
#define FPU_GUEST_ARENA_VA 0x40000000u

/* Default control registers */
#define FPU_X87_CW_DEFAULT  0x037Fu
#define FPU_MXCSR_DEFAULT   0x00001F80u

/* Canary byte patterns placed around arena output slots */
#define FPU_CANARY_LEAD_BYTE  0xA5u
#define FPU_CANARY_TRAIL_BYTE 0x5Au
#define FPU_CANARY_RO_BYTE    0x3Cu

/* Case flags */
#define FPU_CASE_DIRECTED        (1u << 0)
#define FPU_CASE_RANDOM          (1u << 1)
#define FPU_CASE_SELF_TEST       (1u << 2)
#define FPU_CASE_ISOLATE_HOST    (1u << 3) /* Execute native Stage 1 in isolated subprocess */
#define FPU_CASE_CHECK_CANARIES  (1u << 4) /* Verify 64-byte leading/trailing canaries */
#define FPU_CASE_METAMORPHIC     (1u << 5) /* Paired metamorphic / invariant test */
#define FPU_CASE_EXPECT_EXACT_SW (1u << 6) /* Enforce defined SW/MXCSR bits strictly */
#define FPU_CASE_STACK_STRICT    (1u << 7) /* Enforce strict HW match on x87 stack-fault regression */

/* Arena page selection modes (mem_mode) */
typedef enum FpuMemMode {
    FPU_MEM_PAGE0_ALIGNED   = 0, /* Page 0 (RW): aligned offset inside Page 0 */
    FPU_MEM_PAGE0_UNALIGNED = 1, /* Page 0 (RW): unaligned offset inside Page 0 */
    FPU_MEM_PAGE01_CROSS    = 2, /* Valid crossing: Page 0 -> Page 1 (both RW) */
    FPU_MEM_PAGE2_GUARD     = 3, /* Unmapped guard Page 2 (P=0 / PROT_NONE / PAGE_NOACCESS) */
    FPU_MEM_PAGE12_CROSS    = 4, /* Faulting crossing: Page 1 (RW) -> Page 2 (Guard) */
    FPU_MEM_PAGE3_RO        = 5  /* Read-only Page 3 (R/W=0 + CR0.WP=1 / PROT_READ / PAGE_READONLY) */
} FpuMemMode;

/* Normalized architectural fault classes */
typedef enum FpuFaultClass {
    FPU_FAULT_NONE             = 0,
    FPU_FAULT_GP               = 1, /* #GP(13): unaligned 16B SSE mem or reserved LDMXCSR */
    FPU_FAULT_PF_NP_READ       = 2, /* #PF(14): not-present guard page read */
    FPU_FAULT_PF_NP_WRITE      = 3, /* #PF(14): not-present guard page write */
    FPU_FAULT_PF_RO_WRITE      = 4, /* #PF(14): read-only page write (CR0.WP=1) */
    FPU_FAULT_MF               = 5, /* #MF(16): unmasked x87 exception on FWAIT */
    FPU_FAULT_XM               = 6, /* #XM(19): unmasked SSE/SSE2 SIMD FP exception */
    FPU_FAULT_OTHER_UNEXPECTED = 7  /* Any unexpected fault/signal/crash -> HARD FAIL */
} FpuFaultClass;

/* Execution environment origin (distinguishes guest vs Linux/Windows host faults) */
typedef enum FpuEnvOrigin {
    FPU_ORIGIN_GUEST_QEMU   = 0,
    FPU_ORIGIN_HOST_LINUX   = 1,
    FPU_ORIGIN_HOST_WINDOWS = 2
} FpuEnvOrigin;

/* High-level test categories */
typedef enum FpuSeqCategory {
    FPU_CAT_SELF_VALIDATE      = 0,  /* Stage 0 executor & capture self-tests */
    FPU_CAT_MIX_LD_ARITH_ST    = 1,  /* 2.B.1 x87 load->arith->store->reload->cmp */
    FPU_CAT_MIX_RC_SWITCH      = 2,  /* 2.B.2 x87 RC switch->arith->restore->repeat */
    FPU_CAT_MIX_PC_SWITCH      = 3,  /* 2.B.3 x87 PC transitions mid-chain */
    FPU_CAT_MIX_ARITH_FIST     = 4,  /* 2.B.4 x87 arith -> integer conversion across RCs */
    FPU_CAT_MIX_CMP_BRANCH     = 5,  /* 2.B.5 x87 compare -> conditional control flow */
    FPU_CAT_MIX_STACK_ARITH    = 6,  /* 2.B.6 x87 stack ops + arith + stores */
    FPU_CAT_MIX_MMX_EMMS_X87   = 7,  /* 2.B.7 MMX -> EMMS -> x87 tag/stack check */
    FPU_CAT_MIX_SSE_MXCSR      = 8,  /* 2.B.8 SSE arith -> MXCSR changes -> SSE arith */
    FPU_CAT_MIX_SSE_X87_CVT    = 9,  /* 2.B.9 SSE/SSE2 conversions mixed with x87 */
    FPU_CAT_MIX_X87_SSE_INDEP  = 10, /* 2.B.10 Interleaved x87/SSE independence */
    FPU_CAT_MIX_FAST_SOFT      = 11, /* 2.B.11 Fast-path + SoftFloat interleaving */
    FPU_CAT_MIX_ENV_ARITH      = 12, /* 2.B.12 FNSTENV/FNSAVE/FXSAVE + further arith */
    FPU_CAT_EXCP_RECOVERY      = 13, /* 2.C/D Exceptions, #MF/#XM, host-CW persistence */
    FPU_CAT_MEM_BOUNDARY       = 14, /* 2.E 4-page arena, crossings, #PF/#GP, canaries */
    FPU_CAT_LONG_NUMERICAL     = 15, /* 2.F 32-256 step accumulation/drift/cancellation */
    FPU_CAT_METAMORPHIC        = 16, /* 2.G Save/restore, equivalence, preservation */
    FPU_CAT_RANDOM_SEQ         = 17, /* 3. Deterministic randomized sequences */
    FPU_CAT_COUNT              = 18
} FpuSeqCategory;

/* Bytecode micro-opcodes — MUST stay synchronized across fpu_hw_ops.S & fpu_guest.asm */
typedef enum FpuSeqOpId {
    FSEQ_OP_NOP           = 0,  /* No-op */
    FSEQ_OP_FLDCW_ALT     = 1,  /* a=0: alt_x87_cw, a=1: init_x87_cw, a=2: preset[b] */
    FSEQ_OP_LDMXCSR_ALT   = 2,  /* a=0: alt_mxcsr, a=1: init_mxcsr, a=2: preset[b] */
    FSEQ_OP_SNAP_MID      = 3,  /* Non-destructive mid-sequence cw/sw/mxcsr snapshot */
    FSEQ_OP_FNCLEX        = 4,  /* fnclex */
    FSEQ_OP_FWAIT         = 5,  /* guarded fwait */

    FSEQ_OP_X87_FADD      = 6,  /* a=0:st0,st1 1:st1,st0 2:faddp 3:m64 4:m32 */
    FSEQ_OP_X87_FSUB      = 7,  /* a=0:st0,st1 1:st1,st0 2:fsubp 3:m64 4:m32 */
    FSEQ_OP_X87_FMUL      = 8,  /* a=0:st0,st1 1:st1,st0 2:fmulp 3:m64 4:m32 */
    FSEQ_OP_X87_FDIV      = 9,  /* a=0:st0,st1 1:st1,st0 2:fdivp 3:m64 4:m32 */
    FSEQ_OP_X87_UNARY     = 10, /* a=0:fsqrt 1:fchs 2:fabs 3:frndint 4:fscale 5:fprem */
    FSEQ_OP_X87_STACK     = 11, /* a=0:fxch1 1:fxch2 2:fld st0 3:fld st1 4:fst st1 5:fstp st0 6:ffree st0 7:fincstp 8:fdecstp 9:fld1 10:fldz */
    FSEQ_OP_X87_MEM_LD    = 12, /* guarded arena load: a=0:f32 1:f64 2:f80 3:i16 4:i32 5:i64 */
    FSEQ_OP_X87_MEM_ST    = 13, /* guarded arena store: a=0:fst32 1:fstp32 2:fst64 3:fstp64 4:fstp80 5:fist16 6:fistp16 7:fist32 8:fistp32 9:fistp64 */
    FSEQ_OP_X87_CMP_BR    = 14, /* a=0:fcomi 1:fucomi 2:fcomip 3:fucomip 4:fcom+sahf 5:ftst+sahf; b=1 push branch val */
    FSEQ_OP_X87_ENV_RT    = 15, /* a=0:fnstenv+clobber+fldenv 1:fnsave+clobber+frstor 2:fxsave+clobber+fxrstor */

    FSEQ_OP_MMX_ALU       = 16, /* a=0..11:base 12:pmulhw 13:pmulhuw 14:pmaddwd 15:packuswb 16:pshufw 17..19:punpckl{bw,wd,dq} m32 20:psra 21:pmovmskb */
    FSEQ_OP_MMX_XMM_CVT   = 17, /* a=0:cvtpi2ps 1:cvtps2pi 2:cvttps2pi 3:cvtpi2pd 4:cvtpd2pi 5:cvttpd2pi 6:movq2dq 7:movdq2q */
    FSEQ_OP_EMMS          = 18, /* emms */

    FSEQ_OP_SSE_ADD       = 19, /* a=0:addps 1:addss 2:addpd 3:addsd (xmm0,1) 4:addps(2,3) 5:addpd(4,5) 6:addss(6,7) 7:addsd(6,7) */
    FSEQ_OP_SSE_SUB       = 20, /* a=0..7 subps/subss/subpd/subsd across xmm0..xmm7 */
    FSEQ_OP_SSE_MUL       = 21, /* a=0..7 mulps/mulss/mulpd/mulsd across xmm0..xmm7 */
    FSEQ_OP_SSE_DIV_SQRT  = 22, /* a=0:divps 1:divss 2:divpd 3:divsd 4:sqrtps 5:sqrtss 6:sqrtpd 7:sqrtsd */
    FSEQ_OP_SSE_MINMAX_CMP= 23, /* a=0:minps 1:maxps 2:minpd 3:maxpd 4:comiss 5:ucomiss 6:comisd 7:ucomisd */
    FSEQ_OP_SSE_CVT_FP    = 24, /* a=0:ps2pd 1:pd2ps 2:ss2sd 3:sd2ss 4:dq2ps 5:ps2dq 6:ttps2dq 7:dq2pd 8:pd2dq 9:ttpd2dq */
    FSEQ_OP_SSE_CVT_GPR   = 25, /* a=0:ss2si 1:ttss2si 2:sd2si 3:ttsd2si 4:si2ss 5:si2sd */
    FSEQ_OP_SSE_SHUF_INT  = 26, /* a=0..7:base 8..11:8-reg xmm0..xmm7 cache eviction bursts (int/fp/shuf/pack) */
    FSEQ_OP_SSE_MEM_LD    = 27, /* guarded arena load: a=0:movaps 1:movups 2:movapd 3:movupd 4:movdqa 5:movdqu 6:movss 7:movsd */
    FSEQ_OP_SSE_MEM_ST    = 28, /* guarded arena store: a=0:movaps 1:movups 2:movapd 3:movupd 4:movdqa 5:movdqu 6:movss 7:movsd 8:movntps 9:movntdq */
    FSEQ_OP_SSE_X87_BRIDGE= 29, /* a=0:x87->f32->xmm0 1:x87->f64->xmm0 2:xmm0->f32->x87 3:xmm0->f64->x87 */
    FSEQ_OP_X87_TRIG      = 30, /* a=0:fsin 1:fcos 2:fsincos 3:fptan */

    FSEQ_OP_COUNT         = 31
} FpuSeqOpId;

typedef struct __attribute__((packed)) FPUSeqStep {
    uint8_t op;
    uint8_t a;
    uint8_t b;
    uint8_t flags;
} FPUSeqStep;

typedef struct __attribute__((packed)) FPUSeqCase {
    uint32_t   case_id;             /* offset 0   */
    uint16_t   category;            /* offset 4   */
    uint16_t   step_count;          /* offset 6   */
    uint16_t   repeat_count;        /* offset 8   */
    uint16_t   flags;               /* offset 10  */
    uint8_t    expected_fault;      /* offset 12  */
    uint8_t    mem_mode;            /* offset 13  */
    uint8_t    init_x87_depth;      /* offset 14  (0..8) */
    uint8_t    pad0;                /* offset 15  */

    uint16_t   init_x87_cw;         /* offset 16  */
    uint16_t   alt_x87_cw;          /* offset 18  */
    uint32_t   init_mxcsr;          /* offset 20  */
    uint32_t   alt_mxcsr;           /* offset 24  */
    int32_t    int32_val;           /* offset 28  */

    uint8_t    init_st[8][10];      /* offset 32..111  (ST0..ST7 raw 80-bit) */
    uint8_t    init_xmm[8][16];     /* offset 112..239 (XMM0..XMM7 128-bit)  */

    uint64_t   mem_f64;             /* offset 240 */
    uint32_t   mem_f32;             /* offset 248 */
    uint16_t   mem_i16;             /* offset 252 */
    uint16_t   mem_offset;          /* offset 254 (offset inside arena) */
    uint8_t    mem_128[16];         /* offset 256..271 */

    FPUSeqStep steps[FPU_MAX_STEPS];/* offset 272..399 (32 * 4 = 128 bytes) */

    uint64_t   seed;                /* offset 400 */
    uint32_t   expected_cr2_off;    /* offset 408 */
    uint8_t    expected_pf_write;   /* offset 412 */
    uint8_t    expected_pf_present; /* offset 413 */
    uint8_t    meta_pair_kind;      /* offset 414 (metamorphic invariant ID) */
    uint8_t    pad1[97];            /* offset 415..511 */
} FPUSeqCase;

typedef struct __attribute__((packed)) FPUSeqResult {
    uint32_t case_id;               /* offset 0   */
    uint16_t category;              /* offset 4   */
    uint16_t cw_before;             /* offset 6   */
    uint16_t cw_after;              /* offset 8   (from FXSAVE BEFORE FNSTENV!) */
    uint16_t sw_after;              /* offset 10  (from FXSAVE) */
    uint16_t tw_after;              /* offset 12  (full 16-bit TW from FNSTENV) */
    uint8_t  ftw_after;             /* offset 14  (abridged 8-bit FTW from FXSAVE) */
    uint8_t  top_after;             /* offset 15  */

    uint32_t mxcsr_before;          /* offset 16  */
    uint32_t mxcsr_mid;             /* offset 20  */
    uint32_t mxcsr_after;           /* offset 24  */
    uint16_t cw_mid;                /* offset 28  */
    uint16_t sw_mid;                /* offset 30  */
    uint16_t tw_mid;                /* offset 32  */
    uint16_t eflags;                /* offset 34  (CF|PF|ZF) */
    uint32_t branch_trace;          /* offset 36  */
    uint32_t gpr_out;               /* offset 40  */
    uint8_t  fault_class;           /* offset 44  (FpuFaultClass) */
    uint8_t  fault_step;            /* offset 45  */
    uint8_t  canary_ok;             /* offset 46  (bit0=lead, bit1=trail, bit2=ro) */
    uint8_t  host_clean;            /* offset 47  (bit0=fcw_ok, bit1=mxcsr_ok) */

    uint32_t raw_fault_vec_or_sig;  /* offset 48  */
    uint32_t raw_fault_err;         /* offset 52  */
    uint32_t raw_fault_addr_off;    /* offset 56  */
    uint8_t  env_origin;            /* offset 60  (FpuEnvOrigin) */
    uint8_t  pad0[3];               /* offset 61..63 */

    uint8_t  st[8][10];             /* offset 64..143  (ST0..ST7 / MM0..MM7) */
    uint8_t  xmm[8][16];            /* offset 144..271 (XMM0..XMM7) */
    uint8_t  mem_out[64];           /* offset 272..335 (arena target window) */
    uint8_t  pad1[48];              /* offset 336..383 */
} FPUSeqResult;

typedef struct __attribute__((packed)) FPUCaseFileHeader {
    char     magic[8];              /* "FPUCAS01" */
    uint32_t count;
    uint32_t reserved;
    uint64_t seed;
} FPUCaseFileHeader;

typedef struct __attribute__((packed)) FPUResultFileHeader {
    char     magic[8];              /* "FPURES01" */
    uint32_t count;
    uint32_t reserved;
} FPUResultFileHeader;

typedef struct FPUCpuInfo {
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
    int32_t  has_fpu;
    int32_t  has_mmx;
    int32_t  has_sse;
    int32_t  has_sse2;
    int32_t  hypervisor;
    int32_t  is_northwood;
} FPUCpuInfo;

typedef struct FPUTrapAddrs {
    uintptr_t exec_begin;
    uintptr_t exec_end;
    uintptr_t fault_recover;
} FPUTrapAddrs;

/* Shared fault state passed between OS signal/VEH handler and ASM executor */
typedef struct FPUActiveFault {
    uint8_t  fault_class;
    uint8_t  fault_step;
    uint8_t  pad[2];
    uint32_t raw_vec_or_sig;
    uint32_t raw_err;
    uint32_t raw_addr_off;
} FPUActiveFault;

_Static_assert(sizeof(FPUSeqStep) == 4, "FPUSeqStep must be 4 bytes");
_Static_assert(sizeof(FPUSeqCase) == 512, "FPUSeqCase must be 512 bytes");
_Static_assert(sizeof(FPUSeqResult) == 384, "FPUSeqResult must be 384 bytes");
_Static_assert(sizeof(FPUCaseFileHeader) == 24, "FPUCaseFileHeader must be 24 bytes");
_Static_assert(sizeof(FPUResultFileHeader) == 16, "FPUResultFileHeader must be 16 bytes");

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Pure-assembly bytecode sequence execution kernel (fpu_hw_ops.S).
 *   tc         : sequence descriptor
 *   res        : output result record
 *   arena_base : 4-page aligned arena (Page0 RW | Page1 RW | Page2 Guard | Page3 RO)
 *   fault_out  : populated by signal/VEH handler if a guarded step faults
 */
void fpu_hw_exec_seq(const FPUSeqCase *tc, FPUSeqResult *res,
                     uint8_t *arena_base, FPUActiveFault *fault_out);

void fpu_hw_get_trap_addrs(FPUTrapAddrs *out);

#ifdef __cplusplus
}
#endif

#endif /* Y2KBOX_FPU_SEQ_VERIFY_H */
