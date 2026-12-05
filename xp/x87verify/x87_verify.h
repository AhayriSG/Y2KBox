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
#define X87_CASE_EMPTY_ST0       (1u << 3) /* Leave ST0 empty (e.g. FXAM on empty slot) */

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

    /* Loads, stores, integer & BCD conversions, constants (44..60) */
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

    /* Comparisons, classification, stack operations (62..71) */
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

    OP_COUNT = 77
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
    uint32_t case_id;   /* offset 0  */
    uint16_t op_id;     /* offset 4  */
    uint16_t cw_before; /* offset 6  */
    uint16_t cw_after;  /* offset 8  */
    uint16_t sw_after;  /* offset 10 */
    uint16_t tw_after;  /* offset 12 */
    uint16_t eflags;    /* offset 14 */
    uint8_t  st0[10];   /* offset 16 */
    uint8_t  st1[10];   /* offset 26 */
    uint8_t  mem_out[10]; /* offset 36 */
    uint16_t sw_mid1;   /* offset 46 */
    uint16_t sw_mid2;   /* offset 48 */
    uint8_t  top_before;/* offset 50 */
    uint8_t  top_after; /* offset 51 */
    uint8_t  faulted;   /* offset 52 */
    uint8_t  pad[11];   /* offset 53..63 */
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

#ifdef __cplusplus
}
#endif

#endif /* Y2KBOX_X87_VERIFY_H */
