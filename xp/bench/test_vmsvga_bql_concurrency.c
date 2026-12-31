/*
 * Comprehensive verification for VMVGA BQL <-> device_lock coordination,
 * strict lock hierarchy (ALWAYS BQL -> device_lock), reentrancy_guard
 * save/restore, io_waiters yielding, config_generation stale-pass rejection,
 * and lockless SVGA_REG_SYNC teardown-safe refcount gating.
 *
 * Exercises the exact production header hw/display/include/vmsvga_bql_sync.h.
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

#include "hw/display/include/vmsvga_bql_sync.h"

static uint64_t g_seed = 0x42514c53594e4301ULL;
static uint32_t g_stress_iters = 25000u;
static uint32_t g_teardown_cycles = 120u;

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

/* ---------- Runtime Lock-Order & Ownership Enforcer (TLS) ---------- */

static _Thread_local bool tls_holds_bql = false;
static _Thread_local bool tls_holds_device_lock = false;

typedef struct MockBh {
    atomic_bool alive;
    atomic_uint_fast64_t schedules;
} MockBh;

typedef struct BqlTestDevice {
    pthread_mutex_t bql;
    pthread_mutex_t device_lock;
    pthread_mutex_t busy_wait_lock;
    pthread_cond_t busy_wait_cond;
    atomic_bool bql_released;
    atomic_bool device_lock_owned;
    atomic_uint_fast32_t io_waiters;
    atomic_bool sync_fast_closed;
    atomic_uint_fast32_t lockless_sync_inflight;

    /* Protected by BQL (or device_lock during BQL-released section) */
    bool engaged_in_io;
    bool enable;
    bool config;
    uint64_t config_generation;
    uint32_t width;
    uint32_t height;
    uint32_t *screen_base; /* Heap buffer freed/reallocated on mode change & reset */
    MockBh *fifo_bh;       /* Heap object freed on teardown to catch UAF under ASan */

    /* Diagnostics / counters */
    atomic_uint_fast64_t bql_releases;
    atomic_uint_fast64_t lockless_syncs;
    atomic_uint_fast64_t fallback_syncs;
    atomic_uint_fast64_t busy_waits;
    atomic_uint_fast64_t busy_wait_notifications;
    atomic_uint_fast64_t mode_changes;
    atomic_uint_fast64_t resets;
    atomic_uint_fast64_t stale_aborts;
    atomic_uint_fast64_t reentrancy_errors;
    atomic_bool stop;
} BqlTestDevice;

static bool ops_is_bql_locked(void *opaque)
{
    (void)opaque;
    return tls_holds_bql;
}

static void ops_bql_lock(void *opaque)
{
    BqlTestDevice *d = opaque;
    /* STRICT LOCK HIERARCHY ASSERTION: NEVER acquire BQL while holding device_lock */
    CHECK("lock_order_bql", !tls_holds_device_lock,
          "LOCK-ORDER VIOLATION: attempted bql_lock() while holding device_lock!");
    CHECK("double_bql_lock", !tls_holds_bql,
          "REENTRANCY VIOLATION: attempted double bql_lock()!");
    pthread_mutex_lock(&d->bql);
    tls_holds_bql = true;
}

static void ops_bql_unlock(void *opaque)
{
    BqlTestDevice *d = opaque;
    CHECK("bql_unlock_owner", tls_holds_bql,
          "attempted bql_unlock() without holding BQL!");
    tls_holds_bql = false;
    pthread_mutex_unlock(&d->bql);
}

static void ops_device_lock(void *opaque)
{
    BqlTestDevice *d = opaque;
    /* STRICT LOCK HIERARCHY ASSERTION: ALWAYS hold BQL when acquiring device_lock */
    CHECK("lock_order_dev", tls_holds_bql,
          "LOCK-ORDER VIOLATION: attempted device_lock() without holding BQL!");
    CHECK("double_dev_lock", !tls_holds_device_lock,
          "REENTRANCY VIOLATION: attempted double device_lock()!");
    pthread_mutex_lock(&d->device_lock);
    tls_holds_device_lock = true;
}

static void ops_device_unlock(void *opaque)
{
    BqlTestDevice *d = opaque;
    CHECK("dev_unlock_owner", tls_holds_device_lock,
          "attempted device_unlock() without holding device_lock!");
    tls_holds_device_lock = false;
    pthread_mutex_unlock(&d->device_lock);
}

static bool ops_load_acq_bql_released(void *opaque)
{
    return atomic_load_explicit(&((BqlTestDevice *)opaque)->bql_released,
                                memory_order_acquire);
}

