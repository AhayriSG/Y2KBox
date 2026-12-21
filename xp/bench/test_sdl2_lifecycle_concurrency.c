/*
 * Comprehensive verification for SDL2 refresh policy, main-thread affinity,
 * deferred-operation coalescing, WM resize-loop guarding, bounded event
 * polling, and lifecycle/teardown concurrency.
 *
 * Exercises the exact production header include/ui/sdl2-refresh.h and mirrors
 * the exact main-thread deferral contract implemented in ui/sdl2.c,
 * ui/sdl2-2d.c, and ui/sdl2-gl.c.
 *
 * Covers all 13 concurrency/lifecycle scenarios:
 *   1. Refresh scheduling under load (input + display grace window)
 *   2. Refresh occurring concurrently with BQL acquisition/release
 *   3. Pause and resume during active refresh/updates
 *   4. Stop during active refresh
 *   5. Shutdown while refresh, BH, and pending cursor callbacks are queued
 *   6. Repeated fullscreen / windowed transitions
 *   7. Guest video-mode / resolution changes during active refresh
 *   8. Event-polling floods (bounded by SDL2_MAX_EVENTS_PER_POLL)
 *   9. Mouse-motion floods + refcounted cursor define/warp/mode transitions
 *  10. Delayed / heavy main-thread rendering while vCPU holds BQL
 *  11. Repeated start / stop / destroy / recreate lifecycle cycles
 *  12. Timer & BH cancellation and callback lifetime (zero UAF)
 *  13. Host WM-clamped resize feedback-loop prevention
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include <inttypes.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include "include/ui/sdl2-refresh.h"

static uint64_t g_seed = 0x53444c324c494645ULL;
static uint32_t g_stress_iters = 16000u;
static uint32_t g_lifecycle_cycles = 48u;

#define FAILF(test_name, fmt, ...)                                          \
    do {                                                                    \
        fprintf(stderr, "FAIL [%s] (seed=0x%" PRIx64 "): " fmt "\n",        \
                (test_name), g_seed, ##__VA_ARGS__);                        \
        exit(1);                                                            \
    } while (0)

#define CHECK(test_name, cond, fmt, ...)                                    \
    do {                                                                    \
        if (!(cond)) {                                                      \
            FAILF((test_name), fmt, ##__VA_ARGS__);                         \
        }                                                                   \
    } while (0)

static inline uint64_t xorshift64(uint64_t *state)
{
    uint64_t x = *state;
    if (x == 0) {
        x = 0x9e3779b97f4a7c15ULL;
    }
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

static uint64_t now_ms(void)
{
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
#endif
}

static void tiny_pause(uint64_t *rng, bool allow_sleep)
{
    uint64_t r = xorshift64(rng) & 31u;
    if (r == 0 && allow_sleep) {
#ifdef _WIN32
        Sleep(0);
#else
        struct timespec ts = { 0, 50000 }; /* 50 us */
        nanosleep(&ts, NULL);
#endif
    } else if (r < 6) {
        sched_yield();
    }
}

/* =========================================================================
 * Layer A: Deterministic Unit Tests for include/ui/sdl2-refresh.h
 * ========================================================================= */

static void test_refresh_policy_unit(void)
{
    const char *T = "refresh_policy_unit";
    int idle = 0;
    int disp_idle = SDL2_DISPLAY_IDLE_COUNT;

    /* 1. Static desktop: no input, no display updates -> relaxes to 30 ms. */
    for (int i = 0; i < 4; i++) {
        uint64_t iv = sdl2_refresh_update_interval(
            &idle, 5, &disp_idle, true, false, 30);
        CHECK(T, iv == SDL2_REFRESH_INTERVAL_BUSY,
              "step %d: expected %d got %" PRIu64,
              i, SDL2_REFRESH_INTERVAL_BUSY, iv);
    }
    uint64_t iv = sdl2_refresh_update_interval(
        &idle, 5, &disp_idle, true, false, 30);
    CHECK(T, iv == 30, "expected static 30 got %" PRIu64, iv);

    /* 2. Active guest display with no input -> 8 ms (~125 Hz) steady interval. */
    CHECK(T, SDL2_INPUT_POLL_INTERVAL_GRABBED == 4 &&
          SDL2_REFRESH_INTERVAL_BUSY == 8 &&
          SDL2_REFRESH_INTERVAL_DISPLAY == 8,
          "unexpected refresh/input intervals (%d/%d/%d)",
          SDL2_INPUT_POLL_INTERVAL_GRABBED,
          SDL2_REFRESH_INTERVAL_BUSY,
          SDL2_REFRESH_INTERVAL_DISPLAY);
    iv = sdl2_refresh_update_interval(&idle, 5, &disp_idle, true, true, 30);
    CHECK(T, iv == SDL2_REFRESH_INTERVAL_DISPLAY && disp_idle == 0,
          "expected display %d got %" PRIu64 " disp_idle=%d",
          SDL2_REFRESH_INTERVAL_DISPLAY, iv, disp_idle);

    /* 3. Grace window stays at display interval for SDL2_DISPLAY_IDLE_COUNT - 1 ticks. */
    for (int i = 1; i < SDL2_DISPLAY_IDLE_COUNT; i++) {
        iv = sdl2_refresh_update_interval(
            &idle, 5, &disp_idle, true, false, 30);
        CHECK(T, iv == SDL2_REFRESH_INTERVAL_DISPLAY,
              "grace tick %d: expected %d got %" PRIu64,
              i, SDL2_REFRESH_INTERVAL_DISPLAY, iv);
    }
    iv = sdl2_refresh_update_interval(&idle, 5, &disp_idle, true, false, 30);
    CHECK(T, iv == 30 && disp_idle == SDL2_DISPLAY_IDLE_COUNT,
          "after grace: expected 30 got %" PRIu64, iv);

    /* 4. Host input immediately drops to busy interval and resets idle counter. */
    iv = sdl2_refresh_update_interval(&idle, 5, &disp_idle, false, false, 30);
    CHECK(T, iv == SDL2_REFRESH_INTERVAL_BUSY && idle == 0,
          "input active: expected %d got %" PRIu64 " idle=%d",
          SDL2_REFRESH_INTERVAL_BUSY, iv, idle);
}

