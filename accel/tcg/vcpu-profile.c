/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Opt-in 1 kHz host-side statistical profiler for the TCG vCPU thread.
 *
 * Active only while Y2KBox diagnostic capture (Ctrl+Alt+L) is enabled.
 * Zero runtime overhead when capture is inactive.
 *
 * On Windows x86-64 hosts, a dedicated sampler thread periodically captures
 * the vCPU thread's host RIP with SuspendThread/GetThreadContext/ResumeThread
 * (performing zero locks, allocations, or syscalls while suspended), classifies
 * JIT vs QEMU C vs OS DLL execution, tags each sample with the capture second
 * and VMVGA presented-frame count, and resolves host symbols on capture stop
 * via the executable's PE/COFF symbol table + dynamic dbghelp.dll fallback.
 */

#include "qemu/osdep.h"
#include "qemu/perf-stats.h"
#include "qemu/x86-fp-path-stats.h"
#include "qemu/y2kbox-diag-log.h"
#include "vcpu-profile.h"

void vcpu_profile_symbol_anchor(void)
{
    /* Non-static anchor used to self-verify PE/COFF symbol VA mapping. */
    asm volatile("" : : : "memory");
}

#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))

#include <windows.h>
#include "hw/core/cpu.h"
#include "system/tcg.h"
#include "tcg/tcg.h"
#include "exec/translation-block.h"
#include "system/ramblock.h"
#include "qemu/atomic.h"
#include "qemu/rcu.h"
#include "qemu/thread.h"

#define VCPU_PROF_MAX_SAMPLES 131072U
#define VCPU_PROF_MAX_SECS    600U
#define VCPU_PROF_SYM_NAME_LEN 96U
#define VCPU_PROF_MOD_NAME_LEN 48U
#define VCPU_PROF_MAX_FUNC_SPAN (64ULL * 1024ULL)
#define VCPU_PROF_DBGHELP_MAX_EXACT_DISP UINT64_C(0x200)
#define VCPU_PROF_DBGHELP_DISP_BUCKET UINT64_C(0x100)
#define VCPU_PROF_MAX_EXEC_SECS 16U
#define VCPU_PROF_TCG_STAT_COUNT 8U
#define VCPU_PROF_TCG_EXIT_STAT_COUNT 8U
#define VCPU_PROF_FP_STAT_COUNT 7U
#define VCPU_PROF_FP_INTERVAL_US 500000LL
#define VCPU_PROF_STACK_SCAN_WORDS 64U
#define VCPU_PROF_PROLOGUE_SCAN_WORDS 16U
#define VCPU_PROF_OS_CALLER_KEY_LEN 256U
#define VCPU_PROF_JIT_CODE_BYTES 32U
#define VCPU_PROF_JIT_BYTES_MAX_ENTRIES 20U
#define VCPU_PROF_EXC_SLOTS 257U
#define VCPU_PROF_MAX_SLICES 256U
#define VCPU_PROF_SLICE_STEP_100US 500U
#define VCPU_PROF_HITCH_MIN_100US 800U

static const QemuPerfStat vcpu_prof_tcg_stats[VCPU_PROF_TCG_STAT_COUNT] = {
    QEMU_PERF_TCG_TB_GEN_CODE,
    QEMU_PERF_TCG_TB_EXEC_LOOPS,
    QEMU_PERF_TCG_CPU_EXCEPTION,
    QEMU_PERF_TCG_CPU_INTERRUPT,
    QEMU_PERF_TCG_TLB_FILL,
    QEMU_PERF_TCG_MMIO_BQL_WAIT,
    QEMU_PERF_TCG_PIO_IN,
    QEMU_PERF_TCG_PIO_OUT,
};

static const QemuPerfStat
vcpu_prof_tcg_exit_stats[VCPU_PROF_TCG_EXIT_STAT_COUNT] = {
    QEMU_PERF_TCG_TB_EXIT_CROSS_PAGE,
    QEMU_PERF_TCG_TB_EXIT_REQUESTED,
    QEMU_PERF_TCG_TB_EXIT_UNLINKED,
    QEMU_PERF_TCG_LONGJMP,
    QEMU_PERF_TCG_TB_INV_FAST_REJECT,
    QEMU_PERF_TCG_TB_INV_FAST_LOCK,
    QEMU_PERF_TCG_TB_INV_FAST_HIT,
    QEMU_PERF_TCG_SMC_SELF_MOD,
};

typedef struct VcpuProfExecRange {
    uint64_t start;
    uint64_t end;
} VcpuProfExecRange;

typedef struct VcpuProfSample {
    uint64_t rip;
    uint64_t caller_rip;
    uint64_t tb_phys_pc;
    const char *tramp_name;
    uint32_t ts_100us;
    uint32_t guest_pc;
    uint32_t tb_pc;
    uint32_t tb_cflags;
    uint32_t frame;
    uint32_t async_frame;
    uint16_t sec;
    uint16_t tb_size;
    uint16_t tb_icount;
    uint8_t in_jit;
    uint8_t in_tramp;
    uint8_t caller_in_jit;
    uint8_t cpl;
    uint8_t halted;
    uint8_t tb_valid;
    uint8_t tb_cross_page;
} VcpuProfSample;

typedef struct VcpuProfExcSec {
    uint32_t delta[VCPU_PROF_EXC_SLOTS];
} VcpuProfExcSec;

typedef struct VcpuProfSlice {
    uint32_t ts_100us;
    uint64_t tcg[VCPU_PROF_TCG_STAT_COUNT];
    uint64_t tcg_exec_work;
    uint64_t tcg_exit[VCPU_PROF_TCG_EXIT_STAT_COUNT];
    uint32_t exc[VCPU_PROF_EXC_SLOTS];
} VcpuProfSlice;

typedef struct VcpuProfState {
    QemuThread sampler_thread;
    HANDLE vcpu_handle;
    CPUState *cpu;
    const NT_TIB *vcpu_tib;
    uint64_t exe_base;
    uint64_t exe_end;
    VcpuProfExecRange exe_ranges[VCPU_PROF_MAX_EXEC_SECS];
    size_t exe_range_count;
    VcpuProfSample *samples;
    uint32_t sample_count;
    int64_t start_us;
    int64_t stop_us;
    int running;
    bool active;
    uint64_t tcg_sec_delta[VCPU_PROF_MAX_SECS][VCPU_PROF_TCG_STAT_COUNT];
    uint64_t tcg_sec_exec_work[VCPU_PROF_MAX_SECS];
    uint64_t tcg_last_count[VCPU_PROF_TCG_STAT_COUNT];
    uint64_t tcg_last_exec_work;
    uint64_t tcg_exit_sec_delta[VCPU_PROF_MAX_SECS][VCPU_PROF_TCG_EXIT_STAT_COUNT];
    uint64_t tcg_exit_last_work[VCPU_PROF_TCG_EXIT_STAT_COUNT];
    VcpuProfExcSec *exc_sec;
    uint32_t exc_last_count[VCPU_PROF_EXC_SLOTS];
    VcpuProfSlice *slices;
    uint32_t slice_count;
    uint32_t next_slice_100us;
    uint32_t tcg_last_sec;
    bool tcg_snapshot_started;
    uint64_t fp_last_count[VCPU_PROF_FP_STAT_COUNT];
    uint32_t fp_last_interval;
    bool fp_stats_enabled;
    bool fp_hx87_enabled;
    bool fp_hx87_jit_enabled;
    bool fp_sse_fast_enabled;
    bool fp_hsse_jit_enabled;
    bool fp_snapshot_started;
    uint64_t suspend_total_ticks;
    bool sample_cap_hit;
    bool timeline_cap_hit;
} VcpuProfState;

typedef struct VcpuThreadBasicInfo {
    LONG exit_status;
    PVOID teb_base_address;
    struct {
        PVOID unique_process;
        PVOID unique_thread;
    } client_id;
    ULONG_PTR affinity_mask;
    LONG priority;
    LONG base_priority;
} VcpuThreadBasicInfo;

typedef LONG (WINAPI *NtQueryInformationThreadFn)(
    HANDLE thread_handle, ULONG info_class, PVOID info,
    ULONG info_length, PULONG return_length);

static void vcpu_profile_init_exe_ranges(VcpuProfState *st)
{
    HMODULE h_exe = GetModuleHandleA(NULL);
    const uint8_t *base;
    const IMAGE_DOS_HEADER *dos;
    const IMAGE_NT_HEADERS64 *nt;
    const IMAGE_SECTION_HEADER *sec;
    uint16_t i;

    if (!h_exe) {
        return;
    }
    base = (const uint8_t *)h_exe;
    dos = (const IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0) {
        return;
    }
    nt = (const IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return;
    }

    st->exe_base = (uint64_t)(uintptr_t)base;
    st->exe_end = st->exe_base + (uint64_t)nt->OptionalHeader.SizeOfImage;
    sec = (const IMAGE_SECTION_HEADER *)(
        (const uint8_t *)&nt->OptionalHeader +
        nt->FileHeader.SizeOfOptionalHeader);
    for (i = 0; i < nt->FileHeader.NumberOfSections &&
                st->exe_range_count < VCPU_PROF_MAX_EXEC_SECS; i++) {
        if (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) {
            uint32_t span = sec[i].Misc.VirtualSize
                                ? sec[i].Misc.VirtualSize
                                : sec[i].SizeOfRawData;
            if (span != 0) {
                st->exe_ranges[st->exe_range_count].start =
                    st->exe_base + (uint64_t)sec[i].VirtualAddress;
                st->exe_ranges[st->exe_range_count].end =
                    st->exe_ranges[st->exe_range_count].start + (uint64_t)span;
                st->exe_range_count++;
            }
        }
    }
}

static bool vcpu_profile_addr_in_exe_exec(const VcpuProfState *st,
                                          uint64_t addr)
{
    size_t i;

    for (i = 0; i < st->exe_range_count; i++) {
        if (addr >= st->exe_ranges[i].start && addr < st->exe_ranges[i].end) {
            return true;
        }
    }
    return false;
}

static const NT_TIB *vcpu_profile_query_tib(HANDLE h_thread)
{
    HMODULE h_ntdll = GetModuleHandleA("ntdll.dll");
    NtQueryInformationThreadFn query_fn;
    VcpuThreadBasicInfo tbi;
    ULONG ret_len = 0;
    const NT_TIB *tib;

    QEMU_BUILD_BUG_ON(sizeof(VcpuThreadBasicInfo) != 48);
    if (!h_ntdll) {
        return NULL;
    }
    query_fn = (NtQueryInformationThreadFn)(void *)GetProcAddress(
        h_ntdll, "NtQueryInformationThread");
    if (!query_fn) {
        return NULL;
    }
    memset(&tbi, 0, sizeof(tbi));
    if (query_fn(h_thread, 0 /* ThreadBasicInformation */, &tbi,
                 sizeof(tbi), &ret_len) != 0 ||
        tbi.teb_base_address == NULL) {
        return NULL;
    }
    tib = (const NT_TIB *)tbi.teb_base_address;
    if (tib->Self != tib ||
        (uintptr_t)tib->StackLimit >= (uintptr_t)tib->StackBase) {
        return NULL;
    }
    return tib;
}

static VcpuProfState vcpu_prof;
static int vcpu_prof_exc_active;
static uint32_t vcpu_prof_exc_counts[VCPU_PROF_EXC_SLOTS];

void vcpu_profile_record_exception(int exception_index)
{
    unsigned idx;

    if (likely(!qatomic_read(&vcpu_prof_exc_active))) {
        return;
    }
    idx = (exception_index >= 0 && exception_index < 256)
              ? (unsigned)exception_index
              : (VCPU_PROF_EXC_SLOTS - 1U);
    qatomic_inc(&vcpu_prof_exc_counts[idx]);
}

static const char *vcpu_prof_x86_exc_label(unsigned vec)
{
    static const char *const x86_names[20] = {
        "#DE", "#DB", "#NMI", "#BP", "#OF", "#BR", "#UD", "#NM",
        "#DF", "#CSO", "#TS", "#NP", "#SS", "#GP", "#PF", "#r15",
        "#MF", "#AC", "#MC", "#XM",
    };
    if (vec < 20U) {
        return x86_names[vec];
    }
    return NULL;
}

static void vcpu_profile_format_exc_top(const uint32_t *counts,
                                        char *buf, size_t buf_sz,
                                        uint32_t *total_out,
                                        size_t max_entries)
{
    uint32_t total = 0;
    unsigned best_vec[8];
    uint32_t best_cnt[8];
    size_t best_n = 0;
    size_t cap = MIN(max_entries, ARRAY_SIZE(best_vec));
    size_t pos = 0;
    unsigned v;

    for (v = 0; v < VCPU_PROF_EXC_SLOTS; v++) {
        uint32_t c = counts[v];
        size_t ins;
        if (c == 0) {
            continue;
        }
        total += c;
        for (ins = 0; ins < best_n; ins++) {
            if (c > best_cnt[ins]) {
                break;
            }
        }
        if (ins < cap) {
            size_t shift = MIN(best_n, cap - 1);
            while (shift > ins) {
                best_vec[shift] = best_vec[shift - 1];
                best_cnt[shift] = best_cnt[shift - 1];
                shift--;
            }
            best_vec[ins] = v;
            best_cnt[ins] = c;
            if (best_n < cap) {
                best_n++;
            }
        }
    }
    if (total_out) {
        *total_out = total;
    }
    if (best_n == 0) {
        snprintf(buf, buf_sz, "none");
        return;
    }
    buf[0] = '\0';
    for (size_t i = 0; i < best_n && pos + 1 < buf_sz; i++) {
        int n;
        const char *lbl = (best_vec[i] < 256U)
                              ? vcpu_prof_x86_exc_label(best_vec[i])
                              : NULL;
        if (best_vec[i] >= 256U) {
            n = snprintf(buf + pos, buf_sz - pos, "%sother=%" PRIu32,
                         i ? "," : "", best_cnt[i]);
        } else if (lbl) {
            n = snprintf(buf + pos, buf_sz - pos, "%sv%u(%s)=%" PRIu32,
                         i ? "," : "", best_vec[i], lbl, best_cnt[i]);
        } else {
            n = snprintf(buf + pos, buf_sz - pos, "%sv%u(0x%02x)=%" PRIu32,
                         i ? "," : "", best_vec[i], best_vec[i], best_cnt[i]);
        }
        if (n <= 0) {
            break;
        }
        pos += ((size_t)n < buf_sz - pos) ? (size_t)n : (buf_sz - pos - 1);
    }
}

