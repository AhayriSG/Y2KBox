#ifndef Y2KBOX_DIAGNOSTICS_H
#define Y2KBOX_DIAGNOSTICS_H

#include <stdbool.h>
#include <stdio.h>

/* Values persisted in preferences.ini and shown in Settings -> System. */
#define Y2KBOX_DIAGNOSTIC_SIMPLE 1
#define Y2KBOX_DIAGNOSTIC_FULL 2

#ifdef __cplusplus
extern "C" {
#endif

bool y2kbox_sdl_set_diagnostic_mode(int mode);
bool y2kbox_sdl_diagnostic_capture_active(void);
void y2kbox_sdl_log_capture_message(const char *message);
bool y2kbox_sdl_full_capture_enabled(void);

#ifdef __cplusplus
}
#endif

/*
 * Keep format strings at the call site so the compiler can verify them.
 * Callers pass literal formats; formatting and I/O are skipped unless a
 * Full diagnostic capture is active.
 */
#define y2kbox_sdl_log_full_capture(...) do { \
    if (y2kbox_sdl_full_capture_enabled()) { \
        fprintf(stderr, __VA_ARGS__); \
        fputc('\\n', stderr); \
        fflush(stderr); \
    } \
} while (0)

#endif /* Y2KBOX_DIAGNOSTICS_H */
