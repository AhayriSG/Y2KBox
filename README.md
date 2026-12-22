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

<table>
  <tr>
    <td align="center">
      <img src="docs/images/_BF2%233.JPG" alt="Battlefield 2" width="240"><br>
      <strong>Battlefield 2</strong>
    </td>
    <td align="center">
      <img src="docs/images/_I.G.I%202%20%236.JPG" alt="Project IGI 2" width="240"><br>
      <strong>Project IGI 2</strong>
    </td>
    <td align="center">
      <img src="docs/images/_CS%20%234%20-%20D3D%20mode.jpg" alt="Counter-Strike in Direct3D mode" width="240"><br>
      <strong>Counter-Strike (Direct3D)</strong>
    </td>
    <td align="center">
      <img src="docs/images/_PES3%20%231.JPG" alt="Pro Evolution Soccer 3" width="240"><br>
      <strong>Pro Evolution Soccer 3</strong>
    </td>
  </tr>
  <tr>
    <td align="center">
      <img src="docs/images/_SDMU2.JPG" alt="Scooby-Doo 2: Monsters Unleashed" width="240"><br>
      <strong>Scooby-Doo 2: Monsters Unleashed</strong>
    </td>
    <td align="center">
      <img src="docs/images/_Spider%232.JPG" alt="Spider-Man" width="240"><br>
      <strong>Spider-Man</strong>
    </td>
    <td align="center">
      <img src="docs/images/_NFS%20HP2%20%232.jpg" alt="Need for Speed: Hot Pursuit 2" width="240"><br>
      <strong>Need for Speed: Hot Pursuit 2</strong>
    </td>
    <td align="center">
      <img src="docs/images/_VC%20%233.jpg" alt="Grand Theft Auto: Vice City" width="240"><br>
      <strong>Grand Theft Auto: Vice City</strong>
    </td>
  </tr>
  <tr>
    <td align="center">
      <img src="docs/images/_VGA%20CRT%20shader%20preset%20%232-crop.JPG" alt="Y2KBox with VGA CRT shader preset" width="240"><br>
      <strong>Y2KBox - VGA CRT shader preset</strong>
    </td>
    <td align="center">
      <img src="docs/images/_web%20surfing%20-%20protoweb%20proxy%20and%20internet%20explorer.JPG" alt="Web browsing with Internet Explorer through the ProtoWeb proxy" width="240"><br>
      <strong>Internet Explorer w/ ProtoWeb</strong>
    </td>
    <td align="center">
      <img src="docs/images/CMR2%20-%20768%20high%20by%20dimman88.webp" alt="Colin McRae Rally 2 at 768-pixel resolution by dimman88" width="240"><br>
      <strong>Colin McRae Rally 2</strong>
    </td>
    <td align="center">
      <img src="docs/images/far%20cry%201024x768%20everything%20low%20by%20dimman88.webp" alt="Far Cry at 1024x768 with all settings low by dimman88" width="240"><br>
      <strong>Far Cry</strong>
    </td>
  </tr>
</table>

## Contribution

### Want to help your favorite game run better?

You don't need to be an emulator developer to contribute to Y2KBox. If you have a favorite Direct3D 8 or Direct3D 9 game, you can use an AI coding agent to investigate graphics glitches, compatibility problems, and performance issues, make improvements, and submit your work as a pull request. Diagnostic logs and other evidence can help you and your coding agent understand and reproduce problems.

**The basic workflow is simple:**

1. **Connect this repository to an AI coding agent** with your GitHub account linked.

2. **Prepare Guest Tools.** Copy the entire Guest Tools directory to your Windows XP desktop, keeping the executable and its DLLs together. Make sure you're using the Guest Tools version that comes with your current Y2KBox build.

3. **Enable guest graphics diagnostics.** Open Guest Tools and enable its D3D telemetry checkbox. This enables guest-to-host D3D8/9 telemetry, the D3D9 startup/API trace, and sparse D3D8 API tracing. The D3D9 trace is saved inside Windows XP at `C:\y2kbox_d3d9_trace.txt`; D3D8 failure/slow-call records are written to `C:\y2kbox_d3d8_trace.txt` when generated.

4. **Launch your game and reproduce the issue.** Once you reach the affected scene, press **Ctrl+Alt+L** to start a **5-second Detailed capture**. It stops automatically; you can also stop it early by pressing Ctrl+Alt+L again after releasing the keys. Y2KBox saves a compressed `.log.gz` file and one `.png` screenshot of the guest display surface.