static void vcpu_profile_record_slice(VcpuProfState *st, uint32_t ts_100us,
                                      bool force)
{
    VcpuProfSlice *sl;
    size_t i;

    if (!st->slices || st->slice_count >= VCPU_PROF_MAX_SLICES) {
        return;
    }
    if (!force && st->slice_count > 0 && ts_100us < st->next_slice_100us) {
        return;
    }
    sl = &st->slices[st->slice_count++];
    sl->ts_100us = ts_100us;
    for (i = 0; i < VCPU_PROF_TCG_STAT_COUNT; i++) {
        sl->tcg[i] = qemu_perf_stats_get_count(vcpu_prof_tcg_stats[i]);
    }
    sl->tcg_exec_work =
        qemu_perf_stats_get_work_units(QEMU_PERF_TCG_TB_EXEC_LOOPS);
    for (i = 0; i < VCPU_PROF_TCG_EXIT_STAT_COUNT; i++) {
        sl->tcg_exit[i] =
            qemu_perf_stats_get_work_units(vcpu_prof_tcg_exit_stats[i]);
    }
    for (i = 0; i < VCPU_PROF_EXC_SLOTS; i++) {
        sl->exc[i] = qatomic_read(&vcpu_prof_exc_counts[i]);
    }
    st->next_slice_100us = ts_100us + VCPU_PROF_SLICE_STEP_100US;
}

static void vcpu_profile_tcg_snapshot(VcpuProfState *st, uint32_t sec,
                                      bool force)
{
    uint64_t current[VCPU_PROF_TCG_STAT_COUNT];
    uint64_t current_exit[VCPU_PROF_TCG_EXIT_STAT_COUNT];
    uint64_t exec_work;
    size_t i;

    if (sec >= VCPU_PROF_MAX_SECS) {
        sec = VCPU_PROF_MAX_SECS - 1;
    }
    if (!st->tcg_snapshot_started) {
        memset(st->tcg_last_count, 0, sizeof(st->tcg_last_count));
        memset(st->tcg_exit_last_work, 0, sizeof(st->tcg_exit_last_work));
        memset(st->exc_last_count, 0, sizeof(st->exc_last_count));
        st->tcg_last_exec_work = 0;
        st->tcg_last_sec = 0;
        st->tcg_snapshot_started = true;
    }
    if (!force && sec <= st->tcg_last_sec) {
        return;
    }

    for (i = 0; i < VCPU_PROF_TCG_STAT_COUNT; i++) {
        current[i] = qemu_perf_stats_get_count(vcpu_prof_tcg_stats[i]);
    }
    for (i = 0; i < VCPU_PROF_TCG_EXIT_STAT_COUNT; i++) {
        current_exit[i] =
            qemu_perf_stats_get_work_units(vcpu_prof_tcg_exit_stats[i]);
    }
    exec_work = qemu_perf_stats_get_work_units(QEMU_PERF_TCG_TB_EXEC_LOOPS);

    /* Attribute the accumulated delta to the interval that just ended. */
    for (i = 0; i < VCPU_PROF_TCG_STAT_COUNT; i++) {
        st->tcg_sec_delta[st->tcg_last_sec][i] =
            current[i] - st->tcg_last_count[i];
    }
    for (i = 0; i < VCPU_PROF_TCG_EXIT_STAT_COUNT; i++) {
        st->tcg_exit_sec_delta[st->tcg_last_sec][i] =
            current_exit[i] - st->tcg_exit_last_work[i];
    }
    if (st->exc_sec) {
        for (i = 0; i < VCPU_PROF_EXC_SLOTS; i++) {
            uint32_t cur_exc = qatomic_read(&vcpu_prof_exc_counts[i]);
            st->exc_sec[st->tcg_last_sec].delta[i] =
                cur_exc - st->exc_last_count[i];
            st->exc_last_count[i] = cur_exc;
        }
    }
    st->tcg_sec_exec_work[st->tcg_last_sec] =
        exec_work - st->tcg_last_exec_work;

    memcpy(st->tcg_last_count, current, sizeof(current));
    memcpy(st->tcg_exit_last_work, current_exit, sizeof(current_exit));
    st->tcg_last_exec_work = exec_work;
    st->tcg_last_sec = sec;
}

static void vcpu_profile_fp_stats_begin(VcpuProfState *st)
{
    X86FPPathStats stats;

    if (!x86_fp_path_stats_get(&stats)) {
        return;
    }

    st->fp_stats_enabled = true;
    st->fp_hx87_enabled = stats.hx87_enabled;
    st->fp_hx87_jit_enabled = stats.hx87_jit_enabled;
    st->fp_sse_fast_enabled = stats.sse_fast_enabled;
    st->fp_hsse_jit_enabled = stats.hsse_jit_enabled;
    st->fp_last_count[0] = stats.hx87_fast;
    st->fp_last_count[1] = stats.hx87_soft;
    st->fp_last_count[2] = stats.hx87_jit_fast;
    st->fp_last_count[3] = stats.sse_fast;
    st->fp_last_count[4] = stats.sse_soft;
    st->fp_last_count[5] = stats.hsse_jit_fast;
    st->fp_last_count[6] = stats.mmx_instructions;
    st->fp_snapshot_started = true;
    y2kbox_diag_log_printf_guaranteed(
            "Y2KBOX-PROF-FP-STATUS enabled=1 interval_ms=500 mmx=1"
            " hx87_enabled=%u hx87_jit_enabled=%u"
            " sse_fast_enabled=%u hsse_jit_enabled=%u\n",
            st->fp_hx87_enabled ? 1 : 0,
            st->fp_hx87_jit_enabled ? 1 : 0,
            st->fp_sse_fast_enabled ? 1 : 0,
            st->fp_hsse_jit_enabled ? 1 : 0);
}

static void vcpu_profile_fp_snapshot(VcpuProfState *st, int64_t elapsed_us,
                                     bool force)
{
    X86FPPathStats stats;
    uint64_t current[VCPU_PROF_FP_STAT_COUNT];
    uint64_t interval_us;
    uint32_t interval;

    if (!st->fp_stats_enabled || !st->fp_snapshot_started ||
        elapsed_us < 0) {
        return;
    }

    interval = (uint32_t)(elapsed_us / VCPU_PROF_FP_INTERVAL_US);
    if (!force && interval <= st->fp_last_interval) {
        return;
    }

    interval_us = (uint64_t)elapsed_us -
                  (uint64_t)st->fp_last_interval *
                  (uint64_t)VCPU_PROF_FP_INTERVAL_US;
    if (interval_us == 0 || !x86_fp_path_stats_get(&stats)) {
        return;
    }

    current[0] = stats.hx87_fast;
    current[1] = stats.hx87_soft;
    current[2] = stats.hx87_jit_fast;
    current[3] = stats.sse_fast;
    current[4] = stats.sse_soft;
    current[5] = stats.hsse_jit_fast;
    current[6] = stats.mmx_instructions;

    {
        uint64_t delta[VCPU_PROF_FP_STAT_COUNT];
        size_t n;
        uint32_t elapsed_ms = interval_us / 1000 > UINT32_MAX
                                  ? UINT32_MAX
                                  : (uint32_t)(interval_us / 1000);

        for (n = 0; n < VCPU_PROF_FP_STAT_COUNT; n++) {
            delta[n] = current[n] - st->fp_last_count[n];
        }
        y2kbox_diag_log_printf_guaranteed(
                "Y2KBOX-PROF-FP-INTERVAL interval=%u elapsed_ms=%u"
                " hx87_fast=%" PRIu64 " hx87_soft=%" PRIu64
                " hx87_jit_fast=%" PRIu64
                " sse_fast=%" PRIu64 " sse_soft=%" PRIu64
                " hsse_jit_fast=%" PRIu64
                " mmx_instructions=%" PRIu64 "\n",
                st->fp_last_interval, elapsed_ms,
                delta[0], delta[1], delta[2], delta[3],
                delta[4], delta[5], delta[6]);
    }

    memcpy(st->fp_last_count, current, sizeof(current));
    st->fp_last_interval = interval;
}

static void vcpu_profile_print_tcg_sec(const VcpuProfState *st)
{
    uint32_t sec, last = MIN(st->tcg_last_sec, VCPU_PROF_MAX_SECS - 1);

    for (sec = 0; sec <= last; sec++) {
        const uint64_t *d = st->tcg_sec_delta[sec];
        const uint64_t *e = st->tcg_exit_sec_delta[sec];
        bool has_main = (st->tcg_sec_exec_work[sec] != 0 ||
                         d[0] != 0 || d[1] != 0 || d[2] != 0 || d[3] != 0 ||
                         d[4] != 0 || d[5] != 0 || d[6] != 0 || d[7] != 0);
        bool has_exit = (e[0] != 0 || e[1] != 0 || e[2] != 0 || e[3] != 0 ||
                         e[4] != 0 || e[5] != 0 || e[6] != 0 || e[7] != 0);
        if (has_main) {
            y2kbox_diag_log_printf_guaranteed(
                    "Y2KBOX-PROF-TCG-SEC sec=%" PRIu32
                    " tb_gen=%" PRIu64 " tb_exec_loops=%" PRIu64
                    " tb_exec_work=%" PRIu64 " cpu_exception=%" PRIu64
                    " cpu_interrupt=%" PRIu64 " tlb_fill=%" PRIu64
                    " mmio_bql_wait=%" PRIu64 " pio_in=%" PRIu64
                    " pio_out=%" PRIu64 "\n",
                    sec, d[0], d[1], st->tcg_sec_exec_work[sec],
                    d[2], d[3], d[4], d[5], d[6], d[7]);
        }
        if (has_exit) {
            y2kbox_diag_log_printf_guaranteed(
                    "Y2KBOX-PROF-TCG-EXIT-SEC sec=%" PRIu32
                    " xpage=%" PRIu64 " exit_req=%" PRIu64
                    " unlinked=%" PRIu64 " longjmp=%" PRIu64
                    " inv_reject=%" PRIu64 " inv_lock=%" PRIu64
                    " inv_hit=%" PRIu64 " smc_self=%" PRIu64 "\n",
                    sec, e[0], e[1], e[2], e[3], e[4], e[5], e[6], e[7]);
        }
        if (st->exc_sec) {
            char exc_buf[256];
            uint32_t exc_total = 0;
            vcpu_profile_format_exc_top(st->exc_sec[sec].delta,
                                        exc_buf, sizeof(exc_buf),
                                        &exc_total, 6);
            if (exc_total > 0) {
                y2kbox_diag_log_printf_guaranteed(
                        "Y2KBOX-PROF-EXC-SEC sec=%" PRIu32
                        " total=%" PRIu32 " top=%s\n",
                        sec, exc_total, exc_buf);
            }
        }
    }
}

/* ---- Minimal dynamic winmm.dll timer resolution helpers ---- */

typedef UINT (WINAPI *TimePeriodFn)(UINT);

/* ---- Minimal dynamic dbghelp.dll definitions (zero link dependency) ---- */

#define VCPU_SYMOPT_UNDNAME        0x00000002U
#define VCPU_SYMOPT_DEFERRED_LOADS 0x00000004U

typedef struct VcpuDbgSymbolInfo {
    ULONG SizeOfStruct;
    ULONG TypeIndex;
    ULONG64 Reserved[2];
    ULONG Index;
    ULONG Size;
    ULONG64 ModBase;
    ULONG Flags;
    ULONG64 Value;
    ULONG64 Address;
    ULONG Register;
    ULONG Scope;
    ULONG Tag;
    ULONG NameLen;
    ULONG MaxNameLen;
    CHAR Name[1];
} VcpuDbgSymbolInfo;

typedef DWORD (WINAPI *SymSetOptionsFn)(DWORD);
typedef BOOL (WINAPI *SymInitializeFn)(HANDLE, PCSTR, BOOL);
typedef BOOL (WINAPI *SymFromAddrFn)(HANDLE, DWORD64, PDWORD64,
                                     VcpuDbgSymbolInfo *);
typedef BOOL (WINAPI *SymCleanupFn)(HANDLE);

typedef struct VcpuDbgHelp {
    HMODULE mod;
    SymInitializeFn init;
    SymFromAddrFn from_addr;
    SymCleanupFn cleanup;
    bool ready;
} VcpuDbgHelp;

static void vcpu_dbghelp_init(VcpuDbgHelp *dh)
{
    SymSetOptionsFn set_opts;

    memset(dh, 0, sizeof(*dh));
    dh->mod = LoadLibraryA("dbghelp.dll");
    if (!dh->mod) {
        return;
    }
    set_opts = (SymSetOptionsFn)(void *)GetProcAddress(dh->mod,
                                                       "SymSetOptions");
    dh->init = (SymInitializeFn)(void *)GetProcAddress(dh->mod,
                                                       "SymInitialize");
    dh->from_addr = (SymFromAddrFn)(void *)GetProcAddress(dh->mod,
                                                          "SymFromAddr");
    dh->cleanup = (SymCleanupFn)(void *)GetProcAddress(dh->mod, "SymCleanup");
    if (!dh->init || !dh->from_addr || !dh->cleanup) {
        FreeLibrary(dh->mod);
        dh->mod = NULL;
        return;
    }
    if (set_opts) {
        set_opts(VCPU_SYMOPT_UNDNAME | VCPU_SYMOPT_DEFERRED_LOADS);
    }
    if (dh->init(GetCurrentProcess(), NULL, TRUE)) {
        dh->ready = true;
    } else {
        FreeLibrary(dh->mod);
        dh->mod = NULL;
    }
}

