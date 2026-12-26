/*
 * Direct3D 8 vertex-shader constant synchronization shim for vmx_fb.dll.
 *
 * Design:
 * - Hooks IDirect3D8::CreateDevice (slot 15) on VMware SVGA HAL devices with
 *   hardware or mixed vertex processing and hardware vertex shader support.
 * - Tracks which vertex-shader constant registers have been directly pushed via
 *   SetVertexShaderConstant while a programmable vertex shader is bound in HWVP
 *   Execute mode.
 * - Intercepts D3D8 stateblock lifecycle (Begin/End/Apply/Capture/Delete/Create)
 *   so dynamic heap-vtable swaps performed by d3d8.dll do not drop hooks, and
 *   marks stateblock-modified VS constants dirty on ApplyStateBlock.
 * - Parses D3DVSD_TOKEN_CONSTMEM entries in CreateVertexShader declarations and
 *   marks them dirty on SetVertexShader (and replays inline float chunks on
 *   D3DCREATE_PUREDEVICE where GetVertexShaderConstant is disallowed).
 * - Marks constants written while FVF or D3DRS_SOFTWAREVERTEXPROCESSING is
 *   active dirty so they are flushed when switching back to HWVP + VS.
 * - On Draw* fast path (already synced in HWVP + programmable VS): returns
 *   after a single vtable-slot check and bitmask test with zero D3D calls.
 */

#include "y2kbox_d3d8_vsconst.h"
#include "y2kbox_d3d_perf.h"

#include <string.h>

#define D8VSC_D3DDEVTYPE_HAL          1u
#define D8VSC_D3DCREATE_PURE          0x00000010ul
#define D8VSC_D3DCREATE_SWVP          0x00000020ul
#define D8VSC_D3DCREATE_HWVP          0x00000040ul
#define D8VSC_D3DCREATE_MIXED         0x00000080ul
#define D8VSC_D3DRS_SWVP              153u
#define D8VSC_D3DSBT_ALL              1u
#define D8VSC_D3DSBT_PIXELSTATE       2u
#define D8VSC_D3DSBT_VERTEXSTATE      3u

#define D8VSC_MAX_DEVICES             8u
#define D8VSC_MAX_REGS                256u
#define D8VSC_MAX_SHADERS             128u
#define D8VSC_MAX_STATEBLOCKS         128u
#define D8VSC_MAX_DECL_DWORDS         1024u
#define D8VSC_MAX_PURE_CHUNKS         64u
#define D8VSC_MAX_PURE_CHUNK_REGS     16u

#define D8VSC_TRIG_INIT               0x01u
#define D8VSC_TRIG_SB                 0x02u
#define D8VSC_TRIG_DECL               0x04u
#define D8VSC_TRIG_FVF_SWVP           0x08u
#define D8VSC_TRIG_VTBL               0x10u

/* IDirect3DDevice8::GetDeviceCaps writes a 212-byte D3DCAPS8 struct. */
typedef struct {
    DWORD raw[53];
} D8VscCaps8Raw;

typedef char d8vsc_caps8_size_check[(sizeof(D8VscCaps8Raw) == 212) ? 1 : -1];

#define D8VSC_CAPS8_VS_VER_IDX        49u
#define D8VSC_CAPS8_MAX_VS_CONST_IDX  50u

typedef struct {
    uint64_t bits[4];
} D8VscMask;

typedef struct {
    DWORD handle;
    D8VscMask const_mask;
    int pure_chunk_idx; /* -1 if none or non-pure */
} D8VscShaderEntry;

typedef struct {
    DWORD token;
    D8VscMask const_mask;
} D8VscStateBlockEntry;

typedef struct {
    uint16_t used;
    uint16_t start;
    uint16_t count;
    int next_idx;
    float data[D8VSC_MAX_PURE_CHUNK_REGS * 4u];
} D8VscPureChunk;

typedef struct {
    void *device;
    int active;
    int pure_device;
    DWORD behavior;
    uint32_t max_vs_consts;

    int in_sync;
    int in_sb_record;
    int swvp_active;
    int swvp_unknown;
    int vs_unknown;
    DWORD current_vs;
    unsigned pending_triggers;

    D8VscMask unsynced_mask;
    D8VscMask explicit_dirty_mask;
    D8VscMask sb_rec_mask;

    /* Per-device original d3d8.dll method pointers (Execute mode + Record mode). */
    void *orig_reset;
    void *orig_set_rs;
    void *orig_begin_sb;
    void *orig_end_sb;
    void *orig_apply_sb;
    void *orig_capture_sb;
    void *orig_delete_sb;
    void *orig_create_sb;
    void *orig_draw_prim;
    void *orig_draw_idx_prim;
    void *orig_draw_prim_up;
    void *orig_draw_idx_prim_up;
    void *orig_create_vs;
    void *orig_set_vs;
    void *orig_delete_vs;
    void *orig_set_vsc;
    void *orig_rec_set_vsc;

    D8VscShaderEntry shaders[D8VSC_MAX_SHADERS];
    unsigned shader_count;
    int shader_overflow;

    D8VscStateBlockEntry stateblocks[D8VSC_MAX_STATEBLOCKS];
    unsigned sb_count;
    int sb_overflow;
} D8VscDev;

typedef HRESULT (WINAPI *D8VscCreateDeviceFn)(
    void *, UINT, UINT, HWND, DWORD, void *, void **);
typedef HRESULT (WINAPI *D8VscGetCapsFn)(void *, D8VscCaps8Raw *);
typedef HRESULT (WINAPI *D8VscResetFn)(void *, void *);
typedef HRESULT (WINAPI *D8VscSetRSFn)(void *, DWORD, DWORD);
typedef HRESULT (WINAPI *D8VscGetRSFn)(void *, DWORD, DWORD *);
typedef HRESULT (WINAPI *D8VscBeginSBFn)(void *);
typedef HRESULT (WINAPI *D8VscEndSBFn)(void *, DWORD *);
typedef HRESULT (WINAPI *D8VscApplySBFn)(void *, DWORD);
typedef HRESULT (WINAPI *D8VscCaptureSBFn)(void *, DWORD);
typedef HRESULT (WINAPI *D8VscDeleteSBFn)(void *, DWORD);
typedef HRESULT (WINAPI *D8VscCreateSBFn)(void *, DWORD, DWORD *);
typedef HRESULT (WINAPI *D8VscDrawPrimFn)(void *, UINT, UINT, UINT);
typedef HRESULT (WINAPI *D8VscDrawIdxPrimFn)(void *, UINT, UINT, UINT, UINT, UINT);
typedef HRESULT (WINAPI *D8VscDrawPrimUPFn)(void *, UINT, UINT, const void *, UINT);
typedef HRESULT (WINAPI *D8VscDrawIdxPrimUPFn)(
    void *, UINT, UINT, UINT, UINT, const void *, UINT, const void *, UINT);
typedef HRESULT (WINAPI *D8VscCreateVSFn)(
    void *, const DWORD *, const DWORD *, DWORD *, DWORD);
