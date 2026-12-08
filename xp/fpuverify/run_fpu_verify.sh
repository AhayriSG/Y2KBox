#!/bin/bash
# Y2KBox Unified Cross-Unit x87/MMX/SSE/SSE2 Interaction, Memory-Boundary,
# and Deterministic Randomized Sequence Verification Runner (PR #21).
#
# Execution order (strictly enforced):
#   Pre-flight: Build native pure-ASM sequence executor, audit via check_hw_asm.sh,
#               assemble 32-bit Multiboot guest (CR0.PG|WP + 4-page arena + IDT),
#               probe CPU provenance, generate deterministic corpus.
#   Stage 0:    Independent Executor & Capture Self-Validation (FXSAVE->FNSTENV
#               non-contamination, #PF CR2/err, #GP, #MF, #XM, negative controls,
#               canaries, host CW/MXCSR cleanliness) on native HW & QEMU SoftFloat.
#   Stage 1:    Native physical x86 silicon (isolated subprocesses for faulting cases)
#               vs QEMU SoftFloat (Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1).
#   Stage 2:    4-Configuration QEMU Differential Matrix (100% bit-exact + runtime
#               Y2KBOX_FP_PATH_STATS assertions + metamorphic invariants + replay):
#                 1. SoftFloat     (Y2KBOX_NO_HX87=1, Y2KBOX_NO_SSE_FAST=1): hx87=0, sse=0
#                 2. x87-Fast-Only (Y2KBOX_NO_HX87=0, Y2KBOX_NO_SSE_FAST=1): hx87>0, sse=0
#                 3. SSE2-Fast-Only(Y2KBOX_NO_HX87=1, Y2KBOX_NO_SSE_FAST=0): hx87=0, sse>0
#                 4. Combined-Fast (Y2KBOX_NO_HX87=0, Y2KBOX_NO_SSE_FAST=0): hx87>0, sse>0
#                 5. Double-Run Deterministic Replay on Combined-Fast (100% bit-exact)
#
# Usage:
#   xp/fpuverify/run_fpu_verify.sh [BUILD_DIR] [options]
#
# Options:
#   --tier fast|ci|nightly|extended   (default: ci)
#   --seed HEX                        Deterministic 64-bit seed
#   --extra-seeds N                   Additional deterministic seeds (default: 0)
#   --strict-hw                       Fail Stage 1 on documented upstream QEMU gaps
#   --summary-md FILE                 Append Markdown report (e.g. $GITHUB_STEP_SUMMARY)
#   --cpu-out FILE                    Save CPU provenance JSON artifact
#
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

T_START=$SECONDS

HERE="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="build"
TIER="ci"
SEED="0x20260421CAFEBABE"
EXTRA_SEEDS="0"
STRICT_HW=0
SUMMARY_MD=""
CPU_OUT=""

if [ $# -gt 0 ] && [[ "$1" != --* ]]; then
    BUILD_DIR="$1"
    shift
fi

while [ $# -gt 0 ]; do
    case "$1" in
        --tier) TIER="$2"; shift 2 ;;
        --seed) SEED="$2"; shift 2 ;;
        --extra-seeds) EXTRA_SEEDS="$2"; shift 2 ;;
        --strict-hw) STRICT_HW=1; shift ;;
        --summary-md) SUMMARY_MD="$2"; shift 2 ;;
        --cpu-out) CPU_OUT="$2"; shift 2 ;;
        *) echo "run_fpu_verify: unknown option '$1'" >&2; exit 2 ;;
    esac
done

QEMU_BIN="$BUILD_DIR/qemu-system-i386"
[ -x "$QEMU_BIN.exe" ] && QEMU_BIN="$QEMU_BIN.exe"
if [ ! -x "$QEMU_BIN" ]; then
    echo "run_fpu_verify: FAIL — QEMU binary not found at $QEMU_BIN" >&2
    exit 1
fi

PCBIOS_DIR="$BUILD_DIR/pc-bios"
[ -d "$PCBIOS_DIR" ] || PCBIOS_DIR="$(cd "$HERE/../.." && pwd)/pc-bios"

WORK_DIR="$BUILD_DIR/fpuverify-work"
mkdir -p "$WORK_DIR"

CC="${CC:-gcc}"
HOST_BIN="$WORK_DIR/fpu_verify"
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) HOST_BIN="$WORK_DIR/fpu_verify.exe" ;;
esac

