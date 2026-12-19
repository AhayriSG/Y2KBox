/*
 * Pure-assembly x87/MMX/SSE/SSE2 bytecode sequence execution kernel for Y2KBox PR #21.
 *
 * Executes FPUSeqCase bytecode sequences strictly within the Intel Pentium 4 Northwood
 * (xp-p4, Family 15 Model 2) ISA — NO SSE3, SSSE3, SSE4, AVX, or FISTTP instructions,
 * zero C calls between steps, and zero PIC relocations on 32-bit IA-32.
 *
 * Non-contaminating capture order (Requirement #1):
 *   1. FXSAVE FIRST  -> captures exact cw_after, sw_after, ftw_after, mxcsr_after,
 *                       ST0..ST7/MM0..MM7, XMM0..XMM7 with ZERO side effects on FCW.
 *   2. FNSTENV AFTER -> captures full 16-bit Tag Word tw_after ONLY (CW never read after).
 *   3. Canary + mem_out capture, FNINIT, restore caller FCW/MXCSR, verify host_clean.
 *
 * Supported ABIs:
 *   - x86-64 System V AMD64 (Linux)
 *   - x86-64 Microsoft x64  (Windows / MinGW-w64; preserves xmm6 & xmm7)
 *   - IA-32 32-bit cdecl    (Linux ELF32 & Windows PE32; 0 PIC relocations)
 *
 * Prototypes:
 *   void fpu_hw_exec_seq(const FPUSeqCase *tc, FPUSeqResult *res,
 *                        uint8_t *arena_base, FPUActiveFault *fault_out);
 *   void fpu_hw_get_trap_addrs(FPUTrapAddrs *out);
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#if !defined(__x86_64__) && !defined(__i386__)
#error "fpu_hw_ops.S requires an x86-64 or 32-bit IA-32 target"
#endif

.intel_syntax noprefix
.text

/* Stack layout (1792 bytes, 16-byte aligned at SP_REG) */
#define FRAME_SIZE      1792
#define OFF_FXSAVE      0       /* 512B: final FXSAVE image */
#define OFF_ENV_SCRATCH 512     /* 512B: ENV_RT (fnstenv/fnsave/fxsave) & SNAP_MID fxsave */
#define OFF_FNENV       1024    /* 128B: FNSTENV 28-byte buffer */
#define OFF_BRIDGE      1152    /* 16B:  SSE<->x87 bridge scratch */
#define OFF_WIN_XMM6    1168    /* 16B:  Win64 saved xmm6 */
#define OFF_WIN_XMM7    1184    /* 16B:  Win64 saved xmm7 */
#define OFF_ARENA_PTR   1200    /* 8B:   arena_base */
#define OFF_FAULT_PTR   1208    /* 8B:   fault_out */
#define OFF_TC_PTR      1216    /* 8B:   tc */
#define OFF_RES_PTR     1224    /* 8B:   res */
#define OFF_HOST_MXCSR  1232    /* 4B:   caller saved host MXCSR */
#define OFF_HOST_FCW    1236    /* 2B:   caller saved host x87 CW */
#define OFF_TMP_CW      1238    /* 2B:   temp CW slot */
#define OFF_TMP_MXCSR   1240    /* 4B:   temp MXCSR slot */
#define OFF_REP_LEFT    1244    /* 4B:   repeat iterations remaining */
#define OFF_STEP_IDX    1248    /* 4B:   current step index */
#define OFF_STEP_CNT    1252    /* 4B:   step count */
#define OFF_EFLAGS      1256    /* 4B:   captured CF|PF|ZF */
#define OFF_BTRACE      1260    /* 4B:   branch_trace */
#define OFF_GPROUT      1264    /* 4B:   gpr_out */
#define OFF_TMP_DW      1268    /* 4B:   temp dword */

#if defined(__x86_64__)
#  define TC_REG        r12
#  define RES_REG       r13
#  define ARENA_REG     r14
#  define FAULT_REG     r15
#  define SP_REG        rsp
#  define AX_REG        rax
#  define BX_REG        rbx
#  define CX_REG        rcx
#  define DX_REG        rdx
#  define SI_REG        rsi
#  define DI_REG        rdi
#  define PUSHF_OP      pushfq
#  define POP_AX        pop rax
#  define FPU_EXEC_SYM  fpu_hw_exec_seq
#  define FPU_TRAP_SYM  fpu_hw_get_trap_addrs
#elif defined(__i386__)
#  define TC_REG        esi
#  define RES_REG       edi
#  define SP_REG        esp
#  define AX_REG        eax
#  define BX_REG        ebx
#  define CX_REG        ecx
#  define DX_REG        edx
#  define SI_REG        esi
#  define DI_REG        edi
#  define PUSHF_OP      pushfd
#  define POP_AX        pop eax
#  if defined(_WIN32) || defined(__CYGWIN__)
#    define FPU_EXEC_SYM _fpu_hw_exec_seq
#    define FPU_TRAP_SYM _fpu_hw_get_trap_addrs
#  else
#    define FPU_EXEC_SYM fpu_hw_exec_seq
#    define FPU_TRAP_SYM fpu_hw_get_trap_addrs
#  endif
#endif

.globl FPU_EXEC_SYM
#if !defined(_WIN32) && !defined(__CYGWIN__)
.type FPU_EXEC_SYM, @function
#endif
FPU_EXEC_SYM:
#if defined(__x86_64__)
    push rbx
    push rbp
    push rdi
    push rsi
    push r12
    push r13
    push r14
    push r15
    mov rbp, rsp
    and rsp, -16
    sub rsp, FRAME_SIZE
#  if defined(_WIN32) || defined(__CYGWIN__)
    mov r12, rcx
    mov r13, rdx
    mov r14, r8
    mov r15, r9
    movdqa [rsp + OFF_WIN_XMM6], xmm6
    movdqa [rsp + OFF_WIN_XMM7], xmm7
#  else
    mov r12, rdi
    mov r13, rsi
    mov r14, rdx
    mov r15, rcx
#  endif
    mov [rsp + OFF_TC_PTR], r12
    mov [rsp + OFF_RES_PTR], r13
    mov [rsp + OFF_ARENA_PTR], r14
    mov [rsp + OFF_FAULT_PTR], r15
#elif defined(__i386__)
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    and esp, -16
    sub esp, FRAME_SIZE
    mov esi, [ebp + 8]          /* tc */
    mov edi, [ebp + 12]         /* res */
    mov eax, [ebp + 16]         /* arena_base */
    mov edx, [ebp + 20]         /* fault_out */
    mov [esp + OFF_TC_PTR], esi
    mov [esp + OFF_RES_PTR], edi
    mov [esp + OFF_ARENA_PTR], eax
    mov [esp + OFF_FAULT_PTR], edx
#endif

    /* Save caller host FCW and MXCSR before touching FP/SIMD state */
    fnstcw word ptr [SP_REG + OFF_HOST_FCW]
    stmxcsr dword ptr [SP_REG + OFF_HOST_MXCSR]

    /* Zero 384-byte FPUSeqResult (96 dwords) */
    xor eax, eax
    mov ecx, 96
    mov DX_REG, [SP_REG + OFF_RES_PTR]
.L_zero_res:
    mov dword ptr [DX_REG], eax
    add DX_REG, 4
    dec ecx
    jnz .L_zero_res

    /* Zero runtime tracking locals */
    mov dword ptr [SP_REG + OFF_EFLAGS], 0
    mov dword ptr [SP_REG + OFF_BTRACE], 0
    mov dword ptr [SP_REG + OFF_GPROUT], 0

    /* Copy case_id, category, cw_before, mxcsr_before */
    mov eax, dword ptr [TC_REG + 0]
    mov dword ptr [RES_REG + 0], eax
    movzx eax, word ptr [TC_REG + 4]
    mov word ptr [RES_REG + 4], ax
    movzx eax, word ptr [TC_REG + 16]
    mov word ptr [RES_REG + 6], ax
    mov eax, dword ptr [TC_REG + 20]
    mov dword ptr [RES_REG + 16], eax

    /* Initialize 4-page arena writable regions and canaries (never touches Page 2 or Page 3!) */
    mov DX_REG, [SP_REG + OFF_ARENA_PTR]
    /* Lead canary: [0x0000..0x003F] = 0xA5 */
    mov eax, 0xA5A5A5A5
    mov ecx, 16
    mov BX_REG, DX_REG