static void vcpu_dbghelp_fini(VcpuDbgHelp *dh)
{
    if (dh->ready && dh->cleanup) {
        dh->cleanup(GetCurrentProcess());
    }
    if (dh->mod) {
        FreeLibrary(dh->mod);
    }
    memset(dh, 0, sizeof(*dh));
}

/* ---- Pure-C PE64 COFF symbol table loader (unstripped MinGW .exe) ---- */

typedef struct PeSymEntry {
    uint64_t rva;
    char *name;
} PeSymEntry;

typedef struct PeExecRange {
    uint64_t start;
    uint64_t end;
} PeExecRange;

typedef struct PeSymTable {
    uint64_t exe_base;
    uint64_t exe_end;
    PeExecRange exec_ranges[VCPU_PROF_MAX_EXEC_SECS];
    size_t exec_range_count;
    PeSymEntry *entries;
    size_t count;
    const char *self_check;
} PeSymTable;

static uint16_t pe_rd_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t pe_rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int pe_sym_cmp(const void *a, const void *b)
{
    const PeSymEntry *sa = a;
    const PeSymEntry *sb = b;
    if (sa->rva < sb->rva) {
        return -1;
    }
    if (sa->rva > sb->rva) {
        return 1;
    }
    return strcmp(sa->name, sb->name);
}

static void pe_sym_table_free(PeSymTable *tab)
{
    size_t i;
    for (i = 0; i < tab->count; i++) {
        g_free(tab->entries[i].name);
    }
    g_free(tab->entries);
    memset(tab, 0, sizeof(*tab));
}

static void pe_sym_table_load(PeSymTable *tab, uintptr_t anchor_va)
{
    char exe_path[MAX_PATH];
    HMODULE h_exe;
    FILE *fp = NULL;
    uint8_t hdr[64];
    uint8_t nt_hdr[24];
    uint8_t opt_hdr[64];
    uint8_t *sec_buf = NULL;
    uint8_t *sym_buf = NULL;
    char *strtab = NULL;
    uint32_t pe_off, symtab_off, num_syms, strtab_size = 0;
    uint16_t num_secs, opt_size;
    uint32_t size_of_image = 0;
    uint32_t *sec_va = NULL;
    uint32_t *sec_chars = NULL;
    long file_size;
    size_t cap = 0, i;
    bool anchor_matched_sec_rel = false;
    bool anchor_matched_rva = false;
    uint64_t anchor_rva;

    memset(tab, 0, sizeof(*tab));
    tab->self_check = "NONE";

    h_exe = GetModuleHandleA(NULL);
    if (!h_exe) {
        return;
    }
    tab->exe_base = (uint64_t)(uintptr_t)h_exe;
    if (anchor_va < tab->exe_base) {
        return;
    }
    anchor_rva = (uint64_t)(anchor_va - tab->exe_base);

    if (GetModuleFileNameA(h_exe, exe_path, sizeof(exe_path)) == 0) {
        return;
    }
    fp = fopen(exe_path, "rb");
    if (!fp) {
        return;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        goto out;
    }
    file_size = ftell(fp);
    if (file_size < 128 || fseek(fp, 0, SEEK_SET) != 0) {
        goto out;
    }
    if (fread(hdr, 1, 64, fp) != 64 || pe_rd_u16(hdr) != 0x5A4DU) {
        goto out;
    }
    pe_off = pe_rd_u32(hdr + 60);
    if ((uint64_t)pe_off + 24 > (uint64_t)file_size) {
        goto out;
    }
    if (fseek(fp, (long)pe_off, SEEK_SET) != 0 ||
        fread(nt_hdr, 1, 24, fp) != 24 ||
        pe_rd_u32(nt_hdr) != 0x00004550U) {
        goto out;
    }

    num_secs = pe_rd_u16(nt_hdr + 6);
    symtab_off = pe_rd_u32(nt_hdr + 12);
    num_syms = pe_rd_u32(nt_hdr + 16);
    opt_size = pe_rd_u16(nt_hdr + 20);
    if (num_secs == 0 || num_secs > 96 || opt_size < 60) {
        goto out;
    }
    if ((uint64_t)pe_off + 24 + opt_size + (uint64_t)num_secs * 40 >
        (uint64_t)file_size) {
        goto out;
    }

    if (fread(opt_hdr, 1, 60, fp) != 60) {
        goto out;
    }
    if (pe_rd_u16(opt_hdr) != 0x020BU) { /* PE32+ */
        goto out;
    }
    size_of_image = pe_rd_u32(opt_hdr + 56);
    tab->exe_end = tab->exe_base + size_of_image;

    if (symtab_off == 0 || num_syms == 0 ||
        (uint64_t)symtab_off + (uint64_t)num_syms * 18 > (uint64_t)file_size) {
        tab->self_check = "NO_COFF";
        goto out;
    }

    if (fseek(fp, (long)(pe_off + 24 + opt_size), SEEK_SET) != 0) {
        goto out;
    }
    sec_buf = g_malloc((size_t)num_secs * 40);
    if (fread(sec_buf, 40, num_secs, fp) != num_secs) {
        goto out;
    }
    sec_va = g_new0(uint32_t, num_secs);
    sec_chars = g_new0(uint32_t, num_secs);
    for (i = 0; i < num_secs; i++) {
        uint32_t vsize = pe_rd_u32(sec_buf + i * 40 + 8);
        uint32_t rsize = pe_rd_u32(sec_buf + i * 40 + 16);
        uint32_t span = vsize ? vsize : rsize;
        sec_va[i] = pe_rd_u32(sec_buf + i * 40 + 12);
        sec_chars[i] = pe_rd_u32(sec_buf + i * 40 + 36);
        if ((sec_chars[i] & 0x20000000U) && span > 0 &&
            tab->exec_range_count < VCPU_PROF_MAX_EXEC_SECS) {
            tab->exec_ranges[tab->exec_range_count].start = sec_va[i];
            tab->exec_ranges[tab->exec_range_count].end =
                (uint64_t)sec_va[i] + span;
            tab->exec_range_count++;
        }
    }

    if (fseek(fp, (long)symtab_off, SEEK_SET) != 0) {
        goto out;
    }
    sym_buf = g_malloc((size_t)num_syms * 18);
    if (fread(sym_buf, 18, num_syms, fp) != num_syms) {
        goto out;
    }

    if ((uint64_t)symtab_off + (uint64_t)num_syms * 18 + 4 <=
        (uint64_t)file_size) {
        uint8_t sb[4];
        if (fread(sb, 1, 4, fp) == 4) {
            strtab_size = pe_rd_u32(sb);
            if (strtab_size >= 4 &&
                (uint64_t)symtab_off + (uint64_t)num_syms * 18 + strtab_size <=
                (uint64_t)file_size) {
                strtab = g_malloc(strtab_size + 1);
                memcpy(strtab, sb, 4);
                if (strtab_size > 4 &&
                    fread(strtab + 4, 1, strtab_size - 4, fp) !=
                    strtab_size - 4) {
                    g_free(strtab);
                    strtab = NULL;
                    strtab_size = 0;
                } else {
                    strtab[strtab_size] = '\0';
                }
            } else {
                strtab_size = 0;
            }
        }
    }

    /* Pass 1: locate anchor to confirm section-relative vs image-RVA values. */
    for (i = 0; i < num_syms; i++) {
        const uint8_t *e = sym_buf + i * 18;
        uint32_t val = pe_rd_u32(e + 8);
        int16_t sec_num = (int16_t)pe_rd_u16(e + 12);
        uint8_t sclass = e[16];
        uint8_t naux = e[17];
        char short_name[9];
        const char *name = NULL;

        if (sec_num >= 1 && sec_num <= num_secs &&
            (sclass == 2 || sclass == 3)) {
            if (pe_rd_u32(e) != 0) {
                memcpy(short_name, e, 8);
                short_name[8] = '\0';
                name = short_name;
            } else {
                uint32_t off = pe_rd_u32(e + 4);
                if (strtab && off >= 4 && off < strtab_size) {
                    name = strtab + off;
                }
            }
            if (name && (strcmp(name, "vcpu_profile_symbol_anchor") == 0 ||
                         strcmp(name, "_vcpu_profile_symbol_anchor") == 0)) {
                uint64_t cand_sec = (uint64_t)sec_va[sec_num - 1] + val;
                if (cand_sec == anchor_rva) {
                    anchor_matched_sec_rel = true;
                } else if ((uint64_t)val == anchor_rva) {
                    anchor_matched_rva = true;
                }
            }
        }
        i += naux;
    }

    if (anchor_matched_sec_rel) {
        tab->self_check = "OK";
    } else if (anchor_matched_rva) {
        tab->self_check = "ADJ";
    } else {
        tab->self_check = "MISS";
    }

    /* Pass 2: collect executable-section function symbols. */
    cap = 4096;
    tab->entries = g_new(PeSymEntry, cap);
    for (i = 0; i < num_syms; i++) {
        const uint8_t *e = sym_buf + i * 18;
        uint32_t val = pe_rd_u32(e + 8);
        int16_t sec_num = (int16_t)pe_rd_u16(e + 12);
        uint8_t sclass = e[16];
        uint8_t naux = e[17];
        char short_name[9];
        const char *name = NULL;
        uint64_t rva;

        if (sec_num >= 1 && sec_num <= num_secs &&
            (sclass == 2 || sclass == 3) &&
            (sec_chars[sec_num - 1] & 0x20000000U)) {
            if (pe_rd_u32(e) != 0) {
                memcpy(short_name, e, 8);
                short_name[8] = '\0';
                name = short_name;
            } else {
                uint32_t off = pe_rd_u32(e + 4);
                if (strtab && off >= 4 && off < strtab_size) {
                    name = strtab + off;
                }
            }
            if (name && name[0] != '\0' && name[0] != '.' &&
                strncmp(name, "__imp_", 6) != 0) {
                rva = anchor_matched_rva
                          ? (uint64_t)val
                          : ((uint64_t)sec_va[sec_num - 1] + val);
                if (rva < size_of_image) {
                    if (tab->count == cap) {
                        cap *= 2;
                        tab->entries = g_renew(PeSymEntry, tab->entries, cap);
                    }
                    tab->entries[tab->count].rva = rva;
                    tab->entries[tab->count].name = g_strdup(name);
                    tab->count++;
                }
            }
        }
        i += naux;
    }

    if (tab->count > 1) {
        size_t w = 0;
        qsort(tab->entries, tab->count, sizeof(PeSymEntry), pe_sym_cmp);
        /* Deduplicate identical RVAs, keeping the first non-internal name. */
        for (i = 0; i < tab->count; i++) {
            if (w > 0 && tab->entries[i].rva == tab->entries[w - 1].rva) {
                g_free(tab->entries[i].name);
            } else {
                tab->entries[w++] = tab->entries[i];
            }
        }
        tab->count = w;
    }

out:
    g_free(strtab);
    g_free(sym_buf);
    g_free(sec_chars);
    g_free(sec_va);
    g_free(sec_buf);
    if (fp) {
        fclose(fp);
    }
}

static bool pe_sym_table_lookup(const PeSymTable *tab, uint64_t rip,
                                const char **out_name, uint64_t *out_sym_rva)
{
    size_t lo = 0, hi = tab->count;
    uint64_t rva;

    if (tab->count == 0 || rip < tab->exe_base || rip >= tab->exe_end ||
        strcmp(tab->self_check, "MISS") == 0) {
        return false;
    }
    rva = rip - tab->exe_base;
    if (tab->exec_range_count > 0) {
        size_t j;
        bool in_exec = false;
        for (j = 0; j < tab->exec_range_count; j++) {
            if (rva >= tab->exec_ranges[j].start &&
                rva < tab->exec_ranges[j].end) {
                in_exec = true;
                break;
            }
        }
        if (!in_exec) {
            return false;
        }
    }
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (tab->entries[mid].rva <= rva) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo == 0) {
        return false;
    }
    lo--;
    if (rva - tab->entries[lo].rva > VCPU_PROF_MAX_FUNC_SPAN) {
        return false;
    }
    *out_name = tab->entries[lo].name;
    *out_sym_rva = tab->entries[lo].rva;
    return true;
}

/* ---- Symbol resolution + aggregation ---- */

typedef struct ResolvedSym {
    char sym[VCPU_PROF_SYM_NAME_LEN];
    char mod[VCPU_PROF_MOD_NAME_LEN];
    uint64_t rva;
    uint8_t is_exe;
    uint8_t is_os;
    uint8_t resolution_kind; /* 1=PE, 2=DbgHelp, 3=unresolved RVA */
} ResolvedSym;

static void resolve_module_name(uint64_t rip, char *mod_out, size_t mod_sz,
                                uint64_t *rva_out, uint8_t *is_exe_out,
                                uint64_t exe_base)
{
    HMODULE hmod = NULL;
    char path[MAX_PATH];
    const char *base_name;

    *rva_out = rip;
    *is_exe_out = 0;
    snprintf(mod_out, mod_sz, "unknown");

    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)(uintptr_t)rip, &hmod) && hmod) {
        *rva_out = rip - (uint64_t)(uintptr_t)hmod;
        *is_exe_out = ((uint64_t)(uintptr_t)hmod == exe_base) ? 1 : 0;
        if (GetModuleFileNameA(hmod, path, sizeof(path)) > 0) {
            const char *slash = strrchr(path, '\\');
            const char *fslash = strrchr(path, '/');
            base_name = path;
            if (slash && slash + 1 > base_name) {
                base_name = slash + 1;
            }
            if (fslash && fslash + 1 > base_name) {
                base_name = fslash + 1;
            }
            snprintf(mod_out, mod_sz, "%s", base_name);
        }
    }
}

