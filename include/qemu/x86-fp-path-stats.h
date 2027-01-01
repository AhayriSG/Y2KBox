#ifndef QEMU_X86_FP_PATH_STATS_H
#define QEMU_X86_FP_PATH_STATS_H

#include <stdbool.h>
#include <stdint.h>

typedef struct X86FPPathStats {
    bool enabled;
    bool hx87_enabled;
    bool hx87_jit_enabled;
    bool sse_fast_enabled;
    bool hsse_jit_enabled;
    uint64_t hx87_fast;
    uint64_t hx87_soft;
    uint64_t hx87_jit_fast;
    uint64_t sse_fast;
    uint64_t sse_soft;
    uint64_t hsse_jit_fast;
    uint64_t mmx_instructions;
} X86FPPathStats;

bool x86_fp_path_stats_get(X86FPPathStats *stats);

#endif
