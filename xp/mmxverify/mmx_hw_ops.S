/*
 * Y2KBox Stage 1 Native MMX/SSE1-MMX/SSE2-MMX Execution Kernel
 *
 * Signature:
 *   void mmx_hw_exec_case(const MmxTestCase *tc, MmxTestResult *res);
 *
 * Supports:
 *   - Linux / POSIX x86-64 (System V AMD64 ABI: rdi=tc, rsi=res)
 *   - Windows x86-64       (Win64 ABI: rcx=tc, rdx=res; saves xmm6..xmm15)
 *   - 32-bit IA-32         (cdecl, PIC-safe with 0 relocations for P4 Northwood)
 *
 * Strictly Pentium 4 Northwood ISA (MMX + SSE + SSE2 only; ZERO SSE3+/AVX/FISTTP).
 * Every operation mirrors xp/mmxverify/mmx_guest.asm instruction-for-instruction.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

.intel_syntax noprefix

#if defined(__x86_64__)
#  define R_TC   r12
#  define R_RES  r13
#  define R_FRM  r14
#  define R_AX   rax
#  define R_CX   rcx
#  define R_DX   rdx
#  define R_DI   rdi
#  define R_SI   rsi
#  define PTR_SZ 8
#elif defined(__i386__)
#  define R_TC   esi
#  define R_RES  ebx
#  define R_FRM  ebp
#  define R_AX   eax
#  define R_CX   ecx
#  define R_DX   edx
#  define R_DI   edi
#  define R_SI   esi
#  define PTR_SZ 4
#else
#  error "mmx_hw_ops.S requires x86-64 or i386"
#endif

/* Local 16-byte aligned scratch frame off R_FRM:
 *   0..511   : FXSAVE area (512 bytes, 16-byte aligned)
 *   512..543 : FNSTENV area (28 bytes)
 *   544..547 : temp u32 (mxcsr / fistp / ftw)
 *   548..551 : host MXCSR save
 *   552..555 : host x87 CW save
 *   556..559 : scratch u32 (emms_check accumulator)
 *   560..575 : 16-byte aligned copy of mem_in
 *   576..735 : Win64 XMM6..XMM15 save (10 * 16 = 160 bytes)
 * Total frame = 752 bytes (multiple of 16)
 */
#define FRM_FXSAVE   0
#define FRM_FNSTENV  512
#define FRM_TMP32    544
#define FRM_HMXCSR   548
#define FRM_HCW      552
#define FRM_EMMS     556
#define FRM_MEMIN    560
#define FRM_XMM6     576
#define FRM_SIZE     752

/* MmxTestCase offsets */
#define TC_CASE_ID   0
#define TC_OP_ID     4
#define TC_EXTRA     6
#define TC_FLAGS     8
#define TC_X87_CW    10
#define TC_MXCSR     12
#define TC_MM0       16
#define TC_MM1       24
#define TC_MM2       32
#define TC_MM3       40
#define TC_XMM0      48
#define TC_XMM1      64
#define TC_MEM_IN    80
#define TC_GPR_IN    96
#define TC_EXTRA2    100
#define TC_PRELOAD   104

/* MmxTestResult offsets */
#define RES_CASE_ID  0
#define RES_OP_ID    4
#define RES_CW       6
#define RES_SW       8
#define RES_TW       10
#define RES_FTW      12
#define RES_TOP      13
#define RES_FAULTED  14
#define RES_FLAGS    15
#define RES_MX_PRE   16
#define RES_MX_POST  20
#define RES_GPR_OUT  24
#define RES_EMMS     28
#define RES_ST0      32
#define RES_XMM0     112
#define RES_MEM_OUT  240

#if defined(__APPLE__) || (defined(_WIN32) && defined(__i386__))
#  define MMX_SYM _mmx_hw_exec_case
#else
#  define MMX_SYM mmx_hw_exec_case
#endif

/* Helper macro for standard 3-submode binary MMX ops: extra 0=reg, 1=[m64], 2=self */
.macro MMX_BIN_OP lbl, insn
\lbl:
    cmp edx, 1
    je \lbl\()_mem
    cmp edx, 2
    je \lbl\()_self
    \insn mm0, mm1
    jmp .L_capture
\lbl\()_mem:
    \insn mm0, qword ptr [R_FRM + FRM_MEMIN]
    jmp .L_capture
\lbl\()_self:
    \insn mm0, mm0
    jmp .L_capture
.endm

/* Helper macro for 3-submode PUNPCKL* ops where memory operand is strictly 32-bit! */
.macro MMX_PUNPCKL_OP lbl, insn
\lbl:
    cmp edx, 1
    je \lbl\()_mem
    cmp edx, 2
    je \lbl\()_self
    \insn mm0, mm1
    jmp .L_capture
\lbl\()_mem:
    \insn mm0, dword ptr [R_FRM + FRM_MEMIN]
    jmp .L_capture
\lbl\()_self:
    \insn mm0, mm0
    jmp .L_capture
.endm

