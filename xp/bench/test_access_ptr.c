/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Regression test for target/i386/tcg/access.c:access_ptr() and the
 * access_ld/st helpers across non-contiguous, contiguous, and MMIO pages.
 *
 * Uses mmap() guest pages flanked by PROT_NONE guard pages so any host
 * over-read/over-write past page 1 or page 2 faults immediately, and
 * verifies whether each helper used the direct fast path or fell back
 * to cpu_*_mmuidx_ra().
 *
 * Built and executed against the real target/i386/tcg/access.c via
 * xp/bench/run_access_verify.sh.
 */

#define _GNU_SOURCE
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "qemu/osdep.h"
#include "cpu.h"
#include "accel/tcg/cpu-ldst.h"
#include "accel/tcg/probe.h"
#include "exec/target_page.h"
#include "target/i386/tcg/access.h"

#define TEST_PAGE_SIZE 4096U
#define TEST_VADDR_P1  0x0012d000ULL
#define TEST_VADDR_P2  0x0012e000ULL

/* Two guest pages mapped separately with PROT_NONE guard pages on both sides. */
typedef struct GuardedPage {
    uint8_t *mapping;
    size_t   mapping_len;
    uint8_t *data;
} GuardedPage;

typedef struct TestMem {
    GuardedPage p1;
    GuardedPage p2;
    uint8_t    *contig;      /* 2 contiguous pages for merge check */
    size_t      contig_len;
    uint8_t    *contig_data;

    bool        contiguous;
    bool        mmio_p1;
    bool        mmio_p2;
    bool        fake_haddr2_eq_size1;
    int         mmu_idx;
    uintptr_t   ra;

    /* Shadow bytes used for MMIO pages and fallback verification. */
    uint8_t     shadow_p1[TEST_PAGE_SIZE];
    uint8_t     shadow_p2[TEST_PAGE_SIZE];

    unsigned    probe_calls;
    unsigned    slow_ld_calls;
    unsigned    slow_st_calls;
} TestMem;

static TestMem g_mem;
static CPUX86State g_env;

static void fail(const char *msg, uint64_t a, uint64_t b)
{
    fprintf(stderr, "FAIL: %s (got=0x%llx expected=0x%llx)\n",
            msg, (unsigned long long)a, (unsigned long long)b);
    abort();
}

static GuardedPage alloc_guarded_page(void)
{
    long host_pg = sysconf(_SC_PAGESIZE);
    assert(host_pg >= (long)TEST_PAGE_SIZE);
    size_t pgsz = (size_t)host_pg;
    size_t total = pgsz * 3;
    uint8_t *p = mmap(NULL, total, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        perror("mmap guarded page");
        abort();
    }
    if (mprotect(p + pgsz, pgsz, PROT_READ | PROT_WRITE) != 0) {
        perror("mprotect guarded page");
        abort();
    }
    GuardedPage gp = {
        .mapping = p,
        .mapping_len = total,
        .data = p + pgsz,
    };
    return gp;
}

static void free_guarded_page(GuardedPage *gp)
{
    if (gp->mapping) {
        munmap(gp->mapping, gp->mapping_len);
        gp->mapping = NULL;
    }
}

static uint8_t *page_backing(vaddr addr, bool *is_mmio)
{
    vaddr page = addr & ~(vaddr)(TEST_PAGE_SIZE - 1);
    vaddr off  = addr & (vaddr)(TEST_PAGE_SIZE - 1);

    if (page == TEST_VADDR_P1) {
        *is_mmio = g_mem.mmio_p1;
        if (g_mem.contiguous) {
            return g_mem.contig_data + off;
        }
        return g_mem.mmio_p1 ? &g_mem.shadow_p1[off] : &g_mem.p1.data[off];
    }
    if (page == TEST_VADDR_P2) {
        *is_mmio = g_mem.mmio_p2;
        if (g_mem.contiguous) {
            return g_mem.contig_data + TEST_PAGE_SIZE + off;
        }
        return g_mem.mmio_p2 ? &g_mem.shadow_p2[off] : &g_mem.p2.data[off];
    }
    fprintf(stderr, "FAIL: unexpected guest vaddr 0x%llx\n",
            (unsigned long long)addr);
    abort();
}

