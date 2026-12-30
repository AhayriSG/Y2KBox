/*
 * Y2KBox Windows XP Guest Tools Installer (Y2KBoxTools.exe)
 *
 * One-click native Windows XP utility that installs or uninstalls
 * y2kbox_gpu.dll into %SystemRoot%\System32 and registers it cleanly in
 * HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Windows\AppInit_DLLs.
 *
 * Also includes a live D3D9 adapter & HAL CreateDevice probe (spawned in a
 * fresh child process) so users immediately verify the GPU identity and
 * hardware Direct3D 9 initialization seen by XP games.
 */

#include "y2kbox_d3d9_probe.h"
#include "y2kbox_dll_deploy.h"
#include <stdio.h>

#define APPINIT_REG_KEY   "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Windows"
#define APPINIT_REG_VALUE "AppInit_DLLs"
#define SHIM_DLL_NAME     "y2kbox_gpu.dll"

#define IDC_STATUS_TEXT   101
#define IDC_BTN_INSTALL   102
#define IDC_BTN_UNINSTALL 103
#define IDC_BTN_TEST      104
#define IDC_BTN_CLOSE     105
#define IDC_CHK_TELEMETRY 106
#define IDC_HELP_TEXT     107

#define TELEMETRY_KEY       "guestinfo.y2kbox.telemetry_enabled"
#define D3D_TELEMETRY_PATH  "C:\\y2kbox_d3d_telemetry.txt"
#define D3D9_TRACE_PATH     "C:\\y2kbox_d3d9_trace.txt"

static HWND g_status_edit = NULL;
static HWND g_telemetry_chk = NULL;
static HWND g_help_edit = NULL;

/* Returns 1 when the host reports an explicit value; *enabled gets its state. */
static int query_telemetry_flag(int *enabled)
{
    char reply[64];
    if (y2kbox_vmport_rpci("info-get " TELEMETRY_KEY, reply, sizeof(reply)) &&
        reply[0] == '1' && reply[1] == ' ') {
        *enabled = (reply[2] == '1');
        return 1;
    }
    *enabled = 0;
    return 0;
}

static int set_telemetry_flag(int enabled)
{
    char reply[64];
    return y2kbox_vmport_rpci(enabled ? "info-set " TELEMETRY_KEY " 1"
                                      : "info-set " TELEMETRY_KEY " 0",
                              reply, sizeof(reply)) &&
           reply[0] == '1';
}

