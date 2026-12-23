/*
 * Opt-in DirectDraw 1-7 API tracer and frame-telemetry hook layer for
 * y2kbox_gpu.dll.
 *
 * Hooks IDirectDraw / IDirectDraw2 / IDirectDraw4 / IDirectDraw7 and created
 * IDirectDrawSurface* interfaces only when diagnostic file tracing
 * (C:\y2kbox_d3d9_trace.txt) or VMPort telemetry (guestinfo / flag file) is
 * explicitly enabled.
 *
 * Uses only inbox Windows XP kernel32.dll + msvcrt.dll APIs.
 */
#include "y2kbox_ddraw_trace.h"
#include "y2kbox_d3d9_trace.h"
#include "y2kbox_d3d_perf.h"
#include <stdio.h>
#include <tlhelp32.h>

/* DirectDraw interface GUIDs (canonical Windows XP / DirectX 7 ddraw.h). */
static const GUID Y2K_DD_IID_IDirectDraw = {
    0x6C14DB80u, 0xA733u, 0x11CEu,
    { 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 }
};
static const GUID Y2K_DD_IID_IDirectDraw2 = {
    0xB3A6F3E0u, 0x2B43u, 0x11CFu,
    { 0xA2, 0xDE, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56 }
};
static const GUID Y2K_DD_IID_IDirectDraw4 = {
    0x9C59509Au, 0x39BDu, 0x11D1u,
    { 0x8C, 0x4A, 0x00, 0xC0, 0x4F, 0xD9, 0x30, 0xC5 }
};
static const GUID Y2K_DD_IID_IDirectDraw7 = {
    0x15E65EC0u, 0x3B9Cu, 0x11D2u,
    { 0xB9, 0x2F, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B }
};
static const GUID Y2K_DD_IID_IDirect3D = {
    0x3BBA0080u, 0x2421u, 0x11CFu,
    { 0xA3, 0x1A, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56 }
};
static const GUID Y2K_DD_IID_IDirect3D2 = {
    0x6AAE1EC1u, 0x662Au, 0x11D0u,
    { 0x88, 0x9D, 0x00, 0xAA, 0x00, 0xBB, 0xB7, 0x6A }
};
static const GUID Y2K_DD_IID_IDirect3D3 = {
    0xBB223240u, 0xE72Bu, 0x11D0u,
    { 0xA9, 0xB4, 0x00, 0xAA, 0x00, 0xC0, 0x99, 0x3E }
};
static const GUID Y2K_DD_IID_IDirect3D7 = {
    0xF5049E77u, 0x4861u, 0x11D2u,
    { 0xA4, 0x07, 0x00, 0xA0, 0xC9, 0x06, 0x29, 0xA8 }
};

/* DirectDraw descriptor flags & caps (canonical ddraw.h). */
#define Y2K_DDSD_CAPS            0x00000001ul
#define Y2K_DDSD_HEIGHT          0x00000002ul
#define Y2K_DDSD_WIDTH           0x00000004ul
#define Y2K_DDSD_BACKBUFFERCOUNT 0x00000020ul
#define Y2K_DDSD_PIXELFORMAT     0x00001000ul

#define Y2K_DDSCAPS_OVERLAY        0x00000080ul
#define Y2K_DDSCAPS_PRIMARYSURFACE 0x00000200ul
#define Y2K_DDSCAPS_FLIP           0x00000010ul

#define Y2K_DDPF_FOURCC          0x00000004ul
#define Y2K_DDPF_PALETTEINDEXED8 0x00000020ul
#define Y2K_DDPF_RGB             0x00000040ul

/* Minimal 32-bit x86 DirectDraw ABI structs (identical offsets in DDSURFACEDESC & DDSURFACEDESC2). */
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
} Y2K_DDPIXELFORMAT;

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
    Y2K_DDPIXELFORMAT ddpfPixelFormat;
    DWORD dwCaps;
} Y2K_DDSURFACEDESC;

typedef struct {
    Y2K_DDSURFACEDESC base;
    DWORD dwCaps2;
    DWORD dwCaps3;
    DWORD dwCaps4;
    DWORD dwTextureStage;
} Y2K_DDSURFACEDESC2;
#pragma pack(pop)

typedef char y2k_check_ddpf_size[(sizeof(Y2K_DDPIXELFORMAT) == 32) ? 1 : -1];
typedef char y2k_check_ddsd_size[(sizeof(Y2K_DDSURFACEDESC) == 108) ? 1 : -1];
typedef char y2k_check_ddsd2_size[(sizeof(Y2K_DDSURFACEDESC2) == 124) ? 1 : -1];

typedef struct {
    int valid;
    DWORD flags;
    DWORD width;
    DWORD height;
    DWORD bb_count;
    DWORD caps;
    DWORD pf_flags;
    DWORD fourcc;
    DWORD bpp;
} Y2KDDParsedDesc;

#define Y2K_DDRAW_TRACE_MAX_RECORDS 256
#define Y2K_DDRAW_TRACE_FAIL_LIMIT  32
#define Y2K_DDRAW_TRACE_HOT_SAMPLE  8
#define Y2K_DDRAW_TRACE_OVL_SAMPLE  16
#define Y2K_DDRAW_VBLANK_SLOW_CYCLES 5000000ull
#define Y2K_DDRAW_TRACKED_SURFACES  16
#define Y2K_DDRAW_MODULE_CAP        128

static volatile LONG g_dd_trace_records = 0;
static volatile LONG g_dd_fail_records = 0;
static volatile LONG g_dd_flip_samples = 0;
static volatile LONG g_dd_blt_samples = 0;
static volatile LONG g_dd_bltfast_samples = 0;
static volatile LONG g_dd_setpal_samples = 0;
static volatile LONG g_dd_ovl_samples = 0;
static volatile LONG g_dd_vblank_samples = 0;
static volatile LONG g_dd_uses_flip = 0;
static volatile LONG g_dd_mode_w = 0;
static volatile LONG g_dd_mode_h = 0;
static volatile LONG g_dd_mode_bpp = 0;