/* Helper macro for 8-submode packed shift ops: 0=reg, 1=[m64], 2..7=imm8(0,1,7,15,31,64) */
.macro MMX_SHIFT_OP lbl, insn
\lbl:
    cmp edx, 0
    je \lbl\()_r
    cmp edx, 1
    je \lbl\()_m
    cmp edx, 2
    je \lbl\()_i0
    cmp edx, 3
    je \lbl\()_i1
    cmp edx, 4
    je \lbl\()_i7
    cmp edx, 5
    je \lbl\()_i15
    cmp edx, 6
    je \lbl\()_i31
    \insn mm0, 64
    jmp .L_capture
\lbl\()_r:
    \insn mm0, mm1
    jmp .L_capture
\lbl\()_m:
    \insn mm0, qword ptr [R_FRM + FRM_MEMIN]
    jmp .L_capture
\lbl\()_i0:
    \insn mm0, 0
    jmp .L_capture
\lbl\()_i1:
    \insn mm0, 1
    jmp .L_capture
\lbl\()_i7:
    \insn mm0, 7
    jmp .L_capture
\lbl\()_i15:
    \insn mm0, 15
    jmp .L_capture
\lbl\()_i31:
    \insn mm0, 31
    jmp .L_capture
.endm

.text
.globl MMX_SYM
#if !defined(_WIN32) && !defined(__CYGWIN__) && !defined(__APPLE__)
.type MMX_SYM, @function
#endif
.p2align 4
MMX_SYM:
#if defined(__x86_64__)
    push rbp
    mov rbp, rsp
    push rbx
    push r12
    push r13
    push r14
    push r15
#  if defined(_WIN32) || defined(__CYGWIN__)
    push rdi
    push rsi
    mov R_TC, rcx
    mov R_RES, rdx
#  else
    mov R_TC, rdi
    mov R_RES, rsi
#  endif
    sub rsp, FRM_SIZE + 32
    mov R_FRM, rsp
    and R_FRM, -16
#  if defined(_WIN32) || defined(__CYGWIN__)
    movdqa [R_FRM + FRM_XMM6 +  0], xmm6
    movdqa [R_FRM + FRM_XMM6 + 16], xmm7
    movdqa [R_FRM + FRM_XMM6 + 32], xmm8
    movdqa [R_FRM + FRM_XMM6 + 48], xmm9
    movdqa [R_FRM + FRM_XMM6 + 64], xmm10
    movdqa [R_FRM + FRM_XMM6 + 80], xmm11
    movdqa [R_FRM + FRM_XMM6 + 96], xmm12
    movdqa [R_FRM + FRM_XMM6 +112], xmm13
    movdqa [R_FRM + FRM_XMM6 +128], xmm14
    movdqa [R_FRM + FRM_XMM6 +144], xmm15
#  endif
#else /* __i386__ */
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    mov R_TC,  dword ptr [ebp + 8]
    mov R_RES, dword ptr [ebp + 12]
    /* Save old ebp on stack, then allocate aligned frame in R_FRM(ebp) */
    sub esp, FRM_SIZE + 32
    mov eax, esp
    and eax, -16
    mov R_FRM, eax
#endif

    /* Save host MXCSR and x87 CW */
    stmxcsr dword ptr [R_FRM + FRM_HMXCSR]
    fnstcw  word  ptr [R_FRM + FRM_HCW]

    /* Zero 256-byte MmxTestResult */
    xor eax, eax
    mov ecx, 64
    mov R_DI, R_RES
.L_zero_res:
    mov dword ptr [R_DI], eax
    add R_DI, 4
    dec ecx
    jnz .L_zero_res

    /* Copy header fields and initialize mem_out = mem_in (16 bytes) */
    mov eax, dword ptr [R_TC + TC_CASE_ID]
    mov dword ptr [R_RES + RES_CASE_ID], eax
    mov ax, word ptr [R_TC + TC_OP_ID]
    mov word ptr [R_RES + RES_OP_ID], ax

    movdqu xmm0, xmmword ptr [R_TC + TC_MEM_IN]
    movdqa xmmword ptr [R_FRM + FRM_MEMIN], xmm0
    movdqu xmmword ptr [R_RES + RES_MEM_OUT], xmm0

    mov dword ptr [R_FRM + FRM_EMMS], 0

    /* Clean architectural baseline: zero all 8 physical ST0..ST7/MM0..MM7 regs, then fninit */
    fninit
    fldz
    fldz
    fldz
    fldz
    fldz
    fldz
    fldz
    fldz
    fninit
    pxor xmm0, xmm0
    pxor xmm1, xmm1
    pxor xmm2, xmm2
    pxor xmm3, xmm3
    pxor xmm4, xmm4
    pxor xmm5, xmm5
    pxor xmm6, xmm6
    pxor xmm7, xmm7

    /* Load test MXCSR & record mxcsr_before */
    ldmxcsr dword ptr [R_TC + TC_MXCSR]
    stmxcsr dword ptr [R_RES + RES_MX_PRE]

    /* Load deterministic XMM0, XMM1 inputs */
    movdqu xmm0, xmmword ptr [R_TC + TC_XMM0]
    movdqu xmm1, xmmword ptr [R_TC + TC_XMM1]

    /* Check if this is one of the 5 special sequence ops (71..75) that manage their own x87/MMX setup */
    movzx eax, word ptr [R_TC + TC_OP_ID]
    cmp eax, 71
    jae .L_dispatch

    /* Optional x87 stack preload before MMX op (MMX_CASE_PRELOAD_X87 = 4) */
    test word ptr [R_TC + TC_FLAGS], 4
    jz .L_no_preload
    fld tbyte ptr [R_TC + TC_PRELOAD]
    fld1
