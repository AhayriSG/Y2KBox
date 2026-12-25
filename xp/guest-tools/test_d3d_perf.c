/* Standalone MinGW test: compile this file and run the resulting EXE on XP or Wine. */
#include <limits.h>
#include <stdio.h>
#include "y2kbox_d3d_perf.c"

static int fake_d3d9_trace_on;
static unsigned trace_write_calls;
static char last_trace_line[512];
int y2kbox_d3d9_trace_enabled(void) { return fake_d3d9_trace_on; }
void y2kbox_d3d9_trace_write(const char *msg)
{
    trace_write_calls++;
    y2kbox_copy_str(last_trace_line, sizeof(last_trace_line), msg ? msg : "");
}
#include "y2kbox_ddraw_trace.c"

static unsigned rpc_calls, patch_calls, hotpatch_calls;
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

int y2kbox_install_hotpatch(void *target, void *detour, void **out_trampoline)
{
    (void)detour;
    if (!target) {
        return 0;
    }
    hotpatch_calls++;
    if (out_trampoline) {
        *out_trampoline = target;
    }
    return 1;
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

static HRESULT fake_dd_hr = S_OK;
static void *fake_dd_out_obj;
static DWORD fake_dd_mode_w, fake_dd_mode_h, fake_dd_mode_bpp, fake_dd_mode_hz, fake_dd_mode_flags;
static HRESULT WINAPI fake_dd_qi(void *self, const GUID *riid, void **ppv)
{
    (void)self; (void)riid;
    if (ppv) *ppv = fake_dd_out_obj;
    return fake_dd_hr;
}
static HRESULT WINAPI fake_dd_create_surface(void *self, void *desc, void **out, void *outer)
{
    (void)self; (void)desc; (void)outer;
    if (out) *out = fake_dd_out_obj;
    return fake_dd_hr;
}
static HRESULT WINAPI fake_dd1_set_mode(void *self, DWORD w, DWORD h, DWORD bpp)
{
    (void)self;
    fake_dd_mode_w = w; fake_dd_mode_h = h; fake_dd_mode_bpp = bpp;
    fake_dd_mode_hz = 0; fake_dd_mode_flags = 0;
    return fake_dd_hr;
}
static HRESULT WINAPI fake_dd7_set_mode(void *self, DWORD w, DWORD h, DWORD bpp,
                                        DWORD hz, DWORD flags)
{
    (void)self;
    fake_dd_mode_w = w; fake_dd_mode_h = h; fake_dd_mode_bpp = bpp;
    fake_dd_mode_hz = hz; fake_dd_mode_flags = flags;
    return fake_dd_hr;
}
static HRESULT WINAPI fake_dds_flip(void *self, void *ovr, DWORD flags)
{
    (void)self; (void)ovr; (void)flags;
    return fake_dd_hr;
}
static HRESULT WINAPI fake_dds_blt(void *self, LPRECT dst, void *src, LPRECT sr,
                                   DWORD flags, void *fx)
{
    (void)self; (void)dst; (void)src; (void)sr; (void)flags; (void)fx;
    return fake_dd_hr;
}
static HRESULT WINAPI fake_dds_lock(void *self, LPRECT r, void *desc, DWORD flags, HANDLE ev)
{
    (void)self; (void)r; (void)desc; (void)flags; (void)ev;
    return fake_dd_hr;
}
static HRESULT WINAPI fake_dds_update_overlay(void *self, LPRECT sr, void *dst,
                                              LPRECT dr, DWORD flags, void *fx)
{
    (void)self; (void)sr; (void)dst; (void)dr; (void)flags; (void)fx;
    return fake_dd_hr;
}
static HRESULT WINAPI fake_dds_bltfast(void *self, DWORD x, DWORD y, void *src,
                                       LPRECT sr, DWORD trans)
{
    (void)self; (void)x; (void)y; (void)src; (void)sr; (void)trans;
    return fake_dd_hr;
}
static HRESULT WINAPI fake_dds_get_attached(void *self, void *caps, void **out)
{
    (void)self; (void)caps;
    if (out) {
        *out = fake_dd_out_obj;
    }
    return fake_dd_hr;
}
static HRESULT WINAPI fake_dd_create_palette(void *self, DWORD flags, void *entries,
                                             void **out, void *outer)
{
    (void)self; (void)flags; (void)entries; (void)outer;
    if (out) {
        *out = fake_dd_out_obj;
    }
    return fake_dd_hr;
}
static HRESULT WINAPI fake_ddpal_set_entries(void *self, DWORD flags, DWORD start,
                                             DWORD count, const void *entries)
{
    (void)self; (void)flags; (void)start; (void)count; (void)entries;
    return fake_dd_hr;
}
static DWORD fake_mci_err = 0;
static DWORD WINAPI fake_mci_send_cmd(UINT dev, UINT msg, uintptr_t flags, uintptr_t param)
{
    (void)dev; (void)flags;
    if (msg == Y2K_MCI_OPEN && param > 0xFFFFu) {
        ((Y2K_MCI_OPEN_PARMSA *)param)->wDeviceID = 7u;
    }
    return fake_mci_err;
}
static DWORD WINAPI fake_mci_send_str(LPCSTR cmd, LPSTR ret_buf, UINT ret_len, HWND cb)
{
    (void)cmd; (void)cb;
    if (fake_mci_err == 0 && ret_buf && ret_len >= 3u) {
        ret_buf[0] = 'o'; ret_buf[1] = 'k'; ret_buf[2] = '\0';
    }
    return fake_mci_err;
}

static HRESULT WINAPI fake_d3d8_set_material(void *self, const Y2KD3DMaterial8 *mat)
{
    (void)self;
    return mat ? S_OK : E_INVALIDARG;
}

static HRESULT WINAPI fake_d3d8_create_vs(void *self, const DWORD *decl,
                                          const DWORD *func, DWORD *handle,
                                          DWORD usage)
{
    (void)self; (void)decl; (void)func; (void)usage;
    if (handle) {
        *handle = 0x101u;
    }
    return S_OK;
}

static HRESULT WINAPI fake_d3d8_set_vs(void *self, DWORD handle)
{
    (void)self; (void)handle;
    return S_OK;
}

static HRESULT WINAPI fake_d3d8_set_vs_const(void *self, DWORD reg,
                                             const void *data, DWORD count)
{
    (void)self; (void)reg; (void)data; (void)count;
    return S_OK;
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
    void *device_slots[84] = {0};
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
    /* Verify DirectDraw 1-7 tracing & telemetry hooks (dormant, ABI, primary Blt/Flip, overlay). */
    {
        LONG saved_enabled = g_enabled_state;
        LONG saved_flusher = g_flusher_started;
        LONG saved_d3d_created = g_d3d_device_created;
        const char *saved_api = g_api;
        unsigned before_patches = patch_calls;
        Y2K_DDSURFACEDESC ddsd;
        Y2K_DDSURFACEDESC2 ddsd2;
        RECT full_rect = { 0, 0, 640, 480 };
        RECT small_rect = { 0, 21, 81, 43 };
        static char dd_test_objs[128];
        void *dd1_obj = &dd_test_objs[16];
        void *dd7_obj = &dd_test_objs[32];
        void *pri_surf = &dd_test_objs[48];
        void *ovl_surf = &dd_test_objs[64];
        void *bb_surf  = &dd_test_objs[80];
        void *pal_obj  = &dd_test_objs[96];

        /* Dormant when both trace and perf are disabled: zero vtable patches. */
        g_enabled_state = 1;
        fake_d3d9_trace_on = 0;
        y2kbox_ddraw_trace_attach(dd1_obj, 1);
        if (patch_calls != before_patches) {
            return 38;
        }

        /* Active when trace is enabled: attaches 7 IDirectDraw slots. */
        fake_d3d9_trace_on = 1;
        trace_write_calls = 0;
        y2kbox_ddraw_trace_attach(dd1_obj, 1);
        if (patch_calls != before_patches + 7) {
            return 39;
        }

        /* Active with perf enabled: verify DD1 (3-arg) vs DD7 (5-arg) SetDisplayMode & QI upgrade. */
        g_enabled_state = 2;
        g_flusher_started = 1; /* prevent spawning background flusher thread in unit test */
        g_d3d_device_created = 0;
        g_ddraw_init_records = 0;
        g_ddraw_last_present_t0 = 0;
        g_ddraw_frame_sample_count = 0;
        g_ddraw_frame_sample_next = 0;
        g_ddraw_present_sequence = 0;
        g_frames = g_frame_sum = g_frame_max = 0;
        g_draws = g_locks = g_submit_sum = g_present_sum = g_lock_sum = 0;
        g_dd_uses_flip = 0;

        g_orig_DD1_SetDisplayMode = (void *)fake_dd1_set_mode;
        g_orig_DD1_QueryInterface = (void *)fake_dd_qi;
        g_orig_DD1_CreateSurface = (void *)fake_dd_create_surface;
        g_orig_DD7_SetDisplayMode = (void *)fake_dd7_set_mode;
        g_orig_DD7_CreateSurface = (void *)fake_dd_create_surface;
        g_orig_DDS1_Blt = (void *)fake_dds_blt;
        g_orig_DDS1_Flip = (void *)fake_dds_flip;
        g_orig_DDS1_Lock = (void *)fake_dds_lock;
        g_orig_DDS7_UpdateOverlay = (void *)fake_dds_update_overlay;

        rpc_calls = 0;
        fake_dd_hr = S_OK;
        if (hook_DD1_SetDisplayMode(dd1_obj, 800, 600, 8) != S_OK ||
            fake_dd_mode_w != 800 || fake_dd_mode_h != 600 || fake_dd_mode_bpp != 8 ||
            rpc_calls != 1 || !strstr(last_rpc, "y2kbox-telem-init") ||
            !strstr(last_rpc, "api=ddraw") || !strstr(last_rpc, "w=800 h=600 bpp=8") ||
            !strstr(last_trace_line, "DD1::SetDisplayMode(800x600@8")) {
            return 40;
        }

        /* QueryInterface upgrade from DD1 -> DD7 attaches DD7 slots. */
        before_patches = patch_calls;
        fake_dd_out_obj = dd7_obj;
        {
            void *upgraded = NULL;
            if (hook_DD1_QueryInterface(dd1_obj, &Y2K_DD_IID_IDirectDraw7, &upgraded) != S_OK ||
                upgraded != dd7_obj || patch_calls != before_patches + 7) {
                return 41;
            }
        }
        if (hook_DD7_SetDisplayMode(dd7_obj, 640, 480, 16, 60, 0x10) != S_OK ||
            fake_dd_mode_w != 640 || fake_dd_mode_h != 480 || fake_dd_mode_bpp != 16 ||
            fake_dd_mode_hz != 60 || fake_dd_mode_flags != 0x10) {
            return 42;
        }

        /* CreateSurface (108-byte DDSURFACEDESC primary) registers primary & attaches 8 DDS1 slots. */
        memset(&ddsd, 0, sizeof(ddsd));
        ddsd.dwSize = sizeof(ddsd);
        ddsd.dwFlags = Y2K_DDSD_CAPS | Y2K_DDSD_BACKBUFFERCOUNT;
        ddsd.dwBackBufferCount = 1;
        ddsd.dwCaps = Y2K_DDSCAPS_PRIMARYSURFACE | Y2K_DDSCAPS_FLIP;
        before_patches = patch_calls;
        fake_dd_out_obj = pri_surf;
        {
            void *surf = NULL;
            if (hook_DD1_CreateSurface(dd1_obj, &ddsd, &surf, NULL) != S_OK ||
                surf != pri_surf || !dd_is_primary_surface(pri_surf) ||
                patch_calls != before_patches + 8) {
                return 43;
            }
        }

        /* Blit-only primary present classification: partial rect ignored, full rect counted. */
        if (dd_blt_is_present(1, 0, &small_rect, 640, 480) != 0 ||
            dd_blt_is_present(1, 0, &full_rect, 640, 480) != 1 ||
            dd_blt_is_present(1, 0, NULL, 640, 480) != 1 ||
            dd_blt_is_present(1, 1, NULL, 640, 480) != 0 ||
            dd_blt_is_present(0, 0, NULL, 640, 480) != 0) {
            return 44;
        }
        if (hook_DDS1_Blt(pri_surf, &full_rect, ovl_surf, &full_rect, 0, NULL) != S_OK ||
            hook_DDS1_Blt(pri_surf, NULL, ovl_surf, NULL, 0, NULL) != S_OK ||
            g_draws != 2 || g_ddraw_present_sequence != 2 || g_frames != 1) {
            return 45;
        }

        /* Flip marks g_dd_uses_flip=1 and records present; Lock increments lock count. */
        if (hook_DDS1_Flip(pri_surf, NULL, 1) != S_OK ||
            hook_DDS1_Lock(pri_surf, NULL, &ddsd, 0, NULL) != S_OK ||
            g_dd_uses_flip != 1 || g_ddraw_present_sequence != 3 ||
            g_frames != 2 || g_locks != 1) {
            return 46;
        }
        rpc_calls = 0;
        report_ddraw_frame_percentiles(g_ddraw_frame_samples, g_ddraw_frame_sample_count);
        if (rpc_calls != 1 || !strstr(last_rpc, "y2kbox-telem-frameq") ||
            !strstr(last_rpc, "api=ddraw")) {
            return 47;
        }

        /* CreateSurface (124-byte DDSURFACEDESC2 overlay with YUY2 FOURCC) & UpdateOverlay failure trace. */
        memset(&ddsd2, 0, sizeof(ddsd2));
        ddsd2.base.dwSize = sizeof(ddsd2);
        ddsd2.base.dwFlags = Y2K_DDSD_CAPS | Y2K_DDSD_WIDTH | Y2K_DDSD_HEIGHT | Y2K_DDSD_PIXELFORMAT;
        ddsd2.base.dwWidth = 320;
        ddsd2.base.dwHeight = 240;
        ddsd2.base.dwCaps = Y2K_DDSCAPS_OVERLAY;
        ddsd2.base.ddpfPixelFormat.dwSize = sizeof(Y2K_DDPIXELFORMAT);
        ddsd2.base.ddpfPixelFormat.dwFlags = Y2K_DDPF_FOURCC;
        ddsd2.base.ddpfPixelFormat.dwFourCC = 0x32595559u; /* 'YUY2' */
        fake_dd_out_obj = ovl_surf;
        {
            void *surf = NULL;
            if (hook_DD7_CreateSurface(dd7_obj, &ddsd2, &surf, NULL) != S_OK ||
                !strstr(last_trace_line, "fcc='YUY2'")) {
                return 48;
            }
        }
        fake_dd_hr = E_FAIL;
        if (hook_DDS7_UpdateOverlay(ovl_surf, &full_rect, pri_surf, &full_rect, 0x100, NULL) != E_FAIL ||
            !strstr(last_trace_line, "DDS7::UpdateOverlay FAIL")) {
            return 49;
        }

        /* GetAttachedSurface registers backbuffer, patches 8 DDS1 slots, and BltFast logs bb=1. */
        fake_dd_hr = S_OK;
        g_orig_DDS1_GetAttachedSurface = (void *)fake_dds_get_attached;
        g_orig_DDS1_BltFast = (void *)fake_dds_bltfast;
        g_dd_bltfast_samples = 0;
        before_patches = patch_calls;
        fake_dd_out_obj = bb_surf;
        {
            DWORD bb_caps = Y2K_DDSCAPS_BACKBUFFER;
            void *attached = NULL;
            if (hook_DDS1_GetAttachedSurface(pri_surf, &bb_caps, &attached) != S_OK ||
                attached != bb_surf || !dd_is_backbuffer_surface(bb_surf) ||
                patch_calls != before_patches + 8 ||
                !strstr(last_trace_line, "DDS1::GetAttachedSurface")) {
                return 50;
            }
            if (hook_DDS1_BltFast(bb_surf, 0, 0, ovl_surf, NULL, 0x10) != S_OK ||
                !strstr(last_trace_line, "pri=0 bb=1")) {
                return 50;
            }
        }

        /* CreatePalette attaches slot 6 only when tracing, and SetEntries logs all-black transitions. */
        g_orig_DD1_CreatePalette = (void *)fake_dd_create_palette;
        g_orig_DDPal_SetEntries = (void *)fake_ddpal_set_entries;
        g_dd_pal_last_nonzero = -1;
        g_dd_pal_entries_samples = Y2K_DDRAW_TRACE_HOT_SAMPLE + 1;
        {
            Y2K_PALETTEENTRY black_pal[256];
            Y2K_PALETTEENTRY lit_pal[4];
            void *pal = NULL;
            memset(black_pal, 0, sizeof(black_pal));
            memset(lit_pal, 0, sizeof(lit_pal));
            lit_pal[1].peRed = 200;
            lit_pal[2].peGreen = 128;
            before_patches = patch_calls;
            fake_dd_out_obj = pal_obj;
            if (hook_DD1_CreatePalette(dd1_obj, Y2K_DDPCAPS_8BIT, black_pal, &pal, NULL) != S_OK ||
                pal != pal_obj || patch_calls != before_patches + 1 ||
                !strstr(last_trace_line, "nz=0")) {
                return 51;
            }
            /* Even past hot-sample cap, all-black (nz=0) -> lit (nz=2) transition must log. */
            trace_write_calls = 0;
            if (hook_DDPal_SetEntries(pal_obj, 0, 0, 256, black_pal) != S_OK ||
                trace_write_calls != 1 || !strstr(last_trace_line, "nz=0")) {
                return 51;
            }
            if (hook_DDPal_SetEntries(pal_obj, 0, 0, 256, black_pal) != S_OK ||
                trace_write_calls != 1) {
                return 51;
            }
            if (hook_DDPal_SetEntries(pal_obj, 0, 0, 4, lit_pal) != S_OK ||
                trace_write_calls != 2 || !strstr(last_trace_line, "nz=2")) {
                return 51;
            }
        }

        /* Incremental late module-load map: PE SizeOfImage parsing, basename, dedup, dormant gate. */
        {
            DWORD fake_pe_words[64];
            unsigned char *fake_pe = (unsigned char *)fake_pe_words;
            DWORD lfanew = 0x40u;
            DWORD pe_sig = 0x00004550u;
            DWORD img_sz = 0x0003C000u;
            WCHAR wpath[] = { 'C', ':', '\\', 'S', 'Y', 'S', '\\', 'q', 'u', 'a', 'r', 't', 'z', '.', 'd', 'l', 'l', 0 };
            memset(fake_pe_words, 0, sizeof(fake_pe_words));
            fake_pe[0] = 'M'; fake_pe[1] = 'Z';
            memcpy(fake_pe + 0x3Cu, &lfanew, sizeof(lfanew));
            memcpy(fake_pe + lfanew, &pe_sig, sizeof(pe_sig));
            memcpy(fake_pe + lfanew + 24u + 56u, &img_sz, sizeof(img_sz));

            g_seen_module_count = 0;
            trace_write_calls = 0;
            fake_d3d9_trace_on = 0;
            y2kbox_ddraw_trace_record_module_a("load", fake_pe, "C:\\Windows\\System32\\ir50_32.dll");
            if (trace_write_calls != 0) {
                return 52;
            }
            fake_d3d9_trace_on = 1;
            y2kbox_ddraw_trace_record_module_a("load", fake_pe, "C:\\Windows\\System32\\ir50_32.dll");
            if (trace_write_calls != 1 ||
                !strstr(last_trace_line, "mod-map(load):") ||
                !strstr(last_trace_line, "size=0x0003C000") ||
                !strstr(last_trace_line, "name=ir50_32.dll")) {
                return 52;
            }
            /* Duplicate base address is suppressed. */
            y2kbox_ddraw_trace_record_module_a("load", fake_pe, "ir50_32.dll");
            if (trace_write_calls != 1) {
                return 52;
            }
            y2kbox_ddraw_trace_record_module_w("ldr", fake_pe + 64, wpath, 17);
            if (trace_write_calls != 2 ||
                !strstr(last_trace_line, "mod-map(ldr):") ||
                !strstr(last_trace_line, "name=quartz.dll")) {
                return 52;
            }
        }

        /* Opt-in MCI hooks: dormant when trace off, bounded & decoded when trace on. */
        {
            unsigned before_hp;
            Y2K_MCI_OPEN_PARMSA op;
            char ret_str[32];
            g_dd_mci_cmd_hooked = 0;
            g_dd_mci_str_hooked = 0;
            g_dd_mci_records = 0;
            g_dd_mci_status_samples = 0;
            before_hp = hotpatch_calls;
            fake_d3d9_trace_on = 0;
            y2kbox_ddraw_trace_try_hook_mci_fns((void *)fake_mci_send_cmd,
                                                (void *)fake_mci_send_str);
            if (hotpatch_calls != before_hp) {
                return 53;
            }
            fake_d3d9_trace_on = 1;
            y2kbox_ddraw_trace_try_hook_mci_fns((void *)fake_mci_send_cmd,
                                                (void *)fake_mci_send_str);
            if (hotpatch_calls != before_hp + 2) {
                return 53;
            }
            memset(&op, 0, sizeof(op));
            op.lpstrDeviceType = "avivideo";
            op.lpstrElementName = "avi\\aok.avi";
            fake_mci_err = 0;
            if (hook_mciSendCommandA(0, Y2K_MCI_OPEN,
                                     Y2K_MCI_OPEN_TYPE | Y2K_MCI_OPEN_ELEMENT,
                                     (uintptr_t)&op) != 0 ||
                !strstr(last_trace_line, "MCI::SendCommandA") ||
                !strstr(last_trace_line, "msg=MCI_OPEN") ||
                !strstr(last_trace_line, "out_dev=7") ||
                !strstr(last_trace_line, "type=\"avivideo\"") ||
                !strstr(last_trace_line, "elem=\"avi\\aok.avi\"")) {
                return 53;
            }
            /* MCI_STATUS polling is throttled to Y2K_DDRAW_MCI_STATUS_SAMPLE successful entries. */
            g_dd_mci_status_samples = Y2K_DDRAW_MCI_STATUS_SAMPLE;
            trace_write_calls = 0;
            if (hook_mciSendCommandA(7, Y2K_MCI_STATUS, 0x100, 0) != 0 ||
                trace_write_calls != 0) {
                return 53;
            }
            /* MCI errors still log even for MCI_STATUS. */
            fake_mci_err = 0x115u;
            if (hook_mciSendCommandA(7, Y2K_MCI_STATUS, 0x100, 0) != 0x115u ||
                !strstr(last_trace_line, "err=0x00000115")) {
                return 53;
            }
            fake_mci_err = 0;
            memset(ret_str, 0, sizeof(ret_str));
            if (hook_mciSendStringA("play intro fullscreen", ret_str, sizeof(ret_str), NULL) != 0 ||
                !strstr(last_trace_line, "MCI::SendStringA") ||
                !strstr(last_trace_line, "cmd=\"play intro fullscreen\"") ||
                !strstr(last_trace_line, "ret=\"ok\"")) {
                return 53;
            }
        }

        fake_dd_out_obj = NULL;
        fake_dd_hr = S_OK;
        fake_d3d9_trace_on = 0;
        g_enabled_state = saved_enabled;
        g_flusher_started = saved_flusher;
        g_d3d_device_created = saved_d3d_created;
        g_api = saved_api;
    }

    /* D3D8 shader/material/caps diagnostic hook & declaration parser tests. */
    {
        Y2KD3D8DeclSummary ds;
        DWORD decl_with_const[12];
        float zero_v[4] = { 0.0f, -0.0f, 0.0f, 0.0f };
        float nz_v[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        float const_block[8 * 4];
        Y2KD3DMaterial8 mat;
        DWORD vs_handle = 0;
        DWORD func_tok = 0xFFFE0101u;
        LONG saved_trace_state = g_d3d8_trace_state;
        unsigned before_patches;

        parse_d3d8_vs_decl(NULL, &ds);
        if (ds.decl_dwords != 0 || ds.const_ops != 0) {
            return 54;
        }
        if (d3d8_vec4_nonzero(zero_v) != 0 || d3d8_vec4_nonzero(nz_v) != 1) {
            return 54;
        }
        /* D3DVSD_STREAM(0), D3DVSD_CONST(73, 1) + 4 floats, D3DVSD_END() */
        decl_with_const[0] = (1u << 29);
        decl_with_const[1] = (4u << 29) | (1u << 25) | 73u;
        {
            float c73[4] = { 0.5f, 0.6f, 0.7f, 1.0f };
            memcpy(&decl_with_const[2], c73, sizeof(c73));
        }
        decl_with_const[6] = 0xFFFFFFFFu;
        parse_d3d8_vs_decl(decl_with_const, &ds);
        if (ds.decl_dwords != 7u || ds.const_ops != 1u ||
            !ds.has_first_const || ds.first_const_addr != 73u ||
            ds.first_const_cnt != 1u || ds.first_const_vec[0] < 0.49f ||
            ds.first_const_vec[3] < 0.99f) {
            return 55;
        }

        /* Keep trace file disabled during unit test so no C:\ file is written. */
        g_d3d8_trace_state = 1;
        before_patches = patch_calls;
        on_d3d8_device_created(&device);
        if (patch_calls != before_patches) {
            return 56;
        }

        g_orig_hook_D8SetMaterial = (void *)fake_d3d8_set_material;
        g_orig_hook_D8CreateVertexShader = (void *)fake_d3d8_create_vs;
        g_orig_hook_D8SetVertexShader = (void *)fake_d3d8_set_vs;
        g_orig_hook_D8SetVertexShaderConstant = (void *)fake_d3d8_set_vs_const;

        memset(&mat, 0, sizeof(mat));
        mat.diffuse[0] = 0.8f;
        mat.diffuse[3] = 1.0f;
        if (hook_D8SetMaterial(&device, &mat) != S_OK ||
            g_d3d8_setmat_calls != 1 || g_d3d8_setmat_nz != 1 ||
            g_d3d8_setmat_fail != 0) {
            return 57;
        }
        if (hook_D8CreateVertexShader(&device, decl_with_const, &func_tok,
                                      &vs_handle, 0) != S_OK ||
            vs_handle != 0x101u || g_d3d8_createvs_calls != 1) {
            return 58;
        }
        if (hook_D8SetVertexShader(&device, vs_handle) != S_OK ||
            (DWORD)g_d3d8_last_vs_handle != 0x101u) {
            return 59;
        }
        memset(const_block, 0, sizeof(const_block));
        /* c72..c75 all zero */
        if (hook_D8SetVertexShaderConstant(&device, 72u, const_block, 4u) != S_OK ||
            g_d3d8_vsconst_mat_calls != 1 || g_d3d8_vsconst_mat_nz != 0) {
            return 60;
        }
        /* c74 non-zero inside c72..c75 */
        const_block[2 * 4 + 3] = 1.0f;
        if (hook_D8SetVertexShaderConstant(&device, 72u, const_block, 4u) != S_OK ||
            g_d3d8_vsconst_mat_calls != 2 || g_d3d8_vsconst_mat_nz != 1) {
            return 61;
        }
        /* Non-overlapping range c0..c1 does not increment mat_calls; deduplicates range. */
        if (hook_D8SetVertexShaderConstant(&device, 0u, const_block, 2u) != S_OK ||
            hook_D8SetVertexShaderConstant(&device, 0u, const_block, 2u) != S_OK ||
            g_d3d8_vsconst_mat_calls != 2 ||
            g_d3d8_vsconst_ranges[0] != (LONG)((72u << 16) | 4u) ||
            g_d3d8_vsconst_ranges[1] != (LONG)2u ||
            g_d3d8_vsconst_ranges[2] != 0) {
            return 62;
        }
        /* Hook mask + snapshot cadence + trace-disabled no-op checks. */
        {
            void *snap_slots[84];
            void **snap_dev = snap_slots;
            unsigned before_rpc = rpc_calls;
            LONG saved_seq = g_present_sequence[0];

            memset(snap_slots, 0, sizeof(snap_slots));
            if (d3d8_compute_hook_mask(NULL) != 0u ||
                d3d8_compute_hook_mask(&snap_dev) != 0u) {
                return 63;
            }
            snap_slots[15] = (void *)hook_D8Present;
            snap_slots[42] = (void *)hook_D8SetMaterial;
            snap_slots[50] = (void *)hook_D8SetRenderState;
            snap_slots[54] = (void *)hook_D8ApplyStateBlock;
            snap_slots[61] = (void *)hook_D8SetTexture;
            snap_slots[71] = (void *)hook_D8DrawIndexedPrimitive;
            snap_slots[75] = (void *)hook_D8CreateVertexShader;
            snap_slots[76] = (void *)hook_D8SetVertexShader;
            snap_slots[79] = (void *)hook_D8SetVertexShaderConstant;
            if (d3d8_compute_hook_mask(&snap_dev) != 0x1ffu) {
                return 64;
            }
            /* Reverted slot 79 drops only bit 8 (0x100). */
            snap_slots[79] = (void *)fake_d3d8_set_vs_const;
            if (d3d8_compute_hook_mask(&snap_dev) != 0x0ffu) {
                return 65;
            }
            if (!d3d8_snapshot_frame_due(2) || !d3d8_snapshot_frame_due(1800) ||
                !d3d8_snapshot_frame_due(3000) || !d3d8_snapshot_frame_due(15000) ||
                d3d8_snapshot_frame_due(1) || d3d8_snapshot_frame_due(1799)) {
                return 66;
            }
            /* With trace disabled (state=1), present snapshot does nothing. */
            g_present_sequence[0] = 2;
            trace_d3d8_present_snapshot(&snap_dev);
            g_present_sequence[0] = saved_seq;
            if (rpc_calls != before_rpc) {
                return 67;
            }
        }
        g_d3d8_trace_state = saved_trace_state;
    }

    puts("D3D lock/unlock, scene, device state, CPU, stage attribution, frame percentiles, DirectDraw tracing and bounded trace accounting OK");
    return 0;
}
