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

You don't need to be an emulator developer to help improve Y2KBox. If you have a favorite Direct3D 8 or Direct3D 9 game, you can help us investigate graphics glitches, compatibility problems, and performance issues by capturing a few diagnostic logs and sharing them with an AI coding agent.

**The basic workflow is simple:**

1. Connect this repository to an AI coding agent with your GitHub account linked.
2. Reproduce the issue in your game and capture a **2-second Full Mode log**. This also automatically generates a `.png` screenshot. Full Mode is for detailed diagnostics. **When you share the logs with the AI agent, explicitly tell it to use PERFSTATS from the Simple Mode log for performance analysis and to disregard PERFSTATS from the Full Mode log.** The resulting Full Mode log is compressed into a `.log.gz` file, which you can share directly without extracting it.
3. Run the exact same scene again with **Simple Mode logging**, keeping the gameplay and on-screen activity as close as possible to the Full Mode capture. Try to capture roughly the same portion of gameplay, but it's fine if the Simple Mode capture lasts a little longer. Simple Mode captures the authoritative performance statistics (PERFSTATS) used for FPS and performance comparisons. Unlike Full Mode, it does not stop automatically, so **press `Ctrl+Alt+L` again when you have finished capturing**.
4. Give the AI agent the **Full Mode `.log.gz` file, the Simple Mode `.log` file, and the automatically generated screenshot**. Describe the problem clearly, including what you expected to happen and what actually happened.
5. If possible, provide a **reference screenshot** showing how the same scene is supposed to look. This helps the AI agent understand the visual difference you're reporting. You can even use a screenshot taken from a YouTube video, but mention that it comes from YouTube. Video compression, color grading, and other processing may affect the colors and image quality, so it may not be an exact visual reference.
6. If you know whether the same issue occurs in VMware, mention that too. This can help identify a potential guest SVGA driver issue.
7. If the agent proposes a fix in a pull request, test that new build in the same scene and capture the logs again. The agent can compare the results and decide whether further fixes or optimizations are needed.

Even a clear bug report with matching logs and a screenshot can make a real difference. You don't have to know the cause—just help us reproduce it.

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
- Windows: `y2kbox.exe`, `pc-bios/`, and the required runtime DLLs, including
  SDL2-compat runtime DLLs (`SDL2.dll` and its dynamically loaded `SDL3.dll` dependency; Y2KBox still uses the SDL2 API), plus the inbox Windows `d3d9.dll`/`d3d11.dll` by default or optional DXVK Windows DLLs placed beside `y2kbox.exe`.

Extract the **entire** archive. Keep `pc-bios/` beside the executable; QEMU finds
it automatically, so you do not need `-L` when launching from that directory.

Create a 10 GB QCOW2 disk image with a separately obtained `qemu-img` utility:

```console
qemu-img create -f qcow2 xp.qcow2 10G
```

Y2KBox does not bundle `qemu-img` or provide a disk-image creation tool in its
GUI. Obtain `qemu-img` separately (for example, from a standard QEMU distribution),
create your virtual disk before launching Y2KBox, and then select that existing
image in Settings → System. Paths inside the Y2KBox folder are stored relative
to the executable, so moving the complete folder preserves them; external image
paths remain absolute.

### Installing Windows XP with VirtIO storage and networking

The standard system-disk and networking devices use **VirtIO Block** and
**VirtIO Net**, respectively. Windows XP Setup does not include these drivers,
so prepare the VirtIO driver floppy before installing XP:

1. Download the archived [`virtio-win-0.1.141_x86.vfd`](https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/archive-virtio/virtio-win-0.1.141-1/) floppy image and place it in the Y2KBox working directory (or another convenient location).
2. In Y2KBox, attach `virtio-win-0.1.141_x86.vfd` using **Machine → Mount/Eject Floppy Image** before starting Windows XP Setup. Keep it attached during installation.
3. When text-mode Windows XP Setup prompts for additional storage drivers, press **F6** and select the XP x86 **VirtIO Block (`viostor`)** driver. Without this boot-start storage driver, XP Setup cannot access the VirtIO system disk and installation will fail.
4. After Windows XP has been installed and booted, install the XP x86 **VirtIO Net (`NetKVM`)** driver from the same floppy so networking works.
5. Once both `viostor` and `NetKVM` are installed, you can eject the floppy if desired.

