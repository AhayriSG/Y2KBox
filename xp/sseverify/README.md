# Y2KBox Two-Stage SSE/SSE2 Verification Suite

This directory implements Y2KBox's **two-stage SSE/SSE2 verification infrastructure**,
modeled on the x87 verification foundation in [`xp/x87verify/`](../x87verify/README.md)
and strictly scoped to the **32-bit IA-32 Intel Pentium 4 Northwood (`xp-p4`, Family 15, Model 2)**
instruction set (**SSE + SSE2 only** — zero SSE3, SSSE3, SSE4, AVX, AVX2, or `FISTTP`
instructions, and zero x86-64-only 64-bit GPR forms).

> **Coverage Honesty:** The suite verifies a **targeted, high-value subset** of the IA-32
> SSE/SSE2 ISA (**126 operation IDs**, **181 audited real SSE/SSE2 mnemonics**, **24,029 CI cases**),
> including the **20 currently CI-gated native fast-path operation forms**: 16 `hsse_try` JIT forms (`ADD/SUB/MUL/DIV × PS/SS/PD/SD`) and 4 native helper `SQRT` forms;
> **all 22 IA-32 SSE/SSE2 conversion instructions**, floating-point arithmetic/comparisons,
> 128-bit packed integer ops, immediate-count shifts, self-aliasing/memory inline shuffles,
> 8-register `xmm_cache` pressure & all-op eviction/barrier chains, scalar upper-lane preservation,
> unaligned memory-operand arithmetic/loads, SSE1/SSE2 64-bit MMX integer ops (including `PSHUFW`),
> non-temporal and masked stores, memory fences, prefetch hints, MXCSR/FXSAVE, and fault/cross-unit sequences.
> Legacy Pentium-MMX baseline ops are covered by the dedicated two-stage suite in [`xp/mmxverify/`](../mmxverify/README.md).
> It is **not** a claim of exhaustive coverage of every instruction or addressing mode in the entire SSE/SSE2 ISA;
> intentional exclusions and limitations are listed explicitly below.

## Why Two Stages?

The suite separates three independently controlled execution layers: native host-x87,
native SSE/SSE2 C-helper fast paths, and the `hsse_try` SSE2/AVX JIT trampolines.
Comparing an optimized path only against QEMU SoftFloat proves equivalence between two
software implementations, but does **not** prove that QEMU SoftFloat itself matches
real x86 SSE/SSE2 silicon.

1. **Stage 0 — Execution-Path Isolation (`Y2KBOX_NO_HX87`, `Y2KBOX_NO_SSE_FAST`, and `Y2KBOX_NO_HSSE_JIT`):**
   Verifies five targeted configurations that independently exercise the x87 path, the
   SSE2 C-helper path with JIT disabled, the SSE2 JIT path, and combined fast paths.
   `Y2KBOX_NO_HSSE_JIT=1` disables only the `hsse_try` JIT trampolines; the SSE2
   C-helper fast paths remain available. Conversely, `Y2KBOX_NO_SSE_FAST=1`
   disables the C-helper fast paths **and also suppresses the JIT path**, because
   JIT enablement requires `sse_fast` to be enabled. Runtime
   `Y2KBOX_FP_PATH_STATS=1` counters assert the expected `hx87_fast`, `sse_fast`,
   `hsse_jit_enabled`, and `hsse_jit_fast` dispatch, while all configurations retain
   bit-identical guest checksums (`SSE=666D99E3 X87=4B27C885 ISO=FB5F2B3B`).
   The legacy `XPQEMU_NO_HX87=1` alias is also checked to disable x87 only.
2. **Stage 1 — Physical SSE/SSE2 Hardware Reference vs QEMU SoftFloat/TCG:**
   Executes the shared binary corpus (`SSECAS01`, **24,029 CI cases** across **126 ops**)
   directly on real x86 SSE/SSE2 silicon via a pure-assembly execution kernel
   (`sse_hw_ops.S`) and compares every case against `qemu-system-i386 -accel tcg -cpu xp-p4`
   with `Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1`. Stage 1 **always runs first**; if
   Stage 1 fails, Stage 2 does not run.
