/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * High-performance asynchronous buffered streaming gzip logger and
 * capture-overhead reporter for Y2KBox unified diagnostic captures.
 */

#ifndef QEMU_Y2KBOX_DIAG_LOG_H
#define QEMU_Y2KBOX_DIAG_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum Y2KBoxLogSection {
    Y2KBOX_LOG_SEC_STATE_SNAPSHOT = 0,
    Y2KBOX_LOG_SEC_DRAW,
    Y2KBOX_LOG_SEC_GEOMETRY,
    Y2KBOX_LOG_SEC_FIFO,
    Y2KBOX_LOG_SEC_OTHER,
    Y2KBOX_LOG_SEC__MAX
} Y2KBoxLogSection;

typedef enum Y2KBoxSnapshotKind {
    Y2KBOX_SNAP_FULL = 0,
    Y2KBOX_SNAP_DELTA = 1,
    Y2KBOX_SNAP_UNCHANGED = 2,
} Y2KBoxSnapshotKind;

/* Fast read-only active flag checked inline on hot paths. */
extern bool y2kbox_diag_log_enabled;

static inline bool y2kbox_diag_log_is_active(void)
{
    return __atomic_load_n(&y2kbox_diag_log_enabled, __ATOMIC_RELAXED);
}

/* Calibrated low-overhead monotonic clock (Invariant TSC on x86-64, fallback to glib). */
void y2kbox_diag_clock_ensure_init(void);
bool y2kbox_diag_clock_uses_tsc(void);
uint64_t y2kbox_diag_clock_now(void);
uint64_t y2kbox_diag_clock_ticks_to_ns(uint64_t ticks);
uint64_t y2kbox_diag_clock_ns_to_ticks(uint64_t ns);

/* Async streaming gzip capture lifecycle. */
bool y2kbox_diag_log_start(const char *gz_filename);
void y2kbox_diag_log_finish(void);
void y2kbox_diag_log_wait_idle(void);
bool y2kbox_diag_log_append_file(const char *path, const char *section_header);

