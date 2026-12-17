/*
 * VMware SVGA II FIFO busy/sync/BH wakeup state-machine helpers.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DISPLAY_VMSVGA_FIFO_SYNC_H
#define HW_DISPLAY_VMSVGA_FIFO_SYNC_H

#include <stdbool.h>

typedef struct VmsvgaFifoSyncOps {
    bool (*is_pending)(void *opaque);
    void (*set_busy)(void *opaque, bool busy);
    void (*set_sync)(void *opaque, bool sync);
    void (*memory_barrier)(void *opaque);
    void (*schedule_bh)(void *opaque);
} VmsvgaFifoSyncOps;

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