static void ops_store_rel_bql_released(void *opaque, bool released)
{
    atomic_store_explicit(&((BqlTestDevice *)opaque)->bql_released,
                          released, memory_order_release);
}

static bool ops_load_device_lock_owned(void *opaque)
{
    return atomic_load_explicit(&((BqlTestDevice *)opaque)->device_lock_owned,
                                memory_order_relaxed);
}

static void ops_store_device_lock_owned(void *opaque, bool owned)
{
    atomic_store_explicit(&((BqlTestDevice *)opaque)->device_lock_owned,
                          owned, memory_order_relaxed);
}

static uint32_t ops_load_io_waiters(void *opaque)
{
    return atomic_load_explicit(&((BqlTestDevice *)opaque)->io_waiters,
                                memory_order_relaxed);
}

static void ops_inc_io_waiters(void *opaque)
{
    atomic_fetch_add_explicit(&((BqlTestDevice *)opaque)->io_waiters,
                              1u, memory_order_acq_rel);
}

static void ops_dec_io_waiters(void *opaque)
{
    atomic_fetch_sub_explicit(&((BqlTestDevice *)opaque)->io_waiters,
                              1u, memory_order_acq_rel);
}

static bool ops_load_acq_sync_fast_closed(void *opaque)
{
    return atomic_load_explicit(&((BqlTestDevice *)opaque)->sync_fast_closed,
                                memory_order_acquire);
}

static void ops_store_rel_sync_fast_closed(void *opaque, bool closed)
{
    atomic_store_explicit(&((BqlTestDevice *)opaque)->sync_fast_closed,
                          closed, memory_order_release);
}

static uint32_t ops_inc_inflight(void *opaque)
{
    return atomic_fetch_add_explicit(
               &((BqlTestDevice *)opaque)->lockless_sync_inflight,
               1u, memory_order_acq_rel) + 1u;
}

static uint32_t ops_dec_inflight(void *opaque)
{
    return atomic_fetch_sub_explicit(
               &((BqlTestDevice *)opaque)->lockless_sync_inflight,
               1u, memory_order_acq_rel) - 1u;
}

static uint32_t ops_load_acq_inflight(void *opaque)
{
    return atomic_load_explicit(
        &((BqlTestDevice *)opaque)->lockless_sync_inflight,
        memory_order_acquire);
}

static void ops_mb(void *opaque)
{
    (void)opaque;
    full_mb();
}

static void ops_cpu_relax(void *opaque)
{
    (void)opaque;
    sched_yield();
}

static void ops_notify_bql_released(void *opaque)
{
    BqlTestDevice *d = opaque;
    CHECK("notify_no_bql_dev_lock", !tls_holds_device_lock,
          "notify_bql_released must not run while holding device_lock");
    pthread_mutex_lock(&d->busy_wait_lock);
    pthread_cond_broadcast(&d->busy_wait_cond);
    pthread_mutex_unlock(&d->busy_wait_lock);
    atomic_fetch_add_explicit(&d->busy_wait_notifications, 1u,
                              memory_order_relaxed);
}

static void ops_wait_bql_released(void *opaque)
{
    BqlTestDevice *d = opaque;
    CHECK("wait_no_bql", !tls_holds_bql && !tls_holds_device_lock,
          "wait_bql_released must not run while holding BQL or device_lock");
    pthread_mutex_lock(&d->busy_wait_lock);
    while (!atomic_load_explicit(&d->sync_fast_closed, memory_order_acquire) &&
           atomic_load_explicit(&d->bql_released, memory_order_acquire)) {
        pthread_cond_wait(&d->busy_wait_cond, &d->busy_wait_lock);
    }
    pthread_mutex_unlock(&d->busy_wait_lock);
}

static bool ops_save_clear_engaged(void *opaque)
{
    BqlTestDevice *d = opaque;
    CHECK("save_engaged_bql", tls_holds_bql,
          "save_and_clear_engaged_in_io must run under BQL");
    bool saved = d->engaged_in_io;
    d->engaged_in_io = false;
    return saved;
}

static void ops_restore_engaged(void *opaque, bool saved)
{
    BqlTestDevice *d = opaque;
    CHECK("restore_engaged_bql", tls_holds_bql,
          "restore_engaged_in_io must run under BQL");
    d->engaged_in_io = saved;
}

