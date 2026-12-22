# Y2KBox Two-Stage MMX Hardware Verification Suite (`xp/mmxverify`)

This directory implements Y2KBox's dedicated **two-stage MMX hardware verification infrastructure**, modeled on [`xp/x87verify/`](../x87verify/README.md) and [`xp/sseverify/`](../sseverify/README.md) and strictly scoped to the **32-bit IA-32 Intel Pentium 4 Northwood (`xp-p4`, Family 15, Model 2)** instruction set (**Pentium MMX + SSE1/SSE2 64-bit MMX extensions only** — zero SSE3/SSSE3/SSE4/AVX/AVX2/`FISTTP` and zero 3DNow! instructions).

> **Coverage Honesty:** The suite verifies **76 MMX operation IDs (`0..75`)**, **82 audited real MMX/SSE/SSE2 mnemonics**, and **23,856 CI cases** (expanded directed coverage and deterministic randomized trials, including 220 random trials per ordinary operation and 500 per sequence operation) covering all Pentium MMX integer/shift/pack/unpack/logical/move ops, all SSE1/SSE2 64-bit MMX extensions (`PSHUFW`, `PAVGB`/`PAVGW`, `PMINUB`/`PMAXUB`/`PMINSW`/`PMAXSW`, `PMULHUW`, `PSADBW`, `PADDQ`/`PSUBQ`/`PMULUDQ`, `PMOVMSKB`, `PEXTRW`, `PINSRW`, `MOVNTQ`, `MASKMOVQ`, `MOVQ2DQ`, `MOVDQ2Q`, and all 6 `CVT*PI*` bridges), explicit x87↔MMX aliasing (`TOP=0`, `FTW=0xFF`, `TW=0x0000`, `0xFFFF` exponent fill on written registers only, untouched-register preservation), `EMMS` cleanup, `FXSAVE`/`FNSTENV` round-trips, and multi-op MMX↔SSE2 `xmm_cache` interaction chains (including Bink-style YUV/chroma unpack/multiply pipelines). Hosted CI runs on virtualized modern x86-64 silicon (not physical Pentium 4 Northwood).

---

## Two-Stage Verification Architecture

Execution order is strictly enforced (`Stage 0 -> Stage 1 -> Stage 2`). Stage 2 never runs if Stage 1 fails.

1. **Stage 0 — Assembly, 32-Bit Northwood ISA, & Verifier Self-Test:**
   - `check_hw_asm.sh` disassembles `mmx_hw_exec_case` in `mmx_hw_ops.S` and enforces all **82 required real MMX/SSE/SSE2 mnemonics** and **0 forbidden SSE3+/AVX/FISTTP/3DNow! instructions** across ELF64 x86-64, Win64, and 32-bit IA-32 Northwood PIC (`0` PIC relocations).
   - `mmx_verify --verifier-self-test` executes **7 synthetic negative comparator probes** plus a **live hardware `0xFFFF`-exponent / untouched-register / `TOP=0` / `FTW=0xFF` / `TW=0x0096` sanity probe** (using clean `fninit; 8x fldz; fninit` baseline zeroing so untouched `mm1`/`mm2` never leak stale `0xFFFF` exponents from prior cases).
   - `check_i386_collector.sh` cross-compiles the 32-bit IA-32 Northwood collector (`-m32 -march=pentium4 -Wall -Wextra -Werror`) and runs `check_hw_asm.sh` on the 32-bit object.
2. **Stage 1 — Physical MMX Silicon vs. QEMU TCG SoftFloat (`Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1`):**
   - Generates the shared binary corpus (`MMXCAS01`, **23,856 CI cases** across all 76 ops), runs it natively on real x86 MMX hardware (`mmx_hw_ops.S`), runs the exact same corpus inside `qemu-system-i386 -accel tcg -cpu xp-p4` (`mmx_guest.asm`, 32-bit Multiboot protected mode), and compares all **8 MMX/x87 80-bit registers (`ST0..ST7` including 16-bit exponents)**, **`XMM0..XMM3`**, `cw_after`, `sw_after`, `ftw_after`, `tw_after`, `top_after`, `mxcsr_after`, `gpr_out`, `mem_out[16]`, and post-`EMMS` x87 sanity (`fsw_post_emms`, `ftw_post_emms`) bit-for-bit with **zero exemptions**.
3. **Stage 2 — Native Fast Paths vs. QEMU SoftFloat (100% Bit-Exact):**
   - **Stage 2a — Host-x87 fast path (including host-x87 JIT):** `(Y2KBOX_NO_HX87=0, Y2KBOX_NO_SSE_FAST=1)`; requires x87 fast-path activity while SSE2 fast paths remain disabled.
   - **Stage 2b — SSE2 fast path only:** `(Y2KBOX_NO_HX87=1, Y2KBOX_NO_SSE_FAST=0)`; requires SSE2 fast-path activity while host-x87 remains disabled.
   - **Stage 2c — Combined fast paths:** `(Y2KBOX_NO_HX87=0, Y2KBOX_NO_SSE_FAST=0)`; requires both fast paths to be active, followed by a deterministic second-run replay check.
   - The runner also controls `Y2KBOX_NO_HX87_JIT` explicitly in the SoftFloat and optimized runs, so host-x87 JIT execution is not conflated with the non-JIT host-x87 path. Every configuration requires **100% bit-exact 256-byte record equality** (`memcmp == 0`, zero exemptions).

