/*
 * Y2KBox Windows XP GPU Compatibility Identity Shim (y2kbox_gpu.dll)
 *
 * Keeps PCI\VEN_15AD&DEV_0405 and VMware Tools 10.0.12 (vmx_svga.sys /
 * vmx_fb.dll) untouched while intercepting D3D9, D3D8, DirectDraw7, and
 * application-level EnumDisplayDevices adapter-identification calls so
 * Windows XP games with strict video-card whitelists enable full hardware 3D
 * acceleration automatically without per-game hacks.
 */

#include "y2kbox_d3d9_trace.h"
#include "y2kbox_d3d9_dev_trace.h"
#include "y2kbox_d3d_perf.h"
#include "y2kbox_d3d8_vsconst.h"
#include "y2kbox_ddraw_trace.h"
#include "y2kbox_ddraw_p8_compat.h"
#include "y2kbox_ddraw_ck_compat.h"
#include <stdio.h>

/* IID_IDirectDraw7 = {15e65ec0-3b9c-11d2-b92f-00609797ea5b} */
static const GUID Y2K_IID_IDirectDraw7 = {
    0x15E65EC0u, 0x3B9Cu, 0x11D2u,
    { 0xB9, 0x2F, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B }
};

static void check_and_hook_loaded_gfx_dlls(int allow_trace_log);

/* --- Active GPU profile cache (lazily queried over VMPort GuestRPC) --- */

static volatile LONG g_profile_state = 0; /* 0 = uninit, 1 = resolving, 2 = ready */
static Y2KBoxGpuProfileId g_active_profile = Y2KBOX_PROFILE_NATIVE;
static volatile LONG g_saw_vmware_adapter = 0;

/* --- Hook & trace attach diagnostics --- */
typedef FARPROC (WINAPI *PFN_GetProcAddress)(HMODULE, LPCSTR);
static PFN_GetProcAddress g_orig_GetProcAddress = NULL;
static volatile LONG g_dllmain_hook_mask = 0;
static volatile LONG g_d3d9_called = 0;
static volatile LONG g_d3d8_called = 0;
static volatile LONG g_ddraw_called = 0;
static volatile LONG g_attach_diag_logged = 0;

static FARPROC raw_get_proc_address(HMODULE mod, LPCSTR name)
{
    PFN_GetProcAddress orig = g_orig_GetProcAddress;
    return orig ? orig(mod, name) : GetProcAddress(mod, name);
}

/*
 * Safe main-module PE IAT fallback when an imported Direct3D factory export
 * lacks a standard XP SP2/SP3 hotpatch prologue (e.g. local wrapper DLLs or
 * non-/hotpatch d3d8.dll builds). Walks only the current process's own PE
 * import table with strict SizeOfImage bounds checks and swaps the 4-byte IAT
 * pointer atomically without rewriting any code bytes.
 */
static int try_patch_main_iat(const char *dll_name, void *target_fn,
                              void *hook_fn, void **out_orig)
{
    unsigned char *base;
    const IMAGE_DOS_HEADER *dos;
    const IMAGE_NT_HEADERS *nt;
    DWORD img_size;
    DWORD imp_rva;
    const IMAGE_IMPORT_DESCRIPTOR *desc;
    int patched = 0;

    if (!dll_name || !target_fn || !hook_fn || !out_orig) {
        return 0;
    }
    base = (unsigned char *)GetModuleHandleA(NULL);
    if (!base) {
        return 0;
    }
    dos = (const IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 ||
        (DWORD)dos->e_lfanew > 0x100000u) {
        return 0;
    }
    nt = (const IMAGE_NT_HEADERS *)(base + (DWORD)dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) {
        return 0;
    }
    img_size = nt->OptionalHeader.SizeOfImage;
    if (img_size < sizeof(IMAGE_DOS_HEADER) + sizeof(IMAGE_NT_HEADERS)) {
        return 0;
    }
    if (nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_IMPORT) {
        return 0;
    }
    imp_rva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (imp_rva == 0 || imp_rva + sizeof(IMAGE_IMPORT_DESCRIPTOR) > img_size) {
        return 0;
    }

    for (desc = (const IMAGE_IMPORT_DESCRIPTOR *)(base + imp_rva);
         (DWORD)((const unsigned char *)desc - base) + sizeof(*desc) <= img_size &&
         desc->Name != 0;
         desc++) {
        const char *mod_name;
        void **thunk;

        if (desc->Name >= img_size || desc->FirstThunk == 0 ||
            desc->FirstThunk + sizeof(void *) > img_size) {
            continue;
        }
        mod_name = (const char *)(base + desc->Name);
        if (y2kbox_stricmp_ascii(mod_name, dll_name) != 0) {
            continue;
        }
        for (thunk = (void **)(base + desc->FirstThunk);
             (DWORD)((const unsigned char *)thunk - base) + sizeof(void *) <= img_size &&
             *thunk != NULL;
             thunk++) {
            if (*thunk == target_fn) {
                DWORD old_prot = 0;
                InterlockedCompareExchangePointer(out_orig, target_fn, NULL);
                if (VirtualProtect(thunk, sizeof(void *),
                                   PAGE_READWRITE, &old_prot)) {
                    InterlockedExchangePointer(thunk, hook_fn);
                    VirtualProtect(thunk, sizeof(void *), old_prot, &old_prot);
                    patched = 1;
                }
            }
        }
    }
    return patched;
}

static const Y2KBoxGpuProfile *get_active_profile(void)
{
    LONG state = InterlockedCompareExchange(&g_profile_state, 0, 0);
    if (state != 2) {
        if (InterlockedCompareExchange(&g_profile_state, 1, 0) == 0) {
            Y2KBoxGpuProfileId id = Y2KBOX_PROFILE_NATIVE;
            if (y2kbox_query_host_gpu_profile(&id)) {
                g_active_profile = id;
            } else {
                g_active_profile = Y2KBOX_PROFILE_NATIVE;
            }
            InterlockedExchange(&g_profile_state, 2);
        } else {
            while (InterlockedCompareExchange(&g_profile_state, 0, 0) != 2) {
                Sleep(0);
            }
        }
    }
    return y2kbox_profile_by_id(g_active_profile);
}

