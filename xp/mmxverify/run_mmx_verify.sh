#!/bin/bash
# Y2KBox Two-Stage MMX Verification Runner
#
# Execution order (strictly enforced):
#   0. Pre-flight & Stage 0: build native Stage 1 MMX harness, audit assembly
#      via check_hw_asm.sh (genuine MMX/SSE/SSE2 mnemonics, 0 SSE3+/AVX/FISTTP),
#      run 7 synthetic negative regression probes (--verifier-self-test), detect
#      physical CPU identity, and verify independent x87 vs SSE2 path isolation.
#   1. Stage 1: Physical MMX/SSE/SSE2 hardware vs QEMU SoftFloat/TCG
#      (Y2KBOX_NO_HX87=1 Y2KBOX_NO_HX87_JIT=1 Y2KBOX_NO_SSE_FAST=1).
#      If Stage 1 fails, execution stops immediately so Stage 2 cannot hide it.
#   2. Stage 2: Fast-Path Differential Matrix vs QEMU SoftFloat (100% bit-exact):
#      - Stage 2a: hx87 + hx87 JIT only (Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=1)
#      - Stage 2b: SSE2 fast path only  (Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=0)
#      - Stage 2c: Combined fast paths  (Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=0)
#                  plus deterministic second-run replay check.
#
# Usage:
#   xp/mmxverify/run_mmx_verify.sh [BUILD_DIR] [options]
#
# Options:
#   --stage all|isolation|stage1|stage2|hw-only   (default: all)
#   --tier fast|ci|nightly                        (default: ci)
#   --trials N                                    Override random trial count
#   --seed HEX                                    Deterministic 64-bit seed
#   --op NAME                                     Run only a single MMX op
#   --case-id N                                   Rerun a single failing case ID
#   --require-northwood                           Require bare-metal Intel P4 Northwood
#   --summary-md FILE                             Append Markdown report
#   --ref-out FILE                                Save hardware reference JSON
#   --ref-bin-out FILE                            Save raw binary hardware results
#
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
X87_DIR="$(cd "$HERE/../x87verify" && pwd)"
BUILD_DIR="build"
STAGE="all"
TIER="ci"
TRIALS=""
SEED="0x59324B424D4D5801"
OP_FILTER=""
CASE_ID=""
REQUIRE_NORTHWOOD=0
SUMMARY_MD=""
REF_OUT=""
REF_BIN_OUT=""

if [ $# -gt 0 ] && [[ "$1" != --* ]]; then
    BUILD_DIR="$1"
    shift
fi

while [ $# -gt 0 ]; do
    case "$1" in
        --stage) STAGE="$2"; shift 2 ;;
        --tier) TIER="$2"; shift 2 ;;
        --trials) TRIALS="$2"; shift 2 ;;
        --seed) SEED="$2"; shift 2 ;;
        --op) OP_FILTER="$2"; shift 2 ;;
        --case-id) CASE_ID="$2"; shift 2 ;;
        --require-northwood) REQUIRE_NORTHWOOD=1; shift ;;
        --summary-md) SUMMARY_MD="$2"; shift 2 ;;
        --ref-out) REF_OUT="$2"; shift 2 ;;
        --ref-bin-out) REF_BIN_OUT="$2"; shift 2 ;;
        *) echo "run_mmx_verify: unknown option '$1'" >&2; exit 2 ;;
    esac
done

QEMU_BIN="$BUILD_DIR/qemu-system-i386"
[ -x "$QEMU_BIN.exe" ] && QEMU_BIN="$QEMU_BIN.exe"
if [ "$STAGE" != "hw-only" ] && [ ! -x "$QEMU_BIN" ]; then
    echo "run_mmx_verify: FAIL — QEMU binary not found at $QEMU_BIN" >&2
    exit 1
fi

PCBIOS_DIR="$BUILD_DIR/pc-bios"
[ -d "$PCBIOS_DIR" ] || PCBIOS_DIR="$(cd "$HERE/../.." && pwd)/pc-bios"

WORK_DIR="$BUILD_DIR/mmxverify-work"
mkdir -p "$WORK_DIR"

CC="${CC:-gcc}"
HOST_BIN="$WORK_DIR/mmx_verify"
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) HOST_BIN="$WORK_DIR/mmx_verify.exe" ;;
esac

echo "=== [Pre-flight] Building native Stage 1 MMX harness & guest runners ==="
"$CC" -std=c11 -O2 -Wall -Wextra -Werror -c "$HERE/mmx_hw_ops.S" -o "$WORK_DIR/mmx_hw_ops.o"
"$HERE/check_hw_asm.sh" "$WORK_DIR/mmx_hw_ops.o"
"$CC" -std=c11 -O2 -Wall -Wextra -Werror "$HERE/mmx_verify.c" "$WORK_DIR/mmx_hw_ops.o" -lm -o "$HOST_BIN"

if [ "$STAGE" != "hw-only" ]; then
    nasm -fbin "$HERE/mmx_guest.asm" -o "$WORK_DIR/mmx_guest.bin"
    nasm -fbin "$X87_DIR/sse2_isolation_probe.asm" -o "$WORK_DIR/sse2_isolation_probe.bin"
fi

echo "=== [Stage 0: Verifier Self-Test] Proving Stage 1 rejects 7 synthetic MMX regressions ==="
"$HOST_BIN" --verifier-self-test

echo "=== [Pre-flight] Host CPU Identity & Hardware Provenance ==="
CPU_INFO="$("$HOST_BIN" --cpu-info | tr -d '\r')" || {
    echo "run_mmx_verify: UNAVAILABLE — host CPU does not expose physical MMX/SSE/SSE2 hardware" >&2
    exit 3
}
echo "$CPU_INFO"
CPU_IS_NORTHWOOD="$(echo "$CPU_INFO" | awk -F= '/^CPU_IS_NORTHWOOD=/{print $2}')"
CPU_HW_CLASS="$(echo "$CPU_INFO" | awk -F= '/^CPU_HW_CLASS=/{print $2}')"
CPU_BRAND="$(echo "$CPU_INFO" | awk -F= '/^CPU_BRAND=/{print $2}')"

if [ "$REQUIRE_NORTHWOOD" -eq 1 ] && [ "$CPU_IS_NORTHWOOD" != "1" ]; then
    echo "run_mmx_verify: UNAVAILABLE — --require-northwood requested, host is '$CPU_BRAND' ($CPU_HW_CLASS)" >&2
    exit 3
fi

run_qemu_guest() {
    local kernel="$1" initrd="$2" out="$3" stats="$4"
    shift 4
    rm -f "$out" "$stats"
    local args=(
        -L "$PCBIOS_DIR" -accel tcg -cpu xp-p4
        -display none -monitor none -serial none -no-reboot
        -device isa-debug-exit,iobase=0xf4,iosize=0x04
        -kernel "$kernel"
        -chardev "file,id=d,path=$out"
        -device isa-debugcon,iobase=0x402,chardev=d
    )
    if [ -n "$initrd" ]; then
        args+=(-initrd "$initrd")
    fi
    set +e
    env "$@" Y2KBOX_FP_PATH_STATS=1 Y2KBOX_FP_PATH_STATS_FILE="$stats" \
        timeout 300 "$QEMU_BIN" "${args[@]}" >/dev/null 2>&1
    local rc=$?
    set -e
    if [ "$rc" -ne 1 ] && [ "$rc" -ne 0 ]; then
        echo "run_mmx_verify: FAIL — QEMU exited unexpectedly with code $rc" >&2
        exit 1
    fi
    if [ ! -s "$stats" ]; then
        echo "run_mmx_verify: FAIL — missing Y2KBOX_FP_PATH_STATS output at $stats" >&2
        exit 1
    fi
}

parse_stat() {
    tr -d '\r' < "$1" | sed -n "s/.*${2}=\([0-9][0-9]*\).*/\1/p" | head -n 1
}