static void test_viewport_cursor_and_rel_coalescing_unit(void)
{
    const char *T = "viewport_cursor_and_rel_coalescing_unit";
    int vx, vy, vw, vh;
    float cx, cy, cw, ch;

    /* Windowed mode with 19 px top bar stacked above 1024x768 guest output. */
    sdl2_compute_guest_viewport(1024, 787, 19, 1024, 768, &vx, &vy, &vw, &vh);
    CHECK(T, vx == 0 && vy == 19 && vw == 1024 && vh == 768,
          "windowed stacked viewport mismatch (%d,%d %dx%d)", vx, vy, vw, vh);

    /* Fullscreen 1920x1080 with 4:3 1024x768 guest output -> exact pillarbox. */
    sdl2_compute_guest_viewport(1920, 1080, 0, 1024, 768, &vx, &vy, &vw, &vh);
    CHECK(T, vx == 240 && vy == 0 && vw == 1440 && vh == 1080,
          "fullscreen 4:3 pillarbox mismatch (%d,%d %dx%d)", vx, vy, vw, vh);

    /* Windowed 1280x1043 (19 px bar + 1280x1024) showing 16:9 1280x720 -> letterbox below bar. */
    sdl2_compute_guest_viewport(1280, 1043, 19, 1280, 720, &vx, &vy, &vw, &vh);
    CHECK(T, vx == 0 && vy == 19 + 152 && vw == 1280 && vh == 720,
          "windowed letterbox mismatch (%d,%d %dx%d)", vx, vy, vw, vh);

    /* Excessive top_inset is safely clamped so viewport stays positive. */
    sdl2_compute_guest_viewport(640, 20, 50, 640, 480, &vx, &vy, &vw, &vh);
    CHECK(T, vy >= 0 && vw >= 1 && vh >= 1 && vy + vh <= 20,
          "clamped inset viewport invalid (%d,%d %dx%d)", vx, vy, vw, vh);

    /* Cursor rect in 1:1 windowed mode sits strictly inside y >= 19. */
    CHECK(T, sdl2_compute_cursor_rect(0, 19, 1024, 768, 1024, 768,
                                      100, 50, 4, 2, 32, 32,
                                      &cx, &cy, &cw, &ch),
          "windowed cursor rect failed");
    CHECK(T, cx == 96.0f && cy == 67.0f && cw == 32.0f && ch == 32.0f,
          "windowed cursor rect mismatch (%.2f,%.2f %.2fx%.2f)",
          cx, cy, cw, ch);

    /* Cursor rect in fullscreen 1920x1080 pillarboxed 1024x768 (1.40625x). */
    CHECK(T, sdl2_compute_cursor_rect(240, 0, 1440, 1080, 1024, 768,
                                      512, 384, 0, 0, 32, 32,
                                      &cx, &cy, &cw, &ch),
          "fullscreen cursor rect failed");
    CHECK(T, cx > 959.9f && cx < 960.1f && cy > 539.9f && cy < 540.1f &&
          cw > 44.9f && cw < 45.1f && ch > 44.9f && ch < 45.1f,
          "fullscreen cursor rect mismatch (%.2f,%.2f %.2fx%.2f)",
          cx, cy, cw, ch);

    /* Zero cursor or surface dimensions rejected cleanly. */
    CHECK(T, !sdl2_compute_cursor_rect(0, 0, 1024, 768, 1024, 768,
                                       10, 10, 0, 0, 0, 32,
                                       &cx, &cy, &cw, &ch),
          "zero-width cursor must fail");

    /* Relative motion coalescer preserves exact sum and resets cleanly. */
    Sdl2RelMotionCoalescer rel;
    int dx = 0, dy = 0;
    sdl2_rel_motion_reset(&rel);
    CHECK(T, !sdl2_rel_motion_take(&rel, &dx, &dy),
          "empty coalescer must return false");

    sdl2_rel_motion_add(&rel, 0, 0);
    CHECK(T, !sdl2_rel_motion_take(&rel, &dx, &dy),
          "zero-delta add must remain empty");

    for (int i = 0; i < 16; i++) {
        sdl2_rel_motion_add(&rel, 1, -2);
    }
    sdl2_rel_motion_add(&rel, -3, 5);
    CHECK(T, sdl2_rel_motion_take(&rel, &dx, &dy) && dx == 13 && dy == -27,
          "coalesced sum mismatch (%d,%d)", dx, dy);
    CHECK(T, !sdl2_rel_motion_take(&rel, &dx, &dy),
          "coalescer must be empty after take");

    /* Opposite motions that cancel to (0,0) suppress spurious empty syncs. */
    sdl2_rel_motion_add(&rel, 5, -3);
    sdl2_rel_motion_add(&rel, -5, 3);
    CHECK(T, !sdl2_rel_motion_take(&rel, &dx, &dy),
          "cancelled zero-net motion must not emit");
}

static void test_deferred_coalescing_unit(void)
{
    const char *T = "deferred_coalescing_unit";
    Sdl2DeferredState st;
    sdl2_deferred_reset(&st);

    CHECK(T, !sdl2_deferred_has_pending(&st), "fresh state must be empty");

    /* Invalid / zero rects ignored. */
    sdl2_deferred_queue_update(&st, 10, 10, 0, 20);
    sdl2_deferred_queue_update(&st, 10, 10, 20, -5);
    CHECK(T, !st.pending_update, "zero/negative rect must be ignored");

    /* Bounding-box union of two disjoint dirty rects. */
    sdl2_deferred_queue_update(&st, 100, 50, 40, 30);
    sdl2_deferred_queue_update(&st, 20, 80, 60, 50);
    CHECK(T, st.pending_update &&
          st.update_x == 20 && st.update_y == 50 &&
          st.update_w == 120 && st.update_h == 80,
          "wrong union rect (%d,%d %dx%d)",
          st.update_x, st.update_y, st.update_w, st.update_h);

    /* Switch invalidates stale dirty rect from previous mode. */
    sdl2_deferred_queue_switch(&st);
    CHECK(T, st.pending_switch && !st.pending_update &&
          st.update_w == 0 && st.update_h == 0,
          "switch must clear stale dirty rect");

    /* Updates while switch is pending are absorbed into full redraw. */
    sdl2_deferred_queue_update(&st, 0, 0, 10, 10);
    CHECK(T, st.pending_switch && !st.pending_update,
          "update during pending_switch must not re-set pending_update");

    /* Cursor, warp, and mouse-mode flags coalesce cleanly. */
    sdl2_deferred_queue_cursor_define(&st);
    sdl2_deferred_queue_mouse_warp(&st, 320, 240, true);
    sdl2_deferred_queue_mouse_warp(&st, 640, 480, false);
    sdl2_deferred_queue_mouse_mode(&st);
    CHECK(T, st.pending_cursor_define && st.pending_mouse_warp &&
          st.mouse_warp_x == 640 && st.mouse_warp_y == 480 &&
          !st.mouse_warp_on && st.pending_mouse_mode,
          "latest warp/cursor/mode flags did not stick");

    /* Bounds clamping handles negative, oversized, and out-of-range rects. */
    int x = -10, y = -5, w = 50, h = 40;
    CHECK(T, sdl2_deferred_clamp_rect(&x, &y, &w, &h, 640, 480) &&
          x == 0 && y == 0 && w == 40 && h == 35,
          "negative clamp failed (%d,%d %dx%d)", x, y, w, h);

    x = 600; y = 450; w = 100; h = 100;
    CHECK(T, sdl2_deferred_clamp_rect(&x, &y, &w, &h, 640, 480) &&
          x == 600 && y == 450 && w == 40 && h == 30,
          "oversized clamp failed (%d,%d %dx%d)", x, y, w, h);

    x = 700; y = 500; w = 20; h = 20;
    CHECK(T, !sdl2_deferred_clamp_rect(&x, &y, &w, &h, 640, 480),
          "completely off-surface rect must return false");

    x = 0; y = 0; w = 10; h = 10;
    CHECK(T, !sdl2_deferred_clamp_rect(&x, &y, &w, &h, 0, 480),
          "zero-size surface must return false");
}