static const VmsvgaBqlSyncOps test_bql_ops = {
    .is_bql_locked = ops_is_bql_locked,
    .bql_lock_fn = ops_bql_lock,
    .bql_unlock = ops_bql_unlock,
    .device_lock = ops_device_lock,
    .device_unlock = ops_device_unlock,
    .load_acq_bql_released = ops_load_acq_bql_released,
    .store_rel_bql_released = ops_store_rel_bql_released,
    .load_device_lock_owned = ops_load_device_lock_owned,
    .store_device_lock_owned = ops_store_device_lock_owned,
    .load_io_waiters = ops_load_io_waiters,
    .inc_io_waiters = ops_inc_io_waiters,
    .dec_io_waiters = ops_dec_io_waiters,
    .load_acq_sync_fast_closed = ops_load_acq_sync_fast_closed,
    .store_rel_sync_fast_closed = ops_store_rel_sync_fast_closed,
    .inc_lockless_sync_inflight = ops_inc_inflight,
    .dec_lockless_sync_inflight = ops_dec_inflight,
    .load_acq_lockless_sync_inflight = ops_load_acq_inflight,
    .memory_barrier = ops_mb,
    .cpu_relax_fn = ops_cpu_relax,
    .notify_bql_released = ops_notify_bql_released,
    .wait_bql_released = ops_wait_bql_released,
    .save_and_clear_engaged_in_io = ops_save_clear_engaged,
    .restore_engaged_in_io = ops_restore_engaged,
};

static void device_init(BqlTestDevice *d)
{
    memset(d, 0, sizeof(*d));
    pthread_mutex_init(&d->bql, NULL);
    pthread_mutex_init(&d->device_lock, NULL);
    pthread_mutex_init(&d->busy_wait_lock, NULL);
    pthread_cond_init(&d->busy_wait_cond, NULL);
    atomic_init(&d->bql_released, false);
    atomic_init(&d->device_lock_owned, false);
    atomic_init(&d->io_waiters, 0u);
    atomic_init(&d->sync_fast_closed, false);
    atomic_init(&d->lockless_sync_inflight, 0u);
    atomic_init(&d->bql_releases, 0u);
    atomic_init(&d->lockless_syncs, 0u);
    atomic_init(&d->fallback_syncs, 0u);
    atomic_init(&d->busy_waits, 0u);
    atomic_init(&d->busy_wait_notifications, 0u);
    atomic_init(&d->mode_changes, 0u);
    atomic_init(&d->resets, 0u);
    atomic_init(&d->stale_aborts, 0u);
    atomic_init(&d->reentrancy_errors, 0u);
    atomic_init(&d->stop, false);

    d->enable = true;
    d->config = true;
    d->config_generation = 1;
    d->width = 800;
    d->height = 600;
    d->screen_base = calloc(256, sizeof(uint32_t));
    d->fifo_bh = calloc(1, sizeof(MockBh));
    atomic_init(&d->fifo_bh->alive, true);
    atomic_init(&d->fifo_bh->schedules, 0u);
}

static void device_destroy(BqlTestDevice *d)
{
    free(d->screen_base);
    d->screen_base = NULL;
    free(d->fifo_bh);
    d->fifo_bh = NULL;
    pthread_cond_destroy(&d->busy_wait_cond);
    pthread_mutex_destroy(&d->busy_wait_lock);
    pthread_mutex_destroy(&d->device_lock);
    pthread_mutex_destroy(&d->bql);
}

/* ---------- Layer A: Deterministic Unit Tests ---------- */

