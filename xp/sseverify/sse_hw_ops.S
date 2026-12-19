/*
 * Pure x86 hardware SSE/SSE2 execution kernel for Y2KBox Stage 1 verification.
 *
 * Uses explicit Intel-syntax SSE/SSE2 instructions strictly within the
 * Intel Pentium 4 Northwood (xp-p4, Family 15 Model 2) ISA — NO SSE3, SSSE3,
 * SSE4, AVX, or FISTTP instructions.
 *
 * Supported targets and ABIs:
 *   - x86-64 System V AMD64 (Linux)
 *   - x86-64 Microsoft x64  (Windows / MinGW-w64; preserves xmm6 & xmm7)
 *   - IA-32 32-bit cdecl    (Linux ELF32 & Windows PE32 — physical Pentium 4
 *                            Northwood compatible, 0 relocations in PIC mode)
 *
 * Prototypes:
 *   void sse_hw_exec_case(const SseTestCase *tc, SseTestResult *res);
 *   void sse_hw_get_trap_addrs(SseTrapAddrs *out);
 *
 * Stack buffer layout (640 bytes, 16-byte aligned at [SP_REG]):
 *   [SP_REG +   0 .. 511] : 512-byte 16B-aligned FXSAVE / FXRSTOR buffer
 *   [SP_REG + 512 .. 543] : 32-byte scratch (aligned at +512; unaligned +513..+527)
 *   [SP_REG + 544 .. 551] : 8-byte memory operand / MMX bridge scratch
 *   [SP_REG + 552 .. 559] : 8-byte temp scratch (default MXCSR, etc.)
 *   [SP_REG + 560 .. 575] : Win64 saved xmm6
 *   [SP_REG + 576 .. 591] : Win64 saved xmm7
 *   [SP_REG + 592 .. 595] : saved caller host MXCSR
 *   [SP_REG + 596 .. 597] : saved caller host x87 control word
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#if !defined(__x86_64__) && !defined(__i386__)
#error "sse_hw_ops.S requires an x86-64 or 32-bit IA-32 target"
#endif

.intel_syntax noprefix
.text

#if defined(__x86_64__)
#  define TC_REG        r12
#  define RES_REG       r13
#  define SP_REG        rsp
#  define AX_REG        rax
#  define BX_REG        rbx
#  define CX_REG        rcx
#  define DX_REG        rdx
#  define DI_REG        rdi
#  define PUSHF_OP      pushfq
#  define POP_AX        pop rax
#  define SSE_SYM       sse_hw_exec_case
#  define SSE_TRAP_SYM  sse_hw_get_trap_addrs
#elif defined(__i386__)
#  define TC_REG        esi
#  define RES_REG       edi
#  define SP_REG        esp
#  define AX_REG        eax
#  define BX_REG        ebx
#  define CX_REG        ecx
#  define DX_REG        edx
#  define DI_REG        edi
#  define PUSHF_OP      pushfd
#  define POP_AX        pop eax
#  if defined(_WIN32) || defined(__CYGWIN__)
#    define SSE_SYM      _sse_hw_exec_case
#    define SSE_TRAP_SYM _sse_hw_get_trap_addrs
#  else
#    define SSE_SYM      sse_hw_exec_case
#    define SSE_TRAP_SYM sse_hw_get_trap_addrs
#  endif
#endif

.globl SSE_SYM
#if !defined(_WIN32) && !defined(__CYGWIN__)
.type SSE_SYM, @function
#endif
SSE_SYM:
#if defined(__x86_64__)
    push rbx
    push rbp
    push rdi
    push rsi
    push r12
    push r13
    mov rbp, rsp
    and rsp, -16
    sub rsp, 640
#  if defined(_WIN32) || defined(__CYGWIN__)
    mov r12, rcx               /* tc */
    mov r13, rdx               /* res */
    movdqa [rsp + 560], xmm6
    movdqa [rsp + 576], xmm7
#  else
    mov r12, rdi               /* tc */
    mov r13, rsi               /* res */
#  endif
    /* Zero 64-byte SseTestResult */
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
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    and esp, -16
    sub esp, 640
    mov esi, dword ptr [ebp + 8]   /* tc */
    mov edi, dword ptr [ebp + 12]  /* res */
    xor eax, eax
    mov ecx, 16
    push edi
    rep stosd
    pop edi
#endif

    /* Save caller host MXCSR and x87 control word */
    stmxcsr dword ptr [SP_REG + 592]
    fnstcw word ptr [SP_REG + 596]

    /* Copy case_id and op_id into result */
    mov eax, dword ptr [TC_REG + 0]
    mov dword ptr [RES_REG + 0], eax
    movzx eax, word ptr [TC_REG + 4]
    mov word ptr [RES_REG + 4], ax

    /* Bounds-check op_id < 126 (SSE_OP_COUNT) */
    cmp eax, 126
    jae .L_invalid_op

    /* Initialize clean x87 state; load tc->x87_cw if non-zero */
    fninit
    movzx edx, word ptr [TC_REG + 12]
    test edx, edx
    jz .L_skip_x87_cw
    fldcw word ptr [TC_REG + 12]
.L_skip_x87_cw:

    /* Load op_a -> xmm0, op_b -> xmm1 */
    movdqu xmm0, [TC_REG + 16]
    movdqu xmm1, [TC_REG + 32]

    /*
     * Load MXCSR. For op 104 (SSE_OP_SEQ_MXCSR_RES_GP), tc->mxcsr intentionally
     * contains reserved high bits, so load default 0x1F80 here and run the
     * faulting ldmxcsr inside the guarded #GP window in .L_op_104.
     */
    cmp eax, 104
    je .L_load_default_mxcsr
    ldmxcsr dword ptr [TC_REG + 8]
    jmp .L_record_mxcsr_before
.L_load_default_mxcsr:
    mov dword ptr [SP_REG + 552], 0x1F80
    ldmxcsr dword ptr [SP_REG + 552]
.L_record_mxcsr_before:
    stmxcsr dword ptr [RES_REG + 8]

    /* Dispatch op_id via PIC-safe relative jump table */
#if defined(__x86_64__)
    lea rcx, [rip + .L_jt]
    movsxd rdx, dword ptr [rcx + rax * 4]
    add rcx, rdx
    jmp rcx
#elif defined(__i386__)
    call .L_pic_base
.L_pic_base:
    pop ecx
    add ecx, (.L_jt - .L_pic_base)
    mov edx, dword ptr [ecx + eax * 4]
    add ecx, edx
    jmp ecx
#endif

/* ============================================================================
 * A. Native Host-SSE2 Fast-Path Arithmetic (ops 0..11)
 * ============================================================================ */
.L_op_0:  /* ADDPS */
    addps xmm0, xmm1
    jmp .L_finish
.L_op_1:  /* SUBPS */
    subps xmm0, xmm1
    jmp .L_finish
.L_op_2:  /* MULPS */
    mulps xmm0, xmm1
    jmp .L_finish
.L_op_3:  /* ADDSS */
    addss xmm0, xmm1
    jmp .L_finish
.L_op_4:  /* SUBSS */
    subss xmm0, xmm1
    jmp .L_finish
.L_op_5:  /* MULSS */
    mulss xmm0, xmm1
    jmp .L_finish
.L_op_6:  /* ADDPD */
    addpd xmm0, xmm1
    jmp .L_finish
.L_op_7:  /* SUBPD */
    subpd xmm0, xmm1
    jmp .L_finish
.L_op_8:  /* MULPD */
    mulpd xmm0, xmm1
    jmp .L_finish
.L_op_9:  /* ADDSD */
    addsd xmm0, xmm1
    jmp .L_finish
.L_op_10: /* SUBSD */
    subsd xmm0, xmm1
    jmp .L_finish
.L_op_11: /* MULSD */
    mulsd xmm0, xmm1
    jmp .L_finish

/* ============================================================================
 * B. SoftFloat Div, Sqrt, Min/Max & 12-bit Approximations (ops 12..31)
 * ============================================================================ */
.L_op_12: /* DIVPS */
    divps xmm0, xmm1
    jmp .L_finish
.L_op_13: /* DIVSS */
    divss xmm0, xmm1
    jmp .L_finish
.L_op_14: /* DIVPD */
    divpd xmm0, xmm1
    jmp .L_finish
.L_op_15: /* DIVSD */
    divsd xmm0, xmm1
    jmp .L_finish
.L_op_16: /* SQRTPS */
    sqrtps xmm0, xmm0
    jmp .L_finish
.L_op_17: /* SQRTSS */
    sqrtss xmm0, xmm1
    jmp .L_finish
.L_op_18: /* SQRTPD */
    sqrtpd xmm0, xmm0
    jmp .L_finish
.L_op_19: /* SQRTSD */
    sqrtsd xmm0, xmm1
    jmp .L_finish
.L_op_20: /* MINPS */
    minps xmm0, xmm1
    jmp .L_finish
.L_op_21: /* MINSS */
    minss xmm0, xmm1
    jmp .L_finish
.L_op_22: /* MINPD */
    minpd xmm0, xmm1
    jmp .L_finish
.L_op_23: /* MINSD */
    minsd xmm0, xmm1
    jmp .L_finish
.L_op_24: /* MAXPS */
    maxps xmm0, xmm1
    jmp .L_finish
.L_op_25: /* MAXSS */
    maxss xmm0, xmm1
    jmp .L_finish
.L_op_26: /* MAXPD */
    maxpd xmm0, xmm1
    jmp .L_finish
.L_op_27: /* MAXSD */
    maxsd xmm0, xmm1
    jmp .L_finish
.L_op_28: /* RCPPS */
    rcpps xmm0, xmm0
    jmp .L_finish
.L_op_29: /* RCPSS */
    rcpss xmm0, xmm1
    jmp .L_finish
.L_op_30: /* RSQRTPS */
    rsqrtps xmm0, xmm0
    jmp .L_finish
.L_op_31: /* RSQRTSS */
    rsqrtss xmm0, xmm1
    jmp .L_finish

/* ============================================================================
 * C. SSE/SSE2 FP Comparisons (ops 32..39)
 * ============================================================================ */
.L_op_32: /* CMPPS (extra & 7 -> imm8 0..7) */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 7
    cmp eax, 0
    je .L_cmpps_0
    cmp eax, 1
    je .L_cmpps_1
    cmp eax, 2
    je .L_cmpps_2
    cmp eax, 3
    je .L_cmpps_3
    cmp eax, 4
    je .L_cmpps_4
    cmp eax, 5
    je .L_cmpps_5
    cmp eax, 6
    je .L_cmpps_6
    cmpps xmm0, xmm1, 7
    jmp .L_finish
.L_cmpps_0:
    cmpps xmm0, xmm1, 0
    jmp .L_finish
.L_cmpps_1:
    cmpps xmm0, xmm1, 1
    jmp .L_finish
.L_cmpps_2:
    cmpps xmm0, xmm1, 2
    jmp .L_finish
.L_cmpps_3:
    cmpps xmm0, xmm1, 3
    jmp .L_finish