verify_isolation() {
    echo "=== [Stage 0: Isolation] Verifying independent x87 vs SSE2 fast-path control ==="
    local chk_ref=""
    local modes=(
        "soft_both:1:1:0:gt0:0:gt0"
        "hx87_only:0:1:gt0:any:0:gt0"
        "sse2_only:1:0:0:gt0:gt0:any"
        "both_fast:0:0:gt0:any:gt0:any"
    )
    for spec in "${modes[@]}"; do
        IFS=: read -r label no_hx no_sse exp_hxf exp_hxs exp_ssf exp_sss <<< "$spec"
        local out="$WORK_DIR/iso_${label}.out"
        local st="$WORK_DIR/iso_${label}.stats"
        run_qemu_guest "$WORK_DIR/sse2_isolation_probe.bin" "" "$out" "$st" \
            Y2KBOX_NO_HX87="$no_hx" Y2KBOX_NO_SSE_FAST="$no_sse"
        local hxf hxs ssf sss
        hxf="$(parse_stat "$st" hx87_fast)"
        hxs="$(parse_stat "$st" hx87_soft)"
        ssf="$(parse_stat "$st" sse_fast)"
        sss="$(parse_stat "$st" sse_soft)"
        local chk_sse chk_x87 chk_iso chk
        chk_sse="$(grep -aoE 'SSE=[0-9A-F]{8}' "$out" | head -n 1 || true)"
        chk_x87="$(grep -aoE 'X87=[0-9A-F]{8}' "$out" | head -n 1 || true)"
        chk_iso="$(grep -aoE 'ISO=[0-9A-F]{8}' "$out" | head -n 1 || true)"
        chk="$chk_sse $chk_x87 $chk_iso"
        printf "  %-15s %s  %s\n" "$label" "$chk" "$(tr -d '\r' < "$st")"
        [ "$exp_hxf" = "0" ] && [ "$hxf" -ne 0 ] && { echo "mmx-isolation: FAIL ($label) hx87_fast=$hxf" >&2; exit 1; }
        [ "$exp_hxf" = "gt0" ] && [ "$hxf" -le 0 ] && { echo "mmx-isolation: FAIL ($label) hx87_fast=$hxf" >&2; exit 1; }
        [ "$exp_hxs" = "gt0" ] && [ "$hxs" -le 0 ] && { echo "mmx-isolation: FAIL ($label) hx87_soft=$hxs" >&2; exit 1; }
        [ "$exp_ssf" = "0" ] && [ "$ssf" -ne 0 ] && { echo "mmx-isolation: FAIL ($label) sse_fast=$ssf" >&2; exit 1; }
        [ "$exp_ssf" = "gt0" ] && [ "$ssf" -le 0 ] && { echo "mmx-isolation: FAIL ($label) sse_fast=$ssf" >&2; exit 1; }
        [ "$exp_sss" = "gt0" ] && [ "$sss" -le 0 ] && { echo "mmx-isolation: FAIL ($label) sse_soft=$sss" >&2; exit 1; }
        if [ -z "$chk_ref" ]; then
            chk_ref="$chk"
        elif [ "$chk" != "$chk_ref" ]; then
            echo "mmx-isolation: FAIL ($label) checksum mismatch: got $chk expected $chk_ref" >&2
            exit 1
        fi
    done
    echo "mmx-isolation: PASS — independent fast-path controls verified ($chk_ref)"
    if [ -n "$SUMMARY_MD" ]; then
        {
            echo "## MMX Two-Stage Verification Summary"
            echo ""
            echo "- **Host CPU:** \`$CPU_BRAND\` (\`$CPU_HW_CLASS\`, Northwood=\`$CPU_IS_NORTHWOOD\`)"
            echo "- **Stage 0:** 7 synthetic MMX regression probes + 4-mode isolation passed (\`$chk_ref\`)."
            echo ""
        } >> "$SUMMARY_MD"
    fi
}

if [ "$STAGE" = "isolation" ]; then
    verify_isolation
    exit 0
fi

