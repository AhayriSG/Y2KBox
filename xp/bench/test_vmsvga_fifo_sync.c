/*
 * Comprehensive verification for VMware SVGA II FIFO synchronization:
 *   - Layer A: Full lifecycle deterministic unit tests (ring boundaries,
 *     wraparound, malformed geometry, BUSY/SYNC/BH protocol, Dekker lost-wakeup,
 *     nested sync, wraparound false-stall, reset/disable/teardown).
 *   - Layer A2: Deterministic seeded state-machine model verifier checking all
 *     9 synchronization & ring invariants.
 *   - Layer B: Adversarial multi-threaded concurrency stress tests with real
 *     ring wraparound, payload checksums, forced scheduling pauses, mode-change/
 *     reset/reinit interleaving, and explicit deadline watchdogs.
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

#include "hw/display/include/vmsvga_fifo_sync.h"
#include "include/ui/sdl2-refresh.h"

static uint64_t g_seed = 0x59324b424f583336ULL;
static uint32_t g_stress_batches = 40000u;
static uint32_t g_model_steps = 50000u;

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

#if defined(__SANITIZE_THREAD__)
static _Atomic uint32_t g_tsan_fence_word;
#endif

static inline void full_mb(void)
{
#if defined(__SANITIZE_THREAD__)
    (void)atomic_fetch_add_explicit(&g_tsan_fence_word, 0u,
                                    memory_order_seq_cst);
#else
    atomic_thread_fence(memory_order_seq_cst);
#endif
}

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

static void portable_sleep_us(unsigned int us)
{
#ifdef _WIN32
    if (us < 1000u) {
        SwitchToThread();
    } else {
        Sleep((DWORD)(us / 1000u));
    }
#else
    struct timespec ts;
    ts.tv_sec = us / 1000000u;
    ts.tv_nsec = (long)(us % 1000000u) * 1000L;
    nanosleep(&ts, NULL);
#endif
}

/* ---------- Layer A: Deterministic Unit Tests ---------- */

typedef struct MockFifoState {
    bool pending;
    bool pending_after_barrier;
    bool inject_race_in_barrier;
    bool sync;
    bool busy;
    int bh_schedules;
    int barriers;
} MockFifoState;

static bool mock_is_pending(void *opaque)
{
    return ((MockFifoState *)opaque)->pending;
}

static void mock_set_sync(void *opaque, bool active)
{
    ((MockFifoState *)opaque)->sync = active;
}

static void mock_set_busy(void *opaque, bool busy)
{
    ((MockFifoState *)opaque)->busy = busy;
}

static void mock_memory_barrier(void *opaque)
{
    MockFifoState *m = opaque;
    m->barriers++;
    if (m->inject_race_in_barrier) {
        CHECK("dekker_barrier_order", !m->busy,
              "BUSY must be cleared before Dekker barrier");
        m->pending = m->pending_after_barrier;
    }
}

static void mock_schedule_bh(void *opaque)
{
    ((MockFifoState *)opaque)->bh_schedules++;
}

static const VmsvgaFifoSyncOps mock_ops = {
    .is_pending = mock_is_pending,
    .set_sync = mock_set_sync,
    .set_busy = mock_set_busy,
    .memory_barrier = mock_memory_barrier,
    .schedule_bh = mock_schedule_bh,
};

static void test_ring_geometry_and_wraparound(void)
{
    const char *T = "ring_geometry";
    const uint32_t fifo_size = 64u * 1024u;
    const uint32_t min = 0x494u;
    const uint32_t max = fifo_size;
    const uint32_t span = max - min;

    /* Valid empty ring */
    CHECK(T, vmsvga_fifo_ring_validate(min, max, min, min, fifo_size),
          "valid empty ring rejected");
    CHECK(T, vmsvga_fifo_ring_word_count(min, max, min, min, fifo_size) == 0,
          "empty ring must have 0 words");

    /* Exact minimum 10 KiB payload boundary */
    CHECK(T, vmsvga_fifo_ring_validate(16u, 16u + 10240u, 16u, 16u, 16u + 10240u),
          "exact 10 KiB ring rejected");
    CHECK(T, !vmsvga_fifo_ring_validate(16u, 16u + 10236u, 16u, 16u, 16u + 10240u),
          "sub-10 KiB ring must be rejected");

    /* Unaligned pointers & malformed bounds */
    CHECK(T, !vmsvga_fifo_ring_validate(min + 1, max, min, min, fifo_size),
          "unaligned min accepted");
    CHECK(T, !vmsvga_fifo_ring_validate(min, max - 2, min, min, fifo_size),
          "unaligned max accepted");
    CHECK(T, !vmsvga_fifo_ring_validate(min, max, min + 3, min, fifo_size),
          "unaligned next accepted");
    CHECK(T, !vmsvga_fifo_ring_validate(min, max, min, min + 1, fifo_size),
          "unaligned stop accepted");
    CHECK(T, !vmsvga_fifo_ring_validate(12u, max, 12u, 12u, fifo_size),
          "min < 16 accepted");
    CHECK(T, !vmsvga_fifo_ring_validate(max, max, max, max, fifo_size),
          "min == max accepted");
    CHECK(T, !vmsvga_fifo_ring_validate(min, fifo_size + 4u, min, min, fifo_size),
          "max > fifo_size accepted");
    CHECK(T, !vmsvga_fifo_ring_validate(min, max, min - 4u, min, fifo_size),
          "next < min accepted");
    CHECK(T, !vmsvga_fifo_ring_validate(min, max, max, min, fifo_size),
          "next == max accepted");
    CHECK(T, !vmsvga_fifo_ring_validate(min, max, min, max, fifo_size),
          "stop == max accepted");
    CHECK(T, vmsvga_fifo_ring_word_count(min, max, max, min, fifo_size) == 0,
          "malformed ring must report 0 words");

    /* Linear & wraparound word counts */
    CHECK(T, vmsvga_fifo_ring_word_count(min, max, min + 16u, min, fifo_size) == 4u,
          "linear word count mismatch");
    CHECK(T, vmsvga_fifo_ring_word_count(min, max, min + 8u, max - 12u, fifo_size) == 5u,
          "wraparound word count mismatch");
    /* Full ring (next == stop - 4 mod span) */
    CHECK(T, vmsvga_fifo_ring_word_count(min, max, max - 4u, min, fifo_size) ==
          (span / 4u) - 1u,
          "full-ring word count mismatch");
    CHECK(T, vmsvga_fifo_ring_word_count(min, max, min + 16u, min + 20u, fifo_size) ==
          (span / 4u) - 1u,
          "wrapped full-ring word count mismatch");

    /* Exact advance & wraparound */
    uint32_t pos = max - 8u;
    pos = vmsvga_fifo_ring_advance_bytes(min, max, pos, 8u);
    CHECK(T, pos == min, "advance to exact max did not wrap to min (got 0x%x)", pos);
    pos = vmsvga_fifo_ring_advance_bytes(min, max, max - 4u, 12u);
    CHECK(T, pos == min + 8u, "advance across wrap mismatch (got 0x%x)", pos);
    /* Full-span wrap returns to initial_stop */
    pos = vmsvga_fifo_ring_advance_bytes(min, max, min + 32u, span);
    CHECK(T, pos == min + 32u, "full-span advance mismatch");

    /* Wraparound-to-initial_stop must NOT be treated as stalled if cmds completed */
    CHECK(T, !vmsvga_fifo_pass_is_stalled(false, 1u),
          "completed pass wrapping to initial_stop falsely marked stalled");
    CHECK(T, vmsvga_fifo_pass_is_stalled(false, 0u),
          "zero-progress pass must be marked stalled");
    CHECK(T, vmsvga_fifo_pass_is_stalled(true, 10u),
          "explicit stall must stay stalled");

    /* Discard validation */
    CHECK(T, vmsvga_fifo_ring_can_discard(min, max, min + 4u, fifo_size),
          "valid discard rejected");
    CHECK(T, !vmsvga_fifo_ring_can_discard(min, max, max, fifo_size),
          "out-of-bounds discard accepted");
    CHECK(T, !vmsvga_fifo_ring_can_discard(min, max, min + 2u, fifo_size),
          "unaligned discard accepted");
}