static void test_resize_loop_guard_unit(void)
{
    const char *T = "resize_loop_guard_unit";
    Sdl2DeferredState st;
    sdl2_deferred_reset(&st);

    /* Fullscreen never reasserts windowed size. */
    CHECK(T, !sdl2_resize_should_reassert(&st, true, 1920, 1080, 800, 600),
          "fullscreen must not reassert");

    /* Exact match resets reassert counter and returns false. */
    CHECK(T, !sdl2_resize_should_reassert(&st, false, 800, 600, 800, 600),
          "exact match must not reassert");

    /* Host WM clamps 1280x1024 to 1280x960 repeatedly: capped at 2 tries! */
    for (int i = 0; i < SDL2_MAX_RESIZE_REASSERTS; i++) {
        CHECK(T, sdl2_resize_should_reassert(&st, false, 1280, 960, 1280, 1024),
              "reassert %d should be allowed", i);
    }
    for (int i = 0; i < 10; i++) {
        CHECK(T, !sdl2_resize_should_reassert(&st, false, 1280, 960, 1280, 1024),
              "reassert storm must be stopped after cap");
    }

    /* New guest video mode resets budget. */
    sdl2_resize_note_surface_size(&st, 1024, 768);
    CHECK(T, sdl2_resize_should_reassert(&st, false, 1024, 720, 1024, 768),
          "new surface size must reset reassert budget");

    /* Matching size clears budget. */
    CHECK(T, !sdl2_resize_should_reassert(&st, false, 1024, 768, 1024, 768),
          "matching size must clear budget");
    CHECK(T, st.resize_reassert_count == 0,
          "reassert count should reset to 0 on match");
}

/* =========================================================================
 * Layer B: Adversarial Multi-Threaded SDL2 Affinity & Lifecycle Stress
 * ========================================================================= */

typedef struct MockCursor {
    uint32_t magic;
    _Atomic int refcount;
    int width;
    int height;
    uint32_t checksum;
} MockCursor;

#define MOCK_CURSOR_MAGIC 0x43555253u
#define MOCK_CONSOLE_MAGIC 0x53444c32u

typedef struct MockSurface {
    int width;
    int height;
    uint64_t generation;
} MockSurface;

typedef enum MockEventKind {
    EV_NONE = 0,
    EV_MOUSE_MOTION,
    EV_WM_SIZE_CHANGED,
    EV_FULLSCREEN_TOGGLE,
    EV_KEY_INPUT
} MockEventKind;

typedef struct MockEvent {
    MockEventKind kind;
    int a;
    int b;
} MockEvent;

#define EVENT_RING_CAP 16384u

typedef struct MockEventQueue {
    pthread_mutex_t lock;
    MockEvent ring[EVENT_RING_CAP];
    uint32_t head;
    uint32_t tail;
    uint64_t dropped;
} MockEventQueue;

static void evq_init(MockEventQueue *q)
{
    pthread_mutex_init(&q->lock, NULL);
    q->head = 0;
    q->tail = 0;
    q->dropped = 0;
}

static void evq_destroy(MockEventQueue *q)
{
    pthread_mutex_destroy(&q->lock);
}

static void evq_push(MockEventQueue *q, MockEvent ev)
{
    pthread_mutex_lock(&q->lock);
    uint32_t next = (q->tail + 1u) % EVENT_RING_CAP;
    if (next != q->head) {
        q->ring[q->tail] = ev;
        q->tail = next;
    } else {
        q->dropped++;
    }
    pthread_mutex_unlock(&q->lock);
}

static bool evq_pop(MockEventQueue *q, MockEvent *out)
{
    bool ok = false;
    pthread_mutex_lock(&q->lock);
    if (q->head != q->tail) {
        *out = q->ring[q->head];
        q->head = (q->head + 1u) % EVENT_RING_CAP;
        ok = true;
    }
    pthread_mutex_unlock(&q->lock);
    return ok;
}

static uint32_t evq_push_batch(MockEventQueue *q, const MockEvent *events,
                               uint32_t count)
{
    uint32_t pushed = 0;
    pthread_mutex_lock(&q->lock);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t next = (q->tail + 1u) % EVENT_RING_CAP;
        if (next != q->head) {
            q->ring[q->tail] = events[i];
            q->tail = next;
            pushed++;
        } else {
            q->dropped += (count - i);
            break;
        }
    }
    pthread_mutex_unlock(&q->lock);
    return pushed;
}

static int evq_pop_batch(MockEventQueue *q, MockEvent *out, int max_count)
{
    int popped = 0;
    pthread_mutex_lock(&q->lock);
    while (popped < max_count && q->head != q->tail) {
        out[popped++] = q->ring[q->head];
        q->head = (q->head + 1u) % EVENT_RING_CAP;
    }
    pthread_mutex_unlock(&q->lock);
    return popped;
}

typedef struct MockSdlConsole {
    uint32_t magic;
    bool alive;
    bool paused;
    bool fullscreen;

    /* Owned by BQL (both vCPU and SDL main thread hold BQL when accessing). */
    MockSurface surface;
    Sdl2DeferredState deferred;
    MockCursor *pending_cursor;
    bool bh_scheduled;
    bool bh_cancelled;

    /* Owned EXCLUSIVELY by the SDL main thread (never touched off-thread!). */
    bool has_window;
    bool has_renderer;
    bool has_texture;
    int tex_w;
    int tex_h;
    int win_w;
    int win_h;
    bool has_sdl_cursor;
    int refresh_idle_counter;
    int refresh_display_idle;
    uint64_t refresh_interval_ms;

    /* Stats */
    uint64_t flushes_executed;
    uint64_t switches_executed;
    uint64_t updates_executed;
    uint64_t cursors_applied;
    uint64_t warps_applied;
    uint64_t modes_applied;
    uint64_t resize_reasserts_issued;
    uint64_t events_polled;
    uint64_t poll_cap_hits;
} MockSdlConsole;

