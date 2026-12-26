/*
 * DirectDraw 8-bpp (SVGA3D_P8) compatibility shim for VMware Tools 10.0.12
 * (vmx_fb.dll) under Y2KBox.
 *
 * Uses only inbox Windows XP kernel32.dll + msvcrt.dll APIs.
 */
#include "y2kbox_ddraw_p8_compat.h"
#include "y2kbox_d3d9_trace.h"
#include <stdio.h>
#include <string.h>

/* DirectDraw / DirectDrawSurface interface GUIDs (canonical XP ddraw.h). */
static const GUID DDP8_IID_IDirectDraw = {
    0x6C14DB80u, 0xA733u, 0x11CEu,
    { 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 }
};
static const GUID DDP8_IID_IDirectDraw2 = {
    0xB3A6F3E0u, 0x2B43u, 0x11CFu,
    { 0xA2, 0xDE, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56 }
};
static const GUID DDP8_IID_IDirectDraw4 = {
    0x9C59509Au, 0x39BDu, 0x11D1u,
    { 0x8C, 0x4A, 0x00, 0xC0, 0x4F, 0xD9, 0x30, 0xC5 }
};
static const GUID DDP8_IID_IDirectDraw7 = {
    0x15E65EC0u, 0x3B9Cu, 0x11D2u,
    { 0xB9, 0x2F, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B }
};

static const GUID DDP8_IID_IDirectDrawSurface = {
    0x6C14DB81u, 0xA733u, 0x11CEu,
    { 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 }
};
static const GUID DDP8_IID_IDirectDrawSurface2 = {
    0x57805885u, 0x6EECu, 0x11CFu,
    { 0x94, 0x41, 0xA8, 0x23, 0x03, 0xC1, 0x0E, 0x27 }
};
static const GUID DDP8_IID_IDirectDrawSurface3 = {
    0xDA044E00u, 0x69B2u, 0x11D0u,
    { 0xA1, 0xD5, 0x00, 0xAA, 0x00, 0xB8, 0xDF, 0xBB }
};
static const GUID DDP8_IID_IDirectDrawSurface4 = {
    0x0B2B8630u, 0xAD35u, 0x11D0u,
    { 0x8E, 0xA6, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B }
};
static const GUID DDP8_IID_IDirectDrawSurface7 = {
    0x06675A80u, 0x3B9Bu, 0x11D2u,
    { 0xB9, 0x2F, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B }
};

/* Canonical DirectDraw flags, caps, and error codes (ddraw.h). */
#define DDP8_DDSD_CAPS              0x00000001ul
#define DDP8_DDSD_HEIGHT            0x00000002ul
#define DDP8_DDSD_WIDTH             0x00000004ul
#define DDP8_DDSD_BACKBUFFERCOUNT   0x00000020ul
#define DDP8_DDSD_LPSURFACE         0x00000800ul
#define DDP8_DDSD_PIXELFORMAT       0x00001000ul

#define DDP8_DDSCAPS_BACKBUFFER     0x00000004ul
#define DDP8_DDSCAPS_COMPLEX        0x00000008ul
#define DDP8_DDSCAPS_FLIP           0x00000010ul
#define DDP8_DDSCAPS_OFFSCREENPLAIN 0x00000040ul
#define DDP8_DDSCAPS_OVERLAY        0x00000080ul
#define DDP8_DDSCAPS_PRIMARYSURFACE 0x00000200ul
#define DDP8_DDSCAPS_SYSTEMMEMORY   0x00000800ul
#define DDP8_DDSCAPS_TEXTURE        0x00001000ul
#define DDP8_DDSCAPS_3DDEVICE       0x00002000ul
#define DDP8_DDSCAPS_VIDEOMEMORY    0x00004000ul
#define DDP8_DDSCAPS_ZBUFFER        0x00020000ul
#define DDP8_DDSCAPS_MIPMAP         0x00400000ul
#define DDP8_DDSCAPS_EXECUTEBUFFER  0x00800000ul
#define DDP8_DDSCAPS_LOCALVIDMEM    0x10000000ul
#define DDP8_DDSCAPS_NONLOCALVIDMEM 0x20000000ul

#define DDP8_DDPF_PALETTEINDEXED8   0x00000020ul
#define DDP8_DDPF_RGB               0x00000040ul

#define DDP8_DDBLT_WAIT             0x01000000ul
#define DDP8_DDLOCK_WAIT            0x00000001ul
#define DDP8_DDLOCK_READONLY        0x00000010ul
#define DDP8_DDLOCK_WRITEONLY       0x00000020ul

#define DDP8_DDFLIP_NOVSYNC         0x00000008ul
#define DDP8_DDFLIP_DONOTWAIT       0x08000000ul

#define DDP8_DDERR_SURFACELOST      ((HRESULT)0x887601C2l)

#define DDP8_MAX_CHAINS             4u
#define DDP8_MAX_BACKBUFFERS        3u
#define DDP8_MAX_ALIASES            8u
#define DDP8_OFFSCREEN_TRACE_LIMIT  16u

/* Minimal 32-bit x86 DirectDraw ABI structs (matches ddraw.h). */
#pragma pack(push, 4)
typedef struct {
    DWORD dwSize;
    DWORD dwFlags;
    DWORD dwFourCC;
    DWORD dwBitCount;
    DWORD dwRBitMask;
    DWORD dwGBitMask;
    DWORD dwBBitMask;
    DWORD dwABitMask;
} DDP8_DDPIXELFORMAT;

typedef struct {
    DWORD dwSize;
    DWORD dwFlags;
    DWORD dwHeight;
    DWORD dwWidth;
    DWORD lPitch;
    DWORD dwBackBufferCount;
    DWORD dwMipMapCount;
    DWORD dwAlphaBitDepth;
    DWORD dwReserved;
    uint32_t lpSurface;
    DWORD ddckCKDestOverlay[2];
    DWORD ddckCKDestBlt[2];
    DWORD ddckCKSrcOverlay[2];
    DWORD ddckCKSrcBlt[2];
    DDP8_DDPIXELFORMAT ddpfPixelFormat;
    DWORD dwCaps;
} DDP8_DDSURFACEDESC;

typedef struct {
    DDP8_DDSURFACEDESC base;
    DWORD dwCaps2;
    DWORD dwCaps3;
    DWORD dwCaps4;
    DWORD dwTextureStage;
} DDP8_DDSURFACEDESC2;
#pragma pack(pop)

typedef char ddp8_check_ddpf_size[(sizeof(DDP8_DDPIXELFORMAT) == 32) ? 1 : -1];
typedef char ddp8_check_ddsd_size[(sizeof(DDP8_DDSURFACEDESC) == 108) ? 1 : -1];
typedef char ddp8_check_ddsd2_size[(sizeof(DDP8_DDSURFACEDESC2) == 124) ? 1 : -1];

/* COM method function pointer typedefs. */
typedef HRESULT (WINAPI *PFN_DDP8_QI)(void *, const GUID *, void **);
typedef ULONG   (WINAPI *PFN_DDP8_AddRef)(void *);
typedef ULONG   (WINAPI *PFN_DDP8_Release)(void *);
typedef HRESULT (WINAPI *PFN_DDP8_CreateSurface)(void *, void *, void **, void *);
typedef HRESULT (WINAPI *PFN_DDP8_GetDisplayMode)(void *, void *);
typedef HRESULT (WINAPI *PFN_DDP8_RestoreDisplayMode)(void *);
typedef HRESULT (WINAPI *PFN_DDP8_DD1_SetDisplayMode)(void *, DWORD, DWORD, DWORD);
typedef HRESULT (WINAPI *PFN_DDP8_DDN_SetDisplayMode)(void *, DWORD, DWORD, DWORD, DWORD, DWORD);

typedef HRESULT (WINAPI *PFN_DDP8_Surf_Blt)(void *, RECT *, void *, RECT *, DWORD, void *);
typedef HRESULT (WINAPI *PFN_DDP8_Surf_Flip)(void *, void *, DWORD);
typedef HRESULT (WINAPI *PFN_DDP8_Surf_GetAttached)(void *, DWORD *, void **);
typedef HRESULT (WINAPI *PFN_DDP8_Surf_GetCaps)(void *, DWORD *);
typedef HRESULT (WINAPI *PFN_DDP8_Surf_GetFlipStatus)(void *, DWORD);
typedef HRESULT (WINAPI *PFN_DDP8_Surf_GetSurfaceDesc)(void *, void *);
typedef HRESULT (WINAPI *PFN_DDP8_Surf_Lock)(void *, RECT *, void *, DWORD, HANDLE);
typedef HRESULT (WINAPI *PFN_DDP8_Surf_Restore)(void *);
typedef HRESULT (WINAPI *PFN_DDP8_Surf_SetPalette)(void *, void *);
typedef HRESULT (WINAPI *PFN_DDP8_Surf_Unlock)(void *, void *);

