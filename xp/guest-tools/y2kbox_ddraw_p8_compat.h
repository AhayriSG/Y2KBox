/*
 * DirectDraw 8-bpp (SVGA3D_P8) compatibility shim for VMware Tools 10.0.12
 * (vmx_fb.dll) under Y2KBox.
 *
 * VMware's XDDM display driver (vmx_fb.dll) exhibits two distinct DirectDraw
 * HAL defects in 8-bpp palettized modes:
 *   1. For 8-bpp flipping primary chains (DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP),
 *      DdFlip does not rebind the active ScreenTarget between primary and back
 *      surfaces while ddraw.dll swaps their video-memory addresses. On odd
 *      frames, opaque DdBlt calls targeting the backbuffer hit the live screen
 *      target surface and emit premature mid-frame UPDATE_GB_SCREENTARGET
 *      presents before colorkeyed overlays and Flip() finish, causing UI
 *      flicker.
 *   2. Offscreen VRAM surfaces (DDSCAPS_OFFSCREENPLAIN) with widths that are
 *      not 4-byte aligned (e.g. 150x26, 150 % 4 == 2) can receive non-DWORD-
 *      aligned linear VRAM pitches, shifting odd scanlines horizontally during
 *      blits.
 *
 * This module applies a general DirectDraw 1-7 compatibility fix exclusively
 * on active VMware SVGA HAL adapters when an 8-bpp palettized mode/surface is
 * used (leaving 16/24/32-bpp, Direct3D, HEL/Level-3, and single-buffered 8-bpp
 * titles untouched):
 *   - Backs 8-bpp non-3D flipping primaries with a real single-buffered primary
 *     plus private system-memory backbuffer(s), presenting completed frames
 *     atomically in Flip() with 60 Hz pacing unless DDFLIP_NOVSYNC is set.
 *   - Places unplaced 8-bpp DDSCAPS_OFFSCREENPLAIN surfaces in system memory so
 *     ddraw.dll enforces standard DWORD-aligned scanline pitches and fast
 *     system-memory blits onto the backbuffer.
 */
#ifndef Y2KBOX_DDRAW_P8_COMPAT_H
#define Y2KBOX_DDRAW_P8_COMPAT_H

#include "y2kbox_gpu_patch.h"

typedef int (*Y2KDDrawIsVMwareHalFn)(void *dd_obj, unsigned dd_ver);

typedef struct {
    unsigned long flip_chains_created;
    unsigned long flip_chains_released;
    unsigned long flips_presented;
    unsigned long flips_blt_fallback;
    unsigned long offscreen_steered;
    unsigned long offscreen_fallback;
    unsigned long attached_queries;
    unsigned long flip_status_handled;
    unsigned long palette_mirrored;
    unsigned long restore_mirrored;
} Y2KDDrawP8CompatStats;

void y2kbox_ddraw_p8_compat_attach(void *dd_obj, unsigned dd_ver,
                                   Y2KDDrawIsVMwareHalFn is_vmware_hal_fn);
void y2kbox_ddraw_p8_compat_get_stats(Y2KDDrawP8CompatStats *out);

#endif /* Y2KBOX_DDRAW_P8_COMPAT_H */
