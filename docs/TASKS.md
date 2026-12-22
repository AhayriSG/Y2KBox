# Y2KBox task queue

Different coding agents may take over sequentially; this shared task queue is the handoff point. Concurrent maintainer work must be deliberately coordinated.

**External contributors:** coordinate with a maintainer before taking a tracked task. Submit the work through a pull request targeting `main`; do not push directly to `main` or edit the shared task queue without maintainer coordination. See `CONTRIBUTING.md`.

**Maintainers and owner-authorized coding agents:** use the following direct-to-`main` task-claim workflow:

1. Fetch the latest `main` and re-read this file before choosing work.
2. Edit the task's `Status` to `CLAIMED by <name/session> <date>` in this file,
   then commit and push directly to `main`. If another maintainer moves `main`
   first, stop, fetch the new HEAD, re-read the queue, and coordinate before proceeding.
3. Work directly on `main`. Before every write, fetch the latest `main` and the
   exact file being changed. Verify that both the branch HEAD and file blob SHA
   still match what you inspected; if either moved, abort that write, fetch again,
   and reapply the change to the new content. Commit and push small, coherent
   increments. Never force-push. Keep `main` building.
   (AGENTS.md / HANDOFF.md: Gemini 4 Neon may perform ordinary local builds and
   relevant, bounded benchmarks/A-B; other agents need explicit authorization.
   Do not poll CI.)
4. When done: set `Status: DONE <date> (commit <hash>)`, add the evidence and
   result to `WORKLOG.md`, and push to `main`. Update `README.md` only if a
   user-facing requirement, setup step, or project fact changed; it has no task table.
5. **If you are about to run out of budget**: commit and push the current safe state
   to `main`, set the task to `PAUSED` with a precise "Resume here:" note (what is
   done, what is next, what is broken). Never leave a claimed task silent.

Status values: `TODO`, `CLAIMED by ...`, `IN PROGRESS`, `IMPLEMENTED` (implementation complete; acceptance evidence pending), `PAUSED`, `DONE`. `IMPLEMENTED` tasks have no known source work remaining and are not available to claim; finish their stated verification before marking them `DONE`. Priority: P0 first.

**Visual heading markers (human aid only):** `🔴` = not started (`TODO`); `🟡` = partial, claimed, in progress, paused, or implemented with verification pending (`CLAIMED`, `IN PROGRESS`, `PAUSED`, `IMPLEMENTED`); `🟢` = fully completed and verified (`DONE`). Keep the full canonical status in the plain-text `**Status:**` field immediately below every task heading. The heading marker and its label are redundant display aids, never the source of truth; agents must parse and update the `Status` field. In particular, `IMPLEMENTED` remains yellow until acceptance evidence is complete and the task becomes `DONE`.

---

## T01 (P0) Fixed XP machine — 🟡 PAUSED
**Status:** PAUSED (parts 1, 2a, 2b done)
Goal: exactly one fixed XP machine type, CPU model, and vCPU; RAM remains user-adjustable through the future GUI (2048 MiB default).
* DONE part 1: set the default RAM to 2 GiB and fixed the machine to exactly 1 vCPU, with `default_cpus = max_cpus = 1` (`hw/i386/pc.c`). RAM sizing remains supported for the future GUI setting. The QEMU `-smp` CLI option and its parser have been removed; multi-vCPU/SMP configurations are unsupported.
* DONE part 2a (`xp/strip/08-fixed-machine-memory.py`): minimal `pc_memory_init` (all RAM below 4 GiB,
  asserts above-4G == 0), memory-device/DIMM/NVDIMM/SP-MEM/HV-balloon hotplug handlers, CXL, device
  memory, `pc_max_used_gpa`, and in `acpi-build.c` the NVDIMM/memory-hotplug AML, CXL, SRAT device
  memory, HMAT, VIOT, VMGenID, VMClock, CEDT. `default.mak` now has DIMM, MEM_DEVICE, NVDIMM,
  ACPI_NVDIMM/HMAT/VIOT/CXL/VMGENID/VMCLOCK/MEMORY_HOTPLUG, HV_BALLOON_SUPPORTED = n
  (10 stale Kconfig `select` lines removed); 11 dead C files deleted. Checks green: e820 = one
  2 GiB entry, vectest OK, no pc-dimm/nvdimm devices. Historical pre-restriction testing showed `-smp 2` could boot; that is not supported by the current product target.
* DONE part 2b (`xp/strip/09-single-machine-type.py`): only `pc-i440fx-11.2` (alias `pc`) remains; 88 compat
  tables (`pc_compat_*`, `hw_compat_*`) deleted. `-machine help` = pc + none.
* DONE part 2c-1: removed dead above-4G / `max_ram_below_4g` / `pci_hole64` / `gigabyte_align` /
  `enforce_amd_1tb_hole` / `pc_init1` memory-split code across `hw/i386/{pc,pc_piix,x86,acpi-build}.c`,
  `hw/pci-host/i440fx.c`, and `include/hw/i386/{pc,x86}.h`.
* Resume here (part 2c-2): remove remaining `ram-slots`/`maxmem` fields if unused; (3) migrate the current product-required `kernel-irqchip=off` property from the README's `-M` launch argument into the built-in machine defaults, then remove the user-selectable `-machine` / `-M` path after auditing and migrating internal callers/tests. Prevent user QEMU config files from overriding the product machine. Keep RAM configurable: retain the memory-sizing path needed for the future GUI RAM setting (2048 MiB default), but do not require users to pass raw `-m` arguments in the normal product workflow. The `-cpu` cleanup belongs to T02; `-smp` has already been removed; (4) rename the machine to something like `xp` (drop the version suffix); (5) ACPI
  CPU hotplug AML (`build_cpus_aml`) is still needed for the CPU objects - keep it, drop the
  hotplug-only parts later; (6) re-run dead-source pass (HANDOFF 5b), standard checks.
* DoD: fresh configure+build; one machine in `-machine help`; standard checks (HANDOFF 7);
  `info mtree` shows 2 GiB below 4 GiB only; the machine exposes exactly one CPU and does not accept `-smp`.

## T02 (P0) XP guest CPU model: SSE2 maximum — 🟡 PAUSED
**Status:** PAUSED (parts 1 and 2a done)
* DONE: model `xp-p4` (Pentium 4 Northwood: family 15 model 2 stepping 9, SSE2, no SSE3+) added
  in `target/i386/cpu.c` and made the default (`TARGET_DEFAULT_CPU_TYPE` in `target/i386/cpu.h`).
  Verified in-guest with `xp/bench/cpuid.asm`.
* DONE part 2a (`xp/strip/10-only-xp-p4-cpu.py`, `10b-drop-unused-statics.py`): `builtin_x86_defs` holds only
  `xp-p4` (46 other models deleted) and 17 now-unused cache/version tables; `cpu.c` 11085 -> 6205 lines;
  `-cpu help` = xp-p4, base, max. CPUID output unchanged.
* Resume here (part 2b): delete the `max`/`base` CPU types and the `-cpu` option / CPU feature-property
  machinery (`x86_cpu_...` feature words, `FeatureWordInfo` tables for features we can never expose);
  then delete translator code for ISA the
  guest can never execute: SSE3, SSSE3, SSE4.1/4.2, AES/PCLMUL, AVX/AVX2/FMA/BMI, XSAVE,
  RDRAND, ... in `target/i386/tcg/` (decode-new.c.inc, emit.c.inc, translate.c, helpers);
  `gen_ldo_env_A0`/`gen_sto_env_A0` then always use pair atomicity. Keep x87/MMX/SSE/SSE2.
* DoD: build; CPUID shows no SSE3+; vectest OK; retain the owner-verified XP SP3 boot baseline.

## T03 (P0) Hosts: Windows and Linux only — 🟡 PAUSED
**Status:** PAUSED (pass 1 done; Linux + Windows CI verified)
* Remove macOS/BSD/Solaris/Haiku/Emscripten/other-OS code: meson/configure branches,
  `util/` `ui/` `audio/` `net/` `block/` files for those OSes (cocoa, coreaudio, vmnet,
  kqueue, ...), headers, docs mentions.
* Verify BOTH hosts: native Linux build, and a Windows cross build
  (`x86_64-w64-mingw32-gcc`, see T07).
* DoD: both configure+build; no `darwin|freebsd|netbsd|openbsd|sunos|haiku` branches left.
* Done (xp/strip/07-linux-windows-hosts-only.py, Linux configure+build+checks green): cocoa,
  coreaudio, vmnet, apple-gfx/pvg, hw/vmapple, tap-bsd/solaris, os-wasm, emscripten.cfg;
  `supported_oses = ['windows','linux']`; macOS dependency blocks and the darwin/sunos/
  haiku/openbsd branches in the dependency and flags chains.
* Resume here: (1) remaining `host_os` dead branches/`bsd_oses` in meson.build (grep
  `darwin|bsd|sunos|haiku|emscripten`), configure (`host_os=` detection), util/, include/qemu/
  (`osdep.h` etc.), qapi/ (`@if CONFIG_DARWIN`...), chardev/, hw/9pfs, fsdev (macOS/BSD
  xattr code), system/, trace/ (dtrace/ftrace), options `cocoa/vmnet/coreaudio/pvg` in
  meson_options.txt; (2) Windows build is verified by CI (T07).

## T33 (P0) Independent live diagnostics process for emulator freezes — 🔴 TODO
**Status:** TODO

**Goal:** Make the latest Y2KBox diagnostic events inspectable even when the entire `y2kbox` emulator process becomes unresponsive. The diagnostics viewer must run as a genuinely separate operating-system process and must not depend on Y2KBox's SDL event loop, main thread, BQL, QEMU monitor, or other potentially blocked emulator execution paths.

### Architecture

* Activate the **existing Settings → Diagnostics UI item/button** in the Y2KBox frontend; do not add a duplicate menu entry or another settings control. Selecting it launches the independent diagnostics process or brings its existing window to the foreground.
* Add a separate executable: `y2kbox-diagnostics.exe` on Windows, with the corresponding executable on Linux.
* The emulator publishes diagnostic events to a bounded shared-memory event buffer. The viewer reads this buffer independently; it must never need to send a synchronous request to the emulator to retrieve entries.
* Shared-memory writes must be non-blocking and safe for the actual multiple-producer environment. Do not introduce a global mutex, BQL acquisition, SDL call, blocking IPC, allocation, or other potentially blocking operation on diagnostic event-production paths. Use a suitable bounded lock-free multi-producer design or independently bounded producer buffers.
* Each record should carry a monotonic sequence number, timestamp, thread identifier, event/category identifier, and compact event data. The diagnostics process performs human-readable formatting so the emulator does not pay unnecessary string-formatting costs.
* Keep the newest **50,000 entries**. Once full, overwrite the oldest entries. Detect and visibly report overwritten entries, incomplete records, and buffer overflow rather than silently presenting an incomplete history as complete.
* No persistent log files are written by this live viewer. The shared-memory buffer is transient and bounded.

### Viewer behavior

* Open a separate diagnostics panel with a continuously updating, readable event list.
* **Pause:** freeze the viewer's displayed position/content without stopping event production in Y2KBox.
* **Resume:** return to the newest available entries and continue following live events. Events recorded while paused remain available if they have not been overwritten by the rolling buffer.
* Show timestamps, sequence numbers, event categories, thread IDs, and clear indicators when entries were overwritten.
* Keep the viewer responsive even if Y2KBox's frontend, main loop, or an emulator worker thread is stuck.
* Closing the viewer must not pause, stop, or otherwise affect the emulator. Reopening it should allow inspection of the still-running emulator's current shared buffer, subject to the buffer's lifetime.

### Diagnostic coverage

Reuse the existing diagnostic event sources and useful information from T19's Detailed logging where practical, but do not make this feature dependent on Ctrl+Alt+L or its five-second capture window. Refactor event publication where necessary so the live diagnostics sink can receive events independently of the existing file-capture sink.

Prioritize freeze-oriented instrumentation:

* BQL acquisition attempts, successful acquisition, release, and time spent waiting.
* SDL event processing, rendering, presentation, and other relevant SDL operations, with start/completion visibility.
* QEMU main-loop progress and important worker-thread activity.
* VMVGA FIFO processing, command dispatch, synchronization, fences, and relevant lock operations.
* Important subsystem transitions, failures, warnings, and diagnostic buffer health.

Record both operation-start and operation-completion events where useful. An operation that starts but never completes should remain visible as evidence of where execution last reported progress. Do not claim that the last event alone proves the root cause.

### Performance and safety requirements

* Continuous diagnostic publication must have very low and bounded overhead, including when the viewer is closed.
* Do not duplicate expensive string formatting or full Detailed trace output on the emulator's hot paths.
* Bound event size, memory usage, producer work, and viewer refresh cost.
* Avoid diagnostic instrumentation that changes BQL/SDL scheduling, lock ordering, rendering behavior, or emulator synchronization.
* The viewer must not acquire BQL or any emulator-owned lock to inspect events.
* A failure or crash of the diagnostics viewer must not affect Y2KBox.
* Document the limits: this protects against an unresponsive Y2KBox process, not a frozen host OS, machine-wide scheduler failure, or events that were never successfully published.

### Relationship to existing diagnostics

* Keep Ctrl+Alt+L and T19's five-second Detailed capture behavior intact, including its existing file output and performance summaries.
* The live viewer is a separate, continuously available observation path; it does not write files and does not replace the existing capture workflow.
* Share event definitions and instrumentation where practical, but do not enable expensive capture-only tracing unconditionally just to populate the viewer.

### Definition of done

* The existing Settings → Diagnostics UI item launches a genuinely independent process and displays live events; no duplicate menu item is introduced.
* The rolling buffer retains the newest 50,000 entries and correctly reports overwritten entries.
* Pause and Resume behave as specified without stopping event production.
* Deliberately make the Y2KBox UI/main thread unresponsive and verify the diagnostics viewer remains usable and displays the latest successfully published entries.
* Exercise a controlled emulator worker/BQL stall and verify that the viewer can still inspect the shared buffer without acquiring BQL or waiting for the emulator.
* Verify that a viewer crash/exit does not affect the emulator.
* Measure and document continuous logging overhead with the viewer both open and closed.
* Linux and Windows builds/CI pass; owner-run Windows XP guest validation confirms the complete workflow.

## T34 (P0) Shared D3D8/D3D9 reference and Y2KBox guest graphics test suite — 🔴 TODO
**Status:** TODO

**Goal:** Build one shared D3D8/D3D9 graphics-validation system with two connected execution environments:

1. **Automated reference pipeline:** ordinary GitHub CI runs host-side deterministic tests and the supported software-rendered D3D8/D3D9 subset. It publishes versioned reference results for each successful run.
2. **Y2KBox Guest Tools:** the XP guest runs the same shared test definitions against the actual VMware SVGA II-compatible guest graphics driver and compares applicable results with the independently derived expectations and matching CI reference bundle. It also performs guest-specific correctness, capability, rendering, resource/lifecycle, benchmark, stress and heuristic testing using the real Y2KBox graphics path.

These are two halves of one project, not competing test suites. CI does not boot Windows XP and does not validate the VMware guest driver itself. Guest Tools does not treat the software renderer as an exact replacement for VMware SVGA II or the Y2KBox VMVGA implementation. The CI reference is a reproducible independent comparison point for the behavior both environments can meaningfully share; guest-only behavior and performance must be measured inside Y2KBox.

No VMware Workstation, physical XP-compatible GPU, manually operated reference machine, self-hosted runner, or GitHub-hosted XP guest is required.

### Shared suite and execution architecture

