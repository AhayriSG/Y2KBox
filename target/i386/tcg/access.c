/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Access guest memory in blocks. */

#include "qemu/osdep.h"
#include "cpu.h"
#include "accel/tcg/cpu-ldst.h"
#include "accel/tcg/probe.h"
#include "exec/target_page.h"
#include "access.h"

/*
 * Opt-in counters for attributing access_ptr() fallback traffic. These are
 * deliberately disabled unless Y2KBOX_X86_ACCESS_STATS is set.
 */
enum {
    ACCESS_STATS_FAST_P1,
    ACCESS_STATS_FAST_P2,
    ACCESS_STATS_CROSS_RAM,
    ACCESS_STATS_NO_HADDR1,
    ACCESS_STATS_NO_HADDR2,
    ACCESS_STATS_PATH_COUNT,
};

static const unsigned access_stats_widths[] = { 1, 2, 4, 8 };
static const char * const access_stats_path_names[] = {
    "fast_p1", "fast_p2", "cross_ram", "no_haddr1", "no_haddr2",
};
static bool access_stats_enabled;
static bool access_mode_legacy_safe;
static uint64_t access_stats[2][ARRAY_SIZE(access_stats_widths)]
                            [ACCESS_STATS_PATH_COUNT];

/*
 * The PR #68 predicate evaluated offset <= size1 - len directly. That
 * expression can underflow when len > size1, so it cannot be restored
 * literally. The legacy-safe mode uses the equivalent offset-first form,
 * with the subtraction guarded against underflow.
 */
static inline bool access_page1_hit(X86Access *ac, vaddr offset,
                                    unsigned len)
{
    if (access_mode_legacy_safe) {
        return offset <= ac->size1 && len <= ac->size1 - offset;
    }

    return len <= ac->size1 && offset <= ac->size1 - len;
}

static bool access_stats_flag_enabled(const char *value)
{
    return value && value[0] != '\0' &&
           strcmp(value, "0") != 0 &&
           strcmp(value, "false") != 0 &&
           strcmp(value, "no") != 0 &&
           strcmp(value, "off") != 0;
}

static void access_stats_note(unsigned len, bool store, unsigned path)
{
    unsigned i;

    if (unlikely(!access_stats_enabled)) {
        return;
    }
    for (i = 0; i < ARRAY_SIZE(access_stats_widths); i++) {
        if (access_stats_widths[i] == len) {
            qatomic_inc(&access_stats[store][i][path]);
            return;
        }
    }
}

static void access_stats_report(void)
{
    const char *path = getenv("Y2KBOX_X86_ACCESS_STATS_FILE");
    FILE *fp = stderr;
    bool close_fp = false;
    unsigned op, width, p;

    if (!access_stats_enabled) {
        return;
    }
    if (path && path[0] != '\0') {
        FILE *f = fopen(path, "w");
        if (f) {
            fp = f;
            close_fp = true;
        }
    }

    for (op = 0; op < 2; op++) {
        for (width = 0; width < ARRAY_SIZE(access_stats_widths); width++) {
            fprintf(fp, "Y2KBOX_X86_ACCESS_STATS op=%s width=%u",
                    op ? "store" : "load", access_stats_widths[width]);
            for (p = 0; p < ACCESS_STATS_PATH_COUNT; p++) {
                fprintf(fp, " %s=%llu", access_stats_path_names[p],
                        (unsigned long long)qatomic_read(
                            &access_stats[op][width][p]));
            }
            fputc('\n', fp);
        }
    }
    fflush(fp);
    if (close_fp) {
        fclose(fp);
    }
}

static void __attribute__((constructor)) access_stats_init(void)
{
    const char *mode = getenv("Y2KBOX_X86_ACCESS_MODE");

    access_mode_legacy_safe = mode && strcmp(mode, "legacy-safe") == 0;
    if (mode && mode[0] != '\0' &&
        strcmp(mode, "corrected") != 0 && !access_mode_legacy_safe) {
        fprintf(stderr,
                "Y2KBOX_X86_ACCESS_MODE: unknown value '%s'; using corrected\n",
                mode);
    }
    fprintf(stderr, "Y2KBOX_X86_ACCESS_MODE mode=%s\n",
            access_mode_legacy_safe ? "legacy-safe" : "corrected");

    access_stats_enabled =
        access_stats_flag_enabled(getenv("Y2KBOX_X86_ACCESS_STATS"));
    if (access_stats_enabled) {
        atexit(access_stats_report);
    }
}


