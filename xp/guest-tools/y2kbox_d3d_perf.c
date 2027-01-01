/*
 * Opt-in Direct3D 8/9 frame-time telemetry probe for y2kbox_gpu.dll.
 *
 * Gating happens once per process in IDirect3D8/9::CreateDevice's parent
 * (Direct3DCreate8/9). When disabled no vtable slot is patched, so there is
 * no per-call cost. When enabled it splits RDTSC cycles per frame into total
 * (Present to Present), D3D submission (draw/state/Present calls) and Lock
 * stalls. A lazily started thread sends compact frame and observed-lock
 * summaries about every second over VMPort GuestRPC. Stage summaries split
 * inclusive API-boundary time into draw/state/texture/resource/lock/Present,
 * scene, Unlock and Reset buckets. A bounded sample ring reports frame
 * percentiles and hitch counts. Per-second guest CPU telemetry includes
 * process, system and busiest-thread utilization. Device creation parameters
 * and device-loss transitions are recorded. D3D8 slow-call traces are sampled
 * per method and capped; failures are retained. RDTSC under TCG is virtual
 * time, so cycle counts are relative measurements, not wall-clock durations.
 * The standalone telemetry test runs on the Windows CI runner.
 */

#include "y2kbox_d3d_perf.h"
#include "y2kbox_d3d8_vsconst.h"
#include <stdio.h>
#include <tlhelp32.h>

#define Y2KBOX_TELEM_FLAG_PATH "C:\\y2kbox_d3d_telemetry.txt"
#define Y2KBOX_DISCARD_PROBE_PATH "C:\\y2kbox_discard_probe.txt"
#define Y2KBOX_TELEM_GUESTINFO "info-get guestinfo.y2kbox.telemetry_enabled"
#define Y2KBOX_TELEM_INTERVAL_MS 1000
#define Y2KBOX_DISCARD_SLOW_CYCLES 1000000ull

#define Y2K_D3DPOOL_DEFAULT       0u
#define Y2K_D3DUSAGE_RENDERTARGET 0x00000001ul
#define Y2K_D3DUSAGE_DYNAMIC      0x00000200ul
#define Y2K_D3DCREATE_PURE        0x00000010ul
#define Y2K_D3DCREATE_SOFTWARE_VP 0x00000020ul
#define Y2K_D3DCREATE_HARDWARE_VP 0x00000040ul
#define Y2K_D3DCREATE_MIXED_VP    0x00000080ul
#define Y2K_D3DLOCK_NOOVERWRITE   0x00001000ul
#define Y2K_D3DLOCK_DISCARD       0x00002000ul
#define Y2K_D3DRS_SOFTWAREVERTEXPROCESSING 153u

typedef enum {
    K_TEX9, K_SURF9, K_VB9, K_IB9, K_TEX8, K_SURF8, K_VB8, K_IB8, K_COUNT
} Y2KResKind;

typedef struct {
    size_t slot;
    void *hook;
    void **orig;
} Y2KSlotPatch;

typedef struct {
    unsigned long long count;
    unsigned long long cycles;
} Y2KLockBucket;

typedef struct {
    unsigned long long calls;
    unsigned long long primitives;
} Y2KDrawBucket;

typedef struct {
    unsigned long long created;
    unsigned long long failed;
} Y2KResourceBucket;

enum { Y2K_LOCK_VB, Y2K_LOCK_IB, Y2K_LOCK_SURFACE, Y2K_LOCK_TYPES };
enum { Y2K_LOCK_DISCARD, Y2K_LOCK_NOOVERWRITE, Y2K_LOCK_BOTH,
       Y2K_LOCK_OTHER, Y2K_LOCK_FLAGS };
enum { Y2K_SUB_DRAW, Y2K_SUB_TEXTURE, Y2K_SUB_STATE, Y2K_SUB_PRESENT,
       Y2K_SUB_TYPES };
enum { Y2K_VP_INITIAL, Y2K_VP_SET, Y2K_VP_RESET, Y2K_VP_APPLY,
       Y2K_VP_PRESENT, Y2K_VP_SOURCES };
enum { Y2K_VP_OFF, Y2K_VP_ON, Y2K_VP_UNKNOWN, Y2K_VP_VALUES };
enum { Y2K_STAGE_DRAW, Y2K_STAGE_STATE, Y2K_STAGE_TEXTURE, Y2K_STAGE_RESOURCE,
       Y2K_STAGE_LOCK, Y2K_STAGE_PRESENT, Y2K_STAGE_RESET, Y2K_STAGE_BEGIN, Y2K_STAGE_END,
       Y2K_STAGE_UNLOCK, Y2K_STAGE_TYPES };
#define Y2K_FRAME_SAMPLE_CAP 128
#define Y2K_D3D8_TRACE_TRIGGER "C:\\y2kbox_d3d9_trace.txt"
#define Y2K_D3D8_TRACE_PATH "C:\\y2kbox_d3d8_trace.txt"
#define Y2K_D3D8_TRACE_MAX_BYTES (256u * 1024u)
#define Y2K_D3D8_TRACE_MAX_RECORDS 256
#define Y2K_D3D8_TRACE_SLOW_CYCLES 5000000ull
#define Y2K_D3D8_MODULE_MAP_MAX_BYTES (64u * 1024u)
#define Y2K_D3D8_MODULE_MAP_MAX_COUNT 128u

static volatile LONG g_enabled_state = 0; /* 0 = unchecked, 1 = off, 2 = on */

static volatile LONG g_stat_lock = 0;
static unsigned long long g_frames, g_frame_sum, g_frame_max;
static unsigned long long g_submit_sum, g_present_sum, g_lock_sum;
static unsigned long long g_draws, g_locks;
/* Present clocks are stored per API with the bounded frame sample ring. */
/* Counts every observed hook call, independent of the lossy resource table. */
static Y2KLockBucket g_lock_breakdown[2][Y2K_LOCK_TYPES][Y2K_LOCK_FLAGS];
static Y2KLockBucket g_submit_breakdown[2][Y2K_SUB_TYPES];
static unsigned long long g_vp_samples[Y2K_VP_SOURCES][Y2K_VP_VALUES];
static Y2KLockBucket g_stage[2][Y2K_STAGE_TYPES];
static Y2KDrawBucket g_draw_primitive[2][7];
static Y2KResourceBucket g_resource_stats[2][4];
static unsigned long long g_frame_samples[2][Y2K_FRAME_SAMPLE_CAP];
static unsigned g_frame_sample_count[2], g_frame_sample_next[2];
static unsigned long long g_last_present_t0[2];
static unsigned long long g_ddraw_frame_samples[Y2K_FRAME_SAMPLE_CAP];
static unsigned g_ddraw_frame_sample_count, g_ddraw_frame_sample_next;
static unsigned long long g_ddraw_last_present_t0;
static volatile LONG g_ddraw_present_sequence;
static volatile LONG g_ddraw_init_records;
static volatile LONG g_d3d_device_created;
static volatile LONG g_d3d8_trace_state, g_d3d8_trace_records;
static volatile LONG g_d3d8_trace_last_bucket[32];
static volatile LONG g_d3d8_module_map_state;
static volatile LONG g_d3d8_umod_lock;
static volatile LONG g_d3d8_umod_init_done;
static volatile LONG g_d3d8_umod_runtime_done;
static volatile LONG g_d3d8_umod_hitch_done;
static volatile LONG g_d3d8_umod_last_file_status;
static volatile LONG g_d3d8_umod_rpci_runtime_state;
static volatile LONG g_d3d8_umod_rpci_hitch_pending;
static DWORD g_d3d8_umod_rpci_last_hitch_tick;
static uintptr_t g_d3d8_umod_seen_bases[Y2K_D3D8_MODULE_MAP_MAX_COUNT];
static ULONG g_d3d8_umod_seen_count;
static volatile LONG g_d3d8_trace_only;
/* Bounded D3D8 shader/material/caps diagnostics (active only when trace file exists). */
#define Y2K_D3D8_VSCONST_RANGE_CAP 16u
static volatile LONG g_d3d8_setmat_calls;
static volatile LONG g_d3d8_setmat_nz;
static volatile LONG g_d3d8_setmat_fail;
static volatile LONG g_d3d8_setmat_logged;
static volatile LONG g_d3d8_createvs_calls;
static volatile LONG g_d3d8_createvs_logged;
static volatile LONG g_d3d8_last_vs_handle;
static volatile LONG g_d3d8_vsconst_calls;
static volatile LONG g_d3d8_vsconst_fail;
static volatile LONG g_d3d8_vsconst_mat_calls;
static volatile LONG g_d3d8_vsconst_mat_nz;
static volatile LONG g_d3d8_vsconst_logged;
static volatile LONG g_d3d8_vsconst_nz_logged;
static volatile LONG g_d3d8_vsconst_fail_logged;
static volatile LONG g_d3d8_apply_sb_calls;
static volatile LONG g_d3d8_caps_logged;
static void *volatile g_d3d8_init_vtbl;
static volatile LONG g_d3d8_vtbl_drift_logged;
static volatile LONG g_d3d8_vsconst_ranges[Y2K_D3D8_VSCONST_RANGE_CAP];

typedef struct {
    float diffuse[4];
    float ambient[4];
    float specular[4];
    float emissive[4];
    float power;
} Y2KD3DMaterial8;

typedef struct {
    DWORD device_type;
    UINT adapter_ordinal;
    DWORD caps;
    DWORD caps2;
    DWORD caps3;
    DWORD presentation_intervals;
    DWORD cursor_caps;
    DWORD dev_caps;
    DWORD primitive_misc_caps;
    DWORD raster_caps;
    DWORD z_cmp_caps;
    DWORD src_blend_caps;
    DWORD dest_blend_caps;
    DWORD alpha_cmp_caps;
    DWORD shade_caps;
    DWORD texture_caps;
    DWORD texture_filter_caps;
    DWORD cube_texture_filter_caps;
    DWORD volume_texture_filter_caps;
    DWORD texture_address_caps;
    DWORD volume_texture_address_caps;
    DWORD line_caps;
    DWORD max_texture_width;
    DWORD max_texture_height;
    DWORD max_volume_extent;
    DWORD max_texture_repeat;
    DWORD max_texture_aspect_ratio;
    DWORD max_anisotropy;
    float max_vertex_w;
    float guard_band_left;
    float guard_band_top;
    float guard_band_right;
    float guard_band_bottom;
    float extents_adjust;
    DWORD stencil_caps;
    DWORD fvf_caps;
    DWORD texture_op_caps;
    DWORD max_texture_blend_stages;
    DWORD max_simultaneous_textures;
    DWORD vertex_processing_caps;
    DWORD max_active_lights;
    DWORD max_user_clip_planes;
    DWORD max_vertex_blend_matrices;
    DWORD max_vertex_blend_matrix_index;
    float max_point_size;
    DWORD max_primitive_count;
    DWORD max_vertex_index;
    DWORD max_streams;
    DWORD max_stream_stride;
    DWORD vertex_shader_version;
    DWORD max_vertex_shader_const;
    DWORD pixel_shader_version;
    float max_pixel_shader_value;
} Y2KD3DCaps8;

typedef char y2k_d3dmat8_size_check[(sizeof(Y2KD3DMaterial8) == 68) ? 1 : -1];
typedef char y2k_d3dcaps8_size_check[(sizeof(Y2KD3DCaps8) == 212) ? 1 : -1];

typedef struct {
    unsigned decl_dwords;
    unsigned const_ops;
    unsigned first_const_addr;
    unsigned first_const_cnt;
    int has_first_const;
    float first_const_vec[4];
} Y2KD3D8DeclSummary;
static volatile LONG g_exe_name_captured;
static void capture_exe_name(void);

static volatile LONG g_flusher_started = 0;
static volatile LONG g_discard_probe_enabled = 0;
static volatile LONG g_discard_probe_busy = 0;
static volatile LONG g_discard_probe_last_tick = 0;
static volatile LONG g_discard_probe_sequence = 0;
static const char *g_api = "d3d9";
static volatile DWORD g_behavior = 0;
static char g_exe_name[16] = "?";
static unsigned long long g_process_start_time;
static volatile LONG g_present_sequence[2];
static volatile LONG g_device_last_coop_hr[2];
static DWORD g_flusher_thread_id;
#define Y2K_THREAD_SAMPLE_CAP 128
typedef struct {
    DWORD tid;
    unsigned long long created;
    unsigned long long cpu;
    unsigned long long kernel_cpu;
    unsigned long long user_cpu;
} Y2KThreadSample;
static Y2KThreadSample g_thread_samples[Y2K_THREAD_SAMPLE_CAP];
static unsigned long long g_process_cpu_previous;
static unsigned long long g_process_kernel_cpu_previous;
static unsigned long long g_process_user_cpu_previous;
static int g_process_cpu_valid;
static unsigned long long g_system_total_previous, g_system_idle_previous;
static unsigned long long g_system_kernel_previous, g_system_user_previous;
static int g_system_cpu_valid;

static unsigned long long filetime_value(const FILETIME *ft)
{
    return ((unsigned long long)ft->dwHighDateTime << 32) | ft->dwLowDateTime;
}

/* FILETIME deltas are 100 ns units; 1000 means one fully busy vCPU. */
static unsigned long cpu_delta_x10(unsigned long long current,
                                   unsigned long long previous,
                                   DWORD elapsed_ms)
{
    if (!elapsed_ms || current < previous) {
        return 0;
    }
    return (unsigned long)((current - previous) /
                           ((unsigned long long)elapsed_ms * 10ull));
}

