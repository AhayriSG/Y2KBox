; Y2KBox 32-bit Multiboot Ring-0 CR0.TS (#NM) / CR0.EM (#UD) / CR4.OSFXSR (#UD)
; and Windows-XP-Style Lazy FPU/MMX Context-Switch Regression Guest (T35).
;
; Directly tests architectural exception gating and state preservation for:
;   Group 1: CR0.TS=1 -> #NM (vector 7) with zero x87/MMX/XMM state mutation on
;            EMMS, MOVQ2DQ, MOVDQ2Q, CVTPI2PS/PD (reg & m64), CVTPS2PI/PD2PI
;            (reg & mem), CVTTPS2PI/PD2PI (reg & mem), plus control ops
;            (PADDB, ADDPS, FLD, FXSAVE, FXRSTOR, FWAIT).
;   Group 2: End-to-end Windows XP lazy FPU/MMX context switch (KiTrap07)
;            reproducer for Joint Operations: Typhoon Rising (T35):
;            Thread A in MMX mode (FTW=0xFF) -> preempt -> Thread B uses x87 ->
;            switch back with CR0.TS=1 -> Thread A executes EMMS then FLD/FSTP.
;            Verifies #NM fires on EMMS (not FLD), Thread B's FXSAVE stays
;            intact, and FLD/FSTP yields 1023.0f (0x447FC000) without #IS NaN.
;   Group 3: Lazy KiTrap07 context switch on MOVQ2DQ, MOVDQ2Q, CVTPI2PS,
;            CVTPI2PD, CVTPS2PI, CVTPD2PI, CVTTPS2PI, CVTTPD2PI (verifies
;            Thread A's restored inputs are used and Thread B's state survives).
;   Group 4: CR0.EM=1 -> #UD (vector 6), both with CR0.TS=0 and CR0.TS=1
;            (verifying #UD takes priority over #NM per Intel SDM Table 2-2).
;   Group 5: CR4.OSFXSR=0 gate: EMMS succeeds (MMX-only), while MOVQ2DQ,
;            MOVDQ2Q, CVTPI2PS/PD, CVTPS2PI/PD2PI, CVTTPS2PI/PD2PI raise #UD.
;   Group 6: EMMS forbidden prefixes (66/F2/F3 0F 77 -> #UD) and 16-byte
;            alignment gating (#GP(0) on unaligned CVTPD2PI/CVTTPD2PI m128;
;            success on aligned m128 and unaligned m64 for CVTPI2P*/CVT*PS2PI).
;
; Build: nasm -fbin -Werror xp/fpuverify/fpu_cr0_guest.asm -o fpu_cr0_guest.bin
;
; SPDX-License-Identifier: GPL-2.0-or-later

bits 32
org 0x00100000

MB_MAGIC     equ 0x1BADB002
MB_FLAGS     equ 0x00010000      ; AOUT kludge
MB_CHECKSUM  equ -(MB_MAGIC + MB_FLAGS)

; CR0 bits
CR0_MP       equ 0x00000002
CR0_EM       equ 0x00000004
CR0_TS       equ 0x00000008
CR0_NE       equ 0x00000020

; CR4 bits
CR4_OSFXSR     equ 0x00000200
CR4_OSXMMEXCPT equ 0x00000400

section .text
align 4
mb_header:
    dd MB_MAGIC
    dd MB_FLAGS
    dd MB_CHECKSUM
    dd mb_header                 ; header_addr
    dd mb_header                 ; load_addr
    dd 0                         ; load_end_addr (entire file)
    dd _bss_end                  ; bss_end_addr
    dd _start                    ; entry_addr

; =============================================================================
; Helper Macros
; =============================================================================

; Emit null-terminated string to isa-debugcon (port 0x402)
%macro DBG_PRINT 1
    mov esi, %1
    call dbg_puts
%endmacro

; Set clean baseline CR0 (MP=1, NE=1, EM=0, TS=0) and CR4 (OSFXSR=1, OSXMMEXCPT=1)
%macro RESET_CTRL_REGS 0
    mov eax, cr0
    and eax, ~(CR0_EM | CR0_TS)
    or  eax, (CR0_MP | CR0_NE)
    mov cr0, eax
    mov eax, cr4
    or  eax, (CR4_OSFXSR | CR4_OSXMMEXCPT)
    mov cr4, eax
%endmacro

; Probe a single instruction under current CR0/CR4 and assert expected vector
; %1 = test name label, %2 = expected vector (0=none, 6=#UD, 7=#NM, 13=#GP)
; %3 = expected fault_err (0 for non-#GP or #GP(0)), %4 = instruction(s) to execute
%macro PROBE_INSN 4
    mov dword [nm_mode], 0
    mov dword [last_vec], 0
    mov dword [last_err], 0
    mov dword [last_eip], 0
    mov dword [recover_eip], %%after
    mov dword [cur_test_name], %1
%%insn:
    %4
%%after:
    inc dword [total_tests]
    cmp dword [last_vec], %2
    jne %%fail_vec
    cmp dword [last_err], %3
    jne %%fail_err
    %if %2 != 0
    cmp dword [last_eip], %%insn
    jne %%fail_eip
    %endif
    jmp %%ok
%%fail_vec:
    mov eax, [last_vec]
    mov ebx, %2
    call record_fail_vec
    jmp %%ok
%%fail_err:
    mov eax, [last_err]
    mov ebx, %3
    call record_fail_err
    jmp %%ok
%%fail_eip:
    mov eax, [last_eip]
    mov ebx, %%insn
    call record_fail_eip
%%ok:
%endmacro

; Group 1 helper: load sentinel FPU/XMM state, set CR0.TS=1, probe instruction
; for #NM (vec 7), then CLTS + FXSAVE and verify sentinel state is 100% untouched!
; %1 = test name label, %2 = instruction to test
%macro TEST_G1_TS_NM 2
    RESET_CTRL_REGS
    call load_sentinel_state
    mov eax, cr0
    or  eax, CR0_TS
    mov cr0, eax
    PROBE_INSN %1, 7, 0, {%2}
    ; Verify CR0.TS was NOT cleared by the faulting instruction
    mov eax, cr0
    test eax, CR0_TS
    jnz %%ts_still_set
    mov dword [cur_test_name], %1
    mov eax, 0
    mov ebx, CR0_TS
    call record_fail_state
%%ts_still_set:
    clts
    fxsave [fx_after]
    mov dword [cur_test_name], %1
    call verify_sentinel_unchanged
    inc dword [g1_count]
%endmacro

; Group 4 helper: test CR0.EM=1 (TS=0) AND CR0.EM=1,CR0.TS=1 both raise #UD (vec 6)
; %1 = name_em0, %2 = name_em_ts, %3 = instruction
%macro TEST_G4_EM_UD 3
    RESET_CTRL_REGS
    mov eax, cr0
    or  eax, CR0_EM
    mov cr0, eax
    PROBE_INSN %1, 6, 0, {%3}
    inc dword [g4_count]

    RESET_CTRL_REGS
    mov eax, cr0
    or  eax, (CR0_EM | CR0_TS)
    mov cr0, eax
    PROBE_INSN %2, 6, 0, {%3}
    inc dword [g4_count]
%endmacro

; Group 5 helper: test CR4.OSFXSR=0 -> expected vec (0 or 6)
; %1 = name, %2 = expected vec, %3 = instruction
%macro TEST_G5_OSFXSR 3
    RESET_CTRL_REGS
    mov eax, cr4
    and eax, ~CR4_OSFXSR
    mov cr4, eax
    PROBE_INSN %1, %2, 0, {%3}
    RESET_CTRL_REGS
    inc dword [g5_count]
%endmacro

; =============================================================================
; Entry Point
; =============================================================================
_start:
    cli
    mov esp, 0x00090000

    ; Initialize IDT (vectors 0..31 -> isr_unexpected, then override 6, 7, 13)
    mov ax, cs
    xor ebx, ebx
.fill_idt:
    mov ecx, isr_unexpected
    mov word [idt_table + ebx * 8 + 0], cx
    mov word [idt_table + ebx * 8 + 2], ax
    mov byte [idt_table + ebx * 8 + 4], 0
    mov byte [idt_table + ebx * 8 + 5], 0x8E
    shr ecx, 16
    mov word [idt_table + ebx * 8 + 6], cx
    inc ebx
    cmp ebx, 32
    jb .fill_idt

    ; Vector 6 (#UD)
    mov ecx, isr_ud
    mov word [idt_table + 6 * 8 + 0], cx
    mov word [idt_table + 6 * 8 + 2], ax
    mov byte [idt_table + 6 * 8 + 4], 0
    mov byte [idt_table + 6 * 8 + 5], 0x8E
    shr ecx, 16
    mov word [idt_table + 6 * 8 + 6], cx

    ; Vector 7 (#NM)
    mov ecx, isr_nm
    mov word [idt_table + 7 * 8 + 0], cx
    mov word [idt_table + 7 * 8 + 2], ax
    mov byte [idt_table + 7 * 8 + 4], 0
    mov byte [idt_table + 7 * 8 + 5], 0x8E
    shr ecx, 16
    mov word [idt_table + 7 * 8 + 6], cx

    ; Vector 13 (#GP)
    mov ecx, isr_gp
    mov word [idt_table + 13 * 8 + 0], cx
    mov word [idt_table + 13 * 8 + 2], ax
    mov byte [idt_table + 13 * 8 + 4], 0
    mov byte [idt_table + 13 * 8 + 5], 0x8E
    shr ecx, 16
    mov word [idt_table + 13 * 8 + 6], cx

    lidt [idt_desc]

    RESET_CTRL_REGS

    DBG_PRINT msg_start

    ; =========================================================================
    ; GROUP 1: Direct CR0.TS=1 -> #NM (vector 7) + zero-state-mutation checks
    ; =========================================================================
    TEST_G1_TS_NM str_g1_emms,         {emms}
    TEST_G1_TS_NM str_g1_movq2dq,      {movq2dq xmm0, mm0}
    TEST_G1_TS_NM str_g1_movdq2q,      {movdq2q mm0, xmm0}
    TEST_G1_TS_NM str_g1_cvtpi2ps_r,   {cvtpi2ps xmm0, mm0}
    TEST_G1_TS_NM str_g1_cvtpi2ps_m,   {cvtpi2ps xmm0, [aligned_mem]}
    TEST_G1_TS_NM str_g1_cvtpi2pd_r,   {cvtpi2pd xmm0, mm0}
    TEST_G1_TS_NM str_g1_cvtpi2pd_m,   {cvtpi2pd xmm0, [aligned_mem]}
    TEST_G1_TS_NM str_g1_cvtps2pi_r,   {cvtps2pi mm0, xmm0}
    TEST_G1_TS_NM str_g1_cvtps2pi_m,   {cvtps2pi mm0, [aligned_mem]}
    TEST_G1_TS_NM str_g1_cvtpd2pi_r,   {cvtpd2pi mm0, xmm0}
    TEST_G1_TS_NM str_g1_cvtpd2pi_m,   {cvtpd2pi mm0, [aligned_mem]}
    TEST_G1_TS_NM str_g1_cvttps2pi_r,  {cvttps2pi mm0, xmm0}
    TEST_G1_TS_NM str_g1_cvttps2pi_m,  {cvttps2pi mm0, [aligned_mem]}
    TEST_G1_TS_NM str_g1_cvttpd2pi_r,  {cvttpd2pi mm0, xmm0}
    TEST_G1_TS_NM str_g1_cvttpd2pi_m,  {cvttpd2pi mm0, [aligned_mem]}
    ; Control ops (standard MMX, SSE, x87, FXSAVE/FXRSTOR, FWAIT)
    TEST_G1_TS_NM str_g1_paddb,        {paddb mm0, mm1}
    TEST_G1_TS_NM str_g1_addps,        {addps xmm0, xmm1}
    TEST_G1_TS_NM str_g1_fld,          {fld dword [val_f32_1023]}
    TEST_G1_TS_NM str_g1_fxsave,       {fxsave [fx_scratch]}
    TEST_G1_TS_NM str_g1_fxrstor,      {fxrstor [fx_before]}
    TEST_G1_TS_NM str_g1_fwait,        {fwait}

    ; =========================================================================
    ; GROUP 2: End-to-End Windows XP Lazy FPU/MMX Context-Switch Reproducer
    ;          (Exact JOTR T35 Bink MMX -> preemption -> EMMS -> FLD scenario!)
    ; =========================================================================
    RESET_CTRL_REGS
    ; 1. Thread A runs Bink-style MMX -> TOP=0, FTW=0xFF (all 8 x87 tags valid)
    fninit
    movq mm0, [val_mmx_a0]
    movq mm1, [val_mmx_a1]
    pmulhw mm0, mm1
    fxsave [ctx_thread_a]

    ; Sanity check: Thread A saved state must have FTW == 0xFF
    movzx eax, byte [ctx_thread_a + 4]
    cmp eax, 0xFF
    je .g2_a_ftw_ok
    mov dword [cur_test_name], str_g2_jotr_emms
    mov ebx, 0xFF
    call record_fail_state
.g2_a_ftw_ok:

    ; 2. Switch to Thread B: clean x87 stack with 2 values (1.0f, 2.0f -> TOP=6, FTW=0xC0)
    fninit
    fld dword [val_f32_1]
    fld dword [val_f32_2]
    movaps xmm0, [val_xmm_b0]
    ; Save golden copy of Thread B's live state for comparison after lazy switch
    fxsave [ctx_thread_b_ref]

    ; 3. Context switch B -> A (Windows XP KiSwapContext sets CR0.TS=1 lazily!)
    mov dword [nm_count], 0
    mov dword [nm_last_eip], 0
    mov dword [jotr_out_x], 0xDEADBEEF
    mov dword [nm_mode], 1           ; Enable KiTrap07 lazy-switch handler!
    mov eax, cr0
    or  eax, CR0_TS
    mov cr0, eax

    ; 4. Thread A resumes right at EMMS at the end of binkw32.dll, then
    ;    immediately executes x87 FLD + FSTP for draw[2] overlay vertex x=1023.0f!
.g2_emms_site:
    emms                             ; MUST trap #NM here -> KiTrap07 swaps B<->A, re-execs EMMS!
.g2_fld_site:
    fld dword [val_f32_1023]         ; MUST NOT trap #NM, MUST NOT stack-overflow to QNaN!
    fstp dword [jotr_out_x]

    mov dword [nm_mode], 0
    fxsave [fx_after]
    inc dword [total_tests]
    inc dword [g2_count]

    ; Assert 2a: nm_count == 1
    mov eax, [nm_count]
    cmp eax, 1
    je .g2_chk_eip
    mov dword [cur_test_name], str_g2_jotr_nm_cnt
    mov ebx, 1
    call record_fail_state
.g2_chk_eip:
    ; Assert 2b: #NM fired ON .g2_emms_site (NOT delayed onto .g2_fld_site!)
    mov eax, [nm_last_eip]
    cmp eax, .g2_emms_site
    je .g2_chk_out
    mov dword [cur_test_name], str_g2_jotr_nm_eip
    mov ebx, .g2_emms_site
    call record_fail_eip
.g2_chk_out:
    ; Assert 2c: jotr_out_x == 1023.0f (0x447FC000), NOT QNaN Indefinite (0xFFC00000)!
    mov eax, [jotr_out_x]
    cmp eax, 0x447FC000
    je .g2_chk_sw
    mov dword [cur_test_name], str_g2_jotr_out_x
    mov ebx, 0x447FC000
    call record_fail_state
.g2_chk_sw:
    ; Assert 2d: Thread A x87 SW has IE=0, SF=0 and FTW==0x00 (clean empty stack)
    movzx eax, word [fx_after + 2]
    test eax, 0x0041                 ; IE (bit0) | SF (bit6)
    jz .g2_chk_ftw
    mov dword [cur_test_name], str_g2_jotr_sw
    mov ebx, 0
    call record_fail_state
.g2_chk_ftw:
    movzx eax, byte [fx_after + 4]
    cmp eax, 0x00
    je .g2_chk_b_intact
    mov dword [cur_test_name], str_g2_jotr_ftw
    mov ebx, 0
    call record_fail_state
.g2_chk_b_intact:
    ; Assert 2e: Thread B's FXSAVE captured inside KiTrap07 matches ctx_thread_b_ref
    ; (specifically FTW=0xC0, SW/TOP, ST0=2.0, ST1=1.0, XMM0 untouched!)
    mov dword [cur_test_name], str_g2_jotr_b_saved
    mov esi, ctx_thread_b_ref
    mov edi, ctx_thread_b
    call verify_fxsave_match

    ; =========================================================================
    ; GROUP 3: Lazy KiTrap07 Context Switch on MOVQ2DQ, MOVDQ2Q, and CVT*2PI/PI2P*
    ; =========================================================================
    ; Prepare Thread A saved state with known MM0={10, -20}, XMM0={3.0f, -4.0f, 5.0f, 6.0f},
    ; XMM1={7.0, -8.0} (as 2x f64), and Thread B with completely different values.
    call run_group3_lazy_switches

    ; =========================================================================
    ; GROUP 4: CR0.EM=1 -> #UD (vector 6), and CR0.EM=1 + CR0.TS=1 -> #UD wins
    ; =========================================================================
    TEST_G4_EM_UD str_g4_emms,      str_g4_emms_ts,      {emms}
    TEST_G4_EM_UD str_g4_movq2dq,   str_g4_movq2dq_ts,   {movq2dq xmm0, mm0}
    TEST_G4_EM_UD str_g4_movdq2q,   str_g4_movdq2q_ts,   {movdq2q mm0, xmm0}
    TEST_G4_EM_UD str_g4_cvtpi2ps,  str_g4_cvtpi2ps_ts,  {cvtpi2ps xmm0, mm0}
    TEST_G4_EM_UD str_g4_cvtpi2pd,  str_g4_cvtpi2pd_ts,  {cvtpi2pd xmm0, mm0}
    TEST_G4_EM_UD str_g4_cvtps2pi,  str_g4_cvtps2pi_ts,  {cvtps2pi mm0, xmm0}
    TEST_G4_EM_UD str_g4_cvtpd2pi,  str_g4_cvtpd2pi_ts,  {cvtpd2pi mm0, xmm0}
    TEST_G4_EM_UD str_g4_cvttps2pi, str_g4_cvttps2pi_ts, {cvttps2pi mm0, xmm0}
    TEST_G4_EM_UD str_g4_cvttpd2pi, str_g4_cvttpd2pi_ts, {cvttpd2pi mm0, xmm0}
    TEST_G4_EM_UD str_g4_paddb,     str_g4_paddb_ts,     {paddb mm0, mm1}
    TEST_G4_EM_UD str_g4_addps,     str_g4_addps_ts,     {addps xmm0, xmm1}

    ; =========================================================================
    ; GROUP 5: CR4.OSFXSR=0 Gate (EMMS succeeds; legacy SSE/SSE2 ops -> #UD)
    ; =========================================================================
    TEST_G5_OSFXSR str_g5_emms_ok,    0, {emms}
    TEST_G5_OSFXSR str_g5_movq2dq,    6, {movq2dq xmm0, mm0}
    TEST_G5_OSFXSR str_g5_movdq2q,    6, {movdq2q mm0, xmm0}
    TEST_G5_OSFXSR str_g5_cvtpi2ps,   6, {cvtpi2ps xmm0, mm0}
    TEST_G5_OSFXSR str_g5_cvtpi2pd,   6, {cvtpi2pd xmm0, mm0}
    TEST_G5_OSFXSR str_g5_cvtps2pi,   6, {cvtps2pi mm0, xmm0}
    TEST_G5_OSFXSR str_g5_cvtpd2pi,   6, {cvtpd2pi mm0, xmm0}
    TEST_G5_OSFXSR str_g5_cvttps2pi,  6, {cvttps2pi mm0, xmm0}
    TEST_G5_OSFXSR str_g5_cvttpd2pi,  6, {cvttpd2pi mm0, xmm0}

    ; =========================================================================
    ; GROUP 6: EMMS Forbidden Prefixes (66/F2/F3 -> #UD) & 16-Byte Alignment
    ; =========================================================================
    RESET_CTRL_REGS
    PROBE_INSN str_g6_emms_66, 6, 0, {db 0x66, 0x0F, 0x77}
    inc dword [g6_count]
    PROBE_INSN str_g6_emms_f2, 6, 0, {db 0xF2, 0x0F, 0x77}
    inc dword [g6_count]
    PROBE_INSN str_g6_emms_f3, 6, 0, {db 0xF3, 0x0F, 0x77}
    inc dword [g6_count]

    ; Unaligned m128 on CVTPD2PI / CVTTPD2PI MUST raise #GP(0)
    PROBE_INSN str_g6_cvtpd2pi_unal,  13, 0, {cvtpd2pi mm0, [unaligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_cvttpd2pi_unal, 13, 0, {cvttpd2pi mm0, [unaligned_mem]}
    inc dword [g6_count]
    ; Aligned m128 on CVTPD2PI / CVTTPD2PI MUST succeed
    PROBE_INSN str_g6_cvtpd2pi_al,    0,  0, {cvtpd2pi mm0, [aligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_cvttpd2pi_al,   0,  0, {cvttpd2pi mm0, [aligned_mem]}
    inc dword [g6_count]
    ; Unaligned m64 on CVTPI2PS / CVTPI2PD / CVTPS2PI / CVTTPS2PI MUST succeed
    PROBE_INSN str_g6_cvtpi2ps_unal,  0,  0, {cvtpi2ps xmm0, [unaligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_cvtpi2pd_unal,  0,  0, {cvtpi2pd xmm0, [unaligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_cvtps2pi_unal,  0,  0, {cvtps2pi mm0, [unaligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_cvttps2pi_unal, 0,  0, {cvttps2pi mm0, [unaligned_mem]}
    inc dword [g6_count]

    ; Clean up MMX state before reporting
    emms

    ; =========================================================================
    ; Summary Report & Exit
    ; =========================================================================
    DBG_PRINT msg_g1
    mov eax, [g1_count]
    call dbg_put_dec
    DBG_PRINT msg_nl

    DBG_PRINT msg_g2
    mov eax, [g2_count]
    call dbg_put_dec
    DBG_PRINT msg_nl

    DBG_PRINT msg_g3
    mov eax, [g3_count]
    call dbg_put_dec
    DBG_PRINT msg_nl

    DBG_PRINT msg_g4
    mov eax, [g4_count]
    call dbg_put_dec
    DBG_PRINT msg_nl

    DBG_PRINT msg_g5
    mov eax, [g5_count]
    call dbg_put_dec
    DBG_PRINT msg_nl

    DBG_PRINT msg_g6
    mov eax, [g6_count]
    call dbg_put_dec
    DBG_PRINT msg_nl

    cmp dword [failed_tests], 0
    jne .exit_fail

    DBG_PRINT msg_pass_prefix
    mov eax, [total_tests]
    call dbg_put_dec
    DBG_PRINT msg_pass_suffix

    mov dx, 0xf4
    xor al, al                       ; QEMU exits with (0 << 1) | 1 = 1
    out dx, al
.halt:
    hlt
    jmp .halt

.exit_fail:
    DBG_PRINT msg_fail_prefix
    mov eax, [total_tests]
    call dbg_put_dec
    DBG_PRINT msg_fail_mid
    mov eax, [failed_tests]
    call dbg_put_dec
    DBG_PRINT msg_nl

    mov dx, 0xf4
    mov al, 1                        ; QEMU exits with (1 << 1) | 1 = 3
    out dx, al
    jmp .halt

; =============================================================================
; Group 3: Lazy Context Switch Subroutines (8 instructions)
; =============================================================================
; Sets up Thread A saved state in ctx_thread_a and Thread B live state (different),
; enables CR0.TS=1 + nm_mode=1, then returns to caller to run 1 instruction.
prep_g3_lazy_switch:
    RESET_CTRL_REGS
    ; Thread A state: MM0 = {int32 10, int32 -20}, XMM0 = {3.0f, -4.0f, 5.0f, 6.0f},
    ;                 XMM1 = {7.0, -8.0} (f64x2)
    fninit
    movq mm0, [g3_a_mm0]
    movaps xmm0, [g3_a_xmm0]
    movaps xmm1, [g3_a_xmm1]
    fxsave [ctx_thread_a]

    ; Thread B live state: clean x87 stack with {1.0f, 2.0f}, XMM0/XMM1 = sentinel B
    fninit
    fld dword [val_f32_1]
    fld dword [val_f32_2]
    movaps xmm0, [val_xmm_b0]
    movaps xmm1, [val_xmm_b1]
    fxsave [ctx_thread_b_ref]

    mov dword [nm_count], 0
    mov dword [nm_last_eip], 0
    mov dword [nm_mode], 1
    mov eax, cr0
    or  eax, CR0_TS
    mov cr0, eax
    ret

; Verify nm_count==1, nm_last_eip==eax (expected EIP), and Thread B FXSAVE intact
finish_g3_lazy_switch:
    ; eax = expected EIP, cur_test_name already set
    mov dword [nm_mode], 0
    inc dword [total_tests]
    inc dword [g3_count]
    cmp dword [nm_count], 1
    je .g3f_eip
    push eax
    mov eax, [nm_count]
    mov ebx, 1
    call record_fail_state
    pop eax
.g3f_eip:
    cmp [nm_last_eip], eax
    je .g3f_b
    mov ebx, eax
    mov eax, [nm_last_eip]
    call record_fail_eip
.g3f_b:
    mov esi, ctx_thread_b_ref
    mov edi, ctx_thread_b
    call verify_fxsave_match
    ret

run_group3_lazy_switches:
    ; 3.1 MOVQ2DQ xmm2, mm0 -> xmm2 low64 must equal g3_a_mm0
    mov dword [cur_test_name], str_g3_movq2dq
    call prep_g3_lazy_switch
.g3_s1:
    movq2dq xmm2, mm0
    movaps [g3_out_128], xmm2
    mov eax, .g3_s1
    call finish_g3_lazy_switch
    mov eax, [g3_out_128 + 0]
    cmp eax, 10
    jne .g3_fail_val
    mov eax, [g3_out_128 + 4]
    cmp eax, -20
    jne .g3_fail_val

    ; 3.2 MOVDQ2Q mm2, xmm0 -> mm2 must equal low64 of g3_a_xmm0 (3.0f, -4.0f)
    mov dword [cur_test_name], str_g3_movdq2q
    call prep_g3_lazy_switch
.g3_s2:
    movdq2q mm2, xmm0
    movq [g3_out_64], mm2
    mov eax, .g3_s2
    call finish_g3_lazy_switch
    mov eax, [g3_out_64 + 0]
    cmp eax, 0x40400000              ; 3.0f
    jne .g3_fail_val
    mov eax, [g3_out_64 + 4]
    cmp eax, 0xC0800000              ; -4.0f
    jne .g3_fail_val

    ; 3.3 CVTPI2PS xmm2, mm0 -> xmm2 low64 = {10.0f, -20.0f}
    mov dword [cur_test_name], str_g3_cvtpi2ps
    call prep_g3_lazy_switch
.g3_s3:
    cvtpi2ps xmm2, mm0
    movaps [g3_out_128], xmm2
    mov eax, .g3_s3
    call finish_g3_lazy_switch
    mov eax, [g3_out_128 + 0]
    cmp eax, 0x41200000              ; 10.0f
    jne .g3_fail_val
    mov eax, [g3_out_128 + 4]
    cmp eax, 0xC1A00000              ; -20.0f
    jne .g3_fail_val

    ; 3.4 CVTPI2PD xmm2, mm0 -> xmm2 = {10.0, -20.0} (f64x2)
    mov dword [cur_test_name], str_g3_cvtpi2pd
    call prep_g3_lazy_switch
.g3_s4:
    cvtpi2pd xmm2, mm0
    movaps [g3_out_128], xmm2
    mov eax, .g3_s4
    call finish_g3_lazy_switch
    mov eax, [g3_out_128 + 4]
    cmp eax, 0x40240000              ; high dword of 10.0
    jne .g3_fail_val
    mov eax, [g3_out_128 + 12]
    cmp eax, 0xC0340000              ; high dword of -20.0
    jne .g3_fail_val

    ; 3.5 CVTPS2PI mm2, xmm0 -> mm2 = {int32 3, int32 -4}
    mov dword [cur_test_name], str_g3_cvtps2pi
    call prep_g3_lazy_switch
.g3_s5:
    cvtps2pi mm2, xmm0
    movq [g3_out_64], mm2
    mov eax, .g3_s5
    call finish_g3_lazy_switch
    mov eax, [g3_out_64 + 0]
    cmp eax, 3
    jne .g3_fail_val
    mov eax, [g3_out_64 + 4]
    cmp eax, -4
    jne .g3_fail_val

    ; 3.6 CVTPD2PI mm2, xmm1 -> mm2 = {int32 7, int32 -8}
    mov dword [cur_test_name], str_g3_cvtpd2pi
    call prep_g3_lazy_switch
.g3_s6:
    cvtpd2pi mm2, xmm1
    movq [g3_out_64], mm2
    mov eax, .g3_s6
    call finish_g3_lazy_switch
    mov eax, [g3_out_64 + 0]
    cmp eax, 7
    jne .g3_fail_val
    mov eax, [g3_out_64 + 4]
    cmp eax, -8
    jne .g3_fail_val

    ; 3.7 CVTTPS2PI mm2, xmm0 -> mm2 = {int32 3, int32 -4}
    mov dword [cur_test_name], str_g3_cvttps2pi
    call prep_g3_lazy_switch
.g3_s7:
    cvttps2pi mm2, xmm0
    movq [g3_out_64], mm2
    mov eax, .g3_s7
    call finish_g3_lazy_switch
    mov eax, [g3_out_64 + 0]
    cmp eax, 3
    jne .g3_fail_val
    mov eax, [g3_out_64 + 4]
    cmp eax, -4
    jne .g3_fail_val

    ; 3.8 CVTTPD2PI mm2, xmm1 -> mm2 = {int32 7, int32 -8}
    mov dword [cur_test_name], str_g3_cvttpd2pi
    call prep_g3_lazy_switch
.g3_s8:
    cvttpd2pi mm2, xmm1
    movq [g3_out_64], mm2
    mov eax, .g3_s8
    call finish_g3_lazy_switch
    mov eax, [g3_out_64 + 0]
    cmp eax, 7
    jne .g3_fail_val
    mov eax, [g3_out_64 + 4]
    cmp eax, -8
    jne .g3_fail_val
    ret

.g3_fail_val:
    mov ebx, 0x11111111
    call record_fail_state
    ret

; =============================================================================
; Sentinel State Load & Comparison Helpers
; =============================================================================
load_sentinel_state:
    fninit
    fld dword [val_f32_1]
    fld dword [val_f32_2]            ; TOP=6, FTW=0xC0, ST0=2.0, ST1=1.0
    movaps xmm0, [val_xmm_b0]
    movaps xmm1, [val_xmm_b1]
    fxsave [fx_before]
    ret

verify_sentinel_unchanged:
    mov esi, fx_before
    mov edi, fx_after
    jmp verify_fxsave_match

; Compare architectural fields of two 512-byte FXSAVE areas (esi=ref, edi=got):
;   FCW (0..1), FSW (2..3), FTW (4), MXCSR (24..27), ST0..ST7 (32..159, 10B each),
;   XMM0..XMM7 (160..287).
verify_fxsave_match:
    ; FCW, FSW, FTW
    mov ax, [esi + 0]
    cmp ax, [edi + 0]
    jne .fx_mismatch
    mov ax, [esi + 2]
    cmp ax, [edi + 2]
    jne .fx_mismatch
    mov al, [esi + 4]
    cmp al, [edi + 4]
    jne .fx_mismatch
    ; MXCSR
    mov eax, [esi + 24]
    cmp eax, [edi + 24]
    jne .fx_mismatch
    ; ST0..ST7 (8 * 10 bytes, at 16-byte strides starting at offset 32)
    xor ecx, ecx
.fx_st_loop:
    mov eax, [esi + 32 + ecx]
    cmp eax, [edi + 32 + ecx]
    jne .fx_mismatch
    mov eax, [esi + 36 + ecx]
    cmp eax, [edi + 36 + ecx]
    jne .fx_mismatch
    mov ax, [esi + 40 + ecx]
    cmp ax, [edi + 40 + ecx]
    jne .fx_mismatch
    add ecx, 16
    cmp ecx, 128
    jb .fx_st_loop
    ; XMM0..XMM7 (128 bytes = 32 dwords starting at offset 160)
    xor ecx, ecx
.fx_xmm_loop:
    mov eax, [esi + 160 + ecx]
    cmp eax, [edi + 160 + ecx]
    jne .fx_mismatch
    add ecx, 4
    cmp ecx, 128
    jb .fx_xmm_loop
    ret
.fx_mismatch:
    movzx eax, byte [edi + 4]
    movzx ebx, byte [esi + 4]
    call record_fail_state
    ret

; =============================================================================
; Exception Handlers
; =============================================================================
isr_unexpected:
    DBG_PRINT msg_unexp
    mov dx, 0xf4
    mov al, 20
    out dx, al
.uh:
    hlt
    jmp .uh

; Vector 6 (#UD) — NO error code
isr_ud:
    push eax
    mov eax, [esp + 4]
    mov [last_eip], eax
    mov dword [last_vec], 6
    mov dword [last_err], 0
    mov eax, [recover_eip]
    mov [esp + 4], eax
    pop eax
    iretd

; Vector 7 (#NM) — NO error code
isr_nm:
    push eax
    cmp dword [nm_mode], 1
    je .nm_lazy_switch
    ; Probe mode: record fault & skip past instruction without touching FPU state
    mov eax, [esp + 4]
    mov [last_eip], eax
    mov dword [last_vec], 7
    mov dword [last_err], 0
    mov eax, [recover_eip]
    mov [esp + 4], eax
    pop eax
    iretd
.nm_lazy_switch:
    ; Windows XP KiTrap07 lazy FPU/MMX context switch simulation:
    inc dword [nm_count]
    mov eax, [esp + 4]
    mov [nm_last_eip], eax
    clts
    fxsave [ctx_thread_b]
    fxrstor [ctx_thread_a]
    pop eax
    iretd

; Vector 13 (#GP) — CPU pushes 4-byte error code
isr_gp:
    push eax
    mov eax, [esp + 8]
    mov [last_eip], eax
    mov eax, [esp + 4]
    mov [last_err], eax
    mov dword [last_vec], 13
    mov eax, [recover_eip]
    mov [esp + 8], eax
    pop eax
    add esp, 4                       ; discard error code
    iretd

; =============================================================================
; Diagnostic Printing Helpers (isa-debugcon 0x402)
; =============================================================================
record_fail_vec:
    ; eax=got, ebx=exp
    push eax
    push ebx
    inc dword [failed_tests]
    DBG_PRINT msg_fail_tag
    mov esi, [cur_test_name]
    call dbg_puts
    DBG_PRINT msg_vec_got
    pop ebx
    pop eax
    push ebx
    call dbg_put_hex32
    DBG_PRINT msg_exp
    pop eax
    call dbg_put_hex32
    DBG_PRINT msg_nl
    ret

record_fail_err:
    push eax
    push ebx
    inc dword [failed_tests]
    DBG_PRINT msg_fail_tag
    mov esi, [cur_test_name]
    call dbg_puts
    DBG_PRINT msg_err_got
    pop ebx
    pop eax
    push ebx
    call dbg_put_hex32
    DBG_PRINT msg_exp
    pop eax
    call dbg_put_hex32
    DBG_PRINT msg_nl
    ret

record_fail_eip:
    push eax
    push ebx
    inc dword [failed_tests]
    DBG_PRINT msg_fail_tag
    mov esi, [cur_test_name]
    call dbg_puts
    DBG_PRINT msg_eip_got
    pop ebx
    pop eax
    push ebx
    call dbg_put_hex32
    DBG_PRINT msg_exp
    pop eax
    call dbg_put_hex32
    DBG_PRINT msg_nl
    ret

record_fail_state:
    push eax
    push ebx
    inc dword [failed_tests]
    DBG_PRINT msg_fail_tag
    mov esi, [cur_test_name]
    call dbg_puts
    DBG_PRINT msg_state_got
    pop ebx
    pop eax
    push ebx
    call dbg_put_hex32
    DBG_PRINT msg_exp
    pop eax
    call dbg_put_hex32
    DBG_PRINT msg_nl
    ret

dbg_puts:
    mov dx, 0x402
.loop:
    lodsb
    test al, al
    jz .done
    out dx, al
    jmp .loop
.done:
    ret

dbg_put_hex32:
    push ecx
    push edx
    mov ecx, 8
    mov dx, 0x402
.hloop:
    rol eax, 4
    push eax
    and al, 0x0F
    cmp al, 10
    jb .hdig
    add al, 'A' - 10
    jmp .hout
.hdig:
    add al, '0'
.hout:
    out dx, al
    pop eax
    dec ecx
    jnz .hloop
    pop edx
    pop ecx
    ret

dbg_put_dec:
    push ebx
    push ecx
    push edx
    xor ecx, ecx
    mov ebx, 10
.dloop:
    xor edx, edx
    div ebx
    add dl, '0'
    push edx
    inc ecx
    test eax, eax
    jnz .dloop
    mov dx, 0x402
.dprint:
    pop eax
    out dx, al
    dec ecx
    jnz .dprint
    pop edx
    pop ecx
    pop ebx
    ret

; =============================================================================
; Read-Only Data
; =============================================================================
section .data align=16
align 16
aligned_mem:
    dd 0x00000000, 0x40100000        ; 4.0 (f64)
    dd 0x00000000, 0xC0140000        ; -5.0 (f64)
    ; Offset +4 inside a 32-byte block is guaranteed non-16-byte aligned:
align 16
unaligned_pad:
    dd 0
unaligned_mem:
    dd 0x00000000, 0x40100000
    dd 0x00000000, 0xC0140000
    dd 0

align 16
val_xmm_b0:
    dd 0x3F800000, 0x40000000, 0x40400000, 0x40800000
val_xmm_b1:
    dd 0x41100000, 0x41200000, 0x41300000, 0x41400000
g3_a_xmm0:
    dd 0x40400000, 0xC0800000, 0x40A00000, 0x40C00000 ; 3.0f, -4.0f, 5.0f, 6.0f
g3_a_xmm1:
    dd 0x00000000, 0x401C0000, 0x00000000, 0xC0200000 ; 7.0, -8.0 (f64)
g3_a_mm0:
    dd 10, -20
val_mmx_a0:
    dd 0x12345678, 0x9ABCDEF0
val_mmx_a1:
    dd 0x0F0F0F0F, 0x33333333

val_f32_1:    dd 0x3F800000          ; 1.0f
val_f32_2:    dd 0x40000000          ; 2.0f
val_f32_1023: dd 0x447FC000          ; 1023.0f

idt_desc:
    dw 32 * 8 - 1
    dd idt_table

msg_start:       db "CR0_TEST_START", 10, 0
msg_g1:          db "PASS g1_ts_nm_probes=", 0
msg_g2:          db "PASS g2_jotr_lazy_emms_switch=", 0
msg_g3:          db "PASS g3_lazy_mmx_sse_cvt_mov=", 0
msg_g4:          db "PASS g4_em_ud_and_priority=", 0
msg_g5:          db "PASS g5_osfxsr_gate=", 0
msg_g6:          db "PASS g6_emms_prefix_and_align=", 0
msg_pass_prefix: db "CR0_TEST_PASS total=", 0
msg_pass_suffix: db " failed=0", 10, 0
msg_fail_prefix: db "CR0_TEST_FAIL total=", 0
msg_fail_mid:    db " failed=", 0
msg_fail_tag:    db "FAIL ", 0
msg_vec_got:     db " vec=0x", 0
msg_err_got:     db " err=0x", 0
msg_eip_got:     db " eip=0x", 0
msg_state_got:   db " state=0x", 0
msg_exp:         db " exp=0x", 0
msg_unexp:       db "FAIL unexpected_exception", 10, 0
msg_nl:          db 10, 0

str_g1_emms:        db "g1_ts_emms", 0
str_g1_movq2dq:     db "g1_ts_movq2dq", 0
str_g1_movdq2q:     db "g1_ts_movdq2q", 0
str_g1_cvtpi2ps_r:  db "g1_ts_cvtpi2ps_r", 0
str_g1_cvtpi2ps_m:  db "g1_ts_cvtpi2ps_m", 0
str_g1_cvtpi2pd_r:  db "g1_ts_cvtpi2pd_r", 0
str_g1_cvtpi2pd_m:  db "g1_ts_cvtpi2pd_m", 0
str_g1_cvtps2pi_r:  db "g1_ts_cvtps2pi_r", 0
str_g1_cvtps2pi_m:  db "g1_ts_cvtps2pi_m", 0
str_g1_cvtpd2pi_r:  db "g1_ts_cvtpd2pi_r", 0
str_g1_cvtpd2pi_m:  db "g1_ts_cvtpd2pi_m", 0
str_g1_cvttps2pi_r: db "g1_ts_cvttps2pi_r", 0
str_g1_cvttps2pi_m: db "g1_ts_cvttps2pi_m", 0
str_g1_cvttpd2pi_r: db "g1_ts_cvttpd2pi_r", 0
str_g1_cvttpd2pi_m: db "g1_ts_cvttpd2pi_m", 0
str_g1_paddb:       db "g1_ts_paddb", 0
str_g1_addps:       db "g1_ts_addps", 0
str_g1_fld:         db "g1_ts_fld", 0
str_g1_fxsave:      db "g1_ts_fxsave", 0
str_g1_fxrstor:     db "g1_ts_fxrstor", 0
str_g1_fwait:       db "g1_ts_fwait", 0

str_g2_jotr_emms:    db "g2_jotr_a_ftw", 0
str_g2_jotr_nm_cnt:  db "g2_jotr_nm_count", 0
str_g2_jotr_nm_eip:  db "g2_jotr_nm_eip", 0
str_g2_jotr_out_x:   db "g2_jotr_out_x", 0
str_g2_jotr_sw:      db "g2_jotr_sw", 0
str_g2_jotr_ftw:     db "g2_jotr_ftw", 0
str_g2_jotr_b_saved: db "g2_jotr_thread_b_intact", 0

str_g3_movq2dq:   db "g3_lazy_movq2dq", 0
str_g3_movdq2q:   db "g3_lazy_movdq2q", 0
str_g3_cvtpi2ps:  db "g3_lazy_cvtpi2ps", 0
str_g3_cvtpi2pd:  db "g3_lazy_cvtpi2pd", 0
str_g3_cvtps2pi:  db "g3_lazy_cvtps2pi", 0
str_g3_cvtpd2pi:  db "g3_lazy_cvtpd2pi", 0
str_g3_cvttps2pi: db "g3_lazy_cvttps2pi", 0
str_g3_cvttpd2pi: db "g3_lazy_cvttpd2pi", 0

str_g4_emms:         db "g4_em_emms", 0
str_g4_emms_ts:      db "g4_em_ts_emms", 0
str_g4_movq2dq:      db "g4_em_movq2dq", 0
str_g4_movq2dq_ts:   db "g4_em_ts_movq2dq", 0
str_g4_movdq2q:      db "g4_em_movdq2q", 0
str_g4_movdq2q_ts:   db "g4_em_ts_movdq2q", 0
str_g4_cvtpi2ps:     db "g4_em_cvtpi2ps", 0
str_g4_cvtpi2ps_ts:  db "g4_em_ts_cvtpi2ps", 0
str_g4_cvtpi2pd:     db "g4_em_cvtpi2pd", 0
str_g4_cvtpi2pd_ts:  db "g4_em_ts_cvtpi2pd", 0
str_g4_cvtps2pi:     db "g4_em_cvtps2pi", 0
str_g4_cvtps2pi_ts:  db "g4_em_ts_cvtps2pi", 0
str_g4_cvtpd2pi:     db "g4_em_cvtpd2pi", 0
str_g4_cvtpd2pi_ts:  db "g4_em_ts_cvtpd2pi", 0
str_g4_cvttps2pi:    db "g4_em_cvttps2pi", 0
str_g4_cvttps2pi_ts: db "g4_em_ts_cvttps2pi", 0
str_g4_cvttpd2pi:    db "g4_em_cvttpd2pi", 0
str_g4_cvttpd2pi_ts: db "g4_em_ts_cvttpd2pi", 0
str_g4_paddb:        db "g4_em_paddb", 0
str_g4_paddb_ts:     db "g4_em_ts_paddb", 0
str_g4_addps:        db "g4_em_addps", 0
str_g4_addps_ts:     db "g4_em_ts_addps", 0

str_g5_emms_ok:   db "g5_osfxsr0_emms_ok", 0
str_g5_movq2dq:   db "g5_osfxsr0_movq2dq", 0
str_g5_movdq2q:   db "g5_osfxsr0_movdq2q", 0
str_g5_cvtpi2ps:  db "g5_osfxsr0_cvtpi2ps", 0
str_g5_cvtpi2pd:  db "g5_osfxsr0_cvtpi2pd", 0
str_g5_cvtps2pi:  db "g5_osfxsr0_cvtps2pi", 0
str_g5_cvtpd2pi:  db "g5_osfxsr0_cvtpd2pi", 0
str_g5_cvttps2pi: db "g5_osfxsr0_cvttps2pi", 0
str_g5_cvttpd2pi: db "g5_osfxsr0_cvttpd2pi", 0

str_g6_emms_66:       db "g6_emms_66_ud", 0
str_g6_emms_f2:       db "g6_emms_f2_ud", 0
str_g6_emms_f3:       db "g6_emms_f3_ud", 0
str_g6_cvtpd2pi_unal: db "g6_cvtpd2pi_unal_gp", 0
str_g6_cvttpd2pi_unal:db "g6_cvttpd2pi_unal_gp", 0
str_g6_cvtpd2pi_al:   db "g6_cvtpd2pi_al_ok", 0
str_g6_cvttpd2pi_al:  db "g6_cvttpd2pi_al_ok", 0
str_g6_cvtpi2ps_unal: db "g6_cvtpi2ps_unal_ok", 0
str_g6_cvtpi2pd_unal: db "g6_cvtpi2pd_unal_ok", 0
str_g6_cvtps2pi_unal: db "g6_cvtps2pi_unal_ok", 0
str_g6_cvttps2pi_unal:db "g6_cvttps2pi_unal_ok", 0

; =============================================================================
; BSS
; =============================================================================
section .bss align=16
alignb 16
idt_table:        resb 32 * 8
fx_before:        resb 512
fx_after:         resb 512
fx_scratch:       resb 512
ctx_thread_a:     resb 512
ctx_thread_b:     resb 512
ctx_thread_b_ref: resb 512
g3_out_128:       resb 16
g3_out_64:        resb 8

recover_eip:      resd 1
last_vec:         resd 1
last_err:         resd 1
last_eip:         resd 1
nm_mode:          resd 1
nm_count:         resd 1
nm_last_eip:      resd 1
jotr_out_x:       resd 1
cur_test_name:    resd 1
total_tests:      resd 1
failed_tests:     resd 1
g1_count:         resd 1
g2_count:         resd 1
g3_count:         resd 1
g4_count:         resd 1
g5_count:         resd 1
g6_count:         resd 1

alignb 4096
_bss_end:
