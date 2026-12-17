/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * High-performance asynchronous buffered streaming gzip logger and
 * capture-overhead reporter for Y2KBox unified diagnostic captures.
 */

#include "qemu/osdep.h"
#include "qemu/y2kbox-diag-log.h"
#include "qemu/atomic.h"
#include "qemu/thread.h"
#include "qemu/error-report.h"
#include <zlib.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#ifdef _WIN32
#include <io.h>
#endif
#if (defined(__x86_64__) || defined(_M_X64)) && defined(CONFIG_CPUID_H)
#include "qemu/cpuid.h"
#endif

#define Y2KBOX_LOG_CHUNK_BYTES (1024u * 1024u) /* 1 MiB per chunk */
#define Y2KBOX_LOG_MAX_CHUNKS  32u             /* 32 MiB ceiling */

typedef struct Y2KBoxLogChunk {
    struct Y2KBoxLogChunk *next;
    size_t used;
    char data[Y2KBOX_LOG_CHUNK_BYTES];
} Y2KBoxLogChunk;

bool y2kbox_diag_log_enabled;
static int y2kbox_d3d9_spot_fix_mode;

void y2kbox_set_d3d9_spot_fix(int mode)
{
    if (mode < Y2KBOX_D3D9_SPOT_FIX_DEFAULT ||
        mode > Y2KBOX_D3D9_SPOT_FIX_SOFTWARE_VP) {
        mode = Y2KBOX_D3D9_SPOT_FIX_DEFAULT;
    }
    qatomic_set(&y2kbox_d3d9_spot_fix_mode, mode);
}

int y2kbox_get_d3d9_spot_fix(void)
{
    return qatomic_read(&y2kbox_d3d9_spot_fix_mode);
}

/* Calibrated monotonic clock (Invariant TSC on x86-64, fallback to glib). */
static int diag_clock_state; /* 0 = uninit, 1 = calibrating, 2 = ready */
static bool diag_clock_use_tsc;
static uint64_t diag_tsc_khz; /* TSC ticks per millisecond */

static inline uint64_t diag_muldiv64(uint64_t a, uint64_t b, uint64_t c)
{
    if (c == 0) {
        return 0;
    }
#ifdef __SIZEOF_INT128__
    return (uint64_t)(((__uint128_t)a * (__uint128_t)b) / c);
#else
    return (uint64_t)(((double)a * (double)b) / (double)c);
#endif
}

static inline uint64_t diag_read_tsc_raw(void)
{
#if defined(__x86_64__) || defined(_M_X64)
    uint32_t lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
#else
    return (uint64_t)g_get_monotonic_time() * 1000u;
#endif
}

void y2kbox_diag_clock_ensure_init(void)
{
    if (qatomic_load_acquire(&diag_clock_state) == 2) {
        return;
    }
    if (qatomic_cmpxchg(&diag_clock_state, 0, 1) != 0) {
        while (qatomic_load_acquire(&diag_clock_state) != 2) {
            g_usleep(100);
        }
        return;
    }
#if (defined(__x86_64__) || defined(_M_X64)) && defined(CONFIG_CPUID_H)
    {
        unsigned int max_ext = __get_cpuid_max(0x80000000u, NULL);
        unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
        bool has_inv_tsc = false;

        if (max_ext >= 0x80000007u &&
            __get_cpuid(0x80000007u, &eax, &ebx, &ecx, &edx)) {
            has_inv_tsc = (edx & (1u << 8)) != 0;
        }
        if (has_inv_tsc) {
            uint64_t khz = 0;
            unsigned int max_std = __get_cpuid_max(0, NULL);
            if (max_std >= 0x15u &&
                __get_cpuid(0x15u, &eax, &ebx, &ecx, &edx) &&
                eax != 0 && ebx != 0 && ecx != 0) {
                /* TSC Hz = ecx * ebx / eax; kHz = Hz / 1000 */
                khz = diag_muldiv64((uint64_t)ecx, (uint64_t)ebx,
                                    (uint64_t)eax * 1000u);
            }
            if (khz < 100000u || khz > 20000000u) {
                /* Quick ~2 ms calibration against host monotonic clock. */
                int64_t t0_us = g_get_monotonic_time();
                uint64_t c0 = diag_read_tsc_raw();
                int64_t t1_us;
                uint64_t c1;
                do {
                    t1_us = g_get_monotonic_time();
                } while (t1_us - t0_us < 2000);
                c1 = diag_read_tsc_raw();
                if (c1 > c0 && t1_us > t0_us) {
                    khz = diag_muldiv64(c1 - c0, 1000u,
                                        (uint64_t)(t1_us - t0_us));
                }
            }
            if (khz >= 100000u && khz <= 20000000u) {
                diag_tsc_khz = khz;
                qatomic_store_release(&diag_clock_use_tsc, true);
            }
        }
    }
#endif
    qatomic_store_release(&diag_clock_state, 2);
}

