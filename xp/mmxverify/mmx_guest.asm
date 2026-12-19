; Y2KBox 32-bit Multiboot MMX/SSE1-MMX/SSE2-MMX Verification Guest Runner
;
; Reads an MmxCaseFileHeader + MmxTestCase[N] binary corpus passed via QEMU
; -initrd, executes every test case using explicit 32-bit IA-32 Pentium 4
; Northwood MMX/SSE/SSE2 instructions matching xp/mmxverify/mmx_hw_ops.S
; instruction-for-instruction, streams framed 256-byte MmxTestResult records
; to isa-debugcon (port 0x402), and exits via port 0xf4.
;
; Build: nasm -fbin xp/mmxverify/mmx_guest.asm -o mmx_guest.bin
;
; SPDX-License-Identifier: GPL-2.0-or-later

bits 32
org 0x00100000

MB_MAGIC    equ 0x1BADB002
MB_FLAGS    equ 0x00010000          ; AOUT kludge
MB_CHECKSUM equ -(MB_MAGIC + MB_FLAGS)

; MmxTestCase offsets (128 bytes)
TC_CASE_ID  equ 0
TC_OP_ID    equ 4
TC_EXTRA    equ 6
TC_FLAGS    equ 8
TC_X87_CW   equ 10
TC_MXCSR    equ 12
TC_MM0      equ 16
TC_MM1      equ 24
TC_MM2      equ 32
TC_MM3      equ 40
TC_XMM0     equ 48
TC_XMM1     equ 64
TC_MEM_IN   equ 80
TC_GPR_IN   equ 96
TC_EXTRA2   equ 100
TC_PRELOAD  equ 104

; MmxTestResult offsets (256 bytes)
RES_CASE_ID equ 0
RES_OP_ID   equ 4
RES_CW      equ 6
RES_SW      equ 8
RES_TW      equ 10
RES_FTW     equ 12
RES_TOP     equ 13
RES_FAULTED equ 14
RES_FLAGS   equ 15
RES_MX_PRE  equ 16
RES_MX_POST equ 20
RES_GPR_OUT equ 24
RES_EMMS    equ 28
RES_ST0     equ 32
RES_XMM0    equ 112
RES_MEM_OUT equ 240

; Helper macros matching mmx_hw_ops.S instruction-for-instruction
%macro MMX_BIN_OP 2
%1:
    cmp edx, 1
    je %%mem
    cmp edx, 2
    je %%self
    %2 mm0, mm1
    jmp capture_state
%%mem:
    %2 mm0, qword [memin_buf]
    jmp capture_state
%%self:
    %2 mm0, mm0
    jmp capture_state
%endmacro

%macro MMX_PUNPCKL_OP 2
%1:
    cmp edx, 1
    je %%mem
    cmp edx, 2
    je %%self
    %2 mm0, mm1
    jmp capture_state
%%mem:
    %2 mm0, dword [memin_buf]
    jmp capture_state
%%self:
    %2 mm0, mm0
    jmp capture_state
%endmacro

%macro MMX_SHIFT_OP 2
%1:
    cmp edx, 0
    je %%r
    cmp edx, 1
    je %%m
    cmp edx, 2
    je %%i0
    cmp edx, 3
    je %%i1
    cmp edx, 4
    je %%i7
    cmp edx, 5
    je %%i15
    cmp edx, 6
    je %%i31
    %2 mm0, 64
    jmp capture_state
%%r:
    %2 mm0, mm1
    jmp capture_state
%%m:
    %2 mm0, qword [memin_buf]
    jmp capture_state
%%i0:
    %2 mm0, 0
    jmp capture_state
%%i1:
    %2 mm0, 1
    jmp capture_state
%%i7:
    %2 mm0, 7
    jmp capture_state
%%i15:
    %2 mm0, 15
    jmp capture_state
%%i31:
    %2 mm0, 31
    jmp capture_state
%endmacro

; Multiboot header at 0x00100000
align 4
mb_header:
    dd MB_MAGIC
    dd MB_FLAGS
    dd MB_CHECKSUM
    dd mb_header
    dd mb_header
    dd 0
    dd 0
    dd _start