static volatile LONG g_dd_track_lock = 0;
static void *g_primary_surfaces[Y2K_DDRAW_TRACKED_SURFACES];
static unsigned g_primary_surface_next = 0;
static uintptr_t g_seen_module_bases[Y2K_DDRAW_MODULE_CAP];
static unsigned g_seen_module_count = 0;
static volatile LONG g_mod_map_lock = 0;

static inline unsigned long long dd_rdtsc(void)
{
#if defined(__i386__) || defined(__x86_64__)
    unsigned lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((unsigned long long)hi << 32) | lo;
#else
    return 0;
#endif
}

static void dd_lock_acquire(volatile LONG *lock)
{
    while (InterlockedCompareExchange(lock, 1, 0) != 0) {
        Sleep(0);
    }
}

static void dd_lock_release(volatile LONG *lock)
{
    InterlockedExchange(lock, 0);
}

static void dd_trace_line(const char *msg)
{
    LONG rec;
    if (!msg || !y2kbox_d3d9_trace_enabled()) {
        return;
    }
    rec = InterlockedIncrement(&g_dd_trace_records);
    if (rec > Y2K_DDRAW_TRACE_MAX_RECORDS) {
        return;
    }
    y2kbox_d3d9_trace_write(msg);
}

static int dd_should_log_failure(void)
{
    if (!y2kbox_d3d9_trace_enabled()) {
        return 0;
    }
    return InterlockedIncrement(&g_dd_fail_records) <= Y2K_DDRAW_TRACE_FAIL_LIMIT;
}

static void dd_format_fourcc(DWORD fourcc, char out[16])
{
    unsigned char c0 = (unsigned char)(fourcc & 0xFFu);
    unsigned char c1 = (unsigned char)((fourcc >> 8) & 0xFFu);
    unsigned char c2 = (unsigned char)((fourcc >> 16) & 0xFFu);
    unsigned char c3 = (unsigned char)((fourcc >> 24) & 0xFFu);
    if (fourcc == 0) {
        y2kbox_copy_str(out, 16, "0");
    } else if (c0 >= 32 && c0 < 127 && c1 >= 32 && c1 < 127 &&
               c2 >= 32 && c2 < 127 && c3 >= 32 && c3 < 127) {
        snprintf(out, 16, "'%c%c%c%c'", c0, c1, c2, c3);
    } else {
        snprintf(out, 16, "0x%08lX", (unsigned long)fourcc);
    }
}

static void dd_format_rect(const RECT *r, char out[96])
{
    if (!r) {
        y2kbox_copy_str(out, 96, "NULL");
        return;
    }
    snprintf(out, 96, "(%ld,%ld-%ld,%ld %ldx%ld)",
             (long)r->left, (long)r->top, (long)r->right, (long)r->bottom,
             (long)(r->right - r->left), (long)(r->bottom - r->top));
}

static void dd_parse_surface_desc(const void *raw_desc, Y2KDDParsedDesc *out)
{
    const Y2K_DDSURFACEDESC *d = (const Y2K_DDSURFACEDESC *)raw_desc;
    memset(out, 0, sizeof(*out));
    if (!d || d->dwSize < sizeof(Y2K_DDSURFACEDESC)) {
        return;
    }
    out->valid = 1;
    out->flags = d->dwFlags;
    if (d->dwFlags & Y2K_DDSD_WIDTH) {
        out->width = d->dwWidth;
    }
    if (d->dwFlags & Y2K_DDSD_HEIGHT) {
        out->height = d->dwHeight;
    }
    if (d->dwFlags & Y2K_DDSD_BACKBUFFERCOUNT) {
        out->bb_count = d->dwBackBufferCount;
    }
    if (d->dwFlags & Y2K_DDSD_CAPS) {
        out->caps = d->dwCaps;
    }
    if ((d->dwFlags & Y2K_DDSD_PIXELFORMAT) &&
        d->ddpfPixelFormat.dwSize >= sizeof(Y2K_DDPIXELFORMAT)) {
        out->pf_flags = d->ddpfPixelFormat.dwFlags;
        if (out->pf_flags & Y2K_DDPF_FOURCC) {
            out->fourcc = d->ddpfPixelFormat.dwFourCC;
        }
        out->bpp = d->ddpfPixelFormat.dwBitCount;
    }
}

static int dd_blt_is_present(int is_primary, int uses_flip,
                             const RECT *dst_rect, DWORD mode_w, DWORD mode_h)
{
    LONG rw, rh;
    if (!is_primary || uses_flip) {
        return 0;
    }
    if (!dst_rect) {
        return 1;
    }
    rw = dst_rect->right - dst_rect->left;
    rh = dst_rect->bottom - dst_rect->top;
    if (rw <= 0 || rh <= 0) {
        return 0;
    }
    if (mode_w == 0 || mode_h == 0) {
        return 1;
    }
    return ((DWORD)rw * 2u >= mode_w) && ((DWORD)rh * 2u >= mode_h);
}

static void dd_record_primary_surface(void *surf)
{
    unsigned i;
    if (!surf) {
        return;
    }
    dd_lock_acquire(&g_dd_track_lock);
    for (i = 0; i < Y2K_DDRAW_TRACKED_SURFACES; i++) {
        if (g_primary_surfaces[i] == surf) {
            dd_lock_release(&g_dd_track_lock);
            return;
        }
    }
    g_primary_surfaces[g_primary_surface_next % Y2K_DDRAW_TRACKED_SURFACES] = surf;
    g_primary_surface_next++;
    dd_lock_release(&g_dd_track_lock);
}

