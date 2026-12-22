#!/usr/bin/env python3
"""Validate required Y2KBox handoff files at Claude Code Stop.

WORKLOAD_ACTIVE_SESSION.md is a concise, replaceable handoff, not a rolling
session archive. This hook deliberately does not require numbered session
entries, mutate the handoff, or compare it with WORKLOG session numbers.
"""
from __future__ import annotations

import json
import os
import re
import sys
from pathlib import Path

ROOT = Path(os.environ.get("CLAUDE_PROJECT_DIR", Path(__file__).resolve().parent.parent))
WORKLOG = ROOT / "docs" / "WORKLOG.md"
ACTIVE = ROOT / "docs" / "WORKLOAD_ACTIVE_SESSION.md"

WORKLOG_HEADING = re.compile(r"^#{2,3}\\s+Session\\s+\\d+\\b", re.IGNORECASE)
REQUIRED_ACTIVE_HEADINGS = (
    "# Y2KBox active session context",
    "## Current project baseline",
    "## Current investigations and next actions",
)


def stop(message: str) -> int:
    # Claude Code Stop hooks understand this decision and keep the session open.
    print(json.dumps({"decision": "block", "reason": message}))
    return 0


def main() -> int:
    if not WORKLOG.is_file() or not ACTIVE.is_file():
        return stop(
            "Session handoff incomplete: docs/WORKLOG.md or "
            "docs/WORKLOAD_ACTIVE_SESSION.md is missing."
        )

    worklog_text = WORKLOG.read_text(encoding="utf-8")
    active_text = ACTIVE.read_text(encoding="utf-8")

    if not any(WORKLOG_HEADING.match(line) for line in worklog_text.splitlines()):
        return stop(
            "No session headings found in docs/WORKLOG.md; check the session "
            "heading format before ending the session."
        )

    missing = [heading for heading in REQUIRED_ACTIVE_HEADINGS if heading not in active_text]
    if missing:
        return stop(
            "docs/WORKLOAD_ACTIVE_SESSION.md is missing required handoff structure: "
            + ", ".join(missing)
            + ". Restore its concise current-state and resume sections before ending."
        )

    return 0


if __name__ == "__main__":
    sys.exit(main())
