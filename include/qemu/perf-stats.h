/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QEMU_PERF_STATS_H
#define QEMU_PERF_STATS_H

#include <stdint.h>

/*
 * Opt-in, low-volume timing for the Y2KBox scene-stall investigation.
 * The counters are inert unless the VMVGA diagnostic capture is active.
 * Timings use the host monotonic clock and are aggregated across threads.
 */
typedef enum QemuPerfStat {
    QEMU_PERF_CPU_EXEC,
    QEMU_PERF_CPU_EXEC_GAP,
    QEMU_PERF_TB_FLUSH,
    QEMU_PERF_TB_INVALIDATE_RANGE,
    QEMU_PERF_TLB_RESET_DIRTY,
    QEMU_PERF_VMVGA_FIFO,
    QEMU_PERF_VMVGA_COMMAND_DISPATCH,
    QEMU_PERF_GART_MAP_RESOLVE,
    QEMU_PERF_GART_MAP_ALIAS,
    QEMU_PERF_GART_MAP_COMMIT,
    QEMU_PERF_GART_UNMAP_ALIAS,
    QEMU_PERF_GART_UNMAP_COMMIT,
    QEMU_PERF_MEMORY_TXN_COALESCED_FLUSH,
    QEMU_PERF_MEMORY_TXN_FLATVIEWS_RESET,
    QEMU_PERF_MEMORY_TXN_LISTENER_BEGIN,
    QEMU_PERF_MEMORY_TXN_ADDRESS_SPACE_FLATVIEW,
    QEMU_PERF_MEMORY_TXN_IOEVENTFD_UPDATE,
    QEMU_PERF_MEMORY_TXN_LISTENER_COMMIT,
    QEMU_PERF_TOPOLOGY_TOTAL,
    QEMU_PERF_TOPOLOGY_RENDER,
    QEMU_PERF_TOPOLOGY_SIMPLIFY,
    QEMU_PERF_TOPOLOGY_DISPATCH_BUILD,
    QEMU_PERF_TOPOLOGY_DISPATCH_COMPACT,
    QEMU_PERF_TOPOLOGY_FLAT_RANGES,
    QEMU_PERF_TOPOLOGY_SIMPLIFIED_RANGES,
    QEMU_PERF_TOPOLOGY_ROOTS,
    QEMU_PERF_FLATVIEW_INSERT,
    QEMU_PERF_FLATVIEW_RANGE_REALLOC,
    QEMU_PERF_FLATVIEW_SCAN,
    QEMU_PERF_FLATVIEW_MEMMOVE,
    QEMU_PERF_FLATVIEW_REF,
    QEMU_PERF_FLATVIEW_SIZE,
    QEMU_PERF_FLATVIEW_SIMPLIFIED_SIZE,
    QEMU_PERF_FLATVIEW_SEARCH,
    QEMU_PERF_FLATVIEW_MERGE,
    QEMU_PERF_FLATVIEW_BATCH_RANGES,
    QEMU_PERF_FLATVIEW_TREE_INSERT,
    QEMU_PERF_FLATVIEW_TREE_FLATTEN,
    QEMU_PERF_VMVGA_DISPLAY_UPDATE,
    QEMU_PERF_VMVGA_DISPLAY_FIFO,
    QEMU_PERF_VMVGA_DISPLAY_QUERIES,
    QEMU_PERF_VMVGA_DISPLAY_DEFERRED_FLUSH,
    QEMU_PERF_VMVGA_DISPLAY_SCAN_PREP,
    QEMU_PERF_VMVGA_DISPLAY_DIRTY_SCAN,
    QEMU_PERF_VMVGA_DISPLAY_FRONTEND,
    QEMU_PERF_VMVGA_DISPLAY_LEGACY_PRESENT,
    QEMU_PERF_VMVGA_DISPLAY_SCREEN_TARGET,
    QEMU_PERF_VMVGA_CLEAR_ACCEL,
    QEMU_PERF_VMVGA_CLEAR_FALLBACK,
    QEMU_PERF_VMVGA_CLEAR_NOTE,
    QEMU_PERF_VMVGA_SCREEN_TARGET_RETIRE,
    QEMU_PERF_VMVGA_SCREEN_TARGET_FLUSH_MODE,
    QEMU_PERF_VMVGA_SCREEN_TARGET_QUIESCE,
    QEMU_PERF_VMVGA_SCREEN_TARGET_ASYNC_POLL,
    QEMU_PERF_VMVGA_CLEAR_MATERIALIZE,
    QEMU_PERF_VMVGA_CLEAR_SHADOW,
    QEMU_PERF_VMVGA_CLEAR_BACKEND,
    QEMU_PERF_VMVGA_CLEAR_CPU_SYNC,
    QEMU_PERF_VMVGA_SCREEN_TARGET_ASYNC_SUBMIT,
    QEMU_PERF_VMVGA_SCREEN_TARGET_SYNC_READBACK,
    QEMU_PERF_VMVGA_SCREEN_TARGET_PRESENT,
    QEMU_PERF_VMVGA_CLEAR_SHADOW_COLOR,
    QEMU_PERF_VMVGA_CLEAR_SHADOW_DEPTH,
    QEMU_PERF_VMVGA_CLEAR_DEPTH_ONLY_PIXELS,
    QEMU_PERF_VMVGA_CLEAR_STENCIL_ONLY_PIXELS,
    QEMU_PERF_VMVGA_CLEAR_DEPTH_STENCIL_PIXELS,
    QEMU_PERF_DXVK_READBACK_FULL_SURFACE,
    QEMU_PERF_DXVK_READBACK_STRETCH_RECT,
    QEMU_PERF_DXVK_READBACK_GET_RENDER_TARGET_DATA,
    QEMU_PERF_DXVK_READBACK_LOCK_COPY,
    QEMU_PERF_DXVK_FULL_LOCK,
    QEMU_PERF_DXVK_FULL_COPY,
    QEMU_PERF_DXVK_FULL_UNLOCK,
    QEMU_PERF_DXVK_TRACE_LOCK,
    QEMU_PERF_DXVK_TRACE_COPY,
    QEMU_PERF_DXVK_TRACE_UNLOCK,
    QEMU_PERF_DXVK_TRACE_CREATE_RENDER_TARGET,
    QEMU_PERF_DXVK_TRACE_CREATE_STAGING,
    QEMU_PERF_DXVK_TRACE_STRETCH_RECT,
    QEMU_PERF_DXVK_TRACE_GET_RENDER_TARGET_DATA,
    QEMU_PERF_DXVK_TRACE_HASH,
    QEMU_PERF_DXVK_TRACE_RELEASE,
    QEMU_PERF_VMVGA_PRESENT_COPY,
    QEMU_PERF_VMVGA_PRESENT_CONVERT,
    QEMU_PERF_VMVGA_PRESENT_SOURCE_FORMAT,
    QEMU_PERF_VMVGA_CLEAR_DEPTH_FORMAT,
    QEMU_PERF_DXVK_READBACK_TRACE_BAND,
    QEMU_PERF_DXVK_READBACK_SECONDARY_COPY,
    QEMU_PERF_VMVGA_D3D9_DRAW_HANDLER,
    QEMU_PERF_VMVGA_D3D9_DRAW_VALIDATE,
    QEMU_PERF_VMVGA_D3D9_DRAW_PREPARE,
    QEMU_PERF_VMVGA_D3D9_DRAW_NOTE,
    QEMU_PERF_VMVGA_D3D9_DRAW_TRACE,
    QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_TOTAL,
    QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_END_SCENE,
    QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_RESET_STATE,
    QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_STATE,
    QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_TRACE,
    QEMU_PERF_VMVGA_D3D9_DRAW_TOTAL,
    QEMU_PERF_VMVGA_D3D9_DRAW_LAYOUT,
    QEMU_PERF_VMVGA_D3D9_DRAW_STATE,
    QEMU_PERF_VMVGA_D3D9_DRAW_RESOURCE,
    QEMU_PERF_VMVGA_D3D9_DRAW_SUBMIT,
    QEMU_PERF_VMVGA_GB_UPDATE_PRESERVE,
    QEMU_PERF_VMVGA_GB_UPDATE_MOB_READ,
    QEMU_PERF_VMVGA_GB_UPDATE_NATIVE_UPLOAD,
    QEMU_PERF_VMVGA_GB_UPDATE_CB_REFRESH,
    QEMU_PERF_VMVGA_GB_UPDATE_TOTAL,
    QEMU_PERF_VMVGA_GB_UPDATE_LOOKUP,
    QEMU_PERF_VMVGA_GB_UPDATE_LAYOUT,
    QEMU_PERF_VMVGA_GB_UPDATE_BACKEND,
    QEMU_PERF_VMVGA_GB_UPDATE_SURFACE_CHANGED,
    QEMU_PERF_DXVK_SHADER_CREATE,
    QEMU_PERF_AUDIO_MIX_OUT,
    QEMU_PERF_AUDIO_MIX_OUT_GAP,
    QEMU_PERF_AUDIO_SDL_CALLBACK_OUT,
    QEMU_PERF_AUDIO_SDL_CALLBACK_GAP,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_LOCK,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_LOCK_VERTEX,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_LOCK_INDEX,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_LOCK_FULL_RANGE,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_LOCK_PARTIAL_RANGE,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_LOCK_DISCARD,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_LOCK_DISCARD_INVALIDATE,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_LOCK_NOOVERWRITE,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_LOCK_FLAGS_ZERO,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_LOCK_OVERLAP,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_INVALIDATE,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_LOCK_SIZE_LE_4K,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_LOCK_SIZE_LE_64K,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_LOCK_SIZE_LE_256K,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_LOCK_SIZE_GT_256K,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_COPY,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_UNLOCK,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_DEFERRED,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_FLUSH,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_DEFERRED_MERGE,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_FLUSH_DRAW,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_FLUSH_EVICT,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_FLUSH_REPLACE,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_FLUSH_UPDATES,
    QEMU_PERF_DXVK_UPLOAD_BUFFER_DISCARD_SUPERSEDE,
    QEMU_PERF_DXVK_UPLOAD_TEXTURE_LOCK,
    QEMU_PERF_DXVK_UPLOAD_TEXTURE_COPY,
    QEMU_PERF_DXVK_UPLOAD_TEXTURE_UNLOCK,
    QEMU_PERF_DXVK_UPLOAD_TEXTURE_UPDATE,
    QEMU_PERF_TCG_TB_GEN_CODE,
    QEMU_PERF_TCG_TB_EXEC_LOOPS,
    QEMU_PERF_TCG_CPU_EXCEPTION,
    QEMU_PERF_TCG_CPU_INTERRUPT,
    QEMU_PERF_TCG_TLB_FILL,
    QEMU_PERF_TCG_MMIO_BQL_WAIT,
    QEMU_PERF_TCG_PIO_IN,
    QEMU_PERF_TCG_PIO_OUT,
    QEMU_PERF_TCG_TB_EXIT_CROSS_PAGE,
    QEMU_PERF_TCG_TB_EXIT_REQUESTED,
    QEMU_PERF_TCG_TB_EXIT_UNLINKED,
    QEMU_PERF_TCG_LONGJMP,
    QEMU_PERF_TCG_TB_INV_FAST_REJECT,
    QEMU_PERF_TCG_TB_INV_FAST_LOCK,
    QEMU_PERF_TCG_TB_INV_FAST_HIT,
    QEMU_PERF_TCG_SMC_SELF_MOD,
    QEMU_PERF_STAT__MAX
} QemuPerfStat;

extern bool qemu_perf_stats_enabled_flag;

static inline bool qemu_perf_stats_is_enabled(void)
{
    return __atomic_load_n(&qemu_perf_stats_enabled_flag, __ATOMIC_RELAXED);
}

void qemu_perf_stats_start(void);
void qemu_perf_stats_stop(void);
uint64_t qemu_perf_stats_begin_slow(QemuPerfStat stat);
void qemu_perf_stats_end_slow(QemuPerfStat stat, uint64_t start_ticks);
void qemu_perf_stats_pio_end_slow(uint32_t port, bool is_write,
                                  uint64_t start_ticks);
void qemu_perf_stats_mark_slow(QemuPerfStat stat);
void qemu_perf_stats_add_work_slow(QemuPerfStat stat, uint64_t amount);
void qemu_perf_stats_record_work_slow(QemuPerfStat stat, uint64_t amount);
void qemu_perf_stats_command_end_slow(uint32_t command_id,
                                      const char *command_name,
                                      uint64_t start_ticks);

static inline uint64_t qemu_perf_stats_begin(QemuPerfStat stat)
{
    if (!qemu_perf_stats_is_enabled()) {
        return 0;
    }
    return qemu_perf_stats_begin_slow(stat);
}

static inline void qemu_perf_stats_end(QemuPerfStat stat, uint64_t start_ticks)
{
    if (start_ticks == 0) {
        return;
    }
    qemu_perf_stats_end_slow(stat, start_ticks);
}