static int is_vmware_adapter_fields(DWORD vendor_id, DWORD device_id,
                                    const char *driver, const char *desc)
{
    if (vendor_id == Y2KBOX_VMWARE_VENDOR_ID &&
        device_id == Y2KBOX_VMWARE_DEVICE_ID) {
        return 1;
    }
    if (driver && (y2kbox_stricmp_ascii(driver, "vmx_fb.dll") == 0 ||
                   y2kbox_contains_ci_ascii(driver, "vmx_") ||
                   y2kbox_contains_ci_ascii(driver, "vm3d"))) {
        return 1;
    }
    if (desc && y2kbox_contains_ci_ascii(desc, "VMware SVGA")) {
        return 1;
    }
    if (InterlockedCompareExchange(&g_saw_vmware_adapter, 0, 0) != 0) {
        return 1;
    }
    return 0;
}

/* --- Direct3D 9 hook --- */

#define Y2K_D3DDEVTYPE_HAL 1u

typedef void *(WINAPI *PFN_Direct3DCreate9)(UINT);
typedef HRESULT (WINAPI *PFN_D3D9_GetAdapterIdentifier)(
    void *self, UINT adapter, DWORD flags, Y2K_D3DADAPTER_IDENTIFIER9 *ident);
typedef HRESULT (WINAPI *PFN_D3D9_CreateDevice)(
    void *self, UINT adapter, UINT dev_type, HWND focus_wnd, DWORD behavior,
    Y2K_D3DPRESENT_PARAMETERS *pp, void **out_dev);
typedef HRESULT (WINAPI *PFN_D3D9_Dev_ValidateDevice)(
    void *self, DWORD *num_passes);

static void *g_orig_Direct3DCreate9 = NULL;
static void *g_orig_D3D9_GetAdapterIdentifier = NULL;
static void *g_orig_D3D9_CreateDevice = NULL;
static void *g_orig_D3D9_Dev_ValidateDevice = NULL;
static volatile LONG g_d3d9_hooked = 0;

static HRESULT WINAPI hook_D3D9_GetAdapterIdentifier(
    void *self, UINT adapter, DWORD flags, Y2K_D3DADAPTER_IDENTIFIER9 *ident)
{
    PFN_D3D9_GetAdapterIdentifier orig =
        (PFN_D3D9_GetAdapterIdentifier)g_orig_D3D9_GetAdapterIdentifier;
    HRESULT hr = orig ? orig(self, adapter, flags, ident) : E_FAIL;

    if (SUCCEEDED(hr) && ident) {
        const Y2KBoxGpuProfile *prof = get_active_profile();
        if (prof->id != Y2KBOX_PROFILE_NATIVE &&
            is_vmware_adapter_fields(ident->VendorId, ident->DeviceId,
                                     ident->Driver, ident->Description)) {
            y2kbox_apply_profile_d3d9(ident, prof);
        }
        if (y2kbox_d3d9_trace_enabled()) {
            char buf[256];
            snprintf(buf, sizeof(buf),
                     "GetAdapterIdentifier(ad=%u flg=0x%lX) -> %04lX:%04lX ",
                     adapter, (unsigned long)flags,
                     (unsigned long)ident->VendorId, (unsigned long)ident->DeviceId);
            y2kbox_append_str(buf, sizeof(buf), ident->Description);
            y2kbox_append_str(buf, sizeof(buf), " (");
            y2kbox_append_str(buf, sizeof(buf), ident->Driver);
            y2kbox_append_str(buf, sizeof(buf), ")");
            y2kbox_d3d9_trace_write(buf);
        }
    }
    return hr;
}

static HRESULT WINAPI hook_D3D9_Dev_ValidateDevice(void *self, DWORD *num_passes)
{
    PFN_D3D9_Dev_ValidateDevice orig =
        (PFN_D3D9_Dev_ValidateDevice)g_orig_D3D9_Dev_ValidateDevice;
    HRESULT orig_hr = orig ? orig(self, num_passes) : E_FAIL;
    HRESULT final_hr = orig_hr;
    if (orig_hr == E_FAIL && num_passes != NULL) {
        /*
         * VMware Tools 10.0.12's XP XDDM SVGA3D driver (vmx_fb.dll) returns
         * DDERR_GENERIC (E_FAIL, 0x80004005) from D3dValidateTextureStageState
         * without writing *pNumPasses. Games that validate fixed-function /
         * multi-stage material passes via ValidateDevice (such as The Sims 2)
         * then discard valid terrain, object, and mirror materials even though
         * the host SVGA3D/D3D9 backend supports all 8 stages and texture ops
         * in a single pass. Preserve genuine D3DERR_* (0x8876xxxx) codes.
         */
        *num_passes = 1u;
        final_hr = S_OK;
    }
    y2kbox_d3d9_trace_log_validate(orig_hr, final_hr, num_passes);
    return final_hr;
}

static HRESULT WINAPI hook_D3D9_CreateDevice(
    void *self, UINT adapter, UINT dev_type, HWND focus_wnd, DWORD behavior,
    Y2K_D3DPRESENT_PARAMETERS *pp, void **out_dev)
{
    PFN_D3D9_CreateDevice orig = (PFN_D3D9_CreateDevice)g_orig_D3D9_CreateDevice;
    HRESULT hr = orig ? orig(self, adapter, dev_type, focus_wnd, behavior, pp, out_dev) : E_FAIL;
    y2kbox_d3d9_trace_log_create_device(adapter, dev_type, behavior, pp, hr);
    if (SUCCEEDED(hr) && out_dev && *out_dev) {
        if (dev_type == Y2K_D3DDEVTYPE_HAL) {
            /* IDirect3DDevice9::ValidateDevice is vtable slot 70 */
            y2kbox_patch_vtable_slot(*out_dev, 70, (void *)hook_D3D9_Dev_ValidateDevice,
                                     &g_orig_D3D9_Dev_ValidateDevice);
        }
        y2kbox_d3d9_trace_attach_device(*out_dev);
    }
    return hr;
}

static void *WINAPI hook_Direct3DCreate9(UINT sdk_version)
{
    PFN_Direct3DCreate9 orig = (PFN_Direct3DCreate9)g_orig_Direct3DCreate9;
    void *obj = orig ? orig(sdk_version) : NULL;
    InterlockedExchange(&g_d3d9_called, 1);
    if (y2kbox_d3d9_trace_enabled()) {
        char buf[128];
        snprintf(buf, sizeof(buf), "Direct3DCreate9(sdk=%u) -> %p", sdk_version, obj);
        y2kbox_d3d9_trace_write(buf);
    }
    if (obj) {
        /* IDirect3D9::GetAdapterIdentifier is vtable slot 5 */
        y2kbox_patch_vtable_slot(obj, 5, (void *)hook_D3D9_GetAdapterIdentifier,
                                 &g_orig_D3D9_GetAdapterIdentifier);
        /* IDirect3D9::CreateDevice is vtable slot 16 */
        y2kbox_patch_vtable_slot(obj, 16, (void *)hook_D3D9_CreateDevice,
                                 &g_orig_D3D9_CreateDevice);
        y2kbox_d3d9_trace_attach_d3d9(obj);
        y2kbox_d3d_perf_attach_d3d9(obj);
    }
    return obj;
}

