# Y2KBox Diagnostics

This document explains how to capture host-side diagnostic logs and performance information, use Guest Tools for Direct3D diagnostics, and collect supporting files for investigation.

## Capturing diagnostic logs and performance information

Y2KBox uses **Detailed** capture mode by default. CDVD-ATAPI remains an independent tracing option.

The command-line equivalent is `-y2kboxdebugmode on`. The legacy values `simple` and `detailed` are accepted as aliases. The internal mode identifier is `Y2KBOX_DIAGNOSTIC_DETAILED`. Older `preferences.ini` diagnostic values (`0`, `1`, and `2`) are migrated automatically.

**Detailed capture** records diagnostic events and performance information for a short, reproducible interval:

- Press **Ctrl+Alt+L** to start a capture. Y2KBox automatically stops it after **5 seconds**.
- To stop it earlier, release the hotkey keys and press **Ctrl+Alt+L** again.
- The capture is streamed directly to a timestamped `y2kbox-log-YYYYMMDD-HHMMSS.log.gz` file in the launch working directory. Existing files are not overwritten.
- A background writer uses a 1 MiB chunk buffer and zlib `wb1` compression, so log compression does not require a separate post-capture compression step.
- Y2KBox saves one `.png` snapshot of the guest CPU display surface alongside the log. It is a single snapshot, not a sequence of frames. The PNG is unavailable in builds configured without libpng or Pixman, and snapshot creation can fail; check the `Y2KBOX-DIAG pixel_snapshot_result` record.
- Incidental raw stderr output is included between `Y2KBOX-STDERR-BEGIN` and `Y2KBOX-STDERR-END` markers in the capture.
- On stop, the log receives `Y2KBOX-LOG-OVERHEAD*` metrics describing the diagnostic logger's own impact.

VMVGA D3D9 state snapshots are emitted per context. The first snapshot can contain a full state (`mode=full`); subsequent snapshots use lossless deltas (`mode=delta`), and unchanged state is identified with `unchanged=1`. This reduces repeated log volume without discarding state changes. The capture also keeps the VMVGA BQL-release and lockless `SVGA_REG_SYNC` paths active.

The hotkey enables the relevant VMVGA, VMPort GuestRPC, vdagent, and performance diagnostics only for the selected capture interval. These streams remain disabled between captures. No separate `-trace "vdagent*"` option is needed. Do **not** use shell-level `2> y2kbox-log.log` redirection with this feature: it redirects stderr before QEMU starts and defeats interval capture.

**Performance guidance:** Detailed mode is designed to keep diagnostic overhead low, and the log reports that overhead explicitly. Use the captured `PERFSTATS` together with the `Y2KBOX-LOG-OVERHEAD*` records when evaluating performance; do not assume that any instrumented capture is a perfectly uninstrumented baseline. For comparisons, reproduce the same game scene, resolution, settings, and similar capture conditions.

**Helping optimize games:** Share the Detailed `.log.gz` file and its PNG screenshot, and describe the game, scene, resolution, settings, and reproduction steps. The performance records can help locate execution cost, while event traces and state snapshots can help diagnose graphics or rendering problems. Developers or an LLM-assisted coding agent can add targeted profiling counters if the existing statistics do not cover the suspected bottleneck.

**CDVD-ATAPI tracing** is independent of Detailed capture. Select **CDVD-ATAPI** in Settings → System, or launch with `-y2kboxdebugmode cdvd-atapi`. Its internal diagnostic value is `3`. Tracing starts with the VM's first boot and continues until Y2KBox exits. It writes `atapi.log` beside the Y2KBox executable. It does not use Ctrl+Alt+L and does not create a timed capture.

**Guest CD-ROM differential probes (`cdcmp` / `cdcmp2`):** For Windows XP disc-check or CD copy-protection issues, Y2KBox includes prebuilt 32-bit guest probes in [`tools/cdcmp`](../tools/cdcmp/cdcmp.c) and [`tools/cdcmp2`](../tools/cdcmp2/README.md) (`cdcmp.exe` and `cdcmp2.exe`). Mount the same disc image in Y2KBox and a reference virtual drive, run `cdcmp2.exe D: E: > out2.txt` inside Windows XP, and attach `out2.txt` with each drive's role identified. See [`tools/cdcmp2/README.md`](../tools/cdcmp2/README.md) and the [T20a CD copy-protection diagnostic guide](T20A_CD_COPY_PROTECTION_DIAGNOSTICS.md) for full instructions.

**Guest graphics diagnostics (Y2KBox Guest Tools):** The **Enable D3D telemetry** checkbox in `Y2KBoxTools.exe` enables guest-to-host frame-time telemetry for Direct3D 8/9 and DirectDraw 1–7, including frame-time percentiles, plus the D3D9 and DirectDraw API/startup tracers and sparse D3D8 API tracing. It sets the guest telemetry flag and creates `C:\y2kbox_d3d9_trace.txt` as the shared opt-in API-trace trigger. D3D8 failure/slow-call records are written separately to `C:\y2kbox_d3d8_trace.txt` when generated. Enable it before launching the game.