if [ "$STAGE" = "all" ]; then
    verify_isolation
fi

GEN_ARGS=(--gen-cases "$WORK_DIR/cases.bin" --tier "$TIER" --seed "$SEED")
[ -n "$TRIALS" ] && GEN_ARGS+=(--trials "$TRIALS")
[ -n "$OP_FILTER" ] && GEN_ARGS+=(--op "$OP_FILTER")
[ -n "$CASE_ID" ] && GEN_ARGS+=(--case-id "$CASE_ID")
"$HOST_BIN" "${GEN_ARGS[@]}"

if [ "$STAGE" = "hw-only" ]; then
    echo "=== [Stage 1 Hardware Capture Only] Executing shared MMX corpus on physical hardware ==="
    HW_ARGS=(--run-hw "$WORK_DIR/cases.bin" "$WORK_DIR/hw.bin")
    [ -n "$REF_OUT" ] && HW_ARGS+=(--ref-json "$REF_OUT")
    [ "$REQUIRE_NORTHWOOD" -eq 1 ] && HW_ARGS+=(--require-northwood)
    "$HOST_BIN" "${HW_ARGS[@]}"
    [ -n "$REF_BIN_OUT" ] && cp "$WORK_DIR/hw.bin" "$REF_BIN_OUT"
    exit 0
fi

# Run QEMU SoftFloat reference once (shared by Stage 1 and Stage 2a/2b/2c)
echo "=== [QEMU SoftFloat] Executing shared MMX corpus (Y2KBOX_NO_HX87=1 Y2KBOX_NO_HX87_JIT=1 Y2KBOX_NO_SSE_FAST=1) ==="
run_qemu_guest "$WORK_DIR/mmx_guest.bin" "$WORK_DIR/cases.bin" \
    "$WORK_DIR/soft.bin" "$WORK_DIR/soft.stats" \
    Y2KBOX_NO_HX87=1 Y2KBOX_NO_HX87_JIT=1 Y2KBOX_NO_SSE_FAST=1
echo "  SoftFloat path stats: $(tr -d '\r' < "$WORK_DIR/soft.stats")"
SF_HXF="$(parse_stat "$WORK_DIR/soft.stats" hx87_fast)"
SF_SSF="$(parse_stat "$WORK_DIR/soft.stats" sse_fast)"
if [ "$SF_HXF" -ne 0 ] || [ "$SF_SSF" -ne 0 ]; then
    echo "run_mmx_verify: FAIL — SoftFloat run hit fast path (hx87_fast=$SF_HXF sse_fast=$SF_SSF)" >&2
    exit 1
fi

# STAGE 1: Physical MMX Hardware vs QEMU SoftFloat
if [ "$STAGE" = "all" ] || [ "$STAGE" = "stage1" ]; then
    echo "=== [Stage 1] Executing shared MMX corpus on physical hardware ==="
    HW_JSON="$WORK_DIR/hw_ref.json"
    [ -n "$REF_OUT" ] && HW_JSON="$REF_OUT"
    HW_ARGS=(--run-hw "$WORK_DIR/cases.bin" "$WORK_DIR/hw.bin" --ref-json "$HW_JSON")
    [ "$REQUIRE_NORTHWOOD" -eq 1 ] && HW_ARGS+=(--require-northwood)
    "$HOST_BIN" "${HW_ARGS[@]}"
    [ -n "$REF_BIN_OUT" ] && cp "$WORK_DIR/hw.bin" "$REF_BIN_OUT"

    CMP1_ARGS=(--compare-stage1 "$WORK_DIR/cases.bin" "$WORK_DIR/hw.bin" "$WORK_DIR/soft.bin")
    [ -n "$SUMMARY_MD" ] && CMP1_ARGS+=(--summary-md "$SUMMARY_MD")
    "$HOST_BIN" "${CMP1_ARGS[@]}"
fi