static volatile LONG g_d3d9_hotpatch_fail_logged = 0;
static volatile LONG g_d3d8_hotpatch_fail_logged = 0;

static void log_hotpatch_failure(const char *api_name, HMODULE mod,
                                 const void *fn, volatile LONG *logged_once)
{
    const unsigned char *p = (const unsigned char *)fn;
    char mod_path[MAX_PATH];
    char buf[512];

    if (!p || !logged_once || !y2kbox_d3d9_trace_enabled()) {
        return;
    }
    if (InterlockedCompareExchange(logged_once, 1, 0) != 0) {
        return;
    }
    if (GetModuleFileNameA(mod, mod_path, sizeof(mod_path)) == 0) {
        y2kbox_copy_str(mod_path, sizeof(mod_path), "?");
    }
    mod_path[sizeof(mod_path) - 1] = '\0';

    if ((((uintptr_t)p) & 0xFFFu) >= 5u) {
        snprintf(buf, sizeof(buf),
                 "%s hotpatch failed (fn=%p bytes=%02X %02X %02X %02X %02X | %02X %02X) mod=",
                 api_name, fn,
                 (unsigned)p[-5], (unsigned)p[-4], (unsigned)p[-3],
                 (unsigned)p[-2], (unsigned)p[-1],
                 (unsigned)p[0], (unsigned)p[1]);
    } else {
        snprintf(buf, sizeof(buf),
                 "%s hotpatch failed (fn=%p bytes=%02X %02X) mod=",
                 api_name, fn, (unsigned)p[0], (unsigned)p[1]);
    }
    y2kbox_append_str(buf, sizeof(buf), mod_path);
    y2kbox_d3d9_trace_write(buf);
}

static void try_hook_d3d9(HMODULE mod, int allow_trace_log)
{
    void *fn;
    if (!mod || InterlockedCompareExchange(&g_d3d9_hooked, 1, 0) != 0) {
        return;
    }
    fn = (void *)raw_get_proc_address(mod, "Direct3DCreate9");
    if (!fn || !y2kbox_install_hotpatch(fn, (void *)hook_Direct3DCreate9,
                                        &g_orig_Direct3DCreate9)) {
        if (fn && try_patch_main_iat("d3d9.dll", fn, (void *)hook_Direct3DCreate9,
                                     &g_orig_Direct3DCreate9)) {
            if (allow_trace_log && y2kbox_d3d9_trace_enabled()) {
                y2kbox_d3d9_trace_write("Direct3DCreate9 hooked via main-module IAT fallback");
            }
            return;
        }
        InterlockedExchange(&g_d3d9_hooked, 0);
        if (fn && allow_trace_log) {
            log_hotpatch_failure("Direct3DCreate9", mod, fn,
                                 &g_d3d9_hotpatch_fail_logged);
        }
    }
}

/* --- Direct3D 8 hook --- */

typedef void *(WINAPI *PFN_Direct3DCreate8)(UINT);
typedef HRESULT (WINAPI *PFN_D3D8_GetAdapterIdentifier)(
    void *self, UINT adapter, DWORD flags, Y2K_D3DADAPTER_IDENTIFIER8 *ident);

static void *g_orig_Direct3DCreate8 = NULL;
static void *g_orig_D3D8_GetAdapterIdentifier = NULL;
static volatile LONG g_d3d8_hooked = 0;

static HRESULT WINAPI hook_D3D8_GetAdapterIdentifier(
    void *self, UINT adapter, DWORD flags, Y2K_D3DADAPTER_IDENTIFIER8 *ident)
{
    PFN_D3D8_GetAdapterIdentifier orig =
        (PFN_D3D8_GetAdapterIdentifier)g_orig_D3D8_GetAdapterIdentifier;
    HRESULT hr = orig ? orig(self, adapter, flags, ident) : E_FAIL;

    if (SUCCEEDED(hr) && ident) {
        const Y2KBoxGpuProfile *prof = get_active_profile();
        if (prof->id != Y2KBOX_PROFILE_NATIVE &&
            is_vmware_adapter_fields(ident->VendorId, ident->DeviceId,
                                     ident->Driver, ident->Description)) {
            y2kbox_apply_profile_d3d8(ident, prof);
        }
    }
    return hr;
}

static int is_vmware_d3d8_adapter(void *d3d8_obj, UINT adapter)
{
    PFN_D3D8_GetAdapterIdentifier orig =
        (PFN_D3D8_GetAdapterIdentifier)g_orig_D3D8_GetAdapterIdentifier;
    Y2K_D3DADAPTER_IDENTIFIER8 ident;
    DWORD saved_error;
    HRESULT hr;

    if (!d3d8_obj || !orig) {
        return 0;
    }
    saved_error = GetLastError();
    memset(&ident, 0, sizeof(ident));
    /* D3DENUM_NO_WHQL_LEVEL = 2 avoids registry/WHQL signature checks. */
    hr = orig(d3d8_obj, adapter, 2u, &ident);
    SetLastError(saved_error);
    if (FAILED(hr)) {
        return 0;
    }
    return is_vmware_adapter_fields(ident.VendorId, ident.DeviceId,
                                    ident.Driver, ident.Description);
}

static void *WINAPI hook_Direct3DCreate8(UINT sdk_version)
{
    PFN_Direct3DCreate8 orig = (PFN_Direct3DCreate8)g_orig_Direct3DCreate8;
    void *obj = orig ? orig(sdk_version) : NULL;
    InterlockedExchange(&g_d3d8_called, 1);
    if (y2kbox_d3d9_trace_enabled()) {
        char buf[192];
        snprintf(buf, sizeof(buf),
                 "Direct3DCreate8(sdk=%u) -> %p (D3D8 API; see C:\\y2kbox_d3d8_trace.txt)",
                 sdk_version, obj);
        y2kbox_d3d9_trace_write(buf);
    }
    if (obj) {
        /* IDirect3D8::GetAdapterIdentifier is vtable slot 5 */
        y2kbox_patch_vtable_slot(obj, 5, (void *)hook_D3D8_GetAdapterIdentifier,
                                 &g_orig_D3D8_GetAdapterIdentifier);
        /* Attach VS-constant sync BEFORE d3d_perf so calls chain perf -> vsconst -> d3d8. */
        y2kbox_d3d8_vsconst_attach_d3d8(obj, is_vmware_d3d8_adapter);
        y2kbox_d3d_perf_attach_d3d8(obj);
    }
    return obj;
}