void access_prepare_mmu(X86Access *ret, CPUX86State *env,
                        vaddr vaddr, unsigned size,
                        MMUAccessType type, int mmu_idx, uintptr_t ra)
{
    int size1, size2;
    void *haddr1, *haddr2;

    assert(size > 0 && size <= TARGET_PAGE_SIZE);

    size1 = MIN(size, -(vaddr | TARGET_PAGE_MASK)),
    size2 = size - size1;

    memset(ret, 0, sizeof(*ret));
    ret->vaddr = vaddr;
    ret->size = size;
    ret->size1 = size1;
    ret->mmu_idx = mmu_idx;
    ret->env = env;
    ret->ra = ra;

    haddr1 = probe_access(env, vaddr, size1, type, mmu_idx, ra);
    ret->haddr1 = haddr1;

    if (unlikely(size2)) {
        haddr2 = probe_access(env, vaddr + size1, size2, type, mmu_idx, ra);
        if (haddr1 && haddr2 == haddr1 + size1) {
            ret->size1 = size;
        } else {
#ifdef CONFIG_USER_ONLY
            g_assert_not_reached();
#else
            ret->haddr2 = haddr2;
#endif
        }
    }

}

void access_prepare(X86Access *ret, CPUX86State *env, vaddr vaddr,
                    unsigned size, MMUAccessType type, uintptr_t ra)
{
    int mmu_idx = cpu_mmu_index(env_cpu(env), false);
    access_prepare_mmu(ret, env, vaddr, size, type, mmu_idx, ra);
}

/*
 * Keep the common first-page test in each fixed-width helper so the compiler
 * can fold the access length and keep the hot path small. Only misses enter
 * this out-of-line helper for page-2 and MMU fallback handling.
 */
static __attribute__((noinline))
void *access_ptr_slow(X86Access *ac, vaddr addr, unsigned len, bool store)
{
    vaddr offset = addr - ac->vaddr;

    assert(addr >= ac->vaddr);

    /* No haddr means probe_access wants to force slow path */
    if (!ac->haddr1) {
        access_stats_note(len, store, ACCESS_STATS_NO_HADDR1);
        return NULL;
    }

#ifdef CONFIG_USER_ONLY
    assert(len <= ac->size1 && offset <= ac->size1 - len);
    return ac->haddr1 + offset;
#else
    assert(len <= ac->size && offset <= ac->size - len);
    /*
     * If the address is not naturally aligned, it might span both pages.
     * Only return ac->haddr2 if the area is entirely within the second page,
     * otherwise fall back to slow accesses.
     */
    if (likely(offset >= ac->size1 && ac->haddr2)) {
        access_stats_note(len, store, ACCESS_STATS_FAST_P2);
        return ac->haddr2 + (offset - ac->size1);
    }
    access_stats_note(len, store, ac->haddr2 ? ACCESS_STATS_CROSS_RAM :
                      ACCESS_STATS_NO_HADDR2);
    return NULL;
#endif
}

uint8_t access_ldb(X86Access *ac, vaddr addr)
{
    vaddr offset = addr - ac->vaddr;
    void *p;

    assert(addr >= ac->vaddr);
    if (likely(ac->haddr1 && access_page1_hit(ac, offset,
                                                   sizeof(uint8_t)))) {
        if (unlikely(access_stats_enabled)) {
            access_stats_note(sizeof(uint8_t), false, ACCESS_STATS_FAST_P1);
        }
        return ldub_p(ac->haddr1 + offset);
    }

    p = access_ptr_slow(ac, addr, sizeof(uint8_t), false);
    if (likely(p)) {
        return ldub_p(p);
    }
    return cpu_ldub_mmuidx_ra(ac->env, addr, ac->mmu_idx, ac->ra);
}

uint16_t access_ldw(X86Access *ac, vaddr addr)
{
    vaddr offset = addr - ac->vaddr;
    void *p;

    assert(addr >= ac->vaddr);
    if (likely(ac->haddr1 && access_page1_hit(ac, offset,
                                                   sizeof(uint16_t)))) {
        if (unlikely(access_stats_enabled)) {
            access_stats_note(sizeof(uint16_t), false, ACCESS_STATS_FAST_P1);
        }
        return lduw_le_p(ac->haddr1 + offset);
    }

    p = access_ptr_slow(ac, addr, sizeof(uint16_t), false);
    if (likely(p)) {
        return lduw_le_p(p);
    }
    return cpu_lduw_le_mmuidx_ra(ac->env, addr, ac->mmu_idx, ac->ra);
}

