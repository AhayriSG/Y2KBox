# Y2KBox Agent Guidelines

Y2KBox is a downstream QEMU fork for 32-bit Windows XP guests on x86-64-v3
Windows and Linux hosts. Linux product runtime is KVM-only; Windows product
runtime defaults to TCG, with an experimental WHPX opt-in for explicit A/B
testing. VMVGA is the sole display/3D path.

## Source of truth

- `docs/HANDOFF.md`: owner-approved architecture, constraints, and durable decisions.
- `docs/TASKS_INDEX.md` and `docs/tasks/Txx.md`: task overview and individual task files. The task file's plain-text `Status:` field is authoritative; the index mirrors status for navigation.
- `docs/WORKLOAD_ACTIVE_SESSION.md`: concise recent-session context.
- `docs/WORKLOG_INDEX.md`: navigation to relevant historical evidence.
- `docs/WORKLOG.md`: append-only chronological record; never load it all by default.
- Current source and tests: verify implementation claims against these, not just
  old notes. Claude Code's configured status hook reports pushed CI/Codacy results
  on a later prompt. Other agents must not assume that hook is available; the owner
  or a later session reviews their pushed results.

If sources conflict, do not silently choose the convenient version. Check current
code and the latest owner decision, then correct the stale document.

## Cross-agent continuity

The owner may switch between Claude, Gemini, Codex, or another coding agent
sequentially as sessions expire or tasks change. This is a supported normal
workflow: treat `AGENTS.md`, `docs/HANDOFF.md`, `docs/TASKS_INDEX.md`, `docs/tasks/`,
`docs/WORKLOAD_ACTIVE_SESSION.md`, and `docs/WORKLOG.md` as the shared durable state.
Do not assume another provider's private conversation or runtime memory is
available. On takeover, resume from the recorded task status and exact
`Resume here:` instruction; do not repeat completed work or full onboarding
unless the repository state is genuinely unclear. Before handing off, record
all meaningful progress and the next action using the checkpoint procedure.
The default agent workflow is one active agent at a time; concurrent agents
must explicitly coordinate task claims and avoid overlapping edits. Agent-authored
changes use a focused task branch and pull request by default. Direct pushes to
`main` require explicit owner authorization for that specific task.

## Fresh-session onboarding (token-efficient)

For a genuinely new agent runtime/sandbox:

1. Read this file.
2. Read only `docs/HANDOFF.md` sections 0-3 for onboarding, project constraints,
   current state, and code map. Read deeper sections only when the task needs them.
3. Read the task overview in `docs/TASKS_INDEX.md`, then only the complete
   individual file for the task being claimed or continued under `docs/tasks/`.
   Do not load unrelated task files.
4. Read `docs/WORKLOAD_ACTIVE_SESSION.md` and `docs/WORKLOG_INDEX.md`.
5. Use the index to open only relevant `docs/WORKLOG.md` session sections. Search
   specific terms/headings if the index does not cover the topic. Never read the
   full worklog by default.

Before changing code, inspect the relevant source and tests. Historical notes are
evidence and rationale, not proof that the current tree still behaves that way.

For later prompts in the same runtime, do not repeat onboarding. After context
compaction, recover from the active-session summary and the relevant task/handoff
sections; do not restart the full-history read.

## Repository workflow

- **Agent-authored changes:** use one focused task branch and submit a pull
  request targeting `main`. Do not create extra or stacked branches/PRs.
  The owner reviews the diff and relevant CI results/artifacts and handles the
  merge. Do not bypass required checks or merge your own PR.
- **Direct-push exception:** an agent may push directly to `main` only when the
  owner explicitly authorizes direct pushes for that specific task. General
  authorization to research or modify the repository is not direct-push
  authorization. Never force-push or rewrite shared history.
- **External contributors:** use a fork or an authorized feature branch and
  follow `CONTRIBUTING.md`; do not push directly to `main`, bypass required CI,
  or merge your own contribution.
- Claim or coordinate task ownership before starting and follow the claim/update
  protocol in `docs/TASKS_INDEX.md` and the relevant individual task file. Coordinate overlapping work before editing shared
  task or handoff files.
- Before creating or updating a task branch, fetch the latest `main` and the
  exact target file(s). Reconcile concurrent changes rather than overwriting
  them; keep the PR based on the current project state.
- Keep implementation and documentation history separate: commit code changes
  in an implementation commit, then put **all modified `.md` files for that
  task into one combined documentation commit**. Never split the Markdown
  documentation updates for a task across multiple commits. For documentation-
  only tasks, use a single documentation commit.
- Commit small, coherent, safe checkpoints proactively. Never knowingly submit
  broken or internally inconsistent changes.