bool y2kbox_diag_clock_uses_tsc(void)
{
    y2kbox_diag_clock_ensure_init();
    return qatomic_load_acquire(&diag_clock_use_tsc);
}

uint64_t y2kbox_diag_clock_now(void)
{
    if (qatomic_read(&diag_clock_use_tsc)) {
        return diag_read_tsc_raw();
    }
    return (uint64_t)g_get_monotonic_time() * 1000u;
}

uint64_t y2kbox_diag_clock_ticks_to_ns(uint64_t ticks)
{
    if (!qatomic_read(&diag_clock_use_tsc)) {
        return ticks;
    }
    /* ticks / (khz * 1e3) sec = ticks * 1e6 / khz ns */
    return diag_muldiv64(ticks, 1000000u, diag_tsc_khz);
}

uint64_t y2kbox_diag_clock_ns_to_ticks(uint64_t ns)
{
    if (!qatomic_read(&diag_clock_use_tsc)) {
        return ns;
    }
    return diag_muldiv64(ns, diag_tsc_khz, 1000000u);
}

typedef struct Y2KBoxDiagLogState {
    QemuMutex lock;
    QemuCond ready_cond;
    QemuCond free_cond;
    QemuCond done_cond;
    bool sync_init;

    bool active;
    bool closing;
    bool worker_running;
    bool write_error;

    gzFile gz;
    char *gz_filename;

    Y2KBoxLogChunk *current;
    Y2KBoxLogChunk *ready_head;
    Y2KBoxLogChunk *ready_tail;
    Y2KBoxLogChunk *free_head;
    uint32_t allocated_chunks;
    uint32_t queued_chunks;
    uint32_t max_queued_chunks;

    /* Capture-interval overhead metrics. */
    int64_t start_wall_us;
    uint64_t records;
    uint64_t uncompressed_bytes;
    uint64_t dropped_records;
    uint64_t dropped_bytes;
    uint64_t chunks_flushed;
    uint64_t enqueue_calls;
    uint64_t enqueue_ticks;
    uint64_t enqueue_max_ticks;
    uint64_t backpressure_wait_ticks;
    uint64_t writer_gzip_ticks;

    /* Lockless/atomic per-section counters. */
    uint64_t sec_ticks[Y2KBOX_LOG_SEC__MAX];
    uint64_t sec_count[Y2KBOX_LOG_SEC__MAX];
    uint64_t snap_kind_count[3];

    /* External subsystem impact counters. */
    uint64_t vcpu_prof_samples;
    uint64_t vcpu_prof_suspend_ns;
    uint64_t perf_stats_calls;
    uint64_t perf_stats_est_ns;
    bool perf_stats_used_tsc;
    bool bql_release_active;
    uint64_t lockless_sync_count;
} Y2KBoxDiagLogState;

static Y2KBoxDiagLogState diag_log;

static void diag_log_ensure_sync(void)
{
    if (!diag_log.sync_init) {
        qemu_mutex_init(&diag_log.lock);
        qemu_cond_init(&diag_log.ready_cond);
        qemu_cond_init(&diag_log.free_cond);
        qemu_cond_init(&diag_log.done_cond);
        diag_log.sync_init = true;
    }
}

static void diag_log_free_list(Y2KBoxLogChunk *head)
{
    while (head != NULL) {
        Y2KBoxLogChunk *next = head->next;
        g_free(head);
        head = next;
    }
}

static bool diag_log_gz_write_all(gzFile gz, const char *data, size_t len)
{
    size_t off = 0;
    while (off < len) {
        unsigned int chunk = (len - off > 65536u) ? 65536u
                                                  : (unsigned int)(len - off);
        int rc = gzwrite(gz, data + off, chunk);
        if (rc <= 0) {
            return false;
        }
        off += (size_t)rc;
    }
    return true;
}

