#!/bin/bash
# Y2KBox Two-Stage x87/FPU Verification Runner
#
# Execution order (strictly enforced):
#   0. Pre-flight: build native Stage 1 harness, verify x87 assembly via objdump,
#      detect physical CPU identity, and verify independent x87 vs SSE2 path
#      isolation (4-mode matrix with Y2KBOX_FP_PATH_STATS=1).
#   1. Stage 1: Physical x87 hardware vs QEMU SoftFloat
#      (Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1).
#      NEVER silently skips or reports fake pass when hardware is unavailable.
#      If Stage 1 fails, execution stops immediately so Stage 2 cannot hide it.
#   2. Stage 2: Native host-x87 fast path (Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=1)
#      vs QEMU SoftFloat (Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1), reusing the
#      exact same directed + deterministic randomized corpus.
#
# Usage:
#   xp/x87verify/run_x87_verify.sh [BUILD_DIR] [options]
#
# Options:
#   --stage all|isolation|stage1|stage2|hw-only   (default: all)
#   --tier fast|ci|nightly                (default: ci)
#   --trials N                            Override random trial count
#   --seed HEX                            Deterministic 64-bit seed
#   --op NAME                             Run only a single x87 operation
#   --case-id N                           Rerun a single failing case ID
#   --strict-hw                           Fail Stage 1 on documented known SoftFloat gaps
#   --require-northwood                   Require bare-metal Intel P4 Northwood (F15 M2)
#   --summary-md FILE                     Append Markdown report (e.g. $GITHUB_STEP_SUMMARY)
#   --ref-out FILE                        Save versioned hardware reference JSON
#   --ref-bin-out FILE                    Save raw binary hardware result corpus
#
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="build"
STAGE="all"
TIER="ci"
TRIALS=""
SEED="0x59324B4258383701"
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
        *) echo "run_x87_verify: unknown option '$1'" >&2; exit 2 ;;
    esac
done

QEMU_BIN="$BUILD_DIR/qemu-system-i386"
[ -x "$QEMU_BIN.exe" ] && QEMU_BIN="$QEMU_BIN.exe"
if [ "$STAGE" != "hw-only" ] && [ ! -x "$QEMU_BIN" ]; then
    echo "run_x87_verify: FAIL — QEMU binary not found at $QEMU_BIN" >&2
    exit 1
fi

PCBIOS_DIR="$BUILD_DIR/pc-bios"
[ -d "$PCBIOS_DIR" ] || PCBIOS_DIR="$(cd "$HERE/../.." && pwd)/pc-bios"

WORK_DIR="$BUILD_DIR/x87verify-work"
mkdir -p "$WORK_DIR"

CC="${CC:-gcc}"
HOST_BIN="$WORK_DIR/x87_verify"
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) HOST_BIN="$WORK_DIR/x87_verify.exe" ;;
esac

echo "=== [Pre-flight] Building native Stage 1 harness & guest runners ==="
"$CC" -std=c11 -O2 -Wall -Wextra -Werror -c "$HERE/x87_hw_ops.S" -o "$WORK_DIR/x87_hw_ops.o"
"$HERE/check_hw_asm.sh" "$WORK_DIR/x87_hw_ops.o"
"$CC" -std=c11 -O2 -Wall -Wextra -Werror "$HERE/x87_verify.c" "$WORK_DIR/x87_hw_ops.o" -o "$HOST_BIN"

if [ "$STAGE" != "hw-only" ]; then
    nasm -fbin "$HERE/x87_guest.asm" -o "$WORK_DIR/x87_guest.bin"
    nasm -fbin "$HERE/sse2_isolation_probe.asm" -o "$WORK_DIR/sse2_isolation_probe.bin"
fi

