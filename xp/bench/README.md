# XP Verification and Benchmark Notes

This directory contains focused performance workloads, guest-side architectural
and graphics-compatibility probes, host-side SVGA/SDL2 concurrency tests, and cross-page guest-access regression tests.
The benchmark scripts and workloads here are intended for reproducible
measurements and targeted regression investigation. They complement, but do
not replace, the dedicated CPU/FPU verification suites.

## Directory contents

### Performance workloads and runners

| File | Purpose |
|---|---|
| `micro/*.asm` | Real-mode instruction microbenchmarks covering integer ALU, branches, calls/returns, division, multiplication, memory ALU, stack operations, string operations, and x87 operations. |
| `perf.py` | Builds and measures the general-instruction workloads against a matched empty-loop reference; reports net time per iteration. |
| `sse2.asm` | Mixed SSE2 register-operation workload, with an optional 128-bit memory-operation variant. |
| `pshufd.asm` | Isolated dependent register-form PSHUFD workload. |
| `run.sh` | Runs a bootable benchmark image repeatedly and reports the median successful wall-clock time. |

The `micro/` directory contains these individual workloads:

| File | Workload |
|---|---|
| `alu.asm` | Integer arithmetic and logical operations. |
| `branch.asm` | Conditional branches. |
| `callret.asm` | CALL/RET overhead. |
| `div.asm` | Integer division. |
| `empty.asm` | Matched empty-loop reference used by `perf.py`. |
| `imul.asm` | Integer multiplication. |
| `memalu.asm` | Memory-operand arithmetic and logical operations. |
| `pushpop.asm` | Stack PUSH/POP operations. |
| `strmov.asm` | REP MOVSD string-copy operations. |
| `strset.asm` | REP STOSD string-fill operations. |
| `x87add.asm` | x87 load, multiply, and add sequence. |
| `x87div.asm` | x87 division and square-root sequence. |
| `x87store32.asm` | Repeated non-popping FST m32 stores. |
| `x87store64.asm` | Repeated non-popping FST m64 stores. |
| `x87trig.asm` | x87 trigonometric operations. |

### Guest-side functional and regression probes

These bootable NASM programs exercise specific guest-visible behavior. They
are targeted probes, not general-purpose correctness suites or performance
benchmarks.

| File | Purpose |
|---|---|
| `cpuid.asm` | Reads and reports CPUID processor identification and feature information. |
| `packunpacktest.asm` | Checks legacy XMM packing and unpacking instruction results. |
| `shuffletest.asm` | Checks legacy XMM shuffle instruction behavior, including a MOVD cache-barrier case. |
| `tcg_arch_test.asm` | Exercises x86 architectural behavior relevant to TCG, including protected-mode and exception-related paths. |
| `vectest.asm` | Focused SSE2 vector-operation and guest-memory behavior checks. |
| `v_ldA.asm` | Focused vector-load workload/probe. |
| `vmport_gpu_identity_test.asm` | Checks the VMware RPCI guestinfo GPU-identity response. |
| `vmport_ring3_test.asm` | Checks Ring-3 VMware backdoor port access with a restrictive TSS I/O permission bitmap. |

### Host-side concurrency and device verification

The C test programs are built by `run_concurrency_verify.sh`. The
`test_vmsvga_vgpu9_legacy.c` test is compiled directly against the production
`hw/display/vmware_vga_vgpu9.c` implementation so the test exercises the
production shader-normalization and vertex-layout code rather than a copied
test-only implementation.

Separately, `run_access_verify.sh` builds and runs `test_access_ptr.c`
directly against `target/i386/tcg/access.c` to verify non-contiguous
cross-page and MMIO bounds handling.

---

## SVGA FIFO, BQL, and SDL2 concurrency verification

The dedicated concurrency suite is maintained in `xp/bench/run_concurrency_verify.sh`. It covers six focused test programs:

| Test program | Production header/source / subsystem covered | Key invariants & regressions |
|---|---|---|
| `test_vmsvga_fifo_sync.c` | `hw/display/include/vmsvga_fifo_sync.h` | FIFO ring/protocol invariants, wraparound, STOP publication, lost-wakeup prevention, reset/teardown, and adversarial synchronization stress. |
| `test_vmsvga_bql_concurrency.c` | `hw/display/include/vmsvga_bql_sync.h` | BQL -> `device_lock` ordering, reentrancy, waiter yields, stale-pass handling, and teardown races. |
| `test_sdl2_lifecycle_concurrency.c` | `include/ui/sdl2-refresh.h` | SDL2 main-thread affinity, deferred lifecycle state, event/refresh scheduling, and resource teardown. |
| `test_vmsvga_buffer_ring.c` | `hw/display/vmware_vga_dxvk.c` (VB/IB ring model) | Dynamic VB/IB ring upgrades, sparse NOOVERWRITE/DISCARD behavior, StartIndex offsetting, and populated-range backfill/fallback. |
| `test_vmsvga_screen_present.c` | `hw/display/include/vmsvga_screen_present.h` | SVGA3D_P8 palette-LUT presentation across scanout depths 8/15/16/24/32, scaled blits, DirectDraw 3/6/6.1 mode switches and Screen Target handoff, coalesced palette re-presentation, unpresentable-format quiesce recovery, direct GART-MOB Screen Target change-detection/host-write preservation/dirty-rect coalescing, and concurrent vCPU/FIFO/display stress. |
| `test_vmsvga_vgpu9_legacy.c` | `hw/display/vmware_vga_vgpu9.c` (production implementation compiled directly into the test) | Legacy D3D8-to-D3D9 `vs_1_x`/`vs_2_0` matrix-op write-mask normalization (`m4x3`/`m3x3` `.xyzw` to `.xyz`, `m3x2` to `.xy`, and `m4x4`/`m3x4` handling); repair of the Windows XP `vmx_fb.dll` `D3DVSDT_UBYTE4` one-byte vertex-offset bug across single/multi-stream, skipped, aliased, and out-of-order layouts; verbatim PES 3 shader/layout regressions; guest-backed D3D9 color-surface MOB coherence on `INVALIDATE_GB_SURFACE` / `INVALIDATE_GB_IMAGE`, including triple-buffered 3D plus HUD-blit cadence, explicit readback and partial/full GB-update transitions, per-subresource invalidation and bounds, and exclusions for buffers, depth/stencil, MSAA, and D3D11-resident surfaces; partial GB-update preserve-readback policy (skip clean tracked subresources, preserve stale GPU-written subresources, bypass preserve for full-image updates, and conservatively preserve ineligible or untracked cases), including stale-bit retention/clearing and a 2,000-iteration differential property check; D3D9 cubemap/volume lower-mip upload dirty-mark coverage (`AddDirtyRect` / `AddDirtyBox` before `UpdateTexture`); vGPU9 implicit 3D volume-surface validation and flag normalization, including the D3D9 `VOLUME_TEXTURE` resource-plan check and a 2,000-iteration randomized invariant check; and seeded randomized stress. `vs_3_0` shaders remain untouched. |

Keep all documentation for this concurrency suite in this section. When tests, covered invariants, or CI layers are added or changed, extend the existing section rather than creating another section for the same suite.

Run the full Linux verification matrix from the repository root:

```sh
bash xp/bench/run_concurrency_verify.sh --mode all
```

The Linux `all` mode performs the strict standard build and deterministic/adversarial tests (Layers A/B), AddressSanitizer + LeakSanitizer + UndefinedBehaviorSanitizer (Layer C1), ThreadSanitizer (Layer C2), and repeated multi-seed stress (Layer D). The dedicated Linux step in `.github/workflows/build.yml` runs this mode. The six-program matrix includes the legacy vGPU9 regression test in every applicable layer; its randomized shader and vertex-layout stress uses the same seeded test interface as the other programs.

Windows CI runs the supported MSYS2 UCRT64 standard/stress/multi-seed matrix:

```sh
bash xp/bench/run_concurrency_verify.sh --mode windows
```

The Windows workflow stage covers the standard tests and repeated seeds (Layers A/B/D); the sanitizer modes are currently part of the Linux stage. Do not report Windows sanitizer coverage unless a Windows sanitizer stage is actually added and passes. Both platform stages are part of the concurrency gate and must remain synchronized with the runner when tests or coverage change.

When modifying a protected invariant, add a deterministic regression where possible and extend the adversarial stress scenario to exercise the new interleaving or lifecycle boundary. Keep watchdogs and strict compiler warnings enabled. Do not weaken or remove an existing invariant check merely to make the suite pass. TSan and stress testing increase confidence but are not a mathematical proof of deadlock freedom; relevant Windows XP guest display-transition and game-replay stress remains a separate runtime-validation layer.

For concurrency-related optimizations, establish that the optimized path is exercised and use equivalent workloads/configurations for enabled/disabled A/B comparisons. Correctness and teardown safety remain hard requirements, not performance trade-offs.

### Verification Layers & Commands

- **Linux CI (\`--mode all\`):** standard deterministic/adversarial tests (Layers A/B), ASan/LSan/UBSan (C1), TSan (C2), and five-seed stress (D).
- **Windows MSYS2 UCRT64 CI (\`--mode windows\`):** standard tests and three-seed stress (Layers A/B/D); sanitizers are currently Linux-only.
- **Quick local modes:** \`--mode fast\`, \`--mode sanitizers\`, \`--mode tsan\`, and \`--mode stress\`.
## Cross-page `access_ptr()` bounds verification

`xp/bench/run_access_verify.sh` compiles the real `target/i386/tcg/access.c`
against minimal generated stub headers and runs `xp/bench/test_access_ptr.c`
under both strict `-O2 -Wall -Wextra -Werror` and `-O1 -g -fsanitize=address,undefined`.
Flat contiguous guest RAM merges adjacent pages inside `access_prepare_mmu()`
and skips the non-contiguous branch in `access_ptr()` where PR #71's unsigned-
underflow bug occurred. This test uses separately mapped `mmap()` pages flanked
by `PROT_NONE` guard pages so out-of-bounds host accesses fault immediately.

Coverage:

- Non-contiguous cross-page `access_ldw`/`ldl`/`ldq` and `access_stw`/`stl`/`stq`
  at every `rem = 1..width-1` offset (`size1 < len`), verifying slow-path fallback
  to `cpu_*_mmuidx_ra()`, exact split little-endian bytes, untouched neighbor bytes,
  and `PROT_NONE` guard integrity.
- Mid-buffer straddling and page-2-only (`offset >= size1`) accesses.
- MMIO guards: page-1 `haddr1 == NULL` (including `haddr2 == NULL + size1`
  anti-merge checks) and page-2 `haddr2 == NULL`.
- Contiguous RAM fast-path merge and full `TARGET_PAGE_SIZE` cross-page accesses.

Run from the repository root:

```sh
bash xp/bench/run_access_verify.sh
```

Optional flags: `--cc <compiler>` and `--access-c <path>` (useful for negative
testing against unpatched copies). The `linux` job in `.github/workflows/build.yml`
runs this check right before `Configure` so regressions fail quickly before the
full QEMU build.

### Cross-page access-path counters

`run_access_verify.sh` also executes the guarded-page test with
`Y2KBOX_X86_ACCESS_STATS=1` and a temporary stats file. It verifies that the
instrumentation distinguishes page-2 direct accesses, non-contiguous cross-page
RAM fallbacks, and missing first/second host-page pointers. The common page-1
direct path is deliberately not counted, avoiding atomic operations on the hottest path. The
runtime counters are grouped by load/store and width (1/2/4/8 bytes), and are
printed on process exit.

The counters are diagnostic only and report fallback frequency, not total
direct-access volume. Use them in separate attribution runs, not performance
timing. For Windows XP workload attribution, set
`Y2KBOX_X86_ACCESS_STATS=1` and optionally
`Y2KBOX_X86_ACCESS_STATS_FILE=C:\y2kbox-x86-access-stats.txt`, then exit
Y2KBox to flush the counters.

## SSE2 TCG microbenchmark

`sse2.asm` is a 512-byte real-mode boot sector. It enables SSE, runs LOOPS
iterations of a fixed mix (paddd, pmullw, pxor, pshufd, pcmpeqb, pand, por,
psrld, paddw, psubb), optionally with 128-bit loads/stores (`-DMEM`), and exits
through isa-debug-exit. `run.sh` times it from the host (median of N runs).

    nasm -fbin -DLOOPS=300000000 sse2.asm -o reg.img
    nasm -fbin -DLOOPS=300000000 -DMEM sse2.asm -o mem.img
    Q=build/qemu-system-i386 PCBIOS=build/pc-bios ./run.sh reg.img X=1
    ... ./run.sh reg.img XPQEMU_NO_AVX512=1     # A/B with AVX-512 masked

## Baseline (sandbox: AVX-512 capable x86-64, 1 core, TCG, -smp 1)

| image | AVX-512 on | AVX-512 masked |
|-------|-----------|----------------|
| reg, 300M iters (12 guest insns/iter) | 3.13 s | 3.09 s |
| mem, 300M iters (15 guest insns/iter) | 8.11 s | 8.14 s |

AVX-512 makes no measurable difference for SSE2 guest code.

## What the generated code shows (`-d op_opt,out_asm`)

* Register-form SSE2 ops are already inline TCG vector ops (add_vec, mul_vec,
  xor_vec, cmp_vec, shri_vec, ...), but every one is ld_vec from `env`, op,
  st_vec back to `env` (guest XMM regs are not TCG globals).
* PSHUFD is an out-of-line helper call (`pshufd_xmm`).
* 128-bit guest loads/stores are `qemu_ld2_i128`/`qemu_st2_i128` (integer
  register pairs): memory -> xmm -> two GPRs -> env -> ld_vec. There is no
  vector variant of the guest memory ops. This makes a vector memory op ~5-6 ns.

Candidate work: a qemu_ld_vec/qemu_st_vec op for the x86_64 backend; inline
PSHUFD/PSHUFLW/PSHUFHW/PUNPCK*/PACK*/SHUFPS; keeping hot XMM regs in host regs.

## Isolated PSHUFD XMM benchmark

`pshufd.asm` runs a dependent register-form `PSHUFD xmm,xmm,imm8` loop.
The CI A/B test builds one identical 300-million-iteration image and runs it
with the pre-T04 and current QEMU binaries on the same Linux runner:

    nasm -fbin -DLOOPS=300000000 pshufd.asm -o pshufd.img
    Q=build/qemu-system-i386 PCBIOS=build/pc-bios N=5 ./run.sh pshufd.img

`run.sh` reports the median of five successful wall-clock runs (six decimal
places). Compare the raw medians; do **not** subtract a separate empty-loop
measurement. QEMU TCG's translation-block shape, dispatch and host scheduling
make an empty loop a different workload, not a stable additive timing overhead.
The earlier subtraction produced negative net times and is invalid.

Keep the host, QEMU build, CPU affinity, image and iteration count identical
when comparing revisions. This measures the isolated dependent PSHUFD loop,
not a broad SSE2 workload or the user's local CPU performance.

### T04 Linux CI result (2026-11-18)

Runner: AMD EPYC 9V74, x86-64, Ubuntu 24.04 Azure runner. Same runner,
same 300M-iteration image, five runs per binary; `run.sh` reports the median.

| build | median wall time |
|-------|------------------:|
| Pre-T04 baseline (`c5ef98e`) | 3.083675 s |
| T04 | 3.166926 s |

Relative change: **-2.70%** (0.974x; T04 is 0.083251 s slower in this run).
This result does not show a speedup for the isolated dependent PSHUFD loop.
Because this is one shared-host CI sample, the small difference should not be
treated as a definitive regression. It says nothing conclusive about broader
SSE2 workloads or other host CPUs.

## T13d legacy XMM register-cache A/B benchmark

The per-TB legacy XMM cache is implemented in commit `c272958`. It keeps
eligible register-only legacy XMM values in TCG EBB vector temporaries across
consecutive instructions, with lazy loads and dirty writeback. Cache barriers
flush and free the temporaries before non-cacheable instructions, exceptions,
and TB exits. MMX, VEX/YMM, memory operands, and unsupported vector operations
remain on their existing paths. The functional shuffle test includes a MOVD
barrier case.

Linux CI compares one identical 100-million-iteration `sse2.asm` workload
using the pre-cache Linux artifact from run 44156398064 and the current build
on the same runner. Each side is measured three times and compared by median
wall time. Windows CI additionally compares the pre-cache Windows artifact from
the same run against the current build using an identical 300-million-iteration
image and three-run medians. The runner uses `awk` for timestamp subtraction
(no `bc` dependency); the Windows job adds the UCRT64 runtime directory to
`PATH` before launching the not-yet-packaged current executable. Both are mixed
register-only SSE2 workloads, not broad application benchmarks or measurements
of the user's local CPU. These are separate host measurements; do not compare
their absolute runtimes across operating systems.

The Win64 cache budget is five live guest XMM values: the x86-64 TCG backend
reserves XMM5 as a scratch register and does not allocate XMM6-XMM15 under the
Windows x64 ABI. Before emitting a cacheable instruction, the translator
preflights its complete operand set and flushes the current cache if adding
those operands would exceed five live values. This avoids forcing the TCG
allocator to spill a larger set of cached vectors. Linux retains its existing
cache behavior.

### T13d Linux CI result (2026-11-18)

Baseline artifact: pre-cache build from Actions run 44156398064. Same
100M-iteration `sse2.asm` image, three runs per build, median wall time:

| build | median wall time |
|-------|------------------:|
| Before XMM cache | 0.877822 s |
| After XMM cache | 0.872720 s |

Relative change: **+0.58%** (1.006x; 0.005102 s faster). This is a marginal
difference on a shared CI runner, effectively near-neutral rather than a
demonstrated performance improvement. It is not evidence of a broad SSE2
speedup or regression, and does not predict performance on other host CPUs.
### T13d Windows CI result (2026-11-18)

Baseline artifact: pre-cache Windows build from Actions run 44156398064. Same
300M-iteration `sse2.asm` image, three runs per build, median wall time:

| build | median wall time |
|-------|------------------:|
| Before XMM cache | 3.166927 s |
| After capacity-aware XMM cache | 3.132343 s |

Relative change: **+1.09%** (1.011x; 0.034584 s faster). Both executable
preflights and all six benchmark runs succeeded after removing the `bc`
dependency and adding the UCRT64 runtime directory to `PATH`. This small
positive difference on a shared CI runner is effectively near-neutral, not a
demonstrated performance improvement. Together with the Linux +0.58% result,
the targeted measurements show no material change in this mixed register-only
workload. They do not establish a broad SSE2 speedup or regression and do not
predict performance on other host CPUs. No local build/test was run.

## General-instruction microbenchmarks (`micro/*.asm`, `perf.py`)

Real-mode boot sectors (register loop counter `ebp`; keep loop state off the code page - a counter
on the code page triggers self-modifying-code retranslation and makes everything 50x slower).
`perf.py QEMU PCBIOS` builds each with an iteration count, subtracts an empty loop of the same
length, and prints net ns/iteration (min of 3 runs). The sandbox is noisy: use >= 1 s runs.

Baseline (2026-11-14, sandbox, xp-p4 CPU, TCG, 1 vCPU), net ns per iteration:

| bench | what | ns/iter | note |
|-------|------|---------|------|
| alu | 10 ALU insns incl. adc/ror/neg | ~0 | at noise floor: ~native |
| imul / div | mul/imul/div chains | ~0 / ~1 | fine |
| branch | 3 conditional jumps | 2.5 | |
| memalu | 6 memory-operand ALU ops | 4.5 | ~0.75 ns/op |
| pushpop | 3 push + 3 pop | 4.5 | |
| **callret** | 2x (call, inc, ret) | **24.6** | ~12 ns per call+ret pair |
| **strmov / strset** | `rep movsd` / `rep stosd`, 1 KB | **509 / 536** | ~2 GB/s |
| **x87add** | fld m64; fmul m64; faddp | **72** | ~24 ns per x87 insn |
| **x87div** | fld; fdiv; fsqrt; faddp | **157** | |
| x87trig | fld; fsin; faddp | 84 | |


## CI benchmark policy (current)

Performance A/B benchmarks run on Windows CI only, because Windows TCG is
the supported TCG product runtime and the sole TCG optimization target. Linux
CI remains responsible for compiling the Linux KVM build and running its
functional checks; it does not run TCG performance benchmarks. The historical
Linux measurements above are retained as records of earlier experiments, not
as an ongoing CI requirement.

## T13a x87 FST m32/m64 store benchmark

`micro/x87store32.asm` and `micro/x87store64.asm` each run 5 million
non-popping `FST m32` or `FST m64` stores from a constant ST0 value to a
hot RAM destination. This isolates destination-format conversion and the
`fsts_ST0` / `fstl_ST0` helper path without mixing in x87 arithmetic or a
per-iteration reload. The Windows CI benchmark runs each image five times
with the same current QEMU executable: first with `XPQEMU_NO_HX87=1` (the
softfloat reference), then with the host-x87 store path enabled. The reduced
iteration count avoids timing out the softfloat reference on shared Windows
runners while retaining enough samples for a median. It reports raw median
wall times and relative change. This is a focused hot-cache microbenchmark,
not a guest-application result; interpret small deltas cautiously.

At the time of the original T13a benchmark, the legacy `xp/bench/x87cmp.sh`
checksum harness was used for differential correctness. That harness was retired
in PR #18 after its remaining coverage was migrated into `xp/x87verify/`.
The store benchmark is measurement only and does not replace differential testing;
the current authoritative x87 correctness gate is `xp/x87verify/`.


## T13a Windows FST m32/m64 results

The first successful Windows CI A/B run after correcting both boot-sector images
reported these five-run medians, using the same QEMU executable and 5M stores
per run:

| Operation | Softfloat median | Host-x87 median | Relative change | Speedup |
|---|---:|---:|---:|---:|
| FST m32 | 2.474809 s | 2.383368 s | +3.69% | 1.038x |
| FST m64 | 2.508467 s | 2.359847 s | +5.92% | 1.063x |

Both widths improved in this isolated constant-ST0, hot-destination benchmark.
These measurements support retaining the fast path, but do not establish a
corresponding gain in general x87 workloads or guest applications. The historical
benchmark result is separate from today's correctness gate in `xp/x87verify/`.

## Two-Stage x87/FPU Verification & Independent x87/SSE2 Isolation

The legacy 46-operation checksum script (`xp/bench/x87cmp.sh` + `x87diff_ops.asm`,
referenced historically in the T13a notes above) was audited and retired in PR #18
after migrating its remaining unique/thin coverage (non-empty-stack loads, directed
edge cases for previously random-only operations, and special `m64`/`m32`/`int32`
random operands) into `xp/x87verify/`.

The sole authoritative x87/FPU verification suite—covering Stage 0 (five
x87/SSE2/JIT isolation configurations plus the legacy alias check), Stage 1
(physical x87 silicon vs QEMU SoftFloat across 133 operations/sequences and
85 audited x87 mnemonics), and Stage 2 (bit-exact native host-x87 fast-path
verification, including the 36-operation JIT gate and full-corpus no-JIT
C-helper gate)—lives in `xp/x87verify/`. See
`xp/x87verify/README.md` for full architecture, hardware provenance, comparison
rules, CI policy, and local reproduction commands.