static void try_hook_d3d8(HMODULE mod, int allow_trace_log)
{
    void *fn;
    if (!mod || InterlockedCompareExchange(&g_d3d8_hooked, 1, 0) != 0) {
        return;
    }
    fn = (void *)raw_get_proc_address(mod, "Direct3DCreate8");
    if (!fn || !y2kbox_install_hotpatch(fn, (void *)hook_Direct3DCreate8,
                                        &g_orig_Direct3DCreate8)) {
        if (fn && try_patch_main_iat("d3d8.dll", fn, (void *)hook_Direct3DCreate8,
                                     &g_orig_Direct3DCreate8)) {
            if (allow_trace_log && y2kbox_d3d9_trace_enabled()) {
                y2kbox_d3d9_trace_write("Direct3DCreate8 hooked via main-module IAT fallback");
            }
            return;
        }
        InterlockedExchange(&g_d3d8_hooked, 0);
        if (fn && allow_trace_log) {
            log_hotpatch_failure("Direct3DCreate8", mod, fn,
                                 &g_d3d8_hotpatch_fail_logged);
        }
        return;
    }
    if (allow_trace_log && y2kbox_d3d9_trace_enabled()) {
        char buf[160];
        snprintf(buf, sizeof(buf),
                 "Direct3DCreate8 hooked via hotpatch (mod=%p)", (void *)mod);
        y2kbox_d3d9_trace_write(buf);
    }
}

/* --- DirectDraw 1-7 hooks --- */

static int is_vmware_primary_display_adapter(void);

typedef HRESULT (WINAPI *PFN_DirectDrawCreate)(
    GUID *lpGuid, void **lplpDD, void *pUnkOuter);
typedef HRESULT (WINAPI *PFN_DirectDrawCreateEx)(
    GUID *lpGuid, void **lplpDD, const GUID *iid, void *pUnkOuter);
typedef HRESULT (WINAPI *PFN_DD7_GetDeviceIdentifier)(
    void *self, Y2K_DDDEVICEIDENTIFIER2 *dddi, DWORD flags);

static void *g_orig_DirectDrawCreate = NULL;
static void *g_orig_DirectDrawCreateEx = NULL;
static void *g_orig_DD7_GetDeviceIdentifier = NULL;
static volatile LONG g_ddraw_hooked = 0;
static volatile LONG g_ddraw_legacy_hooked = 0;

static HRESULT WINAPI hook_DD7_GetDeviceIdentifier(
    void *self, Y2K_DDDEVICEIDENTIFIER2 *dddi, DWORD flags)
{
    PFN_DD7_GetDeviceIdentifier orig =
        (PFN_DD7_GetDeviceIdentifier)g_orig_DD7_GetDeviceIdentifier;
    HRESULT hr = orig ? orig(self, dddi, flags) : E_FAIL;

    if (SUCCEEDED(hr) && dddi) {
        const Y2KBoxGpuProfile *prof = get_active_profile();
        if (prof->id != Y2KBOX_PROFILE_NATIVE &&
            is_vmware_adapter_fields(dddi->VendorId, dddi->DeviceId,
                                     dddi->Driver, dddi->Description)) {
            y2kbox_apply_profile_d3d8(dddi, prof);
        }
    }
    return hr;
}

#define Y2K_DDCAPS_BLT        0x00000040ul
#define Y2K_DDCAPS_NOHARDWARE 0x01000000ul

typedef HRESULT (WINAPI *PFN_DD_GetCaps)(void *, void *, void *);

static int is_vmware_ddraw_hal_adapter(void *dd_obj, unsigned dd_ver)
{
    void **vt;
    PFN_DD_GetCaps get_caps;
    DWORD hal_caps[95]; /* 380 bytes: covers DDCAPS_DX1 (316) .. DDCAPS_DX7 (380) */
    HRESULT hr;
    int is_vmware = 0;

    if (!dd_obj) {
        return 0;
    }
    if (dd_ver == 7u && g_orig_DD7_GetDeviceIdentifier) {
        PFN_DD7_GetDeviceIdentifier orig_id =
            (PFN_DD7_GetDeviceIdentifier)g_orig_DD7_GetDeviceIdentifier;
        Y2K_DDDEVICEIDENTIFIER2 dddi;
        memset(&dddi, 0, sizeof(dddi));
        if (SUCCEEDED(orig_id(dd_obj, &dddi, 0u))) {
            is_vmware = is_vmware_adapter_fields(
                dddi.VendorId, dddi.DeviceId, dddi.Driver, dddi.Description);
        }
    }
    if (!is_vmware) {
        is_vmware = is_vmware_primary_display_adapter();
    }
    if (!is_vmware) {
        return 0;
    }

    vt = *(void ***)dd_obj;
    get_caps = vt ? (PFN_DD_GetCaps)vt[11] : NULL;
    if (!get_caps) {
        return 0;
    }
    memset(hal_caps, 0, sizeof(hal_caps));
    hal_caps[0] = (dd_ver >= 4u) ? 380u : 316u;
    hr = get_caps(dd_obj, hal_caps, NULL);
    if (FAILED(hr)) {
        return 0;
    }
    /* Require active DirectDraw HAL (skip HEL / Hardware Acceleration <= Level 3). */
    return (hal_caps[1] & Y2K_DDCAPS_NOHARDWARE) == 0 &&
           (hal_caps[1] & Y2K_DDCAPS_BLT) != 0;
}

