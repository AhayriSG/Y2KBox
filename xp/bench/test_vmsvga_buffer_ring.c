/*
 * Deterministic & seeded state-machine verification for the VMware SVGA3D
 * DXVK dynamic vertex/index buffer ring, sparse-generation populated-range
 * tracking, ensure_buffer_populated backfill/fallback, StartIndex offsetting,
 * and non-ring buffer overlap recovery (mirrors hw/display/vmware_vga_dxvk.c).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RING_MIN_BYTES (4u * 1024u * 1024u)
#define RING_MAX_BYTES (8u * 1024u * 1024u)
#define RING_MAX_GUEST_BYTES (2u * 1024u * 1024u)
#define RING_EXTRA_BUDGET_BYTES (64u * 1024u * 1024u)
#define RING_ALIGN_BYTES 64u
#define RING_OVERLAP_UPGRADE_THRESHOLD 2u

#define INFLIGHT_MAX 16u
#define POPULATED_MAX 16u

static uint64_t g_seed = 0x4947493252494E47ULL;
static uint32_t g_model_steps = 30000u;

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

typedef struct {
    uint32_t start;
    uint32_t end;
} ByteRange;

typedef struct {
    bool is_ib;
    uint32_t stride; /* 2 or 4 for IB, 1 for VB */
    uint32_t guest_bytes;
    uint32_t host_bytes;
    uint32_t ring_base;
    uint32_t ring_cursor;
    bool ring_enabled;
    bool sparse_gen;
    bool last_was_overlap_discard;
    uint32_t overlap_count;
    uint32_t nooverwrite_ops;
    ByteRange inflight[INFLIGHT_MAX];
    uint32_t inflight_count;
    ByteRange populated[POPULATED_MAX];
    uint32_t populated_count;
    uint8_t *shadow;
    uint8_t *host_buf;
    /* Telemetry counters */
    uint64_t lock_discard;
    uint64_t lock_nooverwrite;
    uint64_t lock_flags_zero;
    uint64_t ring_upgrades;
    uint64_t ring_advances;
    uint64_t ring_wraps;
    uint64_t disjoint_ring_wraps;
    uint64_t copied_bytes;
    uint64_t backfill_nooverwrite;
    uint64_t backfill_full_shadow;
    uint64_t populated_hits;
} MockRingSurface;

typedef struct {
    uint64_t ring_extra_bytes;
} MockDxvkState;

static inline uint32_t align_up_u32(uint32_t v, uint32_t align)
{
    return (v + align - 1u) & ~(align - 1u);
}