static inline void qemu_perf_stats_pio_end(uint32_t port, bool is_write,
                                           uint64_t start_ticks)
{
    if (start_ticks == 0) {
        return;
    }
    qemu_perf_stats_pio_end_slow(port, is_write, start_ticks);
}

static inline void qemu_perf_stats_mark(QemuPerfStat stat)
{
    if (!qemu_perf_stats_is_enabled()) {
        return;
    }
    qemu_perf_stats_mark_slow(stat);
}

static inline void qemu_perf_stats_add_work(QemuPerfStat stat, uint64_t amount)
{
    if (!qemu_perf_stats_is_enabled()) {
        return;
    }
    qemu_perf_stats_add_work_slow(stat, amount);
}

static inline void qemu_perf_stats_record_work(QemuPerfStat stat,
                                               uint64_t amount)
{
    if (!qemu_perf_stats_is_enabled()) {
        return;
    }
    qemu_perf_stats_record_work_slow(stat, amount);
}

static inline void qemu_perf_stats_command_end(uint32_t command_id,
                                               const char *command_name,
                                               uint64_t start_ticks)
{
    if (start_ticks == 0) {
        return;
    }
    qemu_perf_stats_command_end_slow(command_id, command_name, start_ticks);
}
uint64_t qemu_perf_stats_get_count(QemuPerfStat stat);
uint64_t qemu_perf_stats_get_work_units(QemuPerfStat stat);
void qemu_perf_stats_set_vcpu_profile_hooks(void (*on_start)(void),
                                            void (*on_stop)(void));

#endif