static void test_bql_sync_unit(void)
{
    const char *T = "bql_sync_unit";
    BqlTestDevice d;
    device_init(&d);

    /* 1. Cannot release BQL when not holding BQL */
    bool saved = false;
    CHECK(T, !vmsvga_bql_release_try_begin_with_ops(&test_bql_ops, &d, true, &saved),
          "must reject BQL release when BQL not held");

    /* 2. Normal BQL release/end saves, clears, and restores engaged_in_io */
    ops_bql_lock(&d);
    d.engaged_in_io = true;
    CHECK(T, !vmsvga_bql_release_try_begin_with_ops(&test_bql_ops, &d, false, &saved),
          "must reject when eligible=false (e.g. gart_txn_active)");
    CHECK(T, d.engaged_in_io, "failed release must not clear engaged_in_io");

    CHECK(T, vmsvga_bql_release_try_begin_with_ops(&test_bql_ops, &d, true, &saved),
          "valid BQL release failed");
    CHECK(T, !tls_holds_bql && tls_holds_device_lock,
          "expected !BQL && device_lock after release_begin");
    CHECK(T, saved && !d.engaged_in_io && atomic_load(&d.bql_released),
          "engaged_in_io was not saved/cleared");

    /* Lockless SYNC enter succeeds while bql_released && !closed */
    CHECK(T, vmsvga_bql_lockless_sync_try_enter_with_ops(&test_bql_ops, &d),
          "lockless sync enter should succeed while bql_released");
    CHECK(T, atomic_load(&d.lockless_sync_inflight) == 1u,
          "inflight count should be 1");
    vmsvga_bql_lockless_sync_leave_with_ops(&test_bql_ops, &d);
    CHECK(T, atomic_load(&d.lockless_sync_inflight) == 0u,
          "inflight count should return to 0");

    vmsvga_bql_release_finish_with_ops(&test_bql_ops, &d, saved);
    CHECK(T, tls_holds_bql && !tls_holds_device_lock,
          "expected BQL && !device_lock after release_end");
    CHECK(T, d.engaged_in_io && !atomic_load(&d.bql_released),
          "engaged_in_io not restored after release_end");

    /* 3. Cannot release BQL while io_waiters > 0 or device_lock already owned */
    vmsvga_bql_io_lock_with_ops(&test_bql_ops, &d);
    CHECK(T, !vmsvga_bql_release_try_begin_with_ops(&test_bql_ops, &d, true, &saved),
          "must reject BQL release when device_lock_owned");
    vmsvga_bql_io_unlock_with_ops(&test_bql_ops, &d);

    atomic_store(&d.io_waiters, 1u);
    CHECK(T, !vmsvga_bql_release_try_begin_with_ops(&test_bql_ops, &d, true, &saved),
          "must reject BQL release when io_waiters != 0");
    atomic_store(&d.io_waiters, 0u);

    /* 3b. wait_released returns false immediately when BQL is not released */
    CHECK(T, !vmsvga_bql_wait_released_with_ops(&test_bql_ops, &d),
          "wait_released must skip when bql_released is false");
    CHECK(T, atomic_load(&d.lockless_sync_inflight) == 0u,
          "inflight must remain 0 after skipped wait_released");
    CHECK(T, atomic_load(&d.busy_wait_notifications) == 1u,
          "release_finish must notify busy waiters once");

    /* 4. Teardown permanently closes BQL release, lockless SYNC, and busy-wait */
    vmsvga_bql_teardown_close_with_ops(&test_bql_ops, &d, true);
    CHECK(T, !vmsvga_bql_release_try_begin_with_ops(&test_bql_ops, &d, true, &saved),
          "must reject BQL release after teardown_close");
    CHECK(T, !vmsvga_bql_lockless_sync_try_enter_with_ops(&test_bql_ops, &d),
          "must reject lockless SYNC after teardown_close");
    CHECK(T, !vmsvga_bql_wait_released_with_ops(&test_bql_ops, &d),
          "must reject wait_released after teardown_close");
    CHECK(T, atomic_load(&d.busy_wait_notifications) == 2u,
          "teardown_close must notify busy waiters once");
    ops_bql_unlock(&d);

    device_destroy(&d);
    printf("  [PASS] bql_sync_unit\n");
}

/* ---------- Layer B1: Adversarial Main vs vCPU BQL/Mode/Reset Stress ---------- */

