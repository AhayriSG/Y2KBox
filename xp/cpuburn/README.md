# Y2KBox `cpuburn-test` Independent CPU Verification Prototype

This directory contains an **additional, independent, non-blocking experimental CPU verification prototype** integrating upstream [`solskogen/cpuburn-test`](https://github.com/solskogen/cpuburn-test) against Y2KBox's `qemu-system-i386` (`-cpu xp-p4`).

> **Scope & Contract:**
> - This prototype **supplements** — and does **not** replace or weaken — `xp/x87verify/`, `xp/sseverify/`, `xp/fpuverify/`, or `.github/workflows/build.yml`.
> - Y2KBox retains its target CPU contract: 32-bit IA-32 Intel Pentium 4 Northwood (`-cpu xp-p4`, Family 15, Model 2, Stepping 9), SSE/SSE2 maximum (no SSE3+/AVX), single virtual CPU, Windows XP SP3 target.
> - Hosted CI runners (x86-64 Intel Xeon / AMD EPYC VMs) are **not** physical Pentium 4 Northwood silicon. Host/KVM runs on CI are recorded with full host CPU provenance (`is_physical_pentium4_northwood: false`) and never claimed as Northwood silicon validation.

---

## 1. Pinned Upstream Revision & License

Defined in [`UPSTREAM_PIN`](UPSTREAM_PIN) (never floats on upstream `main`):

| Field | Value |
| --- | --- |
| Upstream repository | `https://github.com/solskogen/cpuburn-test.git` |
| Pinned commit SHA | `e11c7ecb583094b32e9ae7c5c0fbdb01cc44c20b` |
| Upstream version | `0.1.0` |
| Upstream license | MIT License (`Copyright (c) 2026 Christer Solskogen`) |

The upstream source is fetched and verified at build time rather than vendored directly into the Y2KBox tree.

---

## 2. Reproducible Floppy Image Build

`cpuburn-test` builds a freestanding 32-bit x86 protected-mode kernel packaged into a bootable 1.44 MiB (`1,474,560`-byte) raw floppy image (`boot.bin` + `rm.bin` + `kernel.bin`). It requires **no guest OS, no hard disk, and no multilib libc** (`gcc -m32` or `clang --target=i386-unknown-linux-gnu -m32`, `ld`, `objcopy`, `nm`, `nasm`, GNU `make`, Python 3).

```bash
bash xp/cpuburn/build_cpuburn_image.sh \
  --work-dir build/cpuburn-image \
  --out-image build/cpuburn-image/floppy.img
```

The script:
1. Fetches (or validates `--source-dir`) and strictly asserts `HEAD == e11c7ecb583094b32e9ae7c5c0fbdb01cc44c20b` and `VERSION == 0.1.0`.
2. Extracts the curated 90-record `ONLY` list from [`workloads.json`](workloads.json).
3. Builds with `SUITE=accuracy ROUNDS=1 HEAVY_SCALE=1 ONLY=<manifest>` (compiling out benchmark sampling loops so every selected record executes warm-up + 1 checked invocation with full assertions).
4. Verifies the output image is exactly `1,474,560` bytes and writes `build-manifest.json` with its SHA-256 (`b3ea68a72fcb2ffb742d664fad60b51bc4f1fdba6747335e2de571a10ff3330d` on Ubuntu 24.04 GCC).

---

## 3. Running & Parsing Under Y2KBox

```bash
python3 xp/cpuburn/run_cpuburn.py \
  --qemu build/qemu-system-i386 \
  --pcbios pc-bios \
  --image build/cpuburn-image/floppy.img \
  --modes tcg-softfloat tcg-combined kvm \
  --memory 64 \
  --timeout 300 \
  --output-dir build/cpuburn-results
```

Unit tests for the parser, classifier, stats verifier, and cross-mode diff:

```bash
python3 -m unittest discover -s xp/cpuburn -p 'test_*.py' -v
```

### QEMU Execution Configuration

Each run launches an isolated single-vCPU Y2KBox VM with no guest OS and no hard disk:

```text
qemu-system-i386 -L <pc-bios> -machine pc -accel <tcg|kvm> -cpu xp-p4 -m 64 \
  -drive file=<floppy.img>,format=raw,if=floppy,readonly=on -boot a \
  -display none -monitor none \
  -qmp tcp:127.0.0.1:<ephemeral-port>,server=on,wait=off \
  -serial file:<mode>.serial.log -no-reboot -no-shutdown
```

- **Serial capture:** `cpuburn-test` initializes COM1 (`0x3F8`) at 115200 8N1 and emits structured key-value lines ending with `SUMMARY ...` followed by `DONE`.
- **Deterministic shutdown:** After `DONE`, the guest writes `0xFF` to port `0x80` and executes `cli; hlt` without powering off QEMU. `run_cpuburn.py` polls `<mode>.serial.log` for `^DONE$`, then issues a QMP `qmp_capabilities` + `quit` handshake on localhost TCP so QEMU exits cleanly (`exit_code=0`) via `main()`, guaranteeing `atexit(fp_path_stats_report)` flushes `Y2KBOX_FP_PATH_STATS_FILE` reliably on both Linux and Windows.
- **Execution modes:**
  - `tcg-softfloat`: `Y2KBOX_NO_HX87=1 Y2KBOX_NO_SSE_FAST=1 Y2KBOX_FP_PATH_STATS=1`
  - `tcg-hx87`: `Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=1 Y2KBOX_FP_PATH_STATS=1`
  - `tcg-combined`: `Y2KBOX_NO_HX87=0 Y2KBOX_NO_SSE_FAST=0 Y2KBOX_FP_PATH_STATS=1`
  - `kvm`: `-accel kvm` on Linux when `/dev/kvm` is accessible; otherwise records explicit `SKIPPED_NO_KVM` (never faked or counted as pass).

### Result Classification & Policy

- **No global percentage-pass threshold.** Every single workload outcome is preserved individually in `results.json` and `summary.md`, alongside untouched raw `*.serial.log`, `*.qemu.stderr.log`, and `*.fp_stats.txt` artifacts.
- **Distinct terminal states:** `PASS`, `FAIL`, `FAULT`, `INCOMPLETE_SKIP` (`SKIP` on any selected workload is **never** treated as `PASS`), `TIMEOUT`, `INFRASTRUCTURE_ERROR` (missing `DONE`, premature QEMU exit/crash, `FATAL` guest line, `SUMMARY` count mismatch against parsed `TEST` lines, missing selected workloads, or missing/inconsistent `Y2KBOX_FP_PATH_STATS`), and `SKIPPED_NO_KVM`.
- **Harness-injected `cpu_model_contract`:** Upstream `cpuburn-test` unconditionally runs `cpu_model_contract` even when `ONLY` omits it. Because upstream `src/cpu_models.h` models 86Box i486 through Pentium II / Celeron Mendocino / VIA C3 Samuel and does not include Intel Family 15 Model 2 (`xp-p4`), `cpu_model_contract` deterministically emits `SKIP (model_contract_unavailable)`. The runner reports this record separately under `harness_injected` while requiring 100% of the 90 explicitly selected `ONLY` records to execute without `SKIP`.

### Why `FPUPROBE` Does Not Prove Host-x87 Fast-Path Execution

Guest `FPUPROBE` only evaluates `1/3` at 64-bit precision (checking the low 11 significand bits) and `FSIN` at `2^62 - 38912`. That distinguishes 53-bit host-`double` FPU emulators (`backend=host`) from 80-bit extended-precision backends (`backend=softfloat` under TCG, `backend=native` under KVM). Because both Y2KBox SoftFloat (`Y2KBOX_NO_HX87=1`) and Y2KBox's native host-x87 fast path (`Y2KBOX_NO_HX87=0`) produce full 80-bit results under TCG, guest `FPUPROBE` reports the exact same `backend=softfloat (fsin=exact_reduction)` in both modes.

Proving whether Y2KBox actually executed its native host-x87 fast path therefore relies strictly on QEMU's `Y2KBOX_FP_PATH_STATS=1` runtime counters (`hx87_fast` vs `hx87_soft`), which `run_cpuburn.py` parses and verifies on every TCG run.

---

## 4. Curated Workload Selection (`90` Records) & Exclusions

Defined in [`workloads.json`](workloads.json):

- **Integer & flags (`14`):** `int_flags_boundaries`, `int_partial_boundaries`, `int_divide_state`, `int_alu`, `int_cf_consumers`, `int_flags_exhaustive`, `int_muldiv`, `int_shift_rot`, `int_bits_misc`, `int_cx8`, `int_cmov`, `int_bcd`, `int_string`, `int_cpuid_cr`.
- **x87 (`34`):** `fpu_arith`, `fpu_formats`, `fpu_compare`, `fpu_round`, `fpu_trans`, `fpu_exceptions`, `fpu_stack`, `fpu_p6`, `fpu_fxsr`, `fpu_m80_move`, `fpu_fcomi_branch`, `fpu_fnstsw_sahf`, `fpu_fcmov`, `fpu_frndint`, `fpu_frndint_floor`, `fpu_const`, `fpu_trans_scale`, `fpu_init_clex`, `fpu_ctxsw`, `fpu_fdiv_pc24`, `fpu_fdiv_pc53`, `fpu_fdiv_pc64`, `fpu_int_conv_m16`, `fpu_int_conv_m32`, `fpu_int_conv_m64`, `fpu_denormal_audio`, `fpu_mf_ne`, `fpu_fwait`, `fprem_v9`, `fprem1_v9`, `fprem_denormal`, `fprem1_denormal`, `fprem_finite_inf`, `fprem1_inf_invalid`.
- **MMX & SSE1 integer MMX extensions (`10`):** `mmx_alu`, `mmx_shifts`, `mmx_state`, `mmx_alias`, `mmx_exc`, `mmx_x87_transitions`, `mmx_extended`, `mmx_shift_reg`, `mmx_movd_pingpong`, `mmx_x87_switch`.
- **Protected mode, exceptions, priority & instruction restart (`20`):** `core_fault_watchdog_recovery`, `pm_exceptions`, `pm_alignment_check`, `pm_segments`, `pm_gates_rings`, `pm_task_switch`, `pm_v86`, `pm_sysenter`, `pm_int_nesting`, `pm_debug_regs`, `priority_segment_page`, `priority_alignment_page`, `priority_privileged_page`, `priority_lock_decode_page`, `priority_page_permissions`, `priority_fetch_operand`, `restart_pusha_popa`, `restart_enter_leave`, `restart_far_call_retf`, `restart_iret`.
- **Paging & memory (`10`):** `pg_map_alias`, `pg_faults`, `pg_accessed_dirty`, `pg_global`, `pg_pse4m`, `pg_pae`, `pg_pse36_permissions`, `mem_unaligned`, `mem_unaligned_page_split`, `mem_lock`.
- **CPU identification & control registers (`2`):** `sys_cpuid_leaves`, `sys_cr_regs`.

**Explicitly excluded groups:**
- `3dnow_*`, `cyrix_*`, `pm_syscall`, `pm_rt_syscall`: AMD/Cyrix vendor-specific ISA extensions outside Intel Pentium 4 Northwood (`xp-p4`).
- `cs_*`, `io_poll_*`, `pm_a20_toggle`, `mem_mmio_vs_ram_*`: 86Box chipset, ISA I/O, A20 gate, and VGA VRAM polling microbenchmarks.
- `sys_irq_*`, `sys_hlt_idle`, `sys_apic_timer_rate`, `fpu_mf_irq13`, `heavy_apic_*`: host-scheduler-sensitive interrupt rate benchmarks and pre-486 external IRQ13 FPU error wiring (`xp-p4` uses native `CR0.NE=1` `#MF`, covered by `fpu_mf_ne`).
- `mem_cache_ctl`, `mem_cache_off_loop`, `sys_msr_rw`: `REQ_NOHV` / hardware cache-disable timing / arbitrary MSR writes unsuitable for virtualized/TCG accuracy verification.
- `*_burn`, `*_rate*`, `*_footprint*`, `*_bandwidth`, `*_storm`, `heavy_*`, `rw_*`, `int_smc_*`: long-running throughput, soak, and SMC rate benchmarks.

---

## 5. Observed Prototype Results & Genuine QEMU TCG Findings

Verified on GitHub Actions workflow `.github/workflows/cpuburn-prototype.yml` (run `48573349952`, commit `f271a0d`, floppy SHA-256 `b3ea68a72fcb2ffb742d664fad60b51bc4f1fdba6747335e2de571a10ff3330d`):

| Platform & Host (NOT physical Northwood) | Mode | Selected (90) | `FAULT` / `SKIP` | `FPUPROBE` | `Y2KBOX_FP_PATH_STATS` | Elapsed |
| --- | --- | --- | --- | --- | --- | --- |
| Linux (`AMD EPYC 9V74`, virtualized) | `tcg-softfloat` | 86 pass / 4 fail | 0 / 0 | `softfloat (exact_reduction)` | `en=0 fast=0 soft=232469` | 6.9s |
| Linux (`AMD EPYC 9V74`, virtualized) | `tcg-combined` | 86 pass / 4 fail | 0 / 0 | `softfloat (exact_reduction)` | `en=1 fast=219633 soft=12836` | 6.8s |
| Linux (`AMD EPYC 9V74`, `/dev/kvm`) | `kvm` | **90 pass / 0 fail** | 0 / 0 | `native (x87_pi66)` | n/a | 6.3s |
| Windows (`Windows 2025Server`, `AMD64 F25 M1 S1`) | `tcg-softfloat` | 86 pass / 4 fail | 0 / 0 | `softfloat (exact_reduction)` | `en=0 fast=0 soft=232469` | 9.8s |
| Windows (`Windows 2025Server`, `AMD64 F25 M1 S1`) | `tcg-combined` | 86 pass / 4 fail | 0 / 0 | `softfloat (exact_reduction)` | `en=1 fast=219633 soft=12836` | 9.0s |

- **100% PASS across all integer (`14/14`), x87 (`34/34`), MMX (`10/10`), and CPUID/CR (`2/2`) workloads** on Linux TCG, Windows TCG, and Linux KVM, with **`0` status divergences and `0` checksum (`sum`) divergences** between `tcg-softfloat` and `tcg-combined`, and **`0` diffs** between Linux and Windows TCG.
- `sse_fast=0 / sse_soft=0` confirms `cpuburn-test` does **not** exercise SSE/SSE2 floating-point instructions (those remain covered by `xp/sseverify/` and `xp/fpuverify/`).
- **4 genuine upstream QEMU i386 TCG architectural gaps surfaced** (all 4 pass on Linux KVM and fail identically on Linux and Windows TCG; left unmodified in this prototype PR and tracked for separate scoped follow-up PRs):
  1. **`pg_pse36_permissions` (genuine QEMU i386 TCG bug):** `target/i386/tcg/system/excp_helper.c:495-497` (`do_fault_rsvd`) sets `error_code = PG_ERROR_RSVD_MASK` (`0x08`) without `PG_ERROR_P_MASK` (`0x01`), producing `#PF` error code `0x0c` instead of architectural `0x0d` (`RSVD|U|P`) on a present PSE-36 PDE with reserved bit 21 set.
  2. **`priority_segment_page` (upstream QEMU i386 TCG limitation):** On a byte-granular DPL3 data segment (`DS`/`FS`) whose access exceeds the segment limit inside a non-present page, IA-32 hardware (and KVM) checks segment limits before paging and raises `#GP(0)`; QEMU i386 TCG omits flat/data-segment limit checks before softmmu translation and raises `#PF(4)`.
  3. **`pm_alignment_check` & `priority_alignment_page` (known upstream QEMU i386 TCG limitation):** QEMU i386 TCG does not enforce ring-3 alignment checking (`CR0.AM=1 && EFLAGS.AC=1 && CPL==3 -> #AC(17)`).

---

## 6. Recommendation

Keep `xp/cpuburn/` and `.github/workflows/cpuburn-prototype.yml` as an **additional, non-blocking experimental/manual verification stage** (or nightly regression check once/if follow-up PRs resolve the targeted QEMU TCG gaps):
- **Value demonstrated:** Fast (~7–10s per mode), deterministic, OS-free, reproducible floppy build, bit-exact Linux/Windows TCG parity, independently verifies integer, x87, MMX, protected-mode, privilege/gate/task-switch/V86/SYSENTER, instruction-restart, and paging behavior, and already caught a real upstream QEMU `#PF` `RSVD|P` error-code bug (`excp_helper.c:496`).
- **Why not promote to a blocking PR gate yet:** It contains 4 known upstream QEMU TCG architectural failures (`#AC`, segment-limit-before-`#PF`, and `do_fault_rsvd` missing `P`), does not test SSE/SSE2 floating-point, and runs on hosted x86-64 VMs rather than physical Pentium 4 Northwood hardware.
