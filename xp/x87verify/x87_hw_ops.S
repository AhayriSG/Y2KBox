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
 * Prototype: void x87_hw_exec_case(const X87TestCase *tc, X87TestResult *res);
 *
 * X87TestCase offsets (64 bytes, identical across i386 and x86-64):
 *   0:  case_id (u32)
 *   4:  op_id   (u16)
 *   6:  cw      (u16)
 *   8:  op_a    (10 bytes, tbyte)
 *   18: flags   (u16)
 *   20: op_b    (10 bytes, tbyte)
 *   30: cw2     (u16)
 *   32: mem64   (u64)
 *   40: mem32   (u32)
 *   44: mem16   (u16)
 *   46: extra   (u16)
 *   48: bcd     (10 bytes, tbyte)
 *
 * X87TestResult offsets (64 bytes, identical across i386 and x86-64):
 *   0:  case_id    (u32)
 *   4:  op_id      (u16)
 *   6:  cw_before  (u16)
 *   8:  cw_after   (u16)
 *   10: sw_after   (u16)
 *   12: tw_after   (u16)
 *   14: eflags     (u16)
 *   16: st0        (10 bytes)
 *   26: st1        (10 bytes)
 *   36: mem_out    (10 bytes)
 *   46: sw_mid1    (u16)
 *   48: sw_mid2    (u16)
 *   50: top_before (u8)
 *   51: top_after  (u8)
 *   52: faulted    (u8)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#if !defined(__x86_64__) && !defined(__i386__)
#error "x87_hw_ops.S requires an x86-64 or 32-bit IA-32 target"
#endif

.intel_syntax noprefix
.text

#if defined(__x86_64__)
#  define TC_REG   r12
#  define RES_REG  r13
#  define SP_REG   rsp
#  define PUSHF_OP pushfq
#  define POP_AX   pop rax
#  if defined(_WIN32) || defined(__CYGWIN__)
#    define X87_SYM x87_hw_exec_case
#  else
#    define X87_SYM x87_hw_exec_case
#  endif
#elif defined(__i386__)
#  define TC_REG   esi
#  define RES_REG  edi
#  define SP_REG   esp
#  define PUSHF_OP pushfd
#  define POP_AX   pop eax
#  if defined(_WIN32) || defined(__CYGWIN__)
#    define X87_SYM _x87_hw_exec_case
#  else
#    define X87_SYM x87_hw_exec_case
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
    sub rsp, 72                /* [rsp+0..27]: fnstenv buf, [rsp+32]: saved host cw */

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
     * 16-byte stack alignment for the 28-byte 32-bit FNSTENV buffer.
     * Strictly uses IA-32 instructions supported by Intel Pentium 4 Northwood.
     */
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    and esp, -16
    sub esp, 64                /* [esp+0..27]: fnstenv buf, [esp+32]: saved host cw */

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
    fnstcw word ptr [SP_REG + 32]

    /* Clean x87 initialization and load requested CW */
    fninit
    /*
     * fld tbyte never raises exceptions (even for SNaN/denormal/unnormal),
     * and we want cw_before to capture the exact requested CW.
     */
    fldcw word ptr [TC_REG + 6]
    fnstcw word ptr [RES_REG + 6]  /* cw_before */

    /* Bounds check op_id (< 77) */
    movzx eax, word ptr [TC_REG + 4]
    cmp eax, 77
    jae .L_invalid_op

    /* Ops that start from an empty stack: FBLD(59), FLD_CONST(61), FILD*(52..54),
       FLD_M64(44), FLD_M32(45), FLD_M80(46), STACK_WRAP(71), STACK_OVERFLOW(72),
       SEQ_FLD_PC_ARITH(75), or FXAM with X87_CASE_EMPTY_ST0 */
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
    cmp eax, 62
    jne .L_std_setup
    test word ptr [TC_REG + 18], 8  /* X87_CASE_EMPTY_ST0 */
    jnz .L_empty_setup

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

/* Core reg-reg arithmetic (0..15) */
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
.L_op_28: fsqrt; jmp .L_finish
.L_op_29: fchs;  jmp .L_finish
.L_op_30: fabs;  jmp .L_finish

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
.L_op_44: fld qword ptr [TC_REG + 32];  jmp .L_finish
.L_op_45: fld dword ptr [TC_REG + 40];  jmp .L_finish
.L_op_46: fld tbyte ptr [TC_REG + 8];   jmp .L_finish
.L_op_47: fld st(1);                    jmp .L_finish
.L_op_48: fst qword ptr [RES_REG + 36]; jmp .L_finish
.L_op_49: fst dword ptr [RES_REG + 36]; jmp .L_finish
.L_op_50: fstp tbyte ptr [RES_REG + 36]; jmp .L_finish
.L_op_51: fst st(1);                    jmp .L_finish
.L_op_52: fild word ptr [TC_REG + 44];  jmp .L_finish
.L_op_53: fild dword ptr [TC_REG + 40]; jmp .L_finish
.L_op_54: fild qword ptr [TC_REG + 32]; jmp .L_finish
.L_op_55: fiadd dword ptr [TC_REG + 40]; jmp .L_finish
.L_op_56: fistp word ptr [RES_REG + 36]; jmp .L_finish
.L_op_57: fistp dword ptr [RES_REG + 36]; jmp .L_finish
.L_op_58: fistp qword ptr [RES_REG + 36]; jmp .L_finish
.L_op_59: fbld tbyte ptr [TC_REG + 48]; jmp .L_finish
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
    /* OP_SEQ_LAZY_SW: fmul -> fnstsw -> fadd m64 -> fnstsw -> fnclex -> fsub m32 */
    fmul st(0), st(1)
    fnstsw word ptr [RES_REG + 46]
    fadd qword ptr [TC_REG + 32]
    fnstsw word ptr [RES_REG + 48]
    fnclex
    fsub dword ptr [TC_REG + 40]
    jmp .L_finish

