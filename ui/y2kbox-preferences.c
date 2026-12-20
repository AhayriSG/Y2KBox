/*
 * Portable Y2KBox frontend preferences.
 *
 * Paths inside the executable folder are stored relative to it; external
 * paths remain absolute so moving the complete application folder is safe.
 */
#include "qemu/osdep.h"
#include "ui/y2kbox-preferences.h"
#include "ui/y2kbox-diagnostics.h"
#include <SDL.h>
#include <gio/gio.h>
#include <glib/gstdio.h>

static int y2kbox_diagnostic_mode_override = -1;
static bool y2kbox_start_fullscreen_override_set;
static bool y2kbox_start_fullscreen_override;

static int y2kbox_preferences_normalize_diagnostic_mode(int mode)
{
    if (mode == Y2KBOX_DIAGNOSTIC_CDVD_ATAPI) {
        return Y2KBOX_DIAGNOSTIC_CDVD_ATAPI;
    }
    /*
     * Legacy Off (0), Simple (1), Full (2), and invalid values migrate to the
     * unified Detailed diagnostic mode.
     */
    return Y2KBOX_DIAGNOSTIC_DETAILED;
}

void y2kbox_preferences_set_diagnostic_mode_override(int mode)
{
    if (mode >= Y2KBOX_DIAGNOSTIC_DETAILED &&
        mode <= Y2KBOX_DIAGNOSTIC_CDVD_ATAPI) {
        y2kbox_diagnostic_mode_override =
            y2kbox_preferences_normalize_diagnostic_mode(mode);
    }
}

void y2kbox_preferences_set_start_fullscreen_override(bool enabled)
{
    y2kbox_start_fullscreen_override_set = true;
    y2kbox_start_fullscreen_override = enabled;
}

static char *y2kbox_preferences_filename(void)
{
    char *base_path = SDL_GetBasePath();
    char *filename;
    if (!base_path) {
        return NULL;
    }
    filename = g_build_filename(base_path, "preferences.ini", NULL);
    SDL_free(base_path);
    return filename;
}

static char *y2kbox_preferences_resolve_path(const char *key)
{
    char *filename = y2kbox_preferences_filename();
    GKeyFile *key_file;
    char *stored = NULL;
    char *resolved = NULL;
    if (!filename) {
        return NULL;
    }
    key_file = g_key_file_new();
    if (g_key_file_load_from_file(key_file, filename, G_KEY_FILE_NONE, NULL)) {
        stored = g_key_file_get_string(key_file, "System", key, NULL);
    }
    g_key_file_unref(key_file);
    g_free(filename);
    if (!stored || !stored[0]) {
        g_free(stored);
        return NULL;
    }
    if (g_path_is_absolute(stored)) {
        resolved = g_canonicalize_filename(stored, NULL);
    } else {
        char *base_path = SDL_GetBasePath();
        resolved = base_path ? g_canonicalize_filename(stored, base_path) :
                               g_strdup(stored);
        SDL_free(base_path);
    }
    g_free(stored);
    return resolved;
}

static bool y2kbox_preferences_set_path(const char *key, const char *path)
{
    char *filename = y2kbox_preferences_filename();
    char *base_path = NULL, *canonical = NULL, *stored = NULL;
    GKeyFile *key_file;
    char *data;
    gsize length;
    bool success;
    if (!filename) {
        return false;
    }
    if (path && path[0]) {
        base_path = SDL_GetBasePath();
        canonical = g_canonicalize_filename(path, base_path);
        /* Default to the absolute path; replace it only if the image is
         * inside the executable directory and a relative path is available. */
        stored = g_strdup(canonical);
        if (base_path) {
            GFile *base_file = g_file_new_for_path(base_path);
            GFile *image_file = g_file_new_for_path(canonical);
            char *relative = g_file_get_relative_path(base_file, image_file);
            if (relative) {
                g_free(stored);
                stored = relative;
            }
            g_object_unref(base_file);
            g_object_unref(image_file);
        }
    }
    key_file = g_key_file_new();
    g_key_file_load_from_file(key_file, filename, G_KEY_FILE_KEEP_COMMENTS, NULL);
    if (stored && stored[0]) {
        g_key_file_set_string(key_file, "System", key, stored);
    } else {
        g_key_file_remove_key(key_file, "System", key, NULL);
    }
    data = g_key_file_to_data(key_file, &length, NULL);
    success = data && g_file_set_contents(filename, data, length, NULL);
    g_free(data);
    g_key_file_unref(key_file);
    g_free(base_path);
    g_free(canonical);
    g_free(stored);
    g_free(filename);
    return success;
}