void *probe_access(CPUX86State *env, vaddr addr, int size,
                   MMUAccessType access_type, int mmu_idx, uintptr_t retaddr)
{
    (void)access_type;
    assert(env == &g_env);
    assert(mmu_idx == g_mem.mmu_idx);
    assert(retaddr == g_mem.ra);
    assert(size > 0);
    assert(((addr & (TEST_PAGE_SIZE - 1)) + (vaddr)size) <= TEST_PAGE_SIZE);

    g_mem.probe_calls++;
    bool is_mmio = false;
    uint8_t *p = page_backing(addr, &is_mmio);
    if (g_mem.fake_haddr2_eq_size1 && (addr & ~(vaddr)(TEST_PAGE_SIZE - 1)) == TEST_VADDR_P2) {
        return (void *)(uintptr_t)(addr - TEST_VADDR_P1 - (TEST_PAGE_SIZE - 4));
    }
    return is_mmio ? NULL : p;
}

int cpu_mmu_index(void *cpu, bool ifetch)
{
    (void)cpu;
    assert(!ifetch);
    return g_mem.mmu_idx;
}

static uint64_t slow_ld(CPUX86State *env, vaddr addr, int mmu_idx,
                        uintptr_t ra, unsigned width)
{
    assert(env == &g_env);
    assert(mmu_idx == g_mem.mmu_idx);
    assert(ra == g_mem.ra);
    g_mem.slow_ld_calls++;

    uint64_t val = 0;
    for (unsigned i = 0; i < width; i++) {
        bool is_mmio = false;
        uint8_t *p = page_backing(addr + i, &is_mmio);
        val |= ((uint64_t)*p) << (i * 8);
    }
    return val;
}

static void slow_st(CPUX86State *env, vaddr addr, uint64_t val,
                    int mmu_idx, uintptr_t ra, unsigned width)
{
    assert(env == &g_env);
    assert(mmu_idx == g_mem.mmu_idx);
    assert(ra == g_mem.ra);
    g_mem.slow_st_calls++;

    for (unsigned i = 0; i < width; i++) {
        bool is_mmio = false;
        uint8_t *p = page_backing(addr + i, &is_mmio);
        *p = (uint8_t)((val >> (i * 8)) & 0xff);
    }
}

uint8_t cpu_ldub_mmuidx_ra(CPUX86State *env, vaddr addr, int mmu_idx, uintptr_t ra)
{
    return (uint8_t)slow_ld(env, addr, mmu_idx, ra, 1);
}

uint16_t cpu_lduw_le_mmuidx_ra(CPUX86State *env, vaddr addr, int mmu_idx, uintptr_t ra)
{
    return (uint16_t)slow_ld(env, addr, mmu_idx, ra, 2);
}

uint32_t cpu_ldl_le_mmuidx_ra(CPUX86State *env, vaddr addr, int mmu_idx, uintptr_t ra)
{
    return (uint32_t)slow_ld(env, addr, mmu_idx, ra, 4);
}

uint64_t cpu_ldq_le_mmuidx_ra(CPUX86State *env, vaddr addr, int mmu_idx, uintptr_t ra)
{
    return slow_ld(env, addr, mmu_idx, ra, 8);
}

void cpu_stb_mmuidx_ra(CPUX86State *env, vaddr addr, uint8_t val, int mmu_idx, uintptr_t ra)
{
    slow_st(env, addr, val, mmu_idx, ra, 1);
}

void cpu_stw_le_mmuidx_ra(CPUX86State *env, vaddr addr, uint16_t val, int mmu_idx, uintptr_t ra)
{
    slow_st(env, addr, val, mmu_idx, ra, 2);
}

void cpu_stl_le_mmuidx_ra(CPUX86State *env, vaddr addr, uint32_t val, int mmu_idx, uintptr_t ra)
{
    slow_st(env, addr, val, mmu_idx, ra, 4);
}

void cpu_stq_le_mmuidx_ra(CPUX86State *env, vaddr addr, uint64_t val, int mmu_idx, uintptr_t ra)
{
    slow_st(env, addr, val, mmu_idx, ra, 8);
}

static void reset_pages(bool contiguous, bool mmio_p1, bool mmio_p2)
{
    g_mem.contiguous = contiguous;
    g_mem.mmio_p1 = mmio_p1;
    g_mem.mmio_p2 = mmio_p2;
    g_mem.fake_haddr2_eq_size1 = false;
    g_mem.probe_calls = 0;
    g_mem.slow_ld_calls = 0;
    g_mem.slow_st_calls = 0;

    for (unsigned i = 0; i < TEST_PAGE_SIZE; i++) {
        uint8_t b1 = (uint8_t)(0x10 + (i & 0x3f));
        uint8_t b2 = (uint8_t)(0x90 + (i & 0x3f));
        g_mem.p1.data[i] = b1;
        g_mem.p2.data[i] = b2;
        g_mem.shadow_p1[i] = b1;
        g_mem.shadow_p2[i] = b2;
        g_mem.contig_data[i] = b1;
        g_mem.contig_data[TEST_PAGE_SIZE + i] = b2;
    }
}

