#!/bin/bash
# Verify that the Stage 1 hardware execution kernel (x87_hw_exec_case) actually
# emits genuine x87 FPU instructions and contains ZERO SSE/SSE2 floating-point
# arithmetic substitutions. Supports both x86-64 (ELF64/PE64) and 32-bit IA-32
# (ELF32/PE32, Pentium 4 Northwood target).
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

FILE_FMT="$("$OBJDUMP" -f "$BIN" | awk '/file format/{print $NF; exit}')"
IS_I386=0
case "$FILE_FMT" in
    *i386*) IS_I386=1 ;;
esac

# Detect symbol name (Win32 PE/COFF cdecl prefixes '_' to C symbols)
SYM="x87_hw_exec_case"
"$OBJDUMP" -M intel -d --disassemble="$SYM" "$BIN" > "$DISASM" 2>/dev/null || true
if ! grep -q "<${SYM}>:" "$DISASM"; then
    SYM="_x87_hw_exec_case"
    "$OBJDUMP" -M intel -d --disassemble="$SYM" "$BIN" > "$DISASM" 2>/dev/null || true
fi

if ! grep -q "<${SYM}>:" "$DISASM"; then
    echo "check_hw_asm: FAIL — symbol x87_hw_exec_case (or _x87_hw_exec_case) not found in $BIN" >&2
    exit 1
fi

# 1. Verify all 85 required real x87 instructions are present
required_ops=(
    fadd faddp fsub fsubr fsubp fsubrp fmul fmulp fdiv fdivr fdivp fdivrp
    fsqrt fchs fabs frndint fprem fprem1
    fsin fcos fsincos fptan fpatan f2xm1 fyl2x fyl2xp1 fscale fxtract
    fld fst fstp fild fiadd fisub fisubr fimul fidiv fidivr fist fistp fbld fbstp
    fld1 fldz fldpi fldl2t fldl2e fldlg2 fldln2
    fxam fcom fcomp fcompp fucom fucomp fucompp ficom ficomp ftst fcomi fcomip fucomi fucomip
    fcmovb fcmove fcmovbe fcmovu fcmovnb fcmovne fcmovnbe fcmovnu
    fxch fincstp fdecstp ffree
    fldcw fnstcw fnstsw fnstenv fldenv fnsave frstor fnclex fninit fwait
)

missing=0
for op in "${required_ops[@]}"; do
    if ! grep -Eq "[[:space:]]${op}([[:space:]]|$)" "$DISASM"; then
        echo "check_hw_asm: FAIL — missing expected x87 instruction '$op' in $SYM ($FILE_FMT)" >&2
        missing=$((missing + 1))
    fi
done

if [ "$missing" -ne 0 ]; then
    exit 1
fi

# 2. Verify ZERO SSE/SSE2/AVX floating-point arithmetic substitutions exist
forbidden_fp_re='[[:space:]](v?(add|sub|mul|div|sqrt|min|max|rcp|rsqrt|cmp|comi|ucomi|cvt)[ps][sd]|xmm[0-9]+|ymm[0-9]+|zmm[0-9]+)'
if grep -En "$forbidden_fp_re" "$DISASM"; then
    echo "check_hw_asm: FAIL — forbidden SSE/SSE2/AVX instruction found in $SYM ($FILE_FMT)!" >&2
    exit 1
fi

# 3. For 32-bit IA-32 (Pentium 4 Northwood target), also forbid 64-bit registers
#    and post-Northwood instructions (e.g. SSE3 fisttp introduced in Prescott).
if [ "$IS_I386" -eq 1 ]; then
    forbidden_i386_re='([[:space:],\[](r(ax|bx|cx|dx|si|di|bp|sp|ip|8|9|10|11|12|13|14|15))[[:space:],\]+-]|[[:space:]](fisttp|movbe|popcnt|lzcnt|tzcnt)([[:space:]]|$))'
    if grep -En "$forbidden_i386_re" "$DISASM"; then
        echo "check_hw_asm: FAIL — 64-bit register or post-Northwood instruction found in 32-bit $SYM ($FILE_FMT)!" >&2
        exit 1
    fi
    echo "check_hw_asm: PASS — verified ${#required_ops[@]} real x87 mnemonics and 0 SSE/SSE2 FP substitutions in ${SYM} (32-bit IA-32 / ${FILE_FMT}, Pentium 4 Northwood ISA safe)"
else
    echo "check_hw_asm: PASS — verified ${#required_ops[@]} real x87 mnemonics and 0 SSE/SSE2 FP substitutions in ${SYM}"
fi
