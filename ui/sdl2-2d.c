/*
 * QEMU SDL display driver
 *
 * Copyright (c) 2003 Fabrice Bellard
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */
/* Ported SDL 1.2 code to 2.0 by Dave Airlie. */

#include "qemu/osdep.h"
#include "ui/console.h"
#include "ui/input.h"
#include "ui/sdl2.h"
#include "ui/sdl2-refresh.h"
#include "ui/y2kbox-ui.h"
#include "ui/y2kbox-diagnostics.h"

static void sdl2_2d_present(struct sdl2_console *scon)
{
    int win_w = 0;
    int win_h = 0;
    int out_w = 0;
    int out_h = 0;
    int surf_w;
    int surf_h;
    SDL_Rect guest_rect;

    if (!scon->real_renderer || !scon->texture || !scon->surface) {
        return;
    }

    surf_w = surface_width(scon->surface);
    surf_h = surface_height(scon->surface);
    if (scon->real_window) {
        SDL_GetWindowSize(scon->real_window, &win_w, &win_h);
    }
    if (SDL_GetRendererOutputSize(scon->real_renderer, &out_w, &out_h) != 0 ||
        out_w <= 0 || out_h <= 0) {
        out_w = win_w > 0 ? win_w : surf_w;
        out_h = win_h > 0 ? win_h : surf_h;
    }
    if (win_w <= 0 || win_h <= 0) {
        win_w = out_w;
        win_h = out_h;
    }

    sdl2_get_guest_viewport(scon, out_w, out_h, &guest_rect);

    SDL_SetRenderDrawColor(scon->real_renderer, 0, 0, 0, 255);
    SDL_RenderClear(scon->real_renderer);
    SDL_RenderCopy(scon->real_renderer, scon->texture, NULL, &guest_rect);

    if (scon->cursor_on && scon->cursor_texture &&
        scon->cursor_w > 0 && scon->cursor_h > 0) {
        float cur_x = 0.0f;
        float cur_y = 0.0f;
        float cur_w = 0.0f;
        float cur_h = 0.0f;

        if (sdl2_compute_cursor_rect(guest_rect.x, guest_rect.y,
                                     guest_rect.w, guest_rect.h,
                                     surf_w, surf_h,
                                     scon->cursor_x, scon->cursor_y,
                                     scon->cursor_hot_x, scon->cursor_hot_y,
                                     scon->cursor_w, scon->cursor_h,
                                     &cur_x, &cur_y, &cur_w, &cur_h)) {
            SDL_RenderSetClipRect(scon->real_renderer, &guest_rect);
#if SDL_VERSION_ATLEAST(2, 0, 10)
            {
                SDL_FRect dst = { cur_x, cur_y, cur_w, cur_h };
                SDL_RenderCopyF(scon->real_renderer, scon->cursor_texture,
                                NULL, &dst);
            }
#else
            {
                SDL_Rect dst = {
                    (int)(cur_x + (cur_x >= 0.0f ? 0.5f : -0.5f)),
                    (int)(cur_y + (cur_y >= 0.0f ? 0.5f : -0.5f)),
                    MAX((int)(cur_w + 0.5f), 1),
                    MAX((int)(cur_h + 0.5f), 1),
                };
                SDL_RenderCopy(scon->real_renderer, scon->cursor_texture,
                               NULL, &dst);
            }
#endif
            SDL_RenderSetClipRect(scon->real_renderer, NULL);
        }
    }

    if (scon->idx == 0 && y2kbox_ui_needs_render(scon->real_renderer)) {
        y2kbox_ui_render(scon->real_renderer, win_w, win_h);
    }
    scon->present_dirty = false;
    SDL_RenderPresent(scon->real_renderer);
}

void sdl2_2d_update_main(struct sdl2_console *scon,
                         int x, int y, int w, int h)
{
    DisplaySurface *surf = scon->surface;
    SDL_Rect rect;
    size_t surface_data_offset;
    assert(!scon->opengl);

    if (!scon->texture || !surf) {
        return;
    }
    if (!sdl2_deferred_clamp_rect(&x, &y, &w, &h,
                                  surface_width(surf),
                                  surface_height(surf))) {
        return;
    }

    surface_data_offset = surface_bytes_per_pixel(surf) * x +
                          surface_stride(surf) * y;
    rect.x = x;
    rect.y = y;
    rect.w = w;
    rect.h = h;

    SDL_UpdateTexture(scon->texture, &rect,
                      surface_data(surf) + surface_data_offset,
                      surface_stride(surf));
    scon->present_dirty = true;
    scon->display_activity = true;
    scon->display_idle_counter = 0;
    if ((scon->dcl.update_interval == 0 ||
         scon->dcl.update_interval > SDL2_REFRESH_INTERVAL_DISPLAY) &&
        !(scon->real_window &&
          (SDL_GetWindowFlags(scon->real_window) & SDL_WINDOW_MINIMIZED))) {
        qemu_console_listener_set_refresh(&scon->dcl,
                                          SDL2_REFRESH_INTERVAL_DISPLAY);
    }
}

