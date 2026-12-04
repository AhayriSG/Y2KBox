/*
 * The per-CPU TranslationBlock jump cache.
 *
 *  Copyright (c) 2003 Fabrice Bellard
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef EXEC_TB_JMP_CACHE_H
#define EXEC_TB_JMP_CACHE_H

#include "qemu/rcu.h"
#include "exec/cpu-common.h"

#define TB_JMP_CACHE_BITS 15
#define TB_JMP_CACHE_SIZE (1 << TB_JMP_CACHE_BITS)
#define TB_JMP_CACHE_WAYS 2

#ifdef CONFIG_SOFTMMU
/*
 * Split the 15-bit jump-cache set index into 8 page-bucket bits
 * (256 buckets, 1 MiB stride on 4 KiB targets) and 7 intra-page set bits
 * (128 sets per page x 2 ways = 256 slots per page).  This restores 128
 * sets/page to avoid intra-page conflict misses on hot 4 KiB code pages while
 * doubling page buckets from 128 to 256 (65,536 total slots, exact fit in
 * uint16_t nonglobal_slots[]) and keeping the 8 KiB per-page scan slice.
 */
#define TB_JMP_ADDR_BITS 7
#define TB_JMP_PAGE_BITS (TB_JMP_CACHE_BITS - TB_JMP_ADDR_BITS)
#define TB_JMP_PAGE_SIZE (1 << TB_JMP_ADDR_BITS)
#define TB_JMP_ADDR_MASK (TB_JMP_PAGE_SIZE - 1)
#define TB_JMP_PAGE_MASK (TB_JMP_CACHE_SIZE - TB_JMP_PAGE_SIZE)
#define TB_JMP_CACHE_SLOTS (TB_JMP_CACHE_SIZE * TB_JMP_CACHE_WAYS)
#define TB_JMP_CACHE_NONGLOBAL_CAP TB_JMP_CACHE_SLOTS
#endif /* CONFIG_SOFTMMU */

/*
 * Invalidated in parallel; all accesses to 'tc_ptr' must be atomic.
 * A valid entry is written only by the owning CPU while concurrent
 * invalidators only clear 'tc_ptr' to NULL (and live entries are never
 * moved between ways), therefore the cached TB metadata fields
 * (pc, gen, cflags, cs_base, flags) and the cold side table
 * CPUJumpCache::tb[h][way] are always consistent whenever tc_ptr != NULL
 * and gen matches.
 *
 * Each entry is exactly 32 bytes and two ways form one 64-byte cache line
 * (CPUJumpCacheSet), so both ways are fetched in a single cache line and
 * probed with 64-bit packed comparisons on (gen, cflags) and (cs_base, flags).
 */
typedef struct CPUJumpCacheEntry {
    const void *tc_ptr;
    vaddr pc;
    uint32_t gen;
    uint32_t cflags;
    uint32_t cs_base;
    uint32_t flags;
} QEMU_ALIGNED(32) CPUJumpCacheEntry;

QEMU_BUILD_BUG_ON(sizeof(CPUJumpCacheEntry) != 32);
QEMU_BUILD_BUG_ON(offsetof(CPUJumpCacheEntry, cflags) !=
                  offsetof(CPUJumpCacheEntry, gen) + 4);
QEMU_BUILD_BUG_ON(offsetof(CPUJumpCacheEntry, flags) !=
                  offsetof(CPUJumpCacheEntry, cs_base) + 4);

typedef struct CPUJumpCacheSet {
    CPUJumpCacheEntry way[TB_JMP_CACHE_WAYS];
} QEMU_ALIGNED(64) CPUJumpCacheSet;

QEMU_BUILD_BUG_ON(sizeof(CPUJumpCacheSet) != 64);

typedef struct CPUJumpCache {
    /* Must be first for call_rcu(). */
    struct rcu_head rcu;
    uint32_t gen;
    CPUJumpCacheSet sets[TB_JMP_CACHE_SIZE] QEMU_ALIGNED(64);
    TranslationBlock *tb[TB_JMP_CACHE_SIZE][TB_JMP_CACHE_WAYS];
    uint8_t victim_bits[TB_JMP_CACHE_SIZE / 8];
#ifdef CONFIG_SOFTMMU
    /*
     * vCPU-private sparse tracking of non-global jump-cache slots so
     * tcg_flush_jmp_cache_nonglobal() (CR4.PGE MOV CR3) can clear only
     * non-global entries without bumping 'gen' or disarming the inline
     * jump-cache fast path for global kernel TBs.
     *
     * Concurrent tcg_flush_jmp_cache() calls only bump 'gen' and never touch
     * these fields; the owning vCPU lazily resets them whenever
     * nonglobal_gen != qatomic_read(&jc->gen).
     */
    uint32_t nonglobal_gen;
    uint32_t nonglobal_count;
    bool nonglobal_overflow;
    bool has_global;
    uint8_t nonglobal_bitmap[TB_JMP_CACHE_SLOTS / 8];
    uint16_t nonglobal_slots[TB_JMP_CACHE_NONGLOBAL_CAP];
#endif
} CPUJumpCache;

QEMU_BUILD_BUG_ON(offsetof(CPUJumpCache, sets) % 64 != 0);
#ifdef CONFIG_SOFTMMU
QEMU_BUILD_BUG_ON(TB_JMP_CACHE_WAYS != 2);
QEMU_BUILD_BUG_ON(TB_JMP_CACHE_SLOTS - 1 > UINT16_MAX);

static inline void tb_jmp_cache_reset_nonglobal(CPUJumpCache *jc, uint32_t gen)
{
    if (jc->nonglobal_overflow) {
        memset(jc->nonglobal_bitmap, 0, sizeof(jc->nonglobal_bitmap));
    } else {
        for (uint32_t i = 0; i < jc->nonglobal_count; i++) {
            uint32_t slot = jc->nonglobal_slots[i];
            jc->nonglobal_bitmap[slot >> 3] &= (uint8_t)~(1u << (slot & 7));
        }
    }
    jc->nonglobal_count = 0;
    jc->nonglobal_overflow = false;
    jc->has_global = false;
    jc->nonglobal_gen = gen;
}
#endif

#endif /* EXEC_TB_JMP_CACHE_H */