_start:
    cli
    mov esp, 0x00090000

    ; Enable x87 FPU (clear EM=bit2, TS=bit3; set MP=bit1, NE=bit5)
    mov eax, cr0
    and eax, 0xFFFFFFF3
    or  eax, 0x00000022
    mov cr0, eax

    ; Enable SSE/SSE2 FXSAVE/FXRSTOR (OSFXSR=bit9, OSXMMEXCPT=bit10)
    mov eax, cr4
    or  eax, 0x00000600
    mov cr4, eax

    ; Multiboot module list: [ebx+20]=mods_count, [ebx+24]=mods_addr
    mov eax, [ebx + 20]
    test eax, eax
    jz .fatal
    mov esi, [ebx + 24]
    mov ebp, [esi + 0]              ; mod_start -> MmxCaseFileHeader

    ; Verify header magic "MMXCAS01"
    cmp dword [ebp + 0], 0x43584D4D ; "MMXC"
    jne .fatal
    cmp dword [ebp + 4], 0x31305341 ; "AS01"
    jne .fatal

    mov ecx, [ebp + 8]              ; case count
    mov [case_count], ecx
    lea esi, [ebp + 24]             ; first MmxTestCase*
    mov [case_ptr], esi

    ; Emit framed result header: "MMXRES01", count, 0
    mov [res_hdr + 8], ecx
    mov dword [res_hdr + 12], 0
    mov esi, res_hdr
    mov ecx, 16
    mov dx, 0x402
    rep outsb

    mov ecx, [case_count]
    test ecx, ecx
    jz .done_all

.case_loop:
    mov [case_rem], ecx
    mov esi, [case_ptr]             ; esi = MmxTestCase*
    mov ebx, res_buf                ; ebx = MmxTestResult*

    ; Zero 256-byte res_buf
    xor eax, eax
    mov ecx, 64
    mov edi, ebx
    rep stosd

    ; Copy case_id & op_id; initialize memin_buf and res_buf.mem_out from tc->mem_in
    mov eax, [esi + TC_CASE_ID]
    mov [ebx + RES_CASE_ID], eax
    mov ax, [esi + TC_OP_ID]
    mov [ebx + RES_OP_ID], ax

    movdqu xmm0, [esi + TC_MEM_IN]
    movdqa [memin_buf], xmm0
    movdqu [ebx + RES_MEM_OUT], xmm0

    mov dword [emms_acc], 0

    ; Clean architectural baseline: zero all 8 physical ST0..ST7/MM0..MM7 regs, then fninit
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

    ldmxcsr [esi + TC_MXCSR]
    stmxcsr [ebx + RES_MX_PRE]

    movdqu xmm0, [esi + TC_XMM0]
    movdqu xmm1, [esi + TC_XMM1]

    movzx eax, word [esi + TC_OP_ID]
    cmp eax, 71
    jae .dispatch

    test word [esi + TC_FLAGS], 4
    jz .no_preload
    fld tword [esi + TC_PRELOAD]
    fld1
.no_preload:
    movq mm0, [esi + TC_MM0]
    movq mm1, [esi + TC_MM1]
    movq mm2, [esi + TC_MM2]
    movq mm3, [esi + TC_MM3]

.dispatch:
    movzx eax, word [esi + TC_OP_ID]
    cmp eax, 76
    jae capture_state
    movzx edx, word [esi + TC_EXTRA]
    jmp dword [op_jtbl + eax * 4]

; ==================== A. Data Movement (0..5) ====================
op_0: ; MOVD
    cmp edx, 1
    je .ldm
    cmp edx, 2
    je .stm
    mov eax, [esi + TC_GPR_IN]
    movd mm0, eax
    movd eax, mm0
    mov [ebx + RES_GPR_OUT], eax
    jmp capture_state
.ldm:
    movd mm0, dword [memin_buf]
    movd eax, mm0
    mov [ebx + RES_GPR_OUT], eax
    jmp capture_state
.stm:
    movd dword [ebx + RES_MEM_OUT], mm0
    jmp capture_state

op_1: ; MOVQ
    cmp edx, 1
    je .ldm
    cmp edx, 2
    je .stm
    cmp edx, 3
    je .self
    movq mm0, mm1
    jmp capture_state
.ldm:
    movq mm0, qword [memin_buf]
    jmp capture_state
.stm:
    movq qword [ebx + RES_MEM_OUT], mm0
    jmp capture_state
.self:
    movq mm0, mm0
    jmp capture_state

op_2: ; MOVNTQ
    movntq qword [ebx + RES_MEM_OUT], mm0
    sfence
    jmp capture_state

op_3: ; MOVQ2DQ
    movq2dq xmm0, mm0
    jmp capture_state

