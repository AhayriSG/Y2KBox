/*
 * Unit and concurrency tests for SVGA FIFO busy/sync continuation protocol
 * and SDL2 active-display refresh-interval policy.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "hw/display/include/vmsvga_fifo_sync.h"
#include "include/ui/sdl2-refresh.h"

/* ---------- Deterministic unit tests for vmsvga_fifo_sync.h ---------- */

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
    MockFifoState *m = opaque;
    return m->pending;
}

static void mock_set_sync(void *opaque, bool active)
{
    MockFifoState *m = opaque;
    m->sync = active;
}

static void mock_set_busy(void *opaque, bool busy)
{
    MockFifoState *m = opaque;
    m->busy = busy;
}

static void mock_memory_barrier(void *opaque)
{
    MockFifoState *m = opaque;
    m->barriers++;
    if (m->inject_race_in_barrier) {
        /* Simulate vCPU observing BUSY==1 just before BUSY=0 and appending
         * commands without writing SVGA_REG_SYNC. */
        assert(!m->busy);
        m->pending = m->pending_after_barrier;
    }
}

static void mock_schedule_bh(void *opaque)
{
    MockFifoState *m = opaque;
    m->bh_schedules++;
}

static const VmsvgaFifoSyncOps mock_ops = {
    .is_pending = mock_is_pending,
    .set_sync = mock_set_sync,
    .set_busy = mock_set_busy,
    .memory_barrier = mock_memory_barrier,
    .schedule_bh = mock_schedule_bh,
};

static void test_display_update_budget_exhaustion_schedules_bh(void)
{
    /* Reproduces the SVGA_FIFO_BUSY=1 / sync=0 trap when a display-refresh
     * pass runs FIFO with sync==0 and hits maxloop while work remains. */
    MockFifoState m = {
        .pending = true,
        .sync = false,
        .busy = true,
    };

    bool scheduled = vmsvga_fifo_finish_live_pass(&mock_ops, &m, false, false);
    assert(scheduled);
    assert(m.busy);
    assert(m.sync);
    assert(m.bh_schedules == 1);
    assert(m.barriers == 0);
}

static void test_fifo_bh_budget_exhaustion_reschedules(void)
{
    MockFifoState m = {
        .pending = true,
        .sync = true,
        .busy = true,
    };

    bool scheduled = vmsvga_fifo_finish_live_pass(&mock_ops, &m, false, false);
    assert(scheduled);
    assert(m.busy);
    assert(m.sync);
    assert(m.bh_schedules == 1);
}

static void test_stalled_command_does_not_spin_bh(void)
{
    MockFifoState m = {
        .pending = true,
        .sync = true,
        .busy = true,
    };

    bool scheduled = vmsvga_fifo_finish_live_pass(&mock_ops, &m, true, false);
    assert(!scheduled);
    assert(m.busy);
    assert(m.bh_schedules == 0);
}

static void test_yielded_cb_does_not_spin_bh(void)
{
    MockFifoState m = {
        .pending = true,
        .sync = false,
        .busy = true,
    };

    bool scheduled = vmsvga_fifo_finish_live_pass(&mock_ops, &m, false, true);
    assert(!scheduled);
    assert(m.busy);
    assert(m.bh_schedules == 0);
}

static void test_empty_drain_clears_busy_and_sync(void)
{
    MockFifoState m = {
        .pending = false,
        .sync = true,
        .busy = true,
    };

    bool scheduled = vmsvga_fifo_finish_live_pass(&mock_ops, &m, false, false);
    assert(!scheduled);
    assert(!m.busy);
    assert(!m.sync);
    assert(m.bh_schedules == 0);
    assert(m.barriers == 1);
}

static void test_finish_live_pass_dekker_lost_wakeup_recovery(void)
{
    MockFifoState m = {
        .pending = false,
        .pending_after_barrier = true,
        .inject_race_in_barrier = true,
        .sync = true,
        .busy = true,
    };

    bool scheduled = vmsvga_fifo_finish_live_pass(&mock_ops, &m, false, false);
    assert(scheduled);
    assert(m.busy);
    assert(m.sync);
    assert(m.bh_schedules == 1);
    assert(m.barriers == 1);
}