static void *diag_log_writer_thread(void *opaque)
{
    Y2KBoxDiagLogState *s = opaque;

    for (;;) {
        Y2KBoxLogChunk *chunk = NULL;
        gzFile gz = NULL;
        bool write_error = false;

        qemu_mutex_lock(&s->lock);
        while (s->ready_head == NULL && !s->closing) {
            qemu_cond_wait(&s->ready_cond, &s->lock);
        }
        if (s->ready_head != NULL) {
            chunk = s->ready_head;
            s->ready_head = chunk->next;
            if (s->ready_head == NULL) {
                s->ready_tail = NULL;
            }
            chunk->next = NULL;
            if (s->queued_chunks > 0) {
                s->queued_chunks--;
            }
            gz = s->gz;
            write_error = s->write_error;
            qemu_mutex_unlock(&s->lock);
        } else {
            /* closing == true and ready queue drained */
            gz = s->gz;
            s->gz = NULL;
            s->active = false;
            s->closing = false;

            /* Free all pooled chunks back to the OS once capture ends. */
            diag_log_free_list(s->free_head);
            s->free_head = NULL;
            if (s->current != NULL) {
                g_free(s->current);
                s->current = NULL;
            }
            s->allocated_chunks = 0;
            g_clear_pointer(&s->gz_filename, g_free);
            qemu_mutex_unlock(&s->lock);

            if (gz != NULL) {
                (void)gzclose(gz);
            }

            qemu_mutex_lock(&s->lock);
            s->worker_running = false;
            qemu_cond_broadcast(&s->free_cond);
            qemu_cond_broadcast(&s->done_cond);
            qemu_mutex_unlock(&s->lock);
            return NULL;
        }

        if (chunk != NULL) {
            uint64_t t0 = y2kbox_diag_clock_now();
            bool ok = true;
            if (!write_error && gz != NULL && chunk->used > 0) {
                ok = diag_log_gz_write_all(gz, chunk->data, chunk->used);
            }
            uint64_t dt = y2kbox_diag_clock_now() - t0;

            qemu_mutex_lock(&s->lock);
            s->writer_gzip_ticks += dt;
            if (!ok) {
                s->write_error = true;
            }
            chunk->used = 0;
            chunk->next = s->free_head;
            s->free_head = chunk;
            qemu_cond_signal(&s->free_cond);
            qemu_mutex_unlock(&s->lock);
        }
    }
}

void y2kbox_diag_log_wait_idle(void)
{
    if (!diag_log.sync_init) {
        return;
    }
    qemu_mutex_lock(&diag_log.lock);
    while (diag_log.worker_running) {
        qemu_cond_wait(&diag_log.done_cond, &diag_log.lock);
    }
    qemu_mutex_unlock(&diag_log.lock);
}

bool y2kbox_diag_log_start(const char *gz_filename)
{
    QemuThread thread;
    int flags = O_WRONLY | O_CREAT | O_EXCL;
    int fd;
    gzFile gz;
    Y2KBoxLogChunk *first_chunk;

    y2kbox_diag_clock_ensure_init();
    diag_log_ensure_sync();
    y2kbox_diag_log_wait_idle();

#ifdef O_BINARY
    flags |= O_BINARY;
#endif
    fd = g_open(gz_filename, flags, 0666);
    if (fd < 0) {
        return false;
    }
    /*
     * Streaming zlib level 1 ("wb1") compresses structured text logs at
     * ~150-350 MB/s (~15-25x ratio) on a background core so hot threads
     * never stall and stop-time finalization finishes in milliseconds.
     */
    gz = gzdopen(fd, "wb1");
    if (gz == NULL) {
        g_close(fd, NULL);
        g_unlink(gz_filename);
        return false;
    }
    (void)gzbuffer(gz, 128u * 1024u);

    first_chunk = g_try_malloc(sizeof(*first_chunk));
    if (first_chunk == NULL) {
        gzclose(gz);
        g_unlink(gz_filename);
        return false;
    }
    first_chunk->next = NULL;
    first_chunk->used = 0;

    qemu_mutex_lock(&diag_log.lock);
    diag_log.gz = gz;
    diag_log.gz_filename = g_strdup(gz_filename);
    diag_log.current = first_chunk;
    diag_log.ready_head = NULL;
    diag_log.ready_tail = NULL;
    diag_log.free_head = NULL;
    diag_log.allocated_chunks = 1;
    diag_log.queued_chunks = 0;
    diag_log.max_queued_chunks = 0;
    diag_log.write_error = false;

    diag_log.start_wall_us = g_get_monotonic_time();
    diag_log.records = 0;
    diag_log.uncompressed_bytes = 0;
    diag_log.dropped_records = 0;
    diag_log.dropped_bytes = 0;
    diag_log.chunks_flushed = 0;
    diag_log.enqueue_calls = 0;
    diag_log.enqueue_ticks = 0;
    diag_log.enqueue_max_ticks = 0;
    diag_log.backpressure_wait_ticks = 0;
    diag_log.writer_gzip_ticks = 0;

    memset(diag_log.sec_ticks, 0, sizeof(diag_log.sec_ticks));
    memset(diag_log.sec_count, 0, sizeof(diag_log.sec_count));
    memset(diag_log.snap_kind_count, 0, sizeof(diag_log.snap_kind_count));
    diag_log.vcpu_prof_samples = 0;
    diag_log.vcpu_prof_suspend_ns = 0;
    diag_log.perf_stats_calls = 0;
    diag_log.perf_stats_est_ns = 0;
    diag_log.perf_stats_used_tsc = qatomic_read(&diag_clock_use_tsc);
    diag_log.bql_release_active = false;
    diag_log.lockless_sync_count = 0;

    diag_log.active = true;
    diag_log.closing = false;
    diag_log.worker_running = true;
    qatomic_store_release(&y2kbox_diag_log_enabled, true);
    qemu_mutex_unlock(&diag_log.lock);

    qemu_thread_create(&thread, "y2kbox-log-gz", diag_log_writer_thread,
                       &diag_log, QEMU_THREAD_DETACHED);
    return true;
}