static void test_fifo_sync_protocol_unit(void)
{
    const char *T = "fifo_sync_unit";

    /* 1. Display-pass budget exhaustion with sync==0 schedules BH */
    MockFifoState m1 = { .pending = true, .sync = false, .busy = true };
    CHECK(T, vmsvga_fifo_finish_live_pass(&mock_ops, &m1, false, false),
          "display pass budget exhaustion must schedule BH");
    CHECK(T, m1.busy && m1.sync && m1.bh_schedules == 1 && m1.barriers == 0,
          "bad state after display pass budget exhaustion");

    /* 2. BH budget exhaustion reschedules BH */
    MockFifoState m2 = { .pending = true, .sync = true, .busy = true };
    CHECK(T, vmsvga_fifo_finish_live_pass(&mock_ops, &m2, false, false),
          "BH pass budget exhaustion must reschedule BH");
    CHECK(T, m2.busy && m2.sync && m2.bh_schedules == 1,
          "bad state after BH budget exhaustion");

    /* 3. Stalled command does NOT spin BH */
    MockFifoState m3 = { .pending = true, .sync = true, .busy = true };
    CHECK(T, !vmsvga_fifo_finish_live_pass(&mock_ops, &m3, true, false),
          "stalled command must not spin BH");
    CHECK(T, m3.busy && m3.bh_schedules == 0,
          "stalled command altered BUSY or scheduled BH");

    /* 4. Yielded CB does NOT spin BH */
    MockFifoState m4 = { .pending = true, .sync = false, .busy = true };
    CHECK(T, !vmsvga_fifo_finish_live_pass(&mock_ops, &m4, false, true),
          "yielded CB must not spin BH");
    CHECK(T, m4.busy && m4.bh_schedules == 0,
          "yielded CB altered BUSY or scheduled BH");

    /* 5. Empty drain clears BUSY & sync with barrier */
    MockFifoState m5 = { .pending = false, .sync = true, .busy = true };
    CHECK(T, !vmsvga_fifo_finish_live_pass(&mock_ops, &m5, false, false),
          "empty drain should not schedule BH");
    CHECK(T, !m5.busy && !m5.sync && m5.bh_schedules == 0 && m5.barriers == 1,
          "empty drain did not clear BUSY/sync with barrier");

    /* 6. Dekker lost-wakeup recovery in finish_live_pass */
    MockFifoState m6 = {
        .pending = false,
        .pending_after_barrier = true,
        .inject_race_in_barrier = true,
        .sync = true,
        .busy = true,
    };
    CHECK(T, vmsvga_fifo_finish_live_pass(&mock_ops, &m6, false, false),
          "Dekker recovery in finish_live_pass failed");
    CHECK(T, m6.busy && m6.sync && m6.bh_schedules == 1 && m6.barriers == 1,
          "bad state after finish_live_pass Dekker recovery");

    /* 7. Repeated / nested SYNC writes + empty SYNC + Dekker SYNC recovery */
    MockFifoState m7 = { .pending = true };
    CHECK(T, vmsvga_fifo_handle_sync_write(&mock_ops, &m7), "sync #1");
    CHECK(T, vmsvga_fifo_handle_sync_write(&mock_ops, &m7), "nested sync #2");
    CHECK(T, m7.busy && m7.sync && m7.bh_schedules == 2, "nested sync state");

    MockFifoState m8 = { .pending = false, .busy = true, .sync = true };
    CHECK(T, !vmsvga_fifo_handle_sync_write(&mock_ops, &m8), "empty sync");
    CHECK(T, !m8.busy && !m8.sync && m8.barriers == 1, "empty sync state");

    MockFifoState m9 = {
        .pending = false,
        .pending_after_barrier = true,
        .inject_race_in_barrier = true,
        .busy = true,
        .sync = true,
    };
    CHECK(T, vmsvga_fifo_handle_sync_write(&mock_ops, &m9), "sync Dekker");
    CHECK(T, m9.busy && m9.sync && m9.bh_schedules == 1 && m9.barriers == 1,
          "sync Dekker state");
}

