#!/bin/bash
# Assembly-level audit for fpu_hw_ops.S (PR #21 unified sequence kernel).
# Verifies:
#   1. Genuine x87, MMX, SSE, and SSE2 mnemonics are present.
#   2. ZERO post-SSE2 / post-Northwood instructions (SSE3, SSSE3, SSE4, AVX, FISTTP).
#   3. Capture order safety: fxsave precedes fnstenv in fpu_hw_exec_seq capture path.
#   4. On 32-bit IA-32, zero 64-bit registers or xmm8..xmm15.
#
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

OBJ="${1:?usage: check_hw_asm.sh <fpu_hw_ops.o>}"
if [ ! -f "$OBJ" ]; then
    echo "check_hw_asm(fpu): FAIL — object file not found: $OBJ" >&2
    exit 1
fi

FILE_FMT="$(objdump -f "$OBJ" | sed -n 's/.*file format[[:space:]]\+\([^[:space:]]\+\).*/\1/p' | head -n 1)"
IS_I386=0
case "$FILE_FMT" in
    *i386*|*pe-i386*) IS_I386=1 ;;
esac

SYM="fpu_hw_exec_seq"
if objdump -t "$OBJ" 2>/dev/null | grep -q '[[:space:]]_fpu_hw_exec_seq$'; then
    SYM="_fpu_hw_exec_seq"
fi

DISASM="$(mktemp)"
trap 'rm -f "$DISASM"' EXIT
objdump -d -M intel --disassemble="$SYM" "$OBJ" > "$DISASM"

if [ ! -s "$DISASM" ]; then
    echo "check_hw_asm(fpu): FAIL — could not disassemble $SYM from $OBJ" >&2
    exit 1
fi

required_ops=(
    # x87 arithmetic, unary, stack, compare, env, control
    fldcw fnstcw fninit fnclex fwait
    fadd faddp fsub fsubp fsubrp fmul fmulp fdiv fdivp fdivrp
    fsqrt fchs fabs frndint fscale fprem fsin fcos fsincos fptan
    fxch fld fst fstp fild fist fistp ffree fincstp fdecstp fld1 fldz
    fcomi fucomi fcomip fucomip fcom ftst fnstsw sahf
    fnstenv fldenv fnsave frstor
    # MMX + EMMS + MMX/XMM conversions
    paddd psubd pmullw pmulhw pmulhuw pmaddwd packuswb pshufw
    punpcklbw punpcklwd punpckldq psraw psrad pmovmskb
    pxor movq movntq movd pinsrw emms
    cvtpi2ps cvtps2pi cvttps2pi cvtpi2pd cvtpd2pi cvttpd2pi movq2dq movdq2q
    # SSE/SSE2 arithmetic, div/sqrt, minmax, cmp, conversions, shuffles, mem, control
    addps addss addpd addsd subps subss subpd subsd
    mulps mulss mulpd mulsd divps divss divpd divsd
    sqrtps sqrtss sqrtpd sqrtsd minps maxps minpd maxpd
    comiss ucomiss comisd ucomisd
    cvtps2pd cvtpd2ps cvtss2sd cvtsd2ss
    cvtdq2ps cvtps2dq cvttps2dq cvtdq2pd cvtpd2dq cvttpd2dq
    cvtss2si cvttss2si cvtsd2si cvttsd2si cvtsi2ss cvtsi2sd
    shufps shufpd pshufd xorps
    movaps movups movapd movupd movdqa movdqu movss movsd movntps movntdq sfence
    ldmxcsr stmxcsr fxsave fxrstor
)

missing=0
for op in "${required_ops[@]}"; do
    if ! grep -Eq "[[:space:]]${op}([[:space:]]|$)" "$DISASM"; then
        echo "check_hw_asm(fpu): FAIL — missing expected instruction '$op' in $SYM ($FILE_FMT)" >&2
        missing=$((missing + 1))
    fi
done
if [ "$missing" -ne 0 ]; then
    exit 1
fi

# Forbid ALL post-SSE2 / post-Northwood instructions (SSE3, SSSE3, SSE4, AVX, AVX2, AVX-512, FISTTP)
forbidden_post_sse2_re='[[:space:]](v[a-z0-9]+|haddp[sd]|hsubp[sd]|addsubp[sd]|movshdup|movsldup|movddup|lddqu|fisttp|pshufb|phadd[wd]|phaddsw|phsub[wd]|phsubsw|pmaddubsw|pmulhrsw|psign[bwd]|palignr|pabs[bwd]|pblend[a-z]+|blend[a-z]+|round[ps][sd]|dpp[sd]|mpsadbw|phminposuw|pmovsx[a-z]+|pmovzx[a-z]+|pmuldq|pmulld|pminsb|pmaxsb|pminuw|pmaxuw|pminsd|pmaxsd|pminud|pmaxud|pcmpeqq|pcmpgtq|pcmp[ie]str[im]|ptest|extractps|insertps|pinsr[bdq]|pextr[bdq]|crc32|popcnt|lzcnt|tzcnt|movbe)([[:space:]]|$)|[[:space:],\[](ymm[0-9]+|zmm[0-9]+)'
if grep -En "$forbidden_post_sse2_re" "$DISASM"; then
    echo "check_hw_asm(fpu): FAIL — forbidden post-SSE2 (SSE3+/AVX/FISTTP) instruction in $SYM ($FILE_FMT)!" >&2
    exit 1
fi

# Verify capture order: last fxsave precedes last fnstenv (non-contaminating capture order)
LAST_FXSAVE="$(grep -n '[[:space:]]fxsave[[:space:]]' "$DISASM" | tail -n 1 | cut -d: -f1)"
LAST_FNSTENV="$(grep -n '[[:space:]]fnstenv[[:space:]]' "$DISASM" | tail -n 1 | cut -d: -f1)"
if [ -z "$LAST_FXSAVE" ] || [ -z "$LAST_FNSTENV" ] || [ "$LAST_FXSAVE" -ge "$LAST_FNSTENV" ]; then
    echo "check_hw_asm(fpu): FAIL — capture order violation: last fxsave (line $LAST_FXSAVE) must precede last fnstenv (line $LAST_FNSTENV)" >&2
    exit 1
fi

if [ "$IS_I386" -eq 1 ]; then
    forbidden_i386_re='[[:space:],\[](r(ax|bx|cx|dx|si|di|bp|sp|ip|8|9|10|11|12|13|14|15)|xmm(8|9|10|11|12|13|14|15))[[:space:],\]+-]'
    if grep -En "$forbidden_i386_re" "$DISASM"; then
        echo "check_hw_asm(fpu): FAIL — 64-bit or xmm8..15 register found in 32-bit $SYM ($FILE_FMT)!" >&2
        exit 1
    fi
    echo "check_hw_asm(fpu): PASS — verified ${#required_ops[@]} real x87/MMX/SSE/SSE2 mnemonics, non-contaminating FXSAVE->FNSTENV capture order, and 0 post-SSE2/64-bit instructions in ${SYM} (32-bit IA-32 / ${FILE_FMT})"
else
    echo "check_hw_asm(fpu): PASS — verified ${#required_ops[@]} real x87/MMX/SSE/SSE2 mnemonics, non-contaminating FXSAVE->FNSTENV capture order, and 0 post-SSE2 (SSE3+/AVX/FISTTP) instructions in ${SYM}"
fi
