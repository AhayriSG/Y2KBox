/*
 * General DirectDraw 1-7 8-bpp (SVGA3D_P8) compatibility shim for VMware SVGA
 * HAL (vmx_fb.dll 10.0.12) in Y2KBox Windows XP guests: device/CreateSurface
 * lifecycle, mode tracking, flip-chain creation, and offscreen sysmem steering.
 */
#include "y2kbox_ddraw_p8_abi.h"

const GUID DDP8_IID_IDirectDraw = {
    0x6C14DB80u, 0xA733u, 0x11CEu, {0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60}
};
const GUID DDP8_IID_IDirectDraw2 = {
    0xB3A6F3E0u, 0x2B43u, 0x11CFu, {0xA2, 0xDE, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56}
};
const GUID DDP8_IID_IDirectDraw4 = {
    0x9C59509Au, 0x39BDu, 0x11D1u, {0x8C, 0x4Au, 0x00, 0xC0, 0x4F, 0xD9, 0x30, 0xC5}
};
const GUID DDP8_IID_IDirectDraw7 = {
    0x15E65EC0u, 0x3B9Cu, 0x11D2u, {0xB9, 0x2Fu, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B}
};
const GUID DDP8_IID_IDirectDrawSurface = {
    0x6C14DB81u, 0xA733u, 0x11CEu, {0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60}
};
const GUID DDP8_IID_IDirectDrawSurface2 = {
    0x57805885u, 0x6EECu, 0x11CFu, {0x94, 0x41, 0xA8, 0x23, 0x03, 0xC1, 0x0E, 0x27}
};
const GUID DDP8_IID_IDirectDrawSurface3 = {
    0xDA044E00u, 0x69B2u, 0x11D0u, {0xA1, 0xD5, 0x00, 0xAA, 0x00, 0xB8, 0xDF, 0xBB}
};
const GUID DDP8_IID_IDirectDrawSurface4 = {
    0x0B2B8630u, 0xAD35u, 0x11D0u, {0x8E, 0xA6, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B}
};
const GUID DDP8_IID_IDirectDrawSurface7 = {
    0x06675A80u, 0x3B9Bu, 0x11D2u, {0xB9, 0x2Fu, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B}
};

typedef struct {
    unsigned dd_ver;
    void *dd_obj;
    const DDP8_DDSURFACEDESC *orig_desc;
    void **out_surf;
    void *outer;
    DWORD mode_w, mode_h;
    PFN_DDP8_CreateSurface orig_create;
} DDP8CreateReq;

static volatile LONG g_ddp8_lock = 0;
volatile LONG g_ddp8_active_chains = 0;
static volatile LONG g_ddp8_offscreen_logged = 0;
static volatile LONG g_ddp8_internal_tid = 0;
static DWORD g_ddp8_mode_w = 0, g_ddp8_mode_h = 0, g_ddp8_mode_bpp = 0;
DDP8FlipChain g_ddp8_chains[DDP8_MAX_CHAINS];
Y2KDDrawP8CompatStats g_ddp8_stats;

void ddp8_lock(void)
{
    while (InterlockedCompareExchange(&g_ddp8_lock, 1, 0) != 0) { Sleep(0); }
}

void ddp8_unlock(void) { InterlockedExchange(&g_ddp8_lock, 0); }

void ddp8_copy_bytes(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    size_t i;
    for (i = 0; i < n; i++) { d[i] = s[i]; }
}

int ddp8_guid_eq(const GUID *a, const GUID *b)
{
    return a && b && memcmp(a, b, sizeof(GUID)) == 0;
}

void *ddp8_vtable_slot(void *com_obj, size_t slot)
{
    void **vt = com_obj ? *(void ***)com_obj : NULL;
    return vt ? vt[slot] : NULL;
}

int ddp8_desc_size_valid(const DDP8_DDSURFACEDESC *desc)
{
    return desc != NULL &&
           (desc->dwSize == sizeof(DDP8_DDSURFACEDESC) ||
            desc->dwSize == sizeof(DDP8_DDSURFACEDESC2));
}

static unsigned ddp8_dd_iid_to_ver(const GUID *iid)
{
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDraw7)) { return 7u; }
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDraw4)) { return 4u; }
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDraw2)) { return 2u; }
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDraw)) { return 1u; }
    return 0u;
}

static unsigned ddp8_dd_ver_to_surf_ver(unsigned dd_ver)
{
    return (dd_ver == 7u) ? 7u : ((dd_ver == 4u) ? 4u : 1u);
}