/* One sample per second. CPU values are tenths of one guest vCPU (1000 = 100%). */
static void report_guest_cpu(DWORD elapsed_ms)
{
    FILETIME created, exited, kernel, user;
    unsigned long long process_cpu = 0;
    unsigned long process_x10 = 0, process_kernel_x10 = 0, process_user_x10 = 0;
    unsigned process_valid = 0, system_valid = 0, thread_count = 0, thread_scan = 0;
    unsigned long system_x10 = 0, system_kernel_x10 = 0, system_user_x10 = 0;
    DWORD top_tid[3] = {0, 0, 0};
    unsigned long top_x10[3] = {0, 0, 0};
    DWORD top_kernel_tid = 0, top_user_tid = 0;
    unsigned long top_kernel_x10 = 0, top_user_x10 = 0;
    HANDLE snapshot;
    THREADENTRY32 entry;
    char cmd[320], reply[64];
    int n;

    {
        FILETIME idle_time, kernel_time, user_time;
        BOOL have_times = FALSE;
        /* XP lacks GetSystemTimes; use its ntdll processor counters first. */
        typedef struct {
            LARGE_INTEGER IdleTime, KernelTime, UserTime, DpcTime, InterruptTime;
            ULONG InterruptCount;
        } Y2KProcessorPerformanceInformation;
        typedef LONG (NTAPI *Y2KNtQuerySystemInformationFn)(ULONG, PVOID, ULONG, PULONG);
        HMODULE ntdll = GetModuleHandleA("ntdll.dll");
        Y2KNtQuerySystemInformationFn query = ntdll ?
            (Y2KNtQuerySystemInformationFn)GetProcAddress(ntdll, "NtQuerySystemInformation") : NULL;
        if (query) {
            Y2KProcessorPerformanceInformation info;
            if (query(8 /* SystemProcessorPerformanceInformation */, &info, sizeof(info), NULL) >= 0) {
                ULARGE_INTEGER value;
                value.QuadPart = (unsigned long long)info.IdleTime.QuadPart;
                idle_time.dwLowDateTime = value.LowPart; idle_time.dwHighDateTime = value.HighPart;
                value.QuadPart = (unsigned long long)info.KernelTime.QuadPart;
                kernel_time.dwLowDateTime = value.LowPart; kernel_time.dwHighDateTime = value.HighPart;
                value.QuadPart = (unsigned long long)info.UserTime.QuadPart;
                user_time.dwLowDateTime = value.LowPart; user_time.dwHighDateTime = value.HighPart;
                have_times = TRUE;
            }
        }
        if (!have_times) {
            typedef BOOL (WINAPI *Y2KGetSystemTimesFn)(LPFILETIME, LPFILETIME, LPFILETIME);
            HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
            Y2KGetSystemTimesFn get_system_times = kernel32 ?
                (Y2KGetSystemTimesFn)GetProcAddress(kernel32, "GetSystemTimes") : NULL;
            if (get_system_times) have_times = get_system_times(&idle_time, &kernel_time, &user_time);
        }
        if (have_times) {
            unsigned long long idle = filetime_value(&idle_time);
            unsigned long long kernel_total = filetime_value(&kernel_time);
            unsigned long long user_total = filetime_value(&user_time);
            unsigned long long total = kernel_total + user_total;
            if (g_system_cpu_valid && elapsed_ms && total >= g_system_total_previous &&
                idle >= g_system_idle_previous &&
                kernel_total >= g_system_kernel_previous &&
                user_total >= g_system_user_previous &&
                total - g_system_total_previous >= idle - g_system_idle_previous &&
                kernel_total - g_system_kernel_previous >= idle - g_system_idle_previous) {
                unsigned long long idle_delta = idle - g_system_idle_previous;
                unsigned long long kernel_delta = kernel_total - g_system_kernel_previous;
                unsigned long long user_delta = user_total - g_system_user_previous;
                unsigned long long divisor = (unsigned long long)elapsed_ms * 10ull;
                system_x10 = (unsigned long)(((total - g_system_total_previous) -
                    idle_delta) / divisor);
                system_kernel_x10 = (unsigned long)((kernel_delta - idle_delta) / divisor);
                system_user_x10 = (unsigned long)(user_delta / divisor);
                system_valid = 1;
            }
            g_system_total_previous = total;
            g_system_idle_previous = idle;
            g_system_kernel_previous = kernel_total;
            g_system_user_previous = user_total;
            g_system_cpu_valid = 1;
        }
    }

    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        unsigned long long process_kernel = filetime_value(&kernel);
        unsigned long long process_user = filetime_value(&user);
        process_cpu = process_kernel + process_user;
        if (g_process_cpu_valid && elapsed_ms != 0 &&
            process_cpu >= g_process_cpu_previous &&
            process_kernel >= g_process_kernel_cpu_previous &&
            process_user >= g_process_user_cpu_previous) {
            process_x10 = cpu_delta_x10(process_cpu, g_process_cpu_previous, elapsed_ms);
            process_kernel_x10 = cpu_delta_x10(process_kernel, g_process_kernel_cpu_previous, elapsed_ms);
            process_user_x10 = cpu_delta_x10(process_user, g_process_user_cpu_previous, elapsed_ms);
            process_valid = 1;
        }
        g_process_cpu_previous = process_cpu;
        g_process_kernel_cpu_previous = process_kernel;
        g_process_user_cpu_previous = process_user;
        g_process_cpu_valid = 1;
    }

    snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        thread_scan = 1;
        entry.dwSize = sizeof(entry);
        if (Thread32First(snapshot, &entry)) {
            do {
                if (entry.th32OwnerProcessID == GetCurrentProcessId()) {
                    HANDLE thread;
                    FILETIME tc, te, tk, tu;
                    unsigned long long born, cpu, kernel_cpu, user_cpu;
                    unsigned slot;
                    if (entry.th32ThreadID == g_flusher_thread_id) continue;
                    thread_count++;
                    thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, entry.th32ThreadID);
                    if (!thread) continue;
                    if (GetThreadTimes(thread, &tc, &te, &tk, &tu)) {
                        unsigned j;
                        unsigned long kernel_pct_x10 = 0, user_pct_x10 = 0;
                        born = filetime_value(&tc);
                        kernel_cpu = filetime_value(&tk);
                        user_cpu = filetime_value(&tu);
                        cpu = kernel_cpu + user_cpu;
                        slot = entry.th32ThreadID % Y2K_THREAD_SAMPLE_CAP;
                        if (elapsed_ms && g_thread_samples[slot].tid == entry.th32ThreadID &&
                            g_thread_samples[slot].created == born &&
                            cpu >= g_thread_samples[slot].cpu &&
                            kernel_cpu >= g_thread_samples[slot].kernel_cpu &&
                            user_cpu >= g_thread_samples[slot].user_cpu) {
                            unsigned long pct_x10 = cpu_delta_x10(cpu, g_thread_samples[slot].cpu, elapsed_ms);
                            kernel_pct_x10 = cpu_delta_x10(kernel_cpu, g_thread_samples[slot].kernel_cpu, elapsed_ms);
                            user_pct_x10 = cpu_delta_x10(user_cpu, g_thread_samples[slot].user_cpu, elapsed_ms);
                            for (j = 0; j < 3; j++) {
                                if (pct_x10 > top_x10[j]) {
                                    unsigned k;
                                    for (k = 2; k > j; k--) {
                                        top_x10[k] = top_x10[k - 1];
                                        top_tid[k] = top_tid[k - 1];
                                    }
                                    top_x10[j] = pct_x10;
                                    top_tid[j] = entry.th32ThreadID;
                                    break;
                                }
                            }
                            if (kernel_pct_x10 > top_kernel_x10) {
                                top_kernel_x10 = kernel_pct_x10;
                                top_kernel_tid = entry.th32ThreadID;
                            }
                            if (user_pct_x10 > top_user_x10) {
                                top_user_x10 = user_pct_x10;
                                top_user_tid = entry.th32ThreadID;
                            }
                        }
                        g_thread_samples[slot].tid = entry.th32ThreadID;
                        g_thread_samples[slot].created = born;
                        g_thread_samples[slot].cpu = cpu;
                        g_thread_samples[slot].kernel_cpu = kernel_cpu;
                        g_thread_samples[slot].user_cpu = user_cpu;
                    }
                    CloseHandle(thread);
                }
            } while (Thread32Next(snapshot, &entry));
        }
        CloseHandle(snapshot);
    }

    n = snprintf(cmd, sizeof(cmd),
        "log y2kbox-telem-cpu pid=%lu born=%llu exe=%s ms=%lu valid=%u process_x10=%lu system_valid=%u system_x10=%lu "
        "threads=%u scan=%u seq8=%lu seq9=%lu top1=%lu:%lu top2=%lu:%lu top3=%lu:%lu",
        (unsigned long)GetCurrentProcessId(), g_process_start_time, g_exe_name,
        (unsigned long)elapsed_ms, process_valid, process_x10, system_valid, system_x10, thread_count, thread_scan,
        (unsigned long)InterlockedCompareExchange(&g_present_sequence[0], 0, 0),
        (unsigned long)InterlockedCompareExchange(&g_present_sequence[1], 0, 0),
        (unsigned long)top_tid[0], top_x10[0], (unsigned long)top_tid[1], top_x10[1],
        (unsigned long)top_tid[2], top_x10[2]);
    if (n > 0 && (size_t)n < sizeof(cmd)) {
        y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
    }

    /* Keep the original compact CPU record stable; send the split breakdown
     * separately so the RPCI 320-byte command limit cannot truncate it. */
    n = snprintf(cmd, sizeof(cmd),
        "log y2kbox-telem-cpu-detail pid=%lu born=%llu exe=%s ms=%lu valid=%u "
        "pk=%lu pu=%lu system_valid=%u sk=%lu su=%lu "
        "topk=%lu:%lu topu=%lu:%lu scan=%u",
        (unsigned long)GetCurrentProcessId(), g_process_start_time, g_exe_name,
        (unsigned long)elapsed_ms, process_valid, process_kernel_x10,
        process_user_x10, system_valid, system_kernel_x10, system_user_x10,
        (unsigned long)top_kernel_tid, top_kernel_x10,
        (unsigned long)top_user_tid, top_user_x10, thread_scan);
    if (n > 0 && (size_t)n < sizeof(cmd)) {
        y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
    }
}

static void report_device_event(unsigned api, const char *event, HRESULT hr)
{
    char cmd[256], reply[64];
    int n;
    /*
     * Cooperative-level transitions are de-duplicated independently from
     * Reset results. Reset is an operation outcome, not a device-state
     * sample, and must not suppress the next TestCooperativeLevel event.
     */
    if (event[0] != 'r' &&
        InterlockedExchange(&g_device_last_coop_hr[api], (LONG)hr) == (LONG)hr) {
        return;
    }
    n = snprintf(cmd, sizeof(cmd),
        "log y2kbox-telem-device pid=%lu born=%llu exe=%s api=%u event=%s hr=0x%08lx seq=%lu",
        (unsigned long)GetCurrentProcessId(), g_process_start_time, g_exe_name, api + 8,
        event, (unsigned long)(DWORD)hr,
        (unsigned long)InterlockedCompareExchange(&g_present_sequence[api], 0, 0));
    if (n > 0 && (size_t)n < sizeof(cmd)) y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
}

/*
 * Lock classification is deliberately simple: resources created in
 * D3DPOOL_DEFAULT, as render targets, or with D3DUSAGE_DYNAMIC are recorded
 * in a small direct-mapped pointer table (collisions simply evict). Lock time
 * is only counted for pointers present in the table. Texture sub-surfaces
 * obtained via GetSurfaceLevel/GetBackBuffer are not tracked.
 */
#define Y2K_RES_TABLE_SIZE 512
static void *volatile g_res_table[Y2K_RES_TABLE_SIZE];

static inline unsigned long long y2k_rdtsc(void)
{
    unsigned long long t;
    __asm__ __volatile__("rdtsc" : "=A"(t));
    return t;
}

static void stat_lock(void)
{
    while (InterlockedExchange(&g_stat_lock, 1) != 0) {
        Sleep(0);
    }
}

static void stat_unlock(void)
{
    InterlockedExchange(&g_stat_lock, 0);
}

/* Sparse, guest-file-only D3D8 trace: failed/slow calls, with hard caps. */
static int d3d8_trace_enabled(void)
{
    LONG state = InterlockedCompareExchange(&g_d3d8_trace_state, 0, 0);
    if (state == 0) {
        DWORD attrs = GetFileAttributesA(Y2K_D3D8_TRACE_TRIGGER);
        state = (attrs != INVALID_FILE_ATTRIBUTES &&
                 !(attrs & FILE_ATTRIBUTE_DIRECTORY)) ? 2 : 1;
        InterlockedExchange(&g_d3d8_trace_state, state);
    }
    if (state == 2) {
        capture_exe_name();
    }
    return state == 2;
}

/*
 * Append a bounded block to the shared D3D8 trace. AppInit_DLLs loads this
 * probe into many processes, so a zero-wait named mutex protects the shared
 * file cap without stalling a game's render thread.
 */
static DWORD append_d3d8_trace_data_status(const char *data, DWORD bytes)
{
    HANDLE file, mutex;
    DWORD size, written = 0, wait_result, status = 0;

    if (!data || !bytes) {
        return 0xE0000003u;
    }
    mutex = CreateMutexA(NULL, FALSE, "Y2KBox.D3D8Trace.v1");
    if (!mutex) {
        status = GetLastError();
        return status ? status : 0xE0000004u;
    }
    wait_result = WaitForSingleObject(mutex, 0);
    if (wait_result != WAIT_OBJECT_0 && wait_result != WAIT_ABANDONED) {
        CloseHandle(mutex);
        return 0xE0000001u;
    }
    file = CreateFileA(Y2K_D3D8_TRACE_PATH, FILE_APPEND_DATA,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        size = GetFileSize(file, NULL);
        if (size == INVALID_FILE_SIZE) {
            status = GetLastError();
            if (!status) {
                status = 0xE0000005u;
            }
        } else if (size <= Y2K_D3D8_TRACE_MAX_BYTES &&
                   bytes <= Y2K_D3D8_TRACE_MAX_BYTES - size) {
            if (!WriteFile(file, data, bytes, &written, NULL) ||
                written != bytes) {
                status = GetLastError();
                if (!status) {
                    status = 0xE0000006u;
                }
            }
        } else {
            status = 0xE0000002u;
        }
        CloseHandle(file);
    } else {
        status = GetLastError();
        if (!status) {
            status = 0xE0000007u;
        }
    }
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return status;
}

static void append_d3d8_trace_data(const char *data, DWORD bytes)
{
    (void)append_d3d8_trace_data_status(data, bytes);
}

/*
 * Best-effort, read-only XP kernel module inventory. SystemModuleInformation
 * is an NT native information class rather than a documented Win32 API, so
 * failure is reported and never affects telemetry or rendering. This queries
 * the OS-maintained module list; it does not scan or read arbitrary guest
 * memory. The bounded base/size records let a reviewer map TCG guest PCs from
 * Y2KBOX-PROF-JIT to modules such as win32k.sys or vmx_fb.sys.
 */
typedef struct {
    HANDLE Section;
    PVOID MappedBase;
    PVOID ImageBase;
    ULONG ImageSize;
    ULONG Flags;
    USHORT LoadOrderIndex;
    USHORT InitOrderIndex;
    USHORT LoadCount;
    USHORT OffsetToFileName;
    UCHAR FullPathName[256];
} Y2KRtlProcessModuleInformation;

typedef struct {
    ULONG NumberOfModules;
    Y2KRtlProcessModuleInformation Modules[1];
} Y2KRtlProcessModules;

typedef LONG (NTAPI *Y2KNtQuerySystemInformationFn)(
    ULONG, PVOID, ULONG, PULONG);

static void trace_d3d8_kernel_module_map(void)
{
    HMODULE ntdll;
    Y2KNtQuerySystemInformationFn query;
    ULONG needed = 0, returned = 0;
    LONG status = (LONG)0xC0000002L; /* STATUS_NOT_IMPLEMENTED */
    BYTE *raw = NULL;
    char *block = NULL;
    size_t used = 0;
    ULONG i, count, emitted = 0;
    int n;

    if (InterlockedCompareExchange(&g_d3d8_module_map_state, 1, 0) != 0) {
        return;
    }

    ntdll = GetModuleHandleA("ntdll.dll");
    query = ntdll ? (Y2KNtQuerySystemInformationFn)(void *)GetProcAddress(
        ntdll, "NtQuerySystemInformation") : NULL;
    if (!query) {
        goto unavailable;
    }

    status = query(11 /* SystemModuleInformation */, NULL, 0, &needed);
    if (needed < sizeof(ULONG) ||
        needed > Y2K_D3D8_MODULE_MAP_MAX_BYTES) {
        goto unavailable;
    }
    raw = (BYTE *)HeapAlloc(GetProcessHeap(), 0, needed);
    if (!raw) {
        goto unavailable;
    }
    status = query(11 /* SystemModuleInformation */, raw, needed, &returned);
    if (status < 0) {
        goto unavailable;
    }

    block = (char *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 32768u);
    if (!block) {
        goto unavailable;
    }
    {
        Y2KRtlProcessModules *modules = (Y2KRtlProcessModules *)raw;
        size_t available = (needed - sizeof(ULONG)) /
                           sizeof(Y2KRtlProcessModuleInformation);
        count = modules->NumberOfModules;
        if (count > available) {
            count = (ULONG)available;
        }
        if (count > Y2K_D3D8_MODULE_MAP_MAX_COUNT) {
            count = Y2K_D3D8_MODULE_MAP_MAX_COUNT;
        }
        for (i = 0; i < count; i++) {
            Y2KRtlProcessModuleInformation *m = &modules->Modules[i];
            char name[64];
            if (!m->ImageBase || !m->ImageSize) {
                continue;
            }
            const char *source = (const char *)m->FullPathName;
            size_t offset = m->OffsetToFileName;
            if (offset < sizeof(m->FullPathName)) {
                source += offset;
            }
            {
                size_t name_len = 0;
                while (name_len < sizeof(name) - 1u &&
                       name_len + (size_t)(source - (const char *)m->FullPathName) <
                           sizeof(m->FullPathName) &&
                       source[name_len] != '\0') {
                    name_len++;
                }
                memcpy(name, source, name_len);
                name[name_len] = '\0';
            }
            n = snprintf(block + used, 32768u - used,
                "[pid=%lu born=%llu exe=%s] kmod base=0x%08lx size=0x%08lx name=%s\r\n",
                (unsigned long)GetCurrentProcessId(), g_process_start_time,
                g_exe_name, (unsigned long)(uintptr_t)m->ImageBase,
                (unsigned long)m->ImageSize, name);
            if (n <= 0 || (size_t)n >= 32768u - used) {
                break;
            }
            used += (size_t)n;
            emitted++;
        }
        n = snprintf(block + used, 32768u - used,
            "[pid=%lu born=%llu exe=%s] kmod-map count=%lu emitted=%lu truncated=%u status=0x%08lx\r\n",
            (unsigned long)GetCurrentProcessId(), g_process_start_time,
            g_exe_name, (unsigned long)modules->NumberOfModules,
            (unsigned long)emitted,
            modules->NumberOfModules > emitted ? 1u : 0u,
            (unsigned long)status);
        if (n > 0 && (size_t)n < 32768u - used) {
            used += (size_t)n;
        }
    }
    if (used > 0) {
        append_d3d8_trace_data(block, (DWORD)used);
    }
    HeapFree(GetProcessHeap(), 0, block);
    HeapFree(GetProcessHeap(), 0, raw);
    InterlockedExchange(&g_d3d8_module_map_state, 2);
    return;

unavailable:
    if (raw) {
        HeapFree(GetProcessHeap(), 0, raw);
    }
    if (block) {
        HeapFree(GetProcessHeap(), 0, block);
    }
    {
        char line[256];
        n = snprintf(line, sizeof(line),
            "[pid=%lu born=%llu exe=%s] kmod-map status=unavailable ntstatus=0x%08lx required=%lu\r\n",
            (unsigned long)GetCurrentProcessId(), g_process_start_time,
            g_exe_name, (unsigned long)status, (unsigned long)needed);
        if (n > 0 && (size_t)n < sizeof(line)) {
            append_d3d8_trace_data(line, (DWORD)n);
        }
    }
    InterlockedExchange(&g_d3d8_module_map_state, 2);
}

/*
 * Best-effort, read-only user-mode module inventory for the current process
 * via Toolhelp32 (CreateToolhelp32Snapshot + Module32First/Module32Next).
 * Deduplicated by base address so an initial pass at device creation and one
 * in-game refresh record late-loaded DLLs without duplicating entries, letting
 * Y2KBOX-PROF-JIT CPL3 guest PCs map directly to user DLLs (or prove they
 * execute from non-module allocations).
 */
