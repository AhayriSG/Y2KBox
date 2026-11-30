#ifndef Y2KBOX_PREFERENCES_H
#define Y2KBOX_PREFERENCES_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Returned string is allocated with g_malloc() and must be freed with g_free(). */
char *y2kbox_preferences_get_hdd_image(void);
bool y2kbox_preferences_set_hdd_image(const char *path);
char *y2kbox_preferences_get_floppy_image(void);
bool y2kbox_preferences_set_floppy_image(const char *path);
char *y2kbox_preferences_get_cdrom_image(void);
bool y2kbox_preferences_set_cdrom_image(const char *path);
int y2kbox_preferences_get_diagnostic_mode(void);
bool y2kbox_preferences_set_diagnostic_mode(int mode);
bool y2kbox_preferences_get_hide_usage_guide(void);
bool y2kbox_preferences_set_hide_usage_guide(bool hide);
bool y2kbox_preferences_get_start_fullscreen(void);
bool y2kbox_preferences_set_start_fullscreen(bool enabled);

#ifdef __cplusplus
}
#endif

#endif /* Y2KBOX_PREFERENCES_H */