static void *bql_stress_vcpu_thread(void *arg)
{
    BqlTestDevice *d = arg;
    uint64_t rng = g_seed ^ 0x55AA55AA12345678ULL;
    uint64_t deadline = monotonic_ms() + 15000ULL;

    for (uint32_t i = 0; i < g_stress_iters; i++) {
        if ((i & 255u) == 0 && monotonic_ms() > deadline) {
            FAILF("bql_vcpu_watchdog", "vCPU thread deadlocked at iter %u", i);
        }

        uint32_t op = (uint32_t)(xorshift64(&rng) % 100u);

        if (op < 30u) {
            /* SVGA_REG_BUSY wait-until-released path (no io_waiters bump) */
            if (vmsvga_bql_wait_released_with_ops(&test_bql_ops, d)) {
                atomic_fetch_add(&d->busy_waits, 1u);
            }
            /* Fall through to acquire BQL & read authoritative state */
            ops_bql_lock(d);
            if (d->engaged_in_io) {
                atomic_fetch_add(&d->reentrancy_errors, 1u);
            } else {
                d->engaged_in_io = true;
                vmsvga_bql_io_lock_with_ops(&test_bql_ops, d);
                vmsvga_bql_io_unlock_with_ops(&test_bql_ops, d);
                d->engaged_in_io = false;
            }
            ops_bql_unlock(d);
        } else if (op < 60u) {
            /* Lockless SVGA_REG_SYNC attempt */
            if (vmsvga_bql_lockless_sync_try_enter_with_ops(&test_bql_ops, d)) {
                CHECK("lockless_bh_alive",
                      d->fifo_bh != NULL && atomic_load(&d->fifo_bh->alive),
                      "UAF: fifo_bh dead during lockless SYNC!");
                atomic_fetch_add(&d->fifo_bh->schedules, 1u);
                if ((xorshift64(&rng) & 7u) == 0) {
                    sched_yield();
                }
                vmsvga_bql_lockless_sync_leave_with_ops(&test_bql_ops, d);
                atomic_fetch_add(&d->lockless_syncs, 1u);
            } else {
                /* Fallback BQL-serialized path */
                ops_bql_lock(d);
                if (d->engaged_in_io) {
                    atomic_fetch_add(&d->reentrancy_errors, 1u);
                } else {
                    d->engaged_in_io = true;
                    vmsvga_bql_io_lock_with_ops(&test_bql_ops, d);
                    if (d->fifo_bh != NULL) {
                        atomic_fetch_add(&d->fifo_bh->schedules, 1u);
                    }
                    vmsvga_bql_io_unlock_with_ops(&test_bql_ops, d);
                    d->engaged_in_io = false;
                }
                ops_bql_unlock(d);
                atomic_fetch_add(&d->fallback_syncs, 1u);
            }
        } else if (op < 75u) {
            /* Video-mode change (reallocates screen_base & bumps config_generation) */
            ops_bql_lock(d);
            CHECK("vcpu_reentrancy_clear", !d->engaged_in_io,
                  "engaged_in_io leaked true across BQL release!");
            d->engaged_in_io = true;
            vmsvga_bql_io_lock_with_ops(&test_bql_ops, d);
            free(d->screen_base);
            d->width = (d->width == 800u) ? 1024u : 800u;
            d->height = (d->height == 600u) ? 768u : 600u;
            d->screen_base = calloc(256, sizeof(uint32_t));
            d->config_generation++;
            atomic_fetch_add(&d->mode_changes, 1u);
            vmsvga_bql_io_unlock_with_ops(&test_bql_ops, d);
            d->engaged_in_io = false;
            ops_bql_unlock(d);
        } else {
            /* Hardware/PCI vmsvga_reset (must serialize via BQL -> device_lock!) */
            ops_bql_lock(d);
            vmsvga_bql_io_lock_with_ops(&test_bql_ops, d);
            free(d->screen_base);
            d->screen_base = calloc(256, sizeof(uint32_t));
            d->config_generation++;
            d->enable = true;
            d->config = true;
            atomic_fetch_add(&d->resets, 1u);
            vmsvga_bql_io_unlock_with_ops(&test_bql_ops, d);
            ops_bql_unlock(d);
        }

        if ((xorshift64(&rng) & 15u) == 0) {
            sched_yield();
        }
    }

    atomic_store_explicit(&d->stop, true, memory_order_release);
    return NULL;
}

