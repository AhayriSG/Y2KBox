; Y2KBox 32-bit Multiboot SSE/SSE2 verification guest runner.
;
; Reads an SseCaseFileHeader + SseTestCase[N] binary corpus passed via QEMU
; -initrd, executes every test case using explicit 32-bit IA-32 Pentium 4
; Northwood SSE/SSE2 instructions matching xp/sseverify/sse_hw_ops.S
; opcode-for-opcode, and streams framed 64-byte SseTestResult records to
; isa-debugcon (port 0x402), then exits via port 0xf4.
;
; Enables CR0 (MP|NE, clearing EM|TS) and CR4 (OSFXSR|OSXMMEXCPT), and installs
; a minimal 32-bit Protected Mode IDT with guarded handlers for:
;   - Vector 13 (#GP): unaligned MOVAPS/MOVAPD/MOVDQA and reserved-bit LDMXCSR
;   - Vector 16 (#MF): x87 #MF in cross-unit SSE2/x87 persistence sequence
;   - Vector 19 (#XM): unmasked SSE/SSE2 SIMD floating-point exceptions
;
; Build: nasm -fbin xp/sseverify/sse_guest.asm -o sse_guest.bin
;
; SPDX-License-Identifier: GPL-2.0-or-later

bits 32
org 0x00100000

MB_MAGIC    equ 0x1BADB002
MB_FLAGS    equ 0x00010000       ; AOUT kludge
MB_CHECKSUM equ -(MB_MAGIC + MB_FLAGS)

; Multiboot header at offset 0 (0x00100000)
align 4
mb_header:
    dd MB_MAGIC
    dd MB_FLAGS
    dd MB_CHECKSUM
    dd mb_header                 ; header_addr
    dd mb_header                 ; load_addr
    dd 0                         ; load_end_addr (entire file)
    dd 0                         ; bss_end_addr
    dd _start                    ; entry_addr

_start:
    cli
    mov esp, 0x00090000          ; safe 32-bit stack below EBDA

    ; Enable x87 FPU (clear EM=bit2, TS=bit3; set MP=bit1, NE=bit5)
    mov eax, cr0
    and eax, 0xFFFFFFF3
    or  eax, 0x00000022
    mov cr0, eax

    ; Enable SSE/SSE2 FXSAVE/FXRSTOR (OSFXSR=bit9) and #XM (OSXMMEXCPT=bit10)
    mov eax, cr4
    or  eax, 0x00000600
    mov cr4, eax

    ; Install 32-bit Protected Mode IDT gates for #GP(13), #MF(16), #XM(19)
    ; (preserve ebx which holds the Multiboot info pointer)
    mov ax, cs

    mov ecx, isr_gp
    mov word [idt_table + 13*8 + 0], cx
    mov word [idt_table + 13*8 + 2], ax
    mov byte [idt_table + 13*8 + 4], 0
    mov byte [idt_table + 13*8 + 5], 0x8E
    shr ecx, 16
    mov word [idt_table + 13*8 + 6], cx

    mov ecx, isr_mf
    mov word [idt_table + 16*8 + 0], cx
    mov word [idt_table + 16*8 + 2], ax
    mov byte [idt_table + 16*8 + 4], 0
    mov byte [idt_table + 16*8 + 5], 0x8E
    shr ecx, 16
    mov word [idt_table + 16*8 + 6], cx

    mov ecx, isr_xm
    mov word [idt_table + 19*8 + 0], cx
    mov word [idt_table + 19*8 + 2], ax
    mov byte [idt_table + 19*8 + 4], 0
    mov byte [idt_table + 19*8 + 5], 0x8E
    shr ecx, 16
    mov word [idt_table + 19*8 + 6], cx

    lidt [idt_desc]

    ; Check multiboot module list: [ebx+20] = mods_count, [ebx+24] = mods_addr
    mov eax, [ebx + 20]
    test eax, eax
    jz .fatal
    mov esi, [ebx + 24]          ; multiboot_module_t *
    mov ebp, [esi + 0]           ; mod_start -> SseCaseFileHeader

    ; Verify header magic "SSECAS01"
    cmp dword [ebp + 0], 0x43455353  ; "SSEC"
    jne .fatal
    cmp dword [ebp + 4], 0x31305341  ; "AS01"
    jne .fatal

    mov ecx, [ebp + 8]           ; case count
    mov [case_count], ecx
    lea esi, [ebp + 24]          ; first SseTestCase*
    mov [case_ptr], esi

    ; Emit framed result header: "SSERES01", count, 0
    mov [res_hdr + 8], ecx
    mov dword [res_hdr + 12], 0
    mov esi, res_hdr
    mov ecx, 16
    mov dx, 0x402
    rep outsb

    mov ecx, [case_count]
    test ecx, ecx
    jz .done_all

.loop_cases:
    push ecx
    mov esi, [case_ptr]          ; esi = const SseTestCase*
    mov edi, res_buf             ; edi = SseTestResult*
    call exec_one_case

    ; Stream 64-byte SseTestResult to port 0x402
    mov esi, res_buf
    mov ecx, 64
    mov dx, 0x402
    rep outsb

    add dword [case_ptr], 64
    pop ecx
    dec ecx
    jnz .loop_cases

.done_all:
    mov esi, res_end_magic
    mov ecx, 8
    mov dx, 0x402
    rep outsb

    mov dx, 0xf4
    xor al, al
    out dx, al
.halt:
    hlt
    jmp .halt

.fatal:
    mov dx, 0xf4
    mov al, 1
    out dx, al
    jmp .halt

; =============================================================================
; Vector 13 (#GP, General Protection Fault) — CPU pushes 4-byte error code!
; Only catches #GP within [gp_begin, gp_end).
; =============================================================================
isr_gp:
    push eax
    mov eax, [esp + 8]           ; faulting EIP (past saved eax + error code)
    cmp eax, exec_one_case.gp_begin
    jb .unexpected_gp
    cmp eax, exec_one_case.gp_end
    jae .unexpected_gp
    mov dword [esp + 8], exec_one_case.gp_recover
    pop eax
    add esp, 4                   ; discard #GP error code
    iretd
.unexpected_gp:
    pop eax
    mov dx, 0xf4
    mov al, 2
    out dx, al
.gp_halt:
    hlt
    jmp .gp_halt

; =============================================================================
; Vector 16 (#MF, x87 Floating-Point Error) — no error code
; Only catches #MF within [mf_begin, mf_end).
; =============================================================================
isr_mf:
    push eax
    mov eax, [esp + 4]           ; faulting EIP
    cmp eax, exec_one_case.mf_begin
    jb .unexpected_mf
    cmp eax, exec_one_case.mf_end
    jae .unexpected_mf
    mov dword [esp + 4], exec_one_case.mf_recover
    pop eax
    iretd
.unexpected_mf:
    pop eax
    mov dx, 0xf4
    mov al, 3
    out dx, al
.mf_halt:
    hlt
    jmp .mf_halt

; =============================================================================
; Vector 19 (#XM, SIMD Floating-Point Exception) — no error code
; Only catches #XM within [xm_begin, xm_end).
; =============================================================================
isr_xm:
    push eax
    mov eax, [esp + 4]           ; faulting EIP
    cmp eax, exec_one_case.xm_begin
    jb .unexpected_xm
    cmp eax, exec_one_case.xm_end
    jae .unexpected_xm
    mov dword [esp + 4], exec_one_case.xm_recover
    pop eax
    iretd
.unexpected_xm:
    pop eax
    mov dx, 0xf4
    mov al, 4
    out dx, al
.xm_halt:
    hlt
    jmp .xm_halt

; =============================================================================
; exec_one_case:
;   esi = const SseTestCase*
;   edi = SseTestResult*
; =============================================================================
exec_one_case:
    push ebx
    push ebp

    ; Zero 64-byte result buffer
    push edi
    xor eax, eax
    mov ecx, 16
    rep stosd
    pop edi

    ; Copy case_id and op_id
    mov eax, [esi + 0]
    mov [edi + 0], eax
    movzx eax, word [esi + 4]
    mov [edi + 4], ax

    cmp eax, 126
    jae .invalid_op

    ; Initialize clean x87 state; load tc->x87_cw if non-zero
    fninit
    movzx edx, word [esi + 12]
    test edx, edx
    jz .skip_x87_cw
    fldcw word [esi + 12]
.skip_x87_cw:

    ; Load op_a -> xmm0, op_b -> xmm1
    movdqu xmm0, [esi + 16]
    movdqu xmm1, [esi + 32]

    ; Load MXCSR (for op 104, load default 0x1F80 first; test ldmxcsr inside #GP window)
    cmp eax, 104
    je .load_default_mxcsr
    ldmxcsr [esi + 8]
    jmp .record_mxcsr_before
.load_default_mxcsr:
    mov dword [temp32], 0x1F80
    ldmxcsr [temp32]
.record_mxcsr_before:
    stmxcsr [edi + 8]

    jmp [op_jt + eax * 4]

; ---- A. Native Host-SSE2 Fast-Path Arithmetic (ops 0..11) ----
.op_0:
    addps xmm0, xmm1
    jmp .finish
.op_1:
    subps xmm0, xmm1
    jmp .finish
.op_2:
    mulps xmm0, xmm1
    jmp .finish
.op_3:
    addss xmm0, xmm1
    jmp .finish
.op_4:
    subss xmm0, xmm1
    jmp .finish
.op_5:
    mulss xmm0, xmm1
    jmp .finish
.op_6:
    addpd xmm0, xmm1
    jmp .finish
.op_7:
    subpd xmm0, xmm1
    jmp .finish
.op_8:
    mulpd xmm0, xmm1
    jmp .finish
.op_9:
    addsd xmm0, xmm1
    jmp .finish
.op_10:
    subsd xmm0, xmm1
    jmp .finish
.op_11:
    mulsd xmm0, xmm1
    jmp .finish

; ---- B. SoftFloat Div, Sqrt, Min/Max & 12-bit Approximations (ops 12..31) ----
.op_12:
    divps xmm0, xmm1
    jmp .finish
.op_13:
    divss xmm0, xmm1
    jmp .finish
.op_14:
    divpd xmm0, xmm1
    jmp .finish
.op_15:
    divsd xmm0, xmm1
    jmp .finish
.op_16:
    sqrtps xmm0, xmm0
    jmp .finish
.op_17:
    sqrtss xmm0, xmm1
    jmp .finish
.op_18:
    sqrtpd xmm0, xmm0
    jmp .finish
.op_19:
    sqrtsd xmm0, xmm1
    jmp .finish
.op_20:
    minps xmm0, xmm1
    jmp .finish
.op_21:
    minss xmm0, xmm1
    jmp .finish
.op_22:
    minpd xmm0, xmm1
    jmp .finish
.op_23:
    minsd xmm0, xmm1
    jmp .finish
.op_24:
    maxps xmm0, xmm1
    jmp .finish
.op_25:
    maxss xmm0, xmm1
    jmp .finish
.op_26:
    maxpd xmm0, xmm1
    jmp .finish
.op_27:
    maxsd xmm0, xmm1
    jmp .finish
.op_28:
    rcpps xmm0, xmm0
    jmp .finish
.op_29:
    rcpss xmm0, xmm1
    jmp .finish
.op_30:
    rsqrtps xmm0, xmm0
    jmp .finish
.op_31:
    rsqrtss xmm0, xmm1
    jmp .finish

; ---- C. SSE/SSE2 FP Comparisons (ops 32..39) ----
.op_32:
    movzx eax, word [esi + 14]
    and eax, 7
    cmp eax, 0
    je .cmpps_0
    cmp eax, 1
    je .cmpps_1
    cmp eax, 2
    je .cmpps_2
    cmp eax, 3
    je .cmpps_3
    cmp eax, 4
    je .cmpps_4
    cmp eax, 5
    je .cmpps_5
    cmp eax, 6
    je .cmpps_6
    cmpps xmm0, xmm1, 7
    jmp .finish
.cmpps_0:
    cmpps xmm0, xmm1, 0
    jmp .finish
.cmpps_1:
    cmpps xmm0, xmm1, 1
    jmp .finish
.cmpps_2:
    cmpps xmm0, xmm1, 2
    jmp .finish
.cmpps_3:
    cmpps xmm0, xmm1, 3
    jmp .finish
.cmpps_4:
    cmpps xmm0, xmm1, 4
    jmp .finish
.cmpps_5:
    cmpps xmm0, xmm1, 5
    jmp .finish
.cmpps_6:
    cmpps xmm0, xmm1, 6
    jmp .finish

.op_33:
    movzx eax, word [esi + 14]
    and eax, 7
    cmp eax, 0
    je .cmpss_0
    cmp eax, 1
    je .cmpss_1
    cmp eax, 2
    je .cmpss_2
    cmp eax, 3
    je .cmpss_3
    cmp eax, 4
    je .cmpss_4
    cmp eax, 5
    je .cmpss_5
    cmp eax, 6
    je .cmpss_6
    cmpss xmm0, xmm1, 7
    jmp .finish
.cmpss_0:
    cmpss xmm0, xmm1, 0
    jmp .finish
.cmpss_1:
    cmpss xmm0, xmm1, 1
    jmp .finish
.cmpss_2:
    cmpss xmm0, xmm1, 2
    jmp .finish
.cmpss_3:
    cmpss xmm0, xmm1, 3
    jmp .finish
.cmpss_4:
    cmpss xmm0, xmm1, 4
    jmp .finish
.cmpss_5:
    cmpss xmm0, xmm1, 5
    jmp .finish
.cmpss_6:
    cmpss xmm0, xmm1, 6
    jmp .finish

.op_34:
    movzx eax, word [esi + 14]
    and eax, 7
    cmp eax, 0
    je .cmppd_0
    cmp eax, 1
    je .cmppd_1
    cmp eax, 2
    je .cmppd_2
    cmp eax, 3
    je .cmppd_3
    cmp eax, 4
    je .cmppd_4
    cmp eax, 5
    je .cmppd_5
    cmp eax, 6
    je .cmppd_6
    cmppd xmm0, xmm1, 7
    jmp .finish
.cmppd_0:
    cmppd xmm0, xmm1, 0
    jmp .finish
.cmppd_1:
    cmppd xmm0, xmm1, 1
    jmp .finish
.cmppd_2:
    cmppd xmm0, xmm1, 2
    jmp .finish
.cmppd_3:
    cmppd xmm0, xmm1, 3
    jmp .finish
.cmppd_4:
    cmppd xmm0, xmm1, 4
    jmp .finish
.cmppd_5:
    cmppd xmm0, xmm1, 5
    jmp .finish
.cmppd_6:
    cmppd xmm0, xmm1, 6
    jmp .finish

.op_35:
    movzx eax, word [esi + 14]
    and eax, 7
    cmp eax, 0
    je .cmpsd_0
    cmp eax, 1
    je .cmpsd_1
    cmp eax, 2
    je .cmpsd_2
    cmp eax, 3
    je .cmpsd_3
    cmp eax, 4
    je .cmpsd_4
    cmp eax, 5
    je .cmpsd_5
    cmp eax, 6
    je .cmpsd_6
    cmpsd xmm0, xmm1, 7
    jmp .finish
.cmpsd_0:
    cmpsd xmm0, xmm1, 0
    jmp .finish
.cmpsd_1:
    cmpsd xmm0, xmm1, 1
    jmp .finish
.cmpsd_2:
    cmpsd xmm0, xmm1, 2
    jmp .finish
.cmpsd_3:
    cmpsd xmm0, xmm1, 3
    jmp .finish
.cmpsd_4:
    cmpsd xmm0, xmm1, 4
    jmp .finish
.cmpsd_5:
    cmpsd xmm0, xmm1, 5
    jmp .finish
.cmpsd_6:
    cmpsd xmm0, xmm1, 6
    jmp .finish

.op_36:
    mov eax, 0x7FFFFFFF
    add eax, 1
    comiss xmm0, xmm1
    pushfd
    pop eax
    and eax, 0x08D5
    mov [edi + 6], ax
    jmp .finish

.op_37:
    mov eax, 0x7FFFFFFF
    add eax, 1
    ucomiss xmm0, xmm1
    pushfd
    pop eax
    and eax, 0x08D5
    mov [edi + 6], ax
    jmp .finish

.op_38:
    mov eax, 0x7FFFFFFF
    add eax, 1
    comisd xmm0, xmm1
    pushfd
    pop eax
    and eax, 0x08D5
    mov [edi + 6], ax
    jmp .finish

.op_39:
    mov eax, 0x7FFFFFFF
    add eax, 1
    ucomisd xmm0, xmm1
    pushfd
    pop eax
    and eax, 0x08D5
    mov [edi + 6], ax
    jmp .finish

; ---- D. SSE/SSE2 Conversions (ops 40..57) ----
.op_40:
    cvtps2pd xmm0, xmm0
    jmp .finish
.op_41:
    cvtpd2ps xmm0, xmm0
    jmp .finish
.op_42:
    cvtss2sd xmm0, xmm1
    jmp .finish
.op_43:
    cvtsd2ss xmm0, xmm1
    jmp .finish
.op_44:
    cvtdq2ps xmm0, xmm0
    jmp .finish
.op_45:
    cvtdq2pd xmm0, xmm0
    jmp .finish
.op_46:
    mov eax, [esi + 52]
    cvtsi2ss xmm0, eax
    jmp .finish
.op_47:
    mov eax, [esi + 52]
    cvtsi2sd xmm0, eax
    jmp .finish
.op_48:
    cvtps2dq xmm0, xmm0
    jmp .finish
.op_49:
    cvtpd2dq xmm0, xmm0
    jmp .finish
.op_50:
    cvtss2si eax, xmm0
    mov [edi + 48], eax
    jmp .finish
.op_51:
    cvtsd2si eax, xmm0
    mov [edi + 48], eax
    jmp .finish
.op_52:
    cvttps2dq xmm0, xmm0
    jmp .finish
.op_53:
    cvttpd2dq xmm0, xmm0
    jmp .finish
.op_54:
    cvttss2si eax, xmm0
    mov [edi + 48], eax
    jmp .finish
.op_55:
    cvttsd2si eax, xmm0
    mov [edi + 48], eax
    jmp .finish
.op_56:
    movq mm0, [esi + 32]
    cvtpi2ps xmm0, mm0
    jmp .mmx_emms_finish
.op_57:
    cvtps2pi mm0, xmm0
    movq [scratch8], mm0
    movq xmm1, [scratch8]
    jmp .mmx_emms_finish

; ---- E. Logical, Shuffles, Unpacks, Loads/Stores & Sign Masks (ops 58..77) ----
.op_58:
    andps xmm0, xmm1
    jmp .finish
.op_59:
    andnps xmm0, xmm1
    jmp .finish
.op_60:
    orps xmm0, xmm1
    jmp .finish
.op_61:
    xorps xmm0, xmm1
    jmp .finish

.op_62:
    movzx eax, word [esi + 14]
    and eax, 3
    cmp eax, 0
    je .shufps_0
    cmp eax, 1
    je .shufps_1
    cmp eax, 2
    je .shufps_2
    shufps xmm0, xmm1, 0xDD
    jmp .finish
.shufps_0:
    shufps xmm0, xmm1, 0x1B
    jmp .finish
.shufps_1:
    shufps xmm0, xmm1, 0xE4
    jmp .finish
.shufps_2:
    shufps xmm0, xmm1, 0x88
    jmp .finish

.op_63:
    movzx eax, word [esi + 14]
    and eax, 3
    cmp eax, 0
    je .shufpd_0
    cmp eax, 1
    je .shufpd_1
    cmp eax, 2
    je .shufpd_2
    shufpd xmm0, xmm1, 3
    jmp .finish
.shufpd_0:
    shufpd xmm0, xmm1, 0
    jmp .finish
.shufpd_1:
    shufpd xmm0, xmm1, 1
    jmp .finish
.shufpd_2:
    shufpd xmm0, xmm1, 2
    jmp .finish

.op_64:
    unpcklps xmm0, xmm1
    jmp .finish
.op_65:
    unpckhps xmm0, xmm1
    jmp .finish
.op_66:
    unpcklpd xmm0, xmm1
    jmp .finish
.op_67:
    unpckhpd xmm0, xmm1
    jmp .finish

.op_68:
    movaps [scratch_buf], xmm0
    pxor xmm0, xmm0
    movaps xmm0, [scratch_buf]
    jmp .finish

.op_69:
    movzx eax, word [esi + 14]
    and eax, 3
    mov edx, scratch_buf + 1
    cmp eax, 0
    je .movups_go
    mov edx, scratch_buf + 4
    cmp eax, 1
    je .movups_go
    mov edx, scratch_buf + 8
    cmp eax, 2
    je .movups_go
    mov edx, scratch_buf + 15
.movups_go:
    movups [edx], xmm0
    pxor xmm0, xmm0
    movups xmm0, [edx]
    jmp .finish

.op_70:
    movapd [scratch_buf], xmm0
    pxor xmm0, xmm0
    movapd xmm0, [scratch_buf]
    jmp .finish

.op_71:
    movzx eax, word [esi + 14]
    and eax, 3
    mov edx, scratch_buf + 1
    cmp eax, 0
    je .movupd_go
    mov edx, scratch_buf + 4
    cmp eax, 1
    je .movupd_go
    mov edx, scratch_buf + 8
    cmp eax, 2
    je .movupd_go
    mov edx, scratch_buf + 15
.movupd_go:
    movupd [edx], xmm0
    pxor xmm0, xmm0
    movupd xmm0, [edx]
    jmp .finish

.op_72:
    movdqa [scratch_buf], xmm0
    pxor xmm0, xmm0
    movdqa xmm0, [scratch_buf]
    jmp .finish

.op_73:
    movzx eax, word [esi + 14]
    and eax, 3
    mov edx, scratch_buf + 1
    cmp eax, 0
    je .movdqu_go
    mov edx, scratch_buf + 4
    cmp eax, 1
    je .movdqu_go
    mov edx, scratch_buf + 8
    cmp eax, 2
    je .movdqu_go
    mov edx, scratch_buf + 15
.movdqu_go:
    movdqu [edx], xmm0
    pxor xmm0, xmm0
    movdqu xmm0, [edx]
    jmp .finish

.op_74:
    movzx eax, word [esi + 14]
    and eax, 3
    cmp eax, 0
    je .movss_reg
    cmp eax, 1
    je .movss_mem
    cmp eax, 2
    je .movsd_reg
    movsd [scratch8], xmm1
    movsd xmm0, [scratch8]
    jmp .finish
.movss_reg:
    movss xmm0, xmm1
    jmp .finish
.movss_mem:
    movss [scratch8], xmm1
    movss xmm0, [scratch8]
    jmp .finish
.movsd_reg:
    movsd xmm0, xmm1
    jmp .finish

.op_75:
    movzx eax, word [esi + 14]
    cmp eax, 0
    je .mh_lps
    cmp eax, 1
    je .mh_hps
    cmp eax, 2
    je .mh_lhps
    cmp eax, 3
    je .mh_hlps
    cmp eax, 4
    je .mh_lpd
    movhpd [scratch8], xmm1
    movhpd xmm0, [scratch8]
    jmp .finish
.mh_lps:
    movlps [scratch8], xmm1
    movlps xmm0, [scratch8]
    jmp .finish
.mh_hps:
    movhps [scratch8], xmm1
    movhps xmm0, [scratch8]
    jmp .finish
.mh_lhps:
    movlhps xmm0, xmm1
    jmp .finish
.mh_hlps:
    movhlps xmm0, xmm1
    jmp .finish
.mh_lpd:
    movlpd [scratch8], xmm1
    movlpd xmm0, [scratch8]
    jmp .finish

.op_76:
    movmskps eax, xmm0
    mov [edi + 48], eax
    jmp .finish
.op_77:
    movmskpd eax, xmm0
    mov [edi + 48], eax
    jmp .finish

; ---- F. SSE2 128-bit Packed Integer Operations (ops 78..97) ----
.op_78:
    paddb xmm0, xmm1
    jmp .finish
.op_79:
    paddw xmm0, xmm1
    jmp .finish
.op_80:
    paddd xmm0, xmm1
    jmp .finish
.op_81:
    paddq xmm0, xmm1
    jmp .finish

.op_82:
    movzx eax, word [esi + 14]
    and eax, 3
    cmp eax, 0
    je .paddsb
    cmp eax, 1
    je .paddsw
    cmp eax, 2
    je .paddusb
    paddusw xmm0, xmm1
    jmp .finish
.paddsb:
    paddsb xmm0, xmm1
    jmp .finish
.paddsw:
    paddsw xmm0, xmm1
    jmp .finish
.paddusb:
    paddusb xmm0, xmm1
    jmp .finish

.op_83:
    movzx eax, word [esi + 14]
    and eax, 3
    cmp eax, 0
    je .psubb
    cmp eax, 1
    je .psubw
    cmp eax, 2
    je .psubd
    psubq xmm0, xmm1
    jmp .finish
.psubb:
    psubb xmm0, xmm1
    jmp .finish
.psubw:
    psubw xmm0, xmm1
    jmp .finish
.psubd:
    psubd xmm0, xmm1
    jmp .finish

.op_84:
    movzx eax, word [esi + 14]
    and eax, 3
    cmp eax, 0
    je .psubsb
    cmp eax, 1
    je .psubsw
    cmp eax, 2
    je .psubusb
    psubusw xmm0, xmm1
    jmp .finish
.psubsb:
    psubsb xmm0, xmm1
    jmp .finish
.psubsw:
    psubsw xmm0, xmm1
    jmp .finish
.psubusb:
    psubusb xmm0, xmm1
    jmp .finish

.op_85:
    movzx eax, word [esi + 14]
    cmp eax, 0
    je .pmullw
    cmp eax, 1
    je .pmulhw
    pmulhuw xmm0, xmm1
    jmp .finish
.pmullw:
    pmullw xmm0, xmm1
    jmp .finish
.pmulhw:
    pmulhw xmm0, xmm1
    jmp .finish

.op_86:
    pmuludq xmm0, xmm1
    jmp .finish
.op_87:
    pmaddwd xmm0, xmm1
    jmp .finish
.op_88:
    psadbw xmm0, xmm1
    jmp .finish

.op_89:
    movzx eax, word [esi + 14]
    test eax, 1
    jnz .pavgw
    pavgb xmm0, xmm1
    jmp .finish
.pavgw:
    pavgw xmm0, xmm1
    jmp .finish

.op_90:
    movzx eax, word [esi + 14]
    and eax, 3
    cmp eax, 0
    je .pminub
    cmp eax, 1
    je .pmaxub
    cmp eax, 2
    je .pminsw
    pmaxsw xmm0, xmm1
    jmp .finish
.pminub:
    pminub xmm0, xmm1
    jmp .finish
.pmaxub:
    pmaxub xmm0, xmm1
    jmp .finish
.pminsw:
    pminsw xmm0, xmm1
    jmp .finish

.op_91:
    movzx eax, word [esi + 14]
    cmp eax, 0
    je .pcmpeqb
    cmp eax, 1
    je .pcmpeqw
    cmp eax, 2
    je .pcmpeqd
    cmp eax, 3
    je .pcmpgtb
    cmp eax, 4
    je .pcmpgtw
    pcmpgtd xmm0, xmm1
    jmp .finish
.pcmpeqb:
    pcmpeqb xmm0, xmm1
    jmp .finish
.pcmpeqw:
    pcmpeqw xmm0, xmm1
    jmp .finish
.pcmpeqd:
    pcmpeqd xmm0, xmm1
    jmp .finish
.pcmpgtb:
    pcmpgtb xmm0, xmm1
    jmp .finish
.pcmpgtw:
    pcmpgtw xmm0, xmm1
    jmp .finish

.op_92:
    movzx eax, word [esi + 14]
    and eax, 3
    cmp eax, 0
    je .pand
    cmp eax, 1
    je .pandn
    cmp eax, 2
    je .por
    pxor xmm0, xmm1
    jmp .finish
.pand:
    pand xmm0, xmm1
    jmp .finish
.pandn:
    pandn xmm0, xmm1
    jmp .finish
.por:
    por xmm0, xmm1
    jmp .finish

.op_93:
    movzx eax, word [esi + 14]
    cmp eax, 0
    je .psllw
    cmp eax, 1
    je .pslld
    cmp eax, 2
    je .psllq
    cmp eax, 3
    je .psrlw
    cmp eax, 4
    je .psrld
    cmp eax, 5
    je .psrlq
    cmp eax, 6
    je .psraw
    cmp eax, 7
    je .psrad
    cmp eax, 8
    je .pslldq
    psrldq xmm0, 5
    jmp .finish
.psllw:
    psllw xmm0, xmm1
    jmp .finish
.pslld:
    pslld xmm0, xmm1
    jmp .finish
.psllq:
    psllq xmm0, xmm1
    jmp .finish
.psrlw:
    psrlw xmm0, xmm1
    jmp .finish
.psrld:
    psrld xmm0, xmm1
    jmp .finish
.psrlq:
    psrlq xmm0, xmm1
    jmp .finish
.psraw:
    psraw xmm0, xmm1
    jmp .finish
.psrad:
    psrad xmm0, xmm1
    jmp .finish
.pslldq:
    pslldq xmm0, 3
    jmp .finish

.op_94:
    movzx eax, word [esi + 14]
    cmp eax, 0
    je .packsswb
    cmp eax, 1
    je .packuswb
    cmp eax, 2
    je .packssdw
    cmp eax, 3
    je .punpcklbw
    cmp eax, 4
    je .punpcklwd
    cmp eax, 5
    je .punpckldq
    cmp eax, 6
    je .punpcklqdq
    cmp eax, 7
    je .punpckhbw
    cmp eax, 8
    je .punpckhwd
    cmp eax, 9
    je .punpckhdq
    punpckhqdq xmm0, xmm1
    jmp .finish
.packsswb:
    packsswb xmm0, xmm1
    jmp .finish
.packuswb:
    packuswb xmm0, xmm1
    jmp .finish
.packssdw:
    packssdw xmm0, xmm1
    jmp .finish
.punpcklbw:
    punpcklbw xmm0, xmm1
    jmp .finish
.punpcklwd:
    punpcklwd xmm0, xmm1
    jmp .finish
.punpckldq:
    punpckldq xmm0, xmm1
    jmp .finish
.punpcklqdq:
    punpcklqdq xmm0, xmm1
    jmp .finish
.punpckhbw:
    punpckhbw xmm0, xmm1
    jmp .finish
.punpckhwd:
    punpckhwd xmm0, xmm1
    jmp .finish
.punpckhdq:
    punpckhdq xmm0, xmm1
    jmp .finish

.op_95:
    movzx eax, word [esi + 14]
    and eax, 3
    cmp eax, 0
    je .pshufd_0
    cmp eax, 1
    je .pshufd_1
    cmp eax, 2
    je .pshuflw_0
    pshufhw xmm0, xmm0, 0x1B
    jmp .finish
.pshufd_0:
    pshufd xmm0, xmm0, 0x1B
    jmp .finish
.pshufd_1:
    pshufd xmm0, xmm0, 0xB1
    jmp .finish
.pshuflw_0:
    pshuflw xmm0, xmm0, 0x1B
    jmp .finish

.op_96:
    movzx eax, word [esi + 14]
    cmp eax, 0
    je .ix_movd
    cmp eax, 1
    je .ix_movq
    cmp eax, 2
    je .ix_pmovmskb
    cmp eax, 3
    je .ix_pextrw
    cmp eax, 5
    je .ix_movq2dq
    cmp eax, 6
    je .ix_movdq2q
    mov edx, [esi + 52]
    pinsrw xmm0, edx, 5
    mov edx, [esi + 56]
    pinsrw xmm0, edx, 2
    jmp .finish
.ix_movq2dq:
    movq mm0, [esi + 32]
    movq2dq xmm0, mm0
    jmp .mmx_emms_finish
.ix_movdq2q:
    movdq2q mm0, xmm0
    movq [scratch8], mm0
    movq xmm1, [scratch8]
    jmp .mmx_emms_finish
.ix_movd:
    movd eax, xmm0
    mov [edi + 48], eax
    mov edx, [esi + 52]
    movd xmm1, edx
    jmp .finish
.ix_movq:
    movq [scratch8], xmm0
    movq xmm1, [scratch8]
    jmp .finish
.ix_pmovmskb:
    pmovmskb eax, xmm0
    mov [edi + 48], eax
    jmp .finish
.ix_pextrw:
    pextrw eax, xmm0, 3
    shl eax, 16
    pextrw edx, xmm0, 6
    or eax, edx
    mov [edi + 48], eax
    jmp .finish

.op_97:
    movzx eax, word [esi + 14]
    and eax, 3
    cmp eax, 0
    je .andpd
    cmp eax, 1
    je .andnpd
    cmp eax, 2
    je .orpd
    xorpd xmm0, xmm1
    jmp .finish
.andpd:
    andpd xmm0, xmm1
    jmp .finish
.andnpd:
    andnpd xmm0, xmm1
    jmp .finish
.orpd:
    orpd xmm0, xmm1
    jmp .finish

; ---- G. MXCSR, Alignment/Exception Traps & Cross-Unit Sequences (ops 98..107) ----
.op_98:
    mov dword [fxsave_buf + 28], 0
    fxsave [fxsave_buf]
    mov eax, [fxsave_buf + 28]
    and eax, 0xFFFF
    mov [edi + 52], eax
    mov edx, [esi + 48]
    test edx, edx
    jz .finish
    ldmxcsr [esi + 48]
    jmp .finish

.op_99:
    divss xmm0, xmm1
    stmxcsr [edi + 52]
    movzx eax, word [esi + 14]
    test eax, 1
    jz .sticky_keep
    ldmxcsr [esi + 48]
.sticky_keep:
    movdqa xmm2, xmm0
    addss xmm2, xmm2
    movdqa xmm1, xmm2
    jmp .finish

.op_100:
    fld1
    fadd st0, st0
    fstp st0
    movzx eax, word [esi + 14]
    cmp eax, 0
    je .vs_addps
    cmp eax, 1
    je .vs_mulps
    cmp eax, 2
    je .vs_addpd
    cmp eax, 3
    je .vs_mulpd
    cmp eax, 4
    je .vs_divsd
    cvtsd2si eax, xmm0
    mov [edi + 48], eax
    jmp .finish
.vs_addps:
    addps xmm0, xmm1
    jmp .finish
.vs_mulps:
    mulps xmm0, xmm1
    jmp .finish
.vs_addpd:
    addpd xmm0, xmm1
    jmp .finish
.vs_mulpd:
    mulpd xmm0, xmm1
    jmp .finish
.vs_divsd:
    divsd xmm0, xmm1
    jmp .finish

.op_101:
    movzx eax, word [esi + 14]
    cmp eax, 0
    je .df_addps
    cmp eax, 1
    je .df_mulps
    cmp eax, 2
    je .df_addpd
    cmp eax, 3
    je .df_mulpd
    cmp eax, 4
    je .df_divss
    cmp eax, 5
    je .df_divsd
    cmp eax, 6
    je .df_sqrtps
    minps xmm0, xmm1
    jmp .finish
.df_addps:
    addps xmm0, xmm1
    jmp .finish
.df_mulps:
    mulps xmm0, xmm1
    jmp .finish
.df_addpd:
    addpd xmm0, xmm1
    jmp .finish
.df_mulpd:
    mulpd xmm0, xmm1
    jmp .finish
.df_divss:
    divss xmm0, xmm1
    jmp .finish
.df_divsd:
    divsd xmm0, xmm1
    jmp .finish
.df_sqrtps:
    sqrtps xmm0, xmm0
    jmp .finish

.op_102:
    movzx eax, word [esi + 14]
    test eax, 1
    jnz .ft_f64
    addps xmm0, xmm1
    stmxcsr [edi + 52]
    ldmxcsr [esi + 48]
    mulps xmm0, xmm1
    movdqa [scratch_buf], xmm0
    ldmxcsr [esi + 8]
    subps xmm0, xmm1
    movdqa xmm1, [scratch_buf]
    jmp .finish
.ft_f64:
    addpd xmm0, xmm1
    stmxcsr [edi + 52]
    ldmxcsr [esi + 48]
    mulpd xmm0, xmm1
    movdqa [scratch_buf], xmm0
    ldmxcsr [esi + 8]
    subpd xmm0, xmm1
    movdqa xmm1, [scratch_buf]
    jmp .finish

; ---- Guarded #GP window (ops 103 & 104) ----
.op_103:
    movzx eax, word [esi + 14]
    mov edx, scratch_buf + 1
    cmp eax, 0
    je .gp_movaps_ld
    cmp eax, 1
    je .gp_movaps_st
    cmp eax, 2
    je .gp_movapd_ld
    cmp eax, 3
    je .gp_movapd_st
    cmp eax, 4
    je .gp_movdqa_ld
    cmp eax, 5
    je .gp_movdqa_st_prep
    cmp eax, 6
    je .gp_movntps_st
    cmp eax, 7
    je .gp_movntpd_st
    jmp .gp_movntdq_st
.gp_movdqa_st_prep:
    mov edx, scratch_buf + 8
    jmp .gp_movdqa_st

.gp_begin:
.gp_movaps_ld:
    movaps xmm0, [edx]
    jmp .finish
.gp_movaps_st:
    mov edx, scratch_buf + 4
    movaps [edx], xmm0
    jmp .finish
.gp_movapd_ld:
    movapd xmm0, [edx]
    jmp .finish
.gp_movapd_st:
    mov edx, scratch_buf + 8
    movapd [edx], xmm0
    jmp .finish
.gp_movdqa_ld:
    movdqa xmm0, [edx]
    jmp .finish
.gp_movdqa_st:
    movdqa [edx], xmm0
    jmp .finish
.gp_movntps_st:
    mov edx, scratch_buf + 4
    movntps [edx], xmm0
    jmp .finish
.gp_movntpd_st:
    mov edx, scratch_buf + 8
    movntpd [edx], xmm0
    jmp .finish
.gp_movntdq_st:
    movntdq [edx], xmm0
    jmp .finish

.op_104:
    ldmxcsr [esi + 8]
    jmp .finish
.gp_end:

.gp_recover:
    mov byte [edi + 60], 1       ; SSE_FAULT_GP
    jmp .finish

; ---- Guarded #XM window (op 105) ----
.op_105:
    movzx eax, word [esi + 14]
    cmp eax, 0
    je .xm_divss
    cmp eax, 1
    je .xm_addss
    cmp eax, 2
    je .xm_mulss
    cmp eax, 3
    je .xm_divsd
    cmp eax, 4
    je .xm_mulsd
    jmp .xm_cvtss2si

.xm_begin:
.xm_divss:
    divss xmm0, xmm1
    jmp .finish
.xm_addss:
    addss xmm0, xmm1
    jmp .finish
.xm_mulss:
    mulss xmm0, xmm1
    jmp .finish
.xm_divsd:
    divsd xmm0, xmm1
    jmp .finish
.xm_mulsd:
    mulsd xmm0, xmm1
    jmp .finish
.xm_cvtss2si:
    cvtss2si eax, xmm0
    mov [edi + 48], eax
    jmp .finish
.xm_end:

.xm_recover:
    mov byte [edi + 60], 2       ; SSE_FAULT_XM
    jmp .finish

; ---- Guarded x87 #MF + SSE2 persistence sequence (op 106) ----
.op_106:
    addpd xmm0, xmm1
    movdqa [scratch_buf], xmm0
    stmxcsr [edi + 52]
    fld1
    fldz
    fdiv st1, st0
.mf_begin:
    fwait
.mf_end:
    jmp .op_106_after_mf
.mf_recover:
    mov byte [edi + 60], 3       ; SSE_FAULT_MF
    fnstsw word [edi + 56]
    fnstcw word [edi + 58]
    fnclex
    fninit
.op_106_after_mf:
    movdqa xmm0, [scratch_buf]
    movdqu xmm1, [esi + 32]
    movzx eax, word [esi + 14]
    test eax, 1
    jz .op_106_no_reload
    ldmxcsr [esi + 48]
.op_106_no_reload:
    mulpd xmm0, xmm1
    addpd xmm0, xmm1
    movdqa xmm1, [scratch_buf]
    jmp .finish

.op_107:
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
    fxsave [fxsave_buf]
    mov eax, [fxsave_buf + 24]
    mov [edi + 52], eax
    pxor xmm0, xmm0
    pxor xmm1, xmm1
    pxor xmm2, xmm2
    pxor xmm3, xmm3
    pxor xmm4, xmm4
    pxor xmm5, xmm5
    pxor xmm6, xmm6
    pxor xmm7, xmm7
    mov dword [temp32], 0x3F80
    ldmxcsr [temp32]
    fxrstor [fxsave_buf]
    pxor  xmm0, xmm2
    paddd xmm0, xmm4
    pxor  xmm0, xmm6
    pxor  xmm1, xmm3
    paddd xmm1, xmm5
    pxor  xmm1, xmm7
    jmp .finish

; ---- H. Additional MMX/XMM Conversions, Non-Temporal/Masked Stores, Fences & Prefetch (ops 108..116) ----
.op_108:
    cvttps2pi mm0, xmm0
    movq [scratch8], mm0
    movq xmm1, [scratch8]
    jmp .mmx_emms_finish
.op_109:
    movq mm0, [esi + 32]
    cvtpi2pd xmm0, mm0
    jmp .mmx_emms_finish
.op_110:
    cvtpd2pi mm0, xmm0
    movq [scratch8], mm0
    movq xmm1, [scratch8]
    jmp .mmx_emms_finish
.op_111:
    cvttpd2pi mm0, xmm0
    movq [scratch8], mm0
    movq xmm1, [scratch8]
    jmp .mmx_emms_finish
.op_112:
    movdqa [scratch_buf], xmm1
    movdqa [scratch_buf + 16], xmm1
    movzx eax, word [esi + 14]
    cmp eax, 0
    je .nt_ps
    cmp eax, 1
    je .nt_pd
    cmp eax, 2
    je .nt_dq
    cmp eax, 3
    je .nt_q
    cmp eax, 4
    je .nt_i_aln
    mov edx, [esi + 52]
    movnti [scratch_buf + 1], edx
    jmp .nt_readback
.nt_ps:
    movntps [scratch_buf], xmm0
    jmp .nt_readback
.nt_pd:
    movntpd [scratch_buf], xmm0
    jmp .nt_readback
.nt_dq:
    movntdq [scratch_buf], xmm0
    jmp .nt_readback
.nt_q:
    movq mm0, [esi + 16]
    movntq [scratch_buf], mm0
    movdqa xmm0, [scratch_buf]
    movdqa xmm1, [scratch_buf + 16]
    jmp .mmx_emms_finish
.nt_i_aln:
    mov edx, [esi + 52]
    movnti [scratch_buf], edx
.nt_readback:
    movdqa xmm0, [scratch_buf]
    movdqa xmm1, [scratch_buf + 16]
    jmp .finish
.op_113:
    mov eax, [esi + 56]
    mov [scratch_buf + 0], eax
    xor eax, 0x5A5A5A5A
    mov [scratch_buf + 4], eax
    add eax, 0x13579BDF
    mov [scratch_buf + 8], eax
    xor eax, 0xA5A5A5A5
    mov [scratch_buf + 12], eax
    add eax, 0x2468ACE0
    mov [scratch_buf + 16], eax
    xor eax, 0x3C3C3C3C
    mov [scratch_buf + 20], eax
    add eax, 0xFEDCBA98
    mov [scratch_buf + 24], eax
    xor eax, 0xC3C3C3C3
    mov [scratch_buf + 28], eax
    movzx eax, word [esi + 14]
    and eax, 3
    xor ecx, ecx
    cmp eax, 1
    je .mmdqu_o1
    cmp eax, 2
    je .mmdqu_o3
    cmp eax, 3
    je .mmdqu_o7
    jmp .mmdqu_go
.mmdqu_o1:
    mov ecx, 1
    jmp .mmdqu_go
.mmdqu_o3:
    mov ecx, 3
    jmp .mmdqu_go
.mmdqu_o7:
    mov ecx, 7
.mmdqu_go:
    mov ebx, edi
    lea edi, [scratch_buf + ecx]
    maskmovdqu xmm0, xmm1
    mov edi, ebx
    movdqa xmm0, [scratch_buf]
    movdqa xmm1, [scratch_buf + 16]
    jmp .finish
.op_114:
    mov eax, [esi + 56]
    mov [scratch_buf + 0], eax
    xor eax, 0x5A5A5A5A
    mov [scratch_buf + 4], eax
    add eax, 0x13579BDF
    mov [scratch_buf + 8], eax
    xor eax, 0xA5A5A5A5
    mov [scratch_buf + 12], eax
    add eax, 0x2468ACE0
    mov [scratch_buf + 16], eax
    xor eax, 0x3C3C3C3C
    mov [scratch_buf + 20], eax
    add eax, 0xFEDCBA98
    mov [scratch_buf + 24], eax
    xor eax, 0xC3C3C3C3
    mov [scratch_buf + 28], eax
    movzx eax, word [esi + 14]
    and eax, 3
    xor ecx, ecx
    cmp eax, 1
    je .mmq_o1
    cmp eax, 2
    je .mmq_o3
    cmp eax, 3
    je .mmq_o7
    jmp .mmq_go
.mmq_o1:
    mov ecx, 1
    jmp .mmq_go
.mmq_o3:
    mov ecx, 3
    jmp .mmq_go
.mmq_o7:
    mov ecx, 7
.mmq_go:
    movq mm0, [esi + 16]
    movq mm1, [esi + 32]
    mov ebx, edi
    lea edi, [scratch_buf + ecx]
    maskmovq mm0, mm1
    mov edi, ebx
    movdqa xmm0, [scratch_buf]
    movdqa xmm1, [scratch_buf + 16]
    jmp .mmx_emms_finish
.op_115:
    movdqa [scratch_buf], xmm0
    movzx ecx, word [esi + 14]
    cmp ecx, 0
    je .fence_sfence
    cmp ecx, 1
    je .fence_lfence
    mov eax, 0x7FFFFFFF
    add eax, 1
    mfence
    jmp .fence_done
.fence_sfence:
    mov eax, 0x7FFFFFFF
    add eax, 1
    sfence
    jmp .fence_done
.fence_lfence:
    mov eax, 0x7FFFFFFF
    add eax, 1
    lfence
.fence_done:
    pushfd
    pop eax
    and eax, 0x08D5
    mov [edi + 6], ax
    movdqa xmm1, [scratch_buf]
    jmp .finish
.op_116:
    movdqa [scratch_buf], xmm0
    mov eax, [esi + 56]
    cmp eax, 1
    je .pf_unaln
    cmp eax, 2
    je .pf_null
    mov edx, scratch_buf
    jmp .pf_exec
.pf_unaln:
    mov edx, scratch_buf + 3
    jmp .pf_exec
.pf_null:
    xor edx, edx
.pf_exec:
    movzx ecx, word [esi + 14]
    and ecx, 3
    cmp ecx, 0
    je .pf_nta
    cmp ecx, 1
    je .pf_t0
    cmp ecx, 2
    je .pf_t1
    mov eax, 0x7FFFFFFF
    add eax, 1
    prefetcht2 [edx]
    jmp .pf_done
.pf_nta:
    mov eax, 0x7FFFFFFF
    add eax, 1
    prefetchnta [edx]
    jmp .pf_done
.pf_t0:
    mov eax, 0x7FFFFFFF
    add eax, 1
    prefetcht0 [edx]
    jmp .pf_done
.pf_t1:
    mov eax, 0x7FFFFFFF
    add eax, 1
    prefetcht1 [edx]
.pf_done:
    pushfd
    pop eax
    and eax, 0x08D5
    mov [edi + 6], ax
    jmp .finish

; I. Memory-Operand FP, Immediate Shifts, Self-Aliasing, XMM Cache Pressure & SSE1/2 MMX (117..122)
.op_117:
    movdqa [scratch_buf], xmm1
    movzx ecx, word [esi + 14]
    and ecx, 15
    cmp ecx, 0
    je .mfa_0
    cmp ecx, 1
    je .mfa_1
    cmp ecx, 2
    je .mfa_2
    cmp ecx, 3
    je .mfa_3
    cmp ecx, 4
    je .mfa_4
    cmp ecx, 5
    je .mfa_5
    cmp ecx, 6
    je .mfa_6
    cmp ecx, 7
    je .mfa_7
    cmp ecx, 8
    je .mfa_8
    cmp ecx, 9
    je .mfa_9
    cmp ecx, 10
    je .mfa_10
    cmp ecx, 11
    je .mfa_11
    cmp ecx, 12
    je .mfa_12
    cmp ecx, 13
    je .mfa_13
    cmp ecx, 14
    je .mfa_14
    divsd xmm0, qword [scratch_buf]
    jmp .finish
.mfa_0:  addps xmm0, [scratch_buf]
    jmp .finish
.mfa_1:  subps xmm0, [scratch_buf]
    jmp .finish
.mfa_2:  mulps xmm0, [scratch_buf]
    jmp .finish
.mfa_3:  divps xmm0, [scratch_buf]
    jmp .finish
.mfa_4:  addss xmm0, dword [scratch_buf]
    jmp .finish
.mfa_5:  subss xmm0, dword [scratch_buf]
    jmp .finish
.mfa_6:  mulss xmm0, dword [scratch_buf]
    jmp .finish
.mfa_7:  divss xmm0, dword [scratch_buf]
    jmp .finish
.mfa_8:  addpd xmm0, [scratch_buf]
    jmp .finish
.mfa_9:  subpd xmm0, [scratch_buf]
    jmp .finish
.mfa_10: mulpd xmm0, [scratch_buf]
    jmp .finish
.mfa_11: divpd xmm0, [scratch_buf]
    jmp .finish
.mfa_12: addsd xmm0, qword [scratch_buf]
    jmp .finish
.mfa_13: subsd xmm0, qword [scratch_buf]
    jmp .finish
.mfa_14: mulsd xmm0, qword [scratch_buf]
    jmp .finish

.op_118:
    movdqa [scratch_buf], xmm1
    movzx ecx, word [esi + 14]
    and ecx, 7
    cmp ecx, 0
    je .mfc_0
    cmp ecx, 1
    je .mfc_1
    cmp ecx, 2
    je .mfc_2
    cmp ecx, 3
    je .mfc_3
    cmp ecx, 4
    je .mfc_4
    cmp ecx, 5
    je .mfc_5
    cmp ecx, 6
    je .mfc_6
    ucomisd xmm0, qword [scratch_buf]
    jmp .mfc_eflags
.mfc_0: minps xmm0, [scratch_buf]
    jmp .finish
.mfc_1: maxps xmm0, [scratch_buf]
    jmp .finish
.mfc_2: minpd xmm0, [scratch_buf]
    jmp .finish
.mfc_3: maxpd xmm0, [scratch_buf]
    jmp .finish
.mfc_4: comiss xmm0, dword [scratch_buf]
    jmp .mfc_eflags
.mfc_5: ucomiss xmm0, dword [scratch_buf]
    jmp .mfc_eflags
.mfc_6: comisd xmm0, qword [scratch_buf]
.mfc_eflags:
    pushfd
    pop eax
    and eax, 0x08D5
    mov [edi + 6], ax
    jmp .finish

.op_119:
    movzx ecx, word [esi + 14]
    cmp ecx, 0
    je .psi_0
    cmp ecx, 1
    je .psi_1
    cmp ecx, 2
    je .psi_2
    cmp ecx, 3
    je .psi_3
    cmp ecx, 4
    je .psi_4
    cmp ecx, 5
    je .psi_5
    cmp ecx, 6
    je .psi_6
    cmp ecx, 7
    je .psi_7
    cmp ecx, 8
    je .psi_8
    cmp ecx, 9
    je .psi_9
    cmp ecx, 10
    je .psi_10
    cmp ecx, 11
    je .psi_11
    cmp ecx, 12
    je .psi_12
    cmp ecx, 13
    je .psi_13
    cmp ecx, 14
    je .psi_14
    cmp ecx, 15
    je .psi_15
    cmp ecx, 16
    je .psi_16
    psrldq xmm0, 16
    jmp .finish
.psi_0:  psllw xmm0, 5
    jmp .finish
.psi_1:  psllw xmm0, 16
    jmp .finish
.psi_2:  pslld xmm0, 7
    jmp .finish
.psi_3:  pslld xmm0, 32
    jmp .finish
.psi_4:  psllq xmm0, 13
    jmp .finish
.psi_5:  psllq xmm0, 64
    jmp .finish
.psi_6:  psrlw xmm0, 5
    jmp .finish
.psi_7:  psrlw xmm0, 16
    jmp .finish
.psi_8:  psrld xmm0, 7
    jmp .finish
.psi_9:  psrld xmm0, 32
    jmp .finish
.psi_10: psrlq xmm0, 13
    jmp .finish
.psi_11: psrlq xmm0, 64
    jmp .finish
.psi_12: psraw xmm0, 5
    jmp .finish
.psi_13: psraw xmm0, 16
    jmp .finish
.psi_14: psrad xmm0, 7
    jmp .finish
.psi_15: psrad xmm0, 32
    jmp .finish
.psi_16: pslldq xmm0, 16
    jmp .finish

.op_120:
    movdqa [scratch_buf], xmm1
    movzx ecx, word [esi + 14]
    cmp ecx, 0
    je .sam_0
    cmp ecx, 1
    je .sam_1
    cmp ecx, 2
    je .sam_2
    cmp ecx, 3
    je .sam_3
    cmp ecx, 4
    je .sam_4
    cmp ecx, 5
    je .sam_5
    cmp ecx, 6
    je .sam_6
    cmp ecx, 7
    je .sam_7
    cmp ecx, 8
    je .sam_8
    cmp ecx, 9
    je .sam_9
    cmp ecx, 10
    je .sam_10
    packuswb xmm0, [scratch_buf]
    jmp .finish
.sam_0:  shufps xmm0, xmm0, 0x00
    jmp .finish
.sam_1:  shufps xmm0, xmm0, 0x1B
    jmp .finish
.sam_2:  shufps xmm0, xmm0, 0xB1
    jmp .finish
.sam_3:  shufps xmm0, [scratch_buf], 0x8D
    jmp .finish
.sam_4:  pshufd xmm0, xmm0, 0x4E
    jmp .finish
.sam_5:  pshufd xmm0, [scratch_buf], 0xB1
    jmp .finish
.sam_6:  pshuflw xmm0, xmm0, 0x1B
    jmp .finish
.sam_7:  pshufhw xmm0, xmm0, 0xE1
    jmp .finish
.sam_8:  punpckldq xmm0, xmm0
    jmp .finish
.sam_9:  punpckhdq xmm0, xmm0
    jmp .finish
.sam_10: packssdw xmm0, xmm0
    jmp .finish

.op_121:
    test word [esi + 14], 1
    jnz .xcp_barriers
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
    jmp .finish
.xcp_barriers:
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
    movdqa [scratch_buf], xmm6
    addps xmm0, xmm1
    paddd xmm2, xmm7
    movd eax, xmm2
    movd xmm3, eax
    mulps xmm0, xmm1
    pxor xmm0, [scratch_buf]
    paddd xmm1, xmm3
    pxor xmm1, xmm7
    jmp .finish

.op_122:
    movq mm0, [esi + 16]
    movq mm1, [esi + 32]
    movzx ecx, word [esi + 14]
    and ecx, 15
    cmp ecx, 0
    je .mmi_0
    cmp ecx, 1
    je .mmi_1
    cmp ecx, 2
    je .mmi_2
    cmp ecx, 3
    je .mmi_3
    cmp ecx, 4
    je .mmi_4
    cmp ecx, 5
    je .mmi_5
    cmp ecx, 6
    je .mmi_6
    cmp ecx, 7
    je .mmi_7
    cmp ecx, 8
    je .mmi_8
    cmp ecx, 9
    je .mmi_9
    cmp ecx, 10
    je .mmi_10
    cmp ecx, 11
    je .mmi_11
    cmp ecx, 12
    je .mmi_12
    cmp ecx, 13
    je .mmi_13
    cmp ecx, 14
    je .mmi_14
    mov edx, [esi + 52]
    pinsrw mm0, edx, 1
    jmp .mmi_done
.mmi_0:  pshufw mm0, mm1, 0x1B
    jmp .mmi_done
.mmi_1:  pshufw mm0, mm0, 0xB1
    jmp .mmi_done
.mmi_2:  pavgb mm0, mm1
    jmp .mmi_done
.mmi_3:  pavgw mm0, mm1
    jmp .mmi_done
.mmi_4:  pminub mm0, mm1
    jmp .mmi_done
.mmi_5:  pmaxub mm0, mm1
    jmp .mmi_done
.mmi_6:  pminsw mm0, mm1
    jmp .mmi_done
.mmi_7:  pmaxsw mm0, mm1
    jmp .mmi_done
.mmi_8:  pmulhuw mm0, mm1
    jmp .mmi_done
.mmi_9:  psadbw mm0, mm1
    jmp .mmi_done
.mmi_10: paddq mm0, mm1
    jmp .mmi_done
.mmi_11: psubq mm0, mm1
    jmp .mmi_done
.mmi_12: pmuludq mm0, mm1
    jmp .mmi_done
.mmi_13:
    pmovmskb eax, mm0
    movd xmm1, eax
    jmp .mmi_done
.mmi_14:
    pextrw eax, mm0, 2
    movd xmm1, eax
.mmi_done:
    movq [scratch8], mm0
    movq xmm0, [scratch8]
    jmp .mmx_emms_finish

.mmx_emms_finish:
    fxsave [fxsave_buf]
    movzx ecx, byte [fxsave_buf + 4]
    emms
    fxsave [fxsave_buf]
    movzx edx, byte [fxsave_buf + 4]
    shl edx, 8
    or ecx, edx
    fld1
    fadd st0, st0
    fstp st0
    fnstsw ax
    and eax, 0x387F
    shl eax, 16
    or eax, ecx
    mov [edi + 48], eax
    jmp .finish

.op_123: ; XMM_CACHE_ALL_OPS (extra 0..3)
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
    movzx ecx, word [esi + 14]
    and ecx, 3
    cmp ecx, 0
    je .s123_m0
    cmp ecx, 1
    je .s123_m1
    cmp ecx, 2
    je .s123_m2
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
    jmp .finish
.s123_m0:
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
    jmp .finish
.s123_m1:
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
    jmp .finish
.s123_m2:
    movdqa [scratch_buf], xmm6
    pshufd xmm6, xmm7, 0xB1
    paddq  xmm4, xmm5
    fld1
    fadd st0, st0
    fstp st0
    pxor   xmm0, [scratch_buf]
    paddd  xmm0, xmm4
    pxor   xmm1, xmm6
    paddd  xmm1, xmm7
    jmp .finish

.op_124: ; SCALAR_UPPER_PRESERVE (extra 0..15)
    movzx ecx, word [esi + 14]
    and ecx, 15
    cmp ecx, 0
    je .s124_0
    cmp ecx, 1
    je .s124_1
    cmp ecx, 2
    je .s124_2
    cmp ecx, 3
    je .s124_3
    cmp ecx, 4
    je .s124_4
    cmp ecx, 5
    je .s124_5
    cmp ecx, 6
    je .s124_6
    cmp ecx, 7
    je .s124_7
    cmp ecx, 8
    je .s124_8
    cmp ecx, 9
    je .s124_9
    cmp ecx, 10
    je .s124_10
    cmp ecx, 11
    je .s124_11
    cmp ecx, 12
    je .s124_12
    cmp ecx, 13
    je .s124_13
    cmp ecx, 14
    je .s124_14
    cvtss2sd xmm0, xmm1
    jmp .finish
.s124_0:  addss  xmm0, xmm1
    jmp .finish
.s124_1:  subss  xmm0, xmm1
    jmp .finish
.s124_2:  mulss  xmm0, xmm1
    jmp .finish
.s124_3:  divss  xmm0, xmm1
    jmp .finish
.s124_4:  sqrtss xmm0, xmm1
    jmp .finish
.s124_5:  minss  xmm0, xmm1
    jmp .finish
.s124_6:  maxss  xmm0, xmm1
    jmp .finish
.s124_7:  movss  xmm0, xmm1
    jmp .finish
.s124_8:  addsd  xmm0, xmm1
    jmp .finish
.s124_9:  subsd  xmm0, xmm1
    jmp .finish
.s124_10: mulsd  xmm0, xmm1
    jmp .finish
.s124_11: divsd  xmm0, xmm1
    jmp .finish
.s124_12: sqrtsd xmm0, xmm1
    jmp .finish
.s124_13: minsd  xmm0, xmm1
    jmp .finish
.s124_14: maxsd  xmm0, xmm1
    jmp .finish

.op_125: ; UNALIGNED_MEM_OPS (extra 0..15)
    movdqa [scratch_buf], xmm0
    movdqa [scratch_buf + 16], xmm1
    movzx ecx, word [esi + 14]
    and ecx, 15
    cmp ecx, 0
    je .s125_0
    cmp ecx, 1
    je .s125_1
    cmp ecx, 2
    je .s125_2
    cmp ecx, 3
    je .s125_3
    cmp ecx, 4
    je .s125_4
    cmp ecx, 5
    je .s125_5
    cmp ecx, 6
    je .s125_6
    cmp ecx, 7
    je .s125_7
    cmp ecx, 8
    je .s125_8
    cmp ecx, 9
    je .s125_9
    cmp ecx, 10
    je .s125_10
    cmp ecx, 11
    je .s125_11
    cmp ecx, 12
    je .s125_12
    cmp ecx, 13
    je .s125_13
    cmp ecx, 14
    je .s125_14
    movdqu [scratch_buf + 7], xmm1
    movdqu xmm0, [scratch_buf + 7]
    movdqu [scratch_buf + 1], xmm0
    movdqu xmm1, [scratch_buf + 1]
    jmp .finish
.s125_0:
    movups [scratch_buf + 1], xmm0
    pxor xmm0, xmm0
    movups xmm0, [scratch_buf + 1]
    jmp .finish
.s125_1:
    movupd [scratch_buf + 3], xmm0
    pxor xmm0, xmm0
    movupd xmm0, [scratch_buf + 3]
    jmp .finish
.s125_2:
    movdqu [scratch_buf + 5], xmm0
    pxor xmm0, xmm0
    movdqu xmm0, [scratch_buf + 5]
    jmp .finish
.s125_3:
    movdqu [scratch_buf + 7], xmm1
    movups xmm0, [scratch_buf + 7]
    jmp .finish
.s125_4:
    movss dword [scratch_buf + 1], xmm0
    movss xmm1, dword [scratch_buf + 1]
    jmp .finish
.s125_5:
    movsd qword [scratch_buf + 3], xmm0
    movsd xmm1, qword [scratch_buf + 3]
    jmp .finish
.s125_6:
    movlps qword [scratch_buf + 1], xmm0
    movlps xmm1, qword [scratch_buf + 1]
    jmp .finish
.s125_7:
    movhps qword [scratch_buf + 3], xmm0
    movhps xmm1, qword [scratch_buf + 3]
    jmp .finish
.s125_8:
    movlpd qword [scratch_buf + 5], xmm0
    movlpd xmm1, qword [scratch_buf + 5]
    jmp .finish
.s125_9:
    movhpd qword [scratch_buf + 7], xmm0
    movhpd xmm1, qword [scratch_buf + 7]
    jmp .finish
.s125_10:
    movq qword [scratch_buf + 1], xmm0
    movq xmm1, qword [scratch_buf + 1]
    jmp .finish
.s125_11:
    movd dword [scratch_buf + 3], xmm0
    movd xmm1, dword [scratch_buf + 3]
    jmp .finish
.s125_12:
    movups xmm0, [scratch_buf + 5]
    jmp .finish
.s125_13:
    movdqu [scratch_buf + 3], xmm0
    movlps xmm1, qword [scratch_buf + 3]
    movhps xmm1, qword [scratch_buf + 11]
    jmp .finish
.s125_14:
    movdqu [scratch_buf + 5], xmm0
    movlpd xmm1, qword [scratch_buf + 5]
    movhpd xmm1, qword [scratch_buf + 13]
    jmp .finish

.finish:
    stmxcsr [edi + 12]
    movdqu [edi + 16], xmm0
    movdqu [edi + 32], xmm1
    movzx eax, word [edi + 58]
    test eax, eax
    jnz .epilogue
    fnstsw word [edi + 56]
    fnstcw word [edi + 58]
    jmp .epilogue

.invalid_op:
    mov byte [edi + 60], 255

.epilogue:
    fninit
    mov dword [temp32], 0x1F80
    ldmxcsr [temp32]
    pop ebp
    pop ebx
    ret

align 4
op_jt:
    dd exec_one_case.op_0
    dd exec_one_case.op_1
    dd exec_one_case.op_2
    dd exec_one_case.op_3
    dd exec_one_case.op_4
    dd exec_one_case.op_5
    dd exec_one_case.op_6
    dd exec_one_case.op_7
    dd exec_one_case.op_8
    dd exec_one_case.op_9
    dd exec_one_case.op_10
    dd exec_one_case.op_11
    dd exec_one_case.op_12
    dd exec_one_case.op_13
    dd exec_one_case.op_14
    dd exec_one_case.op_15
    dd exec_one_case.op_16
    dd exec_one_case.op_17
    dd exec_one_case.op_18
    dd exec_one_case.op_19
    dd exec_one_case.op_20
    dd exec_one_case.op_21
    dd exec_one_case.op_22
    dd exec_one_case.op_23
    dd exec_one_case.op_24
    dd exec_one_case.op_25
    dd exec_one_case.op_26
    dd exec_one_case.op_27
    dd exec_one_case.op_28
    dd exec_one_case.op_29
    dd exec_one_case.op_30
    dd exec_one_case.op_31
    dd exec_one_case.op_32
    dd exec_one_case.op_33
    dd exec_one_case.op_34
    dd exec_one_case.op_35
    dd exec_one_case.op_36
    dd exec_one_case.op_37
    dd exec_one_case.op_38
    dd exec_one_case.op_39
    dd exec_one_case.op_40
    dd exec_one_case.op_41
    dd exec_one_case.op_42
    dd exec_one_case.op_43
    dd exec_one_case.op_44
    dd exec_one_case.op_45
    dd exec_one_case.op_46
    dd exec_one_case.op_47
    dd exec_one_case.op_48
    dd exec_one_case.op_49
    dd exec_one_case.op_50
    dd exec_one_case.op_51
    dd exec_one_case.op_52
    dd exec_one_case.op_53
    dd exec_one_case.op_54
    dd exec_one_case.op_55
    dd exec_one_case.op_56
    dd exec_one_case.op_57
    dd exec_one_case.op_58
    dd exec_one_case.op_59
    dd exec_one_case.op_60
    dd exec_one_case.op_61
    dd exec_one_case.op_62
    dd exec_one_case.op_63
    dd exec_one_case.op_64
    dd exec_one_case.op_65
    dd exec_one_case.op_66
    dd exec_one_case.op_67
    dd exec_one_case.op_68
    dd exec_one_case.op_69
    dd exec_one_case.op_70
    dd exec_one_case.op_71
    dd exec_one_case.op_72
    dd exec_one_case.op_73
    dd exec_one_case.op_74
    dd exec_one_case.op_75
    dd exec_one_case.op_76
    dd exec_one_case.op_77
    dd exec_one_case.op_78
    dd exec_one_case.op_79
    dd exec_one_case.op_80
    dd exec_one_case.op_81
    dd exec_one_case.op_82
    dd exec_one_case.op_83
    dd exec_one_case.op_84
    dd exec_one_case.op_85
    dd exec_one_case.op_86
    dd exec_one_case.op_87
    dd exec_one_case.op_88
    dd exec_one_case.op_89
    dd exec_one_case.op_90
    dd exec_one_case.op_91
    dd exec_one_case.op_92
    dd exec_one_case.op_93
    dd exec_one_case.op_94
    dd exec_one_case.op_95
    dd exec_one_case.op_96
    dd exec_one_case.op_97
    dd exec_one_case.op_98
    dd exec_one_case.op_99
    dd exec_one_case.op_100
    dd exec_one_case.op_101
    dd exec_one_case.op_102
    dd exec_one_case.op_103
    dd exec_one_case.op_104
    dd exec_one_case.op_105
    dd exec_one_case.op_106
    dd exec_one_case.op_107
    dd exec_one_case.op_108
    dd exec_one_case.op_109
    dd exec_one_case.op_110
    dd exec_one_case.op_111
    dd exec_one_case.op_112
    dd exec_one_case.op_113
    dd exec_one_case.op_114
    dd exec_one_case.op_115
    dd exec_one_case.op_116
    dd exec_one_case.op_117
    dd exec_one_case.op_118
    dd exec_one_case.op_119
    dd exec_one_case.op_120
    dd exec_one_case.op_121
    dd exec_one_case.op_122
    dd exec_one_case.op_123
    dd exec_one_case.op_124
    dd exec_one_case.op_125

align 16
res_hdr:       db "SSERES01", 0, 0, 0, 0, 0, 0, 0, 0
res_end_magic: db "SSEEND01"
align 4
case_count:    dd 0
case_ptr:      dd 0
align 16
fxsave_buf:    times 512 db 0
align 16
scratch_buf:   times 32 db 0
align 16
scratch8:      times 8 db 0
align 16
temp32:        dd 0
align 16
res_buf:       times 64 db 0
align 16
idt_table:     times 32*8 db 0
idt_desc:
    dw 32*8 - 1
    dd idt_table