/* ---------- Layer A2: State-Machine & 9-Invariant Model Verifier ---------- */

#define MODEL_RING_WORDS 3072u /* 12 KiB (> 10 KiB minimum) */
#define MODEL_HEADER_WORDS 4u
#define MODEL_TOTAL_WORDS (MODEL_HEADER_WORDS + MODEL_RING_WORDS)
#define MODEL_FIFO_BYTES (MODEL_TOTAL_WORDS * 4u)
#define MODEL_MIN_BYTES (MODEL_HEADER_WORDS * 4u)
#define MODEL_MAX_BYTES MODEL_FIFO_BYTES
#define MODEL_CMD_MAGIC 0xC0DE0000u

typedef struct ModelFifo {
    uint32_t mem[MODEL_TOTAL_WORDS];
    uint32_t next_bytes;
    uint32_t stop_bytes;
    bool enabled;
    bool configured;
    bool torn_down;
    bool busy;
    bool sync;
    bool bh_scheduled;
    bool cb_yield_waiting;
    bool stalled_cmd;
    uint64_t generation;
    uint64_t next_seq_to_produce;
    uint64_t last_consumed_seq;
    uint64_t expected_next_seq;
    uint64_t committed_in_gen;
    uint64_t consumed_in_gen;
    uint64_t discarded_in_gen;
    uint64_t total_consumed;
    uint64_t total_resets;
    uint64_t total_mode_changes;
    uint64_t total_teardowns;
    bool inflight_work_done;
} ModelFifo;

static bool model_is_pending(void *opaque)
{
    ModelFifo *mf = opaque;
    if (!mf->enabled || !mf->configured || mf->torn_down) {
        return false;
    }
    return mf->next_bytes != mf->stop_bytes;
}

static void model_set_busy(void *opaque, bool b)
{
    ((ModelFifo *)opaque)->busy = b;
}

static void model_set_sync(void *opaque, bool s)
{
    ((ModelFifo *)opaque)->sync = s;
}

static void model_mb(void *opaque)
{
    (void)opaque;
}

static void model_sched_bh(void *opaque)
{
    ModelFifo *mf = opaque;
    CHECK("model_inv8_teardown", !mf->torn_down,
          "Invariant 8 violated: schedule_bh after teardown");
    mf->bh_scheduled = true;
}

static const VmsvgaFifoSyncOps model_ops = {
    .is_pending = model_is_pending,
    .set_busy = model_set_busy,
    .set_sync = model_set_sync,
    .memory_barrier = model_mb,
    .schedule_bh = model_sched_bh,
};

static uint32_t model_free_words(const ModelFifo *mf)
{
    uint32_t used = vmsvga_fifo_ring_word_count(
        MODEL_MIN_BYTES, MODEL_MAX_BYTES,
        mf->next_bytes, mf->stop_bytes, MODEL_FIFO_BYTES);
    /* Keep 1 word sentinel so full != empty */
    return (MODEL_RING_WORDS - 1u) - used;
}

static void model_check_invariants(const ModelFifo *mf, const char *ctx)
{
    /* Invariant 9: Ring pointer validity & alignment */
    CHECK("model_inv9_ring",
          vmsvga_fifo_ring_validate(MODEL_MIN_BYTES, MODEL_MAX_BYTES,
                                    mf->next_bytes, mf->stop_bytes,
                                    MODEL_FIFO_BYTES),
          "[%s] invalid ring pointers stop=0x%x next=0x%x",
          ctx, mf->stop_bytes, mf->next_bytes);

    /* Invariant 1 & 2: Accounting — consumed + pending + discarded == committed */
    uint32_t used_words = vmsvga_fifo_ring_word_count(
        MODEL_MIN_BYTES, MODEL_MAX_BYTES,
        mf->next_bytes, mf->stop_bytes, MODEL_FIFO_BYTES);
    if (used_words == 0) {
        CHECK("model_inv1_accounting",
              mf->consumed_in_gen + mf->discarded_in_gen == mf->committed_in_gen,
              "[%s] empty ring but consumed(%" PRIu64 ")+discarded(%" PRIu64 ") != committed(%" PRIu64 ")",
              ctx, mf->consumed_in_gen, mf->discarded_in_gen, mf->committed_in_gen);
    }

    /* Invariant 4: No invalid BUSY=1 / sync=0 / !bh_scheduled starvation trap */
    if (mf->enabled && mf->configured && !mf->torn_down &&
        mf->next_bytes != mf->stop_bytes &&
        mf->busy && !mf->stalled_cmd && !mf->cb_yield_waiting) {
        CHECK("model_inv4_busy_trap", mf->sync && mf->bh_scheduled,
              "[%s] BUSY=1 with pending work but sync=%d bh=%d",
              ctx, mf->sync, mf->bh_scheduled);
    }

    /* Invariant 8: Torn-down state must never leave live BH or BUSY */
    if (mf->torn_down) {
        CHECK("model_inv8_torn_down", !mf->bh_scheduled && !mf->sync && !mf->busy,
              "[%s] active state after teardown: bh=%d sync=%d busy=%d",
              ctx, mf->bh_scheduled, mf->sync, mf->busy);
    }
}

