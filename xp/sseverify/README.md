# Y2KBox Two-Stage SSE/SSE2 Verification Suite

This directory implements Y2KBox's **two-stage SSE/SSE2 verification infrastructure**,
modeled on the x87 verification foundation in [`xp/x87verify/`](../x87verify/README.md)
and strictly scoped to the **32-bit IA-32 Intel Pentium 4 Northwood (`xp-p4`, Family 15, Model 2)**
instruction set (**SSE + SSE2 only** — zero SSE3, SSSE3, SSE4, AVX, AVX2, or `FISTTP`
instructions, and zero x86-64-only 64-bit GPR conversion forms).

## Why Two Stages?

Comparing Y2KBox's native host-SSE2 fast path (`SSE_HELPER_S_FAST`) only against
QEMU SoftFloat proves equivalence between two software implementations, but does
**not** prove that QEMU SoftFloat itself matches real x86 SSE/SSE2 silicon.

1. **Stage 0 — Execution-Path Isolation (`Y2KBOX_NO_HX87` vs `Y2KBOX_NO_SSE_FAST`):**
   Verifies all 4 independent combinations of `(Y2KBOX_NO_HX87, Y2KBOX_NO_SSE_FAST)`
   plus legacy `XPQEMU_NO_HX87=1` (x87-only) using `xp/x87verify/sse2_isolation_probe.asm`
   and runtime `Y2KBOX_FP_PATH_STATS=1` path counters, asserting bit-identical guest
   checksums (`SSE=666D99E3 X87=4B27C885 ISO=FB5F2B3B`) and exact counter dispatch.
2. **Stage 1 — Physical SSE/SSE2 Hardware Reference vs QEMU SoftFloat/TCG:**
   Executes the shared binary corpus (`SSECAS01`, 18,159 CI cases across 108 ops)
   directly on real x86 SSE/SSE2 silicon via a pure-assembly execution kernel
   (`sse_hw_ops.S`) and compares every case against `qemu-system-i386 -accel tcg -cpu xp-p4`
   with `Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1`. Stage 1 **always runs first**; if
   Stage 1 fails, Stage 2 does not run.
3. **Stage 2 — Isolated Native Host-SSE2 Fast Path vs QEMU SoftFloat (100% Bit-Exact):**
   Re-executes the exact same corpus with `Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=0`,
   asserting `sse_fast > 0` and `hx87_fast == 0` via `Y2KBOX_FP_PATH_STATS=1`, and
   requiring **100% 64-byte bit-exact equality** (`memcmp == 0`, zero exemptions)
   across all 18,159 cases.
4. **Stage 2b — Combined Fast Paths (`NO_HX87=0 NO_SSE_FAST=0`) vs QEMU SoftFloat:**
   Re-executes the exact same corpus with both fast paths enabled, asserting
   `sse_fast > 0` and `hx87_fast > 0` and **100% bit-exact equality** across cross-unit
   x87/SSE2 sequences including opposing x87 CW vs MXCSR and x87 `#MF` recovery.

## Y2KBox Native Host-SSE2 Fast-Path Inventory

Direct audit of `target/i386/ops_sse.h` (`SSE_HELPER_S_FAST`) and
`target/i386/tcg/fpu_helper.c` (`sse_fast_ready`, `x86_sse_fast_enabled`):

- **Exactly 12 instructions** have native host-SSE2 fast paths on x86-64 hosts:
  - **SSE (6):** `ADDPS`, `SUBPS`, `MULPS`, `ADDSS`, `SUBSS`, `MULSS`
  - **SSE2 (6):** `ADDPD`, `SUBPD`, `MULPD`, `ADDSD`, `SUBSD`, `MULSD`
- **Dispatch predicate (`sse_fast_ready(env)`):**
  - `!sse_fast_off` (`Y2KBOX_NO_SSE_FAST` not enabled; independent of `Y2KBOX_NO_HX87`/`XPQEMU_NO_HX87`)
  - `(env->mxcsr & 0x7f80) == 0x1f80` (all 6 SIMD exceptions masked, RN-even rounding)
  - `(env->sse_status.float_exception_flags & float_flag_inexact) != 0` (`PE` already set)
  - Safe operand exponent bands (or `±0.0`):
    - `f32` add/sub: `e ∈ [25, 253]`; `f32` mul: `e ∈ [65, 189]`
    - `f64` add/sub: `e ∈ [54, 2044]`; `f64` mul: `e ∈ [514, 1533]`