.L_no_preload:
    /* Load mm0..mm3 from test case */
    movq mm0, qword ptr [R_TC + TC_MM0]
    movq mm1, qword ptr [R_TC + TC_MM1]
    movq mm2, qword ptr [R_TC + TC_MM2]
    movq mm3, qword ptr [R_TC + TC_MM3]

.L_dispatch:
    movzx eax, word ptr [R_TC + TC_OP_ID]
    cmp eax, 76
    jae .L_capture
    movzx edx, word ptr [R_TC + TC_EXTRA]

#if defined(__x86_64__)
    lea R_CX, [rip + .L_jtbl]
    movsxd R_AX, dword ptr [R_CX + R_AX * 4]
    add R_CX, R_AX
    jmp R_CX
#else
    call .L_pic_base
.L_pic_base:
    pop ecx
    lea ecx, [ecx + (.L_jtbl - .L_pic_base)]
    add eax, 0
    mov eax, dword ptr [ecx + eax * 4]
    add ecx, eax
    jmp ecx
#endif

/* ==================== A. Data Movement (0..5) ==================== */
.L_op_0: /* MOVD */
    cmp edx, 1
    je .L_op_0_ldm
    cmp edx, 2
    je .L_op_0_stm
    mov eax, dword ptr [R_TC + TC_GPR_IN]
    movd mm0, eax
    movd eax, mm0
    mov dword ptr [R_RES + RES_GPR_OUT], eax
    jmp .L_capture
.L_op_0_ldm:
    movd mm0, dword ptr [R_FRM + FRM_MEMIN]
    movd eax, mm0
    mov dword ptr [R_RES + RES_GPR_OUT], eax
    jmp .L_capture
.L_op_0_stm:
    movd dword ptr [R_RES + RES_MEM_OUT], mm0
    jmp .L_capture

.L_op_1: /* MOVQ */
    cmp edx, 1
    je .L_op_1_ldm
    cmp edx, 2
    je .L_op_1_stm
    cmp edx, 3
    je .L_op_1_self
    movq mm0, mm1
    jmp .L_capture
.L_op_1_ldm:
    movq mm0, qword ptr [R_FRM + FRM_MEMIN]
    jmp .L_capture
.L_op_1_stm:
    movq qword ptr [R_RES + RES_MEM_OUT], mm0
    jmp .L_capture
.L_op_1_self:
    movq mm0, mm0
    jmp .L_capture

.L_op_2: /* MOVNTQ */
    movntq qword ptr [R_RES + RES_MEM_OUT], mm0
    sfence
    jmp .L_capture

.L_op_3: /* MOVQ2DQ */
    movq2dq xmm0, mm0
    jmp .L_capture

.L_op_4: /* MOVDQ2Q */
    movdq2q mm0, xmm0
    jmp .L_capture

.L_op_5: /* MASKMOVQ */
    lea R_DI, [R_RES + RES_MEM_OUT]
    maskmovq mm0, mm1
    sfence
    jmp .L_capture

/* ==================== B. Packed Add & Sub (6..21) ==================== */
MMX_BIN_OP .L_op_6,  paddb
MMX_BIN_OP .L_op_7,  paddw
MMX_BIN_OP .L_op_8,  paddd
MMX_BIN_OP .L_op_9,  paddq
MMX_BIN_OP .L_op_10, paddsb
MMX_BIN_OP .L_op_11, paddsw
MMX_BIN_OP .L_op_12, paddusb
MMX_BIN_OP .L_op_13, paddusw
MMX_BIN_OP .L_op_14, psubb
MMX_BIN_OP .L_op_15, psubw
MMX_BIN_OP .L_op_16, psubd
MMX_BIN_OP .L_op_17, psubq
MMX_BIN_OP .L_op_18, psubsb
MMX_BIN_OP .L_op_19, psubsw
MMX_BIN_OP .L_op_20, psubusb
MMX_BIN_OP .L_op_21, psubusw

/* ==================== C. Multiply & Multiply-Add (22..26) ==================== */
MMX_BIN_OP .L_op_22, pmullw
MMX_BIN_OP .L_op_23, pmulhw
MMX_BIN_OP .L_op_24, pmulhuw
MMX_BIN_OP .L_op_25, pmuludq
MMX_BIN_OP .L_op_26, pmaddwd

/* ==================== D. Logical & Compare (27..36) ==================== */
MMX_BIN_OP .L_op_27, pand
MMX_BIN_OP .L_op_28, pandn
MMX_BIN_OP .L_op_29, por
MMX_BIN_OP .L_op_30, pxor
MMX_BIN_OP .L_op_31, pcmpeqb
MMX_BIN_OP .L_op_32, pcmpeqw
MMX_BIN_OP .L_op_33, pcmpeqd
MMX_BIN_OP .L_op_34, pcmpgtb
MMX_BIN_OP .L_op_35, pcmpgtw
MMX_BIN_OP .L_op_36, pcmpgtd

