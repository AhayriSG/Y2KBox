/*
 * Comprehensive verification for VMware SVGA Screen Target SVGA3D_P8 (8-bit
 * palettized) presentation, SVGA_REG_PALETTE_* coalesced refresh invalidation,
 * deferred-frontend handoff release, unpresentable-format quiesce safety, and
 * concurrent vCPU / FIFO / Display-refresh locking under BQL -> device_lock.
 *
 * Exercises the exact production header hw/display/include/vmsvga_screen_present.h.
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

#include "hw/display/include/vmsvga_screen_present.h"

#define TEST_INVALID_SID 0xffffffffu
#define TEST_FMT_X8R8G8B8 1u
#define TEST_FMT_R5G6B5 3u
#define TEST_FMT_P8 VMSVGA_SVGA3D_P8_FORMAT
#define TEST_FMT_UNPRESENTABLE_DXT1 15u

static uint64_t g_seed = 0x503853435245454eULL;
static uint32_t g_stress_iters = 4000u;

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

static uint64_t monotonic_ms(void)
{
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
#endif
}

static uint32_t load_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t load_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void fill_test_palette(uint32_t palette[VMSVGA_PALETTE_REG_COUNT],
                              uint8_t bias)
{
    uint32_t i;

    for (i = 0; i < VMSVGA_PALETTE_ENTRIES; i++) {
        palette[i * 3u + 0u] = (uint32_t)((i * 3u + bias) & 0xffu);
        palette[i * 3u + 1u] = (uint32_t)((i * 5u + 17u + bias) & 0xffu);
        palette[i * 3u + 2u] = (uint32_t)((i * 7u + 53u + bias) & 0xffu);
    }
}

/* ---------- Layer A1: SVGA3D_P8 Pixel Conversion & Bounds Tests ---------- */

static void test_p8_conversion_all_depths(void)
{
    const char *T = "p8_conversion_all_depths";
    uint32_t palette[VMSVGA_PALETTE_REG_COUNT];
    const uint32_t src_w = 19u, src_h = 11u, src_pitch = 24u;
    const uint32_t dst_w = 24u, dst_h = 16u;
    uint8_t src[11u * 24u];
    uint32_t y, x;
    const uint32_t depths[] = { 32u, 24u, 16u, 15u, 8u };
    size_t di;

    fill_test_palette(palette, 9u);
    memset(src, 0xaa, sizeof(src));
    for (y = 0; y < src_h; y++) {
        for (x = 0; x < src_w; x++) {
            src[y * src_pitch + x] = (uint8_t)((y * 29u + x * 13u) & 0xffu);
        }
    }

    for (di = 0; di < sizeof(depths) / sizeof(depths[0]); di++) {
        uint32_t depth = depths[di];
        uint32_t bypp = vmsvga_screen_depth_bytes(depth);
        uint32_t dst_pitch = dst_w * bypp + 8u;
        size_t dst_size = (size_t)dst_h * dst_pitch;
        uint8_t *dst = malloc(dst_size);

        CHECK(T, dst != NULL, "malloc failed");
        memset(dst, 0x55, dst_size);

        /* Convert clipped sub-rect (src 3,2 -> dst 4,3 size 13x7) */
        CHECK(T,
              vmsvga_p8_present_rect_to_buffer(
                  src, sizeof(src), src_pitch, 3u, 2u,
                  dst, dst_size, dst_pitch, 4u, 3u, depth,
                  13u, 7u, palette),
              "present failed for depth=%u", depth);

        for (y = 0; y < 7u; y++) {
            for (x = 0; x < 13u; x++) {
                uint8_t idx = src[(y + 2u) * src_pitch + (x + 3u)];
                uint8_t r, g, b;
                uint32_t expected;
                const uint8_t *p =
                    dst + (size_t)(y + 3u) * dst_pitch + (size_t)(x + 4u) * bypp;

                vmsvga_p8_sample_rgb(palette, idx, &r, &g, &b);
                if (depth == 8u) {
                    CHECK(T, p[0] == idx,
                          "depth=8 mismatch at (%u,%u): got %u want %u",
                          x, y, p[0], idx);
                } else {
                    expected = vmsvga_pack_scanout_rgb(r, g, b, depth);
                    if (depth == 32u) {
                        uint32_t got = load_le32(p);
                        CHECK(T, got == expected,
                              "depth=32 mismatch at (%u,%u): got 0x%08x want 0x%08x",
                              x, y, got, expected);
                    } else if (depth == 24u) {
                        uint32_t got = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                                       ((uint32_t)p[2] << 16);
                        CHECK(T, got == expected,
                              "depth=24 mismatch at (%u,%u): got 0x%06x want 0x%06x",
                              x, y, got, expected);
                    } else {
                        uint32_t got = load_le16(p);
                        CHECK(T, got == expected,
                              "depth=%u mismatch at (%u,%u): got 0x%04x want 0x%04x",
                              depth, x, y, got, expected);
                    }
                }
            }
        }

        /* Ensure pixels outside destination rect were untouched (0x55) */
        CHECK(T, dst[0] == 0x55 && dst[dst_size - 1u] == 0x55,
              "out-of-rect write detected for depth=%u", depth);

        /* Zero-size rect succeeds as no-op */
        CHECK(T,
              vmsvga_p8_present_rect_to_buffer(
                  src, sizeof(src), src_pitch, 0u, 0u,
                  dst, dst_size, dst_pitch, 0u, 0u, depth,
                  0u, 7u, palette),
              "zero-width rect should succeed");

        /* OOB source/dest must fail cleanly without buffer overrun */
        CHECK(T,
              !vmsvga_p8_present_rect_to_buffer(
                  src, sizeof(src), src_pitch, 20u, 0u,
                  dst, dst_size, dst_pitch, 0u, 0u, depth,
                  25u, 1u, palette),
              "width > src_pitch must fail");
        CHECK(T,
              !vmsvga_p8_present_rect_to_buffer(
                  src, sizeof(src), src_pitch, 0u, 10u,
                  dst, dst_size, dst_pitch, 0u, 0u, depth,
                  4u, 4u, palette),
              "src_end > src_size must fail");
        CHECK(T,
              !vmsvga_p8_present_rect_to_buffer(
                  src, sizeof(src), src_pitch, 0u, 0u,
                  dst, dst_size, dst_pitch, 0u, dst_h, depth,
                  4u, 2u, palette),
              "dst_end > dst_size must fail");

        free(dst);
    }

    /* Invalid depth and null checks */
    {
        uint8_t dummy[16] = { 0 };
        CHECK(T,
              !vmsvga_p8_present_rect_to_buffer(
                  dummy, sizeof(dummy), 4u, 0u, 0u,
                  dummy, sizeof(dummy), 4u, 0u, 0u, 12u,
                  2u, 2u, palette),
              "unsupported depth=12 must fail");
        CHECK(T,
              !vmsvga_p8_present_rect_to_buffer(
                  NULL, 16u, 4u, 0u, 0u,
                  dummy, sizeof(dummy), 16u, 0u, 0u, 32u,
                  2u, 2u, palette),
              "NULL src must fail");
    }
}