op_4: ; MOVDQ2Q
    movdq2q mm0, xmm0
    jmp capture_state

op_5: ; MASKMOVQ
    lea edi, [ebx + RES_MEM_OUT]
    maskmovq mm0, mm1
    sfence
    jmp capture_state

; ==================== B. Packed Add & Sub (6..21) ====================
MMX_BIN_OP op_6,  paddb
MMX_BIN_OP op_7,  paddw
MMX_BIN_OP op_8,  paddd
MMX_BIN_OP op_9,  paddq
MMX_BIN_OP op_10, paddsb
MMX_BIN_OP op_11, paddsw
MMX_BIN_OP op_12, paddusb
MMX_BIN_OP op_13, paddusw
MMX_BIN_OP op_14, psubb
MMX_BIN_OP op_15, psubw
MMX_BIN_OP op_16, psubd
MMX_BIN_OP op_17, psubq
MMX_BIN_OP op_18, psubsb
MMX_BIN_OP op_19, psubsw
MMX_BIN_OP op_20, psubusb
MMX_BIN_OP op_21, psubusw

; ==================== C. Multiply & Multiply-Add (22..26) ====================
MMX_BIN_OP op_22, pmullw
MMX_BIN_OP op_23, pmulhw
MMX_BIN_OP op_24, pmulhuw
MMX_BIN_OP op_25, pmuludq
MMX_BIN_OP op_26, pmaddwd

; ==================== D. Logical & Compare (27..36) ====================
MMX_BIN_OP op_27, pand
MMX_BIN_OP op_28, pandn
MMX_BIN_OP op_29, por
MMX_BIN_OP op_30, pxor
MMX_BIN_OP op_31, pcmpeqb
MMX_BIN_OP op_32, pcmpeqw
MMX_BIN_OP op_33, pcmpeqd
MMX_BIN_OP op_34, pcmpgtb
MMX_BIN_OP op_35, pcmpgtw
MMX_BIN_OP op_36, pcmpgtd

; ==================== E. Pack & Unpack (37..45) ====================
MMX_BIN_OP     op_37, packsswb
MMX_BIN_OP     op_38, packuswb
MMX_BIN_OP     op_39, packssdw
MMX_PUNPCKL_OP op_40, punpcklbw
MMX_PUNPCKL_OP op_41, punpcklwd
MMX_PUNPCKL_OP op_42, punpckldq
MMX_BIN_OP     op_43, punpckhbw
MMX_BIN_OP     op_44, punpckhwd
MMX_BIN_OP     op_45, punpckhdq

; ==================== F. Packed Shifts (46..53) ====================
MMX_SHIFT_OP op_46, psllw
MMX_SHIFT_OP op_47, pslld
MMX_SHIFT_OP op_48, psllq
MMX_SHIFT_OP op_49, psrlw
MMX_SHIFT_OP op_50, psrld
MMX_SHIFT_OP op_51, psrlq
MMX_SHIFT_OP op_52, psraw
MMX_SHIFT_OP op_53, psrad

; ==================== G. SSE1-MMX Integer Extensions (54..64) ====================
MMX_BIN_OP op_54, pavgb
MMX_BIN_OP op_55, pavgw
MMX_BIN_OP op_56, pminub
MMX_BIN_OP op_57, pmaxub
MMX_BIN_OP op_58, pminsw
MMX_BIN_OP op_59, pmaxsw
MMX_BIN_OP op_60, psadbw

op_61: ; PSHUFW
    cmp edx, 0
    je .m0
    cmp edx, 1
    je .m1
    cmp edx, 2
    je .m2
    cmp edx, 3
    je .m3
    cmp edx, 4
    je .m4
    cmp edx, 5
    je .m5
    cmp edx, 6
    je .m6
    pshufw mm0, mm0, 0xC6
    jmp capture_state
.m0:
    pshufw mm0, mm1, 0xE4
    jmp capture_state
.m1:
    pshufw mm0, mm1, 0x1B
    jmp capture_state
.m2:
    pshufw mm0, mm1, 0x00
    jmp capture_state
.m3:
    pshufw mm0, mm1, 0xFF
    jmp capture_state
.m4:
    pshufw mm0, mm1, 0xB1
    jmp capture_state
.m5:
    pshufw mm0, mm1, 0x4E
    jmp capture_state
.m6:
    pshufw mm0, qword [memin_buf], 0x39
    jmp capture_state