static int trace_d3d8_user_module_map(const char *tag)
{
    HANDLE snap;
    MODULEENTRY32 me;
    char *block = NULL;
    size_t used = 0;
    ULONG total = 0, emitted = 0, saved_seen;
    unsigned truncated = 0;
    DWORD status = 0;
    int n;

    while (InterlockedExchange(&g_d3d8_umod_lock, 1) != 0) {
        Sleep(0);
    }

    snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        char line[256];
        n = snprintf(line, sizeof(line),
            "[pid=%lu born=%llu exe=%s] umod-map tag=%s status=unavailable winerr=%lu\r\n",
            (unsigned long)GetCurrentProcessId(), g_process_start_time,
            g_exe_name, tag ? tag : "init", (unsigned long)err);
        if (n > 0 && (size_t)n < sizeof(line)) {
            status = append_d3d8_trace_data_status(line, (DWORD)n);
        }
        InterlockedExchange(&g_d3d8_umod_lock, 0);
        return status != 0xE0000001u;
    }

    block = (char *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 16384u);
    if (!block) {
        CloseHandle(snap);
        InterlockedExchange(&g_d3d8_umod_lock, 0);
        return 1;
    }

    saved_seen = g_d3d8_umod_seen_count;
    memset(&me, 0, sizeof(me));
    me.dwSize = sizeof(me);
    if (Module32First(snap, &me)) {
        do {
            uintptr_t base = (uintptr_t)me.modBaseAddr;
            ULONG idx;
            int seen = 0;
            char name[64];
            size_t name_len = 0;

            if (!base || !me.modBaseSize) {
                continue;
            }
            total++;
            for (idx = 0; idx < g_d3d8_umod_seen_count; idx++) {
                if (g_d3d8_umod_seen_bases[idx] == base) {
                    seen = 1;
                    break;
                }
            }
            if (seen) {
                continue;
            }
            if (g_d3d8_umod_seen_count >= Y2K_D3D8_MODULE_MAP_MAX_COUNT) {
                truncated = 1u;
                continue;
            }
            while (name_len < sizeof(name) - 1u &&
                   name_len < sizeof(me.szModule) &&
                   me.szModule[name_len] != '\0') {
                name[name_len] = me.szModule[name_len];
                name_len++;
            }
            name[name_len] = '\0';
            if (used + 160u >= 16384u) {
                truncated = 1u;
                break;
            }
            n = snprintf(block + used, 16384u - used,
                "[pid=%lu born=%llu exe=%s] umod base=0x%08lx size=0x%08lx name=%s\r\n",
                (unsigned long)GetCurrentProcessId(), g_process_start_time,
                g_exe_name, (unsigned long)base,
                (unsigned long)me.modBaseSize, name);
            if (n <= 0 || (size_t)n >= 16384u - used) {
                truncated = 1u;
                break;
            }
            g_d3d8_umod_seen_bases[g_d3d8_umod_seen_count++] = base;
            used += (size_t)n;
            emitted++;
        } while (Module32Next(snap, &me));
    }
    CloseHandle(snap);

    if (used < 16384u) {
        n = snprintf(block + used, 16384u - used,
            "[pid=%lu born=%llu exe=%s] umod-map tag=%s total=%lu emitted=%lu truncated=%u status=ok\r\n",
            (unsigned long)GetCurrentProcessId(), g_process_start_time,
            g_exe_name, tag ? tag : "init", (unsigned long)total,
            (unsigned long)emitted, truncated);
        if (n > 0 && (size_t)n < 16384u - used) {
            used += (size_t)n;
        }
    }
    if (used > 0) {
        status = append_d3d8_trace_data_status(block, (DWORD)used);
        InterlockedExchange(&g_d3d8_umod_last_file_status, (LONG)status);
        if (status == 0xE0000001u) {
            /* Trace mutex was transiently busy; restore seen-set so caller may retry. */
            g_d3d8_umod_seen_count = saved_seen;
        }
    }
    HeapFree(GetProcessHeap(), 0, block);
    InterlockedExchange(&g_d3d8_umod_lock, 0);
    return status != 0xE0000001u;
}

/*
 * Emit a bounded, read-only user-mode module inventory over VMPort RPCI so
 * host diagnostic captures (.log.gz) always contain live late-loaded DLL
 * mappings during a hitch without depending on guest trace file appends.
 */
static void report_d3d8_user_modules_rpci(const char *tag, LONG sequence)
{
    HANDLE snap;
    MODULEENTRY32 me;
    char cmd[320];
    char reply[64];
    ULONG total = 0, emitted = 0;
    unsigned part = 0, truncated = 0;
    size_t pos = 0;
    int n;
    DWORD file_status = (DWORD)InterlockedCompareExchange(
        &g_d3d8_umod_last_file_status, 0, 0);
    const char *t = tag ? tag : "runtime";
    unsigned long pid = (unsigned long)GetCurrentProcessId();

    snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) {
        n = snprintf(cmd, sizeof(cmd),
            "log y2kbox-telem-umod-end pid=%lu seq=%lu tag=%s status=unavailable "
            "winerr=%lu file_status=0x%lx",
            pid, (unsigned long)sequence, t,
            (unsigned long)GetLastError(), (unsigned long)file_status);
        if (n > 0 && (size_t)n < sizeof(cmd)) {
            y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
        }
        return;
    }

    memset(&me, 0, sizeof(me));
    me.dwSize = sizeof(me);
    if (Module32First(snap, &me)) {
        do {
            uintptr_t base = (uintptr_t)me.modBaseAddr;
            char name[36];
            char item[72];
            size_t name_len = 0;
            int item_len;

            if (!base || !me.modBaseSize) {
                continue;
            }
            total++;
            if (emitted >= Y2K_D3D8_MODULE_MAP_MAX_COUNT) {
                truncated = 1u;
                continue;
            }
            while (name_len < sizeof(name) - 1u &&
                   name_len < sizeof(me.szModule) &&
                   me.szModule[name_len] != '\0') {
                unsigned char ch = (unsigned char)me.szModule[name_len];
                name[name_len] = (ch > ' ' && ch < 0x7Fu && ch != ',') ? (char)ch : '_';
                name_len++;
            }
            name[name_len] = '\0';
            item_len = snprintf(item, sizeof(item), "0x%08lx+0x%lx:%s",
                (unsigned long)base, (unsigned long)me.modBaseSize, name);
            if (item_len <= 0 || (size_t)item_len >= sizeof(item)) {
                continue;
            }
            if (pos > 0 && pos + 1u + (size_t)item_len >= sizeof(cmd) - 4u) {
                y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
                pos = 0;
                part++;
            }
            if (pos == 0) {
                n = snprintf(cmd, sizeof(cmd),
                    "log y2kbox-telem-umod pid=%lu seq=%lu tag=%s part=%u mods=%s",
                    pid, (unsigned long)sequence, t, part, item);
                if (n > 0 && (size_t)n < sizeof(cmd)) {
                    pos = (size_t)n;
                    emitted++;
                }
            } else {
                n = snprintf(cmd + pos, sizeof(cmd) - pos, ",%s", item);
                if (n > 0 && (size_t)n < sizeof(cmd) - pos) {
                    pos += (size_t)n;
                    emitted++;
                }
            }
        } while (Module32Next(snap, &me));
    }
    CloseHandle(snap);
    if (pos > 0) {
        y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
    }
    n = snprintf(cmd, sizeof(cmd),
        "log y2kbox-telem-umod-end pid=%lu seq=%lu tag=%s total=%lu emitted=%lu "
        "truncated=%u file_status=0x%lx",
        pid, (unsigned long)sequence, t, (unsigned long)total,
        (unsigned long)emitted, truncated, (unsigned long)file_status);
    if (n > 0 && (size_t)n < sizeof(cmd)) {
        y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
    }
}

static void trace_d3d8_user_module_map_once(void)
{
    if (InterlockedCompareExchange(&g_d3d8_umod_init_done, 1, 0) == 0 &&
        !trace_d3d8_user_module_map("init")) {
        InterlockedExchange(&g_d3d8_umod_init_done, 0);
    }
}

/*
 * Three user-mode caller frames, resolved to module-relative offsets.
 * XP's x86 stack walker follows frame chains, so this translation unit is
 * built with -fno-omit-frame-pointer. Capture before skipping our three
 * internal frames, allowing distinct zero/short-stack/module lookup results.
 */
typedef USHORT (WINAPI *Y2KRtlCaptureStackBackTraceFn)(
    ULONG, ULONG, PVOID *, PULONG);

static __attribute__((noinline)) void format_d3d8_user_stack(char *out, size_t cap,
                                   char *status, size_t status_cap)
{
    PVOID frames[6];
    HMODULE ntdll;
    Y2KRtlCaptureStackBackTraceFn capture;
    USHORT count, i;
    size_t used = 0;
    unsigned raw_frames = 0;

    if (!cap || !status_cap) return;
    out[0] = '\0';
    snprintf(status, status_cap, "unknown");
    ntdll = GetModuleHandleA("ntdll.dll");
    capture = ntdll ? (Y2KRtlCaptureStackBackTraceFn)(void *)GetProcAddress(
        ntdll, "RtlCaptureStackBackTrace") : NULL;
    if (!capture) {
        snprintf(status, status_cap, "api-missing");
        snprintf(out, cap, "unavailable");
        return;
    }
    count = capture(0, 6, frames, NULL);
    if (!count) {
        snprintf(status, status_cap, "zero-frames");
        snprintf(out, cap, "unavailable");
        return;
    }
    if (count <= 3) {
        snprintf(status, status_cap, "short-stack");
        snprintf(out, cap, "unavailable");
        return;
    }

    for (i = 3; i < count && i < 6 && used < cap; i++) {
        HMODULE module = NULL;
        char path[MAX_PATH];
        const char *base = path;
        DWORD path_len;
        int n;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)frames[i], &module) && module) {
            path_len = GetModuleFileNameA(module, path, sizeof(path));
            if (path_len > 0) {
                const char *slash = strrchr(path, '\\');
                const char *fslash = strrchr(path, '/');
                if (slash && slash + 1 > base) base = slash + 1;
                if (fslash && fslash + 1 > base) base = fslash + 1;
                n = snprintf(out + used, cap - used, "%s%.40s+0x%lx",
                    used ? "," : "", base,
                    (unsigned long)((uintptr_t)frames[i] - (uintptr_t)module));
            } else {
                raw_frames++;
                n = snprintf(out + used, cap - used, "%s0x%08lx",
                    used ? "," : "", (unsigned long)(uintptr_t)frames[i]);
            }
        } else {
            raw_frames++;
            n = snprintf(out + used, cap - used, "%s0x%08lx",
                used ? "," : "", (unsigned long)(uintptr_t)frames[i]);
        }
        if (n <= 0 || (size_t)n >= cap - used) break;
        used += (size_t)n;
    }
    if (!used) {
        snprintf(status, status_cap, "short-stack");
        snprintf(out, cap, "unavailable");
    } else {
        snprintf(status, status_cap, "%s", raw_frames ? "partial" : "ok");
    }
}

static __attribute__((noinline)) void trace_d3d8_call(const char *method, unsigned long long cycles, HRESULT hr)
{
    char line[768];
    char stack[192];
    char stack_status[24];
    LONG record;
    int n;
    if (!d3d8_trace_enabled() ||
        (SUCCEEDED(hr) && cycles < Y2K_D3D8_TRACE_SLOW_CYCLES)) return;
    if (SUCCEEDED(hr)) {
        unsigned long hash = 2166136261ul;
        const unsigned char *p = (const unsigned char *)method;
        LONG bucket = (LONG)(GetTickCount() / 1000u) + 1;
        LONG previous;
        while (*p) hash = (hash ^ *p++) * 16777619ul;
        previous = InterlockedExchange(&g_d3d8_trace_last_bucket[hash % 32u], bucket);
        if (previous == bucket) return;
    }
    record = InterlockedIncrement(&g_d3d8_trace_records);
    if (record > Y2K_D3D8_TRACE_MAX_RECORDS) return;

    trace_d3d8_kernel_module_map();
    trace_d3d8_user_module_map_once();
    format_d3d8_user_stack(stack, sizeof(stack), stack_status, sizeof(stack_status));
    n = snprintf(line, sizeof(line),
        "[pid=%lu born=%llu exe=%s tid=%lu frame=%lu] %s cycles=%llu hr=0x%08lx ustack_status=%s ustack=%s\r\n",
        (unsigned long)GetCurrentProcessId(), g_process_start_time, g_exe_name,
        (unsigned long)GetCurrentThreadId(),
        (unsigned long)InterlockedCompareExchange(&g_present_sequence[0], 0, 0),
        method, cycles, (unsigned long)(DWORD)hr, stack_status, stack);
    if (n <= 0 || (size_t)n >= sizeof(line)) return;
    append_d3d8_trace_data(line, (DWORD)n);
}

static void add_stage(unsigned api, unsigned stage, unsigned long long cycles)
{
    stat_lock();
    g_stage[api][stage].count++;
    g_stage[api][stage].cycles += cycles;
    stat_unlock();
}

static void add_resource_event(unsigned api, unsigned kind, HRESULT hr)
{
    stat_lock();
    if (SUCCEEDED(hr)) g_resource_stats[api][kind % 4u].created++;
    else g_resource_stats[api][kind % 4u].failed++;
    stat_unlock();
}

static void add_draw_submit(unsigned long long cycles, unsigned api,
                            unsigned primitive_type, unsigned primitive_count)
{
    unsigned bucket = primitive_type <= 6u ? primitive_type : 0u;
    stat_lock();
    g_submit_sum += cycles;
    g_draws++;
    g_submit_breakdown[api][Y2K_SUB_DRAW].count++;
    g_submit_breakdown[api][Y2K_SUB_DRAW].cycles += cycles;
    g_stage[api][Y2K_STAGE_DRAW].count++;
    g_stage[api][Y2K_STAGE_DRAW].cycles += cycles;
    g_draw_primitive[api][bucket].calls++;
    g_draw_primitive[api][bucket].primitives += primitive_count;
    stat_unlock();
}

static void add_submit(unsigned long long cycles, unsigned api, unsigned type)
{
    stat_lock();
    g_submit_sum += cycles;
    g_draws += type == Y2K_SUB_DRAW;
    g_submit_breakdown[api][type].count++;
    g_submit_breakdown[api][type].cycles += cycles;
    {
        unsigned stage = type == Y2K_SUB_DRAW ? Y2K_STAGE_DRAW :
                         type == Y2K_SUB_TEXTURE ? Y2K_STAGE_TEXTURE :
                         Y2K_STAGE_STATE;
        g_stage[api][stage].count++;
        g_stage[api][stage].cycles += cycles;
    }
    stat_unlock();
}

static void sample_d3d8_vp(void *device, unsigned source)
{
    typedef HRESULT (WINAPI *GetRenderState)(void *, UINT, DWORD *);
    GetRenderState get = (GetRenderState)(*(void ***)device)[51];
    DWORD value = 0, error = GetLastError();
    HRESULT hr = get ? get(device, Y2K_D3DRS_SOFTWAREVERTEXPROCESSING, &value) : E_FAIL;
    unsigned result = FAILED(hr) ? Y2K_VP_UNKNOWN :
                      value ? Y2K_VP_ON : Y2K_VP_OFF;

    stat_lock();
    g_vp_samples[source][result]++;
    stat_unlock();
    SetLastError(error);
}

static void add_lock(unsigned long long cycles, int tracked,
                     unsigned api, unsigned type, DWORD flags)
{
    DWORD mode = flags & (Y2K_D3DLOCK_DISCARD | Y2K_D3DLOCK_NOOVERWRITE);
    unsigned flag = mode == Y2K_D3DLOCK_DISCARD ? Y2K_LOCK_DISCARD :
                    mode == Y2K_D3DLOCK_NOOVERWRITE ? Y2K_LOCK_NOOVERWRITE :
                    mode ? Y2K_LOCK_BOTH : Y2K_LOCK_OTHER;

    stat_lock();
    if (tracked) {
        g_lock_sum += cycles;
        g_locks++;
    }
    g_lock_breakdown[api][type][flag].count++;
    g_lock_breakdown[api][type][flag].cycles += cycles;
    g_stage[api][Y2K_STAGE_LOCK].count++;
    g_stage[api][Y2K_STAGE_LOCK].cycles += cycles;
    stat_unlock();
}

static size_t res_index(const void *p)
{
    return ((size_t)p >> 4) & (Y2K_RES_TABLE_SIZE - 1);
}

static int res_is_tracked(const void *p)
{
    return InterlockedCompareExchangePointer(&g_res_table[res_index(p)],
                                              NULL, NULL) == p;
}

static int discard_marker(const char *cmd)
{
    char reply[64];
    if (!y2kbox_vmport_rpci(cmd, reply, sizeof(reply)) || reply[0] != '1') {
        OutputDebugStringA("y2kbox-telem-discard: RPCI log request failed\n");
        return 0;
    }
    return 1;
}

static LONG discard_probe_begin(void *resource, UINT off, UINT size, DWORD flags,
                                unsigned api, const char *type, int *begin_ok)
{
    DWORD now, error;
    LONG seq = 0;
    char cmd[256];
    int n;

    if (!(flags & Y2K_D3DLOCK_DISCARD) ||
        !InterlockedCompareExchange(&g_discard_probe_enabled, 0, 0) ||
        InterlockedCompareExchange(&g_discard_probe_busy, 1, 0) != 0) {
        return 0;
    }
    error = GetLastError();
    now = GetTickCount();
    if ((DWORD)(now - (DWORD)g_discard_probe_last_tick) < 1000) {
        InterlockedExchange(&g_discard_probe_busy, 0);
        SetLastError(error);
        return 0;
    }
    InterlockedExchange(&g_discard_probe_last_tick, (LONG)now);
    seq = InterlockedIncrement(&g_discard_probe_sequence);
    if (!seq) {
        seq = InterlockedIncrement(&g_discard_probe_sequence);
    }
    n = snprintf(cmd, sizeof(cmd),
                 "log y2kbox-telem-discard begin pid=%lu tid=%lu id=%lu api=%u "
                 "type=%s obj=%p off=%u size=%u flags=0x%08lx",
                 (unsigned long)GetCurrentProcessId(), (unsigned long)GetCurrentThreadId(),
                 (unsigned long)(DWORD)seq, api, type, resource, off, size,
                 (unsigned long)flags);
    *begin_ok = n > 0 && (size_t)n < sizeof(cmd) && discard_marker(cmd);
    SetLastError(error);
    return seq;
}