.L_cmpps_4:
    cmpps xmm0, xmm1, 4
    jmp .L_finish
.L_cmpps_5:
    cmpps xmm0, xmm1, 5
    jmp .L_finish
.L_cmpps_6:
    cmpps xmm0, xmm1, 6
    jmp .L_finish

.L_op_33: /* CMPSS (extra & 7 -> imm8 0..7) */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 7
    cmp eax, 0
    je .L_cmpss_0
    cmp eax, 1
    je .L_cmpss_1
    cmp eax, 2
    je .L_cmpss_2
    cmp eax, 3
    je .L_cmpss_3
    cmp eax, 4
    je .L_cmpss_4
    cmp eax, 5
    je .L_cmpss_5
    cmp eax, 6
    je .L_cmpss_6
    cmpss xmm0, xmm1, 7
    jmp .L_finish
.L_cmpss_0:
    cmpss xmm0, xmm1, 0
    jmp .L_finish
.L_cmpss_1:
    cmpss xmm0, xmm1, 1
    jmp .L_finish
.L_cmpss_2:
    cmpss xmm0, xmm1, 2
    jmp .L_finish
.L_cmpss_3:
    cmpss xmm0, xmm1, 3
    jmp .L_finish
.L_cmpss_4:
    cmpss xmm0, xmm1, 4
    jmp .L_finish
.L_cmpss_5:
    cmpss xmm0, xmm1, 5
    jmp .L_finish
.L_cmpss_6:
    cmpss xmm0, xmm1, 6
    jmp .L_finish

.L_op_34: /* CMPPD (extra & 7 -> imm8 0..7) */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 7
    cmp eax, 0
    je .L_cmppd_0
    cmp eax, 1
    je .L_cmppd_1
    cmp eax, 2
    je .L_cmppd_2
    cmp eax, 3
    je .L_cmppd_3
    cmp eax, 4
    je .L_cmppd_4
    cmp eax, 5
    je .L_cmppd_5
    cmp eax, 6
    je .L_cmppd_6
    cmppd xmm0, xmm1, 7
    jmp .L_finish
.L_cmppd_0:
    cmppd xmm0, xmm1, 0
    jmp .L_finish
.L_cmppd_1:
    cmppd xmm0, xmm1, 1
    jmp .L_finish
.L_cmppd_2:
    cmppd xmm0, xmm1, 2
    jmp .L_finish
.L_cmppd_3:
    cmppd xmm0, xmm1, 3
    jmp .L_finish
.L_cmppd_4:
    cmppd xmm0, xmm1, 4
    jmp .L_finish
.L_cmppd_5:
    cmppd xmm0, xmm1, 5
    jmp .L_finish
.L_cmppd_6:
    cmppd xmm0, xmm1, 6
    jmp .L_finish

.L_op_35: /* CMPSD (extra & 7 -> imm8 0..7) */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 7
    cmp eax, 0
    je .L_cmpsd_0
    cmp eax, 1
    je .L_cmpsd_1
    cmp eax, 2
    je .L_cmpsd_2
    cmp eax, 3
    je .L_cmpsd_3
    cmp eax, 4
    je .L_cmpsd_4
    cmp eax, 5
    je .L_cmpsd_5
    cmp eax, 6
    je .L_cmpsd_6
    cmpsd xmm0, xmm1, 7
    jmp .L_finish
.L_cmpsd_0:
    cmpsd xmm0, xmm1, 0
    jmp .L_finish
.L_cmpsd_1:
    cmpsd xmm0, xmm1, 1
    jmp .L_finish
.L_cmpsd_2:
    cmpsd xmm0, xmm1, 2
    jmp .L_finish
.L_cmpsd_3:
    cmpsd xmm0, xmm1, 3
    jmp .L_finish
.L_cmpsd_4:
    cmpsd xmm0, xmm1, 4
    jmp .L_finish
.L_cmpsd_5:
    cmpsd xmm0, xmm1, 5
    jmp .L_finish
.L_cmpsd_6:
    cmpsd xmm0, xmm1, 6
    jmp .L_finish

.L_op_36: /* COMISS (pre-dirty OF/SF/AF so clearing is verified) */
    mov eax, 0x7FFFFFFF
    add eax, 1
    comiss xmm0, xmm1
    PUSHF_OP
    POP_AX
    and eax, 0x08D5
    mov word ptr [RES_REG + 6], ax
    jmp .L_finish

.L_op_37: /* UCOMISS */
    mov eax, 0x7FFFFFFF
    add eax, 1
    ucomiss xmm0, xmm1
    PUSHF_OP
    POP_AX
    and eax, 0x08D5
    mov word ptr [RES_REG + 6], ax
    jmp .L_finish

.L_op_38: /* COMISD */
    mov eax, 0x7FFFFFFF
    add eax, 1
    comisd xmm0, xmm1
    PUSHF_OP
    POP_AX
    and eax, 0x08D5
    mov word ptr [RES_REG + 6], ax
    jmp .L_finish

.L_op_39: /* UCOMISD */
    mov eax, 0x7FFFFFFF
    add eax, 1
    ucomisd xmm0, xmm1
    PUSHF_OP
    POP_AX
    and eax, 0x08D5
    mov word ptr [RES_REG + 6], ax
    jmp .L_finish

/* ============================================================================
 * D. SSE/SSE2 Conversions (ops 40..57)
 * ============================================================================ */
.L_op_40: /* CVTPS2PD */
    cvtps2pd xmm0, xmm0
    jmp .L_finish
.L_op_41: /* CVTPD2PS */
    cvtpd2ps xmm0, xmm0
    jmp .L_finish
.L_op_42: /* CVTSS2SD (preserves upper 64 bits of xmm0) */
    cvtss2sd xmm0, xmm1
    jmp .L_finish
.L_op_43: /* CVTSD2SS (preserves lanes 1..3 of xmm0) */
    cvtsd2ss xmm0, xmm1
    jmp .L_finish
.L_op_44: /* CVTDQ2PS */
    cvtdq2ps xmm0, xmm0
    jmp .L_finish
.L_op_45: /* CVTDQ2PD */
    cvtdq2pd xmm0, xmm0
    jmp .L_finish
.L_op_46: /* CVTSI2SS (32-bit GPR -> lane 0 of xmm0, preserves lanes 1..3) */
    mov eax, dword ptr [TC_REG + 52]
    cvtsi2ss xmm0, eax
    jmp .L_finish
.L_op_47: /* CVTSI2SD (32-bit GPR -> low f64 of xmm0, preserves high f64) */
    mov eax, dword ptr [TC_REG + 52]
    cvtsi2sd xmm0, eax
    jmp .L_finish
.L_op_48: /* CVTPS2DQ */
    cvtps2dq xmm0, xmm0
    jmp .L_finish
.L_op_49: /* CVTPD2DQ */
    cvtpd2dq xmm0, xmm0
    jmp .L_finish
.L_op_50: /* CVTSS2SI (32-bit GPR out) */
    cvtss2si eax, xmm0
    mov dword ptr [RES_REG + 48], eax
    jmp .L_finish
.L_op_51: /* CVTSD2SI (32-bit GPR out) */
    cvtsd2si eax, xmm0
    mov dword ptr [RES_REG + 48], eax
    jmp .L_finish
.L_op_52: /* CVTTPS2DQ */
    cvttps2dq xmm0, xmm0
    jmp .L_finish
.L_op_53: /* CVTTPD2DQ */
    cvttpd2dq xmm0, xmm0
    jmp .L_finish
.L_op_54: /* CVTTSS2SI (32-bit GPR out) */
    cvttss2si eax, xmm0
    mov dword ptr [RES_REG + 48], eax
    jmp .L_finish
.L_op_55: /* CVTTSD2SI (32-bit GPR out) */
    cvttsd2si eax, xmm0
    mov dword ptr [RES_REG + 48], eax
    jmp .L_finish
.L_op_56: /* CVTPI2PS (MMX -> low 2 f32 of xmm0, preserves upper 2; MMX/EMMS verify) */
    movq mm0, qword ptr [TC_REG + 32]
    cvtpi2ps xmm0, mm0
    jmp .L_mmx_emms_finish
.L_op_57: /* CVTPS2PI (low 2 f32 of xmm0 -> MMX -> low 64 bits of xmm1; MMX/EMMS verify) */
    cvtps2pi mm0, xmm0
    movq qword ptr [SP_REG + 544], mm0
    movq xmm1, qword ptr [SP_REG + 544]
    jmp .L_mmx_emms_finish

/* ============================================================================
 * E. Logical, Shuffles, Unpacks, Loads/Stores & Sign Masks (ops 58..77)
 * ============================================================================ */
.L_op_58: /* ANDPS */
    andps xmm0, xmm1
    jmp .L_finish
.L_op_59: /* ANDNPS */
    andnps xmm0, xmm1
    jmp .L_finish
.L_op_60: /* ORPS */
    orps xmm0, xmm1
    jmp .L_finish
.L_op_61: /* XORPS */
    xorps xmm0, xmm1
    jmp .L_finish

.L_op_62: /* SHUFPS (extra & 3 -> 0x1B, 0xE4, 0x88, 0xDD) */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 3
    cmp eax, 0
    je .L_shufps_0
    cmp eax, 1
    je .L_shufps_1
    cmp eax, 2
    je .L_shufps_2
    shufps xmm0, xmm1, 0xDD
    jmp .L_finish
.L_shufps_0:
    shufps xmm0, xmm1, 0x1B
    jmp .L_finish
.L_shufps_1:
    shufps xmm0, xmm1, 0xE4
    jmp .L_finish
.L_shufps_2:
    shufps xmm0, xmm1, 0x88
    jmp .L_finish

.L_op_63: /* SHUFPD (extra & 3 -> 0..3) */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 3
    cmp eax, 0
    je .L_shufpd_0
    cmp eax, 1
    je .L_shufpd_1
    cmp eax, 2
    je .L_shufpd_2
    shufpd xmm0, xmm1, 3
    jmp .L_finish
.L_shufpd_0:
    shufpd xmm0, xmm1, 0
    jmp .L_finish
.L_shufpd_1:
    shufpd xmm0, xmm1, 1
    jmp .L_finish
.L_shufpd_2:
    shufpd xmm0, xmm1, 2
    jmp .L_finish

.L_op_64: /* UNPCKLPS */
    unpcklps xmm0, xmm1
    jmp .L_finish
.L_op_65: /* UNPCKHPS */
    unpckhps xmm0, xmm1
    jmp .L_finish
.L_op_66: /* UNPCKLPD */
    unpcklpd xmm0, xmm1
    jmp .L_finish
.L_op_67: /* UNPCKHPD */
    unpckhpd xmm0, xmm1
    jmp .L_finish

.L_op_68: /* MOVAPS_ALN (16B aligned round-trip) */
    movaps [SP_REG + 512], xmm0
    pxor xmm0, xmm0
    movaps xmm0, [SP_REG + 512]
    jmp .L_finish

