/*
 * Pure x86 hardware x87 execution kernel for Y2KBox Stage 1 verification.
 *
 * Uses explicit Intel-syntax x87 instructions so the C compiler can NEVER
 * substitute SSE/SSE2 floating-point operations.
 *
 * Supported targets and ABIs:
 *   - x86-64 System V AMD64 (Linux)
 *   - x86-64 Microsoft x64  (Windows / MinGW-w64)
 *   - IA-32 32-bit cdecl    (Linux ELF32 & Windows PE32 — compatible with
 *                            physical Intel Pentium 4 Northwood, Family 15 Model 2)
 *
 * Prototypes:
 *   void x87_hw_exec_case(const X87TestCase *tc, X87TestResult *res);
 *   void x87_hw_get_trap_addrs(uintptr_t *fwait_begin, uintptr_t *fwait_end,
 *                              uintptr_t *trap_recover);
 *
 * Stack buffer layout (16-byte aligned, identical across x86-64 and IA-32):
 *   [SP_REG + 0  .. 27]  : 28-byte 32-bit protected-mode FNSTENV / FLDENV buffer
 *   [SP_REG + 32 .. 139] : 108-byte 32-bit protected-mode FNSAVE / FRSTOR buffer
 *   [SP_REG + 144.. 145] : saved caller host x87 control word
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#if !defined(__x86_64__) && !defined(__i386__)
#error "x87_hw_ops.S requires an x86-64 or 32-bit IA-32 target"
#endif

.intel_syntax noprefix
.text

#if defined(__x86_64__)
#  define TC_REG        r12
#  define RES_REG       r13
#  define SP_REG        rsp
#  define PUSHF_OP      pushfq
#  define POPF_OP       popfq
#  define PUSH_AX       push rax
#  define POP_AX        pop rax
#  define X87_SYM       x87_hw_exec_case
#  define X87_TRAP_SYM  x87_hw_get_trap_addrs
#elif defined(__i386__)
#  define TC_REG        esi
#  define RES_REG       edi
#  define SP_REG        esp
#  define PUSHF_OP      pushfd
#  define POPF_OP       popfd
#  define PUSH_AX       push eax
#  define POP_AX        pop eax
#  if defined(_WIN32) || defined(__CYGWIN__)
#    define X87_SYM      _x87_hw_exec_case
#    define X87_TRAP_SYM _x87_hw_get_trap_addrs
#  else
#    define X87_SYM      x87_hw_exec_case
#    define X87_TRAP_SYM x87_hw_get_trap_addrs
#  endif
#endif

.globl X87_SYM
#if !defined(_WIN32) && !defined(__CYGWIN__)
.type X87_SYM, @function
#endif
X87_SYM:

#if defined(__x86_64__)
    /* Callee-saved registers (SysV AMD64 & Win64) + 16-byte stack alignment */
    push rbx
    push rbp
    push rdi
    push rsi
    push r12
    push r13
    sub rsp, 168               /* 16B-aligned: [0..27]=env, [32..139]=save, [144]=host cw */

#  if defined(_WIN32) || defined(__CYGWIN__)
    mov r12, rcx               /* tc */
    mov r13, rdx               /* res */
#  else
    mov r12, rdi               /* tc */
    mov r13, rsi               /* res */
#  endif

    /* Zero 64-byte X87TestResult */
    xor eax, eax
    mov [r13 + 0], rax
    mov [r13 + 8], rax
    mov [r13 + 16], rax
    mov [r13 + 24], rax
    mov [r13 + 32], rax
    mov [r13 + 40], rax
    mov [r13 + 48], rax
    mov [r13 + 56], rax

#elif defined(__i386__)
    /*
     * 32-bit IA-32 cdecl prologue (Linux SysV i386 & Windows PE32 i686):
     *   [ebp + 8]  = const X87TestCase *tc
     *   [ebp + 12] = X87TestResult *res
     * Preserves all callee-saved registers (ebp, ebx, esi, edi) and enforces
     * 16-byte stack alignment for the 28-byte FNSTENV and 108-byte FNSAVE areas.
     * Strictly uses IA-32 instructions supported by Intel Pentium 4 Northwood.
     */
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    and esp, -16
    sub esp, 160               /* 16B-aligned: [0..27]=env, [32..139]=save, [144]=host cw */

    mov esi, dword ptr [ebp + 8]   /* tc */
    mov edi, dword ptr [ebp + 12]  /* res */

    /* Zero 64-byte X87TestResult */
    xor eax, eax
    mov dword ptr [edi + 0], eax
    mov dword ptr [edi + 4], eax
    mov dword ptr [edi + 8], eax
    mov dword ptr [edi + 12], eax
    mov dword ptr [edi + 16], eax
    mov dword ptr [edi + 20], eax
    mov dword ptr [edi + 24], eax
    mov dword ptr [edi + 28], eax
    mov dword ptr [edi + 32], eax
    mov dword ptr [edi + 36], eax
    mov dword ptr [edi + 40], eax
    mov dword ptr [edi + 44], eax
    mov dword ptr [edi + 48], eax
    mov dword ptr [edi + 52], eax
    mov dword ptr [edi + 56], eax
    mov dword ptr [edi + 60], eax