# STAGE 2: Fast-Path Matrix vs QEMU SoftFloat (100% bit-exact)
if [ "$STAGE" = "all" ] || [ "$STAGE" = "stage2" ]; then
    echo "=== [Stage 2a] MMX corpus with hx87+JIT fast path only (Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=1) ==="
    run_qemu_guest "$WORK_DIR/mmx_guest.bin" "$WORK_DIR/cases.bin" \
        "$WORK_DIR/fast_hx87.bin" "$WORK_DIR/fast_hx87.stats" \
        Y2KBOX_NO_HX87=0 Y2KBOX_NO_HX87_JIT=0 Y2KBOX_NO_SSE_FAST=1
    echo "  hx87-only stats: $(tr -d '\r' < "$WORK_DIR/fast_hx87.stats")"
    S2A_ARGS=(--compare-stage2 "$WORK_DIR/cases.bin" "$WORK_DIR/fast_hx87.bin" "$WORK_DIR/soft.bin"
              --label "Stage 2a: MMX + Host-x87/JIT Fast Path vs SoftFloat")
    [ -n "$SUMMARY_MD" ] && S2A_ARGS+=(--summary-md "$SUMMARY_MD")
    "$HOST_BIN" "${S2A_ARGS[@]}"

    echo "=== [Stage 2b] MMX corpus with SSE2 fast path only (Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=0) ==="
    run_qemu_guest "$WORK_DIR/mmx_guest.bin" "$WORK_DIR/cases.bin" \
        "$WORK_DIR/fast_sse2.bin" "$WORK_DIR/fast_sse2.stats" \
        Y2KBOX_NO_HX87=1 Y2KBOX_NO_HX87_JIT=1 Y2KBOX_NO_SSE_FAST=0
    echo "  sse2-only stats: $(tr -d '\r' < "$WORK_DIR/fast_sse2.stats")"
    S2B_ARGS=(--compare-stage2 "$WORK_DIR/cases.bin" "$WORK_DIR/fast_sse2.bin" "$WORK_DIR/soft.bin"
              --label "Stage 2b: MMX + Host-SSE2 Fast Path vs SoftFloat")
    [ -n "$SUMMARY_MD" ] && S2B_ARGS+=(--summary-md "$SUMMARY_MD")
    "$HOST_BIN" "${S2B_ARGS[@]}"

    echo "=== [Stage 2c] MMX corpus with combined fast paths (Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=0) ==="
    run_qemu_guest "$WORK_DIR/mmx_guest.bin" "$WORK_DIR/cases.bin" \
        "$WORK_DIR/fast_both.bin" "$WORK_DIR/fast_both.stats" \
        Y2KBOX_NO_HX87=0 Y2KBOX_NO_HX87_JIT=0 Y2KBOX_NO_SSE_FAST=0
    echo "  combined stats: $(tr -d '\r' < "$WORK_DIR/fast_both.stats")"
    S2C_ARGS=(--compare-stage2 "$WORK_DIR/cases.bin" "$WORK_DIR/fast_both.bin" "$WORK_DIR/soft.bin"
              --label "Stage 2c: MMX + Combined Fast Paths vs SoftFloat")
    [ -n "$SUMMARY_MD" ] && S2C_ARGS+=(--summary-md "$SUMMARY_MD")
    "$HOST_BIN" "${S2C_ARGS[@]}"

    # Deterministic replay verification (combined fast path run 2 must be byte-identical)
    run_qemu_guest "$WORK_DIR/mmx_guest.bin" "$WORK_DIR/cases.bin" \
        "$WORK_DIR/fast_both_replay.bin" "$WORK_DIR/fast_both_replay.stats" \
        Y2KBOX_NO_HX87=0 Y2KBOX_NO_HX87_JIT=0 Y2KBOX_NO_SSE_FAST=0
    if ! cmp -s "$WORK_DIR/fast_both.bin" "$WORK_DIR/fast_both_replay.bin"; then
        echo "run_mmx_verify: FAIL — non-deterministic replay detected in combined fast-path MMX run!" >&2
        exit 1
    fi
    echo "mmx-replay: PASS — combined fast-path deterministic replay is 100% byte-identical"
fi