.L_op_69: /* MOVUPS_UNALN (extra & 3 -> +1, +4, +8, +15) */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 3
    lea DX_REG, [SP_REG + 513]
    cmp eax, 0
    je .L_movups_go
    lea DX_REG, [SP_REG + 516]
    cmp eax, 1
    je .L_movups_go
    lea DX_REG, [SP_REG + 520]
    cmp eax, 2
    je .L_movups_go
    lea DX_REG, [SP_REG + 527]
.L_movups_go:
    movups [DX_REG], xmm0
    pxor xmm0, xmm0
    movups xmm0, [DX_REG]
    jmp .L_finish

.L_op_70: /* MOVAPD_ALN */
    movapd [SP_REG + 512], xmm0
    pxor xmm0, xmm0
    movapd xmm0, [SP_REG + 512]
    jmp .L_finish

.L_op_71: /* MOVUPD_UNALN */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 3
    lea DX_REG, [SP_REG + 513]
    cmp eax, 0
    je .L_movupd_go
    lea DX_REG, [SP_REG + 516]
    cmp eax, 1
    je .L_movupd_go
    lea DX_REG, [SP_REG + 520]
    cmp eax, 2
    je .L_movupd_go
    lea DX_REG, [SP_REG + 527]
.L_movupd_go:
    movupd [DX_REG], xmm0
    pxor xmm0, xmm0
    movupd xmm0, [DX_REG]
    jmp .L_finish

.L_op_72: /* MOVDQA_ALN */
    movdqa [SP_REG + 512], xmm0
    pxor xmm0, xmm0
    movdqa xmm0, [SP_REG + 512]
    jmp .L_finish

.L_op_73: /* MOVDQU_UNALN */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 3
    lea DX_REG, [SP_REG + 513]
    cmp eax, 0
    je .L_movdqu_go
    lea DX_REG, [SP_REG + 516]
    cmp eax, 1
    je .L_movdqu_go
    lea DX_REG, [SP_REG + 520]
    cmp eax, 2
    je .L_movdqu_go
    lea DX_REG, [SP_REG + 527]
.L_movdqu_go:
    movdqu [DX_REG], xmm0
    pxor xmm0, xmm0
    movdqu xmm0, [DX_REG]
    jmp .L_finish

.L_op_74: /* MOVSS_MOVSD (extra=0: reg movss, 1: mem movss, 2: reg movsd, 3: mem movsd) */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 3
    cmp eax, 0
    je .L_movss_reg
    cmp eax, 1
    je .L_movss_mem
    cmp eax, 2
    je .L_movsd_reg
    movsd qword ptr [SP_REG + 544], xmm1
    movsd xmm0, qword ptr [SP_REG + 544]
    jmp .L_finish
.L_movss_reg:
    movss xmm0, xmm1
    jmp .L_finish
.L_movss_mem:
    movss dword ptr [SP_REG + 544], xmm1
    movss xmm0, dword ptr [SP_REG + 544]
    jmp .L_finish
.L_movsd_reg:
    movsd xmm0, xmm1
    jmp .L_finish

.L_op_75: /* MOV_HALF (0:movlps, 1:movhps, 2:movlhps, 3:movhlps, 4:movlpd, 5:movhpd) */
    movzx eax, word ptr [TC_REG + 14]
    cmp eax, 0
    je .L_mh_lps
    cmp eax, 1
    je .L_mh_hps
    cmp eax, 2
    je .L_mh_lhps
    cmp eax, 3
    je .L_mh_hlps
    cmp eax, 4
    je .L_mh_lpd
    movhpd qword ptr [SP_REG + 544], xmm1
    movhpd xmm0, qword ptr [SP_REG + 544]
    jmp .L_finish
.L_mh_lps:
    movlps qword ptr [SP_REG + 544], xmm1
    movlps xmm0, qword ptr [SP_REG + 544]
    jmp .L_finish
.L_mh_hps:
    movhps qword ptr [SP_REG + 544], xmm1
    movhps xmm0, qword ptr [SP_REG + 544]
    jmp .L_finish
.L_mh_lhps:
    movlhps xmm0, xmm1
    jmp .L_finish
.L_mh_hlps:
    movhlps xmm0, xmm1
    jmp .L_finish
.L_mh_lpd:
    movlpd qword ptr [SP_REG + 544], xmm1
    movlpd xmm0, qword ptr [SP_REG + 544]
    jmp .L_finish

.L_op_76: /* MOVMSKPS */
    movmskps eax, xmm0
    mov dword ptr [RES_REG + 48], eax
    jmp .L_finish
.L_op_77: /* MOVMSKPD */
    movmskpd eax, xmm0
    mov dword ptr [RES_REG + 48], eax
    jmp .L_finish

/* ============================================================================
 * F. SSE2 128-bit Packed Integer Operations (ops 78..97)
 * ============================================================================ */
.L_op_78: /* PADDB */
    paddb xmm0, xmm1
    jmp .L_finish
.L_op_79: /* PADDW */
    paddw xmm0, xmm1
    jmp .L_finish
.L_op_80: /* PADDD */
    paddd xmm0, xmm1
    jmp .L_finish
.L_op_81: /* PADDQ */
    paddq xmm0, xmm1
    jmp .L_finish

.L_op_82: /* PADDS_SAT (0:paddsb, 1:paddsw, 2:paddusb, 3:paddusw) */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 3
    cmp eax, 0
    je .L_paddsb
    cmp eax, 1
    je .L_paddsw
    cmp eax, 2
    je .L_paddusb
    paddusw xmm0, xmm1
    jmp .L_finish
.L_paddsb:
    paddsb xmm0, xmm1
    jmp .L_finish
.L_paddsw:
    paddsw xmm0, xmm1
    jmp .L_finish
.L_paddusb:
    paddusb xmm0, xmm1
    jmp .L_finish

.L_op_83: /* PSUB_INT (0:psubb, 1:psubw, 2:psubd, 3:psubq) */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 3
    cmp eax, 0
    je .L_psubb
    cmp eax, 1
    je .L_psubw
    cmp eax, 2
    je .L_psubd
    psubq xmm0, xmm1
    jmp .L_finish
.L_psubb:
    psubb xmm0, xmm1
    jmp .L_finish
.L_psubw:
    psubw xmm0, xmm1
    jmp .L_finish
.L_psubd:
    psubd xmm0, xmm1
    jmp .L_finish

.L_op_84: /* PSUBS_SAT (0:psubsb, 1:psubsw, 2:psubusb, 3:psubusw) */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 3
    cmp eax, 0
    je .L_psubsb
    cmp eax, 1
    je .L_psubsw
    cmp eax, 2
    je .L_psubusb
    psubusw xmm0, xmm1
    jmp .L_finish
.L_psubsb:
    psubsb xmm0, xmm1
    jmp .L_finish
.L_psubsw:
    psubsw xmm0, xmm1
    jmp .L_finish
.L_psubusb:
    psubusb xmm0, xmm1
    jmp .L_finish

.L_op_85: /* PMUL_W (0:pmullw, 1:pmulhw, 2:pmulhuw) */
    movzx eax, word ptr [TC_REG + 14]
    cmp eax, 0
    je .L_pmullw
    cmp eax, 1
    je .L_pmulhw
    pmulhuw xmm0, xmm1
    jmp .L_finish
.L_pmullw:
    pmullw xmm0, xmm1
    jmp .L_finish
.L_pmulhw:
    pmulhw xmm0, xmm1
    jmp .L_finish

.L_op_86: /* PMULUDQ */
    pmuludq xmm0, xmm1
    jmp .L_finish
.L_op_87: /* PMADDWD */
    pmaddwd xmm0, xmm1
    jmp .L_finish
.L_op_88: /* PSADBW */
    psadbw xmm0, xmm1
    jmp .L_finish

.L_op_89: /* PAVG (0:pavgb, 1:pavgw) */
    movzx eax, word ptr [TC_REG + 14]
    test eax, 1
    jnz .L_pavgw
    pavgb xmm0, xmm1
    jmp .L_finish
.L_pavgw:
    pavgw xmm0, xmm1
    jmp .L_finish

.L_op_90: /* PMINMAX_INT (0:pminub, 1:pmaxub, 2:pminsw, 3:pmaxsw) */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 3
    cmp eax, 0
    je .L_pminub
    cmp eax, 1
    je .L_pmaxub
    cmp eax, 2
    je .L_pminsw
    pmaxsw xmm0, xmm1
    jmp .L_finish
.L_pminub:
    pminub xmm0, xmm1
    jmp .L_finish
.L_pmaxub:
    pmaxub xmm0, xmm1
    jmp .L_finish
.L_pminsw:
    pminsw xmm0, xmm1
    jmp .L_finish

.L_op_91: /* PCMP_INT (0:pcmpeqb, 1:pcmpeqw, 2:pcmpeqd, 3:pcmpgtb, 4:pcmpgtw, 5:pcmpgtd) */
    movzx eax, word ptr [TC_REG + 14]
    cmp eax, 0
    je .L_pcmpeqb
    cmp eax, 1
    je .L_pcmpeqw
    cmp eax, 2
    je .L_pcmpeqd
    cmp eax, 3
    je .L_pcmpgtb
    cmp eax, 4
    je .L_pcmpgtw
    pcmpgtd xmm0, xmm1
    jmp .L_finish
.L_pcmpeqb:
    pcmpeqb xmm0, xmm1
    jmp .L_finish
.L_pcmpeqw:
    pcmpeqw xmm0, xmm1
    jmp .L_finish
.L_pcmpeqd:
    pcmpeqd xmm0, xmm1
    jmp .L_finish
.L_pcmpgtb:
    pcmpgtb xmm0, xmm1
    jmp .L_finish
.L_pcmpgtw:
    pcmpgtw xmm0, xmm1
    jmp .L_finish

.L_op_92: /* PLOGIC_INT (0:pand, 1:pandn, 2:por, 3:pxor) */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 3
    cmp eax, 0
    je .L_pand
    cmp eax, 1
    je .L_pandn
    cmp eax, 2
    je .L_por
    pxor xmm0, xmm1
    jmp .L_finish
.L_pand:
    pand xmm0, xmm1
    jmp .L_finish
.L_pandn:
    pandn xmm0, xmm1
    jmp .L_finish
.L_por:
    por xmm0, xmm1
    jmp .L_finish

.L_op_93: /* PSHIFT_INT (0..2:psll w/d/q, 3..5:psrl w/d/q, 6..7:psra w/d, 8:pslldq, 9:psrldq) */
    movzx eax, word ptr [TC_REG + 14]
    cmp eax, 0
    je .L_psllw
    cmp eax, 1
    je .L_pslld
    cmp eax, 2
    je .L_psllq
    cmp eax, 3
    je .L_psrlw
    cmp eax, 4
    je .L_psrld
    cmp eax, 5
    je .L_psrlq
    cmp eax, 6
    je .L_psraw
    cmp eax, 7
    je .L_psrad
    cmp eax, 8
    je .L_pslldq
    psrldq xmm0, 5
    jmp .L_finish