static void test_p8_scaled_blit(void)
{
    const char *T = "p8_scaled_blit";
    uint32_t palette[VMSVGA_PALETTE_REG_COUNT];
    uint8_t src[4u * 4u];
    uint8_t dst[8u * 8u * 4u];
    uint32_t y, x;

    fill_test_palette(palette, 41u);
    for (y = 0; y < 4u; y++) {
        for (x = 0; x < 4u; x++) {
            src[y * 4u + x] = (uint8_t)(y * 4u + x);
        }
    }
    memset(dst, 0, sizeof(dst));

    /* 2x nearest-neighbor upscale 4x4 -> 8x8 */
    CHECK(T,
          vmsvga_p8_present_scaled_rect(
              src, sizeof(src), 4u, 0, 0, 4, 4,
              dst, sizeof(dst), 8u * 4u, 0, 0, 8, 8,
              0, 0, 8, 8, palette),
          "scaled P8 blit failed");

    for (y = 0; y < 8u; y++) {
        for (x = 0; x < 8u; x++) {
            uint8_t idx = src[(y / 2u) * 4u + (x / 2u)];
            uint8_t r, g, b;
            uint32_t expected;
            uint32_t got = load_le32(dst + (size_t)y * 32u + (size_t)x * 4u);

            vmsvga_p8_sample_rgb(palette, idx, &r, &g, &b);
            expected = vmsvga_pack_scanout_rgb(r, g, b, 32u);
            CHECK(T, got == expected,
                  "scaled mismatch at (%u,%u): got 0x%08x want 0x%08x",
                  x, y, got, expected);
        }
    }

    /* Out-of-bounds destination must fail cleanly */
    CHECK(T,
          !vmsvga_p8_present_scaled_rect(
              src, sizeof(src), 4u, 0, 0, 4, 4,
              dst, sizeof(dst), 8u * 4u, 0, 0, 16, 16,
              0, 0, 16, 16, palette),
          "OOB scaled destination must fail");
}