void sdl2_2d_update(DisplayChangeListener *dcl,
                    int x, int y, int w, int h)
{
    struct sdl2_console *scon = container_of(dcl, struct sdl2_console, dcl);

    assert(!scon->opengl);
    if (!sdl2_on_main_thread()) {
        sdl2_deferred_queue_update(&scon->deferred, x, y, w, h);
        scon->display_activity = true;
        scon->display_idle_counter = 0;
        sdl2_schedule_main_thread_bh(scon);
        return;
    }
    if (scon->deferred.pending_switch) {
        sdl2_flush_deferred_ops(scon);
        return;
    }
    sdl2_2d_update_main(scon, x, y, w, h);
}

void sdl2_2d_switch_main(struct sdl2_console *scon,
                         DisplaySurface *new_surface)
{
    DisplayChangeListener *dcl = &scon->dcl;
    int format = 0;
    int width;
    int height;
    int result;

    assert(!scon->opengl);
    if (!new_surface) {
        return;
    }
    width = surface_width(new_surface);
    height = surface_height(new_surface);

    y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
        "Y2KBOX-DIAG SDL_2D_SWITCH begin console=%d size=%dx%d format=%08x "
        "placeholder=%d window=%p renderer=%p texture=%p",
        scon->idx, width, height, (unsigned int)surface_format(new_surface),
        surface_is_placeholder(new_surface), (void *)scon->real_window,
        (void *)scon->real_renderer, (void *)scon->texture) : NULL);
    scon->surface = new_surface;

    if (scon->texture) {
        y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
            "Y2KBOX-DIAG SDL_TEXTURE_DESTROY begin console=%d texture=%p",
            scon->idx, (void *)scon->texture) : NULL);
        SDL_DestroyTexture(scon->texture);
        scon->texture = NULL;
        y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
            "Y2KBOX-DIAG SDL_TEXTURE_DESTROY end console=%d", scon->idx) : NULL);
    }

    if (surface_is_placeholder(new_surface) && qemu_console_get_index(dcl->con)) {
        y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
            "Y2KBOX-DIAG SDL_PLACEHOLDER_WINDOW_DESTROY begin console=%d",
            scon->idx) : NULL);
        sdl2_window_destroy(scon);
        y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
            "Y2KBOX-DIAG SDL_PLACEHOLDER_WINDOW_DESTROY end console=%d",
            scon->idx) : NULL);
        return;
    }

    if (!scon->real_window) {
        y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
            "Y2KBOX-DIAG SDL_WINDOW_CREATE begin console=%d", scon->idx) : NULL);
        sdl2_window_create(scon);
        y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
            "Y2KBOX-DIAG SDL_WINDOW_CREATE end console=%d window=%p renderer=%p",
            scon->idx, (void *)scon->real_window, (void *)scon->real_renderer) : NULL);
    } else {
        /* Reapply the windowed size whenever QEMU switches display
         * surfaces so it follows the active guest resolution + UI bar. */
        sdl2_resize_note_surface_size(&scon->deferred, width,
                                      height + sdl2_get_ui_top_inset(scon));
        y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
            "Y2KBOX-DIAG SDL_WINDOW_RESIZE_CALL begin console=%d",
            scon->idx) : NULL);
        sdl2_window_resize(scon);
        y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
            "Y2KBOX-DIAG SDL_WINDOW_RESIZE_CALL end console=%d",
            scon->idx) : NULL);
    }

    if (!scon->real_renderer) {
        return;
    }

    /*
     * Keep SDL2 renderer in native window coordinates (no SDL_RenderSetLogicalSize)
     * so SDL_RendererEventWatch never scales or truncates relative mouse motion
     * and the stacked windowed Dear ImGui menu bar renders at crisp native
     * resolution above the aspect-fitted guest viewport.
     */
    y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
        "Y2KBOX-DIAG SDL_VIEWPORT_RESET begin console=%d", scon->idx) : NULL);
    result = SDL_RenderSetViewport(scon->real_renderer, NULL);
    y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
        "Y2KBOX-DIAG SDL_VIEWPORT_RESET end console=%d result=%d",
        scon->idx, result) : NULL);
    sdl2_sync_cursor_texture(scon);

    switch (surface_format(scon->surface)) {
    case PIXMAN_x1r5g5b5:
        format = SDL_PIXELFORMAT_ARGB1555;
        break;
    case PIXMAN_r5g6b5:
        format = SDL_PIXELFORMAT_RGB565;
        break;
    case PIXMAN_a8r8g8b8:
    case PIXMAN_x8r8g8b8:
        format = SDL_PIXELFORMAT_ARGB8888;
        break;
    case PIXMAN_a8b8g8r8:
    case PIXMAN_x8b8g8r8:
        format = SDL_PIXELFORMAT_ABGR8888;
        break;
    case PIXMAN_r8g8b8a8:
    case PIXMAN_r8g8b8x8:
        format = SDL_PIXELFORMAT_RGBA8888;
        break;
    case PIXMAN_b8g8r8x8:
        format = SDL_PIXELFORMAT_BGRX8888;
        break;
    case PIXMAN_b8g8r8a8:
        format = SDL_PIXELFORMAT_BGRA8888;
        break;
    default:
        g_assert_not_reached();
    }
    y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
        "Y2KBOX-DIAG SDL_TEXTURE_CREATE begin console=%d size=%dx%d format=%08x",
        scon->idx, width, height, (unsigned int)format) : NULL);
    scon->texture = SDL_CreateTexture(scon->real_renderer, format,
                                      SDL_TEXTUREACCESS_STREAMING,
                                      width, height);
    y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
        "Y2KBOX-DIAG SDL_TEXTURE_CREATE end console=%d texture=%p error=%s",
        scon->idx, (void *)scon->texture, scon->texture ? "none" : SDL_GetError()) : NULL);
    y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
        "Y2KBOX-DIAG SDL_REDRAW begin console=%d", scon->idx) : NULL);
    sdl2_2d_redraw(scon);
    y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
        "Y2KBOX-DIAG SDL_REDRAW end console=%d", scon->idx) : NULL);
    y2kbox_sdl_log_full_capture_message(y2kbox_sdl_full_capture_enabled() ? g_strdup_printf(
        "Y2KBOX-DIAG SDL_2D_SWITCH end console=%d size=%dx%d",
        scon->idx, width, height) : NULL);
}

