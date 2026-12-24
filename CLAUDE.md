# Claude Code — Y2KBox

The shared, cross-agent repository policy lives in `AGENTS.md`; the Claude
rule `.claude/rules/agents-md.md` imports it. Follow that file as the
canonical source for project constraints, session onboarding, task claims,
safe checkpoints, build/CI policy, and verification.

This file contains only Claude Code-specific integration notes. Do not copy
shared policy here; update `AGENTS.md` instead.

## Claude hooks

Configured in `.claude/settings.json`:

- `UserPromptSubmit`: `scripts/session_status.sh` reports GitHub Actions and
  the CI result for an unverified pushed HEAD plus a separate Codacy
  main-branch issue baseline. Codacy is not queried for the current HEAD or PR.
  It is silent after that HEAD's completed result has been reported.
- `SessionStart` with matcher `compact`: runs the same status check after
  context compaction. Recover project context from
  `docs/WORKLOAD_ACTIVE_SESSION.md` and the relevant `docs/HANDOFF.md`/`docs/TASKS_INDEX.md`
  sections; do not restart full onboarding or reread the worklog.
- `Stop`: runs `scripts/maintain_active_session.py`. The agent must append the
  complete new session to `docs/WORKLOG.md`. Update the relevant `docs/tasks/Txx.md` and its status row in `docs/TASKS_INDEX.md` when task status or resume instructions change, and refresh `docs/WORKLOAD_ACTIVE_SESSION.md`
  only when the next-session immediate focus or resume instructions materially
  change. The hook checks required handoff files and structure; it does not require
  numbered session entries, roll a ten-session window, or modify either document.
  Actual Claude Code Stop-hook execution requires runtime testing; source
  inspection alone does not verify that the hook works. Never rewrite or prune
  `docs/WORKLOG.md`.

After pushing, finish the turn. Do not manually wait for or poll CI/Codacy;
the status hook reports the result on a later prompt.

## Local secrets

- Never hardcode secrets. `CODACY_API_TOKEN` and optional `GITHUB_TOKEN` are
  read from the environment only.
- `.claude/settings.local.json` and `.env*` are git-ignored. Never commit
  them or paste tokens into repository files or conversation output.
- Codacy API access is unavailable from the Claude sandbox network; its status
  check runs from the owner's machine.

## Safe repository operations

- Prefer the reproducible mechanical-removal scripts in `xp/strip/` for
  pruning work; inspect their effects and relevant checks before committing.
- Use `git revert` for reverting commits rather than whole-file restores.
  Before pushing, verify file identity carefully; in particular, check
  `head -1 docs/TASKS_INDEX.md docs/WORKLOG.md` if performing shell-based edits to avoid
  accidentally swapping similarly named files.
