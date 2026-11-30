/*
 * Y2KBox CD-ROM dialog.
 */

#include "qemu/osdep.h"
#include "ui/y2kbox-ui-cdrom.h"
#include "ui/y2kbox-cdrom.h"
#include "ui/y2kbox-preferences.h"

#include "imgui.h"

#include <filesystem>
#include <string>
#include <vector>

static bool y2kbox_ui_is_disc_image(const std::filesystem::path &path)
{
    std::string extension = path.extension().string();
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

    char *error_message = nullptr;
    if (!y2kbox_cdrom_mount_image(absolute_path.string().c_str(),
                                  &error_message)) {
        error = error_message ? error_message : "Unable to mount disc image.";
        g_free(error_message);
        return;
    }

    if (!y2kbox_preferences_set_cdrom_image(absolute_path.string().c_str())) {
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
    }
    ImGui::SetNextWindowSize(ImVec2(600.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Mount/Eject Disc Image", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("Select an ISO or CUE disc image to insert into the emulated CD-ROM.");
        ImGui::TextDisabled("The selected image is saved for the next launch. Restart Y2KBox to boot from it.");
        ImGui::Separator();
        ImGui::TextWrapped("%s", directory.c_str());
        if (ImGui::Button("Up##CD")) {
            std::filesystem::path parent =
                std::filesystem::path(directory).parent_path();
            if (!parent.empty()) {
                directory = parent.string();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Set as Favorite##CD")) {
            if (y2kbox_preferences_set_cdrom_favorite_directory(
                    directory.c_str())) {
                error = "Favorite CD/DVD folder saved.";
            } else {
                error = "Could not save the favorite folder to preferences.ini.";
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Eject Disc##CD")) {
            y2kbox_ui_eject_cd_image(error);
        }
        ImGui::BeginChild("CD ISO file list", ImVec2(560.0f, 280.0f), true);
        std::error_code directory_error;
        std::vector<std::filesystem::directory_entry> entries;
        for (std::filesystem::directory_iterator it(
                 directory, directory_error), end;
             !directory_error && it != end; it.increment(directory_error)) {
            entries.push_back(*it);
        }
        for (const auto &entry : entries) {
            std::error_code entry_error;
            if (entry.is_directory(entry_error)) {
                std::string label = "[DIR] " + entry.path().filename().string();
                if (ImGui::Selectable(label.c_str())) {
                    directory = entry.path().string();
                }
            } else if (!entry_error && y2kbox_ui_is_disc_image(entry.path())) {
                std::string label = entry.path().filename().string();
                if (ImGui::Selectable(label.c_str())) {
                    y2kbox_ui_mount_cd_image(entry.path(), error);
                }
            }
        }
        if (directory_error) {
            ImGui::TextDisabled("Unable to read this directory.");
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