5. **Collect the diagnostic files.** After exiting the game, collect the guest-side D3D8 trace (if generated) from `C:\y2kbox_d3d8_trace.txt` and the D3D9 trace from `C:\y2kbox_d3d9_trace.txt`. If the game produces its own diagnostic logs or crash reports, collect those too; these are optional and depend on the game. Separately, collect the host-side `.log.gz` file and `.png` screenshot from the same directory as `y2kbox.exe`. Guest-side traces are separate files and are not automatically included in the host log. Once you've collected everything, disable the D3D telemetry checkbox in Guest Tools. This disables guest telemetry and removes the D3D9 trigger file; the D3D8 trace output remains available to collect.

6. **Share the files with your AI coding agent.** Provide the host Detailed capture, its matching screenshot, and the guest-side diagnostic files. Describe the problem clearly, including what you expected to happen and what actually happened. The host log includes performance statistics and reports the diagnostic logger's own overhead, helping the agent account for the capture's impact when analyzing performance.

7. **Provide a visual reference if possible.** A screenshot showing how the same scene is supposed to look can help the agent understand the difference. You can even use a screenshot taken from a YouTube video, but mention that it comes from YouTube. Video compression, color grading, and other processing may affect the colors and image quality, so it may not be an exact visual reference.

8. **Mention VMware results if available.** If you know whether the same issue occurs in VMware, include that information. This can help identify a potential guest SVGA driver issue.

9. **Test proposed fixes and improve diagnostics when the cause remains unknown.** When the coding agent proposes a fix in a pull request, build and test it in Y2KBox using the same game, scene, settings and reproduction steps that exposed the original issue. Capture the diagnostics again under comparable conditions and compare the new results with the original captures. Determine whether the fix actually resolves the issue, improves it, or leaves the underlying problem unchanged. Do not consider a fix verified simply because the code builds or the issue cannot be reproduced once.

   **Capturing occasional, one-frame graphical issues with OBS**

   If the graphical issue is a sudden, temporary event — for example, a flicker, a missing object, a missing water surface, or another visual anomaly that lasts only one frame before the next frame returns to normal — and it happens occasionally rather than remaining constantly visible, you can also record the game externally using **OBS Studio**.

   While OBS is recording, use **Ctrl+Alt+L** to start a Y2KBox Detailed capture when the graphical issue occurs. This gives the coding agent two complementary sources of evidence:

   - **OBS video:** An external recording that can be paused and examined frame by frame.
   - **Y2KBox Detailed capture:** The host-side `.log.gz` diagnostic log and its accompanying `.png` screenshot.

   Use the OBS recording to locate the exact frame where the graphical issue occurs. Extract and provide the screenshot of that affected frame, along with a screenshot of the **immediately following frame**, where the issue is no longer present. Give both images to the coding agent and clearly identify them as externally captured OBS video frames. Explain that the screenshots were extracted from the OBS recording, not generated by Y2KBox's own diagnostic logger.

   This is particularly useful for intermittent one-frame anomalies because the affected frame and the immediately following normal frame provide a direct visual comparison. The OBS recording also gives the agent additional context about what happened immediately before and after the issue.

   If the coding agent cannot identify the cause or find a reliable fix, that is not a failure. Explain what the available evidence establishes, what remains unknown, and what additional information would help narrow down the problem.

   If the coding agent finds that the existing logging is insufficient to investigate or fix the issue, ask it to propose and implement targeted improvements to Y2KBox's diagnostic coverage. This includes both the host's detailed `.log.gz` capture and the guest-side logs and telemetry. Add the missing events, timings, identifiers, counters or cross-layer correlations needed to answer the unanswered questions. Keep the instrumentation bounded, efficient and appropriately scoped: diagnostic logging must not introduce significant performance overhead, disrupt gameplay, or change the behaviour being investigated.

   Once the additional instrumentation is available, reproduce the issue again, collect the improved diagnostics and continue the investigation using the new evidence. Repeat this process as necessary. **The goal is to make every investigation more informative and every proposed fix verifiable, even when a fix cannot be found.**

   [Full steps are explained here](docs/DIAGNOSTICS.md).

   **Note — Windows TCG CPU verification and Pentium 4 Northwood reference testing**

   If the investigation suggests that a graphical or compatibility issue originates from CPU emulation under **Windows TCG**, you can also ask the coding agent to improve Y2KBox's CPU verification system by adding new, targeted test cases strictly for CI verification. Relevant coverage includes:

   - x87/FPU verification
   - MMX verification
   - SSE/SSE2 verification
   - Unified x87/MMX/SSE/SSE2 extended verification
   - **CPUBurn strict verification** (`cpuburn-test`), covering CPU-emulation stability under sustained workloads across supported execution modes.

   Y2KBox also has a separate **SVGA FIFO, BQL, and SDL2 concurrency verification** stage, covering:

   - **Layer A:** Unit and model verification
   - **Layer B:** Stress testing
   - **Layer C:** AddressSanitizer (ASan) and UndefinedBehaviorSanitizer (UBSan)
   - **Layer D:** ThreadSanitizer (TSan) and multi-seed verification

   These tests strengthen automated verification of CPU emulation, graphics synchronization, and host-side concurrency, helping detect regressions before they reach users. They should be added to the CI verification system rather than introducing unnecessary runtime checks or changing the normal user's configuration.

   **If you own or have access to a physical Pentium 4 Northwood system with a 32-bit Windows XP guest installation, you can help the project tremendously.**

   Currently, our CPU verification system can use modern x86 CPUs provided by GitHub Actions runners as host-side references. We also have a Pentium 4 Northwood (`xp-p4`) reference-verification command in CI, but GitHub's hosted runners do not provide a physical Pentium 4 Northwood CPU. As a result, that verification currently reports:

   ```text
   Pentium 4 Northwood (xp-p4) Physical Reference Status
   Status: UNAVAILABLE / NOT EXECUTED.
   ```

   If you have access to the actual hardware, you can work with a coding agent to establish a proper **physical Pentium 4 Northwood reference** for Y2KBox's CPU verification system. This involves running the relevant x87/FPU, SSE/SSE2, MMX, and unified x87/MMX/SSE/SSE2 extended verification tests on the real Northwood system and contributing the resulting reference data and verification support through a pull request.

   This would allow Y2KBox to benefit from both sides of the verification process: modern x86 host CPU references from GitHub Actions and actual Pentium 4 Northwood reference results from physical hardware. It would give us a much stronger way to verify that our emulated Northwood-class guest CPU behaves as expected on real period hardware.

