# Y2KBox task index

This is the task overview and coordination guide. **Each task's individual file is its canonical source for the full description, status, constraints, blockers, and Resume here instructions.** Open only the task file relevant to the work.

## Task overview

| ID | Priority | Task | Status |
|---|---:|---|---|
| [T01](tasks/T01.md) | P0 | Fixed XP machine | PAUSED (parts 1, 2a, 2b done) |
| [T02](tasks/T02.md) | P0 | XP guest CPU model: SSE2 maximum | PAUSED (parts 1 and 2a done) |
| [T03](tasks/T03.md) | P0 | Hosts: Windows and Linux only | PAUSED (pass 1 done; Linux + Windows CI verified) |
| [T33](tasks/T33.md) | P0 | Independent live diagnostics process for emulator freezes | TODO |
| [T33b](tasks/T33b.md) | P0 | SVGA FIFO synchronization, BQL and SDL2 concurrency reliability | DONE 2026-12-18 (PR #41) |
| [T34](tasks/T34.md) | P0 | Shared D3D8/D3D9 reference and Y2KBox guest graphics test suite | TODO |
| [T37](tasks/T37.md) | P0 | Pentium 4 Northwood non-HT CPU compatibility verification expansion (includes related T13/T32 work and T37a) | TODO |
| [T04](tasks/T04.md) | P1 | Inline PSHUFD / PSHUFLW / PSHUFHW / PUNPCK* / PACK* / SHUFPS | DONE 2026-11-18 (implementation 746dae5; benchmark recorded df28ec6) |
| [T05](tasks/T05.md) | P1 | Remove IOMMU / SEV / SGX / TDX / VFIO call-site leftovers (preserve KVM) | DONE 2026-11-19 |
| [T06](tasks/T06.md) | P1 | Remaining pruning | TODO |
| [T07](tasks/T07.md) | P1 | Windows host build | DONE 2026-11-14 (CI green at 92dbf22, run 43695682586) |
| [T09](tasks/T09.md) | P2 | 3D: integrate qemu-vmvga (VMware SVGA II + SVGA3D) | DONE 2026-11-24 (integration committed; CI-verified; runtime acceptance tracked separately) |
| [T10](tasks/T10.md) | P2 | 3D host backend: Linux (DXVK-native + Vulkan) and Windows | DONE 2026-12-19 (Linux live guest validation documented in [issue #29](https://github.com/AhayriSG/Y2KBox/issues/29)) |
| [T16](tasks/T16.md) |  | VBoxVGA 5.2.x path | TODO (not planned; kept as fallback) |
| [T12](tasks/T12.md) | P2 | Own front end: launcher + display | DONE 2026-12-19 (PR #3; owner-tested on Windows XP guest; subsequent use confirms no outstanding T12 issues) |
| [T14](tasks/T14.md) | P1 | Threading model and thread pinning | TODO |
| [T15](tasks/T15.md) | P3 | Restore and enable VirtIO Block + Net for XP | DONE 2026-11-21 |
| [T17](tasks/T17.md) | P1 | Restore Linux KVM accelerator; keep Windows TCG-only | DONE (Linux KVM build/CI restored and real Linux/KVM runtime use confirmed) |
| [T18](tasks/T18.md) | P2 | Evaluate Windows TCG virtual-memory backend APIs | TODO |
| [T19](tasks/T19.md) | P1 | General SDL diagnostic logging capture | IMPLEMENTED (full-mode graphics-event coverage expanded; XP capture validation and Linux/Windows CI pending) |
| [T20](tasks/T20.md) | P2 | Full BIN/CUE CD-image parsing | IMPLEMENTED (BIN/CUE parser integrated; pending Linux/Windows CI and owner Windows XP runtime verification) |
| [T21](tasks/T21.md) | P2 | Verify ReShade injection compatibility | DONE 2026-11-30 (owner-tested) |
| [T22](tasks/T22.md) | P3 | Consider librashader integration | TODO (after T12) |
| [T23](tasks/T23.md) | P3 | Configurable RAM and vGPU memory presets | TODO (after T12) |
| [T24](tasks/T24.md) | P1 | Fixed-size SDL guest display window | DONE 2026-11-24 (Linux/Windows SDL CI and owner-run XP acceptance verified) |
| [T25](tasks/T25.md) | P2 | Investigate guest OpenGL support through VMware SVGA3D | PAUSED (low feasibility; awaiting independent reassessment) |
| [T26](tasks/T26.md) | P1 | Full-mode D3D9 resource and geometry diagnostics | IN PROGRESS 2026-11-25 |
| [T28](tasks/T28.md) | P2 | Guest-aware graphics diagnostics: guest/host correlated capture | IN PROGRESS. Guest-side diagnostic foundations through PR #38 are merged and owner-tested in Windows XP. The remaining core work is capture-synchronised guest signalling and guest/host frame correlation (Phases 1–2); automated workloads and regression tiers remain later follow-ups. |
| [T29](tasks/T29.md) | P3 | Guest-side API and driver-boundary tracing; targeted guest-state inspection research | IN PROGRESS. PR #32 and PR #33 established D3D9 tracing. PR #36 was merged on 2026-12-15 (merge commit [`0781f35`](https://github.com/AhayriSG/Y2KBox/commit/0781f353f1b91016d2e99010f9887bfc130e45c9)), delivering the D3D8 failure/slow-call tracing, inclusive D3D8/9 stage timing, bounded per-API frame percentiles and related telemetry described below. That merged work is part of T29's completed progress, not a reason to mark the broader research task DONE. T29 remains open for future scoped tracing increments and the conditional guest-state inspection evaluation; guest-memory inspection stays parked unless its stated evidence gate is met. |
| [T30](tasks/T30.md) | P3 | Research EAX-compatible sound card emulation | TODO (long-term; defer pending an upstream 86Box EAX-capable sound-card implementation) |
| [T31](tasks/T31.md) | P1 | Remaining x87 precision gaps (GAP-001 + GAP-005) | DONE — merged via PR #28 on 2026-12-11 (merge commit `8ea771474341577aee438f74528862324c98dbe6`; final PR head `be68011f14b0b88852e36f3ea9a78187b5b33247`). Final-head hosted CI: build run `48780463139` (6/6 jobs), x87/FPU run `48780463153`, and SSE/SSE2 run `48780463120` all succeeded; `x87verify` `37,859/37,859`, `fpuverify` `50,170/50,170`, `sseverify` `21,449/21,449`, and `cpuburn-test` `90/90`, all with zero known gaps/failures. Owner tested the latest PR build in XP and reported no regressions. Physical Pentium 4 Northwood silicon validation remains a separate hardware-validation step. |
| [T36](tasks/T36.md) | P1 | Eliminate periodic D3D stutter, mouse-movement refresh sensitivity, and 16-bit flip readback stalls | DONE — merged via PR #40 on 2026-12-17 (merge commit `e3c0f89eb19521003c621e5d5d2ace52210d8dd9`; final PR head `3506f5ad6f7c2f9d3c461634109bb2def5100235`; PR CI run `50071388738` passed 7/7 jobs). Follow-up commit `d3195104` hardened a false-positive race in `xp/bench/test_vmsvga_fifo_sync.c` observed on the branch push run `50071380676`. Owner Windows XP validation confirmed the recurring stutters are completely gone across all tested games with zero regressions (*GTA: Vice City*, *Colin McRae Rally 3*, *The Sims 2*, *DXDiag* D3D8/D3D9; *Hitman 2* Sicily text section also noticeably improved, though not fully resolved yet). |
| [T40](tasks/T40.md) | P1 | I.G.I.-2: Covert Strike FPS optimization | PR #53 was merged to `main` on 2026-12-22 as `20ddae454c47bdf7c4c2bb33aaab3289eae9636e`. The owner had already tested core-code commit [`25e77fc`](https://github.com/AhayriSG/Y2KBox/commit/25e77fc4cbbcd708d374a87ffdf752934f1dd8dc) in Windows XP and reported no regressions in other games. Keep T40 open until the I.G.I.-2 performance outcome is assessed; no new FPS result or completed performance target is claimed. |
| [T41](tasks/T41.md) | P2 | Investigate intermittent FIFA 2000.ICD Windows error | TODO |
| [T42](tasks/T42.md) | P1 | Investigate and recover Windows TCG game startup performance after PR #71 | IN PROGRESS — PR #68/71 disassembly shows inline-vs-out-of-line helper difference; safe layout candidates have not recovered game startup; profile before further source changes |
| [T43](tasks/T43.md) | P2 | Report host floating-point execution-path activity by profiler interval | DONE 2027-01-01 (PR #82; owner-tested; hosted build/test and CPU-verification gates passed) |
| [T39](tasks/T39.md) | P1 | Integrate SingleStepTests/80386 as a separate CPU architectural CI stage | TODO (deferred until upstream publishes its protected-mode test suite) |

## Queue ownership and workflow

Different coding agents may take over sequentially; this index and the individual task files are the shared task queue. Concurrent maintainer work must be deliberately coordinated.

- `WORKLOG.md` is the canonical, append-only record of session history, investigations, implementation details, measurements, and verification evidence. Keep each task file focused on its purpose, current status, important active constraints or blockers, and a concise **Resume here** instruction. Link to relevant `WORKLOG.md` session anchors; do not duplicate per-session narratives, detailed test results, benchmark data, or PR-session summaries.
- Diagnostic captures formerly stored in `logs/captures/` are in the [Y2KBox-logs historical archive](https://github.com/AhayriSG/Y2KBox-logs/tree/main/old). New investigation evidence belongs in the [Y2KBox-logs repository](https://github.com/AhayriSG/Y2KBox-logs), organized by game/application and issue. Do not add diagnostic captures back to this source repository.
- External contributors must coordinate with a maintainer before taking a tracked task. Submit work through a pull request targeting `main`; do not push directly to `main` or edit shared task files without maintainer coordination. See `CONTRIBUTING.md`.

### Claiming and working on a task

Maintainers and owner-authorized coding agents use this workflow:

1. Fetch the latest `main`, re-read this index, and inspect the complete individual task file before choosing work.
2. Claim the task by changing its `Status` field in `docs/tasks/Txx.md` to `CLAIMED by <name/session> <date>`. Update the matching status in this index in the same documentation commit. The task file's `Status` field is authoritative; the index is a navigation overview and must stay in sync.
3. Follow the repository's branch/PR or explicitly authorized direct-to-`main` workflow. Before every write, fetch the latest branch and exact file being changed. Verify that both the branch HEAD and file blob SHA still match what you inspected; if either moved, abort that write, fetch again, and reapply the change. Never force-push. Keep `main` building.
4. When done, set `Status: DONE <date> (commit <hash>)` in the task file, update the index status, and add the evidence and result to `WORKLOG.md`. Update `README.md` only if a user-facing requirement, setup step, or project fact changed; it has no task table.
5. If you are about to run out of budget, commit and push the current safe state, set the task to `PAUSED` with a precise **Resume here** note (what is done, what is next, what is broken), update the index, and record the checkpoint in `WORKLOG.md`. Never leave a claimed task silent.

Status values: `TODO`, `CLAIMED by ...`, `IN PROGRESS`, `IMPLEMENTED` (implementation complete; acceptance evidence pending), `PAUSED`, and `DONE`. `IMPLEMENTED` tasks have no known source work remaining and are not available to claim; finish their stated verification before marking them `DONE`. Priority: P0 first.

**Visual heading markers (human aid only):** 🔴 = not started (`TODO`); 🟡 = partial, claimed, in progress, paused, or implemented with verification pending (`CLAIMED`, `IN PROGRESS`, `PAUSED`, `IMPLEMENTED`); 🟢 = fully completed and verified (`DONE`). Keep the full canonical status in the plain-text `**Status:**` field immediately below every task heading. The heading marker and its label are redundant display aids, never the source of truth. `IMPLEMENTED` remains yellow until acceptance evidence is complete and the task becomes `DONE`.
