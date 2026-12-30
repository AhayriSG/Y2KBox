/*
 * Y2KBox SDL2 + Dear ImGui frontend bootstrap.
 *
 * Dear ImGui is distributed under the MIT license. The upstream revision
 * and selected backend sources are pinned in subprojects/imgui.wrap.
 */

#include "qemu/osdep.h"
#include "ui/y2kbox-ui.h"
#include "ui/y2kbox-preferences.h"
#include "ui/y2kbox-diagnostics.h"
#include "ui/y2kbox-ui-browser.h"
#include "ui/y2kbox-ui-cdrom.h"
#include "ui/y2kbox-cdrom.h"
#include "ui/y2kbox-ui-floppy.h"
#include "ui/y2kbox-ui-help.h"
#include "hw/i386/vmport-gpu-identity.h"
extern "C" {
#include "system/runstate.h"
}

#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"

#include <algorithm>
#include <cfloat>
#include <filesystem>
#include <string>
#include <vector>

static bool y2kbox_ui_initialized;
static bool y2kbox_ui_show_about, y2kbox_ui_show_system_settings;
static bool y2kbox_ui_show_display_settings;
static bool y2kbox_ui_start_fullscreen;
static int y2kbox_ui_gpu_identity;
static std::string y2kbox_ui_display_error;
static bool y2kbox_ui_show_guest_tools_notice;
static std::string y2kbox_ui_guest_tools_notice;
static bool y2kbox_ui_show_usage_guide;
static bool y2kbox_ui_hide_usage_guide;
static bool y2kbox_ui_usage_guide_save_error;
static bool y2kbox_ui_show_hdd_browser;
static bool y2kbox_ui_show_cd_browser;
static bool y2kbox_ui_show_floppy_browser;
static bool y2kbox_ui_show_host_transfer_browser;
static int y2kbox_ui_host_transfer_mode;
static std::string y2kbox_ui_host_transfer_directory;
static std::string y2kbox_ui_host_transfer_browser_directory;
static std::string y2kbox_ui_host_transfer_error;
static bool y2kbox_ui_show_missing_hdd_dialog;
static bool y2kbox_ui_show_missing_cdrom_dialog;
static bool y2kbox_ui_show_missing_floppy_dialog;
static bool y2kbox_ui_hdd_image_missing;
static bool y2kbox_ui_hdd_restart_required;
static bool y2kbox_ui_floppy_image_missing;
static bool y2kbox_ui_hdd2_enabled;
static bool y2kbox_ui_hdd2_image_missing;
/* The shared HDD browser popup serves both HDD 1 and HDD 2. */
static bool y2kbox_ui_hdd_browser_for_second;
static bool y2kbox_ui_secondary_notice_pending;
static Y2KBoxFloppy2State y2kbox_ui_floppy2;
static bool y2kbox_ui_show_restart_warning;
static bool y2kbox_ui_show_diagnostic_restart_warning;
static bool y2kbox_ui_show_boot_priority_restart_warning;
static bool y2kbox_ui_grabbed;
static bool y2kbox_ui_mouse_in_menu_bar;
static bool y2kbox_ui_pending_keyboard_capture;
static bool y2kbox_ui_pending_mouse_capture;
static bool y2kbox_ui_active_overlay;
static SDL_Renderer *y2kbox_ui_renderer;
static int y2kbox_ui_window_width;
static int y2kbox_ui_window_height;
static float y2kbox_ui_frame_height;
static float y2kbox_ui_menu_bar_height;
static std::string y2kbox_ui_hdd_image;
static std::string y2kbox_ui_hdd2_image;
static std::string y2kbox_ui_hdd2_error;
static std::string y2kbox_ui_secondary_notice;
static std::string y2kbox_ui_missing_cdrom_path;
static std::string y2kbox_ui_missing_cdrom_error;
static std::string y2kbox_ui_missing_floppy_path;
static std::string y2kbox_ui_missing_floppy_error;
static std::string y2kbox_ui_browser_directory;
static std::string y2kbox_ui_browser_error;
static Y2KBoxBrowserNavState y2kbox_ui_hdd_nav;
static Y2KBoxBrowserNavState y2kbox_ui_host_transfer_nav;
static std::string y2kbox_ui_cd_directory;
static std::string y2kbox_ui_cd_error;
static std::string y2kbox_ui_floppy_directory;
static std::string y2kbox_ui_floppy_image;
static std::string y2kbox_ui_floppy_error;
static std::string y2kbox_ui_settings_error;
static int y2kbox_ui_diagnostic_mode;
static int y2kbox_ui_boot_priority;
static std::string y2kbox_ui_boot_priority_error;

static bool y2kbox_ui_any_dialog_open(void)
{
    return y2kbox_ui_show_about ||
           y2kbox_ui_show_system_settings ||
           y2kbox_ui_show_display_settings ||
           y2kbox_ui_show_usage_guide ||
           y2kbox_ui_show_hdd_browser ||
           y2kbox_ui_show_cd_browser ||
           y2kbox_ui_show_floppy_browser ||
           y2kbox_ui_show_host_transfer_browser ||
           y2kbox_ui_show_missing_hdd_dialog ||
           y2kbox_ui_show_missing_cdrom_dialog ||
           y2kbox_ui_show_missing_floppy_dialog ||
           y2kbox_ui_secondary_notice_pending ||
           y2kbox_ui_show_restart_warning ||
           y2kbox_ui_show_diagnostic_restart_warning ||
           y2kbox_ui_show_boot_priority_restart_warning ||
           y2kbox_ui_show_guest_tools_notice;
}

static void y2kbox_ui_insert_guest_tools_disc(void)
{
    char *base_path = SDL_GetBasePath();
    if (!base_path) {
        y2kbox_ui_guest_tools_notice =
            "Could not locate the Y2KBox application directory.";
        y2kbox_ui_show_guest_tools_notice = true;
        return;
    }

    char *iso_path = g_build_filename(base_path, "y2kbox-tools.iso", NULL);
    SDL_free(base_path);

    if (!g_file_test(iso_path, G_FILE_TEST_IS_REGULAR)) {
        y2kbox_ui_guest_tools_notice =
            std::string("Y2KBox Guest Tools disc image was not found:\n") +
            iso_path +
            "\n\nPlace y2kbox-tools.iso next to the Y2KBox executable and try again.";
        g_free(iso_path);
        y2kbox_ui_show_guest_tools_notice = true;
        return;
    }

    char *error_message = nullptr;
    if (!y2kbox_cdrom_mount_image(iso_path, &error_message)) {
        y2kbox_ui_guest_tools_notice = error_message ?
            error_message : "Unable to mount y2kbox-tools.iso.";
        g_free(error_message);
        g_free(iso_path);
        y2kbox_ui_show_guest_tools_notice = true;
        return;
    }

    g_free(iso_path);
    y2kbox_ui_guest_tools_notice =
        "Y2KBox Guest Tools disc inserted into the Windows XP CD-ROM drive.\n\n"
        "Open the CD-ROM drive inside Windows XP and run Y2KBoxTools.exe once "
        "to install GPU identity support and targeted Direct3D/DirectDraw "
        "compatibility fixes. Guest Tools also include optional graphics "
        "diagnostics and leave the VMware SVGA II driver in place.\n\n"
        "Your saved startup CD-ROM preference was not changed.";
    y2kbox_ui_show_guest_tools_notice = true;
}