/* ---------- Screen Target Deferred-Handoff & Palette State Model ---------- */

typedef struct MockRect {
    uint32_t x;
    uint32_t y;
    uint32_t w;
    uint32_t h;
} MockRect;

typedef struct MockScreenTargetModel {
    bool screen_defined;
    bool screen_frontend_deferred;
    uint32_t screen_width;
    uint32_t screen_height;
    uint32_t active_sid;

    bool surface_valid;
    bool content_valid;
    uint32_t surface_format;
    uint32_t surface_w;
    uint32_t surface_h;
    uint8_t *surface_shadow;
    size_t surface_shadow_size;

    uint8_t *screen_mirror;
    size_t screen_mirror_size;

    uint32_t palette[VMSVGA_PALETTE_REG_COUNT];

    uint32_t dirty_sid;
    uint32_t dirty_count;
    MockRect dirty_rect;
    bool handoff_coverage_full;

    /* Counters for assertions */
    uint64_t present_ok_count;
    uint64_t present_fail_count;
    uint64_t palette_enqueues;
    uint64_t palette_fast_skips;
    uint64_t quiesce_reject_count;
    uint64_t quiesce_drop_unpresentable_count;
    uint64_t frontend_releases;
} MockScreenTargetModel;

static bool mock_format_presentable(uint32_t fmt)
{
    return fmt == TEST_FMT_X8R8G8B8 || fmt == TEST_FMT_R5G6B5 ||
           fmt == TEST_FMT_P8;
}

static void mock_model_init(MockScreenTargetModel *m)
{
    memset(m, 0, sizeof(*m));
    m->active_sid = TEST_INVALID_SID;
    m->dirty_sid = TEST_INVALID_SID;
}

static void mock_model_destroy(MockScreenTargetModel *m)
{
    free(m->surface_shadow);
    free(m->screen_mirror);
    m->surface_shadow = NULL;
    m->screen_mirror = NULL;
}

static bool mock_model_flush(MockScreenTargetModel *m, bool inject_transient_err)
{
    bool full_refresh;

    if (m->dirty_count == 0) {
        return true;
    }
    if (m->dirty_sid != m->active_sid || !m->surface_valid ||
        m->surface_shadow == NULL || !mock_format_presentable(m->surface_format) ||
        inject_transient_err) {
        m->present_fail_count++;
        return false;
    }

    if (m->surface_format == TEST_FMT_P8) {
        if (!vmsvga_p8_present_rect_to_buffer(
                m->surface_shadow, m->surface_shadow_size, m->surface_w,
                m->dirty_rect.x, m->dirty_rect.y,
                m->screen_mirror, m->screen_mirror_size, m->screen_width * 4u,
                m->dirty_rect.x, m->dirty_rect.y, 32u,
                m->dirty_rect.w, m->dirty_rect.h, m->palette)) {
            m->present_fail_count++;
            return false;
        }
    } else if (m->surface_format == TEST_FMT_X8R8G8B8) {
        uint32_t row;
        for (row = 0; row < m->dirty_rect.h; row++) {
            size_t off = (size_t)(m->dirty_rect.y + row) * m->surface_w * 4u +
                         (size_t)m->dirty_rect.x * 4u;
            memcpy(m->screen_mirror + off, m->surface_shadow + off,
                   (size_t)m->dirty_rect.w * 4u);
        }
    } else if (m->surface_format == TEST_FMT_R5G6B5) {
        uint32_t row, col;
        for (row = 0; row < m->dirty_rect.h; row++) {
            for (col = 0; col < m->dirty_rect.w; col++) {
                size_t soff = (size_t)(m->dirty_rect.y + row) * m->surface_w * 2u +
                              (size_t)(m->dirty_rect.x + col) * 2u;
                size_t doff = (size_t)(m->dirty_rect.y + row) * m->screen_width * 4u +
                              (size_t)(m->dirty_rect.x + col) * 4u;
                uint16_t p = load_le16(m->surface_shadow + soff);
                uint8_t r = (uint8_t)(((p >> 11) * 527u + 23u) >> 6);
                uint8_t g = (uint8_t)((((p >> 5) & 0x3fu) * 259u + 33u) >> 6);
                uint8_t b = (uint8_t)(((p & 0x1fu) * 527u + 23u) >> 6);
                vmsvga_store_pixel_le(m->screen_mirror + doff, 4u,
                                      vmsvga_pack_scanout_rgb(r, g, b, 32u));
            }
        }
    }

    full_refresh = m->dirty_rect.x == 0 && m->dirty_rect.y == 0 &&
                   m->dirty_rect.w == m->surface_w &&
                   m->dirty_rect.h == m->surface_h;

    m->dirty_count = 0;
    m->dirty_sid = TEST_INVALID_SID;
    m->present_ok_count++;

    if (m->screen_frontend_deferred && full_refresh && m->handoff_coverage_full) {
        m->screen_frontend_deferred = false;
        m->handoff_coverage_full = false;
        m->frontend_releases++;
    }
    return true;
}