typedef HRESULT (WINAPI *D8VscSetVSFn)(void *, DWORD);
typedef HRESULT (WINAPI *D8VscGetVSFn)(void *, DWORD *);
typedef HRESULT (WINAPI *D8VscDeleteVSFn)(void *, DWORD);
typedef HRESULT (WINAPI *D8VscSetVSCFn)(void *, DWORD, const void *, DWORD);
typedef HRESULT (WINAPI *D8VscGetVSCFn)(void *, DWORD, void *, DWORD);

static volatile LONG g_d8vsc_lock = 0;
static void *g_d8vsc_orig_create_device = NULL;
static Y2KD3D8IsVMwareAdapterFn g_d8vsc_is_vmware_fn = NULL;
static D8VscDev g_d8vsc_devs[D8VSC_MAX_DEVICES];
static unsigned g_d8vsc_next_slot = 0u;
static D8VscPureChunk g_d8vsc_pure_chunks[D8VSC_MAX_PURE_CHUNKS];
static Y2KD3D8VsConstStats g_d8vsc_stats;

static void d8vsc_lock(void)
{
    while (InterlockedCompareExchange(&g_d8vsc_lock, 1, 0) != 0) {
        Sleep(0);
    }
}

static void d8vsc_unlock(void)
{
    InterlockedExchange(&g_d8vsc_lock, 0);
}

static void d8vsc_mask_clear_all(D8VscMask *m)
{
    m->bits[0] = 0u;
    m->bits[1] = 0u;
    m->bits[2] = 0u;
    m->bits[3] = 0u;
}

static int d8vsc_mask_is_empty(const D8VscMask *m)
{
    return (m->bits[0] | m->bits[1] | m->bits[2] | m->bits[3]) == 0u;
}

static int d8vsc_mask_test(const D8VscMask *m, uint32_t reg)
{
    if (reg >= D8VSC_MAX_REGS) {
        return 0;
    }
    return (m->bits[reg >> 6] & (UINT64_C(1) << (reg & 63u))) != 0u;
}

static void d8vsc_mask_set_bit(D8VscMask *m, uint32_t reg)
{
    if (reg < D8VSC_MAX_REGS) {
        m->bits[reg >> 6] |= (UINT64_C(1) << (reg & 63u));
    }
}

static void d8vsc_mask_set_range(D8VscMask *m, uint32_t start, uint32_t count,
                                 uint32_t limit)
{
    uint32_t i, end;

    if (limit > D8VSC_MAX_REGS) {
        limit = D8VSC_MAX_REGS;
    }
    if (count == 0u || start >= limit) {
        return;
    }
    end = (count > limit - start) ? limit : (start + count);
    for (i = start; i < end; i++) {
        m->bits[i >> 6] |= (UINT64_C(1) << (i & 63u));
    }
}

static void d8vsc_mask_clear_range(D8VscMask *m, uint32_t start, uint32_t count,
                                   uint32_t limit)
{
    uint32_t i, end;

    if (limit > D8VSC_MAX_REGS) {
        limit = D8VSC_MAX_REGS;
    }
    if (count == 0u || start >= limit) {
        return;
    }
    end = (count > limit - start) ? limit : (start + count);
    for (i = start; i < end; i++) {
        m->bits[i >> 6] &= ~(UINT64_C(1) << (i & 63u));
    }
}

static void d8vsc_mask_or(D8VscMask *dst, const D8VscMask *src)
{
    dst->bits[0] |= src->bits[0];
    dst->bits[1] |= src->bits[1];
    dst->bits[2] |= src->bits[2];
    dst->bits[3] |= src->bits[3];
}

static int d8vsc_float4_is_nonzero(const float *v)
{
    unsigned i;

    for (i = 0u; i < 4u; i++) {
        DWORD bits = 0u;
        memcpy(&bits, &v[i], sizeof(bits));
        if ((bits & 0x7FFFFFFFu) != 0u) {
            return 1;
        }
    }
    return 0;
}

static void d8vsc_compute_push_mask(const D8VscMask *unsynced,
                                    const D8VscMask *explicit_dirty,
                                    const float *buf, uint32_t limit,
                                    D8VscMask *out_push)
{
    uint32_t r;

    d8vsc_mask_clear_all(out_push);
    if (limit > D8VSC_MAX_REGS) {
        limit = D8VSC_MAX_REGS;
    }
    for (r = 0u; r < limit; r++) {
        if (d8vsc_mask_test(explicit_dirty, r)) {
            d8vsc_mask_set_bit(out_push, r);
        } else if (d8vsc_mask_test(unsynced, r) &&
                   d8vsc_float4_is_nonzero(&buf[r * 4u])) {
            d8vsc_mask_set_bit(out_push, r);
        }
    }
}

static void d8vsc_free_pure_chunks_locked(int head_idx)
{
    int idx = head_idx;
    unsigned guard = 0u;

    while (idx >= 0 && (unsigned)idx < D8VSC_MAX_PURE_CHUNKS &&
           guard < D8VSC_MAX_PURE_CHUNKS) {
        int next = g_d8vsc_pure_chunks[idx].next_idx;
        g_d8vsc_pure_chunks[idx].used = 0u;
        g_d8vsc_pure_chunks[idx].next_idx = -1;
        idx = next;
        guard++;
    }
}

static int d8vsc_alloc_pure_chunk_locked(uint32_t start, uint32_t count,
                                         const DWORD *data_dwords)
{
    unsigned i;

    if (count == 0u || count > D8VSC_MAX_PURE_CHUNK_REGS || !data_dwords) {
        return -1;
    }
    for (i = 0u; i < D8VSC_MAX_PURE_CHUNKS; i++) {
        if (!g_d8vsc_pure_chunks[i].used) {
            g_d8vsc_pure_chunks[i].used = 1u;
            g_d8vsc_pure_chunks[i].start = (uint16_t)start;
            g_d8vsc_pure_chunks[i].count = (uint16_t)count;
            g_d8vsc_pure_chunks[i].next_idx = -1;
            memcpy(g_d8vsc_pure_chunks[i].data, data_dwords,
                   (size_t)count * 4u * sizeof(float));
            return (int)i;
        }
    }
    return -1;
}

static void d8vsc_parse_decl_consts_locked(const DWORD *decl, uint32_t limit,
                                           int capture_pure_chunks,
                                           D8VscMask *out_mask,
                                           int *out_pure_head)
{
    unsigned pos = 0u;
    int head = -1;
    int tail = -1;

    d8vsc_mask_clear_all(out_mask);
    if (out_pure_head) {
        *out_pure_head = -1;
    }
    if (!decl) {
        return;
    }
    while (pos < D8VSC_MAX_DECL_DWORDS) {
        DWORD tok = decl[pos++];
        unsigned ttype;

        if (tok == 0xFFFFFFFFu) {
            break;
        }
        ttype = (unsigned)((tok >> 29) & 0x7u);
        if (ttype == 7u) {
            break;
        }
        if (ttype == 4u) {
            /* D3DVSD_TOKEN_CONSTMEM: count in bits 28..25, addr in bits 6..0 */
            unsigned cnt = (unsigned)((tok >> 25) & 0xFu);
            unsigned addr = (unsigned)(tok & 0x7Fu);
            unsigned payload_dw = cnt * 4u;

            if (payload_dw > D8VSC_MAX_DECL_DWORDS - pos) {
                break;
            }
            if (cnt > 0u) {
                d8vsc_mask_set_range(out_mask, addr, cnt, limit);
                if (capture_pure_chunks && addr < limit) {
                    unsigned clamped = (cnt > limit - addr) ? (limit - addr) : cnt;
                    int idx = d8vsc_alloc_pure_chunk_locked(addr, clamped,
                                                            &decl[pos]);
                    if (idx >= 0) {
                        if (head < 0) {
                            head = idx;
                        } else {
                            g_d8vsc_pure_chunks[tail].next_idx = idx;
                        }
                        tail = idx;
                    }
                }
            }
            pos += payload_dw;
        } else if (ttype == 5u) {
            /* D3DVSD_TOKEN_EXT: extra DWORD count in bits 28..24 */
            unsigned ext_cnt = (unsigned)((tok >> 24) & 0x1Fu);
            if (ext_cnt > D8VSC_MAX_DECL_DWORDS - pos) {
                break;
            }
            pos += ext_cnt;
        }
    }
    if (out_pure_head) {
        *out_pure_head = head;
    }
}

