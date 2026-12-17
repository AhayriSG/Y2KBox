/*
 * VMware SVGA II FIFO ring-buffer and busy/sync/BH wakeup state-machine helpers.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DISPLAY_VMSVGA_FIFO_SYNC_H
#define HW_DISPLAY_VMSVGA_FIFO_SYNC_H

#include <stdbool.h>
#include <stdint.h>

#define VMSVGA_FIFO_MIN_HEADER_BYTES (4u * (uint32_t)sizeof(uint32_t))
#define VMSVGA_FIFO_MIN_RING_BYTES   (10u * 1024u)

typedef struct VmsvgaFifoSyncOps {
    bool (*is_pending)(void *opaque);
    void (*set_busy)(void *opaque, bool busy);
    void (*set_sync)(void *opaque, bool sync);
    void (*memory_barrier)(void *opaque);
    void (*schedule_bh)(void *opaque);
} VmsvgaFifoSyncOps;

/*
 * Validate guest-configured SVGA FIFO ring geometry and read/write pointers.
 */
static inline bool vmsvga_fifo_ring_validate(
    uint32_t min, uint32_t max, uint32_t next, uint32_t stop,
    uint32_t fifo_size)
{
    if ((min | max | next | stop) & 3u) {
        return false;
    }
    if (min < VMSVGA_FIFO_MIN_HEADER_BYTES || min >= max ||
        max > fifo_size || next < min || next >= max ||
        stop < min || stop >= max ||
        (max - min) < VMSVGA_FIFO_MIN_RING_BYTES) {
        return false;
    }
    return true;
}

/*
 * Return the number of pending 32-bit words between stop and next in a
 * validated FIFO ring, handling wraparound without signed overflow.
 * Returns 0 if empty or if ring geometry/pointers are malformed.
 */
static inline uint32_t vmsvga_fifo_ring_word_count(
    uint32_t min, uint32_t max, uint32_t next, uint32_t stop,
    uint32_t fifo_size)
{
    uint32_t bytes;

    if (next == stop) {
        return 0;
    }
    if (!vmsvga_fifo_ring_validate(min, max, next, stop, fifo_size)) {
        return 0;
    }
    if (next >= stop) {
        bytes = next - stop;
    } else {
        bytes = (max - stop) + (next - min);
    }
    return bytes / (uint32_t)sizeof(uint32_t);
}

/*
 * Advance a validated byte offset inside [min, max) by `bytes`, wrapping at
 * `max` back to `min`. Caller guarantees bytes <= (max - min).
 */
static inline uint32_t vmsvga_fifo_ring_advance_bytes(
    uint32_t min, uint32_t max, uint32_t pos, uint32_t bytes)
{
    uint32_t span = max - min;
    uint32_t rel;

    if (span == 0) {
        return min;
    }
    rel = (pos - min) + (bytes % span);
    if (rel >= span) {
        rel -= span;
    }
    return min + rel;
}

/*
 * Check whether SVGA_FIFO_NEXT_CMD is valid to copy into SVGA_FIFO_STOP
 * when discarding pending FIFO commands on disable/reset.
 */
static inline bool vmsvga_fifo_ring_can_discard(
    uint32_t min, uint32_t max, uint32_t next, uint32_t fifo_size)
{
    return ((min | max | next) & 3u) == 0 &&
           min >= VMSVGA_FIFO_MIN_HEADER_BYTES &&
           min < max && max <= fifo_size &&
           next >= min && next < max;
}

/*
 * Determine whether a non-empty live FIFO pass stalled without forward
 * progress. Using an explicit completed-command count prevents a false stall
 * when a pass wraps around the entire FIFO ring and lands back on initial_stop.
 */
static inline bool vmsvga_fifo_pass_is_stalled(
    bool explicit_stall, uint32_t cmds_completed)
{
    return explicit_stall || cmds_completed == 0;
}

/*
 * Finalize a live SVGA FIFO drain pass (both empty and non-empty passes).
 *
 * Invariant:
 *   When live FIFO commands remain pending and the consumer is neither stalled
 *   on a rewound/incomplete command nor blocked behind a yielded command
 *   buffer, SVGA_FIFO_BUSY == 1 must always be paired with s->sync == 1 and a
 *   scheduled fifo_bh. Leaving SVGA_FIFO_BUSY == 1 with s->sync == 0 and no
 *   scheduled BH suppresses guest SVGA_REG_SYNC writes while starving FIFO
 *   draining down to the periodic display-refresh timer.
 *
 *   When clearing SVGA_FIFO_BUSY back to 0 on an apparently empty FIFO, a full
 *   memory barrier separates storing SVGA_FIFO_BUSY = 0 from re-checking
 *   SVGA_FIFO_NEXT_CMD != SVGA_FIFO_STOP (Dekker protocol). Any concurrent
 *   vCPU write that observed SVGA_FIFO_BUSY == 1 and skipped SVGA_REG_SYNC is
 *   observed by the post-barrier check and immediately re-arms BUSY, sync, and
 *   fifo_bh.
 *
 * Returns true if fifo_bh was scheduled to continue draining pending work.
 */
static inline bool vmsvga_fifo_finish_live_pass(
    const VmsvgaFifoSyncOps *ops, void *opaque,
    bool fifo_stalled, bool cb_yield_waiting)
{
    if (ops->is_pending(opaque)) {
        ops->set_busy(opaque, true);
        if (!fifo_stalled && !cb_yield_waiting) {
            ops->set_sync(opaque, true);
            ops->schedule_bh(opaque);
            return true;
        }
        return false;
    }

    ops->set_sync(opaque, false);
    ops->set_busy(opaque, false);
    ops->memory_barrier(opaque);
    if (ops->is_pending(opaque)) {
        ops->set_busy(opaque, true);
        ops->set_sync(opaque, true);
        ops->schedule_bh(opaque);
        return true;
    }

    return false;
}

/*
 * Handle a BQL-serialized SVGA_REG_SYNC write on an enabled, configured FIFO.
 * Returns true if fifo_bh was scheduled.
 */
static inline bool vmsvga_fifo_handle_sync_write(
    const VmsvgaFifoSyncOps *ops, void *opaque)
{
    if (ops->is_pending(opaque)) {
        ops->set_busy(opaque, true);
        ops->set_sync(opaque, true);
        ops->schedule_bh(opaque);
        return true;
    }

    ops->set_sync(opaque, false);
    ops->set_busy(opaque, false);
    ops->memory_barrier(opaque);
    if (ops->is_pending(opaque)) {
        ops->set_busy(opaque, true);
        ops->set_sync(opaque, true);
        ops->schedule_bh(opaque);
        return true;
    }

    return false;
}

#endif /* HW_DISPLAY_VMSVGA_FIFO_SYNC_H */
