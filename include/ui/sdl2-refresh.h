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

#define SDL2_REFRESH_INTERVAL_BUSY    8
#define SDL2_REFRESH_INTERVAL_DISPLAY 8
#define SDL2_DISPLAY_IDLE_COUNT       20
#define SDL2_INPUT_POLL_INTERVAL_GRABBED 4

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
 * Active host input and active guest display/cursor updates both use an 8 ms
 * cadence (~125 Hz) so 60-120 Hz guest refresh rates (including 85 Hz desktop
 * and SVGA hardware cursor motion) do not alias against a 16 ms (~62.5 Hz)
 * floor. A grace window of SDL2_DISPLAY_IDLE_COUNT ticks (~160 ms) avoids
 * dropping to the 30 ms static-desktop interval between frames. Once both
 * input and display updates are idle, relax to default_interval.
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

/*
 * Compute the aspect-preserving guest display rectangle inside an output
 * target of size (out_w, out_h), reserving top_inset pixels at the top for
 * the stacked windowed Dear ImGui menu bar so the bar never overlaps guest
 * output. When top_inset == 0 (fullscreen or no UI bar), the guest display
 * fills and letterboxes/pillarboxes the entire output area.
 */
static inline void sdl2_compute_guest_viewport(
    int out_w, int out_h, int top_inset,
    int surf_w, int surf_h,
    int *vp_x, int *vp_y, int *vp_w, int *vp_h)
{
    int avail_w = out_w > 0 ? out_w : 1;
    int inset = top_inset > 0 ? top_inset : 0;
    int avail_h;

    if (inset >= out_h) {
        inset = out_h > 1 ? out_h - 1 : 0;
    }
    avail_h = out_h - inset;
    if (avail_h < 1) {
        avail_h = 1;
    }

    if (surf_w <= 0 || surf_h <= 0) {
        *vp_x = 0;
        *vp_y = inset;
        *vp_w = avail_w;
        *vp_h = avail_h;
        return;
    }

    if ((int64_t)avail_w * surf_h < (int64_t)avail_h * surf_w) {
        int h = (int)((int64_t)avail_w * surf_h / surf_w);
        if (h < 1) {
            h = 1;
        }
        *vp_w = avail_w;
        *vp_h = h;
        *vp_x = 0;
        *vp_y = inset + (avail_h - h) / 2;
    } else {
        int w = (int)((int64_t)avail_h * surf_w / surf_h);
        if (w < 1) {
            w = 1;
        }
        *vp_w = w;
        *vp_h = avail_h;
        *vp_x = (avail_w - w) / 2;
        *vp_y = inset;
    }
}

/*
 * Map a guest hardware cursor sprite (position, hotspot, and size in guest
 * surface pixels) into the rendered guest viewport rectangle so the cursor is
 * composited directly into the guest swapchain and scales identically with the
 * guest framebuffer (including under ReShade post-processing transforms).
 */
static inline bool sdl2_compute_cursor_rect(
    int vp_x, int vp_y, int vp_w, int vp_h,
    int surf_w, int surf_h,
    int cursor_x, int cursor_y,
    int hot_x, int hot_y,
    int cursor_w, int cursor_h,
    float *dst_x, float *dst_y, float *dst_w, float *dst_h)
{
    float scale_x;
    float scale_y;

    if (vp_w <= 0 || vp_h <= 0 || surf_w <= 0 || surf_h <= 0 ||
        cursor_w <= 0 || cursor_h <= 0) {
        return false;
    }

    scale_x = (float)vp_w / (float)surf_w;
    scale_y = (float)vp_h / (float)surf_h;
    *dst_x = (float)vp_x + (float)(cursor_x - hot_x) * scale_x;
    *dst_y = (float)vp_y + (float)(cursor_y - hot_y) * scale_y;
    *dst_w = (float)cursor_w * scale_x;
    *dst_h = (float)cursor_h * scale_y;
    return true;
}

/*
 * Coalesce consecutive raw relative mouse motion deltas within one SDL event
 * poll batch so high-rate (500-1000 Hz) mice do not overflow the 16-byte
 * (4-packet) PS/2 IntelliMouse FIFO with per-event sync packets, while
 * preserving exact total motion counts and strict ordering relative to button,
 * wheel, key, and window events.
 */
typedef struct Sdl2RelMotionCoalescer {
    int64_t dx;
    int64_t dy;
    bool pending;
} Sdl2RelMotionCoalescer;

static inline void sdl2_rel_motion_reset(Sdl2RelMotionCoalescer *c)
{
    c->dx = 0;
    c->dy = 0;
    c->pending = false;
}

static inline void sdl2_rel_motion_add(Sdl2RelMotionCoalescer *c,
                                       int dx, int dy)
{
    if (dx == 0 && dy == 0) {
        return;
    }
    c->dx += dx;
    c->dy += dy;
    c->pending = true;
}

static inline bool sdl2_rel_motion_take(Sdl2RelMotionCoalescer *c,
                                        int *out_dx, int *out_dy)
{
    int64_t dx;
    int64_t dy;

    if (!c->pending || (c->dx == 0 && c->dy == 0)) {
        sdl2_rel_motion_reset(c);
        return false;
    }

    dx = c->dx;
    dy = c->dy;
    if (dx > INT32_MAX) {
        dx = INT32_MAX;
    } else if (dx < INT32_MIN) {
        dx = INT32_MIN;
    }
    if (dy > INT32_MAX) {
        dy = INT32_MAX;
    } else if (dy < INT32_MIN) {
        dy = INT32_MIN;
    }
    *out_dx = (int)dx;
    *out_dy = (int)dy;
    sdl2_rel_motion_reset(c);
    return true;
}

#endif /* QEMU_UI_SDL2_REFRESH_H */
