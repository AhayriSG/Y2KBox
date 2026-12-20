/*
 * Y2KBox shared host file/directory browser helpers.
 */

#ifndef Y2KBOX_UI_BROWSER_H
#define Y2KBOX_UI_BROWSER_H

#include <filesystem>
#include <string>
#include <vector>

struct Y2KBoxBrowserNavState {
    std::string synced_directory;
    char input_buf[4096] = {};
    bool initialized = false;
};

struct Y2KBoxBrowserEntry {
    std::filesystem::path path;
    std::string name_utf8;
    bool is_directory = false;
    bool is_regular_file = false;
};

/* Convert between UTF-8 strings (ImGui/GLib/QEMU) and std::filesystem::path. */
std::filesystem::path y2kbox_ui_path_from_utf8(const std::string &utf8);
std::string y2kbox_ui_path_to_utf8(const std::filesystem::path &path);

/*
 * Normalize a host directory path (trimming whitespace/quotes, expanding bare
 * Windows drive letters like "C:" to "C:\\", resolving relative paths, and
 * stripping non-root trailing directory separators).
 */
std::string y2kbox_ui_normalize_directory_path(const std::string &raw_path);

/*
 * Choose a normalized starting directory for a host browser: preferred (if it
 * exists as a directory), then executable base path, then current directory,
 * then host root / first drive.
 */
std::string y2kbox_ui_initial_browser_directory(const char *preferred);

/* Return parent directory of an existing file/path if accessible, else "". */
std::string y2kbox_ui_parent_directory_if_exists(const std::string &path_utf8);

/* Return available host drive roots on Windows (e.g. "C:\\", "D:\\"); empty on POSIX. */
std::vector<std::string> y2kbox_ui_list_host_drives(void);

/*
 * Move one level up from directory. On Windows, moving up from a drive root
 * (e.g. "D:\\") sets directory to "" (the virtual Drives listing).
 * Returns true if directory changed.
 */
bool y2kbox_ui_navigate_up(std::string &directory);

/*
 * Try to navigate directory to a user-entered path (accepting either a folder
 * or a file path, in which case its parent folder is opened).
 */
bool y2kbox_ui_navigate_to_input(const std::string &input,
                                 std::string &directory,
                                 std::string &error);

/*
 * List entries in directory (sorted directories first, then regular files,
 * case-insensitively). Skips permission-denied entries instead of aborting.
 * Sets unreadable=true only if opening the directory itself failed.
 */
std::vector<Y2KBoxBrowserEntry> y2kbox_ui_list_directory_entries(
    const std::string &directory, bool &unreadable);

/*
 * Render the shared Path input bar, Windows Drives quick-switch buttons (when
 * applicable), and the Up button. Leaves the Up button as the last item so
 * callers can immediately ImGui::SameLine() dialog-specific toolbar buttons.
 */
void y2kbox_ui_render_browser_nav(const char *id_suffix,
                                  std::string &directory,
                                  std::string &error,
                                  Y2KBoxBrowserNavState &nav_state);

/*
 * Render selectable "[DRIVE] X:\\" entries when directory is empty on Windows.
 * Returns true if the virtual drives list was rendered.
 */
bool y2kbox_ui_render_host_drives_list(std::string &directory,
                                       std::string &error);

#endif /* Y2KBOX_UI_BROWSER_H */
