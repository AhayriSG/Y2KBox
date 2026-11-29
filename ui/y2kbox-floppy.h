#ifndef Y2KBOX_FLOPPY_H
#define Y2KBOX_FLOPPY_H
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
bool y2kbox_floppy_mount_image(const char *filename, char **error_message);
bool y2kbox_floppy_eject(char **error_message);
#ifdef __cplusplus
}
#endif
#endif