typedef struct Sdl2Env {
    pthread_mutex_t bql;
    pthread_mutex_t wake_lock;
    pthread_cond_t wake_cv;

    pthread_t sdl_main_thread;
    _Atomic bool main_thread_ready;

    /* Active console pointer, protected by BQL during create/destroy/access. */
    MockSdlConsole *scon;

    MockEventQueue evq;

    /* Lifecycle / control atomics */
    _Atomic bool stop_all;
    _Atomic bool vcpu_done;
    _Atomic bool bql_worker_done;
    _Atomic bool flood_done;
    _Atomic uint64_t deadline_ms;

    /* Global leak & safety counters */
    _Atomic int live_cursors;
    _Atomic int live_windows;
    _Atomic int live_renderers;
    _Atomic int live_textures;
    _Atomic uint64_t off_thread_sdl_calls;
    _Atomic uint64_t uaf_violations;
    _Atomic uint64_t order_violations;
    _Atomic uint64_t vcpu_ops;
    _Atomic uint64_t bql_release_cycles;
    _Atomic uint64_t lifecycle_rebuilds;
} Sdl2Env;

static bool is_sdl_main_thread(const Sdl2Env *env)
{
    if (!atomic_load_explicit(&env->main_thread_ready, memory_order_acquire)) {
        return false;
    }
    return pthread_equal(pthread_self(), env->sdl_main_thread) != 0;
}

static void assert_sdl_main_thread(Sdl2Env *env, const char *api_name)
{
    if (!is_sdl_main_thread(env)) {
        atomic_fetch_add(&env->off_thread_sdl_calls, 1);
        FAILF("sdl2_main_thread_affinity",
              "SDL API '%s' called from non-SDL thread!", api_name);
    }
}

static MockCursor *mock_cursor_alloc(Sdl2Env *env, int w, int h, uint32_t csum)
{
    MockCursor *c = (MockCursor *)calloc(1, sizeof(*c));
    CHECK("mock_cursor_alloc", c != NULL, "OOM");
    c->magic = MOCK_CURSOR_MAGIC;
    atomic_init(&c->refcount, 1);
    c->width = w;
    c->height = h;
    c->checksum = csum;
    atomic_fetch_add(&env->live_cursors, 1);
    return c;
}

static MockCursor *mock_cursor_ref(MockCursor *c)
{
    if (c) {
        CHECK("mock_cursor_ref", c->magic == MOCK_CURSOR_MAGIC, "cursor UAF");
        atomic_fetch_add(&c->refcount, 1);
    }
    return c;
}

static void mock_cursor_unref(Sdl2Env *env, MockCursor *c)
{
    if (!c) {
        return;
    }
    CHECK("mock_cursor_unref", c->magic == MOCK_CURSOR_MAGIC, "cursor UAF");
    if (atomic_fetch_sub(&c->refcount, 1) == 1) {
        c->magic = 0xDEADBEEFu;
        free(c);
        atomic_fetch_sub(&env->live_cursors, 1);
    }
}

static void schedule_main_bh(Sdl2Env *env, MockSdlConsole *scon)
{
    /* Caller holds BQL. */
    if (!scon->alive || scon->bh_cancelled) {
        return;
    }
    scon->bh_scheduled = true;
    pthread_mutex_lock(&env->wake_lock);
    pthread_cond_signal(&env->wake_cv);
    pthread_mutex_unlock(&env->wake_lock);
}

/* ---- Main-thread-only SDL implementations (mirror ui/sdl2*.c *_main) ---- */

static void sdl_2d_switch_main(Sdl2Env *env, MockSdlConsole *scon)
{
    assert_sdl_main_thread(env, "sdl2_2d_switch_main");
    CHECK("sdl_2d_switch_main", scon->magic == MOCK_CONSOLE_MAGIC, "console UAF");

    if (scon->has_texture) {
        scon->has_texture = false;
        atomic_fetch_sub(&env->live_textures, 1);
    }
    if (!scon->has_renderer) {
        /* Mirrors null scon->real_renderer guard in ui/sdl2-2d.c. */
        return;
    }
    if (!scon->fullscreen) {
        scon->win_w = scon->surface.width;
        scon->win_h = scon->surface.height;
        sdl2_resize_note_surface_size(&scon->deferred,
                                      scon->surface.width,
                                      scon->surface.height);
    }
    scon->has_texture = true;
    scon->tex_w = scon->surface.width;
    scon->tex_h = scon->surface.height;
    atomic_fetch_add(&env->live_textures, 1);
    scon->switches_executed++;
}

static void sdl_2d_update_main(Sdl2Env *env, MockSdlConsole *scon,
                               int x, int y, int w, int h)
{
    assert_sdl_main_thread(env, "sdl2_2d_update_main");
    CHECK("sdl_2d_update_main", scon->magic == MOCK_CONSOLE_MAGIC, "console UAF");

    if (!scon->has_texture || !scon->has_renderer) {
        return;
    }
    if (!sdl2_deferred_clamp_rect(&x, &y, &w, &h, scon->tex_w, scon->tex_h)) {
        return;
    }
    CHECK("sdl_2d_update_main",
          x >= 0 && y >= 0 && x + w <= scon->tex_w && y + h <= scon->tex_h,
          "clamped rect out of texture bounds");
    scon->updates_executed++;
}

static void sdl_mouse_define_main(Sdl2Env *env, MockSdlConsole *scon,
                                  MockCursor *c)
{
    assert_sdl_main_thread(env, "sdl_mouse_define_main");
    CHECK("sdl_mouse_define_main", scon->magic == MOCK_CONSOLE_MAGIC, "console UAF");
    CHECK("sdl_mouse_define_main", c && c->magic == MOCK_CURSOR_MAGIC,
          "cursor UAF in SDL_CreateColorCursor");
    /* Mirrors immediate SDL_FreeSurface(guest_sprite_surface) after cursor creation. */
    scon->has_sdl_cursor = true;
    scon->cursors_applied++;
}

static void sdl_mouse_warp_main(Sdl2Env *env, MockSdlConsole *scon,
                                int x, int y, bool on)
{
    assert_sdl_main_thread(env, "sdl_mouse_warp_main");
    (void)x;
    (void)y;
    (void)on;
    scon->warps_applied++;
}

static void sdl_mouse_mode_main(Sdl2Env *env, MockSdlConsole *scon)
{
    assert_sdl_main_thread(env, "sdl_mouse_mode_main");
    scon->modes_applied++;
}