/* ==================== E. Pack & Unpack (37..45) ==================== */
MMX_BIN_OP     .L_op_37, packsswb
MMX_BIN_OP     .L_op_38, packuswb
MMX_BIN_OP     .L_op_39, packssdw
MMX_PUNPCKL_OP .L_op_40, punpcklbw
MMX_PUNPCKL_OP .L_op_41, punpcklwd
MMX_PUNPCKL_OP .L_op_42, punpckldq
MMX_BIN_OP     .L_op_43, punpckhbw
MMX_BIN_OP     .L_op_44, punpckhwd
MMX_BIN_OP     .L_op_45, punpckhdq

/* ==================== F. Packed Shifts (46..53) ==================== */
MMX_SHIFT_OP .L_op_46, psllw
MMX_SHIFT_OP .L_op_47, pslld
MMX_SHIFT_OP .L_op_48, psllq
MMX_SHIFT_OP .L_op_49, psrlw
MMX_SHIFT_OP .L_op_50, psrld
MMX_SHIFT_OP .L_op_51, psrlq
MMX_SHIFT_OP .L_op_52, psraw
MMX_SHIFT_OP .L_op_53, psrad

/* ==================== G. SSE1-MMX Integer Extensions (54..64) ==================== */
MMX_BIN_OP .L_op_54, pavgb
MMX_BIN_OP .L_op_55, pavgw
MMX_BIN_OP .L_op_56, pminub
MMX_BIN_OP .L_op_57, pmaxub
MMX_BIN_OP .L_op_58, pminsw
MMX_BIN_OP .L_op_59, pmaxsw
MMX_BIN_OP .L_op_60, psadbw

.L_op_61: /* PSHUFW (extra 0..5=reg imm8, 6=[m64] 0x39, 7=self 0xC6) */
    cmp edx, 0
    je .L_op_61_0
    cmp edx, 1
    je .L_op_61_1
    cmp edx, 2
    je .L_op_61_2
    cmp edx, 3
    je .L_op_61_3
    cmp edx, 4
    je .L_op_61_4
    cmp edx, 5
    je .L_op_61_5
    cmp edx, 6
    je .L_op_61_6
    pshufw mm0, mm0, 0xC6
    jmp .L_capture
.L_op_61_0:
    pshufw mm0, mm1, 0xE4
    jmp .L_capture
.L_op_61_1:
    pshufw mm0, mm1, 0x1B
    jmp .L_capture
.L_op_61_2:
    pshufw mm0, mm1, 0x00
    jmp .L_capture
.L_op_61_3:
    pshufw mm0, mm1, 0xFF
    jmp .L_capture
.L_op_61_4:
    pshufw mm0, mm1, 0xB1
    jmp .L_capture
.L_op_61_5:
    pshufw mm0, mm1, 0x4E
    jmp .L_capture
.L_op_61_6:
    pshufw mm0, qword ptr [R_FRM + FRM_MEMIN], 0x39
    jmp .L_capture

.L_op_62: /* PINSRW (extra 0..3=GPR lane 0..3, 4..7=[m16] lane 0..3) */
    mov eax, dword ptr [R_TC + TC_GPR_IN]
    cmp edx, 0
    je .L_op_62_0
    cmp edx, 1
    je .L_op_62_1
    cmp edx, 2
    je .L_op_62_2
    cmp edx, 3
    je .L_op_62_3
    cmp edx, 4
    je .L_op_62_4
    cmp edx, 5
    je .L_op_62_5
    cmp edx, 6
    je .L_op_62_6
    pinsrw mm0, word ptr [R_FRM + FRM_MEMIN + 6], 3
    jmp .L_capture
.L_op_62_0:
    pinsrw mm0, eax, 0
    jmp .L_capture
.L_op_62_1:
    pinsrw mm0, eax, 1
    jmp .L_capture
.L_op_62_2:
    pinsrw mm0, eax, 2
    jmp .L_capture
.L_op_62_3:
    pinsrw mm0, eax, 3
    jmp .L_capture
.L_op_62_4:
    pinsrw mm0, word ptr [R_FRM + FRM_MEMIN + 0], 0
    jmp .L_capture
.L_op_62_5:
    pinsrw mm0, word ptr [R_FRM + FRM_MEMIN + 2], 1
    jmp .L_capture
.L_op_62_6:
    pinsrw mm0, word ptr [R_FRM + FRM_MEMIN + 4], 2
    jmp .L_capture

.L_op_63: /* PEXTRW (extra 0..3=lane 0..3 -> gpr_out) */
    cmp edx, 0
    je .L_op_63_0
    cmp edx, 1
    je .L_op_63_1
    cmp edx, 2
    je .L_op_63_2
    pextrw eax, mm0, 3
    mov dword ptr [R_RES + RES_GPR_OUT], eax
    jmp .L_capture
.L_op_63_0:
    pextrw eax, mm0, 0
    mov dword ptr [R_RES + RES_GPR_OUT], eax
    jmp .L_capture
.L_op_63_1:
    pextrw eax, mm0, 1
    mov dword ptr [R_RES + RES_GPR_OUT], eax
    jmp .L_capture