---

## Covered Operation Groups (76 Ops, `0..75`)

| Group | Ops | Instructions & Properties Verified |
|---|---:|---|
| **A. Moves & Conversions** | 6 | `MOVD mm, r32/m32`, `MOVD r32/m32, mm`, `MOVQ mm, mm/m64`, `MOVQ m64, mm`, `MOVNTQ m64, mm`, `MASKMOVQ mm0, mm1` (verifying selective byte writes and untouched neighbors) |
| **B. Packed Add / Sub (Wrap & Saturating)** | 14 | `PADD{B,W,D,Q}`, `PADDS{B,W}`, `PADDUS{B,W}`, `PSUB{B,W,D,Q}`, `PSUBS{B,W}`, `PSUBUS{B,W}` (reg-reg, reg-mem, self-aliasing) |
| **C. Packed Multiply, Average, Min/Max & SAD** | 10 | `PMULLW`, `PMULHW`, `PMULHUW`, `PMULUDQ`, `PMADDWD`, `PAVGB`, `PAVGW`, `PMINUB`, `PMAXUB`, `PMINSW`, `PMAXSW`, `PSADBW` |
| **D. Packed Compares & Bitwise** | 10 | `PCMPEQ{B,W,D}`, `PCMPGT{B,W,D}`, `PAND`, `PANDN`, `POR`, `PXOR` (including self-`PXOR` zeroing + `0xFFFF` exponent fill) |
| **E. Packed Shifts (Reg, Mem & Immediate)** | 11 | `PSLL{W,D,Q}`, `PSRL{W,D,Q}`, `PSRA{W,D}` with reg/mem 64-bit counts (`0`, `1`, `width-1`, `width`, `>=64`, high-32-bit non-zero saturation) and immediate counts |
| **F. Pack, Unpack & Shuffle** | 10 | `PACKSSWB`, `PACKUSWB`, `PACKSSDW`, `PUNPCKL{BW,WD,DQ}` (both reg-reg and **32-bit `m32`** memory operand forms), `PUNPCKH{BW,WD,DQ}`, `PSHUFW` (all imm8 edge patterns) |
| **G. GPR/XMM/x87 Bridges** | 10 | `PMOVMSKB`, `PEXTRW`, `PINSRW`, `MOVQ2DQ`, `MOVDQ2Q`, `CVTPI2PS`, `CVTPI2PD`, `CVTPS2PI`, `CVTTPS2PI`, `CVTPD2PI`, `CVTTPD2PI` |
| **H. Architectural State & Mixed Sequences** | 5 | `MMX_OP_EXP_FILL_AUDIT` (writes `mm0`/`mm3` only while leaving `mm1`/`mm2`/`mm4..mm7` untouched to verify `0xFFFF` exponent fill on written slots only and `TW` transitions), `MMX_OP_EMMS_ROUNDTRIP` (`MMX -> EMMS -> x87 FADD`), `MMX_OP_NO_EMMS_OVERFLOW` (`MMX -> x87 FLD` without `EMMS` raising `#IS` stack overflow), `MMX_OP_BINK_YUV_CHAIN` (multi-op `PUNPCKLBW`/`PUNPCKLWD`/`PUNPCKHWD`/`PUNPCKLDQ`/`PMULHW`/`PADDW`/`PACKUSWB` pipeline matching Bink Video), `MMX_OP_SSE2_XMM_CACHE_MIX` (interleaved MMX + 8-reg SSE2 `xmm_cache` pressure + `EMMS`) |

---

## Usage

```bash
# Run full Stage 0 -> Stage 1 -> Stage 2 verification (CI tier: 23,856 cases)
bash xp/mmxverify/run_mmx_verify.sh build --tier ci

# Fast local tier or nightly stress tier (case counts are generated from the current corpus)
bash xp/mmxverify/run_mmx_verify.sh build --tier fast
bash xp/mmxverify/run_mmx_verify.sh build --tier nightly

# Native hardware-only capture + self-test (no QEMU build required)
gcc -std=c11 -O2 -Wall -Wextra -Werror -o /tmp/mmx_verify xp/mmxverify/mmx_verify.c xp/mmxverify/mmx_hw_ops.S
/tmp/mmx_verify --verifier-self-test
/tmp/mmx_verify --gen-cases /tmp/mmx_cases.bin --tier ci
/tmp/mmx_verify --run-hw /tmp/mmx_cases.bin /tmp/mmx_hw.bin

# 32-bit IA-32 Pentium 4 Northwood collector compile & ISA audit
bash xp/mmxverify/check_i386_collector.sh
```