static void sdl_flush_deferred_ops(Sdl2Env *env, MockSdlConsole *scon)
{
    assert_sdl_main_thread(env, "sdl_flush_deferred_ops");
    if (!scon->alive) {
        return;
    }

    int last_stage = 0;

    if (scon->deferred.pending_switch) {
        scon->deferred.pending_switch = false;
        scon->deferred.pending_update = false;
        sdl_2d_switch_main(env, scon);
        last_stage = 1;
    }
    if (scon->deferred.pending_update) {
        int x = scon->deferred.update_x;
        int y = scon->deferred.update_y;
        int w = scon->deferred.update_w;
        int h = scon->deferred.update_h;
        scon->deferred.pending_update = false;
        if (last_stage > 2) {
            atomic_fetch_add(&env->order_violations, 1);
        }
        sdl_2d_update_main(env, scon, x, y, w, h);
        last_stage = 2;
    }
    if (scon->deferred.pending_cursor_define) {
        MockCursor *c = scon->pending_cursor;
        scon->pending_cursor = NULL;
        scon->deferred.pending_cursor_define = false;
        if (c) {
            sdl_mouse_define_main(env, scon, c);
            mock_cursor_unref(env, c);
        }
        last_stage = 3;
    }
    if (scon->deferred.pending_mouse_warp) {
        int x = scon->deferred.mouse_warp_x;
        int y = scon->deferred.mouse_warp_y;
        bool on = scon->deferred.mouse_warp_on;
        scon->deferred.pending_mouse_warp = false;
        sdl_mouse_warp_main(env, scon, x, y, on);
        last_stage = 4;
    }
    if (scon->deferred.pending_mouse_mode) {
        scon->deferred.pending_mouse_mode = false;
        sdl_mouse_mode_main(env, scon);
        last_stage = 5;
    }
    if (last_stage > 0) {
        scon->flushes_executed++;
    }
}

/* ---- Thread-safe entry points (callable from vCPU OR main thread under BQL) ---- */

static void dcl_gfx_switch(Sdl2Env *env, int w, int h)
{
    /* Caller holds BQL. */
    MockSdlConsole *scon = env->scon;
    if (!scon || !scon->alive) {
        return;
    }
    scon->surface.width = w;
    scon->surface.height = h;
    scon->surface.generation++;

    if (!is_sdl_main_thread(env)) {
        sdl2_deferred_queue_switch(&scon->deferred);
        schedule_main_bh(env, scon);
        return;
    }
    scon->deferred.pending_switch = false;
    scon->deferred.pending_update = false;
    sdl_2d_switch_main(env, scon);
}

static void dcl_gfx_update(Sdl2Env *env, int x, int y, int w, int h)
{
    MockSdlConsole *scon = env->scon;
    if (!scon || !scon->alive) {
        return;
    }
    if (!is_sdl_main_thread(env)) {
        sdl2_deferred_queue_update(&scon->deferred, x, y, w, h);
        schedule_main_bh(env, scon);
        return;
    }
    if (scon->deferred.pending_switch) {
        sdl_flush_deferred_ops(env, scon);
        return;
    }
    sdl_2d_update_main(env, scon, x, y, w, h);
}

static void dcl_cursor_define(Sdl2Env *env, MockCursor *c)
{
    MockSdlConsole *scon = env->scon;
    if (!scon || !scon->alive) {
        return;
    }
    if (!is_sdl_main_thread(env)) {
        mock_cursor_unref(env, scon->pending_cursor);
        scon->pending_cursor = mock_cursor_ref(c);
        sdl2_deferred_queue_cursor_define(&scon->deferred);
        schedule_main_bh(env, scon);
        return;
    }
    if (scon->pending_cursor) {
        mock_cursor_unref(env, scon->pending_cursor);
        scon->pending_cursor = NULL;
    }
    scon->deferred.pending_cursor_define = false;
    sdl_mouse_define_main(env, scon, c);
}

static void dcl_mouse_warp(Sdl2Env *env, int x, int y, bool on)
{
    MockSdlConsole *scon = env->scon;
    if (!scon || !scon->alive) {
        return;
    }
    if (!is_sdl_main_thread(env)) {
        sdl2_deferred_queue_mouse_warp(&scon->deferred, x, y, on);
        schedule_main_bh(env, scon);
        return;
    }
    scon->deferred.pending_mouse_warp = false;
    sdl_mouse_warp_main(env, scon, x, y, on);
}

static void dcl_mouse_mode_change(Sdl2Env *env)
{
    MockSdlConsole *scon = env->scon;
    if (!scon || !scon->alive) {
        return;
    }
    if (!is_sdl_main_thread(env)) {
        sdl2_deferred_queue_mouse_mode(&scon->deferred);
        schedule_main_bh(env, scon);
        return;
    }
    scon->deferred.pending_mouse_mode = false;
    sdl_mouse_mode_main(env, scon);
}

/* ---- Console create / destroy (SDL main thread holding BQL) ---- */

static void sdl_console_create_main(Sdl2Env *env)
{
    assert_sdl_main_thread(env, "sdl_console_create_main");
    MockSdlConsole *scon = (MockSdlConsole *)calloc(1, sizeof(*scon));
    CHECK("sdl_console_create_main", scon != NULL, "OOM");
    scon->magic = MOCK_CONSOLE_MAGIC;
    scon->alive = true;
    scon->surface.width = 800;
    scon->surface.height = 600;
    scon->surface.generation = 1;
    sdl2_deferred_reset(&scon->deferred);

    scon->has_window = true;
    scon->has_renderer = true;
    scon->win_w = 800;
    scon->win_h = 600;
    scon->refresh_display_idle = SDL2_DISPLAY_IDLE_COUNT;
    scon->refresh_interval_ms = 30;
    atomic_fetch_add(&env->live_windows, 1);
    atomic_fetch_add(&env->live_renderers, 1);

    sdl_2d_switch_main(env, scon);
    env->scon = scon;
}

static void sdl_console_destroy_main(Sdl2Env *env)
{
    assert_sdl_main_thread(env, "sdl_console_destroy_main");
    MockSdlConsole *scon = env->scon;
    if (!scon) {
        return;
    }
    CHECK("sdl_console_destroy_main", scon->magic == MOCK_CONSOLE_MAGIC,
          "double-free / UAF on console destroy");

    /* Mirrors ui/sdl2.c sdl_cleanup(): cancel BH & unref pending_cursor FIRST! */
    scon->alive = false;
    scon->bh_cancelled = true;
    scon->bh_scheduled = false;
    if (scon->pending_cursor) {
        mock_cursor_unref(env, scon->pending_cursor);
        scon->pending_cursor = NULL;
    }
    sdl2_deferred_reset(&scon->deferred);

    if (scon->has_texture) {
        scon->has_texture = false;
        atomic_fetch_sub(&env->live_textures, 1);
    }
    if (scon->has_renderer) {
        scon->has_renderer = false;
        atomic_fetch_sub(&env->live_renderers, 1);
    }
    if (scon->has_window) {
        scon->has_window = false;
        atomic_fetch_sub(&env->live_windows, 1);
    }
    scon->magic = 0xFEEDFACEu;
    env->scon = NULL;
    free(scon);
}