static Y2KBoxLogChunk *diag_log_acquire_chunk_locked(Y2KBoxDiagLogState *s,
                                                    bool guaranteed)
{
    Y2KBoxLogChunk *chunk;

    if (s->free_head != NULL) {
        chunk = s->free_head;
        s->free_head = chunk->next;
        chunk->next = NULL;
        chunk->used = 0;
        return chunk;
    }
    if (s->allocated_chunks < Y2KBOX_LOG_MAX_CHUNKS) {
        chunk = g_try_malloc(sizeof(*chunk));
        if (chunk != NULL) {
            s->allocated_chunks++;
            chunk->next = NULL;
            chunk->used = 0;
            return chunk;
        }
    }
    if (!guaranteed) {
        return NULL;
    }
    {
        uint64_t wait_t0 = y2kbox_diag_clock_now();
        while (s->free_head == NULL && s->worker_running && !s->closing) {
            qemu_cond_wait(&s->free_cond, &s->lock);
        }
        s->backpressure_wait_ticks += y2kbox_diag_clock_now() - wait_t0;
    }
    if (s->free_head != NULL) {
        chunk = s->free_head;
        s->free_head = chunk->next;
        chunk->next = NULL;
        chunk->used = 0;
        return chunk;
    }
    return NULL;
}

static void diag_log_push_ready_locked(Y2KBoxDiagLogState *s,
                                       Y2KBoxLogChunk *chunk)
{
    chunk->next = NULL;
    if (s->ready_tail != NULL) {
        s->ready_tail->next = chunk;
    } else {
        s->ready_head = chunk;
    }
    s->ready_tail = chunk;
    s->queued_chunks++;
    s->chunks_flushed++;
    if (s->queued_chunks > s->max_queued_chunks) {
        s->max_queued_chunks = s->queued_chunks;
    }
    qemu_cond_signal(&s->ready_cond);
}

