/*
 * Portable Y2KBox frontend preferences.
 *
 * The preferences file lives beside the executable so the application can
 * be moved as a self-contained folder.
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

char *y2kbox_preferences_get_hdd_image(void)
{
    char *filename = y2kbox_preferences_filename();
    GKeyFile *key_file;
    char *path = NULL;

    if (!filename) {
        return NULL;
    }

    key_file = g_key_file_new();
    if (g_key_file_load_from_file(key_file, filename, G_KEY_FILE_NONE, NULL)) {
        path = g_key_file_get_string(key_file, "System", "HDDImage", NULL);
    }
    g_key_file_unref(key_file);
    g_free(filename);
    return path;
}

bool y2kbox_preferences_set_hdd_image(const char *path)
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
    if (path && path[0]) {
        g_key_file_set_string(key_file, "System", "HDDImage", path);
    } else {
        g_key_file_remove_key(key_file, "System", "HDDImage", NULL);
    }

    data = g_key_file_to_data(key_file, &length, NULL);
    success = data && g_file_set_contents(filename, data, length, NULL);

    g_free(data);
    g_key_file_unref(key_file);
    g_free(filename);
    return success;
}
