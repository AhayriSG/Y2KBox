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
#include "ui/y2kbox-ui-cdrom.h"
#include "ui/y2kbox-ui-floppy.h"
extern "C" {
#include "system/runstate.h"
}

#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"

#include <filesystem>
#include <string>
#include <vector>

static bool y2kbox_ui_initialized;
static bool y2kbox_ui_show_about, y2kbox_ui_show_system_settings;
static bool y2kbox_ui_show_usage_guide;
static bool y2kbox_ui_hide_usage_guide;
static bool y2kbox_ui_usage_guide_save_error;
static bool y2kbox_ui_show_hdd_browser;
static bool y2kbox_ui_show_cd_browser;
static bool y2kbox_ui_show_floppy_browser;
static bool y2kbox_ui_show_missing_hdd_dialog;
static bool y2kbox_ui_hdd_image_missing;
static bool y2kbox_ui_hdd_restart_required;
static bool y2kbox_ui_floppy_image_missing;
static bool y2kbox_ui_show_restart_warning;
static bool y2kbox_ui_show_diagnostic_restart_warning;
static bool y2kbox_ui_mouse_in_menu_bar;
static bool y2kbox_ui_pending_keyboard_capture;
static bool y2kbox_ui_pending_mouse_capture;
static SDL_Renderer *y2kbox_ui_renderer;
static int y2kbox_ui_logical_width;
static int y2kbox_ui_logical_height;
static float y2kbox_ui_menu_bar_height;
static std::string y2kbox_ui_hdd_image;
static std::string y2kbox_ui_browser_directory;
static std::string y2kbox_ui_browser_error;
static std::string y2kbox_ui_cd_directory;
static std::string y2kbox_ui_cd_error;
static std::string y2kbox_ui_floppy_directory;
static std::string y2kbox_ui_floppy_image;
static std::string y2kbox_ui_floppy_error;
static std::string y2kbox_ui_settings_error;
static int y2kbox_ui_diagnostic_mode;

static bool y2kbox_ui_is_qcow2(const std::filesystem::path &path)
{
    std::string extension = path.extension().string();
    return g_ascii_strcasecmp(extension.c_str(), ".qcow2") == 0;
}

