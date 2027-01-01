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
Projects such as 86Box do an excellent job emulating a wide range of earlier PC
hardware, thanks to the dedication and talent of their contributors. MartyPC
deserves recognition as well for its work on cycle-accurate emulation.

Y2KBox isn't the only project with this goal. [2KSBox](https://github.com/Roboport-Tecnologia/2ksbox) is an independent project with a similar aim. If Y2KBox doesn't quite meet your needs, you may also find what you're looking for in 2KSBox.

> [!NOTE]
> My "free" AI access runs out in February. I'll keep contributing until then, and after that I'm archiving this repo. It's a personal thing for me, I just don't want to spend any real money on AI/LLMs. Just to be clear, I'm not fishing for donations here; it was always free and I don't want any money for it.
>
> Y2KBox started as a hobby project, and I really appreciate everyone who tried it out, especially testers and contributors like **DimMan88**, **DSN9990**, and **freemangman**. Also, sorry to the 86Box Discord for having to see updates about this thing all the time.
>
> Fork it, pick it up, break it, whatever you want. Have fun.

<table>
  <tr>
    <td align="center">
      <img src="docs/images/_BF2%233.JPG" alt="Battlefield 2" width="240"><br>
    </td>
    <td align="center">
      <img src="docs/images/_I.G.I%202%20%236.JPG" alt="Project IGI 2" width="240"><br>
    </td>
    <td align="center">
      <img src="docs/images/_CS%20%234%20-%20D3D%20mode.jpg" alt="Counter-Strike in Direct3D mode" width="240"><br>
    </td>
    <td align="center">
      <img src="docs/images/_PES3%20%231.JPG" alt="Pro Evolution Soccer 3" width="240"><br>
    </td>
  </tr>
  <tr>
    <td align="center">
      <img src="docs/images/_JOTR.JPG" alt="Joint Operations: Typhoon Rising" width="240"><br>
    </td>
    <td align="center">
      <img src="docs/images/_Sims2.jpeg" alt="The Sims 2" width="240"><br>
    </td>
    <td align="center">
      <img src="docs/images/_NFSU2.JPG" alt="Need for Speed: Underground 2" width="240"><br>
    </td>
    <td align="center">
      <img src="docs/images/_VC%20%233.jpg" alt="Grand Theft Auto: Vice City" width="240"><br>
    </td>
  </tr>
  <tr>
    <td align="center">
      <img src="docs/images/_Y2KBoxVGACRTShaderPresetcropped.jpg" alt="Y2KBox with VGA CRT shader preset" width="240"><br>
    </td>
    <td align="center">
      <img src="docs/images/_web%20surfing%20-%20protoweb%20proxy%20and%20internet%20explorer.JPG" alt="Web browsing with Internet Explorer through the ProtoWeb proxy" width="240"><br>
    </td>
    <td align="center">
      <img src="docs/images/_cmr3.JPG" alt="Colin McRae Rally 3" width="240"><br>
    </td>
    <td align="center">
      <img src="docs/images/far%20cry%201024x768%20everything%20low%20by%20dimman88.webp" alt="Far Cry at 1024x768 with all settings low by dimman88" width="240"><br>
    </td>
  </tr>
</table>

## Contribution

### Want to help improve Y2KBox?

If a game or application has graphics glitches, compatibility problems, or performance issues, you can use an AI coding agent to investigate the problem, work on an improvement, and submit a pull request. Clear reproduction steps and useful diagnostic evidence make that work much more effective.