echo "=== [Pre-flight] Building unified x87/MMX/SSE/SSE2 sequence harness & 32-bit paged guest ==="
"$CC" -std=c11 -O2 -Wall -Wextra -Werror -c "$HERE/fpu_hw_ops.S" -o "$WORK_DIR/fpu_hw_ops.o"
"$HERE/check_hw_asm.sh" "$WORK_DIR/fpu_hw_ops.o"
"$CC" -std=c11 -O2 -Wall -Wextra -Werror "$HERE/fpu_verify.c" "$WORK_DIR/fpu_hw_ops.o" -lm -o "$HOST_BIN"
nasm -fbin "$HERE/fpu_guest.asm" -o "$WORK_DIR/fpu_guest.bin"

CPU_JSON="${CPU_OUT:-$WORK_DIR/cpu_provenance.json}"
CPU_LINE="$("$HOST_BIN" --cpu-info "$CPU_JSON" | tr -d '\r')"
echo "$CPU_LINE"

GEN_LINE="$("$HOST_BIN" --gen-cases "$WORK_DIR/cases.bin" --tier "$TIER" --seed "$SEED" --extra-seeds "$EXTRA_SEEDS" | tr -d '\r')"
echo "$GEN_LINE"

run_qemu_guest() {
    # $1=out_file $2=stats_file $3...=env vars
    local out="$1" stats="$2"
    shift 2
    rm -f "$out" "$stats"
    local args=(
        -L "$PCBIOS_DIR" -accel tcg -cpu xp-p4 -m 256
        -display none -monitor none -serial none -no-reboot
        -device isa-debug-exit,iobase=0xf4,iosize=0x04
        -kernel "$WORK_DIR/fpu_guest.bin"
        -initrd "$WORK_DIR/cases.bin"
        -chardev "file,id=d,path=$out"
        -device isa-debugcon,iobase=0x402,chardev=d
    )
    set +e
    env "$@" Y2KBOX_FP_PATH_STATS=1 Y2KBOX_FP_PATH_STATS_FILE="$stats" \
        timeout 900 "$QEMU_BIN" "${args[@]}" >/dev/null 2>&1
    local rc=$?
    set -e
    # isa-debug-exit with al=0 exits QEMU with status 1 ((0 << 1) | 1)
    if [ "$rc" -ne 1 ] && [ "$rc" -ne 0 ]; then
        echo "run_fpu_verify: FAIL — QEMU exited unexpectedly with code $rc" >&2
        exit 1
    fi
    if [ ! -s "$out" ]; then
        echo "run_fpu_verify: FAIL — missing guest result output at $out" >&2
        exit 1
    fi
    if [ ! -s "$stats" ]; then
        echo "run_fpu_verify: FAIL — missing Y2KBOX_FP_PATH_STATS output at $stats" >&2
        exit 1
    fi
}

parse_stat() {
    tr -d '\r' < "$1" | sed -n "s/.*${2}=\([0-9][0-9]*\).*/\1/p" | head -n 1
}

# Run a harness subcommand, always printing its stdout/stderr even on failure.
run_capture() {
    local var_name="$1"
    shift
    local out="" rc=0
    set +e
    out="$("$@" 2>&1 | tr -d '\r')"
    rc=${PIPESTATUS[0]}
    set -e
    printf '%s\n' "$out"
    printf -v "$var_name" '%s' "$out"
    if [ "$rc" -ne 0 ]; then
        exit "$rc"
    fi
}

run_capture_rc() {
    local var_name="$1" rc_var="$2"
    shift 2
    local out="" rc=0
    set +e
    out="$("$@" 2>&1 | tr -d '\r')"
    rc=${PIPESTATUS[0]}
    set -e
    printf '%s\n' "$out"
    printf -v "$var_name" '%s' "$out"
    printf -v "$rc_var" '%d' "$rc"
}

T_HW_START=$SECONDS
T_QEMU_START=$SECONDS
echo "=== [Stage 1-HW + Config 1/4 SoftFloat] Executing native hardware corpus & QEMU SoftFloat baseline in parallel ==="
rm -f "$WORK_DIR/hw.log" "$WORK_DIR/soft.log"
("$HOST_BIN" --run-hw "$WORK_DIR/cases.bin" "$WORK_DIR/hw.bin" 2>&1 | tr -d '\r' > "$WORK_DIR/hw.log") &
PID_HW=$!
(run_qemu_guest "$WORK_DIR/soft.bin" "$WORK_DIR/soft.stats" Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1 >"$WORK_DIR/soft.log" 2>&1) &
PID_SOFT=$!