3. **Stage 2 — Isolated Native Host-SSE2 Fast Paths vs QEMU SoftFloat (100% Bit-Exact):**
   Re-executes the corpus with `Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=0` and the
   `hsse_try` JIT enabled (the default). It requires `sse_fast > 0`,
   `hsse_jit_fast > 0`, and `hx87_fast == 0` via `Y2KBOX_FP_PATH_STATS=1`, with
   **100% 64-byte bit-exact equality** (`memcmp == 0`, zero exemptions) across all
   24,029 cases.
4. **Stage 2a — Per-Operation Native Fast-Path Accounting & CI Gate (20 Native Ops):**
   Extracts and tests all 20 native fast-path operation forms individually (`--extract-op`):
   16 `hsse_try` JIT forms (`ADD/SUB/MUL/DIV × PS/SS/PD/SD`) and 4 native helper
   `SQRT` forms (`SQRTPS/SS/PD/SD`). Each operation is compared bit-for-bit with its
   extracted SoftFloat reference. CI requires `sse_fast > 0` for every operation,
   `hsse_jit_fast > 0` for all 16 JIT forms and `hsse_jit_fast == 0` for the 4 `SQRT`
   helper forms; it also checks `hx87_fast == 0`, exact `sse_fast + sse_soft` case
   accounting, and zero bit-exact differences.
5. **Stage 2b — Combined Fast Paths (`Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=0`) vs QEMU SoftFloat:**
   Re-executes the full corpus with x87, SSE2 helper, and `hsse_try` JIT fast paths
   enabled. It requires `sse_fast > 0`, `hsse_jit_fast > 0`, and `hx87_fast > 0`, with
   **100% bit-exact equality** across cross-unit x87/SSE2 sequences including opposing
   x87 CW vs MXCSR and x87 `#MF` recovery.

## Y2KBox Native Host-SSE2 Fast-Path Inventory

The SSE2 fast paths now have two separately controlled layers:

- **Native C-helper fast paths (`sse_fast`):** The existing `SSE_HELPER_S_FAST`
  arithmetic paths cover `ADD/SUB/MUL × PS/SS/PD/SD` (12 forms). The `SQRT × PS/SS/PD/SD`
  helpers add 4 more native forms. These remain available when the JIT layer is disabled.
- **`hsse_try` JIT trampolines (`hsse_jit_fast`):** 16 register-preserving native
  trampolines cover `ADD/SUB/MUL/DIV × PS/SS/PD/SD`. The `DIV` forms are JIT-only in
  this inventory; the `SQRT` forms use the native helper path, not `hsse_try`.
- **Control relationship:** `Y2KBOX_NO_HSSE_JIT=1` disables only the `hsse_try`
  JIT trampolines, leaving native C-helper fast paths available. `Y2KBOX_NO_SSE_FAST=1`
  disables the C-helper fast paths **and** prevents JIT activation (the JIT enable
  predicate requires `!sse_fast_off`). Thus the switches are separate controls but
  not fully orthogonal: disabling SSE fast paths also disables the JIT layer.
  `Y2KBOX_NO_HX87` controls the separate host-x87 path.
- **Counters:** `sse_fast` counts native SSE2 fast-path executions; `hsse_jit_fast`
  counts the JIT-trampoline subset. The verifier checks both independently.
- **Host MXCSR invariant:** Y2KBox never modifies the host `MXCSR` register (unlike host-x87
  `fldcw`); it relies on the x86-64 SysV/Win64 ABI invariant (`MXCSR == 0x1F80`). This
  invariant is actively stress-tested across guest `#MF` (`cpu_loop_exit` / `siglongjmp`)
  on both Linux and Windows in `SEQ_X87_MF_SSE2`.
- All other SSE/SSE2 instructions execute via QEMU SoftFloat helpers or TCG-inlined ops.

## Verified Operation Subset (126 Operations, 181 Audited Mnemonics, 24,029 CI Cases)

