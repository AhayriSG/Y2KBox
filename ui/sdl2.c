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
#include "qemu/perf-stats.h"
#include "qemu/y2kbox-diag-log.h"
#include "qemu/module.h"
#include "qemu/cutils.h"
#include "ui/console.h"
#include "ui/input.h"
#include "ui/sdl2.h"
#include "ui/sdl2-refresh.h"
#include "ui/y2kbox-ui.h"
#include "ui/y2kbox-preferences.h"
#include "ui/y2kbox-diagnostics.h"
#include "ui/qemu-pixman.h"
#include "system/runstate.h"
#include "system/runstate-action.h"
#include "system/system.h"
#include "qemu/log.h"
#include "qemu/error-report.h"
#include "qom/object.h"
#include "qemu-main.h"
#include "qemu/main-loop.h"
#include "qemu/timer.h"

#if defined(CONFIG_PNG) && defined(CONFIG_PIXMAN)
#include <png.h>
#endif

#include <fcntl.h>
#ifdef _WIN32
#include <io.h>
#endif
#include <glib/gstdio.h>

#ifdef CONFIG_X11
#include <X11/Xlib.h>
#endif

static int sdl2_num_outputs;
static struct sdl2_console *sdl2_console;
static SDL_threadID sdl2_main_thread_id;
static bool sdl2_main_thread_id_valid;

bool sdl2_on_main_thread(void)
{
    return !sdl2_main_thread_id_valid ||
           SDL_ThreadID() == sdl2_main_thread_id;
}

void sdl2_schedule_main_thread_bh(struct sdl2_console *scon)
{
    if (scon && scon->main_thread_bh) {
        qemu_bh_schedule(scon->main_thread_bh);
    }
}
static bool sdl2_ui_suppressed_keys[SDL_NUM_SCANCODES];
static Uint32 sdl2_ui_suppressed_mouse_buttons;

static SDL_Surface *guest_sprite_surface;
static int gui_grab; /* if true, all keyboard/mouse events are grabbed */
static bool alt_grab;
static bool ctrl_grab;

static int gui_saved_grab;
static int gui_fullscreen;
static int gui_grab_code = KMOD_LALT | KMOD_LCTRL;
static bool sdl_log_capture_enabled;
static bool sdl_log_capture_hotkey_latched;
static bool sdl_log_hotkey_lctrl_down;
static bool sdl_log_hotkey_lalt_down;
static bool sdl_log_hotkey_lshift_down;
static bool sdl_log_hotkey_rctrl_down;
static bool sdl_log_hotkey_l_down;
static int sdl_log_capture_saved_stderr = -1;
static int sdl_log_capture_stderr_stream = -1;
static bool sdl_log_capture_stderr_redirected;
static char *sdl_log_capture_filename;
static char *sdl_log_capture_stderr_filename;
static struct sdl2_console *sdl_log_capture_console;
static QEMUTimer *sdl_log_capture_timer;

#define SDL_LOG_CAPTURE_LIMIT_MS 5000
static SDL_Cursor *sdl_cursor_normal;
static SDL_Cursor *sdl_cursor_hidden;
static int absolute_enabled;
static bool guest_cursor;
static int guest_x, guest_y;
static SDL_Cursor *guest_sprite;
static Notifier mouse_mode_notifier;

#define SDL2_MAX_IDLE_COUNT (2 * GUI_REFRESH_INTERVAL_DEFAULT \
                             / SDL2_REFRESH_INTERVAL_BUSY + 1)

/* introduced in SDL 2.0.10 */
#ifndef SDL_HINT_RENDER_BATCHING
#define SDL_HINT_RENDER_BATCHING "SDL_RENDER_BATCHING"
#endif

static void sdl_update_caption(struct sdl2_console *scon);

static struct sdl2_console *get_scon_from_window(uint32_t window_id)
{
    int i;
    for (i = 0; i < sdl2_num_outputs; i++) {
        if (sdl2_console[i].real_window == SDL_GetWindowFromID(window_id)) {
            return &sdl2_console[i];
        }
    }
    return NULL;
}

void sdl2_window_create(struct sdl2_console *scon)
{
    int flags = 0;

    if (!scon->surface) {
        return;
    }
    assert(!scon->real_window);

    if (gui_fullscreen) {
        flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    }
    if (scon->hidden) {
        flags |= SDL_WINDOW_HIDDEN;
    }
#ifdef CONFIG_OPENGL
    if (scon->opengl) {
        flags |= SDL_WINDOW_OPENGL;
    }
#endif

    scon->real_window = SDL_CreateWindow("", SDL_WINDOWPOS_UNDEFINED,
                                         SDL_WINDOWPOS_UNDEFINED,
                                         surface_width(scon->surface),
                                         surface_height(scon->surface),
                                         flags);
    if (scon->opengl) {
        const char *driver = "opengl";

        if (scon->opts->gl == DISPLAY_GL_MODE_ES) {
            driver = "opengles2";
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                                SDL_GL_CONTEXT_PROFILE_ES);
        }

        SDL_SetHint(SDL_HINT_RENDER_DRIVER, driver);
        SDL_SetHint(SDL_HINT_RENDER_BATCHING, "1");

        scon->winctx = SDL_GL_CreateContext(scon->real_window);
        SDL_GL_SetSwapInterval(0);

#ifdef CONFIG_OPENGL
        qemu_egl_display = eglGetCurrentDisplay();
#endif
    } else {
        /* The SDL renderer is only used by sdl2-2D, when OpenGL is disabled */
        /*
         * Use linear filtering when SDL scales the guest display (notably
         * when entering fullscreen at a host resolution with a different
         * aspect ratio or pixel size). Keep this a Y2KBox default while
         * allowing an explicit SDL environment/application hint to override
         * it.
         */
        SDL_SetHintWithPriority(SDL_HINT_RENDER_SCALE_QUALITY, "1",
                                SDL_HINT_DEFAULT);
        scon->real_renderer = SDL_CreateRenderer(scon->real_window, -1, 0);
        if (scon->idx == 0 && scon->real_renderer &&
            !y2kbox_ui_init(scon->real_window, scon->real_renderer)) {
            error_report("Failed to initialize the Y2KBox Dear ImGui frontend");
        }
    }

    sdl_update_caption(scon);
}

void sdl2_window_destroy(struct sdl2_console *scon)
{
    if (!scon->real_window) {
        return;
    }

    if (scon->winctx) {
        SDL_GL_DeleteContext(scon->winctx);
        scon->winctx = NULL;
    }
    if (scon->real_renderer) {
        if (scon->idx == 0) {
            y2kbox_ui_shutdown();
        }
        SDL_DestroyRenderer(scon->real_renderer);
        scon->real_renderer = NULL;
    }
    SDL_DestroyWindow(scon->real_window);
    scon->real_window = NULL;
}

static void sdl_get_viewport(int scr_w, int scr_h, int surf_w, int surf_h,
                             SDL_Rect *vp)
{
    if (scr_w <= 0 || scr_h <= 0 || surf_w <= 0 || surf_h <= 0) {
        vp->x = 0;
        vp->y = 0;
        vp->w = MAX(scr_w, 1);
        vp->h = MAX(scr_h, 1);
        return;
    }

    if ((int64_t)scr_w * surf_h < (int64_t)scr_h * surf_w) {
        vp->w = scr_w;
        vp->h = MAX((int)((int64_t)scr_w * surf_h / surf_w), 1);
        vp->x = 0;
        vp->y = (scr_h - vp->h) / 2;
    } else {
        vp->h = scr_h;
        vp->w = MAX((int)((int64_t)scr_h * surf_w / surf_h), 1);
        vp->x = (scr_w - vp->w) / 2;
        vp->y = 0;
    }
}

void sdl2_window_resize(struct sdl2_console *scon)
{
    int width;
    int height;

    if (!scon->real_window || !scon->surface || gui_fullscreen) {
        return;
    }

    width = surface_width(scon->surface);
    height = surface_height(scon->surface);
    if (y2kbox_sdl_full_capture_enabled()) {
        y2kbox_sdl_log_full_capture_message(g_strdup_printf(
            "Y2KBOX-DIAG SDL_WINDOW_RESIZE begin console=%d size=%dx%d",
            scon->idx, width, height));
    }
    SDL_SetWindowSize(scon->real_window, width, height);
    if (y2kbox_sdl_full_capture_enabled()) {
        y2kbox_sdl_log_full_capture_message(g_strdup_printf(
            "Y2KBOX-DIAG SDL_WINDOW_RESIZE end console=%d size=%dx%d",
            scon->idx, width, height));
    }
}

static void sdl2_redraw(struct sdl2_console *scon)
{
    sdl2_flush_deferred_ops(scon);
    if (scon->opengl) {
#ifdef CONFIG_OPENGL
        sdl2_gl_redraw(scon);
#endif
    } else {
        sdl2_2d_redraw(scon);
    }
}

static const char *sdl_log_capture_hotkey(void)
{
#ifdef CONFIG_DARWIN
    if (ctrl_grab) {
        return "Right-Control-L";
    } else if (alt_grab) {
        return "Control-Option-Shift-L";
    }
    return "Control-Option-L";
#else
    if (ctrl_grab) {
        return "Right-Ctrl-L";
    } else if (alt_grab) {
        return "Ctrl-Alt-Shift-L";
    }
    return "Ctrl-Alt-L";
#endif
}

static const char *sdl_fullscreen_hotkey(void)
{
#ifdef CONFIG_DARWIN
    if (ctrl_grab) {
        return "Right-Control-F";
    } else if (alt_grab) {
        return "Control-Option-Shift-F";
    }
    return "Control-Option-F";
#else
    if (ctrl_grab) {
        return "Right-Ctrl-F";
    } else if (alt_grab) {
        return "Ctrl-Alt-Shift-F";
    }
    return "Ctrl-Alt-F";
#endif
}