.L_psllw:
    psllw xmm0, xmm1
    jmp .L_finish
.L_pslld:
    pslld xmm0, xmm1
    jmp .L_finish
.L_psllq:
    psllq xmm0, xmm1
    jmp .L_finish
.L_psrlw:
    psrlw xmm0, xmm1
    jmp .L_finish
.L_psrld:
    psrld xmm0, xmm1
    jmp .L_finish
.L_psrlq:
    psrlq xmm0, xmm1
    jmp .L_finish
.L_psraw:
    psraw xmm0, xmm1
    jmp .L_finish
.L_psrad:
    psrad xmm0, xmm1
    jmp .L_finish
.L_pslldq:
    pslldq xmm0, 3
    jmp .L_finish

.L_op_94: /* PACK_UNPCK (0..2:packsswb/uswb/ssdw, 3..6:punpckl bw/wd/dq/qdq, 7..10:punpckh bw/wd/dq/qdq) */
    movzx eax, word ptr [TC_REG + 14]
    cmp eax, 0
    je .L_packsswb
    cmp eax, 1
    je .L_packuswb
    cmp eax, 2
    je .L_packssdw
    cmp eax, 3
    je .L_punpcklbw
    cmp eax, 4
    je .L_punpcklwd
    cmp eax, 5
    je .L_punpckldq
    cmp eax, 6
    je .L_punpcklqdq
    cmp eax, 7
    je .L_punpckhbw
    cmp eax, 8
    je .L_punpckhwd
    cmp eax, 9
    je .L_punpckhdq
    punpckhqdq xmm0, xmm1
    jmp .L_finish
.L_packsswb:
    packsswb xmm0, xmm1
    jmp .L_finish
.L_packuswb:
    packuswb xmm0, xmm1
    jmp .L_finish
.L_packssdw:
    packssdw xmm0, xmm1
    jmp .L_finish
.L_punpcklbw:
    punpcklbw xmm0, xmm1
    jmp .L_finish
.L_punpcklwd:
    punpcklwd xmm0, xmm1
    jmp .L_finish
.L_punpckldq:
    punpckldq xmm0, xmm1
    jmp .L_finish
.L_punpcklqdq:
    punpcklqdq xmm0, xmm1
    jmp .L_finish
.L_punpckhbw:
    punpckhbw xmm0, xmm1
    jmp .L_finish
.L_punpckhwd:
    punpckhwd xmm0, xmm1
    jmp .L_finish
.L_punpckhdq:
    punpckhdq xmm0, xmm1
    jmp .L_finish

.L_op_95: /* PSHUF_INT (0:pshufd 0x1B, 1:pshufd 0xB1, 2:pshuflw 0x1B, 3:pshufhw 0x1B) */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 3
    cmp eax, 0
    je .L_pshufd_0
    cmp eax, 1
    je .L_pshufd_1
    cmp eax, 2
    je .L_pshuflw_0
    pshufhw xmm0, xmm0, 0x1B
    jmp .L_finish
.L_pshufd_0:
    pshufd xmm0, xmm0, 0x1B
    jmp .L_finish
.L_pshufd_1:
    pshufd xmm0, xmm0, 0xB1
    jmp .L_finish
.L_pshuflw_0:
    pshuflw xmm0, xmm0, 0x1B
    jmp .L_finish

.L_op_96: /* INT_XFER (0:movd, 1:movq, 2:pmovmskb, 3:pextrw, 4:pinsrw, 5:movq2dq, 6:movdq2q) */
    movzx eax, word ptr [TC_REG + 14]
    cmp eax, 0
    je .L_ix_movd
    cmp eax, 1
    je .L_ix_movq
    cmp eax, 2
    je .L_ix_pmovmskb
    cmp eax, 3
    je .L_ix_pextrw
    cmp eax, 5
    je .L_ix_movq2dq
    cmp eax, 6
    je .L_ix_movdq2q
    mov edx, dword ptr [TC_REG + 52]
    pinsrw xmm0, edx, 5
    mov edx, dword ptr [TC_REG + 56]
    pinsrw xmm0, edx, 2
    jmp .L_finish
.L_ix_movq2dq:
    movq mm0, qword ptr [TC_REG + 32]
    movq2dq xmm0, mm0
    jmp .L_mmx_emms_finish
.L_ix_movdq2q:
    movdq2q mm0, xmm0
    movq qword ptr [SP_REG + 544], mm0
    movq xmm1, qword ptr [SP_REG + 544]
    jmp .L_mmx_emms_finish
.L_ix_movd:
    movd eax, xmm0
    mov dword ptr [RES_REG + 48], eax
    mov edx, dword ptr [TC_REG + 52]
    movd xmm1, edx
    jmp .L_finish
.L_ix_movq:
    movq qword ptr [SP_REG + 544], xmm0
    movq xmm1, qword ptr [SP_REG + 544]
    jmp .L_finish
.L_ix_pmovmskb:
    pmovmskb eax, xmm0
    mov dword ptr [RES_REG + 48], eax
    jmp .L_finish
.L_ix_pextrw:
    pextrw eax, xmm0, 3
    shl eax, 16
    pextrw edx, xmm0, 6
    or eax, edx
    mov dword ptr [RES_REG + 48], eax
    jmp .L_finish

.L_op_97: /* ANDPD_XORPD (0:andpd, 1:andnpd, 2:orpd, 3:xorpd) */
    movzx eax, word ptr [TC_REG + 14]
    and eax, 3
    cmp eax, 0
    je .L_andpd
    cmp eax, 1
    je .L_andnpd
    cmp eax, 2
    je .L_orpd
    xorpd xmm0, xmm1
    jmp .L_finish
.L_andpd:
    andpd xmm0, xmm1
    jmp .L_finish
.L_andnpd:
    andnpd xmm0, xmm1
    jmp .L_finish
.L_orpd:
    orpd xmm0, xmm1
    jmp .L_finish

/* ============================================================================
 * G. MXCSR, Alignment/Exception Traps & Cross-Unit Sequences (ops 98..107)
 * ============================================================================ */
.L_op_98: /* SEQ_MXCSR_RT: FXSAVE mxcsr_mask -> mxcsr_mid; optional ldmxcsr mxcsr2 */
    mov dword ptr [SP_REG + 28], 0
    fxsave [SP_REG + 0]
    mov eax, dword ptr [SP_REG + 28]
    and eax, 0xFFFF
    mov dword ptr [RES_REG + 52], eax
    mov edx, dword ptr [TC_REG + 48]
    test edx, edx
    jz .L_finish
    ldmxcsr dword ptr [TC_REG + 48]
    jmp .L_finish

.L_op_99: /* SEQ_MXCSR_STICKY: divss sets sticky -> exact addss preserves; extra=1 clears via ldmxcsr */
    divss xmm0, xmm1
    stmxcsr dword ptr [RES_REG + 52]
    movzx eax, word ptr [TC_REG + 14]
    test eax, 1
    jz .L_sticky_keep
    ldmxcsr dword ptr [TC_REG + 48]
.L_sticky_keep:
    movdqa xmm2, xmm0
    addss xmm2, xmm2
    movdqa xmm1, xmm2
    jmp .L_finish

.L_op_100: /* SEQ_MXCSR_VS_X87CW: touch x87 with tc->x87_cw, then run SSE/SSE2 under tc->mxcsr */
    fld1
    fadd st(0), st(0)
    fstp st(0)
    movzx eax, word ptr [TC_REG + 14]
    cmp eax, 0
    je .L_vs_addps
    cmp eax, 1
    je .L_vs_mulps
    cmp eax, 2
    je .L_vs_addpd
    cmp eax, 3
    je .L_vs_mulpd
    cmp eax, 4
    je .L_vs_divsd
    cvtsd2si eax, xmm0
    mov dword ptr [RES_REG + 48], eax
    jmp .L_finish
.L_vs_addps:
    addps xmm0, xmm1
    jmp .L_finish
.L_vs_mulps:
    mulps xmm0, xmm1
    jmp .L_finish
.L_vs_addpd:
    addpd xmm0, xmm1
    jmp .L_finish
.L_vs_mulpd:
    mulpd xmm0, xmm1
    jmp .L_finish
.L_vs_divsd:
    divsd xmm0, xmm1
    jmp .L_finish

.L_op_101: /* SEQ_DAZ_FTZ: subnormal/underflow ops under DAZ/FTZ matrix */
    movzx eax, word ptr [TC_REG + 14]
    cmp eax, 0
    je .L_df_addps
    cmp eax, 1
    je .L_df_mulps
    cmp eax, 2
    je .L_df_addpd
    cmp eax, 3
    je .L_df_mulpd
    cmp eax, 4
    je .L_df_divss
    cmp eax, 5
    je .L_df_divsd
    cmp eax, 6
    je .L_df_sqrtps
    minps xmm0, xmm1
    jmp .L_finish
.L_df_addps:
    addps xmm0, xmm1
    jmp .L_finish
.L_df_mulps:
    mulps xmm0, xmm1
    jmp .L_finish
.L_df_addpd:
    addpd xmm0, xmm1
    jmp .L_finish
.L_df_mulpd:
    mulpd xmm0, xmm1
    jmp .L_finish
.L_df_divss:
    divss xmm0, xmm1
    jmp .L_finish
.L_df_divsd:
    divsd xmm0, xmm1
    jmp .L_finish
.L_df_sqrtps:
    sqrtps xmm0, xmm0
    jmp .L_finish

.L_op_102: /* SEQ_FAST_TRANS: fast(tc->mxcsr) -> slow(tc->mxcsr2) -> fast(tc->mxcsr) */
    movzx eax, word ptr [TC_REG + 14]
    test eax, 1
    jnz .L_ft_f64
    addps xmm0, xmm1
    stmxcsr dword ptr [RES_REG + 52]
    ldmxcsr dword ptr [TC_REG + 48]
    mulps xmm0, xmm1
    movdqa [SP_REG + 512], xmm0
    ldmxcsr dword ptr [TC_REG + 8]
    subps xmm0, xmm1
    movdqa xmm1, [SP_REG + 512]
    jmp .L_finish
.L_ft_f64:
    addpd xmm0, xmm1
    stmxcsr dword ptr [RES_REG + 52]
    ldmxcsr dword ptr [TC_REG + 48]
    mulpd xmm0, xmm1
    movdqa [SP_REG + 512], xmm0
    ldmxcsr dword ptr [TC_REG + 8]
    subpd xmm0, xmm1
    movdqa xmm1, [SP_REG + 512]
    jmp .L_finish