.L_op_63_2:
    pextrw eax, mm0, 2
    mov dword ptr [R_RES + RES_GPR_OUT], eax
    jmp .L_capture

.L_op_64: /* PMOVMSKB */
    pmovmskb eax, mm0
    mov dword ptr [R_RES + RES_GPR_OUT], eax
    jmp .L_capture

/* ==================== H. MMX <-> SSE/SSE2 FP Conversions (65..70) ==================== */
.L_op_65: /* CVTPI2PS */
    cmp edx, 1
    je .L_op_65_m
    cvtpi2ps xmm0, mm0
    jmp .L_capture
.L_op_65_m:
    cvtpi2ps xmm0, qword ptr [R_FRM + FRM_MEMIN]
    jmp .L_capture

.L_op_66: /* CVTPS2PI */
    cmp edx, 1
    je .L_op_66_m
    cvtps2pi mm0, xmm0
    jmp .L_capture
.L_op_66_m:
    cvtps2pi mm0, qword ptr [R_FRM + FRM_MEMIN]
    jmp .L_capture

.L_op_67: /* CVTTPS2PI */
    cmp edx, 1
    je .L_op_67_m
    cvttps2pi mm0, xmm0
    jmp .L_capture
.L_op_67_m:
    cvttps2pi mm0, qword ptr [R_FRM + FRM_MEMIN]
    jmp .L_capture

.L_op_68: /* CVTPI2PD */
    cmp edx, 1
    je .L_op_68_m
    cvtpi2pd xmm0, mm0
    jmp .L_capture
.L_op_68_m:
    cvtpi2pd xmm0, qword ptr [R_FRM + FRM_MEMIN]
    jmp .L_capture

.L_op_69: /* CVTPD2PI */
    cmp edx, 1
    je .L_op_69_m
    cvtpd2pi mm0, xmm0
    jmp .L_capture
.L_op_69_m:
    cvtpd2pi mm0, xmmword ptr [R_FRM + FRM_MEMIN]
    jmp .L_capture

.L_op_70: /* CVTTPD2PI */
    cmp edx, 1
    je .L_op_70_m
    cvttpd2pi mm0, xmm0
    jmp .L_capture
.L_op_70_m:
    cvttpd2pi mm0, xmmword ptr [R_FRM + FRM_MEMIN]
    jmp .L_capture

/* ==================== I. Architectural Sequences (71..75) ==================== */
.L_op_71: /* SEQ_X87_ALIAS: 4-deep x87 preload (phys 7..4) -> targeted MMX writes */
    fld tbyte ptr [R_TC + TC_PRELOAD]
    fld1
    fld tbyte ptr [R_TC + TC_PRELOAD]
    fld1
    cmp edx, 0
    je .L_op_71_0
    cmp edx, 1
    je .L_op_71_1
    cmp edx, 2
    je .L_op_71_2
    cmp edx, 3
    je .L_op_71_3
    cmp edx, 4
    je .L_op_71_4
    cmp edx, 5
    je .L_op_71_5
    cmp edx, 6
    je .L_op_71_6
    /* extra=7: punpcklbw m32 into mm0 + movq mm2 */
    movq mm0, qword ptr [R_TC + TC_MM0]
    punpcklbw mm0, dword ptr [R_FRM + FRM_MEMIN]
    movq mm2, qword ptr [R_TC + TC_MM1]
    jmp .L_capture
.L_op_71_0:
    /* Touches ONLY mm0 & mm3 -> phys 0,3 get 0xFFFF exp (tag 10), phys 1,2 stay 0 (tag 01), phys 4..7 keep x87 (tag 00) -> TW=0x0096 */
    movq mm0, qword ptr [R_TC + TC_MM0]
    movq mm3, qword ptr [R_TC + TC_MM1]
    paddw mm0, mm3
    jmp .L_capture
.L_op_71_1:
    movq mm0, qword ptr [R_TC + TC_MM0]
    pmulhw mm0, qword ptr [R_FRM + FRM_MEMIN]
    jmp .L_capture
.L_op_71_2:
    movq mm1, qword ptr [R_TC + TC_MM0]
    pxor mm1, qword ptr [R_TC + TC_MM1]
    jmp .L_capture
.L_op_71_3:
    mov eax, dword ptr [R_TC + TC_GPR_IN]
    movd mm2, eax
    jmp .L_capture
.L_op_71_4:
    movdq2q mm0, xmm0
    movdq2q mm3, xmm1
    jmp .L_capture
.L_op_71_5:
    cvtps2pi mm0, xmm0
    jmp .L_capture
.L_op_71_6:
    cvtpd2pi mm1, xmm1
    jmp .L_capture

