#!/usr/bin/env bash
# Multi-layer verification runner for Y2KBox T33b:
#   Layer A: Deterministic unit & state-machine model verification
#   Layer B: Adversarial multi-threaded concurrency stress tests with watchdogs
#   Layer C: Sanitizers (ASan+UBSan and TSan) + strict -Wall -Wextra -Werror
#   Layer D: Multi-seed repeated stress verification
#   Layer E: Cross-platform execution (Linux + Windows MSYS2 UCRT64)
#
# Usage:
#   bash xp/bench/run_concurrency_verify.sh [--mode all|fast|sanitizers|tsan|stress|windows]

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"
MODE="all"
CC_BIN="${CC:-gcc}"
TIMEOUT_SEC="${Y2KBOX_TEST_TIMEOUT_SEC:-60}"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --mode)
            MODE="${2:?missing mode argument}"
            shift 2
            ;;
        --cc)
            CC_BIN="${2:?missing cc argument}"
            shift 2
            ;;
        --timeout)
            TIMEOUT_SEC="${2:?missing timeout argument}"
            shift 2
            ;;
        *)
            echo "Unknown argument: $1" >&2
            exit 2
            ;;
    esac
done

EXE_EXT=""
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) EXE_EXT=".exe" ;;
esac

BUILD_DIR="$(mktemp -d "${TMPDIR:-/tmp}/y2kbox-t33b-verify.XXXXXX")"
trap 'rm -rf "${BUILD_DIR}"' EXIT

TESTS=(
    "test_vmsvga_fifo_sync"
    "test_vmsvga_bql_concurrency"
    "test_sdl2_lifecycle_concurrency"
    "test_vmsvga_buffer_ring"
    "test_vmsvga_screen_present"
    "test_vmsvga_vgpu9_legacy"
)

COMMON_CFLAGS=(-std=c11 -O2 -Wall -Wextra -Werror -pthread "-I${ROOT_DIR}")

run_with_timeout() {
    local secs="$1"
    shift
    if command -v timeout >/dev/null 2>&1; then
        timeout --foreground "${secs}" "$@"
    else
        "$@"
    fi
}

build_suite() {
    local tag="$1"
    shift
    local extra_flags=("$@")
    echo "=== Building [${tag}] with ${CC_BIN} ${extra_flags[*]:-} ==="
    for t in "${TESTS[@]}"; do
        "${CC_BIN}" "${COMMON_CFLAGS[@]}" "${extra_flags[@]}" \
            "${ROOT_DIR}/xp/bench/${t}.c" \
            -o "${BUILD_DIR}/${t}_${tag}${EXE_EXT}" -lm
    done
}

run_layer_ab() {
    local tag="$1"
    local seed="$2"
    shift 2
    echo "=== Running [${tag}] (seed=${seed}) ==="
    for t in "${TESTS[@]}"; do
        run_with_timeout "${TIMEOUT_SEC}" "${BUILD_DIR}/${t}_${tag}${EXE_EXT}" --seed "${seed}" "$@"
    done
}

case "${MODE}" in
    fast)
        build_suite "std"
        run_layer_ab "std" "0x1001"
        ;;
    sanitizers)
        build_suite "asan_ubsan" -g -fno-omit-frame-pointer -fsanitize=address,undefined
        ASAN_OPTIONS="detect_leaks=1:halt_on_error=1:abort_on_error=1" \
        UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1" \
            run_layer_ab "asan_ubsan" "0x2002"
        ;;
    tsan)
        build_suite "tsan" -g -fno-omit-frame-pointer -fsanitize=thread
        TSAN_OPTIONS="halt_on_error=1:second_deadlock_stack=1" \
            run_layer_ab "tsan" "0x3003"
        ;;
    stress)
        build_suite "std"
        for seed in 0x11110001 0x22220002 0x33330003 0x44440004 0x55550005; do
            run_layer_ab "std" "${seed}"
        done
        ;;
    windows)
        build_suite "win"
        for seed in 0x77770001 0x77770002 0x77770003; do
            run_layer_ab "win" "${seed}"
        done
        ;;
    all)
        # Layer A + B: Standard strict -O2 -Wall -Wextra -Werror build
        build_suite "std"
        run_layer_ab "std" "0x1001"

        # Layer C1: AddressSanitizer + UndefinedBehaviorSanitizer
        build_suite "asan_ubsan" -g -fno-omit-frame-pointer -fsanitize=address,undefined
        ASAN_OPTIONS="detect_leaks=1:halt_on_error=1:abort_on_error=1" \
        UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1" \
            run_layer_ab "asan_ubsan" "0x2002"

        # Layer C2: ThreadSanitizer (data race & lock-order inversion detection)
        build_suite "tsan" -g -fno-omit-frame-pointer -fsanitize=thread
        TSAN_OPTIONS="halt_on_error=1:second_deadlock_stack=1" \
            run_layer_ab "tsan" "0x3003"

        # Layer D: Multi-seed repeated adversarial stress
        for seed in 0xA11CE001 0xB22DF002 0xC33EA003 0xD44FB004 0xE550C005; do
            run_layer_ab "std" "${seed}"
        done
        ;;
    *)
        echo "Unsupported --mode: ${MODE}" >&2
        exit 2
        ;;
esac

echo "=== ALL T33b CONCURRENCY VERIFICATION LAYERS (${MODE}) PASSED ==="