static void y2kbox_ui_select_hdd_image(const std::filesystem::path &path)
{
    std::error_code error;
    std::filesystem::path absolute_path =
        std::filesystem::absolute(path, error);

    if (error || !std::filesystem::is_regular_file(absolute_path, error) ||
        error || !y2kbox_ui_is_qcow2(absolute_path)) {
        y2kbox_ui_browser_error = "Select an existing .qcow2 disk image.";
        return;
    }

    std::string selected_path = absolute_path.string();
    if (selected_path == y2kbox_ui_hdd_image) {
        if (y2kbox_ui_hdd_image_missing) {
            y2kbox_ui_hdd_image_missing = false;
            y2kbox_ui_hdd_restart_required = true;
            y2kbox_ui_show_restart_warning = true;
        }
        y2kbox_ui_show_hdd_browser = false;
        y2kbox_ui_show_cd_browser = false;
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
    char *configured_floppy = y2kbox_preferences_get_floppy_image();
    y2kbox_ui_floppy_image = configured_floppy ? configured_floppy : "";
    g_free(configured_floppy);
    y2kbox_ui_floppy_image_missing = !y2kbox_ui_floppy_image.empty() &&
        !g_file_test(y2kbox_ui_floppy_image.c_str(), G_FILE_TEST_IS_REGULAR);
    y2kbox_ui_diagnostic_mode = y2kbox_preferences_get_diagnostic_mode();
    y2kbox_ui_hide_usage_guide = y2kbox_preferences_get_hide_usage_guide();
    y2kbox_ui_show_usage_guide = !y2kbox_ui_hide_usage_guide;

    y2kbox_ui_show_about = false;
    y2kbox_ui_show_system_settings = false;
    y2kbox_ui_show_hdd_browser = false;
    y2kbox_ui_show_cd_browser = false;
    y2kbox_ui_show_floppy_browser = false;
    y2kbox_ui_show_restart_warning = false;
    y2kbox_ui_show_diagnostic_restart_warning = false;
    y2kbox_ui_mouse_in_menu_bar = false;
    y2kbox_ui_pending_keyboard_capture = false;
    y2kbox_ui_pending_mouse_capture = false;
    y2kbox_ui_renderer = renderer;
    y2kbox_ui_logical_width = 0;
    y2kbox_ui_logical_height = 0;
    y2kbox_ui_menu_bar_height = ImGui::GetFrameHeight();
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
    y2kbox_ui_show_about = false;
    y2kbox_ui_show_system_settings = false;
    y2kbox_ui_show_hdd_browser = false;
    y2kbox_ui_show_restart_warning = false;
    y2kbox_ui_mouse_in_menu_bar = false;
    y2kbox_ui_pending_keyboard_capture = false;
    y2kbox_ui_pending_mouse_capture = false;
    y2kbox_ui_renderer = nullptr;
    y2kbox_ui_logical_width = 0;
    y2kbox_ui_logical_height = 0;
    y2kbox_ui_menu_bar_height = 0.0f;
}

extern "C" void y2kbox_ui_process_event(const SDL_Event *event)
{
    if (!y2kbox_ui_initialized || event == nullptr) {
        return;
    }

    ImGui_ImplSDL2_ProcessEvent(event);

    if (y2kbox_ui_renderer == nullptr ||
        y2kbox_ui_logical_width <= 0 || y2kbox_ui_logical_height <= 0) {
        return;
    }

    int window_x;
    int window_y;
    switch (event->type) {
    case SDL_MOUSEMOTION:
        window_x = event->motion.x;
        window_y = event->motion.y;
        break;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        window_x = event->button.x;
        window_y = event->button.y;
        break;
    default:
        return;
    }

    float logical_x;
    float logical_y;
    SDL_RenderWindowToLogical(y2kbox_ui_renderer, window_x, window_y,
                              &logical_x, &logical_y);
    y2kbox_ui_mouse_in_menu_bar = logical_x >= 0.0f &&
        logical_x < (float)y2kbox_ui_logical_width && logical_y >= 0.0f &&
        logical_y < y2kbox_ui_menu_bar_height;

    if (event->type == SDL_MOUSEBUTTONDOWN &&
        y2kbox_ui_mouse_in_menu_bar) {
        y2kbox_ui_pending_keyboard_capture = true;
        y2kbox_ui_pending_mouse_capture = true;
    }
}

extern "C" bool y2kbox_ui_wants_capture_keyboard(void)
{
    return y2kbox_ui_initialized &&
        (ImGui::GetIO().WantCaptureKeyboard ||
         y2kbox_ui_pending_keyboard_capture);
}

extern "C" bool y2kbox_ui_wants_capture_mouse(void)
{
    return y2kbox_ui_initialized &&
        (ImGui::GetIO().WantCaptureMouse || y2kbox_ui_mouse_in_menu_bar ||
         y2kbox_ui_pending_mouse_capture);
}

extern "C" void y2kbox_ui_render(SDL_Renderer *renderer, int logical_width,
                                int logical_height)
{
    int mouse_x;
    int mouse_y;
    float logical_mouse_x;
    float logical_mouse_y;

    if (!y2kbox_ui_initialized || renderer == nullptr ||
        logical_width <= 0 || logical_height <= 0) {
        return;
    }

    ImGui_ImplSDLRenderer2_NewFrame();
    ImGui_ImplSDL2_NewFrame();

    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)logical_width, (float)logical_height);
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);

    SDL_GetMouseState(&mouse_x, &mouse_y);
    SDL_RenderWindowToLogical(renderer, mouse_x, mouse_y,
                              &logical_mouse_x, &logical_mouse_y);
    io.AddMousePosEvent(logical_mouse_x, logical_mouse_y);

    y2kbox_ui_logical_width = logical_width;
    y2kbox_ui_logical_height = logical_height;

    ImGui::NewFrame();

    /*
     * The SDL window is the source of truth for fullscreen state. Keep the
     * frontend menu bar in windowed mode only; fullscreen should show the
     * guest display without an overlay toolbar.
     */
    SDL_Window *window = SDL_RenderGetWindow(renderer);
    bool show_menu_bar = !window ||
        !(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN);
    y2kbox_ui_menu_bar_height = show_menu_bar ? ImGui::GetFrameHeight() : 0.0f;
    if (!show_menu_bar) {
        y2kbox_ui_mouse_in_menu_bar = false;
    }

    if (show_menu_bar && ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("Machine")) {
            if (ImGui::MenuItem("Mount/Eject Disc Image")) {
                char *base_path = SDL_GetBasePath();
                y2kbox_ui_cd_directory = base_path ? base_path : ".";
                SDL_free(base_path);
                y2kbox_ui_cd_error.clear();
                y2kbox_ui_show_cd_browser = true;
            }
            if (ImGui::MenuItem("Mount/Eject Floppy Image")) {
                char *base_path = SDL_GetBasePath();
                y2kbox_ui_floppy_directory = base_path ? base_path : ".";
                SDL_free(base_path);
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
            if (ImGui::MenuItem("System")) {
                y2kbox_ui_show_system_settings = true;
            }
            ImGui::MenuItem("Display", nullptr, false, false);
            ImGui::MenuItem("Diagnostics", nullptr, false, false);
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Help")) {
            if (ImGui::MenuItem("Usage Guide")) {
                y2kbox_ui_show_usage_guide = true;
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

        ImGui::SameLine(logical_width - 96.0f);
        ImGui::TextUnformatted("Alpha");
        ImGui::EndMainMenuBar();
    }

    if (y2kbox_ui_show_system_settings) {
        ImGui::SetNextWindowSize(ImVec2(560.0f, 270.0f), ImGuiCond_FirstUseEver);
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
                char *base_path = SDL_GetBasePath();
                y2kbox_ui_browser_directory = base_path ? base_path : ".";
                SDL_free(base_path);
                y2kbox_ui_browser_error.clear();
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
            ImGui::Separator();
            ImGui::TextUnformatted("Diagnostic Logging");
            ImGui::SameLine(160.0f);
            {
                static const char *modes[] = { "Off", "Simple", "On" };
                int selected_mode = y2kbox_ui_diagnostic_mode;
                bool capture_active = y2kbox_sdl_diagnostic_capture_active();

                ImGui::BeginDisabled(capture_active);
                if (ImGui::Combo("##DiagnosticLogging", &selected_mode,
                                 modes, IM_ARRAYSIZE(modes))) {
                    int previous_mode = y2kbox_ui_diagnostic_mode;
                    if (y2kbox_sdl_set_diagnostic_mode(selected_mode)) {
                        if (y2kbox_preferences_set_diagnostic_mode(selected_mode)) {
                            y2kbox_ui_diagnostic_mode = selected_mode;
                            y2kbox_ui_settings_error.clear();
                            y2kbox_ui_show_diagnostic_restart_warning = true;
                        } else {
                            y2kbox_sdl_set_diagnostic_mode(previous_mode);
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
                } else if (y2kbox_ui_diagnostic_mode == Y2KBOX_DIAGNOSTIC_OFF) {
                    ImGui::TextDisabled("Ctrl+Alt+L capture is disabled.");
                } else if (y2kbox_ui_diagnostic_mode == Y2KBOX_DIAGNOSTIC_SIMPLE) {
                    ImGui::TextDisabled("Ctrl+Alt+L starts/stops a compact performance log.");
                } else {
                    ImGui::TextDisabled("Ctrl+Alt+L starts a full 2-second diagnostic capture.");
                }
            }
        }
        ImGui::End();
    }


    y2kbox_ui_render_cdrom_dialog(y2kbox_ui_show_cd_browser,
                                  y2kbox_ui_cd_directory,
                                  y2kbox_ui_cd_error);
    y2kbox_ui_render_floppy_dialog(y2kbox_ui_show_floppy_browser,
                                   y2kbox_ui_floppy_directory,
                                   y2kbox_ui_floppy_image,
                                   y2kbox_ui_floppy_image_missing,
                                   y2kbox_ui_floppy_error);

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
            char *base_path = SDL_GetBasePath();
            y2kbox_ui_browser_directory = base_path ? base_path : ".";
            SDL_free(base_path);
            y2kbox_ui_browser_error.clear();
            ImGui::CloseCurrentPopup();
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

    if (y2kbox_ui_show_hdd_browser) {
        ImGui::OpenPopup("Select HDD Image");
        y2kbox_ui_show_hdd_browser = false;
    }
    if (ImGui::BeginPopupModal("Select HDD Image", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("Choose an existing QCOW2 disk image.");
        ImGui::Separator();
        ImGui::TextWrapped("%s", y2kbox_ui_browser_directory.c_str());
        if (ImGui::Button("Up") ) {
            std::filesystem::path parent =
                std::filesystem::path(y2kbox_ui_browser_directory).parent_path();
            if (!parent.empty()) {
                y2kbox_ui_browser_directory = parent.string();
            }
        }
        ImGui::BeginChild("HDD file list", ImVec2(520.0f, 260.0f), true);
        std::error_code directory_error;
        std::vector<std::filesystem::directory_entry> entries;
        for (std::filesystem::directory_iterator it(
                 y2kbox_ui_browser_directory, directory_error), end;
             !directory_error && it != end; it.increment(directory_error)) {
            entries.push_back(*it);
        }
        for (const auto &entry : entries) {
            std::error_code entry_error;
            if (entry.is_directory(entry_error)) {
                std::string label = "[DIR] " + entry.path().filename().string();
                if (ImGui::Selectable(label.c_str())) {
                    y2kbox_ui_browser_directory = entry.path().string();
                }
            } else if (!entry_error && y2kbox_ui_is_qcow2(entry.path())) {
                std::string label = entry.path().filename().string();
                if (ImGui::Selectable(label.c_str())) {
                    y2kbox_ui_select_hdd_image(entry.path());
                }
            }
        }
        if (directory_error) {
            ImGui::TextDisabled("Unable to read this directory.");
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

    if (y2kbox_ui_show_restart_warning) {
        ImGui::OpenPopup("Restart Required");
        y2kbox_ui_show_restart_warning = false;
    }
    ImGui::SetNextWindowSize(ImVec2(440.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Restart Required")) {
        ImGui::TextWrapped("The HDD image setting has been saved.");
        ImGui::TextWrapped("Restart Y2KBox for the new boot disk selection to take effect.");
        if (ImGui::Button("OK")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (y2kbox_ui_show_diagnostic_restart_warning) {
        ImGui::OpenPopup("Diagnostic Logging Restart Required");
        y2kbox_ui_show_diagnostic_restart_warning = false;
    }
    ImGui::SetNextWindowSize(ImVec2(440.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Diagnostic Logging Restart Required")) {
        ImGui::TextWrapped("The diagnostic logging preference has been saved.");
        ImGui::TextWrapped("Restart Y2KBox for the new diagnostic mode to take effect.");
        if (ImGui::Button("OK")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }


    if (y2kbox_ui_show_usage_guide) {
        ImGui::SetNextWindowSize(ImVec2(700.0f, 560.0f), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Y2KBox Usage Guide", &y2kbox_ui_show_usage_guide)) {
            if (ImGui::BeginTabBar("UsageGuideTabs")) {
                if (ImGui::BeginTabItem("Usage")) {
                    ImGui::BeginChild("UsageGuideUsage", ImVec2(0.0f, 420.0f), false);
                    ImGui::TextWrapped("1. Create a virtual hard disk using qemu-img (which is not included with Y2KBox). Choose the size you want, for example 10 GB:");
                    ImGui::TextWrapped("qemu-img create -f qcow2 xp.qcow2 10G");
                    ImGui::Spacing();
                    ImGui::TextWrapped("2. In Y2KBox, open Settings > System > HDD Image and select the created .qcow2 file. Restart Y2KBox after changing the boot disk.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("3. Obtain the VirtIO driver floppy image virtio-win-0.1.141_x86.vfd:");
                    if (ImGui::Button("Open VirtIO 0.1.141 archive")) {
                        SDL_OpenURL("https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/archive/virtio-win-0.1.141-1/");
                    }
                    ImGui::TextWrapped("Keep this floppy attached during Windows XP installation. Press F6 during text-mode Setup to load an additional storage driver, then select the XP x86 VirtIO Block (viostor) driver. XP needs this boot-start driver to access and boot from the VirtIO system disk. Install the XP x86 NetKVM driver from the same floppy for networking. Keep the floppy mounted until both drivers are installed; you can eject it afterward.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("4. You also need your own Windows XP installation disc image. Mount it as the CD-ROM, start the machine, and choose the CD-ROM from the boot menu to begin installation, just like on real hardware.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("5. Install VMware Tools 10.0.12 to get the VMware SVGA II 12.01.08 display driver:");
                    if (ImGui::Button("Open VMware Tools 10.0.12 ISO")) {
                        SDL_OpenURL("https://packages.vmware.com/tools/frozen/windows/winPreVista.iso");
                    }
                    ImGui::TextWrapped("Tip: choose Custom setup and deselect everything except the SVGA Driver to avoid installing unnecessary VMware background services.");
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Additional Info")) {
                    ImGui::BeginChild("UsageGuideAdditional", ImVec2(0.0f, 420.0f), false);
                    ImGui::TextWrapped("Display refresh rate: In Windows XP, open Display Properties > Settings > Advanced > Monitor and set the refresh rate to the maximum available for the selected resolution and VMware SVGA display mode.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("Mouse: Y2KBox supports and defaults to the PS/2 IntelliMouse. QEMU-emulated USB mouse/tablet devices are not recommended; USB absolute-coordinate/tablet and USB HID mouse paths can cause tracking, camera-recentering, or DirectInput compatibility problems in some XP-era games. In Control Panel > Mouse > Pointer Options, clear Enhance pointer precision to disable mouse acceleration.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("Networking and retro web browsing: Install the XP x86 NetKVM driver from virtio-win-0.1.141_x86.vfd before using VirtIO networking.");
                    ImGui::TextWrapped("For Protoweb in Internet Explorer, open Tools > Internet Options > Connections > LAN Settings, enable the proxy server, and enter wayback.protoweb.org with port 7851 as the HTTP proxy.");
                    ImGui::TextWrapped("Protoweb periodically changes its server list. If the proxy stops working, check the current server and proxy configuration; alternate servers and optional automatic proxy configuration may be listed there:");
                    if (ImGui::Button("Open Protoweb server and proxy settings")) {
                        SDL_OpenURL("https://protoweb.org/wiki/servers/");
                    }
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
            ImGui::Separator();
            if (ImGui::Checkbox("Do not show this again", &y2kbox_ui_hide_usage_guide)) {
                if (!y2kbox_preferences_set_hide_usage_guide(y2kbox_ui_hide_usage_guide)) {
                    y2kbox_ui_usage_guide_save_error = true;
                    y2kbox_ui_hide_usage_guide = !y2kbox_ui_hide_usage_guide;
                } else {
                    y2kbox_ui_usage_guide_save_error = false;
                }
            }
            if (y2kbox_ui_usage_guide_save_error) {
                ImGui::TextWrapped("Could not save this preference to preferences.ini.");
            }
            ImGui::SameLine();
            if (ImGui::Button("Close")) {
                y2kbox_ui_show_usage_guide = false;
            }
        }
        ImGui::End();
    }

    if (y2kbox_ui_show_about) {
        ImGui::SetNextWindowSize(ImVec2(360.0f, 0.0f), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("About Y2KBox", &y2kbox_ui_show_about,
                         ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Y2KBox");
            ImGui::TextUnformatted("A Windows XP experience in a box.");
            ImGui::Separator();
            ImGui::TextUnformatted("QEMU + SDL2 + Dear ImGui");
            ImGui::TextUnformatted("Frontend integration preview");
        }
        ImGui::End();
    }

    ImGui::Render();
    y2kbox_ui_pending_keyboard_capture = false;
    y2kbox_ui_pending_mouse_capture = false;
    ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), renderer);
}
