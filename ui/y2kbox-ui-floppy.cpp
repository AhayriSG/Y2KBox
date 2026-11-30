/*
 * Y2KBox floppy-image dialog.
 */
#include "qemu/osdep.h"
#include "ui/y2kbox-ui-floppy.h"
#include "ui/y2kbox-floppy.h"
#include "ui/y2kbox-preferences.h"
#include "imgui.h"
#include <filesystem>
#include <string>
#include <vector>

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
    char *message = nullptr;
    if (!y2kbox_floppy_mount_image(absolute.string().c_str(), &message)) {
        error = message ? message : "Unable to mount floppy image.";
        g_free(message);
        return;
    }
    image = absolute.string();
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

void y2kbox_ui_render_floppy_dialog(bool &show, std::string &directory,
                                    std::string &image, bool &image_missing,
                                    std::string &error)
{
    if (show) {
        ImGui::OpenPopup("Mount/Eject Floppy Image");
        show = false;
    }
    ImGui::SetNextWindowSize(ImVec2(620.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Mount/Eject Floppy Image", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("Select a floppy image. .vfd is supported; QEMU probes the image format.");
        ImGui::Separator();
        ImGui::TextWrapped("%s", image_missing ?
            "The saved floppy image was not found:" : "Current floppy image:");
        ImGui::TextWrapped("%s", image.empty() ? "(none)" : image.c_str());
        ImGui::TextWrapped("%s", directory.c_str());
        if (ImGui::Button("Up##Floppy")) {
            auto parent = std::filesystem::path(directory).parent_path();
            if (!parent.empty()) {
                directory = parent.string();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Set as Favorite##Floppy")) {
            if (y2kbox_preferences_set_floppy_favorite_directory(
                    directory.c_str())) {
                error = "Favorite floppy folder saved.";
            } else {
                error = "Could not save the favorite folder to preferences.ini.";
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Eject Floppy")) {
            y2kbox_ui_eject_floppy(image, image_missing, error);
        }
        ImGui::BeginChild("Floppy image file list", ImVec2(580.0f, 280.0f), true);
        std::error_code directory_error;
        std::vector<std::filesystem::directory_entry> entries;
        for (std::filesystem::directory_iterator it(directory, directory_error), end;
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
            } else if (!entry_error && entry.is_regular_file(entry_error) && !entry_error) {
                std::string label = entry.path().filename().string();
                if (ImGui::Selectable(label.c_str())) {
                    y2kbox_ui_mount_floppy(entry.path(), image, image_missing, error);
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
        if (ImGui::Button("Close##Floppy")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}