The floppy supplies both the storage and network drivers; keep it attached until
both have been installed.

**Choose the BIOS boot priority for the installation stage:** after selecting
the Windows XP installation CD image and the VirtIO driver floppy, open
**Settings → System → Boot Priority** and select **CD-ROM → Hard Disk → Floppy**
before starting XP Setup. This lets the installer boot from the CD while keeping
the VirtIO floppy available for F6 driver loading. Once XP is installed, change
the priority back to **Hard Disk → CD-ROM → Floppy** so the installed system
boots from its virtual hard disk even when a CD image is attached. Boot-priority
changes take effect on the next launch.

An optional floppy drive is available from Machine → Mount/Eject Floppy Image.
It supports `.vfd` (Virtual Floppy Disk) and other image formats accepted by
QEMU's block layer; the frontend lets QEMU probe the format instead of assuming
every floppy image is raw. Floppy media can be mounted and ejected while the VM
is running, and the selected path is remembered in `preferences.ini`.

The frontend also remembers the startup display preference in
`preferences.ini`: open **Settings → Display** and enable **Start in
Fullscreen mode**. This takes effect on the next launch. To start fullscreen
for one launch without changing the saved preference, pass **`-f`** on the
command line.

### Launching with a frontend (LaunchBox / ES-DE)

Y2KBox accepts two media arguments for game-library frontends that pass the
selected ROM/image path to the emulator:

- `-cdvd <path>` — mount the specified disc image in the CD-ROM drive at startup
  (typically an `.iso`).
- `-fd <path>` — mount the specified floppy image in the floppy drive at startup
  (including `.vfd`).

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


To start the VM, launch **Y2KBox** and use the integrated GUI. Select your existing
system disk under **Settings → System**, attach optional floppy or CD/DVD media
from the **Machine** menu, and choose the intended **Settings → System → Boot
Priority** before starting the guest. The default is **Hard Disk → CD-ROM →
Floppy**; select **CD-ROM → Hard Disk → Floppy** when booting an installer or
recovery disc. No manual QEMU command line is needed for normal use.

