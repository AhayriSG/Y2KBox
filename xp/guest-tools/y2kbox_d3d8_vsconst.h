/*
 * Direct3D 8 vertex-shader constant synchronization shim for VMware Tools
 * 10.0.12 (vmx_fb.dll) under Y2KBox.
 *
 * VMware's XDDM SVGA3D display driver (vmx_fb.dll) can lose or fail to apply
 * vertex-shader constants held by Microsoft's d3d8.dll runtime across D3D8
 * stateblocks (D3DDP2OP_STATESET), vertex-shader declaration constants
 * (D3DVSD_TOKEN_CONSTMEM), or pre-VS / software-VP updates on HAL/MIXED
 * devices, leaving affected constant registers zeroed in SVGA3D uploads.
 *
 * This module keeps the hardware driver's vertex-shader constant table in sync
 * with d3d8.dll's authoritative state on programmable-VS draws with near-zero
 * fast-path overhead and no per-game assumptions.
 */

#ifndef Y2KBOX_D3D8_VSCONST_H
#define Y2KBOX_D3D8_VSCONST_H

#include "y2kbox_gpu_patch.h"

typedef int (*Y2KD3D8IsVMwareAdapterFn)(void *d3d8_obj, UINT adapter);

typedef struct {
    unsigned long sync_calls;
    unsigned long sync_regs;
    unsigned long sync_init;
    unsigned long sync_sb;
    unsigned long sync_decl;
    unsigned long sync_fvf_swvp;
    unsigned long sync_vtbl;
    unsigned long sb_begin;
    unsigned long sb_end;
    unsigned long sb_apply;
    unsigned long sb_create;
    unsigned long decl_const_shaders;
    unsigned long vtbl_repairs;
} Y2KD3D8VsConstStats;

void y2kbox_d3d8_vsconst_attach_d3d8(void *d3d8_obj,
                                     Y2KD3D8IsVMwareAdapterFn is_vmware_fn);
void y2kbox_d3d8_vsconst_get_stats(Y2KD3D8VsConstStats *out);

#endif /* Y2KBOX_D3D8_VSCONST_H */
