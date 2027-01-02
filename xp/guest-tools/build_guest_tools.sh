#!/usr/bin/env bash
set -euo pipefail

# Build Y2KBox Windows XP Guest Tools (y2kbox_gpu.dll + Y2KBoxTools.exe)
# and package them into y2kbox-tools.iso.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT_DIR="${1:-build/guest-tools}"
CC="${MINGW_I686_CC:-i686-w64-mingw32-gcc}"
OBJDUMP="${MINGW_I686_OBJDUMP:-i686-w64-mingw32-objdump}"

mkdir -p "$OUT_DIR"

COMMON_CFLAGS=(
    -O2
    -Wall
    -Wextra
    -Werror
    -D_WIN32_WINNT=0x0501
    -DWINVER=0x0501
    -static-libgcc
)

echo "[guest-tools] Compiling D3D telemetry probe with frame pointers..."
"$CC" "${COMMON_CFLAGS[@]}" -fno-omit-frame-pointer \
    -c -o "$OUT_DIR/y2kbox_d3d_perf.o" \
    "$SCRIPT_DIR/y2kbox_d3d_perf.c"

echo "[guest-tools] Compiling y2kbox_gpu.dll with $CC..."
"$CC" "${COMMON_CFLAGS[@]}" \
    -shared \
    -Wl,--subsystem,windows:5.01 \
    -o "$OUT_DIR/y2kbox_gpu.dll" \
    "$SCRIPT_DIR/y2kbox_gpu.c" \
    "$SCRIPT_DIR/y2kbox_gpu_patch.c" \
    "$SCRIPT_DIR/y2kbox_d3d9_trace.c" \
    "$SCRIPT_DIR/y2kbox_d3d9_dev_trace.c" \
    "$SCRIPT_DIR/y2kbox_ddraw_trace.c" \
    "$SCRIPT_DIR/y2kbox_ddraw_p8_compat.c" \
    "$SCRIPT_DIR/y2kbox_ddraw_p8_surface.c" \
    "$SCRIPT_DIR/y2kbox_ddraw_ck_compat.c" \
    "$SCRIPT_DIR/y2kbox_d3d8_vsconst.c" \
    "$OUT_DIR/y2kbox_d3d_perf.o" \
    "$SCRIPT_DIR/y2kbox_vmport_client.c" \
    -lkernel32 -luser32
rm -f "$OUT_DIR/y2kbox_d3d_perf.o"

echo "[guest-tools] Compiling Y2KBoxTools.exe with $CC..."
"$CC" "${COMMON_CFLAGS[@]}" \
    -mwindows \
    -Wl,--subsystem,windows:5.01 \
    -o "$OUT_DIR/Y2KBoxTools.exe" \
    "$SCRIPT_DIR/y2kbox_tools_installer.c" \
    "$SCRIPT_DIR/y2kbox_d3d9_probe.c" \
    "$SCRIPT_DIR/y2kbox_dll_deploy.c" \
    "$SCRIPT_DIR/y2kbox_vmport_client.c" \
    -lkernel32 -luser32 -lgdi32 -ladvapi32

echo "[guest-tools] Compiling standalone D3D telemetry unit test with $CC..."
"$CC" "${COMMON_CFLAGS[@]}" -fno-omit-frame-pointer \
    -o "$OUT_DIR/test_d3d_perf.exe" \
    "$SCRIPT_DIR/test_d3d_perf.c" \
    -lkernel32 -luser32

if command -v "$OBJDUMP" >/dev/null 2>&1; then
    echo "[guest-tools] Verifying Windows XP PE32 imports..."
    for bin in "$OUT_DIR/y2kbox_gpu.dll" "$OUT_DIR/Y2KBoxTools.exe" "$OUT_DIR/test_d3d_perf.exe"; do
        imports="$("$OBJDUMP" -p "$bin" | awk '/DLL Name:/ {print tolower($3)}' | sort -u)"
        echo "  $(basename "$bin") imports: $(echo "$imports" | tr '\n' ' ')"
        for dll in $imports; do
            case "$dll" in
                kernel32.dll|user32.dll|gdi32.dll|advapi32.dll|msvcrt.dll)
                    ;;
                *)
                    echo "ERROR: $bin depends on non-inbox Windows XP DLL: $dll" >&2
                    exit 1
                    ;;
            esac
        done
    done
