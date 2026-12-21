/* Standalone MinGW test: compile this file and run the resulting EXE on XP or Wine. */
#include <limits.h>
#include <stdio.h>
#include "y2kbox_d3d_perf.c"

static unsigned rpc_calls, patch_calls;
static char last_rpc[384];
static char last_reply[64];
static char rpc_history[4][384];
static int fail_rpc, in_fake_lock, rpc_in_fake_lock;
static HRESULT fake_lock_result = E_FAIL;
static DWORD fake_vp;
static int fail_vp_query;
static int fail_device_call;

void y2kbox_patch_vtable_slot(void *obj, size_t slot, void *hook, void **orig)
{
    (void)obj; (void)slot; (void)hook; (void)orig;
    patch_calls++;
}

int y2kbox_vmport_rpci(const char *cmd, char *out, size_t cap)
{
    if (in_fake_lock) {
        rpc_in_fake_lock = 1;
    }
    if (rpc_calls < 4) {
        y2kbox_copy_str(rpc_history[rpc_calls], sizeof(rpc_history[0]), cmd);
    }
    rpc_calls++;
    y2kbox_copy_str(last_rpc, sizeof(last_rpc), cmd);
    y2kbox_copy_str(last_reply, sizeof(last_reply), "1 0");
    y2kbox_copy_str(out, cap, last_reply);
    return !fail_rpc;
}

static HRESULT WINAPI fake_buffer_lock(void *self, UINT off, UINT size,
                                       void **data, DWORD flags)
{
    (void)self; (void)off; (void)size; (void)data; (void)flags;
    in_fake_lock = 1;
    SetLastError(456);
    in_fake_lock = 0;
    return fake_lock_result;
}

static HRESULT WINAPI fake_texture_lock(void *self, UINT level, void *lr,
                                        const RECT *rect, DWORD flags)
{
    (void)self; (void)level; (void)lr; (void)rect; (void)flags;
    return S_OK;
}

static HRESULT WINAPI fake_surface_lock(void *self, void *lr,
                                        const RECT *rect, DWORD flags)
{
    (void)self; (void)lr; (void)rect; (void)flags;
    return S_OK;
}

static HRESULT WINAPI fake_get_state(void *self, UINT state, DWORD *value)
{
    (void)self;
    if (fail_vp_query || state != Y2K_D3DRS_SOFTWAREVERTEXPROCESSING) {
        return E_FAIL;
    }
    *value = fake_vp;
    SetLastError(999);
    return S_OK;
}

static HRESULT WINAPI fake_set_state(void *self, UINT state, DWORD value)
{
    (void)self;
    if (state == Y2K_D3DRS_SOFTWAREVERTEXPROCESSING) {
        fake_vp = value;
    }
    return S_OK;
}

static HRESULT WINAPI fake_unlock(void *self)
{
    (void)self;
    return S_OK;
}

static HRESULT WINAPI fake_scene(void *self)
{
    (void)self;
    return S_OK;
}

static HRESULT WINAPI fake_draw(void *self, UINT type, UINT start, UINT count)
{
    (void)self; (void)type; (void)start; (void)count;
    return S_OK;
}

static HRESULT WINAPI fake_cooperative(void *self)
{
    (void)self;
    return fail_device_call ? E_FAIL : S_OK;
}

static HRESULT WINAPI fake_reset(void *self, void *params)
{
    (void)self; (void)params;
    if (fail_device_call) {
        return E_FAIL;
    }
    fake_vp = 0;
    return S_OK;
}

static HRESULT WINAPI fake_apply(void *self, DWORD token)
{
    (void)self;
    if (fail_device_call) {
        return E_FAIL;
    }
    fake_vp = token;
    return S_OK;
}

static char stack_test_text[192];
static char stack_test_status[24];

static __attribute__((noinline)) void stack_capture_inner(void)
{
    volatile int keep_frame = 0;
    format_d3d8_user_stack(stack_test_text, sizeof(stack_test_text),
                           stack_test_status, sizeof(stack_test_status));
    keep_frame++;
    (void)keep_frame;
}

static __attribute__((noinline)) void stack_capture_outer(void)
{
    volatile int keep_frame = 0;
    stack_capture_inner();
    keep_frame++;
    (void)keep_frame;
}