* Define a shared, versioned test catalogue with stable test IDs, API version (D3D8/D3D9), input parameters, expected-result type, applicability tags, output schema and documented tolerances.
* Use [nxdk_pgraph_tests](https://github.com/abaire/nxdk_pgraph_tests) and its [xemu-project hardware-results repository](https://github.com/xemu-project/xemu-nxdk_pgraph_tests_results) as a reference for low-level GPU test design and reference-result organization. The published results are from real original Xbox NV2A hardware: they demonstrate a useful methodology for recording hardware-observed behavior, but their test cases and expected values are NV2A-specific and must not be copied or treated as VMware SVGA3D/D3D8/D3D9 expectations. T34 must define and validate its own Y2KBox-relevant tests and independent analytic expectations.
* Separate test definitions, analytic expected-result calculations, result validation and report generation from backend-specific execution adapters.
* Provide a host/CI adapter for deterministic tests and supported software-rendered Direct3D execution, and an XP Guest Tools adapter for execution through the installed guest D3D8/D3D9 runtime and VMware SVGA II-compatible driver. This is an extension of the existing Y2KBox Guest Tools product and distribution, not a new standalone Guest Tools product.
* Reuse the same test IDs and workload definitions wherever the APIs and environments permit. A test may have different applicability or execution coverage in each environment; report this explicitly rather than silently changing its meaning.
* Keep the suite and its dependencies compatible with Windows XP. Integrate the guest-side test application/workloads and their reference data into the existing **Y2KBox Guest Tools bundle ISO** (`y2kbox-tools.iso`), built by `xp/guest-tools/build_guest_tools.sh` / `build_guest_tools_iso.py`. Extend the existing Guest Tools build, ISO contents and documentation; do not create a second Guest Tools ISO, a separate installer/distribution, or a parallel product. The suite may be a dedicated executable included on that ISO or an extension of the existing Guest Tools UI, as implementation design dictates. Do not require a resident service or guest-memory inspection.
* The guest test application must be usable on demand by the owner and must support selecting D3D8, D3D9, or both, individual tests or suites, correctness, benchmark, stress and heuristic modes.
* T33 remains separate: it observes a frozen host emulator process. T34 is the graphics test and analysis system.

### Test modes and coverage

**Correctness suite**
* Cover device creation, API/capability and format queries, vertex/pixel processing, shader and fixed-function behavior, texture formats/sampling/stages, blending, fog, alpha/stencil/depth, render-target creation/switching/clearing/readback, state changes, buffer/texture Lock and Unlock, resource release/recreation, Present, lost-device handling and Reset.
* Include boundary/unusual values, unsupported combinations, invalid parameters and HRESULT/error paths. Record returned HRESULTs, reported capabilities and relevant parameters.
* Prefer independently calculated analytic results and API-contract expectations. Use deterministic rendering/readback comparisons where practical, with explicit pixel formats, channel ordering, precision, rounding and tolerances.
* Keep capability checks distinct from correctness checks: a feature legitimately unsupported by a particular backend/driver is not automatically a failure. Unexpectedly missing required support, invalid results, incorrect HRESULTs or incorrect output must be reported as failures according to the test's declared expectations.

**Benchmark**
* Provide repeatable workloads with explicit warm-up and measured phases, configurable finite iterations and raw samples.
* Report mean, median, P90/P95/P99, maximum, variance and hitch/outlier counts where sample size permits.
* Measure per-method API counts and inclusive timings for draw, state, resource creation, Lock/Unlock, BeginScene/EndScene, Present and Reset where instrumentation is available.
* Record draw composition (primitive types, calls, primitives, vertices and indices), resource types/dimensions/formats/usage/pool, creation success/failure, lock patterns and upload counts/bytes where reliably observable.
* Record test-process CPU/thread activity and guest process/system CPU, busiest threads and kernel/user split in the XP environment using XP-compatible methods where available.

**Stress test**
* Exercise sustained rendering, resource creation/destruction, upload/locking, state changes, synchronization, Present, device lifecycle, lost-device and Reset paths.
* Use bounded resource consumption, configurable but finite duration/iteration limits, progress markers, watchdogs where feasible and safe cleanup.
* A crash or timeout must leave a useful last-test/progress record. Do not dump guest/process memory or resource contents.

**Heuristic analysis**
* Produce ranked, evidence-based likely bottlenecks with confidence, metric provenance, caveats and a recommended next discriminating test.
* In the XP/Y2KBox environment, classifications may include guest CPU/driver submission, guest kernel/driver overhead, resource/upload pressure, Present/fence/synchronization waits, host VMVGA backend saturation and intermittent stalls—but only when the collected measurements support them.
* In CI, classify only what the host/software-rendering run actually measures, such as CPU-side workload cost, software rasterizer cost, resource churn or test instability. CI must not claim to measure XP kernel/driver cost or Y2KBox VMVGA behavior.
* Do not infer a specific proprietary driver routine from CPU utilization, API timings, user-mode stacks or module ranges alone. Do not claim to inspect private `vmx_fb.dll` internals.
* If evidence conflicts, coverage is insufficient, or measurements are not comparable, report **inconclusive** rather than forcing a diagnosis.

### Layer 1 — automated CI reference pipeline

Run on ordinary GitHub-hosted Linux and Windows runners without a GPU, XP image, nested virtualization or special runner.

* **Host-side deterministic tests:** test independently implementable API structures/constants, validation helpers, format/capability calculations, state/resource bookkeeping, HRESULT classification, shader/fixed-function mathematics, clipping/transforms, blending, texture-coordinate/sampling calculations, analytic raster expectations and result serialization.
* Derive expected values independently from the code under test. Use boundary/property tests and separate high-precision calculations or implementations where useful. Never generate the expected answer by calling the implementation being tested.
* **Software-rendered D3D8/D3D9 tests:** investigate and use an unattended software Direct3D execution path. Initial candidate: WineD3D translating D3D8/D3D9 to OpenGL with Mesa llvmpipe on Linux. First prove the actual D3D versions, device types, formats, shader/fixed-function paths, readback and test cases supported by the selected CI image.
* Execute shared test definitions through the software backend wherever supported. Compare rendering/readback against independent analytic expectations, not golden images generated by the backend under test.
* Probe and record backend/runtime/renderer versions and environment fingerprint. Unsupported cases are **SKIP/unsupported** with a reason; infrastructure failures are distinct from test failures.
* Do not claim this software path validates VMware SVGA II, the XP VMware display driver, Y2KBox's VMVGA implementation or Windows XP's native D3D runtime. It is an independent reference implementation for the subset it actually supports.
* CI must run Layer 1 deterministic tests on Linux and Windows for relevant changes. Run the supported software-rendered matrix in ordinary Linux CI (and Windows only if a reliable maintained software backend is demonstrated there).
* Benchmark/stress runs in CI primarily validate workload repeatability, correctness, bounded execution and result collection. Shared-runner performance numbers are informational/trend data, not strict regression gates or proxies for Y2KBox performance.

### CI reference results and Guest Tools consumption

This is the connection between the two environments and is a required part of T34.

* Every successful CI reference run publishes a versioned, machine-readable **reference bundle** as a workflow artifact. It includes the shared suite/catalogue revision, source/build commit, test IDs, analytic expected results and provenance, software-backend observations, capability/format observations, deterministic rendering/readback results, documented tolerances, skips/unsupported cases, backend/runtime/renderer versions and environment fingerprint.
* Publish a concise human-readable report alongside the machine-readable bundle. Failed tests and infrastructure failures must remain visible; do not publish a failed run as a clean reference.
* Automatically feed the reference bundle produced by each successful CI run into the existing Guest Tools ISO build. Include the matching versioned reference data on the same `y2kbox-tools.iso` as the existing Guest Tools utilities and DLL. The guest test application therefore consumes the matching CI results from the Guest Tools ISO, without a person manually downloading, copying or transcribing reference data. Keep source CI bundles immutable and identify them by CI run/commit; do not overwrite historical bundles. The ISO contents and suite must identify compatible suite/schema versions.
* Guest Tools loads the reference bundle and runs the matching shared test IDs in XP. It compares guest results against independent analytic expectations first, then against applicable CI software-backend observations as a cross-implementation comparison.
* Comparison must be applicability-aware. Backend-specific caps, format support, precision, rasterization rules and legitimate driver differences must not be treated as automatic guest failures. Report **matches**, **mismatches**, **expected differences**, **unsupported/not comparable** and **inconclusive** distinctly, with evidence and tolerance rationale.
* CI output is generated on every relevant run, but a run must never silently overwrite or redefine the independently reviewed analytic expected results. Keep each run's raw reference bundle immutable and identified by commit/run ID. If a canonical/promoted reference set is maintained, promotion is explicit and reviewable; a regression must not become the new expected answer merely because CI produced it.
* Guest reports record the exact reference bundle ID, suite revision, Guest Tools build, Y2KBox build/commit, guest D3D runtime, driver identity/capabilities, test parameters and result provenance. If no compatible reference bundle is available, Guest Tools may still run analytic correctness tests, but must clearly report that CI cross-comparison was unavailable.
* The CI software renderer is not a performance target for Y2KBox. Never compare software-renderer timings directly with XP guest timings or use them as a VMVGA performance baseline.

### Layer 2 — Y2KBox XP guest execution and measurements

This layer exercises the actual guest-facing graphics interface and the real Y2KBox execution path.

* Run D3D8/D3D9 tests inside XP through the VMware SVGA II-compatible guest driver, using the same shared test IDs/workload definitions wherever applicable.
* Capture actual guest-reported caps/formats, HRESULTs, device creation parameters, shader/fixed-function behavior, resource operations, rendering/readback output and lifecycle results.
* Compare results with the independent analytic expectations and the matching CI reference bundle under the applicability/tolerance rules above. The CI reference is a comparison point, not a substitute for guest execution and not an infallible oracle.
* Collect guest API activity and inclusive timings, draw composition, resource creation/upload/lock behavior, Present/frame pacing, reset/lifecycle behavior, process/system CPU, busiest threads and kernel/user split using the existing Guest Tools instrumentation where practical.
* Correlate guest measurements with host Y2KBox VMVGA FIFO/dispatch, ring-buffer, fence/synchronization, worker and host CPU metrics when the test identity, process identity, sequence/capture window and clock relationship support it. Preserve clock domains and units; label approximate correlations as approximate.
* Guest RDTSC under TCG is virtual guest time, not wall-clock time. Guest API timings may be inclusive/nested and overlap. Do not subtract or directly compare guest and host timings without a valid correlation/calibration method.
* Run bounded stress workloads against the actual guest driver and VMVGA path. Record last completed test/progress, failures, timeouts and resource cleanup outcomes.
* Generate a guest report containing raw structured results, summaries, CI reference comparison, guest-specific measurements, heuristic findings, confidence/caveats and the next recommended discriminating test. Keep logs bounded and report truncation/overflow.


**Test-scoped host detailed capture (VMPort)**

* When a guest test or suite starts, the Guest Tools test runner should send a bounded, structured start notification through the existing VMPort/GuestRPC channel. The notification identifies the suite revision, test/run ID, guest process and capture-session ID. The host Y2KBox process uses it to start the existing **detailed host log capture** (the same capture path exposed by Ctrl+Alt+L), without the normal five-second auto-stop. Host capture remains active until the matching guest test-run completion notification is received.
* On completion, the guest sends an explicit end notification with the same capture-session ID and final status (pass, fail, skip, timeout or crash where reportable). The host closes the test-scoped capture and records the matching run/test identifiers in the host log so guest results and host VMVGA/renderer events can be correlated. For a suite containing multiple tests, prefer one capture spanning the suite, with per-test begin/end markers, rather than repeatedly restarting the host logger for every test.
* This is a request to the host, not unrestricted guest authority to enable diagnostics. Accept it only while the owner has enabled/authorized guest-test host capture in the Y2KBox frontend (or has explicitly started an applicable capture). Keep the protocol message fixed-size/bounded, validate IDs and state transitions, rate-limit requests, and reject malformed, unsolicited or overlapping requests.
* Coordinate with T28's capture lifecycle and existing Ctrl+Alt+L behavior. If a manual detailed capture is already active, attach the guest test markers to that capture; a guest end notification must not stop a capture that the user started manually. Likewise, avoid duplicate/re-entrant starts when a test notification arrives during an active test capture.
* The normal Ctrl+Alt+L five-second auto-stop remains unchanged for manual captures. A guest-test-owned capture instead ends on the matching completion signal, with a configurable hard maximum duration/size and a host-side watchdog as a failsafe. Stop it and mark the capture incomplete if the guest crashes, VMPort communication is lost, the guest never sends completion, the host shuts down, or the watchdog/size limit is reached. A stale or mismatched end message must never terminate another session's capture.
* Keep the capture bounded and non-blocking for the guest and emulator. VMPort notification handling must not perform file I/O, compression, screenshot capture or other expensive work inline; hand off capture start/stop to the existing host diagnostics machinery. Preserve the existing detailed-log overhead safeguards and make capture ownership/reason visible in the log metadata.
* The resulting test artifact should include (or unambiguously reference) the host detailed log and guest test report under the same run ID. If capture was unavailable, rejected, truncated or ended by the watchdog, report that explicitly rather than presenting the guest run as fully host-captured.
* **DoD:** with owner authorization enabled, starting an XP Guest Tools test starts host detailed logging beyond five seconds; the matching completion signal stops it; guest and host records share a run ID and contain start/end markers; a manual Ctrl+Alt+L capture is neither restarted nor stopped by guest notifications; malformed, duplicate, lost-connection and missing-completion cases fail safely; and ordinary manual five-second capture behavior remains unchanged.

### Result format, provenance and interpretation

* Use a versioned machine-readable format (JSON or equivalent) shared by CI and Guest Tools, plus readable reports.
* Every result includes suite/schema version, stable test ID, API, execution backend, status, parameters, expected/actual values where relevant, HRESULT, raw samples, summaries, timestamp, environment fingerprint and provenance.
* Distinguish **PASS**, **FAIL**, **SKIP/unsupported**, **EXPECTED DIFFERENCE**, **NOT COMPARABLE**, **INCONCLUSIVE**, **TIMEOUT/CRASH** and **INFRASTRUCTURE FAILURE**. Never turn missing coverage into a pass.
* Keep correctness outcomes separate from performance results. Performance comparisons require matching execution backend and compatible environment profiles. CI software-renderer performance is not a Y2KBox guest performance baseline.
* Keep raw samples and reference bundles immutable and traceable to CI run/commit and Guest Tools/Y2KBox build. Bound output size and explicitly report truncation/overflow.
* Reuse the existing Guest Tools D3D8/D3D9 telemetry and host VMVGA diagnostics for the XP layer; do not duplicate those pipelines. The CI adapter must not fabricate guest/VMVGA measurements that it cannot collect.
* No guest-memory scanning/dumping, proprietary driver introspection, VMware Workstation execution, physical-GPU reference runs, manual reference-machine workflow, self-hosted runner or GitHub-hosted XP guest is required.

### Implementation sequence and definition of done

Implement in independently reviewable increments:

1. Define shared test catalogue, stable IDs, analytic expected-result library, schema/versioning, backend applicability and common result/report format.
2. Implement host-side deterministic tests and validation on ordinary Linux and Windows CI.
3. Prove and document the software-rendered D3D8/D3D9 CI path (initial candidate WineD3D + Mesa llvmpipe); establish its actual supported matrix and explicit skips.
4. Publish immutable, versioned CI reference bundles on successful runs, with provenance and a readable report; define compatibility/version matching for Guest Tools.
5. Implement the XP Guest Tools execution adapter using the same shared test definitions and common result schema; load the matching CI reference bundle and perform applicability-aware comparisons.
6. Add guest-side correctness coverage, then benchmark, stress and heuristic analysis using existing Guest Tools telemetry and host VMVGA diagnostics where available.
7. Validate that a single CI reference bundle can be consumed by the matching Guest Tools build and that one XP run produces a complete guest report with test-by-test analytic/CI comparisons and guest-specific measurements.
8. Document how to add tests, update schemas, extend backend coverage, interpret expected backend differences and promote reviewed analytic reference data.

**DoD:** ordinary Linux/Windows CI runs the host deterministic suite; a verified software-rendered D3D8/D3D9 subset runs unattended in CI; successful CI runs publish immutable, versioned reference bundles; the matching Guest Tools build can consume its bundle without manual transcription; XP Guest Tools executes shared tests through the actual VMware SVGA II-compatible guest driver and reports analytic and applicable CI comparisons; guest benchmark/stress/heuristic modes collect real guest/host measurements where available; unsupported and backend-specific differences are classified honestly; correctness and performance are kept separate; all outputs are bounded, reproducible and traceable. No XP guest boot in GitHub CI, VMware Workstation, physical GPU, manual reference machine or self-hosted runner is required.

## T37 (P0) Pentium 4 Northwood non-HT CPU compatibility verification expansion — 🔴 TODO
**Status:** TODO

**Goal:** Expand the existing Y2KBox CPU verification system with targeted, reproducible CI tests for architectural behavior, instruction-family interactions, CPU-state transitions, memory/exception handling and Windows/Linux TCG execution boundaries. The target is the fixed `xp-p4` Pentium 4 Northwood non-HT profile: one guest vCPU and SSE2 as the maximum supported SIMD generation.

This is a **CPU compatibility and correctness** task, not an attempt to emulate the physical Pentium 4 at cycle or microarchitectural level. Y2KBox succeeds when the intended Windows XP-era software and games behave correctly and reliably within the supported guest CPU contract. Do not add cycle-accurate timing, undocumented pipeline behavior, bus-level simulation or later x86 extensions as requirements.

### Preserve and extend the existing verification system

* Retain and extend the existing CI checks; do not replace, weaken or silently reduce:
  * x87/FPU verification.
  * MMX verification.
  * SSE/SSE2 verification.
  * Unified x87/MMX/SSE/SSE2 extended verification.
  * CPUBurn strict verification (`cpuburn-test`) for sustained CPU-emulation stability across supported execution modes.
* Add targeted tests to the existing `xp/` verification infrastructure and wire them into the appropriate GitHub Actions jobs. Prefer reusable, independently reviewable test cases and harness extensions over a parallel verification framework.
* Keep correctness and stress results distinct. CPUBurn is valuable sustained-workload coverage, but a successful burn run is not an architectural reference test and does not replace directed or differential checks.
* This task adds **CI verification only**. It must not add guest-facing CPU options, change the fixed machine/CPU configuration, introduce runtime self-tests, or make ordinary users run test tools.

### Northwood non-HT target contract

Use the actual `xp-p4` guest-visible CPUID/profile contract as the source of truth. Add explicit tests for CPUID leaves, feature-bit consistency, and corresponding instruction/system behavior where applicable. The target feature inventory includes:

* CPUID and the on-chip x87 FPU.
* VME, DE, PSE, TSC, MSR, PAE, MCE, CX8 (`CMPXCHG8B`), APIC and SEP (`SYSENTER/SYSEXIT`).
* MTRR, PGE, MCA, CMOV, PAT, PSE-36, CLFSH (`CLFLUSH`), DS (debug store) and ACPI.
* MMX, FXSR (`FXSAVE/FXRSTOR`), SSE and SSE2.
* SS (self-snoop), TM (thermal monitor) and PBE (pending break enable).

Verify the applicable advertised feature bits and their architecturally relevant behavior without inventing unsupported capabilities or assuming that every platform/system bit has a standalone instruction test. Preserve the Northwood non-HT product contract: exactly one guest vCPU, no advertised Hyper-Threading capability, and no SSE3 or later ISA extensions. Do not broaden the target to later Pentium 4 revisions or newer processors merely because modern CI hosts support them.

### Instruction-family interaction coverage

Test transitions between instruction families, not only each family in isolation. Build a directed interaction matrix and supplement it with generated sequences. At minimum cover:

* x87 ↔ MMX: x87 register-state aliasing, MMX entry, `EMMS`, pending x87 exceptions and correct x87 recovery.
* x87 ↔ SSE/SSE2: register-state independence, data conversions, exception interaction and control-state preservation.
* MMX ↔ SSE/SSE2: register aliasing, `EMMS`, SIMD state and subsequent operations.
* SSE ↔ SSE2: packed/scalar operations, conversions, mixed-width use and register preservation.
* Integer ↔ x87 and Integer ↔ SSE/SSE2: conversions, flags, address calculations, memory operands and conditional control flow.
* SIMD ↔ memory: aligned/unaligned accesses, operand sizes, page boundaries, protection faults and restart behavior.
* All instruction families ↔ control flow: calls, returns, conditional/unconditional branches, interrupts, exceptions and translation-block exits.

Include multi-step sequences such as:

* x87 → MMX → `EMMS` → SSE → x87.
* SSE2 → x87 exception → exception handler → SSE2.
* MMX → interrupt → task switch/context restore → `EMMS` → x87.
* x87 → page fault → fault handler → x87 retry/recovery.
* SSE → branch → translation-block exit → SSE continuation.

Vary initial register contents, operand classes and memory layouts. Exercise meaningful combinations of rounding modes, precision controls, exception masks, denormals, signed zero, infinities, quiet/signaling NaNs, boundary values and sticky exception flags. Avoid a generator that repeatedly samples a small, easy subset while reporting only a large execution count.

### Architectural state-transition coverage

Add directed transition tests and stateful sequences for the state that controls or affects these instruction families:

* **CR0:** TS, EM, MP and NE changes before/after x87, MMX and SSE/SSE2 operations, including the expected `#NM`/exception behavior and recovery.
* **CR4:** OSFXSR and OSXMMEXCPT changes, including valid/invalid configurations and the resulting SIMD availability and exception behavior.
* **MXCSR:** all supported rounding modes, exception masks, sticky flags, DAZ/FTZ behavior where supported by the target contract, and reserved-bit validation.
* **x87 control/status:** rounding and precision control, exception masks, pending exceptions, stack faults, invalid operations and exception delivery.
* **Paging and memory:** present/non-present pages, read/write protection, cross-page operands, aligned/misaligned SIMD accesses, access faults and instruction restart.
* **Interrupts and task switching:** lazy-FPU ownership, state preservation, IRQ preemption, task switches immediately before/during/after relevant instruction sequences, and restoration of the correct x87/MMX/SSE state.

For each relevant control-state transition, test the full lifecycle rather than one isolated value: execute under the original state; change the control bit/state; repeat the same operation and verify the expected result or exception; restore the original state; execute again and verify recovery. Include transitions at instruction and translated-code boundaries so stale TCG assumptions or incorrectly restored guest state cannot pass unnoticed.

### TCG execution-boundary coverage

Run equivalent logical sequences through different TCG execution shapes and compare their architectural outcomes:

* Within one translation block where possible.
* Split across translation-block boundaries.
* Ending at conditional and unconditional branches.
* Interrupted by synchronous exceptions or asynchronous interrupts.
* With single-stepping or deliberate/forced block exits where the harness supports them.
* After relevant code changes, memory remapping or translation invalidation.
* Before and after task/state restoration and repeated execution of the same translated path.

Concentrate on lazy-FPU transitions, exception delivery/restart, guest register-state synchronization and x87/MMX/SSE execution paths. Verify that the same logical program produces the same architecturally valid result regardless of translation/block boundaries. Do not treat a guest that merely avoids crashing as a passing test.

### Differential results, reproducibility and failure retention

* Compare against an independent hardware-derived or otherwise independently implemented reference wherever one is available. Preserve reference provenance and host CPU identity. Never derive expected results by calling the Y2KBox code path being tested.
* Capture intermediate checkpoints as well as final state. Compare general-purpose and SIMD registers; x87 register stack, control and status; EFLAGS and relevant control-register state; memory changes; exception type/priority/delivery; fault address; saved instruction pointer; restart behavior; and state preserved across interrupts/task switches.
* Distinguish architectural mismatches from unsupported configurations, harness failures and infrastructure failures. Missing coverage or an unobservable state is never an implicit PASS.
* Every randomized failure must retain its deterministic seed, complete initial architectural state, instruction stream, memory layout, execution mode/TCG configuration, first divergent instruction, expected/actual state and a minimized reproducer suitable for a permanent directed regression test.
* Ensure failures are reproducible locally from the CI artifact/command line. Preserve the original failing case even after minimization.

### CI growth plan

Treat test volume as a coverage budget, not a correctness percentage. Maintain a coverage matrix for instruction-family transitions, control-state transitions, exception/memory combinations and TCG execution shapes. Use it to identify under-tested combinations and adapt the mix; do not claim a reliability percentage from a raw pass count.

1. **Mandatory PR milestone:** grow the deterministic CI corpus to approximately **250,000–300,000 cases**, including the directed interaction, state-transition, memory/exception and TCG-boundary regressions. Keep this tier bounded and repeatable on the supported CI runners.
2. **Stateful sequence milestone:** add a deterministic, multi-seed corpus targeting **1,000,000 stateful instruction sequences**. Use the following as initial budget allocations, then adjust based on measured coverage gaps:
   * 200,000 x87/MMX/SSE/SSE2 cross-family interaction sequences.
   * 150,000 CR0/CR4/MXCSR/x87 control-state transition sequences.
   * 150,000 paging, alignment and memory-fault interaction sequences.
   * 100,000 exception-priority, delivery and recovery sequences.
   * 100,000 interrupt, task-switch and lazy-FPU sequences.
   * 150,000 TCG translation-block and execution-boundary sequences.
   * 150,000 mixed, longer-running randomized sequences.
3. **Extended stress tier:** after the one-million corpus is stable and its runtime/artifact size are understood, expand scheduled/nightly or other non-blocking CI coverage toward **5–10 million sequences**, with longer instruction streams, broader seeds and initial states. Keep the full extended tier from making ordinary PR checks unbounded.

These allocations are starting points, not substitutes for coverage measurement. Record which transitions and combinations each seed actually exercises; bias generation toward uncovered or historically defect-prone areas. Keep per-PR checks deterministic and practical, and place larger campaigns in the appropriate scheduled/extended workflow.

### Definition of done

* The `xp-p4` Northwood non-HT CPUID/feature contract is explicitly checked, including the SSE2 ceiling and single-vCPU/non-HT expectations.
* Directed interaction tests cover the x87/MMX/`EMMS`/SSE/SSE2 transitions and representative integer, memory, control-flow and exception interactions.
* CR0/CR4, MXCSR, x87 control/status, paging/alignment, exception restart and lazy-FPU/task-switch transitions have targeted regression coverage.
* Equivalent logical cases are exercised across the supported TCG translation/execution boundaries, with architectural state comparisons.
* The mandatory PR corpus reaches the 250k–300k milestone, is deterministic/reproducible, and runs through the appropriate Linux/Windows CI paths without weakening existing checks. The one-million stateful corpus and its coverage accounting are available in the extended/scheduled CI tier.
* Failing seeds and complete reproducer artifacts are retained; at least one test can be replayed and minimized using the documented workflow.
* Existing x87/FPU, MMX, SSE/SSE2, unified extended and CPUBurn strict checks remain enabled and passing.
* Documentation explains what the corpus measures, its reference provenance, coverage gaps and why a high pass count is not a numerical guarantee of 99.99% correctness.
* CI results on modern Intel/AMD runners are identified as such; they are not presented as proof of equivalence to Northwood non-HT silicon. Physical Northwood validation, when available, remains separate evidence and is not a requirement to add cycle-accurate emulation to Y2KBox.


### Important note — Game compatibility evidence and related observations

These observations provide context for why this CPU-verification work is a high-priority compatibility investment. They are retained as project history and investigation leads, **not as separate task IDs or additional Definition-of-Done requirements**. Keep individual symptoms distinct unless evidence establishes a shared cause.

The expanded x87/FPU, MMX, SSE/SSE2 and unified verification suites have helped expose architectural defects that ordinary game testing alone would be difficult to isolate. Fixes prompted by verification findings have been followed by meaningful improvements in several games. For example, the expanded x87 reference testing identified a real QEMU SoftFloat NaN-propagation defect that required correction. This is strong evidence that deeper CPU verification is a high-leverage way to improve compatibility. However, the December 18–20 build range also contains changes outside CPU verification; do not attribute every game improvement below to a particular suite, test, or commit without a demonstrated connection.

#### Completed CPU-state/lazy-FPU compatibility fix — former T35 (PR #44)

The transient vertex-stretching and related visual anomalies formerly tracked as T35 are now consolidated here as completed compatibility history, not a separate open task. The owner reports that the previously observed vertex-stretching and associated visual symptoms have since been resolved following the December 18–19 CPU-verification and fix work. The particularly well-instrumented *Joint Operations: Typhoon Rising* cases provided direct evidence of a guest CPU-state problem rather than a host geometry-upload failure.

* **Affected observations:** *The Sims 2* Create-A-Sim briefly stretched a character mesh for one frame; *Grand Theft Auto: Vice City* showed transient intro vertex stretching; *Joint Operations: Typhoon Rising* intermittently lost its Base Assault water surface for one or two frames and showed a one-frame main-menu brightness flicker. The JOTR menu capture isolated invalid NaN X/U coordinates to the guest-uploaded geometry for the alpha-blended full-screen overlay; the host VMVGA/DXVK path did not create those NaNs.
* **Root cause established for the JOTR MMX/Bink cases:** Legacy non-VEX MMX/SSE instructions could bypass required CR0/CR4 exception gating. Critically, EMMS could fail to raise #NM when CR0.TS=1. Under Windows XP lazy-FPU context switching, this allowed execution to continue with incorrect x87/MMX ownership/state; a later x87 operation could encounter a full stack and produce NaN geometry. The missing-water and menu-flicker investigations tied the guest-side symptoms to this lazy-FPU / EMMS state-transition failure. Do not generalize this exact proven mechanism to every historical game symptom unless its own evidence supports that attribution.
* **Fix delivered:** PR #44 (fix(x86): honor CR0.TS for MMX/SSE instructions and EMMS) added legacy MMX/SSE instruction classification and validation, corrected CR0.EM (#UD) versus CR0.TS (#NM) priority, enforced the applicable CR4.OSFXSR and memory-alignment checks, and added the missing CR0.TS check to XSAVE validation.
* **Regression coverage:** The merged xp/fpuverify workflow includes a 72-test bare-metal Ring-0 guest suite covering CR0.TS lazy-FPU #NM, the end-to-end JOTR EMMS/Windows XP KiTrap07 path, related MMX/SSE move/convert operations, CR0.EM exception priority, CR4.OSFXSR gating, invalid EMMS prefixes and alignment behavior.
* **Merge and validation:** PR #44 was squash-merged as 0b1a4a260f6fb2b464c5b5cece92488ff9f87869 (PR head 112e996dd832e353f3ed900ea05a3595d13b2dc3). Hosted CI passed 19/21 checks; the two physical Pentium 4 Northwood self-hosted reference jobs were skipped because that runner was unavailable. Owner Windows XP validation confirmed the JOTR main-menu flicker and Base Assault missing-water anomalies were fixed; broad testing across other games found no regressions. The later owner report that the former T35 visual anomalies have stopped recurring is recorded here, while the physical Northwood validation gap remains explicit.
* **The Sims 2 — high-quality audio cutouts and intermittent hitching:** The owner reports that neither symptom has recurred in the latest retests following the December 18–20 CPU-state/lazy-FPU compatibility work, so this is recorded here as a positive post-fix compatibility result. The hitching was also noticed in other games during the original periods, so it was not established as a Sims 2-only symptom or as sharing a cause with the audio cutouts. Although the symptoms are now considered resolved in the owner's retesting, no particular fix or mechanism has been isolated as their cause.
* **Grand Theft Auto: Vice City — historical MSS-related intro exception:** The owner previously encountered a game exception (c0000005 at 005c2d21); Windows Error Reporting identified MSS 6.1a / mss32.dll as the faulting module. The owner suspected Options → Audio Setup → Dynamic Acoustic Modeling: Off might prevent the crash, based on a preliminary sample. However, the exception has not recurred in retesting since the December 18–20 CPU-state/lazy-FPU compatibility work, including with Dynamic Acoustic Modeling On. Record this as a positive non-reproduction observation, not proof that the CPU-state changes fixed the MSS/game-side exception; no causal link to the Y2KBox fix has been established. This is separate from the still-intermittent Vice City loading-scene stall.

#### Recent symptoms that have not recurred in the latest retests





#### Symptom that remains intermittent

* **Grand Theft Auto: Vice City — intermittent loading-scene stall / hang:** The loading-scene stall continues to occur from time to time. The owner encountered two hangs while using v0.1.1; the stall was also recalled on December 19 builds but had not been reproduced on December 20 builds, and it had not been encountered during v0.1.0 or December 20+ builds. This limited sample does not establish that v0.1.1 reintroduced a regression: the hangs may have been present but simply not encountered earlier, and a game-side or game-copy/version-related cause remains possible. Keep this loading issue separate from the historical MSS-related intro exception; no shared cause has been established.
* **Need for Speed Underground 2 — replay-mode loading stall:** The owner has reproduced this loading-scene stall recently, but it does not happen on every attempt. It remains an outstanding compatibility observation; do not mark it fixed or assume it is caused by CPU emulation. Earlier testing after PR #41 / T33b (3be19a8ce7c8866a40446751f9662fdf03220ed1) showed improved failure containment: the stall no longer appeared to deadlock or freeze the whole emulator, Windows XP remained usable, and the owner could end the game through Task Manager. Preserve that recoverability while investigating any future reproduction.

#### Additional visual and timing observations for future correlation

* **Need for Speed Underground 2:** Traffic vehicles have sometimes been observed suddenly disappearing in front of the player. This may be normal game behavior or a game-side visibility/simulation issue; an emulator defect has not been established.
* **The Sims 2 — neighborhood-map traffic:** The observed traffic vehicles appearing and disappearing abruptly is confirmed as normal game behavior, not a Y2KBox compatibility anomaly. The owner confirmed this against [a Windows XP gameplay video](https://www.youtube.com/watch?v=jVCetiIShCQ) (20:25 total duration). Remove this behavior from the list of suspected emulator issues; no investigation or fix is required.
* **Hitman 2: Silent Assassin — Sicily intro:** The previously reported late/slow location-text fade is not consistently present; in a recent retest, the text appeared normal. Further testing suggests that **skipping the pre-menu intro sequences with Esc may trigger the behavior**. The owner also suspects it may interact with running the Windows XP guest desktop at **85 Hz**, but that combination is not yet isolated or confirmed. It is not known whether the same behavior occurs on real hardware; the owner plans to test that before attributing it to Y2KBox. Treat the trigger and refresh-rate relationship as provisional observations, not a confirmed cause or fix. The earlier Sicily transition/fade observations and technical investigation remain documented under T13 and T36.

These observations may justify targeted follow-up when reproducible evidence becomes available, including checking CPU architectural behavior and its interaction with guest timing, exceptions, state restoration and graphics presentation. They do not, by themselves, prove a CPU defect, a shared root cause, or a regression in Y2KBox. Do not add game-specific workarounds or expand T37's scope into cycle-accurate Pentium 4 emulation. The purpose of T37 remains stronger architectural verification of the supported Northwood non-HT/SSE2 guest contract so that compatibility defects can be detected, minimized, fixed and permanently guarded by CI.


## T04 (P1) Inline PSHUFD / PSHUFLW / PSHUFHW / PUNPCK* / PACK* / SHUFPS — 🟢 DONE
**Status:** DONE 2026-11-18 (implementation 746dae5; benchmark recorded df28ec6)
Legacy XMM forms of PSHUFD/PSHUFLW/PSHUFHW, PUNPCK*, PACK* and SHUFPS now
have inline native x86 TCG lowering. MMX and VEX/YMM forms retain their helper paths.
Dedicated boot-sector functional tests run in Linux/Windows CI:
`xp/bench/shuffletest.asm` and `xp/bench/packunpacktest.asm`.
CI validation: PASS on Linux and Windows (run 44156398064); both
`shuffletest.asm` and `packunpacktest.asm` print `OK` on both hosts.
The Linux CI workflow downloads the pre-T04 baseline artifact (run
44148654097) and compares the raw runtime of one identical 300M-iteration PSHUFD
image on the baseline and current binaries, on the same runner. Each result is the
median of five successful runs. No empty-loop subtraction is used: TCG translation
and dispatch make that a different workload, not an additive overhead. The earlier
negative net times were invalid and are not a performance result. The runner rejects
unexpected QEMU exit codes, timeouts and stderr output. Linux CI benchmark result (AMD EPYC 9V74, same runner/build environment):
baseline median 3.083675 s; T04 median 3.166926 s; relative change -2.70%
(0.974x). This single isolated dependent-PSHUFD microbenchmark shows no
measurable improvement; the small difference may be within shared-runner noise
and is not evidence of a broad regression. Linux result recorded; Windows
functional CI remains independent and is not required for this Linux measurement.

## T05 (P1) Remove IOMMU / SEV / SGX / TDX / VFIO call-site leftovers (preserve KVM) — 🟢 DONE
**Status:** DONE 2026-11-19
* Removed PC-machine IOMMU hotplug registration/state and the PC ACPI DMAR/IVRS
  table builders. Removed the unused AMD-IOMMU stub wiring and its Kconfig options.
  The generic x86 IOMMU stub/interface remains because the KVM split-irqchip IOAPIC
  path still consults it; with no IOMMU device configured it resolves to no device.
* Removed SEV kernel-loader hash bookkeeping, the SEV pflash encryption hook, and
  unused OVMF SEV metadata declarations. Generic CPU CPUID feature gating remains.
* Removed the TDX TDVF-region setup call. Firmware in guest-private memory still
  takes the direct-load path, now selected by
  `machine_require_guest_memfd_private()` rather than SEV/TDX feature predicates.
  The disabled `is_tdx_vm()` predicate remains only for shared CPU feature gating.
* Removed SGX EPC DSDT/SRAT generation and the unused PCMachineState EPC member.
  SGX capability-query and CPUID stubs remain to keep unsupported features masked.
* Removed the dead VFIO compatibility property and its `hw/vfio/types.h` include
  from `pc_piix.c`; VFIO remains disabled in the XP device configuration.
* KVM implementation and required interfaces were not removed by T05. Linux KVM
  restoration remains the separate T17 task.

## T06 (P1) Remaining pruning — 🔴 TODO
**Status:** TODO
Device models still compiled but unused, trace-events of deleted code, QAPI
schemas/commands for removed features, migration extras (COLO, postcopy, multifd -
keep savevm snapshots), vhost/vhost-user, block formats other than raw/qcow2/vvfat?,
net backends other than user/slirp(+socket?), `scripts/`, `python/`, `rust/`, `qga/`.
Use the dead-code technique in HANDOFF 5b. Re-run the boot + vectest checks.

## T07 (P1) Windows host build — 🟢 DONE
**Status:** DONE 2026-11-14 (CI green at 92dbf22, run 43695682586)
GitHub Actions builds and checks Linux (ubuntu-24.04) and Windows (MSYS2 UCRT64): configure,
build `qemu-system-i386[.exe]` + `qemu-img[.exe]`, accelerator/device checks, functional tests,
and the x87 differential test. Windows needed `pc-bios/qemu-nsis.ico` restored (92dbf22).
The current workflow skips both platform jobs for Markdown-only commits; any non-Markdown
change and manual dispatch run the full platform checks and artifact pipeline. The Claude
status hook reports the HEAD run; agents must not poll CI after pushing.

## Owner-run XP guest validation (manual checklist; not an AI-agent task)

XP SP3 boot, desktop, and game launch are already owner-verified. The remaining
checks require a person operating the guest and judging real application behavior;
they are deliberately not claimable or independently completable by coding agents.
Agents may prepare test steps, inspect supplied logs/captures, and analyze reported
results, but must not mark these checks complete without the owner's confirmation.

- Install VMware Tools 10.0.12 (`winPreVista.iso`), selecting the XP SVGA driver
  12.01.08; record any installation or driver issues.
- Confirm 2D/display behavior, resolution changes, mouse integration, and D3D9
  acceleration in representative XP applications.
- Check D3D8 and DirectDraw/Direct3D 7 coverage (including `d3d8to9` or a
  DirectDraw wrapper where useful), shader limits, and representative game behavior.
- Check actual Windows-host visual correctness and performance in the owner's
  representative workloads. Distinguish owner observations from CI/build evidence.
- Record the exact guest setup, application/game, scene, host, and observed result
  in `WORKLOG.md`; update this note only when the owner supplies new evidence.

## T09 (P2) 3D: integrate qemu-vmvga (VMware SVGA II + SVGA3D) — 🟢 DONE
**Status:** DONE 2026-11-24 (integration committed; CI-verified; runtime acceptance tracked separately)
PRIMARY 3D plan (owner proposal 2026-11-14, evaluated and agreed; see HANDOFF 8a).
Repo: https://github.com/qemus/qemu-vmvga (GPL-2.0-or-later, 44-file overlay for QEMU 11.1.x: device
`vmvga`, SVGA3D vgpu9/vgpu10/vgpu11, DXVK-based rendering, `hw/i386/vmport.c`).
* **T09 integration and CI scope is complete.** XP driver, display/2D behavior, D3D API, and game compatibility acceptance belongs to the owner-run XP guest validation checklist above; it is not an unfinished AI-agent task.
  * Overlaid `hw/display/vmware_vga*.c`, `hw/display/include/*`, and `hw/i386/vmport.{c,-vmvga.h}`;
    restored `hw/i386/vmmouse.c` and `pc-bios/vgabios-vmware.bin` from `35a2e66`.
  * Wired `hw/display/meson.build`, `hw/i386/meson.build`, `pc-bios/meson.build`, `hw/pci/pci.c`
    (`VGA_VMWARE` -> `"vmvga"`), `hw/i386/pc_piix.c` (`m->default_display = "vmware"`), and
    `system/vl.c` (`VGA_VMWARE` accepts `"vmvga"` and `"vmware-svga"`).
  * Set `vmvga` as the default and only display device in `configs/devices/i386-softmmu/default.mak`
    (`CONFIG_VGA_CIRRUS=n`, `CONFIG_VGA_PCI=n`, `CONFIG_VMWARE_VGA=y`, `CONFIG_VMMOUSE=y`, `CONFIG_VMPORT=y`).
  * Added `vmport_tcg_backdoor_enabled` (`system/globals.c`, `include/system/system.h`, set in
    `vmport_realizefn`) and exempted ports `0x5658`/`0x5659` (`size <= 4`) in `HELPER(check_io)`
    (`target/i386/tcg/system/seg_helper.c`).
  * Added `xp/bench/vmport_ring3_test.asm` (CPL=3, IOPL=0, 0xFF TSS IOPB test for `0x5658`/`0x5659`
    vs `#GP` on `0x565A`) and Linux/Windows CI checks (`-vga help`, `-device help`, `vmport_ring3_test.asm`).
* **Completion:** no further T09 integration work is pending. The owner-run validation checklist above is the separate place to record ongoing XP driver, display/2D, D3D API, and game-compatibility observations. Do not repeat completed integration/build checks unless the source changes.

## T10 (P2) 3D host backend: Linux (DXVK-native + Vulkan) and Windows — 🟢 DONE
**Status:** DONE 2026-12-19 (Linux live guest validation documented in [issue #29](https://github.com/AhayriSG/Y2KBox/issues/29))
qemu-vmvga renders SVGA3D through DXVK (README: Vulkan-capable GPU + dxvk-native on the host).
* **Integration implemented and CI-verified.**
  * **Linux:** vmware_vga_dxvk_wsi.c synthesizes a sealed-memfd libSDL2-2.0.so.0 WSI shim ("SDL2"),
    or libSDL3.so.0 ("SDL3") implementing the 21 wsi_platform_sdl3_funcs.h symbols when QEMU has
    already loaded SDL2 (--enable-sdl). vmware_vga_dxvk.c searches <exec_dir>/, <exec_dir>/lib/,
    then system paths, pre-loading libdxvk_dxgi.so.0 (RTLD_GLOBAL). CI installs libvulkan1 +
    mesa-vulkan-drivers (lavapipe), packages dxvk-native 3.1.1 .so.0 libs into dist/, and runs
    a headless 3D smoke check (Y2KBOX_3D_HEADLESS=1 with lvp_icd.x86_64.json).
  * **Windows (CONFIG_WIN32) — owner-validated:** Uses a hidden WS_POPUP | WS_DISABLED "STATIC" HWND in
    vmware_vga_dxvk_wsi.c ("Win32") and LoadLibraryA/GetProcAddress/FreeLibrary on "d3d9.dll" /
    "d3d11.dll" (supporting inbox Windows Direct3D with D3D_DRIVER_TYPE_WARP fallback on D3D11, as
    well as optional DXVK Windows DLLs placed beside qemu-system-i386.exe). Repeated owner-run Windows XP
    game testing and feedback provide practical validation that the Windows vGPU path renders and supports
    real guest workloads. This is not a claim of universal compatibility with every game or driver.
  * **Linux — live guest validation accepted:** [Issue #29](https://github.com/AhayriSG/Y2KBox/issues/29) documents
    actual Windows XP guest workloads on a Linux/KVM host using Y2KBox and the DXVK/Vulkan path, including
    *Hidden & Dangerous 2* and *Crazy Taxi*. The contributor subsequently supplied fresh logs from the latest
    unmodified Linux build. This closes the live-rendering integration validation gap; the reported
    approximately 12–17 FPS performance ceiling is a separate guest-side performance investigation, not a
    failure of the host backend to render.
  * **Headless benchmark safety:** vmsvga3d_renderer_realize() skips DXVK/D3D init under -display none
    (via display_backend_active in system/vl.c) unless Y2KBox debug mode (-y2kboxdebugmode on) or Y2KBOX_3D_HEADLESS is set,
    preserving empty stderr and zero overhead in non-3D CI benchmarks.
* **Remaining work:** none for T10. Render-thread pinning remains separately tracked under T14.
## T16 (P3, frozen alternative) VBoxVGA 5.2.x path — 🔴 TODO
**Status:** TODO (not planned; kept as fallback)
If qemu-vmvga proves unworkable on XP: VBoxVGA (VBE dispi + HGSMI/VBVA) + VMMDev (PCI 80ee:cafe) + HGCM +
the Chromium-based 3D host service from VirtualBox v5.2.x (GPLv2; the service is absent from 6.1.4).
Research notes: HANDOFF 8b. Sub-pieces if ever started: T16a VBoxVGA+HGSMI/VBVA, T16b VMMDev+HGCM,
T16c GL stream receiver/replay (consider a separate process).

## T12 (P2) Own front end: launcher + display — 🟢 DONE
**Status:** DONE 2026-12-19 (PR #3; owner-tested on Windows XP guest; subsequent use confirms no outstanding T12 issues)

T12's agreed product scope is implemented: Y2KBox is a **single integrated application** with an **SDL2 + Dear ImGui** frontend around the existing QEMU/VMVGA runtime. It is not a multi-instance manager. The normal user-facing executable is `y2kbox.exe` on Windows and `y2kbox` on Linux; the product uses the fixed XP machine configuration and does not expose arbitrary QEMU command construction or virtual-hardware selectors.

* **Frontend and input:** integrated Dear ImGui menu/settings UI in the existing SDL2 window and event loop; no second SDL event pump or SDL3 migration. UI-captured input is withheld from the guest, including matching releases, while host shortcuts remain functional. Guest rendering, VMVGA/SVGA3D/DXVK, display sizing, mouse capture, and fullscreen behavior are preserved.
* **VM lifecycle and startup:** single-machine start/resume, pause, reset, and power-off controls; preferences and required HDD selection are handled before guest initialization. The frontend remains usable without a configured HDD and guides the user to select an existing image before starting the VM.
* **Storage and media:** existing system HDD image selection, optional floppy and CD/DVD images, portable executable-relative paths, missing-image recovery, and live floppy/ISO mount/eject through QMP without restarting the VM. Disk-image creation remains external; Y2KBox does not bundle or expose `qemu-img`.
* **Preferences:** portable `preferences.ini` beside the executable; RAM setting (2048 MiB default); persistent **Start in Fullscreen Mode** (off by default); persistent **Simple / Full** diagnostic mode (Simple default); first-run guidance and clear preference-write errors.
* **Display and help:** guest-resolution-aware SDL viewport and mouse-coordinate handling, linear filtering default, Y2KBox window branding, fullscreen shortcut, and Help-menu links to the README FAQ and contribution guide.
* **Diagnostics:** Simple remains the compact performance-capture mode; Full remains the detailed, automatically bounded capture with PNG and asynchronous log compression. Preserve the existing Ctrl+Alt+L semantics and use Simple PERFSTATS—not Full PERFSTATS—for performance comparisons.
* **CLI:** `-f` forces fullscreen for that launch without changing the saved startup preference; the Display setting controls the persistent next-launch default.

**Owner acceptance:** The owner tested the frontend and its implemented features on Windows XP, with no regressions spotted. The latest PR #3 head passed the GitHub Actions build on Linux and Windows. Subsequent long-term use has not surfaced any outstanding issue within T12's agreed scope. The owner confirms the previously reported FIFA 2003 launch/display-transition freeze has not recurred for a long time; that historical report is not an active T12 blocker. T12 is therefore **DONE**.

**Deferred / outside this milestone:** multi-instance management; alternative virtual GPU backends (including VBoxVGA/SharedOpenGL); alternate CPU identity profiles; further optional hardware selectors; and other future frontend enhancements. These are not required for the current single-machine Y2KBox product scope and must be separately evaluated/tracked before implementation.

**Historical note:** An intermittent FIFA 2003 launch/display-transition freeze was previously reported on older commits within PR #3. The owner now confirms it has not occurred for a long time. Treat that report as historical context, not as an active issue or a blocker for T12.

## T12a (P1) Grab-mode mouse capture, 1:1 guest tracking, and fullscreen smoothness — 🟢 DONE

**Status:** DONE (PR #48 merged into `main`; owner-tested on Windows XP with no regressions)

**Goal:** Make Y2KBox mouse behavior deliberately guest-centric: guest mouse input is active only while grabbed, with exclusive ownership between the XP guest and Dear ImGui. Grabbed input must retain accurate 1:1 relative movement and remain smooth in both windowed and fullscreen modes.

### Delivered in PR #48

PR #48 ([`ui/sdl2: grab-only 1:1 mouse isolation, stacked top menu bar, and fullscreen/85 Hz smoothness`](https://github.com/AhayriSG/Y2KBox/pull/48)) was merged into `main` on **2026-12-21**.

* **Grab-only 1:1 mouse model:** Guest mouse input is tracked and forwarded only while grabbed. The existing **Ctrl+Alt+G** shortcut grabs/releases capture in both windowed and fullscreen modes. Ungrabbed host mouse input is reserved for the Y2KBox window and Dear ImGui; clicking the guest display does not grab. Held guest mouse buttons are released on ungrab, focus loss, minimize, or window teardown.
* **Exclusive Dear ImGui isolation:** While grabbed, Dear ImGui receives no SDL input events, capture queries return false, mouse coordinates/buttons are detached, and the menu is disabled with open dropdowns closed. Users ungrab before interacting with menus or Settings.
* **Separate windowed menu strip:** The menu bar occupies its own strip above the guest viewport. The guest output no longer overlaps the menu; the window dimensions and viewport are calculated before the first frame to avoid an initial resize jump. Fullscreen remains menu-bar-free.
* **Fullscreen and high-refresh smoothness:** Removed SDL logical-size relative-motion distortion and host cursor-warp feedback loops. Guest hardware cursors are composited into the guest viewport. A decoupled 4 ms (250 Hz) grabbed-input poll, ordered relative-motion coalescing, and 8 ms (~125 Hz) active display/cursor refresh address input FIFO pressure and improve continuous tracking at 85 Hz and above.
* **ReShade compatibility:** Guest cursor composition follows the guest image through ReShade geometric transforms, bezels, and scaling. Interacting with ReShade's own overlay still requires ungrabbing first.
* **Regression coverage:** Added/extended focused lifecycle/concurrency model tests for viewport stacking, cursor-rectangle mapping, relative-motion coalescing, timing constants, and grab-state routing.

### Verification and owner acceptance

* Local SDL lifecycle/concurrency tests passed with `-Wall -Wextra -Werror`, AddressSanitizer/UndefinedBehaviorSanitizer, and ThreadSanitizer.
* SVGA FIFO synchronization model/stress tests passed (50,000 model steps and 2,000 adversarial stress batches).
* Dear ImGui UI sources and SDL2 frontend sources compiled cleanly with the documented warning-as-error checks; headless checks verified menu-bar geometry and Dear ImGui input lockout while grabbed.
* GitHub Actions build workflow for PR #48 completed successfully.
* **Owner Windows XP validation:** The merged build was tested by the owner. No regressions were observed, and mouse movement is now **perfectly smooth**. This includes the previously problematic fullscreen/high-refresh behavior.

The PR's implementation, CI result, and owner acceptance satisfy this task's grab-only input ownership, UI isolation, separate menu layout, 1:1 relative-motion handling, and windowed/fullscreen smoothness goals. T12a is complete.

**Merge commit:** `9583b2c2ed6978bf61378dad06e35f71d3fdff82`

## T13 (P1) Windows TCG performance for ALL guest instruction classes — 🟡 IN PROGRESS
**Status:** IN PROGRESS (T13e-F1 active; other subtracks retain their statuses)

Primary performance target: Windows TCG. Linux product runtime is KVM-only; do not
use Linux TCG timings as a product performance target. Scope is all XP guest
instruction classes up to SSE2, not only SSE2. Use `xp/bench/perf.py` and the
baseline/methodology in `xp/bench/README.md`. Historical profiling, implementation
details, and measurements are indexed under TCG performance in `WORKLOG_INDEX.md`
(especially Sessions 73-80); do not duplicate that full history here.

* **T13e — cross-game scene-transition stalls: DONE (CI-verified).** The original
  multi-second FlatView topology rebuild bottleneck was removed by the ordered-tree
  renderer; the legacy implementation remains available only through
  `Y2KBOX_FLATVIEW_VERIFY=1`. Owner reports the original Joint Operations freezes
  are no longer noticeable and FIFA 2003 is substantially improved. Residual FIFA
  hitches and F1 crowded-grid slowdown are separate follow-ups, not evidence that
  the original FlatView fix failed. See WORKLOG Sessions 74 and 80.
* **T13e-F1 — F1 Challenge '99-'02 crowded-grid slowdown: IN PROGRESS.** Session 75
  reduced measured DXVK buffer-lock time by about 53x using in-flight range tracking
  and safe DISCARD/NOOVERWRITE selection. Sessions 77-79 removed major x87, PIO,
  VAPIC SMC, and TB-lookup costs; owner measured 32.7 FPS average in the Albert Park
  capture at Session 79. Session 80 removed additional VMVGA/BQL and memory-topology
  stalls. The remaining crowded-grid behavior needs fresh, comparable profiling.
  Do not widen deferred-update batching or change guest-visible update ordering:
  previous captures showed each update consumed before another could merge.
  - **Session 115 (pending CI & owner re-capture):** Owner post-Session 80 captures confirmed FIFA 2003 playable (~85.7 FPS, slow-motions gone) and isolated three remaining VMVGA/DXVK/GART BQL hotspots: Hitman 2 Sicily fade (`2,913` unpresented sync ScreenTarget readbacks = `2.410 s`), F1 '99-'02 (`71,979` VB `INVALIDATE` `D3DLOCK_DISCARD` renames = `3.711 s`, 68% of `fifo_run`), and FIFA 2003 (`>256 KiB` VB overlap `flags=0` = `611 ms`, GART O(N) unparent `168 ms` + `741` FlatView commits `1.404 s`). Implemented steady-state FIFO D3D9 flip supersession + eager retired staging copy, per-surface dynamic VB ring sub-allocation + guarded 2 MiB overlap-DISCARD, and O(1) GART QOM property deletion + FIFO-pass GART transaction batching (standalone local C tests passed; CI and owner re-captures pending).
  - **Owner-observed Hitman 2: Silent Assassin — Sicily intro transition stall:** During the transition into the Sicily intro cinematic, the location text fades in extremely slowly, appears at the wrong moment, and then remains stuck on screen. The cinematic does not proceed normally; pressing Esc skips the stalled transition and allows gameplay to continue. Track this as an observed in-game symptom for investigation; its underlying rendering/timing cause is not yet established.
  - **Owner-observed Colin McRae Rally 3 — loading-screen rendering and Career loading stalls:** 2D elements on loading screens can render incorrectly. Career championship races may load unusually slowly or hang indefinitely during the loading screen. The same issue has also been observed in VMware Workstation. No comparison against earlier Y2KBox builds has been performed, so this is not currently identified as a Y2KBox regression.
  - **Related investigation note — game transition/loading symptoms:** Investigate the Colin McRae Rally 3 loading-screen/race-loading problem separately from the Hitman 2 Sicily intro transition stall, while checking whether they share a VMVGA/SVGA3D rendering, resource-lifetime, or synchronization cause. A shared cause is only a hypothesis; neither symptom's underlying cause is established. Do not assume the Colin McRae Rally 3 issue is a regression; no earlier-build comparison has been made.
  - **Session 141 (CI-verified & owner-captured):** Analyzed NFS Underground 2 Simple-mode capture (`y2kbox-log-20261125-151337.log`, 4.9 s, 52 frames ≈ 10.6 FPS) and Full-mode workload log (`145935.log.gz`, timings ignored). Implemented 4 targeted optimizations: D3D9 cube-map render-target compatibility (`a6fbfab`, fixing cube-map eviction/re-upload in `clear_materialize` 55.2 ms and `d3d9_draw_state` 97.5 ms spikes), `PageDesc.code_bitmap` fast path in `tb_invalidate_phys_range_fast` (`6d8c79b`, ~5.8% vCPU `notdirty_write` mixed-page overhead), sparse/chunked `CPUTLB` flushes + `CR3` `MMU_PHYS_IDX` skip (`0e91a16`, `ntdll!memset` 6.00%), and `ctz64` dirty-state scanning + 1-entry vertex-decl MRU cache (`a7eb600`). Standalone local C tests passed; Linux/Windows CI and owner NFSU2 Simple-mode re-capture pending.
  - **Session 142 (CI-verified in run `45824600564` & owner-captured in `174238.log`):** Compared post-Session 141 NFSU2 Simple-mode capture (`y2kbox-log-20261125-161958.log`, 4.39 s, 42 frames ≈ 9.6 FPS; Full-mode `162627.log.gz` used for workload diagnosis only, timings ignored). Confirmed `clear_materialize` (55.2 -> 0.25 ms), `d3d9_draw_state` (97.5 -> 26.2 ms), and `page_collection_lock` (~5.8% -> 0%) wins, and implemented 4 follow-up optimizations: bounding-span/coalesced `CPUTLB` `memset` + clean victim-TLB skip (`cc31b38`, fixing `ntdll!memset` 6.00% -> 14.48% regression), thread-safe TCG IOMMU notifier registration & async cross-thread unmap flush (`d8fecd7`), `VMSVGAGartIOMMUMemoryRegion` for TCG GART aperture (`6516e3d`, eliminating 118.5 ms `gart_map_commit` FlatView rebuilds and ~108.8 ms BQL stalls), and draw-range-bounded dynamic VB prefix uploads (`e7d33aa`, cutting `sid=29` 632.2 MB uploads by ~98.5% in replay). Standalone local `gcc` ASan/UBSan tests passed; Linux/Windows CI and owner NFSU2 Simple-mode re-capture pending.
  - **Session 143 (CI-verified in run `45934359896` & owner-captured in `061028.log`):** Validated Sessions 141–142 in CI run `45824600564` (`linux` + `windows` success) and post-Session 142 NFSU2 Simple-mode capture (`y2kbox-log-20261126-174238.log`, 5.464 s, 61 frames = 11.16 FPS, 22,413 draws/s; Full-mode `174515.log.gz` workload-only): confirmed `gart_map_commit` 118.5 -> 0.0 ms (zero FlatView rebuilds), `dxvk.upload_buffer_copy` 635.2 -> 5.29 MB (99.2% reduction), and `tcg.mmio_bql_wait` 108.8 -> 47.1 ms. Isolated remaining #1 non-JIT hotspot `ntdll!memset` (13.08%, 357 samples) + 1.37M `tcg.tlb_fill`s and delivered 1 CPUTLB optimization (`a752bb37`): exact 2048-bit 2M/4M large-page bitmap for `[0, 4 GiB)` preventing false kernel `INVLPG` full flushes, `dirty_indices[512]` sparse clears, compile-time-constant inlined `vtable` clears, `c.dirty`-filtered page/range flushes, bounded victim-TLB scans, and `MMU_PHYS_IDX` skip in `HELPER(flush_page)`. Standalone `gcc` ASan/UBSan + `-O2 -S` (`-mabi=ms`) checks passed; CI run `45934359896` passed and post-Session 143 capture `061028.log` confirmed `ntdll!memset` fell `13.08% -> 8.74%` (~33% reduction).
  - **Session 147 (CI-verified in run `45986807658` & owner-captured in `143328.log`):** Validated Session 143 and Sessions 145–146 profiler outputs in CI run `45934359896` and post-Session 143 NFSU2 Simple-mode capture (`y2kbox-log-20261127-061028.log`, `4909 ms`, 56 frames = 11.41 FPS, `22,293 draws/s`; Full-mode `061243.log.gz` workload-only). Isolated the #1 remaining non-JIT vCPU hotspot — indirect TB lookup at **16.83%** (`helper_lookup_tb_ptr_state` 10.78%, `tb_lookup` 2.45%, `qht_lookup_custom` 2.21%, `tb_lookup_cmp` 0.74%, `lookup_tb_ptr_slow` 0.65%) — and delivered 1 TCG jump-cache commit (`3f191f90`): 32-byte 64-byte-aligned `CPUJumpCacheEntry` with separate cold `tb[]` array, 6+8 softmmu page-bucket hash split (256 buckets, 64 slots/page), and an inline 64-bit-host softmmu TCG jump-cache probe in `tcg_gen_lookup_and_goto_ptr_state()` gated by `CPUNegativeOffsetState::tb_jmp_cache_fast_gen` (Dekker-synchronized on flushes, breakpoints, and `qemu_set_log`). Standalone `gcc` ASan/UBSan + `-O2 -S -mabi=ms` harnesses passed; CI run `45986807658` passed and post-Session 147 capture `143328.log` confirmed `helper_lookup_tb_ptr_state` fell `10.78% -> 0.00%` and JIT share rose `33.1% -> 54.5%`.
  - **Session 148 (CI-verified in run `45996969516` & owner-captured in `153235.log`):** Validated Session 147 in CI run `45986807658` and post-Session 147 NFSU2 Simple-mode capture (`y2kbox-log-20261127-143328.log`, `5025 ms`, `2,514` samples, 53 frames = 10.55 FPS; Full-mode `143119.log.gz` workload-only). Isolated the #1 remaining non-JIT hotspot — TB lookup miss path at **12.01%** — and delivered 1 TCG jump-cache commit (`dcfbd2a4`): 2-way 64-byte-aligned `CPUJumpCacheSet` (`7+7` hash = 256 slots/page, non-moving ways + `victim_bits`), branchless 64-bit-packed 2-way inline TCG probe calling direct `HELPER(lookup_tb_ptr_miss)`, and exact-page `tb_jmp_cache_clear_page()`. CI run `45996969516` passed and post-Session 148 capture `153235.log` (`56 frames = 11.53 FPS`) confirmed TB lookup miss samples fell 59–66% (`qht_lookup_custom` `3.70% -> 1.53%`, `tb_lookup` `2.35% -> 0.83%`, miss helper `2.31% -> 0.78%`, `qemu_c` `35.4% -> 26.8%`).
  - **Session 149 (CI-verified in run `46006538372` & owner-captured in `165024.log`):** Validated Session 148 in CI run `45996969516` and post-Session 148 NFSU2 Simple-mode capture (`y2kbox-log-20261127-153235.log`, `4,859 ms`, `2,422` samples, 56 frames = **11.53 FPS**; Full-mode `153516.log.gz` workload-only). Delivered 1 CPUTLB/x86 commit (`7f6eb2da`, followed by `68059aa7` + `12128a78`): x86 `CR4.PGE` / `PG_GLOBAL_MASK` global TLB preservation across `MOV CR3` and TSS task switches, table-scaled dynamic `dirty_indices`/`nonglobal_indices`, exact `n_used_entries`/`global_count` accounting, and locked `victim_tlb_hit` `fulltlb` swap. CI run `46006538372` passed and post-Session 149 capture `165024.log` (`5,424 ms`, 61 frames = **11.25 FPS**, `2,094 draws/frame`, `23,546 draws/s`) confirmed `tcg.tlb_fill/s` dropped **-36.2%** (`248k/s -> 158k/s`), `victim_tlb_hit` fell out of Top 30, `draws/s` rose **+7.1%**, and `tb_exec_work/s` rose **+5.2%**.
  - **Session 150 (CI-verified in runs `46018550976`/`46029815477` & owner-captured in `185256.log`):** Validated Session 149 in CI run `46006538372` and `165024.log` (`165232.log.gz` workload-only). Delivered 1 commit (`b9f3b819`): `cputlb_mmio_bql_lock()` honoring `mr->lockless_io` and timing softmmu MMIO BQL waits (`accel/tcg/cputlb.c`), 256-byte DbgHelp displacement bucketing for `disp >= 0x200` (`accel/tcg/vcpu-profile.c`), and per-draw `range_plans` + `scan_index_bounds` caching in `vmsvga3d_d3d9_runtime_draw_primitives()` (`hw/display/vmware_vga_vgpu9.c`). CI runs `46018550976`/`46029815477` passed and post-Session 150 Simple capture `185256.log` (`5,310 ms`, `65` frames = **12.24 FPS**, `os_dll` `33.3% -> 22.8%`) confirmed `ntdll.dll!memset+0x3300` (**10.80%**) is a single 256-byte bucket and unmasked `tcg.mmio_bql_wait` (`81.7 ms -> 382.2 ms`, matching `428.0 ms` total vCPU BQL waits vs `431.3 ms` main-thread VMVGA BQL hold).
  - **Session 151 (pending CI & owner re-capture; T13 / T26 VMVGA):** Validated Session 150 in CI runs `46018550976`/`46029815477` and `185256.log` (`185459.log.gz` workload-only). Isolated main-thread VMVGA BQL hold (`431.3 ms`: `fifo_run` `334.9 ms` + `screen_target_async_poll` `59.8 ms` + `display_frontend` `23.9 ms` + `display_fifo` `8.4 ms`) as the direct 1-to-1 driver of `428.0 ms` instrumented vCPU BQL waits (`NtWaitForAlertByThreadId` 8.46% + SRWLock/WaitOnAddress = 9.71%). Delivered 1 commit (`76b1d734`): TCG-only VMVGA `device_lock` (`BQL -> device_lock`, zero-cost KVM no-op), lockless `SVGA_REG_SYNC` fast-path, BQL release across 14 audited pure-3D FIFO commands (`hw/display/vmware_vga.c`, `hw/display/vmware_vga_3d.c`) and DXVK D3D9/D3D11 ScreenTarget async readback polling (covering 91.5% of VMVGA BQL hold), plus lock-free Win64 TEB-bounded `os_dll` stack-caller capture (`Y2KBOX-PROF-OS-CALLER`) in `accel/tcg/vcpu-profile.c` to attribute `ntdll.dll!memset+0x3300` (10.80%). Standalone `gcc` ASan/UBSan + TSan harnesses passed; Linux/Windows CI and owner NFSU2 Simple-mode re-capture pending.
  - **Session 152 (owner-validated regression mitigation; DONE 2026-11-28; T13 / T26 VMVGA):** Investigated post-Session 151 (`76b1d734`) graphical regressions in Hugo Bukkazoom (`143107` vs `145651`: black 2D text box bg) and Hitman 2: Silent Assassin (`144345` vs `145143`: missing shutters; `144403` vs `145152`: transparent ESC menu bg, missing glyph, 0/115 draw diffs under full-mode capture proving pre-capture texture/MOB corruption; intermittent black Vittorio). Delivered 1 narrow fix commit (`d6575f30`, `hw/display/vmware_vga.c`, `hw/display/vmware_vga_3d.c`): flush deferred GART IOMMU/MemoryRegion batches (`vmsvga3d_gart_txn_flush()`) before `vmsvga_bql_release_begin()` with dirty/active GART guard, and defer `SVGA_FIFO_STOP` updates across BQL-released commands/rewinds with release-ordered `vmsvga_fifo_publish_stop()` (paired with acquire `SVGA_FIFO_NEXT_CMD` / atomic `bql_released`). All 14 pure-3D commands remain BQL-free, preserving NFSU2's speedup. Standalone `gcc` ASan/UBSan + TSan harness passed (`0` stale TLBs, `0` mid-command/corrupted MOB reads, `0` races). Follow-up (`b8e5d457`, after owner re-test `155618`/`155656` revealed `Blocked re-entrant IO on MemoryRegion: vmsvga-io at addr: 0x0`): `s->fifo_bh` (`qemu_bh_new_guarded`) left `dev->mem_reentrancy_guard.engaged_in_io = true` across `bql_unlock()`, causing `system/memory.c:571` to drop vCPU PIO writes (`SVGA_INDEX_PORT`/`SVGA_REG_SYNC`) and return `0` for `SVGA_REG_BUSY` reads while `vmsvga_fifo_bh` was running; saved/cleared `engaged_in_io` under BQL in `vmsvga_bql_release_begin()` and restored it under BQL in `vmsvga_bql_release_end()`. Standalone A/B ASan/UBSan + TSan harness reproduced `blocked_io=2714, corrupted_mob=231` unfixed and passed with `0` blocked I/O, `0` corrupted MOBs, and `0` races fixed; Owner validation (2026-11-28): the owner reports that the Session 152 fixes have done their job against the Session 151 regression. In Hitman 2: Silent Assassin's Sicily transition, the location text still appears late and fades in slowly, but after waiting the in-game intro cinematic now starts; this is improved over the Session 151 regression, where the transition did not reach the cinematic. The underlying Sicily timing/fade issue remains open and is not considered fixed by Session 152. This acceptance records the owner's observed regression mitigation; it does not claim that every earlier Hugo Bukkazoom / Hitman 2 scene-specific visual symptom was separately re-tested. SDL2 fullscreen/input observations are recorded separately in WORKLOG and are not attributed to the VMVGA fixes.
* **T13 profiling P1 — per-second TCG counters and attribution coverage: DONE (CI-verified in run `45934359896` & owner-captured in `061028.log`).** The existing Windows x64 TCG sampler now emits additive `Y2KBOX-PROF-TCG-SEC` interval deltas for the eight existing TCG counters (including TB-execution work units), and `Y2KBOX-PROF-META` reports PE-symbol, DbgHelp, unresolved-host, and zero-guest-PC sample counts. It also reports whether the 131,072-host-sample cap or 600-second timeline cap was actually hit, plus the highest sampled second, so capped captures are not mistaken for complete coverage. This is emitted in both Simple and Full Mode; Full Mode's existing detailed event logging is unchanged. Continue to use Simple Mode PERFSTATS for performance comparisons; Full Mode PERFSTATS remain diagnostic only. See WORKLOG Sessions 145–147. Validated in CI run `45934359896` and `061028.log` (`sample_cap_hit=0`, `timeline_cap_hit=0`, `host_unresolved=0`, `jit_guest_pc_zero=0`).
* **Current resume:** start with the latest owner-supplied capture. Establish its
  exact game, scene, weather, resolution, and duration before comparing against a
  matching baseline. Inspect the complete `Y2KBOX-PERF`/`Y2KBOX-PROF` records;
  `cpu.exec` aggregate timing alone does not identify a bottleneck. Keep F1 crowded-grid profiling separate from FIFA residual hitches; agents may analyze supplied captures. Make no source change until a repeatable hotspot
  is isolated.
* **T13a x87: PAUSED.** Existing guarded host-x87 fast paths remain: arithmetic,
  square root, exact integer loads, and normal-finite FST m32/m64 stores, with
  SoftFloat fallback and the `XPQEMU_NO_HX87=1` differential kill switch.
  The legacy `xp/bench/x87cmp.sh` / 46-operation harness has been retired:
  its remaining useful coverage was migrated into the maintained
  `xp/x87verify/` suite in PRs [#15](https://github.com/AhayriSG/Y2KBox/pull/15),
  [#16](https://github.com/AhayriSG/Y2KBox/pull/16), and
  [#18](https://github.com/AhayriSG/Y2KBox/pull/18). The current suite provides
  Stage 1 hardware-reference vs SoftFloat checks, Stage 2 host-x87 fast-path vs
  SoftFloat checks, directed edge cases, randomized operands, and the IA-32
  Northwood-targeted assembly audit; hosted CI still does not constitute physical
  Pentium 4 Northwood validation. This verification work does not establish a
  general application performance gain. Do not expand host-x87 fast paths without
  representative XP workload evidence. The two remaining x87 precision gap
  families (`GAP-001` C1 round-up bit and `GAP-005` 80-bit `FSIN`/`FCOS`/`FSINCOS`/`FPTAN`
  precision) are tracked in **T31** below. See WORKLOG Sessions 77, 178, 181–183,
  and `xp/x87verify/README.md`.
* **T13b call/ret and TB lookup: IN PROGRESS.** Sessions 78-79 enlarged and optimized
  the jump cache, made flush O(1), and added a zero-frame fast lookup path. Session 147
  revisited T13b after `061028.log` showed indirect TB lookup at 16.83% (`helper_lookup_tb_ptr_state`
  10.78% + `tb_lookup`/`qht_lookup_custom` 6.05%), delivering inline TCG jump-cache probing,
  32-byte aligned entries, and a 6+8 page-bucket hash split (`3f191f90`; CI run `45986807658`
  and `143328.log` confirmed `helper_lookup_tb_ptr_state` 10.78% -> 0.00%). Session 148
  targeted the remaining 12.01% TB lookup miss path in `143328.log` with a 2-way 64-byte-set
  jump cache (`7+7` hash), branchless 64-bit-packed inline probe, direct `HELPER(lookup_tb_ptr_miss)`,
  and exact-page `tb_jmp_cache_clear_page()` (`dcfbd2a4`; CI run `45996969516` and `153235.log` confirmed 59–66% miss-path reduction).
  Session 153 added `tcg_flush_jmp_cache_nonglobal()` and vCPU-private sparse non-global
  jump-cache tracking (`c9e90eb0` on PR branch `perf/tcg-nonglobal-jmp-cache`) so
  `tlb_flush_by_mmuidx_nonglobal()` preserves single-page `CR4.PGE` global kernel TBs
  and keeps `tb_jmp_cache_fast_gen` armed across `MOV CR3` (with full-flush fallbacks on
  overflow, global/large-page TLB resize, and large-page `INVLPG`; CI and owner XP
  validation pending); see WORKLOG Sessions 78-79, 147, 148, and 153.
* **T13c REP string operations: TODO.** Consider whole-span host `memmove`/`memset`
  only for plain RAM within a page, DF=0, and no watchpoints. Preserve the generic
  path for MMIO, page crossings, and self-modifying-code pages.
* **T13d legacy XMM register caching: DONE.** The cache and Win64 five-register
  pressure guard are retained. Linux and Windows A/B results were effectively
  near-neutral; no broad speedup was demonstrated. Do not expand without generated-
  code profiling and a targeted benchmark. See WORKLOG Sessions 68 and 77-79.
* Other candidates (lazy flags/helper exits, SoftMMU/TLB, TB chaining/invalidation,
  interrupts/ring transitions, sysenter/int 2e, timers, storage, SVGA3D, MTTCG)
  must be prioritized from measured Windows XP workload evidence, not assumptions.
* For every change: record comparable A/B measurements and methodology in
  `WORKLOG.md`, retain relevant regression tests, and obtain the normal CI result.
  Do not add recurring CI performance benchmarks.

## T14 (P1) Threading model and thread pinning — 🔴 TODO
**Status:** TODO
Define which host threads exist (vCPU, main loop, IO, audio, display/3D) and pin them
(vCPU thread to the fastest/performance core, others elsewhere) with Windows
(`SetThreadAffinityMask`/`SetThreadIdealProcessorEx`, priority) and Linux (`sched_setaffinity`)
APIs. Respect hybrid CPUs (P/E cores). Make it automatic (no user flags), with a safe fallback.
Measure scheduling and affinity changes with the guest fixed at exactly 1 vCPU; do not introduce a multi-vCPU test mode.

## T15 (P3) Restore and enable VirtIO Block + Net for XP — 🟢 DONE
**Status:** DONE 2026-11-21
The minimal VirtIO implementation and build wiring have been restored from the exact upstream QEMU 11.1.90 baseline (`9d7d057a558b9a1c232cea390b4481dd20d9c9ce`): shared VirtIO core/config/bus/QMP, PCI transport, VirtIO Block + Net frontends and implementations, `net_rx_pkt`, and the missing public headers. Meson wiring includes only the selected Block/Net device sources. `CONFIG_VIRTIO`, `CONFIG_VIRTIO_PCI`, `CONFIG_VIRTIO_BLK`, and `CONFIG_VIRTIO_NET` are enabled; unrelated VirtIO devices remain disabled.

Linux and Windows CI both pass on the validated source state at `d95d75703577a65e913d2451d0f01bfbb915a477`. Owner confirms QEMU launches and boots Windows XP with VirtIO enabled and reports a substantial initial improvement in interactive performance. The standard XP launch profile now uses VirtIO Block for the system disk and VirtIO Net for networking. This task's source restoration, device registration/build validation, and launch-profile integration are complete; the owner will continue manual workload-specific performance and reliability comparisons. **Do not add recurring CI performance benchmarks.**

The Linux build fixes are part of the final scope: `vhost_vdpa` is disabled to avoid the pruned host vhost-vDPA source; `vhost_kernel`, `vhost_user`, and `vhost_crypto` are disabled to prevent unresolved generic host-vhost references; `vhost_net` remains disabled. Plain guest VirtIO Block/Net use QEMU userspace queues and do not require host vhost acceleration. The VirtIO Net PCI frontend no longer requests the unavailable optional `efi-virtio.rom`; UEFI/PXE network boot is out of scope. Linux KVM and Windows TCG remain separate and unchanged.

* Standard launch defaults: `virtio-blk-pci` for the system disk and `virtio-net-pci` for networking.
* Keep **PIIX IDE** and **RTL8139** enabled as independent fallbacks. A system-disk controller change must not implicitly change the network adapter, or vice versa.
* Keep the CD-ROM on the existing **PIIX IDE** path. Do not enable VirtIO SCSI or a VirtIO CD-ROM in this task. T12 may later expose an optional VirtIO SCSI CD-ROM choice after its device implementation and XP driver path are restored and validated; PIIX IDE remains the default.
* For a fresh XP installation, load the XP x86 `viostor` driver from `virtio-win-0.1.141_x86.vfd` through text-mode Setup's F6 flow. Install the XP x86 NetKVM driver after setup. Existing IDE installations must have `viostor` installed before switching their boot disk to VirtIO Block.
* Owner-led disk and network performance comparisons remain manual and workload-specific. Keep benchmark scripts available for deliberate A/B runs, but do not add recurring performance benchmarks to CI.
## T17 (P1) Restore Linux KVM accelerator; keep Windows TCG-only — 🟡 PAUSED
**Status:** PAUSED (Linux KVM implementation and CI build restored; host runtime validation outstanding)
Earlier host/accelerator stripping removed the KVM implementation (see the historical
Session 1 entry in WORKLOG.md). Restore the Linux KVM build and runtime path, including
the required accelerator sources, x86 KVM hooks, machine/interrupt/clock integration,
headers, stubs, Meson/Kconfig wiring, and any shared dependencies removed with it.
Do not blindly copy an upstream directory: compare against this fork's QEMU base and
current XP-only configuration, then restore the smallest complete dependency set.

Restore checkpoint (2026-11-19; historical build issues resolved): The Linux x86
KVM accelerator, x86 backend, and PC KVM interrupt/clock integration were restored
with Linux-only Meson wiring. Follow-up CI failures involving over-pruned KVM nested
state, a Linux-only header in the disabled TDX stub, and stale optional RAPL energy-MSR
references were addressed; subsequent Linux/Windows CI passed. Windows remains
TCG-only. The remaining acceptance gap is runtime validation on a KVM-capable Linux
host; compile-only CI is not sufficient.
* Linux: compile and ship KVM as the only supported runtime accelerator. The launcher
  must check that `/dev/kvm` exists and is accessible before starting QEMU; if not, show a
  clear actionable error such as: `KVM is required. Enable hardware virtualization/KVM
  and grant your user access to /dev/kvm, then restart Y2KBox.` Do not silently fall back
  to TCG. Internal TCG-only Linux CI/development builds may exist, but are not product
  builds and do not define a supported Linux runtime.
* Optional KVM RAPL guest energy-MSR emulation is outside the XP product scope;
  its vmsr_energy backend was removed by the original pruning pass and must not be
  partially referenced by the restored KVM implementation.
* Windows: remain TCG/MTTCG-only. Do not restore WHPX or other Windows accelerators.
* TCG performance work and optimization acceptance are Windows-only.
* **Resume here:** run the supported Linux product build on a KVM-capable Linux host,
  confirm `/dev/kvm` access and successful XP guest launch with `-accel kvm`, and
  record the exact host/kernel/guest result. Do not repeat the completed source
  restoration or reintroduce the removed optional RAPL integration without new evidence.
* Preserve the XP machine/device constraints and keep IOMMU, SEV, SGX, TDX, and VFIO
  disabled unless a concrete dependency proves otherwise.
* DoD: Linux product CI builds with KVM support and reports KVM as the only supported
  runtime accelerator; a KVM-capable Linux host boots the XP guest with `-accel kvm`.
  A Linux host without accessible `/dev/kvm` is rejected by the launcher with the
  documented actionable prompt (no fallback). Windows CI builds and runs the TCG checks
  without KVM dependencies. Record exact host/guest validation and do not claim KVM
  runtime success from compile-only CI.


## T18 (P2) Evaluate Windows TCG virtual-memory backend APIs — 🔴 TODO
**Status:** TODO
Investigate whether Windows guest-memory allocation, reservation, mapping, or remapping
is a measurable cost in the Windows TCG execution path before implementing a new
backend. Candidate APIs include `VirtualAlloc2` and `MapViewOfFile3` (Windows 10
version 1803+), particularly their address requirements and placeholder reservation /
replacement support. These APIs provide more control over virtual address-space layout;
they are not assumed to make translated guest instruction execution faster.

* **Profile first:** use representative TCG workloads and generated-host-code / runtime
  profiling to determine whether guest-memory allocation, mapping, remapping, TLB/page
  behavior, or address-space layout is a material bottleneck. Separate startup/setup
  costs from steady-state guest execution.
* **Prototype only if justified:** compare a narrowly scoped Windows implementation
  against the existing memory path. Preserve the current implementation as a fallback
  until the new path's compatibility and reliability are established.
* **Benchmark:** use repeatable A/B measurements across memory-intensive and
  representative end-to-end workloads; include startup and memory-footprint effects.
  Do not accept the change based solely on API novelty or synthetic allocation timings.
* **Decision gate:** if profiling does not identify a relevant bottleneck, leave the
  existing backend unchanged and close/defer this task without implementation.
* **OS policy:** Windows 10 1803+ is the encouraged technical baseline documented in
  README.md, not an unconditional requirement introduced by this task. Do not raise
  the formal minimum OS version without a separate compatibility decision.
* **Scope:** Windows TCG only. Linux remains KVM-only; no Linux TCG product path.


## T19 (P1) General SDL diagnostic logging capture — 🟡 IMPLEMENTED
**Status:** IMPLEMENTED (full-mode graphics-event coverage expanded; XP capture validation and Linux/Windows CI pending)
Add an SDL2 host-side keyboard shortcut that captures a selected diagnostic
interval across Y2KBox, without continuously generating diagnostic output.

* Diagnostic verbosity is configured independently of device creation with
  `-y2kboxdebugmode simple|on`; the integrated frontend defaults to Simple.
  This is the command-line equivalent of T12's future **Debug mode** GUI
  setting. Do not put the debug property inside the
  `-device vmvga` declaration or expose the internal VMVGA property to users.
* The frontend always has diagnostic capability available in Simple or Full
  mode. The SDL title advertises Ctrl+Alt+L; selecting a mode does not itself start
  continuous output, and diagnostic streams remain quiet between captures.
* Use the existing SDL host-hotkey modifier chord and add **Ctrl+Alt+L** to toggle
  capture; consume the key so it is not sent to the guest.
* On activation, create a new timestamped `y2kbox-log-YYYYMMDD-HHMMSS.log`
  file (adding a numeric suffix on collisions), redirect stderr to it, and enable
  general performance counters, VMVGA local diagnostics, VMPort GuestRPC
  diagnostics, and the relevant VMVGA/VMPort/vdagent trace events. Reset all
  `Y2KBOX-PERF` counters and timing baselines at capture start; report only that
  interval's measurements when stopping. This resets diagnostic statistics only,
  not the VM or guest. On stop, disable those diagnostic sources and restore
  original stderr. The VM keeps running. Never append sessions or overwrite an
  existing capture. Do not emit routine
  capture start/stop markers or diagnostic output to the console while inactive.
* Show generic diagnostic-logging availability and active state in the SDL title
  only when debug mode is enabled. The title also identifies the selected
  summary/detailed capture mode. Report actual file/descriptor errors, not
  routine logging status.
* **Capture verbosity:** `simple` is compact mode. It samples the first four
  SYNC writes/results, fence events, and FIFO-run-end records, plus the first
  eight selected 3D-command records. It preserves FIFO stalls, failures,
  state-change diagnostics, and fence-goal hits. At capture start, reset the
  VMVGA flight-recorder interval counters; at stop, emit the final flight
  summary and FIFO command histogram. Existing `Y2KBOX-PERF command` records
  retain per-command counts and timing. Use `-y2kboxdebugmode on` for full
  selected per-event VMVGA output; full mode is explicitly opt-in and can
  generate large files. D3D9 `supersede-flip` readback events retain every
  event in full mode; simple mode emits the first two per capture and reports
  the interval total, first/last SID, per-SID counts (up to four distinct SIDs),
  and overflow-event count for SIDs beyond the tracked set at capture stop.
* No separate `-trace "vdagent*"` command-line option should be required.
  Remove shell-level `2>` redirection guidance; it prevents interval capture.
* **Full-mode safety limit:** a full (`on`) capture automatically stops after
  two seconds, including when the tester forgets to press the hotkey again.
  Ctrl+Alt+L is ignored while Full mode is active; the two-second timeout is
  mandatory. After stderr is flushed and restored, the
  completed full capture is compressed to the same timestamped `.log.gz`
  filename using zlib compression level 9 (maximum); the uncompressed `.log` is removed only after gzip succeeds.
  If compression fails, retain the original `.log`. Simple captures remain
  manually stopped, uncompressed `.log` files with no duration limit. For
  performance investigations, start with Simple mode: its PERFSTATS and
  `Y2KBOX-PERF` aggregate summaries may be sufficient in some cases; use Full
  mode when detailed per-event correlation is required.
* DoD: Linux and Windows SDL builds compile in CI; static review confirms all
  diagnostic sources are quiet while inactive and stderr is restored on stop;
  owner verifies hotkey, output coverage, and repeated intervals in an XP guest.
  No branch or PR.

* **Owner-run Windows XP capture verification (2026-11-24; Session 127):**
  - Simple capture: approximately 48 KB; capture header reported `capture_mode=simple`. Its capture-stop summary reported 734 superseded flips, `event-lines=2`, first/last SID 2/1, and per-SID counts of 367 each.
  - Full capture: approximately 1.5 MB; capture header reported `capture_mode=on`. Its summary reported 766 superseded flips and `event-lines=766`, confirming all supersede events were emitted individually in full mode.
  - Owner confirmed the false unknown-register warning for the valid `SVGA_REG_BUSY` read was absent from both captures. These separate captures naturally had different event totals.
  - This verifies the inspected simple/full capture behavior on the owner's Windows XP run. It does not establish Linux/Windows CI status or repeated-interval acceptance; keep T19 IMPLEMENTED until those remaining DoD checks are satisfied.

* **Full-mode graphics-event expansion (Session 128; static review only):**
  - In `on` mode, emit a `VMVGA-FIFO` record for every FIFO command, including its monotonic capture-local sequence number, decoded name when known, command ID, FIFO offsets, remaining word count, and SYNC state. The sequence number helps correlate command dispatch with subsequent operation-level records.
  - Add operand-level records for legacy 2D `SURFACE_COPY`, `SURFACE_FILL`, and `RECT_COPY`; existing `RECT_FILL` and `UPDATE` rectangle records remain in place.
  - Full mode now activates the previously opt-in deep D3D9 draw and state/target diagnostics, including detailed draw planning/submission and render-target/texture state activity. The compile-time developer switches remain disabled for ordinary/simple captures; the runtime full-mode selection enables the detail.
  - This improves visibility into the 2D FIFO and D3D9 rendering paths, but does not label a command as a minimap/HUD element or prove the cause of flicker. The minimap may itself be rendered as textured 3D geometry. Correlate the new event sequence with the visible symptom and existing readback/presentation records.
  - Expected log volume is substantially higher in Full mode. Simple mode remains the default and diagnostic streams are inactive between captures. No rendering, scheduling, or synchronization behavior was intentionally changed.
  - Static source review only; no local build, runtime test, XP capture, or CI run was performed. The next owner test should use one full-mode capture spanning the minimap flicker, rather than separate tests for each trace category.

* **Simple-mode warning retention and dispatch classification (Sessions 124–125; static review only):**
  - Added capture-gated `VMVGA-WARN` records for explicit legacy FIFO/2D rejection cases that previously existed only as `VPRINT` messages (normally compiled out unless `VERBOSE`), including unhandled commands/escapes, `NOP_ERROR`, invalid geometry/ROP/surface operations, invalid cursor payloads, oversized cursor payloads, allocation failures, invalid GMR2 flags, invalid Screen definitions, ignored fence-goal values, BIOS writes, and unknown register accesses.
  - Session 125 corrected two misplaced warnings discovered in an owner simple-mode capture: the generic FIFO warning now occurs only after the legacy switch and SVGA3D dispatcher both decline an unhandled non-3D command; SVGA3D keeps its own unknown-command diagnostics. The unknown-register-write warning now lives only in the register switch's `default` case. Recognized FIFO commands and valid register writes are no longer mislabeled as unknown.
  - Session 126 moved unknown-register-read warnings into the register-read switch's `default` case after the owner capture exposed index 22 (`SVGA_REG_BUSY`) being mislabeled as unknown. Simple mode now bounds repeated D3D9 `supersede-flip` event lines to the first two per capture and emits a capture-stop count/per-SID summary; full mode retains every event. Static review only; build/runtime/CI and owner retest remain pending.
  - Added explicit warning records for SVGA3D command IDs outside the known range and in-range IDs with no command metadata. Existing 3D stall, FIFO stall, fence-goal, and abnormal SYNC/FIFO conditions remain independently visible.
  - This is targeted retention, not a universal severity framework. QEMU/DXVK errors emitted through their own stderr/error-reporting paths are not controlled by the VMVGA event sampler; full source-wide severity audit and repeated-warning aggregation remain future work. No build/runtime/CI validation yet.
  
* **Focused VB-ring pressure profiling implemented (Session 119; owner verification pending):**
  - Ctrl+Alt+L start resets per-surface profiling-only counters; capture stop emits one `Y2KBOX-PROF subsystem=vmvga.vb_ring` line for each eligible dynamic D3D9 vertex buffer still represented by a live guest surface. Newly created surfaces inherit the active capture state.
  - `capacity_bytes`: largest host D3D9 VB allocation observed during the interval. `allocated_bytes`: cumulative bytes copied by successful uploads during the interval. `reused_bytes`: the subset copied with successful `D3DLOCK_NOOVERWRITE`. `discard_count`: successful `D3DLOCK_DISCARD` uploads. `wrap_count`: successful DISCARDs caused by a ring-end wrap. `high_water_bytes`: greatest absolute host-buffer byte end touched. `overlap_discard_count`: successful DISCARDs selected by the in-flight-overlap fallback. `allocation_failures`: failed ring upgrades and failed NOOVERWRITE lock/unlock attempts.
  - Follow-up diagnostics distinguish `upgrade_failures`, `method_failures`, `lock_failures` and `unlock_failures` while retaining `allocation_failures` as their aggregate. `last_failure_stage` identifies the most recent failure (1=ring upgrade, 2=COM method lookup, 3=NOOVERWRITE Lock, 4=NOOVERWRITE Unlock); the record also includes its HRESULT when available, lock flags and VMVGA trace sequence. These are capture-only per-surface counters emitted once at capture stop; they do not add per-upload log writes. The upgrade helper currently exposes only success/failure, so its HRESULT/reason is intentionally not fabricated.
  - Both full-buffer DISCARD uploads and range-based uploads are included. Renderer teardown/recreation reattaches surfaces to the profiling registry without losing the active capture interval. Counters update only after successful unlock, except explicit allocation/lock failure counts. No per-upload output, allocation, or lock was added; capture-off upload path only checks the profiling-active flag. Allocator decisions and Session 115 behavior are unchanged.
  - T19 remains IMPLEMENTED pending Linux/Windows CI and owner verification of simple and full capture contents, including repeated intervals in an XP guest. ScreenTarget/GART profiling remains deferred.

* **Session 174 update (2026-12-05, branch `perf/unified-detailed-logging`):** Merged Simple and Full into a single high-performance **Detailed** mode (keeping **CDVD-ATAPI** separate), changed auto-stop from 2 s to 5 s, replaced unbuffered `stderr` + post-stop `wb9` compression with an async chunk-buffered streaming gzip (`wb1`) logger (`util/y2kbox-diag-log.c`), restored BQL release and lockless `SVGA_REG_SYNC` during capture, added lossless delta state snapshots and SSE2 geometry bounds decoding, and added `Y2KBOX-LOG-OVERHEAD*` capture self-impact reporting. Legacy CLI `simple` and INI values `0/1/2` map to Detailed. Standalone compiler/sanitizer/differential tests passed; full QEMU build, CI, and owner Windows XP runtime testing remain pending.

## T20 (P2) Full BIN/CUE CD-image parsing — 🟡 IMPLEMENTED
**Status:** IMPLEMENTED (Session 158, PR branch `feat/bincue-cdrom-support`, commit `1bcf08a5`; pending Linux/Windows CI and owner Windows XP runtime verification)
Implement full BIN/CUE parsing for Y2KBox's emulated CD-ROM, not merely a limited
or strict-subset parser. Support the complete CUE-sheet syntax and all defined
CUE flags (including flags such as `DCP`), with correct track/index and sector
layout handling. Use the CD-ROM references in HANDOFF.md section 9 (libcdio,
86Box, DuckStation, and the CUE-sheet format references) when designing and
validating the parser.

**Implementation reference:** [zirize/qemu-cue-bin](https://github.com/zirize/qemu-cue-bin)
is a useful QEMU-based implementation reference, not a ready-to-apply patch.
Its parser covers common data/audio track modes, single/split BIN files,
INDEX 00/01, and PREGAP/POSTGAP; its broader patch set also implements CD-DA
commands and audio playback. The fork was developed against QEMU 11.1.50,
whereas Y2KBox is based on QEMU 11.1.90, so expect API/context differences
and integration work. Review and adapt the parser and relevant ATAPI changes
against Y2KBox's current source; do not assume the fork's patch series applies
cleanly or that its test coverage proves full CUE-format compliance.

Keep the parser's scope clear: preserve the existing plain-ISO path and add
correct BIN/CUE track, index, pregap/postgap, file-offset, sector-size and
sector-format handling. Validate representative and malformed CUE sheets,
including multiple/split BIN files and all supported track modes/flags. Treat
CD-DA playback and its ATAPI command/audio-device integration as a separate
scope decision if it is not required for full BIN/CUE image parsing; do not
silently count the fork's audio features as required parser work.

Keep this distinct from frontend live disc swapping. T12's GUI mount/eject
workflow for changing the emulated CD-ROM image at runtime is already
implemented; T20 is specifically the remaining BIN/CUE image parsing work.

**Implemented in Session 158 (`1bcf08a5`):**
- Full CUE-sheet parser & sector backend (`include/hw/ide/cdrom-cue.h`, `hw/ide/cdrom-cue.c`) supporting all 13 CUE commands (`REM`, `CATALOG`, `CDTEXTFILE`, `TITLE`, `PERFORMER`, `SONGWRITER`, `FILE`, `TRACK`, `FLAGS`, `ISRC`, `PREGAP`, `INDEX 00..99`, `POSTGAP`), all 10 track modes (`AUDIO`, `CDG`, `MODE1/2048`, `MODE1/2352`, `MODE2/2048`, `MODE2/2324`, `MODE2/2336`, `MODE2/2352`, `CDI/2336`, `CDI/2352`), all 4 flags (`PRE`, `DCP`, `4CH`, `SCMS`), and `BINARY` / `MOTOROLA` / `WAVE` / `AIFF` (`AIFC` `NONE`/`sowt`) backing files (with explicit `MP3` rejection).
- Handles single-BIN, Redump/EAC split-BIN cross-file pregaps, mixed sector sizes within one file, Windows backslash/case-insensitive backing path lookup, and cross-platform positioned I/O (`CreateFileW` + `ReadFile` `OVERLAPPED` on Win32; `open` + `pread` on POSIX).
- Integrated into `hw/ide/core.c` and `hw/ide/atapi.c` (PIO/DMA 2048B & 2352B reads, `READ CD` / `READ CD MSF` with CD-DA DAE, `READ TOC` Format 0/1/2, `READ SUB-CHANNEL` Format 1/2/3, `READ HEADER`, `READ DISC INFORMATION`, `MODE SENSE 0x2A` CD-DA capability bits, audio-range rejection on `READ(10)/(12)`, and CD profile preservation for >74-minute BIN/CUE discs) while leaving plain ISO (`s->cue == NULL`) untouched.
- Wired live disc swapping and CLI startup (`ui/y2kbox-cdrom.h`, `ui/y2kbox-cdrom.c`, `ui/y2kbox-ui-cdrom.cpp`, `system/main.c`) with `.cue` pre-validation before QMP eject, `format=raw` for `.cue` in QMP and `-cdvd`, error propagation in `ide_cd_change_cb`/`ide_init_drive`, and `.iso`/`.cue` selection in the Dear ImGui CD-ROM dialog.
- **Deferred scope:** Analog CD-DA playback (`PLAY AUDIO` / `AudioBackend` routing) remains intentionally out of scope for T20; Windows XP `redbook.sys` digital audio extraction (DAE) via `READ CD` / `READ CD MSF` is supported.
- **Session 158 follow-up (`407833ca`, SafeDisc / disc-check compatibility):** Added raw 2352-byte data-sector integrity verification (Sync/Mode, ECMA-130 EDC CRC-32, RS-PC P/Q ECC parity) returning `MEDIUM_ERROR` (`03/11/05` L-EC or `03/11/06` CIRC) with failing LBA in `REQUEST SENSE` Information bytes, full MMC-3 `READ CD` (`0xBE`) / `READ CD MSF` (`0xB9`) field-flag combinations + C2 pointers (`294`/`296`B) + P-W/Q/R-W subchannels, `READ TRACK INFORMATION` (`0x52`), `cd_cur_lba` tracking for `READ SUB-CHANNEL`, BCD header MSF + synthesized EDC/ECC for cooked/pregap tracks, and `MODE SENSE` `action == 2` defaults + Page `0x2A` C2/R-W bits.
- **Session 158 follow-up 2 (`8ea6f43`, SafeDisc 2.8 MMC-3 / ATAPI compliance):** Fixed `MODE SENSE (6)/(10)` medium type (replacing hardcoded `0x70` no-disc with accurate `0x71`/`0x70`/`0x41`/`0x01`/`0x02`/`0x03`, adding pages `0x00`/`0x0D`/`0x3F` and `action == 1` changeable values), implemented `MODE SELECT (6)/(10)` (`0x15`/`0x55`) over PIO and DMA with persistent mode-page state, expanded `GET CONFIGURATION` (`0x46`) to support `RT = 0/1/2`, arbitrary `Starting Feature` (returning valid 8-byte header instead of `ILLEGAL_REQUEST` on unsupported features), and MMC-3 features `0x0000`–`0x0100` (including `0x001E` C2 flag), fixed `REQUEST SENSE` Valid bit (`0x80`) + sense clearing across `REQUEST SENSE`/`ide_atapi_cmd_ok`/DMA completion (preserving `UNIT_ATTENTION`), fixed `ide_atapi_cmd_read_dma_cb()` `ide_set_inactive()` ordering before `ide_atapi_io_error()` / `ide_bus_set_irq()`, fixed `READ DISC INFORMATION` (`0x51`) Lead-out MSF offset (`buf[20..23]`) and Disc Type (`buf[8]`), added `READ (6)` (`0x08`), `READ FORMAT CAPACITIES` (`0x23`), `SYNCHRONIZE CACHE` (`0x35`), `STOP PLAY/SCAN` (`0x4E`), and `READ BUFFER CAPACITY` (`0x5C`), and enriched `ide_atapi_cmd_error` / added `ide_atapi_cmd_unsupported` trace events.
- **Session 158 follow-up 3 (`12ee968`, SafeDisc 2.8 Track 1 pregap & DCR):** Analyzed owner's Windows XP ATAPI trace (`atapi.log`) from FIFA 2003 Disc 2 (SafeDisc `2.80.010`), which isolated the only two failing commands as Track 1 pregap probes at MSF `00:01:02` (signed LBA `-73`) via `READ CD MSF` (`0xB9`) and `READ (10)` (`0x28`), both rejected with `05/21/00` (`ASC_LOGICAL_BLOCK_OOR`). Added signed Track 1 pregap LBA `[-150, -1]` support across BIN/CUE reads (`READ(10)/(12)`, `READ CD`, `READ CD MSF`, `SEEK`, `READ HEADER`, `READ TRACK INFORMATION`, `READ SUB-CHANNEL`) synthesizing valid zeroed pregap sectors (Sync + BCD MSF + Mode + EDC/ECC + `INDEX 00` Q-subchannel), replaced the `s->lba == -1` non-read sentinel with `IDE_ATAPI_NO_LBA` (`INT32_MIN`) to avoid colliding with LBA `-1`, and honored Mode Page `0x01` `DCR` (bit 0) to bypass raw EDC/ECC validation when set.
- **Session 159 (PR #5 startup-media workflow):** Confirmed `FloppyImage` was already persisted by the existing floppy dialog and attached by `system/main.c`; the missing persistence was the CD-ROM path. Added `CDROMImage` preference storage and startup attachment for ISO/CUE media. Existing HDD preference/image handling is unchanged. The initial automatic CD-first boot behavior was superseded by Session 160's explicit Boot Priority setting.

**Owner-reported follow-up — CD/DVD mount reliability and host path access (P3 investigation):** The volume-error loop is provisionally considered resolved based on the owner's latest Windows XP testing (2026-12-20); the separate host image-picker path restriction remains open. These observations are separate from BIN/CUE parser completeness and T20a's SafeDisc reverse-engineering scope.

* **Windows XP CD/DVD volume-error loop — provisionally resolved (owner observation, 2026-12-20):** Builds containing the December 18, 19, and 20 changes appear to have improved the previously persistent `CDVD volume error` behavior. The owner now sees the prompt only when inserting video-CD disc images and attempting playback in Windows Media Player. After choosing **Retry** (or another available response), the prompt disappears, Windows Media Player proceeds to play the disc image, and the dialog no longer repeatedly reappears or traps the emulator. The owner suspects that Daemon Tools installed inside the XP guest may contribute to this remaining video-CD-specific prompt, but this is unconfirmed. Treat the general persistent volume-error loop as fixed for now based on this limited observation; the owner intends to retest more extensively. Do not claim a confirmed root cause or a comprehensive fix, and reopen this investigation if the persistent loop or emulator hang returns.
* **Host image-picker path restriction — implemented (Session 212, pending hosted CI & owner Windows multi-volume verification):** Root cause was that all four Dear ImGui file/folder browsers (CD/DVD, Floppy, HDD 1/2, and Host-Guest Transfer) relied solely on `std::filesystem::path::parent_path()` with no Windows drive switcher or editable path bar, trapping browsing on the install drive once `Up` reached its root (e.g. `D:\`), plus trailing-slash `SDL_GetBasePath()` double-`Up`, Host-Guest Transfer defaulting to relative `.`, unguarded `directory_iterator` on protected root folders, and ANSI `.string()` path conversion on Windows. Added shared `ui/y2kbox-ui-browser.{h,cpp}` providing Windows logical-drive quick buttons and virtual Drives view (`Up` from a drive root), an editable `Path:` bar (`Enter`/`Go`, accepting quoted paths, bare `C:`, and file paths), trailing-separator normalization, `skip_permission_denied` sorted listing, and UTF-8 Win32 path conversion across all four pickers. Persisted-path handling in `ui/y2kbox-preferences.c` keeps external/cross-volume paths absolute and internal paths relative.
* **Scope boundary:** Track the remaining host image-selection issue as an optical-media workflow defect associated with T20's CD/DVD integration. The volume-error observation does not establish a defect in BIN/CUE parsing, and neither issue is evidence about SafeDisc compatibility. T20a remains paused and should not be resumed or modified as part of this work unless independent copy-protection evidence warrants it.
* **DoD:** resolve and verify the host image-picker path restriction across multiple host volumes. Continue ordinary Windows XP mount/eject and video-CD playback smoke tests; if the persistent volume-error loop recurs, capture host-side ATAPI traces and guest-visible evidence and investigate the frontend/path handling, QMP media lifecycle, ATAPI/IDE emulation, and image backend without allowing a dialog to trap the user in a loop or require force-quitting the emulator.

## T20a (P2) Reverse-engineer CD copy-protection behavior (SafeDisc through 2.8) — 🟡 PAUSED
**Status:** PAUSED (owner decision after Session 167/168 XP differential testing; complex SafeDisc 2.8 `secdrv`/`~df394b.tmp` check remains unresolved at ATAPI layer while normal BIN/CUE games work under T20; Daemon Tools 3.47 remains the working in-guest workaround)

**Current disposition (2026-12-02): PAUSED.** No further speculative ATAPI tweaks are authorized while paused. All tested data/raw sector payloads, `B9/28 -73` (`05/21/00`), and Mode Page `0x2A` (34-byte MMC-2 32x) match the working reference drive (`E:` Daemon Tools 3.47 with protection options OFF), and the `~df394b.tmp` `0xc0000005` crash is resolved, yet FIFA Football 2003 Disc 2 still prompts *"Please Insert CD2"* on `D:` alone with no failing ATAPI command in `atapi.log`. Resuming T20a later should begin with in-guest inspection of `~df394b.tmp` / `secdrv.sys` / `drvmgt.dll` to identify the exact rejecting check rather than guessing ATAPI/timing parameters (see Session 168 in `WORKLOG.md`).

Investigate CD copy-protection compatibility at Y2KBox's emulated CDVD/ATAPI layer, initially targeting **SafeDisc up to and including 2.8**. SafeDisc 2.9 and newer protections are explicitly outside this initial scope because their behavior is more complex; do not imply this task covers them.

Users who prefer not to install Daemon Tools 3.47 inside Windows XP should be able to help improve Y2KBox's own optical-drive emulation by collecting reproducible evidence and passing it to a coding agent. The diagnostic workflow is documented in [T20A_CD_COPY_PROTECTION_DIAGNOSTICS.md](T20A_CD_COPY_PROTECTION_DIAGNOSTICS.md).

* Correlate the exact CUE/BIN layout and raw-sector structure with guest-visible SPTI/SCSI CDB results from Y2KBox and a known reference virtual drive (for example, Daemon Tools 3.47).
* Use the supplied `cdcmp.c` source and 32-bit `cdcmp.exe` diagnostic tool to compare command status, sense data, transfer lengths, response bytes, and raw-read checksums. Keep the same image mounted on both drives and record which drive letter is which.
* Correlate XP application faults (`drwtsn32.log`) and Y2KBox host-side CDVD-ATAPI command/sense traces with the exact failed launch and image.
* Treat anomalous raw sectors, EDC/ECC mismatches, and differences from the reference drive as evidence to investigate—not automatic proof of intentional weak sectors or a protection mechanism.
* Identify the smallest missing or incorrect ATAPI/MMC behavior supported by the captures, then propose a narrowly scoped emulation fix and regression test. Do not add game-specific executable patches, guest-memory scanning, or a generic protection bypass.
* **Scope:** SafeDisc 1.x/2.x through 2.8 is the initial investigation target. SecuROM or other protection families may be recorded as separate observations, but are not part of the initial implementation commitment. SafeDisc 2.9+ is deferred.
* **DoD:** a reproducible case has the image identity/layout, reference-vs-Y2KBox CDB differential, XP crash/failure evidence when applicable, and host ATAPI trace; the root cause is tied to a specific emulation behavior; a focused fix and regression test are reviewed; Windows/Linux build and CI pass; and owner XP runtime verification confirms the protected title's behavior. Daemon Tools 3.47 remains an optional in-guest workaround, not a prerequisite for contributing diagnostics.

## T20b (P3) Host-folder guest/host file transfer — 🟢 DONE
**Status:** DONE 2026-12-03 (implemented in PR #10; basic bidirectional file-copy workflow owner-tested)

Expose a user-selected host directory to Windows XP as a writable FAT-formatted **secondary hard disk volume** using QEMU's existing `vvfat` block driver. The intended workflow is ordinary file copying in XP Explorer in both directions: host folder → guest and guest → host. This is a disk-volume workflow, not an optical drive, network share, or VMware shared-folder feature.

* **Frontend and persistence:** Settings → System contains three mutually-exclusive Host-Guest Transfer mode checkboxes (**OFF**, **Read-only**, **Read-write**) and a separate directory selector that stays locked while **OFF** and unlocks when **Read-only** or **Read-write** is chosen. Selecting a mode does not automatically open the directory picker. The selected mode (`HostTransferMode` `0`/`1`/`2`, migrating legacy `HostTransferEnabled=true` to `Read-write`) and directory persist in `preferences.ini`. Changing the mode requires restarting Y2KBox; selecting a directory saves the path without showing the restart alert.
* **Startup lifecycle:** when enabled and the saved directory exists, Y2KBox attaches it at startup as a writable, partitioned FAT virtual hard disk. Windows XP uses its built-in FAT support; no custom guest driver or agent is required. There is no runtime hot-plug, mount, or eject. Disabling the option takes effect on the next launch.
* **Bidirectional transfer:** XP can access the host folder as a normal disk volume and copy files in both directions. Owner testing confirmed copying JPG files from XP to the host (visible immediately) and copying EXE files from XP to the host (visible after Y2KBox closed). The observed write-back timing is not uniform across file types/operations; do not promise that every guest-side change becomes visible immediately or only at shutdown.
* **Directory refresh:** this is **not live folder synchronization**. Host-side files added or changed after Y2KBox starts appear in XP on the next Y2KBox launch. Guest-side changes are written back by QEMU's virtual FAT disk and may become visible on the host at different times, including after Y2KBox closes.
* **Host-side access while running:** while Y2KBox is running with Host-Guest Transfer enabled, treat the exported directory as exclusively owned by the guest. Do not create, edit, rename, move, or delete files from the host until Y2KBox has shut down; QEMU may keep host files open and host-side changes can conflict with its in-memory FAT/directory state.
* **Missing directory:** if the saved directory no longer exists at startup, Y2KBox automatically disables the feature in `preferences.ini` rather than repeatedly attempting to mount it. Other QEMU startup failures must remain visible and must not be mistaken for a missing directory.
* **Backend:** use QEMU's `vvfat` directory-backed block driver in hard-disk mode (not `:floppy:`) attached via `virtio-blk-pci`: `file=fat:<dir>,format=raw,readonly=on` in **Read-only** mode (so VirtIO block advertises `VIRTIO_BLK_F_RO`) and `file=fat:rw:<dir>,format=raw` in **Read-write** mode. Keep the selected directory attached as a secondary disk; do not change the existing system HDD or optical/floppy workflows.
* **Safety and documented limitations:** QEMU documents writable `vvfat` as beta/testing functionality. Use ASCII filenames only; do not combine `:rw:` with `-snapshot`, and do not expect compatibility with VM snapshot/loadvm. Do not modify the exported host directory while the guest is accessing it.
* **Validation record:** owner testing confirmed XP disk access and bidirectional file copying, including the differing host-side visibility timing observed for JPG and EXE guest-to-host copies. Rename/delete propagation, broader metadata fidelity, large-file limits, and Linux-host behavior were not independently verified as part of this implementation; avoid claiming those behaviors have been comprehensively tested.
* **Out of scope:** runtime mount/eject or hot-plug, live folder synchronization, custom guest drivers, guest agents, network services, and a general-purpose shared-folder protocol.

## T21 (P2) Verify ReShade injection compatibility — 🟢 DONE
**Status:** DONE 2026-11-30 (owner-tested)

Investigate and verify that ReShade injection is compatible with Y2KBox's
Windows/SDL2 display path and the planned SDL2 + Dear ImGui frontend. Identify any
limitations or conflicts in the current host-window/display lifecycle and
implement only the compatibility work actually needed. This compatibility
investigation takes priority over integrating librashader.

* **Owner verification (2026-11-30, Windows):** ReShade injected successfully
  after renaming `ReShade.dll` to `d3d9.dll`, and a shader preset was applied
  successfully in Y2KBox. This verifies basic injection and preset operation
  with the current Windows SDL2 frontend.
* **Known limitation:** presets that geometrically manipulate the displayed
  image (for example, overlay/bezel or scaling/position transforms) can cause
  guest mouse-cursor misalignment. SDL2 receives host-window mouse coordinates
  and Y2KBox maps them to the guest display surface before sending QEMU input
  events to the emulated VMware VMMouse device. ReShade's post-processing
  transformation is not reflected in that input-coordinate mapping. The
  emulated VMMouse itself remains guest-side hardware; it is not implemented
  by SDL2.
* No ReShade-specific compatibility code was required for basic injection.
* **Session 213 follow-up (pending hosted CI & owner Windows XP verification):**
  Switched SDL2 to grab-only raw 1:1 relative mouse tracking over PS/2
  IntelliMouse and composited guest hardware cursors directly into the guest
  display viewport inside `sdl2_2d_present()` (removing host OS cursor warping
  and host-to-guest coordinate mapping). Under this model, ReShade presets that
  add bezels, curvature, or scaling transform the guest image and guest cursor
  together; remaining limitation is that users must ungrab (`Ctrl+Alt+G`) to
  interact with ReShade's own overlay UI (and non-default CLI absolute tablet
  devices are not recommended with geometric transforms).

## T22 (P3) Consider librashader integration — 🔴 TODO
**Status:** TODO (after T12)
After the SDL2 + Dear ImGui frontend is implemented, consider integrating librashader
as an optional shader/post-processing path. This is deliberately very low
priority; first establish ReShade injection compatibility (T21). Do not let
librashader integration delay the frontend or higher-priority compatibility
work. See HANDOFF.md section 9 for librashader and emulator integration
references.

## T23 (P3) Configurable RAM and vGPU memory presets — 🔴 TODO
**Status:** TODO (after T12)
After the SDL2 + Dear ImGui frontend is implemented, add simple user-facing memory
presets in the launcher. RAM candidates remain 512, 1024, and 2048 MB; the
current machine stays fixed at 2048 MB until that GUI work is implemented.

For Options -> vGPU, expose two distinct memory controls rather than one
ambiguous "VRAM" setting:

* **Framebuffer VRAM** (`vgamem_mb` / `SVGA_REG_VRAM_SIZE` / PCI BAR1):
  initial/default value **128 MiB**. Candidate choices: 16, 32, 64, and
  128 MiB. This controls the legacy framebuffer aperture and its PCI MMIO
  reservation; 128 MiB is the practical target for the project's 32-bit
  Windows XP guest configuration.
* **3D Surface Memory** (Y2KBox's SVGA3D surface-memory budget):
  initial/default value **512 MiB**. Candidate choices: 64, 128, 256, 512,
  and 768 MiB. This budget is distinct from the BAR1 framebuffer and backs
  SVGA3D surface/resource allocations.

The device reports the combined value through `SVGA_REG_MEMORY_SIZE`, which
is currently calculated as framebuffer VRAM plus the surface-memory budget.
Keep the combined value at or below **1024 MiB**; validate the pair rather
than allowing a GUI selection that exceeds this limit. With the current
128 MiB + 512 MiB defaults, `SVGA_REG_MEMORY_SIZE` is **640 MiB**. The
largest listed 3D Surface Memory preset (768 MiB) fits with the 128 MiB
framebuffer exactly at the 1024 MiB ceiling.

The 128 MiB framebuffer default is chosen to avoid reserving an unnecessarily
large BAR1 aperture for the 32-bit XP target. The precise XPDM driver's
mapping/clamping behavior should still be confirmed against the VMware Tools
12.01.08 guest driver and by checking the reported local framebuffer memory
and PCI BAR1 mapping in the XP guest; do not present the driver-specific
128 MiB behavior as a universal SVGA hardware limit.

The current device defaults are implemented separately from this future GUI
task. The GUI must expose the two pools accurately, retain the combined
1024 MiB limit, and explain that the 3D surface budget is not the same as
dxdiag's local framebuffer-memory figure.

## T24 (P1) Fixed-size SDL guest display window — 🟢 DONE
**Status:** DONE 2026-11-24 (Linux/Windows SDL CI and owner-run XP acceptance verified)
Make the SDL host window follow the VMVGA guest display surface rather than
allowing host-side window geometry to influence the guest.

* Windowed SDL windows remain decorated but are non-resizable; the titlebar
  maximize/resize affordance must be disabled by the non-resizable window style.
* Guest display-surface changes resize the window programmatically.
* Host `SDL_WINDOWEVENT_RESIZED` and `SDL_WINDOWEVENT_SIZE_CHANGED` events
  must not call `qemu_console_set_ui_info()` or change guest display geometry.
  If a host window manager changes the window dimensions anyway, restore the
  current guest surface dimensions.
* Fullscreen desktop dimensions are presentation-only and never feed back into
  the guest resolution. Keep `Ctrl+Alt+F` as the interactive fullscreen toggle.
* Do not alter mouse emulation or coordinate mapping to compensate for
  host-window resizing.
* **Owner verification (2026-11-24):** the owner confirms the complete
  acceptance set: Linux and Windows SDL CI pass, and XP guest-driven resolution
  changes, `Ctrl+Alt+F` fullscreen toggling, and mouse tracking all work.
  The Windows window is decorated and non-resizable, with the titlebar maximize
  control disabled.
* **Completion:** implementation and all stated acceptance checks are verified.
  No further T24 work is pending; change the implementation only if a new,
  reproducible defect is reported.
* **Session 213 follow-up (pending hosted CI & owner Windows XP verification):**
  Windowed mode now stacks the Dear ImGui top menu bar strictly above the fixed
  guest surface (`window_h = surf_h + bar_h`, guest output at `y >= bar_h`) so
  the menu bar never overlaps guest output, while fullscreen stays menu-bar-free
  (`top_inset = 0`) and `SDL_RenderSetLogicalSize()` is removed so fullscreen
  relative mouse deltas are never scaled/truncated. Grab-mode mouse input is
  strictly isolated from Dear ImGui and uses a decoupled 250 Hz (`4 ms`) poll
  timer with motion coalescing and `8 ms` (`~125 Hz`) active display/cursor
  refresh.

## T25 (P2) Investigate guest OpenGL support through VMware SVGA3D — 🟡 PAUSED
**Status:** PAUSED (low feasibility; awaiting independent reassessment)
Establish whether a guest-visible OpenGL path for Windows XP is feasible while preserving the existing VMware SVGA II / SVGA3D display driver, with **OpenGL 1.1 as the baseline and OpenGL 2.1 as the maximum target**. OpenGL is not currently implemented as a guest-facing API.

**Current disposition (2026-11-24): PAUSED — low feasibility; awaiting independent reassessment.** No implementation work is authorized. The next reviewer should independently challenge the assumptions and investigate alternative architectures, rather than simply continue the current standalone-DLL / GL4ES / ANGLE hypothesis. A guest-side application-local wrapper DLL is one unproven possibility, not an established solution or the presumed direction. Request a written architecture, XP compatibility, licensing, and feasibility assessment before proposing any prototype. Do not modify the guest, replace or patch the VMware display driver, change the host renderer, or begin a broad OpenGL implementation as part of this paused task. See the **Independent reassessment and pause** subsection below.

* **Owner-run XP diagnosis completed (2026-11-24):** COD1 was launched with `+set r_allowSoftwareGL 1`. It selected a generic software pixel format, created a WGL context, and made it current, but then exited with the missing-video-card-features fatal error. GLview independently reports Microsoft / GDI Generic / OpenGL 1.1.0, exposing only `GL_EXT_bgra`, `GL_EXT_paletted_texture`, and `GL_WIN_swap_hint`; its reported limits and extension-check details are recorded in the **Owner-run XP diagnosis** subsection below and WORKLOG.md Session 104. This establishes that XP is currently using Microsoft's generic software OpenGL implementation, not a VMware OpenGL ICD. COD1 now gets past PFD selection/context creation; its remaining failure is consistent with missing required GL functionality. Pixel-format tab details were not captured. Do not require the owner to install Visual Studio or compile `xp/tools/glprobe.c` in the guest; the GLview result already establishes the active renderer.
* **Audit the guest/host contract:** Mesa's SVGA Gallium driver is an OpenGL implementation that translates GL/Gallium state into SVGA3D commands; it does not send raw OpenGL calls through a separate OpenGL command FIFO. Initial VGPU9 comparison is encouraging: Mesa's legacy path reports GLSL feature level 1.20 (the GLSL version associated with OpenGL 2.1), requires SVGA hardware version WS8_B1 and vertex/pixel Shader Model 3.0, and uses the legacy SVGA3D command family. Y2KBox reports WS8_B1, VS/PS 3.0, and four render targets; its command table has handlers for the core legacy surface/context, render/texture state, shader, draw, clear, query, and presentation commands used by this path. This removes an obvious protocol-generation/shader-version blocker, but does not prove semantic completeness. Continue auditing exact state behavior and capability gaps; current candidates include legacy features such as line stipple and logic operations, which must not be advertised unless correctly implemented or emulated.
* **Standard XP ICD discovery constraint:** Windows XP's OpenGL runtime does not simply load an arbitrary ICD because a registry entry exists. The active display driver must advertise OpenGL through the OPENGL_GETINFO escape and identify the ICD; WINVBE documents this handshake for NT 3.5 through XP, and ReactOS's loader implementation corroborates the QUERYESCSUPPORT / ExtEscape(OPENGL_GETINFO) sequence. Therefore a conventional ICD cannot be added alongside VMware's driver unless that driver already supports the escape or is modified. The active GDI Generic result and VMware's documented XP software-OpenGL behavior provide no evidence of such support. Do not pursue a registry-only ICD installation or modify/replace the VMware display driver.
* **Unproven architecture leads (historical research, not an implementation plan):** A per-application standalone OpenGL DLL or app-local wrapper might bypass Windows XP's normal ICD discovery path. The id Tech 3 `r_glDriver` mechanism, GL4ES, and a historical ANGLE D3D9 backend were discussed as possible leads, but none has been demonstrated to work with COD1, Windows XP, or Y2KBox. Other architectures may be better. The detailed evidence, caveats, and references are in the **XP ICD discovery and architecture constraints** and **Independent reassessment and pause** subsections below.
* **QindieGL lead (researched 2026-11-24; not a change in task status):** [QindieGL](https://github.com/crystice-softworks/QindieGL) is an application-local OpenGL-to-Direct3D 9 wrapper and a concrete source-level reference for the standalone-DLL idea. In its current source, `wglGetExtensionsStringARB(HDC)` is implemented and registered, but `wglGetExtensionsStringEXT(void)` is neither implemented, registered, nor advertised. The owner's COD1 run with QindieGL logged an unknown-procedure warning for `wglGetExtensionsStringEXT` and then exited. Adding a registry extension flag did not change that result: a registry value cannot supply a missing exported WGL procedure. A historical DxWnd discussion reports that an experimental rebuild with a minimal EXT entry point allowed COD1 to start, but produced substantial graphical corruption (especially the skybox). This is evidence that the missing entry point can block startup, not evidence that a correct renderer is close. QindieGL's source is GPL-3.0; review license compatibility before copying or adapting any code into Y2KBox, whose license is GPL-2.0. No patch, build, guest test, or implementation is authorized by this research. See the **QindieGL application-local wrapper test** subsection below.
* **TitaniumGL lead (owner-run COD1 test, 2026-11-24; not a change in task status):** [TitaniumGL](https://titaniumgl.uni.hu/keret.cgi?/index.html) is another application-local OpenGL implementation/wrapper worth independent evaluation. With its Win32 `opengl32.dll` beside COD1, the game loaded the wrapper, selected pixel format 1, acquired a DC, created and made current a GL context, and logged `GLVERSION 1.4` plus `GL RENDERER VMware SVGA II/119MB VRAM`. It listed numerous `GL_EXT`, `GL_ARB`, `WGL_ARB`, `WGL_EXT`, `GL_OES`, and `GL_SGIS` extensions; the full list was not captured. The log also reported `0 PFDs found`, `MCD acceleration found`, and successful loading/calling of `system32\\opengl32.dll`, then reached `RE_SHUTDOWN (1)` after COD1 rejected the graphics card with the same missing-features message. The owner observed the same broad result in TitaniumGL's hardware-accelerated and software-renderer modes. These observations establish wrapper loading and context creation, not correct implementation of every advertised extension, successful gameplay, or a functioning accelerated D3D9 path. The `0 PFDs found` line merits investigation but is not yet proven causal because context creation subsequently succeeded. The precise XP requirements, release provenance, source availability, and license have not yet been independently verified. See the **TitaniumGL application-local test** subsection below.
* **Disposition:** T25 remains paused. No prototype, guest modification, driver replacement, source change, build, or guest test is currently authorized. Resume only after an independent reviewer provides a fresh feasibility assessment and the owner approves a concrete next step.



### Detailed investigation record

#### Owner-run XP diagnosis (GLview and WGL/pixel-format probe)

**Initial COD1 / GLview diagnosis (owner-run, 2026-11-24):**

The owner tested COD1 with `+set r_allowSoftwareGL 1` and inspected the guest with GLview's OpenGL and Extensions tabs. The active implementation is **Microsoft / GDI Generic / OpenGL 1.1.0**. It exposes only three extensions: `GL_EXT_bgra`, `GL_EXT_paletted_texture`, and `GL_WIN_swap_hint`. This is Microsoft's generic software OpenGL implementation, not a VMware OpenGL ICD and not evidence that guest OpenGL calls are reaching Y2KBox's accelerated SVGA3D path.

COD1's software-allowed path successfully selected a generic pixel format, created a WGL context, and made it current, then shut down with its missing-video-card-features fatal error. The failure is therefore past pixel-format selection and WGL context creation; the exposed GL implementation lacks functionality COD1 requires. This does not identify a defect in the host SVGA3D renderer because the guest is not currently exposing an accelerated OpenGL implementation.

**GLview-reported details** (owner transcription; pixel-format tab was not captured):

- Extension-check groups: OpenGL 1.1 group 0/2 (`GL_EXT_vertex_array`, `GL_EXT_texture_object`; transcribed as `GL_EX_texture_object` by the owner); 1.2 group 1/11 (only `GL_EXT_bgra` supported; unsupported: `GL_EXT_texture3d`, `GL_EXT_packed_pixels`, `GL_EXT_rescale_normal`, `GL_EXT_separate_specular_color`, `GL_EXT_texture_edge_clamp`, `GL_SGIS_texture_lod`, `GL_EXT_draw_range_elements`, `GL_EXT_blend_color`, `GL_EXT_blend_subtract`, `GL_EXT_blend_minmax`); 1.4 group 1/15 (only `GL_WIN_swap_hint` supported); 1.3, 1.5, 2.0, and 2.1 groups all 0 supported. These are the viewer's extension checks, not a formal conformance certification.
- Limits: maximum viewport 16384x16384; maximum texture size 1024x1024; auxiliary buffers 0; sub-pixel bits 3; attribute stack 16; model-view stack 32; name stack 128; projection and texture stacks 10 each; six clip planes; eight light sources; display-list nesting 64; pixel-map table 65536; evaluator order 30.
- Line width and point size ranges are both 0.5–10.0 with 0.125 granularity. Texture environment modes: `GL_EYE_LINEAR`, `GL_SPHERE_MAP`; texture-environment combine modes: `GL_MODULATE`, `GL_DECAL`, `GL_BLEND`, `GL_REPLACE`.

**Follow-up WGL/pixel-format probe (owner-run, 2026-12-21):**

The owner supplied the complete output from the prebuilt `xp/tools/glprobe.exe`. This test was run **after Y2KBox Guest Tools had been installed in the Windows XP guest and after selecting NVIDIA GeForce 6800 GT (10DE:0045) as the GPU Compatibility Identity**. The selection changes the guest-visible compatibility identity; it does not replace the VMware SVGA II virtual display/driver stack or emulate a physical GeForce card.

Key findings from `glprobe.txt`:

- Windows reported **36 pixel formats**, and every enumerated format carried `PFD_GENERIC_FORMAT`. The probe found no non-generic pixel format.
- Reproducing id Tech 3 / COD1's `GLW_ChoosePFD` selection logic with generic software OpenGL disallowed produced **no eligible pixel format**. With generic software OpenGL allowed, the logic selected **PFD 3**.
- The separate Windows `ChoosePixelFormat` call also selected **PFD 3**. This is not evidence of hardware acceleration; PFD 3 is a generic software format.
- The successful WGL context checks reported **Microsoft Corporation / GDI Generic / OpenGL 1.1.0**. The probe recorded successful context creation for tested formats, while formats 13–36 failed at `SetPixelFormat` on their fresh hidden test windows/DCs; do not interpret the context-test count as 36 usable formats.
- The result is consistent with the earlier GLview observation: the tested guest exposes Microsoft's generic software OpenGL implementation, not an active accelerated VMware OpenGL ICD. It does not show that COD1's required OpenGL functionality is available through SVGA3D.

This is a useful controlled observation because it was taken with Guest Tools installed and the GeForce 6800 GT compatibility identity selected. It **does not** establish that the identity selection caused the generic result, nor does it prove that every possible VMware ICD or application-local OpenGL route is impossible. Keep the distinction between guest-visible GPU identity, the active VMware SVGA II driver stack, and the actual WGL/OpenGL implementation.

**Diagnostic guidance:** investigate the XP VMware Tools/SVGA driver stack and the documented ICD discovery behavior rather than asking the owner to reinstall VMware Tools, hunt for `vm3dgl.dll`, or repeat GLview without contradictory evidence. Do not require the owner to install Visual Studio or compile the optional `xp/tools/glprobe.c` utility in the guest. GPU Caps Viewer is optional corroboration. A Mesa Windows software renderer, if tried, must remain app-local and be treated as a software fallback, not as proof of SVGA3D acceleration.

#### VMware's documented XP OpenGL limitation and software fallback research (2026-11-24)

The owner's GLview result is consistent with VMware's documented product behavior, not evidence of an incomplete VMware Tools installation:

- VMware Workstation Player 15 User's Manual, **Using Accelerated 3D Graphics**, states that DirectX 9 accelerated graphics apply to Windows XP, Vista, and 7 guests, while **OpenGL applications run in software-emulation mode**: https://sw5-prod-media-files.s3.eu-central-1.amazonaws.com/media/pdf/3d/31/4a/workstation-player-15-windows-user-guide.pdf
- VMware Workstation 6 User's Manual documents the same limitation for its experimental 3D support for Windows 2000/XP guests: OpenGL applications run in software emulation mode: https://ist.mit.edu/sites/default/files/migration/products/vmware/ws6-manual.pdf
- Broadcom's legacy-guest support article confirms VMware Tools 10.0.12 is the final Tools release supporting Windows 2000, XP, and Server 2003: https://knowledge.broadcom.com/external/article/316388

Taken together with the owner's Microsoft / GDI Generic / OpenGL 1.1.0 report, this strongly indicates the expected XP OpenGL path is Microsoft's generic software implementation, not a missing VMware ICD. The Workstation Player manual is product-level evidence; it does not document every internal detail of the exact VMware Tools 10.0.12 package. Nonetheless, **do not ask the owner to reinstall VMware Tools, hunt for `vm3dgl.dll`, or repeat GLview absent new contradictory evidence.** The supported XP configuration provides DirectX 9 acceleration but not accelerated VMware OpenGL.

**Potential software-only diagnostic:** [WINVBE](https://github.com/ages2001/WINVBE) v1.3 documents Windows XP support and an OpenGL 2.1 / GLSL 1.20 ICD (`WVBGL32.DLL`) built around Mesa 7.8.2. Its README says the ICD replaces the GDI Generic 1.1 implementation and supports programs that require multitexturing or shaders. However, WINVBE is a complete alternate VBE display-driver stack, not an app-local ICD DLL that can simply be dropped into the VMware driver installation. Its documented NT install replaces the active display driver; its known limitations explicitly say Direct3D and OpenGL run on the CPU and that there is no hardware 2D/3D acceleration. It could be evaluated only in a disposable VM snapshot as a software-OpenGL compatibility experiment; it is not a solution for Y2KBox's SVGA3D acceleration goal and may displace the existing VMware D3D9 path. WINVBE's overall license is GPL-3.0, while its embedded Mesa 7.8.2 code is MIT; do not reuse WINVBE code in this GPL-2.0-only project without a separate licensing review.

**Updated architectural conclusion:** the host SVGA3D implementation cannot make OpenGL appear inside XP by itself. A Windows XP-compatible guest-side OpenGL ICD is required to translate WGL/OpenGL calls into the SVGA3D protocol. Mesa's current `vmwgfx`/Gallium SVGA driver is Linux-specific and remains a reference for command translation and semantics, not a drop-in XP ICD. T25 should focus on the feasibility and scope of that guest ICD plus the host SVGA3D state/command coverage it requires.

#### Windows XP ICD discovery constraint and non-replacing D3D9 route (2026-11-24)

The earlier proposal of a conventional XP OpenGL ICD that can simply be registered alongside the VMware display driver was too optimistic. Windows XP's ICD discovery path requires cooperation from the active display driver:

- WINVBE's maintainer documents that Windows NT 3.5 through XP's OPENGL32 runtime asks the active display driver for an ICD through the OPENGL_GETINFO escape. The driver identifies itself, and the INF registers the ICD DLL under OpenGLDrivers. The README also distinguishes the later pixel-format model: Windows 2000 and later ask the ICD for pixel formats. See https://github.com/ages2001/WINVBE (sections "OpenGL ICD" and "Windows NT").
- ReactOS's OpenGL loader provides corroborating implementation detail: it first asks GDI whether the driver supports OPENGL_GETINFO via QUERYESCSUPPORT, then queries the driver for the ICD name/version using ExtEscape before it reads the OpenGLDrivers registry entry and loads the DLL: https://github.com/reactos/reactos/blob/master/dll/opengl/opengl32/icdload.c. ReactOS is corroboration, not a substitute for Microsoft's XP source.
- Therefore adding an ICD registry key or DLL alone is not enough on XP. A standard ICD can coexist with the VMware display driver only if that driver already implements and advertises the required escape. The owner's current GDI Generic result and VMware's documented XP software-emulation behavior show no active VMware ICD. No evidence currently establishes that VMware Tools 10.0.12's XP display driver supports OPENGL_GETINFO. Do not assume a registry-only installation can activate a third-party ICD, and do not modify or replace the VMware display driver to force this route.

**Owner-observed VMware OpenGL driver installation details (Windows XP guest):**

- Installing the VMware SVGA II guest display driver places `vmwogl32.dll` in `%SystemRoot%\\System32`.
- The registry path `HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\OpenGLDrivers` contains a subkey named `vmx_fb`; its `Dll` value is a `REG_SZ` pointing to `vmwogl32` (the installed `vmwogl32.dll`).
- The observed `vmwogl32.dll` file version is `2.6.3.0`, and its file description is `VMware SVGA II OpenGL Driver`.

This is concrete evidence that the VMware XP guest-driver package includes and registers an OpenGL driver DLL. It does **not**, by itself, establish that the VMware display driver successfully advertises or services the XP `OPENGL_GETINFO` escape, that Windows XP's OpenGL loader selects this DLL for applications, or that the driver provides accelerated OpenGL in Y2KBox. Those runtime/driver-interface questions remain separate and require direct validation. Preserve the distinction between an installed/registered DLL and a proven working OpenGL ICD path.

**The only plausible route that preserves the VMware display driver is an application-loaded OpenGL implementation rather than a conventional system ICD:**

- Mesa's Windows llvmpipe documentation describes placing a replacement opengl32.dll and its WGL/Gallium DLL beside an application. This demonstrates an app-local deployment pattern that bypasses the normal system ICD selection, but the documented llvmpipe renderer is CPU software only: https://docs.mesa3d.org/drivers/llvmpipe.html. This is not proof that the same deployment works unchanged on XP; XP DLL loading and redirection still need verification.
- The original Quake III Windows renderer accepts a separately loaded OpenGL DLL through its r_glDriver setting. It classifies a DLL whose name does not contain "opengl32" as a standalone driver, and its standalone path uses the driver's qwglSwapBuffers entry point rather than GDI's SwapBuffers: https://github.com/id-Software/Quake-III-Arena/blob/master/code/win32/win_glimp.c. COD1 is id Tech 3-derived, but its exact executable/renderer fork must be checked before relying on the same cvar, loader, and swap behavior. This is a promising COD1-specific way to load a custom DLL without replacing the Windows display driver; it is not a generic solution for every game.
- A custom standalone DLL could use the existing Direct3D 9 runtime as its transport. Microsoft documents that Direct3D 9 operates on the Windows XP display driver model (XPDM): https://learn.microsoft.com/en-us/windows/win32/direct3d9/xpdm-vs-wddm. VMware Workstation Player 15 documents accelerated DirectX 9 for XP guests while OpenGL applications run in software emulation mode: https://sw5-prod-media-files.s3.eu-central-1.amazonaws.com/media/pdf/3d/31/4a/workstation-player-15-windows-user-guide.pdf. Thus a GL-to-D3D9 layer could potentially reuse the existing VMware D3D9 guest driver and Y2KBox's existing SVGA3D D3D9 path, avoiding a second raw SVGA command-submission mechanism.
- Candidate front end: GL4ES translates much of desktop OpenGL 1.5 / 2.1 to GLES 1.1 / 2.0 and its project history records Windows platform support, but it is not a ready-made WGL standalone driver: https://github.com/ptitSeb/gl4es and https://github.com/ptitSeb/gl4es/blob/master/CHANGELOG.md. Candidate GLES2 backend: historical ANGLE releases provided a Direct3D 9 renderer, but ANGLE's D3D9 backend has since been removed (2026 removal: https://chromium.googlesource.com/angle/angle/%2B/c1f9769be2c257fb0edcd7f735d6dd9be6d01d99), and Qt's Windows guidance warns that ANGLE is not fully reliable on Windows XP: https://wiki.qt.io/Qt_5_on_Windows_ANGLE_and_OpenGL. The GL4ES + old ANGLE combination is therefore an investigation lead, not a known-good or drop-in stack. WGL lifecycle, pixel-format behavior, window integration, extension coverage, XP toolchain compatibility, and licensing/version pinning remain to be verified.

**Decision gate:** do not begin a full ICD or renderer implementation. First prove only that COD1 can load a separate standalone DLL and that this DLL can create and present a Direct3D 9 HAL device through the existing VMware XP driver. If either fails, stop. If both pass, build the smallest GL/WGL compatibility slice needed to test COD1's reported requirements before considering broader OpenGL 1.1–2.1 coverage. No VMware driver replacement, WINVBE installation, guest modification, emulator source change, build, or guest test was performed in this investigation.

#### Independent reassessment and pause (2026-11-24)

The current OpenGL investigation has reached a low-confidence feasibility point. **T25 is paused; no implementation work is authorized.** The goal remains OpenGL 1.1 baseline / OpenGL 2.1 maximum while preserving the existing VMware XP display-driver and D3D9 path, but the available research does not establish a viable accelerated OpenGL architecture.

The standalone-DLL route is only one possible lead. It must not be treated as the answer, the only possible architecture, or an instruction for the next contributor to continue that specific design. A guest-side application-local wrapper DLL could potentially bypass the conventional XP ICD discovery path, but neither its compatibility with COD1's exact renderer nor an accelerated D3D9-backed implementation has been demonstrated. GL4ES plus historical ANGLE D3D9 is likewise speculative. A future reviewer may reject these ideas entirely and propose a better route.

**Request for the next independent reviewer:**

- Reassess the problem from first principles. Verify the XP graphics-driver and WGL constraints, the exact COD1 renderer behavior where relevant, and the existing VMware D3D9 acceleration path.
- Explore alternative architectures, including but not limited to application-local wrappers, translation layers, and other guest-side approaches that preserve the VMware display driver. Do not assume the current candidates are exhaustive.
- Separate proven facts, product/documentation constraints, unverified hypotheses, and practical unknowns. Evaluate Windows XP compatibility, required APIs/toolchains, application coverage, performance prospects, maintenance burden, and licensing.
- Deliver a concise architecture proposal with evidence, feasibility/risk assessment, and the smallest decisive validation experiment. Explain why rejected alternatives fail.
- Do not write implementation code, modify the guest, install or replace display drivers, change the host renderer, or run builds/tests as part of the reassessment unless the owner separately authorizes a specific experiment.

The owner asked for a fresh independent assessment, not an automatic handoff to a named agent. No other agent has been assigned by this update. The project documentation should make it easy for a future contributor or model to take up the question without inheriting the current hypothesis as a requirement.

#### QindieGL application-local wrapper lead and COD1 result (2026-11-24)

[QindieGL](https://github.com/crystice-softworks/QindieGL) is an application-local OpenGL wrapper that translates to Microsoft Direct3D 9.0c. Its source is a useful concrete reference for the standalone `opengl32.dll` architecture, but it is an older, limited OpenGL implementation (up to OpenGL 1.4) and is not established as a supported COD1 configuration. Its repository is GPL-3.0; do not copy or adapt its code into Y2KBox without an explicit license-compatibility review, because Y2KBox is GPL-2.0.

**Owner-run COD1 test in Y2KBox (2026-11-24):** the owner imported QindieGL's registry settings, placed its Win32 `opengl32.dll` beside the COD1 executable, and tried both safe-mode and normal launch shortcuts. Both silently exited to the desktop. The QindieGL log showed Direct3D initialization, adapter-mode and format enumeration, accepted depth/texture formats, and then:

```text
wglCreatecontext: creating pure device with hardware vertex processing
WARNING: wglGetProcaAddress: queried unknown proc 'wglGetExtensionsStringExT' (stub = 0xBAD00001)
```

The log's procedure-name spelling/capitalization may itself be a formatting artifact; the relevant WGL procedure is `wglGetExtensionsStringEXT`. Do not overstate this log as proof that a D3D9 device was successfully created or that a frame was presented. It shows the wrapper reached context-creation setup and then returned a stub for an unrecognized WGL procedure.

**Source-level cause:** QindieGL's `code/d3d_extension.cpp` implements `wglGetExtensionsStringARB(HDC)` and registers that ARB entry point in its `glext_EntryPoints` table. It does not implement or register `wglGetExtensionsStringEXT(void)`, and its generated WGL extension strings advertise `WGL_ARB_extensions_string` and `WGL_EXT_swap_control`, but not `WGL_EXT_extensions_string`. Its `wglGetProcAddress` wrapper logs unknown names and returns a synthetic stub. The owner's addition of a `WGL_EXT_extensions_string` registry flag did not alter the warning or launch result. A registry value cannot create a missing function implementation or entry-point mapping.

**Historical COD1 experiment:** a [DxWnd discussion](https://sourceforge.net/p/dxwnd/discussion/general/thread/307b85b604/) records the same missing-`wglGetExtensionsStringEXT` warning. A participant produced an experimental QindieGL rebuild with a minimal EXT entry point; the tester reported that COD1 then started, but in-game graphics were substantially corrupted, especially the skybox. Treat this only as evidence that the missing entry point can block startup. It is not a validated fix, and getting past startup did not produce correct rendering.

**Research implications and limits:**

- Inspect the historical experimental patch and compare its implementation with the EXT function's semantics before considering any change. The EXT function has no HDC parameter and is not automatically interchangeable with the ARB function's HDC-taking signature; context/DC handling and extension advertisement need deliberate review.
- The next useful research step, if T25 is later reopened, is to inspect the historical patch and QindieGL's current lifecycle/extension handling, then determine whether a narrowly scoped isolated experiment is justified. Do not assume the minimal stub is sufficient or that it addresses the reported rendering corruption.
- Keep startup, context creation, successful D3D9 device creation, frame presentation, and correct in-game rendering as separate validation gates.
- This discovery does not change T25's PAUSED status or authorize a patch, build, guest modification, or test. It is a concrete lead for the independent reassessment, not a reason to resume implementation automatically.

#### TitaniumGL application-local OpenGL test and COD1 result (2026-11-24)

[TitaniumGL project page](https://titaniumgl.uni.hu/keret.cgi?/index.html) describes an OpenGL implementation/wrapper that uses Direct3D 9 on Windows. The owner tested its Win32 `opengl32.dll` as an application-local DLL beside Call of Duty 1 (COD1) in the Windows XP guest.

**Owner-observed COD1 log and behavior (2026-11-24):**

```text
pixelformat 1 selected
getting DC: succeeded
creating GL context: succeeded
making context: succeeded
0 PFDs found
MCD acceleration found
calling library system32\opengl32.dll succeeded

GLVERSION 1.4
GL RENDERER VMware SVGA II/119MB VRAM
[large GL_EXT / GL_ARB / WGL_ARB / WGL_EXT / GL_OES / GL_SGIS extension list]
...
RE_SHUTDOWN (1)
```

The owner reports that COD1 still displayed its missing-video-card-features error after the extension list and shut down the renderer. The complete extension list and exact per-extension capability values were not saved. The owner also tested TitaniumGL's software-renderer mode and observed the same broad result as with hardware acceleration; changing that mode did not get COD1 past its graphics-card rejection.

**What this establishes, and what it does not:**

- The application-local DLL is being loaded by COD1, and the game successfully acquired a DC, created a GL context, and made it current.
- COD1 saw OpenGL 1.4 and a renderer string identifying VMware SVGA II with 119 MB VRAM, along with a much larger advertised extension set than the native XP GDI Generic OpenGL 1.1 path.
- The log's `0 PFDs found` line is notable, but it is not yet established as the cause of failure: the same log subsequently reports successful context creation and making the context current. Do not infer what TitaniumGL means by this counter without source or additional diagnostics.
- Advertised extensions do not prove that every associated function is implemented correctly or that all limits/formats satisfy COD1's checks. Context creation is not equivalent to successful renderer initialization, frame presentation, or correct in-game rendering.
- The owner reports the same COD1 rejection in both TitaniumGL hardware and software rendering modes. This weakens the hypothesis that the failure is caused solely by the selected rendering mode, but does not identify the failing capability check.
- The log line about calling `system32\opengl32.dll` succeeded is recorded as reported; its exact loader/forwarding semantics have not been established.

**Research limits and next steps if T25 is reopened:**

- Obtain the exact TitaniumGL build/version and inspect its XP requirements, source availability, provenance, and license before considering further use. The project page and the owner's successful DLL/context test do not by themselves establish that every current release supports XP.
- Capture the complete TitaniumGL log and COD1's exact fatal/console output, especially the capability checks immediately preceding `RE_SHUTDOWN (1)`. The owner was tired and did not capture the full extension list; do not ask for it again unless a later test makes it necessary.
- Investigate the `0 PFDs found` message and COD1's actual feature-check logic rather than guessing from the advertised extension names. Compare required extensions, function pointers, texture limits/formats, and other queried capabilities against what TitaniumGL really implements.
- Keep TitaniumGL and QindieGL as separate experimental leads. QindieGL's missing `wglGetExtensionsStringEXT` and historical startup-with-corruption report do not explain TitaniumGL's different observed failure.
- This test does not change T25's PAUSED status and does not authorize a prototype, guest modification, driver replacement, source change, build, or additional test. It is evidence for the independent reassessment only.
## T26 (P1) Full-mode D3D9 resource and geometry diagnostics — 🟡 IN PROGRESS
**Status:** IN PROGRESS 2026-11-25
Extend T19's opt-in full capture using the 2026-11-24 NFS Underground 2 capture findings and the Joint Operations canopy investigation. Keep `off` and `simple` behavior and overhead unchanged.

* Trace dynamic D3D9 vertex/index-buffer uploads with guest surface ID, byte range, requested/deferred range, actual D3D9 lock flags/mode, flush reason, and the exact reason for DISCARD/NOOVERWRITE/flags=0 selection. Distinguish guest upload events from native flushes; correlate both without changing allocator decisions.
* Trace guest-backed texture/image updates with SID, face, mip/subresource, format, box/rectangle, row/plane layout and transferred byte count. Include success/failure/backend and avoid dumping pixel contents.
* Add compact draw summaries with context, target, viewport/scissor, shaders, vertex declarations/streams, index binding and primitive counts. Decode raw vertex-input position bounds and TEXCOORD0 UV ranges from the authoritative CPU shadow for supported formats; otherwise emit an explicit unavailable/unsupported reason. Do not call object/clip-space vertex values screen-space bounds. No GPU readback or forced synchronization for diagnostics.
* Add capture-local render-cycle/resource-event correlation IDs linking FIFO command sequence, update/flush, draw, target/copy and readback/presentation events. Preserve event ordering and identify missing links rather than guessing.
* Add guest-PRESENT frame boundaries and attach the capture-local frame ID to a per-draw effective-state snapshot. Keep the FIFO/event sequence separate from the frame ID; explicitly identify guest command boundaries rather than claiming host-vblank/presentation frame identity.
* Snapshot all active legacy D3D9 context state at each validated draw: render-target SIDs with live dimensions/format, viewport/scissor, shader bindings, valid texture/sampler states, bound texture SIDs with live dimensions/format/mip count, and valid render states. This is guest context state, not proof that native host state application succeeded.
* Reuse the existing optional libpng/Pixman support only when `CONFIG_PNG` and `CONFIG_PIXMAN` are enabled: save exactly one PNG from the CPU-side guest `DisplaySurface` after Full capture stops, copying it to RGB before encoding. Do not call `SDL_RenderReadPixels`/`glReadPixels` or force GPU readback; skip active direct GPU scanout. If those existing features are unavailable, log that the snapshot is unavailable; append `pixel_snapshot_result=saved`, `not-saved`, or `unavailable` to the capture log after stopping. Add no new image dependency.
* All high-volume records are gated strictly by `-y2kboxdebugmode on` plus an active Ctrl+Alt+L capture. Simple mode remains compact; diagnostics must not alter rendering, synchronization, upload policy, or GPU scheduling.
* Update diagnostic documentation, TASKS/HANDOFF/WORKLOG/WORKLOAD_ACTIVE_SESSION as appropriate. Static source review is required. ChatGPT is not authorized to run QEMU configure/build/make/ninja or benchmarks; owner-run Windows XP full capture and Linux/Windows CI remain acceptance checks.
* DoD: full-mode capture provides sufficient per-resource and per-draw evidence to distinguish the recurring surface-29 mesh and surface-35 quad sequence, identify texture updates for surfaces 404 and 410–446, and correlate them with presentation/readback. Do not label any resource as the minimap without visual/geometry evidence.
* **Implementation progress (2026-11-24):** Full mode now records each deferred guest buffer range and merged range (`VMVGA-D3D9-BUFFER-DEFER`), plus native full-buffer and range-upload lock mode/flags/reason, byte ranges, capacity and flush cause (`VMVGA-D3D9-BUFFER-UPLOAD`). Guest-backed image/buffer updates emit subresource, box, row/plane layout, byte count and backend after the guest MOB data has reached the CPU shadow (`VMVGA-RESOURCE-UPDATE`). Each D3D9 draw range emits a compact FIFO-sequenced target/viewport/primitive/index/stream summary (`VMVGA-D3D9-GEOMETRY`). Full-only `VMVGA-RENDER-CORRELATION` records connect readback submit/ready/retire events to the last observed FIFO sequence; asynchronous readback polling may make that sequence a nearby correlation hint rather than the originating command.
* **Implementation update (Session 133):** `VMVGA-D3D9-GEOMETRY` now decodes raw vertex-input position bounds and TEXCOORD0 UV bounds from the CPU shadow for indexed and non-indexed draws. The initial supported declaration formats are FLOAT1–FLOAT4, covering the observed NFSU2 position FLOAT3 and UV FLOAT2 layout. Index width, effective base-vertex addressing, stream stride/offset, CPU-shadow bounds, finite values, instancing and a 65,536-vertex cap are validated. Unsupported cases emit an explicit `bounds_reason`; no GPU readback, forced synchronization, or rendering changes are introduced. These are raw vertex-input values, not screen-space bounds.
* **Implementation update (Session 134):** Full-mode captures now emit `VMVGA-FRAME` at each guest `SVGA_3D_CMD_PRESENT` command, incrementing a capture-local frame ID. `VMVGA-D3D9-STATE-SNAPSHOT` records the effective guest context once per validated draw, including render targets, viewport/scissor, bound shaders, all valid texture/sampler and render states, plus bound texture SID and live dimensions/format/mip count. Each snapshot carries both `frame` and `seq`; the frame is explicitly a guest-PRESENT boundary, not a host SDL/vblank frame. The SDL title now correctly advertises the existing two-second Full-mode limit. A single optional CPU-display-surface PNG was added in Session 135 by reusing the existing libpng/Pixman build features; no new image dependency was introduced.
* **Implementation update (Session 135):** Full mode now saves one PNG beside the log at capture stop when `CONFIG_PNG` and `CONFIG_PIXMAN` are available. It copies the CPU-side guest display surface to RGB and encodes with the already-existing optional libpng dependency; it avoids SDL/OpenGL readback and skips active direct GPU scanout. Builds without the existing features record that the snapshot is unavailable. No new dependency was added.
 * **ChatGPT continuation (2026-11-25, Joint Operations canopy investigation):** implemented targeted Full-mode-only diagnostics for texgen draws: WORLD/VIEW/TEXTURE0 matrices, active material and enabled light state, and bounded CPU-shadow cube-face metadata/checksums for bound cube maps. Keep this observational, capture-gated, and correlated to frame/seq/context/SID; do not change render-state translation or upload/scheduling. Compare against the reported draw seq 60582 / texture SID 25 evidence; do not assume it is the canopy until owner-visible capture confirms.
 * **Implementation update (2026-11-25, Joint Operations):** added Full-mode-only texgen matrix, material/light and bounded cube-map CPU-shadow checksum records. The path is guarded by active Full capture and only runs for transformed/generated texture coordinates. No rendering behavior changed. Next: owner Full capture of Joint Operations to correlate the reported seq 60582 / SID 25 with visible canopy state; validate records and Linux/Windows CI. Static review only so far.
* **Retired experiment (Session 138, Joint Operations):** the opt-in `Y2KBOX_ENVMAP_FIX=1` VIEW-matrix substitution was removed after Session 141 confirmed the actual cube-map render-target compatibility fix. Do not reintroduce the substitution; the guest's texture transforms continue to pass through unchanged. Regression context: `89c97603` (2026-11-22) began honouring texgen/transform flags; older builds ignored them.
* **Implementation update (Session 139, Joint Operations):** cube SID 25 shows five black CPU-shadow faces + one lavender -Y face; real hardware/older builds show a uniform tint, so face content is likely lost or never reaches the shadow. Added Full-mode `VMVGA-CUBEMAP-HOST` (GPU readback of each face into a scratch image, max two per capture). Next: owner capture, compare HOST vs SHADOW. The experimental `Y2KBOX_ENVMAP_FIX` substitution was retired after Session 141 identified the cube-map resource compatibility defect.
* **Owner confirmation (Session 141, Joint Operations):** the canopy/reflection issue is fixed. The relevant fix is Session 141 commit `a6fbfab` (cube-map render-target compatibility), not the experimental `Y2KBOX_ENVMAP_FIX` matrix override. Cube-map faces were being evicted/recreated during clear/render-target binding and re-uploaded from stale CPU-shadow data, losing GPU-rendered face contents. Keep T26's remaining diagnostic/CI acceptance work separate; this closes the Joint Operations visual bug.
* **Completed subtask — T27 (P1), NFS Underground 2 2D minimap flickering — DONE 2026-11-25 (fix commit `053f0644`; owner-tested; details in WORKLOG Session 140):**
  * **Evidence and root cause:** Pixel comparison of `logs/captures/y2kbox-log-20261125-001003-nfsu2.png` and `logs/captures/y2kbox-log-20261125-135526.png`, correlated with `logs/captures/y2kbox-log-20261125-135526.log.gz`, showed every pixel in minimap rectangle `[28..289, 160..421]` scaling by `0.72` over near-black `(2,2,2)` on alternate frames. Across 29 frames, XP XDDM alternated `BIND_GB_SCREENTARGET` between `sid=1` (`640x480`, `SVGA3D_X8R8G8B8`, 14 frames) and `sid=2` (`640x480`, `SVGA3D_A8R8G8B8`, 15 frames). The minimap background (`tex=484`) left `DstA ≈ 0.72`; the minimap (`tex=486`) was composited using `DESTALPHA`/`INVDESTALPHA`. The host D3D9/DXVK backend mapped the X8 primary to a native format without alpha (effectively `DESTALPHA=1.0`) and the A8 backbuffer to a format with alpha, producing alternating bright/dim frames.
  * **Fix (`053f0644`):** Added `d3d9_swapchain_alpha_promoted` on `VMSVGA3DSurface` and `last_presented_sid` tracking across `BIND_GB_SCREENTARGET`, `PRESENT`, and `BLIT_SURFACE_TO_SCREEN`, with tracking cleared on reset/realize/unrealize/destroy/redefine. When a flip pairs X8R8G8B8 and A8R8G8B8 surfaces with matching single-mip, single-array 2D geometry and MSAA count (excluding 1D, volume, and cubemap surfaces), only the X8 partner's native D3D9 format is promoted to A8R8G8B8; the guest-visible SVGA3D format remains unchanged and legacy bindings are marked dirty. Before evicting an already-resident X8 surface, GPU-written RGB pixels are preserved by readback when `upload_cpu=true`. Homogeneous X8/X8 swapchains and offscreen X8 surfaces remain unchanged.
  * **Verification:** A standalone `gcc -Wall -Wextra -Werror -Wformat=2 -std=gnu11` unit harness passed promotion, idempotency, negative cases (X8/X8, geometry/MSAA/mip/cubemap mismatches), and readback-preservation gating. No full QEMU build or Linux/Windows CI was run as part of that verification.
  * **Owner acceptance (2026-11-25):** The owner confirmed the flicker is gone both on the in-race minimap and the menu track-selection map. T27 is complete; do not reopen absent a demonstrated regression.
* **Scope clarification:** T26 is diagnostic follow-up, not an outstanding NFSU2 minimap fix. The minimap flicker was fixed and owner-tested under T27; the Joint Operations canopy/reflection issue was also fixed in Session 141. These completed visual fixes do not depend on T26 acceptance.
* **Remaining work:** owner full-mode NFSU2 capture must confirm that the decoded vertex-declaration diagnostics provide useful information. Add support for other vertex declaration formats only when capture evidence demonstrates a need. T26 remains IN PROGRESS until the diagnostic capture evidence and Linux/Windows build/CI validation are complete. Simple mode and inactive-between-captures behavior must remain unchanged.
* **Verification:** static source review only. No QEMU build, local tests, owner capture validating the decoded diagnostics, or CI was run. Keep T26 IN PROGRESS until the owner full-mode capture confirms the decoded records are useful and Linux/Windows build/CI validation passes. Simple mode and inactive-between-captures behavior are intended to remain unchanged.

* **Session 130–131 follow-up (2026-11-24):** full captures now have a two-second
  QEMU realtime-timer limit. Full captures cannot be manually cancelled with
  Ctrl+Alt+L; the hotkey remains available for Simple-mode manual stop.
  After stderr restoration, full-mode `.log` files are compressed asynchronously in a background worker
  with zlib level 9 (maximum compression) to `.log.gz`; the source is deleted
  only after successful gzip completion. Compression uses exclusive file
  creation and preserves the original log on failure. Simple-mode duration and
  plain-text output are unchanged. Static source review only; no build/runtime/CI
  validation.

* **Session 174 update (2026-12-05, branch `perf/unified-detailed-logging`):** Retained all T26 diagnostic signals (buffer defer/upload, resource updates, frame IDs, lossless per-context delta `VMVGA-D3D9-STATE-SNAPSHOT`, consolidated `VMVGA-D3D9-DRAW`/`GEOMETRY` with SSE2 CPU-shadow vertex/UV bounds, texgen/cubemap diagnostics, and stop-time CPU-surface PNG) inside the unified Detailed 5-second capture without the `fprintf(stderr)` syscall storm or BQL serialization penalty, plus `Y2KBOX-LOG-OVERHEAD*` reporting. Full QEMU build, Linux/Windows CI, and owner Windows XP runtime capture verification remain pending.

## T28 (P2) Guest-aware graphics diagnostics: guest/host correlated capture — 🟡 IN PROGRESS

**Status:** IN PROGRESS. Guest-side diagnostic foundations through PR #38 are merged and owner-tested in Windows XP. The remaining core work is capture-synchronised guest signalling and guest/host frame correlation (Phases 1–2); automated workloads and regression tiers remain later follow-ups.

Make graphics investigations see **both sides at once**: what the guest display driver and the game's D3D runtime ask for (guest side), and how the emulated device and host renderer (VMVGA/SVGA3D, DXVK) handle it (host side), captured in the same Ctrl+Alt+L window. This complements, and must not duplicate, T19's general capture or T26's host-side D3D9 resource/geometry records. It is protocol/API-level observation, not recovery of driver source or access to private driver internals.

**Foundations already delivered**
* **PR #32 (merged 2026-12-13, Y2KBox Guest Tools / GPU identity):** `y2kbox_gpu.dll` is loaded into user-mode processes through `AppInit_DLLs`, is dormant by default, and talks to the host over the VMPort GuestRPC channel (`y2kbox_vmport_client.c`). It is **not** a service or a resident process, so today nothing in the guest is listening for host events. Opt-in startup tracer: `C:\y2kbox_d3d9_trace.txt` (see T29).
* **PR #34 (merged 2026-12-14, @freemangman, D3D8/D3D9 telemetry):** opt-in `y2kbox_d3d_perf` hooks emit about one `y2kbox-telem*` line per second per game process (frame/Present/submission/Lock timings, lock breakdown by resource type and flags, vertex-processing mode, bounded slow-DISCARD markers). The host accepts these in `vmport.c` and writes them to `y2kbox-log-*.log.gz` only while a capture is active (`y2kbox_diag_log_is_active()`); outside a capture they are dropped on the host. Known limits are documented in the README (partial lock tables, RDTSC is virtual time under TCG).
* **PR #35 (merged 2026-12-15, Guest Tools diagnostics workflow):** the existing Guest Tools checkbox controls VMPort-backed D3D8/9 telemetry and the D3D9 startup/API trace trigger together. It creates/removes `C:\y2kbox_d3d9_trace.txt`, preserving existing trace contents while enabled. The host buffers one-shot D3D device-init records until matching frame telemetry arrives during a Detailed capture; matching uses PID, executable name, and Windows process creation timestamp, with a 32-entry queue, no time expiry, and VM-reset clearing. The owner's Sims 2 capture verified a buffered init record about 101 seconds old and matching subsequent frame telemetry.
* **PR #33 (merged 2026-12-15):** guest-side device-level D3D9 failure tracer and related Sims 2 compatibility work; see T29. Its host-renderer fixes belong to T10/T26, and its guest `ValidateDevice` shim is a compatibility fix, not a diagnostic; neither counts toward T28/T29 DoD.
* **PR #36 (merged 2026-12-15):** expanded D3D8/D3D9 guest stage, frame-pacing, resource-creation, device-lifecycle and CPU/thread telemetry plus bounded D3D8 slow/failure traces. The first real Vice City capture verified process identity, per-thread CPU saturation, frame-percentile deterioration and Present-sequence correlation.
* **PR #38 (merged 2026-12-15; merge commit `559bcd85`):** adds per-process/system and busiest-thread kernel-versus-user CPU deltas (`y2kbox-telem-cpu-detail`); up to three module-relative user-mode caller frames on retained slow/failing D3D8 trace records; and a one-shot, bounded, read-only XP kernel-module inventory in `C:\y2kbox_d3d8_trace.txt`. The same PR splits VMVGA vertex-buffer ring allocation failures into ring-upgrade, COM method-lookup, NOOVERWRITE Lock and Unlock failure stages, retaining the aggregate counter and last-failure context (stage, HRESULT when available, flags and sequence) in the capture-stop per-surface summary. On Windows/TCG, the XP module ranges can be manually matched against guest PCs in `Y2KBOX-PROF-JIT` to identify modules such as `win32k.sys` or `vmx_fb.sys`; this is not automated. The captured D3D8 stack is user-mode only and does not expose kernel frames or private driver internals. The module query is best-effort and reports failure rather than affecting the game. Final-head GitHub Actions run `49665748992` passed 7/7 jobs. Owner XP validation confirmed a complete 104-entry kernel-module inventory (`kmod-map`, no truncation) and `ustack_status=ok` on retained Vice City D3D8 records. Matching Detailed telemetry also verified the new CPU-detail record; the slow interval showed one guest thread saturating the vCPU, a large kernel-time share, and D3D8 Present dominating its measured stage time. This is diagnostic evidence, not yet proof that a particular kernel module or driver routine is the root cause. Linux/KVM still lacks equivalent guest-PC module attribution in the current profiler.

**Gaps this task closes**
1. The guest is not told when a capture starts or stops. Once enabled it emits continuously and the host discards what falls outside the window; there is no per-capture start/end marker and no reset of guest counters.
2. Guest-only traces (`C:\y2kbox_d3d9_trace.txt`) stay inside the guest and are not part of the host capture.
3. No shared timeline or correlation key between guest events and host `VMVGA-FRAME`/FIFO records (guest RDTSC is virtual under TCG).
4. No automated guest workload: captures depend on a human playing a game.
5. No VMSVGA 2D/3D regression pipeline (see Phase 5). The FPU/x87/SSE/SSE2 verification and cpuburn stages in CI do not cover graphics.
6. The RPCI lock added in PR #34 is process-local; cross-process contention on the VMPort channel is not characterised.
7. PR #36 adds per-second guest process/system CPU and top-thread samples, per-stage D3D attribution, Present-interval percentiles/hitch counts, resource/device telemetry and bounded D3D8 tracing to the host capture. Merged PR #38 adds kernel/user CPU splits, module-relative user-mode D3D8 caller stacks, a bounded XP kernel-module inventory, and per-stage VMVGA ring-failure attribution; Windows/TCG guest-PC-to-module matching remains manual. Remaining gaps include guest memory-pressure/paging, display-mode-change telemetry, capture synchronization and guest/host frame correlation. Linux/KVM still has no equivalent guest-PC sampling in the current host profiler; guest CPU mode splits and D3D8 user-mode callsites remain useful there but do not identify a kernel module.

**Additional telemetry candidates (future increments; not implemented by PR #34/#35):**
* **Guest CPU utilization (PR #36 + merged PR #38):** per-second process CPU, total guest-system CPU and the three busiest game threads are reported with explicit interval-validity flags. PR #38 additionally splits process/system and busiest-thread CPU time into kernel and user components. Further work may improve sampling windows or add thread scheduling/wait indicators; keep guest CPU accounting separate from host QEMU CPU usage.
* **Guest memory pressure:** report bounded system/process memory indicators and paging activity to help identify memory pressure and paging-related stutter; do not collect unrelated process details.
* **Guest CPL0/module attribution (partial implementation in merged PR #38):** the existing Windows/TCG profiler's guest PCs can be mapped manually using the one-shot bounded XP module-range inventory written beside D3D8 slow/failure records. It uses the OS module list, not guest-memory scanning, and reports unavailable if the XP native query fails. Remaining work: automate host-side correlation and determine whether a safe equivalent exists for Linux/KVM; do not label KVM samples as module-attributed until actual guest-PC samples are available. No symbols or symbol downloads are required for module-level attribution.
* **Frame pacing / frame-time distribution:** PR #36 adds per-API Present-interval P50/P90/P95/P99, maximum interval, hitch counts above 2x/3x P50 and a monotonically increasing Present sequence over a bounded 128-sample window. Further work may add longer-window histograms and host-timestamp correlation. Preserve the existing RDTSC/TCG caveat; these percentiles are not wall-clock frame times.
* **Display-mode changes:** report guest resolution, refresh-rate and display-mode transitions with timestamps/reasons where observable, so mode switches can be correlated with host display and rendering events.
* **DirectSound diagnostics (adjacent, separately scoped):** useful for audio initialization/stutter investigations, but not graphics telemetry. Track as a distinct audio-diagnostics increment rather than expanding T28's graphics capture phases or conflating it with T30's EAX sound-card emulation research.

**Hard rules (apply to every phase)**
* Everything guest-side is opt-in, off by default, and costs nothing when inactive. Detailed-mode/capture-gated, no effect on rendering behaviour.
* The manual flag files (`C:\y2kbox_d3d9_trace.txt`, `C:\y2kbox_d3d_telemetry.txt`) stay supported exactly as today and independent of host captures: they are useful for launching games and diagnosing handshake problems without Y2KBox's host logging.
* No scanning or dumping of guest memory, no recovery of proprietary driver source, no redistribution of Windows XP or VMware driver binaries. Reuse existing diagnostic infrastructure; avoid new dependencies.
* Never claim direct introspection of guest-driver decisions; label approximate correlations as approximate.

**Roadmap (each phase is independently shippable)**
* **Phase 1: capture-synchronised guest channel.** The host publishes capture state (for example `guestinfo.y2kbox.capture` = `<epoch>:<on|off>`) over the existing GuestRPC `info-get` path and updates it on Ctrl+Alt+L start, stop and the 5-second auto-stop. Hooked processes poll cheaply (for example every N Presents or at most every 250 ms), so the MVP needs no new guest service. On start they emit a `begin epoch=…` marker, reset guest counters and enable `y2kbox-telem*`; on stop they flush a summary and an `end` marker. When both a capture and the guest trace are active, mirror trace lines to the host as rate-limited, size-bounded `y2kbox-trace` records (in addition to, not instead of, the file). **DoD:** an owner-run XP capture shows guest begin/end markers aligned with the host capture, no guest lines outside it, and measured overhead recorded.
* **Phase 2: correlation.** Add a per-process Present counter and the capture epoch to guest records, and stamp each received record with the host capture time. Document how guest Present order maps to host `VMVGA-FRAME` IDs and which assumptions are approximate. **DoD:** a game capture where a guest frame stall can be located next to the host FIFO/Present records it overlaps.
* **Phase 3 (optional): guest agent.** A small XP-compatible service or autostart process (`y2kbox_agent.exe`, installed from Y2KBoxTools, never required for manual flags). It would be the single VMPort client (removes cross-process contention), receive capture state once and fan it out to hooked processes (shared memory or named event), aggregate per-process telemetry, relay files to the host in bounded chunks, and run Phase 4 on request. Decide after Phase 1 whether in-process polling is enough.
* **Phase 4: guest D3D self-test and stress suite (`y2kbox_d3d_selftest.exe`).** A heuristic D3D8/D3D9 workload run inside XP while a capture is active. Coverage: `CheckDeviceFormat`/caps/format matrices, texture usage/pool/mip/auto-gen combinations, render-target and depth variants, cube and volume textures, vertex/index buffer lock-flag patterns, vertex declaration/FVF variety, shader-model coverage, alpha/fog/stencil state, `Reset`/lost-device paths and multisample. Each test renders a known scene, reads back with `GetRenderTargetData` and compares against a **CPU-computed analytic expectation within tolerance** (not golden images, so results do not bake in one host GPU or driver). Anomaly heuristics: unexpected `HRESULT`, readback mismatch, frame-time outlier against a rolling baseline, caps the guest reports but the host rejects. Results are emitted as `y2kbox-selftest id=… result=pass|fail|skip hr=0x… detail=…`. Because captures auto-stop at 5 seconds, the suite must run in capture-sized chunks. Letting the guest *request* a capture start/stop is a host-side privilege: only when the user enables it in the frontend, rate-limited and size-bounded. **DoD:** one run yields a single bundle (host `.log.gz`, PNG, guest test results) from which a driver/renderer failure can be tied to a test ID.
* **Phase 5: automated regression tiers (design first, owner approval before building).** CI today boots a bare test payload without a Windows guest; a Windows XP + VMware SVGA driver guest cannot live in GitHub Actions, which is why there is no graphics pipeline yet.
  * *Tier 0, per commit, no Windows guest:* bare-metal payloads (in the style of the existing boot/memory-op/CPUID checks and `xp/bench` payloads) that drive VMSVGA 2D (mode set, rectangle updates/copies, cursor) and then check a host `screendump` hash or log markers. SVGA3D command streams only if the headless 3D backend (lavapipe) is practical in CI; 2D first.
  * *Tier 1, owner/self-hosted, nightly or on request:* a prepared XP image with the VMware driver, Y2KBox Guest Tools and the Phase 4 suite on autostart, run with `-snapshot`; upload only logs, PNGs and results as artifacts. The image and driver are never stored in the repository or in Actions.
  * *Tier 2, snapshots and replay (research):*
    * **SVGA command-stream dump and replay (the PCSX2 GS-dump analogue).** During the existing time-limited capture window, optionally write the binary SVGA FIFO/command stream plus the initial resource contents it needs, then replay it against the host renderer with no guest OS and compare per-frame hashes across commits. This catches host-renderer regressions without an XP image at test time and lets contributors reproduce issues offline. Dumps of **our own Phase 4 suite** can be committed (license-clean); game dumps contain game assets and must stay private artifacts. Unknowns: dump size (textures, guest-memory-object content in GB mode), fence/sync semantics on replay, determinism.
    * **QEMU `savevm`/`loadvm` as a test-fixture accelerator.** (kept in the tree; see T06.) Snapshot at "desktop, suite loaded" and resume per test. To audit first: how much of the VMVGA/SVGA3D state `vmware_vga.c` migrates (it has VMState shadows for objects and cursors), whether the host D3D9/DXVK resources are rebuilt correctly after `loadvm` (the GB context restore/replay path may help), TCG versus KVM, snapshot size, and the documented incompatibility with writable `vvfat` host transfer. Treat it as a fixture to reach a known state, not as deterministic frame-exact replay.
* **Out of scope here:** a general guest-memory scanner (see T29), and host renderer or compatibility fixes (T10/T26).

* **DoD (task):** Phases 1-2 complete with owner-run Windows XP captures demonstrating guest/host correlation that T19/T26 alone could not provide, documented observability limits, and Linux/Windows CI plus the Guest Tools job green. Phases 3-5 are tracked as follow-ups with their own approval.

## T29 (P3) Guest-side API and driver-boundary tracing; targeted guest-state inspection research — 🟡 IN PROGRESS

**Status:** IN PROGRESS. PR #32 and PR #33 established D3D9 tracing. PR #36 was merged on 2026-12-15 (merge commit [`0781f35`](https://github.com/AhayriSG/Y2KBox/commit/0781f353f1b91016d2e99010f9887bfc130e45c9)), delivering the D3D8 failure/slow-call tracing, inclusive D3D8/9 stage timing, bounded per-API frame percentiles and related telemetry described below. That merged work is part of T29's completed progress, not a reason to mark the broader research task DONE. T29 remains open for future scoped tracing increments and the conditional guest-state inspection evaluation; guest-memory inspection stays parked unless its stated evidence gate is met.

Extend the guest-side sniffing in `y2kbox_gpu.dll` so failures that never reach the SVGA3D protocol (for example an application rejecting the adapter during startup probing) become visible, and so the guest runtime/driver boundary can be observed from user mode. Output goes to the guest trace file and, once T28 Phase 1 lands, into the host capture.

**Field notes (carried over)**
* **PR #36 (merged 2026-12-15):** the Guest Tools checkbox / D3D9 trace trigger enables bounded D3D8 failure and sampled slow-call tracing to `C:\y2kbox_d3d8_trace.txt` (5,000,000 guest RDTSC-cycle threshold; one successful slow call per method per second; 256 records/process and 256 KiB shared-file caps). Trace records include PID, process creation time, executable, TID and latest Present sequence. `y2kbox-telem-stage` covers draw, render state, texture state, resource creation, Lock, Unlock, BeginScene, EndScene, Present and Reset for D3D8/D3D9. `y2kbox-telem-frameq` adds P50/P90/P95/P99, max interval, 2x/3x-P50 hitch counts and per-API Present sequence. `y2kbox-telem-cpu` reports process/system CPU and top-three game threads; `y2kbox-telem-device` reports cooperative-level transitions and Reset attempts/results; the buffered init record includes CreateDevice presentation parameters. `y2kbox-telem-draw` reports primitive-type call/primitive counts, and `y2kbox-telem-resource` reports successful/failed creation counts for hooked texture, surface, vertex-buffer and index-buffer paths. Resource destruction/lifetime counts are still a follow-up. Per-API Present sequence numbers are now attached to stage, draw, resource, lock, submission and VP summaries; CPU records carry both D3D8 and D3D9 sequence values. Timings do not introspect private `vmx_fb.dll` internals, stage totals may overlap, and RDTSC remains virtual time under TCG. PR #36 is merged; the original Hidden & Dangerous 2 and Crazy Taxi (issue #29) diagnostic-validation targets remain useful evidence for future validation, not an indication that PR #36 is still open.
* **PR #32 / Session 194:** *The Sims 2* rejected DirectX 9.0c startup inside the guest `d3d9.dll` during `CheckDeviceFormat(D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING)` probing, before `CreateDevice` or any SVGA3D command, which host-side captures alone could not show. The opt-in tracer (`C:\y2kbox_d3d9_trace.txt`) pinpointed the failing call and led to the `hw/display/vmware_vga_dxvk.c` `D3DUSAGE_RENDERTARGET` format-qualification fix.
* **PR #33 (merged 2026-12-15):** extends the same opt-in, rate-limited tracer to `IDirect3DDevice9` failures: resource creation, shader creation (with first-seen shader model versions), state validation, copy/`StretchRect` and draw failures. It also found that VMware's XP driver returns `E_FAIL` from `ValidateDevice` without setting the pass count, which a compatibility shim works around; that shim is a fix, not tracing.

**Candidate increments (each needs a scope, safeguards and validation plan before implementation)**
* **D3D resource creation/lifetime statistics:** bounded per-process counts and summaries for vertex/index buffers, textures, surfaces, render targets, depth-stencil resources, shaders and declarations; include dimensions/format/usage/pool/size, HRESULT, and optionally lifetime/high-water marks. Aggregate repetitive successes; retain detailed failure records. Do not dump resource contents.
* **Device-loss/reset/presentation diagnostics:** extend the existing candidate to capture `TestCooperativeLevel`, `Reset`, device-lost/not-reset transitions, reset parameters/results, and failed Present details with per-process rate limits and overflow counters. Keep this API-level and observational; do not change recovery behavior.
* **D3D8 parity and legacy paths:** the same failure tracing for `IDirect3D8`/`IDirect3DDevice8`, and DirectDraw 7 surface/Blt/overlay failures that period games still use.
* **Per-game compatibility report:** one summary generated per launch (adapter identity seen by the game, `D3DCAPS9`, probed formats, failures, shader models, vertex declaration/FVF and texture-format census) that a user can attach to an issue instead of a raw trace.
* **Caps mismatch report:** compare what the guest runtime reports (`D3DCAPS9`, format support) with what the host SVGA3D/DXVK layer advertises, to find "guest says supported, host rejects" cases like the Sims 2 one.
* **Runtime/driver boundary (research):** whether read-only, capture-gated logging of the callbacks `d3d9.dll` makes into the XP display driver (`vmx_fb.dll`, for example `D3dValidateTextureStageState`) can be done from user mode using only documented DirectDraw/Direct3D HAL structures, without hooking private driver internals. This is how the `ValidateDevice` `E_FAIL` behaviour above would have been seen directly.
* **Lost-device, `Reset` and presentation errors**, and per-process rate-limit/overflow counters so tracing never floods disk or the VMPort channel.

**Conditional research (unchanged gate): targeted guest-state inspection.**
* Do not start unless T28's evaluation identifies a specific, actionable gap that neither the SVGA protocol, T19/T26 records nor the guest-side tracing above can answer. Document the unanswered question, the exact guest state that might resolve it and a minimal feasibility approach; if no concrete gap exists, close it as unnecessary.
* Any inspection must be targeted, read-only, bounded and capture-gated. No arbitrary guest-memory dumps, no signature scanning, no collection of unrelated guest or application data, no attempt to reconstruct proprietary driver source.

* **Start condition:** guest API tracing increments may proceed independently of T28 (file-based, as today); host-log integration waits for T28 Phase 1; guest-state inspection waits for the T28 evaluation.
* **DoD:** for each increment, a real-game or self-test example where the new guest-side information explained a failure that host-side captures could not, with measured overhead when active, documented limits and CI green. For the inspection research: evidence of a specific T28 gap, an assessment of whether it can be answered safely, and a recommendation (narrow follow-up or no further work). No implementation without owner approval.

## T30 (P3) Research EAX-compatible sound card emulation — 🔴 TODO (long-term deferred)
**Status:** TODO (long-term; defer pending an upstream 86Box EAX-capable sound-card implementation)

Investigate a path to support Environmental Audio Extensions (EAX) in Windows XP games through suitable emulated sound-card hardware. Use the game compatibility list in HANDOFF.md section 9 as a starting point for identifying titles and EAX versions/features worth targeting. Keep this separate from the current AC'97 audio device and ordinary audio playback; the goal is legacy game's EAX effects and hardware-accelerated 3D-audio behavior, not merely sound output.

* **Dependency / timing:** 86Box may implement EAX-capable sound-card emulation in the near future. Defer this task until a concrete upstream implementation is available to inspect; monitor 86Box development rather than starting speculative device work beforehand. The anticipated 86Box work is a research opportunity, not a confirmed feature or a Y2KBox dependency.
* Once an implementation is available, review its emulated card model, EAX version/feature coverage, guest driver requirements, DirectSound3D/EAX interfaces, and any relevant tests or compatibility evidence. Compare the exact behavior with the games in the HANDOFF.md reference list.
* Assess whether the implementation or its design can inform a Y2KBox-compatible approach. Review licensing and architectural fit before considering any code reuse; do not assume 86Box code can be copied without review.
* **Research only:** no sound-card replacement, new device, guest driver change, code port, or implementation is authorized by this task. Any implementation proposal requires a separate scope and explicit owner approval.
* **DoD:** after a concrete 86Box implementation is available, provide an evidence-based feasibility assessment covering EAX versions/features, XP driver compatibility, guest API behavior, candidate games, licensing, performance, and a proposed validation plan. Recommend implementation, a narrower target, or no further work.

## T31 (P1) Remaining x87 precision gaps (GAP-001 + GAP-005) — 🟢 DONE (PR #28)
**Status:** DONE — merged via PR #28 on 2026-12-11 (merge commit `8ea771474341577aee438f74528862324c98dbe6`; final PR head `be68011f14b0b88852e36f3ea9a78187b5b33247`). Final-head hosted CI: build run `48780463139` (6/6 jobs), x87/FPU run `48780463153`, and SSE/SSE2 run `48780463120` all succeeded; `x87verify` `37,859/37,859`, `fpuverify` `50,170/50,170`, `sseverify` `21,449/21,449`, and `cpuburn-test` `90/90`, all with zero known gaps/failures. Owner tested the latest PR build in XP and reported no regressions. Physical Pentium 4 Northwood silicon validation remains a separate hardware-validation step.
Address the two remaining documented x87 precision gap families in one focused PR without expanding into unrelated x87, MMX, SSE/SSE2, or general TCG cleanup:
* **GAP-001 (`softfloat_c1_roundup_bit`):** Track and surface the x87 status-word `C1` round-up bit across SoftFloat rounding/precision/conversion paths and the native host-x87 fast path (`xp/x87verify/` baseline: `4,319` Intel / `4,328` AMD; `xp/fpuverify/` extended baseline: `167`).
* **GAP-005 (`fsin_fcos_fsincos_fptan_double_and_pc`):** Replace 53-bit host-`double` `FSIN`/`FCOS`/`FSINCOS`/`FPTAN` helpers with deterministic 80-bit SoftFloat extended-precision evaluation and architectural 66-bit `pi` argument reduction (`xp/x87verify/` baseline: `1,079`; `xp/fpuverify/` extended baseline: `4`).
* **Verification & hardware-provenance contract:** Retain strict hardware-reference verification (`xp/x87verify/`, `xp/fpuverify/`, `xp/sseverify/`), native host-x87 fast-path verification (`Y2KBOX_FP_PATH_STATS` + Stage 2 equivalence), and strict required `cpuburn-test` verification across Linux and Windows CI. Physical Pentium 4 Northwood execution remains a separate hardware-validation requirement; modern hosted virtualized CI runners must never be described as physical Northwood testing.
* **DoD:** Directed regressions added in `xp/x87verify/` and `xp/fpuverify/` (preserving historical case IDs); strict hardware-reference comparison passes on Linux and Windows CI with `GAP-001` and `GAP-005` resolved, `0` unexpected failures, `100%` Stage 2 fast-path equivalence, native host-x87 exercised, `xp/sseverify/` clean, and `cpuburn-test` `90/90` PASS across all required configurations.
## T32 (P1) Recover PR #12 native host-x87 JIT trampolines — 🟢 DONE

**Status:** DONE 2026-12-19 (PR #30 merged as `dc722b22398c6f573b7857c4024123d791a11334`). Hosted Linux/Windows builds and the x87/FPU and SSE/SSE2 verification workflows passed. Owner has continued using post-T32 Windows XP builds and confirmed the recovered implementation is in use, but reports no noticeable real-world performance difference or improvement from T32 so far; no controlled before/after game benchmark figures were collected. The implementation and automated/runtime verification are complete; benchmark numbers would be useful additional performance data, not a remaining completion gate. Separate physical Pentium 4 Northwood silicon validation remains unavailable and is not represented as completed.

Selectively revisit closed PR #12 (`perf/nfsu2-part12-hx87-vmvga-qht-tlb`, final head `09d8c8e8fbadeb9e41f77c32f80d8cc4422c7bc7`) and recover **only** the architecturally sound native host-x87 JIT trampoline optimizations on top of current `main` (post-PR #28):

* **In scope (recovered & hardened):**
  * 30 register-preserving shared host-x87 JIT trampolines in `tcg/x86_64/tcg-target-hx87.c.inc` (`m32`×6, `m64`×6, `ST0_STN`×6, `STN_ST0`×6, `STN_ST0_pop`×6), hardened with `env->fptags` stack-underflow guards, `fnstsw` `SW.C1` round-up capture (preserving PR #28 `GAP-001`), exact `0x7ffe`/`0x7fe` normal-range ceilings, and zero-overhead opt-in `Y2KBOX_FP_PATH_STATS` counters.
  * Inline `FNSTCW` load in `target/i386/tcg/translate.c` (`case 0x0f`) and hardened masked `FLDCW` hot-keep fast path in `target/i386/tcg/fpu_helper.c` (preserving `hx87.cw_valid` Win64 invalidation, `hx87.owner`/`epoch`, `update_fp_status`, and `fpu_update_es_b`).
  * Independent diagnostic switch `Y2KBOX_NO_HX87_JIT=1` (strictly orthogonal to `Y2KBOX_NO_HX87=1` and `Y2KBOX_NO_SSE_FAST=1`) and appended `hx87_jit_enabled`/`hx87_jit_fast` fields in `Y2KBOX_FP_PATH_STATS`, plus `hx87_no_jit` isolation verification in `xp/x87verify/run_x87_verify.sh`, `xp/fpuverify/run_fpu_verify.sh`, and `xp/cpuburn/run_cpuburn.py`.
* **Explicitly excluded (out of scope or superseded):** VMVGA BQL-free FIFO/SYNC/BUSY, QHT/JumpCache/SoftTLB, `RDPMC` stub, host-x87 inline asm/libm trig/`FRNDINT` (superseded by PR #28 deterministic 80-bit SoftFloat trig), and value-returning `FSTS_ST0`/`FSTL_ST0` trampolines (superseded by `#PF`-atomic `gen_fsts_mem`/`gen_fstl_mem`).
* **Verification / completion evidence:** PR #30 merged; hosted Linux and Windows builds passed; x87/FPU and SSE/SSE2 verification workflows passed, including the JIT-isolation coverage. Owner has used subsequent Windows XP builds with the recovered implementation enabled, but reports that T32 has produced no perceptible performance improvement in normal use so far. No controlled before/after A/B benchmark values were recorded, so no quantitative NFSU2 performance gain is claimed; the subjective lack of a noticeable gain should not be confused with a correctness or verification failure. F1 Challenge and Joint Operations were subsequently run on Windows XP without reported regressions. Physical Pentium 4 Northwood silicon validation remains a separate hardware-validation item and was not performed as part of this task.

## T36 (P1) Eliminate periodic D3D stutter, mouse-movement refresh sensitivity, and 16-bit flip readback stalls — 🟢 DONE (PR #40)

**Status:** DONE — merged via PR #40 on 2026-12-17 (merge commit `e3c0f89eb19521003c621e5d5d2ace52210d8dd9`; final PR head `3506f5ad6f7c2f9d3c461634109bb2def5100235`; PR CI run `50071388738` passed 7/7 jobs). Follow-up commit `d3195104` hardened a false-positive race in `xp/bench/test_vmsvga_fifo_sync.c` observed on the branch push run `50071380676`. Owner Windows XP validation confirmed the recurring stutters are completely gone across all tested games with zero regressions (*GTA: Vice City*, *Colin McRae Rally 3*, *The Sims 2*, *DXDiag* D3D8/D3D9; *Hitman 2* Sicily text section also noticeably improved, though not fully resolved yet).

Root-cause performance investigation across the four committed detailed captures and three guest Direct3D traces (*DXDiag D3D7*, *GTA: Vice City*, *Colin McRae Rally 3*, *The Sims 2* under `logs/captures/`):

* **Root Cause #1 — SVGA FIFO `SVGA_FIFO_BUSY=1` / `s->sync=0` lost-consumer trap & Dekker lost-wakeup race (`hw/display/vmware_vga.c`, `hw/display/vmware_vga_3d.c`, `hw/display/include/vmsvga_fifo_sync.h`):**
  * `vmsvga_update_display_impl()` invoked `vmsvga_fifo_run()` directly while `s->sync == 0`; when a live FIFO pass exited with pending commands (hitting `maxloop = 1024` or concurrent vCPU appends while BQL was released), it left `SVGA_FIFO_BUSY = 1` with `s->sync = 0` without scheduling `s->fifo_bh`. Because `vmx_fb.dll` suppresses `SVGA_REG_SYNC` while `SVGA_FIFO_BUSY == 1`, FIFO draining collapsed to the 30 ms display timer, backing up 100k–485k words (up to 95% full FIFO) and causing 0.3–1.2 s `CPL=0` stalls inside `vmx_fb.dll` `Present()` (also explaining the guest kernel-heavy periods observed in Sessions 196–197).
  * Centralized live FIFO completion and `SVGA_REG_SYNC` handling in `hw/display/include/vmsvga_fifo_sync.h` with unconditional BH continuation on non-stalled, non-CB-yield pending passes and a Dekker `smp_mb()` + pending re-check whenever clearing `SVGA_FIFO_BUSY = 0`. Also run FIFO on `SVGA_REG_BUSY` reads when pending and wake `fifo_bh` from `vmsvga3d_command_buffer_bh()` when a yielded CB finishes.
* **Root Cause #2 — SDL2 input-only display refresh throttling (`include/ui/sdl2-refresh.h`, `include/ui/sdl2.h`, `ui/sdl2.c`, `ui/sdl2-2d.c`, `ui/sdl2-gl.c`):**
  * `sdl2_poll_events()` only kept `10 ms` (`100 Hz`) on host mouse/keyboard events and dropped to `30 ms` (`33.3 Hz`) 70 ms after input stopped, explaining both the 3x acceleration on mouse movement and 33.3 Hz pacing stutter. Kept active display updates at `16 ms` (`~62.5 Hz`) with a 10-tick (`~160 ms`) grace window while relaxing static desktops to `30 ms` and preserving minimized-window `500 ms` throttling.
* **Root Cause #3 — 16-bit full-screen D3D9 flip synchronous readback stalls (`hw/display/vmware_vga_3d.c`):**
  * `vmsvga3d_screen_target_try_supersede_flip_live()` unconditionally required 32-bit direct format compatibility, rejecting 16-bit (`SVGA3D_R5G6B5`) surfaces in *DXDiag D3D7* and *GTA: Vice City* and triggering synchronous BQL readbacks on every flip (`331/384` frames = `245.5 ms` under BQL in *DXDiag D3D7* `sec=1..2`). Scoped the 32-bit direct-format guard strictly to the pending-async-readback retirement path.
* **Profiler fix (`hw/display/vmware_vga_3d.c`):** Added `QEMU_PERF_VMVGA_SCREEN_TARGET_PRESENT` accounting around `vmsvga3d_screen_target_present_live()` in `vmsvga3d_screen_target_async_poll_present_impl()` so `vcpu-profile` reports non-zero `df=` frame counts on async readback workloads (*CMR3*, *The Sims 2*).
* **Automated verification:** Added `xp/bench/test_vmsvga_fifo_sync.c` (deterministic unit tests + 60,000-batch multi-threaded Dekker/display-pass stress test + SDL2 refresh policy tests; passed locally under both ASan/UBSan and `-O2 -Wall -Wextra -Werror -pthread`) and wired it into Linux CI (`.github/workflows/build.yml`).
* **Verified Windows XP before/after results (`e3c0f89e`):**
  * **SVGA FIFO `sync=0 pending=1 busy=1` trapped runs:** *Vice City* `75 → 0`, *CMR3* `224 → 0`, *The Sims 2* `41 → 0`, *DXDiag* `8 → 0` (across `113,335` D3D8 and `40,202` D3D9 runs).
  * **Colin McRae Rally 3 (`152910` → `185320`):** Guest FPS `10–27` (avg `17.8`) → steady `34–36` (avg `34.7`, **~1.95×**); `present_kc` `29,433–297,017` → `3,193–4,071` (**7–93× lower**); `max_kc` `557k–754k` (`hitch2x=11, hitch3x=10`) → `128k–152k` (`hitch2x=0, hitch3x=0`); FIFO backlog `avg 68,296 / max 467,127` → `0 / 0` words; `vmx_fb.dll` `cpl0` `60.3–79.9%` → `47.1–49.7%` (user `CPL3` doubled `9.2–20.8%` → `31.2–32.1%`); `vmvga.display_fifo` `242.5 ms` → `14.1 ms` (**17× lower**); `df=` telemetry restored (`0 → 14, 12, 5`).
  * **GTA: Vice City (`152731` → `185600` & `Vice City-2.txt`):** Eliminated `sec=4` collapse (`30 → 18 FPS`, `present_kc=91,855`, `cpl0=51.4%`) → steady `29–30 FPS`, `present_kc=3,129–5,227`, `cpl0=28.2–30.1%`; guest `hook_D8Present` max spike `193.5M` (`3 ≥ 50M, 2 ≥ 100M`) → `42.7M` cycles (`0 ≥ 50M`); FIFO backlog `avg 1,335 / max 113,899` → `0.3 / 1,009`; 16-bit flip superseding `0 → 249` (`BIND_GB_SCREENTARGET` total `0.284 ms` / `max 3 µs`).
  * **The Sims 2 (`153211` → `185048`):** FIFO backlog `avg 2,919 / max 112,385` (`20 ≥ 50k`) → `408 / 25,068` (`0 ≥ 50k`); `vmvga.display_fifo` `118.0 ms` → `41.8 ms` (**2.8× lower**); `vmvga.fifo_run` `max_us` `16.53 ms` → `6.49 ms` (`over_10ms: 1 → 0`); `BIND_GB_SCREENTARGET` `26.6 ms` → `9.5 ms`; `df=` telemetry restored (`0 → 14, 6, 8, 14`).
  * **DXDiag D3D8 (`185725`) & D3D9 (`185740`) vs pre-fix D3D7 (`152341`):** Steady mouse-independent display refresh `28 Hz` → `58–59 Hz`; `28,658` D3D8 flips (`24.1 ms` total = `0.84 µs/flip`, `253` sync readbacks) and `37,810` D3D9 flips (`20.3 ms` total = `0.54 µs/flip`, `250` sync readbacks) vs pre-fix D3D7 `398` flips taking `227.1 ms` (`570 µs/flip`, `396` sync readbacks).
* **DoD:** Met — PR #40 merged (`e3c0f89e`), PR CI 7/7 green (`50071388738`), and owner Windows XP validation confirmed stutter elimination with zero regressions.


## T33b (P0) SVGA FIFO Synchronization, BQL and SDL2 Concurrency Reliability — 🟢 DONE

**Status:** DONE 2026-12-18 (PR #41 merged as `3be19a8ce7c8866a40446751f9662fdf03220ed1`). Local Layers A–D verification and hosted Linux/Windows CI passed. Owner Windows XP stress testing repeatedly exercised guest video-mode changes and *Need for Speed Underground 2* replay mode, aggressively attempting to trigger the freezes/deadlocks; the emulator remained responsive and the previously observed freezes and deadlocks were no longer reproducible. T33b's definition of done is satisfied.

* **Target intermittent freeze classes:**
  * **Rare guest video-mode change freezes (~1% failure rate; ~99% succeed).**
  * ***Need for Speed Underground 2* replay-mode freezes (~10% remaining after Session 176's ~90% improvement).**
* **Root causes identified & fixed:**
  * **Cross-thread SDL2 / Win32 `HWND` + `SDL_Renderer` + Dear ImGui calls from TCG vCPU threads holding BQL (`include/ui/sdl2-refresh.h`, `include/ui/sdl2.h`, `ui/sdl2.c`, `ui/sdl2-2d.c`, `ui/sdl2-gl.c`):** Guest MMIO register writes (`SVGA_REG_ENABLE`, `SVGA_REG_WIDTH`/`HEIGHT`/`BITS_PER_PIXEL`, `SVGA_REG_CONFIG_DONE`) and `SVGA_REG_BUSY` reads execute on the TCG vCPU thread while holding BQL and synchronously called `sdl2_2d_switch`, `sdl2_2d_update`, `sdl2_gl_switch`, `sdl2_gl_update`, `sdl_mouse_define`, `sdl_mouse_warp`, and `sdl_mouse_mode_change`. On Windows, `SDL_SetWindowSize`/`SetWindowPos`/`SetCursor`/renderer calls perform synchronous cross-thread Win32 `SendMessage` to the main thread's `HWND`, causing an AB-BA deadlock when the SDL main thread is simultaneously blocked on `bql_lock()`. Enforced strict SDL2 main-thread affinity via `SDL_ThreadID()`, coalesced deferred state (`Sdl2DeferredState`), refcounted `pending_cursor`, deterministic BH flush ordering (`switch -> update -> cursor_define -> mouse_warp -> mouse_mode`), immediate `SDL_FreeSurface(guest_sprite_surface)` after `SDL_CreateColorCursor`, null `real_renderer` + dirty-rect bounds clamping, WM-clamp resize-loop cap (`SDL2_MAX_RESIZE_REASSERTS = 2`), bounded `SDL_PollEvent` draining (`SDL2_MAX_EVENTS_PER_POLL = 256`), and ordered `sdl_cleanup()` teardown before `sdl2_window_destroy()`.
  * **VMVGA BQL <-> `device_lock` ownership, reset/teardown, and stale-generation hazards (`hw/display/include/vmsvga_bql_sync.h`, `hw/display/vmware_vga.c`, `hw/display/vmware_vga_3d.c`):** Centralized strict `ALWAYS BQL -> device_lock` locking, `reentrancy_guard.engaged_in_io` save/restore, `io_waiters` yielding, and teardown-safe lockless `SVGA_REG_SYNC` inflight refcount gating (`sync_fast_closed` + `lockless_sync_inflight`). Added `vmsvga_io_lock`/`unlock` around `vmsvga_reset()`, `vmsvga_bql_teardown_close_with_ops()` at the start of `pci_vmsvga_uninit()`, monotonic `config_generation` stale-pass aborts across `vmsvga_bql_release_end()` in both `vmsvga_fifo_reacquire_bql()` and `vmsvga3d_screen_target_async_poll_present_impl()`, and `pending_irq` preservation across BQL reacquisition.
  * **SVGA FIFO wraparound false-stall & post-CB-yield stale `SVGA_FIFO_BUSY=1` hazards (`hw/display/include/vmsvga_fifo_sync.h`, `hw/display/vmware_vga.c`, `hw/display/vmware_vga_3d.c`):** Added ring validation/wraparound helpers; replaced `s->fifo_stop == initial_stop` with `cmds_completed` + `vmsvga_fifo_pass_is_stalled()` so a full ring wraparound landing back on `initial_stop` is not misclassified as stalled; added `vmsvga_fifo_finish_after_cb()` so `vmsvga3d_command_buffer_bh()` clears stale `SVGA_FIFO_BUSY=1` via the Dekker completion path even when the legacy FIFO is empty (caught directly by the new Layer A2 state-machine model verifier!).
* **Multi-layer automated verification & CI (`xp/bench/test_vmsvga_fifo_sync.c`, `xp/bench/test_vmsvga_bql_concurrency.c`, `xp/bench/test_sdl2_lifecycle_concurrency.c`, `xp/bench/run_concurrency_verify.sh`, `.github/workflows/build.yml`):**
  * **Layer A / A2:** Full lifecycle deterministic unit tests + 50,000-step seeded 9-invariant SVGA FIFO state-machine model verifier.
  * **Layer B:** Adversarial multi-threaded stress harnesses with deterministic `--seed` and explicit wall-clock watchdogs across real FIFO ring wraparound/reset, runtime TLS lock-order verification (`ALWAYS BQL -> device_lock`), lockless `SVGA_REG_SYNC` vs teardown races, and all 13 SDL2 lifecycle/affinity/flood/resize-storm scenarios.
  * **Layer C:** Strict `-std=c11 -O2 -Wall -Wextra -Werror`, ASan+LSan+UBSan, and **ThreadSanitizer (TSan)** in Linux CI.
  * **Layer D & E:** Multi-seed stress runs on Linux CI (5 seeds) and Windows MSYS2 UCRT64 CI (3 seeds), plus `qemu-system-i386` vs `y2kbox` parity smoke checks on both Linux and Windows.
* **DoD:** Hosted Linux/Windows CI green (including ASan/UBSan/TSan and Windows UCRT64 concurrency tests) and owner Windows XP validation confirming repeated video-mode transitions and *Need for Speed Underground 2* replay-mode runs complete without emulator freezes or regressions.


## T37 (P1) I.G.I.-2: Covert Strike FPS optimization & D3D8 tracing fix — 🟢 DONE (PR #50)
* **Comparative baseline captures (1024×768, 5.0 s, Pentium 4 Northwood / Windows XP / DXVK):**
  * **Scene 1** (`logs/captures/y2kbox-log-20261221-154340.log.gz`, `10.4 FPS`, `52` frames, `41,716` draws): `vmvga.fifo_run = 2,723.3 ms` (`54.5%` wall), `tcg.pio_in = 1,469.7 ms` (`29.4%`, SVGA sync port `0xc631`), `dxvk.upload_buffer_lock_flags_zero = 19,405` locks (`1,004.5 ms`, `51.8 µs/lock`) vs `21,502` `NOOVERWRITE` locks (`5.0 ms`, `0.23 µs/lock` — `225×` faster). `17,804` of those `flags=0` pipeline-flush stalls came from `sid=12` (360 KB dynamic IB, 5.5 KB wraps), `750` from `sid=5` (480 KB dynamic VB), `749` from `sid=6` (1 MiB dynamic IB), and `102` from `sid=7` (VB). `Y2KBOX-PROF-META`: `54.7%` JIT (`43.5%` CPL3, `11.2%` CPL0), `18.4%` QEMU C (`x87_trig_helper` `3.37%` #6 overall), `26.9%` OS/NVIDIA driver (`nvd3dumx.dll+0x1846c0` `8.78%`, `ZwWaitForSingleObject` `7.18%`, `NtWaitForAlertByThreadId` `6.13%`).
  * **Scene 2** (`logs/captures/y2kbox-log-20261221-154546.log.gz`, `11.2 FPS`, `56` frames, `36,609` draws): predominantly guest CPU-bound (`74.9%` JIT — `65.8%` CPL3 with ~`34%` in one hot loop `0x0055f760..0x0055f880`), `17.7%` QEMU C (~`6.3%+` in x87 C helpers: `fistll_ST0` + SoftFloat `~2.12%`, `fsub_ST0_FT0`/`FISUB` `1.08%`, `fcomp_ST0_STN` `1.04%`, `x87_trig_helper` `0.84%`, `fcomps_ST0` `0.64%`), `7.4%` OS/driver, and `2,711` `flags=0` stalls (`144.0 ms`, 100% on `sid=12`) plus `592` `sid=9` IB `DISCARD`s (`10.5 ms`).
* **Empty `C:\y2kbox_d3d9_trace.txt` root cause:** I.G.I.-2 uses **Direct3D 8.1 (`d3d8.dll`)**, not `d3d9.dll`. `y2kbox_gpu.c:hook_Direct3DCreate8` logged nothing to `y2kbox_d3d9_trace.txt`, and `y2kbox_d3d_perf.c:y2kbox_d3d_perf_attach_d3d8` gated D3D8 hook attachment solely on `y2kbox_d3d_perf_enabled()` instead of `y2kbox_d3d_perf_enabled() || d3d8_trace_enabled()`, so enabling D3D9 Trace without guest telemetry left `C:\y2kbox_d3d9_trace.txt` at 0 KB and never created `C:\y2kbox_d3d8_trace.txt`.
* **Implemented optimizations & fixes (`perf/igi2-fps-optimization`):**
  * **VMVGA DXVK dynamic VB + IB ring buffer & sparse-generation tracking (`hw/display/include/vmware_vga_dxvk.h`, `hw/display/vmware_vga_dxvk.c`, `hw/display/vmware_vga_vgpu9.c`):** Extended ring buffer upgrade (`4–8 MiB`, `64 MiB` total extra budget, threshold `2` overlaps) to both `VERTEX_BUFFER` and `INDEX_BUFFER`; replaced overlapping `flags=0` stalls and full-shadow copies with O(slice) sparse `D3DLOCK_NOOVERWRITE` ring advances + `StartIndex` ring-base offsetting; added strict-subset `d3d9_gen_populated[16]` tracking and pre-draw `vmsvga3d_dxvk_surface_ensure_buffer_populated()` (O(1) hit, in-place `NOOVERWRITE` backfill, or safe full-shadow fallback); fixed non-ring buffer `flags=0` trap recovery.
  * **x87 host-x87 JIT trampolines & helper fast paths (`include/tcg/tcg-op-common.h`, `target/i386/helper.h`, `target/i386/tcg/fpu_helper.c`, `target/i386/tcg/translate.c`, `tcg/x86_64/tcg-target-hx87.c.inc`):** Added 14 x86_64 native host-x87 JIT trampolines (`FIADDL`, `FIMULL`, `FISUBL`, `FISUBRL`, `FIDIVL`, `FIDIVRL`, `FCOMS`, `FCOMPS`, `FCOML`, `FCOMPL`, `FICOML`, `FICOMPL`, `FCOM_ST0_STN`, `FCOMP_ST0_STN`) and hardware x87 fast paths for `HELPER(fist_ST0)`, `HELPER(fistl_ST0)`, `HELPER(fistll_ST0)`, and replaced the 102-division loop in `x87_trig_eval_128` (`fsin`/`fcos`/`fsincos`/`fptan`) with a division-free Q0.128 Taylor Horner + `__uint128_t` multiply + single-branch `sin`/`cos` evaluation (6.1× faster for `fsin`/`fcos`, 2.9× faster for `fsincos`/`fptan`, 100% bit-exact between Fast and SoftFloat).
  * **Direct3D 8.1 tracing fix (`xp/guest-tools/y2kbox_gpu.c`, `xp/guest-tools/y2kbox_d3d_perf.c`, `xp/guest-tools/test_d3d_perf.c`):** Log `Direct3DCreate8` API redirect into `C:\y2kbox_d3d9_trace.txt`, attach D3D8 hooks in trace-only mode without emitting telemetry RPCI when perf telemetry is off, and unconditionally log `CreateDevice(d3d8)` parameters into `C:\y2kbox_d3d8_trace.txt`.
  * **Regression verification (`xp/bench/test_vmsvga_buffer_ring.c`, `xp/bench/run_concurrency_verify.sh`):** Added deterministic & 30,000-step seeded state-machine verifier covering `sid=12`/`sid=5`/`sid=6` patterns, strict-subset populated-range invariants, untouched-offset backfill, IB `StartIndex` alignment, and non-ring recovery under `-O2 -Wall -Wextra -Werror`, ASan/UBSan, and TSan.
* **Owner Windows XP After-Validation (PR #50 build — zero regressions, performance improved across the board across games):**
  * **Scene 1 (`y2kbox-log-20261221-154340` → `y2kbox-log-20261221-185621`, 5.0 s, 1024×768):**
    * **FPS:** `10.40 FPS` (`52` frames, `802.2` draws/frame) → **`15.00 FPS`** (`75` frames, `811.8` draws/frame) = **`+44.2%` FPS** (`+45.9%` total draws: `41,716` → `60,884`).
    * `dxvk.upload_buffer_lock_flags_zero`: `19,405` (`1,004.5 ms`) → **`0` (`0.0 ms`, `-100%`)**; `dxvk.upload_buffer_lock_overlap`: `19,405` → **`0`**.
    * `vmvga.d3d9_draw_resource`: `1,055.0 ms` → **`62.5 ms` (`-94.1%`, `16.9×` faster)**; `vmvga.fifo_run`: `2,723.3 ms` → **`1,308.8 ms` (`-51.9%`)**; `tcg.pio_in`: `1,469.7 ms` → **`644.2 ms` (`-56.2%`)**.
    * `os_dll` waits: `26.9%` (`nvd3dumx.dll+0x1846c0` `8.78%`, `ZwWaitForSingleObject` `7.18%`) → **`8.3%`**; `x87_trig_helper`: `3.37%` (`84` samples, #6) → **`0.44%` (`11` samples, #14 — ~`11×` lower per frame)**.
  * **Scene 2 (`y2kbox-log-20261221-154546` → `y2kbox-log-20261221-185732`, 5.0 s, 1024×768):**
    * All targeted host & x87 bottlenecks dropped sharply: `dxvk.upload_buffer_lock_flags_zero` `2,711` (`144.0 ms`) → **`0` (`0.0 ms`, `-100%`)**, `dxvk.upload_buffer_lock_discard` `828` (`10.5 ms`) → **`97` (`0.17 ms`, `-98.4%`)**, `vmvga.d3d9_draw_resource` `191.8 ms` → **`30.3 ms` (`-84.2%`)**, `vmvga.fifo_run` `947.1 ms` → **`598.9 ms` (`-36.8%`)**, `tcg.pio_in` `481.6 ms` → **`295.8 ms` (`-38.6%`)**, `qemu_c` `17.7%` → **`12.7%` (`-5.0 pp`)**.
    * `fsub_ST0_FT0` (`1.08%`), `fcomp_ST0_STN` (`1.04%`), `x87_trig_helper` (`0.84%`), `fcomps_ST0` (`0.64%`), and `parts128_round_to_int_normal` (`0.72%`) all vanished from the top ranks; `fistll_ST0` dropped from `~2.12%` (including SoftFloat callees) to `0.68%` (no SoftFloat callees).
    * Raw capture `df` read `48` (`9.60 FPS`, `9,9,8,11,11`) vs `56` (`11.20 FPS`) due to heavier scene load during the capture (`draws/frame` rose `653.7` → `696.2` [`+6.5%`], guest loop `0x005da700..0x005da800` nearly tripled from `5.69%` to `16.13%` of wall samples, and `tb_gen` spiked to `1276/1067` in `sec=0..1`).
  * **Guest Tools note (updated after owner re-test):** Owner confirmed `C:\y2kbox_d3d9_trace.txt` remained 0 KB for I.G.I.-2 on `b93b830` even after uninstalling and reinstalling the updated `y2kbox-tools.iso` (while other games traced normally). Follow-up hook coverage (`GetProcAddress`, `CreateWindowExA/W`, safe PE IAT fallback, and one-shot `attach_diag` logging) is tracked in T38 below.
* **DoD:** Hosted Linux + Windows CI 100% green (`linux`, `windows`, `x87verify`, `sseverify`, `Windows XP Guest Tools`, `cpuburn-test` Linux + Windows) and owner Windows XP validation confirmed zero regressions and broad cross-game performance gains. Further CPL3 JIT / `fistll_ST0` trampoline / `memset` optimizations deferred to follow-up PR.
## T38 (P1) I.G.I.-2: Covert Strike FPS optimization Part 2 & Guest D3D trace diagnostics — 🟡 IN PROGRESS (PR pending owner XP validation)
* **Post-PR-#50 baseline captures (1024×768, 5.0 s, Pentium 4 Northwood / Windows XP / DXVK):**
  * **Scene 1** (`logs/captures/y2kbox-log-20261221-185621.log.gz`, `15.00 FPS`, `75` frames): `73.2%` TCG JIT, `14.1%` QEMU C, `8.3%` OS/driver. Remaining non-logging bottlenecks: x87 C-helper calls (`fistll_ST0`, `fsts_mem` + `probe_access`, `ftst`/`fcompp`/`fucom*`/`fcomi*`) and SSE FP C-helper transitions (`mulps_xmm` et al.) plus DXVK disjoint ring-wrap full-shadow over-copies.
  * **Scene 2** (`logs/captures/y2kbox-log-20261221-185732.log.gz`, `9.60 FPS`, `48` frames): `79.9%` TCG JIT, `12.7%` QEMU C, `7.4%` OS/driver. DXVK disjoint ring-wraps copied full `surface->d3d9_length` (`93.2 MB` across `97` `DISCARD` locks vs `~19.3 MB` actual uploaded slices = `~73.9 MB` wasted shadow copies).
* **Implemented optimizations & diagnostics (`perf/igi2-fps-optimization-part2`):**
  * **Expanded host-x87 JIT trampolines (`include/tcg/tcg-op-common.h`, `tcg/x86_64/tcg-target-hx87.c.inc`, `tcg/x86_64/tcg-target.c.inc`, `target/i386/tcg/translate.c`, `target/i386/tcg/fpu_helper.c`):** Added 14 more register-preserving native x87 trampolines (`FTST`, `FCOMPP`, `FUCOM_ST0_STN`, `FUCOMP_ST0_STN`, `FUCOMPP`, `FCOMI_ST0_STN`, `FCOMIP_ST0_STN`, `FUCOMI_ST0_STN`, `FUCOMIP_ST0_STN`, `FIST`, `FISTL`, `FISTLL`, `TRY_FSTS`, `TRY_FSTL`). `TRY_FSTS`/`TRY_FSTL` preserve `#PF` fault-restart atomicity by requiring sticky `PE` before native conversion (with an unconditional signed-zero fast path) and storing to guest memory before updating `env->fpus.C1` or popping the x87 stack.
  * **Register-preserving host SSE2/AVX JIT trampolines & SSE2 `div`/`sqrt` helper fast paths (`tcg/x86_64/tcg-target-hsse.c.inc`, `target/i386/tcg/emit.c.inc`, `target/i386/tcg/fpu_helper.c`, `target/i386/ops_sse.h`):** Added 16 `hsse_try` trampolines (`ADD/SUB/MUL/DIV × PS/SS/PD/SD`) for legacy 128-bit SSE/SSE2 instructions (`d == v`), preserving all host GPRs and full 256-bit YMM registers when AVX is present (`use_avx=true`), returning `EAX=1` on fast-path completion or `EAX=0` to fall through to the existing C helper (keeping `GETPC()` inside the real TB for exact `#XM` delivery). Added `Y2KBOX_NO_HSSE_JIT` kill-switch (also disabled under `Y2KBOX_NO_SSE_FAST=1`) and native SSE2 fast paths for `divps/divpd/divss/divsd` and `sqrtps/sqrtpd/sqrtss/sqrtsd` in `ops_sse.h`.
  * **DXVK disjoint ring-wrap sparse `DISCARD` (`hw/display/vmware_vga_dxvk.c`, `xp/bench/test_vmsvga_buffer_ring.c`):** Switched disjoint ring-wrap (`!inflight_overlaps && abs_off + size > host_len`) on upgraded ring buffers from full-shadow `DISCARD` (`d3d9_length` bytes) to sparse `DISCARD` copying only `[offset, offset + size)`, matching the existing overlap ring-wrap path and relying on `d3d9_gen_populated` on-demand backfill for untouched ranges. Added `test_disjoint_ring_wrap_sparse_discard` regression test.
  * **Guest D3D trace hook expansion & diagnostics (`xp/guest-tools/y2kbox_gpu.c`):** Added `kernel32!GetProcAddress` hooking (`Direct3DCreate8`/`Direct3DCreate9`/`DirectDrawCreateEx`), safe main-module PE IAT fallback (`try_patch_main_iat`), `user32!CreateWindowExA/W` late retry + one-shot `attach_diag` trace output, `ntdll!LdrLoadDll` hooking (bit 9 = `0x200`, catching `LoadLibraryExW`/COM/DRM DLL loads after owner `a99cef7` trace showed `hooks=0x1F7` with `LoadLibraryExW` hotpatch rejected), `DirectDrawCreateEx` logging + gfx re-check + `IDirectDraw7::QueryInterface(IID_IDirect3D7/3)` one-shot tracing, and one-shot `Direct3DCreate8 hooked` logging without any invasive guest-memory scanning.
  * **T37-aligned SSE2/AVX & PR #50/PR #53 Host-x87 CI verification gates (`xp/sseverify/`, `xp/x87verify/`, `xp/fpuverify/`, `xp/cpuburn/`, `tcg/x86_64/tcg-target-hx87.c.inc`, `docs/HANDOFF.md`):**
    * **SSE2/AVX (`xp/sseverify/`, `xp/fpuverify/`, `xp/cpuburn/`):** Added directed & randomized `PE=1` safe-band + fallback-boundary cases for `DIV*`/`SQRT*` (independent SplitMix64 stream preserving all 118 other op hashes in `intel_f6_m85_s7_xeon8273cl_ci.json`), expanded `run_sse_verify.sh` Stage 2a from 12 to all 20 native ops (`hsse_jit_fast > 0` on all 16 `ADD/SUB/MUL/DIV` ops, `sse_fast > 0` / `hsse_jit_fast == 0` on the 4 `SQRT` ops), added `Y2KBOX_NO_HSSE_JIT=1` (`sse2_no_jit`) + `hsse_jit_enabled`/`hsse_jit_fast` checks to Stage 0/2/2b and `run_fpu_verify.sh` 4-config matrix, and extended `run_cpuburn.py`.
    * **Host-x87 PR #50 + PR #53 (`xp/x87verify/`, `tcg/x86_64/tcg-target-hx87.c.inc`):** Added `X87_CASE_WARM_HX87_JIT` (`1+1=2`, zero architectural side effects) + `--extract-op ... --warm-jit` so `run_x87_verify.sh` Stage 2a explicitly gates **36 individual ops** covering every PR #50 and PR #53 host-x87 JIT trampoline generator (`fadd_m32`, `fsub_m64`, `fmul_m32`, `fdiv_m64`, `fadd_st0_st1`, `fmul_st1_st0`, `fdivp_st1_st0`, all 6 `fi*_m32`, all 6 `fcom*_m*`/`ficom*_m32`, `fcom_st1`, `fcomp_st1`, `ftst`, `fcompp`, `fucom*`, `fcomi*`, `fucomi*`, `fist_m16`, `fist_m32`, `fistp_m64`, `fst_m32`, `fst_m64`, `seq_fldcw_toggle_chain`) asserting `hx87_jit_fast > 0`, `hx87_fast > 0`, `sse_fast == 0`, and bit-exactness vs SoftFloat; added `hx87_emit_try_fst` signed-zero counter accounting; and added Stage 2b full-corpus `Y2KBOX_NO_HX87_JIT=1` C-helper hardware fast-path verification (`hx87_jit_fast == 0`, `hx87_fast > 0`, bit-exact vs SoftFloat).
    * **Governance (`docs/HANDOFF.md`):** Added mandatory T37 CI Verification Expansion Rule requiring all future TCG/CPU/FPU optimizations to expand automated CI gates alongside the optimization rather than relying on local verification alone.
* **Owner `a99cef7` Windows XP Scene 1 & guest-trace results (`logs/captures/y2kbox-log-20261222-131734.log.gz` vs PR #50 `185621`):**
  * **Guest trace (`C:\y2kbox_d3d9_trace.txt`):** Non-empty (1 KB) for the first time on I.G.I.-2, logging `[pid=1016 ~e5d141.tmp]` (SafeDisc) and `[pid=1000 igi2.exe] attach_diag hooks=0x1F7 ...` + `DirectDrawCreateEx() -> hr=0x00000000 obj=0016aea8`, confirming `LoadLibraryExW` (bit 3) failed hotpatching and `Direct3DCreate8` was not yet intercepted (0 `TELEM` lines) — addressed by the `ntdll!LdrLoadDll` + `IDirectDraw7::QueryInterface` follow-up above.
  * **Performance counters:** `dxvk.upload_buffer_copy` dropped `-48.9%` (`5.32 -> 2.72 ms`), `dxvk.upload_buffer_lock_discard` dropped `-61%` (`0.54 -> 0.21 ms`, `10.82 -> 7.20 MB`), `dxvk.upload_buffer_flush` dropped `-15.2%` (`53.59 -> 45.43 ms`), `target_i386_helper_fsts_mem` (`0.36%`) and `probe_access` (`0.32%`) disappeared from Top 25, and `[TCG_JIT_CPL0]` dropped `-3.3 pp` (`16.04% -> 12.73%`). However, raw FPS in that single capture was `14.40 FPS` (`72` frames, `52,785` draws = `733/f`) vs PR #50's `15.00 FPS` (`75` frames, `60,884` draws = `812/f`), accompanied by `+97.2 ms` in `vmvga.screen_target_async_poll` (`60.56 -> 157.77 ms`), higher `NtWaitForAlertByThreadId` (`1.40% -> 2.36%`), and ~15–20% higher host per-call latency across unrelated subsystems (`vmvga.d3d9_draw_validate` `5.49 -> 6.46 µs/draw`, `tcg.cpu_interrupt` `14.85 -> 26.39 ms`). Re-capture after the refreshed guest tools (`y2kbox-tools.iso`) to verify both `LdrLoadDll`/`Direct3DCreate8`/`TELEM` and multi-run FPS variance.
* **Verification & status:** Local `x87_verify` (`-Wall -Wextra -Werror`, `--extract-op --warm-jit`), `sse_verify`, `run_concurrency_verify.sh`, `test_guest_tools.py`, and `test_run_cpuburn.py` passed; hosted CI (`build` Linux+Windows+`cpuburn-test`, `x87-fpu-verification`, `sse-sse2-verification`) verification in progress on PR #53.