RC_HW=0
wait "$PID_HW" || RC_HW=$?
HW_LINE="$(cat "$WORK_DIR/hw.log")"
printf '%s\n' "$HW_LINE"
if [ "$RC_HW" -ne 0 ]; then
    wait "$PID_SOFT" 2>/dev/null || true
    exit "$RC_HW"
fi
T_HW_SEC=$((SECONDS - T_HW_START))

RC_SOFT=0
wait "$PID_SOFT" || RC_SOFT=$?
if [ "$RC_SOFT" -ne 0 ]; then
    cat "$WORK_DIR/soft.log" >&2
    exit "$RC_SOFT"
fi
echo "  SoftFloat stats: $(tr -d '\r' < "$WORK_DIR/soft.stats")"
SF_HXF="$(parse_stat "$WORK_DIR/soft.stats" hx87_fast)"
SF_SSF="$(parse_stat "$WORK_DIR/soft.stats" sse_fast)"
if [ "$SF_HXF" -ne 0 ] || [ "$SF_SSF" -ne 0 ]; then
    echo "run_fpu_verify: FAIL — SoftFloat config hit fast path (hx87_fast=$SF_HXF sse_fast=$SF_SSF)" >&2
    exit 1
fi

echo "=== [Stage 0] Independent Executor & Capture Self-Validation (HW + QEMU SoftFloat) ==="
run_capture SV_LINE "$HOST_BIN" --self-validate "$WORK_DIR/cases.bin" "$WORK_DIR/hw.bin" "$WORK_DIR/soft.bin"

echo "=== [Stage 1] Native Hardware vs QEMU SoftFloat (Complete IA-32 Architectural State) ==="
S1_ARGS=(--compare-stage1 "$WORK_DIR/cases.bin" "$WORK_DIR/hw.bin" "$WORK_DIR/soft.bin")
[ "$STRICT_HW" -eq 1 ] && S1_ARGS+=(--strict)
run_capture S1_OUT "$HOST_BIN" "${S1_ARGS[@]}"

echo "=== [Configs 2..4 + Replay] Running isolated fast-path configs & deterministic replay in parallel ==="
rm -f "$WORK_DIR/x87fast.log" "$WORK_DIR/ssefast.log" "$WORK_DIR/combfast.log" "$WORK_DIR/replay.log"
(run_qemu_guest "$WORK_DIR/x87fast.bin" "$WORK_DIR/x87fast.stats" Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=1 >"$WORK_DIR/x87fast.log" 2>&1) &
PID_X87=$!
(run_qemu_guest "$WORK_DIR/ssefast.bin" "$WORK_DIR/ssefast.stats" Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=0 >"$WORK_DIR/ssefast.log" 2>&1) &
PID_SSE=$!
(run_qemu_guest "$WORK_DIR/combfast.bin" "$WORK_DIR/combfast.stats" Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=0 >"$WORK_DIR/combfast.log" 2>&1) &
PID_COMB=$!
(run_qemu_guest "$WORK_DIR/combfast_replay.bin" "$WORK_DIR/combfast_replay.stats" Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=0 >"$WORK_DIR/replay.log" 2>&1) &
PID_REP=$!

RC_X87=0; wait "$PID_X87" || RC_X87=$?
RC_SSE=0; wait "$PID_SSE" || RC_SSE=$?
RC_COMB=0; wait "$PID_COMB" || RC_COMB=$?
RC_REP=0; wait "$PID_REP" || RC_REP=$?

if [ "$RC_X87" -ne 0 ] || [ "$RC_SSE" -ne 0 ] || [ "$RC_COMB" -ne 0 ] || [ "$RC_REP" -ne 0 ]; then
    echo "run_fpu_verify: FAIL — parallel QEMU Stage 2 run failed (x87=$RC_X87 sse=$RC_SSE comb=$RC_COMB replay=$RC_REP)" >&2
    for lf in "$WORK_DIR/x87fast.log" "$WORK_DIR/ssefast.log" "$WORK_DIR/combfast.log" "$WORK_DIR/replay.log"; do
        [ -s "$lf" ] && { echo "--- $lf ---" >&2; cat "$lf" >&2; }
    done
    exit 1
