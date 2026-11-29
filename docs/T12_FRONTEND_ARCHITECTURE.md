# T12 — Dear ImGui Frontend Architecture Notes

**Status:** Working implementation plan for the T12 frontend PR. The product direction is a single, Xemu-inspired Y2KBox GUI integrated into the existing QEMU/SDL2 application. Do not expand this task into a multi-instance manager or a separate supervising launcher.

## Project constraints

- Keep the existing QEMU SDL2 display backend and SDL2 runtime. Do not migrate to SDL3.
- Integrate the GUI into the existing Y2KBox application, following Xemu's in-process frontend approach where compatible with Y2KBox's architecture.
- Do not replace or rework the VMVGA/SVGA3D/DXVK rendering path as part of T12.
- Preserve the fixed, non-resizable guest display window, guest-resolution-driven sizing, fullscreen behavior, and existing keyboard/mouse controls.
- Keep Linux KVM-only and Windows TCG-only runtime policy unchanged.
- Keep the XP machine type, CPU model, vCPU count, display device, and pointing-device configuration fixed. RAM is the one hardware resource the user may adjust through a dedicated GUI setting; default it to 2048 MiB. Do not expose raw QEMU arguments or unsupported hardware choices.
- This is a single-instance frontend for Y2KBox's existing VM configuration. Do not add multiple VM profiles, per-instance disk inventories, instance creation/selection, or a separate launcher process as part of T12.

## Xemu reference: the intended direction

Xemu is a QEMU fork and a strong reference for this project. Its GUI already demonstrates the kind of integrated emulator interface Y2KBox needs.

Relevant upstream areas:

- `ui/xemu.c`: custom SDL display integration, QEMU console/display callbacks, SDL event processing, and coordination with QEMU's main loop and input handling.
- `ui/xui/`: Dear ImGui-based interface, including settings views and reusable UI controls.
- `ui/xui/main-menu.cc`: main-menu and settings organization. Its Display view includes a persistent **Fullscreen on startup** preference.
- Xemu's event path gives its HUD first access to SDL events and suppresses guest keyboard/mouse delivery when the UI is actively capturing those inputs.

Use Xemu's overall GUI structure, interaction model, and QEMU integration as the starting reference. Adapt its relevant UI ideas to Y2KBox's smaller scope and fixed XP hardware rather than inventing an elaborate launcher architecture.

**Version caveat:** current Xemu upstream has moved to SDL3. Y2KBox must remain on SDL2. Treat Xemu as an architectural and UX reference; do not copy SDL3-specific APIs or migrate Y2KBox's SDL dependency.

## Y2KBox integration baseline

The existing QEMU SDL2 backend in `ui/sdl2.c` already owns the SDL window lifecycle, event pump, fullscreen state, keyboard/mouse handling, and QEMU `DisplayChangeListener` integration.

Relevant existing structures and paths include:

- `sdl2_display_init()` initializes SDL and creates the console/window state.
- `sdl2_poll_events()` is the existing SDL event pump and dispatches keyboard, mouse, window, and quit events.
- `dcl_2d_ops` and `dcl_gl_ops` connect QEMU display updates and refreshes to the SDL2 presentation path.
- `sdl_cleanup()` unregisters display listeners and destroys SDL resources.

Integrate Dear ImGui into this existing application and lifecycle. Do not introduce a second competing SDL event pump, duplicate ownership of the guest display, or a second display path that bypasses QEMU's existing callbacks. UI input capture must be explicit: when the UI consumes a keyboard or mouse event, it must not also be injected into the XP guest; when the UI is not capturing input, existing guest input behavior must remain unchanged.

Identify which existing SDL2 renderer/context path is active in the supported product configuration and select a compatible Dear ImGui renderer backend. Do not assume Xemu's current SDL3 rendering arrangement can be transplanted unchanged. Do not let ImGui initialization or rendering interfere with VMVGA/DXVK resource ownership or presentation.

## GUI scope

Build a cohesive Xemu-inspired GUI for the existing Y2KBox VM, including:

- A main menu / home view for starting and managing the existing VM lifecycle.
- Settings organized into clear sections, following Xemu's approach.
- A **RAM** setting, defaulting to **2048 MiB**, applied on the next VM start. Keep the fixed machine/CPU/vCPU and all other virtual hardware choices out of the settings UI.
- Storage and media controls: select an existing qcow2 system hard-disk image, with optional floppy disk image and CD/DVD disc image; remember the selected paths for the single machine, and support removable-media insert/eject or replacement operations. A system disk must be selected before starting a guest installation; floppy and CD/DVD media are optional. Do not create or convert images in the GUI.
- Display preferences, including **Start in Fullscreen Mode** (off by default).
- Diagnostic logging selection: **Simple / Full** (Simple by default; no Off profile).
- Runtime status, useful error reporting, and appropriate confirmation for destructive operations.

Keep the configuration surface intentionally limited to Y2KBox's supported hardware and workflows. Do not build a generic QEMU configuration editor.

## Fixed-machine startup and command-line policy

The normal product launch must be a one-step GUI experience: the user launches `y2kbox.exe`, and Y2KBox starts the predefined XP machine using its built-in configuration. Users must not need to supply QEMU command-line arguments, write launch scripts, or choose machine hardware settings.

- Keep the machine type fixed internally to the sole supported PC machine; users must not be able to select or override it in the GUI or normal product workflow. The current documented launch also supplies `kernel-irqchip=off` through `-M`; migrate that required property into Y2KBox's built-in machine configuration before removing the user-selectable `-machine` / `-M` path under **T01**. Product startup must not allow a user QEMU config file to override the fixed machine configuration.
- Do **not** remove RAM configurability or the underlying `-m`/memory-configuration path. The machine defaults to 2048 MiB, and a dedicated GUI setting will let users choose the RAM allocation. The GUI should apply that setting through the supported internal configuration path; users should not need to construct a `-m` command themselves.
- The already-removed `-smp` option stays removed; the machine always has one vCPU.
- The `-cpu` option and CPU-feature selection machinery belong to the corresponding fixed-CPU work in **T02**; the product must always use `xp-p4`.
- Do not implement a generic command-line editor, arbitrary QEMU argument passthrough, or a user-facing terminal/advanced-arguments field.
- This does **not** require deleting every internal QEMU option or breaking CI, headless smoke tests, developer diagnostics, or maintenance workflows. Retain only the non-product/internal switches that are demonstrably needed for those workflows, and keep them out of the ordinary user launch experience.
- The integrated GUI is not a separate launcher process. It remains part of the single Y2KBox executable and controls the existing VM lifecycle through the in-process QEMU integration. The built-in startup configuration supplies the fixed machine properties, `xp-p4`, one vCPU, the selected RAM amount, and the supported devices; it must not depend on user-authored QEMU configuration files or raw command-line arguments.

Treat T01's fixed-machine cleanup (while retaining GUI-controlled RAM configurability) and T02's fixed-CPU cleanup as implementation dependencies for the final product experience. Do not mark either upstream task complete merely because the GUI hides its controls; the underlying unsupported configuration paths must actually be removed or made unavailable and validated separately.

Existing runtime shortcuts remain authoritative: `Ctrl+Alt+F` toggles fullscreen and `Ctrl+Alt+L` starts/stops or triggers the current mode's diagnostic capture behavior. The GUI settings must preserve the existing diagnostic semantics.

## Portable first-run configuration and startup sequencing

Y2KBox is a portable application. Store its user preferences in `preferences.ini` in the same directory as the running `y2kbox` executable (Windows: `y2kbox.exe`). Do not use the Windows registry or a mandatory per-user application-data directory for product preferences.

Persist at least:
- The selected system HDD image path (required to start the VM).
- Optional floppy and CD/DVD image paths.
- RAM allocation (2048 MiB default).
- Start in Fullscreen Mode (off by default).
- Diagnostic Logging (Simple by default; Full is optional).
- Whether the first-launch tutorial has been shown.

