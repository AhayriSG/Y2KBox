; Y2KBox independent x87 vs SSE2 fast-path isolation & differential probe.
;
; Executes non-trivial normal-range x87 arithmetic and non-trivial normal-range
; SSE2 scalar/packed float32/float64 arithmetic (all 12 native SSE2 fast-path
; ops: add/sub/mul ps/pd/ss/sd, with MXCSR=0x1F80 + sticky PE set so
; sse_fast_ready() is eligible, plus MXCSR capture), emitting three separate
; deterministic 32-bit FNV-1a checksums to port 0x402:
;   X87=<hex>  (checksum of x87 outputs + x87 SW)
;   SSE=<hex>  (checksum of SSE/SSE2 outputs + MXCSR)
;   ISO=<hex>  (combined checksum over both)
;
; Paired with Y2KBOX_FP_PATH_STATS=1 across all 4 combinations of
; (Y2KBOX_NO_HX87, Y2KBOX_NO_SSE_FAST) plus legacy XPQEMU_NO_HX87=1, this proves:
;   1. Each flag independently toggles ONLY its own fast-path family.
;   2. Isolated native x87 (0/1) matches SoftFloat (1/1) bit-for-bit.
;   3. Isolated native SSE/SSE2 (1/0) matches SoftFloat (1/1) bit-for-bit.
;   4. Combined fast paths (0/0) match SoftFloat (1/1) bit-for-bit.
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

    ; Run 100 iterations of non-trivial normal SSE/SSE2 add/sub/mul (ps, pd, ss, sd)
    ; with mixed signs and non-power-of-two rounding-sensitive factors.
    movaps xmm0, [v_ps_a]
    movaps xmm1, [v_ps_b]
    movapd xmm2, [v_pd_a]
    movapd xmm3, [v_pd_b]
    mov ecx, 100
.sse_loop:
    addps xmm0, xmm1
    mulps xmm0, [v_ps_scale]
    subps xmm0, xmm1
    addss xmm0, xmm1
    mulss xmm0, [v_ps_scale2]
    subss xmm0, xmm1
    addpd xmm2, xmm3
    mulpd xmm2, [v_pd_scale]
    subpd xmm2, xmm3
    addsd xmm2, xmm3
    mulsd xmm2, [v_pd_scale2]
    subsd xmm2, xmm3
    dec ecx
    jnz .sse_loop

    movaps [out_buf + 0], xmm0     ; 16 bytes SSE float32x4
    movapd [out_buf + 16], xmm2    ; 16 bytes SSE2 float64x2
    stmxcsr [out_buf + 32]         ; 4 bytes MXCSR (36 bytes total SSE region)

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
    fst qword [out_buf + 46]       ; [46..53]: 8 bytes f64
    fst dword [out_buf + 54]       ; [54..57]: 4 bytes f32
    dec ecx
    jnz .x87_loop
    fnstsw word [out_buf + 58]     ; [58..59]: 2 bytes x87 SW
    fstp tword [out_buf + 36]      ; [36..45]: 10 bytes 80-bit ST0

.emit_all:
    ; Hash SSE region [0..35] (36 bytes) -> "SSE=<hex> "
    mov esi, out_buf
    mov ecx, 36
    call fnv1a_32
    mov esi, lbl_sse
    call emit_tag_hex

    ; Hash x87 region [36..59] (24 bytes) -> "X87=<hex> "
    mov esi, out_buf + 36
    mov ecx, 24
    call fnv1a_32
    mov esi, lbl_x87
    call emit_tag_hex

    ; Hash combined [0..59] (60 bytes) -> "ISO=<hex>\n"
    mov esi, out_buf
    mov ecx, 60
    call fnv1a_32
    mov esi, lbl_iso
    call emit_tag_hex

    mov dx, 0x402
    mov al, 10
    out dx, al

    mov dx, 0xf4
    xor al, al
    out dx, al
.h: hlt
    jmp .h

; Input: esi = ptr, ecx = len -> Output: eax = 32-bit FNV-1a
fnv1a_32:
    mov eax, 0x811C9DC5
.loop:
    movzx edx, byte [esi]
    xor eax, edx
    imul eax, eax, 16777619
    inc esi
    dec ecx
    jnz .loop
    ret

; Input: esi = 4-byte label ("SSE="), eax = value
emit_tag_hex:
    push eax
    mov ecx, 4
    mov dx, 0x402
    rep outsb
    pop eax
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
    mov al, ' '
    out dx, al
    ret

align 16
mxcsr_init:  dd 0x00001F80
f32_one:     dd 0x3F800000        ; 1.0f
f32_three:   dd 0x40400000        ; 3.0f
f32_scale:   dd 0x3F7F0000        ; 0.99609375f

align 16
v_ps_a:      dd 0x3FC90FDB, 0xC02DF854, 0x40633333, 0xC0A9999A ; +1.57, -2.72, +3.55, -5.30
v_ps_b:      dd 0x3EAAAAAB, 0xBF400000, 0x3F99999A, 0xBF19999A ; +1/3, -0.75, +1.2, -0.6
v_ps_scale:  dd 0x3F7E0000, 0x3F7D0000, 0x3F7C0000, 0x3F7B0000 ; ~0.992..0.980
v_ps_scale2: dd 0x3F810000, 0x3F800000, 0x3F800000, 0x3F800000 ; 1.0078125

align 16
v_pd_a:      dq 0x3FF921FB54442D18, 0xC005BF0A8B145769        ; +pi/2, -e
v_pd_b:      dq 0x3FD5555555555555, 0xBFE6A09E667F3BCD        ; +1/3, -sqrt(2)/2
v_pd_scale:  dq 0x3FEFB00000000000, 0x3FEFA00000000000        ; ~0.990, ~0.988
v_pd_scale2: dq 0x3FF0200000000000, 0x3FF0000000000000        ; 1.0078125

align 8
x87_a:       dq 0x400921FB54442D18 ; pi
x87_b:       dq 0x3FF4000000000000 ; 1.25
x87_c:       dq 0x3FE0000000000000 ; 0.5
x87_d:       dq 0x3FF8000000000000 ; 1.5

lbl_sse:     db "SSE="
lbl_x87:     db "X87="
lbl_iso:     db "ISO="

align 16
out_buf:     times 64 db 0