fi

S2_FAIL=0
echo "=== [Config 2/4] QEMU Isolated Host-x87 Fast Path (Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=1) ==="
echo "  x87-fast stats: $(tr -d '\r' < "$WORK_DIR/x87fast.stats")"
X87_HXF="$(parse_stat "$WORK_DIR/x87fast.stats" hx87_fast)"
X87_SSF="$(parse_stat "$WORK_DIR/x87fast.stats" sse_fast)"
if [ "$X87_HXF" -le 0 ] || [ "$X87_SSF" -ne 0 ]; then
    echo "run_fpu_verify: FAIL — x87-fast-only isolation check failed (hx87_fast=$X87_HXF sse_fast=$X87_SSF)" >&2
    exit 1
fi
run_capture_rc S2_X87 RC_S2_X87 "$HOST_BIN" --compare-stage2 "$WORK_DIR/cases.bin" "$WORK_DIR/soft.bin" "$WORK_DIR/x87fast.bin" --label x87-fast-vs-soft
[ "$RC_S2_X87" -ne 0 ] && S2_FAIL=1

echo "=== [Config 3/4] QEMU Isolated Host-SSE2 Fast Path (Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=0) ==="
echo "  SSE2-fast stats: $(tr -d '\r' < "$WORK_DIR/ssefast.stats")"
SSE_HXF="$(parse_stat "$WORK_DIR/ssefast.stats" hx87_fast)"
SSE_SSF="$(parse_stat "$WORK_DIR/ssefast.stats" sse_fast)"
if [ "$SSE_HXF" -ne 0 ] || [ "$SSE_SSF" -le 0 ]; then
    echo "run_fpu_verify: FAIL — SSE2-fast-only isolation check failed (hx87_fast=$SSE_HXF sse_fast=$SSE_SSF)" >&2
    exit 1
fi
run_capture_rc S2_SSE RC_S2_SSE "$HOST_BIN" --compare-stage2 "$WORK_DIR/cases.bin" "$WORK_DIR/soft.bin" "$WORK_DIR/ssefast.bin" --label sse2-fast-vs-soft
[ "$RC_S2_SSE" -ne 0 ] && S2_FAIL=1

echo "=== [Config 4/4] QEMU Combined Fast Paths (Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=0) ==="
echo "  Combined stats: $(tr -d '\r' < "$WORK_DIR/combfast.stats")"
CB_HXF="$(parse_stat "$WORK_DIR/combfast.stats" hx87_fast)"
CB_SSF="$(parse_stat "$WORK_DIR/combfast.stats" sse_fast)"
if [ "$CB_HXF" -le 0 ] || [ "$CB_SSF" -le 0 ]; then
    echo "run_fpu_verify: FAIL — Combined fast-path check failed (hx87_fast=$CB_HXF sse_fast=$CB_SSF)" >&2
    exit 1
fi
run_capture_rc S2_COMB RC_S2_COMB "$HOST_BIN" --compare-stage2 "$WORK_DIR/cases.bin" "$WORK_DIR/soft.bin" "$WORK_DIR/combfast.bin" --label combined-vs-soft --check-meta
[ "$RC_S2_COMB" -ne 0 ] && S2_FAIL=1

echo "=== [Replay] Deterministic Double-Run Replay Check (Combined Fast Paths) ==="
run_capture_rc S2_REPLAY RC_S2_REPLAY "$HOST_BIN" --compare-stage2 "$WORK_DIR/cases.bin" "$WORK_DIR/combfast.bin" "$WORK_DIR/combfast_replay.bin" --label deterministic-replay
[ "$RC_S2_REPLAY" -ne 0 ] && S2_FAIL=1