static void resolve_host_rip(const PeSymTable *pe, const VcpuDbgHelp *dh,
                             uint64_t rip, ResolvedSym *out)
{
    const char *pe_name = NULL;
    uint64_t pe_rva = 0;

    memset(out, 0, sizeof(*out));
    resolve_module_name(rip, out->mod, sizeof(out->mod), &out->rva,
                        &out->is_exe, pe->exe_base);
    out->is_os = out->is_exe ? 0 : 1;

    if (out->is_exe && pe_sym_table_lookup(pe, rip, &pe_name, &pe_rva)) {
        snprintf(out->sym, sizeof(out->sym), "%s", pe_name);
        out->rva = pe_rva;
        out->resolution_kind = 1;
        return;
    }

    if (dh->ready && dh->from_addr) {
        union {
            VcpuDbgSymbolInfo info;
            char raw[sizeof(VcpuDbgSymbolInfo) + 256];
        } buf;
        DWORD64 disp = 0;

        memset(&buf, 0, sizeof(buf));
        buf.info.SizeOfStruct = sizeof(VcpuDbgSymbolInfo);
        buf.info.MaxNameLen = 255;
        if (dh->from_addr(GetCurrentProcess(), (DWORD64)rip, &disp,
                          &buf.info) &&
            buf.info.Name[0] != '\0') {
            uint64_t sym_rva = (out->rva >= disp) ? (out->rva - disp) : out->rva;

            if (disp >= VCPU_PROF_DBGHELP_MAX_EXACT_DISP) {
                /*
                 * Without PDBs for OS DLLs (e.g. ntdll.dll), SymFromAddr maps
                 * unexported internal routines to the nearest preceding PE
                 * export with a large displacement. Preserve a bucketed offset
                 * so distinct internal routines are not collapsed onto the
                 * preceding export (such as memset or RtlQueryFeatureConfiguration).
                 */
                uint64_t disp_bucket =
                    disp & ~(VCPU_PROF_DBGHELP_DISP_BUCKET - 1);

                snprintf(out->sym, sizeof(out->sym), "%.72s+0x%" PRIx64,
                         buf.info.Name, disp_bucket);
                out->rva = sym_rva + disp_bucket;
            } else {
                snprintf(out->sym, sizeof(out->sym), "%s", buf.info.Name);
                out->rva = sym_rva;
            }
            out->resolution_kind = 2;
            return;
        }
    }

    /* Quantize unresolved addresses to 64-byte buckets for aggregation. */
    out->resolution_kind = 3;
    out->rva &= ~63ULL;
    snprintf(out->sym, sizeof(out->sym), "%s+0x%" PRIx64, out->mod, out->rva);
}

typedef struct SymBucket {
    char sym[VCPU_PROF_SYM_NAME_LEN];
    char mod[VCPU_PROF_MOD_NAME_LEN];
    uint64_t rva;
    uint32_t count;
} SymBucket;

static int sym_bucket_cmp_desc(const void *a, const void *b)
{
    const SymBucket *sa = a;
    const SymBucket *sb = b;
    if (sa->count != sb->count) {
        return (sa->count > sb->count) ? -1 : 1;
    }
    return strcmp(sa->sym, sb->sym);
}

static void sym_bucket_add(GHashTable *tbl, const char *sym, const char *mod,
                           uint64_t rva)
{
    SymBucket *b = g_hash_table_lookup(tbl, sym);
    if (!b) {
        b = g_new0(SymBucket, 1);
        snprintf(b->sym, sizeof(b->sym), "%s", sym);
        snprintf(b->mod, sizeof(b->mod), "%s", mod);
        b->rva = rva;
        g_hash_table_insert(tbl, b->sym, b);
    }
    b->count++;
}

static void print_top_buckets(GHashTable *tbl, uint32_t total,
                              const char *prefix, const char *phase_tag,
                              size_t limit)
{
    GHashTableIter iter;
    gpointer key, val;
    size_t n = g_hash_table_size(tbl);
    SymBucket *arr;
    size_t i = 0;

    if (n == 0 || total == 0) {
        return;
    }
    arr = g_new(SymBucket, n);
    g_hash_table_iter_init(&iter, tbl);
    while (g_hash_table_iter_next(&iter, &key, &val)) {
        arr[i++] = *(const SymBucket *)val;
    }
    qsort(arr, n, sizeof(SymBucket), sym_bucket_cmp_desc);
    if (n > limit) {
        n = limit;
    }
    for (i = 0; i < n; i++) {
        double pct = 100.0 * (double)arr[i].count / (double)total;
        if (phase_tag) {
            y2kbox_diag_log_printf_guaranteed(
                    "%s phase=%s rank=%zu samples=%" PRIu32 " pct=%.2f%% "
                    "sym=%s mod=%s rva=0x%" PRIx64 "\n",
                    prefix, phase_tag, i + 1, arr[i].count, pct,
                    arr[i].sym, arr[i].mod, arr[i].rva);
        } else {
            y2kbox_diag_log_printf_guaranteed(
                    "%s rank=%zu samples=%" PRIu32 " pct=%.2f%% "
                    "sym=%s mod=%s rva=0x%" PRIx64 "\n",
                    prefix, i + 1, arr[i].count, pct,
                    arr[i].sym, arr[i].mod, arr[i].rva);
        }
    }
    g_free(arr);
}

typedef struct OsCallerBucket {
    char call[VCPU_PROF_OS_CALLER_KEY_LEN];
    uint32_t count;
} OsCallerBucket;

static int os_caller_cmp_desc(const void *a, const void *b)
{
    const OsCallerBucket *ca = a;
    const OsCallerBucket *cb = b;
    if (ca->count != cb->count) {
        return (ca->count > cb->count) ? -1 : 1;
    }
    return strcmp(ca->call, cb->call);
}

static void os_caller_bucket_add(GHashTable *tbl, const char *call)
{
    OsCallerBucket *b = g_hash_table_lookup(tbl, call);
    if (!b) {
        b = g_new0(OsCallerBucket, 1);
        snprintf(b->call, sizeof(b->call), "%s", call);
        g_hash_table_insert(tbl, b->call, b);
    }
    b->count++;
}

static void print_top_os_callers_prefix(GHashTable *tbl, uint32_t total,
                                        uint32_t os_total, const char *prefix,
                                        size_t limit)
{
    GHashTableIter iter;
    gpointer key, val;
    size_t n = g_hash_table_size(tbl);
    OsCallerBucket *arr;
    size_t i = 0;

    if (n == 0 || total == 0 || os_total == 0) {
        return;
    }
    arr = g_new(OsCallerBucket, n);
    g_hash_table_iter_init(&iter, tbl);
    while (g_hash_table_iter_next(&iter, &key, &val)) {
        arr[i++] = *(const OsCallerBucket *)val;
    }
    qsort(arr, n, sizeof(OsCallerBucket), os_caller_cmp_desc);
    if (n > limit) {
        n = limit;
    }
    for (i = 0; i < n; i++) {
        double pct = 100.0 * (double)arr[i].count / (double)total;
        double os_pct = 100.0 * (double)arr[i].count / (double)os_total;
        y2kbox_diag_log_printf_guaranteed(
                "%s rank=%zu samples=%" PRIu32
                " pct=%.2f%% os_pct=%.2f%% call=%s\n",
                prefix, i + 1, arr[i].count, pct, os_pct, arr[i].call);
    }
    g_free(arr);
}

static void print_top_os_callers(GHashTable *tbl, uint32_t total,
                                 uint32_t os_total, size_t limit)
{
    print_top_os_callers_prefix(tbl, total, os_total,
                                "Y2KBOX-PROF-OS-CALLER", limit);
}

typedef struct JitPcBucket {
    uint64_t key; /* ((uint64_t)cpl << 32) | (guest_pc & ~15U) */
    uint64_t tb_phys_pc;
    uint32_t guest_pc;
    uint32_t tb_pc;
    uint32_t tb_cflags;
    uint16_t tb_size;
    uint16_t tb_icount;
    uint8_t cpl;
    uint8_t tb_valid;
    uint32_t xpage_count;
    uint32_t count;
} JitPcBucket;

static int jit_bucket_cmp_desc(const void *a, const void *b)
{
    const JitPcBucket *ja = a;
    const JitPcBucket *jb = b;
    if (ja->count != jb->count) {
        return (ja->count > jb->count) ? -1 : 1;
    }
    return (ja->guest_pc < jb->guest_pc) ? -1 : 1;
}

static void jit_bucket_add(GHashTable *tbl, const VcpuProfSample *s)
{
    uint64_t k = ((uint64_t)s->cpl << 32) | (s->guest_pc & ~15U);
    JitPcBucket *b = g_hash_table_lookup(tbl, &k);
    if (!b) {
        b = g_new0(JitPcBucket, 1);
        b->key = k;
        b->tb_phys_pc = UINT64_MAX;
        b->guest_pc = s->guest_pc & ~15U;
        b->cpl = s->cpl;
        g_hash_table_insert(tbl, &b->key, b);
    }
    if (!b->tb_valid && s->tb_valid) {
        b->tb_phys_pc = s->tb_phys_pc;
        b->tb_pc = s->tb_pc;
        b->tb_cflags = s->tb_cflags;
        b->tb_size = s->tb_size;
        b->tb_icount = s->tb_icount;
        b->tb_valid = 1;
    }
    if (s->tb_cross_page) {
        b->xpage_count++;
    }
    b->count++;
}

static size_t vcpu_profile_read_ram_bytes(uint64_t phys_addr,
                                          uint8_t *out, size_t max_len)
{
    RAMBlock *block;
    size_t copied = 0;
    size_t page_rem;

    if (phys_addr == UINT64_MAX || max_len == 0) {
        return 0;
    }
    /* Clip strictly to the containing 4 KiB page. */
    page_rem = (size_t)(4096ULL - (phys_addr & 4095ULL));
    if (max_len > page_rem) {
        max_len = page_rem;
    }

    WITH_RCU_READ_LOCK_GUARD() {
        RAMBLOCK_FOREACH(block) {
            uint64_t off, rem;
            size_t n;

            if (!block->host) {
                continue;
            }
            if (phys_addr >= (uint64_t)block->offset &&
                phys_addr - (uint64_t)block->offset <
                    (uint64_t)block->used_length) {
                off = phys_addr - (uint64_t)block->offset;
                rem = (uint64_t)block->used_length - off;
                n = (rem < (uint64_t)max_len) ? (size_t)rem : max_len;
                memcpy(out, block->host + off, n);
                copied = n;
                break;
            }
        }
    }
    return copied;
}

static void print_top_jit_prefix(GHashTable *tbl, uint32_t jit_total,
                                 uint32_t all_total, const char *prefix,
                                 const char *phase_tag, size_t limit)
{
    GHashTableIter iter;
    gpointer key, val;
    size_t n = g_hash_table_size(tbl);
    JitPcBucket *arr;
    size_t i = 0;

    if (n == 0 || jit_total == 0 || all_total == 0) {
        return;
    }
    arr = g_new(JitPcBucket, n);
    g_hash_table_iter_init(&iter, tbl);
    while (g_hash_table_iter_next(&iter, &key, &val)) {
        arr[i++] = *(const JitPcBucket *)val;
    }
    qsort(arr, n, sizeof(JitPcBucket), jit_bucket_cmp_desc);
    if (n > limit) {
        n = limit;
    }
    for (i = 0; i < n; i++) {
        if (phase_tag) {
            y2kbox_diag_log_printf_guaranteed(
                    "%s phase=%s rank=%zu samples=%" PRIu32
                    " pct_jit=%.2f%% pct_all=%.2f%% cpl=%u guest_pc=0x%08"
                    PRIx32 " tb_pc=0x%08" PRIx32 " tb_size=%u icount=%u"
                    " xpage=%" PRIu32 " cflags=0x%" PRIx32 "\n",
                    prefix, phase_tag, i + 1, arr[i].count,
                    100.0 * (double)arr[i].count / (double)jit_total,
                    100.0 * (double)arr[i].count / (double)all_total,
                    (unsigned)arr[i].cpl, arr[i].guest_pc,
                    arr[i].tb_pc, (unsigned)arr[i].tb_size,
                    (unsigned)arr[i].tb_icount, arr[i].xpage_count,
                    arr[i].tb_cflags);
        } else {
            y2kbox_diag_log_printf_guaranteed(
                    "%s rank=%zu samples=%" PRIu32
                    " pct_jit=%.2f%% pct_hitch=%.2f%% cpl=%u guest_pc=0x%08"
                    PRIx32 " tb_pc=0x%08" PRIx32 " tb_size=%u icount=%u"
                    " xpage=%" PRIu32 " cflags=0x%" PRIx32 "\n",
                    prefix, i + 1, arr[i].count,
                    100.0 * (double)arr[i].count / (double)jit_total,
                    100.0 * (double)arr[i].count / (double)all_total,
                    (unsigned)arr[i].cpl, arr[i].guest_pc,
                    arr[i].tb_pc, (unsigned)arr[i].tb_size,
                    (unsigned)arr[i].tb_icount, arr[i].xpage_count,
                    arr[i].tb_cflags);
        }
    }
    g_free(arr);
}

static void print_top_jit(GHashTable *tbl, uint32_t jit_total,
                          uint32_t all_total, const char *phase_tag,
                          size_t limit)
{
    print_top_jit_prefix(tbl, jit_total, all_total, "Y2KBOX-PROF-JIT",
                         phase_tag, limit);
}

typedef struct GuestRegionBucket {
    uint64_t key; /* ((uint64_t)cpl << 32) | (guest_pc & ~0xffffU) */
    uint32_t region_base;
    uint32_t min_pc;
    uint32_t max_pc;
    uint32_t unique_pcs;
    uint32_t count;
    uint8_t cpl;
} GuestRegionBucket;

