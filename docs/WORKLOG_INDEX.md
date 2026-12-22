# WORKLOG index

This is a navigation aid for the append-only `WORKLOG.md`, not a second source
of truth. Use it to find historical evidence only when it is relevant to the
current task. Session numbers refer to headings in `WORKLOG.md`; some sessions
have follow-up subsections under the same number.

## How to use

1. Establish the current state from `AGENTS.md`, HANDOFF sections 0-3, the task
   overview plus selected task entry in `TASKS.md`, and `WORKLOAD_ACTIVE_SESSION.md`.
2. Find the relevant topic below and open only the corresponding session section(s)
   in `WORKLOG.md`.
3. Treat old entries as historical evidence. Verify current behavior against
   current source, tests, task status, and handoff decisions before relying on it.
4. If a topic is not listed, search `WORKLOG.md` for a distinctive term or inspect
   its session headings. Add a topic mapping when a new area of work becomes
   substantial; do not copy session summaries into this index.
5. Never remove or rewrite historical entries in `WORKLOG.md`. The separate
   `WORKLOAD_ACTIVE_SESSION.md` remains a rolling summary of the latest ten
   sessions; entries aging out of that summary remain in the worklog.

## Topic map

| Topic | Relevant worklog sessions | Use these when investigating |
|---|---:|---|
| Repository bootstrap, pruning, fixed XP platform and build configuration | 1, 10–11, 13, 16–20, 28–29 | Original project decisions, removed QEMU subsystems, Linux KVM / Windows TCG split, build dependencies and platform-specific regressions |
| TCG performance, x87, XMM/SSE and benchmark methodology | 2–9, 19–28, 68, 73–80, 115, 141–143, 145–148 | T04/T13 benchmark setup, x87 fast paths, XMM caching, TCG helper costs, differential testing and measured performance changes |
| VMware SVGA / SVGA3D, DXVK, D3D and guest OpenGL | 12, 29–32, 65–67, 80, 99–109, 115 | VMVGA integration, display/scanout issues, D3D9/D3D8 translation, shader/state compatibility, rendering regressions, guest OpenGL research, and Session 115's ScreenTarget/DXVK changes |
| SDL windowing, fullscreen, input and diagnostic capture | 33–36, 60–64, 110, 114, 122–130 | Capture hotkey/file lifecycle, debug-mode controls, guest-driven window sizing, fullscreen behavior, mouse tracking and T24 acceptance verification |
| Launcher architecture and user-managed VM instances | 112–113 | T12's planned SDL2/Dear ImGui instance manager, independently persisted per-instance virtual hardware and GPU choice, and the conditional VBoxVGA 5.2.x / SharedOpenGL research path |
| VirtIO Block / Net and supported guest devices | 37–44 | VirtIO source restoration, Linux host-backend build gates, device defaults and PS/2 pointing-device policy |
| Scene-stall profiling, VMVGA FIFO, GART and FlatView | 45–59, 68–80, 115 | T13e investigation history, instrumentation semantics, GART and memory transactions, FlatView algorithms, BQL contention, ScreenTarget readback stalls and performance hypotheses |
| D3D9 dynamic-buffer uploads, DISCARD / NOOVERWRITE and lock profiling | 68–76, 80, 115, 129 | Buffer invalidation, in-flight range tracking, lock-mode selection, deferred uploads, ring sub-allocation, merge/flush cadence and measured lock improvements |
| Full-mode resource/update/draw correlation diagnostics | 128–130, 136 | FIFO sequence correlation, guest-backed image updates, D3D9 buffer upload decisions, draw-range metadata, and readback event linkage for visual investigations |
| F1 Challenge performance investigation | 45–47, 68–79, 115 | Crowded-grid slowdown, vCPU profiling, x87/TCG hotspots, owner validation and Session 115's dynamic vertex-buffer DISCARD investigation |
| FIFA 2003 performance investigation | 45, 48–59, 80, 115 | Scene-transition stalls, VMVGA/DXVK timing, memory topology costs, Session 80 optimizations and Session 115 validation/fixes |
| Hitman 2: Silent Assassin performance and rendering | 115 | Sicily fade-in/out ScreenTarget readback stalls and dynamic vertex-buffer upload behavior |
| CI workflow, documentation and session-continuity automation | 35–36, 81–98, 111, 114–115 | Markdown-only CI job skipping, shared agent instructions, selective context loading, session-continuity automation, task-status markers, T24 verification record and performance-change verification notes |

## Session 81 note

Session 81 initially skipped packaging, packaged smoke tests, and artifact uploads
for Markdown-only commits while still running Linux/Windows builds and functional
checks. The later job-level condition in commit `8ab36ee` skips both platform jobs
entirely for Markdown-only commits; only the lightweight detector runs. Any
non-Markdown change and manual `workflow_dispatch` run the full platform jobs.
See `.github/workflows/build.yml`.

## Sessions 82–115

The entries below are a chronological navigation summary, not a replacement for
the detailed records. Open the matching heading in `WORKLOG.md` for full context.

- **Session 82 — Selective historical reads and topic index:** Introduced the
  worklog navigation model and selective historical lookup.
- **Session 83 — Shared agent instructions:** Centralized common operating policy
  in `AGENTS.md`.
- **Session 84 — Multi-agent handoff and XP acceptance:** Clarified sequential
  agent handoff and moved XP guest acceptance to an owner-run checklist.
- **Session 85 — Local build authorization:** Added the owner-approved Gemini 4
  Neon-only exception for ordinary local QEMU builds.
- **Session 86 — Benchmark authorization:** Extended that model-specific
  authorization to relevant, bounded benchmark/A-B work.
- **Session 87 — Fixed guest target constraints:** Clarified guest RAM rationale,
  XP x86 virtual/physical memory limits, and Direct3D 9.0c / Shader Model 3.0 ceiling.
- **Session 88 — README FAQ organization:** Moved host requirements and RAM
  rationale into the FAQ while keeping the Fixed target summary guest-focused.
- **Session 89 — README project introduction:** Emphasized the XP gaming target,
  mid-to-late-2000s performance goal, and distinction from cycle-accurate emulation.
- **Session 90 — One-vCPU target:** Fixed the product target at one vCPU, removed
  QEMU's `-smp` option, and aligned T01, T14, README and HANDOFF.
- **Session 91 — Project-purpose FAQ:** Distinguished Y2KBox from compatibility
  layers, explained the one-vCPU/TCG trade-off, and separated the proprietary
  hypervisor API rationale.
- **Session 92 — T09 closure:** Closed integration/CI work while retaining XP
  driver, display, D3D API and game acceptance in the manual checklist; T10 stayed paused.