if [ "$S2_FAIL" -ne 0 ]; then
    FIRST_CID="$(printf '%s\n%s\n%s\n%s\n' "$S2_X87" "$S2_COMB" "$S2_SSE" "$S2_REPLAY" | sed -n 's/^STAGE2_MISMATCH\[.*\] case=\([0-9][0-9]*\).*/\1/p' | head -n 1)"
    if [ -n "$FIRST_CID" ]; then
        echo "=== [Stage 2 Failure Triage] Isolating first failing case=$FIRST_CID ==="
        nasm -fbin -l "$WORK_DIR/fpu_guest.lst" "$HERE/fpu_guest.asm" -o "$WORK_DIR/fpu_guest_lst.bin" || true
        grep -A1 -E '\.(smm_[0-3]|op_sse_minmax_cmp|mmx_8|op_x87_fdiv|op_x87_unary|capture):' "$WORK_DIR/fpu_guest.lst" | head -n 40 || true
        "$HOST_BIN" --replay-case "$WORK_DIR/cases.bin" --case-id "$FIRST_CID" --out "$WORK_DIR/triage_single.bin" || true
        "$HOST_BIN" --replay-case "$WORK_DIR/cases.bin" --prefix-end "$FIRST_CID" --out "$WORK_DIR/triage_prefix.bin" || true
        run_qemu_custom() {
            local initrd="$1" out="$2" stats="$3"
            shift 3
            rm -f "$out" "$stats"
            set +e
            env "$@" Y2KBOX_FP_PATH_STATS=1 Y2KBOX_FP_PATH_STATS_FILE="$stats"                 timeout 120 "$QEMU_BIN" -L "$PCBIOS_DIR" -accel tcg -cpu xp-p4 -m 256                 -display none -monitor none -serial none -no-reboot                 -device isa-debug-exit,iobase=0xf4,iosize=0x04                 -kernel "$WORK_DIR/fpu_guest.bin" -initrd "$initrd"                 -chardev "file,id=d,path=$out" -device isa-debugcon,iobase=0x402,chardev=d >/dev/null 2>&1
            set -e
        }
        run_qemu_custom "$WORK_DIR/triage_single.bin" "$WORK_DIR/ts_soft.bin" "$WORK_DIR/ts_soft.st" Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1
        rm -f "$WORK_DIR/ts_x87.bin" "$WORK_DIR/ts_x87.st" "$WORK_DIR/ts_trace.err"
        set +e
        env Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=1 Y2KBOX_HX87_TRACE=1 Y2KBOX_FP_PATH_STATS=1 Y2KBOX_FP_PATH_STATS_FILE="$WORK_DIR/ts_x87.st" \
            timeout 120 "$QEMU_BIN" -L "$PCBIOS_DIR" -accel tcg -cpu xp-p4 -m 256 \
            -display none -monitor none -serial none -no-reboot \
            -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
            -kernel "$WORK_DIR/fpu_guest.bin" -initrd "$WORK_DIR/triage_single.bin" \
            -chardev "file,id=d,path=$WORK_DIR/ts_x87.bin" -device isa-debugcon,iobase=0x402,chardev=d >/dev/null 2>"$WORK_DIR/ts_trace.err"
        set -e
        echo "--- HX87_TRACE for triage_single (case=$FIRST_CID) ---"
        cat "$WORK_DIR/ts_trace.err" | tail -n 80 || true
        "$HOST_BIN" --compare-stage2 "$WORK_DIR/triage_single.bin" "$WORK_DIR/ts_soft.bin" "$WORK_DIR/ts_x87.bin" --label triage-single-x87 || true
        echo "--- minimize-case (stage2-x87) ---"
        "$HOST_BIN" --minimize-case "$WORK_DIR/cases.bin" --case-id "$FIRST_CID" --qemu "$QEMU_BIN" --guest "$WORK_DIR/fpu_guest.bin" --mode stage2-x87 --out "$WORK_DIR/triage_min.bin" || true
        if [ -f "$WORK_DIR/triage_min.bin" ]; then
            echo "--- CE_TRACE + HX87_TRACE for triage_min.bin ---"
            set +e
            env Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=1 Y2KBOX_HX87_TRACE=1 \
                timeout 60 "$QEMU_BIN" -L "$PCBIOS_DIR" -accel tcg -cpu xp-p4 -m 256 \
                -display none -monitor none -serial none -no-reboot \
                -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
                -kernel "$WORK_DIR/fpu_guest.bin" -initrd "$WORK_DIR/triage_min.bin" \
                -chardev "file,id=d,path=$WORK_DIR/tmin_x87.bin" -device isa-debugcon,iobase=0x402,chardev=d >/dev/null 2>"$WORK_DIR/tmin_trace.err"
            set -e
            grep -E '^(CE_TRACE|HX87_TRACE)' "$WORK_DIR/tmin_trace.err" | tail -n 80 || true
        fi
        run_qemu_custom "$WORK_DIR/triage_prefix.bin" "$WORK_DIR/tp_soft.bin" "$WORK_DIR/tp_soft.st" Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1
        run_qemu_custom "$WORK_DIR/triage_prefix.bin" "$WORK_DIR/tp_x87.bin"  "$WORK_DIR/tp_x87.st"  Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=1
        run_qemu_custom "$WORK_DIR/triage_prefix.bin" "$WORK_DIR/tp_x87_2.bin" "$WORK_DIR/tp_x87_2.st" Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=1
        "$HOST_BIN" --compare-stage2 "$WORK_DIR/triage_prefix.bin" "$WORK_DIR/tp_soft.bin" "$WORK_DIR/tp_x87.bin" --label triage-prefix-x87-run1 || true
        "$HOST_BIN" --compare-stage2 "$WORK_DIR/triage_prefix.bin" "$WORK_DIR/tp_soft.bin" "$WORK_DIR/tp_x87_2.bin" --label triage-prefix-x87-run2 || true
        "$HOST_BIN" --compare-stage2 "$WORK_DIR/triage_prefix.bin" "$WORK_DIR/tp_x87.bin" "$WORK_DIR/tp_x87_2.bin" --label triage-prefix-x87-r1-vs-r2 || true
        if command -v objdump >/dev/null 2>&1; then
            echo "--- objdump x86_hx87_sync_sw / hx87_prepare_cold / helper_fsqrt ---"
            objdump -d --disassemble=helper_maxps_xmm --disassemble=helper_minps_xmm "$QEMU_BIN" 2>/dev/null | head -n 120 || true
        fi
    fi
    exit 1