.L_fill_lead:
    mov dword ptr [BX_REG], eax
    add BX_REG, 4
    dec ecx
    jnz .L_fill_lead

    /* Zero Page 0 scratch [0x0040..0x00BF] (128 bytes = 32 dwords) */
    xor eax, eax
    mov ecx, 32
    lea BX_REG, [DX_REG + 0x0040]
.L_zero_p0:
    mov dword ptr [BX_REG], eax
    add BX_REG, 4
    dec ecx
    jnz .L_zero_p0

    /* Trail canary P0: [0x00C0..0x00FF] = 0x5A */
    mov eax, 0x5A5A5A5A
    mov ecx, 16
    lea BX_REG, [DX_REG + 0x00C0]
.L_fill_trail0:
    mov dword ptr [BX_REG], eax
    add BX_REG, 4
    dec ecx
    jnz .L_fill_trail0

    /* Zero Page 0->1 crossing window [0x0FE0..0x103F] (96 bytes = 24 dwords) */
    xor eax, eax
    mov ecx, 24
    lea BX_REG, [DX_REG + 0x0FE0]
.L_zero_cross:
    mov dword ptr [BX_REG], eax
    add BX_REG, 4
    dec ecx
    jnz .L_zero_cross

    /* Trail canary P1: [0x1040..0x107F] = 0x5A */
    mov eax, 0x5A5A5A5A
    mov ecx, 16
    lea BX_REG, [DX_REG + 0x1040]
.L_fill_trail1:
    mov dword ptr [BX_REG], eax
    add BX_REG, 4
    dec ecx
    jnz .L_fill_trail1

    /* Zero Page 1->2 edge [0x1FE0..0x1FFF] (32 bytes = 8 dwords) */
    xor eax, eax
    mov ecx, 8
    lea BX_REG, [DX_REG + 0x1FE0]
.L_zero_p1end:
    mov dword ptr [BX_REG], eax
    add BX_REG, 4
    dec ecx
    jnz .L_zero_p1end

    /* Seed tc->mem_128[0..15] into arena_base + tc->mem_offset strictly while offset < 0x2000 */
    movzx ecx, word ptr [TC_REG + 254]
    cmp ecx, 0x2000
    jae .L_skip_seed
    mov eax, 0x2000
    sub eax, ecx
    cmp eax, 16
    jbe .L_seed_cnt_ok
    mov eax, 16
.L_seed_cnt_ok:
    /* Copy eax bytes from [TC_REG + 256] to [DX_REG + ecx] */
    add DX_REG, CX_REG
    xor ecx, ecx
.L_seed_loop:
    cmp ecx, eax
    jae .L_skip_seed
    mov bl, byte ptr [TC_REG + 256 + CX_REG]
    mov byte ptr [DX_REG + CX_REG], bl
    inc ecx
    jmp .L_seed_loop
.L_skip_seed:

    /* Zero all 8 physical x87/MMX slots for 100% case-to-case isolation, then fninit */
    fninit
    mov ecx, 8
.L_zero_x87_phys:
    fldz
    dec ecx
    jnz .L_zero_x87_phys
    fninit
    mov word ptr [SP_REG + OFF_TMP_CW], 0x037F
    fldcw word ptr [SP_REG + OFF_TMP_CW]

    /* Load init_st[depth-1 .. 0] so ST(0)=init_st[0], ST(1)=init_st[1], ... */
    movzx ecx, byte ptr [TC_REG + 14]
    cmp ecx, 8
    jbe .L_depth_ok
    mov ecx, 8
.L_depth_ok:
    test ecx, ecx
    jz .L_x87_loaded
.L_load_st_loop:
    dec ecx
    /* offset = 32 + ecx * 10 = 32 + ecx*8 + ecx*2 */
    mov eax, ecx
    shl eax, 3
    lea eax, [eax + ecx * 2 + 32]
    fld tbyte ptr [TC_REG + AX_REG]
    test ecx, ecx
    jnz .L_load_st_loop
.L_x87_loaded:
    fnclex

    /* Load all 8 XMM registers (XMM0..XMM7) from tc->init_xmm[0..7] */
    movdqu xmm0, [TC_REG + 112]
    movdqu xmm1, [TC_REG + 128]
    movdqu xmm2, [TC_REG + 144]
    movdqu xmm3, [TC_REG + 160]
    movdqu xmm4, [TC_REG + 176]
    movdqu xmm5, [TC_REG + 192]
    movdqu xmm6, [TC_REG + 208]
    movdqu xmm7, [TC_REG + 224]

    /* Apply initial control registers */
    fldcw word ptr [TC_REG + 16]
    ldmxcsr dword ptr [TC_REG + 20]

    /* Configure repeat_count (>= 1) and step_count (<= 32) */
    movzx eax, word ptr [TC_REG + 8]
    test eax, eax
    jnz .L_rep_ok
    mov eax, 1
.L_rep_ok:
    mov dword ptr [SP_REG + OFF_REP_LEFT], eax

    movzx eax, word ptr [TC_REG + 6]
    cmp eax, 32
    jbe .L_scnt_ok
    mov eax, 32
.L_scnt_ok:
    mov dword ptr [SP_REG + OFF_STEP_CNT], eax
    test eax, eax
    jz .L_capture

/* ============================================================================
 * Guarded bytecode execution window: [exec_begin, exec_end)
 * Any hardware fault inside this window redirects to .L_fault_recover.
 * Zero C code, zero implicit FP/SSE instructions in dispatch!
 * ============================================================================ */
.L_exec_begin:
.L_repeat_loop:
    mov dword ptr [SP_REG + OFF_STEP_IDX], 0

.L_step_loop:
    mov ecx, dword ptr [SP_REG + OFF_STEP_IDX]
    cmp ecx, dword ptr [SP_REG + OFF_STEP_CNT]
    jae .L_repeat_next

    /* Publish current step index to fault_out->fault_step BEFORE executing step */
    mov DX_REG, [SP_REG + OFF_FAULT_PTR]
    test DX_REG, DX_REG
    jz .L_no_fstep_pub
    mov byte ptr [DX_REG + 1], cl
.L_no_fstep_pub:

    /* Load 4-byte FPUSeqStep: [TC_REG + 272 + ecx*4] */
    /* al = op, ah = a, bl = b, bh = flags */
    mov eax, dword ptr [TC_REG + 272 + CX_REG * 4]
    mov ebx, eax
    shr ebx, 16
    movzx ecx, ah               /* ecx = a */
    movzx eax, al               /* eax = op */
    and ebx, 0xFF               /* ebx = b */

    cmp eax, 0
    je .L_op_nop
    cmp eax, 1
    je .L_op_fldcw
    cmp eax, 2
    je .L_op_ldmxcsr
    cmp eax, 3
    je .L_op_snap_mid
    cmp eax, 4
    je .L_op_fnclex
    cmp eax, 5
    je .L_op_fwait
    cmp eax, 6
    je .L_op_x87_fadd
    cmp eax, 7
    je .L_op_x87_fsub
    cmp eax, 8
    je .L_op_x87_fmul
    cmp eax, 9
    je .L_op_x87_fdiv
    cmp eax, 10
    je .L_op_x87_unary
    cmp eax, 11
    je .L_op_x87_stack
    cmp eax, 12
    je .L_op_x87_mem_ld
    cmp eax, 13
    je .L_op_x87_mem_st
    cmp eax, 14
    je .L_op_x87_cmp_br
    cmp eax, 15
    je .L_op_x87_env_rt
    cmp eax, 16
    je .L_op_mmx_alu
    cmp eax, 17
    je .L_op_mmx_xmm_cvt
    cmp eax, 18
    je .L_op_emms
    cmp eax, 19
    je .L_op_sse_add
    cmp eax, 20
    je .L_op_sse_sub
    cmp eax, 21
    je .L_op_sse_mul
    cmp eax, 22
    je .L_op_sse_div_sqrt
    cmp eax, 23
    je .L_op_sse_minmax_cmp
    cmp eax, 24
    je .L_op_sse_cvt_fp
    cmp eax, 25
    je .L_op_sse_cvt_gpr
    cmp eax, 26
    je .L_op_sse_shuf_int
    cmp eax, 27
    je .L_op_sse_mem_ld
    cmp eax, 28
    je .L_op_sse_mem_st
    cmp eax, 29
    je .L_op_sse_x87_bridge
    cmp eax, 30
    je .L_op_x87_trig
    jmp .L_step_next