static DWORD WINAPI producer(void *arg)
{
    unsigned i;
    (void)arg;
    for (i = 0; i < 10000; i++) {
        add_lock(123, 1, 0, Y2K_LOCK_VB, Y2K_D3DLOCK_DISCARD);
    }
    return 0;
}

int main(void)
{
    char objects[8193];
    void *first = &objects[0], *collision = &objects[8192];
    HANDLE threads[4];
    unsigned long long count = 0, cycles = 0;
    Y2KLockBucket max[2][Y2K_LOCK_TYPES][Y2K_LOCK_FLAGS] = {{{{0}}}};
    Y2KLockBucket submit[2][Y2K_SUB_TYPES] = {{{0}}};
    unsigned long long vp[Y2K_VP_SOURCES][Y2K_VP_VALUES] = {{0}};
    void *device_slots[52] = {0};
    void **device = device_slots;
    unsigned i;
    DWORD wait;

    if (cpu_delta_x10(10000000ull, 0, 1000) != 1000 ||
        cpu_delta_x10(5000000ull, 0, 1000) != 500 ||
        cpu_delta_x10(100ull, 200ull, 1000) != 0 ||
        cpu_delta_x10(100ull, 0, 0) != 0) {
        return 21;
    }

    stack_capture_outer();
    if ((strcmp(stack_test_status, "ok") != 0 &&
         strcmp(stack_test_status, "partial") != 0) ||
        !stack_test_text[0] || strcmp(stack_test_text, "unavailable") == 0) {
        fprintf(stderr, "D3D8 stack capture failed: status=%s frames=%s\n",
                stack_test_status, stack_test_text);
        return 35;
    }

    y2kbox_d3d_perf_attach_d3d8(first);
    if (patch_calls || g_enabled_state != 1) {
        {
            char diagnostic[512];
            DWORD written = 0;
            int n = snprintf(diagnostic, sizeof(diagnostic),
                "telemetry gating test failed: patch_calls=%u enabled_state=%ld rpc_calls=%u command=%s response=%s\r\n",
                patch_calls, (long)g_enabled_state, rpc_calls,
                rpc_calls ? last_rpc : "(no RPC)",
                rpc_calls ? last_reply : "(no response)");
            if (n > 0 && (size_t)n < sizeof(diagnostic)) {
                HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
                HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
                if (out && out != INVALID_HANDLE_VALUE) WriteFile(out, diagnostic, (DWORD)n, &written, NULL);
                if (err && err != INVALID_HANDLE_VALUE) WriteFile(err, diagnostic, (DWORD)n, &written, NULL);
            }
            fflush(stdout);
            fflush(stderr);
        }
        return 101;
    }
    note_resource(first, K_VB8, 1);
    note_resource(collision, K_VB8, 1);
    note_resource(first, K_VB8, 0);
    if (res_is_tracked(first) || !res_is_tracked(collision)) {
        return 2;
    }
    g_orig_hook_VB8Lock = (void *)fake_buffer_lock;
    g_orig_hook_IB9Lock = (void *)fake_buffer_lock;
    g_orig_hook_Tex9Lock = (void *)fake_texture_lock;
    g_orig_hook_Surf8Lock = (void *)fake_surface_lock;
    if (hook_VB8Lock(first, 0, 0, NULL, Y2K_D3DLOCK_DISCARD) != E_FAIL ||
        hook_IB9Lock(first, 0, 0, NULL, Y2K_D3DLOCK_NOOVERWRITE) != E_FAIL ||
        hook_Tex9Lock(first, 0, NULL, NULL,
                      Y2K_D3DLOCK_DISCARD | Y2K_D3DLOCK_NOOVERWRITE) != S_OK ||
        hook_Surf8Lock(first, NULL, NULL, 0) != S_OK ||
        g_lock_breakdown[0][Y2K_LOCK_VB][Y2K_LOCK_DISCARD].count != 1 ||
        g_lock_breakdown[1][Y2K_LOCK_IB][Y2K_LOCK_NOOVERWRITE].count != 1 ||
        g_lock_breakdown[1][Y2K_LOCK_SURFACE][Y2K_LOCK_BOTH].count != 1 ||
        g_lock_breakdown[0][Y2K_LOCK_SURFACE][Y2K_LOCK_OTHER].count != 1 ||
        g_locks != 0) {
        return 3;
    }
    memset(g_lock_breakdown, 0, sizeof(g_lock_breakdown));
    for (i = 0; i < 4; i++) {
        threads[i] = CreateThread(NULL, 0, producer, NULL, 0, NULL);
        if (!threads[i]) {
            return 4;
        }
    }
    while ((wait = WaitForMultipleObjects(4, threads, TRUE, 0)) == WAIT_TIMEOUT) {
        stat_lock();
        count += g_lock_breakdown[0][Y2K_LOCK_VB][Y2K_LOCK_DISCARD].count;
        cycles += g_lock_breakdown[0][Y2K_LOCK_VB][Y2K_LOCK_DISCARD].cycles;
        memset(g_lock_breakdown, 0, sizeof(g_lock_breakdown));
        stat_unlock();
        Sleep(0);
    }
    if (wait != WAIT_OBJECT_0) {
        return 5;
    }
    stat_lock();
    count += g_lock_breakdown[0][Y2K_LOCK_VB][Y2K_LOCK_DISCARD].count;
    cycles += g_lock_breakdown[0][Y2K_LOCK_VB][Y2K_LOCK_DISCARD].cycles;
    stat_unlock();
    for (i = 0; i < 4; i++) {
        CloseHandle(threads[i]);
    }
    if (count != 40000 || cycles != 40000 * 123ull) {
        return 6;
    }
    for (i = 0; i < Y2K_LOCK_FLAGS; i++) {
        max[1][Y2K_LOCK_SURFACE][i].count = ULLONG_MAX;
        max[1][Y2K_LOCK_SURFACE][i].cycles = ULLONG_MAX;
    }
    rpc_calls = 0;
    report_lock_breakdown(max, 0xfffffffful);
    if (rpc_calls != 1 || strlen(last_rpc) >= sizeof(last_rpc) ||
        !strstr(last_rpc, "api=9 ") || !strstr(last_rpc, "type=ts") ||
        !strstr(last_rpc, "18446744073709551615/18446744073709551615") ||
        !strstr(last_rpc, "partial=1")) {
        fprintf(stderr,
                "lock breakdown serialization failed: rpc_calls=%u len=%lu "
                "api=%d max_value=%d partial=%d command=%s\\n",
                rpc_calls, (unsigned long)strlen(last_rpc),
                strstr(last_rpc, "api=9 ") != NULL,
                strstr(last_rpc, "18446744073709551615/18446744073709551615") != NULL,
                strstr(last_rpc, "partial=1") != NULL, last_rpc);
        return 7;
    }
    device_slots[51] = (void *)fake_get_state;
    g_orig_hook_D8SetRenderState = (void *)fake_set_state;
    g_orig_hook_D8Reset = (void *)fake_reset;
    g_orig_hook_D8ApplyStateBlock = (void *)fake_apply;
    SetLastError(123);
    sample_d3d8_vp(&device, Y2K_VP_INITIAL);
    if (GetLastError() != 123 ||
        hook_D8SetRenderState(&device, Y2K_D3DRS_SOFTWAREVERTEXPROCESSING, 1) != S_OK ||
        hook_D8Reset(&device, NULL) != S_OK ||
        hook_D8ApplyStateBlock(&device, 1) != S_OK) {
        return 8;
    }
    sample_d3d8_vp(&device, Y2K_VP_PRESENT);
    fail_vp_query = 1;
    sample_d3d8_vp(&device, Y2K_VP_PRESENT);
    fail_device_call = 1;
    if (hook_D8Reset(&device, NULL) != E_FAIL ||
        hook_D8ApplyStateBlock(&device, 0) != E_FAIL) {
        return 9;
    }
    if (g_vp_samples[Y2K_VP_INITIAL][Y2K_VP_OFF] != 1 ||
        g_vp_samples[Y2K_VP_SET][Y2K_VP_ON] != 1 ||
        g_vp_samples[Y2K_VP_RESET][Y2K_VP_OFF] != 1 ||
        g_vp_samples[Y2K_VP_APPLY][Y2K_VP_ON] != 1 ||
        g_vp_samples[Y2K_VP_RESET][Y2K_VP_UNKNOWN] != 1 ||
        g_vp_samples[Y2K_VP_APPLY][Y2K_VP_UNKNOWN] != 1 ||
        g_vp_samples[Y2K_VP_PRESENT][Y2K_VP_ON] != 1 ||
        g_vp_samples[Y2K_VP_PRESENT][Y2K_VP_UNKNOWN] != 1) {
        return 9;
    }
    add_submit(400, 0, Y2K_SUB_DRAW);
    add_submit(80, 0, Y2K_SUB_TEXTURE);
    if (g_submit_breakdown[0][Y2K_SUB_DRAW].cycles != 400 ||
        g_submit_breakdown[0][Y2K_SUB_TEXTURE].cycles != 80 ||
        g_submit_breakdown[0][Y2K_SUB_STATE].count != 1) {
        return 10;
    }
    submit[0][Y2K_SUB_DRAW].count = ULLONG_MAX;
    submit[0][Y2K_SUB_DRAW].cycles = ULLONG_MAX;
    rpc_calls = 0;
    report_submit_breakdown(submit, 0xfffffffful);
    if (rpc_calls != 1 || !strstr(last_rpc, "api=8 ") ||
        !strstr(last_rpc, "seq=") ||
        !strstr(last_rpc, "d=18446744073709551615/")) {
        return 11;
    }
    vp[Y2K_VP_APPLY][Y2K_VP_UNKNOWN] = 1;
    rpc_calls = 0;
    report_vp_samples(vp, 0xfffffffful);
    if (rpc_calls != 1 || !strstr(last_rpc, "src=apply") ||
        !strstr(last_rpc, "unknown=1 partial=1")) {
        return 12;
    }
    InterlockedExchange(&g_discard_probe_enabled, 1);
    InterlockedExchange(&g_discard_probe_last_tick, (LONG)(GetTickCount() - 1000));
    rpc_calls = 0;
    if (hook_VB8Lock(first, 17, 81, NULL, Y2K_D3DLOCK_DISCARD) != E_FAIL ||
        rpc_calls != 2 || rpc_in_fake_lock || GetLastError() != 456 ||
        !strstr(rpc_history[0], "y2kbox-telem-discard begin") ||
        !strstr(rpc_history[0], "api=8 type=vb") ||
        !strstr(rpc_history[0], "off=17 size=81 flags=0x00002000") ||
        !strstr(rpc_history[1], "y2kbox-telem-discard end") ||
        !strstr(rpc_history[1], "tsc_start=") ||
        !strstr(rpc_history[1], "tsc_end=") ||
        !strstr(rpc_history[1], "hr=0x80004005") ||
        !strstr(rpc_history[1], "begin_rpc=1")) {
        return 13;
    }
    rpc_calls = 0;
    hook_VB8Lock(first, 0, 0, NULL, Y2K_D3DLOCK_DISCARD);
    if (rpc_calls != 0) {
        return 14;
    }
    InterlockedExchange(&g_discard_probe_last_tick, (LONG)(GetTickCount() - 1000));
    fail_rpc = 1;
    rpc_calls = 0;
    hook_VB8Lock(first, 0, 0, NULL, Y2K_D3DLOCK_DISCARD);
    if (rpc_calls != 2 || !strstr(rpc_history[1], "begin_rpc=0") ||
        g_discard_probe_busy) {
        return 15;
    }
    fail_rpc = 0;
    InterlockedExchange(&g_discard_probe_busy, 1);
    rpc_calls = 0;
    hook_VB8Lock(first, 0, 0, NULL, Y2K_D3DLOCK_DISCARD);
    InterlockedExchange(&g_discard_probe_busy, 0);
    if (rpc_calls != 0) {
        return 16;
    }
    rpc_calls = 0;
    discard_probe_end(1, 1, 100, 99, E_FAIL);
    if (rpc_calls != 1 || !strstr(last_rpc, "slow=unknown")) {
        return 17;
    }
    rpc_calls = 0;
    discard_probe_end(2, 1, 0, Y2KBOX_DISCARD_SLOW_CYCLES, S_OK);
    if (rpc_calls != 1 || !strstr(last_rpc, "slow=1") ||
        !strstr(last_rpc, "hr=0x00000000")) {
        return 18;
    }
    InterlockedExchange(&g_discard_probe_last_tick, (LONG)(GetTickCount() - 1000));
    fake_lock_result = S_OK;
    rpc_calls = 0;
    if (hook_IB9Lock(first, 9, 0, NULL, Y2K_D3DLOCK_DISCARD) != S_OK ||
        rpc_calls != 2 || !strstr(rpc_history[0], "api=9 type=ib") ||
        !strstr(rpc_history[1], "hr=0x00000000")) {
        return 19;
    }
    {
        unsigned long long samples[] = {4000, 1000, 3000, 2000};
        if (frame_percentile_kc(samples, 4, 50) != 2 ||
            frame_percentile_kc(samples, 4, 90) != 4 ||
            frame_percentile_kc(samples, 4, 99) != 4) {
            return 20;
        }
        rpc_calls = 0;
        InterlockedExchange(&g_present_sequence[0], 7);
        report_frame_percentiles(0, samples, 4);
        if (rpc_calls != 1 || !strstr(last_rpc, "seq=7") ||
            !strstr(last_rpc, "p50_kc=2") || !strstr(last_rpc, "p90_kc=4") ||
            !strstr(last_rpc, "p99_kc=4") || !strstr(last_rpc, "max_kc=4") ||
            !strstr(last_rpc, "hitch2x=0") || !strstr(last_rpc, "hitch3x=0")) {
            return 21;
        }
        memset(g_stage, 0, sizeof(g_stage));
        add_submit(400, 0, Y2K_SUB_DRAW);
        add_lock(25, 1, 0, Y2K_LOCK_VB, Y2K_D3DLOCK_DISCARD);
        add_stage(0, Y2K_STAGE_BEGIN, 50);
        add_stage(0, Y2K_STAGE_END, 60);
        add_stage(0, Y2K_STAGE_UNLOCK, 70);
        if (g_stage[0][Y2K_STAGE_DRAW].cycles != 400 ||
            g_stage[0][Y2K_STAGE_LOCK].count != 1 ||
            g_stage[0][Y2K_STAGE_LOCK].cycles != 25 ||
            g_stage[0][Y2K_STAGE_BEGIN].cycles != 50 ||
            g_stage[0][Y2K_STAGE_END].cycles != 60 ||
            g_stage[0][Y2K_STAGE_UNLOCK].cycles != 70) {
            return 22;
        }
        {
            unsigned long long hitch_samples[] = {1000, 1000, 2000, 8000};
            rpc_calls = 0;
            InterlockedExchange(&g_present_sequence[0], 8);
            report_frame_percentiles(0, hitch_samples, 4);
            if (rpc_calls != 1 || !strstr(last_rpc, "seq=8") ||
                !strstr(last_rpc, "max_kc=8") ||
                !strstr(last_rpc, "hitch2x=1") || !strstr(last_rpc, "hitch3x=1")) {
                return 28;
            }
        }
        rpc_calls = 0;
        report_stage_breakdown(g_stage, 0);
        if (rpc_calls != 1 || !strstr(last_rpc, "seq=8") || !strstr(last_rpc, "b=1/") ||
            !strstr(last_rpc, "e=1/") || !strstr(last_rpc, "u=1/")) {
            return 29;
        }
        {
            Y2KPresentParameters params = {0};
            params.width = 640;
            params.height = 480;
            params.format = 21;
            params.backbuffer_count = 1;
            params.swap_effect = 1;
            params.device_window = (HWND)0x1234;
            params.windowed = TRUE;
            params.enable_auto_depth_stencil = TRUE;
            params.auto_depth_stencil_format = 75;
            params.presentation_interval = 1;
            rpc_calls = 0;
            report_device_init("d3d8", 0x40, 1, 0, 1, (HWND)0x1234, &params, 1234567);
            if (rpc_calls != 1 || !strstr(last_rpc, "api=d3d8") ||
                !strstr(last_rpc, "p=640x480") || !strstr(last_rpc, "fmt=21") ||
                !strstr(last_rpc, "h=ok")) {
                return 30;
            }
        }
        rpc_calls = 0;
        report_guest_cpu(1000);
        if (rpc_calls != 2 ||
            !strstr(rpc_history[0], "y2kbox-telem-cpu ") ||
            !strstr(rpc_history[0], "process_x10=") ||
            !strstr(rpc_history[0], "system_x10=") ||
            !strstr(rpc_history[0], "top1=") ||
            !strstr(rpc_history[0], "seq8=") ||
            !strstr(rpc_history[0], "seq9=") ||
            !strstr(rpc_history[0], "scan=") ||
            !strstr(rpc_history[1], "y2kbox-telem-cpu-detail ") ||
            !strstr(rpc_history[1], "pk=") ||
            !strstr(rpc_history[1], "pu=") ||
            !strstr(rpc_history[1], "sk=") ||
            !strstr(rpc_history[1], "su=") ||
            !strstr(rpc_history[1], "topk=") ||
            !strstr(rpc_history[1], "topu=")) {
            fprintf(stderr, "guest CPU telemetry serialization failed: calls=%u compact=%s detail=%s\\n",
                    rpc_calls, rpc_history[0], rpc_history[1]);
            return 31;
        }
        rpc_calls = 0;
        report_device_event(0, "coop", E_FAIL);
        report_device_event(0, "coop", E_FAIL);
        report_device_event(0, "coop", S_OK);
        if (rpc_calls != 2 || !strstr(rpc_history[0], "event=coop hr=0x80004005") ||
            !strstr(rpc_history[1], "event=coop hr=0x00000000")) {
            return 23;
        }
    }
    g_orig_hook_VB8Unlock = (void *)fake_unlock;
    g_orig_hook_D8DrawPrimitive = (void *)fake_draw;
    g_orig_hook_D8BeginScene = (void *)fake_scene;
    g_orig_hook_D8EndScene = (void *)fake_scene;
    memset(g_stage, 0, sizeof(g_stage));
    if (hook_D8DrawPrimitive(&device, 4, 0, 12) != S_OK ||
        g_draw_primitive[0][4].calls != 1 ||
        g_draw_primitive[0][4].primitives != 12) {
        return 32;
    }
    rpc_calls = 0;
    report_draw_breakdown(g_draw_primitive, GetTickCount());
    if (rpc_calls != 1 || !strstr(last_rpc, "seq=8") ||
        !strstr(last_rpc, "tl=1/12")) return 33;
    rpc_calls = 0;
    add_resource_event(0, K_TEX8, E_FAIL);
    add_resource_event(0, K_VB8, S_OK);
    report_resource_stats(g_resource_stats, GetTickCount());
    if (rpc_calls != 1 || !strstr(last_rpc, "seq=8") ||
        !strstr(last_rpc, "tex=0/1") || !strstr(last_rpc, "vb=1/0")) return 34;
    if (hook_VB8Unlock(first) != S_OK || hook_D8BeginScene(&device) != S_OK ||
        hook_D8EndScene(&device) != S_OK ||
        g_stage[0][Y2K_STAGE_UNLOCK].count != 1 ||
        g_stage[0][Y2K_STAGE_BEGIN].count != 1 ||
        g_stage[0][Y2K_STAGE_END].count != 1) {
        return 24;
    }
    g_orig_hook_D8TestCooperativeLevel = (void *)fake_cooperative;
    fail_device_call = 1;
    rpc_calls = 0;
    if (hook_D8TestCooperativeLevel(&device) != E_FAIL || rpc_calls != 1 ||
        !strstr(last_rpc, "event=coop hr=0x80004005")) {
        return 25;
    }
    rpc_calls = 0;
    hook_D8TestCooperativeLevel(&device);
    if (rpc_calls != 0) return 26;
    fail_device_call = 0;
    if (hook_D8TestCooperativeLevel(&device) != S_OK || rpc_calls != 1 ||
        !strstr(last_rpc, "event=coop hr=0x00000000")) {
        return 27;
    }
    /* Verify D3D8 trace-only attach works when perf telemetry is disabled. */
    {
        unsigned before_patches = patch_calls;
        LONG saved_enabled = g_enabled_state;
        LONG saved_trace = g_d3d8_trace_state;
        LONG saved_records = g_d3d8_trace_records;

        g_enabled_state = 1;
        g_d3d8_trace_state = 2;
        g_d3d8_trace_records = Y2K_D3D8_TRACE_MAX_RECORDS;
        y2kbox_d3d_perf_attach_d3d8(first);
        if (patch_calls != before_patches + 1 || g_d3d8_trace_only != 1) {
            return 36;
        }
        rpc_calls = 0;
        fail_device_call = 1;
        if (hook_D8TestCooperativeLevel(&device) != E_FAIL || rpc_calls != 0) {
            return 37;
        }
        fail_device_call = 0;
        g_d3d8_trace_only = 0;
        g_enabled_state = saved_enabled;
        g_d3d8_trace_state = saved_trace;
        g_d3d8_trace_records = saved_records;
    }
    puts("D3D lock/unlock, scene, device state, CPU, stage attribution, frame percentiles and bounded trace accounting OK");
    return 0;
}