.L_op_72: /* SEQ_EMMS_X87_CHAIN: MMX -> FXSAVE(ftw_pre) -> EMMS -> FXSAVE(ftw_post) -> FLDCW + x87 + FSIN + FISTP */
    movq mm0, qword ptr [R_TC + TC_MM0]
    movq mm1, qword ptr [R_TC + TC_MM1]
    movq mm2, qword ptr [R_TC + TC_MM2]
    movq mm3, qword ptr [R_TC + TC_MM3]
    pmulhw mm0, mm1
    pmaddwd mm2, mm3
    paddd mm0, mm2
    movq qword ptr [R_RES + RES_MEM_OUT + 8], mm0
    fxsave [R_FRM + FRM_FXSAVE]
    movzx eax, byte ptr [R_FRM + FRM_FXSAVE + 4]   /* ftw_pre (0xFF) */
    mov dword ptr [R_FRM + FRM_EMMS], eax
    emms
    fxsave [R_FRM + FRM_FXSAVE]
    movzx eax, byte ptr [R_FRM + FRM_FXSAVE + 4]   /* ftw_post (0x00) */
    shl eax, 8
    or dword ptr [R_FRM + FRM_EMMS], eax
    /* Now execute x87 chain with test CW */
    fldcw word ptr [R_TC + TC_X87_CW]
    fld tbyte ptr [R_TC + TC_PRELOAD]
    cmp edx, 1
    je .L_op_72_1
    cmp edx, 2
    je .L_op_72_2
    cmp edx, 3
    je .L_op_72_3
    /* extra=0: fsin + copy + fistp */
    fsin
    fld st(0)
    fistp dword ptr [R_RES + RES_MEM_OUT]
    jmp .L_op_72_sw
.L_op_72_1:
    fld1
    faddp st(1), st(0)
    fsin
    fld st(0)
    fistp dword ptr [R_RES + RES_MEM_OUT]
    jmp .L_op_72_sw
.L_op_72_2:
    fld1
    fadd st(0), st(0)
    fmulp st(1), st(0)
    fsin
    fld st(0)
    fistp dword ptr [R_RES + RES_MEM_OUT]
    jmp .L_op_72_sw
.L_op_72_3:
    fsin
    fld1
    faddp st(1), st(0)
    fld st(0)
    fistp dword ptr [R_RES + RES_MEM_OUT]
.L_op_72_sw:
    fnstsw ax
    and eax, 0x387F
    shl eax, 16
    or dword ptr [R_FRM + FRM_EMMS], eax
    jmp .L_capture

.L_op_73: /* SEQ_XMM_CACHE_MIX: 8-reg xmm0..xmm7 cache eviction + MMX + MOVQ2DQ/MOVDQ2Q + EMMS + x87 */
    /* Populate all 8 XMM regs from xmm0, xmm1 */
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

    /* Interleave MMX ops touching mm0..mm3 */
    movq mm0, qword ptr [R_TC + TC_MM0]
    movq mm1, qword ptr [R_TC + TC_MM1]
    movq mm2, qword ptr [R_TC + TC_MM2]
    movq mm3, qword ptr [R_TC + TC_MM3]
    pmulhw mm0, mm1
    pmaddwd mm2, mm3

    cmp edx, 1
    je .L_op_73_m1
    cmp edx, 2
    je .L_op_73_m2
    cmp edx, 3
    je .L_op_73_m3

    /* extra=0: FP xmm0..7 pressure + movq2dq/movdq2q + EMMS + x87 */
    addps  xmm0, xmm4
    mulps  xmm1, xmm5
    shufps xmm6, xmm7, 0x8D
    addps  xmm2, xmm6
    mulps  xmm3, xmm0
    movq2dq xmm4, mm0
    movdq2q mm1, xmm5
    paddd  mm0, mm1
    movq qword ptr [R_RES + RES_MEM_OUT], mm0
    emms
    fldcw word ptr [R_TC + TC_X87_CW]
    fld tbyte ptr [R_TC + TC_PRELOAD]
    fld1
    faddp st(1), st(0)
    jmp .L_capture

.L_op_73_m1:
    /* extra=1: Pure integer XMM0..7 pressure + CVTPI2PS + MMX */
    paddd  xmm0, xmm7
    pxor   xmm1, xmm6
    pshufd xmm4, xmm5, 0x39
    cvtpi2ps xmm2, mm0
    paddw  mm0, mm2
    movq2dq xmm5, mm0
    movdq2q mm3, xmm4
    paddq  mm0, mm3
    jmp .L_capture

.L_op_73_m2:
    /* extra=2: CVTPS2PI + XMM0..7 rotation + EMMS + x87 FISTP */
    mulps  xmm0, xmm1
    addps  xmm4, xmm5
    shufps xmm7, xmm6, 0x4E
    cvtps2pi mm0, xmm0
    paddd  mm0, mm2
    movq qword ptr [R_RES + RES_MEM_OUT + 8], mm0
    emms
    fldcw word ptr [R_TC + TC_X87_CW]
    fld tbyte ptr [R_TC + TC_PRELOAD]
    fld st(0)
    fistp dword ptr [R_RES + RES_MEM_OUT]
    jmp .L_capture

.L_op_73_m3:
    /* extra=3: Heavy 8-reg xmm0..7 eviction across MMX -> EMMS -> XMM */
    addps  xmm7, xmm0
    mulps  xmm6, xmm1
    addps  xmm5, xmm2
    mulps  xmm4, xmm3
    movdq2q mm0, xmm7
    movdq2q mm1, xmm6
    pmulhuw mm0, mm1
    movq2dq xmm3, mm0
    emms
    pshufd xmm2, xmm3, 0xB1
    addps  xmm0, xmm4
    jmp .L_capture