static bool mock_model_quiesce(MockScreenTargetModel *m, bool inject_transient_err)
{
    bool ok;

    if (m->dirty_count == 0) {
        m->dirty_sid = TEST_INVALID_SID;
        return true;
    }

    ok = mock_model_flush(m, inject_transient_err);
    if (!ok) {
        bool has_surface = m->surface_valid && m->surface_shadow != NULL;
        bool fmt_ok = has_surface && mock_format_presentable(m->surface_format);
        if (vmsvga_screen_target_quiesce_can_drop_unpresentable(
                ok, has_surface, fmt_ok)) {
            m->dirty_count = 0;
            m->dirty_sid = TEST_INVALID_SID;
            m->quiesce_drop_unpresentable_count++;
            return true;
        }
        m->quiesce_reject_count++;
        return false;
    }
    return true;
}

static bool mock_model_define_mode(MockScreenTargetModel *m, uint32_t sid,
                                   uint32_t fmt, uint32_t w, uint32_t h)
{
    uint32_t bypp;
    size_t shadow_bytes;
    size_t mirror_bytes;
    uint8_t *new_shadow;
    uint8_t *new_mirror;

    if (m->surface_valid && !mock_model_quiesce(m, false)) {
        return false;
    }

    bypp = (fmt == TEST_FMT_P8) ? 1u :
           (fmt == TEST_FMT_R5G6B5) ? 2u : 4u;
    shadow_bytes = (size_t)w * (size_t)h * bypp;
    mirror_bytes = (size_t)w * (size_t)h * 4u;
    new_shadow = calloc(1u, shadow_bytes);
    new_mirror = calloc(1u, mirror_bytes);
    if (new_shadow == NULL || new_mirror == NULL) {
        free(new_shadow);
        free(new_mirror);
        return false;
    }

    free(m->surface_shadow);
    free(m->screen_mirror);
    m->surface_shadow = new_shadow;
    m->surface_shadow_size = shadow_bytes;
    m->screen_mirror = new_mirror;
    m->screen_mirror_size = mirror_bytes;

    m->screen_defined = true;
    m->screen_frontend_deferred = true;
    m->screen_width = w;
    m->screen_height = h;
    m->active_sid = sid;
    m->surface_valid = true;
    m->content_valid = false;
    m->surface_format = fmt;
    m->surface_w = w;
    m->surface_h = h;
    m->dirty_count = 0;
    m->dirty_sid = TEST_INVALID_SID;
    m->handoff_coverage_full = false;
    return true;
}

static void mock_model_guest_update(MockScreenTargetModel *m, MockRect r,
                                    uint8_t fill_byte)
{
    uint32_t row;

    if (!m->surface_valid || m->surface_shadow == NULL) {
        return;
    }
    if (r.x >= m->surface_w || r.y >= m->surface_h || r.w == 0 || r.h == 0) {
        return;
    }
    if (r.w > m->surface_w - r.x) {
        r.w = m->surface_w - r.x;
    }
    if (r.h > m->surface_h - r.y) {
        r.h = m->surface_h - r.y;
    }

    if (m->surface_format == TEST_FMT_P8) {
        for (row = 0; row < r.h; row++) {
            memset(m->surface_shadow + (size_t)(r.y + row) * m->surface_w + r.x,
                   fill_byte, r.w);
        }
    } else {
        uint32_t bypp = (m->surface_format == TEST_FMT_R5G6B5) ? 2u : 4u;
        for (row = 0; row < r.h; row++) {
            memset(m->surface_shadow +
                       (size_t)(r.y + row) * m->surface_w * bypp +
                       (size_t)r.x * bypp,
                   fill_byte, (size_t)r.w * bypp);
        }
    }

    m->content_valid = true;
    if (r.x == 0 && r.y == 0 && r.w == m->surface_w && r.h == m->surface_h) {
        m->handoff_coverage_full = true;
    }
    m->dirty_sid = m->active_sid;
    m->dirty_count = 1u;
    m->dirty_rect = r;
}