typedef struct {
    void *iface;
    unsigned surf_ver;
    int bb_index; /* -1 for primary alias, 0..bb_count-1 for backbuffer alias */
} DDP8Alias;

typedef struct {
    int in_use;
    unsigned pri_ver;
    unsigned bb_ver;
    int live_primary_ifaces;
    DWORD width;
    DWORD height;
    DWORD orig_caps;
    DWORD orig_bb_count;
    void *primary;
    unsigned bb_count;
    void *bb[DDP8_MAX_BACKBUFFERS];
    PFN_DDP8_Surf_Blt orig_pri_blt;
    PFN_DDP8_Surf_Lock orig_pri_lock;
    PFN_DDP8_Surf_Unlock orig_pri_unlock;
    PFN_DDP8_Surf_Lock orig_bb_lock;
    PFN_DDP8_Surf_Unlock orig_bb_unlock;
    PFN_DDP8_Surf_Blt orig_bb_blt;
    PFN_DDP8_Release orig_bb_release;
    PFN_DDP8_Surf_Restore orig_bb_restore;
    PFN_DDP8_Surf_SetPalette orig_bb_set_palette;
    unsigned alias_count;
    DDP8Alias aliases[DDP8_MAX_ALIASES];
    int64_t next_flip_qpc;
    int64_t qpc_frame_interval;
} DDP8FlipChain;

static volatile LONG g_ddp8_lock = 0;
static volatile LONG g_ddp8_active_chains = 0;
static volatile LONG g_ddp8_offscreen_logged = 0;
static volatile LONG g_ddp8_internal_tid = 0;
static DWORD g_ddp8_mode_w = 0;
static DWORD g_ddp8_mode_h = 0;
static DWORD g_ddp8_mode_bpp = 0;
static DDP8FlipChain g_ddp8_chains[DDP8_MAX_CHAINS];
static Y2KDDrawP8CompatStats g_ddp8_stats;

static void ddp8_lock(void)
{
    while (InterlockedCompareExchange(&g_ddp8_lock, 1, 0) != 0) {
        Sleep(0);
    }
}

static void ddp8_unlock(void)
{
    InterlockedExchange(&g_ddp8_lock, 0);
}

static void ddp8_copy_bytes(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    size_t i;

    for (i = 0; i < n; i++) {
        d[i] = s[i];
    }
}

static int ddp8_guid_eq(const GUID *a, const GUID *b)
{
    return a && b && memcmp(a, b, sizeof(GUID)) == 0;
}

static unsigned ddp8_dd_iid_to_ver(const GUID *iid)
{
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDraw7)) {
        return 7u;
    }
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDraw4)) {
        return 4u;
    }
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDraw2)) {
        return 2u;
    }
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDraw)) {
        return 1u;
    }
    return 0u;
}

static unsigned ddp8_surf_iid_to_ver(const GUID *iid)
{
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDrawSurface7)) {
        return 7u;
    }
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDrawSurface4)) {
        return 4u;
    }
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDrawSurface3)) {
        return 3u;
    }
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDrawSurface2)) {
        return 2u;
    }
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDrawSurface)) {
        return 1u;
    }
    return 0u;
}

static const GUID *ddp8_surf_ver_to_iid(unsigned surf_ver)
{
    switch (surf_ver) {
    case 7u:
        return &DDP8_IID_IDirectDrawSurface7;
    case 4u:
        return &DDP8_IID_IDirectDrawSurface4;
    case 3u:
        return &DDP8_IID_IDirectDrawSurface3;
    case 2u:
        return &DDP8_IID_IDirectDrawSurface2;
    default:
        return &DDP8_IID_IDirectDrawSurface;
    }
}

static unsigned ddp8_dd_ver_to_surf_ver(unsigned dd_ver)
{
    if (dd_ver == 7u) {
        return 7u;
    }
    if (dd_ver == 4u) {
        return 4u;
    }
    return 1u;
}

static void *ddp8_vtable_slot(void *com_obj, size_t slot)
{
    void **vt;

    if (!com_obj) {
        return NULL;
    }
    vt = *(void ***)com_obj;
    return vt ? vt[slot] : NULL;
}

/* ---- Pure decision helpers (unit-tested directly) ---- */

static int ddp8_is_p8_pixel_format(const DDP8_DDPIXELFORMAT *pf)
{
    if (!pf) {
        return 0;
    }
    if ((pf->dwFlags & DDP8_DDPF_PALETTEINDEXED8) != 0) {
        return 1;
    }
    if ((pf->dwFlags & DDP8_DDPF_RGB) != 0 && pf->dwBitCount == 8u) {
        return 1;
    }
    return 0;
}

static int ddp8_desc_size_valid(const DDP8_DDSURFACEDESC *desc)
{
    return desc != NULL &&
           (desc->dwSize == sizeof(DDP8_DDSURFACEDESC) ||
            desc->dwSize == sizeof(DDP8_DDSURFACEDESC2));
}

static int ddp8_should_emulate_flip_primary(const DDP8_DDSURFACEDESC *desc,
                                            DWORD mode_bpp)
{
    DWORD caps;

    if (!ddp8_desc_size_valid(desc) || mode_bpp != 8u) {
        return 0;
    }
    if ((desc->dwFlags & (DDP8_DDSD_CAPS | DDP8_DDSD_BACKBUFFERCOUNT)) !=
        (DDP8_DDSD_CAPS | DDP8_DDSD_BACKBUFFERCOUNT)) {
        return 0;
    }
    if ((desc->dwFlags & DDP8_DDSD_LPSURFACE) != 0) {
        return 0;
    }
    if ((desc->dwFlags & DDP8_DDSD_PIXELFORMAT) != 0 &&
        !ddp8_is_p8_pixel_format(&desc->ddpfPixelFormat)) {
        return 0;
    }
    if (desc->dwBackBufferCount < 1u ||
        desc->dwBackBufferCount > DDP8_MAX_BACKBUFFERS) {
        return 0;
    }
    caps = desc->dwCaps;
    if ((caps & (DDP8_DDSCAPS_PRIMARYSURFACE | DDP8_DDSCAPS_FLIP)) !=
        (DDP8_DDSCAPS_PRIMARYSURFACE | DDP8_DDSCAPS_FLIP)) {
        return 0;
    }
    if ((caps & (DDP8_DDSCAPS_3DDEVICE | DDP8_DDSCAPS_OVERLAY |
                 DDP8_DDSCAPS_SYSTEMMEMORY)) != 0) {
        return 0;
    }
    return 1;
}

static int ddp8_should_steer_offscreen_sysmem(const DDP8_DDSURFACEDESC *desc,
                                              DWORD mode_bpp)
{
    static const DWORD forbidden_caps =
        DDP8_DDSCAPS_VIDEOMEMORY | DDP8_DDSCAPS_SYSTEMMEMORY |
        DDP8_DDSCAPS_LOCALVIDMEM | DDP8_DDSCAPS_NONLOCALVIDMEM |
        DDP8_DDSCAPS_PRIMARYSURFACE | DDP8_DDSCAPS_BACKBUFFER |
        DDP8_DDSCAPS_FLIP | DDP8_DDSCAPS_COMPLEX |
        DDP8_DDSCAPS_OVERLAY | DDP8_DDSCAPS_3DDEVICE |
        DDP8_DDSCAPS_TEXTURE | DDP8_DDSCAPS_ZBUFFER |
        DDP8_DDSCAPS_MIPMAP | DDP8_DDSCAPS_EXECUTEBUFFER;
    DWORD caps;

    if (!ddp8_desc_size_valid(desc)) {
        return 0;
    }
    if ((desc->dwFlags & (DDP8_DDSD_CAPS | DDP8_DDSD_WIDTH | DDP8_DDSD_HEIGHT)) !=
        (DDP8_DDSD_CAPS | DDP8_DDSD_WIDTH | DDP8_DDSD_HEIGHT)) {
        return 0;
    }
    if (desc->dwWidth == 0 || desc->dwHeight == 0 ||
        (desc->dwFlags & DDP8_DDSD_LPSURFACE) != 0) {
        return 0;
    }
    caps = desc->dwCaps;
    if ((caps & DDP8_DDSCAPS_OFFSCREENPLAIN) == 0 ||
        (caps & forbidden_caps) != 0) {
        return 0;
    }
    if ((desc->dwFlags & DDP8_DDSD_PIXELFORMAT) != 0) {
        return ddp8_is_p8_pixel_format(&desc->ddpfPixelFormat);
    }
    return mode_bpp == 8u;
}