fi

T_QEMU_SEC=$((SECONDS - T_QEMU_START))
T_TOTAL=$((SECONDS - T_START))
echo "=== [Done] Unified x87/MMX/SSE/SSE2 Verification PASSED (hw=${T_HW_SEC}s qemu_4cfg+replay=${T_QEMU_SEC}s total=${T_TOTAL}s) ==="

if [ -n "$SUMMARY_MD" ]; then
    {
        echo "## Unified Cross-Unit x87/MMX/SSE/SSE2 Verification (\`$TIER\`)"
        echo ""
        echo "- **CPU Provenance:** \`$CPU_LINE\`"
        echo "- **Corpus:** \`$GEN_LINE\`"
        echo "- **Native Runner:** \`$HW_LINE\` (\`${T_HW_SEC}s\`)"
        echo "- **Stage 0 Self-Validation:** \`$SV_LINE\`"
        echo "- **Stage 1 (HW vs SoftFloat):** \`$(echo "$S1_OUT" | grep '^STAGE1_SUMMARY')\`"
        if echo "$S1_OUT" | grep -q '^STAGE1_MMX_STRICT'; then
            echo "- **MMX Architectural Regressions (Strict HW):** \`$(echo "$S1_OUT" | grep '^STAGE1_MMX_STRICT')\`"
        fi
        if echo "$S1_OUT" | grep -q '^STAGE1_KNOWN_GAPS'; then
            echo "- **Stage 1 Known Upstream QEMU Gaps:** \`$(echo "$S1_OUT" | grep '^STAGE1_KNOWN_GAPS')\`"
        fi
        echo ""
        echo "| QEMU Configuration | \`hx87_fast\` | \`sse_fast\` | Bit-Exact Result |"
        echo "|---|---:|---:|---|"
        echo "| SoftFloat \`(1, 1)\` | $SF_HXF | $SF_SSF | Baseline |"
        echo "| x87-Fast-Only \`(0, 1)\` | $X87_HXF | $X87_SSF | \`$S2_X87\` |"
        echo "| SSE2-Fast-Only \`(1, 0)\` | $SSE_HXF | $SSE_SSF | \`$S2_SSE\` |"
        echo "| Combined-Fast \`(0, 0)\` | $CB_HXF | $CB_SSF | \`$S2_COMB\` |"
        echo "| Double-Run Replay \`(0, 0)\` | $CB_HXF | $CB_SSF | \`$S2_REPLAY\` |"
        echo ""
        echo "- **Measured Wall-Clock Runtime:** total \`${T_TOTAL}s\` (native HW: \`${T_HW_SEC}s\`, 4-config QEMU + replay: \`${T_QEMU_SEC}s\`)"
        echo ""
    } >> "$SUMMARY_MD"
fi