/* ---- Guarded #GP window (ops 103 & 104) ---- */
.L_op_103: /* SEQ_ALIGN_GP: unaligned MOVAPS/MOVAPD/MOVDQA/MOVNTPS/MOVNTPD/MOVNTDQ -> #GP */
    movzx eax, word ptr [TC_REG + 14]
    lea DX_REG, [SP_REG + 513]
    cmp eax, 0
    je .L_gp_movaps_ld
    cmp eax, 1
    je .L_gp_movaps_st
    cmp eax, 2
    je .L_gp_movapd_ld
    cmp eax, 3
    je .L_gp_movapd_st
    cmp eax, 4
    je .L_gp_movdqa_ld
    cmp eax, 5
    je .L_gp_movdqa_st_prep
    cmp eax, 6
    je .L_gp_movntps_st
    cmp eax, 7
    je .L_gp_movntpd_st
    jmp .L_gp_movntdq_st
.L_gp_movdqa_st_prep:
    lea DX_REG, [SP_REG + 520]
    jmp .L_gp_movdqa_st

.L_gp_begin:
.L_gp_movaps_ld:
    movaps xmm0, [DX_REG]
    jmp .L_finish
.L_gp_movaps_st:
    lea DX_REG, [SP_REG + 516]
    movaps [DX_REG], xmm0
    jmp .L_finish
.L_gp_movapd_ld:
    movapd xmm0, [DX_REG]
    jmp .L_finish
.L_gp_movapd_st:
    lea DX_REG, [SP_REG + 520]
    movapd [DX_REG], xmm0
    jmp .L_finish
.L_gp_movdqa_ld:
    movdqa xmm0, [DX_REG]
    jmp .L_finish
.L_gp_movdqa_st:
    movdqa [DX_REG], xmm0
    jmp .L_finish
.L_gp_movntps_st:
    lea DX_REG, [SP_REG + 516]
    movntps [DX_REG], xmm0
    jmp .L_finish
.L_gp_movntpd_st:
    lea DX_REG, [SP_REG + 520]
    movntpd [DX_REG], xmm0
    jmp .L_finish
.L_gp_movntdq_st:
    movntdq [DX_REG], xmm0
    jmp .L_finish

.L_op_104: /* SEQ_MXCSR_RES_GP: ldmxcsr with reserved high bits -> #GP */
    ldmxcsr dword ptr [TC_REG + 8]
    jmp .L_finish
.L_gp_end:

.L_gp_recover:
    mov byte ptr [RES_REG + 60], 1   /* SSE_FAULT_GP */
    jmp .L_finish

/* ---- Guarded #XM window (op 105) ---- */
.L_op_105: /* SEQ_UNMASKED_XM: unmasked SSE/SSE2 FP exception -> #XM */
    movzx eax, word ptr [TC_REG + 14]
    cmp eax, 0
    je .L_xm_divss
    cmp eax, 1
    je .L_xm_addss
    cmp eax, 2
    je .L_xm_mulss
    cmp eax, 3
    je .L_xm_divsd
    cmp eax, 4
    je .L_xm_mulsd
    jmp .L_xm_cvtss2si

.L_xm_begin:
.L_xm_divss:
    divss xmm0, xmm1
    jmp .L_finish
.L_xm_addss:
    addss xmm0, xmm1
    jmp .L_finish
.L_xm_mulss:
    mulss xmm0, xmm1
    jmp .L_finish
.L_xm_divsd:
    divsd xmm0, xmm1
    jmp .L_finish
.L_xm_mulsd:
    mulsd xmm0, xmm1
    jmp .L_finish
.L_xm_cvtss2si:
    cvtss2si eax, xmm0
    mov dword ptr [RES_REG + 48], eax
    jmp .L_finish
.L_xm_end:

.L_xm_recover:
    mov byte ptr [RES_REG + 60], 2   /* SSE_FAULT_XM */
    jmp .L_finish

/* ---- Guarded x87 #MF + SSE2 persistence sequence (op 106) ---- */
.L_op_106: /* SEQ_X87_MF_SSE2: SSE2 fast -> x87 #MF trap -> SSE2 fast */
    addpd xmm0, xmm1
    movdqa [SP_REG + 512], xmm0
    stmxcsr dword ptr [RES_REG + 52]
    /* Trigger pending unmasked x87 #MF (1.0 / 0.0 under tc->x87_cw) */
    fld1
    fldz
    fdiv st(1), st(0)
.L_mf_begin:
    fwait
.L_mf_end:
    jmp .L_op_106_after_mf
.L_mf_recover:
    mov byte ptr [RES_REG + 60], 3   /* SSE_FAULT_MF */
    fnstsw word ptr [RES_REG + 56]
    fnstcw word ptr [RES_REG + 58]
    fnclex
    fninit
.L_op_106_after_mf:
    /* Restore SSE2 operands and verify SSE2 fast path + MXCSR survive #MF */
    movdqa xmm0, [SP_REG + 512]
    movdqu xmm1, [TC_REG + 32]
    movzx eax, word ptr [TC_REG + 14]
    test eax, 1
    jz .L_op_106_no_reload
    ldmxcsr dword ptr [TC_REG + 48]
.L_op_106_no_reload:
    mulpd xmm0, xmm1
    addpd xmm0, xmm1
    movdqa xmm1, [SP_REG + 512]
    jmp .L_finish

.L_op_107: /* SEQ_FXSAVE_XMM: full xmm0..xmm7 + MXCSR fxsave/fxrstor verification */
    movdqa xmm2, xmm0
    pxor   xmm2, xmm1
    movdqa xmm3, xmm0
    paddd  xmm3, xmm1
    movdqa xmm4, xmm2
    paddd  xmm4, xmm1
    movdqa xmm5, xmm3
    pxor   xmm5, xmm0
    movdqa xmm6, xmm4
    paddd  xmm6, xmm0
    movdqa xmm7, xmm5
    pxor   xmm7, xmm1
    fxsave [SP_REG + 0]
    mov eax, dword ptr [SP_REG + 24]
    mov dword ptr [RES_REG + 52], eax   /* mxcsr_mid = saved FXSAVE MXCSR */
    /* Clobber xmm0..xmm7 and MXCSR */
    pxor xmm0, xmm0
    pxor xmm1, xmm1
    pxor xmm2, xmm2
    pxor xmm3, xmm3
    pxor xmm4, xmm4
    pxor xmm5, xmm5
    pxor xmm6, xmm6
    pxor xmm7, xmm7
    mov dword ptr [SP_REG + 552], 0x3F80
    ldmxcsr dword ptr [SP_REG + 552]
    /* Restore full state via FXRSTOR */
    fxrstor [SP_REG + 0]
    /* Fold xmm0..xmm7 into xmm0 & xmm1 to verify all 8 registers */
    pxor  xmm0, xmm2
    paddd xmm0, xmm4
    pxor  xmm0, xmm6
    pxor  xmm1, xmm3
    paddd xmm1, xmm5
    pxor  xmm1, xmm7
    jmp .L_finish

/* ============================================================================
 * H. Additional MMX/XMM Conversions, Non-Temporal/Masked Stores, Fences & Prefetch (108..116)
 * ============================================================================ */

.L_op_108: /* CVTTPS2PI (SSE1 truncated xmm0 -> mm0 -> xmm1[0..7]; MMX/EMMS verify) */
    cvttps2pi mm0, xmm0
    movq qword ptr [SP_REG + 544], mm0
    movq xmm1, qword ptr [SP_REG + 544]
    jmp .L_mmx_emms_finish

.L_op_109: /* CVTPI2PD (SSE2 mm0 -> xmm0 2xf64; MMX/EMMS verify) */
    movq mm0, qword ptr [TC_REG + 32]
    cvtpi2pd xmm0, mm0
    jmp .L_mmx_emms_finish

.L_op_110: /* CVTPD2PI (SSE2 rounded xmm0 -> mm0 -> xmm1[0..7]; MMX/EMMS verify) */
    cvtpd2pi mm0, xmm0
    movq qword ptr [SP_REG + 544], mm0
    movq xmm1, qword ptr [SP_REG + 544]
    jmp .L_mmx_emms_finish

.L_op_111: /* CVTTPD2PI (SSE2 truncated xmm0 -> mm0 -> xmm1[0..7]; MMX/EMMS verify) */
    cvttpd2pi mm0, xmm0
    movq qword ptr [SP_REG + 544], mm0
    movq xmm1, qword ptr [SP_REG + 544]
    jmp .L_mmx_emms_finish

.L_op_112: /* MOVNT (0:movntps, 1:movntpd, 2:movntdq, 3:movntq+EMMS, 4:movnti aln, 5:movnti +1) */
    movdqa [SP_REG + 512], xmm1
    movdqa [SP_REG + 528], xmm1
    movzx eax, word ptr [TC_REG + 14]
    cmp eax, 0
    je .L_nt_ps
    cmp eax, 1
    je .L_nt_pd
    cmp eax, 2
    je .L_nt_dq
    cmp eax, 3
    je .L_nt_q
    cmp eax, 4
    je .L_nt_i_aln
    mov edx, dword ptr [TC_REG + 52]
    movnti dword ptr [SP_REG + 513], edx
    jmp .L_nt_readback
.L_nt_ps:
    movntps [SP_REG + 512], xmm0
    jmp .L_nt_readback
.L_nt_pd:
    movntpd [SP_REG + 512], xmm0
    jmp .L_nt_readback
.L_nt_dq:
    movntdq [SP_REG + 512], xmm0
    jmp .L_nt_readback
.L_nt_q:
    movq mm0, qword ptr [TC_REG + 16]
    movntq qword ptr [SP_REG + 512], mm0
    movdqa xmm0, [SP_REG + 512]
    movdqa xmm1, [SP_REG + 528]
    jmp .L_mmx_emms_finish
.L_nt_i_aln:
    mov edx, dword ptr [TC_REG + 52]
    movnti dword ptr [SP_REG + 512], edx
.L_nt_readback:
    movdqa xmm0, [SP_REG + 512]
    movdqa xmm1, [SP_REG + 528]
    jmp .L_finish

.L_op_113: /* MASKMOVDQU (16B selective masked byte store to [DI_REG], aligned or +1/+3/+7) */
    mov eax, dword ptr [TC_REG + 56]
    mov dword ptr [SP_REG + 512], eax
    xor eax, 0x5A5A5A5A
    mov dword ptr [SP_REG + 516], eax
    add eax, 0x13579BDF
    mov dword ptr [SP_REG + 520], eax
    xor eax, 0xA5A5A5A5
    mov dword ptr [SP_REG + 524], eax
    add eax, 0x2468ACE0
    mov dword ptr [SP_REG + 528], eax
    xor eax, 0x3C3C3C3C
    mov dword ptr [SP_REG + 532], eax
    add eax, 0xFEDCBA98
    mov dword ptr [SP_REG + 536], eax
    xor eax, 0xC3C3C3C3
    mov dword ptr [SP_REG + 540], eax
    movzx eax, word ptr [TC_REG + 14]
    and eax, 3
    xor ecx, ecx
    cmp eax, 1
    je .L_mmdqu_o1
    cmp eax, 2
    je .L_mmdqu_o3
    cmp eax, 3
    je .L_mmdqu_o7
    jmp .L_mmdqu_go
.L_mmdqu_o1:
    mov ecx, 1
    jmp .L_mmdqu_go
