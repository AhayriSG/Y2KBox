; Y2KBox 32-bit Multiboot Unified x87/MMX/SSE/SSE2 Sequence Verification Guest (PR #21).
;
; Reads FPUCaseFileHeader + FPUSeqCase[N] (512B each) passed via QEMU -initrd,
; establishes 32-bit identity paging (0..128 MB Present|RW) plus a disjoint
; 4-page virtual arena at ARENA_VA = 0x40000000:
;   Page 0 (0x40000000): Present | RW        (aligned/unaligned + leading canary)
;   Page 1 (0x40001000): Present | RW        (adjacent page for valid Page 0->1 crossing + trailing canary)
;   Page 2 (0x40002000): Not Present (P=0)   (unmapped guard page -> #PF)
;   Page 3 (0x40003000): Present | RO (R/W=0, enforced in Ring 0 via CR0.WP=1)
;
; Installs 32-bit Protected Mode IDT gates for #GP(13), #PF(14), #MF(16), #XM(19),
; plus catch-all unexpected-exception trap exiting non-zero via isa-debug-exit (0xf4).
;
; Non-contaminating capture order (Requirement #1):
;   1. FXSAVE FIRST  -> captures exact cw_after, sw_after, ftw_after, mxcsr_after,
;                       ST0..ST7/MM0..MM7, XMM0..XMM7 with ZERO side effects on FCW.
;   2. FNSTENV AFTER -> captures full 16-bit Tag Word tw_after ONLY.
;
; Build: nasm -fbin xp/fpuverify/fpu_guest.asm -o fpu_guest.bin
;
; SPDX-License-Identifier: GPL-2.0-or-later

bits 32
org 0x00100000

MB_MAGIC     equ 0x1BADB002
MB_FLAGS     equ 0x00010000      ; AOUT kludge
MB_CHECKSUM  equ -(MB_MAGIC + MB_FLAGS)

ARENA_VA     equ 0x40000000
IDMAP_LIMIT  equ 0x08000000      ; 128 MB identity-mapped low RAM (32 page tables)

; Multiboot header at offset 0 (0x00100000)
; Setting bss_end_addr = _bss_end instructs QEMU hw/i386/multiboot.c to zero BSS
; and place mb_mods + -initrd strictly at/above TARGET_PAGE_ALIGN(_bss_end).
section .text
align 4
mb_header:
    dd MB_MAGIC
    dd MB_FLAGS
    dd MB_CHECKSUM
    dd mb_header                 ; header_addr
    dd mb_header                 ; load_addr
    dd 0                         ; load_end_addr (entire file)
    dd _bss_end                  ; bss_end_addr (reserves all BSS incl. page tables & backing pages)
    dd _start                    ; entry_addr

_start:
    cli
    mov esp, 0x00090000          ; safe 32-bit stack below EBDA

    ; Save Multiboot info pointer (ebx)
    mov [mb_info_ptr], ebx

    ; Validate Multiboot module placement against _bss_end and IDMAP_LIMIT (Requirement #2)
    cmp ebx, IDMAP_LIMIT
    jae .fatal_layout
    mov eax, [ebx + 20]          ; mods_count
    test eax, eax
    jz .fatal_layout
    mov esi, [ebx + 24]          ; multiboot_module_t *
    cmp esi, IDMAP_LIMIT
    jae .fatal_layout
    mov eax, [esi + 0]           ; mod_start
    mov edx, [esi + 4]           ; mod_end
    cmp eax, _bss_end            ; MUST NOT overlap guest code/data/BSS/page-tables!
    jb .fatal_layout
    cmp edx, eax
    jbe .fatal_layout
    cmp edx, IDMAP_LIMIT         ; MUST stay inside 128 MB identity map!
    ja .fatal_layout
    mov [initrd_start], eax
    mov [initrd_end], edx

    ; Pre-fill backing Page 3 (RO page) with 0x3C BEFORE marking it read-only
    mov edi, arena_phys_p3
    mov eax, 0x3C3C3C3C
    mov ecx, 1024
    rep stosd

    ; Zero Page Directory (4096 bytes)
    mov edi, page_dir
    xor eax, eax
    mov ecx, 1024
    rep stosd

    ; Populate 32 identity page tables covering 0x00000000 .. 0x07FFFFFF (Present | RW = 0x03)
    mov edi, page_tables
    mov eax, 0x00000003
    mov ecx, 32 * 1024
.fill_id_pt:
    mov [edi], eax
    add eax, 0x1000
    add edi, 4
    dec ecx
    jnz .fill_id_pt

    ; Link 32 identity page tables into page_dir[0..31]
    xor ecx, ecx
    mov eax, page_tables
    or eax, 0x00000003
.link_id_pd:
    mov [page_dir + ecx * 4], eax
    add eax, 0x1000
    inc ecx
    cmp ecx, 32
    jb .link_id_pd

    ; Build pt_arena (mapped at ARENA_VA = 0x40000000 -> PD entry 256)
    mov edi, pt_arena
    xor eax, eax
    mov ecx, 1024
    rep stosd

    mov eax, arena_phys_p0
    or eax, 0x00000003           ; Page 0: Present | RW
    mov [pt_arena + 0], eax

    mov eax, arena_phys_p1
    or eax, 0x00000003           ; Page 1: Present | RW (adjacent for valid crossing)
    mov [pt_arena + 4], eax

    mov dword [pt_arena + 8], 0  ; Page 2: Not Present (P=0, unmapped guard page)

    mov eax, arena_phys_p3
    or eax, 0x00000001           ; Page 3: Present | Read-Only (R/W=0, enforced by CR0.WP=1)
    mov [pt_arena + 12], eax

    mov eax, pt_arena
    or eax, 0x00000003
    mov [page_dir + 256 * 4], eax

    ; Install 32-bit Protected Mode IDT:
    ; Fill vectors 0..31 with unexpected-trap handler first, then override #GP/#PF/#MF/#XM
    mov ax, cs
    xor ebx, ebx
.fill_idt_unexp:
    mov ecx, isr_unexpected
    mov word [idt_table + ebx * 8 + 0], cx
    mov word [idt_table + ebx * 8 + 2], ax
    mov byte [idt_table + ebx * 8 + 4], 0
    mov byte [idt_table + ebx * 8 + 5], 0x8E
    shr ecx, 16
    mov word [idt_table + ebx * 8 + 6], cx
    inc ebx
    cmp ebx, 32
    jb .fill_idt_unexp

    ; Vector 13 (#GP)
    mov ecx, isr_gp
    mov word [idt_table + 13 * 8 + 0], cx
    mov word [idt_table + 13 * 8 + 2], ax
    mov byte [idt_table + 13 * 8 + 4], 0
    mov byte [idt_table + 13 * 8 + 5], 0x8E
    shr ecx, 16
    mov word [idt_table + 13 * 8 + 6], cx

    ; Vector 14 (#PF)
    mov ecx, isr_pf
    mov word [idt_table + 14 * 8 + 0], cx
    mov word [idt_table + 14 * 8 + 2], ax
    mov byte [idt_table + 14 * 8 + 4], 0
    mov byte [idt_table + 14 * 8 + 5], 0x8E
    shr ecx, 16
    mov word [idt_table + 14 * 8 + 6], cx

    ; Vector 16 (#MF)
    mov ecx, isr_mf
    mov word [idt_table + 16 * 8 + 0], cx
    mov word [idt_table + 16 * 8 + 2], ax
    mov byte [idt_table + 16 * 8 + 4], 0
    mov byte [idt_table + 16 * 8 + 5], 0x8E
    shr ecx, 16
    mov word [idt_table + 16 * 8 + 6], cx

    ; Vector 19 (#XM)
    mov ecx, isr_xm
    mov word [idt_table + 19 * 8 + 0], cx
    mov word [idt_table + 19 * 8 + 2], ax
    mov byte [idt_table + 19 * 8 + 4], 0
    mov byte [idt_table + 19 * 8 + 5], 0x8E
    shr ecx, 16
    mov word [idt_table + 19 * 8 + 6], cx

    lidt [idt_desc]

    ; Load CR3 and enable PG(bit31) | WP(bit16) | NE(bit5) | MP(bit1), clearing EM(bit2) | TS(bit3)
    mov eax, page_dir
    mov cr3, eax
    mov eax, cr0
    and eax, 0xFFFFFFF3
    or  eax, 0x80010022
    mov cr0, eax

    ; Enable SSE/SSE2 FXSAVE/FXRSTOR (OSFXSR=bit9) and #XM (OSXMMEXCPT=bit10)
    mov eax, cr4
    or  eax, 0x00000600
    mov cr4, eax

    ; Verify case file header magic "FPUCAS01"
    mov ebp, [initrd_start]
    cmp dword [ebp + 0], 0x43555046  ; "FPUC"
    jne .fatal_magic
    cmp dword [ebp + 4], 0x31305341  ; "AS01"
    jne .fatal_magic
    mov ecx, [ebp + 8]               ; case count
    mov [case_count], ecx
    lea esi, [ebp + 24]              ; first FPUSeqCase*
    mov [case_ptr], esi

    ; Emit framed result header: "FPURES01", count, 0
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
    mov esi, [case_ptr]
    mov edi, res_buf
    call exec_one_case

    ; Stream 384-byte FPUSeqResult to port 0x402
    mov esi, res_buf
    mov ecx, 384
    mov dx, 0x402
    rep outsb

    add dword [case_ptr], 512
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

.fatal_layout:
    mov dx, 0xf4
    mov al, 10
    out dx, al
    jmp .halt

.fatal_magic:
    mov dx, 0xf4
    mov al, 11
    out dx, al
    jmp .halt

; =============================================================================
; Exception Handlers
; Any exception outside [exec_one_case.exec_begin, exec_one_case.exec_end)
; immediately exits non-zero via port 0xf4!
; =============================================================================
isr_unexpected:
    mov dx, 0xf4
    mov al, 20
    out dx, al
.uh:
    hlt
    jmp .uh

; Vector 13 (#GP) — CPU pushes 4-byte error code
isr_gp:
    push eax
    mov eax, [esp + 8]               ; faulting EIP
    cmp eax, exec_one_case.exec_begin
    jb .unexp_gp
    cmp eax, exec_one_case.exec_end
    jae .unexp_gp
    mov byte [cur_fault_class], 1    ; FPU_FAULT_GP
    mov dword [cur_raw_vec], 13
    mov eax, [esp + 4]               ; error code
    mov dword [cur_raw_err], eax
    mov dword [cur_raw_addr], 0
    mov dword [esp + 8], exec_one_case.fault_recover
    pop eax
    add esp, 4                       ; discard error code
    iretd
.unexp_gp:
    pop eax
    mov dx, 0xf4
    mov al, 13
    out dx, al
.gph:
    hlt
    jmp .gph

; Vector 14 (#PF) — CPU pushes 4-byte error code; CR2 holds faulting linear address
isr_pf:
    push eax
    push edx
    mov eax, [esp + 12]              ; faulting EIP (past eax, edx, err)
    cmp eax, exec_one_case.exec_begin
    jb .unexp_pf
    cmp eax, exec_one_case.exec_end
    jae .unexp_pf

    mov dword [cur_raw_vec], 14
    mov edx, [esp + 8]               ; PF error code
    mov dword [cur_raw_err], edx

    ; Read CR2 and compute offset within ARENA_VA [0x40000000..0x40003FFF]
    mov eax, cr2
    sub eax, ARENA_VA
    cmp eax, 0x4000
    jb .pf_off_ok
    mov eax, 0xFFFFFFFF
.pf_off_ok:
    mov dword [cur_raw_addr], eax

    ; Classify #PF from error code bits: bit0=P (present), bit1=W/R (write)
    test edx, 1
    jnz .pf_present
    test edx, 2
    jnz .pf_np_wr
    mov byte [cur_fault_class], 2    ; FPU_FAULT_PF_NP_READ
    jmp .pf_done
.pf_np_wr:
    mov byte [cur_fault_class], 3    ; FPU_FAULT_PF_NP_WRITE
    jmp .pf_done
.pf_present:
    test edx, 2
    jnz .pf_ro_wr
    mov byte [cur_fault_class], 7    ; FPU_FAULT_OTHER_UNEXPECTED
    jmp .pf_done
.pf_ro_wr:
    mov byte [cur_fault_class], 4    ; FPU_FAULT_PF_RO_WRITE
.pf_done:
    mov dword [esp + 12], exec_one_case.fault_recover
    pop edx
    pop eax
    add esp, 4                       ; discard PF error code
    iretd
.unexp_pf:
    pop edx
    pop eax
    mov dx, 0xf4
    mov al, 14
    out dx, al
.pfh:
    hlt
    jmp .pfh

; Vector 16 (#MF) — NO error code
isr_mf:
    push eax
    mov eax, [esp + 4]
    cmp eax, exec_one_case.exec_begin
    jb .unexp_mf
    cmp eax, exec_one_case.exec_end
    jae .unexp_mf
    mov byte [cur_fault_class], 5    ; FPU_FAULT_MF
    mov dword [cur_raw_vec], 16
    mov dword [cur_raw_err], 0
    mov dword [cur_raw_addr], 0
    mov dword [esp + 4], exec_one_case.fault_recover
    pop eax
    iretd
.unexp_mf:
    pop eax
    mov dx, 0xf4
    mov al, 16
    out dx, al
.mfh:
    hlt
    jmp .mfh

; Vector 19 (#XM) — NO error code
isr_xm:
    push eax
    mov eax, [esp + 4]
    cmp eax, exec_one_case.exec_begin
    jb .unexp_xm
    cmp eax, exec_one_case.exec_end
    jae .unexp_xm
    mov byte [cur_fault_class], 6    ; FPU_FAULT_XM
    mov dword [cur_raw_vec], 19
    mov dword [cur_raw_err], 0
    mov dword [cur_raw_addr], 0
    mov dword [esp + 4], exec_one_case.fault_recover
    pop eax
    iretd
.unexp_xm:
    pop eax
    mov dx, 0xf4
    mov al, 19
    out dx, al
.xmh:
    hlt
    jmp .xmh

; =============================================================================
; exec_one_case
;   esi = const FPUSeqCase *tc
;   edi = FPUSeqResult *res
; =============================================================================
exec_one_case:
    push ebp
    push ebx
    push esi
    push edi

    mov [cur_tc_ptr], esi
    mov [cur_res_ptr], edi

    ; Set clean guest baseline host CW / MXCSR and save them
    fninit
    mov word [saved_host_fcw], 0x037F
    mov dword [saved_host_mxcsr], 0x00001F80
    fldcw word [saved_host_fcw]
    ldmxcsr dword [saved_host_mxcsr]

    ; Zero 384-byte FPUSeqResult (96 dwords)
    push edi
    xor eax, eax
    mov ecx, 96
    rep stosd
    pop edi

    ; Zero runtime state
    mov byte [cur_fault_class], 0
    mov byte [cur_fault_step], 0
    mov dword [cur_raw_vec], 0
    mov dword [cur_raw_err], 0
    mov dword [cur_raw_addr], 0
    mov dword [cur_eflags], 0
    mov dword [cur_btrace], 0
    mov dword [cur_gprout], 0

    ; Copy case_id, category, cw_before, mxcsr_before
    mov eax, [esi + 0]
    mov [edi + 0], eax
    movzx eax, word [esi + 4]
    mov [edi + 4], ax
    movzx eax, word [esi + 16]
    mov [edi + 6], ax
    mov eax, [esi + 20]
    mov [edi + 16], eax

    ; Initialize writable arena regions (ARENA_VA Pages 0 & 1 ONLY; never writes Page 2/3!)
    mov edx, ARENA_VA

    ; Lead canary [0x0000..0x003F] = 0xA5
    push edi
    mov edi, edx
    mov eax, 0xA5A5A5A5
    mov ecx, 16
    rep stosd

    ; Zero Page 0 scratch [0x0040..0x00BF]
    lea edi, [edx + 0x0040]
    xor eax, eax
    mov ecx, 32
    rep stosd

    ; Trail canary P0 [0x00C0..0x00FF] = 0x5A
    lea edi, [edx + 0x00C0]
    mov eax, 0x5A5A5A5A
    mov ecx, 16
    rep stosd

    ; Zero Page 0->1 crossing window [0x0FE0..0x103F]
    lea edi, [edx + 0x0FE0]
    xor eax, eax
    mov ecx, 24
    rep stosd

    ; Trail canary P1 [0x1040..0x107F] = 0x5A
    lea edi, [edx + 0x1040]
    mov eax, 0x5A5A5A5A
    mov ecx, 16
    rep stosd

    ; Zero Page 1->2 edge [0x1FE0..0x1FFF]
    lea edi, [edx + 0x1FE0]
    xor eax, eax
    mov ecx, 8
    rep stosd
    pop edi

    ; Seed tc->mem_128[0..15] into ARENA_VA + mem_offset strictly while offset < 0x2000
    movzx ecx, word [esi + 254]
    cmp ecx, 0x2000
    jae .skip_seed
    mov eax, 0x2000
    sub eax, ecx
    cmp eax, 16
    jbe .seed_ok
    mov eax, 16
.seed_ok:
    add edx, ecx
    xor ecx, ecx
.seed_loop:
    cmp ecx, eax
    jae .skip_seed
    mov bl, [esi + 256 + ecx]
    mov [edx + ecx], bl
    inc ecx
    jmp .seed_loop
.skip_seed:

    ; Zero all 8 physical x87/MMX slots for 100% case-to-case isolation, then fninit
    fninit
    mov ecx, 8
.zero_x87_phys:
    fldz
    dec ecx
    jnz .zero_x87_phys
    fninit
    mov word [tmp_cw], 0x037F
    fldcw word [tmp_cw]

    movzx ecx, byte [esi + 14]
    cmp ecx, 8
    jbe .depth_ok
    mov ecx, 8
.depth_ok:
    test ecx, ecx
    jz .x87_loaded
.load_st_loop:
    dec ecx
    mov eax, ecx
    shl eax, 3
    lea eax, [eax + ecx * 2 + 32]
    fld tword [esi + eax]
    test ecx, ecx
    jnz .load_st_loop
.x87_loaded:
    fnclex

    ; Load all 8 XMM registers (XMM0..XMM7)
    movdqu xmm0, [esi + 112]
    movdqu xmm1, [esi + 128]
    movdqu xmm2, [esi + 144]
    movdqu xmm3, [esi + 160]
    movdqu xmm4, [esi + 176]
    movdqu xmm5, [esi + 192]
    movdqu xmm6, [esi + 208]
    movdqu xmm7, [esi + 224]

    ; Apply initial CW and MXCSR
    fldcw word [esi + 16]
    ldmxcsr dword [esi + 20]

    ; Configure repeat_count (>= 1) and step_count (<= 32)
    movzx eax, word [esi + 8]
    test eax, eax
    jnz .rep_ok
    mov eax, 1
.rep_ok:
    mov [rep_left], eax

    movzx eax, word [esi + 6]
    cmp eax, 32
    jbe .scnt_ok
    mov eax, 32
.scnt_ok:
    mov [step_cnt], eax
    test eax, eax
    jz .capture

; =============================================================================
; Guarded bytecode execution window: [.exec_begin, .exec_end)
; =============================================================================
.exec_begin:
.repeat_loop:
    mov dword [step_idx], 0

.step_loop:
    mov ecx, [step_idx]
    cmp ecx, [step_cnt]
    jae .repeat_next

    mov [cur_fault_step], cl

    ; Fetch 4-byte FPUSeqStep: [esi + 272 + ecx*4]
    mov eax, [esi + 272 + ecx * 4]
    mov ebx, eax
    shr ebx, 16
    movzx ecx, ah                ; ecx = a
    movzx eax, al                ; eax = op
    and ebx, 0xFF                ; ebx = b

    cmp eax, 0
    je .op_nop
    cmp eax, 1
    je .op_fldcw
    cmp eax, 2
    je .op_ldmxcsr
    cmp eax, 3
    je .op_snap_mid
    cmp eax, 4
    je .op_fnclex
    cmp eax, 5
    je .op_fwait
    cmp eax, 6
    je .op_x87_fadd
    cmp eax, 7
    je .op_x87_fsub
    cmp eax, 8
    je .op_x87_fmul
    cmp eax, 9
    je .op_x87_fdiv
    cmp eax, 10
    je .op_x87_unary
    cmp eax, 11
    je .op_x87_stack
    cmp eax, 12
    je .op_x87_mem_ld
    cmp eax, 13
    je .op_x87_mem_st
    cmp eax, 14
    je .op_x87_cmp_br
    cmp eax, 15
    je .op_x87_env_rt
    cmp eax, 16
    je .op_mmx_alu
    cmp eax, 17
    je .op_mmx_xmm_cvt
    cmp eax, 18
    je .op_emms
    cmp eax, 19
    je .op_sse_add
    cmp eax, 20
    je .op_sse_sub
    cmp eax, 21
    je .op_sse_mul
    cmp eax, 22
    je .op_sse_div_sqrt
    cmp eax, 23
    je .op_sse_minmax_cmp
    cmp eax, 24
    je .op_sse_cvt_fp
    cmp eax, 25
    je .op_sse_cvt_gpr
    cmp eax, 26
    je .op_sse_shuf_int
    cmp eax, 27
    je .op_sse_mem_ld
    cmp eax, 28
    je .op_sse_mem_st
    cmp eax, 29
    je .op_sse_x87_bridge
    cmp eax, 30
    je .op_x87_trig
    jmp .step_next

; --- op 0: NOP ---
.op_nop:
    jmp .step_next

; --- op 1: FLDCW_ALT ---
.op_fldcw:
    cmp ecx, 0
    je .fldcw_0
    cmp ecx, 1
    je .fldcw_1
    and ebx, 15
    movzx eax, word [cw_presets + ebx * 2]
    mov [tmp_cw], ax
    fldcw word [tmp_cw]
    jmp .step_next
.fldcw_0:
    fldcw word [esi + 18]
    jmp .step_next
.fldcw_1:
    fldcw word [esi + 16]
    jmp .step_next

; --- op 2: LDMXCSR_ALT ---
.op_ldmxcsr:
    cmp ecx, 0
    je .ldmx_0
    cmp ecx, 1
    je .ldmx_1
    and ebx, 15
    mov eax, [mxcsr_presets + ebx * 4]
    mov [tmp_mxcsr], eax
    ldmxcsr dword [tmp_mxcsr]
    jmp .step_next
.ldmx_0:
    ldmxcsr dword [esi + 24]
    jmp .step_next
.ldmx_1:
    ldmxcsr dword [esi + 20]
    jmp .step_next

; --- op 3: SNAP_MID (non-contaminating: FXSAVE first, FNSTENV for TW, FLDCW restore!) ---
.op_snap_mid:
    fxsave [env_scratch]
    movzx eax, word [env_scratch + 0]
    mov [edi + 28], ax           ; cw_mid
    movzx eax, word [env_scratch + 2]
    mov [edi + 30], ax           ; sw_mid
    mov eax, [env_scratch + 24]
    mov [edi + 20], eax          ; mxcsr_mid
    fnstenv [fnenv_buf]
    movzx eax, word [fnenv_buf + 8]
    mov [edi + 32], ax           ; tw_mid
    fldcw word [env_scratch + 0]
    jmp .step_next

; --- op 4: FNCLEX ---
.op_fnclex:
    fnclex
    jmp .step_next

; --- op 5: FWAIT ---
.op_fwait:
    fwait
    jmp .step_next

; --- op 6: X87_FADD ---
.op_x87_fadd:
    cmp ecx, 0
    je .fadd_0
    cmp ecx, 1
    je .fadd_1
    cmp ecx, 2
    je .fadd_2
    cmp ecx, 3
    je .fadd_3
    cmp ecx, 4
    je .fadd_4
    jmp .step_next
.fadd_0:
    fadd st0, st1
    jmp .step_next
.fadd_1:
    fadd st1, st0
    jmp .step_next
.fadd_2:
    faddp st1, st0
    jmp .step_next
.fadd_3:
    fadd qword [esi + 240]
    jmp .step_next
.fadd_4:
    fadd dword [esi + 248]
    jmp .step_next

; --- op 7: X87_FSUB ---
.op_x87_fsub:
    cmp ecx, 0
    je .fsub_0
    cmp ecx, 1
    je .fsub_1
    cmp ecx, 2
    je .fsub_2
    cmp ecx, 3
    je .fsub_3
    cmp ecx, 4
    je .fsub_4
    cmp ecx, 5
    je .fsub_5
    jmp .step_next
.fsub_0:
    fsub st0, st1
    jmp .step_next
.fsub_1:
    fsub st1, st0
    jmp .step_next
.fsub_2:
    fsubp st1, st0
    jmp .step_next
.fsub_3:
    fsub qword [esi + 240]
    jmp .step_next
.fsub_4:
    fsub dword [esi + 248]
    jmp .step_next
.fsub_5:
    fsubrp st1, st0
    jmp .step_next

; --- op 8: X87_FMUL ---
.op_x87_fmul:
    cmp ecx, 0
    je .fmul_0
    cmp ecx, 1
    je .fmul_1
    cmp ecx, 2
    je .fmul_2
    cmp ecx, 3
    je .fmul_3
    cmp ecx, 4
    je .fmul_4
    jmp .step_next
.fmul_0:
    fmul st0, st1
    jmp .step_next
.fmul_1:
    fmul st1, st0
    jmp .step_next
.fmul_2:
    fmulp st1, st0
    jmp .step_next
.fmul_3:
    fmul qword [esi + 240]
    jmp .step_next
.fmul_4:
    fmul dword [esi + 248]
    jmp .step_next

; --- op 9: X87_FDIV ---
.op_x87_fdiv:
    cmp ecx, 0
    je .fdiv_0
    cmp ecx, 1
    je .fdiv_1
    cmp ecx, 2
    je .fdiv_2
    cmp ecx, 3
    je .fdiv_3
    cmp ecx, 4
    je .fdiv_4
    cmp ecx, 5
    je .fdiv_5
    jmp .step_next
.fdiv_0:
    fdiv st0, st1
    jmp .step_next
.fdiv_1:
    fdiv st1, st0
    jmp .step_next
.fdiv_2:
    fdivp st1, st0
    jmp .step_next
.fdiv_3:
    fdiv qword [esi + 240]
    jmp .step_next
.fdiv_4:
    fdiv dword [esi + 248]
    jmp .step_next
.fdiv_5:
    fdivrp st1, st0
    jmp .step_next

; --- op 10: X87_UNARY ---
.op_x87_unary:
    cmp ecx, 0
    je .un_0
    cmp ecx, 1
    je .un_1
    cmp ecx, 2
    je .un_2
    cmp ecx, 3
    je .un_3
    cmp ecx, 4
    je .un_4
    cmp ecx, 5
    je .un_5
    cmp ecx, 6
    je .un_6
    cmp ecx, 7
    je .un_7
    jmp .step_next
.un_0:
    fsqrt
    jmp .step_next
.un_1:
    fchs
    jmp .step_next
.un_2:
    fabs
    jmp .step_next
.un_3:
    frndint
    jmp .step_next
.un_4:
    fscale
    jmp .step_next
.un_5:
    fprem
    jmp .step_next
.un_6:
    fsin
    jmp .step_next
.un_7:
    fcos
    jmp .step_next

; --- op 11: X87_STACK ---
.op_x87_stack:
    cmp ecx, 0
    je .stk_0
    cmp ecx, 1
    je .stk_1
    cmp ecx, 2
    je .stk_2
    cmp ecx, 3
    je .stk_3
    cmp ecx, 4
    je .stk_4
    cmp ecx, 5
    je .stk_5
    cmp ecx, 6
    je .stk_6
    cmp ecx, 7
    je .stk_7
    cmp ecx, 8
    je .stk_8
    cmp ecx, 9
    je .stk_9
    cmp ecx, 10
    je .stk_10
    cmp ecx, 11
    je .stk_11
    jmp .step_next
.stk_0:
    fxch st1
    jmp .step_next
.stk_1:
    fxch st2
    jmp .step_next
.stk_2:
    fld st0
    jmp .step_next
.stk_3:
    fld st1
    jmp .step_next
.stk_4:
    fst st1
    jmp .step_next
.stk_5:
    fstp st0
    jmp .step_next
.stk_6:
    ffree st0
    jmp .step_next
.stk_7:
    fincstp
    jmp .step_next
.stk_8:
    fdecstp
    jmp .step_next
.stk_9:
    fld1
    jmp .step_next
.stk_10:
    fldz
    jmp .step_next
.stk_11:
    fxch st4
    jmp .step_next

; --- op 12: X87_MEM_LD ---
.op_x87_mem_ld:
    movzx eax, word [esi + 254]
    add eax, ebx
    and eax, 0x3FFF
    lea edx, [eax + ARENA_VA]
    cmp ecx, 0
    je .xmld_0
    cmp ecx, 1
    je .xmld_1
    cmp ecx, 2
    je .xmld_2
    cmp ecx, 3
    je .xmld_3
    cmp ecx, 4
    je .xmld_4
    cmp ecx, 5
    je .xmld_5
    jmp .step_next
.xmld_0:
    fld dword [edx]
    jmp .step_next
.xmld_1:
    fld qword [edx]
    jmp .step_next
.xmld_2:
    fld tword [edx]
    jmp .step_next
.xmld_3:
    fild word [edx]
    jmp .step_next
.xmld_4:
    fild dword [edx]
    jmp .step_next
.xmld_5:
    fild qword [edx]
    jmp .step_next

; --- op 13: X87_MEM_ST ---
.op_x87_mem_st:
    movzx eax, word [esi + 254]
    add eax, ebx
    and eax, 0x3FFF
    lea edx, [eax + ARENA_VA]
    cmp ecx, 0
    je .xmst_0
    cmp ecx, 1
    je .xmst_1
    cmp ecx, 2
    je .xmst_2
    cmp ecx, 3
    je .xmst_3
    cmp ecx, 4
    je .xmst_4
    cmp ecx, 5
    je .xmst_5
    cmp ecx, 6
    je .xmst_6
    cmp ecx, 7
    je .xmst_7
    cmp ecx, 8
    je .xmst_8
    cmp ecx, 9
    je .xmst_9
    jmp .step_next
.xmst_0:
    fst dword [edx]
    jmp .step_next
.xmst_1:
    fstp dword [edx]
    jmp .step_next
.xmst_2:
    fst qword [edx]
    jmp .step_next
.xmst_3:
    fstp qword [edx]
    jmp .step_next
.xmst_4:
    fstp tword [edx]
    jmp .step_next
.xmst_5:
    fist word [edx]
    jmp .step_next
.xmst_6:
    fistp word [edx]
    jmp .step_next
.xmst_7:
    fist dword [edx]
    jmp .step_next
.xmst_8:
    fistp dword [edx]
    jmp .step_next
.xmst_9:
    fistp qword [edx]
    jmp .step_next

; --- op 14: X87_CMP_BR ---
.op_x87_cmp_br:
    cmp ecx, 0
    je .cmp_0
    cmp ecx, 1
    je .cmp_1
    cmp ecx, 2
    je .cmp_2
    cmp ecx, 3
    je .cmp_3
    cmp ecx, 4
    je .cmp_4
    cmp ecx, 5
    je .cmp_5
    jmp .step_next
.cmp_0:
    fcomi st0, st1
    jmp .cmp_cap
.cmp_1:
    fucomi st0, st1
    jmp .cmp_cap
.cmp_2:
    fcomip st0, st1
    jmp .cmp_cap
.cmp_3:
    fucomip st0, st1
    jmp .cmp_cap
.cmp_4:
    fcom st1
    fnstsw ax
    sahf
    jmp .cmp_cap
.cmp_5:
    ftst
    fnstsw ax
    sahf
    jmp .cmp_cap

.cmp_cap:
    mov edx, 0
    ja .cc_ja
    jmp .cc_jb_chk
.cc_ja:
    lea edx, [edx + 1]
.cc_jb_chk:
    jb .cc_jb
    jmp .cc_je_chk
.cc_jb:
    lea edx, [edx + 2]
.cc_je_chk:
    je .cc_je
    jmp .cc_jp_chk
.cc_je:
    lea edx, [edx + 4]
.cc_jp_chk:
    jp .cc_jp
    jmp .cc_done
.cc_jp:
    lea edx, [edx + 8]
.cc_done:
    pushfd
    pop eax
    and eax, 0x45
    mov [cur_eflags], eax
    mov ecx, [cur_btrace]
    shl ecx, 4
    or ecx, edx
    mov [cur_btrace], ecx
    test ebx, 1
    jz .step_next
    mov ecx, [cur_gprout]
    shl ecx, 2
    test edx, 8
    jnz .br_set
    test edx, 2
    jz .br_eq
    or ecx, 1
    jmp .br_set
.br_eq:
    test edx, 4
    jz .br_gt
    or ecx, 2
    jmp .br_set
.br_gt:
    or ecx, 3
.br_set:
    mov [cur_gprout], ecx
    jmp .step_next

; --- op 15: X87_ENV_RT ---
.op_x87_env_rt:
    cmp ecx, 0
    je .env_0
    cmp ecx, 1
    je .env_1
    cmp ecx, 2
    je .env_2
    jmp .step_next
.env_0:
    fnstenv [env_scratch]
    mov word [tmp_cw], 0x0F7F
    fldcw word [tmp_cw]
    fnclex
    fldenv [env_scratch]
    jmp .step_next
.env_1:
    fnsave [env_scratch]
    fld1
    fld1
    faddp st1, st0
    frstor [env_scratch]
    jmp .step_next
.env_2:
    fxsave [env_scratch]
    xorps xmm0, xmm0
    fninit
    fld1
    fxrstor [env_scratch]
    jmp .step_next

; --- op 16: MMX_ALU ---
.op_mmx_alu:
    movzx eax, word [esi + 254]
    add eax, ebx
    and eax, 0x3FFF
    lea edx, [eax + ARENA_VA]
    cmp ecx, 0
    je .mmx_0
    cmp ecx, 1
    je .mmx_1
    cmp ecx, 2
    je .mmx_2
    cmp ecx, 3
    je .mmx_3
    cmp ecx, 4
    je .mmx_4
    cmp ecx, 5
    je .mmx_5
    cmp ecx, 6
    je .mmx_6
    cmp ecx, 7
    je .mmx_7
    cmp ecx, 8
    je .mmx_8
    cmp ecx, 9
    je .mmx_9
    cmp ecx, 10
    je .mmx_10
    cmp ecx, 11
    je .mmx_11
    cmp ecx, 12
    je .mmx_12
    cmp ecx, 13
    je .mmx_13
    cmp ecx, 14
    je .mmx_14
    cmp ecx, 15
    je .mmx_15
    cmp ecx, 16
    je .mmx_16
    cmp ecx, 17
    je .mmx_17
    cmp ecx, 18
    je .mmx_18
    cmp ecx, 19
    je .mmx_19
    cmp ecx, 20
    je .mmx_20
    cmp ecx, 21
    je .mmx_21
    jmp .step_next
.mmx_0:
    paddd mm0, mm1
    jmp .step_next
.mmx_1:
    psubd mm2, mm3
    jmp .step_next
.mmx_2:
    pmullw mm4, mm5
    jmp .step_next
.mmx_3:
    pxor mm6, mm7
    jmp .step_next
.mmx_4:
    movq mm0, [edx]
    jmp .step_next
.mmx_5:
    movq [edx], mm0
    jmp .step_next
.mmx_6:
    movq mm1, [esi + 240]
    jmp .step_next
.mmx_7:
    movq mm0, [esi + 240]
    movq mm4, mm0
    paddd mm0, mm1
    jmp .step_next
.mmx_8:
    movntq [edx], mm0
    sfence
    jmp .step_next
.mmx_9:
    movd [edx], mm0
    jmp .step_next
.mmx_10:
    movd mm3, [edx]
    jmp .step_next
.mmx_11:
    pinsrw mm5, word [edx], 1
    jmp .step_next
.mmx_12:
    pmulhw mm0, mm1
    jmp .step_next
.mmx_13:
    pmulhuw mm2, mm3
    jmp .step_next
.mmx_14:
    pmaddwd mm4, mm5
    jmp .step_next
.mmx_15:
    packuswb mm0, mm2
    jmp .step_next
.mmx_16:
    pshufw mm3, mm1, 0x39
    jmp .step_next
.mmx_17:
    punpcklbw mm0, dword [edx]
    jmp .step_next
.mmx_18:
    punpcklwd mm0, dword [edx]
    jmp .step_next
.mmx_19:
    punpckldq mm0, dword [edx]
    jmp .step_next
.mmx_20:
    psraw mm0, 3
    psrad mm2, 5
    jmp .step_next
.mmx_21:
    pmovmskb eax, mm0
    movd mm6, eax
    jmp .step_next

; --- op 17: MMX_XMM_CVT ---
.op_mmx_xmm_cvt:
    cmp ecx, 0
    je .mxc_0
    cmp ecx, 1
    je .mxc_1
    cmp ecx, 2
    je .mxc_2
    cmp ecx, 3
    je .mxc_3
    cmp ecx, 4
    je .mxc_4
    cmp ecx, 5
    je .mxc_5
    cmp ecx, 6
    je .mxc_6
    cmp ecx, 7
    je .mxc_7
    jmp .step_next
.mxc_0:
    cvtpi2ps xmm0, mm0
    jmp .step_next
.mxc_1:
    cvtps2pi mm0, xmm0
    jmp .step_next
.mxc_2:
    cvttps2pi mm1, xmm0
    jmp .step_next
.mxc_3:
    cvtpi2pd xmm1, mm0
    jmp .step_next
.mxc_4:
    cvtpd2pi mm0, xmm1
    jmp .step_next
.mxc_5:
    cvttpd2pi mm1, xmm1
    jmp .step_next
.mxc_6:
    movq2dq xmm2, mm0
    jmp .step_next
.mxc_7:
    movdq2q mm2, xmm2
    jmp .step_next

; --- op 18: EMMS ---
.op_emms:
    emms
    jmp .step_next

; --- op 19: SSE_ADD ---
.op_sse_add:
    cmp ecx, 0
    je .sadd_0
    cmp ecx, 1
    je .sadd_1
    cmp ecx, 2
    je .sadd_2
    cmp ecx, 3
    je .sadd_3
    cmp ecx, 4
    je .sadd_4
    cmp ecx, 5
    je .sadd_5
    cmp ecx, 6
    je .sadd_6
    cmp ecx, 7
    je .sadd_7
    jmp .step_next
.sadd_0:
    addps xmm0, xmm1
    jmp .step_next
.sadd_1:
    addss xmm0, xmm1
    jmp .step_next
.sadd_2:
    addpd xmm0, xmm1
    jmp .step_next
.sadd_3:
    addsd xmm0, xmm1
    jmp .step_next
.sadd_4:
    addps xmm2, xmm3
    jmp .step_next
.sadd_5:
    addpd xmm4, xmm5
    jmp .step_next
.sadd_6:
    addss xmm6, xmm7
    jmp .step_next
.sadd_7:
    addsd xmm6, xmm7
    jmp .step_next

; --- op 20: SSE_SUB ---
.op_sse_sub:
    cmp ecx, 0
    je .ssub_0
    cmp ecx, 1
    je .ssub_1
    cmp ecx, 2
    je .ssub_2
    cmp ecx, 3
    je .ssub_3
    cmp ecx, 4
    je .ssub_4
    cmp ecx, 5
    je .ssub_5
    cmp ecx, 6
    je .ssub_6
    cmp ecx, 7
    je .ssub_7
    jmp .step_next
.ssub_0:
    subps xmm0, xmm1
    jmp .step_next
.ssub_1:
    subss xmm0, xmm1
    jmp .step_next
.ssub_2:
    subpd xmm0, xmm1
    jmp .step_next
.ssub_3:
    subsd xmm0, xmm1
    jmp .step_next
.ssub_4:
    subps xmm2, xmm3
    jmp .step_next
.ssub_5:
    subpd xmm4, xmm5
    jmp .step_next
.ssub_6:
    subss xmm6, xmm7
    jmp .step_next
.ssub_7:
    subsd xmm6, xmm7
    jmp .step_next

; --- op 21: SSE_MUL ---
.op_sse_mul:
    cmp ecx, 0
    je .smul_0
    cmp ecx, 1
    je .smul_1
    cmp ecx, 2
    je .smul_2
    cmp ecx, 3
    je .smul_3
    cmp ecx, 4
    je .smul_4
    cmp ecx, 5
    je .smul_5
    cmp ecx, 6
    je .smul_6
    cmp ecx, 7
    je .smul_7
    jmp .step_next
.smul_0:
    mulps xmm0, xmm1
    jmp .step_next
.smul_1:
    mulss xmm0, xmm1
    jmp .step_next
.smul_2:
    mulpd xmm0, xmm1
    jmp .step_next
.smul_3:
    mulsd xmm0, xmm1
    jmp .step_next
.smul_4:
    mulps xmm2, xmm3
    jmp .step_next
.smul_5:
    mulpd xmm4, xmm5
    jmp .step_next
.smul_6:
    mulss xmm6, xmm7
    jmp .step_next
.smul_7:
    mulsd xmm6, xmm7
    jmp .step_next

; --- op 22: SSE_DIV_SQRT ---
.op_sse_div_sqrt:
    cmp ecx, 0
    je .sds_0
    cmp ecx, 1
    je .sds_1
    cmp ecx, 2
    je .sds_2
    cmp ecx, 3
    je .sds_3
    cmp ecx, 4
    je .sds_4
    cmp ecx, 5
    je .sds_5
    cmp ecx, 6
    je .sds_6
    cmp ecx, 7
    je .sds_7
    jmp .step_next
.sds_0:
    divps xmm0, xmm1
    jmp .step_next
.sds_1:
    divss xmm0, xmm1
    jmp .step_next
.sds_2:
    divpd xmm0, xmm1
    jmp .step_next
.sds_3:
    divsd xmm0, xmm1
    jmp .step_next
.sds_4:
    sqrtps xmm0, xmm0
    jmp .step_next
.sds_5:
    sqrtss xmm0, xmm0
    jmp .step_next
.sds_6:
    sqrtpd xmm0, xmm0
    jmp .step_next
.sds_7:
    sqrtsd xmm0, xmm0
    jmp .step_next

; --- op 23: SSE_MINMAX_CMP ---
.op_sse_minmax_cmp:
    cmp ecx, 0
    je .smm_0
    cmp ecx, 1
    je .smm_1
    cmp ecx, 2
    je .smm_2
    cmp ecx, 3
    je .smm_3
    cmp ecx, 4
    je .smm_4
    cmp ecx, 5
    je .smm_5
    cmp ecx, 6
    je .smm_6
    cmp ecx, 7
    je .smm_7
    jmp .step_next
.smm_0:
    minps xmm0, xmm1
    jmp .step_next
.smm_1:
    maxps xmm0, xmm1
    jmp .step_next
.smm_2:
    minpd xmm0, xmm1
    jmp .step_next
.smm_3:
    maxpd xmm0, xmm1
    jmp .step_next
.smm_4:
    comiss xmm0, xmm1
    jmp .cmp_cap
.smm_5:
    ucomiss xmm0, xmm1
    jmp .cmp_cap
.smm_6:
    comisd xmm0, xmm1
    jmp .cmp_cap
.smm_7:
    ucomisd xmm0, xmm1
    jmp .cmp_cap

; --- op 24: SSE_CVT_FP ---
.op_sse_cvt_fp:
    cmp ecx, 0
    je .scf_0
    cmp ecx, 1
    je .scf_1
    cmp ecx, 2
    je .scf_2
    cmp ecx, 3
    je .scf_3
    cmp ecx, 4
    je .scf_4
    cmp ecx, 5
    je .scf_5
    cmp ecx, 6
    je .scf_6
    cmp ecx, 7
    je .scf_7
    cmp ecx, 8
    je .scf_8
    cmp ecx, 9
    je .scf_9
    jmp .step_next
.scf_0:
    cvtps2pd xmm2, xmm0
    jmp .step_next
.scf_1:
    cvtpd2ps xmm3, xmm2
    jmp .step_next
.scf_2:
    cvtss2sd xmm4, xmm0
    jmp .step_next
.scf_3:
    cvtsd2ss xmm5, xmm4
    jmp .step_next
.scf_4:
    cvtdq2ps xmm0, xmm2
    jmp .step_next
.scf_5:
    cvtps2dq xmm2, xmm0
    jmp .step_next
.scf_6:
    cvttps2dq xmm3, xmm0
    jmp .step_next
.scf_7:
    cvtdq2pd xmm4, xmm2
    jmp .step_next
.scf_8:
    cvtpd2dq xmm2, xmm4
    jmp .step_next
.scf_9:
    cvttpd2dq xmm3, xmm4
    jmp .step_next

; --- op 25: SSE_CVT_GPR ---
.op_sse_cvt_gpr:
    cmp ecx, 0
    je .scg_0
    cmp ecx, 1
    je .scg_1
    cmp ecx, 2
    je .scg_2
    cmp ecx, 3
    je .scg_3
    cmp ecx, 4
    je .scg_4
    cmp ecx, 5
    je .scg_5
    jmp .step_next
.scg_0:
    cvtss2si eax, xmm0
    mov [cur_gprout], eax
    jmp .step_next
.scg_1:
    cvttss2si eax, xmm0
    mov [cur_gprout], eax
    jmp .step_next
.scg_2:
    cvtsd2si eax, xmm0
    mov [cur_gprout], eax
    jmp .step_next
.scg_3:
    cvttsd2si eax, xmm0
    mov [cur_gprout], eax
    jmp .step_next
.scg_4:
    cvtsi2ss xmm0, dword [esi + 28]
    jmp .step_next
.scg_5:
    cvtsi2sd xmm0, dword [esi + 28]
    jmp .step_next

; --- op 26: SSE_SHUF_INT ---
.op_sse_shuf_int:
    cmp ecx, 0
    je .ssi_0
    cmp ecx, 1
    je .ssi_1
    cmp ecx, 2
    je .ssi_2
    cmp ecx, 3
    je .ssi_3
    cmp ecx, 4
    je .ssi_4
    cmp ecx, 5
    je .ssi_5
    cmp ecx, 6
    je .ssi_6
    cmp ecx, 7
    je .ssi_7
    cmp ecx, 8
    je .ssi_8
    cmp ecx, 9
    je .ssi_9
    cmp ecx, 10
    je .ssi_10
    cmp ecx, 11
    je .ssi_11
    jmp .step_next
.ssi_0:
    shufps xmm0, xmm1, 0x4E
    jmp .step_next
.ssi_1:
    shufpd xmm0, xmm1, 0x01
    jmp .step_next
.ssi_2:
    pshufd xmm2, xmm3, 0x1B
    jmp .step_next
.ssi_3:
    paddd xmm4, xmm5
    jmp .step_next
.ssi_4:
    xorps xmm0, xmm1
    jmp .step_next
.ssi_5:
    movaps xmm6, xmm0
    jmp .step_next
.ssi_6:
    movaps xmm7, xmm1
    jmp .step_next
.ssi_7:
    movaps xmm0, xmm6
    jmp .step_next
.ssi_8:
    paddd xmm0, xmm4
    psubd xmm1, xmm5
    pxor  xmm2, xmm6
    paddw xmm3, xmm7
    pshufd xmm4, xmm0, 0x1B
    pshufd xmm5, xmm1, 0x4E
    paddq xmm6, xmm2
    psubq xmm7, xmm3
    jmp .step_next
.ssi_9:
    addps xmm0, xmm4
    mulps xmm1, xmm5
    subps xmm2, xmm6
    addps xmm3, xmm7
    shufps xmm4, xmm2, 0x8D
    shufps xmm5, xmm3, 0x27
    addps xmm6, xmm0
    mulps xmm7, xmm1
    jmp .step_next
.ssi_10:
    shufps xmm0, xmm7, 0xE4
    shufpd xmm1, xmm6, 0x01
    pshufd xmm2, xmm5, 0x39
    pshufd xmm3, xmm4, 0xC6
    xorps xmm4, xmm0
    xorps xmm5, xmm1
    paddd xmm6, xmm2
    psubd xmm7, xmm3
    jmp .step_next
.ssi_11:
    punpckldq xmm0, xmm4
    punpckhdq xmm1, xmm5
    packssdw  xmm2, xmm6
    packuswb  xmm3, xmm7
    movdqa    xmm4, xmm0
    movdqa    xmm5, xmm1
    pxor      xmm6, xmm2
    por       xmm7, xmm3
    jmp .step_next

; --- op 27: SSE_MEM_LD ---
.op_sse_mem_ld:
    movzx eax, word [esi + 254]
    add eax, ebx
    and eax, 0x3FFF
    lea edx, [eax + ARENA_VA]
    cmp ecx, 0
    je .smld_0
    cmp ecx, 1
    je .smld_1
    cmp ecx, 2
    je .smld_2
    cmp ecx, 3
    je .smld_3
    cmp ecx, 4
    je .smld_4
    cmp ecx, 5
    je .smld_5
    cmp ecx, 6
    je .smld_6
    cmp ecx, 7
    je .smld_7
    jmp .step_next
.smld_0:
    movaps xmm0, [edx]
    jmp .step_next
.smld_1:
    movups xmm0, [edx]
    jmp .step_next
.smld_2:
    movapd xmm1, [edx]
    jmp .step_next
.smld_3:
    movupd xmm1, [edx]
    jmp .step_next
.smld_4:
    movdqa xmm2, [edx]
    jmp .step_next
.smld_5:
    movdqu xmm2, [edx]
    jmp .step_next
.smld_6:
    movss xmm0, dword [edx]
    jmp .step_next
.smld_7:
    movsd xmm0, qword [edx]
    jmp .step_next

; --- op 28: SSE_MEM_ST ---
.op_sse_mem_st:
    movzx eax, word [esi + 254]
    add eax, ebx
    and eax, 0x3FFF
    lea edx, [eax + ARENA_VA]
    cmp ecx, 0
    je .smst_0
    cmp ecx, 1
    je .smst_1
    cmp ecx, 2
    je .smst_2
    cmp ecx, 3
    je .smst_3
    cmp ecx, 4
    je .smst_4
    cmp ecx, 5
    je .smst_5
    cmp ecx, 6
    je .smst_6
    cmp ecx, 7
    je .smst_7
    cmp ecx, 8
    je .smst_8
    cmp ecx, 9
    je .smst_9
    jmp .step_next
.smst_0:
    movaps [edx], xmm0
    jmp .step_next
.smst_1:
    movups [edx], xmm0
    jmp .step_next
.smst_2:
    movapd [edx], xmm1
    jmp .step_next
.smst_3:
    movupd [edx], xmm1
    jmp .step_next
.smst_4:
    movdqa [edx], xmm2
    jmp .step_next
.smst_5:
    movdqu [edx], xmm2
    jmp .step_next
.smst_6:
    movss dword [edx], xmm0
    jmp .step_next
.smst_7:
    movsd qword [edx], xmm0
    jmp .step_next
.smst_8:
    movntps [edx], xmm0
    sfence
    jmp .step_next
.smst_9:
    movntdq [edx], xmm2
    sfence
    jmp .step_next

; --- op 29: SSE_X87_BRIDGE ---
.op_sse_x87_bridge:
    cmp ecx, 0
    je .brg_0
    cmp ecx, 1
    je .brg_1
    cmp ecx, 2
    je .brg_2
    cmp ecx, 3
    je .brg_3
    jmp .step_next
.brg_0:
    fst dword [bridge_buf]
    movss xmm0, dword [bridge_buf]
    jmp .step_next
.brg_1:
    fst qword [bridge_buf]
    movsd xmm0, qword [bridge_buf]
    jmp .step_next
.brg_2:
    movss dword [bridge_buf], xmm0
    fld dword [bridge_buf]
    jmp .step_next
.brg_3:
    movsd qword [bridge_buf], xmm0
    fld qword [bridge_buf]
    jmp .step_next

; --- op 30: X87_TRIG ---
.op_x87_trig:
    cmp ecx, 0
    je .trig_0
    cmp ecx, 1
    je .trig_1
    cmp ecx, 2
    je .trig_2
    cmp ecx, 3
    je .trig_3
    jmp .step_next
.trig_0:
    fsin
    jmp .step_next
.trig_1:
    fcos
    jmp .step_next
.trig_2:
    fsincos
    jmp .step_next
.trig_3:
    fptan
    jmp .step_next

.step_next:
    inc dword [step_idx]
    jmp .step_loop

.repeat_next:
    dec dword [rep_left]
    jnz .repeat_loop

.exec_end:
    jmp .capture

.fault_recover:
    mov esi, [cur_tc_ptr]
    mov edi, [cur_res_ptr]

; =============================================================================
; Non-contaminating capture: FXSAVE FIRST, FNSTENV AFTER!
; =============================================================================
.capture:
    fxsave [fxsave_buf]
    fnstenv [fnenv_buf]

    movzx eax, word [fxsave_buf + 0]
    mov [edi + 8], ax            ; cw_after
    movzx eax, word [fxsave_buf + 2]
    mov [edi + 10], ax           ; sw_after
    shr eax, 11
    and eax, 7
    mov [edi + 15], al           ; top_after
    movzx eax, byte [fxsave_buf + 4]
    mov [edi + 14], al           ; ftw_after
    mov eax, [fxsave_buf + 24]
    mov [edi + 24], eax          ; mxcsr_after

    movzx eax, word [fnenv_buf + 8]
    mov [edi + 12], ax           ; tw_after

    mov eax, [cur_eflags]
    mov [edi + 34], ax
    mov eax, [cur_btrace]
    mov [edi + 36], eax
    mov eax, [cur_gprout]
    mov [edi + 40], eax

    movzx eax, byte [cur_fault_class]
    mov [edi + 44], al
    test eax, eax
    jz .no_fault_meta
    movzx eax, byte [cur_fault_step]
    mov [edi + 45], al
    mov eax, [cur_raw_vec]
    mov [edi + 48], eax
    mov eax, [cur_raw_err]
    mov [edi + 52], eax
    mov eax, [cur_raw_addr]
    mov [edi + 56], eax
.no_fault_meta:
    mov byte [edi + 60], 0       ; FPU_ORIGIN_GUEST_QEMU

    ; Copy ST0..ST7 (8 x 10B)
    xor ecx, ecx
.copy_st:
    mov eax, ecx
    shl eax, 4
    lea ebx, [fxsave_buf + 32 + eax]
    mov eax, ecx
    shl eax, 3
    lea eax, [eax + ecx * 2 + 64]
    lea edx, [edi + eax]
    mov eax, [ebx + 0]
    mov [edx + 0], eax
    mov eax, [ebx + 4]
    mov [edx + 4], eax
    movzx eax, word [ebx + 8]
    mov [edx + 8], ax
    inc ecx
    cmp ecx, 8
    jb .copy_st

    ; Copy XMM0..XMM7 (32 dwords)
    xor ecx, ecx
.copy_xmm:
    mov eax, [fxsave_buf + 160 + ecx * 4]
    mov [edi + 144 + ecx * 4], eax
    inc ecx
    cmp ecx, 32
    jb .copy_xmm

    ; Verify canaries (never touches Page 2!)
    mov edx, ARENA_VA
    xor ebx, ebx

    ; Bit 0: Lead canary [0x0000..0x003F] == 0xA5
    mov ecx, 16
    mov eax, edx
.chk_lead:
    cmp dword [eax], 0xA5A5A5A5
    jne .lead_fail
    add eax, 4
    dec ecx
    jnz .chk_lead
    or ebx, 1
.lead_fail:

    ; Bit 1: Trail canaries [0x00C0..0x00FF] and [0x1040..0x107F] == 0x5A
    mov ecx, 16
    lea eax, [edx + 0x00C0]
.chk_tr0:
    cmp dword [eax], 0x5A5A5A5A
    jne .trail_fail
    add eax, 4
    dec ecx
    jnz .chk_tr0
    mov ecx, 16
    lea eax, [edx + 0x1040]
.chk_tr1:
    cmp dword [eax], 0x5A5A5A5A
    jne .trail_fail
    add eax, 4
    dec ecx
    jnz .chk_tr1
    or ebx, 2
.trail_fail:

    ; Bit 2: Read-Only Page 3 [0x3000..0x303F] == 0x3C
    mov ecx, 16
    lea eax, [edx + 0x3000]
.chk_ro:
    cmp dword [eax], 0x3C3C3C3C
    jne .ro_fail
    add eax, 4
    dec ecx
    jnz .chk_ro
    or ebx, 4
.ro_fail:
    mov [edi + 46], bl

    ; Copy 64-byte mem_out snapshot from RW Page 0 or Page 0->1 crossing window
    movzx eax, word [esi + 254]
    cmp eax, 0x0FC0
    jb .mem_p0
    cmp eax, 0x103F
    ja .mem_p0
    lea ebx, [edx + 0x0FE0]
    jmp .copy_mem
.mem_p0:
    lea ebx, [edx + 0x0040]
.copy_mem:
    xor ecx, ecx
.copy_mem_loop:
    mov eax, [ebx + ecx * 4]
    mov [edi + 272 + ecx * 4], eax
    inc ecx
    cmp ecx, 16
    jb .copy_mem_loop

    ; Restore clean baseline FPU/SSE control state and verify cleanliness
    fninit
    fldcw word [saved_host_fcw]
    ldmxcsr dword [saved_host_mxcsr]
    xor ebx, ebx
    fnstcw word [tmp_cw]
    movzx eax, word [tmp_cw]
    movzx ecx, word [saved_host_fcw]
    cmp eax, ecx
    jne .cw_dirty
    or ebx, 1
.cw_dirty:
    stmxcsr dword [tmp_mxcsr]
    mov eax, [tmp_mxcsr]
    cmp eax, [saved_host_mxcsr]
    jne .mx_dirty
    or ebx, 2
.mx_dirty:
    mov [edi + 47], bl

    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

; =============================================================================
; Initialized data
; =============================================================================
section .data
align 4
res_hdr:
    db "FPURES01"
    dd 0
    dd 0
res_end_magic:
    db "FPUEND01"

align 4
idt_desc:
    dw 256 * 8 - 1
    dd idt_table

align 4
cw_presets:
    dw 0x037F, 0x077F, 0x0B7F, 0x0F7F
    dw 0x027F, 0x067F, 0x0A7F, 0x0E7F
    dw 0x007F, 0x047F, 0x087F, 0x0C7F
    dw 0x037E, 0x037B, 0x0377, 0x035F

align 4
mxcsr_presets:
    dd 0x00001F80, 0x00003F80, 0x00005F80, 0x00007F80
    dd 0x00009F80, 0x00001FC0, 0x00009FC0, 0x0000BF80
    dd 0x0000DF80, 0x0000FF80, 0x00003FC0, 0x00005FC0
    dd 0x00001F00, 0x00001D80, 0x00001B80, 0x00011F80

; =============================================================================
; Uninitialized BSS (reserved via Multiboot bss_end_addr = _bss_end)
; =============================================================================
section .bss align=4096
alignb 4096
page_dir:       resb 4096
page_tables:    resb 32 * 4096      ; 128 KB: identity maps 0x00000000 .. 0x07FFFFFF
pt_arena:       resb 4096           ; maps ARENA_VA = 0x40000000 (RW | RW | Guard | RO)
arena_phys_p0:  resb 4096
arena_phys_p1:  resb 4096
arena_phys_p3:  resb 4096

alignb 16
fxsave_buf:     resb 512
env_scratch:    resb 512
fnenv_buf:      resb 128
bridge_buf:     resb 16
res_buf:        resb 384

alignb 16
idt_table:      resb 256 * 8

alignb 4
mb_info_ptr:      resd 1
initrd_start:     resd 1
initrd_end:       resd 1
case_count:       resd 1
case_ptr:         resd 1
cur_tc_ptr:       resd 1
cur_res_ptr:      resd 1
rep_left:         resd 1
step_idx:         resd 1
step_cnt:         resd 1
cur_eflags:       resd 1
cur_btrace:       resd 1
cur_gprout:       resd 1
cur_raw_vec:      resd 1
cur_raw_err:      resd 1
cur_raw_addr:     resd 1
saved_host_mxcsr: resd 1
tmp_mxcsr:        resd 1
saved_host_fcw:   resw 1
tmp_cw:           resw 1
cur_fault_class:  resb 1
cur_fault_step:   resb 1

alignb 4096
_bss_end:
