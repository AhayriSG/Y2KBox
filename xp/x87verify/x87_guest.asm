; Y2KBox 32-bit Multiboot x87 verification guest runner.
;
; Reads an X87CaseFileHeader + X87TestCase[N] binary corpus passed via QEMU
; -initrd, executes every test case using explicit x87 instructions matching
; xp/x87verify/x87_hw_ops.S opcode-for-opcode, and streams framed 64-byte
; X87TestResult records to isa-debugcon (port 0x402), then exits via port 0xf4.
;
; Installs a minimal 32-bit Protected Mode IDT vector 16 (#MF) handler so
; guarded FWAIT/FINIT tests with pending unmasked x87 exceptions trap safely
; and deterministically without hanging or triple-faulting the guest.
;
; Build: nasm -fbin xp/x87verify/x87_guest.asm -o x87_guest.bin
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

    ; Install 32-bit Protected Mode IDT with vector 16 (#MF) -> isr_mf
    ; (preserve ebx which holds the Multiboot info pointer)
    mov ax, cs
    mov ecx, isr_mf
    mov word [idt_table + 16*8 + 0], cx
    mov word [idt_table + 16*8 + 2], ax
    mov byte [idt_table + 16*8 + 4], 0
    mov byte [idt_table + 16*8 + 5], 0x8E   ; Present, DPL=0, 32-bit Interrupt Gate
    shr ecx, 16
    mov word [idt_table + 16*8 + 6], cx
    lidt [idt_desc]

    ; Check multiboot module list: [ebx+20] = mods_count, [ebx+24] = mods_addr
    mov eax, [ebx + 20]
    test eax, eax
    jz .fatal
    mov esi, [ebx + 24]          ; multiboot_module_t *
    mov ebp, [esi + 0]           ; mod_start -> X87CaseFileHeader

    ; Verify header magic "X87CAS01"
    cmp dword [ebp + 0], 0x43373858  ; "X87C"
    jne .fatal
    cmp dword [ebp + 4], 0x31305341  ; "AS01"
    jne .fatal

    mov ecx, [ebp + 8]           ; case count
    mov [case_count], ecx
    lea esi, [ebp + 24]          ; first X87TestCase*
    mov [case_ptr], esi

    ; Emit framed result header: "X87RES01", count, 0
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
    mov esi, [case_ptr]          ; esi = const X87TestCase*
    mov edi, res_buf             ; edi = X87TestResult*
    call exec_one_case

    ; Stream 64-byte X87TestResult to port 0x402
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
; Vector 16 (#MF, x87 Floating-Point Error) Interrupt Service Routine
; Only catches #MF raised within [mf_fwait_begin, mf_fwait_end).
; =============================================================================
isr_mf:
    push eax
    mov eax, [esp + 4]           ; faulting EIP (no error code for #MF)
    cmp eax, exec_one_case.mf_fwait_begin
    jb .unexpected_mf
    cmp eax, exec_one_case.mf_fwait_end
    jae .unexpected_mf
    mov dword [esp + 4], exec_one_case.mf_trap_recover
    pop eax
    iret
.unexpected_mf:
    pop eax
    mov dx, 0xf4
    mov al, 2
    out dx, al
.mf_halt:
    hlt
    jmp .mf_halt

; =============================================================================
; exec_one_case:
;   esi = const X87TestCase*
;   edi = X87TestResult*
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

    fninit
    fldcw word [esi + 6]
    fnstcw word [edi + 6]        ; cw_before

    ; Optional host-x87 JIT warmup flag (X87_CASE_WARM_HX87_JIT = 1 << 5).
    ; 1.0 + 1.0 = 2.0 is exact in every PC/RC mode (0 exceptions, C1=0, TOP->0),
    ; arming QEMU env->hx87_sw_dirty=1 via the C-helper warmup (hx87_jit_fast+=0)
    ; so the subsequent standalone instruction under test exercises its JIT
    ; trampoline directly without altering any architectural x87 state.
    test word [esi + 18], 32
    jz .no_jit_warm
    fld1
    fadd st0, st0
    fstp st0
.no_jit_warm:

    movzx eax, word [esi + 4]
    cmp eax, 133
    jae .invalid_op

    ; Explicit empty-stack flag (X87_CASE_EMPTY_ST0 = 1 << 3)
    test word [esi + 18], 8
    jnz .empty_setup

    ; Explicit non-empty-stack flag (X87_CASE_NONEMPTY_STACK = 1 << 4)
    test word [esi + 18], 16
    jnz .std_setup

    ; Ops that start from an empty stack
    cmp eax, 44
    je .empty_setup
    cmp eax, 45
    je .empty_setup
    cmp eax, 46
    je .empty_setup
    cmp eax, 52
    je .empty_setup
    cmp eax, 53
    je .empty_setup
    cmp eax, 54
    je .empty_setup
    cmp eax, 59
    je .empty_setup
    cmp eax, 61
    je .empty_setup
    cmp eax, 71
    je .empty_setup
    cmp eax, 72
    je .empty_setup
    cmp eax, 75
    je .empty_setup
    cmp eax, 82
    je .empty_setup
    cmp eax, 83
    je .empty_setup
    cmp eax, 84
    je .empty_setup
    cmp eax, 88
    je .empty_setup
    cmp eax, 99
    je .empty_setup
    cmp eax, 100
    je .empty_setup
    cmp eax, 104
    je .empty_setup

.std_setup:
    fld tword [esi + 20]         ; ST1 = op_b
    fld tword [esi + 8]          ; ST0 = op_a

.empty_setup:
    fnstsw ax
    shr ax, 11
    and al, 7
    mov [edi + 50], al           ; top_before

    movzx eax, word [esi + 4]
    jmp dword [.jt + eax*4]

align 4
.jt:
    dd .op_0,   .op_1,   .op_2,   .op_3,   .op_4,   .op_5,   .op_6,   .op_7
    dd .op_8,   .op_9,   .op_10,  .op_11,  .op_12,  .op_13,  .op_14,  .op_15
    dd .op_16,  .op_17,  .op_18,  .op_19,  .op_20,  .op_21,  .op_22,  .op_23
    dd .op_24,  .op_25,  .op_26,  .op_27,  .op_28,  .op_29,  .op_30,  .op_31
    dd .op_32,  .op_33,  .op_34,  .op_35,  .op_36,  .op_37,  .op_38,  .op_39
    dd .op_40,  .op_41,  .op_42,  .op_43,  .op_44,  .op_45,  .op_46,  .op_47
    dd .op_48,  .op_49,  .op_50,  .op_51,  .op_52,  .op_53,  .op_54,  .op_55
    dd .op_56,  .op_57,  .op_58,  .op_59,  .op_60,  .op_61,  .op_62,  .op_63
    dd .op_64,  .op_65,  .op_66,  .op_67,  .op_68,  .op_69,  .op_70,  .op_71
    dd .op_72,  .op_73,  .op_74,  .op_75,  .op_76,  .op_77,  .op_78,  .op_79
    dd .op_80,  .op_81,  .op_82,  .op_83,  .op_84,  .op_85,  .op_86,  .op_87
    dd .op_88,  .op_89,  .op_90,  .op_91,  .op_92,  .op_93,  .op_94,  .op_95
    dd .op_96,  .op_97,  .op_98,  .op_99,  .op_100, .op_101, .op_102, .op_103
    dd .op_104, .op_105, .op_106, .op_107, .op_108, .op_109, .op_110, .op_111
    dd .op_112, .op_113, .op_114, .op_115, .op_116, .op_117, .op_118, .op_119
    dd .op_120, .op_121, .op_122, .op_123, .op_124, .op_125, .op_126, .op_127
    dd .op_128, .op_129, .op_130, .op_131, .op_132

; Core reg-reg arithmetic (0..15)
.op_0:  fadd st0, st1
    jmp .finish
.op_1:  fadd st1, st0
    jmp .finish
.op_2:  faddp st1, st0
    jmp .finish
.op_3:  fsub st0, st1
    jmp .finish
.op_4:  fsub st1, st0
    jmp .finish
.op_5:  fsubr st0, st1
    jmp .finish
.op_6:  fsubr st1, st0
    jmp .finish
.op_7:  fsubp st1, st0
    jmp .finish
.op_8:  fmul st0, st1
    jmp .finish
.op_9:  fmul st1, st0
    jmp .finish
.op_10: fmulp st1, st0
    jmp .finish
.op_11: fdiv st0, st1
    jmp .finish
.op_12: fdiv st1, st0
    jmp .finish
.op_13: fdivr st0, st1
    jmp .finish
.op_14: fdivr st1, st0
    jmp .finish
.op_15: fdivp st1, st0
    jmp .finish

; Memory arithmetic m64 / m32 (16..27)
.op_16: fadd qword [esi + 32]
    jmp .finish
.op_17: fsub qword [esi + 32]
    jmp .finish
.op_18: fsubr qword [esi + 32]
    jmp .finish
.op_19: fmul qword [esi + 32]
    jmp .finish
.op_20: fdiv qword [esi + 32]
    jmp .finish
.op_21: fdivr qword [esi + 32]
    jmp .finish
.op_22: fadd dword [esi + 40]
    jmp .finish
.op_23: fsub dword [esi + 40]
    jmp .finish
.op_24: fsubr dword [esi + 40]
    jmp .finish
.op_25: fmul dword [esi + 40]
    jmp .finish
.op_26: fdiv dword [esi + 40]
    jmp .finish
.op_27: fdivr dword [esi + 40]
    jmp .finish

; Sqrt & unary (28..30)
.op_28: fsqrt
    jmp .finish
.op_29: fchs
    jmp .finish
.op_30: fabs
    jmp .finish

; Rounding & remainder (31..33)
.op_31: frndint
    jmp .finish
.op_32: fprem
    jmp .finish
.op_33: fprem1
    jmp .finish

; Transcendentals & scaling (34..43)
.op_34: fsin
    jmp .finish
.op_35: fcos
    jmp .finish
.op_36: fsincos
    jmp .finish
.op_37: fptan
    jmp .finish
.op_38: fpatan
    jmp .finish
.op_39: f2xm1
    jmp .finish
.op_40: fyl2x
    jmp .finish
.op_41: fyl2xp1
    jmp .finish
.op_42: fscale
    jmp .finish
.op_43: fxtract
    jmp .finish

; Loads, stores, integer & BCD conversions, constants (44..61)
.op_44: fld qword [esi + 32]
    jmp .finish
.op_45: fld dword [esi + 40]
    jmp .finish
.op_46: fld tword [esi + 8]
    jmp .finish
.op_47: fld st1
    jmp .finish
.op_48: fst qword [edi + 36]
    jmp .finish
.op_49: fst dword [edi + 36]
    jmp .finish
.op_50: fstp tword [edi + 36]
    jmp .finish
.op_51: fst st1
    jmp .finish
.op_52: fild word [esi + 44]
    jmp .finish
.op_53: fild dword [esi + 40]
    jmp .finish
.op_54: fild qword [esi + 32]
    jmp .finish
.op_55: fiadd dword [esi + 40]
    jmp .finish
.op_56: fistp word [edi + 36]
    jmp .finish
.op_57: fistp dword [edi + 36]
    jmp .finish
.op_58: fistp qword [edi + 36]
    jmp .finish
.op_59: fbld tword [esi + 48]
    jmp .finish
.op_60: fbstp tword [edi + 36]
    jmp .finish

.op_61:
    movzx eax, word [esi + 46]
    cmp eax, 0
    je .c0
    cmp eax, 1
    je .c1
    cmp eax, 2
    je .c2
    cmp eax, 3
    je .c3
    cmp eax, 4
    je .c4
    cmp eax, 5
    je .c5
    fldln2
    jmp .finish
.c0: fld1
    jmp .finish
.c1: fldz
    jmp .finish
.c2: fldpi
    jmp .finish
.c3: fldl2t
    jmp .finish
.c4: fldl2e
    jmp .finish
.c5: fldlg2
    jmp .finish

; Comparisons, classification, stack ops (62..72)
.op_62: fxam
    jmp .finish
.op_63: fcom st1
    jmp .finish
.op_64: fucom st1
    jmp .finish
.op_65: fcom qword [esi + 32]
    jmp .finish
.op_66: fcom dword [esi + 40]
    jmp .finish
.op_67: ftst
    jmp .finish
.op_68:
    fcomi st0, st1
    pushfd
    pop eax
    and eax, 0x45
    mov [edi + 14], ax
    jmp .finish
.op_69:
    fucomi st0, st1
    pushfd
    pop eax
    and eax, 0x45
    mov [edi + 14], ax
    jmp .finish
.op_70: fxch st1
    jmp .finish

.op_71:
    fld tword [esi + 20]
    fld tword [esi + 8]
    fld1
    fldpi
    fxch st2
    fincstp
    fdecstp
    ffree st3
    faddp st1, st0
    jmp .finish

.op_72:
    fld1
    fld1
    fld1
    fld1
    fld1
    fld1
    fld1
    fld1
    fld tword [esi + 8]
    jmp .finish

; Sequences (73..76)
.op_73:
    fmul st0, st1
    fnstsw word [edi + 46]
    fadd qword [esi + 32]
    fnstsw word [edi + 48]
    fnclex
    fsub dword [esi + 40]
    jmp .finish

.op_74:
    fadd qword [esi + 32]
    fnstsw word [edi + 46]
    fldcw word [esi + 30]
    fmul dword [esi + 40]
    fnstsw word [edi + 48]
    jmp .finish

.op_75:
    fld qword [esi + 32]
    fnstsw word [edi + 46]
    fld st0
    fstp tword [edi + 36]
    fadd dword [esi + 40]
    fnstsw word [edi + 48]
    jmp .finish

.op_76:
    fmul st0, st1
    fadd qword [esi + 32]
    fnstsw word [edi + 46]
    fsub dword [esi + 40]
    fabs
    fsqrt
    fnstsw word [edi + 48]
    fdiv st0, st1
    jmp .finish

; Extended arithmetic pop variants (77..78)
.op_77: fsubrp st1, st0
    jmp .finish
.op_78: fdivrp st1, st0
    jmp .finish

; Extended data movement, store-pop, stack-relative & stack control (79..88)
.op_79: fstp qword [edi + 36]
    jmp .finish
.op_80: fstp dword [edi + 36]
    jmp .finish
.op_81: fstp st1
    jmp .finish

.op_82:
    fld tword [esi + 20]
    fld tword [esi + 8]
    fld1
    fld st2
    jmp .finish

.op_83:
    fld1
    fld tword [esi + 20]
    fld tword [esi + 8]
    fst st2
    fxch st2
    jmp .finish

.op_84:
    fld tword [esi + 20]
    fld1
    fld tword [esi + 8]
    fxch st2
    jmp .finish

.op_85: ffree st0
    jmp .finish
.op_86: fincstp
    jmp .finish
.op_87: fdecstp
    jmp .finish

.op_88:
    movzx eax, word [esi + 46]
    cmp eax, 0
    je .uf0
    cmp eax, 1
    je .uf1
    cmp eax, 2
    je .uf2
    fcom st1
    jmp .finish
.uf0: fadd st0, st1
    jmp .finish
.uf1: fst qword [edi + 36]
    jmp .finish
.uf2: fstp tword [edi + 36]
    jmp .finish

; Extended comparison & pop-comparison variants (89..96)
.op_89: fcomp st1
    jmp .finish
.op_90: fcompp
    jmp .finish
.op_91: fcomp qword [esi + 32]
    jmp .finish
.op_92: fcomp dword [esi + 40]
    jmp .finish
.op_93: fucomp st1
    jmp .finish
.op_94: fucompp
    jmp .finish
.op_95:
    fcomip st0, st1
    pushfd
    pop eax
    and eax, 0x45
    mov [edi + 14], ax
    jmp .finish
.op_96:
    fucomip st0, st1
    pushfd
    pop eax
    and eax, 0x45
    mov [edi + 14], ax
    jmp .finish

; Non-popping integer stores (97..98)
.op_97: fist word [edi + 36]
    jmp .finish
.op_98: fist dword [edi + 36]
    jmp .finish

; Raw 80-bit load/store round-trip vs PC-affected arithmetic (99..100)
.op_99:
    fld tword [esi + 8]
    fstp tword [edi + 36]
    jmp .finish

.op_100:
    fld tword [esi + 20]
    fld tword [esi + 8]
    fadd st0, st1
    jmp .finish

; Exception lifecycle, environment save/restore, FINIT/FNINIT, FWAIT (101..109)
.op_101:
    fdiv st0, st1
    fnstsw word [edi + 46]
    fld1
    faddp st1, st0
    fnstsw word [edi + 48]
    fnclex
    fadd qword [esi + 32]
    jmp .finish

.op_102:
    fdiv st0, st1
    fnstenv [fenv_buf]
    fnstcw word [edi + 54]       ; cw_mid1
    fnstsw word [edi + 46]       ; sw_mid1
    fnclex
    fldcw word [esi + 30]        ; cw2
    fnstsw word [edi + 48]       ; sw_mid2
    fldenv [fenv_buf]
    jmp .finish

.op_103:
    fadd st0, st1
    fnsave [fsave_buf]
    fnstcw word [edi + 54]       ; cw_mid1
    fnstsw word [edi + 46]       ; sw_mid1
    fnstenv [fenv_buf]
    movzx eax, word [fenv_buf + 8]
    mov [edi + 56], ax           ; tw_mid1
    fldcw word [esi + 30]
    fldpi
    fldl2e
    fnstsw word [edi + 48]       ; sw_mid2
    frstor [fsave_buf]
    jmp .finish

.op_104:
    fld tword [esi + 20]
    fld tword [esi + 8]
    fld1
    fldpi
    fxch st2
    ffree st3
    fnsave [fsave_buf]
    fnstcw word [edi + 54]       ; cw_mid1
    fnstsw word [edi + 46]       ; sw_mid1
    fnstenv [fenv_buf]
    movzx eax, word [fenv_buf + 8]
    mov [edi + 56], ax           ; tw_mid1
    fldz
    fdecstp
    fdecstp
    fnstsw word [edi + 48]       ; sw_mid2
    frstor [fsave_buf]
    jmp .finish

.op_105:
    fdiv st0, st1
    fnstsw word [edi + 46]
    fninit
    fnstsw word [edi + 48]
    jmp .finish

.op_106:
    fdiv st0, st1
    fnstsw word [edi + 46]
    jmp .mf_fwait_then_fninit

.op_107:
    fadd st0, st1
    fnstsw word [edi + 46]
    jmp .mf_fwait_only

.op_108:
    movzx eax, word [esi + 46]
    cmp eax, 0
    je .t8_0
    cmp eax, 1
    je .t8_1
    cmp eax, 2
    je .t8_2
    fsqrt
    jmp .t8_wait
.t8_0: fdiv st0, st1
    jmp .t8_wait
.t8_1: fmul st0, st1
    jmp .t8_wait
.t8_2: fadd st0, st1
.t8_wait:
    fnstsw word [edi + 46]
    jmp .mf_fwait_only

.op_109:
    movzx eax, word [esi + 46]
    cmp eax, 0
    je .t9_0
    cmp eax, 1
    je .t9_1
    cmp eax, 2
    je .t9_2
    fsqrt
    jmp .t9_wait
.t9_0: fdiv st0, st1
    jmp .t9_wait
.t9_1: fmul st0, st1
    jmp .t9_wait
.t9_2: fadd st0, st1
.t9_wait:
    fnstsw word [edi + 46]
    jmp .mf_fwait_then_fninit

; Conditional moves (all 8 IA-32 FCMOVcc variants) (110)
.op_110:
    test word [esi + 46], 64
    jz .cmov_stack_ready
    fstp st0
.cmov_stack_ready:
    movzx ecx, word [esi + 46]
    shr ecx, 3
    xor edx, edx
    test ecx, 1
    jz .cmov_no_cf
    or edx, 0x01
.cmov_no_cf:
    test ecx, 2
    jz .cmov_no_pf
    or edx, 0x04
.cmov_no_pf:
    test ecx, 4
    jz .cmov_no_zf
    or edx, 0x40
.cmov_no_zf:
    mov [edi + 14], dx
    pushfd
    pop eax
    and eax, 0xFFFFFFBA
    or eax, edx
    push eax
    movzx ecx, word [esi + 46]
    and ecx, 7
    cmp ecx, 0
    je .cmov_0
    cmp ecx, 1
    je .cmov_1
    cmp ecx, 2
    je .cmov_2
    cmp ecx, 3
    je .cmov_3
    cmp ecx, 4
    je .cmov_4
    cmp ecx, 5
    je .cmov_5
    cmp ecx, 6
    je .cmov_6
    popfd
    fcmovnu st0, st1
    jmp .finish
.cmov_0:
    popfd
    fcmovb st0, st1
    jmp .finish
.cmov_1:
    popfd
    fcmove st0, st1
    jmp .finish
.cmov_2:
    popfd
    fcmovbe st0, st1
    jmp .finish
.cmov_3:
    popfd
    fcmovu st0, st1
    jmp .finish
.cmov_4:
    popfd
    fcmovnb st0, st1
    jmp .finish
.cmov_5:
    popfd
    fcmovne st0, st1
    jmp .finish
.cmov_6:
    popfd
    fcmovnbe st0, st1
    jmp .finish

; Complete integer-memory arithmetic (m16 & m32) (111..121)
.op_111: fiadd word [esi + 44]
    jmp .finish
.op_112: fisub dword [esi + 40]
    jmp .finish
.op_113: fisub word [esi + 44]
    jmp .finish
.op_114: fisubr dword [esi + 40]
    jmp .finish
.op_115: fisubr word [esi + 44]
    jmp .finish
.op_116: fimul dword [esi + 40]
    jmp .finish
.op_117: fimul word [esi + 44]
    jmp .finish
.op_118: fidiv dword [esi + 40]
    jmp .finish
.op_119: fidiv word [esi + 44]
    jmp .finish
.op_120: fidivr dword [esi + 40]
    jmp .finish
.op_121: fidivr word [esi + 44]
    jmp .finish

; Complete integer-memory comparisons (m16 & m32) (122..125)
.op_122: ficom dword [esi + 40]
    jmp .finish
.op_123: ficom word [esi + 44]
    jmp .finish
.op_124: ficomp dword [esi + 40]
    jmp .finish
.op_125: ficomp word [esi + 44]
    jmp .finish

; Self-aliasing ST(0) operations (126)
.op_126:
    movzx eax, word [esi + 46]
    and eax, 7
    cmp eax, 0
    je .sa_0
    cmp eax, 1
    je .sa_1
    cmp eax, 2
    je .sa_2
    cmp eax, 3
    je .sa_3
    cmp eax, 4
    je .sa_4
    cmp eax, 5
    je .sa_5
    cmp eax, 6
    je .sa_6
    fsubr st0, st0
    jmp .finish
.sa_0: fadd st0, st0
    jmp .finish
.sa_1: fsub st0, st0
    jmp .finish
.sa_2: fmul st0, st0
    jmp .finish
.sa_3: fdiv st0, st0
    jmp .finish
.sa_4: fld st0
    jmp .finish
.sa_5: fxch st0
    jmp .finish
.sa_6: fst st0
    jmp .finish

; Live FCOMI/FUCOMI -> FCMOVcc -> FADD m64 pipeline (127)
.op_127:
    test word [esi + 46], 16
    jnz .s127_direct
    test word [esi + 46], 8
    jnz .s127_fucomi
    fcomi st0, st1
    jmp .s127_cap
.s127_fucomi:
    fucomi st0, st1
.s127_cap:
    fnstsw word [edi + 46]
    pushfd
    pop eax
    mov edx, eax
    and edx, 0x45
    mov [edi + 14], dx
    push eax
    movzx ecx, word [esi + 46]
    and ecx, 7
    cmp ecx, 0
    je .s127_0
    cmp ecx, 1
    je .s127_1
    cmp ecx, 2
    je .s127_2
    cmp ecx, 3
    je .s127_3
    cmp ecx, 4
    je .s127_4
    cmp ecx, 5
    je .s127_5
    cmp ecx, 6
    je .s127_6
    popfd
    fcmovnu st0, st1
    jmp .s127_after
.s127_0:
    popfd
    fcmovb st0, st1
    jmp .s127_after
.s127_1:
    popfd
    fcmove st0, st1
    jmp .s127_after
.s127_2:
    popfd
    fcmovbe st0, st1
    jmp .s127_after
.s127_3:
    popfd
    fcmovu st0, st1
    jmp .s127_after
.s127_4:
    popfd
    fcmovnb st0, st1
    jmp .s127_after
.s127_5:
    popfd
    fcmovne st0, st1
    jmp .s127_after
.s127_6:
    popfd
    fcmovnbe st0, st1
    jmp .s127_after
.s127_direct:
    test word [esi + 46], 1
    jnz .s127_direct_nb
    fcomi st0, st1
    fcmovb st0, st1
    jmp .s127_direct_cap
.s127_direct_nb:
    fucomi st0, st1
    fcmovnb st0, st1
.s127_direct_cap:
    pushfd
    pop eax
    and eax, 0x45
    mov [edi + 14], ax
    fnstsw word [edi + 46]
.s127_after:
    fnstsw word [edi + 48]
    fadd qword [esi + 32]
    jmp .finish

; Classic Win32/D3D9 compare -> FNSTSW AX -> SAHF sequence (128)
.op_128:
    test word [esi + 46], 4
    jz .s128_no_pre
    fadd st0, st1
.s128_no_pre:
    movzx ecx, word [esi + 46]
    and ecx, 3
    cmp ecx, 0
    je .s128_fcom
    cmp ecx, 1
    je .s128_fucom
    cmp ecx, 2
    je .s128_ftst
    fxam
    jmp .s128_sw
.s128_fcom:
    fcom st1
    jmp .s128_sw
.s128_fucom:
    fucom st1
    jmp .s128_sw
.s128_ftst:
    ftst
.s128_sw:
    fnstsw ax
    mov [edi + 46], ax
    sahf
    pushfd
    pop eax
    and eax, 0x45
    mov [edi + 14], ax
    fnstsw word [edi + 48]
    jmp .finish

; Extended trig quadrant/boundary stress (129)
.op_129:
    movzx ecx, word [esi + 46]
    and ecx, 3
    cmp ecx, 0
    je .s129_sin
    cmp ecx, 1
    je .s129_cos
    cmp ecx, 2
    je .s129_sincos
    fptan
    jmp .finish
.s129_sin:
    fsin
    jmp .finish
.s129_cos:
    fcos
    jmp .finish
.s129_sincos:
    fsincos
    jmp .finish

; JOTR-style FLDCW toggle + FISTP/FST/FADD/FMUL chains (130)
.op_130:
    movzx ecx, word [esi + 46]
    and ecx, 3
    cmp ecx, 0
    je .s130_m0
    cmp ecx, 1
    je .s130_m1
    cmp ecx, 2
    je .s130_m2
    fldcw word [esi + 30]
    fsub qword [esi + 32]
    fld st0
    fistp qword [edi + 36]
    fnstsw word [edi + 46]
    fldcw word [esi + 6]
    fmul dword [esi + 40]
    jmp .finish
.s130_m0:
    fldcw word [esi + 30]
    fadd qword [esi + 32]
    fld st0
    fistp dword [edi + 36]
    fnstsw word [edi + 46]
    fldcw word [esi + 6]
    fmul dword [esi + 40]
    jmp .finish
.s130_m1:
    fldcw word [esi + 30]
    fst dword [edi + 36]
    fnstsw word [edi + 46]
    fldcw word [esi + 6]
    fadd dword [esi + 40]
    fst qword [edi + 36]
    jmp .finish
.s130_m2:
    fmul st0, st1
    fldcw word [esi + 30]
    fld st0
    fistp word [edi + 36]
    fnstsw word [edi + 46]
    fldcw word [esi + 6]
    fadd qword [esi + 32]
    jmp .finish

; Multi-iteration FPREM / FPREM1 reduction chain (131)
.op_131:
    movzx edx, word [esi + 46]
    and edx, 1
    mov ecx, 4
.s131_loop:
    test edx, edx
    jnz .s131_p1
    fprem
    jmp .s131_chk
.s131_p1:
    fprem1
.s131_chk:
    fnstsw ax
    cmp ecx, 4
    jne .s131_notfirst
    mov [edi + 46], ax
.s131_notfirst:
    test ax, 0x0400
    jz .s131_done
    dec ecx
    jnz .s131_loop
.s131_done:
    fnstsw word [edi + 48]
    jmp .finish

; Wide conversion & scaling chains (132)
.op_132:
    movzx ecx, word [esi + 46]
    and ecx, 3
    cmp ecx, 0
    je .s132_m0
    cmp ecx, 1
    je .s132_m1
    cmp ecx, 2
    je .s132_m2
    fxtract
    fxch st1
    fscale
    fstp tword [edi + 36]
    jmp .finish
.s132_m0:
    fild qword [esi + 32]
    fadd st0, st1
    fld st0
    fistp qword [edi + 36]
    jmp .finish
.s132_m1:
    fbld tword [esi + 48]
    fld st0
    fbstp tword [edi + 36]
    jmp .finish
.s132_m2:
    fscale
    fld st0
    fistp qword [edi + 36]
    jmp .finish

; Guarded waiting instructions: isr_mf redirects EIP in [begin, end) to mf_trap_recover
.mf_fwait_begin:
.mf_fwait_only:
    fwait
    jmp .finish
.mf_fwait_then_fninit:
    fwait
    fninit
    jmp .finish
.mf_fwait_end:
.mf_trap_recover:
    mov byte [edi + 52], 1       ; faulted = 1 (#MF trapped)

.finish:
    fnstenv [fenv_buf]
    movzx eax, word [fenv_buf + 0]
    mov [edi + 8], ax            ; cw_after
    movzx eax, word [fenv_buf + 4]
    mov [edi + 10], ax           ; sw_after
    movzx ecx, word [fenv_buf + 8]
    mov [edi + 12], cx           ; tw_after
    mov edx, eax
    shr edx, 11
    and dl, 7
    mov [edi + 51], dl           ; top_after

    fstp tword [edi + 16]        ; st0
    fstp tword [edi + 26]        ; st1
    jmp .epilogue

.invalid_op:
    mov byte [edi + 52], 1

.epilogue:
    fninit
    pop ebp
    pop ebx
    ret

align 16
res_hdr:       db "X87RES01", 0, 0, 0, 0, 0, 0, 0, 0
res_end_magic: db "X87END01"
align 4
case_count:    dd 0
case_ptr:      dd 0
align 16
fenv_buf:      times 32 db 0
align 16
fsave_buf:     times 112 db 0
align 16
res_buf:       times 64 db 0
align 16
idt_table:     times 32*8 db 0
idt_desc:
    dw 32*8 - 1
    dd idt_table