static int guest_region_cmp_desc(const void *a, const void *b)
{
    const GuestRegionBucket *ra = a;
    const GuestRegionBucket *rb = b;
    if (ra->count != rb->count) {
        return (ra->count > rb->count) ? -1 : 1;
    }
    return (ra->region_base < rb->region_base) ? -1 : 1;
}

static void print_top_hitch_regions(GHashTable *jit_tbl, uint32_t jit_total,
                                    uint32_t hitch_total, size_t limit)
{
    GHashTable *regions;
    GHashTableIter iter;
    gpointer key, val;
    size_t n, i = 0;
    GuestRegionBucket *arr;

    if (!jit_tbl || jit_total == 0 || hitch_total == 0) {
        return;
    }
    regions = g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL, g_free);
    g_hash_table_iter_init(&iter, jit_tbl);
    while (g_hash_table_iter_next(&iter, &key, &val)) {
        const JitPcBucket *jb = val;
        uint32_t base = jb->guest_pc & ~0xffffU;
        uint64_t rk = ((uint64_t)jb->cpl << 32) | (uint64_t)base;
        GuestRegionBucket *rb = g_hash_table_lookup(regions, &rk);
        if (!rb) {
            rb = g_new0(GuestRegionBucket, 1);
            rb->key = rk;
            rb->region_base = base;
            rb->min_pc = jb->guest_pc;
            rb->max_pc = jb->guest_pc;
            rb->cpl = jb->cpl;
            g_hash_table_insert(regions, &rb->key, rb);
        }
        if (jb->guest_pc < rb->min_pc) {
            rb->min_pc = jb->guest_pc;
        }
        if (jb->guest_pc > rb->max_pc) {
            rb->max_pc = jb->guest_pc;
        }
        rb->unique_pcs++;
        rb->count += jb->count;
    }
    n = g_hash_table_size(regions);
    if (n > 0) {
        arr = g_new(GuestRegionBucket, n);
        g_hash_table_iter_init(&iter, regions);
        while (g_hash_table_iter_next(&iter, &key, &val)) {
            arr[i++] = *(const GuestRegionBucket *)val;
        }
        qsort(arr, n, sizeof(GuestRegionBucket), guest_region_cmp_desc);
        if (n > limit) {
            n = limit;
        }
        for (i = 0; i < n; i++) {
            y2kbox_diag_log_printf_guaranteed(
                    "Y2KBOX-PROF-HITCH-REGION rank=%zu samples=%" PRIu32
                    " pct_jit=%.2f%% pct_hitch=%.2f%% cpl=%u"
                    " region=0x%08" PRIx32 "..0x%08" PRIx32
                    " unique_pcs=%" PRIu32 " pc_span=0x%08" PRIx32
                    "..0x%08" PRIx32 "\n",
                    i + 1, arr[i].count,
                    100.0 * (double)arr[i].count / (double)jit_total,
                    100.0 * (double)arr[i].count / (double)hitch_total,
                    (unsigned)arr[i].cpl, arr[i].region_base,
                    arr[i].region_base + 0xffffU, arr[i].unique_pcs,
                    arr[i].min_pc, arr[i].max_pc);
        }
        g_free(arr);
    }
    g_hash_table_destroy(regions);
}

static void print_jit_sec_line(uint32_t sec, uint32_t sec_jit, GHashTable *tbl)
{
    GHashTableIter iter;
    gpointer key, val;
    const JitPcBucket *top[3] = { NULL, NULL, NULL };
    char buf[3][96];
    int idx;

    if (sec_jit == 0 || !tbl || g_hash_table_size(tbl) == 0) {
        return;
    }
    g_hash_table_iter_init(&iter, tbl);
    while (g_hash_table_iter_next(&iter, &key, &val)) {
        const JitPcBucket *b = val;
        if (!top[0] || b->count > top[0]->count) {
            top[2] = top[1];
            top[1] = top[0];
            top[0] = b;
        } else if (!top[1] || b->count > top[1]->count) {
            top[2] = top[1];
            top[1] = b;
        } else if (!top[2] || b->count > top[2]->count) {
            top[2] = b;
        }
    }
    for (idx = 0; idx < 3; idx++) {
        if (top[idx]) {
            snprintf(buf[idx], sizeof(buf[idx]),
                     "0x%08" PRIx32 "(cpl%u,%.1f%%,ic=%u,sz=%u)",
                     top[idx]->guest_pc, (unsigned)top[idx]->cpl,
                     100.0 * (double)top[idx]->count / (double)sec_jit,
                     (unsigned)top[idx]->tb_icount,
                     (unsigned)top[idx]->tb_size);
        } else {
            snprintf(buf[idx], sizeof(buf[idx]), "none");
        }
    }
    y2kbox_diag_log_printf_guaranteed(
            "Y2KBOX-PROF-JIT-SEC sec=%" PRIu32 " jit=%" PRIu32
            " pc1=%s pc2=%s pc3=%s\n",
            sec, sec_jit, buf[0], buf[1], buf[2]);
}

/* ---- Sampler thread ---- */

static void *vcpu_profile_thread_fn(void *arg)
{
    VcpuProfState *st = arg;
    HMODULE h_winmm;
    TimePeriodFn begin_period = NULL;
    TimePeriodFn end_period = NULL;
    bool period_set = false;

    rcu_register_thread();

    h_winmm = LoadLibraryA("winmm.dll");
    if (h_winmm) {
        begin_period = (TimePeriodFn)(void *)GetProcAddress(h_winmm,
                                                            "timeBeginPeriod");
        end_period = (TimePeriodFn)(void *)GetProcAddress(h_winmm,
                                                          "timeEndPeriod");
        if (begin_period && end_period && begin_period(1) == 0) {
            period_set = true;
        }
    }

    while (qatomic_read(&st->running)) {
        CONTEXT ctx __attribute__((aligned(16)));
        DWORD susp;
        BOOL ok = FALSE;
        uint64_t rip = 0;
        uint64_t caller_rip = 0;
        uint64_t stack_snap[VCPU_PROF_STACK_SCAN_WORDS];
        size_t stack_words = 0;
        uint64_t tb_phys_pc = UINT64_MAX;
        const char *tramp_name = NULL;
        uint32_t guest_pc = 0;
        uint32_t tb_pc = 0;
        uint32_t tb_cflags_val = 0;
        uint16_t tb_size = 0;
        uint16_t tb_icount = 0;
        uint8_t in_jit = 0;
        uint8_t in_tramp = 0;
        uint8_t caller_in_jit = 0;
        uint8_t cpl = 3;
        uint8_t halted;
        uint8_t tb_valid = 0;
        uint8_t tb_cross_page = 0;
        int64_t now_us;
        int64_t elapsed_us;
        uint32_t ts_100us;
        uint32_t sec;
        uint32_t frame;
        uint32_t async_frame;
        const void *rip_rw;

        Sleep(1);
        if (!qatomic_read(&st->running)) {
            break;
        }

        now_us = g_get_monotonic_time();
        elapsed_us = (now_us > st->start_us) ? (now_us - st->start_us) : 0;
        ts_100us = (uint32_t)MIN(elapsed_us / 100LL, (int64_t)UINT32_MAX);
        sec = (uint32_t)(elapsed_us / 1000000LL);
        if (sec >= VCPU_PROF_MAX_SECS) {
            st->timeline_cap_hit = true;
            sec = VCPU_PROF_MAX_SECS - 1;
        }
        vcpu_profile_tcg_snapshot(st, sec, false);
        vcpu_profile_record_slice(st, ts_100us, false);
        vcpu_profile_fp_snapshot(st, elapsed_us, false);
        if (st->sample_count >= VCPU_PROF_MAX_SAMPLES) {
            st->sample_cap_hit = true;
            continue;
        }
        frame = (uint32_t)qemu_perf_stats_get_count(
            QEMU_PERF_VMVGA_SCREEN_TARGET_PRESENT);
        async_frame = (uint32_t)qemu_perf_stats_get_count(
            QEMU_PERF_VMVGA_SCREEN_TARGET_ASYNC_SUBMIT);
        halted = qatomic_read(&st->cpu->halted) ? 1 : 0;

        /*
         * CRITICAL: Perform ZERO allocations, ZERO locks, and ZERO syscalls
         * other than GetThreadContext while the vCPU thread is suspended.
         */
        uint64_t susp_t0 = y2kbox_diag_clock_now();
        susp = SuspendThread(st->vcpu_handle);
        if (susp != (DWORD)-1) {
            memset(&ctx, 0, sizeof(ctx));
            ctx.ContextFlags = CONTEXT_CONTROL;
            ok = GetThreadContext(st->vcpu_handle, &ctx);
            if (ok && st->vcpu_tib != NULL) {
                uint64_t sample_rip = (uint64_t)ctx.Rip;
                const void *sample_rw = (const void *)(uintptr_t)(
                    sample_rip - tcg_splitwx_diff);
                bool in_cgb = in_code_gen_buffer(sample_rw);
                bool in_prol = in_cgb && in_code_gen_prologue(sample_rw);
                if ((!in_cgb &&
                     !(sample_rip >= st->exe_base &&
                       sample_rip < st->exe_end)) ||
                    in_prol) {
                    uintptr_t rsp = (uintptr_t)ctx.Rsp;
                    uintptr_t sbase = (uintptr_t)st->vcpu_tib->StackBase;
                    uintptr_t slimit = (uintptr_t)st->vcpu_tib->StackLimit;
                    if ((rsp & 7U) == 0 && rsp >= slimit && rsp < sbase) {
                        size_t cap = in_prol
                            ? (VCPU_PROF_PROLOGUE_SCAN_WORDS * sizeof(uint64_t))
                            : sizeof(stack_snap);
                        size_t bytes = sbase - rsp;
                        if (bytes > cap) {
                            bytes = cap;
                        }
                        stack_words = bytes / sizeof(uint64_t);
                        if (stack_words > 0) {
                            memcpy(stack_snap, (const void *)rsp,
                                   stack_words * sizeof(uint64_t));
                        }
                    }
                }
            }
            ResumeThread(st->vcpu_handle);
            st->suspend_total_ticks += y2kbox_diag_clock_now() - susp_t0;
            if (ok) {
                rip = (uint64_t)ctx.Rip;
            }
        }

        if (!ok || rip == 0) {
            continue;
        }

        rip_rw = (const void *)(uintptr_t)(rip - tcg_splitwx_diff);
        if (in_code_gen_buffer(rip_rw)) {
            in_jit = 1;
            if (in_code_gen_prologue(rip_rw)) {
                in_tramp = 1;
                tramp_name = tcg_x86_trampoline_name(
                    (const void *)(uintptr_t)rip);
                if (stack_words > 0) {
                    WITH_RCU_READ_LOCK_GUARD() {
                        TranslationBlock *best_tb = NULL;
                        TranslationBlock *mid_tb = NULL;
                        TranslationBlock *entry_tb = NULL;
                        size_t wi;
                        for (wi = 0; wi < stack_words; wi++) {
                            uint64_t w = stack_snap[wi];
                            const void *w_rw = (const void *)(uintptr_t)(
                                w - tcg_splitwx_diff);
                            if (in_code_gen_buffer(w_rw) &&
                                !in_code_gen_prologue(w_rw)) {
                                TranslationBlock *tb =
                                    tcg_tb_lookup((uintptr_t)w);
                                if (tb) {
                                    uintptr_t tb_rx = (uintptr_t)tb->tc.ptr;
                                    uintptr_t w_u = (uintptr_t)w;
                                    if (w_u >= tb_rx + 5 &&
                                        w_u <= tb_rx + tb->tc.size) {
                                        const uint8_t *call_rw =
                                            (const uint8_t *)w_rw - 5;
                                        if (call_rw[0] == 0xe8) {
                                            int32_t rel;
                                            uintptr_t tgt_rx;
                                            const void *tgt_rw;
                                            memcpy(&rel, call_rw + 1,
                                                   sizeof(rel));
                                            tgt_rx = w_u + (intptr_t)rel;
                                            tgt_rw = (const void *)(
                                                tgt_rx - tcg_splitwx_diff);
                                            if (in_code_gen_prologue(tgt_rw)) {
                                                best_tb = tb;
                                                break;
                                            }
                                        }
                                    }
                                    if (w_u > tb_rx) {
                                        if (!mid_tb) {
                                            mid_tb = tb;
                                        }
                                    } else if (!entry_tb) {
                                        entry_tb = tb;
                                    }
                                }
                            }
                        }
                        if (!best_tb) {
                            best_tb = mid_tb ? mid_tb : entry_tb;
                        }
                        if (best_tb) {
                            tb_page_addr_t p0 = tb_page_addr0(best_tb);
                            tb_page_addr_t p1 = tb_page_addr1(best_tb);
                            cpl = (uint8_t)(best_tb->flags & 3U);
                            tb_pc = (uint32_t)best_tb->pc;
                            tb_cflags_val = tb_cflags(best_tb);
                            tb_size = best_tb->size;
                            tb_icount = best_tb->icount;
                            tb_phys_pc = (p0 != (tb_page_addr_t)-1)
                                             ? (uint64_t)p0
                                             : UINT64_MAX;
                            tb_cross_page =
                                (p1 != (tb_page_addr_t)-1) ? 1 : 0;
                            tb_valid = 1;
                        }
                    }
                }
            } else {
                WITH_RCU_READ_LOCK_GUARD() {
                    TranslationBlock *tb = tcg_tb_lookup((uintptr_t)rip);
                    if (tb) {
                        tb_page_addr_t p0 = tb_page_addr0(tb);
                        tb_page_addr_t p1 = tb_page_addr1(tb);
                        cpl = (uint8_t)(tb->flags & 3U);
                        tb_pc = (uint32_t)tb->pc;
                        tb_cflags_val = tb_cflags(tb);
                        tb_size = tb->size;
                        tb_icount = tb->icount;
                        tb_phys_pc = (p0 != (tb_page_addr_t)-1)
                                         ? (uint64_t)p0
                                         : UINT64_MAX;
                        tb_cross_page = (p1 != (tb_page_addr_t)-1) ? 1 : 0;
                        tb_valid = 1;
                    }
                }
            }
            if (st->cpu->cc && st->cpu->cc->get_pc) {
                guest_pc = (uint32_t)st->cpu->cc->get_pc(st->cpu);
            }
        } else if (stack_words > 0) {
            size_t wi;
            for (wi = 0; wi < stack_words; wi++) {
                uint64_t w = stack_snap[wi];
                if (vcpu_profile_addr_in_exe_exec(st, w)) {
                    caller_rip = w;
                    break;
                }
                if (in_code_gen_buffer((const void *)(uintptr_t)(
                        w - tcg_splitwx_diff))) {
                    caller_rip = w;
                    caller_in_jit = 1;
                    break;
                }
            }
            if (caller_rip == 0) {
                caller_rip = stack_snap[0];
            }
        }

        VcpuProfSample *s = &st->samples[st->sample_count++];
        s->rip = rip;
        s->caller_rip = caller_rip;
        s->tb_phys_pc = tb_phys_pc;
        s->tramp_name = tramp_name;
        s->ts_100us = ts_100us;
        s->guest_pc = guest_pc;
        s->tb_pc = tb_pc;
        s->tb_cflags = tb_cflags_val;
        s->frame = frame;
        s->async_frame = async_frame;
        s->sec = (uint16_t)sec;
        s->tb_size = tb_size;
        s->tb_icount = tb_icount;
        s->in_jit = in_jit;
        s->in_tramp = in_tramp;
        s->caller_in_jit = caller_in_jit;
        s->cpl = cpl;
        s->halted = halted;
        s->tb_valid = tb_valid;
        s->tb_cross_page = tb_cross_page;
    }

    if (period_set && end_period) {
        end_period(1);
    }
    if (h_winmm) {
        FreeLibrary(h_winmm);
    }
    rcu_unregister_thread();
    return NULL;
}