static void test_bql_main_vcpu_stress(void)
{
    BqlTestDevice d;
    device_init(&d);

    pthread_t vcpu;
    CHECK("bql_stress_create",
          pthread_create(&vcpu, NULL, bql_stress_vcpu_thread, &d) == 0,
          "pthread_create failed");

    uint64_t rng = g_seed ^ 0x13579BDF2468ACE0ULL;
    uint64_t deadline = monotonic_ms() + 15000ULL;

    while (!atomic_load_explicit(&d.stop, memory_order_acquire)) {
        if (monotonic_ms() > deadline) {
            FAILF("bql_main_watchdog", "main thread deadlocked during BQL stress");
        }

        ops_bql_lock(&d);
        /* Guarded BH sets engaged_in_io = true */
        d.engaged_in_io = true;
        uint64_t start_gen = d.config_generation;
        uint32_t *captured_screen = d.screen_base;
        bool saved_engaged = false;

        if (vmsvga_bql_release_try_begin_with_ops(&test_bql_ops, &d,
                                                  true, &saved_engaged)) {
            atomic_fetch_add(&d.bql_releases, 1u);
            /*
             * Simulate ScreenTarget readback writing into captured_screen
             * while holding device_lock without BQL. Because mode changes and
             * vmsvga_reset both acquire device_lock, captured_screen MUST NOT
             * be freed while we write here (ASan verifies zero UAF!).
             */
            for (int k = 0; k < 4; k++) {
                captured_screen[k] = (uint32_t)(start_gen + (uint64_t)k);
                if (atomic_load_explicit(&d.io_waiters, memory_order_acquire) != 0) {
                    break;
                }
                if ((xorshift64(&rng) & 7u) == 0) {
                    sched_yield();
                }
            }
            vmsvga_bql_release_finish_with_ops(&test_bql_ops, &d, saved_engaged);
            CHECK("main_engaged_restored", d.engaged_in_io,
                  "engaged_in_io not restored after bql_release_finish");
            if (d.config_generation != start_gen) {
                atomic_fetch_add(&d.stale_aborts, 1u);
            }
        }
        d.engaged_in_io = false;
        ops_bql_unlock(&d);

        if ((xorshift64(&rng) & 7u) == 0) {
            sched_yield();
        }
    }

    pthread_join(vcpu, NULL);

    CHECK("bql_zero_reentrancy_errors", atomic_load(&d.reentrancy_errors) == 0,
          "observed %" PRIu64 " spurious reentrancy guard errors",
          (uint64_t)atomic_load(&d.reentrancy_errors));
    CHECK("bql_releases_exercised", atomic_load(&d.bql_releases) > 0,
          "BQL release path was never exercised");

    printf("  [PASS] bql_main_vcpu_stress (releases=%" PRIu64
           " busy_waits=%" PRIu64 " notifies=%" PRIu64
           " lockless_sync=%" PRIu64 " fallback_sync=%" PRIu64
           " modes=%" PRIu64 " resets=%" PRIu64 " stale_aborts=%" PRIu64 ")\n",
           (uint64_t)atomic_load(&d.bql_releases),
           (uint64_t)atomic_load(&d.busy_waits),
           (uint64_t)atomic_load(&d.busy_wait_notifications),
           (uint64_t)atomic_load(&d.lockless_syncs),
           (uint64_t)atomic_load(&d.fallback_syncs),
           (uint64_t)atomic_load(&d.mode_changes),
           (uint64_t)atomic_load(&d.resets),
           (uint64_t)atomic_load(&d.stale_aborts));

    device_destroy(&d);
}

/* ---------- Layer B2: Teardown Race Stress (lockless SYNC vs pci_vmsvga_uninit) ---------- */

typedef struct TeardownRaceCtx {
    BqlTestDevice *d;
    atomic_bool go;
    atomic_bool stop;
    atomic_uint_fast64_t entered;
    atomic_uint_fast64_t rejected;
} TeardownRaceCtx;

static void *teardown_sync_spammer(void *arg)
{
    TeardownRaceCtx *ctx = arg;
    while (!atomic_load_explicit(&ctx->go, memory_order_acquire)) {
        sched_yield();
    }
    uint32_t iter = 0;
    while (!atomic_load_explicit(&ctx->stop, memory_order_acquire)) {
        if ((iter++ & 3u) == 0u) {
            if (vmsvga_bql_wait_released_with_ops(&test_bql_ops, ctx->d)) {
                atomic_fetch_add(&ctx->entered, 1u);
            } else {
                atomic_fetch_add(&ctx->rejected, 1u);
                sched_yield();
            }
            continue;
        }
        if (vmsvga_bql_lockless_sync_try_enter_with_ops(&test_bql_ops, ctx->d)) {
            /* Dereference heap-allocated fifo_bh; ASan catches any UAF immediately */
            CHECK("teardown_bh_alive",
                  ctx->d->fifo_bh != NULL &&
                  atomic_load_explicit(&ctx->d->fifo_bh->alive, memory_order_acquire),
                  "UAF: fifo_bh destroyed while lockless SYNC inflight!");
            atomic_fetch_add_explicit(&ctx->d->fifo_bh->schedules, 1u,
                                      memory_order_relaxed);
            sched_yield();
            vmsvga_bql_lockless_sync_leave_with_ops(&test_bql_ops, ctx->d);
            atomic_fetch_add(&ctx->entered, 1u);
        } else {
            atomic_fetch_add(&ctx->rejected, 1u);
            sched_yield();
        }
    }
    return NULL;
}

