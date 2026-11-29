/*
 * Y2KBox CD-ROM QMP helpers.
 *
 * Keep generated QAPI headers in C: some generated field names are valid C
 * identifiers but reserved words in C++.
 */

#ifndef Y2KBOX_CDROM_H
#define Y2KBOX_CDROM_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool y2kbox_cdrom_mount_iso(const char *filename, char **error_message);
bool y2kbox_cdrom_eject(char **error_message);

#ifdef __cplusplus
}
#endif

#endif
