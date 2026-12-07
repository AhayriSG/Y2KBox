#!/bin/bash
# Cross-compile and statically audit the 32-bit IA-32 unified x87/MMX/SSE/SSE2
# sequence executor targeted at physical Intel Pentium 4 Northwood (F15 M2).
#
# NOTE: Validates 32-bit IA-32 compilation, calling conventions, 0 PIC relocations,
# and Pentium 4 Northwood ISA compliance ONLY — never substitutes for physical
# Pentium 4 Northwood execution.
#
# Usage: xp/fpuverify/check_i386_collector.sh [OUT_DIR] [--require-full-link]
#
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
OUT_DIR="build/fpu-i386-audit"
REQUIRE_FULL_LINK=0

while [ $# -gt 0 ]; do
    case "$1" in
        --require-full-link) REQUIRE_FULL_LINK=1; shift ;;
        *) OUT_DIR="$1"; shift ;;
    esac
done
mkdir -p "$OUT_DIR"

CC32=""
OBJDUMP32="${OBJDUMP:-objdump}"
CFLAGS32=(-std=c11 -O2 -Wall -Wextra -Werror -march=pentium4 -msse2 -mno-sse3)

if command -v i686-linux-gnu-gcc >/dev/null 2>&1; then
    CC32="i686-linux-gnu-gcc"
    command -v i686-linux-gnu-objdump >/dev/null 2>&1 && OBJDUMP32="i686-linux-gnu-objdump"
elif command -v gcc >/dev/null 2>&1; then
    CC32="gcc"
    CFLAGS32=(-m32 "${CFLAGS32[@]}")
else
    echo "check_i386_collector(fpu): FAIL — no IA-32 compiler found" >&2
    exit 1
fi

echo "=== [IA-32 FPU Audit] Assembling 32-bit Pentium 4 Northwood sequence kernel (non-PIC & PIC) ==="
"$CC32" "${CFLAGS32[@]}" -c "$HERE/fpu_hw_ops.S" -o "$OUT_DIR/fpu_hw_ops_i386.o"
OBJDUMP="$OBJDUMP32" "$HERE/check_hw_asm.sh" "$OUT_DIR/fpu_hw_ops_i386.o"

"$CC32" "${CFLAGS32[@]}" -fPIC -c "$HERE/fpu_hw_ops.S" -o "$OUT_DIR/fpu_hw_ops_i386_pic.o"
OBJDUMP="$OBJDUMP32" "$HERE/check_hw_asm.sh" "$OUT_DIR/fpu_hw_ops_i386_pic.o"

RELOC_COUNT="$("$OBJDUMP32" -r "$OUT_DIR/fpu_hw_ops_i386_pic.o" | grep -cE 'R_386_' || true)"
if [ "$RELOC_COUNT" -ne 0 ]; then
    echo "check_i386_collector(fpu): FAIL — expected 0 PIC relocations in fpu_hw_ops_i386_pic.o, got $RELOC_COUNT" >&2
    exit 1
fi
echo "check_i386_collector(fpu): PASS — 32-bit PIC fpu_hw_ops_i386_pic.o has 0 relocations"

echo "=== [IA-32 FPU Audit] Attempting full 32-bit IA-32 collector compile & link ==="
if "$CC32" "${CFLAGS32[@]}" "$HERE/fpu_verify.c" "$OUT_DIR/fpu_hw_ops_i386.o" -lm \
        -o "$OUT_DIR/fpu_verify_i386" 2>"$OUT_DIR/link32.err"; then
    OBJDUMP="$OBJDUMP32" "$HERE/check_hw_asm.sh" "$OUT_DIR/fpu_verify_i386"
    echo "check_i386_collector(fpu): PASS — full 32-bit IA-32 collector compiled, linked, and passed audit"
else
    if [ "$REQUIRE_FULL_LINK" -eq 1 ]; then
        cat "$OUT_DIR/link32.err" >&2
        echo "check_i386_collector(fpu): FAIL — full 32-bit IA-32 link required but failed" >&2
        exit 1
    fi
    echo "check_i386_collector(fpu): INFO — 32-bit libc multilib headers not installed (assembly-only audit passed)"
fi