static void mock_model_write_palette_reg(MockScreenTargetModel *m,
                                         uint32_t offset, uint32_t value)
{
    if (offset >= VMSVGA_PALETTE_REG_COUNT) {
        return;
    }
    m->palette[offset] = value & 0xffu;

    if (!vmsvga_screen_target_palette_needs_refresh(
            m->screen_defined, m->active_sid, TEST_INVALID_SID,
            m->surface_valid, m->content_valid, m->surface_format,
            m->surface_w, m->surface_h)) {
        return;
    }

    if (m->dirty_count == 1u && m->dirty_sid == m->active_sid &&
        m->dirty_rect.x == 0 && m->dirty_rect.y == 0 &&
        m->dirty_rect.w == m->surface_w && m->dirty_rect.h == m->surface_h) {
        m->palette_fast_skips++;
        return;
    }

    m->dirty_sid = m->active_sid;
    m->dirty_count = 1u;
    m->dirty_rect.x = 0;
    m->dirty_rect.y = 0;
    m->dirty_rect.w = m->surface_w;
    m->dirty_rect.h = m->surface_h;
    m->palette_enqueues++;
}

/* ---------- Layer A2: DirectDraw 3/6/6.1 Mode-Switch Reproduction ---------- */

static void test_ddraw_mode_switches_and_handoff(void)
{
    const char *T = "ddraw_mode_switches_and_handoff";
    MockScreenTargetModel m;
    uint32_t i;
    uint8_t r, g, b;
    uint32_t expected_px, got_px;

    mock_model_init(&m);

    /* Desktop starts in 1024x768@32 (X8R8G8B8) */
    CHECK(T, mock_model_define_mode(&m, 1u, TEST_FMT_X8R8G8B8, 64u, 48u),
          "desktop mode define failed");
    mock_model_guest_update(&m, (MockRect){ 0, 0, 64u, 48u }, 0x20u);
    CHECK(T, mock_model_flush(&m, false), "desktop flush failed");
    CHECK(T, !m.screen_frontend_deferred, "desktop frontend stayed deferred");

    /*
     * Street Fighter Zero & Army Men: Toys in Space:
     * Desktop -> 640x480@8 (SVGA3D_P8), partial 16x1 write, then full frame.
     */
    CHECK(T, mock_model_define_mode(&m, 1u, TEST_FMT_P8, 64u, 48u),
          "P8 640x480 mode define failed");
    CHECK(T, m.screen_frontend_deferred, "mode switch must defer frontend");

    for (i = 0; i < VMSVGA_PALETTE_REG_COUNT; i++) {
        mock_model_write_palette_reg(&m, i, (i * 11u + 3u) & 0xffu);
    }
    /* content_valid is still false so palette writes did not enqueue yet */
    CHECK(T, m.palette_enqueues == 0,
          "palette write before content_valid must not enqueue");

    /* Partial 16x1 update must succeed without present-failed, keeping deferred */
    mock_model_guest_update(&m, (MockRect){ 0, 0, 16u, 1u }, 7u);
    CHECK(T, mock_model_flush(&m, false), "partial P8 flush failed");
    CHECK(T, m.present_fail_count == 0, "unexpected present-failed");
    CHECK(T, m.screen_frontend_deferred,
          "partial 16x1 update must NOT prematurely release deferred frontend");

    /* Full P8 frame releases deferred frontend and renders palette RGB */
    mock_model_guest_update(&m, (MockRect){ 0, 0, 64u, 48u }, 42u);
    CHECK(T, mock_model_flush(&m, false), "full P8 flush failed");
    CHECK(T, !m.screen_frontend_deferred,
          "full P8 frame must release deferred frontend");
    CHECK(T, m.present_fail_count == 0, "zero present-failed required");

    vmsvga_p8_sample_rgb(m.palette, 42u, &r, &g, &b);
    expected_px = vmsvga_pack_scanout_rgb(r, g, b, 32u);
    got_px = load_le32(m.screen_mirror);
    CHECK(T, got_px == expected_px,
          "P8 scanout pixel mismatch: got 0x%08x want 0x%08x",
          got_px, expected_px);

    /*
     * Age of Empires II:
     * 800x600@8 (P8) with pending dirty frame -> mode switch to 640x480@16 (R5G6B5).
     * Must quiesce cleanly with ZERO SCREEN_TARGET_PENDING rejections!
     */
    CHECK(T, mock_model_define_mode(&m, 1u, TEST_FMT_P8, 80u, 60u),
          "AoE2 800x600 P8 define failed");
    mock_model_guest_update(&m, (MockRect){ 0, 0, 80u, 60u }, 19u);
    /* Leave dirty rect unflushed before next DEFINE_GB_SURFACE */
    CHECK(T, mock_model_define_mode(&m, 1u, TEST_FMT_R5G6B5, 64u, 48u),
          "AoE2 P8 -> R5G6B5 mode switch wedged with SCREEN_TARGET_PENDING");
    CHECK(T, m.quiesce_reject_count == 0,
          "unexpected quiesce rejection on P8 -> R5G6B5 switch");
    mock_model_guest_update(&m, (MockRect){ 0, 0, 64u, 48u }, 0x3cu);
    CHECK(T, mock_model_flush(&m, false), "AoE2 R5G6B5 flush failed");
    CHECK(T, !m.screen_frontend_deferred, "AoE2 R5G6B5 frontend stayed deferred");

    mock_model_destroy(&m);
}

