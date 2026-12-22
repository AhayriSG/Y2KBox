# Y2KBox Unified x87 / MMX / SSE / SSE2 Interaction, Memory-Boundary & Sequence Verification (`xp/fpuverify`)

Added in **PR #21**, `xp/fpuverify/` extends the PR #15–18 verification foundation directly within the same standalone C11 + pure-assembly (`.S`) + `objdump` audit + 32-bit Multiboot (`nasm -fbin` via `-kernel`/`-initrd`/`isa-debugcon 0x402`/`isa-debug-exit 0xf4`) execution model.

## Architecture & Guarantees

1. **Complete IA-32 FP/SIMD Architectural State Capture (`FPUSeqResult`, 384 bytes):**
   - Captures all 8 x87/MMX registers (`ST0..ST7` / `MM0..MM7`), all 8 IA-32 SSE/SSE2 registers (`XMM0..XMM7`), `cw_before`, `cw_after`, `sw_after`, full 16-bit Tag Word `tw_after`, abridged 8-bit `ftw_after`, `top_after`, `mxcsr_before`, `mxcsr_after`, mid-sequence snapshots (`cw_mid`, `sw_mid`, `tw_mid`, `mxcsr_mid`), `eflags` (`CF|PF|ZF`), conditional branch trace bitmask (`JA`/`JB`/`JE`/`JP`), GPR integer conversion output, 64-byte output memory window, 3-bit canary integrity flags, host `FCW`/`MXCSR` cleanliness flags, and raw + normalized fault metadata.
   - **Non-Contaminating Capture Order:** `FXSAVE` executes **first** (zero side effects on `FCW`, capturing exact `cw_after`, `sw_after`, `ftw_after`, `mxcsr_after`, `ST0..ST7`, and `XMM0..XMM7`). `FNSTENV` executes **only after** `FXSAVE` solely to extract the full 16-bit Tag Word `tw_after` (`CW` is never read after `FNSTENV`). Mid-sequence `SNAP_MID` similarly runs `FXSAVE` -> `FNSTENV` -> `FLDCW` restore.
   - **Explicitly Documented Exclusions:**
     - `XMM8..XMM15` (64-bit-only; absent in 32-bit IA-32 `xp-p4` / 32-bit Windows XP).
     - `FIP`/`FDP`/`FOP` instruction/data pointers (address-dependent between host and 32-bit guest).
     - Reserved `FXSAVE` padding bytes.
     - Architecturally undefined `SW.C0`/`C2`/`C3` bits on non-compare arithmetic (compare flags are explicitly verified via `eflags` and `branch_trace`; `SW.C1` is checked when `SW.SF=1`).
     - Raw payload bytes of x87 stack slots when both sides agree `TW` marks those slots empty (`tag == 3`).

2. **4-Page Memory Arena & 32-Bit Identity Paging (`CR0.PG=1`, `CR0.WP=1`):**
   - Guest reserves all static BSS (page directory, 32 identity page tables covering `0x00000000..0x07FFFFFF` = 128 MB, `pt_arena`, backing pages, IDT) via Multiboot `bss_end_addr = _bss_end` and verifies at boot that `mod_start >= _bss_end && mod_end <= 0x08000000` before enabling paging.
   - Disjoint 4-page arena mapped at `ARENA_VA = 0x40000000` (and mirrored on Linux via `mmap`/`mprotect`, on Windows via `VirtualAlloc`/`VirtualProtect`):
     - **Page 0 (`+0x0000`):** Present, RW — leading 64B canary (`0xA5`), aligned & unaligned slots, Page 0 trailing 64B canary (`0x5A`).
     - **Page 1 (`+0x1000`):** Present, RW — adjacent mapped page for valid `Page 0 -> Page 1` crossings and Page 1 trailing 64B canary (`0x5A`).
     - **Page 2 (`+0x2000`):** Not Present (`P=0` / `PROT_NONE` / `PAGE_NOACCESS`) — unmapped guard page (`#PF` on read, write, or `Page 1 -> Page 2` crossing).
     - **Page 3 (`+0x3000`):** Present, Read-Only (`R/W=0` + `CR0.WP=1` / `PROT_READ` / `PAGE_READONLY`, pre-filled with `0x3C`) — reads succeed; writes raise `#PF` without modifying data.