- **Host MXCSR invariant:** Y2KBox never modifies the host `MXCSR` register (unlike host-x87
  `fldcw`); it relies on the x86-64 SysV/Win64 ABI invariant (`MXCSR == 0x1F80`). This
  invariant is actively stress-tested across guest `#MF` (`cpu_loop_exit` / `siglongjmp`)
  on both Linux and Windows in `SEQ_X87_MF_SSE2`.
- All other SSE/SSE2 instructions (`DIV*`, `SQRT*`, `MIN/MAX*`, `RCP*`, `RSQRT*`, `CMP*`,
  `COMIS*/UCOMIS*`, conversions, logical/shuffles/moves, packed integer ops) run via
  QEMU SoftFloat helpers or TCG-inlined ops (`MO_ALIGN_16` enforces `#GP` on aligned moves).

## Instruction & Scenario Coverage (108 Operations, 18,159 CI Cases)

Every test input is constructed from explicit raw IEEE-754 bit patterns (zero host C FP
arithmetic) plus a deterministic SplitMix64 PRNG (`--seed 0x59324B4253534501`):

| Group | Ops | Coverage |
|---|---:|---|
| **A. Native Host-SSE2 Fast-Path Arithmetic** | 12 | `ADD/SUB/MUL` × `PS/SS/PD/SD`; exact `sse_fast` exponent-band boundary probes (`e=24/25, 64/65, 189/190, 253/254, 53/54, 513/514, 1533/1534, 2044/2045`) with `PE=1` & `PE=0`, all 4 rounding modes, signed-zero cancellation, NaN propagation, scalar upper-lane preservation |
| **B. SoftFloat Div, Sqrt, Min/Max & 12-bit Approx** | 20 | `DIV/SQRT/MIN/MAX` × `PS/SS/PD/SD`, `RCPPS/RCPSS/RSQRTPS/RSQRTSS`; `sqrt(-0.0)`, `min/max(±0, ∓0)`, `min/max(NaN, x)`, 12-bit approximation relative-error bound (`<= 1.5 * 2^-12`) |
| **C. FP Comparisons** | 8 | `CMPPS/CMPSS/CMPPD/CMPSD` (all 8 imm8 predicates `0..7`), `COMISS/UCOMISS/COMISD/UCOMISD` (`ZF/PF/CF` + clearing `OF/SF/AF`, QNaN vs SNaN `IE` distinction, DAZ) |
| **D. All 18 IA-32 Conversions** | 18 | `CVT{PS2PD,PD2PS,SS2SD,SD2SS,DQ2PS,DQ2PD,SI2SS,SI2SD,PS2DQ,PD2DQ,SS2SI,SD2SI}`, `CVTT{PS2DQ,PD2DQ,SS2SI,SD2SI}`, `CVTPI2PS`, `CVTPS2PI` (with `EMMS` cleanup); `INT32_MAX`/`INT32_MIN` boundaries, indefinite `0x80000000`, all 4 RC modes vs truncation |
| **E. Logical, Shuffles, Unpacks, Loads/Stores & Masks** | 20 | `AND/ANDN/OR/XOR` (`PS`), `SHUFPS/SHUFPD`, `UNPCK{L,H}{PS,PD}`, `MOVAPS/MOVAPD/MOVDQA` (aligned), `MOVUPS/MOVUPD/MOVDQU` (unaligned `+1/+4/+8/+15`), `MOVSS/MOVSD` (reg vs mem zero-extension), `MOV{L,H}PS/MOV{LH,HL}PS/MOV{L,H}PD`, `MOVMSKPS/MOVMSKPD` |
| **F. SSE2 128-bit Packed Integer & Double Logical** | 20 | `PADD{B,W,D,Q}`, `PADD{S,US}{B,W}`, `PSUB{B,W,D,Q}`, `PSUB{S,US}{B,W}`, `PMULLW/PMULHW/PMULHUW/PMULUDQ`, `PMADDWD`, `PSADBW`, `PAVG{B,W}`, `PMIN/PMAX` (`UB/SW`), `PCMPEQ/PCMPGT` (`B/W/D`), `PAND/PANDN/POR/PXOR`, `PSLL/PSRL/PSRA/PSLLDQ/PSRLDQ`, `PACK*/PUNPCK*`, `PSHUF{D,LW,HW}`, `MOVD/MOVQ/PMOVMSKB/PEXTRW/PINSRW`, `ANDPD/ANDNPD/ORPD/XORPD` |
| **G. MXCSR, Traps & Cross-Unit Sequences** | 10 | `SEQ_MXCSR_RT` (`LDMXCSR`/`STMXCSR`/`FXSAVE` `mxcsr_mask`), `SEQ_MXCSR_STICKY`, `SEQ_MXCSR_VS_X87CW` (opposing x87 CW vs MXCSR), `SEQ_DAZ_FTZ` (4-way matrix), `SEQ_FAST_TRANS` (`fast -> slow -> fast`), `SEQ_ALIGN_GP` (unaligned `MOVAPS/MOVAPD/MOVDQA` -> `#GP`), `SEQ_MXCSR_RES_GP` (reserved MXCSR -> `#GP`), `SEQ_UNMASKED_XM` (all 6 exceptions -> `#XM`), `SEQ_X87_MF_SSE2` (SSE2 fast -> x87 `#MF` -> SSE2 fast), `SEQ_FXSAVE_XMM` (`xmm0..xmm7` + MXCSR round-trip) |