Every test input is constructed from explicit raw IEEE-754 bit patterns (zero host C FP
arithmetic) plus a deterministic SplitMix64 PRNG (`--seed 0x59324B4253534501`):

| Group | Ops | Verified Instructions & Coverage |
|---|---:|---|
| **A. Native Host-SSE2 Fast-Path Arithmetic** | 12 | `ADD/SUB/MUL` × `PS/SS/PD/SD`; dedicated safe-band fast-path batches + exact exponent-band boundary probes (`e=24/25, 64/65, 189/190, 253/254, 53/54, 513/514, 1533/1534, 2044/2045`) with `PE=1` & `PE=0`, all 4 rounding modes, signed-zero cancellation, NaN propagation, scalar upper-lane preservation |
| **B. SoftFloat Div, Sqrt, Min/Max & 12-bit Approx** | 20 | `DIV/SQRT/MIN/MAX` × `PS/SS/PD/SD`, `RCPPS/RCPSS/RSQRTPS/RSQRTSS`; `sqrt(-0.0)`, `min/max(±0, ∓0)`, `min/max(NaN, x)`, 12-bit approximation relative-error bound (`<= 1.5 * 2^-12`) |
| **C. FP Comparisons** | 8 | `CMPPS/CMPSS/CMPPD/CMPSD` (all 8 imm8 predicates `0..7`), `COMISS/UCOMISS/COMISD/UCOMISD` (`ZF/PF/CF` + clearing `OF/SF/AF`, QNaN vs SNaN `IE` distinction, DAZ) |
| **D. All 22 IA-32 SSE/SSE2 Conversions** | 22 | **XMM↔XMM FP (4):** `CVTPS2PD`, `CVTPD2PS`, `CVTSS2SD`, `CVTSD2SS`; **XMM↔XMM Int32 (6):** `CVTDQ2PS`, `CVTDQ2PD`, `CVTPS2DQ`, `CVTPD2DQ`, `CVTTPS2DQ`, `CVTTPD2DQ`; **GPR32↔XMM (6):** `CVTSI2SS`, `CVTSI2SD`, `CVTSS2SI`, `CVTSD2SI`, `CVTTSS2SI`, `CVTTSD2SI`; **MMX↔XMM (6):** `CVTPI2PS`, `CVTPS2PI`, `CVTTPS2PI`, `CVTPI2PD`, `CVTPD2PI`, `CVTTPD2PI`. Tests all 4 rounding modes vs truncation, `INT32_MAX`/`INT32_MIN` boundaries, out-of-range/NaN/Inf indefinite `0x80000000` + `IE`, MMX state transition (`FXSAVE` abridged `FTW=0xFF`), `EMMS` cleanup (`FTW=0x00`), and post-`EMMS` x87 stack sanity (`FSW=0x0000`) |
| **E. Logical, Shuffles, Unpacks, Loads/Stores & Masks** | 20 | `AND/ANDN/OR/XOR` (`PS`), `SHUFPS/SHUFPD`, `UNPCK{L,H}{PS,PD}`, `MOVAPS/MOVAPD/MOVDQA` (aligned), `MOVUPS/MOVUPD/MOVDQU` (unaligned `+1/+4/+8/+15`), `MOVSS/MOVSD` (reg vs mem zero-extension), `MOV{L,H}PS/MOV{LH,HL}PS/MOV{L,H}PD`, `MOVMSKPS/MOVMSKPD` |
| **F. SSE2 128-bit Packed Integer & MMX/XMM Transfer** | 20 | `PADD{B,W,D,Q}`, `PADD{S,US}{B,W}`, `PSUB{B,W,D,Q}`, `PSUB{S,US}{B,W}`, `PMULLW/PMULHW/PMULHUW/PMULUDQ`, `PMADDWD`, `PSADBW`, `PAVG{B,W}`, `PMIN/PMAX` (`UB/SW`), `PCMPEQ/PCMPGT` (`B/W/D`), `PAND/PANDN/POR/PXOR`, `PSLL/PSRL/PSRA/PSLLDQ/PSRLDQ`, `PACK*/PUNPCK*`, `PSHUF{D,LW,HW}`, `MOVD/MOVQ/MOVQ2DQ/MOVDQ2Q/PMOVMSKB/PEXTRW/PINSRW` (with MMX/EMMS verification on `MOVQ2DQ`/`MOVDQ2Q`), `ANDPD/ANDNPD/ORPD/XORPD` |
| **G. MXCSR, Traps & Cross-Unit Sequences** | 10 | `SEQ_MXCSR_RT` (`LDMXCSR`/`STMXCSR`/`FXSAVE` `mxcsr_mask`), `SEQ_MXCSR_STICKY`, `SEQ_MXCSR_VS_X87CW` (opposing x87 CW vs MXCSR), `SEQ_DAZ_FTZ` (4-way matrix), `SEQ_FAST_TRANS` (`fast -> slow -> fast`), `SEQ_ALIGN_GP` (all 9 unaligned 16B-aligned moves: `MOVAPS`/`MOVAPD`/`MOVDQA` ld+st & `MOVNTPS`/`MOVNTPD`/`MOVNTDQ` st -> `#GP(13)`), `SEQ_MXCSR_RES_GP` (reserved MXCSR -> `#GP(13)`), `SEQ_UNMASKED_XM` (all 6 exceptions -> `#XM(19)`), `SEQ_X87_MF_SSE2` (SSE2 fast -> x87 `#MF` -> SSE2 fast), `SEQ_FXSAVE_XMM` (`xmm0..xmm7` + MXCSR round-trip) |
| **H. Non-Temporal/Masked Stores, Fences & Prefetch** | 5 | `MOVNT` (`MOVNTPS`, `MOVNTPD`, `MOVNTDQ`, `MOVNTQ` + MMX/EMMS, `MOVNTI` aligned & `+1` unaligned, verifying written bytes and untouched canary neighbors), `MASKMOVDQU` (16B selective byte store), `MASKMOVQ` (8B MMX selective byte store + MMX/EMMS) across `0x00`/`0xFF`/`0x7F`/`0x80`/checkerboard/boundary masks and `0/+1/+3/+7` alignments, `FENCE` (`SFENCE`, `LFENCE`, `MFENCE` decode, store-to-load coherence, and `EFLAGS`/`MXCSR` preservation), `PREFETCH` (`PREFETCHNTA`, `PREFETCHT0`, `PREFETCHT1`, `PREFETCHT2` decode, non-faulting behavior on aligned, `+3` unaligned, and canonical `NULL`, and `EFLAGS`/`MXCSR` preservation) |
| **I. Memory-Operand FP, Immediate Shifts, Self-Aliasing, XMM Cache Pressure & SSE1/2 MMX** | 9 | `MEM_FP_ARITH` (16 memory-operand `ADD/SUB/MUL/DIV` × `PS/SS/PD/SD [mem]` variants), `MEM_FP_CMP` (8 memory-operand `MIN/MAX PS/PD` & `COMIS/UCOMIS S/D [mem]` variants), `PSHIFT_IMM` (18 immediate-count `PSLL/PSRL/PSRA W/D/Q` + `PSLLDQ/PSRLDQ` including `>=width` saturation & `gen_PSRLD_i`), `SHUF_ALIAS_MEM` (12 self-aliasing `xmm0,xmm0` & `[mem]` T04 inline `SHUFPS/PSHUF*/PUNPCK*/PACK*`), `SEQ_XMM_CACHE_PRESSURE` (straight-line 8-register `xmm0..xmm7` cache eviction & FP/mem/GPR barrier chains exercising Win64 5-reg `xmm_cache`), `MMX_SSE_INT` (16 SSE1/SSE2 64-bit MMX integer variants incl. `PSHUFW`, `PAVG*`, `PMIN/PMAX*`, `PMULHUW`, `PSADBW`, `PADDQ/PSUBQ/PMULUDQ`, `PMOVMSKB/PEXTRW/PINSRW` + `FXSAVE`/`EMMS` verify), plus Session 205 ops `SSE_OP_XMM_CACHE_ALL_OPS` (10 variants hitting every `xmm_cacheable_insn` family across `xmm0..xmm7`), `SSE_OP_SCALAR_UPPER_PRESERVE` (12 scalar `SS`/`SD` reg & mem ops asserting exact upper-96/upper-64-bit canary preservation), and `SSE_OP_UNALIGNED_MEM_OPS` (8 unaligned `+1/+3/+5/+7` scalar/packed loads, stores, and `MOVL/HPS`/`MOVL/HPD` ops) |