void y2kbox_diag_log_write(const char *data, size_t len, bool guaranteed)
{
    uint64_t t0;
    size_t off = 0;

    if (data == NULL || len == 0) {
        return;
    }
    if (unlikely(!qatomic_load_acquire(&y2kbox_diag_log_enabled))) {
        (void)fwrite(data, 1, len, stderr);
        return;
    }

    t0 = y2kbox_diag_clock_now();
    qemu_mutex_lock(&diag_log.lock);
    if (unlikely(!diag_log.active || diag_log.closing)) {
        qemu_mutex_unlock(&diag_log.lock);
        (void)fwrite(data, 1, len, stderr);
        return;
    }

    while (off < len) {
        size_t chunk_rem;
        size_t copy_len;

        if (unlikely(!diag_log.active || diag_log.closing)) {
            break;
        }

        if (diag_log.current == NULL) {
            diag_log.current = diag_log_acquire_chunk_locked(&diag_log,
                                                             guaranteed);
            if (diag_log.current == NULL) {
                diag_log.dropped_records++;
                diag_log.dropped_bytes += (uint64_t)(len - off);
                break;
            }
            if (unlikely(!diag_log.active || diag_log.closing)) {
                break;
            }
        }

        chunk_rem = Y2KBOX_LOG_CHUNK_BYTES - diag_log.current->used;
        if (chunk_rem == 0 ||
            (len - off <= Y2KBOX_LOG_CHUNK_BYTES && chunk_rem < len - off)) {
            /*
             * Push the filled chunk to the background writer BEFORE acquiring
             * the next chunk so a guaranteed write can never deadlock even if
             * only one chunk was allocated under memory pressure.
             */
            if (diag_log.current->used > 0) {
                Y2KBoxLogChunk *filled = diag_log.current;
                diag_log.current = NULL;
                diag_log_push_ready_locked(&diag_log, filled);
                continue;
            }
        }

        copy_len = len - off;
        if (copy_len > chunk_rem) {
            copy_len = chunk_rem;
        }
        memcpy(diag_log.current->data + diag_log.current->used,
               data + off, copy_len);
        diag_log.current->used += copy_len;
        off += copy_len;
    }

    if (off == len) {
        diag_log.records++;
        diag_log.uncompressed_bytes += (uint64_t)len;
    }
    {
        uint64_t dt = y2kbox_diag_clock_now() - t0;
        diag_log.enqueue_calls++;
        diag_log.enqueue_ticks += dt;
        if (dt > diag_log.enqueue_max_ticks) {
            diag_log.enqueue_max_ticks = dt;
        }
    }
    qemu_mutex_unlock(&diag_log.lock);
}

static void diag_log_vprintf_impl(bool guaranteed, const char *fmt, va_list ap)
{
    uint64_t t0 = 0;
    char stack_buf[4096];
    va_list ap_copy;
    int len;
    bool track = !guaranteed && y2kbox_diag_log_is_active();

    if (track) {
        t0 = y2kbox_diag_clock_now();
    }

    va_copy(ap_copy, ap);
    len = vsnprintf(stack_buf, sizeof(stack_buf), fmt, ap);
    if (len >= 0 && (size_t)len < sizeof(stack_buf)) {
        y2kbox_diag_log_write(stack_buf, (size_t)len, guaranteed);
    } else if (len > 0) {
        char *heap_buf = g_try_malloc((size_t)len + 1u);
        if (heap_buf != NULL) {
            int len2 = vsnprintf(heap_buf, (size_t)len + 1u, fmt, ap_copy);
            if (len2 > 0) {
                y2kbox_diag_log_write(heap_buf,
                                      MIN((size_t)len2, (size_t)len),
                                      guaranteed);
            }
            g_free(heap_buf);
        }
    }
    va_end(ap_copy);

    if (track) {
        y2kbox_diag_log_timer_end(Y2KBOX_LOG_SEC_OTHER, t0);
    }
}

void y2kbox_diag_log_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    diag_log_vprintf_impl(false, fmt, ap);
    va_end(ap);
}

void y2kbox_diag_log_printf_guaranteed(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    diag_log_vprintf_impl(true, fmt, ap);
    va_end(ap);
}