fi

cat > "$OUT_DIR/AUTORUN.INF" <<'EOF'
[AutoRun]
open=Y2KBoxTools.exe
label=Y2KBox Guest Tools
EOF

cat > "$OUT_DIR/README.txt" <<'EOF'
Y2KBox Windows XP Guest Tools
=============================

Run Y2KBoxTools.exe inside Windows XP and click "Install / Update" once.

For repeated use:
- Copy the entire Y2KBox Guest Tools folder to the Windows XP Desktop. Keep
  Y2KBoxTools.exe and y2kbox_gpu.dll together; this avoids mounting the Guest
  Tools disc every time you open the utility.
- Update Guest Tools whenever Y2KBox is updated. For a clean reinstall, click
  Uninstall, reboot Windows XP, then install/update from the latest package.

What this does:
- Keeps your stock VMware SVGA II driver (PCI 15AD:0405, VMware Tools 10.0.12)
  completely untouched.
- Installs y2kbox_gpu.dll in System32 and registers it via Windows XP
  AppInit_DLLs (never modifies system d3d9.dll or triggers Windows File
  Protection).
- Reports the GPU identity selected in Y2KBox (Settings > Display) to
  Direct3D 9, Direct3D 8, DirectDraw 7, and EnumDisplayDevices callers so
  eligible XP-era games with strict GPU whitelists can enable hardware
  3D acceleration without per-game executable edits.

To switch GPU profiles (NVIDIA GeForce 6800 GT / Native):
- Open Settings > Display in Y2KBox and pick a profile.
- Launch your game again (no Windows XP reboot required).

Additional Direct3D 9 compatibility:
- Includes a targeted compatibility fix for a VMware SVGA 3D driver
  texture-stage validation failure. The driver can return an error without
  writing the requested pass count, causing some games to discard otherwise
  valid materials. The helper supplies the compatible result for eligible
  calls.

Additional Direct3D 8 compatibility:
- The helper includes a targeted fix for VMware SVGA 3D hardware
  vertex-shader rendering. It synchronizes vertex-shader constants that the
  VMware Tools 10.0.12 display driver can fail to upload correctly.
- This has helped resolve graphical issues in games such as Pro Evolution
  Soccer 3. The fix applies to eligible VMware SVGA HAL devices; it is not a
  game-specific patch or a replacement for the VMware display driver.

Additional Direct3D 6 color-keyed texture compatibility:
- On eligible VMware SVGA DirectDraw HAL adapters, the helper handles
  color-keyed managed textures used by Direct3D 6 games. It preserves the
  guest-facing R5G6B5 format and color-key metadata while using compatible
  A1R5G5B5 backing and alpha testing so affected textures can be rendered
  correctly by the VMware SVGA3D path.

Additional DirectDraw 8-bpp compatibility:
- On active VMware SVGA DirectDraw HAL adapters in 8-bpp palettized modes, the
  helper also backs non-3D flipping primary chains with a single-buffered
  primary plus private system-memory backbuffer(s) and places unplaced 8-bpp
  offscreen surfaces in system memory with standard 4-byte-aligned pitches.
- This addresses VMware Tools 10.0.12 8-bpp DirectDraw HAL defects (premature
  mid-frame ScreenTarget flushes during backbuffer blits and non-DWORD-aligned
  VRAM offscreen scanline pitches) without requiring the user to lower Windows
  XP Hardware Acceleration globally.
- Owner testing confirms Army Men: Toys in Space now works correctly with
  full hardware acceleration enabled, with no regressions noticed in other
  tested DirectDraw and Direct3D games.