.L_mmdqu_o3:
    mov ecx, 3
    jmp .L_mmdqu_go
.L_mmdqu_o7:
    mov ecx, 7
.L_mmdqu_go:
    mov BX_REG, DI_REG
    lea DI_REG, [SP_REG + 512]
    add DI_REG, CX_REG
    maskmovdqu xmm0, xmm1
    mov DI_REG, BX_REG
    movdqa xmm0, [SP_REG + 512]
    movdqa xmm1, [SP_REG + 528]
    jmp .L_finish

.L_op_114: /* MASKMOVQ (8B MMX selective masked byte store to [DI_REG], aligned or +1/+3/+7; MMX/EMMS verify) */
    mov eax, dword ptr [TC_REG + 56]
    mov dword ptr [SP_REG + 512], eax
    xor eax, 0x5A5A5A5A
    mov dword ptr [SP_REG + 516], eax
    add eax, 0x13579BDF
    mov dword ptr [SP_REG + 520], eax
    xor eax, 0xA5A5A5A5
    mov dword ptr [SP_REG + 524], eax
    add eax, 0x2468ACE0
    mov dword ptr [SP_REG + 528], eax
    xor eax, 0x3C3C3C3C
    mov dword ptr [SP_REG + 532], eax
    add eax, 0xFEDCBA98
    mov dword ptr [SP_REG + 536], eax
    xor eax, 0xC3C3C3C3
    mov dword ptr [SP_REG + 540], eax
    movzx eax, word ptr [TC_REG + 14]
    and eax, 3
    xor ecx, ecx
    cmp eax, 1
    je .L_mmq_o1
    cmp eax, 2
    je .L_mmq_o3
    cmp eax, 3
    je .L_mmq_o7
    jmp .L_mmq_go
.L_mmq_o1:
    mov ecx, 1
    jmp .L_mmq_go
.L_mmq_o3:
    mov ecx, 3
    jmp .L_mmq_go
.L_mmq_o7:
    mov ecx, 7
.L_mmq_go:
    movq mm0, qword ptr [TC_REG + 16]
    movq mm1, qword ptr [TC_REG + 32]
    mov BX_REG, DI_REG
    lea DI_REG, [SP_REG + 512]
    add DI_REG, CX_REG
    maskmovq mm0, mm1
    mov DI_REG, BX_REG
    movdqa xmm0, [SP_REG + 512]
    movdqa xmm1, [SP_REG + 528]
    jmp .L_mmx_emms_finish

.L_op_115: /* FENCE (0:sfence, 1:lfence, 2:mfence; store -> fence -> load coherence + EFLAGS/MXCSR check) */
    movdqa [SP_REG + 512], xmm0
    movzx ecx, word ptr [TC_REG + 14]
    cmp ecx, 0
    je .L_fence_sfence
    cmp ecx, 1
    je .L_fence_lfence
    mov eax, 0x7FFFFFFF
    add eax, 1
    mfence
    jmp .L_fence_done
.L_fence_sfence:
    mov eax, 0x7FFFFFFF
    add eax, 1
    sfence
    jmp .L_fence_done
.L_fence_lfence:
    mov eax, 0x7FFFFFFF
    add eax, 1
    lfence
.L_fence_done:
    PUSHF_OP
    POP_AX
    and eax, 0x08D5
    mov word ptr [RES_REG + 6], ax
    movdqa xmm1, [SP_REG + 512]
    jmp .L_finish

.L_op_116: /* PREFETCH (0:nta, 1:t0, 2:t1, 3:t2; extra2=0:aligned, 1:+3 unaligned, 2:NULL non-faulting) */
    movdqa [SP_REG + 512], xmm0
    mov eax, dword ptr [TC_REG + 56]
    cmp eax, 1
    je .L_pf_unaln
    cmp eax, 2
    je .L_pf_null
    lea DX_REG, [SP_REG + 512]
    jmp .L_pf_exec
.L_pf_unaln:
    lea DX_REG, [SP_REG + 515]
    jmp .L_pf_exec
.L_pf_null:
    xor edx, edx
.L_pf_exec:
    movzx ecx, word ptr [TC_REG + 14]
    and ecx, 3
    cmp ecx, 0
    je .L_pf_nta
    cmp ecx, 1
    je .L_pf_t0
    cmp ecx, 2
    je .L_pf_t1
    mov eax, 0x7FFFFFFF
    add eax, 1
    prefetcht2 byte ptr [DX_REG]
    jmp .L_pf_done
.L_pf_nta:
    mov eax, 0x7FFFFFFF
    add eax, 1
    prefetchnta byte ptr [DX_REG]
    jmp .L_pf_done
.L_pf_t0:
    mov eax, 0x7FFFFFFF
    add eax, 1
    prefetcht0 byte ptr [DX_REG]
    jmp .L_pf_done
.L_pf_t1:
    mov eax, 0x7FFFFFFF
    add eax, 1
    prefetcht1 byte ptr [DX_REG]
.L_pf_done:
    PUSHF_OP
    POP_AX
    and eax, 0x08D5
    mov word ptr [RES_REG + 6], ax
    jmp .L_finish

/* ============================================================================
 * I. Memory-Operand FP, Immediate Shifts, Self-Aliasing, XMM Cache Pressure
 *    & SSE1/SSE2 MMX Integer Instructions (ops 117..122)
 * ============================================================================ */
.L_op_117: /* MEM_FP_ARITH (extra 0..15: add/sub/mul/div ps/ss/pd/sd [mem]) */
    movdqa [SP_REG + 512], xmm1
    movzx ecx, word ptr [TC_REG + 14]
    and ecx, 15
    cmp ecx, 0
    je .L_mfa_0
    cmp ecx, 1
    je .L_mfa_1
    cmp ecx, 2
    je .L_mfa_2
    cmp ecx, 3
    je .L_mfa_3
    cmp ecx, 4
    je .L_mfa_4
    cmp ecx, 5
    je .L_mfa_5
    cmp ecx, 6
    je .L_mfa_6
    cmp ecx, 7
    je .L_mfa_7
    cmp ecx, 8
    je .L_mfa_8
    cmp ecx, 9
    je .L_mfa_9
    cmp ecx, 10
    je .L_mfa_10
    cmp ecx, 11
    je .L_mfa_11
    cmp ecx, 12
    je .L_mfa_12
    cmp ecx, 13
    je .L_mfa_13
    cmp ecx, 14
    je .L_mfa_14
    divsd xmm0, qword ptr [SP_REG + 512]
    jmp .L_finish
.L_mfa_0:  addps xmm0, [SP_REG + 512];           jmp .L_finish
.L_mfa_1:  subps xmm0, [SP_REG + 512];           jmp .L_finish
.L_mfa_2:  mulps xmm0, [SP_REG + 512];           jmp .L_finish
.L_mfa_3:  divps xmm0, [SP_REG + 512];           jmp .L_finish
.L_mfa_4:  addss xmm0, dword ptr [SP_REG + 512]; jmp .L_finish
.L_mfa_5:  subss xmm0, dword ptr [SP_REG + 512]; jmp .L_finish
.L_mfa_6:  mulss xmm0, dword ptr [SP_REG + 512]; jmp .L_finish
.L_mfa_7:  divss xmm0, dword ptr [SP_REG + 512]; jmp .L_finish
.L_mfa_8:  addpd xmm0, [SP_REG + 512];           jmp .L_finish
.L_mfa_9:  subpd xmm0, [SP_REG + 512];           jmp .L_finish
.L_mfa_10: mulpd xmm0, [SP_REG + 512];           jmp .L_finish
.L_mfa_11: divpd xmm0, [SP_REG + 512];           jmp .L_finish
.L_mfa_12: addsd xmm0, qword ptr [SP_REG + 512]; jmp .L_finish
.L_mfa_13: subsd xmm0, qword ptr [SP_REG + 512]; jmp .L_finish
.L_mfa_14: mulsd xmm0, qword ptr [SP_REG + 512]; jmp .L_finish

.L_op_118: /* MEM_FP_CMP (extra 0..7: min/max ps/pd [mem], comiss/ucomiss/comisd/ucomisd [mem]) */
    movdqa [SP_REG + 512], xmm1
    movzx ecx, word ptr [TC_REG + 14]
    and ecx, 7
    cmp ecx, 0
    je .L_mfc_0
    cmp ecx, 1
    je .L_mfc_1
    cmp ecx, 2
    je .L_mfc_2
    cmp ecx, 3
    je .L_mfc_3
    cmp ecx, 4
    je .L_mfc_4
    cmp ecx, 5
    je .L_mfc_5
    cmp ecx, 6
    je .L_mfc_6
    ucomisd xmm0, qword ptr [SP_REG + 512]
    jmp .L_mfc_eflags
.L_mfc_0: minps xmm0, [SP_REG + 512]; jmp .L_finish
.L_mfc_1: maxps xmm0, [SP_REG + 512]; jmp .L_finish
.L_mfc_2: minpd xmm0, [SP_REG + 512]; jmp .L_finish
.L_mfc_3: maxpd xmm0, [SP_REG + 512]; jmp .L_finish
.L_mfc_4: comiss  xmm0, dword ptr [SP_REG + 512]; jmp .L_mfc_eflags
.L_mfc_5: ucomiss xmm0, dword ptr [SP_REG + 512]; jmp .L_mfc_eflags
.L_mfc_6: comisd  xmm0, qword ptr [SP_REG + 512]
.L_mfc_eflags:
    PUSHF_OP
    POP_AX
    and eax, 0x08D5
    mov word ptr [RES_REG + 6], ax
    jmp .L_finish

.L_op_119: /* PSHIFT_IMM (extra 0..17: immediate packed shifts including >= element width) */
    movzx ecx, word ptr [TC_REG + 14]
    cmp ecx, 0
    je .L_psi_0
    cmp ecx, 1
    je .L_psi_1
    cmp ecx, 2
    je .L_psi_2
    cmp ecx, 3
    je .L_psi_3
    cmp ecx, 4
    je .L_psi_4
    cmp ecx, 5
    je .L_psi_5
    cmp ecx, 6
    je .L_psi_6
    cmp ecx, 7
    je .L_psi_7
    cmp ecx, 8
    je .L_psi_8
    cmp ecx, 9
    je .L_psi_9
    cmp ecx, 10
    je .L_psi_10
    cmp ecx, 11
    je .L_psi_11
    cmp ecx, 12
    je .L_psi_12
    cmp ecx, 13
    je .L_psi_13
    cmp ecx, 14
    je .L_psi_14
    cmp ecx, 15
    je .L_psi_15
    cmp ecx, 16
    je .L_psi_16
    psrldq xmm0, 16
    jmp .L_finish