/* --- op 0: NOP --- */
.L_op_nop:
    jmp .L_step_next

/* --- op 1: FLDCW_ALT --- */
.L_op_fldcw:
    cmp ecx, 0
    je .L_fldcw_0
    cmp ecx, 1
    je .L_fldcw_1
    /* a=2: preset[b & 15] computed without .rodata (0 PIC relocations) */
    and ebx, 15
    mov eax, 0x037F
    cmp ebx, 1;  jne 1f; mov eax, 0x077F; 1:
    cmp ebx, 2;  jne 1f; mov eax, 0x0B7F; 1:
    cmp ebx, 3;  jne 1f; mov eax, 0x0F7F; 1:
    cmp ebx, 4;  jne 1f; mov eax, 0x027F; 1:
    cmp ebx, 5;  jne 1f; mov eax, 0x067F; 1:
    cmp ebx, 6;  jne 1f; mov eax, 0x0A7F; 1:
    cmp ebx, 7;  jne 1f; mov eax, 0x0E7F; 1:
    cmp ebx, 8;  jne 1f; mov eax, 0x007F; 1:
    cmp ebx, 9;  jne 1f; mov eax, 0x047F; 1:
    cmp ebx, 10; jne 1f; mov eax, 0x087F; 1:
    cmp ebx, 11; jne 1f; mov eax, 0x0C7F; 1:
    cmp ebx, 12; jne 1f; mov eax, 0x037E; 1:
    cmp ebx, 13; jne 1f; mov eax, 0x037B; 1:
    cmp ebx, 14; jne 1f; mov eax, 0x0377; 1:
    cmp ebx, 15; jne 1f; mov eax, 0x035F; 1:
    mov word ptr [SP_REG + OFF_TMP_CW], ax
    fldcw word ptr [SP_REG + OFF_TMP_CW]
    jmp .L_step_next
.L_fldcw_0:
    fldcw word ptr [TC_REG + 18]
    jmp .L_step_next
.L_fldcw_1:
    fldcw word ptr [TC_REG + 16]
    jmp .L_step_next

/* --- op 2: LDMXCSR_ALT --- */
.L_op_ldmxcsr:
    cmp ecx, 0
    je .L_ldmx_0
    cmp ecx, 1
    je .L_ldmx_1
    and ebx, 15
    mov eax, 0x00001F80
    cmp ebx, 1;  jne 1f; mov eax, 0x00003F80; 1:
    cmp ebx, 2;  jne 1f; mov eax, 0x00005F80; 1:
    cmp ebx, 3;  jne 1f; mov eax, 0x00007F80; 1:
    cmp ebx, 4;  jne 1f; mov eax, 0x00009F80; 1:
    cmp ebx, 5;  jne 1f; mov eax, 0x00001FC0; 1:
    cmp ebx, 6;  jne 1f; mov eax, 0x00009FC0; 1:
    cmp ebx, 7;  jne 1f; mov eax, 0x0000BF80; 1:
    cmp ebx, 8;  jne 1f; mov eax, 0x0000DF80; 1:
    cmp ebx, 9;  jne 1f; mov eax, 0x0000FF80; 1:
    cmp ebx, 10; jne 1f; mov eax, 0x00003FC0; 1:
    cmp ebx, 11; jne 1f; mov eax, 0x00005FC0; 1:
    cmp ebx, 12; jne 1f; mov eax, 0x00001F00; 1:
    cmp ebx, 13; jne 1f; mov eax, 0x00001D80; 1:
    cmp ebx, 14; jne 1f; mov eax, 0x00001B80; 1:
    cmp ebx, 15; jne 1f; mov eax, 0x00011F80; 1:
    mov dword ptr [SP_REG + OFF_TMP_MXCSR], eax
    ldmxcsr dword ptr [SP_REG + OFF_TMP_MXCSR]
    jmp .L_step_next
.L_ldmx_0:
    ldmxcsr dword ptr [TC_REG + 24]
    jmp .L_step_next
.L_ldmx_1:
    ldmxcsr dword ptr [TC_REG + 20]
    jmp .L_step_next

/* --- op 3: SNAP_MID (non-contaminating: FXSAVE first, FNSTENV for TW, FLDCW restore!) --- */
.L_op_snap_mid:
    fxsave [SP_REG + OFF_ENV_SCRATCH]
    movzx eax, word ptr [SP_REG + OFF_ENV_SCRATCH + 0]
    mov word ptr [RES_REG + 28], ax          /* cw_mid */
    movzx eax, word ptr [SP_REG + OFF_ENV_SCRATCH + 2]
    mov word ptr [RES_REG + 30], ax          /* sw_mid */
    mov eax, dword ptr [SP_REG + OFF_ENV_SCRATCH + 24]
    mov dword ptr [RES_REG + 20], eax        /* mxcsr_mid */
    fnstenv [SP_REG + OFF_FNENV]
    movzx eax, word ptr [SP_REG + OFF_FNENV + 8]
    mov word ptr [RES_REG + 32], ax          /* tw_mid */
    /* Restore exact pre-FNSTENV FCW so SNAP_MID has ZERO side effect on live CW */
    fldcw word ptr [SP_REG + OFF_ENV_SCRATCH + 0]
    jmp .L_step_next

/* --- op 4: FNCLEX --- */
.L_op_fnclex:
    fnclex
    jmp .L_step_next

/* --- op 5: FWAIT --- */
.L_op_fwait:
    fwait
    jmp .L_step_next

/* --- op 6: X87_FADD --- */
.L_op_x87_fadd:
    cmp ecx, 0; je .L_fadd_0
    cmp ecx, 1; je .L_fadd_1
    cmp ecx, 2; je .L_fadd_2
    cmp ecx, 3; je .L_fadd_3
    cmp ecx, 4; je .L_fadd_4
    jmp .L_step_next
.L_fadd_0: fadd st(0), st(1); jmp .L_step_next
.L_fadd_1: fadd st(1), st(0); jmp .L_step_next
.L_fadd_2: faddp st(1), st(0); jmp .L_step_next
.L_fadd_3: fadd qword ptr [TC_REG + 240]; jmp .L_step_next
.L_fadd_4: fadd dword ptr [TC_REG + 248]; jmp .L_step_next

/* --- op 7: X87_FSUB --- */
.L_op_x87_fsub:
    cmp ecx, 0; je .L_fsub_0
    cmp ecx, 1; je .L_fsub_1
    cmp ecx, 2; je .L_fsub_2
    cmp ecx, 3; je .L_fsub_3
    cmp ecx, 4; je .L_fsub_4
    cmp ecx, 5; je .L_fsub_5
    jmp .L_step_next
.L_fsub_0: fsub st(0), st(1); jmp .L_step_next
.L_fsub_1: fsub st(1), st(0); jmp .L_step_next
.L_fsub_2: fsubp st(1), st(0); jmp .L_step_next
.L_fsub_3: fsub qword ptr [TC_REG + 240]; jmp .L_step_next
.L_fsub_4: fsub dword ptr [TC_REG + 248]; jmp .L_step_next
.L_fsub_5: fsubrp st(1), st(0); jmp .L_step_next

/* --- op 8: X87_FMUL --- */
.L_op_x87_fmul:
    cmp ecx, 0; je .L_fmul_0
    cmp ecx, 1; je .L_fmul_1
    cmp ecx, 2; je .L_fmul_2
    cmp ecx, 3; je .L_fmul_3
    cmp ecx, 4; je .L_fmul_4
    jmp .L_step_next
.L_fmul_0: fmul st(0), st(1); jmp .L_step_next
.L_fmul_1: fmul st(1), st(0); jmp .L_step_next
.L_fmul_2: fmulp st(1), st(0); jmp .L_step_next
.L_fmul_3: fmul qword ptr [TC_REG + 240]; jmp .L_step_next
.L_fmul_4: fmul dword ptr [TC_REG + 248]; jmp .L_step_next

/* --- op 9: X87_FDIV --- */
.L_op_x87_fdiv:
    cmp ecx, 0; je .L_fdiv_0
    cmp ecx, 1; je .L_fdiv_1
    cmp ecx, 2; je .L_fdiv_2
    cmp ecx, 3; je .L_fdiv_3
    cmp ecx, 4; je .L_fdiv_4
    cmp ecx, 5; je .L_fdiv_5
    jmp .L_step_next
