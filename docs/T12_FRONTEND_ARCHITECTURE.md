# T12 — Dear ImGui Frontend Architecture Notes

**Status:** Working implementation plan for the T12 frontend PR. The product direction is a single, Xemu-inspired Y2KBox GUI integrated into the existing QEMU/SDL2 application. Do not expand this task into a multi-instance manager or a separate supervising launcher.

## Project constraints

- Keep the existing QEMU SDL2 display backend and SDL2 runtime. Do not migrate to SDL3.
- Integrate the GUI into the existing Y2KBox application, following Xemu's in-process frontend approach where compatible with Y2KBox's architecture.
- Do not replace or rework the VMVGA/SVGA3D/DXVK rendering path as part of T12.
- Preserve the fixed, non-resizable guest display window, guest-resolution-driven sizing, fullscreen behavior, and existing keyboard/mouse controls.
- Keep Linux KVM-only and Windows TCG-only runtime policy unchanged.
- Keep the fixed XP guest hardware target. The GUI must not expose unsupported RAM, CPU, SMP, display, or pointing-device choices.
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
- Supported storage and media controls, including the existing virtual disk and supported ISO/CD/floppy operations.
- Display preferences, including **Start in Fullscreen Mode** (off by default).
- Diagnostic mode selection: **Off / Simple / Full** (Off by default).
- Runtime status, useful error reporting, and appropriate confirmation for destructive operations.

Keep the configuration surface intentionally limited to Y2KBox's supported hardware and workflows. Do not build a generic QEMU configuration editor.

Existing runtime shortcuts remain authoritative: `Ctrl+Alt+F` toggles fullscreen and `Ctrl+Alt+L` starts/stops or triggers the current mode's diagnostic capture behavior. The GUI settings must preserve the existing diagnostic semantics.

## Presentation-path finding before ImGui rendering work

The initial source review confirms that Y2KBox's QEMU SDL2 display backend has two distinct presentation paths:

- With SDL OpenGL disabled (the documented `-display sdl` launch), `sdl2.c` creates an `SDL_Renderer`; `sdl2-2d.c` uploads the QEMU display surface, copies it, and presents it.
- With SDL OpenGL enabled, `sdl2-gl.c` owns an SDL GL context and presents through `SDL_GL_SwapWindow()`.

However, Y2KBox's VMVGA/DXVK output also has its own WSI integration in `hw/display/vmware_vga_dxvk_wsi.c`. That code exposes SDL2/SDL3-compatible Vulkan WSI shims (and a Win32 HWND path on Windows). Therefore, the mere presence of an SDL2 `SDL_Renderer` does **not** prove that drawing an ImGui overlay through that renderer will compose with the actual DXVK guest frame. Likewise, copying Xemu's OpenGL overlay path would be unsafe without proving that the active Y2KBox window/context and DXVK presentation path are compatible.

Xemu's current `ui/xemu.c` provides a useful concrete pattern: it processes HUD events before guest input, renders the HUD into the same OpenGL frame, then performs the final present/swap. Its build also includes Dear ImGui and its UI sources directly in the QEMU build. The key concept to reproduce is shared-frame composition and explicit event capture—not Xemu's SDL3-specific calls or its renderer assumptions.

**Required next investigation:** trace the Windows and Linux Y2KBox DXVK WSI window/swapchain creation and final present path, then identify the supported common composition point for ImGui. If the existing output path cannot safely host an overlay, resolve that with the smallest compatible integration change rather than adding a second window or changing the guest renderer. Do not choose SDL_Renderer2 or OpenGL3 backend until this is demonstrated.

## Dependency and licensing approach

Start with upstream Dear ImGui core and only the SDL2 platform/renderer backend actually required by the selected integration. Keep the dependency footprint small. Do not import Xemu-specific Xbox systems, its SDL3 integration, unrelated widgets, icon packs, or helper libraries wholesale.

Record the exact upstream revision, license, files included, and any local patches when the dependency is selected. Verify that the chosen integration and its dependencies are compatible with Y2KBox's GPL-2.0 licensing and Windows/Linux build setup.

## Implementation sequence

1. **Minimal integration:** integrate Dear ImGui into the existing SDL2/QEMU application and render a basic UI without changing guest rendering or input behavior.
2. **Event and lifecycle correctness:** route SDL events through the existing event pump, implement correct UI keyboard/mouse capture, and ensure clean initialization/shutdown.
3. **Xemu-inspired interface:** build the main menu, navigation, settings views, and runtime status around the existing single VM.
4. **Persistent preferences:** implement Start in Fullscreen Mode and Debug Mode Off/Simple/Full with the established defaults, persistence, and shortcut/capture semantics.
5. **Supported VM controls:** expose existing disk, ISO/CD, floppy, and lifecycle operations with safe file pickers and clear error handling.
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