#endif

    /* Copy case_id and op_id */
    mov eax, dword ptr [TC_REG + 0]
    mov dword ptr [RES_REG + 0], eax
    movzx eax, word ptr [TC_REG + 4]
    mov word ptr [RES_REG + 4], ax

    /* Save caller's host x87 CW */
    fnstcw word ptr [SP_REG + 144]

    /* Clean x87 initialization and load requested CW */
    fninit
    /*
     * fld tbyte never raises exceptions (even for SNaN/denormal/unnormal),
     * and we want cw_before to capture the exact requested CW.
     */
    fldcw word ptr [TC_REG + 6]
    fnstcw word ptr [RES_REG + 6]  /* cw_before */

    /* Bounds check op_id (< 133) */
    movzx eax, word ptr [TC_REG + 4]
    cmp eax, 133
    jae .L_invalid_op

    /* Explicit empty-stack flag (X87_CASE_EMPTY_ST0 = 1 << 3) */
    test word ptr [TC_REG + 18], 8
    jnz .L_empty_setup

    /* Explicit non-empty-stack flag (X87_CASE_NONEMPTY_STACK = 1 << 4) */
    test word ptr [TC_REG + 18], 16
    jnz .L_std_setup

    /* Ops that start from an empty stack */
    cmp eax, 44
    je .L_empty_setup
    cmp eax, 45
    je .L_empty_setup
    cmp eax, 46
    je .L_empty_setup
    cmp eax, 52
    je .L_empty_setup
    cmp eax, 53
    je .L_empty_setup
    cmp eax, 54
    je .L_empty_setup
    cmp eax, 59
    je .L_empty_setup
    cmp eax, 61
    je .L_empty_setup
    cmp eax, 71
    je .L_empty_setup
    cmp eax, 72
    je .L_empty_setup
    cmp eax, 75
    je .L_empty_setup
    cmp eax, 82
    je .L_empty_setup
    cmp eax, 83
    je .L_empty_setup
    cmp eax, 84
    je .L_empty_setup
    cmp eax, 88
    je .L_empty_setup
    cmp eax, 99
    je .L_empty_setup
    cmp eax, 100
    je .L_empty_setup
    cmp eax, 104
    je .L_empty_setup

.L_std_setup:
    /* Standard 2-operand stack setup: ST1 = op_b, ST0 = op_a */
    fld tbyte ptr [TC_REG + 20]
    fld tbyte ptr [TC_REG + 8]

.L_empty_setup:
    /* Capture top_before from SW */
    fnstsw ax
    shr ax, 11
    and al, 7
    mov byte ptr [RES_REG + 50], al

    /* PIC-safe jump-table dispatch */
    movzx eax, word ptr [TC_REG + 4]
#if defined(__x86_64__)
    lea rbx, [rip + .L_jt]
    movsxd rdx, dword ptr [rbx + rax*4]
    add rbx, rdx
    jmp rbx
#elif defined(__i386__)
    call .L_get_pc
.L_get_pc:
    pop ebx
    add ebx, (.L_jt - .L_get_pc)
    mov edx, dword ptr [ebx + eax*4]
    add ebx, edx
    jmp ebx
#endif

/* Core register-register arithmetic (0..15) */
.L_op_0:  fadd st(0), st(1);   jmp .L_finish
.L_op_1:  fadd st(1), st(0);   jmp .L_finish
.L_op_2:  faddp st(1), st(0);  jmp .L_finish
.L_op_3:  fsub st(0), st(1);   jmp .L_finish
.L_op_4:  fsub st(1), st(0);   jmp .L_finish
.L_op_5:  fsubr st(0), st(1);  jmp .L_finish
.L_op_6:  fsubr st(1), st(0);  jmp .L_finish
.L_op_7:  fsubp st(1), st(0);  jmp .L_finish
.L_op_8:  fmul st(0), st(1);   jmp .L_finish
.L_op_9:  fmul st(1), st(0);   jmp .L_finish
.L_op_10: fmulp st(1), st(0);  jmp .L_finish
.L_op_11: fdiv st(0), st(1);   jmp .L_finish
.L_op_12: fdiv st(1), st(0);   jmp .L_finish
.L_op_13: fdivr st(0), st(1);  jmp .L_finish
.L_op_14: fdivr st(1), st(0);  jmp .L_finish
.L_op_15: fdivp st(1), st(0);  jmp .L_finish

/* Memory arithmetic m64 / m32 (16..27) */
.L_op_16: fadd qword ptr [TC_REG + 32];  jmp .L_finish
.L_op_17: fsub qword ptr [TC_REG + 32];  jmp .L_finish
.L_op_18: fsubr qword ptr [TC_REG + 32]; jmp .L_finish
.L_op_19: fmul qword ptr [TC_REG + 32];  jmp .L_finish
.L_op_20: fdiv qword ptr [TC_REG + 32];  jmp .L_finish
.L_op_21: fdivr qword ptr [TC_REG + 32]; jmp .L_finish
.L_op_22: fadd dword ptr [TC_REG + 40];  jmp .L_finish
.L_op_23: fsub dword ptr [TC_REG + 40];  jmp .L_finish
.L_op_24: fsubr dword ptr [TC_REG + 40]; jmp .L_finish
.L_op_25: fmul dword ptr [TC_REG + 40];  jmp .L_finish
.L_op_26: fdiv dword ptr [TC_REG + 40];  jmp .L_finish
.L_op_27: fdivr dword ptr [TC_REG + 40]; jmp .L_finish

/* Sqrt & unary (28..30) */
.L_op_28: fsqrt;   jmp .L_finish
.L_op_29: fchs;    jmp .L_finish
.L_op_30: fabs;    jmp .L_finish

/* Rounding & remainder (31..33) */
.L_op_31: frndint; jmp .L_finish
.L_op_32: fprem;   jmp .L_finish
.L_op_33: fprem1;  jmp .L_finish

/* Transcendentals & scaling (34..43) */
.L_op_34: fsin;    jmp .L_finish
.L_op_35: fcos;    jmp .L_finish
.L_op_36: fsincos; jmp .L_finish
.L_op_37: fptan;   jmp .L_finish
.L_op_38: fpatan;  jmp .L_finish
.L_op_39: f2xm1;   jmp .L_finish
.L_op_40: fyl2x;   jmp .L_finish
.L_op_41: fyl2xp1; jmp .L_finish
.L_op_42: fscale;  jmp .L_finish
.L_op_43: fxtract; jmp .L_finish