.L_fdiv_0: fdiv st(0), st(1); jmp .L_step_next
.L_fdiv_1: fdiv st(1), st(0); jmp .L_step_next
.L_fdiv_2: fdivp st(1), st(0); jmp .L_step_next
.L_fdiv_3: fdiv qword ptr [TC_REG + 240]; jmp .L_step_next
.L_fdiv_4: fdiv dword ptr [TC_REG + 248]; jmp .L_step_next
.L_fdiv_5: fdivrp st(1), st(0); jmp .L_step_next

/* --- op 10: X87_UNARY --- */
.L_op_x87_unary:
    cmp ecx, 0; je .L_un_0
    cmp ecx, 1; je .L_un_1
    cmp ecx, 2; je .L_un_2
    cmp ecx, 3; je .L_un_3
    cmp ecx, 4; je .L_un_4
    cmp ecx, 5; je .L_un_5
    cmp ecx, 6; je .L_un_6
    cmp ecx, 7; je .L_un_7
    jmp .L_step_next
.L_un_0: fsqrt; jmp .L_step_next
.L_un_1: fchs; jmp .L_step_next
.L_un_2: fabs; jmp .L_step_next
.L_un_3: frndint; jmp .L_step_next
.L_un_4: fscale; jmp .L_step_next
.L_un_5: fprem; jmp .L_step_next
.L_un_6: fsin; jmp .L_step_next
.L_un_7: fcos; jmp .L_step_next

/* --- op 11: X87_STACK --- */
.L_op_x87_stack:
    cmp ecx, 0;  je .L_stk_0
    cmp ecx, 1;  je .L_stk_1
    cmp ecx, 2;  je .L_stk_2
    cmp ecx, 3;  je .L_stk_3
    cmp ecx, 4;  je .L_stk_4
    cmp ecx, 5;  je .L_stk_5
    cmp ecx, 6;  je .L_stk_6
    cmp ecx, 7;  je .L_stk_7
    cmp ecx, 8;  je .L_stk_8
    cmp ecx, 9;  je .L_stk_9
    cmp ecx, 10; je .L_stk_10
    cmp ecx, 11; je .L_stk_11
    jmp .L_step_next
.L_stk_0:  fxch st(1); jmp .L_step_next
.L_stk_1:  fxch st(2); jmp .L_step_next
.L_stk_2:  fld st(0); jmp .L_step_next
.L_stk_3:  fld st(1); jmp .L_step_next
.L_stk_4:  fst st(1); jmp .L_step_next
.L_stk_5:  fstp st(0); jmp .L_step_next
.L_stk_6:  ffree st(0); jmp .L_step_next
.L_stk_7:  fincstp; jmp .L_step_next
.L_stk_8:  fdecstp; jmp .L_step_next
.L_stk_9:  fld1; jmp .L_step_next
.L_stk_10: fldz; jmp .L_step_next
.L_stk_11: fxch st(4); jmp .L_step_next

/* --- op 12: X87_MEM_LD (effective addr = arena_base + ((mem_offset + b) & 0x3FFF)) --- */
.L_op_x87_mem_ld:
    movzx eax, word ptr [TC_REG + 254]
    add eax, ebx
    and eax, 0x3FFF
    mov DX_REG, [SP_REG + OFF_ARENA_PTR]
    add DX_REG, AX_REG
    cmp ecx, 0; je .L_xmld_0
    cmp ecx, 1; je .L_xmld_1
    cmp ecx, 2; je .L_xmld_2
    cmp ecx, 3; je .L_xmld_3
    cmp ecx, 4; je .L_xmld_4
    cmp ecx, 5; je .L_xmld_5
    jmp .L_step_next
.L_xmld_0: fld dword ptr [DX_REG]; jmp .L_step_next
.L_xmld_1: fld qword ptr [DX_REG]; jmp .L_step_next
.L_xmld_2: fld tbyte ptr [DX_REG]; jmp .L_step_next
.L_xmld_3: fild word ptr [DX_REG]; jmp .L_step_next
.L_xmld_4: fild dword ptr [DX_REG]; jmp .L_step_next
.L_xmld_5: fild qword ptr [DX_REG]; jmp .L_step_next

/* --- op 13: X87_MEM_ST --- */
.L_op_x87_mem_st:
    movzx eax, word ptr [TC_REG + 254]
    add eax, ebx
    and eax, 0x3FFF
    mov DX_REG, [SP_REG + OFF_ARENA_PTR]
    add DX_REG, AX_REG
    cmp ecx, 0; je .L_xmst_0
    cmp ecx, 1; je .L_xmst_1
    cmp ecx, 2; je .L_xmst_2
    cmp ecx, 3; je .L_xmst_3
    cmp ecx, 4; je .L_xmst_4
    cmp ecx, 5; je .L_xmst_5
    cmp ecx, 6; je .L_xmst_6
    cmp ecx, 7; je .L_xmst_7
    cmp ecx, 8; je .L_xmst_8
    cmp ecx, 9; je .L_xmst_9
    jmp .L_step_next
.L_xmst_0: fst dword ptr [DX_REG]; jmp .L_step_next
.L_xmst_1: fstp dword ptr [DX_REG]; jmp .L_step_next
.L_xmst_2: fst qword ptr [DX_REG]; jmp .L_step_next
.L_xmst_3: fstp qword ptr [DX_REG]; jmp .L_step_next
.L_xmst_4: fstp tbyte ptr [DX_REG]; jmp .L_step_next
.L_xmst_5: fist word ptr [DX_REG]; jmp .L_step_next
.L_xmst_6: fistp word ptr [DX_REG]; jmp .L_step_next
.L_xmst_7: fist dword ptr [DX_REG]; jmp .L_step_next
.L_xmst_8: fistp dword ptr [DX_REG]; jmp .L_step_next
.L_xmst_9: fistp qword ptr [DX_REG]; jmp .L_step_next

/* --- op 14: X87_CMP_BR --- */
.L_op_x87_cmp_br:
    cmp ecx, 0; je .L_cmp_0
    cmp ecx, 1; je .L_cmp_1
    cmp ecx, 2; je .L_cmp_2
    cmp ecx, 3; je .L_cmp_3
    cmp ecx, 4; je .L_cmp_4
    cmp ecx, 5; je .L_cmp_5
    jmp .L_step_next
.L_cmp_0: fcomi st(0), st(1);  jmp .L_cmp_cap
.L_cmp_1: fucomi st(0), st(1); jmp .L_cmp_cap
.L_cmp_2: fcomip st(0), st(1); jmp .L_cmp_cap
.L_cmp_3: fucomip st(0), st(1); jmp .L_cmp_cap
.L_cmp_4: fcom st(1); fnstsw ax; sahf; jmp .L_cmp_cap
.L_cmp_5: ftst;       fnstsw ax; sahf; jmp .L_cmp_cap

.L_cmp_cap:
    /* Build conditional-branch trace nibble using real Jcc + flag-preserving MOV/LEA */
    mov edx, 0
    ja .L_cc_ja
    jmp .L_cc_jb_chk
.L_cc_ja:
    lea edx, [edx + 1]
.L_cc_jb_chk:
    jb .L_cc_jb
    jmp .L_cc_je_chk
.L_cc_jb:
    lea edx, [edx + 2]
.L_cc_je_chk:
    je .L_cc_je
    jmp .L_cc_jp_chk
.L_cc_je:
    lea edx, [edx + 4]
.L_cc_jp_chk:
    jp .L_cc_jp
    jmp .L_cc_done
.L_cc_jp:
    lea edx, [edx + 8]
.L_cc_done:
    PUSHF_OP
    POP_AX
    and eax, 0x45               /* CF|PF|ZF */
    mov dword ptr [SP_REG + OFF_EFLAGS], eax
    mov ecx, dword ptr [SP_REG + OFF_BTRACE]
    shl ecx, 4
    or ecx, edx
    mov dword ptr [SP_REG + OFF_BTRACE], ecx
    /* If b == 1, fold classification code (0=UNORD,1=LT,2=EQ,3=GT) into gpr_out */
    test ebx, 1
    jz .L_step_next
    mov ecx, dword ptr [SP_REG + OFF_GPROUT]
    shl ecx, 2
    test edx, 8
    jnz .L_br_code_set          /* 0 = unordered */
    test edx, 2
    jz .L_br_chk_eq
    or ecx, 1                   /* 1 = less */
    jmp .L_br_code_set