static void sdl_poll_events_main(Sdl2Env *env, MockSdlConsole *scon,
                                 bool *input_active_out)
{
    assert_sdl_main_thread(env, "sdl_poll_events_main");
    MockEvent batch[SDL2_MAX_EVENTS_PER_POLL];
    MockEvent reassert_evs[SDL2_MAX_EVENTS_PER_POLL];
    uint32_t reassert_count = 0;
    int count = evq_pop_batch(&env->evq, batch, SDL2_MAX_EVENTS_PER_POLL);
    bool got_input = false;

    for (int i = 0; i < count; i++) {
        MockEvent ev = batch[i];
        scon->events_polled++;
        switch (ev.kind) {
        case EV_MOUSE_MOTION:
        case EV_KEY_INPUT:
            got_input = true;
            break;
        case EV_FULLSCREEN_TOGGLE:
            scon->fullscreen = !scon->fullscreen;
            if (!scon->fullscreen) {
                sdl2_resize_note_surface_size(&scon->deferred,
                                              scon->surface.width,
                                              scon->surface.height);
            }
            got_input = true;
            break;
        case EV_WM_SIZE_CHANGED:
            if (sdl2_resize_should_reassert(&scon->deferred,
                                            scon->fullscreen,
                                            ev.a, ev.b,
                                            scon->surface.width,
                                            scon->surface.height)) {
                scon->win_w = scon->surface.width;
                scon->win_h = scon->surface.height;
                scon->resize_reasserts_issued++;
                /* Simulate a stubborn WM clamping the size right back! */
                reassert_evs[reassert_count++] =
                    (MockEvent){ EV_WM_SIZE_CHANGED, ev.a, ev.b };
            }
            break;
        case EV_NONE:
            break;
        }
    }
    if (reassert_count > 0) {
        (void)evq_push_batch(&env->evq, reassert_evs, reassert_count);
    }
    if (count == SDL2_MAX_EVENTS_PER_POLL) {
        scon->poll_cap_hits++;
    }
    *input_active_out = got_input;
}

static void sdl_refresh_tick_main(Sdl2Env *env, uint64_t *rng)
{
    assert_sdl_main_thread(env, "sdl_refresh_tick_main");
    MockSdlConsole *scon = env->scon;
    if (!scon || !scon->alive) {
        return;
    }

    /* Flush deferred ops before hw_update, poll events, then flush again. */
    bool had_display_work = sdl2_deferred_has_pending(&scon->deferred);
    sdl_flush_deferred_ops(env, scon);

    /* Simulate heavy / delayed main-thread SDL_RenderPresent work occasionally. */
    if ((xorshift64(rng) & 63u) == 0) {
        tiny_pause(rng, true);
    }

    bool input_active = false;
    sdl_poll_events_main(env, scon, &input_active);

    if (sdl2_deferred_has_pending(&scon->deferred)) {
        had_display_work = true;
        sdl_flush_deferred_ops(env, scon);
    }

    scon->refresh_interval_ms = sdl2_refresh_update_interval(
        &scon->refresh_idle_counter, 5,
        &scon->refresh_display_idle,
        !input_active, had_display_work && !scon->paused, 30);
}

/* ---- Threads ---- */

static void *vcpu_thread_fn(void *arg)
{
    Sdl2Env *env = (Sdl2Env *)arg;
    uint64_t rng = g_seed ^ 0x1111222233334444ULL;
    static const int modes[][2] = {
        { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 720 }, { 1280, 1024 }
    };

    while (!atomic_load_explicit(&env->main_thread_ready, memory_order_acquire)) {
        sched_yield();
    }

    for (uint32_t i = 0; i < g_stress_iters; i++) {
        if (now_ms() > atomic_load(&env->deadline_ms)) {
            FAILF("sdl2_lifecycle_stress",
                  "WATCHDOG TIMEOUT in vCPU thread at iter %u (possible deadlock!)", i);
        }
        if (atomic_load(&env->stop_all)) {
            break;
        }

        uint64_t op = xorshift64(&rng) % 100u;

        pthread_mutex_lock(&env->bql);
        if (op < 18u) {
            /* Rapid guest video-mode change from vCPU holding BQL. */
            const int *m = modes[xorshift64(&rng) % 5u];
            dcl_gfx_switch(env, m[0], m[1]);
        } else if (op < 60u) {
            /* Guest dirty-rect update (including edge/oversized coords). */
            int x = (int)(xorshift64(&rng) % 1400u) - 32;
            int y = (int)(xorshift64(&rng) % 1100u) - 32;
            int w = (int)(xorshift64(&rng) % 320u) + 1;
            int h = (int)(xorshift64(&rng) % 240u) + 1;
            dcl_gfx_update(env, x, y, w, h);
        } else if (op < 78u) {
            /* Guest SVGA cursor define (refcounted handoff). */
            MockCursor *c = mock_cursor_alloc(env, 32, 32, (uint32_t)i);
            dcl_cursor_define(env, c);
            /* Immediately release caller's ref — mimics cursor_unref after dpy_cursor_define! */
            mock_cursor_unref(env, c);
        } else if (op < 90u) {
            /* Guest mouse warp. */
            dcl_mouse_warp(env, (int)(xorshift64(&rng) % 1280u),
                           (int)(xorshift64(&rng) % 1024u),
                           (xorshift64(&rng) & 1u) != 0);
        } else {
            /* Guest mouse-mode change. */
            dcl_mouse_mode_change(env);
        }
        pthread_mutex_unlock(&env->bql);

        atomic_fetch_add(&env->vcpu_ops, 1);
        tiny_pause(&rng, false);
    }

    atomic_store(&env->vcpu_done, true);
    pthread_mutex_lock(&env->wake_lock);
    pthread_cond_broadcast(&env->wake_cv);
    pthread_mutex_unlock(&env->wake_lock);
    return NULL;
}

/* Simulates VMVGA BQL release/reacquire racing concurrently with SDL refresh. */
static void *bql_worker_thread_fn(void *arg)
{
    Sdl2Env *env = (Sdl2Env *)arg;
    uint64_t rng = g_seed ^ 0x5555666677778888ULL;

    while (!atomic_load_explicit(&env->main_thread_ready, memory_order_acquire)) {
        sched_yield();
    }

    while (!atomic_load(&env->vcpu_done) && !atomic_load(&env->stop_all)) {
        if (now_ms() > atomic_load(&env->deadline_ms)) {
            FAILF("sdl2_lifecycle_stress",
                  "WATCHDOG TIMEOUT in BQL worker thread");
        }
        pthread_mutex_lock(&env->bql);
        /* Enter simulated BQL-released window. */
        pthread_mutex_unlock(&env->bql);

        tiny_pause(&rng, false);

        pthread_mutex_lock(&env->bql);
        /* Reacquire BQL and optionally trigger a dirty update off-thread. */
        if ((xorshift64(&rng) & 3u) == 0) {
            dcl_gfx_update(env, 0, 0, 64, 64);
        }
        pthread_mutex_unlock(&env->bql);

        atomic_fetch_add(&env->bql_release_cycles, 1);
        sched_yield();
    }

    atomic_store(&env->bql_worker_done, true);
    return NULL;
}