static bool model_submit_cmd(ModelFifo *mf, uint32_t payload_words)
{
    /* Format: [MAGIC | total_words] [seq_lo] [seq_hi] [gen_lo] [payload...] */
    uint32_t total_words = 4u + payload_words;
    if (!mf->enabled || !mf->configured || mf->torn_down) {
        return false;
    }
    if (model_free_words(mf) < total_words) {
        return false;
    }
    uint64_t seq = mf->next_seq_to_produce++;
    uint32_t pos = mf->next_bytes;
    uint32_t hdr = MODEL_CMD_MAGIC | (total_words & 0xFFFFu);
    uint32_t words[4] = {
        hdr,
        (uint32_t)(seq & 0xFFFFFFFFu),
        (uint32_t)(seq >> 32),
        (uint32_t)(mf->generation & 0xFFFFFFFFu),
    };
    for (uint32_t i = 0; i < 4u; i++) {
        mf->mem[pos / 4u] = words[i];
        pos = vmsvga_fifo_ring_advance_bytes(MODEL_MIN_BYTES, MODEL_MAX_BYTES, pos, 4u);
    }
    for (uint32_t i = 0; i < payload_words; i++) {
        mf->mem[pos / 4u] = (uint32_t)(seq ^ (0xA5A50000u + i));
        pos = vmsvga_fifo_ring_advance_bytes(MODEL_MIN_BYTES, MODEL_MAX_BYTES, pos, 4u);
    }
    mf->next_bytes = pos;
    mf->committed_in_gen++;

    /* Guest driver protocol: only write SVGA_REG_SYNC if BUSY == 0 */
    if (!mf->busy) {
        vmsvga_fifo_handle_sync_write(&model_ops, mf);
    }
    return true;
}

static void model_consume_pass(ModelFifo *mf, uint32_t budget, bool simulate_stall)
{
    if (!mf->enabled || !mf->configured || mf->torn_down) {
        mf->sync = false;
        mf->busy = false;
        mf->bh_scheduled = false;
        return;
    }
    if (mf->cb_yield_waiting) {
        mf->busy = true;
        return;
    }

    uint32_t words = vmsvga_fifo_ring_word_count(
        MODEL_MIN_BYTES, MODEL_MAX_BYTES,
        mf->next_bytes, mf->stop_bytes, MODEL_FIFO_BYTES);
    if (words == 0) {
        vmsvga_fifo_finish_live_pass(&model_ops, mf, false, false);
        return;
    }

    mf->busy = true;
    uint32_t completed = 0;
    bool explicit_stall = false;
    uint32_t local_stop = mf->stop_bytes;

    while (words > 0 && completed < budget) {
        if (simulate_stall && completed == 0) {
            /* Simulate rewound incomplete command: STOP must NOT advance */
            explicit_stall = true;
            break;
        }
        uint32_t hdr = mf->mem[local_stop / 4u];
        CHECK("model_inv9_magic", (hdr & 0xFFFF0000u) == MODEL_CMD_MAGIC,
              "corrupt command header 0x%08x at stop=0x%x", hdr, local_stop);
        uint32_t total_words = hdr & 0xFFFFu;
        CHECK("model_inv9_len", total_words >= 4u && total_words <= words,
              "bad command length %u > avail %u", total_words, words);

        /* Invariant 3 & 6: STOP is NOT published until payload & work complete */
        uint32_t saved_published_stop = mf->stop_bytes;
        uint32_t cursor = vmsvga_fifo_ring_advance_bytes(
            MODEL_MIN_BYTES, MODEL_MAX_BYTES, local_stop, 4u);
        uint32_t seq_lo = mf->mem[cursor / 4u];
        cursor = vmsvga_fifo_ring_advance_bytes(MODEL_MIN_BYTES, MODEL_MAX_BYTES, cursor, 4u);
        uint32_t seq_hi = mf->mem[cursor / 4u];
        cursor = vmsvga_fifo_ring_advance_bytes(MODEL_MIN_BYTES, MODEL_MAX_BYTES, cursor, 4u);
        uint32_t gen_lo = mf->mem[cursor / 4u];
        cursor = vmsvga_fifo_ring_advance_bytes(MODEL_MIN_BYTES, MODEL_MAX_BYTES, cursor, 4u);

        uint64_t seq = ((uint64_t)seq_hi << 32) | seq_lo;
        CHECK("model_inv5_stale_gen", gen_lo == (uint32_t)(mf->generation & 0xFFFFFFFFu),
              "Invariant 5 violated: stale generation %u != %" PRIu64, gen_lo, mf->generation);
        CHECK("model_inv1_2_seq", seq == mf->expected_next_seq,
              "Invariant 1/2 violated: expected seq %" PRIu64 ", got %" PRIu64,
              mf->expected_next_seq, seq);

        for (uint32_t i = 0; i < total_words - 4u; i++) {
            uint32_t expected_w = (uint32_t)(seq ^ (0xA5A50000u + i));
            uint32_t got_w = mf->mem[cursor / 4u];
            CHECK("model_inv9_payload", got_w == expected_w,
                  "payload mismatch seq=%" PRIu64 " idx=%u", seq, i);
            cursor = vmsvga_fifo_ring_advance_bytes(MODEL_MIN_BYTES, MODEL_MAX_BYTES, cursor, 4u);
        }

        /* Verify STOP wasn't prematurely published before work completed */
        CHECK("model_inv3_6_premature_stop", mf->stop_bytes == saved_published_stop,
              "STOP advanced prematurely");
        mf->inflight_work_done = true;

        /* Now publish STOP atomically after work completes */
        local_stop = cursor;
        mf->stop_bytes = local_stop;
        mf->last_consumed_seq = seq;
        mf->expected_next_seq++;
        mf->consumed_in_gen++;
        mf->total_consumed++;
        completed++;
        words -= total_words;
    }

    mf->stalled_cmd = vmsvga_fifo_pass_is_stalled(explicit_stall, completed);
    vmsvga_fifo_finish_live_pass(&model_ops, mf, mf->stalled_cmd, mf->cb_yield_waiting);
}

