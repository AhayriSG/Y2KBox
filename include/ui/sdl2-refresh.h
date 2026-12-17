/*
 * SDL2 display refresh-interval policy helpers.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef QEMU_UI_SDL2_REFRESH_H
#define QEMU_UI_SDL2_REFRESH_H

#include <stdbool.h>
#include <stdint.h>

#define SDL2_REFRESH_INTERVAL_BUSY    10
#define SDL2_REFRESH_INTERVAL_DISPLAY 16
#define SDL2_DISPLAY_IDLE_COUNT       10

/*
 * Compute the next SDL2 DisplayChangeListener refresh interval in milliseconds.
 *
 * Host keyboard/mouse input uses SDL2_REFRESH_INTERVAL_BUSY (10 ms) for low
 * input latency, then relaxes after max_idle_count idle ticks. While the guest
 * is actively updating the display (even with no mouse/keyboard input), stay
 * at SDL2_REFRESH_INTERVAL_DISPLAY (16 ms, ~62.5 Hz) with a grace window of
 * SDL2_DISPLAY_IDLE_COUNT ticks (~160 ms) so 25-60 FPS workloads do not drop
 * to the 30 ms (33.3 Hz) static-desktop interval or jump 3x on mouse motion.
 * Once both input and display updates are idle, relax to default_interval.
 */
static inline uint64_t sdl2_refresh_update_interval(
    int *idle_counter, int max_idle_count,
    int *display_idle_counter,
    bool input_idle, bool display_active,
    uint64_t default_interval)
{
    uint64_t steady_interval;

    if (display_active) {
        *display_idle_counter = 0;
    } else if (*display_idle_counter < SDL2_DISPLAY_IDLE_COUNT) {
        (*display_idle_counter)++;
    }

    steady_interval = *display_idle_counter < SDL2_DISPLAY_IDLE_COUNT
                          ? SDL2_REFRESH_INTERVAL_DISPLAY
                          : default_interval;

    if (input_idle) {
        if (*idle_counter < max_idle_count) {
            (*idle_counter)++;
            if (*idle_counter < max_idle_count) {
                return SDL2_REFRESH_INTERVAL_BUSY;
            }
        }
        return steady_interval;
    }

    *idle_counter = 0;
    return SDL2_REFRESH_INTERVAL_BUSY;
}

#endif /* QEMU_UI_SDL2_REFRESH_H */