The helper is selective: the DirectDraw 8-bpp path requires an active VMware
SVGA HAL adapter and does not alter 16/24/32-bpp modes, Direct3D, or the
Windows XP HEL-only configuration. The VMware SVGA II driver itself remains
untouched.

To uninstall:
- Run Y2KBoxTools.exe and click "Uninstall".

Optional D3D diagnostics (off by default):
- Tick "Enable D3D telemetry" in Y2KBoxTools.exe before launching the game. The
  checkbox sets guestinfo.y2kbox.telemetry_enabled=1 over VMPort and creates
  C:\y2kbox_d3d9_trace.txt, enabling D3D8/9 and DirectDraw 1-7 frame-time
  telemetry plus API/startup tracing (including DirectDraw surface/palette/MCI
  video calls and incremental user-mode module maps). Launch the affected game after enabling it,
  then get to the scene where the issue occurs. Start the host Detailed capture
  with Ctrl+Alt+L in that scene and reproduce the problem.
- After exiting the game, collect the guest-side files inside Windows XP:
  C:\y2kbox_d3d9_trace.txt and any game-generated logs (check the game
  installation directory and My Documents/Documents). Separately, on the host,
  collect the matching y2kbox-log-*.log.gz and PNG snapshot from Y2KBox's
  directory as the Y2KBox executable on the host PC.
- The one-shot D3D device-init record is buffered by the host until matching
  frame telemetry arrives during a Detailed capture, the 32-entry pending
  queue evicts its oldest record, or the VM resets. There is no time-based
  expiry, so testers can take as long as needed to reach the affected scene.
  Records are matched by PID, executable name, and the Windows process creation
  timestamp, preventing a reused PID from matching a later process instance.
- Copy the trace file before unchecking the box: disabling telemetry sets the
  VMPort flag to 0 and deletes C:\y2kbox_d3d9_trace.txt. If deletion fails,
  exit all games and retry. The trace file is also still supported as a manual
  trigger: create it yourself to enable D3D9 API tracing without the checkbox.
- The Guest Tools D3D telemetry checkbox enables sparse D3D8 API tracing by
  activating guest telemetry and creating the D3D9 trace trigger. A manually
  created D3D9 trace trigger alone enables the D3D9 tracer, not D3D8 tracing.
  D3D8 tracing writes only failed or slow hooked calls to
  C:\\y2kbox_d3d8_trace.txt (5,000,000 guest RDTSC-cycle threshold). Successful
  slow calls are sampled at most once per method per second; failed calls are
  retained subject to the 256-record per-process limit and 256 KiB shared-file
  cap. Records include PID, process creation time, executable, thread ID,
  latest Present sequence, method, cycles, HRESULT, ustack_status and up to
  three user-mode caller frames as module-relative offsets (ustack=). The
  telemetry probe is built with x86 frame pointers for XP stack walking.
  Status distinguishes successful resolution (ok), raw-address fallback
  (partial), zero captured frames (zero-frames), too few frames (short-stack),
  and a missing capture export (api-missing). These are user-mode call-site
  frames, not a kernel stack or a symbolized driver call stack.
- Before the first retained D3D8 call, the trace attempts one bounded,
  read-only XP kernel-module inventory using NtQuerySystemInformation
  (SystemModuleInformation). Each kmod record contains the guest kernel module
  base, image size and filename, allowing guest PCs from a matching
  Y2KBOX-PROF-JIT host capture to be mapped to modules such as win32k.sys or
  vmx_fb.sys. The query is best-effort; kmod-map reports unavailable if XP
  rejects it. This is an OS-provided module list, not guest-memory scanning.
  The inventory is written once per process and shares the same 256 KiB file
  cap; it does not create guest-PC samples on Linux/KVM hosts.