char *y2kbox_preferences_get_hdd_image(void)
{
    return y2kbox_preferences_resolve_path("HDDImage");
}
bool y2kbox_preferences_set_hdd_image(const char *path)
{
    return y2kbox_preferences_set_path("HDDImage", path);
}
char *y2kbox_preferences_get_floppy_image(void)
{
    return y2kbox_preferences_resolve_path("FloppyImage");
}
bool y2kbox_preferences_set_floppy_image(const char *path)
{
    return y2kbox_preferences_set_path("FloppyImage", path);
}
/* Missing keys read as false, so older preferences.ini files load cleanly. */
static bool y2kbox_preferences_get_system_bool(const char *key)
{
    char *filename = y2kbox_preferences_filename();
    GKeyFile *key_file;
    bool value = false;

    if (!filename) {
        return false;
    }
    key_file = g_key_file_new();
    if (g_key_file_load_from_file(key_file, filename, G_KEY_FILE_NONE, NULL)) {
        value = g_key_file_get_boolean(key_file, "System", key, NULL);
    }
    g_key_file_unref(key_file);
    g_free(filename);
    return value;
}

static bool y2kbox_preferences_set_system_bool(const char *key, bool value)
{
    char *filename = y2kbox_preferences_filename();
    GKeyFile *key_file;
    char *data;
    gsize length;
    bool success;

    if (!filename) {
        return false;
    }
    key_file = g_key_file_new();
    g_key_file_load_from_file(key_file, filename, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_boolean(key_file, "System", key, value);
    data = g_key_file_to_data(key_file, &length, NULL);
    success = data && g_file_set_contents(filename, data, length, NULL);
    g_free(data);
    g_key_file_unref(key_file);
    g_free(filename);
    return success;
}

bool y2kbox_preferences_get_hdd2_enabled(void)
{
    return y2kbox_preferences_get_system_bool("HDD2Enabled");
}
bool y2kbox_preferences_set_hdd2_enabled(bool enabled)
{
    return y2kbox_preferences_set_system_bool("HDD2Enabled", enabled);
}
char *y2kbox_preferences_get_hdd2_image(void)
{
    return y2kbox_preferences_resolve_path("HDD2Image");
}
bool y2kbox_preferences_set_hdd2_image(const char *path)
{
    return y2kbox_preferences_set_path("HDD2Image", path);
}
bool y2kbox_preferences_get_floppy2_enabled(void)
{
    return y2kbox_preferences_get_system_bool("Floppy2Enabled");
}
bool y2kbox_preferences_set_floppy2_enabled(bool enabled)
{
    return y2kbox_preferences_set_system_bool("Floppy2Enabled", enabled);
}
char *y2kbox_preferences_get_floppy2_image(void)
{
    return y2kbox_preferences_resolve_path("Floppy2Image");
}
bool y2kbox_preferences_set_floppy2_image(const char *path)
{
    return y2kbox_preferences_set_path("Floppy2Image", path);
}

static bool y2kbox_preferences_same_file(const char *a, const char *b)
{
    char *canonical_a = g_canonicalize_filename(a, NULL);
    char *canonical_b = g_canonicalize_filename(b, NULL);
    bool same;

#ifdef _WIN32
    same = g_ascii_strcasecmp(canonical_a, canonical_b) == 0;
#else
    same = strcmp(canonical_a, canonical_b) == 0;
    if (!same) {
        /* Catch hard links and symlinks that resolve to the same file. */
        GStatBuf stat_a, stat_b;
        same = g_stat(a, &stat_a) == 0 && g_stat(b, &stat_b) == 0 &&
               stat_a.st_dev == stat_b.st_dev &&
               stat_a.st_ino == stat_b.st_ino;
    }
#endif
    g_free(canonical_a);
    g_free(canonical_b);
    return same;
}

Y2KBoxSecondaryImageStatus
y2kbox_preferences_check_secondary_image(const char *primary,
                                         const char *secondary)
{
    if (!secondary || !secondary[0]) {
        return Y2KBOX_SECONDARY_IMAGE_NO_PATH;
    }
    if (!g_file_test(secondary, G_FILE_TEST_IS_REGULAR)) {
        return Y2KBOX_SECONDARY_IMAGE_MISSING;
    }
    if (primary && primary[0] && y2kbox_preferences_same_file(primary, secondary)) {
        return Y2KBOX_SECONDARY_IMAGE_SAME_AS_PRIMARY;
    }
    return Y2KBOX_SECONDARY_IMAGE_OK;
}

char *y2kbox_preferences_get_cdrom_image(void)
{
    return y2kbox_preferences_resolve_path("CDROMImage");
}
bool y2kbox_preferences_set_cdrom_image(const char *path)
{
    return y2kbox_preferences_set_path("CDROMImage", path);
}

char *y2kbox_preferences_get_cdrom_favorite_directory(void)
{
    return y2kbox_preferences_resolve_path("CDROMFavoriteDirectory");
}
bool y2kbox_preferences_set_cdrom_favorite_directory(const char *path)
{
    return y2kbox_preferences_set_path("CDROMFavoriteDirectory", path);
}
char *y2kbox_preferences_get_host_transfer_directory(void)
{
    return y2kbox_preferences_resolve_path("HostTransferDirectory");
}
bool y2kbox_preferences_set_host_transfer_directory(const char *path)
{
    return y2kbox_preferences_set_path("HostTransferDirectory", path);
}

int y2kbox_preferences_get_host_transfer_mode(void)
{
    char *filename = y2kbox_preferences_filename();
    GKeyFile *key_file;
    int mode = Y2KBOX_HOST_TRANSFER_OFF;

    if (!filename) {
        return mode;
    }
    key_file = g_key_file_new();
    if (g_key_file_load_from_file(key_file, filename, G_KEY_FILE_NONE, NULL)) {
        if (g_key_file_has_key(key_file, "System", "HostTransferMode", NULL)) {
            GError *err = NULL;
            int raw = g_key_file_get_integer(key_file, "System",
                                             "HostTransferMode", &err);
            if (!err && raw >= Y2KBOX_HOST_TRANSFER_OFF &&
                raw <= Y2KBOX_HOST_TRANSFER_READ_WRITE) {
                mode = raw;
            }
            g_clear_error(&err);
        } else if (g_key_file_has_key(key_file, "System",
                                      "HostTransferEnabled", NULL)) {
            /* Legacy boolean preference enabled writable host-guest transfer. */
            bool legacy_enabled = g_key_file_get_boolean(
                key_file, "System", "HostTransferEnabled", NULL);
            mode = legacy_enabled ? Y2KBOX_HOST_TRANSFER_READ_WRITE
                                  : Y2KBOX_HOST_TRANSFER_OFF;
        }
    }
    g_key_file_unref(key_file);
    g_free(filename);
    return mode;
}

bool y2kbox_preferences_set_host_transfer_mode(int mode)
{
    char *filename;
    GKeyFile *key_file;
    char *data;
    gsize length;
    bool success;

    if (mode < Y2KBOX_HOST_TRANSFER_OFF ||
        mode > Y2KBOX_HOST_TRANSFER_READ_WRITE) {
        return false;
    }
    filename = y2kbox_preferences_filename();
    if (!filename) {
        return false;
    }
    key_file = g_key_file_new();
    g_key_file_load_from_file(key_file, filename, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_integer(key_file, "System", "HostTransferMode", mode);
    g_key_file_remove_key(key_file, "System", "HostTransferEnabled", NULL);
    data = g_key_file_to_data(key_file, &length, NULL);
    success = data && g_file_set_contents(filename, data, length, NULL);
    g_free(data);
    g_key_file_unref(key_file);
    g_free(filename);
    return success;
}

char *y2kbox_preferences_get_floppy_favorite_directory(void)
{
    return y2kbox_preferences_resolve_path("FloppyFavoriteDirectory");
}
bool y2kbox_preferences_set_floppy_favorite_directory(const char *path)
{
    return y2kbox_preferences_set_path("FloppyFavoriteDirectory", path);
}

int y2kbox_preferences_get_boot_priority(void)
{
    char *filename = y2kbox_preferences_filename();
    GKeyFile *key_file;
    int priority = Y2KBOX_BOOT_PRIORITY_HDD_CDROM_FLOPPY;

    if (!filename) {
        return priority;
    }
    key_file = g_key_file_new();
    if (g_key_file_load_from_file(key_file, filename, G_KEY_FILE_NONE, NULL)) {
        priority = g_key_file_get_integer(key_file, "System",
                                          "BootPriority", NULL);
    }
    g_key_file_unref(key_file);
    g_free(filename);

    if (priority < Y2KBOX_BOOT_PRIORITY_HDD_CDROM_FLOPPY ||
        priority > Y2KBOX_BOOT_PRIORITY_FLOPPY_CDROM_HDD) {
        priority = Y2KBOX_BOOT_PRIORITY_HDD_CDROM_FLOPPY;
    }
    return priority;
}

bool y2kbox_preferences_set_boot_priority(int priority)
{
    char *filename;
    GKeyFile *key_file;
    char *data;
    gsize length;
    bool success;

    if (priority < Y2KBOX_BOOT_PRIORITY_HDD_CDROM_FLOPPY ||
        priority > Y2KBOX_BOOT_PRIORITY_FLOPPY_CDROM_HDD) {
        return false;
    }
    filename = y2kbox_preferences_filename();
    if (!filename) {
        return false;
    }
    key_file = g_key_file_new();
    g_key_file_load_from_file(key_file, filename, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_integer(key_file, "System", "BootPriority", priority);
    data = g_key_file_to_data(key_file, &length, NULL);
    success = data && g_file_set_contents(filename, data, length, NULL);
    g_free(data);
    g_key_file_unref(key_file);
    g_free(filename);
    return success;
}

int y2kbox_preferences_get_diagnostic_mode(void)
{
    char *filename;
    GKeyFile *key_file;
    int mode = Y2KBOX_DIAGNOSTIC_DETAILED;

    if (y2kbox_diagnostic_mode_override >= Y2KBOX_DIAGNOSTIC_DETAILED &&
        y2kbox_diagnostic_mode_override <= Y2KBOX_DIAGNOSTIC_CDVD_ATAPI) {
        return y2kbox_preferences_normalize_diagnostic_mode(
            y2kbox_diagnostic_mode_override);
    }
    filename = y2kbox_preferences_filename();
    if (!filename) {
        return mode;
    }
    key_file = g_key_file_new();
    if (g_key_file_load_from_file(key_file, filename, G_KEY_FILE_NONE, NULL)) {
        mode = g_key_file_get_integer(key_file, "System", "DiagnosticLogging", NULL);
    }
    g_key_file_unref(key_file);
    g_free(filename);
    return y2kbox_preferences_normalize_diagnostic_mode(mode);
}

bool y2kbox_preferences_set_diagnostic_mode(int mode)
{
    char *filename;
    GKeyFile *key_file;
    char *data;
    gsize length;
    bool success;
    if (mode != Y2KBOX_DIAGNOSTIC_DETAILED &&
        mode != Y2KBOX_DIAGNOSTIC_CDVD_ATAPI) {
        return false;
    }
    filename = y2kbox_preferences_filename();
    if (!filename) {
        return false;
    }
    key_file = g_key_file_new();
    g_key_file_load_from_file(key_file, filename, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_integer(key_file, "System", "DiagnosticLogging", mode);
    data = g_key_file_to_data(key_file, &length, NULL);
    success = data && g_file_set_contents(filename, data, length, NULL);
    g_free(data);
    g_key_file_unref(key_file);
    g_free(filename);
    return success;
}

bool y2kbox_preferences_get_hide_usage_guide(void)
{
    char *filename = y2kbox_preferences_filename();
    GKeyFile *key_file;
    bool hide = false;
    if (!filename) {
        return hide;
    }
    key_file = g_key_file_new();
    if (g_key_file_load_from_file(key_file, filename, G_KEY_FILE_NONE, NULL)) {
        hide = g_key_file_get_boolean(key_file, "General",
                                      "HideUsageGuide", NULL);
    }
    g_key_file_unref(key_file);
    g_free(filename);
    return hide;
}

bool y2kbox_preferences_set_hide_usage_guide(bool hide)
{
    char *filename = y2kbox_preferences_filename();
    GKeyFile *key_file;
    char *data;
    gsize length;
    bool success;
    if (!filename) {
        return false;
    }
    key_file = g_key_file_new();
    g_key_file_load_from_file(key_file, filename, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_boolean(key_file, "General", "HideUsageGuide", hide);
    data = g_key_file_to_data(key_file, &length, NULL);
    success = data && g_file_set_contents(filename, data, length, NULL);
    g_free(data);
    g_key_file_unref(key_file);
    g_free(filename);
    return success;
}

bool y2kbox_preferences_get_start_fullscreen(void)
{
    char *filename;
    GKeyFile *key_file;
    bool enabled = false;

    if (y2kbox_start_fullscreen_override_set) {
        return y2kbox_start_fullscreen_override;
    }
    filename = y2kbox_preferences_filename();
    if (!filename) {
        return enabled;
    }
    key_file = g_key_file_new();
    if (g_key_file_load_from_file(key_file, filename, G_KEY_FILE_NONE, NULL)) {
        enabled = g_key_file_get_boolean(key_file, "Display",
                                         "StartFullscreen", NULL);
    }
    g_key_file_unref(key_file);
    g_free(filename);
    return enabled;
}

bool y2kbox_preferences_set_start_fullscreen(bool enabled)
{
    char *filename = y2kbox_preferences_filename();
    GKeyFile *key_file;
    char *data;
    gsize length;
    bool success;
    if (!filename) {
        return false;
    }
    key_file = g_key_file_new();
    g_key_file_load_from_file(key_file, filename, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_boolean(key_file, "Display", "StartFullscreen", enabled);
    data = g_key_file_to_data(key_file, &length, NULL);
    success = data && g_file_set_contents(filename, data, length, NULL);
    g_free(data);
    g_key_file_unref(key_file);
    g_free(filename);
    return success;
}

static int y2kbox_preferences_normalize_gpu_identity(int profile)
{
    if (profile == Y2KBOX_GPU_IDENTITY_NATIVE) {
        return Y2KBOX_GPU_IDENTITY_NATIVE;
    }
    /*
     * Legacy value 1 (retired ATI Radeon X1300) and invalid values migrate to
     * the default NVIDIA GeForce 6800 GT preset.
     */
    return Y2KBOX_GPU_IDENTITY_NVIDIA_6800GT;
}

int y2kbox_preferences_get_gpu_identity(void)
{
    char *filename = y2kbox_preferences_filename();
    GKeyFile *key_file;
    int profile = Y2KBOX_GPU_IDENTITY_NVIDIA_6800GT;

    if (!filename) {
        return profile;
    }
    key_file = g_key_file_new();
    if (g_key_file_load_from_file(key_file, filename, G_KEY_FILE_NONE, NULL) &&
        g_key_file_has_key(key_file, "Display", "GPUIdentity", NULL)) {
        GError *err = NULL;
        int raw = g_key_file_get_integer(key_file, "Display",
                                         "GPUIdentity", &err);
        if (!err) {
            profile = raw;
        }
        g_clear_error(&err);
    }
    g_key_file_unref(key_file);
    g_free(filename);

    return y2kbox_preferences_normalize_gpu_identity(profile);
}

bool y2kbox_preferences_set_gpu_identity(int profile)
{
    char *filename;
    GKeyFile *key_file;
    char *data;
    gsize length;
    bool success;

    if (profile != Y2KBOX_GPU_IDENTITY_NVIDIA_6800GT &&
        profile != Y2KBOX_GPU_IDENTITY_NATIVE) {
        return false;
    }
    filename = y2kbox_preferences_filename();
    if (!filename) {
        return false;
    }
    key_file = g_key_file_new();
    g_key_file_load_from_file(key_file, filename, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_integer(key_file, "Display", "GPUIdentity", profile);
    data = g_key_file_to_data(key_file, &length, NULL);
    success = data && g_file_set_contents(filename, data, length, NULL);
    g_free(data);
    g_key_file_unref(key_file);
    g_free(filename);
    return success;
}

const char *y2kbox_preferences_gpu_identity_key(int profile)
{
    if (profile == Y2KBOX_GPU_IDENTITY_NATIVE) {
        return "native";
    }
    return "nvidia-6800gt";
}