static int dd_is_primary_surface(const void *surf)
{
    unsigned i;
    int found = 0;
    if (!surf) {
        return 0;
    }
    dd_lock_acquire(&g_dd_track_lock);
    for (i = 0; i < Y2K_DDRAW_TRACKED_SURFACES; i++) {
        if (g_primary_surfaces[i] == surf) {
            found = 1;
            break;
        }
    }
    dd_lock_release(&g_dd_track_lock);
    return found;
}

/*
 * Records newly loaded user-mode modules in C:\y2kbox_d3d9_trace.txt so host
 * Y2KBOX-PROF-JIT guest PCs resolve directly to exact DLL names + RVAs.
 * Deduplicated by base address and capped at Y2K_DDRAW_MODULE_CAP entries.
 */
static void dd_trace_user_module_map(const char *tag)
{
    HANDLE snap;
    MODULEENTRY32 me;
    char line[384];
    unsigned i;
    if (!y2kbox_d3d9_trace_enabled()) {
        return;
    }
    dd_lock_acquire(&g_mod_map_lock);
    if (g_seen_module_count >= Y2K_DDRAW_MODULE_CAP) {
        dd_lock_release(&g_mod_map_lock);
        return;
    }
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) {
        dd_lock_release(&g_mod_map_lock);
        return;
    }
    memset(&me, 0, sizeof(me));
    me.dwSize = sizeof(me);
    if (Module32First(snap, &me)) {
        do {
            uintptr_t base = (uintptr_t)me.modBaseAddr;
            int seen = 0;
            for (i = 0; i < g_seen_module_count; i++) {
                if (g_seen_module_bases[i] == base) {
                    seen = 1;
                    break;
                }
            }
            if (!seen && g_seen_module_count < Y2K_DDRAW_MODULE_CAP) {
                g_seen_module_bases[g_seen_module_count++] = base;
                snprintf(line, sizeof(line),
                         "mod-map(%s): base=0x%08lX size=0x%08lX name=%s",
                         tag ? tag : "ddraw",
                         (unsigned long)base,
                         (unsigned long)me.modBaseSize,
                         me.szModule);
                y2kbox_d3d9_trace_write(line);
            }
        } while (Module32Next(snap, &me));
    }
    CloseHandle(snap);
    dd_lock_release(&g_mod_map_lock);
}

unsigned y2kbox_ddraw_iid_to_ver(const GUID *iid)
{
    if (!iid) {
        return 0;
    }
    if (memcmp(iid, &Y2K_DD_IID_IDirectDraw7, sizeof(GUID)) == 0) {
        return 7;
    }
    if (memcmp(iid, &Y2K_DD_IID_IDirectDraw4, sizeof(GUID)) == 0) {
        return 4;
    }
    if (memcmp(iid, &Y2K_DD_IID_IDirectDraw2, sizeof(GUID)) == 0) {
        return 2;
    }
    if (memcmp(iid, &Y2K_DD_IID_IDirectDraw, sizeof(GUID)) == 0) {
        return 1;
    }
    return 0;
}

const char *y2kbox_ddraw_iid_name(const GUID *iid)
{
    if (!iid) {
        return NULL;
    }
    if (memcmp(iid, &Y2K_DD_IID_IDirectDraw7, sizeof(GUID)) == 0) {
        return "IID_IDirectDraw7";
    }
    if (memcmp(iid, &Y2K_DD_IID_IDirectDraw4, sizeof(GUID)) == 0) {
        return "IID_IDirectDraw4";
    }
    if (memcmp(iid, &Y2K_DD_IID_IDirectDraw2, sizeof(GUID)) == 0) {
        return "IID_IDirectDraw2";
    }
    if (memcmp(iid, &Y2K_DD_IID_IDirectDraw, sizeof(GUID)) == 0) {
        return "IID_IDirectDraw";
    }
    if (memcmp(iid, &Y2K_DD_IID_IDirect3D7, sizeof(GUID)) == 0) {
        return "IID_IDirect3D7";
    }
    if (memcmp(iid, &Y2K_DD_IID_IDirect3D3, sizeof(GUID)) == 0) {
        return "IID_IDirect3D3";
    }
    if (memcmp(iid, &Y2K_DD_IID_IDirect3D2, sizeof(GUID)) == 0) {
        return "IID_IDirect3D2";
    }
    if (memcmp(iid, &Y2K_DD_IID_IDirect3D, sizeof(GUID)) == 0) {
        return "IID_IDirect3D";
    }
    return NULL;
}

/* ---- IDirectDrawSurface* hooks (separate orig slots for DDS1, DDS4, DDS7) ---- */
typedef HRESULT (WINAPI *PFN_DDS_Blt)(
    void *self, LPRECT dst_rect, void *src_surf, LPRECT src_rect,
    DWORD flags, void *bltfx);
typedef HRESULT (WINAPI *PFN_DDS_BltFast)(
    void *self, DWORD x, DWORD y, void *src_surf, LPRECT src_rect, DWORD trans);
typedef HRESULT (WINAPI *PFN_DDS_Flip)(
    void *self, void *target_override, DWORD flags);
typedef HRESULT (WINAPI *PFN_DDS_Lock)(
    void *self, LPRECT rect, void *desc, DWORD flags, HANDLE event);
typedef HRESULT (WINAPI *PFN_DDS_Restore)(void *self);
typedef HRESULT (WINAPI *PFN_DDS_SetPalette)(void *self, void *pal);
typedef HRESULT (WINAPI *PFN_DDS_UpdateOverlay)(
    void *self, LPRECT src_rect, void *dst_surf, LPRECT dst_rect,
    DWORD flags, void *ovlfx);

