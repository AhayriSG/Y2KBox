/*
 * Direct3D 6 color-keyed R5G6B5 managed texture compatibility shim for
 * VMware Tools 10.0.12 (vmx_fb.dll) under Y2KBox.
 */
#include "y2kbox_ddraw_ck_compat.h"
#include "y2kbox_d3d9_trace.h"
#include "y2kbox_gpu_patch.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Canonical DirectDraw / Direct3D 6 constants (ddraw.h, d3dtypes.h). */
#define DDCK_DDSD_HEIGHT                0x00000002ul
#define DDCK_DDSD_WIDTH                 0x00000004ul
#define DDCK_DDSD_LPSURFACE             0x00000800ul
#define DDCK_DDSD_PIXELFORMAT           0x00001000ul
#define DDCK_DDSD_CKSRCBLT              0x00010000ul
#define DDCK_DDSCAPS_TEXTURE            0x00001000ul
#define DDCK_DDSCAPS_MIPMAP             0x00400000ul
#define DDCK_DDSCAPS2_TEXTUREMANAGE     0x00000010ul
#define DDCK_DDPF_ALPHAPIXELS           0x00000001ul
#define DDCK_DDPF_RGB                   0x00000040ul
#define DDCK_DDCKEY_SRCBLT              0x00000008ul
#define DDCK_DDLOCK_WAIT                0x00000001ul
#define DDCK_DDLOCK_READONLY            0x00000010ul
#define DDCK_DDLOCK_WRITEONLY           0x00000020ul
#define DDCK_DDBLT_COLORFILL            0x00000400ul
#define DDCK_DDBLT_KEYSRCOVERRIDE       0x00010000ul
#define DDCK_D3DRS_ALPHATESTENABLE      15ul
#define DDCK_D3DRS_ALPHAREF             24ul
#define DDCK_D3DRS_ALPHAFUNC            25ul
#define DDCK_D3DRS_COLORKEYENABLE       41ul
#define DDCK_D3DCMP_GREATER             5ul
#define DDCK_D3DCMP_ALWAYS              8ul
#define DDCK_D3DTSS_ALPHAOP             4ul
#define DDCK_D3DTSS_ALPHAARG1           5ul
#define DDCK_D3DTOP_SELECTARG1          2ul
#define DDCK_D3DTA_TEXTURE              2ul
#define DDCK_ALPHAREF_CUTOUT            0x7Ful

#define DDCK_MAX_SURFACES               256u
#define DDCK_MAX_TEX_ALIASES            128u
#define DDCK_MAX_DEVICES                8u
#define DDCK_MAX_DIM                    4096u
#define DDCK_MAX_MIP_WALK               16u
#define DDCK_TRACE_LIMIT                24u

#pragma pack(push, 4)
typedef struct {
    DWORD dwSize, dwFlags, dwFourCC, dwBitCount;
    DWORD dwRBitMask, dwGBitMask, dwBBitMask, dwABitMask;
} DDCK_DDPIXELFORMAT;

typedef struct {
    DWORD dwSize, dwFlags, dwHeight, dwWidth, lPitch;
    DWORD dwBackBufferCount, dwMipMapCount, dwAlphaBitDepth, dwReserved;
    uint32_t lpSurface;
    DWORD ddckCKDestOverlay[2], ddckCKDestBlt[2];
    DWORD ddckCKSrcOverlay[2], ddckCKSrcBlt[2];
    DDCK_DDPIXELFORMAT ddpfPixelFormat;
    DWORD dwCaps;
} DDCK_DDSURFACEDESC;

typedef struct {
    DDCK_DDSURFACEDESC base;
    DWORD dwCaps2, dwCaps3, dwCaps4, dwTextureStage;
} DDCK_DDSURFACEDESC2;

typedef struct {
    DWORD dwCaps, dwCaps2, dwCaps3, dwCaps4;
} DDCK_DDSCAPS2;

typedef struct {
    DWORD dwSize;
    DWORD dwDDFX, dwROP, dwDDROP, dwRotationAngle;
    DWORD dwZBufferOpCode, dwZBufferLow, dwZBufferHigh;
    DWORD dwZBufferBaseDest, dwZDestConstBitDepth, dwZDestConst;
    DWORD dwZSrcConstBitDepth, dwZSrcConst, dwAlphaEdgeBlendBitDepth;
    DWORD dwAlphaEdgeBlend, dwReserved, dwAlphaDestConstBitDepth;
    DWORD dwAlphaDestConst, dwAlphaSrcConstBitDepth, dwAlphaSrcConst;
    DWORD dwFillColor;
    DWORD ddckDestColorkey[2];
    DWORD ddckSrcColorkey[2];
} DDCK_DDBLTFX;
#pragma pack(pop)

typedef char ddck_check_ddpf_size[(sizeof(DDCK_DDPIXELFORMAT) == 32) ? 1 : -1];
typedef char ddck_check_ddsd_size[(sizeof(DDCK_DDSURFACEDESC) == 108) ? 1 : -1];
typedef char ddck_check_ddsd2_size[(sizeof(DDCK_DDSURFACEDESC2) == 124) ? 1 : -1];
typedef char ddck_check_ddbltfx_size[(sizeof(DDCK_DDBLTFX) == 100) ? 1 : -1];

/* COM method typedefs. */
typedef HRESULT (WINAPI *PFN_DDCK_QI)(void *, const GUID *, void **);
typedef ULONG   (WINAPI *PFN_DDCK_Release)(void *);
typedef HRESULT (WINAPI *PFN_DDCK_CreateSurface)(void *, void *, void **, void *);
typedef HRESULT (WINAPI *PFN_DDCK_CreateDevice)(void *, const GUID *, void *, void **, void *);
typedef HRESULT (WINAPI *PFN_DDCK_Surf_Blt)(void *, RECT *, void *, RECT *, DWORD, void *);
typedef HRESULT (WINAPI *PFN_DDCK_Surf_BltFast)(void *, DWORD, DWORD, void *, RECT *, DWORD);
typedef HRESULT (WINAPI *PFN_DDCK_Surf_GetAttached)(void *, void *, void **);
typedef HRESULT (WINAPI *PFN_DDCK_EnumSurfCb2)(void *, void *, void *);
typedef HRESULT (WINAPI *PFN_DDCK_Surf_EnumAttached)(void *, void *, PFN_DDCK_EnumSurfCb2);
typedef HRESULT (WINAPI *PFN_DDCK_Surf_GetColorKey)(void *, DWORD, DWORD *);
typedef HRESULT (WINAPI *PFN_DDCK_Surf_GetPixelFormat)(void *, DDCK_DDPIXELFORMAT *);
typedef HRESULT (WINAPI *PFN_DDCK_Surf_GetSurfaceDesc)(void *, void *);
typedef HRESULT (WINAPI *PFN_DDCK_Surf_Lock)(void *, RECT *, void *, DWORD, HANDLE);
typedef HRESULT (WINAPI *PFN_DDCK_Surf_SetColorKey)(void *, DWORD, DWORD *);
typedef HRESULT (WINAPI *PFN_DDCK_Surf_Unlock)(void *, RECT *);
typedef HRESULT (WINAPI *PFN_DDCK_Tex2_Load)(void *, void *);
typedef HRESULT (WINAPI *PFN_DDCK_Dev3_GetRS)(void *, DWORD, DWORD *);
typedef HRESULT (WINAPI *PFN_DDCK_Dev3_SetRS)(void *, DWORD, DWORD);
typedef HRESULT (WINAPI *PFN_DDCK_Dev3_SetTexture)(void *, DWORD, void *);
typedef HRESULT (WINAPI *PFN_DDCK_Dev3_GetTSS)(void *, DWORD, DWORD, DWORD *);
typedef HRESULT (WINAPI *PFN_DDCK_Dev3_SetTSS)(void *, DWORD, DWORD, DWORD);

static const GUID DDCK_IID_IDirectDraw4 = {
    0x9C59509Au, 0x39BDu, 0x11D1u,
    { 0x8C, 0x4A, 0x00, 0xC0, 0x4F, 0xD9, 0x30, 0xC5 }
};
static const GUID DDCK_IID_IDirectDraw7 = {
    0x15E65EC0u, 0x3B9Cu, 0x11D2u,
    { 0xB9, 0x2F, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B }
};
static const GUID DDCK_IID_IDirectDrawSurface4 = {
    0x0B2B8630u, 0xAD35u, 0x11D0u,
    { 0x8E, 0xA6, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B }
};
static const GUID DDCK_IID_IDirect3D3 = {
    0xBB223240u, 0xE72Bu, 0x11D0u,
    { 0xA9, 0xB4, 0x00, 0xAA, 0x00, 0xC0, 0x99, 0x3E }
};
static const GUID DDCK_IID_IDirect3DTexture2 = {
    0x93281502u, 0x8CF8u, 0x11D0u,
    { 0x89, 0xAB, 0x00, 0xA0, 0xC9, 0x05, 0x41, 0x29 }
};
static const GUID DDCK_IID_IDirect3DTexture = {
    0x2CDCD9E0u, 0x25A0u, 0x11CFu,
    { 0xA3, 0x1A, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56 }
};

typedef struct {
    int in_use;
    void *surf;
    void *root_surf;
    unsigned surf_ver;
    DWORD width;
    DWORD height;
    int has_ck;
    uint16_t ck_low;
    uint16_t ck_high;
    uint16_t *shadow;
    DWORD shadow_pitch;
    int lock_pending;
    int lock_readonly;
} DDCKSurface;

typedef struct {
    int in_use;
    void *tex;
    void *surf;
} DDCKTexAlias;

typedef struct {
    int in_use;
    void *dev;
    int ck_bound;
    int state_saved;
    int forced_on;
    int has_app_at;
    DWORD app_at;
    int has_app_aref;
    DWORD app_aref;
    int has_app_afnc;
    DWORD app_afnc;
    int has_app_ck;
    DWORD app_ck;
    int has_app_aop;
    DWORD app_aop;
    int has_app_aa1;
    DWORD app_aa1;
    PFN_DDCK_Dev3_GetRS orig_get_rs;
    PFN_DDCK_Dev3_GetTSS orig_get_tss;
} DDCKDeviceState;

static volatile LONG g_ddck_lock = 0;
static volatile LONG g_ddck_active_count = 0;
static volatile LONG g_ddck_log_create = 0;
static volatile LONG g_ddck_log_upload = 0;
static volatile LONG g_ddck_log_bind = 0;
static volatile LONG g_ddck_log_blt = 0;
static volatile LONG g_ddck_log_load = 0;
static volatile LONG g_ddck_log_step = 0;
static volatile LONG g_ddck_nonck_seen = 0;
#define DDCK_STEP_TRACE_LIMIT 64u

static DDCKSurface g_ddck_surfaces[DDCK_MAX_SURFACES];
static DDCKTexAlias g_ddck_aliases[DDCK_MAX_TEX_ALIASES];
static DDCKDeviceState g_ddck_devices[DDCK_MAX_DEVICES];
static Y2KDDrawCkCompatStats g_ddck_stats;

static void *g_ddck_orig_DD1_QI = NULL;
static void *g_ddck_orig_DD2_QI = NULL;
static void *g_ddck_orig_DD4_QI = NULL;
static void *g_ddck_orig_DD7_QI = NULL;
static void *g_ddck_orig_DD4_CreateSurface = NULL;
static void *g_ddck_orig_DD7_CreateSurface = NULL;

static void *g_ddck_orig_D3D3_CreateDevice = NULL;
static void *g_ddck_orig_Dev3_SetRS = NULL;
static void *g_ddck_orig_Dev3_SetTexture = NULL;
static void *g_ddck_orig_Dev3_SetTSS = NULL;

static void *g_ddck_orig_Tex2_Release = NULL;
static void *g_ddck_orig_Tex2_Load = NULL;