bool y2kbox_sdl_set_diagnostic_mode(int mode)
{
    Object *vmvga = object_resolve_path_type("", "vmvga", NULL);
    Error *err = NULL;

    if (mode != Y2KBOX_DIAGNOSTIC_DETAILED ||
        sdl_log_capture_enabled || !vmvga) {
        return false;
    }

    if (!object_property_set_bool(vmvga, "debug-detail", true, &err)) {
        error_report_err(err);
        return false;
    }
    if (!object_property_set_bool(vmvga, "debug", true, &err)) {
        error_report_err(err);
        return false;
    }
    return true;
}

bool y2kbox_sdl_diagnostic_capture_active(void)
{
    return sdl_log_capture_enabled;
}

void y2kbox_sdl_log_capture_message(const char *message)
{
    if (sdl_log_capture_enabled && message) {
        y2kbox_diag_log_printf_guaranteed("%s\n", message);
    }
}

/* Unified detailed diagnostic capture always records SDL transitions. */
bool y2kbox_sdl_full_capture_enabled(void)
{
    return sdl_log_capture_enabled;
}

void y2kbox_sdl_log_full_capture_message(char *message)
{
    if (sdl_log_capture_enabled && message) {
        y2kbox_diag_log_printf_guaranteed("%s\n", message);
    }
    g_free(message);
}

static bool sdl_debug_mode_enabled(Object **vmvga)
{
    *vmvga = object_resolve_path_type("", "vmvga", NULL);
    return *vmvga && object_property_get_bool(*vmvga, "debug", NULL);
}


#if defined(CONFIG_PNG) && defined(CONFIG_PIXMAN)
/*
 * Save one CPU-side guest display-surface snapshot after a diagnostic capture.
 * This deliberately avoids SDL_RenderReadPixels/glReadPixels and therefore
 * does not force a host GPU readback.
 */
static bool sdl_save_log_capture_png(const char *log_filename,
                                     struct sdl2_console *scon)
{
    pixman_image_t *linebuf = NULL;
    png_struct *png_ptr = NULL;
    png_info *info_ptr = NULL;
    g_autofree char *base = NULL;
    g_autofree char *png_filename = NULL;
    uint8_t *pixels = NULL;
    FILE *fp = NULL;
    int fd;
    int flags = O_WRONLY | O_CREAT | O_EXCL;
    int saved_errno;
    size_t row_bytes;
    size_t image_bytes;
    int width;
    int height;
    int y;

    if (scon == NULL || scon->surface == NULL ||
        scon->surface->image == NULL) {
        error_report("Diagnostic PNG snapshot skipped: "
                     "no CPU-backed display surface is available.");
        return false;
    }
#ifdef CONFIG_OPENGL
    if (scon->opengl && scon->scanout_mode) {
        error_report("Diagnostic PNG snapshot skipped: "
                     "the active display is using direct GPU scanout.");
        return false;
    }
#endif

    width = surface_width(scon->surface);
    height = surface_height(scon->surface);
    if (width <= 0 || height <= 0 ||
        (size_t)width > SIZE_MAX / 3u) {
        error_report("Diagnostic PNG snapshot skipped: "
                     "invalid display-surface dimensions.");
        return false;
    }

    row_bytes = (size_t)width * 3u;
    if ((size_t)height > SIZE_MAX / row_bytes) {
        error_report("Diagnostic PNG snapshot skipped: "
                     "display-surface size overflow.");
        return false;
    }
    image_bytes = row_bytes * (size_t)height;
    if (image_bytes > 64u * 1024u * 1024u) {
        error_report("Diagnostic PNG snapshot skipped: "
                     "display surface exceeds the 64 MiB safety limit.");
        return false;
    }
    pixels = g_try_malloc(image_bytes);
    linebuf = qemu_pixman_linebuf_create(PIXMAN_BE_r8g8b8, width);
    if (pixels == NULL || linebuf == NULL ||
        pixman_image_get_data(linebuf) == NULL) {
        error_report("Diagnostic PNG snapshot skipped: "
                     "could not allocate the RGB conversion row.");
        if (linebuf != NULL) {
            qemu_pixman_image_unref(linebuf);
        }
        g_free(pixels);
        return false;
    }

    /*
     * Convert/copy the live QEMU DisplaySurface into a private RGB buffer
     * before writing the file. The encoder never reads a surface that may
     * be modified by subsequent guest display updates.
     */
    for (y = 0; y < height; y++) {
        qemu_pixman_linebuf_fill(linebuf, scon->surface->image,
                                 width, 0, y);
        memcpy(pixels + (size_t)y * row_bytes,
               pixman_image_get_data(linebuf), row_bytes);
    }
    qemu_pixman_image_unref(linebuf);

    if (g_str_has_suffix(log_filename, ".log.gz")) {
        base = g_strndup(log_filename, strlen(log_filename) - 7);
    } else if (g_str_has_suffix(log_filename, ".log")) {
        base = g_strndup(log_filename, strlen(log_filename) - 4);
    } else {
        base = g_strdup(log_filename);
    }
    png_filename = g_strconcat(base, ".png", NULL);
#ifdef O_BINARY
    flags |= O_BINARY;
#endif
    fd = g_open(png_filename, flags, 0666);
    if (fd < 0) {
        error_report("Could not create diagnostic PNG %s: %s",
                     png_filename, strerror(errno));
        g_free(pixels);
        return false;
    }
    fp = fdopen(fd, "wb");
    if (fp == NULL) {
        saved_errno = errno;
        g_close(fd, NULL);
        g_unlink(png_filename);
        error_report("Could not open diagnostic PNG stream %s: %s",
                     png_filename, strerror(saved_errno));
        g_free(pixels);
        return false;
    }

    png_ptr = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (png_ptr == NULL) {
        error_report("Could not initialize libpng for diagnostic snapshot.");
        fclose(fp);
        g_unlink(png_filename);
        g_free(pixels);
        return false;
    }
    info_ptr = png_create_info_struct(png_ptr);
    if (info_ptr == NULL) {
        error_report("Could not allocate libpng snapshot metadata.");
        png_destroy_write_struct(&png_ptr, NULL);
        fclose(fp);
        g_unlink(png_filename);
        g_free(pixels);
        return false;
    }

    if (setjmp(png_jmpbuf(png_ptr))) {
        png_destroy_write_struct(&png_ptr, &info_ptr);
        fclose(fp);
        g_unlink(png_filename);
        g_free(pixels);
        error_report("Failed while encoding diagnostic PNG %s.", png_filename);
        return false;
    }

