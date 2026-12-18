#!/bin/bash
# Verify that the Stage 1 hardware SSE/SSE2 execution kernel (sse_hw_exec_case)
# emits genuine SSE/SSE2 instructions strictly within the Intel Pentium 4
# Northwood (xp-p4, Family 15 Model 2) ISA and contains ZERO SSE3/SSSE3/SSE4/
# AVX/FISTTP instructions. Supports both x86-64 (ELF64/PE64) and 32-bit IA-32
# (ELF32/PE32, Pentium 4 Northwood target).
#
# Usage: xp/sseverify/check_hw_asm.sh OBJECT_OR_BINARY
#
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

BIN="${1:?usage: check_hw_asm.sh OBJECT_OR_BINARY}"
OBJDUMP="${OBJDUMP:-objdump}"

if ! command -v "$OBJDUMP" >/dev/null 2>&1; then
    echo "check_hw_asm(sse): FAIL — objdump not found" >&2
    exit 1
fi

DISASM="$(mktemp)"
trap 'rm -f "$DISASM"' EXIT

FILE_FMT="$("$OBJDUMP" -f "$BIN" | awk '/file format/{print $NF; exit}')"
IS_I386=0
case "$FILE_FMT" in
    *i386*) IS_I386=1 ;;
esac

# Detect symbol name (Win32 PE/COFF cdecl prefixes '_' to C symbols)
SYM="sse_hw_exec_case"
"$OBJDUMP" -M intel -d --disassemble="$SYM" "$BIN" > "$DISASM" 2>/dev/null || true
if ! grep -q "<${SYM}>:" "$DISASM"; then
    SYM="_sse_hw_exec_case"
    "$OBJDUMP" -M intel -d --disassemble="$SYM" "$BIN" > "$DISASM" 2>/dev/null || true
fi
if ! grep -q "<${SYM}>:" "$DISASM"; then
    echo "check_hw_asm(sse): FAIL — symbol sse_hw_exec_case (or _sse_hw_exec_case) not found in $BIN" >&2
    exit 1
fi

# 1. Verify required genuine SSE and SSE2 mnemonics are present
#    Note: objdump prints cmpps/cmpss/cmppd/cmpsd with predicate aliases
#    (cmpeqps, cmpltps, cmpleps, cmpunordps, cmpneqps, cmpnltps, cmpnleps, cmpordps).
required_ops=(
    # 12 native host-SSE2 fast-path arithmetic ops
    addps subps mulps addss subss mulss
    addpd subpd mulpd addsd subsd mulsd
    # SoftFloat FP div, sqrt, min/max, 12-bit approx
    divps divss divpd divsd
    sqrtps sqrtss sqrtpd sqrtsd
    minps minss minpd minsd
    maxps maxss maxpd maxsd
    rcpps rcpss rsqrtps rsqrtss
    # Comparisons
    cmpeqps cmpeqss cmpeqpd cmpeqsd
    comiss ucomiss comisd ucomisd
    # All 22 32-bit IA-32 SSE/SSE2 conversions (including all 6 MMX/XMM forms)
    cvtps2pd cvtpd2ps cvtss2sd cvtsd2ss
    cvtdq2ps cvtdq2pd cvtsi2ss cvtsi2sd
    cvtps2dq cvtpd2dq cvtss2si cvtsd2si
    cvttps2dq cvttpd2dq cvttss2si cvttsd2si
    cvtpi2ps cvtps2pi cvttps2pi
    cvtpi2pd cvtpd2pi cvttpd2pi
    # Logical, shuffles, unpacks, moves & masks
    andps andnps orps xorps
    andpd andnpd orpd xorpd
    shufps shufpd unpcklps unpckhps unpcklpd unpckhpd
    movaps movups movapd movupd movdqa movdqu
    movss movsd movlps movhps movlhps movhlps movlpd movhpd
    movmskps movmskpd
    # SSE2 128-bit packed integer
    paddb paddw paddd paddq paddsb paddsw paddusb paddusw
    psubb psubw psubd psubq psubsb psubsw psubusb psubusw
    pmullw pmulhw pmulhuw pmuludq pmaddwd psadbw pavgb pavgw
    pminub pmaxub pminsw pmaxsw
    pcmpeqb pcmpeqw pcmpeqd pcmpgtb pcmpgtw pcmpgtd
    pand pandn por pxor
    psllw pslld psllq psrlw psrld psrlq psraw psrad pslldq psrldq
    packsswb packuswb packssdw
    punpcklbw punpcklwd punpckldq punpcklqdq
    punpckhbw punpckhwd punpckhdq punpckhqdq
    pshufw pshufd pshuflw pshufhw
    movd movq movq2dq movdq2q pmovmskb pextrw pinsrw
    # Non-temporal stores, masked byte stores, memory fences & prefetch hints
    movntps movntpd movntdq movntq movnti
    maskmovdqu maskmovq
    sfence lfence mfence
    prefetchnta prefetcht0 prefetcht1 prefetcht2
    # MXCSR, FXSAVE/FXRSTOR & EMMS
    ldmxcsr stmxcsr fxsave fxrstor emms
)

