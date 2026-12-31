/*
 * VMware SVGA II BQL / device_lock coordination and lockless SYNC teardown gate.
 *
 * Lock hierarchy (strictly enforced to prevent deadlock):
 *   ALWAYS:  BQL -> device_lock
 *   NEVER:   acquire BQL while holding device_lock.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DISPLAY_VMSVGA_BQL_SYNC_H
#define HW_DISPLAY_VMSVGA_BQL_SYNC_H

#include <stdbool.h>
#include <stdint.h>

typedef struct VmsvgaBqlSyncOps {
    bool (*is_bql_locked)(void *opaque);
    void (*bql_lock_fn)(void *opaque);
    void (*bql_unlock)(void *opaque);
    void (*device_lock)(void *opaque);
    void (*device_unlock)(void *opaque);
    bool (*load_acq_bql_released)(void *opaque);
    void (*store_rel_bql_released)(void *opaque, bool released);
    bool (*load_device_lock_owned)(void *opaque);
    void (*store_device_lock_owned)(void *opaque, bool owned);
    uint32_t (*load_io_waiters)(void *opaque);
    void (*inc_io_waiters)(void *opaque);
    void (*dec_io_waiters)(void *opaque);
    bool (*load_acq_sync_fast_closed)(void *opaque);
    void (*store_rel_sync_fast_closed)(void *opaque, bool closed);
    uint32_t (*inc_lockless_sync_inflight)(void *opaque);
    uint32_t (*dec_lockless_sync_inflight)(void *opaque);
    uint32_t (*load_acq_lockless_sync_inflight)(void *opaque);
    void (*memory_barrier)(void *opaque);
    void (*cpu_relax_fn)(void *opaque);
    void (*notify_bql_released)(void *opaque);
    void (*wait_bql_released)(void *opaque);
    bool (*save_and_clear_engaged_in_io)(void *opaque);
    void (*restore_engaged_in_io)(void *opaque, bool saved);
} VmsvgaBqlSyncOps;

/*
 * Acquire device_lock while already holding BQL.
 * If the main thread currently holds device_lock without BQL, bump io_waiters
 * so the FIFO loop yields at the next command boundary.
 */
static inline void vmsvga_bql_io_lock_with_ops(
    const VmsvgaBqlSyncOps *ops, void *opaque)
{
    if (ops->load_acq_bql_released(opaque)) {
        ops->inc_io_waiters(opaque);
        ops->device_lock(opaque);
        ops->dec_io_waiters(opaque);
    } else {
        ops->device_lock(opaque);
    }
    ops->store_device_lock_owned(opaque, true);
}

static inline void vmsvga_bql_io_unlock_with_ops(
    const VmsvgaBqlSyncOps *ops, void *opaque)
{
    ops->store_device_lock_owned(opaque, false);
    ops->device_unlock(opaque);
}

/*
 * Attempt to transition from holding BQL to holding device_lock without BQL.
 * Preserves BQL -> device_lock ordering by acquiring device_lock BEFORE calling
 * bql_unlock(). Saves and clears the device re-entrancy guard while BQL is
 * still held so concurrent vCPU PIO accesses serialize on device_lock instead
 * of failing with MEMTX_ACCESS_ERROR.
 */
static inline bool vmsvga_bql_release_try_begin_with_ops(
    const VmsvgaBqlSyncOps *ops, void *opaque,
    bool eligible, bool *saved_engaged_out)
{
    if (!eligible || !ops->is_bql_locked(opaque) ||
        ops->load_device_lock_owned(opaque) ||
        ops->load_io_waiters(opaque) != 0 ||
        ops->load_acq_sync_fast_closed(opaque)) {
        return false;
    }

    ops->device_lock(opaque);
    ops->store_device_lock_owned(opaque, true);
    if (saved_engaged_out != NULL) {
        *saved_engaged_out = ops->save_and_clear_engaged_in_io(opaque);
    }
    ops->store_rel_bql_released(opaque, true);
    ops->bql_unlock(opaque);
    return true;
}

/*
 * End a BQL-released section.
 * Preserves BQL -> device_lock ordering by releasing device_lock BEFORE calling
 * bql_lock(), then restores the device re-entrancy guard under BQL.
 */
