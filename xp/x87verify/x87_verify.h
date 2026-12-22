/*
 * Y2KBox two-stage x87/FPU hardware verification and differential test ABI.
 *
 * Shared between:
 *   - Stage 1 native physical hardware runner (x87_hw_ops.S + x87_verify.c)
 *   - Stage 1 & Stage 2 QEMU guest runner (x87_guest.asm)
 *   - Hardware reference corpus serialization and comparison tools
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef Y2KBOX_X87_VERIFY_H
#define Y2KBOX_X87_VERIFY_H

#include <stdint.h>
#include <stddef.h>

#define X87V_MAGIC_START "X87RES01"
#define X87V_MAGIC_END   "X87END01"
#define X87V_CASE_MAGIC  "X87CAS01"
#define X87V_MAGIC_CPU   "X87CPU01"

/* Case flags */
#define X87_CASE_DIRECTED        (1u << 0)
#define X87_CASE_RANDOM          (1u << 1)
#define X87_CASE_UNMASKED_NOFSTP (1u << 2) /* Do not execute waiting FSTP before FNSTENV */
#define X87_CASE_EMPTY_ST0       (1u << 3) /* Leave x87 stack empty before executing op */
#define X87_CASE_NONEMPTY_STACK  (1u << 4) /* Preload ST0/ST1 even for default-empty load ops */
#define X87_CASE_WARM_HX87_JIT   (1u << 5) /* Arm QEMU lazy host-x87 state (1+1=2, exact, 0 flags) before op */

