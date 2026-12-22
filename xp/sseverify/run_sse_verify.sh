#!/bin/bash
# Y2KBox Two-Stage SSE/SSE2 Verification Runner
#
# Execution order (strictly enforced):
#   0. Pre-flight: build native Stage 1 SSE/SSE2 harness, audit assembly via
#      check_hw_asm.sh (verify genuine SSE/SSE2 mnemonics, 0 SSE3+/AVX/FISTTP),
#      detect physical CPU identity, and verify independent x87 vs SSE2 path
#      isolation (4-mode matrix + legacy XPQEMU_NO_HX87=1 with runtime counters).
#   1. Stage 1: Physical SSE/SSE2 hardware vs QEMU SoftFloat/TCG
#      (Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1).
#      NEVER silently skips or reports fake pass when hardware is unavailable.
#      If Stage 1 fails, execution stops immediately so Stage 2 cannot hide it.
#   2. Stage 2: Isolated Native Host-SSE2 fast path
#      (Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=0) vs QEMU SoftFloat (100% bit-exact),
#      asserting sse_fast > 0 and hx87_fast == 0.
#   3. Stage 2b: Combined Fast Paths (Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=0)
#      vs QEMU SoftFloat (100% bit-exact), asserting sse_fast > 0 and hx87_fast > 0
#      across x87/SSE2 interleave and #MF recovery sequences.
#
# Usage:
#   xp/sseverify/run_sse_verify.sh [BUILD_DIR] [options]
#
# Options:
#   --stage all|isolation|stage1|stage2|hw-only   (default: all)
#   --tier fast|ci|nightly                        (default: ci)
#   --trials N                                    Override random trial count
#   --seed HEX                                    Deterministic 64-bit seed
#   --op NAME                                     Run only a single SSE/SSE2 op
#   --case-id N                                   Rerun a single failing case ID
#   --strict-hw                                   Fail Stage 1 on documented QEMU gaps
#   --require-northwood                           Require bare-metal Intel P4 Northwood (F15 M2)
#   --summary-md FILE                             Append Markdown report (e.g. $GITHUB_STEP_SUMMARY)
#   --ref-out FILE                                Save versioned hardware reference JSON
#   --ref-bin-out FILE                            Save raw binary hardware result corpus
#
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
X87_DIR="$(cd "$HERE/../x87verify" && pwd)"
BUILD_DIR="build"
STAGE="all"
TIER="ci"
TRIALS=""
SEED="0x59324B4253534501"
OP_FILTER=""
CASE_ID=""
STRICT_HW=0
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
        --strict-hw) STRICT_HW=1; shift ;;
        --require-northwood) REQUIRE_NORTHWOOD=1; shift ;;
        --summary-md) SUMMARY_MD="$2"; shift 2 ;;
        --ref-out) REF_OUT="$2"; shift 2 ;;
        --ref-bin-out) REF_BIN_OUT="$2"; shift 2 ;;
        *) echo "run_sse_verify: unknown option '$1'" >&2; exit 2 ;;
    esac
done

QEMU_BIN="$BUILD_DIR/qemu-system-i386"
[ -x "$QEMU_BIN.exe" ] && QEMU_BIN="$QEMU_BIN.exe"
if [ "$STAGE" != "hw-only" ] && [ ! -x "$QEMU_BIN" ]; then
    echo "run_sse_verify: FAIL — QEMU binary not found at $QEMU_BIN" >&2
    exit 1
fi

PCBIOS_DIR="$BUILD_DIR/pc-bios"
[ -d "$PCBIOS_DIR" ] || PCBIOS_DIR="$(cd "$HERE/../.." && pwd)/pc-bios"

WORK_DIR="$BUILD_DIR/sseverify-work"
mkdir -p "$WORK_DIR"

CC="${CC:-gcc}"
HOST_BIN="$WORK_DIR/sse_verify"
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) HOST_BIN="$WORK_DIR/sse_verify.exe" ;;
esac

echo "=== [Pre-flight] Building native Stage 1 SSE/SSE2 harness & guest runners ==="
"$CC" -std=c11 -O2 -Wall -Wextra -Werror -c "$HERE/sse_hw_ops.S" -o "$WORK_DIR/sse_hw_ops.o"
"$HERE/check_hw_asm.sh" "$WORK_DIR/sse_hw_ops.o"
"$CC" -std=c11 -O2 -Wall -Wextra -Werror "$HERE/sse_verify.c" "$WORK_DIR/sse_hw_ops.o" -lm -o "$HOST_BIN"