static void discard_probe_end(LONG seq, int begin_ok, unsigned long long start,
                              unsigned long long end, HRESULT hr)
{
    DWORD error = GetLastError();
    char cmd[256];
    int n;

    n = snprintf(cmd, sizeof(cmd),
                 "log y2kbox-telem-discard end pid=%lu tid=%lu id=%lu "
                 "tsc_start=%llu tsc_end=%llu hr=0x%08lx slow=%s begin_rpc=%d",
                 (unsigned long)GetCurrentProcessId(), (unsigned long)GetCurrentThreadId(),
                 (unsigned long)(DWORD)seq, start, end, (unsigned long)hr,
                 end < start ? "unknown" :
                 end - start >= Y2KBOX_DISCARD_SLOW_CYCLES ? "1" : "0",
                 begin_ok);
    if (n > 0 && (size_t)n < sizeof(cmd)) {
        discard_marker(cmd);
    } else {
        OutputDebugStringA("y2kbox-telem-discard: marker formatting failed\n");
    }
    InterlockedExchange(&g_discard_probe_busy, 0);
    SetLastError(error);
}

/* ---- Lock hooks (shapes are identical for D3D8 and D3D9) ---- */

#define LOCK_HOOK(fn, PARAMS, ARGS, API, TYPE) \
    static void *g_orig_##fn; \
    static HRESULT WINAPI fn PARAMS \
    { \
        typedef HRESULT (WINAPI *fn##_pfn) PARAMS; \
        fn##_pfn orig = (fn##_pfn)g_orig_##fn; \
        unsigned long long t0; \
        int tracked = res_is_tracked(self); \
        HRESULT hr; \
        t0 = y2k_rdtsc(); \
        hr = orig ARGS; \
        { unsigned long long elapsed = y2k_rdtsc() - t0; \
          add_lock(elapsed, tracked, API, TYPE, flags); \
          if ((API) == 0) trace_d3d8_call(#fn, elapsed, hr); } \
        return hr; \
    }

#define TEX_LOCK_PARAMS (void *self, UINT level, void *lr, const RECT *rect, DWORD flags)
#define TEX_LOCK_ARGS (self, level, lr, rect, flags)
#define SURF_LOCK_PARAMS (void *self, void *lr, const RECT *rect, DWORD flags)
#define SURF_LOCK_ARGS (self, lr, rect, flags)
#define BUF_LOCK_PARAMS (void *self, UINT off, UINT size, void **data, DWORD flags)
#define BUF_LOCK_ARGS (self, off, size, data, flags)

LOCK_HOOK(hook_Tex9Lock, TEX_LOCK_PARAMS, TEX_LOCK_ARGS, 1, Y2K_LOCK_SURFACE)
LOCK_HOOK(hook_Surf9Lock, SURF_LOCK_PARAMS, SURF_LOCK_ARGS, 1, Y2K_LOCK_SURFACE)
LOCK_HOOK(hook_Tex8Lock, TEX_LOCK_PARAMS, TEX_LOCK_ARGS, 0, Y2K_LOCK_SURFACE)
LOCK_HOOK(hook_Surf8Lock, SURF_LOCK_PARAMS, SURF_LOCK_ARGS, 0, Y2K_LOCK_SURFACE)

#define BUFFER_LOCK_HOOK(fn, API, API_NUMBER, TYPE, NAME) \
    static void *g_orig_##fn; \
    static HRESULT WINAPI fn BUF_LOCK_PARAMS \
    { \
        typedef HRESULT (WINAPI *fn##_pfn) BUF_LOCK_PARAMS; \
        fn##_pfn orig = (fn##_pfn)g_orig_##fn; \
        int tracked = res_is_tracked(self), begin_ok = 0; \
        LONG seq = discard_probe_begin(self, off, size, flags, API_NUMBER, NAME, &begin_ok); \
        unsigned long long t0 = y2k_rdtsc(); \
        HRESULT hr = orig BUF_LOCK_ARGS; \
        unsigned long long t1 = y2k_rdtsc(); \
        if (seq) { \
            discard_probe_end(seq, begin_ok, t0, t1, hr); \
        } \
        add_lock(t1 - t0, tracked, API, TYPE, flags); \
        if ((API) == 0) trace_d3d8_call(#fn, t1 - t0, hr); \
        return hr; \
    }

BUFFER_LOCK_HOOK(hook_VB9Lock, 1, 9, Y2K_LOCK_VB, "vb")
BUFFER_LOCK_HOOK(hook_IB9Lock, 1, 9, Y2K_LOCK_IB, "ib")
BUFFER_LOCK_HOOK(hook_VB8Lock, 0, 8, Y2K_LOCK_VB, "vb")
BUFFER_LOCK_HOOK(hook_IB8Lock, 0, 8, Y2K_LOCK_IB, "ib")

/* Vtable slots: IDirect3DTexture9::LockRect=19, Surface9::LockRect=13,
 * VertexBuffer9/IndexBuffer9::Lock=11, Texture8::LockRect=16,
 * Surface8::LockRect=9, VertexBuffer8/IndexBuffer8::Lock=11. */
static const Y2KSlotPatch g_lock_patch[K_COUNT] = {
    [K_TEX9]  = { 19, (void *)hook_Tex9Lock,  &g_orig_hook_Tex9Lock },
    [K_SURF9] = { 13, (void *)hook_Surf9Lock, &g_orig_hook_Surf9Lock },
    [K_VB9]   = { 11, (void *)hook_VB9Lock,   &g_orig_hook_VB9Lock },
    [K_IB9]   = { 11, (void *)hook_IB9Lock,   &g_orig_hook_IB9Lock },
    [K_TEX8]  = { 16, (void *)hook_Tex8Lock,  &g_orig_hook_Tex8Lock },
    [K_SURF8] = {  9, (void *)hook_Surf8Lock, &g_orig_hook_Surf8Lock },
    [K_VB8]   = { 11, (void *)hook_VB8Lock,   &g_orig_hook_VB8Lock },
    [K_IB8]   = { 11, (void *)hook_IB8Lock,   &g_orig_hook_IB8Lock },
};

#define UNLOCK_HOOK(fn, PARAMS, ARGS, API) \
    static void *g_orig_##fn; \
    static HRESULT WINAPI fn PARAMS \
    { \
        typedef HRESULT (WINAPI *fn##_pfn) PARAMS; \
        unsigned long long t0 = y2k_rdtsc(); \
        HRESULT hr = ((fn##_pfn)g_orig_##fn) ARGS; \
        unsigned long long elapsed = y2k_rdtsc() - t0; \
        add_stage(API, Y2K_STAGE_UNLOCK, elapsed); \
        if ((API) == 0) trace_d3d8_call(#fn, elapsed, hr); \
        return hr; \
    }

UNLOCK_HOOK(hook_Tex9Unlock, (void *self, UINT level), (self, level), 1)
UNLOCK_HOOK(hook_Surf9Unlock, (void *self), (self), 1)
UNLOCK_HOOK(hook_VB9Unlock, (void *self), (self), 1)
UNLOCK_HOOK(hook_IB9Unlock, (void *self), (self), 1)
UNLOCK_HOOK(hook_Tex8Unlock, (void *self, UINT level), (self, level), 0)
UNLOCK_HOOK(hook_Surf8Unlock, (void *self), (self), 0)
UNLOCK_HOOK(hook_VB8Unlock, (void *self), (self), 0)
UNLOCK_HOOK(hook_IB8Unlock, (void *self), (self), 0)

static const Y2KSlotPatch g_unlock_patch[K_COUNT] = {
    [K_TEX9]  = { 20, (void *)hook_Tex9Unlock,  &g_orig_hook_Tex9Unlock },
    [K_SURF9] = { 14, (void *)hook_Surf9Unlock, &g_orig_hook_Surf9Unlock },
    [K_VB9]   = { 12, (void *)hook_VB9Unlock,   &g_orig_hook_VB9Unlock },
    [K_IB9]   = { 12, (void *)hook_IB9Unlock,   &g_orig_hook_IB9Unlock },
    [K_TEX8]  = { 17, (void *)hook_Tex8Unlock,  &g_orig_hook_Tex8Unlock },
    [K_SURF8] = { 10, (void *)hook_Surf8Unlock, &g_orig_hook_Surf8Unlock },
    [K_VB8]   = { 12, (void *)hook_VB8Unlock,   &g_orig_hook_VB8Unlock },
    [K_IB8]   = { 12, (void *)hook_IB8Unlock,   &g_orig_hook_IB8Unlock },
};

static void note_resource(void *obj, Y2KResKind kind, int tracked)
{
    size_t i = res_index(obj);

    if (!tracked) {
        InterlockedCompareExchangePointer(&g_res_table[i], NULL, obj);
        return;
    }
    InterlockedExchangePointer(&g_res_table[i], obj);
    y2kbox_patch_vtable_slot(obj, g_lock_patch[kind].slot,
                             g_lock_patch[kind].hook, g_lock_patch[kind].orig);
    y2kbox_patch_vtable_slot(obj, g_unlock_patch[kind].slot,
                             g_unlock_patch[kind].hook, g_unlock_patch[kind].orig);
}

static int usage_is_stall_prone(DWORD usage, UINT pool)
{
    return pool == Y2K_D3DPOOL_DEFAULT ||
           (usage & (Y2K_D3DUSAGE_RENDERTARGET | Y2K_D3DUSAGE_DYNAMIC)) != 0;
}

/* ---- Resource creation hooks ---- */

#define CREATE_HOOK(fn, API, PARAMS, ARGS, OUT, KIND, TRACKED) \
    static void *g_orig_##fn; \
    static HRESULT WINAPI fn PARAMS \
    { \
        typedef HRESULT (WINAPI *fn##_pfn) PARAMS; \
        unsigned long long t0 = y2k_rdtsc(); \
        HRESULT hr = ((fn##_pfn)g_orig_##fn) ARGS; \
        unsigned long long elapsed = y2k_rdtsc() - t0; \
        add_resource_event(API, KIND, hr); \
        add_stage(API, Y2K_STAGE_RESOURCE, elapsed); \
        if ((API) == 0) trace_d3d8_call(#fn, elapsed, hr); \
        if (SUCCEEDED(hr) && (OUT) && *(OUT)) { \
            note_resource(*(OUT), (KIND), (TRACKED)); \
        } \
        return hr; \
    }

/* D3D9 (extra trailing HANDLE* shared-handle argument) */
CREATE_HOOK(hook_D9CreateTexture, 1,
            (void *self, UINT w, UINT h, UINT lv, DWORD usage, UINT fmt, UINT pool,
             void **out, HANDLE *sh),
            (self, w, h, lv, usage, fmt, pool, out, sh),
            out, K_TEX9, usage_is_stall_prone(usage, pool))
CREATE_HOOK(hook_D9CreateVB, 1,
            (void *self, UINT len, DWORD usage, DWORD fvf, UINT pool,
             void **out, HANDLE *sh),
            (self, len, usage, fvf, pool, out, sh),
            out, K_VB9, usage_is_stall_prone(usage, pool))
CREATE_HOOK(hook_D9CreateIB, 1,
            (void *self, UINT len, DWORD usage, UINT fmt, UINT pool,
             void **out, HANDLE *sh),
            (self, len, usage, fmt, pool, out, sh),
            out, K_IB9, usage_is_stall_prone(usage, pool))
CREATE_HOOK(hook_D9CreateRT, 1,
            (void *self, UINT w, UINT h, UINT fmt, UINT ms, DWORD msq, BOOL lockable,
             void **out, HANDLE *sh),
            (self, w, h, fmt, ms, msq, lockable, out, sh),
            out, K_SURF9, lockable)
CREATE_HOOK(hook_D9CreateOffscreen, 1,
            (void *self, UINT w, UINT h, UINT fmt, UINT pool, void **out, HANDLE *sh),
            (self, w, h, fmt, pool, out, sh),
            out, K_SURF9, pool == Y2K_D3DPOOL_DEFAULT)

CREATE_HOOK(hook_D8CreateTexture, 0,
            (void *self, UINT w, UINT h, UINT lv, DWORD usage, UINT fmt, UINT pool,
             void **out),
            (self, w, h, lv, usage, fmt, pool, out),
            out, K_TEX8, usage_is_stall_prone(usage, pool))
CREATE_HOOK(hook_D8CreateVB, 0,
            (void *self, UINT len, DWORD usage, DWORD fvf, UINT pool, void **out),
            (self, len, usage, fvf, pool, out),
            out, K_VB8, usage_is_stall_prone(usage, pool))
CREATE_HOOK(hook_D8CreateIB, 0,
            (void *self, UINT len, DWORD usage, UINT fmt, UINT pool, void **out),
            (self, len, usage, fmt, pool, out),
            out, K_IB8, usage_is_stall_prone(usage, pool))
CREATE_HOOK(hook_D8CreateRT, 0,
            (void *self, UINT w, UINT h, UINT fmt, UINT ms, BOOL lockable, void **out),
            (self, w, h, fmt, ms, lockable, out),
            out, K_SURF8, lockable)

/* ---- Flusher thread ---- */

static void format_vp_mode(DWORD b, char *out, size_t cap)
{
    const char *mode = (b & Y2K_D3DCREATE_HARDWARE_VP) ? "hw" :
                       (b & Y2K_D3DCREATE_MIXED_VP) ? "mixed" :
                       (b & Y2K_D3DCREATE_SOFTWARE_VP) ? "sw" : "unk";
    snprintf(out, cap, "%s%s", mode, (b & Y2K_D3DCREATE_PURE) ? "+pure" : "");
}

static void report_lock_breakdown(
    const Y2KLockBucket buckets[2][Y2K_LOCK_TYPES][Y2K_LOCK_FLAGS], DWORD now)
{
    static const char *const types[] = { "vb", "ib", "ts" };
    unsigned api, type;

    for (api = 0; api < 2; api++) {
        for (type = 0; type < Y2K_LOCK_TYPES; type++) {
            const Y2KLockBucket *b = buckets[api][type];
            char cmd[320], reply[64];
            int n;

            if (!b[0].count && !b[1].count && !b[2].count && !b[3].count) {
                continue;
            }
            n = snprintf(cmd, sizeof(cmd),
                         "log y2kbox-telem-lock pid=%lu t=%lu api=%u seq=%lu type=%.2s "
                         "d=%llu/%llu n=%llu/%llu b=%llu/%llu o=%llu/%llu partial=1",
                         (unsigned long)GetCurrentProcessId(), (unsigned long)now,
                         api + 8,
                         (unsigned long)InterlockedCompareExchange(&g_present_sequence[api], 0, 0),
                         types[type],
                         b[0].count, b[0].cycles, b[1].count, b[1].cycles,
                         b[2].count, b[2].cycles, b[3].count, b[3].cycles);
            if (n <= 0 || (size_t)n >= sizeof(cmd) ||
                !y2kbox_vmport_rpci(cmd, reply, sizeof(reply)) ||
                reply[0] != '1') {
                OutputDebugStringA("y2kbox-telem-lock: RPCI log request failed\n");
            }
        }
    }
}

static void report_draw_breakdown(const Y2KDrawBucket b[2][7], DWORD now)
{
    static const char *const keys[7] = {"other","pt","ll","ls","tl","ts","tf"};
    unsigned api, i;
    for (api = 0; api < 2; api++) {
        char cmd[320], reply[64];
        int n, pos, any = 0;
        for (i = 0; i < 7; i++) any |= b[api][i].calls != 0;
        if (!any) continue;
        n = snprintf(cmd, sizeof(cmd),
                     "log y2kbox-telem-draw pid=%lu born=%llu exe=%s t=%lu api=%u seq=%lu",
                     (unsigned long)GetCurrentProcessId(), g_process_start_time,
                     g_exe_name, (unsigned long)now, api + 8,
                     (unsigned long)InterlockedCompareExchange(&g_present_sequence[api], 0, 0));
        if (n <= 0 || (size_t)n >= sizeof(cmd)) continue;
        pos = n;
        for (i = 0; i < 7; i++) {
            int added = snprintf(cmd + pos, sizeof(cmd) - (size_t)pos,
                                 " %s=%lu/%lu", keys[i],
                                 (unsigned long)b[api][i].calls,
                                 (unsigned long)b[api][i].primitives);
            if (added <= 0 || (size_t)added >= sizeof(cmd) - (size_t)pos) {
                pos = -1; break;
            }
            pos += added;
        }
        if (pos > 0) y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
    }
}

static void report_resource_stats(const Y2KResourceBucket b[2][4], DWORD now)
{
    static const char *const keys[4] = {"tex","surf","vb","ib"};
    unsigned api, i;
    for (api = 0; api < 2; api++) {
        char cmd[320], reply[64];
        int n, pos, any = 0;
        for (i = 0; i < 4; i++) any |= b[api][i].created || b[api][i].failed;
        if (!any) continue;
        n = snprintf(cmd, sizeof(cmd),
                     "log y2kbox-telem-resource pid=%lu born=%llu exe=%s t=%lu api=%u seq=%lu",
                     (unsigned long)GetCurrentProcessId(), g_process_start_time,
                     g_exe_name, (unsigned long)now, api + 8,
                     (unsigned long)InterlockedCompareExchange(&g_present_sequence[api], 0, 0));
        if (n <= 0 || (size_t)n >= sizeof(cmd)) continue;
        pos = n;
        for (i = 0; i < 4; i++) {
            int added = snprintf(cmd + pos, sizeof(cmd) - (size_t)pos,
                                 " %s=%lu/%lu", keys[i],
                                 (unsigned long)b[api][i].created,
                                 (unsigned long)b[api][i].failed);
            if (added <= 0 || (size_t)added >= sizeof(cmd) - (size_t)pos) {
                pos = -1; break;
            }
            pos += added;
        }
        if (pos > 0) y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
    }
}

static void report_submit_breakdown(const Y2KLockBucket b[2][Y2K_SUB_TYPES],
                                    DWORD now)
{
    unsigned api;
    for (api = 0; api < 2; api++) {
        char cmd[256], reply[64];
        int n;

        if (!b[api][0].count && !b[api][1].count &&
            !b[api][2].count && !b[api][3].count) {
            continue;
        }
        n = snprintf(cmd, sizeof(cmd),
                     "log y2kbox-telem-sub pid=%lu t=%lu api=%u seq=%lu "
                     "d=%llu/%llu x=%llu/%llu s=%llu/%llu p=%llu/%llu",
                     (unsigned long)GetCurrentProcessId(), (unsigned long)now,
                     api + 8,
                     (unsigned long)InterlockedCompareExchange(&g_present_sequence[api], 0, 0),
                     b[api][0].count, b[api][0].cycles,
                     b[api][1].count, b[api][1].cycles,
                     b[api][2].count, b[api][2].cycles,
                     b[api][3].count, b[api][3].cycles);
        if (n <= 0 || (size_t)n >= sizeof(cmd) ||
            !y2kbox_vmport_rpci(cmd, reply, sizeof(reply)) || reply[0] != '1') {
            OutputDebugStringA("y2kbox-telem-sub: RPCI log request failed\n");
        }
    }
}

static void report_vp_samples(
    const unsigned long long samples[Y2K_VP_SOURCES][Y2K_VP_VALUES], DWORD now)
{
    static const char *const source[] = { "init", "set", "reset", "apply", "present" };
    unsigned i;
    for (i = 0; i < Y2K_VP_SOURCES; i++) {
        char cmd[256], reply[64];
        int n;
        if (!samples[i][0] && !samples[i][1] && !samples[i][2]) {
            continue;
        }
        n = snprintf(cmd, sizeof(cmd),
                     "log y2kbox-telem-vp pid=%lu t=%lu api=8 seq=%lu src=%s "
                     "off=%llu on=%llu unknown=%llu partial=1",
                     (unsigned long)GetCurrentProcessId(), (unsigned long)now,
                     (unsigned long)InterlockedCompareExchange(&g_present_sequence[0], 0, 0),
                     source[i], samples[i][0], samples[i][1], samples[i][2]);
        if (n <= 0 || (size_t)n >= sizeof(cmd) ||
            !y2kbox_vmport_rpci(cmd, reply, sizeof(reply)) || reply[0] != '1') {
            OutputDebugStringA("y2kbox-telem-vp: RPCI log request failed\n");
        }
    }
}

static void report_stage_breakdown(const Y2KLockBucket stages[2][Y2K_STAGE_TYPES],
                                   DWORD now)
{
    static const char *const keys[Y2K_STAGE_TYPES] = {"d","s","x","r","l","p","z","b","e","u"};
    unsigned api, i;
    for (api = 0; api < 2; api++) {
        char cmd[320], reply[64];
        int n, pos, any = 0;
        for (i = 0; i < Y2K_STAGE_TYPES; i++) any |= stages[api][i].count != 0;
        if (!any) continue;
        n = snprintf(cmd, sizeof(cmd),
                     "log y2kbox-telem-stage pid=%lu born=%llu exe=%s t=%lu api=%u seq=%lu inclusive=1",
                     (unsigned long)GetCurrentProcessId(), g_process_start_time,
                     g_exe_name, (unsigned long)now, api + 8,
                     (unsigned long)InterlockedCompareExchange(&g_present_sequence[api], 0, 0));
        if (n <= 0 || (size_t)n >= sizeof(cmd)) continue;
        pos = n;
        for (i = 0; i < Y2K_STAGE_TYPES; i++) {
            int added = snprintf(cmd + pos, sizeof(cmd) - (size_t)pos,
                                 " %s=%lu/%lu", keys[i],
                                 (unsigned long)stages[api][i].count,
                                 (unsigned long)(stages[api][i].cycles / 1000ull));
            if (added <= 0 || (size_t)added >= sizeof(cmd) - (size_t)pos) {
                pos = -1; break;
            }
            pos += added;
        }
        if (pos > 0) y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
    }
}

static unsigned long long frame_percentile_kc(
    unsigned long long *samples, unsigned count, unsigned percentile)
{
    unsigned i, j, index;
    for (i = 1; i < count; i++) {
        unsigned long long value = samples[i];
        for (j = i; j > 0 && samples[j - 1] > value; j--) samples[j] = samples[j - 1];
        samples[j] = value;
    }
    index = (count * percentile + 99u) / 100u;
    if (index == 0) index = 1;
    if (index > count) index = count;
    return samples[index - 1] / 1000ull;
}

static void report_frame_percentiles(unsigned api,
                                     unsigned long long *samples, unsigned count)
{
    char cmd[320], reply[64];
    int n;
    unsigned long long p50, p90, p95, p99, max_frame = 0;
    unsigned long long sorted[Y2K_FRAME_SAMPLE_CAP];
    unsigned hitch2x = 0, hitch3x = 0, i;
    LONG sequence;
    if (!count) return;
    memcpy(sorted, samples, count * sizeof(sorted[0]));
    p50 = frame_percentile_kc(sorted, count, 50);
    p90 = frame_percentile_kc(sorted, count, 90);
    p95 = frame_percentile_kc(sorted, count, 95);
    p99 = frame_percentile_kc(sorted, count, 99);
    for (i = 0; i < count; i++) {
        unsigned long long kc = samples[i] / 1000ull;
        if (kc > max_frame) max_frame = kc;
        if (kc > p50 * 2ull) hitch2x++;
        if (kc > p50 * 3ull) hitch3x++;
    }
    sequence = InterlockedCompareExchange(&g_present_sequence[api], 0, 0);
    n = snprintf(cmd, sizeof(cmd),
        "log y2kbox-telem-frameq pid=%lu born=%llu exe=%s api=%u seq=%lu n=%u "
        "p50_kc=%lu p90_kc=%lu p95_kc=%lu p99_kc=%lu max_kc=%lu hitch2x=%u hitch3x=%u",
        (unsigned long)GetCurrentProcessId(), g_process_start_time, g_exe_name,
        api + 8, (unsigned long)sequence, count, (unsigned long)p50, (unsigned long)p90,
        (unsigned long)p95, (unsigned long)p99, (unsigned long)max_frame, hitch2x, hitch3x);
    if (n > 0 && (size_t)n < sizeof(cmd)) y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
    if (api == 0) {
        if (sequence >= 60) {
            InterlockedCompareExchange(&g_d3d8_umod_rpci_runtime_state, 1, 0);
        }
        if (hitch3x > 0) {
            InterlockedExchange(&g_d3d8_umod_rpci_hitch_pending, 1);
        }
        if (d3d8_trace_enabled()) {
            if (sequence >= 60 &&
                InterlockedCompareExchange(&g_d3d8_umod_runtime_done, 1, 0) == 0 &&
                !trace_d3d8_user_module_map("runtime")) {
                InterlockedExchange(&g_d3d8_umod_runtime_done, 0);
            }
            if (hitch3x > 0 &&
                InterlockedCompareExchange(&g_d3d8_umod_hitch_done, 1, 0) == 0 &&
                !trace_d3d8_user_module_map("hitch")) {
                InterlockedExchange(&g_d3d8_umod_hitch_done, 0);
            }
        }
    }
}

static void report_ddraw_frame_percentiles(
    unsigned long long *samples, unsigned count)
{
    char cmd[320], reply[64];
    int n;
    unsigned long long p50, p90, p95, p99, max_frame = 0;
    unsigned long long sorted[Y2K_FRAME_SAMPLE_CAP];
    unsigned hitch2x = 0, hitch3x = 0, i;
    LONG sequence;
    if (!count) return;
    memcpy(sorted, samples, count * sizeof(sorted[0]));
    p50 = frame_percentile_kc(sorted, count, 50);
    p90 = frame_percentile_kc(sorted, count, 90);
    p95 = frame_percentile_kc(sorted, count, 95);
    p99 = frame_percentile_kc(sorted, count, 99);
    for (i = 0; i < count; i++) {
        unsigned long long kc = samples[i] / 1000ull;
        if (kc > max_frame) max_frame = kc;
        if (kc > p50 * 2ull) hitch2x++;
        if (kc > p50 * 3ull) hitch3x++;
    }
    sequence = InterlockedCompareExchange(&g_ddraw_present_sequence, 0, 0);
    n = snprintf(cmd, sizeof(cmd),
        "log y2kbox-telem-frameq pid=%lu born=%llu exe=%s api=ddraw seq=%lu n=%u "
        "p50_kc=%lu p90_kc=%lu p95_kc=%lu p99_kc=%lu max_kc=%lu hitch2x=%u hitch3x=%u",
        (unsigned long)GetCurrentProcessId(), g_process_start_time, g_exe_name,
        (unsigned long)sequence, count, (unsigned long)p50, (unsigned long)p90,
        (unsigned long)p95, (unsigned long)p99, (unsigned long)max_frame, hitch2x, hitch3x);
    if (n > 0 && (size_t)n < sizeof(cmd)) y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
}

static DWORD WINAPI telemetry_flusher(LPVOID arg)
{
    DWORD last_tick = GetTickCount();
    (void)arg;
    g_flusher_thread_id = GetCurrentThreadId();

    for (;;) {
        unsigned long long frames, fsum, fmax, ssum, psum, lsum, draws, locks;
        char vp[16];
        char cmd[320];
        char reply[64];
        Y2KLockBucket lock_breakdown[2][Y2K_LOCK_TYPES][Y2K_LOCK_FLAGS];
        Y2KLockBucket submit_breakdown[2][Y2K_SUB_TYPES];
        unsigned long long vp_samples[Y2K_VP_SOURCES][Y2K_VP_VALUES];
        Y2KLockBucket stages[2][Y2K_STAGE_TYPES];
        Y2KDrawBucket draw_primitive[2][7];
        Y2KResourceBucket resource_stats[2][4];
        unsigned long long frame_samples[2][Y2K_FRAME_SAMPLE_CAP];
        unsigned frame_sample_count[2];
        unsigned long long ddraw_frame_samples[Y2K_FRAME_SAMPLE_CAP];
        unsigned ddraw_frame_sample_count;
        DWORD now, dt_ms;

        Sleep(Y2KBOX_TELEM_INTERVAL_MS);

        stat_lock();
        frames = g_frames; fsum = g_frame_sum; fmax = g_frame_max;
        ssum = g_submit_sum; psum = g_present_sum; lsum = g_lock_sum;
        draws = g_draws; locks = g_locks;
        memcpy(lock_breakdown, g_lock_breakdown, sizeof(lock_breakdown));
        memcpy(submit_breakdown, g_submit_breakdown, sizeof(submit_breakdown));
        memcpy(vp_samples, g_vp_samples, sizeof(vp_samples));
        memcpy(stages, g_stage, sizeof(stages));
        memcpy(draw_primitive, g_draw_primitive, sizeof(draw_primitive));
        memcpy(resource_stats, g_resource_stats, sizeof(resource_stats));
        memcpy(frame_samples, g_frame_samples, sizeof(frame_samples));
        frame_sample_count[0] = g_frame_sample_count[0];
        frame_sample_count[1] = g_frame_sample_count[1];
        memcpy(ddraw_frame_samples, g_ddraw_frame_samples, sizeof(ddraw_frame_samples));
        ddraw_frame_sample_count = g_ddraw_frame_sample_count;
        memset(g_stage, 0, sizeof(g_stage));
        memset(g_draw_primitive, 0, sizeof(g_draw_primitive));
        memset(g_resource_stats, 0, sizeof(g_resource_stats));
        memset(g_frame_samples, 0, sizeof(g_frame_samples));
        g_frame_sample_count[0] = g_frame_sample_count[1] = 0;
        g_frame_sample_next[0] = g_frame_sample_next[1] = 0;
        memset(g_ddraw_frame_samples, 0, sizeof(g_ddraw_frame_samples));
        g_ddraw_frame_sample_count = 0;
        g_ddraw_frame_sample_next = 0;
        g_frames = g_frame_sum = g_frame_max = 0;
        g_submit_sum = g_present_sum = g_lock_sum = 0;
        g_draws = g_locks = 0;
        memset(g_lock_breakdown, 0, sizeof(g_lock_breakdown));
        memset(g_submit_breakdown, 0, sizeof(g_submit_breakdown));
        memset(g_vp_samples, 0, sizeof(g_vp_samples));
        stat_unlock();

        now = GetTickCount();
        dt_ms = now - last_tick;
        last_tick = now;
        report_lock_breakdown(lock_breakdown, now);
        report_submit_breakdown(submit_breakdown, now);
        report_vp_samples(vp_samples, now);
        report_stage_breakdown(stages, now);
        report_draw_breakdown(draw_primitive, now);
        report_resource_stats(resource_stats, now);
        report_frame_percentiles(0, frame_samples[0], frame_sample_count[0]);
        {
            LONG seq0 = InterlockedCompareExchange(&g_present_sequence[0], 0, 0);
            if (InterlockedCompareExchange(&g_d3d8_umod_rpci_runtime_state, 2, 1) == 1) {
                report_d3d8_user_modules_rpci("runtime", seq0);
            }
            if (InterlockedExchange(&g_d3d8_umod_rpci_hitch_pending, 0) != 0) {
                if (g_d3d8_umod_rpci_last_hitch_tick == 0 ||
                    (now - g_d3d8_umod_rpci_last_hitch_tick) >= 15000u) {
                    g_d3d8_umod_rpci_last_hitch_tick = now;
                    report_d3d8_user_modules_rpci("hitch", seq0);
                }
            }
        }
        report_frame_percentiles(1, frame_samples[1], frame_sample_count[1]);
        report_ddraw_frame_percentiles(ddraw_frame_samples, ddraw_frame_sample_count);
        report_guest_cpu(dt_ms);
        if (frames == 0) {
            continue;
        }

        if (strcmp(g_api, "ddraw") == 0) {
            y2kbox_copy_str(vp, sizeof(vp), "ddraw");
        } else {
            format_vp_mode(g_behavior, vp, sizeof(vp));
        }
        /* Keep the frame summary within the Guest Tools RPCI request limit. Averages are in kilocycles per frame so they fit unsigned long. */
        snprintf(cmd, sizeof(cmd),
                 "log y2kbox-telem api=%s pid=%lu born=%llu exe=%s vp=%s ms=%lu frames=%lu "
                 "frame_kc=%lu max_kc=%lu sub_kc=%lu present_kc=%lu "
                 "lock_kc=%lu locks=%lu draws=%lu",
                 g_api, (unsigned long)GetCurrentProcessId(),
                 g_process_start_time, g_exe_name, vp,
                 (unsigned long)dt_ms, (unsigned long)frames,
                 (unsigned long)(fsum / frames / 1000ull),
                 (unsigned long)(fmax / 1000ull),
                 (unsigned long)(ssum / frames / 1000ull),
                 (unsigned long)(psum / frames / 1000ull),
                 (unsigned long)(lsum / frames / 1000ull),
                 (unsigned long)(locks / frames),
                 (unsigned long)(draws / frames));
        y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
    }
    return 0;
}

static void on_present(unsigned long long t0, unsigned long long dur, unsigned api)
{
    InterlockedIncrement(&g_present_sequence[api]);
    stat_lock();
    if (g_last_present_t0[api] != 0) {
        unsigned long long frame = t0 - g_last_present_t0[api];
        unsigned slot = g_frame_sample_next[api]++ % Y2K_FRAME_SAMPLE_CAP;
        g_frames++;
        g_frame_sum += frame;
        if (frame > g_frame_max) g_frame_max = frame;
        g_frame_samples[api][slot] = frame;
        if (g_frame_sample_count[api] < Y2K_FRAME_SAMPLE_CAP) g_frame_sample_count[api]++;
    }
    g_last_present_t0[api] = t0;
    g_submit_sum += dur;
    g_present_sum += dur;
    g_submit_breakdown[api][Y2K_SUB_PRESENT].count++;
    g_submit_breakdown[api][Y2K_SUB_PRESENT].cycles += dur;
    g_stage[api][Y2K_STAGE_PRESENT].count++;
    g_stage[api][Y2K_STAGE_PRESENT].cycles += dur;
    stat_unlock();

    /* Skip RPCI telemetry thread when attached solely for local D3D8 file tracing. */
    if (InterlockedCompareExchange(&g_d3d8_trace_only, 0, 0) != 0) {
        return;
    }
    /* Started here rather than in DllMain to stay clear of the loader lock. */
    if (InterlockedCompareExchange(&g_flusher_started, 1, 0) == 0) {
        HANDLE th = CreateThread(NULL, 0, telemetry_flusher, NULL, 0, NULL);
        if (th) {
            CloseHandle(th);
        } else {
            InterlockedExchange(&g_flusher_started, 0);
        }
    }
}

/* ---- Device hooks ---- */

#define PRESENT_HOOK(fn, API, SAMPLE) \
    static void *g_orig_##fn; \
    static HRESULT WINAPI fn(void *self, const RECT *src, const RECT *dst, \
                             HWND wnd, const void *dirty) \
    { \
        typedef HRESULT (WINAPI *fn##_pfn)(void *, const RECT *, const RECT *, \
                                           HWND, const void *); \
        unsigned long long t0 = y2k_rdtsc(); \
        HRESULT hr = ((fn##_pfn)g_orig_##fn)(self, src, dst, wnd, dirty); \
        { unsigned long long elapsed = y2k_rdtsc() - t0; \
          on_present(t0, elapsed, API); \
          if ((API) == 0) trace_d3d8_call(#fn, elapsed, hr); } \
        SAMPLE; \
        return hr; \
    }

#define SUBMIT_HOOK(fn, PARAMS, ARGS, API, TYPE) \
    static void *g_orig_##fn; \
    static HRESULT WINAPI fn PARAMS \
    { \
        typedef HRESULT (WINAPI *fn##_pfn) PARAMS; \
        unsigned long long t0 = y2k_rdtsc(); \
        HRESULT hr = ((fn##_pfn)g_orig_##fn) ARGS; \
        { unsigned long long elapsed = y2k_rdtsc() - t0; \
          add_submit(elapsed, API, TYPE); \
          if ((API) == 0) trace_d3d8_call(#fn, elapsed, hr); } \
        return hr; \
    }

#define DRAW_HOOK(fn, PARAMS, ARGS, API, PRIM, PRIMCOUNT) \
    static void *g_orig_##fn; \
    static HRESULT WINAPI fn PARAMS \
    { \
        typedef HRESULT (WINAPI *fn##_pfn) PARAMS; \
        unsigned long long t0 = y2k_rdtsc(); \
        HRESULT hr = ((fn##_pfn)g_orig_##fn) ARGS; \
        unsigned long long elapsed = y2k_rdtsc() - t0; \
        add_draw_submit(elapsed, API, PRIM, PRIMCOUNT); \
        if ((API) == 0) trace_d3d8_call(#fn, elapsed, hr); \
        return hr; \
    }

#define SCENE_HOOK(fn, API, STAGE) \
    static void *g_orig_##fn; \
    static HRESULT WINAPI fn(void *self) \
    { \
        typedef HRESULT (WINAPI *fn##_pfn)(void *); \
        unsigned long long t0 = y2k_rdtsc(); \
        HRESULT hr = ((fn##_pfn)g_orig_##fn)(self); \
        unsigned long long elapsed = y2k_rdtsc() - t0; \
        add_stage(API, STAGE, elapsed); \
        if ((API) == 0) trace_d3d8_call(#fn, elapsed, hr); \
        return hr; \
    }

SCENE_HOOK(hook_D9BeginScene, 1, Y2K_STAGE_BEGIN)
SCENE_HOOK(hook_D9EndScene, 1, Y2K_STAGE_END)
SCENE_HOOK(hook_D8BeginScene, 0, Y2K_STAGE_BEGIN)
SCENE_HOOK(hook_D8EndScene, 0, Y2K_STAGE_END)

#define DP_PARAMS (void *self, UINT type, UINT start, UINT count)
#define DP_ARGS (self, type, start, count)
#define DPUP_PARAMS (void *self, UINT type, UINT count, const void *data, UINT stride)
#define DPUP_ARGS (self, type, count, data, stride)
#define DIPUP_PARAMS (void *self, UINT type, UINT minv, UINT numv, UINT count, \
                      const void *idx, UINT idxfmt, const void *vdata, UINT stride)
#define DIPUP_ARGS (self, type, minv, numv, count, idx, idxfmt, vdata, stride)
#define SETTEX_PARAMS (void *self, DWORD stage, void *tex)
#define SETTEX_ARGS (self, stage, tex)
#define SETRS_PARAMS (void *self, UINT state, DWORD value)
#define SETRS_ARGS (self, state, value)

PRESENT_HOOK(hook_D9Present, 1, (void)0)
DRAW_HOOK(hook_D9DrawPrimitive, DP_PARAMS, DP_ARGS, 1, type, count)
DRAW_HOOK(hook_D9DrawIndexedPrimitive,
          (void *self, UINT type, INT base, UINT minv, UINT numv, UINT start, UINT count),
          (self, type, base, minv, numv, start, count), 1, type, count)
DRAW_HOOK(hook_D9DrawPrimitiveUP, DPUP_PARAMS, DPUP_ARGS, 1, type, count)
DRAW_HOOK(hook_D9DrawIndexedPrimitiveUP, DIPUP_PARAMS, DIPUP_ARGS, 1, type, count)
SUBMIT_HOOK(hook_D9SetTexture, SETTEX_PARAMS, SETTEX_ARGS, 1, Y2K_SUB_TEXTURE)
SUBMIT_HOOK(hook_D9SetRenderState, SETRS_PARAMS, SETRS_ARGS, 1, Y2K_SUB_STATE)

static int d3d8_vec4_nonzero(const float v[4])
{
    unsigned i;
    for (i = 0; i < 4u; i++) {
        DWORD bits = 0;
        memcpy(&bits, &v[i], sizeof(bits));
        if ((bits & 0x7FFFFFFFu) != 0u) {
            return 1;
        }
    }
    return 0;
}

static void record_d3d8_vsconst_range(DWORD reg, DWORD count)
{
    LONG packed;
    unsigned i;
    if (count == 0u) {
        return;
    }
    packed = (LONG)(((reg & 0xFFFFu) << 16) | (count & 0xFFFFu));
    if (packed == 0) {
        return;
    }
    for (i = 0; i < Y2K_D3D8_VSCONST_RANGE_CAP; i++) {
        LONG cur = InterlockedCompareExchange(&g_d3d8_vsconst_ranges[i], 0, 0);
        if (cur == packed) {
            return;
        }
        if (cur == 0) {
            LONG prev = InterlockedCompareExchange(&g_d3d8_vsconst_ranges[i], packed, 0);
            if (prev == 0 || prev == packed) {
                return;
            }
        }
    }
}

static void parse_d3d8_vs_decl(const DWORD *decl, Y2KD3D8DeclSummary *out)
{
    unsigned pos = 0;
    memset(out, 0, sizeof(*out));
    if (!decl) {
        return;
    }
    while (pos < 256u) {
        DWORD tok = decl[pos++];
        unsigned ttype;
        if (tok == 0xFFFFFFFFu) {
            break;
        }
        ttype = (unsigned)((tok >> 29) & 0x7u);
        if (ttype == 4u) {
            /* D3DVSD_TOKEN_CONSTMEM: count in bits 28..25, addr in bits 6..0 */
            unsigned cnt = (unsigned)((tok >> 25) & 0xFu);
            unsigned addr = (unsigned)(tok & 0x7Fu);
            unsigned payload_dwords = cnt * 4u;
            out->const_ops++;
            if (!out->has_first_const) {
                out->has_first_const = 1;
                out->first_const_addr = addr;
                out->first_const_cnt = cnt;
                if (cnt > 0u && pos + 4u <= 256u) {
                    memcpy(out->first_const_vec, &decl[pos], sizeof(out->first_const_vec));
                }
            }
            if (payload_dwords > 256u - pos) {
                pos = 256u;
                break;
            }
            pos += payload_dwords;
        } else if (ttype == 5u) {
            /* D3DVSD_TOKEN_EXT: ext count in bits 28..24 */
            unsigned ext_cnt = (unsigned)((tok >> 24) & 0x1Fu);
            if (ext_cnt > 256u - pos) {
                pos = 256u;
                break;
            }
            pos += ext_cnt;
        }
    }
    out->decl_dwords = pos;
}

static unsigned d3d8_compute_hook_mask(void *device);
static void trace_d3d8_present_snapshot(void *device);

static void trace_d3d8_caps(void *device)
{
    typedef HRESULT (WINAPI *GetDeviceCapsFn)(void *, Y2KD3DCaps8 *);
    GetDeviceCapsFn get_caps;
    void **vtbl;
    Y2KD3DCaps8 caps;
    HRESULT hr;
    DWORD saved_error;
    char line[512];
    int n;

    if (!device || !d3d8_trace_enabled()) {
        return;
    }
    if (InterlockedCompareExchange(&g_d3d8_caps_logged, 1, 0) != 0) {
        return;
    }
    saved_error = GetLastError();
    vtbl = *(void ***)device;
    get_caps = vtbl ? (GetDeviceCapsFn)vtbl[7] : NULL;
    memset(&caps, 0, sizeof(caps));
    hr = get_caps ? get_caps(device, &caps) : E_FAIL;
    trace_d3d8_kernel_module_map();
    trace_d3d8_user_module_map_once();
    n = snprintf(
        line, sizeof(line),
        "[pid=%lu exe=%s] D3D8-CAPS hr=0x%08lx dev=0x%08lx pmisc=0x%08lx "
        "raster=0x%08lx shade=0x%08lx texop=0x%08lx fvf=0x%08lx vp=0x%08lx "
        "lights=%lu blend=%lu blendIdx=%lu vsVer=0x%08lx maxVsC=%lu psVer=0x%08lx "
        "vtbl=%p hm=0x%x\r\n",
        (unsigned long)GetCurrentProcessId(), g_exe_name,
        (unsigned long)(DWORD)hr, (unsigned long)caps.dev_caps,
        (unsigned long)caps.primitive_misc_caps, (unsigned long)caps.raster_caps,
        (unsigned long)caps.shade_caps, (unsigned long)caps.texture_op_caps,
        (unsigned long)caps.fvf_caps, (unsigned long)caps.vertex_processing_caps,
        (unsigned long)caps.max_active_lights,
        (unsigned long)caps.max_vertex_blend_matrices,
        (unsigned long)caps.max_vertex_blend_matrix_index,
        (unsigned long)caps.vertex_shader_version,
        (unsigned long)caps.max_vertex_shader_const,
        (unsigned long)caps.pixel_shader_version,
        (void *)vtbl, d3d8_compute_hook_mask(device));
    if (n > 0 && (size_t)n < sizeof(line)) {
        append_d3d8_trace_data(line, (DWORD)n);
    }
    SetLastError(saved_error);
}

static void *g_orig_hook_D8SetMaterial;
static HRESULT WINAPI hook_D8SetMaterial(void *self, const Y2KD3DMaterial8 *mat)
{
    typedef HRESULT (WINAPI *pfn)(void *, const Y2KD3DMaterial8 *);
    HRESULT hr = ((pfn)g_orig_hook_D8SetMaterial)(self, mat);
    InterlockedIncrement(&g_d3d8_setmat_calls);
    if (FAILED(hr)) {
        InterlockedIncrement(&g_d3d8_setmat_fail);
    }
    if (mat && (d3d8_vec4_nonzero(mat->diffuse) || d3d8_vec4_nonzero(mat->ambient))) {
        InterlockedIncrement(&g_d3d8_setmat_nz);
    }
    if (d3d8_trace_enabled() &&
        (InterlockedCompareExchange(&g_d3d8_setmat_logged, 0, 0) < 16 || FAILED(hr))) {
        LONG rec = InterlockedIncrement(&g_d3d8_setmat_logged);
        if (rec <= 24) {
            DWORD saved_error = GetLastError();
            char line[384];
            int n;
            if (mat) {
                n = snprintf(
                    line, sizeof(line),
                    "[pid=%lu exe=%s frame=%ld] SetMaterial #%ld hr=0x%08lx "
                    "d=%.4g,%.4g,%.4g,%.4g a=%.4g,%.4g,%.4g,%.4g "
                    "s=%.4g,%.4g,%.4g,%.4g e=%.4g,%.4g,%.4g,%.4g p=%.4g\r\n",
                    (unsigned long)GetCurrentProcessId(), g_exe_name,
                    (long)InterlockedCompareExchange(&g_present_sequence[0], 0, 0),
                    (long)rec, (unsigned long)(DWORD)hr,
                    (double)mat->diffuse[0], (double)mat->diffuse[1],
                    (double)mat->diffuse[2], (double)mat->diffuse[3],
                    (double)mat->ambient[0], (double)mat->ambient[1],
                    (double)mat->ambient[2], (double)mat->ambient[3],
                    (double)mat->specular[0], (double)mat->specular[1],
                    (double)mat->specular[2], (double)mat->specular[3],
                    (double)mat->emissive[0], (double)mat->emissive[1],
                    (double)mat->emissive[2], (double)mat->emissive[3],
                    (double)mat->power);
            } else {
                n = snprintf(line, sizeof(line),
                             "[pid=%lu exe=%s] SetMaterial #%ld mat=NULL hr=0x%08lx\r\n",
                             (unsigned long)GetCurrentProcessId(), g_exe_name,
                             (long)rec, (unsigned long)(DWORD)hr);
            }
            if (n > 0 && (size_t)n < sizeof(line)) {
                append_d3d8_trace_data(line, (DWORD)n);
            }
            SetLastError(saved_error);
        }
    }
    return hr;
}

static void *g_orig_hook_D8CreateVertexShader;
static HRESULT WINAPI hook_D8CreateVertexShader(void *self, const DWORD *decl,
                                                const DWORD *func,
                                                DWORD *handle, DWORD usage)
{
    typedef HRESULT (WINAPI *pfn)(void *, const DWORD *, const DWORD *, DWORD *, DWORD);
    HRESULT hr = ((pfn)g_orig_hook_D8CreateVertexShader)(self, decl, func, handle, usage);
    InterlockedIncrement(&g_d3d8_createvs_calls);
    if (d3d8_trace_enabled() &&
        InterlockedCompareExchange(&g_d3d8_createvs_logged, 0, 0) < 32) {
        LONG rec = InterlockedIncrement(&g_d3d8_createvs_logged);
        if (rec <= 32) {
            DWORD saved_error = GetLastError();
            Y2KD3D8DeclSummary ds;
            char line[384];
            int n;
            parse_d3d8_vs_decl(decl, &ds);
            n = snprintf(
                line, sizeof(line),
                "[pid=%lu exe=%s] CreateVS #%ld hr=0x%08lx h=0x%08lx usage=0x%lx "
                "decl_dw=%u const_ops=%u c0=%u+%u(%.3g,%.3g,%.3g,%.3g) "
                "func0=0x%08lx\r\n",
                (unsigned long)GetCurrentProcessId(), g_exe_name, (long)rec,
                (unsigned long)(DWORD)hr,
                (unsigned long)(handle ? *handle : 0u), (unsigned long)usage,
                ds.decl_dwords, ds.const_ops, ds.first_const_addr,
                ds.first_const_cnt, (double)ds.first_const_vec[0],
                (double)ds.first_const_vec[1], (double)ds.first_const_vec[2],
                (double)ds.first_const_vec[3],
                (unsigned long)(func ? func[0] : 0u));
            if (n > 0 && (size_t)n < sizeof(line)) {
                append_d3d8_trace_data(line, (DWORD)n);
            }
            SetLastError(saved_error);
        }
    }
    return hr;
}

static void *g_orig_hook_D8SetVertexShader;
static HRESULT WINAPI hook_D8SetVertexShader(void *self, DWORD handle)
{
    typedef HRESULT (WINAPI *pfn)(void *, DWORD);
    HRESULT hr = ((pfn)g_orig_hook_D8SetVertexShader)(self, handle);
    if (SUCCEEDED(hr)) {
        InterlockedExchange(&g_d3d8_last_vs_handle, (LONG)handle);
    }
    return hr;
}

static void *g_orig_hook_D8SetVertexShaderConstant;
static HRESULT WINAPI hook_D8SetVertexShaderConstant(void *self, DWORD reg,
                                                     const void *data,
                                                     DWORD count)
{
    typedef HRESULT (WINAPI *pfn)(void *, DWORD, const void *, DWORD);
    HRESULT hr = ((pfn)g_orig_hook_D8SetVertexShaderConstant)(self, reg, data, count);
    DWORD clamped = (count <= 256u) ? count : 256u;
    DWORD end = (reg <= 256u) ? (reg + clamped) : 256u;
    int touches_72_75 = (clamped > 0u && reg <= 75u && end > 72u);
    int touches_73_75 = (clamped > 0u && reg <= 75u && end > 73u);
    int mat_nz = 0;

    InterlockedIncrement(&g_d3d8_vsconst_calls);
    record_d3d8_vsconst_range(reg, count);
    if (FAILED(hr)) {
        InterlockedIncrement(&g_d3d8_vsconst_fail);
    }
    if (touches_73_75) {
        InterlockedIncrement(&g_d3d8_vsconst_mat_calls);
        if (data) {
            const float *fp = (const float *)data;
            DWORD r;
            DWORD r0 = (reg > 73u) ? reg : 73u;
            DWORD r1 = (end < 76u) ? end : 76u;
            for (r = r0; r < r1; r++) {
                if (d3d8_vec4_nonzero(&fp[(r - reg) * 4u])) {
                    mat_nz = 1;
                    break;
                }
            }
        }
        if (mat_nz) {
            InterlockedIncrement(&g_d3d8_vsconst_mat_nz);
        }
    }
    if (d3d8_trace_enabled() && (touches_72_75 || FAILED(hr))) {
        int do_log = 0;
        if (FAILED(hr) &&
            InterlockedCompareExchange(&g_d3d8_vsconst_fail_logged, 0, 0) < 8) {
            if (InterlockedIncrement(&g_d3d8_vsconst_fail_logged) <= 8) {
                do_log = 1;
            }
        } else if (mat_nz &&
                   InterlockedCompareExchange(&g_d3d8_vsconst_nz_logged, 0, 0) < 8) {
            if (InterlockedIncrement(&g_d3d8_vsconst_nz_logged) <= 8) {
                do_log = 1;
            }
        } else if (touches_72_75 &&
                   InterlockedCompareExchange(&g_d3d8_vsconst_logged, 0, 0) < 24) {
            if (InterlockedIncrement(&g_d3d8_vsconst_logged) <= 24) {
                do_log = 1;
            }
        }
        if (do_log) {
            DWORD saved_error = GetLastError();
            char line[448];
            int pos;
            pos = snprintf(
                line, sizeof(line),
                "[pid=%lu exe=%s frame=%ld] SetVSConst reg=%lu cnt=%lu vs=0x%08lx "
                "hr=0x%08lx nz=%d",
                (unsigned long)GetCurrentProcessId(), g_exe_name,
                (long)InterlockedCompareExchange(&g_present_sequence[0], 0, 0),
                (unsigned long)reg, (unsigned long)count,
                (unsigned long)(DWORD)InterlockedCompareExchange(&g_d3d8_last_vs_handle, 0, 0),
                (unsigned long)(DWORD)hr, mat_nz);
            if (pos > 0 && (size_t)pos < sizeof(line) && data && touches_72_75) {
                const float *fp = (const float *)data;
                DWORD r;
                DWORD r0 = (reg > 72u) ? reg : 72u;
                DWORD r1 = (end < 76u) ? end : 76u;
                for (r = r0; r < r1; r++) {
                    const float *v = &fp[(r - reg) * 4u];
                    int added = snprintf(
                        line + pos, sizeof(line) - (size_t)pos,
                        " c%lu=(%.4g,%.4g,%.4g,%.4g)", (unsigned long)r,
                        (double)v[0], (double)v[1], (double)v[2], (double)v[3]);
                    if (added <= 0 || (size_t)added >= sizeof(line) - (size_t)pos) {
                        break;
                    }
                    pos += added;
                }
            }
            if (pos > 0 && (size_t)pos + 2u < sizeof(line)) {
                line[pos++] = '\r';
                line[pos++] = '\n';
                line[pos] = '\0';
                append_d3d8_trace_data(line, (DWORD)pos);
            }
            SetLastError(saved_error);
        }
    }
    return hr;
}

PRESENT_HOOK(hook_D8Present, 0,
             (sample_d3d8_vp(self, Y2K_VP_PRESENT),
              trace_d3d8_present_snapshot(self)))
DRAW_HOOK(hook_D8DrawPrimitive, DP_PARAMS, DP_ARGS, 0, type, count)
DRAW_HOOK(hook_D8DrawIndexedPrimitive,
          (void *self, UINT type, UINT minv, UINT numv, UINT start, UINT count),
          (self, type, minv, numv, start, count), 0, type, count)
DRAW_HOOK(hook_D8DrawPrimitiveUP, DPUP_PARAMS, DPUP_ARGS, 0, type, count)
DRAW_HOOK(hook_D8DrawIndexedPrimitiveUP, DIPUP_PARAMS, DIPUP_ARGS, 0, type, count)
SUBMIT_HOOK(hook_D8SetTexture, SETTEX_PARAMS, SETTEX_ARGS, 0, Y2K_SUB_TEXTURE)

static void *g_orig_hook_D8SetRenderState;
static HRESULT WINAPI hook_D8SetRenderState SETRS_PARAMS
{
    typedef HRESULT (WINAPI *pfn) SETRS_PARAMS;
    unsigned long long t0 = y2k_rdtsc();
    HRESULT hr = ((pfn)g_orig_hook_D8SetRenderState) SETRS_ARGS;
    {
        unsigned long long elapsed = y2k_rdtsc() - t0;
        add_submit(elapsed, 0, Y2K_SUB_STATE);
        trace_d3d8_call("SetRenderState", elapsed, hr);
    }
    if (state == Y2K_D3DRS_SOFTWAREVERTEXPROCESSING) {
        sample_d3d8_vp(self, Y2K_VP_SET);
    }
    return hr;
}

static void *g_orig_hook_D9Reset;
static HRESULT WINAPI hook_D9Reset(void *self, void *params)
{
    typedef HRESULT (WINAPI *pfn)(void *, void *);
    unsigned long long t0 = y2k_rdtsc();
    HRESULT hr = ((pfn)g_orig_hook_D9Reset)(self, params);
    add_stage(1, Y2K_STAGE_RESET, y2k_rdtsc() - t0);
    report_device_event(1, "reset", hr);
    return hr;
}

static void *g_orig_hook_D9TestCooperativeLevel;
static HRESULT WINAPI hook_D9TestCooperativeLevel(void *self)
{
    typedef HRESULT (WINAPI *pfn)(void *);
    HRESULT hr = ((pfn)g_orig_hook_D9TestCooperativeLevel)(self);
    report_device_event(1, "coop", hr);
    return hr;
}

static void *g_orig_hook_D8TestCooperativeLevel;
static HRESULT WINAPI hook_D8TestCooperativeLevel(void *self)
{
    typedef HRESULT (WINAPI *pfn)(void *);
    HRESULT hr = ((pfn)g_orig_hook_D8TestCooperativeLevel)(self);
    if (InterlockedCompareExchange(&g_d3d8_trace_only, 0, 0) == 0) {
        report_device_event(0, "coop", hr);
    }
    if (FAILED(hr)) trace_d3d8_call("TestCooperativeLevel", 0, hr);
    return hr;
}

static void *g_orig_hook_D8Reset;
static HRESULT WINAPI hook_D8Reset(void *self, void *params)
{
    typedef HRESULT (WINAPI *pfn)(void *, void *);
    unsigned long long t0 = y2k_rdtsc();
    HRESULT hr = ((pfn)g_orig_hook_D8Reset)(self, params);
    unsigned long long elapsed = y2k_rdtsc() - t0;
    add_stage(0, Y2K_STAGE_RESET, elapsed);
    if (InterlockedCompareExchange(&g_d3d8_trace_only, 0, 0) == 0) {
        report_device_event(0, "reset", hr);
    }
    trace_d3d8_call("Reset", elapsed, hr);
    sample_d3d8_vp(self, Y2K_VP_RESET);
    return hr;
}

static void *g_orig_hook_D8ApplyStateBlock;
static HRESULT WINAPI hook_D8ApplyStateBlock(void *self, DWORD token)
{
    typedef HRESULT (WINAPI *pfn)(void *, DWORD);
    unsigned long long t0 = y2k_rdtsc();
    HRESULT hr = ((pfn)g_orig_hook_D8ApplyStateBlock)(self, token);
    {
        unsigned long long elapsed = y2k_rdtsc() - t0;
        add_stage(0, Y2K_STAGE_STATE, elapsed);
        trace_d3d8_call("ApplyStateBlock", elapsed, hr);
    }
    InterlockedIncrement(&g_d3d8_apply_sb_calls);
    sample_d3d8_vp(self, Y2K_VP_APPLY);
    return hr;
}

#define DEV_PATCH(slot, fn) { (slot), (void *)(fn), &g_orig_##fn }

/* IDirect3DDevice9 vtable slots (verified against MinGW d3d9.h). */
static const Y2KSlotPatch g_dev9_patch[] = {
    DEV_PATCH(3, hook_D9TestCooperativeLevel),
    DEV_PATCH(16, hook_D9Reset),
    DEV_PATCH(17, hook_D9Present),
    DEV_PATCH(41, hook_D9BeginScene),
    DEV_PATCH(42, hook_D9EndScene),
    DEV_PATCH(23, hook_D9CreateTexture),
    DEV_PATCH(26, hook_D9CreateVB),
    DEV_PATCH(27, hook_D9CreateIB),
    DEV_PATCH(28, hook_D9CreateRT),
    DEV_PATCH(36, hook_D9CreateOffscreen),
    DEV_PATCH(57, hook_D9SetRenderState),
    DEV_PATCH(65, hook_D9SetTexture),
    DEV_PATCH(81, hook_D9DrawPrimitive),
    DEV_PATCH(82, hook_D9DrawIndexedPrimitive),
    DEV_PATCH(83, hook_D9DrawPrimitiveUP),
    DEV_PATCH(84, hook_D9DrawIndexedPrimitiveUP),
};

/* IDirect3DDevice8 vtable slots (verified against MinGW d3d8.h). */
static const Y2KSlotPatch g_dev8_patch[] = {
    DEV_PATCH(3, hook_D8TestCooperativeLevel),
    DEV_PATCH(14, hook_D8Reset),
    DEV_PATCH(34, hook_D8BeginScene),
    DEV_PATCH(35, hook_D8EndScene),
    DEV_PATCH(15, hook_D8Present),
    DEV_PATCH(20, hook_D8CreateTexture),
    DEV_PATCH(23, hook_D8CreateVB),
    DEV_PATCH(24, hook_D8CreateIB),
    DEV_PATCH(25, hook_D8CreateRT),
    DEV_PATCH(50, hook_D8SetRenderState),
    DEV_PATCH(54, hook_D8ApplyStateBlock),
    DEV_PATCH(61, hook_D8SetTexture),
    DEV_PATCH(70, hook_D8DrawPrimitive),
    DEV_PATCH(71, hook_D8DrawIndexedPrimitive),
    DEV_PATCH(72, hook_D8DrawPrimitiveUP),
    DEV_PATCH(73, hook_D8DrawIndexedPrimitiveUP),
};

/* Trace-only IDirect3DDevice8 vtable slots (patched ONLY when trace file exists). */
static const Y2KSlotPatch g_dev8_trace_patch[] = {
    DEV_PATCH(42, hook_D8SetMaterial),
    DEV_PATCH(75, hook_D8CreateVertexShader),
    DEV_PATCH(76, hook_D8SetVertexShader),
    DEV_PATCH(79, hook_D8SetVertexShaderConstant),
};

static unsigned d3d8_compute_hook_mask(void *device)
{
    void **vtbl;
    unsigned mask = 0u;

    if (!device) {
        return 0u;
    }
    vtbl = *(void ***)device;
    if (!vtbl) {
        return 0u;
    }
    if (vtbl[15] == (void *)hook_D8Present) mask |= 0x001u;
    if (vtbl[42] == (void *)hook_D8SetMaterial) mask |= 0x002u;
    if (vtbl[50] == (void *)hook_D8SetRenderState) mask |= 0x004u;
    if (vtbl[54] == (void *)hook_D8ApplyStateBlock) mask |= 0x008u;
    if (vtbl[61] == (void *)hook_D8SetTexture) mask |= 0x010u;
    if (vtbl[71] == (void *)hook_D8DrawIndexedPrimitive) mask |= 0x020u;
    if (vtbl[75] == (void *)hook_D8CreateVertexShader) mask |= 0x040u;
    if (vtbl[76] == (void *)hook_D8SetVertexShader) mask |= 0x080u;
    if (vtbl[79] == (void *)hook_D8SetVertexShaderConstant) mask |= 0x100u;
    return mask;
}

static int d3d8_snapshot_frame_due(LONG seq)
{
    return seq == 2 || seq == 60 || seq == 300 || seq == 1200 ||
           seq == 1800 || seq == 2400 || seq == 3000 || seq == 3600 ||
           seq == 4800 || seq == 6000 || seq == 9000 || seq == 15000;
}

static void trace_d3d8_present_snapshot(void *device)
{
    typedef HRESULT (WINAPI *GetMaterialFn)(void *, Y2KD3DMaterial8 *);
    typedef HRESULT (WINAPI *GetVSFn)(void *, DWORD *);
    typedef HRESULT (WINAPI *GetVSConstFn)(void *, DWORD, void *, DWORD);
    LONG seq;
    DWORD saved_error, fwr = 0u;
    Y2KD3DMaterial8 mat;
    float c0[4], c72_75[16];
    DWORD cur_vs = 0u;
    HRESULT hr_mat = E_FAIL, hr_vs = E_FAIL, hr_vc0 = E_FAIL, hr_vc = E_FAIL;
    void **vtbl;
    void *init_vtbl;
    unsigned hmask;
    GetMaterialFn get_mat;
    GetVSFn get_vs;
    GetVSConstFn get_vc;
    char ranges[256];
    char line[1280];
    int rpos = 0, n;
    unsigned i;

    if (!device || !d3d8_trace_enabled()) {
        return;
    }
    seq = InterlockedCompareExchange(&g_present_sequence[0], 0, 0);
    if (!d3d8_snapshot_frame_due(seq)) {
        return;
    }
    saved_error = GetLastError();
    memset(&mat, 0, sizeof(mat));
    memset(c0, 0, sizeof(c0));
    memset(c72_75, 0, sizeof(c72_75));
    vtbl = *(void ***)device;
    init_vtbl = InterlockedCompareExchangePointer(&g_d3d8_init_vtbl, NULL, NULL);
    hmask = d3d8_compute_hook_mask(device);
    get_mat = vtbl ? (GetMaterialFn)vtbl[43] : NULL;
    get_vs = vtbl ? (GetVSFn)vtbl[77] : NULL;
    get_vc = vtbl ? (GetVSConstFn)vtbl[80] : NULL;
    if (get_mat) {
        hr_mat = get_mat(device, &mat);
    }
    if (get_vs) {
        hr_vs = get_vs(device, &cur_vs);
    }
    if (get_vc) {
        hr_vc0 = get_vc(device, 0u, c0, 1u);
        hr_vc = get_vc(device, 72u, c72_75, 4u);
    }
    ranges[0] = '\0';
    for (i = 0; i < Y2K_D3D8_VSCONST_RANGE_CAP; i++) {
        LONG packed = InterlockedCompareExchange(&g_d3d8_vsconst_ranges[i], 0, 0);
        if (packed == 0) {
            break;
        }
        {
            unsigned reg = (unsigned)(((DWORD)packed >> 16) & 0xFFFFu);
            unsigned cnt = (unsigned)((DWORD)packed & 0xFFFFu);
            int added = snprintf(ranges + rpos, sizeof(ranges) - (size_t)rpos,
                                 "%s%u+%u", rpos ? "," : "", reg, cnt);
            if (added <= 0 || (size_t)added >= sizeof(ranges) - (size_t)rpos) {
                break;
            }
            rpos += added;
        }
    }
    n = snprintf(
        line, sizeof(line),
        "[pid=%lu exe=%s frame=%ld] D3D8-STATE-SNAP "
        "vtbl=%p(init=%p) hm=0x%x "
        "setmat=%ld(nz=%ld,fail=%ld) cvs=%ld vsc=%ld(mat=%ld,mat_nz=%ld,fail=%ld) "
        "sb=%ld vs=0x%08lx getVS(hr=0x%08lx vs=0x%08lx) ranges=[%s] "
        "getMat(hr=0x%08lx d=%.3g,%.3g,%.3g,%.3g a=%.3g,%.3g,%.3g,%.3g s=%.3g,%.3g,%.3g,%.3g p=%.3g) "
        "getC0(hr=0x%08lx %.3g,%.3g,%.3g,%.3g) "
        "getC72..75(hr=0x%08lx c72=%.3g,%.3g,%.3g,%.3g c73=%.3g,%.3g,%.3g,%.3g "
        "c74=%.3g,%.3g,%.3g,%.3g c75=%.3g,%.3g,%.3g,%.3g)\r\n",
        (unsigned long)GetCurrentProcessId(), g_exe_name, (long)seq,
        (void *)vtbl, init_vtbl, hmask,
        (long)InterlockedCompareExchange(&g_d3d8_setmat_calls, 0, 0),
        (long)InterlockedCompareExchange(&g_d3d8_setmat_nz, 0, 0),
        (long)InterlockedCompareExchange(&g_d3d8_setmat_fail, 0, 0),
        (long)InterlockedCompareExchange(&g_d3d8_createvs_calls, 0, 0),
        (long)InterlockedCompareExchange(&g_d3d8_vsconst_calls, 0, 0),
        (long)InterlockedCompareExchange(&g_d3d8_vsconst_mat_calls, 0, 0),
        (long)InterlockedCompareExchange(&g_d3d8_vsconst_mat_nz, 0, 0),
        (long)InterlockedCompareExchange(&g_d3d8_vsconst_fail, 0, 0),
        (long)InterlockedCompareExchange(&g_d3d8_apply_sb_calls, 0, 0),
        (unsigned long)(DWORD)InterlockedCompareExchange(&g_d3d8_last_vs_handle, 0, 0),
        (unsigned long)(DWORD)hr_vs, (unsigned long)cur_vs,
        ranges, (unsigned long)(DWORD)hr_mat,
        (double)mat.diffuse[0], (double)mat.diffuse[1],
        (double)mat.diffuse[2], (double)mat.diffuse[3],
        (double)mat.ambient[0], (double)mat.ambient[1],
        (double)mat.ambient[2], (double)mat.ambient[3],
        (double)mat.specular[0], (double)mat.specular[1],
        (double)mat.specular[2], (double)mat.specular[3],
        (double)mat.power, (unsigned long)(DWORD)hr_vc0,
        (double)c0[0], (double)c0[1], (double)c0[2], (double)c0[3],
        (unsigned long)(DWORD)hr_vc,
        (double)c72_75[0], (double)c72_75[1], (double)c72_75[2], (double)c72_75[3],
        (double)c72_75[4], (double)c72_75[5], (double)c72_75[6], (double)c72_75[7],
        (double)c72_75[8], (double)c72_75[9], (double)c72_75[10], (double)c72_75[11],
        (double)c72_75[12], (double)c72_75[13], (double)c72_75[14], (double)c72_75[15]);
    if (n > 0 && (size_t)n < sizeof(line)) {
        fwr = append_d3d8_trace_data_status(line, (DWORD)n);
    } else {
        fwr = 0xE0000008u;
    }
    if (InterlockedCompareExchange(&g_d3d8_trace_only, 0, 0) == 0) {
        char cmd[320], reply[64];
        int rn;

        rn = snprintf(
            cmd, sizeof(cmd),
            "log y2kbox-telem-d3d8snap pid=%lu exe=%s f=%ld vtbl=%p init=%p hm=0x%x "
            "sm=%ld cvs=%ld vsc=%ld(m=%ld,nz=%ld) sb=%ld vs=%08lx gvs=%08lx(%08lx) fwr=%lx",
            (unsigned long)GetCurrentProcessId(), g_exe_name, (long)seq,
            (void *)vtbl, init_vtbl, hmask,
            (long)InterlockedCompareExchange(&g_d3d8_setmat_calls, 0, 0),
            (long)InterlockedCompareExchange(&g_d3d8_createvs_calls, 0, 0),
            (long)InterlockedCompareExchange(&g_d3d8_vsconst_calls, 0, 0),
            (long)InterlockedCompareExchange(&g_d3d8_vsconst_mat_calls, 0, 0),
            (long)InterlockedCompareExchange(&g_d3d8_vsconst_mat_nz, 0, 0),
            (long)InterlockedCompareExchange(&g_d3d8_apply_sb_calls, 0, 0),
            (unsigned long)(DWORD)InterlockedCompareExchange(&g_d3d8_last_vs_handle, 0, 0),
            (unsigned long)cur_vs, (unsigned long)(DWORD)hr_vs, (unsigned long)fwr);
        if (rn > 0 && (size_t)rn < sizeof(cmd)) {
            y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
        }
        rn = snprintf(
            cmd, sizeof(cmd),
            "log y2kbox-telem-d3d8mat pid=%lu f=%ld mhr=%08lx d=%.2g,%.2g,%.2g,%.2g "
            "a=%.2g,%.2g,%.2g,%.2g vhr=%08lx c0=%.2g,%.2g "
            "c72=%.2g,%.2g,%.2g,%.2g c73=%.2g,%.2g,%.2g,%.2g "
            "c74=%.2g,%.2g,%.2g,%.2g c75=%.2g,%.2g,%.2g,%.2g",
            (unsigned long)GetCurrentProcessId(), (long)seq,
            (unsigned long)(DWORD)hr_mat,
            (double)mat.diffuse[0], (double)mat.diffuse[1],
            (double)mat.diffuse[2], (double)mat.diffuse[3],
            (double)mat.ambient[0], (double)mat.ambient[1],
            (double)mat.ambient[2], (double)mat.ambient[3],
            (unsigned long)(DWORD)hr_vc, (double)c0[0], (double)c0[1],
            (double)c72_75[0], (double)c72_75[1], (double)c72_75[2], (double)c72_75[3],
            (double)c72_75[4], (double)c72_75[5], (double)c72_75[6], (double)c72_75[7],
            (double)c72_75[8], (double)c72_75[9], (double)c72_75[10], (double)c72_75[11],
            (double)c72_75[12], (double)c72_75[13], (double)c72_75[14], (double)c72_75[15]);
        if (rn > 0 && (size_t)rn < sizeof(cmd)) {
            y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
        }
        {
            Y2KD3D8VsConstStats vs_st;
            y2kbox_d3d8_vsconst_get_stats(&vs_st);
            rn = snprintf(
                cmd, sizeof(cmd),
                "log y2kbox-telem-d3d8sync pid=%lu f=%ld sc=%lu/%lu"
                "(i=%lu,sb=%lu,dc=%lu,fs=%lu,vt=%lu) sb=%lu/%lu/%lu/%lu dc=%lu vr=%lu",
                (unsigned long)GetCurrentProcessId(), (long)seq,
                vs_st.sync_calls, vs_st.sync_regs,
                vs_st.sync_init, vs_st.sync_sb, vs_st.sync_decl,
                vs_st.sync_fvf_swvp, vs_st.sync_vtbl,
                vs_st.sb_begin, vs_st.sb_end, vs_st.sb_apply, vs_st.sb_create,
                vs_st.decl_const_shaders, vs_st.vtbl_repairs);
            if (rn > 0 && (size_t)rn < sizeof(cmd)) {
                y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
            }
        }
        if (vtbl && (hmask & 0x1ffu) != 0x1ffu &&
            InterlockedCompareExchange(&g_d3d8_vtbl_drift_logged, 1, 0) == 0) {
            rn = snprintf(
                cmd, sizeof(cmd),
                "log y2kbox-telem-d3d8vtbl pid=%lu f=%ld vtbl=%p "
                "s42=%p s50=%p s54=%p s61=%p s75=%p s76=%p s79=%p",
                (unsigned long)GetCurrentProcessId(), (long)seq, (void *)vtbl,
                vtbl[42], vtbl[50], vtbl[54], vtbl[61], vtbl[75], vtbl[76], vtbl[79]);
            if (rn > 0 && (size_t)rn < sizeof(cmd)) {
                y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
            }
        }
    }
    SetLastError(saved_error);
}

static int patch_device(void *dev, const Y2KSlotPatch *tbl, size_t n)
{
    size_t i;
    int patched = 1;
    for (i = 0; i < n; i++) {
        y2kbox_patch_vtable_slot(dev, tbl[i].slot, tbl[i].hook, tbl[i].orig);
        if ((*(void ***)dev)[tbl[i].slot] != tbl[i].hook) {
            patched = 0;
        }
    }
    return patched;
}

typedef struct {
    UINT width, height, format, backbuffer_count, multisample_type, swap_effect;
    HWND device_window;
    BOOL windowed, enable_auto_depth_stencil;
    UINT auto_depth_stencil_format;
    DWORD flags;
    UINT fullscreen_refresh_rate, presentation_interval;
} Y2KPresentParameters;

static void report_device_init(const char *api, DWORD behavior, int patched,
                               UINT adapter, UINT type, HWND focus_window,
                               const void *parameters, unsigned long long elapsed)
{
    char cmd[320], reply[128];
    DWORD saved_error = GetLastError();
    int n, rpc_ok;

    {
        const Y2KPresentParameters *p = (const Y2KPresentParameters *)parameters;
        n = snprintf(cmd, sizeof(cmd),
                 "log y2kbox-telem-init pid=%lu born=%llu exe=%s api=%s a=%u dt=%u "
                 "f=%p w=%p b=%08lx p=%ux%u fmt=%u n=%u ms=%u sw=%u "
                 "win=%u ds=%u df=%u fl=%08lx hz=%u pi=%08lx kc=%lu h=%s",
                 (unsigned long)GetCurrentProcessId(), g_process_start_time, g_exe_name, api,
                 adapter, type, focus_window, p ? p->device_window : NULL,
                 (unsigned long)behavior, p ? p->width : 0, p ? p->height : 0,
                 p ? p->format : 0, p ? p->backbuffer_count : 0,
                 p ? p->multisample_type : 0, p ? p->swap_effect : 0,
                 p ? p->windowed : 0, p ? p->enable_auto_depth_stencil : 0,
                 p ? p->auto_depth_stencil_format : 0, (unsigned long)(p ? p->flags : 0),
                 p ? p->fullscreen_refresh_rate : 0,
                 (unsigned long)(p ? p->presentation_interval : 0),
                 (unsigned long)(elapsed / 1000ull), patched ? "ok" : "partial");
    if (n <= 0 || (size_t)n >= sizeof(cmd)) {
        SetLastError(saved_error);
        return;
    }
    }
    rpc_ok = y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
    if (!rpc_ok || reply[0] != '1') {
        OutputDebugStringA("y2kbox-telem-init: RPCI log request failed\n");
    }
    SetLastError(saved_error);
}

static void trace_d3d8_create_device(UINT adapter, UINT type, DWORD behavior,
                                     const void *parameters,
                                     unsigned long long elapsed, HRESULT hr,
                                     int patched)
{
    const Y2KPresentParameters *p = (const Y2KPresentParameters *)parameters;
    char line[512];
    LONG record;
    int n;

    if (!d3d8_trace_enabled()) {
        return;
    }
    record = InterlockedIncrement(&g_d3d8_trace_records);
    if (record > Y2K_D3D8_TRACE_MAX_RECORDS) {
        return;
    }
    trace_d3d8_kernel_module_map();
    trace_d3d8_user_module_map_once();
    n = snprintf(
        line, sizeof(line),
        "[pid=%lu born=%llu exe=%s tid=%lu] CreateDevice(d3d8) adapter=%u "
        "type=%u behavior=0x%08lx size=%ux%u fmt=%u win=%u sw=%u pi=0x%08lx "
        "cycles=%llu hr=0x%08lx hooks=%s\r\n",
        (unsigned long)GetCurrentProcessId(), g_process_start_time, g_exe_name,
        (unsigned long)GetCurrentThreadId(), adapter, type,
        (unsigned long)behavior, p ? p->width : 0u, p ? p->height : 0u,
        p ? p->format : 0u, p ? (unsigned)p->windowed : 0u,
        p ? p->swap_effect : 0u,
        (unsigned long)(p ? p->presentation_interval : 0u), elapsed,
        (unsigned long)(DWORD)hr, patched ? "ok" : "partial");
    if (n <= 0 || (size_t)n >= sizeof(line)) {
        return;
    }
    append_d3d8_trace_data(line, (DWORD)n);
}

/* ---- CreateDevice hooks ---- */

#define CREATEDEV_HOOK(fn, API, TBL, SAMPLE) \
    static void *g_orig_##fn; \
    static HRESULT WINAPI fn(void *self, UINT adapter, UINT type, HWND wnd, \
                             DWORD behavior, void *pp, void **out) \
    { \
        typedef HRESULT (WINAPI *fn##_pfn)(void *, UINT, UINT, HWND, DWORD, \
                                           void *, void **); \
        unsigned long long t0 = y2k_rdtsc(); \
        HRESULT hr = ((fn##_pfn)g_orig_##fn)(self, adapter, type, wnd, behavior, \
                                             pp, out); \
        unsigned long long elapsed = y2k_rdtsc() - t0; \
        int patched = 0; \
        if (SUCCEEDED(hr) && out && *out) { \
            InterlockedExchange(&g_d3d_device_created, 1); \
            g_api = (API); \
            g_behavior = behavior; \
            patched = patch_device(*out, TBL, sizeof(TBL) / sizeof(TBL[0])); \
            SAMPLE; \
            if ((API)[3] != '8' || \
                InterlockedCompareExchange(&g_d3d8_trace_only, 0, 0) == 0) { \
                report_device_init(API, behavior, patched, adapter, type, wnd, \
                                   pp, elapsed); \
            } \
        } \
        if ((API)[3] == '8') { \
            trace_d3d8_create_device(adapter, type, behavior, pp, elapsed, hr, \
                                     patched); \
            trace_d3d8_call("CreateDevice", elapsed, hr); \
        } \
        return hr; \
    }

CREATEDEV_HOOK(hook_D9CreateDevice, "d3d9", g_dev9_patch, (void)0)
static volatile LONG g_d3d8_dev_patched = 0;

static void on_d3d8_device_created(void *device)
{
    if (device) {
        InterlockedExchange(&g_d3d8_dev_patched, 1);
    }
    sample_d3d8_vp(device, Y2K_VP_INITIAL);
    if (!device || !d3d8_trace_enabled()) {
        return;
    }
    InterlockedExchangePointer(&g_d3d8_init_vtbl, *(void ***)device);
    (void)patch_device(device, g_dev8_trace_patch,
                       sizeof(g_dev8_trace_patch) / sizeof(g_dev8_trace_patch[0]));
    trace_d3d8_caps(device);
}

CREATEDEV_HOOK(hook_D8CreateDevice, "d3d8", g_dev8_patch,
               on_d3d8_device_created(*out))

/* ---- Enable gate ---- */

static void capture_exe_name(void)
{
    char path[MAX_PATH];
    const char *base;
    FILETIME creation_time, exit_time, kernel_time, user_time;
    ULARGE_INTEGER process_start_time;
    size_t i;

    if (InterlockedCompareExchange(&g_exe_name_captured, 1, 0) != 0) {
        return;
    }
    if (GetModuleFileNameA(NULL, path, sizeof(path)) == 0) {
        return;
    }
    if (GetProcessTimes(GetCurrentProcess(), &creation_time, &exit_time,
                        &kernel_time, &user_time)) {
        process_start_time.LowPart = creation_time.dwLowDateTime;
        process_start_time.HighPart = creation_time.dwHighDateTime;
        g_process_start_time = process_start_time.QuadPart;
    }
    path[sizeof(path) - 1] = '\0';
    base = strrchr(path, '\\');
    base = base ? (base + 1) : path;
    for (i = 0; base[i] && i < sizeof(g_exe_name) - 1; i++) {
        unsigned char c = (unsigned char)base[i];
        g_exe_name[i] = (c > ' ' && c < 0x7F) ? (char)c : '_';
    }
    g_exe_name[i] = '\0';
}

int y2kbox_d3d_perf_enabled(void)
{
    LONG st = InterlockedCompareExchange(&g_enabled_state, 0, 0);

    if (st == 0) {
        char reply[64];
        DWORD attrs;

        /* An explicit host value wins; the file is only a fallback. */
        if (y2kbox_vmport_rpci(Y2KBOX_TELEM_GUESTINFO, reply, sizeof(reply)) &&
            reply[0] == '1' && reply[1] == ' ' &&
            (reply[2] == '0' || reply[2] == '1')) {
            st = (reply[2] == '1') ? 2 : 1;
        } else {
            attrs = GetFileAttributesA(Y2KBOX_TELEM_FLAG_PATH);
            st = (attrs != INVALID_FILE_ATTRIBUTES &&
                  !(attrs & FILE_ATTRIBUTE_DIRECTORY)) ? 2 : 1;
        }
        if (st == 2) {
            attrs = GetFileAttributesA(Y2KBOX_DISCARD_PROBE_PATH);
            if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
                InterlockedExchange(&g_discard_probe_enabled, 1);
            }
            capture_exe_name();
        }
        InterlockedExchange(&g_enabled_state, st);
    }
    return st == 2;
}

/* IDirect3D9::CreateDevice = slot 16, IDirect3D8::CreateDevice = slot 15. */
void y2kbox_d3d_perf_attach_d3d9(void *d3d9_obj)
{
    if (d3d9_obj && y2kbox_d3d_perf_enabled()) {
        y2kbox_patch_vtable_slot(d3d9_obj, 16, (void *)hook_D9CreateDevice,
                                 &g_orig_hook_D9CreateDevice);
    }
}

void y2kbox_d3d_perf_attach_d3d8(void *d3d8_obj)
{
    int perf, trace;

    if (!d3d8_obj) {
        return;
    }
    perf = y2kbox_d3d_perf_enabled();
    trace = d3d8_trace_enabled();
    if (perf || trace) {
        InterlockedExchange(&g_d3d8_trace_only, (!perf && trace) ? 1 : 0);
        y2kbox_patch_vtable_slot(d3d8_obj, 15, (void *)hook_D8CreateDevice,
                                 &g_orig_hook_D8CreateDevice);
    }
}

int y2kbox_d3d_perf_is_d3d8_slot_hook(size_t slot, const void *fn)
{
    size_t i;

    if (!fn) {
        return 0;
    }
    for (i = 0; i < sizeof(g_dev8_patch) / sizeof(g_dev8_patch[0]); i++) {
        if (g_dev8_patch[i].slot == slot && g_dev8_patch[i].hook == fn) {
            return 1;
        }
    }
    for (i = 0; i < sizeof(g_dev8_trace_patch) / sizeof(g_dev8_trace_patch[0]); i++) {
        if (g_dev8_trace_patch[i].slot == slot && g_dev8_trace_patch[i].hook == fn) {
            return 1;
        }
    }
    return 0;
}

void y2kbox_d3d_perf_repatch_d3d8_device(void *device)
{
    if (!device || InterlockedCompareExchange(&g_d3d8_dev_patched, 0, 0) == 0) {
        return;
    }
    (void)patch_device(device, g_dev8_patch,
                       sizeof(g_dev8_patch) / sizeof(g_dev8_patch[0]));
    if (d3d8_trace_enabled()) {
        (void)patch_device(device, g_dev8_trace_patch,
                           sizeof(g_dev8_trace_patch) /
                           sizeof(g_dev8_trace_patch[0]));
    }
}

void y2kbox_d3d_perf_record_ddraw_init(
    unsigned dd_ver, DWORD width, DWORD height, DWORD bpp,
    DWORD caps, HRESULT hr)
{
    char cmd[320], reply[64];
    int n;
    DWORD saved_error;

    if (!y2kbox_d3d_perf_enabled()) {
        return;
    }
    if (InterlockedIncrement(&g_ddraw_init_records) > 8) {
        return;
    }
    if (InterlockedCompareExchange(&g_d3d_device_created, 0, 0) == 0) {
        g_api = "ddraw";
    }
    saved_error = GetLastError();
    n = snprintf(cmd, sizeof(cmd),
                 "log y2kbox-telem-init pid=%lu born=%llu exe=%s api=ddraw "
                 "ver=%u w=%lu h=%lu bpp=%lu caps=0x%08lx hr=0x%08lx",
                 (unsigned long)GetCurrentProcessId(), g_process_start_time,
                 g_exe_name, dd_ver, (unsigned long)width, (unsigned long)height,
                 (unsigned long)bpp, (unsigned long)caps, (unsigned long)(DWORD)hr);
    if (n > 0 && (size_t)n < sizeof(cmd)) {
        y2kbox_vmport_rpci(cmd, reply, sizeof(reply));
    }
    SetLastError(saved_error);
}

void y2kbox_d3d_perf_record_ddraw_present(
    unsigned long long t0, unsigned long long dur)
{
    if (!y2kbox_d3d_perf_enabled()) {
        return;
    }
    if (InterlockedCompareExchange(&g_d3d_device_created, 0, 0) == 0) {
        g_api = "ddraw";
    }
    InterlockedIncrement(&g_ddraw_present_sequence);
    stat_lock();
    if (g_ddraw_last_present_t0 != 0 && t0 >= g_ddraw_last_present_t0) {
        unsigned long long frame = t0 - g_ddraw_last_present_t0;
        unsigned slot = g_ddraw_frame_sample_next++ % Y2K_FRAME_SAMPLE_CAP;
        g_frames++;
        g_frame_sum += frame;
        if (frame > g_frame_max) {
            g_frame_max = frame;
        }
        g_ddraw_frame_samples[slot] = frame;
        if (g_ddraw_frame_sample_count < Y2K_FRAME_SAMPLE_CAP) {
            g_ddraw_frame_sample_count++;
        }
    }
    g_ddraw_last_present_t0 = t0;
    g_submit_sum += dur;
    g_present_sum += dur;
    stat_unlock();

    if (InterlockedCompareExchange(&g_flusher_started, 1, 0) == 0) {
        HANDLE th = CreateThread(NULL, 0, telemetry_flusher, NULL, 0, NULL);
        if (th) {
            CloseHandle(th);
        } else {
            InterlockedExchange(&g_flusher_started, 0);
        }
    }
}

void y2kbox_d3d_perf_record_ddraw_blt(unsigned long long dur)
{
    if (!y2kbox_d3d_perf_enabled()) {
        return;
    }
    stat_lock();
    g_draws++;
    g_submit_sum += dur;
    stat_unlock();
}

void y2kbox_d3d_perf_record_ddraw_lock(unsigned long long dur)
{
    if (!y2kbox_d3d_perf_enabled()) {
        return;
    }
    stat_lock();
    g_locks++;
    g_lock_sum += dur;
    stat_unlock();
}