Tiers: `--tier fast` (25 random trials/op), `--tier ci` (100 trials/op, **24,029** total:
13,369 directed + 10,660 random; legacy 117 ops remain bit-identical against `references/intel_f6_m85_s7_xeon8273cl_ci.json`), `--tier nightly` (1,000 trials/op).

## Intentional Exclusions & Architectural Verification Limits

Audit against QEMU's `target/i386/tcg/decode-new.c.inc`, `emit.c.inc`, `ops_sse.h`, and `xp-p4` CPU definition:

| Excluded / Limited Area | QEMU Implementation | Reason for Exclusion / Scope Limit |
|---|---|---|
| `CLFLUSH` | Decoded as `NOP` (`decode-new.c.inc:500`) | Cache-line invalidation hint with memory-fault semantics on unmapped pages; out of scope for FP/SIMD differential verification. |
| `PAUSE` | `gen_helper_pause` (`emit.c.inc:3221`) | Spin-loop CPU scheduling hint; no architectural register/memory output to differentially compare. |
| 64-bit GPR forms (`CVTSI2SS/SD r64`, `CVT[T]SS/SD2SI r64`, `MOVQ r64, xmm`, `MOVNTI m64, r64`) | x86-64 long mode only | Target CPU is 32-bit IA-32 Intel Pentium 4 Northwood (`xp-p4`). |
| Legacy Pentium-MMX-only baseline ops (`PADD/PSUB` B/W/D, `PMULLW/PMULHW`, `PMADDWD`, `PACK*/PUNPCK*` on `mm0..mm7`) | Base MMX helpers in `ops_sse.h` | Pre-SSE Pentium MMX ISA; all SSE1/SSE2 64-bit MMX extensions (`PSHUFW`, `PAVGB/W`, `PMIN/MAX`, `PMULHUW`, `PSADBW`, `PADDQ/PSUBQ/PMULUDQ`, `PMOVMSKB/PEXTRW/PINSRW`, `MOVNTQ`, `MASKMOVQ`, and all 6 MMX↔XMM conversions) are verified with `EMMS` state cleanup in Groups D, H, and I. |
| Microarchitectural hints (`MOVNT*` write-combining, `PREFETCH*` cache residency, `SFENCE`/`LFENCE`/`MFENCE` multi-core weak ordering) | `MOVNT*` -> normal aligned/unaligned stores; `PREFETCH*` -> `NOP`; fences -> `tcg_gen_mb` | Single-vCPU TCG differential testing cannot observe cache hierarchy or inter-core memory reordering; tests verify legal decode, architectural memory values, alignment `#GP` faults, non-faulting hints, and register/`EFLAGS`/`MXCSR` preservation. |
| Physical Pentium 4 Northwood execution in hosted CI | Hosted GitHub Actions runners are virtualized modern x86-64 CPUs | Hosted CI verifies `modern-x86-virtualized` silicon and 32-bit IA-32 Northwood binary/ISA build safety; physical Northwood execution requires a real self-hosted Northwood machine (`--require-northwood`). |

