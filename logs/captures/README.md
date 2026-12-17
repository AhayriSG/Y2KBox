# Diagnostic captures

This directory contains selected host-side diagnostic captures retained as
examples and evidence for specific investigations. It is **not** the live
output directory for Y2KBox captures, and the instructions below describe the
current capture workflow rather than the older Simple/Full modes.

## Current capture workflow

Y2KBox uses one unified **Detailed** capture mode:

- Press **Ctrl+Alt+L** to start a capture. It stops automatically after
  **5 seconds**.
- To stop it sooner, release the hotkey keys and press **Ctrl+Alt+L** again.
- Y2KBox streams the capture into a timestamped
  `y2kbox-log-YYYYMMDD-HHMMSS.log.gz` file in the launch working directory.
  Existing files are not overwritten; a numeric suffix is added if needed.
- The capture includes the enabled host-side diagnostic events, performance
  statistics, and logger-overhead measurements. The logger writes gzip data
  asynchronously while the capture is active; there is no separate Simple
  capture that needs manual compression.
- On stop, incidental stderr output is appended to the log. When the build has
  both the existing PNG and Pixman support, Y2KBox also saves a matching
  `.png` snapshot of the last CPU-side guest display surface beside the log.
  Builds without those features report that the snapshot is unavailable.
- The host log and PNG are separate from guest-side files such as
  `C:\y2kbox_d3d8_trace.txt` and `C:\y2kbox_d3d9_trace.txt`; guest traces
  are not automatically included in the host capture.

See [the diagnostic workflow and capture details](../../docs/DIAGNOSTICS.md)
for the complete instructions, including guest telemetry, performance
interpretation, and graphics-specific diagnostics.

## Working with retained captures

When asking a coding agent to investigate a retained capture, provide its exact
repository-relative path and the matching PNG when one is present. The agent
can inspect the compressed log directly from its repository checkout; there is
no need to paste the entire log into chat.

On systems with gzip, inspect a capture with:

```sh
gzip -dc logs/captures/y2kbox-log-YYYYMMDD-HHMMSS.log.gz
```

Commit only captures that provide useful, reproducible evidence for an
investigation, rather than every temporary capture. Keep the original
timestamped filename and include the matching PNG when available. Avoid
including unrelated personal data, credentials, or other secrets in logs.

The sections below document additional records that were added for particular
graphics investigations. They are supplemental notes about the contents and
limitations of those records, not instructions to enable an obsolete capture
mode.

## Joint Operations: D3D8 environment-mapped canopy investigation

Detailed captures include these texgen records when a validated draw uses
3D texture-coordinate transforms or nonzero texture-coordinate generation:

- `VMVGA-D3D9-TEXGEN-MATRIX`: guest WORLD, VIEW and TEXTURE0 matrices, each
  tagged with frame, FIFO/event sequence, context and validity.
- `VMVGA-D3D9-TEXGEN-STATE`, `VMVGA-D3D9-TEXGEN-MATERIAL`, and
  `VMVGA-D3D9-TEXGEN-LIGHT`: transform flags/generation, material colors and
  shininess, plus enabled light data.
- `VMVGA-CUBEMAP-SHADOW`: bound cube texture SID, format, and per-face
  level-zero dimensions, pitch, byte count, average RGB (for
  `X8R8G8B8`/`A8R8G8B8`), and FNV-1a checksum of the CPU shadow. Faces are
  labeled `+X`, `-X`, `+Y`, `-Y`, `+Z`, `-Z`. Average colours and hashes
  share the existing 2 MiB per-record budget; missing, unsupported-format,
  invalid-layout and over-budget faces are explicit.

Average colours and checksums describe CPU-shadow contents only; they do not
guarantee that the shadow is current with GPU-rendered contents or that the
face orientation is correct. These records are emitted only during an active Detailed capture and do
not change rendering, synchronization, upload policy or GPU scheduling.

## Detailed-capture resource and draw records

The Detailed capture includes the following higher-volume VMVGA records for resource updates and draw-state analysis:

- `VMVGA-D3D9-BUFFER-DEFER`: each guest buffer write range and the merged deferred range.
- `VMVGA-D3D9-BUFFER-UPLOAD`: the native D3D9 Lock range, flags/mode, decision reason, flush cause, host capacity and copied bytes. Direct full-buffer DISCARD uploads and deferred range flushes are separate records.
- `VMVGA-RESOURCE-UPDATE`: guest-backed image/buffer subresource, update box, row/plane layout, byte count and selected backend. The record is emitted after guest MOB bytes reach the CPU shadow, before native upload completion.
- `VMVGA-D3D9-GEOMETRY`: FIFO-sequenced draw-range summary with render target, viewport, primitive/index range, stream count, and CPU-shadow raw vertex-input position/TEXCOORD0 UV bounds for FLOAT1–FLOAT4 elements. Both indexed and non-indexed draws are decoded. `bounds_reason` identifies unsupported formats, missing shadows, invalid ranges/indices, instancing, or the 65,536-vertex safety cap. These are raw vertex-input values, not screen-space bounds.
- `VMVGA-FRAME`: capture-local `frame_id` boundaries at guest `SVGA_3D_CMD_PRESENT` commands. Draws before the next guest PRESENT belong to the current ID. This is a guest-command frame boundary, not a host SDL presentation/vblank identifier; `seq` remains the event/FIFO correlation sequence and is not a frame number.
- `VMVGA-D3D9-STATE-SNAPSHOT`: one snapshot for each validated D3D9 draw command, including `frame`, `seq`, context, viewport/scissor, all bound render-target slots with live dimensions/format, shader bindings, every valid texture/sampler state, bound texture SIDs with live dimensions/format/mip count, and every valid render state. It records the guest context state at draw submission so the active state can be reconstructed without guessing from isolated bind events; it does not claim that native host state application succeeded.
- `Y2KBOX-DIAG pixel_snapshot=one_png_on_stop`: Detailed capture writes one PNG beside the log when the build has the existing optional libpng and Pixman support (`CONFIG_PNG` and `CONFIG_PIXMAN`). It copies the last CPU-side guest `DisplaySurface` into RGB before encoding, so it does not call `SDL_RenderReadPixels`/`glReadPixels` or force a GPU readback. Direct GPU scanout is skipped. Builds without those existing features log `pixel_snapshot=unavailable`; after capture, the log records `pixel_snapshot_result=saved`, `not-saved`, or `unavailable`. No new image dependency is added.
- `VMVGA-RENDER-CORRELATION`: readback submit/ready/retire events tagged with the last observed FIFO sequence. Since readback polling can be asynchronous, `last_fifo_seq` is a correlation hint, not always the originating command.

The graphics records do not dump texture-resource pixels or force GPU readbacks. The separate one-PNG snapshot captures only the CPU-side guest display surface. Do not infer that a SID is the minimap/HUD from its dimensions or draw pattern alone; use the resource updates, draw bindings, geometry evidence, snapshot and owner-visible capture together. These records are emitted as part of the Detailed capture; there is no separate Simple capture mode.