static D8VscDev *d8vsc_find_dev_locked(void *device)
{
    unsigned i;

    if (!device) {
        return NULL;
    }
    if (g_d8vsc_devs[0].device == device) {
        return &g_d8vsc_devs[0];
    }
    for (i = 1u; i < D8VSC_MAX_DEVICES; i++) {
        if (g_d8vsc_devs[i].device == device) {
            return &g_d8vsc_devs[i];
        }
    }
    return NULL;
}

static D8VscDev *d8vsc_alloc_dev_locked(void *device)
{
    D8VscDev *d = d8vsc_find_dev_locked(device);
    unsigned i;

    if (!d) {
        for (i = 0u; i < D8VSC_MAX_DEVICES; i++) {
            if (!g_d8vsc_devs[i].active) {
                d = &g_d8vsc_devs[i];
                break;
            }
        }
    }
    if (!d) {
        d = &g_d8vsc_devs[g_d8vsc_next_slot % D8VSC_MAX_DEVICES];
        g_d8vsc_next_slot++;
    }
    for (i = 0u; i < d->shader_count && i < D8VSC_MAX_SHADERS; i++) {
        if (d->shaders[i].pure_chunk_idx >= 0) {
            d8vsc_free_pure_chunks_locked(d->shaders[i].pure_chunk_idx);
        }
    }
    memset(d, 0, sizeof(*d));
    for (i = 0u; i < D8VSC_MAX_SHADERS; i++) {
        d->shaders[i].pure_chunk_idx = -1;
    }
    d->device = device;
    return d;
}

static void d8vsc_store_shader_locked(D8VscDev *d, DWORD handle,
                                      const D8VscMask *mask, int pure_head)
{
    unsigned i;

    for (i = 0u; i < d->shader_count; i++) {
        if (d->shaders[i].handle == handle) {
            if (d->shaders[i].pure_chunk_idx >= 0) {
                d8vsc_free_pure_chunks_locked(d->shaders[i].pure_chunk_idx);
            }
            d->shaders[i].const_mask = *mask;
            d->shaders[i].pure_chunk_idx = pure_head;
            return;
        }
    }
    if (d->shader_count < D8VSC_MAX_SHADERS) {
        D8VscShaderEntry *e = &d->shaders[d->shader_count++];
        e->handle = handle;
        e->const_mask = *mask;
        e->pure_chunk_idx = pure_head;
    } else {
        d->shader_overflow = 1;
        if (pure_head >= 0) {
            d8vsc_free_pure_chunks_locked(pure_head);
        }
    }
}

static void d8vsc_remove_shader_locked(D8VscDev *d, DWORD handle)
{
    unsigned i;

    for (i = 0u; i < d->shader_count; i++) {
        if (d->shaders[i].handle == handle) {
            if (d->shaders[i].pure_chunk_idx >= 0) {
                d8vsc_free_pure_chunks_locked(d->shaders[i].pure_chunk_idx);
            }
            d->shader_count--;
            if (i < d->shader_count) {
                d->shaders[i] = d->shaders[d->shader_count];
            }
            d->shaders[d->shader_count].handle = 0u;
            d->shaders[d->shader_count].pure_chunk_idx = -1;
            return;
        }
    }
}

static const D8VscShaderEntry *d8vsc_find_shader_locked(const D8VscDev *d,
                                                        DWORD handle)
{
    unsigned i;

    for (i = 0u; i < d->shader_count; i++) {
        if (d->shaders[i].handle == handle) {
            return &d->shaders[i];
        }
    }
    return NULL;
}

static void d8vsc_store_sb_locked(D8VscDev *d, DWORD token,
                                  const D8VscMask *mask)
{
    unsigned i;

    for (i = 0u; i < d->sb_count; i++) {
        if (d->stateblocks[i].token == token) {
            d->stateblocks[i].const_mask = *mask;
            return;
        }
    }
    if (d->sb_count < D8VSC_MAX_STATEBLOCKS) {
        D8VscStateBlockEntry *e = &d->stateblocks[d->sb_count++];
        e->token = token;
        e->const_mask = *mask;
    } else {
        d->sb_overflow = 1;
    }
}

static void d8vsc_remove_sb_locked(D8VscDev *d, DWORD token)
{
    unsigned i;

    for (i = 0u; i < d->sb_count; i++) {
        if (d->stateblocks[i].token == token) {
            d->sb_count--;
            if (i < d->sb_count) {
                d->stateblocks[i] = d->stateblocks[d->sb_count];
            }
            d->stateblocks[d->sb_count].token = 0u;
            return;
        }
    }
}

static const D8VscStateBlockEntry *d8vsc_find_sb_locked(const D8VscDev *d,
                                                        DWORD token)
{
    unsigned i;

    for (i = 0u; i < d->sb_count; i++) {
        if (d->stateblocks[i].token == token) {
            return &d->stateblocks[i];
        }
    }
    return NULL;
}

/* Forward declarations of device hooks. */
static HRESULT WINAPI hook_d8vsc_Reset(void *self, void *pp);
static HRESULT WINAPI hook_d8vsc_SetRenderState(void *self, DWORD state,
                                                DWORD value);
static HRESULT WINAPI hook_d8vsc_BeginStateBlock(void *self);
static HRESULT WINAPI hook_d8vsc_EndStateBlock(void *self, DWORD *token);
static HRESULT WINAPI hook_d8vsc_ApplyStateBlock(void *self, DWORD token);
static HRESULT WINAPI hook_d8vsc_CaptureStateBlock(void *self, DWORD token);
static HRESULT WINAPI hook_d8vsc_DeleteStateBlock(void *self, DWORD token);
static HRESULT WINAPI hook_d8vsc_CreateStateBlock(void *self, DWORD type,
                                                  DWORD *token);
static HRESULT WINAPI hook_d8vsc_DrawPrimitive(void *self, UINT pt, UINT sv,
                                               UINT pc);
static HRESULT WINAPI hook_d8vsc_DrawIndexedPrimitive(void *self, UINT pt,
                                                      UINT min_idx, UINT num_v,
                                                      UINT start_idx, UINT pc);