## Resolved Stage 1 SSE/SSE2 Architectural Gaps (PR #26)

All **5 former upstream QEMU SoftFloat/TCG SSE/SSE2 gaps** (`507` baseline CI cases) were
fixed in Y2KBox and their Stage 1 exemptions have been **removed** (regressions now
hard-fail Stage 1 and are guarded by Stage 0 `--verifier-self-test`, `13/13`):

| ID | Baseline CI Cases | Post-PR #26 | Fix Summary |
|---|---:|---:|---|
| `SSE-GAP-001` | 4 | **0** | Validated reserved MXCSR bits (`31:16` against `SSE_MXCSR_MASK=0x0000FFFF`) before state mutation in `HELPER(ldmxcsr)`, `HELPER(fxrstor)`, and `HELPER(xrstor)`, raising `#GP(0)`. |
| `SSE-GAP-002` | 7 | **0** | Implemented unmasked SIMD FP `#XM(19)` (or `#UD(6)` when `CR4.OSXMMEXCPT=0`) with two-phase pre/post precedence, `UM=0` overriding `FTZ=1`, exact significand-only `PE` under unmasked overflow/underflow rebiasing, XMM/MMX/GPR/EFLAGS destination preservation, and x87->MMX state entry before `CVT*2PI`/`CVTPI2P*`. |
| `SSE-GAP-003` | 304 | **0** | Switched `env->sse_status` from `float_2nan_prop_x87` to `float_2nan_prop_ab` (first-operand NaN rule), leaving x87/MMX unchanged. |
| `SSE-GAP-004` | 20 | **0** | Flushed denormal inputs to signed zero under `MXCSR.DAZ=1` before IEEE comparison and operand selection in `MIN*`/`MAX*` helpers. |
| `SSE-GAP-005` | 172 | **0** | Flushed subnormal inputs (regardless of `DAZ`) and `|x| >= 2^126` reciprocal underflows to signed zero using a clean SoftFloat status in `RCP*`/`RSQRT*` without mutating MXCSR sticky flags. |