static void model_reset_or_reinit(ModelFifo *mf, bool teardown)
{
    uint64_t pending_cmds = mf->committed_in_gen - mf->consumed_in_gen - mf->discarded_in_gen;
    mf->discarded_in_gen += pending_cmds;
    if (vmsvga_fifo_ring_can_discard(MODEL_MIN_BYTES, MODEL_MAX_BYTES,
                                     mf->next_bytes, MODEL_FIFO_BYTES)) {
        mf->stop_bytes = mf->next_bytes;
    }
    mf->bh_scheduled = false;
    mf->sync = false;
    mf->busy = false;
    mf->cb_yield_waiting = false;
    mf->stalled_cmd = false;
    mf->generation++;
    mf->committed_in_gen = 0;
    mf->consumed_in_gen = 0;
    mf->discarded_in_gen = 0;
    mf->expected_next_seq = mf->next_seq_to_produce;
    if (teardown) {
        mf->enabled = false;
        mf->configured = false;
        mf->torn_down = true;
        mf->total_teardowns++;
    } else {
        mf->next_bytes = MODEL_MIN_BYTES;
        mf->stop_bytes = MODEL_MIN_BYTES;
        mf->enabled = true;
        mf->configured = true;
        mf->torn_down = false;
        mf->total_resets++;
    }
}

static void test_state_machine_model_verifier(void)
{
    ModelFifo mf;
    memset(&mf, 0, sizeof(mf));
    mf.next_bytes = MODEL_MIN_BYTES;
    mf.stop_bytes = MODEL_MIN_BYTES;
    mf.enabled = true;
    mf.configured = true;
    mf.generation = 1;

    uint64_t rng = g_seed ^ 0x1122334455667788ULL;
    for (uint32_t step = 0; step < g_model_steps; step++) {
        uint32_t op = (uint32_t)(xorshift64(&rng) % 100u);

        if (mf.torn_down) {
            /* Re-initialize after teardown */
            model_reset_or_reinit(&mf, false);
            model_check_invariants(&mf, "reinit");
            continue;
        }

        if (op < 40u) {
            /* Submit 1..4 commands of varying sizes */
            uint32_t batch = 1u + (uint32_t)(xorshift64(&rng) % 4u);
            for (uint32_t b = 0; b < batch; b++) {
                uint32_t pw = (uint32_t)(xorshift64(&rng) % 32u);
                (void)model_submit_cmd(&mf, pw);
            }
            model_check_invariants(&mf, "submit");
        } else if (op < 68u) {
            /* Run BH consumer if scheduled */
            if (mf.bh_scheduled) {
                mf.bh_scheduled = false;
                uint32_t budget = 1u + (uint32_t)(xorshift64(&rng) % 16u);
                bool stall = (xorshift64(&rng) % 32u) == 0;
                model_consume_pass(&mf, budget, stall);
                model_check_invariants(&mf, "bh_consume");
            }
        } else if (op < 80u) {
            /* Display timer or SVGA_REG_BUSY pass (resolves stalls too) */
            mf.stalled_cmd = false;
            uint32_t budget = 1u + (uint32_t)(xorshift64(&rng) % 24u);
            model_consume_pass(&mf, budget, false);
            model_check_invariants(&mf, "display_consume");
        } else if (op < 86u) {
            /* Explicit / repeated SVGA_REG_SYNC */
            vmsvga_fifo_handle_sync_write(&model_ops, &mf);
            model_check_invariants(&mf, "sync_write");
        } else if (op < 91u) {
            /* CB yield enter / exit */
            if (!mf.cb_yield_waiting) {
                mf.cb_yield_waiting = true;
            } else {
                mf.cb_yield_waiting = false;
                /* Mirrors vmsvga_fifo_finish_after_cb() in vmware_vga.c. */
                vmsvga_fifo_finish_live_pass(&model_ops, &mf,
                                             mf.stalled_cmd, false);
            }
            model_check_invariants(&mf, "cb_yield");
        } else if (op < 96u) {
            /* Video mode change (disable -> discard -> re-enable) */
            mf.total_mode_changes++;
            model_reset_or_reinit(&mf, false);
            model_check_invariants(&mf, "mode_change");
        } else {
            /* Full teardown */
            model_reset_or_reinit(&mf, true);
            model_check_invariants(&mf, "teardown");
        }

        /* Periodically verify Invariant 7: bounded liveness drain to empty */
        if ((step & 1023u) == 1023u && !mf.torn_down) {
            bool was_cb_yielding = mf.cb_yield_waiting;
            mf.cb_yield_waiting = false;
            mf.stalled_cmd = false;
            if (was_cb_yielding) {
                vmsvga_fifo_finish_live_pass(&model_ops, &mf, false, false);
            } else if (model_is_pending(&mf) && !mf.bh_scheduled) {
                vmsvga_fifo_handle_sync_write(&model_ops, &mf);
            }
            uint32_t guard = 0;
            while (model_is_pending(&mf)) {
                CHECK("model_inv7_liveness", guard < 4096u,
                      "Invariant 7 violated: drain exceeded 4096 passes");
                mf.bh_scheduled = false;
                model_consume_pass(&mf, 16u, false);
                guard++;
            }
            model_check_invariants(&mf, "liveness_drain");
        }
    }

    printf("  [PASS] state_machine_model (%u steps, consumed=%" PRIu64
           " resets=%" PRIu64 " modes=%" PRIu64 " teardowns=%" PRIu64 ")\n",
           g_model_steps, mf.total_consumed, mf.total_resets,
           mf.total_mode_changes, mf.total_teardowns);
}

/* ---------- Layer B: Adversarial Multi-Threaded Ring + Dekker Stress ---------- */