- Alongside kmod-map, the trace records a bounded, read-only user-mode module
  inventory (umod / umod-map) via Toolhelp32 (CreateToolhelp32Snapshot +
  Module32First/Module32Next), with an initial pass at device creation and one
  deduplicated runtime refresh once frames advance or a 3x hitch occurs, so
  CPL3 guest PCs from Y2KBOX-PROF-JIT map directly to user DLLs (or prove
  execution outside loaded modules).
- y2kbox-telem-stage reports inclusive per-interval count/total kilocycles:
  d=draw, s=render state, x=texture state, r=resource creation, l=Lock,
  p=Present, z=Reset, b=BeginScene, e=EndScene, u=Unlock (tracked resources only). D3D8 and D3D9
  are covered. Nested calls can overlap; do not add stages as exclusive CPU
  buckets.
- y2kbox-telem-frameq reports p50/p90/p95/p99, max_kc, and hitch2x/hitch3x
  over up to 128 Present intervals per API. Hitch counts are samples strictly
  above 2x/3x the window P50. seq is the latest Present sequence. Stage,
  draw, resource, lock, submission and VP records carry the current API sequence;
  CPU records carry both seq8 and seq9. Guest RDTSC values are not calibrated
  wall-clock time; under TCG they are virtual time.
- y2kbox-telem-cpu reports process_x10 and system_x10 (tenths of one vCPU:
  1000=100%), thread count, and top1/top2/top3 busiest thread IDs with their
  CPU x10 values. valid/system_valid indicate whether the respective interval
  delta is available; scan=1 means the system thread snapshot succeeded.
  The telemetry flusher thread is excluded from top-thread ranking.
- y2kbox-telem-cpu-detail splits CPU time into process kernel/user (pk/pu),
  system kernel/user (sk/su), and the busiest thread in kernel/user mode
  (topk/topu, each TID:x10). These are GetProcessTimes/GetThreadTimes
  accounting intervals, not instruction samples; kernel time can include
  driver and Windows kernel work but does not identify a particular module.
- y2kbox-telem-draw reports calls/primitives by D3D primitive type:
  pt=point list, ll=line list, ls=line strip, tl=triangle list,
  ts=triangle strip, tf=triangle fan, other=unrecognized type.
- y2kbox-telem-resource reports successful/failed creation counts for the
  currently hooked 2D textures, render-target/offscreen surfaces, vertex
  buffers and index buffers. The r stage retains aggregate creation timing;
  resource destruction/lifetime counts are not included.
- y2kbox-telem-device reports cooperative-level HRESULT transitions and every
  Reset attempt/result, along with the latest Present sequence.
- y2kbox-telem-init includes adapter/device type, focus/device window, creation
  behavior flags, presentation width/height/format, back-buffer count,
  multisample, swap effect, windowed/depth-stencil settings, flags, refresh
  rate, presentation interval, CreateDevice duration, and hook status.
- D3D frame-time telemetry can also be enabled manually by creating the empty
  C:\y2kbox_d3d_telemetry.txt file while the host flag is unset; an explicit
  host 0/1 takes precedence.
- During an active Detailed capture, each game appends one line per second
  to y2kbox-log-*.log.gz, for example:
  y2kbox-telem api=d3d8 pid=1234 exe=hd2.exe vp=hw ms=5000 frames=300
  frame_kc=16000 max_kc=40000 sub_kc=3000 present_kc=900 lock_kc=0 locks=0 draws=450
- Each hooked CreateDevice sends a one-shot y2kbox-telem-init RPC. The host
  retains it until matching frame telemetry arrives during a Detailed capture,
  the 32-entry pending queue evicts its oldest record, or the VM resets. There
  is no time-based expiry. Matching uses PID, executable name, and Windows
  process creation timestamp; hooks=partial means at least one device vtable
  slot could not be hooked.
- y2kbox-telem-lock records observed lock attempts, including failed calls and
  all pools seen through hooked vtables. Each interval reports nonempty API and
  type groups (vb, ib, ts=texture/surface). d/n/b/o are DISCARD, NOOVERWRITE,
  both flags, or neither; each is count/total RDTSC cycles. t is GetTickCount.
  partial=1: only hooked vtables are observed; sub-surfaces/back buffers and
  other unhooked resources can be missing. These are not complete lock totals;
  timings from concurrent or nested calls may overlap.