/* ---------- Layer A3: Palette Animation 768-Write Coalescing ---------- */

static void test_palette_animation_coalescing(void)
{
    const char *T = "palette_animation_coalescing";
    MockScreenTargetModel m;
    uint32_t i;
    uint8_t r, g, b;
    uint32_t px_before, px_after, expected_after;

    mock_model_init(&m);
    CHECK(T, mock_model_define_mode(&m, 1u, TEST_FMT_P8, 32u, 24u),
          "P8 define failed");

    fill_test_palette(m.palette, 0u);
    mock_model_guest_update(&m, (MockRect){ 0, 0, 32u, 24u }, 99u);
    CHECK(T, mock_model_flush(&m, false), "initial P8 flush failed");
    px_before = load_le32(m.screen_mirror);

    /* Simulate IDirectDrawPalette::SetEntries (768 SVGA_REG_PALETTE writes) */
    m.palette_enqueues = 0;
    m.palette_fast_skips = 0;
    for (i = 0; i < VMSVGA_PALETTE_REG_COUNT; i++) {
        uint32_t entry = i / 3u;
        uint32_t chan = i % 3u;
        uint32_t val = (entry * (3u + chan * 2u) + 120u) & 0xffu;
        mock_model_write_palette_reg(&m, i, val);
    }

    CHECK(T, m.palette_enqueues == 1u,
          "expected 1 coalesced enqueue, got %" PRIu64, m.palette_enqueues);
    CHECK(T, m.palette_fast_skips == VMSVGA_PALETTE_REG_COUNT - 1u,
          "expected 767 fast skips, got %" PRIu64, m.palette_fast_skips);

    /* Display refresh re-presents P8 with new palette without new guest UPDATE */
    CHECK(T, mock_model_flush(&m, false), "palette re-present flush failed");
    px_after = load_le32(m.screen_mirror);
    vmsvga_p8_sample_rgb(m.palette, 99u, &r, &g, &b);
    expected_after = vmsvga_pack_scanout_rgb(r, g, b, 32u);

    CHECK(T, px_after == expected_after && px_after != px_before,
          "palette animation did not update scanout: before=0x%08x after=0x%08x want=0x%08x",
          px_before, px_after, expected_after);

    /* Non-P8 surface must NOT trigger palette refresh */
    CHECK(T, mock_model_define_mode(&m, 1u, TEST_FMT_X8R8G8B8, 32u, 24u),
          "X8R8G8B8 define failed");
    mock_model_guest_update(&m, (MockRect){ 0, 0, 32u, 24u }, 0x11u);
    CHECK(T, mock_model_flush(&m, false), "X8R8G8B8 flush failed");
    m.palette_enqueues = 0;
    for (i = 0; i < VMSVGA_PALETTE_REG_COUNT; i++) {
        mock_model_write_palette_reg(&m, i, i & 0xffu);
    }
    CHECK(T, m.palette_enqueues == 0 && m.dirty_count == 0,
          "non-P8 surface must ignore palette invalidation");

    mock_model_destroy(&m);
}

/* ---------- Layer A4: Unpresentable-Format Quiesce Safety ---------- */