### Contributors and coding agents

Start with [AGENTS.md](AGENTS.md), the shared repository policy for Claude, Gemini, Codex, and other agents. For a fresh session, read only the onboarding sections of [docs/HANDOFF.md](docs/HANDOFF.md), the task overview and relevant entry in [docs/TASKS.md](docs/TASKS.md), [docs/WORKLOAD_ACTIVE_SESSION.md](docs/WORKLOAD_ACTIVE_SESSION.md), and [docs/WORKLOG_INDEX.md](docs/WORKLOG_INDEX.md). Consult only relevant sections of the append-only [docs/WORKLOG.md](docs/WORKLOG.md); never load the full archive by default. [CLAUDE.md](CLAUDE.md) and [GEMINI.md](GEMINI.md) are short tool-specific entrypoints.

At handoff, append the detailed session record to `docs/WORKLOG.md` and update `docs/TASKS.md` when task status or resume instructions change. Refresh `docs/WORKLOAD_ACTIVE_SESSION.md` only when the next-session immediate focus or resume instructions materially change. The Claude Code Stop hook verifies that `docs/WORKLOG.md` contains session headings and that `docs/WORKLOAD_ACTIVE_SESSION.md` retains its required handoff structure. It does not enforce a rolling session summary.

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

## Credits & Acknowledgements

These open-source projects, and the talented, passionate people who create and maintain them, have been a tremendous help to Y2KBox. Their code, documentation, research, testing tools, and willingness to share what they learn have helped us understand legacy hardware, improve compatibility, and make better engineering decisions. We are grateful to everyone who contributes to this wider emulation and preservation community.

Some projects are direct components or dependencies; others are independent research, documentation, testing, or inspiration. We do not imply that every project listed is incorporated into Y2KBox. Development references and resources are documented in [HANDOFF.md — References and resources for development](https://github.com/AhayriSG/Y2KBox/blob/main/docs/HANDOFF.md#9-references-and-resources-for-development).

If you would like to help beyond contributing to Y2KBox ([see how to contribute](https://github.com/AhayriSG/Y2KBox#contribution)), please consider supporting these projects and the people who create and maintain them. Behind every project are people giving their time, energy, and dedication—often while balancing other responsibilities and making personal sacrifices. Please be patient, acknowledge that effort, and treat them with the same understanding and respect you would hope to receive.
