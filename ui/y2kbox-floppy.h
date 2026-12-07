#ifndef Y2KBOX_FLOPPY_H
#define Y2KBOX_FLOPPY_H
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/* -drive ids of the floppy units; these are also the QMP device names. */
#define Y2KBOX_FLOPPY_A_DEVICE "floppy"   /* drive A:, index=0 */
#define Y2KBOX_FLOPPY_B_DEVICE "floppy1"  /* drive B:, index=1 (second FD) */

/* Drive A: */
bool y2kbox_floppy_mount_image(const char *filename, char **error_message);
bool y2kbox_floppy_eject(char **error_message);

/* Any floppy unit, selected by one of the Y2KBOX_FLOPPY_*_DEVICE ids. */
bool y2kbox_floppy_mount_image_on(const char *device, const char *filename,
                                  char **error_message);
bool y2kbox_floppy_eject_on(const char *device, char **error_message);
/* True if the running machine has this floppy unit (B: only exists when the
 * second FD was turned on at launch). */
bool y2kbox_floppy_drive_exists(const char *device);

#ifdef __cplusplus
}
#endif
#endif