typedef struct SecSummary {
    uint32_t samples;
    uint32_t jit;
    uint32_t jit_cpl0;
    uint32_t qemu_c;
    uint32_t os_dll;
    uint32_t frame_min;
    uint32_t frame_max;
    uint32_t df;
    GHashTable *syms;
    GHashTable *jit_pcs;
} SecSummary;

static void print_top_jit_bytes_prefix(GHashTable *all_jit,
                                       const SecSummary *secs,
                                       uint32_t max_sec, size_t top_limit,
                                       const char *prefix)
{
    JitPcBucket picked[VCPU_PROF_JIT_BYTES_MAX_ENTRIES];
    size_t picked_count = 0;
    GHashTableIter iter;
    gpointer key, val;
    size_t n = g_hash_table_size(all_jit);
    size_t i;
    uint32_t sec;

    if (n > 0) {
        JitPcBucket *arr = g_new(JitPcBucket, n);
        size_t idx = 0;
        g_hash_table_iter_init(&iter, all_jit);
        while (g_hash_table_iter_next(&iter, &key, &val)) {
            arr[idx++] = *(const JitPcBucket *)val;
        }
        qsort(arr, n, sizeof(JitPcBucket), jit_bucket_cmp_desc);
        for (i = 0; i < n && i < top_limit &&
                    picked_count < VCPU_PROF_JIT_BYTES_MAX_ENTRIES; i++) {
            if (arr[i].tb_valid && arr[i].tb_phys_pc != UINT64_MAX) {
                picked[picked_count++] = arr[i];
            }
        }
        g_free(arr);
    }

    /* Also include the #1 hot PC of each second (deduplicated) for spike secs. */
    if (secs) {
        for (sec = 0; sec <= max_sec &&
                      picked_count < VCPU_PROF_JIT_BYTES_MAX_ENTRIES; sec++) {
            const JitPcBucket *best = NULL;
            bool dup = false;
            if (!secs[sec].jit_pcs || g_hash_table_size(secs[sec].jit_pcs) == 0) {
                continue;
            }
            g_hash_table_iter_init(&iter, secs[sec].jit_pcs);
            while (g_hash_table_iter_next(&iter, &key, &val)) {
                const JitPcBucket *b = val;
                if (!best || b->count > best->count) {
                    best = b;
                }
            }
            if (!best || !best->tb_valid || best->tb_phys_pc == UINT64_MAX) {
                continue;
            }
            for (i = 0; i < picked_count; i++) {
                if (picked[i].tb_phys_pc == best->tb_phys_pc) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                picked[picked_count++] = *best;
            }
        }
    }

    for (i = 0; i < picked_count; i++) {
        uint8_t raw[VCPU_PROF_JIT_CODE_BYTES];
        char hex[VCPU_PROF_JIT_CODE_BYTES * 2U + 1U];
        size_t got = vcpu_profile_read_ram_bytes(picked[i].tb_phys_pc,
                                                 raw, sizeof(raw));
        size_t j;
        static const char hex_digits[] = "0123456789abcdef";
        for (j = 0; j < got; j++) {
            hex[j * 2U] = hex_digits[raw[j] >> 4];
            hex[j * 2U + 1U] = hex_digits[raw[j] & 0x0fU];
        }
        hex[got * 2U] = '\0';
        y2kbox_diag_log_printf_guaranteed(
                "%s rank=%zu cpl=%u guest_pc=0x%08" PRIx32
                " tb_pc=0x%08" PRIx32 " phys=0x%08" PRIx64
                " tb_size=%u icount=%u cflags=0x%" PRIx32
                " len=%zu bytes=%s\n",
                prefix, i + 1, (unsigned)picked[i].cpl, picked[i].guest_pc,
                picked[i].tb_pc, picked[i].tb_phys_pc,
                (unsigned)picked[i].tb_size, (unsigned)picked[i].tb_icount,
                picked[i].tb_cflags, got, got > 0 ? hex : "none");
    }
}

static void print_top_jit_bytes(GHashTable *all_jit, const SecSummary *secs,
                                uint32_t max_sec, size_t top_limit)
{
    print_top_jit_bytes_prefix(all_jit, secs, max_sec, top_limit,
                               "Y2KBOX-PROF-JIT-BYTES");
}

static inline uint32_t vcpu_prof_sample_frame(const VcpuProfSample *s,
                                              bool use_async)
{
    return use_async ? s->async_frame : s->frame;
}

static int u32_cmp_asc(const void *a, const void *b)
{
    uint32_t ua = *(const uint32_t *)a;
    uint32_t ub = *(const uint32_t *)b;
    return (ua > ub) - (ua < ub);
}

static void vcpu_profile_report_hitch(const VcpuProfState *st,
                                      const PeSymTable *pe,
                                      const VcpuDbgHelp *dh,
                                      GHashTable *rip_cache,
                                      bool use_async_frame)
{
    uint32_t n = st->sample_count;
    uint32_t i;
    uint32_t *gaps;
    uint32_t gap_count = 0;
    uint32_t prev_f = 0;
    uint32_t prev_trans_idx = 0;
    bool have_trans = false;
    uint32_t max_gap = 0, second_gap = 0;
    uint32_t h_start = 0, h_end = 0;
    uint32_t total_frames = 0;
    const char *frame_src = use_async_frame ? "async_submit" : "present";
    double p50_ms = 0.0;

    if (n < 2) {
        return;
    }
    {
        uint32_t f0 = vcpu_prof_sample_frame(&st->samples[0], use_async_frame);
        uint32_t f1 = vcpu_prof_sample_frame(&st->samples[n - 1], use_async_frame);
        total_frames = (f1 >= f0) ? (f1 - f0) : 0;
    }

    gaps = g_new(uint32_t, n);
    prev_f = vcpu_prof_sample_frame(&st->samples[0], use_async_frame);
    for (i = 1; i < n; i++) {
        uint32_t cur_f = vcpu_prof_sample_frame(&st->samples[i], use_async_frame);
        if (cur_f > prev_f) {
            if (have_trans) {
                uint32_t t0 = st->samples[prev_trans_idx].ts_100us;
                uint32_t t1 = st->samples[i].ts_100us;
                uint32_t gap = (t1 >= t0) ? (t1 - t0) : 0;
                gaps[gap_count++] = gap;
                if (gap > max_gap) {
                    second_gap = max_gap;
                    max_gap = gap;
                    h_start = prev_trans_idx;
                    h_end = i;
                } else if (gap > second_gap) {
                    second_gap = gap;
                }
            }
            prev_trans_idx = i;
            have_trans = true;
            prev_f = cur_f;
        }
    }
    if (gap_count > 0) {
        qsort(gaps, gap_count, sizeof(uint32_t), u32_cmp_asc);
        p50_ms = (double)gaps[gap_count / 2] / 10.0;
    }
    g_free(gaps);

    if (gap_count == 0 || max_gap < VCPU_PROF_HITCH_MIN_100US ||
        h_end <= h_start) {
        y2kbox_diag_log_printf_guaranteed(
                "Y2KBOX-PROF-HITCH status=none max_gap_ms=%.1f"
                " p50_ms=%.1f frame_src=%s frames=%" PRIu32 "\n",
                (double)max_gap / 10.0, p50_ms, frame_src, total_frames);
        return;
    }

    GHashTable *h_syms = g_hash_table_new_full(g_str_hash, g_str_equal,
                                               NULL, g_free);
    GHashTable *h_os_callers = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                     NULL, g_free);
    GHashTable *h_jit = g_hash_table_new_full(g_int64_hash, g_int64_equal,
                                              NULL, g_free);
    uint32_t h_samples = 0, h_jit_cnt = 0, h_cpl0 = 0, h_cpl3 = 0;
    uint32_t h_tramp = 0, h_qemuc = 0, h_os = 0, h_halted = 0;
    uint32_t h_start_100us = st->samples[h_start].ts_100us;
    uint32_t h_end_100us = st->samples[h_end].ts_100us;

    for (i = h_start; i <= h_end; i++) {
        const VcpuProfSample *s = &st->samples[i];
        h_samples++;
        if (s->halted) {
            h_halted++;
        }
        if (s->in_jit) {
            const char *sym_name;
            const char *mod_name;
            h_jit_cnt++;
            if (s->cpl == 0) {
                h_cpl0++;
            } else {
                h_cpl3++;
            }
            if (s->in_tramp) {
                h_tramp++;
                sym_name = s->tramp_name ? s->tramp_name : "[TCG_PROLOGUE]";
                mod_name = "tcg-tramp";
            } else {
                sym_name = (s->cpl == 0) ? "[TCG_JIT_CPL0]" : "[TCG_JIT_CPL3]";
                mod_name = "tcg-jit";
            }
            sym_bucket_add(h_syms, sym_name, mod_name, 0);
            jit_bucket_add(h_jit, s);
        } else {
            uint64_t key_rip = s->rip;
            ResolvedSym *rs = g_hash_table_lookup(rip_cache, &key_rip);
            if (!rs) {
                uint64_t *k = g_new(uint64_t, 1);
                *k = key_rip;
                rs = g_new0(ResolvedSym, 1);
                resolve_host_rip(pe, dh, key_rip, rs);
                g_hash_table_insert(rip_cache, k, rs);
            }
            if (rs->is_exe) {
                h_qemuc++;
            } else {
                h_os++;
                if (s->caller_rip != 0) {
                    char call_key[VCPU_PROF_OS_CALLER_KEY_LEN];
                    if (s->caller_in_jit) {
                        snprintf(call_key, sizeof(call_key),
                                 "%.40s!%.80s<-TCG_JIT", rs->mod, rs->sym);
                    } else {
                        uint64_t key_caller = s->caller_rip;
                        ResolvedSym *crs = g_hash_table_lookup(
                            rip_cache, &key_caller);
                        if (!crs) {
                            uint64_t *ck = g_new(uint64_t, 1);
                            *ck = key_caller;
                            crs = g_new0(ResolvedSym, 1);
                            resolve_host_rip(pe, dh, key_caller, crs);
                            g_hash_table_insert(rip_cache, ck, crs);
                        }
                        if (crs->is_exe) {
                            snprintf(call_key, sizeof(call_key),
                                     "%.40s!%.80s<-%.80s",
                                     rs->mod, rs->sym, crs->sym);
                        } else {
                            snprintf(call_key, sizeof(call_key),
                                     "%.40s!%.72s<-%.40s!%.72s",
                                     rs->mod, rs->sym, crs->mod, crs->sym);
                        }
                    }
                    os_caller_bucket_add(h_os_callers, call_key);
                }
            }
            sym_bucket_add(h_syms, rs->sym, rs->mod, rs->rva);
        }
    }

    y2kbox_diag_log_printf_guaranteed(
            "Y2KBOX-PROF-HITCH gap_ms=%.1f start_ms=%.1f end_ms=%.1f"
            " sec=%u samples=%" PRIu32 " jit=%" PRIu32 "(%.1f%%)"
            " cpl0=%" PRIu32 "(%.1f%%) cpl3=%" PRIu32 "(%.1f%%)"
            " tramp=%" PRIu32 "(%.1f%%) qemu_c=%" PRIu32 "(%.1f%%)"
            " os=%" PRIu32 "(%.1f%%) halted=%" PRIu32 "(%.1f%%)"
            " frame_src=%s frames=%" PRIu32 " p50_ms=%.1f"
            " second_gap_ms=%.1f\n",
            (double)max_gap / 10.0, (double)h_start_100us / 10.0,
            (double)h_end_100us / 10.0, (unsigned)st->samples[h_start].sec,
            h_samples,
            h_jit_cnt, 100.0 * (double)h_jit_cnt / (double)h_samples,
            h_cpl0, 100.0 * (double)h_cpl0 / (double)h_samples,
            h_cpl3, 100.0 * (double)h_cpl3 / (double)h_samples,
            h_tramp, 100.0 * (double)h_tramp / (double)h_samples,
            h_qemuc, 100.0 * (double)h_qemuc / (double)h_samples,
            h_os, 100.0 * (double)h_os / (double)h_samples,
            h_halted, 100.0 * (double)h_halted / (double)h_samples,
            frame_src, total_frames, p50_ms, (double)second_gap / 10.0);

    if (st->slices && st->slice_count >= 2) {
        uint32_t s0 = 0, s1 = st->slice_count - 1;
        uint32_t exc_delta[VCPU_PROF_EXC_SLOTS];
        char exc_buf[256];
        uint32_t exc_total = 0;
        const VcpuProfSlice *a, *b;

        for (i = 0; i < st->slice_count; i++) {
            if (st->slices[i].ts_100us <= h_start_100us) {
                s0 = i;
            }
            if (st->slices[i].ts_100us >= h_end_100us) {
                s1 = i;
                break;
            }
        }
        if (s1 < s0) {
            s1 = st->slice_count - 1;
        }
        a = &st->slices[s0];
        b = &st->slices[s1];
        for (i = 0; i < VCPU_PROF_EXC_SLOTS; i++) {
            exc_delta[i] = b->exc[i] - a->exc[i];
        }
        vcpu_profile_format_exc_top(exc_delta, exc_buf, sizeof(exc_buf),
                                    &exc_total, 6);
        y2kbox_diag_log_printf_guaranteed(
                "Y2KBOX-PROF-HITCH-TCG slice_ms=%.1f..%.1f"
                " tb_gen=%" PRIu64 " tb_exec_loops=%" PRIu64
                " tb_exec_work=%" PRIu64 " cpu_exception=%" PRIu64
                " cpu_interrupt=%" PRIu64 " tlb_fill=%" PRIu64
                " mmio_bql_wait=%" PRIu64 " pio_in=%" PRIu64
                " pio_out=%" PRIu64 " xpage=%" PRIu64
                " exit_req=%" PRIu64 " unlinked=%" PRIu64
                " longjmp=%" PRIu64 " inv_reject=%" PRIu64
                " inv_lock=%" PRIu64 " inv_hit=%" PRIu64
                " smc_self=%" PRIu64 " exc_total=%" PRIu32 " exc_top=%s\n",
                (double)a->ts_100us / 10.0, (double)b->ts_100us / 10.0,
                b->tcg[0] - a->tcg[0], b->tcg[1] - a->tcg[1],
                b->tcg_exec_work - a->tcg_exec_work,
                b->tcg[2] - a->tcg[2], b->tcg[3] - a->tcg[3],
                b->tcg[4] - a->tcg[4], b->tcg[5] - a->tcg[5],
                b->tcg[6] - a->tcg[6], b->tcg[7] - a->tcg[7],
                b->tcg_exit[0] - a->tcg_exit[0],
                b->tcg_exit[1] - a->tcg_exit[1],
                b->tcg_exit[2] - a->tcg_exit[2],
                b->tcg_exit[3] - a->tcg_exit[3],
                b->tcg_exit[4] - a->tcg_exit[4],
                b->tcg_exit[5] - a->tcg_exit[5],
                b->tcg_exit[6] - a->tcg_exit[6],
                b->tcg_exit[7] - a->tcg_exit[7],
                exc_total, exc_buf);
    }

    print_top_buckets(h_syms, h_samples, "Y2KBOX-PROF-HITCH-TOP", NULL, 25);
    print_top_os_callers_prefix(h_os_callers, h_samples, h_os,
                                "Y2KBOX-PROF-HITCH-OS", 10);
    print_top_hitch_regions(h_jit, h_jit_cnt, h_samples, 15);
    print_top_jit_prefix(h_jit, h_jit_cnt, h_samples,
                         "Y2KBOX-PROF-HITCH-JIT", NULL, 15);
    print_top_jit_bytes_prefix(h_jit, NULL, 0, 10,
                               "Y2KBOX-PROF-HITCH-JIT-BYTES");

    g_hash_table_destroy(h_jit);
    g_hash_table_destroy(h_os_callers);
    g_hash_table_destroy(h_syms);
}