static HRESULT WINAPI hook_DirectDrawCreate(
    GUID *lpGuid, void **lplpDD, void *pUnkOuter)
{
    PFN_DirectDrawCreate orig = (PFN_DirectDrawCreate)g_orig_DirectDrawCreate;
    HRESULT hr = orig ? orig(lpGuid, lplpDD, pUnkOuter) : E_FAIL;
    InterlockedExchange(&g_ddraw_called, 1);
    check_and_hook_loaded_gfx_dlls(1);
    if (y2kbox_d3d9_trace_enabled()) {
        char buf[224];
        snprintf(buf, sizeof(buf),
                 "DirectDrawCreate() -> hr=0x%08lX obj=%p d3d9=%p(h=%ld) d3d8=%p(h=%ld)",
                 (unsigned long)hr, lplpDD ? *lplpDD : NULL,
                 (void *)GetModuleHandleA("d3d9.dll"),
                 (long)InterlockedCompareExchange(&g_d3d9_hooked, 0, 0),
                 (void *)GetModuleHandleA("d3d8.dll"),
                 (long)InterlockedCompareExchange(&g_d3d8_hooked, 0, 0));
        y2kbox_d3d9_trace_write(buf);
    }
    if (SUCCEEDED(hr) && lplpDD && *lplpDD) {
        /* Skip compat shim if caller explicitly requested DDCREATE_EMULATIONONLY. */
        if ((uintptr_t)lpGuid != 1u) {
            y2kbox_ddraw_p8_compat_attach(*lplpDD, 1u,
                                          is_vmware_ddraw_hal_adapter);
            y2kbox_ddraw_ck_compat_attach(*lplpDD, 1u,
                                          is_vmware_ddraw_hal_adapter);
        }
        y2kbox_ddraw_trace_attach(*lplpDD, 1);
    }
    return hr;
}

static HRESULT WINAPI hook_DirectDrawCreateEx(
    GUID *lpGuid, void **lplpDD, const GUID *iid, void *pUnkOuter)
{
    PFN_DirectDrawCreateEx orig = (PFN_DirectDrawCreateEx)g_orig_DirectDrawCreateEx;
    HRESULT hr = orig ? orig(lpGuid, lplpDD, iid, pUnkOuter) : E_FAIL;
    InterlockedExchange(&g_ddraw_called, 1);
    check_and_hook_loaded_gfx_dlls(1);
    if (y2kbox_d3d9_trace_enabled()) {
        char buf[224];
        snprintf(buf, sizeof(buf),
                 "DirectDrawCreateEx() -> hr=0x%08lX obj=%p d3d9=%p(h=%ld) d3d8=%p(h=%ld)",
                 (unsigned long)hr, lplpDD ? *lplpDD : NULL,
                 (void *)GetModuleHandleA("d3d9.dll"),
                 (long)InterlockedCompareExchange(&g_d3d9_hooked, 0, 0),
                 (void *)GetModuleHandleA("d3d8.dll"),
                 (long)InterlockedCompareExchange(&g_d3d8_hooked, 0, 0));
        y2kbox_d3d9_trace_write(buf);
    }
    if (SUCCEEDED(hr) && lplpDD && *lplpDD) {
        unsigned dd_ver = y2kbox_ddraw_iid_to_ver(iid);
        unsigned eff_ver = dd_ver ? dd_ver : 7u;
        if (iid && memcmp(iid, &Y2K_IID_IDirectDraw7, sizeof(GUID)) == 0) {
            /* IDirectDraw7::GetDeviceIdentifier is vtable slot 27 */
            y2kbox_patch_vtable_slot(*lplpDD, 27, (void *)hook_DD7_GetDeviceIdentifier,
                                     &g_orig_DD7_GetDeviceIdentifier);
        }
        if ((uintptr_t)lpGuid != 1u) {
            y2kbox_ddraw_p8_compat_attach(*lplpDD, eff_ver,
                                          is_vmware_ddraw_hal_adapter);
            y2kbox_ddraw_ck_compat_attach(*lplpDD, eff_ver,
                                          is_vmware_ddraw_hal_adapter);
        }
        y2kbox_ddraw_trace_attach(*lplpDD, eff_ver);
    }
    return hr;
}

static void try_hook_ddraw(HMODULE mod)
{
    void *fn;
    if (!mod) {
        return;
    }
    if (InterlockedCompareExchange(&g_ddraw_hooked, 1, 0) == 0) {
        fn = (void *)raw_get_proc_address(mod, "DirectDrawCreateEx");
        if (!fn || (!y2kbox_install_hotpatch(fn, (void *)hook_DirectDrawCreateEx,
                                             &g_orig_DirectDrawCreateEx) &&
                    !try_patch_main_iat("ddraw.dll", fn,
                                        (void *)hook_DirectDrawCreateEx,
                                        &g_orig_DirectDrawCreateEx))) {
            InterlockedExchange(&g_ddraw_hooked, 0);
        }
    }
    if (InterlockedCompareExchange(&g_ddraw_legacy_hooked, 1, 0) == 0) {
        fn = (void *)raw_get_proc_address(mod, "DirectDrawCreate");
        if (!fn || (!y2kbox_install_hotpatch(fn, (void *)hook_DirectDrawCreate,
                                             &g_orig_DirectDrawCreate) &&
                    !try_patch_main_iat("ddraw.dll", fn,
                                        (void *)hook_DirectDrawCreate,
                                        &g_orig_DirectDrawCreate))) {
            InterlockedExchange(&g_ddraw_legacy_hooked, 0);
        }
    }
}

static void check_and_hook_loaded_gfx_dlls(int allow_trace_log)
{
    HMODULE mod;
    if (InterlockedCompareExchange(&g_d3d9_hooked, 0, 0) == 0) {
        mod = GetModuleHandleA("d3d9.dll");
        if (mod) {
            try_hook_d3d9(mod, allow_trace_log);
        }
    }
    if (InterlockedCompareExchange(&g_d3d8_hooked, 0, 0) == 0) {
        mod = GetModuleHandleA("d3d8.dll");
        if (mod) {
            try_hook_d3d8(mod, allow_trace_log);
        }
    }
    if (InterlockedCompareExchange(&g_ddraw_hooked, 0, 0) == 0 ||
        InterlockedCompareExchange(&g_ddraw_legacy_hooked, 0, 0) == 0) {
        mod = GetModuleHandleA("ddraw.dll");
        if (mod) {
            try_hook_ddraw(mod);
        }
    }
    if (y2kbox_ddraw_trace_is_active()) {
        y2kbox_ddraw_trace_try_hook_winmm(NULL);
    }
}

/* --- Application-level EnumDisplayDevicesA/W hooks --- */

typedef BOOL (WINAPI *PFN_EnumDisplayDevicesA)(
    LPCSTR lpDevice, DWORD iDevNum, PDISPLAY_DEVICEA lpDisplayDevice, DWORD dwFlags);
typedef BOOL (WINAPI *PFN_EnumDisplayDevicesW)(
    LPCWSTR lpDevice, DWORD iDevNum, PDISPLAY_DEVICEW lpDisplayDevice, DWORD dwFlags);

