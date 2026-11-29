/*
 * Y2KBox floppy-drive QMP helpers.
 */
#include "qemu/osdep.h"
#include "ui/y2kbox-floppy.h"
#include "qapi/error.h"
#include "qapi/qapi-commands-block.h"

bool y2kbox_floppy_mount_image(const char *filename, char **error_message)
{
    Error *error = NULL;
    qmp_blockdev_change_medium("floppy", NULL, filename, NULL, false, false,
                               false, BLOCKDEV_CHANGE_READ_ONLY_MODE_RETAIN,
                               &error);
    if (error) {
        *error_message = g_strdup(error_get_pretty(error));
        error_free(error);
        return false;
    }
    *error_message = NULL;
    return true;
}

bool y2kbox_floppy_eject(char **error_message)
{
    Error *error = NULL;
    qmp_eject("floppy", NULL, false, false, &error);
    if (error) {
        *error_message = g_strdup(error_get_pretty(error));
        error_free(error);
        return false;
    }
    *error_message = NULL;
    return true;
}