.L_br_chk_eq:
    test edx, 4
    jz .L_br_gt
    or ecx, 2                   /* 2 = equal */
    jmp .L_br_code_set
.L_br_gt:
    or ecx, 3                   /* 3 = greater */
.L_br_code_set:
    mov dword ptr [SP_REG + OFF_GPROUT], ecx
    jmp .L_step_next

/* --- op 15: X87_ENV_RT (round-trip save -> clobber -> restore) --- */
.L_op_x87_env_rt:
    cmp ecx, 0; je .L_env_0
    cmp ecx, 1; je .L_env_1
    cmp ecx, 2; je .L_env_2
    jmp .L_step_next
.L_env_0:
    /* fnstenv -> clobber CW & SW -> fldenv */
    fnstenv [SP_REG + OFF_ENV_SCRATCH]
    mov word ptr [SP_REG + OFF_TMP_CW], 0x0F7F
    fldcw word ptr [SP_REG + OFF_TMP_CW]
    fnclex
    fldenv [SP_REG + OFF_ENV_SCRATCH]
    jmp .L_step_next
.L_env_1:
    /* fnsave -> clobber x87 -> frstor */
    fnsave [SP_REG + OFF_ENV_SCRATCH]
    fld1
    fld1
    faddp st(1), st(0)
    frstor [SP_REG + OFF_ENV_SCRATCH]
    jmp .L_step_next
.L_env_2:
    /* fxsave -> clobber XMM0 & x87 -> fxrstor */
    fxsave [SP_REG + OFF_ENV_SCRATCH]
    xorps xmm0, xmm0
    fninit
    fld1
    fxrstor [SP_REG + OFF_ENV_SCRATCH]
    jmp .L_step_next

/* --- op 16: MMX_ALU --- */
.L_op_mmx_alu:
    movzx eax, word ptr [TC_REG + 254]
    add eax, ebx
    and eax, 0x3FFF
    mov DX_REG, [SP_REG + OFF_ARENA_PTR]
    add DX_REG, AX_REG
    cmp ecx, 0; je .L_mmx_0
    cmp ecx, 1; je .L_mmx_1
    cmp ecx, 2; je .L_mmx_2
    cmp ecx, 3; je .L_mmx_3
    cmp ecx, 4; je .L_mmx_4
    cmp ecx, 5; je .L_mmx_5
    cmp ecx, 6; je .L_mmx_6
    cmp ecx, 7; je .L_mmx_7
    cmp ecx, 8; je .L_mmx_8
    cmp ecx, 9; je .L_mmx_9
    cmp ecx, 10; je .L_mmx_10
    cmp ecx, 11; je .L_mmx_11
    cmp ecx, 12; je .L_mmx_12
    cmp ecx, 13; je .L_mmx_13
    cmp ecx, 14; je .L_mmx_14
    cmp ecx, 15; je .L_mmx_15
    cmp ecx, 16; je .L_mmx_16
    cmp ecx, 17; je .L_mmx_17
    cmp ecx, 18; je .L_mmx_18
    cmp ecx, 19; je .L_mmx_19
    cmp ecx, 20; je .L_mmx_20
    cmp ecx, 21; je .L_mmx_21
    jmp .L_step_next
.L_mmx_0: paddd mm0, mm1; jmp .L_step_next
.L_mmx_1: psubd mm2, mm3; jmp .L_step_next
.L_mmx_2: pmullw mm4, mm5; jmp .L_step_next
.L_mmx_3: pxor mm6, mm7; jmp .L_step_next
.L_mmx_4: movq mm0, qword ptr [DX_REG]; jmp .L_step_next
.L_mmx_5: movq qword ptr [DX_REG], mm0; jmp .L_step_next
.L_mmx_6: movq mm1, qword ptr [TC_REG + 240]; jmp .L_step_next
.L_mmx_7:
    movq mm0, qword ptr [TC_REG + 240]
    movq mm4, mm0
    paddd mm0, mm1
    jmp .L_step_next
.L_mmx_8: movntq qword ptr [DX_REG], mm0; sfence; jmp .L_step_next
.L_mmx_9: movd dword ptr [DX_REG], mm0; jmp .L_step_next
.L_mmx_10: movd mm3, dword ptr [DX_REG]; jmp .L_step_next
.L_mmx_11: pinsrw mm5, word ptr [DX_REG], 1; jmp .L_step_next
.L_mmx_12: pmulhw mm0, mm1; jmp .L_step_next
.L_mmx_13: pmulhuw mm2, mm3; jmp .L_step_next
.L_mmx_14: pmaddwd mm4, mm5; jmp .L_step_next
.L_mmx_15: packuswb mm0, mm2; jmp .L_step_next
.L_mmx_16: pshufw mm3, mm1, 0x39; jmp .L_step_next
.L_mmx_17: punpcklbw mm0, dword ptr [DX_REG]; jmp .L_step_next
.L_mmx_18: punpcklwd mm0, dword ptr [DX_REG]; jmp .L_step_next
.L_mmx_19: punpckldq mm0, dword ptr [DX_REG]; jmp .L_step_next
.L_mmx_20: psraw mm0, 3; psrad mm2, 5; jmp .L_step_next
.L_mmx_21: pmovmskb eax, mm0; movd mm6, eax; jmp .L_step_next

/* --- op 17: MMX_XMM_CVT --- */
.L_op_mmx_xmm_cvt:
    cmp ecx, 0; je .L_mxc_0
    cmp ecx, 1; je .L_mxc_1
    cmp ecx, 2; je .L_mxc_2
    cmp ecx, 3; je .L_mxc_3
    cmp ecx, 4; je .L_mxc_4
    cmp ecx, 5; je .L_mxc_5
    cmp ecx, 6; je .L_mxc_6
    cmp ecx, 7; je .L_mxc_7
    jmp .L_step_next
.L_mxc_0: cvtpi2ps xmm0, mm0; jmp .L_step_next
.L_mxc_1: cvtps2pi mm0, xmm0; jmp .L_step_next
.L_mxc_2: cvttps2pi mm1, xmm0; jmp .L_step_next
.L_mxc_3: cvtpi2pd xmm1, mm0; jmp .L_step_next
.L_mxc_4: cvtpd2pi mm0, xmm1; jmp .L_step_next
.L_mxc_5: cvttpd2pi mm1, xmm1; jmp .L_step_next
.L_mxc_6: movq2dq xmm2, mm0; jmp .L_step_next
.L_mxc_7: movdq2q mm2, xmm2; jmp .L_step_next

/* --- op 18: EMMS --- */
.L_op_emms:
    emms
    jmp .L_step_next

/* --- op 19: SSE_ADD --- */
.L_op_sse_add:
    cmp ecx, 0; je .L_sadd_0
    cmp ecx, 1; je .L_sadd_1
    cmp ecx, 2; je .L_sadd_2
    cmp ecx, 3; je .L_sadd_3
    cmp ecx, 4; je .L_sadd_4
    cmp ecx, 5; je .L_sadd_5
    cmp ecx, 6; je .L_sadd_6
    cmp ecx, 7; je .L_sadd_7
    jmp .L_step_next
.L_sadd_0: addps xmm0, xmm1; jmp .L_step_next
.L_sadd_1: addss xmm0, xmm1; jmp .L_step_next
.L_sadd_2: addpd xmm0, xmm1; jmp .L_step_next
.L_sadd_3: addsd xmm0, xmm1; jmp .L_step_next
.L_sadd_4: addps xmm2, xmm3; jmp .L_step_next
.L_sadd_5: addpd xmm4, xmm5; jmp .L_step_next
.L_sadd_6: addss xmm6, xmm7; jmp .L_step_next
.L_sadd_7: addsd xmm6, xmm7; jmp .L_step_next

/* --- op 20: SSE_SUB --- */
.L_op_sse_sub:
    cmp ecx, 0; je .L_ssub_0
    cmp ecx, 1; je .L_ssub_1
    cmp ecx, 2; je .L_ssub_2
    cmp ecx, 3; je .L_ssub_3
    cmp ecx, 4; je .L_ssub_4
    cmp ecx, 5; je .L_ssub_5
    cmp ecx, 6; je .L_ssub_6
    cmp ecx, 7; je .L_ssub_7
    jmp .L_step_next
