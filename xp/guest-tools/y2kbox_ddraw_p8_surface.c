/*
 * DirectDrawSurface 1-7 hooks for the 8-bpp VMware HAL compatibility shim:
 * atomic Flip() presentation, 60 Hz pacing, GetAttachedSurface/GetCaps/
 * GetFlipStatus/GetSurfaceDesc/SetPalette/Restore emulation, and QI/Release
 * alias lifecycle management.
 */
#include "y2kbox_ddraw_p8_abi.h"

static unsigned ddp8_surf_iid_to_ver(const GUID *iid)
{
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDrawSurface7)) { return 7u; }
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDrawSurface4)) { return 4u; }
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDrawSurface3)) { return 3u; }
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDrawSurface2)) { return 2u; }
    if (ddp8_guid_eq(iid, &DDP8_IID_IDirectDrawSurface)) { return 1u; }
    return 0u;
}

static const GUID *ddp8_surf_ver_to_iid(unsigned surf_ver)
{
    if (surf_ver == 7u) { return &DDP8_IID_IDirectDrawSurface7; }
    if (surf_ver == 4u) { return &DDP8_IID_IDirectDrawSurface4; }
    if (surf_ver == 3u) { return &DDP8_IID_IDirectDrawSurface3; }
    if (surf_ver == 2u) { return &DDP8_IID_IDirectDrawSurface2; }
    return &DDP8_IID_IDirectDrawSurface;
}

static HRESULT ddp8_flip_lock_copy_fallback(const DDP8FlipChain *snap,
                                            void *src_bb)
{
    DDP8_DDSURFACEDESC2 src_desc, dst_desc;
    HRESULT hr_src, hr_dst;
    unsigned char *dst_ptr;
    const unsigned char *src_ptr;

    if (!snap->orig_pri_lock || !snap->orig_pri_unlock ||
        !snap->orig_bb_lock || !snap->orig_bb_unlock ||
        !snap->primary || !src_bb) {
        return E_FAIL;
    }
    memset(&src_desc, 0, sizeof(src_desc));
    src_desc.base.dwSize = (snap->bb_ver >= 4u) ? sizeof(DDP8_DDSURFACEDESC2)
                                                : sizeof(DDP8_DDSURFACEDESC);
    hr_src = snap->orig_bb_lock(src_bb, NULL, &src_desc,
                                DDP8_DDLOCK_WAIT | DDP8_DDLOCK_READONLY, NULL);
    if (FAILED(hr_src)) { return hr_src; }

    memset(&dst_desc, 0, sizeof(dst_desc));
    dst_desc.base.dwSize = (snap->pri_ver >= 4u) ? sizeof(DDP8_DDSURFACEDESC2)
                                                 : sizeof(DDP8_DDSURFACEDESC);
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
        DWORD row;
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
    LARGE_INTEGER now_li, freq_li;
    int64_t now, next_qpc = 0;

    if ((flags & (DDP8_DDFLIP_NOVSYNC | DDP8_DDFLIP_DONOTWAIT)) != 0) { return; }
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
            if (c->qpc_frame_interval <= 0) { c->qpc_frame_interval = 1; }
        }
        if (c->next_flip_qpc <= 0 || now >= c->next_flip_qpc + c->qpc_frame_interval) {
            c->next_flip_qpc = now + c->qpc_frame_interval;
        } else {
            next_qpc = c->next_flip_qpc;
            c->next_flip_qpc += c->qpc_frame_interval;
        }
    }
    ddp8_unlock();

    if (next_qpc > now) {
        int64_t remain_ms = ((next_qpc - now) * 1000) / freq_li.QuadPart;
        if (remain_ms >= 1) {
            if (remain_ms > 16) { remain_ms = 16; }
            Sleep((DWORD)remain_ms);
        }
    }
}

