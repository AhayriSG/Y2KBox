# Y2KBox handoff  -  READ THIS FIRST

Files: `HANDOFF.md` (context, rules, design notes) - `TASKS.md` (claimable work queue) -
`WORKLOAD_ACTIVE_SESSION.md` (latest ten sessions) - `WORKLOG_INDEX.md` (historical navigation) -
`WORKLOG.md` (append-only chronological archive) - `README.md` (user-facing project overview).
Repo: https://github.com/AhayriSG/Y2KBox , branch `main` (always keep it building).

## 0. If you are a new AI/human taking over (2 minutes)

### CI Baseline and Known-Gap Review — Mandatory Before New Work

Before starting any new contribution, implementation task, PR, or commit series, inspect the latest relevant GitHub Actions results on `main` and the current verification summaries.

Do not begin implementation based only on an old handoff, previous conversation, or remembered test results. The CI results are the current evidence of what is passing, what is failing, what is skipped, and which architectural discrepancies remain acknowledged.

At the beginning of each new task:

1. Inspect the latest successful and failed GitHub Actions runs relevant to the proposed work.
2. Read the actual verification summaries and artifacts, not just the overall green/red workflow badge.
3. Record the current known upstream QEMU gaps, their classifications and case counts.
4. Identify which verification stages ran, which were skipped, and the hardware provenance of the reference results.
5. Review the relevant native fast-path versus software-fallback comparisons and per-operation execution counts where available.
6. Explicitly acknowledge this baseline in the implementation plan or coding-agent prompt before changing code.

### Additional requirements for TCG and FPU optimization work

Before modifying TCG translation, native host-x87/SSE/SSE2 fast paths, SoftFloat fallbacks, or related execution state:

- Understand the current Stage 1 hardware-reference discrepancies affecting the operations being changed.
- Understand the current Stage 2 fast-path versus software-fallback equivalence results.
- Preserve existing known-gap classifications and regression cases unless an independently verified architectural fix justifies changing them.
- Do not mistake agreement between two QEMU execution paths for proof of correctness against physical hardware.
- Measure native fast-path execution counts to establish that the optimization is actually exercised.
- Compare the changed binary against the same binary with the relevant optimization disabled, rather than relying on historical benchmark results.
- Check for interactions with x87/MMX/SSE/SSE2 state, exceptions, rounding, and host-state restoration.

### During implementation and before merging

- Recheck CI whenever a change affects execution semantics, verification coverage, or the established baseline.
- Investigate new failures and newly classified gaps rather than silently accepting them.
- Never weaken tests, remove known-gap cases, or alter hardware-reference expectations merely to obtain green CI.
- Record newly discovered discrepancies with reproducible evidence and explicit classifications.
- Before merging, inspect the final head commit's actual workflow conclusions and verification summaries. A skipped, unavailable, or unexecuted stage must never be reported as a pass.

The objective is to ensure every new contribution starts with an accurate understanding of the current architectural and performance baseline, and that subsequent changes improve it without hiding existing problems.


1. Read `AGENTS.md` first. For onboarding, read only sections 0-3 of this file,
   the task-heading/status overview in `TASKS.md`, and the complete entry for the
   task you will claim or continue. Read `WORKLOAD_ACTIVE_SESSION.md` and
   `WORKLOG_INDEX.md`. Do not read this entire handoff, the entire task archive,
   or the full `WORKLOG.md` by default. Use the index to open only relevant
   historical sessions, and verify important old claims against current source
   and current owner decisions. This handoff describes the owner/maintainer
   workflow; external contributors should follow `CONTRIBUTING.md` and submit
   pull requests to `main`.
2. Follow the model-specific local build policy in section 7: Gemini 4 Neon has
   standing authorization for ordinary local configure/build and standard checks;
   all other agents need explicit owner authorization. Gemini 4 Neon also has
   standing authorization for relevant, bounded benchmark/A-B work; all other
   agents need explicit authorization. Claude's configured status hook reports pushed CI/Codacy results on a later prompt; Gemini/Codex sessions must finish without polling and leave result review to the owner or a later session.
3. **Owner/maintainer agent workflow:** work directly on `main`, commit small,
   and push often. Do not create branches or pull requests on your own initiative for
   this authorized maintainer workflow; create one only when the owner explicitly asks
   for it (the owner may also open a pull request himself). Before every write, fetch the latest `main` and the exact
   target file; verify the HEAD and file blob SHA, and abort/reapply if either has
   moved. Never force-push. This is not the workflow for external contributors.
4. Checkpoint proactively; do not wait until the execution budget is nearly exhausted.
   Push a coherent, safe, recoverable state directly to `main` (never knowingly push
   broken or internally inconsistent changes), then update `TASKS.md` with the current
   status and an exact "Resume here:" instruction, append completed work/evidence/
   outstanding issues to `WORKLOG.md`, and add the concise matching entry to
   `WORKLOAD_ACTIVE_SESSION.md`. If no safe checkpoint exists, do not push broken
   changes merely to preserve progress; document the unpushed work and recovery steps.
The normal workflow is sequential handoff between agents (for example, Claude to Gemini or Codex); the shared files are the durable continuity record, not a shared live memory. Parallel work is allowed only when deliberately intended, with task claims coordinated and writes to `main` serialized. If two tasks touch `hw/i386/pc*.c` (T01, T05, T06), coordinate through TASKS.md.

## 1. Project aim and non-negotiable constraints (owner decisions)

* **Only Windows XP 32-bit guests.** Target: `qemu-system-i386` only; the shipped product executable is
  `y2kbox` (`y2kbox.exe` on Windows), built from that target with the SDL2 + Dear ImGui frontend.
  `qemu-system-i386` remains the headless binary used by CI checks. No 64-bit guests.
* **Guest hardware is fixed** (owner decisions, 2026-11-14):
  - guest RAM **2048 MB, set automatically, NOT user-configurable** (no RAM option at all,
    no 3.5 GB mode, no above-4G / 64-bit-hole logic);
  - guest CPU: model `xp-p4` (Pentium 4 Northwood class), **SSE2 is the maximum**
    (no SSE3/SSSE3/SSE4/AVX in the guest, so those translators can be deleted);
  - **Exactly 1 vCPU** (uniprocessor); multi-vCPU/SMP configurations are outside the product target.
    (decision and reasoning in section 4, Q1);
  - no user-facing QEMU flags (-smp, -cpu, -m, -machine ...). Our own front end will only
    ask for: qcow2 disk (made with qemu-img), floppy image, CD/ISO image.
* **Host accelerator policy (owner decision, 2026-11-19; clarified 2026-11-19):** Linux
  builds and runtime are KVM-only. KVM is mandatory: if `/dev/kvm` is missing or inaccessible,
  the launcher must stop with a clear message telling the user to enable KVM and grant the
  required access. There is no supported Linux TCG runtime fallback. Windows builds are
  TCG/MTTCG-only; WHPX and every other Windows hardware-accelerator path remain out of scope.
  TCG performance development is exclusively for Windows. The XP guest/device target is unchanged.
  * **Current restoration status:** the Linux x86 KVM implementation and build wiring
    have been restored on main. T17 remains in progress until KVM runtime validation on a KVM-capable host is
    completed. Do not claim
    Linux runtime success from compile-only CI.
  * TCG optimization work is exclusively Windows-focused. Internal TCG-only Linux CI/
    development builds may be used when useful, but they are not supported Linux product
    builds or a runtime fallback; Linux TCG timings are not a product performance target.
  * The XP PC machine does not expose IOMMU hotplug or emit DMAR/IVRS tables. The x86 IOMMU
    stub/interface remains only for the generic KVM split-irqchip path. SEV kernel-loader and
    pflash hooks, TDX TDVF setup, and SGX EPC ACPI state are removed. CPU feature-masking
    stubs remain so unsupported features are not exposed. VFIO is disabled in the XP device
    config; removing its dead machine compatibility hook must not remove generic KVM support.
    Optional KVM RAPL guest energy-MSR emulation is unsupported; its vmsr_energy backend was
    removed during XP pruning.
  * **KVM trace-generation checkpoint (2026-11-19):** the restored KVM trace-event
    directories are registered in root `meson.build`. Their directory-local `trace.h`
    wrappers were initially missing, causing undeclared trace calls and linker failures;
    the three wrappers have since been restored from the exact upstream baseline. Linux
    KVM build/CI validation is restored; KVM runtime validation on a KVM-capable host
    remains a separate requirement before T17 can be closed.
* **Host:** x86-64, **x86-64-v3 minimum**, **Windows and Linux only** (no macOS, BSD,
  Solaris, ...). AVX-512 stays runtime-detected (measured: no gain for SSE2 guests).
* **SDL display policy (owner decision, 2026-11-22):** SDL is a fixed-size
  virtual monitor, not a host-resizable desktop window. In windowed mode, create
  a decorated but non-resizable SDL window; the guest display surface is the sole
  source of its client-area dimensions. The titlebar maximize/resize affordance
  must be unavailable/disabled through SDL's non-resizable window style.
  Guest resolution changes may resize the window programmatically. Host
  `SDL_WINDOWEVENT_RESIZED` and `SDL_WINDOWEVENT_SIZE_CHANGED` notifications
  must never be forwarded to `qemu_console_set_ui_info()` or otherwise change
  guest display geometry; if a window manager changes the window size anyway,
  restore the current guest surface dimensions. Fullscreen desktop sizing is
  host-display presentation only and must not change the guest resolution.
  Interactive fullscreen toggling remains `Ctrl+Alt+F`. Do not modify mouse
  emulation or coordinate mapping to compensate for host-side resizing.

* **Performance is the point, for ALL guest instruction classes** (integer, flags, x87,
  MMX/SSE/SSE2, string ops, memory/MMU, interrupts and ring transitions, I/O), not only
  SSE2. SSE2 was merely the first thing measured. See T13.

* **GPU Compatibility Identity (Display UI):** selecting `NVIDIA GeForce 6800 GT (10DE:0045)` changes the guest-visible compatibility identity; it does **not** emulate a physical NVIDIA GeForce card and does not mean users should install NVIDIA GPU drivers. This identity option exists to improve compatibility with some games (for example, *The Sims 2*). Users should install/configure the VMware SVGA II guest driver by following the **Usage Guide** in Y2KBox UI → Help. Do not confuse the compatibility identity with the actual virtual GPU/driver stack.
* **3D: VMware SVGA3D via qemu-vmvga** (https://github.com/qemus/qemu-vmvga: VMware SVGA II
  device with SVGA3D rendered through DXVK; XP driver = VMware Tools 10.0.12, SVGA driver 12.01.08).
  Owner proposed this on 2026-11-14 instead of the VBoxVGA 5.2.x plan; evaluated in section 8a.
  **VBoxVGA 5.2.x remains the documented fallback/alternative** (task T16, notes in 8b).
  Rejected by owner: qemu-3dfx (per-game guest wrappers); virglrenderer / viogpu3d /
  SoftGPU / Wine9x are "not mature enough" for XP (they remain useful references).
* Delete unrelated QEMU code freely as long as the Windows XP-32 guest continues to work
  under Windows TCG and Linux KVM product builds/runtime remain functional. Linux KVM is
  mandatory for the Linux product; Linux TCG is not a supported fallback.
* Own SDL2 + Dear ImGui frontend (T12): implemented, with Dear ImGui as the chosen primary UI (see T12 in `TASKS.md`).

## 2. Current state snapshot (update when it changes)

* Builds and passes the checks on Linux AND Windows (GitHub Actions, MSYS2 UCRT64) - keep CI green. macOS/BSD code removed (T03 pass 1).
* Accelerator policy: Linux product builds expose/use KVM only; Windows builds expose/use TCG only. Only
  `pc-i440fx-11.2` (alias `pc`) remains. Default CPU `xp-p4` (verified in-guest: family 15,
  SSE2 yes, SSE3/SSSE3/SSE4/AVX no); default RAM 2 GiB below 4 GiB (e820 verified);
  exactly 1 vCPU; `max_cpus` is 1 and the `-smp` CLI option is removed. SeaBIOS booted with 2 vCPUs in historical testing before this restriction; that configuration is no longer supported. The owner has booted an XP SP3
  desktop and run XP games. Remaining VMware driver, 3D API, and per-game compatibility
  checks require owner-run guest validation (see the manual checklist in TASKS.md)
  alongside the active agent investigations.
* Source tree 41 MB (upstream 171 MB). 91 enabled device symbols (~247 listed devices).
* Done: see `WORKLOG.md`. In progress: see `TASKS.md` (CLAIMED/PAUSED).
* **T09 / T10 integration on `main`:** `qemu-vmvga` (`vmvga` SVGA II + SVGA3D,
  `vmmouse`, `vmport` with TCG Ring-3 `0x5658`/`0x5659` backdoor exemption) is the
  default and only display device, with Linux `dxvk-native` and Windows
  `d3d9.dll`/`d3d11.dll` host backends. T09 integration and its CI checks are
  complete; T10 host-backend integration is also committed and CI-verified.
  XP driver, display/2D, D3D API, and game compatibility observations are tracked
  separately in the owner-run guest validation checklist in TASKS.md.
* T13a host-x87 arithmetic/load and normal-finite FST m32/m64 fast paths are implemented. Windows five-run A/B medians: FST m32 2.474809 s -> 2.383368 s (+3.69%, 1.038x); FST m64 2.508467 s -> 2.359847 s (+5.92%, 1.063x). These are focused hot-cache results, not general workload gains; see TASKS.md and xp/bench/README.md. Further x87 expansion remains PAUSED; retain the existing guarded fast paths and differential test, and revisit only if representative profiling justifies more work.
* T13d legacy XMM register caching (`c272958`) and the Win64 five-register pressure guard are implemented. Linux A/B: 0.877822 s before vs 0.872720 s after, +0.58% (1.006x). Windows A/B: 3.166927 s before vs 3.132343 s after, +1.09% (1.011x). Both are effectively near-neutral shared-runner measurements, not demonstrated speedups. Windows benchmark setup now uses awk and the UCRT64 runtime directory on `PATH`; both executable preflights and all six benchmark runs succeeded.
* Known "still ON because machine code calls them": memory hotplug, DIMM/NVDIMM, CXL,
  HMAT, VIOT, VMGENID, VMCLOCK, ERST, ACPI CPU/memory hotplug (T01 removes them).

## 3. Code map (where things live)

* TCG core: `tcg/` ; x86 host backend: `tcg/x86_64/` ; x86 guest frontend:
  `target/i386/tcg/` (`decode-new.c.inc`, `emit.c.inc`, `translate.c`).
* PC machine: `hw/i386/pc.c`, `pc_piix.c`, `x86-common.c`, `acpi-build.c`.
* Memory core: `system/physmem.c`, `system/memory.c`. Devices: `hw/*/`.
* Scripted removals: `xp/strip/*` (reproducible). Benchmarks/tests: `xp/bench/`.
* Option defaults: `meson_options.txt` (`x86_version` = 3), device set:
  `configs/devices/i386-softmmu/default.mak`.

## 4. Decisions on the former open questions (owner answers + rationale)

**Q1 vCPU count / host threads / HAL (owner decision, 2026-11-24).** Y2KBox has a strict
**one-vCPU uniprocessor target**. `default_cpus` and `max_cpus` are both 1, and the QEMU
`-smp` command-line option is removed; multi-vCPU/SMP configurations are not supported.
This is a product-scope decision, not a claim that multiple vCPUs are technically impossible
or slower in every workload. Windows XP-era dual-core systems were period-appropriate, but
multi-vCPU TCG/MTTCG execution adds cross-vCPU coordination and synchronization that can
create overhead, particularly for workloads dominated by one guest thread. The impact is
workload-dependent; do not describe two vCPUs as universally slower. Y2KBox chooses the
simpler fixed uniprocessor target and keeps the XP guest on the uniprocessor ACPI PC HAL.
Do not add a second vCPU or experimental SMP mode without an explicit owner decision to
revise this target.
Host threads remain distinct from guest vCPUs: QEMU also runs the main loop/IO, audio,
and 3D rendering on host threads. **Thread pinning** (vCPU thread on a dedicated
fast core, others elsewhere, Windows and Linux affinity APIs) is task T14 and must retain
the fixed one-vCPU guest configuration. Note: "host passthrough" CPU models are a KVM
concept and do not apply to TCG (the guest CPU is emulated); what we *can* do is use host
CPU features inside TCG (AVX2/BMI/etc. already assumed) and pass host resources such as the
GPU through our own 3D path.

**Q2 3D method (owner: unsure, then proposed qemu-vmvga).** Decision (updated 2026-11-14):
**primary = qemu-vmvga (VMware SVGA II + SVGA3D, DXVK backend)**, integration tasks T09-T10 plus owner-run validation; VBoxVGA 5.2.x
(Chromium-based host service) is the frozen alternative, task T16. Reasoning in 8a: an implementation already exists for the same QEMU generation, GPL-2.0-or-later,
XP explicitly supported, no 100k-line port of legacy VirtualBox/Chromium code. XP now boots in the
owner's environment; remaining D3D9 acceleration, D3D8/DirectDraw coverage, and Windows-host
visual correctness require owner-run validation per workload (checklist in TASKS.md).

**Q3 NIC / storage drivers (owner proposed VirtIO as a faster path).** The standard XP
launch profile now uses **VirtIO Net + VirtIO Block**: `virtio-net-pci` for networking and
`virtio-blk-pci` for the system disk. Linux and Windows CI both pass on the validated
source state at `d95d75703577a65e913d2451d0f01bfbb915a477`; owner reports that QEMU launches
and boots XP with VirtIO enabled and that initial interactive performance is substantially
better. The minimal guest VirtIO source set was restored from upstream QEMU 11.1.90
(`9d7d057a558b9a1c232cea390b4481dd20d9c9ce`), including shared core, PCI transport,
Block/Net frontends and implementations, and required headers.

The earlier Linux failures were host-backend build-gate issues, not guest VirtIO queue
requirements. The product explicitly disables `vhost_kernel`, `vhost_user`,
`vhost_crypto`, `vhost_net`, and `vhost_vdpa`; plain guest VirtIO uses QEMU userspace
queues. The optional `efi-virtio.rom` request was removed because this BIOS-based XP
product does not ship a UEFI PXE ROM. Keep Linux KVM and Windows TCG policies unchanged.

Keep **PIIX IDE** and **RTL8139** enabled as independent fallbacks. A later frontend
enhancement (outside the implemented T12 milestone, which exposes no virtual-hardware selectors)
should expose independent network-adapter and system-disk-controller selectors, with VirtIO Net and VirtIO Block as their defaults. The CD-ROM is deliberately
separate: retain the existing **PIIX IDE CD-ROM** as the default, preserving its optical
drive emulation behavior. That enhancement may offer an optional **VirtIO SCSI CD-ROM** choice after
the SCSI device implementation and XP driver path are restored and validated; do not
enable VirtIO SCSI in the current Block/Net restoration.

For pointing input, the supported product device is the PC machine's default **PS/2 IntelliMouse**.
Do not add USB mouse (`usb-mouse`) or USB tablet (`usb-tablet`) selectors or recommend
those devices for XP games; their relative/absolute input behavior can cause tracking,
camera-recentering, and legacy DirectInput compatibility problems. Keep the shared USB HID
implementation available for USB keyboard support, but do not remove or fork upstream HID
source merely to hide its optional mouse/tablet models. They are not part of Y2KBox's
supported device profile and must not be instantiated by product presets.

For a fresh XP installation, load the XP x86 `viostor` driver from
`virtio-win-0.1.141_x86.vfd` through text-mode Setup's F6 flow; install XP x86 NetKVM
after setup. An existing IDE installation must have `viostor` installed before switching
its boot disk to VirtIO Block. Owner-led disk/network performance comparisons remain
manual; do not add recurring CI performance benchmarks.
**Q4 RAM.** Current decision (owner): always 2048 MiB, automatic, no user setting.
Implemented as `mc->default_ram_size = 2 GiB` in `hw/i386/pc.c`; the above-4G/hole64
code is dead and is removed by T01. This is a product default, not a claim that 32-bit
XP cannot use more physical RAM. A future GUI option up to 4 GiB may be considered,
but actual XP-visible RAM can be lower because PCI/MMIO ranges occupy part of the
32-bit physical address space. More guest RAM does not enlarge a normal 32-bit
process's default 2 GiB user virtual address space; XP Professional's /3GB boot
switch and an executable's LARGEADDRESSAWARE flag are separate, compatibility-sensitive
requirements for a process to use up to 3 GiB.

## 5. Findings and design notes (evidence)

### 5a. SSE2 performance diagnosis
* AVX-512 on/off: reg loop 3.13 s vs 3.09 s; mem loop 8.11 s vs 8.14 s -> no gain.
* Register SSE2 ops are already inline TCG vector ops (add_vec, mul_vec, xor_vec,
  cmp_vec, shri_vec...), but each is `ld_vec env -> op -> st_vec env` (XMM regs are not
  TCG globals; keeping them in host regs is T13). T04 now lowers legacy XMM
  PSHUFD/PSHUFLW/PSHUFHW, PUNPCK*, PACK*, and SHUFPS through native host vector ops;
  MMX and VEX/YMM forms retain their existing helper paths. Dedicated shuffle/pack
  functional tests pass on Linux and Windows CI. Linux CI's isolated PSHUFD benchmark
  measured 3.083675 s baseline vs 3.166926 s T04 (median of five, AMD EPYC 9V74;
  -2.70%, 0.974x). This does not show a speedup; the small difference from one shared
  runner is not conclusive evidence of a regression. See xp/bench/README.md.
* T13d (implementation commit `c272958`): eligible legacy XMM register-only operations now
  keep values in TCG EBB vector temporaries across consecutive instructions. The cache lazily
  loads guest XMM state, tracks dirty registers, and flushes/frees before non-cacheable
  instructions, exceptions, and TB exits. MMX, VEX/YMM, memory operands, and unsupported vector
  operations keep their previous paths. The cache covers packed integer arithmetic, compare,
  min/max/multiply, logical operations, immediate PSRLD, and the T04 shuffle/unpack/pack family.
  The shuffle functional test adds a MOVD barrier case. Linux CI compared the same 100M-iteration
  `sse2.asm` image against the pre-cache artifact (run 44156398064), median of three runs:
  0.877822 s before vs 0.872720 s after (+0.58%, 1.006x). The Win64 refinement caps live
  cached guest XMM values at five and preflights each instruction's complete operand set.
  Windows CI compared the same 300M-iteration image against the pre-cache artifact (median
  of three runs): 3.166927 s before vs 3.132343 s after (+1.09%, 1.011x); both executable
  preflights and all six benchmark runs succeeded. Both host results are effectively
  near-neutral shared-runner measurements, not demonstrated performance improvements.
* The load hotspot (fixed, below): int-pair load + two 64-bit env stores + 128-bit
  reload = store-forwarding stall (~15-20 cycles).

### 5a1. General-instruction baseline (see xp/bench/README.md)
Near native: integer ALU, imul/div, branches, memory-operand ops, push/pop. Slow: x87 (softfloat), call/ret, rep string ops. Plan in TASKS T13a-c.

### 5a3. DONE (part 1): x87 host fast path (T13a)
Code: `target/i386/tcg/fpu_helper.c` (block "XP fork (T13a)"), `tcg/x86_64/tcg-target-hx87.c.inc`, and `target/i386/tcg/translate.c` (T32 recovery). Independent diagnostic switches: `Y2KBOX_NO_HX87=1` (disable all host-x87 fast paths; legacy `XPQEMU_NO_HX87=1` is honored as an x87-only fallback when `Y2KBOX_NO_HX87` is unset), `Y2KBOX_NO_HX87_JIT=1` (disable only the 30-op JIT trampolines while keeping C-helper host-x87 and SSE2 active), `Y2KBOX_NO_SSE_FAST=1` (disable host-SSE/SSE2 fast path independently), and `Y2KBOX_FP_PATH_STATS=1` (prints `hx87_fast`, `hx87_soft`, `sse_fast`, `sse_soft`, `hx87_jit_enabled`, `hx87_jit_fast` on exit).
* **Idea:** host is x86-64, so its x87 unit has exactly the guest's semantics. Measured: `fldt,fldt,faddp,fstpt` =
  2.6 ns (softfloat ~24 ns), BUT `fnclex` costs ~60 ns on this CPU - never use it per operation.
* **Fast path conditions:** both operands normal finite (exp not 0/0x7fff, integer bit set); guest CW has all
  exceptions masked (`fpuc & 0x3f == 0x3f`); precision field != reserved 01. Otherwise softfloat (unchanged).
  Host CW = guest `fpuc & 0xf00 | 0x3f`, cached per host thread (`fldcw` only when it changes).
* **Flags invariant:** host sticky SW bits are always a subset of the guest's; after each op the host bits are
  OR-ed into the guest SW via `fpu_set_exception`. Anything that clears/loads guest exception flags
  (fclex, fninit, do_fldenv, do_fxrstor, cpu reset, vmstate post_load) calls `x86_hx87_flags_changed()`,
  which bumps a global epoch; each host thread runs `fnclex` lazily when its epoch/owner differs (also covers
  two vCPUs sharing one host thread). If you add a new place that clears guest FPU flags, call it there.
* **Inline asm note:** AT&T `fsub/fdiv` forms with a `%st(i)` DESTINATION are swapped by GNU as; the code uses
  only the `... %st(1), %st` (destination st0) forms, which are unambiguous. Verified by the tests.
* **Accuracy bug found in stock QEMU:** `fld m32/m64` honoured precision control (rounded + inexact flag). Real
  x87 loads are exact; XP/Direct3D runs at 24-bit PC, so upstream gave wrong values. Fixed (`fx_exact_conv*`).
  Other conversions may share this bug (`fild` etc.) - see T13a TODO.
* **Tests:** `xp/bench/x87diff.asm` (+ `x87diff_ops.asm` per-op variant, `x87cmp.sh`): random operands x 12
  precision/rounding modes x 30 ops; compare the same binary with and without `XPQEMU_NO_HX87=1`. Expected
  checksum for TRIALS=20000 is in `xp/bench/x87diff.expected.txt`. Run it after ANY x87 change.
* **Results:** x87add 65.3 -> 21.7 ns, x87div 153.9 -> 33.5 ns per iteration (3.0x / 4.6x).
* **FST m32/m64 store fast path (commit `bb8a17f`):** for normal finite ST0 values,
  native host `fstps` / `fstpl` performs destination-format rounding under the guest RC;
  host exception bits are merged into guest status. Exceptional/non-normal inputs and
  unsupported control-word cases retain the softfloat conversion. Windows CI's randomized
  differential test passed after this change. The dedicated same-binary A/B benchmark uses
  5M non-popping stores per width and five-run medians. First successful Windows result:
  FST m32 2.474809 s softfloat vs 2.383368 s host-x87 (+3.69%, 1.038x); FST m64
  2.508467 s vs 2.359847 s (+5.92%, 1.063x). Both results support retaining the fast path,
  but the constant-ST0/hot-destination microbenchmark does not establish a general x87 or
  application-level speedup.
* **Recovered PR #12 register-preserving JIT trampolines + inline `FNSTCW` + masked `FLDCW` (T32, `perf/recover-hx87-jit-trampolines`):**
  emits 30 shared host-x87 arithmetic trampolines (`m32`×6, `m64`×6, `ST0_STN`×6, `STN_ST0`×6, `STN_ST0_pop`×6) into the TCG prologue
  so x87 TBs call directly without spilling host GPRs/XMMs or ending extended basic blocks. Hardened over closed PR #12 with
  `env->fptags` stack-underflow guards, `fnstsw` `SW.C1` round-up capture (PR #28 `GAP-001`), exact `0x7ffe`/`0x7fe` normal bounds,
  `hx87.cw_valid`-checked masked `FLDCW`, and zero-overhead opt-in `Y2KBOX_FP_PATH_STATS` counters. Deliberately excludes `#PF`-unsafe
  `FSTS`/`FSTL` trampolines, host-libm trig/`FRNDINT`, VMVGA, and QHT/JumpCache/SoftTLB.

### 5a4. P0: Windows TCG scene-transition stalls (T13e)

**Current result (2026-11-22): the main FlatView topology bottleneck has been
identified and substantially reduced.** GART map/unmap transaction commits were
expensive because each commit regenerated shared FlatView memory topology.
Recursive `render_memory_region()` repeatedly inserted ranges into a sorted
array, shifting large portions of that array for millions of insertions.

The ordered-tree renderer in `system/memory.c` is now the unconditional
default. It preserves the recursive priority/overlap traversal, stores ranges
in a GLib `GSequence` while rendering, then flattens once into the normal
FlatView array before the existing simplification and dispatch stages. The
failed batched-array prototype and `Y2KBOX_FLATVIEW_BUILDER` selector were
removed. The legacy renderer remains only as the reference for
`Y2KBOX_FLATVIEW_VERIFY=1`, which compares output before and after
simplification. The owner reports that this equivalence check passed. Keep
verification unset during normal gameplay and performance captures.

Owner's separate performance capture measured 1.713 s of topology generation
across 795 roots, versus 17.965 s in the earlier batched-prototype capture.
GART map commits measured 1.508 s across 138 operations and unmap commits
0.235 s across 159 operations. Maximum `cpu.exec` duration was 85.693 ms,
with no slices above 100 ms, compared with 399.384 ms and 144 such slices in
the earlier capture. These captures were not perfectly controlled A/B runs,
so treat the size of the improvement as strong evidence, not a precise
benchmark ratio. The batched prototype was ineffective: 3.88 million batches
averaged about one range and copied approximately 23.68 billion range entries.

Owner's game validation:
- Joint Operations: previous 1-3 second freezes and accompanying audio
  interruptions were no longer noticeable.
- FIFA 2003: major improvement; occasional roughly one-second hitches remain.
- F1 Challenge '99-'02: scene-transition stalls improved, but crowded starting
  grids still cause sustained slideshow-like performance until other cars
  leave view.

The remaining FIFA hitches and F1 crowded-grid slowdown are separate profiling
targets. Do not assume they share the FlatView cause or attribute them to
TCG, DXVK, SVGA3D, shader compilation, or scheduling without targeted
evidence. The tree's temporary nodes/payloads add allocation and peak-memory
overhead; this was not separately measured.

**Validation still outstanding:** no local build/test was run and Windows/Linux
CI was not checked after promotion. Do not claim CI passed or mark T13e DONE
until the required CI validation is reported. Chronological profiling captures,
instrumentation stages, abandoned prototypes, and commit history are in
`WORKLOG.md`; current task status and resume criteria are in `TASKS.md`.

### 5a2. DONE: `qemu_ld_vec` / `qemu_st_vec` (128-bit guest memory <-> XMM)

New TCG ops (include/tcg/tcg-opc.h) used by `gen_ldo_env_A0`/`gen_sto_env_A0`
(target/i386/tcg/translate.c). Generators: `tcg_gen_qemu_{ld,st}_v128`
(tcg/tcg-op-ldst.c, wrappers in include/tcg/tcg-op-mem.h). Backend
(tcg/x86_64/tcg-target.c.inc): `tgen_qemu_ld_vec/st_vec` emit VMOVDQA (known
16-aligned) or VMOVDQU directly to/from the vector reg; constraints
`C_O1_I1(x,L)` / `C_O0_I2(x,L)`; slow path reuses the i128 helper calls and moves
RAX:RDX <-> xmm (`TCGLabelQemuLdst.is_vec/vec_reg`). Limitations: little-endian
only (asserted); plugin memory callbacks are not emitted for these ops.

**Measured (old binary vs new, same host, min of 2, 200M iters unless noted):**

| image | old | new |
|-------|-----|-----|
| aligned load `movdqa xmm,[m]` | 1.56 s | 0.58 s |
| unaligned load `movdqu` | 1.55 s | 0.64 s |
| `paddd xmm,[m]` | 1.60 s | 0.65 s |
| aligned store | 0.66 s | 0.59 s |
| mixed mem loop (300M) | 6.20 s | 2.82 s |
| register-only loop (300M) | 2.31 s | 2.31 s |

**Tested** with `xp/bench/vectest.asm` (prints OK/FAIL<n> on port 0x402): unaligned
loads/stores across 4 KB page boundaries, aligned ops, misaligned MOVDQA raising
#GP (load and store), memory-operand ALU op vs register form, and loads from VGA
text RAM (MMIO slow path) vs integer loads. Historically passed on the old reference
binary and the new one with `-smp 1` and `-smp 2`; the latter is no longer a supported
product configuration. SeaBIOS still boots. Not yet tested: real XP,
AVX-guest atomicity path (MO_ATOM_IFALIGN), a stress test under MTTCG.


### 5b. Config-driven pruning (done) and how to repeat it

Because there is exactly ONE configuration, the build tells us what is dead:
`ninja -t commands qemu-system-i386` gives the exact compiled C files and
`ninja -t deps` the exact headers. `xp/strip/06-remove-dead-sources.py BUILD_DIR`
deletes unbuilt C files in config-driven dirs only (hw/, target/, qga/, ebpf/,
non-x86 disas) and strips their names from meson.build. **Do not** apply this to
host-dependent backends (ui/, audio/, net/, block/, util/, crypto/, chardev/,
io/): they look dead only because this sandbox lacks host libraries. `default.mak`
now lists the XP device set; switching a family off needs any conflicting Kconfig
`select` lines removed (see git history for the 12 removed). Lesson learned: run the
boot/functional test after pruning - removing `efi-e1000.rom` broke the default NIC.


## 6. Build and environment

(Reference only: CI builds for you - see section 7 for Gemini 4 Neon's model-specific local build and benchmark authorizations.)

    sudo apt install libfdt-dev libslirp-dev nasm pkg-config   # + glib2/pixman dev, python3
    pip install meson ninja tomli
    # subprojects/keycodemapdb: if gitlab.com is blocked, clone
    #   https://github.com/qemu/keycodemapdb at the rev in its .wrap file
    mkdir build && cd build
    ../configure --target-list=i386-softmmu --disable-tools --disable-guest-agent --disable-werror
    ninja qemu-system-i386        # ~10 min on 2 cores
    # qemu-img (needed for qcow2): configure WITHOUT --disable-tools, `ninja qemu-img`

Always do a FRESH configure after changing `meson_options.txt` / `default.mak` defaults
or meson files (old build dirs keep old option values). Strip script `05` is not
idempotent (`git checkout` touched files first).

## 7. Standard Checks & CI Verification (Token-Optimized)

- **Local build policy (model-specific):** Gemini 4 Neon has standing owner
  authorization to run ordinary local QEMU configure/build and relevant standard
  functional checks in its sandbox while validating its own changes. This does
  not extend to Gemini CLI generally, other Gemini models, Claude, Codex, or
  other agents; they must obtain explicit owner authorization before running
  `./configure`, `make`, or `ninja`. Use the established build configuration
  and avoid unnecessary clean/full rebuilds. Gemini 4 Neon also has standing
  owner authorization for relevant, bounded performance benchmarks and
  controlled A/B experiments using established scripts/methodology, including
  `xp/bench/run.sh` and `xp/bench/perf.py`. Preserve comparable before/after
  evidence, avoid needless repetitions or unnecessarily long campaigns, and
  report exact commands, workload, configuration, and results. This separate
  exception applies only to Gemini 4 Neon; all other agents still need explicit
  owner authorization before benchmarking or A/B work.
- **Verification and reporting:** GitHub Actions remains the authoritative
  shared Linux/Windows CI result. Local build/test results are supplementary:
  report the exact configuration, commands, and checks performed, and clearly
  distinguish local results from CI. Never claim CI passed based on a local
  build. Review the complete diff and never knowingly push broken or internally
  inconsistent changes. Before pausing an incomplete task, follow the checkpoint and handoff sequence in section 0 above. Update `HANDOFF.md` only for lasting decisions, constraints, or important current-state facts; keep task status in `TASKS.md`, chronological evidence in `WORKLOG.md`, and the concise recent-session context in `WORKLOAD_ACTIVE_SESSION.md`. If there is no safe checkpoint, leave broken/unverified changes unpushed and state exactly what remains to be recovered or verified.
- **CI pipeline — standard required CI (`.github/workflows/build.yml`):** Linux CI builds the Linux KVM product and
  Windows CI builds the TCG product. Both run boot/CPUID/memory-op and bare-metal TCG architectural checks
  (`vmport_ring3_test.asm`, `vectest.asm`, `shuffletest.asm`, `packunpacktest.asm`, `tcg_arch_test.asm`), the
  established architectural verification suites (`xp/x87verify/run_x87_verify.sh`, `xp/sseverify/run_sse_verify.sh`,
  and `xp/fpuverify/run_fpu_verify.sh`, superseding the legacy `xp/bench/x87cmp.sh` harness retired in PR #18),
  packaging, packaged-layout smoke tests, and the strict required `cpuburn-test` independent CPU verification
  stage (`cpuburn-image`, `cpuburn-linux`, `cpuburn-windows`); they do not run TCG performance benchmarks. The completed T13d SSE2
  and T13a FST A/B measurements are historical results; they are no longer repeated on every
  artifact build. Keep their benchmark sources/scripts for deliberate manual A/B runs when
  evaluating future performance changes.
  The workflow detects changed paths first: when every changed file ends in `.md`, only the
  lightweight `changes` job runs; Linux and Windows build/test jobs are skipped entirely,
  so no binaries or artifacts are produced. Any non-Markdown change and manual
  `workflow_dispatch` run execute the normal Linux and Windows build, functional checks,
  packaging, packaged-layout smoke tests, and artifact uploads. `xp/bench/run.sh` reports raw median
  wall time without subtracting an empty-loop control. It rejects unexpected QEMU exit statuses,
  timeouts, and stderr output. Normal runs upload `y2kbox-linux-x86_64` and
  `y2kbox-windows-x86_64` (`-L pc-bios`).
- **CI & Codacy feedback loop (never poll after pushing):**
  - The `UserPromptSubmit` hook (`scripts/session_status.sh`, registered in `.claude/settings.json`; also runs on
    `SessionStart` after compaction) injects GitHub Actions and Codacy status whenever `HEAD` has an unverified push, and
    exits silently once the HEAD run is `completed` and reported (cache `/tmp/y2kbox_ci_checked_<sha>`).
  - If `conclusion=failure`, inspect only the failed step (the hook prints job/step names and annotations; more detail via
    the run URL or `gh run view <run_id> --log-failed`) and fix the regression before starting new feature work.
  - **After pushing:** commit, push, and **finish your turn immediately**. Do not wait or poll for Actions or Codacy.
- **Secrets:** `CODACY_API_TOKEN` (and optional `GITHUB_TOKEN`) come from the environment only, never from files.
  `.claude/settings.local.json` and `.env*` are git-ignored. Codacy's API is not reachable from the Claude sandbox
  network (allowlist), only from the owner's machine, so the Codacy half of the hook runs there.
- **Manual reference (humans / benchmarking only)** - what the CI checks do:

      ./qemu-system-i386 -accel help                        # only: tcg
      ./qemu-system-i386 -L pc-bios -accel tcg -display none -monitor none -serial none \
        -chardev stdio,id=d -device isa-debugcon,iobase=0x402,chardev=d     # "Found 2 cpu(s)", "Booting from ..."
      nasm -fbin xp/bench/vectest.asm -o vectest.img   # run with isa-debug-exit + debugcon, expect "OK"
      nasm -fbin xp/bench/tcg_arch_test.asm -o tcg_arch_test.img  # PSE-36 #PF, segment-vs-#PF, ring-3 #AC (expect "OK")
      bash xp/x87verify/run_x87_verify.sh build        # x87 Stage 1 HW vs SoftFloat + Stage 2 host-x87 vs SoftFloat
      bash xp/sseverify/run_sse_verify.sh build        # SSE/SSE2 Stage 1 HW vs SoftFloat + Stage 2 host-SSE2 vs SoftFloat
      bash xp/fpuverify/run_fpu_verify.sh build --tier extended  # unified x87/MMX/SSE/SSE2 verification
      xp/bench/perf.py QEMU PCBIOS                     # performance (local build/benchmark execution: Gemini 4 Neon only under standing authorization; every other agent needs explicit owner authorization)

### Independent CPU Verification — `cpuburn-test` (strict required CI)

Y2KBox's verification architecture has three distinct layers:

1. **Standard required CI (`.github/workflows/build.yml`):** Linux and Windows product builds, bare-metal functional and architectural checks (`tcg_arch_test.asm` on Linux TCG, Linux KVM, and Windows TCG), the established `xp/x87verify/`, `xp/sseverify/`, and `xp/fpuverify/` suites, packaging & smoke tests, and the **strict required `cpuburn-test` verification stage** (`cpuburn-image`, `cpuburn-linux`, `cpuburn-windows` promoted from the former non-blocking prototype in PR #27; `.github/workflows/cpuburn-prototype.yml` has been retired). Any `cpuburn-test` failure, fault, unexpected skip, timeout, infrastructure error, KVM unavailability on Linux, missing native `hx87_fast` exercise, or cross-mode divergence fails the required `build` workflow.
2. **Dedicated FPU workflows (`.github/workflows/x87-fpu-verification.yml`, `.github/workflows/sse-sse2-verification.yml`):** remain active and independent alongside `build.yml`.
3. **Physical Northwood verification:** valid only when a real, correctly identified physical Pentium 4 Northwood machine is available and the relevant job actually executes. A skipped or unavailable physical Northwood job is never reported as a pass.

- **Strict CI stage overview (see [`xp/cpuburn/README.md`](../xp/cpuburn/README.md) for full details):**
  - Integrates upstream `solskogen/cpuburn-test` pinned at `e11c7ecb583094b32e9ae7c5c0fbdb01cc44c20b` (`v0.1.0`, MIT) via `xp/cpuburn/` (`UPSTREAM_PIN`, `workloads.json`, `build_cpuburn_image.sh`, `run_cpuburn.py`, `test_run_cpuburn.py`) executed by `build.yml` jobs `cpuburn-image`, `cpuburn-linux`, and `cpuburn-windows`.
  - Builds a reproducible 1.44 MiB accuracy-mode floppy image (`SUITE=accuracy ROUNDS=1 HEAVY_SCALE=1`, no guest OS, no hard disk; verified SHA-256 `b3ea68a72fcb2ffb742d664fad60b51bc4f1fdba6747335e2de571a10ff3330d`), runs `xp/cpuburn/test_run_cpuburn.py` (`12/12` unit tests), and executes **90 curated accuracy workloads** under Y2KBox's fixed Pentium 4 Northwood-class `-cpu xp-p4` contract (1 vCPU) covering integer (`14`), x87 (`34`), MMX (`10`, including SSE1 `mmx_extended`), protected-mode exceptions/priority/restart (`20`), paging/memory (`10`), and CPUID/CR (`2`).
  - Runs `run_cpuburn.py --strict` without `continue-on-error`: captures raw COM1 serial logs, performs a clean QMP shutdown after `DONE`, verifies `Y2KBOX_FP_PATH_STATS`, enforces `PASS` on every requested mode (including Linux `/dev/kvm`), `hx87_fast > 0` in `tcg-combined`, and `0` cross-mode status/checksum divergences. No aggregate pass-percentage threshold is used, and a `SKIP` on any selected workload is never treated as a `PASS` (upstream's unconditionally executed `cpu_model_contract` `SKIP (model_contract_unavailable)` for Family 15 Model 2 is tracked separately as `harness_injected`).
- **QEMU i386 TCG architectural fixes & regression suite (PR #27):** All 4 architectural discrepancies originally exposed by `cpuburn-test` under TCG are fixed in QEMU i386 TCG and covered by the 25-case bare-metal regression test `xp/bench/tcg_arch_test.asm` (run on Linux TCG, Linux KVM, and Windows TCG in `build.yml`):
  1. `pg_pse36_permissions` — `target/i386/tcg/system/excp_helper.c` (`do_fault_rsvd`): include `PG_ERROR_P_MASK` alongside `PG_ERROR_RSVD_MASK` on present reserved-bit `#PF` (`0x0d`/`0x0f`/`0x09`/`0x0b`).
  2. `priority_segment_page` — `target/i386/{cpu.h,cpu.c,helper.c,helper.h,tcg/excp_helper.c,tcg/translate.c}`: enforce protected-mode data/stack/CS/FS/GS segment limit and rights checks (`#GP(0)` / `#SS(0)`) before paging (`#PF`) and `#AC`, using `HF_SEGLIM_MASK` so flat 4 GiB RW segments pay zero translation overhead.
  3. `pm_alignment_check` & `priority_alignment_page` — `target/i386/{cpu.h,cpu.c,helper.c,helper.h,tcg/excp_helper.c,tcg/translate.c,tcg/decode-new.c.inc}`: enforce ring-3 alignment check (`CPL == 3 && CR0.AM && EFLAGS.AC -> #AC(17), err=0`) via `HF_AM_MASK | HF_AC_MASK` after segment checks and before paging, preserving aligned `#PF` and SSE `MO_ALIGN_16` `#GP(0)` semantics.
- **Coverage boundary:** `cpuburn-test` is a complementary required CPU/system verification stage. It does **not** verify SSE/SSE2 floating-point (`xp/sseverify/` remains authoritative) and is **not** a complete x87 transcendental precision certification suite (`xp/x87verify/` and `xp/fpuverify/` remain required).
- **Verified PR #27 strict CI results** (`1b710cd55e`, `build` run `48757874832`, alongside green `x87-fpu-verification` run `48757875123` and `sse-sse2-verification` run `48757874961`):

  | Environment (hosted virtualized x86-64 — NOT physical Northwood) | Mode | Selected workloads (90) | Notes |
  | --- | --- | --- | --- |
  | Linux (`Intel(R) Xeon(R) 6975P-C`, `/dev/kvm`) | `kvm` | `90/90` PASS (`0` FAIL, `0` FAULT, `0` SKIP) | Modern host KVM reference, not physical Northwood (`9.1s`) |
  | Linux (`Intel(R) Xeon(R) 6975P-C`) | `tcg-softfloat` | `90/90` PASS (`0` FAIL, `0` FAULT, `0` SKIP) | `hx87_fast=0`, `hx87_soft=232,469` (`6.4s`) |
  | Linux (`Intel(R) Xeon(R) 6975P-C`) | `tcg-combined` | `90/90` PASS (`0` FAIL, `0` FAULT, `0` SKIP) | `hx87_fast=219,633`, `hx87_soft=12,836`; `0` divergences (`6.4s`) |
  | Windows (`Windows 2025Server`, `AMD64 F26 M2 S1`) | `tcg-softfloat` | `90/90` PASS (`0` FAIL, `0` FAULT, `0` SKIP) | `hx87_fast=0`, `hx87_soft=232,469` (`6.4s`) |
  | Windows (`Windows 2025Server`, `AMD64 F26 M2 S1`) | `tcg-combined` | `90/90` PASS (`0` FAIL, `0` FAULT, `0` SKIP) | `hx87_fast=219,633`, `hx87_soft=12,836`; `0` divergences (`6.2s`) |

- **Host provenance:** All hosted CI runners are virtualized modern x86-64 environments (`is_physical_pentium4_northwood: false`). Neither Linux KVM (`90/90`) nor Linux/Windows TCG is a physical Pentium 4 Northwood hardware reference; no physical Northwood execution was performed.
- **Native x87 fast-path evidence (`FPUPROBE` vs `Y2KBOX_FP_PATH_STATS`):** Guest `FPUPROBE` reports `softfloat (fsin=exact_reduction)` for both `tcg-softfloat` and `tcg-combined` because both produce 80-bit results under TCG; `FPUPROBE` alone cannot distinguish the internal native host-x87 fast path from SoftFloat fallback. QEMU's internal `Y2KBOX_FP_PATH_STATS` counters (bit-identical on Linux and Windows in run `48757874832`) provide the path evidence:

  | Counter | `tcg-softfloat` | `tcg-combined` |
  | --- | ---: | ---: |
  | `hx87_fast` | `0` | `219,633` |
  | `hx87_soft` | `232,469` | `12,836` |
  | `sse_fast` | `0` | `0` |
  | `sse_soft` | `0` | `0` |

  This demonstrates native host-x87 fast-path execution in `tcg-combined` with `0` status/checksum divergences against `tcg-softfloat`, while `sse_fast=0` / `sse_soft=0` confirms `cpuburn-test` does not verify native SSE/SSE2 fast paths.

### SDL runtime packaging (Windows)

The Windows QEMU frontend uses the SDL2 API, but the MSYS2 UCRT64 SDL2
runtime package is SDL2-compat and dynamically loads `SDL3.dll` internally.
This is an indirect SDL3 runtime dependency; it does not mean QEMU uses the
SDL3 frontend or enables optional SDL camera, sensor, or haptic features.

Dependency collection with `ldd` on the QEMU executables alone does not
reliably discover this dynamically loaded DLL. A Windows artifact failed to
launch when `SDL3.dll` was absent. The workflow therefore explicitly installs
the MSYS2 UCRT64 SDL3 runtime package, copies `SDL3.dll` beside the
executables, collects the DLL's own runtime dependencies, and checks that
the DLL is present. **Keep the explicit install/copy/dependency-collection/
presence-check steps** unless the SDL2 runtime implementation changes and a
replacement artifact is verified to launch without them.

**Incident history:** The missing-SDL3 startup failure was first observed
  after commit
  [76b1d734](https://github.com/AhayriSG/Y2KBox/commit/76b1d734b19d2ec185cdb234da9b759436961287),
  which changed VMVGA/TCG synchronization and Windows profiling code.
  Investigation found that this commit did not introduce the SDL3 dependency
  or modify SDL packaging; it exposed an existing packaging gap.
  History: `8ddefeaf` added explicit SDL3 packaging;
`5e21e4e0` corrected the MSYS2 package name to
`mingw-w64-ucrt-x86_64-sdl3`.

### SDL startup and WSI compatibility

- Keep SDL startup limited to the host functionality Y2KBox actually uses.
  Do not make optional camera, sensor, or haptic subsystem initialization a
  prerequisite for launching the emulator. If any optional SDL subsystem is
  ever added, initialize it independently and degrade gracefully when its
  driver is unavailable. **Future compatibility note:** Vita3K issue
  [Vita3K/Vita3K#3818](https://github.com/Vita3K/Vita3K/issues/3818) documents
  an SDL startup failure on some hosts when the camera driver was active; the
  upstream fix allowed startup without camera, sensor, or haptic drivers.
  This is a useful warning when adding optional SDL features, not evidence
  that Y2KBox currently uses those subsystems.
- Current Linux DXVK Native WSI: `hw/display/vmware_vga_dxvk_wsi.c`
  synthesizes a sealed-memfd ELF ABI shim for DXVK's SDL WSI integration.
  Its SDL3 variant is selected when QEMU's SDL2 is already loaded (or by
  `DXVK_WSI_DRIVER=SDL3`) and exposes a small fixed display/window/Vulkan
  surface ABI. The shim's `SDL_InitSubSystem` succeeds as a no-op and
  `SDL_QuitSubSystem` is a no-op; it does not initialize camera, audio,
  sensor, or haptic devices. On Windows the DXVK WSI uses a hidden Win32
  `HWND`, not this Linux SDL shim.
- The Windows SDL2-compat runtime dependency and Linux DXVK WSI shim are
  separate mechanisms. Commit `76b1d734` changed VMVGA/TCG synchronization
  and Windows profiling; it did not introduce the SDL3 runtime path. The
  missing-SDL3 packaging incident and its commit history are documented above
  under **SDL runtime packaging (Windows)**.


## 8. 3D research notes

### 8a. PRIMARY: qemu-vmvga (VMware SVGA II / SVGA3D)  - evaluation 2026-11-14 (read from the repo)
* Repo https://github.com/qemus/qemu-vmvga : a 44-file **overlay** for a QEMU tree (`hw/display/vmware_vga.c`,
  `vmware_vga_3d*.c`, `vmware_vga_vgpu9/10/11.c`, `vmware_vga_dxvk*.c`, `vmware_vga_gmr.c`,
  `hw/display/include/svga*.h` (public VMware SVGA3D headers), `hw/i386/vmport.c`). Prebuilt binary is based on
  QEMU 11.1.1 (our base is 11.1.90, so the overlay should apply with modest adaptation). License:
  GPL-2.0-or-later (compatible). Derived from QEMU's own `vmware_vga.c` (Zaborowski) plus later work
  (Christopher Eric Lentocha).
* Provides the full legacy 2D FIFO command set and SVGA3D (D3D9-level vgpu9; vgpu10/11 for newer guests);
  3D is rendered via DXVK -> Vulkan. README host requirements: Vulkan-capable GPU + `dxvk-native`.
  Usage: `-device vmvga` and `-machine ...,vmport=on` (VMware backdoor port).
* **XP is explicitly supported:** README table: Windows XP / Server 2003 -> SVGA driver 12.01.08 from VMware
  Tools 10.0.12 (`https://packages.vmware.com/tools/frozen/windows/winPreVista.iso`; also Win2000 11.09.01).
  Other rows (Vista 8.16.01, 7/8 8.17.03, 10/11 9.17.11, 95/98/ME 10.7.0) are not our concern.
* **TCG Ring-3 backdoor exemption (T09 integration implemented):** `gen_check_io` -> `HELPER(check_io)`
  (`target/i386/tcg/system/seg_helper.c`) now exempts `0x5658` and `0x5659` (`size <= 4`) when
  `vmport_tcg_backdoor_enabled` is true (`hw/i386/vmport.c`). Verified on CI via `xp/bench/vmport_ring3_test.asm`
  (CPL=3, IOPL=0, 0xFF TSS IOPB: allows `0x5658`/`0x5659`, traps `#GP` on `0x565A`). This completes the T09 integration/CI scope; real XP driver and application acceptance is recorded separately in the owner-run manual checklist in TASKS.md.
* **Host-side 3D backends (T10 integration implemented):**
  * **Linux:** `hw/display/vmware_vga_dxvk_wsi.c` synthesizes a sealed-memfd `libSDL2-2.0.so.0` WSI shim (`"SDL2"`),
    or `libSDL3.so.0` (`"SDL3"`) implementing the 21 `wsi_platform_sdl3_funcs.h` symbols if `--enable-sdl` already
    loaded SDL2 (`RTLD_NOLOAD`). `vmware_vga_dxvk.c` searches `<exec_dir>/`, `<exec_dir>/lib/`, then system paths,
    pre-loading `libdxvk_dxgi.so.0` (`RTLD_GLOBAL`). CI ships `dxvk-native` 3.1.1 `.so.0` libs into `dist/` and runs
    a headless smoke check with `Y2KBOX_3D_HEADLESS=1` + `lvp_icd.x86_64.json` (lavapipe).
  * **Windows (`CONFIG_WIN32`):** `vmware_vga_dxvk_wsi.c` creates a hidden `WS_POPUP | WS_DISABLED` `"STATIC"`
    `HWND` (`"Win32"`), and `vmware_vga_dxvk.c` loads `"d3d9.dll"` / `"d3d11.dll"` via `LoadLibraryA` with
    `D3D_DRIVER_TYPE_WARP` fallback on D3D11 (working with inbox Windows Direct3D or optional DXVK Windows DLLs
    placed beside `y2kbox.exe`).
  * **Headless benchmark safety:** `vmsvga3d_renderer_realize()` skips 3D backend init when `-display none` is
    active (`display_backend_active == false`) unless Y2KBox diagnostics (`-y2kboxdebugmode simple|on`) or `Y2KBOX_3D_HEADLESS` is set.
* Risks: single small upstream; D3D9 is the ceiling for the XP driver (no DX10+); D3D8 and DirectDraw/D3D7
  coverage unknown (owner-run validation: try `d3d8to9` and a ddraw wrapper in the guest); performance of the device thread
  under TCG; Vulkan requirement. Benefits: vmmouse/absolute pointer comes with the VMware stack.


### 8b. ALTERNATIVE (frozen, task T16): VBoxVGA 5.2.x
* 86Box PR #6183 ("Add Initial Support for VBoxVGA Emulation") extends the Bochs
  VBE device; it is early/stalled, shows no 3D, XP BSODs without one register; it
  reports Guest Additions < 4.0.0 only (3.2.28 best) because of 86Box's missing
  SSE (not a VBoxVGA limit - QEMU TCG has SSE2).
* **Licensing:** VirtualBox **7.x is GPL-3.0-only - do not copy** into this
  GPLv2 tree. The **5.2.x / 6.1.x** headers checked (DevVGA.cpp, DevVGA_VBVA.cpp,
  VMMDev.cpp, crservice.cpp) say **GPL version 2** (plus MIT for the Bellard VGA
  core). Audit every file's header before porting; not legal advice.
* Official mirror https://github.com/VirtualBox/virtualbox has tags v5.2.2, v6.0.x,
  v6.1.x, v7.x. **The Chromium-based 3D host service (`HostServices/SharedOpenGL`,
  `GuestHost/OpenGL`) exists in v5.2.2 but not in v6.1.4**. XPDM display driver is
  in `src/VBox/Additions/WINNT/Graphics/Video/{disp,mp}/xpdm`; it is 2D/VBVA/VHWA;
  3D goes through the Chromium path (HGCM via VMMDev, PCI 80ee:cafe).
  Use sparse + blobless clone (`git clone --filter=blob:none --no-checkout
  --depth 1 --branch v5.2.2 ...`; never `git grep` on a blobless clone - it
  downloads everything and times out).
* Needed pieces: VBoxVGA (VBE dispi + HGSMI + VBVA, see `DevVGA_VBVA.cpp`, `HGSMI/`),
  VMMDev + HGCM, GL stream receiver/replay (crserver). Open questions: Direct3D for
  XP guests (vs OpenGL only), which GA version to target (plan: 5.2.x, with 3.2.28
  as the bring-up baseline).



### 8c. Owner's Gemini conversation (summarised; NOT verified, some claims are outdated or wrong)
The owner shared a conversation arguing VBoxVGA is "the" XP 3D option and that qemu-vmvga would need
reverse-engineering. Checked against the repo: qemu-vmvga already implements SVGA3D (so that part is
wrong), and it lists an XP driver. Useful, plausible points kept: with either approach the guest driver is a
fixed protocol client, so the host side (renderer, display resize, batching) can be modernised without
touching guest binaries, but the binary protocol must be matched exactly; VirtualBox 6.1 removed the legacy
VBoxVGA 3D path, tying that route to Guest Additions <= 5.2.x. Claims about XP D3D8/9 via the Chromium
bridge were not verified. Treat that conversation as opinion, this section as evidence.

### 8d. Windows XP guest OpenGL diagnostic result (owner-run, 2026-11-24)

The owner tested COD1 with `+set r_allowSoftwareGL 1` and inspected the guest with GLview's OpenGL and Extensions tabs. The active implementation is **Microsoft / GDI Generic / OpenGL 1.1.0**. It exposes only three extensions: `GL_EXT_bgra`, `GL_EXT_paletted_texture`, and `GL_WIN_swap_hint`. This is Microsoft's generic software OpenGL implementation, not a VMware OpenGL ICD and not evidence that guest OpenGL calls are reaching Y2KBox's accelerated SVGA3D path.

COD1's software-allowed path successfully selected a generic pixel format, created a WGL context, and made it current, then shut down with its missing-video-card-features fatal error. The failure is therefore past pixel-format selection and WGL context creation; the exposed GL implementation lacks functionality COD1 requires. This does not identify a defect in the host SVGA3D renderer because the guest is not currently exposing an accelerated OpenGL implementation.

**GLview-reported details** (owner transcription; pixel-format tab was not captured):

- Extension-check groups: OpenGL 1.1 group 0/2 (`GL_EXT_vertex_array`, `GL_EXT_texture_object`; transcribed as `GL_EX_texture_object` by the owner); 1.2 group 1/11 (only `GL_EXT_bgra` supported; unsupported: `GL_EXT_texture3d`, `GL_EXT_packed_pixels`, `GL_EXT_rescale_normal`, `GL_EXT_separate_specular_color`, `GL_EXT_texture_edge_clamp`, `GL_SGIS_texture_lod`, `GL_EXT_draw_range_elements`, `GL_EXT_blend_color`, `GL_EXT_blend_subtract`, `GL_EXT_blend_minmax`); 1.4 group 1/15 (only `GL_WIN_swap_hint` supported); 1.3, 1.5, 2.0, and 2.1 groups all 0 supported. These are the viewer's extension checks, not a formal conformance certification.
- Limits: maximum viewport 16384x16384; maximum texture size 1024x1024; auxiliary buffers 0; sub-pixel bits 3; attribute stack 16; model-view stack 32; name stack 128; projection and texture stacks 10 each; six clip planes; eight light sources; display-list nesting 64; pixel-map table 65536; evaluator order 30.
- Line width and point size ranges are both 0.5–10.0 with 0.125 granularity. Texture environment modes: `GL_EYE_LINEAR`, `GL_SPHERE_MAP`; texture-environment combine modes: `GL_MODULATE`, `GL_DECAL`, `GL_BLEND`, `GL_REPLACE`.

**Follow-up WGL/pixel-format probe (owner-run, 2026-12-21):**

The owner supplied the complete output from the prebuilt `xp/tools/glprobe.exe`. This test was run **after Y2KBox Guest Tools had been installed in the Windows XP guest and after selecting NVIDIA GeForce 6800 GT (10DE:0045) as the GPU Compatibility Identity**. The selection changes the guest-visible compatibility identity; it does not replace the VMware SVGA II virtual display/driver stack or emulate a physical GeForce card.

Key findings from `glprobe.txt`:

- Windows reported **36 pixel formats**, and every enumerated format carried `PFD_GENERIC_FORMAT`. The probe found no non-generic pixel format.
- Reproducing id Tech 3 / COD1's `GLW_ChoosePFD` selection logic with generic software OpenGL disallowed produced **no eligible pixel format**. With generic software OpenGL allowed, the logic selected **PFD 3**.
- The separate Windows `ChoosePixelFormat` call also selected **PFD 3**. This is not evidence of hardware acceleration; PFD 3 is a generic software format.
- The successful WGL context checks reported **Microsoft Corporation / GDI Generic / OpenGL 1.1.0**. The probe recorded successful context creation for tested formats, while formats 13–36 failed at `SetPixelFormat` on their fresh hidden test windows/DCs; do not interpret the context-test count as 36 usable formats.
- The result is consistent with the earlier GLview observation in this section: the tested guest exposes Microsoft's generic software OpenGL implementation, not an active accelerated VMware OpenGL ICD. It does not show that COD1's required OpenGL functionality is available through SVGA3D.

This is a useful controlled observation because it was taken with Guest Tools installed and the GeForce 6800 GT compatibility identity selected. It **does not** establish that the identity selection caused the generic result, nor does it prove that every possible VMware ICD or application-local OpenGL route is impossible. Keep the distinction between guest-visible GPU identity, the active VMware SVGA II driver stack, and the actual WGL/OpenGL implementation.

**Next step:** investigate why the XP VMware Tools/SVGA driver stack loads GDI Generic rather than a VMware OpenGL ICD, including driver installation and ICD registration. Do not require the owner to install Visual Studio or compile the optional `xp/tools/glprobe.c` utility in the guest. GPU Caps Viewer is optional corroboration; the GLview test need not be repeated. A Mesa Windows software renderer, if tried, must remain app-local and be treated as a software fallback, not as proof of SVGA3D acceleration.


### 8e. VMware's documented XP OpenGL limitation and software fallback research (2026-11-24)

The owner's GLview result (section 8d) is consistent with VMware's documented product behavior, not evidence of an incomplete VMware Tools installation:

- VMware Workstation Player 15 User's Manual, **Using Accelerated 3D Graphics**, states that DirectX 9 accelerated graphics apply to Windows XP, Vista, and 7 guests, while **OpenGL applications run in software-emulation mode**: https://sw5-prod-media-files.s3.eu-central-1.amazonaws.com/media/pdf/3d/31/4a/workstation-player-15-windows-user-guide.pdf
- VMware Workstation 6 User's Manual documents the same limitation for its experimental 3D support for Windows 2000/XP guests: OpenGL applications run in software emulation mode: https://ist.mit.edu/sites/default/files/migration/products/vmware/ws6-manual.pdf
- Broadcom's legacy-guest support article confirms VMware Tools 10.0.12 is the final Tools release supporting Windows 2000, XP, and Server 2003: https://knowledge.broadcom.com/external/article/316388

Taken together with the owner's Microsoft / GDI Generic / OpenGL 1.1.0 report, this strongly indicates the expected XP OpenGL path is Microsoft's generic software implementation, not a missing VMware ICD. The Workstation Player manual is product-level evidence; it does not document every internal detail of the exact VMware Tools 10.0.12 package. Nonetheless, **do not ask the owner to reinstall VMware Tools, hunt for `vm3dgl.dll`, or repeat GLview absent new contradictory evidence.** The supported XP configuration provides DirectX 9 acceleration but not accelerated VMware OpenGL.

**Potential software-only diagnostic:** [WINVBE](https://github.com/ages2001/WINVBE) v1.3 documents Windows XP support and an OpenGL 2.1 / GLSL 1.20 ICD (`WVBGL32.DLL`) built around Mesa 7.8.2. Its README says the ICD replaces the GDI Generic 1.1 implementation and supports programs that require multitexturing or shaders. However, WINVBE is a complete alternate VBE display-driver stack, not an app-local ICD DLL that can simply be dropped into the VMware driver installation. Its documented NT install replaces the active display driver; its known limitations explicitly say Direct3D and OpenGL run on the CPU and that there is no hardware 2D/3D acceleration. It could be evaluated only in a disposable VM snapshot as a software-OpenGL compatibility experiment; it is not a solution for Y2KBox's SVGA3D acceleration goal and may displace the existing VMware D3D9 path. WINVBE's overall license is GPL-3.0, while its embedded Mesa 7.8.2 code is MIT; do not reuse WINVBE code in this GPL-2.0-only project without a separate licensing review.

**Updated architectural conclusion:** the host SVGA3D implementation cannot make OpenGL appear inside XP by itself. A Windows XP-compatible guest-side OpenGL ICD is required to translate WGL/OpenGL calls into the SVGA3D protocol. Mesa's current `vmwgfx`/Gallium SVGA driver is Linux-specific and remains a reference for command translation and semantics, not a drop-in XP ICD. T25 should focus on the feasibility and scope of that guest ICD plus the host SVGA3D state/command coverage it requires.

## 8f. Windows XP ICD discovery constraint and non-replacing D3D9 route (2026-11-24)

The earlier proposal of a conventional XP OpenGL ICD that can simply be registered alongside the VMware display driver was too optimistic. Windows XP's ICD discovery path requires cooperation from the active display driver:

- WINVBE's maintainer documents that Windows NT 3.5 through XP's OPENGL32 runtime asks the active display driver for an ICD through the OPENGL_GETINFO escape. The driver identifies itself, and the INF registers the ICD DLL under OpenGLDrivers. The README also distinguishes the later pixel-format model: Windows 2000 and later ask the ICD for pixel formats. See https://github.com/ages2001/WINVBE (sections "OpenGL ICD" and "Windows NT").
- ReactOS's OpenGL loader provides corroborating implementation detail: it first asks GDI whether the driver supports OPENGL_GETINFO via QUERYESCSUPPORT, then queries the driver for the ICD name/version using ExtEscape before it reads the OpenGLDrivers registry entry and loads the DLL: https://github.com/reactos/reactos/blob/master/dll/opengl/opengl32/icdload.c. ReactOS is corroboration, not a substitute for Microsoft's XP source.
- Therefore adding an ICD registry key or DLL alone is not enough on XP. A standard ICD can coexist with the VMware display driver only if that driver already implements and advertises the required escape. The owner's current GDI Generic result and VMware's documented XP software-emulation behavior show no active VMware ICD. No evidence currently establishes that VMware Tools 10.0.12's XP display driver supports OPENGL_GETINFO. Do not assume a registry-only installation can activate a third-party ICD, and do not modify or replace the VMware display driver to force this route.

**Owner-observed VMware OpenGL driver installation details (Windows XP guest):**

- Installing the VMware SVGA II guest display driver places `vmwogl32.dll` in `%SystemRoot%\\System32`.
- The registry path `HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\OpenGLDrivers` contains a subkey named `vmx_fb`; its `Dll` value is a `REG_SZ` pointing to `vmwogl32` (the installed `vmwogl32.dll`).
- The observed `vmwogl32.dll` file version is `2.6.3.0`, and its file description is `VMware SVGA II OpenGL Driver`.

This is concrete evidence that the VMware XP guest-driver package includes and registers an OpenGL driver DLL. It does **not**, by itself, establish that the VMware display driver successfully advertises or services the XP `OPENGL_GETINFO` escape, that Windows XP's OpenGL loader selects this DLL for applications, or that the driver provides accelerated OpenGL in Y2KBox. Those runtime/driver-interface questions remain separate and require direct validation. Preserve the distinction between an installed/registered DLL and a proven working OpenGL ICD path.

**The only plausible route that preserves the VMware display driver is an application-loaded OpenGL implementation rather than a conventional system ICD:**

- Mesa's Windows llvmpipe documentation describes placing a replacement opengl32.dll and its WGL/Gallium DLL beside an application. This demonstrates an app-local deployment pattern that bypasses the normal system ICD selection, but the documented llvmpipe renderer is CPU software only: https://docs.mesa3d.org/drivers/llvmpipe.html. This is not proof that the same deployment works unchanged on XP; XP DLL loading and redirection still need verification.
- The original Quake III Windows renderer accepts a separately loaded OpenGL DLL through its r_glDriver setting. It classifies a DLL whose name does not contain "opengl32" as a standalone driver, and its standalone path uses the driver's qwglSwapBuffers entry point rather than GDI's SwapBuffers: https://github.com/id-Software/Quake-III-Arena/blob/master/code/win32/win_glimp.c. COD1 is id Tech 3-derived, but its exact executable/renderer fork must be checked before relying on the same cvar, loader, and swap behavior. This is a promising COD1-specific way to load a custom DLL without replacing the Windows display driver; it is not a generic solution for every game.
- A custom standalone DLL could use the existing Direct3D 9 runtime as its transport. Microsoft documents that Direct3D 9 operates on the Windows XP display driver model (XPDM): https://learn.microsoft.com/en-us/windows/win32/direct3d9/xpdm-vs-wddm. VMware Workstation Player 15 documents accelerated DirectX 9 for XP guests while OpenGL applications run in software emulation mode: https://sw5-prod-media-files.s3.eu-central-1.amazonaws.com/media/pdf/3d/31/4a/workstation-player-15-windows-user-guide.pdf. Thus a GL-to-D3D9 layer could potentially reuse the existing VMware D3D9 guest driver and Y2KBox's existing SVGA3D D3D9 path, avoiding a second raw SVGA command-submission mechanism.
- Candidate front end: GL4ES translates much of desktop OpenGL 1.5 / 2.1 to GLES 1.1 / 2.0 and its project history records Windows platform support, but it is not a ready-made WGL standalone driver: https://github.com/ptitSeb/gl4es and https://github.com/ptitSeb/gl4es/blob/master/CHANGELOG.md. Candidate GLES2 backend: historical ANGLE releases provided a Direct3D 9 renderer, but ANGLE's D3D9 backend has since been removed (2026 removal: https://chromium.googlesource.com/angle/angle/%2B/c1f9769be2c257fb0edcd7f735d6dd9be6d01d99), and Qt's Windows guidance warns that ANGLE is not fully reliable on Windows XP: https://wiki.qt.io/Qt_5_on_Windows_ANGLE_and_OpenGL. The GL4ES + old ANGLE combination is therefore an investigation lead, not a known-good or drop-in stack. WGL lifecycle, pixel-format behavior, window integration, extension coverage, XP toolchain compatibility, and licensing/version pinning remain to be verified.

**Decision gate:** do not begin a full ICD or renderer implementation. First prove only that COD1 can load a separate standalone DLL and that this DLL can create and present a Direct3D 9 HAL device through the existing VMware XP driver. If either fails, stop. If both pass, build the smallest GL/WGL compatibility slice needed to test COD1's reported requirements before considering broader OpenGL 1.1–2.1 coverage. No VMware driver replacement, WINVBE installation, guest modification, emulator source change, build, or guest test was performed in this investigation.

## 8g. T25 paused pending independent OpenGL feasibility reassessment (2026-11-24)

The current OpenGL investigation has reached a low-confidence feasibility point. **T25 is paused; no implementation work is authorized.** The goal remains OpenGL 1.1 baseline / OpenGL 2.1 maximum while preserving the existing VMware XP display-driver and D3D9 path, but the available research does not establish a viable accelerated OpenGL architecture.

The previous section's standalone-DLL route is only one possible lead. It must not be treated as the answer, the only possible architecture, or an instruction for the next contributor to continue that specific design. A guest-side application-local wrapper DLL could potentially bypass the conventional XP ICD discovery path, but neither its compatibility with COD1's exact renderer nor an accelerated D3D9-backed implementation has been demonstrated. GL4ES plus historical ANGLE D3D9 is likewise speculative. A future reviewer may reject these ideas entirely and propose a better route.

**Request for the next independent reviewer:**

- Reassess the problem from first principles. Verify the XP graphics-driver and WGL constraints, the exact COD1 renderer behavior where relevant, and the existing VMware D3D9 acceleration path.
- Explore alternative architectures, including but not limited to application-local wrappers, translation layers, and other guest-side approaches that preserve the VMware display driver. Do not assume the current candidates are exhaustive.
- Separate proven facts, product/documentation constraints, unverified hypotheses, and practical unknowns. Evaluate Windows XP compatibility, required APIs/toolchains, application coverage, performance prospects, maintenance burden, and licensing.
- Deliver a concise architecture proposal with evidence, feasibility/risk assessment, and the smallest decisive validation experiment. Explain why rejected alternatives fail.
- Do not write implementation code, modify the guest, install or replace display drivers, change the host renderer, or run builds/tests as part of the reassessment unless the owner separately authorizes a specific experiment.

The owner asked for a fresh independent assessment, not an automatic handoff to a named agent. No other agent has been assigned by this update. The project documentation should make it easy for a future contributor or model to take up the question without inheriting the current hypothesis as a requirement.

## 8h. QindieGL application-local wrapper lead and COD1 result (2026-11-24)

[QindieGL](https://github.com/crystice-softworks/QindieGL) is an application-local
OpenGL wrapper that translates to Microsoft Direct3D 9.0c. Its source is a useful
concrete reference for the standalone `opengl32.dll` architecture, but it is an
older, limited OpenGL implementation (up to OpenGL 1.4) and is not established as
a supported COD1 configuration. Its repository is GPL-3.0; do not copy or adapt
its code into Y2KBox without an explicit license-compatibility review, because
Y2KBox is GPL-2.0.

**Owner-run COD1 test in Y2KBox (2026-11-24):** the owner imported QindieGL's
registry settings, placed its Win32 `opengl32.dll` beside the COD1 executable,
and tried both safe-mode and normal launch shortcuts. Both silently exited to
the desktop. The QindieGL log showed Direct3D initialization, adapter-mode and
format enumeration, accepted depth/texture formats, and then:

```text
wglCreatecontext: creating pure device with hardware vertex processing
WARNING: wglGetProcaAddress: queried unknown proc 'wglGetExtensionsStringExT' (stub = 0xBAD00001)
```

The log's procedure-name spelling/capitalization may itself be a formatting
artifact; the relevant WGL procedure is `wglGetExtensionsStringEXT`. Do not
overstate this log as proof that a D3D9 device was successfully created or that
a frame was presented. It shows the wrapper reached context-creation setup and
then returned a stub for an unrecognized WGL procedure.

**Source-level cause:** QindieGL's `code/d3d_extension.cpp` implements
`wglGetExtensionsStringARB(HDC)` and registers that ARB entry point in its
`glext_EntryPoints` table. It does not implement or register
`wglGetExtensionsStringEXT(void)`, and its generated WGL extension strings
advertise `WGL_ARB_extensions_string` and `WGL_EXT_swap_control`, but not
`WGL_EXT_extensions_string`. Its `wglGetProcAddress` wrapper logs unknown
names and returns a synthetic stub address. The owner's addition of a
`WGL_EXT_extensions_string` registry flag did not alter the warning or launch
result. A registry value cannot create a missing function implementation or
entry-point mapping.

**Historical COD1 experiment:** a [DxWnd discussion](https://sourceforge.net/p/dxwnd/discussion/general/thread/307b85b604/)
records the same missing-`wglGetExtensionsStringEXT` warning. A participant
produced an experimental QindieGL rebuild with a minimal EXT entry point; the
tester reported that COD1 then started, but in-game graphics were substantially
corrupted, especially the skybox. Treat this only as evidence that the missing
entry point can block startup. It is not a validated fix, and getting past
startup did not produce correct rendering.

**Research implications and limits:**

- Inspect the historical experimental patch and compare its implementation
  with the EXT function's semantics before considering any change. The EXT
  function has no HDC parameter and is not automatically interchangeable with
  the ARB function's HDC-taking signature; context/DC handling and extension
  advertisement need deliberate review.
- The next useful research step, if T25 is later reopened, is to inspect the
  historical patch and QindieGL's current lifecycle/extension handling, then
  determine whether a narrowly scoped isolated experiment is justified. Do not
  assume the minimal stub is sufficient or that it addresses the reported
  rendering corruption.
- Keep startup, context creation, successful D3D9 device creation, frame
  presentation, and correct in-game rendering as separate validation gates.
- This discovery does not change T25's PAUSED status or authorize a patch,
  build, guest modification, or test. It is a concrete lead for the independent
  reassessment, not a reason to resume implementation automatically.


## 8i. TitaniumGL application-local OpenGL test and COD1 result (2026-11-24)

[TitaniumGL project page](https://titaniumgl.uni.hu/keret.cgi?/index.html)
describes an OpenGL implementation/wrapper that uses Direct3D 9 on Windows.
The owner tested its Win32 `opengl32.dll` as an application-local DLL beside
Call of Duty 1 (COD1) in the Windows XP guest.

**Owner-observed COD1 log and behavior (2026-11-24):**

```text
pixelformat 1 selected
getting DC: succeeded
creating GL context: succeeded
making context: succeeded
0 PFDs found
MCD acceleration found
calling library system32\opengl32.dll succeeded

GLVERSION 1.4
GL RENDERER VMware SVGA II/119MB VRAM
[large GL_EXT / GL_ARB / WGL_ARB / WGL_EXT / GL_OES / GL_SGIS extension list]
...
RE_SHUTDOWN (1)
```

The owner reports that COD1 still displayed its missing-video-card-features
error after the extension list and shut down the renderer. The complete extension
list and exact per-extension capability values were not saved. The owner also
tested TitaniumGL's software-renderer mode and observed the same broad result
as with hardware acceleration; changing that mode did not get COD1 past its
graphics-card rejection.

**What this establishes, and what it does not:**

- The application-local DLL is being loaded by COD1, and the game successfully
  acquired a DC, created a GL context, and made it current.
- COD1 saw OpenGL 1.4 and a renderer string identifying VMware SVGA II with
  119 MB VRAM, along with a much larger advertised extension set than the
  native XP GDI Generic OpenGL 1.1 path.
- The log's `0 PFDs found` line is notable, but it is not yet established as
  the cause of failure: the same log subsequently reports successful context
  creation and making the context current. Do not infer what TitaniumGL means
  by this counter without source or additional diagnostics.
- Advertised extensions do not prove that every associated function is
  implemented correctly or that all limits/formats satisfy COD1's checks.
  Context creation is not equivalent to successful renderer initialization,
  frame presentation, or correct in-game rendering.
- The owner reports the same COD1 rejection in both TitaniumGL hardware and
  software rendering modes. This weakens the hypothesis that the failure is
  caused solely by the selected rendering mode, but does not identify the
  failing capability check.
- The log line about calling `system32\\opengl32.dll` succeeded is recorded
  as reported; its exact loader/forwarding semantics have not been established.

**Research limits and next steps if T25 is reopened:**

- Obtain the exact TitaniumGL build/version and inspect its XP requirements,
  source availability, provenance, and license before considering further use.
  The project page and the owner's successful DLL/context test do not by
  themselves establish that every current release supports XP.
- Capture the complete TitaniumGL log and COD1's exact fatal/console output,
  especially the capability checks immediately preceding `RE_SHUTDOWN (1)`.
  The owner was tired and did not capture the full extension list; do not ask
  for it again unless a later test makes it necessary.
- Investigate the `0 PFDs found` message and COD1's actual feature-check logic
  rather than guessing from the advertised extension names. Compare required
  extensions, function pointers, texture limits/formats, and other queried
  capabilities against what TitaniumGL really implements.
- Keep TitaniumGL and QindieGL as separate experimental leads. QindieGL's
  missing `wglGetExtensionsStringEXT` and historical startup-with-corruption
  report are documented in section 8h; those findings do not explain
  TitaniumGL's different observed failure.
- This test does not change T25's PAUSED status and does not authorize a
  prototype, guest modification, driver replacement, source change, build, or
  additional test. It is evidence for the independent reassessment only.

## 9. References and resources for development

QEMU-based x86 emulation
* QEMU upstream: https://github.com/qemu/QEMU (TCG: `tcg/`, `target/i386/tcg/`,
  `accel/tcg/`; the new x86 decoder is `target/i386/tcg/decode-new.c.inc`).
* xemu (original Xbox, Pentium III class CPU + NV2A GPU emulation, QEMU based):
  https://github.com/xemu-project/xemu - reference for a trimmed single-purpose
  QEMU fork, a PIII-era CPU model, and host-GL-backed guest GPU emulation.
  Specific TCG research candidates (all were OPEN proposals when reviewed on
  2026-11-21; do not describe them as merged or proven fixes):
  - #3028, https://github.com/xemu-project/xemu/pull/3028 - xemu-specific fix for
    broad whole-page TB invalidation when the store executes from the current TB's
    page. Y2KBox's QEMU 11.1.90 SoftMMU path already performs precise TB/range
    overlap checks in `tb_invalidate_phys_page_range__locked()`; do not port this
    change without first finding a different broad-invalidation path in our tree.
  - #3140, https://github.com/xemu-project/xemu/pull/3140 - skip MMU indexes with
    no populated entries during `tlb_reset_dirty()`. Y2KBox already sets the
    `cpu->neg.tlb.c.dirty` bit on TLB population but still scans every mode in
    `tlb_reset_dirty()`; measure call frequency/duration before adapting.
  - #3141, https://github.com/xemu-project/xemu/pull/3141 - avoid generic indirect
    CPU-operation dispatch and `curr_cflags()` work in `helper_lookup_tb_ptr()` for
    xemu's single x86 CPU target. Potential steady-state indirect-branch optimization;
    maintainer requested profiling evidence. Any adaptation must preserve Y2KBox's
    target selection and debug/single-step flag behavior.
  These are narrow optimizations from a different Xbox/UMA workload. Compare the
  exact patches with this QEMU 11.1.90 source and profile before adapting them.

  Additional Xemu-Symphony fork commit references (reviewed 2026-12-03;
  these are commits in the Symphony fork, not confirmation of upstream xemu
  acceptance):
  - `e52132eb71`, [Preserve x87 load precision](https://github.com/Synkronicity/Xemu-Symphony/commit/e52132eb7100504fd173df6539c6c95c76816830)
    - Corrects x87 precision-control handling: precision control applies to
      arithmetic results, not FLD loads. The original hard-FPU register-cache
      and SoftFloat load paths could prematurely round FLD m64 values when
      single precision was selected. Includes a regression test covering an
      exact double load and single-precision arithmetic. The commit identifies
      xemu issue #2883 as the issue it fixes.
    - Y2KBox already has its own exact float32/float64-to-floatx80 load paths
      (`fx_exact_conv32()`, `fx_exact_conv64()`, `fx_ld32_noz()`, and
      `fx_ld64_noz()`) and a native host-x87 arithmetic fast path. Do not
      port the patch wholesale. Use its regression test as a reference for
      independently validating exact loads and precision-controlled arithmetic.
  - `5a6b9db1a9`, [Stub RDPMC to return zero when performance counters are unavailable](https://github.com/Synkronicity/Xemu-Symphony/commit/5a6b9db1a975e412be7e6eabd1bffb626c7ceda7)
    - Returns EDX:EAX = 0 rather than raising #UD when performance-monitoring
      counters are not emulated, while preserving the CPL/CR4.PCE #GP check.
      The change addresses software that reads Pentium III performance
      counters and otherwise faults under emulation.
    - Potential x86 guest-compatibility reference, not an automatic
      optimization. Investigate actual XP game/software requirements and
      guest-visible compatibility implications before considering it.
  - `385706396e`, [NV2A lock-free fast path for GPU fence polling](https://github.com/Synkronicity/Xemu-Symphony/commit/385706396eaa31a53957a25a4869cf7aed95ebd0)
    - Avoids taking the NV2A PGRAPH lock for repeated reads of the Xbox GPU
      fence register, using an atomic snapshot and memory barriers to coordinate
      with the fence writer. This is specific to NV2A MMIO and its FIFO/PGRAPH
      threading model; it is not directly applicable to Y2KBox's VMware SVGA
      device.
  - `8f7b43699d`, [Upload S3TC textures without CPU decompression](https://github.com/Synkronicity/Xemu-Symphony/commit/8f7b43699d4a3c1b6ea9954d573d11b672baa3cc)
    - Uploads DXT/S3TC blocks directly through the NV2A OpenGL renderer's
      compressed-texture API when the host supports the required extension
      and the texture does not need cubemap border fixup. This is specific to
      xemu's NV2A/OpenGL renderer, not a direct match for Y2KBox's VMware
      SVGA3D and DXVK rendering path.
  - `d6f0cc1e9f`, [End FLDCW translation blocks only when precision control changes; make PC-relative TBs opt-in](https://github.com/Synkronicity/Xemu-Symphony/commit/d6f0cc1e9f09823db32fe68ce3a4b1cc388e67e6)
    - Contains two separate changes: only exit the translation block after
      FLDCW when the x87 precision-control bit changes, and stop enabling
      `CF_PCREL` by default in system-mode TCG (an environment variable can
      opt back in).
    - Y2KBox currently enables `CF_PCREL` in `x86_cpu_realizefn()`. Compare
      the translation-block aliasing and invalidation implications against
      our QEMU 11.1.90 tree and existing SoftMMU/TB invalidation optimizations.
      Review the FLDCW translator behavior independently; do not assume the
      two changes must be adopted together. Profile and regression-test before
      considering either change.
  These commits come from a different Xbox/NV2A workload and architecture.
  Treat them as research references, not ready-made Y2KBox fixes. Verify
  behavior against our QEMU 11.1.90 tree, preserve guest compatibility, and
  require measurements or regression tests before adapting anything.


Non-QEMU-based x86 emulators
* xbased (another OG Xbox emulator): https://github.com/crazyriddler/xbased
* EmuSyne: https://github.com/raddad772/emusyne - includes GeForce 3 emulation, which is an interesting GPU-compatibility research reference. It uses Windows Hypervisor Platform; Y2KBox does not use or target that virtualization platform, so this is a GPU-emulation reference only, not a candidate execution backend.
* Bochs PR "Improve glxgears support for GeForce":
  https://github.com/bochs-emu/Bochs/pull/574 - guest GL on an emulated GPU.

3D: VMware SVGA3D (primary plan)
* Virtual GPU Adapter Compatibility List: https://emulation.gametechwiki.com/index.php/Virtual_GPU_Adapter_Compatibility_List - reference for identifying virtual GPU adapters and their guest/host compatibility characteristics.
* qemu-vmvga: https://github.com/qemus/qemu-vmvga - VMware SVGA II/SVGA3D device for QEMU with DXVK rendering
  (section 8a). Also useful: open-vm-tools / Mesa `svga3d_*.h` headers (already in the overlay).

Alternative paravirtual display and guest-forwarding architectures
* **FVM3DX:** [Project announcement on r/virtualization](https://www.reddit.com/r/virtualization/comments/1ymca7z/fvm3dx_classic_pc_games_with_real_3d_in_a_qemu/) - another related effort focused on running classic PC games with real 3D in QEMU. Keep it alongside 2ksbox and DreamGPU as an architectural research reference; inspect its implementation and guest/host graphics boundaries before drawing conclusions about compatibility or reuse in Y2KBox.
* **2ksbox:** https://github.com/Roboport-Tecnologia/2ksbox - reference for a broad guest-side 3D stack built around a custom paravirtual display adapter and driver. Its Windows guest path advertises DirectX 1-9 acceleration, host OpenGL pass-through, and an emulated 3dfx Voodoo 2 using 3dfx's guest driver for Glide; the project also reports Windows 7 Aero support and an experimental Windows 11 adapter for Direct3D 9/10/11. Its Windows virtualization acceleration uses WHPX, which is not a Y2KBox option (Windows remains TCG-only). The project also supports Linux/KVM, so its device protocol, guest driver, API coverage, and host-renderer separation are still worth studying as architectural references. It is a separate QEMU fork and graphics stack, not a drop-in backend; do not change Y2KBox's fixed VMware SVGA3D/DXVK direction based on feature claims alone.
* **DreamGPU:** https://github.com/coral/DreamGPU - graphics-forwarding architecture for Windows 98/2000/XP guests in QEMU on macOS and Linux. It combines guest display drivers and an OpenGL frontend with a native host renderer and a Rust transport/presentation SDK. Its described API paths use OpenGL for GL, OpenGLide for Glide (following the qemu-3dfx approach), and WineD3D for Direct3D through guest system providers. Useful for studying guest-to-host draw-call forwarding, protocol/transport design, and legacy API coverage. Its macOS/Linux host scope and distinct guest/host stack make it a research reference, not a directly reusable Y2KBox component; compare it against the existing VMware SVGA3D/DXVK architecture before considering any adaptation.

x87 / soft-float references (for T13a and any FPU fast path)
* PCSX2 PR #12001, PS2 FPU soft-float interpreter: https://github.com/PCSX2/pcsx2/pull/12001 and its recompiler
  PRs https://github.com/DiscoStarslayer/pcsx2-reliquary/pull/17 , /pull/18 , /pull/29 . The PS2 EE FPU is NOT
  IEEE-754/x87 (no NaN/Inf, truncating), so the semantics are not reusable, but the technique - turning a
  soft-float interpreter into a recompiler with branch-free SSE sequences and cheap flag handling - is a useful
  model for an exact fast path for the common x87 cases.
* xemu `fpu/`: https://github.com/xemu-project/xemu/tree/master/fpu - checked: it is QEMU's softfloat
  (floatx80 included), an older copy of the same code as ours; no Xbox-specific x87 changes found (the history
  was not examined in depth). Reference for comparison only.

Real-GPU emulation route (alternative/third 3D idea)
* cat7/qemu: https://github.com/cat7/qemu - QEMU fork attempting ATI RV350 emulation for PowerPC G4/G5 Mac OS X emulation; useful as an exploratory Radeon implementation reference, not a Y2KBox-ready device.
* ES40-emu Radeon 7500 (RV200) initial support: https://github.com/ES40-Emu/es40/commit/8a0842c214f3e83e4a7ff0bd5f763156b76c6f63 - an initial Radeon 7500/RV200 implementation in the AlphaServer ES40 emulator, useful as another early Radeon emulation reference.
* Bochs GeForce implementation: https://github.com/bochs-emu/Bochs/blob/master/bochs/iodev/display/geforce.cc - GeForce emulation reference; 2D functionality is implemented while 3D remains work in progress, so use it to track implementation scope rather than assume complete 3D support.
* **Ptolemy (Power Mac G4 / Mac OS 9 and Mac OS X):** https://github.com/dadanobel/ptolemy/ - real-GPU emulation research reference with two distinct graphics paths. Its VSA-100 model emulates a 3dfx Voodoo 5 5500 for Apple's Mac drivers, including Glide games and 3dfx RAVE/OpenGL; the emulated card can coexist with the Mac OS 9 machine's Radeon 9000 or be used alone, and its triangles are batched for drawing on the host Mac GPU. Its Radeon 9000 path translates R200-family 3D features (including vertex processing, texturing, fog, and stipple) to Metal, with support described for Jaguar and Mac OS 9 and an optional Tiger path. Ptolemy uses Apple's Hypervisor.framework for CPU virtualization, which is not a Y2KBox execution option; treat this as a GPU/device/driver architecture reference only, not a candidate CPU backend or drop-in component.
* **ClassicMac ATI Radeon 3D:** https://github.com/amcchord/ClassicMac#what-it-is - the project now describes Radeon 9800 3D support for Power Mac G5 emulation, in addition to its Radeon 7000 (R100) support. The [ATI implementation area](https://github.com/amcchord/ClassicMac/tree/main/ati) remains useful as a reference for Radeon-family device and driver work. This is a separate Power Mac emulation stack; use it to study real-GPU emulation and host-renderer translation, not as a directly reusable Y2KBox device.
* PCBox PR #202 "Added NVIDIA GeForce2 MX (NV11) emulation support": https://github.com/PCBox/PCBox/pull/202
  (merged; 6 files, +130/-6, on top of PCBox's NV10/Celsius emulation, Vulkan 3D; NV11 PCI ID 0x0110; stock
  NVIDIA Detonator drivers on XP give hardware T&L D3D7/8 and OpenGL; also notes a Windows XP BSOD (0x50) fix by
  disabling PCI D3hot for NV11; author says it was AI-assisted and tested locally). PCBox is an 86Box fork
  (GPL). Different approach from paravirtual SVGA3D: emulate real hardware so unmodified vendor drivers work.
  Relevant if the VMware driver's Direct3D 7/8 / DirectDraw coverage proves insufficient. Not evaluated in
  depth (read the PR summary only); the NV register/method emulation is large.
* **NVPlay / nvplayground:** https://github.com/starfrost013/nvplayground - a DOS/DJGPP-based
  low-level NVIDIA GPU research and raw-I/O test tool. Useful as a hardware-behavior reference
  for early NVIDIA architectures, particularly RIVA 128 (NV3) and RIVA TNT (NV4); NV1x/Celsius
  support is currently basic and largely untested. It is a research/test utility, not an emulator
  or a drop-in component for Y2KBox.


NVIDIA GPU documentation, reverse engineering and hardware validation
* **nxdk_pgraph_tests:** https://github.com/abaire/nxdk_pgraph_tests - original Xbox NV2A rendering tests, with companion [golden results captured from real Xbox hardware](https://github.com/abaire/nxdk_pgraph_tests_golden_results). Useful as a model for low-level GPU test design and hardware-derived reference results, particularly for T34's shared test-suite approach. The test cases and expected behavior are NV2A-specific; they are not directly reusable as VMware SVGA3D tests.
* **envytools:** https://github.com/envytools/envytools - NVIDIA GPU reverse-engineering tools and documentation. Useful for researching NVIDIA GPU architectures, registers, command submission, PGRAPH, memory structures, and related low-level behavior. Treat it as hardware research material, not a Y2KBox dependency.
* **Nouveau:** https://nouveau.freedesktop.org/ - open-source NVIDIA graphics driver project. Its [development documentation](https://nouveau.freedesktop.org/Development.html) and driver implementation provide practical references for how software interacts with NVIDIA hardware. Useful for studying device initialization, command submission, memory management, and graphics-stack behavior; it is not a reusable Y2KBox guest driver or a change to our VMware SVGA3D target.


VBoxVGA / VirtualBox (alternative 3D path)
* 86Box PR #6183 "Add Initial Support for VBoxVGA Emulation":
  https://github.com/86Box/86Box/pull/6183 (VBE side of the device; see sec. 7).
* VirtualBox display device source (modern, 7.x, GPL-3.0 - read only, do not copy):
  https://github.com/CE1CECL/vbox/blob/master/src/VBox/Devices/Graphics/DevVGA.cpp
  Prefer the official mirror tags v5.2.2 / v6.1.x (GPLv2) for porting:
  https://github.com/VirtualBox/virtualbox

Guest-side 3D stacks for old Windows (alternatives / building blocks)
* wine9x (Wine wrapper for Win9x/XP era): https://github.com/JHRobotics/wine9x
* SoftGPU (guest software 3D driver): https://github.com/JHRobotics/softgpu
* DXVK: https://github.com/doitsujin/DXVK ; d3d8to9: https://github.com/crosire/d3d8to9/
  (D3D8/9 -> modern API translation ideas for an XP D3D path).
* **D7VK**: https://github.com/WinterSnowfall/d7vk - a DXVK spin-off targeting Direct3D 7/6/5. It uses a modified DXVK D3D9 Vulkan backend together with Wine's DirectDraw implementation or the native Windows DirectDraw implementation as a proxy layer. DirectDraw immediate-mode applications are in scope; Direct3D retained-mode applications are not supported.
* viogpu3d (Virtio GPU 3D for Windows) PR:
  https://github.com/virtio-win/kvm-guest-drivers-windows/pull/943
* virglrenderer: https://github.com/utmapp/virglrenderer (host-side virtual GL;
  guest drivers are WDDM, so not directly usable by XP).
* Yttrium (D3D GPU driver for KVM/QEMU Windows guests):
  https://github.com/arehnman/yttrium-virtio-gpu


CPU verification and CI references
* `solskogen/cpuburn-test`: https://github.com/solskogen/cpuburn-test - pinned upstream CPU/system test suite used by Y2KBox's independent cpuburn verification stage (`xp/cpuburn/`). Y2KBox builds a reproducible bootable floppy and runs 90 selected accuracy workloads covering integer, x87, MMX, protected-mode exceptions, paging/memory, and CPU/system behavior. The strict required stage is part of `.github/workflows/build.yml` and must pass in Linux KVM, Linux TCG SoftFloat/Combined, and Windows TCG SoftFloat/Combined configurations. It complements, and does not replace, `xp/x87verify/`, `xp/sseverify/`, and `xp/fpuverify/`; cpuburn itself does not provide SSE/SSE2 architectural verification. See `xp/cpuburn/README.md` for workload selection, reporting, and host-provenance details.

EAX and legacy 3D-audio compatibility
* PCGamingWiki, "List of games that support EAX": https://www.pcgamingwiki.com/wiki/List_of_games_that_support_EAX - starting compatibility list for identifying Windows-era games that advertise Environmental Audio Extensions (EAX) support; verify each game's actual EAX version, requirements, and behavior before using it as a test case.
* **Sound Blaster Live! / EMU10K1 (EAX 1.0 and 2.0):** [86Box discussion #2795](https://github.com/86Box/86Box/discussions/2795) - community/developer research reference for EMU10K1 emulation and EAX 1.0/2.0 behavior. Verify implementation status, guest driver requirements, and tested EAX behavior in 86Box; do not treat discussion or proposed work as proof of merged, tested support.
* **86Box future reference:** 86Box may implement EAX-capable sound-card emulation in the near future. No such implementation is assumed to exist here. Defer T30 until concrete upstream code or a release is available, then inspect its card model, EAX coverage, guest drivers, and tests as a reference for Y2KBox research.


CD-ROM, BIN/CUE parsing, and disc-drive behavior
* libcdio C library: https://github.com/libcdio/libcdio-C - reference implementation/library for optical-disc and CUE/BIN handling.
* qemu-cue-bin fork: https://github.com/zirize/qemu-cue-bin - QEMU-based reference for implementing BIN/CUE disc-image support.
* 86Box CD-ROM implementation: https://github.com/86Box/86Box/tree/master/src/cdrom - reference for CD-ROM device and media behavior.
* libaaruformat: https://github.com/aaru-dps/libaaruformat - C library for reading and writing AaruFormat images; useful for archival disc-image metadata and sector data.
* 86Box AaruFormat implementation: https://github.com/86Box/86Box/pull/7424 - emulator integration reference for AaruFormat image support.
* 86Box CloneCD and TOC handling (PR #7800): https://github.com/86Box/86Box/pull/7800 - reference for CloneCD image and TOC-format handling.
* 86Box SBI sidecar support (PR #7462): https://github.com/86Box/86Box/pull/7462 - reference for .SBI subchannel patch files and CD subchannel handling.
* DuckStation CUE parser: https://github.com/stenzek/duckstation/blob/master/src/util/cd_image_cue.cpp - a mature emulator CUE-sheet parser.
* Cue sheet (.cue) format overview: https://emulation.gametechwiki.com/index.php/Cue_sheet_(.cue)
* GNU ccd2cue CUE-sheet format documentation: https://www.gnu.org/software/ccd2cue/manual/html_node/CUE-sheet-format.html#CUE-sheet-format
* CDEmu: https://github.com/cdemu/cdemu - Linux optical-disc device emulation framework; useful reference for virtual drive behavior and image integration.
* libmirage: https://cdemu.sourceforge.io/about/libmirage/ - library for parsing and handling optical-disc image formats, used by CDEmu.
* Redump database: http://redump.org/ - preservation database of verified disc dumps and associated disc metadata; useful as a reference for validating image/track layouts.
* Disc-drive emulation overview: https://emulation.gametechwiki.com/index.php/Disc_Drive_emulation

Copy-protection compatibility references
* SecuROM discussion in DOSBox-X: https://github.com/joncampbell123/dosbox-x/issues/211 - community and developer discussion relevant to understanding SecuROM behavior and DOSBox-family compatibility research; treat it as discussion/reference material, not proof of implemented support.
* PCGamingWiki: https://www.pcgamingwiki.com/ - individual game pages often document retail-disc copy-protection systems and disc-check requirements. Use the specific game's page as a per-title reference and verify details against the actual release/region where relevant.
* Copy protection overview: https://emulation.gametechwiki.com/index.php/Copy_protection - general overview of optical-disc copy-protection systems and their behavior.
* Hypervisor and virtualization detection mechanisms: https://emulation.gametechwiki.com/index.php/Hypervisors#Virtualization_Detection_Mechanisms - broader compatibility research covering CPUID/hypervisor signatures, synthetic MSRs, timing discrepancies, descriptor-table and instruction-behavior checks, virtual-device artifacts, and related detection techniques. Relevant when investigating software that detects or rejects virtualized/emulated environments; this is not itself an optical-disc copy-protection implementation.
* 86Box SafeDisc emulation change: https://github.com/86Box/86Box/commit/8944c920aee2ee631af530cab53f57b9753e1e3b - implementation reference reported to support SafeDisc protections through version 2.8; relevant research for T20 BIN/CUE compatibility, not evidence that Y2KBox already supports SafeDisc.
* SafeDisc copy protection for CUE/BIN images: https://felsqualle.com/posts/2025/09/86box-safedisc-copy-protection-for-cue-bin-images/ - technical write-up on the 86Box SafeDisc work and CUE/BIN image handling.
* SafeDiscShim: https://github.com/RibShark/SafeDiscShim - shim project relevant to researching SafeDisc behavior and compatibility.
* DiscCheckEmu: https://github.com/Luca1991/DiscCheckEmu - reference for emulating standard/passive disc checks through API interception; it does not directly handle active SafeDisc or SecuROM protections.
* SafeDiscLoader2: https://github.com/nckstwrt/SafeDiscLoader2 - reference for SafeDisc compatibility and additional disc-check handling in legacy Windows games.


Shader and post-processing integration
* librashader: https://github.com/SnowflakePowered/librashader - Rust library for integrating libretro-style shader pipelines into standalone applications.
* ares librashader integration: https://github.com/ares-emulator/ares/pull/1397
* PCSX2 librashader integration: https://github.com/PCSX2/pcsx2/pull/14433
* DuckStation Slang post-processing implementation: https://github.com/stenzek/duckstation/blob/master/src/util/postprocessing_shader_slang.cpp - reference for a standalone emulator's Slang shader integration.



## Handoff Rules & Sandbox Gotchas

### 1. Session Handoff Protocol (Before Budget Ends)
* **Never leave `main` broken.**
* **Code & State (owner/maintainer agents):** Commit and push the current safe state directly to `main`; this is the owner's authorized maintainer workflow, not the contributor policy. External contributors use feature branches and pull requests as described in `CONTRIBUTING.md`. Never force-push. For direct maintainer writes, fetch the latest `main` and the exact target file before every write; verify both the branch HEAD and target blob SHA still match what was inspected. If either moved, abort, refetch, and reapply to the new content. Do not use a blind fetch/rebase as a substitute for this check. Use `git revert` for reverting commits rather than whole-file restores; verify file identity before shell-based edits.
* **TASKS.md:** Update status to `PAUSED` and add a "Resume here:" note.
* **WORKLOG.md:** Append what you did, evidence (numbers, commands), and what broke.
  Keep it as the complete historical record; never prune old sessions.
* **WORKLOG_INDEX.md:** Add or adjust topic-to-session pointers when the work
  introduces a substantial new area or makes an existing mapping useful to update.
  This is navigation only; do not duplicate session summaries.
* **Active session summary:** Add a concise matching session entry to
  `WORKLOAD_ACTIVE_SESSION.md`. The Claude Code `Stop` hook runs
  `scripts/maintain_active_session.py`, automatically drops entries older than
  the latest ten, and blocks session exit if the newest worklog session is missing
  from the summary. Do not manually move or delete old history from `WORKLOG.md`.
* **Documentation:** Update section 2 when durable current-state facts change. Update the
  README only when user-facing setup, requirements, or project information changes; it has
  no task-status table.

### 2. Environment & Shell Constraints
* **Shell & Execution:** The sandbox shell is `dash` (no `<(...)`, no `{a,b}` expansion, no `${var:0:7}`). Always run scripts via explicit `bash` execution. Single commands time out at 300 seconds (run long jobs like ninja via `setsid nohup ... &` and poll).
* **Network & Auth:** Network allowlist blocks `app.codacy.com` and artifact downloads. GitHub API works, but unauthenticated limits (60/h) exhaust quickly—use an environment token. **Never write `ghp_` tokens to files.**

### 3. Pruning & Dead Code Rules
* **Location:** Prune/dead-code scripts live in `xp/strip/`.
* **Safety Checks:** Only prune files *after* confirming the config truly excludes them (a removed option ROM once broke the default NIC). Re-run standard checks afterward.
* **Host-Dependent Backends:** Host-dependent backends (ui/audio/net/block/util/crypto) look "dead" in a library-poor sandbox—**do not delete them** based on that signal; the dead-code method applies only to config-driven directories.

### 4. Benchmarking & Development
* **Benchmarks:** The sandbox is noisy. Use run durations of at least 1 second, with a minimum of 3 runs. Keep loop counters off the code page (Self-Modifying Code / SMC makes execution ~50x slower).
* **Validation:** Always compare a changed binary against the *same* binary with its kill switch enabled, rather than an old build.


* CI performance policy: Linux CI is a KVM build plus functional validation job;
  it does not run TCG timing benchmarks. Windows CI is the only ongoing host for
  TCG performance A/B measurements. Historical Linux benchmark results remain
  documented for context but are not repeated.


### General SDL diagnostic logging capture (T19)

Current behaviour is documented in the README FAQ ("How do I capture diagnostic logs and
performance information?"), the T19 entry in `TASKS.md` and the Session 174 entry in
`WORKLOG.md`. The per-session history of T19 and T26 (Sessions 125-129 and later) lives in
`WORKLOG.md`; T26 status is tracked in `TASKS.md`. Two rules that are easy to break:

* Do not use `-device vmvga,debug=on`. Keep device creation and debug configuration separate:
  use `-y2kboxdebugmode` or the frontend's **Diagnostic Logging** setting.
* **Ctrl+Alt+L** (start/stop capture) is consumed by QEMU's SDL host-hotkey handler.