/* Loads, stores, integer & BCD conversions, constants (44..61) */
.L_op_44: fld qword ptr [TC_REG + 32];   jmp .L_finish
.L_op_45: fld dword ptr [TC_REG + 40];   jmp .L_finish
.L_op_46: fld tbyte ptr [TC_REG + 8];    jmp .L_finish
.L_op_47: fld st(1);                     jmp .L_finish
.L_op_48: fst qword ptr [RES_REG + 36];  jmp .L_finish
.L_op_49: fst dword ptr [RES_REG + 36];  jmp .L_finish
.L_op_50: fstp tbyte ptr [RES_REG + 36]; jmp .L_finish
.L_op_51: fst st(1);                     jmp .L_finish
.L_op_52: fild word ptr [TC_REG + 44];   jmp .L_finish
.L_op_53: fild dword ptr [TC_REG + 40];  jmp .L_finish
.L_op_54: fild qword ptr [TC_REG + 32];  jmp .L_finish
.L_op_55: fiadd dword ptr [TC_REG + 40]; jmp .L_finish
.L_op_56: fistp word ptr [RES_REG + 36]; jmp .L_finish
.L_op_57: fistp dword ptr [RES_REG + 36]; jmp .L_finish
.L_op_58: fistp qword ptr [RES_REG + 36]; jmp .L_finish
.L_op_59: fbld tbyte ptr [TC_REG + 48];  jmp .L_finish
.L_op_60: fbstp tbyte ptr [RES_REG + 36]; jmp .L_finish

.L_op_61:
    movzx eax, word ptr [TC_REG + 46]
    cmp eax, 0
    je .L_c0
    cmp eax, 1
    je .L_c1
    cmp eax, 2
    je .L_c2
    cmp eax, 3
    je .L_c3
    cmp eax, 4
    je .L_c4
    cmp eax, 5
    je .L_c5
    fldln2
    jmp .L_finish
.L_c0: fld1;   jmp .L_finish
.L_c1: fldz;   jmp .L_finish
.L_c2: fldpi;  jmp .L_finish
.L_c3: fldl2t; jmp .L_finish
.L_c4: fldl2e; jmp .L_finish
.L_c5: fldlg2; jmp .L_finish

/* Comparisons, classification, stack ops (62..72) */
.L_op_62: fxam; jmp .L_finish
.L_op_63: fcom st(1); jmp .L_finish
.L_op_64: fucom st(1); jmp .L_finish
.L_op_65: fcom qword ptr [TC_REG + 32]; jmp .L_finish
.L_op_66: fcom dword ptr [TC_REG + 40]; jmp .L_finish
.L_op_67: ftst; jmp .L_finish
.L_op_68:
    fcomi st(0), st(1)
    PUSHF_OP
    POP_AX
    and eax, 0x45
    mov word ptr [RES_REG + 14], ax
    jmp .L_finish
.L_op_69:
    fucomi st(0), st(1)
    PUSHF_OP
    POP_AX
    and eax, 0x45
    mov word ptr [RES_REG + 14], ax
    jmp .L_finish
.L_op_70: fxch st(1); jmp .L_finish

.L_op_71:
    /* OP_STACK_WRAP: push 4 values, fxch, fincstp, fdecstp, ffree st(3), faddp */
    fld tbyte ptr [TC_REG + 20]
    fld tbyte ptr [TC_REG + 8]
    fld1
    fldpi
    fxch st(2)
    fincstp
    fdecstp
    ffree st(3)
    faddp st(1), st(0)
    jmp .L_finish

.L_op_72:
    /* OP_STACK_OVERFLOW: push 9 values to trigger SF + IE + C1=1 */
    fld1
    fld1
    fld1
    fld1
    fld1
    fld1
    fld1
    fld1
    fld tbyte ptr [TC_REG + 8]
    jmp .L_finish

/* Sequences (73..76) */
.L_op_73:
    fmul st(0), st(1)
    fnstsw word ptr [RES_REG + 46]
    fadd qword ptr [TC_REG + 32]
    fnstsw word ptr [RES_REG + 48]
    fnclex
    fsub dword ptr [TC_REG + 40]
    jmp .L_finish

.L_op_74:
    fadd qword ptr [TC_REG + 32]
    fnstsw word ptr [RES_REG + 46]
    fldcw word ptr [TC_REG + 30]
    fmul dword ptr [TC_REG + 40]
    fnstsw word ptr [RES_REG + 48]
    jmp .L_finish

.L_op_75:
    fld qword ptr [TC_REG + 32]
    fnstsw word ptr [RES_REG + 46]
    fld st(0)
    fstp tbyte ptr [RES_REG + 36]
    fadd dword ptr [TC_REG + 40]
    fnstsw word ptr [RES_REG + 48]
    jmp .L_finish

.L_op_76:
    fmul st(0), st(1)
    fadd qword ptr [TC_REG + 32]
    fnstsw word ptr [RES_REG + 46]
    fsub dword ptr [TC_REG + 40]
    fabs
    fsqrt
    fnstsw word ptr [RES_REG + 48]
    fdiv st(0), st(1)
    jmp .L_finish

/* Extended arithmetic pop variants (77..78) */
.L_op_77: fsubrp st(1), st(0); jmp .L_finish
.L_op_78: fdivrp st(1), st(0); jmp .L_finish

/* Extended data movement, store-pop, stack-relative & stack control (79..88) */
.L_op_79: fstp qword ptr [RES_REG + 36]; jmp .L_finish
.L_op_80: fstp dword ptr [RES_REG + 36]; jmp .L_finish
.L_op_81: fstp st(1);                    jmp .L_finish

.L_op_82:
    /* OP_FLD_ST2: starts empty; push op_b, op_a, 1.0 -> fld st(2) copies op_b to ST0 */
    fld tbyte ptr [TC_REG + 20]
    fld tbyte ptr [TC_REG + 8]
    fld1
    fld st(2)
    jmp .L_finish

.L_op_83:
    /* OP_FST_ST2: starts empty; push 1.0, op_b, op_a -> fst st(2) -> fxch st(2) exposes ST2 */
    fld1
    fld tbyte ptr [TC_REG + 20]
    fld tbyte ptr [TC_REG + 8]
    fst st(2)
    fxch st(2)
    jmp .L_finish

.L_op_84:
    /* OP_FXCH_ST2: starts empty; push op_b, 1.0, op_a -> fxch st(2) swaps ST0 and ST2 */
    fld tbyte ptr [TC_REG + 20]
    fld1
    fld tbyte ptr [TC_REG + 8]
    fxch st(2)
    jmp .L_finish

.L_op_85: ffree st(0); jmp .L_finish
.L_op_86: fincstp;     jmp .L_finish
.L_op_87: fdecstp;     jmp .L_finish