1. For convenient repeated access, copy the **entire** Y2KBox Guest Tools folder to the Windows XP Desktop. Keep `Y2KBoxTools.exe` and `y2kbox_gpu.dll` together so you do not need to mount the Guest Tools disc every time.
2. Update Guest Tools whenever you update Y2KBox. For a clean reinstall, use **Uninstall**, reboot Windows XP, then install/update using the latest Guest Tools package.
3. Open `Y2KBoxTools.exe` and tick **Enable D3D telemetry**. Launch the affected game and get to the scene where the problem occurs.
4. While in that scene, start the host-side **Detailed** capture with **Ctrl+Alt+L**, then reproduce the issue.
5. Exit the game. First collect the **guest-side files inside Windows XP**:
   - `C:\y2kbox_d3d8_trace.txt` — bounded D3D8 failed-call and sampled slow-call records (may be absent if no call crosses the failure/slow threshold). Records include PID/process creation time, executable, thread ID, latest Present sequence, method, cycles and HRESULT.
   - `C:\y2kbox_d3d9_trace.txt` — guest-side D3D9 and DirectDraw 1–7 API/startup trace records, parameters, and relevant HRESULTs.
   - Any logs generated by the game itself. Check the game's installation directory and Windows XP user folders such as `My Documents` / `Documents`.
6. Separately, on the **host**, collect the matching `y2kbox-log-*.log.gz` Detailed capture and its PNG snapshot from the same directory as the Y2KBox executable on the host PC. These files are not inside Windows XP.
7. After copying the logs, untick **Enable D3D telemetry** to set the VMPort telemetry flag to 0 and remove the D3D9 trigger file `C:\y2kbox_d3d9_trace.txt`. The generated D3D8 trace output remains on disk. Exit all games before disabling so trace files are not still in use.

**Buffered device-initialization detail:** The host retains each one-shot D3D device-init record until matching frame telemetry arrives during a Detailed capture, the 32-entry pending queue needs to evict its oldest record, or the VM resets. There is no time-based expiry, so a tester can spend 13 minutes (or longer) reaching the affected scene before starting capture. Records are matched by process ID, executable name, and the process creation timestamp reported by Windows, preventing a reused PID from matching a later instance. Launching F1 Challenge and then Vice City will not attach F1 Challenge's initialization record to Vice City's capture.

The checkbox creates the shared trace trigger automatically. The existing manual trigger remains supported: create an empty `C:\y2kbox_d3d9_trace.txt` to enable D3D9 and DirectDraw 1–7 API/startup tracing without using the checkbox. This trigger alone does not enable frame-time telemetry. To enable telemetry independently when the host flag is unset, create `C:\y2kbox_d3d_telemetry.txt`; an explicit host 0/1 takes precedence. Sparse D3D8 tracing requires both the trace trigger and guest D3D telemetry to be active.

**Guest Direct3D 8/9 and DirectDraw 1–7 frame-time telemetry:** During an active host Detailed capture, each running D3D8/D3D9 or DirectDraw game adds a `y2kbox-telem` line about every second to `y2kbox-log-*.log.gz` with per-frame averages (in RDTSC kilocycles) of total frame time (Present to Present), D3D submission time, Present time, Lock stalls on `D3DPOOL_DEFAULT`/render-target/dynamic resources, plus draw calls per frame and the vertex processing mode (`hw`/`sw`/`mixed`). Under TCG (Windows hosts) RDTSC is virtual time, so compare values with each other rather than with wall-clock cycles.

Additional `y2kbox-telem-stage` lines report inclusive per-interval call counts/total kilocycles for draw (`d`), render state (`s`), texture state (`x`), resource creation (`r`), Lock (`l`), Present (`p`), Reset (`z`), BeginScene (`b`), EndScene (`e`) and Unlock (`u`, observed for resources covered by the existing Lock hooks) for both D3D8 and D3D9. Nested API calls can overlap, so stage totals are attribution clues, not mutually exclusive CPU buckets. `y2kbox-telem-frameq` reports P50/P90/P95/P99 Present-to-Present intervals over up to 128 samples per API, plus `max_kc`, `hitch2x` and `hitch3x`. Hitch counts are samples strictly above 2x/3x the window P50; `seq` is the latest Present sequence. Stage, draw, resource, lock, submission and VP records also carry the current sequence for their API; CPU records carry both `seq8` and `seq9`. These are guest RDTSC values, not calibrated wall-clock times (and are virtual time under TCG).