.L_ssub_0: subps xmm0, xmm1; jmp .L_step_next
.L_ssub_1: subss xmm0, xmm1; jmp .L_step_next
.L_ssub_2: subpd xmm0, xmm1; jmp .L_step_next
.L_ssub_3: subsd xmm0, xmm1; jmp .L_step_next
.L_ssub_4: subps xmm2, xmm3; jmp .L_step_next
.L_ssub_5: subpd xmm4, xmm5; jmp .L_step_next
.L_ssub_6: subss xmm6, xmm7; jmp .L_step_next
.L_ssub_7: subsd xmm6, xmm7; jmp .L_step_next

/* --- op 21: SSE_MUL --- */
.L_op_sse_mul:
    cmp ecx, 0; je .L_smul_0
    cmp ecx, 1; je .L_smul_1
    cmp ecx, 2; je .L_smul_2
    cmp ecx, 3; je .L_smul_3
    cmp ecx, 4; je .L_smul_4
    cmp ecx, 5; je .L_smul_5
    cmp ecx, 6; je .L_smul_6
    cmp ecx, 7; je .L_smul_7
    jmp .L_step_next
.L_smul_0: mulps xmm0, xmm1; jmp .L_step_next
.L_smul_1: mulss xmm0, xmm1; jmp .L_step_next
.L_smul_2: mulpd xmm0, xmm1; jmp .L_step_next
.L_smul_3: mulsd xmm0, xmm1; jmp .L_step_next
.L_smul_4: mulps xmm2, xmm3; jmp .L_step_next
.L_smul_5: mulpd xmm4, xmm5; jmp .L_step_next
.L_smul_6: mulss xmm6, xmm7; jmp .L_step_next
.L_smul_7: mulsd xmm6, xmm7; jmp .L_step_next

/* --- op 22: SSE_DIV_SQRT --- */
.L_op_sse_div_sqrt:
    cmp ecx, 0; je .L_sds_0
    cmp ecx, 1; je .L_sds_1
    cmp ecx, 2; je .L_sds_2
    cmp ecx, 3; je .L_sds_3
    cmp ecx, 4; je .L_sds_4
    cmp ecx, 5; je .L_sds_5
    cmp ecx, 6; je .L_sds_6
    cmp ecx, 7; je .L_sds_7
    jmp .L_step_next
.L_sds_0: divps xmm0, xmm1; jmp .L_step_next
.L_sds_1: divss xmm0, xmm1; jmp .L_step_next
.L_sds_2: divpd xmm0, xmm1; jmp .L_step_next
.L_sds_3: divsd xmm0, xmm1; jmp .L_step_next
.L_sds_4: sqrtps xmm0, xmm0; jmp .L_step_next
.L_sds_5: sqrtss xmm0, xmm0; jmp .L_step_next
.L_sds_6: sqrtpd xmm0, xmm0; jmp .L_step_next
.L_sds_7: sqrtsd xmm0, xmm0; jmp .L_step_next

/* --- op 23: SSE_MINMAX_CMP --- */
.L_op_sse_minmax_cmp:
    cmp ecx, 0; je .L_smm_0
    cmp ecx, 1; je .L_smm_1
    cmp ecx, 2; je .L_smm_2
    cmp ecx, 3; je .L_smm_3
    cmp ecx, 4; je .L_smm_4
    cmp ecx, 5; je .L_smm_5
    cmp ecx, 6; je .L_smm_6
    cmp ecx, 7; je .L_smm_7
    jmp .L_step_next
.L_smm_0: minps xmm0, xmm1; jmp .L_step_next
.L_smm_1: maxps xmm0, xmm1; jmp .L_step_next
.L_smm_2: minpd xmm0, xmm1; jmp .L_step_next
.L_smm_3: maxpd xmm0, xmm1; jmp .L_step_next
.L_smm_4: comiss xmm0, xmm1;  jmp .L_cmp_cap
.L_smm_5: ucomiss xmm0, xmm1; jmp .L_cmp_cap
.L_smm_6: comisd xmm0, xmm1;  jmp .L_cmp_cap
.L_smm_7: ucomisd xmm0, xmm1; jmp .L_cmp_cap

/* --- op 24: SSE_CVT_FP --- */
.L_op_sse_cvt_fp:
    cmp ecx, 0; je .L_scf_0
    cmp ecx, 1; je .L_scf_1
    cmp ecx, 2; je .L_scf_2
    cmp ecx, 3; je .L_scf_3
    cmp ecx, 4; je .L_scf_4
    cmp ecx, 5; je .L_scf_5
    cmp ecx, 6; je .L_scf_6
    cmp ecx, 7; je .L_scf_7
    cmp ecx, 8; je .L_scf_8
    cmp ecx, 9; je .L_scf_9
    jmp .L_step_next
.L_scf_0: cvtps2pd xmm2, xmm0; jmp .L_step_next
.L_scf_1: cvtpd2ps xmm3, xmm2; jmp .L_step_next
.L_scf_2: cvtss2sd xmm4, xmm0; jmp .L_step_next
.L_scf_3: cvtsd2ss xmm5, xmm4; jmp .L_step_next
.L_scf_4: cvtdq2ps xmm0, xmm2; jmp .L_step_next
.L_scf_5: cvtps2dq xmm2, xmm0; jmp .L_step_next
.L_scf_6: cvttps2dq xmm3, xmm0; jmp .L_step_next
.L_scf_7: cvtdq2pd xmm4, xmm2; jmp .L_step_next
.L_scf_8: cvtpd2dq xmm2, xmm4; jmp .L_step_next
.L_scf_9: cvttpd2dq xmm3, xmm4; jmp .L_step_next

/* --- op 25: SSE_CVT_GPR --- */
.L_op_sse_cvt_gpr:
    cmp ecx, 0; je .L_scg_0
    cmp ecx, 1; je .L_scg_1
    cmp ecx, 2; je .L_scg_2
    cmp ecx, 3; je .L_scg_3
    cmp ecx, 4; je .L_scg_4
    cmp ecx, 5; je .L_scg_5
    jmp .L_step_next
.L_scg_0: cvtss2si eax, xmm0;  mov dword ptr [SP_REG + OFF_GPROUT], eax; jmp .L_step_next
.L_scg_1: cvttss2si eax, xmm0; mov dword ptr [SP_REG + OFF_GPROUT], eax; jmp .L_step_next
.L_scg_2: cvtsd2si eax, xmm0;  mov dword ptr [SP_REG + OFF_GPROUT], eax; jmp .L_step_next
.L_scg_3: cvttsd2si eax, xmm0; mov dword ptr [SP_REG + OFF_GPROUT], eax; jmp .L_step_next
.L_scg_4: cvtsi2ss xmm0, dword ptr [TC_REG + 28]; jmp .L_step_next
.L_scg_5: cvtsi2sd xmm0, dword ptr [TC_REG + 28]; jmp .L_step_next

/* --- op 26: SSE_SHUF_INT --- */
.L_op_sse_shuf_int:
    cmp ecx, 0; je .L_ssi_0
    cmp ecx, 1; je .L_ssi_1
    cmp ecx, 2; je .L_ssi_2
    cmp ecx, 3; je .L_ssi_3
    cmp ecx, 4; je .L_ssi_4
    cmp ecx, 5; je .L_ssi_5
    cmp ecx, 6; je .L_ssi_6
    cmp ecx, 7; je .L_ssi_7
    cmp ecx, 8; je .L_ssi_8
    cmp ecx, 9; je .L_ssi_9
    cmp ecx, 10; je .L_ssi_10
    cmp ecx, 11; je .L_ssi_11
    jmp .L_step_next
.L_ssi_0: shufps xmm0, xmm1, 0x4E; jmp .L_step_next
.L_ssi_1: shufpd xmm0, xmm1, 0x01; jmp .L_step_next
.L_ssi_2: pshufd xmm2, xmm3, 0x1B; jmp .L_step_next
.L_ssi_3: paddd xmm4, xmm5; jmp .L_step_next
.L_ssi_4: xorps xmm0, xmm1; jmp .L_step_next
.L_ssi_5: movaps xmm6, xmm0; jmp .L_step_next
.L_ssi_6: movaps xmm7, xmm1; jmp .L_step_next
.L_ssi_7: movaps xmm0, xmm6; jmp .L_step_next
.L_ssi_8:
    paddd xmm0, xmm4
    psubd xmm1, xmm5
    pxor  xmm2, xmm6
    paddw xmm3, xmm7
    pshufd xmm4, xmm0, 0x1B
    pshufd xmm5, xmm1, 0x4E
    paddq xmm6, xmm2
    psubq xmm7, xmm3
    jmp .L_step_next