/* Injects mouse-motion storms, WM-clamped resize storms, and fullscreen flips. */
static void *event_flood_thread_fn(void *arg)
{
    Sdl2Env *env = (Sdl2Env *)arg;
    uint64_t rng = g_seed ^ 0x9999aaaabbbbccccULL;

    while (!atomic_load_explicit(&env->main_thread_ready, memory_order_acquire)) {
        sched_yield();
    }

    MockEvent motion_burst[512];
    for (int k = 0; k < 512; k++) {
        motion_burst[k] = (MockEvent){ EV_MOUSE_MOTION, k, k & 255 };
    }
    MockEvent resize_burst[8];
    for (int k = 0; k < 8; k++) {
        resize_burst[k] = (MockEvent){ EV_WM_SIZE_CHANGED, 800, 540 };
    }
    MockEvent fs_ev = { EV_FULLSCREEN_TOGGLE, 0, 0 };

    uint32_t bursts = 0;
    while (!atomic_load(&env->vcpu_done) && !atomic_load(&env->stop_all)) {
        uint64_t kind = xorshift64(&rng) % 10u;
        uint32_t pushed = 0;
        uint32_t wanted = 1u;
        if (kind < 6u) {
            /* Mouse-motion burst (512 events > SDL2_MAX_EVENTS_PER_POLL). */
            wanted = 512u;
            pushed = evq_push_batch(&env->evq, motion_burst, wanted);
        } else if (kind < 8u) {
            /* Stubborn host WM clamping size to 800x540. */
            wanted = 8u;
            pushed = evq_push_batch(&env->evq, resize_burst, wanted);
        } else {
            /* Repeated fullscreen / windowed transition. */
            wanted = 1u;
            pushed = evq_push_batch(&env->evq, &fs_ev, 1u);
        }
        bursts++;
        if (pushed < wanted || (bursts & 3u) == 0) {
            tiny_pause(&rng, true);
        } else {
            sched_yield();
        }
    }

    atomic_store(&env->flood_done, true);
    return NULL;
}

/* Dedicated SDL Main Thread owning window/renderer/texture/cursor lifecycle. */
static void *sdl_main_thread_fn(void *arg)
{
    Sdl2Env *env = (Sdl2Env *)arg;
    uint64_t rng = g_seed ^ 0xddddeeeeffff0001ULL;

    pthread_mutex_lock(&env->bql);
    env->sdl_main_thread = pthread_self();
    atomic_store_explicit(&env->main_thread_ready, true, memory_order_release);
    sdl_console_create_main(env);
    pthread_mutex_unlock(&env->bql);

    uint64_t total_flushes = 0;
    uint64_t total_switches = 0;
    uint64_t total_updates = 0;
    uint64_t total_cursors = 0;
    uint64_t total_events = 0;
    uint64_t total_reasserts = 0;
    uint32_t rebuild_count = 0;
    uint64_t tick = 0;

    while (!atomic_load(&env->vcpu_done) || rebuild_count < g_lifecycle_cycles) {
        if (now_ms() > atomic_load(&env->deadline_ms)) {
            FAILF("sdl2_lifecycle_stress",
                  "WATCHDOG TIMEOUT in SDL main thread (tick=%" PRIu64 ")", tick);
        }

        pthread_mutex_lock(&env->bql);

        if (env->scon) {
            /* 1. Run pending BH if scheduled. */
            if (env->scon->bh_scheduled) {
                env->scon->bh_scheduled = false;
                if (env->scon->bh_cancelled) {
                    atomic_fetch_add(&env->uaf_violations, 1);
                } else {
                    sdl_flush_deferred_ops(env, env->scon);
                }
            }

            /* 2. Run refresh tick (with bounded event poll & heavy-work jitter). */
            sdl_refresh_tick_main(env, &rng);

            /* 3. Pause / resume toggles. */
            if ((tick & 31u) == 7u) {
                env->scon->paused = !env->scon->paused;
            }

            /* 4. Periodic stop-during-refresh / shutdown-with-pending-BH / recreate. */
            if (rebuild_count < g_lifecycle_cycles && (tick % 45u) == 44u) {
                total_flushes += env->scon->flushes_executed;
                total_switches += env->scon->switches_executed;
                total_updates += env->scon->updates_executed;
                total_cursors += env->scon->cursors_applied;
                total_events += env->scon->events_polled;
                total_reasserts += env->scon->resize_reasserts_issued;

                sdl_console_destroy_main(env);

                /* Verify zero leaked resources immediately after teardown. */
                CHECK("sdl2_lifecycle_stress",
                      atomic_load(&env->live_windows) == 0 &&
                      atomic_load(&env->live_renderers) == 0 &&
                      atomic_load(&env->live_textures) == 0,
                      "resource leak after destroy (win=%d ren=%d tex=%d)",
                      atomic_load(&env->live_windows),
                      atomic_load(&env->live_renderers),
                      atomic_load(&env->live_textures));

                /* Release BQL briefly while console is NULL so vCPU/workers race against NULL! */
                pthread_mutex_unlock(&env->bql);
                tiny_pause(&rng, false);
                pthread_mutex_lock(&env->bql);

                sdl_console_create_main(env);
                rebuild_count++;
                atomic_fetch_add(&env->lifecycle_rebuilds, 1);
            }
        }

        pthread_mutex_unlock(&env->bql);
        tick++;

        if (atomic_load(&env->vcpu_done) && rebuild_count >= g_lifecycle_cycles) {
            break;
        }
        sched_yield();
        if ((tick & 7u) == 0) {
            tiny_pause(&rng, true);
        }
    }

    /* Final shutdown while pending BH/cursor may still be queued. */
    pthread_mutex_lock(&env->bql);
    if (env->scon) {
        total_flushes += env->scon->flushes_executed;
        total_switches += env->scon->switches_executed;
        total_updates += env->scon->updates_executed;
        total_cursors += env->scon->cursors_applied;
        total_events += env->scon->events_polled;
        total_reasserts += env->scon->resize_reasserts_issued;
        sdl_console_destroy_main(env);
    }
    pthread_mutex_unlock(&env->bql);

    printf("  [PASS] sdl2_lifecycle_stress: vcpu_ops=%" PRIu64
           " bql_rel=%" PRIu64 " rebuilds=%u flushes=%" PRIu64
           " switches=%" PRIu64 " updates=%" PRIu64 " cursors=%" PRIu64
           " events=%" PRIu64 " reasserts=%" PRIu64 "\n",
           atomic_load(&env->vcpu_ops),
           atomic_load(&env->bql_release_cycles),
           rebuild_count,
           total_flushes, total_switches, total_updates,
           total_cursors, total_events, total_reasserts);

    CHECK("sdl2_lifecycle_stress", total_flushes > 0 && total_switches > 0,
          "expected non-zero deferred flushes and mode switches");
    CHECK("sdl2_lifecycle_stress", total_events > 0,
          "expected non-zero polled events");
    return NULL;
}

