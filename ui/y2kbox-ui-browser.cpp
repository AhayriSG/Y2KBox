/*
 * Y2KBox shared host file/directory browser helpers.
 *
 * Provides UTF-8-safe path conversion, cross-volume drive navigation on
 * Windows, editable path entry, and sorted directory enumeration shared across
 * the CD/DVD, floppy, HDD, and Host-Guest Transfer pickers.
 */

#include "qemu/osdep.h"
#include "ui/y2kbox-ui-browser.h"

#include <SDL.h>
#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#endif

static std::string y2kbox_ui_trim_input(const std::string &raw)
{
    size_t start = 0;
    size_t end = raw.size();

    while (start < end &&
           std::isspace(static_cast<unsigned char>(raw[start]))) {
        start++;
    }
    while (end > start &&
           std::isspace(static_cast<unsigned char>(raw[end - 1]))) {
        end--;
    }

    std::string trimmed = raw.substr(start, end - start);
    if (trimmed.size() >= 2 &&
        ((trimmed.front() == '"' && trimmed.back() == '"') ||
         (trimmed.front() == '\'' && trimmed.back() == '\''))) {
        trimmed = trimmed.substr(1, trimmed.size() - 2);
    }
    return trimmed;
}

static std::string y2kbox_ui_strip_trailing_separators(
    std::string path_str, size_t min_root_len)
{
    size_t floor_len = min_root_len > 1 ? min_root_len : 1;
    while (path_str.size() > floor_len) {
        char last = path_str.back();
        if (last != '/' && last != '\\') {
            break;
        }
        path_str.pop_back();
    }
    return path_str;
}

std::filesystem::path y2kbox_ui_path_from_utf8(const std::string &utf8)
{
#ifdef _WIN32
    if (utf8.empty()) {
        return std::filesystem::path();
    }
    int wide_len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(),
                                       static_cast<int>(utf8.size()),
                                       nullptr, 0);
    if (wide_len <= 0) {
        return std::filesystem::path(utf8);
    }
    std::wstring wide(static_cast<size_t>(wide_len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(),
                        static_cast<int>(utf8.size()),
                        wide.data(), wide_len);
    return std::filesystem::path(std::move(wide));
#else
    return std::filesystem::path(utf8);
#endif
}

std::string y2kbox_ui_path_to_utf8(const std::filesystem::path &path)
{
#ifdef _WIN32
    const std::wstring &wide = path.native();
    if (wide.empty()) {
        return std::string();
    }
    int utf8_len = WideCharToMultiByte(CP_UTF8, 0, wide.data(),
                                       static_cast<int>(wide.size()),
                                       nullptr, 0, nullptr, nullptr);
    if (utf8_len <= 0) {
        return std::string();
    }
    std::string utf8(static_cast<size_t>(utf8_len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(),
                        static_cast<int>(wide.size()),
                        utf8.data(), utf8_len, nullptr, nullptr);
    return utf8;
#else
    return path.string();
#endif
}

std::string y2kbox_ui_normalize_directory_path(const std::string &raw_path)
{
    std::string cleaned = y2kbox_ui_trim_input(raw_path);
    if (cleaned.empty()) {
        return std::string();
    }

#ifdef _WIN32
    /* Expand bare drive letters ("C:" -> "C:\\") so they are drive-root paths. */
    if (cleaned.size() == 2 &&
        std::isalpha(static_cast<unsigned char>(cleaned[0])) &&
        cleaned[1] == ':') {
        cleaned[0] = static_cast<char>(
            std::toupper(static_cast<unsigned char>(cleaned[0])));
        cleaned.push_back('\\');
    }
#endif

    std::filesystem::path fs_path = y2kbox_ui_path_from_utf8(cleaned);
    std::error_code ec;
    std::filesystem::path abs_path = std::filesystem::absolute(fs_path, ec);
    if (!ec && !abs_path.empty()) {
        fs_path = abs_path;
    }
    fs_path = fs_path.lexically_normal();

    std::string root_utf8 = y2kbox_ui_path_to_utf8(fs_path.root_path());
    std::string normalized = y2kbox_ui_path_to_utf8(fs_path);
    return y2kbox_ui_strip_trailing_separators(std::move(normalized),
                                               root_utf8.size());
}

std::vector<std::string> y2kbox_ui_list_host_drives(void)
{
    std::vector<std::string> drives;
#ifdef _WIN32
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; i++) {
        if (mask & (1u << i)) {
            std::string root;
            root.push_back(static_cast<char>('A' + i));
            root.append(":\\");
            drives.push_back(std::move(root));
        }
    }
#endif
    return drives;
}