.L_ssi_9:
    addps xmm0, xmm4
    mulps xmm1, xmm5
    subps xmm2, xmm6
    addps xmm3, xmm7
    shufps xmm4, xmm2, 0x8D
    shufps xmm5, xmm3, 0x27
    addps xmm6, xmm0
    mulps xmm7, xmm1
    jmp .L_step_next
.L_ssi_10:
    shufps xmm0, xmm7, 0xE4
    shufpd xmm1, xmm6, 0x01
    pshufd xmm2, xmm5, 0x39
    pshufd xmm3, xmm4, 0xC6
    xorps xmm4, xmm0
    xorps xmm5, xmm1
    paddd xmm6, xmm2
    psubd xmm7, xmm3
    jmp .L_step_next
.L_ssi_11:
    punpckldq xmm0, xmm4
    punpckhdq xmm1, xmm5
    packssdw  xmm2, xmm6
    packuswb  xmm3, xmm7
    movdqa    xmm4, xmm0
    movdqa    xmm5, xmm1
    pxor      xmm6, xmm2
    por       xmm7, xmm3
    jmp .L_step_next

/* --- op 27: SSE_MEM_LD --- */
.L_op_sse_mem_ld:
    movzx eax, word ptr [TC_REG + 254]
    add eax, ebx
    and eax, 0x3FFF
    mov DX_REG, [SP_REG + OFF_ARENA_PTR]
    add DX_REG, AX_REG
    cmp ecx, 0; je .L_smld_0
    cmp ecx, 1; je .L_smld_1
    cmp ecx, 2; je .L_smld_2
    cmp ecx, 3; je .L_smld_3
    cmp ecx, 4; je .L_smld_4
    cmp ecx, 5; je .L_smld_5
    cmp ecx, 6; je .L_smld_6
    cmp ecx, 7; je .L_smld_7
    jmp .L_step_next
.L_smld_0: movaps xmm0, [DX_REG]; jmp .L_step_next
.L_smld_1: movups xmm0, [DX_REG]; jmp .L_step_next
.L_smld_2: movapd xmm1, [DX_REG]; jmp .L_step_next
.L_smld_3: movupd xmm1, [DX_REG]; jmp .L_step_next
.L_smld_4: movdqa xmm2, [DX_REG]; jmp .L_step_next
.L_smld_5: movdqu xmm2, [DX_REG]; jmp .L_step_next
.L_smld_6: movss xmm0, dword ptr [DX_REG]; jmp .L_step_next
.L_smld_7: movsd xmm0, qword ptr [DX_REG]; jmp .L_step_next

/* --- op 28: SSE_MEM_ST --- */
.L_op_sse_mem_st:
    movzx eax, word ptr [TC_REG + 254]
    add eax, ebx
    and eax, 0x3FFF
    mov DX_REG, [SP_REG + OFF_ARENA_PTR]
    add DX_REG, AX_REG
    cmp ecx, 0; je .L_smst_0
    cmp ecx, 1; je .L_smst_1
    cmp ecx, 2; je .L_smst_2
    cmp ecx, 3; je .L_smst_3
    cmp ecx, 4; je .L_smst_4
    cmp ecx, 5; je .L_smst_5
    cmp ecx, 6; je .L_smst_6
    cmp ecx, 7; je .L_smst_7
    cmp ecx, 8; je .L_smst_8
    cmp ecx, 9; je .L_smst_9
    jmp .L_step_next
.L_smst_0: movaps [DX_REG], xmm0; jmp .L_step_next
.L_smst_1: movups [DX_REG], xmm0; jmp .L_step_next
.L_smst_2: movapd [DX_REG], xmm1; jmp .L_step_next
.L_smst_3: movupd [DX_REG], xmm1; jmp .L_step_next
.L_smst_4: movdqa [DX_REG], xmm2; jmp .L_step_next
.L_smst_5: movdqu [DX_REG], xmm2; jmp .L_step_next
.L_smst_6: movss dword ptr [DX_REG], xmm0; jmp .L_step_next
.L_smst_7: movsd qword ptr [DX_REG], xmm0; jmp .L_step_next
.L_smst_8: movntps [DX_REG], xmm0; sfence; jmp .L_step_next
.L_smst_9: movntdq [DX_REG], xmm2; sfence; jmp .L_step_next

/* --- op 29: SSE_X87_BRIDGE (stack-local aligned scratch, never faults) --- */
.L_op_sse_x87_bridge:
    cmp ecx, 0; je .L_brg_0
    cmp ecx, 1; je .L_brg_1
    cmp ecx, 2; je .L_brg_2
    cmp ecx, 3; je .L_brg_3
    jmp .L_step_next
.L_brg_0:
    fst dword ptr [SP_REG + OFF_BRIDGE]
    movss xmm0, dword ptr [SP_REG + OFF_BRIDGE]
    jmp .L_step_next
.L_brg_1:
    fst qword ptr [SP_REG + OFF_BRIDGE]
    movsd xmm0, qword ptr [SP_REG + OFF_BRIDGE]
    jmp .L_step_next
.L_brg_2:
    movss dword ptr [SP_REG + OFF_BRIDGE], xmm0
    fld dword ptr [SP_REG + OFF_BRIDGE]
    jmp .L_step_next
.L_brg_3:
    movsd qword ptr [SP_REG + OFF_BRIDGE], xmm0
    fld qword ptr [SP_REG + OFF_BRIDGE]
    jmp .L_step_next

/* --- op 30: X87_TRIG (a=0:fsin, 1:fcos, 2:fsincos, 3:fptan) --- */
.L_op_x87_trig:
    cmp ecx, 0; je .L_trig_0
    cmp ecx, 1; je .L_trig_1
    cmp ecx, 2; je .L_trig_2
    cmp ecx, 3; je .L_trig_3
    jmp .L_step_next
.L_trig_0: fsin;    jmp .L_step_next
.L_trig_1: fcos;    jmp .L_step_next
.L_trig_2: fsincos; jmp .L_step_next
.L_trig_3: fptan;   jmp .L_step_next

.L_step_next:
    inc dword ptr [SP_REG + OFF_STEP_IDX]
    jmp .L_step_loop

.L_repeat_next:
    dec dword ptr [SP_REG + OFF_REP_LEFT]
    jnz .L_repeat_loop

.L_exec_end:
    jmp .L_capture

/* Redirect target for signal/VEH handler on guarded fault inside [exec_begin, exec_end) */
.L_fault_recover:
    mov TC_REG, [SP_REG + OFF_TC_PTR]
    mov RES_REG, [SP_REG + OFF_RES_PTR]

/* ============================================================================
 * Post-execution architectural state capture (NON-CONTAMINATING ORDER)
 *   1. FXSAVE FIRST  (zero side effect on FCW; captures ST0..ST7, XMM0..XMM7, CW, SW, FTW, MXCSR)
 *   2. FNSTENV AFTER (captures full 16-bit Tag Word tw_after ONLY; CW never read after!)
 * ============================================================================ */