static PFN_EnumDisplayDevicesA g_orig_EnumDisplayDevicesA = NULL;
static PFN_EnumDisplayDevicesW g_orig_EnumDisplayDevicesW = NULL;

static int is_vmware_pnp_id_a(const char *dev_id)
{
    return dev_id &&
           y2kbox_contains_ci_ascii(dev_id, "VEN_15AD") &&
           y2kbox_contains_ci_ascii(dev_id, "DEV_0405");
}

static int is_vmware_primary_display_adapter(void)
{
    PFN_EnumDisplayDevicesA enum_fn =
        g_orig_EnumDisplayDevicesA ? g_orig_EnumDisplayDevicesA
                                   : EnumDisplayDevicesA;
    DWORD i;

    if (InterlockedCompareExchange(&g_saw_vmware_adapter, 0, 0) != 0) {
        return 1;
    }
    for (i = 0; i < 8u; i++) {
        DISPLAY_DEVICEA dd;
        memset(&dd, 0, sizeof(dd));
        dd.cb = sizeof(dd);
        if (!enum_fn(NULL, i, &dd, 0)) {
            break;
        }
        if ((dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0 &&
            is_vmware_pnp_id_a(dd.DeviceID)) {
            InterlockedExchange(&g_saw_vmware_adapter, 1);
            return 1;
        }
    }
    return 0;
}

static int is_vmware_pnp_id_w(const WCHAR *dev_id)
{
    char ascii[128];
    size_t i;
    if (!dev_id) {
        return 0;
    }
    for (i = 0; i + 1 < sizeof(ascii) && dev_id[i] != L'\0'; i++) {
        ascii[i] = (dev_id[i] < 128) ? (char)dev_id[i] : '?';
    }
    ascii[i] = '\0';
    return is_vmware_pnp_id_a(ascii);
}

static BOOL WINAPI hook_EnumDisplayDevicesA(
    LPCSTR lpDevice, DWORD iDevNum, PDISPLAY_DEVICEA lpDisplayDevice, DWORD dwFlags)
{
    BOOL ok = g_orig_EnumDisplayDevicesA ?
        g_orig_EnumDisplayDevicesA(lpDevice, iDevNum, lpDisplayDevice, dwFlags) : FALSE;
    check_and_hook_loaded_gfx_dlls(1);
    if (ok && lpDevice == NULL && lpDisplayDevice &&
        lpDisplayDevice->cb >= sizeof(DISPLAY_DEVICEA) &&
        is_vmware_pnp_id_a(lpDisplayDevice->DeviceID)) {
        InterlockedExchange(&g_saw_vmware_adapter, 1);
        if (!y2kbox_caller_is_gfx_runtime(__builtin_return_address(0))) {
            const Y2KBoxGpuProfile *prof = get_active_profile();
            if (prof->id != Y2KBOX_PROFILE_NATIVE) {
                y2kbox_apply_profile_display_a(lpDisplayDevice, prof);
            }
        }
    }
    return ok;
}

static BOOL WINAPI hook_EnumDisplayDevicesW(
    LPCWSTR lpDevice, DWORD iDevNum, PDISPLAY_DEVICEW lpDisplayDevice, DWORD dwFlags)
{
    BOOL ok = g_orig_EnumDisplayDevicesW ?
        g_orig_EnumDisplayDevicesW(lpDevice, iDevNum, lpDisplayDevice, dwFlags) : FALSE;
    check_and_hook_loaded_gfx_dlls(1);
    if (ok && lpDevice == NULL && lpDisplayDevice &&
        lpDisplayDevice->cb >= sizeof(DISPLAY_DEVICEW) &&
        is_vmware_pnp_id_w(lpDisplayDevice->DeviceID)) {
        InterlockedExchange(&g_saw_vmware_adapter, 1);
        if (!y2kbox_caller_is_gfx_runtime(__builtin_return_address(0))) {
            const Y2KBoxGpuProfile *prof = get_active_profile();
            if (prof->id != Y2KBOX_PROFILE_NATIVE) {
                y2kbox_apply_profile_display_w(lpDisplayDevice, prof);
            }
        }
    }
    return ok;
}

/* --- LoadLibrary hooks (catch dynamically loaded d3d9/d3d8/ddraw) --- */

typedef HMODULE (WINAPI *PFN_LoadLibraryA)(LPCSTR);
typedef HMODULE (WINAPI *PFN_LoadLibraryW)(LPCWSTR);
typedef HMODULE (WINAPI *PFN_LoadLibraryExA)(LPCSTR, HANDLE, DWORD);
typedef HMODULE (WINAPI *PFN_LoadLibraryExW)(LPCWSTR, HANDLE, DWORD);

static PFN_LoadLibraryA g_orig_LoadLibraryA = NULL;
static PFN_LoadLibraryW g_orig_LoadLibraryW = NULL;
static PFN_LoadLibraryExA g_orig_LoadLibraryExA = NULL;
static PFN_LoadLibraryExW g_orig_LoadLibraryExW = NULL;

typedef struct _Y2K_UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR Buffer;
} Y2K_UNICODE_STRING;
typedef LONG (WINAPI *PFN_LdrLoadDll)(
    PWSTR PathToFile, ULONG *Flags,
    Y2K_UNICODE_STRING *ModuleFileName, HMODULE *ModuleHandle);

static PFN_LdrLoadDll g_orig_LdrLoadDll = NULL;
static volatile LONG g_in_ldr_hook = 0;

static void maybe_hook_loaded_name_a(LPCSTR name, HMODULE mod)
{
    if (!mod) {
        return;
    }
    if (name) {
        if (y2kbox_contains_ci_ascii(name, "d3d9")) {
            try_hook_d3d9(mod, 1);
        } else if (y2kbox_contains_ci_ascii(name, "d3d8")) {
            try_hook_d3d8(mod, 1);
        } else if (y2kbox_contains_ci_ascii(name, "ddraw")) {
            try_hook_ddraw(mod);
        } else if (y2kbox_ddraw_trace_is_active() &&
                   y2kbox_contains_ci_ascii(name, "winmm")) {
            y2kbox_ddraw_trace_try_hook_winmm(mod);
        }
    }
    if (y2kbox_ddraw_trace_is_active()) {
        y2kbox_ddraw_trace_record_module_a("load", (void *)mod, name);
    }
    /*
     * Catch transitive loads: games with modular renderer plugins (such as
     * I.G.I.-2's renderer DLL or Unreal/RenderWare D3D plugins) call
     * LoadLibrary* on their own DLL, which statically imports d3d8.dll,
     * d3d9.dll, or ddraw.dll via the loader without calling LoadLibrary* for
     * those system DLLs directly.
     */
    check_and_hook_loaded_gfx_dlls(1);
}