.L_op_88:
    /* OP_STACK_UNDERFLOW: starts empty; extra selects underflowing instruction */
    movzx eax, word ptr [TC_REG + 46]
    cmp eax, 0
    je .L_uf0
    cmp eax, 1
    je .L_uf1
    cmp eax, 2
    je .L_uf2
    fcom st(1)
    jmp .L_finish
.L_uf0: fadd st(0), st(1);              jmp .L_finish
.L_uf1: fst qword ptr [RES_REG + 36];   jmp .L_finish
.L_uf2: fstp tbyte ptr [RES_REG + 36];  jmp .L_finish

/* Extended comparison & pop-comparison variants (89..96) */
.L_op_89: fcomp st(1);                  jmp .L_finish
.L_op_90: fcompp;                       jmp .L_finish
.L_op_91: fcomp qword ptr [TC_REG + 32]; jmp .L_finish
.L_op_92: fcomp dword ptr [TC_REG + 40]; jmp .L_finish
.L_op_93: fucomp st(1);                 jmp .L_finish
.L_op_94: fucompp;                      jmp .L_finish
.L_op_95:
    fcomip st(0), st(1)
    PUSHF_OP
    POP_AX
    and eax, 0x45
    mov word ptr [RES_REG + 14], ax
    jmp .L_finish
.L_op_96:
    fucomip st(0), st(1)
    PUSHF_OP
    POP_AX
    and eax, 0x45
    mov word ptr [RES_REG + 14], ax
    jmp .L_finish

/* Non-popping integer stores (97..98) */
.L_op_97: fist word ptr [RES_REG + 36];  jmp .L_finish
.L_op_98: fist dword ptr [RES_REG + 36]; jmp .L_finish

/* Raw 80-bit load/store round-trip vs PC-affected arithmetic (99..100) */
.L_op_99:
    /* OP_FLD_FSTP_M80_RT: starts empty; raw 80-bit load + store round-trip */
    fld tbyte ptr [TC_REG + 8]
    fstp tbyte ptr [RES_REG + 36]
    jmp .L_finish

.L_op_100:
    /* OP_FLD_M80_ARITH: starts empty; load op_b, op_a raw then add (PC + exception test) */
    fld tbyte ptr [TC_REG + 20]
    fld tbyte ptr [TC_REG + 8]
    fadd st(0), st(1)
    jmp .L_finish

/* Exception lifecycle, environment save/restore, FINIT/FNINIT, FWAIT (101..109) */
.L_op_101:
    /* OP_SEQ_STICKY_FNCLEX: raise exception -> sticky survives exact op -> fnclex -> post-op */
    fdiv st(0), st(1)
    fnstsw word ptr [RES_REG + 46]
    fld1
    faddp st(1), st(0)
    fnstsw word ptr [RES_REG + 48]
    fnclex
    fadd qword ptr [TC_REG + 32]
    jmp .L_finish

.L_op_102:
    /* OP_SEQ_FNSTENV_FLDENV: create flags -> fnstenv (masks CW) -> mutate -> fldenv restore */
    fdiv st(0), st(1)
    fnstenv [SP_REG + 0]
    fnstcw word ptr [RES_REG + 54]   /* cw_mid1: post-FNSTENV CW (HW masks bits 0..5) */
    fnstsw word ptr [RES_REG + 46]   /* sw_mid1: post-FNSTENV SW */
    fnclex
    fldcw word ptr [TC_REG + 30]     /* mutate CW to cw2 */
    fnstsw word ptr [RES_REG + 48]   /* sw_mid2: cleared SW before FLDENV */
    fldenv [SP_REG + 0]              /* restore exact CW, SW, TW, TOP */
    jmp .L_finish

.L_op_103:
    /* OP_SEQ_FNSAVE_FRSTOR: arithmetic -> fnsave (108B + reset) -> mutate -> frstor restore */
    fadd st(0), st(1)
    fnsave [SP_REG + 32]
    fnstcw word ptr [RES_REG + 54]   /* cw_mid1: must be 0x037F after FNSAVE */
    fnstsw word ptr [RES_REG + 46]   /* sw_mid1: must be 0x0000 after FNSAVE */
    fnstenv [SP_REG + 0]
    movzx eax, word ptr [SP_REG + 8]
    mov word ptr [RES_REG + 56], ax  /* tw_mid1: must be 0xFFFF after FNSAVE */
    fldcw word ptr [TC_REG + 30]     /* mutate CW */
    fldpi
    fldl2e                           /* mutate stack & TOP */
    fnstsw word ptr [RES_REG + 48]   /* sw_mid2 */
    frstor [SP_REG + 32]             /* restore full CW, SW, TW, TOP, ST0..ST7 */
    jmp .L_finish

.L_op_104:
    /* OP_SEQ_STACK_FNSAVE_FRSTOR: starts empty; non-trivial TOP/TW -> fnsave -> mutate -> frstor */
    fld tbyte ptr [TC_REG + 20]
    fld tbyte ptr [TC_REG + 8]
    fld1
    fldpi
    fxch st(2)
    ffree st(3)
    fnsave [SP_REG + 32]
    fnstcw word ptr [RES_REG + 54]   /* cw_mid1 = 0x037F */
    fnstsw word ptr [RES_REG + 46]   /* sw_mid1 = 0x0000 */
    fnstenv [SP_REG + 0]
    movzx eax, word ptr [SP_REG + 8]
    mov word ptr [RES_REG + 56], ax  /* tw_mid1 = 0xFFFF */
    fldz
    fdecstp
    fdecstp
    fnstsw word ptr [RES_REG + 48]   /* sw_mid2 */
    frstor [SP_REG + 32]
    jmp .L_finish

.L_op_105:
    /* OP_SEQ_FNINIT_RESET: non-waiting FNINIT resets FPU even with pending unmasked exception */
    fdiv st(0), st(1)
    fnstsw word ptr [RES_REG + 46]   /* sw_mid1: pre-FNINIT exception flags / ES / B */
    fninit
    fnstsw word ptr [RES_REG + 48]   /* sw_mid2: 0x0000 after FNINIT */
    jmp .L_finish