Tiers: `--tier fast` (25 random trials/op), `--tier ci` (100 trials/op, **18,159** total:
8,239 directed + 9,920 random), `--tier nightly` (1,000 trials/op).

## Documented Upstream QEMU SoftFloat/TCG Stage 1 Gaps

Stage 1 empirically identified **5 narrow upstream QEMU SoftFloat/TCG architectural gaps**
(all confirmed directly in QEMU's source code and tracked with tight per-lane predicates;
passing `--strict-hw` turns all 5 into Stage 1 failures):

| ID | CI Cases | Root Cause in Upstream QEMU |
|---|---:|---|
| `SSE-GAP-001` | 4 | `HELPER(ldmxcsr)` (`target/i386/tcg/fpu_helper.c:4375`) does not validate reserved high MXCSR bits or raise `#GP(0)`. |
| `SSE-GAP-002` | 7 | Upstream QEMU TCG never delivers unmasked `#XM` (vector 19) traps; it records sticky MXCSR flags only. |
| `SSE-GAP-003` | 304 | Upstream QEMU `target/i386/tcg/fpu_helper.c:181` contains an explicit `TODO` setting `set_float_2nan_prop_rule(float_2nan_prop_x87, &env->sse_status)` (x87 larger-significand rule) instead of `float_2nan_prop_ab` (SSE/SSE2 first-operand rule per Intel SDM Vol. 1 §4.8.3.5). |
| `SSE-GAP-004` | 23 | Upstream QEMU `target/i386/ops_sse.h:523-526` `FPU_MIN`/`FPU_MAX` returns the raw un-flushed subnormal operand when `MXCSR.DAZ=1` instead of flushing subnormal inputs to `±0.0`. |
| `SSE-GAP-005` | 178 | Upstream QEMU `target/i386/ops_sse.h:1080-1126` `RCP*`/`RSQRT*` evaluates exact `float32_div`/`float32_sqrt` without flushing subnormal source inputs to `±0.0` -> `±Inf` (Intel SDM Vol. 2). |

## Hardware Provenance & Pentium 4 Northwood Support

- `sse_verify --cpu-info` reports exact CPUID vendor, brand, family/model/stepping,
  raw `MXCSR_MASK`, hypervisor detection, `hw_class` (`p4-northwood-physical`,
  `modern-x86-physical`, or `modern-x86-virtualized`), and `is_northwood`.