static void test_sync_write_paths_and_dekker_recovery(void)
{
    /* Pending work on SYNC write */
    MockFifoState m1 = { .pending = true };
    assert(vmsvga_fifo_handle_sync_write(&mock_ops, &m1));
    assert(m1.busy && m1.sync && m1.bh_schedules == 1 && m1.barriers == 0);

    /* Empty FIFO on SYNC write */
    MockFifoState m2 = { .pending = false, .busy = true, .sync = true };
    assert(!vmsvga_fifo_handle_sync_write(&mock_ops, &m2));
    assert(!m2.busy && !m2.sync && m2.bh_schedules == 0 && m2.barriers == 1);

    /* Concurrent append during SYNC write empty check */
    MockFifoState m3 = {
        .pending = false,
        .pending_after_barrier = true,
        .inject_race_in_barrier = true,
        .busy = true,
        .sync = true,
    };
    assert(vmsvga_fifo_handle_sync_write(&mock_ops, &m3));
    assert(m3.busy && m3.sync && m3.bh_schedules == 1 && m3.barriers == 1);
}

/* ---------- Multi-threaded Dekker & display-pass stress test ---------- */

#define STRESS_TOTAL_BATCHES 60000u
#define STRESS_MAXLOOP 1024u

typedef struct StressFifo {
    atomic_uint_fast64_t next_cmd;
    atomic_uint_fast64_t stop_cmd;
    atomic_uint_fast32_t fifo_busy;
    atomic_uint_fast32_t sync_reg;
    atomic_bool bh_scheduled;
    atomic_bool display_tick_pending;
    atomic_bool producer_done;

    pthread_mutex_t bql;
    pthread_cond_t main_wake;

    uint64_t sync_writes;
    uint64_t skipped_sync_writes;
    uint64_t display_runs;
    uint64_t bh_runs;
    uint64_t trapped_busy_passes;
} StressFifo;

static bool stress_is_pending(void *opaque)
{
    StressFifo *sf = opaque;
    uint64_t next = atomic_load_explicit(&sf->next_cmd, memory_order_acquire);
    uint64_t stop = atomic_load_explicit(&sf->stop_cmd, memory_order_relaxed);
    return next != stop;
}

static void stress_set_sync(void *opaque, bool active)
{
    StressFifo *sf = opaque;
    atomic_store_explicit(&sf->sync_reg, active ? 1u : 0u,
                          memory_order_relaxed);
}

static void stress_set_busy(void *opaque, bool busy)
{
    StressFifo *sf = opaque;
    atomic_store_explicit(&sf->fifo_busy, busy ? 1u : 0u,
                          memory_order_relaxed);
}

static void stress_memory_barrier(void *opaque)
{
    (void)opaque;
    atomic_thread_fence(memory_order_seq_cst);
}

static void stress_schedule_bh(void *opaque)
{
    StressFifo *sf = opaque;
    atomic_store_explicit(&sf->bh_scheduled, true, memory_order_release);
    pthread_cond_signal(&sf->main_wake);
}

static const VmsvgaFifoSyncOps stress_ops = {
    .is_pending = stress_is_pending,
    .set_sync = stress_set_sync,
    .set_busy = stress_set_busy,
    .memory_barrier = stress_memory_barrier,
    .schedule_bh = stress_schedule_bh,
};

/* Runs one bounded FIFO pass (up to STRESS_MAXLOOP cmds) with BQL released
 * during command execution, matching vmsvga_fifo_run_impl(). */
static void stress_run_fifo_pass_locked(StressFifo *sf)
{
    uint64_t stop = atomic_load_explicit(&sf->stop_cmd, memory_order_relaxed);
    uint64_t next = atomic_load_explicit(&sf->next_cmd, memory_order_acquire);

    if (stop == next) {
        vmsvga_fifo_finish_live_pass(&stress_ops, sf, false, false);
        return;
    }

    stress_set_busy(sf, true);

    /* Simulate BQL release while executing up to STRESS_MAXLOOP commands. */
    uint64_t to_consume = next - stop;
    if (to_consume > STRESS_MAXLOOP) {
        to_consume = STRESS_MAXLOOP;
    }
    pthread_mutex_unlock(&sf->bql);
    atomic_store_explicit(&sf->stop_cmd, stop + to_consume,
                          memory_order_release);
    pthread_mutex_lock(&sf->bql);

    bool scheduled = vmsvga_fifo_finish_live_pass(&stress_ops, sf, false, false);
    if (atomic_load_explicit(&sf->fifo_busy, memory_order_acquire) != 0u &&
        stress_is_pending(sf) &&
        !atomic_load_explicit(&sf->bh_scheduled, memory_order_acquire) &&
        !scheduled) {
        sf->trapped_busy_passes++;
    }
}

