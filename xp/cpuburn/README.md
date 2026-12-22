# Y2KBox `cpuburn-test` Independent CPU Verification Stage

This directory contains Y2KBox's **strict, required independent CPU/system verification stage** integrating upstream [`solskogen/cpuburn-test`](https://github.com/solskogen/cpuburn-test) against Y2KBox's `qemu-system-i386` (`-cpu xp-p4`) inside `.github/workflows/build.yml`.

> **Scope & Contract:**
> - This suite **supplements** — and does **not** replace or weaken — `xp/x87verify/`, `xp/sseverify/`, `xp/fpuverify/`, or the bare-metal checks in `.github/workflows/build.yml`.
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

The upstream source is fetched and verified at build time rather than vendored or patched inside the Y2KBox tree.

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

Strict CI invocation (Linux KVM + TCG):

```bash
python3 xp/cpuburn/run_cpuburn.py \
  --qemu build/qemu-system-i386 \
  --pcbios pc-bios \
  --image build/cpuburn-image/floppy.img \
  --modes tcg-softfloat tcg-combined kvm \
  --memory 64 \
  --timeout 300 \
  --strict \
  --output-dir build/cpuburn-results
```

Strict CI invocation (Windows TCG):

```bash
python3 xp/cpuburn/run_cpuburn.py \
  --qemu build/qemu-system-i386.exe \
  --pcbios pc-bios \
  --image build/cpuburn-image/floppy.img \
  --modes tcg-softfloat tcg-combined \
  --memory 64 \
  --timeout 300 \
  --strict \
  --output-dir build/cpuburn-results
```

Unit tests for the parser, classifier, stats verifier, cross-mode diff, and strict CI gates (`12/12` tests):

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
  - `kvm`: `-accel kvm` on Linux when `/dev/kvm` is accessible; otherwise records explicit `SKIPPED_NO_KVM` (treated as a hard failure under `--strict` / `--require-kvm`, never faked or counted as pass).

### Strict CI Enforcement & Classification Policy

- **No global percentage-pass threshold.** Every single workload outcome is preserved individually in `results.json` and `summary.md`, alongside untouched raw `*.serial.log`, `*.qemu.stderr.log`, and `*.fp_stats.txt` artifacts.
- **Strict `--strict` gates (`build.yml`):**
  1. Every requested execution mode must finish with `run_status == PASS` (`90/90` selected pass, `0` fail, `0` fault, `0` skip, `0` missing).
  2. When `kvm` is requested, `SKIPPED_NO_KVM` fails the job (`--require-kvm` implied by `--strict`).
  3. Any mode with native host-x87 enabled (`tcg-combined`, `tcg-hx87`) must report `hx87_fast > 0` in `Y2KBOX_FP_PATH_STATS`.
  4. Cross-mode status divergences must be `0`, and `tcg-softfloat` vs `tcg-combined` checksum (`sum`) divergences must be `0`.
- **Distinct terminal states:** `PASS`, `FAIL`, `FAULT`, `INCOMPLETE_SKIP` (`SKIP` on any selected workload is **never** treated as `PASS`), `TIMEOUT`, `INFRASTRUCTURE_ERROR` (missing `DONE`, premature QEMU exit/crash, `FATAL` guest line, `SUMMARY` count mismatch against parsed `TEST` lines, missing selected workloads, or missing/inconsistent `Y2KBOX_FP_PATH_STATS`), and `SKIPPED_NO_KVM`.
- **Harness-injected `cpu_model_contract`:** Upstream `cpuburn-test` unconditionally runs `cpu_model_contract` even when `ONLY` omits it. Because upstream `src/cpu_models.h` models 86Box i486 through Pentium II / Celeron Mendocino / VIA C3 Samuel and does not include Intel Family 15 Model 2 (`xp-p4`), `cpu_model_contract` deterministically emits `SKIP (model_contract_unavailable)`. The runner reports this record separately under `harness_injected` while requiring 100% of the 90 explicitly selected `ONLY` records to execute without `SKIP`.

### Why `FPUPROBE` Does Not Prove Host-x87 Fast-Path Execution

Guest `FPUPROBE` only evaluates `1/3` at 64-bit precision (checking the low 11 significand bits) and `FSIN` at `2^62 - 38912`. That distinguishes 53-bit host-`double` FPU emulators (`backend=host`) from 80-bit extended-precision backends (`backend=softfloat` under TCG, `backend=native` under KVM). Because both Y2KBox SoftFloat (`Y2KBOX_NO_HX87=1`) and Y2KBox's native host-x87 fast path (`Y2KBOX_NO_HX87=0`) produce full 80-bit results under TCG, guest `FPUPROBE` reports the exact same `backend=softfloat (fsin=exact_reduction)` in both modes.

Proving whether Y2KBox actually executed its native host-x87 fast path therefore relies on QEMU's `Y2KBOX_FP_PATH_STATS=1` runtime counters (`hx87_fast` vs `hx87_soft`), which `run_cpuburn.py --strict` parses and enforces on every TCG run. The parser also accepts the optional `hx87_jit_enabled` / `hx87_jit_fast` and `hsse_jit_enabled` / `hsse_jit_fast` fields when present, so artifacts can expose JIT activity. These optional fields are diagnostic; the cpuburn strict gate does not independently require JIT hits.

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