static void ddp8_query_display_mode(void *dd_obj, unsigned dd_ver,
                                    DWORD *out_w, DWORD *out_h, DWORD *out_bpp)
{
    PFN_DDP8_GetDisplayMode fn =
        (PFN_DDP8_GetDisplayMode)ddp8_vtable_slot(dd_obj, 12);
    DDP8_DDSURFACEDESC2 dm;
    DWORD w = 0;
    DWORD h = 0;
    DWORD bpp = 0;

    if (fn) {
        memset(&dm, 0, sizeof(dm));
        dm.base.dwSize = (dd_ver >= 4u) ? sizeof(DDP8_DDSURFACEDESC2)
                                        : sizeof(DDP8_DDSURFACEDESC);
        if (SUCCEEDED(fn(dd_obj, &dm)) &&
            dm.base.dwWidth > 0 && dm.base.dwHeight > 0) {
            w = dm.base.dwWidth;
            h = dm.base.dwHeight;
            if (ddp8_is_p8_pixel_format(&dm.base.ddpfPixelFormat)) {
                bpp = 8u;
            } else {
                bpp = dm.base.ddpfPixelFormat.dwBitCount;
            }
        }
    }
    if (bpp == 0) {
        ddp8_lock();
        w = g_ddp8_mode_w;
        h = g_ddp8_mode_h;
        bpp = g_ddp8_mode_bpp;
        ddp8_unlock();
    }
    *out_w = w;
    *out_h = h;
    *out_bpp = bpp;
}

/* ---- Chain lookup & alias management (caller holds g_ddp8_lock) ---- */

static int ddp8_find_surface_locked(const void *surf, int *out_bb_index)
{
    unsigned i;
    unsigned j;

    if (!surf) {
        return -1;
    }
    for (i = 0; i < DDP8_MAX_CHAINS; i++) {
        const DDP8FlipChain *c = &g_ddp8_chains[i];
        if (!c->in_use) {
            continue;
        }
        if (c->primary == surf) {
            if (out_bb_index) {
                *out_bb_index = -1;
            }
            return (int)i;
        }
        for (j = 0; j < c->bb_count; j++) {
            if (c->bb[j] == surf) {
                if (out_bb_index) {
                    *out_bb_index = (int)j;
                }
                return (int)i;
            }
        }
        for (j = 0; j < c->alias_count; j++) {
            if (c->aliases[j].iface == surf) {
                if (out_bb_index) {
                    *out_bb_index = c->aliases[j].bb_index;
                }
                return (int)i;
            }
        }
    }
    return -1;
}

static void ddp8_add_alias_locked(DDP8FlipChain *c, void *iface,
                                  unsigned surf_ver, int bb_index)
{
    unsigned j;

    if (!c || !iface) {
        return;
    }
    if (bb_index == -1 && c->primary == iface) {
        return;
    }
    if (bb_index >= 0 && (unsigned)bb_index < c->bb_count &&
        c->bb[bb_index] == iface) {
        return;
    }
    for (j = 0; j < c->alias_count; j++) {
        if (c->aliases[j].iface == iface) {
            return;
        }
    }
    if (c->alias_count < DDP8_MAX_ALIASES) {
        c->aliases[c->alias_count].iface = iface;
        c->aliases[c->alias_count].surf_ver = surf_ver;
        c->aliases[c->alias_count].bb_index = bb_index;
        c->alias_count++;
        if (bb_index == -1) {
            c->live_primary_ifaces++;
        }
    }
}

static void ddp8_patch_surface_vtable(void *surf, unsigned surf_ver);
static void ddp8_patch_dd_vtable(void *dd_obj, unsigned dd_ver);

/* ---- Software Lock+Copy fallback if orig_Blt ever fails ---- */

static HRESULT ddp8_flip_lock_copy_fallback(const DDP8FlipChain *snap,
                                            void *src_bb)
{
    DDP8_DDSURFACEDESC2 src_desc;
    DDP8_DDSURFACEDESC2 dst_desc;
    DWORD bb_desc_size = (snap->bb_ver >= 4u) ? sizeof(DDP8_DDSURFACEDESC2)
                                              : sizeof(DDP8_DDSURFACEDESC);
    DWORD pri_desc_size = (snap->pri_ver >= 4u) ? sizeof(DDP8_DDSURFACEDESC2)
                                                : sizeof(DDP8_DDSURFACEDESC);
    HRESULT hr_src;
    HRESULT hr_dst;
    DWORD row;
    unsigned char *dst_ptr;
    const unsigned char *src_ptr;

    if (!snap->orig_pri_lock || !snap->orig_pri_unlock ||
        !snap->orig_bb_lock || !snap->orig_bb_unlock ||
        !snap->primary || !src_bb) {
        return E_FAIL;
    }

    memset(&src_desc, 0, sizeof(src_desc));
    src_desc.base.dwSize = bb_desc_size;
    hr_src = snap->orig_bb_lock(src_bb, NULL, &src_desc,
                                DDP8_DDLOCK_WAIT | DDP8_DDLOCK_READONLY, NULL);
    if (FAILED(hr_src)) {
        return hr_src;
    }

    memset(&dst_desc, 0, sizeof(dst_desc));
    dst_desc.base.dwSize = pri_desc_size;
    hr_dst = snap->orig_pri_lock(snap->primary, NULL, &dst_desc,
                                 DDP8_DDLOCK_WAIT | DDP8_DDLOCK_WRITEONLY, NULL);
    if (FAILED(hr_dst)) {
        snap->orig_bb_unlock(src_bb, (snap->bb_ver >= 4u)
                                         ? NULL
                                         : (void *)(uintptr_t)src_desc.base.lpSurface);
        return hr_dst;
    }

    src_ptr = (const unsigned char *)(uintptr_t)src_desc.base.lpSurface;
    dst_ptr = (unsigned char *)(uintptr_t)dst_desc.base.lpSurface;
    if (src_ptr && dst_ptr &&
        src_desc.base.lPitch >= snap->width &&
        dst_desc.base.lPitch >= snap->width) {
        for (row = 0; row < snap->height; row++) {
            ddp8_copy_bytes(dst_ptr + (size_t)row * dst_desc.base.lPitch,
                            src_ptr + (size_t)row * src_desc.base.lPitch,
                            snap->width);
        }
        hr_dst = S_OK;
    } else {
        hr_dst = E_FAIL;
    }

    snap->orig_pri_unlock(snap->primary,
                          (snap->pri_ver >= 4u)
                              ? NULL
                              : (void *)(uintptr_t)dst_desc.base.lpSurface);
    snap->orig_bb_unlock(src_bb,
                         (snap->bb_ver >= 4u)
                             ? NULL
                             : (void *)(uintptr_t)src_desc.base.lpSurface);
    return hr_dst;
}

static void ddp8_pace_vsync(int chain_idx, DWORD flags)
{
    LARGE_INTEGER now_li;
    LARGE_INTEGER freq_li;
    int64_t now;
    int64_t next_qpc = 0;
    int64_t interval = 0;

    if ((flags & (DDP8_DDFLIP_NOVSYNC | DDP8_DDFLIP_DONOTWAIT)) != 0) {
        return;
    }
    if (!QueryPerformanceCounter(&now_li) ||
        !QueryPerformanceFrequency(&freq_li) || freq_li.QuadPart <= 0) {
        return;
    }
    now = now_li.QuadPart;

    ddp8_lock();
    if (chain_idx >= 0 && (unsigned)chain_idx < DDP8_MAX_CHAINS &&
        g_ddp8_chains[chain_idx].in_use) {
        DDP8FlipChain *c = &g_ddp8_chains[chain_idx];
        if (c->qpc_frame_interval <= 0) {
            c->qpc_frame_interval = freq_li.QuadPart / 60;
            if (c->qpc_frame_interval <= 0) {
                c->qpc_frame_interval = 1;
            }
        }
        interval = c->qpc_frame_interval;
        if (c->next_flip_qpc <= 0 || now >= c->next_flip_qpc + interval) {
            c->next_flip_qpc = now + interval;
            next_qpc = 0;
        } else {
            next_qpc = c->next_flip_qpc;
            c->next_flip_qpc += interval;
        }
    }
    ddp8_unlock();

    if (next_qpc > now) {
        int64_t remain_ticks = next_qpc - now;
        int64_t remain_ms = (remain_ticks * 1000) / freq_li.QuadPart;
        if (remain_ms >= 1) {
            if (remain_ms > 16) {
                remain_ms = 16;
            }
            Sleep((DWORD)remain_ms);
        }
    }
}