if [ "$STAGE" != "hw-only" ]; then
    nasm -fbin "$HERE/sse_guest.asm" -o "$WORK_DIR/sse_guest.bin"
    nasm -fbin "$X87_DIR/sse2_isolation_probe.asm" -o "$WORK_DIR/sse2_isolation_probe.bin"
fi

echo "=== [Stage 0: Verifier Self-Test] Proving Stage 1 rejects SSE-GAP-001..005 regressions ==="
"$HOST_BIN" --verifier-self-test

echo "=== [Pre-flight] Host CPU Identity & Hardware Provenance ==="
CPU_INFO="$("$HOST_BIN" --cpu-info | tr -d '\r')" || {
    echo "run_sse_verify: UNAVAILABLE — host CPU does not expose physical SSE/SSE2 hardware" >&2
    if [ -n "$SUMMARY_MD" ]; then
        {
            echo "## Stage 1: Physical SSE/SSE2 Hardware Verification — UNAVAILABLE"
            echo ""
            echo "Host runner lacks physical SSE/SSE2 hardware execution support. Stage 1 was NOT executed."
            echo ""
        } >> "$SUMMARY_MD"
    fi
    exit 3
}
echo "$CPU_INFO"
CPU_IS_NORTHWOOD="$(echo "$CPU_INFO" | awk -F= '/^CPU_IS_NORTHWOOD=/{print $2}')"
CPU_HW_CLASS="$(echo "$CPU_INFO" | awk -F= '/^CPU_HW_CLASS=/{print $2}')"
CPU_BRAND="$(echo "$CPU_INFO" | awk -F= '/^CPU_BRAND=/{print $2}')"

if [ "$REQUIRE_NORTHWOOD" -eq 1 ] && [ "$CPU_IS_NORTHWOOD" != "1" ]; then
    echo "run_sse_verify: UNAVAILABLE — --require-northwood requested, but host is '$CPU_BRAND' (class=$CPU_HW_CLASS, not Intel Pentium 4 Northwood F15 M2)." >&2
    if [ -n "$SUMMARY_MD" ]; then
        {
            echo "## Stage 1 SSE/SSE2 (Pentium 4 Northwood Reference): UNAVAILABLE / NOT EXECUTED"
            echo ""
            echo "- Required: bare-metal Intel Pentium 4 Northwood (Family 15, Model 2)"
            echo "- Detected: \`$CPU_BRAND\` (\`$CPU_HW_CLASS\`)"
            echo "- Status: **Not executed** (modern x86 silicon does NOT substitute for Northwood)"
            echo ""
        } >> "$SUMMARY_MD"
    fi
    exit 3
fi

run_qemu_guest() {
    # $1=kernel $2=initrd(or "") $3=out_file $4=stats_file $5...=env vars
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
    # isa-debug-exit with al=0 exits QEMU with status 1 ((0 << 1) | 1)
    if [ "$rc" -ne 1 ] && [ "$rc" -ne 0 ]; then
        echo "run_sse_verify: FAIL — QEMU exited unexpectedly with code $rc" >&2
        exit 1
    fi
    if [ ! -s "$stats" ]; then
        echo "run_sse_verify: FAIL — missing Y2KBOX_FP_PATH_STATS output at $stats" >&2
        exit 1
    fi
}

parse_stat() {
    # $1=stats_file $2=key
    tr -d '\r' < "$1" | sed -n "s/.*${2}=\([0-9][0-9]*\).*/\1/p" | head -n 1
}