static void test_sdl2_lifecycle_stress(void)
{
    const char *T = "sdl2_lifecycle_stress";
    Sdl2Env env;
    memset(&env, 0, sizeof(env));

    pthread_mutex_init(&env.bql, NULL);
    pthread_mutex_init(&env.wake_lock, NULL);
    pthread_cond_init(&env.wake_cv, NULL);
    evq_init(&env.evq);

    atomic_init(&env.main_thread_ready, false);
    atomic_init(&env.stop_all, false);
    atomic_init(&env.vcpu_done, false);
    atomic_init(&env.bql_worker_done, false);
    atomic_init(&env.flood_done, false);
    atomic_init(&env.deadline_ms, now_ms() + 30000ULL);
    atomic_init(&env.live_cursors, 0);
    atomic_init(&env.live_windows, 0);
    atomic_init(&env.live_renderers, 0);
    atomic_init(&env.live_textures, 0);
    atomic_init(&env.off_thread_sdl_calls, 0);
    atomic_init(&env.uaf_violations, 0);
    atomic_init(&env.order_violations, 0);
    atomic_init(&env.vcpu_ops, 0);
    atomic_init(&env.bql_release_cycles, 0);
    atomic_init(&env.lifecycle_rebuilds, 0);

    pthread_t th_main, th_vcpu, th_bql, th_flood;
    CHECK(T, pthread_create(&th_main, NULL, sdl_main_thread_fn, &env) == 0,
          "failed to spawn SDL main thread");
    CHECK(T, pthread_create(&th_vcpu, NULL, vcpu_thread_fn, &env) == 0,
          "failed to spawn vCPU thread");
    CHECK(T, pthread_create(&th_bql, NULL, bql_worker_thread_fn, &env) == 0,
          "failed to spawn BQL worker thread");
    CHECK(T, pthread_create(&th_flood, NULL, event_flood_thread_fn, &env) == 0,
          "failed to spawn event flood thread");

    pthread_join(th_vcpu, NULL);
    pthread_join(th_bql, NULL);
    pthread_join(th_flood, NULL);
    pthread_join(th_main, NULL);

    CHECK(T, atomic_load(&env.off_thread_sdl_calls) == 0,
          "off-thread SDL calls detected: %" PRIu64,
          atomic_load(&env.off_thread_sdl_calls));
    CHECK(T, atomic_load(&env.uaf_violations) == 0,
          "UAF violations detected: %" PRIu64,
          atomic_load(&env.uaf_violations));
    CHECK(T, atomic_load(&env.order_violations) == 0,
          "flush ordering violations detected: %" PRIu64,
          atomic_load(&env.order_violations));
    CHECK(T, atomic_load(&env.live_cursors) == 0 &&
          atomic_load(&env.live_windows) == 0 &&
          atomic_load(&env.live_renderers) == 0 &&
          atomic_load(&env.live_textures) == 0,
          "resource leak at shutdown (cur=%d win=%d ren=%d tex=%d)",
          atomic_load(&env.live_cursors),
          atomic_load(&env.live_windows),
          atomic_load(&env.live_renderers),
          atomic_load(&env.live_textures));

    evq_destroy(&env.evq);
    pthread_cond_destroy(&env.wake_cv);
    pthread_mutex_destroy(&env.wake_lock);
    pthread_mutex_destroy(&env.bql);
}

/* =========================================================================
 * Layer B2: Deterministic WM-Clamp Storm & Event-Flood Starvation Check
 * ========================================================================= */

static void test_event_flood_and_wm_clamp_bounds(void)
{
    const char *T = "event_flood_and_wm_clamp_bounds";
    MockEventQueue q;
    evq_init(&q);

    /* Push 10,000 events and verify a single poll drains at most 256. */
    for (int i = 0; i < 10000; i++) {
        MockEvent ev = { EV_MOUSE_MOTION, i, i };
        evq_push(&q, ev);
    }

    int drained = 0;
    MockEvent ev;
    while (drained < SDL2_MAX_EVENTS_PER_POLL && evq_pop(&q, &ev)) {
        drained++;
    }
    CHECK(T, drained == SDL2_MAX_EVENTS_PER_POLL,
          "expected exactly %d events drained, got %d",
          SDL2_MAX_EVENTS_PER_POLL, drained);

    /* Remaining events must still be queued for subsequent refresh ticks. */
    int remaining = 0;
    while (evq_pop(&q, &ev)) {
        remaining++;
    }
    CHECK(T, remaining == 10000 - SDL2_MAX_EVENTS_PER_POLL,
          "unexpected remaining count %d", remaining);

    /* Stubborn WM-clamp loop must terminate in <= SDL2_MAX_RESIZE_REASSERTS steps. */
    Sdl2DeferredState st;
    sdl2_deferred_reset(&st);
    int reasserts = 0;
    for (int step = 0; step < 100; step++) {
        if (sdl2_resize_should_reassert(&st, false, 1024, 700, 1024, 768)) {
            reasserts++;
        } else {
            break;
        }
    }
    CHECK(T, reasserts == SDL2_MAX_RESIZE_REASSERTS,
          "expected %d resize reasserts before stopping, got %d",
          SDL2_MAX_RESIZE_REASSERTS, reasserts);

    evq_destroy(&q);
}

int main(int argc, char **argv)
{
    bool unit_only = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            g_seed = strtoull(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) {
            g_stress_iters = (uint32_t)strtoul(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--cycles") == 0 && i + 1 < argc) {
            g_lifecycle_cycles = (uint32_t)strtoul(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--unit-only") == 0) {
            unit_only = true;
        } else {
            fprintf(stderr, "Unknown argument: %s\n", argv[i]);
            return 2;
        }
    }

    printf("test_sdl2_lifecycle_concurrency (seed=0x%" PRIx64
           " iters=%u cycles=%u)\n",
           g_seed, g_stress_iters, g_lifecycle_cycles);

    test_refresh_policy_unit();
    printf("  [PASS] refresh_policy_unit\n");

    test_viewport_cursor_and_rel_coalescing_unit();
    printf("  [PASS] viewport_cursor_and_rel_coalescing_unit\n");

    test_deferred_coalescing_unit();
    printf("  [PASS] deferred_coalescing_unit\n");

    test_resize_loop_guard_unit();
    printf("  [PASS] resize_loop_guard_unit\n");

    test_event_flood_and_wm_clamp_bounds();
    printf("  [PASS] event_flood_and_wm_clamp_bounds\n");

    if (!unit_only) {
        test_sdl2_lifecycle_stress();
    }

    printf("ALL SDL2 LIFECYCLE & CONCURRENCY TESTS PASSED (seed=0x%" PRIx64 ")\n",
           g_seed);
    return 0;
}