/* Operation IDs — MUST stay synchronized with x87_hw_ops.S and x87_guest.asm */
typedef enum X87OpId {
    /* Core register-register arithmetic (0..15) */
    OP_FADD_ST0_ST1 = 0,
    OP_FADD_ST1_ST0 = 1,
    OP_FADDP_ST1_ST0 = 2,
    OP_FSUB_ST0_ST1 = 3,
    OP_FSUB_ST1_ST0 = 4,
    OP_FSUBR_ST0_ST1 = 5,
    OP_FSUBR_ST1_ST0 = 6,
    OP_FSUBP_ST1_ST0 = 7,
    OP_FMUL_ST0_ST1 = 8,
    OP_FMUL_ST1_ST0 = 9,
    OP_FMULP_ST1_ST0 = 10,
    OP_FDIV_ST0_ST1 = 11,
    OP_FDIV_ST1_ST0 = 12,
    OP_FDIVR_ST0_ST1 = 13,
    OP_FDIVR_ST1_ST0 = 14,
    OP_FDIVP_ST1_ST0 = 15,

    /* Memory arithmetic m64 / m32 (16..27) */
    OP_FADD_M64 = 16,
    OP_FSUB_M64 = 17,
    OP_FSUBR_M64 = 18,
    OP_FMUL_M64 = 19,
    OP_FDIV_M64 = 20,
    OP_FDIVR_M64 = 21,
    OP_FADD_M32 = 22,
    OP_FSUB_M32 = 23,
    OP_FSUBR_M32 = 24,
    OP_FMUL_M32 = 25,
    OP_FDIV_M32 = 26,
    OP_FDIVR_M32 = 27,

    /* Square root & unary (28..30) */
    OP_FSQRT = 28,
    OP_FCHS = 29,
    OP_FABS = 30,

    /* Rounding & remainder (31..33) */
    OP_FRNDINT = 31,
    OP_FPREM = 32,
    OP_FPREM1 = 33,

    /* Transcendentals & scaling (34..43) */
    OP_FSIN = 34,
    OP_FCOS = 35,
    OP_FSINCOS = 36,
    OP_FPTAN = 37,
    OP_FPATAN = 38,
    OP_F2XM1 = 39,
    OP_FYL2X = 40,
    OP_FYL2XP1 = 41,
    OP_FSCALE = 42,
    OP_FXTRACT = 43,

    /* Loads, stores, integer & BCD conversions, constants (44..61) */
    OP_FLD_M64 = 44,
    OP_FLD_M32 = 45,
    OP_FLD_M80 = 46,
    OP_FLD_ST1 = 47,
    OP_FST_M64 = 48,
    OP_FST_M32 = 49,
    OP_FSTP_M80 = 50,
    OP_FST_ST1 = 51,
    OP_FILD_M16 = 52,
    OP_FILD_M32 = 53,
    OP_FILD_M64 = 54,
    OP_FIADD_M32 = 55,
    OP_FISTP_M16 = 56,
    OP_FISTP_M32 = 57,
    OP_FISTP_M64 = 58,
    OP_FBLD = 59,
    OP_FBSTP = 60,
    OP_FLD_CONST = 61, /* extra: 0=1, 1=0, 2=pi, 3=l2t, 4=l2e, 5=lg2, 6=ln2 */

    /* Comparisons, classification, stack operations (62..72) */
    OP_FXAM = 62,
    OP_FCOM_ST1 = 63,
    OP_FUCOM_ST1 = 64,
    OP_FCOM_M64 = 65,
    OP_FCOM_M32 = 66,
    OP_FTST = 67,
    OP_FCOMI_ST1 = 68,
    OP_FUCOMI_ST1 = 69,
    OP_FXCH_ST1 = 70,
    OP_STACK_WRAP = 71,
    OP_STACK_OVERFLOW = 72,

    /* Sequences: lazy SW, CW transitions, exact-load+PC-arith, repeated chain (73..76) */
    OP_SEQ_LAZY_SW = 73,
    OP_SEQ_CW_TRANSITION = 74,
    OP_SEQ_FLD_PC_ARITH = 75,
    OP_SEQ_REPEAT_CHAIN = 76,

    /* Extended arithmetic pop variants (77..78) */
    OP_FSUBRP_ST1_ST0 = 77,
    OP_FDIVRP_ST1_ST0 = 78,

    /* Extended data movement, store-pop, stack-relative & stack control (79..88) */
    OP_FSTP_M64 = 79,
    OP_FSTP_M32 = 80,
    OP_FSTP_ST1 = 81,
    OP_FLD_ST2 = 82,
    OP_FST_ST2 = 83,
    OP_FXCH_ST2 = 84,
    OP_FFREE_ST0 = 85,
    OP_FINCSTP = 86,
    OP_FDECSTP = 87,
    OP_STACK_UNDERFLOW = 88, /* extra: 0=fadd, 1=fst m64, 2=fstp m80, 3=fcom st1 */

    /* Extended comparison & pop-comparison variants (89..96) */
    OP_FCOMP_ST1 = 89,
    OP_FCOMPP = 90,
    OP_FCOMP_M64 = 91,
    OP_FCOMP_M32 = 92,
    OP_FUCOMP_ST1 = 93,
    OP_FUCOMPP = 94,
    OP_FCOMIP_ST1 = 95,
    OP_FUCOMIP_ST1 = 96,

    /* Non-popping integer stores (97..98) */
    OP_FIST_M16 = 97,
    OP_FIST_M32 = 98,

    /* Raw 80-bit load/store round-trip vs PC-affected arithmetic (99..100) */
    OP_FLD_FSTP_M80_RT = 99,
    OP_FLD_M80_ARITH = 100,

    /* Exception lifecycle, sticky flags, FNCLEX, environment save/restore, FINIT/FWAIT (101..109) */
    OP_SEQ_STICKY_FNCLEX = 101,
    OP_SEQ_FNSTENV_FLDENV = 102,
    OP_SEQ_FNSAVE_FRSTOR = 103,
    OP_SEQ_STACK_FNSAVE_FRSTOR = 104,
    OP_SEQ_FNINIT_RESET = 105,
    OP_SEQ_FINIT_CLEAN = 106,
    OP_SEQ_FWAIT_NO_PENDING = 107,
    OP_SEQ_FWAIT_PENDING_TRAP = 108, /* extra: 0=fdiv, 1=fmul, 2=fadd, 3=fsqrt */
    OP_SEQ_FINIT_PENDING_TRAP = 109, /* extra: 0=fdiv, 1=fmul, 2=fadd, 3=fsqrt */

    OP_LEGACY_BASE_COUNT = 110,

    /* Conditional moves (all 8 IA-32 FCMOVcc variants) (110) */
    OP_FCMOVCC_ST0_ST1 = 110, /* extra[2:0]=cond(0..7), extra[5:3]=CF/PF/ZF, extra[6]=empty ST1 */

    /* Complete integer-memory arithmetic (m16 & m32) (111..121) */
    OP_FIADD_M16  = 111,
    OP_FISUB_M32  = 112,
    OP_FISUB_M16  = 113,
    OP_FISUBR_M32 = 114,
    OP_FISUBR_M16 = 115,
    OP_FIMUL_M32  = 116,
    OP_FIMUL_M16  = 117,
    OP_FIDIV_M32  = 118,
    OP_FIDIV_M16  = 119,
    OP_FIDIVR_M32 = 120,
    OP_FIDIVR_M16 = 121,

    /* Complete integer-memory comparisons (m16 & m32) (122..125) */
    OP_FICOM_M32  = 122,
    OP_FICOM_M16  = 123,
    OP_FICOMP_M32 = 124,
    OP_FICOMP_M16 = 125,

    /* Self-aliasing ST(0) & live FCOMI/FCMOV + FNSTSW/SAHF pipelines (126..128) */
    OP_SELF_ALIAS_ST0 = 126, /* extra[2:0]: 0=fadd,1=fsub,2=fmul,3=fdiv,4=fld,5=fxch,6=fst,7=fsubr */
    OP_SEQ_FCOMI_FCMOV = 127, /* extra[2:0]=cond, extra[3]=fucomi, extra[4]=direct back-to-back */
    OP_SEQ_FNSTSW_SAHF = 128, /* extra[1:0]=0:fcom,1:fucom,2:ftst,3:fxam; extra[2]=pre-fadd */

    /* Extended trig quadrant/boundary, FLDCW toggle, FPREM loop & wide-conv chains (129..132) */
    OP_TRIG_QUADRANT_STRESS    = 129, /* extra[1:0]: 0=fsin, 1=fcos, 2=fsincos, 3=fptan */
    OP_SEQ_FLDCW_TOGGLE_CHAIN  = 130, /* extra[1:0]: JOTR-style FLDCW + FISTP/FSTS/FADD/FMUL toggle chains */
    OP_SEQ_FPREM_REDUCTION_CHAIN = 131, /* extra[0]: 0=fprem loop, 1=fprem1 loop (up to 4 iterations) */
    OP_SEQ_WIDE_CONV_CHAIN     = 132, /* extra[1:0]: 0=fild64+fistp64, 1=fbld+fbstp, 2=fscale+fistp64, 3=fxtract+fscale */

    OP_COUNT = 133
} X87OpId;

