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
#include "y2kbox_d3d8_vsconst.c"
#include "y2kbox_ddraw_p8_compat.c"
#include "y2kbox_ddraw_p8_surface.c"
#include "y2kbox_ddraw_ck_compat.c"

static unsigned rpc_calls, patch_calls, hotpatch_calls;
static char last_rpc[384];
static char last_reply[64];
static char rpc_history[4][384];
static int fail_rpc, in_fake_lock, rpc_in_fake_lock;
static HRESULT fake_lock_result = E_FAIL;
static DWORD fake_vp;
static int fail_vp_query;
static int fail_device_call;

static int g_test_apply_vtable_patch;

void y2kbox_patch_vtable_slot(void *obj, size_t slot, void *hook, void **orig)
{
    patch_calls++;
    if (!g_test_apply_vtable_patch || !obj || !hook || !orig) {
        return;
    }
    {
        void **vt = *(void ***)obj;
        void *cur = vt ? vt[slot] : NULL;
        if (!cur || cur == hook || *orig == hook) {
            return;
        }
        if (*orig != NULL && *orig != cur) {
            return;
        }
        *orig = cur;
        vt[slot] = hook;
    }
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


/* ---- Simulated IDirect3DDevice8 for y2kbox_d3d8_vsconst tests ---- */

typedef struct {
    void **vtbl;
    void *slots[96];
    int pure_device;
    DWORD swvp;
    DWORD current_vs;
    int in_sb;
    float shadow_consts[96][4];
    float hw_consts[96][4];
    unsigned hw_set_vsc_calls;
    unsigned hw_set_vsc_regs;
    float sb_consts[8][96][4];
    uint8_t sb_written[8][96];
    DWORD next_sb_token;
    DWORD next_vs_handle;
    DWORD shader_decl_reg[8];
    float shader_decl_val[8][4];
    DWORD shader_handles[8];
    unsigned shader_cnt;
} SimD3D8Dev;

static HRESULT WINAPI sim_d8_GetDeviceCaps(void *self, D8VscCaps8Raw *caps)
{
    (void)self;
    if (!caps) {
        return E_FAIL;
    }
    memset(caps, 0, sizeof(*caps));
    caps->raw[D8VSC_CAPS8_VS_VER_IDX] = 0xFFFE0101u;
    caps->raw[D8VSC_CAPS8_MAX_VS_CONST_IDX] = 96u;
    return S_OK;
}

static HRESULT WINAPI sim_d8_Reset(void *self, void *pp);
static HRESULT WINAPI sim_d8_SetRS(void *self, DWORD state, DWORD val);
static HRESULT WINAPI sim_d8_GetRS(void *self, DWORD state, DWORD *val);
static HRESULT WINAPI sim_d8_BeginSB(void *self);
static HRESULT WINAPI sim_d8_EndSB(void *self, DWORD *token);
static HRESULT WINAPI sim_d8_ApplySB(void *self, DWORD token);
static HRESULT WINAPI sim_d8_CaptureSB(void *self, DWORD token);
static HRESULT WINAPI sim_d8_DeleteSB(void *self, DWORD token);
static HRESULT WINAPI sim_d8_CreateSB(void *self, DWORD type, DWORD *token);
static HRESULT WINAPI sim_d8_DrawPrim(void *self, UINT pt, UINT sv, UINT pc);
static HRESULT WINAPI sim_d8_DrawIdxPrim(void *self, UINT pt, UINT mv, UINT nv,
                                         UINT si, UINT pc);
static HRESULT WINAPI sim_d8_DrawPrimUP(void *self, UINT pt, UINT pc,
                                        const void *vd, UINT st);
static HRESULT WINAPI sim_d8_DrawIdxPrimUP(void *self, UINT pt, UINT mv, UINT nv,
                                           UINT pc, const void *id, UINT ifmt,
                                           const void *vd, UINT st);
static HRESULT WINAPI sim_d8_CreateVS(void *self, const DWORD *decl,
                                      const DWORD *func, DWORD *handle,
                                      DWORD usage);
static HRESULT WINAPI sim_d8_SetVS(void *self, DWORD handle);
static HRESULT WINAPI sim_d8_GetVS(void *self, DWORD *handle);
static HRESULT WINAPI sim_d8_DeleteVS(void *self, DWORD handle);
static HRESULT WINAPI sim_d8_SetVSC(void *self, DWORD reg, const void *data,
                                    DWORD count);
static HRESULT WINAPI sim_d8_RecSetVSC(void *self, DWORD reg, const void *data,
                                       DWORD count);
static HRESULT WINAPI sim_d8_GetVSC(void *self, DWORD reg, void *data,
                                    DWORD count);

static void sim_d8_fill_exec_slots(SimD3D8Dev *s)
{
    s->slots[7] = (void *)sim_d8_GetDeviceCaps;
    s->slots[14] = (void *)sim_d8_Reset;
    s->slots[50] = (void *)sim_d8_SetRS;
    s->slots[51] = (void *)sim_d8_GetRS;
    s->slots[52] = (void *)sim_d8_BeginSB;
    s->slots[53] = (void *)sim_d8_EndSB;
    s->slots[54] = (void *)sim_d8_ApplySB;
    s->slots[55] = (void *)sim_d8_CaptureSB;
    s->slots[56] = (void *)sim_d8_DeleteSB;
    s->slots[57] = (void *)sim_d8_CreateSB;
    s->slots[70] = (void *)sim_d8_DrawPrim;
    s->slots[71] = (void *)sim_d8_DrawIdxPrim;
    s->slots[72] = (void *)sim_d8_DrawPrimUP;
    s->slots[73] = (void *)sim_d8_DrawIdxPrimUP;
    s->slots[75] = (void *)sim_d8_CreateVS;
    s->slots[76] = (void *)sim_d8_SetVS;
    s->slots[77] = (void *)sim_d8_GetVS;
    s->slots[78] = (void *)sim_d8_DeleteVS;
    s->slots[79] = (void *)sim_d8_SetVSC;
    s->slots[80] = (void *)sim_d8_GetVSC;
}

static void sim_d8_init(SimD3D8Dev *s, int pure_device)
{
    memset(s, 0, sizeof(*s));
    s->vtbl = s->slots;
    s->pure_device = pure_device;
    s->next_sb_token = 1u;
    s->next_vs_handle = 0x101u;
    sim_d8_fill_exec_slots(s);
}

static HRESULT WINAPI sim_d8_Reset(void *self, void *pp)
{
    SimD3D8Dev *s = (SimD3D8Dev *)self;
    (void)pp;
    s->current_vs = 0u;
    s->swvp = 0u;
    s->in_sb = 0;
    /* Simulate d3d8.dll restoring raw heap vtable slots on Reset. */
    s->slots[50] = (void *)sim_d8_SetRS;
    s->slots[76] = (void *)sim_d8_SetVS;
    s->slots[79] = (void *)sim_d8_SetVSC;
    return S_OK;
}

static HRESULT WINAPI sim_d8_SetRS(void *self, DWORD state, DWORD val)
{
    SimD3D8Dev *s = (SimD3D8Dev *)self;
    if (state == D8VSC_D3DRS_SWVP) {
        s->swvp = val ? 1u : 0u;
        /* Simulate MIXED heap vtable rewrite on SWVP toggle. */
        s->slots[79] = (void *)sim_d8_SetVSC;
    }
    return S_OK;
}

static HRESULT WINAPI sim_d8_GetRS(void *self, DWORD state, DWORD *val)
{
    SimD3D8Dev *s = (SimD3D8Dev *)self;
    if (s->pure_device || !val || state != D8VSC_D3DRS_SWVP) {
        return E_FAIL;
    }
    *val = s->swvp;
    return S_OK;
}

static HRESULT WINAPI sim_d8_BeginSB(void *self)
{
    SimD3D8Dev *s = (SimD3D8Dev *)self;
    DWORD idx = s->next_sb_token & 7u;
    s->in_sb = 1;
    memset(s->sb_written[idx], 0, sizeof(s->sb_written[idx]));
    /* Simulate d3d8.dll overwriting heap vtable slots with Record methods. */
    s->slots[53] = (void *)sim_d8_EndSB;
    s->slots[54] = (void *)sim_d8_ApplySB;
    s->slots[76] = (void *)sim_d8_SetVS;
    s->slots[79] = (void *)sim_d8_RecSetVSC;
    return S_OK;
}

static HRESULT WINAPI sim_d8_EndSB(void *self, DWORD *token)
{
    SimD3D8Dev *s = (SimD3D8Dev *)self;
    if (!token) {
        return E_FAIL;
    }
    *token = s->next_sb_token++;
    s->in_sb = 0;
    /* Simulate d3d8.dll overwriting heap vtable slots back to Execute methods. */
    s->slots[50] = (void *)sim_d8_SetRS;
    s->slots[54] = (void *)sim_d8_ApplySB;
    s->slots[76] = (void *)sim_d8_SetVS;
    s->slots[79] = (void *)sim_d8_SetVSC;
    return S_OK;
}

static HRESULT WINAPI sim_d8_ApplySB(void *self, DWORD token)
{
    SimD3D8Dev *s = (SimD3D8Dev *)self;
    DWORD idx = token & 7u;
    unsigned r;
    /* Updates d3d8 shadow_consts WITHOUT updating vmx_fb hw_consts! */
    for (r = 0u; r < 96u; r++) {
        if (s->sb_written[idx][r]) {
            memcpy(s->shadow_consts[r], s->sb_consts[idx][r], 16u);
        }
    }
    return S_OK;
}

static HRESULT WINAPI sim_d8_CaptureSB(void *self, DWORD token)
{
    (void)self; (void)token;
    return S_OK;
}

static HRESULT WINAPI sim_d8_DeleteSB(void *self, DWORD token)
{
    (void)self; (void)token;
    return S_OK;
}

static HRESULT WINAPI sim_d8_CreateSB(void *self, DWORD type, DWORD *token)
{
    SimD3D8Dev *s = (SimD3D8Dev *)self;
    DWORD tok;
    DWORD idx;
    if (!token) {
        return E_FAIL;
    }
    tok = s->next_sb_token++;
    idx = tok & 7u;
    memset(s->sb_written[idx], 0, sizeof(s->sb_written[idx]));
    if (type == D8VSC_D3DSBT_ALL || type == D8VSC_D3DSBT_VERTEXSTATE) {
        unsigned r;
        for (r = 0u; r < 96u; r++) {
            s->sb_written[idx][r] = 1u;
            memcpy(s->sb_consts[idx][r], s->shadow_consts[r], 16u);
        }
    }
    *token = tok;
    return S_OK;
}

static HRESULT WINAPI sim_d8_DrawPrim(void *self, UINT pt, UINT sv, UINT pc)
{
    (void)self; (void)pt; (void)sv; (void)pc;
    return S_OK;
}

static HRESULT WINAPI sim_d8_DrawIdxPrim(void *self, UINT pt, UINT mv, UINT nv,
                                         UINT si, UINT pc)
{
    (void)self; (void)pt; (void)mv; (void)nv; (void)si; (void)pc;
    return S_OK;
}

static HRESULT WINAPI sim_d8_DrawPrimUP(void *self, UINT pt, UINT pc,
                                        const void *vd, UINT st)
{
    (void)self; (void)pt; (void)pc; (void)vd; (void)st;
    return S_OK;
}

static HRESULT WINAPI sim_d8_DrawIdxPrimUP(void *self, UINT pt, UINT mv, UINT nv,
                                           UINT pc, const void *id, UINT ifmt,
                                           const void *vd, UINT st)
{
    (void)self; (void)pt; (void)mv; (void)nv; (void)pc;
    (void)id; (void)ifmt; (void)vd; (void)st;
    return S_OK;
}

static HRESULT WINAPI sim_d8_CreateVS(void *self, const DWORD *decl,
                                      const DWORD *func, DWORD *handle,
                                      DWORD usage)
{
    SimD3D8Dev *s = (SimD3D8Dev *)self;
    unsigned pos = 0u;
    (void)func; (void)usage;
    if (!handle) {
        return E_FAIL;
    }
    *handle = s->next_vs_handle;
    s->next_vs_handle += 2u; /* odd handles = programmable VS */
    if (decl && s->shader_cnt < 8u) {
        while (pos < 64u && decl[pos] != 0xFFFFFFFFu) {
            DWORD tok = decl[pos++];
            if (((tok >> 29) & 0x7u) == 4u) {
                unsigned cnt = (unsigned)((tok >> 25) & 0xFu);
                unsigned addr = (unsigned)(tok & 0x7Fu);
                if (cnt > 0u && addr < 96u) {
                    unsigned idx = s->shader_cnt++;
                    s->shader_handles[idx] = *handle;
                    s->shader_decl_reg[idx] = addr;
                    memcpy(s->shader_decl_val[idx], &decl[pos], 16u);
                }
                pos += cnt * 4u;
            }
        }
    }
    return S_OK;
}

static HRESULT WINAPI sim_d8_SetVS(void *self, DWORD handle)
{
    SimD3D8Dev *s = (SimD3D8Dev *)self;
    unsigned i;
    s->current_vs = handle;
    /* Simulate d3d8 applying D3DVSD_TOKEN_CONSTMEM to shadow_consts only. */
    for (i = 0u; i < s->shader_cnt; i++) {
        if (s->shader_handles[i] == handle) {
            memcpy(s->shadow_consts[s->shader_decl_reg[i]],
                   s->shader_decl_val[i], 16u);
        }
    }
    return S_OK;
}

static HRESULT WINAPI sim_d8_GetVS(void *self, DWORD *handle)
{
    SimD3D8Dev *s = (SimD3D8Dev *)self;
    if (s->pure_device || !handle) {
        return E_FAIL;
    }
    *handle = s->current_vs;
    return S_OK;
}

static HRESULT WINAPI sim_d8_DeleteVS(void *self, DWORD handle)
{
    (void)self; (void)handle;
    return S_OK;
}

static HRESULT WINAPI sim_d8_SetVSC(void *self, DWORD reg, const void *data,
                                    DWORD count)
{
    SimD3D8Dev *s = (SimD3D8Dev *)self;
    if (!data || reg + count > 96u) {
        return E_FAIL;
    }
    memcpy(s->shadow_consts[reg], data, (size_t)count * 16u);
    /* Only updates hw_consts when programmable VS is active in HWVP mode. */
    if (!s->swvp && (s->current_vs & 1u) != 0u) {
        memcpy(s->hw_consts[reg], data, (size_t)count * 16u);
        s->hw_set_vsc_calls++;
        s->hw_set_vsc_regs += count;
    }
    return S_OK;
}

static HRESULT WINAPI sim_d8_RecSetVSC(void *self, DWORD reg, const void *data,
                                       DWORD count)
{
    SimD3D8Dev *s = (SimD3D8Dev *)self;
    DWORD idx = s->next_sb_token & 7u;
    DWORD i;
    if (!data || reg + count > 96u) {
        return E_FAIL;
    }
    for (i = 0u; i < count; i++) {
        s->sb_written[idx][reg + i] = 1u;
        memcpy(s->sb_consts[idx][reg + i],
               ((const float *)data) + (i * 4u), 16u);
    }
    return S_OK;
}

static HRESULT WINAPI sim_d8_GetVSC(void *self, DWORD reg, void *data,
                                    DWORD count)
{
    SimD3D8Dev *s = (SimD3D8Dev *)self;
    if (s->pure_device || !data || reg + count > 96u) {
        return E_FAIL;
    }
    memcpy(data, s->shadow_consts[reg], (size_t)count * 16u);
    return S_OK;
}

static int fake_is_vmware_false(void *d3d8_obj, UINT adapter)
{
    (void)d3d8_obj; (void)adapter;
    return 0;
}

static SimD3D8Dev *g_sim_create_out;
static HRESULT WINAPI sim_d8_CreateDevice_stub(
    void *self, UINT adapter, UINT dev_type, HWND focus_wnd, DWORD behavior,
    void *pp, void **out_dev)
{
    (void)self; (void)adapter; (void)dev_type; (void)focus_wnd;
    (void)behavior; (void)pp;
    *out_dev = g_sim_create_out;
    return S_OK;
}

static int run_d3d8_vsconst_tests(void)
{
    static SimD3D8Dev dev, pure_dev, swvp_dev, nonvmw_dev;
    Y2KD3D8VsConstStats st;
    DWORD sb_tok = 0u, sb_px = 0u, sb_vx = 0u, vs_decl = 0u, vs_pure = 0u;
    DWORD decl_80[7];
    DWORD decl_73[7];
    float v[8];
    unsigned calls_before;

    memset(g_d8vsc_devs, 0, sizeof(g_d8vsc_devs));
    memset(g_d8vsc_pure_chunks, 0, sizeof(g_d8vsc_pure_chunks));
    memset(&g_d8vsc_stats, 0, sizeof(g_d8vsc_stats));

    /* Chaining safety check: d3d_perf recognizes its own D3D8 hooks only. */
    if (!y2kbox_d3d_perf_is_d3d8_slot_hook(79, (const void *)hook_D8SetVertexShaderConstant) ||
        y2kbox_d3d_perf_is_d3d8_slot_hook(79, (const void *)hook_d8vsc_SetVertexShaderConstant) ||
        !y2kbox_d3d_perf_is_d3d8_slot_hook(71, (const void *)hook_D8DrawIndexedPrimitive)) {
        return 70;
    }

    /* Case 1: Initial unsynced non-zero constants (c72..c75) synced on first VS draw. */
    sim_d8_init(&dev, 0);
    dev.shadow_consts[72][0] = 0.51f; dev.shadow_consts[72][3] = 1.0f;
    dev.shadow_consts[73][0] = 1.0f;  dev.shadow_consts[73][1] = 1.0f;
    dev.shadow_consts[73][2] = 1.0f;  dev.shadow_consts[73][3] = 1.0f;
    dev.shadow_consts[74][0] = 1.0f;  dev.shadow_consts[74][1] = 1.0f;
    dev.shadow_consts[74][2] = 1.0f;  dev.shadow_consts[74][3] = 1.0f;
    dev.shadow_consts[75][0] = 1.0f;  dev.shadow_consts[75][1] = 1.0f;
    dev.shadow_consts[75][2] = 1.0f;  dev.shadow_consts[75][3] = 0.0f;
    d8vsc_attach_device(&dev, D8VSC_D3DCREATE_MIXED);
    if (dev.slots[79] != (void *)hook_d8vsc_SetVertexShaderConstant ||
        dev.slots[71] != (void *)hook_d8vsc_DrawIndexedPrimitive) {
        return 71;
    }
    if (((D8VscSetVSFn)dev.slots[76])(&dev, 0x101u) != S_OK ||
        ((D8VscDrawIdxPrimFn)dev.slots[71])(&dev, 4u, 0u, 10u, 0u, 4u) != S_OK) {
        return 72;
    }
    y2kbox_d3d8_vsconst_get_stats(&st);
    if (dev.hw_consts[73][0] != 1.0f || dev.hw_consts[74][3] != 1.0f ||
        dev.hw_consts[75][0] != 1.0f || dev.hw_set_vsc_calls != 1u ||
        dev.hw_set_vsc_regs != 4u || st.sync_init != 1ul || st.sync_regs != 4ul) {
        return 73;
    }
    /* Fast path: second draw triggers zero extra SetVertexShaderConstant calls. */
    if (((D8VscDrawIdxPrimFn)dev.slots[71])(&dev, 4u, 0u, 10u, 0u, 4u) != S_OK ||
        dev.hw_set_vsc_calls != 1u) {
        return 74;
    }

    /* Case 2: Stateblock Begin/RecSetVSC/End (vtable swap!) + Apply + intentional zero. */
    if (((D8VscBeginSBFn)dev.slots[52])(&dev) != S_OK ||
        dev.slots[53] != (void *)hook_d8vsc_EndStateBlock ||
        dev.slots[79] != (void *)hook_d8vsc_RecSetVertexShaderConstant) {
        return 75;
    }
    v[0] = 0.25f; v[1] = 0.5f; v[2] = 0.75f; v[3] = 1.0f;
    v[4] = 0.0f;  v[5] = 0.0f; v[6] = 0.0f;  v[7] = 0.0f;
    if (((D8VscSetVSCFn)dev.slots[79])(&dev, 73u, v, 2u) != S_OK ||
        ((D8VscEndSBFn)dev.slots[53])(&dev, &sb_tok) != S_OK ||
        sb_tok == 0u ||
        dev.slots[79] != (void *)hook_d8vsc_SetVertexShaderConstant ||
        dev.slots[76] != (void *)hook_d8vsc_SetVertexShader) {
        return 76;
    }
    if (((D8VscApplySBFn)dev.slots[54])(&dev, sb_tok) != S_OK) {
        return 77;
    }
    /* hw_consts still stale until Draw*. */
    if (dev.hw_consts[73][0] != 1.0f || dev.hw_consts[74][0] != 1.0f) {
        return 78;
    }
    if (((D8VscDrawIdxPrimFn)dev.slots[71])(&dev, 4u, 0u, 10u, 0u, 4u) != S_OK) {
        return 79;
    }
    y2kbox_d3d8_vsconst_get_stats(&st);
    if (dev.hw_consts[73][0] != 0.25f || dev.hw_consts[74][0] != 0.0f ||
        dev.hw_consts[74][3] != 0.0f || st.sync_sb != 1ul ||
        st.sb_begin != 1ul || st.sb_end != 1ul || st.sb_apply != 1ul) {
        return 80;
    }

    /* Case 3: CreateStateBlock(PIXELSTATE) no-op vs VERTEXSTATE sync. */
    if (((D8VscCreateSBFn)dev.slots[57])(&dev, D8VSC_D3DSBT_PIXELSTATE, &sb_px) != S_OK ||
        ((D8VscCreateSBFn)dev.slots[57])(&dev, D8VSC_D3DSBT_VERTEXSTATE, &sb_vx) != S_OK) {
        return 81;
    }
    calls_before = dev.hw_set_vsc_calls;
    if (((D8VscApplySBFn)dev.slots[54])(&dev, sb_px) != S_OK ||
        ((D8VscDrawIdxPrimFn)dev.slots[71])(&dev, 4u, 0u, 10u, 0u, 4u) != S_OK ||
        dev.hw_set_vsc_calls != calls_before) {
        return 82;
    }
    if (((D8VscApplySBFn)dev.slots[54])(&dev, sb_vx) != S_OK ||
        ((D8VscDrawIdxPrimFn)dev.slots[71])(&dev, 4u, 0u, 10u, 0u, 4u) != S_OK ||
        dev.hw_set_vsc_calls <= calls_before) {
        return 83;
    }

    /* Case 4: CreateVertexShader with D3DVSD_TOKEN_CONSTMEM + SetVertexShader. */
    decl_80[0] = (4u << 29) | (1u << 25) | 80u;
    v[0] = 2.0f; v[1] = 3.0f; v[2] = 4.0f; v[3] = 5.0f;
    memcpy(&decl_80[1], v, 16u);
    decl_80[5] = 0xFFFFFFFFu;
    decl_80[6] = 0u;
    if (((D8VscCreateVSFn)dev.slots[75])(&dev, decl_80, NULL, &vs_decl, 0u) != S_OK ||
        ((D8VscSetVSFn)dev.slots[76])(&dev, vs_decl) != S_OK ||
        ((D8VscDrawIdxPrimFn)dev.slots[71])(&dev, 4u, 0u, 10u, 0u, 4u) != S_OK) {
        return 84;
    }
    y2kbox_d3d8_vsconst_get_stats(&st);
    if (dev.hw_consts[80][0] != 2.0f || dev.hw_consts[80][3] != 5.0f ||
        st.decl_const_shaders != 1ul || st.sync_decl < 1ul) {
        return 85;
    }

    /* Case 5: FVF and SWVP deferred constant updates flushed on HWVP+VS draw. */
    v[0] = 0.8f; v[1] = 0.8f; v[2] = 0.8f; v[3] = 1.0f;
    if (((D8VscSetVSFn)dev.slots[76])(&dev, 0x144u) != S_OK ||
        ((D8VscSetVSCFn)dev.slots[79])(&dev, 75u, v, 1u) != S_OK ||
        dev.hw_consts[75][0] == 0.8f) {
        return 86;
    }
    if (((D8VscSetVSFn)dev.slots[76])(&dev, 0x101u) != S_OK ||
        ((D8VscDrawIdxPrimFn)dev.slots[71])(&dev, 4u, 0u, 10u, 0u, 4u) != S_OK ||
        dev.hw_consts[75][0] != 0.8f) {
        return 87;
    }
    v[0] = 0.9f; v[1] = 0.9f; v[2] = 0.9f; v[3] = 1.0f;
    if (((D8VscSetRSFn)dev.slots[50])(&dev, D8VSC_D3DRS_SWVP, 1u) != S_OK ||
        ((D8VscSetVSCFn)dev.slots[79])(&dev, 72u, v, 1u) != S_OK ||
        dev.hw_consts[72][0] == 0.9f ||
        ((D8VscSetRSFn)dev.slots[50])(&dev, D8VSC_D3DRS_SWVP, 0u) != S_OK ||
        ((D8VscDrawIdxPrimFn)dev.slots[71])(&dev, 4u, 0u, 10u, 0u, 4u) != S_OK ||
        dev.hw_consts[72][0] != 0.9f) {
        return 88;
    }

    /* Case 6: Vtable drift detected in DrawPrimitive repairs slots and syncs. */
    dev.slots[79] = (void *)sim_d8_SetVSC;
    dev.shadow_consts[82][0] = 7.0f; dev.shadow_consts[82][3] = 10.0f;
    if (((D8VscDrawPrimFn)dev.slots[70])(&dev, 4u, 0u, 2u) != S_OK) {
        return 89;
    }
    y2kbox_d3d8_vsconst_get_stats(&st);
    if (dev.slots[79] != (void *)hook_d8vsc_SetVertexShaderConstant ||
        dev.hw_consts[82][0] != 7.0f || st.vtbl_repairs != 1ul || st.sync_vtbl != 1ul) {
        return 90;
    }

    /* Case 7: Reset re-arms initial sync and repairs vtable slots. */
    dev.shadow_consts[73][0] = 0.42f;
    dev.hw_consts[73][0] = 0.0f;
    if (((D8VscResetFn)dev.slots[14])(&dev, NULL) != S_OK ||
        dev.slots[79] != (void *)hook_d8vsc_SetVertexShaderConstant ||
        ((D8VscSetVSFn)dev.slots[76])(&dev, 0x101u) != S_OK ||
        ((D8VscDrawIdxPrimFn)dev.slots[71])(&dev, 4u, 0u, 10u, 0u, 4u) != S_OK ||
        dev.hw_consts[73][0] != 0.42f) {
        return 91;
    }

    /* Case 8: PUREDEVICE replays D3DVSD_TOKEN_CONSTMEM chunks without GetVSC. */
    sim_d8_init(&pure_dev, 1);
    d8vsc_attach_device(&pure_dev, D8VSC_D3DCREATE_HWVP | D8VSC_D3DCREATE_PURE);
    decl_73[0] = (4u << 29) | (1u << 25) | 73u;
    v[0] = 1.0f; v[1] = 2.0f; v[2] = 3.0f; v[3] = 4.0f;
    memcpy(&decl_73[1], v, 16u);
    decl_73[5] = 0xFFFFFFFFu;
    decl_73[6] = 0u;
    if (((D8VscCreateVSFn)pure_dev.slots[75])(&pure_dev, decl_73, NULL, &vs_pure, 0u) != S_OK ||
        ((D8VscSetVSFn)pure_dev.slots[76])(&pure_dev, vs_pure) != S_OK ||
        ((D8VscDrawIdxPrimFn)pure_dev.slots[71])(&pure_dev, 4u, 0u, 10u, 0u, 4u) != S_OK ||
        pure_dev.hw_consts[73][0] != 1.0f || pure_dev.hw_consts[73][3] != 4.0f) {
        return 92;
    }

    /* Case 9: Pure SWVP device and non-VMware adapter do not attach. */
    sim_d8_init(&swvp_dev, 0);
    d8vsc_attach_device(&swvp_dev, D8VSC_D3DCREATE_SWVP);
    if (swvp_dev.slots[79] != (void *)sim_d8_SetVSC) {
        return 93;
    }
    sim_d8_init(&nonvmw_dev, 0);
    g_sim_create_out = &nonvmw_dev;
    g_d8vsc_orig_create_device = (void *)sim_d8_CreateDevice_stub;
    g_d8vsc_is_vmware_fn = fake_is_vmware_false;
    {
        void *created = NULL;
        if (hook_d8vsc_CreateDevice((void *)1, 0u, D8VSC_D3DDEVTYPE_HAL, NULL,
                                    D8VSC_D3DCREATE_MIXED, NULL, &created) != S_OK ||
            created != &nonvmw_dev ||
            nonvmw_dev.slots[79] != (void *)sim_d8_SetVSC) {
            return 94;
        }
    }

    /* Verify d8vsc_patch_slot refuses to overwrite a d3d_perf hook. */
    {
        void *orig_tmp = NULL;
        dev.slots[79] = (void *)hook_D8SetVertexShaderConstant;
        d8vsc_patch_slot(&dev, 79, (void *)hook_d8vsc_SetVertexShaderConstant,
                         &orig_tmp);
        if (dev.slots[79] != (void *)hook_D8SetVertexShaderConstant ||
            orig_tmp != NULL) {
            return 95;
        }
    }

    return 0;
}


/* ---- Simulated DirectDraw 1/2/4 objects for y2kbox_ddraw_p8_compat tests ---- */

typedef struct SimDDP8Surf SimDDP8Surf;
struct SimDDP8Surf {
    void **vtbl;
    unsigned ver;
    ULONG refcnt;
    DWORD width;
    DWORD height;
    DWORD caps;
    void *palette;
    unsigned blt_calls;
    unsigned restore_calls;
    unsigned set_palette_calls;
    HRESULT blt_result;
    unsigned char pixels[16 * 16];
    SimDDP8Surf *dds4_peer;
};

typedef struct {
    DWORD w;
    DWORD h;
    DWORD bpp;
} SimDDP8Mode;

typedef struct SimDDP8Dev SimDDP8Dev;
struct SimDDP8Dev {
    void **vtbl;
    unsigned ver;
    SimDDP8Mode *mode;
    int fail_sysmem_offscreen;
    unsigned created_count;
    DWORD last_create_caps;
    SimDDP8Dev *dd2_peer;
    SimDDP8Surf pool[12];
    SimDDP8Surf dds4_pool[12];
};

static void *g_sim_dd1_vtbl[32];
static void *g_sim_dd2_vtbl[32];
static void *g_sim_dds1_vtbl[40];
static void *g_sim_dds4_vtbl[40];

static HRESULT WINAPI sim_ddp8_surf_QI(void *self, const GUID *riid, void **ppv)
{
    SimDDP8Surf *s = (SimDDP8Surf *)self;
    if (!s || !riid || !ppv) {
        return E_FAIL;
    }
    if (ddp8_guid_eq(riid, &DDP8_IID_IDirectDrawSurface4) && s->dds4_peer) {
        s->dds4_peer->refcnt++;
        *ppv = s->dds4_peer;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG WINAPI sim_ddp8_surf_AddRef(void *self)
{
    SimDDP8Surf *s = (SimDDP8Surf *)self;
    return s ? ++s->refcnt : 0u;
}

static ULONG WINAPI sim_ddp8_surf_Release(void *self)
{
    SimDDP8Surf *s = (SimDDP8Surf *)self;
    if (!s || s->refcnt == 0u) {
        return 0u;
    }
    return --s->refcnt;
}

static HRESULT WINAPI sim_ddp8_surf_Blt(void *self, RECT *dr, void *src_raw,
                                        RECT *sr, DWORD flags, void *fx)
{
    SimDDP8Surf *dst = (SimDDP8Surf *)self;
    SimDDP8Surf *src = (SimDDP8Surf *)src_raw;
    size_t i;
    (void)dr; (void)sr; (void)flags; (void)fx;
    if (!dst || !src) {
        return E_FAIL;
    }
    dst->blt_calls++;
    if (FAILED(dst->blt_result)) {
        return dst->blt_result;
    }
    for (i = 0; i < sizeof(dst->pixels); i++) {
        dst->pixels[i] = src->pixels[i];
    }
    return S_OK;
}

static HRESULT WINAPI sim_ddp8_surf_Flip(void *self, void *ovr, DWORD flags)
{
    (void)self; (void)ovr; (void)flags;
    return E_FAIL;
}

static HRESULT WINAPI sim_ddp8_surf_GetAttached(void *self, DWORD *caps,
                                                void **out_surf)
{
    (void)self; (void)caps; (void)out_surf;
    return E_FAIL;
}

static HRESULT WINAPI sim_ddp8_surf_GetCaps(void *self, DWORD *out_caps)
{
    SimDDP8Surf *s = (SimDDP8Surf *)self;
    if (!s || !out_caps) {
        return E_FAIL;
    }
    *out_caps = s->caps;
    return S_OK;
}

static HRESULT WINAPI sim_ddp8_surf_GetFlipStatus(void *self, DWORD flags)
{
    (void)self; (void)flags;
    return E_FAIL;
}

static HRESULT WINAPI sim_ddp8_surf_GetDesc(void *self, void *out_raw)
{
    SimDDP8Surf *s = (SimDDP8Surf *)self;
    DDP8_DDSURFACEDESC *d = (DDP8_DDSURFACEDESC *)out_raw;
    if (!s || !d) {
        return E_FAIL;
    }
    d->dwFlags = DDP8_DDSD_CAPS | DDP8_DDSD_WIDTH | DDP8_DDSD_HEIGHT;
    d->dwWidth = s->width;
    d->dwHeight = s->height;
    d->dwCaps = s->caps;
    return S_OK;
}

static HRESULT WINAPI sim_ddp8_surf_Lock(void *self, RECT *r, void *desc_raw,
                                         DWORD flags, HANDLE ev)
{
    SimDDP8Surf *s = (SimDDP8Surf *)self;
    DDP8_DDSURFACEDESC *d = (DDP8_DDSURFACEDESC *)desc_raw;
    DWORD expect = (s && s->ver >= 4u) ? sizeof(DDP8_DDSURFACEDESC2)
                                       : sizeof(DDP8_DDSURFACEDESC);
    (void)r; (void)flags; (void)ev;
    if (!s || !d || d->dwSize != expect) {
        return E_FAIL;
    }
    d->dwWidth = s->width;
    d->dwHeight = s->height;
    d->lPitch = s->width;
    d->lpSurface = (uint32_t)(uintptr_t)s->pixels;
    return S_OK;
}

static HRESULT WINAPI sim_ddp8_surf_Restore(void *self)
{
    SimDDP8Surf *s = (SimDDP8Surf *)self;
    if (!s) {
        return E_FAIL;
    }
    s->restore_calls++;
    return S_OK;
}

static HRESULT WINAPI sim_ddp8_surf_SetPalette(void *self, void *pal)
{
    SimDDP8Surf *s = (SimDDP8Surf *)self;
    if (!s) {
        return E_FAIL;
    }
    s->palette = pal;
    s->set_palette_calls++;
    return S_OK;
}

static HRESULT WINAPI sim_ddp8_surf_Unlock(void *self, void *arg)
{
    SimDDP8Surf *s = (SimDDP8Surf *)self;
    if (!s) {
        return E_FAIL;
    }
    if (s->ver >= 4u && arg != NULL) {
        return E_FAIL;
    }
    return S_OK;
}

static HRESULT WINAPI sim_ddp8_dd_QI(void *self, const GUID *riid, void **ppv)
{
    SimDDP8Dev *d = (SimDDP8Dev *)self;
    if (d && d->dd2_peer && ddp8_guid_eq(riid, &DDP8_IID_IDirectDraw2)) {
        *ppv = d->dd2_peer;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static HRESULT WINAPI sim_ddp8_dd_CreateSurface(void *self, void *desc_raw,
                                                void **out_surf, void *outer)
{
    SimDDP8Dev *d = (SimDDP8Dev *)self;
    const DDP8_DDSURFACEDESC *desc = (const DDP8_DDSURFACEDESC *)desc_raw;
    SimDDP8Surf *s;
    SimDDP8Surf *s4;
    (void)outer;
    if (!d || !desc || !out_surf || d->created_count >= 12u) {
        return E_FAIL;
    }
    if (d->fail_sysmem_offscreen &&
        (desc->dwCaps & (DDP8_DDSCAPS_OFFSCREENPLAIN | DDP8_DDSCAPS_SYSTEMMEMORY)) ==
            (DDP8_DDSCAPS_OFFSCREENPLAIN | DDP8_DDSCAPS_SYSTEMMEMORY)) {
        return E_FAIL;
    }
    s = &d->pool[d->created_count];
    s4 = &d->dds4_pool[d->created_count];
    d->created_count++;
    d->last_create_caps = desc->dwCaps;
    memset(s, 0, sizeof(*s));
    memset(s4, 0, sizeof(*s4));
    s->vtbl = g_sim_dds1_vtbl;
    s->ver = 1u;
    s->refcnt = 1u;
    s->width = (desc->dwFlags & DDP8_DDSD_WIDTH) ? desc->dwWidth : d->mode->w;
    s->height = (desc->dwFlags & DDP8_DDSD_HEIGHT) ? desc->dwHeight : d->mode->h;
    s->caps = desc->dwCaps;
    s->blt_result = S_OK;
    s->dds4_peer = s4;
    s4->vtbl = g_sim_dds4_vtbl;
    s4->ver = 4u;
    s4->refcnt = 0u;
    s4->width = s->width;
    s4->height = s->height;
    s4->caps = s->caps;
    s4->blt_result = S_OK;
    *out_surf = s;
    return S_OK;
}

static HRESULT WINAPI sim_ddp8_dd_GetDisplayMode(void *self, void *desc_raw)
{
    SimDDP8Dev *d = (SimDDP8Dev *)self;
    DDP8_DDSURFACEDESC *desc = (DDP8_DDSURFACEDESC *)desc_raw;
    if (!d || !desc || d->mode->bpp == 0u) {
        return E_FAIL;
    }
    desc->dwWidth = d->mode->w;
    desc->dwHeight = d->mode->h;
    desc->ddpfPixelFormat.dwSize = sizeof(DDP8_DDPIXELFORMAT);
    desc->ddpfPixelFormat.dwBitCount = d->mode->bpp;
    desc->ddpfPixelFormat.dwFlags = (d->mode->bpp == 8u)
                                        ? DDP8_DDPF_PALETTEINDEXED8
                                        : DDP8_DDPF_RGB;
    return S_OK;
}

static HRESULT WINAPI sim_ddp8_dd_RestoreMode(void *self)
{
    SimDDP8Dev *d = (SimDDP8Dev *)self;
    if (d) {
        d->mode->w = 0u;
        d->mode->h = 0u;
        d->mode->bpp = 0u;
    }
    return S_OK;
}

static HRESULT WINAPI sim_ddp8_dd1_SetMode(void *self, DWORD w, DWORD h, DWORD bpp)
{
    SimDDP8Dev *d = (SimDDP8Dev *)self;
    if (d) {
        d->mode->w = w;
        d->mode->h = h;
        d->mode->bpp = bpp;
    }
    return S_OK;
}

static HRESULT WINAPI sim_ddp8_dd2_SetMode(void *self, DWORD w, DWORD h, DWORD bpp,
                                           DWORD refresh, DWORD flags)
{
    SimDDP8Dev *d = (SimDDP8Dev *)self;
    (void)refresh; (void)flags;
    if (d) {
        d->mode->w = w;
        d->mode->h = h;
        d->mode->bpp = bpp;
    }
    return S_OK;
}

static int sim_ddp8_is_vmware_true(void *dd, unsigned ver)
{
    (void)dd; (void)ver;
    return 1;
}

static int sim_ddp8_is_vmware_false(void *dd, unsigned ver)
{
    (void)dd; (void)ver;
    return 0;
}

static void sim_ddp8_reset_vtables_and_state(void)
{
    memset(g_ddp8_chains, 0, sizeof(g_ddp8_chains));
    memset(&g_ddp8_stats, 0, sizeof(g_ddp8_stats));
    g_ddp8_active_chains = 0;
    g_ddp8_offscreen_logged = 0;
    g_ddp8_mode_w = 0u;
    g_ddp8_mode_h = 0u;
    g_ddp8_mode_bpp = 0u;
    g_ddp8_orig_DD1_QI = NULL;
    g_ddp8_orig_DD1_CreateSurface = NULL;
    g_ddp8_orig_DD1_RestoreMode = NULL;
    g_ddp8_orig_DD1_SetDisplayMode = NULL;
    g_ddp8_orig_DD2_QI = NULL;
    g_ddp8_orig_DD2_CreateSurface = NULL;
    g_ddp8_orig_DD2_RestoreMode = NULL;
    g_ddp8_orig_DD2_SetDisplayMode = NULL;
    g_ddp8_orig_DDS1_QI = NULL;
    g_ddp8_orig_DDS1_Release = NULL;
    g_ddp8_orig_DDS1_Flip = NULL;
    g_ddp8_orig_DDS1_GetAttached = NULL;
    g_ddp8_orig_DDS1_GetCaps = NULL;
    g_ddp8_orig_DDS1_GetFlipStatus = NULL;
    g_ddp8_orig_DDS1_GetDesc = NULL;
    g_ddp8_orig_DDS1_Restore = NULL;
    g_ddp8_orig_DDS1_SetPalette = NULL;
    g_ddp8_orig_DDS4_QI = NULL;
    g_ddp8_orig_DDS4_Release = NULL;
    g_ddp8_orig_DDS4_Flip = NULL;
    g_ddp8_orig_DDS4_GetAttached = NULL;
    g_ddp8_orig_DDS4_GetCaps = NULL;
    g_ddp8_orig_DDS4_GetFlipStatus = NULL;
    g_ddp8_orig_DDS4_GetDesc = NULL;
    g_ddp8_orig_DDS4_Restore = NULL;
    g_ddp8_orig_DDS4_SetPalette = NULL;

    memset(g_sim_dd1_vtbl, 0, sizeof(g_sim_dd1_vtbl));
    g_sim_dd1_vtbl[0] = (void *)sim_ddp8_dd_QI;
    g_sim_dd1_vtbl[6] = (void *)sim_ddp8_dd_CreateSurface;
    g_sim_dd1_vtbl[12] = (void *)sim_ddp8_dd_GetDisplayMode;
    g_sim_dd1_vtbl[19] = (void *)sim_ddp8_dd_RestoreMode;
    g_sim_dd1_vtbl[21] = (void *)sim_ddp8_dd1_SetMode;

    memset(g_sim_dd2_vtbl, 0, sizeof(g_sim_dd2_vtbl));
    g_sim_dd2_vtbl[0] = (void *)sim_ddp8_dd_QI;
    g_sim_dd2_vtbl[6] = (void *)sim_ddp8_dd_CreateSurface;
    g_sim_dd2_vtbl[12] = (void *)sim_ddp8_dd_GetDisplayMode;
    g_sim_dd2_vtbl[19] = (void *)sim_ddp8_dd_RestoreMode;
    g_sim_dd2_vtbl[21] = (void *)sim_ddp8_dd2_SetMode;

    memset(g_sim_dds1_vtbl, 0, sizeof(g_sim_dds1_vtbl));
    g_sim_dds1_vtbl[0] = (void *)sim_ddp8_surf_QI;
    g_sim_dds1_vtbl[1] = (void *)sim_ddp8_surf_AddRef;
    g_sim_dds1_vtbl[2] = (void *)sim_ddp8_surf_Release;
    g_sim_dds1_vtbl[5] = (void *)sim_ddp8_surf_Blt;
    g_sim_dds1_vtbl[11] = (void *)sim_ddp8_surf_Flip;
    g_sim_dds1_vtbl[12] = (void *)sim_ddp8_surf_GetAttached;
    g_sim_dds1_vtbl[14] = (void *)sim_ddp8_surf_GetCaps;
    g_sim_dds1_vtbl[18] = (void *)sim_ddp8_surf_GetFlipStatus;
    g_sim_dds1_vtbl[22] = (void *)sim_ddp8_surf_GetDesc;
    g_sim_dds1_vtbl[25] = (void *)sim_ddp8_surf_Lock;
    g_sim_dds1_vtbl[27] = (void *)sim_ddp8_surf_Restore;
    g_sim_dds1_vtbl[31] = (void *)sim_ddp8_surf_SetPalette;
    g_sim_dds1_vtbl[32] = (void *)sim_ddp8_surf_Unlock;
    ddp8_copy_bytes(g_sim_dds4_vtbl, g_sim_dds1_vtbl, sizeof(g_sim_dds4_vtbl));
}

static int run_ddraw_p8_decision_tests(void)
{
    DDP8_DDSURFACEDESC d;

    memset(&d, 0, sizeof(d));
    d.dwSize = sizeof(d);
    d.dwFlags = DDP8_DDSD_CAPS | DDP8_DDSD_BACKBUFFERCOUNT;
    d.dwBackBufferCount = 1u;
    d.dwCaps = DDP8_DDSCAPS_PRIMARYSURFACE | DDP8_DDSCAPS_FLIP | DDP8_DDSCAPS_COMPLEX;
    if (!ddp8_should_emulate_flip_primary(&d, 8u) ||
        ddp8_should_emulate_flip_primary(&d, 16u) ||
        ddp8_should_emulate_flip_primary(&d, 32u)) {
        return 95;
    }
    d.dwCaps = DDP8_DDSCAPS_PRIMARYSURFACE;
    if (ddp8_should_emulate_flip_primary(&d, 8u)) {
        return 96;
    }
    d.dwCaps = DDP8_DDSCAPS_PRIMARYSURFACE | DDP8_DDSCAPS_FLIP | DDP8_DDSCAPS_3DDEVICE;
    if (ddp8_should_emulate_flip_primary(&d, 8u)) {
        return 97;
    }

    memset(&d, 0, sizeof(d));
    d.dwSize = sizeof(d);
    d.dwFlags = DDP8_DDSD_CAPS | DDP8_DDSD_WIDTH | DDP8_DDSD_HEIGHT;
    d.dwWidth = 150u;
    d.dwHeight = 26u;
    d.dwCaps = DDP8_DDSCAPS_OFFSCREENPLAIN;
    if (!ddp8_should_steer_offscreen_sysmem(&d, 8u) ||
        ddp8_should_steer_offscreen_sysmem(&d, 16u)) {
        return 98;
    }
    d.dwCaps = DDP8_DDSCAPS_OFFSCREENPLAIN | DDP8_DDSCAPS_VIDEOMEMORY;
    if (ddp8_should_steer_offscreen_sysmem(&d, 8u)) {
        return 99;
    }
    d.dwCaps = DDP8_DDSCAPS_OFFSCREENPLAIN | DDP8_DDSCAPS_SYSTEMMEMORY;
    if (ddp8_should_steer_offscreen_sysmem(&d, 8u)) {
        return 100;
    }
    d.dwCaps = DDP8_DDSCAPS_OFFSCREENPLAIN | DDP8_DDSCAPS_TEXTURE;
    if (ddp8_should_steer_offscreen_sysmem(&d, 8u)) {
        return 101;
    }
    return 0;
}

static int run_ddraw_p8_flip_and_caps_checks(SimDDP8Surf *pri, SimDDP8Surf *bb)
{
    DDP8_DDSURFACEDESC qd;
    DWORD caps = 0u;

    memset(&qd, 0, sizeof(qd));
    qd.dwSize = sizeof(qd);
    if (((PFN_DDP8_Surf_GetCaps)pri->vtbl[14])(pri, &caps) != S_OK ||
        (caps & DDP8_DDSCAPS_FLIP) == 0u ||
        ((PFN_DDP8_Surf_GetSurfaceDesc)pri->vtbl[22])(pri, &qd) != S_OK ||
        qd.dwBackBufferCount != 1u ||
        ((PFN_DDP8_Surf_GetCaps)bb->vtbl[14])(bb, &caps) != S_OK ||
        (caps & DDP8_DDSCAPS_BACKBUFFER) == 0u ||
        ((PFN_DDP8_Surf_GetFlipStatus)pri->vtbl[18])(pri, 0u) != S_OK ||
        ((PFN_DDP8_Surf_SetPalette)pri->vtbl[31])(pri, (void *)(uintptr_t)0x1234u) != S_OK ||
        bb->palette != (void *)(uintptr_t)0x1234u ||
        ((PFN_DDP8_Surf_Restore)pri->vtbl[27])(pri) != S_OK ||
        bb->restore_calls != 1u) {
        return 108;
    }

    bb->pixels[0] = 0x5Au;
    bb->pixels[63] = 0xA5u;
    if (((PFN_DDP8_Surf_Flip)pri->vtbl[11])(pri, NULL, DDP8_DDFLIP_NOVSYNC) != S_OK ||
        pri->blt_calls != 1u || pri->pixels[0] != 0x5Au || pri->pixels[63] != 0xA5u) {
        return 109;
    }
    bb->pixels[0] = 0x7Eu;
    pri->blt_result = E_FAIL;
    if (((PFN_DDP8_Surf_Flip)pri->vtbl[11])(pri, NULL, DDP8_DDFLIP_NOVSYNC) != S_OK ||
        pri->pixels[0] != 0x7Eu) {
        return 110;
    }
    pri->blt_result = DDP8_DDERR_SURFACELOST;
    if (((PFN_DDP8_Surf_Flip)pri->vtbl[11])(pri, NULL, DDP8_DDFLIP_NOVSYNC) !=
        DDP8_DDERR_SURFACELOST) {
        return 111;
    }
    pri->blt_result = S_OK;
    return 0;
}

static int run_ddraw_p8_offscreen_checks(SimDDP8Dev *dd1, SimDDP8Dev *dd2)
{
    DDP8_DDSURFACEDESC d;
    void *off_raw = NULL;

    memset(&d, 0, sizeof(d));
    d.dwSize = sizeof(d);
    d.dwFlags = DDP8_DDSD_CAPS | DDP8_DDSD_WIDTH | DDP8_DDSD_HEIGHT;
    d.dwWidth = 150u;
    d.dwHeight = 26u;
    d.dwCaps = DDP8_DDSCAPS_OFFSCREENPLAIN;
    if (((PFN_DDP8_CreateSurface)dd1->vtbl[6])(dd1, &d, &off_raw, NULL) != S_OK ||
        (dd1->last_create_caps & DDP8_DDSCAPS_SYSTEMMEMORY) == 0u) {
        return 116;
    }
    dd1->fail_sysmem_offscreen = 1;
    if (((PFN_DDP8_CreateSurface)dd1->vtbl[6])(dd1, &d, &off_raw, NULL) != S_OK ||
        (dd1->last_create_caps & DDP8_DDSCAPS_SYSTEMMEMORY) != 0u) {
        return 117;
    }
    dd1->fail_sysmem_offscreen = 0;

    if (((PFN_DDP8_DDN_SetDisplayMode)dd2->vtbl[21])(dd2, 800u, 600u, 16u, 0u, 0u) != S_OK ||
        ((PFN_DDP8_CreateSurface)dd1->vtbl[6])(dd1, &d, &off_raw, NULL) != S_OK ||
        (dd1->last_create_caps & DDP8_DDSCAPS_SYSTEMMEMORY) != 0u) {
        return 118;
    }
    return 0;
}

static int run_ddraw_p8_compat_tests(void)
{
    static SimDDP8Dev dd1, dd2;
    static SimDDP8Mode shared_mode;
    void *dd2_out = NULL;
    void *pri_raw = NULL;
    void *bb_raw = NULL;
    void *pri4_raw = NULL;
    void *bb4_raw = NULL;
    SimDDP8Surf *pri;
    SimDDP8Surf *bb;
    SimDDP8Surf *pri4;
    DDP8_DDSURFACEDESC d;
    Y2KDDrawP8CompatStats st;
    DWORD req_bb = DDP8_DDSCAPS_BACKBUFFER;
    int rc;

    rc = run_ddraw_p8_decision_tests();
    if (rc != 0) {
        return rc;
    }

    sim_ddp8_reset_vtables_and_state();
    g_test_apply_vtable_patch = 1;

    memset(&shared_mode, 0, sizeof(shared_mode));
    memset(&dd1, 0, sizeof(dd1));
    memset(&dd2, 0, sizeof(dd2));
    dd1.vtbl = g_sim_dd1_vtbl;
    dd1.ver = 1u;
    dd1.mode = &shared_mode;
    dd1.dd2_peer = &dd2;
    dd2.vtbl = g_sim_dd2_vtbl;
    dd2.ver = 2u;
    dd2.mode = &shared_mode;

    y2kbox_ddraw_p8_compat_attach(&dd1, 1u, sim_ddp8_is_vmware_false);
    if (g_sim_dd1_vtbl[6] != (void *)sim_ddp8_dd_CreateSurface) {
        g_test_apply_vtable_patch = 0;
        return 102;
    }

    y2kbox_ddraw_p8_compat_attach(&dd1, 1u, sim_ddp8_is_vmware_true);
    if (((PFN_DDP8_QI)dd1.vtbl[0])(&dd1, &DDP8_IID_IDirectDraw2, &dd2_out) != S_OK ||
        dd2_out != &dd2 ||
        ((PFN_DDP8_DDN_SetDisplayMode)dd2.vtbl[21])(&dd2, 8u, 8u, 8u, 0u, 0u) != S_OK) {
        g_test_apply_vtable_patch = 0;
        return 103;
    }

    memset(&d, 0, sizeof(d));
    d.dwSize = sizeof(d);
    d.dwFlags = DDP8_DDSD_CAPS | DDP8_DDSD_BACKBUFFERCOUNT;
    d.dwBackBufferCount = 1u;
    d.dwCaps = DDP8_DDSCAPS_PRIMARYSURFACE | DDP8_DDSCAPS_FLIP | DDP8_DDSCAPS_COMPLEX;
    if (((PFN_DDP8_CreateSurface)dd1.vtbl[6])(&dd1, &d, &pri_raw, NULL) != S_OK ||
        !pri_raw || dd1.created_count != 2u) {
        g_test_apply_vtable_patch = 0;
        return 104;
    }
    pri = (SimDDP8Surf *)pri_raw;
    if ((pri->caps & (DDP8_DDSCAPS_FLIP | DDP8_DDSCAPS_COMPLEX)) != 0u ||
        ((PFN_DDP8_Surf_GetAttached)pri->vtbl[12])(pri, &req_bb, &bb_raw) != S_OK ||
        !bb_raw) {
        g_test_apply_vtable_patch = 0;
        return 106;
    }
    bb = (SimDDP8Surf *)bb_raw;
    if (bb->refcnt != 2u || (bb->caps & DDP8_DDSCAPS_SYSTEMMEMORY) == 0u) {
        g_test_apply_vtable_patch = 0;
        return 107;
    }

    rc = run_ddraw_p8_flip_and_caps_checks(pri, bb);
    if (rc != 0) {
        g_test_apply_vtable_patch = 0;
        return rc;
    }

    if (((PFN_DDP8_QI)pri->vtbl[0])(pri, &DDP8_IID_IDirectDrawSurface4, &pri4_raw) != S_OK ||
        !pri4_raw) {
        g_test_apply_vtable_patch = 0;
        return 112;
    }
    pri4 = (SimDDP8Surf *)pri4_raw;
    if (((PFN_DDP8_Release)pri->vtbl[2])(pri) != 0u ||
        g_ddp8_active_chains != 1 || bb->refcnt != 2u ||
        ((PFN_DDP8_Surf_GetAttached)pri4->vtbl[12])(pri4, &req_bb, &bb4_raw) != S_OK ||
        bb4_raw != bb->dds4_peer) {
        g_test_apply_vtable_patch = 0;
        return 114;
    }
    bb->pixels[1] = 0xC3u;
    pri4->blt_result = E_FAIL;
    if (((PFN_DDP8_Surf_Flip)pri4->vtbl[11])(pri4, NULL, DDP8_DDFLIP_NOVSYNC) != S_OK ||
        pri4->pixels[1] != 0xC3u) {
        g_test_apply_vtable_patch = 0;
        return 115;
    }

    rc = run_ddraw_p8_offscreen_checks(&dd1, &dd2);
    if (rc != 0) {
        g_test_apply_vtable_patch = 0;
        return rc;
    }

    if (((PFN_DDP8_Release)bb->vtbl[2])(bb) != 1u ||
        ((PFN_DDP8_Release)pri4->vtbl[2])(pri4) != 0u ||
        g_ddp8_active_chains != 0 || bb->refcnt != 0u) {
        g_test_apply_vtable_patch = 0;
        return 119;
    }

    y2kbox_ddraw_p8_compat_get_stats(&st);
    g_test_apply_vtable_patch = 0;
    if (st.flip_chains_created != 1ul || st.flip_chains_released != 1ul ||
        st.flips_presented != 3ul || st.flips_blt_fallback != 2ul ||
        st.attached_queries != 2ul || st.flip_status_handled != 1ul ||
        st.palette_mirrored != 1ul || st.restore_mirrored != 1ul ||
        st.offscreen_steered != 1ul || st.offscreen_fallback != 1ul) {
        return 120;
    }
    return 0;
}


/* ---- Simulated DirectDraw 4 / Direct3D 3 objects for y2kbox_ddraw_ck_compat tests ---- */
typedef struct SimDDCKSurf SimDDCKSurf;
struct SimDDCKSurf {
    void **vtbl;
    void *tex2_obj;
    ULONG ref;
    DDCK_DDSURFACEDESC2 desc;
    uint16_t pixels[4 * 4];
    SimDDCKSurf *mip;
};

typedef struct {
    void **vtbl;
    SimDDCKSurf *surf;
} SimDDCKTex2;

typedef struct {
    void **vtbl;
    DWORD rs[64];
    DWORD tss[2][32];
    void *bound_tex[2];
} SimDDCKDev3;

typedef struct {
    void **vtbl;
    SimDDCKDev3 *dev;
} SimDDCKD3D3;

typedef struct {
    void **vtbl;
    SimDDCKSurf *next_surf;
    SimDDCKD3D3 *d3d3;
    DDCK_DDSURFACEDESC2 last_create_desc;
    int create_calls;
} SimDDCKDev;

static SimDDCKDev *g_sim_ck_dd4_ptr;
static SimDDCKDev g_sim_ck_dd1;
static SimDDCKDev g_sim_ck_dd4;
static int sim_ck_is_vmware(void *dd, unsigned ver) { (void)ver; return dd == &g_sim_ck_dd1 || dd == &g_sim_ck_dd4; }

static HRESULT WINAPI sim_ck_dd_qi(void *self, const GUID *riid, void **ppv)
{
    SimDDCKDev *d = (SimDDCKDev *)self;
    if (ddck_guid_eq(riid, &DDCK_IID_IDirectDraw4)) {
        *ppv = g_sim_ck_dd4_ptr;
        return S_OK;
    }
    if (ddck_guid_eq(riid, &DDCK_IID_IDirect3D3) && d->d3d3) {
        *ppv = d->d3d3;
        return S_OK;
    }
    return E_FAIL;
}

static HRESULT WINAPI sim_ck_dd4_create_surface(void *self, void *desc_raw, void **out, void *outer)
{
    SimDDCKDev *d = (SimDDCKDev *)self;
    (void)outer;
    d->create_calls++;
    if (desc_raw) {
        d->last_create_desc = *(const DDCK_DDSURFACEDESC2 *)desc_raw;
    }
    if (!d->next_surf) {
        return E_FAIL;
    }
    d->next_surf->desc = d->last_create_desc;
    d->next_surf->ref = 1u;
    *out = d->next_surf;
    return S_OK;
}

static HRESULT WINAPI sim_ck_d3d3_create_device(void *self, const GUID *clsid, void *surf, void **out, void *outer)
{
    SimDDCKD3D3 *d = (SimDDCKD3D3 *)self;
    (void)clsid; (void)surf; (void)outer;
    *out = d->dev;
    return S_OK;
}

static HRESULT WINAPI sim_ck_dev3_get_rs(void *self, DWORD st, DWORD *val)
{
    SimDDCKDev3 *d = (SimDDCKDev3 *)self;
    *val = (st < 64u) ? d->rs[st] : 0u;
    return S_OK;
}

static HRESULT WINAPI sim_ck_dev3_set_rs(void *self, DWORD st, DWORD val)
{
    SimDDCKDev3 *d = (SimDDCKDev3 *)self;
    if (st < 64u) { d->rs[st] = val; }
    return S_OK;
}

static HRESULT WINAPI sim_ck_dev3_set_tex(void *self, DWORD stage, void *tex)
{
    SimDDCKDev3 *d = (SimDDCKDev3 *)self;
    if (stage < 2u) { d->bound_tex[stage] = tex; }
    return S_OK;
}

static HRESULT WINAPI sim_ck_dev3_get_tss(void *self, DWORD stage, DWORD t, DWORD *val)
{
    SimDDCKDev3 *d = (SimDDCKDev3 *)self;
    *val = (stage < 2u && t < 32u) ? d->tss[stage][t] : 0u;
    return S_OK;
}

static HRESULT WINAPI sim_ck_dev3_set_tss(void *self, DWORD stage, DWORD t, DWORD val)
{
    SimDDCKDev3 *d = (SimDDCKDev3 *)self;
    if (stage < 2u && t < 32u) { d->tss[stage][t] = val; }
    return S_OK;
}

static HRESULT WINAPI sim_ck_tex2_load(void *self, void *src) { (void)self; (void)src; return S_OK; }
static ULONG WINAPI sim_ck_tex2_release(void *self) { (void)self; return 0u; }

static HRESULT WINAPI sim_ck_surf_qi(void *self, const GUID *riid, void **ppv)
{
    SimDDCKSurf *s = (SimDDCKSurf *)self;
    if (ddck_guid_eq(riid, &DDCK_IID_IDirect3DTexture2) && s->tex2_obj) {
        *ppv = s->tex2_obj;
        return S_OK;
    }
    return E_FAIL;
}

static ULONG WINAPI sim_ck_surf_release(void *self)
{
    SimDDCKSurf *s = (SimDDCKSurf *)self;
    if (s->ref > 0u) { s->ref--; }
    return s->ref;
}

static HRESULT WINAPI sim_ck_surf_get_attached(void *self, void *caps, void **out)
{
    SimDDCKSurf *s = (SimDDCKSurf *)self;
    (void)caps;
    if (s->mip) {
        s->mip->ref++;
        *out = s->mip;
        return S_OK;
    }
    return E_FAIL;
}

static HRESULT WINAPI sim_ck_surf_get_ck(void *self, DWORD flags, DWORD *ck)
{
    (void)self; (void)flags; (void)ck;
    return E_FAIL;
}

static HRESULT WINAPI sim_ck_surf_get_pf(void *self, DDCK_DDPIXELFORMAT *pf)
{
    SimDDCKSurf *s = (SimDDCKSurf *)self;
    *pf = s->desc.base.ddpfPixelFormat;
    return S_OK;
}

static HRESULT WINAPI sim_ck_surf_get_desc(void *self, void *desc_raw)
{
    SimDDCKSurf *s = (SimDDCKSurf *)self;
    *(DDCK_DDSURFACEDESC2 *)desc_raw = s->desc;
    return S_OK;
}

static HRESULT WINAPI sim_ck_surf_lock(void *self, RECT *r, void *desc_raw, DWORD f, HANDLE ev)
{
    SimDDCKSurf *s = (SimDDCKSurf *)self;
    DDCK_DDSURFACEDESC2 *d = (DDCK_DDSURFACEDESC2 *)desc_raw;
    (void)r; (void)f; (void)ev;
    *d = s->desc;
    d->base.lPitch = s->desc.base.dwWidth * 2u;
    d->base.lpSurface = (uint32_t)(uintptr_t)s->pixels;
    return S_OK;
}

static HRESULT WINAPI sim_ck_surf_set_ck(void *self, DWORD flags, DWORD *ck)
{
    (void)self; (void)flags; (void)ck;
    return E_FAIL;
}

static HRESULT WINAPI sim_ck_surf_unlock(void *self, RECT *r)
{
    (void)self; (void)r;
    return S_OK;
}

static int run_ddraw_ck_compat_tests(void)
{
    static void *dd1_vtbl[32], *dd4_vtbl[32], *d3d3_vtbl[16], *dev3_vtbl[48], *dds4_vtbl[48], *tex2_vtbl[8];
    static SimDDCKD3D3 d3d3;
    static SimDDCKDev3 dev3;
    static SimDDCKSurf surf, mip;
    static SimDDCKTex2 tex2;
    void *out_dd4 = NULL, *out_d3d3 = NULL, *out_dev3 = NULL, *out_surf = NULL, *out_tex = NULL, *out_mip = NULL;
    DDCK_DDSURFACEDESC2 req, got_desc;
    DDCK_DDPIXELFORMAT got_pf;
    DWORD got_ck[2] = { 99u, 99u };
    Y2KDDrawCkCompatStats stats;
    uint16_t *p;
    int saved_apply = g_test_apply_vtable_patch;
    int saved_trace = fake_d3d9_trace_on;

    g_test_apply_vtable_patch = 1;
    fake_d3d9_trace_on = 0;

    memset(g_ddck_surfaces, 0, sizeof(g_ddck_surfaces));
    memset(g_ddck_aliases, 0, sizeof(g_ddck_aliases));
    memset(g_ddck_devices, 0, sizeof(g_ddck_devices));
    memset(&g_ddck_stats, 0, sizeof(g_ddck_stats));
    g_ddck_active_count = 0;

    g_ddck_orig_DD1_QI = NULL;
    g_ddck_orig_DD4_QI = NULL;
    g_ddck_orig_DD4_CreateSurface = NULL;
    g_ddck_orig_D3D3_CreateDevice = NULL;
    g_ddck_orig_Dev3_SetRS = NULL;
    g_ddck_orig_Dev3_SetTexture = NULL;
    g_ddck_orig_Dev3_SetTSS = NULL;
    g_ddck_orig_Tex2_Release = NULL;
    g_ddck_orig_Tex2_Load = NULL;
    g_ddck_orig_DDS4_QI = NULL;
    g_ddck_orig_DDS4_Release = NULL;
    g_ddck_orig_DDS4_Blt = NULL;
    g_ddck_orig_DDS4_BltFast = NULL;
    g_ddck_orig_DDS4_EnumAttached = NULL;
    g_ddck_orig_DDS4_GetAttached = NULL;
    g_ddck_orig_DDS4_GetColorKey = NULL;
    g_ddck_orig_DDS4_GetPF = NULL;
    g_ddck_orig_DDS4_GetDesc = NULL;
    g_ddck_orig_DDS4_Lock = NULL;
    g_ddck_orig_DDS4_SetColorKey = NULL;
    g_ddck_orig_DDS4_Unlock = NULL;

    memset(dd1_vtbl, 0, sizeof(dd1_vtbl));
    memset(dd4_vtbl, 0, sizeof(dd4_vtbl));
    memset(d3d3_vtbl, 0, sizeof(d3d3_vtbl));
    memset(dev3_vtbl, 0, sizeof(dev3_vtbl));
    memset(dds4_vtbl, 0, sizeof(dds4_vtbl));
    memset(tex2_vtbl, 0, sizeof(tex2_vtbl));

    dd1_vtbl[0] = (void *)sim_ck_dd_qi;
    dd4_vtbl[0] = (void *)sim_ck_dd_qi;
    dd4_vtbl[6] = (void *)sim_ck_dd4_create_surface;
    d3d3_vtbl[8] = (void *)sim_ck_d3d3_create_device;
    dev3_vtbl[21] = (void *)sim_ck_dev3_get_rs;
    dev3_vtbl[22] = (void *)sim_ck_dev3_set_rs;
    dev3_vtbl[38] = (void *)sim_ck_dev3_set_tex;
    dev3_vtbl[39] = (void *)sim_ck_dev3_get_tss;
    dev3_vtbl[40] = (void *)sim_ck_dev3_set_tss;
    dds4_vtbl[0] = (void *)sim_ck_surf_qi;
    dds4_vtbl[2] = (void *)sim_ck_surf_release;
    dds4_vtbl[12] = (void *)sim_ck_surf_get_attached;
    dds4_vtbl[16] = (void *)sim_ck_surf_get_ck;
    dds4_vtbl[21] = (void *)sim_ck_surf_get_pf;
    dds4_vtbl[22] = (void *)sim_ck_surf_get_desc;
    dds4_vtbl[25] = (void *)sim_ck_surf_lock;
    dds4_vtbl[29] = (void *)sim_ck_surf_set_ck;
    dds4_vtbl[32] = (void *)sim_ck_surf_unlock;
    tex2_vtbl[2] = (void *)sim_ck_tex2_release;
    tex2_vtbl[5] = (void *)sim_ck_tex2_load;

    memset(&g_sim_ck_dd1, 0, sizeof(g_sim_ck_dd1));
    memset(&g_sim_ck_dd4, 0, sizeof(g_sim_ck_dd4));
    memset(&d3d3, 0, sizeof(d3d3));
    memset(&dev3, 0, sizeof(dev3));
    memset(&surf, 0, sizeof(surf));
    memset(&mip, 0, sizeof(mip));
    memset(&tex2, 0, sizeof(tex2));

    g_sim_ck_dd1.vtbl = dd1_vtbl;
    g_sim_ck_dd4.vtbl = dd4_vtbl;
    g_sim_ck_dd4.d3d3 = &d3d3;
    g_sim_ck_dd4.next_surf = &surf;
    g_sim_ck_dd4_ptr = &g_sim_ck_dd4;
    d3d3.vtbl = d3d3_vtbl;
    d3d3.dev = &dev3;
    dev3.vtbl = dev3_vtbl;
    dev3.rs[DDCK_D3DRS_ALPHATESTENABLE] = 0u;
    dev3.rs[DDCK_D3DRS_ALPHAREF] = 3u;
    dev3.rs[DDCK_D3DRS_ALPHAFUNC] = 4u;
    dev3.tss[0][DDCK_D3DTSS_ALPHAOP] = 4u;   /* D3DTOP_MODULATE */
    dev3.tss[0][DDCK_D3DTSS_ALPHAARG1] = 1u; /* D3DTA_CURRENT */
    tex2.vtbl = tex2_vtbl;
    tex2.surf = &surf;
    surf.vtbl = dds4_vtbl;
    surf.tex2_obj = &tex2;
    surf.mip = &mip;
    mip.vtbl = dds4_vtbl;
    mip.desc.base.dwSize = sizeof(mip.desc);
    mip.desc.base.dwWidth = 2u;
    mip.desc.base.dwHeight = 2u;

    /* 1. Attach to DD1, traverse QI(DD4) -> QI(D3D3) -> CreateDevice. */
    y2kbox_ddraw_ck_compat_attach(&g_sim_ck_dd1, 1u, sim_ck_is_vmware);
    if (FAILED(((PFN_DDCK_QI)dd1_vtbl[0])(&g_sim_ck_dd1, &DDCK_IID_IDirectDraw4, &out_dd4)) ||
        out_dd4 != &g_sim_ck_dd4) {
        return 121;
    }
    if (FAILED(((PFN_DDCK_QI)dd4_vtbl[0])(out_dd4, &DDCK_IID_IDirect3D3, &out_d3d3)) ||
        out_d3d3 != &d3d3) {
        return 122;
    }
    if (FAILED(((PFN_DDCK_CreateDevice)d3d3_vtbl[8])(out_d3d3, &DDCK_IID_IDirect3D3, &surf, &out_dev3, NULL)) ||
        out_dev3 != &dev3) {
        return 123;
    }

    /* 2. Create eligible R5G6B5 + DDSD_CKSRCBLT + DDSCAPS2_TEXTUREMANAGE texture. */
    memset(&req, 0, sizeof(req));
    req.base.dwSize = sizeof(req);
    req.base.dwFlags = 0x31007ul;
    req.base.dwWidth = 4u;
    req.base.dwHeight = 2u;
    req.base.dwMipMapCount = 2u;
    req.base.ddpfPixelFormat.dwSize = sizeof(DDCK_DDPIXELFORMAT);
    req.base.ddpfPixelFormat.dwFlags = DDCK_DDPF_RGB;
    req.base.ddpfPixelFormat.dwBitCount = 16u;
    req.base.ddpfPixelFormat.dwRBitMask = 0xF800ul;
    req.base.ddpfPixelFormat.dwGBitMask = 0x07E0ul;
    req.base.ddpfPixelFormat.dwBBitMask = 0x001Ful;
    req.base.ddckCKSrcBlt[0] = 0u;
    req.base.ddckCKSrcBlt[1] = 0u;
    req.base.dwCaps = 0x401008ul;
    req.dwCaps2 = DDCK_DDSCAPS2_TEXTUREMANAGE;

    if (FAILED(((PFN_DDCK_CreateSurface)dd4_vtbl[6])(out_dd4, &req, &out_surf, NULL)) ||
        out_surf != &surf) {
        return 124;
    }
    /* Real driver descriptor must be A1R5G5B5 without DDSD_CKSRCBLT. */
    if ((g_sim_ck_dd4.last_create_desc.base.dwFlags & DDCK_DDSD_CKSRCBLT) != 0u ||
        g_sim_ck_dd4.last_create_desc.base.ddpfPixelFormat.dwFlags != (DDCK_DDPF_RGB | DDCK_DDPF_ALPHAPIXELS) ||
        g_sim_ck_dd4.last_create_desc.base.ddpfPixelFormat.dwABitMask != 0x8000ul ||
        g_sim_ck_dd4.last_create_desc.base.ddpfPixelFormat.dwRBitMask != 0x7C00ul) {
        return 125;
    }

    /* 3. Caller-facing GetPixelFormat/GetSurfaceDesc/GetColorKey still report R5G6B5 + CK. */
    memset(&got_pf, 0, sizeof(got_pf));
    got_pf.dwSize = sizeof(got_pf);
    memset(&got_desc, 0, sizeof(got_desc));
    got_desc.base.dwSize = sizeof(got_desc);
    if (FAILED(((PFN_DDCK_Surf_GetPixelFormat)dds4_vtbl[21])(out_surf, &got_pf)) ||
        !ddck_is_r5g6b5_pf(&got_pf) ||
        FAILED(((PFN_DDCK_Surf_GetSurfaceDesc)dds4_vtbl[22])(out_surf, &got_desc)) ||
        (got_desc.base.dwFlags & DDCK_DDSD_CKSRCBLT) == 0u ||
        FAILED(((PFN_DDCK_Surf_GetColorKey)dds4_vtbl[16])(out_surf, DDCK_DDCKEY_SRCBLT, got_ck)) ||
        got_ck[0] != 0u || got_ck[1] != 0u) {
        return 126;
    }

    /* 4. Lock/Unlock converts R5G6B5 shadow -> A1R5G5B5 with ck=0 -> A=0. */
    memset(&got_desc, 0, sizeof(got_desc));
    got_desc.base.dwSize = sizeof(got_desc);
    if (FAILED(((PFN_DDCK_Surf_Lock)dds4_vtbl[25])(out_surf, NULL, &got_desc, DDCK_DDLOCK_WAIT, NULL)) ||
        got_desc.base.lpSurface == 0u) {
        return 127;
    }
    p = (uint16_t *)(uintptr_t)got_desc.base.lpSurface;
    p[0] = 0x0000u; /* color key -> 0x0000 */
    p[1] = 0xFFFFu; /* white -> 0xFFFF */
    p[2] = 0xF800u; /* red -> 0xFC00 */
    p[3] = 0x07E0u; /* green -> 0x83E0 */
    p[4] = 0x001Fu; /* blue -> 0x801F */
    p[5] = 0x0020u; /* non-zero dark -> 0x8000 */
    p[6] = 0x0000u;
    p[7] = 0xFFFFu;
    if (FAILED(((PFN_DDCK_Surf_Unlock)dds4_vtbl[32])(out_surf, NULL)) ||
        surf.pixels[0] != 0x0000u || surf.pixels[1] != 0xFFFFu ||
        surf.pixels[2] != 0xFC00u || surf.pixels[3] != 0x83E0u ||
        surf.pixels[4] != 0x801Fu || surf.pixels[5] != 0x8000u) {
        return 128;
    }

    /* 5. GetAttachedSurface tracks mip chain. */
    if (FAILED(((PFN_DDCK_Surf_GetAttached)dds4_vtbl[12])(out_surf, NULL, &out_mip)) ||
        out_mip != &mip) {
        return 129;
    }

    /* 6. QI(IID_IDirect3DTexture2) + SetTexture enables alpha test, absorbs app RS/TSS, restores on unbind. */
    if (FAILED(((PFN_DDCK_QI)dds4_vtbl[0])(out_surf, &DDCK_IID_IDirect3DTexture2, &out_tex)) ||
        out_tex != &tex2) {
        return 130;
    }
    ((PFN_DDCK_Dev3_SetTexture)dev3_vtbl[38])(&dev3, 0u, out_tex);
    if (dev3.rs[DDCK_D3DRS_ALPHATESTENABLE] != 1u ||
        dev3.rs[DDCK_D3DRS_ALPHAREF] != DDCK_ALPHAREF_CUTOUT ||
        dev3.rs[DDCK_D3DRS_ALPHAFUNC] != DDCK_D3DCMP_GREATER ||
        dev3.tss[0][DDCK_D3DTSS_ALPHAOP] != DDCK_D3DTOP_SELECTARG1 ||
        dev3.tss[0][DDCK_D3DTSS_ALPHAARG1] != DDCK_D3DTA_TEXTURE) {
        return 131;
    }
    /* App disables alpha test while CK texture is bound -> stays forced ON, saved for restore. */
    ((PFN_DDCK_Dev3_SetRS)dev3_vtbl[22])(&dev3, DDCK_D3DRS_ALPHATESTENABLE, 0u);
    if (dev3.rs[DDCK_D3DRS_ALPHATESTENABLE] != 1u) {
        return 132;
    }
    /* App disables COLORKEYENABLE while CK texture is bound -> restores app state immediately. */
    ((PFN_DDCK_Dev3_SetRS)dev3_vtbl[22])(&dev3, DDCK_D3DRS_COLORKEYENABLE, 0u);
    if (dev3.rs[DDCK_D3DRS_ALPHATESTENABLE] != 0u ||
        dev3.rs[DDCK_D3DRS_ALPHAREF] != 3u ||
        dev3.rs[DDCK_D3DRS_ALPHAFUNC] != 4u ||
        dev3.tss[0][DDCK_D3DTSS_ALPHAOP] != 4u ||
        dev3.tss[0][DDCK_D3DTSS_ALPHAARG1] != 1u) {
        return 135;
    }
    /* Re-enable COLORKEYENABLE while bound -> forces alpha test back ON. */
    ((PFN_DDCK_Dev3_SetRS)dev3_vtbl[22])(&dev3, DDCK_D3DRS_COLORKEYENABLE, 1u);
    if (dev3.rs[DDCK_D3DRS_ALPHATESTENABLE] != 1u ||
        dev3.rs[DDCK_D3DRS_ALPHAREF] != DDCK_ALPHAREF_CUTOUT ||
        dev3.rs[DDCK_D3DRS_ALPHAFUNC] != DDCK_D3DCMP_GREATER) {
        return 136;
    }
    /* SetColorKey changes key and re-uploads shadow buffer (0xFFFF becomes transparent). */
    {
        DWORD new_ck[2] = { 0xFFFFu, 0xFFFFu };
        if (FAILED(((PFN_DDCK_Surf_SetColorKey)dds4_vtbl[29])(out_surf, DDCK_DDCKEY_SRCBLT, new_ck)) ||
            surf.pixels[0] != 0x8000u || surf.pixels[1] != 0x0000u) {
            return 137;
        }
    }
    /* Unbind restores saved RS and TSS. */
    ((PFN_DDCK_Dev3_SetTexture)dev3_vtbl[38])(&dev3, 0u, NULL);
    if (dev3.rs[DDCK_D3DRS_ALPHATESTENABLE] != 0u ||
        dev3.rs[DDCK_D3DRS_ALPHAREF] != 3u ||
        dev3.rs[DDCK_D3DRS_ALPHAFUNC] != 4u ||
        dev3.tss[0][DDCK_D3DTSS_ALPHAOP] != 4u ||
        dev3.tss[0][DDCK_D3DTSS_ALPHAARG1] != 1u) {
        return 133;
    }

    /* 7. Release cleans up without leaks. */
    ((PFN_DDCK_Release)dds4_vtbl[2])(out_mip);
    ((PFN_DDCK_Release)dds4_vtbl[2])(out_surf);
    ((PFN_DDCK_Release)tex2_vtbl[2])(out_tex);
    y2kbox_ddraw_ck_compat_get_stats(&stats);
    if (stats.surfaces_converted != 1u || stats.mip_surfaces_tracked != 1u ||
        stats.tex_aliases_tracked != 1u || stats.shadow_uploads != 2u ||
        stats.ck_binds != 1u || stats.ck_unbinds != 1u ||
        stats.surfaces_released != 2u || g_ddck_active_count != 0) {
        return 134;
    }
    g_test_apply_vtable_patch = saved_apply;
    fake_d3d9_trace_on = saved_trace;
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
                patch_calls != before_patches + 9) {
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

        /* GetAttachedSurface registers backbuffer, patches 9 DDS1 slots, and BltFast logs bb=1. */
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
                patch_calls != before_patches + 9 ||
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

    {
        int rc = run_d3d8_vsconst_tests();
        if (rc != 0) {
            return rc;
        }
        rc = run_ddraw_p8_compat_tests();
        if (rc != 0) {
            return rc;
        }
        rc = run_ddraw_ck_compat_tests();
        if (rc != 0) {
            return rc;
        }
    }

    puts("D3D lock/unlock, scene, device state, CPU, stage attribution, frame percentiles, DirectDraw tracing, D3D8 VS-const sync, DD P8 compat, DD6 CK compat and bounded trace accounting OK");
    return 0;
}
