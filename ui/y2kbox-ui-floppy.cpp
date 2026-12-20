/*
 * Y2KBox floppy-image dialog.
 */
#include "qemu/osdep.h"
#include "ui/y2kbox-ui-floppy.h"
#include "ui/y2kbox-ui-browser.h"
#include "ui/y2kbox-floppy.h"
#include "ui/y2kbox-preferences.h"
#include "imgui.h"
#include <filesystem>
#include <string>
#include <vector>

enum { Y2KBOX_FLOPPY_TARGET_A = 0, Y2KBOX_FLOPPY_TARGET_B = 1 };
/* Which drive a click in the file list mounts into; reset on every open. */
static int y2kbox_ui_floppy_target;
static Y2KBoxBrowserNavState y2kbox_ui_floppy_nav;

static void y2kbox_ui_mount_floppy(const std::filesystem::path &path,
                                   std::string &image, bool &missing,
                                   std::string &error)
{
    std::error_code ec;
    auto absolute = std::filesystem::absolute(path, ec);
    if (ec || !std::filesystem::is_regular_file(absolute, ec) || ec) {
        error = "Select an existing floppy image file. QEMU will probe its format.";
        return;
    }
    std::string utf8_path = y2kbox_ui_path_to_utf8(absolute);
    char *message = nullptr;
    if (!y2kbox_floppy_mount_image(utf8_path.c_str(), &message)) {
        error = message ? message : "Unable to mount floppy image.";
        g_free(message);
        return;
    }
    image = utf8_path;
    missing = false;
    if (!y2kbox_preferences_set_floppy_image(image.c_str())) {
        error = "Floppy mounted, but preferences.ini could not be saved.";
        return;
    }
    error.clear();
    ImGui::CloseCurrentPopup();
}

static void y2kbox_ui_eject_floppy(std::string &image, bool &missing,
                                   std::string &error)
{
    char *message = nullptr;
    if (!y2kbox_floppy_eject(&message)) {
        error = message ? message : "Unable to eject floppy image.";
        g_free(message);
        return;
    }
    image.clear();
    missing = false;
    if (!y2kbox_preferences_set_floppy_image("")) {
        error = "Floppy ejected, but its saved path could not be cleared.";
        return;
    }
    error.clear();
}

/*
 * Drive B: only exists in the running machine if it was turned on at launch.
 * If it does, the image is hot-swapped like drive A:; if the checkbox was
 * only just ticked, the choice is saved and applied after a restart.
 */
static void y2kbox_ui_mount_floppy2(const std::filesystem::path &path,
                                    const std::string &image_a,
                                    Y2KBoxFloppy2State &second,
                                    std::string &error)
{
    std::error_code ec;
    auto absolute = std::filesystem::absolute(path, ec);
    if (ec || !std::filesystem::is_regular_file(absolute, ec) || ec) {
        error = "Select an existing floppy image file. QEMU will probe its format.";
        return;
    }
    std::string selected = y2kbox_ui_path_to_utf8(absolute);
    /* QEMU cannot open one image file as two drives. */
    if (y2kbox_preferences_check_secondary_image(image_a.c_str(),
            selected.c_str()) == Y2KBOX_SECONDARY_IMAGE_SAME_AS_PRIMARY) {
        error = "That image is already in floppy drive A. Select a different image.";
        return;
    }
    bool active = y2kbox_floppy_drive_exists(Y2KBOX_FLOPPY_B_DEVICE);
    if (active) {
        char *message = nullptr;
        if (!y2kbox_floppy_mount_image_on(Y2KBOX_FLOPPY_B_DEVICE,
                                          selected.c_str(), &message)) {
            error = message ? message : "Unable to mount second floppy image.";
            g_free(message);
            return;
        }
    }
    second.image = selected;
    if (!y2kbox_preferences_set_floppy2_image(selected.c_str())) {
        error = "Second floppy image selected, but preferences.ini could not be saved.";
        return;
    }
    if (active) {
        error.clear();
        ImGui::CloseCurrentPopup();
    } else {
        error = "Saved. The second floppy drive and this image are used after Y2KBox restarts.";
    }
}

static void y2kbox_ui_eject_floppy2(Y2KBoxFloppy2State &second,
                                    std::string &error)
{
    if (y2kbox_floppy_drive_exists(Y2KBOX_FLOPPY_B_DEVICE)) {
        char *message = nullptr;
        if (!y2kbox_floppy_eject_on(Y2KBOX_FLOPPY_B_DEVICE, &message)) {
            error = message ? message : "Unable to eject second floppy image.";
            g_free(message);
            return;
        }
    }
    second.image.clear();
    if (!y2kbox_preferences_set_floppy2_image("")) {
        error = "Second floppy ejected, but its saved path could not be cleared.";
        return;
    }
    error.clear();
}

