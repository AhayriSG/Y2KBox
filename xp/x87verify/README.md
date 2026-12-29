# Y2KBox Two-Stage x87/FPU Hardware Verification and Differential Testing

This directory implements Y2KBox's independently grounded, two-stage x87/FPU verification infrastructure, designed in response to the diagnostic and correctness lessons from PR #12 (`F1 Challenge '99–'02` and `Joint Operations: Typhoon Rising` regressions) and expanded in PR #16 to cover broader x87 instruction families, raw 80-bit operand encodings, exception/control-word behavior, recoverable `#MF` traps, and environment save/restore sequences.

---

## 1. Pre-Implementation Audit Summary

Prior to this infrastructure, Y2KBox relied on `xp/bench/x87cmp.sh` + `xp/bench/x87diff_ops.asm`:

- **What existed:** 46 x87 operations across 12 masked control words (`PC={24,53,64} × RC={RN,RD,RU,RZ}`, `EM=0x3F`), LCG-randomized operands, and opaque 32-bit FNV-1a checksums comparing default fast-path execution against `XPQEMU_NO_HX87=1`.
- **Critical limitations found during audit:**
  1. **No physical hardware grounding:** Comparing host-x87 fast paths against QEMU SoftFloat only establishes self-consistency between two emulator paths; it does not prove QEMU SoftFloat matches real x87 hardware.
  2. **Combined kill switch (`XPQEMU_NO_HX87=1`):** `sse_fast_ready()` in `target/i386/tcg/fpu_helper.c` gated on `!hx87_off`, disabling **both** native host-x87 and native host-SSE2 fast paths simultaneously. This prevented isolating whether a game regression came from x87 or SSE2. In addition, `getenv("XPQEMU_NO_HX87") != NULL` treated even `XPQEMU_NO_HX87=0` as disabled.
  3. **Missing instruction & control-word coverage:** No transcendentals (`FSIN`, `FCOS`, `FSINCOS`, `FPTAN`, `FPATAN`, `F2XM1`, `FYL2X`, `FYL2XP1`, `FSCALE`, `FXTRACT`), no `FPREM`/`FPREM1`, no `FBLD`/`FBSTP`, no `FXAM`, no `FILD m16/m64` or `FIST`/`FISTP`, no popping arithmetic/comparisons, no stack wrap/overflow/underflow or `FFREE`/`FINCSTP`/`FDECSTP`, no environment save/restore (`FNSTENV`/`FLDENV`, `FNSAVE`/`FRSTOR`), no recoverable `#MF` `FWAIT`/`FINIT` trap checks, no reserved `PC=01`, and no directed edge-case corpus (such as Xemu-Symphony issue #2883 exact `FLD m64` under `PC=24`).
  4. **Opaque failure diagnostics:** Checksum mismatches reported only `DIFF <op> soft=<hex> fast=<hex>` with no operands, control word, 80-bit results, status/tag words, CPU identity, seed, or single-case rerun mechanism.
  5. **Audited QEMU SoftFloat baseline gaps on `main`:** Without altering emulator semantics in verification-only changes, Stage 1 independently surfaced concrete upstream QEMU SoftFloat / `fpu_helper.c` discrepancies relative to physical x87 silicon (detailed in Section 3 below).

---

## 2. Two-Stage Verification Architecture

Execution order is strictly enforced (`Pre-flight Isolation -> Stage 1 -> Stage 2`). Stage 2 never runs if Stage 1 fails or cannot execute.

### Pre-flight: Assembly Verification & Independent x87 vs SSE2 Isolation

1. **Real x87 instruction check (`check_hw_asm.sh`):** The Stage 1 native kernel (`x87_hw_ops.S`) is written in pure Intel-syntax x86-64 and 32-bit IA-32 assembly. Every run inspects the compiled object via `objdump -M intel -d --disassemble=x87_hw_exec_case` to verify all **85 required real x87 mnemonics** are emitted and **zero** SSE/SSE2/AVX floating-point arithmetic instructions exist in the kernel.
2. **Independent fast-path controls (`target/i386/tcg/fpu_helper.c`, `target/i386/ops_sse.h`):**
   - `Y2KBOX_NO_HX87=1` — disables native host-x87 C-helper and JIT fast paths. The legacy `XPQEMU_NO_HX87=1` alias is honored only when `Y2KBOX_NO_HX87` is unset and also disables x87 only.
   - `Y2KBOX_NO_HX87_JIT=1` — disables only the host-x87 JIT trampolines; native host-x87 C-helper fast paths remain enabled.
   - `Y2KBOX_NO_SSE_FAST=1` — disables native SSE2 C-helper fast paths and, because the SSE JIT enable predicate depends on this flag, also suppresses the `hsse_try` JIT trampolines.
   - `Y2KBOX_FP_PATH_STATS=1` — opt-in diagnostic mode that reports runtime hit counts, including `hx87_fast`, `hx87_soft`, `hx87_jit_enabled`, `hx87_jit_fast`, `sse_fast`, `sse_soft`, `hsse_jit_enabled`, and `hsse_jit_fast`.
3. **5-Configuration Isolation Probe (`sse2_isolation_probe.asm`):** Exercises pure SoftFloat, x87 fast paths with JIT enabled, x87 fast paths with JIT disabled, SSE2-only fast paths, and combined x87/SSE2 fast paths. It checks exact counter routing and bit-identical guest checksums in every configuration, plus the legacy `XPQEMU_NO_HX87=1` alias.

### Stage 1: Physical x87 Hardware vs QEMU SoftFloat

- **Purpose:** Independently ground QEMU's SoftFloat x87 emulation (`fpu/softfloat.c` + `target/i386/tcg/fpu_helper.c` + `translate.c`) against actual physical x87 silicon.
- **How it works:** Generates a shared binary corpus (`X87TestCase[N]`, 64 bytes/case, format unchanged) covering **133 x87 operations and multi-step sequences** across directed edge cases and deterministic SplitMix64 randomized stress cases. The CI preset currently uses **380 random trials** for the legacy operation corpus, with additional operation-specific randomized coverage in the extended T35 corpus. The generator prints the exact directed, random, and total case counts for the selected tier; use that output rather than relying on a hard-coded total. Executes the exact same corpus:
  1. Natively on host x87 hardware (`x87_verify --run-hw` -> `x87_hw_ops.S`).
  2. Inside `qemu-system-i386 -accel tcg -cpu xp-p4` (`x87_guest.asm`, Multiboot 32-bit protected mode with a scoped IDT vector 16 `#MF` handler) with `Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1` (verified via `Y2KBOX_FP_PATH_STATS=1` that `hx87_fast == 0`).
- **Instruction & Sequence Coverage (133 operations, 85 audited x87 mnemonics):**
  - **Data movement, conditional moves & stack management:** `FLD m32/m64/m80`, `FLD ST(1)/ST(2)`, `FST m32/m64/ST(1)/ST(2)`, `FSTP m32/m64/m80/ST(1)`, all 8 IA-32 `FCMOVcc` variants (`FCMOVB`/`FCMOVE`/`FCMOVBE`/`FCMOVU`/`FCMOVNB`/`FCMOVNE`/`FCMOVNBE`/`FCMOVNU`, taken/not-taken across all `CF/PF/ZF` patterns, SNaN/denormal/signed-zero, and empty `ST(0)`/`ST(1)` `#IS`), `FXCH ST(1)/ST(2)`, `FFREE ST(0)`, `FINCSTP`, `FDECSTP`, self-aliasing `ST(0)` ops (`FADD/FSUB/FMUL/FDIV/FLD/FXCH/FST/FSUBR st0,st0`), stack TOP wraparound, stack overflow, stack underflow (`FADD`, `FSTP m64`, `FSTP m80`, `FCOM` on empty stack), and raw 80-bit `FLD m80` + `FSTP m80` round-trip vs precision-controlled arithmetic (`fld_fstp_m80_rt`, `fld_m80_arith`).
  - **Arithmetic:** `FADD`/`FADDP`, `FSUB`/`FSUBP`/`FSUBR`/`FSUBRP`, `FMUL`/`FMULP`, `FDIV`/`FDIVP`/`FDIVR`/`FDIVRP` (reg-reg, reg-pop, `m64`, `m32`), `FSQRT`, `FABS`, `FCHS`, `FRNDINT`, `FSCALE`, `FXTRACT`, `FPREM`, `FPREM1` (including exact quotient-bit patterns `q=0..7` and signed-zero remainders).
  - **Comparisons, classification & live compare pipelines:** `FCOM`/`FCOMP`/`FCOMPP` (reg, `m64`, `m32`), `FUCOM`/`FUCOMP`/`FUCOMPP`, `FICOM`/`FICOMP` (`m16`, `m32`), `FCOMI`/`FCOMIP`, `FUCOMI`/`FUCOMIP`, `FTST`, `FXAM` (including empty-stack comparisons and ordered/unordered/QNaN/SNaN/signed-zero cases), live `FCOMI`/`FUCOMI -> FCMOVcc -> FADD m64` (including back-to-back zero-intervening fusion), and classic Win32/D3D9 compare `-> FNSTSW AX -> SAHF` sequences.
  - **Integer & BCD conversions:** `FILD m16/m32/m64`, `FIADD`/`FISUB`/`FISUBR`/`FIMUL`/`FIDIV`/`FIDIVR` (`m16` & `m32`), `FIST m16/m32`, `FISTP m16/m32/m64`, `FBLD`, `FBSTP`, `FLD1`/`FLDZ`/`FLDPI`/`FLDL2T`/`FLDL2E`/`FLDLG2`/`FLDLN2`.
    - **Explicit Pentium 4 Northwood (`xp-p4`) exclusion — `FISTTP`:** `FISTTP` was introduced with SSE3 (Pentium 4 Prescott) and is **not supported** on Intel Pentium 4 Northwood (`Family 15, Model 2`, `xp-p4` has no SSE3). `FISTTP` is intentionally excluded from the verification corpus and forbidden by `check_hw_asm.sh` on 32-bit IA-32 builds.
  - **Transcendentals & Session 205 Extended Stress Chains (`ops 129..132`):** `FSIN`, `FCOS`, `FSINCOS`, `FPTAN`, `FPATAN`, `F2XM1`, `FYL2X`, `FYL2XP1`, plus `OP_TRIG_QUADRANT_STRESS` (multi-quadrant `FSIN`/`FCOS`/`FSINCOS`/`FPTAN` near `k*pi/2`, `2^62..2^63` reduction limits, tiny subnormals, and `PC=24/53/64`), `OP_SEQ_FLDCW_TOGGLE_CHAIN` (rapid `PC=24/53/64` & `RC=RN/RD/RU/RZ` `FLDCW` toggle chains mirroring Direct3D/CRT `_controlfp` switches), `OP_SEQ_FPREM_REDUCTION_CHAIN` (iterated `FPREM`/`FPREM1` partial-reduction `C2=1 -> C2=0` loops), and `OP_SEQ_WIDE_CONV_CHAIN` (chained `FILD m16/m32/m64 -> arith -> FIST/FISTP m16/m32/m64` overflow/indefinite & `RC` rounding pipelines).
  - **Expanded raw 80-bit operand corpus (`EDGE_BANK`, 48 encodings):** `±0.0`, `±1.0`, `±2.0`, `±0.5`, `±3.0`, `±pi`, `±min_normal`, `±max_normal`, `±min_subnormal`, `±max_subnormal`, `±Inf`, float32/float64 overflow/underflow/precision boundary encodings, multiple distinct QNaN/SNaN payloads and canonical Indefinite QNaN, pseudo-denormals, unnormals, pseudo-Inf, and pseudo-SNaN/pseudo-QNaN.
  - **Control-word, exception, and environment/state sequences:**
    - Full `4 RC × 3 PC` matrix (`12` valid CWs) + reserved `PC=01` + all 6 exception classes (`IE`, `DE`, `ZE`, `OE`, `UE`, `PE`) independently and combined (`seq_sticky_fnclex`, `seq_cw_transition`, `seq_lazy_sw`, `seq_fld_pc_arith`, `seq_repeat_chain`).
    - **Environment save/restore (32-bit protected-mode layouts):** `FNSTENV`/`FLDENV` (28-byte layout, verifying post-`FNSTENV` live `CW` exception masking and restored `CW`/`SW`/`TW` state), `FNSAVE`/`FRSTOR` (108-byte layout, verifying post-`FNSAVE` FPU reset `CW=0x037F, TW=0xFFFF` and full 8-register stack preservation across 4+ deep stack values).
    - **Initialization & waiting:** `FNINIT` vs `FINIT` (clean non-faulting reset) and `FWAIT` with unmasked `CW` and no pending exceptions (`seq_fwait_no_pending`).
    - **Safe, recoverable `#MF` trap verification (`seq_fwait_pending_trap`, `seq_finit_pending_trap`):** Executes unmasked exception triggers across all 6 classes (`IE`, `DE`, `ZE`, `OE`, exact & inexact `UE`, `PE`, and all-unmasked) followed by guarded `FWAIT` / `FINIT`. On Linux (`sigaction(SIGFPE, SA_SIGINFO)`), Windows (`AddVectoredExceptionHandler`), and the QEMU guest (Protected Mode IDT vector 16 `isr_mf`), faults are caught **only** when `IP` lies inside the exact guarded `[fwait_begin, fwait_end)` window, redirected to `trap_recover` (`faulted = 1`), and recorded cleanly without corrupting host state or hanging CI.
    - **Host x87 CW persistence across `#MF` / `siglongjmp` regression (`generate_mf_cw_regression_cases()`):** 41 directed regression cases covering single and repeated `#MF` exits (`FWAIT` and `FINIT` traps), same-CW (`0x007F`, `0x037F`) and changed precision/rounding (`24/53/64-bit`, RN/floor/ceil/trunc) resumption across `fadd`/`fmul`/`fdiv`/`fsqrt`, plus a non-faulting `FWAIT` control. Guards against Windows x64 `longjmp` restoring `_JUMP_BUFFER.FpCsr` (`0x027F`) and leaving `hx87`'s cached host control word stale.
    - **Migrated legacy 46-op edge coverage (`generate_migrated_legacy_cases()`, PR #18):** 2,256 directed cases migrating the remaining unique/thin coverage from the retired `xp/bench/x87cmp.sh` harness: non-empty-stack load verification (`X87_CASE_NONEMPTY_STACK`, `TOP=6 -> TOP=5`, `ST1` preservation) for `FLD m64/m32`, `FILD m32`, `FLD1`, and `FLDZ` across all 12 CW modes, plus directed edge matrices across all 12 CW modes for the 23 previously random-only legacy operations (8 `st1,st0`/`subr`/`divr` reg-reg ops, all 12 `m64`/`m32` arithmetic ops, `FCOM m64/m32`, and `FIADD m32`). Random trials also use an independent `mem_prng` stream on 25% of trials to inject special IEEE-754 `m64`/`m32` (`±0`, subnormals, min/max normals, rounding boundaries, `±Inf`, QNaN, SNaN) and boundary `int32` operands without disturbing historical case IDs.
- **Captured architectural state (64 bytes/case, `X87TestResult`, binary-compatible layout):** Full 80-bit `ST0` and `ST1`, full store output `mem_out` (m16/m32/m64/m80/BCD10), `cw_before`, `cw_after`, full 16-bit `sw_after` (condition codes `C0..C3`, `TOP`, `B`, `ES`, `SF`, `IE/DE/ZE/OE/UE/PE`), 16-bit Tag Word `tw_after` via `FNSTENV`, `top_before`/`top_after`, `EFLAGS` (`CF|PF|ZF` for `FCOMI`/`FUCOMI`/`FCOMIP`/`FUCOMIP`), intermediate `sw_mid1`/`sw_mid2`, intermediate `cw_mid1`/`tw_mid1` (post-`FNSTENV`/post-`FNSAVE` side effects), and `faulted` (`0`/`1` `#MF` delivery indicator).

### Stage 2: Native Host-x87 Fast Path vs QEMU SoftFloat

- **Purpose:** Verify that Y2KBox's native host-x87 fast paths are **100% bit-identical** to QEMU SoftFloat across the shared corpus (all 133 ops, directed edge cases, and tier-specific randomized stress cases).
- **Difference from Stage 1:** Stage 1 validates **SoftFloat vs real hardware silicon**; Stage 2 validates **host-x87 fast path vs SoftFloat** (exact 64-byte record equality plus aggregate per-op FNV-1a checksums, with runtime verification that `hx87_fast > 0` and `sse_fast == 0`).
- **Stage 2a — Per-Operation Host-x87 Arithmetic JIT Trampoline Gate:** Extracts and tests **14 named operation forms** individually covering the retained 36-op arithmetic JIT trampolines (`m32`/`m64`/`reg`/`fi32`, group `0x00f`) plus `seq_fldcw_toggle_chain`. Each extracted operation must produce `hx87_fast > 0` and `hx87_jit_fast > 0`, keep `sse_fast == 0`, and compare bit-for-bit with its extracted SoftFloat reference. (`FCOM*`/`FUCOM*`/`FCOMI*`/`FIST*`/`TRY_FST*` use the C-helper/inline paths covered by Stage 2 and Stage 2b after the `0x3f0` JIT groups were removed in PR #69.)
- **Stage 2b — Full-Corpus C-Helper Gate:** Re-runs the complete selected corpus with `Y2KBOX_NO_HX87_JIT=1`. This requires `hx87_jit_fast == 0`, `sse_fast == 0`, and `hx87_fast > 0`, then compares the C-helper path against SoftFloat bit-for-bit. This keeps JIT trampoline correctness separate from the underlying C-helper fast paths.
- **Legacy 46-op test retired (PR #18):** After auditing `xp/bench/x87cmp.sh` + `xp/bench/x87diff_ops.asm` against `xp/x87verify/` and migrating non-empty-stack load checks, directed edge coverage for all 23 previously random-only ops, and special `m64`/`m32`/`int32` random inputs into `x87_verify.c`, the redundant legacy CI stage and obsolete `xp/bench/x87cmp.sh` / `x87diff*.asm` files were retired. `xp/x87verify/` is now the single authoritative x87 verification suite.

---

## 3. Comparison Rules & Known SoftFloat Gap Policy

Stage 1 classifies every operation into one of four architectural classes:

1. **`EXACT` (`CMP_CLASS_EXACT`):** Core arithmetic (`FADD/FADDP/FSUB/FSUBP/FSUBR/FSUBRP/FMUL/FMULP/FDIV/FDIVP/FDIVR/FDIVRP/FSQRT`, reg and mem), loads/stores (`FLD/FST/FSTP`), integer & BCD conversions (`FILD/FIST/FISTP/FIADD/FBLD/FBSTP`), `FCHS/FABS/FXCH/FFREE/FINCSTP/FDECSTP`, `FRNDINT`, `FPREM/FPREM1`, `FXAM`, comparisons (`FCOM/FCOMP/FCOMPP/FUCOM/FUCOMP/FUCOMPP/FCOMI/FCOMIP/FUCOMI/FUCOMIP/FTST`), `FSCALE`, `FXTRACT`, constants, stack ops, and CW/SW/env/trap sequences. Requires bit-identical non-empty 80-bit stack values, `mem_out`, `CW`, `TW`, `TOP`, `EFLAGS`, intermediate `sw_mid`/`cw_mid1`/`tw_mid1`, `faulted`, and architecturally defined `SW` bits. (When both hardware and SoftFloat agree a stack slot is architecturally empty in `TW`, epilogue-only `FSTP` readout bytes for that empty slot are not compared.)
2. **`IMPL_DEPENDENT` (`CMP_CLASS_IMPL_DEPENDENT`):** Explicitly scoped to bits Intel SDM marks undefined or implementation-dependent (such as `C0/C2/C3` after arithmetic ops).
3. **`TRANSCENDENTAL_ULP` (`CMP_CLASS_TRANSCENDENTAL_ULP`):** Applies to `FSIN`, `FCOS`, `FSINCOS`, `FPTAN`, `FPATAN`, `F2XM1`, `FYL2X`, `FYL2XP1`. For full extended-precision SoftFloat transcendentals (`FPATAN`, `F2XM1`, `FYL2X`, `FYL2XP1`), enforces `<= 2` extended-64-bit ULPs on in-domain finite results plus exact special-value/edge behavior. Never widens tolerances to hide 53-bit or 24-bit truncation.
4. **`CPU_SPECIFIC` (`CMP_CLASS_CPU_SPECIFIC`):** Preserved via versioned per-CPU hardware reference artifacts (`xp/x87verify/references/` and CI artifacts) keyed by CPUID vendor, family, model, stepping, brand, microcode, and hypervisor status.

**Transparent Known-Gap Tracking (Stage 1):**
Known, audited baseline limitations in `main`'s QEMU SoftFloat (`GAP-001` through `GAP-014`) are **explicitly classified, counted, and reported in every Stage 1 summary** — never hidden behind broad tolerances. `#MF` trap mismatches (`faulted`) and intermediate environment mismatches (`cw_mid1`/`tw_mid1`) are **never** swallowed by broad filters. Any discrepancy outside those narrow audited baseline categories fails Stage 1 immediately. Passing `--strict-hw` fails on known gaps as well so emulator fixes can be verified against physical silicon.

Notable upstream QEMU SoftFloat discrepancies empirically confirmed by Stage 1 on `main` (preserved without altering emulator semantics in this verification-only change):

- **`GAP-012:stack_underflow_unchecked` & `GAP-008:stack_overflow` — FIXED in PR #23:** Both exemptions were removed from `x87_verify.c` (`GAP-008=0`, `GAP-012=0`). All inline TCG, native host-x87, and SoftFloat x87 paths now implement architectural stack underflow and overflow (`SW.IE | SW.SF | SW.C1`, canonical QNaN Indefinite on masked `#IS`, destination/memory/TOP preservation on unmasked `#IS`, `FLD ST(i)` UF-over-OF precedence, 2-output `FPTAN`/`FSINCOS`/`FXTRACT`, unconditional `FCMOVcc` empty-slot checks, `#PF`-before-`#IS` atomicity, and `FINCSTP`/`FDECSTP`/`FFREE` `C1` clearing). `GAP-001` and `GAP-007` are guarded against stack faults so `stack_overflow` (`258/258`) and `stack_underflow` (`282/282`) are enforced strictly.
- **`GAP-002`, `GAP-003`, `GAP-004`, `GAP-006`, `GAP-007`, `GAP-009`, `GAP-011`, `GAP-013`, `GAP-014` — FIXED in PR #24:** All 9 exemptions were removed from `x87_verify.c` (all `= 0` on Linux and Windows CI; regressions now hard-fail). Fixes cover temporary 64-bit precision in `FBLD`/`FRNDINT`/`FPREM`/`FPREM1`, `FPREM1` quotient CC bits (`C0`/`C3`/`C1`) in SoftFloat `modrem`, denormal `#D` and Intel SDM Table 4-7 2-NaN propagation across `FSCALE`/`FPATAN`/`FYL2X`/`FYL2XP1`/`F2XM1`/`FXTRACT`/`FST*`/`m32`/`m64`, `FSQRT` `C2=0`, `FNSTENV` `CW |= 0x3F` with dynamic `SW.ES`/`SW.B` recomputation in `FNSTENV`/`FLDCW`, SoftFloat unmasked `OM=0`/`UM=0` exponent rebiasing (including catastrophic saturation and after-rounding tininess), pre-computation unmasked `#I`/`#Z`/`#D` destination/stack preservation, and `#PF`-atomic `FST`/`FSTP m32/m64` memory/stack preservation on unmasked `#I`/`#O`/`#U` (including exact subnormal underflow).
- **`GAP-001` (`SW.C1` round-up bit) — FIXED in PR #28:** Removed the `GAP_C1_ROUNDUP_ONLY` exemption from `x87_verify.c` (`GAP-001=0`). SoftFloat now tracks non-sticky `float_flag_round_up` (`0x8000`) across `uncanon_normal`, `round_to_int_normal`, `float_to_sint`, and `roundAndPackFloatx80` (`PC=24/53/64`, subnormals, overflows), `fpu_raise_softfloat_flags` sets `SW.C1` without clobbering `FPREM`/`FPREM1` `q0`, `translate.c` preserves `C1` on `FIST*`, and native host-x87 fast paths (`fx_arith_do`/`m64`/`m32`, `fsqrt`, `fsts_mem`, `fstl_mem`) capture hardware `SW.C1` via `fnstsw`. All `EXACT` ops enforce `SW.C1` bit-for-bit; finite inexact transcendentals (`PE=1, C2=0, IE=0`) remain within `<= 2` extended ULPs with exact `C2`/`PE`/`DE`/`UE`/`IE` (acknowledging the documented Intel vs AMD silicon `C1` difference on inexact transcendentals).
- **`GAP-005` (`FSIN`/`FCOS`/`FSINCOS`/`FPTAN`) — FIXED in PR #28:** Removed the `GAP_TRIG_DOUBLE_OR_PC` exemption from `x87_verify.c` (`GAP-005=0`). Replaced host-`double`/`libm` trig helpers with a deterministic 80-bit SoftFloat implementation (`x87_trig_helper` + 128-bit integer Q0.128 Horner evaluation) featuring exact IA-32 66-bit `pi/2` argument reduction (`|arg| < 2^63`), `C2=1`/`C1=0` out-of-range handling, `PC=64` independence, exact special values/denormals/unmasked exceptions, and architectural 2-result stack semantics for `FSINCOS`/`FPTAN`.

Historical modern-x86 reference artifact committed under `xp/x87verify/references/intel_f6_m85_s4_xeon8173m_ci.json` (`Intel(R) Xeon(R) Platinum 8173M`, Family 6, Model 85, Stepping 4, `is_northwood: false`) records an earlier CI corpus of 34,840 cases (7,340 directed + 27,500 random), with Stage 1 `27,879` exact/ULP pass, `6,961` tracked known SoftFloat gaps, and Stage 2 `34,840 / 34,840` bit-exact match. This artifact is historical and its case totals are **not** the current CI preset totals.

---

## 4. Hardware Reference Provenance & Pentium 4 Northwood Policy

Y2KBox's sole guest CPU target is **Intel Pentium 4 Northwood (`xp-p4`: `GenuineIntel`, Family `15`, Model `2`, Stepping `9`)**.

- **Hosted CI runners (`ubuntu-24.04`, `windows-latest`):** Execute Stage 1 on real modern x86-64 silicon (e.g., AMD EPYC or Intel Xeon cloud hosts, honestly classified as `modern-x86-virtualized` or `modern-x86-baremetal`). Modern x86 silicon catches almost all SoftFloat bugs, **but does NOT establish Pentium 4 Northwood equivalence** (transcendental rounding, `FPREM` partial reduction step details, and microarchitectural NaN/flag nuances can differ across NetBurst, modern Intel, and AMD microarchitectures).
- **Physical Pentium 4 Northwood runner (`[self-hosted, linux, x86, northwood]`):**
  - **Requirements:** Bare-metal Intel Pentium 4 Northwood (`Family 15, Model 2`, no hypervisor; Northwood is **32-bit IA-32 only**, as EM64T arrived in Prescott), Linux IA-32 OS with `gcc` and `binutils` (`objdump`), registered as a GitHub Actions self-hosted runner with labels `self-hosted, linux, x86, northwood`. Both `x87_hw_ops.S` and `x87_verify.c` include native 32-bit IA-32 (`__i386__`, cdecl, PIC-safe `do_cpuid`, PIC-safe `x87_hw_get_trap_addrs`, 0-relocation jump table, strict Pentium 4 Northwood ISA) support, so the runner executes `run_x87_verify.sh --stage hw-only --require-northwood` natively without building QEMU on the Pentium 4, and CI compares the captured Northwood hardware corpus against QEMU SoftFloat.
  - **32-bit build & assembly audit (`xp/x87verify/check_i386_collector.sh`):** Cross-compiles the 32-bit IA-32 collector with `-m32 -march=pentium4 -Wall -Wextra -Werror` and verifies via `check_hw_asm.sh` that all **85 real x87 mnemonics** are present with 0 SSE/SSE2 FP substitutions, 0 64-bit registers, 0 post-Northwood instructions (e.g. `fisttp`), and 0 PIC relocations. This validates 32-bit compilation and ISA compatibility ONLY and **never** counts as physical Northwood hardware verification.
  - **Activation & Self-Hosted Runner Security:** Set repository variable `Y2KBOX_NORTHWOOD_RUNNER_AVAILABLE=true`. To ensure untrusted pull-request code can never execute on bare-metal self-hosted hardware, `x87-northwood-physical-reference` is gated with `github.event_name != 'pull_request'` and executes only on scheduled nightly runs or explicit maintainer `workflow_dispatch` triggers.
  - **Anti-spoofing, Embedded Provenance & No Fake Pass:** The Northwood CI job runs `run_x87_verify.sh --require-northwood`, which enforces `CPUID` `GenuineIntel`, `Family == 15`, `Model == 2`, `hypervisor == 0` and exits non-zero (code 3) on any other CPU. Hardware captures embed an `X87CPU01` CPU provenance trailer in the `.bin` artifact so cross-host `--compare-stage1` and `--compare-ref` always report the capturing silicon rather than the comparison host. When `Y2KBOX_NORTHWOOD_RUNNER_AVAILABLE != 'true'`, the Northwood job is marked **Skipped** (never green) and the CI Job Summary explicitly prints **`UNAVAILABLE / NOT EXECUTED`** (or **`NOT EXECUTED ON PR`** when configured on a `pull_request` event).
  - **Practical interim alternative until a dedicated Northwood runner is online:** Capture a versioned hardware reference binary + JSON offline on any physical Pentium 4 Northwood machine using `x87_verify --gen-cases` + `x87_verify --run-hw --ref-out`, commit the reference JSON under `xp/x87verify/references/`, and compare against modern runners and SoftFloat via `x87_verify --compare-ref` and `--compare-stage1`.
- **Merge gate policy:**
  - Every PR modifying `target/i386/tcg/fpu_helper.c`, `target/i386/ops_sse.h`, `target/i386/tcg/translate.c`, `fpu/**`, `tcg/x86_64/**`, or `xp/x87verify/**` MUST pass Isolation + Stage 1 (modern x86 silicon) + Stage 2 on Linux and Windows.
  - Once a self-hosted Pentium 4 Northwood runner is registered (`Y2KBOX_NORTHWOOD_RUNNER_AVAILABLE=true`), maintainers validate x87/FPU changes against physical Northwood via `workflow_dispatch` and nightly `schedule` runs (without exposing the self-hosted runner to untrusted PRs).

---

## 5. Running Locally & Reproducing Failures

### Run full two-stage verification (Isolation -> Stage 1 -> Stage 2)

```bash
# Fast local check (50 random trials per legacy operation)
bash xp/x87verify/run_x87_verify.sh build --tier fast

# Standard CI tier (380 random trials per legacy operation)
bash xp/x87verify/run_x87_verify.sh build --tier ci

# Extensive nightly stress tier (2,500 random trials per legacy operation)
bash xp/x87verify/run_x87_verify.sh build --tier nightly

# Each run prints the exact directed, random, and total generated case counts.
# Extended operation families also have their own bounded random-trial schedules.
```

### Run individual stages, custom seed, single op, or rerun one failed case

```bash
# Isolation matrix only (x87/SSE2 controls, including the x87 no-JIT mode)
bash xp/x87verify/run_x87_verify.sh build --stage isolation

# Stage 1 strict mode (also fails on documented known QEMU SoftFloat gaps)
bash xp/x87verify/run_x87_verify.sh build --stage stage1 --tier fast --strict-hw

# Test a single instruction with a custom deterministic 64-bit seed
bash xp/x87verify/run_x87_verify.sh build --op seq_fnstenv_fldenv --trials 1000 --seed 0xDEADBEEF12345678

# Rerun a single failing/gapped case ID printed in a mismatch report (e.g., GAP-013 FNSTENV masking)
bash xp/x87verify/run_x87_verify.sh build --tier ci --case-id 4979 --seed 0x59324B4258383701 --strict-hw

# Compare two saved binary hardware reference corpora across CPUs/steppings
build/x87verify-work/x87_verify --compare-ref ref_cpu_a.bin ref_cpu_b.bin
```

### CI Schedule & Expected Runtime

| Workflow / Trigger | Tier | Approx. Cases | Expected Runtime (Hosted x86-64) |
|---|---|---:|---:|
| `build.yml` (push / PR, Linux & Windows) | `ci` | Generator-reported total | ~10–25 s per OS |
| `x87-verify-nightly.yml` (PR touching x87/FPU) | `ci` | Generator-reported total | ~15–25 s (+ build) |
| `x87-verify-nightly.yml` (nightly 03:00 UTC) | `nightly` | Generator-reported total | ~90–180 s (+ build) |

## PR #21 Directed Edge-Case Expansion

PR #21 appended `generate_pr21_edge_cases()` after all existing PR #15–18 cases (preserving every historical `case_id` and the 64-byte binary schema):
- **+1,700 directed edge cases** (`34,840 -> 36,540` total CI cases): `±1 ULP` & halfway tie boundaries across all `4 RC × 3 PC` combinations, `FST`/`FSTP` `m32`/`m64` representability & subnormal boundaries, `FIST`/`FISTP` `INT16`/`INT32`/`INT64` signed boundary & overflow checks across 4 RCs, and pop-variant arithmetic (`FADDP`, `FSUBP`, `FSUBRP`, `FMULP`, `FDIVP`, `FDIVRP`) across all 12 control words.
- Cross-unit interaction, 4-page memory-boundary (`#PF`/`#GP`/canaries), long numerical sequences, metamorphic pairs, and deterministic randomized sequence verification live in `xp/fpuverify/`.

## PR #23 x87 Stack Underflow/Overflow Regression Expansion

PR #23 fixed `GAP-012` (stack underflow) and `GAP-008` (stack overflow), removed both Stage 1 gap exemptions, guarded `GAP-001`/`GAP-007` against stack faults, and appended **+137 directed stack regression cases** after PR #21 (`36,540 -> 36,677` total CI cases, preserving all historical `case_id`s):
- Masked and unmasked (`CW.IM=0`) underflow and overflow across arithmetic, loads, stores, compares, `FCOMI`/`FUCOMI`, `FCMOVcc`, 2-output `FPTAN`/`FSINCOS`/`FXTRACT`, `FLD ST(i)` underflow-over-overflow precedence, `FXCH`, and `FINCSTP`/`FDECSTP`/`FFREE`.
- `stack_overflow` (`258/258`) and `stack_underflow` (`282/282`) pass strict Stage 1 comparison with `GAP-008=0` (down from `222`), `GAP-012=0` (down from `268`), `GAP-006=223` (down from `254`, freeing the 31 `stack_overflow` cases with denormal/NaN/non-canonical operands previously classified under `GAP-006`), `GAP-007=396` (unchanged from baseline `396`), and `36,677/36,677` bit-exact Stage 2 equivalence.

## PR #24 Remaining x87 Architectural Gaps Regression Expansion

PR #24 fixed `x87verify GAP-002`, `GAP-003`, `GAP-004`, `GAP-006`, `GAP-007`, `GAP-009`, `GAP-011`, `GAP-013`, and `GAP-014`, removed all 9 Stage 1 gap exemptions, and appended **+190 directed architectural regression cases** after PR #23 (`36,677 -> 36,867` total CI cases: `9,367` directed + `27,500` random, preserving all historical `case_id`s):
- `FBLD`, `FRNDINT`, `FPREM`, and `FPREM1` under `PC=24/53/64`, all 8 `FPREM1` quotient `(C0,C3,C1)` patterns, halfway ties, signed remainders, partial `C2`, and denormal `DE`.
- `FNSTENV` `CW |= 0x3F` and `SW.ES`/`SW.B` clearing, unmasked `#I`/`#Z`/`#D`/`#O`/`#U` destination/memory/stack preservation across register arithmetic, popping compares, `FST`/`FSTP m32/m64` (including exact subnormal underflow), `FXTRACT`, and catastrophic `FSCALE` rebiasing.
- 2-NaN propagation, denormal `DE` handling, `m32/m64` subnormal + `ST0` NaN interaction, `F2XM1(±1)`/`FYL2X(2^k, y)` `PE`, and `FSQRT(-1)` `C2=0`.
- Only `x87verify GAP-001` (`4,319` Intel / `4,328` AMD) and `x87verify GAP-005` (`1,079`) remain, with `0` unexpected failures and `36,867/36,867` bit-exact Stage 2 host-x87 vs SoftFloat equivalence on both Linux and Windows CI.

## PR #28 Remaining x87 Precision Gaps Regression Expansion

PR #28 fixed the final two remaining x87 precision gaps (`x87verify GAP-001` and `GAP-005`), removed both Stage 1 gap exemptions, updated `FSIN`/`FCOS`/`FSINCOS`/`FPTAN` `cc_mask` to `X87_CC_C1 | X87_CC_C2`, and appended **+992 directed precision regression cases** after PR #24 (`36,867 -> 37,859` total CI cases: `10,359` directed + `27,500` random, preserving all `0..36,866` historical `case_id`s):
- `GAP-001`: `SW.C1` round-up bit across `FADD`/`FSUB`/`FMUL`/`FDIV`/`FSQRT`/`FRNDINT`/`FSCALE`/`FST*`/`FISTP*`/`FBSTP`, all 3 PCs (`24/53/64`) x 4 RCs (`RN/RD/RU/RZ`), tie-to-even up/down, exact results (`C1=0`), masked overflow (`±Inf` `C1=1` vs `±MAX` `C1=0`), masked subnormal underflow, and `hx87` fast-path vs SoftFloat parity.
- `GAP-005`: 80-bit `FSIN`/`FCOS`/`FSINCOS`/`FPTAN` on 53-bit vs 80-bit distinguishing inputs across all 3 PCs x 4 RCs, 66-bit `pi` argument reduction boundaries (`±pi/2`, `±pi`, `±3pi/2`, `2pi`, `2^20`, `2^40`, `2^62`, `2^62 - 38912`, `2^63 - 0.5`, `±2^63` `C2=1`, `2^100` `C2=1`), special values (`±0`, `±Inf`, `QNaN`, `SNaN`, unnormal, subnormals, pseudo-denormal), and unmasked `#D`/`#I`/`#U`.
- Hosted Linux (Intel Xeon 6975P-C & AMD EPYC 9V74) and Windows (AMD EPYC 9V74) CI achieve **`37,859 / 37,859` Stage 1 pass, `0` known gaps, `0` unexpected failures**, and **`37,859 / 37,859` bit-exact Stage 2 equivalence** (`hx87_fast=12,600`). Physical Pentium 4 Northwood silicon validation remains separate.
