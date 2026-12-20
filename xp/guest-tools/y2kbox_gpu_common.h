/*
 * Shared GPU compatibility profile definitions, Direct3D/DirectDraw ABI
 * layouts, bounded string helpers, and Ring-3 VMPort GuestRPC client for
 * Y2KBox Windows XP Guest Tools.
 *
 * Targets 32-bit Windows XP (i686) with zero non-inbox runtime dependencies.
 */

#ifndef Y2KBOX_GPU_COMMON_H
#define Y2KBOX_GPU_COMMON_H

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0501
#endif
#ifndef WINVER
#define WINVER 0x0501
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <string.h>

#define Y2KBOX_VMWARE_VENDOR_ID 0x15ADu
#define Y2KBOX_VMWARE_DEVICE_ID 0x0405u

/* --- Minimal D3D9 / D3D8 / DDraw7 ABI layouts (32-bit x86, pack(4)) --- */

#pragma pack(push, 4)
typedef struct {
    char Driver[512];
    char Description[512];
    char DeviceName[32];
    LARGE_INTEGER DriverVersion;
    DWORD VendorId;
    DWORD DeviceId;
    DWORD SubSysId;
    DWORD Revision;
    GUID DeviceIdentifier;
    DWORD WHQLLevel;
} Y2K_D3DADAPTER_IDENTIFIER9;

typedef struct {
    char Driver[512];
    char Description[512];
    LARGE_INTEGER DriverVersion;
    DWORD VendorId;
    DWORD DeviceId;
    DWORD SubSysId;
    DWORD Revision;
    GUID DeviceIdentifier;
    DWORD WHQLLevel;
} Y2K_D3DADAPTER_IDENTIFIER8;
typedef struct {
    UINT Width;
    UINT Height;
    UINT RefreshRate;
    UINT Format;
} Y2K_D3DDISPLAYMODE;

typedef struct {
    UINT BackBufferWidth;
    UINT BackBufferHeight;
    UINT BackBufferFormat;
    UINT BackBufferCount;
    UINT MultiSampleType;
    DWORD MultiSampleQuality;
    UINT SwapEffect;
    HWND hDeviceWindow;
    BOOL Windowed;
    BOOL EnableAutoDepthStencil;
    UINT AutoDepthStencilFormat;
    DWORD Flags;
    UINT FullScreen_RefreshRateInHz;
    UINT PresentationInterval;
} Y2K_D3DPRESENT_PARAMETERS;
#pragma pack(pop)

typedef Y2K_D3DADAPTER_IDENTIFIER8 Y2K_DDDEVICEIDENTIFIER2;

typedef char y2k_check_d3d9_size[(sizeof(Y2K_D3DADAPTER_IDENTIFIER9) == 1100) ? 1 : -1];
typedef char y2k_check_d3d8_size[(sizeof(Y2K_D3DADAPTER_IDENTIFIER8) == 1068) ? 1 : -1];

typedef enum {
    Y2KBOX_PROFILE_NATIVE = 0,
    Y2KBOX_PROFILE_NVIDIA_6800GT = 1,
} Y2KBoxGpuProfileId;

typedef struct {
    Y2KBoxGpuProfileId id;
    const char *key;
    const char *description;
    const char *driver;
    const char *pnp_device_id;
    DWORD vendor_id;
    DWORD device_id;
    DWORD subsys_id;
    DWORD revision;
    DWORD ver_high; /* MAKELONG(minor, major) */
    DWORD ver_low;  /* MAKELONG(build, subminor) */
    GUID device_guid;
} Y2KBoxGpuProfile;

