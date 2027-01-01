/*
 * Direct3D 6 color-keyed R5G6B5 managed texture compatibility shim for
 * VMware Tools 10.0.12 (vmx_fb.dll) under Y2KBox.
 *
 * Direct3D 9 removed legacy texture color keying, so VMware's XDDM/SVGA3D
 * driver stack fails to promote/upload 16-bpp R5G6B5 DDSCAPS2_TEXTUREMANAGE
 * textures created with DDSD_CKSRCBLT (leaving SVGA3D_TS_BIND_TEXTURE unbound
 * and causing solid-white geometry wherever those textures are drawn).
 *
 * This module applies a general DirectDraw 4/7 + Direct3D 6 compatibility fix
 * exclusively on active VMware SVGA HAL adapters:
 *   - Creates eligible DDSD_CKSRCBLT R5G6B5 DDSCAPS2_TEXTUREMANAGE textures
 *     (and their mip chains) as native A1R5G5B5 surfaces (first-class in
 *     VMware SVGA3D/D3D9), keeping an R5G6B5 shadow buffer for app Lock/Unlock,
 *     Blt/BltFast, and IDirect3DTexture2::Load updates.
 *   - Reports the original R5G6B5 format and DDSD_CKSRCBLT metadata back to
 *     the caller via GetPixelFormat, GetSurfaceDesc, and GetColorKey.
 *   - Converts color-keyed pixels to A=0 and opaque pixels to A=1 on upload,
 *     and enables alpha test (A > 127, ALPHAOP=SELECTARG1, ALPHAARG1=TEXTURE)
 *     only while a converted texture is bound on stage 0 and
 *     D3DRENDERSTATE_COLORKEYENABLE is non-zero, restoring the app's tracked
 *     state on unbind.
 */
#ifndef Y2KBOX_DDRAW_CK_COMPAT_H
#define Y2KBOX_DDRAW_CK_COMPAT_H

#include "y2kbox_ddraw_p8_compat.h"

typedef struct {
    unsigned long surfaces_converted;
    unsigned long surfaces_fallback;
    unsigned long surfaces_released;
    unsigned long mip_surfaces_tracked;
    unsigned long tex_aliases_tracked;
    unsigned long shadow_uploads;
    unsigned long blt_conversions;
    unsigned long load_conversions;
    unsigned long ck_binds;
    unsigned long ck_unbinds;
} Y2KDDrawCkCompatStats;

void y2kbox_ddraw_ck_compat_attach(void *dd_obj, unsigned dd_ver,
                                   Y2KDDrawIsVMwareHalFn is_vmware_hal_fn);
void y2kbox_ddraw_ck_compat_get_stats(Y2KDDrawCkCompatStats *out);

#endif /* Y2KBOX_DDRAW_CK_COMPAT_H */