.L_op_74: /* SEQ_8REG_PIPELINE: Full mm0..mm7 8-register pixel/DSP pipeline */
    movq mm0, qword ptr [R_TC + TC_MM0]
    movq mm1, qword ptr [R_TC + TC_MM1]
    movq mm2, qword ptr [R_TC + TC_MM2]
    movq mm3, qword ptr [R_TC + TC_MM3]
    pshufw mm4, mm0, 0x4E
    pshufw mm5, mm1, 0xB1
    movq mm6, mm2
    pxor mm6, mm3
    movq mm7, mm0
    pavgb mm7, mm1

    punpcklbw mm0, mm4
    pmulhw mm0, mm5
    pmaddwd mm1, mm6
    paddsw mm2, mm7
    psraw mm2, 2
    packuswb mm2, mm3
    psadbw mm3, mm7
    paddq mm4, mm5
    paddd mm6, mm1
    movq qword ptr [R_RES + RES_MEM_OUT], mm0
    movq qword ptr [R_RES + RES_MEM_OUT + 8], mm6
    jmp .L_capture

.L_op_75: /* SEQ_DEFER_ENTER_MMX: Non-zero x87 TOP=5 -> read-only / mixed MMX ops */
    fld tbyte ptr [R_TC + TC_PRELOAD]
    fld1
    fld tbyte ptr [R_TC + TC_PRELOAD]
    cmp edx, 1
    je .L_op_75_1
    cmp edx, 2
    je .L_op_75_2
    cmp edx, 3
    je .L_op_75_3
    /* extra=0: movq [mem], mm0 (read-only MMX still sets TOP=0, FTW=0xFF!) */
    movq qword ptr [R_RES + RES_MEM_OUT], mm0
    jmp .L_capture
.L_op_75_1:
    /* extra=1: movd eax, mm0 */
    movd eax, mm0
    mov dword ptr [R_RES + RES_GPR_OUT], eax
    jmp .L_capture
.L_op_75_2:
    /* extra=2: pmovmskb eax, mm0 */
    pmovmskb eax, mm0
    mov dword ptr [R_RES + RES_GPR_OUT], eax
    jmp .L_capture
.L_op_75_3:
    /* extra=3: cvtpi2ps xmm0, mm0 */
    cvtpi2ps xmm0, mm0
    jmp .L_capture

/* ==================== State Capture & Epilogue ==================== */
.L_capture:
    /* 1. FXSAVE FIRST (preserves exact FCW/FSW/FTW/MXCSR/ST0..7/XMM0..7) */
    fxsave [R_FRM + FRM_FXSAVE]
    /* 2. FNSTENV SECOND solely to capture full 16-bit Tag Word (TW) */
    fnstenv [R_FRM + FRM_FNSTENV]

    /* Populate scalar status fields */
    mov ax, word ptr [R_FRM + FRM_FXSAVE + 0]
    mov word ptr [R_RES + RES_CW], ax
    mov ax, word ptr [R_FRM + FRM_FXSAVE + 2]
    mov word ptr [R_RES + RES_SW], ax
    movzx edx, ax
    shr edx, 11
    and edx, 7
    mov byte ptr [R_RES + RES_TOP], dl
    mov al, byte ptr [R_FRM + FRM_FXSAVE + 4]
    mov byte ptr [R_RES + RES_FTW], al
    mov ax, word ptr [R_FRM + FRM_FNSTENV + 8]
    mov word ptr [R_RES + RES_TW], ax
    mov eax, dword ptr [R_FRM + FRM_FXSAVE + 24]
    mov dword ptr [R_RES + RES_MX_POST], eax
    mov eax, dword ptr [R_FRM + FRM_EMMS]
    mov dword ptr [R_RES + RES_EMMS], eax

    /* Copy 8 x 10-byte ST(0..7)/MM(0..7) from FXSAVE+32 (stride 16) -> RES_ST0 (stride 10) */
    xor ecx, ecx
    lea R_DX, [R_FRM + FRM_FXSAVE + 32]
    lea R_DI, [R_RES + RES_ST0]
.L_copy_st:
    mov eax, dword ptr [R_DX + 0]
    mov dword ptr [R_DI + 0], eax
    mov eax, dword ptr [R_DX + 4]
    mov dword ptr [R_DI + 4], eax
    mov ax, word ptr [R_DX + 8]
    mov word ptr [R_DI + 8], ax
    add R_DX, 16
    add R_DI, 10
    inc ecx
    cmp ecx, 8
    jb .L_copy_st

    /* Copy 8 x 16-byte XMM(0..7) from FXSAVE+160 -> RES_XMM0 */
    xor ecx, ecx
    lea R_DX, [R_FRM + FRM_FXSAVE + 160]
    lea R_DI, [R_RES + RES_XMM0]
.L_copy_xmm:
    movdqa xmm0, xmmword ptr [R_DX]
    movdqu xmmword ptr [R_DI], xmm0
    add R_DX, 16
    add R_DI, 16
    inc ecx
    cmp ecx, 8
    jb .L_copy_xmm

    /* Clean MMX/x87 state & restore host MXCSR + x87 CW before returning to C */
    emms
    fninit
    fldcw   word  ptr [R_FRM + FRM_HCW]
    ldmxcsr dword ptr [R_FRM + FRM_HMXCSR]

