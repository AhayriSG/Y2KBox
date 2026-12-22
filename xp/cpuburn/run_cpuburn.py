#!/usr/bin/env python3
"""Y2KBox independent CPU verification prototype runner & parser for cpuburn-test.

Boots a reproducibly built solskogen/cpuburn-test 1.44 MiB accuracy-mode floppy
image under Y2KBox qemu-system-i386 (-cpu xp-p4, single vCPU, no guest OS, no
hard disk), captures raw COM1 115200-baud serial output and Y2KBOX_FP_PATH_STATS,
validates deterministic completion (DONE + SUMMARY cross-check), and emits
machine-readable JSON and human-readable Markdown summaries without collapsing
FAIL, FAULT, SKIP, TIMEOUT, or INFRASTRUCTURE_ERROR outcomes.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import pathlib
import platform
import re
import socket
import subprocess
import sys
import time
from typing import Any

FIELD_RE = re.compile(r'(\w+)=("(?:[^"\\]|\\.)*"|\S+)')
DONE_RE = re.compile(r"(?m)^DONE\r?$")
FP_STATS_RE = re.compile(
    r"Y2KBOX_FP_PATH_STATS\s+"
    r"hx87_enabled=(\d+)\s+sse_fast_enabled=(\d+)\s+"
    r"hx87_fast=(\d+)\s+hx87_soft=(\d+)\s+"
    r"sse_fast=(\d+)\s+sse_soft=(\d+)"
    r"(?:\s+hx87_jit_enabled=(\d+)\s+hx87_jit_fast=(\d+))?"
    r"(?:\s+hsse_jit_enabled=(\d+)\s+hsse_jit_fast=(\d+))?"
)

MODE_PROFILES: dict[str, dict[str, Any]] = {
    "tcg-softfloat": {
        "accel": "tcg",
        "env": {
            "Y2KBOX_NO_HX87": "1",
            "Y2KBOX_NO_SSE_FAST": "1",
        },
        "expect_hx87_enabled": 0,
        "expect_sse_fast_enabled": 0,
        "description": "Y2KBox TCG SoftFloat baseline (native x87 and SSE2 fast paths disabled)",
    },
    "tcg-hx87": {
        "accel": "tcg",
        "env": {
            "Y2KBOX_NO_HX87": "0",
            "Y2KBOX_NO_SSE_FAST": "1",
        },
        "expect_hx87_enabled": 1,
        "expect_sse_fast_enabled": 0,
        "description": "Y2KBox TCG with native host-x87 fast path enabled (SSE2 fast path disabled)",
    },
    "tcg-combined": {
        "accel": "tcg",
        "env": {
            "Y2KBOX_NO_HX87": "0",
            "Y2KBOX_NO_SSE_FAST": "0",
        },
        "expect_hx87_enabled": 1,
        "expect_sse_fast_enabled": 1,
        "description": "Y2KBox TCG default configuration (native host-x87 and host-SSE2 fast paths enabled)",
    },
    "kvm": {
        "accel": "kvm",
        "env": {},
        "expect_hx87_enabled": None,
        "expect_sse_fast_enabled": None,
        "description": "Linux KVM hardware-assisted reference (requires /dev/kvm on host)",
    },
}


def unquote(value: str) -> str:
    if len(value) >= 2 and value[0] == value[-1] == '"':
        return re.sub(r"\\(.)", r"\1", value[1:-1])
    return value


def fields_of(line: str) -> dict[str, str]:
    return {k: unquote(v) for k, v in FIELD_RE.findall(line)}


def load_pin_file(path: pathlib.Path) -> dict[str, str]:
    pin: dict[str, str] = {}
    if not path.is_file():
        return pin
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        k, v = line.split("=", 1)
        pin[k.strip()] = unquote(v.strip())
    return pin


def load_workloads(path: pathlib.Path) -> dict[str, Any]:
    data = json.loads(path.read_text(encoding="utf-8"))
    selected: list[str] = []
    category_by_name: dict[str, str] = {}
    for cat, items in data.get("categories", {}).items():
        for name in items:
            if name in category_by_name:
                raise ValueError(f"Duplicate workload name in manifest: {name}")
            category_by_name[name] = cat
            selected.append(name)
    harness_injected = {
        entry["name"]: entry for entry in data.get("harness_injected", [])
    }
    return {
        "raw": data,
        "target_cpu": data.get("target_cpu", "xp-p4"),
        "selected": selected,
        "category_by_name": category_by_name,
        "categories": data.get("categories", {}),
        "harness_injected": harness_injected,
        "exclusions": data.get("exclusions", []),
    }


def detect_kvm_available() -> tuple[bool, str]:
    if platform.system() != "Linux":
        return False, f"KVM unavailable: host OS is {platform.system()} (Linux required)"
    dev = pathlib.Path("/dev/kvm")
    if not dev.exists():
        return False, "KVM unavailable: /dev/kvm does not exist on this host"
    if not os.access(dev, os.R_OK | os.W_OK):
        return False, "KVM unavailable: /dev/kvm exists but is not readable/writable"
    return True, "/dev/kvm accessible"


def collect_host_provenance() -> dict[str, Any]:
    sys_name = platform.system()
    cpu_model = platform.processor() or "unknown"
    vendor = "unknown"
    family: int | None = None
    model_id: int | None = None
    stepping: int | None = None
    hypervisor_present: bool | None = None

    if sys_name == "Linux" and pathlib.Path("/proc/cpuinfo").is_file():
        cpuinfo = pathlib.Path("/proc/cpuinfo").read_text(
            encoding="utf-8", errors="replace"
        )
        for line in cpuinfo.splitlines():
            if ":" not in line:
                continue
            key, val = [part.strip() for part in line.split(":", 1)]
            if key == "model name" and cpu_model in ("", "unknown", platform.machine()):
                cpu_model = val
            elif key == "model name" and val:
                cpu_model = val
            elif key == "vendor_id" and vendor == "unknown":
                vendor = val
            elif key == "cpu family" and family is None:
                try:
                    family = int(val)
                except ValueError:
                    pass
            elif key == "model" and model_id is None:
                try:
                    model_id = int(val)
                except ValueError:
                    pass
            elif key == "stepping" and stepping is None:
                try:
                    stepping = int(val)
                except ValueError:
                    pass
            elif key == "flags" and hypervisor_present is None:
                flags = set(val.split())
                hypervisor_present = "hypervisor" in flags
            if (
                vendor != "unknown"
                and family is not None
                and model_id is not None
                and stepping is not None
                and hypervisor_present is not None
            ):
                break
    elif sys_name == "Windows":
        cpu_model = os.environ.get("PROCESSOR_IDENTIFIER", cpu_model)

    is_northwood = bool(
        vendor == "GenuineIntel"
        and family == 15
        and model_id == 2
        and hypervisor_present is False
    )
    kvm_ok, kvm_reason = detect_kvm_available()
    provenance_note = (
        "Physical Intel Pentium 4 Northwood (Family 15 Model 2) bare-metal host"
        if is_northwood
        else "NOT physical Pentium 4 Northwood silicon (hosted/modern or virtualized runner; "
        "do not treat host execution as physical Northwood hardware validation)"
    )
    return {
        "os": sys_name,
        "release": platform.release(),
        "machine": platform.machine(),
        "python_version": platform.python_version(),
        "cpu_model": cpu_model,
        "cpu_vendor": vendor,
        "cpu_family": family,
        "cpu_model_id": model_id,
        "cpu_stepping": stepping,
        "hypervisor_flag_present": hypervisor_present,
        "is_physical_pentium4_northwood": is_northwood,
        "kvm_available": kvm_ok,
        "kvm_status": kvm_reason,
        "provenance_note": provenance_note,
    }


def parse_fp_path_stats(text: str) -> dict[str, int] | None:
    m = FP_STATS_RE.search(text)
    if not m:
        return None
    res = {
        "hx87_enabled": int(m.group(1)),
        "sse_fast_enabled": int(m.group(2)),
        "hx87_fast": int(m.group(3)),
        "hx87_soft": int(m.group(4)),
        "sse_fast": int(m.group(5)),
        "sse_soft": int(m.group(6)),
    }
    if m.group(7) is not None and m.group(8) is not None:
        res["hx87_jit_enabled"] = int(m.group(7))
        res["hx87_jit_fast"] = int(m.group(8))
    if m.group(9) is not None and m.group(10) is not None:
        res["hsse_jit_enabled"] = int(m.group(9))
        res["hsse_jit_fast"] = int(m.group(10))
    return res


def parse_serial_log(text: str) -> dict[str, Any]:
    lines = [ln.rstrip("\r") for ln in text.splitlines()]
    tests: list[dict[str, Any]] = []
    cur_details: list[str] = []
    cur_notes: list[str] = []
    build_info: list[dict[str, str]] = []
    boot_lines: list[str] = []
    cpu_lines: list[str] = []
    mem_lines: list[str] = []
    config: dict[str, str] = {}
    conformance: list[dict[str, str]] = []
    fpu_probe: dict[str, str] = {}
    control: list[dict[str, str]] = []
    probes: list[dict[str, str]] = []
    features: list[dict[str, str]] = []
    filters: list[dict[str, str]] = []
    fatal_lines: list[str] = []
    summary_line = ""
    summary_counts: dict[str, int] = {}

    for line in lines:
        if line.startswith("BUILD "):
            build_info.append(fields_of(line))
        elif line.startswith("BOOT "):
            boot_lines.append(line)
        elif line.startswith("CPU "):
            cpu_lines.append(line)
        elif line.startswith("MEM "):
            mem_lines.append(line)
        elif line.startswith("CFG "):
            config.update(fields_of(line))
        elif line.startswith("CONFORMANCE "):
            conformance.append(fields_of(line))
        elif line.startswith("FPUPROBE "):
            fpu_probe.update(fields_of(line))
        elif line.startswith("CONTROL "):
            control.append(fields_of(line))
        elif line.startswith("PROBE "):
            probes.append(fields_of(line))
        elif line.startswith("FEATURE "):
            features.append(fields_of(line))
        elif line.startswith("FILTER "):
            filters.append(fields_of(line))
        elif line.startswith("FATAL"):
            fatal_lines.append(line)
        elif line.startswith("SUMMARY "):
            summary_line = line
            for k, v in re.findall(r"(\w+)=(\d+)", line):
                summary_counts[k] = int(v)
        elif line.startswith("BEGIN ") or line.startswith("WORK phase=warmup "):
            cur_details = []
            cur_notes = []
        elif line.startswith("FAILDETAIL "):
            cur_details.append(line)
        elif line.startswith("NOTE "):
            cur_notes.append(line)
            if "fpu_probe " in line:
                fpu_probe.update(fields_of(line))
        elif line.startswith("TEST "):
            rec = fields_of(line)
            rec["raw_line"] = line
            if cur_details:
                rec["failure_details"] = list(cur_details)
            if cur_notes:
                rec["notes"] = list(cur_notes)
            tests.append(rec)
            cur_details = []
            cur_notes = []

    return {
        "line_count": len(lines),
        "has_done": DONE_RE.search(text) is not None,
        "fatal_lines": fatal_lines,
        "build_info": build_info,
        "boot_lines": boot_lines,
        "cpu_lines": cpu_lines,
        "mem_lines": mem_lines,
        "config": config,
        "conformance": conformance,
        "fpu_probe": fpu_probe,
        "control": control,
        "probes": probes,
        "tests": tests,
        "features": features,
        "filters": filters,
        "summary_line": summary_line,
        "summary_counts": summary_counts,
    }


def classify_run(
    parsed: dict[str, Any],
    workloads: dict[str, Any],
    execution_meta: dict[str, Any],
    fp_stats: dict[str, int] | None = None,
    mode_name: str = "",
) -> dict[str, Any]:
    selected_order: list[str] = workloads["selected"]
    selected_set = set(selected_order)
    cat_by_name: dict[str, str] = workloads["category_by_name"]
    harness_set = set(workloads["harness_injected"].keys())

    infra_errors: list[str] = []

    if execution_meta.get("skipped_no_kvm"):
        return {
            "mode": mode_name,
            "run_status": "SKIPPED_NO_KVM",
            "reason": execution_meta.get("skip_reason", "KVM unavailable"),
            "execution": execution_meta,
            "fp_path_stats": None,
            "fp_path_verification": {"checked": False, "note": "KVM skipped"},
            "parsed_summary": {},
            "selected_counts": {
                "expected": len(selected_order),
                "executed": 0,
                "pass": 0,
                "fail": 0,
                "fault": 0,
                "skip": 0,
                "other": 0,
                "missing": 0,
            },
            "harness_injected": [],
            "failed_records": [],
            "faulted_records": [],
            "skipped_records": [],
            "missing_workloads": [],
            "unexpected_records": [],
            "category_breakdown": {},
            "infra_errors": [],
            "guest_metadata": {},
        }

    timed_out = bool(execution_meta.get("timed_out", False))
    if execution_meta.get("launch_error"):
        infra_errors.append(f"QEMU launch failed: {execution_meta['launch_error']}")
    if execution_meta.get("exited_before_done"):
        infra_errors.append(
            f"QEMU exited before DONE (exit_code={execution_meta.get('exit_code')})"
        )
    if not timed_out and not parsed["has_done"]:
        infra_errors.append("Serial log missing terminal DONE marker")
    if parsed["fatal_lines"]:
        infra_errors.append(
            f"Guest emitted FATAL line(s): {'; '.join(parsed['fatal_lines'])}"
        )
    if not timed_out and not parsed["summary_line"]:
        infra_errors.append("Serial log missing SUMMARY line")

    harness_records: list[dict[str, Any]] = []
    selected_records: list[dict[str, Any]] = []
    unexpected_records: list[dict[str, Any]] = []

    for rec in parsed["tests"]:
        name = rec.get("name", "")
        if name in harness_set:
            harness_records.append(rec)
        elif name in selected_set:
            rec_copy = dict(rec)
            rec_copy["category"] = cat_by_name[name]
            selected_records.append(rec_copy)
        else:
            unexpected_records.append(rec)

    # Cross-check SUMMARY counts against ALL parsed TEST records
    all_tests = parsed["tests"]
    obs_total = len(all_tests)
    obs_pass = sum(1 for t in all_tests if t.get("status") == "PASS")
    obs_fail = sum(1 for t in all_tests if t.get("status") == "FAIL")
    obs_skip = sum(1 for t in all_tests if t.get("status") == "SKIP")
    obs_fault = sum(1 for t in all_tests if t.get("status") == "FAULT")

    sc = parsed["summary_counts"]
    if sc:
        expected_map = {
            "tests": obs_total,
            "pass": obs_pass,
            "fail": obs_fail,
            "skip": obs_skip,
            "fault": obs_fault,
        }
        mismatches = [
            f"{k}: SUMMARY={sc.get(k)} parsed={v}"
            for k, v in expected_map.items()
            if sc.get(k) != v
        ]
        if mismatches:
            infra_errors.append(
                "SUMMARY count mismatch against parsed TEST lines: "
                + ", ".join(mismatches)
            )

    passed_records = [r for r in selected_records if r.get("status") == "PASS"]
    failed_records = [r for r in selected_records if r.get("status") == "FAIL"]
    faulted_records = [r for r in selected_records if r.get("status") == "FAULT"]
    skipped_records = [r for r in selected_records if r.get("status") == "SKIP"]
    other_records = [
        r
        for r in selected_records
        if r.get("status") not in ("PASS", "FAIL", "FAULT", "SKIP")
    ]

    seen_selected = {r.get("name", "") for r in selected_records}
    missing_workloads = [name for name in selected_order if name not in seen_selected]

    if not timed_out and missing_workloads:
        infra_errors.append(
            f"{len(missing_workloads)} selected workload(s) missing from TEST output: "
            + ", ".join(missing_workloads[:10])
            + ("..." if len(missing_workloads) > 10 else "")
        )
    if other_records:
        infra_errors.append(
            "Unrecognized TEST status on selected workload(s): "
            + ", ".join(f"{r.get('name')}={r.get('status')}" for r in other_records)
        )
    if unexpected_records:
        infra_errors.append(
            f"{len(unexpected_records)} unexpected non-manifest TEST record(s): "
            + ", ".join(r.get("name", "?") for r in unexpected_records[:10])
        )

    # Verify Y2KBOX_FP_PATH_STATS on TCG modes (independent of guest FPUPROBE)
    profile = MODE_PROFILES.get(mode_name, {})
    fp_verification: dict[str, Any] = {"checked": False}
    if profile.get("accel") == "tcg":
        fp_verification["checked"] = True
        if fp_stats is None:
            fp_verification["ok"] = False
            fp_verification["note"] = "Missing Y2KBOX_FP_PATH_STATS output from QEMU"
            if not timed_out:
                infra_errors.append(
                    "Missing Y2KBOX_FP_PATH_STATS output on TCG run (cannot verify fast-path vs SoftFloat execution)"
                )
        else:
            exp_hx = profile.get("expect_hx87_enabled")
            exp_sse = profile.get("expect_sse_fast_enabled")
            stat_errors: list[str] = []
            if exp_hx is not None and fp_stats["hx87_enabled"] != exp_hx:
                stat_errors.append(
                    f"hx87_enabled={fp_stats['hx87_enabled']} (expected {exp_hx})"
                )
            if exp_sse is not None and fp_stats["sse_fast_enabled"] != exp_sse:
                stat_errors.append(
                    f"sse_fast_enabled={fp_stats['sse_fast_enabled']} (expected {exp_sse})"
                )
            if exp_hx == 0 and fp_stats["hx87_fast"] != 0:
                stat_errors.append(
                    f"hx87_fast={fp_stats['hx87_fast']} must be 0 when Y2KBOX_NO_HX87=1"
                )
            if exp_hx == 0 and fp_stats["hx87_soft"] == 0 and not timed_out:
                stat_errors.append("hx87_soft=0 (no x87 SoftFloat operations recorded)")
            if exp_hx == 1 and fp_stats["hx87_fast"] == 0 and not timed_out:
                fp_verification["warning"] = (
                    "hx87_enabled=1 but hx87_fast=0 (host-x87 fast path was not exercised)"
                )
            fp_verification["ok"] = not stat_errors
            fp_verification["native_hx87_fast_path_exercised"] = fp_stats["hx87_fast"] > 0
            fp_verification["native_sse_fast_path_exercised"] = fp_stats["sse_fast"] > 0
            if stat_errors:
                fp_verification["errors"] = stat_errors
                infra_errors.append(
                    "Y2KBOX_FP_PATH_STATS mismatch: " + "; ".join(stat_errors)
                )

    # Category breakdown
    category_breakdown: dict[str, dict[str, int]] = {}
    for cat, items in workloads["categories"].items():
        cat_set = set(items)
        cat_recs = [r for r in selected_records if r.get("name") in cat_set]
        category_breakdown[cat] = {
            "expected": len(items),
            "pass": sum(1 for r in cat_recs if r.get("status") == "PASS"),
            "fail": sum(1 for r in cat_recs if r.get("status") == "FAIL"),
            "fault": sum(1 for r in cat_recs if r.get("status") == "FAULT"),
            "skip": sum(1 for r in cat_recs if r.get("status") == "SKIP"),
            "missing": sum(1 for n in items if n not in seen_selected),
        }

    # Final unambiguous status — no global pass-percentage threshold, SKIP is never PASS
    if timed_out:
        run_status = "TIMEOUT"
    elif infra_errors:
        run_status = "INFRASTRUCTURE_ERROR"
    elif faulted_records:
        run_status = "FAULT"
    elif failed_records:
        run_status = "FAIL"
    elif skipped_records:
        run_status = "INCOMPLETE_SKIP"
    else:
        run_status = "PASS"

    return {
        "mode": mode_name,
        "description": profile.get("description", ""),
        "run_status": run_status,
        "execution": execution_meta,
        "fp_path_stats": fp_stats,
        "fp_path_verification": fp_verification,
        "parsed_summary": {
            "raw_line": parsed["summary_line"],
            "counts": sc,
            "observed_all_tests": {
                "tests": obs_total,
                "pass": obs_pass,
                "fail": obs_fail,
                "skip": obs_skip,
                "fault": obs_fault,
            },
            "has_done": parsed["has_done"],
            "fatal_lines": parsed["fatal_lines"],
        },
        "selected_counts": {
            "expected": len(selected_order),
            "executed": len(selected_records),
            "pass": len(passed_records),
            "fail": len(failed_records),
            "fault": len(faulted_records),
            "skip": len(skipped_records),
            "other": len(other_records),
            "missing": len(missing_workloads),
        },
        "category_breakdown": category_breakdown,
        "harness_injected": harness_records,
        "selected_results": [
            {
                "name": r.get("name"),
                "category": r.get("category"),
                "status": r.get("status"),
                "sum": r.get("sum"),
                "ms": r.get("ms"),
                "total_ms": r.get("total_ms"),
                "reason": r.get("reason"),
                "first": r.get("first"),
                "got": r.get("got"),
                "want": r.get("want"),
                "vec": r.get("vec"),
                "err": r.get("err"),
                "eip": r.get("eip"),
                "cr2": r.get("cr2"),
                "failure_details": r.get("failure_details", []),
            }
            for r in selected_records
        ],
        "failed_records": failed_records,
        "faulted_records": faulted_records,
        "skipped_records": skipped_records,
        "missing_workloads": missing_workloads,
        "unexpected_records": unexpected_records,
        "infra_errors": infra_errors,
        "guest_metadata": {
            "build_info": parsed["build_info"],
            "cpu_lines": parsed["cpu_lines"],
            "mem_lines": parsed["mem_lines"],
            "config": parsed["config"],
            "conformance": parsed["conformance"],
            "fpu_probe": parsed["fpu_probe"],
            "features": parsed["features"],
            "filters": parsed["filters"],
        },
    }


def compare_modes(
    mode_results: list[dict[str, Any]], selected_order: list[str]
) -> dict[str, Any]:
    active = [
        m
        for m in mode_results
        if m["run_status"] not in ("SKIPPED_NO_KVM", "INFRASTRUCTURE_ERROR", "TIMEOUT")
    ]
    if len(active) < 2:
        return {
            "compared_modes": [m["mode"] for m in active],
            "divergence_count": 0,
            "divergences": [],
            "tcg_checksum_compared": False,
            "tcg_checksum_divergences": [],
        }

    by_mode: dict[str, dict[str, str]] = {}
    sum_by_mode: dict[str, dict[str, str | None]] = {}
    for m in active:
        by_mode[m["mode"]] = {
            r["name"]: r["status"] for r in m.get("selected_results", [])
        }
        sum_by_mode[m["mode"]] = {
            r["name"]: r.get("sum") for r in m.get("selected_results", [])
        }

    divergences: list[dict[str, Any]] = []
    for name in selected_order:
        statuses = {mode: by_mode[mode].get(name, "MISSING") for mode in by_mode}
        if len(set(statuses.values())) > 1:
            divergences.append({"workload": name, "statuses": statuses})

    tcg_checksum_compared = False
    tcg_checksum_divergences: list[dict[str, Any]] = []
    if "tcg-softfloat" in sum_by_mode and "tcg-combined" in sum_by_mode:
        tcg_checksum_compared = True
        for name in selected_order:
            sf_sum = sum_by_mode["tcg-softfloat"].get(name)
            cb_sum = sum_by_mode["tcg-combined"].get(name)
            if sf_sum != cb_sum:
                tcg_checksum_divergences.append(
                    {"workload": name, "tcg-softfloat": sf_sum, "tcg-combined": cb_sum}
                )

    return {
        "compared_modes": list(by_mode.keys()),
        "divergence_count": len(divergences),
        "divergences": divergences,
        "tcg_checksum_compared": tcg_checksum_compared,
        "tcg_checksum_divergence_count": len(tcg_checksum_divergences),
        "tcg_checksum_divergences": tcg_checksum_divergences,
    }


def evaluate_strict_gates(
    mode_results: list[dict[str, Any]],
    comparison: dict[str, Any],
    *,
    require_kvm: bool = True,
    require_hx87_fast: bool = True,
) -> dict[str, Any]:
    """Evaluate strict required-CI gates across all executed modes.

    In strict mode:
    - Every requested mode must finish with run_status == 'PASS'.
      FAIL, FAULT, INCOMPLETE_SKIP, TIMEOUT, INFRASTRUCTURE_ERROR, and
      (when require_kvm=True) SKIPPED_NO_KVM all fail the gate.
    - Modes with expect_hx87_enabled == 1 must record hx87_fast > 0 when
      require_hx87_fast=True.
    - Cross-mode comparison must report 0 status divergences and 0 TCG
      SoftFloat-vs-Combined checksum divergences.
    """
    violations: list[str] = []
    for m in mode_results:
        mode = m.get("mode", "unknown")
        status = m.get("run_status", "UNKNOWN")
        if status == "SKIPPED_NO_KVM":
            if require_kvm:
                violations.append(
                    f"mode={mode}: KVM was requested in strict mode but skipped ({m.get('reason', 'unknown')})"
                )
            continue
        if status != "PASS":
            sc = m.get("selected_counts", {})
            violations.append(
                f"mode={mode}: run_status={status} "
                f"(pass={sc.get('pass', 0)}/{sc.get('expected', 0)}, "
                f"fail={sc.get('fail', 0)}, fault={sc.get('fault', 0)}, "
                f"skip={sc.get('skip', 0)}, missing={sc.get('missing', 0)})"
            )
        profile = MODE_PROFILES.get(mode, {})
        if require_hx87_fast and profile.get("expect_hx87_enabled") == 1:
            fps = m.get("fp_path_stats")
            if fps is None or fps.get("hx87_fast", 0) <= 0:
                violations.append(
                    f"mode={mode}: hx87_enabled=1 expected native host-x87 fast-path hits (hx87_fast > 0), "
                    f"got {None if fps is None else fps.get('hx87_fast')}"
                )

    div_count = comparison.get("divergence_count", 0)
    if div_count > 0:
        violations.append(
            f"cross-mode status divergence(s) detected: {div_count}"
        )
    if comparison.get("tcg_checksum_compared") and comparison.get("tcg_checksum_divergence_count", 0) > 0:
        violations.append(
            f"TCG SoftFloat vs Combined checksum divergence(s) detected: "
            f"{comparison['tcg_checksum_divergence_count']}"
        )

    return {
        "passed": len(violations) == 0,
        "require_kvm": require_kvm,
        "require_hx87_fast": require_hx87_fast,
        "violation_count": len(violations),
        "violations": violations,
    }


def _pick_ephemeral_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def _send_qmp_quit(port: int, timeout_s: float = 5.0) -> bool:
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=timeout_s) as sock:
            sock.settimeout(timeout_s)
            rfile = sock.makefile("rb")
            greeting = rfile.readline()
            if not greeting:
                return False
            sock.sendall(b'{"execute": "qmp_capabilities"}\r\n')
            cap_reply = rfile.readline()
            if not cap_reply:
                return False
            sock.sendall(b'{"execute": "quit"}\r\n')
            # Wait for QEMU QMP ack so quit is queued before closing the socket
            try:
                rfile.readline()
            except OSError:
                pass
            rfile.close()
        return True
    except OSError:
        return False


def get_qemu_version(qemu_bin: pathlib.Path) -> str:
    try:
        out = subprocess.check_output(
            [str(qemu_bin), "--version"],
            text=True,
            stderr=subprocess.STDOUT,
            timeout=15,
        )
        return out.splitlines()[0].strip() if out.splitlines() else "unknown"
    except Exception as exc:  # noqa: BLE001
        return f"unknown ({exc})"


def run_qemu_mode(
    mode_name: str,
    qemu_bin: pathlib.Path,
    pcbios_dir: pathlib.Path | None,
    image_path: pathlib.Path,
    output_dir: pathlib.Path,
    memory_mb: int,
    timeout_s: int,
    workloads: dict[str, Any],
) -> dict[str, Any]:
    profile = MODE_PROFILES[mode_name]
    accel = profile["accel"]

    if accel == "kvm":
        kvm_ok, kvm_reason = detect_kvm_available()
        if not kvm_ok:
            return classify_run(
                parsed=parse_serial_log(""),
                workloads=workloads,
                execution_meta={
                    "skipped_no_kvm": True,
                    "skip_reason": kvm_reason,
                    "accel": accel,
                    "target_cpu": workloads["target_cpu"],
                },
                fp_stats=None,
                mode_name=mode_name,
            )

    serial_log = output_dir / f"{mode_name}.serial.log"
    stderr_log = output_dir / f"{mode_name}.qemu.stderr.log"
    stats_file = output_dir / f"{mode_name}.fp_stats.txt"
    for p in (serial_log, stderr_log, stats_file):
        if p.exists():
            p.unlink()
    serial_log.write_text("", encoding="utf-8")

    hmp_port = _pick_ephemeral_port()
    cmd: list[str] = [str(qemu_bin)]
    if pcbios_dir is not None:
        cmd.extend(["-L", str(pcbios_dir)])
    cmd.extend(
        [
            "-machine",
            "pc",
            "-accel",
            accel,
            "-cpu",
            workloads["target_cpu"],
            "-m",
            str(memory_mb),
            "-drive",
            f"file={image_path.resolve().as_posix()},format=raw,if=floppy,readonly=on",
            "-boot",
            "a",
            "-display",
            "none",
            "-monitor",
            "none",
            "-qmp",
            f"tcp:127.0.0.1:{hmp_port},server=on,wait=off",
            "-serial",
            f"file:{serial_log.resolve().as_posix()}",
            "-no-reboot",
            "-no-shutdown",
        ]
    )

    env = os.environ.copy()
    env.pop("XPQEMU_NO_HX87", None)
    env.pop("Y2KBOX_NO_HX87", None)
    env.pop("Y2KBOX_NO_HX87_JIT", None)
    env.pop("Y2KBOX_NO_SSE_FAST", None)
    env.update(profile["env"])
    if accel == "tcg":
        env["Y2KBOX_FP_PATH_STATS"] = "1"
        env["Y2KBOX_FP_PATH_STATS_FILE"] = str(stats_file)

    start = time.monotonic()
    timed_out = False
    exited_before_done = False
    shutdown_method = "none"
    launch_error = ""
    exit_code: int | None = None

    with stderr_log.open("wb") as err_fp:
        try:
            proc = subprocess.Popen(
                cmd,
                stdin=subprocess.DEVNULL,
                stdout=subprocess.DEVNULL,
                stderr=err_fp,
                env=env,
            )
        except OSError as exc:
            launch_error = str(exc)
            proc = None

        if proc is not None:
            done_seen = False
            while True:
                try:
                    raw_text = serial_log.read_text(encoding="utf-8", errors="replace")
                except OSError:
                    raw_text = ""
                if DONE_RE.search(raw_text):
                    done_seen = True
                    break
                rc = proc.poll()
                if rc is not None:
                    # Re-read once after exit in case DONE flushed right before exit
                    try:
                        raw_text = serial_log.read_text(encoding="utf-8", errors="replace")
                    except OSError:
                        raw_text = ""
                    if DONE_RE.search(raw_text):
                        done_seen = True
                    else:
                        exited_before_done = True
                    exit_code = rc
                    shutdown_method = "exited_self"
                    break
                if time.monotonic() - start >= timeout_s:
                    timed_out = True
                    break
                time.sleep(0.1)

            if proc.poll() is None:
                if done_seen and _send_qmp_quit(hmp_port, timeout_s=5.0):
                    shutdown_method = "qmp_quit"
                    try:
                        exit_code = proc.wait(timeout=10.0)
                    except subprocess.TimeoutExpired:
                        pass
                if proc.poll() is None:
                    shutdown_method = "terminate"
                    proc.terminate()
                    try:
                        exit_code = proc.wait(timeout=10.0)
                    except subprocess.TimeoutExpired:
                        shutdown_method = "kill"
                        proc.kill()
                        exit_code = proc.wait(timeout=5.0)
            else:
                exit_code = proc.returncode

    elapsed = round(time.monotonic() - start, 3)
    serial_text = serial_log.read_text(encoding="utf-8", errors="replace")
    stderr_text = stderr_log.read_text(encoding="utf-8", errors="replace")
    fp_stats: dict[str, int] | None = None
    if stats_file.is_file():
        fp_stats = parse_fp_path_stats(
            stats_file.read_text(encoding="utf-8", errors="replace")
        )
    if fp_stats is None and stderr_text:
        fp_stats = parse_fp_path_stats(stderr_text)

    parsed = parse_serial_log(serial_text)
    exec_meta = {
        "accel": accel,
        "target_cpu": workloads["target_cpu"],
        "memory_mb": memory_mb,
        "timeout_seconds": timeout_s,
        "elapsed_seconds": elapsed,
        "timed_out": timed_out,
        "exited_before_done": exited_before_done,
        "exit_code": exit_code,
        "shutdown_method": shutdown_method,
        "launch_error": launch_error,
        "command": cmd,
        "env_overrides": profile["env"],
        "serial_log": str(serial_log),
        "stderr_log": str(stderr_log),
        "stats_file": str(stats_file) if stats_file.is_file() else None,
        "stderr_excerpt": stderr_text.strip()[:500],
    }
    return classify_run(
        parsed=parsed,
        workloads=workloads,
        execution_meta=exec_meta,
        fp_stats=fp_stats,
        mode_name=mode_name,
    )


def render_markdown_summary(report: dict[str, Any]) -> str:
    lines: list[str] = []
    prov = report["host_provenance"]
    pin = report["upstream_pin"]
    strict_eval = report.get("strict_evaluation")
    strict_mode = bool(report.get("strict_mode"))
    title_suffix = " (Strict Required Gate)" if strict_mode else ""
    lines.append(f"## Y2KBox Independent CPU Verification (`cpuburn-test`){title_suffix}")
    lines.append("")
    if strict_mode:
        verdict = "PASS" if (strict_eval and strict_eval.get("passed")) else "FAIL"
        lines.append(
            f"> **Scope:** Strict required independent CPU/system verification stage (**{verdict}**). "
            "Supplements (does not replace) `xp/x87verify/`, `xp/sseverify/`, and `xp/fpuverify/`. "
            f"Host provenance: **{prov['provenance_note']}**."
        )
        if strict_eval and not strict_eval.get("passed"):
            lines.append("")
            lines.append("### Strict Gate Violations")
            lines.append("")
            for v in strict_eval.get("violations", []):
                lines.append(f"- {v}")
    else:
        lines.append(
            "> **Scope:** Independent CPU/system verification stage. "
            "Supplements (does not replace) `xp/x87verify/`, `xp/sseverify/`, and `xp/fpuverify/`. "
            f"Host provenance: **{prov['provenance_note']}**."
        )
    lines.append("")
    lines.append("### Run & Artifact Provenance")
    lines.append("")
    lines.append("| Field | Value |")
    lines.append("| --- | --- |")
    lines.append(
        f"| Upstream repo / commit | `{pin.get('UPSTREAM_REPO', 'unknown')}` @ "
        f"`{pin.get('UPSTREAM_COMMIT', 'unknown')[:12]}` (v{pin.get('UPSTREAM_VERSION', '?')}, {pin.get('UPSTREAM_LICENSE', '?')}) |"
    )
    lines.append(f"| Floppy image SHA-256 | `{report.get('image_sha256', 'n/a')}` |")
    lines.append(f"| Target guest CPU | `-cpu {report['target_cpu']}` (IA-32 Pentium 4 Northwood, 1 vCPU, no OS/HDD) |")
    lines.append(f"| QEMU binary version | `{report.get('qemu_version', 'n/a')}` |")
    lines.append(
        f"| Host OS / CPU | `{prov['os']} {prov['release']} ({prov['machine']})` — `{prov['cpu_model']}` |"
    )
    lines.append(
        f"| Physical Northwood silicon? | `{'yes' if prov['is_physical_pentium4_northwood'] else 'no'}` |"
    )
    lines.append(f"| Host KVM status | `{prov['kvm_status']}` |")
    lines.append("")

    lines.append("### Execution Mode Results")
    lines.append("")
    lines.append(
        "| Mode | Status | Selected (Pass / Fail / Fault / Skip / Missing) | "
        "`cpu_model_contract` (harness) | Guest `FPUPROBE` | "
        "`Y2KBOX_FP_PATH_STATS` (`hx87_fast` / `hx87_soft`) | Elapsed (s) |"
    )
    lines.append("| --- | --- | --- | --- | --- | --- | --- |")
    for m in report["modes"]:
        sc = m["selected_counts"]
        sel_str = (
            f"{sc['pass']}/{sc['expected']} pass, {sc['fail']} fail, "
            f"{sc['fault']} fault, {sc['skip']} skip, {sc['missing']} missing"
        )
        harness = m.get("harness_injected", [])
        if harness:
            h0 = harness[0]
            h_str = f"{h0.get('status', '?')} ({h0.get('reason', '-')})"
        else:
            h_str = "n/a"
        fp_probe = m.get("guest_metadata", {}).get("fpu_probe", {})
        probe_str = fp_probe.get("backend", "n/a")
        if fp_probe.get("fsin"):
            probe_str += f" (fsin={fp_probe['fsin']})"
        fps = m.get("fp_path_stats")
        if fps is not None:
            stats_str = (
                f"en={fps['hx87_enabled']} fast={fps['hx87_fast']} "
                f"soft={fps['hx87_soft']} (sse fast={fps['sse_fast']}/soft={fps['sse_soft']})"
            )
        elif m["run_status"] == "SKIPPED_NO_KVM":
            stats_str = "n/a (KVM unavailable)"
        else:
            stats_str = "n/a"
        elapsed = m["execution"].get("elapsed_seconds", "-")
        lines.append(
            f"| `{m['mode']}` | **{m['run_status']}** | {sel_str} | {h_str} | "
            f"`{probe_str}` | `{stats_str}` | {elapsed} |"
        )
    lines.append("")
    lines.append(
        "*Note on `FPUPROBE` vs `Y2KBOX_FP_PATH_STATS`: Guest `FPUPROBE` only distinguishes "
        "53-bit host-double FPU emulators (`backend=host`) from 80-bit extended precision "
        "(`backend=softfloat`/`native`). Proving whether Y2KBox's native host-x87 fast path "
        "executed relies strictly on QEMU's `Y2KBOX_FP_PATH_STATS` counters above.*"
    )
    lines.append("")

    # Cross-mode comparison
    comp = report.get("cross_mode_comparison", {})
    if len(comp.get("compared_modes", [])) >= 2:
        lines.append("### Cross-Mode Comparison")
        lines.append("")
        modes_str = ", ".join(f"`{x}`" for x in comp["compared_modes"])
        divs = comp.get("divergences", [])
        if not divs:
            lines.append(
                f"All selected workloads produced identical statuses across {modes_str} (`0` divergences)."
            )
        else:
            lines.append(
                f"Found **{len(divs)}** status divergence(s) across {modes_str}:"
            )
            lines.append("")
            lines.append("| Workload | " + " | ".join(comp["compared_modes"]) + " |")
            lines.append("| --- | " + " | ".join(["---"] * len(comp["compared_modes"])) + " |")
            for d in divs:
                vals = " | ".join(d["statuses"][k] for k in comp["compared_modes"])
                lines.append(f"| `{d['workload']}` | {vals} |")
        if comp.get("tcg_checksum_compared"):
            cdivs = comp.get("tcg_checksum_divergences", [])
            lines.append("")
            lines.append(
                f"TCG SoftFloat vs Combined checksum (`sum`) divergences: **{len(cdivs)}**."
            )
        lines.append("")

    # Per-mode category breakdown and non-PASS details
    for m in report["modes"]:
        if m["run_status"] == "SKIPPED_NO_KVM":
            lines.append(f"### Mode `{m['mode']}` — SKIPPED_NO_KVM")
            lines.append("")
            lines.append(f"- Reason: {m.get('reason')}")
            lines.append("")
            continue
        lines.append(f"### Mode `{m['mode']}` — {m['run_status']}")
        lines.append("")
        lines.append("| Category | Expected | Pass | Fail | Fault | Skip | Missing |")
        lines.append("| --- | ---: | ---: | ---: | ---: | ---: | ---: |")
        for cat, counts in m["category_breakdown"].items():
            lines.append(
                f"| `{cat}` | {counts['expected']} | {counts['pass']} | "
                f"{counts['fail']} | {counts['fault']} | {counts['skip']} | {counts['missing']} |"
            )
        lines.append("")

        if m["infra_errors"]:
            lines.append("#### Infrastructure / Parser Errors")
            for err in m["infra_errors"]:
                lines.append(f"- {err}")
            lines.append("")

        if m["faulted_records"]:
            lines.append("#### Faulted Workloads (`FAULT`)")
            for r in m["faulted_records"]:
                lines.append(
                    f"- `{r.get('name')}` (`{r.get('category')}`): "
                    f"vec={r.get('vec', '?')} err={r.get('err', '?')} "
                    f"eip={r.get('eip', '?')} cr2={r.get('cr2', '?')}"
                )
            lines.append("")

        if m["failed_records"]:
            lines.append("#### Failed Workloads (`FAIL`)")
            for r in m["failed_records"]:
                first = r.get("first", "")
                got = r.get("got", "")
                want = r.get("want", "")
                extra = f" first=`{first}`" if first else ""
                if got or want:
                    extra += f" got=`{got}` want=`{want}`"
                lines.append(f"- `{r.get('name')}` (`{r.get('category')}`):{extra}")
                for fd in r.get("failure_details", [])[:5]:
                    lines.append(f"  - `{fd}`")
            lines.append("")

        if m["skipped_records"]:
            lines.append("#### Skipped Selected Workloads (`SKIP` — NOT counted as pass)")
            for r in m["skipped_records"]:
                lines.append(
                    f"- `{r.get('name')}` (`{r.get('category')}`): reason=`{r.get('reason', 'unknown')}`"
                )
            lines.append("")

    return "\n".join(lines).rstrip() + "\n"


def main(argv: list[str] | None = None) -> int:
    script_dir = pathlib.Path(__file__).resolve().parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=pathlib.Path, help="Path to Y2KBox qemu-system-i386 binary")
    parser.add_argument("--pcbios", type=pathlib.Path, default=None, help="Path to QEMU pc-bios directory (-L)")
    parser.add_argument("--image", type=pathlib.Path, help="Path to 1.44 MiB cpuburn-test floppy.img")
    parser.add_argument(
        "--workloads",
        type=pathlib.Path,
        default=script_dir / "workloads.json",
        help="Path to workloads.json manifest",
    )
    parser.add_argument(
        "--pin-file",
        type=pathlib.Path,
        default=script_dir / "UPSTREAM_PIN",
        help="Path to UPSTREAM_PIN metadata file",
    )
    parser.add_argument(
        "--modes",
        nargs="+",
        choices=list(MODE_PROFILES.keys()),
        default=["tcg-softfloat", "tcg-combined"],
        help="Execution modes to run",
    )
    parser.add_argument("--memory", type=int, default=64, help="Guest RAM in MiB (default: 64)")
    parser.add_argument("--timeout", type=int, default=300, help="Wall-clock timeout per mode in seconds")
    parser.add_argument("--output-dir", type=pathlib.Path, required=True, help="Directory for logs, results.json, summary.md")
    parser.add_argument("--summary-md", type=pathlib.Path, default=None, help="Optional extra path to append/write Markdown summary (e.g. $GITHUB_STEP_SUMMARY)")
    parser.add_argument("--parse-only", type=pathlib.Path, default=None, help="Parse an existing serial log instead of running QEMU")
    parser.add_argument("--parse-mode", default="tcg-softfloat", help="Mode label to use with --parse-only")
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Strict required-CI mode: require PASS on every requested mode (including KVM if requested), "
             "hx87_fast > 0 when hx87 is enabled, and 0 cross-mode status/checksum divergences",
    )
    parser.add_argument(
        "--require-kvm",
        action="store_true",
        help="Treat SKIPPED_NO_KVM as a hard failure when 'kvm' is in --modes",
    )
    parser.add_argument(
        "--fail-on-test-failure",
        action="store_true",
        help="Exit non-zero on FAIL, FAULT, or INCOMPLETE_SKIP (infra errors and timeouts always exit non-zero unless --no-fail-on-infra)",
    )
    parser.add_argument(
        "--no-fail-on-infra",
        action="store_true",
        help="Return exit code 0 even on INFRASTRUCTURE_ERROR or TIMEOUT (for exploratory artifact capture)",
    )
    args = parser.parse_args(argv)

    args.output_dir.mkdir(parents=True, exist_ok=True)
    workloads = load_workloads(args.workloads)
    pin = load_pin_file(args.pin_file)
    provenance = collect_host_provenance()

    mode_results: list[dict[str, Any]] = []
    image_sha256 = "n/a"
    qemu_version = "n/a"

    if args.parse_only is not None:
        raw_text = args.parse_only.read_text(encoding="utf-8", errors="replace")
        parsed = parse_serial_log(raw_text)
        res = classify_run(
            parsed=parsed,
            workloads=workloads,
            execution_meta={
                "parse_only": True,
                "serial_log": str(args.parse_only),
                "target_cpu": workloads["target_cpu"],
            },
            fp_stats=None,
            mode_name=args.parse_mode,
        )
        mode_results.append(res)
    else:
        if args.qemu is None or args.image is None:
            parser.error("--qemu and --image are required unless --parse-only is given")
        if not args.image.is_file():
            raise SystemExit(f"Floppy image not found: {args.image}")
        image_sha256 = hashlib.sha256(args.image.read_bytes()).hexdigest()
        qemu_version = get_qemu_version(args.qemu)

        for mode_name in args.modes:
            print(f"[cpuburn] Running mode={mode_name} cpu={workloads['target_cpu']} ...", flush=True)
            res = run_qemu_mode(
                mode_name=mode_name,
                qemu_bin=args.qemu,
                pcbios_dir=args.pcbios,
                image_path=args.image,
                output_dir=args.output_dir,
                memory_mb=args.memory,
                timeout_s=args.timeout,
                workloads=workloads,
            )
            sc = res["selected_counts"]
            print(
                f"[cpuburn] mode={mode_name} status={res['run_status']} "
                f"selected={sc['pass']}/{sc['expected']} pass={sc['pass']} "
                f"fail={sc['fail']} fault={sc['fault']} skip={sc['skip']} "
                f"missing={sc['missing']} elapsed={res['execution'].get('elapsed_seconds', '-')}s",
                flush=True,
            )
            mode_results.append(res)

    comparison = compare_modes(mode_results, workloads["selected"])
    strict_eval = evaluate_strict_gates(
        mode_results,
        comparison,
        require_kvm=(args.strict or args.require_kvm),
        require_hx87_fast=args.strict,
    )
    report = {
        "schema_version": 2,
        "strict_mode": bool(args.strict),
        "strict_evaluation": strict_eval,
        "upstream_pin": pin,
        "target_cpu": workloads["target_cpu"],
        "image_sha256": image_sha256,
        "qemu_version": qemu_version,
        "host_provenance": provenance,
        "manifest_summary": {
            "selected_count": len(workloads["selected"]),
            "categories": {k: len(v) for k, v in workloads["categories"].items()},
            "exclusions": workloads["exclusions"],
        },
        "modes": mode_results,
        "cross_mode_comparison": comparison,
    }

    results_json_path = args.output_dir / "results.json"
    results_json_path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    summary_md = render_markdown_summary(report)
    (args.output_dir / "summary.md").write_text(summary_md, encoding="utf-8")
    if args.summary_md is not None:
        with args.summary_md.open("a", encoding="utf-8") as fp:
            fp.write(summary_md)

    print(f"[cpuburn] Wrote {results_json_path} and {args.output_dir / 'summary.md'}", flush=True)

    if args.strict:
        if not strict_eval["passed"]:
            for v in strict_eval["violations"]:
                print(f"[cpuburn] STRICT GATE FAILURE: {v}", file=sys.stderr, flush=True)
            has_infra = any(
                m["run_status"] in ("INFRASTRUCTURE_ERROR", "TIMEOUT", "SKIPPED_NO_KVM")
                for m in mode_results
            )
            return 2 if has_infra else 1
        return 0

    has_infra = any(
        m["run_status"] in ("INFRASTRUCTURE_ERROR", "TIMEOUT") for m in mode_results
    )
    has_kvm_skip = any(
        m["run_status"] == "SKIPPED_NO_KVM" for m in mode_results
    )
    has_test_issue = any(
        m["run_status"] in ("FAIL", "FAULT", "INCOMPLETE_SKIP") for m in mode_results
    )
    if (has_infra or (has_kvm_skip and args.require_kvm)) and not args.no_fail_on_infra:
        return 2
    if has_test_issue and args.fail_on_test_failure:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