static void handle_dds_blt_after(
    unsigned surf_ver, void *self, const RECT *dst_rect, void *src_surf,
    DWORD flags, unsigned long long t0, unsigned long long dur, HRESULT hr)
{
    int is_primary = dd_is_primary_surface(self);
    int uses_flip = (int)InterlockedCompareExchange(&g_dd_uses_flip, 0, 0);
    DWORD mw = (DWORD)InterlockedCompareExchange(&g_dd_mode_w, 0, 0);
    DWORD mh = (DWORD)InterlockedCompareExchange(&g_dd_mode_h, 0, 0);

    y2kbox_d3d_perf_record_ddraw_blt(dur);
    if (SUCCEEDED(hr) &&
        dd_blt_is_present(is_primary, uses_flip, dst_rect, mw, mh)) {
        y2kbox_d3d_perf_record_ddraw_present(t0, dur);
    }
    if (FAILED(hr)) {
        if (dd_should_log_failure()) {
            char buf[384], rbuf[96];
            dd_format_rect(dst_rect, rbuf);
            snprintf(buf, sizeof(buf),
                     "DDS%u::Blt FAIL(self=%p pri=%d src=%p dst=%s flg=0x%lX) -> 0x%08lX",
                     surf_ver, self, is_primary, src_surf, rbuf,
                     (unsigned long)flags, (unsigned long)hr);
            dd_trace_line(buf);
        }
    } else if (is_primary && y2kbox_d3d9_trace_enabled() &&
               InterlockedIncrement(&g_dd_blt_samples) <= Y2K_DDRAW_TRACE_HOT_SAMPLE) {
        char buf[384], rbuf[96];
        dd_format_rect(dst_rect, rbuf);
        snprintf(buf, sizeof(buf),
                 "DDS%u::Blt(self=%p pri=1 src=%p dst=%s flg=0x%lX) -> 0x%08lX",
                 surf_ver, self, src_surf, rbuf,
                 (unsigned long)flags, (unsigned long)hr);
        dd_trace_line(buf);
    }
}

static void handle_dds_bltfast_after(
    unsigned surf_ver, void *self, DWORD x, DWORD y, void *src_surf,
    DWORD trans, unsigned long long dur, HRESULT hr)
{
    int is_primary = dd_is_primary_surface(self);
    y2kbox_d3d_perf_record_ddraw_blt(dur);
    if (FAILED(hr)) {
        if (dd_should_log_failure()) {
            char buf[224];
            snprintf(buf, sizeof(buf),
                     "DDS%u::BltFast FAIL(self=%p pri=%d xy=%lu,%lu src=%p tr=0x%lX) -> 0x%08lX",
                     surf_ver, self, is_primary, (unsigned long)x, (unsigned long)y,
                     src_surf, (unsigned long)trans, (unsigned long)hr);
            dd_trace_line(buf);
        }
    } else if (is_primary && y2kbox_d3d9_trace_enabled() &&
               InterlockedIncrement(&g_dd_bltfast_samples) <= Y2K_DDRAW_TRACE_HOT_SAMPLE) {
        char buf[224];
        snprintf(buf, sizeof(buf),
                 "DDS%u::BltFast(self=%p pri=1 xy=%lu,%lu src=%p tr=0x%lX) -> 0x%08lX",
                 surf_ver, self, (unsigned long)x, (unsigned long)y,
                 src_surf, (unsigned long)trans, (unsigned long)hr);
        dd_trace_line(buf);
    }
}

static void handle_dds_flip_after(
    unsigned surf_ver, void *self, void *target_override, DWORD flags,
    unsigned long long t0, unsigned long long dur, HRESULT hr)
{
    InterlockedExchange(&g_dd_uses_flip, 1);
    if (SUCCEEDED(hr)) {
        y2kbox_d3d_perf_record_ddraw_present(t0, dur);
    }
    if (FAILED(hr)) {
        if (dd_should_log_failure()) {
            char buf[224];
            snprintf(buf, sizeof(buf),
                     "DDS%u::Flip FAIL(self=%p ovr=%p flg=0x%lX) -> 0x%08lX",
                     surf_ver, self, target_override,
                     (unsigned long)flags, (unsigned long)hr);
            dd_trace_line(buf);
        }
    } else if (y2kbox_d3d9_trace_enabled() &&
               InterlockedIncrement(&g_dd_flip_samples) <= Y2K_DDRAW_TRACE_HOT_SAMPLE) {
        char buf[224];
        snprintf(buf, sizeof(buf),
                 "DDS%u::Flip(self=%p ovr=%p flg=0x%lX cycles=%llu) -> 0x%08lX",
                 surf_ver, self, target_override,
                 (unsigned long)flags, dur, (unsigned long)hr);
        dd_trace_line(buf);
    }
}

static void handle_dds_lock_after(
    unsigned surf_ver, void *self, const RECT *rect, DWORD flags,
    unsigned long long dur, HRESULT hr)
{
    y2kbox_d3d_perf_record_ddraw_lock(dur);
    if (FAILED(hr) && dd_should_log_failure()) {
        char buf[384], rbuf[96];
        dd_format_rect(rect, rbuf);
        snprintf(buf, sizeof(buf),
                 "DDS%u::Lock FAIL(self=%p pri=%d rect=%s flg=0x%lX) -> 0x%08lX",
                 surf_ver, self, dd_is_primary_surface(self), rbuf,
                 (unsigned long)flags, (unsigned long)hr);
        dd_trace_line(buf);
    }
}

static void handle_dds_restore_after(unsigned surf_ver, void *self, HRESULT hr)
{
    if (y2kbox_d3d9_trace_enabled()) {
        char buf[160];
        snprintf(buf, sizeof(buf), "DDS%u::Restore(self=%p) -> 0x%08lX",
                 surf_ver, self, (unsigned long)hr);
        dd_trace_line(buf);
    }
}

