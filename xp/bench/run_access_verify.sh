#!/usr/bin/env bash
# Regression verification for target/i386/tcg/access.c:access_ptr().
#
# Compiles the REAL target/i386/tcg/access.c against minimal stub headers and
# executes xp/bench/test_access_ptr.c under both strict -O2 and ASan+UBSan.
# Uses mmap() + PROT_NONE guard pages around non-contiguous host mappings so
# the cross-page unsigned-underflow bug (fixed in PR #71) immediately faults
# or fails the fallback assertion instead of silently passing on flat RAM.
#
# Usage:
#   bash xp/bench/run_access_verify.sh [--cc gcc] [--access-c path/to/access.c]

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"
CC_BIN="${CC:-gcc}"
ACCESS_C="${ROOT_DIR}/target/i386/tcg/access.c"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --cc)
            CC_BIN="${2:?missing cc argument}"
            shift 2
            ;;
        --access-c)
            ACCESS_C="${2:?missing access.c path}"
            shift 2
            ;;
        *)
            echo "Unknown argument: $1" >&2
            exit 2
            ;;
    esac
done

WORK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/y2kbox-access-verify.XXXXXX")"
trap 'rm -rf "${WORK_DIR}"' EXIT

STUB_DIR="${WORK_DIR}/stubs"
mkdir -p "${STUB_DIR}/qemu" "${STUB_DIR}/accel/tcg" "${STUB_DIR}/exec"

cat <<'STUB_EOF' > "${STUB_DIR}/qemu/osdep.h"
#ifndef Y2KBOX_TEST_OSDEP_H
#define Y2KBOX_TEST_OSDEP_H
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define likely(x)   __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define g_assert_not_reached() abort()
#define qatomic_inc(ptr) __atomic_add_fetch((ptr), 1, __ATOMIC_SEQ_CST)
#define qatomic_read(ptr) __atomic_load_n((ptr), __ATOMIC_SEQ_CST)

typedef uint32_t target_ulong;
typedef uint64_t vaddr;
typedef enum MMUAccessType {
    MMU_DATA_LOAD  = 0,
    MMU_DATA_STORE = 1,
} MMUAccessType;

static inline uint8_t ldub_p(const void *p)
{
    uint8_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}
static inline uint16_t lduw_le_p(const void *p)
{
    uint16_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}
static inline uint32_t ldl_le_p(const void *p)
{
    uint32_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}
static inline uint64_t ldq_le_p(const void *p)
{
    uint64_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}
static inline void stb_p(void *p, uint8_t v)
{
    memcpy(p, &v, sizeof(v));
}
static inline void stw_le_p(void *p, uint16_t v)
{
    memcpy(p, &v, sizeof(v));
}
static inline void stl_le_p(void *p, uint32_t v)
{
    memcpy(p, &v, sizeof(v));
}
static inline void stq_le_p(void *p, uint64_t v)
{
    memcpy(p, &v, sizeof(v));
}
#endif
STUB_EOF

cat <<'STUB_EOF' > "${STUB_DIR}/cpu.h"
#ifndef Y2KBOX_TEST_CPU_H
#define Y2KBOX_TEST_CPU_H
#include "qemu/osdep.h"
typedef struct CPUX86State {
    int dummy;
} CPUX86State;
static inline void *env_cpu(CPUX86State *env) { return env; }
int cpu_mmu_index(void *cpu, bool ifetch);
#endif
STUB_EOF

cat <<'STUB_EOF' > "${STUB_DIR}/accel/tcg/probe.h"
#ifndef Y2KBOX_TEST_PROBE_H
#define Y2KBOX_TEST_PROBE_H
#include "cpu.h"
void *probe_access(CPUX86State *env, vaddr addr, int size,
                   MMUAccessType access_type, int mmu_idx, uintptr_t retaddr);
#endif
STUB_EOF