#define MT_RING_WORDS 4096u /* 16 KiB real ring buffer */
#define MT_HEADER_WORDS 4u
#define MT_TOTAL_WORDS (MT_HEADER_WORDS + MT_RING_WORDS)
#define MT_FIFO_BYTES (MT_TOTAL_WORDS * 4u)
#define MT_MIN_BYTES (MT_HEADER_WORDS * 4u)
#define MT_MAX_BYTES MT_FIFO_BYTES
#define MT_MAXLOOP 64u

typedef struct StressRingFifo {
    atomic_uint_fast32_t ring[MT_TOTAL_WORDS];
    atomic_uint_fast32_t next_bytes;
    atomic_uint_fast32_t stop_bytes;
    atomic_uint_fast32_t fifo_busy;
    atomic_uint_fast32_t sync_reg;
    atomic_bool bh_scheduled;
    atomic_bool display_tick_pending;
    atomic_bool mode_reset_req;
    atomic_bool producer_done;
    atomic_uint_fast64_t generation;

    pthread_mutex_t bql;
    pthread_cond_t main_wake;
    pthread_cond_t space_wake;

    uint64_t expected_seq;
    uint64_t produced_total;
    uint64_t consumed_total;
    uint64_t discarded_total;
    uint64_t sync_writes;
    uint64_t skipped_sync_writes;
    uint64_t display_runs;
    uint64_t bh_runs;
    uint64_t mode_resets;
    uint64_t trapped_busy_passes;
} StressRingFifo;

static bool mt_is_pending(void *opaque)
{
    StressRingFifo *sf = opaque;
    uint32_t next = atomic_load_explicit(&sf->next_bytes, memory_order_acquire);
    uint32_t stop = atomic_load_explicit(&sf->stop_bytes, memory_order_relaxed);
    return next != stop;
}

static void mt_set_sync(void *opaque, bool active)
{
    StressRingFifo *sf = opaque;
    atomic_store_explicit(&sf->sync_reg, active ? 1u : 0u, memory_order_relaxed);
}

static void mt_set_busy(void *opaque, bool busy)
{
    StressRingFifo *sf = opaque;
    atomic_store_explicit(&sf->fifo_busy, busy ? 1u : 0u, memory_order_relaxed);
}

static void mt_mb(void *opaque)
{
    (void)opaque;
    full_mb();
}

static void mt_schedule_bh(void *opaque)
{
    StressRingFifo *sf = opaque;
    atomic_store_explicit(&sf->bh_scheduled, true, memory_order_release);
    pthread_cond_signal(&sf->main_wake);
}

static const VmsvgaFifoSyncOps mt_ops = {
    .is_pending = mt_is_pending,
    .set_sync = mt_set_sync,
    .set_busy = mt_set_busy,
    .memory_barrier = mt_mb,
    .schedule_bh = mt_schedule_bh,
};

static void mt_run_consumer_pass(StressRingFifo *sf, bool from_display,
                                 uint64_t *rng)
{
    if (from_display) {
        sf->display_runs++;
    } else {
        sf->bh_runs++;
    }

    uint32_t next = atomic_load_explicit(&sf->next_bytes, memory_order_acquire);
    uint32_t stop = atomic_load_explicit(&sf->stop_bytes, memory_order_relaxed);
    uint32_t words = vmsvga_fifo_ring_word_count(
        MT_MIN_BYTES, MT_MAX_BYTES, next, stop, MT_FIFO_BYTES);

    if (words == 0) {
        vmsvga_fifo_finish_live_pass(&mt_ops, sf, false, false);
        return;
    }

    mt_set_busy(sf, true);
    uint32_t completed = 0;
    uint32_t local_stop = stop;
    uint64_t cur_gen = atomic_load_explicit(&sf->generation, memory_order_relaxed);

    while (words >= 3u && completed < MT_MAXLOOP) {
        uint32_t w0 = atomic_load_explicit(&sf->ring[local_stop / 4u],
                                           memory_order_relaxed);
        uint32_t c1 = vmsvga_fifo_ring_advance_bytes(MT_MIN_BYTES, MT_MAX_BYTES,
                                                     local_stop, 4u);
        uint32_t w1 = atomic_load_explicit(&sf->ring[c1 / 4u],
                                           memory_order_relaxed);
        uint32_t c2 = vmsvga_fifo_ring_advance_bytes(MT_MIN_BYTES, MT_MAX_BYTES,
                                                     c1, 4u);
        uint32_t w2 = atomic_load_explicit(&sf->ring[c2 / 4u],
                                           memory_order_relaxed);

        CHECK("mt_ring_magic", (w0 & 0xFFFF0000u) == 0x5A5A0000u,
              "corrupt ring word 0x%08x at stop=0x%x", w0, local_stop);
        uint32_t cmd_gen = w0 & 0xFFFFu;
        CHECK("mt_ring_gen", cmd_gen == (uint32_t)(cur_gen & 0xFFFFu),
              "stale command generation %u != %" PRIu64, cmd_gen, cur_gen);
        uint64_t seq = ((uint64_t)w2 << 32) | w1;
        CHECK("mt_ring_seq", seq == sf->expected_seq,
              "lost/duplicate command: expected %" PRIu64 ", got %" PRIu64,
              sf->expected_seq, seq);

        local_stop = vmsvga_fifo_ring_advance_bytes(MT_MIN_BYTES, MT_MAX_BYTES,
                                                    c2, 4u);
        sf->expected_seq++;
        sf->consumed_total++;
        completed++;
        words -= 3u;

        /* Adversarial pause before publishing STOP */
        if ((xorshift64(rng) & 31u) == 0) {
            sched_yield();
        }
        atomic_store_explicit(&sf->stop_bytes, local_stop, memory_order_release);
    }

    pthread_cond_signal(&sf->space_wake);

    bool stalled = vmsvga_fifo_pass_is_stalled(false, completed);
    vmsvga_fifo_finish_live_pass(&mt_ops, sf, stalled, false);

    if (mt_is_pending(sf) &&
        atomic_load_explicit(&sf->fifo_busy, memory_order_relaxed) != 0 &&
        atomic_load_explicit(&sf->sync_reg, memory_order_relaxed) == 0 &&
        !atomic_load_explicit(&sf->bh_scheduled, memory_order_relaxed)) {
        sf->trapped_busy_passes++;
    }
}