VMware SVGA II 12.01.08 driver that compatible with Windows XP: [VMware Tools 10.0.12](https://packages.vmware.com/tools/frozen/windows/winPreVista.iso) *(Tip: choose **Custom** setup and uncheck everything except the **SVGA Driver** to avoid installing unneeded VMware background services).*
<br/>- `vmvga` (VMware SVGA II + SVGA3D, with `vgabios-vmware.bin`) is the default display device with **128 MiB framebuffer VRAM** plus a separate **512 MiB 3D surface-memory budget**, with full Windows XP hardware acceleration. The framebuffer size is the local VRAM exposed through BAR1; the surface-memory budget is separate and is not additional `dxdiag` dedicated/display memory. The 32-bit Windows XP VMware XPDM driver (`vmx_svga.sys` 12.01.08) reports at most **128 MiB** of adapter VRAM (`SVGA_VRAM_MAX_SIZE`).
<br/>- Interactive display output uses **SDL2** (`-display sdl`; VNC support is disabled, while `-display none` remains for headless checks). The integrated Dear ImGui frontend is the normal user interface.
<br/>- On Linux, launch with KVM (`-accel kvm`) and make sure `kvm.enable_vmware_backdoor=1` is enabled on the host kernel module (`y2kbox` warns at startup if `/sys/module/kvm/parameters/enable_vmware_backdoor` is disabled). Linux binaries require the
usual shared libraries from your distribution, including glib2, pixman,
libslirp, libfdt, SDL2, and Vulkan (`libvulkan1`, plus `mesa-vulkan-drivers`
for lavapipe software fallback).



### Windows XP guest recommendations

- **Display refresh rate:** Set the guest display to **maximum** for the selected resolution and VMware SVGA display mode. In XP, open Display Properties > Settings > Advanced > Monitor.
- **Mouse:** Y2KBox's supported and default pointing device is the **PS/2 IntelliMouse**. QEMU-emulated USB mouse or tablet devices are not recommended because USB absolute-coordinate/tablet and USB HID mouse paths can cause tracking, camera-recentering, or DirectInput compatibility problems in some XP-era games. In XP, open Control Panel > Mouse > Pointer Options and clear **Enhance pointer precision** to disable mouse acceleration.
- **Networking and retro web browsing:** The standard launch profile uses `-netdev user,id=net0 -device virtio-net-pci,netdev=net0`. Windows XP needs the XP x86 **NetKVM** driver from `virtio-win-0.1.141_x86.vfd`; install it in the guest before relying on VirtIO networking. RTL8139 remains available as an independent fallback with `-nic user,model=rtl8139` and uses XP's in-box driver. To browse [Protoweb](https://protoweb.org/wiki/servers/) from Internet Explorer, open Tools > Internet Options > Connections > LAN Settings, enable the proxy server, and enter **wayback.protoweb.org** with port **7851** for the current primary HTTP proxy. Protoweb periodically changes its server list, so check its [current server and proxy settings](https://protoweb.org/wiki/servers/) if the address or port stops working; alternate servers and optional automatic proxy configuration are listed there.
- **File transfer between the guest and host:** Until the future T20a folder-transfer feature is implemented, there is no direct shared-folder or copy/paste transfer. For **guest-to-host** transfer, shut down Y2KBox completely, then convert the QCOW2 system disk to a dynamic VHDX with the bundled `qemu-img.exe` (run the command from the directory containing it, or use its full path):
  ```powershell
  .\qemu-img.exe convert -f qcow2 "source.qcow2" -O vhdx -o subformat=dynamic "guest-export.vhdx"
  ```
  In Windows, right-click `guest-export.vhdx` and choose **Mount**. It will appear as a host drive, allowing you to copy files out of the XP filesystem. Dismount the VHDX in Windows when finished. This is an offline export, not a live shared folder; repeat the conversion after subsequent guest changes to obtain an updated export. For **host-to-guest** transfer, create an ISO containing the host files and mount it through Y2KBox's **Machine > Mount/Eject Disc Image** menu.
- **CD-ROM and CD images (ISO/BIN/CUE):** The emulated CD-ROM stays on the PIIX IDE controller by default (`-drive id=cdrom,if=ide,media=cdrom,readonly=on`), independently of the system-disk controller. Its optical-drive behavior and direct control of the emulated CD device are intentional; VirtIO Block does not replace this CD-ROM path. The integrated GUI supports mounting and ejecting **ISO and BIN/CUE** images through the existing IDE CD-ROM, including while the VM is running. The BIN/CUE implementation parses CUE sheets with the supported track modes, backing-file types, and flags (including `DCP`), and supports multi-file and multi-disc image sets. For **host-to-guest file transfer**, create an ISO containing the files on the host, then mount it through **Machine → Mount/Eject Disc Image**; Windows XP can access the files from the emulated CD-ROM. **Daemon Tools 3.47** is still recommended as an optional in-guest workaround for games that use copy-protection methods the emulated CD-ROM may not reproduce correctly; it is not required just to mount BIN/CUE images. A VirtIO SCSI CD-ROM alternative is not enabled; it would require restoring and validating the VirtIO SCSI device and XP driver path first.

## FAQ

### What are the host requirements?

- **CPU ISA:** x86-64-v3 is the minimum. Older ISA levels are not supported.
- **Windows:** Windows 10 version 1803 (build 17134) or newer is strongly recommended. Version 1803 is the baseline we are targeting for future Windows TCG memory-management work, including potential use of newer virtual-memory APIs. It may become a formal minimum as those optimizations mature. Earlier Windows versions are not the target for future compatibility work.
- **Linux:** KVM is mandatory, and the user must have permission to access `/dev/kvm`. There is no supported Linux TCG fallback. Because guest VMware SVGA/vmport backdoor calls go through KVM, enable the host kernel parameter `kvm.enable_vmware_backdoor=1` (for example, add `options kvm enable_vmware_backdoor=1` to `/etc/modprobe.d/kvm.conf` and reload `kvm` / reboot; verify with `cat /sys/module/kvm/parameters/enable_vmware_backdoor`).

### How do I capture diagnostic logs and performance information?

Y2KBox provides two diagnostic capture modes: **Simple** and **Full**. The
integrated frontend defaults to **Simple**; there is no Off profile. Diagnostic
output is interval-based: selecting a mode does not continuously write logs
while you play.

The command-line equivalent is `-y2kboxdebugmode simple|on`:

- **Simple** (`simple`): compact capture with bounded samples of repetitive
  VMVGA events and interval summaries. It preserves explicit warnings for
  malformed or unknown commands, rejected operations, invalid register
  accesses, allocation failures, stalls, and other important state changes.
- **Full** (`on`): detailed selected per-event VMVGA SYNC, fence, and 3D-command
  output, including CPU-shadow vertex-position and UV bounds for supported
  float vertex formats.

Simple mode samples the first four SYNC writes/results, fence events, and
FIFO-run-end records, plus the first eight selected 3D-command records. It also
writes interval-scoped VMVGA flight-recorder totals when capture stops.
The `Y2KBOX-PERF command` records retain per-command counts and timing
measurements; sampling repetitive event lines does not discard command-level
performance data. Simple mode reduces routine log volume without hiding
warnings or errors. Some malformed FIFO packets are reported through
`VMVGA-FIFO-STALL` diagnostics.

With the frontend running, the SDL title advertises **Ctrl+Alt+L**. Press it
to start a capture in a new timestamped
`y2kbox-log-YYYYMMDD-HHMMSS.log` file in the launch working directory.
Existing files are never overwritten, and the VM continues running. Each
capture starts with fresh `Y2KBOX-PERF` counters and timing baselines; it
does not restart the VM or guest state.

- **Simple capture** continues until Ctrl+Alt+L is pressed again. It remains a
  plain-text `.log` file.
- **Full capture** automatically stops after two seconds. Once started, it
  cannot be manually stopped with Ctrl+Alt+L; the hotkey is not a cancel
  command during Full capture. The SDL title indicates the active capture.

When Full capture stops, Y2KBox attempts to save one PNG screenshot of the
guest display surface, using the same filename as the log with a `.png`
extension. This is a CPU-display-surface snapshot, not a sequence of frames.
The PNG is unavailable in builds configured without libpng or Pixman, and a
snapshot can also fail; check the log's `Y2KBOX-DIAG pixel_snapshot_result`
record. Full logs are then compressed asynchronously by a background worker
using zlib compression level 9 and saved as `.log.gz`. The original `.log`
is removed only after compression succeeds; if compression fails, it is
preserved. The PNG remains alongside the compressed log.

The hotkey enables the relevant VMVGA, VMPort GuestRPC, vdagent, and
performance diagnostics only for the selected capture interval. These streams
remain disabled between captures. No separate `-trace "vdagent*"` option is
needed. Do **not** use shell-level `2> y2kbox-log.log` redirection with this
feature: it redirects stderr before QEMU starts and defeats interval capture.

**Performance guidance:** Recording diagnostics adds overhead from timestamp
collection, counter updates, and diagnostic output. For performance analysis
and comparisons, use **only PERF STATS from Simple mode** as the reference.
Full mode enables substantially more instrumentation and can affect timing, so
ignore its PERF STATS when evaluating normal emulation performance. Full logs
are for detailed technical investigation—event traces and state snapshots can
help diagnose graphics or rendering problems, but Full-mode performance
statistics are not a benchmarking reference. Simple captures are lightweight,
but should not be treated as a perfectly uninstrumented baseline. For
comparisons, reproduce the same game scene, resolution, settings, and similar
capture duration.

**Helping optimize games:** If a game runs poorly, share the Simple-mode log
and describe the game, scene, resolution, settings, and reproduction steps.
Developers or an LLM-assisted coding agent can analyze the measurements and
add targeted profiling counters if the existing statistics do not cover the
suspected bottleneck. Performance counters help locate execution cost, but
visual glitches may require Full-mode logs, the PNG screenshot, or additional
targeted diagnostics.

**Advanced graphics diagnostics:** Developers investigating VMware SVGA graphics
issues can optionally enable `VMVGA_TRACE_DEEP_GB_UPDATE` at compile time to
capture detailed successful GB-UPDATE operations. This trace is **disabled by
default** because it can generate substantial logging volume. It is intended
for targeted graphics investigations, not ordinary tester logging; the regular
diagnostic hotkey does not require it.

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
