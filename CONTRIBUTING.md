# Contributing to Y2KBox

Thanks for your interest in contributing to Y2KBox.

## Contribution workflow

Agent-authored and external contributions use focused branches and pull
requests targeting `main`. Direct pushes by coding agents are permitted only
when the repository owner explicitly authorizes them for a specific task;
general authorization to work on Y2KBox is not direct-push authorization.
The owner reviews and merges agent pull requests.

1. **Discuss substantial work first.** For a tracked task, coordinate with a
   maintainer before starting so work is not duplicated or in conflict with
   current priorities. Do not edit the shared task queue directly unless a
   maintainer asks you to.
2. **Use a feature branch.** Work in a fork or, if you have been granted write
   access, a dedicated branch in the repository. Keep the branch focused on one
   logical change.
3. **Open a pull request against `main`.** Explain the problem, the approach,
   relevant task or issue, compatibility impact, and the tests performed.
   Include screenshots or logs when they materially help review.
   Keep diagnostic evidence separate from source changes. If logs, guest traces,
   or screenshots are needed for review, add the relevant files to the separate
   [Y2KBox-logs repository](https://github.com/AhayriSG/Y2KBox-logs), organized by
   game/application and issue, and link them from the pull request. Historical
   captures from the former `logs/captures/` directory are in its [`old/` archive](https://github.com/AhayriSG/Y2KBox-logs/tree/main/old).
4. **Let GitHub Actions validate the proposed change.** Required PR checks must
   pass before merging. If a check fails, investigate and fix it rather than
   treating unrelated or pre-existing failures as approval.
5. **Review the build artifacts when applicable.** For code or build-system
   changes, maintainers should inspect the Linux and Windows artifacts produced
   by CI and run relevant smoke or functional tests. A successful compile alone
   is not sufficient evidence that the emulator works correctly.
6. **Wait for maintainer review and merge.** Contributors should not merge their
   own PRs unless a maintainer has explicitly granted that responsibility.

## Compatibility investigations and verification improvements

When investigating a game or application problem, start with the
[Y2KBox Diagnostics Guide](docs/DIAGNOSTICS.md#investigating-graphics-and-performance-issues).
It covers the host-side captures, Guest Tools, guest-side Direct3D and
DirectDraw traces, and a repeatable investigation workflow.

An investigation does not have to produce an immediate fix. If the available
evidence is insufficient, improving the tools that produce or validate that
evidence is a valuable contribution:

- **Improve diagnostics.** Extend host Detailed capture or guest-side D3D8,
  D3D9, and DirectDraw tracing when an investigation needs missing events,
  timings, identifiers, counters, or cross-layer context. Keep instrumentation
  bounded and avoid significant overhead or changes to the behavior being
  investigated.
- **Improve automated verification.** Add targeted regression tests and CI
  stages when a failure exposes an uncovered behavior, an ambiguous result, or
  a gap in existing coverage. Prefer deterministic tests where possible, with
  appropriate stress, sanitizer, platform, or hardware-reference coverage for
  the behavior being verified.
- **Use the evidence to guide the next step.** Reproduce the issue with improved
  diagnostics, then use the resulting evidence to fix the defect or refine the
  verification. A test passing without exercising the relevant path is not
  sufficient proof.

Diagnostic instrumentation and CI verification serve different purposes:
diagnostics help explain what happened during a real guest run, while CI tests
check defined behavior repeatedly and guard against regressions. Improving
either—or both—can move an unresolved compatibility investigation forward.

## CI and artifact expectations

The GitHub Actions workflow builds and packages Linux and Windows artifacts
for changes that trigger the platform jobs. Documentation-only changes may run
only the lightweight change-detection job; in that case, platform build jobs
are intentionally skipped and no binary artifacts are expected.

For changes affecting source code, build configuration, packaging, or runtime
behavior, check that the relevant Linux and Windows jobs ran and passed. Review
the uploaded artifacts and test the affected platform paths where practical.
Linux product validation uses KVM; Windows product validation uses TCG. A CI
build or smoke test does not by itself prove Windows XP guest compatibility,
visual correctness, or performance.

Treat artifacts from pull requests as untrusted executables. Inspect their
provenance and test them in an isolated environment; do not expose personal
files, credentials, or sensitive host resources to an untrusted build.

## Quality expectations

- Keep pull requests focused and reasonably small.
- Preserve existing project constraints documented in `AGENTS.md`,
  `HANDOFF.md`, and the relevant task file under `docs/tasks/`.
- Add or update tests when practical, and describe any validation that could
  not be performed.
- Do not claim tests, builds, or runtime behavior passed unless you observed
  the result.
- Do not force-push shared branches or rewrite shared history.
- Ask before broad refactors or changes that alter the supported guest,
  host, device, or graphics architecture.

Maintainers may merge a contribution only after reviewing the diff, required CI
checks, relevant build artifacts, and any additional runtime evidence warranted
by the risk and scope of the change.

## Specialized CPU verification contributions

Most compatibility investigations do not require changes to CPU emulation or the CI verification system. If evidence points to a CPU-emulation issue—particularly under **Windows TCG**—a contributor can work with a coding agent on targeted CI-only test coverage.

Relevant verification areas include:

- x87/FPU verification
- MMX verification
- SSE/SSE2 verification
- Unified x87/MMX/SSE/SSE2 extended verification
- **CPUBurn strict verification** (cpuburn-test), covering CPU-emulation stability under sustained workloads across supported execution modes

Y2KBox also has a separate **SVGA FIFO, BQL, and SDL2 concurrency verification** stage:

- **Layer A:** Unit and model verification
- **Layer B:** Stress testing
- **Layer C:** AddressSanitizer (ASan) and UndefinedBehaviorSanitizer (UBSan)
- **Layer D:** ThreadSanitizer (TSan) and multi-seed verification

These tests belong in the CI verification system. Do not add unnecessary runtime checks or change the normal user's configuration just to expand verification coverage. CPU and concurrency changes must follow the mandatory requirements in the repository's agent/developer guidance and pass the required CI stages.

### Physical Pentium 4 Northwood reference testing

If you own or can access a physical Pentium 4 Northwood system with a 32-bit Windows XP installation, you may be able to help establish a hardware reference for Y2KBox's xp-p4 CPU target.

GitHub-hosted runners provide modern x86 host CPU references, but they do not provide a physical Pentium 4 Northwood. The existing CI reference command therefore reports the physical Northwood reference as unavailable/not executed.

A hardware contribution would involve running the relevant x87/FPU, SSE/SSE2, MMX, and unified x87/MMX/SSE/SSE2 extended verification tests on the actual Northwood system, then contributing the resulting reference data and verification support through a pull request. Clearly document the physical system and test provenance; emulator-generated results are not a substitute for a physical hardware reference.