uint32_t access_ldl(X86Access *ac, vaddr addr)
{
    vaddr offset = addr - ac->vaddr;
    void *p;

    assert(addr >= ac->vaddr);
    if (likely(ac->haddr1 && access_page1_hit(ac, offset,
                                                   sizeof(uint32_t)))) {
        if (unlikely(access_stats_enabled)) {
            access_stats_note(sizeof(uint32_t), false, ACCESS_STATS_FAST_P1);
        }
        return ldl_le_p(ac->haddr1 + offset);
    }

    p = access_ptr_slow(ac, addr, sizeof(uint32_t), false);
    if (likely(p)) {
        return ldl_le_p(p);
    }
    return cpu_ldl_le_mmuidx_ra(ac->env, addr, ac->mmu_idx, ac->ra);
}

uint64_t access_ldq(X86Access *ac, vaddr addr)
{
    vaddr offset = addr - ac->vaddr;
    void *p;

    assert(addr >= ac->vaddr);
    if (likely(ac->haddr1 && access_page1_hit(ac, offset,
                                                   sizeof(uint64_t)))) {
        if (unlikely(access_stats_enabled)) {
            access_stats_note(sizeof(uint64_t), false, ACCESS_STATS_FAST_P1);
        }
        return ldq_le_p(ac->haddr1 + offset);
    }

    p = access_ptr_slow(ac, addr, sizeof(uint64_t), false);
    if (likely(p)) {
        return ldq_le_p(p);
    }
    return cpu_ldq_le_mmuidx_ra(ac->env, addr, ac->mmu_idx, ac->ra);
}

void access_stb(X86Access *ac, vaddr addr, uint8_t val)
{
    vaddr offset = addr - ac->vaddr;
    void *p;

    assert(addr >= ac->vaddr);
    if (likely(ac->haddr1 && access_page1_hit(ac, offset,
                                                   sizeof(uint8_t)))) {
        if (unlikely(access_stats_enabled)) {
            access_stats_note(sizeof(uint8_t), true, ACCESS_STATS_FAST_P1);
        }
        stb_p(ac->haddr1 + offset, val);
        return;
    }

    p = access_ptr_slow(ac, addr, sizeof(uint8_t), true);
    if (likely(p)) {
        stb_p(p, val);
    } else {
        cpu_stb_mmuidx_ra(ac->env, addr, val, ac->mmu_idx, ac->ra);
    }
}

void access_stw(X86Access *ac, vaddr addr, uint16_t val)
{
    vaddr offset = addr - ac->vaddr;
    void *p;

    assert(addr >= ac->vaddr);
    if (likely(ac->haddr1 && access_page1_hit(ac, offset,
                                                   sizeof(uint16_t)))) {
        if (unlikely(access_stats_enabled)) {
            access_stats_note(sizeof(uint16_t), true, ACCESS_STATS_FAST_P1);
        }
        stw_le_p(ac->haddr1 + offset, val);
        return;
    }

    p = access_ptr_slow(ac, addr, sizeof(uint16_t), true);
    if (likely(p)) {
        stw_le_p(p, val);
    } else {
        cpu_stw_le_mmuidx_ra(ac->env, addr, val, ac->mmu_idx, ac->ra);
    }
}

void access_stl(X86Access *ac, vaddr addr, uint32_t val)
{
    vaddr offset = addr - ac->vaddr;
    void *p;

    assert(addr >= ac->vaddr);
    if (likely(ac->haddr1 && access_page1_hit(ac, offset,
                                                   sizeof(uint32_t)))) {
        if (unlikely(access_stats_enabled)) {
            access_stats_note(sizeof(uint32_t), true, ACCESS_STATS_FAST_P1);
        }
        stl_le_p(ac->haddr1 + offset, val);
        return;
    }

    p = access_ptr_slow(ac, addr, sizeof(uint32_t), true);
    if (likely(p)) {
        stl_le_p(p, val);
    } else {
        cpu_stl_le_mmuidx_ra(ac->env, addr, val, ac->mmu_idx, ac->ra);
    }
}

void access_stq(X86Access *ac, vaddr addr, uint64_t val)
{
    vaddr offset = addr - ac->vaddr;
    void *p;

    assert(addr >= ac->vaddr);
    if (likely(ac->haddr1 && access_page1_hit(ac, offset,
                                                   sizeof(uint64_t)))) {
        if (unlikely(access_stats_enabled)) {
            access_stats_note(sizeof(uint64_t), true, ACCESS_STATS_FAST_P1);
        }
        stq_le_p(ac->haddr1 + offset, val);
        return;
    }

    p = access_ptr_slow(ac, addr, sizeof(uint64_t), true);
    if (likely(p)) {
        stq_le_p(p, val);
    } else {
        cpu_stq_le_mmuidx_ra(ac->env, addr, val, ac->mmu_idx, ac->ra);
    }
}