static void test_teardown_lockless_sync_race(void)
{
    uint64_t total_entered = 0;
    uint64_t total_rejected = 0;

    for (uint32_t c = 0; c < g_teardown_cycles; c++) {
        BqlTestDevice d;
        device_init(&d);

        /* Hold BQL-released state briefly so spammer actively enters fast-path */
        TeardownRaceCtx ctx = {
            .d = &d,
            .go = false,
            .stop = false,
            .entered = 0,
            .rejected = 0,
        };
        pthread_t spammer;
        CHECK("td_create",
              pthread_create(&spammer, NULL, teardown_sync_spammer, &ctx) == 0,
              "pthread_create failed");

        ops_bql_lock(&d);
        bool saved = false;
        CHECK("td_drop",
              vmsvga_bql_release_try_begin_with_ops(&test_bql_ops, &d, true, &saved),
              "bql drop failed");
        atomic_store_explicit(&ctx.go, true, memory_order_release);

        /* Let spammer execute a handful of lockless syncs concurrently */
        for (int spin = 0; spin < 64 && atomic_load(&ctx.entered) < 4u; spin++) {
            sched_yield();
        }

        /* Reacquire BQL and immediately run pci_vmsvga_uninit teardown */
        vmsvga_bql_release_finish_with_ops(&test_bql_ops, &d, saved);
        vmsvga_bql_teardown_close_with_ops(&test_bql_ops, &d, true);

        /* Now safe to destroy fifo_bh while spammer is STILL hammering! */
        atomic_store_explicit(&d.fifo_bh->alive, false, memory_order_release);
        free(d.fifo_bh);
        d.fifo_bh = NULL;
        ops_bql_unlock(&d);

        /* Let spammer hit closed gate a few more times before stopping */
        for (int spin = 0; spin < 16; spin++) {
            sched_yield();
        }
        atomic_store_explicit(&ctx.stop, true, memory_order_release);
        pthread_join(spammer, NULL);

        CHECK("td_inflight_zero", atomic_load(&d.lockless_sync_inflight) == 0u,
              "inflight leak after teardown");
        total_entered += atomic_load(&ctx.entered);
        total_rejected += atomic_load(&ctx.rejected);
        device_destroy(&d);
    }

    printf("  [PASS] teardown_lockless_sync_race (cycles=%u entered=%" PRIu64
           " rejected=%" PRIu64 ")\n",
           g_teardown_cycles, total_entered, total_rejected);
}


/* ---------- Layer B3: SVGA_REG_BUSY Condvar Waiter Wakeup Test ---------- */

typedef struct BusyWaitCtx {
    BqlTestDevice *d;
    atomic_bool started;
    atomic_bool done;
    atomic_bool waited;
} BusyWaitCtx;

static void *busy_wait_worker(void *arg)
{
    BusyWaitCtx *ctx = arg;
    atomic_store_explicit(&ctx->started, true, memory_order_release);
    bool w = vmsvga_bql_wait_released_with_ops(&test_bql_ops, ctx->d);
    atomic_store_explicit(&ctx->waited, w, memory_order_release);
    atomic_store_explicit(&ctx->done, true, memory_order_release);
    return NULL;
}