.L_capture:
    fxsave [SP_REG + OFF_FXSAVE]
    fnstenv [SP_REG + OFF_FNENV]

    /* Extract cw_after, sw_after, ftw_after, top_after, mxcsr_after from FXSAVE */
    movzx eax, word ptr [SP_REG + OFF_FXSAVE + 0]
    mov word ptr [RES_REG + 8], ax          /* cw_after */
    movzx eax, word ptr [SP_REG + OFF_FXSAVE + 2]
    mov word ptr [RES_REG + 10], ax         /* sw_after */
    shr eax, 11
    and eax, 7
    mov byte ptr [RES_REG + 15], al         /* top_after */
    movzx eax, byte ptr [SP_REG + OFF_FXSAVE + 4]
    mov byte ptr [RES_REG + 14], al         /* ftw_after (abridged 8-bit) */
    mov eax, dword ptr [SP_REG + OFF_FXSAVE + 24]
    mov dword ptr [RES_REG + 24], eax       /* mxcsr_after */

    /* Extract full 16-bit Tag Word tw_after from FNSTENV (+8) */
    movzx eax, word ptr [SP_REG + OFF_FNENV + 8]
    mov word ptr [RES_REG + 12], ax         /* tw_after */

    /* Store captured eflags, branch_trace, gpr_out */
    mov eax, dword ptr [SP_REG + OFF_EFLAGS]
    mov word ptr [RES_REG + 34], ax
    mov eax, dword ptr [SP_REG + OFF_BTRACE]
    mov dword ptr [RES_REG + 36], eax
    mov eax, dword ptr [SP_REG + OFF_GPROUT]
    mov dword ptr [RES_REG + 40], eax

    /* Copy fault info from fault_out if non-NULL and fault_class != 0 */
    mov DX_REG, [SP_REG + OFF_FAULT_PTR]
    test DX_REG, DX_REG
    jz .L_no_fault_copy
    movzx eax, byte ptr [DX_REG + 0]
    mov byte ptr [RES_REG + 44], al         /* fault_class */
    test eax, eax
    jz .L_no_fault_copy
    movzx eax, byte ptr [DX_REG + 1]
    mov byte ptr [RES_REG + 45], al         /* fault_step */
    mov eax, dword ptr [DX_REG + 4]
    mov dword ptr [RES_REG + 48], eax       /* raw_fault_vec_or_sig */
    mov eax, dword ptr [DX_REG + 8]
    mov dword ptr [RES_REG + 52], eax       /* raw_fault_err */
    mov eax, dword ptr [DX_REG + 12]
    mov dword ptr [RES_REG + 56], eax       /* raw_fault_addr_off */
.L_no_fault_copy:

    /* Copy ST0..ST7 (8 x 10 bytes) from FXSAVE[32 + i*16] to RES_REG[64 + i*10] */
    xor ecx, ecx
.L_copy_st:
    /* src = SP_REG + OFF_FXSAVE + 32 + ecx*16 */
    mov eax, ecx
    shl eax, 4
    lea BX_REG, [SP_REG + OFF_FXSAVE + 32 + AX_REG]
    /* dst = RES_REG + 64 + ecx*10 */
    mov eax, ecx
    shl eax, 3
    lea eax, [eax + ecx * 2 + 64]
    lea DX_REG, [RES_REG + AX_REG]
    mov eax, dword ptr [BX_REG + 0]
    mov dword ptr [DX_REG + 0], eax
    mov eax, dword ptr [BX_REG + 4]
    mov dword ptr [DX_REG + 4], eax
    movzx eax, word ptr [BX_REG + 8]
    mov word ptr [DX_REG + 8], ax
    inc ecx
    cmp ecx, 8
    jb .L_copy_st

    /* Copy XMM0..XMM7 (8 x 16 bytes = 32 dwords) from FXSAVE[160] to RES_REG[144] */
    xor ecx, ecx
.L_copy_xmm:
    mov eax, dword ptr [SP_REG + OFF_FXSAVE + 160 + CX_REG * 4]
    mov dword ptr [RES_REG + 144 + CX_REG * 4], eax
    inc ecx
    cmp ecx, 32
    jb .L_copy_xmm

    /* Verify arena canaries (never touches Page 2!) -> canary_ok */
    mov DX_REG, [SP_REG + OFF_ARENA_PTR]
    xor ebx, ebx

    /* Bit 0: Lead canary [0x0000..0x003F] == 0xA5 */
    mov ecx, 16
    mov AX_REG, DX_REG
.L_chk_lead:
    cmp dword ptr [AX_REG], 0xA5A5A5A5
    jne .L_lead_fail
    add AX_REG, 4
    dec ecx
    jnz .L_chk_lead
    or ebx, 1
.L_lead_fail:

    /* Bit 1: Trail canaries [0x00C0..0x00FF] and [0x1040..0x107F] == 0x5A */
    mov ecx, 16
    lea AX_REG, [DX_REG + 0x00C0]
.L_chk_tr0:
    cmp dword ptr [AX_REG], 0x5A5A5A5A
    jne .L_trail_fail
    add AX_REG, 4
    dec ecx
    jnz .L_chk_tr0
    mov ecx, 16
    lea AX_REG, [DX_REG + 0x1040]
.L_chk_tr1:
    cmp dword ptr [AX_REG], 0x5A5A5A5A
    jne .L_trail_fail
    add AX_REG, 4
    dec ecx
    jnz .L_chk_tr1
    or ebx, 2
.L_trail_fail:

    /* Bit 2: Read-Only Page 3 [0x3000..0x303F] == 0x3C */
    mov ecx, 16
    lea AX_REG, [DX_REG + 0x3000]
.L_chk_ro:
    cmp dword ptr [AX_REG], 0x3C3C3C3C
    jne .L_ro_fail
    add AX_REG, 4
    dec ecx
    jnz .L_chk_ro
    or ebx, 4
.L_ro_fail:
    mov byte ptr [RES_REG + 46], bl

    /* Copy 64-byte mem_out snapshot from RW Page 0 or Page 0->1 crossing window */
    movzx eax, word ptr [TC_REG + 254]
    cmp eax, 0x0FC0
    jb .L_mem_win_p0
    cmp eax, 0x103F
    ja .L_mem_win_p0
    lea BX_REG, [DX_REG + 0x0FE0]
    jmp .L_copy_mem_out
.L_mem_win_p0:
    lea BX_REG, [DX_REG + 0x0040]
.L_copy_mem_out:
    xor ecx, ecx
.L_copy_mem_loop:
    mov eax, dword ptr [BX_REG + CX_REG * 4]
    mov dword ptr [RES_REG + 272 + CX_REG * 4], eax
    inc ecx
    cmp ecx, 16
    jb .L_copy_mem_loop

    /* Restore clean x87 + caller host FCW/MXCSR and verify host_clean */
    fninit
    fldcw word ptr [SP_REG + OFF_HOST_FCW]
    ldmxcsr dword ptr [SP_REG + OFF_HOST_MXCSR]

    xor ebx, ebx
    fnstcw word ptr [SP_REG + OFF_TMP_CW]
    movzx eax, word ptr [SP_REG + OFF_TMP_CW]
    movzx ecx, word ptr [SP_REG + OFF_HOST_FCW]
    cmp eax, ecx
    jne .L_host_cw_dirty
    or ebx, 1
.L_host_cw_dirty:
    stmxcsr dword ptr [SP_REG + OFF_TMP_MXCSR]
    mov eax, dword ptr [SP_REG + OFF_TMP_MXCSR]
    cmp eax, dword ptr [SP_REG + OFF_HOST_MXCSR]
    jne .L_host_mx_dirty
    or ebx, 2
.L_host_mx_dirty:
    mov byte ptr [RES_REG + 47], bl

#if defined(__x86_64__)
#  if defined(_WIN32) || defined(__CYGWIN__)
    movdqa xmm6, [rsp + OFF_WIN_XMM6]
    movdqa xmm7, [rsp + OFF_WIN_XMM7]
#  endif
    mov rsp, rbp
    pop r15
    pop r14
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
.size FPU_EXEC_SYM, .-FPU_EXEC_SYM
#endif

/* ============================================================================
 * Export trap window addresses for OS signal / VEH handlers (0 PIC relocs on i386)
 * ============================================================================ */
.globl FPU_TRAP_SYM
#if !defined(_WIN32) && !defined(__CYGWIN__)
.type FPU_TRAP_SYM, @function
#endif
FPU_TRAP_SYM:
#if defined(__x86_64__)
#  if defined(_WIN32) || defined(__CYGWIN__)
    mov rdx, rcx
#  else
    mov rdx, rdi
#  endif
    lea rax, [rip + .L_exec_begin]
    mov [rdx + 0], rax
    lea rax, [rip + .L_exec_end]
    mov [rdx + 8], rax
    lea rax, [rip + .L_fault_recover]
    mov [rdx + 16], rax
    ret
#elif defined(__i386__)
    mov edx, [esp + 4]
    call .L_fpu_pic_base
.L_fpu_pic_base:
    pop eax
    lea ecx, [eax + (.L_exec_begin - .L_fpu_pic_base)]
    mov [edx + 0], ecx
    lea ecx, [eax + (.L_exec_end - .L_fpu_pic_base)]
    mov [edx + 4], ecx
    lea ecx, [eax + (.L_fault_recover - .L_fpu_pic_base)]
    mov [edx + 8], ecx
    ret
#endif

#if !defined(_WIN32) && !defined(__CYGWIN__)
.size FPU_TRAP_SYM, .-FPU_TRAP_SYM
.section .note.GNU-stack,"",@progbits
#endif