static void vcpu_profile_report(VcpuProfState *st)
{
    PeSymTable pe;
    VcpuDbgHelp dh;
    uint32_t i, n = st->sample_count;
    uint32_t total_jit = 0, total_jit_cpl0 = 0, total_jit_cpl3 = 0;
    uint32_t total_tramp = 0;
    uint32_t total_qemu_c = 0, total_os = 0, total_halted = 0;
    bool use_async_frame = false;
    uint32_t host_pe_symbols = 0, host_dbghelp_symbols = 0;
    uint32_t host_unresolved = 0, jit_guest_pc_zero = 0;
    uint32_t max_sec = 0;
    int64_t dur_ms = (st->stop_us > st->start_us)
                         ? (st->stop_us - st->start_us) / 1000LL
                         : 0;
    GHashTable *rip_cache = NULL;
    GHashTable *all_syms = NULL;
    GHashTable *hi_syms = NULL;
    GHashTable *lo_syms = NULL;
    GHashTable *os_callers = NULL;
    GHashTable *all_jit = NULL;
    GHashTable *lo_jit = NULL;
    SecSummary *secs = NULL;
    uint32_t hi_secs = 0, hi_frames = 0, hi_samples = 0;
    uint32_t hi_jit = 0, hi_cpl0 = 0, hi_qemuc = 0, hi_os = 0;
    uint32_t lo_secs = 0, lo_frames = 0, lo_samples = 0;
    uint32_t lo_jit_cnt = 0, lo_cpl0 = 0, lo_qemuc = 0, lo_os = 0;
    uint32_t prev_frame_max = 0;

    pe_sym_table_load(&pe, (uintptr_t)&vcpu_profile_symbol_anchor);
    vcpu_dbghelp_init(&dh);

    vcpu_profile_print_tcg_sec(st);

    if (n == 0) {
        y2kbox_diag_log_printf_guaranteed(
                "Y2KBOX-PROF-META samples=0 duration_ms=%" PRId64
                " sample_cap=%u sample_cap_hit=%u timeline_cap_secs=%u"
                " timeline_cap_hit=%u sampled_sec_max=none"
                " pe_syms=%zu self_check=%s dbghelp=%d\n",
                dur_ms, VCPU_PROF_MAX_SAMPLES, st->sample_cap_hit ? 1 : 0,
                VCPU_PROF_MAX_SECS, st->timeline_cap_hit ? 1 : 0,
                pe.count, pe.self_check, dh.ready ? 1 : 0);
        vcpu_dbghelp_fini(&dh);
        pe_sym_table_free(&pe);
        return;
    }

    for (i = 0; i < n; i++) {
        if (st->samples[i].sec > max_sec) {
            max_sec = st->samples[i].sec;
        }
    }
    if (max_sec >= VCPU_PROF_MAX_SECS) {
        max_sec = VCPU_PROF_MAX_SECS - 1;
    }

    secs = g_new0(SecSummary, max_sec + 1);
    for (i = 0; i <= max_sec; i++) {
        secs[i].frame_min = UINT32_MAX;
        secs[i].syms = g_hash_table_new_full(g_str_hash, g_str_equal,
                                             NULL, g_free);
        secs[i].jit_pcs = g_hash_table_new_full(g_int64_hash, g_int64_equal,
                                                NULL, g_free);
    }

    /* Cache resolved non-JIT RIP -> ResolvedSym (many samples hit same RIP). */
    rip_cache = g_hash_table_new_full(g_int64_hash, g_int64_equal,
                                      g_free, g_free);
    all_syms = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_free);
    hi_syms = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_free);
    lo_syms = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_free);
    os_callers = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_free);
    all_jit = g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL, g_free);
    lo_jit = g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL, g_free);

    {
        uint32_t p_delta = (st->samples[n - 1].frame >= st->samples[0].frame)
            ? (st->samples[n - 1].frame - st->samples[0].frame) : 0;
        uint32_t a_delta = (st->samples[n - 1].async_frame >= st->samples[0].async_frame)
            ? (st->samples[n - 1].async_frame - st->samples[0].async_frame) : 0;
        use_async_frame = (a_delta > p_delta);
    }

    /* First pass: compute per-second frame deltas so we know high vs low FPS. */
    for (i = 0; i < n; i++) {
        const VcpuProfSample *s = &st->samples[i];
        SecSummary *ss = &secs[s->sec];
        uint32_t sf = vcpu_prof_sample_frame(s, use_async_frame);
        if (sf < ss->frame_min) {
            ss->frame_min = sf;
        }
        if (sf > ss->frame_max) {
            ss->frame_max = sf;
        }
    }
    for (i = 0; i <= max_sec; i++) {
        if (secs[i].frame_min != UINT32_MAX) {
            uint32_t base = (i == 0) ? secs[i].frame_min : prev_frame_max;
            secs[i].df = (secs[i].frame_max >= base)
                             ? (secs[i].frame_max - base)
                             : 0;
            prev_frame_max = secs[i].frame_max;
        }
    }

    /* Second pass: resolve symbols and accumulate overall, per-sec, and phases. */
    for (i = 0; i < n; i++) {
        const VcpuProfSample *s = &st->samples[i];
        SecSummary *ss = &secs[s->sec];
        bool is_hi = (ss->df >= 5);
        bool is_lo = (ss->df <= 3);

        ss->samples++;
        if (s->halted) {
            total_halted++;
        }
        if (is_hi) {
            hi_samples++;
        } else if (is_lo) {
            lo_samples++;
        }

        if (s->in_jit) {
            const char *jit_sym;
            const char *jit_mod;
            if (s->in_tramp) {
                total_tramp++;
                jit_sym = s->tramp_name ? s->tramp_name : "[TCG_PROLOGUE]";
                jit_mod = "tcg-tramp";
            } else {
                jit_sym = (s->cpl == 0) ? "[TCG_JIT_CPL0]"
                                        : "[TCG_JIT_CPL3]";
                jit_mod = "tcg-jit";
            }
            total_jit++;
            ss->jit++;
            if (s->guest_pc == 0) {
                jit_guest_pc_zero++;
            }
            if (s->cpl == 0) {
                total_jit_cpl0++;
                ss->jit_cpl0++;
                if (is_hi) {
                    hi_cpl0++;
                } else if (is_lo) {
                    lo_cpl0++;
                }
            } else {
                total_jit_cpl3++;
            }
            if (is_hi) {
                hi_jit++;
                sym_bucket_add(hi_syms, jit_sym, jit_mod, 0);
            } else if (is_lo) {
                lo_jit_cnt++;
                sym_bucket_add(lo_syms, jit_sym, jit_mod, 0);
                jit_bucket_add(lo_jit, s);
            }
            sym_bucket_add(all_syms, jit_sym, jit_mod, 0);
            sym_bucket_add(ss->syms, jit_sym, jit_mod, 0);
            jit_bucket_add(all_jit, s);
            jit_bucket_add(ss->jit_pcs, s);
        } else {
            uint64_t key_rip = s->rip;
            ResolvedSym *rs = g_hash_table_lookup(rip_cache, &key_rip);
            if (!rs) {
                uint64_t *k = g_new(uint64_t, 1);
                *k = key_rip;
                rs = g_new0(ResolvedSym, 1);
                resolve_host_rip(&pe, &dh, key_rip, rs);
                g_hash_table_insert(rip_cache, k, rs);
            }
            if (rs->resolution_kind == 1) {
                host_pe_symbols++;
            } else if (rs->resolution_kind == 2) {
                host_dbghelp_symbols++;
            } else {
                host_unresolved++;
            }
            if (rs->is_exe) {
                total_qemu_c++;
                ss->qemu_c++;
                if (is_hi) {
                    hi_qemuc++;
                } else if (is_lo) {
                    lo_qemuc++;
                }
            } else {
                total_os++;
                ss->os_dll++;
                if (is_hi) {
                    hi_os++;
                } else if (is_lo) {
                    lo_os++;
                }
                if (s->caller_rip != 0) {
                    char call_key[VCPU_PROF_OS_CALLER_KEY_LEN];
                    if (s->caller_in_jit) {
                        snprintf(call_key, sizeof(call_key),
                                 "%.40s!%.80s<-TCG_JIT", rs->mod, rs->sym);
                    } else {
                        uint64_t key_caller = s->caller_rip;
                        ResolvedSym *crs = g_hash_table_lookup(
                            rip_cache, &key_caller);
                        if (!crs) {
                            uint64_t *ck = g_new(uint64_t, 1);
                            *ck = key_caller;
                            crs = g_new0(ResolvedSym, 1);
                            resolve_host_rip(&pe, &dh, key_caller, crs);
                            g_hash_table_insert(rip_cache, ck, crs);
                        }
                        if (crs->is_exe) {
                            snprintf(call_key, sizeof(call_key),
                                     "%.40s!%.80s<-%.80s",
                                     rs->mod, rs->sym, crs->sym);
                        } else {
                            snprintf(call_key, sizeof(call_key),
                                     "%.40s!%.72s<-%.40s!%.72s",
                                     rs->mod, rs->sym, crs->mod, crs->sym);
                        }
                    }
                    os_caller_bucket_add(os_callers, call_key);
                }
            }
            sym_bucket_add(all_syms, rs->sym, rs->mod, rs->rva);
            sym_bucket_add(ss->syms, rs->sym, rs->mod, rs->rva);
            if (is_hi) {
                sym_bucket_add(hi_syms, rs->sym, rs->mod, rs->rva);
            } else if (is_lo) {
                sym_bucket_add(lo_syms, rs->sym, rs->mod, rs->rva);
            }
        }
    }

    for (i = 0; i <= max_sec; i++) {
        if (secs[i].samples == 0) {
            continue;
        }
        if (secs[i].df >= 5) {
            hi_secs++;
            hi_frames += secs[i].df;
        } else if (secs[i].df <= 3) {
            lo_secs++;
            lo_frames += secs[i].df;
        }
    }

    y2kbox_diag_log_printf_guaranteed(
            "Y2KBOX-PROF-META samples=%" PRIu32 " duration_ms=%" PRId64
            " jit=%" PRIu32 "(%.1f%%) jit_cpl0=%" PRIu32 "(%.1f%%)"
            " jit_cpl3=%" PRIu32 "(%.1f%%) qemu_c=%" PRIu32 "(%.1f%%)"
            " os_dll=%" PRIu32 "(%.1f%%) halted=%" PRIu32 "(%.1f%%)"
            " host_pe=%" PRIu32 " host_dbghelp=%" PRIu32
            " host_unresolved=%" PRIu32 " jit_guest_pc_zero=%" PRIu32
            " sample_cap=%u sample_cap_hit=%u timeline_cap_secs=%u"
            " timeline_cap_hit=%u sampled_sec_max=%" PRIu32
            " pe_syms=%zu self_check=%s dbghelp=%d"
            " tramp=%" PRIu32 "(%.1f%%) frame_src=%s\n",
            n, dur_ms,
            total_jit, 100.0 * total_jit / n,
            total_jit_cpl0, 100.0 * total_jit_cpl0 / n,
            total_jit_cpl3, 100.0 * total_jit_cpl3 / n,
            total_qemu_c, 100.0 * total_qemu_c / n,
            total_os, 100.0 * total_os / n,
            total_halted, 100.0 * total_halted / n,
            host_pe_symbols, host_dbghelp_symbols, host_unresolved,
            jit_guest_pc_zero,
            VCPU_PROF_MAX_SAMPLES, st->sample_cap_hit ? 1 : 0,
            VCPU_PROF_MAX_SECS, st->timeline_cap_hit ? 1 : 0, max_sec,
            pe.count, pe.self_check, dh.ready ? 1 : 0,
            total_tramp, 100.0 * total_tramp / n,
            use_async_frame ? "async_submit" : "present");

    /* Per-second timeline */
    for (i = 0; i <= max_sec; i++) {
        SecSummary *ss = &secs[i];
        const SymBucket *top1 = NULL, *top2 = NULL, *top_nonjit = NULL;
        GHashTableIter iter;
        gpointer k, v;

        if (ss->samples == 0) {
            continue;
        }
        g_hash_table_iter_init(&iter, ss->syms);
        while (g_hash_table_iter_next(&iter, &k, &v)) {
            const SymBucket *b = v;
            if (!top1 || b->count > top1->count) {
                top2 = top1;
                top1 = b;
            } else if (!top2 || b->count > top2->count) {
                top2 = b;
            }
            if (strcmp(b->sym, "[TCG_JIT_CPL0]") != 0 &&
                strcmp(b->sym, "[TCG_JIT_CPL3]") != 0 &&
                (!top_nonjit || b->count > top_nonjit->count)) {
                top_nonjit = b;
            }
        }
        y2kbox_diag_log_printf_guaranteed(
                "Y2KBOX-PROF-SEC sec=%" PRIu32 " df=%" PRIu32
                " samples=%" PRIu32 " jit=%.1f%% cpl0=%.1f%% qemu_c=%.1f%%"
                " os=%.1f%% top1=%s(%.1f%%) top2=%s(%.1f%%)"
                " top_nonjit=%s(%.1f%%)\n",
                i, ss->df, ss->samples,
                100.0 * ss->jit / ss->samples,
                100.0 * ss->jit_cpl0 / ss->samples,
                100.0 * ss->qemu_c / ss->samples,
                100.0 * ss->os_dll / ss->samples,
                top1 ? top1->sym : "none",
                top1 ? (100.0 * top1->count / ss->samples) : 0.0,
                top2 ? top2->sym : "none",
                top2 ? (100.0 * top2->count / ss->samples) : 0.0,
                top_nonjit ? top_nonjit->sym : "none",
                top_nonjit ? (100.0 * top_nonjit->count / ss->samples) : 0.0);
        print_jit_sec_line(i, ss->jit, ss->jit_pcs);
    }

    /* Overall Top 30 */
    print_top_buckets(all_syms, n, "Y2KBOX-PROF-TOP", NULL, 30);

    /* Top callers for OS DLL samples (helps identify ntdll/kernel32 hotspots) */
    print_top_os_callers(os_callers, n, total_os, 15);

    /* High-FPS vs Low-FPS phase comparison */
    if (hi_samples > 0) {
        y2kbox_diag_log_printf_guaranteed(
                "Y2KBOX-PROF-PHASE phase=high_fps secs=%" PRIu32
                " frames=%" PRIu32 " samples=%" PRIu32 " jit=%.1f%%"
                " cpl0=%.1f%% qemu_c=%.1f%% os=%.1f%%\n",
                hi_secs, hi_frames, hi_samples,
                100.0 * hi_jit / hi_samples,
                100.0 * hi_cpl0 / hi_samples,
                100.0 * hi_qemuc / hi_samples,
                100.0 * hi_os / hi_samples);
        print_top_buckets(hi_syms, hi_samples, "Y2KBOX-PROF-PHASE-TOP",
                          "high_fps", 15);
    }
    if (lo_samples > 0) {
        y2kbox_diag_log_printf_guaranteed(
                "Y2KBOX-PROF-PHASE phase=low_fps secs=%" PRIu32
                " frames=%" PRIu32 " samples=%" PRIu32 " jit=%.1f%%"
                " cpl0=%.1f%% qemu_c=%.1f%% os=%.1f%%\n",
                lo_secs, lo_frames, lo_samples,
                100.0 * lo_jit_cnt / lo_samples,
                100.0 * lo_cpl0 / lo_samples,
                100.0 * lo_qemuc / lo_samples,
                100.0 * lo_os / lo_samples);
        print_top_buckets(lo_syms, lo_samples, "Y2KBOX-PROF-PHASE-TOP",
                          "low_fps", 15);
    }

    /* Hottest guest PCs when executing inside TCG JIT */
    print_top_jit(all_jit, total_jit, n, "all", 15);
    if (lo_jit_cnt > 0 && lo_samples > 0) {
        print_top_jit(lo_jit, lo_jit_cnt, lo_samples, "low_fps", 15);
    }
    print_top_jit_bytes(all_jit, secs, max_sec, 10);

    /* Isolate longest inter-frame gap (>= 80 ms) with full symbol + PC detail */
    vcpu_profile_report_hitch(st, &pe, &dh, rip_cache, use_async_frame);

    for (i = 0; i <= max_sec; i++) {
        g_hash_table_destroy(secs[i].syms);
        g_hash_table_destroy(secs[i].jit_pcs);
    }
    g_free(secs);
    g_hash_table_destroy(lo_jit);
    g_hash_table_destroy(all_jit);
    g_hash_table_destroy(os_callers);
    g_hash_table_destroy(lo_syms);
    g_hash_table_destroy(hi_syms);
    g_hash_table_destroy(all_syms);
    g_hash_table_destroy(rip_cache);
    vcpu_dbghelp_fini(&dh);
    pe_sym_table_free(&pe);
}

