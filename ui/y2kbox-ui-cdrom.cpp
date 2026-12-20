/*
 * Y2KBox CD-ROM dialog.
 */

#include "qemu/osdep.h"
#include "ui/y2kbox-ui-cdrom.h"
#include "ui/y2kbox-ui-browser.h"
#include "ui/y2kbox-cdrom.h"
#include "ui/y2kbox-preferences.h"

#include "imgui.h"

#include <filesystem>
#include <string>
#include <vector>

static Y2KBoxBrowserNavState y2kbox_ui_cd_nav;

static bool y2kbox_ui_is_disc_image(const std::filesystem::path &path)
{
    std::string extension = y2kbox_ui_path_to_utf8(path.extension());
    return g_ascii_strcasecmp(extension.c_str(), ".iso") == 0 ||
           g_ascii_strcasecmp(extension.c_str(), ".cue") == 0;
}

static void y2kbox_ui_mount_cd_image(const std::filesystem::path &path,
                                    std::string &error)
{
    std::error_code filesystem_error;
    std::filesystem::path absolute_path =
        std::filesystem::absolute(path, filesystem_error);

    if (filesystem_error ||
        !std::filesystem::is_regular_file(absolute_path, filesystem_error) ||
        filesystem_error || !y2kbox_ui_is_disc_image(absolute_path)) {
        error = "Select an existing .iso or .cue disc image.";
        return;
    }

    std::string utf8_path = y2kbox_ui_path_to_utf8(absolute_path);
    char *error_message = nullptr;
    if (!y2kbox_cdrom_mount_image(utf8_path.c_str(), &error_message)) {
        error = error_message ? error_message : "Unable to mount disc image.";
        g_free(error_message);
        return;
    }

    if (!y2kbox_preferences_set_cdrom_image(utf8_path.c_str())) {
        error = "Disc mounted, but preferences.ini could not be saved.";
        return;
    }

    error.clear();
    ImGui::CloseCurrentPopup();
}

static void y2kbox_ui_eject_cd_image(std::string &error)
{
    char *error_message = nullptr;
    if (!y2kbox_cdrom_eject(&error_message)) {
        error = error_message ? error_message : "Unable to eject CD-ROM.";
        g_free(error_message);
        return;
    }
    if (!y2kbox_preferences_set_cdrom_image("")) {
        error = "Disc ejected, but its saved startup path could not be cleared.";
        return;
    }
    error.clear();
}

void y2kbox_ui_render_cdrom_dialog(bool &show, std::string &directory,
                                   std::string &error)
{
    if (show) {
        ImGui::OpenPopup("Mount/Eject Disc Image");
        show = false;
        y2kbox_ui_cd_nav.initialized = false;
    }
    ImGui::SetNextWindowSize(ImVec2(600.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Mount/Eject Disc Image", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("Select an ISO or CUE disc image to insert into the emulated CD-ROM.");
        ImGui::Separator();
        y2kbox_ui_render_browser_nav("CD", directory, error, y2kbox_ui_cd_nav);
        ImGui::SameLine();
        ImGui::BeginDisabled(directory.empty());
        if (ImGui::Button("Set as Favorite##CD")) {
            if (y2kbox_preferences_set_cdrom_favorite_directory(
                    directory.c_str())) {
                error = "Favorite CD/DVD folder saved.";
            } else {
                error = "Could not save the favorite folder to preferences.ini.";
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Eject Disc##CD")) {
            y2kbox_ui_eject_cd_image(error);
        }
        ImGui::BeginChild("CD ISO file list", ImVec2(560.0f, 280.0f), true);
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
                } else if (entry.is_regular_file &&
                           y2kbox_ui_is_disc_image(entry.path)) {
                    if (ImGui::Selectable(entry.name_utf8.c_str())) {
                        y2kbox_ui_mount_cd_image(entry.path, error);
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
        if (ImGui::Button("Close##CD")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}