/* ---- Surface hook logic ---- */

static HRESULT ddp8_handle_surf_flip(unsigned surf_ver, void *self,
                                     void *target_override, DWORD flags,
                                     PFN_DDP8_Surf_Flip orig_flip)
{
    DDP8FlipChain snap;
    void *src_bb = NULL;
    int chain_idx;
    int bb_idx = -1;
    HRESULT hr;
    unsigned i;

    (void)surf_ver;
    if (InterlockedCompareExchange(&g_ddp8_active_chains, 0, 0) == 0) {
        return orig_flip ? orig_flip(self, target_override, flags) : E_FAIL;
    }

    ddp8_lock();
    chain_idx = ddp8_find_surface_locked(self, &bb_idx);
    if (chain_idx < 0 || bb_idx != -1) {
        ddp8_unlock();
        return orig_flip ? orig_flip(self, target_override, flags) : E_FAIL;
    }
    snap = g_ddp8_chains[chain_idx];
    if (target_override) {
        int ovr_bb = -1;
        int ovr_chain = ddp8_find_surface_locked(target_override, &ovr_bb);
        if (ovr_chain == chain_idx && ovr_bb >= 0 &&
            (unsigned)ovr_bb < snap.bb_count) {
            src_bb = snap.bb[ovr_bb];
        }
    }
    if (!src_bb && snap.bb_count > 0) {
        src_bb = snap.bb[0];
    }
    ddp8_unlock();

    if (!src_bb || !snap.primary) {
        return orig_flip ? orig_flip(self, target_override, flags) : E_FAIL;
    }

    if (snap.orig_pri_blt) {
        hr = snap.orig_pri_blt(snap.primary, NULL, src_bb, NULL,
                               DDP8_DDBLT_WAIT, NULL);
    } else {
        hr = E_FAIL;
    }
    if (FAILED(hr) && hr != DDP8_DDERR_SURFACELOST) {
        hr = ddp8_flip_lock_copy_fallback(&snap, src_bb);
        if (SUCCEEDED(hr)) {
            InterlockedIncrement((volatile LONG *)&g_ddp8_stats.flips_blt_fallback);
        }
    }
    if (FAILED(hr)) {
        return hr;
    }

    /* Rotate multi-backbuffer ring when triple-buffered without override. */
    if (!target_override && snap.bb_count > 1u && snap.orig_bb_blt) {
        for (i = 1u; i < snap.bb_count; i++) {
            (void)snap.orig_bb_blt(snap.bb[i - 1u], NULL, snap.bb[i], NULL,
                                   DDP8_DDBLT_WAIT, NULL);
        }
    }

    InterlockedIncrement((volatile LONG *)&g_ddp8_stats.flips_presented);
    ddp8_pace_vsync(chain_idx, flags);
    return S_OK;
}

static HRESULT ddp8_return_chain_surface(void *target_obj, unsigned target_ver,
                                         unsigned req_ver, int chain_idx,
                                         int bb_index, void **out_surf)
{
    if (!target_obj || !out_surf) {
        return E_FAIL;
    }
    if (req_ver == target_ver) {
        PFN_DDP8_AddRef addref = (PFN_DDP8_AddRef)ddp8_vtable_slot(target_obj, 1);
        if (addref) {
            addref(target_obj);
        }
        *out_surf = target_obj;
        return S_OK;
    }
    {
        PFN_DDP8_QI qi = (PFN_DDP8_QI)ddp8_vtable_slot(target_obj, 0);
        void *qi_obj = NULL;
        HRESULT hr = qi ? qi(target_obj, ddp8_surf_ver_to_iid(req_ver), &qi_obj)
                        : E_NOINTERFACE;
        if (SUCCEEDED(hr) && qi_obj) {
            ddp8_lock();
            if (chain_idx >= 0 && (unsigned)chain_idx < DDP8_MAX_CHAINS &&
                g_ddp8_chains[chain_idx].in_use) {
                ddp8_add_alias_locked(&g_ddp8_chains[chain_idx], qi_obj,
                                      req_ver, bb_index);
            }
            ddp8_unlock();
            ddp8_patch_surface_vtable(qi_obj, req_ver);
            *out_surf = qi_obj;
        }
        return hr;
    }
}

static HRESULT ddp8_handle_surf_get_attached(unsigned surf_ver, void *self,
                                             DWORD *req_caps, void **out_surf,
                                             PFN_DDP8_Surf_GetAttached orig_fn)
{
    void *target = NULL;
    unsigned target_ver = 1u;
    int chain_idx;
    int bb_idx = -1;
    int target_bb_idx = -1;

    if (InterlockedCompareExchange(&g_ddp8_active_chains, 0, 0) == 0 ||
        !req_caps || !out_surf) {
        return orig_fn ? orig_fn(self, req_caps, out_surf) : E_FAIL;
    }

    ddp8_lock();
    chain_idx = ddp8_find_surface_locked(self, &bb_idx);
    if (chain_idx >= 0) {
        const DDP8FlipChain *c = &g_ddp8_chains[chain_idx];
        if (bb_idx == -1 && (*req_caps & DDP8_DDSCAPS_BACKBUFFER) != 0 &&
            c->bb_count > 0) {
            target = c->bb[0];
            target_ver = c->bb_ver;
            target_bb_idx = 0;
        } else if (bb_idx >= 0 && (*req_caps & DDP8_DDSCAPS_BACKBUFFER) != 0 &&
                   (unsigned)(bb_idx + 1) < c->bb_count) {
            target = c->bb[bb_idx + 1];
            target_ver = c->bb_ver;
            target_bb_idx = bb_idx + 1;
        } else if (bb_idx >= 0 && (*req_caps & DDP8_DDSCAPS_PRIMARYSURFACE) != 0) {
            target = c->primary;
            target_ver = c->pri_ver;
            target_bb_idx = -1;
        }
    }
    ddp8_unlock();

    if (target) {
        HRESULT hr = ddp8_return_chain_surface(target, target_ver, surf_ver,
                                               chain_idx, target_bb_idx,
                                               out_surf);
        if (SUCCEEDED(hr)) {
            InterlockedIncrement((volatile LONG *)&g_ddp8_stats.attached_queries);
        }
        return hr;
    }
    return orig_fn ? orig_fn(self, req_caps, out_surf) : E_FAIL;
}

static HRESULT ddp8_handle_surf_get_flip_status(void *self, DWORD flags,
                                                PFN_DDP8_Surf_GetFlipStatus orig_fn)
{
    int chain_idx;

    if (InterlockedCompareExchange(&g_ddp8_active_chains, 0, 0) != 0) {
        ddp8_lock();
        chain_idx = ddp8_find_surface_locked(self, NULL);
        ddp8_unlock();
        if (chain_idx >= 0) {
            InterlockedIncrement((volatile LONG *)&g_ddp8_stats.flip_status_handled);
            return S_OK;
        }
    }
    return orig_fn ? orig_fn(self, flags) : E_FAIL;
}