## 5. Fixed QEMU i386 TCG Gaps & Verified Strict CI Results

The initial PR #27 integration exposed four upstream QEMU i386 TCG architectural discrepancies (all four passed on Linux KVM and failed identically on Linux and Windows TCG). All four were fixed in QEMU i386 TCG and locked down with a dedicated 25-case bare-metal regression suite (`xp/bench/tcg_arch_test.asm`, run on Linux TCG, Linux KVM, and Windows TCG in `.github/workflows/build.yml`):

1. **`pg_pse36_permissions`:** Fixed `target/i386/tcg/system/excp_helper.c` (`do_fault_rsvd`) to set `PG_ERROR_RSVD_MASK | PG_ERROR_P_MASK` so reserved-bit `#PF` on present entries reports `P=1` (`0x0d`/`0x0f`/`0x09`/`0x0b`).
2. **`priority_segment_page`:** Added protected-mode segment limit and access-rights checks (`HF_SEGLIM_MASK` fast path + `helper_seg_check` raising `#GP(0)` / `#SS(0)`) ahead of paging translation (`#PF`) and `#AC`, with zero translation overhead for standard flat 4 GiB RW `DS`/`ES`/`SS` segments.
3. **`pm_alignment_check` & `priority_alignment_page`:** Added ring-3 alignment checking (`HF_AM_MASK` tracking `CR0.AM` combined with `HF_AC_MASK` and `CPL == 3 -> #AC(17), err=0`) after segment checks and before paging, preserving aligned `#PF` and SSE `MO_ALIGN_16` `#GP(0)` behavior.

Verified on `.github/workflows/build.yml` (run `48757874832`, commit `1b710cd55e`, floppy SHA-256 `b3ea68a72fcb2ffb742d664fad60b51bc4f1fdba6747335e2de571a10ff3330d`):

| Platform & Host (NOT physical Northwood) | Mode | Selected (90) | `FAULT` / `SKIP` | `FPUPROBE` | `Y2KBOX_FP_PATH_STATS` | Elapsed |
| --- | --- | --- | --- | --- | --- | --- |
| Linux (`Intel(R) Xeon(R) 6975P-C`, virtualized) | `tcg-softfloat` | **90 pass / 0 fail** | 0 / 0 | `softfloat (exact_reduction)` | `en=0 fast=0 soft=232469` | 6.4s |
| Linux (`Intel(R) Xeon(R) 6975P-C`, virtualized) | `tcg-combined` | **90 pass / 0 fail** | 0 / 0 | `softfloat (exact_reduction)` | `en=1 fast=219633 soft=12836` | 6.4s |
| Linux (`Intel(R) Xeon(R) 6975P-C`, `/dev/kvm`) | `kvm` | **90 pass / 0 fail** | 0 / 0 | `native (x87_pi66)` | n/a | 9.1s |
| Windows (`Windows 2025Server`, `AMD64 F26 M2 S1`) | `tcg-softfloat` | **90 pass / 0 fail** | 0 / 0 | `softfloat (exact_reduction)` | `en=0 fast=0 soft=232469` | 6.4s |
| Windows (`Windows 2025Server`, `AMD64 F26 M2 S1`) | `tcg-combined` | **90 pass / 0 fail** | 0 / 0 | `softfloat (exact_reduction)` | `en=1 fast=219633 soft=12836` | 6.2s |

- **100% (`90/90`) PASS across every supported CI execution configuration**, with **`0` status divergences and `0` checksum (`sum`) divergences** across `tcg-softfloat` and `tcg-combined`, and bit-identical `Y2KBOX_FP_PATH_STATS` across Linux and Windows.
- `sse_fast=0 / sse_soft=0` confirms `cpuburn-test` does **not** exercise SSE/SSE2 floating-point instructions (those remain covered by `xp/sseverify/` and `xp/fpuverify/`).

---

## 6. Required CI Integration (`.github/workflows/build.yml`)

`cpuburn-test` is wired directly into the required `build` workflow (replacing the retired `.github/workflows/cpuburn-prototype.yml`):

- **`cpuburn-image`:** Runs `xp/cpuburn/test_run_cpuburn.py` (`12/12`) and builds/uploads the deterministic `cpuburn-floppy-image` artifact.
- **`cpuburn-linux`:** Depends on `linux` (staged `qemu-system-i386-linux` artifact) + `cpuburn-image`, runs `run_cpuburn.py --strict --modes tcg-softfloat tcg-combined kvm`, uploads `cpuburn-verification-linux` (always uploaded on failure too for diagnosis), and fails the `build` workflow on any strict-gate violation.
- **`cpuburn-windows`:** Depends on `windows` (staged `qemu-system-i386-windows` console executable + UCRT64 runtime DLLs + `pc-bios/`) + `cpuburn-image`, runs `run_cpuburn.py --strict --modes tcg-softfloat tcg-combined`, uploads `cpuburn-verification-windows`, and fails the `build` workflow on any strict-gate violation.
