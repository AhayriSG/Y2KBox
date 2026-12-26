#ifndef Y2KBOX_DDRAW_P8_ABI_H
#define Y2KBOX_DDRAW_P8_ABI_H

/* Internal ABI definitions and shared state for the 8-bpp DirectDraw shim. */
#include "y2kbox_ddraw_p8_compat.h"
#include "y2kbox_d3d9_trace.h"
#include "y2kbox_gpu_patch.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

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
    DWORD dwSize, dwFlags, dwFourCC, dwBitCount;
    DWORD dwRBitMask, dwGBitMask, dwBBitMask, dwABitMask;
} DDP8_DDPIXELFORMAT;

typedef struct {
    DWORD dwSize, dwFlags, dwHeight, dwWidth, lPitch;
    DWORD dwBackBufferCount, dwMipMapCount, dwAlphaBitDepth, dwReserved;
    uint32_t lpSurface;
    DWORD ddckCKDestOverlay[2], ddckCKDestBlt[2];
    DWORD ddckCKSrcOverlay[2], ddckCKSrcBlt[2];
    DDP8_DDPIXELFORMAT ddpfPixelFormat;
    DWORD dwCaps;
} DDP8_DDSURFACEDESC;

typedef struct {
    DDP8_DDSURFACEDESC base;
    DWORD dwCaps2, dwCaps3, dwCaps4, dwTextureStage;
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
    unsigned pri_ver, bb_ver;
    int live_primary_ifaces;
    DWORD width, height, orig_caps, orig_bb_count;
    void *primary;
    unsigned bb_count;
    void *bb[DDP8_MAX_BACKBUFFERS];
    PFN_DDP8_Surf_Blt orig_pri_blt, orig_bb_blt;
    PFN_DDP8_Surf_Lock orig_pri_lock, orig_bb_lock;
    PFN_DDP8_Surf_Unlock orig_pri_unlock, orig_bb_unlock;
    PFN_DDP8_Release orig_bb_release;
    PFN_DDP8_Surf_Restore orig_bb_restore;
    PFN_DDP8_Surf_SetPalette orig_bb_set_palette;
    unsigned alias_count;
    DDP8Alias aliases[DDP8_MAX_ALIASES];
    int64_t next_flip_qpc, qpc_frame_interval;
} DDP8FlipChain;

extern const GUID DDP8_IID_IDirectDraw;
extern const GUID DDP8_IID_IDirectDraw2;
extern const GUID DDP8_IID_IDirectDraw4;
extern const GUID DDP8_IID_IDirectDraw7;
extern const GUID DDP8_IID_IDirectDrawSurface;
extern const GUID DDP8_IID_IDirectDrawSurface2;
extern const GUID DDP8_IID_IDirectDrawSurface3;
extern const GUID DDP8_IID_IDirectDrawSurface4;
extern const GUID DDP8_IID_IDirectDrawSurface7;

extern volatile LONG g_ddp8_active_chains;
extern DDP8FlipChain g_ddp8_chains[DDP8_MAX_CHAINS];
extern Y2KDDrawP8CompatStats g_ddp8_stats;

void ddp8_lock(void);
void ddp8_unlock(void);
void ddp8_copy_bytes(void *dst, const void *src, size_t n);
int ddp8_guid_eq(const GUID *a, const GUID *b);
void *ddp8_vtable_slot(void *com_obj, size_t slot);
int ddp8_desc_size_valid(const DDP8_DDSURFACEDESC *desc);
int ddp8_find_surface_locked(const void *surf, int *out_bb_index);
void ddp8_add_alias_locked(DDP8FlipChain *c, void *iface,
                           unsigned surf_ver, int bb_index);
void ddp8_trace_summary_if_enabled(void);

void ddp8_patch_surface_vtable(void *surf, unsigned surf_ver);
void ddp8_refresh_chain_bb_originals(DDP8FlipChain *c, unsigned surf_ver);

#endif /* Y2KBOX_DDRAW_P8_ABI_H */