- The original lock_kc/locks fields use a fixed pointer table. Collisions evict
  entries and released addresses can become stale, so those fields can miss or
  misclassify calls; they need not equal the observed breakdown.
- y2kbox-telem-vp reports D3D8 SOFTWAREVERTEXPROCESSING samples from
  GetRenderState after CreateDevice (init), SetRenderState (set), Reset (reset),
  ApplyStateBlock (apply), or Present (present): off/on/unknown are sample
  counts. Samples are process-wide, not per-device or per-draw; concurrent
  calls, recording state blocks, unhooked paths, and failed queries mean
  partial=1. They do not prove the mode of every draw or actual execution.
- y2kbox-telem-sub reports per-interval count/total RDTSC cycles by hooked API:
  d=draw, x=SetTexture, s=SetRenderState, p=Present. These split sub_kc, not
  SetTransform or lighting calls, which are outside that metric. Calls can
  overlap; enabled instrumentation itself has overhead.
- Values are per-frame averages in kilocycles of RDTSC: frame = Present to
  Present, sub = D3D draw/state/Present call time (present is the Present part),
  lock = Lock/LockRect stalls on D3DPOOL_DEFAULT, render-target and dynamic
  resources, draws = draw calls per frame, vp = vertex processing (hw/sw/mixed).
- Under TCG (Windows hosts) RDTSC is virtual time: compare values with each
  other, not with wall-clock cycles.

Optional bounded DISCARD correlation (requires telemetry enabled above):
- Create C:\y2kbox_discard_probe.txt before launching the game. Remove it and
  restart the game to disable. At most one VB/IB DISCARD call per process per
  second is selected; a call already in progress prevents another selection.
- Every selected call emits synchronous y2kbox-telem-discard begin/end RPC
  markers around, but not inside, the timed original Lock. Some selected calls
  are fast: slow=1 means >=1000000 guest RDTSC cycles, slow=0 below that,
  slow=unknown means the counter moved backwards. This threshold is relative,
  not a time in milliseconds. Failed Lock calls are reported too.
- Match pid/tid/id between begin and end. Begin identifies API, resource pointer,
  type, byte offset, size and flags; end gives guest RDTSC start/end and HRESULT.
  A size of zero is the D3D API's remaining-buffer convention, not a byte count.
  begin_rpc=0 reports send failure, not capture acceptance. A marker outside
  capture is lost; a capture may start/end between markers. Other simultaneous
  threads and unhooked vtables are not sampled; rate-limited or busy candidates
  are skipped without a loss count. There is no guest sample buffer or replay.
  These are not exhaustive slow-call counts; resource addresses can be reused.
- Look for FIFO, fence, SYNC and polling log records between matching markers.
  Their host logging order is only a coarse window: threads and asynchronous
  processing may interleave, and guest RDTSC is not calibrated to host time.
  RPC, capture and scheduling perturb execution, so neither the markers nor
  events in the window prove what a call waited for or establish causality.
EOF

echo "[guest-tools] Building $OUT_DIR/y2kbox-tools.iso..."
python3 "$SCRIPT_DIR/build_guest_tools_iso.py" \
    --out "$OUT_DIR/y2kbox-tools.iso" \
    --volume-id "Y2KBOX_TOOLS" \
    "Y2KBoxTools.exe=$OUT_DIR/Y2KBoxTools.exe" \
    "y2kbox_gpu.dll=$OUT_DIR/y2kbox_gpu.dll" \
    "AUTORUN.INF=$OUT_DIR/AUTORUN.INF" \
    "README.txt=$OUT_DIR/README.txt"

ls -lh "$OUT_DIR/y2kbox_gpu.dll" "$OUT_DIR/Y2KBoxTools.exe" "$OUT_DIR/y2kbox-tools.iso"