static HRESULT WINAPI hook_d8vsc_DrawPrimitiveUP(void *self, UINT pt, UINT pc,
                                                 const void *vdata,
                                                 UINT stride);
static HRESULT WINAPI hook_d8vsc_DrawIndexedPrimitiveUP(
    void *self, UINT pt, UINT min_v, UINT num_v, UINT pc, const void *idata,
    UINT ifmt, const void *vdata, UINT stride);
static HRESULT WINAPI hook_d8vsc_CreateVertexShader(
    void *self, const DWORD *decl, const DWORD *func, DWORD *handle,
    DWORD usage);
static HRESULT WINAPI hook_d8vsc_SetVertexShader(void *self, DWORD handle);
static HRESULT WINAPI hook_d8vsc_DeleteVertexShader(void *self, DWORD handle);
static HRESULT WINAPI hook_d8vsc_SetVertexShaderConstant(
    void *self, DWORD reg, const void *data, DWORD count);
static HRESULT WINAPI hook_d8vsc_RecSetVertexShaderConstant(
    void *self, DWORD reg, const void *data, DWORD count);

static int d8vsc_is_own_hook(const void *fn)
{
    return fn == (const void *)hook_d8vsc_Reset ||
           fn == (const void *)hook_d8vsc_SetRenderState ||
           fn == (const void *)hook_d8vsc_BeginStateBlock ||
           fn == (const void *)hook_d8vsc_EndStateBlock ||
           fn == (const void *)hook_d8vsc_ApplyStateBlock ||
           fn == (const void *)hook_d8vsc_CaptureStateBlock ||
           fn == (const void *)hook_d8vsc_DeleteStateBlock ||
           fn == (const void *)hook_d8vsc_CreateStateBlock ||
           fn == (const void *)hook_d8vsc_DrawPrimitive ||
           fn == (const void *)hook_d8vsc_DrawIndexedPrimitive ||
           fn == (const void *)hook_d8vsc_DrawPrimitiveUP ||
           fn == (const void *)hook_d8vsc_DrawIndexedPrimitiveUP ||
           fn == (const void *)hook_d8vsc_CreateVertexShader ||
           fn == (const void *)hook_d8vsc_SetVertexShader ||
           fn == (const void *)hook_d8vsc_DeleteVertexShader ||
           fn == (const void *)hook_d8vsc_SetVertexShaderConstant ||
           fn == (const void *)hook_d8vsc_RecSetVertexShaderConstant;
}

/*
 * Patch a dynamic heap-vtable slot on an IDirect3DDevice8. Unlike
 * y2kbox_patch_vtable_slot, allows updating *orig_storage when d3d8.dll swaps
 * its own heap vtable entries (e.g. BeginStateBlock / EndStateBlock / SWVP),
 * while strictly refusing to store our own or d3d_perf's hooks as orig.
 */
static void d8vsc_patch_slot(void *dev, size_t slot, void *hook_fn,
                             void **orig_storage)
{
    void **vtbl;
    void *cur;
    DWORD old_prot = 0;

    if (!dev || !hook_fn || !orig_storage) {
        return;
    }
    vtbl = *(void ***)dev;
    if (!vtbl) {
        return;
    }
    cur = vtbl[slot];
    if (!cur || cur == hook_fn || d8vsc_is_own_hook(cur) ||
        y2kbox_d3d_perf_is_d3d8_slot_hook(slot, cur)) {
        return;
    }
    *orig_storage = cur;
    if (VirtualProtect(&vtbl[slot], sizeof(void *),
                       PAGE_EXECUTE_READWRITE, &old_prot)) {
        InterlockedExchangePointer(&vtbl[slot], hook_fn);
        VirtualProtect(&vtbl[slot], sizeof(void *), old_prot, &old_prot);
    }
}

static void d8vsc_patch_exec_slots_locked(D8VscDev *d, void *dev)
{
    d8vsc_patch_slot(dev, 14, (void *)hook_d8vsc_Reset, &d->orig_reset);
    d8vsc_patch_slot(dev, 50, (void *)hook_d8vsc_SetRenderState, &d->orig_set_rs);
    d8vsc_patch_slot(dev, 52, (void *)hook_d8vsc_BeginStateBlock, &d->orig_begin_sb);
    d8vsc_patch_slot(dev, 54, (void *)hook_d8vsc_ApplyStateBlock, &d->orig_apply_sb);
    d8vsc_patch_slot(dev, 55, (void *)hook_d8vsc_CaptureStateBlock, &d->orig_capture_sb);
    d8vsc_patch_slot(dev, 56, (void *)hook_d8vsc_DeleteStateBlock, &d->orig_delete_sb);
    d8vsc_patch_slot(dev, 57, (void *)hook_d8vsc_CreateStateBlock, &d->orig_create_sb);
    d8vsc_patch_slot(dev, 70, (void *)hook_d8vsc_DrawPrimitive, &d->orig_draw_prim);
    d8vsc_patch_slot(dev, 71, (void *)hook_d8vsc_DrawIndexedPrimitive, &d->orig_draw_idx_prim);
    d8vsc_patch_slot(dev, 72, (void *)hook_d8vsc_DrawPrimitiveUP, &d->orig_draw_prim_up);
    d8vsc_patch_slot(dev, 73, (void *)hook_d8vsc_DrawIndexedPrimitiveUP, &d->orig_draw_idx_prim_up);
    d8vsc_patch_slot(dev, 75, (void *)hook_d8vsc_CreateVertexShader, &d->orig_create_vs);
    d8vsc_patch_slot(dev, 76, (void *)hook_d8vsc_SetVertexShader, &d->orig_set_vs);
    d8vsc_patch_slot(dev, 78, (void *)hook_d8vsc_DeleteVertexShader, &d->orig_delete_vs);
    if (dev) {
        void **vtbl = *(void ***)dev;
        if (vtbl && vtbl[79] == (void *)hook_d8vsc_RecSetVertexShaderConstant) {
            DWORD old_prot = 0;
            if (VirtualProtect(&vtbl[79], sizeof(void *),
                               PAGE_EXECUTE_READWRITE, &old_prot)) {
                InterlockedExchangePointer(&vtbl[79],
                                           (void *)hook_d8vsc_SetVertexShaderConstant);
                VirtualProtect(&vtbl[79], sizeof(void *), old_prot, &old_prot);
            }
        }
    }
    d8vsc_patch_slot(dev, 79, (void *)hook_d8vsc_SetVertexShaderConstant, &d->orig_set_vsc);
}

static void d8vsc_patch_record_slots_locked(D8VscDev *d, void *dev)
{
    /*
     * Inside BeginStateBlock, d3d8.dll swaps slot 53 to EndStateBlock and
     * slot 79 to RecSetVertexShaderConstant. Keep record originals separate
     * from Execute-mode originals.
     */
    d8vsc_patch_slot(dev, 53, (void *)hook_d8vsc_EndStateBlock, &d->orig_end_sb);
    d8vsc_patch_slot(dev, 79, (void *)hook_d8vsc_RecSetVertexShaderConstant,
                     &d->orig_rec_set_vsc);
}