## Historical 12-Operation Native Host-SSE2 Helper-Path Snapshot

This table preserves the earlier 12-operation helper-only measurement; it is not the
current 20-operation Stage 2a gate. The current gate also exercises 16 `hsse_try` JIT
forms and 4 native `SQRT` helper forms, with separate `sse_fast` and `hsse_jit_fast`
accounting as described above. These historical counters were measured directly from
unmodified QEMU runtime `Y2KBOX_FP_PATH_STATS=1` in isolated SSE2 mode. Software
fallbacks (`sse_soft`) are reported separately:

| Operation | Generated Cases | Native `sse_fast` | Software `sse_soft` | Fast-Path Share | Bit-Exact |
|---|---:|---:|---:|---:|---|
| `ADDPS` | 281 | 69 | 212 | 24.6% | PASS |
| `SUBPS` | 281 | 71 | 210 | 25.3% | PASS |
| `MULPS` | 281 | 67 | 214 | 23.8% | PASS |
| `ADDSS` | 281 | 83 | 198 | 29.5% | PASS |
| `SUBSS` | 281 | 89 | 192 | 31.7% | PASS |
| `MULSS` | 281 | 73 | 208 | 26.0% | PASS |
| `ADDPD` | 276 | 71 | 205 | 25.7% | PASS |
| `SUBPD` | 276 | 81 | 195 | 29.3% | PASS |
| `MULPD` | 276 | 70 | 206 | 25.4% | PASS |
| `ADDSD` | 276 | 80 | 196 | 29.0% | PASS |
| `SUBSD` | 276 | 81 | 195 | 29.3% | PASS |
| `MULSD` | 276 | 73 | 203 | 26.4% | PASS |
| **TOTAL (12 native ops)** | **3,342** | **908** | **2,434** | **27.2%** | **PASS** |

- Full-corpus Stage 2 (isolated SSE2 fast path) across all **19,902** verified cases:
  `sse_fast=985` (908 across the 12 direct ops + 77 inside cross-unit `SEQ_FAST_TRANS` and
  `SEQ_X87_MF_SSE2`), `sse_soft=2743`, `hx87_fast=0`, **19,902/19,902 PASS** (`fnv1a64=0xa8a99b4cfc188d0a`).
- Full-corpus Stage 2b (combined fast paths): `sse_fast=985`, `hx87_fast=1858`,
  **19,902/19,902 PASS** (`fnv1a64=0xa8a99b4cfc188d0a`).

## Hardware Provenance & Pentium 4 Northwood Support