3. **Subprocess-Isolated Host Fault Handling:**
   - Potentially faulting native cases (`FPU_CASE_ISOLATE_HOST`) execute in isolated worker subprocesses (`fork`/`waitpid` + `sigaction` on Linux; `CreateProcessA --run-hw-isolated-case` + VEH on Windows) so a native fault cannot abort the verification campaign.
   - Records execution origin (`guest-qemu`, `host-linux`, `host-windows`), raw OS signal/exception or guest IDT vector + `CR2`/error code, and normalized fault class separately. Unexpected faults always fail.

4. **Mandatory Stage 0 Executor Self-Validation (Before Randomized Testing):**
   - Verifies `FXSAVE`+`FNSTENV` non-contamination (`CW=0x037E` preserved), `SNAP_MID` non-contamination, exact hand-computed 8-register arithmetic, positive and negative `#PF` (with `CR2` & error code), `#GP`, `#MF`, `#XM`, canary integrity, and host `FCW`/`MXCSR` cleanliness on both native hardware and QEMU SoftFloat.

5. **4-Configuration QEMU Differential Verification & Deterministic Replay:**
   - SoftFloat `(1,1)` (`hx87_fast==0, sse_fast==0`)
   - Isolated Host-x87 Fast Path `(0,1)` (`hx87_fast>0, sse_fast==0`, 100% bit-exact vs SoftFloat)
   - Isolated Host-SSE2 Fast Path `(1,0)` (`hx87_fast==0, sse_fast>0`, 100% bit-exact vs SoftFloat)
   - Combined Fast Paths `(0,0)` (`hx87_fast>0, sse_fast>0`, 100% bit-exact vs SoftFloat + metamorphic pair checks)
   - Double-run deterministic replay check on Combined Fast Paths (100% bit-exact)

## Coverage Inventory