static void d8vsc_replay_pure_chunks(void *self, DWORD cur_vs,
                                     D8VscSetVSCFn orig_set_vsc,
                                     unsigned trigger_bits)
{
    D8VscPureChunk local_chunks[8];
    unsigned n = 0u, i;
    unsigned pushed_regs = 0u;

    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        const D8VscShaderEntry *sh = d ? d8vsc_find_shader_locked(d, cur_vs) : NULL;
        int idx = sh ? sh->pure_chunk_idx : -1;
        unsigned guard = 0u;

        while (idx >= 0 && (unsigned)idx < D8VSC_MAX_PURE_CHUNKS &&
               n < (sizeof(local_chunks) / sizeof(local_chunks[0])) &&
               guard < D8VSC_MAX_PURE_CHUNKS) {
            local_chunks[n++] = g_d8vsc_pure_chunks[idx];
            idx = g_d8vsc_pure_chunks[idx].next_idx;
            guard++;
        }
    }
    d8vsc_unlock();

    for (i = 0u; i < n; i++) {
        (void)orig_set_vsc(self, local_chunks[i].start, local_chunks[i].data,
                           local_chunks[i].count);
        pushed_regs += local_chunks[i].count;
    }
    if (pushed_regs > 0u) {
        d8vsc_lock();
        g_d8vsc_stats.sync_calls++;
        g_d8vsc_stats.sync_regs += pushed_regs;
        if (trigger_bits & D8VSC_TRIG_DECL) {
            g_d8vsc_stats.sync_decl++;
        }
        d8vsc_unlock();
    }
}

static void d8vsc_sync_before_draw(void *self)
{
    void **vtbl;
    void *cur79;
    D8VscDev *d;
    D8VscMask unsynced;
    D8VscMask explicit_dirty;
    uint32_t limit = 0u;
    int pure_dev = 0;
    int need_vtbl_repair = 0;
    int need_swvp_query = 0;
    int need_vs_query = 0;
    DWORD cur_vs = 0u;
    int swvp = 0;
    unsigned trigger_bits = 0u;
    D8VscSetVSCFn orig_set_vsc = NULL;
    DWORD saved_error;

    if (!self) {
        return;
    }
    vtbl = *(void ***)self;
    if (!vtbl) {
        return;
    }

    d8vsc_lock();
    d = d8vsc_find_dev_locked(self);
    if (!d || !d->active || d->in_sync || d->in_sb_record) {
        d8vsc_unlock();
        return;
    }

    cur79 = vtbl[79];
    if (cur79 != (void *)hook_d8vsc_SetVertexShaderConstant &&
        !y2kbox_d3d_perf_is_d3d8_slot_hook(79, cur79)) {
        need_vtbl_repair = 1;
    }

    if (!need_vtbl_repair && !d->swvp_unknown && !d->vs_unknown) {
        if (d->swvp_active || (d->current_vs & 1u) == 0u) {
            d8vsc_unlock();
            return;
        }
        if (d8vsc_mask_is_empty(&d->unsynced_mask) &&
            d8vsc_mask_is_empty(&d->explicit_dirty_mask)) {
            d8vsc_unlock();
            return;
        }
    }

    d->in_sync = 1;
    if (need_vtbl_repair) {
        d8vsc_patch_exec_slots_locked(d, self);
        d->swvp_unknown = (d->behavior & D8VSC_D3DCREATE_MIXED) ? 1 : 0;
        d->vs_unknown = 1;
        d8vsc_mask_set_range(&d->unsynced_mask, 0u, d->max_vs_consts,
                             d->max_vs_consts);
        d->pending_triggers |= D8VSC_TRIG_VTBL;
        g_d8vsc_stats.vtbl_repairs++;
    }
    need_swvp_query = d->swvp_unknown && !d->pure_device;
    need_vs_query = d->vs_unknown && !d->pure_device;
    cur_vs = d->current_vs;
    swvp = d->swvp_active;
    limit = d->max_vs_consts;
    pure_dev = d->pure_device;
    d8vsc_unlock();

    saved_error = GetLastError();
    if (need_vtbl_repair) {
        y2kbox_d3d_perf_repatch_d3d8_device(self);
    }

    if (need_swvp_query) {
        D8VscGetRSFn get_rs = (D8VscGetRSFn)vtbl[51];
        DWORD val = 0u;
        if (get_rs && SUCCEEDED(get_rs(self, D8VSC_D3DRS_SWVP, &val))) {
            swvp = (val != 0u) ? 1 : 0;
        }
    }
    if (need_vs_query) {
        D8VscGetVSFn get_vs = (D8VscGetVSFn)vtbl[77];
        DWORD h = 0u;
        if (get_vs && SUCCEEDED(get_vs(self, &h))) {
            cur_vs = h;
        }
    }

    d8vsc_lock();
    d = d8vsc_find_dev_locked(self);
    if (!d) {
        d8vsc_unlock();
        SetLastError(saved_error);
        return;
    }
    if (need_swvp_query) {
        if (d->swvp_active && !swvp) {
            d8vsc_mask_set_range(&d->explicit_dirty_mask, 0u, d->max_vs_consts,
                                 d->max_vs_consts);
            d->pending_triggers |= D8VSC_TRIG_FVF_SWVP;
        }
        d->swvp_active = swvp;
        d->swvp_unknown = 0;
    }
    if (need_vs_query) {
        d->current_vs = cur_vs;
        d->vs_unknown = 0;
        if ((cur_vs & 1u) != 0u) {
            const D8VscShaderEntry *sh = d8vsc_find_shader_locked(d, cur_vs);
            if (sh && !d8vsc_mask_is_empty(&sh->const_mask)) {
                d8vsc_mask_or(&d->explicit_dirty_mask, &sh->const_mask);
                d->pending_triggers |= D8VSC_TRIG_DECL;
            }
        }
    }

    if (d->swvp_active || (d->current_vs & 1u) == 0u ||
        (d8vsc_mask_is_empty(&d->unsynced_mask) &&
         d8vsc_mask_is_empty(&d->explicit_dirty_mask))) {
        d->in_sync = 0;
        d8vsc_unlock();
        SetLastError(saved_error);
        return;
    }

    unsynced = d->unsynced_mask;
    explicit_dirty = d->explicit_dirty_mask;
    trigger_bits = d->pending_triggers;
    orig_set_vsc = (D8VscSetVSCFn)d->orig_set_vsc;
    cur_vs = d->current_vs;
    d8vsc_unlock();

    if (orig_set_vsc && limit > 0u) {
        if (!pure_dev) {
            D8VscGetVSCFn get_vsc = (D8VscGetVSCFn)vtbl[80];
            float buf[D8VSC_MAX_REGS * 4u];
            if (get_vsc && SUCCEEDED(get_vsc(self, 0u, buf, limit))) {
                D8VscMask push_mask;
                unsigned pushed_regs = 0u;
                uint32_t r = 0u;

                d8vsc_compute_push_mask(&unsynced, &explicit_dirty, buf, limit,
                                        &push_mask);
                while (r < limit) {
                    uint32_t run_start, run_count;
                    if (!d8vsc_mask_test(&push_mask, r)) {
                        r++;
                        continue;
                    }
                    run_start = r;
                    while (r < limit && d8vsc_mask_test(&push_mask, r)) {
                        r++;
                    }
                    run_count = r - run_start;
                    (void)orig_set_vsc(self, run_start, &buf[run_start * 4u],
                                       run_count);
                    pushed_regs += run_count;
                }
                if (pushed_regs > 0u) {
                    d8vsc_lock();
                    g_d8vsc_stats.sync_calls++;
                    g_d8vsc_stats.sync_regs += pushed_regs;
                    if (trigger_bits & D8VSC_TRIG_INIT) {
                        g_d8vsc_stats.sync_init++;
                    }
                    if (trigger_bits & D8VSC_TRIG_SB) {
                        g_d8vsc_stats.sync_sb++;
                    }
                    if (trigger_bits & D8VSC_TRIG_DECL) {
                        g_d8vsc_stats.sync_decl++;
                    }
                    if (trigger_bits & D8VSC_TRIG_FVF_SWVP) {
                        g_d8vsc_stats.sync_fvf_swvp++;
                    }
                    if (trigger_bits & D8VSC_TRIG_VTBL) {
                        g_d8vsc_stats.sync_vtbl++;
                    }
                    d8vsc_unlock();
                }
            }
        } else if (trigger_bits & D8VSC_TRIG_DECL) {
            d8vsc_replay_pure_chunks(self, cur_vs, orig_set_vsc, trigger_bits);
        }
    }

    d8vsc_lock();
    d = d8vsc_find_dev_locked(self);
    if (d) {
        d8vsc_mask_clear_all(&d->unsynced_mask);
        d8vsc_mask_clear_all(&d->explicit_dirty_mask);
        d->pending_triggers = 0u;
        d->in_sync = 0;
    }
    d8vsc_unlock();
    SetLastError(saved_error);
}