.L_psi_0:  psllw  xmm0, 5;  jmp .L_finish
.L_psi_1:  psllw  xmm0, 16; jmp .L_finish
.L_psi_2:  pslld  xmm0, 7;  jmp .L_finish
.L_psi_3:  pslld  xmm0, 32; jmp .L_finish
.L_psi_4:  psllq  xmm0, 13; jmp .L_finish
.L_psi_5:  psllq  xmm0, 64; jmp .L_finish
.L_psi_6:  psrlw  xmm0, 5;  jmp .L_finish
.L_psi_7:  psrlw  xmm0, 16; jmp .L_finish
.L_psi_8:  psrld  xmm0, 7;  jmp .L_finish
.L_psi_9:  psrld  xmm0, 32; jmp .L_finish
.L_psi_10: psrlq  xmm0, 13; jmp .L_finish
.L_psi_11: psrlq  xmm0, 64; jmp .L_finish
.L_psi_12: psraw  xmm0, 5;  jmp .L_finish
.L_psi_13: psraw  xmm0, 16; jmp .L_finish
.L_psi_14: psrad  xmm0, 7;  jmp .L_finish
.L_psi_15: psrad  xmm0, 32; jmp .L_finish
.L_psi_16: pslldq xmm0, 16; jmp .L_finish

.L_op_120: /* SHUF_ALIAS_MEM (extra 0..11: self-alias & [mem] shufps/pshuf/punpck/pack) */
    movdqa [SP_REG + 512], xmm1
    movzx ecx, word ptr [TC_REG + 14]
    cmp ecx, 0
    je .L_sam_0
    cmp ecx, 1
    je .L_sam_1
    cmp ecx, 2
    je .L_sam_2
    cmp ecx, 3
    je .L_sam_3
    cmp ecx, 4
    je .L_sam_4
    cmp ecx, 5
    je .L_sam_5
    cmp ecx, 6
    je .L_sam_6
    cmp ecx, 7
    je .L_sam_7
    cmp ecx, 8
    je .L_sam_8
    cmp ecx, 9
    je .L_sam_9
    cmp ecx, 10
    je .L_sam_10
    packuswb xmm0, [SP_REG + 512]
    jmp .L_finish
.L_sam_0:  shufps    xmm0, xmm0, 0x00;         jmp .L_finish
.L_sam_1:  shufps    xmm0, xmm0, 0x1B;         jmp .L_finish
.L_sam_2:  shufps    xmm0, xmm0, 0xB1;         jmp .L_finish
.L_sam_3:  shufps    xmm0, [SP_REG + 512], 0x8D; jmp .L_finish
.L_sam_4:  pshufd    xmm0, xmm0, 0x4E;         jmp .L_finish
.L_sam_5:  pshufd    xmm0, [SP_REG + 512], 0xB1; jmp .L_finish
.L_sam_6:  pshuflw   xmm0, xmm0, 0x1B;         jmp .L_finish
.L_sam_7:  pshufhw   xmm0, xmm0, 0xE1;         jmp .L_finish
.L_sam_8:  punpckldq xmm0, xmm0;               jmp .L_finish
.L_sam_9:  punpckhdq xmm0, xmm0;               jmp .L_finish
.L_sam_10: packssdw  xmm0, xmm0;               jmp .L_finish

.L_op_121: /* SEQ_XMM_CACHE_PRESSURE (extra 0..1: straight-line 8-reg xmm0..xmm7 pressure & barrier chain) */
    test word ptr [TC_REG + 14], 1
    jnz .L_xcp_barriers
    /* Mode 0: pure cached integer/shuffle ops across all 8 IA-32 XMM registers */
    movdqa xmm2, xmm0
    paddd xmm2, xmm1
    movdqa xmm3, xmm0
    psubd xmm3, xmm1
    movdqa xmm4, xmm0
    pxor xmm4, xmm1
    movdqa xmm5, xmm2
    punpckldq xmm5, xmm3
    movdqa xmm6, xmm3
    punpckhdq xmm6, xmm4
    movdqa xmm7, xmm5
    packssdw xmm7, xmm6
    pshufd xmm2, xmm2, 0xB1
    psrld xmm3, 3
    pcmpeqd xmm4, xmm5
    pcmpgtd xmm5, xmm6
    pmullw xmm6, xmm7
    por xmm2, xmm4
    pand xmm3, xmm5
    shufps xmm0, xmm7, 0x8D
    paddd xmm0, xmm2
    pxor xmm0, xmm3
    psubd xmm1, xmm6
    paddd xmm1, xmm7
    jmp .L_finish
.L_xcp_barriers:
    /* Mode 1: cached integer chain interleaved with memory, FP, and GPR barriers */
    movdqa xmm2, xmm0
    paddd xmm2, xmm1
    movdqa xmm3, xmm1
    pxor xmm3, xmm2
    movdqa xmm4, xmm2
    punpckldq xmm4, xmm3
    movdqa xmm5, xmm3
    punpckhdq xmm5, xmm2
    movdqa xmm6, xmm4
    packuswb xmm6, xmm5
    movdqa xmm7, xmm5
    pshufd xmm7, xmm7, 0x4E
    movdqa [SP_REG + 512], xmm6
    addps xmm0, xmm1
    paddd xmm2, xmm7
    movd eax, xmm2
    movd xmm3, eax
    mulps xmm0, xmm1
    pxor xmm0, [SP_REG + 512]
    paddd xmm1, xmm3
    pxor xmm1, xmm7
    jmp .L_finish

.L_op_122: /* MMX_SSE_INT (extra 0..15: SSE1/SSE2 64-bit MMX integer ops incl. PSHUFW + EMMS verify) */
    movq mm0, qword ptr [TC_REG + 16]
    movq mm1, qword ptr [TC_REG + 32]
    movzx ecx, word ptr [TC_REG + 14]
    and ecx, 15
    cmp ecx, 0
    je .L_mmi_0
    cmp ecx, 1
    je .L_mmi_1
    cmp ecx, 2
    je .L_mmi_2
    cmp ecx, 3
    je .L_mmi_3
    cmp ecx, 4
    je .L_mmi_4
    cmp ecx, 5
    je .L_mmi_5
    cmp ecx, 6
    je .L_mmi_6
    cmp ecx, 7
    je .L_mmi_7
    cmp ecx, 8
    je .L_mmi_8
    cmp ecx, 9
    je .L_mmi_9
    cmp ecx, 10
    je .L_mmi_10
    cmp ecx, 11
    je .L_mmi_11
    cmp ecx, 12
    je .L_mmi_12
    cmp ecx, 13
    je .L_mmi_13
    cmp ecx, 14
    je .L_mmi_14
    mov edx, dword ptr [TC_REG + 52]
    pinsrw mm0, edx, 1
    jmp .L_mmi_done
.L_mmi_0:  pshufw  mm0, mm1, 0x1B; jmp .L_mmi_done
.L_mmi_1:  pshufw  mm0, mm0, 0xB1; jmp .L_mmi_done
.L_mmi_2:  pavgb   mm0, mm1;       jmp .L_mmi_done
.L_mmi_3:  pavgw   mm0, mm1;       jmp .L_mmi_done
.L_mmi_4:  pminub  mm0, mm1;       jmp .L_mmi_done
.L_mmi_5:  pmaxub  mm0, mm1;       jmp .L_mmi_done
.L_mmi_6:  pminsw  mm0, mm1;       jmp .L_mmi_done
.L_mmi_7:  pmaxsw  mm0, mm1;       jmp .L_mmi_done
.L_mmi_8:  pmulhuw mm0, mm1;       jmp .L_mmi_done
.L_mmi_9:  psadbw  mm0, mm1;       jmp .L_mmi_done
.L_mmi_10: paddq   mm0, mm1;       jmp .L_mmi_done
.L_mmi_11: psubq   mm0, mm1;       jmp .L_mmi_done
.L_mmi_12: pmuludq mm0, mm1;       jmp .L_mmi_done
.L_mmi_13:
    pmovmskb eax, mm0
    movd xmm1, eax
    jmp .L_mmi_done
.L_mmi_14:
    pextrw eax, mm0, 2
    movd xmm1, eax
.L_mmi_done:
    movq qword ptr [SP_REG + 544], mm0
    movq xmm0, qword ptr [SP_REG + 544]
    jmp .L_mmx_emms_finish

/* Shared MMX state + EMMS cleanup verification tail:
 * Packs gpr_out = ftw_mmx[7:0] | (ftw_after_emms[7:0] << 8) | ((x87_sw & 0x387F) << 16).
 * Expected architectural value on clean MMX -> EMMS -> x87: 0x000000FF. */
.L_mmx_emms_finish:
    fxsave [SP_REG + 0]
    movzx ecx, byte ptr [SP_REG + 4]
    emms
    fxsave [SP_REG + 0]
    movzx edx, byte ptr [SP_REG + 4]
    shl edx, 8
    or ecx, edx
    fld1
    fadd st(0), st(0)
    fstp st(0)
    fnstsw ax
    and eax, 0x387F
    shl eax, 16
    or eax, ecx
    mov dword ptr [RES_REG + 48], eax
    jmp .L_finish

.L_op_123: /* XMM_CACHE_ALL_OPS (extra 0..3): exhaustive xmm0..xmm7 cache eviction & barrier chains */
    pshufd xmm2, xmm0, 0x1B
    pshufd xmm3, xmm1, 0x4E
    movdqa xmm4, xmm0
    pxor   xmm4, xmm3
    movdqa xmm5, xmm1
    paddd  xmm5, xmm2
    movdqa xmm6, xmm2
    psubd  xmm6, xmm1
    movdqa xmm7, xmm3
    por    xmm7, xmm0
    movzx ecx, word ptr [TC_REG + 14]
    and ecx, 3
    cmp ecx, 0
    je .L_s123_m0
    cmp ecx, 1
    je .L_s123_m1
    cmp ecx, 2
    je .L_s123_m2
    /* mode 3: FP arithmetic + shuffles across all 8 regs */
    addps  xmm0, xmm4
    mulps  xmm1, xmm5
    subps  xmm2, xmm6
    addps  xmm3, xmm7
    shufps xmm4, xmm2, 0x8D
    shufps xmm5, xmm3, 0x27
    mulps  xmm6, xmm0
    addps  xmm7, xmm1
    xorps  xmm0, xmm6
    xorps  xmm0, xmm4
    xorps  xmm1, xmm7
    xorps  xmm1, xmm5
    jmp .L_finish
.L_s123_m0:
    /* mode 0: integer ALU + shifts + pack/unpack across xmm0..xmm7 */
    paddb  xmm0, xmm4
    paddw  xmm1, xmm5
    paddd  xmm2, xmm6
    paddq  xmm3, xmm7
    psubd  xmm4, xmm2
    pmullw xmm5, xmm1
    pslld  xmm6, 3
    psrld  xmm7, 5
    punpckldq xmm0, xmm6
    punpckhdq xmm1, xmm7
    pxor   xmm0, xmm4
    pxor   xmm0, xmm2
    pxor   xmm1, xmm5
    pxor   xmm1, xmm3
    jmp .L_finish