op_62: ; PINSRW
    mov eax, [esi + TC_GPR_IN]
    cmp edx, 0
    je .m0
    cmp edx, 1
    je .m1
    cmp edx, 2
    je .m2
    cmp edx, 3
    je .m3
    cmp edx, 4
    je .m4
    cmp edx, 5
    je .m5
    cmp edx, 6
    je .m6
    pinsrw mm0, word [memin_buf + 6], 3
    jmp capture_state
.m0:
    pinsrw mm0, eax, 0
    jmp capture_state
.m1:
    pinsrw mm0, eax, 1
    jmp capture_state
.m2:
    pinsrw mm0, eax, 2
    jmp capture_state
.m3:
    pinsrw mm0, eax, 3
    jmp capture_state
.m4:
    pinsrw mm0, word [memin_buf + 0], 0
    jmp capture_state
.m5:
    pinsrw mm0, word [memin_buf + 2], 1
    jmp capture_state
.m6:
    pinsrw mm0, word [memin_buf + 4], 2
    jmp capture_state

op_63: ; PEXTRW
    cmp edx, 0
    je .m0
    cmp edx, 1
    je .m1
    cmp edx, 2
    je .m2
    pextrw eax, mm0, 3
    mov [ebx + RES_GPR_OUT], eax
    jmp capture_state
.m0:
    pextrw eax, mm0, 0
    mov [ebx + RES_GPR_OUT], eax
    jmp capture_state
.m1:
    pextrw eax, mm0, 1
    mov [ebx + RES_GPR_OUT], eax
    jmp capture_state
.m2:
    pextrw eax, mm0, 2
    mov [ebx + RES_GPR_OUT], eax
    jmp capture_state

op_64: ; PMOVMSKB
    pmovmskb eax, mm0
    mov [ebx + RES_GPR_OUT], eax
    jmp capture_state

; ==================== H. MMX <-> SSE/SSE2 FP Conversions (65..70) ====================
op_65: ; CVTPI2PS
    cmp edx, 1
    je .m
    cvtpi2ps xmm0, mm0
    jmp capture_state
.m:
    cvtpi2ps xmm0, qword [memin_buf]
    jmp capture_state

op_66: ; CVTPS2PI
    cmp edx, 1
    je .m
    cvtps2pi mm0, xmm0
    jmp capture_state
.m:
    cvtps2pi mm0, qword [memin_buf]
    jmp capture_state

op_67: ; CVTTPS2PI
    cmp edx, 1
    je .m
    cvttps2pi mm0, xmm0
    jmp capture_state
.m:
    cvttps2pi mm0, qword [memin_buf]
    jmp capture_state

op_68: ; CVTPI2PD
    cmp edx, 1
    je .m
    cvtpi2pd xmm0, mm0
    jmp capture_state
.m:
    cvtpi2pd xmm0, qword [memin_buf]
    jmp capture_state

op_69: ; CVTPD2PI
    cmp edx, 1
    je .m
    cvtpd2pi mm0, xmm0
    jmp capture_state
.m:
    cvtpd2pi mm0, oword [memin_buf]
    jmp capture_state

op_70: ; CVTTPD2PI
    cmp edx, 1
    je .m
    cvttpd2pi mm0, xmm0
    jmp capture_state
.m:
    cvttpd2pi mm0, oword [memin_buf]
    jmp capture_state

; ==================== I. Architectural Sequences (71..75) ====================
op_71: ; SEQ_X87_ALIAS
    fld tword [esi + TC_PRELOAD]
    fld1
    fld tword [esi + TC_PRELOAD]
    fld1
    cmp edx, 0
    je .m0
    cmp edx, 1
    je .m1
    cmp edx, 2
    je .m2
    cmp edx, 3
    je .m3
    cmp edx, 4
    je .m4
    cmp edx, 5
    je .m5
    cmp edx, 6
    je .m6
    movq mm0, [esi + TC_MM0]
    punpcklbw mm0, dword [memin_buf]
    movq mm2, [esi + TC_MM1]
    jmp capture_state
.m0:
    movq mm0, [esi + TC_MM0]
    movq mm3, [esi + TC_MM1]
    paddw mm0, mm3
    jmp capture_state
.m1:
    movq mm0, [esi + TC_MM0]
    pmulhw mm0, qword [memin_buf]
    jmp capture_state
.m2:
    movq mm1, [esi + TC_MM0]
    pxor mm1, qword [esi + TC_MM1]
    jmp capture_state