static HRESULT WINAPI hook_d8vsc_Reset(void *self, void *pp)
{
    D8VscResetFn orig = NULL;
    HRESULT hr;
    int need_perf_repatch = 0;

    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscResetFn)d->orig_reset;
        }
    }
    d8vsc_unlock();

    hr = orig ? orig(self, pp) : E_FAIL;
    if (SUCCEEDED(hr)) {
        d8vsc_lock();
        {
            D8VscDev *d = d8vsc_find_dev_locked(self);
            if (d && d->active) {
                d->in_sb_record = 0;
                d->current_vs = 0u;
                d->vs_unknown = 0;
                d->swvp_active = (d->behavior & D8VSC_D3DCREATE_SWVP) ? 1 : 0;
                d->swvp_unknown = (d->behavior & D8VSC_D3DCREATE_MIXED) ? 1 : 0;
                d->sb_count = 0u;
                d->sb_overflow = 0;
                d8vsc_mask_clear_all(&d->explicit_dirty_mask);
                d8vsc_mask_clear_all(&d->sb_rec_mask);
                if (!d->pure_device) {
                    d8vsc_mask_set_range(&d->unsynced_mask, 0u, d->max_vs_consts,
                                         d->max_vs_consts);
                    d->pending_triggers = D8VSC_TRIG_INIT;
                } else {
                    d8vsc_mask_clear_all(&d->unsynced_mask);
                    d->pending_triggers = 0u;
                }
                d8vsc_patch_exec_slots_locked(d, self);
                need_perf_repatch = 1;
            }
        }
        d8vsc_unlock();
        if (need_perf_repatch) {
            y2kbox_d3d_perf_repatch_d3d8_device(self);
        }
    }
    return hr;
}

static HRESULT WINAPI hook_d8vsc_SetRenderState(void *self, DWORD state,
                                                DWORD value)
{
    D8VscSetRSFn orig = NULL;
    HRESULT hr;
    int need_perf_repatch = 0;

    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscSetRSFn)d->orig_set_rs;
        }
    }
    d8vsc_unlock();

    hr = orig ? orig(self, state, value) : E_FAIL;
    if (SUCCEEDED(hr) && state == D8VSC_D3DRS_SWVP) {
        d8vsc_lock();
        {
            D8VscDev *d = d8vsc_find_dev_locked(self);
            if (d && d->active && !d->in_sb_record) {
                int next_swvp = (value != 0u) ? 1 : 0;
                if (d->swvp_active && !next_swvp && !d->pure_device) {
                    d8vsc_mask_set_range(&d->explicit_dirty_mask, 0u,
                                         d->max_vs_consts, d->max_vs_consts);
                    d->pending_triggers |= D8VSC_TRIG_FVF_SWVP;
                }
                d->swvp_active = next_swvp;
                d->swvp_unknown = 0;
                /* MIXED devices may swap heap vtable entries on SWVP toggle. */
                d8vsc_patch_exec_slots_locked(d, self);
                need_perf_repatch = 1;
            }
        }
        d8vsc_unlock();
        if (need_perf_repatch) {
            y2kbox_d3d_perf_repatch_d3d8_device(self);
        }
    }
    return hr;
}

static HRESULT WINAPI hook_d8vsc_BeginStateBlock(void *self)
{
    D8VscBeginSBFn orig = NULL;
    HRESULT hr;

    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscBeginSBFn)d->orig_begin_sb;
        }
    }
    d8vsc_unlock();

    hr = orig ? orig(self) : E_FAIL;
    if (SUCCEEDED(hr)) {
        d8vsc_lock();
        {
            D8VscDev *d = d8vsc_find_dev_locked(self);
            if (d && d->active) {
                d->in_sb_record = 1;
                d8vsc_mask_clear_all(&d->sb_rec_mask);
                g_d8vsc_stats.sb_begin++;
                d8vsc_patch_record_slots_locked(d, self);
            }
        }
        d8vsc_unlock();
    }
    return hr;
}

static HRESULT WINAPI hook_d8vsc_EndStateBlock(void *self, DWORD *token)
{
    D8VscEndSBFn orig = NULL;
    HRESULT hr;
    int need_perf_repatch = 0;

    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscEndSBFn)d->orig_end_sb;
        }
    }
    d8vsc_unlock();

    hr = orig ? orig(self, token) : E_FAIL;
    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d && d->active) {
            if (SUCCEEDED(hr)) {
                d->in_sb_record = 0;
                g_d8vsc_stats.sb_end++;
                if (token) {
                    d8vsc_store_sb_locked(d, *token, &d->sb_rec_mask);
                }
                d8vsc_patch_exec_slots_locked(d, self);
                need_perf_repatch = 1;
            }
        }
    }
    d8vsc_unlock();
    if (need_perf_repatch) {
        y2kbox_d3d_perf_repatch_d3d8_device(self);
    }
    return hr;
}

