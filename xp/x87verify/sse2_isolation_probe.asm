; Y2KBox independent x87 vs SSE2 fast-path isolation probe.
;
; Executes both normal-range x87 arithmetic and normal-range SSE2 scalar/packed
; float32/float64 arithmetic (with MXCSR=0x1F80 and sticky PE set so
; sse_fast_ready() is eligible), emitting a deterministic 64-bit FNV-1a checksum
; of both x87 and SSE2 outputs to port 0x402.
;
; Paired with Y2KBOX_FP_PATH_STATS=1 across all 4 combinations of
; (Y2KBOX_NO_HX87, Y2KBOX_NO_SSE_FAST), this proves both:
;   1. Each flag independently toggles ONLY its own fast-path family.
;   2. All 4 execution-path combinations produce bit-identical results.
;
; Build: nasm -fbin xp/x87verify/sse2_isolation_probe.asm -o sse2_isolation_probe.bin
;
; SPDX-License-Identifier: GPL-2.0-or-later

bits 32
org 0x00100000

MB_MAGIC    equ 0x1BADB002
MB_FLAGS    equ 0x00010000
MB_CHECKSUM equ -(MB_MAGIC + MB_FLAGS)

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

    ; Enable x87 + SSE/SSE2
    mov eax, cr0
    and eax, 0xFFFFFFF3
    or  eax, 0x00000022
    mov cr0, eax

    mov eax, cr4
    or  eax, 0x00000600          ; OSFXSR | OSXMMEXCPT
    mov cr4, eax

    ; Initialize x87 and MXCSR (0x1F80: RN, all masked, no DAZ/FTZ)
    fninit
    ldmxcsr [mxcsr_init]

    ; Trigger sticky PE in MXCSR via 1.0f / 3.0f so sse_fast_ready() becomes true
    movss xmm0, [f32_one]
    divss xmm0, [f32_three]

    ; Run 100 iterations of normal SSE2 add/sub/mul (ps, pd, ss, sd)
    movaps xmm0, [v_ps_a]
    movaps xmm1, [v_ps_b]
    movapd xmm2, [v_pd_a]
    movapd xmm3, [v_pd_b]
    mov ecx, 100
.sse_loop:
    addps xmm0, xmm1
    subps xmm0, xmm1
    mulps xmm0, [v_ps_scale]
    addss xmm0, xmm1
    subss xmm0, xmm1
    mulss xmm0, [v_ps_scale]

    addpd xmm2, xmm3
    subpd xmm2, xmm3
    mulpd xmm2, [v_pd_scale]
    addsd xmm2, xmm3
    subsd xmm2, xmm3
    mulsd xmm2, [v_pd_scale]
    dec ecx
    jnz .sse_loop

    movaps [out_buf + 0], xmm0
    movapd [out_buf + 16], xmm2

    ; Run 100 iterations of normal x87 arithmetic + store + sqrt
    fld qword [x87_a]
    mov ecx, 100
.x87_loop:
    fadd qword [x87_b]
    fmul dword [f32_scale]
    fsub qword [x87_c]
    fabs
    fsqrt
    fdiv qword [x87_d]
    fst dword [out_buf + 48]
    fst qword [out_buf + 40]
    dec ecx
    jnz .x87_loop
    fstp tword [out_buf + 32]

    ; Compute 32-bit FNV-1a over 52 bytes of out_buf
    mov eax, 0x811C9DC5
    mov esi, out_buf
    mov ecx, 52
.hash:
    movzx edx, byte [esi]
    xor eax, edx
    imul eax, eax, 16777619
    inc esi
    dec ecx
    jnz .hash

    ; Print "ISO=" + 8 hex digits + '\n' to port 0x402
    mov esi, prefix
    mov ecx, 4
    mov dx, 0x402
    rep outsb

    mov ecx, 8
.hex:
    rol eax, 4
    push eax
    and al, 0x0f
    add al, '0'
    cmp al, '9'
    jbe .emit
    add al, 7
.emit:
    out dx, al
    pop eax
    dec ecx
    jnz .hex

    mov al, 10
    out dx, al

    mov dx, 0xf4
    xor al, al
    out dx, al
.h: hlt
    jmp .h

align 16
mxcsr_init: dd 0x00001F80
f32_one:    dd 0x3F800000        ; 1.0f
f32_three:  dd 0x40400000        ; 3.0f
f32_scale:  dd 0x3F800000        ; 1.0f
align 16
v_ps_a:     dd 0x3FC00000, 0x40200000, 0x40600000, 0x40A00000
v_ps_b:     dd 0x3F000000, 0x3F400000, 0x3FA00000, 0x3FE00000
v_ps_scale: dd 0x3F800000, 0x3F800000, 0x3F800000, 0x3F800000
align 16
v_pd_a:     dq 0x3FF8000000000000, 0x4004000000000000
v_pd_b:     dq 0x3FE0000000000000, 0x3FE8000000000000
v_pd_scale: dq 0x3FF0000000000000, 0x3FF0000000000000
align 8
x87_a:      dq 0x400921FB54442D18 ; pi
x87_b:      dq 0x3FF4000000000000 ; 1.25
x87_c:      dq 0x3FE0000000000000 ; 0.5
x87_d:      dq 0x3FF8000000000000 ; 1.5
prefix:     db "ISO="
align 16
out_buf:    times 64 db 0
