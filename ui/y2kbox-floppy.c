/*
 * Y2KBox floppy-drive QMP helpers.
 */
#include "qemu/osdep.h"
#include "ui/y2kbox-floppy.h"
#include "qapi/error.h"
#include "qapi/qapi-commands-block.h"
#include "system/block-backend.h"

bool y2kbox_floppy_mount_image_on(const char *device, const char *filename,
                                  char **error_message)
{
    Error *error = NULL;
    qmp_blockdev_change_medium(device, NULL, filename, NULL, false, false,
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

bool y2kbox_floppy_eject_on(const char *device, char **error_message)
{
    Error *error = NULL;
    qmp_eject(device, NULL, false, false, &error);
    if (error) {
        *error_message = g_strdup(error_get_pretty(error));
        error_free(error);
        return false;
    }
    *error_message = NULL;
    return true;
}

bool y2kbox_floppy_drive_exists(const char *device)
{
    return blk_by_name(device) != NULL;
}

bool y2kbox_floppy_mount_image(const char *filename, char **error_message)
{
    return y2kbox_floppy_mount_image_on(Y2KBOX_FLOPPY_A_DEVICE, filename,
                                        error_message);
}

bool y2kbox_floppy_eject(char **error_message)
{
    return y2kbox_floppy_eject_on(Y2KBOX_FLOPPY_A_DEVICE, error_message);
}