missing=0
for op in "${required_ops[@]}"; do
    if ! grep -Eq "[[:space:]]${op}([[:space:]]|$)" "$DISASM"; then
        echo "check_hw_asm(sse): FAIL — missing expected SSE/SSE2 instruction '$op' in $SYM ($FILE_FMT)" >&2
        missing=$((missing + 1))
    fi
done
if [ "$missing" -ne 0 ]; then
    exit 1
fi

# 2. Forbid ALL post-SSE2 / post-Northwood instructions (SSE3, SSSE3, SSE4, AVX, AVX2, AVX-512, FISTTP)
forbidden_post_sse2_re='[[:space:]](v[a-z0-9]+|haddp[sd]|hsubp[sd]|addsubp[sd]|movshdup|movsldup|movddup|lddqu|fisttp|pshufb|phadd[wd]|phaddsw|phsub[wd]|phsubsw|pmaddubsw|pmulhrsw|psign[bwd]|palignr|pabs[bwd]|pblend[a-z]+|blend[a-z]+|round[ps][sd]|dpp[sd]|mpsadbw|phminposuw|pmovsx[a-z]+|pmovzx[a-z]+|pmuldq|pmulld|pminsb|pmaxsb|pminuw|pmaxuw|pminsd|pmaxsd|pminud|pmaxud|pcmpeqq|pcmpgtq|pcmp[ie]str[im]|ptest|extractps|insertps|pinsr[bdq]|pextr[bdq]|crc32|popcnt|lzcnt|tzcnt|movbe)([[:space:]]|$)|[[:space:],\[](ymm[0-9]+|zmm[0-9]+)'
if grep -En "$forbidden_post_sse2_re" "$DISASM"; then
    echo "check_hw_asm(sse): FAIL — forbidden post-SSE2 (SSE3/SSSE3/SSE4/AVX/FISTTP) instruction found in $SYM ($FILE_FMT)!" >&2
    exit 1
fi

# 3. For 32-bit IA-32 (Pentium 4 Northwood target), also forbid 64-bit registers
#    and x86-64-only xmm8..xmm15 registers.
if [ "$IS_I386" -eq 1 ]; then
    forbidden_i386_re='[[:space:],\[](r(ax|bx|cx|dx|si|di|bp|sp|ip|8|9|10|11|12|13|14|15)|xmm(8|9|10|11|12|13|14|15))[[:space:],\]+-]'
    if grep -En "$forbidden_i386_re" "$DISASM"; then
        echo "check_hw_asm(sse): FAIL — 64-bit or xmm8..15 register found in 32-bit $SYM ($FILE_FMT)!" >&2
        exit 1
    fi
    echo "check_hw_asm(sse): PASS — verified ${#required_ops[@]} real SSE/SSE2 mnemonics and 0 post-SSE2/64-bit instructions in ${SYM} (32-bit IA-32 / ${FILE_FMT}, Pentium 4 Northwood ISA safe)"
else
    echo "check_hw_asm(sse): PASS — verified ${#required_ops[@]} real SSE/SSE2 mnemonics and 0 post-SSE2 (SSE3+/AVX/FISTTP) instructions in ${SYM}"
fi
