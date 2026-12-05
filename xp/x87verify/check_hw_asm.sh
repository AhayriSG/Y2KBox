#!/bin/bash
# Verify that the Stage 1 hardware execution kernel (x87_hw_exec_case) actually
# emits genuine x87 FPU instructions and contains ZERO SSE/SSE2 floating-point
# arithmetic substitutions.
#
# Usage: xp/x87verify/check_hw_asm.sh OBJECT_OR_BINARY
#
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

BIN="${1:?usage: check_hw_asm.sh OBJECT_OR_BINARY}"
OBJDUMP="${OBJDUMP:-objdump}"

if ! command -v "$OBJDUMP" >/dev/null 2>&1; then
    echo "check_hw_asm: FAIL — objdump not found (cannot verify hardware x87 instructions)" >&2
    exit 1
fi

DISASM="$(mktemp)"
trap 'rm -f "$DISASM"' EXIT

# Extract ONLY the x87_hw_exec_case function disassembly
"$OBJDUMP" -M intel -d --disassemble=x87_hw_exec_case "$BIN" > "$DISASM"

if ! grep -q 'x87_hw_exec_case' "$DISASM"; then
    echo "check_hw_asm: FAIL — symbol x87_hw_exec_case not found in $BIN" >&2
    exit 1
fi

# 1. Verify required real x87 instructions are present
required_ops=(
    fadd faddp fsub fsubr fsubp fmul fmulp fdiv fdivr fdivp
    fsqrt fchs fabs frndint fprem fprem1
    fsin fcos fsincos fptan fpatan f2xm1 fyl2x fyl2xp1 fscale fxtract
    fld fst fstp fild fiadd fistp fbld fbstp
    fld1 fldz fldpi fldl2t fldl2e fldlg2 fldln2
    fxam fcom fucom ftst fcomi fucomi fxch fincstp fdecstp ffree
    fldcw fnstcw fnstsw fnstenv fnclex fninit
)

missing=0
for op in "${required_ops[@]}"; do
    if ! grep -Eq "[[:space:]]${op}([[:space:]]|$)" "$DISASM"; then
        echo "check_hw_asm: FAIL — missing expected x87 instruction '$op' in x87_hw_exec_case" >&2
        missing=$((missing + 1))
    fi
done

if [ "$missing" -ne 0 ]; then
    exit 1
fi

# 2. Verify ZERO SSE/SSE2/AVX floating-point arithmetic substitutions exist
forbidden_re='[[:space:]](v?(add|sub|mul|div|sqrt|min|max|rcp|rsqrt|cmp|comi|ucomi|cvt)[ps][sd]|xmm[0-9]+|ymm[0-9]+)'
if grep -En "$forbidden_re" "$DISASM"; then
    echo "check_hw_asm: FAIL — forbidden SSE/SSE2/AVX instruction found in x87_hw_exec_case!" >&2
    exit 1
fi

echo "check_hw_asm: PASS — verified ${#required_ops[@]} real x87 mnemonics and 0 SSE/SSE2 FP substitutions in x87_hw_exec_case"
