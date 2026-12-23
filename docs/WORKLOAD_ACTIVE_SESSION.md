# Y2KBox active session context

> **Purpose:** A short, replaceable handoff for the next coding-agent session. This file is not a worklog, task tracker, or second project handoff. `TASKS.md` is authoritative for task status and resume instructions; `WORKLOG.md` is the canonical detailed history; `WORKLOG_INDEX.md` is the topic-based navigation aid into `WORKLOG.md`; `HANDOFF.md` contains durable project context, constraints, and operating rules.

## Read this first

1. Read `AGENTS.md` and the applicable tool-specific instructions (`CLAUDE.md` or `GEMINI.md`).
2. Read this file for the current focus, then read the relevant task entry in [`TASKS.md`](TASKS.md).
3. Consult [`HANDOFF.md`](HANDOFF.md) for project-wide constraints and [`WORKLOG_INDEX.md`](WORKLOG_INDEX.md) only when a task needs historical context.
4. Verify current `main`, task status, source state, and CI evidence before acting. Do not treat this summary as more authoritative than the current repository.
5. At the end of a genuinely new coding-agent work session, append its detailed record to `WORKLOG.md` and update the relevant `TASKS.md` entry. Refresh this file only if the next session's immediate priorities or resume instructions materially change. **Never append numbered session histories here and never copy the worklog into this file.**

## Current project baseline