/* Comparison policy classes */
typedef enum X87CompareClass {
    CMP_CLASS_EXACT = 0,              /* Architecturally exact 80-bit + SW + CW + stack */
    CMP_CLASS_IMPL_DEPENDENT = 1,     /* Exact core result; documented impl-dependent bits */
    CMP_CLASS_TRANSCENDENTAL_ULP = 2, /* Architectural <1-2 ULP numerical accuracy + exact edges */
    CMP_CLASS_CPU_SPECIFIC = 3        /* CPU-specific reference expectations (e.g. P4 vs modern) */
} X87CompareClass;

typedef struct __attribute__((packed)) X87TestCase {
    uint32_t case_id;   /* offset 0  */
    uint16_t op_id;     /* offset 4  */
    uint16_t cw;        /* offset 6  */
    uint8_t  op_a[10];  /* offset 8  */
    uint16_t flags;     /* offset 18 */
    uint8_t  op_b[10];  /* offset 20 */
    uint16_t cw2;       /* offset 30 */
    uint64_t mem64;     /* offset 32 */
    uint32_t mem32;     /* offset 40 */
    uint16_t mem16;     /* offset 44 */
    uint16_t extra;     /* offset 46 */
    uint8_t  bcd[10];   /* offset 48 */
    uint8_t  pad[6];    /* offset 58..63 */
} X87TestCase;

typedef struct __attribute__((packed)) X87TestResult {
    uint32_t case_id;    /* offset 0  */
    uint16_t op_id;      /* offset 4  */
    uint16_t cw_before;  /* offset 6  */
    uint16_t cw_after;   /* offset 8  */
    uint16_t sw_after;   /* offset 10 */
    uint16_t tw_after;   /* offset 12 */
    uint16_t eflags;     /* offset 14 */
    uint8_t  st0[10];    /* offset 16 */
    uint8_t  st1[10];    /* offset 26 */
    uint8_t  mem_out[10];/* offset 36 */
    uint16_t sw_mid1;    /* offset 46 */
    uint16_t sw_mid2;    /* offset 48 */
    uint8_t  top_before; /* offset 50 */
    uint8_t  top_after;  /* offset 51 */
    uint8_t  faulted;    /* offset 52 */
    uint8_t  pad0;       /* offset 53 */
    uint16_t cw_mid1;    /* offset 54: intermediate CW (e.g. post-FNSTENV / post-FNSAVE) */
    uint16_t tw_mid1;    /* offset 56: intermediate TW (e.g. post-FNSAVE) */
    uint8_t  pad[6];     /* offset 58..63 */
} X87TestResult;

typedef struct __attribute__((packed)) X87CaseFileHeader {
    char     magic[8];  /* "X87CAS01" */
    uint32_t count;
    uint32_t reserved;
    uint64_t seed;
} X87CaseFileHeader;

typedef struct __attribute__((packed)) X87ResultFileHeader {
    char     magic[8];  /* "X87RES01" */
    uint32_t count;
    uint32_t reserved;
} X87ResultFileHeader;

_Static_assert(sizeof(X87TestCase) == 64, "X87TestCase must be 64 bytes");
_Static_assert(sizeof(X87TestResult) == 64, "X87TestResult must be 64 bytes");
_Static_assert(sizeof(X87CaseFileHeader) == 24, "X87CaseFileHeader must be 24 bytes");
_Static_assert(sizeof(X87ResultFileHeader) == 16, "X87ResultFileHeader must be 16 bytes");

typedef struct X87CpuInfo {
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
    int32_t  has_fpu;
    int32_t  has_sse2;
    int32_t  hypervisor;
    int32_t  is_northwood;
} X87CpuInfo;

_Static_assert(sizeof(X87CpuInfo) == 256, "X87CpuInfo must be 256 bytes");

#ifdef __cplusplus
extern "C" {
#endif

/* Pure assembly hardware x87 execution kernel (x87_hw_ops.S) */
void x87_hw_exec_case(const X87TestCase *tc, X87TestResult *res);

/* Returns guarded FWAIT instruction range and recovery address for safe #MF handling */
void x87_hw_get_trap_addrs(uintptr_t *fwait_begin, uintptr_t *fwait_end,
                           uintptr_t *trap_recover);

#ifdef __cplusplus
}
#endif

#endif /* Y2KBOX_X87_VERIFY_H */