.L_s123_m1:
    /* mode 1: 8-reg xmm_cache eviction across MMX barrier + EMMS */
    paddd  xmm0, xmm7
    psubd  xmm1, xmm6
    pshufd xmm4, xmm2, 0x39
    pshufd xmm5, xmm3, 0xC6
    movdq2q mm0, xmm4
    movdq2q mm1, xmm5
    pmulhw mm0, mm1
    movq2dq xmm6, mm0
    emms
    pxor   xmm0, xmm6
    paddd  xmm0, xmm4
    pxor   xmm1, xmm7
    paddd  xmm1, xmm5
    jmp .L_finish
.L_s123_m2:
    /* mode 2: 8-reg xmm_cache eviction across memory + x87 barrier */
    movdqa [SP_REG + 512], xmm6
    pshufd xmm6, xmm7, 0xB1
    paddq  xmm4, xmm5
    fld1
    fadd st(0), st(0)
    fstp st(0)
    pxor   xmm0, [SP_REG + 512]
    paddd  xmm0, xmm4
    pxor   xmm1, xmm6
    paddd  xmm1, xmm7
    jmp .L_finish

.L_op_124: /* SCALAR_UPPER_PRESERVE (extra 0..15): upper-lane [127:32]/[127:64] preservation */
    movzx ecx, word ptr [TC_REG + 14]
    and ecx, 15
    cmp ecx, 0
    je .L_s124_0
    cmp ecx, 1
    je .L_s124_1
    cmp ecx, 2
    je .L_s124_2
    cmp ecx, 3
    je .L_s124_3
    cmp ecx, 4
    je .L_s124_4
    cmp ecx, 5
    je .L_s124_5
    cmp ecx, 6
    je .L_s124_6
    cmp ecx, 7
    je .L_s124_7
    cmp ecx, 8
    je .L_s124_8
    cmp ecx, 9
    je .L_s124_9
    cmp ecx, 10
    je .L_s124_10
    cmp ecx, 11
    je .L_s124_11
    cmp ecx, 12
    je .L_s124_12
    cmp ecx, 13
    je .L_s124_13
    cmp ecx, 14
    je .L_s124_14
    cvtss2sd xmm0, xmm1
    jmp .L_finish
.L_s124_0:  addss  xmm0, xmm1; jmp .L_finish
.L_s124_1:  subss  xmm0, xmm1; jmp .L_finish
.L_s124_2:  mulss  xmm0, xmm1; jmp .L_finish
.L_s124_3:  divss  xmm0, xmm1; jmp .L_finish
.L_s124_4:  sqrtss xmm0, xmm1; jmp .L_finish
.L_s124_5:  minss  xmm0, xmm1; jmp .L_finish
.L_s124_6:  maxss  xmm0, xmm1; jmp .L_finish
.L_s124_7:  movss  xmm0, xmm1; jmp .L_finish
.L_s124_8:  addsd  xmm0, xmm1; jmp .L_finish
.L_s124_9:  subsd  xmm0, xmm1; jmp .L_finish
.L_s124_10: mulsd  xmm0, xmm1; jmp .L_finish
.L_s124_11: divsd  xmm0, xmm1; jmp .L_finish
.L_s124_12: sqrtsd xmm0, xmm1; jmp .L_finish
.L_s124_13: minsd  xmm0, xmm1; jmp .L_finish
.L_s124_14: maxsd  xmm0, xmm1; jmp .L_finish

.L_op_125: /* UNALIGNED_MEM_OPS (extra 0..15): unaligned +1/+3/+5/+7 load/store roundtrips */
    movdqa [SP_REG + 512], xmm0
    movdqa [SP_REG + 528], xmm1
    movzx ecx, word ptr [TC_REG + 14]
    and ecx, 15
    cmp ecx, 0
    je .L_s125_0
    cmp ecx, 1
    je .L_s125_1
    cmp ecx, 2
    je .L_s125_2
    cmp ecx, 3
    je .L_s125_3
    cmp ecx, 4
    je .L_s125_4
    cmp ecx, 5
    je .L_s125_5
    cmp ecx, 6
    je .L_s125_6
    cmp ecx, 7
    je .L_s125_7
    cmp ecx, 8
    je .L_s125_8
    cmp ecx, 9
    je .L_s125_9
    cmp ecx, 10
    je .L_s125_10
    cmp ecx, 11
    je .L_s125_11
    cmp ecx, 12
    je .L_s125_12
    cmp ecx, 13
    je .L_s125_13
    cmp ecx, 14
    je .L_s125_14
    movdqu [SP_REG + 519], xmm1
    movdqu xmm0, [SP_REG + 519]
    movdqu [SP_REG + 513], xmm0
    movdqu xmm1, [SP_REG + 513]
    jmp .L_finish
.L_s125_0:
    movups [SP_REG + 513], xmm0
    pxor xmm0, xmm0
    movups xmm0, [SP_REG + 513]
    jmp .L_finish
.L_s125_1:
    movupd [SP_REG + 515], xmm0
    pxor xmm0, xmm0
    movupd xmm0, [SP_REG + 515]
    jmp .L_finish
.L_s125_2:
    movdqu [SP_REG + 517], xmm0
    pxor xmm0, xmm0
    movdqu xmm0, [SP_REG + 517]
    jmp .L_finish
.L_s125_3:
    movdqu [SP_REG + 519], xmm1
    movups xmm0, [SP_REG + 519]
    jmp .L_finish
.L_s125_4:
    movss dword ptr [SP_REG + 513], xmm0
    movss xmm1, dword ptr [SP_REG + 513]
    jmp .L_finish
.L_s125_5:
    movsd qword ptr [SP_REG + 515], xmm0
    movsd xmm1, qword ptr [SP_REG + 515]
    jmp .L_finish
.L_s125_6:
    movlps qword ptr [SP_REG + 513], xmm0
    movlps xmm1, qword ptr [SP_REG + 513]
    jmp .L_finish
.L_s125_7:
    movhps qword ptr [SP_REG + 515], xmm0
    movhps xmm1, qword ptr [SP_REG + 515]
    jmp .L_finish
.L_s125_8:
    movlpd qword ptr [SP_REG + 517], xmm0
    movlpd xmm1, qword ptr [SP_REG + 517]
    jmp .L_finish
.L_s125_9:
    movhpd qword ptr [SP_REG + 519], xmm0
    movhpd xmm1, qword ptr [SP_REG + 519]
    jmp .L_finish
.L_s125_10:
    movq qword ptr [SP_REG + 513], xmm0
    movq xmm1, qword ptr [SP_REG + 513]
    jmp .L_finish
.L_s125_11:
    movd dword ptr [SP_REG + 515], xmm0
    movd xmm1, dword ptr [SP_REG + 515]
    jmp .L_finish
.L_s125_12:
    movups xmm0, [SP_REG + 517]
    jmp .L_finish
.L_s125_13:
    movdqu [SP_REG + 515], xmm0
    movlps xmm1, qword ptr [SP_REG + 515]
    movhps xmm1, qword ptr [SP_REG + 523]
    jmp .L_finish
.L_s125_14:
    movdqu [SP_REG + 517], xmm0
    movlpd xmm1, qword ptr [SP_REG + 517]
    movhpd xmm1, qword ptr [SP_REG + 525]
    jmp .L_finish

.L_finish:
    stmxcsr dword ptr [RES_REG + 12]
    movdqu [RES_REG + 16], xmm0
    movdqu [RES_REG + 32], xmm1
    /* Capture x87 SW/CW unless op 106 already captured them at #MF */
    movzx eax, word ptr [RES_REG + 58]
    test eax, eax
    jnz .L_epilogue
    fnstsw word ptr [RES_REG + 56]
    fnstcw word ptr [RES_REG + 58]
    jmp .L_epilogue

.L_invalid_op:
    mov byte ptr [RES_REG + 60], 255

.L_epilogue:
    fninit
    fldcw word ptr [SP_REG + 596]
    ldmxcsr dword ptr [SP_REG + 592]
#if defined(__x86_64__)
#  if defined(_WIN32) || defined(__CYGWIN__)
    movdqa xmm6, [rsp + 560]
    movdqa xmm7, [rsp + 576]
#  endif
    mov rsp, rbp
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
.size SSE_SYM, .-SSE_SYM
#endif

/* PIC-safe relative jump table (0 relocations on IA-32 and x86-64) */
.balign 4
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

/*
 * PIC-safe (0-relocation) accessor returning all 3 guarded fault windows
 * (#GP, #XM, #MF) so the C signal/VEH handler only catches intentional traps.
 */
.globl SSE_TRAP_SYM
#if !defined(_WIN32) && !defined(__CYGWIN__)
.type SSE_TRAP_SYM, @function
#endif
SSE_TRAP_SYM:
#if defined(__x86_64__)
#  if defined(_WIN32) || defined(__CYGWIN__)
    mov rdx, rcx
#  else
    mov rdx, rdi
#  endif
    lea rax, [rip + .L_gp_begin]
    mov [rdx + 0], rax
    lea rax, [rip + .L_gp_end]
    mov [rdx + 8], rax
    lea rax, [rip + .L_gp_recover]
    mov [rdx + 16], rax
    lea rax, [rip + .L_xm_begin]
    mov [rdx + 24], rax
    lea rax, [rip + .L_xm_end]
    mov [rdx + 32], rax
    lea rax, [rip + .L_xm_recover]
    mov [rdx + 40], rax
    lea rax, [rip + .L_mf_begin]
    mov [rdx + 48], rax
    lea rax, [rip + .L_mf_end]
    mov [rdx + 56], rax
    lea rax, [rip + .L_mf_recover]
    mov [rdx + 64], rax
    ret
#elif defined(__i386__)
    call .L_trap_pc
.L_trap_pc:
    pop eax
    mov ecx, dword ptr [esp + 4]
    lea edx, [eax + (.L_gp_begin - .L_trap_pc)]
    mov dword ptr [ecx + 0], edx
    lea edx, [eax + (.L_gp_end - .L_trap_pc)]
    mov dword ptr [ecx + 4], edx
    lea edx, [eax + (.L_gp_recover - .L_trap_pc)]
    mov dword ptr [ecx + 8], edx
    lea edx, [eax + (.L_xm_begin - .L_trap_pc)]
    mov dword ptr [ecx + 12], edx
    lea edx, [eax + (.L_xm_end - .L_trap_pc)]
    mov dword ptr [ecx + 16], edx
    lea edx, [eax + (.L_xm_recover - .L_trap_pc)]
    mov dword ptr [ecx + 20], edx
    lea edx, [eax + (.L_mf_begin - .L_trap_pc)]
    mov dword ptr [ecx + 24], edx
    lea edx, [eax + (.L_mf_end - .L_trap_pc)]
    mov dword ptr [ecx + 28], edx
    lea edx, [eax + (.L_mf_recover - .L_trap_pc)]
    mov dword ptr [ecx + 32], edx
    ret
#endif
#if !defined(_WIN32) && !defined(__CYGWIN__)
.size SSE_TRAP_SYM, .-SSE_TRAP_SYM
.section .note.GNU-stack,"",@progbits
#endif