.L_op_106:
    /* OP_SEQ_FINIT_CLEAN: masked exception -> waiting FINIT (fwait + fninit) succeeds cleanly */
    fdiv st(0), st(1)
    fnstsw word ptr [RES_REG + 46]
    jmp .L_fwait_then_fninit

.L_op_107:
    /* OP_SEQ_FWAIT_NO_PENDING: unmasked CW + exact op (ES=0) -> fwait must NOT fault */
    fadd st(0), st(1)
    fnstsw word ptr [RES_REG + 46]
    jmp .L_fwait_only

.L_op_108:
    /* OP_SEQ_FWAIT_PENDING_TRAP: unmasked CW + faulting op -> guarded fwait traps #MF */
    movzx eax, word ptr [TC_REG + 46]
    cmp eax, 0
    je .L_t8_0
    cmp eax, 1
    je .L_t8_1
    cmp eax, 2
    je .L_t8_2
    fsqrt
    jmp .L_t8_wait
.L_t8_0: fdiv st(0), st(1); jmp .L_t8_wait
.L_t8_1: fmul st(0), st(1); jmp .L_t8_wait
.L_t8_2: fadd st(0), st(1)
.L_t8_wait:
    fnstsw word ptr [RES_REG + 46]
    jmp .L_fwait_only

.L_op_109:
    /* OP_SEQ_FINIT_PENDING_TRAP: unmasked CW + faulting op -> guarded FINIT traps #MF before reset */
    movzx eax, word ptr [TC_REG + 46]
    cmp eax, 0
    je .L_t9_0
    cmp eax, 1
    je .L_t9_1
    cmp eax, 2
    je .L_t9_2
    fsqrt
    jmp .L_t9_wait
.L_t9_0: fdiv st(0), st(1); jmp .L_t9_wait
.L_t9_1: fmul st(0), st(1); jmp .L_t9_wait
.L_t9_2: fadd st(0), st(1)
.L_t9_wait:
    fnstsw word ptr [RES_REG + 46]
    jmp .L_fwait_then_fninit

/* Conditional moves (all 8 IA-32 FCMOVcc variants) (110) */
.L_op_110:
    /* Optional single-element stack (ST1 empty) when extra bit 6 is set */
    test word ptr [TC_REG + 46], 64
    jz .L_cmov_stack_ready
    fstp st(0)
.L_cmov_stack_ready:
    /* Build desired CF(0)/PF(2)/ZF(6) from extra[5:3] without touching IF/DF/TF */
    movzx ecx, word ptr [TC_REG + 46]
    shr ecx, 3
    xor edx, edx
    test ecx, 1
    jz .L_cmov_no_cf
    or edx, 0x01
.L_cmov_no_cf:
    test ecx, 2
    jz .L_cmov_no_pf
    or edx, 0x04
.L_cmov_no_pf:
    test ecx, 4
    jz .L_cmov_no_zf
    or edx, 0x40
.L_cmov_no_zf:
    mov word ptr [RES_REG + 14], dx
    PUSHF_OP
    POP_AX
    and eax, 0xFFFFFFBA
    or eax, edx
    PUSH_AX
    movzx ecx, word ptr [TC_REG + 46]
    and ecx, 7
    cmp ecx, 0
    je .L_cmov_0
    cmp ecx, 1
    je .L_cmov_1
    cmp ecx, 2
    je .L_cmov_2
    cmp ecx, 3
    je .L_cmov_3
    cmp ecx, 4
    je .L_cmov_4
    cmp ecx, 5
    je .L_cmov_5
    cmp ecx, 6
    je .L_cmov_6
    POPF_OP
    fcmovnu st(0), st(1)
    jmp .L_finish
.L_cmov_0: POPF_OP; fcmovb   st(0), st(1); jmp .L_finish
.L_cmov_1: POPF_OP; fcmove   st(0), st(1); jmp .L_finish
.L_cmov_2: POPF_OP; fcmovbe  st(0), st(1); jmp .L_finish
.L_cmov_3: POPF_OP; fcmovu   st(0), st(1); jmp .L_finish
.L_cmov_4: POPF_OP; fcmovnb  st(0), st(1); jmp .L_finish
.L_cmov_5: POPF_OP; fcmovne  st(0), st(1); jmp .L_finish
.L_cmov_6: POPF_OP; fcmovnbe st(0), st(1); jmp .L_finish

/* Complete integer-memory arithmetic (m16 & m32) (111..121) */
.L_op_111: fiadd  word ptr  [TC_REG + 44]; jmp .L_finish
.L_op_112: fisub  dword ptr [TC_REG + 40]; jmp .L_finish
.L_op_113: fisub  word ptr  [TC_REG + 44]; jmp .L_finish
.L_op_114: fisubr dword ptr [TC_REG + 40]; jmp .L_finish
.L_op_115: fisubr word ptr  [TC_REG + 44]; jmp .L_finish
.L_op_116: fimul  dword ptr [TC_REG + 40]; jmp .L_finish
.L_op_117: fimul  word ptr  [TC_REG + 44]; jmp .L_finish
.L_op_118: fidiv  dword ptr [TC_REG + 40]; jmp .L_finish
.L_op_119: fidiv  word ptr  [TC_REG + 44]; jmp .L_finish
.L_op_120: fidivr dword ptr [TC_REG + 40]; jmp .L_finish
.L_op_121: fidivr word ptr  [TC_REG + 44]; jmp .L_finish

/* Complete integer-memory comparisons (m16 & m32) (122..125) */
.L_op_122: ficom  dword ptr [TC_REG + 40]; jmp .L_finish
.L_op_123: ficom  word ptr  [TC_REG + 44]; jmp .L_finish
.L_op_124: ficomp dword ptr [TC_REG + 40]; jmp .L_finish
.L_op_125: ficomp word ptr  [TC_REG + 44]; jmp .L_finish

/* Self-aliasing ST(0) operations (126) */
.L_op_126:
    movzx eax, word ptr [TC_REG + 46]
    and eax, 7
    cmp eax, 0
    je .L_sa_0
    cmp eax, 1
    je .L_sa_1
    cmp eax, 2
    je .L_sa_2
    cmp eax, 3
    je .L_sa_3
    cmp eax, 4
    je .L_sa_4
    cmp eax, 5
    je .L_sa_5
    cmp eax, 6
    je .L_sa_6
    fsubr st(0), st(0)
    jmp .L_finish