static uint64_t read_expected_le(vaddr addr, unsigned width)
{
    uint64_t val = 0;
    for (unsigned i = 0; i < width; i++) {
        bool is_mmio = false;
        uint8_t *p = page_backing(addr + i, &is_mmio);
        val |= ((uint64_t)*p) << (i * 8);
    }
    return val;
}

static void test_noncontig_cross_page_exact(void)
{
    const uint64_t pattern = 0x402d5c28f5c28f5cULL; /* real BF2 FSTP m64 value */
    static const unsigned widths[] = { 2, 4, 8 };

    for (size_t wi = 0; wi < sizeof(widths) / sizeof(widths[0]); wi++) {
        unsigned w = widths[wi];
        for (unsigned rem = 1; rem < w; rem++) {
            vaddr addr = TEST_VADDR_P2 - rem;

            /* Store test: must fall back to slow path, write exact split bytes. */
            reset_pages(false, false, false);
            X86Access ac;
            access_prepare_mmu(&ac, &g_env, addr, w, MMU_DATA_STORE,
                               g_mem.mmu_idx, g_mem.ra);
            assert(ac.size1 == rem);
            assert(ac.haddr1 != NULL);
            assert(ac.haddr2 != NULL);
            assert(ac.haddr2 != (uint8_t *)ac.haddr1 + ac.size1);

            uint64_t masked = (w == 8) ? pattern : (pattern & ((1ULL << (w * 8)) - 1));
            if (w == 2) {
                access_stw(&ac, addr, (uint16_t)masked);
            } else if (w == 4) {
                access_stl(&ac, addr, (uint32_t)masked);
            } else {
                access_stq(&ac, addr, masked);
            }
            if (g_mem.slow_st_calls != 1) {
                fail("non-contiguous cross-page store must use slow path",
                     g_mem.slow_st_calls, 1);
            }
            uint64_t got = read_expected_le(addr, w);
            if (got != masked) {
                fail("non-contiguous cross-page store bytes mismatch", got, masked);
            }

            /* Verify untouched neighbor bytes on both pages. */
            if (g_mem.p1.data[TEST_PAGE_SIZE - rem - 1] !=
                (uint8_t)(0x10 + ((TEST_PAGE_SIZE - rem - 1) & 0x3f))) {
                fail("page 1 byte before store corrupted",
                     g_mem.p1.data[TEST_PAGE_SIZE - rem - 1], 0);
            }
            if (g_mem.p2.data[w - rem] != (uint8_t)(0x90 + ((w - rem) & 0x3f))) {
                fail("page 2 byte after store corrupted",
                     g_mem.p2.data[w - rem], 0);
            }

            /* Load test: must fall back to slow path, return exact split bytes. */
            g_mem.slow_ld_calls = 0;
            access_prepare_mmu(&ac, &g_env, addr, w, MMU_DATA_LOAD,
                               g_mem.mmu_idx, g_mem.ra);
            uint64_t lgot = 0;
            if (w == 2) {
                lgot = access_ldw(&ac, addr);
            } else if (w == 4) {
                lgot = access_ldl(&ac, addr);
            } else {
                lgot = access_ldq(&ac, addr);
            }
            if (g_mem.slow_ld_calls != 1) {
                fail("non-contiguous cross-page load must use slow path",
                     g_mem.slow_ld_calls, 1);
            }
            if (lgot != masked) {
                fail("non-contiguous cross-page load bytes mismatch", lgot, masked);
            }
        }
    }
}

