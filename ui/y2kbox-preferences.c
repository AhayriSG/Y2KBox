/*
 * Portable Y2KBox frontend preferences.
 *
 * Paths inside the executable folder are stored relative to it; external
 * paths remain absolute so moving the complete application folder is safe.
 */
#include "qemu/osdep.h"
#include "ui/y2kbox-preferences.h"
#include <SDL.h>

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
        if (base_path) {
            char *base_canonical = g_canonicalize_filename(base_path, NULL);
            gsize base_length = strlen(base_canonical);
#ifdef G_OS_WIN32
            bool inside_base = g_ascii_strncasecmp(canonical, base_canonical,
                                                    base_length) == 0;
#else
            bool inside_base = strncmp(canonical, base_canonical,
                                       base_length) == 0;
#endif
            if (inside_base &&
                (canonical[base_length] == '\0' ||
                 canonical[base_length] == G_DIR_SEPARATOR)) {
                const char *relative = canonical + base_length;
                if (*relative == G_DIR_SEPARATOR) {
                    relative++;
                }
                stored = g_strdup(relative);
            }
            g_free(base_canonical);
        }
        if (!stored) {
            stored = g_strdup(canonical);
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

int y2kbox_preferences_get_diagnostic_mode(void)
{
    char *filename = y2kbox_preferences_filename();
    GKeyFile *key_file;
    int mode = 0;
    if (!filename) {
        return mode;
    }
    key_file = g_key_file_new();
    if (g_key_file_load_from_file(key_file, filename, G_KEY_FILE_NONE, NULL)) {
        mode = g_key_file_get_integer(key_file, "System", "DiagnosticLogging", NULL);
    }
    g_key_file_unref(key_file);
    g_free(filename);
    if (mode < 0 || mode > 2) {
        mode = 0;
    }
    return mode;
}

bool y2kbox_preferences_set_diagnostic_mode(int mode)
{
    char *filename;
    GKeyFile *key_file;
    char *data;
    gsize length;
    bool success;
    if (mode < 0 || mode > 2) {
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
