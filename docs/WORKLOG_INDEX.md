# WORKLOG index

This file is a topic-based navigation aid for the append-only `WORKLOG.md`.
It is not a second worklog or a source of current project status.

## How to use

1. Establish current state from `AGENTS.md`, `HANDOFF.md`,
   `WORKLOAD_ACTIVE_SESSION.md`, and the relevant individual file under `tasks/` (located through `TASKS_INDEX.md`).
2. Find the topic below and open the listed session heading(s) in
   `WORKLOG.md`. Session numbers may have follow-up subsections, and the
   numbering is not perfectly continuous.
3. Treat worklog entries as historical evidence. Check current source, tests,
   task status, and handoff decisions before relying on an old result.
4. If a topic is not mapped, search `WORKLOG.md` for a distinctive term or
   inspect its session headings. Add a mapping here when a topic becomes
   substantial; do not copy session summaries into this file.
5. Keep historical detail in `WORKLOG.md`. This index should contain only
   topic names, useful session pointers, and brief guidance on when to read them.

## Topic map

| Topic | Worklog sessions | Start here when investigating |
|---|---:|---|
| Repository bootstrap, QEMU provenance, fixed XP target and host-platform split | 1, 10–20, 28–29, 81–98, 173, 208, 210, 227 | Project structure and pruning, QEMU base, Linux KVM / Windows TCG policy, one-vCPU Northwood target, build and platform constraints |
| TCG performance, x87, MMX, SSE/SSE2 and CPU execution paths | 2–9, 19–28, 68–80, 141–153, 157, 169–174, 191–193, 205–210, 214–217 | Benchmark methodology, TCG helper costs, host-x87/SSE2 fast paths, translation-block and TLB work, measured game-performance investigations |
| CPU architectural verification and upstream correctness fixes | 175–186, 191–193, 205–210, 216 | x87/MMX/SSE/SSE2 and unified FPU verifiers, CPUBurn integration, TCG architectural gaps, CI coverage and verification limits |
| VMware SVGA / SVGA3D, DXVK, D3D8/D3D9 and guest graphics compatibility | 12, 29–32, 65–67, 99–109, 115, 138–140, 194–198, 203–207, 218–224, 226 | VMVGA integration, shader/state translation, guest API compatibility, GPU identity, rendering defects and game-specific graphics investigations |
| SVGA FIFO, GART, FlatView, BQL and display-path performance | 45–59, 68–80, 115, 140–153, 169–174, 199–202, 220 | Scene-transition stalls, FIFO servicing, memory-region transaction costs, readback/flip behavior, lock contention and display-thread performance |
| D3D9 dynamic buffers, resource uploads and draw-range handling | 68–76, 80, 115, 118–121, 129, 141–153, 194–198, 224, 226 | DISCARD / NOOVERWRITE, ring allocation, dirty-range merging, upload cadence, buffer bounds and game-specific rendering/performance behavior |
| Diagnostic capture, profiling and guest/host graphics tracing | 33–34, 49–64, 76–80, 96, 118–139, 145–146, 174, 194, 196–197 | Capture controls and lifecycle, VMVGA event traces, profiler semantics, resource/update/draw correlation, guest attribution and diagnostic overhead |
| SDL2 windowing, fullscreen, input, mouse and display lifecycle | 31–36, 60–64, 110, 114, 154–156, 201–202, 213 | Guest-resolution changes, fullscreen and cursor behavior, mouse capture, window geometry, SDL thread affinity and lifecycle reliability |
| SVGA FIFO / BQL / SDL2 concurrency and freeze prevention | 151–152, 169–171, 199–202, 218 | Lock ordering, BQL release/reacquisition, FIFO lost-wakeup races, teardown safety, SDL main-thread affinity and multi-layer stress verification |
| VirtIO Block / Net and supported guest devices | 37–44 | Source restoration, Linux host-backend build gates, default device enablement and supported pointing-device policy |
| CD/DVD images, BIN/CUE, live media and copy-protection research | 35, 158–168, 212 | Full image parsing, live disc swapping, startup media and boot priority, host-folder media, SafeDisc investigation and path handling |
| Launcher, user-managed instances and graphics/CPU identity options | 112–113, 156, 194, 211–213 | T12 instance-manager design, per-instance configuration, GPU identity choices, host/guest transfer controls and frontend input/layout changes |
| Guest OpenGL research and XP driver limitations | 99–109 | OpenGL target, Mesa/VGPU9 research, COD1 probes, XP ICD discovery and why the investigation was paused |
| F1 Challenge performance investigation | 45–47, 68–80, 115, 144 | Crowded-grid slowdown, vCPU profiling, x87/TCG hotspots, dynamic-buffer uploads and historical benchmark comparisons |
| FIFA 2003 performance and scene-transition investigation | 45, 48–59, 80, 115, 155 | Scene-transition stalls, VMVGA/DXVK timing, memory-topology costs, prior optimizations and the later freeze-mitigation reassessment |
| Need for Speed Underground 2 performance and rendering | 140–153, 157, 169–172 | Minimap flicker, in-game profiling, TCG/VMVGA optimizations, replay-mode reliability and performance regressions |
| Hitman 2: Silent Assassin rendering and performance | 66–67, 115, 151–152, 199–200, 226 | D3D8 shader compatibility, Sicily transition/readback behavior and later display-path improvements |
| Joint Operations rendering and compatibility | 138–139, 203–207 | Environment-map/glass investigation, missing-water analysis, NaN vertex data and MMX/SSE architectural fixes |
| Windows WHPX accelerator and TCG A/B testing | 227 | Restoring the fork's WHPX backend for `i386-softmmu`, the explicit `y2kbox.exe -whpx` launch override, Windows-only build checks, and the TCG-default policy |
| RTC, timer synchronization and audio/animation pacing | 225 | `-rtc clock=vm,driftfix=slew`, lost RTC IRQ 8 ticks under BQL stalls, `i8259` delivery reporting for PIC guests |
| CI workflows, agent guidance and documentation continuity | 35–36, 81–98, 111, 114–117, 175–186, 201, 205, 210, 216, 222, 227 | Markdown-only CI behavior, verification workflow design, task-status conventions, shared agent rules and handoff/documentation changes |

## Related project documents

- `TASKS_INDEX.md` — task overview, status navigation and coordination workflow; full task details are in `tasks/`.
- `WORKLOAD_ACTIVE_SESSION.md` — concise handoff for the immediate next session.
- `HANDOFF.md` — durable project context, constraints, decisions and references.
- `WORKLOG.md` — complete historical record; this index only points into it.