`y2kbox-telem-draw` reports per-second draw-call/primitive counts by primitive type: `pt` point list, `ll` line list, `ls` line strip, `tl` triangle list, `ts` triangle strip, `tf` triangle fan, and `other` for unknown types. Each value is `calls/primitives`.

`y2kbox-telem-resource` reports successful/failed creation counts per second for the currently hooked 2D texture (`tex`), render-target/offscreen surface (`surf`), vertex buffer (`vb`), and index buffer (`ib`) creation paths. The `r` stage retains aggregate creation-call timing. Resource destruction/lifetime counts are not included in this increment.

Additional `y2kbox-telem-lock` lines break observed lock attempts and cycles down by API, vertex buffer (`vb`), index buffer (`ib`) or texture/surface (`ts`), and DISCARD (`d`), NOOVERWRITE (`n`), both (`b`) or neither (`o`); each value is `count/cycles`. These lines are explicitly partial: unhooked resources are omitted, all pools seen through a hooked vtable are included, and concurrent or nested timings may overlap. The original `lock_kc`/`locks` fields use a fixed pointer table whose collisions and stale addresses can also cause omissions or misclassification.

`y2kbox-telem-cpu` reports process CPU, total guest-system CPU, thread count and the three busiest game threads. Values use tenths of one guest vCPU (`1000` = 100%); `valid` and `system_valid` indicate whether the interval delta is available. `top1`/`top2`/`top3` are `thread-id:cpu_x10`; the telemetry flusher thread is excluded from ranking. `scan=1` means the thread snapshot succeeded.

`y2kbox-telem-cpu-detail` adds kernel/user CPU accounting for the game process, total guest system and busiest thread: `pk`/`pu`, `sk`/`su` and `topk`/`topu`. Values are tenths of one guest vCPU (`1000` = 100%). These are Windows CPU-time accounting deltas, not instruction-level or module-level samples; a high kernel share identifies where CPU time was charged, not which driver routine consumed it.

`y2kbox-telem-device` reports D3D8/D3D9 cooperative-level HRESULT transitions and every Reset attempt/result, with the latest Present sequence. The one-shot `y2kbox-telem-init` record also includes CreateDevice adapter/type, focus/device window, behavior flags, presentation dimensions/format, back-buffer count, multisampling, swap effect, windowed/depth-stencil settings, flags, refresh interval and CreateDevice duration.

For DirectDraw, the frame interval is estimated from successful primary-surface Blt/Flip presentation activity; `y2kbox-telem-frameq` reports the available frame-time percentiles and hitch counts with `api=ddraw`. These are presentation-path estimates, not a guarantee that every game presents one frame through a single observed call. The DirectDraw API trace records startup (`DirectDrawCreate` / `DirectDrawCreateEx`) and sampled or failed DirectDraw 1–7 interface/surface calls in `C:\y2kbox_d3d9_trace.txt`.

For D3D8, `y2kbox-telem-vp` reports partial `GetRenderState(SOFTWAREVERTEXPROCESSING)` samples at device creation, state changes, reset, state-block application and Present. These are not per-draw execution modes; failed queries count as unknown. `y2kbox-telem-sub` breaks the existing submission bucket down into draw, SetTexture, SetRenderState and Present counts/cycles; transform and light calls are not included. Instrumentation has overhead when enabled.

For bounded DISCARD investigation, additionally create `C:\y2kbox_discard_probe.txt` before starting the game. At most one observed VB/IB DISCARD per process per second emits paired `y2kbox-telem-discard` begin/end RPC markers; match `pid/tid/id` to locate a coarse FIFO/fence/SYNC log window. Guest RDTSC and host log ordering are not a common calibrated clock, asynchronous events can interleave, and the marker RPCs perturb scheduling. The window does not establish a wait cause; samples are incomplete and markers outside the capture are lost. See the Guest Tools disc README for fields and limits.

**VMVGA vertex-buffer ring failure attribution:** The Detailed capture's final per-surface summary retains the aggregate `vb_ring_profile_allocation_failures` count and breaks it down into ring-upgrade, COM method-lookup, NOOVERWRITE Lock and Unlock failures (`vb_ring_profile_upgrade_failures`, `vb_ring_profile_method_failures`, `vb_ring_profile_lock_failures`, `vb_ring_profile_unlock_failures`). The last failure context records its stage, HRESULT when available, flags and VMVGA sequence. These are capture-only counters on existing failure paths; they do not change allocator decisions or emit a log line for every upload.

**Advanced graphics diagnostics:** Developers investigating VMware SVGA graphics issues can optionally enable `VMVGA_TRACE_DEEP_GB_UPDATE` at compile time to capture detailed successful GB-UPDATE operations. This trace is **disabled by default** because it can generate substantial logging volume. It is intended for targeted graphics investigations, not ordinary tester logging; the regular Detailed capture hotkey does not require it.