The first launch, when no preferences file exists, must show a concise tutorial message box. Explain that users must create an existing virtual HDD image themselves with a separately obtained `qemu-img`; Y2KBox does not bundle `qemu-img` and does not create images. Direct the user to **Settings → HDD Image** to select that image. The tutorial must not be a dead end: dismissing it leaves the application open and its settings accessible.

Do not start or initialize the XP guest until a valid system HDD image has been selected. If no system image is configured, keep the frontend available, disable the VM Start action, and show an actionable explanation directing the user to **Settings → HDD Image**. Optional floppy and CD/DVD images must not block startup. Validate that a selected path exists before attempting startup, and report QEMU/backend errors clearly if the image cannot actually be opened.

The current prototype calls `qemu_init(argc, argv)` in `system/main.c` before QEMU creates the SDL window and initializes the ImGui overlay. Therefore, a post-`qemu_init` menu cannot configure the initial system disk or other machine-start options in time. The product path needs a pre-VM frontend/bootstrap phase that loads `preferences.ini`, lets the user select the required HDD, and only then builds the internal QEMU configuration and initializes the guest. Keep this in the same executable and process; it is not a separate launcher. Do not solve this by starting a diskless guest and relying on unsupported assumptions about hot-plugging the system disk. Preserve the existing generic QEMU command-line entry path for CI, headless smoke tests, and developer workflows.

Resolve the executable directory from the actual executable location, not the process working directory, so launching Y2KBox through a shortcut or from another current directory still reads and writes the correct `preferences.ini`. If the executable directory is not writable, report that preferences could not be saved; do not silently fall back to a different location or claim persistence succeeded. Treat a missing/unreadable preferences file as first-run defaults, with a clear error if an existing file cannot be parsed or updated safely. The selected media paths may refer outside the application directory; moving the Y2KBox folder does not automatically move those external images.

## Product executable and virtual-disk distribution

- The user-facing Windows executable should be named `y2kbox.exe`; users should not need to launch or identify the product as `qemu-system-i386.exe`. This remains the same integrated QEMU-derived emulator, not a separate launcher or a replacement emulation engine.
- Do not include `qemu-img.exe` in the Y2KBox distribution or expose virtual-disk creation as a GUI feature. Users create their own virtual disk images with a separately obtained `qemu-img`, following documented instructions, then select an existing image in Y2KBox.
- Keep the runtime GUI focused on attaching and using existing supported disk images. Do not add disk-image creation, conversion, or management tooling to the frontend.
- Update CI packaging, smoke tests, artifact contents, and user documentation to use the Y2KBox executable name and omit the standalone `qemu-img` executable. Do not remove QEMU's internal image-format support needed to open existing images.

## Confirmed presentation path and first renderer backend

The source trace now confirms that the DXVK WSI is **not** the visible Y2KBox display:

- On Linux, `vmware_vga_dxvk_wsi.c` creates a headless WSI shim for DXVK's off-screen D3D9 renderer.
- On Windows, it creates a separate hidden Win32 `HWND` so the D3D device has a valid device window.
- The guest's presented 3D surface is read back/copied into Y2KBox's normal VMware SVGA scanout buffer. The VMware display device then queues QEMU console damage, and QEMU's SDL2 frontend presents the visible image.

For the documented product path (`-display sdl`, with SDL OpenGL disabled), the visible frame is composed in `ui/sdl2-2d.c`: QEMU uploads its display surface to an SDL texture, copies that texture to the existing `SDL_Renderer`, and calls `SDL_RenderPresent()`. This is the common presentation point on both supported host platforms. It does not require changing the DXVK renderer, WSI shim, guest driver, or QEMU display surface.

**First integration choice:** use Dear ImGui's SDL2 platform backend (`imgui_impl_sdl2`) and SDL2 renderer backend (`imgui_impl_sdlrenderer2`) on that existing primary-window `SDL_Renderer`. Render the UI after the guest texture copy and before the existing `SDL_RenderPresent()`. Keep the current OpenGL display path untouched in this first milestone; the product's normal `-display sdl` path uses the SDL_Renderer route. The ImGui backend requires SDL 2.0.17+, and Y2KBox's logical-size mouse mapping uses `SDL_RenderWindowToLogical` (SDL 2.0.18+), so the build will explicitly require SDL 2.0.18+.