static void ddck_lock(void)
{
    while (InterlockedCompareExchange(&g_ddck_lock, 1, 0) != 0) {
        Sleep(0);
    }
}

static void ddck_unlock(void)
{
    InterlockedExchange(&g_ddck_lock, 0);
}

static void ddck_trace_step(const char *msg)
{
    if (msg && y2kbox_d3d9_trace_enabled() &&
        (unsigned long)InterlockedIncrement(&g_ddck_log_step) <= DDCK_STEP_TRACE_LIMIT) {
        y2kbox_d3d9_trace_write(msg);
    }
}

static void ddck_trace_nonck_once(unsigned bit, const char *name, void *self)
{
    LONG mask = (LONG)(1ul << bit);
    LONG old_val, next_val;
    if (!y2kbox_d3d9_trace_enabled()) {
        return;
    }
    do {
        old_val = InterlockedCompareExchange(&g_ddck_nonck_seen, 0, 0);
        if (old_val & mask) {
            return;
        }
        next_val = old_val | mask;
    } while (InterlockedCompareExchange(&g_ddck_nonck_seen, next_val, old_val) != old_val);
    {
        char buf[128];
        snprintf(buf, sizeof(buf), "CK-COMPAT non-ck %s self=%p", name, self);
        y2kbox_d3d9_trace_write(buf);
    }
}

static int ddck_guid_eq(const GUID *a, const GUID *b)
{
    return a && b && memcmp(a, b, sizeof(GUID)) == 0;
}

static void *ddck_vtable_slot(void *com_obj, size_t slot)
{
    void **vtbl;
    if (!com_obj) {
        return NULL;
    }
    vtbl = *(void ***)com_obj;
    return vtbl ? vtbl[slot] : NULL;
}

static void ddck_write_r5g6b5_pf(DDCK_DDPIXELFORMAT *pf)
{
    pf->dwSize = sizeof(DDCK_DDPIXELFORMAT);
    pf->dwFlags = DDCK_DDPF_RGB;
    pf->dwFourCC = 0u;
    pf->dwBitCount = 16u;
    pf->dwRBitMask = 0xF800ul;
    pf->dwGBitMask = 0x07E0ul;
    pf->dwBBitMask = 0x001Ful;
    pf->dwABitMask = 0ul;
}

static int ddck_is_r5g6b5_pf(const DDCK_DDPIXELFORMAT *pf)
{
    return pf && pf->dwSize >= sizeof(DDCK_DDPIXELFORMAT) &&
           pf->dwFlags == DDCK_DDPF_RGB &&
           pf->dwBitCount == 16u &&
           pf->dwRBitMask == 0xF800ul &&
           pf->dwGBitMask == 0x07E0ul &&
           pf->dwBBitMask == 0x001Ful &&
           pf->dwABitMask == 0ul;
}

static int ddck_is_eligible_desc(unsigned dd_ver, const void *desc_raw)
{
    const DDCK_DDSURFACEDESC2 *d = (const DDCK_DDSURFACEDESC2 *)desc_raw;
    if (dd_ver < 4u || !d || d->base.dwSize < sizeof(DDCK_DDSURFACEDESC2)) {
        return 0;
    }
    if ((d->base.dwFlags & (DDCK_DDSD_CKSRCBLT | DDCK_DDSD_WIDTH |
                            DDCK_DDSD_HEIGHT | DDCK_DDSD_PIXELFORMAT)) !=
        (DDCK_DDSD_CKSRCBLT | DDCK_DDSD_WIDTH |
         DDCK_DDSD_HEIGHT | DDCK_DDSD_PIXELFORMAT)) {
        return 0;
    }
    if (d->base.dwFlags & DDCK_DDSD_LPSURFACE) {
        return 0;
    }
    if (!(d->base.dwCaps & DDCK_DDSCAPS_TEXTURE) ||
        !(d->dwCaps2 & DDCK_DDSCAPS2_TEXTUREMANAGE)) {
        return 0;
    }
    if (d->base.dwWidth == 0u || d->base.dwHeight == 0u ||
        d->base.dwWidth > DDCK_MAX_DIM || d->base.dwHeight > DDCK_MAX_DIM) {
        return 0;
    }
    return ddck_is_r5g6b5_pf(&d->base.ddpfPixelFormat);
}

static void ddck_convert_row_r5g6b5_to_a1r5g5b5(
    uint16_t *dst, const uint16_t *src, DWORD count,
    int has_ck, uint16_t ck_low, uint16_t ck_high,
    unsigned long *out_transp, unsigned long *out_opaque)
{
    DWORD x;
    unsigned long transp = 0;
    unsigned long opaque = 0;
    for (x = 0; x < count; x++) {
        uint16_t px = src[x];
        if (has_ck && px >= ck_low && px <= ck_high) {
            dst[x] = 0x0000u;
            transp++;
        } else {
            uint16_t r = (uint16_t)((px >> 11) & 0x1Fu);
            uint16_t g = (uint16_t)((px >> 6) & 0x1Fu);
            uint16_t b = (uint16_t)(px & 0x1Fu);
            dst[x] = (uint16_t)(0x8000u | (r << 10) | (g << 5) | b);
            opaque++;
        }
    }
    if (out_transp) { *out_transp += transp; }
    if (out_opaque) { *out_opaque += opaque; }
}

static int ddck_find_surface_idx_locked(const void *surf)
{
    size_t i;
    if (!surf) {
        return -1;
    }
    for (i = 0; i < DDCK_MAX_SURFACES; i++) {
        if (g_ddck_surfaces[i].in_use && g_ddck_surfaces[i].surf == surf) {
            return (int)i;
        }
    }
    return -1;
}

static int ddck_find_alias_idx_locked(const void *tex)
{
    size_t i;
    if (!tex) {
        return -1;
    }
    for (i = 0; i < DDCK_MAX_TEX_ALIASES; i++) {
        if (g_ddck_aliases[i].in_use && g_ddck_aliases[i].tex == tex) {
            return (int)i;
        }
    }
    return -1;
}

static int ddck_find_device_idx_locked(const void *dev)
{
    size_t i;
    if (!dev) {
        return -1;
    }
    for (i = 0; i < DDCK_MAX_DEVICES; i++) {
        if (g_ddck_devices[i].in_use && g_ddck_devices[i].dev == dev) {
            return (int)i;
        }
    }
    return -1;
}

static DDCKDeviceState *ddck_get_or_create_device_locked(void *dev)
{
    size_t i;
    int idx = ddck_find_device_idx_locked(dev);
    if (idx >= 0) {
        return &g_ddck_devices[idx];
    }
    for (i = 0; i < DDCK_MAX_DEVICES; i++) {
        if (!g_ddck_devices[i].in_use) {
            memset(&g_ddck_devices[i], 0, sizeof(g_ddck_devices[i]));
            g_ddck_devices[i].in_use = 1;
            g_ddck_devices[i].dev = dev;
            return &g_ddck_devices[i];
        }
    }
    return NULL;
}

static void ddck_remove_aliases_for_surf_locked(const void *surf)
{
    size_t i;
    for (i = 0; i < DDCK_MAX_TEX_ALIASES; i++) {
        if (g_ddck_aliases[i].in_use && g_ddck_aliases[i].surf == surf) {
            memset(&g_ddck_aliases[i], 0, sizeof(g_ddck_aliases[i]));
            InterlockedDecrement(&g_ddck_active_count);
        }
    }
}

static void ddck_register_surface(void *surf, void *root_surf, unsigned surf_ver,
                                  DWORD w, DWORD h, int has_ck,
                                  uint16_t ck_low, uint16_t ck_high,
                                  int is_mip_child)
{
    size_t i;
    int idx;
    if (!surf || w == 0u || h == 0u || w > DDCK_MAX_DIM || h > DDCK_MAX_DIM) {
        return;
    }
    ddck_lock();
    idx = ddck_find_surface_idx_locked(surf);
    if (idx >= 0) {
        g_ddck_surfaces[idx].width = w;
        g_ddck_surfaces[idx].height = h;
        g_ddck_surfaces[idx].has_ck = has_ck;
        g_ddck_surfaces[idx].ck_low = ck_low;
        g_ddck_surfaces[idx].ck_high = ck_high;
        ddck_unlock();
        return;
    }
    for (i = 0; i < DDCK_MAX_SURFACES; i++) {
        if (!g_ddck_surfaces[i].in_use) {
            DDCKSurface *s = &g_ddck_surfaces[i];
            memset(s, 0, sizeof(*s));
            s->in_use = 1;
            s->surf = surf;
            s->root_surf = root_surf ? root_surf : surf;
            s->surf_ver = surf_ver;
            s->width = w;
            s->height = h;
            s->has_ck = has_ck;
            s->ck_low = ck_low;
            s->ck_high = ck_high;
            s->shadow_pitch = w * 2u;
            if (is_mip_child) {
                g_ddck_stats.mip_surfaces_tracked++;
            } else {
                g_ddck_stats.surfaces_converted++;
            }
            InterlockedIncrement(&g_ddck_active_count);
            ddck_unlock();
            return;
        }
    }
    ddck_unlock();
}

static void ddck_forget_stale_surface(void *surf)
{
    uint16_t *old_shadow = NULL;
    int idx;
    if (!surf || InterlockedCompareExchange(&g_ddck_active_count, 0, 0) == 0) {
        return;
    }
    ddck_lock();
    idx = ddck_find_surface_idx_locked(surf);
    if (idx >= 0) {
        old_shadow = g_ddck_surfaces[idx].shadow;
        memset(&g_ddck_surfaces[idx], 0, sizeof(g_ddck_surfaces[idx]));
        ddck_remove_aliases_for_surf_locked(surf);
        InterlockedDecrement(&g_ddck_active_count);
    }
    ddck_unlock();
    if (old_shadow) {
        HeapFree(GetProcessHeap(), 0, old_shadow);
    }
}

static void ddck_register_alias(void *tex, void *surf)
{
    size_t i;
    int idx;
    if (!tex || !surf) {
        return;
    }
    ddck_lock();
    idx = ddck_find_alias_idx_locked(tex);
    if (idx >= 0) {
        g_ddck_aliases[idx].surf = surf;
        ddck_unlock();
        return;
    }
    for (i = 0; i < DDCK_MAX_TEX_ALIASES; i++) {
        if (!g_ddck_aliases[i].in_use) {
            g_ddck_aliases[i].in_use = 1;
            g_ddck_aliases[i].tex = tex;
            g_ddck_aliases[i].surf = surf;
            g_ddck_stats.tex_aliases_tracked++;
            InterlockedIncrement(&g_ddck_active_count);
            ddck_unlock();
            return;
        }
    }
    ddck_unlock();
}

static void ddck_forget_stale_alias(void *tex)
{
    int idx;
    if (!tex || InterlockedCompareExchange(&g_ddck_active_count, 0, 0) == 0) {
        return;
    }
    ddck_lock();
    idx = ddck_find_alias_idx_locked(tex);
    if (idx >= 0) {
        memset(&g_ddck_aliases[idx], 0, sizeof(g_ddck_aliases[idx]));
        InterlockedDecrement(&g_ddck_active_count);
    }
    ddck_unlock();
}