- `sse_verify --cpu-info` reports exact CPUID vendor, brand, family/model/stepping,
  raw `MXCSR_MASK`, hypervisor detection, `hw_class` (`p4-northwood-physical`,
  `modern-x86-physical`, or `modern-x86-virtualized`), and `is_northwood`.
- **Honesty policy:** Hosted GitHub Actions runners are virtualized modern x86-64 CPUs
  (`modern-x86-virtualized`) and **never** claim to be physical Intel Pentium 4 Northwood
  (`xp-p4`, Family 15 Model 2) silicon.
- **32-bit IA-32 Northwood collector audit (`check_i386_collector.sh`):** Compiles and
  links `sse_verify.c` + `sse_hw_ops.S` with `-m32 -march=pentium4 -msse2 -mno-sse3 -Wall -Wextra -Werror`
  (both non-PIC and `-fPIC`), verifying **181 real SSE/SSE2 mnemonics**, **0 SSE3/SSSE3/SSE4/AVX/`FISTTP`
  instructions**, **0 64-bit/`xmm8..15` registers**, and **0 `R_386_` relocations** in PIC mode.
- **Self-hosted Northwood job:** Gated in `.github/workflows/sse-verify-nightly.yml` behind
  `vars.Y2KBOX_NORTHWOOD_RUNNER_AVAILABLE == 'true'` (never triggered on untrusted `pull_request`
  events) and guarded by `--require-northwood`.

## Historical CI Baseline Results (`--tier ci`, seed `0x59324B4253534501`)

The captured runs in this table predate the current `24,029`-case corpus. They are preserved
for provenance and do not establish current-corpus CI results.

| Environment / Silicon | Assembly Audit | Stage 0 (Isolation) | Stage 1 (HW vs SoftFloat) | Ref Compare vs Xeon 8173M | Stage 2 / 2a (Isolated SSE2 Fast) | Stage 2b (Combined Fast) |
|---|---|---|---|---|---|---|
| **Linux x86-64 CI** (`Intel Xeon Platinum 8573C`, KVM, `modern-x86-virtualized`) | PASS (181 ops, 0 post-SSE2; IA-32 full link 0 PIC relocs) | PASS (`hx87`/`sse` independent) | **PASS** (19,395 exact/12b + 507 gaps, 0 failed; `gp=13 xm=7 mf=26`) | `exact_diffs=0, approx_diffs=0` | **19,902/19,902 PASS** (`sse_fast=985, hx87_fast=0`; all 12 native ops 67–89 hits each) | **19,902/19,902 PASS** (`sse_fast=985, hx87_fast=1858`) |
| **Windows x64 UCRT64 CI** (`Intel Xeon Platinum 8573C`, Hyper-V, `modern-x86-virtualized`) | PASS (181 ops, 0 post-SSE2) | PASS (`hx87`/`sse` independent) | **PASS** (19,395 exact/12b + 507 gaps, 0 failed; `gp=13 xm=7 mf=26`) | `exact_diffs=0, approx_diffs=0` | **19,902/19,902 PASS** (`sse_fast=985, hx87_fast=0`; all 12 native ops 67–89 hits each) | **19,902/19,902 PASS** (`sse_fast=985, hx87_fast=1858`) |

Checked-in hardware reference corpus: `xp/sseverify/references/intel_f6_m85_s7_xeon8273cl_ci.json`
(`Intel(R) Xeon(R) Platinum 8273CL`, Family 6 Model 85 Stepping 7, `21,449` cases). This is a
historical hardware capture, not the current `24,029`-case generated CI corpus. Likewise, the
`19,902`-case Stage 2 counters and the `21,449`-case Linux/Windows results below are retained
as historical run records; they must not be read as fresh results for the current corpus.

## Developer Usage

