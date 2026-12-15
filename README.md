<div align="center">

<img width="272" height="281" alt="Y2KBox logo (alpha)" src="https://github.com/user-attachments/assets/af59c3c3-da2c-469f-84e0-1c605ce8d1e8" alt="Y2KBox Logo" width="200" />

# Y2KBox

[![Codacy Badge](https://app.codacy.com/project/badge/Grade/d0d7875bcbfb40428c030025425f775f)](https://app.codacy.com/gh/AhayriSG/Y2KBox/dashboard?utm_source=gh&utm_medium=referral&utm_content=&utm_campaign=Badge_grade)
[![build](https://github.com/AhayriSG/Y2KBox/actions/workflows/build.yml/badge.svg)](https://github.com/AhayriSG/Y2KBox/actions/workflows/build.yml)
[![License](https://img.shields.io/badge/License-GPLv2-blue.svg)](https://github.com/AhayriSG/Y2KBox/blob/main/LICENSE)
</div>

Y2KBox is a QEMU fork built to bring back the Windows XP gaming experience, with
3D acceleration and a performance target inspired by a mid-to-late 2000s PC.

The goal isn't to turn XP into a modern gaming powerhouse running everything at
1080p and 144 Hz. It's to deliver a reasonably fast, compatible virtual PC that
can run most games from the Windows XP era with the kind of performance and
experience you'd expect from the hardware of that time.

Y2KBox also isn't intended to be a cycle-accurate, low-level hardware emulator.
Projects such as 86Box already serve that cycle-accurate emulation purpose
exceptionally well for earlier PC eras, thanks to the dedication and talent of
their contributors.

## Contribution

### Want to help your favorite game run better?

You don't need to be an emulator developer to help improve Y2KBox. If you have a favorite Direct3D 8 or Direct3D 9 game, you can help us investigate graphics glitches, compatibility problems, and performance issues by capturing diagnostic logs and sharing them with an AI coding agent.

**The basic workflow is simple:**

1. **Connect this repository to an AI coding agent** with your GitHub account linked.

2. **Prepare Guest Tools.** Copy the entire Guest Tools directory to your Windows XP desktop, keeping the executable and its DLLs together. Make sure you're using the Guest Tools version that comes with your current Y2KBox build.

3. **Enable guest graphics diagnostics.** Open Guest Tools and enable its D3D telemetry checkbox. This enables guest-to-host D3D8/9 telemetry, the D3D9 startup/API trace, and sparse D3D8 API tracing. The D3D9 trace is saved inside Windows XP at `C:\y2kbox_d3d9_trace.txt`; D3D8 failure/slow-call records are written to `C:\y2kbox_d3d8_trace.txt` when generated.

4. **Launch your game and reproduce the issue.** Once you reach the affected scene, press **Ctrl+Alt+L** to start a **5-second Detailed capture**. It stops automatically; you can also stop it early by pressing Ctrl+Alt+L again after releasing the keys. Y2KBox saves a compressed `.log.gz` file and one `.png` screenshot of the guest display surface.

5. **Collect the diagnostic files.** After exiting the game, collect the guest-side D3D8 trace (if generated) from `C:\y2kbox_d3d8_trace.txt` and the D3D9 trace from `C:\y2kbox_d3d9_trace.txt`. If the game produces its own diagnostic logs or crash reports, collect those too; these are optional and depend on the game. Separately, collect the host-side `.log.gz` file and `.png` screenshot from the same directory as `y2kbox.exe`. Guest-side traces are separate files and are not automatically included in the host log. Once you've collected everything, disable the D3D telemetry checkbox in Guest Tools. This disables guest telemetry and removes the D3D9 trigger file; the D3D8 trace output remains available to collect.

6. **Share the files with your AI coding agent.** Provide the host Detailed capture, its matching screenshot, and the guest-side diagnostic files. Describe the problem clearly, including what you expected to happen and what actually happened. The host log includes performance statistics and reports the diagnostic logger's own overhead, helping the agent account for the capture's impact when analyzing performance.

7. **Provide a visual reference if possible.** A screenshot showing how the same scene is supposed to look can help the agent understand the difference. You can even use a screenshot taken from a YouTube video, but mention that it comes from YouTube. Video compression, color grading, and other processing may affect the colors and image quality, so it may not be an exact visual reference.

8. **Mention VMware results if available.** If you know whether the same issue occurs in VMware, include that information. This can help identify a potential guest SVGA driver issue.

9. **Test proposed fixes.** If the agent proposes a fix in a pull request, test the new build in the same scene and capture the diagnostics again. Comparing the results helps determine whether the issue is fixed or whether further investigation is needed.

[Full steps are explained here](https://github.com/AhayriSG/Y2KBox#how-do-i-capture-diagnostic-logs-and-performance-information).

### Contributors and coding agents

Start with [AGENTS.md](AGENTS.md), the shared repository policy for Claude, Gemini, Codex, and other agents. For a fresh session, read only the onboarding sections of [HANDOFF.md](HANDOFF.md), the task overview and relevant entry in [TASKS.md](TASKS.md), [WORKLOAD_ACTIVE_SESSION.md](WORKLOAD_ACTIVE_SESSION.md), and [WORKLOG_INDEX.md](WORKLOG_INDEX.md). Consult only relevant sections of the append-only [WORKLOG.md](WORKLOG.md); never load the full archive by default. [CLAUDE.md](CLAUDE.md) and [GEMINI.md](GEMINI.md) are short tool-specific entrypoints.

At handoff, append the session to the worklog and add its concise summary to the rolling ten-session file. The Claude Code Stop hook enforces that summary; it does not apply to other agents.

External contributions should follow [`CONTRIBUTING.md`](CONTRIBUTING.md): submit a pull request targeting `main` and wait for the required CI checks and maintainer review before merging. Direct pushes to `main` are reserved for maintainers and explicitly owner-authorized agents.

## Fixed target

- **Guest OS:** 32-bit Windows XP.
- **Guest memory:** 2048 MiB, assigned automatically; there is no RAM setting in the
  current build.
- **Guest CPU:** xp-p4 (Pentium 4 Northwood class), with SSE2 as the maximum exposed
  instruction set; exactly 1 vCPU (uniprocessor). Multi-vCPU/SMP configurations are not
  supported.
- **Guest 3D APIs:** Direct3D 9.0c with Shader Model 3.0 as the maximum advertised
  shader model. OpenGL 1.1 is the baseline target, with OpenGL 2.1 as the maximum
  target. OpenGL support is not currently implemented and remains a **low-probability
  research objective**. The standard Windows XP VMware display-driver path appears
  to expose only Microsoft's GDI Generic software renderer. Alternative approaches,
  potentially including guest-side application-local wrapper DLLs, have not yet
  been proven viable. A different solution may exist and remains open to investigation.
  Direct3D 10/11, Shader Model 4.0 or newer, and OpenGL versions newer than 2.1
  are outside the guest-facing graphics target. Host-side rendering may use
  newer APIs internally.



| Windows XP SP3 Desktop (ACPI PC HAL)<br/>VMware SVGA II (Experimental) | F1 Challenge '99-'02 | Joint Operations: Typhoon Rising 1.4.3.0
| :---: | :---: | :---: |
| <img src="https://github.com/user-attachments/assets/adcae51d-6939-4ed8-8e61-9a98fa4d94ce" width="310" alt="Windows XP SP3 desktop running in Y2KBox"><br/><img src="https://github.com/user-attachments/assets/c36efbb4-8e7e-457c-b253-115691552d9f" width="310" alt="VMware SVGA II in Y2KBox (Experimental)"> | <img src="https://github.com/user-attachments/assets/ee1ba790-3550-4cbe-a479-358a126f7378" width="310" alt="VMware SVGA II and F1 Challenge '99-'02 in Y2KBox"><br/><img src="https://github.com/user-attachments/assets/034245a2-0ba9-4eb8-80d0-b4a3779c543e" width="310" alt="VMware SVGA II and F1 Challenge '99-'02  in Y2KBox"> | <img src="https://github.com/user-attachments/assets/59ad794a-ad31-49a6-a209-9beaef453098" width="310" alt="VMware SVGA II and Joint Operations Typhoon Rising  in Y2KBox"><br/><img src="https://github.com/user-attachments/assets/70f54da1-c64d-41ed-975f-5ea3da77173f" width="310" alt="VMware SVGA II and Joint Operations Typhoon Rising in Y2KBox">



## Download & Usage

Build-triggering CI runs upload Linux and Windows builds as Actions Artifacts.
Documentation-only commits that change only `.md` files intentionally skip the
Linux and Windows jobs entirely, so those runs produce no binaries or artifacts.
Any non-Markdown change and manual workflow dispatch run the full build and artifact
pipeline. Open the [latest successful build run](https://github.com/AhayriSG/Y2KBox/actions/workflows/build.yml)
and choose the latest successful run where the Linux and Windows jobs completed (a Markdown-only run shows those jobs as skipped), then download the artifact for your platform:

- Linux: `y2kbox`, `pc-bios/`, and bundled `dxvk-native` 3.1.1 `.so.0`
  libraries for SVGA3D.
  - Launch with KVM (`-accel kvm`) and make sure `kvm.enable_vmware_backdoor=1` is enabled on the host kernel module (`y2kbox` warns at startup if `/sys/module/kvm/parameters/enable_vmware_backdoor` is disabled).
  - Linux binaries require the usual shared libraries from your distribution, including glib2, pixman, libslirp, libfdt, SDL2, and Vulkan (`libvulkan1`, plus `mesa-vulkan-drivers` for lavapipe software fallback).
- Windows: `y2kbox.exe`, `pc-bios/`, and the required runtime DLLs, including
  SDL2-compat runtime DLLs (`SDL2.dll` and its dynamically loaded `SDL3.dll` dependency; Y2KBox still uses the SDL2 API), plus the inbox Windows `d3d9.dll`/`d3d11.dll` by default or optional DXVK Windows DLLs placed beside `y2kbox.exe`.

When you launch **Y2KBox**, open the integrated **Usage Guide** and follow its
step-by-step instructions. It explains how to configure a virtual hard disk and
installation media, install Windows XP with the required VirtIO drivers, restore
the normal boot priority, and install the VMware SVGA display driver.

Y2KBox saves your options in `preferences.ini` alongside the application,
so your configuration is remembered and remains portable.

### Command-line options

These options can be passed when launching Y2KBox:

| Argument | Description |
| --- | --- |
| `-f` | Start fullscreen for this launch without changing the saved fullscreen preference. |
| `-y2kboxdebugmode on` | Enable the unified Detailed diagnostic capture mode. Legacy values `simple` and `detailed` are also accepted as aliases. |
| `-y2kboxdebugmode cdvd-atapi` | Enable separate CD-ROM ATAPI tracing from startup and write `atapi.log` beside Y2KBox. |

### Launching with a frontend (LaunchBox / ES-DE)

Y2KBox accepts two media arguments for game-library frontends that pass the
selected ROM/image path to the emulator:

- `-cdvd <path>` — mount the specified disc image in the CD-ROM drive at startup
  (typically an `.iso`).
- `-fd <path>` — mount the specified floppy image in the floppy drive at startup
  (including `.vfd`).
- `-fd2 <path>` — mount the specified floppy image in a second floppy drive (B:)
  at startup. This also turns the second floppy drive on for that launch.

These arguments override the corresponding saved media selection for that launch;
they do not change `preferences.ini`. You can use both together. Quote paths that
contain spaces.

For example, set the emulator's command-line parameters in LaunchBox or ES-DE to:

```text
-cdvd "%1"
```

For a floppy-based title, use:

```text
-fd "%1"
```

## FAQ

### What are the host requirements?

- **CPU ISA:** x86-64-v3 is the minimum. Older ISA levels are not supported.
- **Windows:** Windows 10 version 1803 (build 17134) or newer is strongly recommended. Version 1803 is the baseline we are targeting for future Windows TCG memory-management work, including potential use of newer virtual-memory APIs. It may become a formal minimum as those optimizations mature. Earlier Windows versions are not the target for future compatibility work.
- **Linux:** KVM is mandatory, and the user must have permission to access `/dev/kvm`. There is no supported Linux TCG fallback. Because guest VMware SVGA/vmport backdoor calls go through KVM, enable the host kernel parameter `kvm.enable_vmware_backdoor=1` (for example, add `options kvm enable_vmware_backdoor=1` to `/etc/modprobe.d/kvm.conf` and reload `kvm` / reboot; verify with `cat /sys/module/kvm/parameters/enable_vmware_backdoor`).


### Which display device and output does Y2KBox use?

- `vmvga` (VMware SVGA II + SVGA3D, with `vgabios-vmware.bin`) is the default display device with **128 MiB framebuffer VRAM** plus a separate **512 MiB 3D surface-memory budget**, with full Windows XP hardware acceleration. The framebuffer size is the local VRAM exposed through BAR1; the surface-memory budget is separate and is not additional `dxdiag` dedicated/display memory. The 32-bit Windows XP VMware XPDM driver (`vmx_svga.sys` 12.01.08) reports at most **128 MiB** of adapter VRAM (`SVGA_VRAM_MAX_SIZE`).
- Interactive display output uses **SDL2** (`-display sdl`; VNC support is disabled, while `-display none` remains for headless checks). The integrated Dear ImGui frontend is the normal user interface.

### How do I capture diagnostic logs and performance information?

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

**Guest CD-ROM differential probes (`cdcmp` / `cdcmp2`):** For Windows XP disc-check or CD copy-protection issues, Y2KBox includes prebuilt 32-bit guest probes in [`tools/cdcmp`](tools/cdcmp/cdcmp.c) and [`tools/cdcmp2`](tools/cdcmp2/README.md) (`cdcmp.exe` and `cdcmp2.exe`). Mount the same disc image in Y2KBox and a reference virtual drive, run `cdcmp2.exe D: E: > out2.txt` inside Windows XP, and attach `out2.txt` with each drive's role identified. See [`tools/cdcmp2/README.md`](tools/cdcmp2/README.md) and the [T20a CD copy-protection diagnostic guide](docs/T20A_CD_COPY_PROTECTION_DIAGNOSTICS.md) for full instructions.

**Guest D3D diagnostics (Y2KBox Guest Tools):** The existing **Enable D3D telemetry** checkbox in `Y2KBoxTools.exe` enables Direct3D 8/9 frame-time telemetry, per-stage CPU attribution, frame-time percentiles, the opt-in D3D9 API tracer, and sparse D3D8 API tracing. It creates `C:\y2kbox_d3d9_trace.txt` as the shared opt-in trigger; D3D8 failure/slow-call records are written to `C:\y2kbox_d3d8_trace.txt` when generated. Enable it before launching the game.

1. For convenient repeated access, copy the **entire** Y2KBox Guest Tools folder to the Windows XP Desktop. Keep `Y2KBoxTools.exe` and `y2kbox_gpu.dll` together so you do not need to mount the Guest Tools disc every time.
2. Update Guest Tools whenever you update Y2KBox. For a clean reinstall, use **Uninstall**, reboot Windows XP, then install/update using the latest Guest Tools package.
3. Open `Y2KBoxTools.exe` and tick **Enable D3D telemetry**. Launch the affected game and get to the scene where the problem occurs.
4. While in that scene, start the host-side **Detailed** capture with **Ctrl+Alt+L**, then reproduce the issue.
5. Exit the game. First collect the **guest-side files inside Windows XP**:
   - `C:\y2kbox_d3d8_trace.txt` — bounded D3D8 failed-call and sampled slow-call records (may be absent if no call crosses the failure/slow threshold). Records include PID/process creation time, executable, thread ID, latest Present sequence, method, cycles and HRESULT.
   - `C:\y2kbox_d3d9_trace.txt` — guest-side D3D9 API calls, parameters, and relevant HRESULTs.
   - Any logs generated by the game itself. Check the game's installation directory and Windows XP user folders such as `My Documents` / `Documents`.
6. Separately, on the **host**, collect the matching `y2kbox-log-*.log.gz` Detailed capture and its PNG snapshot from the same directory as the Y2KBox executable on the host PC. These files are not inside Windows XP.
7. After copying the logs, untick **Enable D3D telemetry** to set the VMPort telemetry flag to 0 and remove the D3D9 trigger file `C:\y2kbox_d3d9_trace.txt`. The generated D3D8 trace output remains on disk. Exit all games before disabling so trace files are not still in use.

**Buffered device-initialization detail:** The host retains each one-shot D3D device-init record until matching frame telemetry arrives during a Detailed capture, the 32-entry pending queue needs to evict its oldest record, or the VM resets. There is no time-based expiry, so a tester can spend 13 minutes (or longer) reaching the affected scene before starting capture. Records are matched by process ID, executable name, and the process creation timestamp reported by Windows, preventing a reused PID from matching a later instance. Launching F1 Challenge and then Vice City will not attach F1 Challenge's initialization record to Vice City's capture.

The checkbox creates the D3D9 trace trigger automatically. The existing manual trigger remains supported: create an empty `C:\y2kbox_d3d9_trace.txt` to enable D3D9 API tracing without using the checkbox. Sparse D3D8 tracing also requires guest D3D telemetry to be active (the checkbox enables both); if the host flag is unset, create `C:\y2kbox_d3d_telemetry.txt` as described above. Frame-time telemetry can also be enabled independently by creating `C:\y2kbox_d3d_telemetry.txt` while the host flag is unset; an explicit host 0/1 takes precedence. Successful D3D8 slow calls are sampled at most once per method per second; failures are retained subject to the 256-record per-process cap. The slow-call threshold is 5,000,000 guest RDTSC cycles, and the shared trace file is capped at 256 KiB.

**Guest Direct3D 8/9 frame-time telemetry:** During an active host Detailed capture, each running D3D8/D3D9 game adds a `y2kbox-telem` line about every second to `y2kbox-log-*.log.gz` with per-frame averages (in RDTSC kilocycles) of total frame time (Present to Present), D3D submission time, Present time, Lock stalls on `D3DPOOL_DEFAULT`/render-target/dynamic resources, plus draw calls per frame and the vertex processing mode (`hw`/`sw`/`mixed`). Under TCG (Windows hosts) RDTSC is virtual time, so compare values with each other rather than with wall-clock cycles.

Additional `y2kbox-telem-stage` lines report inclusive per-interval call counts/total kilocycles for draw (`d`), render state (`s`), texture state (`x`), resource creation (`r`), Lock (`l`), Present (`p`), Reset (`z`), BeginScene (`b`), EndScene (`e`) and Unlock (`u`, observed for resources covered by the existing Lock hooks) for both D3D8 and D3D9. Nested API calls can overlap, so stage totals are attribution clues, not mutually exclusive CPU buckets. `y2kbox-telem-frameq` reports P50/P90/P95/P99 Present-to-Present intervals over up to 128 samples per API, plus `max_kc`, `hitch2x` and `hitch3x`. Hitch counts are samples strictly above 2x/3x the window P50; `seq` is the latest Present sequence. Stage, draw, resource, lock, submission and VP records also carry the current sequence for their API; CPU records carry both `seq8` and `seq9`. These are guest RDTSC values, not calibrated wall-clock times (and are virtual time under TCG).

`y2kbox-telem-draw` reports per-second draw-call/primitive counts by primitive type: `pt` point list, `ll` line list, `ls` line strip, `tl` triangle list, `ts` triangle strip, `tf` triangle fan, and `other` for unknown types. Each value is `calls/primitives`.

`y2kbox-telem-resource` reports successful/failed creation counts per second for the currently hooked 2D texture (`tex`), render-target/offscreen surface (`surf`), vertex buffer (`vb`), and index buffer (`ib`) creation paths. The `r` stage retains aggregate creation-call timing. Resource destruction/lifetime counts are not included in this increment.

Additional `y2kbox-telem-lock` lines break observed lock attempts and cycles down by API, vertex buffer (`vb`), index buffer (`ib`) or texture/surface (`ts`), and DISCARD (`d`), NOOVERWRITE (`n`), both (`b`) or neither (`o`); each value is `count/cycles`. These lines are explicitly partial: unhooked resources are omitted, all pools seen through a hooked vtable are included, and concurrent or nested timings may overlap. The original `lock_kc`/`locks` fields use a fixed pointer table whose collisions and stale addresses can also cause omissions or misclassification.

`y2kbox-telem-cpu` reports process CPU, total guest-system CPU, thread count and the three busiest game threads. Values use tenths of one guest vCPU (`1000` = 100%); `valid` and `system_valid` indicate whether the interval delta is available. `top1`/`top2`/`top3` are `thread-id:cpu_x10`; the telemetry flusher thread is excluded from ranking. `scan=1` means the thread snapshot succeeded.

`y2kbox-telem-device` reports D3D8/D3D9 cooperative-level HRESULT transitions and every Reset attempt/result, with the latest Present sequence. The one-shot `y2kbox-telem-init` record also includes CreateDevice adapter/type, focus/device window, behavior flags, presentation dimensions/format, back-buffer count, multisampling, swap effect, windowed/depth-stencil settings, flags, refresh interval and CreateDevice duration.

For D3D8, `y2kbox-telem-vp` reports partial `GetRenderState(SOFTWAREVERTEXPROCESSING)` samples at device creation, state changes, reset, state-block application and Present. These are not per-draw execution modes; failed queries count as unknown. `y2kbox-telem-sub` breaks the existing submission bucket down into draw, SetTexture, SetRenderState and Present counts/cycles; transform and light calls are not included. Instrumentation has overhead when enabled.

For bounded DISCARD investigation, additionally create `C:\y2kbox_discard_probe.txt` before starting the game. At most one observed VB/IB DISCARD per process per second emits paired `y2kbox-telem-discard` begin/end RPC markers; match `pid/tid/id` to locate a coarse FIFO/fence/SYNC log window. Guest RDTSC and host log ordering are not a common calibrated clock, asynchronous events can interleave, and the marker RPCs perturb scheduling. The window does not establish a wait cause; samples are incomplete and markers outside the capture are lost. See the Guest Tools disc README for fields and limits.

**Advanced graphics diagnostics:** Developers investigating VMware SVGA graphics issues can optionally enable `VMVGA_TRACE_DEEP_GB_UPDATE` at compile time to capture detailed successful GB-UPDATE operations. This trace is **disabled by default** because it can generate substantial logging volume. It is intended for targeted graphics investigations, not ordinary tester logging; the regular Detailed capture hotkey does not require it.

### Which version of QEMU is Y2KBox based on?

Y2KBox is based on upstream QEMU **11.1.90**, at commit [`9d7d057a558b9a1c232cea390b4481dd20d9c9ce`](https://github.com/qemu/qemu/commit/9d7d057a558b9a1c232cea390b4481dd20d9c9ce). The upstream QEMU license remains **GPL-2.0**, unchanged; see the repository's `COPYING` and `LICENSE` files.

### Why is Y2KBox limited to one vCPU?

Some Windows XP-era PCs had multiple processor cores, so a dual-core configuration would certainly be period-appropriate. However, Y2KBox deliberately targets a fixed, single-vCPU configuration.

With QEMU's TCG software CPU emulator, running multiple guest vCPUs introduces additional coordination and synchronization between those virtual CPUs. Cross-vCPU operations and shared-state coordination can add overhead, potentially reducing performance in games that primarily depend on one main thread. That overhead is workload-dependent; it does not mean that two vCPUs are always slower, or that dual-core XP systems were unrealistic.

The decision is about Y2KBox's intended configuration and performance target. Rather than introduce a multi-vCPU option with additional complexity and potentially inconsistent results, the project focuses on making its single-vCPU environment as fast and compatible as possible.

Also, **one guest vCPU does not mean QEMU is restricted to one host thread**. QEMU can still use separate host threads for its main loop, I/O, audio, and rendering.

### Why not make a proprietary hypervisor API mandatory?

Modern x86 CPUs provide hardware virtualization extensions such as Intel VT-x and AMD-V. Hypervisors can use these extensions to run guest code with hardware assistance. QEMU can access that acceleration through host interfaces such as WHPX on Windows and Apple's Hypervisor.framework (HVF) on macOS.

Y2KBox deliberately avoids making a proprietary hypervisor API a mandatory part of its architecture. But on Linux, we use KVM, which provides hardware-assisted virtualization through an established, open interface. On Windows, we use QEMU's **open-source TCG software emulator** instead of depending on WHPX (Windows Hypervisor Platform). macOS is not a supported host platform, and we do not use Apple's Hypervisor.framework (HVF), for the same architectural reason: we do not want a core part of CPU execution to depend on a proprietary, vendor-controlled hypervisor interface.

WHPX is a Windows API that allows applications such as QEMU to use the Windows hypervisor for hardware-assisted virtualization. Apple's Hypervisor.framework (HVF) provides a similar facility to macOS applications. Both are vendor-provided interfaces whose availability, behavior, compatibility, and long-term direction are outside our control. Making either one mandatory would tie a core part of Y2KBox's execution environment to the platform vendor's implementation and support decisions.

TCG takes a different approach. It performs CPU emulation entirely in software and is part of QEMU's open-source codebase. This means its implementation is available for us to inspect, modify, optimize, and maintain rather than depending on a proprietary host hypervisor interface. Software emulation has performance implications compared with hardware-assisted virtualization, but it gives Y2KBox direct control over a fundamental part of its execution environment.

This is an engineering and preservation choice, not a claim that hardware virtualization is inherently undesirable. KVM remains the right fit for the Linux product, while Windows TCG gives Y2KBox a path that does not depend on WHPX being available or supported indefinitely. The trade-off is deliberate: prioritize an implementation the project can inspect, maintain, optimize, and carry forward over relying on a closed host interface for a core capability.

That doesn't mean Y2KBox is free of external dependencies, though. Its current graphics implementation still has to interoperate with legacy guest-side graphics drivers and virtual GPU protocols, including the VMware SVGA driver used by Windows XP guests. That driver is long out of active development, and we do not control its source code, internal decisions, or release schedule. A potential future additional VirtualBox VGA implementation, alongside the existing VMware SVGA path, would bring a different challenge: limited access to the relevant guest-driver source.

The important distinction is where our control begins. Once guest commands reach the virtual GPU interface, Y2KBox implements the virtual device behavior and its host-side D3D9 rendering backend. The resulting D3D9 calls are then handled by the host's D3D9 runtime and driver or, when configured, translated through DXVK. So while some upstream components remain external dependencies, Y2KBox still controls substantial parts of the emulation and rendering work that follows.

### Why is the current guest RAM target 2 GiB?

The 2048 MiB default is a Y2KBox product decision, not a hard 2 GiB physical-memory
limit in 32-bit Windows XP. 32-bit XP can address up to 4 GiB of physical address
space, although PCI devices and other memory-mapped hardware can reserve part of that
range, leaving less than 4 GiB available to the guest OS. A future GUI option for
4 GiB of guest RAM may be considered; it is not available today.

The familiar **2 GiB user / 2 GiB kernel split is virtual address space, not a split
of installed RAM**. By default, each 32-bit XP process gets up to 2 GiB of user-mode
virtual address space, while the other 2 GiB is reserved for the system. Installing
more guest RAM does not by itself increase the address space available to a game.

On supported 32-bit Windows XP Professional installations, the /3GB Boot.ini
switch can change the split to 3 GiB for user mode and 1 GiB for the kernel. The
game executable must also have the LARGEADDRESSAWARE flag set to use the extra
user address space. This is an application-specific option, not a general
recommendation: reducing kernel virtual address space can affect drivers and other
system resources, so compatibility must be tested.

More physical RAM can still help Windows keep working data resident, reduce paging,
and cache file data, depending on the workload. It does not automatically become
a game-owned extra gigabyte, and it does not guarantee that a game will stop
stuttering.

### Why build a Windows XP emulator when compatibility layers already exist?

Compatibility layers such as Wine and various game-specific wrappers are valuable tools for running older Windows software on modern operating systems. They solve a different problem, though: adapting applications to work without running the original Windows environment.

Y2KBox takes a different approach. It provides an actual Windows XP environment, including its operating-system behavior, virtual hardware, guest drivers, and graphics stack. This matters for software that expects XP-specific behavior or interacts with hardware and drivers in ways that compatibility layers may not reproduce consistently.

The goal is not to replace Wine, wrappers, or community compatibility projects. Those solutions can be excellent choices for individual games. Y2KBox exists for people who want a more complete, self-contained Windows XP environment that they can preserve, configure once, and return to later.

Owning original hardware is only the beginning of preservation. It also means finding working components, maintaining aging hardware, dealing with storage and display quirks, and keeping the whole setup usable on modern systems. Emulation can remove much of that friction while adding conveniences that original hardware never offered: portability, snapshots, easy backups, configurable devices, repeatable environments, and integration with modern workflows.

Y2KBox aims to spare users from having to solve the same compatibility problems over and over inside the guest or on the host. Users should not need chains of guest-side wrappers, per-game community patches, or fragile workarounds whenever a host operating-system update breaks something. Nor should running an old game require modifying the host's graphics-driver stack, installing opaque kernel drivers, or editing system registries.

The goal is to provide a complete **Windows XP experience in a box**: an SSE2-capable x86 environment with VMware SVGA/SVGA3D and the graphics capabilities associated with the era, including **Direct3D 8.1 and Direct3D 9.0c**. The longer-term vision is to make using it as straightforward as a modern emulator such as PCSX2: launch it, configure the guest once, and get on with the experience.

Ultimately, Y2KBox is about making the Windows XP and Y2K-era software experience **portable, maintainable, and accessible**—so preservationists can spend less time repairing the environment and more time preserving, exploring, and enjoying the software itself.

### What about Windows Vista?

Windows Vista — including the **Frutiger Aero** look and feel, and the early-to-mid Vista-era 32-bit gaming period — is within Y2KBox's broader historical interest. You can think of the project's wider era of interest as extending roughly through **2009**. For now, however, **our active development target remains Windows XP**; Vista is not a supported guest configuration or a promise of future support.

The graphics requirements of the late-2000s PC game library are one reason this era remains interesting. Direct3D 10 and Shader Model 4.0 arrived with Vista, but they did not immediately replace Direct3D 9.0c. Many games offered a Direct3D 10 renderer or extra DX10-only visual effects while retaining a Direct3D 9 path. A Vista 32-bit system with a Direct3D 9.0c / Shader Model 3.0 graphics card could therefore run a very large share of games from the period, even if it missed some higher-end effects or settings.

There were notable exceptions. **Stormrise** (2009) was explicitly designed as a Vista- and DirectX 10-only game, with no DirectX 9 fallback. **Shattered Horizon** (November 2009) was another Direct3D 10-exclusive release. By contrast, **Just Cause 2** arrived in March 2010 and required DirectX 10 hardware, marking a clearer shift beyond the period discussed here. These examples are a better way to describe the boundary than to claim that every late-2000s game supported Shader Model 3.0.

Some early **Games for Windows – LIVE** releases, notably **Halo 2** and **Shadowrun** (2007), were advertised as Vista-exclusive. Their restrictions were tied to the operating system rather than a requirement for Direct3D 10-class graphics hardware; they used Direct3D 9-era rendering capabilities. In other words, a Vista-only label did not automatically mean a DX10 GPU was required.

Vista's **Aero** desktop also did not require a Shader Model 4.0 card. Microsoft's Vista Premium graphics guidance called for DirectX 9 graphics, a WDDM driver, and hardware Pixel Shader 2.0 support. A suitable GeForce 6/7- or Radeon X1000-era card could therefore provide an Aero-capable desktop while remaining limited to Shader Model 3.0 for games. Actual driver availability and game compatibility still depended on the specific GPU and its Vista driver.

The practical limitations were often **performance and memory**, not simply API support. Newer games could push older Shader Model 3.0 graphics cards hard, and demanding titles could also put pressure on the limited system memory available on 32-bit Vista systems.

For now, Y2KBox is concentrating on making the **Windows XP experience** fast, compatible, and easy to preserve. The Vista-era context helps explain the wider period we care about, but it does not change the current guest OS or graphics target.

Further reading: [Stormrise's announced DX10-only requirement](https://www.shacknews.com/article/57505/stormrise-pc-to-require-directx), [the Direct3D 10-exclusive games list](https://www.pcgamingwiki.com/wiki/List_of_Direct3D_10_games).