static const Y2KBoxGpuProfile g_y2kbox_gpu_profiles[] = {
    {
        Y2KBOX_PROFILE_NATIVE,
        "native",
        "VMware SVGA II",
        "vmx_fb.dll",
        "PCI\\VEN_15AD&DEV_0405&SUBSYS_040515AD&REV_00",
        0x15ADu,
        0x0405u,
        0x040515ADu,
        0x00u,
        ((12u << 16) | 1u),
        (8u << 16),
        { 0xD7B71B4Du, 0x4745u, 0x11CFu, { 0x1D, 0x76, 0x0D, 0x24, 0xAE, 0xC2, 0xC1, 0x35 } }
    },
    {
        /*
         * NVIDIA GeForce 6800 GT (NV40, D3D9.0c / SM 3.0) with ForceWare 66.93
         * (6.14.10.6693).
         */
        Y2KBOX_PROFILE_NVIDIA_6800GT,
        "nvidia-6800gt",
        "NVIDIA GeForce 6800 GT",
        "nv4_disp.dll",
        "PCI\\VEN_10DE&DEV_0045&SUBSYS_004510DE&REV_A1",
        0x10DEu,
        0x0045u,
        0x004510DEu,
        0xA1u,
        ((6u << 16) | 14u),
        ((10u << 16) | 6693u),
        { 0xD7B71E3Eu, 0x4305u, 0x11CFu, { 0x59, 0x62, 0x0D, 0x24, 0x00, 0xC2, 0xCB, 0x35 } }
    }
};

/* --- Bounded ASCII & UTF-16 helpers (CWE-120 / CWE-126 safe) --- */

static inline size_t y2kbox_strnlen(const char *s, size_t max_len)
{
    size_t n = 0;
    if (!s) {
        return 0;
    }
    while (n < max_len && s[n] != '\0') {
        n++;
    }
    return n;
}