static void test_unpresentable_quiesce_recovery(void)
{
    const char *T = "unpresentable_quiesce_recovery";
    MockScreenTargetModel m;

    mock_model_init(&m);
    CHECK(T, mock_model_define_mode(&m, 1u, TEST_FMT_UNPRESENTABLE_DXT1, 32u, 24u),
          "unpresentable surface define failed");
    mock_model_guest_update(&m, (MockRect){ 0, 0, 32u, 24u }, 0x77u);

    /* Direct flush fails, as format is unpresentable */
    CHECK(T, !mock_model_flush(&m, false),
          "unpresentable format flush must return false");

    /* Quiesce MUST drop unpresentable dirty rects instead of wedging forever */
    CHECK(T, mock_model_quiesce(&m, false),
          "quiesce must recover from unpresentable format");
    CHECK(T, m.quiesce_drop_unpresentable_count == 1u && m.dirty_count == 0,
          "unpresentable dirty rects were not dropped cleanly");

    /* Valid presentable format with transient backend failure must NOT drop */
    CHECK(T, mock_model_define_mode(&m, 1u, TEST_FMT_P8, 32u, 24u),
          "P8 define failed");
    mock_model_guest_update(&m, (MockRect){ 0, 0, 32u, 24u }, 0x22u);
    CHECK(T, !mock_model_quiesce(&m, true),
          "transient error on presentable format must NOT drop dirty rects");
    CHECK(T, m.dirty_count == 1u && m.quiesce_reject_count == 1u,
          "dirty rect unexpectedly dropped on transient error");
    /* Next retry succeeds */
    CHECK(T, mock_model_quiesce(&m, false), "quiesce retry must succeed");

    mock_model_destroy(&m);
}

/* ---------- Layer B/C/D: Adversarial Multi-Threaded Stress ---------- */

static _Thread_local bool tls_holds_bql = false;
static _Thread_local bool tls_holds_dev = false;

typedef struct StressCtx {
    pthread_mutex_t bql;
    pthread_mutex_t dev_lock;
    MockScreenTargetModel model;
    atomic_bool stop;
    atomic_uint_fast64_t palette_ops;
    atomic_uint_fast64_t update_ops;
    atomic_uint_fast64_t mode_switches;
    atomic_uint_fast64_t display_flushes;
    uint64_t seed;
    uint32_t iters;
} StressCtx;

static void stress_lock(StressCtx *ctx)
{
    CHECK("lock_order", !tls_holds_bql && !tls_holds_dev,
          "re-entrant lock attempt");
    pthread_mutex_lock(&ctx->bql);
    tls_holds_bql = true;
    pthread_mutex_lock(&ctx->dev_lock);
    tls_holds_dev = true;
}

static void stress_unlock(StressCtx *ctx)
{
    CHECK("lock_order", tls_holds_bql && tls_holds_dev,
          "unlock without holding BQL -> device_lock");
    tls_holds_dev = false;
    pthread_mutex_unlock(&ctx->dev_lock);
    tls_holds_bql = false;
    pthread_mutex_unlock(&ctx->bql);
}

static void *vcpu_io_thread(void *arg)
{
    StressCtx *ctx = (StressCtx *)arg;
    uint64_t rng = ctx->seed ^ 0x1111222233334444ULL;
    uint32_t i;
    const uint32_t fmts[4] = {
        TEST_FMT_P8, TEST_FMT_R5G6B5, TEST_FMT_X8R8G8B8, TEST_FMT_P8
    };
    const uint32_t widths[3] = { 32u, 48u, 64u };
    const uint32_t heights[3] = { 24u, 36u, 48u };

    for (i = 0; i < ctx->iters; i++) {
        uint64_t r = xorshift64(&rng);
        stress_lock(ctx);
        if ((r & 0x3fu) == 0u) {
            uint32_t fmt = fmts[(r >> 6) & 3u];
            uint32_t dim = (uint32_t)((r >> 8) % 3u);
            CHECK("stress_vcpu",
                  mock_model_define_mode(&ctx->model, 1u, fmt,
                                         widths[dim], heights[dim]),
                  "mode switch failed under concurrency");
            atomic_fetch_add(&ctx->mode_switches, 1u);
        } else {
            /* Burst of palette register writes */
            uint32_t base = (uint32_t)(r % (VMSVGA_PALETTE_REG_COUNT - 12u));
            uint32_t k;
            for (k = 0; k < 12u; k++) {
                mock_model_write_palette_reg(
                    &ctx->model, base + k,
                    (uint32_t)((r + k * 19u) & 0xffu));
            }
            atomic_fetch_add(&ctx->palette_ops, 12u);
        }
        stress_unlock(ctx);

        if ((i & 0x1fu) == 0u) {
            sched_yield();
        }
    }

    atomic_store(&ctx->stop, true);
    return NULL;
}