void sdl2_2d_switch(DisplayChangeListener *dcl,
                    DisplaySurface *new_surface)
{
    struct sdl2_console *scon = container_of(dcl, struct sdl2_console, dcl);

    assert(!scon->opengl);
    if (!sdl2_on_main_thread()) {
        scon->surface = new_surface;
        sdl2_deferred_queue_switch(&scon->deferred);
        sdl2_schedule_main_thread_bh(scon);
        return;
    }
    scon->deferred.pending_switch = false;
    scon->deferred.pending_update = false;
    sdl2_2d_switch_main(scon, new_surface);
}

void sdl2_2d_refresh(DisplayChangeListener *dcl)
{
    struct sdl2_console *scon = container_of(dcl, struct sdl2_console, dcl);
    bool overlay_before;

    assert(!scon->opengl);
    sdl2_flush_deferred_ops(scon);
    qemu_console_hw_update(dcl->con);
    sdl2_flush_deferred_ops(scon);
    sdl2_poll_events(scon);
    sdl2_update_refresh_interval(scon);

    overlay_before = scon->idx == 0 && y2kbox_ui_has_active_overlay();
    if (scon->present_dirty || scon->ui_present_frames > 0 || overlay_before) {
        if (scon->ui_present_frames > 0) {
            scon->ui_present_frames--;
        }
        sdl2_2d_present(scon);
        /*
         * When a modal popup or menu closes during y2kbox_ui_render(), its
         * final frame was still drawn on this present. Schedule drain frames
         * so the dismissed overlay clears cleanly even if the guest is idle.
         */
        if (overlay_before && !y2kbox_ui_has_active_overlay() &&
            scon->ui_present_frames < 2) {
            scon->ui_present_frames = 2;
        }
    }
}

void sdl2_2d_redraw(struct sdl2_console *scon)
{
    assert(!scon->opengl);

    if (!scon->surface) {
        return;
    }
    sdl2_2d_update(&scon->dcl, 0, 0,
                   surface_width(scon->surface),
                   surface_height(scon->surface));
    sdl2_2d_present(scon);
}

bool sdl2_2d_check_format(DisplayChangeListener *dcl,
                          pixman_format_code_t format)
{
    /*
     * We let SDL convert for us a few more formats than,
     * the native ones. These are the ones I have tested.
     */
    return (format == PIXMAN_x8r8g8b8 ||
            format == PIXMAN_a8r8g8b8 ||
            format == PIXMAN_a8b8g8r8 ||
            format == PIXMAN_x8b8g8r8 ||
            format == PIXMAN_b8g8r8x8 ||
            format == PIXMAN_b8g8r8a8 ||
            format == PIXMAN_r8g8b8x8 ||
            format == PIXMAN_r8g8b8a8 ||
            format == PIXMAN_x1r5g5b5 ||
            format == PIXMAN_r5g6b5);
}