static int guest_file_exists(const char *path)
{
    DWORD attrs = GetFileAttributesA(path);
    return attrs != INVALID_FILE_ATTRIBUTES &&
           !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

/* OPEN_ALWAYS preserves an existing trace log while creating a missing trigger. */
static int set_d3d9_trace_file(int enabled)
{
    if (enabled) {
        HANDLE file = CreateFileA(D3D9_TRACE_PATH, GENERIC_WRITE,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file == INVALID_HANDLE_VALUE) {
            return 0;
        }
        CloseHandle(file);
        return 1;
    }

    if (DeleteFileA(D3D9_TRACE_PATH)) {
        return 1;
    }
    {
        DWORD err = GetLastError();
        return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
    }
}

static void get_system32_dll_path(char *out, size_t cap)
{
    UINT len = GetSystemDirectoryA(out, (UINT)cap);
    if (len == 0 || len + sizeof("\\" SHIM_DLL_NAME) >= cap) {
        out[0] = '\0';
        return;
    }
    if (out[len - 1] != '\\') {
        out[len++] = '\\';
        out[len] = '\0';
    }
    y2kbox_append_str(out, cap, SHIM_DLL_NAME);
}

static void get_local_dll_path(char *out, size_t cap)
{
    char *slash;
    if (GetModuleFileNameA(NULL, out, (DWORD)cap) == 0) {
        out[0] = '\0';
        return;
    }
    out[cap - 1] = '\0';
    slash = strrchr(out, '\\');
    if (slash) {
        slash[1] = '\0';
    } else {
        out[0] = '\0';
    }
    y2kbox_append_str(out, cap, SHIM_DLL_NAME);
}

static int read_appinit_value(char *out, size_t cap)
{
    HKEY key = NULL;
    DWORD type = 0;
    DWORD size = (DWORD)cap;
    LONG rc;

    out[0] = '\0';
    rc = RegOpenKeyExA(HKEY_LOCAL_MACHINE, APPINIT_REG_KEY, 0, KEY_READ, &key);
    if (rc != ERROR_SUCCESS) {
        return 0;
    }
    rc = RegQueryValueExA(key, APPINIT_REG_VALUE, NULL, &type, (LPBYTE)out, &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) {
        out[0] = '\0';
        return 0;
    }
    out[cap - 1] = '\0';
    return 1;
}

static int appinit_contains_token(const char *list, const char *token)
{
    const char *p = list;
    size_t tok_len = y2kbox_strnlen(token, 260);
    while (*p) {
        while (*p == ' ' || *p == ',' || *p == '\t') {
            p++;
        }
        if (!*p) {
            break;
        }
        {
            const char *start = p;
            size_t len;
            while (*p && *p != ' ' && *p != ',' && *p != '\t') {
                p++;
            }
            len = (size_t)(p - start);
            if (len == tok_len && len < 64) {
                char buf[64];
                y2kbox_copy_nstr(buf, sizeof(buf), start, len);
                if (y2kbox_stricmp_ascii(buf, token) == 0) {
                    return 1;
                }
            }
        }
    }
    return 0;
}

static int update_appinit_registration(int enable, char *err_buf, size_t err_cap)
{
    char current[2048];
    char updated[2048];
    const char *p;
    HKEY key = NULL;
    LONG rc;
    size_t updated_len;

    read_appinit_value(current, sizeof(current));
    updated[0] = '\0';

    /* Rebuild token list without SHIM_DLL_NAME */
    p = current;
    while (*p) {
        const char *start;
        size_t len;
        while (*p == ' ' || *p == ',' || *p == '\t') {
            p++;
        }
        if (!*p) {
            break;
        }
        start = p;
        while (*p && *p != ' ' && *p != ',' && *p != '\t') {
            p++;
        }
        len = (size_t)(p - start);
        if (len > 0 && len < 260) {
            char tok[260];
            y2kbox_copy_nstr(tok, sizeof(tok), start, len);
            if (y2kbox_stricmp_ascii(tok, SHIM_DLL_NAME) != 0) {
                if (updated[0] != '\0') {
                    y2kbox_append_str(updated, sizeof(updated), " ");
                }
                y2kbox_append_str(updated, sizeof(updated), tok);
            }
        }
    }

    if (enable) {
        if (updated[0] != '\0') {
            y2kbox_append_str(updated, sizeof(updated), " ");
        }
        y2kbox_append_str(updated, sizeof(updated), SHIM_DLL_NAME);
    }

    rc = RegOpenKeyExA(HKEY_LOCAL_MACHINE, APPINIT_REG_KEY, 0, KEY_SET_VALUE, &key);
    if (rc != ERROR_SUCCESS) {
        snprintf(err_buf, err_cap,
                 "Cannot open Windows registry key (error %lu). Run as Administrator.",
                 (unsigned long)rc);
        return 0;
    }

    updated_len = y2kbox_strnlen(updated, sizeof(updated));
    rc = RegSetValueExA(key, APPINIT_REG_VALUE, 0, REG_SZ,
                        (const BYTE *)updated, (DWORD)(updated_len + 1));
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS) {
        snprintf(err_buf, err_cap,
                 "Failed to write AppInit_DLLs (error %lu).", (unsigned long)rc);
        return 0;
    }
    return 1;
}

static int do_install(char *msg, size_t msg_cap)
{
    char src[MAX_PATH];
    char dst[MAX_PATH];
    char reg_err[256];
    DWORD err = ERROR_SUCCESS;
    int deferred = 0;

    get_local_dll_path(src, sizeof(src));
    get_system32_dll_path(dst, sizeof(dst));

    if (!src[0] || GetFileAttributesA(src) == INVALID_FILE_ATTRIBUTES) {
        snprintf(msg, msg_cap, "Missing %s alongside Y2KBoxTools.exe.", SHIM_DLL_NAME);
        return 0;
    }
    if (!dst[0]) {
        snprintf(msg, msg_cap, "Unable to locate Windows System32 directory.");
        return 0;
    }

    if (!y2kbox_copy_file_normal(src, dst, &err)) {
        DWORD swap_err = 0;
        DWORD stage_err = 0;
        if (y2kbox_swap_in_use_dll(src, dst, &swap_err)) {
            deferred = 0;
        } else if (y2kbox_stage_dll_for_reboot(src, dst, &stage_err)) {
            deferred = 1;
        } else {
            snprintf(msg, msg_cap,
                     "Failed to install %s into System32 (copy=%lu, swap=%lu, stage=%lu). "
                     "Please run Y2KBoxTools.exe as Administrator.",
                     SHIM_DLL_NAME, (unsigned long)err,
                     (unsigned long)swap_err, (unsigned long)stage_err);
            return 0;
        }
    }

    if (!update_appinit_registration(1, reg_err, sizeof(reg_err))) {
        snprintf(msg, msg_cap, "%s", reg_err);
        return 0;
    }

    if (deferred) {
        snprintf(msg, msg_cap,
                 "Updated %s (replacement scheduled on next reboot because a running app is using the old copy).",
                 SHIM_DLL_NAME);
    } else {
        snprintf(msg, msg_cap,
                 "Y2KBox Guest Tools installed!\r\n\r\n"
                 "Eligible games can now use the GPU identity selected in "
                 "Y2KBox (Settings > Display) without per-game file edits. "
                 "The package also includes targeted Direct3D 6 color-keyed "
                 "texture, Direct3D 9, and Direct3D 8 compatibility fixes, "
                 "plus an 8-bpp DirectDraw fix for "
                 "supported VMware SVGA hardware.\r\n\r\n"
                 "The Direct3D 8 fix has helped resolve graphical issues "
                 "in Pro Evolution Soccer 3. Army Men: Toys in Space now works "
                 "with full hardware acceleration. The VMware SVGA II display "
                 "driver remains installed and unchanged.");
    }
    return 1;
}