static void *stress_producer_thread(void *arg)
{
    StressFifo *sf = arg;
    uint32_t rng = 0x12345678u;

    for (uint32_t i = 0; i < STRESS_TOTAL_BATCHES; i++) {
        rng = rng * 1664525u + 1013904223u;
        /* Mix small frames (1..64 cmds) and bursts exceeding maxloop (1025..2400). */
        uint64_t batch = (rng & 7u) == 0u
                             ? (STRESS_MAXLOOP + 1u + (rng % 1400u))
                             : (1u + (rng % 64u));

        atomic_fetch_add_explicit(&sf->next_cmd, batch, memory_order_release);
        /* Full fence between NEXT_CMD store and SVGA_FIFO_BUSY load (Dekker). */
        atomic_thread_fence(memory_order_seq_cst);

        if (atomic_load_explicit(&sf->fifo_busy, memory_order_acquire) == 0u) {
            pthread_mutex_lock(&sf->bql);
            vmsvga_fifo_handle_sync_write(&stress_ops, sf);
            sf->sync_writes++;
            pthread_mutex_unlock(&sf->bql);
        } else {
            sf->skipped_sync_writes++;
        }

        /* Periodically request an unsolicited display-refresh pass on the
         * single consumer thread while sync may be 0, modeling QEMU's
         * main-loop gui_timer path that previously trapped BUSY=1. */
        if ((i & 31u) == 0u) {
            atomic_store_explicit(&sf->display_tick_pending, true,
                                  memory_order_release);
            pthread_cond_signal(&sf->main_wake);
        }
    }

    pthread_mutex_lock(&sf->bql);
    atomic_store_explicit(&sf->producer_done, true, memory_order_release);
    pthread_cond_signal(&sf->main_wake);
    pthread_mutex_unlock(&sf->bql);
    return NULL;
}

static void test_multithreaded_dekker_and_display_continuation(void)
{
    StressFifo sf = {0};
    pthread_t prod;

    assert(pthread_mutex_init(&sf.bql, NULL) == 0);
    assert(pthread_cond_init(&sf.main_wake, NULL) == 0);
    assert(pthread_create(&prod, NULL, stress_producer_thread, &sf) == 0);

    pthread_mutex_lock(&sf.bql);
    for (;;) {
        if (atomic_exchange_explicit(&sf.display_tick_pending, false,
                                     memory_order_acq_rel)) {
            if (stress_is_pending(&sf)) {
                sf.display_runs++;
                stress_run_fifo_pass_locked(&sf);
            }
            continue;
        }

        if (atomic_exchange_explicit(&sf.bh_scheduled, false,
                                     memory_order_acq_rel)) {
            sf.bh_runs++;
            stress_run_fifo_pass_locked(&sf);
            continue;
        }

        if (atomic_load_explicit(&sf.producer_done, memory_order_acquire)) {
            /* Producer is done and no BH is scheduled: FIFO MUST already be
             * completely drained with BUSY=0 and sync=0! */
            assert(!stress_is_pending(&sf));
            assert(atomic_load_explicit(&sf.fifo_busy, memory_order_acquire) == 0u);
            assert(atomic_load_explicit(&sf.sync_reg, memory_order_acquire) == 0u);
            break;
        }

        /* Wait with a generous timeout; a lost wakeup would hit this timeout
         * after producer_done or stall indefinitely. */
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 5;
        int rc = pthread_cond_timedwait(&sf.main_wake, &sf.bql, &ts);
        if (rc != 0 &&
            atomic_load_explicit(&sf.producer_done, memory_order_acquire) &&
            !atomic_load_explicit(&sf.bh_scheduled, memory_order_acquire)) {
            fprintf(stderr,
                    "FAIL: lost wakeup detected! next=%llu stop=%llu busy=%u sync=%u\n",
                    (unsigned long long)atomic_load(&sf.next_cmd),
                    (unsigned long long)atomic_load(&sf.stop_cmd),
                    (unsigned)atomic_load(&sf.fifo_busy),
                    (unsigned)atomic_load(&sf.sync_reg));
            abort();
        }
    }
    pthread_mutex_unlock(&sf.bql);

    assert(pthread_join(prod, NULL) == 0);
    assert(sf.trapped_busy_passes == 0);
    assert(atomic_load(&sf.next_cmd) == atomic_load(&sf.stop_cmd));
    assert(sf.skipped_sync_writes > 0);
    assert(sf.bh_runs > 0);

    pthread_cond_destroy(&sf.main_wake);
    pthread_mutex_destroy(&sf.bql);
}