static HRESULT ddp8_handle_surf_flip(unsigned surf_ver, void *self,
                                     void *target_override, DWORD flags,
                                     PFN_DDP8_Surf_Flip orig_flip)
{
    DDP8FlipChain snap;
    void *src_bb = NULL;
    int chain_idx, bb_idx = -1;
    HRESULT hr;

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
        if (ovr_chain == chain_idx && ovr_bb >= 0 && (unsigned)ovr_bb < snap.bb_count) {
            src_bb = snap.bb[ovr_bb];
        }
    }
    if (!src_bb && snap.bb_count > 0) { src_bb = snap.bb[0]; }
    ddp8_unlock();

    if (!src_bb || !snap.primary) {
        return orig_flip ? orig_flip(self, target_override, flags) : E_FAIL;
    }
    hr = snap.orig_pri_blt
             ? snap.orig_pri_blt(snap.primary, NULL, src_bb, NULL, DDP8_DDBLT_WAIT, NULL)
             : E_FAIL;
    if (FAILED(hr) && hr != DDP8_DDERR_SURFACELOST) {
        hr = ddp8_flip_lock_copy_fallback(&snap, src_bb);
        if (SUCCEEDED(hr)) {
            InterlockedIncrement((volatile LONG *)&g_ddp8_stats.flips_blt_fallback);
        }
    }
    if (FAILED(hr)) { return hr; }

    if (!target_override && snap.bb_count > 1u && snap.orig_bb_blt) {
        unsigned i;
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
    if (!target_obj || !out_surf) { return E_FAIL; }
    if (req_ver == target_ver) {
        PFN_DDP8_AddRef addref = (PFN_DDP8_AddRef)ddp8_vtable_slot(target_obj, 1);
        if (addref) { addref(target_obj); }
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
    int chain_idx, bb_idx = -1, target_bb_idx = -1;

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
                                               chain_idx, target_bb_idx, out_surf);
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
    if (InterlockedCompareExchange(&g_ddp8_active_chains, 0, 0) != 0) {
        int chain_idx;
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

static int ddp8_lookup_caps(const void *self, int *out_bb_idx,
                            DWORD *out_orig_caps, DWORD *out_bb_count)
{
    int chain_idx;
    ddp8_lock();
    chain_idx = ddp8_find_surface_locked(self, out_bb_idx);
    if (chain_idx >= 0) {
        *out_orig_caps = g_ddp8_chains[chain_idx].orig_caps;
        if (out_bb_count) { *out_bb_count = g_ddp8_chains[chain_idx].orig_bb_count; }
    }
    ddp8_unlock();
    return chain_idx;
}

static DWORD ddp8_patch_caps_flags(DWORD cur, int bb_idx, DWORD orig_caps)
{
    if (bb_idx == -1) {
        return cur | (orig_caps & (DDP8_DDSCAPS_PRIMARYSURFACE |
                                   DDP8_DDSCAPS_FLIP | DDP8_DDSCAPS_COMPLEX));
    }
    return (cur & ~DDP8_DDSCAPS_OFFSCREENPLAIN) |
           DDP8_DDSCAPS_BACKBUFFER | DDP8_DDSCAPS_FLIP | DDP8_DDSCAPS_COMPLEX;
}

static HRESULT ddp8_handle_surf_get_caps(void *self, DWORD *out_caps,
                                         PFN_DDP8_Surf_GetCaps orig_fn)
{
    HRESULT hr = orig_fn ? orig_fn(self, out_caps) : E_FAIL;
    if (SUCCEEDED(hr) && out_caps &&
        InterlockedCompareExchange(&g_ddp8_active_chains, 0, 0) != 0) {
        int bb_idx = -1;
        DWORD orig_caps = 0;
        if (ddp8_lookup_caps(self, &bb_idx, &orig_caps, NULL) >= 0) {
            *out_caps = ddp8_patch_caps_flags(*out_caps, bb_idx, orig_caps);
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
        DWORD orig_caps = 0, orig_bb = 0;
        if (ddp8_desc_size_valid(desc) &&
            ddp8_lookup_caps(self, &bb_idx, &orig_caps, &orig_bb) >= 0) {
            if (bb_idx == -1) {
                desc->dwFlags |= DDP8_DDSD_BACKBUFFERCOUNT;
                desc->dwBackBufferCount = orig_bb;
            }
            desc->dwCaps = ddp8_patch_caps_flags(desc->dwCaps, bb_idx, orig_caps);
        }
    }
    return hr;
}

static unsigned ddp8_snapshot_primary_bbs(const void *self, void **out_bbs,
                                          PFN_DDP8_Surf_SetPalette *out_pal,
                                          PFN_DDP8_Surf_Restore *out_res)
{
    unsigned bb_count = 0, i;
    int bb_idx = -1, chain_idx;
    ddp8_lock();
    chain_idx = ddp8_find_surface_locked(self, &bb_idx);
    if (chain_idx >= 0 && bb_idx == -1) {
        const DDP8FlipChain *c = &g_ddp8_chains[chain_idx];
        bb_count = c->bb_count;
        if (out_pal) { *out_pal = c->orig_bb_set_palette; }
        if (out_res) { *out_res = c->orig_bb_restore; }
        for (i = 0; i < bb_count; i++) { out_bbs[i] = c->bb[i]; }
    }
    ddp8_unlock();
    return bb_count;
}

static HRESULT ddp8_handle_surf_set_palette(void *self, void *pal,
                                            PFN_DDP8_Surf_SetPalette orig_fn)
{
    HRESULT hr = orig_fn ? orig_fn(self, pal) : E_FAIL;
    if (SUCCEEDED(hr) &&
        InterlockedCompareExchange(&g_ddp8_active_chains, 0, 0) != 0) {
        void *bbs[DDP8_MAX_BACKBUFFERS];
        PFN_DDP8_Surf_SetPalette bb_pal = NULL;
        unsigned bb_count = ddp8_snapshot_primary_bbs(self, bbs, &bb_pal, NULL);
        if (bb_pal && bb_count > 0) {
            unsigned i;
            for (i = 0; i < bb_count; i++) { (void)bb_pal(bbs[i], pal); }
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
        PFN_DDP8_Surf_Restore bb_res = NULL;
        unsigned bb_count = ddp8_snapshot_primary_bbs(self, bbs, NULL, &bb_res);
        if (bb_res && bb_count > 0) {
            unsigned i;
            for (i = 0; i < bb_count; i++) { (void)bb_res(bbs[i]); }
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
            int bb_idx = -1, chain_idx;
            ddp8_lock();
            chain_idx = ddp8_find_surface_locked(self, &bb_idx);
            if (chain_idx >= 0) {
                ddp8_add_alias_locked(&g_ddp8_chains[chain_idx], *ppv, new_ver, bb_idx);
            }
            ddp8_unlock();
            if (chain_idx >= 0) { ddp8_patch_surface_vtable(*ppv, new_ver); }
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
            c->orig_pri_unlock = (PFN_DDP8_Surf_Unlock)ddp8_vtable_slot(c->primary, 32);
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
    if (c->live_primary_ifaces > 0) { return 0u; }
    {
        unsigned count = c->bb_count;
        *out_rel = c->orig_bb_release;
        for (i = 0; i < count; i++) { out_bbs[i] = c->bb[i]; }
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
        int bb_idx = -1, chain_idx;

        ddp8_lock();
        chain_idx = ddp8_find_surface_locked(self, &bb_idx);
        if (chain_idx >= 0 && bb_idx == -1) {
            bb_count = ddp8_detach_primary_iface_locked(
                &g_ddp8_chains[chain_idx], self, bbs, &bb_release);
        }
        ddp8_unlock();

        if (bb_count > 0) {
            unsigned i;
            for (i = 0; i < bb_count; i++) {
                if (bbs[i] && bb_release) { bb_release(bbs[i]); }
            }
            InterlockedIncrement((volatile LONG *)&g_ddp8_stats.flip_chains_released);
            ddp8_trace_summary_if_enabled();
        }
    }
    return rc;
}

#define DEFINE_DDP8_SURF_HOOKS(VER) \
    static void *g_ddp8_orig_DDS##VER##_QI, *g_ddp8_orig_DDS##VER##_Release; \
    static void *g_ddp8_orig_DDS##VER##_Flip, *g_ddp8_orig_DDS##VER##_GetAttached; \
    static void *g_ddp8_orig_DDS##VER##_GetCaps, *g_ddp8_orig_DDS##VER##_GetFlipStatus; \
    static void *g_ddp8_orig_DDS##VER##_GetDesc, *g_ddp8_orig_DDS##VER##_Restore; \
    static void *g_ddp8_orig_DDS##VER##_SetPalette; \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_QI(void *s, const GUID *r, void **p) \
        { return ddp8_handle_surf_qi(s, r, p, (PFN_DDP8_QI)g_ddp8_orig_DDS##VER##_QI); } \
    static ULONG WINAPI hook_ddp8_DDS##VER##_Release(void *s) \
        { return ddp8_handle_surf_release(s, (PFN_DDP8_Release)g_ddp8_orig_DDS##VER##_Release); } \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_Flip(void *s, void *o, DWORD f) \
        { return ddp8_handle_surf_flip(VER##u, s, o, f, (PFN_DDP8_Surf_Flip)g_ddp8_orig_DDS##VER##_Flip); } \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_GetAttached(void *s, DWORD *c, void **o) \
        { return ddp8_handle_surf_get_attached(VER##u, s, c, o, (PFN_DDP8_Surf_GetAttached)g_ddp8_orig_DDS##VER##_GetAttached); } \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_GetCaps(void *s, DWORD *c) \
        { return ddp8_handle_surf_get_caps(s, c, (PFN_DDP8_Surf_GetCaps)g_ddp8_orig_DDS##VER##_GetCaps); } \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_GetFlipStatus(void *s, DWORD f) \
        { return ddp8_handle_surf_get_flip_status(s, f, (PFN_DDP8_Surf_GetFlipStatus)g_ddp8_orig_DDS##VER##_GetFlipStatus); } \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_GetDesc(void *s, void *d) \
        { return ddp8_handle_surf_get_desc(s, d, (PFN_DDP8_Surf_GetSurfaceDesc)g_ddp8_orig_DDS##VER##_GetDesc); } \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_Restore(void *s) \
        { return ddp8_handle_surf_restore(s, (PFN_DDP8_Surf_Restore)g_ddp8_orig_DDS##VER##_Restore); } \
    static HRESULT WINAPI hook_ddp8_DDS##VER##_SetPalette(void *s, void *p) \
        { return ddp8_handle_surf_set_palette(s, p, (PFN_DDP8_Surf_SetPalette)g_ddp8_orig_DDS##VER##_SetPalette); } \
    static void ddp8_patch_dds##VER(void *surf) { \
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

void ddp8_patch_surface_vtable(void *surf, unsigned surf_ver)
{
    if (!surf) { return; }
    if (surf_ver == 7u) { ddp8_patch_dds7(surf); }
    else if (surf_ver == 4u) { ddp8_patch_dds4(surf); }
    else if (surf_ver == 3u) { ddp8_patch_dds3(surf); }
    else if (surf_ver == 2u) { ddp8_patch_dds2(surf); }
    else { ddp8_patch_dds1(surf); }
}

void ddp8_refresh_chain_bb_originals(DDP8FlipChain *c, unsigned surf_ver)
{
    void *orig_rel = (surf_ver == 7u) ? g_ddp8_orig_DDS7_Release
                   : (surf_ver == 4u) ? g_ddp8_orig_DDS4_Release
                                      : g_ddp8_orig_DDS1_Release;
    void *orig_res = (surf_ver == 7u) ? g_ddp8_orig_DDS7_Restore
                   : (surf_ver == 4u) ? g_ddp8_orig_DDS4_Restore
                                      : g_ddp8_orig_DDS1_Restore;
    void *orig_pal = (surf_ver == 7u) ? g_ddp8_orig_DDS7_SetPalette
                   : (surf_ver == 4u) ? g_ddp8_orig_DDS4_SetPalette
                                      : g_ddp8_orig_DDS1_SetPalette;
    if (orig_rel) { c->orig_bb_release = (PFN_DDP8_Release)orig_rel; }
    if (orig_res) { c->orig_bb_restore = (PFN_DDP8_Surf_Restore)orig_res; }
    if (orig_pal) { c->orig_bb_set_palette = (PFN_DDP8_Surf_SetPalette)orig_pal; }
}