For the practical workflow—including Guest Tools setup, host and guest diagnostic captures, OBS frame-by-frame evidence for intermittent graphical issues, and testing proposed fixes—see the **[Y2KBox Diagnostics Guide](docs/DIAGNOSTICS.md#investigating-graphics-and-performance-issues)**.

For compatibility reports and known game or application issues, see the [Y2KBox Compatibility issue tracker](https://github.com/AhayriSG/Y2KBox-Compatibility).

Contributions that change CPU emulation or verification have additional CI requirements; see [CONTRIBUTING.md](CONTRIBUTING.md).

### Contributors and coding agents

Start with [AGENTS.md](AGENTS.md), the shared repository policy for Claude, Gemini, Codex, and other agents.

For a fresh session, read **Section 0 ("If you are a new AI/human taking over") of [docs/HANDOFF.md](docs/HANDOFF.md) in full**. It contains mandatory onboarding instructions, CI baseline requirements, verification gates, and documentation-update rules that must be followed during implementation. Do not skip these requirements.

Then read the [task overview](docs/TASKS_INDEX.md) and relevant individual task file under [docs/tasks/](docs/tasks/), [docs/WORKLOAD_ACTIVE_SESSION.md](docs/WORKLOAD_ACTIVE_SESSION.md), and [docs/WORKLOG_INDEX.md](docs/WORKLOG_INDEX.md). Consult only relevant sections of the append-only [docs/WORKLOG.md](docs/WORKLOG.md); never load the full archive by default. [CLAUDE.md](CLAUDE.md) and [GEMINI.md](GEMINI.md) are short tool-specific entrypoints.

At handoff, append the detailed session record to `docs/WORKLOG.md` and update the relevant `docs/tasks/Txx.md` and its status row in `docs/TASKS_INDEX.md` when task status or resume instructions change. Refresh `docs/WORKLOAD_ACTIVE_SESSION.md` only when the next-session immediate focus or resume instructions materially change. The Claude Code Stop hook verifies that `docs/WORKLOG.md` contains session headings and that `docs/WORKLOAD_ACTIVE_SESSION.md` retains its required handoff structure. It does not enforce a rolling session summary.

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

Vista is also part of the era Y2KBox is interested in, especially the 32-bit gaming scene and the Frutiger Aero look that defined the period. Our interest in PC gaming broadly extends into the late 2000s, but **Windows XP remains the current development target**. Vista is not a supported guest configuration at this stage.

One reason the Vista era is interesting is that Direct3D 10 didn't make Direct3D 9.0c obsolete overnight. Many games from the late 2000s still supported DX9, even when they also offered a DX10 renderer or additional DX10 effects. This meant a Vista PC with a Shader Model 3.0 graphics card could still run a substantial part of that generation's game library.

There were exceptions. **Stormrise** (2009) and **Shattered Horizon** (2009) required Direct3D 10, with no DX9 fallback. **Just Cause 2** followed in 2010 with its own DirectX 10 hardware requirement. So, while DX9 support remained common, it certainly wasn't universal.

Some early **Games for Windows – LIVE (GFWL)** releases were also advertised as Vista-exclusive. **Halo 2** and **Shadowrun**, both released for Windows in 2007, are notable examples. Their Vista requirement was an operating-system restriction, not a requirement for Direct3D 10 graphics hardware. Both used Direct3D 9-era rendering capabilities.

Vista's Aero desktop also didn't require a DX10 GPU. A compatible DirectX 9 card with a WDDM driver and Pixel Shader 2.0 support could run Aero. This included some GeForce 6/7 and Radeon X1000 cards, although actual support depended on the model and available Vista drivers.

In practice, running newer games on these systems was often more about graphics performance and available memory than simply whether the card supported the required DirectX version. The limits of 32-bit Vista and older graphics hardware could become apparent pretty quickly.

**For now, Y2KBox is focused on Windows XP.** Vista is part of the wider period we're interested in, but expanding support for it is a separate matter.

Further reading: [Stormrise's announced DX10-only requirement](https://www.shacknews.com/article/57505/stormrise-pc-to-require-directx), [Direct3D 10 games](https://www.pcgamingwiki.com/wiki/List_of_Direct3D_10_games).

## Credits & Acknowledgements

These open-source projects, and the talented, passionate people who create and maintain them, have been a tremendous help to Y2KBox. Their code, documentation, research, testing tools, and willingness to share what they learn have helped us understand legacy hardware, improve compatibility, and make better engineering decisions. We are grateful to everyone who contributes to this wider emulation and preservation community.

Some projects are direct components or dependencies; others are independent research, documentation, testing, or inspiration. We do not imply that every project listed is incorporated into Y2KBox. Development references and resources are documented in [HANDOFF.md — References and resources for development](https://github.com/AhayriSG/Y2KBox/blob/main/docs/HANDOFF.md#9-references-and-resources-for-development).

If you would like to help beyond contributing to Y2KBox ([see how to contribute](https://github.com/AhayriSG/Y2KBox#contribution)), please consider supporting these projects and the people who create and maintain them. Behind every project are people giving their time, energy, and dedication—often while balancing other responsibilities and making personal sacrifices. Please be patient, acknowledge that effort, and treat them with the same understanding and respect you would hope to receive.