std::string y2kbox_ui_initial_browser_directory(const char *preferred)
{
    if (preferred && preferred[0]) {
        std::string candidate = y2kbox_ui_normalize_directory_path(preferred);
        std::error_code ec;
        if (!candidate.empty() &&
            std::filesystem::is_directory(y2kbox_ui_path_from_utf8(candidate),
                                          ec) &&
            !ec) {
            return candidate;
        }
    }

    char *base_path = SDL_GetBasePath();
    if (base_path && base_path[0]) {
        std::string candidate = y2kbox_ui_normalize_directory_path(base_path);
        SDL_free(base_path);
        std::error_code ec;
        if (!candidate.empty() &&
            std::filesystem::is_directory(y2kbox_ui_path_from_utf8(candidate),
                                          ec) &&
            !ec) {
            return candidate;
        }
    } else {
        SDL_free(base_path);
    }

    std::error_code cwd_ec;
    std::filesystem::path cwd = std::filesystem::current_path(cwd_ec);
    if (!cwd_ec && !cwd.empty()) {
        return y2kbox_ui_normalize_directory_path(y2kbox_ui_path_to_utf8(cwd));
    }

    std::vector<std::string> drives = y2kbox_ui_list_host_drives();
    if (!drives.empty()) {
        return drives.front();
    }
    return "/";
}

std::string y2kbox_ui_parent_directory_if_exists(const std::string &path_utf8)
{
    if (path_utf8.empty()) {
        return std::string();
    }
    std::filesystem::path fs_path = y2kbox_ui_path_from_utf8(path_utf8);
    std::filesystem::path parent = fs_path.parent_path();
    if (parent.empty()) {
        return std::string();
    }
    std::string parent_utf8 =
        y2kbox_ui_normalize_directory_path(y2kbox_ui_path_to_utf8(parent));
    std::error_code ec;
    if (!parent_utf8.empty() &&
        std::filesystem::is_directory(y2kbox_ui_path_from_utf8(parent_utf8),
                                      ec) &&
        !ec) {
        return parent_utf8;
    }
    return std::string();
}

bool y2kbox_ui_navigate_up(std::string &directory)
{
    if (directory.empty()) {
        return false;
    }

    std::string normalized = y2kbox_ui_normalize_directory_path(directory);
    std::filesystem::path current = y2kbox_ui_path_from_utf8(normalized);
    std::filesystem::path parent = current.parent_path();

    if (!parent.empty() && parent != current) {
        directory =
            y2kbox_ui_normalize_directory_path(y2kbox_ui_path_to_utf8(parent));
        return true;
    }

#ifdef _WIN32
    /* Moving up from a Windows drive root (e.g. "D:\\") opens the Drives list. */
    directory.clear();
    return true;
#else
    if (directory != normalized) {
        directory = normalized;
        return true;
    }
    return false;
#endif
}

bool y2kbox_ui_navigate_to_input(const std::string &input,
                                 std::string &directory,
                                 std::string &error)
{
    std::string trimmed = y2kbox_ui_trim_input(input);
    if (trimmed.empty()) {
#ifdef _WIN32
        directory.clear();
        error.clear();
        return true;
#else
        error = "Enter a folder path.";
        return false;
#endif
    }

    std::string candidate = y2kbox_ui_normalize_directory_path(trimmed);
    std::filesystem::path fs_path = y2kbox_ui_path_from_utf8(candidate);
    std::error_code ec;

    if (std::filesystem::is_directory(fs_path, ec) && !ec) {
        directory = candidate;
        error.clear();
        return true;
    }

    ec.clear();
    if (std::filesystem::is_regular_file(fs_path, ec) && !ec) {
        std::filesystem::path parent = fs_path.parent_path();
        ec.clear();
        if (!parent.empty() && std::filesystem::is_directory(parent, ec) && !ec) {
            directory = y2kbox_ui_normalize_directory_path(
                y2kbox_ui_path_to_utf8(parent));
            error.clear();
            return true;
        }
    }

    error = "Folder not found or not accessible.";
    return false;
}

