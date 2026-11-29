/*
 * Y2KBox CD-ROM QMP helpers.
 */

#include "qemu/osdep.h"
#include "ui/y2kbox-cdrom.h"
#include "hw/ide/cdrom-cue.h"
#include "qapi/error.h"
#include "qapi/qapi-commands-block.h"

bool y2kbox_cdrom_mount_image(const char *filename, char **error_message)
{
    Error *error = NULL;
    bool is_cue = cdrom_cue_filename_is_cue(filename);

    /*
     * Pre-validate CUE sheets before QMP ejects the currently mounted disc so
     * malformed CUE files or missing BIN targets fail without disturbing an
     * already inserted medium.
     */
    if (is_cue) {
        CdromCueImage *probe = cdrom_cue_open(filename, &error);
        if (!probe) {
            *error_message = g_strdup(error ? error_get_pretty(error)
                                            : "Unable to parse CUE disc image.");
            error_free(error);
            return false;
        }
        cdrom_cue_close(probe);
    }

    qmp_blockdev_change_medium("cdrom", NULL, filename,
                               is_cue ? "raw" : NULL, true, false, false,
                               BLOCKDEV_CHANGE_READ_ONLY_MODE_RETAIN, &error);
    if (error) {
        *error_message = g_strdup(error_get_pretty(error));
        error_free(error);
        return false;
    }

    *error_message = NULL;
    return true;
}

bool y2kbox_cdrom_eject(char **error_message)
{
    Error *error = NULL;

    qmp_eject("cdrom", NULL, false, false, &error);
    if (error) {
        *error_message = g_strdup(error_get_pretty(error));
        error_free(error);
        return false;
    }

    *error_message = NULL;
    return true;
}