static void maybe_hook_loaded_name_w(LPCWSTR name, HMODULE mod)
{
    char ascii[MAX_PATH];
    size_t i;
    if (!mod) {
        return;
    }
    if (!name) {
        check_and_hook_loaded_gfx_dlls(1);
        return;
    }
    for (i = 0; i + 1 < sizeof(ascii) && name[i] != L'\0'; i++) {
        ascii[i] = (name[i] < 128) ? (char)name[i] : '?';
    }
    ascii[i] = '\0';
    maybe_hook_loaded_name_a(ascii, mod);
}

static HMODULE WINAPI hook_LoadLibraryA(LPCSTR lpLibFileName)
{
    HMODULE mod = g_orig_LoadLibraryA ? g_orig_LoadLibraryA(lpLibFileName) : NULL;
    maybe_hook_loaded_name_a(lpLibFileName, mod);
    return mod;
}

static HMODULE WINAPI hook_LoadLibraryW(LPCWSTR lpLibFileName)
{
    HMODULE mod = g_orig_LoadLibraryW ? g_orig_LoadLibraryW(lpLibFileName) : NULL;
    maybe_hook_loaded_name_w(lpLibFileName, mod);
    return mod;
}

static HMODULE WINAPI hook_LoadLibraryExA(LPCSTR lpLibFileName, HANDLE hFile, DWORD dwFlags)
{
    HMODULE mod = g_orig_LoadLibraryExA ?
        g_orig_LoadLibraryExA(lpLibFileName, hFile, dwFlags) : NULL;
    if (!(dwFlags & (LOAD_LIBRARY_AS_DATAFILE | DONT_RESOLVE_DLL_REFERENCES))) {
        maybe_hook_loaded_name_a(lpLibFileName, mod);
    }
    return mod;
}

static HMODULE WINAPI hook_LoadLibraryExW(LPCWSTR lpLibFileName, HANDLE hFile, DWORD dwFlags)
{
    HMODULE mod = g_orig_LoadLibraryExW ?
        g_orig_LoadLibraryExW(lpLibFileName, hFile, dwFlags) : NULL;
    if (!(dwFlags & (LOAD_LIBRARY_AS_DATAFILE | DONT_RESOLVE_DLL_REFERENCES))) {
        maybe_hook_loaded_name_w(lpLibFileName, mod);
    }
    return mod;
}

static LONG WINAPI hook_LdrLoadDll(
    PWSTR path_to_file, ULONG *flags,
    Y2K_UNICODE_STRING *mod_name, HMODULE *mod_handle)
{
    LONG st = g_orig_LdrLoadDll ?
        g_orig_LdrLoadDll(path_to_file, flags, mod_name, mod_handle) : -1L;
    if (st >= 0 &&
        (y2kbox_ddraw_trace_is_active() ||
         InterlockedCompareExchange(&g_d3d8_hooked, 0, 0) == 0 ||
         InterlockedCompareExchange(&g_d3d9_hooked, 0, 0) == 0 ||
         InterlockedCompareExchange(&g_ddraw_hooked, 0, 0) == 0 ||
         InterlockedCompareExchange(&g_ddraw_legacy_hooked, 0, 0) == 0)) {
        if (InterlockedCompareExchange(&g_in_ldr_hook, 1, 0) == 0) {
            if (mod_handle && *mod_handle && y2kbox_ddraw_trace_is_active()) {
                y2kbox_ddraw_trace_record_module_w(
                    "ldr", (void *)*mod_handle,
                    mod_name ? mod_name->Buffer : NULL,
                    mod_name ? (size_t)(mod_name->Length / sizeof(WCHAR)) : 0u);
            }
            check_and_hook_loaded_gfx_dlls(1);
            InterlockedExchange(&g_in_ldr_hook, 0);
        }
    }
    return st;
}

/* --- GetProcAddress & CreateWindowEx hooks (catch late/non-hotpatch D3D8/9) --- */

static FARPROC WINAPI hook_GetProcAddress(HMODULE hModule, LPCSTR lpProcName)
{
    FARPROC p = g_orig_GetProcAddress ?
        g_orig_GetProcAddress(hModule, lpProcName) : NULL;

    if (p && ((uintptr_t)lpProcName > 0xFFFFu) && lpProcName[0] == 'D') {
        if (strcmp(lpProcName, "Direct3DCreate8") == 0) {
            try_hook_d3d8(hModule, 1);
            if (InterlockedCompareExchange(&g_d3d8_hooked, 0, 0) == 0) {
                InterlockedCompareExchangePointer(
                    &g_orig_Direct3DCreate8, (void *)p, NULL);
                return (FARPROC)(void *)hook_Direct3DCreate8;
            }
        } else if (strcmp(lpProcName, "Direct3DCreate9") == 0) {
            try_hook_d3d9(hModule, 1);
            if (InterlockedCompareExchange(&g_d3d9_hooked, 0, 0) == 0) {
                InterlockedCompareExchangePointer(
                    &g_orig_Direct3DCreate9, (void *)p, NULL);
                return (FARPROC)(void *)hook_Direct3DCreate9;
            }
        } else if (strcmp(lpProcName, "DirectDrawCreateEx") == 0) {
            try_hook_ddraw(hModule);
            if (InterlockedCompareExchange(&g_ddraw_hooked, 0, 0) == 0) {
                InterlockedCompareExchangePointer(
                    &g_orig_DirectDrawCreateEx, (void *)p, NULL);
                return (FARPROC)(void *)hook_DirectDrawCreateEx;
            }
        } else if (strcmp(lpProcName, "DirectDrawCreate") == 0) {
            try_hook_ddraw(hModule);
            if (InterlockedCompareExchange(&g_ddraw_legacy_hooked, 0, 0) == 0) {
                InterlockedCompareExchangePointer(
                    &g_orig_DirectDrawCreate, (void *)p, NULL);
                return (FARPROC)(void *)hook_DirectDrawCreate;
            }
        }
    }
    return p;
}

typedef HWND (WINAPI *PFN_CreateWindowExA)(
    DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int,
    HWND, HMENU, HINSTANCE, LPVOID);
typedef HWND (WINAPI *PFN_CreateWindowExW)(
    DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int,
    HWND, HMENU, HINSTANCE, LPVOID);