static void *mt_main_thread(void *arg)
{
    StressRingFifo *sf = arg;
    uint64_t rng = g_seed ^ 0xA1B2C3D4E5F60718ULL;
    uint64_t deadline = monotonic_ms() + 15000ULL;

    pthread_mutex_lock(&sf->bql);
    for (;;) {
        if (monotonic_ms() > deadline) {
            FAILF("mt_fifo_watchdog",
                  "consumer watchdog timeout! consumed=%" PRIu64
                  " produced=%" PRIu64 " busy=%u sync=%u bh=%d",
                  sf->consumed_total, sf->produced_total,
                  (unsigned)atomic_load(&sf->fifo_busy),
                  (unsigned)atomic_load(&sf->sync_reg),
                  (int)atomic_load(&sf->bh_scheduled));
        }

        if (atomic_exchange_explicit(&sf->mode_reset_req, false,
                                     memory_order_acq_rel)) {
            uint32_t next = atomic_load_explicit(&sf->next_bytes, memory_order_acquire);
            uint32_t stop = atomic_load_explicit(&sf->stop_bytes, memory_order_relaxed);
            uint32_t rem_words = vmsvga_fifo_ring_word_count(
                MT_MIN_BYTES, MT_MAX_BYTES, next, stop, MT_FIFO_BYTES);
            sf->discarded_total += rem_words / 3u;
            sf->expected_seq += rem_words / 3u;
            atomic_store_explicit(&sf->stop_bytes, next, memory_order_release);
            atomic_store_explicit(&sf->sync_reg, 0u, memory_order_relaxed);
            atomic_store_explicit(&sf->fifo_busy, 0u, memory_order_relaxed);
            atomic_store_explicit(&sf->bh_scheduled, false, memory_order_relaxed);
            atomic_fetch_add_explicit(&sf->generation, 1u, memory_order_release);
            sf->mode_resets++;
            pthread_cond_signal(&sf->space_wake);
            continue;
        }

        bool run_disp = atomic_exchange_explicit(&sf->display_tick_pending,
                                                 false, memory_order_acq_rel);
        bool run_bh = atomic_exchange_explicit(&sf->bh_scheduled,
                                               false, memory_order_acq_rel);
        if (run_disp) {
            mt_run_consumer_pass(sf, true, &rng);
            continue;
        }
        if (run_bh) {
            mt_run_consumer_pass(sf, false, &rng);
            continue;
        }
        if (atomic_load_explicit(&sf->producer_done, memory_order_acquire)) {
            if (!mt_is_pending(sf)) {
                break;
            }
            /* Should never stay pending with producer done and no BH */
            mt_run_consumer_pass(sf, false, &rng);
            continue;
        }
        struct timespec ts;
#ifdef _WIN32
        /* Winpthreads pthread_cond_timedwait uses CLOCK_REALTIME */
        time_t now_s = time(NULL);
        ts.tv_sec = now_s + 1;
        ts.tv_nsec = 0;
        (void)pthread_cond_timedwait(&sf->main_wake, &sf->bql, &ts);
#else
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 5000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000L;
        }
        (void)pthread_cond_timedwait(&sf->main_wake, &sf->bql, &ts);
#endif
    }
    pthread_mutex_unlock(&sf->bql);
    return NULL;
}

