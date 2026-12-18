/*
 * SDL2 display refresh-interval policy, main-thread deferred-operation
 * coalescing, resize-loop guard, and bounded event-poll helpers.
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
 * Bound per-refresh SDL_PollEvent() draining so high-frequency mouse motion or
 * host window-manager event storms cannot starve BQL or VMVGA FIFO execution.
 */
#define SDL2_MAX_EVENTS_PER_POLL      256

/*
 * Cap consecutive host-WM resize reassertions per guest surface size so a WM
 * or DPI clamp that refuses the exact guest dimensions cannot trigger an
 * infinite SDL_WINDOWEVENT_SIZE_CHANGED <-> SDL_SetWindowSize() feedback loop.
 */
#define SDL2_MAX_RESIZE_REASSERTS     2

/*
 * Pending SDL2 operations queued when a DisplayChangeListener or mouse-mode
 * callback runs on a non-SDL thread (such as a TCG vCPU thread holding BQL).
 * All SDL_Window / SDL_Renderer / SDL_Texture / SDL_Cursor / Dear ImGui calls
 * are strictly deferred to the SDL main thread to avoid Win32 HWND SendMessage
 * <-> BQL deadlocks and off-thread renderer corruption.
 */
typedef struct Sdl2DeferredState {
    bool pending_switch;
    bool pending_update;
    int update_x;
    int update_y;
    int update_w;
    int update_h;
    bool pending_cursor_define;
    bool pending_mouse_warp;
    int mouse_warp_x;
    int mouse_warp_y;
    bool mouse_warp_on;
    bool pending_mouse_mode;
    int last_resize_w;
    int last_resize_h;
    int resize_reassert_count;
} Sdl2DeferredState;

static inline void sdl2_deferred_reset(Sdl2DeferredState *st)
{
    st->pending_switch = false;
    st->pending_update = false;
    st->update_x = 0;
    st->update_y = 0;
    st->update_w = 0;
    st->update_h = 0;
    st->pending_cursor_define = false;
    st->pending_mouse_warp = false;
    st->mouse_warp_x = 0;
    st->mouse_warp_y = 0;
    st->mouse_warp_on = false;
    st->pending_mouse_mode = false;
    st->last_resize_w = 0;
    st->last_resize_h = 0;
    st->resize_reassert_count = 0;
}

static inline bool sdl2_deferred_has_pending(const Sdl2DeferredState *st)
{
    return st->pending_switch || st->pending_update ||
           st->pending_cursor_define || st->pending_mouse_warp ||
           st->pending_mouse_mode;
}

static inline void sdl2_deferred_queue_switch(Sdl2DeferredState *st)
{
    st->pending_switch = true;
    /* Any previously coalesced dirty rect belongs to the replaced surface. */
    st->pending_update = false;
    st->update_x = 0;
    st->update_y = 0;
    st->update_w = 0;
    st->update_h = 0;
}

static inline void sdl2_deferred_queue_update(
    Sdl2DeferredState *st, int x, int y, int w, int h)
{
    int x2;
    int y2;
    int cur_x2;
    int cur_y2;

    if (w <= 0 || h <= 0) {
        return;
    }
    if (st->pending_switch) {
        /* Full redraw will run when the pending surface switch executes. */
        return;
    }
    if (!st->pending_update) {
        st->pending_update = true;
        st->update_x = x;
        st->update_y = y;
        st->update_w = w;
        st->update_h = h;
        return;
    }

    x2 = x + w;
    y2 = y + h;
    cur_x2 = st->update_x + st->update_w;
    cur_y2 = st->update_y + st->update_h;

    if (x < st->update_x) {
        st->update_x = x;
    }
    if (y < st->update_y) {
        st->update_y = y;
    }
    if (x2 > cur_x2) {
        cur_x2 = x2;
    }
    if (y2 > cur_y2) {
        cur_y2 = y2;
    }
    st->update_w = cur_x2 - st->update_x;
    st->update_h = cur_y2 - st->update_y;
}

static inline bool sdl2_deferred_clamp_rect(
    int *x, int *y, int *w, int *h, int surf_w, int surf_h)
{
    int rx = *x;
    int ry = *y;
    int rx2;
    int ry2;

    if (surf_w <= 0 || surf_h <= 0 || *w <= 0 || *h <= 0) {
        return false;
    }
    rx2 = rx + *w;
    ry2 = ry + *h;
    if (rx < 0) {
        rx = 0;
    }
    if (ry < 0) {
        ry = 0;
    }
    if (rx2 > surf_w) {
        rx2 = surf_w;
    }
    if (ry2 > surf_h) {
        ry2 = surf_h;
    }
    if (rx >= rx2 || ry >= ry2) {
        return false;
    }
    *x = rx;
    *y = ry;
    *w = rx2 - rx;
    *h = ry2 - ry;
    return true;
}

static inline void sdl2_deferred_queue_cursor_define(Sdl2DeferredState *st)
{
    st->pending_cursor_define = true;
}

static inline void sdl2_deferred_queue_mouse_warp(
    Sdl2DeferredState *st, int x, int y, bool on)
{
    st->pending_mouse_warp = true;
    st->mouse_warp_x = x;
    st->mouse_warp_y = y;
    st->mouse_warp_on = on;
}

static inline void sdl2_deferred_queue_mouse_mode(Sdl2DeferredState *st)
{
    st->pending_mouse_mode = true;
}

static inline void sdl2_resize_note_surface_size(
    Sdl2DeferredState *st, int w, int h)
{
    if (st->last_resize_w != w || st->last_resize_h != h) {
        st->last_resize_w = w;
        st->last_resize_h = h;
    }
    st->resize_reassert_count = 0;
}

static inline bool sdl2_resize_should_reassert(
    Sdl2DeferredState *st, bool fullscreen,
    int event_w, int event_h, int surf_w, int surf_h)
{
    if (fullscreen || surf_w <= 0 || surf_h <= 0) {
        return false;
    }
    if (event_w == surf_w && event_h == surf_h) {
        st->last_resize_w = surf_w;
        st->last_resize_h = surf_h;
        st->resize_reassert_count = 0;
        return false;
    }
    if (st->last_resize_w != surf_w || st->last_resize_h != surf_h) {
        st->last_resize_w = surf_w;
        st->last_resize_h = surf_h;
        st->resize_reassert_count = 0;
    }
    if (st->resize_reassert_count >= SDL2_MAX_RESIZE_REASSERTS) {
        return false;
    }
    st->resize_reassert_count++;
    return true;
}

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