.L_sa_0: fadd st(0), st(0); jmp .L_finish
.L_sa_1: fsub st(0), st(0); jmp .L_finish
.L_sa_2: fmul st(0), st(0); jmp .L_finish
.L_sa_3: fdiv st(0), st(0); jmp .L_finish
.L_sa_4: fld  st(0);        jmp .L_finish
.L_sa_5: fxch st(0);        jmp .L_finish
.L_sa_6: fst  st(0);        jmp .L_finish

/* Live FCOMI/FUCOMI -> FCMOVcc -> FADD m64 pipeline (127) */
.L_op_127:
    test word ptr [TC_REG + 46], 16
    jnz .L_s127_direct
    test word ptr [TC_REG + 46], 8
    jnz .L_s127_fucomi
    fcomi st(0), st(1)
    jmp .L_s127_cap
.L_s127_fucomi:
    fucomi st(0), st(1)
.L_s127_cap:
    fnstsw word ptr [RES_REG + 46]
    PUSHF_OP
    POP_AX
    mov edx, eax
    and edx, 0x45
    mov word ptr [RES_REG + 14], dx
    PUSH_AX
    movzx ecx, word ptr [TC_REG + 46]
    and ecx, 7
    cmp ecx, 0
    je .L_s127_0
    cmp ecx, 1
    je .L_s127_1
    cmp ecx, 2
    je .L_s127_2
    cmp ecx, 3
    je .L_s127_3
    cmp ecx, 4
    je .L_s127_4
    cmp ecx, 5
    je .L_s127_5
    cmp ecx, 6
    je .L_s127_6
    POPF_OP
    fcmovnu st(0), st(1)
    jmp .L_s127_after
.L_s127_0: POPF_OP; fcmovb   st(0), st(1); jmp .L_s127_after
.L_s127_1: POPF_OP; fcmove   st(0), st(1); jmp .L_s127_after
.L_s127_2: POPF_OP; fcmovbe  st(0), st(1); jmp .L_s127_after
.L_s127_3: POPF_OP; fcmovu   st(0), st(1); jmp .L_s127_after
.L_s127_4: POPF_OP; fcmovnb  st(0), st(1); jmp .L_s127_after
.L_s127_5: POPF_OP; fcmovne  st(0), st(1); jmp .L_s127_after
.L_s127_6: POPF_OP; fcmovnbe st(0), st(1); jmp .L_s127_after
.L_s127_direct:
    /* Back-to-back FCOMI/FUCOMI -> FCMOVcc with ZERO intervening instructions */
    test word ptr [TC_REG + 46], 1
    jnz .L_s127_direct_nb
    fcomi st(0), st(1)
    fcmovb st(0), st(1)
    jmp .L_s127_direct_cap
.L_s127_direct_nb:
    fucomi st(0), st(1)
    fcmovnb st(0), st(1)
.L_s127_direct_cap:
    PUSHF_OP
    POP_AX
    and eax, 0x45
    mov word ptr [RES_REG + 14], ax
    fnstsw word ptr [RES_REG + 46]
.L_s127_after:
    fnstsw word ptr [RES_REG + 48]
    fadd qword ptr [TC_REG + 32]
    jmp .L_finish

/* Classic Win32/D3D9 compare -> FNSTSW AX -> SAHF sequence (128) */
.L_op_128:
    test word ptr [TC_REG + 46], 4
    jz .L_s128_no_pre
    fadd st(0), st(1)
.L_s128_no_pre:
    movzx ecx, word ptr [TC_REG + 46]
    and ecx, 3
    cmp ecx, 0
    je .L_s128_fcom
    cmp ecx, 1
    je .L_s128_fucom
    cmp ecx, 2
    je .L_s128_ftst
    fxam
    jmp .L_s128_sw
.L_s128_fcom:
    fcom st(1)
    jmp .L_s128_sw
.L_s128_fucom:
    fucom st(1)
    jmp .L_s128_sw
.L_s128_ftst:
    ftst
.L_s128_sw:
    fnstsw ax
    mov word ptr [RES_REG + 46], ax
    sahf
    PUSHF_OP
    POP_AX
    and eax, 0x45
    mov word ptr [RES_REG + 14], ax
    fnstsw word ptr [RES_REG + 48]
    jmp .L_finish

/* Extended trig quadrant/boundary stress (129): extra[1:0] = 0:fsin, 1:fcos, 2:fsincos, 3:fptan */
.L_op_129:
    movzx ecx, word ptr [TC_REG + 46]
    and ecx, 3
    cmp ecx, 0
    je .L_s129_sin
    cmp ecx, 1
    je .L_s129_cos
    cmp ecx, 2
    je .L_s129_sincos
    fptan
    jmp .L_finish
.L_s129_sin:
    fsin
    jmp .L_finish
.L_s129_cos:
    fcos
    jmp .L_finish
.L_s129_sincos:
    fsincos
    jmp .L_finish

/* JOTR-style FLDCW toggle + FISTP/FST/FADD/FMUL chains (130) */
.L_op_130:
    movzx ecx, word ptr [TC_REG + 46]
    and ecx, 3
    cmp ecx, 0
    je .L_s130_m0
    cmp ecx, 1
    je .L_s130_m1
    cmp ecx, 2
    je .L_s130_m2
    fldcw word ptr [TC_REG + 30]
    fsub qword ptr [TC_REG + 32]
    fld st(0)
    fistp qword ptr [RES_REG + 36]
    fnstsw word ptr [RES_REG + 46]
    fldcw word ptr [TC_REG + 6]
    fmul dword ptr [TC_REG + 40]
    jmp .L_finish
.L_s130_m0:
    fldcw word ptr [TC_REG + 30]
    fadd qword ptr [TC_REG + 32]
    fld st(0)
    fistp dword ptr [RES_REG + 36]
    fnstsw word ptr [RES_REG + 46]
    fldcw word ptr [TC_REG + 6]
    fmul dword ptr [TC_REG + 40]
    jmp .L_finish