.m3:
    mov eax, [esi + TC_GPR_IN]
    movd mm2, eax
    jmp capture_state
.m4:
    movdq2q mm0, xmm0
    movdq2q mm3, xmm1
    jmp capture_state
.m5:
    cvtps2pi mm0, xmm0
    jmp capture_state
.m6:
    cvtpd2pi mm1, xmm1
    jmp capture_state

op_72: ; SEQ_EMMS_X87_CHAIN
    movq mm0, [esi + TC_MM0]
    movq mm1, [esi + TC_MM1]
    movq mm2, [esi + TC_MM2]
    movq mm3, [esi + TC_MM3]
    pmulhw mm0, mm1
    pmaddwd mm2, mm3
    paddd mm0, mm2
    movq [ebx + RES_MEM_OUT + 8], mm0
    fxsave [fxsave_buf]
    movzx eax, byte [fxsave_buf + 4]
    mov [emms_acc], eax
    emms
    fxsave [fxsave_buf]
    movzx eax, byte [fxsave_buf + 4]
    shl eax, 8
    or [emms_acc], eax
    fldcw [esi + TC_X87_CW]
    fld tword [esi + TC_PRELOAD]
    cmp edx, 1
    je .m1
    cmp edx, 2
    je .m2
    cmp edx, 3
    je .m3
    fsin
    fld st0
    fistp dword [ebx + RES_MEM_OUT]
    jmp .sw
.m1:
    fld1
    faddp st1, st0
    fsin
    fld st0
    fistp dword [ebx + RES_MEM_OUT]
    jmp .sw
.m2:
    fld1
    fadd st0, st0
    fmulp st1, st0
    fsin
    fld st0
    fistp dword [ebx + RES_MEM_OUT]
    jmp .sw
.m3:
    fsin
    fld1
    faddp st1, st0
    fld st0
    fistp dword [ebx + RES_MEM_OUT]
.sw:
    fnstsw ax
    and eax, 0x387F
    shl eax, 16
    or [emms_acc], eax
    jmp capture_state

op_73: ; SEQ_XMM_CACHE_MIX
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

    movq mm0, [esi + TC_MM0]
    movq mm1, [esi + TC_MM1]
    movq mm2, [esi + TC_MM2]
    movq mm3, [esi + TC_MM3]
    pmulhw mm0, mm1
    pmaddwd mm2, mm3

    cmp edx, 1
    je .m1
    cmp edx, 2
    je .m2
    cmp edx, 3
    je .m3

    addps  xmm0, xmm4
    mulps  xmm1, xmm5
    shufps xmm6, xmm7, 0x8D
    addps  xmm2, xmm6
    mulps  xmm3, xmm0
    movq2dq xmm4, mm0
    movdq2q mm1, xmm5
    paddd  mm0, mm1
    movq [ebx + RES_MEM_OUT], mm0
    emms
    fldcw [esi + TC_X87_CW]
    fld tword [esi + TC_PRELOAD]
    fld1
    faddp st1, st0
    jmp capture_state

.m1:
    paddd  xmm0, xmm7
    pxor   xmm1, xmm6
    pshufd xmm4, xmm5, 0x39
    cvtpi2ps xmm2, mm0
    paddw  mm0, mm2
    movq2dq xmm5, mm0
    movdq2q mm3, xmm4
    paddq  mm0, mm3
    jmp capture_state

.m2:
    mulps  xmm0, xmm1
    addps  xmm4, xmm5
    shufps xmm7, xmm6, 0x4E
    cvtps2pi mm0, xmm0
    paddd  mm0, mm2
    movq [ebx + RES_MEM_OUT + 8], mm0
    emms
    fldcw [esi + TC_X87_CW]
    fld tword [esi + TC_PRELOAD]
    fld st0
    fistp dword [ebx + RES_MEM_OUT]
    jmp capture_state

.m3:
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
    jmp capture_state

op_74: ; SEQ_8REG_PIPELINE
    movq mm0, [esi + TC_MM0]
    movq mm1, [esi + TC_MM1]
    movq mm2, [esi + TC_MM2]
    movq mm3, [esi + TC_MM3]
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
    movq [ebx + RES_MEM_OUT], mm0
    movq [ebx + RES_MEM_OUT + 8], mm6
    jmp capture_state