static void test_adversarial_multithreaded_fifo(void)
{
    StressRingFifo sf;
    memset(&sf, 0, sizeof(sf));
    atomic_init(&sf.next_bytes, MT_MIN_BYTES);
    atomic_init(&sf.stop_bytes, MT_MIN_BYTES);
    atomic_init(&sf.fifo_busy, 0u);
    atomic_init(&sf.sync_reg, 0u);
    atomic_init(&sf.bh_scheduled, false);
    atomic_init(&sf.display_tick_pending, false);
    atomic_init(&sf.mode_reset_req, false);
    atomic_init(&sf.producer_done, false);
    atomic_init(&sf.generation, 1u);
    pthread_mutex_init(&sf.bql, NULL);
    pthread_cond_init(&sf.main_wake, NULL);
    pthread_cond_init(&sf.space_wake, NULL);

    pthread_t consumer;
    CHECK("mt_create", pthread_create(&consumer, NULL, mt_main_thread, &sf) == 0,
          "pthread_create failed");

    uint64_t rng = g_seed ^ 0xDEADBEEFCAFEBABEULL;
    uint64_t seq = 0;
    uint64_t deadline = monotonic_ms() + 15000ULL;

    for (uint32_t b = 0; b < g_stress_batches; b++) {
        if ((b & 255u) == 0 && monotonic_ms() > deadline) {
            FAILF("mt_producer_watchdog", "producer timeout at batch %u", b);
        }

        /* Periodically trigger a video-mode reset under BQL */
        if (b > 0 && (b % 4000u) == 0) {
            pthread_mutex_lock(&sf.bql);
            atomic_store_explicit(&sf.mode_reset_req, true, memory_order_release);
            pthread_cond_signal(&sf.main_wake);
            while (atomic_load_explicit(&sf.mode_reset_req, memory_order_acquire)) {
                pthread_cond_wait(&sf.space_wake, &sf.bql);
            }
            pthread_mutex_unlock(&sf.bql);
            continue;
        }

        uint32_t cmds = 1u + (uint32_t)(xorshift64(&rng) % 8u);
        uint32_t need_words = cmds * 3u;

        /* Wait for ring space (guest driver waits for SVGA_FIFO_STOP) */
        for (;;) {
            uint32_t next = atomic_load_explicit(&sf.next_bytes, memory_order_relaxed);
            uint32_t stop = atomic_load_explicit(&sf.stop_bytes, memory_order_acquire);
            uint32_t used = vmsvga_fifo_ring_word_count(
                MT_MIN_BYTES, MT_MAX_BYTES, next, stop, MT_FIFO_BYTES);
            if ((MT_RING_WORDS - 1u) - used >= need_words) {
                break;
            }
            pthread_mutex_lock(&sf.bql);
            if (!atomic_load_explicit(&sf.bh_scheduled, memory_order_relaxed)) {
                vmsvga_fifo_handle_sync_write(&mt_ops, &sf);
            }
            pthread_mutex_unlock(&sf.bql);
            sched_yield();
            if (monotonic_ms() > deadline) {
                FAILF("mt_backpressure_deadlock",
                      "ring full deadlock at batch %u used=%u", b, used);
            }
        }

        uint32_t pos = atomic_load_explicit(&sf.next_bytes, memory_order_relaxed);
        uint64_t cur_gen = atomic_load_explicit(&sf.generation, memory_order_acquire);
        for (uint32_t c = 0; c < cmds; c++) {
            uint32_t hdr = 0x5A5A0000u | (uint32_t)(cur_gen & 0xFFFFu);
            atomic_store_explicit(&sf.ring[pos / 4u], hdr, memory_order_relaxed);
            pos = vmsvga_fifo_ring_advance_bytes(MT_MIN_BYTES, MT_MAX_BYTES, pos, 4u);
            atomic_store_explicit(&sf.ring[pos / 4u], (uint32_t)(seq & 0xFFFFFFFFu),
                                  memory_order_relaxed);
            pos = vmsvga_fifo_ring_advance_bytes(MT_MIN_BYTES, MT_MAX_BYTES, pos, 4u);
            atomic_store_explicit(&sf.ring[pos / 4u], (uint32_t)(seq >> 32),
                                  memory_order_relaxed);
            pos = vmsvga_fifo_ring_advance_bytes(MT_MIN_BYTES, MT_MAX_BYTES, pos, 4u);
            seq++;
        }

        /* Publish NEXT_CMD with release ordering, then full Dekker fence */
        atomic_store_explicit(&sf.next_bytes, pos, memory_order_release);
        sf.produced_total += cmds;
        full_mb();

        /* Adversarial pause right between NEXT_CMD publish and BUSY read */
        if ((xorshift64(&rng) & 15u) == 0) {
            sched_yield();
        }

        if (atomic_load_explicit(&sf.fifo_busy, memory_order_relaxed) == 0) {
            pthread_mutex_lock(&sf.bql);
            sf.sync_writes++;
            vmsvga_fifo_handle_sync_write(&mt_ops, &sf);
            pthread_mutex_unlock(&sf.bql);
        } else {
            sf.skipped_sync_writes++;
        }

        /* Periodically trigger display-refresh ticks from main loop */
        if ((b & 63u) == 0) {
            pthread_mutex_lock(&sf.bql);
            atomic_store_explicit(&sf.display_tick_pending, true,
                                  memory_order_release);
            pthread_cond_signal(&sf.main_wake);
            pthread_mutex_unlock(&sf.bql);
        }
    }

    pthread_mutex_lock(&sf.bql);
    atomic_store_explicit(&sf.producer_done, true, memory_order_release);
    pthread_cond_signal(&sf.main_wake);
    pthread_mutex_unlock(&sf.bql);

    pthread_join(consumer, NULL);

    CHECK("mt_no_trapped_busy", sf.trapped_busy_passes == 0,
          "observed %" PRIu64 " trapped BUSY=1/sync=0 passes",
          sf.trapped_busy_passes);
    CHECK("mt_exact_accounting",
          sf.consumed_total + sf.discarded_total == sf.produced_total,
          "accounting mismatch: consumed(%" PRIu64 ")+discarded(%" PRIu64 ") != produced(%" PRIu64 ")",
          sf.consumed_total, sf.discarded_total, sf.produced_total);
    CHECK("mt_clean_idle",
          !mt_is_pending(&sf) &&
          atomic_load(&sf.fifo_busy) == 0 &&
          atomic_load(&sf.sync_reg) == 0,
          "consumer did not return to clean idle state");

    pthread_cond_destroy(&sf.space_wake);
    pthread_cond_destroy(&sf.main_wake);
    pthread_mutex_destroy(&sf.bql);

    printf("  [PASS] adversarial_mt_fifo (batches=%u produced=%" PRIu64
           " consumed=%" PRIu64 " discarded=%" PRIu64 " resets=%" PRIu64
           " sync=%" PRIu64 " skipped=%" PRIu64 " trapped=0)\n",
           g_stress_batches, sf.produced_total, sf.consumed_total,
           sf.discarded_total, sf.mode_resets, sf.sync_writes,
           sf.skipped_sync_writes);
}

static void parse_args(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            g_seed = strtoull(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) {
            g_stress_batches = (uint32_t)strtoul(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--quick") == 0) {
            g_stress_batches = 8000u;
            g_model_steps = 15000u;
        }
    }
    (void)portable_sleep_us;
}

int main(int argc, char **argv)
{
    parse_args(argc, argv);
    printf("test_vmsvga_fifo_sync: seed=0x%" PRIx64 " model_steps=%u stress_batches=%u\n",
           g_seed, g_model_steps, g_stress_batches);

    test_ring_geometry_and_wraparound();
    test_fifo_sync_protocol_unit();
    test_state_machine_model_verifier();
    test_adversarial_multithreaded_fifo();

    printf("test_vmsvga_fifo_sync: ALL PASSED (seed=0x%" PRIx64 ")\n", g_seed);
    return 0;
}