- **Session 93 — QEMU provenance:** Moved the upstream QEMU 11.1.90 base commit
  and unchanged GPL-2.0 notice into a dedicated README FAQ entry.
- **Session 94 — Documentation and policy audit:** Reconciled agent skill
  authorization, CI hook wording, serialized writes and model-specific permissions.
- **Session 95 — CI status script:** Fixed optional GitHub PAT Authorization-header
  handling in `scripts/session_status.sh`.
- **Session 96 — Diagnostic logging FAQ:** Documented opt-in logging, recording
  overhead, tester profiling workflow and optional VMVGA deep trace.
- **Session 97 — Preservation rationale merge:** Merged the preservation-practicality
  rationale into the compatibility-layer FAQ.
- **Session 98 — README FAQ ordering:** Moved the merged project-purpose answer
  to the final FAQ position.
- **Session 99 — Guest OpenGL investigation:** Added T25 for investigating XP
  guest OpenGL over VMware SVGA3D, with OpenGL 1.1 baseline and 2.1 maximum.
- **Session 100 — OpenGL architecture research:** Clarified Mesa's SVGA3D command
  path, existing legacy-command overlap and limits of the available QEMU log.
- **Session 101 — OpenGL target wording:** Clarified the README's OpenGL 1.1
  baseline / 2.1 maximum target; guest OpenGL remained unimplemented.
- **Session 102 — COD1 WGL probe:** Traced `GLW_ChoosePFD` behavior and added
  an XP-side probe matching the game's pixel-format filters and best-match rules.
- **Session 103 — VGPU9 requirements:** Compared Mesa's VGPU9 baseline with the
  advertised profile and added a COD1 software-OpenGL test path.
- **Session 104 — XP OpenGL baseline:** Recorded GDI Generic OpenGL 1.1.0 and
  COD1's successful context creation followed by its feature-check failure.
- **Session 105 — VMware XP OpenGL limitation:** Established that VMware documents
  software-emulated OpenGL in XP guests; WINVBE was noted as a software-only experiment.
- **Session 106 — XP ICD discovery:** Documented the active display driver's
  `OPENGL_GETINFO` requirement and speculative application-local wrapper alternatives.
- **Session 107 — Pause T25:** Paused guest OpenGL work for independent reassessment
  and characterized the objective as low probability.
- **Session 108 — QindieGL lead:** Recorded its missing `wglGetExtensionsStringEXT`
  implementation, COD1 startup failure, historical corruption and GPL-3.0 concern.
- **Session 109 — TitaniumGL lead:** Recorded COD1's OpenGL 1.4 context and
  extension observations, unresolved `0 PFDs found` output and continued rejection.
- **Session 110 — T24 implementation status:** Recorded the verified Windows
  non-resizable window behavior; at that point, CI and remaining XP acceptance
  checks had not yet been confirmed.
- **Session 111 — Visual task-status markers:** Added red/yellow/green heading
  markers while keeping the plain-text Status field authoritative; updated
  `AGENTS.md` with the parsing rule.
- **Session 112 — Initial T12 graphics-profile proposal:** Proposed separate
  VMVGA/SVGA3D and experimental VBoxVGA/SharedOpenGL graphics profiles.
- **Session 113 — T12 instance-manager correction:** Reframed T12 as user-created,
  independently configured XP instances rather than application-defined presets.
- **Session 114 — T24 acceptance completion:** The owner confirmed Linux/Windows
  SDL CI and all XP checks (guest-driven resolution, Ctrl+Alt+F fullscreen and
  mouse tracking); T24 was changed to DONE/green.
- **Session 115 — T13e performance work:** Recorded owner Windows TCG captures
  for FIFA 2003, Hitman 2 and F1, then implemented ScreenTarget flip supersession,
  dynamic D3D9 vertex-buffer ring sub-allocation and O(1) GART alias removal /
  FIFO-pass transaction batching. Standalone local checks passed; Linux/Windows
  CI and owner in-game re-captures remained pending at the time of the entry.

See Sessions 82–115 in `WORKLOG.md` for the detailed chronology and evidence.


## Session 122

- **Session 122 — Compact and detailed VMVGA diagnostic capture:** default
  summary-mode event sampling, opt-in full selected per-event VMVGA tracing,
  capture-interval flight-recorder reset/final summary, and per-command
  performance count/timing retention. T19 remains IMPLEMENTED pending CI and
  owner XP verification.


## Session 123

- **Session 123 — One global Y2KBox diagnostic-level flag:** changed the
  command-line interface to `-y2kboxdebugmode off|simple|on`, with off as
  default, simple for compact sampled captures, and on for full selected
  per-event VMVGA logging. Removed user-facing VMVGA global-property syntax.


## Session 124

- **Session 124 — Preserve explicit VMVGA warnings in simple captures:** route
  identified invalid/unknown/rejected FIFO, register, cursor, GMR2 and Screen
  conditions through capture-gated warning records; add SVGA3D unknown-command
  warnings. Targeted static review only; no build/runtime/CI/XP verification.


## Session 125

- **Session 125 — Correct VMVGA warning placement after owner capture flood:** move
  generic FIFO warnings after command dispatch rejects an unhandled non-3D
  command, and unknown-register warnings into the register switch's `default`
  case. The owner capture showed valid SYNC writes and handled FIFO commands
  being mislabeled as unknown. Static review only; no build/runtime/CI/XP
  verification.


## Session 126

- **Session 126 — Bound superseded-flip logging and fix BUSY read classification:**
  move unknown-register-read warnings after dispatch; keep every D3D9 supersede-flip
  event in full mode while simple mode samples two and emits interval/per-SID counts plus an overflow-event count.
  Static source review only; no build/runtime/CI/XP verification.


## Session 128
- **Session 128 — Expand full-mode VMVGA graphics-event diagnostics:** enable
  per-command FIFO records with sequence numbers, add legacy 2D operation
  operands, and activate deep D3D9 draw/state traces in full capture only.

## Session 127

- **Session 127 — Owner verification of diagnostic capture modes:** recorded the Windows XP simple/full capture sizes, sampled-versus-full supersede event counts, mode headers, and absence of the false `SVGA_REG_BUSY` unknown-read warning. Session 126's owner-retest follow-up is closed; T19 remains IMPLEMENTED pending Linux/Windows CI and repeated-interval acceptance.


## Session 129
- **Session 129 — Full-mode D3D9 resource and render correlation:** added guest buffer defer/native upload records, guest-backed image/buffer update metadata, per-range D3D9 draw summaries and full-only readback/FIFO correlation. Position/UV bounds remain explicitly unavailable pending safe CPU-shadow decoding. T26 is IN PROGRESS; static review only, no build/runtime/XP/CI verification.