static inline uint64_t xorshift64(uint64_t *state)
{
    uint64_t x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

static void inflight_reset(MockRingSurface *s)
{
    s->inflight_count = 0;
}

static bool inflight_overlaps(const MockRingSurface *s, uint32_t start,
                              uint32_t end)
{
    for (uint32_t i = 0; i < s->inflight_count; i++) {
        if (start < s->inflight[i].end && s->inflight[i].start < end) {
            return true;
        }
    }
    return false;
}

static void inflight_add(MockRingSurface *s, uint32_t start, uint32_t end)
{
    if (start >= end) {
        return;
    }
    for (uint32_t i = 0; i < s->inflight_count; ) {
        if (start <= s->inflight[i].end && s->inflight[i].start <= end) {
            if (s->inflight[i].start < start) {
                start = s->inflight[i].start;
            }
            if (s->inflight[i].end > end) {
                end = s->inflight[i].end;
            }
            s->inflight_count--;
            if (i < s->inflight_count) {
                s->inflight[i] = s->inflight[s->inflight_count];
            }
        } else {
            i++;
        }
    }
    if (s->inflight_count < INFLIGHT_MAX) {
        s->inflight[s->inflight_count].start = start;
        s->inflight[s->inflight_count].end = end;
        s->inflight_count++;
    } else {
        /* Conservative hull over-approximation (mirrors vmware_vga_dxvk.c). */
        uint32_t hull_start = start;
        uint32_t hull_end = end;
        for (uint32_t i = 0; i < s->inflight_count; i++) {
            if (s->inflight[i].start < hull_start) {
                hull_start = s->inflight[i].start;
            }
            if (s->inflight[i].end > hull_end) {
                hull_end = s->inflight[i].end;
            }
        }
        s->inflight[0].start = hull_start;
        s->inflight[0].end = hull_end;
        s->inflight_count = 1;
    }
}

static void populated_reset(MockRingSurface *s)
{
    s->populated_count = 0;
}

static void populated_set_full(MockRingSurface *s)
{
    if (s->guest_bytes == 0) {
        s->populated_count = 0;
        return;
    }
    s->populated[0].start = 0;
    s->populated[0].end = s->guest_bytes;
    s->populated_count = 1;
}

static bool populated_is_covered(const MockRingSurface *s, uint32_t start,
                                 uint32_t end)
{
    if (start >= end) {
        return true;
    }
    for (uint32_t i = 0; i < s->populated_count; i++) {
        if (s->populated[i].start <= start && s->populated[i].end >= end) {
            return true;
        }
    }
    return false;
}

/*
 * Strict-subset interval tracker: MUST NEVER merge across an unpopulated gap.
 * Mirrors vmsvga3d_dxvk_buffer_populated_add() in hw/display/vmware_vga_dxvk.c.
 */
static void populated_add(MockRingSurface *s, uint32_t start, uint32_t end)
{
    if (start >= end) {
        return;
    }
    for (uint32_t i = 0; i < s->populated_count; ) {
        if (start <= s->populated[i].end && s->populated[i].start <= end) {
            if (s->populated[i].start < start) {
                start = s->populated[i].start;
            }
            if (s->populated[i].end > end) {
                end = s->populated[i].end;
            }
            s->populated_count--;
            if (i < s->populated_count) {
                s->populated[i] = s->populated[s->populated_count];
            }
        } else {
            i++;
        }
    }
    if (s->populated_count < POPULATED_MAX) {
        s->populated[s->populated_count].start = start;
        s->populated[s->populated_count].end = end;
        s->populated_count++;
    } else {
        uint32_t smallest_idx = 0;
        uint32_t smallest_len = s->populated[0].end - s->populated[0].start;
        for (uint32_t i = 1; i < s->populated_count; i++) {
            uint32_t len = s->populated[i].end - s->populated[i].start;
            if (len < smallest_len) {
                smallest_len = len;
                smallest_idx = i;
            }
        }
        if ((end - start) > smallest_len) {
            s->populated[smallest_idx].start = start;
            s->populated[smallest_idx].end = end;
        }
    }
}

static void surface_init(MockRingSurface *s, bool is_ib, uint32_t stride,
                         uint32_t guest_bytes)
{
    memset(s, 0, sizeof(*s));
    s->is_ib = is_ib;
    s->stride = is_ib ? stride : 1u;
    s->guest_bytes = guest_bytes;
    s->host_bytes = guest_bytes;
    s->shadow = (uint8_t *)malloc(guest_bytes);
    s->host_buf = (uint8_t *)malloc(guest_bytes);
    CHECK("surface_init", s->shadow && s->host_buf, "malloc failed");
    for (uint32_t i = 0; i < guest_bytes; i++) {
        s->shadow[i] = (uint8_t)((i * 37u + 11u) & 0xFFu);
    }
    memcpy(s->host_buf, s->shadow, guest_bytes);
    populated_set_full(s);
}

static void surface_destroy(MockRingSurface *s)
{
    free(s->shadow);
    free(s->host_buf);
    memset(s, 0, sizeof(*s));
}

static bool try_upgrade_ring(MockDxvkState *d, MockRingSurface *s)
{
    if (s->ring_enabled || s->guest_bytes == 0 ||
        s->guest_bytes > RING_MAX_GUEST_BYTES) {
        return false;
    }
    uint32_t target = align_up_u32(s->guest_bytes * 4u, RING_ALIGN_BYTES);
    if (target < RING_MIN_BYTES) {
        target = RING_MIN_BYTES;
    }
    if (target > RING_MAX_BYTES) {
        target = RING_MAX_BYTES;
    }
    if (target <= s->guest_bytes) {
        return false;
    }
    uint64_t extra = (uint64_t)(target - s->guest_bytes);
    if (d->ring_extra_bytes + extra > RING_EXTRA_BUDGET_BYTES) {
        return false;
    }
    uint8_t *new_host = (uint8_t *)malloc(target);
    CHECK("upgrade_ring", new_host != NULL, "malloc failed");
    /* Fill untouched host ring memory with poison 0xCD to catch stale reads! */
    memset(new_host, 0xCD, target);
    memcpy(new_host, s->shadow, s->guest_bytes);
    free(s->host_buf);
    s->host_buf = new_host;
    s->host_bytes = target;
    s->ring_enabled = true;
    s->ring_base = 0;
    s->ring_cursor = align_up_u32(s->guest_bytes, RING_ALIGN_BYTES);
    s->sparse_gen = false;
    s->last_was_overlap_discard = false;
    inflight_reset(s);
    populated_set_full(s);
    d->ring_extra_bytes += extra;
    s->ring_upgrades++;
    return true;
}

/*
 * Mirrors vmsvga3d_dxvk_upload_buffer_range() dynamic lock / ring logic.
 */
static void upload_range(MockDxvkState *d, MockRingSurface *s,
                         uint32_t offset, const uint8_t *data, uint32_t size)
{
    CHECK("upload_bounds", offset + size <= s->guest_bytes,
          "upload out of bounds: offset=%u size=%u guest=%u",
          offset, size, s->guest_bytes);
    memcpy(s->shadow + offset, data, size);

    if (offset == 0 && size == s->guest_bytes) {
        /* Full-buffer upload -> DISCARD at base 0. */
        memset(s->host_buf, 0xCD, s->host_bytes);
        memcpy(s->host_buf, s->shadow, s->guest_bytes);
        s->copied_bytes += s->guest_bytes;
        s->lock_discard++;
        s->ring_base = 0;
        s->ring_cursor = s->ring_enabled
            ? align_up_u32(s->guest_bytes, RING_ALIGN_BYTES) : 0;
        s->sparse_gen = false;
        s->last_was_overlap_discard = false;
        s->overlap_count = 0;
        s->nooverwrite_ops = 0;
        inflight_reset(s);
        inflight_add(s, 0, s->guest_bytes);
        populated_set_full(s);
        return;
    }

    uint32_t host_offset = s->ring_base + offset;
    uint32_t host_end = host_offset + size;
    bool inflight_hit = inflight_overlaps(s, host_offset, host_end);

    if (!inflight_hit) {
        if (host_end <= s->host_bytes) {
            memcpy(s->host_buf + host_offset, s->shadow + offset, size);
            s->copied_bytes += size;
            s->lock_nooverwrite++;
            if (s->ring_enabled) {
                uint32_t end_aligned = align_up_u32(host_end, RING_ALIGN_BYTES);
                if (end_aligned > s->ring_cursor) {
                    s->ring_cursor = end_aligned;
                }
            }
            inflight_add(s, host_offset, host_end);
            populated_add(s, offset, offset + size);
            s->last_was_overlap_discard = false;
            s->nooverwrite_ops++;
            if (s->nooverwrite_ops >= 4u) {
                s->overlap_count = 0;
            }
            return;
        }
        if (s->ring_enabled) {
            /*
             * Disjoint subrange grew past host_bytes -> sparse DISCARD wrap to
             * base 0 copying ONLY [offset, offset + size). Untouched ranges
             * remain absent in populated and backfill on demand before draws.
             */
            memset(s->host_buf, 0xCD, s->host_bytes);
            memcpy(s->host_buf + offset, s->shadow + offset, size);
            s->copied_bytes += size;
            s->lock_discard++;
            s->ring_wraps++;
            s->disjoint_ring_wraps++;
            s->ring_base = 0;
            s->ring_cursor = align_up_u32(offset + size, RING_ALIGN_BYTES);
            s->sparse_gen = true;
            s->last_was_overlap_discard = false;
            inflight_reset(s);
            inflight_add(s, offset, offset + size);
            populated_reset(s);
            populated_add(s, offset, offset + size);
            return;
        }
    }

    /* Overlap detected */
    s->overlap_count++;
    s->nooverwrite_ops = 0;

    if (!s->ring_enabled &&
        s->overlap_count >= RING_OVERLAP_UPGRADE_THRESHOLD &&
        try_upgrade_ring(d, s)) {
        /* Upgrade just uploaded full shadow at base 0. */
        inflight_add(s, 0, s->guest_bytes);
        return;
    }

    if (s->ring_enabled) {
        uint32_t base_align = RING_ALIGN_BYTES;
        uint32_t next_base = align_up_u32(s->ring_cursor, base_align);
        uint32_t next_host_off = next_base + offset;
        uint32_t next_host_end = next_host_off + size;
        if (next_host_end <= s->host_bytes) {
            /* Sparse ring advance via NOOVERWRITE (only copy [offset, offset+size)). */
            memcpy(s->host_buf + next_host_off, s->shadow + offset, size);
            s->copied_bytes += size;
            s->lock_nooverwrite++;
            s->ring_advances++;
            s->ring_base = next_base;
            s->ring_cursor = align_up_u32(next_host_end, RING_ALIGN_BYTES);
            s->sparse_gen = true;
            s->last_was_overlap_discard = false;
            inflight_add(s, next_host_off, next_host_end);
            populated_reset(s);
            populated_add(s, offset, offset + size);
            return;
        }
        /* Ring full -> DISCARD wrap to base 0 (sparse). */
        memset(s->host_buf, 0xCD, s->host_bytes);
        memcpy(s->host_buf + offset, s->shadow + offset, size);
        s->copied_bytes += size;
        s->lock_discard++;
        s->ring_wraps++;
        s->ring_base = 0;
        s->ring_cursor = align_up_u32(offset + size, RING_ALIGN_BYTES);
        s->sparse_gen = true;
        s->last_was_overlap_discard = false;
        inflight_reset(s);
        inflight_add(s, offset, offset + size);
        populated_reset(s);
        populated_add(s, offset, offset + size);
        return;
    }

    /* Non-ring fallback: Lock(..., flags=0) on subrange. */
    memcpy(s->host_buf + offset, s->shadow + offset, size);
    s->copied_bytes += size;
    s->lock_flags_zero++;
    s->last_was_overlap_discard = false;
    inflight_add(s, offset, offset + size);
    populated_add(s, offset, offset + size);
}

/*
 * Mirrors vmsvga3d_dxvk_surface_ensure_buffer_populated().
 */
static void ensure_buffer_populated(MockRingSurface *s, uint32_t start,
                                    uint32_t end)
{
    if (!s->sparse_gen || start >= end) {
        return;
    }
    if (end > s->guest_bytes) {
        end = s->guest_bytes;
    }
    if (populated_is_covered(s, start, end)) {
        s->populated_hits++;
        return;
    }

    uint32_t host_start = s->ring_base + start;
    uint32_t host_end = s->ring_base + end;
    if (host_end <= s->host_bytes &&
        !inflight_overlaps(s, host_start, host_end)) {
        memcpy(s->host_buf + host_start, s->shadow + start, end - start);
        s->copied_bytes += (end - start);
        s->lock_nooverwrite++;
        s->backfill_nooverwrite++;
        if (s->ring_enabled) {
            uint32_t end_aligned = align_up_u32(host_end, RING_ALIGN_BYTES);
            if (end_aligned > s->ring_cursor) {
                s->ring_cursor = end_aligned;
            }
        }
        inflight_add(s, host_start, host_end);
        populated_add(s, start, end);
        return;
    }

    /* Safe full-shadow fallback. */
    if (s->ring_enabled) {
        uint32_t next_base = align_up_u32(s->ring_cursor, RING_ALIGN_BYTES);
        if (next_base + s->guest_bytes <= s->host_bytes) {
            memcpy(s->host_buf + next_base, s->shadow, s->guest_bytes);
            s->lock_nooverwrite++;
            s->backfill_full_shadow++;
            s->ring_base = next_base;
            s->ring_cursor = align_up_u32(next_base + s->guest_bytes,
                                          RING_ALIGN_BYTES);
            s->sparse_gen = false;
            inflight_add(s, next_base, next_base + s->guest_bytes);
            populated_set_full(s);
            return;
        }
    }
    memset(s->host_buf, 0xCD, s->host_bytes);
    memcpy(s->host_buf, s->shadow, s->guest_bytes);
    s->lock_discard++;
    s->backfill_full_shadow++;
    s->ring_base = 0;
    s->ring_cursor = s->ring_enabled
        ? align_up_u32(s->guest_bytes, RING_ALIGN_BYTES) : 0;
    s->sparse_gen = false;
    inflight_reset(s);
    inflight_add(s, 0, s->guest_bytes);
    populated_set_full(s);
}

static void verify_draw_read(const char *test_name, MockRingSurface *s,
                             uint32_t start, uint32_t end)
{
    ensure_buffer_populated(s, start, end);
    if (s->is_ib) {
        CHECK(test_name, (s->ring_base % s->stride) == 0,
              "IB ring_base=%u not aligned to stride=%u",
              s->ring_base, s->stride);
        uint32_t start_idx = start / s->stride;
        uint32_t ring_base_idx = s->ring_base / s->stride;
        uint32_t eff_byte = (start_idx + ring_base_idx) * s->stride;
        CHECK(test_name, eff_byte == s->ring_base + start,
              "StartIndex byte mismatch: eff=%u expected=%u",
              eff_byte, s->ring_base + start);
    }
    CHECK(test_name, s->ring_base + end <= s->host_bytes,
          "draw read exceeds host_bytes: base=%u end=%u host=%u",
          s->ring_base, end, s->host_bytes);
    CHECK(test_name,
          memcmp(s->host_buf + s->ring_base + start, s->shadow + start,
                 end - start) == 0,
          "DATA CORRUPTION on draw [%u, %u) at ring_base=%u (sparse=%d)",
          start, end, s->ring_base, (int)s->sparse_gen);
}

static void test_populated_strict_subset_invariant(void)
{
    MockRingSurface s;
    surface_init(&s, false, 1u, 65536u);
    populated_reset(&s);

    /* Insert 24 disjoint ranges (> POPULATED_MAX = 16). */
    for (uint32_t i = 0; i < 24u; i++) {
        uint32_t st = i * 1000u;
        uint32_t en = st + 100u + i * 10u;
        populated_add(&s, st, en);
    }
    CHECK("strict_subset_count", s.populated_count == POPULATED_MAX,
          "expected %u populated entries, got %u",
          POPULATED_MAX, s.populated_count);

    /* Every unpopulated gap [i*1000 + 400, i*1000 + 900) MUST NOT be covered! */
    for (uint32_t i = 0; i < 24u; i++) {
        uint32_t gap_st = i * 1000u + 400u;
        uint32_t gap_en = i * 1000u + 900u;
        CHECK("strict_subset_gap", !populated_is_covered(&s, gap_st, gap_en),
              "gap [%u, %u) falsely marked covered!", gap_st, gap_en);
    }
    /* The largest 16 intervals (i=8..23) MUST be retained and covered. */
    for (uint32_t i = 8u; i < 24u; i++) {
        uint32_t st = i * 1000u;
        uint32_t en = st + 100u + i * 10u;
        CHECK("strict_subset_retained", populated_is_covered(&s, st, en),
              "largest interval [%u, %u) unexpectedly evicted", st, en);
    }
    surface_destroy(&s);
    printf("  [PASS] populated_strict_subset_invariant\n");
}

static void test_igi2_sid12_ib_streaming(void)
{
    MockDxvkState d = {0};
    MockRingSurface s;
    const uint32_t guest_bytes = 360u * 1024u;
    const uint32_t slice_bytes = 5500u; /* ~5.5 KB IGI-2 sid=12 median slice */
    uint8_t payload[5500];

    surface_init(&s, true, 2u, guest_bytes);
    uint32_t pos = 0;
    for (uint32_t step = 0; step < 4000u; step++) {
        if (pos + slice_bytes > guest_bytes) {
            pos = 0;
        }
        memset(payload, (int)((step * 13u + 7u) & 0xFFu), slice_bytes);
        upload_range(&d, &s, pos, payload, slice_bytes);
        verify_draw_read("sid12_stream", &s, pos, pos + slice_bytes);
        pos += slice_bytes;
    }

    CHECK("sid12_upgraded", s.ring_enabled && s.ring_upgrades == 1u,
          "sid=12 failed to upgrade to ring");
    CHECK("sid12_zero_stalls_post_upgrade", s.lock_flags_zero <= 1u,
          "too many flags=0 stalls: %" PRIu64, s.lock_flags_zero);
    CHECK("sid12_ring_active", s.ring_advances > 10u && s.ring_wraps > 2u,
          "expected sparse ring advances (%" PRIu64 ") and wraps (%" PRIu64 ")",
          s.ring_advances, s.ring_wraps);
    CHECK("sid12_no_full_backfill", s.backfill_full_shadow == 0,
          "streaming draw unexpectedly triggered full shadow backfill");

    printf("  [PASS] igi2_sid12_ib_streaming (upgrades=%" PRIu64
           " flags0=%" PRIu64 " noow=%" PRIu64 " discard=%" PRIu64
           " advances=%" PRIu64 " wraps=%" PRIu64 " pop_hits=%" PRIu64 ")\n",
           s.ring_upgrades, s.lock_flags_zero, s.lock_nooverwrite,
           s.lock_discard, s.ring_advances, s.ring_wraps, s.populated_hits);
    surface_destroy(&s);
}

static void test_igi2_sid5_vb_and_sid6_disjoint_slots(void)
{
    MockDxvkState d = {0};
    MockRingSurface vb5, ib6;
    uint8_t buf[16384];

    /* sid=5: 480 KB VB, repeating hot subrange [19504, 20592) + occasional static read [0, 4096). */
    surface_init(&vb5, false, 1u, 480u * 1024u);
    for (uint32_t i = 0; i < 600u; i++) {
        memset(buf, (int)((i + 1u) & 0xFFu), 1088u);
        upload_range(&d, &vb5, 19504u, buf, 1088u);
        verify_draw_read("sid5_hot", &vb5, 19504u, 20592u);
        if ((i % 25u) == 10u) {
            /* Draw referencing untouched static prefix of the same VB! */
            verify_draw_read("sid5_static_backfill", &vb5, 0u, 4096u);
        }
    }
    CHECK("sid5_upgraded", vb5.ring_enabled && vb5.lock_flags_zero <= 1u,
          "sid=5 ring upgrade failed: ring=%d flags0=%" PRIu64,
          (int)vb5.ring_enabled, vb5.lock_flags_zero);
    CHECK("sid5_backfilled",
          (vb5.backfill_nooverwrite + vb5.backfill_full_shadow) > 0,
          "sid=5 static backfill path was not exercised");

    /* sid=6: 1 MB IB with disjoint fixed slots + cross-slot reads. */
    const uint32_t slots[5] = { 260000u, 220000u, 180000u, 140000u, 100000u };
    surface_init(&ib6, true, 2u, 1024u * 1024u);
    for (uint32_t round = 0; round < 300u; round++) {
        uint32_t slot = slots[round % 5u];
        memset(buf, (int)((round * 19u) & 0xFFu), 8192u);
        upload_range(&d, &ib6, slot, buf, 8192u);
        verify_draw_read("sid6_slot", &ib6, slot, slot + 8192u);
        if (round >= 5u && (round % 17u) == 0u) {
            uint32_t prev_slot = slots[(round - 2u) % 5u];
            verify_draw_read("sid6_cross_slot", &ib6, prev_slot,
                             prev_slot + 8192u);
        }
    }
    CHECK("sid6_upgraded", ib6.ring_enabled && ib6.lock_flags_zero <= 1u,
          "sid=6 ring upgrade failed: ring=%d flags0=%" PRIu64,
          (int)ib6.ring_enabled, ib6.lock_flags_zero);

    printf("  [PASS] igi2_sid5_vb_and_sid6_disjoint_slots (vb5_bf_noow=%" PRIu64
           " vb5_bf_full=%" PRIu64 " ib6_adv=%" PRIu64 " ib6_bf_noow=%" PRIu64 ")\n",
           vb5.backfill_nooverwrite, vb5.backfill_full_shadow,
           ib6.ring_advances, ib6.backfill_nooverwrite);
    surface_destroy(&vb5);
    surface_destroy(&ib6);
}

static void test_disjoint_ring_wrap_sparse_discard(void)
{
    MockDxvkState d = {0};
    MockRingSurface ib;
    uint8_t buf[8192];

    /* 1 MiB guest buffer upgrades to 4 MiB host ring on overlap. */
    surface_init(&ib, true, 2u, 1024u * 1024u);

    /* Trigger ring upgrade via 1 initial write + 2 overlaps on [0, 4096). */
    memset(buf, 0x41, 4096u);
    upload_range(&d, &ib, 0u, buf, 4096u);
    memset(buf, 0x42, 4096u);
    upload_range(&d, &ib, 0u, buf, 4096u);
    memset(buf, 0x43, 4096u);
    upload_range(&d, &ib, 0u, buf, 4096u);
    CHECK("disjoint_wrap_upgraded", ib.ring_enabled && ib.host_bytes > ib.guest_bytes,
          "expected ring upgrade: enabled=%d host=%u guest=%u",
          (int)ib.ring_enabled, ib.host_bytes, ib.guest_bytes);

    /*
     * Advance ring_base toward the end of the 4 MiB host ring via repeated
     * low-offset writes until a high-offset disjoint write exceeds host_bytes.
     */
    const uint32_t high_off = 960u * 1024u;
    const uint32_t high_sz = 4096u;
    uint32_t guard = 0;
    while ((uint64_t)ib.ring_base + high_off + high_sz <= ib.host_bytes) {
        uint32_t step_off = 0u;
        uint32_t step_sz = 512u * 1024u;
        uint8_t *big = (uint8_t *)malloc(step_sz);
        CHECK("disjoint_wrap_malloc", big != NULL, "malloc failed");
        memset(big, (int)(0x50u + (guard & 0x1Fu)), step_sz);
        upload_range(&d, &ib, step_off, big, step_sz);
        free(big);
        guard++;
        CHECK("disjoint_wrap_guard", guard < 32u,
              "failed to advance ring_base near host_bytes");
    }

    /* Now [high_off, high_off + high_sz) is disjoint from inflight AND overflows host_bytes! */
    uint64_t copied_before = ib.copied_bytes;
    uint64_t wraps_before = ib.disjoint_ring_wraps;
    uint64_t discards_before = ib.lock_discard;
    memset(buf, 0xA7, high_sz);
    buf[0] = 0xDE;
    buf[high_sz - 1u] = 0xAD;
    upload_range(&d, &ib, high_off, buf, high_sz);

    CHECK("disjoint_wrap_sparse_count",
          ib.disjoint_ring_wraps == wraps_before + 1u &&
          ib.lock_discard == discards_before + 1u &&
          ib.ring_base == 0u && ib.sparse_gen,
          "expected sparse disjoint ring-wrap: wraps=%" PRIu64 " discards=%" PRIu64
          " base=%u sparse=%d",
          ib.disjoint_ring_wraps, ib.lock_discard, ib.ring_base, (int)ib.sparse_gen);
    CHECK("disjoint_wrap_no_overcopy",
          ib.copied_bytes - copied_before == high_sz,
          "disjoint ring-wrap copied %" PRIu64 " bytes instead of %u",
          ib.copied_bytes - copied_before, high_sz);

    /* Drawing the freshly uploaded slice requires ZERO backfill copies. */
    uint64_t bf_before = ib.backfill_nooverwrite + ib.backfill_full_shadow;
    verify_draw_read("disjoint_wrap_hot", &ib, high_off, high_off + high_sz);
    CHECK("disjoint_wrap_hot_no_bf",
          ib.backfill_nooverwrite + ib.backfill_full_shadow == bf_before,
          "hot slice should already be populated");

    /* Drawing an earlier untouched slice triggers on-demand sparse backfill and matches shadow! */
    verify_draw_read("disjoint_wrap_backfill", &ib, 0u, 8192u);
    CHECK("disjoint_wrap_backfilled",
          ib.backfill_nooverwrite > 0u && ib.backfill_full_shadow == 0u,
          "expected sparse NOOVERWRITE backfill: noow=%" PRIu64 " full=%" PRIu64,
          ib.backfill_nooverwrite, ib.backfill_full_shadow);

    printf("  [PASS] disjoint_ring_wrap_sparse_discard (copied=%u vs guest=%u bf_noow=%" PRIu64 ")\n",
           high_sz, ib.guest_bytes, ib.backfill_nooverwrite);
    surface_destroy(&ib);
}

static void test_non_ring_large_buffer_recovery(void)
{
    MockDxvkState d = {0};
    MockRingSurface big;
    uint8_t chunk[4096];

    /* 3 MiB > RING_MAX_GUEST_BYTES (2 MiB): ineligible for ring upgrade. */
    surface_init(&big, false, 1u, 3u * 1024u * 1024u);

    memset(chunk, 0x11, sizeof(chunk));
    upload_range(&d, &big, 0u, chunk, sizeof(chunk));
    /* Overlap on [0, 4096) -> flags=0 fallback */
    memset(chunk, 0x22, sizeof(chunk));
    upload_range(&d, &big, 0u, chunk, sizeof(chunk));
    CHECK("big_not_ring", !big.ring_enabled && big.lock_flags_zero == 1u,
          "unexpected ring state on 3 MiB buffer");
    CHECK("big_not_trapped", !big.last_was_overlap_discard,
          "non-ring flags=0 must not latch last_was_overlap_discard");

    /* 4 subsequent non-overlapping writes MUST use NOOVERWRITE and reset overlap_count. */
    for (uint32_t i = 1u; i <= 4u; i++) {
        memset(chunk, (int)(0x30u + i), sizeof(chunk));
        upload_range(&d, &big, i * 4096u, chunk, sizeof(chunk));
    }
    CHECK("big_recovered",
          big.lock_flags_zero == 1u && big.overlap_count == 0u &&
          big.lock_nooverwrite == 5u,
          "non-ring recovery failed: flags0=%" PRIu64 " overlap=%u noow=%" PRIu64,
          big.lock_flags_zero, big.overlap_count, big.lock_nooverwrite);

    verify_draw_read("big_verify", &big, 0u, 20480u);
    surface_destroy(&big);
    printf("  [PASS] non_ring_large_buffer_recovery\n");
}

static void test_randomized_seeded_model_verifier(void)
{
    uint64_t rng = g_seed ^ 0x9E3779B97F4A7C15ULL;
    MockDxvkState d = {0};
    const uint32_t sizes[4] = { 16384u, 131072u, 368640u, 2500000u };
    const bool is_ib[4] = { true, false, true, false };
    const uint32_t strides[4] = { 2u, 1u, 4u, 1u };
    MockRingSurface surfs[4];
    uint8_t *scratch = (uint8_t *)malloc(2500000u);
    CHECK("rnd_alloc", scratch != NULL, "malloc failed");

    for (int i = 0; i < 4; i++) {
        surface_init(&surfs[i], is_ib[i], strides[i], sizes[i]);
    }

    uint64_t draws_checked = 0;
    uint64_t uploads = 0;

    for (uint32_t step = 0; step < g_model_steps; step++) {
        uint32_t idx = (uint32_t)(xorshift64(&rng) % 4u);
        MockRingSurface *s = &surfs[idx];
        uint32_t op = (uint32_t)(xorshift64(&rng) % 10u);

        if (op < 5u) {
            /* Subrange upload (aligned to stride for IB). */
            uint32_t max_sz = s->guest_bytes < 16384u ? s->guest_bytes : 16384u;
            uint32_t sz = (uint32_t)(xorshift64(&rng) % max_sz) + s->stride;
            sz = (sz / s->stride) * s->stride;
            if (sz == 0) sz = s->stride;
            if (sz > s->guest_bytes) sz = s->guest_bytes;
            uint32_t max_off = s->guest_bytes - sz;
            uint32_t off = max_off ? (uint32_t)(xorshift64(&rng) % (max_off + 1u)) : 0u;
            off = (off / s->stride) * s->stride;
            uint8_t fill = (uint8_t)(xorshift64(&rng) & 0xFFu);
            memset(scratch, fill, sz);
            scratch[0] ^= (uint8_t)(step & 0xFFu);
            scratch[sz - 1u] ^= (uint8_t)((step >> 8) & 0xFFu);
            upload_range(&d, s, off, scratch, sz);
            uploads++;
            /* Immediate draw of uploaded slice 50% of the time */
            if (xorshift64(&rng) & 1u) {
                verify_draw_read("rnd_immediate_draw", s, off, off + sz);
                draws_checked++;
            }
        } else if (op < 9u) {
            /* Random draw reading arbitrary (possibly untouched) slice! */
            uint32_t max_sz = s->guest_bytes < 32768u ? s->guest_bytes : 32768u;
            uint32_t sz = (uint32_t)(xorshift64(&rng) % max_sz) + s->stride;
            sz = (sz / s->stride) * s->stride;
            if (sz == 0) sz = s->stride;
            if (sz > s->guest_bytes) sz = s->guest_bytes;
            uint32_t max_off = s->guest_bytes - sz;
            uint32_t off = max_off ? (uint32_t)(xorshift64(&rng) % (max_off + 1u)) : 0u;
            off = (off / s->stride) * s->stride;
            verify_draw_read("rnd_arbitrary_draw", s, off, off + sz);
            draws_checked++;
        } else {
            /* Occasional full-buffer replace (10% of ops). */
            uint8_t fill = (uint8_t)(xorshift64(&rng) & 0xFFu);
            memset(scratch, fill, s->guest_bytes);
            scratch[0] = (uint8_t)(step & 0xFFu);
            upload_range(&d, s, 0u, scratch, s->guest_bytes);
            uploads++;
        }
    }

    for (int i = 0; i < 4; i++) {
        surface_destroy(&surfs[i]);
    }
    free(scratch);
    printf("  [PASS] randomized_seeded_model_verifier (steps=%u uploads=%" PRIu64
           " draws_checked=%" PRIu64 ")\n",
           g_model_steps, uploads, draws_checked);
}

static void parse_args(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            g_seed = strtoull(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) {
            g_model_steps = (uint32_t)strtoul(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--quick") == 0) {
            g_model_steps = 5000u;
        }
    }
}

int main(int argc, char **argv)
{
    parse_args(argc, argv);
    printf("test_vmsvga_buffer_ring: seed=0x%" PRIx64 " steps=%u\n",
           g_seed, g_model_steps);
    test_populated_strict_subset_invariant();
    test_igi2_sid12_ib_streaming();
    test_igi2_sid5_vb_and_sid6_disjoint_slots();
    test_disjoint_ring_wrap_sparse_discard();
    test_non_ring_large_buffer_recovery();
    test_randomized_seeded_model_verifier();
    printf("test_vmsvga_buffer_ring: ALL PASSED (seed=0x%" PRIx64 ")\n", g_seed);
    return 0;
}
