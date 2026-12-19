#!/bin/bash
# Verify that the Stage 1 hardware MMX execution kernel (mmx_hw_exec_case)
# emits genuine MMX/SSE/SSE2 instructions strictly within the Intel Pentium 4
# Northwood (xp-p4, Family 15 Model 2) ISA and contains ZERO SSE3/SSSE3/SSE4/
# AVX/FISTTP instructions. Supports x86-64 (ELF64/PE64) and IA-32 (ELF32/PE32).
#
# Usage: xp/mmxverify/check_hw_asm.sh OBJECT_OR_BINARY
#
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

BIN="${1:?usage: check_hw_asm.sh OBJECT_OR_BINARY}"
OBJDUMP="${OBJDUMP:-objdump}"

if ! command -v "$OBJDUMP" >/dev/null 2>&1; then
    echo "check_hw_asm(mmx): FAIL — objdump not found" >&2
    exit 1
fi

DISASM="$(mktemp)"
trap 'rm -f "$DISASM"' EXIT

FILE_FMT="$("$OBJDUMP" -f "$BIN" | awk '/file format/{print $NF; exit}')"
IS_I386=0
case "$FILE_FMT" in
    *i386*) IS_I386=1 ;;
esac

SYM="mmx_hw_exec_case"
"$OBJDUMP" -M intel -d --disassemble="$SYM" "$BIN" > "$DISASM" 2>/dev/null || true
if ! grep -q "<${SYM}>:" "$DISASM"; then
    SYM="_mmx_hw_exec_case"
    "$OBJDUMP" -M intel -d --disassemble="$SYM" "$BIN" > "$DISASM" 2>/dev/null || true
fi
if ! grep -q "<${SYM}>:" "$DISASM"; then
    echo "check_hw_asm(mmx): FAIL — symbol mmx_hw_exec_case (or _mmx_hw_exec_case) not found in $BIN" >&2
    exit 1
fi

required_ops=(
    # Data movement & non-temporal/masked stores
    movd movq movntq movq2dq movdq2q maskmovq sfence
    # Packed add/sub (MMX + SSE2 64-bit)
    paddb paddw paddd paddq paddsb paddsw paddusb paddusw
    psubb psubw psubd psubq psubsb psubsw psubusb psubusw
    # Packed multiply & multiply-add
    pmullw pmulhw pmulhuw pmuludq pmaddwd
    # Logical & compare
    pand pandn por pxor
    pcmpeqb pcmpeqw pcmpeqd pcmpgtb pcmpgtw pcmpgtd
    # Pack & unpack
    packsswb packuswb packssdw
    punpcklbw punpcklwd punpckldq
    punpckhbw punpckhwd punpckhdq
    # Packed shifts
    psllw pslld psllq psrlw psrld psrlq psraw psrad
    # SSE1-MMX integer extensions
    pavgb pavgw pminub pmaxub pminsw pmaxsw psadbw
    pshufw pinsrw pextrw pmovmskb
    # MMX <-> SSE/SSE2 FP conversions
    cvtpi2ps cvtps2pi cvttps2pi
    cvtpi2pd cvtpd2pi cvttpd2pi
    # XMM cache pressure + x87/MMX state transition
    pshufd shufps addps mulps
    emms fxsave fnstenv fldcw fsin fistp
)

missing=0
for op in "${required_ops[@]}"; do
    if ! grep -Eq "[[:space:]]${op}([[:space:]]|$)" "$DISASM"; then
        echo "check_hw_asm(mmx): FAIL — missing expected MMX/SSE/SSE2 instruction '$op' in $SYM ($FILE_FMT)" >&2
        missing=$((missing + 1))
    fi
done
if [ "$missing" -ne 0 ]; then
    exit 1
fi

# Forbid ALL post-SSE2 / post-Northwood instructions (SSE3, SSSE3, SSE4, AVX, FISTTP)
forbidden_post_sse2_re='[[:space:]](v[a-z0-9]+|haddp[sd]|hsubp[sd]|addsubp[sd]|movshdup|movsldup|movddup|lddqu|fisttp|pshufb|phadd[wd]|phaddsw|phsub[wd]|phsubsw|pmaddubsw|pmulhrsw|psign[bwd]|palignr|pabs[bwd]|pblend[a-z]+|blend[a-z]+|round[ps][sd]|dpp[sd]|mpsadbw|phminposuw|pmovsx[a-z]+|pmovzx[a-z]+|pmuldq|pmulld|pminsb|pmaxsb|pminuw|pmaxuw|pminsd|pmaxsd|pminud|pmaxud|pcmpeqq|pcmpgtq|pcmp[ie]str[im]|ptest|extractps|insertps|pinsr[bdq]|pextr[bdq]|crc32|popcnt|lzcnt|tzcnt|movbe)([[:space:]]|$)|[[:space:],\[](ymm[0-9]+|zmm[0-9]+)'
if grep -En "$forbidden_post_sse2_re" "$DISASM"; then
    echo "check_hw_asm(mmx): FAIL — forbidden post-SSE2 instruction found in $SYM ($FILE_FMT)!" >&2
    exit 1
fi

if [ "$IS_I386" -eq 1 ]; then
    forbidden_i386_re='[[:space:],\[](r(ax|bx|cx|dx|si|di|bp|sp|ip|8|9|10|11|12|13|14|15)|xmm(8|9|10|11|12|13|14|15))[[:space:],\]+-]'
    if grep -En "$forbidden_i386_re" "$DISASM"; then
        echo "check_hw_asm(mmx): FAIL — 64-bit or xmm8..15 register found in 32-bit $SYM ($FILE_FMT)!" >&2
        exit 1
    fi
    echo "check_hw_asm(mmx): PASS — verified ${#required_ops[@]} real MMX/SSE/SSE2 mnemonics and 0 post-SSE2/64-bit instructions in ${SYM} (32-bit IA-32 / ${FILE_FMT}, Pentium 4 Northwood ISA safe)"
else
    echo "check_hw_asm(mmx): PASS — verified ${#required_ops[@]} real MMX/SSE/SSE2 mnemonics and 0 post-SSE2 (SSE3+/AVX/FISTTP) instructions in ${SYM}"
fi