static bool y2kbox_ui_is_qcow2(const std::filesystem::path &path)
{
    std::string extension = y2kbox_ui_path_to_utf8(path.extension());
    return g_ascii_strcasecmp(extension.c_str(), ".qcow2") == 0;
}

/*
 * Secondary drives that were turned on but could not be attached at launch
 * are explained once in a single dialog, shown when no other dialog is open.
 */
static void y2kbox_ui_add_secondary_notice(const std::string &message)
{
    if (!y2kbox_ui_secondary_notice.empty()) {
        y2kbox_ui_secondary_notice += "\n\n";
    }
    y2kbox_ui_secondary_notice += message;
    y2kbox_ui_secondary_notice_pending = true;
}

static void y2kbox_ui_select_hdd2_image(const std::filesystem::path &path)
{
    std::error_code error;
    std::filesystem::path absolute_path =
        std::filesystem::absolute(path, error);

    if (error || !std::filesystem::is_regular_file(absolute_path, error) ||
        error || !y2kbox_ui_is_qcow2(absolute_path)) {
        y2kbox_ui_browser_error = "Select an existing .qcow2 disk image.";
        return;
    }

    std::string selected_path = y2kbox_ui_path_to_utf8(absolute_path);
    /* QEMU cannot open one image file as two drives. */
    if (y2kbox_preferences_check_secondary_image(
            y2kbox_ui_hdd_image_missing ? nullptr : y2kbox_ui_hdd_image.c_str(),
            selected_path.c_str()) == Y2KBOX_SECONDARY_IMAGE_SAME_AS_PRIMARY) {
        y2kbox_ui_browser_error =
            "That image is already the primary HDD. Select a different image.";
        return;
    }
    if (selected_path == y2kbox_ui_hdd2_image && !y2kbox_ui_hdd2_image_missing) {
        ImGui::CloseCurrentPopup();
        return;
    }
    if (!y2kbox_preferences_set_hdd2_image(selected_path.c_str())) {
        y2kbox_ui_browser_error = "Could not save preferences.ini.";
        return;
    }

    y2kbox_ui_hdd2_image = selected_path;
    y2kbox_ui_hdd2_image_missing = false;
    y2kbox_ui_hdd2_error.clear();
    y2kbox_ui_show_hdd_browser = false;
    ImGui::CloseCurrentPopup();
    y2kbox_ui_show_restart_warning = true;
}

static void y2kbox_ui_select_hdd_image(const std::filesystem::path &path)
{
    if (y2kbox_ui_hdd_browser_for_second) {
        y2kbox_ui_select_hdd2_image(path);
        return;
    }
    std::error_code error;
    std::filesystem::path absolute_path =
        std::filesystem::absolute(path, error);

    if (error || !std::filesystem::is_regular_file(absolute_path, error) ||
        error || !y2kbox_ui_is_qcow2(absolute_path)) {
        y2kbox_ui_browser_error = "Select an existing .qcow2 disk image.";
        return;
    }

    std::string selected_path = y2kbox_ui_path_to_utf8(absolute_path);
    if (selected_path == y2kbox_ui_hdd_image) {
        if (y2kbox_ui_hdd_image_missing) {
            y2kbox_ui_hdd_image_missing = false;
            y2kbox_ui_hdd_restart_required = true;
            y2kbox_ui_show_restart_warning = true;
        }
        y2kbox_ui_show_hdd_browser = false;
        y2kbox_ui_show_cd_browser = false;
        ImGui::CloseCurrentPopup();
        return;
    }

    if (!y2kbox_preferences_set_hdd_image(selected_path.c_str())) {
        y2kbox_ui_browser_error = "Could not save preferences.ini.";
        return;
    }

    y2kbox_ui_hdd_image = selected_path;
    y2kbox_ui_hdd_image_missing = false;
    y2kbox_ui_hdd_restart_required = true;
    y2kbox_ui_show_hdd_browser = false;
    ImGui::CloseCurrentPopup();
    y2kbox_ui_show_restart_warning = true;
}



