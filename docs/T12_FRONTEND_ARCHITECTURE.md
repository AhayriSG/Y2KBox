# T12 — Dear ImGui Frontend Architecture Notes

**Status:** Initial architecture investigation for the T12 implementation PR. This is a working design note, not a frozen architecture. The first implementation milestone is a small, measurable SDL2 + Dear ImGui integration prototype; broader launcher and instance-management work follows after the integration boundary is proven.

## Project constraints

- Keep the existing QEMU SDL2 display backend and SDL2 runtime.
- Do not migrate to SDL3.
- Do not replace or rework the VMVGA/SVGA3D/DXVK rendering path as part of T12.
- Preserve the fixed, non-resizable guest display window, guest-resolution-driven sizing, fullscreen behavior, and existing keyboard/mouse controls.
- Keep Linux KVM-only and Windows TCG-only runtime policy unchanged.
- Keep the fixed XP guest hardware target. The GUI must not expose unsupported RAM, CPU, SMP, display, or pointing-device choices.
- Persist instance-specific configuration independently. Do not turn the launcher into a list of hard-coded vendor/demo machine presets.

## Xemu reference: what is useful

Xemu is a QEMU fork and a strong reference for integrating an emulator UI with QEMU rather than building a generic external launcher.

Relevant upstream areas:

- `ui/xemu.c`: custom SDL display integration, QEMU console/display callbacks, SDL event processing, and coordination with QEMU's main loop and input handling.
- `ui/xui/`: Dear ImGui-based interface, including settings views and reusable UI controls.
- `ui/xui/main-menu.cc`: a useful example of organizing settings into focused views. Its Display view includes a persistent **Fullscreen on startup** preference.
- Xemu's event path gives its HUD first access to SDL events and suppresses guest keyboard/mouse delivery when the UI is actively capturing those inputs. This is an important pattern to study for avoiding accidental guest input while interacting with menus.

**Version caveat:** current Xemu upstream has moved to SDL3. Y2KBox must remain on SDL2. Treat Xemu as an architectural and UX reference; do not copy SDL3-specific APIs or migrate Y2KBox's SDL dependency.

## Y2KBox integration baseline

The existing QEMU SDL2 backend in `ui/sdl2.c` already owns the SDL window lifecycle, event pump, fullscreen state, keyboard/mouse handling, and QEMU `DisplayChangeListener` integration.

Relevant existing structures and paths include:

- `sdl2_display_init()` initializes SDL and creates the console/window state.
- `sdl2_poll_events()` is the existing SDL event pump and dispatches keyboard, mouse, window, and quit events.
- `dcl_2d_ops` and `dcl_gl_ops` connect QEMU display updates and refreshes to the SDL2 presentation path.
- `sdl_cleanup()` unregisters display listeners and destroys SDL resources.

The ImGui integration must fit into this lifecycle. Do not introduce a second competing SDL event pump, duplicate ownership of the same guest display, or a second display path that bypasses QEMU's existing callbacks. UI input capture must be explicit: when the UI consumes a keyboard or mouse event, it must not also be injected into the XP guest; when the UI is not capturing input, existing guest input behavior must remain unchanged.

The first prototype must establish which existing SDL2 renderer/context path is active in the supported product configuration and select a compatible Dear ImGui renderer backend. Do not assume that Xemu's current OpenGL/SDL3 rendering arrangement can be transplanted unchanged. Do not let ImGui initialization or rendering interfere with VMVGA/DXVK resource ownership or presentation.

## Product shape and an architectural question to resolve

T12's intended product is an instance manager plus the running VM display:

- Users can create and manage multiple independent XP instances.
- Each instance owns its configuration and system qcow2 disk.
- The launcher exposes only supported configuration choices and the supported media operations.
- The GUI includes display preferences, including **Start in Fullscreen Mode** (off by default), and diagnostic mode selection (**Off / Simple / Full**, off by default).
- Existing runtime shortcuts remain authoritative: `Ctrl+Alt+F` toggles fullscreen and `Ctrl+Alt+L` starts/stops or triggers the current mode's diagnostic capture behavior.

A key design question remains open: whether the pre-boot instance manager should be hosted in the QEMU process, or whether a small SDL2/ImGui launcher should supervise a QEMU process. Xemu is evidence for the in-process QEMU integration approach, but its UI/product lifecycle is not identical to Y2KBox's multi-instance launcher requirement. Investigate QEMU initialization, machine creation, display startup, and shutdown before choosing. Do not commit to a process model merely because it is easier to prototype.

## Dependency and licensing approach

Start with upstream Dear ImGui core and only the SDL2 platform/renderer backend actually required by the selected integration. Keep the dependency footprint small. Do not import Xemu-specific Xbox UI systems, its SDL3 integration, unrelated widgets, icon packs, or helper libraries wholesale.

Record the exact upstream revision, license, files included, and any local patches when the dependency is selected. Verify that the chosen integration and its dependencies are compatible with Y2KBox's GPL-2.0 licensing and Windows/Linux build setup.

## Proposed implementation sequence

1. **Architecture spike:** map the QEMU startup/shutdown lifecycle, SDL2 renderer/context path, event ownership, and configuration persistence. Decide whether the frontend is in-process or a supervising launcher based on evidence.
2. **Minimal UI prototype:** render a Dear ImGui window using the existing SDL2 integration, with correct event routing and clean initialization/shutdown. No changes to guest display geometry, VMVGA/DXVK rendering, or guest input semantics.
3. **Persistent settings:** add the GUI settings model and persistence, including Start in Fullscreen Mode and Debug Mode Off/Simple/Full. Keep defaults Off/windowed and preserve existing shortcuts/capture semantics.
4. **Instance manager:** create/list/select independent instances and safely load/save their per-instance configuration and disk association.
5. **Media and device controls:** add supported disk, floppy, ISO, CD insert/eject, and explicitly supported device selectors from the T12 task definition. Do not expose unsupported choices.
6. **Runtime integration and polish:** lifecycle controls, status/errors, file pickers, documentation, and full Windows/Linux CI validation.

Each milestone should leave the branch in a buildable, reviewable state. Keep implementation commits focused; consolidate Markdown updates into one documentation commit for the task.

## First prototype acceptance criteria

- Dear ImGui renders through the selected existing SDL2 presentation path.
- The existing SDL2 event pump remains the single event owner.
- UI keyboard/mouse capture does not leak input into the XP guest, and uncaptured input continues to work as before.
- No change to VMVGA/DXVK rendering, guest display dimensions, fullscreen toggle behavior, or guest mouse behavior.
- Initialization and shutdown release all ImGui/SDL resources cleanly.
- The Windows and Linux CI build paths remain intact. CI build success is not a substitute for owner-run XP guest visual/input validation.

## Reference links

- Xemu SDL display integration: https://github.com/xemu-project/xemu/blob/master/ui/xemu.c
- Xemu Dear ImGui main menu/settings: https://github.com/xemu-project/xemu/blob/master/ui/xui/main-menu.cc
- Xemu repository: https://github.com/xemu-project/xemu
- Dear ImGui: https://github.com/ocornut/imgui