- Before pausing: push the latest safe recoverable state to the task branch; set
  the task to `PAUSED` only when genuinely paused or blocked, with a precise
  `Resume here:` note; append completed work, evidence, and unresolved issues
  to `docs/WORKLOG.md`. Refresh `docs/WORKLOAD_ACTIVE_SESSION.md` only if the
  next-session immediate focus or resume instructions materially change. If no
  safe checkpoint exists, leave it unpushed and document recovery steps.
- Update `docs/HANDOFF.md` only for durable decisions, constraints, or important
  current-state facts. Update `docs/WORKLOG_INDEX.md` when a new historical topic
  deserves navigation. `README.md` is user-facing project documentation; do
  not assume it contains a task-status table.

## Build, tests, and CI

- **Standing local-build authorization — Gemini 4 Neon only:** Gemini 4 Neon
  may perform ordinary local QEMU configure/build and the relevant standard
  functional checks in its sandbox as part of validating its own changes. This
  is an owner-approved, model-specific exception, not a general permission for
  Gemini CLI, other Gemini models, Claude, Codex, or other agents. Do not infer
  that another agent inherits it. Use the repository's established build
  configuration and avoid unnecessary clean/full rebuilds when an incremental
  build or targeted check is sufficient.
- **All other agents:** do not run QEMU configure/build commands (`./configure`,
  `make`, or `ninja`) in the sandbox unless the owner explicitly authorizes
  that work for the current task.
- **Standing benchmarking/A-B authorization — Gemini 4 Neon only:** Gemini 4
  Neon may run the repository's established performance benchmark scripts and
  controlled A/B experiments (including `xp/bench/run.sh` and
  `xp/bench/perf.py`) when they are relevant to validating its own changes.
  This is a separate owner-approved, model-specific exception; it does not
  extend to Gemini CLI generally, other Gemini models, Claude, Codex, or other
  agents. Do not infer that another agent inherits it.
- Keep benchmark runs purposeful and bounded: use the established methodology,
  preserve comparable before/after results and configuration, avoid needless
  repetitions or unnecessarily long campaigns, and report the exact commands,
  workload, and results. Treat noisy or incomparable measurements as
  inconclusive rather than claiming a speedup. Any agent other than Gemini 4
  Neon still needs explicit owner authorization for performance benchmarks or
  A/B experiments.
- GitHub Actions remains the authoritative shared Linux/Windows build and CI
  result. A local build/test result is supplementary evidence, not CI status.
  Report the exact local configuration, commands, and checks run; distinguish
  local success/failure from GitHub Actions, and never claim CI passed based on
  local results. Do not push knowingly broken or internally inconsistent code.
- Markdown-only commits intentionally run only the lightweight CI change-
  detection job. Linux and Windows build/test jobs are skipped. Any non-`.md`
  change and manual `workflow_dispatch` run the normal platform jobs.
- After pushing, finish the turn immediately. Do not wait for or poll GitHub
  Actions or Codacy. Claude's configured status hook reports results on a later
  prompt; Gemini/Codex sessions should likewise end without polling and let the
  owner or a later session review the result.
- Never claim a test passed, a build compiled, or behavior works unless that
  result was actually observed. A green CI run proves only the checks it ran;
  it does not prove XP guest behavior, visual correctness, or performance gains.
- For x87 changes, preserve and run the differential check
  `xp/bench/x87cmp.sh` through the authorized workflow.

## AI-assisted contribution scope

The Y2KBox repository owner (`AhayriSG`) may explicitly authorize AI agents to
research, design, implement, modify, test, and document changes in this
repository, including core features and performance optimizations. This general
authorization permits work on the repository; it does **not** authorize direct
pushes to `main`. Agent-authored changes use the task-branch and pull-request
workflow above unless the owner explicitly authorizes a direct push for the
specific task. The owner reviews and merges the pull request.

This authorization applies **only** to `AhayriSG/Y2KBox`. It does not override
upstream QEMU policy, authorize AI-generated contributions to upstream QEMU, or
grant permission to contribute to another repository. Any upstream contribution
must independently follow that project's current rules.

## Security

Before classifying a potential vulnerability, read
[QEMU's security-boundary documentation](https://www.qemu.org/docs/master/system/security.html) to determine whether it
falls within QEMU's security boundary.

Potential vulnerabilities must not be reported as normal public GitLab work
items. Follow the confidential procedure at
https://www.qemu.org/contribute/security-process/ instead.

Not every crash, assertion failure, or buffer overrun is a security
vulnerability. The relevant distinction is whether the issue can be exploited
in the virtualization use case to break guest isolation. If unsure, follow the
linked security documentation.