## Session 130
- **Session 130 — Bound and gzip full diagnostic captures:** full-mode Ctrl+Alt+L
  capture automatically stops after five seconds (or manually earlier), then
  compresses the restored capture to `.log.gz` using zlib. Original text is
  retained if compression fails; simple-mode behavior is unchanged. Static
  source review only; no build/runtime/XP/CI verification.

## Session 174
- **Session 174 — Unified high-performance detailed diagnostic logging:** merged Simple and Full diagnostic modes into a single Detailed mode (5s auto-stop, CDVD-ATAPI separate) backed by an async chunk-buffered streaming gzip logger (`wb1`), calibrated TSC clock, lossless per-context delta state snapshots, SSE2 geometry bounds, restored BQL release / lockless `SVGA_REG_SYNC`, and `Y2KBOX-LOG-OVERHEAD*` self-impact reporting. Standalone compiler/ASan/UBSan/TSan/differential/microbenchmark harnesses passed; full QEMU build, Linux/Windows CI, and owner Windows XP runtime verification remain pending.


## Session 180

- **Session 180 — PR #22 MMX architectural fixes and extended FPU verification in standard CI:** permanent MMX exponent-fill and precise-fault fixes; Windows x64 host-x87 longjmp state synchronization; 49,993-case extended FPU interaction tier promoted to standard Linux/Windows PR and main CI; strict MMX hardware regressions pass 20/20. See Session 180 in `WORKLOG.md` for implementation details, full platform results, remaining known gaps, and skipped optional Northwood/nightly jobs.

## Session 181
- **Session 181 — PR #23 x87 stack underflow/overflow fixes and FPU verifier hardening:** implemented architectural masked/unmasked x87 stack underflow and overflow semantics (`#IS`, `SW.IE|SW.SF|SW.C1`, `#PF`-before-`#IS`, `FFREE`/`FINCSTP`/`FDECSTP` `C1` clearing) across inline TCG, host-x87, and SoftFloat; removed `GAP-012`/`GAP-008` short-circuit and exemptions; added 19-case verifier self-test, independent `STAGE1_STACK_MODEL` (`10,882/10,882`, `fp=0 fn=0`), `94` strict `fpuverify` stack regressions (`50,087` extended cases), and `+137` `x87verify` stack regressions (`36,677` cases). `GAP-012=0` and `GAP-008=0` with `0` failures and 100% Stage 2 host-x87/SoftFloat equivalence on Linux and Windows CI. See Session 181 in `WORKLOG.md`.

## Session 182
- **Session 182 — PR #24 remaining x87 architectural correctness fixes and verification:** fixed `x87verify GAP-002/003/004/006/007/009/011/013/014` and `fpuverify GAP-002/003/006/007/013` (64-bit PC in `FBLD`/`FRNDINT`/`FPREM`/`FPREM1`, `FPREM1` quotient CC bits in SoftFloat `modrem`, denormal `#D` and 2-NaN propagation across `FSCALE`/`FPATAN`/`FYL2X`/`FYL2XP1`/`F2XM1`/`FXTRACT`/`FST*`/`m32`/`m64`, `FSQRT` `C2=0`, `FNSTENV` `CW|=0x3F` + dynamic `SW.ES`/`SW.B`, unmasked exponent rebiasing and pre-computation/store destination & stack preservation). Added `+190` `x87verify` (`36,867` total) and `+32` `fpuverify` (`50,119` total) regressions, expanded `STAGE0_VERIFIER_SELF_TEST` to `23/23`, and tightened Stage 1 comparators to hard-fail on all fixed gap classes. All fixed gaps dropped to `0` (`fpuverify` known gaps `626 -> 313`; `x87verify` only `GAP-001` + `GAP-005` remain) with `0` failures and 100% Stage 2 host-x87/SoftFloat equivalence on Linux and Windows CI. See Session 182 in `WORKLOG.md`.

## Session 183

- **Session 183 — PR #26 remaining SSE/SSE2 architectural correctness fixes and verification:** fixed all five confirmed IA-32 SSE/SSE2 gaps (`sseverify SSE-GAP-001..005`, `fpuverify SSE-GAP-001..004`): reserved MXCSR `#GP(0)` validation in `LDMXCSR`/`FXRSTOR`/`XRSTOR`, unmasked SIMD FP `#XM(19)` delivery (two-phase pre/post precedence, `UM=0` overriding `FTZ=1`, exact significand-only `PE` under unmasked overflow/underflow rebiasing, XMM/MMX/GPR/EFLAGS destination preservation, and x87->MMX entry before `CVTPI2Px`/`CVTPx2PI`/`CVTTPx2PI`), `float_2nan_prop_ab` first-operand NaN selection for SSE, `DAZ=1` input flushing in `MIN`/`MAX`, and clean-status subnormal flushing in `RCP*`/`RSQRT*`. Removed all Stage 1 SSE exemptions, added `sseverify` `--verifier-self-test` (`13/13`), expanded `fpuverify` `STAGE0_VERIFIER_SELF_TEST` to `27/27`, tightened `SV-13`, and appended `+319` `sseverify` (`21,449` total) and `+31` `fpuverify` (`50,150` total) regressions. `sseverify` dropped `507 -> 0` known gaps (`21,449/21,449` pass), `fpuverify` dropped `313 -> 171` (`SSE-GAP-001..004` all `= 0`), with `0` failures and 100% Stage 2 host-SSE2/host-x87/SoftFloat equivalence on Linux and Windows CI. See Session 183 in `WORKLOG.md`.

## Session 184
- **Session 184 — PR #27 `cpuburn-test` independent CPU verification prototype:** integrated pinned upstream `solskogen/cpuburn-test` (`e11c7ecb583094b32e9ae7c5c0fbdb01cc44c20b`, v0.1.0, MIT) under `xp/cpuburn/` with reproducible 1.44 MiB accuracy-mode floppy build (`90` curated `xp-p4` workloads across integer, x87, MMX, protected-mode/exceptions/restart/priority, paging/memory, CPUID/CR), QMP-clean headless runner/parser (`test_run_cpuburn.py` `10/10`), `Y2KBOX_FP_PATH_STATS` verification, and non-blocking workflow `.github/workflows/cpuburn-prototype.yml`. Verified on Linux TCG/KVM and Windows TCG (`run 48573349952`): `90/90` pass on Linux KVM (`AMD EPYC 9V74`, not Northwood silicon); `86/90` pass / `4` fail / `0` fault / `0` selected skip identically on Linux & Windows `tcg-softfloat` (`hx87_fast=0, hx87_soft=232469`) and `tcg-combined` (`hx87_fast=219633, hx87_soft=12836`) with `0` checksum diffs (`14/14` integer, `34/34` x87, `10/10` MMX, `2/2` CPUID/CR pass), surfacing 3 distinct genuine upstream QEMU i386 TCG gaps (`excp_helper.c:496` `do_fault_rsvd` missing `PG_ERROR_P_MASK`, data-segment limit check before `#PF`, and ring-3 `#AC(17)`). See Session 184 in `WORKLOG.md`.

## Session 185
- **Session 185 — PR #27 documentation follow-up (`HANDOFF.md` Section 7 CI verification summary):** updated `HANDOFF.md` Section 7 on branch `ci/cpuburn-test-prototype` to document the three-layer CI/verification architecture (required `.github/workflows/build.yml` with `x87verify`/`sseverify`/`fpuverify`, experimental non-blocking `.github/workflows/cpuburn-prototype.yml`, and physical Northwood verification rules), replace stale references to retired `xp/bench/x87cmp.sh`, and record independently verified final-head (`e19f57546a`, run `48577062927`) `cpuburn-test` results, coverage boundaries, host provenance, `FPUPROBE` vs `Y2KBOX_FP_PATH_STATS` counters, and the 4 unfixed upstream QEMU TCG discrepancies. Documentation-only; PR #27 remains open. See Session 185 in `WORKLOG.md`.

## Session 186
- **Session 186 — PR #27 i386 TCG architectural fixes and strict required `cpuburn-test` CI promotion:** fixed all 4 upstream QEMU i386 TCG architectural gaps exposed by `cpuburn-test` (`do_fault_rsvd` missing `PG_ERROR_P_MASK`, protected-mode segment limit/rights checks before `#PF`/`#AC` via `HF_SEGLIM_MASK`, and ring-3 `#AC(17)` via `HF_AM_MASK | HF_AC_MASK`), added 25-case bare-metal regression test `xp/bench/tcg_arch_test.asm` (Linux TCG/KVM + Windows TCG), promoted `cpuburn-test` into required `.github/workflows/build.yml` (`cpuburn-image`, `cpuburn-linux`, `cpuburn-windows` with `--strict` and `12/12` unit tests), and retired `.github/workflows/cpuburn-prototype.yml`. Verified `90/90` PASS across all 5 CI execution configs (Linux KVM, Linux TCG SoftFloat/Combined, Windows TCG SoftFloat/Combined; `hx87_fast=219633`, `hx87_soft=12836`, `0` divergences) in green `build` run `48757874832` alongside green `x87-fpu-verification` (`48757875123`) and `sse-sse2-verification` (`48757874961`), and updated `HANDOFF.md` Section 7 and `xp/cpuburn/README.md`. PR #27 remains open. See Session 186 in `WORKLOG.md`.

## Session 187
- **Session 187 — HANDOFF Section 9 development-reference refresh:** added the virtual GPU adapter compatibility list; documented the strict required `cpuburn-test` CI integration; added PCGamingWiki retail-disc copy-protection references; renamed the non-QEMU x86 emulator subsection; added EmuSyne as a GeForce 3 research reference while excluding its Windows Hypervisor Platform backend; and clarified that xbased is another OG Xbox emulator. Documentation-only, committed directly to `main`.

## Session 188
- **Session 188 — HANDOFF Section 9 graphics and copy-protection references:** added Bochs GeForce (2D implemented, 3D WIP), ClassicMac ATI Radeon R100 for Mac OS X, and DOSBox-X's SecuROM discussion. Documentation-only, committed directly to `main`.

## Session 189
- **Session 189 — Radeon emulation references:** added cat7/qemu's RV350 work for G4/G5 Mac OS X emulation and ES40-emu's initial Radeon 7500 (RV200) support commit to HANDOFF Section 9. Documentation-only, committed directly to `main`.


## Session 190
- **Session 190 — Correct placement of real-GPU emulation references:** moved the cat7/qemu RV350, ES40-emu Radeon 7500/RV200, Bochs GeForce, and ClassicMac Radeon R100 references from the VMware SVGA3D primary-plan subsection to the Real-GPU emulation route subsection in HANDOFF.md. Documentation-only; no code or CI changes.

## Session 191
- **Session 191 — PR #28 (`T31`) remaining x87 precision gaps (`GAP-001` C1 round-up + `GAP-005` 80-bit `FSIN`/`FCOS`/`FSINCOS`/`FPTAN`):** implemented non-sticky `float_flag_round_up` in SoftFloat + `fnstsw` C1 capture in native `hx87` fast paths and replaced host-`double`/`libm` trig with deterministic 80-bit SoftFloat `FSIN`/`FCOS`/`FSINCOS`/`FPTAN` (66-bit `pi/2` argument reduction, Q0.128 Horner evaluation, `PC=64` independence). Removed `GAP-001` and `GAP-005` Stage 1 exemptions in `x87verify` (+992 regressions -> `37,859`) and `fpuverify` (`STAGE0_VERIFIER_SELF_TEST 27 -> 29`, +20 regressions -> `50,170`). Hosted Linux (Intel Xeon 6975P-C & AMD EPYC 9V74) and Windows (AMD EPYC 9V74) CI passed with **`0` known gaps and `0` failures** across `x87verify` (`37,859/37,859`), `fpuverify` (`50,170/50,170`), `sseverify` (`21,449/21,449`), and `cpuburn-test` (`90/90`), with 100% Stage 2 host-x87/SoftFloat equivalence (`hx87_fast > 0`). Physical Pentium 4 Northwood silicon validation remains separate. See Session 191 in `WORKLOG.md`.

## Session 192
- **Session 192 — T31 / PR #28 merged:** recorded merge commit `8ea771474341577aee438f74528862324c98dbe6` (final PR head `be68011f14b0b88852e36f3ea9a78187b5b33247`), owner XP retest with no regressions, and final-head CI evidence: x87verify `37,859/37,859`, fpuverify `50,170/50,170`, sseverify `21,449/21,449`, cpuburn-test `90/90`, all zero gaps/failures. T31 marked merged/DONE; physical Northwood validation remains separate. Documentation-only.

## Session 193
- **Session 193 — T32 PR #12 host-x87 JIT trampoline recovery (`perf/recover-hx87-jit-trampolines`):** audited PR #12 (`09d8c8e8fb`) against `main` (`2b6309425a`) and selectively recovered 30 register-preserving host-x87 JIT trampolines (`tcg/x86_64/tcg-target-hx87.c.inc`, hardened with `fptags` stack-underflow guards, `fnstsw` `SW.C1` capture, exact `0x7ffe`/`0x7fe` bounds, and zero-overhead opt-in stats), inline `FNSTCW`, and hardened masked `FLDCW`. Excluded VMVGA, QHT/JumpCache/SoftTLB, `RDPMC`, host-libm trig/`FRNDINT`, and value-returning `FSTS`/`FSTL` trampolines. Added independent `Y2KBOX_NO_HX87_JIT=1`, `hx87_jit_enabled`/`hx87_jit_fast` stats, and verifier coverage (`hx87_no_jit` + `cpuburn` 13/13 unit tests). Standalone live x86-64 harness passed `29,824/29,824` checks (`1.15×` median standalone microbenchmark). Published PR for hosted CI and owner Windows XP testing (NFSU2, F1 Challenge, Joint Operations); physical Northwood validation remains separate. See Session 193 in `WORKLOG.md`.

## Session 194
- **Session 194 — PR #32 (`feat/gpu-identity-compat`) GPU Compatibility Identity, XP Guest Tools, opt-in D3D9 startup tracer, and SVGA3D RT blend/sRGB-write fix:** shipped host-controlled GPU identity profiles (`Native VMware SVGA II`, `NVIDIA GeForce 6800 GT`, `ATI Radeon X1300`) and XP Guest Tools ISO (`Y2KBoxTools.exe`, `y2kbox_gpu.dll` with `#pragma pack(4)` ABI fix, Error 5 CD-ROM/in-use upgrade fix, and opt-in `C:\y2kbox_d3d9_trace.txt` startup tracer). Used the guest tracer to isolate *The Sims 2*'s DX9c startup failure to missing `D3DUSAGE_RENDERTARGET` on `QUERY_POSTPIXELSHADER_BLENDING` / `QUERY_SRGBWRITE` in `hw/display/vmware_vga_dxvk.c` (`5a66125d`), documented `cdcmp`/`cdcmp2` + guest tracing in `README.md`, and cross-referenced the guest-side tracing direction in `TASKS.md` (`T28`/`T29`). All 17 CI & Codacy checks passed on `5a66125d`. Owner verified in Windows XP that `RTBlend=0x00000000`, *The Sims 2* launches cleanly in hardware D3D9 under `GeForce 6800 GT` (`1024x768`, smooth camera), *F1 Challenge* and *Joint Operations* work, and games feel subjectively faster (not yet A/B measured; attributable to the host format-cap fix and hardware GPU profiles, not tracing). Recorded *The Sims 2*'s in-game gray-terrain/missing-3D-objects capture (`y2kbox-log-20261213-152524.{png,log.gz}`) as a separate SVGA3D rendering follow-up outside PR #32. See Session 194 in `WORKLOG.md`.

## Session 195
- **Session 195 — PR #33 merged:** fixed *The Sims 2* native hardware D3D9 rendering compatibility (texture planning, PS 3.0 constant limits, shader/state handling, and XP-driver `ValidateDevice` compatibility), expanded opt-in guest D3D9 device tracing, and added SVGA3D `SPOT2` spotlight support. Owner Windows XP testing reports approximately 99% Sims 2 hardware-rendering recovery, fixed Create-A-Sim camera-rotation flicker/shadow behavior, and no major regressions across many tested games. A separate Create-A-Sim spotlight-overexposure issue (scene washed out by excessive spotlight brightness) is deferred to a dedicated PR; investigation should compare host light cone/attenuation state with guest `IDirect3DDevice9::SetLight` inputs. Similar behavior is reported on modern hardware/OS. Final CI run `49531819396` passed all 7 jobs. PR #33 merged as `c6c9bfe497e25965a0ab39292150647789d297cb`. See Session 195 in `WORKLOG.md`.


## Session 196
- **Session 196 — PR #36 merged: D3D8 guest attribution and issue #29 diagnostics:** added bounded guest D3D8/D3D9 stage/resource/device tracing, frame pacing percentiles, process/system CPU and top-thread telemetry, CreateDevice context and Present-sequence correlation. Final CI run #2201 passed all 7 jobs. Owner's real Vice City capture showed guest process/top-thread saturation at one vCPU and frame pacing deterioration (P50 ~129k to ~242k guest-kcycles; P95 up to ~448k), validating the diagnostic direction without proving a specific kernel driver root cause. Opened separate PR #38 to distinguish VMVGA VB-ring upgrade/method/Lock/Unlock failures in capture-stop summaries; no per-upload logging or rendering behavior changes. CPL0/module attribution remains a bounded feasibility investigation. See Session 196 in `WORKLOG.md`.

## Session 197
- **Session 197 — PR #38 merged:** added bounded guest CPU-detail telemetry, D3D8 user-stack context and XP kernel-module inventory, plus categorized VMVGA vertex-buffer ring-failure summaries. Final CI passed 7/7 and owner XP validation confirmed the new diagnostics work; no specific kernel-driver root cause has yet been established. See Session 197 in WORKLOG.md.

## Session 198
- **Session 198 — PR #39:** normalized D3D9 spotlights to a bounded linear hemisphere (unit direction, theta=0, phi=pi, falloff=1) to avoid degenerate spotlight-cone blow-outs. Owner XP testing fixed The Sims 2 Create-A-Sim overexposure without the IGI 2 regression from the narrower candidate; local validation passed, while hosted CI remains pending. Added T35 for transient geometry stretching and missing-water anomalies across The Sims 2, GTA: Vice City, and Joint Operations. See Session 198 in WORKLOG.md.
## Session 199
- **Session 199 — T36 (`perf/fix-periodic-d3d-stutter`) periodic D3D stutter investigation & fixes:** analyzed all four committed host captures (*DXDiag D3D7*, *GTA: Vice City*, *CMR3*, *The Sims 2*) and three guest traces. Isolated and fixed (1) the SVGA FIFO `SVGA_FIFO_BUSY=1`/`s->sync=0` lost-consumer trap and Dekker lost-wakeup race (`hw/display/include/vmsvga_fifo_sync.h`, `vmware_vga.c`, `vmware_vga_3d.c`), which starved FIFO draining down to 30 ms display ticks and caused 100k–485k-word backlogs and 0.3–1.2 s `vmx_fb.dll` `CPL=0` `Present()` stalls across *Vice City*, *CMR3*, and *The Sims 2*; (2) SDL2 input-only 30 ms refresh throttling (`include/ui/sdl2-refresh.h`, `ui/sdl2*.c`), keeping active displays at 16 ms (~62.5 Hz) and eliminating 3x mouse-movement cadence jumps; (3) unnecessary synchronous BQL readbacks on 16-bit full-screen D3D9 flips (*DXDiag D3D7*, *Vice City*); and (4) missing `QEMU_PERF_VMVGA_SCREEN_TARGET_PRESENT` accounting on async readback presents (`df=0`). Added `xp/bench/test_vmsvga_fifo_sync.c` (unit + multi-threaded Dekker stress + SDL2 refresh tests, passed locally under ASan/UBSan and `-O2 -Werror`) and wired into Linux CI. Hosted CI and owner Windows XP retesting (including DXDiag D3D7/D3D8/D3D9 `sec=3..4` `GetTickCount()` pacing) remain pending. See Session 199 in `WORKLOG.md`.
## Session 200
- **Session 200 — T36 / PR #40 merged (`e3c0f89e`) & Windows XP post-fix verification:** PR #40 passed 7/7 PR CI (`50071388738`) and merged cleanly; follow-up `d3195104` fixed a false-positive multi-threaded harness race in `xp/bench/test_vmsvga_fifo_sync.c` (verified 60/60 locally). Owner Windows XP retesting confirmed the recurring stutters are gone across all tested games with zero regressions (*Hitman 2* Sicily text section also improved, not fully fixed). Post-fix captures (`185048` Sims 2, `185320` CMR3, `185600` Vice City, `185725` DXDiag D3D8, `185740` DXDiag D3D9 + `-2.txt` traces) confirmed `0` `sync=0 pending=1 busy=1` trapped runs across all workloads, *CMR3* `17.8 → 34.7 FPS` with `0` FIFO backlog and `0` hitches (`present_kc` `7–93×` lower, `display_fifo` `17×` lower), *Vice City* steady `29–30 FPS` (`hook_D8Present` peak `193.5M → 42.7M` cycles, `249` 16-bit supersedes), *Sims 2* `2.8×` lower `display_fifo` (`118 → 41.8 ms`) and restored `df=` telemetry, and *DXDiag* D3D8/D3D9 at steady `58–59 Hz` with `0.54–0.84 µs/flip`. `T36` marked DONE. See Session 200 in `WORKLOG.md`.


## Session 201
- **Session 201 — T33b (`reliability/t33b-fifo-bql-sdl2-concurrency`) SVGA FIFO, BQL & SDL2 concurrency reliability:** enforced strict SDL2 main-thread affinity (`SDL_ThreadID()`, coalesced `Sdl2DeferredState`, refcounted `pending_cursor`, immediate `guest_sprite_surface` free, WM-clamp resize cap, bounded `SDL_PollEvent` cap) to eliminate cross-thread Win32 `HWND` <-> BQL AB-BA deadlocks behind rare (~1%) video-mode change freezes and remaining (~10%) *NFSU2* replay-mode freezes. Centralized VMVGA `BQL -> device_lock` discipline (`vmsvga_bql_sync.h`), locked `vmsvga_reset()`, teardown-gated lockless `SVGA_REG_SYNC`, added `config_generation` stale-pass aborts, fixed wraparound false-stall and post-CB-yield stale `SVGA_FIFO_BUSY=1` (caught by the new Layer A2 model checker), and preserved `pending_irq`. Added 3-binary multi-layer verification (`run_concurrency_verify.sh`: unit/model + adversarial stress + ASan/LSan/UBSan + TSan + multi-seed; passed locally in 12 s) wired into Linux & Windows CI alongside `qemu-system-i386` vs `y2kbox` parity smoke checks. Documented PR #12 (`09d8c8e8fb`) evaluation, binary parity analysis, and recommendation to retain SDL2 + Dear ImGui. Hosted CI and owner XP validation pending. See Session 201 in `WORKLOG.md`.


## Session 202
- **Session 202 — T33b completed:** PR #41 merged as `3be19a8c`; hosted Linux/Windows CI passed. Owner Windows XP stress testing repeatedly exercised guest video-mode changes and *NFSU2* replay mode while trying to trigger the previous freezes/deadlocks; neither issue was reproduced and the emulator remained responsive in the tested scenarios. T33b marked DONE. See Session 202 in `WORKLOG.md`.

## Session 203
- **Session 203 — T35 (JOTR) Base Assault one-frame missing-water investigation:** analyzed `joint.JPG`, `joint - 1 frame later.JPG`, `y2kbox-log-20261218-131926.{log.gz,png}`, and the unsynchronized `y2kbox_d3d9_trace-JOTR.txt`. Proved Frame 31's missing water is Category 1 (not submitted by `Jointops.exe`): all 19 water-setup and 7 teardown SVGA3D commands were emitted in one uninterrupted FIFO batch (`seq=117445..117470`, `next=0x00024d9c`) while `UPDATE_GB_IMAGE` (`467`/`468`/`188`), `ps=59`, and all 52–54 `POSITIONT` strip draws were skipped (`sid=188` ring resumed seamlessly at `start_vertex=126` in F32; reflection `rt0=149`, non-water draws, camera/pitch, and `y2kbox-telem` `l=5431/u=5431` all normal). Ruled out host VMVGA/DXVK, `fmt=20` `CheckDeviceFormat` fails, and `ValidateDevice` shim; audited host TCG/FP/VMVGA/guest-tools code with no defect found. Marked T35 `IN PROGRESS` with a controlled Windows XP / Linux KVM A/B validation matrix (`KVM vs TCG`, `Y2KBOX_NO_HX87=1`/`Y2KBOX_NO_HX87_JIT=1`/`Y2KBOX_NO_SSE_FAST=1`, synchronized guest D3D9 trace); documentation-only, no speculative code changes. See Session 203 in `WORKLOG.md`.

## Session 204
- **Session 204 — T35 (JOTR) A/B #2 & synchronized A/B #3 analysis + expanded x87 & SSE/SSE2 CI verification suites (`5710f834`):** confirmed missing water reproduced under A/B #2 (`Y2KBOX_NO_HX87=1 Y2KBOX_NO_HX87_JIT=1 Y2KBOX_NO_SSE_FAST=1`) and twice in synchronized A/B #3 (`144044` F46/F97 + 67,579-line `y2kbox_d3d9_trace.txt` with `0` D3D9 errors), ruling out opt-in FP fast paths, D3D9 failures, backbuffer parity, cubemap pass, `bad_bounds`, and camera jitter; always-on TCG/i386 audit found no defects. Expanded `xp/x87verify/` (`110 -> 129` ops, `70 -> 85` audited x87 mnemonics, `41,136` CI cases: all 8 `FCMOVcc`, 11 `FI*` arith, 4 `FICOM*`, self-aliasing, `FCOMI->FCMOV`, `FNSTSW->SAHF`), expanded `xp/sseverify/` (`117 -> 123` ops, `180 -> 181` audited SSE/SSE2 mnemonics, `23,609` CI cases, `exact_diffs=0` vs Xeon ref: mem-operand FP arith/cmp, immediate shifts, self-aliasing/mem T04 shuffles, 8-reg `xmm_cache` pressure, SSE1/SSE2 MMX incl. `PSHUFW`), and added `hx87_fast`/`hx87_jit`/`sse_fast` to `Y2KBOX-PROF-STATUS`. Local x86-64/IA-32/Win64 builds, `check_hw_asm.sh`, native HW runs, and NASM audits passed; hosted CI and Linux KVM vs. Windows TCG A/B pending. See Session 204 in `WORKLOG.md`.

## Session 205
- **Session 205 — T35 (`test/mmx-and-extended-fp-verification`) dedicated MMX two-stage CI suite, extended x87/SSE2/Unified FPU suites, and JOTR main-menu flicker `x=nan/u=nan` discovery:** built dedicated `xp/mmxverify/` two-stage verifier (`76` ops, `82` audited MMX/SSE/SSE2 mnemonics, `8,390` CI cases, `7`-probe + live-HW self-test, 32-bit Northwood PIC audit, wired into Linux & Windows CI); expanded `xp/x87verify/` (`129 -> 133` ops, `42,472` CI cases), `xp/sseverify/` (`123 -> 126` ops, `24,029` CI cases, `exact_diffs=0` vs Xeon ref), and `xp/fpuverify/` (`30 -> 31` ops, `140` mnemonics, `2,648` CI / `50,648` extended cases incl. 32-bit `PUNPCKL* m32` at `0x1FFC`/`0x1FFD` Page 1->2 edge and 8-reg `xmm_cache` bursts). Locally built, audited, and deterministically ran all 4 suites natively on `AMD EPYC 7B13` (hosted CI & XP validation pending on PR). Analyzed `155749` Base Assault capture and **`221526` JOTR main-menu background flicker**, proving **EXACTLY 2/203** frames (`CLEAR #290` `L94376` `seq=35561`, `CLEAR #366` `L119063` `seq=44865`) uploaded guest `sid=46` scrim quad vertices (`draw[2]`, `start_vertex=8`) with `x=nan..nan, u=nan..nan` (while `y`, `z`, `v` stayed intact, zero host errors/ring-wraps) immediately after Bink MMX decoding (`2/149` Bink frames vs `0/54` non-Bink; `enter_mmx` `5.93%` rank #3). T35 remains `IN PROGRESS`. See Session 205 in `WORKLOG.md`.

## Session 206
- **Session 206 — T35 (JOTR) root-cause fix: x86 TCG `CR0.TS` `#NM` / `CR0.EM` `#UD` / `CR4.OSFXSR` bypass on `EMMS` & legacy MMX/SSE ops + Ring-0 `KiTrap07` CI suite (`fix/x86-cr0-ts-nm-emms-mmx-sse`):** JOTR menu A/B captures (`144034` Default & `144852` SoftFloat-only) reproduced identical 1-frame `sid=51` `x=nan/u=nan` overlay corruption with `enter_mmx` at 5.21%, isolating an always-on i386 TCG decoder bug: `validate_cr0_exceptions()` returned early when `vex_class == 0`, silently skipping `CR0.TS` (`#NM`) and `CR0.EM` (`#UD`) on `EMMS`, `FEMMS`, `MOVQ2DQ`/`MOVDQ2Q`, `CVTPI2PS/PD`, `CVTTPS2PI/PD2PI`, `CVTPS2PI/PD2PI`, `INSERTQ`/`EXTRQ`, and `SHA*` (plus missing `HF_TS_MASK` `#NM` in `do_xsave_chk()`). Under Windows XP lazy FPU context switching, a skipped `#NM` on `EMMS` leaves `Jointops.exe`'s saved `FXSAVE` with `FTW=0xFF`, causing the next `FLD` after `KiTrap07` `FXRSTOR` to overflow the x87 stack to `QNaN Indefinite`. Fixed in `target/i386/tcg/{decode-new.h,decode-new.c.inc,emit.c.inc,fpu_helper.c}` with `X86_LEGACY_MMX`/`X86_LEGACY_SSE` classes, `X86_FEAT_MMX`, `P_00` on `0F 77`, `CR0.EM`-before-`CR0.TS` priority, and `m128` `#GP(0)` alignment; added 72-test bare-metal Ring-0 guest `xp/fpuverify/fpu_cr0_guest.asm` (wired into `run_fpu_verify.sh` for SoftFloat/Combined/KVM). Hosted CI & owner Windows XP retest pending; T35 stays `IN PROGRESS`. See Session 206 in `WORKLOG.md`.


## Session 207
- **Session 207 — T35 closed after PR #44; new P3 loading-scene investigation:** squash-merged PR #44 as `0b1a4a26`; its legacy MMX/SSE CR0 exception-gating fix and 72-test Ring-0 lazy-FPU regression guest passed hosted CI (19/21, with only unavailable physical Pentium 4 self-hosted jobs skipped). Owner Windows XP testing confirmed the T35 *Joint Operations* menu flicker and Base Assault missing-water defects are fixed; broad game testing found no regressions. Marked T35 DONE. Added T37 (P3) for two rare, independently investigated game-level loading stalls: *NFS Underground 2* replay mode (reproduced once) and *GTA: Vice City* New Game (longstanding, observed on first New Game start). Both leave the emulator responsive and can be escaped by ending the game in XP Task Manager; T33b commit `3be19a8c` prevents the NFSU2 case from deadlocking/freezing Y2KBox. Root cause remains unknown. See Session 207 in `WORKLOG.md`.

## Session 208
- **Session 208 — T10 (P2) 3D host backend completed:** accepted contributor's live Linux/KVM + Windows XP guest workload evidence in [issue #29](https://github.com/AhayriSG/Y2KBox/issues/29), including fresh logs from the latest unmodified Linux build. Linux DXVK/Vulkan guest rendering is now validated in addition to CI's headless smoke test and existing Windows owner gameplay validation. Marked T10 DONE; the reported 12–17 FPS guest-side ceiling is separate performance work, and render-thread pinning remains under T14. See Session 208 in WORKLOG.md.



## Session 209
- **Session 209 — T32 (P1) native host-x87 JIT trampoline recovery marked DONE:** PR #30 (`dc722b22`) is merged; hosted Linux/Windows builds and x87/FPU plus SSE/SSE2 verification passed. Owner has used post-T32 Windows XP builds with the recovered path enabled, with F1 Challenge and Joint Operations subsequently run without reported regressions. No controlled before/after A/B benchmark figures were collected, and no quantitative gain is claimed; benchmarks are recorded as additional evidence rather than a completion gate. Physical Pentium 4 Northwood silicon validation remains separate and was not performed. See Session 209 in `WORKLOG.md`.

## Session 210
- **Session 210 — PR #45 comprehensive i386 TCG verification expansion:** fixed three upstream QEMU i386 issues; expanded the Ring-0 architectural/lazy-FPU guest from 72 to 259 checks across 8 groups, the bare-metal architectural suite from 25 to 35 checks, and the four two-stage FP/SIMD reference suites from 125,539 to 178,473 cases. Owner tested the PR build in Windows XP and reported no regressions. Hosted CI status and physical Pentium 4 Northwood silicon validation remain distinct evidence. See Session 210 in `WORKLOG.md`.

## Session 211
- **Session 211 — Drop ATI Radeon X1300 GPU identity & add 3-mode Host-Guest Transfer controls:** removed ATI Radeon X1300 from GPU Compatibility Identity across preferences, Display Settings, VMPort GuestRPC, and Guest Tools (keeping NVIDIA GeForce 6800 GT default and Native VMware SVGA II with legacy migration for `GPUIdentity=1` / `ati-x1300`). Replaced the Host-Guest Transfer ON/OFF checkbox with three mutually-exclusive checkboxes (`OFF`, `Read-only`, `Read-write`) persisted as `HostTransferMode` (migrating legacy `HostTransferEnabled`), locking the directory picker when `OFF` and attaching Read-only mode via `vvfat` with `readonly=on` (`VIRTIO_BLK_F_RO`). See Session 211 in `WORKLOG.md`.

## Session 212
- **Session 212 — T20 follow-up: Fix cross-drive host image/folder pickers & UTF-8 path handling:** added shared `ui/y2kbox-ui-browser.{h,cpp}` across CD/DVD, Floppy, HDD (1/2), and Host-Guest Transfer pickers with Windows logical-drive quick buttons (`GetLogicalDrives()`), `Up`-to-Drives navigation from drive roots, an editable `Path:` bar (`Enter`/`Go`), trailing-separator normalization, `skip_permission_denied` sorted directory listing, and Win32 UTF-8 path conversion. Local compile and path/persistence tests passed; hosted CI and owner Windows multi-volume validation pending on PR. See Session 212 in `WORKLOG.md`.

## Session 213
- **Session 213 — Grab-only 1:1 mouse isolation, stacked top Dear ImGui menu bar, and fullscreen/85 Hz smoothness:** switched SDL2 mouse input to a strict grab-only raw 1:1 relative model (`Ctrl+Alt+G` toggles grab in both windowed and fullscreen; no click-to-grab or hover auto-grab), fully locked out Dear ImGui during grab (`y2kbox_ui_set_grabbed`), stacked the windowed top menu bar above the guest viewport (`window_h = surf_h + bar_h`, zero overlap) while removing `SDL_RenderSetLogicalSize` (fixing SDL2 fullscreen relative-delta scaling/truncation), composited guest hardware cursors into the guest viewport (eliminating host-cursor warp loops and keeping cursor aligned under ReShade geometry/bezel presets), and added a decoupled 250 Hz (`4 ms`) grabbed input poll timer with per-batch relative motion coalescing plus `8 ms` (`~125 Hz`) active display/cursor refresh. Local unit, ASan/UBSan, TSan, and headless ImGui grab-isolation checks passed; hosted CI and owner Windows XP testing pending on PR. See Session 213 in `WORKLOG.md`.


## Session 214
- **Session 214 — T37 I.G.I.-2: Covert Strike FPS optimization & D3D8 tracing fix:** diagnosed dual bottlenecks across Scene 1 (`10.4 FPS`, `19,405` `flags=0` DXVK buffer upload stalls totaling `1,004.5 ms` dominated by 360 KB index buffer `sid=12`) and Scene 2 (`11.2 FPS`, guest CPU-bound with `~6.3%+` in unaccelerated x87 helpers), plus explained empty `C:\y2kbox_d3d9_trace.txt` (I.G.I.-2 uses `d3d8.dll`, and `y2kbox_d3d_perf_attach_d3d8` ignored `d3d8_trace_enabled()`). Extended the DXVK dynamic ring buffer to both VBs and IBs with sparse `NOOVERWRITE` advances, `StartIndex` offsetting, and strict-subset `d3d9_gen_populated` backfill/fallback; added 14 x86_64 host-x87 JIT trampolines (`FI*L`, `FCOM*`, `FICOM*`) plus hardware fast paths for `fist*` and a division-free Q0.128 Taylor Horner speedup for `x87_trig_eval_128`; fixed D3D8 trace-only attachment and added `test_vmsvga_buffer_ring` to `run_concurrency_verify.sh`. Hosted Linux + Windows CI 100% green; owner Windows XP validation showed zero regressions, broad cross-game improvement, Scene 1 `10.40` → `15.00 FPS` (`+44.2%`, `flags=0` stalls `19,405` → `0`, `d3d9_draw_resource` `-94.1%`, `x87_trig_helper` `3.37%` → `0.44%`), and Scene 2 `flags=0` `2,711` → `0` / `fifo_run` `-36.8%` / `qemu_c` `17.7%` → `12.7%` (raw `9.60` vs `11.20 FPS` under `+6.5%` heavier framing/guest CPL3 load). Merged via PR #50. See Session 214 in `WORKLOG.md`.
## Session 215
- **Session 215 — T38 I.G.I.-2 FPS optimization Part 2:** added host-x87/SSE2 JIT paths, DXVK disjoint ring-wrap sparse `DISCARD`, and T37-aligned verification coverage; initial Guest D3D trace hook expansion was unsuccessful. See [Session 215 in `WORKLOG.md`](WORKLOG.md#session-215--t38-igi-2-fps-optimization-part-2-x87sse2-jit-trampolines-dxvk-disjoint-ring-wrap-sparse-discard-guest-d3d-trace-diagnostics).

## Session 216
- **Session 216 — PR #53 verification and I.G.I.-2 trace follow-up:** added per-operation host-x87/SSE2 CI gates and further Guest Tools hook attempts; owner re-test still produced no useful I.G.I.-2 D3D telemetry, so guest-side tracing is paused. See [Session 216 in `WORKLOG.md`](WORKLOG.md#session-216--pr-50pr-53-host-x87--sse2avx-ci-gates-t37-handoff-rule-ldrloaddllddraw7-trace-fix-and-a99cef7-scene-1-analysis).


## Session 217
- **Session 217 — PR #53 merged:** recorded merge commit `20ddae454c47bdf7c4c2bb33aaab3289eae9636e` and the owner's Windows XP regression disposition for core-code commit `25e77fc` (no regressions in other games reported). T37 remains open pending assessment of I.G.I.-2 performance; guest D3D tracing remains paused. See [Session 217 in `WORKLOG.md`](WORKLOG.md#session-217--pr-53-merged-igi-2-optimization-follow-up-and-owner-xp-regression-disposition).