.L_s130_m1:
    fldcw word ptr [TC_REG + 30]
    fst dword ptr [RES_REG + 36]
    fnstsw word ptr [RES_REG + 46]
    fldcw word ptr [TC_REG + 6]
    fadd dword ptr [TC_REG + 40]
    fst qword ptr [RES_REG + 36]
    jmp .L_finish
.L_s130_m2:
    fmul st(0), st(1)
    fldcw word ptr [TC_REG + 30]
    fld st(0)
    fistp word ptr [RES_REG + 36]
    fnstsw word ptr [RES_REG + 46]
    fldcw word ptr [TC_REG + 6]
    fadd qword ptr [TC_REG + 32]
    jmp .L_finish

/* Multi-iteration FPREM / FPREM1 reduction chain (131): extra[0]=0:fprem, 1:fprem1 */
.L_op_131:
    movzx edx, word ptr [TC_REG + 46]
    and edx, 1
    mov ecx, 4
.L_s131_loop:
    test edx, edx
    jnz .L_s131_p1
    fprem
    jmp .L_s131_chk
.L_s131_p1:
    fprem1
.L_s131_chk:
    fnstsw ax
    cmp ecx, 4
    jne .L_s131_notfirst
    mov word ptr [RES_REG + 46], ax
.L_s131_notfirst:
    test ax, 0x0400
    jz .L_s131_done
    dec ecx
    jnz .L_s131_loop
.L_s131_done:
    fnstsw word ptr [RES_REG + 48]
    jmp .L_finish

/* Wide conversion & scaling chains (132): 0=fild64+fistp64, 1=fbld+fbstp, 2=fscale+fistp64, 3=fxtract+fscale */
.L_op_132:
    movzx ecx, word ptr [TC_REG + 46]
    and ecx, 3
    cmp ecx, 0
    je .L_s132_m0
    cmp ecx, 1
    je .L_s132_m1
    cmp ecx, 2
    je .L_s132_m2
    fxtract
    fxch st(1)
    fscale
    fstp tbyte ptr [RES_REG + 36]
    jmp .L_finish
.L_s132_m0:
    fild qword ptr [TC_REG + 32]
    fadd st(0), st(1)
    fld st(0)
    fistp qword ptr [RES_REG + 36]
    jmp .L_finish
.L_s132_m1:
    fbld tbyte ptr [TC_REG + 48]
    fld st(0)
    fbstp tbyte ptr [RES_REG + 36]
    jmp .L_finish
.L_s132_m2:
    fscale
    fld st(0)
    fistp qword ptr [RES_REG + 36]
    jmp .L_finish

/* Guarded waiting instructions: signal/VEH handler redirects IP in [begin, end) to recover */
.L_fwait_begin:
.L_fwait_only:
    fwait
    jmp .L_finish
.L_fwait_then_fninit:
    fwait
    fninit
    jmp .L_finish
.L_fwait_end:
.L_trap_recover:
    mov byte ptr [RES_REG + 52], 1   /* faulted = 1 (#MF delivered on FWAIT/FINIT) */

.L_finish:
    /*
     * 32-bit protected-mode FNSTENV saves exact CW/SW/TW at offsets 0/4/8
     * without waiting for pending unmasked exceptions AND masks all 6 hardware
     * exceptions in CW so subsequent FSTP extraction never raises SIGFPE/#MF.
     */
    fnstenv [SP_REG + 0]
    movzx eax, word ptr [SP_REG + 0]
    mov word ptr [RES_REG + 8], ax   /* cw_after */
    movzx eax, word ptr [SP_REG + 4]
    mov word ptr [RES_REG + 10], ax  /* sw_after */
    movzx ecx, word ptr [SP_REG + 8]
    mov word ptr [RES_REG + 12], cx  /* tw_after */
    mov edx, eax
    shr edx, 11
    and dl, 7
    mov byte ptr [RES_REG + 51], dl  /* top_after */

    /* Extract ST0 and ST1 (non-faulting because fnstenv masked exceptions) */
    fstp tbyte ptr [RES_REG + 16]
    fstp tbyte ptr [RES_REG + 26]
    jmp .L_epilogue

.L_invalid_op:
    mov byte ptr [RES_REG + 52], 1

.L_epilogue:
    fninit
    fldcw word ptr [SP_REG + 144]    /* restore caller host x87 CW */
#if defined(__x86_64__)
    add rsp, 168
    pop r13
    pop r12
    pop rsi
    pop rdi
    pop rbp
    pop rbx
    ret
#elif defined(__i386__)
    lea esp, [ebp - 12]
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret
#endif

#if !defined(_WIN32) && !defined(__CYGWIN__)
.size X87_SYM, .-X87_SYM
#endif

/* Read-only relative jump table placed after function end to keep
   same-section PC-relative offsets (0 relocations) and clean disassembly. */
x87_hw_exec_case_jt:
    .align 4
