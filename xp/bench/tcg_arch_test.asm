; Regression test for Y2KBox i386 TCG architectural fixes (PR #27):
;   1. PSE-36 reserved-bit #PF error codes include PG_ERROR_P_MASK (0x0d/0x0f/0x09/0x0b)
;      plus non-present (0x04) and supervisor-protect (0x05) controls.
;   2. Protected-mode segment limit/rights checks precede paging (#GP(0)/#SS(0) over #PF),
;      including DS/FS/SS limit crossings, in-limit #PF boundary, read-only, and expand-down.
;   3. Ring-3 alignment check (CR0.AM=1 && EFLAGS.AC=1 && CPL=3 -> #AC(17), err=0)
;      plus negative controls (1-byte, aligned, AC=0, AM=0, CPL=0).
;   4. Alignment check vs #PF and #GP priority (aligned non-present/supervisor -> #PF;
;      unaligned + segment limit violation -> #GP(0)).
;
; Assembled with: nasm -fbin xp/bench/tcg_arch_test.asm -o tcg_arch_test.img
; Prints "OK\n" (or "FAIL <id>\n") on debugcon port 0x402 and exits via port 0xf4.

bits 16
org 0x7c00

mbr_start:
    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7000

    ; Load 12 sectors (6144 bytes) starting at sector 2 into 0000:7e00
    mov ah, 0x02
    mov al, 12
    xor ch, ch
    mov cl, 2
    xor dh, dh
    mov bx, 0x7e00
    int 0x13
    jc mbr_err
    jmp 0x0000:stage2_start

mbr_err:
    mov dx, 0x402
    mov al, 'E'
    out dx, al
    mov al, 10
    out dx, al
    mov dx, 0xf4
    mov al, 1
    out dx, al
.hang:
    hlt
    jmp .hang

times 510-($-$$) db 0
dw 0xaa55

; ============================================================================
; Stage 2 at 0x7e00 (sectors 2..9)
; ============================================================================
stage2_start:
    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax

    ; Build 32-bit TSS at 0x12000 (104 bytes)
    mov ax, 0x1200
    mov es, ax
    xor di, di
    xor ax, ax
    mov cx, 104 / 2
    rep stosw
    mov dword [es:4], 0x11800       ; ESP0 (disjoint from ring-0 stack at 0x10000)
    mov word  [es:8], 0x0010        ; SS0 (ring-0 flat data)
    mov word  [es:0x66], 104        ; IOPB offset = limit + 1

    ; Zero IDT at 0x13000 (256 * 8 = 2048 bytes)
    mov ax, 0x1300
    mov es, ax
    xor di, di
    xor ax, ax
    mov cx, 1024
    rep stosw

    ; Restore ES=0
    xor ax, ax
    mov es, ax

    ; Load GDT & IDT and enter 32-bit protected mode
    lgdt [gdt_desc]
    lidt [idt_desc]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp 0x08:pm32_start

bits 32
pm32_start:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x10000

    ; Load TR
    mov ax, 0x28
    ltr ax

    ; Populate IDT entries at 0x13000
    ; Default catch-all on vectors 0..31 so any unexpected fault reports cleanly
    xor ebx, ebx
.init_default_idt:
    mov eax, isr_unexpected
    mov dl, 0x8e
    call set_idt_gate
    inc ebx
    cmp ebx, 32
    jb .init_default_idt

    ; Vector 12 (#SS), 13 (#GP), 14 (#PF), 17 (#AC): DPL=0 interrupt gate (0x8e)
    ; Vector 0x80 (escape from ring 3): DPL=3 interrupt gate (0xee)
    mov ebx, 12
    mov eax, isr_ss
    mov dl, 0x8e
    call set_idt_gate

    mov ebx, 13
    mov eax, isr_gp
    mov dl, 0x8e
    call set_idt_gate

    mov ebx, 14
    mov eax, isr_pf
    mov dl, 0x8e
    call set_idt_gate

    mov ebx, 17
    mov eax, isr_ac
    mov dl, 0x8e
    call set_idt_gate

    mov ebx, 0x80
    mov eax, isr_int80
    mov dl, 0xee
    call set_idt_gate

    ; Build paging structures:
    ;   PD  at 0x20000
    ;   PT0 at 0x21000 (identity-maps 0x00000000..0x003fffff, User+RW)
    ;   PT2 at 0x22000 (maps 0x00800000..0x00bfffff):
    ;     PTE 0 (0x00800000): non-present (0x00024000 | 0)
    ;     PTE 1 (0x00801000): present User+RW (0x00025000 | 7)
    ;     PTE 2 (0x00802000): present Supervisor+RW (0x00026000 | 3)
    ;   PD[3] (0x00c00000): 4 MiB PSE-36 PDE with reserved bit 21 set (0x00e00087)
    mov edi, 0x20000
    xor eax, eax
    mov ecx, 3072               ; zero 3 pages (0x20000, 0x21000, 0x22000)
    rep stosd

    ; Fill PT0 (1024 entries, identity mapped User+RW)
    mov edi, 0x21000
    mov eax, 0x00000007
    mov ecx, 1024
.fill_pt0:
    stosd
    add eax, 0x1000
    loop .fill_pt0

    ; Fill PT2 entries
    mov dword [0x22000 + 0],  0x00024000       ; 0x00800000: P=0
    mov dword [0x22000 + 4],  0x00025007       ; 0x00801000: P|W|U
    mov dword [0x22000 + 8],  0x00026003       ; 0x00802000: P|W (supervisor)
    mov dword [0x22000 + 12], 0x00027107       ; 0x00803000: P|W|U|G (4 KiB Global)
    mov dword [0x22000 + 16], 0x00029007       ; 0x00804000: P|W|U   (4 KiB Non-Global)
    mov dword [0x22000 + 20], 0x0002b005       ; 0x00805000: P|U     (RO User)
    mov dword [0x22000 + 24], 0x0002c001       ; 0x00806000: P       (RO Supervisor)

    ; Fill PD entries
    mov dword [0x20000 + 0],  0x00021007       ; 0x00000000..0x003fffff -> PT0
    mov dword [0x20000 + 8],  0x00022007       ; 0x00800000..0x00bfffff -> PT2
    mov dword [0x20000 + 12], 0x00e00087       ; 0x00c00000: 4 MiB PSE, bit 21=1 (RSVD), P|W|U
    mov dword [0x20000 + 16], 0x00400187       ; 0x01000000: 4 MiB PSE + Global -> phys 0x00400000

    ; Initialize distinct physical page sentinels for CR4.PGE tests (before paging!)
    mov dword [0x00027000], 0xAAAAAAAA
    mov dword [0x00028000], 0xBBBBBBBB
    mov dword [0x00029000], 0xCCCCCCCC
    mov dword [0x0002a000], 0xDDDDDDDD
    mov dword [0x00400000], 0x11112222
    mov dword [0x00800000], 0x33334444

    ; Enable CR4.PSE (bit 4) and CR0.PG (bit 31), keep CR0.AM=0 initially
    mov eax, cr4
    or eax, (1 << 4)
    mov cr4, eax

    mov eax, 0x20000
    mov cr3, eax

    mov eax, cr0
    or eax, 0x80000000          ; PG=1
    and eax, ~(1 << 18)         ; AM=0
    mov cr0, eax

    ; ========================================================================
    ; ISSUE 1: PSE-36 reserved-bit #PF error codes + paging controls
    ; ========================================================================

    ; 1a: Ring-3 read on PSE-36 reserved-bit PDE -> #PF(14), err=0x0d, CR2=0x00c00000
    mov byte [cur_case], 'A'
    mov eax, r3_pse36_read
    mov ebx, 0x00000002
    call run_ring3
    cmp dword [got_vec], 14
    jne fail
    cmp dword [got_err], 0x0d
    jne fail
    cmp dword [got_cr2], 0x00c00000
    jne fail

    ; 1b: Ring-3 write on PSE-36 reserved-bit PDE -> #PF(14), err=0x0f, CR2=0x00c00004
    mov byte [cur_case], 'B'
    mov eax, r3_pse36_write
    mov ebx, 0x00000002
    call run_ring3
    cmp dword [got_vec], 14
    jne fail
    cmp dword [got_err], 0x0f
    jne fail
    cmp dword [got_cr2], 0x00c00004
    jne fail

    ; 1c: Ring-0 read on PSE-36 reserved-bit PDE -> #PF(14), err=0x09, CR2=0x00c00008
    mov byte [cur_case], 'C'
    mov eax, r0_pse36_read
    call run_ring0_fault
    cmp dword [got_vec], 14
    jne fail
    cmp dword [got_err], 0x09
    jne fail
    cmp dword [got_cr2], 0x00c00008
    jne fail

    ; 1d: Ring-0 write on PSE-36 reserved-bit PDE -> #PF(14), err=0x0b, CR2=0x00c0000c
    mov byte [cur_case], 'D'
    mov eax, r0_pse36_write
    call run_ring0_fault
    cmp dword [got_vec], 14
    jne fail
    cmp dword [got_err], 0x0b
    jne fail
    cmp dword [got_cr2], 0x00c0000c
    jne fail

    ; 1e: Control — Ring-3 read on non-present 4 KiB page -> #PF(14), err=0x04
    mov byte [cur_case], 'E'
    mov eax, r3_np_read
    mov ebx, 0x00000002
    call run_ring3
    cmp dword [got_vec], 14
    jne fail
    cmp dword [got_err], 0x04
    jne fail
    cmp dword [got_cr2], 0x00800000
    jne fail

    ; 1f: Control — Ring-3 read on supervisor-only 4 KiB page -> #PF(14), err=0x05
    mov byte [cur_case], 'F'
    mov eax, r3_sup_read
    mov ebx, 0x00000002
    call run_ring3
    cmp dword [got_vec], 14
    jne fail
    cmp dword [got_err], 0x05
    jne fail
    cmp dword [got_cr2], 0x00802000
    jne fail

    ; ========================================================================
    ; ISSUE 2: Segment limit/rights check precedes paging (#GP(0)/#SS(0) > #PF)
    ; ========================================================================

    ; 2a: DS=0x33 (base=0x00800000, lim=0x500), 4B read at 0x501 -> #GP(0), NOT #PF(4)
    mov byte [cur_case], 'G'
    mov eax, r3_ds_over_lim
    mov ebx, 0x00000002
    call run_ring3
    cmp dword [got_vec], 13
    jne fail
    cmp dword [got_err], 0
    jne fail

    ; 2b: DS=0x33, 4B write at 0x4ff (lim-1, partial crossing!) -> #GP(0)
    mov byte [cur_case], 'H'
    mov eax, r3_ds_cross_lim
    mov ebx, 0x00000002
    call run_ring3
    cmp dword [got_vec], 13
    jne fail
    cmp dword [got_err], 0
    jne fail

    ; 2c: FS=0x33 (flat DS), 4B read at 0x4ff -> #GP(0)
    mov byte [cur_case], 'I'
    mov eax, r3_fs_cross_lim
    mov ebx, 0x00000002
    call run_ring3
    cmp dword [got_vec], 13
    jne fail
    cmp dword [got_err], 0
    jne fail

    ; 2d: Boundary — DS=0x33, 4B read at 0x4fd (0x4fd..0x500 within limit!) -> #PF(4) wins!
    mov byte [cur_case], 'J'
    mov eax, r3_ds_at_lim_ok
    mov ebx, 0x00000002
    call run_ring3
    cmp dword [got_vec], 14
    jne fail
    cmp dword [got_err], 0x04
    jne fail
    cmp dword [got_cr2], 0x008004fd
    jne fail

    ; 2e: SS=0x33, 4B read at [ss:0x500] crossing limit over non-present -> #SS(12), err=0
    mov byte [cur_case], 'K'
    mov eax, r3_ss_cross_lim
    mov ebx, 0x00000002
    call run_ring3
    cmp dword [got_vec], 12
    jne fail
    cmp dword [got_err], 0
    jne fail

    ; 2f: Read-only DS=0x43, write within limit over non-present -> #GP(0)
    mov byte [cur_case], 'L'
    mov eax, r3_ro_write
    mov ebx, 0x00000002
    call run_ring3
    cmp dword [got_vec], 13
    jne fail
    cmp dword [got_err], 0
    jne fail

    ; 2g: Expand-down DS=0x4b (lim=0x500), read at 0x500 (<= lim forbidden) -> #GP(0)
    mov byte [cur_case], 'M'
    mov eax, r3_ed_below_lim
    mov ebx, 0x00000002
    call run_ring3
    cmp dword [got_vec], 13
    jne fail
    cmp dword [got_err], 0
    jne fail

    ; ========================================================================
    ; ISSUE 3 & 4: Ring-3 #AC(17) enforcement, negative controls, and priority
    ; ========================================================================

    ; 3f (negative with CR0.AM=0, EFLAGS.AC=1, CPL=3): unaligned 4B read MUST succeed
    mov byte [cur_case], 'N'
    mov eax, r3_ac_unaligned4_rd
    mov ebx, 0x00040002         ; AC=1, CR0.AM still 0
    call run_ring3
    cmp dword [got_vec], 0x80
    jne fail

    ; Enable CR0.AM (bit 18)
    mov eax, cr0
    or eax, (1 << 18)
    mov cr0, eax

    ; 3e (negative with CR0.AM=1, EFLAGS.AC=0, CPL=3): unaligned 4B read MUST succeed
    mov byte [cur_case], 'O'
    mov eax, r3_ac_unaligned4_rd
    mov ebx, 0x00000002         ; AC=0
    call run_ring3
    cmp dword [got_vec], 0x80
    jne fail

    ; 3g (negative with CR0.AM=1, EFLAGS.AC=1, CPL=0): unaligned 4B read in Ring 0 MUST succeed
    mov byte [cur_case], 'P'
    mov eax, r0_ac_unaligned4
    call run_ring0_fault
    cmp dword [got_vec], 0
    jne fail

    ; 3a: CR0.AM=1, EFLAGS.AC=1 via POPFD in Ring 3, unaligned 2B read -> #AC(17), err=0
    mov byte [cur_case], 'Q'
    mov eax, r3_ac_popf_unaligned2
    mov ebx, 0x00000002         ; Ring 3 sets AC=1 itself via POPFD
    call run_ring3
    cmp dword [got_vec], 17
    jne fail
    cmp dword [got_err], 0
    jne fail

    ; 3b: CR0.AM=1, EFLAGS.AC=1 via IRETD, unaligned 4B write -> #AC(17), err=0
    mov byte [cur_case], 'R'
    mov eax, r3_ac_unaligned4_wr
    mov ebx, 0x00040002
    call run_ring3
    cmp dword [got_vec], 17
    jne fail
    cmp dword [got_err], 0
    jne fail

    ; 3c (negative): CR0.AM=1, EFLAGS.AC=1, CPL=3, 1-byte odd access MUST succeed
    mov byte [cur_case], 'S'
    mov eax, r3_ac_byte_odd
    mov ebx, 0x00040002
    call run_ring3
    cmp dword [got_vec], 0x80
    jne fail

    ; 3d (negative): CR0.AM=1, EFLAGS.AC=1, CPL=3, aligned 4B read/write MUST succeed
    mov byte [cur_case], 'T'
    mov eax, r3_ac_aligned4
    mov ebx, 0x00040002
    call run_ring3
    cmp dword [got_vec], 0x80
    jne fail

    ; 4a: CR0.AM=1, EFLAGS.AC=1, CPL=3, aligned 4B read on non-present -> #PF(14), err=0x04
    mov byte [cur_case], 'U'
    mov eax, r3_np_read
    mov ebx, 0x00040002
    call run_ring3
    cmp dword [got_vec], 14
    jne fail
    cmp dword [got_err], 0x04
    jne fail

    ; 4b: CR0.AM=1, EFLAGS.AC=1, CPL=3, aligned 4B write on non-present -> #PF(14), err=0x06
    mov byte [cur_case], 'V'
    mov eax, r3_np_write
    mov ebx, 0x00040002
    call run_ring3
    cmp dword [got_vec], 14
    jne fail
    cmp dword [got_err], 0x06
    jne fail

    ; 4c: CR0.AM=1, EFLAGS.AC=1, CPL=3, aligned 4B read on supervisor-only -> #PF(14), err=0x05
    mov byte [cur_case], 'W'
    mov eax, r3_sup_read
    mov ebx, 0x00040002
    call run_ring3
    cmp dword [got_vec], 14
    jne fail
    cmp dword [got_err], 0x05
    jne fail

    ; 4d: CR0.AM=1, EFLAGS.AC=1, CPL=3, aligned 4B write on supervisor-only -> #PF(14), err=0x07
    mov byte [cur_case], 'X'
    mov eax, r3_sup_write
    mov ebx, 0x00040002
    call run_ring3
    cmp dword [got_vec], 14
    jne fail
    cmp dword [got_err], 0x07
    jne fail

    ; 4e: CR0.AM=1, EFLAGS.AC=1, CPL=3, unaligned 4B read exceeding DS=0x3b limit
    ;     over PRESENT user page -> #GP(0) MUST beat #AC(17)!
    mov byte [cur_case], 'Y'
    mov eax, r3_seg_beats_ac
    mov ebx, 0x00040002
    call run_ring3
    cmp dword [got_vec], 13
    jne fail
    cmp dword [got_err], 0
    jne fail

    ; ========================================================================
    ; ISSUE 5: CR4.PGE Global TLB (4 KiB & 4 MiB PSE), MOV CR3, INVLPG, Toggle
    ; ========================================================================
    mov eax, cr4
    or eax, (1 << 7)            ; CR4.PGE = 1
    mov cr4, eax

    ; 5a (Z): Load 4 KiB global (0x00803000) & non-global (0x00804000), remap both,
    ;         reload CR3 -> non-global page MUST see new backing 0xDDDDDDDD!
    mov byte [cur_case], 'Z'
    cmp dword [0x00803000], 0xAAAAAAAA
    jne fail
    cmp dword [0x00804000], 0xCCCCCCCC
    jne fail
    mov dword [0x22000 + 12], 0x00028107       ; remap global -> 0x00028000 (0xBBBBBBBB)
    mov dword [0x22000 + 16], 0x0002a007       ; remap non-global -> 0x0002a000 (0xDDDDDDDD)
    mov eax, cr3
    mov cr3, eax
    cmp dword [0x00804000], 0xDDDDDDDD
    jne fail

    ; 5b (0): INVLPG on 4 KiB Global page MUST flush global entry -> sees 0xBBBBBBBB!
    mov byte [cur_case], '0'
    invlpg [0x00803000]
    cmp dword [0x00803000], 0xBBBBBBBB
    jne fail

    ; 5c (1): CR4.PGE 1->0->1 toggle MUST flush 4 KiB Global entry -> sees 0xAAAAAAAA!
    mov byte [cur_case], '1'
    mov dword [0x22000 + 12], 0x00027107       ; remap global back -> 0x00027000
    mov eax, cr4
    and eax, ~(1 << 7)          ; CR4.PGE = 0 (flushes all global TLB entries!)
    mov cr4, eax
    or eax, (1 << 7)            ; CR4.PGE = 1
    mov cr4, eax
    cmp dword [0x00803000], 0xAAAAAAAA
    jne fail

    ; 5d (2): 4 MiB PSE + Global page (0x01000000): INVLPG and CR4.PGE toggle flush!
    mov byte [cur_case], '2'
    cmp dword [0x01000000], 0x11112222
    jne fail
    mov dword [0x20000 + 16], 0x00800187       ; remap 4 MiB global -> phys 0x00800000
    invlpg [0x01000000]
    cmp dword [0x01000000], 0x33334444
    jne fail
    mov dword [0x20000 + 16], 0x00400187       ; remap 4 MiB global back -> phys 0x00400000
    mov eax, cr4
    and eax, ~(1 << 7)
    mov cr4, eax
    or eax, (1 << 7)
    mov cr4, eax
    cmp dword [0x01000000], 0x11112222
    jne fail

    ; ========================================================================
    ; ISSUE 6: CR0.WP (bit 16) Ring-0 Write-Protect Enforcement
    ; ========================================================================

    ; 6a (3): CR0.WP=0 -> Ring-0 writes to RO user & RO supervisor pages succeed
    mov byte [cur_case], '3'
    mov eax, cr0
    and eax, ~(1 << 16)         ; WP = 0
    mov cr0, eax
    mov eax, r0_wp_write_user_ro
    call run_ring0_fault
    cmp dword [got_vec], 0
    jne fail
    mov eax, r0_wp_write_sup_ro
    call run_ring0_fault
    cmp dword [got_vec], 0
    jne fail

    ; Enable CR0.WP=1
    mov eax, cr0
    or eax, (1 << 16)
    mov cr0, eax

    ; 6b (4): CR0.WP=1 -> Ring-0 write to RO user page -> #PF(14), err=0x03
    mov byte [cur_case], '4'
    mov eax, r0_wp_write_user_ro
    call run_ring0_fault
    cmp dword [got_vec], 14
    jne fail
    cmp dword [got_err], 0x03
    jne fail
    cmp dword [got_cr2], 0x00805000
    jne fail

    ; 6c (5): CR0.WP=1 -> Ring-0 write to RO supervisor page -> #PF(14), err=0x03
    mov byte [cur_case], '5'
    mov eax, r0_wp_write_sup_ro
    call run_ring0_fault
    cmp dword [got_vec], 14
    jne fail
    cmp dword [got_err], 0x03
    jne fail
    cmp dword [got_cr2], 0x00806000
    jne fail

    ; 6d (6): CR0.WP=1 -> Ring-0 read from RO user & RO supervisor pages succeeds
    mov byte [cur_case], '6'
    mov eax, r0_wp_read_ro
    call run_ring0_fault
    cmp dword [got_vec], 0
    jne fail

    ; Disable CR0.WP cleanly
    mov eax, cr0
    and eax, ~(1 << 16)
    mov cr0, eax

    ; ========================================================================
    ; ISSUE 7: Ring-3 x87 / MMX #AC(17) & SSE Segment-Limit #GP(0) Precedence
    ; ========================================================================
    ; Enable CR4.OSFXSR=1 and clear CR0.EM/TS so x87/MMX/SSE execute cleanly
    mov eax, cr0
    and eax, ~((1 << 2) | (1 << 3))
    or eax, (1 << 1) | (1 << 5)
    mov cr0, eax
    mov eax, cr4
    or eax, (1 << 9)
    mov cr4, eax
    fninit

    ; 7a (7): Ring-3 FLD qword unaligned (AM=1, AC=1) -> #AC(17), aligned -> OK
    mov byte [cur_case], '7'
    mov eax, r3_ac_fld64_unal
    mov ebx, 0x00040002
    call run_ring3
    cmp dword [got_vec], 17
    jne fail
    cmp dword [got_err], 0
    jne fail
    mov eax, r3_ac_fld64_al
    mov ebx, 0x00040002
    call run_ring3
    cmp dword [got_vec], 0x80
    jne fail

    ; 7b (8): Ring-3 MMX MOVQ unaligned (AM=1, AC=1) -> #AC(17);
    ;         Ring-3 SSE MOVUPS crossing DS=0x33 limit over non-present -> #GP(0) > #PF!
    mov byte [cur_case], '8'
    mov eax, r3_ac_movq_unal
    mov ebx, 0x00040002
    call run_ring3
    cmp dword [got_vec], 17
    jne fail
    cmp dword [got_err], 0
    jne fail
    mov eax, r3_sse_cross_lim
    mov ebx, 0x00000002
    call run_ring3
    cmp dword [got_vec], 13
    jne fail
    cmp dword [got_err], 0
    jne fail

    ; All 35 subtests passed!
    mov dx, 0x402
    mov al, 'O'
    out dx, al
    mov al, 'K'
    out dx, al
    mov al, 10
    out dx, al
    mov dx, 0xf4
    xor al, al
    out dx, al
.hang_ok:
    hlt
    jmp .hang_ok

fail:
    mov dx, 0x402
    mov al, 'F'
    out dx, al
    mov al, 'A'
    out dx, al
    mov al, 'I'
    out dx, al
    mov al, 'L'
    out dx, al
    mov al, ' '
    out dx, al
    mov al, [cur_case]
    out dx, al
    mov al, 10
    out dx, al
    mov dx, 0xf4
    mov al, 1
    out dx, al
.hang_fail:
    hlt
    jmp .hang_fail

; ============================================================================
; Helpers & Interrupt Handlers
; ============================================================================

; set_idt_gate: EBX=vector, EAX=handler, DL=type_attr
set_idt_gate:
    lea edi, [0x13000 + ebx * 8]
    mov [edi], ax
    mov word [edi + 2], 0x0008
    mov byte [edi + 4], 0
    mov [edi + 5], dl
    shr eax, 16
    mov [edi + 6], ax
    ret

; run_ring3: EAX=entry_eip, EBX=eflags
run_ring3:
    mov dword [got_vec], 0
    mov dword [got_err], 0xffffffff
    mov dword [got_cr2], 0
    mov [saved_esp0], esp
    mov dword [0x12000 + 4], 0x11800    ; refresh TSS.ESP0 (disjoint from ring-0 ESP)
    push dword 0x23                     ; SS3
    push dword 0x11000                  ; ESP3 (aligned)
    push ebx                            ; EFLAGS
    push dword 0x1b                     ; CS3
    push eax                            ; EIP3
    iretd

; run_ring0_fault: EAX=fn_ptr (expected to fault; returns via saved_esp0)
run_ring0_fault:
    mov dword [got_vec], 0
    mov dword [got_err], 0xffffffff
    mov dword [got_cr2], 0
    mov [saved_esp0], esp
    call eax
    ret

isr_ss:
    push dword 12
    jmp isr_err_common
isr_gp:
    push dword 13
    jmp isr_err_common
isr_pf:
    push dword 14
    jmp isr_err_common
isr_ac:
    push dword 17
    jmp isr_err_common

; Stack on entry: [vec, err_code, eip, cs, eflags, ...]
isr_err_common:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    pop eax                     ; vector
    mov [got_vec], eax
    pop eax                     ; error code
    mov [got_err], eax
    mov eax, cr2
    mov [got_cr2], eax
    mov esp, [saved_esp0]
    ret

isr_unexpected:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov dx, 0x402
    mov al, 'X'
    out dx, al
    mov al, ' '
    out dx, al
    mov al, [cur_case]
    out dx, al
    mov al, 10
    out dx, al
    mov dx, 0xf4
    mov al, 1
    out dx, al
.hang_x:
    hlt
    jmp .hang_x

isr_int80:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov dword [got_vec], 0x80
    mov dword [got_err], 0
    mov esp, [saved_esp0]
    ret

; ============================================================================
; Ring-0 and Ring-3 Test Probes
; ============================================================================
r0_pse36_read:
    mov eax, [0x00c00008]
    ret

r0_pse36_write:
    mov dword [0x00c0000c], 0x12345678
    ret

r0_ac_unaligned4:
    pushfd
    or dword [esp], 0x40000
    popfd
    mov eax, [0x00801001]
    mov [0x00801003], eax
    pushfd
    and dword [esp], ~0x40000
    popfd
    ret

%macro R3_INIT 0
    mov ax, 0x23
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
%endmacro

r3_pse36_read:
    R3_INIT
    mov eax, [0x00c00000]
    int 0x80

r3_pse36_write:
    R3_INIT
    mov dword [0x00c00004], 0x12345678
    int 0x80

r3_np_read:
    R3_INIT
    mov eax, [0x00800000]
    int 0x80

r3_np_write:
    R3_INIT
    mov dword [0x00800000], 0x11223344
    int 0x80

r3_sup_read:
    R3_INIT
    mov eax, [0x00802000]
    int 0x80

r3_sup_write:
    R3_INIT
    mov dword [0x00802000], 0x55667788
    int 0x80

r3_ds_over_lim:
    R3_INIT
    mov ax, 0x33
    mov ds, ax
    mov ebx, 0x501
    mov eax, [ebx]
    int 0x80

r3_ds_cross_lim:
    R3_INIT
    mov ax, 0x33
    mov ds, ax
    mov ebx, 0x4ff
    mov [ebx], eax
    int 0x80

r3_fs_cross_lim:
    R3_INIT
    mov ax, 0x33
    mov fs, ax
    mov ebx, 0x4ff
    mov eax, [fs:ebx]
    int 0x80

r3_ds_at_lim_ok:
    R3_INIT
    mov ax, 0x33
    mov ds, ax
    mov ebx, 0x4fd
    mov eax, [ebx]
    int 0x80

r3_ss_cross_lim:
    R3_INIT
    mov ax, 0x33
    mov ss, ax
    mov ebx, 0x500
    mov eax, [ss:ebx]
    int 0x80

r3_ro_write:
    R3_INIT
    mov ax, 0x43
    mov ds, ax
    mov ebx, 0x100
    mov [ebx], eax
    int 0x80

r3_ed_below_lim:
    R3_INIT
    mov ax, 0x4b
    mov ds, ax
    mov ebx, 0x500
    mov eax, [ebx]
    int 0x80

r3_ac_unaligned4_rd:
    R3_INIT
    mov eax, [0x00801001]
    int 0x80

r3_ac_unaligned4_wr:
    R3_INIT
    mov dword [0x00801002], 0xdeadbeef
    int 0x80

r3_ac_popf_unaligned2:
    R3_INIT
    pushfd
    or dword [esp], 0x40000
    popfd
    mov ax, [0x00801001]
    int 0x80

r3_ac_byte_odd:
    R3_INIT
    mov al, [0x00801001]
    mov [0x00801003], al
    int 0x80

r3_ac_aligned4:
    R3_INIT
    mov eax, [0x00801004]
    mov [0x00801008], eax
    int 0x80

r3_seg_beats_ac:
    R3_INIT
    mov ax, 0x3b                ; base=0x00801000 (present user RW), lim=0x500
    mov ds, ax
    mov ebx, 0x501              ; unaligned AND > limit!
    mov eax, [ebx]
    int 0x80

r0_wp_write_user_ro:
    mov dword [0x00805000], 0x12345678
    ret

r0_wp_write_sup_ro:
    mov dword [0x00806000], 0x87654321
    ret

r0_wp_read_ro:
    mov eax, [0x00805000]
    mov edx, [0x00806000]
    ret

r3_ac_fld64_unal:
    R3_INIT
    fld qword [0x00801002]
    fstp st0
    int 0x80

r3_ac_fld64_al:
    R3_INIT
    fld qword [0x00801008]
    fstp st0
    int 0x80

r3_ac_movq_unal:
    R3_INIT
    movq mm0, [0x00801004]
    emms
    int 0x80

r3_sse_cross_lim:
    R3_INIT
    mov ax, 0x33                ; base=0x00800000 (non-present!), lim=0x500
    mov ds, ax
    mov ebx, 0x4f8              ; 16B load 0x4f8..0x507 crosses limit -> #GP(0) > #PF!
    movups xmm0, [ebx]
    int 0x80

; ============================================================================
; Data & Descriptor Tables
; ============================================================================
align 4
saved_esp0: dd 0
got_vec:    dd 0
got_err:    dd 0
got_cr2:    dd 0
cur_case:   db 0

align 8
gdt:
    dq 0x0000000000000000       ; 0x00 null
    dq 0x00cf9a000000ffff       ; 0x08 ring-0 flat code
    dq 0x00cf92000000ffff       ; 0x10 ring-0 flat data
    dq 0x00cffa000000ffff       ; 0x18 (0x1b) ring-3 flat code
    dq 0x00cff2000000ffff       ; 0x20 (0x23) ring-3 flat data
    ; 0x28: 32-bit available TSS at 0x12000, limit 0x67
    dw 0x0067, 0x2000
    db 0x01, 0x89, 0x00, 0x00
    ; 0x30 (0x33): ring-3 bounded RW data, base=0x00800000, limit=0x00500, byte-granular
    dw 0x0500, 0x0000
    db 0x80, 0xf3, 0x40, 0x00
    ; 0x38 (0x3b): ring-3 bounded RW data, base=0x00801000, limit=0x00500, byte-granular
    dw 0x0500, 0x1000
    db 0x80, 0xf3, 0x40, 0x00
    ; 0x40 (0x43): ring-3 read-only data, base=0x00800000, limit=0x00500, byte-granular
    dw 0x0500, 0x0000
    db 0x80, 0xf1, 0x40, 0x00
    ; 0x48 (0x4b): ring-3 expand-down RW data, base=0x00800000, limit=0x00500, 32-bit
    dw 0x0500, 0x0000
    db 0x80, 0xf7, 0x40, 0x00
gdt_end:

gdt_desc:
    dw gdt_end - gdt - 1
    dd gdt

idt_desc:
    dw 256 * 8 - 1
    dd 0x13000

; Pad total image to 13 sectors (512 + 6144 = 6656 bytes)
times 6656-($-$$) db 0