std::vector<Y2KBoxBrowserEntry> y2kbox_ui_list_directory_entries(
    const std::string &directory, bool &unreadable)
{
    std::vector<Y2KBoxBrowserEntry> entries;
    unreadable = false;

    if (directory.empty()) {
        return entries;
    }

    std::error_code dir_error;
    std::filesystem::path dir_path = y2kbox_ui_path_from_utf8(directory);
    std::filesystem::directory_iterator it(
        dir_path, std::filesystem::directory_options::skip_permission_denied,
        dir_error);
    if (dir_error) {
        unreadable = true;
        return entries;
    }

    for (std::filesystem::directory_iterator end; it != end; ) {
        const std::filesystem::directory_entry &de = *it;
        std::error_code entry_ec;
        bool is_dir = de.is_directory(entry_ec);
        if (entry_ec) {
            is_dir = false;
            entry_ec.clear();
        }
        bool is_reg = false;
        if (!is_dir) {
            is_reg = de.is_regular_file(entry_ec);
            if (entry_ec) {
                is_reg = false;
            }
        }

        std::string name = y2kbox_ui_path_to_utf8(de.path().filename());
        if (!name.empty() && (is_dir || is_reg)) {
            Y2KBoxBrowserEntry item;
            item.path = de.path();
            item.name_utf8 = std::move(name);
            item.is_directory = is_dir;
            item.is_regular_file = is_reg;
            entries.push_back(std::move(item));
        }

        std::error_code inc_ec;
        it.increment(inc_ec);
        if (inc_ec) {
            break;
        }
    }

    std::sort(entries.begin(), entries.end(),
              [](const Y2KBoxBrowserEntry &a, const Y2KBoxBrowserEntry &b) {
                  if (a.is_directory != b.is_directory) {
                      return a.is_directory;
                  }
                  return g_ascii_strcasecmp(a.name_utf8.c_str(),
                                            b.name_utf8.c_str()) < 0;
              });
    return entries;
}

static bool y2kbox_ui_drive_matches_directory(const std::string &drive,
                                              const std::string &directory)
{
    if (drive.size() < 2 || directory.size() < 2) {
        return false;
    }
    return std::toupper(static_cast<unsigned char>(drive[0])) ==
           std::toupper(static_cast<unsigned char>(directory[0])) &&
           directory[1] == ':';
}

void y2kbox_ui_render_browser_nav(const char *id_suffix,
                                  std::string &directory,
                                  std::string &error,
                                  Y2KBoxBrowserNavState &nav_state)
{
    if (!nav_state.initialized || nav_state.synced_directory != directory) {
        std::snprintf(nav_state.input_buf, sizeof(nav_state.input_buf), "%s",
                      directory.c_str());
        nav_state.synced_directory = directory;
        nav_state.initialized = true;
    }

    std::string input_id = std::string("##PathInput_") + id_suffix;
    std::string go_id = std::string("Go##PathGo_") + id_suffix;
    std::string up_id = std::string("Up##") + id_suffix;

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Path:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(430.0f);
    bool submit = ImGui::InputTextWithHint(
        input_id.c_str(),
        directory.empty() ? "Type a path (e.g. C:\\ISOs) or select a drive"
                          : "Type or paste a folder path",
        nav_state.input_buf, sizeof(nav_state.input_buf),
        ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button(go_id.c_str()) || submit) {
        if (y2kbox_ui_navigate_to_input(nav_state.input_buf, directory, error)) {
            std::snprintf(nav_state.input_buf, sizeof(nav_state.input_buf),
                          "%s", directory.c_str());
            nav_state.synced_directory = directory;
        }
    }

    std::vector<std::string> drives = y2kbox_ui_list_host_drives();
    if (!drives.empty()) {
        float max_x = ImGui::GetCursorScreenPos().x +
                      ImGui::GetContentRegionAvail().x;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Drives:");
        for (size_t i = 0; i < drives.size(); i++) {
            const std::string &drive = drives[i];
            std::string btn_label = drive + "##Drive_" + id_suffix + "_" + drive;
            float btn_w = ImGui::CalcTextSize(drive.c_str()).x +
                          ImGui::GetStyle().FramePadding.x * 2.0f;
            if (i == 0 ||
                ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x +
                    btn_w <= max_x) {
                ImGui::SameLine();
            }
            bool active = y2kbox_ui_drive_matches_directory(drive, directory);
            if (active) {
                ImGui::PushStyleColor(ImGuiCol_Button,
                                      ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            }
            if (ImGui::Button(btn_label.c_str())) {
                directory = drive;
                error.clear();
            }
            if (active) {
                ImGui::PopStyleColor();
            }
        }
    }

    bool can_go_up = !directory.empty();
#ifndef _WIN32
    if (can_go_up) {
        std::string norm = y2kbox_ui_normalize_directory_path(directory);
        std::filesystem::path cur = y2kbox_ui_path_from_utf8(norm);
        can_go_up = (cur.parent_path() != cur);
    }
#endif
    ImGui::BeginDisabled(!can_go_up);
    if (ImGui::Button(up_id.c_str())) {
        if (y2kbox_ui_navigate_up(directory)) {
            error.clear();
        }
    }
    ImGui::EndDisabled();
}

bool y2kbox_ui_render_host_drives_list(std::string &directory,
                                       std::string &error)
{
    if (!directory.empty()) {
        return false;
    }

    std::vector<std::string> drives = y2kbox_ui_list_host_drives();
    if (drives.empty()) {
        ImGui::TextDisabled("No accessible host drives found.");
        return true;
    }

    for (const std::string &drive : drives) {
        std::string label = "[DRIVE] " + drive;
        if (ImGui::Selectable(label.c_str())) {
            directory = drive;
            error.clear();
        }
    }
    return true;
}