```bash
# Full verification (Isolation -> Stage 1 -> Stage 2 -> Stage 2a Per-Op -> Stage 2b)
bash xp/sseverify/run_sse_verify.sh build --tier ci

# Fast local smoke check (~25 random trials/op)
bash xp/sseverify/run_sse_verify.sh build --tier fast

# Re-run a single operation or failing case ID
bash xp/sseverify/run_sse_verify.sh build --op MULPS
bash xp/sseverify/run_sse_verify.sh build --case-id 42

# Strict Stage 1 mode (fails on all documented upstream QEMU SoftFloat/TCG gaps)
bash xp/sseverify/run_sse_verify.sh build --stage stage1 --strict-hw

# 32-bit IA-32 Pentium 4 Northwood collector build & ISA audit
bash xp/sseverify/check_i386_collector.sh build/sse-i386-audit --require-full-link

# Hardware-only capture on a physical Pentium 4 Northwood host
bash xp/sseverify/run_sse_verify.sh build --stage hw-only --require-northwood \
  --ref-out sse-hw-ref-northwood.json --ref-bin-out sse-hw-ref-northwood.bin
```

## PR #21 Directed Edge-Case Expansion

PR #21 appended `generate_pr21_edge_cases()` after all existing PR #17 cases (preserving every historical `case_id` and the 64-byte binary schema):
- **+1,228 directed edge cases** (`19,902 -> 21,130` total CI cases): f32/f64 `±1 ULP` halfway, subnormal, and overflow edges across all 4 rounding modes plus `FTZ`, `DAZ`, and `FTZ|DAZ`; `INT32_MIN/MAX ± 0.5/1` conversion boundary checks across 4 RCs; and f64->f32 narrowing representability edges.
- Cross-unit interaction, 4-page memory-boundary (`#PF`/`#GP`/canaries), long numerical sequences, metamorphic pairs, and deterministic randomized sequence verification live in `xp/fpuverify/`.

## PR #26 SSE/SSE2 Architectural Correctness Expansion & Hardening

PR #26 appended `generate_pr25_sse_regression_cases()` after `generate_pr21_edge_cases()` (preserving all `21,130` historical `case_id`s and the 64-byte binary schema):

- **+319 permanent directed regression cases** (`21,130 -> 21,449` total `--tier ci` cases: `10,789` directed + `10,660` random): universally reserved MXCSR `#GP(0)` patterns (avoiding AMD `MisalignSSE` bit 17), unmasked `#XM(19)` across `OM`/`UM`/`FTZ+UM`/`PM` and packed precedence, `SSE-GAP-003` dual-NaN payload selection across all 16 FP arithmetic ops, `SSE-GAP-004` `DAZ=1` `MIN*`/`MAX*` subnormal-vs-zero grids, and `SSE-GAP-005` `RCP*`/`RSQRT*` subnormal/overflow/NaN/unmasked-MXCSR preservation matrices.
- **Stage 0 Verifier Self-Test (`--verifier-self-test`):** 13 checks run automatically in `run_sse_verify.sh` Stage 0 pre-flight proving Stage 1 hard-fails on regressions of `SSE-GAP-001..005`, destination corruption on `#GP`/`#XM`, MXCSR flag/control drift, and EFLAGS mismatches.
- **Verified CI Results (`--tier ci`, `b27d28c`):**
  - Linux (`Intel Xeon 6975P-C`, KVM, `modern-x86-virtualized`): `STAGE0_VERIFIER_SELF_TEST 13/13`, Stage 1 **`21,449/21,449` pass (`known_gaps=0`, `failed=0`, `gp=19 xm=14 mf=26`)**, `REF_COMPARE exact_diffs=0 approx_diffs=0`, Stage 2 & 2b **`21,449/21,449`** (`sse_fast=985` / `908` per-op 12/12 nonzero, `hx87_fast=1,978`, `fnv1a64=0x9292e70abeffba0a`).
  - Windows (`AMD EPYC 9V45`, Hyper-V, `modern-x86-virtualized`): `STAGE0_VERIFIER_SELF_TEST 13/13`, Stage 1 **`21,449/21,449` pass (`known_gaps=0`, `failed=0`, `gp=19 xm=14 mf=26`)**, `REF_COMPARE exact_diffs=0 approx_diffs=4`, Stage 2 & 2b **`21,449/21,449`** (`sse_fast=985` / `908` per-op 12/12 nonzero, `hx87_fast=1,978`, `fnv1a64=0x9292e70abeffba0a`).