verify_isolation() {
    echo "=== [Stage 0: Isolation] Verifying independent x87 vs SSE2 vs hsse_jit fast-path control ==="
    local chk_ref=""
    local modes=(
        "soft_both:1:1:0:0:gt0:0:gt0:0"
        "hx87_only:0:1:0:gt0:any:0:gt0:0"
        "sse2_no_jit:1:0:1:0:gt0:gt0:any:0"
        "sse2_only:1:0:0:0:gt0:gt0:any:gt0"
        "both_fast:0:0:0:gt0:any:gt0:any:gt0"
    )
    for spec in "${modes[@]}"; do
        IFS=: read -r label no_hx no_sse no_hsse_jit exp_hxf exp_hxs exp_ssf exp_sss exp_hsse_jit <<< "$spec"
        local out="$WORK_DIR/iso_${label}.out"
        local st="$WORK_DIR/iso_${label}.stats"
        run_qemu_guest "$WORK_DIR/sse2_isolation_probe.bin" "" "$out" "$st" \
            Y2KBOX_NO_HX87="$no_hx" Y2KBOX_NO_SSE_FAST="$no_sse" Y2KBOX_NO_HSSE_JIT="$no_hsse_jit"
        local line
        line="$(tr -d '\r' < "$st")"
        local hxf hxs ssf sss hxe sse hsse_jite hsse_jitf
        hxe="$(parse_stat "$st" hx87_enabled)"
        sse="$(parse_stat "$st" sse_fast_enabled)"
        hxf="$(parse_stat "$st" hx87_fast)"
        hxs="$(parse_stat "$st" hx87_soft)"
        ssf="$(parse_stat "$st" sse_fast)"
        sss="$(parse_stat "$st" sse_soft)"
        hsse_jite="$(parse_stat "$st" hsse_jit_enabled)"
        hsse_jitf="$(parse_stat "$st" hsse_jit_fast)"
        local exp_hsse_jite=0
        if [ "$no_sse" = "0" ] && [ "$no_hsse_jit" = "0" ]; then
            exp_hsse_jite=1
        fi
        local chk chk_sse chk_x87 chk_iso
        chk_sse="$(grep -aoE 'SSE=[0-9A-F]{8}' "$out" | head -n 1 || true)"
        chk_x87="$(grep -aoE 'X87=[0-9A-F]{8}' "$out" | head -n 1 || true)"
        chk_iso="$(grep -aoE 'ISO=[0-9A-F]{8}' "$out" | head -n 1 || true)"
        if [ -z "$chk_sse" ] || [ -z "$chk_x87" ] || [ -z "$chk_iso" ]; then
            echo "sse-isolation: FAIL ($label) — missing SSE/X87/ISO checksum output" >&2
            exit 1
        fi
        chk="$chk_sse $chk_x87 $chk_iso"
        printf "  %-15s %s  %s\n" "$label" "$chk" "$line"
        [ "$hxe" = "$((1 - no_hx))" ] || { echo "sse-isolation: FAIL ($label) hx87_enabled=$hxe" >&2; exit 1; }
        [ "$sse" = "$((1 - no_sse))" ] || { echo "sse-isolation: FAIL ($label) sse_fast_enabled=$sse" >&2; exit 1; }
        [ "$hsse_jite" = "$exp_hsse_jite" ] || { echo "sse-isolation: FAIL ($label) hsse_jit_enabled=$hsse_jite expected $exp_hsse_jite" >&2; exit 1; }
        [ "$exp_hxf" = "0" ] && [ "$hxf" -ne 0 ] && { echo "sse-isolation: FAIL ($label) hx87_fast=$hxf expected 0" >&2; exit 1; }
        [ "$exp_hxf" = "gt0" ] && [ "$hxf" -le 0 ] && { echo "sse-isolation: FAIL ($label) hx87_fast=$hxf expected >0" >&2; exit 1; }
        [ "$exp_hxs" = "gt0" ] && [ "$hxs" -le 0 ] && { echo "sse-isolation: FAIL ($label) hx87_soft=$hxs expected >0" >&2; exit 1; }
        [ "$exp_ssf" = "0" ] && [ "$ssf" -ne 0 ] && { echo "sse-isolation: FAIL ($label) sse_fast=$ssf expected 0" >&2; exit 1; }
        [ "$exp_ssf" = "gt0" ] && [ "$ssf" -le 0 ] && { echo "sse-isolation: FAIL ($label) sse_fast=$ssf expected >0" >&2; exit 1; }
        [ "$exp_sss" = "gt0" ] && [ "$sss" -le 0 ] && { echo "sse-isolation: FAIL ($label) sse_soft=$sss expected >0" >&2; exit 1; }
        [ "$exp_hsse_jit" = "0" ] && [ "$hsse_jitf" -ne 0 ] && { echo "sse-isolation: FAIL ($label) hsse_jit_fast=$hsse_jitf expected 0" >&2; exit 1; }
        [ "$exp_hsse_jit" = "gt0" ] && [ "$hsse_jitf" -le 0 ] && { echo "sse-isolation: FAIL ($label) hsse_jit_fast=$hsse_jitf expected >0" >&2; exit 1; }
        if [ -z "$chk_ref" ]; then
            chk_ref="$chk"
        elif [ "$chk" != "$chk_ref" ]; then
            echo "sse-isolation: FAIL ($label) checksum mismatch: got $chk expected $chk_ref" >&2
            exit 1
        fi
    done

    # Verify legacy XPQEMU_NO_HX87=1 disables x87 ONLY and leaves SSE2 fast path + hsse_jit active
    local out_leg="$WORK_DIR/iso_legacy.out"
    local st_leg="$WORK_DIR/iso_legacy.stats"
    run_qemu_guest "$WORK_DIR/sse2_isolation_probe.bin" "" "$out_leg" "$st_leg" \
        -u Y2KBOX_NO_HX87 XPQEMU_NO_HX87=1 Y2KBOX_NO_SSE_FAST=0
    local lhxf lssf lhsse_jitf
    lhxf="$(parse_stat "$st_leg" hx87_fast)"
    lssf="$(parse_stat "$st_leg" sse_fast)"
    lhsse_jitf="$(parse_stat "$st_leg" hsse_jit_fast)"
    printf "  %-15s %s\n" "legacy_no_hx87" "$(tr -d '\r' < "$st_leg")"
    local leg_sse leg_x87 leg_iso leg_chk
    leg_sse="$(grep -aoE 'SSE=[0-9A-F]{8}' "$out_leg" | head -n 1 || true)"
    leg_x87="$(grep -aoE 'X87=[0-9A-F]{8}' "$out_leg" | head -n 1 || true)"
    leg_iso="$(grep -aoE 'ISO=[0-9A-F]{8}' "$out_leg" | head -n 1 || true)"
    leg_chk="$leg_sse $leg_x87 $leg_iso"
    if [ "$lhxf" -ne 0 ] || [ "$lssf" -le 0 ] || [ "$lhsse_jitf" -le 0 ]; then
        echo "sse-isolation: FAIL — legacy XPQEMU_NO_HX87=1 must disable x87 ONLY (hx87_fast=$lhxf sse_fast=$lssf hsse_jit_fast=$lhsse_jitf)" >&2
        exit 1
    fi
    if [ "$leg_chk" != "$chk_ref" ]; then
        echo "sse-isolation: FAIL (legacy_no_hx87) checksum mismatch: got '$leg_chk' expected '$chk_ref'" >&2
        exit 1
    fi
    echo "sse-isolation: PASS — x87, SSE2 helper fast path, and hsse_jit trampolines are independently controllable and bit-identical ($chk_ref)"
    if [ -n "$SUMMARY_MD" ]; then
        {
            echo "## SSE/SSE2 Verification Summary"
            echo ""
            echo "### Stage 0: Execution-Path Isolation (x87 vs SSE2 vs hsse_jit)"
            echo ""
            echo "- Verified all independent combinations of \`Y2KBOX_NO_HX87\`, \`Y2KBOX_NO_SSE_FAST\`, and \`Y2KBOX_NO_HSSE_JIT\` plus legacy \`XPQEMU_NO_HX87=1\`."
            echo "- Runtime \`Y2KBOX_FP_PATH_STATS\` counters confirmed exact path dispatch (including \`hsse_jit_enabled\` / \`hsse_jit_fast\`) and bit-identical output (\`$chk_ref\`)."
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

# Generate shared deterministic corpus
GEN_ARGS=(--gen-cases "$WORK_DIR/cases.bin" --tier "$TIER" --seed "$SEED")
[ -n "$TRIALS" ] && GEN_ARGS+=(--trials "$TRIALS")
[ -n "$OP_FILTER" ] && GEN_ARGS+=(--op "$OP_FILTER")
[ -n "$CASE_ID" ] && GEN_ARGS+=(--case-id "$CASE_ID")
"$HOST_BIN" "${GEN_ARGS[@]}"

if [ "$STAGE" = "hw-only" ]; then
    echo "=== [Stage 1 Hardware Capture Only] Executing shared SSE/SSE2 corpus on physical hardware ==="
    HW_ARGS=(--run-hw "$WORK_DIR/cases.bin" "$WORK_DIR/hw.bin")
    [ -n "$REF_OUT" ] && HW_ARGS+=(--ref-json "$REF_OUT")
    [ "$REQUIRE_NORTHWOOD" -eq 1 ] && HW_ARGS+=(--require-northwood)
    "$HOST_BIN" "${HW_ARGS[@]}"
    if [ -n "$REF_BIN_OUT" ]; then
        cp "$WORK_DIR/hw.bin" "$REF_BIN_OUT"
    fi
    if [ -n "$SUMMARY_MD" ]; then
        {
            echo "## Stage 1 SSE/SSE2 Hardware Reference Capture (hw-only)"
            echo ""
            echo "- **CPU:** \`$CPU_BRAND\` (\`$CPU_HW_CLASS\`, Northwood=\`$CPU_IS_NORTHWOOD\`)"
            echo "- **Seed / Tier:** \`$SEED\` / \`$TIER\`"
            echo ""
        } >> "$SUMMARY_MD"
    fi
    exit 0
fi

# Run QEMU SoftFloat reference once (shared by Stage 1, Stage 2, and Stage 2b!)
echo "=== [QEMU SoftFloat] Executing shared SSE/SSE2 corpus (Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1) ==="
run_qemu_guest "$WORK_DIR/sse_guest.bin" "$WORK_DIR/cases.bin" \
    "$WORK_DIR/soft.bin" "$WORK_DIR/soft.stats" \
    Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1
echo "  SoftFloat path stats: $(tr -d '\r' < "$WORK_DIR/soft.stats")"
SF_HXF="$(parse_stat "$WORK_DIR/soft.stats" hx87_fast)"
SF_SSF="$(parse_stat "$WORK_DIR/soft.stats" sse_fast)"
SF_SSS="$(parse_stat "$WORK_DIR/soft.stats" sse_soft)"
SF_HSSE_JIT="$(parse_stat "$WORK_DIR/soft.stats" hsse_jit_fast)"
if [ "$SF_HXF" -ne 0 ] || [ "$SF_SSF" -ne 0 ] || [ "$SF_HSSE_JIT" -ne 0 ]; then
    echo "run_sse_verify: FAIL — SoftFloat run unexpectedly hit a fast path (hx87_fast=$SF_HXF sse_fast=$SF_SSF hsse_jit_fast=$SF_HSSE_JIT)" >&2
    exit 1
fi
if [ -z "$CASE_ID" ] && [ -z "$OP_FILTER" ] && [ "$SF_SSS" -le 0 ]; then
    echo "run_sse_verify: FAIL — SoftFloat run recorded 0 soft SSE ops" >&2
    exit 1
fi

# STAGE 1: Physical SSE/SSE2 Hardware vs QEMU SoftFloat (runs FIRST!)
if [ "$STAGE" = "all" ] || [ "$STAGE" = "stage1" ]; then
    echo "=== [Stage 1] Executing shared SSE/SSE2 corpus on physical hardware ==="
    HW_JSON="$WORK_DIR/hw_ref.json"
    [ -n "$REF_OUT" ] && HW_JSON="$REF_OUT"
    HW_ARGS=(--run-hw "$WORK_DIR/cases.bin" "$WORK_DIR/hw.bin" --ref-json "$HW_JSON")
    [ "$REQUIRE_NORTHWOOD" -eq 1 ] && HW_ARGS+=(--require-northwood)
    "$HOST_BIN" "${HW_ARGS[@]}"
    if [ -n "$REF_BIN_OUT" ]; then
        cp "$WORK_DIR/hw.bin" "$REF_BIN_OUT"
    fi
    CMP1_ARGS=(--compare-stage1 "$WORK_DIR/cases.bin" "$WORK_DIR/hw.bin" "$WORK_DIR/soft.bin")
    [ "$STRICT_HW" -eq 1 ] && CMP1_ARGS+=(--strict-hw)
    [ -n "$SUMMARY_MD" ] && CMP1_ARGS+=(--summary-md "$SUMMARY_MD")
    "$HOST_BIN" "${CMP1_ARGS[@]}"

    # Cross-check against checked-in CI reference JSON when using default CI corpus
    BASE_REF="$HERE/references/intel_f6_m85_s7_xeon8273cl_ci.json"
    if [ "$TIER" = "ci" ] && [ -z "$TRIALS" ] && [ -z "$OP_FILTER" ] && [ -z "$CASE_ID" ] && \
       [ "$SEED" = "0x59324B4253534501" ] && [ -f "$BASE_REF" ]; then
        REF_CMP_ARGS=(--compare-ref "$BASE_REF" "$HW_JSON")
        [ -n "$SUMMARY_MD" ] && REF_CMP_ARGS+=(--summary-md "$SUMMARY_MD")
        "$HOST_BIN" "${REF_CMP_ARGS[@]}"
    fi
fi

# STAGE 2: Isolated Native Host-SSE2 Fast Path vs QEMU SoftFloat (runs AFTER Stage 1 passes!)
if [ "$STAGE" = "all" ] || [ "$STAGE" = "stage2" ]; then
    echo "=== [Stage 2] Executing shared SSE/SSE2 corpus on isolated native host-SSE2 fast path (Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=0) ==="
    run_qemu_guest "$WORK_DIR/sse_guest.bin" "$WORK_DIR/cases.bin" \
        "$WORK_DIR/fast_sse.bin" "$WORK_DIR/fast_sse.stats" \
        Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=0
    echo "  Host-SSE2 isolated path stats: $(tr -d '\r' < "$WORK_DIR/fast_sse.stats")"
    FA_HXF="$(parse_stat "$WORK_DIR/fast_sse.stats" hx87_fast)"
    FA_SSF="$(parse_stat "$WORK_DIR/fast_sse.stats" sse_fast)"
    FA_HSSE_JIT="$(parse_stat "$WORK_DIR/fast_sse.stats" hsse_jit_fast)"
    if [ "$FA_HXF" -ne 0 ]; then
        echo "run_sse_verify: FAIL — Stage 2 SSE2-isolated run unexpectedly hit host-x87 fast path (hx87_fast=$FA_HXF)" >&2
        exit 1
    fi
    if [ -z "$CASE_ID" ] && [ -z "$OP_FILTER" ] && { [ "$FA_SSF" -le 0 ] || [ "$FA_HSSE_JIT" -le 0 ]; }; then
        echo "run_sse_verify: FAIL — Stage 2 host-SSE2 run expected sse_fast>0 and hsse_jit_fast>0 (sse_fast=$FA_SSF hsse_jit_fast=$FA_HSSE_JIT)!" >&2
        exit 1
    fi
    CMP2_ARGS=(--compare-stage2 "$WORK_DIR/cases.bin" "$WORK_DIR/fast_sse.bin" "$WORK_DIR/soft.bin"
               --label "Isolated Native Host-SSE2 Fast Path vs SoftFloat")
    [ -n "$SUMMARY_MD" ] && CMP2_ARGS+=(--summary-md "$SUMMARY_MD")
    "$HOST_BIN" "${CMP2_ARGS[@]}"

    # Stage 2a: Per-Operation Native Host-SSE2 Fast-Path Accounting & CI Gate
    # Runs each of the 20 native fast-path operations individually (16 hsse_try
    # JIT-accelerated ops: ADD/SUB/MUL/DIV x PS/SS/PD/SD, plus 4 helper-accelerated
    # SQRT x PS/SS/PD/SD) against the exact extracted SoftFloat baseline using
    # unmodified QEMU runtime Y2KBOX_FP_PATH_STATS counters so CI fails if ANY
    # op has 0 native fast-path hits, 0 hsse_jit_fast hits (for the 16 JIT ops),
    # count mismatch, x87 leak, or bit-exact diff.
    if [ -z "$CASE_ID" ]; then
        NATIVE_FAST_OPS=(ADDPS SUBPS MULPS DIVPS ADDSS SUBSS MULSS DIVSS ADDPD SUBPD MULPD DIVPD ADDSD SUBSD MULSD DIVSD SQRTPS SQRTSS SQRTPD SQRTSD)
        if [ -n "$OP_FILTER" ]; then
            FILTERED_FAST_OPS=()
            for fop in "${NATIVE_FAST_OPS[@]}"; do
                if [ "$fop" = "$OP_FILTER" ]; then
                    FILTERED_FAST_OPS+=("$fop")
                fi
            done
            NATIVE_FAST_OPS=("${FILTERED_FAST_OPS[@]}")
        fi
        if [ "${#NATIVE_FAST_OPS[@]}" -gt 0 ]; then
            echo "=== [Stage 2a] Per-Operation Native Host-SSE2 Fast-Path Accounting (20 native ops: 16 JIT + 4 helper) ==="
            printf "  %-8s %8s %10s %10s %10s %8s %12s\n" "OP" "CASES" "SSE_FAST" "HSSE_JIT" "SSE_SOFT" "FAST_%" "BIT_EXACT"
            printf "  %-8s %8s %10s %10s %10s %8s %12s\n" "--------" "--------" "----------" "----------" "----------" "--------" "------------"
            if [ -n "$SUMMARY_MD" ]; then
                {
                    echo "### Stage 2a: Per-Operation Native Host-SSE2 Fast-Path Accounting (20 native ops)"
                    echo ""
                    echo "Measured directly from unmodified QEMU runtime \`Y2KBOX_FP_PATH_STATS=1\` counters in isolated SSE2 fast-path mode (\`Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=0\`). The 16 \`ADD/SUB/MUL/DIV\` ops require \`hsse_jit_fast > 0\`; the 4 \`SQRT\` ops use native SSE2 helper fast paths (\`hsse_jit_fast == 0\`). Software fallbacks are accounted separately."
                    echo ""
                    echo "| Operation | Generated Cases | Native \`sse_fast\` | JIT \`hsse_jit\` | Software \`sse_soft\` | Fast-Path Share | Bit-Exact |"
                    echo "|---|---:|---:|---:|---:|---:|---|"
                } >> "$SUMMARY_MD"
            fi
            FP_TOT_CASES=0
            FP_TOT_FAST=0
            FP_TOT_JIT=0
            FP_TOT_SOFT=0
            FP_ANY_FAIL=0
            for fop in "${NATIVE_FAST_OPS[@]}"; do
                OP_CASES_BIN="$WORK_DIR/fp_${fop}.cases"
                OP_SOFT_BIN="$WORK_DIR/fp_${fop}.soft"
                OP_FAST_BIN="$WORK_DIR/fp_${fop}.fast"
                OP_FAST_STATS="$WORK_DIR/fp_${fop}.stats"
                EXT_OUT="$("$HOST_BIN" --extract-op "$WORK_DIR/cases.bin" "$WORK_DIR/soft.bin" "$fop" "$OP_CASES_BIN" "$OP_SOFT_BIN")"
                OP_CNT="$(printf '%s\n' "$EXT_OUT" | tr -d '\r' | sed -n 's/.*count=\([0-9][0-9]*\).*/\1/p' | head -n 1)"
                OP_CNT="${OP_CNT:-0}"
                run_qemu_guest "$WORK_DIR/sse_guest.bin" "$OP_CASES_BIN" \
                    "$OP_FAST_BIN" "$OP_FAST_STATS" \
                    Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=0
                OP_HXF="$(parse_stat "$OP_FAST_STATS" hx87_fast)"
                OP_SSF="$(parse_stat "$OP_FAST_STATS" sse_fast)"
                OP_HSSE_JIT="$(parse_stat "$OP_FAST_STATS" hsse_jit_fast)"
                OP_SSS="$(parse_stat "$OP_FAST_STATS" sse_soft)"
                OP_EXPECT_JIT=1
                case "$fop" in
                    SQRT*) OP_EXPECT_JIT=0 ;;
                esac
                OP_STATUS="PASS"
                if ! "$HOST_BIN" --compare-stage2 "$OP_CASES_BIN" "$OP_FAST_BIN" "$OP_SOFT_BIN" \
                        --label "Per-Op Native Fast Path ($fop)" >/dev/null; then
                    OP_STATUS="FAIL(DIFF)"
                    FP_ANY_FAIL=1
                fi
                if [ "$OP_HXF" -ne 0 ]; then
                    OP_STATUS="FAIL(HX87=${OP_HXF})"
                    FP_ANY_FAIL=1
                elif [ "$OP_SSF" -le 0 ]; then
                    OP_STATUS="FAIL(ZERO_FAST)"
                    FP_ANY_FAIL=1
                elif [ $((OP_SSF + OP_SSS)) -ne "$OP_CNT" ]; then
                    OP_STATUS="FAIL(SUM!=${OP_CNT})"
                    FP_ANY_FAIL=1
                elif [ "$OP_EXPECT_JIT" -eq 1 ] && [ "$OP_HSSE_JIT" -le 0 ]; then
                    OP_STATUS="FAIL(ZERO_JIT)"
                    FP_ANY_FAIL=1
                elif [ "$OP_EXPECT_JIT" -eq 0 ] && [ "$OP_HSSE_JIT" -ne 0 ]; then
                    OP_STATUS="FAIL(JIT=${OP_HSSE_JIT})"
                    FP_ANY_FAIL=1
                elif [ "$OP_HSSE_JIT" -gt "$OP_SSF" ]; then
                    OP_STATUS="FAIL(JIT>FAST)"
                    FP_ANY_FAIL=1
                fi
                if [ "$OP_CNT" -gt 0 ]; then
                    OP_PCT="$(awk -v f="$OP_SSF" -v c="$OP_CNT" 'BEGIN { printf "%.1f%%", (100.0 * f) / c }')"
                else
                    OP_PCT="0.0%"
                fi
                printf "  %-8s %8d %10d %10d %10d %8s %12s\n" "$fop" "$OP_CNT" "$OP_SSF" "$OP_HSSE_JIT" "$OP_SSS" "$OP_PCT" "$OP_STATUS"
                if [ -n "$SUMMARY_MD" ]; then
                    echo "| \`$fop\` | $OP_CNT | $OP_SSF | $OP_HSSE_JIT | $OP_SSS | $OP_PCT | $OP_STATUS |" >> "$SUMMARY_MD"
                fi
                FP_TOT_CASES=$((FP_TOT_CASES + OP_CNT))
                FP_TOT_FAST=$((FP_TOT_FAST + OP_SSF))
                FP_TOT_JIT=$((FP_TOT_JIT + OP_HSSE_JIT))
                FP_TOT_SOFT=$((FP_TOT_SOFT + OP_SSS))
            done
            if [ "$FP_TOT_CASES" -gt 0 ]; then
                TOT_PCT="$(awk -v f="$FP_TOT_FAST" -v c="$FP_TOT_CASES" 'BEGIN { printf "%.1f%%", (100.0 * f) / c }')"
            else
                TOT_PCT="0.0%"
            fi
            printf "  %-8s %8s %10s %10s %10s %8s %12s\n" "--------" "--------" "----------" "----------" "----------" "--------" "------------"
            printf "  %-8s %8d %10d %10d %10d %8s %12s\n" "TOTAL" "$FP_TOT_CASES" "$FP_TOT_FAST" "$FP_TOT_JIT" "$FP_TOT_SOFT" "$TOT_PCT" "$([ "$FP_ANY_FAIL" -eq 0 ] && echo PASS || echo FAIL)"
            if [ -n "$SUMMARY_MD" ]; then
                {
                    echo "| **TOTAL (20 native ops)** | **$FP_TOT_CASES** | **$FP_TOT_FAST** | **$FP_TOT_JIT** | **$FP_TOT_SOFT** | **$TOT_PCT** | **$([ "$FP_ANY_FAIL" -eq 0 ] && echo PASS || echo FAIL)** |"
                    echo ""
                    echo "- Full-corpus isolated Stage 2 native fast-path hits (including cross-unit \`SEQ_FAST_TRANS\` & \`SEQ_X87_MF_SSE2\`): \`sse_fast=$FA_SSF\`, \`hsse_jit_fast=$FA_HSSE_JIT\` (\`hx87_fast=$FA_HXF\`)."
                    echo ""
                } >> "$SUMMARY_MD"
            fi
            if [ "$FP_ANY_FAIL" -ne 0 ]; then
                echo "run_sse_verify: FAIL — per-operation native SSE2 fast-path accounting failed (zero native/JIT hits, isolation breach, count mismatch, or bit-exact diff)!" >&2
                exit 1
            fi
            echo "per-op-fast-path: PASS — all ${#NATIVE_FAST_OPS[@]} native host-SSE2 operations verified with nonzero native sse_fast hits (total sse_fast=$FP_TOT_FAST, hsse_jit_fast=$FP_TOT_JIT, sse_soft=$FP_TOT_SOFT) and 100% bit-exact equality"
        fi
    fi

    echo "=== [Stage 2b] Executing shared SSE/SSE2 corpus with BOTH fast paths enabled (Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=0) ==="
    run_qemu_guest "$WORK_DIR/sse_guest.bin" "$WORK_DIR/cases.bin" \
        "$WORK_DIR/fast_both.bin" "$WORK_DIR/fast_both.stats" \
        Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=0
    echo "  Combined fast-path stats: $(tr -d '\r' < "$WORK_DIR/fast_both.stats")"
    FB_HXF="$(parse_stat "$WORK_DIR/fast_both.stats" hx87_fast)"
    FB_HX87_JIT="$(parse_stat "$WORK_DIR/fast_both.stats" hx87_jit_fast)"
    FB_SSF="$(parse_stat "$WORK_DIR/fast_both.stats" sse_fast)"
    FB_HSSE_JIT="$(parse_stat "$WORK_DIR/fast_both.stats" hsse_jit_fast)"
    if [ -z "$CASE_ID" ] && [ -z "$OP_FILTER" ]; then
        if [ "$FB_SSF" -le 0 ] || [ "$FB_HSSE_JIT" -le 0 ] || [ "$FB_HXF" -le 0 ] || [ "$FB_HX87_JIT" -le 0 ]; then
            echo "run_sse_verify: FAIL — Stage 2b combined run expected sse_fast>0, hsse_jit_fast>0, hx87_fast>0, hx87_jit_fast>0 (sse_fast=$FB_SSF hsse_jit_fast=$FB_HSSE_JIT hx87_fast=$FB_HXF hx87_jit_fast=$FB_HX87_JIT)" >&2
            exit 1
        fi
    fi
    CMP2B_ARGS=(--compare-stage2 "$WORK_DIR/cases.bin" "$WORK_DIR/fast_both.bin" "$WORK_DIR/soft.bin"
                --label "Combined Host-SSE2 + Host-x87 Fast Paths vs SoftFloat")
    [ -n "$SUMMARY_MD" ] && CMP2B_ARGS+=(--summary-md "$SUMMARY_MD")
    "$HOST_BIN" "${CMP2B_ARGS[@]}"
fi