op_75: ; SEQ_DEFER_ENTER_MMX
    fld tword [esi + TC_PRELOAD]
    fld1
    fld tword [esi + TC_PRELOAD]
    cmp edx, 1
    je .m1
    cmp edx, 2
    je .m2
    cmp edx, 3
    je .m3
    movq [ebx + RES_MEM_OUT], mm0
    jmp capture_state
.m1:
    movd eax, mm0
    mov [ebx + RES_GPR_OUT], eax
    jmp capture_state
.m2:
    pmovmskb eax, mm0
    mov [ebx + RES_GPR_OUT], eax
    jmp capture_state
.m3:
    cvtpi2ps xmm0, mm0
    jmp capture_state

; ==================== Capture & Stream Result ====================
capture_state:
    fxsave [fxsave_buf]
    fnstenv [fnstenv_buf]

    mov ax, [fxsave_buf + 0]
    mov [ebx + RES_CW], ax
    mov ax, [fxsave_buf + 2]
    mov [ebx + RES_SW], ax
    movzx edx, ax
    shr edx, 11
    and edx, 7
    mov [ebx + RES_TOP], dl
    mov al, [fxsave_buf + 4]
    mov [ebx + RES_FTW], al
    mov ax, [fnstenv_buf + 8]
    mov [ebx + RES_TW], ax
    mov eax, [fxsave_buf + 24]
    mov [ebx + RES_MX_POST], eax
    mov eax, [emms_acc]
    mov [ebx + RES_EMMS], eax

    ; Copy 8 x 10-byte ST(0..7)/MM(0..7)
    xor ecx, ecx
    mov edx, fxsave_buf + 32
    lea edi, [ebx + RES_ST0]
.copy_st:
    mov eax, [edx + 0]
    mov [edi + 0], eax
    mov eax, [edx + 4]
    mov [edi + 4], eax
    mov ax, [edx + 8]
    mov [edi + 8], ax
    add edx, 16
    add edi, 10
    inc ecx
    cmp ecx, 8
    jb .copy_st

    ; Copy 8 x 16-byte XMM(0..7)
    xor ecx, ecx
    mov edx, fxsave_buf + 160
    lea edi, [ebx + RES_XMM0]
.copy_xmm:
    movdqa xmm0, [edx]
    movdqu [edi], xmm0
    add edx, 16
    add edi, 16
    inc ecx
    cmp ecx, 8
    jb .copy_xmm

    emms

    ; Stream 256-byte MmxTestResult to port 0x402
    mov esi, res_buf
    mov ecx, 256
    mov dx, 0x402
    rep outsb

    add dword [case_ptr], 128
    mov ecx, [case_rem]
    dec ecx
    jnz .case_loop

.done_all:
    ; Emit 8-byte "MMXEND01" trailer
    mov esi, end_magic
    mov ecx, 8
    mov dx, 0x402
    rep outsb

    ; Clean exit (QEMU isa-debug-exit: exit code = (0 << 1) | 1 = 1)
    xor eax, eax
    out 0xf4, eax
    jmp .halt

.fatal:
    mov eax, 1
    out 0xf4, eax
.halt:
    cli
    hlt
    jmp .halt

align 4
op_jtbl:
    dd op_0,  op_1,  op_2,  op_3,  op_4,  op_5,  op_6,  op_7
    dd op_8,  op_9,  op_10, op_11, op_12, op_13, op_14, op_15
    dd op_16, op_17, op_18, op_19, op_20, op_21, op_22, op_23
    dd op_24, op_25, op_26, op_27, op_28, op_29, op_30, op_31
    dd op_32, op_33, op_34, op_35, op_36, op_37, op_38, op_39
    dd op_40, op_41, op_42, op_43, op_44, op_45, op_46, op_47
    dd op_48, op_49, op_50, op_51, op_52, op_53, op_54, op_55
    dd op_56, op_57, op_58, op_59, op_60, op_61, op_62, op_63
    dd op_64, op_65, op_66, op_67, op_68, op_69, op_70, op_71
    dd op_72, op_73, op_74, op_75

res_hdr:
    db "MMXRES01"
    dd 0, 0
end_magic:
    db "MMXEND01"

align 16
memin_buf:   times 16 db 0
align 16
fxsave_buf:  times 512 db 0
align 16
fnstenv_buf: times 32 db 0
align 16
res_buf:     times 256 db 0
align 4
case_count:  dd 0
case_rem:    dd 0
case_ptr:    dd 0
emms_acc:    dd 0