static PFN_CreateWindowExA g_orig_CreateWindowExA = NULL;
static PFN_CreateWindowExW g_orig_CreateWindowExW = NULL;

static void maybe_check_gfx_and_log_attach(void)
{
    check_and_hook_loaded_gfx_dlls(1);
    if (y2kbox_d3d9_trace_enabled() &&
        InterlockedCompareExchange(&g_d3d9_called, 0, 0) == 0 &&
        InterlockedCompareExchange(&g_d3d8_called, 0, 0) == 0 &&
        InterlockedCompareExchange(&g_ddraw_called, 0, 0) == 0 &&
        InterlockedCompareExchange(&g_attach_diag_logged, 1, 0) == 0) {
        char buf[256];
        snprintf(buf, sizeof(buf),
                 "attach_diag hooks=0x%lX d3d9=%p(h=%ld) d3d8=%p(h=%ld) ddraw=%p(h=%ld)",
                 (unsigned long)InterlockedCompareExchange(&g_dllmain_hook_mask, 0, 0),
                 (void *)GetModuleHandleA("d3d9.dll"),
                 (long)InterlockedCompareExchange(&g_d3d9_hooked, 0, 0),
                 (void *)GetModuleHandleA("d3d8.dll"),
                 (long)InterlockedCompareExchange(&g_d3d8_hooked, 0, 0),
                 (void *)GetModuleHandleA("ddraw.dll"),
                 (long)InterlockedCompareExchange(&g_ddraw_hooked, 0, 0));
        y2kbox_d3d9_trace_write(buf);
    }
}

static HWND WINAPI hook_CreateWindowExA(
    DWORD dwExStyle, LPCSTR lpClassName, LPCSTR lpWindowName, DWORD dwStyle,
    int X, int Y, int nWidth, int nHeight,
    HWND hWndParent, HMENU hMenu, HINSTANCE hInstance, LPVOID lpParam)
{
    maybe_check_gfx_and_log_attach();
    return g_orig_CreateWindowExA ?
        g_orig_CreateWindowExA(dwExStyle, lpClassName, lpWindowName, dwStyle,
                               X, Y, nWidth, nHeight,
                               hWndParent, hMenu, hInstance, lpParam) : NULL;
}

static HWND WINAPI hook_CreateWindowExW(
    DWORD dwExStyle, LPCWSTR lpClassName, LPCWSTR lpWindowName, DWORD dwStyle,
    int X, int Y, int nWidth, int nHeight,
    HWND hWndParent, HMENU hMenu, HINSTANCE hInstance, LPVOID lpParam)
{
    maybe_check_gfx_and_log_attach();
    return g_orig_CreateWindowExW ?
        g_orig_CreateWindowExW(dwExStyle, lpClassName, lpWindowName, dwStyle,
                               X, Y, nWidth, nHeight,
                               hWndParent, hMenu, hInstance, lpParam) : NULL;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved)
{
    (void)reserved;

    if (reason == DLL_PROCESS_ATTACH) {
        HMODULE hNtdll;
        HMODULE hKernel32;
        HMODULE hUser32;
        LONG mask = 0;

        DisableThreadLibraryCalls(hinst);
        if (y2kbox_should_skip_current_process()) {
            return FALSE;
        }

        hNtdll = GetModuleHandleA("ntdll.dll");
        if (hNtdll) {
            if (y2kbox_install_hotpatch((void *)GetProcAddress(hNtdll, "LdrLoadDll"),
                                        (void *)hook_LdrLoadDll,
                                        (void **)&g_orig_LdrLoadDll)) {
                mask |= (1L << 9);
            }
        }

        hKernel32 = GetModuleHandleA("kernel32.dll");
        if (hKernel32) {
            if (y2kbox_install_hotpatch((void *)GetProcAddress(hKernel32, "LoadLibraryA"),
                                        (void *)hook_LoadLibraryA,
                                        (void **)&g_orig_LoadLibraryA)) {
                mask |= (1L << 0);
            }
            if (y2kbox_install_hotpatch((void *)GetProcAddress(hKernel32, "LoadLibraryW"),
                                        (void *)hook_LoadLibraryW,
                                        (void **)&g_orig_LoadLibraryW)) {
                mask |= (1L << 1);
            }
            if (y2kbox_install_hotpatch((void *)GetProcAddress(hKernel32, "LoadLibraryExA"),
                                        (void *)hook_LoadLibraryExA,
                                        (void **)&g_orig_LoadLibraryExA)) {
                mask |= (1L << 2);
            }
            if (y2kbox_install_hotpatch((void *)GetProcAddress(hKernel32, "LoadLibraryExW"),
                                        (void *)hook_LoadLibraryExW,
                                        (void **)&g_orig_LoadLibraryExW)) {
                mask |= (1L << 3);
            }
            if (y2kbox_install_hotpatch((void *)GetProcAddress(hKernel32, "GetProcAddress"),
                                        (void *)hook_GetProcAddress,
                                        (void **)&g_orig_GetProcAddress)) {
                mask |= (1L << 6);
            }
        }

        hUser32 = GetModuleHandleA("user32.dll");
        if (hUser32) {
            if (y2kbox_install_hotpatch((void *)raw_get_proc_address(hUser32, "EnumDisplayDevicesA"),
                                        (void *)hook_EnumDisplayDevicesA,
                                        (void **)&g_orig_EnumDisplayDevicesA)) {
                mask |= (1L << 4);
            }
            if (y2kbox_install_hotpatch((void *)raw_get_proc_address(hUser32, "EnumDisplayDevicesW"),
                                        (void *)hook_EnumDisplayDevicesW,
                                        (void **)&g_orig_EnumDisplayDevicesW)) {
                mask |= (1L << 5);
            }
            if (y2kbox_install_hotpatch((void *)raw_get_proc_address(hUser32, "CreateWindowExA"),
                                        (void *)hook_CreateWindowExA,
                                        (void **)&g_orig_CreateWindowExA)) {
                mask |= (1L << 7);
            }
            if (y2kbox_install_hotpatch((void *)raw_get_proc_address(hUser32, "CreateWindowExW"),
                                        (void *)hook_CreateWindowExW,
                                        (void **)&g_orig_CreateWindowExW)) {
                mask |= (1L << 8);
            }
        }

        InterlockedExchange(&g_dllmain_hook_mask, mask);
        check_and_hook_loaded_gfx_dlls(0);
    }
    return TRUE;
}