static inline void y2kbox_copy_str(char *dst, size_t dst_cap, const char *src)
{
    size_t i = 0;
    if (!dst || dst_cap == 0) {
        return;
    }
    if (src) {
        while (i + 1 < dst_cap && src[i] != '\0') {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static inline void y2kbox_copy_nstr(char *dst, size_t dst_cap,
                                    const char *src, size_t count)
{
    size_t i = 0;
    if (!dst || dst_cap == 0) {
        return;
    }
    if (src) {
        size_t limit = (count < dst_cap - 1) ? count : (dst_cap - 1);
        while (i < limit && src[i] != '\0') {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static inline void y2kbox_append_str(char *dst, size_t dst_cap, const char *src)
{
    size_t used;
    size_t i = 0;
    if (!dst || dst_cap == 0 || !src) {
        return;
    }
    used = y2kbox_strnlen(dst, dst_cap);
    if (used >= dst_cap - 1) {
        dst[dst_cap - 1] = '\0';
        return;
    }
    while (used + i + 1 < dst_cap && src[i] != '\0') {
        dst[used + i] = src[i];
        i++;
    }
    dst[used + i] = '\0';
}

static inline void y2kbox_copy_wstr_ascii(WCHAR *dst, size_t dst_cap, const char *src)
{
    size_t i = 0;
    if (!dst || dst_cap == 0) {
        return;
    }
    if (src) {
        while (i + 1 < dst_cap && src[i] != '\0') {
            dst[i] = (WCHAR)(unsigned char)src[i];
            i++;
        }
    }
    dst[i] = L'\0';
}

static inline int y2kbox_ascii_tolower(int c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A' + 'a';
    }
    return c;
}

static inline int y2kbox_stricmp_ascii(const char *a, const char *b)
{
    if (!a || !b) {
        return a == b ? 0 : (a ? 1 : -1);
    }
    while (*a && *b) {
        int ca = y2kbox_ascii_tolower((unsigned char)*a);
        int cb = y2kbox_ascii_tolower((unsigned char)*b);
        if (ca != cb) {
            return ca - cb;
        }
        a++;
        b++;
    }
    return y2kbox_ascii_tolower((unsigned char)*a) -
           y2kbox_ascii_tolower((unsigned char)*b);
}

static inline int y2kbox_contains_ci_ascii(const char *haystack, const char *needle)
{
    size_t nlen;
    if (!haystack || !needle || !needle[0]) {
        return 0;
    }
    nlen = y2kbox_strnlen(needle, 256);
    for (; *haystack; haystack++) {
        size_t i = 0;
        while (i < nlen && haystack[i] &&
               y2kbox_ascii_tolower((unsigned char)haystack[i]) ==
               y2kbox_ascii_tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) {
            return 1;
        }
    }
    return 0;
}

static inline const Y2KBoxGpuProfile *y2kbox_profile_by_id(Y2KBoxGpuProfileId id)
{
    size_t i;
    for (i = 0; i < sizeof(g_y2kbox_gpu_profiles) / sizeof(g_y2kbox_gpu_profiles[0]); i++) {
        if (g_y2kbox_gpu_profiles[i].id == id) {
            return &g_y2kbox_gpu_profiles[i];
        }
    }
    return &g_y2kbox_gpu_profiles[0];
}

static inline Y2KBoxGpuProfileId y2kbox_parse_profile_key(const char *key)
{
    size_t i;
    if (!key) {
        return Y2KBOX_PROFILE_NVIDIA_6800GT;
    }
    for (i = 0; i < sizeof(g_y2kbox_gpu_profiles) / sizeof(g_y2kbox_gpu_profiles[0]); i++) {
        if (y2kbox_stricmp_ascii(key, g_y2kbox_gpu_profiles[i].key) == 0) {
            return g_y2kbox_gpu_profiles[i].id;
        }
    }
    return Y2KBOX_PROFILE_NVIDIA_6800GT;
}

static inline void y2kbox_apply_profile_d3d9(Y2K_D3DADAPTER_IDENTIFIER9 *ident,
                                             const Y2KBoxGpuProfile *prof)
{
    y2kbox_copy_str(ident->Driver, sizeof(ident->Driver), prof->driver);
    y2kbox_copy_str(ident->Description, sizeof(ident->Description), prof->description);
    /* Preserve ident->DeviceName (e.g. \\.\DISPLAY1) verbatim. */
    if (ident->DeviceName[0] == '\0') {
        y2kbox_copy_str(ident->DeviceName, sizeof(ident->DeviceName), "\\\\.\\DISPLAY1");
    }
    ident->DriverVersion.HighPart = (LONG)prof->ver_high;
    ident->DriverVersion.LowPart = prof->ver_low;
    ident->VendorId = prof->vendor_id;
    ident->DeviceId = prof->device_id;
    ident->SubSysId = prof->subsys_id;
    ident->Revision = prof->revision;
    ident->DeviceIdentifier = prof->device_guid;
    ident->WHQLLevel = 1;
}

static inline void y2kbox_apply_profile_d3d8(Y2K_D3DADAPTER_IDENTIFIER8 *ident,
                                             const Y2KBoxGpuProfile *prof)
{
    y2kbox_copy_str(ident->Driver, sizeof(ident->Driver), prof->driver);
    y2kbox_copy_str(ident->Description, sizeof(ident->Description), prof->description);
    ident->DriverVersion.HighPart = (LONG)prof->ver_high;
    ident->DriverVersion.LowPart = prof->ver_low;
    ident->VendorId = prof->vendor_id;
    ident->DeviceId = prof->device_id;
    ident->SubSysId = prof->subsys_id;
    ident->Revision = prof->revision;
    ident->DeviceIdentifier = prof->device_guid;
    ident->WHQLLevel = 1;
}

static inline void y2kbox_apply_profile_display_a(DISPLAY_DEVICEA *dd,
                                                  const Y2KBoxGpuProfile *prof)
{
    y2kbox_copy_str(dd->DeviceString, sizeof(dd->DeviceString), prof->description);
    y2kbox_copy_str(dd->DeviceID, sizeof(dd->DeviceID), prof->pnp_device_id);
}

static inline void y2kbox_apply_profile_display_w(DISPLAY_DEVICEW *dd,
                                                  const Y2KBoxGpuProfile *prof)
{
    y2kbox_copy_wstr_ascii(dd->DeviceString,
                           sizeof(dd->DeviceString) / sizeof(WCHAR),
                           prof->description);
    y2kbox_copy_wstr_ascii(dd->DeviceID,
                           sizeof(dd->DeviceID) / sizeof(WCHAR),
                           prof->pnp_device_id);
}

/* --- Ring-3 VMPort GuestRPC client (implemented in y2kbox_vmport_client.c) --- */

int y2kbox_vmport_rpci(const char *cmd, char *out_buf, size_t out_cap);
int y2kbox_query_host_gpu_profile(Y2KBoxGpuProfileId *out_id);

#endif /* Y2KBOX_GPU_COMMON_H */