extern "C" bool y2kbox_ui_init(SDL_Window *window, SDL_Renderer *renderer)
{
    if (y2kbox_ui_initialized) {
        return true;
    }
    if (window == nullptr || renderer == nullptr) {
        return false;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    io.IniFilename = nullptr;

    ImGui::StyleColorsDark();

    if (!ImGui_ImplSDL2_InitForSDLRenderer(window, renderer)) {
        ImGui::DestroyContext();
        return false;
    }
    if (!ImGui_ImplSDLRenderer2_Init(renderer)) {
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
        return false;
    }

    char *configured_hdd = y2kbox_preferences_get_hdd_image();
    y2kbox_ui_hdd_image = configured_hdd ? configured_hdd : "";
    g_free(configured_hdd);
    y2kbox_ui_hdd_image_missing = !y2kbox_ui_hdd_image.empty() &&
        !g_file_test(y2kbox_ui_hdd_image.c_str(), G_FILE_TEST_IS_REGULAR);
    y2kbox_ui_show_missing_hdd_dialog = y2kbox_ui_hdd_image_missing;

    y2kbox_ui_hdd2_enabled = y2kbox_preferences_get_hdd2_enabled();
    char *configured_hdd2 = y2kbox_preferences_get_hdd2_image();
    y2kbox_ui_hdd2_image = configured_hdd2 ? configured_hdd2 : "";
    g_free(configured_hdd2);
    y2kbox_ui_hdd2_image_missing = false;
    y2kbox_ui_hdd_browser_for_second = false;
    y2kbox_ui_secondary_notice.clear();
    y2kbox_ui_secondary_notice_pending = false;
    if (y2kbox_ui_hdd2_enabled) {
        /* Mirrors the launcher: these are the cases where it skipped hdd2. */
        switch (y2kbox_preferences_check_secondary_image(
                    y2kbox_ui_hdd_image_missing ? nullptr :
                                                  y2kbox_ui_hdd_image.c_str(),
                    y2kbox_ui_hdd2_image.c_str())) {
        case Y2KBOX_SECONDARY_IMAGE_NO_PATH:
            y2kbox_ui_add_secondary_notice(
                "The second HDD is turned on, but no disk image is selected, so it was not attached.");
            break;
        case Y2KBOX_SECONDARY_IMAGE_MISSING:
            y2kbox_ui_hdd2_image_missing = true;
            y2kbox_ui_add_secondary_notice(
                "The second HDD image could not be found, so it was not attached:\n" +
                y2kbox_ui_hdd2_image);
            break;
        case Y2KBOX_SECONDARY_IMAGE_SAME_AS_PRIMARY:
            y2kbox_ui_add_secondary_notice(
                "The second HDD image is the same file as the primary HDD, so it was not attached:\n" +
                y2kbox_ui_hdd2_image);
            break;
        default:
            break;
        }
    }

    /*
     * A saved CD image can disappear when a removable drive is disconnected
     * or its files are moved. Warn once and clear the stale startup path so
     * subsequent launches do not keep referring to a missing image.
     */
    char *configured_cdrom = y2kbox_preferences_get_cdrom_image();
    if (configured_cdrom && configured_cdrom[0] &&
        !g_file_test(configured_cdrom, G_FILE_TEST_IS_REGULAR)) {
        y2kbox_ui_missing_cdrom_path = configured_cdrom;
        if (y2kbox_preferences_set_cdrom_image("")) {
            y2kbox_ui_show_missing_cdrom_dialog = true;
        } else {
            y2kbox_ui_missing_cdrom_error =
                "Y2KBox could not clear the missing image path from preferences.ini.";
            y2kbox_ui_show_missing_cdrom_dialog = true;
        }
    }
    g_free(configured_cdrom);

    char *configured_floppy = y2kbox_preferences_get_floppy_image();
    y2kbox_ui_floppy_image = configured_floppy ? configured_floppy : "";
    if (!y2kbox_ui_floppy_image.empty() &&
        !g_file_test(y2kbox_ui_floppy_image.c_str(), G_FILE_TEST_IS_REGULAR)) {
        /* Match saved CD-ROM recovery: warn once and clear the stale path. */
        y2kbox_ui_missing_floppy_path = y2kbox_ui_floppy_image;
        if (y2kbox_preferences_set_floppy_image("")) {
            y2kbox_ui_floppy_image.clear();
            y2kbox_ui_floppy_image_missing = false;
        } else {
            y2kbox_ui_floppy_image_missing = true;
            y2kbox_ui_missing_floppy_error =
                "Y2KBox could not clear the missing image path from preferences.ini.";
        }
        y2kbox_ui_show_missing_floppy_dialog = true;
    }
    g_free(configured_floppy);

    y2kbox_ui_floppy2.enabled = y2kbox_preferences_get_floppy2_enabled();
    char *configured_floppy2 = y2kbox_preferences_get_floppy2_image();
    y2kbox_ui_floppy2.image = configured_floppy2 ? configured_floppy2 : "";
    g_free(configured_floppy2);
    if (y2kbox_ui_floppy2.enabled && !y2kbox_ui_floppy2.image.empty()) {
        /* Mirrors the launcher: drive B: still exists, but starts empty. */
        switch (y2kbox_preferences_check_secondary_image(
                    y2kbox_ui_floppy_image.c_str(),
                    y2kbox_ui_floppy2.image.c_str())) {
        case Y2KBOX_SECONDARY_IMAGE_MISSING: {
            /* Like the first floppy: warn once and clear the stale path. */
            std::string stale = y2kbox_ui_floppy2.image;
            std::string message =
                "The second floppy image could not be found, so drive B starts empty:\n" +
                stale;
            if (y2kbox_preferences_set_floppy2_image("")) {
                y2kbox_ui_floppy2.image.clear();
                message += "\nThe saved path has been reset. Select the image again from Machine > Mount/Eject Floppy Image if you still want to use it.";
            }
            y2kbox_ui_add_secondary_notice(message);
            break;
        }
        case Y2KBOX_SECONDARY_IMAGE_SAME_AS_PRIMARY:
            y2kbox_ui_add_secondary_notice(
                "The second floppy image is the same file as the one in drive A, so drive B starts empty:\n" +
                y2kbox_ui_floppy2.image);
            break;
        default:
            break;
        }
    }
    char *configured_host_transfer = y2kbox_preferences_get_host_transfer_directory();
    y2kbox_ui_host_transfer_directory = configured_host_transfer ? configured_host_transfer : "";
    g_free(configured_host_transfer);
    y2kbox_ui_host_transfer_mode = y2kbox_preferences_get_host_transfer_mode();
    y2kbox_ui_diagnostic_mode = y2kbox_preferences_get_diagnostic_mode();
    y2kbox_ui_boot_priority = y2kbox_preferences_get_boot_priority();
    y2kbox_ui_start_fullscreen = y2kbox_preferences_get_start_fullscreen();
    y2kbox_ui_gpu_identity = y2kbox_preferences_get_gpu_identity();
    vmport_set_gpu_identity_profile(
        y2kbox_preferences_gpu_identity_key(y2kbox_ui_gpu_identity));
    y2kbox_ui_hide_usage_guide = y2kbox_preferences_get_hide_usage_guide();
    y2kbox_ui_show_usage_guide = !y2kbox_ui_hide_usage_guide;

    y2kbox_ui_show_about = false;
    y2kbox_ui_show_system_settings = false;
    y2kbox_ui_show_display_settings = false;
    y2kbox_ui_show_guest_tools_notice = false;
    y2kbox_ui_guest_tools_notice.clear();
    y2kbox_ui_show_hdd_browser = false;
    y2kbox_ui_show_cd_browser = false;
    y2kbox_ui_show_floppy_browser = false;
    y2kbox_ui_show_host_transfer_browser = false;
    y2kbox_ui_show_restart_warning = false;
    y2kbox_ui_show_diagnostic_restart_warning = false;
    y2kbox_ui_grabbed = false;
    y2kbox_ui_mouse_in_menu_bar = false;
    y2kbox_ui_pending_keyboard_capture = false;
    y2kbox_ui_pending_mouse_capture = false;
    y2kbox_ui_active_overlay = false;
    y2kbox_ui_renderer = renderer;
    y2kbox_ui_window_width = 0;
    y2kbox_ui_window_height = 0;
    /*
     * Before the first ImGui::NewFrame(), ImGui::GetFrameHeight() does not yet
     * include the default font size (returns 2*FramePadding.y instead of
     * FontSize + 2*FramePadding.y). Compute the exact initial bar height from
     * the default font so sdl2_window_create() reserves the right vertical
     * space on frame 0 without a first-frame resize jump.
     */
    {
        ImFont *default_font = io.Fonts->Fonts.empty() ?
            io.Fonts->AddFontDefault() : io.Fonts->Fonts[0];
        float font_size = (default_font && default_font->FontSize > 0.0f) ?
            default_font->FontSize : 13.0f;
        y2kbox_ui_frame_height = font_size + ImGui::GetStyle().FramePadding.y * 2.0f;
    }
    y2kbox_ui_menu_bar_height = y2kbox_ui_frame_height;
    y2kbox_ui_initialized = true;
    return true;
}

extern "C" void y2kbox_ui_shutdown(void)
{
    if (!y2kbox_ui_initialized) {
        return;
    }

    ImGui_ImplSDLRenderer2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();

    y2kbox_ui_initialized = false;
    y2kbox_ui_grabbed = false;
    y2kbox_ui_show_about = false;
    y2kbox_ui_show_system_settings = false;
    y2kbox_ui_show_hdd_browser = false;
    y2kbox_ui_show_restart_warning = false;
    y2kbox_ui_mouse_in_menu_bar = false;
    y2kbox_ui_pending_keyboard_capture = false;
    y2kbox_ui_pending_mouse_capture = false;
    y2kbox_ui_active_overlay = false;
    y2kbox_ui_renderer = nullptr;
    y2kbox_ui_window_width = 0;
    y2kbox_ui_window_height = 0;
    y2kbox_ui_frame_height = 0.0f;
    y2kbox_ui_menu_bar_height = 0.0f;
}

extern "C" void y2kbox_ui_set_grabbed(bool grabbed)
{
    y2kbox_ui_grabbed = grabbed;
    if (!y2kbox_ui_initialized) {
        return;
    }

    if (grabbed) {
        ImGuiIO &io = ImGui::GetIO();
        y2kbox_ui_mouse_in_menu_bar = false;
        y2kbox_ui_pending_keyboard_capture = false;
        y2kbox_ui_pending_mouse_capture = false;
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        for (int button = 0; button < 5; button++) {
            io.AddMouseButtonEvent(button, false);
        }
    }
}

extern "C" int y2kbox_ui_get_menu_bar_height(void)
{
    float height;

    if (!y2kbox_ui_initialized) {
        return 0;
    }
    height = y2kbox_ui_frame_height > 0.0f ?
        y2kbox_ui_frame_height : y2kbox_ui_menu_bar_height;
    return height > 0.0f ? (int)(height + 0.5f) : 0;
}

extern "C" bool y2kbox_ui_has_active_overlay(void)
{
    return y2kbox_ui_initialized &&
        (y2kbox_ui_active_overlay || y2kbox_ui_any_dialog_open() ||
         y2kbox_ui_pending_mouse_capture || y2kbox_ui_pending_keyboard_capture);
}

extern "C" bool y2kbox_ui_needs_render(SDL_Renderer *renderer)
{
    if (!y2kbox_ui_initialized || renderer == nullptr) {
        return false;
    }

    SDL_Window *window = SDL_RenderGetWindow(renderer);
    bool fullscreen = window &&
        (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN);

    if (fullscreen && !y2kbox_ui_has_active_overlay()) {
        y2kbox_ui_menu_bar_height = 0.0f;
        y2kbox_ui_mouse_in_menu_bar = false;
        y2kbox_ui_pending_keyboard_capture = false;
        y2kbox_ui_pending_mouse_capture = false;
        return false;
    }

    return true;
}

extern "C" void y2kbox_ui_process_event(const SDL_Event *event)
{
    if (!y2kbox_ui_initialized || event == nullptr || y2kbox_ui_grabbed) {
        return;
    }

    if (!y2kbox_ui_needs_render(y2kbox_ui_renderer)) {
        return;
    }

    bool was_in_menu_bar = y2kbox_ui_mouse_in_menu_bar;
    bool was_capturing = y2kbox_ui_has_active_overlay() ||
        y2kbox_ui_wants_capture_mouse() ||
        y2kbox_ui_wants_capture_keyboard();

    if (event->type == SDL_WINDOWEVENT &&
        (event->window.event == SDL_WINDOWEVENT_LEAVE ||
         event->window.event == SDL_WINDOWEVENT_FOCUS_LOST)) {
        y2kbox_ui_mouse_in_menu_bar = false;
    } else if (y2kbox_ui_window_width > 0 && y2kbox_ui_window_height > 0) {
        int window_x = 0;
        int window_y = 0;
        bool is_mouse_pos_event = false;

        switch (event->type) {
        case SDL_MOUSEMOTION:
            window_x = event->motion.x;
            window_y = event->motion.y;
            is_mouse_pos_event = true;
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            window_x = event->button.x;
            window_y = event->button.y;
            is_mouse_pos_event = true;
            break;
        default:
            break;
        }

        if (is_mouse_pos_event) {
            y2kbox_ui_mouse_in_menu_bar = window_x >= 0 &&
                window_x < y2kbox_ui_window_width && window_y >= 0 &&
                (float)window_y < y2kbox_ui_menu_bar_height;

            if (event->type == SDL_MOUSEBUTTONDOWN &&
                y2kbox_ui_mouse_in_menu_bar) {
                y2kbox_ui_pending_keyboard_capture = true;
                y2kbox_ui_pending_mouse_capture = true;
            }
        }
    }

    /*
     * Only feed SDL input events into Dear ImGui when an overlay/dialog is
     * active or the pointer interacts with the menu bar. Skipping idle
     * events prevents Dear ImGui's internal InputEventsQueue from growing
     * while sdl2_2d_present() is idle or bypassed in fullscreen.
     */
    if (was_capturing || was_in_menu_bar || y2kbox_ui_mouse_in_menu_bar ||
        y2kbox_ui_has_active_overlay()) {
        ImGui_ImplSDL2_ProcessEvent(event);
    }
}

extern "C" bool y2kbox_ui_wants_capture_keyboard(void)
{
    if (!y2kbox_ui_initialized || y2kbox_ui_grabbed) {
        return false;
    }
    return ImGui::GetIO().WantCaptureKeyboard ||
        y2kbox_ui_pending_keyboard_capture;
}

extern "C" bool y2kbox_ui_wants_capture_mouse(void)
{
    if (!y2kbox_ui_initialized || y2kbox_ui_grabbed) {
        return false;
    }
    return ImGui::GetIO().WantCaptureMouse || y2kbox_ui_mouse_in_menu_bar ||
        y2kbox_ui_pending_mouse_capture;
}

extern "C" void y2kbox_ui_render(SDL_Renderer *renderer, int window_width,
                                int window_height)
{
    int out_w = window_width;
    int out_h = window_height;

    if (!y2kbox_ui_initialized || renderer == nullptr ||
        window_width <= 0 || window_height <= 0) {
        return;
    }

    ImGui_ImplSDLRenderer2_NewFrame();
    ImGui_ImplSDL2_NewFrame();

    ImGuiIO &io = ImGui::GetIO();
    if (SDL_GetRendererOutputSize(renderer, &out_w, &out_h) != 0 ||
        out_w <= 0 || out_h <= 0) {
        out_w = window_width;
        out_h = window_height;
    }
    io.DisplaySize = ImVec2((float)window_width, (float)window_height);
    io.DisplayFramebufferScale = ImVec2(
        (float)out_w / (float)window_width,
        (float)out_h / (float)window_height);

    if (y2kbox_ui_grabbed) {
        /*
         * Never feed live host pointer coordinates into Dear ImGui while input
         * is grabbed for the guest; clear mouse position and button state after
         * ImGui_ImplSDL2_NewFrame() so the menu bar cannot hover or steal input.
         */
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        for (int button = 0; button < 5; button++) {
            io.AddMouseButtonEvent(button, false);
        }
    } else {
        int mouse_x = 0;
        int mouse_y = 0;
        SDL_GetMouseState(&mouse_x, &mouse_y);
        io.AddMousePosEvent((float)mouse_x, (float)mouse_y);
    }

    y2kbox_ui_window_width = window_width;
    y2kbox_ui_window_height = window_height;

    ImGui::NewFrame();

    /*
     * The SDL window is the source of truth for fullscreen state. Keep the
     * frontend menu bar stacked above the guest display in windowed mode only;
     * fullscreen should show the guest display without an overlay toolbar.
     */
    SDL_Window *window = SDL_RenderGetWindow(renderer);
    bool show_menu_bar = !window ||
        !(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN);
    if (show_menu_bar) {
        y2kbox_ui_frame_height = ImGui::GetFrameHeight();
        y2kbox_ui_menu_bar_height = y2kbox_ui_frame_height;
    } else {
        y2kbox_ui_menu_bar_height = 0.0f;
        y2kbox_ui_mouse_in_menu_bar = false;
    }

    if (show_menu_bar && ImGui::BeginMainMenuBar()) {
        ImGui::BeginDisabled(y2kbox_ui_grabbed);
        if (ImGui::BeginMenu("Machine")) {
            if (y2kbox_ui_grabbed) {
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::MenuItem("Mount/Eject Disc Image")) {
                char *favorite =
                    y2kbox_preferences_get_cdrom_favorite_directory();
                y2kbox_ui_cd_directory =
                    y2kbox_ui_initial_browser_directory(favorite);
                g_free(favorite);
                y2kbox_ui_cd_error.clear();
                y2kbox_ui_show_cd_browser = true;
            }
            if (ImGui::MenuItem("Mount/Eject Floppy Image")) {
                char *favorite =
                    y2kbox_preferences_get_floppy_favorite_directory();
                y2kbox_ui_floppy_directory =
                    y2kbox_ui_initial_browser_directory(favorite);
                g_free(favorite);
                y2kbox_ui_floppy_error.clear();
                y2kbox_ui_show_floppy_browser = true;
            }
            bool machine_running = runstate_is_running();
            bool has_hdd_image = !y2kbox_ui_hdd_image.empty() &&
                !y2kbox_ui_hdd_image_missing &&
                !y2kbox_ui_hdd_restart_required;
            if (ImGui::MenuItem("Start Machine", nullptr, false,
                                !machine_running && has_hdd_image)) {
                vm_start();
            }
            if (ImGui::MenuItem("Pause Machine", nullptr, false,
                                machine_running)) {
                vm_stop(RUN_STATE_PAUSED);
            }
            if (ImGui::MenuItem("Stop and quit")) {
                qemu_system_shutdown_request(SHUTDOWN_CAUSE_HOST_QMP_QUIT);
            }
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Settings")) {
            if (y2kbox_ui_grabbed) {
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::MenuItem("System")) {
                y2kbox_ui_show_system_settings = true;
            }
            if (ImGui::MenuItem("Display")) {
                y2kbox_ui_show_display_settings = true;
            }
            ImGui::MenuItem("Diagnostics", nullptr, false, false);
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Help")) {
            if (y2kbox_ui_grabbed) {
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::MenuItem("Usage Guide")) {
                y2kbox_ui_show_usage_guide = true;
            }
            if (ImGui::MenuItem("Compatibility List")) {
                SDL_OpenURL("https://github.com/AhayriSG/Y2KBox-Compatibility");
            }
            if (ImGui::MenuItem("FAQ")) {
                SDL_OpenURL("https://github.com/AhayriSG/Y2KBox#faq");
            }
            if (ImGui::MenuItem("Contribute")) {
                SDL_OpenURL("https://github.com/AhayriSG/Y2KBox#contribution");
            }
            if (ImGui::MenuItem("About Y2KBox")) {
                y2kbox_ui_show_about = true;
            }
            ImGui::EndMenu();
        }

        ImGui::SameLine(std::max((float)window_width - 96.0f,
                                 ImGui::GetCursorPosX() + 16.0f));
        ImGui::TextUnformatted("Alpha");
        ImGui::EndDisabled();
        ImGui::EndMainMenuBar();
    }

    if (y2kbox_ui_show_system_settings) {
        ImGui::SetNextWindowSize(ImVec2(560.0f, 440.0f), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("System Settings", &y2kbox_ui_show_system_settings)) {
            ImGui::TextUnformatted("Hard Disk Drive");
            ImGui::Separator();
            ImGui::TextUnformatted("HDD Image");
            ImGui::SameLine(120.0f);
            ImGui::BeginGroup();
            if (y2kbox_ui_hdd_image.empty()) {
                ImGui::TextDisabled("No disk image selected");
            } else {
                ImGui::TextWrapped("%s", y2kbox_ui_hdd_image.c_str());
            }
            if (ImGui::Button("Browse...")) {
                std::string preferred =
                    y2kbox_ui_parent_directory_if_exists(y2kbox_ui_hdd_image);
                y2kbox_ui_browser_directory =
                    y2kbox_ui_initial_browser_directory(preferred.c_str());
                y2kbox_ui_browser_error.clear();
                y2kbox_ui_hdd_browser_for_second = false;
                y2kbox_ui_show_hdd_browser = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Clear") && !y2kbox_ui_hdd_image.empty()) {
                if (y2kbox_preferences_set_hdd_image("")) {
                    y2kbox_ui_hdd_image.clear();
                    y2kbox_ui_hdd_image_missing = false;
                    y2kbox_ui_hdd_restart_required = true;
                    y2kbox_ui_show_restart_warning = true;
                }
            }
            ImGui::EndGroup();
            ImGui::Spacing();
            ImGui::TextDisabled("The selected .qcow2 image is used as the boot disk.");
            if (y2kbox_ui_hdd_image.empty()) {
                ImGui::TextWrapped("Select a disk image before starting the machine.");
            }

            ImGui::Spacing();
            bool hdd2_enabled = y2kbox_ui_hdd2_enabled;
            if (ImGui::Checkbox("Turn on second HDD", &hdd2_enabled)) {
                if (y2kbox_preferences_set_hdd2_enabled(hdd2_enabled)) {
                    y2kbox_ui_hdd2_enabled = hdd2_enabled;
                    y2kbox_ui_hdd2_error.clear();
                    y2kbox_ui_show_restart_warning = true;
                } else {
                    y2kbox_ui_hdd2_error = "Could not save preferences.ini.";
                }
            }
            ImGui::BeginDisabled(!y2kbox_ui_hdd2_enabled);
            ImGui::TextUnformatted("HDD 2 Image");
            ImGui::SameLine(120.0f);
            ImGui::BeginGroup();
            if (y2kbox_ui_hdd2_image.empty()) {
                ImGui::TextDisabled("No disk image selected");
            } else {
                ImGui::TextWrapped("%s", y2kbox_ui_hdd2_image.c_str());
                if (y2kbox_ui_hdd2_image_missing) {
                    ImGui::TextWrapped("This image was not found and is not attached.");
                }
            }
            if (ImGui::Button("Browse...##HDD2")) {
                std::string preferred =
                    y2kbox_ui_parent_directory_if_exists(y2kbox_ui_hdd2_image);
                y2kbox_ui_browser_directory =
                    y2kbox_ui_initial_browser_directory(preferred.c_str());
                y2kbox_ui_browser_error.clear();
                y2kbox_ui_hdd_browser_for_second = true;
                y2kbox_ui_show_hdd_browser = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Clear##HDD2") && !y2kbox_ui_hdd2_image.empty()) {
                if (y2kbox_preferences_set_hdd2_image("")) {
                    y2kbox_ui_hdd2_image.clear();
                    y2kbox_ui_hdd2_image_missing = false;
                    y2kbox_ui_hdd2_error.clear();
                    y2kbox_ui_show_restart_warning = true;
                } else {
                    y2kbox_ui_hdd2_error = "Could not save preferences.ini.";
                }
            }
            ImGui::EndGroup();
            ImGui::EndDisabled();
            ImGui::PushStyleColor(ImGuiCol_Text,
                                  ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("Attached as a second VirtIO disk (.qcow2). Changing it requires restarting Y2KBox.");
            ImGui::TextWrapped("If you attach the second HDD after Windows XP is already installed, open Disk Management in the guest (Start > Run > diskmgmt.msc) to initialize the disk if it is new, then format it or assign a drive letter. Until then it will not appear in My Computer.");
            ImGui::PopStyleColor();
            if (y2kbox_ui_hdd2_enabled && y2kbox_ui_hdd2_image.empty()) {
                ImGui::TextWrapped("Select a second disk image; without one the second HDD is not attached.");
            }
            if (!y2kbox_ui_hdd2_error.empty()) {
                ImGui::TextWrapped("%s", y2kbox_ui_hdd2_error.c_str());
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextUnformatted("Host-Guest Transfer");
            {
                bool is_off = (y2kbox_ui_host_transfer_mode == Y2KBOX_HOST_TRANSFER_OFF);
                bool is_ro = (y2kbox_ui_host_transfer_mode == Y2KBOX_HOST_TRANSFER_READ_ONLY);
                bool is_rw = (y2kbox_ui_host_transfer_mode == Y2KBOX_HOST_TRANSFER_READ_WRITE);
                int requested_mode = y2kbox_ui_host_transfer_mode;

                if (ImGui::Checkbox("OFF##HostTransfer", &is_off) && is_off) {
                    requested_mode = Y2KBOX_HOST_TRANSFER_OFF;
                }
                ImGui::SameLine();
                if (ImGui::Checkbox("Read-only##HostTransfer", &is_ro) && is_ro) {
                    requested_mode = Y2KBOX_HOST_TRANSFER_READ_ONLY;
                }
                ImGui::SameLine();
                if (ImGui::Checkbox("Read-write##HostTransfer", &is_rw) && is_rw) {
                    requested_mode = Y2KBOX_HOST_TRANSFER_READ_WRITE;
                }

                if (requested_mode != y2kbox_ui_host_transfer_mode) {
                    if (y2kbox_preferences_set_host_transfer_mode(requested_mode)) {
                        y2kbox_ui_host_transfer_mode = requested_mode;
                        y2kbox_ui_host_transfer_error.clear();
                        y2kbox_ui_show_restart_warning = true;
                    } else {
                        y2kbox_ui_host_transfer_error = "Could not save preferences.ini.";
                    }
                }
            }
            {
                bool host_transfer_active =
                    (y2kbox_ui_host_transfer_mode != Y2KBOX_HOST_TRANSFER_OFF);
                ImGui::BeginDisabled(!host_transfer_active);
                ImGui::TextWrapped("Directory: %s",
                                   y2kbox_ui_host_transfer_directory.empty()
                                       ? "(not selected)"
                                       : y2kbox_ui_host_transfer_directory.c_str());
                if (ImGui::Button("Select Directory...")) {
                    y2kbox_ui_host_transfer_browser_directory =
                        y2kbox_ui_initial_browser_directory(
                            y2kbox_ui_host_transfer_directory.c_str());
                    y2kbox_ui_host_transfer_error.clear();
                    y2kbox_ui_show_host_transfer_browser = true;
                }
                ImGui::EndDisabled();
                if (host_transfer_active && y2kbox_ui_host_transfer_directory.empty()) {
                    ImGui::TextWrapped("Select a host directory; without one the shared drive is not attached.");
                }
            }
            ImGui::TextDisabled("Select Read-only or Read-write to unlock the directory picker. Changing the mode requires restarting Y2KBox.");
            ImGui::TextDisabled("QEMU's VVFAT backend provides an approximately 504 MiB virtual disk; larger shared folders may not fit.");
            if (y2kbox_ui_host_transfer_mode == Y2KBOX_HOST_TRANSFER_READ_ONLY) {
                ImGui::TextWrapped("Read-only mode exposes the selected host folder to XP as a read-only virtual FAT disk (host -> guest copying). Files added or changed on the host appear in XP the next time Y2KBox launches. While Y2KBox is running, do not modify files in the shared directory from the host. Use ASCII filenames only.");
            } else if (y2kbox_ui_host_transfer_mode == Y2KBOX_HOST_TRANSFER_READ_WRITE) {
                ImGui::TextWrapped("Transfer timing: Files copied or changed in XP are written back to the host folder by QEMU's virtual FAT disk. Some changes may appear immediately; others may not appear until Y2KBox closes. Files added or changed on the host appear in XP the next time Y2KBox launches. File changes are not synchronized live.");
                ImGui::TextWrapped("Important: writable VVFAT is a beta/testing feature. While Y2KBox is running with this feature enabled, do not create, modify, rename, move, or delete files in the shared directory from the host. Use ASCII filenames only and do not use VM snapshots with this feature enabled.");
            }
            if (!y2kbox_ui_host_transfer_error.empty()) ImGui::TextWrapped("%s", y2kbox_ui_host_transfer_error.c_str());
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextUnformatted("Boot Priority");
            ImGui::SameLine(160.0f);
            {
                static const char *priorities[] = {
                    "Hard Disk > CD-ROM > Floppy",
                    "CD-ROM > Hard Disk > Floppy",
                    "Floppy > CD-ROM > Hard Disk"
                };
                int selected_priority = y2kbox_ui_boot_priority;
                if (ImGui::Combo("##BootPriority", &selected_priority,
                                 priorities, IM_ARRAYSIZE(priorities))) {
                    if (y2kbox_preferences_set_boot_priority(selected_priority)) {
                        y2kbox_ui_boot_priority = selected_priority;
                        y2kbox_ui_boot_priority_error.clear();
                        y2kbox_ui_show_boot_priority_restart_warning = true;
                    } else {
                        y2kbox_ui_boot_priority_error =
                            "Could not save boot priority preference.";
                    }
                }
                ImGui::TextDisabled(
                    "Controls BIOS startup order; changing it applies on the next launch.");
                if (!y2kbox_ui_boot_priority_error.empty()) {
                    ImGui::TextWrapped("%s",
                                       y2kbox_ui_boot_priority_error.c_str());
                }
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextUnformatted("Diagnostic Logging");
            ImGui::SameLine(160.0f);
            {
                static const char *modes[] = {
                    "Detailed", "CDVD-ATAPI"
                };
                int selected_mode =
                    (y2kbox_ui_diagnostic_mode == Y2KBOX_DIAGNOSTIC_CDVD_ATAPI) ? 1 : 0;
                bool capture_active = y2kbox_sdl_diagnostic_capture_active();

                ImGui::BeginDisabled(capture_active);
                if (ImGui::Combo("##DiagnosticLogging", &selected_mode,
                                 modes, IM_ARRAYSIZE(modes))) {
                    int previous_mode = y2kbox_ui_diagnostic_mode;
                    int diagnostic_mode =
                        (selected_mode == 1) ? Y2KBOX_DIAGNOSTIC_CDVD_ATAPI :
                                               Y2KBOX_DIAGNOSTIC_DETAILED;
                    bool runtime_mode_applied =
                        diagnostic_mode == Y2KBOX_DIAGNOSTIC_CDVD_ATAPI ||
                        y2kbox_sdl_set_diagnostic_mode(diagnostic_mode);

                    if (runtime_mode_applied) {
                        if (y2kbox_preferences_set_diagnostic_mode(diagnostic_mode)) {
                            y2kbox_ui_diagnostic_mode = diagnostic_mode;
                            y2kbox_ui_settings_error.clear();
                            y2kbox_ui_show_diagnostic_restart_warning = true;
                        } else {
                            if (diagnostic_mode != Y2KBOX_DIAGNOSTIC_CDVD_ATAPI) {
                                y2kbox_sdl_set_diagnostic_mode(previous_mode);
                            }
                            y2kbox_ui_settings_error =
                                "Could not save diagnostic logging preference.";
                        }
                    }
                }
                ImGui::EndDisabled();
                if (!y2kbox_ui_settings_error.empty()) {
                    ImGui::TextWrapped("%s", y2kbox_ui_settings_error.c_str());
                }
                if (capture_active) {
                    ImGui::TextDisabled("Stop the active capture before changing this setting.");
                } else if (y2kbox_ui_diagnostic_mode == Y2KBOX_DIAGNOSTIC_DETAILED) {
                    ImGui::TextDisabled(
                        "Ctrl+Alt+L starts a 5-second detailed capture (.log.gz + PNG) with overhead report.");
                } else {
                    ImGui::TextDisabled(
                        "Starts ATAPI tracing on next launch; saves atapi.log beside Y2KBox.exe.");
                }
            }
        }
        ImGui::End();
    }


    if (y2kbox_ui_show_display_settings) {
        ImGui::SetNextWindowSize(ImVec2(520.0f, 500.0f), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Display Settings", &y2kbox_ui_show_display_settings)) {
            bool start_fullscreen = y2kbox_ui_start_fullscreen;
            if (ImGui::Checkbox("Start in Fullscreen mode", &start_fullscreen)) {
                if (y2kbox_preferences_set_start_fullscreen(start_fullscreen)) {
                    y2kbox_ui_start_fullscreen = start_fullscreen;
                    y2kbox_ui_display_error.clear();
                } else {
                    y2kbox_ui_display_error = "Could not save display preference.";
                }
            }
            ImGui::TextDisabled("Applies the next time Y2KBox is launched.");

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            ImGui::TextUnformatted("GPU Compatibility Identity");
            static const char *const gpu_identity_labels[] = {
                "NVIDIA GeForce 6800 GT (10DE:0045) - Recommended",
                "Native VMware SVGA II (15AD:0405)"
            };
            int selected_gpu_identity =
                (y2kbox_ui_gpu_identity == Y2KBOX_GPU_IDENTITY_NATIVE) ? 1 : 0;
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::Combo("##GPUIdentity", &selected_gpu_identity,
                             gpu_identity_labels,
                             IM_ARRAYSIZE(gpu_identity_labels))) {
                int gpu_identity = (selected_gpu_identity == 1) ?
                                   Y2KBOX_GPU_IDENTITY_NATIVE :
                                   Y2KBOX_GPU_IDENTITY_NVIDIA_6800GT;
                if (y2kbox_preferences_set_gpu_identity(gpu_identity)) {
                    y2kbox_ui_gpu_identity = gpu_identity;
                    vmport_set_gpu_identity_profile(
                        y2kbox_preferences_gpu_identity_key(gpu_identity));
                    y2kbox_ui_display_error.clear();
                } else {
                    y2kbox_ui_display_error =
                        "Could not save GPU compatibility identity preference.";
                }
            }
            ImGui::TextWrapped(
                "Reports a period-accurate D3D8/D3D9 GPU identity to Windows XP "
                "games that reject VMware SVGA II (15AD:0405) in their "
                "video-card databases.");

            ImGui::Spacing();
            ImGui::TextWrapped(
                "This changes only the guest-visible compatibility identity. "
                "It does not emulate a physical NVIDIA GeForce card. This "
                "identity may improve compatibility with games such as "
                "The Sims 2. Do not install NVIDIA GPU drivers for this option.");

            ImGui::Spacing();
            ImGui::TextWrapped(
                "The actual virtual GPU and driver stack remain VMware SVGA II. "
                "Install and configure its guest driver by following the "
                "Usage Guide in Y2KBox > Help. The selected compatibility "
                "identity requires a one-time install of Y2KBox Guest Tools "
                "inside Windows XP and applies to games launched afterward.");

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextUnformatted("Guest Tools Compatibility");
            ImGui::TextWrapped(
                "Guest Tools add targeted compatibility improvements to the "
                "VMware SVGA II driver:");
            ImGui::BulletText(
                "Direct3D 9: fixes a texture-stage validation problem.");
            ImGui::BulletText(
                "Direct3D 8: improves hardware vertex-shader constant "
                "synchronization. This has helped resolve graphical issues "
                "in Pro Evolution Soccer 3.");
            ImGui::BulletText(
                "Direct3D 6: adds compatibility for color-keyed managed "
                "textures used by eligible VMware SVGA DirectDraw HAL devices.");
            ImGui::BulletText(
                "DirectDraw: fixes specific 8-bpp rendering problems. "
                "Army Men: Toys in Space now works with full hardware "
                "acceleration.");
            ImGui::TextWrapped(
                "Optional graphics diagnostics are also included. Install "
                "Guest Tools once inside Windows XP and update them whenever "
                "Y2KBox is updated. They work alongside the VMware SVGA II "
                "driver and do not replace it.");

            ImGui::Spacing();
            if (ImGui::Button("Insert Y2KBox Guest Tools Disc")) {
                y2kbox_ui_insert_guest_tools_disc();
            }

            if (!y2kbox_ui_display_error.empty()) {
                ImGui::Spacing();
                ImGui::TextWrapped("%s", y2kbox_ui_display_error.c_str());
            }
        }
        ImGui::End();
    }

    if (y2kbox_ui_show_host_transfer_browser) {
        ImGui::OpenPopup("Select Host-Guest Transfer Directory");
        y2kbox_ui_show_host_transfer_browser = false;
        y2kbox_ui_host_transfer_nav.initialized = false;
    }
    if (ImGui::BeginPopupModal("Select Host-Guest Transfer Directory", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("Choose the host folder to expose to Windows XP as a virtual FAT hard disk.");
        ImGui::Separator();
        y2kbox_ui_render_browser_nav("HostTransfer",
                                     y2kbox_ui_host_transfer_browser_directory,
                                     y2kbox_ui_host_transfer_error,
                                     y2kbox_ui_host_transfer_nav);
        ImGui::SameLine();
        ImGui::BeginDisabled(y2kbox_ui_host_transfer_browser_directory.empty());
        if (ImGui::Button("Use This Folder##HostTransfer")) {
            std::string normalized = y2kbox_ui_normalize_directory_path(
                y2kbox_ui_host_transfer_browser_directory);
            std::error_code ec;
            std::filesystem::path selected = y2kbox_ui_path_from_utf8(normalized);
            if (normalized.empty() ||
                !std::filesystem::is_directory(selected, ec) || ec) {
                y2kbox_ui_host_transfer_error = "Select an existing accessible directory.";
            } else if (!y2kbox_preferences_set_host_transfer_directory(normalized.c_str())) {
                y2kbox_ui_host_transfer_error = "Could not save preferences.ini.";
            } else {
                y2kbox_ui_host_transfer_directory = normalized;
                y2kbox_ui_host_transfer_error.clear();
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndDisabled();
        ImGui::BeginChild("Host transfer directory list", ImVec2(560.0f, 260.0f), true);
        if (!y2kbox_ui_render_host_drives_list(
                y2kbox_ui_host_transfer_browser_directory,
                y2kbox_ui_host_transfer_error)) {
            bool unreadable = false;
            std::vector<Y2KBoxBrowserEntry> entries =
                y2kbox_ui_list_directory_entries(
                    y2kbox_ui_host_transfer_browser_directory, unreadable);
            for (const auto &entry : entries) {
                if (entry.is_directory) {
                    std::string label = "[DIR] " + entry.name_utf8;
                    if (ImGui::Selectable(label.c_str())) {
                        y2kbox_ui_host_transfer_browser_directory =
                            y2kbox_ui_normalize_directory_path(
                                y2kbox_ui_path_to_utf8(entry.path));
                        y2kbox_ui_host_transfer_error.clear();
                    }
                }
            }
            if (unreadable) {
                ImGui::TextDisabled("Unable to read this directory.");
            }
        }
        ImGui::EndChild();
        if (!y2kbox_ui_host_transfer_error.empty()) ImGui::TextWrapped("%s", y2kbox_ui_host_transfer_error.c_str());
        if (ImGui::Button("Cancel##HostTransfer")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    y2kbox_ui_render_cdrom_dialog(y2kbox_ui_show_cd_browser,
                                  y2kbox_ui_cd_directory,
                                  y2kbox_ui_cd_error);
    y2kbox_ui_render_floppy_dialog(y2kbox_ui_show_floppy_browser,
                                   y2kbox_ui_floppy_directory,
                                   y2kbox_ui_floppy_image,
                                   y2kbox_ui_floppy_image_missing,
                                   y2kbox_ui_floppy2,
                                   y2kbox_ui_floppy_error);

    if (y2kbox_ui_show_missing_cdrom_dialog) {
        ImGui::OpenPopup("CD-ROM Image Not Found");
        y2kbox_ui_show_missing_cdrom_dialog = false;
    }
    ImGui::SetNextWindowSize(ImVec2(480.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("CD-ROM Image Not Found", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("The previously configured CD-ROM image could not be found:");
        ImGui::TextWrapped("%s", y2kbox_ui_missing_cdrom_path.c_str());
        if (y2kbox_ui_missing_cdrom_error.empty()) {
            ImGui::TextWrapped("The saved CD-ROM image path has been reset. Select the image again from Machine > Mount/Eject Disc Image if you still want to use it.");
        } else {
            ImGui::TextWrapped("%s", y2kbox_ui_missing_cdrom_error.c_str());
        }
        if (ImGui::Button("OK")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (y2kbox_ui_show_missing_floppy_dialog) {
        ImGui::OpenPopup("Floppy Image Not Found");
        y2kbox_ui_show_missing_floppy_dialog = false;
    }
    ImGui::SetNextWindowSize(ImVec2(480.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Floppy Image Not Found", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("The previously configured floppy image could not be found:");
        ImGui::TextWrapped("%s", y2kbox_ui_missing_floppy_path.c_str());
        if (y2kbox_ui_missing_floppy_error.empty()) {
            ImGui::TextWrapped("The saved floppy image path has been reset. Select the image again from Machine > Mount/Eject Floppy Image if you still want to use it.");
        } else {
            ImGui::TextWrapped("%s", y2kbox_ui_missing_floppy_error.c_str());
        }
        if (ImGui::Button("OK")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (y2kbox_ui_show_missing_hdd_dialog) {
        ImGui::OpenPopup("HDD Image Not Found");
        y2kbox_ui_show_missing_hdd_dialog = false;
    }
    ImGui::SetNextWindowSize(ImVec2(480.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("HDD Image Not Found", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("The configured HDD image could not be found:");
        ImGui::TextWrapped("%s", y2kbox_ui_hdd_image.c_str());
        ImGui::Separator();
        if (ImGui::Button("Browse...")) {
            std::string preferred =
                y2kbox_ui_parent_directory_if_exists(y2kbox_ui_hdd_image);
            y2kbox_ui_browser_directory =
                y2kbox_ui_initial_browser_directory(preferred.c_str());
            y2kbox_ui_browser_error.clear();
            ImGui::CloseCurrentPopup();
            y2kbox_ui_hdd_browser_for_second = false;
            y2kbox_ui_show_hdd_browser = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Reset Path")) {
            if (y2kbox_preferences_set_hdd_image("")) {
                y2kbox_ui_hdd_image.clear();
                y2kbox_ui_hdd_image_missing = false;
                ImGui::CloseCurrentPopup();
            } else {
                y2kbox_ui_browser_error = "Could not update preferences.ini.";
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Exit")) {
            qemu_system_shutdown_request(SHUTDOWN_CAUSE_HOST_QMP_QUIT);
            ImGui::CloseCurrentPopup();
        }
        if (!y2kbox_ui_browser_error.empty()) {
            ImGui::TextWrapped("%s", y2kbox_ui_browser_error.c_str());
        }
        ImGui::EndPopup();
    }

    const char *hdd_browser_title = y2kbox_ui_hdd_browser_for_second ?
        "Select Second HDD Image" : "Select HDD Image";
    if (y2kbox_ui_show_hdd_browser) {
        ImGui::OpenPopup(hdd_browser_title);
        y2kbox_ui_show_hdd_browser = false;
        y2kbox_ui_hdd_nav.initialized = false;
    }
    if (ImGui::BeginPopupModal(hdd_browser_title, nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped(y2kbox_ui_hdd_browser_for_second ?
            "Choose an existing QCOW2 disk image for the second HDD." :
            "Choose an existing QCOW2 disk image.");
        ImGui::Separator();
        y2kbox_ui_render_browser_nav("HDD", y2kbox_ui_browser_directory,
                                     y2kbox_ui_browser_error,
                                     y2kbox_ui_hdd_nav);
        ImGui::BeginChild("HDD file list", ImVec2(560.0f, 260.0f), true);
        if (!y2kbox_ui_render_host_drives_list(y2kbox_ui_browser_directory,
                                               y2kbox_ui_browser_error)) {
            bool unreadable = false;
            std::vector<Y2KBoxBrowserEntry> entries =
                y2kbox_ui_list_directory_entries(y2kbox_ui_browser_directory,
                                                 unreadable);
            for (const auto &entry : entries) {
                if (entry.is_directory) {
                    std::string label = "[DIR] " + entry.name_utf8;
                    if (ImGui::Selectable(label.c_str())) {
                        y2kbox_ui_browser_directory =
                            y2kbox_ui_normalize_directory_path(
                                y2kbox_ui_path_to_utf8(entry.path));
                        y2kbox_ui_browser_error.clear();
                    }
                } else if (entry.is_regular_file &&
                           y2kbox_ui_is_qcow2(entry.path)) {
                    if (ImGui::Selectable(entry.name_utf8.c_str())) {
                        y2kbox_ui_select_hdd_image(entry.path);
                    }
                }
            }
            if (unreadable) {
                ImGui::TextDisabled("Unable to read this directory.");
            }
        }
        ImGui::EndChild();
        if (!y2kbox_ui_browser_error.empty()) {
            ImGui::TextWrapped("%s", y2kbox_ui_browser_error.c_str());
        }
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    /* Wait for any other popup (e.g. "HDD Image Not Found") so none is lost. */
    if (y2kbox_ui_secondary_notice_pending &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        ImGui::OpenPopup("Second Drive Not Attached");
        y2kbox_ui_secondary_notice_pending = false;
    }
    ImGui::SetNextWindowSize(ImVec2(480.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Second Drive Not Attached", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("%s", y2kbox_ui_secondary_notice.c_str());
        ImGui::Separator();
        ImGui::TextWrapped("Review the setting, then restart Y2KBox for the change to take effect.");
        if (ImGui::Button("OK##SecondaryNotice")) {
            y2kbox_ui_secondary_notice.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (y2kbox_ui_show_guest_tools_notice) {
        ImGui::OpenPopup("Y2KBox Guest Tools");
        y2kbox_ui_show_guest_tools_notice = false;
    }
    ImGui::SetNextWindowSize(ImVec2(480.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Y2KBox Guest Tools", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("%s", y2kbox_ui_guest_tools_notice.c_str());
        ImGui::Spacing();
        if (ImGui::Button("OK##GuestToolsNotice")) {
            y2kbox_ui_guest_tools_notice.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    y2kbox_ui_render_help_dialogs(y2kbox_ui_show_restart_warning,
                                   y2kbox_ui_show_diagnostic_restart_warning,
                                   y2kbox_ui_show_boot_priority_restart_warning,
                                   y2kbox_ui_show_usage_guide,
                                   y2kbox_ui_hide_usage_guide,
                                   y2kbox_ui_usage_guide_save_error,
                                   y2kbox_ui_show_about);

    bool active_overlay =
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) ||
        ImGui::IsAnyItemActive() ||
        ImGui::IsAnyItemHovered();

    ImGui::Render();
    if (y2kbox_ui_grabbed) {
        y2kbox_ui_active_overlay = y2kbox_ui_any_dialog_open();
    } else {
        y2kbox_ui_active_overlay = active_overlay ||
            io.WantCaptureMouse || io.WantCaptureKeyboard ||
            y2kbox_ui_any_dialog_open();
    }
    y2kbox_ui_pending_keyboard_capture = false;
    y2kbox_ui_pending_mouse_capture = false;
    ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), renderer);
}