- Repository: [`AhayriSG/Y2KBox`](https://github.com/AhayriSG/Y2KBox), primary branch `main`.
- Windows XP guest target remains the fixed Pentium 4 Northwood-class, non-HT, one-vCPU contract. Linux product runtime is KVM-only; Windows product runtime is TCG-only.
- Performance work targets Windows TCG. Linux TCG timings are not a product-performance target.
- The standard CI and CPU-verification coverage are described in `HANDOFF.md` and the relevant task entries. Do not infer game compatibility from a green unit test or CI run alone.
- Follow `AGENTS.md` and `HANDOFF.md` for authorization, build/test, Git, branch, PR, and owner-validation rules. Do not start builds, benchmarks, or runtime tests without the required authorization.

## Current investigations and next actions

The task queue is the source of truth. These are the current resume points, not a duplicate of each task's full scope.

1. **T40 — I.G.I.-2: Covert Strike performance (IN PROGRESS).** PR #53 is merged. The owner tested the core-code commit in Windows XP and reported no regressions in other games, but no new I.G.I.-2 FPS result or completed performance target is established. **Resume:** assess the merged build with a comparable I.G.I.-2 workload/capture. Guest-side D3D tracing is explicitly paused; do not add hooks or make API identification a completion requirement without new independent evidence. See [T40 in `TASKS.md`](TASKS.md#t40-p1-igi-2-covert-strike-fps-optimization) and [WORKLOG Sessions 214–217](WORKLOG.md#session-214--t37-igi-2-covert-strike-fps-optimization-dxvk-vbib-ring-sparse-advances-x87-jitfast-paths--d3d8-tracing-fix).

2. **T13e-F1 — F1 Challenge '99-'02 crowded-grid performance (IN PROGRESS).** The earlier general FlatView scene-transition bottleneck is fixed; this is a distinct residual workload. **Resume:** obtain fresh, comparable Windows TCG profiling for the crowded-grid scene, inspect the complete PERFSTATS/profiler records, and isolate a repeatable hotspot before changing source. Keep FIFA 2003 residual hitches separate. Do not widen deferred-update batching or change guest-visible update ordering without evidence. See [T13 in `TASKS.md`](TASKS.md#t13-p1-windows-tcg-performance-for-all-guest-instruction-classes) and the T13 performance history in `WORKLOG.md` / `WORKLOG_INDEX.md`.

3. **T26 — Full-mode D3D9 resource and geometry diagnostics (IN PROGRESS).** The diagnostic implementation has been expanded, but acceptance is not complete. **Resume:** owner-run Full/Detailed capture validation of the remaining diagnostic usefulness (including the Joint Operations texgen/cube-map evidence where still relevant) and required Linux/Windows CI. Keep this diagnostic follow-up separate from the already-fixed NFSU2 minimap flicker and Joint Operations canopy issue. See [T26 in `TASKS.md`](TASKS.md#t26-p1-full-mode-d3d9-resource-and-geometry-diagnostics).

4. **T28 — Guest-aware graphics diagnostics (IN PROGRESS).** Guest telemetry foundations are merged and owner-tested. **Resume:** implement and validate capture-synchronized guest signalling (Phase 1), then guest/host frame correlation (Phase 2), with owner-run XP evidence and Linux/Windows CI. Phases 3–5 remain later, separately approved follow-ups. See [T28 in `TASKS.md`](TASKS.md#t28-p2-guest-aware-graphics-diagnostics-guesthost-correlated-capture).

5. **T29 — Guest-side API and driver-boundary tracing (IN PROGRESS).** Existing D3D8/D3D9 tracing is delivered; further increments must each have a concrete diagnostic gap and bounded validation plan. Targeted guest-state inspection remains conditional on T28 identifying a specific unanswered question. **Resume:** do not expand tracing speculatively; first identify a real case where existing host/guest telemetry is insufficient. See [T29 in `TASKS.md`](TASKS.md#t29-p3-guest-side-api-and-driver-boundary-tracing-targeted-guest-state-inspection-research).

## Implemented, paused, and deferred items to avoid reopening accidentally

- **T17 Linux KVM restoration — DONE.** Linux/KVM build and actual XP runtime use are confirmed; separate performance issues are not KVM-availability blockers.
- **T33b SVGA FIFO/BQL/SDL2 concurrency reliability — DONE.** The owner stress-tested video-mode transitions and NFSU2 replay mode without reproducing the former freezes/deadlocks.
- **T24 fixed-size SDL display — DONE.** Owner acceptance and Linux/Windows SDL CI are recorded in `TASKS.md`.
- **T19 diagnostic capture — IMPLEMENTED, acceptance pending.** Use the current `TASKS.md` contract for the actual `simple|on` modes and remaining XP/CI validation; do not revive obsolete `off|simple|on` descriptions.
- **T25 guest OpenGL — PAUSED.** Do not prototype or test unless the owner reopens it.
- **T20a SafeDisc reverse-engineering — PAUSED by owner decision.** Do not add speculative ATAPI/timing workarounds.
- **T39 SingleStepTests/80386 integration — TODO / deferred.** The required upstream hardware-derived protected-mode corpus is not yet published. The emulator-generated companion corpus is not a substitute for that provenance requirement.
- Other TODO/PAUSED task statuses remain in `TASKS.md`; this handoff is not an exhaustive task list.

## Recent worklog pointers

Use these links only when the corresponding context is needed; the full details and earlier sessions remain in `WORKLOG.md`.

- [Session 214 — I.G.I.-2 optimization (historically labeled T37)](WORKLOG.md#session-214--t37-igi-2-covert-strike-fps-optimization-dxvk-vbib-ring-sparse-advances-x87-jitfast-paths--d3d8-tracing-fix)
- [Session 215 — I.G.I.-2 follow-up (historically labeled T38)](WORKLOG.md#session-215--t38-igi-2-fps-optimization-part-2-x87sse2-jit-trampolines-dxvk-disjoint-ring-wrap-sparse-discard-guest-d3d-trace-diagnostics)
- [Session 216 — PR #50/#53 verification gates, T37 CPU-verification handoff rule and trace investigation](WORKLOG.md#session-216--pr-50pr-53-host-x87--sse2avx-ci-gates-t37-handoff-rule-ldrloaddllddraw7-trace-fix-and-a99cef7-scene-1-analysis)
- [Session 217 — PR #53 merged and I.G.I.-2 disposition (now T40)](WORKLOG.md#session-217--pr-53-merged-igi-2-optimization-follow-up-and-owner-xp-regression-disposition)
- [Session 218 — Fix DirectDraw 3/6/6.1 8-bit (`SVGA3D_P8`) screen freeze, palette invalidation, `DirectDrawCreate` hook & T33b Screen Target CI suite](WORKLOG.md#session-218--fix-directdraw-3661-8-bit-svga3d_p8-screen-freeze-palette-invalidation-directdrawcreate-guest-hook--t33b-screen-target-ci-suite)
