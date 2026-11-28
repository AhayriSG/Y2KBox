#ifndef SDL2_CONTROL_H
#define SDL2_CONTROL_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Frontend controls for the primary SDL display window. */
void sdl2_toggle_fullscreen(void);
bool sdl2_is_fullscreen(void);

#ifdef __cplusplus
}
#endif

#endif /* SDL2_CONTROL_H */