.L_jt:
    .long .L_op_0   - .L_jt
    .long .L_op_1   - .L_jt
    .long .L_op_2   - .L_jt
    .long .L_op_3   - .L_jt
    .long .L_op_4   - .L_jt
    .long .L_op_5   - .L_jt
    .long .L_op_6   - .L_jt
    .long .L_op_7   - .L_jt
    .long .L_op_8   - .L_jt
    .long .L_op_9   - .L_jt
    .long .L_op_10  - .L_jt
    .long .L_op_11  - .L_jt
    .long .L_op_12  - .L_jt
    .long .L_op_13  - .L_jt
    .long .L_op_14  - .L_jt
    .long .L_op_15  - .L_jt
    .long .L_op_16  - .L_jt
    .long .L_op_17  - .L_jt
    .long .L_op_18  - .L_jt
    .long .L_op_19  - .L_jt
    .long .L_op_20  - .L_jt
    .long .L_op_21  - .L_jt
    .long .L_op_22  - .L_jt
    .long .L_op_23  - .L_jt
    .long .L_op_24  - .L_jt
    .long .L_op_25  - .L_jt
    .long .L_op_26  - .L_jt
    .long .L_op_27  - .L_jt
    .long .L_op_28  - .L_jt
    .long .L_op_29  - .L_jt
    .long .L_op_30  - .L_jt
    .long .L_op_31  - .L_jt
    .long .L_op_32  - .L_jt
    .long .L_op_33  - .L_jt
    .long .L_op_34  - .L_jt
    .long .L_op_35  - .L_jt
    .long .L_op_36  - .L_jt
    .long .L_op_37  - .L_jt
    .long .L_op_38  - .L_jt
    .long .L_op_39  - .L_jt
    .long .L_op_40  - .L_jt
    .long .L_op_41  - .L_jt
    .long .L_op_42  - .L_jt
    .long .L_op_43  - .L_jt
    .long .L_op_44  - .L_jt
    .long .L_op_45  - .L_jt
    .long .L_op_46  - .L_jt
    .long .L_op_47  - .L_jt
    .long .L_op_48  - .L_jt
    .long .L_op_49  - .L_jt
    .long .L_op_50  - .L_jt
    .long .L_op_51  - .L_jt
    .long .L_op_52  - .L_jt
    .long .L_op_53  - .L_jt
    .long .L_op_54  - .L_jt
    .long .L_op_55  - .L_jt
    .long .L_op_56  - .L_jt
    .long .L_op_57  - .L_jt
    .long .L_op_58  - .L_jt
    .long .L_op_59  - .L_jt
    .long .L_op_60  - .L_jt
    .long .L_op_61  - .L_jt
    .long .L_op_62  - .L_jt
    .long .L_op_63  - .L_jt
    .long .L_op_64  - .L_jt
    .long .L_op_65  - .L_jt
    .long .L_op_66  - .L_jt
    .long .L_op_67  - .L_jt
    .long .L_op_68  - .L_jt
    .long .L_op_69  - .L_jt
    .long .L_op_70  - .L_jt
    .long .L_op_71  - .L_jt
    .long .L_op_72  - .L_jt
    .long .L_op_73  - .L_jt
    .long .L_op_74  - .L_jt
    .long .L_op_75  - .L_jt
    .long .L_op_76  - .L_jt
    .long .L_op_77  - .L_jt
    .long .L_op_78  - .L_jt
    .long .L_op_79  - .L_jt
    .long .L_op_80  - .L_jt
    .long .L_op_81  - .L_jt
    .long .L_op_82  - .L_jt
    .long .L_op_83  - .L_jt
    .long .L_op_84  - .L_jt
    .long .L_op_85  - .L_jt
    .long .L_op_86  - .L_jt
    .long .L_op_87  - .L_jt
    .long .L_op_88  - .L_jt
    .long .L_op_89  - .L_jt
    .long .L_op_90  - .L_jt
    .long .L_op_91  - .L_jt
    .long .L_op_92  - .L_jt
    .long .L_op_93  - .L_jt
    .long .L_op_94  - .L_jt
    .long .L_op_95  - .L_jt
    .long .L_op_96  - .L_jt
    .long .L_op_97  - .L_jt
    .long .L_op_98  - .L_jt
    .long .L_op_99  - .L_jt
    .long .L_op_100 - .L_jt
    .long .L_op_101 - .L_jt
    .long .L_op_102 - .L_jt
    .long .L_op_103 - .L_jt
    .long .L_op_104 - .L_jt
    .long .L_op_105 - .L_jt
    .long .L_op_106 - .L_jt
    .long .L_op_107 - .L_jt
    .long .L_op_108 - .L_jt
    .long .L_op_109 - .L_jt
    .long .L_op_110 - .L_jt
    .long .L_op_111 - .L_jt
    .long .L_op_112 - .L_jt
    .long .L_op_113 - .L_jt
    .long .L_op_114 - .L_jt
    .long .L_op_115 - .L_jt
    .long .L_op_116 - .L_jt
    .long .L_op_117 - .L_jt
    .long .L_op_118 - .L_jt
    .long .L_op_119 - .L_jt
    .long .L_op_120 - .L_jt
    .long .L_op_121 - .L_jt
    .long .L_op_122 - .L_jt
    .long .L_op_123 - .L_jt
    .long .L_op_124 - .L_jt
    .long .L_op_125 - .L_jt
    .long .L_op_126 - .L_jt
    .long .L_op_127 - .L_jt
    .long .L_op_128 - .L_jt
    .long .L_op_129 - .L_jt
    .long .L_op_130 - .L_jt
    .long .L_op_131 - .L_jt
    .long .L_op_132 - .L_jt

/*
 * PIC-safe (0-relocation) accessor returning the guarded FWAIT code range and
 * recovery address so the C signal/VEH handler only catches #MF at FWAIT/FINIT.
 */
.globl X87_TRAP_SYM
#if !defined(_WIN32) && !defined(__CYGWIN__)
.type X87_TRAP_SYM, @function
#endif
X87_TRAP_SYM:
#if defined(__x86_64__)
#  if defined(_WIN32) || defined(__CYGWIN__)
    lea rax, [rip + .L_fwait_begin]
    mov [rcx], rax
    lea rax, [rip + .L_fwait_end]
    mov [rdx], rax
    lea rax, [rip + .L_trap_recover]
    mov [r8], rax
#  else
    lea rax, [rip + .L_fwait_begin]
    mov [rdi], rax
    lea rax, [rip + .L_fwait_end]
    mov [rsi], rax
    lea rax, [rip + .L_trap_recover]
    mov [rdx], rax
#  endif
    ret
#elif defined(__i386__)
    call .L_trap_pc
.L_trap_pc:
    pop eax
    mov ecx, dword ptr [esp + 4]
    lea edx, [eax + (.L_fwait_begin - .L_trap_pc)]
    mov dword ptr [ecx], edx
    mov ecx, dword ptr [esp + 8]
    lea edx, [eax + (.L_fwait_end - .L_trap_pc)]
    mov dword ptr [ecx], edx
    mov ecx, dword ptr [esp + 12]
    lea edx, [eax + (.L_trap_recover - .L_trap_pc)]
    mov dword ptr [ecx], edx
    ret
#endif
#if !defined(_WIN32) && !defined(__CYGWIN__)
.size X87_TRAP_SYM, .-X87_TRAP_SYM
#endif

#if !defined(_WIN32) && !defined(__CYGWIN__)
.section .note.GNU-stack,"",@progbits
#endif