- **Honesty policy:** Hosted GitHub Actions runners are virtualized modern x86-64 CPUs
  (`modern-x86-virtualized`) and **never** claim to be physical Intel Pentium 4 Northwood
  (`xp-p4`, Family 15 Model 2) silicon.
- **32-bit IA-32 Northwood collector audit (`check_i386_collector.sh`):** Compiles and
  links `sse_verify.c` + `sse_hw_ops.S` with `-m32 -march=pentium4 -msse2 -mno-sse3 -Wall -Wextra -Werror`
  (both non-PIC and `-fPIC`), verifying **160 real SSE/SSE2 mnemonics**, **0 SSE3/SSSE3/SSE4/AVX/`FISTTP`
  instructions**, **0 64-bit/`xmm8..15` registers**, and **0 `R_386_` relocations** in PIC mode.
- **Self-hosted Northwood job:** Gated in `.github/workflows/sse-verify-nightly.yml` behind
  `vars.Y2KBOX_NORTHWOOD_RUNNER_AVAILABLE == 'true'` (never triggered on untrusted `pull_request`
  events) and guarded by `--require-northwood`.

## Verified CI Baseline Results (`--tier ci`, seed `0x59324B4253534501`)

| Environment / Silicon | Assembly Audit | Stage 0 (Isolation) | Stage 1 (HW vs SoftFloat) | Ref Compare vs Xeon 8173M | Stage 2 (Isolated SSE2 Fast) | Stage 2b (Combined Fast) |
|---|---|---|---|---|---|---|
| **Linux x86-64 CI** (`Intel Xeon 6975P-C`, F6 M173 S1, KVM) | PASS (160 ops, 0 post-SSE2; IA-32 full link 0 PIC relocs) | PASS (`hx87`/`sse` independent) | **PASS** (17,643 exact/12b + 516 gaps, 0 unexpected; `gp=10 xm=7 mf=26`) | `exact_diffs=0, approx_diffs=0` | **18,159/18,159 PASS** (`sse_fast=424, hx87_fast=0`) | **18,159/18,159 PASS** (`sse_fast=424, hx87_fast=164`) |
| **Windows x64 CI** (`AMD EPYC 7763`, F25 M1 S1, Microsoft Hv, UCRT64) | PASS (160 ops, 0 post-SSE2) | PASS (`hx87`/`sse` independent) | **PASS** (17,643 exact/12b + 516 gaps, 0 unexpected; `gp=10 xm=7 mf=26`) | `exact_diffs=0, approx_diffs=4` (`RCP*`/`RSQRT*` LUTs) | **18,159/18,159 PASS** (`sse_fast=424, hx87_fast=0`) | **18,159/18,159 PASS** (`sse_fast=424, hx87_fast=164`) |

Checked-in hardware reference corpus: `xp/sseverify/references/intel_f6_m85_s4_xeon8173m_ci.json`
(`Intel(R) Xeon(R) Platinum 8173M`, Family 6 Model 85 Stepping 4).

## Developer Usage

```bash
# Full verification (Isolation -> Stage 1 -> Stage 2 -> Stage 2b)
bash xp/sseverify/run_sse_verify.sh build --tier ci

# Fast local smoke check (~25 random trials/op)
bash xp/sseverify/run_sse_verify.sh build --tier fast

# Re-run a single operation or failing case ID
bash xp/sseverify/run_sse_verify.sh build --op ADDPS
bash xp/sseverify/run_sse_verify.sh build --case-id 42

# Strict Stage 1 mode (fails on all documented upstream QEMU SoftFloat/TCG gaps)
bash xp/sseverify/run_sse_verify.sh build --stage stage1 --strict-hw

# 32-bit IA-32 Pentium 4 Northwood collector build & ISA audit
bash xp/sseverify/check_i386_collector.sh build/sse-i386-audit --require-full-link

# Hardware-only capture on a physical Pentium 4 Northwood host
bash xp/sseverify/run_sse_verify.sh build --stage hw-only --require-northwood \
  --ref-out sse-hw-ref-northwood.json --ref-bin-out sse-hw-ref-northwood.bin
```