static HRESULT ddp8_handle_surf_get_caps(void *self, DWORD *out_caps,
                                         PFN_DDP8_Surf_GetCaps orig_fn)
{
    HRESULT hr = orig_fn ? orig_fn(self, out_caps) : E_FAIL;

    if (SUCCEEDED(hr) && out_caps &&
        InterlockedCompareExchange(&g_ddp8_active_chains, 0, 0) != 0) {
        int bb_idx = -1;
        int chain_idx;
        DWORD orig_caps = 0;

        ddp8_lock();
        chain_idx = ddp8_find_surface_locked(self, &bb_idx);
        if (chain_idx >= 0) {
            orig_caps = g_ddp8_chains[chain_idx].orig_caps;
        }
        ddp8_unlock();

        if (chain_idx >= 0) {
            if (bb_idx == -1) {
                *out_caps |= (orig_caps & (DDP8_DDSCAPS_PRIMARYSURFACE |
                                           DDP8_DDSCAPS_FLIP |
                                           DDP8_DDSCAPS_COMPLEX));
            } else {
                *out_caps = (*out_caps & ~DDP8_DDSCAPS_OFFSCREENPLAIN) |
                            DDP8_DDSCAPS_BACKBUFFER | DDP8_DDSCAPS_FLIP |
                            DDP8_DDSCAPS_COMPLEX;
            }
        }
    }
    return hr;
}

static HRESULT ddp8_handle_surf_get_desc(void *self, void *out_desc_raw,
                                         PFN_DDP8_Surf_GetSurfaceDesc orig_fn)
{
    HRESULT hr = orig_fn ? orig_fn(self, out_desc_raw) : E_FAIL;

    if (SUCCEEDED(hr) && out_desc_raw &&
        InterlockedCompareExchange(&g_ddp8_active_chains, 0, 0) != 0) {
        DDP8_DDSURFACEDESC *desc = (DDP8_DDSURFACEDESC *)out_desc_raw;
        int bb_idx = -1;
        int chain_idx;
        DWORD orig_caps = 0;
        DWORD orig_bb = 0;

        ddp8_lock();
        chain_idx = ddp8_find_surface_locked(self, &bb_idx);
        if (chain_idx >= 0) {
            orig_caps = g_ddp8_chains[chain_idx].orig_caps;
            orig_bb = g_ddp8_chains[chain_idx].orig_bb_count;
        }
        ddp8_unlock();

        if (chain_idx >= 0 && ddp8_desc_size_valid(desc)) {
            if (bb_idx == -1) {
                desc->dwFlags |= DDP8_DDSD_BACKBUFFERCOUNT;
                desc->dwBackBufferCount = orig_bb;
                desc->dwCaps |= (orig_caps & (DDP8_DDSCAPS_PRIMARYSURFACE |
                                              DDP8_DDSCAPS_FLIP |
                                              DDP8_DDSCAPS_COMPLEX));
            } else {
                desc->dwCaps = (desc->dwCaps & ~DDP8_DDSCAPS_OFFSCREENPLAIN) |
                               DDP8_DDSCAPS_BACKBUFFER | DDP8_DDSCAPS_FLIP |
                               DDP8_DDSCAPS_COMPLEX;
            }
        }
    }
    return hr;
}

static HRESULT ddp8_handle_surf_set_palette(void *self, void *pal,
                                            PFN_DDP8_Surf_SetPalette orig_fn)
{
    HRESULT hr = orig_fn ? orig_fn(self, pal) : E_FAIL;

    if (SUCCEEDED(hr) &&
        InterlockedCompareExchange(&g_ddp8_active_chains, 0, 0) != 0) {
        void *bbs[DDP8_MAX_BACKBUFFERS];
        unsigned bb_count = 0;
        PFN_DDP8_Surf_SetPalette bb_set_pal = NULL;
        int bb_idx = -1;
        int chain_idx;
        unsigned i;

        ddp8_lock();
        chain_idx = ddp8_find_surface_locked(self, &bb_idx);
        if (chain_idx >= 0 && bb_idx == -1) {
            const DDP8FlipChain *c = &g_ddp8_chains[chain_idx];
            bb_count = c->bb_count;
            bb_set_pal = c->orig_bb_set_palette;
            for (i = 0; i < bb_count; i++) {
                bbs[i] = c->bb[i];
            }
        }
        ddp8_unlock();

        if (bb_set_pal && bb_count > 0) {
            for (i = 0; i < bb_count; i++) {
                (void)bb_set_pal(bbs[i], pal);
            }
            InterlockedIncrement((volatile LONG *)&g_ddp8_stats.palette_mirrored);
        }
    }
    return hr;
}

static HRESULT ddp8_handle_surf_restore(void *self, PFN_DDP8_Surf_Restore orig_fn)
{
    HRESULT hr = orig_fn ? orig_fn(self) : E_FAIL;

    if (SUCCEEDED(hr) &&
        InterlockedCompareExchange(&g_ddp8_active_chains, 0, 0) != 0) {
        void *bbs[DDP8_MAX_BACKBUFFERS];
        unsigned bb_count = 0;
        PFN_DDP8_Surf_Restore bb_restore = NULL;
        int bb_idx = -1;
        int chain_idx;
        unsigned i;

        ddp8_lock();
        chain_idx = ddp8_find_surface_locked(self, &bb_idx);
        if (chain_idx >= 0 && bb_idx == -1) {
            const DDP8FlipChain *c = &g_ddp8_chains[chain_idx];
            bb_count = c->bb_count;
            bb_restore = c->orig_bb_restore;
            for (i = 0; i < bb_count; i++) {
                bbs[i] = c->bb[i];
            }
        }
        ddp8_unlock();

        if (bb_restore && bb_count > 0) {
            for (i = 0; i < bb_count; i++) {
                (void)bb_restore(bbs[i]);
            }
            InterlockedIncrement((volatile LONG *)&g_ddp8_stats.restore_mirrored);
        }
    }
    return hr;
}

static HRESULT ddp8_handle_surf_qi(void *self, const GUID *riid, void **ppv,
                                   PFN_DDP8_QI orig_fn)
{
    HRESULT hr = orig_fn ? orig_fn(self, riid, ppv) : E_FAIL;

    if (SUCCEEDED(hr) && ppv && *ppv &&
        InterlockedCompareExchange(&g_ddp8_active_chains, 0, 0) != 0) {
        unsigned new_ver = ddp8_surf_iid_to_ver(riid);
        if (new_ver != 0) {
            int bb_idx = -1;
            int chain_idx;

            ddp8_lock();
            chain_idx = ddp8_find_surface_locked(self, &bb_idx);
            if (chain_idx >= 0) {
                ddp8_add_alias_locked(&g_ddp8_chains[chain_idx], *ppv,
                                      new_ver, bb_idx);
            }
            ddp8_unlock();

            if (chain_idx >= 0) {
                ddp8_patch_surface_vtable(*ppv, new_ver);
            }
        }
    }
    return hr;
}

static void ddp8_promote_primary_alias_locked(DDP8FlipChain *c)
{
    unsigned i;

    for (i = 0; i < c->alias_count; i++) {
        if (c->aliases[i].bb_index == -1) {
            c->primary = c->aliases[i].iface;
            c->pri_ver = c->aliases[i].surf_ver;
            c->orig_pri_blt = (PFN_DDP8_Surf_Blt)ddp8_vtable_slot(c->primary, 5);
            c->orig_pri_lock = (PFN_DDP8_Surf_Lock)ddp8_vtable_slot(c->primary, 25);
            c->orig_pri_unlock =
                (PFN_DDP8_Surf_Unlock)ddp8_vtable_slot(c->primary, 32);
            c->aliases[i] = c->aliases[c->alias_count - 1u];
            c->alias_count--;
            return;
        }
    }
}

static unsigned ddp8_detach_primary_iface_locked(DDP8FlipChain *c, void *self,
                                                 void **out_bbs,
                                                 PFN_DDP8_Release *out_rel)
{
    unsigned i;

    if (c->primary == self) {
        c->primary = NULL;
        c->live_primary_ifaces--;
    } else {
        for (i = 0; i < c->alias_count; i++) {
            if (c->aliases[i].iface == self) {
                c->aliases[i] = c->aliases[c->alias_count - 1u];
                c->alias_count--;
                c->live_primary_ifaces--;
                break;
            }
        }
    }
    if (!c->primary && c->live_primary_ifaces > 0) {
        ddp8_promote_primary_alias_locked(c);
    }
    if (c->live_primary_ifaces > 0) {
        return 0u;
    }
    {
        unsigned count = c->bb_count;
        *out_rel = c->orig_bb_release;
        for (i = 0; i < count; i++) {
            out_bbs[i] = c->bb[i];
        }
        memset(c, 0, sizeof(*c));
        InterlockedDecrement(&g_ddp8_active_chains);
        return count;
    }
}