On Windows, the current SDL2-compat runtime package also includes `SDL3.dll` because the SDL2 compatibility DLL loads it dynamically. This is a runtime implementation dependency only: Y2KBox and the Dear ImGui frontend continue to compile against and use SDL2 APIs; this is not an SDL3 frontend migration.

Xemu remains the reference for the in-process GUI lifecycle and event policy: feed SDL events to ImGui before guest input, then suppress guest delivery only while ImGui reports that it wants keyboard or mouse capture. Preserve Y2KBox's existing host shortcuts (`Ctrl+Alt+F`, `Ctrl+Alt+G`, and `Ctrl+Alt+L`) even while the UI is open. A key or mouse-button press consumed by the UI must also have its matching release consumed, so a guest key/button cannot become stuck.

Dear ImGui will be pinned to upstream v1.91.9b (commit `f5befd2d29e66809cd1110a152e375a7f1981f06`), using only the core sources and the two SDL2 backends needed here. Its upstream license is MIT. No SDL3 APIs or Xemu-specific Xbox UI systems are included.

## Dependency and licensing approach

Start with upstream Dear ImGui core and only the SDL2 platform/renderer backend actually required by the selected integration. Keep the dependency footprint small. Do not import Xemu-specific Xbox systems, its SDL3 integration, unrelated widgets, icon packs, or helper libraries wholesale.

Record the exact upstream revision, license, files included, and any local patches when the dependency is selected. Verify that the chosen integration and its dependencies are compatible with Y2KBox's GPL-2.0 licensing and Windows/Linux build setup.

## Implementation sequence

1. **Minimal integration:** integrate Dear ImGui into the existing SDL2/QEMU application and render a basic UI without changing guest rendering or input behavior.
2. **Event and lifecycle correctness:** route SDL events through the existing event pump, implement correct UI keyboard/mouse capture, and ensure clean initialization/shutdown.
3. **Xemu-inspired interface:** build the main menu, navigation, settings views, and runtime status around the existing single VM.
4. **Persistent preferences:** implement Start in Fullscreen Mode, RAM (2048 MiB default), and Diagnostic Logging Simple/Full (Simple default) with the established defaults, persistence, restart requirements, and shortcut/capture semantics.
5. **Supported VM controls:** expose existing qcow2 hard-disk selection, optional ISO/CD and floppy selection/eject/replacement, and single-VM lifecycle operations with safe file pickers and clear error handling.
6. **Polish and validation:** finish documentation and run Windows/Linux CI; owner performs XP guest visual, input, fullscreen, and media-operation checks on CI artifacts.

Each milestone should leave the branch buildable and reviewable. Keep implementation commits focused; consolidate Markdown updates into one documentation commit for the task.

## First integration acceptance criteria

- Dear ImGui renders within the existing Y2KBox SDL2/QEMU application.
- The existing SDL2 event pump remains the single event owner.
- UI keyboard/mouse capture does not leak input into the XP guest, and uncaptured input continues to work as before.
- No change to VMVGA/DXVK rendering, guest display dimensions, fullscreen toggle behavior, or guest mouse behavior.
- Initialization and shutdown release all ImGui/SDL resources cleanly.
- Windows and Linux CI build paths remain intact. CI build success is not a substitute for owner-run XP guest visual/input validation.

## Reference links

- Xemu SDL display integration: https://github.com/xemu-project/xemu/blob/master/ui/xemu.c
- Xemu Dear ImGui main menu/settings: https://github.com/xemu-project/xemu/blob/master/ui/xui/main-menu.cc
- Xemu UI source: https://github.com/xemu-project/xemu/tree/master/ui/xui
- Xemu repository: https://github.com/xemu-project/xemu
- Dear ImGui: https://github.com/ocornut/imgui