static int ddp8_is_p8_pixel_format(const DDP8_DDPIXELFORMAT *pf)
{
    if (!pf) { return 0; }
    return (pf->dwFlags & DDP8_DDPF_PALETTEINDEXED8) != 0 ||
           ((pf->dwFlags & DDP8_DDPF_RGB) != 0 && pf->dwBitCount == 8u);
}

static int ddp8_should_emulate_flip_primary(const DDP8_DDSURFACEDESC *desc,
                                            DWORD mode_bpp)
{
    DWORD caps;
    if (!ddp8_desc_size_valid(desc) || mode_bpp != 8u) { return 0; }
    if ((desc->dwFlags & (DDP8_DDSD_CAPS | DDP8_DDSD_BACKBUFFERCOUNT)) !=
            (DDP8_DDSD_CAPS | DDP8_DDSD_BACKBUFFERCOUNT) ||
        (desc->dwFlags & DDP8_DDSD_LPSURFACE) != 0) {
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
    return (caps & (DDP8_DDSCAPS_PRIMARYSURFACE | DDP8_DDSCAPS_FLIP)) ==
               (DDP8_DDSCAPS_PRIMARYSURFACE | DDP8_DDSCAPS_FLIP) &&
           (caps & (DDP8_DDSCAPS_3DDEVICE | DDP8_DDSCAPS_OVERLAY |
                    DDP8_DDSCAPS_SYSTEMMEMORY)) == 0;
}

static int ddp8_should_steer_offscreen_sysmem(const DDP8_DDSURFACEDESC *desc,
                                              DWORD mode_bpp)
{
    static const DWORD forbidden =
        DDP8_DDSCAPS_VIDEOMEMORY | DDP8_DDSCAPS_SYSTEMMEMORY |
        DDP8_DDSCAPS_LOCALVIDMEM | DDP8_DDSCAPS_NONLOCALVIDMEM |
        DDP8_DDSCAPS_PRIMARYSURFACE | DDP8_DDSCAPS_BACKBUFFER |
        DDP8_DDSCAPS_FLIP | DDP8_DDSCAPS_COMPLEX |
        DDP8_DDSCAPS_OVERLAY | DDP8_DDSCAPS_3DDEVICE |
        DDP8_DDSCAPS_TEXTURE | DDP8_DDSCAPS_ZBUFFER |
        DDP8_DDSCAPS_MIPMAP | DDP8_DDSCAPS_EXECUTEBUFFER;
    if (!ddp8_desc_size_valid(desc)) { return 0; }
    if ((desc->dwFlags & (DDP8_DDSD_CAPS | DDP8_DDSD_WIDTH | DDP8_DDSD_HEIGHT)) !=
            (DDP8_DDSD_CAPS | DDP8_DDSD_WIDTH | DDP8_DDSD_HEIGHT) ||
        desc->dwWidth == 0 || desc->dwHeight == 0 ||
        (desc->dwFlags & DDP8_DDSD_LPSURFACE) != 0) {
        return 0;
    }
    if ((desc->dwCaps & DDP8_DDSCAPS_OFFSCREENPLAIN) == 0 ||
        (desc->dwCaps & forbidden) != 0) {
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
    DWORD w = 0, h = 0, bpp = 0;

    if (fn) {
        DDP8_DDSURFACEDESC2 dm;
        memset(&dm, 0, sizeof(dm));
        dm.base.dwSize = (dd_ver >= 4u) ? sizeof(DDP8_DDSURFACEDESC2)
                                        : sizeof(DDP8_DDSURFACEDESC);
        if (SUCCEEDED(fn(dd_obj, &dm)) &&
            dm.base.dwWidth > 0 && dm.base.dwHeight > 0) {
            w = dm.base.dwWidth;
            h = dm.base.dwHeight;
            bpp = ddp8_is_p8_pixel_format(&dm.base.ddpfPixelFormat)
                      ? 8u
                      : dm.base.ddpfPixelFormat.dwBitCount;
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

int ddp8_find_surface_locked(const void *surf, int *out_bb_index)
{
    unsigned i, j;
    if (!surf) { return -1; }
    for (i = 0; i < DDP8_MAX_CHAINS; i++) {
        const DDP8FlipChain *c = &g_ddp8_chains[i];
        if (!c->in_use) { continue; }
        if (c->primary == surf) {
            if (out_bb_index) { *out_bb_index = -1; }
            return (int)i;
        }
        for (j = 0; j < c->bb_count; j++) {
            if (c->bb[j] == surf) {
                if (out_bb_index) { *out_bb_index = (int)j; }
                return (int)i;
            }
        }
        for (j = 0; j < c->alias_count; j++) {
            if (c->aliases[j].iface == surf) {
                if (out_bb_index) { *out_bb_index = c->aliases[j].bb_index; }
                return (int)i;
            }
        }
    }
    return -1;
}

void ddp8_add_alias_locked(DDP8FlipChain *c, void *iface,
                           unsigned surf_ver, int bb_index)
{
    unsigned j;
    if (!c || !iface) { return; }
    if (bb_index == -1 && c->primary == iface) { return; }
    if (bb_index >= 0 && (unsigned)bb_index < c->bb_count &&
        c->bb[bb_index] == iface) {
        return;
    }
    for (j = 0; j < c->alias_count; j++) {
        if (c->aliases[j].iface == iface) { return; }
    }
    if (c->alias_count < DDP8_MAX_ALIASES) {
        c->aliases[c->alias_count].iface = iface;
        c->aliases[c->alias_count].surf_ver = surf_ver;
        c->aliases[c->alias_count].bb_index = bb_index;
        c->alias_count++;
        if (bb_index == -1) { c->live_primary_ifaces++; }
    }
}

void ddp8_trace_summary_if_enabled(void)
{
    Y2KDDrawP8CompatStats st;
    char buf[256];
    if (!y2kbox_d3d9_trace_enabled()) { return; }
    y2kbox_ddraw_p8_compat_get_stats(&st);
    snprintf(buf, sizeof(buf),
             "DDP8::Summary chains=%lu/%lu flips=%lu(fb=%lu) off=%lu(fb=%lu) att=%lu fs=%lu pal=%lu rst=%lu",
             st.flip_chains_created, st.flip_chains_released,
             st.flips_presented, st.flips_blt_fallback,
             st.offscreen_steered, st.offscreen_fallback,
             st.attached_queries, st.flip_status_handled,
             st.palette_mirrored, st.restore_mirrored);
    y2kbox_d3d9_trace_write(buf);
}

static void ddp8_release_surfaces(void *primary, void **bbs, unsigned bb_count)
{
    unsigned i;
    for (i = 0; i < bb_count; i++) {
        PFN_DDP8_Release rel = (PFN_DDP8_Release)ddp8_vtable_slot(bbs[i], 2);
        if (rel) { rel(bbs[i]); }
    }
    if (primary) {
        PFN_DDP8_Release rel = (PFN_DDP8_Release)ddp8_vtable_slot(primary, 2);
        if (rel) { rel(primary); }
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
        if (!g_ddp8_chains[i].in_use) { slot = (int)i; break; }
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
        for (i = 0; i < bb_count; i++) { c->bb[i] = bbs[i]; }
        c->orig_pri_blt = (PFN_DDP8_Surf_Blt)ddp8_vtable_slot(real_pri, 5);
        c->orig_pri_lock = (PFN_DDP8_Surf_Lock)ddp8_vtable_slot(real_pri, 25);
        c->orig_pri_unlock = (PFN_DDP8_Surf_Unlock)ddp8_vtable_slot(real_pri, 32);
        c->orig_bb_blt = (PFN_DDP8_Surf_Blt)ddp8_vtable_slot(bbs[0], 5);
        c->orig_bb_lock = (PFN_DDP8_Surf_Lock)ddp8_vtable_slot(bbs[0], 25);
        c->orig_bb_unlock = (PFN_DDP8_Surf_Unlock)ddp8_vtable_slot(bbs[0], 32);
        c->orig_bb_release = (PFN_DDP8_Release)ddp8_vtable_slot(bbs[0], 2);
        c->orig_bb_restore = (PFN_DDP8_Surf_Restore)ddp8_vtable_slot(bbs[0], 27);
        c->orig_bb_set_palette = (PFN_DDP8_Surf_SetPalette)ddp8_vtable_slot(bbs[0], 31);
        InterlockedIncrement(&g_ddp8_active_chains);
    }
    ddp8_unlock();
    return slot;
}

static HRESULT ddp8_create_emulated_flip_primary(const DDP8CreateReq *req)
{
    DDP8_DDSURFACEDESC2 pri_desc, bb_desc;
    void *real_pri = NULL;
    void *bbs[DDP8_MAX_BACKBUFFERS];
    unsigned bb_count = req->orig_desc->dwBackBufferCount;
    unsigned created_bb = 0, surf_ver = ddp8_dd_ver_to_surf_ver(req->dd_ver), i;
    int slot;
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
        if (FAILED(hr) || !bbs[i]) { break; }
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
    for (i = 0; i < bb_count; i++) { ddp8_patch_surface_vtable(bbs[i], surf_ver); }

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
    DWORD mode_w = 0, mode_h = 0, mode_bpp = 0;

    if (!orig_create) { return E_FAIL; }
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

static void ddp8_patch_dd_vtable(void *dd_obj, unsigned dd_ver);

#define DEFINE_DDP8_DD_COMMON_HOOKS(VER) \
    static void *g_ddp8_orig_DD##VER##_QI, *g_ddp8_orig_DD##VER##_CreateSurface; \
    static void *g_ddp8_orig_DD##VER##_RestoreMode, *g_ddp8_orig_DD##VER##_SetDisplayMode; \
    static HRESULT WINAPI hook_ddp8_DD##VER##_QI(void *s, const GUID *r, void **p) { \
        PFN_DDP8_QI orig = (PFN_DDP8_QI)g_ddp8_orig_DD##VER##_QI; \
        HRESULT hr = orig ? orig(s, r, p) : E_FAIL; \
        if (SUCCEEDED(hr) && p && *p) { \
            unsigned nv = ddp8_dd_iid_to_ver(r); \
            if (nv != 0) { ddp8_patch_dd_vtable(*p, nv); } \
        } \
        return hr; \
    } \
    static HRESULT WINAPI hook_ddp8_DD##VER##_CreateSurface(void *s, void *d, void **o, void *u) \
        { return ddp8_handle_create_surface(VER##u, s, d, o, u, (PFN_DDP8_CreateSurface)g_ddp8_orig_DD##VER##_CreateSurface); } \
    static HRESULT WINAPI hook_ddp8_DD##VER##_RestoreMode(void *s) { \
        PFN_DDP8_RestoreDisplayMode orig = (PFN_DDP8_RestoreDisplayMode)g_ddp8_orig_DD##VER##_RestoreMode; \
        HRESULT hr = orig ? orig(s) : E_FAIL; \
        ddp8_record_display_mode(0u, 0u, 0u, hr); \
        return hr; \
    }

DEFINE_DDP8_DD_COMMON_HOOKS(1)
static HRESULT WINAPI hook_ddp8_DD1_SetDisplayMode(void *s, DWORD w, DWORD h, DWORD bpp)
{
    PFN_DDP8_DD1_SetDisplayMode orig = (PFN_DDP8_DD1_SetDisplayMode)g_ddp8_orig_DD1_SetDisplayMode;
    HRESULT hr = orig ? orig(s, w, h, bpp) : E_FAIL;
    ddp8_record_display_mode(w, h, bpp, hr);
    return hr;
}

#define DEFINE_DDP8_DDN_SETMODE(VER) \
    DEFINE_DDP8_DD_COMMON_HOOKS(VER) \
    static HRESULT WINAPI hook_ddp8_DD##VER##_SetDisplayMode(void *s, DWORD w, DWORD h, DWORD b, DWORD r, DWORD f) { \
        PFN_DDP8_DDN_SetDisplayMode orig = (PFN_DDP8_DDN_SetDisplayMode)g_ddp8_orig_DD##VER##_SetDisplayMode; \
        HRESULT hr = orig ? orig(s, w, h, b, r, f) : E_FAIL; \
        ddp8_record_display_mode(w, h, b, hr); \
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
    if (!dd_obj) { return; }
    if (dd_ver == 7u) { DDP8_PATCH_DD(7, dd_obj); }
    else if (dd_ver == 4u) { DDP8_PATCH_DD(4, dd_obj); }
    else if (dd_ver == 2u) { DDP8_PATCH_DD(2, dd_obj); }
    else { DDP8_PATCH_DD(1, dd_obj); }
}

void y2kbox_ddraw_p8_compat_attach(void *dd_obj, unsigned dd_ver,
                                   Y2KDDrawIsVMwareHalFn is_vmware_hal_fn)
{
    if (!dd_obj) { return; }
    if (is_vmware_hal_fn && !is_vmware_hal_fn(dd_obj, dd_ver)) { return; }
    ddp8_patch_dd_vtable(dd_obj, dd_ver);
}

void y2kbox_ddraw_p8_compat_get_stats(Y2KDDrawP8CompatStats *out)
{
    if (!out) { return; }
    ddp8_lock();
    *out = g_ddp8_stats;
    ddp8_unlock();
}
