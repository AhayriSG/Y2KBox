# Y2KBox Two-Stage x87/FPU Hardware Verification and Differential Testing

This directory implements Y2KBox's independently grounded, two-stage x87/FPU verification infrastructure, designed in response to the diagnostic and correctness lessons from PR #12 (`F1 Challenge '99–'02` and `Joint Operations: Typhoon Rising` regressions).

---

## 1. Pre-Implementation Audit Summary

Prior to this infrastructure, Y2KBox relied on `xp/bench/x87cmp.sh` + `xp/bench/x87diff_ops.asm`:

- **What existed:** 46 x87 operations across 12 masked control words (`PC={24,53,64} × RC={RN,RD,RU,RZ}`, `EM=0x3F`), LCG-randomized operands, and opaque 32-bit FNV-1a checksums comparing default fast-path execution against `XPQEMU_NO_HX87=1`.
- **Critical limitations found during audit:**
  1. **No physical hardware grounding:** Comparing host-x87 fast paths against QEMU SoftFloat only establishes self-consistency between two emulator paths; it does not prove QEMU SoftFloat matches real x87 hardware.
  2. **Combined kill switch (`XPQEMU_NO_HX87=1`):** `sse_fast_ready()` in `target/i386/tcg/fpu_helper.c` gated on `!hx87_off`, disabling **both** native host-x87 and native host-SSE2 fast paths simultaneously. This prevented isolating whether a game regression came from x87 or SSE2. In addition, `getenv("XPQEMU_NO_HX87") != NULL` treated even `XPQEMU_NO_HX87=0` as disabled.
  3. **Missing instruction & control-word coverage:** No transcendentals (`FSIN`, `FCOS`, `FSINCOS`, `FPTAN`, `FPATAN`, `F2XM1`, `FYL2X`, `FYL2XP1`, `FSCALE`, `FXTRACT`), no `FPREM`/`FPREM1`, no `FBLD`/`FBSTP`, no `FXAM`, no `FILD m16/m64` or `FISTP m16/m32/m64`, no popping arithmetic, no stack wrap/overflow, no reserved `PC=01`, no unmasked exception tests, and no directed edge-case corpus (such as Xemu-Symphony issue #2883 exact `FLD m64` under `PC=24`).
  4. **Opaque failure diagnostics:** Checksum mismatches reported only `DIFF <op> soft=<hex> fast=<hex>` with no operands, control word, 80-bit results, status/tag words, CPU identity, seed, or single-case rerun mechanism.
  5. **Audited QEMU SoftFloat baseline gaps on `main`:** Without changing emulator semantics prematurely, our audit identified existing upstream SoftFloat / `fpu_helper.c` discrepancies relative to physical x87 silicon:
     - `HELPER(frndint)` rounds/truncates under `PC!=64` and omits `SW.DE` on denormal/pseudo-denormal inputs.
     - `HELPER(fprem_common)` (`FPREM`/`FPREM1`) does not maximize precision under `PC!=64`.
     - `HELPER(fbld_ST0)` calls `int64_to_floatx80()` without maximizing precision under `PC!=64`.
     - `HELPER(fsin)`/`fcos`/`fsincos`/`fptan` compute via host 53-bit `double` and `double_to_floatx80()` without maximizing precision.
     - QEMU SoftFloat does not track the x87 `SW.C1` round-up bit on arithmetic/conversion instructions.

---

## 2. Two-Stage Verification Architecture

Execution order is strictly enforced (`Pre-flight Isolation -> Stage 1 -> Stage 2`). Stage 2 never runs if Stage 1 fails or cannot execute.

### Pre-flight: Assembly Verification & Independent x87 vs SSE2 Isolation

1. **Real x87 instruction check (`check_hw_asm.sh`):** The Stage 1 native kernel (`x87_hw_ops.S`) is written in pure Intel-syntax x86-64 assembly. Every run inspects the compiled object via `objdump -M intel -d --disassemble=x87_hw_exec_case` to verify all required x87 mnemonics are emitted and **zero** SSE/SSE2/AVX floating-point arithmetic instructions exist in the kernel.
2. **Independent fast-path controls (`target/i386/tcg/fpu_helper.c`, `target/i386/ops_sse.h`):**
   - `Y2KBOX_NO_HX87=1` — disables **native host-x87 fast paths ONLY** (legacy `XPQEMU_NO_HX87=1` is honored only when `Y2KBOX_NO_HX87` is unset, and now also affects x87 ONLY).
   - `Y2KBOX_NO_SSE_FAST=1` — disables **native host-SSE2 fast paths ONLY**.
   - `Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1` — pure SoftFloat execution for both x87 and SSE2.
   - `Y2KBOX_FP_PATH_STATS=1` (opt-in diagnostic mode, off by default with zero measurable normal-execution overhead) — emits exact runtime hit counts (`hx87_fast`, `hx87_soft`, `sse_fast`, `sse_soft`).
3. **4-Mode Isolation Probe (`sse2_isolation_probe.asm`):** Runs both normal-range SSE2 (`add/sub/mul` `ps/pd/ss/sd` with `MXCSR=0x1F80` and sticky `PE` set) and normal-range x87 ops across all 4 `(Y2KBOX_NO_HX87, Y2KBOX_NO_SSE_FAST)` modes plus legacy `XPQEMU_NO_HX87=1`, asserting both exact counter routing and bit-identical checksums.

### Stage 1: Physical x87 Hardware vs QEMU SoftFloat

- **Purpose:** Independently ground QEMU's SoftFloat x87 emulation (`fpu/softfloat.c` + `target/i386/tcg/fpu_helper.c` + `translate.c`) against actual physical x87 silicon.
- **How it works:** Generates a shared binary corpus (`X87TestCase[N]`, 64 bytes/case) covering **77 x87 operations and multi-step sequences** across directed edge cases and deterministic SplitMix64 randomized stress cases. Executes the exact same corpus:
  1. Natively on host x87 hardware (`x87_verify --run-hw` -> `x87_hw_ops.S`).
  2. Inside `qemu-system-i386 -accel tcg -cpu xp-p4` (`x87_guest.asm`, Multiboot 32-bit protected mode) with `Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1` (verified via `Y2KBOX_FP_PATH_STATS=1` that `hx87_fast == 0`).
- **Captured architectural state (64 bytes/case, `X87TestResult`):** Full 80-bit `ST0` and `ST1`, full store output `mem_out` (m16/m32/m64/m80/BCD10), `cw_before`, `cw_after`, full 16-bit `sw_after` (condition codes `C0..C3`, `TOP`, `B`, `ES`, `SF`, `IE/DE/ZE/OE/UE/PE`), 16-bit Tag Word `tw_after` via `FNSTENV`, `top_before`/`top_after`, `EFLAGS` (`CF|PF|ZF` for `FCOMI`/`FUCOMI`), and intermediate status words `sw_mid1`/`sw_mid2` for multi-step sequences.
- **Unmasked exception safety:** `FNSTENV` saves the exact post-operation CW/SW/TW (including `ES=1, B=1`) without waiting for `#MF` and architecturally masks all 6 exception bits in hardware CW before `FSTP` extracts `ST0`/`ST1`, safely validating unmasked-exception state without faulting host user-space.

### Stage 2: Native Host-x87 Fast Path vs QEMU SoftFloat

- **Purpose:** Verify that Y2KBox's native host-x87 fast paths (`Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=1`) are **100% bit-identical** to QEMU SoftFloat (`Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1`) across the entire shared corpus (all 77 ops, all directed edge cases, and all randomized stress cases).
- **Difference from Stage 1:** Stage 1 validates **SoftFloat vs real hardware silicon**; Stage 2 validates **host-x87 fast path vs SoftFloat** (exact 64-byte record equality plus aggregate per-op FNV-1a checksums, with runtime verification that `hx87_fast > 0` and `sse_fast == 0`).
- **Legacy coverage retained:** `xp/bench/x87cmp.sh` remains active in CI (updated to use `Y2KBOX_NO_HX87` + `Y2KBOX_NO_SSE_FAST=1` + `Y2KBOX_FP_PATH_STATS=1`) so no pre-existing differential coverage is lost.

---

## 3. Comparison Rules & Known SoftFloat Gap Policy

Stage 1 classifies every operation into one of four architectural classes:

1. **`EXACT` (`CMP_CLASS_EXACT`):** Core arithmetic (`FADD/FSUB/FSUBR/FMUL/FDIV/FDIVR/FSQRT`, reg and mem), loads/stores (`FLD/FST/FSTP`), integer & BCD conversions (`FILD/FISTP/FIADD/FBLD/FBSTP`), `FCHS/FABS/FXCH`, `FRNDINT`, `FPREM/FPREM1`, `FXAM`, comparisons (`FCOM/FUCOM/FCOMI/FUCOMI/FTST`), `FSCALE`, `FXTRACT`, constants, stack ops, and CW/SW/exact-load sequences. Requires bit-identical 80-bit values, `mem_out`, `CW`, `TW`, `TOP`, `EFLAGS`, and architecturally defined `SW` bits.
2. **`IMPL_DEPENDENT` (`CMP_CLASS_IMPL_DEPENDENT`):** Explicitly scoped to bits Intel SDM marks undefined or implementation-dependent (such as `C0/C2/C3` after arithmetic ops).
3. **`TRANSCENDENTAL_ULP` (`CMP_CLASS_TRANSCENDENTAL_ULP`):** Applies to `FSIN`, `FCOS`, `FSINCOS`, `FPTAN`, `FPATAN`, `F2XM1`, `FYL2X`, `FYL2XP1`. For full extended-precision SoftFloat transcendentals (`FPATAN`, `F2XM1`, `FYL2X`, `FYL2XP1`), enforces `<= 2` extended-64-bit ULPs on in-domain finite results plus exact special-value/edge behavior. Never widens tolerances to hide 53-bit or 24-bit truncation.
4. **`CPU_SPECIFIC` (`CMP_CLASS_CPU_SPECIFIC`):** Preserved via versioned per-CPU hardware reference artifacts (`xp/x87verify/references/` and CI artifacts) keyed by CPUID vendor, family, model, stepping, brand, microcode, and hypervisor status.

**Transparent Known-Gap Tracking (Stage 1):**
Known, audited baseline limitations in `main`'s QEMU SoftFloat (`GAP-001` through `GAP-011`) are **explicitly classified, counted, and reported in every Stage 1 summary** — never hidden behind broad tolerances. Any discrepancy outside those narrow audited baseline categories fails Stage 1 immediately. Passing `--strict-hw` fails on known gaps as well so emulator fixes can be verified against physical silicon.

Notable upstream QEMU SoftFloat discrepancies empirically confirmed by Stage 1 on `main` (preserved without altering emulator semantics in this verification-only change):
- **`GAP-011:fprem1_softfloat_missing_quotient_bits` (newly exposed by Stage 1):** `fpu/softfloat.c:floatx80_modrem()` passes `mod ? quotient : NULL` to `parts128_modrem()`. For `FPREM1` (`mod=false`), `*quotient` remains `0`, so `HELPER(fprem1)` always clears `SW.C0`, `SW.C1`, and `SW.C3` even on exact `PC=64, RN` remainders (e.g., `FPREM1(5.5, 2.0)` produces the exact remainder `-0.5` but reports `C3=0, C1=0, C0=0` instead of hardware `C3=1, C1=1, C0=0` for `q=3`). Stage 2 alone could never detect this because SoftFloat was its own oracle.
- **`GAP-001` (`SW.C1` round-up bit):** QEMU SoftFloat does not track the x87 `C1` round-up direction bit.
- **`GAP-002` (`FRNDINT`), `GAP-003` (`FPREM`/`FPREM1` under `PC!=64` / partial `C2`), `GAP-004` (`FBLD`):** Upstream helpers omit temporary `PC=64` override or `DE` raising on denormals.
- **`GAP-005` (`FSIN`/`FCOS`/`FSINCOS`/`FPTAN`):** Upstream helpers convert through 53-bit host `double` and `double_to_floatx80()` without overriding `PC`.
- **`GAP-006`..`GAP-009`:** Non-canonical 80-bit operand flag nuances, unmasked exception `ES/B` timing, stack-overflow / empty `FXAM` `C1`/tag nuances, and transcendental `PE`/edge flags.

Baseline modern-x86 reference artifact committed under `xp/x87verify/references/intel_f6_m85_s4_xeon8173m_ci.json` (`Intel(R) Xeon(R) Platinum 8173M`, Family 6, Model 85, Stepping 4, `is_northwood: false`, `--tier ci` 22,233 cases: Stage 1 `17,212` exact/ULP pass, `5,021` tracked known SoftFloat gaps, `0` unexpected failures; Stage 2 `22,233 / 22,233` bit-exact match).

---

## 4. Hardware Reference Provenance & Pentium 4 Northwood Policy

Y2KBox's sole guest CPU target is **Intel Pentium 4 Northwood (`xp-p4`: `GenuineIntel`, Family `15`, Model `2`, Stepping `9`)**.

- **Hosted CI runners (`ubuntu-24.04`, `windows-latest`):** Execute Stage 1 on real modern x86-64 silicon (e.g., AMD EPYC or Intel Xeon cloud hosts, honestly classified as `modern-x86-virtualized` or `modern-x86-baremetal`). Modern x86 silicon catches almost all SoftFloat bugs, **but does NOT establish Pentium 4 Northwood equivalence** (transcendental rounding, `FPREM` partial reduction step details, and microarchitectural NaN/flag nuances can differ across NetBurst, modern Intel, and AMD microarchitectures).
- **Physical Pentium 4 Northwood runner (`[self-hosted, linux, x86, northwood]`):**
  - **Requirements:** Bare-metal Intel Pentium 4 Northwood (`Family 15, Model 2`, no hypervisor; Northwood is **32-bit IA-32 only**, as EM64T arrived in Prescott), Linux IA-32 OS with `gcc` and `binutils` (`objdump`), registered as a GitHub Actions self-hosted runner with labels `self-hosted, linux, x86, northwood`. Both `x87_hw_ops.S` and `x87_verify.c` include native 32-bit IA-32 (`__i386__`, cdecl, PIC-safe `do_cpuid`, 0-relocation jump table, strict Pentium 4 Northwood ISA) support, so the runner executes `run_x87_verify.sh --stage hw-only --require-northwood` natively without building QEMU on the Pentium 4, and CI compares the captured Northwood hardware corpus against QEMU SoftFloat.
  - **32-bit build & assembly audit (`xp/x87verify/check_i386_collector.sh`):** Cross-compiles the 32-bit IA-32 collector with `-m32 -march=pentium4 -Wall -Wextra -Werror` and verifies via `check_hw_asm.sh` that all 57 real x87 mnemonics are present with 0 SSE/SSE2 FP substitutions, 0 64-bit registers, 0 post-Northwood instructions (e.g. `fisttp`), and 0 PIC relocations. This validates 32-bit compilation and ISA compatibility ONLY and **never** counts as physical Northwood hardware verification.
  - **Activation & Self-Hosted Runner Security:** Set repository variable `Y2KBOX_NORTHWOOD_RUNNER_AVAILABLE=true`. To ensure untrusted pull-request code can never execute on bare-metal self-hosted hardware, `x87-northwood-physical-reference` is gated with `github.event_name != 'pull_request'` and executes only on scheduled nightly runs or explicit maintainer `workflow_dispatch` triggers.
  - **Anti-spoofing, Embedded Provenance & No Fake Pass:** The Northwood CI job runs `run_x87_verify.sh --require-northwood`, which enforces `CPUID` `GenuineIntel`, `Family == 15`, `Model == 2`, `hypervisor == 0` and exits non-zero (code 3) on any other CPU. Hardware captures embed an `X87CPU01` CPU provenance trailer in the `.bin` artifact so cross-host `--compare-stage1` and `--compare-ref` always report the capturing silicon rather than the comparison host. When `Y2KBOX_NORTHWOOD_RUNNER_AVAILABLE != 'true'`, the Northwood job is marked **Skipped** (never green) and the CI Job Summary explicitly prints **`UNAVAILABLE / NOT EXECUTED`** (or **`NOT EXECUTED ON PR`** when configured on a `pull_request` event).
  - **Practical interim alternative until a dedicated Northwood runner is online:** Capture a versioned hardware reference binary + JSON offline on any physical Pentium 4 Northwood machine using `x87_verify --gen-cases` + `x87_verify --run-hw --ref-out`, commit the reference JSON under `xp/x87verify/references/`, and compare against modern runners and SoftFloat via `x87_verify --compare-ref` and `--compare-stage1`.
- **Merge gate policy:**
  - Every PR modifying `target/i386/tcg/fpu_helper.c`, `target/i386/ops_sse.h`, `target/i386/tcg/translate.c`, `fpu/**`, `tcg/x86_64/**`, `xp/x87verify/**`, or `xp/bench/x87*` MUST pass Isolation + Stage 1 (modern x86 silicon) + Stage 2 on Linux and Windows.
  - Once a self-hosted Pentium 4 Northwood runner is registered (`Y2KBOX_NORTHWOOD_RUNNER_AVAILABLE=true`), maintainers validate x87/FPU changes against physical Northwood via `workflow_dispatch` and nightly `schedule` runs (without exposing the self-hosted runner to untrusted PRs).

---

## 5. Running Locally & Reproducing Failures

### Run full two-stage verification (Isolation -> Stage 1 -> Stage 2)
```bash
# Fast local check (~50 random trials/op + ~3,000 directed cases)
bash xp/x87verify/run_x87_verify.sh build --tier fast

# Standard CI tier (250 random trials/op + ~3,000 directed cases, ~22k cases total)
bash xp/x87verify/run_x87_verify.sh build --tier ci

# Extensive nightly stress tier (2,500 random trials/op + ~3,000 directed cases, ~195k cases)
bash xp/x87verify/run_x87_verify.sh build --tier nightly
```

### Run individual stages, custom seed, single op, or rerun one failed case
```bash
# Isolation matrix only (verifies Y2KBOX_NO_HX87 vs Y2KBOX_NO_SSE_FAST)
bash xp/x87verify/run_x87_verify.sh build --stage isolation

# Stage 1 strict mode (also fails on documented known QEMU SoftFloat gaps)
bash xp/x87verify/run_x87_verify.sh build --stage stage1 --tier fast --strict-hw

# Test a single instruction with a custom deterministic 64-bit seed
bash xp/x87verify/run_x87_verify.sh build --op frndint --trials 1000 --seed 0xDEADBEEF12345678

# Rerun a single failing case ID printed in a mismatch report
bash xp/x87verify/run_x87_verify.sh build --case-id 42 --seed 0x59324B4258383701

# Compare two saved binary hardware reference corpora across CPUs/steppings
build/x87verify-work/x87_verify --compare-ref ref_cpu_a.bin ref_cpu_b.bin
```

### CI Schedule & Expected Runtime

| Workflow / Trigger | Tier | Approx. Cases | Expected Runtime (Hosted x86-64) |
|---|---|---:|---:|
| `build.yml` (push / PR, Linux & Windows) | `ci` + legacy `x87cmp 2000` | ~22,200 + legacy | ~10–25 s per OS |
| `x87-verify-nightly.yml` (PR touching x87/FPU) | `ci` | ~22,200 | ~10–20 s (+ build) |
| `x87-verify-nightly.yml` (nightly 03:00 UTC) | `nightly` | ~195,500 | ~60–120 s (+ build) |