static ULONG ddp8_handle_surf_release(void *self, PFN_DDP8_Release orig_fn)
{
    ULONG rc = orig_fn ? orig_fn(self) : 0u;

    if (rc == 0u &&
        InterlockedCompareExchange(&g_ddp8_active_chains, 0, 0) != 0) {
        void *bbs[DDP8_MAX_BACKBUFFERS];
        unsigned bb_count = 0;
        PFN_DDP8_Release bb_release = NULL;
        int bb_idx = -1;
        int chain_idx;
        unsigned i;

        ddp8_lock();
        chain_idx = ddp8_find_surface_locked(self, &bb_idx);
        if (chain_idx >= 0 && bb_idx == -1) {
            bb_count = ddp8_detach_primary_iface_locked(
                &g_ddp8_chains[chain_idx], self, bbs, &bb_release);
        }
        ddp8_unlock();

        if (bb_count > 0) {
            for (i = 0; i < bb_count; i++) {
                if (bbs[i] && bb_release) {
                    bb_release(bbs[i]);
                }
            }
            InterlockedIncrement((volatile LONG *)&g_ddp8_stats.flip_chains_released);
        }
    }
    return rc;
}

/* ---- Per-surface-version COM vtable hooks (DDS1, DDS2, DDS3, DDS4, DDS7) ---- */