static uint16_t *ddck_ensure_shadow(void *surf, DWORD *out_w, DWORD *out_h, DWORD *out_pitch)
{
    DWORD w = 0, h = 0, pitch = 0;
    uint16_t *shadow = NULL;
    uint16_t *alloc = NULL;
    int idx;
    size_t bytes;

    ddck_lock();
    idx = ddck_find_surface_idx_locked(surf);
    if (idx >= 0) {
        w = g_ddck_surfaces[idx].width;
        h = g_ddck_surfaces[idx].height;
        pitch = g_ddck_surfaces[idx].shadow_pitch;
        shadow = g_ddck_surfaces[idx].shadow;
    }
    ddck_unlock();

    if (idx < 0 || w == 0u || h == 0u || pitch == 0u) {
        return NULL;
    }
    if (!shadow) {
        bytes = (size_t)pitch * (size_t)h;
        alloc = (uint16_t *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
        if (!alloc) {
            return NULL;
        }
        ddck_lock();
        idx = ddck_find_surface_idx_locked(surf);
        if (idx >= 0 && !g_ddck_surfaces[idx].shadow) {
            g_ddck_surfaces[idx].shadow = alloc;
            shadow = alloc;
            alloc = NULL;
        } else if (idx >= 0) {
            shadow = g_ddck_surfaces[idx].shadow;
        }
        ddck_unlock();
        if (alloc) {
            HeapFree(GetProcessHeap(), 0, alloc);
        }
    }
    if (out_w) { *out_w = w; }
    if (out_h) { *out_h = h; }
    if (out_pitch) { *out_pitch = pitch; }
    return shadow;
}

static HRESULT ddck_upload_shadow(void *surf,
                                  PFN_DDCK_Surf_Lock orig_lock,
                                  PFN_DDCK_Surf_Unlock orig_unlock,
                                  const char *reason)
{
    uint16_t *shadow = NULL;
    DWORD w = 0, h = 0, src_pitch = 0;
    int has_ck = 0;
    uint16_t ck_low = 0, ck_high = 0;
    int idx;
    DDCK_DDSURFACEDESC2 dst_desc;
    HRESULT hr;
    DWORD y;
    unsigned long transp = 0, opaque = 0;

    if (!surf || !orig_lock || !orig_unlock) {
        return E_FAIL;
    }
    ddck_lock();
    idx = ddck_find_surface_idx_locked(surf);
    if (idx >= 0) {
        shadow = g_ddck_surfaces[idx].shadow;
        w = g_ddck_surfaces[idx].width;
        h = g_ddck_surfaces[idx].height;
        src_pitch = g_ddck_surfaces[idx].shadow_pitch;
        has_ck = g_ddck_surfaces[idx].has_ck;
        ck_low = g_ddck_surfaces[idx].ck_low;
        ck_high = g_ddck_surfaces[idx].ck_high;
    }
    ddck_unlock();

    if (!shadow || w == 0u || h == 0u) {
        return S_OK;
    }

    if (y2kbox_d3d9_trace_enabled() &&
        (unsigned long)InterlockedCompareExchange(&g_ddck_log_step, 0, 0) < DDCK_STEP_TRACE_LIMIT) {
        char buf[160];
        snprintf(buf, sizeof(buf), "CK-COMPAT upload(%s) orig_lock enter surf=%p orig=%p %lux%lu",
                 reason ? reason : "?", surf, (void *)orig_lock, (unsigned long)w, (unsigned long)h);
        ddck_trace_step(buf);
    }
    memset(&dst_desc, 0, sizeof(dst_desc));
    dst_desc.base.dwSize = sizeof(dst_desc);
    hr = orig_lock(surf, NULL, &dst_desc,
                   DDCK_DDLOCK_WAIT | DDCK_DDLOCK_WRITEONLY, NULL);
    if (FAILED(hr)) {
        char buf[160];
        snprintf(buf, sizeof(buf), "CK-COMPAT upload(%s) orig_lock FAIL surf=%p hr=0x%08lX",
                 reason ? reason : "?", surf, (unsigned long)hr);
        ddck_trace_step(buf);
        return hr;
    }
    if (dst_desc.base.lpSurface == 0u || dst_desc.base.lPitch < w * 2u) {
        char buf[160];
        snprintf(buf, sizeof(buf), "CK-COMPAT upload(%s) orig_lock BAD surf=%p ptr=0x%lX pitch=%lu",
                 reason ? reason : "?", surf, (unsigned long)dst_desc.base.lpSurface,
                 (unsigned long)dst_desc.base.lPitch);
        ddck_trace_step(buf);
        if (y2kbox_d3d9_trace_enabled() &&
        (unsigned long)InterlockedCompareExchange(&g_ddck_log_step, 0, 0) < DDCK_STEP_TRACE_LIMIT) {
        char buf[160];
        snprintf(buf, sizeof(buf), "CK-COMPAT upload(%s) orig_unlock enter surf=%p ptr=0x%lX pitch=%lu",
                 reason ? reason : "?", surf, (unsigned long)dst_desc.base.lpSurface,
                 (unsigned long)dst_desc.base.lPitch);
        ddck_trace_step(buf);
    }
    orig_unlock(surf, NULL);
        return E_FAIL;
    }
    for (y = 0; y < h; y++) {
        const uint16_t *src_row =
            (const uint16_t *)((const uint8_t *)shadow + (size_t)y * (size_t)src_pitch);
        uint16_t *dst_row =
            (uint16_t *)((uint8_t *)(uintptr_t)dst_desc.base.lpSurface +
                         (size_t)y * (size_t)dst_desc.base.lPitch);
        ddck_convert_row_r5g6b5_to_a1r5g5b5(dst_row, src_row, w,
                                            has_ck, ck_low, ck_high,
                                            &transp, &opaque);
    }
    orig_unlock(surf, NULL);

    ddck_lock();
    g_ddck_stats.shadow_uploads++;
    ddck_unlock();

    if (y2kbox_d3d9_trace_enabled() &&
        (unsigned long)InterlockedIncrement(&g_ddck_log_upload) <= DDCK_TRACE_LIMIT) {
        char buf[192];
        snprintf(buf, sizeof(buf),
                 "CK-COMPAT upload(%s) surf=%p %lux%lu ck=%d(0x%X..0x%X) transp=%lu opaque=%lu",
                 reason ? reason : "?", surf, (unsigned long)w, (unsigned long)h,
                 has_ck, (unsigned)ck_low, (unsigned)ck_high, transp, opaque);
        y2kbox_d3d9_trace_write(buf);
    }
    return S_OK;
}

static void ddck_rect_clamp(const RECT *in, DWORD max_w, DWORD max_h, RECT *out)
{
    LONG l, t, r, b;
    if (!in) {
        out->left = 0;
        out->top = 0;
        out->right = (LONG)max_w;
        out->bottom = (LONG)max_h;
        return;
    }
    l = in->left < 0 ? 0 : in->left;
    t = in->top < 0 ? 0 : in->top;
    r = in->right > (LONG)max_w ? (LONG)max_w : in->right;
    b = in->bottom > (LONG)max_h ? (LONG)max_h : in->bottom;
    if (r < l) { r = l; }
    if (b < t) { b = t; }
    out->left = l;
    out->top = t;
    out->right = r;
    out->bottom = b;
}

static int ddck_copy_src_to_dst(void *dst, const RECT *dst_rect_in,
                                void *src, const RECT *src_rect_in,
                                DWORD flags, const void *bltfx_raw,
                                PFN_DDCK_Surf_Lock dst_orig_lock,
                                PFN_DDCK_Surf_Unlock dst_orig_unlock,
                                PFN_DDCK_Surf_GetSurfaceDesc src_get_desc_override,
                                PFN_DDCK_Surf_Lock src_lock_override,
                                PFN_DDCK_Surf_Unlock src_unlock_override)
{
    DWORD dw = 0, dh = 0, dpitch = 0;
    uint16_t *dst_shadow;
    RECT dr, sr;
    DWORD dr_w, dr_h, y, x;
    int src_is_ck = 0;
    uint16_t *src_shadow = NULL;
    DWORD src_w = 0, src_h = 0, src_pitch = 0;
    int prev_has_ck = 0, override_ck = 0;
    uint16_t prev_low = 0, prev_high = 0, ov_low = 0, ov_high = 0;
    int idx;

    dst_shadow = ddck_ensure_shadow(dst, &dw, &dh, &dpitch);
    if (!dst_shadow) {
        return 0;
    }
    ddck_rect_clamp(dst_rect_in, dw, dh, &dr);
    dr_w = (DWORD)(dr.right - dr.left);
    dr_h = (DWORD)(dr.bottom - dr.top);
    if (dr_w == 0u || dr_h == 0u) {
        return 1;
    }

    if (!src) {
        const DDCK_DDBLTFX *fx = (const DDCK_DDBLTFX *)bltfx_raw;
        if ((flags & DDCK_DDBLT_COLORFILL) && fx && fx->dwSize >= sizeof(DDCK_DDBLTFX)) {
            uint16_t fill = (uint16_t)fx->dwFillColor;
            for (y = (DWORD)dr.top; y < (DWORD)dr.bottom; y++) {
                uint16_t *row = (uint16_t *)((uint8_t *)dst_shadow + (size_t)y * (size_t)dpitch);
                for (x = (DWORD)dr.left; x < (DWORD)dr.right; x++) {
                    row[x] = fill;
                }
            }
            ddck_upload_shadow(dst, dst_orig_lock, dst_orig_unlock, "colorfill");
            return 1;
        }
        return 0;
    }

    if ((flags & DDCK_DDBLT_KEYSRCOVERRIDE) && bltfx_raw) {
        const DDCK_DDBLTFX *fx = (const DDCK_DDBLTFX *)bltfx_raw;
        if (fx->dwSize >= sizeof(DDCK_DDBLTFX)) {
            override_ck = 1;
            ov_low = (uint16_t)fx->ddckSrcColorkey[0];
            ov_high = (uint16_t)fx->ddckSrcColorkey[1];
        }
    }

    ddck_lock();
    idx = ddck_find_surface_idx_locked(src);
    if (idx >= 0) {
        src_is_ck = 1;
        src_shadow = g_ddck_surfaces[idx].shadow;
        src_w = g_ddck_surfaces[idx].width;
        src_h = g_ddck_surfaces[idx].height;
        src_pitch = g_ddck_surfaces[idx].shadow_pitch;
    }
    ddck_unlock();

    if (src_is_ck && src_shadow) {
        DWORD sr_w, sr_h;
        ddck_rect_clamp(src_rect_in, src_w, src_h, &sr);
        sr_w = (DWORD)(sr.right - sr.left);
        sr_h = (DWORD)(sr.bottom - sr.top);
        if (sr_w == 0u || sr_h == 0u) {
            return 1;
        }
        for (y = 0; y < dr_h; y++) {
            DWORD sy = (DWORD)sr.top + (DWORD)(((uint64_t)y * (uint64_t)sr_h) / dr_h);
            const uint16_t *srow =
                (const uint16_t *)((const uint8_t *)src_shadow + (size_t)sy * (size_t)src_pitch);
            uint16_t *drow =
                (uint16_t *)((uint8_t *)dst_shadow + (size_t)((DWORD)dr.top + y) * (size_t)dpitch);
            for (x = 0; x < dr_w; x++) {
                DWORD sx = (DWORD)sr.left + (DWORD)(((uint64_t)x * (uint64_t)sr_w) / dr_w);
                drow[(DWORD)dr.left + x] = srow[sx];
            }
        }
    } else if (!src_is_ck) {
        PFN_DDCK_Surf_GetSurfaceDesc get_desc = src_get_desc_override ?
            src_get_desc_override : (PFN_DDCK_Surf_GetSurfaceDesc)ddck_vtable_slot(src, 22);
        PFN_DDCK_Surf_Lock slock = src_lock_override ?
            src_lock_override : (PFN_DDCK_Surf_Lock)ddck_vtable_slot(src, 25);
        PFN_DDCK_Surf_Unlock sunlock = src_unlock_override ?
            src_unlock_override : (PFN_DDCK_Surf_Unlock)ddck_vtable_slot(src, 32);
        DDCK_DDSURFACEDESC2 sdesc;
        DWORD sr_w, sr_h;

        if (!get_desc || !slock || !sunlock) {
            return 0;
        }
        memset(&sdesc, 0, sizeof(sdesc));
        sdesc.base.dwSize = sizeof(sdesc);
        if (FAILED(get_desc(src, &sdesc)) || !ddck_is_r5g6b5_pf(&sdesc.base.ddpfPixelFormat)) {
            return 0;
        }
        src_w = sdesc.base.dwWidth;
        src_h = sdesc.base.dwHeight;
        if (src_w == 0u || src_h == 0u) {
            return 0;
        }
        ddck_rect_clamp(src_rect_in, src_w, src_h, &sr);
        sr_w = (DWORD)(sr.right - sr.left);
        sr_h = (DWORD)(sr.bottom - sr.top);
        if (sr_w == 0u || sr_h == 0u) {
            return 1;
        }
        memset(&sdesc, 0, sizeof(sdesc));
        sdesc.base.dwSize = sizeof(sdesc);
        if (FAILED(slock(src, NULL, &sdesc, DDCK_DDLOCK_WAIT | DDCK_DDLOCK_READONLY, NULL))) {
            return 0;
        }
        if (sdesc.base.lpSurface == 0u || sdesc.base.lPitch < src_w * 2u) {
            sunlock(src, NULL);
            return 0;
        }
        for (y = 0; y < dr_h; y++) {
            DWORD sy = (DWORD)sr.top + (DWORD)(((uint64_t)y * (uint64_t)sr_h) / dr_h);
            const uint16_t *srow =
                (const uint16_t *)((const uint8_t *)(uintptr_t)sdesc.base.lpSurface +
                                   (size_t)sy * (size_t)sdesc.base.lPitch);
            uint16_t *drow =
                (uint16_t *)((uint8_t *)dst_shadow + (size_t)((DWORD)dr.top + y) * (size_t)dpitch);
            for (x = 0; x < dr_w; x++) {
                DWORD sx = (DWORD)sr.left + (DWORD)(((uint64_t)x * (uint64_t)sr_w) / dr_w);
                drow[(DWORD)dr.left + x] = srow[sx];
            }
        }
        sunlock(src, NULL);
    } else {
        return 0;
    }

    if (override_ck) {
        ddck_lock();
        idx = ddck_find_surface_idx_locked(dst);
        if (idx >= 0) {
            prev_has_ck = g_ddck_surfaces[idx].has_ck;
            prev_low = g_ddck_surfaces[idx].ck_low;
            prev_high = g_ddck_surfaces[idx].ck_high;
            g_ddck_surfaces[idx].has_ck = 1;
            g_ddck_surfaces[idx].ck_low = ov_low;
            g_ddck_surfaces[idx].ck_high = ov_high;
        }
        ddck_unlock();
    }

    ddck_upload_shadow(dst, dst_orig_lock, dst_orig_unlock, "blt");

    if (override_ck) {
        ddck_lock();
        idx = ddck_find_surface_idx_locked(dst);
        if (idx >= 0) {
            g_ddck_surfaces[idx].has_ck = prev_has_ck;
            g_ddck_surfaces[idx].ck_low = prev_low;
            g_ddck_surfaces[idx].ck_high = prev_high;
        }
        ddck_unlock();
    }

    ddck_lock();
    g_ddck_stats.blt_conversions++;
    ddck_unlock();

    if (y2kbox_d3d9_trace_enabled() &&
        (unsigned long)InterlockedIncrement(&g_ddck_log_blt) <= DDCK_TRACE_LIMIT) {
        char buf[160];
        snprintf(buf, sizeof(buf), "CK-COMPAT blt dst=%p src=%p %lux%lu flags=0x%lX",
                 dst, src, (unsigned long)dr_w, (unsigned long)dr_h, (unsigned long)flags);
        y2kbox_d3d9_trace_write(buf);
    }
    return 1;
}

typedef struct {
    PFN_DDCK_EnumSurfCb2 orig_cb;
    void *orig_ctx;
    void *root_surf;
    unsigned surf_ver;
    DWORD parent_w;
    DWORD parent_h;
    int has_ck;
    uint16_t ck_low;
    uint16_t ck_high;
} DDCKEnumAttCtx;

static void ddck_patch_surface_vtable(void *surf, unsigned surf_ver);

static HRESULT WINAPI ddck_enum_attached_cb(void *surf, void *desc_raw, void *ctx_raw)
{
    DDCKEnumAttCtx *ctx = (DDCKEnumAttCtx *)ctx_raw;
    if (ctx && surf) {
        DWORD cw = (ctx->parent_w > 1u) ? (ctx->parent_w >> 1) : 1u;
        DWORD ch = (ctx->parent_h > 1u) ? (ctx->parent_h >> 1) : 1u;
        if (desc_raw) {
            DDCK_DDSURFACEDESC *d = (DDCK_DDSURFACEDESC *)desc_raw;
            if (d->dwSize >= sizeof(DDCK_DDSURFACEDESC)) {
                if (d->dwWidth > 0u && d->dwHeight > 0u) {
                    cw = d->dwWidth;
                    ch = d->dwHeight;
                }
                ddck_write_r5g6b5_pf(&d->ddpfPixelFormat);
                if (ctx->has_ck) {
                    d->dwFlags |= DDCK_DDSD_CKSRCBLT;
                    d->ddckCKSrcBlt[0] = (DWORD)ctx->ck_low;
                    d->ddckCKSrcBlt[1] = (DWORD)ctx->ck_high;
                }
            }
        }
        ddck_register_surface(surf, ctx->root_surf, ctx->surf_ver,
                              cw, ch, ctx->has_ck, ctx->ck_low, ctx->ck_high, 1);
        ddck_patch_surface_vtable(surf, ctx->surf_ver);
    }
    return (ctx && ctx->orig_cb) ? ctx->orig_cb(surf, desc_raw, ctx->orig_ctx) : 0;
}
static void ddck_patch_tex2_vtable(void *tex);

static ULONG WINAPI hook_ddck_Tex2_Release(void *self)
{
    PFN_DDCK_Release orig = (PFN_DDCK_Release)g_ddck_orig_Tex2_Release;
    ULONG ref = orig ? orig(self) : 0u;
    if (ref == 0u) {
        ddck_forget_stale_alias(self);
    }
    return ref;
}

static void ddck_load_chain_from_src(void *dst_surf, void *src_surf)
{
    unsigned depth = 0;
    void *cur_dst = dst_surf;
    void *cur_src = src_surf;
    int release_dst = 0;
    int release_src = 0;

    while (cur_dst && cur_src && depth < DDCK_MAX_MIP_WALK) {
        PFN_DDCK_Surf_Lock dst_lock = (PFN_DDCK_Surf_Lock)ddck_vtable_slot(cur_dst, 25);
        PFN_DDCK_Surf_Unlock dst_unlock = (PFN_DDCK_Surf_Unlock)ddck_vtable_slot(cur_dst, 32);
        PFN_DDCK_Surf_GetAttached get_att_dst;
        PFN_DDCK_Surf_GetAttached get_att_src;
        DDCK_DDSCAPS2 caps;
        void *next_dst = NULL;
        void *next_src = NULL;
        int idx;
        unsigned surf_ver = 4u;

        ddck_lock();
        idx = ddck_find_surface_idx_locked(cur_dst);
        if (idx >= 0) {
            surf_ver = g_ddck_surfaces[idx].surf_ver;
        }
        ddck_unlock();
        (void)surf_ver;

        /* Use current vtable slots only for non-tracked src; tracked dst uses
         * its saved originals via Blt hook below when possible. */
        if (idx >= 0) {
            PFN_DDCK_Surf_Blt dst_blt = (PFN_DDCK_Surf_Blt)ddck_vtable_slot(cur_dst, 5);
            if (dst_blt) {
                dst_blt(cur_dst, NULL, cur_src, NULL, 0u, NULL);
            }
        } else {
            ddck_copy_src_to_dst(cur_dst, NULL, cur_src, NULL, 0u, NULL,
                                 dst_lock, dst_unlock, NULL, NULL, NULL);
        }

        get_att_dst = (PFN_DDCK_Surf_GetAttached)ddck_vtable_slot(cur_dst, 12);
        get_att_src = (PFN_DDCK_Surf_GetAttached)ddck_vtable_slot(cur_src, 12);
        memset(&caps, 0, sizeof(caps));
        caps.dwCaps = DDCK_DDSCAPS_TEXTURE | DDCK_DDSCAPS_MIPMAP;
        if (!get_att_dst || !get_att_src ||
            FAILED(get_att_dst(cur_dst, &caps, &next_dst)) || !next_dst) {
            break;
        }
        if (FAILED(get_att_src(cur_src, &caps, &next_src)) || !next_src) {
            PFN_DDCK_Release rel = (PFN_DDCK_Release)ddck_vtable_slot(next_dst, 2);
            if (rel) { rel(next_dst); }
            break;
        }
        if (release_dst) {
            PFN_DDCK_Release rel = (PFN_DDCK_Release)ddck_vtable_slot(cur_dst, 2);
            if (rel) { rel(cur_dst); }
        }
        if (release_src) {
            PFN_DDCK_Release rel = (PFN_DDCK_Release)ddck_vtable_slot(cur_src, 2);
            if (rel) { rel(cur_src); }
        }
        cur_dst = next_dst;
        cur_src = next_src;
        release_dst = 1;
        release_src = 1;
        depth++;
    }
    if (release_dst && cur_dst) {
        PFN_DDCK_Release rel = (PFN_DDCK_Release)ddck_vtable_slot(cur_dst, 2);
        if (rel) { rel(cur_dst); }
    }
    if (release_src && cur_src) {
        PFN_DDCK_Release rel = (PFN_DDCK_Release)ddck_vtable_slot(cur_src, 2);
        if (rel) { rel(cur_src); }
    }
}

static HRESULT WINAPI hook_ddck_Tex2_Load(void *self, void *src_tex)
{
    PFN_DDCK_Tex2_Load orig = (PFN_DDCK_Tex2_Load)g_ddck_orig_Tex2_Load;
    void *dst_surf = NULL;
    void *src_surf = NULL;
    PFN_DDCK_QI src_qi;
    int idx;

    if (self && src_tex && InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) {
        ddck_lock();
        idx = ddck_find_alias_idx_locked(self);
        if (idx >= 0) {
            dst_surf = g_ddck_aliases[idx].surf;
        }
        ddck_unlock();
        if (dst_surf) {
            src_qi = (PFN_DDCK_QI)ddck_vtable_slot(src_tex, 0);
            if (src_qi && SUCCEEDED(src_qi(src_tex, &DDCK_IID_IDirectDrawSurface4, &src_surf)) &&
                src_surf) {
                PFN_DDCK_Release rel;
                ddck_load_chain_from_src(dst_surf, src_surf);
                rel = (PFN_DDCK_Release)ddck_vtable_slot(src_surf, 2);
                if (rel) { rel(src_surf); }
                ddck_lock();
                g_ddck_stats.load_conversions++;
                ddck_unlock();
                if (y2kbox_d3d9_trace_enabled() &&
                    (unsigned long)InterlockedIncrement(&g_ddck_log_load) <= DDCK_TRACE_LIMIT) {
                    char buf[128];
                    snprintf(buf, sizeof(buf), "CK-COMPAT tex2::Load dst=%p src=%p surf=%p",
                             self, src_tex, dst_surf);
                    y2kbox_d3d9_trace_write(buf);
                }
                return S_OK;
            }
        }
    }
    return orig ? orig(self, src_tex) : E_FAIL;
}

static void ddck_patch_tex2_vtable(void *tex)
{
    if (!tex) {
        return;
    }
    y2kbox_patch_vtable_slot(tex, 2, (void *)hook_ddck_Tex2_Release, &g_ddck_orig_Tex2_Release);
    y2kbox_patch_vtable_slot(tex, 5, (void *)hook_ddck_Tex2_Load, &g_ddck_orig_Tex2_Load);
}

#define DEFINE_DDCK_DDS_HOOKS(VER) \
    static void *g_ddck_orig_DDS##VER##_QI = NULL; \
    static void *g_ddck_orig_DDS##VER##_Release = NULL; \
    static void *g_ddck_orig_DDS##VER##_Blt = NULL; \
    static void *g_ddck_orig_DDS##VER##_BltFast = NULL; \
    static void *g_ddck_orig_DDS##VER##_EnumAttached = NULL; \
    static void *g_ddck_orig_DDS##VER##_GetAttached = NULL; \
    static void *g_ddck_orig_DDS##VER##_GetColorKey = NULL; \
    static void *g_ddck_orig_DDS##VER##_GetPF = NULL; \
    static void *g_ddck_orig_DDS##VER##_GetDesc = NULL; \
    static void *g_ddck_orig_DDS##VER##_Lock = NULL; \
    static void *g_ddck_orig_DDS##VER##_SetColorKey = NULL; \
    static void *g_ddck_orig_DDS##VER##_Unlock = NULL; \
    static HRESULT WINAPI hook_ddck_DDS##VER##_QI(void *self, const GUID *riid, void **ppv) { \
        PFN_DDCK_QI orig = (PFN_DDCK_QI)g_ddck_orig_DDS##VER##_QI; \
        HRESULT hr = orig ? orig(self, riid, ppv) : E_FAIL; \
        if (InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) { \
            int t_idx; \
            ddck_lock(); \
            t_idx = ddck_find_surface_idx_locked(self); \
            ddck_unlock(); \
            if (t_idx < 0) { ddck_trace_nonck_once(0u, "QI", self); } \
            else { char b[128]; snprintf(b, sizeof(b), "CK-COMPAT DDS%u::QI surf=%p hr=0x%08lX", (unsigned)(VER), self, (unsigned long)hr); ddck_trace_step(b); } \
        } \
        if (SUCCEEDED(hr) && ppv && *ppv && \
            InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) { \
            if (ddck_guid_eq(riid, &DDCK_IID_IDirect3DTexture2) || \
                ddck_guid_eq(riid, &DDCK_IID_IDirect3DTexture)) { \
                int idx; \
                ddck_lock(); \
                idx = ddck_find_surface_idx_locked(self); \
                ddck_unlock(); \
                if (idx >= 0) { \
                    ddck_register_alias(*ppv, self); \
                    if (ddck_guid_eq(riid, &DDCK_IID_IDirect3DTexture2)) { \
                        ddck_patch_tex2_vtable(*ppv); \
                    } \
                    if (y2kbox_d3d9_trace_enabled() && \
                        (unsigned long)InterlockedIncrement(&g_ddck_log_create) <= DDCK_TRACE_LIMIT) { \
                        char buf[128]; \
                        snprintf(buf, sizeof(buf), "CK-COMPAT DDS%u::QI(Tex) surf=%p -> tex=%p", \
                                 (unsigned)(VER), self, *ppv); \
                        y2kbox_d3d9_trace_write(buf); \
                    } \
                } else { \
                    ddck_forget_stale_alias(*ppv); \
                } \
            } \
        } \
        return hr; \
    } \
    static ULONG WINAPI hook_ddck_DDS##VER##_Release(void *self) { \
        PFN_DDCK_Release orig = (PFN_DDCK_Release)g_ddck_orig_DDS##VER##_Release; \
        ULONG ref; \
        if (InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) { \
            int t_idx; \
            ddck_lock(); \
            t_idx = ddck_find_surface_idx_locked(self); \
            ddck_unlock(); \
            if (t_idx < 0) { ddck_trace_nonck_once(1u, "Release", self); } \
            else { char b[128]; snprintf(b, sizeof(b), "CK-COMPAT DDS%u::Release enter surf=%p", (unsigned)(VER), self); ddck_trace_step(b); } \
        } \
        ref = orig ? orig(self) : 0u; \
        if (ref == 0u && InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) { \
            uint16_t *old_shadow = NULL; \
            int idx; \
            ddck_lock(); \
            idx = ddck_find_surface_idx_locked(self); \
            if (idx >= 0) { \
                old_shadow = g_ddck_surfaces[idx].shadow; \
                memset(&g_ddck_surfaces[idx], 0, sizeof(g_ddck_surfaces[idx])); \
                g_ddck_stats.surfaces_released++; \
                InterlockedDecrement(&g_ddck_active_count); \
            } \
            ddck_unlock(); \
            if (old_shadow) { \
                HeapFree(GetProcessHeap(), 0, old_shadow); \
            } \
        } \
        return ref; \
    } \
    static HRESULT WINAPI hook_ddck_DDS##VER##_Blt( \
        void *self, RECT *dst_rect, void *src, RECT *src_rect, DWORD flags, void *bltfx) { \
        PFN_DDCK_Surf_Blt orig = (PFN_DDCK_Surf_Blt)g_ddck_orig_DDS##VER##_Blt; \
        if (InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) { \
            int idx; \
            ddck_lock(); \
            idx = ddck_find_surface_idx_locked(self); \
            ddck_unlock(); \
            if (idx < 0) { ddck_trace_nonck_once(2u, "Blt", self); } \
            if (idx >= 0) { \
                int same_cls = (src && (*(void ***)src == *(void ***)self)); \
                { char b[128]; snprintf(b, sizeof(b), "CK-COMPAT DDS%u::Blt enter dst=%p src=%p flg=0x%lX", (unsigned)(VER), self, src, (unsigned long)flags); ddck_trace_step(b); } \
                if (ddck_copy_src_to_dst( \
                    self, dst_rect, src, src_rect, flags, bltfx, \
                    (PFN_DDCK_Surf_Lock)g_ddck_orig_DDS##VER##_Lock, \
                    (PFN_DDCK_Surf_Unlock)g_ddck_orig_DDS##VER##_Unlock, \
                    same_cls ? (PFN_DDCK_Surf_GetSurfaceDesc)g_ddck_orig_DDS##VER##_GetDesc : NULL, \
                    same_cls ? (PFN_DDCK_Surf_Lock)g_ddck_orig_DDS##VER##_Lock : NULL, \
                    same_cls ? (PFN_DDCK_Surf_Unlock)g_ddck_orig_DDS##VER##_Unlock : NULL)) { \
                    return S_OK; \
                } \
            } \
        } \
        return orig ? orig(self, dst_rect, src, src_rect, flags, bltfx) : E_FAIL; \
    } \
    static HRESULT WINAPI hook_ddck_DDS##VER##_BltFast( \
        void *self, DWORD x, DWORD y, void *src, RECT *src_rect, DWORD trans) { \
        PFN_DDCK_Surf_BltFast orig = (PFN_DDCK_Surf_BltFast)g_ddck_orig_DDS##VER##_BltFast; \
        if (InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) { \
            int idx; \
            DWORD sw = 0, sh = 0; \
            ddck_lock(); \
            idx = ddck_find_surface_idx_locked(self); \
            if (idx >= 0) { \
                sw = g_ddck_surfaces[idx].width; \
                sh = g_ddck_surfaces[idx].height; \
            } \
            ddck_unlock(); \
            if (idx >= 0 && src) { \
                RECT dr; \
                if (src_rect) { \
                    dr.left = (LONG)x; \
                    dr.top = (LONG)y; \
                    dr.right = (LONG)x + (src_rect->right - src_rect->left); \
                    dr.bottom = (LONG)y + (src_rect->bottom - src_rect->top); \
                } else { \
                    dr.left = (LONG)x; \
                    dr.top = (LONG)y; \
                    dr.right = (LONG)sw; \
                    dr.bottom = (LONG)sh; \
                } \
                int same_cls = (*(void ***)src == *(void ***)self); \
                if (ddck_copy_src_to_dst( \
                        self, &dr, src, src_rect, 0u, NULL, \
                        (PFN_DDCK_Surf_Lock)g_ddck_orig_DDS##VER##_Lock, \
                        (PFN_DDCK_Surf_Unlock)g_ddck_orig_DDS##VER##_Unlock, \
                        same_cls ? (PFN_DDCK_Surf_GetSurfaceDesc)g_ddck_orig_DDS##VER##_GetDesc : NULL, \
                        same_cls ? (PFN_DDCK_Surf_Lock)g_ddck_orig_DDS##VER##_Lock : NULL, \
                        same_cls ? (PFN_DDCK_Surf_Unlock)g_ddck_orig_DDS##VER##_Unlock : NULL)) { \
                    return S_OK; \
                } \
            } \
        } \
        return orig ? orig(self, x, y, src, src_rect, trans) : E_FAIL; \
    } \
    static HRESULT WINAPI hook_ddck_DDS##VER##_EnumAttached( \
        void *self, void *ctx_in, PFN_DDCK_EnumSurfCb2 cb) { \
        PFN_DDCK_Surf_EnumAttached orig = (PFN_DDCK_Surf_EnumAttached)g_ddck_orig_DDS##VER##_EnumAttached; \
        if (cb && InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) { \
            DDCKEnumAttCtx ectx; \
            int idx; \
            memset(&ectx, 0, sizeof(ectx)); \
            ddck_lock(); \
            idx = ddck_find_surface_idx_locked(self); \
            if (idx >= 0) { \
                ectx.orig_cb = cb; \
                ectx.orig_ctx = ctx_in; \
                ectx.root_surf = g_ddck_surfaces[idx].root_surf; \
                ectx.surf_ver = (VER); \
                ectx.parent_w = g_ddck_surfaces[idx].width; \
                ectx.parent_h = g_ddck_surfaces[idx].height; \
                ectx.has_ck = g_ddck_surfaces[idx].has_ck; \
                ectx.ck_low = g_ddck_surfaces[idx].ck_low; \
                ectx.ck_high = g_ddck_surfaces[idx].ck_high; \
            } \
            ddck_unlock(); \
            if (idx < 0) { ddck_trace_nonck_once(3u, "EnumAttached", self); } \
            if (idx >= 0) { \
                { char b[128]; snprintf(b, sizeof(b), "CK-COMPAT DDS%u::EnumAttached enter surf=%p", (unsigned)(VER), self); ddck_trace_step(b); } \
                return orig ? orig(self, &ectx, ddck_enum_attached_cb) : E_FAIL; \
            } \
        } \
        return orig ? orig(self, ctx_in, cb) : E_FAIL; \
    } \
    static HRESULT WINAPI hook_ddck_DDS##VER##_GetAttached( \
        void *self, void *caps, void **out_att) { \
        PFN_DDCK_Surf_GetAttached orig = (PFN_DDCK_Surf_GetAttached)g_ddck_orig_DDS##VER##_GetAttached; \
        HRESULT hr; \
        if (InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) { \
            int t_idx; \
            ddck_lock(); \
            t_idx = ddck_find_surface_idx_locked(self); \
            ddck_unlock(); \
            if (t_idx < 0) { ddck_trace_nonck_once(4u, "GetAttached", self); } \
            else { char b[128]; snprintf(b, sizeof(b), "CK-COMPAT DDS%u::GetAttached enter surf=%p", (unsigned)(VER), self); ddck_trace_step(b); } \
        } \
        hr = orig ? orig(self, caps, out_att) : E_FAIL; \
        if (SUCCEEDED(hr) && out_att && *out_att && \
            InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) { \
            int idx; \
            void *root = NULL; \
            DWORD pw = 0, ph = 0; \
            int has_ck = 0; \
            uint16_t ck_low = 0, ck_high = 0; \
            ddck_lock(); \
            idx = ddck_find_surface_idx_locked(self); \
            if (idx >= 0) { \
                root = g_ddck_surfaces[idx].root_surf; \
                pw = g_ddck_surfaces[idx].width; \
                ph = g_ddck_surfaces[idx].height; \
                has_ck = g_ddck_surfaces[idx].has_ck; \
                ck_low = g_ddck_surfaces[idx].ck_low; \
                ck_high = g_ddck_surfaces[idx].ck_high; \
            } \
            ddck_unlock(); \
            if (idx >= 0) { \
                DDCK_DDSURFACEDESC2 cd; \
                PFN_DDCK_Surf_GetSurfaceDesc gd = (PFN_DDCK_Surf_GetSurfaceDesc)g_ddck_orig_DDS##VER##_GetDesc; \
                DWORD cw = (pw > 1u) ? (pw >> 1) : 1u; \
                DWORD ch = (ph > 1u) ? (ph >> 1) : 1u; \
                memset(&cd, 0, sizeof(cd)); \
                cd.base.dwSize = sizeof(cd); \
                if (gd && SUCCEEDED(gd(*out_att, &cd)) && cd.base.dwWidth > 0u && cd.base.dwHeight > 0u) { \
                    cw = cd.base.dwWidth; \
                    ch = cd.base.dwHeight; \
                } \
                { char b[160]; snprintf(b, sizeof(b), "CK-COMPAT DDS%u::GetAttached mip surf=%p %lux%lu", (unsigned)(VER), *out_att, (unsigned long)cw, (unsigned long)ch); ddck_trace_step(b); } \
                ddck_register_surface(*out_att, root, (VER), cw, ch, has_ck, ck_low, ck_high, 1); \
                ddck_patch_surface_vtable(*out_att, (VER)); \
            } \
        } \
        return hr; \
    } \
    static HRESULT WINAPI hook_ddck_DDS##VER##_GetColorKey(void *self, DWORD flags, DWORD *ck) { \
        PFN_DDCK_Surf_GetColorKey orig = (PFN_DDCK_Surf_GetColorKey)g_ddck_orig_DDS##VER##_GetColorKey; \
        if ((flags & DDCK_DDCKEY_SRCBLT) && ck && \
            InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) { \
            int idx, has_ck = 0; \
            uint16_t low = 0, high = 0; \
            ddck_lock(); \
            idx = ddck_find_surface_idx_locked(self); \
            if (idx >= 0) { \
                has_ck = g_ddck_surfaces[idx].has_ck; \
                low = g_ddck_surfaces[idx].ck_low; \
                high = g_ddck_surfaces[idx].ck_high; \
            } \
            ddck_unlock(); \
            if (idx < 0) { ddck_trace_nonck_once(5u, "GetColorKey", self); } \
            if (idx >= 0 && has_ck) { \
                { char b[128]; snprintf(b, sizeof(b), "CK-COMPAT DDS%u::GetCK surf=%p", (unsigned)(VER), self); ddck_trace_step(b); } \
                ck[0] = (DWORD)low; \
                ck[1] = (DWORD)high; \
                return S_OK; \
            } \
        } \
        return orig ? orig(self, flags, ck) : E_FAIL; \
    } \
    static HRESULT WINAPI hook_ddck_DDS##VER##_GetPF(void *self, DDCK_DDPIXELFORMAT *pf) { \
        PFN_DDCK_Surf_GetPixelFormat orig = (PFN_DDCK_Surf_GetPixelFormat)g_ddck_orig_DDS##VER##_GetPF; \
        HRESULT hr = orig ? orig(self, pf) : E_FAIL; \
        if (SUCCEEDED(hr) && pf && pf->dwSize >= sizeof(DDCK_DDPIXELFORMAT) && \
            InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) { \
            int idx; \
            ddck_lock(); \
            idx = ddck_find_surface_idx_locked(self); \
            ddck_unlock(); \
            if (idx < 0) { ddck_trace_nonck_once(6u, "GetPF", self); } \
            if (idx >= 0) { \
                { char b[128]; snprintf(b, sizeof(b), "CK-COMPAT DDS%u::GetPF surf=%p", (unsigned)(VER), self); ddck_trace_step(b); } \
                ddck_write_r5g6b5_pf(pf); \
            } \
        } \
        return hr; \
    } \
    static HRESULT WINAPI hook_ddck_DDS##VER##_GetDesc(void *self, void *desc_raw) { \
        PFN_DDCK_Surf_GetSurfaceDesc orig = (PFN_DDCK_Surf_GetSurfaceDesc)g_ddck_orig_DDS##VER##_GetDesc; \
        HRESULT hr = orig ? orig(self, desc_raw) : E_FAIL; \
        if (SUCCEEDED(hr) && desc_raw && \
            InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) { \
            DDCK_DDSURFACEDESC *d = (DDCK_DDSURFACEDESC *)desc_raw; \
            if (d->dwSize >= sizeof(DDCK_DDSURFACEDESC)) { \
                int idx, has_ck = 0; \
                uint16_t low = 0, high = 0; \
                ddck_lock(); \
                idx = ddck_find_surface_idx_locked(self); \
                if (idx >= 0) { \
                    has_ck = g_ddck_surfaces[idx].has_ck; \
                    low = g_ddck_surfaces[idx].ck_low; \
                    high = g_ddck_surfaces[idx].ck_high; \
                } \
                ddck_unlock(); \
                if (idx < 0) { ddck_trace_nonck_once(7u, "GetDesc", self); } \
                if (idx >= 0) { \
                    { char b[128]; snprintf(b, sizeof(b), "CK-COMPAT DDS%u::GetDesc surf=%p sz=%lu", (unsigned)(VER), self, (unsigned long)d->dwSize); ddck_trace_step(b); } \
                    ddck_write_r5g6b5_pf(&d->ddpfPixelFormat); \
                    if (has_ck) { \
                        d->dwFlags |= DDCK_DDSD_CKSRCBLT; \
                        d->ddckCKSrcBlt[0] = (DWORD)low; \
                        d->ddckCKSrcBlt[1] = (DWORD)high; \
                    } \
                } \
            } \
        } \
        return hr; \
    } \
    static HRESULT WINAPI hook_ddck_DDS##VER##_Lock( \
        void *self, RECT *rect, void *desc_raw, DWORD flags, HANDLE event) { \
        PFN_DDCK_Surf_Lock orig = (PFN_DDCK_Surf_Lock)g_ddck_orig_DDS##VER##_Lock; \
        if (desc_raw && InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) { \
            int idx; \
            ddck_lock(); \
            idx = ddck_find_surface_idx_locked(self); \
            ddck_unlock(); \
            if (idx < 0) { ddck_trace_nonck_once(8u, "Lock", self); } \
            if (idx >= 0) { \
                DDCK_DDSURFACEDESC *d = (DDCK_DDSURFACEDESC *)desc_raw; \
                { char b[160]; snprintf(b, sizeof(b), "CK-COMPAT DDS%u::Lock enter surf=%p sz=%lu flg=0x%lX rect=%p", (unsigned)(VER), self, (unsigned long)d->dwSize, (unsigned long)flags, (void *)rect); ddck_trace_step(b); } \
                DWORD w = 0, h = 0, pitch = 0; \
                uint16_t *shadow = ddck_ensure_shadow(self, &w, &h, &pitch); \
                if (shadow && d->dwSize >= sizeof(DDCK_DDSURFACEDESC)) { \
                    RECT r; \
                    ddck_rect_clamp(rect, w, h, &r); \
                    d->dwFlags |= (DDCK_DDSD_WIDTH | DDCK_DDSD_HEIGHT | \
                                   DDCK_DDSD_PIXELFORMAT | 0x00000008ul /* DDSD_PITCH */ | \
                                   DDCK_DDSD_LPSURFACE); \
                    d->dwWidth = w; \
                    d->dwHeight = h; \
                    d->lPitch = pitch; \
                    d->lpSurface = (uint32_t)(uintptr_t)((uint8_t *)shadow + \
                                    (size_t)r.top * (size_t)pitch + (size_t)r.left * 2u); \
                    ddck_write_r5g6b5_pf(&d->ddpfPixelFormat); \
                    ddck_lock(); \
                    idx = ddck_find_surface_idx_locked(self); \
                    if (idx >= 0) { \
                        g_ddck_surfaces[idx].lock_pending = 1; \
                        g_ddck_surfaces[idx].lock_readonly = ((flags & DDCK_DDLOCK_READONLY) != 0u); \
                    } \
                    ddck_unlock(); \
                    { char b[160]; snprintf(b, sizeof(b), "CK-COMPAT DDS%u::Lock ok surf=%p %lux%lu pitch=%lu shadow=%p", (unsigned)(VER), self, (unsigned long)w, (unsigned long)h, (unsigned long)pitch, (void *)shadow); ddck_trace_step(b); } \
                    return S_OK; \
                } \
            } \
        } \
        return orig ? orig(self, rect, desc_raw, flags, event) : E_FAIL; \
    } \
    static HRESULT WINAPI hook_ddck_DDS##VER##_SetColorKey(void *self, DWORD flags, DWORD *ck) { \
        PFN_DDCK_Surf_SetColorKey orig = (PFN_DDCK_Surf_SetColorKey)g_ddck_orig_DDS##VER##_SetColorKey; \
        if ((flags & DDCK_DDCKEY_SRCBLT) && \
            InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) { \
            void *root = NULL; \
            int idx; \
            void *to_upload[DDCK_MAX_MIP_WALK]; \
            size_t n_upload = 0, i; \
            int has_ck = (ck != NULL); \
            uint16_t low = ck ? (uint16_t)ck[0] : 0u; \
            uint16_t high = ck ? (uint16_t)ck[1] : 0u; \
            ddck_lock(); \
            idx = ddck_find_surface_idx_locked(self); \
            if (idx >= 0) { \
                root = g_ddck_surfaces[idx].root_surf; \
                for (i = 0; i < DDCK_MAX_SURFACES; i++) { \
                    if (g_ddck_surfaces[i].in_use && g_ddck_surfaces[i].root_surf == root) { \
                        g_ddck_surfaces[i].has_ck = has_ck; \
                        g_ddck_surfaces[i].ck_low = low; \
                        g_ddck_surfaces[i].ck_high = high; \
                        if (g_ddck_surfaces[i].shadow && n_upload < DDCK_MAX_MIP_WALK) { \
                            to_upload[n_upload++] = g_ddck_surfaces[i].surf; \
                        } \
                    } \
                } \
            } \
            ddck_unlock(); \
            if (idx < 0) { ddck_trace_nonck_once(9u, "SetColorKey", self); } \
            if (idx >= 0) { \
                { char b[144]; snprintf(b, sizeof(b), "CK-COMPAT DDS%u::SetCK surf=%p has=%d(0x%X..0x%X) n=%lu", (unsigned)(VER), self, has_ck, (unsigned)low, (unsigned)high, (unsigned long)n_upload); ddck_trace_step(b); } \
                for (i = 0; i < n_upload; i++) { \
                    ddck_upload_shadow(to_upload[i], \
                                       (PFN_DDCK_Surf_Lock)g_ddck_orig_DDS##VER##_Lock, \
                                       (PFN_DDCK_Surf_Unlock)g_ddck_orig_DDS##VER##_Unlock, \
                                       "setck"); \
                } \
                return S_OK; \
            } \
        } \
        return orig ? orig(self, flags, ck) : E_FAIL; \
    } \
    static HRESULT WINAPI hook_ddck_DDS##VER##_Unlock(void *self, RECT *rect) { \
        PFN_DDCK_Surf_Unlock orig = (PFN_DDCK_Surf_Unlock)g_ddck_orig_DDS##VER##_Unlock; \
        if (InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) { \
            int idx, pending = 0, ro = 0; \
            ddck_lock(); \
            idx = ddck_find_surface_idx_locked(self); \
            if (idx >= 0 && g_ddck_surfaces[idx].lock_pending) { \
                pending = 1; \
                ro = g_ddck_surfaces[idx].lock_readonly; \
                g_ddck_surfaces[idx].lock_pending = 0; \
                g_ddck_surfaces[idx].lock_readonly = 0; \
            } \
            ddck_unlock(); \
            if (idx < 0) { ddck_trace_nonck_once(10u, "Unlock", self); } \
            else { char b[128]; snprintf(b, sizeof(b), "CK-COMPAT DDS%u::Unlock surf=%p pending=%d ro=%d", (unsigned)(VER), self, pending, ro); ddck_trace_step(b); } \
            if (pending) { \
                if (!ro) { \
                    return ddck_upload_shadow(self, \
                                              (PFN_DDCK_Surf_Lock)g_ddck_orig_DDS##VER##_Lock, \
                                              orig, "unlock"); \
                } \
                return S_OK; \
            } \
        } \
        return orig ? orig(self, rect) : E_FAIL; \
    }