.L_op_74:
    /* OP_SEQ_CW_TRANSITION: fadd m64 under cw -> fnstsw -> fldcw cw2 -> fmul m32 */
    fadd qword ptr [TC_REG + 32]
    fnstsw word ptr [RES_REG + 46]
    fldcw word ptr [TC_REG + 30]
    fmul dword ptr [TC_REG + 40]
    fnstsw word ptr [RES_REG + 48]
    jmp .L_finish

.L_op_75:
    /* OP_SEQ_FLD_PC_ARITH (Xemu-Symphony #2883 exact-load + PC-arithmetic):
       Starts from empty stack with cw loaded (e.g. PC=24).
       1. fld qword [mem64] -> fstp tbyte [mem_out] via fld st(0)
          (proves FLD m64 did NOT round to PC=24!)
       2. fadd dword [mem32] (proves arithmetic DOES round to PC!) */
    fld qword ptr [TC_REG + 32]
    fnstsw word ptr [RES_REG + 46]
    fld st(0)
    fstp tbyte ptr [RES_REG + 36]
    fadd dword ptr [TC_REG + 40]
    fnstsw word ptr [RES_REG + 48]
    jmp .L_finish

.L_op_76:
    /* OP_SEQ_REPEAT_CHAIN: dependent sequence testing sticky flags and register updates */
    fmul st(0), st(1)
    fadd qword ptr [TC_REG + 32]
    fnstsw word ptr [RES_REG + 46]
    fsub dword ptr [TC_REG + 40]
    fabs
    fsqrt
    fnstsw word ptr [RES_REG + 48]
    fdiv st(0), st(1)
    jmp .L_finish

.L_finish:
    /*
     * 32-bit protected-mode FNSTENV saves exact CW/SW/TW at offsets 0/4/8
     * without waiting for pending unmasked exceptions AND masks all 6 hardware
     * exceptions in CW so subsequent FSTP extraction never raises SIGFPE/#MF.
     */
    fnstenv [SP_REG]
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
    fldcw word ptr [SP_REG + 32]    /* restore caller host x87 CW */
#if defined(__x86_64__)
    add rsp, 72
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
    .long .L_op_0  - .L_jt
    .long .L_op_1  - .L_jt
    .long .L_op_2  - .L_jt
    .long .L_op_3  - .L_jt
    .long .L_op_4  - .L_jt
    .long .L_op_5  - .L_jt
    .long .L_op_6  - .L_jt
    .long .L_op_7  - .L_jt
    .long .L_op_8  - .L_jt
    .long .L_op_9  - .L_jt
    .long .L_op_10 - .L_jt
    .long .L_op_11 - .L_jt
    .long .L_op_12 - .L_jt
    .long .L_op_13 - .L_jt
    .long .L_op_14 - .L_jt
    .long .L_op_15 - .L_jt
    .long .L_op_16 - .L_jt
    .long .L_op_17 - .L_jt
    .long .L_op_18 - .L_jt
    .long .L_op_19 - .L_jt
    .long .L_op_20 - .L_jt
    .long .L_op_21 - .L_jt
    .long .L_op_22 - .L_jt
    .long .L_op_23 - .L_jt
    .long .L_op_24 - .L_jt
    .long .L_op_25 - .L_jt
    .long .L_op_26 - .L_jt
    .long .L_op_27 - .L_jt
    .long .L_op_28 - .L_jt
    .long .L_op_29 - .L_jt
    .long .L_op_30 - .L_jt
    .long .L_op_31 - .L_jt
    .long .L_op_32 - .L_jt
    .long .L_op_33 - .L_jt
    .long .L_op_34 - .L_jt
    .long .L_op_35 - .L_jt
    .long .L_op_36 - .L_jt
    .long .L_op_37 - .L_jt
    .long .L_op_38 - .L_jt
    .long .L_op_39 - .L_jt
    .long .L_op_40 - .L_jt
    .long .L_op_41 - .L_jt
    .long .L_op_42 - .L_jt
    .long .L_op_43 - .L_jt
    .long .L_op_44 - .L_jt
    .long .L_op_45 - .L_jt
    .long .L_op_46 - .L_jt
    .long .L_op_47 - .L_jt
    .long .L_op_48 - .L_jt
    .long .L_op_49 - .L_jt
    .long .L_op_50 - .L_jt
    .long .L_op_51 - .L_jt
    .long .L_op_52 - .L_jt
    .long .L_op_53 - .L_jt
    .long .L_op_54 - .L_jt
    .long .L_op_55 - .L_jt
    .long .L_op_56 - .L_jt
    .long .L_op_57 - .L_jt
    .long .L_op_58 - .L_jt
    .long .L_op_59 - .L_jt
    .long .L_op_60 - .L_jt
    .long .L_op_61 - .L_jt
    .long .L_op_62 - .L_jt
    .long .L_op_63 - .L_jt
    .long .L_op_64 - .L_jt
    .long .L_op_65 - .L_jt
    .long .L_op_66 - .L_jt
    .long .L_op_67 - .L_jt
    .long .L_op_68 - .L_jt
    .long .L_op_69 - .L_jt
    .long .L_op_70 - .L_jt
    .long .L_op_71 - .L_jt
    .long .L_op_72 - .L_jt
    .long .L_op_73 - .L_jt
    .long .L_op_74 - .L_jt
    .long .L_op_75 - .L_jt
    .long .L_op_76 - .L_jt


#if !defined(_WIN32) && !defined(__CYGWIN__)
.section .note.GNU-stack,"",@progbits
#endif
