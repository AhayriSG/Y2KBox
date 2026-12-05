#ifndef Y2KBOX_DIAGNOSTICS_H
#define Y2KBOX_DIAGNOSTICS_H

#include <stdbool.h>
#include <stdio.h>

/* Values persisted in preferences.ini and shown in Settings -> System. */
#define Y2KBOX_DIAGNOSTIC_DETAILED 1
/* Legacy value 2 (formerly Full) migrates to Y2KBOX_DIAGNOSTIC_DETAILED. */
#define Y2KBOX_DIAGNOSTIC_CDVD_ATAPI 3

#ifdef __cplusplus
extern "C" {
#endif

bool y2kbox_sdl_set_diagnostic_mode(int mode);
bool y2kbox_sdl_diagnostic_capture_active(void);
void y2kbox_sdl_log_capture_message(const char *message);
bool y2kbox_sdl_full_capture_enabled(void);
void y2kbox_sdl_log_full_capture_message(char *message);

#ifdef __cplusplus
}
#endif

#endif /* Y2KBOX_DIAGNOSTICS_H */