DEFINE_DDCK_DDS_HOOKS(4)
DEFINE_DDCK_DDS_HOOKS(7)

#define DDCK_PATCH_DDS(VER, OBJ) do { \
    y2kbox_patch_vtable_slot((OBJ), 0,  (void *)hook_ddck_DDS##VER##_QI,          &g_ddck_orig_DDS##VER##_QI); \
    y2kbox_patch_vtable_slot((OBJ), 2,  (void *)hook_ddck_DDS##VER##_Release,     &g_ddck_orig_DDS##VER##_Release); \
    y2kbox_patch_vtable_slot((OBJ), 5,  (void *)hook_ddck_DDS##VER##_Blt,         &g_ddck_orig_DDS##VER##_Blt); \
    y2kbox_patch_vtable_slot((OBJ), 7,  (void *)hook_ddck_DDS##VER##_BltFast,     &g_ddck_orig_DDS##VER##_BltFast); \
    y2kbox_patch_vtable_slot((OBJ), 9,  (void *)hook_ddck_DDS##VER##_EnumAttached, &g_ddck_orig_DDS##VER##_EnumAttached); \
    y2kbox_patch_vtable_slot((OBJ), 12, (void *)hook_ddck_DDS##VER##_GetAttached, &g_ddck_orig_DDS##VER##_GetAttached); \
    y2kbox_patch_vtable_slot((OBJ), 16, (void *)hook_ddck_DDS##VER##_GetColorKey, &g_ddck_orig_DDS##VER##_GetColorKey); \
    y2kbox_patch_vtable_slot((OBJ), 21, (void *)hook_ddck_DDS##VER##_GetPF,       &g_ddck_orig_DDS##VER##_GetPF); \
    y2kbox_patch_vtable_slot((OBJ), 22, (void *)hook_ddck_DDS##VER##_GetDesc,     &g_ddck_orig_DDS##VER##_GetDesc); \
    y2kbox_patch_vtable_slot((OBJ), 25, (void *)hook_ddck_DDS##VER##_Lock,        &g_ddck_orig_DDS##VER##_Lock); \
    y2kbox_patch_vtable_slot((OBJ), 29, (void *)hook_ddck_DDS##VER##_SetColorKey, &g_ddck_orig_DDS##VER##_SetColorKey); \
    y2kbox_patch_vtable_slot((OBJ), 32, (void *)hook_ddck_DDS##VER##_Unlock,      &g_ddck_orig_DDS##VER##_Unlock); \
} while (0)

static void ddck_patch_surface_vtable(void *surf, unsigned surf_ver)
{
    if (!surf) {
        return;
    }
    if (surf_ver == 7u) {
        DDCK_PATCH_DDS(7, surf);
    } else {
        DDCK_PATCH_DDS(4, surf);
    }
}

/* ---- Direct3DDevice3 color-key alpha-test emulation ---- */

static int ddck_should_force_locked(const DDCKDeviceState *st)
{
    return st->ck_bound && (!st->has_app_ck || st->app_ck != 0u);
}

static void ddck_apply_forced_state(void *dev, DDCKDeviceState *snap)
{
    PFN_DDCK_Dev3_SetRS set_rs = (PFN_DDCK_Dev3_SetRS)g_ddck_orig_Dev3_SetRS;
    PFN_DDCK_Dev3_SetTSS set_tss = (PFN_DDCK_Dev3_SetTSS)g_ddck_orig_Dev3_SetTSS;
    if (set_rs) {
        set_rs(dev, DDCK_D3DRS_ALPHATESTENABLE, 1u);
        set_rs(dev, DDCK_D3DRS_ALPHAREF, DDCK_ALPHAREF_CUTOUT);
        set_rs(dev, DDCK_D3DRS_ALPHAFUNC, DDCK_D3DCMP_GREATER);
    }
    if (set_tss) {
        set_tss(dev, 0u, DDCK_D3DTSS_ALPHAOP, DDCK_D3DTOP_SELECTARG1);
        set_tss(dev, 0u, DDCK_D3DTSS_ALPHAARG1, DDCK_D3DTA_TEXTURE);
    }
    (void)snap;
}

static void ddck_restore_app_state(void *dev, const DDCKDeviceState *snap)
{
    PFN_DDCK_Dev3_SetRS set_rs = (PFN_DDCK_Dev3_SetRS)g_ddck_orig_Dev3_SetRS;
    PFN_DDCK_Dev3_SetTSS set_tss = (PFN_DDCK_Dev3_SetTSS)g_ddck_orig_Dev3_SetTSS;
    if (set_rs) {
        set_rs(dev, DDCK_D3DRS_ALPHATESTENABLE, snap->has_app_at ? snap->app_at : 0u);
        set_rs(dev, DDCK_D3DRS_ALPHAREF, snap->has_app_aref ? snap->app_aref : 0u);
        set_rs(dev, DDCK_D3DRS_ALPHAFUNC, snap->has_app_afnc ? snap->app_afnc : DDCK_D3DCMP_ALWAYS);
    }
    if (set_tss) {
        if (snap->has_app_aop) {
            set_tss(dev, 0u, DDCK_D3DTSS_ALPHAOP, snap->app_aop);
        }
        if (snap->has_app_aa1) {
            set_tss(dev, 0u, DDCK_D3DTSS_ALPHAARG1, snap->app_aa1);
        }
    }
}

static void ddck_capture_missing_device_state(void *dev)
{
    DDCKDeviceState snap;
    int need = 0;
    DWORD val = 0;
    DWORD got_at = 0, got_aref = 0, got_afnc = 0, got_aop = 0, got_aa1 = 0;
    int has_got_at = 0, has_got_aref = 0, has_got_afnc = 0;
    int has_got_aop = 0, has_got_aa1 = 0;

    ddck_lock();
    {
        DDCKDeviceState *st = ddck_get_or_create_device_locked(dev);
        if (st && !st->state_saved) {
            snap = *st;
            need = 1;
        }
    }
    ddck_unlock();

    if (!need) {
        return;
    }
    if (snap.orig_get_rs) {
        if (!snap.has_app_at && SUCCEEDED(snap.orig_get_rs(dev, DDCK_D3DRS_ALPHATESTENABLE, &val))) {
            got_at = val; has_got_at = 1;
        }
        if (!snap.has_app_aref && SUCCEEDED(snap.orig_get_rs(dev, DDCK_D3DRS_ALPHAREF, &val))) {
            got_aref = val; has_got_aref = 1;
        }
        if (!snap.has_app_afnc && SUCCEEDED(snap.orig_get_rs(dev, DDCK_D3DRS_ALPHAFUNC, &val))) {
            got_afnc = val; has_got_afnc = 1;
        }
        /* Track COLORKEYENABLE only from explicit SetRenderState(41) calls. */
    }
    if (snap.orig_get_tss) {
        if (!snap.has_app_aop && SUCCEEDED(snap.orig_get_tss(dev, 0u, DDCK_D3DTSS_ALPHAOP, &val))) {
            got_aop = val; has_got_aop = 1;
        }
        if (!snap.has_app_aa1 && SUCCEEDED(snap.orig_get_tss(dev, 0u, DDCK_D3DTSS_ALPHAARG1, &val))) {
            got_aa1 = val; has_got_aa1 = 1;
        }
    }

    ddck_lock();
    {
        DDCKDeviceState *st = ddck_get_or_create_device_locked(dev);
        if (st && !st->state_saved) {
            if (!st->has_app_at && has_got_at) { st->has_app_at = 1; st->app_at = got_at; }
            if (!st->has_app_aref && has_got_aref) { st->has_app_aref = 1; st->app_aref = got_aref; }
            if (!st->has_app_afnc && has_got_afnc) { st->has_app_afnc = 1; st->app_afnc = got_afnc; }
            if (!st->has_app_aop && has_got_aop) { st->has_app_aop = 1; st->app_aop = got_aop; }
            if (!st->has_app_aa1 && has_got_aa1) { st->has_app_aa1 = 1; st->app_aa1 = got_aa1; }
            st->state_saved = 1;
        }
    }
    ddck_unlock();
}

static HRESULT WINAPI hook_ddck_Dev3_SetRS(void *self, DWORD state, DWORD val)
{
    PFN_DDCK_Dev3_SetRS orig = (PFN_DDCK_Dev3_SetRS)g_ddck_orig_Dev3_SetRS;
    if (InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0 &&
        (state == DDCK_D3DRS_ALPHATESTENABLE ||
         state == DDCK_D3DRS_ALPHAREF ||
         state == DDCK_D3DRS_ALPHAFUNC ||
         state == DDCK_D3DRS_COLORKEYENABLE)) {
        int absorb = 0;
        int do_force = 0;
        int do_restore = 0;
        DDCKDeviceState snap;
        memset(&snap, 0, sizeof(snap));

        ddck_lock();
        {
            DDCKDeviceState *st = ddck_get_or_create_device_locked(self);
            if (st) {
                if (state == DDCK_D3DRS_ALPHATESTENABLE) {
                    st->has_app_at = 1; st->app_at = val;
                    absorb = st->forced_on;
                } else if (state == DDCK_D3DRS_ALPHAREF) {
                    st->has_app_aref = 1; st->app_aref = val;
                    absorb = st->forced_on;
                } else if (state == DDCK_D3DRS_ALPHAFUNC) {
                    st->has_app_afnc = 1; st->app_afnc = val;
                    absorb = st->forced_on;
                } else if (state == DDCK_D3DRS_COLORKEYENABLE) {
                    int want;
                    st->has_app_ck = 1; st->app_ck = val;
                    want = ddck_should_force_locked(st);
                    if (want && !st->forced_on) {
                        st->forced_on = 1;
                        do_force = 1;
                        snap = *st;
                    } else if (!want && st->forced_on) {
                        st->forced_on = 0;
                        do_restore = 1;
                        snap = *st;
                    }
                }
            }
        }
        ddck_unlock();

        if (state == DDCK_D3DRS_COLORKEYENABLE) {
            HRESULT hr = orig ? orig(self, state, val) : E_FAIL;
            if (do_force) {
                ddck_apply_forced_state(self, &snap);
            } else if (do_restore) {
                ddck_restore_app_state(self, &snap);
            }
            return hr;
        }
        if (absorb) {
            return S_OK;
        }
    }
    return orig ? orig(self, state, val) : E_FAIL;
}

static HRESULT WINAPI hook_ddck_Dev3_SetTSS(void *self, DWORD stage, DWORD type, DWORD val)
{
    PFN_DDCK_Dev3_SetTSS orig = (PFN_DDCK_Dev3_SetTSS)g_ddck_orig_Dev3_SetTSS;
    if (stage == 0u &&
        (type == DDCK_D3DTSS_ALPHAOP || type == DDCK_D3DTSS_ALPHAARG1) &&
        InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) {
        int absorb = 0;
        ddck_lock();
        {
            DDCKDeviceState *st = ddck_get_or_create_device_locked(self);
            if (st) {
                if (type == DDCK_D3DTSS_ALPHAOP) {
                    st->has_app_aop = 1; st->app_aop = val;
                } else {
                    st->has_app_aa1 = 1; st->app_aa1 = val;
                }
                absorb = st->forced_on;
            }
        }
        ddck_unlock();
        if (absorb) {
            return S_OK;
        }
    }
    return orig ? orig(self, stage, type, val) : E_FAIL;
}

static HRESULT WINAPI hook_ddck_Dev3_SetTexture(void *self, DWORD stage, void *tex)
{
    PFN_DDCK_Dev3_SetTexture orig = (PFN_DDCK_Dev3_SetTexture)g_ddck_orig_Dev3_SetTexture;
    HRESULT hr = orig ? orig(self, stage, tex) : E_FAIL;

    if (SUCCEEDED(hr) && stage == 0u &&
        InterlockedCompareExchange(&g_ddck_active_count, 0, 0) != 0) {
        int is_ck = 0;
        int need_capture = 0;
        int do_force = 0;
        int do_restore = 0;
        DDCKDeviceState snap;
        memset(&snap, 0, sizeof(snap));

        ddck_lock();
        if (tex && ddck_find_alias_idx_locked(tex) >= 0) {
            is_ck = 1;
        }
        {
            DDCKDeviceState *st = ddck_get_or_create_device_locked(self);
            if (st && is_ck && !st->state_saved) {
                need_capture = 1;
            }
        }
        ddck_unlock();

        if (need_capture) {
            ddck_capture_missing_device_state(self);
        }

        ddck_lock();
        {
            DDCKDeviceState *st = ddck_get_or_create_device_locked(self);
            if (st) {
                int want;
                st->ck_bound = is_ck;
                want = ddck_should_force_locked(st);
                if (want && !st->forced_on) {
                    st->forced_on = 1;
                    do_force = 1;
                    snap = *st;
                    g_ddck_stats.ck_binds++;
                } else if (!want && st->forced_on) {
                    st->forced_on = 0;
                    do_restore = 1;
                    snap = *st;
                    g_ddck_stats.ck_unbinds++;
                }
            }
        }
        ddck_unlock();

        if (do_force) {
            ddck_apply_forced_state(self, &snap);
            if (y2kbox_d3d9_trace_enabled() &&
                (unsigned long)InterlockedIncrement(&g_ddck_log_bind) <= DDCK_TRACE_LIMIT) {
                char buf[160];
                snprintf(buf, sizeof(buf),
                         "CK-COMPAT SetTexture bind dev=%p tex=%p ck_rs=%d(%lu) -> alpha-test ON",
                         self, tex, snap.has_app_ck, (unsigned long)snap.app_ck);
                y2kbox_d3d9_trace_write(buf);
            }
        } else if (do_restore) {
            ddck_restore_app_state(self, &snap);
            if (y2kbox_d3d9_trace_enabled() &&
                (unsigned long)InterlockedIncrement(&g_ddck_log_bind) <= DDCK_TRACE_LIMIT) {
                char buf[160];
                snprintf(buf, sizeof(buf),
                         "CK-COMPAT SetTexture unbind dev=%p tex=%p -> alpha-test restored(at=%lu)",
                         self, tex, (unsigned long)(snap.has_app_at ? snap.app_at : 0u));
                y2kbox_d3d9_trace_write(buf);
            }
        }
    }
    return hr;
}

static void ddck_patch_d3d3_device_vtable(void *dev)
{
    PFN_DDCK_Dev3_GetRS get_rs;
    PFN_DDCK_Dev3_GetTSS get_tss;
    if (!dev) {
        return;
    }
    get_rs = (PFN_DDCK_Dev3_GetRS)ddck_vtable_slot(dev, 21);
    get_tss = (PFN_DDCK_Dev3_GetTSS)ddck_vtable_slot(dev, 39);

    ddck_lock();
    {
        DDCKDeviceState *st = ddck_get_or_create_device_locked(dev);
        if (st) {
            memset(st, 0, sizeof(*st));
            st->in_use = 1;
            st->dev = dev;
            st->orig_get_rs = get_rs;
            st->orig_get_tss = get_tss;
        }
    }
    ddck_unlock();

    y2kbox_patch_vtable_slot(dev, 22, (void *)hook_ddck_Dev3_SetRS, &g_ddck_orig_Dev3_SetRS);
    y2kbox_patch_vtable_slot(dev, 38, (void *)hook_ddck_Dev3_SetTexture, &g_ddck_orig_Dev3_SetTexture);
    y2kbox_patch_vtable_slot(dev, 40, (void *)hook_ddck_Dev3_SetTSS, &g_ddck_orig_Dev3_SetTSS);
}

static HRESULT WINAPI hook_ddck_D3D3_CreateDevice(
    void *self, const GUID *rclsid, void *surf, void **out_dev, void *outer)
{
    PFN_DDCK_CreateDevice orig = (PFN_DDCK_CreateDevice)g_ddck_orig_D3D3_CreateDevice;
    HRESULT hr = orig ? orig(self, rclsid, surf, out_dev, outer) : E_FAIL;
    if (SUCCEEDED(hr) && out_dev && *out_dev) {
        ddck_patch_d3d3_device_vtable(*out_dev);
    }
    return hr;
}

static void ddck_patch_d3d3_vtable(void *d3d3)
{
    if (!d3d3) {
        return;
    }
    y2kbox_patch_vtable_slot(d3d3, 8, (void *)hook_ddck_D3D3_CreateDevice,
                             &g_ddck_orig_D3D3_CreateDevice);
}

/* ---- DirectDraw 1/2/4/7 hooks ---- */

static HRESULT ddck_handle_create_surface(unsigned dd_ver, void *self,
                                          void *desc_raw, void **out_surf,
                                          void *outer,
                                          PFN_DDCK_CreateSurface orig_create)
{
    if (!orig_create) {
        return E_FAIL;
    }
    if (ddck_is_eligible_desc(dd_ver, desc_raw)) {
        const DDCK_DDSURFACEDESC2 *orig_desc = (const DDCK_DDSURFACEDESC2 *)desc_raw;
        DDCK_DDSURFACEDESC2 mod_desc = *orig_desc;
        uint16_t ck_low = (uint16_t)orig_desc->base.ddckCKSrcBlt[0];
        uint16_t ck_high = (uint16_t)orig_desc->base.ddckCKSrcBlt[1];
        HRESULT hr;

        mod_desc.base.dwFlags &= ~DDCK_DDSD_CKSRCBLT;
        mod_desc.base.ddckCKSrcBlt[0] = 0u;
        mod_desc.base.ddckCKSrcBlt[1] = 0u;
        mod_desc.base.ddpfPixelFormat.dwFlags = DDCK_DDPF_RGB | DDCK_DDPF_ALPHAPIXELS;
        mod_desc.base.ddpfPixelFormat.dwFourCC = 0u;
        mod_desc.base.ddpfPixelFormat.dwBitCount = 16u;
        mod_desc.base.ddpfPixelFormat.dwRBitMask = 0x7C00ul;
        mod_desc.base.ddpfPixelFormat.dwGBitMask = 0x03E0ul;
        mod_desc.base.ddpfPixelFormat.dwBBitMask = 0x001Ful;
        mod_desc.base.ddpfPixelFormat.dwABitMask = 0x8000ul;

        hr = orig_create(self, &mod_desc, out_surf, outer);
        if (SUCCEEDED(hr) && out_surf && *out_surf) {
            ddck_register_surface(*out_surf, *out_surf, dd_ver,
                                  orig_desc->base.dwWidth,
                                  orig_desc->base.dwHeight,
                                  1, ck_low, ck_high, 0);
            ddck_patch_surface_vtable(*out_surf, dd_ver);
            if (y2kbox_d3d9_trace_enabled() &&
                (unsigned long)InterlockedIncrement(&g_ddck_log_create) <= DDCK_TRACE_LIMIT) {
                char buf[192];
                snprintf(buf, sizeof(buf),
                         "CK-COMPAT DD%u::CreateSurface R5G6B5+CK->A1R5G5B5 %lux%lu mips=%lu ck=0x%X..0x%X surf=%p",
                         dd_ver, (unsigned long)orig_desc->base.dwWidth,
                         (unsigned long)orig_desc->base.dwHeight,
                         (unsigned long)orig_desc->base.dwMipMapCount,
                         (unsigned)ck_low, (unsigned)ck_high, *out_surf);
                y2kbox_d3d9_trace_write(buf);
            }
            return hr;
        }
        ddck_lock();
        g_ddck_stats.surfaces_fallback++;
        ddck_unlock();
    }
    {
        HRESULT hr = orig_create(self, desc_raw, out_surf, outer);
        if (SUCCEEDED(hr) && out_surf && *out_surf) {
            ddck_forget_stale_surface(*out_surf);
        }
        return hr;
    }
}

static void ddck_patch_dd_vtable(void *dd_obj, unsigned dd_ver);

#define DEFINE_DDCK_DD_QI(VER) \
    static HRESULT WINAPI hook_ddck_DD##VER##_QI(void *s, const GUID *r, void **p) { \
        PFN_DDCK_QI orig = (PFN_DDCK_QI)g_ddck_orig_DD##VER##_QI; \
        HRESULT hr = orig ? orig(s, r, p) : E_FAIL; \
        if (SUCCEEDED(hr) && p && *p) { \
            if (ddck_guid_eq(r, &DDCK_IID_IDirectDraw4)) { \
                ddck_patch_dd_vtable(*p, 4u); \
            } else if (ddck_guid_eq(r, &DDCK_IID_IDirectDraw7)) { \
                ddck_patch_dd_vtable(*p, 7u); \
            } else if (ddck_guid_eq(r, &DDCK_IID_IDirect3D3)) { \
                ddck_patch_d3d3_vtable(*p); \
            } \
        } \
        return hr; \
    }

DEFINE_DDCK_DD_QI(1)
DEFINE_DDCK_DD_QI(2)
DEFINE_DDCK_DD_QI(4)
DEFINE_DDCK_DD_QI(7)

static HRESULT WINAPI hook_ddck_DD4_CreateSurface(
    void *s, void *d, void **o, void *u)
{
    return ddck_handle_create_surface(4u, s, d, o, u,
                                      (PFN_DDCK_CreateSurface)g_ddck_orig_DD4_CreateSurface);
}

static HRESULT WINAPI hook_ddck_DD7_CreateSurface(
    void *s, void *d, void **o, void *u)
{
    return ddck_handle_create_surface(7u, s, d, o, u,
                                      (PFN_DDCK_CreateSurface)g_ddck_orig_DD7_CreateSurface);
}

static void ddck_patch_dd_vtable(void *dd_obj, unsigned dd_ver)
{
    if (!dd_obj) {
        return;
    }
    if (dd_ver == 7u) {
        y2kbox_patch_vtable_slot(dd_obj, 0, (void *)hook_ddck_DD7_QI, &g_ddck_orig_DD7_QI);
        y2kbox_patch_vtable_slot(dd_obj, 6, (void *)hook_ddck_DD7_CreateSurface, &g_ddck_orig_DD7_CreateSurface);
    } else if (dd_ver == 4u) {
        y2kbox_patch_vtable_slot(dd_obj, 0, (void *)hook_ddck_DD4_QI, &g_ddck_orig_DD4_QI);
        y2kbox_patch_vtable_slot(dd_obj, 6, (void *)hook_ddck_DD4_CreateSurface, &g_ddck_orig_DD4_CreateSurface);
    } else if (dd_ver == 2u) {
        y2kbox_patch_vtable_slot(dd_obj, 0, (void *)hook_ddck_DD2_QI, &g_ddck_orig_DD2_QI);
    } else {
        y2kbox_patch_vtable_slot(dd_obj, 0, (void *)hook_ddck_DD1_QI, &g_ddck_orig_DD1_QI);
    }
}

void y2kbox_ddraw_ck_compat_attach(void *dd_obj, unsigned dd_ver,
                                   Y2KDDrawIsVMwareHalFn is_vmware_hal_fn)
{
    if (!dd_obj) {
        return;
    }
    if (is_vmware_hal_fn && !is_vmware_hal_fn(dd_obj, dd_ver)) {
        return;
    }
    ddck_patch_dd_vtable(dd_obj, dd_ver);
}

void y2kbox_ddraw_ck_compat_get_stats(Y2KDDrawCkCompatStats *out)
{
    if (!out) {
        return;
    }
    ddck_lock();
    *out = g_ddck_stats;
    ddck_unlock();
}