static void *fifo_writer_thread(void *arg)
{
    StressCtx *ctx = (StressCtx *)arg;
    uint64_t rng = ctx->seed ^ 0x5555666677778888ULL;

    while (!atomic_load(&ctx->stop)) {
        uint64_t r = xorshift64(&rng);
        stress_lock(ctx);
        if (ctx->model.surface_valid) {
            MockRect rect;
            if ((r & 3u) == 0u) {
                /* Full frame */
                rect.x = 0;
                rect.y = 0;
                rect.w = ctx->model.surface_w;
                rect.h = ctx->model.surface_h;
            } else {
                /* Partial dirty rect */
                rect.x = (uint32_t)(r % ctx->model.surface_w);
                rect.y = (uint32_t)((r >> 8) % ctx->model.surface_h);
                rect.w = 1u + (uint32_t)((r >> 16) % (ctx->model.surface_w - rect.x));
                rect.h = 1u + (uint32_t)((r >> 24) % (ctx->model.surface_h - rect.y));
            }
            mock_model_guest_update(&ctx->model, rect, (uint8_t)(r & 0xffu));
            atomic_fetch_add(&ctx->update_ops, 1u);
        }
        stress_unlock(ctx);
        sched_yield();
    }
    return NULL;
}

static void *display_refresh_thread(void *arg)
{
    StressCtx *ctx = (StressCtx *)arg;

    while (!atomic_load(&ctx->stop)) {
        stress_lock(ctx);
        CHECK("stress_display", mock_model_flush(&ctx->model, false),
              "display flush failed on presentable surface");
        atomic_fetch_add(&ctx->display_flushes, 1u);
        stress_unlock(ctx);
        sched_yield();
    }

    /* Final drain after vCPU stops */
    stress_lock(ctx);
    CHECK("stress_display_final", mock_model_flush(&ctx->model, false),
          "final display flush failed");
    stress_unlock(ctx);
    return NULL;
}

static void test_concurrent_p8_palette_and_mode_stress(void)
{
    const char *T = "concurrent_p8_palette_and_mode_stress";
    StressCtx ctx;
    pthread_t t_vcpu, t_fifo, t_disp;
    uint64_t start_ms;
    uint64_t elapsed_ms;

    memset(&ctx, 0, sizeof(ctx));
    pthread_mutex_init(&ctx.bql, NULL);
    pthread_mutex_init(&ctx.dev_lock, NULL);
    mock_model_init(&ctx.model);
    atomic_init(&ctx.stop, false);
    atomic_init(&ctx.palette_ops, 0);
    atomic_init(&ctx.update_ops, 0);
    atomic_init(&ctx.mode_switches, 0);
    atomic_init(&ctx.display_flushes, 0);
    ctx.seed = g_seed;
    ctx.iters = g_stress_iters;

    CHECK(T, mock_model_define_mode(&ctx.model, 1u, TEST_FMT_P8, 64u, 48u),
          "initial stress P8 mode failed");
    fill_test_palette(ctx.model.palette, 7u);

    start_ms = monotonic_ms();
    CHECK(T, pthread_create(&t_vcpu, NULL, vcpu_io_thread, &ctx) == 0,
          "pthread_create vcpu failed");
    CHECK(T, pthread_create(&t_fifo, NULL, fifo_writer_thread, &ctx) == 0,
          "pthread_create fifo failed");
    CHECK(T, pthread_create(&t_disp, NULL, display_refresh_thread, &ctx) == 0,
          "pthread_create display failed");

    pthread_join(t_vcpu, NULL);
    pthread_join(t_fifo, NULL);
    pthread_join(t_disp, NULL);
    elapsed_ms = monotonic_ms() - start_ms;

    CHECK(T, elapsed_ms < 25000ULL,
          "watchdog exceeded: %" PRIu64 " ms", elapsed_ms);
    CHECK(T, ctx.model.present_fail_count == 0,
          "unexpected present failures during stress: %" PRIu64,
          ctx.model.present_fail_count);
    CHECK(T, ctx.model.quiesce_reject_count == 0,
          "unexpected quiesce rejections during stress: %" PRIu64,
          ctx.model.quiesce_reject_count);
    CHECK(T, atomic_load(&ctx.mode_switches) > 0 &&
             atomic_load(&ctx.palette_ops) > 0 &&
             atomic_load(&ctx.display_flushes) > 0,
          "stress threads made insufficient progress");

    mock_model_destroy(&ctx.model);
    pthread_mutex_destroy(&ctx.dev_lock);
    pthread_mutex_destroy(&ctx.bql);
}

int main(int argc, char **argv)
{
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            g_seed = strtoull(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) {
            g_stress_iters = (uint32_t)strtoul(argv[++i], NULL, 0);
        }
    }

    test_p8_conversion_all_depths();
    test_p8_scaled_blit();
    test_ddraw_mode_switches_and_handoff();
    test_palette_animation_coalescing();
    test_unpresentable_quiesce_recovery();
    test_concurrent_p8_palette_and_mode_stress();

    printf("PASS test_vmsvga_screen_present (seed=0x%" PRIx64 ")\n", g_seed);
    return 0;
}