/* ---------- Unit tests for include/ui/sdl2-refresh.h ---------- */

static void test_sdl2_refresh_policy(void)
{
    const uint64_t default_ms = 30;
    const int max_idle = (2 * 30) / SDL2_REFRESH_INTERVAL_BUSY + 1; /* 7 */
    int idle_counter = 0;
    int display_idle = SDL2_DISPLAY_IDLE_COUNT;
    uint64_t interval;

    /* 1. Static desktop after mouse stops: stays 10 ms for 6 ticks, then 30 ms. */
    interval = sdl2_refresh_update_interval(&idle_counter, max_idle,
                                            &display_idle, false, false,
                                            default_ms);
    assert(interval == SDL2_REFRESH_INTERVAL_BUSY);
    assert(idle_counter == 0);

    for (int i = 0; i < max_idle - 1; i++) {
        interval = sdl2_refresh_update_interval(&idle_counter, max_idle,
                                                &display_idle, true, false,
                                                default_ms);
        assert(interval == SDL2_REFRESH_INTERVAL_BUSY);
    }
    interval = sdl2_refresh_update_interval(&idle_counter, max_idle,
                                            &display_idle, true, false,
                                            default_ms);
    assert(interval == default_ms);

    /* 2. Active 60 FPS rendering with NO mouse/keyboard input: stays 16 ms. */
    for (int i = 0; i < 60; i++) {
        interval = sdl2_refresh_update_interval(&idle_counter, max_idle,
                                                &display_idle, true, true,
                                                default_ms);
        assert(interval == SDL2_REFRESH_INTERVAL_DISPLAY);
        assert(display_idle == 0);
    }

    /* 3. Active ~20-30 FPS rendering (1 frame every 3 ticks, no input):
     *    never drops to 30 ms! */
    for (int i = 0; i < 60; i++) {
        bool frame_ready = (i % 3) == 0;
        interval = sdl2_refresh_update_interval(&idle_counter, max_idle,
                                                &display_idle, true,
                                                frame_ready, default_ms);
        assert(interval == SDL2_REFRESH_INTERVAL_DISPLAY);
    }

    /* 4. Guest returns to static desktop: stays 16 ms during grace window,
     *    then relaxes to 30 ms. */
    interval = sdl2_refresh_update_interval(&idle_counter, max_idle,
                                            &display_idle, true, true,
                                            default_ms);
    assert(interval == SDL2_REFRESH_INTERVAL_DISPLAY);
    for (int i = 0; i < SDL2_DISPLAY_IDLE_COUNT - 1; i++) {
        interval = sdl2_refresh_update_interval(&idle_counter, max_idle,
                                                &display_idle, true, false,
                                                default_ms);
        assert(interval == SDL2_REFRESH_INTERVAL_DISPLAY);
    }
    interval = sdl2_refresh_update_interval(&idle_counter, max_idle,
                                            &display_idle, true, false,
                                            default_ms);
    assert(interval == default_ms);

    /* 5. Mouse motion during active rendering: 10 ms during motion, then
     *    returns smoothly to 16 ms (not 30 ms) when motion stops. */
    interval = sdl2_refresh_update_interval(&idle_counter, max_idle,
                                            &display_idle, false, true,
                                            default_ms);
    assert(interval == SDL2_REFRESH_INTERVAL_BUSY);
    for (int i = 0; i < max_idle - 1; i++) {
        interval = sdl2_refresh_update_interval(&idle_counter, max_idle,
                                                &display_idle, true, true,
                                                default_ms);
        assert(interval == SDL2_REFRESH_INTERVAL_BUSY);
    }
    interval = sdl2_refresh_update_interval(&idle_counter, max_idle,
                                            &display_idle, true, true,
                                            default_ms);
    assert(interval == SDL2_REFRESH_INTERVAL_DISPLAY);
}

int main(void)
{
    test_display_update_budget_exhaustion_schedules_bh();
    test_fifo_bh_budget_exhaustion_reschedules();
    test_stalled_command_does_not_spin_bh();
    test_yielded_cb_does_not_spin_bh();
    test_empty_drain_clears_busy_and_sync();
    test_finish_live_pass_dekker_lost_wakeup_recovery();
    test_sync_write_paths_and_dekker_recovery();
    test_multithreaded_dekker_and_display_continuation();
    test_sdl2_refresh_policy();

    printf("OK: all vmsvga_fifo_sync and sdl2_refresh tests passed\n");
    return 0;
}