static void handle_dds_setpalette_after(
    unsigned surf_ver, void *self, void *pal, HRESULT hr)
{
    if (FAILED(hr)) {
        if (dd_should_log_failure()) {
            char buf[192];
            snprintf(buf, sizeof(buf),
                     "DDS%u::SetPalette FAIL(self=%p pal=%p) -> 0x%08lX",
                     surf_ver, self, pal, (unsigned long)hr);
            dd_trace_line(buf);
        }
    } else if (y2kbox_d3d9_trace_enabled() &&
               InterlockedIncrement(&g_dd_setpal_samples) <= Y2K_DDRAW_TRACE_HOT_SAMPLE) {
        char buf[192];
        snprintf(buf, sizeof(buf),
                 "DDS%u::SetPalette(self=%p pal=%p) -> 0x%08lX",
                 surf_ver, self, pal, (unsigned long)hr);
        dd_trace_line(buf);
    }
}

static void handle_dds_update_overlay_after(
    unsigned surf_ver, void *self, const RECT *src_rect, void *dst_surf,
    const RECT *dst_rect, DWORD flags, HRESULT hr)
{
    if (FAILED(hr)) {
        if (dd_should_log_failure()) {
            char buf[512], sbuf[96], dbuf[96];
            dd_format_rect(src_rect, sbuf);
            dd_format_rect(dst_rect, dbuf);
            snprintf(buf, sizeof(buf),
                     "DDS%u::UpdateOverlay FAIL(self=%p dst=%p src=%s dst=%s flg=0x%lX) -> 0x%08lX",
                     surf_ver, self, dst_surf, sbuf, dbuf,
                     (unsigned long)flags, (unsigned long)hr);
            dd_trace_line(buf);
        }
    } else if (y2kbox_d3d9_trace_enabled() &&
               InterlockedIncrement(&g_dd_ovl_samples) <= Y2K_DDRAW_TRACE_OVL_SAMPLE) {
        char buf[512], sbuf[96], dbuf[96];
        dd_format_rect(src_rect, sbuf);
        dd_format_rect(dst_rect, dbuf);
        snprintf(buf, sizeof(buf),
                 "DDS%u::UpdateOverlay(self=%p dst=%p src=%s dst=%s flg=0x%lX) -> 0x%08lX",
                 surf_ver, self, dst_surf, sbuf, dbuf,
                 (unsigned long)flags, (unsigned long)hr);
        dd_trace_line(buf);
    }
}