static inline void vmsvga_bql_release_finish_with_ops(
    const VmsvgaBqlSyncOps *ops, void *opaque, bool saved_engaged)
{
    ops->store_device_lock_owned(opaque, false);
    ops->store_rel_bql_released(opaque, false);
    ops->device_unlock(opaque);
    if (ops->notify_bql_released != NULL) {
        ops->notify_bql_released(opaque);
    }
    ops->bql_lock_fn(opaque);
    ops->restore_engaged_in_io(opaque, saved_engaged);
}

/*
 * Enter the lockless SVGA_REG_SYNC fast-path safely against concurrent device
 * teardown (pci_vmsvga_uninit deleting fifo_bh).
 *
 * Dekker protocol with vmsvga_bql_teardown_close_with_ops():
 *   Reader (vCPU):   inc(inflight); mb(); check(!closed && bql_released)
 *   Teardown (main): store(closed=true); mb(); wait(inflight == 0)
 *
 * If this returns true, the caller MUST call vmsvga_bql_lockless_sync_leave_with_ops()
 * after scheduling fifo_bh.
 */
static inline bool vmsvga_bql_lockless_sync_try_enter_with_ops(
    const VmsvgaBqlSyncOps *ops, void *opaque)
{
    if (ops->load_acq_sync_fast_closed(opaque) ||
        !ops->load_acq_bql_released(opaque)) {
        return false;
    }

    ops->inc_lockless_sync_inflight(opaque);
    ops->memory_barrier(opaque);

    if (ops->load_acq_sync_fast_closed(opaque) ||
        !ops->load_acq_bql_released(opaque)) {
        ops->dec_lockless_sync_inflight(opaque);
        return false;
    }
    return true;
}

static inline void vmsvga_bql_lockless_sync_leave_with_ops(
    const VmsvgaBqlSyncOps *ops, void *opaque)
{
    ops->dec_lockless_sync_inflight(opaque);
}

/*
 * Wait (without holding BQL or bumping io_waiters) until the active
 * BQL-released FIFO pass finishes or teardown closes the fast-path.
 *
 * Reuses the lockless_sync_inflight Dekker gate so teardown cannot destroy
 * the waiter's condition variable or mutex while a vCPU is waiting.
 * Returns true if the caller entered the gate and waited.
 */
static inline bool vmsvga_bql_wait_released_with_ops(
    const VmsvgaBqlSyncOps *ops, void *opaque)
{
    if (ops->wait_bql_released == NULL) {
        return false;
    }
    if (!vmsvga_bql_lockless_sync_try_enter_with_ops(ops, opaque)) {
        return false;
    }
    ops->wait_bql_released(opaque);
    vmsvga_bql_lockless_sync_leave_with_ops(ops, opaque);
    return true;
}

/*
 * Permanently close the lockless SVGA_REG_SYNC fast-path and BQL-release path
 * during device unrealize/teardown (called under BQL).
 *
 * Wakes any SVGA_REG_BUSY waiters, acquires and releases device_lock to ensure
 * no BQL-released worker is active, then waits for any in-flight lockless
 * callers (SYNC or busy-wait) to finish before fifo_bh, busy_wait_cond,
 * busy_wait_lock, and device_lock are destroyed.
 */
static inline void vmsvga_bql_teardown_close_with_ops(
    const VmsvgaBqlSyncOps *ops, void *opaque, bool lock_initialized)
{
    ops->store_rel_sync_fast_closed(opaque, true);
    ops->memory_barrier(opaque);

    if (lock_initialized && ops->notify_bql_released != NULL) {
        ops->notify_bql_released(opaque);
    }

    if (lock_initialized) {
        vmsvga_bql_io_lock_with_ops(ops, opaque);
        vmsvga_bql_io_unlock_with_ops(ops, opaque);
    }

    while (ops->load_acq_lockless_sync_inflight(opaque) != 0) {
        ops->cpu_relax_fn(opaque);
    }
}

#endif /* HW_DISPLAY_VMSVGA_BQL_SYNC_H */