void y2kbox_diag_log_vprintf_line(bool guaranteed, const char *prefix,
                                  const char *fmt, va_list ap)
{
    uint64_t t0 = 0;
    char stack_buf[4096];
    size_t prefix_len = prefix != NULL ? strlen(prefix) : 0;
    va_list ap_copy;
    int body_len;
    bool track = !guaranteed && y2kbox_diag_log_is_active();

    if (track) {
        t0 = y2kbox_diag_clock_now();
    }

    va_copy(ap_copy, ap);
    if (prefix_len + 2u < sizeof(stack_buf)) {
        if (prefix_len > 0) {
            memcpy(stack_buf, prefix, prefix_len);
        }
        body_len = vsnprintf(stack_buf + prefix_len,
                             sizeof(stack_buf) - prefix_len - 1u, fmt, ap);
        if (body_len >= 0 &&
            prefix_len + (size_t)body_len + 1u < sizeof(stack_buf)) {
            size_t total = prefix_len + (size_t)body_len;
            stack_buf[total++] = '\n';
            y2kbox_diag_log_write(stack_buf, total, guaranteed);
            va_end(ap_copy);
            if (track) {
                y2kbox_diag_log_timer_end(Y2KBOX_LOG_SEC_OTHER, t0);
            }
            return;
        }
    } else {
        body_len = vsnprintf(NULL, 0, fmt, ap);
    }

    if (body_len >= 0) {
        size_t total = prefix_len + (size_t)body_len + 1u;
        char *heap_buf = g_try_malloc(total + 1u);
        if (heap_buf != NULL) {
            if (prefix_len > 0) {
                memcpy(heap_buf, prefix, prefix_len);
            }
            vsnprintf(heap_buf + prefix_len, (size_t)body_len + 1u,
                      fmt, ap_copy);
            heap_buf[prefix_len + (size_t)body_len] = '\n';
            y2kbox_diag_log_write(heap_buf, total, guaranteed);
            g_free(heap_buf);
        }
    }
    va_end(ap_copy);

    if (track) {
        y2kbox_diag_log_timer_end(Y2KBOX_LOG_SEC_OTHER, t0);
    }
}

void y2k_lb_printf(Y2KBoxLogBuf *lb, const char *fmt, ...)
{
    va_list ap;
    va_list ap_copy;
    int n;

    va_start(ap, fmt);
    va_copy(ap_copy, ap);
    if (lb->len < lb->cap) {
        n = vsnprintf(lb->buf + lb->len, lb->cap - lb->len, fmt, ap);
        if (n >= 0 && lb->len + (size_t)n < lb->cap) {
            lb->len += (size_t)n;
            va_end(ap_copy);
            va_end(ap);
            return;
        }
    } else {
        n = vsnprintf(NULL, 0, fmt, ap);
    }
    va_end(ap);

    y2k_lb_flush(lb);
    if (n > 0 && (size_t)n < lb->cap) {
        int n2 = vsnprintf(lb->buf, lb->cap, fmt, ap_copy);
        if (n2 > 0) {
            lb->len = MIN((size_t)n2, lb->cap - 1u);
        }
    } else if (n > 0) {
        char *tmp = g_try_malloc((size_t)n + 1u);
        if (tmp != NULL) {
            int n2 = vsnprintf(tmp, (size_t)n + 1u, fmt, ap_copy);
            if (n2 > 0) {
                y2kbox_diag_log_write(tmp, MIN((size_t)n2, (size_t)n),
                                      lb->guaranteed);
            }
            g_free(tmp);
        }
    }
    va_end(ap_copy);
}

void y2kbox_diag_log_timer_end(Y2KBoxLogSection sec, uint64_t start_ticks)
{
    uint64_t dt;
    if (start_ticks == 0 || sec >= Y2KBOX_LOG_SEC__MAX) {
        return;
    }
    dt = y2kbox_diag_clock_now() - start_ticks;
    qatomic_add(&diag_log.sec_ticks[sec], dt);
    qatomic_inc(&diag_log.sec_count[sec]);
}

void y2kbox_diag_log_note_snapshot_kind(Y2KBoxSnapshotKind kind)
{
    if ((unsigned)kind < 3u) {
        qatomic_inc(&diag_log.snap_kind_count[kind]);
    }
}

void y2kbox_diag_log_note_vcpu_prof(uint64_t samples, uint64_t suspend_ns)
{
    qatomic_set(&diag_log.vcpu_prof_samples, samples);
    qatomic_set(&diag_log.vcpu_prof_suspend_ns, suspend_ns);
}

void y2kbox_diag_log_note_perf_stats(uint64_t calls, uint64_t est_ns,
                                    bool used_tsc)
{
    qatomic_set(&diag_log.perf_stats_calls, calls);
    qatomic_set(&diag_log.perf_stats_est_ns, est_ns);
    qatomic_set(&diag_log.perf_stats_used_tsc, used_tsc);
}

void y2kbox_diag_log_note_bql_release(bool active)
{
    if (active) {
        qatomic_set(&diag_log.bql_release_active, true);
    }
}

void y2kbox_diag_log_note_lockless_sync(void)
{
    qatomic_inc(&diag_log.lockless_sync_count);
}