#define DEFINE_DDS_HOOKS(VER) \
    static void *g_orig_DDS##VER##_Blt; \
    static void *g_orig_DDS##VER##_BltFast; \
    static void *g_orig_DDS##VER##_Flip; \
    static void *g_orig_DDS##VER##_Lock; \
    static void *g_orig_DDS##VER##_Restore; \
    static void *g_orig_DDS##VER##_SetPalette; \
    static void *g_orig_DDS##VER##_UpdateOverlay; \
    static HRESULT WINAPI hook_DDS##VER##_Blt( \
        void *self, LPRECT dst_rect, void *src_surf, LPRECT src_rect, \
        DWORD flags, void *bltfx) \
    { \
        PFN_DDS_Blt orig = (PFN_DDS_Blt)g_orig_DDS##VER##_Blt; \
        unsigned long long t0 = dd_rdtsc(); \
        HRESULT hr = orig ? orig(self, dst_rect, src_surf, src_rect, flags, bltfx) : E_FAIL; \
        handle_dds_blt_after(VER, self, dst_rect, src_surf, flags, t0, dd_rdtsc() - t0, hr); \
        return hr; \
    } \
    static HRESULT WINAPI hook_DDS##VER##_BltFast( \
        void *self, DWORD x, DWORD y, void *src_surf, LPRECT src_rect, DWORD trans) \
    { \
        PFN_DDS_BltFast orig = (PFN_DDS_BltFast)g_orig_DDS##VER##_BltFast; \
        unsigned long long t0 = dd_rdtsc(); \
        HRESULT hr = orig ? orig(self, x, y, src_surf, src_rect, trans) : E_FAIL; \
        handle_dds_bltfast_after(VER, self, x, y, src_surf, trans, dd_rdtsc() - t0, hr); \
        return hr; \
    } \
    static HRESULT WINAPI hook_DDS##VER##_Flip( \
        void *self, void *target_override, DWORD flags) \
    { \
        PFN_DDS_Flip orig = (PFN_DDS_Flip)g_orig_DDS##VER##_Flip; \
        unsigned long long t0 = dd_rdtsc(); \
        HRESULT hr = orig ? orig(self, target_override, flags) : E_FAIL; \
        handle_dds_flip_after(VER, self, target_override, flags, t0, dd_rdtsc() - t0, hr); \
        return hr; \
    } \
    static HRESULT WINAPI hook_DDS##VER##_Lock( \
        void *self, LPRECT rect, void *desc, DWORD flags, HANDLE event) \
    { \
        PFN_DDS_Lock orig = (PFN_DDS_Lock)g_orig_DDS##VER##_Lock; \
        unsigned long long t0 = dd_rdtsc(); \
        HRESULT hr = orig ? orig(self, rect, desc, flags, event) : E_FAIL; \
        handle_dds_lock_after(VER, self, rect, flags, dd_rdtsc() - t0, hr); \
        return hr; \
    } \
    static HRESULT WINAPI hook_DDS##VER##_Restore(void *self) \
    { \
        PFN_DDS_Restore orig = (PFN_DDS_Restore)g_orig_DDS##VER##_Restore; \
        HRESULT hr = orig ? orig(self) : E_FAIL; \
        handle_dds_restore_after(VER, self, hr); \
        return hr; \
    } \
    static HRESULT WINAPI hook_DDS##VER##_SetPalette(void *self, void *pal) \
    { \
        PFN_DDS_SetPalette orig = (PFN_DDS_SetPalette)g_orig_DDS##VER##_SetPalette; \
        HRESULT hr = orig ? orig(self, pal) : E_FAIL; \
        handle_dds_setpalette_after(VER, self, pal, hr); \
        return hr; \
    } \
    static HRESULT WINAPI hook_DDS##VER##_UpdateOverlay( \
        void *self, LPRECT src_rect, void *dst_surf, LPRECT dst_rect, \
        DWORD flags, void *ovlfx) \
    { \
        PFN_DDS_UpdateOverlay orig = (PFN_DDS_UpdateOverlay)g_orig_DDS##VER##_UpdateOverlay; \
        HRESULT hr = orig ? orig(self, src_rect, dst_surf, dst_rect, flags, ovlfx) : E_FAIL; \
        handle_dds_update_overlay_after(VER, self, src_rect, dst_surf, dst_rect, flags, hr); \
        return hr; \
    } \
    static void attach_dds##VER(void *surf) \
    { \
        if (!surf) { \
            return; \
        } \
        y2kbox_patch_vtable_slot(surf, 5,  (void *)hook_DDS##VER##_Blt,           &g_orig_DDS##VER##_Blt); \
        y2kbox_patch_vtable_slot(surf, 7,  (void *)hook_DDS##VER##_BltFast,       &g_orig_DDS##VER##_BltFast); \
        y2kbox_patch_vtable_slot(surf, 11, (void *)hook_DDS##VER##_Flip,          &g_orig_DDS##VER##_Flip); \
        y2kbox_patch_vtable_slot(surf, 25, (void *)hook_DDS##VER##_Lock,          &g_orig_DDS##VER##_Lock); \
        y2kbox_patch_vtable_slot(surf, 27, (void *)hook_DDS##VER##_Restore,       &g_orig_DDS##VER##_Restore); \
        y2kbox_patch_vtable_slot(surf, 31, (void *)hook_DDS##VER##_SetPalette,    &g_orig_DDS##VER##_SetPalette); \
        y2kbox_patch_vtable_slot(surf, 33, (void *)hook_DDS##VER##_UpdateOverlay, &g_orig_DDS##VER##_UpdateOverlay); \
    }

DEFINE_DDS_HOOKS(1)
DEFINE_DDS_HOOKS(4)
DEFINE_DDS_HOOKS(7)

static void attach_dds_for_dd_ver(unsigned dd_ver, void *surf)
{
    if (!surf) {
        return;
    }
    if (dd_ver >= 7) {
        attach_dds7(surf);
    } else if (dd_ver >= 4) {
        attach_dds4(surf);
    } else {
        attach_dds1(surf);
    }
}

/* ---- IDirectDraw* hooks (separate orig slots for DD1, DD2, DD4, DD7) ---- */
typedef HRESULT (WINAPI *PFN_DD_QueryInterface)(
    void *self, const GUID *riid, void **ppv);
typedef HRESULT (WINAPI *PFN_DD_CreatePalette)(
    void *self, DWORD flags, void *entries, void **out, void *outer);
typedef HRESULT (WINAPI *PFN_DD_CreateSurface)(
    void *self, void *desc, void **out, void *outer);
typedef HRESULT (WINAPI *PFN_DD_RestoreDisplayMode)(void *self);
typedef HRESULT (WINAPI *PFN_DD_SetCooperativeLevel)(
    void *self, HWND hwnd, DWORD flags);
typedef HRESULT (WINAPI *PFN_DD1_SetDisplayMode)(
    void *self, DWORD w, DWORD h, DWORD bpp);
typedef HRESULT (WINAPI *PFN_DDN_SetDisplayMode)(
    void *self, DWORD w, DWORD h, DWORD bpp, DWORD refresh, DWORD flags);
typedef HRESULT (WINAPI *PFN_DD_WaitForVerticalBlank)(
    void *self, DWORD flags, HANDLE event);

static void handle_dd_qi_after(
    unsigned dd_ver, const GUID *riid, void **ppv, HRESULT hr)
{
    unsigned target_ver = y2kbox_ddraw_iid_to_ver(riid);
    const char *name = y2kbox_ddraw_iid_name(riid);

    if (name && y2kbox_d3d9_trace_enabled()) {
        char buf[192];
        snprintf(buf, sizeof(buf),
                 "DD%u::QueryInterface(%s) -> hr=0x%08lX obj=%p",
                 dd_ver, name, (unsigned long)hr, ppv ? *ppv : NULL);
        dd_trace_line(buf);
    }
    if (SUCCEEDED(hr) && ppv && *ppv && target_ver != 0 && target_ver != dd_ver) {
        y2kbox_ddraw_trace_attach(*ppv, target_ver);
    }
}

static void handle_dd_create_palette_after(
    unsigned dd_ver, DWORD flags, void **out, HRESULT hr)
{
    if (y2kbox_d3d9_trace_enabled()) {
        char buf[192];
        snprintf(buf, sizeof(buf),
                 "DD%u::CreatePalette(flg=0x%lX) -> hr=0x%08lX pal=%p",
                 dd_ver, (unsigned long)flags, (unsigned long)hr,
                 out ? *out : NULL);
        dd_trace_line(buf);
    }
}

static void handle_dd_create_surface_after(
    unsigned dd_ver, const void *raw_desc, void **out, HRESULT hr)
{
    Y2KDDParsedDesc pd;
    void *surf = (SUCCEEDED(hr) && out) ? *out : NULL;

    dd_parse_surface_desc(raw_desc, &pd);
    if (y2kbox_d3d9_trace_enabled()) {
        char buf[384], fcc[16];
        dd_format_fourcc(pd.fourcc, fcc);
        snprintf(buf, sizeof(buf),
                 "DD%u::CreateSurface(flg=0x%lX caps=0x%lX %lux%lu bb=%lu "
                 "pf=0x%lX fcc=%s bpp=%lu) -> hr=0x%08lX surf=%p",
                 dd_ver, (unsigned long)pd.flags, (unsigned long)pd.caps,
                 (unsigned long)pd.width, (unsigned long)pd.height,
                 (unsigned long)pd.bb_count, (unsigned long)pd.pf_flags,
                 fcc, (unsigned long)pd.bpp, (unsigned long)hr, surf);
        dd_trace_line(buf);
    }
    if (pd.valid && (pd.caps & Y2K_DDSCAPS_PRIMARYSURFACE)) {
        DWORD w = pd.width ? pd.width : (DWORD)InterlockedCompareExchange(&g_dd_mode_w, 0, 0);
        DWORD h = pd.height ? pd.height : (DWORD)InterlockedCompareExchange(&g_dd_mode_h, 0, 0);
        DWORD bpp = pd.bpp ? pd.bpp : (DWORD)InterlockedCompareExchange(&g_dd_mode_bpp, 0, 0);
        y2kbox_d3d_perf_record_ddraw_init(dd_ver, w, h, bpp, pd.caps, hr);
        if (surf) {
            dd_record_primary_surface(surf);
        }
    }
    if (surf) {
        attach_dds_for_dd_ver(dd_ver, surf);
    }
}

static void handle_dd_set_coop_after(
    unsigned dd_ver, HWND hwnd, DWORD flags, HRESULT hr)
{
    if (y2kbox_d3d9_trace_enabled()) {
        char buf[192];
        snprintf(buf, sizeof(buf),
                 "DD%u::SetCooperativeLevel(hwnd=%p flg=0x%lX) -> hr=0x%08lX",
                 dd_ver, (void *)hwnd, (unsigned long)flags, (unsigned long)hr);
        dd_trace_line(buf);
    }
}

static void handle_dd_set_mode_after(
    unsigned dd_ver, DWORD w, DWORD h, DWORD bpp, DWORD refresh, DWORD flags,
    HRESULT hr)
{
    if (SUCCEEDED(hr)) {
        InterlockedExchange(&g_dd_mode_w, (LONG)w);
        InterlockedExchange(&g_dd_mode_h, (LONG)h);
        InterlockedExchange(&g_dd_mode_bpp, (LONG)bpp);
    }
    if (y2kbox_d3d9_trace_enabled()) {
        char buf[224];
        snprintf(buf, sizeof(buf),
                 "DD%u::SetDisplayMode(%lux%lu@%lu hz=%lu flg=0x%lX) -> hr=0x%08lX",
                 dd_ver, (unsigned long)w, (unsigned long)h, (unsigned long)bpp,
                 (unsigned long)refresh, (unsigned long)flags, (unsigned long)hr);
        dd_trace_user_module_map("mode");
        dd_trace_line(buf);
    }
    y2kbox_d3d_perf_record_ddraw_init(dd_ver, w, h, bpp, flags, hr);
}

static void handle_dd_restore_mode_after(unsigned dd_ver, HRESULT hr)
{
    if (y2kbox_d3d9_trace_enabled()) {
        char buf[128];
        snprintf(buf, sizeof(buf), "DD%u::RestoreDisplayMode() -> hr=0x%08lX",
                 dd_ver, (unsigned long)hr);
        dd_trace_line(buf);
    }
}

static void handle_dd_wait_vblank_after(
    unsigned dd_ver, DWORD flags, unsigned long long dur, HRESULT hr)
{
    if (FAILED(hr)) {
        if (dd_should_log_failure()) {
            char buf[192];
            snprintf(buf, sizeof(buf),
                     "DD%u::WaitForVerticalBlank FAIL(flg=0x%lX cycles=%llu) -> 0x%08lX",
                     dd_ver, (unsigned long)flags, dur, (unsigned long)hr);
            dd_trace_line(buf);
        }
    } else if (y2kbox_d3d9_trace_enabled() &&
               (dur >= Y2K_DDRAW_VBLANK_SLOW_CYCLES ||
                InterlockedIncrement(&g_dd_vblank_samples) <= Y2K_DDRAW_TRACE_HOT_SAMPLE)) {
        char buf[192];
        snprintf(buf, sizeof(buf),
                 "DD%u::WaitForVerticalBlank(flg=0x%lX cycles=%llu) -> 0x%08lX",
                 dd_ver, (unsigned long)flags, dur, (unsigned long)hr);
        dd_trace_line(buf);
    }
}

#define DEFINE_DD_COMMON_HOOKS(VER) \
    static void *g_orig_DD##VER##_QueryInterface; \
    static void *g_orig_DD##VER##_CreatePalette; \
    static void *g_orig_DD##VER##_CreateSurface; \
    static void *g_orig_DD##VER##_RestoreDisplayMode; \
    static void *g_orig_DD##VER##_SetCooperativeLevel; \
    static void *g_orig_DD##VER##_SetDisplayMode; \
    static void *g_orig_DD##VER##_WaitForVerticalBlank; \
    static HRESULT WINAPI hook_DD##VER##_QueryInterface( \
        void *self, const GUID *riid, void **ppv) \
    { \
        PFN_DD_QueryInterface orig = (PFN_DD_QueryInterface)g_orig_DD##VER##_QueryInterface; \
        HRESULT hr = orig ? orig(self, riid, ppv) : E_FAIL; \
        handle_dd_qi_after(VER, riid, ppv, hr); \
        return hr; \
    } \
    static HRESULT WINAPI hook_DD##VER##_CreatePalette( \
        void *self, DWORD flags, void *entries, void **out, void *outer) \
    { \
        PFN_DD_CreatePalette orig = (PFN_DD_CreatePalette)g_orig_DD##VER##_CreatePalette; \
        HRESULT hr = orig ? orig(self, flags, entries, out, outer) : E_FAIL; \
        handle_dd_create_palette_after(VER, flags, out, hr); \
        return hr; \
    } \
    static HRESULT WINAPI hook_DD##VER##_CreateSurface( \
        void *self, void *desc, void **out, void *outer) \
    { \
        PFN_DD_CreateSurface orig = (PFN_DD_CreateSurface)g_orig_DD##VER##_CreateSurface; \
        HRESULT hr = orig ? orig(self, desc, out, outer) : E_FAIL; \
        handle_dd_create_surface_after(VER, desc, out, hr); \
        return hr; \
    } \
    static HRESULT WINAPI hook_DD##VER##_RestoreDisplayMode(void *self) \
    { \
        PFN_DD_RestoreDisplayMode orig = (PFN_DD_RestoreDisplayMode)g_orig_DD##VER##_RestoreDisplayMode; \
        HRESULT hr = orig ? orig(self) : E_FAIL; \
        handle_dd_restore_mode_after(VER, hr); \
        return hr; \
    } \
    static HRESULT WINAPI hook_DD##VER##_SetCooperativeLevel( \
        void *self, HWND hwnd, DWORD flags) \
    { \
        PFN_DD_SetCooperativeLevel orig = (PFN_DD_SetCooperativeLevel)g_orig_DD##VER##_SetCooperativeLevel; \
        HRESULT hr = orig ? orig(self, hwnd, flags) : E_FAIL; \
        handle_dd_set_coop_after(VER, hwnd, flags, hr); \
        return hr; \
    } \
    static HRESULT WINAPI hook_DD##VER##_WaitForVerticalBlank( \
        void *self, DWORD flags, HANDLE event) \
    { \
        PFN_DD_WaitForVerticalBlank orig = (PFN_DD_WaitForVerticalBlank)g_orig_DD##VER##_WaitForVerticalBlank; \
        unsigned long long t0 = dd_rdtsc(); \
        HRESULT hr = orig ? orig(self, flags, event) : E_FAIL; \
        handle_dd_wait_vblank_after(VER, flags, dd_rdtsc() - t0, hr); \
        return hr; \
    }

DEFINE_DD_COMMON_HOOKS(1)
static HRESULT WINAPI hook_DD1_SetDisplayMode(
    void *self, DWORD w, DWORD h, DWORD bpp)
{
    PFN_DD1_SetDisplayMode orig = (PFN_DD1_SetDisplayMode)g_orig_DD1_SetDisplayMode;
    HRESULT hr = orig ? orig(self, w, h, bpp) : E_FAIL;
    handle_dd_set_mode_after(1, w, h, bpp, 0, 0, hr);
    return hr;
}

#define DEFINE_DDN_SETMODE(VER) \
    DEFINE_DD_COMMON_HOOKS(VER) \
    static HRESULT WINAPI hook_DD##VER##_SetDisplayMode( \
        void *self, DWORD w, DWORD h, DWORD bpp, DWORD refresh, DWORD flags) \
    { \
        PFN_DDN_SetDisplayMode orig = (PFN_DDN_SetDisplayMode)g_orig_DD##VER##_SetDisplayMode; \
        HRESULT hr = orig ? orig(self, w, h, bpp, refresh, flags) : E_FAIL; \
        handle_dd_set_mode_after(VER, w, h, bpp, refresh, flags, hr); \
        return hr; \
    }

DEFINE_DDN_SETMODE(2)
DEFINE_DDN_SETMODE(4)
DEFINE_DDN_SETMODE(7)

#define PATCH_DD_SLOTS(VER, OBJ) do { \
    y2kbox_patch_vtable_slot((OBJ), 0,  (void *)hook_DD##VER##_QueryInterface,      &g_orig_DD##VER##_QueryInterface); \
    y2kbox_patch_vtable_slot((OBJ), 5,  (void *)hook_DD##VER##_CreatePalette,       &g_orig_DD##VER##_CreatePalette); \
    y2kbox_patch_vtable_slot((OBJ), 6,  (void *)hook_DD##VER##_CreateSurface,       &g_orig_DD##VER##_CreateSurface); \
    y2kbox_patch_vtable_slot((OBJ), 19, (void *)hook_DD##VER##_RestoreDisplayMode,  &g_orig_DD##VER##_RestoreDisplayMode); \
    y2kbox_patch_vtable_slot((OBJ), 20, (void *)hook_DD##VER##_SetCooperativeLevel, &g_orig_DD##VER##_SetCooperativeLevel); \
    y2kbox_patch_vtable_slot((OBJ), 21, (void *)hook_DD##VER##_SetDisplayMode,      &g_orig_DD##VER##_SetDisplayMode); \
    y2kbox_patch_vtable_slot((OBJ), 22, (void *)hook_DD##VER##_WaitForVerticalBlank,&g_orig_DD##VER##_WaitForVerticalBlank); \
} while (0)

void y2kbox_ddraw_trace_attach(void *dd_obj, unsigned dd_ver)
{
    int trace_on;
    int perf_on;

    if (!dd_obj) {
        return;
    }
    trace_on = y2kbox_d3d9_trace_enabled();
    perf_on = y2kbox_d3d_perf_enabled();
    if (!trace_on && !perf_on) {
        return;
    }

    if (trace_on) {
        dd_trace_user_module_map("attach");
    }

    switch (dd_ver) {
    case 7:
        PATCH_DD_SLOTS(7, dd_obj);
        break;
    case 4:
        PATCH_DD_SLOTS(4, dd_obj);
        break;
    case 2:
        PATCH_DD_SLOTS(2, dd_obj);
        break;
    default:
        PATCH_DD_SLOTS(1, dd_obj);
        break;
    }
}
