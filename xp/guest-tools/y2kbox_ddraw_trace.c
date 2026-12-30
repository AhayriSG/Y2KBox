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
#define Y2K_DDSD_CKSRCBLT        0x00010000ul
#define Y2K_DDSD_MIPMAPCOUNT     0x00020000ul

#define Y2K_DDSCAPS_BACKBUFFER     0x00000004ul
#define Y2K_DDSCAPS_FLIP           0x00000010ul
#define Y2K_DDSCAPS_OVERLAY        0x00000080ul
#define Y2K_DDSCAPS_PRIMARYSURFACE 0x00000200ul
#define Y2K_DDSCAPS_TEXTURE        0x00001000ul
#define Y2K_DDPCAPS_4BIT           0x00000001ul
#define Y2K_DDPCAPS_8BITENTRIES    0x00000002ul
#define Y2K_DDPCAPS_8BIT           0x00000004ul
#define Y2K_DDPCAPS_1BIT           0x00000100ul
#define Y2K_DDPCAPS_2BIT           0x00000200ul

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
    BYTE peRed;
    BYTE peGreen;
    BYTE peBlue;
    BYTE peFlags;
} Y2K_PALETTEENTRY;

typedef char y2k_check_palentry_size[(sizeof(Y2K_PALETTEENTRY) == 4) ? 1 : -1];

/* Canonical 32-bit x86 mmsystem.h MCI_OPEN_PARMSA (1-byte packed). */
#pragma pack(push, 1)
typedef struct {
    uintptr_t dwCallback;
    UINT wDeviceID;
    LPCSTR lpstrDeviceType;
    LPCSTR lpstrElementName;
    LPCSTR lpstrAlias;
} Y2K_MCI_OPEN_PARMSA;
#pragma pack(pop)

#if defined(__i386__)
typedef char y2k_check_mci_open_size[(sizeof(Y2K_MCI_OPEN_PARMSA) == 20) ? 1 : -1];
#endif

#define Y2K_MCI_OPEN            0x0803u
#define Y2K_MCI_CLOSE           0x0804u
#define Y2K_MCI_PLAY            0x0806u
#define Y2K_MCI_SEEK            0x0807u
#define Y2K_MCI_STOP            0x0808u
#define Y2K_MCI_PAUSE           0x0809u
#define Y2K_MCI_STATUS          0x0814u
#define Y2K_MCI_SET             0x080Du
#define Y2K_MCI_CUE             0x0830u
#define Y2K_MCI_WINDOW          0x0841u
#define Y2K_MCI_PUT             0x0842u
#define Y2K_MCI_WHERE           0x0843u
#define Y2K_MCI_UPDATE          0x0854u
#define Y2K_MCI_OPEN_ELEMENT    0x00000200ul
#define Y2K_MCI_OPEN_ELEMENT_ID 0x00000400ul
#define Y2K_MCI_OPEN_TYPE_ID    0x00001000ul
#define Y2K_MCI_OPEN_TYPE       0x00002000ul

typedef struct {
    int valid;
    DWORD flags;
    DWORD width;
    DWORD height;
    DWORD bb_count;
    DWORD mip_count;
    DWORD caps;
    DWORD caps2;
    DWORD ck_src_low;
    DWORD ck_src_high;
    DWORD pf_flags;
    DWORD fourcc;
    DWORD bpp;
    DWORD r_mask;
    DWORD g_mask;
    DWORD b_mask;
    DWORD a_mask;
} Y2KDDParsedDesc;

#define Y2K_DDRAW_TRACE_MAX_RECORDS   384
#define Y2K_DDRAW_TRACE_TEX_LIMIT     512
#define Y2K_DDRAW_TRACE_TEX_LARGE_CAP 64
#define Y2K_DDRAW_TRACE_FAIL_LIMIT    64
#define Y2K_D3D6_TRACE_MAX_RECORDS    1024
#define Y2K_D3D6_SET_TEX_NULL_LIMIT   64
#define Y2K_D3D6_CLAMP_TRACE_LIMIT    64
#define Y2K_D3D6_SET_TEX_SEEN_CAP     256
#define Y2K_D3D6_MAX_STAGES           8
#define Y2K_D3DTSS_ADDRESS            12u
#define Y2K_D3DTSS_ADDRESSU           13u
#define Y2K_D3DTSS_ADDRESSV           14u
#define Y2K_D3DTADDRESS_CLAMP         3u
#define Y2K_DDRAW_TRACE_HOT_SAMPLE    8
#define Y2K_DDRAW_TRACE_OVL_SAMPLE    16
#define Y2K_DDRAW_MCI_TRACE_LIMIT     64
#define Y2K_DDRAW_MCI_STATUS_SAMPLE   4
#define Y2K_DDRAW_VBLANK_SLOW_CYCLES  5000000ull
#define Y2K_DDRAW_TRACKED_SURFACES    16
#define Y2K_DDRAW_MODULE_CAP          128

static volatile LONG g_dd_attached = 0;
static volatile LONG g_dd_trace_records = 0;
static volatile LONG g_dd_tex_records = 0;
static volatile LONG g_dd_tex_large_records = 0;
static volatile LONG g_dd_fail_records = 0;
static volatile LONG g_d3d6_trace_records = 0;
static volatile LONG g_d3d6_set_tex_nulls = 0;
static volatile LONG g_d3d6_clamp_tss_events = 0;
static volatile LONG g_d3d6_clamp_tex_events = 0;
static volatile LONG g_d3d6_set_tex_fails = 0;
static volatile LONG g_d3d6_tss_fails = 0;
static volatile LONG g_d3d6_validate_calls = 0;
static volatile LONG g_d3d6_colorkey_calls = 0;
static volatile LONG g_d3d6_state_lock = 0;
static void *g_d3d6_seen_tex[Y2K_D3D6_SET_TEX_SEEN_CAP];
static unsigned g_d3d6_seen_tex_count = 0;
static void *g_d3d6_last_tex[Y2K_D3D6_MAX_STAGES];
static DWORD g_d3d6_addr_u[Y2K_D3D6_MAX_STAGES];
static DWORD g_d3d6_addr_v[Y2K_D3D6_MAX_STAGES];
static volatile LONG g_dd_flip_samples = 0;
static volatile LONG g_dd_blt_samples = 0;
static volatile LONG g_dd_bltfast_samples = 0;
static volatile LONG g_dd_setpal_samples = 0;
static volatile LONG g_dd_pal_entries_samples = 0;
static volatile LONG g_dd_pal_last_nonzero = -1;
static volatile LONG g_dd_ovl_samples = 0;
static volatile LONG g_dd_vblank_samples = 0;
static volatile LONG g_dd_mci_records = 0;
static volatile LONG g_dd_mci_status_samples = 0;
static volatile LONG g_dd_mci_cmd_hooked = 0;
static volatile LONG g_dd_mci_str_hooked = 0;
static volatile LONG g_dd_uses_flip = 0;
static volatile LONG g_dd_mode_w = 0;
static volatile LONG g_dd_mode_h = 0;
static volatile LONG g_dd_mode_bpp = 0;