echo "=== [Pre-flight] Host CPU Identity & Hardware Provenance ==="
CPU_INFO="$("$HOST_BIN" --cpu-info | tr -d '\r')" || {
    echo "run_x87_verify: UNAVAILABLE — host CPU does not expose physical x87 FPU" >&2
    if [ -n "$SUMMARY_MD" ]; then
        {
            echo "## Stage 1: Physical x87 Hardware Verification — UNAVAILABLE"
            echo ""
            echo "Host runner lacks physical x87 hardware execution support. Stage 1 was NOT executed."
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
    echo "run_x87_verify: UNAVAILABLE — --require-northwood requested, but host is '$CPU_BRAND' (class=$CPU_HW_CLASS, not Intel Pentium 4 Northwood F15 M2)." >&2
    if [ -n "$SUMMARY_MD" ]; then
        {
            echo "## Stage 1 (Pentium 4 Northwood Reference): UNAVAILABLE / NOT EXECUTED"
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
        echo "run_x87_verify: FAIL — QEMU exited unexpectedly with code $rc" >&2
        exit 1
    fi
    if [ ! -s "$stats" ]; then
        echo "run_x87_verify: FAIL — missing Y2KBOX_FP_PATH_STATS output at $stats" >&2
        exit 1
    fi
}

parse_stat() {
    # $1=file $2=key
    tr -d '\r' < "$1" | awk -v k="$2=" '{for(i=1;i<=NF;i++) if(index($i,k)==1){sub(k,"",$i); print $i}}'
}

verify_isolation() {
    echo "=== [Isolation] Verifying independent Y2KBOX_NO_HX87 vs Y2KBOX_NO_SSE_FAST controls ==="
    local chk_ref=""
    local modes=(
        "pure_softfloat:1:0:1:0:gt0:0:gt0:0"
        "hx87_only:0:0:1:gt0:any:0:gt0:gt0"
        "hx87_no_jit:0:1:0:gt0:any:gt0:any:0"
        "sse2_only:1:0:0:0:gt0:gt0:any:0"
        "both_fast:0:0:0:gt0:any:gt0:any:gt0"
    )
    for spec in "${modes[@]}"; do
        IFS=: read -r label no_hx no_jit no_sse exp_hxf exp_hxs exp_ssf exp_sss exp_jit <<< "$spec"
        local out="$WORK_DIR/iso_${label}.out"
        local st="$WORK_DIR/iso_${label}.stats"
        run_qemu_guest "$WORK_DIR/sse2_isolation_probe.bin" "" "$out" "$st" \
            Y2KBOX_NO_HX87="$no_hx" Y2KBOX_NO_HX87_JIT="$no_jit" Y2KBOX_NO_SSE_FAST="$no_sse"
        local line
        line="$(cat "$st")"
        local hxf hxs ssf sss hxe sse jite jitf
        hxe="$(parse_stat "$st" hx87_enabled)"
        sse="$(parse_stat "$st" sse_fast_enabled)"
        hxf="$(parse_stat "$st" hx87_fast)"
        hxs="$(parse_stat "$st" hx87_soft)"
        ssf="$(parse_stat "$st" sse_fast)"
        sss="$(parse_stat "$st" sse_soft)"
        jite="$(parse_stat "$st" hx87_jit_enabled)"
        jitf="$(parse_stat "$st" hx87_jit_fast)"
        local exp_jite=0
        if [ "$no_hx" = "0" ] && [ "$no_jit" = "0" ]; then
            exp_jite=1
        fi
        local chk chk_sse chk_x87 chk_iso
        chk_sse="$(grep -aoE 'SSE=[0-9A-F]{8}' "$out" | head -n 1 || true)"
        chk_x87="$(grep -aoE 'X87=[0-9A-F]{8}' "$out" | head -n 1 || true)"
        chk_iso="$(grep -aoE 'ISO=[0-9A-F]{8}' "$out" | head -n 1 || true)"
        if [ -z "$chk_sse" ] || [ -z "$chk_x87" ] || [ -z "$chk_iso" ]; then
            echo "isolation: FAIL ($label) — missing SSE/X87/ISO checksum output" >&2
            exit 1
        fi
        chk="$chk_sse $chk_x87 $chk_iso"
        printf "  %-15s %s  %s\n" "$label" "$chk" "$line"

        # Verify enabled flags match requested config
        [ "$hxe" = "$((1 - no_hx))" ] || { echo "isolation: FAIL ($label) hx87_enabled=$hxe" >&2; exit 1; }
        [ "$sse" = "$((1 - no_sse))" ] || { echo "isolation: FAIL ($label) sse_fast_enabled=$sse" >&2; exit 1; }
        [ "$jite" = "$exp_jite" ] || { echo "isolation: FAIL ($label) hx87_jit_enabled=$jite expected $exp_jite" >&2; exit 1; }

        # Verify actual execution path counters!
        [ "$exp_hxf" = "0" ] && [ "$hxf" -ne 0 ] && { echo "isolation: FAIL ($label) hx87_fast=$hxf expected 0" >&2; exit 1; }
        [ "$exp_hxf" = "gt0" ] && [ "$hxf" -le 0 ] && { echo "isolation: FAIL ($label) hx87_fast=$hxf expected >0" >&2; exit 1; }
        [ "$exp_hxs" = "gt0" ] && [ "$hxs" -le 0 ] && { echo "isolation: FAIL ($label) hx87_soft=$hxs expected >0" >&2; exit 1; }
        [ "$exp_ssf" = "0" ] && [ "$ssf" -ne 0 ] && { echo "isolation: FAIL ($label) sse_fast=$ssf expected 0" >&2; exit 1; }
        [ "$exp_ssf" = "gt0" ] && [ "$ssf" -le 0 ] && { echo "isolation: FAIL ($label) sse_fast=$ssf expected >0" >&2; exit 1; }
        [ "$exp_sss" = "gt0" ] && [ "$sss" -le 0 ] && { echo "isolation: FAIL ($label) sse_soft=$sss expected >0" >&2; exit 1; }
        [ "$exp_jit" = "0" ] && [ "$jitf" -ne 0 ] && { echo "isolation: FAIL ($label) hx87_jit_fast=$jitf expected 0" >&2; exit 1; }
        [ "$exp_jit" = "gt0" ] && [ "$jitf" -le 0 ] && { echo "isolation: FAIL ($label) hx87_jit_fast=$jitf expected >0" >&2; exit 1; }

        if [ -z "$chk_ref" ]; then
            chk_ref="$chk"
        elif [ "$chk" != "$chk_ref" ]; then
            echo "isolation: FAIL ($label) checksum mismatch: got $chk expected $chk_ref" >&2
            exit 1
        fi
    done

    # Also verify legacy XPQEMU_NO_HX87=1 disables ONLY x87 and NOT SSE2!
    local out_leg="$WORK_DIR/iso_legacy.out"
    local st_leg="$WORK_DIR/iso_legacy.stats"
    run_qemu_guest "$WORK_DIR/sse2_isolation_probe.bin" "" "$out_leg" "$st_leg" \
        XPQEMU_NO_HX87=1
    local lhxf ljitf lssf
    lhxf="$(parse_stat "$st_leg" hx87_fast)"
    ljitf="$(parse_stat "$st_leg" hx87_jit_fast)"
    lssf="$(parse_stat "$st_leg" sse_fast)"
    printf "  %-15s %s\n" "legacy_no_hx87" "$(cat "$st_leg")"
    local leg_sse leg_x87 leg_iso leg_chk
    leg_sse="$(grep -aoE 'SSE=[0-9A-F]{8}' "$out_leg" | head -n 1 || true)"
    leg_x87="$(grep -aoE 'X87=[0-9A-F]{8}' "$out_leg" | head -n 1 || true)"
    leg_iso="$(grep -aoE 'ISO=[0-9A-F]{8}' "$out_leg" | head -n 1 || true)"
    leg_chk="$leg_sse $leg_x87 $leg_iso"
    if [ "$lhxf" -ne 0 ] || [ "$ljitf" -ne 0 ] || [ "$lssf" -le 0 ]; then
        echo "isolation: FAIL — legacy XPQEMU_NO_HX87=1 must disable x87 ONLY (hx87_fast=$lhxf hx87_jit_fast=$ljitf sse_fast=$lssf)" >&2
        exit 1
    fi
    if [ "$leg_chk" != "$chk_ref" ]; then
        echo "isolation: FAIL (legacy_no_hx87) checksum mismatch: got '$leg_chk' expected '$chk_ref'" >&2
        exit 1
    fi

    echo "isolation: PASS — x87 and SSE2 fast paths are independently controllable and bit-identical ($chk_ref)"
    if [ -n "$SUMMARY_MD" ]; then
        {
            echo "## Execution-Path Isolation Verification (x87 vs SSE2)"
            echo ""
            echo "- Verified all 4 independent combinations of \`Y2KBOX_NO_HX87\` and \`Y2KBOX_NO_SSE_FAST\` plus legacy \`XPQEMU_NO_HX87=1\` (x87-only)."
            echo "- Runtime \`Y2KBOX_FP_PATH_STATS\` counters confirmed each mode executed its exact target implementation path with bit-identical output (\`$chk_ref\`)."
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

# Generate shared corpus (directed + deterministic randomized)
GEN_ARGS=(--gen-cases "$WORK_DIR/cases.bin" --tier "$TIER" --seed "$SEED")
[ -n "$TRIALS" ] && GEN_ARGS+=(--trials "$TRIALS")
[ -n "$OP_FILTER" ] && GEN_ARGS+=(--op "$OP_FILTER")
[ -n "$CASE_ID" ] && GEN_ARGS+=(--case-id "$CASE_ID")
"$HOST_BIN" "${GEN_ARGS[@]}"

if [ "$STAGE" = "hw-only" ]; then
    echo "=== [Stage 1 Hardware Capture Only] Executing shared corpus on physical x87 hardware ==="
    HW_ARGS=(--run-hw "$WORK_DIR/cases.bin" "$WORK_DIR/hw.bin")
    [ -n "$REF_OUT" ] && HW_ARGS+=(--ref-out "$REF_OUT")
    "$HOST_BIN" "${HW_ARGS[@]}"
    if [ -n "$REF_BIN_OUT" ]; then
        cp "$WORK_DIR/hw.bin" "$REF_BIN_OUT"
    fi
    if [ -n "$SUMMARY_MD" ]; then
        {
            echo "## Stage 1 Hardware Reference Capture (hw-only)"
            echo ""
            echo "- **CPU:** \`$CPU_BRAND\` (\`$CPU_HW_CLASS\`, Northwood=\`$CPU_IS_NORTHWOOD\`)"
            echo "- **Seed / Tier:** \`$SEED\` / \`$TIER\`"
            echo ""
        } >> "$SUMMARY_MD"
    fi
    exit 0
fi

# Run QEMU SoftFloat reference once (shared by Stage 1 and Stage 2!)
echo "=== [QEMU SoftFloat] Executing shared corpus (Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1) ==="
run_qemu_guest "$WORK_DIR/x87_guest.bin" "$WORK_DIR/cases.bin" \
    "$WORK_DIR/soft.bin" "$WORK_DIR/soft.stats" \
    Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1
echo "  SoftFloat path stats: $(cat "$WORK_DIR/soft.stats")"
SF_HXF="$(parse_stat "$WORK_DIR/soft.stats" hx87_fast)"
SF_JITF="$(parse_stat "$WORK_DIR/soft.stats" hx87_jit_fast)"
SF_HXS="$(parse_stat "$WORK_DIR/soft.stats" hx87_soft)"
if [ "$SF_HXF" -ne 0 ] || [ "$SF_JITF" -ne 0 ]; then
    echo "run_x87_verify: FAIL — SoftFloat run unexpectedly hit host-x87 fast path (hx87_fast=$SF_HXF hx87_jit_fast=$SF_JITF)" >&2
    exit 1
fi
if [ -z "$CASE_ID" ] && [ -z "$OP_FILTER" ] && [ "$SF_HXS" -le 0 ]; then
    echo "run_x87_verify: FAIL — SoftFloat run recorded 0 soft x87 ops" >&2
    exit 1
fi

# STAGE 1: Physical x87 Hardware vs QEMU SoftFloat (runs FIRST!)
if [ "$STAGE" = "all" ] || [ "$STAGE" = "stage1" ]; then
    echo "=== [Stage 1] Executing shared corpus on physical x87 hardware ==="
    HW_ARGS=(--run-hw "$WORK_DIR/cases.bin" "$WORK_DIR/hw.bin")
    [ -n "$REF_OUT" ] && HW_ARGS+=(--ref-out "$REF_OUT")
    "$HOST_BIN" "${HW_ARGS[@]}"
    if [ -n "$REF_BIN_OUT" ]; then
        cp "$WORK_DIR/hw.bin" "$REF_BIN_OUT"
    fi

    CMP1_ARGS=(--compare-stage1 "$WORK_DIR/cases.bin" "$WORK_DIR/hw.bin" "$WORK_DIR/soft.bin")
    [ "$STRICT_HW" -eq 1 ] && CMP1_ARGS+=(--strict-hw)
    [ -n "$SUMMARY_MD" ] && CMP1_ARGS+=(--summary-md "$SUMMARY_MD")
    "$HOST_BIN" "${CMP1_ARGS[@]}"
fi

# STAGE 2: Native Host-x87 Fast Path vs QEMU SoftFloat (runs AFTER Stage 1 passes!)
if [ "$STAGE" = "all" ] || [ "$STAGE" = "stage2" ]; then
    echo "=== [Stage 2] Executing shared corpus on native host-x87 fast path (Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=1) ==="
    run_qemu_guest "$WORK_DIR/x87_guest.bin" "$WORK_DIR/cases.bin" \
        "$WORK_DIR/fast.bin" "$WORK_DIR/fast.stats" \
        Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=1
    echo "  Host-x87 path stats: $(cat "$WORK_DIR/fast.stats")"
    FA_HXF="$(parse_stat "$WORK_DIR/fast.stats" hx87_fast)"
    FA_JITF="$(parse_stat "$WORK_DIR/fast.stats" hx87_jit_fast)"
    FA_SSF="$(parse_stat "$WORK_DIR/fast.stats" sse_fast)"
    if [ "$FA_SSF" -ne 0 ]; then
        echo "run_x87_verify: FAIL — Stage 2 x87-isolated run unexpectedly hit SSE2 fast path (sse_fast=$FA_SSF)" >&2
        exit 1
    fi
    if [ -z "$CASE_ID" ] && [ -z "$OP_FILTER" ] && { [ "$FA_HXF" -le 0 ] || [ "$FA_JITF" -le 0 ]; }; then
        echo "run_x87_verify: FAIL — Stage 2 host-x87 run did not exercise JIT trampolines (hx87_fast=$FA_HXF hx87_jit_fast=$FA_JITF)!" >&2
        exit 1
    fi

    CMP2_ARGS=(--compare-stage2 "$WORK_DIR/cases.bin" "$WORK_DIR/soft.bin" "$WORK_DIR/fast.bin")
    [ -n "$SUMMARY_MD" ] && CMP2_ARGS+=(--summary-md "$SUMMARY_MD")
    "$HOST_BIN" "${CMP2_ARGS[@]}"

    # Stage 2a: Per-Operation Native Host-x87 JIT Trampoline Gate (PR #50 + PR #53)
    # Verifies every PR #50 (FI*L, FCOM*, FICOM*) and PR #53 (FTST, FCOMPP,
    # FUCOM*, FCOMI*, FIST*, TRY_FST*) trampoline family individually against
    # extracted SoftFloat results, failing CI if ANY trampoline silently drops
    # to 0 hx87_jit_fast hits, leaks sse_fast, or differs from SoftFloat.
    if [ -z "$CASE_ID" ]; then
        HX87_JIT_OPS=(
            fadd_m32 fsub_m64 fmul_m32 fdiv_m64
            fadd_st0_st1 fmul_st1_st0 fdivp_st1_st0
            fiadd_m32 fisub_m32 fisubr_m32 fimul_m32 fidiv_m32 fidivr_m32
            fcom_m32 fcomp_m32 fcom_m64 fcomp_m64 ficom_m32 ficomp_m32
            fcom_st1 fcomp_st1 ftst fcompp
            fucom_st1 fucomp_st1 fucompp
            fcomi_st1 fcomip_st1 fucomi_st1 fucomip_st1
            fist_m16 fist_m32 fistp_m64 fst_m32 fst_m64 seq_fldcw_toggle_chain
        )
        if [ -n "$OP_FILTER" ]; then
            FILTERED_X87_OPS=()
            for xop in "${HX87_JIT_OPS[@]}"; do
                if [ "$xop" = "$OP_FILTER" ]; then
                    FILTERED_X87_OPS+=("$xop")
                fi
            done
            HX87_JIT_OPS=("${FILTERED_X87_OPS[@]}")
        fi
        if [ "${#HX87_JIT_OPS[@]}" -gt 0 ]; then
            echo "=== [Stage 2a] Per-Operation Host-x87 JIT Trampoline Gate (PR #50 + PR #53: ${#HX87_JIT_OPS[@]} ops) ==="
            printf "  %-24s %8s %10s %10s %12s\n" "OP" "CASES" "HX87_FAST" "HX87_JIT" "BIT_EXACT"
            printf "  %-24s %8s %10s %10s %12s\n" "------------------------" "--------" "----------" "----------" "------------"
            if [ -n "$SUMMARY_MD" ]; then
                {
                    echo "### Stage 2a: Per-Operation Host-x87 JIT Trampoline Gate (PR #50 + PR #53)"
                    echo ""
                    echo "| Operation | Extracted Cases | \`hx87_fast\` | \`hx87_jit_fast\` | Bit-Exact |"
                    echo "|---|---:|---:|---:|---|"
                } >> "$SUMMARY_MD"
            fi
            X87_TOT_CASES=0
            X87_TOT_FAST=0
            X87_TOT_JIT=0
            X87_ANY_FAIL=0
            for xop in "${HX87_JIT_OPS[@]}"; do
                OP_CASES_BIN="$WORK_DIR/hx87_${xop}.cases"
                OP_SOFT_BIN="$WORK_DIR/hx87_${xop}.soft"
                OP_FAST_BIN="$WORK_DIR/hx87_${xop}.fast"
                OP_FAST_STATS="$WORK_DIR/hx87_${xop}.stats"
                EXT_OUT="$("$HOST_BIN" --extract-op "$WORK_DIR/cases.bin" "$WORK_DIR/soft.bin" "$xop" "$OP_CASES_BIN" "$OP_SOFT_BIN" --warm-jit)"
                OP_CNT="$(printf '%s\n' "$EXT_OUT" | tr -d '\r' | sed -n 's/.*count=\([0-9][0-9]*\).*/\1/p' | head -n 1)"
                OP_CNT="${OP_CNT:-0}"
                run_qemu_guest "$WORK_DIR/x87_guest.bin" "$OP_CASES_BIN" \
                    "$OP_FAST_BIN" "$OP_FAST_STATS" \
                    Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=1
                OP_HXF="$(parse_stat "$OP_FAST_STATS" hx87_fast)"
                OP_JITF="$(parse_stat "$OP_FAST_STATS" hx87_jit_fast)"
                OP_SSF="$(parse_stat "$OP_FAST_STATS" sse_fast)"
                OP_STATUS="PASS"
                if ! "$HOST_BIN" --compare-stage2 "$OP_CASES_BIN" "$OP_SOFT_BIN" "$OP_FAST_BIN" >/dev/null; then
                    OP_STATUS="FAIL(DIFF)"
                    X87_ANY_FAIL=1
                fi
                if [ "$OP_SSF" -ne 0 ]; then
                    OP_STATUS="FAIL(SSE=${OP_SSF})"
                    X87_ANY_FAIL=1
                elif [ "$OP_HXF" -le 0 ]; then
                    OP_STATUS="FAIL(ZERO_FAST)"
                    X87_ANY_FAIL=1
                elif [ "$OP_JITF" -le 0 ]; then
                    OP_STATUS="FAIL(ZERO_JIT)"
                    X87_ANY_FAIL=1
                elif [ "$OP_JITF" -gt "$OP_HXF" ]; then
                    OP_STATUS="FAIL(JIT>FAST)"
                    X87_ANY_FAIL=1
                fi
                printf "  %-24s %8d %10d %10d %12s\n" "$xop" "$OP_CNT" "$OP_HXF" "$OP_JITF" "$OP_STATUS"
                if [ -n "$SUMMARY_MD" ]; then
                    echo "| \`$xop\` | $OP_CNT | $OP_HXF | $OP_JITF | $OP_STATUS |" >> "$SUMMARY_MD"
                fi
                X87_TOT_CASES=$((X87_TOT_CASES + OP_CNT))
                X87_TOT_FAST=$((X87_TOT_FAST + OP_HXF))
                X87_TOT_JIT=$((X87_TOT_JIT + OP_JITF))
            done
            printf "  %-24s %8s %10s %10s %12s\n" "------------------------" "--------" "----------" "----------" "------------"
            printf "  %-24s %8d %10d %10d %12s\n" "TOTAL" "$X87_TOT_CASES" "$X87_TOT_FAST" "$X87_TOT_JIT" "$([ "$X87_ANY_FAIL" -eq 0 ] && echo PASS || echo FAIL)"
            if [ -n "$SUMMARY_MD" ]; then
                {
                    echo "| **TOTAL (${#HX87_JIT_OPS[@]} JIT ops)** | **$X87_TOT_CASES** | **$X87_TOT_FAST** | **$X87_TOT_JIT** | **$([ "$X87_ANY_FAIL" -eq 0 ] && echo PASS || echo FAIL)** |"
                    echo ""
                } >> "$SUMMARY_MD"
            fi
            if [ "$X87_ANY_FAIL" -ne 0 ]; then
                echo "run_x87_verify: FAIL — Stage 2a per-operation host-x87 JIT trampoline gate failed!" >&2
                exit 1
            fi
            echo "hx87-jit-per-op: PASS — all ${#HX87_JIT_OPS[@]} PR #50 + PR #53 host-x87 JIT trampoline ops fired (hx87_jit_fast=$X87_TOT_JIT) and matched SoftFloat bit-for-bit"
        fi
    fi

    # Stage 2b: Full-Corpus Host-x87 C-Helper Hardware Fast Path Verification
    # Disables JIT trampolines (Y2KBOX_NO_HX87_JIT=1) so every C hardware fast
    # path (PR #50 fist*/fcom*/fi*l helpers, x87_trig_eval_128, and fallbacks)
    # is verified independently against SoftFloat across the full corpus.
    echo "=== [Stage 2b] Full-corpus Host-x87 C-helper fast paths (Y2KBOX_NO_HX87=0 Y2KBOX_NO_HX87_JIT=1 Y2KBOX_NO_SSE_FAST=1) ==="
    run_qemu_guest "$WORK_DIR/x87_guest.bin" "$WORK_DIR/cases.bin" \
        "$WORK_DIR/fast_nojit.bin" "$WORK_DIR/fast_nojit.stats" \
        Y2KBOX_NO_HX87=0 Y2KBOX_NO_HX87_JIT=1 Y2KBOX_NO_SSE_FAST=1
    echo "  Host-x87 C-helper stats: $(cat "$WORK_DIR/fast_nojit.stats")"
    NJ_HXF="$(parse_stat "$WORK_DIR/fast_nojit.stats" hx87_fast)"
    NJ_JITF="$(parse_stat "$WORK_DIR/fast_nojit.stats" hx87_jit_fast)"
    NJ_SSF="$(parse_stat "$WORK_DIR/fast_nojit.stats" sse_fast)"
    if [ "$NJ_SSF" -ne 0 ] || [ "$NJ_JITF" -ne 0 ]; then
        echo "run_x87_verify: FAIL — Stage 2b no-JIT run expected hx87_jit_fast=0 and sse_fast=0 (hx87_jit_fast=$NJ_JITF sse_fast=$NJ_SSF)" >&2
        exit 1
    fi
    if [ -z "$CASE_ID" ] && [ -z "$OP_FILTER" ] && [ "$NJ_HXF" -le 0 ]; then
        echo "run_x87_verify: FAIL — Stage 2b C-helper fast-path run recorded 0 hx87_fast ops!" >&2
        exit 1
    fi
    "$HOST_BIN" --compare-stage2 "$WORK_DIR/cases.bin" "$WORK_DIR/soft.bin" "$WORK_DIR/fast_nojit.bin"
    if [ -n "$SUMMARY_MD" ]; then
        {
            echo "- **Stage 2b Full-Corpus Host-x87 C-Helper Fast Paths (\`Y2KBOX_NO_HX87_JIT=1\`):** PASS (\`hx87_fast=$NJ_HXF\`, \`hx87_jit_fast=$NJ_JITF\`, \`sse_fast=$NJ_SSF\`, 100% bit-exact vs SoftFloat)."
            echo ""
        } >> "$SUMMARY_MD"
    fi
fi
