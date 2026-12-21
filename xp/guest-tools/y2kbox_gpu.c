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
#include <stdio.h>

/* IID_IDirectDraw7 = {15e65ec0-3b9c-11d2-b92f-00609797ea5b} */
static const GUID Y2K_IID_IDirectDraw7 = {
    0x15E65EC0u, 0x3B9Cu, 0x11D2u,
    { 0xB9, 0x2F, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B }
};

/* --- Active GPU profile cache (lazily queried over VMPort GuestRPC) --- */

static volatile LONG g_profile_state = 0; /* 0 = uninit, 1 = resolving, 2 = ready */
static Y2KBoxGpuProfileId g_active_profile = Y2KBOX_PROFILE_NATIVE;
static volatile LONG g_saw_vmware_adapter = 0;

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

static PFN_Direct3DCreate9 g_orig_Direct3DCreate9 = NULL;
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
    void *obj = g_orig_Direct3DCreate9 ? g_orig_Direct3DCreate9(sdk_version) : NULL;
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
    fn = (void *)GetProcAddress(mod, "Direct3DCreate9");
    if (!fn || !y2kbox_install_hotpatch(fn, (void *)hook_Direct3DCreate9,
                                        (void **)&g_orig_Direct3DCreate9)) {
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

static PFN_Direct3DCreate8 g_orig_Direct3DCreate8 = NULL;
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

static void *WINAPI hook_Direct3DCreate8(UINT sdk_version)
{
    void *obj = g_orig_Direct3DCreate8 ? g_orig_Direct3DCreate8(sdk_version) : NULL;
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
    fn = (void *)GetProcAddress(mod, "Direct3DCreate8");
    if (!fn || !y2kbox_install_hotpatch(fn, (void *)hook_Direct3DCreate8,
                                        (void **)&g_orig_Direct3DCreate8)) {
        InterlockedExchange(&g_d3d8_hooked, 0);
        if (fn && allow_trace_log) {
            log_hotpatch_failure("Direct3DCreate8", mod, fn,
                                 &g_d3d8_hotpatch_fail_logged);
        }
    }
}

/* --- DirectDraw 7 hook --- */

typedef HRESULT (WINAPI *PFN_DirectDrawCreateEx)(
    GUID *lpGuid, void **lplpDD, const GUID *iid, void *pUnkOuter);
typedef HRESULT (WINAPI *PFN_DD7_GetDeviceIdentifier)(
    void *self, Y2K_DDDEVICEIDENTIFIER2 *dddi, DWORD flags);

static PFN_DirectDrawCreateEx g_orig_DirectDrawCreateEx = NULL;
static void *g_orig_DD7_GetDeviceIdentifier = NULL;
static volatile LONG g_ddraw_hooked = 0;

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

static HRESULT WINAPI hook_DirectDrawCreateEx(
    GUID *lpGuid, void **lplpDD, const GUID *iid, void *pUnkOuter)
{
    HRESULT hr = g_orig_DirectDrawCreateEx ?
        g_orig_DirectDrawCreateEx(lpGuid, lplpDD, iid, pUnkOuter) : E_FAIL;
    if (SUCCEEDED(hr) && lplpDD && *lplpDD && iid &&
        memcmp(iid, &Y2K_IID_IDirectDraw7, sizeof(GUID)) == 0) {
        /* IDirectDraw7::GetDeviceIdentifier is vtable slot 27 */
        y2kbox_patch_vtable_slot(*lplpDD, 27, (void *)hook_DD7_GetDeviceIdentifier,
                                 &g_orig_DD7_GetDeviceIdentifier);
    }
    return hr;
}

static void try_hook_ddraw(HMODULE mod)
{
    void *fn;
    if (!mod || InterlockedCompareExchange(&g_ddraw_hooked, 1, 0) != 0) {
        return;
    }
    fn = (void *)GetProcAddress(mod, "DirectDrawCreateEx");
    if (!fn || !y2kbox_install_hotpatch(fn, (void *)hook_DirectDrawCreateEx,
                                        (void **)&g_orig_DirectDrawCreateEx)) {
        InterlockedExchange(&g_ddraw_hooked, 0);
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
    if (InterlockedCompareExchange(&g_ddraw_hooked, 0, 0) == 0) {
        mod = GetModuleHandleA("ddraw.dll");
        if (mod) {
            try_hook_ddraw(mod);
        }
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
        }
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

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved)
{
    (void)reserved;

    if (reason == DLL_PROCESS_ATTACH) {
        HMODULE hKernel32;
        HMODULE hUser32;

        DisableThreadLibraryCalls(hinst);
        if (y2kbox_should_skip_current_process()) {
            return FALSE;
        }

        hKernel32 = GetModuleHandleA("kernel32.dll");
        if (hKernel32) {
            y2kbox_install_hotpatch((void *)GetProcAddress(hKernel32, "LoadLibraryA"),
                                    (void *)hook_LoadLibraryA,
                                    (void **)&g_orig_LoadLibraryA);
            y2kbox_install_hotpatch((void *)GetProcAddress(hKernel32, "LoadLibraryW"),
                                    (void *)hook_LoadLibraryW,
                                    (void **)&g_orig_LoadLibraryW);
            y2kbox_install_hotpatch((void *)GetProcAddress(hKernel32, "LoadLibraryExA"),
                                    (void *)hook_LoadLibraryExA,
                                    (void **)&g_orig_LoadLibraryExA);
            y2kbox_install_hotpatch((void *)GetProcAddress(hKernel32, "LoadLibraryExW"),
                                    (void *)hook_LoadLibraryExW,
                                    (void **)&g_orig_LoadLibraryExW);
        }

        hUser32 = GetModuleHandleA("user32.dll");
        if (hUser32) {
            y2kbox_install_hotpatch((void *)GetProcAddress(hUser32, "EnumDisplayDevicesA"),
                                    (void *)hook_EnumDisplayDevicesA,
                                    (void **)&g_orig_EnumDisplayDevicesA);
            y2kbox_install_hotpatch((void *)GetProcAddress(hUser32, "EnumDisplayDevicesW"),
                                    (void *)hook_EnumDisplayDevicesW,
                                    (void **)&g_orig_EnumDisplayDevicesW);
        }

        check_and_hook_loaded_gfx_dlls(0);
    }
    return TRUE;
}