    png_init_io(png_ptr, fp);
    png_set_IHDR(png_ptr, info_ptr, width, height, 8,
                 PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
    png_write_info(png_ptr, info_ptr);
    for (y = 0; y < height; y++) {
        png_write_row(png_ptr, pixels + (size_t)y * row_bytes);
    }
    png_write_end(png_ptr, NULL);
    png_destroy_write_struct(&png_ptr, &info_ptr);

    if (fclose(fp) != 0) {
        error_report("Could not finish diagnostic PNG %s: %s",
                     png_filename, strerror(errno));
        g_unlink(png_filename);
        g_free(pixels);
        return false;
    }

    g_free(pixels);
    error_report("Saved diagnostic guest display snapshot: %s", png_filename);
    return true;
}
#endif /* CONFIG_PNG && CONFIG_PIXMAN */

static void sdl_log_capture_snapshot_result(const char *status)
{
    y2kbox_diag_log_printf_guaranteed(
        "Y2KBOX-DIAG pixel_snapshot_result=%s\n", status);
}

static void sdl_toggle_log_capture(struct sdl2_console *scon);

static bool sdl_log_capture_hotkey_keys_released(void)
{
    if (ctrl_grab) {
        return !sdl_log_hotkey_rctrl_down && !sdl_log_hotkey_l_down;
    } else if (alt_grab) {
        return !sdl_log_hotkey_lctrl_down && !sdl_log_hotkey_lalt_down &&
               !sdl_log_hotkey_lshift_down && !sdl_log_hotkey_l_down;
    }
    return !sdl_log_hotkey_lctrl_down && !sdl_log_hotkey_lalt_down &&
           !sdl_log_hotkey_l_down;
}

static void sdl_log_capture_hotkey_update(SDL_KeyboardEvent *key, bool down)
{
    switch (key->keysym.scancode) {
    case SDL_SCANCODE_LCTRL:
        sdl_log_hotkey_lctrl_down = down;
        break;
    case SDL_SCANCODE_LALT:
        sdl_log_hotkey_lalt_down = down;
        break;
    case SDL_SCANCODE_LSHIFT:
        sdl_log_hotkey_lshift_down = down;
        break;
    case SDL_SCANCODE_RCTRL:
        sdl_log_hotkey_rctrl_down = down;
        break;
    case SDL_SCANCODE_L:
        sdl_log_hotkey_l_down = down;
        break;
    default:
        break;
    }
}

static void sdl_log_capture_hotkey_maybe_unlatch(void)
{
    if (sdl_log_capture_hotkey_latched &&
        sdl_log_capture_hotkey_keys_released()) {
        sdl_log_capture_hotkey_latched = false;
    }
}

static void sdl_log_capture_restore_stderr(void)
{
    if (!sdl_log_capture_stderr_redirected) {
        return;
    }
    fflush(stderr);
    if (dup2(sdl_log_capture_saved_stderr,
             sdl_log_capture_stderr_stream) < 0 ||
        (sdl_log_capture_stderr_stream != STDERR_FILENO &&
         dup2(sdl_log_capture_saved_stderr, STDERR_FILENO) < 0)) {
        int saved_errno = errno;
        if (sdl_log_capture_stderr_stream != STDERR_FILENO) {
            dup2(STDERR_FILENO, sdl_log_capture_stderr_stream);
        }
        error_report("Could not restore stderr after diagnostic capture: %s",
                     strerror(saved_errno));
    }
    clearerr(stderr);
    sdl_log_capture_stderr_redirected = false;
}

static void sdl_log_capture_timeout(void *opaque)
{
    (void)opaque;

    if (sdl_log_capture_enabled && sdl_log_capture_console) {
        sdl_toggle_log_capture(sdl_log_capture_console);
    }
}

static void sdl_toggle_log_capture(struct sdl2_console *scon)
{
    Object *vmvga;
    Error *err = NULL;
    GDateTime *now;
    gchar *timestamp;
    gchar *base = NULL;
    gchar *filename = NULL;
    gchar *stderr_filename = NULL;
    guint suffix = 0;
    int stderr_fd = -1;
    int flags = O_WRONLY | O_CREAT | O_EXCL;
    int saved_errno;

    if (!sdl_debug_mode_enabled(&vmvga)) {
        return;
    }

    if (!sdl_log_capture_enabled) {
        if (sdl_log_capture_saved_stderr < 0) {
            sdl_log_capture_saved_stderr = dup(STDERR_FILENO);
            if (sdl_log_capture_saved_stderr >= 0) {
#ifdef _WIN32
                /*
                 * GUI-subsystem Windows processes start without an attached
                 * stderr stream (fileno(stderr) == -2). Reopen stderr on NUL
                 * so dup2() can capture incidental QEMU error_report() lines.
                 */
                if (fileno(stderr) < 0 && freopen("NUL", "w", stderr) == NULL) {
                    close(sdl_log_capture_saved_stderr);
                    sdl_log_capture_saved_stderr = -1;
                }
#endif
                if (sdl_log_capture_saved_stderr >= 0) {
                    sdl_log_capture_stderr_stream = fileno(stderr);
                    if (sdl_log_capture_stderr_stream < 0) {
                        close(sdl_log_capture_saved_stderr);
                        sdl_log_capture_saved_stderr = -1;
                    }
                }
            }
        }

#ifdef O_BINARY
        flags |= O_BINARY;
#endif
        now = g_date_time_new_now_local();
        timestamp = g_date_time_format(now, "%Y%m%d-%H%M%S");
        g_date_time_unref(now);

        do {
            if (suffix == 0) {
                base = g_strdup_printf("y2kbox-log-%s", timestamp);
            } else {
                base = g_strdup_printf("y2kbox-log-%s-%u",
                                       timestamp, suffix);
            }
            filename = g_strconcat(base, ".log.gz", NULL);
            errno = 0;
            if (y2kbox_diag_log_start(filename)) {
                break;
            }
            saved_errno = errno;
            g_free(filename);
            g_free(base);
            filename = NULL;
            base = NULL;
            if (saved_errno == EEXIST) {
                suffix++;
                continue;
            }
            g_free(timestamp);
            error_report("Could not create diagnostic capture file: %s",
                         strerror(saved_errno));
            return;
        } while (true);
        g_free(timestamp);

        /*
         * Capture any incidental raw stderr / error_report() lines into a
         * companion temp file during the interval so hot diagnostic streams
         * never touch stderr syscalls, then fold it into the .log.gz on stop.
         */
        if (sdl_log_capture_saved_stderr >= 0 &&
            sdl_log_capture_stderr_stream >= 0) {
            stderr_filename = g_strconcat(base, ".stderr.tmp", NULL);
            stderr_fd = g_open(stderr_filename, flags, 0666);
            if (stderr_fd >= 0) {
                fflush(stderr);
                if (dup2(stderr_fd, sdl_log_capture_stderr_stream) == 0 &&
                    (sdl_log_capture_stderr_stream == STDERR_FILENO ||
                     dup2(stderr_fd, STDERR_FILENO) == 0)) {
                    clearerr(stderr);
                    sdl_log_capture_stderr_redirected = true;
                } else {
                    dup2(sdl_log_capture_saved_stderr,
                         sdl_log_capture_stderr_stream);
                    dup2(sdl_log_capture_saved_stderr, STDERR_FILENO);
                    g_unlink(stderr_filename);
                    g_clear_pointer(&stderr_filename, g_free);
                }
                g_close(stderr_fd, NULL);
            } else {
                g_clear_pointer(&stderr_filename, g_free);
            }
        }
        g_free(base);

        if (!object_property_set_bool(vmvga, "debug-log", true, &err)) {
            sdl_log_capture_restore_stderr();
            if (stderr_filename) {
                g_unlink(stderr_filename);
                g_free(stderr_filename);
            }
            y2kbox_diag_log_finish();
            error_report_err(err);
            g_free(filename);
            return;
        }
        qemu_perf_stats_start();
        y2kbox_diag_log_printf_guaranteed(
            "Y2KBOX-DIAG capture_mode=detailed format=stream_gz_v2 "
            "auto_stop_ms=%u\n",
            (unsigned)SDL_LOG_CAPTURE_LIMIT_MS);
#if defined(CONFIG_PNG) && defined(CONFIG_PIXMAN)
        y2kbox_diag_log_printf_guaranteed(
            "Y2KBOX-DIAG pixel_snapshot=one_png_on_stop "
            "source=cpu-display-surface\n");
#else
        y2kbox_diag_log_printf_guaranteed(
            "Y2KBOX-DIAG pixel_snapshot=unavailable "
            "reason=PNG_or_PIXMAN_disabled\n");
#endif
        sdl_log_capture_filename = filename;
        sdl_log_capture_stderr_filename = stderr_filename;
        sdl_log_capture_console = scon;
        sdl_log_capture_enabled = true;
        if (!sdl_log_capture_timer) {
            sdl_log_capture_timer = timer_new_ms(QEMU_CLOCK_REALTIME,
                                                 sdl_log_capture_timeout,
                                                 NULL);
        }
        timer_mod(sdl_log_capture_timer,
                  qemu_clock_get_ms(QEMU_CLOCK_REALTIME) +
                  SDL_LOG_CAPTURE_LIMIT_MS);
    } else {
        if (sdl_log_capture_timer) {
            timer_del(sdl_log_capture_timer);
        }
        if (!object_property_set_bool(vmvga, "debug-log", false, &err)) {
            error_report_err(err);
            if (sdl_log_capture_timer) {
                timer_mod(sdl_log_capture_timer,
                          qemu_clock_get_ms(QEMU_CLOCK_REALTIME) +
                          SDL_LOG_CAPTURE_LIMIT_MS);
            }
            return;
        }
        qemu_perf_stats_stop();
        sdl_log_capture_restore_stderr();
        if (sdl_log_capture_stderr_filename) {
            y2kbox_diag_log_append_file(sdl_log_capture_stderr_filename,
                                        "Y2KBOX-STDERR");
            g_unlink(sdl_log_capture_stderr_filename);
            g_clear_pointer(&sdl_log_capture_stderr_filename, g_free);
        }
        if (sdl_log_capture_filename) {
#if defined(CONFIG_PNG) && defined(CONFIG_PIXMAN)
            sdl_log_capture_snapshot_result(
                sdl_save_log_capture_png(
                    sdl_log_capture_filename,
                    sdl_log_capture_console != NULL ? sdl_log_capture_console :
                                                       scon) ?
                "saved" : "not-saved");
#else
            error_report("Diagnostic PNG snapshot unavailable: "
                         "this build was configured without libpng or Pixman.");
            sdl_log_capture_snapshot_result("unavailable");
#endif
        }
        y2kbox_diag_log_finish();
        sdl_log_capture_enabled = false;
        sdl_log_capture_hotkey_maybe_unlatch();
        sdl_log_capture_console = NULL;
        g_clear_pointer(&sdl_log_capture_filename, g_free);
    }

    sdl_update_caption(scon);
}

static void sdl_update_caption(struct sdl2_console *scon)
{
    char win_title[1024];
    char icon_title[1024];
    char log_status[160] = "";
    char fullscreen_status[96] = "";
    char stopped_status[32] = "";
    char grab_status[96] = "";
    const char *hotkey = sdl_log_capture_hotkey();
    const char *fullscreen_hotkey = sdl_fullscreen_hotkey();
    Object *vmvga;
    bool debug_available = sdl_debug_mode_enabled(&vmvga);

    if (!runstate_is_running()) {
        pstrcpy(stopped_status, sizeof(stopped_status), " [Stopped]");
    }

    /*
     * Input-grab controls are SDL window controls, so keep their hint visible
     * independently of whether the guest machine is running.
     */
    if (gui_grab) {
        if (alt_grab) {
#ifdef CONFIG_DARWIN
            pstrcpy(grab_status, sizeof(grab_status),
                    " - Press ⌃⌥⇧G to exit grab");
#else
            pstrcpy(grab_status, sizeof(grab_status),
                    " - Press Ctrl-Alt-Shift-G to exit grab");
#endif
        } else if (ctrl_grab) {
            pstrcpy(grab_status, sizeof(grab_status),
                    " - Press Right-Ctrl-G to exit grab");
        } else {
#ifdef CONFIG_DARWIN
            pstrcpy(grab_status, sizeof(grab_status),
                    " - Press ⌃⌥G to exit grab");
#else
            pstrcpy(grab_status, sizeof(grab_status),
                    " - Press Ctrl-Alt-G to exit grab");
#endif
        }
    }

    if (!gui_fullscreen) {
        snprintf(fullscreen_status, sizeof(fullscreen_status),
                 " - %s for fullscreen", fullscreen_hotkey);
    } else {
        snprintf(fullscreen_status, sizeof(fullscreen_status),
                 " - %s to exit fullscreen", fullscreen_hotkey);
    }

    if (y2kbox_preferences_get_diagnostic_mode() ==
        Y2KBOX_DIAGNOSTIC_CDVD_ATAPI) {
        snprintf(log_status, sizeof(log_status),
                 " - CDVD-ATAPI tracing enabled (atapi.log)");
    } else if (debug_available && sdl_log_capture_enabled) {
        snprintf(log_status, sizeof(log_status),
                 " - Diagnostic logging (auto-stops at 5s; %s to stop early)",
                 hotkey);
    } else if (debug_available) {
        snprintf(log_status, sizeof(log_status),
                 " - %s to start diagnostic logging (5s detailed)", hotkey);
    }

    if (qemu_name) {
        snprintf(win_title, sizeof(win_title), "Y2KBox (%s-%d)%s%s%s%s", qemu_name,
                 scon->idx, stopped_status, grab_status, fullscreen_status,
                 log_status);
        snprintf(icon_title, sizeof(icon_title), "Y2KBox (%s)", qemu_name);
    } else {
        snprintf(win_title, sizeof(win_title), "Y2KBox%s%s%s%s", stopped_status,
                 grab_status, fullscreen_status, log_status);
        snprintf(icon_title, sizeof(icon_title), "Y2KBox");
    }

    if (scon->real_window) {
        SDL_SetWindowTitle(scon->real_window, win_title);
    }
}

static void sdl_hide_cursor(struct sdl2_console *scon)
{
    if (scon->opts->has_show_cursor && scon->opts->show_cursor) {
        return;
    }

    SDL_ShowCursor(SDL_DISABLE);
    SDL_SetCursor(sdl_cursor_hidden);

    if (!qemu_input_is_absolute(scon->dcl.con)) {
        SDL_SetRelativeMouseMode(SDL_TRUE);
    }
}

static void sdl_warp_guest_cursor(struct sdl2_console *scon, int x, int y)
{
    int scr_w, scr_h;
    int surf_w, surf_h;
    int wx = x;
    int wy = y;

    if (!scon->real_window) {
        return;
    }

    SDL_GetWindowSize(scon->real_window, &scr_w, &scr_h);
    if (scon->surface && scr_w > 0 && scr_h > 0) {
        surf_w = surface_width(scon->surface);
        surf_h = surface_height(scon->surface);
        if (surf_w > 0 && surf_h > 0) {
            SDL_Rect vp;

            sdl_get_viewport(scr_w, scr_h, surf_w, surf_h, &vp);
            wx = vp.x + (int)(((int64_t)x * vp.w + vp.w / 2) / surf_w);
            wy = vp.y + (int)(((int64_t)y * vp.h + vp.h / 2) / surf_h);
        }
    }
    if (scr_w > 0) {
        wx = MAX(0, MIN(wx, scr_w - 1));
    }
    if (scr_h > 0) {
        wy = MAX(0, MIN(wy, scr_h - 1));
    }
    SDL_WarpMouseInWindow(scon->real_window, wx, wy);
}

static void sdl_show_cursor(struct sdl2_console *scon)
{
    if (scon->opts->has_show_cursor && scon->opts->show_cursor) {
        return;
    }

    if (!qemu_input_is_absolute(scon->dcl.con)) {
        SDL_SetRelativeMouseMode(SDL_FALSE);
    }

    if (guest_cursor && guest_sprite &&
        (gui_grab || qemu_input_is_absolute(scon->dcl.con) || absolute_enabled)) {
        SDL_SetCursor(guest_sprite);
    } else {
        SDL_SetCursor(sdl_cursor_normal);
    }

    SDL_ShowCursor(SDL_ENABLE);
}

static void sdl_grab_start(struct sdl2_console *scon)
{
    QemuConsole *con = scon ? scon->dcl.con : NULL;

    if (!con || !qemu_console_is_graphic(con)) {
        return;
    }
    /*
     * If the application is not active, do not try to enter grab state. This
     * prevents 'SDL_WM_GrabInput(SDL_GRAB_ON)' from blocking all the
     * application (SDL bug).
     */
    if (!(SDL_GetWindowFlags(scon->real_window) & SDL_WINDOW_INPUT_FOCUS)) {
        return;
    }
    if (guest_cursor) {
        SDL_SetCursor(guest_sprite ? guest_sprite : sdl_cursor_normal);
        if (!qemu_input_is_absolute(scon->dcl.con) && !absolute_enabled) {
            sdl_warp_guest_cursor(scon, guest_x, guest_y);
        }
    } else {
        sdl_hide_cursor(scon);
    }
    SDL_SetWindowGrab(scon->real_window, SDL_TRUE);
    gui_grab = 1;
    sdl_update_caption(scon);
}

static void sdl_grab_end(struct sdl2_console *scon)
{
    SDL_SetWindowGrab(scon->real_window, SDL_FALSE);
    gui_grab = 0;
    sdl_show_cursor(scon);
    sdl_update_caption(scon);
}

static void absolute_mouse_grab(struct sdl2_console *scon)
{
    int mouse_x, mouse_y;
    int scr_w, scr_h;

    if (!scon || !scon->real_window) {
        return;
    }
    SDL_GetMouseState(&mouse_x, &mouse_y);
    SDL_GetWindowSize(scon->real_window, &scr_w, &scr_h);
    if (mouse_x > 0 && mouse_x < scr_w - 1 &&
        mouse_y > 0 && mouse_y < scr_h - 1) {
        sdl_grab_start(scon);
    }
}

static void sdl_mouse_mode_change_main(void)
{
    if (!sdl2_console || sdl2_num_outputs <= 0) {
        return;
    }
    if (qemu_input_is_absolute(sdl2_console[0].dcl.con)) {
        if (!absolute_enabled) {
            absolute_enabled = 1;
            SDL_SetRelativeMouseMode(SDL_FALSE);
            absolute_mouse_grab(&sdl2_console[0]);
        }
    } else if (absolute_enabled) {
        if (!gui_fullscreen) {
            sdl_grab_end(&sdl2_console[0]);
        }
        absolute_enabled = 0;
    }
}

static void sdl_mouse_mode_change(Notifier *notify, void *data)
{
    if (!sdl2_console || sdl2_num_outputs <= 0) {
        return;
    }
    if (!sdl2_on_main_thread()) {
        sdl2_deferred_queue_mouse_mode(&sdl2_console[0].deferred);
        sdl2_schedule_main_thread_bh(&sdl2_console[0]);
        return;
    }
    sdl2_console[0].deferred.pending_mouse_mode = false;
    sdl_mouse_mode_change_main();
}

static void sdl_send_mouse_event(struct sdl2_console *scon, int dx, int dy,
                                 int x, int y, int state)
{
    static uint32_t bmap[INPUT_BUTTON__MAX] = {
        [INPUT_BUTTON_LEFT]       = SDL_BUTTON(SDL_BUTTON_LEFT),
        [INPUT_BUTTON_MIDDLE]     = SDL_BUTTON(SDL_BUTTON_MIDDLE),
        [INPUT_BUTTON_RIGHT]      = SDL_BUTTON(SDL_BUTTON_RIGHT),
        [INPUT_BUTTON_SIDE]       = SDL_BUTTON(SDL_BUTTON_X1),
        [INPUT_BUTTON_EXTRA]      = SDL_BUTTON(SDL_BUTTON_X2)
    };
    static uint32_t prev_state;

    if (prev_state != state) {
        qemu_input_update_buttons(scon->dcl.con, bmap, prev_state, state);
        prev_state = state;
    }

    if (qemu_input_is_absolute(scon->dcl.con)) {
        qemu_input_queue_abs(scon->dcl.con, INPUT_AXIS_X,
                             x, 0, surface_width(scon->surface));
        qemu_input_queue_abs(scon->dcl.con, INPUT_AXIS_Y,
                             y, 0, surface_height(scon->surface));
    } else {
        if (guest_cursor) {
            x -= guest_x;
            y -= guest_y;
            guest_x += x;
            guest_y += y;
            dx = x;
            dy = y;
        }
        qemu_input_queue_rel(scon->dcl.con, INPUT_AXIS_X, dx);
        qemu_input_queue_rel(scon->dcl.con, INPUT_AXIS_Y, dy);
    }
    qemu_input_event_sync();
}

static void toggle_full_screen(struct sdl2_console *scon)
{
    gui_fullscreen = !gui_fullscreen;
    if (gui_fullscreen) {
        SDL_SetWindowFullscreen(scon->real_window,
                                SDL_WINDOW_FULLSCREEN_DESKTOP);
        gui_saved_grab = gui_grab;
        sdl_grab_start(scon);
    } else {
        if (!gui_saved_grab) {
            sdl_grab_end(scon);
        }
        SDL_SetWindowFullscreen(scon->real_window, 0);
        if (scon->surface) {
            sdl2_resize_note_surface_size(&scon->deferred,
                                          surface_width(scon->surface),
                                          surface_height(scon->surface));
        }
        sdl2_window_resize(scon);
    }
    sdl_update_caption(scon);
    sdl2_redraw(scon);
}

static int get_mod_state(void)
{
    SDL_Keymod mod = SDL_GetModState();

    if (alt_grab) {
        return (mod & (gui_grab_code | KMOD_LSHIFT)) ==
            (gui_grab_code | KMOD_LSHIFT);
    } else if (ctrl_grab) {
        return (mod & KMOD_RCTRL) == KMOD_RCTRL;
    } else {
        return (mod & gui_grab_code) == gui_grab_code;
    }
}

static bool sdl2_is_host_hotkey(const SDL_KeyboardEvent *key)
{
    if (key->repeat || !get_mod_state()) {
        return false;
    }

    switch (key->keysym.scancode) {
    case SDL_SCANCODE_F:
    case SDL_SCANCODE_G:
    case SDL_SCANCODE_L:
    case SDL_SCANCODE_0:
    case SDL_SCANCODE_2:
    case SDL_SCANCODE_3:
    case SDL_SCANCODE_4:
    case SDL_SCANCODE_5:
    case SDL_SCANCODE_6:
    case SDL_SCANCODE_7:
    case SDL_SCANCODE_8:
    case SDL_SCANCODE_9:
        return true;
    default:
        return false;
    }
}

static void handle_keydown(SDL_Event *ev)
{
    int win;
    struct sdl2_console *scon = get_scon_from_window(ev->key.windowID);
    int gui_key_modifier_pressed = get_mod_state();

    if (!scon) {
        return;
    }

    scon->gui_keysym = false;

    if (!scon->ignore_hotkeys && gui_key_modifier_pressed && !ev->key.repeat) {
        switch (ev->key.keysym.scancode) {
        case SDL_SCANCODE_2:
        case SDL_SCANCODE_3:
        case SDL_SCANCODE_4:
        case SDL_SCANCODE_5:
        case SDL_SCANCODE_6:
        case SDL_SCANCODE_7:
        case SDL_SCANCODE_8:
        case SDL_SCANCODE_9:
            if (gui_grab) {
                sdl_grab_end(scon);
            }

            win = ev->key.keysym.scancode - SDL_SCANCODE_1;
            if (win < sdl2_num_outputs) {
                sdl2_console[win].hidden = !sdl2_console[win].hidden;
                if (sdl2_console[win].real_window) {
                    if (sdl2_console[win].hidden) {
                        SDL_HideWindow(sdl2_console[win].real_window);
                    } else {
                        SDL_ShowWindow(sdl2_console[win].real_window);
                    }
                }
                sdl2_release_modifiers(scon);
                scon->gui_keysym = true;
            }
            break;
        case SDL_SCANCODE_F:
            toggle_full_screen(scon);
            scon->gui_keysym = true;
            break;
        case SDL_SCANCODE_G:
            scon->gui_keysym = true;
            if (!gui_grab) {
                sdl_grab_start(scon);
            } else if (!gui_fullscreen) {
                sdl_grab_end(scon);
            }
            break;
        case SDL_SCANCODE_L:
            scon->gui_keysym = true;
            if (!sdl_log_capture_hotkey_latched) {
                sdl_toggle_log_capture(scon);
                sdl_log_capture_hotkey_latched = true;
            }
            break;
        case SDL_SCANCODE_0:
            sdl2_window_resize(scon);
            if (!scon->opengl) {
                /* re-create scon->texture */
                sdl2_2d_switch(&scon->dcl, scon->surface);
            }
            scon->gui_keysym = true;
            break;
#if 0
        case SDL_SCANCODE_KP_PLUS:
        case SDL_SCANCODE_KP_MINUS:
            if (!gui_fullscreen) {
                int scr_w, scr_h;
                int width, height;
                SDL_GetWindowSize(scon->real_window, &scr_w, &scr_h);

                width = MAX(scr_w + (ev->key.keysym.scancode ==
                                     SDL_SCANCODE_KP_PLUS ? 50 : -50),
                            160);
                height = (surface_height(scon->surface) * width) /
                    surface_width(scon->surface);
                fprintf(stderr, "%s: scale to %dx%d\n",
                        __func__, width, height);
                sdl_scale(scon, width, height);
                sdl2_redraw(scon);
                scon->gui_keysym = true;
            }
#endif
        default:
            break;
        }
    }
    if (!scon->gui_keysym) {
        sdl2_process_key(scon, &ev->key);
    }
}

static void handle_keyup(SDL_Event *ev)
{
    struct sdl2_console *scon = get_scon_from_window(ev->key.windowID);

    if (!scon) {
        return;
    }

    scon->ignore_hotkeys = false;
    sdl2_process_key(scon, &ev->key);
    sdl_log_capture_hotkey_maybe_unlatch();
}

static void handle_textinput(SDL_Event *ev)
{
    struct sdl2_console *scon = get_scon_from_window(ev->text.windowID);
    QemuConsole *con = scon ? scon->dcl.con : NULL;

    if (!con) {
        return;
    }

    if (!scon->gui_keysym && QEMU_IS_TEXT_CONSOLE(con)) {
        qemu_text_console_put_string(QEMU_TEXT_CONSOLE(con), ev->text.text, strlen(ev->text.text));
    }
}

static void handle_mousemotion(SDL_Event *ev)
{
    int max_x, max_y;
    struct sdl2_console *scon = get_scon_from_window(ev->motion.windowID);
    int scr_w, scr_h, surf_w, surf_h, x, y, dx, dy;
    bool logical_coords;

    if (!scon || !qemu_console_is_graphic(scon->dcl.con) || !scon->surface) {
        return;
    }

    surf_w = surface_width(scon->surface);
    surf_h = surface_height(scon->surface);
    if (surf_w <= 0 || surf_h <= 0) {
        return;
    }

    /* sdl2-2d configures SDL_RenderSetLogicalSize(surf_w, surf_h), so SDL2's
     * event watcher already translates motion/button coordinates into surface
     * space (including fullscreen letterboxing/pillarboxing). */
    logical_coords = !scon->opengl && scon->real_renderer;
    SDL_GetWindowSize(scon->real_window, &scr_w, &scr_h);
    if (qemu_input_is_absolute(scon->dcl.con) || absolute_enabled) {
        max_x = (logical_coords ? surf_w : scr_w) - 1;
        max_y = (logical_coords ? surf_h : scr_h) - 1;
        if (gui_grab && !gui_fullscreen
            && (ev->motion.x <= 0 || ev->motion.y <= 0 ||
                ev->motion.x >= max_x || ev->motion.y >= max_y)) {
            sdl_grab_end(scon);
        }
        if (!gui_grab &&
            (ev->motion.x > 0 && ev->motion.x < max_x &&
             ev->motion.y > 0 && ev->motion.y < max_y)) {
            sdl_grab_start(scon);
        }
    }

    if (logical_coords) {
        x = MAX(0, MIN(ev->motion.x, surf_w - 1));
        y = MAX(0, MIN(ev->motion.y, surf_h - 1));
        dx = ev->motion.xrel;
        dy = ev->motion.yrel;
    } else {
        SDL_Rect vp;

        sdl_get_viewport(scr_w, scr_h, surf_w, surf_h, &vp);
        x = (int)((int64_t)(ev->motion.x - vp.x) * surf_w / vp.w);
        y = (int)((int64_t)(ev->motion.y - vp.y) * surf_h / vp.h);
        x = MAX(0, MIN(x, surf_w - 1));
        y = MAX(0, MIN(y, surf_h - 1));
        if (SDL_GetRelativeMouseMode()) {
            dx = ev->motion.xrel;
            dy = ev->motion.yrel;
        } else {
            dx = (int)((int64_t)ev->motion.xrel * surf_w / vp.w);
            dy = (int)((int64_t)ev->motion.yrel * surf_h / vp.h);
        }
    }

    if (gui_grab || qemu_input_is_absolute(scon->dcl.con) || absolute_enabled) {
        sdl_send_mouse_event(scon, dx, dy, x, y, ev->motion.state);
    }
}

static void handle_mousebutton(SDL_Event *ev)
{
    int buttonstate = SDL_GetMouseState(NULL, NULL);
    SDL_MouseButtonEvent *bev;
    struct sdl2_console *scon = get_scon_from_window(ev->button.windowID);
    int surf_w, surf_h, x, y;

    if (!scon || !qemu_console_is_graphic(scon->dcl.con) || !scon->surface) {
        return;
    }

    surf_w = surface_width(scon->surface);
    surf_h = surface_height(scon->surface);
    if (surf_w <= 0 || surf_h <= 0) {
        return;
    }

    bev = &ev->button;
    if (!scon->opengl && scon->real_renderer) {
        x = MAX(0, MIN(bev->x, surf_w - 1));
        y = MAX(0, MIN(bev->y, surf_h - 1));
    } else {
        int scr_w, scr_h;
        SDL_Rect vp;

        SDL_GetWindowSize(scon->real_window, &scr_w, &scr_h);
        sdl_get_viewport(scr_w, scr_h, surf_w, surf_h, &vp);
        x = (int)((int64_t)(bev->x - vp.x) * surf_w / vp.w);
        y = (int)((int64_t)(bev->y - vp.y) * surf_h / vp.h);
        x = MAX(0, MIN(x, surf_w - 1));
        y = MAX(0, MIN(y, surf_h - 1));
    }

    if (!gui_grab && !qemu_input_is_absolute(scon->dcl.con)) {
        if (ev->type == SDL_MOUSEBUTTONUP && bev->button == SDL_BUTTON_LEFT) {
            /* start grabbing all events */
            sdl_grab_start(scon);
        }
    } else {
        if (ev->type == SDL_MOUSEBUTTONDOWN) {
            buttonstate |= SDL_BUTTON(bev->button);
        } else {
            buttonstate &= ~SDL_BUTTON(bev->button);
        }
        sdl_send_mouse_event(scon, 0, 0, x, y, buttonstate);
    }
}

static void handle_mousewheel(SDL_Event *ev)
{
    struct sdl2_console *scon = get_scon_from_window(ev->wheel.windowID);
    SDL_MouseWheelEvent *wev = &ev->wheel;
    InputButton btn;

    if (!scon || !qemu_console_is_graphic(scon->dcl.con)) {
        return;
    }

    if (wev->y > 0) {
        btn = INPUT_BUTTON_WHEEL_UP;
    } else if (wev->y < 0) {
        btn = INPUT_BUTTON_WHEEL_DOWN;
    } else if (wev->x < 0) {
        btn = INPUT_BUTTON_WHEEL_RIGHT;
    } else if (wev->x > 0) {
        btn = INPUT_BUTTON_WHEEL_LEFT;
    } else {
        return;
    }

    qemu_input_queue_btn(scon->dcl.con, btn, true);
    qemu_input_event_sync();
    qemu_input_queue_btn(scon->dcl.con, btn, false);
    qemu_input_event_sync();
}

static void handle_windowevent(SDL_Event *ev)
{
    struct sdl2_console *scon = get_scon_from_window(ev->window.windowID);
    bool allow_close = true;

    if (!scon) {
        return;
    }

    switch (ev->window.event) {
    case SDL_WINDOWEVENT_RESIZED:
    case SDL_WINDOWEVENT_SIZE_CHANGED:
        /*
         * The guest surface owns windowed dimensions. Host window-manager
         * size changes must never feed back into guest display geometry.
         * Reassert the guest size if a window manager changes it anyway.
         */
        if (scon->surface &&
            sdl2_resize_should_reassert(&scon->deferred, gui_fullscreen,
                                        ev->window.data1, ev->window.data2,
                                        surface_width(scon->surface),
                                        surface_height(scon->surface))) {
            sdl2_window_resize(scon);
        }
        sdl2_redraw(scon);
        break;
    case SDL_WINDOWEVENT_EXPOSED:
        sdl2_redraw(scon);
        break;
    case SDL_WINDOWEVENT_FOCUS_GAINED:
        /* fall through */
    case SDL_WINDOWEVENT_ENTER:
        scon->present_dirty = true;
        if (!gui_grab && (qemu_input_is_absolute(scon->dcl.con) || absolute_enabled)) {
            absolute_mouse_grab(scon);
        }
        /* If a new console window opened using a hotkey receives the
         * focus, SDL sends another KEYDOWN event to the new window,
         * closing the console window immediately after.
         *
         * Work around this by ignoring further hotkey events until a
         * key is released.
         */
        scon->ignore_hotkeys = get_mod_state();
        break;
    case SDL_WINDOWEVENT_LEAVE:
        scon->present_dirty = true;
        break;
    case SDL_WINDOWEVENT_FOCUS_LOST:
        scon->present_dirty = true;
        sdl_log_hotkey_lctrl_down = false;
        sdl_log_hotkey_lalt_down = false;
        sdl_log_hotkey_lshift_down = false;
        sdl_log_hotkey_rctrl_down = false;
        sdl_log_hotkey_l_down = false;
        sdl_log_capture_hotkey_maybe_unlatch();
        if (gui_grab && !gui_fullscreen) {
            sdl_grab_end(scon);
        }
        break;
    case SDL_WINDOWEVENT_RESTORED:
        scon->present_dirty = true;
        qemu_console_listener_set_refresh(&scon->dcl, GUI_REFRESH_INTERVAL_DEFAULT);
        break;
    case SDL_WINDOWEVENT_MINIMIZED:
        qemu_console_listener_set_refresh(&scon->dcl, 500);
        break;
    case SDL_WINDOWEVENT_CLOSE:
        if (qemu_console_is_graphic(scon->dcl.con)) {
            if (scon->opts->has_window_close && !scon->opts->window_close) {
                allow_close = false;
            }
            if (allow_close) {
                shutdown_action = SHUTDOWN_ACTION_POWEROFF;
                qemu_system_shutdown_request(SHUTDOWN_CAUSE_HOST_UI);
            }
        } else {
            SDL_HideWindow(scon->real_window);
            scon->hidden = true;
        }
        break;
    case SDL_WINDOWEVENT_SHOWN:
        scon->hidden = false;
        scon->present_dirty = true;
        break;
    case SDL_WINDOWEVENT_HIDDEN:
        scon->hidden = true;
        break;
    }
}

void sdl2_poll_events(struct sdl2_console *scon)
{
    SDL_Event ev1, *ev = &ev1;
    bool allow_close = true;
    int idle = 1;
    int events_polled = 0;

    if (scon->last_vm_running != runstate_is_running()) {
        scon->last_vm_running = runstate_is_running();
        sdl_update_caption(scon);
        scon->present_dirty = true;
    }

    while (events_polled < SDL2_MAX_EVENTS_PER_POLL && SDL_PollEvent(ev)) {
        events_polled++;
        bool ui_mouse_before = y2kbox_ui_wants_capture_mouse();
        bool ui_kbd_before = y2kbox_ui_wants_capture_keyboard();
        bool ui_overlay_before = y2kbox_ui_has_active_overlay();

        /* Give the in-process frontend first access, as Xemu does. */
        y2kbox_ui_process_event(ev);

        switch (ev->type) {
        case SDL_KEYDOWN:
            idle = 0;
            if ((ui_kbd_before || ui_overlay_before ||
                 y2kbox_ui_wants_capture_keyboard() ||
                 y2kbox_ui_has_active_overlay()) &&
                sdl2_num_outputs > 0 && sdl2_console[0].ui_present_frames < 3) {
                sdl2_console[0].ui_present_frames = 3;
            }
            sdl_log_capture_hotkey_update(&ev->key, true);
            if (y2kbox_ui_wants_capture_keyboard() &&
                !sdl2_is_host_hotkey(&ev->key)) {
                if (ev->key.keysym.scancode >= 0 &&
                    ev->key.keysym.scancode < SDL_NUM_SCANCODES) {
                    sdl2_ui_suppressed_keys[ev->key.keysym.scancode] = true;
                }
                break;
            }
            handle_keydown(ev);
            break;
        case SDL_KEYUP:
            idle = 0;
            if ((ui_kbd_before || ui_overlay_before ||
                 y2kbox_ui_wants_capture_keyboard() ||
                 y2kbox_ui_has_active_overlay()) &&
                sdl2_num_outputs > 0 && sdl2_console[0].ui_present_frames < 3) {
                sdl2_console[0].ui_present_frames = 3;
            }
            sdl_log_capture_hotkey_update(&ev->key, false);
            if (ev->key.keysym.scancode >= 0 &&
                ev->key.keysym.scancode < SDL_NUM_SCANCODES &&
                sdl2_ui_suppressed_keys[ev->key.keysym.scancode]) {
                struct sdl2_console *event_scon =
                    get_scon_from_window(ev->key.windowID);
                sdl2_ui_suppressed_keys[ev->key.keysym.scancode] = false;
                if (event_scon) {
                    event_scon->ignore_hotkeys = false;
                }
                sdl_log_capture_hotkey_maybe_unlatch();
                break;
            }
            handle_keyup(ev);
            break;
        case SDL_TEXTINPUT:
            idle = 0;
            if ((ui_kbd_before || ui_overlay_before ||
                 y2kbox_ui_wants_capture_keyboard() ||
                 y2kbox_ui_has_active_overlay()) &&
                sdl2_num_outputs > 0 && sdl2_console[0].ui_present_frames < 3) {
                sdl2_console[0].ui_present_frames = 3;
            }
            if (!y2kbox_ui_wants_capture_keyboard()) {
                handle_textinput(ev);
            }
            break;
        case SDL_QUIT:
            if (scon->opts->has_window_close && !scon->opts->window_close) {
                allow_close = false;
            }
            if (allow_close) {
                shutdown_action = SHUTDOWN_ACTION_POWEROFF;
                qemu_system_shutdown_request(SHUTDOWN_CAUSE_HOST_UI);
            }
            break;
        case SDL_MOUSEMOTION:
            idle = 0;
            if ((ui_mouse_before || ui_overlay_before ||
                 y2kbox_ui_wants_capture_mouse() ||
                 y2kbox_ui_has_active_overlay()) &&
                sdl2_num_outputs > 0 && sdl2_console[0].ui_present_frames < 3) {
                sdl2_console[0].ui_present_frames = 3;
            }
            if (!y2kbox_ui_wants_capture_mouse()) {
                handle_mousemotion(ev);
            }
            break;
        case SDL_MOUSEBUTTONDOWN:
            idle = 0;
            if ((ui_mouse_before || ui_overlay_before ||
                 y2kbox_ui_wants_capture_mouse() ||
                 y2kbox_ui_has_active_overlay()) &&
                sdl2_num_outputs > 0 && sdl2_console[0].ui_present_frames < 3) {
                sdl2_console[0].ui_present_frames = 3;
            }
            if (y2kbox_ui_wants_capture_mouse()) {
                sdl2_ui_suppressed_mouse_buttons |= SDL_BUTTON(ev->button.button);
            } else {
                handle_mousebutton(ev);
            }
            break;
        case SDL_MOUSEBUTTONUP:
            idle = 0;
            if ((ui_mouse_before || ui_overlay_before ||
                 y2kbox_ui_wants_capture_mouse() ||
                 y2kbox_ui_has_active_overlay()) &&
                sdl2_num_outputs > 0 && sdl2_console[0].ui_present_frames < 3) {
                sdl2_console[0].ui_present_frames = 3;
            }
            if (sdl2_ui_suppressed_mouse_buttons & SDL_BUTTON(ev->button.button)) {
                sdl2_ui_suppressed_mouse_buttons &= ~SDL_BUTTON(ev->button.button);
            } else {
                handle_mousebutton(ev);
            }
            break;
        case SDL_MOUSEWHEEL:
            idle = 0;
            if ((ui_mouse_before || ui_overlay_before ||
                 y2kbox_ui_wants_capture_mouse() ||
                 y2kbox_ui_has_active_overlay()) &&
                sdl2_num_outputs > 0 && sdl2_console[0].ui_present_frames < 3) {
                sdl2_console[0].ui_present_frames = 3;
            }
            if (!y2kbox_ui_wants_capture_mouse()) {
                handle_mousewheel(ev);
            }
            break;
        case SDL_WINDOWEVENT:
            if (ev->window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                memset(sdl2_ui_suppressed_keys, 0,
                       sizeof(sdl2_ui_suppressed_keys));
                sdl2_ui_suppressed_mouse_buttons = 0;
            }
            handle_windowevent(ev);
            break;
        default:
            break;
        }
    }
    if (events_polled >= SDL2_MAX_EVENTS_PER_POLL) {
        idle = 0;
    }

    if (!(scon->real_window &&
          (SDL_GetWindowFlags(scon->real_window) & SDL_WINDOW_MINIMIZED))) {
        bool display_active = scon->display_activity || scon->present_dirty ||
                              scon->updates != 0;

        scon->display_activity = false;
        scon->dcl.update_interval = sdl2_refresh_update_interval(
            &scon->idle_counter, SDL2_MAX_IDLE_COUNT,
            &scon->display_idle_counter,
            idle != 0, display_active,
            GUI_REFRESH_INTERVAL_DEFAULT);
    } else {
        scon->display_activity = false;
    }
}

static void sdl_mouse_warp_main(DisplayChangeListener *dcl,
                                int x, int y, bool on)
{
    struct sdl2_console *scon = container_of(dcl, struct sdl2_console, dcl);
    bool was_guest_cursor = guest_cursor;

    if (!qemu_console_is_graphic(scon->dcl.con)) {
        return;
    }

    guest_cursor = on;
    guest_x = x;
    guest_y = y;

    if (on) {
        if (!was_guest_cursor) {
            sdl_show_cursor(scon);
        }
        if (gui_grab || qemu_input_is_absolute(scon->dcl.con) || absolute_enabled) {
            SDL_SetCursor(guest_sprite ? guest_sprite : sdl_cursor_normal);
            if (!qemu_input_is_absolute(scon->dcl.con) && !absolute_enabled) {
                sdl_warp_guest_cursor(scon, x, y);
            }
        }
    } else if (gui_grab) {
        sdl_hide_cursor(scon);
    }
}

static void sdl_mouse_warp(DisplayChangeListener *dcl,
                           int x, int y, bool on)
{
    struct sdl2_console *scon = container_of(dcl, struct sdl2_console, dcl);

    if (!sdl2_on_main_thread()) {
        sdl2_deferred_queue_mouse_warp(&scon->deferred, x, y, on);
        sdl2_schedule_main_thread_bh(scon);
        return;
    }
    scon->deferred.pending_mouse_warp = false;
    sdl_mouse_warp_main(dcl, x, y, on);
}

static void sdl_mouse_define_main(DisplayChangeListener *dcl,
                                  QEMUCursor *c)
{
    int hot_x;
    int hot_y;

    if (guest_sprite) {
        SDL_FreeCursor(guest_sprite);
        guest_sprite = NULL;
    }

    if (guest_sprite_surface) {
        SDL_FreeSurface(guest_sprite_surface);
        guest_sprite_surface = NULL;
    }

    if (!c || c->width <= 0 || c->height <= 0) {
        return;
    }

    guest_sprite_surface =
        SDL_CreateRGBSurfaceFrom(c->data, c->width, c->height, 32, c->width * 4,
                                 0xff0000, 0x00ff00, 0xff, 0xff000000);

    if (!guest_sprite_surface) {
        fprintf(stderr, "Failed to make rgb surface from %p\n", c);
        return;
    }
    hot_x = c->hot_x >= c->width ? c->width - 1 : (int)c->hot_x;
    hot_y = c->hot_y >= c->height ? c->height - 1 : (int)c->hot_y;
    guest_sprite = SDL_CreateColorCursor(guest_sprite_surface,
                                         hot_x, hot_y);
    /*
     * SDL_CreateColorCursor copies the pixel buffer immediately; free the
     * wrapper surface now so it never retains a dangling pointer to c->data.
     */
    SDL_FreeSurface(guest_sprite_surface);
    guest_sprite_surface = NULL;
    if (!guest_sprite) {
        fprintf(stderr, "Failed to make color cursor from %p\n", c);
        return;
    }
    if (guest_cursor &&
        (gui_grab || qemu_input_is_absolute(dcl->con) || absolute_enabled)) {
        SDL_SetCursor(guest_sprite);
    }
}

static void sdl_mouse_define(DisplayChangeListener *dcl,
                             QEMUCursor *c)
{
    struct sdl2_console *scon = container_of(dcl, struct sdl2_console, dcl);

    if (!sdl2_on_main_thread()) {
        if (scon->pending_cursor) {
            cursor_unref(scon->pending_cursor);
            scon->pending_cursor = NULL;
        }
        if (c) {
            scon->pending_cursor = cursor_ref(c);
        }
        sdl2_deferred_queue_cursor_define(&scon->deferred);
        sdl2_schedule_main_thread_bh(scon);
        return;
    }
    g_clear_pointer(&scon->pending_cursor, cursor_unref);
    scon->deferred.pending_cursor_define = false;
    sdl_mouse_define_main(dcl, c);
}

void sdl2_flush_deferred_ops(struct sdl2_console *scon)
{
    if (!scon || !sdl2_on_main_thread() ||
        !sdl2_deferred_has_pending(&scon->deferred)) {
        return;
    }

    if (scon->deferred.pending_switch) {
        scon->deferred.pending_switch = false;
        scon->deferred.pending_update = false;
        if (scon->surface) {
            if (scon->opengl) {
#ifdef CONFIG_OPENGL
                sdl2_gl_switch_main(scon, scon->surface);
#endif
            } else {
                sdl2_2d_switch_main(scon, scon->surface);
            }
        }
    } else if (scon->deferred.pending_update) {
        int x = scon->deferred.update_x;
        int y = scon->deferred.update_y;
        int w = scon->deferred.update_w;
        int h = scon->deferred.update_h;
        scon->deferred.pending_update = false;
        if (scon->surface &&
            sdl2_deferred_clamp_rect(&x, &y, &w, &h,
                                     surface_width(scon->surface),
                                     surface_height(scon->surface))) {
            if (scon->opengl) {
#ifdef CONFIG_OPENGL
                sdl2_gl_update_main(scon, x, y, w, h);
#endif
            } else {
                sdl2_2d_update_main(scon, x, y, w, h);
            }
        }
    }

    if (scon->deferred.pending_cursor_define) {
        QEMUCursor *c = scon->pending_cursor;
        scon->pending_cursor = NULL;
        scon->deferred.pending_cursor_define = false;
        sdl_mouse_define_main(&scon->dcl, c);
        if (c) {
            cursor_unref(c);
        }
    }

    if (scon->deferred.pending_mouse_warp) {
        int x = scon->deferred.mouse_warp_x;
        int y = scon->deferred.mouse_warp_y;
        bool on = scon->deferred.mouse_warp_on;
        scon->deferred.pending_mouse_warp = false;
        sdl_mouse_warp_main(&scon->dcl, x, y, on);
    }

    if (scon->deferred.pending_mouse_mode) {
        scon->deferred.pending_mouse_mode = false;
        sdl_mouse_mode_change_main();
    }
}

static void sdl2_main_thread_bh(void *opaque)
{
    struct sdl2_console *scon = opaque;
    sdl2_flush_deferred_ops(scon);
}

static void sdl_cleanup(void)
{
    int i;

    if (sdl_log_capture_timer) {
        timer_del(sdl_log_capture_timer);
    }
    if (sdl_log_capture_enabled && sdl_log_capture_console) {
        sdl_toggle_log_capture(sdl_log_capture_console);
    }
    if (sdl_log_capture_timer) {
        timer_free(sdl_log_capture_timer);
        sdl_log_capture_timer = NULL;
    }
    /* Wait for the async streaming gzip writer to finish before exit. */
    y2kbox_diag_log_wait_idle();

    if (!sdl2_console) {
        return;
    }

    qemu_remove_mouse_mode_change_notifier(&mouse_mode_notifier);

    for (i = 0; i < sdl2_num_outputs; i++) {
        if (sdl2_console[i].main_thread_bh) {
            qemu_bh_cancel(sdl2_console[i].main_thread_bh);
            qemu_bh_delete(sdl2_console[i].main_thread_bh);
            sdl2_console[i].main_thread_bh = NULL;
        }
        g_clear_pointer(&sdl2_console[i].pending_cursor, cursor_unref);
        sdl2_deferred_reset(&sdl2_console[i].deferred);
        qemu_console_unregister_listener(&sdl2_console[i].dcl);
        qkbd_state_free(sdl2_console[i].kbd);
        sdl2_window_destroy(&sdl2_console[i]);
    }
    g_clear_pointer(&sdl2_console, g_free);
    sdl2_num_outputs = 0;
    sdl2_main_thread_id_valid = false;

    g_clear_pointer(&guest_sprite, SDL_FreeCursor);
    g_clear_pointer(&guest_sprite_surface, SDL_FreeSurface);
    g_clear_pointer(&sdl_cursor_hidden, SDL_FreeCursor);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

static const DisplayChangeListenerOps dcl_2d_ops = {
    .dpy_name             = "sdl2-2d",
    .dpy_gfx_update       = sdl2_2d_update,
    .dpy_gfx_switch       = sdl2_2d_switch,
    .dpy_gfx_check_format = sdl2_2d_check_format,
    .dpy_refresh          = sdl2_2d_refresh,
    .dpy_mouse_set        = sdl_mouse_warp,
    .dpy_cursor_define    = sdl_mouse_define,
};

#ifdef CONFIG_OPENGL
static const DisplayChangeListenerOps dcl_gl_ops = {
    .dpy_name                = "sdl2-gl",
    .dpy_gfx_update          = sdl2_gl_update,
    .dpy_gfx_switch          = sdl2_gl_switch,
    .dpy_gfx_check_format    = console_gl_check_format,
    .dpy_refresh             = sdl2_gl_refresh,
    .dpy_mouse_set           = sdl_mouse_warp,
    .dpy_cursor_define       = sdl_mouse_define,

    .dpy_gl_scanout_disable  = sdl2_gl_scanout_disable,
    .dpy_gl_scanout_texture  = sdl2_gl_scanout_texture,
    .dpy_gl_update           = sdl2_gl_scanout_flush,

#ifdef CONFIG_GBM
    .dpy_gl_scanout_dmabuf   = sdl2_gl_scanout_dmabuf,
    .dpy_gl_release_dmabuf   = sdl2_gl_release_dmabuf,
    .dpy_has_dmabuf          = sdl2_gl_has_dmabuf,
#endif
};

static bool
sdl2_gl_is_compatible_dcl(DisplayGLCtx *dgc,
                          DisplayChangeListener *dcl)
{
    return dcl->ops == &dcl_gl_ops;
}

static const DisplayGLCtxOps gl_ctx_ops = {
    .dpy_gl_ctx_is_compatible_dcl = sdl2_gl_is_compatible_dcl,
    .dpy_gl_ctx_create       = sdl2_gl_create_context,
    .dpy_gl_ctx_destroy      = sdl2_gl_destroy_context,
    .dpy_gl_ctx_make_current = sdl2_gl_make_context_current,
};
#endif

static void sdl2_display_early_init(DisplayOptions *o)
{
    assert(o->type == DISPLAY_TYPE_SDL);
    if (o->has_gl && o->gl) {
#ifdef CONFIG_OPENGL
        display_opengl = 1;
#endif
    }
}

static void sdl2_set_hint_x11_force_egl(void)
{
#if defined(SDL_HINT_VIDEO_X11_FORCE_EGL) && defined(CONFIG_OPENGL) && \
    defined(CONFIG_X11)
    Display *x_disp = XOpenDisplay(NULL);
    EGLDisplay egl_display;

    if (!x_disp) {
        return;
    }

    /* Prefer EGL over GLX to get dma-buf support. */
    egl_display = qemu_egl_get_display((EGLNativeDisplayType)x_disp,
                                       EGL_PLATFORM_X11_KHR);

    if (egl_display != EGL_NO_DISPLAY) {
        /*
         * Setting X11_FORCE_EGL hint doesn't make SDL to prefer X11 over
         * Wayland. SDL will use Wayland driver even if XWayland presents.
         * It's always safe to set the hint even if X11 is not used by SDL.
         * SDL will work regardless of the hint.
         */
        SDL_SetHint(SDL_HINT_VIDEO_X11_FORCE_EGL, "1");
        eglTerminate(egl_display);
    }

    XCloseDisplay(x_disp);
#endif
}

static void sdl2_display_init(DisplayState *ds, DisplayOptions *o)
{
    uint8_t data = 0;
    int i;
    SDL_SysWMinfo info;
    SDL_Surface *icon = NULL;
    char *dir;

    assert(o->type == DISPLAY_TYPE_SDL);

    if (SDL_GetHintBoolean("QEMU_ENABLE_SDL_LOGGING", SDL_FALSE)) {
        SDL_LogSetAllPriority(SDL_LOG_PRIORITY_VERBOSE);
    }

    if (SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "Could not initialize SDL(%s) - exiting\n",
                SDL_GetError());
        exit(1);
    }
    sdl2_main_thread_id = SDL_ThreadID();
    sdl2_main_thread_id_valid = true;
#ifdef SDL_HINT_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR /* only available since SDL 2.0.8 */
    SDL_SetHint(SDL_HINT_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR, "0");
#endif
    SDL_SetHint(SDL_HINT_GRAB_KEYBOARD, "1");
#ifdef SDL_HINT_ALLOW_ALT_TAB_WHILE_GRABBED
    SDL_SetHint(SDL_HINT_ALLOW_ALT_TAB_WHILE_GRABBED, "0");
#endif
    SDL_SetHint(SDL_HINT_WINDOWS_NO_CLOSE_ON_ALT_F4, "1");
    sdl2_set_hint_x11_force_egl();
    SDL_EnableScreenSaver();
    memset(&info, 0, sizeof(info));
    SDL_VERSION(&info.version);

    /* The portable frontend preference overrides the developer CLI default. */
    y2kbox_sdl_set_diagnostic_mode(y2kbox_preferences_get_diagnostic_mode());

    gui_fullscreen = o->has_full_screen ? o->full_screen :
        y2kbox_preferences_get_start_fullscreen();

    if (o->u.sdl.has_grab_mod) {
        if (o->u.sdl.grab_mod == HOT_KEY_MOD_LSHIFT_LCTRL_LALT) {
            alt_grab = true;
        } else if (o->u.sdl.grab_mod == HOT_KEY_MOD_RCTRL) {
            ctrl_grab = true;
        }
    }

    for (i = 0;; i++) {
        QemuConsole *con = qemu_console_lookup_by_index(i);
        if (!con) {
            break;
        }
    }
    sdl2_num_outputs = i;
    if (sdl2_num_outputs == 0) {
        return;
    }
    sdl2_console = g_new0(struct sdl2_console, sdl2_num_outputs);
    for (i = 0; i < sdl2_num_outputs; i++) {
        QemuConsole *con = qemu_console_lookup_by_index(i);
        const DisplayChangeListenerOps *ops = &dcl_2d_ops;
        assert(con != NULL);
        if (!qemu_console_is_graphic(con) &&
            qemu_console_get_index(con) != 0) {
            sdl2_console[i].hidden = true;
        }
        sdl2_console[i].idx = i;
        sdl2_console[i].opts = o;
#ifdef CONFIG_OPENGL
        sdl2_console[i].opengl = display_opengl;
        sdl2_console[i].dgc.ops = display_opengl ? &gl_ctx_ops : NULL;
        ops = display_opengl ? &dcl_gl_ops : &dcl_2d_ops;
#else
        sdl2_console[i].opengl = 0;
#endif
        sdl2_console[i].kbd = qkbd_state_init(con);
        sdl2_deferred_reset(&sdl2_console[i].deferred);
        sdl2_console[i].main_thread_bh =
            qemu_bh_new(sdl2_main_thread_bh, &sdl2_console[i]);
#ifdef CONFIG_OPENGL
        if (display_opengl) {
            qemu_console_set_display_gl_ctx(con, &sdl2_console[i].dgc);
            sdl2_gl_console_init(&sdl2_console[i]);
        }
#endif
        qemu_console_register_listener(con, &sdl2_console[i].dcl, ops);
#if defined(SDL_VIDEO_DRIVER_WINDOWS) || defined(SDL_VIDEO_DRIVER_X11)
        if (SDL_GetWindowWMInfo(sdl2_console[i].real_window, &info)) {
#if defined(SDL_VIDEO_DRIVER_WINDOWS)
            qemu_console_set_window_id(con, (uintptr_t)info.info.win.window);
#elif defined(SDL_VIDEO_DRIVER_X11)
            qemu_console_set_window_id(con, info.info.x11.window);
#endif
        }
#endif
    }

#ifdef CONFIG_SDL_IMAGE
    dir = get_relocated_path(CONFIG_QEMU_ICONDIR "/hicolor/128x128/apps/qemu.png");
    icon = IMG_Load(dir);
#else
    /* Load a 32x32x4 image. White pixels are transparent. */
    dir = get_relocated_path(CONFIG_QEMU_ICONDIR "/hicolor/32x32/apps/qemu.bmp");
    icon = SDL_LoadBMP(dir);
    if (icon) {
        uint32_t colorkey = SDL_MapRGB(icon->format, 255, 255, 255);
        SDL_SetColorKey(icon, SDL_TRUE, colorkey);
    }
#endif
    g_free(dir);
    if (icon) {
        SDL_SetWindowIcon(sdl2_console[0].real_window, icon);
    }

    mouse_mode_notifier.notify = sdl_mouse_mode_change;
    qemu_add_mouse_mode_change_notifier(&mouse_mode_notifier);

    sdl_cursor_hidden = SDL_CreateCursor(&data, &data, 8, 1, 0, 0);
    sdl_cursor_normal = SDL_GetCursor();

    if (gui_fullscreen) {
        sdl_grab_start(&sdl2_console[0]);
    }

    /* SDL's event polling (in dpy_refresh) must happen on the main thread. */
    qemu_main = NULL;
}

static QemuDisplay qemu_display_sdl2 = {
    .type       = DISPLAY_TYPE_SDL,
    .early_init = sdl2_display_early_init,
    .init       = sdl2_display_init,
    .cleanup    = sdl_cleanup,
};

static void register_sdl1(void)
{
    qemu_display_register(&qemu_display_sdl2);
}

type_init(register_sdl1);

#ifdef CONFIG_OPENGL
module_dep("ui-opengl");
#endif