bool y2kbox_diag_log_append_file(const char *path, const char *section_header)
{
    FILE *fp;
    char buf[16384];
    size_t n;
    bool wrote_header = false;

    if (path == NULL || !y2kbox_diag_log_is_active()) {
        return false;
    }
    fp = g_fopen(path, "rb");
    if (fp == NULL) {
        return false;
    }
    while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
        if (!wrote_header && section_header != NULL && section_header[0]) {
            y2kbox_diag_log_printf_guaranteed("%s-BEGIN\n", section_header);
            wrote_header = true;
        }
        y2kbox_diag_log_write(buf, n, true);
    }
    if (wrote_header && section_header != NULL && section_header[0]) {
        y2kbox_diag_log_printf_guaranteed("\n%s-END\n", section_header);
    }
    fclose(fp);
    return wrote_header;
}

static void diag_log_emit_overhead_report(void)
{
    int64_t wall_us;
    uint64_t records, uncomp_bytes, dropped_rec, dropped_bytes;
    uint64_t chunks_flushed, max_queued;
    uint64_t enqueue_calls, enqueue_us, enqueue_max_us;
    uint64_t bp_wait_us, writer_gzip_us;
    uint64_t sec_us[Y2KBOX_LOG_SEC__MAX];
    uint64_t sec_cnt[Y2KBOX_LOG_SEC__MAX];
    uint64_t snap_full, snap_delta, snap_unchanged;
    uint64_t main_log_us;
    uint64_t vcpu_samples, vcpu_suspend_us;
    uint64_t perf_calls, perf_est_us;
    bool perf_used_tsc, bql_rel;
    uint64_t lockless_syncs;
    double wall_s, rate_mb_s, main_pct, vcpu_pct, perf_pct;
    int i;

    qemu_mutex_lock(&diag_log.lock);
    wall_us = g_get_monotonic_time() - diag_log.start_wall_us;
    if (wall_us <= 0) {
        wall_us = 1;
    }
    records = diag_log.records;
    uncomp_bytes = diag_log.uncompressed_bytes;
    dropped_rec = diag_log.dropped_records;
    dropped_bytes = diag_log.dropped_bytes;
    chunks_flushed = diag_log.chunks_flushed;
    max_queued = diag_log.max_queued_chunks;
    enqueue_calls = diag_log.enqueue_calls;
    enqueue_us = y2kbox_diag_clock_ticks_to_ns(diag_log.enqueue_ticks) / 1000u;
    enqueue_max_us =
        y2kbox_diag_clock_ticks_to_ns(diag_log.enqueue_max_ticks) / 1000u;
    bp_wait_us =
        y2kbox_diag_clock_ticks_to_ns(diag_log.backpressure_wait_ticks) / 1000u;
    writer_gzip_us =
        y2kbox_diag_clock_ticks_to_ns(diag_log.writer_gzip_ticks) / 1000u;
    qemu_mutex_unlock(&diag_log.lock);

    main_log_us = 0;
    for (i = 0; i < Y2KBOX_LOG_SEC__MAX; i++) {
        uint64_t ticks = qatomic_read(&diag_log.sec_ticks[i]);
        sec_us[i] = y2kbox_diag_clock_ticks_to_ns(ticks) / 1000u;
        sec_cnt[i] = qatomic_read(&diag_log.sec_count[i]);
        main_log_us += sec_us[i];
    }
    /* Ensure main_log_us never under-reports enqueue time for untimed paths. */
    if (enqueue_us > main_log_us) {
        main_log_us = enqueue_us;
    }

    snap_full = qatomic_read(&diag_log.snap_kind_count[Y2KBOX_SNAP_FULL]);
    snap_delta = qatomic_read(&diag_log.snap_kind_count[Y2KBOX_SNAP_DELTA]);
    snap_unchanged =
        qatomic_read(&diag_log.snap_kind_count[Y2KBOX_SNAP_UNCHANGED]);
    vcpu_samples = qatomic_read(&diag_log.vcpu_prof_samples);
    vcpu_suspend_us = qatomic_read(&diag_log.vcpu_prof_suspend_ns) / 1000u;
    perf_calls = qatomic_read(&diag_log.perf_stats_calls);
    perf_est_us = qatomic_read(&diag_log.perf_stats_est_ns) / 1000u;
    perf_used_tsc = qatomic_read(&diag_log.perf_stats_used_tsc);
    bql_rel = qatomic_read(&diag_log.bql_release_active);
    lockless_syncs = qatomic_read(&diag_log.lockless_sync_count);

    wall_s = (double)wall_us / 1000000.0;
    rate_mb_s = ((double)uncomp_bytes / (1024.0 * 1024.0)) / wall_s;
    main_pct = 100.0 * (double)main_log_us / (double)wall_us;
    vcpu_pct = 100.0 * (double)vcpu_suspend_us / (double)wall_us;
    perf_pct = 100.0 * (double)perf_est_us / (double)wall_us;

    y2kbox_diag_log_printf_guaranteed(
        "Y2KBOX-LOG-OVERHEAD capture_wall_ms=%" PRId64
        " records=%" PRIu64 " uncompressed_bytes=%" PRIu64
        " rate_mb_s=%.2f dropped_records=%" PRIu64
        " dropped_bytes=%" PRIu64 " chunks_flushed=%" PRIu64
        " max_queued_chunks=%" PRIu64 " backpressure_wait_us=%" PRIu64
        " clock=%s\n",
        wall_us / 1000, records, uncomp_bytes, rate_mb_s,
        dropped_rec, dropped_bytes, chunks_flushed, max_queued,
        bp_wait_us, qatomic_read(&diag_clock_use_tsc) ? "tsc" : "monotonic");

    y2kbox_diag_log_printf_guaranteed(
        "Y2KBOX-LOG-OVERHEAD-BREAKDOWN state_snapshot_us=%" PRIu64
        "(n=%" PRIu64 " full=%" PRIu64 " delta=%" PRIu64 " unchanged=%" PRIu64 ")"
        " draw_trace_us=%" PRIu64 "(n=%" PRIu64 ")"
        " geometry_us=%" PRIu64 "(n=%" PRIu64 ")"
        " fifo_trace_us=%" PRIu64 "(n=%" PRIu64 ")"
        " other_trace_us=%" PRIu64 "(n=%" PRIu64 ")"
        " enqueue_us=%" PRIu64 "(calls=%" PRIu64 " max_us=%" PRIu64 ")"
        " writer_gzip_bg_us=%" PRIu64 "\n",
        sec_us[Y2KBOX_LOG_SEC_STATE_SNAPSHOT],
        sec_cnt[Y2KBOX_LOG_SEC_STATE_SNAPSHOT],
        snap_full, snap_delta, snap_unchanged,
        sec_us[Y2KBOX_LOG_SEC_DRAW], sec_cnt[Y2KBOX_LOG_SEC_DRAW],
        sec_us[Y2KBOX_LOG_SEC_GEOMETRY], sec_cnt[Y2KBOX_LOG_SEC_GEOMETRY],
        sec_us[Y2KBOX_LOG_SEC_FIFO], sec_cnt[Y2KBOX_LOG_SEC_FIFO],
        sec_us[Y2KBOX_LOG_SEC_OTHER], sec_cnt[Y2KBOX_LOG_SEC_OTHER],
        enqueue_us, enqueue_calls, enqueue_max_us, writer_gzip_us);

    y2kbox_diag_log_printf_guaranteed(
        "Y2KBOX-LOG-OVERHEAD-IMPACT main_thread_log_us=%" PRIu64 "(%.2f%%)"
        " vcpu_prof_suspend_us=%" PRIu64 "(%.2f%% samples=%" PRIu64 ")"
        " perf_stats_est_us=%" PRIu64 "(%.2f%% calls=%" PRIu64 " clock=%s)"
        " bql_release_active=%u lockless_syncs=%" PRIu64 "\n",
        main_log_us, main_pct,
        vcpu_suspend_us, vcpu_pct, vcpu_samples,
        perf_est_us, perf_pct, perf_calls,
        perf_used_tsc ? "tsc" : "monotonic",
        bql_rel ? 1u : 0u, lockless_syncs);
}

void y2kbox_diag_log_finish(void)
{
    if (!diag_log.sync_init || !y2kbox_diag_log_is_active()) {
        return;
    }

    diag_log_emit_overhead_report();

    qemu_mutex_lock(&diag_log.lock);
    qatomic_store_release(&y2kbox_diag_log_enabled, false);
    if (diag_log.current != NULL && diag_log.current->used > 0) {
        Y2KBoxLogChunk *tail = diag_log.current;
        diag_log.current = NULL;
        diag_log_push_ready_locked(&diag_log, tail);
    }
    diag_log.closing = true;
    qemu_cond_signal(&diag_log.ready_cond);
    qemu_cond_broadcast(&diag_log.free_cond);
    qemu_mutex_unlock(&diag_log.lock);
}