#define DEFINE_DDP8_SURF_HOOKS(VER) \
    static void *g_ddp8_orig_DDS##VER##_QI; \
    static void *g_ddp8_orig_DDS##VER##_Release; \
    static void *g_ddp8_orig_DDS##VER##_Flip; \
    static void *g_ddp8_orig_DDS##VER##_GetAttached; \
    static void *g_ddp8_orig_DDS##VER##_GetCaps; \
    static void *g_ddp8_orig_DDS##VER##_GetFlipStatus; \
    static void *g_ddp8_orig_DDS##VER##_GetDesc; \
    static void *g_ddp8_orig_DDS##VER##_Restore; \
    static void *g_ddp8_orig_DDS##VER##_SetPalette; \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_QI( \
        void *self, const GUID *riid, void **ppv) \
    { \
        return ddp8_handle_surf_qi(self, riid, ppv, \
                                   (PFN_DDP8_QI)g_ddp8_orig_DDS##VER##_QI); \
    } \
    static ULONG WINAPI hook_ddp8_DDS##VER##_Release(void *self) \
    { \
        return ddp8_handle_surf_release( \
            self, (PFN_DDP8_Release)g_ddp8_orig_DDS##VER##_Release); \
    } \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_Flip( \
        void *self, void *ovr, DWORD flags) \
    { \
        return ddp8_handle_surf_flip( \
            VER##u, self, ovr, flags, \
            (PFN_DDP8_Surf_Flip)g_ddp8_orig_DDS##VER##_Flip); \
    } \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_GetAttached( \
        void *self, DWORD *req_caps, void **out_surf) \
    { \
        return ddp8_handle_surf_get_attached( \
            VER##u, self, req_caps, out_surf, \
            (PFN_DDP8_Surf_GetAttached)g_ddp8_orig_DDS##VER##_GetAttached); \
    } \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_GetCaps( \
        void *self, DWORD *out_caps) \
    { \
        return ddp8_handle_surf_get_caps( \
            self, out_caps, \
            (PFN_DDP8_Surf_GetCaps)g_ddp8_orig_DDS##VER##_GetCaps); \
    } \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_GetFlipStatus( \
        void *self, DWORD flags) \
    { \
        return ddp8_handle_surf_get_flip_status( \
            self, flags, \
            (PFN_DDP8_Surf_GetFlipStatus)g_ddp8_orig_DDS##VER##_GetFlipStatus); \
    } \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_GetDesc( \
        void *self, void *out_desc) \
    { \
        return ddp8_handle_surf_get_desc( \
            self, out_desc, \
            (PFN_DDP8_Surf_GetSurfaceDesc)g_ddp8_orig_DDS##VER##_GetDesc); \
    } \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_Restore(void *self) \
    { \
        return ddp8_handle_surf_restore( \
            self, (PFN_DDP8_Surf_Restore)g_ddp8_orig_DDS##VER##_Restore); \
    } \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_SetPalette( \
        void *self, void *pal) \
    { \
        return ddp8_handle_surf_set_palette( \
            self, pal, \
            (PFN_DDP8_Surf_SetPalette)g_ddp8_orig_DDS##VER##_SetPalette); \
    } \
    static void ddp8_patch_dds##VER(void *surf) \
    { \
        y2kbox_patch_vtable_slot(surf, 0,  (void *)hook_ddp8_DDS##VER##_QI,            &g_ddp8_orig_DDS##VER##_QI); \
        y2kbox_patch_vtable_slot(surf, 2,  (void *)hook_ddp8_DDS##VER##_Release,       &g_ddp8_orig_DDS##VER##_Release); \
        y2kbox_patch_vtable_slot(surf, 11, (void *)hook_ddp8_DDS##VER##_Flip,          &g_ddp8_orig_DDS##VER##_Flip); \
        y2kbox_patch_vtable_slot(surf, 12, (void *)hook_ddp8_DDS##VER##_GetAttached,   &g_ddp8_orig_DDS##VER##_GetAttached); \
        y2kbox_patch_vtable_slot(surf, 14, (void *)hook_ddp8_DDS##VER##_GetCaps,       &g_ddp8_orig_DDS##VER##_GetCaps); \
        y2kbox_patch_vtable_slot(surf, 18, (void *)hook_ddp8_DDS##VER##_GetFlipStatus, &g_ddp8_orig_DDS##VER##_GetFlipStatus); \
        y2kbox_patch_vtable_slot(surf, 22, (void *)hook_ddp8_DDS##VER##_GetDesc,       &g_ddp8_orig_DDS##VER##_GetDesc); \
        y2kbox_patch_vtable_slot(surf, 27, (void *)hook_ddp8_DDS##VER##_Restore,       &g_ddp8_orig_DDS##VER##_Restore); \
        y2kbox_patch_vtable_slot(surf, 31, (void *)hook_ddp8_DDS##VER##_SetPalette,    &g_ddp8_orig_DDS##VER##_SetPalette); \
    }

DEFINE_DDP8_SURF_HOOKS(1)
DEFINE_DDP8_SURF_HOOKS(2)
DEFINE_DDP8_SURF_HOOKS(3)
DEFINE_DDP8_SURF_HOOKS(4)
DEFINE_DDP8_SURF_HOOKS(7)

static void ddp8_patch_surface_vtable(void *surf, unsigned surf_ver)
{
    if (!surf) {
        return;
    }
    switch (surf_ver) {
    case 7u:
        ddp8_patch_dds7(surf);
        break;
    case 4u:
        ddp8_patch_dds4(surf);
        break;
    case 3u:
        ddp8_patch_dds3(surf);
        break;
    case 2u:
        ddp8_patch_dds2(surf);
        break;
    default:
        ddp8_patch_dds1(surf);
        break;
    }
}

/* ---- IDirectDraw*::CreateSurface emulation & offscreen steering ---- */

typedef struct {
    unsigned dd_ver;
    void *dd_obj;
    const DDP8_DDSURFACEDESC *orig_desc;
    void **out_surf;
    void *outer;
    DWORD mode_w;
    DWORD mode_h;
    PFN_DDP8_CreateSurface orig_create;
} DDP8CreateReq;

static void ddp8_release_surfaces(void *primary, void **bbs, unsigned bb_count)
{
    unsigned i;

    for (i = 0; i < bb_count; i++) {
        PFN_DDP8_Release rel = (PFN_DDP8_Release)ddp8_vtable_slot(bbs[i], 2);
        if (rel) {
            rel(bbs[i]);
        }
    }
    if (primary) {
        PFN_DDP8_Release rel = (PFN_DDP8_Release)ddp8_vtable_slot(primary, 2);
        if (rel) {
            rel(primary);
        }
    }
}

static void ddp8_refresh_chain_bb_originals(DDP8FlipChain *c, unsigned surf_ver)
{
    void *orig_rel = g_ddp8_orig_DDS1_Release;
    void *orig_res = g_ddp8_orig_DDS1_Restore;
    void *orig_pal = g_ddp8_orig_DDS1_SetPalette;

    if (surf_ver == 7u) {
        orig_rel = g_ddp8_orig_DDS7_Release;
        orig_res = g_ddp8_orig_DDS7_Restore;
        orig_pal = g_ddp8_orig_DDS7_SetPalette;
    } else if (surf_ver == 4u) {
        orig_rel = g_ddp8_orig_DDS4_Release;
        orig_res = g_ddp8_orig_DDS4_Restore;
        orig_pal = g_ddp8_orig_DDS4_SetPalette;
    }
    if (orig_rel) {
        c->orig_bb_release = (PFN_DDP8_Release)orig_rel;
    }
    if (orig_res) {
        c->orig_bb_restore = (PFN_DDP8_Surf_Restore)orig_res;
    }
    if (orig_pal) {
        c->orig_bb_set_palette = (PFN_DDP8_Surf_SetPalette)orig_pal;
    }
}

static int ddp8_register_flip_chain(const DDP8CreateReq *req, void *real_pri,
                                    void **bbs, unsigned bb_count)
{
    unsigned surf_ver = ddp8_dd_ver_to_surf_ver(req->dd_ver);
    int slot = -1;
    unsigned i;

    ddp8_lock();
    for (i = 0; i < DDP8_MAX_CHAINS; i++) {
        if (!g_ddp8_chains[i].in_use) {
            slot = (int)i;
            break;
        }
    }
    if (slot >= 0) {
        DDP8FlipChain *c = &g_ddp8_chains[slot];
        memset(c, 0, sizeof(*c));
        c->in_use = 1;
        c->pri_ver = surf_ver;
        c->bb_ver = surf_ver;
        c->live_primary_ifaces = 1;
        c->width = req->mode_w;
        c->height = req->mode_h;
        c->orig_caps = req->orig_desc->dwCaps;
        c->orig_bb_count = bb_count;
        c->primary = real_pri;
        c->bb_count = bb_count;
        for (i = 0; i < bb_count; i++) {
            c->bb[i] = bbs[i];
        }
        c->orig_pri_blt = (PFN_DDP8_Surf_Blt)ddp8_vtable_slot(real_pri, 5);
        c->orig_pri_lock = (PFN_DDP8_Surf_Lock)ddp8_vtable_slot(real_pri, 25);
        c->orig_pri_unlock = (PFN_DDP8_Surf_Unlock)ddp8_vtable_slot(real_pri, 32);
        c->orig_bb_blt = (PFN_DDP8_Surf_Blt)ddp8_vtable_slot(bbs[0], 5);
        c->orig_bb_lock = (PFN_DDP8_Surf_Lock)ddp8_vtable_slot(bbs[0], 25);
        c->orig_bb_unlock = (PFN_DDP8_Surf_Unlock)ddp8_vtable_slot(bbs[0], 32);
        c->orig_bb_release = (PFN_DDP8_Release)ddp8_vtable_slot(bbs[0], 2);
        c->orig_bb_restore = (PFN_DDP8_Surf_Restore)ddp8_vtable_slot(bbs[0], 27);
        c->orig_bb_set_palette =
            (PFN_DDP8_Surf_SetPalette)ddp8_vtable_slot(bbs[0], 31);
        InterlockedIncrement(&g_ddp8_active_chains);
    }
    ddp8_unlock();
    return slot;
}

static HRESULT ddp8_create_emulated_flip_primary(const DDP8CreateReq *req)
{
    DDP8_DDSURFACEDESC2 pri_desc;
    DDP8_DDSURFACEDESC2 bb_desc;
    void *real_pri = NULL;
    void *bbs[DDP8_MAX_BACKBUFFERS];
    unsigned bb_count = req->orig_desc->dwBackBufferCount;
    unsigned created_bb = 0;
    unsigned surf_ver = ddp8_dd_ver_to_surf_ver(req->dd_ver);
    int slot;
    unsigned i;
    HRESULT hr;

    if (req->mode_w == 0 || req->mode_h == 0 || bb_count == 0 ||
        bb_count > DDP8_MAX_BACKBUFFERS) {
        return req->orig_create(req->dd_obj, (void *)req->orig_desc,
                                req->out_surf, req->outer);
    }

    memset(&pri_desc, 0, sizeof(pri_desc));
    ddp8_copy_bytes(&pri_desc, req->orig_desc, req->orig_desc->dwSize);
    pri_desc.base.dwFlags &= ~DDP8_DDSD_BACKBUFFERCOUNT;
    pri_desc.base.dwBackBufferCount = 0;
    pri_desc.base.dwCaps &= ~(DDP8_DDSCAPS_FLIP | DDP8_DDSCAPS_COMPLEX);

    InterlockedExchange(&g_ddp8_internal_tid, (LONG)GetCurrentThreadId());
    hr = req->orig_create(req->dd_obj, &pri_desc, &real_pri, req->outer);
    if (FAILED(hr) || !real_pri) {
        InterlockedExchange(&g_ddp8_internal_tid, 0);
        return req->orig_create(req->dd_obj, (void *)req->orig_desc,
                                req->out_surf, req->outer);
    }

    memset(&bb_desc, 0, sizeof(bb_desc));
    bb_desc.base.dwSize = (req->dd_ver >= 4u) ? sizeof(DDP8_DDSURFACEDESC2)
                                              : sizeof(DDP8_DDSURFACEDESC);
    bb_desc.base.dwFlags = DDP8_DDSD_CAPS | DDP8_DDSD_WIDTH | DDP8_DDSD_HEIGHT;
    bb_desc.base.dwWidth = req->mode_w;
    bb_desc.base.dwHeight = req->mode_h;
    bb_desc.base.dwCaps = DDP8_DDSCAPS_OFFSCREENPLAIN | DDP8_DDSCAPS_SYSTEMMEMORY;

    for (i = 0; i < bb_count; i++) {
        bbs[i] = NULL;
        hr = req->orig_create(req->dd_obj, &bb_desc, &bbs[i], NULL);
        if (FAILED(hr) || !bbs[i]) {
            break;
        }
        created_bb++;
    }
    InterlockedExchange(&g_ddp8_internal_tid, 0);

    if (created_bb != bb_count) {
        ddp8_release_surfaces(real_pri, bbs, created_bb);
        return req->orig_create(req->dd_obj, (void *)req->orig_desc,
                                req->out_surf, req->outer);
    }

    slot = ddp8_register_flip_chain(req, real_pri, bbs, bb_count);
    if (slot < 0) {
        ddp8_release_surfaces(real_pri, bbs, created_bb);
        return req->orig_create(req->dd_obj, (void *)req->orig_desc,
                                req->out_surf, req->outer);
    }

    ddp8_patch_surface_vtable(real_pri, surf_ver);
    for (i = 0; i < bb_count; i++) {
        ddp8_patch_surface_vtable(bbs[i], surf_ver);
    }

    ddp8_lock();
    if (g_ddp8_chains[slot].in_use && g_ddp8_chains[slot].primary == real_pri) {
        ddp8_refresh_chain_bb_originals(&g_ddp8_chains[slot], surf_ver);
    }
    ddp8_unlock();

    InterlockedIncrement((volatile LONG *)&g_ddp8_stats.flip_chains_created);
    if (y2kbox_d3d9_trace_enabled()) {
        char buf[192];
        snprintf(buf, sizeof(buf),
                 "DDP8::CreateSurface flip-chain emulated DD%u %lux%lu@8 bb=%u pri=%p bb0=%p",
                 req->dd_ver, (unsigned long)req->mode_w,
                 (unsigned long)req->mode_h, bb_count, real_pri, bbs[0]);
        y2kbox_d3d9_trace_write(buf);
    }

    *req->out_surf = real_pri;
    return S_OK;
}

static HRESULT ddp8_handle_create_surface(unsigned dd_ver, void *self,
                                          void *desc_raw, void **out_surf,
                                          void *outer,
                                          PFN_DDP8_CreateSurface orig_create)
{
    const DDP8_DDSURFACEDESC *desc = (const DDP8_DDSURFACEDESC *)desc_raw;
    DWORD mode_w = 0;
    DWORD mode_h = 0;
    DWORD mode_bpp = 0;

    if (!orig_create) {
        return E_FAIL;
    }
    if (!desc || !out_surf ||
        (DWORD)InterlockedCompareExchange(&g_ddp8_internal_tid, 0, 0) ==
            GetCurrentThreadId()) {
        return orig_create(self, desc_raw, out_surf, outer);
    }

    ddp8_query_display_mode(self, dd_ver, &mode_w, &mode_h, &mode_bpp);

    if (ddp8_should_emulate_flip_primary(desc, mode_bpp)) {
        DDP8CreateReq req;
        req.dd_ver = dd_ver;
        req.dd_obj = self;
        req.orig_desc = desc;
        req.out_surf = out_surf;
        req.outer = outer;
        req.mode_w = mode_w;
        req.mode_h = mode_h;
        req.orig_create = orig_create;
        return ddp8_create_emulated_flip_primary(&req);
    }

    if (ddp8_should_steer_offscreen_sysmem(desc, mode_bpp)) {
        DDP8_DDSURFACEDESC2 mod_desc;
        HRESULT hr;

        memset(&mod_desc, 0, sizeof(mod_desc));
        ddp8_copy_bytes(&mod_desc, desc, desc->dwSize);
        mod_desc.base.dwCaps |= DDP8_DDSCAPS_SYSTEMMEMORY;

        InterlockedExchange(&g_ddp8_internal_tid, (LONG)GetCurrentThreadId());
        hr = orig_create(self, &mod_desc, out_surf, outer);
        InterlockedExchange(&g_ddp8_internal_tid, 0);

        if (SUCCEEDED(hr)) {
            InterlockedIncrement((volatile LONG *)&g_ddp8_stats.offscreen_steered);
            if (y2kbox_d3d9_trace_enabled() &&
                (unsigned long)InterlockedIncrement(&g_ddp8_offscreen_logged) <=
                    DDP8_OFFSCREEN_TRACE_LIMIT) {
                char buf[160];
                snprintf(buf, sizeof(buf),
                         "DDP8::CreateSurface offscreen->sysmem DD%u %lux%lu caps=0x%lX->0x%lX",
                         dd_ver, (unsigned long)desc->dwWidth,
                         (unsigned long)desc->dwHeight,
                         (unsigned long)desc->dwCaps,
                         (unsigned long)mod_desc.base.dwCaps);
                y2kbox_d3d9_trace_write(buf);
            }
            return hr;
        }
        InterlockedIncrement((volatile LONG *)&g_ddp8_stats.offscreen_fallback);
    }

    return orig_create(self, desc_raw, out_surf, outer);
}

static void ddp8_record_display_mode(DWORD w, DWORD h, DWORD bpp, HRESULT hr)
{
    if (SUCCEEDED(hr)) {
        ddp8_lock();
        g_ddp8_mode_w = w;
        g_ddp8_mode_h = h;
        g_ddp8_mode_bpp = bpp;
        ddp8_unlock();
    }
}

static void ddp8_clear_display_mode(HRESULT hr)
{
    if (SUCCEEDED(hr)) {
        ddp8_lock();
        g_ddp8_mode_w = 0;
        g_ddp8_mode_h = 0;
        g_ddp8_mode_bpp = 0;
        ddp8_unlock();
    }
}

/* ---- Per-DirectDraw-version COM vtable hooks (DD1, DD2, DD4, DD7) ---- */

#define DEFINE_DDP8_DD_COMMON_HOOKS(VER) \
    static void *g_ddp8_orig_DD##VER##_QI; \
    static void *g_ddp8_orig_DD##VER##_CreateSurface; \
    static void *g_ddp8_orig_DD##VER##_RestoreMode; \
    static void *g_ddp8_orig_DD##VER##_SetDisplayMode; \
    static HRESULT WINAPI hook_ddp8_DD##VER##_QI( \
        void *self, const GUID *riid, void **ppv) \
    { \
        PFN_DDP8_QI orig = (PFN_DDP8_QI)g_ddp8_orig_DD##VER##_QI; \
        HRESULT hr = orig ? orig(self, riid, ppv) : E_FAIL; \
        if (SUCCEEDED(hr) && ppv && *ppv) { \
            unsigned new_ver = ddp8_dd_iid_to_ver(riid); \
            if (new_ver != 0) { \
                ddp8_patch_dd_vtable(*ppv, new_ver); \
            } \
        } \
        return hr; \
    } \
    static HRESULT WINAPI hook_ddp8_DD##VER##_CreateSurface( \
        void *self, void *desc, void **out_surf, void *outer) \
    { \
        return ddp8_handle_create_surface( \
            VER##u, self, desc, out_surf, outer, \
            (PFN_DDP8_CreateSurface)g_ddp8_orig_DD##VER##_CreateSurface); \
    } \
    static HRESULT WINAPI hook_ddp8_DD##VER##_RestoreMode(void *self) \
    { \
        PFN_DDP8_RestoreDisplayMode orig = \
            (PFN_DDP8_RestoreDisplayMode)g_ddp8_orig_DD##VER##_RestoreMode; \
        HRESULT hr = orig ? orig(self) : E_FAIL; \
        ddp8_clear_display_mode(hr); \
        return hr; \
    }

DEFINE_DDP8_DD_COMMON_HOOKS(1)
static HRESULT WINAPI hook_ddp8_DD1_SetDisplayMode(
    void *self, DWORD w, DWORD h, DWORD bpp)
{
    PFN_DDP8_DD1_SetDisplayMode orig =
        (PFN_DDP8_DD1_SetDisplayMode)g_ddp8_orig_DD1_SetDisplayMode;
    HRESULT hr = orig ? orig(self, w, h, bpp) : E_FAIL;
    ddp8_record_display_mode(w, h, bpp, hr);
    return hr;
}

#define DEFINE_DDP8_DDN_SETMODE(VER) \
    DEFINE_DDP8_DD_COMMON_HOOKS(VER) \
    static HRESULT WINAPI hook_ddp8_DD##VER##_SetDisplayMode( \
        void *self, DWORD w, DWORD h, DWORD bpp, DWORD refresh, DWORD flags) \
    { \
        PFN_DDP8_DDN_SetDisplayMode orig = \
            (PFN_DDP8_DDN_SetDisplayMode)g_ddp8_orig_DD##VER##_SetDisplayMode; \
        HRESULT hr = orig ? orig(self, w, h, bpp, refresh, flags) : E_FAIL; \
        ddp8_record_display_mode(w, h, bpp, hr); \
        return hr; \
    }

DEFINE_DDP8_DDN_SETMODE(2)
DEFINE_DDP8_DDN_SETMODE(4)
DEFINE_DDP8_DDN_SETMODE(7)

#define DDP8_PATCH_DD(VER, OBJ) do { \
    y2kbox_patch_vtable_slot((OBJ), 0,  (void *)hook_ddp8_DD##VER##_QI,             &g_ddp8_orig_DD##VER##_QI); \
    y2kbox_patch_vtable_slot((OBJ), 6,  (void *)hook_ddp8_DD##VER##_CreateSurface,  &g_ddp8_orig_DD##VER##_CreateSurface); \
    y2kbox_patch_vtable_slot((OBJ), 19, (void *)hook_ddp8_DD##VER##_RestoreMode,    &g_ddp8_orig_DD##VER##_RestoreMode); \
    y2kbox_patch_vtable_slot((OBJ), 21, (void *)hook_ddp8_DD##VER##_SetDisplayMode, &g_ddp8_orig_DD##VER##_SetDisplayMode); \
} while (0)

static void ddp8_patch_dd_vtable(void *dd_obj, unsigned dd_ver)
{
    if (!dd_obj) {
        return;
    }
    switch (dd_ver) {
    case 7u:
        DDP8_PATCH_DD(7, dd_obj);
        break;
    case 4u:
        DDP8_PATCH_DD(4, dd_obj);
        break;
    case 2u:
        DDP8_PATCH_DD(2, dd_obj);
        break;
    default:
        DDP8_PATCH_DD(1, dd_obj);
        break;
    }
}

void y2kbox_ddraw_p8_compat_attach(void *dd_obj, unsigned dd_ver,
                                   Y2KDDrawIsVMwareHalFn is_vmware_hal_fn)
{
    if (!dd_obj) {
        return;
    }
    if (is_vmware_hal_fn && !is_vmware_hal_fn(dd_obj, dd_ver)) {
        return;
    }
    ddp8_patch_dd_vtable(dd_obj, dd_ver);
}

void y2kbox_ddraw_p8_compat_get_stats(Y2KDDrawP8CompatStats *out)
{
    if (!out) {
        return;
    }
    ddp8_lock();
    *out = g_ddp8_stats;
    ddp8_unlock();
}