static void test_noncontig_mid_buffer_and_page2(void)
{
    /*
     * Prepare a 16-byte access starting at 0x12dff8 (size1=8, size2=8):
     *   - 0x12dff8, len=8: fits completely in page 1 -> fast path
     *   - 0x12dffc, len=4: fits completely in page 1 -> fast path
     *   - 0x12dffc, len=8: straddles boundary (offset=4, size1=8) -> slow path
     *   - 0x12dffe, len=4: straddles boundary (offset=6, size1=8) -> slow path
     *   - 0x12e000, len=8: fits completely in page 2 -> fast path
     *   - 0x12e004, len=4: fits completely in page 2 -> fast path
     *   - 0x12dfff, len=1: last byte of page 1 -> fast path
     *   - 0x12e000, len=1: first byte of page 2 -> fast path
     */
    reset_pages(false, false, false);
    X86Access ac;
    vaddr base = TEST_VADDR_P2 - 8;
    access_prepare_mmu(&ac, &g_env, base, 16, MMU_DATA_STORE,
                       g_mem.mmu_idx, g_mem.ra);
    assert(ac.size1 == 8 && ac.size == 16);
    assert(ac.haddr1 != NULL && ac.haddr2 != NULL);

    access_stq(&ac, base, 0x1122334455667788ULL);
    assert(g_mem.slow_st_calls == 0);
    assert(read_expected_le(base, 8) == 0x1122334455667788ULL);

    access_stl(&ac, base + 4, 0xaabbccddU);
    assert(g_mem.slow_st_calls == 0);
    assert(read_expected_le(base + 4, 4) == 0xaabbccddU);

    access_stq(&ac, base + 4, 0x0102030405060708ULL);
    if (g_mem.slow_st_calls != 1) {
        fail("mid-buffer offset=4 len=8 stq must use slow path", g_mem.slow_st_calls, 1);
    }
    assert(read_expected_le(base + 4, 8) == 0x0102030405060708ULL);

    access_stl(&ac, base + 6, 0xdeadbeefU);
    if (g_mem.slow_st_calls != 2) {
        fail("mid-buffer offset=6 len=4 stl must use slow path", g_mem.slow_st_calls, 2);
    }
    assert(read_expected_le(base + 6, 4) == 0xdeadbeefU);

    access_stq(&ac, TEST_VADDR_P2, 0xfeedfacecafebabeULL);
    assert(g_mem.slow_st_calls == 2);
    assert(read_expected_le(TEST_VADDR_P2, 8) == 0xfeedfacecafebabeULL);

    access_stl(&ac, TEST_VADDR_P2 + 4, 0x13572468U);
    assert(g_mem.slow_st_calls == 2);
    assert(read_expected_le(TEST_VADDR_P2 + 4, 4) == 0x13572468U);

    access_stb(&ac, TEST_VADDR_P2 - 1, 0x5a);
    access_stb(&ac, TEST_VADDR_P2, 0xa5);
    assert(g_mem.slow_st_calls == 2);
    assert(access_ldb(&ac, TEST_VADDR_P2 - 1) == 0x5a);
    assert(access_ldb(&ac, TEST_VADDR_P2) == 0xa5);
    assert(g_mem.slow_ld_calls == 0);

    assert(access_ldq(&ac, base + 4) == read_expected_le(base + 4, 8));
    assert(g_mem.slow_ld_calls == 1);
    assert(access_ldq(&ac, TEST_VADDR_P2) == read_expected_le(TEST_VADDR_P2, 8));
    assert(g_mem.slow_ld_calls == 1);
}