/* Core write / formatting entry points. */
void y2kbox_diag_log_write(const char *data, size_t len, bool guaranteed);
void y2kbox_diag_log_printf(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
void y2kbox_diag_log_printf_guaranteed(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
void y2kbox_diag_log_vprintf_line(bool guaranteed, const char *prefix,
                                  const char *fmt, va_list ap);

/* Overhead accounting hooks (low-overhead, reported at capture end). */
static inline uint64_t y2kbox_diag_log_timer_begin(void)
{
    return y2kbox_diag_log_is_active() ? y2kbox_diag_clock_now() : 0;
}

void y2kbox_diag_log_timer_end(Y2KBoxLogSection sec, uint64_t start_ticks);
void y2kbox_diag_log_note_snapshot_kind(Y2KBoxSnapshotKind kind);
void y2kbox_diag_log_note_vcpu_prof(uint64_t samples, uint64_t suspend_ns);
void y2kbox_diag_log_note_perf_stats(uint64_t calls, uint64_t est_ns,
                                    bool used_tsc);
void y2kbox_diag_log_note_bql_release(bool active);
void y2kbox_diag_log_note_lockless_sync(void);

/*
 * Fast stack-buffered record builder that avoids repeated stdio/vsnprintf
 * overhead on hot per-draw and per-FIFO trace paths.
 */
typedef struct Y2KBoxLogBuf {
    char *buf;
    size_t len;
    size_t cap;
    bool guaranteed;
} Y2KBoxLogBuf;

static inline void y2k_lb_init(Y2KBoxLogBuf *lb, char *buf, size_t cap,
                               bool guaranteed)
{
    lb->buf = buf;
    lb->len = 0;
    lb->cap = cap;
    lb->guaranteed = guaranteed;
}

static inline void y2k_lb_flush(Y2KBoxLogBuf *lb)
{
    if (lb->len > 0) {
        y2kbox_diag_log_write(lb->buf, lb->len, lb->guaranteed);
        lb->len = 0;
    }
}

static inline void y2k_lb_reserve(Y2KBoxLogBuf *lb, size_t need)
{
    if (lb->len + need > lb->cap) {
        y2k_lb_flush(lb);
    }
}

static inline void y2k_lb_ch(Y2KBoxLogBuf *lb, char c)
{
    y2k_lb_reserve(lb, 1);
    lb->buf[lb->len++] = c;
}

static inline void y2k_lb_bytes(Y2KBoxLogBuf *lb, const char *s, size_t n)
{
    if (n == 0) {
        return;
    }
    if (n >= lb->cap) {
        y2k_lb_flush(lb);
        y2kbox_diag_log_write(s, n, lb->guaranteed);
        return;
    }
    y2k_lb_reserve(lb, n);
    memcpy(lb->buf + lb->len, s, n);
    lb->len += n;
}

static inline void y2k_lb_str(Y2KBoxLogBuf *lb, const char *s)
{
    if (s != NULL) {
        y2k_lb_bytes(lb, s, strlen(s));
    }
}

#define y2k_lb_lit(lb, literal) \
    y2k_lb_bytes((lb), (literal), sizeof(literal) - 1u)

static inline void y2k_lb_u64(Y2KBoxLogBuf *lb, uint64_t v)
{
    char tmp[24];
    size_t n = 0;

    if (v == 0) {
        y2k_lb_ch(lb, '0');
        return;
    }
    while (v != 0) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    y2k_lb_reserve(lb, n);
    while (n > 0) {
        lb->buf[lb->len++] = tmp[--n];
    }
}

static inline void y2k_lb_u32(Y2KBoxLogBuf *lb, uint32_t v)
{
    y2k_lb_u64(lb, (uint64_t)v);
}

static inline void y2k_lb_i32(Y2KBoxLogBuf *lb, int32_t v)
{
    if (v < 0) {
        y2k_lb_ch(lb, '-');
        y2k_lb_u64(lb, (uint64_t)(-(int64_t)v));
    } else {
        y2k_lb_u64(lb, (uint64_t)v);
    }
}

static inline void y2k_lb_hex8(Y2KBoxLogBuf *lb, uint32_t v)
{
    static const char hex[17] = "0123456789abcdef";
    char *dst;

    y2k_lb_reserve(lb, 8);
    dst = lb->buf + lb->len;
    dst[0] = hex[(v >> 28) & 0xfu];
    dst[1] = hex[(v >> 24) & 0xfu];
    dst[2] = hex[(v >> 20) & 0xfu];
    dst[3] = hex[(v >> 16) & 0xfu];
    dst[4] = hex[(v >> 12) & 0xfu];
    dst[5] = hex[(v >> 8) & 0xfu];
    dst[6] = hex[(v >> 4) & 0xfu];
    dst[7] = hex[v & 0xfu];
    lb->len += 8;
}

static inline void y2k_lb_hex16(Y2KBoxLogBuf *lb, uint64_t v)
{
    y2k_lb_hex8(lb, (uint32_t)(v >> 32));
    y2k_lb_hex8(lb, (uint32_t)v);
}

void y2k_lb_printf(Y2KBoxLogBuf *lb, const char *fmt, ...) G_GNUC_PRINTF(2, 3);

typedef enum Y2KBoxD3D9SpotFixMode {
    Y2KBOX_D3D9_SPOT_FIX_DEFAULT = 0,
    Y2KBOX_D3D9_SPOT_FIX_THETA0_ALL = 1,
    Y2KBOX_D3D9_SPOT_FIX_HEMISPHERE = 2,
    Y2KBOX_D3D9_SPOT_FIX_AS_POINT = 3,
    Y2KBOX_D3D9_SPOT_FIX_CLAMP_DIFFUSE = 4,
    Y2KBOX_D3D9_SPOT_FIX_HALF_INTENSITY = 5,
    Y2KBOX_D3D9_SPOT_FIX_THETA0_DEGEN_ONLY = 6,
    Y2KBOX_D3D9_SPOT_FIX_SOFTWARE_VP = 7,
} Y2KBoxD3D9SpotFixMode;

void y2kbox_set_d3d9_spot_fix(int mode);
int y2kbox_get_d3d9_spot_fix(void);

#ifdef __cplusplus
}
#endif

#endif /* QEMU_Y2KBOX_DIAG_LOG_H */