cat <<'STUB_EOF' > "${STUB_DIR}/accel/tcg/cpu-ldst.h"
#ifndef Y2KBOX_TEST_CPU_LDST_H
#define Y2KBOX_TEST_CPU_LDST_H
#include "cpu.h"
uint8_t  cpu_ldub_mmuidx_ra(CPUX86State *env, vaddr addr, int mmu_idx, uintptr_t ra);
uint16_t cpu_lduw_le_mmuidx_ra(CPUX86State *env, vaddr addr, int mmu_idx, uintptr_t ra);
uint32_t cpu_ldl_le_mmuidx_ra(CPUX86State *env, vaddr addr, int mmu_idx, uintptr_t ra);
uint64_t cpu_ldq_le_mmuidx_ra(CPUX86State *env, vaddr addr, int mmu_idx, uintptr_t ra);
void cpu_stb_mmuidx_ra(CPUX86State *env, vaddr addr, uint8_t val, int mmu_idx, uintptr_t ra);
void cpu_stw_le_mmuidx_ra(CPUX86State *env, vaddr addr, uint16_t val, int mmu_idx, uintptr_t ra);
void cpu_stl_le_mmuidx_ra(CPUX86State *env, vaddr addr, uint32_t val, int mmu_idx, uintptr_t ra);
void cpu_stq_le_mmuidx_ra(CPUX86State *env, vaddr addr, uint64_t val, int mmu_idx, uintptr_t ra);
#endif
STUB_EOF

cat <<'STUB_EOF' > "${STUB_DIR}/exec/target_page.h"
#ifndef Y2KBOX_TEST_TARGET_PAGE_H
#define Y2KBOX_TEST_TARGET_PAGE_H
#define TARGET_PAGE_SIZE 4096U
#define TARGET_PAGE_MASK (~(uint64_t)(TARGET_PAGE_SIZE - 1))
#endif
STUB_EOF

COMMON_CFLAGS=(
    -std=gnu11 -Wall -Wextra -Werror
    "-I${STUB_DIR}"
    "-I${ROOT_DIR}"
    "-I${ROOT_DIR}/target/i386/tcg"
)

echo "=== Building access_ptr verification [std -O2] ==="
"${CC_BIN}" "${COMMON_CFLAGS[@]}" -O2 \
    "${ACCESS_C}" "${ROOT_DIR}/xp/bench/test_access_ptr.c" \
    -o "${WORK_DIR}/test_access_ptr_std"
"${WORK_DIR}/test_access_ptr_std"

echo "=== Verifying opt-in access-path counters ==="
STATS_FILE="${WORK_DIR}/access-stats.txt"
Y2KBOX_X86_ACCESS_STATS=1 Y2KBOX_X86_ACCESS_STATS_FILE="${STATS_FILE}" \
    "${WORK_DIR}/test_access_ptr_std"
grep -Eq 'op=load width=8 .*cross_ram=[1-9][0-9]*' "${STATS_FILE}"
grep -Eq 'op=store width=8 .*fast_p1=[1-9][0-9]*' "${STATS_FILE}"
grep -Eq 'op=store width=8 .*fast_p2=[1-9][0-9]*' "${STATS_FILE}"
grep -Eq 'no_haddr1=[1-9][0-9]*' "${STATS_FILE}"
grep -Eq 'no_haddr2=[1-9][0-9]*' "${STATS_FILE}"
echo "access-path counters: OK"

echo "=== Building access_ptr verification [ASan+UBSan] ==="
"${CC_BIN}" "${COMMON_CFLAGS[@]}" -O1 -g -fno-omit-frame-pointer \
    -fsanitize=address,undefined \
    "${ACCESS_C}" "${ROOT_DIR}/xp/bench/test_access_ptr.c" \
    -o "${WORK_DIR}/test_access_ptr_asan"
ASAN_OPTIONS="detect_leaks=1:halt_on_error=1:abort_on_error=1" \
UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1" \
    "${WORK_DIR}/test_access_ptr_asan"

echo "=== access_ptr() cross-page verification PASSED ==="