static void test_mmio_pages(void)
{
    X86Access ac;
    vaddr base = TEST_VADDR_P2 - 4;

    /* Page 1 MMIO, Page 2 RAM: must not merge and must fall back everywhere. */
    reset_pages(false, true, false);
    access_prepare_mmu(&ac, &g_env, base, 16, MMU_DATA_STORE,
                       g_mem.mmu_idx, g_mem.ra);
    assert(ac.haddr1 == NULL);
    assert(ac.size1 == 4);
    access_stq(&ac, base, 0x0123456789abcdefULL);
    access_stq(&ac, TEST_VADDR_P2, 0xfedcba9876543210ULL);
    access_stb(&ac, base, 0x77);
    assert(g_mem.slow_st_calls == 3);
    assert(access_ldq(&ac, base) == read_expected_le(base, 8));
    assert(access_ldq(&ac, TEST_VADDR_P2) == 0xfedcba9876543210ULL);
    assert(g_mem.slow_ld_calls == 2);

    /* Page 1 RAM, Page 2 MMIO: page 1 inside-bounds fast, straddle & page 2 slow. */
    reset_pages(false, false, true);
    access_prepare_mmu(&ac, &g_env, base, 16, MMU_DATA_STORE,
                       g_mem.mmu_idx, g_mem.ra);
    assert(ac.haddr1 != NULL);
    assert(ac.haddr2 == NULL);
    assert(ac.size1 == 4);

    access_stl(&ac, base, 0x12345678U);
    assert(g_mem.slow_st_calls == 0);
    assert(read_expected_le(base, 4) == 0x12345678U);

    access_stq(&ac, base, 0x8877665544332211ULL);
    assert(g_mem.slow_st_calls == 1);
    assert(read_expected_le(base, 8) == 0x8877665544332211ULL);

    access_stq(&ac, TEST_VADDR_P2 + 4, 0xaaaabbbbccccddddULL);
    assert(g_mem.slow_st_calls == 2);
    assert(read_expected_le(TEST_VADDR_P2 + 4, 8) == 0xaaaabbbbccccddddULL);

    assert(access_ldl(&ac, base) == 0x44332211U);
    assert(g_mem.slow_ld_calls == 0);
    assert(access_ldq(&ac, base) == 0x8877665544332211ULL);
    assert(g_mem.slow_ld_calls == 1);
    assert(access_ldq(&ac, TEST_VADDR_P2 + 4) == 0xaaaabbbbccccddddULL);
    assert(g_mem.slow_ld_calls == 2);

    /* Guard against removing haddr1 != NULL in access_prepare_mmu()'s merge check. */
    reset_pages(false, true, false);
    g_mem.fake_haddr2_eq_size1 = true;
    access_prepare_mmu(&ac, &g_env, base, 16, MMU_DATA_LOAD,
                       g_mem.mmu_idx, g_mem.ra);
    if (ac.size1 != 4) {
        fail("haddr1==NULL must never merge with haddr2==NULL+size1", ac.size1, 4);
    }
    assert(ac.haddr1 == NULL);
    assert(access_ldq(&ac, base) == read_expected_le(base, 8));
    assert(g_mem.slow_ld_calls == 1);
}

static void test_contiguous_merge_and_full_page(void)
{
    X86Access ac;
    vaddr base = TEST_VADDR_P2 - 4;

    /* Contiguous RAM: access_prepare_mmu() merges size1 = size, all fast path. */
    reset_pages(true, false, false);
    access_prepare(&ac, &g_env, base, 16, MMU_DATA_STORE, g_mem.ra);
    assert(ac.size1 == 16 && ac.size == 16);
    access_stq(&ac, base, 0x3fb9f23cb0374952ULL);
    assert(g_mem.slow_st_calls == 0);
    assert(access_ldq(&ac, base) == 0x3fb9f23cb0374952ULL);
    assert(g_mem.slow_ld_calls == 0);

    /* Non-contiguous full TARGET_PAGE_SIZE spanning 4 bytes on page 1 + 4092 on page 2. */
    reset_pages(false, false, false);
    access_prepare_mmu(&ac, &g_env, base, TEST_PAGE_SIZE, MMU_DATA_STORE,
                       g_mem.mmu_idx, g_mem.ra);
    assert(ac.size1 == 4 && ac.size == TEST_PAGE_SIZE);
    access_stq(&ac, base, 0xbff0000000000000ULL);
    assert(g_mem.slow_st_calls == 1);
    assert(read_expected_le(base, 8) == 0xbff0000000000000ULL);
    access_stl(&ac, TEST_VADDR_P2 + 4088, 0x55aa55aaU);
    assert(g_mem.slow_st_calls == 1);
    assert(access_ldl(&ac, TEST_VADDR_P2 + 4088) == 0x55aa55aaU);
    assert(g_mem.slow_ld_calls == 0);
}

int main(void)
{
    long host_pg = sysconf(_SC_PAGESIZE);
    assert(host_pg >= (long)TEST_PAGE_SIZE);

    g_mem.mmu_idx = 2;
    g_mem.ra = (uintptr_t)0xdeadbeefULL;
    g_mem.p1 = alloc_guarded_page();
    g_mem.p2 = alloc_guarded_page();
    g_mem.contig_len = (size_t)host_pg * 2;
    g_mem.contig = mmap(NULL, g_mem.contig_len, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (g_mem.contig == MAP_FAILED) {
        perror("mmap contiguous pages");
        abort();
    }
    g_mem.contig_data = g_mem.contig;

    test_noncontig_cross_page_exact();
    test_noncontig_mid_buffer_and_page2();
    test_mmio_pages();
    test_contiguous_merge_and_full_page();

    munmap(g_mem.contig, g_mem.contig_len);
    free_guarded_page(&g_mem.p1);
    free_guarded_page(&g_mem.p2);

    printf("test_access_ptr: OK\n");
    return 0;
}