- **Stage 0 (`SELF_VALIDATE`):** 16 executor, capture, fault-delivery, negative-control, and canary checks.
- **2.B All 12 Mixed-Instruction Interaction Families:** load/arith/store/reload/cmp, RC switching, PC switching (24/53/64-bit), x87 arith -> `FIST`/`FISTP`, x87 compare -> conditional branch trace, stack ops + arith/stores, MMX -> `EMMS` -> x87, SSE -> `LDMXCSR` -> SSE, SSE/MMX/x87 conversions, interleaved x87+SSE independence, fast-path + SoftFloat interleaving, and `FNSTENV`/`FNSAVE`/`FXSAVE` round-trips + continued arithmetic.
- **2.C / 2.D Exceptions & Host State (`EXCP_RECOVERY`):** unmasked/masked `#MF`, PR #16 Windows host-CW persistence sequence, stack overflow/underflow, empty-register ops, `#XM`, reserved-bit `LDMXCSR` (`SSE-GAP-001`), MXCSR sticky flag persistence/clearing, 80-bit pseudo-denormal/NaN payload propagation, and env save/restore around exception transitions.
- **2.E Memory Boundaries (`MEM_BOUNDARY`):** 16/32/64/80/128-bit widths across aligned Page 0, unaligned Page 0, valid `Page 0 -> Page 1` crossings, unaligned 16B `#GP`, Guard Page 2 & `Page 1 -> Page 2` crossing `#PF`, Read-Only Page 3 reads (pass) and writes (`#PF`), and 64-byte canaries.
- **2.F Long Numerical Sequences (`LONG_NUMERICAL`):** 64–256 step repeated accumulation/drift, catastrophic cancellation, gradual subnormal/overflow approach, and RC/PC cycling.
- **2.G Metamorphic Invariants (`METAMORPHIC`):** `FNSAVE`/`FXSAVE` round-trip identity pairs, x87-only/SSE-only unrelated-register preservation, and exact algebraic equivalence pairs.
- **MMX Architectural Regressions (Strict HW, PR #22):** Permanent strict-hardware checks verifying `0xFFFF` x87 exponent fill on written MMX registers only (including `MOVQ`, `MOVD`, `PINSRW`, `CVT*2PI`, `MOVDQ2Q`, and read-only store preservation) and precise `#PF` fault state (`TOP`/`FTW`/`TW`/`ST0..ST7` unchanged across faulting `MOVQ`, `MOVNTQ`, and `MOVD` stores and loads). Note: on some Intel silicon (Intel errata AAJ40/BS12/BV19/BA49 family, observed on Intel Xeon 6973P-C), a faulting MMX store clears host `SW.TOP` to `0` while keeping `FTW`/`TW`/`SW[10:0]` and physical `R0..R7` unchanged; AMD EPYC and Intel SDM preserve `TOP`, `FTW`, and `TW`. Stage 1 still requires exact `FTW != 0xFF`, `TW`, `SW[10:0]`, and physical `R0..R7` match (so unpatched QEMU `FPU-GAP-002` fails on both Intel and AMD) and transparently reports `STAGE1_HOST_QUIRKS intel_mmx_store_pf_top0` when observed on an Intel host.
- **x87 Stack Underflow/Overflow Architectural Regressions & Verifier Hardening (PR #23):**
  - Removed the Stage 1 `GAP-012` comparator short-circuit completely: all stack-fault cases now undergo full architectural state comparison (`ST0..ST7`, `SW` including `SF`/`IE`/`C1`/`TOP`, `TW`, `FTW`, `TOP`, mid-sequence snapshots, `EFLAGS`, `branch_trace`, `gpr_out`, `XMM0..XMM7`, `MXCSR`, and `mem_out`), and `GAP-007` is explicitly guarded against `SW.SF != 0` so unmasked `#IS` never hides behind `GAP-007`.
  - **Stage 0 Verifier Self-Test (`STAGE0_VERIFIER_SELF_TEST`, `--verifier-self-test`):** 19 negative comparator tests inject stack-fault corruptions (wrong `SF`/`IE`/`C1`/`TOP`, stale `ST(i)` payload instead of QNaN Indefinite, unmasked `#IS` clobbering destination/memory/TOP, missing `#IS` on `FCMOVcc`, post-overflow `C1` left set after `FINCSTP`/`FDECSTP`/`FFREE`, `MMX`-without-`EMMS` overflow, `#PF`-before-`#IS` ordering) and assert every corruption returns `S1_FAIL`.
  - **Independent Architectural x87 Stack Model (`STAGE1_STACK_MODEL`):** Replays every sequence's architectural stack occupancy (`TOP` + 8-bit `valid` slot map across `FLDCW`, `FNCLEX`, x87 ALU/unary/stack/load/store/compare/`FFREE`/`FINCSTP`/`FDECSTP`, `MMX`, `EMMS`, and SSE-x87 bridge steps, stopping before `fault_step` on faulting cases) and verifies 100% agreement (`fp=0, fn=0`) between predicted live `SW.SF` (`sf_live`) and hardware `SW.SF` (`10,882 / 10,882` on `--tier extended`). The summary reports two distinct, mutually exclusive partitions of the same `sf_live` set (`10,882` cases): by first stack fault (`uf_first=10,123` + `of_first=759` = `10,882`) and by sequence-wide fault kinds (`uf_only=10,045` + `of_only=717` + `both=120` = `10,882`, where `both` comprises `78` UF-first and `42` OF-first sequences).
  - **Directed Strict Stack Regressions (`STAGE1_STACK_STRICT`):** 94 permanent strict-hardware cases (`50,087` total extended cases: `407` directed + `49,680` random) covering masked and unmasked stack underflow/overflow across inline TCG, host-x87 fast paths, and SoftFloat helpers, `FLD ST(i)` underflow-over-overflow precedence, 2-output `FPTAN`/`FSINCOS`/`FXTRACT`, unconditional `FCMOVcc` empty-slot checks, `MMX`-without-`EMMS` push overflow, `MMX` -> `EMMS` -> underflow, `FINCSTP`/`FDECSTP`/`FFREE` `C1`-clearing vs `FCOMI`/`FUCOMI` `C1`-preservation, `FNCLEX` recovery, and `#PF`-before-`#IS` atomicity.
- **Historical intermediate x87 correctness snapshot (PR #24; superseded by PR #28 below):**
  - Removed Stage 1 exemptions for `fpuverify GAP-002/003` (`FRNDINT`/`FPREM` under `PC!=64`), `fpuverify GAP-006` (`SW.DE` denormal flag), `fpuverify GAP-007` (unmasked `#MF` destination/stack overwrite), and `fpuverify GAP-013` (`FSCALE` 2-NaN tie-break), dropping all four to `0` (`49,806` strict passes / `313` remaining known upstream gaps / `0` failures on `--tier extended`).
  - Expanded `STAGE0_VERIFIER_SELF_TEST` from `19` to `23` (`+4` negative tests verifying that `GAP-002/003`, `GAP-006`, `GAP-007`, and `GAP-013` regressions now hard-fail with `S1_FAIL`) and appended `+32` directed multi-instruction x87 regressions (`50,087 -> 50,119` total extended cases: `439` directed + `49,680` random).
  - Remaining documented known gaps in `--tier extended` (`313` total): `fpuverify GAP-001(c1_roundup)` (`167`, up from `115` because `52` cases previously masked by higher-priority `GAP-002/003` and `GAP-006` now pass every check except `SW.C1`), `fpuverify GAP-005/009(trans)` (`4`), and out-of-scope `SSE-GAP-001..003` (`142`: `1` `LDMXCSR`, `2` `#XM`, `139` dual-NaN including cross-width XMM->x87 bridged cascades).
- **Historical intermediate SSE/SSE2 correctness snapshot (PR #26; superseded by PR #28 below):**
  - Removed all Stage 1 exemptions for `fpuverify SSE-GAP-001` (reserved `LDMXCSR` `#GP`), `SSE-GAP-002` (unmasked `#XM`), `SSE-GAP-003` (2-NaN first-operand propagation + XMM->x87/cross-width cascades), and `SSE-GAP-004` (`DAZ=1` `MIN`/`MAX`), dropping all four to **`0`** (`49,979` strict passes / `171` remaining known x87 gaps / `0` failures on `--tier extended`).
  - Tightened `SV-13` in `STAGE0_SELF_VALIDATE` (`16/16`) to strictly require `#XM` on QEMU SoftFloat; expanded `STAGE0_VERIFIER_SELF_TEST` from `23` to `27` (`+4` negative tests proving `SSE-GAP-001..004` regressions now hard-fail with `S1_FAIL`).
  - Appended `+31` directed PR #26 SSE/cross-unit regressions after the random loop (`50,119 -> 50,150` total extended cases: `470` directed + `49,680` random, preserving all `0..50,118` historical `case_id`s).
  - Remaining documented known gaps in `--tier extended` (`171` total, **0 SSE gaps**): `fpuverify GAP-001(c1_roundup)` (`167`) and `fpuverify GAP-005/009(trans)` (`4`).
- **Remaining x87 Precision Regressions & Hardening (PR #28):**
  - Removed the final Stage 1 exemptions for `fpuverify GAP-001(c1_roundup)` and `fpuverify GAP-005/009(trans)`, actively enforced `SW.C1` on all non-transcendental rounding sequences (both `sw_after` and `sw_mid`) and `SW.C2` on `FSIN`/`FCOS` sequences, and tightened finite-inexact transcendental tolerance from `8192` to `<= 2` extended ULPs.
  - Expanded `STAGE0_VERIFIER_SELF_TEST` from `27` to `29` (`+2` negative tests proving `GAP-001` missing `SW.C1` and `GAP-005` 53-bit `FSIN` deviation now hard-fail with `S1_FAIL`).
  - Appended `+20` directed PR #28 precision regressions after PR #26 (`50,150 -> 50,170` total extended cases: `490` directed + `49,680` random, preserving all `0..50,149` historical `case_id`s).
  - Hosted Linux and Windows CI (`--tier extended`) achieved `50,170 / 50,170` Stage 1 pass, `0` known gaps, `0` failures, and `50,170 / 50,170` bit-exact Stage 2 equivalence on PR #28.
- **Session 205 JOTR, MMX 32-Bit Page-Edge, XMM-Cache Burst & 80-Bit Trig Sequence Expansion (`31` ops, `140` audited mnemonics; historical pre-Session-208 baseline):**
  - Added `FSEQ_OP_X87_TRIG = 30` (`FSIN`, `FCOS`, `FSINCOS`, `FPTAN`) for mixed x87/SSE/MMX sequences, expanded `FSEQ_OP_MMX_ALU` (`a=12..21`, adding `PSHUFW`, `PMULHW`, `PMULHUW`, `PMADDWD`, `PACKUSWB`, `PACKSSDW`, `PUNPCKHWD`, and **32-bit `PUNPCKL{BW,WD,DQ} m32`**), and expanded `FSEQ_OP_SSE_SHUF_INT` (`a=8..11`, adding straight-line 8-register `xmm0..xmm7` `xmm_cache` bursts interleaved with `PSHUF*/PACK*/PUNPCK*`, MMX, and x87).
  - Appended `gen_session205_jotr_and_mmx_suite()` (`+478` directed cases -> **`2,648`** CI cases: `968` directed + `1,680` random; **`50,648`** extended cases: `968` directed + `49,680` random, preserving all `0..50,169` historical `case_id`s): exercises 32-bit `PUNPCKL{BW,WD,DQ} m32` at exact `0x1FFC` (valid 4-byte read on Page 1 -> `EMMS` reached, `0` fault) vs. `0x1FFD` (1-byte overflow onto Guard Page 2 -> `#PF` with `CR2=0x2000`), `FSIN`/`FCOS`/`FSINCOS`/`FPTAN` interleaved with `FLDCW` `PC`/`RC` toggles and `FXSAVE`/`FNSAVE`, 8-register `xmm_cache` eviction bursts across MMX/`EMMS`/x87 boundaries, and JOTR-style mixed `MMX -> EMMS -> x87 -> SSE2` pipelines.
- **Session 208 Multi-Cycle Cross-Unit, Guard-Page Edge & Randomized Stress Expansion:**
  - Added `gen_session208_verification_expansion()` after the Session 205 generator, preserving all earlier case IDs. It contributes **128 directed multi-cycle MMX -> EMMS -> x87 -> SSE2 -> MMX -> EMMS -> x87 cases** across x87 control-word, MXCSR, and conversion combinations, plus **16 directed memory-boundary cases** covering legal Page 1 accesses and one-byte-over guard-page `#PF` edges.
  - Adds tier-scaled cross-unit randomized stress: **200** cases for `fast`, **1,500** for `ci`, **3,000** for `nightly`, and **4,000** for `extended`.
  - The resulting source-derived totals are **4,292 CI cases** (`1,112` directed + `3,180` random) and **54,792 extended cases** (`1,112` directed + `53,680` random). These totals are calculated from the checked-in generator additions; they are **not represented here as freshly executed verifier results**.

- **3. Deterministic Randomized Sequences (`RANDOM_SEQ`):** Seeded SplitMix64 generator (`fast`: 250, `ci`: 1,680, `nightly`: 9,680, `extended`: 49,680 per seed). Standard PR and `main` CI (`.github/workflows/build.yml`) runs `--tier extended` (`54,792` cases: `1,112` directed + `53,680` random, based on the current generator) automatically on Linux and Windows; `.github/workflows/fpu-interaction-nightly.yml` runs a longer multi-seed soak campaign (`--tier extended --extra-seeds 3`, ~200k cases by default).

## Usage & Reproducing / Minimizing Failures

The current generator includes the Session 208 expansion above. Its `4,292` CI and `54,792`
extended totals are source-derived counts; consult actual runner output/CI artifacts before
claiming a particular run passed.

```bash
# Run Stage 0 verifier self-test standalone (29 negative comparator checks)
build/fpuverify-work/fpu_verify --verifier-self-test

# Run standard PR CI extended tier locally (54,792 source-derived cases; not a recorded run)
bash xp/fpuverify/run_fpu_verify.sh build --tier extended

# Run nightly or extended (54.8k source-derived large deterministic stress campaign)
bash xp/fpuverify/run_fpu_verify.sh build --tier nightly --seed 0x20260421CAFEBABE
bash xp/fpuverify/run_fpu_verify.sh build --tier extended --seed 0x20260421CAFEBABE --extra-seeds 1

# Decode and extract a single failing case ID
build/fpuverify-work/fpu_verify --replay-case build/fpuverify-work/cases.bin --case-id 42 --out repro_42.bin

# Automatically delta-minimize a failing case (shrinks repeat_count, steps, and operands)
build/fpuverify-work/fpu_verify --minimize-case build/fpuverify-work/cases.bin --case-id 42 \
  --qemu build/qemu-system-i386 --guest build/fpuverify-work/fpu_guest.bin \
  --mode stage2-comb --out min_repro_42.bin
```