static int do_uninstall(char *msg, size_t msg_cap)
{
    char dst[MAX_PATH];
    char reg_err[256];

    if (!update_appinit_registration(0, reg_err, sizeof(reg_err))) {
        snprintf(msg, msg_cap, "%s", reg_err);
        return 0;
    }

    get_system32_dll_path(dst, sizeof(dst));
    if (dst[0] && GetFileAttributesA(dst) != INVALID_FILE_ATTRIBUTES) {
        if (!y2kbox_remove_dll(dst)) {
            snprintf(msg, msg_cap,
                     "Unregistered from AppInit_DLLs. %s will be removed on next reboot.",
                     SHIM_DLL_NAME);
            return 1;
        }
    }

    snprintf(msg, msg_cap,
             "Y2KBox GPU Compatibility Helper uninstalled cleanly.\r\n"
             "Games will now see the native VMware SVGA II adapter identity.");
    return 1;
}

static void run_child_probe_dialog(HWND owner)
{
    char exe[MAX_PATH];
    char cmd[MAX_PATH + 32];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;

    if (GetModuleFileNameA(NULL, exe, sizeof(exe)) == 0) {
        return;
    }
    exe[sizeof(exe) - 1] = '\0';
    snprintf(cmd, sizeof(cmd), "\"%s\" /probe-gui", exe);

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    } else {
        char buf[1024];
        y2kbox_probe_d3d9_identity(buf, sizeof(buf));
        MessageBoxA(owner, buf, "Y2KBox D3D9 Identity Probe", MB_OK | MB_ICONINFORMATION);
    }
}

static void refresh_status_text(void)
{
    char dst[MAX_PATH];
    char appinit[2048];
    char status[1024];
    int dll_present;
    int reg_present;
    Y2KBoxGpuProfileId host_id = Y2KBOX_PROFILE_NATIVE;
    int host_connected;
    int telem_on;
    int telem_set;
    int telem_file_on;
    int telem_active;
    int trace_on;
    const char *telem_status;
    const Y2KBoxGpuProfile *prof;

    get_system32_dll_path(dst, sizeof(dst));
    dll_present = (dst[0] && GetFileAttributesA(dst) != INVALID_FILE_ATTRIBUTES);
    read_appinit_value(appinit, sizeof(appinit));
    reg_present = appinit_contains_token(appinit, SHIM_DLL_NAME);
    host_connected = y2kbox_query_host_gpu_profile(&host_id);
    prof = y2kbox_profile_by_id(host_id);
    telem_set = query_telemetry_flag(&telem_on);
    telem_file_on = guest_file_exists(D3D_TELEMETRY_PATH);
    telem_active = telem_set ? telem_on : telem_file_on;
    trace_on = guest_file_exists(D3D9_TRACE_PATH);

    /* Keep the single checkbox unified, including when the legacy manual
     * frame-telemetry flag file is being used. */
    if (telem_active && !trace_on) {
        trace_on = set_d3d9_trace_file(1);
    }

    if (telem_set) {
        telem_status = telem_on ? "ON (VMPort; reported in Detailed host logs)" : "OFF";
    } else {
        telem_status = telem_file_on ? "ON (manual guest flag file)" : "OFF (not set)";
    }

    if (g_telemetry_chk) {
        SendMessageA(g_telemetry_chk, BM_SETCHECK,
                     (telem_active || trace_on) ?
                     BST_CHECKED : BST_UNCHECKED, 0);
    }

    snprintf(status, sizeof(status),
             "Y2KBox Windows XP GPU Compatibility Helper\r\n"
             "------------------------------------------------------------\r\n"
             "Helper Status : %s\r\n"
             "System32 DLL  : %s\r\n"
             "AppInit_DLLs  : %s\r\n"
             "Y2KBox Host   : %s\r\n"
             "Active Profile: %s (%04lX:%04lX)\r\n"
             "D3D Frame Telemetry: %s\r\n"
             "D3D9 API Trace     : %s\r\n\r\n"
             "How it works:\r\n"
             "Keeps your VMware SVGA II driver (15AD:0405) intact while "
             "reporting a period-accurate GPU identity to Direct3D 8/9 and "
             "DirectDraw games that otherwise force software rendering.\r\n\r\n"
             "Change the GPU profile anytime in Y2KBox > Settings > Display.",
             (dll_present && reg_present) ? "INSTALLED" : "NOT INSTALLED",
             dll_present ? dst : "Not copied",
             reg_present ? "Registered" : "Not registered",
             host_connected ? "Connected via VMPort" : "Not detected (host profile unavailable)",
             host_connected ? prof->description : "N/A",
             host_connected ? (unsigned long)prof->vendor_id : 0ul,
             host_connected ? (unsigned long)prof->device_id : 0ul,
             telem_status,
             trace_on ? "ON (C:\\y2kbox_d3d9_trace.txt)" : "OFF");

    if (g_status_edit) {
        SetWindowTextA(g_status_edit, status);
    }
}

static LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        HWND ctrl;

        g_status_edit = CreateWindowExA(
            WS_EX_CLIENTEDGE, "EDIT", "",
            WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL,
            14, 14, 456, 170, hwnd, (HMENU)(uintptr_t)IDC_STATUS_TEXT, NULL, NULL);
        SendMessageA(g_status_edit, WM_SETFONT, (WPARAM)font, TRUE);

        g_telemetry_chk = CreateWindowA(
            "BUTTON", "Enable D3D telemetry (also enables D3D8/9 API tracing)",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            14, 192, 456, 20, hwnd, (HMENU)(uintptr_t)IDC_CHK_TELEMETRY, NULL, NULL);
        SendMessageA(g_telemetry_chk, WM_SETFONT, (WPARAM)font, TRUE);

        g_help_edit = CreateWindowExA(
            WS_EX_CLIENTEDGE, "EDIT",
            "Y2KBOX GUEST TOOLS\r\n"
            "Install once to enable GPU identity support and targeted Direct3D 6 color-keyed texture, Direct3D 8/9, and 8-bpp DirectDraw compatibility fixes. Guest Tools keep the VMware SVGA II display driver in place and also provide optional graphics diagnostics.\r\n\r\n"
            "TESTER QUICK START\r\n"
            "Copy the entire Y2KBox Guest Tools folder to your XP Desktop (keep Y2KBoxTools.exe and y2kbox_gpu.dll together). You will not need to mount the Guest Tools disc each time.\r\n\r\n"
            "Enable D3D telemetry above, launch the affected game, and get to the scene where the problem occurs. While in that scene, start a host Detailed capture with Ctrl+Alt+L, then reproduce the issue. The host automatically adds that game's buffered D3D device-init record to the capture.\r\n\r\n"
            "After exiting the game, collect guest-side files inside Windows XP: C:\\y2kbox_d3d8_trace.txt, C:\\y2kbox_d3d9_trace.txt and any game-generated logs (check the game folder and My Documents). Separately, on the host, collect the matching y2kbox-log-*.log.gz and PNG snapshot from the same directory as the Y2KBox executable on the host PC.\r\n\r\n"
            "Disable D3D telemetry after collecting the logs. Update Guest Tools whenever Y2KBox is updated. For a clean reinstall: Uninstall, reboot Windows XP, then install the latest Guest Tools package.",
            WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL,
            14, 220, 456, 150, hwnd, (HMENU)(uintptr_t)IDC_HELP_TEXT, NULL, NULL);
        SendMessageA(g_help_edit, WM_SETFONT, (WPARAM)font, TRUE);

        ctrl = CreateWindowA("BUTTON", "Install / Update",
                             WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                             14, 380, 120, 28, hwnd, (HMENU)(uintptr_t)IDC_BTN_INSTALL, NULL, NULL);
        SendMessageA(ctrl, WM_SETFONT, (WPARAM)font, TRUE);

        ctrl = CreateWindowA("BUTTON", "Uninstall",
                             WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                             144, 380, 95, 28, hwnd, (HMENU)(uintptr_t)IDC_BTN_UNINSTALL, NULL, NULL);
        SendMessageA(ctrl, WM_SETFONT, (WPARAM)font, TRUE);

        ctrl = CreateWindowA("BUTTON", "Test D3D9 Identity",
                             WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                             249, 380, 130, 28, hwnd, (HMENU)(uintptr_t)IDC_BTN_TEST, NULL, NULL);
        SendMessageA(ctrl, WM_SETFONT, (WPARAM)font, TRUE);

        ctrl = CreateWindowA("BUTTON", "Close",
                             WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                             389, 380, 81, 28, hwnd, (HMENU)(uintptr_t)IDC_BTN_CLOSE, NULL, NULL);
        SendMessageA(ctrl, WM_SETFONT, (WPARAM)font, TRUE);

        refresh_status_text();
        return 0;
    }
    case WM_COMMAND: {
        char result[512];
        switch (LOWORD(wp)) {
        case IDC_BTN_INSTALL:
            if (do_install(result, sizeof(result))) {
                refresh_status_text();
                MessageBoxA(hwnd, result, "Y2KBox Guest Tools", MB_OK | MB_ICONINFORMATION);
            } else {
                MessageBoxA(hwnd, result, "Y2KBox Guest Tools", MB_OK | MB_ICONERROR);
            }
            return 0;
        case IDC_BTN_UNINSTALL:
            if (do_uninstall(result, sizeof(result))) {
                refresh_status_text();
                MessageBoxA(hwnd, result, "Y2KBox Guest Tools", MB_OK | MB_ICONINFORMATION);
            } else {
                MessageBoxA(hwnd, result, "Y2KBox Guest Tools", MB_OK | MB_ICONERROR);
            }
            return 0;
        case IDC_BTN_TEST:
            run_child_probe_dialog(hwnd);
            return 0;
        case IDC_CHK_TELEMETRY: {
            int want = (SendMessageA(g_telemetry_chk, BM_GETCHECK, 0, 0) == BST_CHECKED);
            int trace_existed = guest_file_exists(D3D9_TRACE_PATH);

            if (want) {
                if (!set_d3d9_trace_file(1)) {
                    MessageBoxA(hwnd,
                                "Could not create C:\\y2kbox_d3d9_trace.txt. Check that the C: drive is writable.",
                                "Y2KBox Guest Tools", MB_OK | MB_ICONERROR);
                } else if (!set_telemetry_flag(1)) {
                    if (!trace_existed) {
                        set_d3d9_trace_file(0);
                    }
                    MessageBoxA(hwnd, "Could not reach the Y2KBox host over VMPort. D3D frame telemetry was not enabled.",
                                "Y2KBox Guest Tools", MB_OK | MB_ICONERROR);
                }
            } else {
                if (!set_telemetry_flag(0)) {
                    MessageBoxA(hwnd, "Could not reach the Y2KBox host over VMPort. D3D frame telemetry was not changed.",
                                "Y2KBox Guest Tools", MB_OK | MB_ICONERROR);
                } else if (!set_d3d9_trace_file(0)) {
                    MessageBoxA(hwnd,
                                "Host-side D3D frame telemetry is now off, but C:\\y2kbox_d3d9_trace.txt could not be removed. Exit all games and try again.",
                                "Y2KBox Guest Tools", MB_OK | MB_ICONERROR);
                }
            }
            refresh_status_text();
            return 0;
        }
        case IDC_BTN_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        default:
            break;
        }
        break;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hinst, HINSTANCE hprev, LPSTR cmdline, int show)
{
    WNDCLASSA wc;
    HWND hwnd;
    MSG msg;

    (void)hprev;

    if (cmdline && cmdline[0]) {
        char result[1024];
        if (y2kbox_contains_ci_ascii(cmdline, "/probe-gui")) {
            y2kbox_probe_d3d9_identity(result, sizeof(result));
            MessageBoxA(NULL, result, "Y2KBox D3D9 Identity Probe",
                        MB_OK | MB_ICONINFORMATION);
            return 0;
        }
        if (y2kbox_contains_ci_ascii(cmdline, "/install")) {
            return do_install(result, sizeof(result)) ? 0 : 1;
        }
        if (y2kbox_contains_ci_ascii(cmdline, "/uninstall")) {
            return do_uninstall(result, sizeof(result)) ? 0 : 1;
        }
    }

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = main_wnd_proc;
    wc.hInstance = hinst;
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.lpszClassName = "Y2KBoxGuestToolsWnd";
    RegisterClassA(&wc);

    hwnd = CreateWindowExA(
        0, wc.lpszClassName, "Y2KBox Guest Tools",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 494, 460,
        NULL, NULL, hinst, NULL);
    if (!hwnd) {
        return 1;
    }

    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return 0;
}