#if defined(__x86_64__)
#  if defined(_WIN32) || defined(__CYGWIN__)
    movdqa xmm6,  [R_FRM + FRM_XMM6 +  0]
    movdqa xmm7,  [R_FRM + FRM_XMM6 + 16]
    movdqa xmm8,  [R_FRM + FRM_XMM6 + 32]
    movdqa xmm9,  [R_FRM + FRM_XMM6 + 48]
    movdqa xmm10, [R_FRM + FRM_XMM6 + 64]
    movdqa xmm11, [R_FRM + FRM_XMM6 + 80]
    movdqa xmm12, [R_FRM + FRM_XMM6 + 96]
    movdqa xmm13, [R_FRM + FRM_XMM6 +112]
    movdqa xmm14, [R_FRM + FRM_XMM6 +128]
    movdqa xmm15, [R_FRM + FRM_XMM6 +144]
    add rsp, FRM_SIZE + 32
    pop rsi
    pop rdi
#  else
    add rsp, FRM_SIZE + 32
#  endif
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret
#else
    add esp, FRM_SIZE + 32
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret
#endif

/* PC-relative jump table (0 relocations on ELF32-PIC, ELF64, and Win64!) */
.p2align 2
.L_jtbl:
    .long .L_op_0  - .L_jtbl
    .long .L_op_1  - .L_jtbl
    .long .L_op_2  - .L_jtbl
    .long .L_op_3  - .L_jtbl
    .long .L_op_4  - .L_jtbl
    .long .L_op_5  - .L_jtbl
    .long .L_op_6  - .L_jtbl
    .long .L_op_7  - .L_jtbl
    .long .L_op_8  - .L_jtbl
    .long .L_op_9  - .L_jtbl
    .long .L_op_10 - .L_jtbl
    .long .L_op_11 - .L_jtbl
    .long .L_op_12 - .L_jtbl
    .long .L_op_13 - .L_jtbl
    .long .L_op_14 - .L_jtbl
    .long .L_op_15 - .L_jtbl
    .long .L_op_16 - .L_jtbl
    .long .L_op_17 - .L_jtbl
    .long .L_op_18 - .L_jtbl
    .long .L_op_19 - .L_jtbl
    .long .L_op_20 - .L_jtbl
    .long .L_op_21 - .L_jtbl
    .long .L_op_22 - .L_jtbl
    .long .L_op_23 - .L_jtbl
    .long .L_op_24 - .L_jtbl
    .long .L_op_25 - .L_jtbl
    .long .L_op_26 - .L_jtbl
    .long .L_op_27 - .L_jtbl
    .long .L_op_28 - .L_jtbl
    .long .L_op_29 - .L_jtbl
    .long .L_op_30 - .L_jtbl
    .long .L_op_31 - .L_jtbl
    .long .L_op_32 - .L_jtbl
    .long .L_op_33 - .L_jtbl
    .long .L_op_34 - .L_jtbl
    .long .L_op_35 - .L_jtbl
    .long .L_op_36 - .L_jtbl
    .long .L_op_37 - .L_jtbl
    .long .L_op_38 - .L_jtbl
    .long .L_op_39 - .L_jtbl
    .long .L_op_40 - .L_jtbl
    .long .L_op_41 - .L_jtbl
    .long .L_op_42 - .L_jtbl
    .long .L_op_43 - .L_jtbl
    .long .L_op_44 - .L_jtbl
    .long .L_op_45 - .L_jtbl
    .long .L_op_46 - .L_jtbl
    .long .L_op_47 - .L_jtbl
    .long .L_op_48 - .L_jtbl
    .long .L_op_49 - .L_jtbl
    .long .L_op_50 - .L_jtbl
    .long .L_op_51 - .L_jtbl
    .long .L_op_52 - .L_jtbl
    .long .L_op_53 - .L_jtbl
    .long .L_op_54 - .L_jtbl
    .long .L_op_55 - .L_jtbl
    .long .L_op_56 - .L_jtbl
    .long .L_op_57 - .L_jtbl
    .long .L_op_58 - .L_jtbl
    .long .L_op_59 - .L_jtbl
    .long .L_op_60 - .L_jtbl
    .long .L_op_61 - .L_jtbl
    .long .L_op_62 - .L_jtbl
    .long .L_op_63 - .L_jtbl
    .long .L_op_64 - .L_jtbl
    .long .L_op_65 - .L_jtbl
    .long .L_op_66 - .L_jtbl
    .long .L_op_67 - .L_jtbl
    .long .L_op_68 - .L_jtbl
    .long .L_op_69 - .L_jtbl
    .long .L_op_70 - .L_jtbl
    .long .L_op_71 - .L_jtbl
    .long .L_op_72 - .L_jtbl
    .long .L_op_73 - .L_jtbl
    .long .L_op_74 - .L_jtbl
    .long .L_op_75 - .L_jtbl

#if !defined(_WIN32) && !defined(__CYGWIN__) && !defined(__APPLE__)
.size MMX_SYM, .-MMX_SYM
.section .note.GNU-stack,"",@progbits
#endif