static bool vcpu_prof_env_flag_enabled(const char *val)
{
    if (!val || val[0] == '\0') {
        return false;
    }
    if (strcmp(val, "0") == 0 ||
        g_ascii_strcasecmp(val, "false") == 0 ||
        g_ascii_strcasecmp(val, "no") == 0 ||
        g_ascii_strcasecmp(val, "off") == 0) {
        return false;
    }
    return true;
}

static void vcpu_profile_start(void)
{
    CPUState *cpu;
    DWORD tid;
    HANDLE h;
    const char *no_hx87;
    bool hx87_off;
    bool hx87_jit_off;
    bool hx87_live_off;
    bool sse_fast_off;

    if (vcpu_prof.active) {
        return;
    }
    if (!tcg_enabled()) {
        y2kbox_diag_log_printf_guaranteed(
                "Y2KBOX-PROF-STATUS available=0 reason=not_tcg\n");
        return;
    }
    cpu = first_cpu;
    if (!cpu || !cpu->thread) {
        y2kbox_diag_log_printf_guaranteed(
                "Y2KBOX-PROF-STATUS available=0 reason=no_vcpu_thread\n");
        return;
    }
    tid = cpu->thread->tid ? (DWORD)cpu->thread->tid : (DWORD)cpu->thread_id;
    if (tid == 0) {
        y2kbox_diag_log_printf_guaranteed(
                "Y2KBOX-PROF-STATUS available=0 reason=no_thread_id\n");
        return;
    }

    h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT |
                   THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!h) {
        y2kbox_diag_log_printf_guaranteed(
                "Y2KBOX-PROF-STATUS available=0 reason=open_thread_failed"
                " winerr=%lu\n", (unsigned long)GetLastError());
        return;
    }

    memset(&vcpu_prof, 0, sizeof(vcpu_prof));
    vcpu_prof.vcpu_handle = h;
    vcpu_prof.cpu = cpu;
    vcpu_profile_init_exe_ranges(&vcpu_prof);
    vcpu_prof.vcpu_tib = vcpu_profile_query_tib(h);
    vcpu_prof.samples = g_new(VcpuProfSample, VCPU_PROF_MAX_SAMPLES);
    vcpu_prof.exc_sec = g_new0(VcpuProfExcSec, VCPU_PROF_MAX_SECS);
    vcpu_prof.slices = g_new0(VcpuProfSlice, VCPU_PROF_MAX_SLICES);
    vcpu_prof.slice_count = 0;
    vcpu_prof.next_slice_100us = 0;
    vcpu_prof.sample_count = 0;
    memset(vcpu_prof_exc_counts, 0, sizeof(vcpu_prof_exc_counts));
    qatomic_set(&vcpu_prof_exc_active, 1);
    vcpu_prof.start_us = g_get_monotonic_time();
    vcpu_profile_record_slice(&vcpu_prof, 0, true);
    vcpu_profile_fp_stats_begin(&vcpu_prof);
    qatomic_set(&vcpu_prof.running, 1);
    vcpu_prof.active = true;

    qemu_thread_create(&vcpu_prof.sampler_thread, "vcpu-prof",
                       vcpu_profile_thread_fn, &vcpu_prof,
                       QEMU_THREAD_JOINABLE);
    no_hx87 = getenv("Y2KBOX_NO_HX87");
    hx87_off = vcpu_prof_env_flag_enabled(no_hx87 != NULL
                                          ? no_hx87
                                          : getenv("XPQEMU_NO_HX87"));
    hx87_jit_off = vcpu_prof_env_flag_enabled(getenv("Y2KBOX_NO_HX87_JIT"));
    hx87_live_off = vcpu_prof_env_flag_enabled(getenv("Y2KBOX_NO_HX87_LIVE"));
    sse_fast_off = vcpu_prof_env_flag_enabled(getenv("Y2KBOX_NO_SSE_FAST"));
    y2kbox_diag_log_printf_guaranteed(
            "Y2KBOX-PROF-STATUS available=1 sampler=windows_x64_tcg"
            " hx87_fast=%d hx87_jit=%d hx87_live=%d sse_fast=%d\n",
            hx87_off ? 0 : 1,
            (hx87_off || hx87_jit_off) ? 0 : 1,
            (hx87_off || hx87_jit_off || hx87_live_off) ? 0 : 1,
            sse_fast_off ? 0 : 1);
}

static void vcpu_profile_stop(void)
{
    if (!vcpu_prof.active) {
        return;
    }
    vcpu_prof.stop_us = g_get_monotonic_time();
    qatomic_set(&vcpu_prof.running, 0);
    qatomic_set(&vcpu_prof_exc_active, 0);
    qemu_thread_join(&vcpu_prof.sampler_thread);
    if (vcpu_prof.stop_us - vcpu_prof.start_us >=
        (int64_t)VCPU_PROF_MAX_SECS * 1000000LL) {
        vcpu_prof.timeline_cap_hit = true;
    }
    {
        int64_t elapsed_us = (vcpu_prof.stop_us > vcpu_prof.start_us)
                                 ? (vcpu_prof.stop_us - vcpu_prof.start_us)
                                 : 0;
        uint32_t sec = (uint32_t)(elapsed_us / 1000000LL);
        uint32_t ts_100us = (uint32_t)MIN(elapsed_us / 100LL,
                                          (int64_t)UINT32_MAX);
        vcpu_profile_tcg_snapshot(&vcpu_prof, sec, true);
        vcpu_profile_record_slice(&vcpu_prof, ts_100us, true);
        vcpu_profile_fp_snapshot(&vcpu_prof, elapsed_us, true);
    }
    if (vcpu_prof.vcpu_handle) {
        CloseHandle(vcpu_prof.vcpu_handle);
        vcpu_prof.vcpu_handle = NULL;
    }

    y2kbox_diag_log_note_vcpu_prof(
        vcpu_prof.sample_count,
        y2kbox_diag_clock_ticks_to_ns(vcpu_prof.suspend_total_ticks));
    vcpu_profile_report(&vcpu_prof);

    g_free(vcpu_prof.slices);
    vcpu_prof.slices = NULL;
    vcpu_prof.slice_count = 0;
    g_free(vcpu_prof.exc_sec);
    vcpu_prof.exc_sec = NULL;
    g_free(vcpu_prof.samples);
    vcpu_prof.samples = NULL;
    vcpu_prof.sample_count = 0;
    vcpu_prof.active = false;
}

void vcpu_profile_register_hooks(void)
{
    qemu_perf_stats_set_vcpu_profile_hooks(vcpu_profile_start,
                                           vcpu_profile_stop);
}

#else

void vcpu_profile_record_exception(int exception_index)
{
    (void)exception_index;
}

void vcpu_profile_register_hooks(void)
{
    /* Host-side SuspendThread/GetThreadContext sampler is Windows x64 only. */
}

#endif