static HRESULT WINAPI hook_d8vsc_ApplyStateBlock(void *self, DWORD token)
{
    D8VscApplySBFn orig = NULL;
    HRESULT hr;

    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscApplySBFn)d->orig_apply_sb;
        }
    }
    d8vsc_unlock();

    hr = orig ? orig(self, token) : E_FAIL;
    if (SUCCEEDED(hr)) {
        d8vsc_lock();
        {
            D8VscDev *d = d8vsc_find_dev_locked(self);
            if (d && d->active) {
                const D8VscStateBlockEntry *e = d8vsc_find_sb_locked(d, token);
                g_d8vsc_stats.sb_apply++;
                if (e) {
                    if (!d8vsc_mask_is_empty(&e->const_mask)) {
                        d8vsc_mask_or(&d->explicit_dirty_mask, &e->const_mask);
                        d->pending_triggers |= D8VSC_TRIG_SB;
                    }
                } else if (!d->pure_device) {
                    /* Unknown token (e.g. table overflow): conservatively sync. */
                    d8vsc_mask_set_range(&d->explicit_dirty_mask, 0u,
                                         d->max_vs_consts, d->max_vs_consts);
                    d->pending_triggers |= D8VSC_TRIG_SB;
                }
                d->vs_unknown = 1;
                if (d->behavior & D8VSC_D3DCREATE_MIXED) {
                    d->swvp_unknown = 1;
                }
            }
        }
        d8vsc_unlock();
    }
    return hr;
}

static HRESULT WINAPI hook_d8vsc_CaptureStateBlock(void *self, DWORD token)
{
    D8VscCaptureSBFn orig = NULL;

    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscCaptureSBFn)d->orig_capture_sb;
        }
    }
    d8vsc_unlock();

    return orig ? orig(self, token) : E_FAIL;
}

static HRESULT WINAPI hook_d8vsc_DeleteStateBlock(void *self, DWORD token)
{
    D8VscDeleteSBFn orig = NULL;
    HRESULT hr;

    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscDeleteSBFn)d->orig_delete_sb;
        }
    }
    d8vsc_unlock();

    hr = orig ? orig(self, token) : E_FAIL;
    if (SUCCEEDED(hr)) {
        d8vsc_lock();
        {
            D8VscDev *d = d8vsc_find_dev_locked(self);
            if (d && d->active) {
                d8vsc_remove_sb_locked(d, token);
            }
        }
        d8vsc_unlock();
    }
    return hr;
}

static HRESULT WINAPI hook_d8vsc_CreateStateBlock(void *self, DWORD type,
                                                  DWORD *token)
{
    D8VscCreateSBFn orig = NULL;
    HRESULT hr;

    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscCreateSBFn)d->orig_create_sb;
        }
    }
    d8vsc_unlock();

    hr = orig ? orig(self, type, token) : E_FAIL;
    if (SUCCEEDED(hr) && token) {
        d8vsc_lock();
        {
            D8VscDev *d = d8vsc_find_dev_locked(self);
            if (d && d->active) {
                D8VscMask mask;
                g_d8vsc_stats.sb_create++;
                d8vsc_mask_clear_all(&mask);
                if (type == D8VSC_D3DSBT_ALL || type == D8VSC_D3DSBT_VERTEXSTATE) {
                    d8vsc_mask_set_range(&mask, 0u, d->max_vs_consts,
                                         d->max_vs_consts);
                }
                d8vsc_store_sb_locked(d, *token, &mask);
            }
        }
        d8vsc_unlock();
    }
    return hr;
}

static HRESULT WINAPI hook_d8vsc_CreateVertexShader(
    void *self, const DWORD *decl, const DWORD *func, DWORD *handle,
    DWORD usage)
{
    D8VscCreateVSFn orig = NULL;
    HRESULT hr;

    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscCreateVSFn)d->orig_create_vs;
        }
    }
    d8vsc_unlock();

    hr = orig ? orig(self, decl, func, handle, usage) : E_FAIL;
    if (SUCCEEDED(hr) && handle && *handle && decl) {
        d8vsc_lock();
        {
            D8VscDev *d = d8vsc_find_dev_locked(self);
            if (d && d->active) {
                D8VscMask mask;
                int pure_head = -1;
                d8vsc_parse_decl_consts_locked(decl, d->max_vs_consts,
                                               d->pure_device, &mask,
                                               &pure_head);
                if (!d8vsc_mask_is_empty(&mask)) {
                    g_d8vsc_stats.decl_const_shaders++;
                    d8vsc_store_shader_locked(d, *handle, &mask, pure_head);
                }
            }
        }
        d8vsc_unlock();
    }
    return hr;
}

static HRESULT WINAPI hook_d8vsc_SetVertexShader(void *self, DWORD handle)
{
    D8VscSetVSFn orig = NULL;
    HRESULT hr;

    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscSetVSFn)d->orig_set_vs;
        }
    }
    d8vsc_unlock();

    hr = orig ? orig(self, handle) : E_FAIL;
    if (SUCCEEDED(hr)) {
        d8vsc_lock();
        {
            D8VscDev *d = d8vsc_find_dev_locked(self);
            if (d && d->active && !d->in_sb_record) {
                d->current_vs = handle;
                d->vs_unknown = 0;
                if ((handle & 1u) != 0u) {
                    const D8VscShaderEntry *sh =
                        d8vsc_find_shader_locked(d, handle);
                    if (sh && !d8vsc_mask_is_empty(&sh->const_mask)) {
                        d8vsc_mask_or(&d->explicit_dirty_mask, &sh->const_mask);
                        d->pending_triggers |= D8VSC_TRIG_DECL;
                    } else if (d->shader_overflow && !d->pure_device) {
                        d8vsc_mask_set_range(&d->unsynced_mask, 0u,
                                             d->max_vs_consts,
                                             d->max_vs_consts);
                        d->pending_triggers |= D8VSC_TRIG_DECL;
                    }
                }
            }
        }
        d8vsc_unlock();
    }
    return hr;
}

static HRESULT WINAPI hook_d8vsc_DeleteVertexShader(void *self, DWORD handle)
{
    D8VscDeleteVSFn orig = NULL;
    HRESULT hr;

    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscDeleteVSFn)d->orig_delete_vs;
        }
    }
    d8vsc_unlock();

    hr = orig ? orig(self, handle) : E_FAIL;
    if (SUCCEEDED(hr)) {
        d8vsc_lock();
        {
            D8VscDev *d = d8vsc_find_dev_locked(self);
            if (d && d->active) {
                d8vsc_remove_shader_locked(d, handle);
                if (d->current_vs == handle) {
                    d->current_vs = 0u;
                }
            }
        }
        d8vsc_unlock();
    }
    return hr;
}

static HRESULT WINAPI hook_d8vsc_SetVertexShaderConstant(
    void *self, DWORD reg, const void *data, DWORD count)
{
    D8VscSetVSCFn orig = NULL;
    HRESULT hr;

    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscSetVSCFn)d->orig_set_vsc;
        }
    }
    d8vsc_unlock();

    hr = orig ? orig(self, reg, data, count) : E_FAIL;
    if (SUCCEEDED(hr) && count > 0u) {
        d8vsc_lock();
        {
            D8VscDev *d = d8vsc_find_dev_locked(self);
            if (d && d->active && !d->in_sync) {
                if (d->in_sb_record) {
                    d8vsc_mask_set_range(&d->sb_rec_mask, reg, count,
                                         d->max_vs_consts);
                } else if (!d->swvp_unknown && !d->vs_unknown &&
                           !d->swvp_active && (d->current_vs & 1u) != 0u) {
                    d8vsc_mask_clear_range(&d->unsynced_mask, reg, count,
                                           d->max_vs_consts);
                    d8vsc_mask_clear_range(&d->explicit_dirty_mask, reg, count,
                                           d->max_vs_consts);
                } else if (!d->pure_device) {
                    /*
                     * Constant written while FVF or SWVP is active: defer
                     * re-push until a programmable VS draws in HWVP mode.
                     */
                    d8vsc_mask_set_range(&d->explicit_dirty_mask, reg, count,
                                         d->max_vs_consts);
                    d->pending_triggers |= D8VSC_TRIG_FVF_SWVP;
                }
            }
        }
        d8vsc_unlock();
    }
    return hr;
}