static volatile LONG g_dd_track_lock = 0;
static void *g_primary_surfaces[Y2K_DDRAW_TRACKED_SURFACES];
static unsigned g_primary_surface_next = 0;
static void *g_backbuffer_surfaces[Y2K_DDRAW_TRACKED_SURFACES];
static unsigned g_backbuffer_surface_next = 0;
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

static int dd_trace_tex_line(const char *msg)
{
    LONG rec;
    if (!msg || !y2kbox_d3d9_trace_enabled()) {
        return 0;
    }
    rec = InterlockedIncrement(&g_dd_tex_records);
    if (rec > Y2K_DDRAW_TRACE_TEX_LIMIT) {
        return 0;
    }
    y2kbox_d3d9_trace_write(msg);
    return 1;
}

static void d3d6_trace_line(const char *msg)
{
    LONG rec;
    if (!msg || !y2kbox_d3d9_trace_enabled()) {
        return;
    }
    rec = InterlockedIncrement(&g_d3d6_trace_records);
    if (rec > Y2K_D3D6_TRACE_MAX_RECORDS) {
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
    if (d->dwFlags & Y2K_DDSD_MIPMAPCOUNT) {
        out->mip_count = d->dwMipMapCount;
    }
    if (d->dwFlags & Y2K_DDSD_CKSRCBLT) {
        out->ck_src_low = d->ddckCKSrcBlt[0];
        out->ck_src_high = d->ddckCKSrcBlt[1];
    }
    if (d->dwFlags & Y2K_DDSD_CAPS) {
        out->caps = d->dwCaps;
    }
    if (d->dwSize >= sizeof(Y2K_DDSURFACEDESC2)) {
        const Y2K_DDSURFACEDESC2 *d2 = (const Y2K_DDSURFACEDESC2 *)raw_desc;
        out->caps2 = d2->dwCaps2;
    }
    if ((d->dwFlags & Y2K_DDSD_PIXELFORMAT) &&
        d->ddpfPixelFormat.dwSize >= sizeof(Y2K_DDPIXELFORMAT)) {
        out->pf_flags = d->ddpfPixelFormat.dwFlags;
        if (out->pf_flags & Y2K_DDPF_FOURCC) {
            out->fourcc = d->ddpfPixelFormat.dwFourCC;
        }
        out->bpp = d->ddpfPixelFormat.dwBitCount;
        out->r_mask = d->ddpfPixelFormat.dwRBitMask;
        out->g_mask = d->ddpfPixelFormat.dwGBitMask;
        out->b_mask = d->ddpfPixelFormat.dwBBitMask;
        out->a_mask = d->ddpfPixelFormat.dwABitMask;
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

static void dd_record_backbuffer_surface(void *surf)
{
    unsigned i;
    if (!surf) {
        return;
    }
    dd_lock_acquire(&g_dd_track_lock);
    for (i = 0; i < Y2K_DDRAW_TRACKED_SURFACES; i++) {
        if (g_backbuffer_surfaces[i] == surf) {
            dd_lock_release(&g_dd_track_lock);
            return;
        }
    }
    g_backbuffer_surfaces[g_backbuffer_surface_next % Y2K_DDRAW_TRACKED_SURFACES] = surf;
    g_backbuffer_surface_next++;
    dd_lock_release(&g_dd_track_lock);
}

static int dd_is_backbuffer_surface(const void *surf)
{
    unsigned i;
    int found = 0;
    if (!surf) {
        return 0;
    }
    dd_lock_acquire(&g_dd_track_lock);
    for (i = 0; i < Y2K_DDRAW_TRACKED_SURFACES; i++) {
        if (g_backbuffer_surfaces[i] == surf) {
            found = 1;
            break;
        }
    }
    dd_lock_release(&g_dd_track_lock);
    return found;
}

static DWORD dd_palette_count_from_flags(DWORD flags)
{
    if (flags & Y2K_DDPCAPS_8BIT) {
        return 256u;
    }
    if (flags & Y2K_DDPCAPS_4BIT) {
        return 16u;
    }
    if (flags & Y2K_DDPCAPS_2BIT) {
        return 4u;
    }
    if (flags & Y2K_DDPCAPS_1BIT) {
        return 2u;
    }
    return 0u;
}

static long dd_count_palette_nonzero(const void *raw_entries, DWORD count)
{
    const Y2K_PALETTEENTRY *entries = (const Y2K_PALETTEENTRY *)raw_entries;
    DWORD i;
    DWORD limit;
    long nonzero = 0;
    if (!entries || count == 0) {
        return -1;
    }
    limit = count > 256u ? 256u : count;
    for (i = 0; i < limit; i++) {
        if ((entries[i].peRed | entries[i].peGreen | entries[i].peBlue) != 0) {
            nonzero++;
        }
    }
    return nonzero;
}

static void dd_sanitize_ascii(const char *in, char *out, size_t out_size)
{
    size_t i = 0;
    if (!out || out_size == 0) {
        return;
    }
    if (!in) {
        out[0] = '\0';
        return;
    }
    while (i + 1 < out_size && in[i] != '\0') {
        unsigned char c = (unsigned char)in[i];
        out[i] = (c >= 32 && c < 127 && c != '"') ? (char)c : ' ';
        i++;
    }
    out[i] = '\0';
}

static void dd_extract_basename_a(const char *path, char *out, size_t out_size)
{
    const char *base = path;
    const char *p;
    if (!out || out_size == 0) {
        return;
    }
    if (!path || !path[0]) {
        y2kbox_copy_str(out, out_size, "unknown");
        return;
    }
    for (p = path; *p; p++) {
        if (*p == '\\' || *p == '/') {
            base = p + 1;
        }
    }
    dd_sanitize_ascii(base[0] ? base : path, out, out_size);
}

static DWORD dd_pe_image_size(const void *mod_base)
{
    const unsigned char *b = (const unsigned char *)mod_base;
    DWORD lfanew;
    DWORD sig;
    DWORD size_of_image;
    if (!b) {
        return 0;
    }
    if (b[0] != 'M' || b[1] != 'Z') {
        return 0;
    }
    memcpy(&lfanew, b + 0x3Cu, sizeof(lfanew));
    if (lfanew < 0x40u || lfanew > 0x1000u) {
        return 0;
    }
    memcpy(&sig, b + lfanew, sizeof(sig));
    if (sig != 0x00004550u) { /* "PE\0\0" */
        return 0;
    }
    /* OptionalHeader begins at lfanew + 24; SizeOfImage is at +56 in PE32/PE32+. */
    memcpy(&size_of_image, b + lfanew + 24u + 56u, sizeof(size_of_image));
    return size_of_image;
}

static void dd_record_module_entry(const char *tag, uintptr_t base,
                                   DWORD size, const char *name)
{
    unsigned i;
    char line[384];
    char clean_name[128];
    if (!base || !y2kbox_d3d9_trace_enabled()) {
        return;
    }
    dd_lock_acquire(&g_mod_map_lock);
    if (g_seen_module_count >= Y2K_DDRAW_MODULE_CAP) {
        dd_lock_release(&g_mod_map_lock);
        return;
    }
    for (i = 0; i < g_seen_module_count; i++) {
        if (g_seen_module_bases[i] == base) {
            dd_lock_release(&g_mod_map_lock);
            return;
        }
    }
    g_seen_module_bases[g_seen_module_count++] = base;
    dd_lock_release(&g_mod_map_lock);

    dd_extract_basename_a(name, clean_name, sizeof(clean_name));
    snprintf(line, sizeof(line),
             "mod-map(%s): base=0x%08lX size=0x%08lX name=%s",
             tag ? tag : "ddraw",
             (unsigned long)base,
             (unsigned long)size,
             clean_name);
    y2kbox_d3d9_trace_write(line);
}

int y2kbox_ddraw_trace_is_active(void)
{
    return InterlockedCompareExchange(&g_dd_attached, 0, 0) != 0 &&
           y2kbox_d3d9_trace_enabled();
}

void y2kbox_ddraw_trace_record_module_a(const char *tag, void *mod_base,
                                        const char *name_hint)
{
    if (!mod_base || ((uintptr_t)mod_base & 3u) != 0 || !y2kbox_ddraw_trace_is_active()) {
        return;
    }
    dd_record_module_entry(tag, (uintptr_t)mod_base,
                           dd_pe_image_size(mod_base), name_hint);
}

void y2kbox_ddraw_trace_record_module_w(const char *tag, void *mod_base,
                                        const WCHAR *name_hint,
                                        size_t name_chars)
{
    char ascii[256];
    size_t i;
    if (!mod_base || ((uintptr_t)mod_base & 3u) != 0 || !y2kbox_ddraw_trace_is_active()) {
        return;
    }
    ascii[0] = '\0';
    if (name_hint) {
        for (i = 0; i + 1 < sizeof(ascii); i++) {
            WCHAR wc;
            if (name_chars != 0 && i >= name_chars) {
                break;
            }
            wc = name_hint[i];
            if (wc == 0) {
                break;
            }
            ascii[i] = (wc < 128) ? (char)wc : '?';
        }
        ascii[i] = '\0';
    }
    dd_record_module_entry(tag, (uintptr_t)mod_base,
                           dd_pe_image_size(mod_base), ascii);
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

/* ---- Opt-in IDirectDrawPalette::SetEntries hook (vtable slot 6) ---- */

typedef HRESULT (WINAPI *PFN_DDPal_SetEntries)(
    void *self, DWORD flags, DWORD start, DWORD count, const void *entries);

static void *g_orig_DDPal_SetEntries = NULL;

static HRESULT WINAPI hook_DDPal_SetEntries(
    void *self, DWORD flags, DWORD start, DWORD count, const void *entries)
{
    PFN_DDPal_SetEntries orig = (PFN_DDPal_SetEntries)g_orig_DDPal_SetEntries;
    HRESULT hr = orig ? orig(self, flags, start, count, entries) : E_FAIL;
    if (y2kbox_d3d9_trace_enabled()) {
        long nz = dd_count_palette_nonzero(entries, count);
        LONG state = (nz > 0) ? 1 : ((nz == 0) ? 0 : -1);
        LONG prev = (state >= 0) ? InterlockedExchange(&g_dd_pal_last_nonzero, state) : -1;
        int transitioned = (state >= 0 && prev != state);
        if (FAILED(hr)) {
            if (dd_should_log_failure()) {
                char buf[224];
                snprintf(buf, sizeof(buf),
                         "DDPal::SetEntries FAIL(pal=%p flg=0x%lX start=%lu cnt=%lu nz=%ld) -> 0x%08lX",
                         self, (unsigned long)flags, (unsigned long)start,
                         (unsigned long)count, nz, (unsigned long)hr);
                dd_trace_line(buf);
            }
        } else if (transitioned ||
                   InterlockedIncrement(&g_dd_pal_entries_samples) <= Y2K_DDRAW_TRACE_HOT_SAMPLE) {
            char buf[224];
            snprintf(buf, sizeof(buf),
                     "DDPal::SetEntries(pal=%p flg=0x%lX start=%lu cnt=%lu nz=%ld) -> 0x%08lX",
                     self, (unsigned long)flags, (unsigned long)start,
                     (unsigned long)count, nz, (unsigned long)hr);
            dd_trace_line(buf);
        }
    }
    return hr;
}

static void attach_ddpal_if_tracing(void *pal)
{
    if (!pal || !y2kbox_d3d9_trace_enabled()) {
        return;
    }
    y2kbox_patch_vtable_slot(pal, 6, (void *)hook_DDPal_SetEntries,
                             &g_orig_DDPal_SetEntries);
}

/* ---- Opt-in winmm.dll MCI tracing (dormant unless C:\y2kbox_d3d9_trace.txt exists) ---- */

typedef DWORD (WINAPI *PFN_mciSendCommandA)(
    UINT dev_id, UINT msg, uintptr_t flags, uintptr_t param);
typedef DWORD (WINAPI *PFN_mciSendStringA)(
    LPCSTR cmd, LPSTR ret_buf, UINT ret_len, HWND cb);

static void *g_orig_mciSendCommandA = NULL;
static void *g_orig_mciSendStringA = NULL;

static const char *dd_mci_msg_name(UINT msg)
{
    switch (msg) {
    case Y2K_MCI_OPEN:   return "MCI_OPEN";
    case Y2K_MCI_CLOSE:  return "MCI_CLOSE";
    case Y2K_MCI_PLAY:   return "MCI_PLAY";
    case Y2K_MCI_SEEK:   return "MCI_SEEK";
    case Y2K_MCI_STOP:   return "MCI_STOP";
    case Y2K_MCI_PAUSE:  return "MCI_PAUSE";
    case Y2K_MCI_STATUS: return "MCI_STATUS";
    case Y2K_MCI_SET:    return "MCI_SET";
    case Y2K_MCI_CUE:    return "MCI_CUE";
    case Y2K_MCI_WINDOW: return "MCI_WINDOW";
    case Y2K_MCI_PUT:    return "MCI_PUT";
    case Y2K_MCI_WHERE:  return "MCI_WHERE";
    case Y2K_MCI_UPDATE: return "MCI_UPDATE";
    default:             return NULL;
    }
}

static DWORD WINAPI hook_mciSendCommandA(
    UINT dev_id, UINT msg, uintptr_t flags, uintptr_t param)
{
    PFN_mciSendCommandA orig = (PFN_mciSendCommandA)g_orig_mciSendCommandA;
    DWORD err = orig ? orig(dev_id, msg, flags, param) : 1u;
    if (y2kbox_d3d9_trace_enabled()) {
        int is_status = (msg == Y2K_MCI_STATUS);
        int should_log = 0;
        if (err != 0) {
            should_log = dd_should_log_failure();
        } else if (is_status) {
            should_log = (InterlockedIncrement(&g_dd_mci_status_samples) <= Y2K_DDRAW_MCI_STATUS_SAMPLE) &&
                         (InterlockedIncrement(&g_dd_mci_records) <= Y2K_DDRAW_MCI_TRACE_LIMIT);
        } else {
            should_log = (InterlockedIncrement(&g_dd_mci_records) <= Y2K_DDRAW_MCI_TRACE_LIMIT);
        }
        if (msg == Y2K_MCI_OPEN || msg == Y2K_MCI_PLAY) {
            dd_trace_user_module_map("mci");
        }
        if (should_log) {
            const char *mname = dd_mci_msg_name(msg);
            char mbuf[24];
            char buf[384];
            if (!mname) {
                snprintf(mbuf, sizeof(mbuf), "0x%04X", msg);
                mname = mbuf;
            }
            if (msg == Y2K_MCI_OPEN && param > 0xFFFFu) {
                const Y2K_MCI_OPEN_PARMSA *op = (const Y2K_MCI_OPEN_PARMSA *)param;
                char tbuf[64] = "";
                char ebuf[128] = "";
                if ((flags & Y2K_MCI_OPEN_TYPE) && !(flags & Y2K_MCI_OPEN_TYPE_ID) &&
                    (uintptr_t)op->lpstrDeviceType > 0xFFFFu) {
                    dd_sanitize_ascii(op->lpstrDeviceType, tbuf, sizeof(tbuf));
                }
                if ((flags & Y2K_MCI_OPEN_ELEMENT) && !(flags & Y2K_MCI_OPEN_ELEMENT_ID) &&
                    (uintptr_t)op->lpstrElementName > 0xFFFFu) {
                    dd_sanitize_ascii(op->lpstrElementName, ebuf, sizeof(ebuf));
                }
                snprintf(buf, sizeof(buf),
                         "MCI::SendCommandA(dev=%u msg=%s flg=0x%lX out_dev=%u type=\"%s\" elem=\"%s\") -> err=0x%08lX",
                         dev_id, mname, (unsigned long)flags, op->wDeviceID,
                         tbuf, ebuf, (unsigned long)err);
            } else {
                snprintf(buf, sizeof(buf),
                         "MCI::SendCommandA(dev=%u msg=%s flg=0x%lX) -> err=0x%08lX",
                         dev_id, mname, (unsigned long)flags, (unsigned long)err);
            }
            dd_trace_line(buf);
        }
    }
    return err;
}

static DWORD WINAPI hook_mciSendStringA(
    LPCSTR cmd, LPSTR ret_buf, UINT ret_len, HWND cb)
{
    PFN_mciSendStringA orig = (PFN_mciSendStringA)g_orig_mciSendStringA;
    DWORD err = orig ? orig(cmd, ret_buf, ret_len, cb) : 1u;
    if (y2kbox_d3d9_trace_enabled()) {
        int should_log = (err != 0) ?
            dd_should_log_failure() :
            (InterlockedIncrement(&g_dd_mci_records) <= Y2K_DDRAW_MCI_TRACE_LIMIT);
        dd_trace_user_module_map("mci");
        if (should_log) {
            char cbuf[128];
            char rbuf[48] = "";
            char buf[320];
            dd_sanitize_ascii(cmd, cbuf, sizeof(cbuf));
            if (err == 0 && ret_buf && ret_len > 0 && ret_buf[0] != '\0') {
                dd_sanitize_ascii(ret_buf, rbuf, sizeof(rbuf));
            }
            snprintf(buf, sizeof(buf),
                     "MCI::SendStringA(cmd=\"%s\" ret=\"%s\") -> err=0x%08lX",
                     cbuf, rbuf, (unsigned long)err);
            dd_trace_line(buf);
        }
    }
    return err;
}

void y2kbox_ddraw_trace_try_hook_mci_fns(void *mci_cmd_fn, void *mci_str_fn)
{
    if (!y2kbox_d3d9_trace_enabled()) {
        return;
    }
    if (mci_cmd_fn && InterlockedCompareExchange(&g_dd_mci_cmd_hooked, 1, 0) == 0) {
        if (!y2kbox_install_hotpatch(mci_cmd_fn, (void *)hook_mciSendCommandA,
                                     &g_orig_mciSendCommandA)) {
            InterlockedExchange(&g_dd_mci_cmd_hooked, 0);
        }
    }
    if (mci_str_fn && InterlockedCompareExchange(&g_dd_mci_str_hooked, 1, 0) == 0) {
        if (!y2kbox_install_hotpatch(mci_str_fn, (void *)hook_mciSendStringA,
                                     &g_orig_mciSendStringA)) {
            InterlockedExchange(&g_dd_mci_str_hooked, 0);
        }
    }
}

void y2kbox_ddraw_trace_try_hook_winmm(HMODULE winmm_mod)
{
    void *cmd_fn;
    void *str_fn;
    if (!y2kbox_d3d9_trace_enabled()) {
        return;
    }
    if (InterlockedCompareExchange(&g_dd_mci_cmd_hooked, 0, 0) != 0 &&
        InterlockedCompareExchange(&g_dd_mci_str_hooked, 0, 0) != 0) {
        return;
    }
    if (!winmm_mod) {
        winmm_mod = GetModuleHandleA("winmm.dll");
    }
    if (!winmm_mod) {
        return;
    }
    cmd_fn = (void *)GetProcAddress(winmm_mod, "mciSendCommandA");
    str_fn = (void *)GetProcAddress(winmm_mod, "mciSendStringA");
    y2kbox_ddraw_trace_try_hook_mci_fns(cmd_fn, str_fn);
}

/* ---- IDirectDrawSurface* hooks (separate orig slots for DDS1, DDS4, DDS7) ---- */
typedef HRESULT (WINAPI *PFN_DDS_Blt)(
    void *self, LPRECT dst_rect, void *src_surf, LPRECT src_rect,
    DWORD flags, void *bltfx);
typedef HRESULT (WINAPI *PFN_DDS_BltFast)(
    void *self, DWORD x, DWORD y, void *src_surf, LPRECT src_rect, DWORD trans);
typedef HRESULT (WINAPI *PFN_DDS_Flip)(
    void *self, void *target_override, DWORD flags);
typedef HRESULT (WINAPI *PFN_DDS_GetAttachedSurface)(
    void *self, void *caps_ptr, void **out_surf);
typedef HRESULT (WINAPI *PFN_DDS_Lock)(
    void *self, LPRECT rect, void *desc, DWORD flags, HANDLE event);
typedef HRESULT (WINAPI *PFN_DDS_Restore)(void *self);
typedef HRESULT (WINAPI *PFN_DDS_SetColorKey)(
    void *self, DWORD flags, const DWORD *ck);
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
    int is_bb = dd_is_backbuffer_surface(self);
    y2kbox_d3d_perf_record_ddraw_blt(dur);
    if (FAILED(hr)) {
        if (dd_should_log_failure()) {
            char buf[256];
            snprintf(buf, sizeof(buf),
                     "DDS%u::BltFast FAIL(self=%p pri=%d bb=%d xy=%lu,%lu src=%p tr=0x%lX) -> 0x%08lX",
                     surf_ver, self, is_primary, is_bb, (unsigned long)x, (unsigned long)y,
                     src_surf, (unsigned long)trans, (unsigned long)hr);
            dd_trace_line(buf);
        }
    } else if ((is_primary || is_bb) && y2kbox_d3d9_trace_enabled() &&
               InterlockedIncrement(&g_dd_bltfast_samples) <= Y2K_DDRAW_TRACE_HOT_SAMPLE) {
        char buf[256];
        snprintf(buf, sizeof(buf),
                 "DDS%u::BltFast(self=%p pri=%d bb=%d xy=%lu,%lu src=%p tr=0x%lX) -> 0x%08lX",
                 surf_ver, self, is_primary, is_bb, (unsigned long)x, (unsigned long)y,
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
    if (SUCCEEDED(hr) && pal) {
        attach_ddpal_if_tracing(pal);
    }
}

static void attach_dds_for_dd_ver(unsigned dd_ver, void *surf);

static void handle_dds_get_attached_after(
    unsigned surf_ver, void *self, const void *caps_ptr, void **out_surf, HRESULT hr)
{
    DWORD caps = caps_ptr ? *(const DWORD *)caps_ptr : 0u;
    void *surf = (SUCCEEDED(hr) && out_surf) ? *out_surf : NULL;
    if (y2kbox_d3d9_trace_enabled()) {
        char buf[224];
        snprintf(buf, sizeof(buf),
                 "DDS%u::GetAttachedSurface(self=%p pri=%d caps=0x%lX) -> hr=0x%08lX surf=%p",
                 surf_ver, self, dd_is_primary_surface(self),
                 (unsigned long)caps, (unsigned long)hr, surf);
        dd_trace_line(buf);
    }
    if (surf) {
        if ((caps & Y2K_DDSCAPS_BACKBUFFER) || dd_is_primary_surface(self)) {
            dd_record_backbuffer_surface(surf);
        }
        attach_dds_for_dd_ver(surf_ver, surf);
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

static void handle_dds_set_colorkey_after(
    unsigned surf_ver, void *self, DWORD flags, const DWORD *ck, HRESULT hr)
{
    if (!y2kbox_d3d9_trace_enabled()) {
        return;
    }
    if (FAILED(hr)) {
        if (dd_should_log_failure()) {
            char buf[224];
            snprintf(buf, sizeof(buf),
                     "DDS%u::SetColorKey FAIL(self=%p flg=0x%lX lo=0x%lX hi=0x%lX) -> 0x%08lX",
                     surf_ver, self, (unsigned long)flags,
                     ck ? (unsigned long)ck[0] : 0ul,
                     ck ? (unsigned long)ck[1] : 0ul,
                     (unsigned long)hr);
            y2kbox_d3d9_trace_write(buf);
        }
    } else if (InterlockedIncrement(&g_d3d6_colorkey_calls) <= 128) {
        char buf[224];
        snprintf(buf, sizeof(buf),
                 "DDS%u::SetColorKey(self=%p flg=0x%lX lo=0x%lX hi=0x%lX) -> 0x%08lX",
                 surf_ver, self, (unsigned long)flags,
                 ck ? (unsigned long)ck[0] : 0ul,
                 ck ? (unsigned long)ck[1] : 0ul,
                 (unsigned long)hr);
        d3d6_trace_line(buf);
    }
}

#define DEFINE_DDS_HOOKS(VER) \
    static void *g_orig_DDS##VER##_Blt; \
    static void *g_orig_DDS##VER##_BltFast; \
    static void *g_orig_DDS##VER##_Flip; \
    static void *g_orig_DDS##VER##_GetAttachedSurface; \
    static void *g_orig_DDS##VER##_Lock; \
    static void *g_orig_DDS##VER##_Restore; \
    static void *g_orig_DDS##VER##_SetColorKey; \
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
    static HRESULT WINAPI hook_DDS##VER##_GetAttachedSurface( \
        void *self, void *caps_ptr, void **out_surf) \
    { \
        PFN_DDS_GetAttachedSurface orig = (PFN_DDS_GetAttachedSurface)g_orig_DDS##VER##_GetAttachedSurface; \
        HRESULT hr = orig ? orig(self, caps_ptr, out_surf) : E_FAIL; \
        handle_dds_get_attached_after(VER, self, caps_ptr, out_surf, hr); \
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
    static HRESULT WINAPI hook_DDS##VER##_SetColorKey( \
        void *self, DWORD flags, const DWORD *ck) \
    { \
        PFN_DDS_SetColorKey orig = (PFN_DDS_SetColorKey)g_orig_DDS##VER##_SetColorKey; \
        HRESULT hr = orig ? orig(self, flags, ck) : E_FAIL; \
        handle_dds_set_colorkey_after(VER, self, flags, ck, hr); \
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
        y2kbox_patch_vtable_slot(surf, 11, (void *)hook_DDS##VER##_Flip,               &g_orig_DDS##VER##_Flip); \
        y2kbox_patch_vtable_slot(surf, 12, (void *)hook_DDS##VER##_GetAttachedSurface, &g_orig_DDS##VER##_GetAttachedSurface); \
        y2kbox_patch_vtable_slot(surf, 25, (void *)hook_DDS##VER##_Lock,          &g_orig_DDS##VER##_Lock); \
        y2kbox_patch_vtable_slot(surf, 27, (void *)hook_DDS##VER##_Restore,       &g_orig_DDS##VER##_Restore); \
        y2kbox_patch_vtable_slot(surf, 29, (void *)hook_DDS##VER##_SetColorKey,   &g_orig_DDS##VER##_SetColorKey); \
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

/* ---- Opt-in D3D6 (IDirect3D3 / IDirect3DDevice3) trace hooks ---- */

typedef HRESULT (WINAPI *PFN_D3D3_CreateDevice)(
    void *self, const GUID *rclsid, void *dds, void **out_dev, void *outer);
typedef HRESULT (WINAPI *PFN_D3D3Dev_SetTexture)(
    void *self, DWORD stage, void *tex);
typedef HRESULT (WINAPI *PFN_D3D3Dev_SetTextureStageState)(
    void *self, DWORD stage, DWORD state, DWORD value);
typedef HRESULT (WINAPI *PFN_D3D3Dev_ValidateDevice)(
    void *self, DWORD *num_passes);

static void *g_orig_D3D3_CreateDevice = NULL;
static void *g_orig_D3D3Dev_SetTexture = NULL;
static void *g_orig_D3D3Dev_SetTextureStageState = NULL;
static void *g_orig_D3D3Dev_ValidateDevice = NULL;

static void d3d6_format_guid(const GUID *g, char out[48])
{
    if (!g) {
        y2kbox_copy_str(out, 48, "NULL");
        return;
    }
    snprintf(out, 48,
             "%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
             (unsigned long)g->Data1, (unsigned)g->Data2, (unsigned)g->Data3,
             (unsigned)g->Data4[0], (unsigned)g->Data4[1],
             (unsigned)g->Data4[2], (unsigned)g->Data4[3],
             (unsigned)g->Data4[4], (unsigned)g->Data4[5],
             (unsigned)g->Data4[6], (unsigned)g->Data4[7]);
}

static int d3d6_record_tex_if_new(void *tex)
{
    unsigned i;
    int is_new = 0;
    dd_lock_acquire(&g_d3d6_state_lock);
    for (i = 0; i < g_d3d6_seen_tex_count; i++) {
        if (g_d3d6_seen_tex[i] == tex) {
            dd_lock_release(&g_d3d6_state_lock);
            return 0;
        }
    }
    if (g_d3d6_seen_tex_count < Y2K_D3D6_SET_TEX_SEEN_CAP) {
        g_d3d6_seen_tex[g_d3d6_seen_tex_count++] = tex;
        is_new = 1;
    }
    dd_lock_release(&g_d3d6_state_lock);
    return is_new;
}

static HRESULT WINAPI hook_D3D3Dev_SetTexture(void *self, DWORD stage, void *tex)
{
    PFN_D3D3Dev_SetTexture orig = (PFN_D3D3Dev_SetTexture)g_orig_D3D3Dev_SetTexture;
    void *prev = NULL;
    DWORD addr_u = 0, addr_v = 0;
    HRESULT hr = orig ? orig(self, stage, tex) : E_FAIL;
    if (!y2kbox_d3d9_trace_enabled()) {
        return hr;
    }
    if (stage < Y2K_D3D6_MAX_STAGES) {
        dd_lock_acquire(&g_d3d6_state_lock);
        prev = g_d3d6_last_tex[stage];
        addr_u = g_d3d6_addr_u[stage];
        addr_v = g_d3d6_addr_v[stage];
        if (SUCCEEDED(hr)) {
            g_d3d6_last_tex[stage] = tex;
        }
        dd_lock_release(&g_d3d6_state_lock);
    }
    if (FAILED(hr)) {
        if (InterlockedIncrement(&g_d3d6_set_tex_fails) <= Y2K_DDRAW_TRACE_FAIL_LIMIT) {
            char buf[224];
            snprintf(buf, sizeof(buf),
                     "D3D6::SetTexture FAIL(dev=%p st=%lu tex=%p prev=%p) -> 0x%08lX",
                     self, (unsigned long)stage, tex, prev, (unsigned long)hr);
            y2kbox_d3d9_trace_write(buf);
        }
        return hr;
    }
    if (stage == 0 && tex != prev &&
        (addr_u == Y2K_D3DTADDRESS_CLAMP || addr_v == Y2K_D3DTADDRESS_CLAMP) &&
        InterlockedIncrement(&g_d3d6_clamp_tex_events) <= Y2K_D3D6_CLAMP_TRACE_LIMIT) {
        char buf[224];
        snprintf(buf, sizeof(buf),
                 "D3D6::SetTexture CLAMP(dev=%p st=%lu tex=%p prev=%p u=%lu v=%lu) -> 0x%08lX",
                 self, (unsigned long)stage, tex, prev,
                 (unsigned long)addr_u, (unsigned long)addr_v, (unsigned long)hr);
        d3d6_trace_line(buf);
    }
    if (!tex) {
        if (prev && InterlockedIncrement(&g_d3d6_set_tex_nulls) <= Y2K_D3D6_SET_TEX_NULL_LIMIT) {
            char buf[224];
            snprintf(buf, sizeof(buf),
                     "D3D6::SetTexture(dev=%p st=%lu tex=NULL prev=%p u=%lu v=%lu) -> 0x%08lX",
                     self, (unsigned long)stage, prev,
                     (unsigned long)addr_u, (unsigned long)addr_v, (unsigned long)hr);
            d3d6_trace_line(buf);
        }
    } else if (d3d6_record_tex_if_new(tex)) {
        char buf[192];
        snprintf(buf, sizeof(buf),
                 "D3D6::SetTexture(dev=%p st=%lu tex=%p) -> 0x%08lX",
                 self, (unsigned long)stage, tex, (unsigned long)hr);
        d3d6_trace_line(buf);
    }
    return hr;
}

static HRESULT WINAPI hook_D3D3Dev_SetTextureStageState(
    void *self, DWORD stage, DWORD state, DWORD value)
{
    PFN_D3D3Dev_SetTextureStageState orig =
        (PFN_D3D3Dev_SetTextureStageState)g_orig_D3D3Dev_SetTextureStageState;
    HRESULT hr = orig ? orig(self, stage, state, value) : E_FAIL;
    if (!y2kbox_d3d9_trace_enabled()) {
        return hr;
    }
    if (FAILED(hr)) {
        if (InterlockedIncrement(&g_d3d6_tss_fails) <= 32) {
            char buf[224];
            snprintf(buf, sizeof(buf),
                     "D3D6::SetTSS FAIL(dev=%p st=%lu name=%lu val=0x%lX) -> 0x%08lX",
                     self, (unsigned long)stage, (unsigned long)state,
                     (unsigned long)value, (unsigned long)hr);
            y2kbox_d3d9_trace_write(buf);
        }
        return hr;
    }
    if (stage < Y2K_D3D6_MAX_STAGES &&
        (state == Y2K_D3DTSS_ADDRESS || state == Y2K_D3DTSS_ADDRESSU ||
         state == Y2K_D3DTSS_ADDRESSV)) {
        void *cur_tex = NULL;
        dd_lock_acquire(&g_d3d6_state_lock);
        if (state == Y2K_D3DTSS_ADDRESS || state == Y2K_D3DTSS_ADDRESSU) {
            g_d3d6_addr_u[stage] = value;
        }
        if (state == Y2K_D3DTSS_ADDRESS || state == Y2K_D3DTSS_ADDRESSV) {
            g_d3d6_addr_v[stage] = value;
        }
        cur_tex = g_d3d6_last_tex[stage];
        dd_lock_release(&g_d3d6_state_lock);
        if (stage == 0 && value == Y2K_D3DTADDRESS_CLAMP &&
            InterlockedIncrement(&g_d3d6_clamp_tss_events) <= Y2K_D3D6_CLAMP_TRACE_LIMIT) {
            char buf[224];
            snprintf(buf, sizeof(buf),
                     "D3D6::SetTSS CLAMP(dev=%p st=%lu name=%lu val=%lu cur_tex=%p) -> 0x%08lX",
                     self, (unsigned long)stage, (unsigned long)state,
                     (unsigned long)value, cur_tex, (unsigned long)hr);
            d3d6_trace_line(buf);
        }
    }
    return hr;
}

static HRESULT WINAPI hook_D3D3Dev_ValidateDevice(void *self, DWORD *num_passes)
{
    PFN_D3D3Dev_ValidateDevice orig =
        (PFN_D3D3Dev_ValidateDevice)g_orig_D3D3Dev_ValidateDevice;
    DWORD passes = 0;
    HRESULT hr = orig ? orig(self, num_passes ? num_passes : &passes) : E_FAIL;
    if (y2kbox_d3d9_trace_enabled()) {
        DWORD out_p = num_passes ? *num_passes : passes;
        if (FAILED(hr)) {
            if (dd_should_log_failure()) {
                char buf[160];
                snprintf(buf, sizeof(buf),
                         "D3D6::ValidateDevice FAIL(passes=%lu) -> 0x%08lX",
                         (unsigned long)out_p, (unsigned long)hr);
                y2kbox_d3d9_trace_write(buf);
            }
        } else if (InterlockedIncrement(&g_d3d6_validate_calls) <= 32) {
            char buf[160];
            snprintf(buf, sizeof(buf),
                     "D3D6::ValidateDevice(passes=%lu) -> 0x%08lX",
                     (unsigned long)out_p, (unsigned long)hr);
            d3d6_trace_line(buf);
        }
    }
    return hr;
}

static void attach_d3d3_device_trace(void *dev)
{
    if (!dev || !y2kbox_d3d9_trace_enabled()) {
        return;
    }
    /* IDirect3DDevice3: SetTexture=38, SetTextureStageState=40, ValidateDevice=41 */
    y2kbox_patch_vtable_slot(dev, 38, (void *)hook_D3D3Dev_SetTexture,
                             &g_orig_D3D3Dev_SetTexture);
    y2kbox_patch_vtable_slot(dev, 40, (void *)hook_D3D3Dev_SetTextureStageState,
                             &g_orig_D3D3Dev_SetTextureStageState);
    y2kbox_patch_vtable_slot(dev, 41, (void *)hook_D3D3Dev_ValidateDevice,
                             &g_orig_D3D3Dev_ValidateDevice);
}

static HRESULT WINAPI hook_D3D3_CreateDevice(
    void *self, const GUID *rclsid, void *dds, void **out_dev, void *outer)
{
    PFN_D3D3_CreateDevice orig = (PFN_D3D3_CreateDevice)g_orig_D3D3_CreateDevice;
    HRESULT hr = orig ? orig(self, rclsid, dds, out_dev, outer) : E_FAIL;
    void *dev = (SUCCEEDED(hr) && out_dev) ? *out_dev : NULL;
    if (y2kbox_d3d9_trace_enabled()) {
        char buf[224], gbuf[48];
        d3d6_format_guid(rclsid, gbuf);
        snprintf(buf, sizeof(buf),
                 "D3D3::CreateDevice(clsid=%s dds=%p) -> hr=0x%08lX dev=%p",
                 gbuf, dds, (unsigned long)hr, dev);
        d3d6_trace_line(buf);
        if (dev) {
            unsigned i;
            dd_lock_acquire(&g_d3d6_state_lock);
            for (i = 0; i < Y2K_D3D6_MAX_STAGES; i++) {
                g_d3d6_last_tex[i] = NULL;
                g_d3d6_addr_u[i] = 0;
                g_d3d6_addr_v[i] = 0;
            }
            dd_lock_release(&g_d3d6_state_lock);
            InterlockedExchange(&g_d3d6_set_tex_nulls, 0);
            InterlockedExchange(&g_d3d6_clamp_tss_events, 0);
            InterlockedExchange(&g_d3d6_clamp_tex_events, 0);
            attach_d3d3_device_trace(dev);
        }
    }
    return hr;
}

static void attach_d3d3_trace(void *d3d3)
{
    if (!d3d3 || !y2kbox_d3d9_trace_enabled()) {
        return;
    }
    /* IDirect3D3::CreateDevice is vtable slot 8 */
    y2kbox_patch_vtable_slot(d3d3, 8, (void *)hook_D3D3_CreateDevice,
                             &g_orig_D3D3_CreateDevice);
}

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
    if (SUCCEEDED(hr) && ppv && *ppv && riid && y2kbox_d3d9_trace_enabled() &&
        memcmp(riid, &Y2K_DD_IID_IDirect3D3, sizeof(GUID)) == 0) {
        attach_d3d3_trace(*ppv);
    }
}

static void handle_dd_create_palette_after(
    unsigned dd_ver, DWORD flags, const void *entries, void **out, HRESULT hr)
{
    void *pal = (SUCCEEDED(hr) && out) ? *out : NULL;
    if (y2kbox_d3d9_trace_enabled()) {
        long nz = dd_count_palette_nonzero(entries, dd_palette_count_from_flags(flags));
        char buf[224];
        snprintf(buf, sizeof(buf),
                 "DD%u::CreatePalette(flg=0x%lX nz=%ld) -> hr=0x%08lX pal=%p",
                 dd_ver, (unsigned long)flags, nz, (unsigned long)hr, pal);
        dd_trace_line(buf);
        if (pal) {
            attach_ddpal_if_tracing(pal);
        }
    }
}

static void handle_dd_create_surface_after(
    unsigned dd_ver, const void *raw_desc, void **out, HRESULT hr)
{
    Y2KDDParsedDesc pd;
    void *surf = (SUCCEEDED(hr) && out) ? *out : NULL;

    dd_parse_surface_desc(raw_desc, &pd);
    if (y2kbox_d3d9_trace_enabled()) {
        char buf[512], fcc[16], ckbuf[48];
        int is_tex = (pd.caps & Y2K_DDSCAPS_TEXTURE) != 0;
        dd_format_fourcc(pd.fourcc, fcc);
        if (pd.flags & Y2K_DDSD_CKSRCBLT) {
            snprintf(ckbuf, sizeof(ckbuf), " cksrc=0x%lX..0x%lX",
                     (unsigned long)pd.ck_src_low,
                     (unsigned long)pd.ck_src_high);
        } else {
            ckbuf[0] = '\0';
        }
        if (FAILED(hr)) {
            if (dd_should_log_failure()) {
                snprintf(buf, sizeof(buf),
                         "DD%u::CreateSurface FAIL(flg=0x%lX caps=0x%lX caps2=0x%lX "
                         "%lux%lu bb=%lu mips=%lu pf=0x%lX fcc=%s bpp=%lu "
                         "rgba=0x%lX/0x%lX/0x%lX/0x%lX%s) -> hr=0x%08lX",
                         dd_ver, (unsigned long)pd.flags, (unsigned long)pd.caps,
                         (unsigned long)pd.caps2, (unsigned long)pd.width,
                         (unsigned long)pd.height, (unsigned long)pd.bb_count,
                         (unsigned long)pd.mip_count, (unsigned long)pd.pf_flags,
                         fcc, (unsigned long)pd.bpp, (unsigned long)pd.r_mask,
                         (unsigned long)pd.g_mask, (unsigned long)pd.b_mask,
                         (unsigned long)pd.a_mask, ckbuf, (unsigned long)hr);
                y2kbox_d3d9_trace_write(buf);
            }
        } else if (is_tex) {
            snprintf(buf, sizeof(buf),
                     "DD%u::CreateSurface TEX(flg=0x%lX caps=0x%lX caps2=0x%lX "
                     "%lux%lu mips=%lu pf=0x%lX fcc=%s bpp=%lu "
                     "rgba=0x%lX/0x%lX/0x%lX/0x%lX%s) -> hr=0x%08lX surf=%p",
                     dd_ver, (unsigned long)pd.flags, (unsigned long)pd.caps,
                     (unsigned long)pd.caps2, (unsigned long)pd.width,
                     (unsigned long)pd.height, (unsigned long)pd.mip_count,
                     (unsigned long)pd.pf_flags, fcc, (unsigned long)pd.bpp,
                     (unsigned long)pd.r_mask, (unsigned long)pd.g_mask,
                     (unsigned long)pd.b_mask, (unsigned long)pd.a_mask,
                     ckbuf, (unsigned long)hr, surf);
            if (!dd_trace_tex_line(buf) &&
                (pd.width >= 256 || pd.height >= 256) &&
                InterlockedIncrement(&g_dd_tex_large_records) <= Y2K_DDRAW_TRACE_TEX_LARGE_CAP) {
                snprintf(buf, sizeof(buf),
                         "DD%u::CreateSurface TEX-LARGE(flg=0x%lX caps=0x%lX caps2=0x%lX "
                         "%lux%lu mips=%lu pf=0x%lX fcc=%s bpp=%lu "
                         "rgba=0x%lX/0x%lX/0x%lX/0x%lX%s) -> hr=0x%08lX surf=%p",
                         dd_ver, (unsigned long)pd.flags, (unsigned long)pd.caps,
                         (unsigned long)pd.caps2, (unsigned long)pd.width,
                         (unsigned long)pd.height, (unsigned long)pd.mip_count,
                         (unsigned long)pd.pf_flags, fcc, (unsigned long)pd.bpp,
                         (unsigned long)pd.r_mask, (unsigned long)pd.g_mask,
                         (unsigned long)pd.b_mask, (unsigned long)pd.a_mask,
                         ckbuf, (unsigned long)hr, surf);
                y2kbox_d3d9_trace_write(buf);
            }
        } else {
            snprintf(buf, sizeof(buf),
                     "DD%u::CreateSurface(flg=0x%lX caps=0x%lX %lux%lu bb=%lu "
                     "pf=0x%lX fcc=%s bpp=%lu) -> hr=0x%08lX surf=%p",
                     dd_ver, (unsigned long)pd.flags, (unsigned long)pd.caps,
                     (unsigned long)pd.width, (unsigned long)pd.height,
                     (unsigned long)pd.bb_count, (unsigned long)pd.pf_flags,
                     fcc, (unsigned long)pd.bpp, (unsigned long)hr, surf);
            dd_trace_line(buf);
        }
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
        dd_trace_user_module_map("restore");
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
        handle_dd_create_palette_after(VER, flags, entries, out, hr); \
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
    InterlockedExchange(&g_dd_attached, 1);

    if (trace_on) {
        dd_trace_user_module_map("attach");
        y2kbox_ddraw_trace_try_hook_winmm(NULL);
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