void y2kbox_ui_render_floppy_dialog(bool &show, std::string &directory,
                                    std::string &image, bool &image_missing,
                                    Y2KBoxFloppy2State &second,
                                    std::string &error)
{
    if (show) {
        ImGui::OpenPopup("Mount/Eject Floppy Image");
        show = false;
        y2kbox_ui_floppy_target = Y2KBOX_FLOPPY_TARGET_A;
        y2kbox_ui_floppy_nav.initialized = false;
    }
    ImGui::SetNextWindowSize(ImVec2(620.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Mount/Eject Floppy Image", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("Select a floppy image. .vfd is supported; QEMU probes the image format.");
        ImGui::Separator();
        ImGui::TextWrapped("%s", image_missing ?
            "The saved floppy image was not found:" : "Current floppy image:");
        ImGui::TextWrapped("%s", image.empty() ? "(none)" : image.c_str());
        ImGui::Separator();
        bool second_active = y2kbox_floppy_drive_exists(Y2KBOX_FLOPPY_B_DEVICE);
        bool second_enabled = second.enabled;
        if (ImGui::Checkbox("Turn on second FD##Floppy2", &second_enabled)) {
            if (y2kbox_preferences_set_floppy2_enabled(second_enabled)) {
                second.enabled = second_enabled;
                if (!second_enabled) {
                    y2kbox_ui_floppy_target = Y2KBOX_FLOPPY_TARGET_A;
                }
                error.clear();
                ImGui::OpenPopup("Second Floppy Restart Required");
            } else {
                error = "Could not save preferences.ini.";
            }
        }
        ImGui::BeginDisabled(!second.enabled);
        ImGui::TextWrapped("Second floppy image (drive B):");
        ImGui::TextWrapped("%s", second.image.empty() ? "(none)" : second.image.c_str());
        ImGui::EndDisabled();
        ImGui::TextUnformatted("Mount selected image to:");
        ImGui::SameLine();
        ImGui::RadioButton("Drive A##FloppyTarget",
                           &y2kbox_ui_floppy_target, Y2KBOX_FLOPPY_TARGET_A);
        ImGui::SameLine();
        ImGui::BeginDisabled(!second.enabled);
        ImGui::RadioButton("Drive B##FloppyTarget",
                           &y2kbox_ui_floppy_target, Y2KBOX_FLOPPY_TARGET_B);
        ImGui::EndDisabled();
        if (second.enabled && second_active) {
            ImGui::TextDisabled("Drive B is attached; images can be swapped while running.");
        } else if (second.enabled) {
            ImGui::TextDisabled("Drive B will be attached after Y2KBox restarts.");
        } else if (second_active) {
            ImGui::TextDisabled("Drive B stays attached until Y2KBox restarts.");
        }
        ImGui::SetNextWindowSize(ImVec2(440.0f, 0.0f), ImGuiCond_Appearing);
        if (ImGui::BeginPopupModal("Second Floppy Restart Required")) {
            ImGui::TextWrapped("The second floppy drive setting has been saved.");
            ImGui::TextWrapped("%s", second.enabled ?
                "Restart Y2KBox for the second floppy drive to be enabled." :
                "Restart Y2KBox for the second floppy drive to be disabled.");
            if (ImGui::Button("OK##Floppy2Restart")) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        ImGui::Separator();
        y2kbox_ui_render_browser_nav("Floppy", directory, error,
                                     y2kbox_ui_floppy_nav);
        ImGui::SameLine();
        ImGui::BeginDisabled(directory.empty());
        if (ImGui::Button("Set as Favorite##Floppy")) {
            if (y2kbox_preferences_set_floppy_favorite_directory(
                    directory.c_str())) {
                error = "Favorite floppy folder saved.";
            } else {
                error = "Could not save the favorite folder to preferences.ini.";
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Eject Floppy A")) {
            y2kbox_ui_eject_floppy(image, image_missing, error);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!second.enabled);
        if (ImGui::Button("Eject Floppy B")) {
            y2kbox_ui_eject_floppy2(second, error);
        }
        ImGui::EndDisabled();
        ImGui::BeginChild("Floppy image file list", ImVec2(580.0f, 280.0f), true);
        if (!y2kbox_ui_render_host_drives_list(directory, error)) {
            bool unreadable = false;
            std::vector<Y2KBoxBrowserEntry> entries =
                y2kbox_ui_list_directory_entries(directory, unreadable);
            for (const auto &entry : entries) {
                if (entry.is_directory) {
                    std::string label = "[DIR] " + entry.name_utf8;
                    if (ImGui::Selectable(label.c_str())) {
                        directory = y2kbox_ui_normalize_directory_path(
                            y2kbox_ui_path_to_utf8(entry.path));
                        error.clear();
                    }
                } else if (entry.is_regular_file) {
                    if (ImGui::Selectable(entry.name_utf8.c_str())) {
                        std::string entry_utf8 =
                            y2kbox_ui_path_to_utf8(entry.path);
                        if (second.enabled &&
                            y2kbox_ui_floppy_target == Y2KBOX_FLOPPY_TARGET_B) {
                            y2kbox_ui_mount_floppy2(entry.path, image, second,
                                                    error);
                        } else if (second.enabled && !second.image.empty() &&
                                   y2kbox_preferences_check_secondary_image(
                                       second.image.c_str(),
                                       entry_utf8.c_str()) ==
                                       Y2KBOX_SECONDARY_IMAGE_SAME_AS_PRIMARY) {
                            error = "That image is already in floppy drive B. Select a different image.";
                        } else {
                            y2kbox_ui_mount_floppy(entry.path, image,
                                                   image_missing, error);
                        }
                    }
                }
            }
            if (unreadable) {
                ImGui::TextDisabled("Unable to read this directory.");
            }
        }
        ImGui::EndChild();
        if (!error.empty()) {
            ImGui::TextWrapped("%s", error.c_str());
        }
        if (ImGui::Button("Close##Floppy")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}