static HRESULT WINAPI hook_d8vsc_RecSetVertexShaderConstant(
    void *self, DWORD reg, const void *data, DWORD count)
{
    D8VscSetVSCFn orig = NULL;
    HRESULT hr;

    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscSetVSCFn)d->orig_rec_set_vsc;
        }
    }
    d8vsc_unlock();

    hr = orig ? orig(self, reg, data, count) : E_FAIL;
    if (SUCCEEDED(hr) && count > 0u) {
        d8vsc_lock();
        {
            D8VscDev *d = d8vsc_find_dev_locked(self);
            if (d && d->active) {
                d8vsc_mask_set_range(&d->sb_rec_mask, reg, count,
                                     d->max_vs_consts);
            }
        }
        d8vsc_unlock();
    }
    return hr;
}

static HRESULT WINAPI hook_d8vsc_DrawPrimitive(void *self, UINT pt, UINT sv,
                                               UINT pc)
{
    D8VscDrawPrimFn orig = NULL;

    d8vsc_sync_before_draw(self);
    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscDrawPrimFn)d->orig_draw_prim;
        }
    }
    d8vsc_unlock();
    return orig ? orig(self, pt, sv, pc) : E_FAIL;
}

static HRESULT WINAPI hook_d8vsc_DrawIndexedPrimitive(void *self, UINT pt,
                                                      UINT min_idx, UINT num_v,
                                                      UINT start_idx, UINT pc)
{
    D8VscDrawIdxPrimFn orig = NULL;

    d8vsc_sync_before_draw(self);
    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscDrawIdxPrimFn)d->orig_draw_idx_prim;
        }
    }
    d8vsc_unlock();
    return orig ? orig(self, pt, min_idx, num_v, start_idx, pc) : E_FAIL;
}

static HRESULT WINAPI hook_d8vsc_DrawPrimitiveUP(void *self, UINT pt, UINT pc,
                                                 const void *vdata, UINT stride)
{
    D8VscDrawPrimUPFn orig = NULL;

    d8vsc_sync_before_draw(self);
    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscDrawPrimUPFn)d->orig_draw_prim_up;
        }
    }
    d8vsc_unlock();
    return orig ? orig(self, pt, pc, vdata, stride) : E_FAIL;
}

static HRESULT WINAPI hook_d8vsc_DrawIndexedPrimitiveUP(
    void *self, UINT pt, UINT min_v, UINT num_v, UINT pc, const void *idata,
    UINT ifmt, const void *vdata, UINT stride)
{
    D8VscDrawIdxPrimUPFn orig = NULL;

    d8vsc_sync_before_draw(self);
    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_find_dev_locked(self);
        if (d) {
            orig = (D8VscDrawIdxPrimUPFn)d->orig_draw_idx_prim_up;
        }
    }
    d8vsc_unlock();
    return orig ? orig(self, pt, min_v, num_v, pc, idata, ifmt, vdata, stride)
                : E_FAIL;
}

static void d8vsc_attach_device(void *device, DWORD behavior)
{
    void **vtbl;
    D8VscGetCapsFn get_caps;
    D8VscCaps8Raw caps;
    uint32_t vs_ver, max_consts;
    DWORD saved_error;

    if (!device) {
        return;
    }
    if ((behavior & (D8VSC_D3DCREATE_HWVP | D8VSC_D3DCREATE_MIXED)) == 0u) {
        return;
    }
    vtbl = *(void ***)device;
    if (!vtbl) {
        return;
    }

    saved_error = GetLastError();
    get_caps = (D8VscGetCapsFn)vtbl[7];
    memset(&caps, 0, sizeof(caps));
    if (!get_caps || FAILED(get_caps(device, &caps))) {
        SetLastError(saved_error);
        return;
    }
    SetLastError(saved_error);

    vs_ver = caps.raw[D8VSC_CAPS8_VS_VER_IDX];
    max_consts = caps.raw[D8VSC_CAPS8_MAX_VS_CONST_IDX];
    if (vs_ver < 0xFFFE0100u || max_consts == 0u) {
        return;
    }
    if (max_consts > D8VSC_MAX_REGS) {
        max_consts = D8VSC_MAX_REGS;
    }

    d8vsc_lock();
    {
        D8VscDev *d = d8vsc_alloc_dev_locked(device);
        d->active = 1;
        d->pure_device = (behavior & D8VSC_D3DCREATE_PURE) ? 1 : 0;
        d->behavior = behavior;
        d->max_vs_consts = max_consts;
        d->swvp_active = (behavior & D8VSC_D3DCREATE_SWVP) ? 1 : 0;
        d->swvp_unknown = (behavior & D8VSC_D3DCREATE_MIXED) ? 1 : 0;
        d->vs_unknown = 0;
        d->current_vs = 0u;
        if (!d->pure_device) {
            d8vsc_mask_set_range(&d->unsynced_mask, 0u, max_consts, max_consts);
            d->pending_triggers = D8VSC_TRIG_INIT;
        }
        d8vsc_patch_exec_slots_locked(d, device);
    }
    d8vsc_unlock();
}

static HRESULT WINAPI hook_d8vsc_CreateDevice(
    void *self, UINT adapter, UINT dev_type, HWND focus_wnd, DWORD behavior,
    void *pp, void **out_dev)
{
    D8VscCreateDeviceFn orig = (D8VscCreateDeviceFn)g_d8vsc_orig_create_device;
    HRESULT hr = orig ? orig(self, adapter, dev_type, focus_wnd, behavior, pp,
                             out_dev)
                      : E_FAIL;

    if (SUCCEEDED(hr) && out_dev && *out_dev &&
        dev_type == D8VSC_D3DDEVTYPE_HAL) {
        Y2KD3D8IsVMwareAdapterFn check_fn = g_d8vsc_is_vmware_fn;
        if (!check_fn || check_fn(self, adapter)) {
            d8vsc_attach_device(*out_dev, behavior);
        }
    }
    return hr;
}

void y2kbox_d3d8_vsconst_attach_d3d8(void *d3d8_obj,
                                     Y2KD3D8IsVMwareAdapterFn is_vmware_fn)
{
    if (!d3d8_obj) {
        return;
    }
    g_d8vsc_is_vmware_fn = is_vmware_fn;
    /* IDirect3D8::CreateDevice is vtable slot 15 */
    y2kbox_patch_vtable_slot(d3d8_obj, 15, (void *)hook_d8vsc_CreateDevice,
                             &g_d8vsc_orig_create_device);
}

void y2kbox_d3d8_vsconst_get_stats(Y2KD3D8VsConstStats *out)
{
    if (!out) {
        return;
    }
    d8vsc_lock();
    *out = g_d8vsc_stats;
    d8vsc_unlock();
}