static void test_busy_wait_wakeup(void)
{
    const char *T = "busy_wait_wakeup";
    uint64_t waited_count = 0;

    /* Case 1: release_finish wakes waiter without bumping io_waiters */
    for (uint32_t i = 0; i < 64u; i++) {
        BqlTestDevice d;
        device_init(&d);
        ops_bql_lock(&d);
        bool saved = false;
        CHECK(T, vmsvga_bql_release_try_begin_with_ops(&test_bql_ops, &d, true, &saved),
              "bql drop failed");

        BusyWaitCtx ctx = { .d = &d, .started = false, .done = false, .waited = false };
        pthread_t th;
        CHECK(T, pthread_create(&th, NULL, busy_wait_worker, &ctx) == 0,
              "pthread_create failed");
        while (!atomic_load_explicit(&ctx.started, memory_order_acquire)) {
            sched_yield();
        }
        /* Give worker a chance to enter cond_wait while bql_released is true */
        for (int s = 0; s < 16; s++) {
            sched_yield();
        }
        CHECK(T, atomic_load_explicit(&d.io_waiters, memory_order_acquire) == 0u,
              "busy waiter must not bump io_waiters");

        vmsvga_bql_release_finish_with_ops(&test_bql_ops, &d, saved);
        ops_bql_unlock(&d);

        uint64_t deadline = monotonic_ms() + 5000ULL;
        while (!atomic_load_explicit(&ctx.done, memory_order_acquire)) {
            CHECK(T, monotonic_ms() < deadline, "busy waiter hung on release_finish");
            sched_yield();
        }
        pthread_join(th, NULL);
        if (atomic_load(&ctx.waited)) {
            waited_count++;
        }
        CHECK(T, atomic_load(&d.lockless_sync_inflight) == 0u,
              "inflight leak after release_finish wakeup");
        device_destroy(&d);
    }

    /* Case 2: teardown_close wakes waiter even if bql_released stays true until io_lock */
    for (uint32_t i = 0; i < 32u; i++) {
        BqlTestDevice d;
        device_init(&d);
        ops_bql_lock(&d);
        bool saved = false;
        CHECK(T, vmsvga_bql_release_try_begin_with_ops(&test_bql_ops, &d, true, &saved),
              "bql drop failed (teardown case)");

        BusyWaitCtx ctx = { .d = &d, .started = false, .done = false, .waited = false };
        pthread_t th;
        CHECK(T, pthread_create(&th, NULL, busy_wait_worker, &ctx) == 0,
              "pthread_create failed (teardown case)");
        while (!atomic_load_explicit(&ctx.started, memory_order_acquire)) {
            sched_yield();
        }
        for (int s = 0; s < 16; s++) {
            sched_yield();
        }

        /* Finish BQL-released pass and immediately close teardown gate */
        vmsvga_bql_release_finish_with_ops(&test_bql_ops, &d, saved);
        vmsvga_bql_teardown_close_with_ops(&test_bql_ops, &d, true);
        ops_bql_unlock(&d);

        uint64_t deadline = monotonic_ms() + 5000ULL;
        while (!atomic_load_explicit(&ctx.done, memory_order_acquire)) {
            CHECK(T, monotonic_ms() < deadline, "busy waiter hung on teardown_close");
            sched_yield();
        }
        pthread_join(th, NULL);
        if (atomic_load(&ctx.waited)) {
            waited_count++;
        }
        CHECK(T, atomic_load(&d.lockless_sync_inflight) == 0u,
              "inflight leak after teardown_close wakeup");
        device_destroy(&d);
    }

    /* Case 3: sync_fast_closed + notify wakes waiter even while bql_released stays true */
    {
        BqlTestDevice d;
        device_init(&d);
        atomic_store_explicit(&d.bql_released, true, memory_order_release);

        BusyWaitCtx ctx = { .d = &d, .started = false, .done = false, .waited = false };
        pthread_t th;
        CHECK(T, pthread_create(&th, NULL, busy_wait_worker, &ctx) == 0,
              "pthread_create failed (closed-while-released case)");
        while (!atomic_load_explicit(&ctx.started, memory_order_acquire)) {
            sched_yield();
        }
        for (int s = 0; s < 16; s++) {
            sched_yield();
        }
        atomic_store_explicit(&d.sync_fast_closed, true, memory_order_release);
        full_mb();
        ops_notify_bql_released(&d);

        uint64_t deadline = monotonic_ms() + 5000ULL;
        while (!atomic_load_explicit(&ctx.done, memory_order_acquire)) {
            CHECK(T, monotonic_ms() < deadline,
                  "busy waiter hung when sync_fast_closed set while bql_released=true");
            sched_yield();
        }
        pthread_join(th, NULL);
        if (atomic_load(&ctx.waited)) {
            waited_count++;
        }
        CHECK(T, atomic_load(&d.lockless_sync_inflight) == 0u,
              "inflight leak after closed-while-released wakeup");
        device_destroy(&d);
    }

    CHECK(T, waited_count > 0u, "busy_wait_wakeup never entered wait path");
    printf("  [PASS] busy_wait_wakeup (waited=%" PRIu64 "/97)\n", waited_count);
}

static void parse_args(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            g_seed = strtoull(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) {
            g_stress_iters = (uint32_t)strtoul(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--quick") == 0) {
            g_stress_iters = 6000u;
            g_teardown_cycles = 40u;
        }
    }
}

int main(int argc, char **argv)
{
    parse_args(argc, argv);
    printf("test_vmsvga_bql_concurrency: seed=0x%" PRIx64 " iters=%u teardown_cycles=%u\n",
           g_seed, g_stress_iters, g_teardown_cycles);

    test_bql_sync_unit();
    test_bql_main_vcpu_stress();
    test_teardown_lockless_sync_race();
    test_busy_wait_wakeup();

    printf("test_vmsvga_bql_concurrency: ALL PASSED (seed=0x%" PRIx64 ")\n", g_seed);
    return 0;
}
