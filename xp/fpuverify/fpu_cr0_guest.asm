; Y2KBox 32-bit Multiboot Ring-0 FPU / MMX / SSE / SSE2 Architectural
; Control-Register, Exception, Fault-Restart Atomicity, and Preemptive
; Windows-XP-Style Lazy Context-Switch Regression Guest (T35 / Session 208).
;
; Directly tests architectural exception gating, fault atomicity, and state
; preservation across 8 groups on both QEMU TCG (all FP path configs) and KVM:
;   Group 1: CR0.TS=1 -> #NM (vector 7) with zero x87/MMX/XMM/MXCSR mutation
;            across 70+ x87 (waiting & non-waiting), MMX, SSE, SSE2, MXCSR, and
;            FXSAVE/FXRSTOR instructions, PLUS 7 negative controls (MOVNTI,
;            SFENCE, LFENCE, MFENCE, CLFLUSH, PREFETCHNTA, PAUSE -> no #NM).
;   Group 2: End-to-end Windows XP lazy FPU/MMX context switch (KiTrap07)
;            reproducer for Joint Operations: Typhoon Rising (T35: MMX FTW=0xFF
;            -> preemption -> EMMS -> FLD/FSTP = 1023.0f without #IS NaN),
;            PLUS back-to-back CLTS / MOV CR0 TB hflags transition checks.
;   Group 3: Lazy KiTrap07 context switch across MOVQ2DQ, MOVDQ2Q, 6 CVT*PI*,
;            hx87 JIT arithmetic (FADD/FMUL/FSUB/FDIVP), SSE_FAST arithmetic
;            (ADDPS/MULPD/SUBSS/ADDSD), and control ops (FNSTSW/FNSTCW/FLDCW/
;            FNINIT/STMXCSR/LDMXCSR/FWAIT/FXSAVE/FXRSTOR).
;   Group 4: CR0.EM=1 matrix (MMX/SSE/SSE2/MXCSR -> #UD even with CR0.TS=1;
;            x87 & FXSAVE/FXRSTOR -> #NM; 5-case FWAIT CR0.EM/MP/TS matrix;
;            fence/MOVNTI/CLFLUSH negative controls succeed under CR0.EM=1).
;   Group 5: CR4.OSFXSR=0 gate (pure MMX & MMX-only SSE/SSE2 ops + FXSAVE/
;            FXRSTOR succeed; XMM/MXCSR/CVT*PI* ops -> #UD) AND CR4.OSXMMEXCPT
;            gate (unmasked SSE/SSE2 FP exceptions -> #XM(19) when OSXMMEXCPT=1,
;            #UD(6) when OSXMMEXCPT=0 with destination untouched; masked OK).
;   Group 6: CR0.NE=1 native #MF(16) waiting vs non-waiting control ops (incl.
;            hx87 masked FDIV -> FLDCW unmask -> FWAIT #MF), forbidden prefixes
;            (66/F2/F3 0F 77 -> #UD), MOVNTQ/MOVNTDQ mod=3 -> #UD, 16-byte
;            alignment #GP(0) vs aligned/m64 OK, and reserved MXCSR -> #GP(0).
;   Group 7: 32-bit Paging (CR0.PG=1) Fault-Restart Atomicity & Mid-TB Flush
;            (saturating hx87 / 8-reg xmm_cache / MMX / cross-page MOVUPS /
;            FXSAVE hitting #PF -> verify prior ops committed and faulting op
;            left destination/TOP/FTW clean -> map + INVLPG + IRETD restart ->
;            bit-exact result) PLUS #NM/#UD precedence over #PF/#GP(0).
;   Group 8: Real Asynchronous Hardware 8254 PIT IRQ0 (1 kHz) Preemptive
;            Windows XP Lazy-FPU Scheduler Stress: Thread A (Bink MMX -> EMMS
;            -> x87 -> MOVQ2DQ/CVT*PI* -> EMMS) vs Thread B (live x87 stack +
;            8-reg SSE2 sentinels) across >= 48 real asynchronous preemptive
;            #NM lazy FXSAVE/FXRSTOR switches with zero state corruption.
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
CR0_PG       equ 0x80000000

; CR4 bits
CR4_OSFXSR     equ 0x00000200
CR4_OSXMMEXCPT equ 0x00000400

; Group 7 paging test virtual addresses (mapped via pg_tbl1)
PG_LO_VA     equ 0x00400000      ; Always present (RW)
PG_HI_VA     equ 0x00401000      ; Toggleable guard page (RW)
PG_CROSS_VA  equ 0x00400FF8      ; Straddles PG_LO_VA (+0..7) and PG_HI_VA (+8..15)
PG_FXCR_VA   equ 0x00400F00      ; Straddles 512B FXSAVE across PG_LO_VA -> PG_HI_VA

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
; %1 = test name label, %2 = expected vector (0=none, 6=#UD, 7=#NM, 13=#GP, 14=#PF, 16=#MF, 19=#XM)
; %3 = expected fault_err (0 for no-err-code exceptions or #GP(0)), %4 = instruction(s) to execute
%macro PROBE_INSN 4
    mov dword [nm_mode], 0
    mov dword [pf_mode], 0
    mov dword [last_vec], 0
    mov dword [last_err], 0
    mov dword [last_eip], 0
    mov dword [recover_eip], %%after
    mov dword [cur_test_name], %1
%%insn:
    %4
%%after:
    mov dword [recover_eip], 0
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
    mov edi, aligned_scratch
    mov eax, 42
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

; Group 1 negative control: CR0.TS=1 MUST NOT fault on non-FPU SSE/fence/hint ops
%macro TEST_G1_TS_OK 2
    RESET_CTRL_REGS
    call load_sentinel_state
    mov eax, cr0
    or  eax, CR0_TS
    mov cr0, eax
    mov eax, 0x13572468
    PROBE_INSN %1, 0, 0, {%2}
    clts
    fxsave [fx_after]
    mov dword [cur_test_name], %1
    call verify_sentinel_unchanged
    inc dword [g1_count]
%endmacro

; Group 4 helper: test CR0.EM=1 (TS=0) AND CR0.EM=1,CR0.TS=1 both raise #UD (vec 6)
%macro TEST_G4_EM_UD 3
    RESET_CTRL_REGS
    mov eax, cr0
    or  eax, CR0_EM
    mov cr0, eax
    mov edi, aligned_scratch
    PROBE_INSN %1, 6, 0, {%3}
    inc dword [g4_count]

    RESET_CTRL_REGS
    mov eax, cr0
    or  eax, (CR0_EM | CR0_TS)
    mov cr0, eax
    mov edi, aligned_scratch
    PROBE_INSN %2, 6, 0, {%3}
    inc dword [g4_count]
%endmacro

; Group 4 helper: test CR0.EM=1 (TS=0) AND CR0.EM=1,CR0.TS=1 both raise #NM (vec 7) (x87/FXSAVE)
%macro TEST_G4_EM_NM 3
    RESET_CTRL_REGS
    mov eax, cr0
    or  eax, CR0_EM
    mov cr0, eax
    PROBE_INSN %1, 7, 0, {%3}
    inc dword [g4_count]

    RESET_CTRL_REGS
    mov eax, cr0
    or  eax, (CR0_EM | CR0_TS)
    mov cr0, eax
    PROBE_INSN %2, 7, 0, {%3}
    inc dword [g4_count]
%endmacro

; Group 4 negative control: CR0.EM=1 MUST NOT fault on fence/MOVNTI/CLFLUSH/PREFETCH
%macro TEST_G4_EM_OK 2
    RESET_CTRL_REGS
    mov eax, cr0
    or  eax, CR0_EM
    mov cr0, eax
    mov eax, 0x24681357
    PROBE_INSN %1, 0, 0, {%2}
    RESET_CTRL_REGS
    inc dword [g4_count]
%endmacro

; Group 5 helper: test CR4.OSFXSR=0 -> expected vec (0 or 6)
%macro TEST_G5_OSFXSR 3
    RESET_CTRL_REGS
    mov eax, cr4
    and eax, ~CR4_OSFXSR
    mov cr4, eax
    mov edi, aligned_scratch
    PROBE_INSN %1, %2, 0, {%3}
    RESET_CTRL_REGS
    inc dword [g5_count]
%endmacro

; Set IDT gate helper macro: %1=vector, %2=handler label
%macro SET_IDT_GATE 2
    mov ecx, %2
    mov word [idt_table + (%1) * 8 + 0], cx
    mov word [idt_table + (%1) * 8 + 2], ax
    mov byte [idt_table + (%1) * 8 + 4], 0
    mov byte [idt_table + (%1) * 8 + 5], 0x8E
    shr ecx, 16
    mov word [idt_table + (%1) * 8 + 6], cx
%endmacro

; =============================================================================
; Entry Point
; =============================================================================
_start:
    cli
    mov esp, 0x00090000

    ; Initialize IDT (vectors 0..47 -> isr_unexpected, then install real ISRs)
    mov ax, cs
    mov [boot_cs], ax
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
    cmp ebx, 48
    jb .fill_idt

    SET_IDT_GATE 6,  isr_ud
    SET_IDT_GATE 7,  isr_nm
    SET_IDT_GATE 13, isr_gp
    SET_IDT_GATE 14, isr_pf
    SET_IDT_GATE 16, isr_mf
    SET_IDT_GATE 19, isr_xm
    SET_IDT_GATE 32, isr_irq0

    lidt [idt_desc]

    RESET_CTRL_REGS

    ; Initialize valid reference x87 FNSTENV / FNSAVE images once
    fninit
    fld dword [val_f32_1]
    fnstenv [env_ref]
    fnsave [fsave_ref]
    frstor [fsave_ref]
    fninit

    DBG_PRINT msg_start

    ; =========================================================================
    ; GROUP 1: Direct CR0.TS=1 -> #NM (vector 7) + zero-state-mutation checks
    ;          + negative controls (non-FPU ops MUST NOT raise #NM)
    ; =========================================================================
    ; 1a. Original T35 legacy MMX/SSE bridge & control ops (21 tests)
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
    TEST_G1_TS_NM str_g1_paddb,        {paddb mm0, mm1}
    TEST_G1_TS_NM str_g1_addps,        {addps xmm0, xmm1}
    TEST_G1_TS_NM str_g1_fld,          {fld dword [val_f32_1023]}
    TEST_G1_TS_NM str_g1_fxsave,       {fxsave [fx_scratch]}
    TEST_G1_TS_NM str_g1_fxrstor,      {fxrstor [fx_before]}
    TEST_G1_TS_NM str_g1_fwait,        {fwait}

    ; 1b. Expanded x87 non-waiting, control, stack, and arithmetic ops (24 tests)
    TEST_G1_TS_NM str_g1_fninit,       {fninit}
    TEST_G1_TS_NM str_g1_fnclex,       {fnclex}
    TEST_G1_TS_NM str_g1_fnstsw_ax,    {fnstsw ax}
    TEST_G1_TS_NM str_g1_fnstsw_m,     {fnstsw [scratch16]}
    TEST_G1_TS_NM str_g1_fnstcw,       {fnstcw [scratch16]}
    TEST_G1_TS_NM str_g1_fldcw,        {fldcw [cw_default]}
    TEST_G1_TS_NM str_g1_fnstenv,      {fnstenv [env_scratch]}
    TEST_G1_TS_NM str_g1_fldenv,       {fldenv [env_ref]}
    TEST_G1_TS_NM str_g1_fnsave,       {fnsave [fsave_scratch]}
    TEST_G1_TS_NM str_g1_frstor,       {frstor [fsave_ref]}
    TEST_G1_TS_NM str_g1_fnop,         {fnop}
    TEST_G1_TS_NM str_g1_fincstp,      {fincstp}
    TEST_G1_TS_NM str_g1_fdecstp,      {fdecstp}
    TEST_G1_TS_NM str_g1_ffree,        {ffree st0}
    TEST_G1_TS_NM str_g1_fxch,         {fxch st1}
    TEST_G1_TS_NM str_g1_fcmovb,       {fcmovb st0, st1}
    TEST_G1_TS_NM str_g1_fcomi,        {fcomi st0, st1}
    TEST_G1_TS_NM str_g1_fild,         {fild dword [val_i32_42]}
    TEST_G1_TS_NM str_g1_fistp,        {fistp dword [scratch32]}
    TEST_G1_TS_NM str_g1_fsin,         {fsin}
    TEST_G1_TS_NM str_g1_fsqrt,        {fsqrt}
    TEST_G1_TS_NM str_g1_fadd_m64,     {fadd qword [val_f64_1]}
    TEST_G1_TS_NM str_g1_fmul_m32,     {fmul dword [val_f32_2]}
    TEST_G1_TS_NM str_g1_fdivp,        {fdivp st1, st0}

    ; 1c. Expanded MXCSR, SSE, SSE2, and MMX instruction coverage (32 tests)
    TEST_G1_TS_NM str_g1_ldmxcsr,      {ldmxcsr [mxcsr_default]}
    TEST_G1_TS_NM str_g1_stmxcsr,      {stmxcsr [scratch32]}
    TEST_G1_TS_NM str_g1_movaps,       {movaps xmm0, [aligned_mem]}
    TEST_G1_TS_NM str_g1_movups,       {movups xmm0, [unaligned_mem]}
    TEST_G1_TS_NM str_g1_movdqa,       {movdqa xmm0, [aligned_mem]}
    TEST_G1_TS_NM str_g1_movdqu,       {movdqu xmm0, [unaligned_mem]}
    TEST_G1_TS_NM str_g1_movntq,       {movntq [aligned_scratch], mm0}
    TEST_G1_TS_NM str_g1_movntps,      {movntps [aligned_scratch], xmm0}
    TEST_G1_TS_NM str_g1_movntpd,      {movntpd [aligned_scratch], xmm0}
    TEST_G1_TS_NM str_g1_movntdq,      {movntdq [aligned_scratch], xmm0}
    TEST_G1_TS_NM str_g1_maskmovq,     {maskmovq mm0, mm1}
    TEST_G1_TS_NM str_g1_maskmovdqu,   {maskmovdqu xmm0, xmm1}
    TEST_G1_TS_NM str_g1_pmovmskb_mm,  {pmovmskb eax, mm0}
    TEST_G1_TS_NM str_g1_pmovmskb_xmm, {pmovmskb eax, xmm0}
    TEST_G1_TS_NM str_g1_pextrw_mm,    {pextrw eax, mm0, 1}
    TEST_G1_TS_NM str_g1_pinsrw_mm,    {pinsrw mm0, eax, 1}
    TEST_G1_TS_NM str_g1_pshufw,       {pshufw mm0, mm1, 0x1B}
    TEST_G1_TS_NM str_g1_pshufd,       {pshufd xmm0, xmm1, 0x1B}
    TEST_G1_TS_NM str_g1_punpcklbw_m,  {punpcklbw mm0, [aligned_mem]}
    TEST_G1_TS_NM str_g1_paddq_mm,     {paddq mm0, mm1}
    TEST_G1_TS_NM str_g1_paddq_xmm,    {paddq xmm0, xmm1}
    TEST_G1_TS_NM str_g1_cvtsi2ss,     {cvtsi2ss xmm0, eax}
    TEST_G1_TS_NM str_g1_cvtsi2sd,     {cvtsi2sd xmm0, eax}
    TEST_G1_TS_NM str_g1_cvtss2si,     {cvtss2si eax, xmm0}
    TEST_G1_TS_NM str_g1_cvtsd2si,     {cvtsd2si eax, xmm0}
    TEST_G1_TS_NM str_g1_comiss,       {comiss xmm0, xmm1}
    TEST_G1_TS_NM str_g1_ucomisd,      {ucomisd xmm0, xmm1}
    TEST_G1_TS_NM str_g1_addpd,        {addpd xmm0, xmm1}
    TEST_G1_TS_NM str_g1_mulsd,        {mulsd xmm0, xmm1}
    TEST_G1_TS_NM str_g1_sqrtpd,       {sqrtpd xmm0, xmm1}
    TEST_G1_TS_NM str_g1_shufps,       {shufps xmm0, xmm1, 0xE4}
    TEST_G1_TS_NM str_g1_packuswb_mm,  {packuswb mm0, mm1}

    ; 1d. Negative controls under CR0.TS=1 (MUST NOT raise #NM) (7 tests)
    TEST_G1_TS_OK str_g1_ok_movnti,    {movnti [scratch32], eax}
    TEST_G1_TS_OK str_g1_ok_sfence,    {sfence}
    TEST_G1_TS_OK str_g1_ok_lfence,    {lfence}
    TEST_G1_TS_OK str_g1_ok_mfence,    {mfence}
    TEST_G1_TS_OK str_g1_ok_clflush,   {clflush [aligned_scratch]}
    TEST_G1_TS_OK str_g1_ok_prefetch,  {prefetchnta [aligned_scratch]}
    TEST_G1_TS_OK str_g1_ok_pause,     {pause}

    ; =========================================================================
    ; GROUP 2: End-to-End Windows XP Lazy FPU/MMX Context-Switch Reproducer
    ;          (Exact JOTR T35 Bink MMX -> preemption -> EMMS -> FLD scenario)
    ;          + Back-to-back CLTS / MOV CR0 TB hflags transition checks
    ; =========================================================================
    RESET_CTRL_REGS
    ; 1. Thread A runs Bink-style MMX -> TOP=0, FTW=0xFF (all 8 x87 tags valid)
    fninit
    movq mm0, [val_mmx_a0]
    movq mm1, [val_mmx_a1]
    pmulhw mm0, mm1
    fxsave [ctx_thread_a]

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
    fxsave [ctx_thread_b_ref]

    ; 3. Context switch B -> A (Windows XP KiSwapContext sets CR0.TS=1 lazily!)
    mov dword [nm_count], 0
    mov dword [nm_last_eip], 0
    mov dword [jotr_out_x], 0xDEADBEEF
    mov dword [nm_mode], 1
    mov eax, cr0
    or  eax, CR0_TS
    mov cr0, eax

    ; 4. Thread A resumes right at EMMS at the end of binkw32.dll, then
    ;    immediately executes x87 FLD + FSTP for draw[2] overlay vertex x=1023.0f!
.g2_emms_site:
    emms
.g2_fld_site:
    fld dword [val_f32_1023]
    fstp dword [jotr_out_x]

    mov dword [nm_mode], 0
    fxsave [fx_after]
    inc dword [total_tests]
    inc dword [g2_count]

    mov eax, [nm_count]
    cmp eax, 1
    je .g2_chk_eip
    mov dword [cur_test_name], str_g2_jotr_nm_cnt
    mov ebx, 1
    call record_fail_state
.g2_chk_eip:
    mov eax, [nm_last_eip]
    cmp eax, .g2_emms_site
    je .g2_chk_out
    mov dword [cur_test_name], str_g2_jotr_nm_eip
    mov ebx, .g2_emms_site
    call record_fail_eip
.g2_chk_out:
    mov eax, [jotr_out_x]
    cmp eax, 0x447FC000
    je .g2_chk_sw
    mov dword [cur_test_name], str_g2_jotr_out_x
    mov ebx, 0x447FC000
    call record_fail_state
.g2_chk_sw:
    movzx eax, word [fx_after + 2]
    test eax, 0x0041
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
    mov dword [cur_test_name], str_g2_jotr_b_saved
    mov esi, ctx_thread_b_ref
    mov edi, ctx_thread_b
    call verify_fxsave_match

    ; 2b. Back-to-back CLTS / MOV CR0 TB hflags transition checks (no stale TS cache!)
    RESET_CTRL_REGS
    mov eax, cr0
    or  eax, CR0_TS
    mov cr0, eax
    mov dword [nm_mode], 0
    mov dword [last_vec], 0
    mov dword [last_err], 0
    mov dword [recover_eip], .g2_clts_after
    mov dword [cur_test_name], str_g2_clts_tb
    clts                             ; MUST clear TB TS state immediately!
    emms
    fld dword [val_f32_1023]
    fstp dword [jotr_out_x]
    addps xmm0, xmm1
.g2_clts_after:
    inc dword [total_tests]
    inc dword [g2_count]
    cmp dword [last_vec], 0
    je .g2_clts_val_ok
    mov eax, [last_vec]
    xor ebx, ebx
    call record_fail_vec
.g2_clts_val_ok:
    cmp dword [jotr_out_x], 0x447FC000
    je .g2_setts_tb
    mov eax, [jotr_out_x]
    mov ebx, 0x447FC000
    call record_fail_state

.g2_setts_tb:
    ; Reverse transition: run FPU op (TS=0), set CR0.TS=1, immediately run EMMS -> MUST #NM!
    RESET_CTRL_REGS
    fld1
    fstp dword [scratch32]
    mov eax, cr0
    or  eax, CR0_TS
    mov dword [nm_mode], 0
    mov dword [last_vec], 0
    mov dword [last_err], 0
    mov dword [last_eip], 0
    mov dword [recover_eip], .g2_setts_after
    mov dword [cur_test_name], str_g2_setts_tb
    mov cr0, eax                     ; MUST break TB and arm CR0.TS=1 immediately!
.g2_setts_insn:
    emms
.g2_setts_after:
    inc dword [total_tests]
    inc dword [g2_count]
    cmp dword [last_vec], 7
    je .g2_setts_eip
    mov eax, [last_vec]
    mov ebx, 7
    call record_fail_vec
    jmp .g2_done
.g2_setts_eip:
    cmp dword [last_eip], .g2_setts_insn
    je .g2_done
    mov eax, [last_eip]
    mov ebx, .g2_setts_insn
    call record_fail_eip
.g2_done:
    RESET_CTRL_REGS

    ; =========================================================================
    ; GROUP 3: Lazy KiTrap07 Context Switch across MMX/SSE bridge, hx87 JIT,
    ;          SSE_FAST, and x87/SSE control instructions (25 tests)
    ; =========================================================================
    call run_group3_lazy_switches

    ; =========================================================================
    ; GROUP 4: CR0.EM=1 Matrix (#UD vs #NM), 5-case FWAIT CR0.EM/MP/TS Matrix,
    ;          and Negative Controls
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
    ; Expanded MMX/SSE/SSE2/MXCSR under CR0.EM=1 (both TS=0 and TS=1 -> #UD wins)
    TEST_G4_EM_UD str_g4_pshufw,     str_g4_pshufw_ts,     {pshufw mm0, mm1, 0x1B}
    TEST_G4_EM_UD str_g4_movntq,     str_g4_movntq_ts,     {movntq [aligned_scratch], mm0}
    TEST_G4_EM_UD str_g4_maskmovq,   str_g4_maskmovq_ts,   {maskmovq mm0, mm1}
    TEST_G4_EM_UD str_g4_addpd,      str_g4_addpd_ts,      {addpd xmm0, xmm1}
    TEST_G4_EM_UD str_g4_ldmxcsr,    str_g4_ldmxcsr_ts,    {ldmxcsr [mxcsr_default]}
    TEST_G4_EM_UD str_g4_stmxcsr,    str_g4_stmxcsr_ts,    {stmxcsr [scratch32]}
    TEST_G4_EM_UD str_g4_movntps,    str_g4_movntps_ts,    {movntps [aligned_scratch], xmm0}
    TEST_G4_EM_UD str_g4_movntdq,    str_g4_movntdq_ts,    {movntdq [aligned_scratch], xmm0}
    TEST_G4_EM_UD str_g4_maskmovdqu, str_g4_maskmovdqu_ts, {maskmovdqu xmm0, xmm1}

    ; x87 & FXSAVE/FXRSTOR under CR0.EM=1 MUST raise #NM (vector 7), NOT #UD!
    TEST_G4_EM_NM str_g4_fld_nm,     str_g4_fld_ts_nm,     {fld1}
    TEST_G4_EM_NM str_g4_fninit_nm,  str_g4_fninit_ts_nm,  {fninit}
    TEST_G4_EM_NM str_g4_fxsave_nm,  str_g4_fxsave_ts_nm,  {fxsave [fx_scratch]}
    TEST_G4_EM_NM str_g4_fxrstor_nm, str_g4_fxrstor_ts_nm, {fxrstor [fx_before]}

    ; Full 5-case FWAIT matrix across (CR0.EM, CR0.MP, CR0.TS):
    ; #NM fires ONLY when MP=1 && TS=1 (EM does NOT fault FWAIT!)
    RESET_CTRL_REGS
    mov eax, cr0
    or  eax, (CR0_MP | CR0_TS)
    and eax, ~CR0_EM
    mov cr0, eax
    PROBE_INSN str_g4_fwait_mp1_ts1, 7, 0, {fwait}
    inc dword [g4_count]

    RESET_CTRL_REGS
    mov eax, cr0
    and eax, ~(CR0_EM | CR0_MP)
    or  eax, CR0_TS
    mov cr0, eax
    PROBE_INSN str_g4_fwait_mp0_ts1, 0, 0, {fwait}
    inc dword [g4_count]

    RESET_CTRL_REGS
    mov eax, cr0
    and eax, ~(CR0_EM | CR0_TS)
    or  eax, CR0_MP
    mov cr0, eax
    PROBE_INSN str_g4_fwait_mp1_ts0, 0, 0, {fwait}
    inc dword [g4_count]

    RESET_CTRL_REGS
    mov eax, cr0
    and eax, ~(CR0_MP | CR0_TS)
    or  eax, CR0_EM
    mov cr0, eax
    PROBE_INSN str_g4_fwait_em1_mp0, 0, 0, {fwait}
    inc dword [g4_count]

    RESET_CTRL_REGS
    mov eax, cr0
    or  eax, (CR0_EM | CR0_MP | CR0_TS)
    mov cr0, eax
    PROBE_INSN str_g4_fwait_em1_mp1_ts1, 7, 0, {fwait}
    inc dword [g4_count]

    ; Negative controls under CR0.EM=1 (MUST succeed!)
    TEST_G4_EM_OK str_g4_ok_movnti,   {movnti [scratch32], eax}
    TEST_G4_EM_OK str_g4_ok_sfence,   {sfence}
    TEST_G4_EM_OK str_g4_ok_lfence,   {lfence}
    TEST_G4_EM_OK str_g4_ok_mfence,   {mfence}
    TEST_G4_EM_OK str_g4_ok_clflush,  {clflush [aligned_scratch]}
    TEST_G4_EM_OK str_g4_ok_prefetch, {prefetchnta [aligned_scratch]}

    ; =========================================================================
    ; GROUP 5: CR4.OSFXSR=0 Gate & CR4.OSXMMEXCPT=0/1 Gate (#XM vs #UD)
    ; =========================================================================
    ; 5a. CR4.OSFXSR=0: Pure MMX + SSE/SSE2-MMX-only + FXSAVE/FXRSTOR succeed
    TEST_G5_OSFXSR str_g5_emms_ok,      0, {emms}
    TEST_G5_OSFXSR str_g5_paddb_ok,     0, {paddb mm0, mm1}
    TEST_G5_OSFXSR str_g5_pshufw_ok,    0, {pshufw mm0, mm1, 0x1B}
    TEST_G5_OSFXSR str_g5_pavgb_ok,     0, {pavgb mm0, mm1}
    TEST_G5_OSFXSR str_g5_pmovmskb_ok,  0, {pmovmskb eax, mm0}
    TEST_G5_OSFXSR str_g5_movntq_ok,    0, {movntq [aligned_scratch], mm0}
    TEST_G5_OSFXSR str_g5_maskmovq_ok,  0, {maskmovq mm0, mm1}
    TEST_G5_OSFXSR str_g5_paddq_mm_ok,  0, {paddq mm0, mm1}
    TEST_G5_OSFXSR str_g5_fxsave_ok,    0, {fxsave [fx_scratch]}
    TEST_G5_OSFXSR str_g5_fxrstor_ok,   0, {fxrstor [fx_before]}
    ; 5b. CR4.OSFXSR=0: XMM/MXCSR & legacy SSE/SSE2 bridge ops -> #UD (vec 6)
    TEST_G5_OSFXSR str_g5_movq2dq,      6, {movq2dq xmm0, mm0}
    TEST_G5_OSFXSR str_g5_movdq2q,      6, {movdq2q mm0, xmm0}
    TEST_G5_OSFXSR str_g5_cvtpi2ps,     6, {cvtpi2ps xmm0, mm0}
    TEST_G5_OSFXSR str_g5_cvtpi2pd,     6, {cvtpi2pd xmm0, mm0}
    TEST_G5_OSFXSR str_g5_cvtps2pi,     6, {cvtps2pi mm0, xmm0}
    TEST_G5_OSFXSR str_g5_cvtpd2pi,     6, {cvtpd2pi mm0, xmm0}
    TEST_G5_OSFXSR str_g5_cvttps2pi,    6, {cvttps2pi mm0, xmm0}
    TEST_G5_OSFXSR str_g5_cvttpd2pi,    6, {cvttpd2pi mm0, xmm0}
    TEST_G5_OSFXSR str_g5_addps_ud,     6, {addps xmm0, xmm1}
    TEST_G5_OSFXSR str_g5_addpd_ud,     6, {addpd xmm0, xmm1}
    TEST_G5_OSFXSR str_g5_ldmxcsr_ud,   6, {ldmxcsr [mxcsr_default]}
    TEST_G5_OSFXSR str_g5_stmxcsr_ud,   6, {stmxcsr [scratch32]}
    TEST_G5_OSFXSR str_g5_movntps_ud,   6, {movntps [aligned_scratch], xmm0}
    TEST_G5_OSFXSR str_g5_movntdq_ud,   6, {movntdq [aligned_scratch], xmm0}
    TEST_G5_OSFXSR str_g5_maskmovdqu_ud,6, {maskmovdqu xmm0, xmm1}

    ; 5c. CR4.OSXMMEXCPT=1 (#XM vec 19) vs CR4.OSXMMEXCPT=0 (#UD vec 6) + dest preservation
    call run_group5_osxmmexcpt

    ; =========================================================================
    ; GROUP 6: CR0.NE=1 #MF(16), Forbidden Encodings (EMMS prefixes, MOVNTQ/
    ;          MOVNTDQ mod=3), 16-Byte Alignment #GP(0), and Reserved MXCSR
    ; =========================================================================
    call run_group6_mf_enc_align

    ; =========================================================================
    ; GROUP 7: 32-Bit Paging Fault-Restart Atomicity & Mid-TB Flush + Priority
    ; =========================================================================
    call run_group7_paging_atomicity

    ; =========================================================================
    ; GROUP 8: Real Asynchronous 8254 PIT IRQ0 Preemptive Windows XP Lazy-FPU
    ;          Scheduler Stress (Thread A Bink MMX/EMMS/x87 vs Thread B SSE2/x87)
    ; =========================================================================
    call run_group8_pit_preemptive_sched

    ; Clean up FPU/MMX state before reporting
    RESET_CTRL_REGS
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

    DBG_PRINT msg_g7
    mov eax, [g7_count]
    call dbg_put_dec
    DBG_PRINT msg_nl

    DBG_PRINT msg_g8
    mov eax, [g8_count]
    call dbg_put_dec
    DBG_PRINT msg_g8_sw
    mov eax, [sched_nm_switches]
    call dbg_put_dec
    DBG_PRINT msg_g8_ticks
    mov eax, [sched_irq_ticks]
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
; Group 3: Lazy Context Switch Subroutines (25 instructions)
; =============================================================================
prep_g3_lazy_switch:
    RESET_CTRL_REGS
    ; Thread A (MMX+XMM): MM0={10,-20}, XMM0={3.0f,-4.0f,5.0f,6.0f}, XMM1={7.0,-8.0}
    fninit
    ldmxcsr [mxcsr_default]
    movq mm0, [g3_a_mm0]
    movaps xmm0, [g3_a_xmm0]
    movaps xmm1, [g3_a_xmm1]
    fxsave [ctx_thread_a]

    ; Thread B live state: clean x87 stack {1.0f, 2.0f}, XMM0/XMM1 = sentinel B
    fninit
    ldmxcsr [mxcsr_b]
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

; Variant for x87-stack Thread A (ST0=20.0, ST1=5.0, FCW=0x037F, MXCSR=0x1F80)
prep_g3_lazy_switch_x87:
    RESET_CTRL_REGS
    fninit
    ldmxcsr [mxcsr_default]
    fld qword [val_f64_5]            ; ST1 = 5.0
    fld qword [val_f64_20]           ; ST0 = 20.0
    movaps xmm0, [g3_a_xmm0]
    movaps xmm1, [g3_a_xmm1]
    fxsave [ctx_thread_a]

    fninit
    ldmxcsr [mxcsr_b]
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
    ; 3.1 MOVQ2DQ
    mov dword [cur_test_name], str_g3_movq2dq
    call prep_g3_lazy_switch
.g3_s1:
    movq2dq xmm2, mm0
    movaps [g3_out_128], xmm2
    mov eax, .g3_s1
    call finish_g3_lazy_switch
    cmp dword [g3_out_128 + 0], 10
    jne .g3_fail_val
    cmp dword [g3_out_128 + 4], -20
    jne .g3_fail_val

    ; 3.2 MOVDQ2Q
    mov dword [cur_test_name], str_g3_movdq2q
    call prep_g3_lazy_switch
.g3_s2:
    movdq2q mm2, xmm0
    movq [g3_out_64], mm2
    mov eax, .g3_s2
    call finish_g3_lazy_switch
    cmp dword [g3_out_64 + 0], 0x40400000
    jne .g3_fail_val
    cmp dword [g3_out_64 + 4], 0xC0800000
    jne .g3_fail_val

    ; 3.3 CVTPI2PS
    mov dword [cur_test_name], str_g3_cvtpi2ps
    call prep_g3_lazy_switch
.g3_s3:
    cvtpi2ps xmm2, mm0
    movaps [g3_out_128], xmm2
    mov eax, .g3_s3
    call finish_g3_lazy_switch
    cmp dword [g3_out_128 + 0], 0x41200000
    jne .g3_fail_val
    cmp dword [g3_out_128 + 4], 0xC1A00000
    jne .g3_fail_val

    ; 3.4 CVTPI2PD
    mov dword [cur_test_name], str_g3_cvtpi2pd
    call prep_g3_lazy_switch
.g3_s4:
    cvtpi2pd xmm2, mm0
    movaps [g3_out_128], xmm2
    mov eax, .g3_s4
    call finish_g3_lazy_switch
    cmp dword [g3_out_128 + 4], 0x40240000
    jne .g3_fail_val
    cmp dword [g3_out_128 + 12], 0xC0340000
    jne .g3_fail_val

    ; 3.5 CVTPS2PI
    mov dword [cur_test_name], str_g3_cvtps2pi
    call prep_g3_lazy_switch
.g3_s5:
    cvtps2pi mm2, xmm0
    movq [g3_out_64], mm2
    mov eax, .g3_s5
    call finish_g3_lazy_switch
    cmp dword [g3_out_64 + 0], 3
    jne .g3_fail_val
    cmp dword [g3_out_64 + 4], -4
    jne .g3_fail_val

    ; 3.6 CVTPD2PI
    mov dword [cur_test_name], str_g3_cvtpd2pi
    call prep_g3_lazy_switch
.g3_s6:
    cvtpd2pi mm2, xmm1
    movq [g3_out_64], mm2
    mov eax, .g3_s6
    call finish_g3_lazy_switch
    cmp dword [g3_out_64 + 0], 7
    jne .g3_fail_val
    cmp dword [g3_out_64 + 4], -8
    jne .g3_fail_val

    ; 3.7 CVTTPS2PI
    mov dword [cur_test_name], str_g3_cvttps2pi
    call prep_g3_lazy_switch
.g3_s7:
    cvttps2pi mm2, xmm0
    movq [g3_out_64], mm2
    mov eax, .g3_s7
    call finish_g3_lazy_switch
    cmp dword [g3_out_64 + 0], 3
    jne .g3_fail_val
    cmp dword [g3_out_64 + 4], -4
    jne .g3_fail_val

    ; 3.8 CVTTPD2PI
    mov dword [cur_test_name], str_g3_cvttpd2pi
    call prep_g3_lazy_switch
.g3_s8:
    cvttpd2pi mm2, xmm1
    movq [g3_out_64], mm2
    mov eax, .g3_s8
    call finish_g3_lazy_switch
    cmp dword [g3_out_64 + 0], 7
    jne .g3_fail_val
    cmp dword [g3_out_64 + 4], -8
    jne .g3_fail_val

    ; 3.9 hx87 FADD m64 (Thread A ST0=20.0 + 1.0 = 21.0f = 0x41A80000)
    mov dword [cur_test_name], str_g3_fadd_m64
    call prep_g3_lazy_switch_x87
.g3_s9:
    fadd qword [val_f64_1]
    fstp dword [g3_out_64]
    mov eax, .g3_s9
    call finish_g3_lazy_switch
    cmp dword [g3_out_64], 0x41A80000
    jne .g3_fail_val

    ; 3.10 hx87 FMUL m32 (Thread A ST0=20.0 * 2.0 = 40.0f = 0x42200000)
    mov dword [cur_test_name], str_g3_fmul_m32
    call prep_g3_lazy_switch_x87
.g3_s10:
    fmul dword [val_f32_2]
    fstp dword [g3_out_64]
    mov eax, .g3_s10
    call finish_g3_lazy_switch
    cmp dword [g3_out_64], 0x42200000
    jne .g3_fail_val

    ; 3.11 hx87 FSUB ST0, ST1 (Thread A 20.0 - 5.0 = 15.0f = 0x41700000)
    mov dword [cur_test_name], str_g3_fsub_st1
    call prep_g3_lazy_switch_x87
.g3_s11:
    fsub st0, st1
    fstp dword [g3_out_64]
    mov eax, .g3_s11
    call finish_g3_lazy_switch
    cmp dword [g3_out_64], 0x41700000
    jne .g3_fail_val

    ; 3.12 hx87 FDIVP ST1, ST0 (Thread A ST1/ST0 = 5.0 / 20.0 = 0.25f = 0x3E800000)
    mov dword [cur_test_name], str_g3_fdivp
    call prep_g3_lazy_switch_x87
.g3_s12:
    fdivp st1, st0
    fstp dword [g3_out_64]
    mov eax, .g3_s12
    call finish_g3_lazy_switch
    cmp dword [g3_out_64], 0x3E800000
    jne .g3_fail_val

    ; 3.13 SSE_FAST ADDPS (Thread A XMM0={3,-4,5,6} + {1,1,1,1} = {4,-3,6,7})
    mov dword [cur_test_name], str_g3_addps
    call prep_g3_lazy_switch_x87
.g3_s13:
    addps xmm0, [val_xmm_ones_f32]
    movaps [g3_out_128], xmm0
    mov eax, .g3_s13
    call finish_g3_lazy_switch
    cmp dword [g3_out_128 + 0], 0x40800000 ; 4.0f
    jne .g3_fail_val
    cmp dword [g3_out_128 + 4], 0xC0400000 ; -3.0f
    jne .g3_fail_val

    ; 3.14 SSE_FAST MULPD (Thread A XMM1={7.0,-8.0} * {2.0,2.0} = {14.0,-16.0})
    mov dword [cur_test_name], str_g3_mulpd
    call prep_g3_lazy_switch_x87
.g3_s14:
    mulpd xmm1, [val_xmm_twos_f64]
    movaps [g3_out_128], xmm1
    mov eax, .g3_s14
    call finish_g3_lazy_switch
    cmp dword [g3_out_128 + 4], 0x402C0000  ; 14.0 hi
    jne .g3_fail_val
    cmp dword [g3_out_128 + 12], 0xC0300000 ; -16.0 hi
    jne .g3_fail_val

    ; 3.15 SSE_FAST SUBSS (Thread A XMM0[0]=3.0f - 1.0f = 2.0f)
    mov dword [cur_test_name], str_g3_subss
    call prep_g3_lazy_switch_x87
.g3_s15:
    subss xmm0, [val_f32_1]
    movaps [g3_out_128], xmm0
    mov eax, .g3_s15
    call finish_g3_lazy_switch
    cmp dword [g3_out_128 + 0], 0x40000000 ; 2.0f
    jne .g3_fail_val

    ; 3.16 SSE_FAST ADDSD (Thread A XMM1[0]=7.0 + 1.0 = 8.0)
    mov dword [cur_test_name], str_g3_addsd
    call prep_g3_lazy_switch_x87
.g3_s16:
    addsd xmm1, [val_f64_1]
    movaps [g3_out_128], xmm1
    mov eax, .g3_s16
    call finish_g3_lazy_switch
    cmp dword [g3_out_128 + 4], 0x40200000 ; 8.0 hi
    jne .g3_fail_val

    ; 3.17 FNSTSW AX (Thread A TOP=6 -> SW & 0x3800 == 0x3000)
    mov dword [cur_test_name], str_g3_fnstsw
    call prep_g3_lazy_switch_x87
    xor eax, eax
.g3_s17:
    fnstsw ax
    mov [g3_out_64], eax
    mov eax, .g3_s17
    call finish_g3_lazy_switch
    mov eax, [g3_out_64]
    and eax, 0x3800
    cmp eax, 0x3000
    jne .g3_fail_val

    ; 3.18 FNSTCW (Thread A FCW=0x037F)
    mov dword [cur_test_name], str_g3_fnstcw
    call prep_g3_lazy_switch_x87
    mov word [scratch16], 0
.g3_s18:
    fnstcw [scratch16]
    mov eax, .g3_s18
    call finish_g3_lazy_switch
    movzx eax, word [scratch16]
    cmp eax, 0x037F
    jne .g3_fail_val

    ; 3.19 FLDCW (Thread A loads RC=truncate 0x0F7F)
    mov dword [cur_test_name], str_g3_fldcw
    call prep_g3_lazy_switch_x87
.g3_s19:
    fldcw [cw_trunc]
    fnstcw [scratch16]
    mov eax, .g3_s19
    call finish_g3_lazy_switch
    movzx eax, word [scratch16]
    cmp eax, 0x0F7F
    jne .g3_fail_val

    ; 3.20 FNINIT (traps #NM, restores A, then resets A cleanly while B stays intact!)
    mov dword [cur_test_name], str_g3_fninit
    call prep_g3_lazy_switch_x87
.g3_s20:
    fninit
    fnstsw ax
    mov [g3_out_64], eax
    mov eax, .g3_s20
    call finish_g3_lazy_switch
    movzx eax, word [g3_out_64]
    test eax, eax
    jnz .g3_fail_val

    ; 3.21 STMXCSR (must return Thread A MXCSR=0x1F80, NOT Thread B MXCSR=0x5F80!)
    mov dword [cur_test_name], str_g3_stmxcsr
    call prep_g3_lazy_switch_x87
    mov dword [scratch32], 0
.g3_s21:
    stmxcsr [scratch32]
    mov eax, .g3_s21
    call finish_g3_lazy_switch
    cmp dword [scratch32], 0x1F80
    jne .g3_fail_val

    ; 3.22 LDMXCSR (loads 0x3F80 onto Thread A while Thread B keeps 0x5F80!)
    mov dword [cur_test_name], str_g3_ldmxcsr
    call prep_g3_lazy_switch_x87
.g3_s22:
    ldmxcsr [mxcsr_rd]
    stmxcsr [scratch32]
    mov eax, .g3_s22
    call finish_g3_lazy_switch
    cmp dword [scratch32], 0x3F80
    jne .g3_fail_val

    ; 3.23 FWAIT (MP=1, TS=1 -> triggers KiTrap07, restores A cleanly!)
    mov dword [cur_test_name], str_g3_fwait
    call prep_g3_lazy_switch_x87
.g3_s23:
    fwait
    fstp dword [g3_out_64]
    mov eax, .g3_s23
    call finish_g3_lazy_switch
    cmp dword [g3_out_64], 0x41A00000 ; 20.0f
    jne .g3_fail_val

    ; 3.24 FXSAVE (traps #NM, swaps B->A, then FXSAVE writes Thread A's exact state!)
    mov dword [cur_test_name], str_g3_fxsave
    call prep_g3_lazy_switch_x87
.g3_s24:
    fxsave [fx_scratch]
    mov eax, .g3_s24
    call finish_g3_lazy_switch
    mov esi, ctx_thread_a
    mov edi, fx_scratch
    call verify_fxsave_match

    ; 3.25 FXRSTOR (traps #NM, swaps B->A, then restores ctx_thread_a cleanly!)
    mov dword [cur_test_name], str_g3_fxrstor
    call prep_g3_lazy_switch_x87
.g3_s25:
    fxrstor [ctx_thread_a]
    fstp dword [g3_out_64]
    mov eax, .g3_s25
    call finish_g3_lazy_switch
    cmp dword [g3_out_64], 0x41A00000 ; 20.0f
    jne .g3_fail_val
    ret

.g3_fail_val:
    mov ebx, 0x11111111
    call record_fail_state
    ret

; =============================================================================
; Group 5c: CR4.OSXMMEXCPT=1 (#XM vec 19) vs CR4.OSXMMEXCPT=0 (#UD vec 6)
; =============================================================================
run_group5_osxmmexcpt:
    ; 1. Unmasked DIVSS 1.0/0.0 with OSXMMEXCPT=1 -> #XM (vec 19), dest untouched!
    RESET_CTRL_REGS
    ldmxcsr [mxcsr_unmask_zm]        ; ZM=0 (bit 9 cleared) -> unmasked #Z
    movaps xmm0, [val_xmm_ones_f32]
    movaps xmm1, [val_xmm_zeros]
    PROBE_INSN str_g5_xm_divss, 19, 0, {divss xmm0, xmm1}
    inc dword [g5_count]
    movaps [g3_out_128], xmm0
    cmp dword [g3_out_128 + 0], 0x3F800000 ; dest MUST stay 1.0f!
    je .g5_xm_1_ok
    mov eax, [g3_out_128 + 0]
    mov ebx, 0x3F800000
    call record_fail_state
.g5_xm_1_ok:

    ; 2. Same unmasked DIVSS 1.0/0.0 with OSXMMEXCPT=0 -> #UD (vec 6), dest untouched!
    RESET_CTRL_REGS
    ldmxcsr [mxcsr_unmask_zm]
    mov eax, cr4
    and eax, ~CR4_OSXMMEXCPT
    mov cr4, eax
    movaps xmm0, [val_xmm_ones_f32]
    movaps xmm1, [val_xmm_zeros]
    PROBE_INSN str_g5_ud_divss, 6, 0, {divss xmm0, xmm1}
    inc dword [g5_count]
    movaps [g3_out_128], xmm0
    cmp dword [g3_out_128 + 0], 0x3F800000
    je .g5_xm_2_ok
    mov eax, [g3_out_128 + 0]
    mov ebx, 0x3F800000
    call record_fail_state
.g5_xm_2_ok:

    ; 3. Unmasked SQRTPS(-1.0) with OSXMMEXCPT=1 -> #XM (vec 19)
    RESET_CTRL_REGS
    ldmxcsr [mxcsr_unmask_im]        ; IM=0 (bit 7 cleared) -> unmasked #I
    movaps xmm0, [val_xmm_b0]
    movaps xmm1, [val_xmm_neg1_f32]
    PROBE_INSN str_g5_xm_sqrtps, 19, 0, {sqrtps xmm0, xmm1}
    inc dword [g5_count]
    movaps [g3_out_128], xmm0
    cmp dword [g3_out_128 + 0], 0x3F800000 ; xmm0 sentinel preserved
    je .g5_xm_3_ok
    mov eax, [g3_out_128 + 0]
    mov ebx, 0x3F800000
    call record_fail_state
.g5_xm_3_ok:

    ; 4. Same unmasked SQRTPS(-1.0) with OSXMMEXCPT=0 -> #UD (vec 6)
    RESET_CTRL_REGS
    ldmxcsr [mxcsr_unmask_im]
    mov eax, cr4
    and eax, ~CR4_OSXMMEXCPT
    mov cr4, eax
    movaps xmm0, [val_xmm_b0]
    movaps xmm1, [val_xmm_neg1_f32]
    PROBE_INSN str_g5_ud_sqrtps, 6, 0, {sqrtps xmm0, xmm1}
    inc dword [g5_count]

    ; 5. Unmasked ADDSD(1.0, SNaN) with OSXMMEXCPT=1 -> #XM (vec 19)
    RESET_CTRL_REGS
    ldmxcsr [mxcsr_unmask_im]
    movaps xmm0, [val_xmm_twos_f64]
    movaps xmm1, [val_xmm_snan_f64]
    PROBE_INSN str_g5_xm_addsd, 19, 0, {addsd xmm0, xmm1}
    inc dword [g5_count]

    ; 6. Same unmasked ADDSD(1.0, SNaN) with OSXMMEXCPT=0 -> #UD (vec 6)
    RESET_CTRL_REGS
    ldmxcsr [mxcsr_unmask_im]
    mov eax, cr4
    and eax, ~CR4_OSXMMEXCPT
    mov cr4, eax
    movaps xmm0, [val_xmm_twos_f64]
    movaps xmm1, [val_xmm_snan_f64]
    PROBE_INSN str_g5_ud_addsd, 6, 0, {addsd xmm0, xmm1}
    inc dword [g5_count]

    ; 7. Masked DIVSS 1.0/0.0 with OSXMMEXCPT=0 -> MUST succeed (vec 0, +Inf)!
    RESET_CTRL_REGS
    ldmxcsr [mxcsr_default]
    mov eax, cr4
    and eax, ~CR4_OSXMMEXCPT
    mov cr4, eax
    movaps xmm0, [val_xmm_ones_f32]
    movaps xmm1, [val_xmm_zeros]
    PROBE_INSN str_g5_masked_ok, 0, 0, {divss xmm0, xmm1}
    inc dword [g5_count]
    movaps [g3_out_128], xmm0
    cmp dword [g3_out_128 + 0], 0x7F800000 ; +Inf
    je .g5_xm_done
    mov eax, [g3_out_128 + 0]
    mov ebx, 0x7F800000
    call record_fail_state
.g5_xm_done:
    RESET_CTRL_REGS
    ldmxcsr [mxcsr_default]
    ret

; =============================================================================
; Group 6: CR0.NE=1 #MF(16), Forbidden Encodings, Alignment #GP(0), MXCSR #GP
; =============================================================================
run_group6_mf_enc_align:
    RESET_CTRL_REGS

    ; 6a. Trigger unmasked x87 #Z (1.0 / 0.0) under CR0.NE=1:
    ;     Non-waiting control ops MUST NOT raise #MF; waiting ops MUST raise #MF(16)!
    fninit
    fldcw [cw_unmask_zm]             ; ZM=0 (bit 2 cleared)
    fld1
    fldz
    fdivp st1, st0                   ; latches ZE + ES + B without faulting yet

    ; Non-waiting ops MUST succeed (vec 0) with ES still pending:
    PROBE_INSN str_g6_nw_fnstsw,  0, 0, {fnstsw ax}
    inc dword [g6_count]
    PROBE_INSN str_g6_nw_fnstcw,  0, 0, {fnstcw [scratch16]}
    inc dword [g6_count]
    PROBE_INSN str_g6_nw_fxsave,  0, 0, {fxsave [fx_scratch]}
    inc dword [g6_count]
    PROBE_INSN str_g6_nw_fxrstor, 0, 0, {fxrstor [fx_scratch]}
    inc dword [g6_count]
    ; Waiting ops (including FLDCW when ES is already 1) MUST raise #MF (vector 16);
    ; invalid x87 opcode MUST still raise #UD (6):
    PROBE_INSN str_g6_w_fldcw,    16, 0, {fldcw [cw_unmask_zm]}
    inc dword [g6_count]
    PROBE_INSN str_g6_w_fwait,    16, 0, {fwait}
    inc dword [g6_count]
    PROBE_INSN str_g6_w_fnop,     16, 0, {fnop}
    inc dword [g6_count]
    PROBE_INSN str_g6_w_fld1,     16, 0, {fld1}
    inc dword [g6_count]
    PROBE_INSN str_g6_w_fadd,     16, 0, {fadd st0, st0}
    inc dword [g6_count]
    PROBE_INSN str_g6_w_fld_mem,  16, 0, {fld dword [val_f32_1]}
    inc dword [g6_count]
    PROBE_INSN str_g6_w_fstp_mem, 16, 0, {fstp dword [scratch32]}
    inc dword [g6_count]
    PROBE_INSN str_g6_w_fstsw,    16, 0, {db 0x9B, 0xDF, 0xE0} ; fstsw ax (fwait + fnstsw)
    inc dword [g6_count]
    PROBE_INSN str_g6_w_fclex,    16, 0, {db 0x9B, 0xDB, 0xE2} ; fclex (fwait + fnclex)
    inc dword [g6_count]
    PROBE_INSN str_g6_ud_over_mf,  6, 0, {db 0xD9, 0xD1}        ; illegal x87 -> #UD beats #MF
    inc dword [g6_count]

    ; Non-waiting FNCLEX clears ES/B -> subsequent FWAIT succeeds (vec 0)!
    PROBE_INSN str_g6_nw_fnclex,  0, 0, {fnclex}
    inc dword [g6_count]
    PROBE_INSN str_g6_fwait_clr,  0, 0, {fwait}
    inc dword [g6_count]

    ; 6b. hx87-fast masked FDIV 1/0 -> FLDCW unmask ZM -> FWAIT MUST raise #MF(16)!
    ;     Verifies FLDCW syncs hx87_sw_dirty and recomputes FPUS_SE!
    fninit
    fldcw [cw_default]               ; all masked -> hx87 fast path eligible
    fld1
    fdiv dword [val_f32_0]           ; sets ZE (possibly only in host x87 SW!)
    fldcw [cw_unmask_zm]             ; unmask ZM -> must sync host SW & set ES/B!
    PROBE_INSN str_g6_hx87_fldcw_mf, 16, 0, {fwait}
    inc dword [g6_count]
    fnclex
    fninit

    ; 6c. Forbidden encodings -> #UD (vector 6)
    PROBE_INSN str_g6_emms_66,     6, 0, {db 0x66, 0x0F, 0x77}
    inc dword [g6_count]
    PROBE_INSN str_g6_emms_f2,     6, 0, {db 0xF2, 0x0F, 0x77}
    inc dword [g6_count]
    PROBE_INSN str_g6_emms_f3,     6, 0, {db 0xF3, 0x0F, 0x77}
    inc dword [g6_count]
    ; MOVNTQ r, mm (0F E7 C0) & MOVNTDQ r, xmm (66 0F E7 C0): mod=3 MUST raise #UD!
    PROBE_INSN str_g6_movntq_r,    6, 0, {db 0x0F, 0xE7, 0xC0}
    inc dword [g6_count]
    PROBE_INSN str_g6_movntdq_r,   6, 0, {db 0x66, 0x0F, 0xE7, 0xC0}
    inc dword [g6_count]
    ; MOVNTPS r, xmm (0F 2B C0) & MOVNTPD r, xmm (66 0F 2B C0): mod=3 MUST raise #UD!
    PROBE_INSN str_g6_movntps_r,   6, 0, {db 0x0F, 0x2B, 0xC0}
    inc dword [g6_count]
    PROBE_INSN str_g6_movntpd_r,   6, 0, {db 0x66, 0x0F, 0x2B, 0xC0}
    inc dword [g6_count]

    ; 6d. 16-byte alignment #GP(0) vs aligned m128 / unaligned m64 OK
    PROBE_INSN str_g6_cvtpd2pi_unal,  13, 0, {cvtpd2pi mm0, [unaligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_cvttpd2pi_unal, 13, 0, {cvttpd2pi mm0, [unaligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_movaps_unal,    13, 0, {movaps xmm0, [unaligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_movapd_unal,    13, 0, {movapd xmm0, [unaligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_movdqa_unal,    13, 0, {movdqa xmm0, [unaligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_movntps_unal,   13, 0, {movntps [unaligned_scratch], xmm0}
    inc dword [g6_count]
    PROBE_INSN str_g6_movntpd_unal,   13, 0, {movntpd [unaligned_scratch], xmm0}
    inc dword [g6_count]
    PROBE_INSN str_g6_movntdq_unal,   13, 0, {movntdq [unaligned_scratch], xmm0}
    inc dword [g6_count]
    PROBE_INSN str_g6_fxsave_unal,    13, 0, {fxsave [unaligned_fx]}
    inc dword [g6_count]
    PROBE_INSN str_g6_fxrstor_unal,   13, 0, {fxrstor [unaligned_fx]}
    inc dword [g6_count]

    PROBE_INSN str_g6_cvtpd2pi_al,    0,  0, {cvtpd2pi mm0, [aligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_cvttpd2pi_al,   0,  0, {cvttpd2pi mm0, [aligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_cvtpi2ps_unal,  0,  0, {cvtpi2ps xmm0, [unaligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_cvtpi2pd_unal,  0,  0, {cvtpi2pd xmm0, [unaligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_cvtps2pi_unal,  0,  0, {cvtps2pi mm0, [unaligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_cvttps2pi_unal, 0,  0, {cvttps2pi mm0, [unaligned_mem]}
    inc dword [g6_count]
    PROBE_INSN str_g6_movntq_unal,    0,  0, {movntq [unaligned_scratch], mm0}
    inc dword [g6_count]

    ; 6e. Reserved MXCSR bits (bits 16..31) -> #GP(0) on LDMXCSR & FXRSTOR
    PROBE_INSN str_g6_ldmxcsr_rsvd,   13, 0, {ldmxcsr [mxcsr_bad_rsvd]}
    inc dword [g6_count]
    fxsave [fx_scratch]
    or dword [fx_scratch + 24], 0x00010000
    PROBE_INSN str_g6_fxrstor_rsvd,   13, 0, {fxrstor [fx_scratch]}
    inc dword [g6_count]
    ret

; =============================================================================
; Group 7: 32-Bit Paging Fault-Restart Atomicity & Mid-TB Flush + Priority
; =============================================================================
; Helper: unmap PG_HI_VA (0x00401000) and invalidate TLB
pg_unmap_hi:
    mov eax, pg_backing_hi
    and eax, ~0xFFF                  ; P=0 (non-present)
    mov [pg_tbl1 + 4], eax
    invlpg [PG_HI_VA]
    ret

run_group7_paging_atomicity:
    RESET_CTRL_REGS
    ; Build minimal 2-table 32-bit page directory:
    ;   PD[0] -> pg_tbl0: identity-maps 0x00000000..0x003FFFFF (P|RW = 3)
    ;   PD[1] -> pg_tbl1:
    ;     PTE[0] (0x00400000) -> pg_backing_lo | 3 (always present)
    ;     PTE[1] (0x00401000) -> pg_backing_hi | 0 (toggleable guard page)
    mov edi, pg_dir
    xor eax, eax
    mov ecx, 1024
    rep stosd

    mov edi, pg_tbl0
    mov eax, 0x00000003
    mov ecx, 1024
.g7_pt0:
    stosd
    add eax, 0x1000
    loop .g7_pt0

    mov edi, pg_tbl1
    xor eax, eax
    mov ecx, 1024
    rep stosd
    mov eax, pg_backing_lo
    or  eax, 3
    mov [pg_tbl1 + 0], eax
    mov eax, pg_backing_hi           ; P=0
    mov [pg_tbl1 + 4], eax

    mov eax, pg_tbl0
    or  eax, 3
    mov [pg_dir + 0], eax
    mov eax, pg_tbl1
    or  eax, 3
    mov [pg_dir + 4], eax

    ; Populate pg_backing_lo & pg_backing_hi before enabling paging
    ; pg_backing_hi + 0: f64 12.5 (0x4029000000000000), also f32x4 {10,20,30,40}
    mov dword [pg_backing_hi + 0], 0x00000000
    mov dword [pg_backing_hi + 4], 0x40290000 ; 12.5 (f64)
    ; Cross-page 16-byte pattern at pg_backing_lo+0xFF8 .. pg_backing_hi+7
    mov dword [pg_backing_lo + 0xFF8], 0x11223344
    mov dword [pg_backing_lo + 0xFFC], 0x55667788
    mov dword [pg_backing_hi + 0x000], 0x99AABBCC
    mov dword [pg_backing_hi + 0x004], 0xDDEEFF00

    ; Enable 32-bit paging
    mov eax, pg_dir
    mov cr3, eax
    mov eax, cr0
    or  eax, CR0_PG
    mov cr0, eax

    ; --- 7.1: Straight-line hx87 TB -> FLD qword [PG_HI_VA] #PF -> restart ---
    mov dword [pg_backing_hi + 0], 0x00000000
    mov dword [pg_backing_hi + 4], 0x40290000 ; 12.5 (f64)
    call pg_unmap_hi
    fninit
    mov dword [pf_mode], 1
    mov dword [pf_count], 0
    mov dword [pf_cr2], 0
    mov dword [pf_err], 0xFFFFFFFF
    mov dword [cur_test_name], str_g7_fld_pf
    ; Straight-line TB: 3 hx87 ops then faulting FLD!
    fld dword [val_f32_2]            ; ST0 = 2.0
    fadd dword [val_f32_1]           ; ST0 = 3.0
    fmul dword [val_f32_2]           ; ST0 = 6.0 (TOP=7, FTW=0x80)
.g7_fld_site:
    fld qword [PG_HI_VA]             ; #PF -> snapshot must see TOP=7, ST0=6.0 -> restart -> ST0=12.5!
    fstp dword [g3_out_64 + 0]       ; 12.5f = 0x41480000
    fstp dword [g3_out_64 + 4]       ; 6.0f  = 0x40C00000
    mov dword [pf_mode], 0
    inc dword [total_tests]
    inc dword [g7_count]
    cmp dword [pf_count], 1
    jne .g7_1_fail
    cmp dword [pf_cr2], PG_HI_VA
    jne .g7_1_fail
    cmp dword [pf_err], 0x00
    jne .g7_1_fail
    cmp dword [pf_eip], .g7_fld_site
    jne .g7_1_fail
    ; Inside #PF handler snapshot: TOP must be 7 (SW & 0x3800 == 0x3800) and FTW == 0x80
    movzx eax, word [pf_snapshot + 2]
    and eax, 0x3800
    cmp eax, 0x3800
    jne .g7_1_fail
    cmp byte [pf_snapshot + 4], 0x80
    jne .g7_1_fail
    ; Post-restart results:
    cmp dword [g3_out_64 + 0], 0x41480000
    jne .g7_1_fail
    cmp dword [g3_out_64 + 4], 0x40C00000
    je .g7_2
.g7_1_fail:
    mov eax, [g3_out_64 + 0]
    mov ebx, 0x41480000
    call record_fail_state

.g7_2:
    ; --- 7.2: Straight-line hx87 TB -> FSTP dword [PG_HI_VA] #PF(write) -> restart ---
    mov dword [pg_backing_hi + 0], 0xDEADBEEF
    call pg_unmap_hi
    fninit
    mov dword [pf_mode], 1
    mov dword [pf_count], 0
    mov dword [cur_test_name], str_g7_fstp_pf
    fld dword [val_f32_1023]
    fadd dword [val_f32_1]           ; ST0 = 1024.0f (0x44800000), TOP=7
.g7_fstp_site:
    fstp dword [PG_HI_VA]            ; #PF(write, err=2) -> MUST NOT pop before restart!
    mov dword [pf_mode], 0
    inc dword [total_tests]
    inc dword [g7_count]
    cmp dword [pf_count], 1
    jne .g7_2_fail
    cmp dword [pf_err], 0x02
    jne .g7_2_fail
    cmp dword [pf_eip], .g7_fstp_site
    jne .g7_2_fail
    ; Snapshot before restart must still have TOP=7 and FTW=0x80 (NOT popped!)
    cmp byte [pf_snapshot + 4], 0x80
    jne .g7_2_fail
    ; After restart: memory has 1024.0f and stack is empty (FTW=0x00)
    cmp dword [PG_HI_VA], 0x44800000
    jne .g7_2_fail
    fxsave [fx_after]
    cmp byte [fx_after + 4], 0x00
    je .g7_3
.g7_2_fail:
    mov eax, [PG_HI_VA]
    mov ebx, 0x44800000
    call record_fail_state

.g7_3:
    ; --- 7.3: Straight-line hx87 TB -> FISTP dword [PG_HI_VA] #PF(write) -> restart ---
    mov dword [pg_backing_hi + 0], 0xDEADBEEF
    call pg_unmap_hi
    fninit
    mov dword [pf_mode], 1
    mov dword [pf_count], 0
    mov dword [cur_test_name], str_g7_fistp_pf
    fild dword [val_i32_42]          ; ST0 = 42, TOP=7
    fadd dword [val_f32_2]           ; ST0 = 44
.g7_fistp_site:
    fistp dword [PG_HI_VA]           ; #PF(write) -> MUST NOT pop before restart!
    mov dword [pf_mode], 0
    inc dword [total_tests]
    inc dword [g7_count]
    cmp dword [pf_count], 1
    jne .g7_3_fail
    cmp dword [pf_err], 0x02
    jne .g7_3_fail
    cmp byte [pf_snapshot + 4], 0x80
    jne .g7_3_fail
    cmp dword [PG_HI_VA], 44
    je .g7_4
.g7_3_fail:
    mov eax, [PG_HI_VA]
    mov ebx, 44
    call record_fail_state

.g7_4:
    ; --- 7.4: 8-reg SSE_FAST xmm_cache saturation -> ADDPS xmm7, [PG_HI_VA] #PF -> restart ---
    ; Put {10.0f, 20.0f, 30.0f, 40.0f} at pg_backing_hi
    mov dword [pg_backing_hi + 0],  0x41200000
    mov dword [pg_backing_hi + 4],  0x41A00000
    mov dword [pg_backing_hi + 8],  0x41F00000
    mov dword [pg_backing_hi + 12], 0x42200000
    call pg_unmap_hi
    movaps xmm0, [val_xmm_ones_f32]  ; {1,1,1,1}
    movaps xmm1, [val_xmm_b0]        ; {1,2,3,4}
    movaps xmm2, [val_xmm_b0]
    movaps xmm3, [val_xmm_b0]
    movaps xmm4, [val_xmm_b0]
    movaps xmm5, [val_xmm_b0]
    movaps xmm6, [val_xmm_b0]
    movaps xmm7, [val_xmm_ones_f32]
    mov dword [pf_mode], 1
    mov dword [pf_count], 0
    mov dword [cur_test_name], str_g7_addps_pf
    ; Saturate all 8 XMM registers in one straight-line TB before faulting!
    addps xmm1, xmm0                 ; {2,3,4,5}
    addps xmm2, xmm1                 ; {3,5,7,9}
    addps xmm3, xmm2                 ; {4,7,10,13}
    addps xmm4, xmm3                 ; {5,9,13,17}
    addps xmm5, xmm4                 ; {6,11,16,21}
    addps xmm6, xmm5                 ; {7,13,19,25}
    addps xmm7, xmm0                 ; {2,2,2,2} (0x40000000 x4)
.g7_addps_site:
    addps xmm7, [PG_HI_VA]           ; #PF -> snapshot must see xmm6[0]=7.0f & xmm7[0]=2.0f -> restart -> {12,22,32,42}!
    movaps [g3_out_128], xmm7
    mov dword [pf_mode], 0
    inc dword [total_tests]
    inc dword [g7_count]
    cmp dword [pf_count], 1
    jne .g7_4_fail
    cmp dword [pf_eip], .g7_addps_site
    jne .g7_4_fail
    ; Snapshot check: xmm6[0] (offset 160 + 6*16 = 256) == 7.0f (0x40E00000)
    cmp dword [pf_snapshot + 256], 0x40E00000
    jne .g7_4_fail
    ; Snapshot check: xmm7[0] (offset 160 + 7*16 = 272) == 2.0f (0x40000000, NOT clobbered!)
    cmp dword [pf_snapshot + 272], 0x40000000
    jne .g7_4_fail
    ; Post-restart check: xmm7 == {12.0f, 22.0f, 32.0f, 42.0f}
    cmp dword [g3_out_128 + 0],  0x41400000
    jne .g7_4_fail
    cmp dword [g3_out_128 + 12], 0x42280000
    je .g7_5
.g7_4_fail:
    mov eax, [g3_out_128 + 0]
    mov ebx, 0x41400000
    call record_fail_state

.g7_5:
    ; --- 7.5: Cross-page MOVUPS xmm3, [PG_CROSS_VA] (0x00400FF8 -> 0x00401007) ---
    mov dword [pg_backing_lo + 0xFF8], 0x11223344
    mov dword [pg_backing_lo + 0xFFC], 0x55667788
    mov dword [pg_backing_hi + 0x000], 0x99AABBCC
    mov dword [pg_backing_hi + 0x004], 0xDDEEFF00
    call pg_unmap_hi
    movaps xmm3, [val_xmm_b1]        ; sentinel {9,10,11,12} -> dword[0]=0x41100000
    mov dword [pf_mode], 1
    mov dword [pf_count], 0
    mov dword [cur_test_name], str_g7_movups_cross
.g7_movups_site:
    movups xmm3, [PG_CROSS_VA]       ; #PF CR2=0x00401000 -> xmm3 MUST NOT be half-written!
    movaps [g3_out_128], xmm3
    mov dword [pf_mode], 0
    inc dword [total_tests]
    inc dword [g7_count]
    cmp dword [pf_count], 1
    jne .g7_5_fail
    cmp dword [pf_cr2], PG_HI_VA
    jne .g7_5_fail
    ; Snapshot check: xmm3[0] (offset 160 + 3*16 = 208) MUST still be 0x41100000!
    cmp dword [pf_snapshot + 208], 0x41100000
    jne .g7_5_fail
    ; Post-restart check: all 4 dwords across page boundary match!
    cmp dword [g3_out_128 + 0],  0x11223344
    jne .g7_5_fail
    cmp dword [g3_out_128 + 4],  0x55667788
    jne .g7_5_fail
    cmp dword [g3_out_128 + 8],  0x99AABBCC
    jne .g7_5_fail
    cmp dword [g3_out_128 + 12], 0xDDEEFF00
    je .g7_6
.g7_5_fail:
    mov eax, [g3_out_128 + 0]
    mov ebx, 0x11223344
    call record_fail_state

.g7_6:
    ; --- 7.6: MMX PUNPCKLBW mm0, [PG_HI_VA] #PF -> restart ---
    mov dword [pg_backing_hi + 0], 0xA4A3A2A1
    call pg_unmap_hi
    movq mm0, [val_mmx_p1]           ; low dword = 0x04030201
    mov dword [pf_mode], 1
    mov dword [pf_count], 0
    mov dword [cur_test_name], str_g7_mmx_pf
.g7_mmx_site:
    punpcklbw mm0, [PG_HI_VA]
    movq [g3_out_64], mm0
    emms
    mov dword [pf_mode], 0
    inc dword [total_tests]
    inc dword [g7_count]
    cmp dword [pf_count], 1
    jne .g7_6_fail
    ; Snapshot: mm0 low32 (offset 32) MUST still be 0x04030201 before restart
    cmp dword [pf_snapshot + 32], 0x04030201
    jne .g7_6_fail
    ; Post-restart: interleave 01,A1,02,A2 -> 0xA202A101, 0xA404A303
    cmp dword [g3_out_64 + 0], 0xA202A101
    jne .g7_6_fail
    cmp dword [g3_out_64 + 4], 0xA404A303
    je .g7_7
.g7_6_fail:
    mov eax, [g3_out_64 + 0]
    mov ebx, 0xA202A101
    call record_fail_state

.g7_7:
    ; --- 7.7: Cross-page FXSAVE [PG_FXCR_VA] (0x00400F00..0x004010FF) #PF -> restart ---
    call pg_unmap_hi
    call load_sentinel_state
    mov dword [pf_mode], 1
    mov dword [pf_count], 0
    mov dword [cur_test_name], str_g7_fxsave_cross
.g7_fx_site:
    fxsave [PG_FXCR_VA]              ; faults at 0x00401000 (err=2), restarts cleanly!
    mov dword [pf_mode], 0
    inc dword [total_tests]
    inc dword [g7_count]
    cmp dword [pf_count], 1
    jne .g7_7_fail
    ; Cross-page FXSAVE may probe either first byte (0x00401000 on TCG) or
    ; end of the 512B area (0x004010FF on Intel/AMD microcode) on the guard page.
    mov eax, [pf_cr2]
    and eax, 0xFFFFF000
    cmp eax, PG_HI_VA
    jne .g7_7_fail
    cmp dword [pf_err], 0x02
    jne .g7_7_fail
    mov esi, fx_before
    mov edi, PG_FXCR_VA
    call verify_fxsave_match
    jmp .g7_8
.g7_7_fail:
    mov eax, [pf_cr2]
    mov ebx, PG_HI_VA
    call record_fail_state

.g7_8:
    ; --- 7.8..7.10: Exception priority under paging (#NM > #PF, #NM > #GP, #UD > #PF) ---
    call pg_unmap_hi
    RESET_CTRL_REGS
    mov eax, cr0
    or  eax, CR0_TS
    mov cr0, eax
    PROBE_INSN str_g7_prio_nm_pf, 7, 0, {fld qword [PG_HI_VA]}
    inc dword [g7_count]

    PROBE_INSN str_g7_prio_nm_gp, 7, 0, {movaps xmm0, [unaligned_mem]}
    inc dword [g7_count]

    RESET_CTRL_REGS
    mov eax, cr0
    or  eax, CR0_EM
    mov cr0, eax
    PROBE_INSN str_g7_prio_ud_pf, 6, 0, {addps xmm0, [PG_HI_VA]}
    inc dword [g7_count]

    ; Disable paging cleanly
    RESET_CTRL_REGS
    mov eax, cr0
    and eax, ~CR0_PG
    mov cr0, eax
    ret

; =============================================================================
; Group 8: Real Asynchronous 8254 PIT IRQ0 Preemptive Windows XP Lazy-FPU Stress
; =============================================================================
run_group8_pit_preemptive_sched:
    RESET_CTRL_REGS
    mov dword [sched_irq_ticks], 0
    mov dword [sched_nm_switches], 0
    mov dword [sched_iters_a], 0
    mov dword [sched_iters_b], 0
    mov dword [sched_errors], 0
    mov dword [sched_cur_tid], 0
    mov dword [sched_fpu_owner], 0

    ; Initialize saved FXSAVE buffers for Thread A and Thread B with distinct sentinels
    fninit
    ldmxcsr [mxcsr_default]
    movaps xmm4, [sched_a_xmm4]
    movaps xmm5, [sched_a_xmm5]
    movaps xmm6, [sched_a_xmm6]
    movaps xmm7, [sched_a_xmm7]
    fxsave [sched_fx_a]

    fninit
    ldmxcsr [mxcsr_default]
    fld dword [val_f32_1]            ; ST3 = 1.0
    fld dword [val_f32_2]            ; ST2 = 2.0
    fld dword [val_f32_3]            ; ST1 = 3.0
    fld dword [val_f32_4]            ; ST0 = 4.0 (TOP=4, FTW=0xF0)
    movaps xmm0, [sched_b_xmm0]
    movaps xmm1, [sched_b_xmm1]
    movaps xmm2, [sched_b_xmm2]
    movaps xmm3, [sched_b_xmm3]
    movaps xmm4, [sched_b_xmm4]
    movaps xmm5, [sched_b_xmm5]
    movaps xmm6, [sched_b_xmm6]
    movaps xmm7, [sched_b_xmm7]
    fxsave [sched_fx_b]

    ; Load Thread A as initial FPU owner
    fxrstor [sched_fx_a]

    ; Build initial interrupt return frame on Thread B's stack (popad + iretd)
    mov edi, sched_stack_b_top
    sub edi, 44                      ; 8*4 (pushad) + 3*4 (EIP, CS, EFLAGS)
    mov dword [edi + 0],  0          ; EDI
    mov dword [edi + 4],  0          ; ESI
    mov dword [edi + 8],  0          ; EBP
    mov dword [edi + 12], 0          ; dummy ESP
    mov dword [edi + 16], 0          ; EBX
    mov dword [edi + 20], 0          ; EDX
    mov dword [edi + 24], 0          ; ECX
    mov dword [edi + 28], 0          ; EAX
    mov dword [edi + 32], sched_thread_b_entry ; EIP
    movzx eax, word [boot_cs]
    mov dword [edi + 36], eax        ; CS
    mov dword [edi + 40], 0x00000202 ; EFLAGS (IF=1)
    mov [sched_esp + 4], edi

    ; Remap 8259A PIC to vectors 0x20..0x2F, mask all except IRQ0
    mov al, 0x11
    out 0x20, al
    out 0xA0, al
    mov al, 0x20
    out 0x21, al
    mov al, 0x28
    out 0xA1, al
    mov al, 0x04
    out 0x21, al
    mov al, 0x02
    out 0xA1, al
    mov al, 0x01
    out 0x21, al
    out 0xA1, al
    mov al, 0xFE                     ; unmask IRQ0 only
    out 0x21, al
    mov al, 0xFF                     ; mask all slave IRQs
    out 0xA1, al

    ; Program 8254 PIT Channel 0: mode 2 rate generator, divisor 1193 (~1 kHz)
    mov al, 0x34
    out 0x43, al
    mov al, 0xA9                     ; 1193 & 0xFF
    out 0x40, al
    mov al, 0x04                     ; 1193 >> 8
    out 0x40, al

    ; Save main ESP and enter Thread A with preemption + lazy KiTrap07 active!
    mov [sched_main_esp], esp
    mov dword [nm_mode], 2
    mov esp, sched_stack_a_top
    sti

    ; ---------------- Thread A: Bink MMX -> EMMS -> x87 -> CVT*PI* -> EMMS ----------------
sched_thread_a_loop:
    ; Phase 1: Bink-style MMX (sets FTW=0xFF, exercises MMX regs)
    movq mm0, [val_mmx_a0]
    movq mm1, [val_mmx_a1]
    movq mm2, [val_mmx_p1]
    pmulhw mm0, mm1
    paddw mm0, mm2
    packuswb mm0, mm1
    ; Phase 2: EMMS -> immediate x87 FLD/FMUL/FADD/FSTP (exact JOTR T35 hazard!)
    emms
    fld dword [val_f32_1023]
    fmul dword [val_f32_2]
    fadd dword [val_f32_1]           ; 2047.0f = 0x44FFE000
    fstp dword [sched_a_tmp]
    fnstsw ax
    cmp dword [sched_a_tmp], 0x44FFE000
    je .sa_ok1
    inc dword [sched_errors]
.sa_ok1:
    test ax, 0x0041                  ; IE | SF MUST be 0!
    jz .sa_ok2
    inc dword [sched_errors]
.sa_ok2:
    ; Phase 3: Legacy MMX/SSE bridge ops + EMMS
    movq mm0, [g3_a_mm0]             ; {10, -20}
    cvtpi2ps xmm0, mm0               ; {10.0f, -20.0f}
    cvtps2pi mm1, xmm0               ; {10, -20}
    movq [sched_a_tmp64], mm1
    emms
    cmp dword [sched_a_tmp64 + 0], 10
    je .sa_ok3
    inc dword [sched_errors]
.sa_ok3:
    cmp dword [sched_a_tmp64 + 4], -20
    je .sa_ok4
    inc dword [sched_errors]
.sa_ok4:
    ; Phase 4: Verify Thread A's XMM4..XMM7 sentinels were NEVER clobbered by Thread B!
    movaps [sched_a_chk], xmm4
    cmp dword [sched_a_chk + 0], 0xAAAAAAAA
    je .sa_ok5
    inc dword [sched_errors]
.sa_ok5:
    movaps [sched_a_chk], xmm7
    cmp dword [sched_a_chk + 12], 0x77777777
    je .sa_ok6
    inc dword [sched_errors]
.sa_ok6:
    inc dword [sched_iters_a]
    ; Stop once we've achieved >= 48 real lazy #NM context switches (and Thread B ran)
    cmp dword [sched_nm_switches], 48
    jb .sa_check_watchdog
    cmp dword [sched_iters_b], 1
    jae .sa_finish
.sa_check_watchdog:
    cmp dword [sched_irq_ticks], 400
    jae .sa_finish
    cmp dword [sched_iters_a], 40000000
    jb sched_thread_a_loop

.sa_finish:
    cli
    mov al, 0xFF                     ; mask all PIC IRQs
    out 0x21, al
    out 0xA1, al
    mov dword [nm_mode], 0
    clts
    mov esp, [sched_main_esp]

    ; Verify Group 8 outcomes
    inc dword [total_tests]
    inc dword [g8_count]
    mov dword [cur_test_name], str_g8_errors
    cmp dword [sched_errors], 0
    je .g8_chk_sw
    mov eax, [sched_errors]
    xor ebx, ebx
    call record_fail_state
.g8_chk_sw:
    inc dword [total_tests]
    inc dword [g8_count]
    mov dword [cur_test_name], str_g8_switches
    cmp dword [sched_nm_switches], 20
    jae .g8_chk_both
    mov eax, [sched_nm_switches]
    mov ebx, 20
    call record_fail_state
.g8_chk_both:
    inc dword [total_tests]
    inc dword [g8_count]
    mov dword [cur_test_name], str_g8_both_ran
    cmp dword [sched_iters_a], 1
    jb .g8_both_fail
    cmp dword [sched_iters_b], 1
    jae .g8_done
.g8_both_fail:
    mov eax, [sched_iters_b]
    mov ebx, 1
    call record_fail_state
.g8_done:
    ret

    ; ---------------- Thread B: 4-deep live x87 stack + 8-reg SSE2 sentinels ----------------
sched_thread_b_entry:
sched_thread_b_loop:
    ; Verify live x87 stack (ST0=4.0, TOP=4) survives preemption & Thread A's MMX/EMMS!
    fld st0                          ; ST0=4.0, ST1=4.0
    fadd st0, st2                    ; 4.0 + 3.0 = 7.0f (0x40E00000)
    fstp dword [sched_b_tmp]
    cmp dword [sched_b_tmp], 0x40E00000
    je .sb_ok1
    inc dword [sched_errors]
.sb_ok1:
    ; Verify SSE2 arithmetic on XMM0..XMM7 sentinels stays bit-exact!
    movaps xmm0, [sched_b_xmm0]
    addps xmm0, xmm1                 ; {1+5, 2+6, 3+7, 4+8} = {6,8,10,12}
    movaps [sched_b_chk], xmm0
    cmp dword [sched_b_chk + 0], 0x40C00000 ; 6.0f
    je .sb_ok2
    inc dword [sched_errors]
.sb_ok2:
    movaps [sched_b_chk], xmm4
    cmp dword [sched_b_chk + 0], 0xBBBBBBBB
    je .sb_ok3
    inc dword [sched_errors]
.sb_ok3:
    movaps [sched_b_chk], xmm7
    cmp dword [sched_b_chk + 12], 0x88888888
    je .sb_ok4
    inc dword [sched_errors]
.sb_ok4:
    inc dword [sched_iters_b]
    jmp sched_thread_b_loop

; =============================================================================
; Sentinel State Load & Comparison Helpers
; =============================================================================
load_sentinel_state:
    fninit
    ldmxcsr [mxcsr_default]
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
    mov ax, [esi + 0]
    cmp ax, [edi + 0]
    jne .fx_mismatch
    mov ax, [esi + 2]
    cmp ax, [edi + 2]
    jne .fx_mismatch
    mov al, [esi + 4]
    cmp al, [edi + 4]
    jne .fx_mismatch
    mov eax, [esi + 24]
    cmp eax, [edi + 24]
    jne .fx_mismatch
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
; Exception & Hardware Interrupt Handlers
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
    mov eax, [recover_eip]
    test eax, eax
    jz .ud_unexp
    mov eax, [esp + 4]
    mov [last_eip], eax
    mov dword [last_vec], 6
    mov dword [last_err], 0
    mov eax, [recover_eip]
    mov [esp + 4], eax
    pop eax
    iretd
.ud_unexp:
    pop eax
    jmp isr_unexpected

; Vector 7 (#NM) — NO error code
isr_nm:
    cmp dword [nm_mode], 2
    je .nm_preempt_switch
    push eax
    cmp dword [nm_mode], 1
    je .nm_lazy_switch
    mov eax, [esp + 4]
    mov [last_eip], eax
    mov dword [last_vec], 7
    mov dword [last_err], 0
    mov eax, [recover_eip]
    mov [esp + 4], eax
    pop eax
    iretd
.nm_lazy_switch:
    inc dword [nm_count]
    mov eax, [esp + 4]
    mov [nm_last_eip], eax
    clts
    fxsave [ctx_thread_b]
    fxrstor [ctx_thread_a]
    pop eax
    iretd
.nm_preempt_switch:
    pushad
    clts
    mov eax, [sched_fpu_owner]
    shl eax, 9                       ; * 512
    fxsave [sched_fx_a + eax]
    mov eax, [sched_cur_tid]
    mov [sched_fpu_owner], eax
    shl eax, 9
    fxrstor [sched_fx_a + eax]
    inc dword [sched_nm_switches]
    popad
    iretd

; Vector 13 (#GP) — CPU pushes 4-byte error code
isr_gp:
    push eax
    mov eax, [recover_eip]
    test eax, eax
    jz .gp_unexp
    mov eax, [esp + 8]
    mov [last_eip], eax
    mov eax, [esp + 4]
    mov [last_err], eax
    mov dword [last_vec], 13
    mov eax, [recover_eip]
    mov [esp + 8], eax
    pop eax
    add esp, 4
    iretd
.gp_unexp:
    pop eax
    jmp isr_unexpected

; Vector 14 (#PF) — CPU pushes 4-byte error code, CR2 = faulting linear addr
isr_pf:
    push eax
    cmp dword [pf_mode], 1
    je .pf_map_and_restart
    mov eax, [esp + 8]
    mov [last_eip], eax
    mov eax, [esp + 4]
    mov [last_err], eax
    mov dword [last_vec], 14
    mov eax, [recover_eip]
    mov [esp + 8], eax
    pop eax
    add esp, 4
    iretd
.pf_map_and_restart:
    inc dword [pf_count]
    mov eax, [esp + 8]
    mov [pf_eip], eax
    mov eax, [esp + 4]
    mov [pf_err], eax
    mov eax, cr2
    mov [pf_cr2], eax
    ; Capture full architectural FPU/MMX/SSE state AT the exact fault point!
    fxsave [pf_snapshot]
    ; Map PG_HI_VA (P|RW = 3), invalidate TLB, and restart faulting instruction!
    mov eax, pg_backing_hi
    or  eax, 3
    mov [pg_tbl1 + 4], eax
    invlpg [PG_HI_VA]
    pop eax
    add esp, 4
    iretd

; Vector 16 (#MF) — NO error code
isr_mf:
    push eax
    mov eax, [esp + 4]
    mov [last_eip], eax
    mov dword [last_vec], 16
    mov dword [last_err], 0
    mov eax, [recover_eip]
    mov [esp + 4], eax
    pop eax
    iretd

; Vector 19 (#XM) — NO error code
isr_xm:
    push eax
    mov eax, [esp + 4]
    mov [last_eip], eax
    mov dword [last_vec], 19
    mov dword [last_err], 0
    mov eax, [recover_eip]
    mov [esp + 4], eax
    pop eax
    iretd

; Vector 32 (0x20, PIT IRQ0) — Preemptive Windows XP KiSwapContext Lazy-FPU Switch
isr_irq0:
    pushad
    mov al, 0x20
    out 0x20, al                     ; EOI to master 8259A PIC
    inc dword [sched_irq_ticks]
    mov eax, [sched_cur_tid]
    mov [sched_esp + eax * 4], esp
    xor eax, 1
    mov [sched_cur_tid], eax
    ; Windows XP KiSwapContext: set CR0.TS=1 if new thread != fpu_owner, else clear TS
    cmp eax, [sched_fpu_owner]
    je .irq0_same_owner
    mov edx, cr0
    or  edx, CR0_TS
    mov cr0, edx
    jmp .irq0_switch
.irq0_same_owner:
    clts
.irq0_switch:
    mov esp, [sched_esp + eax * 4]
    popad
    iretd

; =============================================================================
; Diagnostic Printing Helpers (isa-debugcon 0x402)
; =============================================================================
record_fail_vec:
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
align 16
unaligned_pad:
    dd 0
unaligned_mem:
    dd 0x00000000, 0x40100000
    dd 0x00000000, 0xC0140000
    dd 0

align 16
val_xmm_b0:        dd 0x3F800000, 0x40000000, 0x40400000, 0x40800000
val_xmm_b1:        dd 0x41100000, 0x41200000, 0x41300000, 0x41400000
val_xmm_ones_f32:  dd 0x3F800000, 0x3F800000, 0x3F800000, 0x3F800000
val_xmm_neg1_f32:  dd 0xBF800000, 0xBF800000, 0xBF800000, 0xBF800000
val_xmm_zeros:     dd 0, 0, 0, 0
val_xmm_twos_f64:  dd 0x00000000, 0x40000000, 0x00000000, 0x40000000
val_xmm_snan_f64:  dd 0x00000001, 0x7FF00000, 0x00000000, 0x3FF00000
g3_a_xmm0:         dd 0x40400000, 0xC0800000, 0x40A00000, 0x40C00000 ; 3,-4,5,6
g3_a_xmm1:         dd 0x00000000, 0x401C0000, 0x00000000, 0xC0200000 ; 7.0,-8.0
sched_a_xmm4:      dd 0xAAAAAAAA, 0x11111111, 0x22222222, 0x33333333
sched_a_xmm5:      dd 0x44444444, 0x55555555, 0x66666666, 0x77777777
sched_a_xmm6:      dd 0x12345678, 0x9ABCDEF0, 0x0F1E2D3C, 0x4B5A6978
sched_a_xmm7:      dd 0xDEADBEEF, 0xCAFEBABE, 0xFEEDFACE, 0x77777777
sched_b_xmm0:      dd 0x3F800000, 0x40000000, 0x40400000, 0x40800000 ; 1,2,3,4
sched_b_xmm1:      dd 0x40A00000, 0x40C00000, 0x40E00000, 0x41000000 ; 5,6,7,8
sched_b_xmm2:      dd 0x41100000, 0x41200000, 0x41300000, 0x41400000
sched_b_xmm3:      dd 0x41500000, 0x41600000, 0x41700000, 0x41800000
sched_b_xmm4:      dd 0xBBBBBBBB, 0xCCCCCCCC, 0xDDDDDDDD, 0xEEEEEEEE
sched_b_xmm5:      dd 0x13579BDF, 0x2468ACE0, 0xFEDCBA98, 0x76543210
sched_b_xmm6:      dd 0xA5A5A5A5, 0x5A5A5A5A, 0x3C3C3C3C, 0xC3C3C3C3
sched_b_xmm7:      dd 0x01020304, 0x05060708, 0x090A0B0C, 0x88888888

g3_a_mm0:          dd 10, -20
val_mmx_a0:        dd 0x12345678, 0x9ABCDEF0
val_mmx_a1:        dd 0x0F0F0F0F, 0x33333333
val_mmx_p1:        dd 0x04030201, 0x08070605

val_f64_1:         dd 0x00000000, 0x3FF00000 ; 1.0
val_f64_5:         dd 0x00000000, 0x40140000 ; 5.0
val_f64_20:        dd 0x00000000, 0x40340000 ; 20.0
val_f32_0:         dd 0x00000000             ; 0.0f
val_f32_1:         dd 0x3F800000             ; 1.0f
val_f32_2:         dd 0x40000000             ; 2.0f
val_f32_3:         dd 0x40400000             ; 3.0f
val_f32_4:         dd 0x40800000             ; 4.0f
val_f32_1023:      dd 0x447FC000             ; 1023.0f
val_i32_42:        dd 42

cw_default:        dw 0x037F
cw_trunc:          dw 0x0F7F
cw_unmask_zm:      dw 0x037B                 ; ZM (bit 2) unmasked
mxcsr_default:     dd 0x00001F80
mxcsr_rd:          dd 0x00003F80
mxcsr_b:           dd 0x00005F80
mxcsr_unmask_im:   dd 0x00001F00             ; IM (bit 7) unmasked
mxcsr_unmask_zm:   dd 0x00001D80             ; ZM (bit 9) unmasked
mxcsr_bad_rsvd:    dd 0x00011F80             ; reserved bit 16 set -> #GP(0)

idt_desc:
    dw 48 * 8 - 1
    dd idt_table

msg_start:       db "CR0_TEST_START", 10, 0
msg_g1:          db "PASS g1_ts_nm_and_neg_probes=", 0
msg_g2:          db "PASS g2_jotr_lazy_emms_and_clts_tb=", 0
msg_g3:          db "PASS g3_lazy_mmx_sse_hx87_ctrl=", 0
msg_g4:          db "PASS g4_em_ud_nm_fwait_matrix=", 0
msg_g5:          db "PASS g5_osfxsr_and_osxmmexcpt=", 0
msg_g6:          db "PASS g6_mf_enc_align_mxcsr=", 0
msg_g7:          db "PASS g7_paging_atomicity_and_prio=", 0
msg_g8:          db "PASS g8_pit_preemptive_lazy_sched=", 0
msg_g8_sw:       db " nm_switches=", 0
msg_g8_ticks:    db " irq0_ticks=", 0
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

; Group 1 labels
str_g1_emms:         db "g1_ts_emms", 0
str_g1_movq2dq:      db "g1_ts_movq2dq", 0
str_g1_movdq2q:      db "g1_ts_movdq2q", 0
str_g1_cvtpi2ps_r:   db "g1_ts_cvtpi2ps_r", 0
str_g1_cvtpi2ps_m:   db "g1_ts_cvtpi2ps_m", 0
str_g1_cvtpi2pd_r:   db "g1_ts_cvtpi2pd_r", 0
str_g1_cvtpi2pd_m:   db "g1_ts_cvtpi2pd_m", 0
str_g1_cvtps2pi_r:   db "g1_ts_cvtps2pi_r", 0
str_g1_cvtps2pi_m:   db "g1_ts_cvtps2pi_m", 0
str_g1_cvtpd2pi_r:   db "g1_ts_cvtpd2pi_r", 0
str_g1_cvtpd2pi_m:   db "g1_ts_cvtpd2pi_m", 0
str_g1_cvttps2pi_r:  db "g1_ts_cvttps2pi_r", 0
str_g1_cvttps2pi_m:  db "g1_ts_cvttps2pi_m", 0
str_g1_cvttpd2pi_r:  db "g1_ts_cvttpd2pi_r", 0
str_g1_cvttpd2pi_m:  db "g1_ts_cvttpd2pi_m", 0
str_g1_paddb:        db "g1_ts_paddb", 0
str_g1_addps:        db "g1_ts_addps", 0
str_g1_fld:          db "g1_ts_fld", 0
str_g1_fxsave:       db "g1_ts_fxsave", 0
str_g1_fxrstor:      db "g1_ts_fxrstor", 0
str_g1_fwait:        db "g1_ts_fwait", 0
str_g1_fninit:       db "g1_ts_fninit", 0
str_g1_fnclex:       db "g1_ts_fnclex", 0
str_g1_fnstsw_ax:    db "g1_ts_fnstsw_ax", 0
str_g1_fnstsw_m:     db "g1_ts_fnstsw_m", 0
str_g1_fnstcw:       db "g1_ts_fnstcw", 0
str_g1_fldcw:        db "g1_ts_fldcw", 0
str_g1_fnstenv:      db "g1_ts_fnstenv", 0
str_g1_fldenv:       db "g1_ts_fldenv", 0
str_g1_fnsave:       db "g1_ts_fnsave", 0
str_g1_frstor:       db "g1_ts_frstor", 0
str_g1_fnop:         db "g1_ts_fnop", 0
str_g1_fincstp:      db "g1_ts_fincstp", 0
str_g1_fdecstp:      db "g1_ts_fdecstp", 0
str_g1_ffree:        db "g1_ts_ffree", 0
str_g1_fxch:         db "g1_ts_fxch", 0
str_g1_fcmovb:       db "g1_ts_fcmovb", 0
str_g1_fcomi:        db "g1_ts_fcomi", 0
str_g1_fild:         db "g1_ts_fild", 0
str_g1_fistp:        db "g1_ts_fistp", 0
str_g1_fsin:         db "g1_ts_fsin", 0
str_g1_fsqrt:        db "g1_ts_fsqrt", 0
str_g1_fadd_m64:     db "g1_ts_fadd_m64", 0
str_g1_fmul_m32:     db "g1_ts_fmul_m32", 0
str_g1_fdivp:        db "g1_ts_fdivp", 0
str_g1_ldmxcsr:      db "g1_ts_ldmxcsr", 0
str_g1_stmxcsr:      db "g1_ts_stmxcsr", 0
str_g1_movaps:       db "g1_ts_movaps", 0
str_g1_movups:       db "g1_ts_movups", 0
str_g1_movdqa:       db "g1_ts_movdqa", 0
str_g1_movdqu:       db "g1_ts_movdqu", 0
str_g1_movntq:       db "g1_ts_movntq", 0
str_g1_movntps:      db "g1_ts_movntps", 0
str_g1_movntpd:      db "g1_ts_movntpd", 0
str_g1_movntdq:      db "g1_ts_movntdq", 0
str_g1_maskmovq:     db "g1_ts_maskmovq", 0
str_g1_maskmovdqu:   db "g1_ts_maskmovdqu", 0
str_g1_pmovmskb_mm:  db "g1_ts_pmovmskb_mm", 0
str_g1_pmovmskb_xmm: db "g1_ts_pmovmskb_xmm", 0
str_g1_pextrw_mm:    db "g1_ts_pextrw_mm", 0
str_g1_pinsrw_mm:    db "g1_ts_pinsrw_mm", 0
str_g1_pshufw:       db "g1_ts_pshufw", 0
str_g1_pshufd:       db "g1_ts_pshufd", 0
str_g1_punpcklbw_m:  db "g1_ts_punpcklbw_m", 0
str_g1_paddq_mm:     db "g1_ts_paddq_mm", 0
str_g1_paddq_xmm:    db "g1_ts_paddq_xmm", 0
str_g1_cvtsi2ss:     db "g1_ts_cvtsi2ss", 0
str_g1_cvtsi2sd:     db "g1_ts_cvtsi2sd", 0
str_g1_cvtss2si:     db "g1_ts_cvtss2si", 0
str_g1_cvtsd2si:     db "g1_ts_cvtsd2si", 0
str_g1_comiss:       db "g1_ts_comiss", 0
str_g1_ucomisd:      db "g1_ts_ucomisd", 0
str_g1_addpd:        db "g1_ts_addpd", 0
str_g1_mulsd:        db "g1_ts_mulsd", 0
str_g1_sqrtpd:       db "g1_ts_sqrtpd", 0
str_g1_shufps:       db "g1_ts_shufps", 0
str_g1_packuswb_mm:  db "g1_ts_packuswb_mm", 0
str_g1_ok_movnti:    db "g1_ts_ok_movnti", 0
str_g1_ok_sfence:    db "g1_ts_ok_sfence", 0
str_g1_ok_lfence:    db "g1_ts_ok_lfence", 0
str_g1_ok_mfence:    db "g1_ts_ok_mfence", 0
str_g1_ok_clflush:   db "g1_ts_ok_clflush", 0
str_g1_ok_prefetch:  db "g1_ts_ok_prefetch", 0
str_g1_ok_pause:     db "g1_ts_ok_pause", 0

; Group 2 labels
str_g2_jotr_emms:    db "g2_jotr_a_ftw", 0
str_g2_jotr_nm_cnt:  db "g2_jotr_nm_count", 0
str_g2_jotr_nm_eip:  db "g2_jotr_nm_eip", 0
str_g2_jotr_out_x:   db "g2_jotr_out_x", 0
str_g2_jotr_sw:      db "g2_jotr_sw", 0
str_g2_jotr_ftw:     db "g2_jotr_ftw", 0
str_g2_jotr_b_saved: db "g2_jotr_thread_b_intact", 0
str_g2_clts_tb:      db "g2_clts_tb_flush", 0
str_g2_setts_tb:     db "g2_setts_tb_break", 0

; Group 3 labels
str_g3_movq2dq:   db "g3_lazy_movq2dq", 0
str_g3_movdq2q:   db "g3_lazy_movdq2q", 0
str_g3_cvtpi2ps:  db "g3_lazy_cvtpi2ps", 0
str_g3_cvtpi2pd:  db "g3_lazy_cvtpi2pd", 0
str_g3_cvtps2pi:  db "g3_lazy_cvtps2pi", 0
str_g3_cvtpd2pi:  db "g3_lazy_cvtpd2pi", 0
str_g3_cvttps2pi: db "g3_lazy_cvttps2pi", 0
str_g3_cvttpd2pi: db "g3_lazy_cvttpd2pi", 0
str_g3_fadd_m64:  db "g3_lazy_fadd_m64", 0
str_g3_fmul_m32:  db "g3_lazy_fmul_m32", 0
str_g3_fsub_st1:  db "g3_lazy_fsub_st1", 0
str_g3_fdivp:     db "g3_lazy_fdivp", 0
str_g3_addps:     db "g3_lazy_addps", 0
str_g3_mulpd:     db "g3_lazy_mulpd", 0
str_g3_subss:     db "g3_lazy_subss", 0
str_g3_addsd:     db "g3_lazy_addsd", 0
str_g3_fnstsw:    db "g3_lazy_fnstsw", 0
str_g3_fnstcw:    db "g3_lazy_fnstcw", 0
str_g3_fldcw:     db "g3_lazy_fldcw", 0
str_g3_fninit:    db "g3_lazy_fninit", 0
str_g3_stmxcsr:   db "g3_lazy_stmxcsr", 0
str_g3_ldmxcsr:   db "g3_lazy_ldmxcsr", 0
str_g3_fwait:     db "g3_lazy_fwait", 0
str_g3_fxsave:    db "g3_lazy_fxsave", 0
str_g3_fxrstor:   db "g3_lazy_fxrstor", 0

; Group 4 labels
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
str_g4_pshufw:       db "g4_em_pshufw", 0
str_g4_pshufw_ts:    db "g4_em_ts_pshufw", 0
str_g4_movntq:       db "g4_em_movntq", 0
str_g4_movntq_ts:    db "g4_em_ts_movntq", 0
str_g4_maskmovq:     db "g4_em_maskmovq", 0
str_g4_maskmovq_ts:  db "g4_em_ts_maskmovq", 0
str_g4_addpd:        db "g4_em_addpd", 0
str_g4_addpd_ts:     db "g4_em_ts_addpd", 0
str_g4_ldmxcsr:      db "g4_em_ldmxcsr", 0
str_g4_ldmxcsr_ts:   db "g4_em_ts_ldmxcsr", 0
str_g4_stmxcsr:      db "g4_em_stmxcsr", 0
str_g4_stmxcsr_ts:   db "g4_em_ts_stmxcsr", 0
str_g4_movntps:      db "g4_em_movntps", 0
str_g4_movntps_ts:   db "g4_em_ts_movntps", 0
str_g4_movntdq:      db "g4_em_movntdq", 0
str_g4_movntdq_ts:   db "g4_em_ts_movntdq", 0
str_g4_maskmovdqu:   db "g4_em_maskmovdqu", 0
str_g4_maskmovdqu_ts:db "g4_em_ts_maskmovdqu", 0
str_g4_fld_nm:       db "g4_em_fld_nm", 0
str_g4_fld_ts_nm:    db "g4_em_ts_fld_nm", 0
str_g4_fninit_nm:    db "g4_em_fninit_nm", 0
str_g4_fninit_ts_nm: db "g4_em_ts_fninit_nm", 0
str_g4_fxsave_nm:    db "g4_em_fxsave_nm", 0
str_g4_fxsave_ts_nm: db "g4_em_ts_fxsave_nm", 0
str_g4_fxrstor_nm:   db "g4_em_fxrstor_nm", 0
str_g4_fxrstor_ts_nm:db "g4_em_ts_fxrstor_nm", 0
str_g4_fwait_mp1_ts1:    db "g4_fwait_mp1_ts1_nm", 0
str_g4_fwait_mp0_ts1:    db "g4_fwait_mp0_ts1_ok", 0
str_g4_fwait_mp1_ts0:    db "g4_fwait_mp1_ts0_ok", 0
str_g4_fwait_em1_mp0:    db "g4_fwait_em1_mp0_ok", 0
str_g4_fwait_em1_mp1_ts1:db "g4_fwait_em1_mp1_ts1_nm", 0
str_g4_ok_movnti:    db "g4_em_ok_movnti", 0
str_g4_ok_sfence:    db "g4_em_ok_sfence", 0
str_g4_ok_lfence:    db "g4_em_ok_lfence", 0
str_g4_ok_mfence:    db "g4_em_ok_mfence", 0
str_g4_ok_clflush:   db "g4_em_ok_clflush", 0
str_g4_ok_prefetch:  db "g4_em_ok_prefetch", 0

; Group 5 labels
str_g5_emms_ok:      db "g5_osfxsr0_emms_ok", 0
str_g5_paddb_ok:     db "g5_osfxsr0_paddb_ok", 0
str_g5_pshufw_ok:    db "g5_osfxsr0_pshufw_ok", 0
str_g5_pavgb_ok:     db "g5_osfxsr0_pavgb_ok", 0
str_g5_pmovmskb_ok:  db "g5_osfxsr0_pmovmskb_mm_ok", 0
str_g5_movntq_ok:    db "g5_osfxsr0_movntq_ok", 0
str_g5_maskmovq_ok:  db "g5_osfxsr0_maskmovq_ok", 0
str_g5_paddq_mm_ok:  db "g5_osfxsr0_paddq_mm_ok", 0
str_g5_fxsave_ok:    db "g5_osfxsr0_fxsave_ok", 0
str_g5_fxrstor_ok:   db "g5_osfxsr0_fxrstor_ok", 0
str_g5_movq2dq:      db "g5_osfxsr0_movq2dq", 0
str_g5_movdq2q:      db "g5_osfxsr0_movdq2q", 0
str_g5_cvtpi2ps:     db "g5_osfxsr0_cvtpi2ps", 0
str_g5_cvtpi2pd:     db "g5_osfxsr0_cvtpi2pd", 0
str_g5_cvtps2pi:     db "g5_osfxsr0_cvtps2pi", 0
str_g5_cvtpd2pi:     db "g5_osfxsr0_cvtpd2pi", 0
str_g5_cvttps2pi:    db "g5_osfxsr0_cvttps2pi", 0
str_g5_cvttpd2pi:    db "g5_osfxsr0_cvttpd2pi", 0
str_g5_addps_ud:     db "g5_osfxsr0_addps", 0
str_g5_addpd_ud:     db "g5_osfxsr0_addpd", 0
str_g5_ldmxcsr_ud:   db "g5_osfxsr0_ldmxcsr", 0
str_g5_stmxcsr_ud:   db "g5_osfxsr0_stmxcsr", 0
str_g5_movntps_ud:   db "g5_osfxsr0_movntps", 0
str_g5_movntdq_ud:   db "g5_osfxsr0_movntdq", 0
str_g5_maskmovdqu_ud:db "g5_osfxsr0_maskmovdqu", 0
str_g5_xm_divss:     db "g5_osxmmexcpt1_divss_xm", 0
str_g5_ud_divss:     db "g5_osxmmexcpt0_divss_ud", 0
str_g5_xm_sqrtps:    db "g5_osxmmexcpt1_sqrtps_xm", 0
str_g5_ud_sqrtps:    db "g5_osxmmexcpt0_sqrtps_ud", 0
str_g5_xm_addsd:     db "g5_osxmmexcpt1_addsd_xm", 0
str_g5_ud_addsd:     db "g5_osxmmexcpt0_addsd_ud", 0
str_g5_masked_ok:    db "g5_osxmmexcpt0_masked_ok", 0

; Group 6 labels
str_g6_nw_fnstsw:     db "g6_mf_nw_fnstsw_ok", 0
str_g6_nw_fnstcw:     db "g6_mf_nw_fnstcw_ok", 0
str_g6_nw_fxsave:     db "g6_mf_nw_fxsave_ok", 0
str_g6_nw_fxrstor:    db "g6_mf_nw_fxrstor_ok", 0
str_g6_w_fldcw:       db "g6_mf_w_fldcw", 0
str_g6_w_fwait:       db "g6_mf_w_fwait", 0
str_g6_w_fnop:        db "g6_mf_w_fnop", 0
str_g6_w_fld1:        db "g6_mf_w_fld1", 0
str_g6_w_fadd:        db "g6_mf_w_fadd", 0
str_g6_w_fld_mem:     db "g6_mf_w_fld_mem", 0
str_g6_w_fstp_mem:    db "g6_mf_w_fstp_mem", 0
str_g6_w_fstsw:       db "g6_mf_w_fstsw", 0
str_g6_w_fclex:       db "g6_mf_w_fclex", 0
str_g6_ud_over_mf:    db "g6_mf_ud_beats_mf", 0
str_g6_nw_fnclex:     db "g6_mf_nw_fnclex_ok", 0
str_g6_fwait_clr:     db "g6_mf_fwait_cleared_ok", 0
str_g6_hx87_fldcw_mf: db "g6_hx87_fldcw_unmask_mf", 0
str_g6_emms_66:       db "g6_emms_66_ud", 0
str_g6_emms_f2:       db "g6_emms_f2_ud", 0
str_g6_emms_f3:       db "g6_emms_f3_ud", 0
str_g6_movntq_r:      db "g6_movntq_mod3_ud", 0
str_g6_movntdq_r:     db "g6_movntdq_mod3_ud", 0
str_g6_movntps_r:     db "g6_movntps_mod3_ud", 0
str_g6_movntpd_r:     db "g6_movntpd_mod3_ud", 0
str_g6_cvtpd2pi_unal: db "g6_cvtpd2pi_unal_gp", 0
str_g6_cvttpd2pi_unal:db "g6_cvttpd2pi_unal_gp", 0
str_g6_movaps_unal:   db "g6_movaps_unal_gp", 0
str_g6_movapd_unal:   db "g6_movapd_unal_gp", 0
str_g6_movdqa_unal:   db "g6_movdqa_unal_gp", 0
str_g6_movntps_unal:  db "g6_movntps_unal_gp", 0
str_g6_movntpd_unal:  db "g6_movntpd_unal_gp", 0
str_g6_movntdq_unal:  db "g6_movntdq_unal_gp", 0
str_g6_fxsave_unal:   db "g6_fxsave_unal_gp", 0
str_g6_fxrstor_unal:  db "g6_fxrstor_unal_gp", 0
str_g6_cvtpd2pi_al:   db "g6_cvtpd2pi_al_ok", 0
str_g6_cvttpd2pi_al:  db "g6_cvttpd2pi_al_ok", 0
str_g6_cvtpi2ps_unal: db "g6_cvtpi2ps_unal_ok", 0
str_g6_cvtpi2pd_unal: db "g6_cvtpi2pd_unal_ok", 0
str_g6_cvtps2pi_unal: db "g6_cvtps2pi_unal_ok", 0
str_g6_cvttps2pi_unal:db "g6_cvttps2pi_unal_ok", 0
str_g6_movntq_unal:   db "g6_movntq_unal_ok", 0
str_g6_ldmxcsr_rsvd:  db "g6_ldmxcsr_rsvd_gp", 0
str_g6_fxrstor_rsvd:  db "g6_fxrstor_rsvd_gp", 0

; Group 7 labels
str_g7_fld_pf:        db "g7_pf_restart_hx87_fld", 0
str_g7_fstp_pf:       db "g7_pf_restart_hx87_fstp", 0
str_g7_fistp_pf:      db "g7_pf_restart_hx87_fistp", 0
str_g7_addps_pf:      db "g7_pf_restart_sse_8reg_addps", 0
str_g7_movups_cross:  db "g7_pf_restart_crosspage_movups", 0
str_g7_mmx_pf:        db "g7_pf_restart_mmx_punpcklbw", 0
str_g7_fxsave_cross:  db "g7_pf_restart_crosspage_fxsave", 0
str_g7_prio_nm_pf:    db "g7_prio_nm_beats_pf", 0
str_g7_prio_nm_gp:    db "g7_prio_nm_beats_gp", 0
str_g7_prio_ud_pf:    db "g7_prio_ud_beats_pf", 0

; Group 8 labels
str_g8_errors:        db "g8_pit_sched_zero_errors", 0
str_g8_switches:      db "g8_pit_sched_nm_switches", 0
str_g8_both_ran:      db "g8_pit_sched_both_threads_ran", 0

; =============================================================================
; BSS
; =============================================================================
section .bss align=16
alignb 16
idt_table:        resb 48 * 8
fx_before:        resb 512
fx_after:         resb 512
fx_scratch:       resb 512
ctx_thread_a:     resb 512
ctx_thread_b:     resb 512
ctx_thread_b_ref: resb 512
pf_snapshot:      resb 512
sched_fx_a:       resb 512
sched_fx_b:       resb 512           ; MUST immediately follow sched_fx_a (+512)!

alignb 16
unaligned_fx_pad: resd 1
unaligned_fx:     resb 512

alignb 16
aligned_scratch:  resb 32
alignb 16
unaligned_sc_pad: resd 1
unaligned_scratch:resb 32

alignb 16
g3_out_128:       resb 16
sched_a_chk:      resb 16
sched_b_chk:      resb 16
g3_out_64:        resb 8
sched_a_tmp64:    resb 8
env_ref:          resb 32
env_scratch:      resb 32
fsave_ref:        resb 128
fsave_scratch:    resb 128

scratch32:        resd 1
scratch16:        resw 1
boot_cs:          resw 1
recover_eip:      resd 1
last_vec:         resd 1
last_err:         resd 1
last_eip:         resd 1
nm_mode:          resd 1
nm_count:         resd 1
nm_last_eip:      resd 1
pf_mode:          resd 1
pf_count:         resd 1
pf_eip:           resd 1
pf_err:           resd 1
pf_cr2:           resd 1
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
g7_count:         resd 1
g8_count:         resd 1

; Group 8 scheduler state
sched_main_esp:   resd 1
sched_esp:        resd 2
sched_cur_tid:    resd 1
sched_fpu_owner:  resd 1
sched_irq_ticks:  resd 1
sched_nm_switches:resd 1
sched_iters_a:    resd 1
sched_iters_b:    resd 1
sched_errors:     resd 1
sched_a_tmp:      resd 1
sched_b_tmp:      resd 1

alignb 4096
pg_dir:           resb 4096
pg_tbl0:          resb 4096
pg_tbl1:          resb 4096
pg_backing_lo:    resb 4096
pg_backing_hi:    resb 4096

alignb 16
sched_stack_a:    resb 4096
sched_stack_a_top:
sched_stack_b:    resb 4096
sched_stack_b_top:

alignb 4096
_bss_end:
