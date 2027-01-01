# Y2KBox active session context

> **Purpose:** A short, replaceable handoff for the next coding-agent session. This file is not a worklog, task tracker, or second project handoff. Individual files under `tasks/` are authoritative for task status and resume instructions; `TASKS_INDEX.md` provides the overview; `WORKLOG.md` is the canonical detailed history; `WORKLOG_INDEX.md` is the topic-based navigation aid into `WORKLOG.md`; `HANDOFF.md` contains durable project context, constraints, and operating rules.

## Read this first

1. Read `AGENTS.md` and the applicable tool-specific instructions (`CLAUDE.md` or `GEMINI.md`).
2. Read this file for the current focus, then read the relevant individual task file under [`tasks/`](tasks/) (use [`TASKS_INDEX.md`](TASKS_INDEX.md) to find it).
3. Consult [`HANDOFF.md`](HANDOFF.md) for project-wide constraints and [`WORKLOG_INDEX.md`](WORKLOG_INDEX.md) only when a task needs historical context.
4. Verify current `main`, task status, source state, and CI evidence before acting. Do not treat this summary as more authoritative than the current repository.
5. At the end of a genuinely new coding-agent work session, append its detailed record to `WORKLOG.md` and update the relevant `tasks/Txx.md` file and its status row in `TASKS_INDEX.md`. Refresh this file only if the next session's immediate priorities or resume instructions materially change. **Never append numbered session histories here and never copy the worklog into this file.**

## Current project baseline

- Repository: [`AhayriSG/Y2KBox`](https://github.com/AhayriSG/Y2KBox), primary branch `main`.
- Windows XP guest target remains the fixed Pentium 4 Northwood-class, non-HT, one-vCPU contract. Linux product runtime is KVM-only; Windows product runtime is TCG-only.
- Performance work targets Windows TCG. Linux TCG timings are not a product-performance target.
- The standard CI and CPU-verification coverage are described in `HANDOFF.md` and the relevant task entries. Do not infer game compatibility from a green unit test or CI run alone.
- Follow `AGENTS.md` and `HANDOFF.md` for authorization, build/test, Git, branch, PR, and owner-validation rules. Do not start builds, benchmarks, or runtime tests without the required authorization.

## Current investigations and next actions

The task queue is the source of truth. These are the current resume points, not a duplicate of each task's full scope.

**T43 — PR #82 live FP/MMX interval logging (DONE).** Owner tested the Windows XP capture and confirmed the live interval logging works. Hosted Linux/Windows build/test, Guest Tools, strict CPUBurn, and x87/SSE verification gates passed; physical Northwood reference jobs were skipped. Codacy's 14 minor findings are recorded in [T43](tasks/T43.md) and [WORKLOG Session 234](WORKLOG.md#session-234--t43-accepted-after-owner-windows-xp-validation). No further T43 action is pending.

1. **T42 — Windows TCG game startup performance after PR #71 (IN PROGRESS / findings documented in draft PR #81).** The owner reports PR #68 loads Counter-Strike substantially faster than the safe PR #81 build; AC:DN startup was reported at roughly 3–4 seconds on PR #68 versus 8–9 seconds on PR #71, and Midtown Madness is also slower after PR #71. Tested safe PR #81 predicate/layout variants did not recover performance. Access counters show page-1 direct accesses dominate and cross-RAM fallbacks are rare. Windows UCRT64 disassembly shows PR #68 inlined access helpers while PR #71 uses an out-of-line access_ptr() call, but removing that call in a safe candidate did not recover Counter-Strike. The available five-second PR #68 and PR #81 profiler captures cover different loading phases; PR #81 spends most of its capture waiting, so aggregate percentages are not a valid direct comparison. No root cause or safe fix is established. **Resume:** use the recorded evidence in [T42](tasks/T42.md) and [WORKLOG Sessions 235–247](WORKLOG.md#sessions-235247--t42-windows-tcg-startup-investigation-findings); do not repeat the already failed layout experiments without new evidence.

2. **T40 — I.G.I.-2: Covert Strike performance (IN PROGRESS).** PR #53 is merged. The owner tested the core-code commit in Windows XP and reported no regressions in other games, but no new I.G.I.-2 FPS result or completed performance target is established. **Resume:** assess the merged build with a comparable I.G.I.-2 workload/capture. Guest-side D3D tracing is explicitly paused; do not add hooks or make API identification a completion requirement without new independent evidence. See [T40](tasks/T40.md) and [WORKLOG Sessions 214–217](WORKLOG.md#session-214--t37-igi-2-covert-strike-fps-optimization-dxvk-vbib-ring-sparse-advances-x87-jitfast-paths--d3d8-tracing-fix).

3. **T13e-F1 — F1 Challenge '99-'02 crowded-grid performance (IN PROGRESS).** The earlier general FlatView scene-transition bottleneck is fixed; this is a distinct residual workload. **Resume:** obtain fresh, comparable Windows TCG profiling for the crowded-grid scene, inspect the complete PERFSTATS/profiler records, and isolate a repeatable hotspot before changing source. Keep FIFA 2003 residual hitches separate. Do not widen deferred-update batching or change guest-visible update ordering without evidence. See [T13 in `tasks/T37.md`](tasks/T37.md#t13-p1-windows-tcg-performance-for-all-guest-instruction-classes) and the T13 performance history in `WORKLOG.md` / `WORKLOG_INDEX.md`.

4. **T26 — Full-mode D3D9 resource and geometry diagnostics (IN PROGRESS).** The diagnostic implementation has been expanded, but acceptance is not complete. **Resume:** owner-run Full/Detailed capture validation of the remaining diagnostic usefulness (including the Joint Operations texgen/cube-map evidence where still relevant) and required Linux/Windows CI. Keep this diagnostic follow-up separate from the already-fixed NFSU2 minimap flicker and Joint Operations canopy issue. See [T26](tasks/T26.md).

5. **T28 — Guest-aware graphics diagnostics (IN PROGRESS).** Guest telemetry foundations are merged and owner-tested. **Resume:** implement and validate capture-synchronized guest signalling (Phase 1), then guest/host frame correlation (Phase 2), with owner-run XP evidence and Linux/Windows CI. Phases 3–5 remain later, separately approved follow-ups. See [T28](tasks/T28.md).

6. **T29 — Guest-side API and driver-boundary tracing (IN PROGRESS).** Existing D3D8/D3D9 tracing is delivered; further increments must each have a concrete diagnostic gap and bounded validation plan. Targeted guest-state inspection remains conditional on T28 identifying a specific unanswered question. **Resume:** do not expand tracing speculatively; first identify a real case where existing host/guest telemetry is insufficient. See [T29](tasks/T29.md).

## Implemented, paused, and deferred items to avoid reopening accidentally

- **T17 Linux KVM restoration — DONE.** Linux/KVM build and actual XP runtime use are confirmed; separate performance issues are not KVM-availability blockers.
- **T33b SVGA FIFO/BQL/SDL2 concurrency reliability — DONE.** The owner stress-tested video-mode transitions and NFSU2 replay mode without reproducing the former freezes/deadlocks.
- **T24 fixed-size SDL display — DONE.** Owner acceptance and Linux/Windows SDL CI are recorded in [T24](tasks/T24.md).
- **T19 diagnostic capture — IMPLEMENTED, acceptance pending.** Use the current [T19](tasks/T19.md) contract for the actual `simple|on` modes and remaining XP/CI validation; do not revive obsolete `off|simple|on` descriptions.
- **T25 guest OpenGL — PAUSED.** Do not prototype or test unless the owner reopens it.
- **T20a SafeDisc reverse-engineering — PAUSED by owner decision.** Do not add speculative ATAPI/timing workarounds.
- **T39 SingleStepTests/80386 integration — TODO / deferred.** The required upstream hardware-derived protected-mode corpus is not yet published. The emulator-generated companion corpus is not a substitute for that provenance requirement.
- Other TODO/PAUSED task statuses remain in `TASKS_INDEX.md` and their individual task files; this handoff is not an exhaustive task list.

## Recent worklog pointers

Use these links only when the corresponding context is needed; the full details and earlier sessions remain in `WORKLOG.md`.

- [Session 214 — I.G.I.-2 optimization (historically labeled T37)](WORKLOG.md#session-214--t37-igi-2-covert-strike-fps-optimization-dxvk-vbib-ring-sparse-advances-x87-jitfast-paths--d3d8-tracing-fix)
- [Session 215 — I.G.I.-2 follow-up (historically labeled T38)](WORKLOG.md#session-215--t38-igi-2-fps-optimization-part-2-x87sse2-jit-trampolines-dxvk-disjoint-ring-wrap-sparse-discard-guest-d3d-trace-diagnostics)
- [Session 216 — PR #50/#53 verification gates, T37 CPU-verification handoff rule and trace investigation](WORKLOG.md#session-216--pr-50pr-53-host-x87--sse2avx-ci-gates-t37-handoff-rule-ldrloaddllddraw7-trace-fix-and-a99cef7-scene-1-analysis)
- [Session 217 — PR #53 merged and I.G.I.-2 disposition (now T40)](WORKLOG.md#session-217--pr-53-merged-igi-2-optimization-follow-up-and-owner-xp-regression-disposition)
- [Session 218 — Fix DirectDraw 3/6/6.1 8-bit (`SVGA3D_P8`) screen freeze, palette invalidation, `DirectDrawCreate` hook & T33b Screen Target CI suite](WORKLOG.md#session-218--fix-directdraw-3661-8-bit-svga3d_p8-screen-freeze-palette-invalidation-directdrawcreate-guest-hook--t33b-screen-target-ci-suite)
