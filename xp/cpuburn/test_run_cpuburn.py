#!/usr/bin/env python3
"""Unit tests for xp/cpuburn/run_cpuburn.py parser, classifier, and reporting."""

from __future__ import annotations

import pathlib
import sys
import unittest

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))

import run_cpuburn as rc  # noqa: E402


MINI_WORKLOADS = {
    "target_cpu": "xp-p4",
    "selected": ["int_alu", "fpu_arith", "mmx_alu"],
    "category_by_name": {
        "int_alu": "integer",
        "fpu_arith": "x87",
        "mmx_alu": "mmx",
    },
    "categories": {
        "integer": ["int_alu"],
        "x87": ["fpu_arith"],
        "mmx": ["mmx_alu"],
    },
    "harness_injected": {
        "cpu_model_contract": {"name": "cpu_model_contract"},
    },
    "exclusions": [],
}


def make_serial_log(
    test_lines: list[str],
    summary_line: str | None = None,
    include_done: bool = True,
    fatal_line: str | None = None,
    extra_lines: list[str] | None = None,
) -> str:
    lines = [
        "BUILD version=0.1.0 benchmarks=0 cc=\"gcc 13.3.0\"",
        "BOOT mode=protected a20=1",
        "CPU vendor=GenuineIntel family=15 model=2 stepping=9",
        "CFG rounds=1 seed=0x12345678 timing_scope=checked_workload ms_resolution=10",
        "CONFORMANCE model=unknown source=detected catalogue=unknown coverage=partial required=00000000 mode=accuracy",
        "FPUPROBE backend=softfloat",
        "WORK phase=warmup r=1 id=0 name=cpu_model_contract",
        "NOTE fpu_probe third=3ffd:aaaaaaaaaaaaaaab third_exact=1 fsin_2p62=bffe:8640e02231a959b8 fsin_sw=0000 fsin=other",
        "TEST r=1 id=0 name=cpu_model_contract status=SKIP reason=model_contract_unavailable total_ms=0 overhead_ms=0",
    ]
    if extra_lines:
        lines.extend(extra_lines)
    lines.extend(test_lines)
    if fatal_line:
        lines.append(fatal_line)
    if summary_line is not None:
        lines.append(summary_line)
    if include_done:
        lines.append("DONE")
    return "\n".join(lines) + "\n"


class RunCpuburnTests(unittest.TestCase):
    def test_clean_pass_with_harness_skip_and_fp_stats(self) -> None:
        log = make_serial_log(
            [
                "TEST r=1 id=1 name=int_alu status=PASS ms=10 total_ms=20 overhead_ms=10",
                "TEST r=1 id=2 name=fpu_arith status=PASS ms=10 total_ms=20 overhead_ms=10",
                "TEST r=1 id=3 name=mmx_alu status=PASS ms=10 total_ms=20 overhead_ms=10",
            ],
            summary_line="SUMMARY rounds=1 tests=4 pass=3 fail=0 skip=1 fault=0 ms=60",
        )
        parsed = rc.parse_serial_log(log)
        stats = rc.parse_fp_path_stats(
            "Y2KBOX_FP_PATH_STATS hx87_enabled=1 sse_fast_enabled=1 "
            "hx87_fast=1200 hx87_soft=40 sse_fast=0 sse_soft=0\n"
        )
        res = rc.classify_run(
            parsed,
            MINI_WORKLOADS,
            {"elapsed_seconds": 3.5, "timed_out": False, "exited_before_done": False},
            fp_stats=stats,
            mode_name="tcg-combined",
        )
        self.assertEqual(res["run_status"], "PASS")
        self.assertEqual(res["selected_counts"]["pass"], 3)
        self.assertEqual(res["selected_counts"]["skip"], 0)
        self.assertEqual(len(res["harness_injected"]), 1)
        self.assertEqual(res["harness_injected"][0]["status"], "SKIP")
        self.assertTrue(res["fp_path_verification"]["native_hx87_fast_path_exercised"])
        self.assertEqual(res["guest_metadata"]["fpu_probe"]["backend"], "softfloat")
        self.assertEqual(res["guest_metadata"]["fpu_probe"]["fsin"], "other")

    def test_fail_preserves_faildetail_and_quoted_fields(self) -> None:
        log = make_serial_log(
            [
                "TEST r=1 id=1 name=int_alu status=PASS ms=10 total_ms=20 overhead_ms=10",
                "WORK phase=warmup r=1 id=2 name=fpu_arith",
                'FAILDETAIL test=fpu_arith line=142 check="a->w[0] == b->w[0]" got=0x1 want=0x2',
                'TEST r=1 id=2 name=fpu_arith status=FAIL first="a->w[0] == b->w[0]" got=0x1 want=0x2 ms=10 total_ms=20 overhead_ms=10',
                "TEST r=1 id=3 name=mmx_alu status=PASS ms=10 total_ms=20 overhead_ms=10",
            ],
            summary_line="SUMMARY rounds=1 tests=4 pass=2 fail=1 skip=1 fault=0 ms=60",
        )
        parsed = rc.parse_serial_log(log)
        stats = rc.parse_fp_path_stats(
            "Y2KBOX_FP_PATH_STATS hx87_enabled=0 sse_fast_enabled=0 "
            "hx87_fast=0 hx87_soft=900 sse_fast=0 sse_soft=0\n"
        )
        res = rc.classify_run(
            parsed,
            MINI_WORKLOADS,
            {"elapsed_seconds": 3.0},
            fp_stats=stats,
            mode_name="tcg-softfloat",
        )
        self.assertEqual(res["run_status"], "FAIL")
        self.assertEqual(res["selected_counts"]["fail"], 1)
        self.assertEqual(res["failed_records"][0]["name"], "fpu_arith")
        self.assertEqual(res["failed_records"][0]["first"], "a->w[0] == b->w[0]")
        self.assertEqual(len(res["failed_records"][0]["failure_details"]), 1)

    def test_fault_takes_precedence_over_fail(self) -> None:
        log = make_serial_log(
            [
                "TEST r=1 id=1 name=int_alu status=FAIL first=\"x == 1\"",
                "TEST r=1 id=2 name=fpu_arith status=FAULT vec=13 err=0 eip=0x104000 cr2=0x0",
                "TEST r=1 id=3 name=mmx_alu status=PASS",
            ],
            summary_line="SUMMARY rounds=1 tests=4 pass=1 fail=1 skip=1 fault=1 ms=60",
        )
        parsed = rc.parse_serial_log(log)
        stats = {
            "hx87_enabled": 0,
            "sse_fast_enabled": 0,
            "hx87_fast": 0,
            "hx87_soft": 100,
            "sse_fast": 0,
            "sse_soft": 0,
        }
        res = rc.classify_run(
            parsed, MINI_WORKLOADS, {}, fp_stats=stats, mode_name="tcg-softfloat"
        )
        self.assertEqual(res["run_status"], "FAULT")
        self.assertEqual(res["faulted_records"][0]["vec"], "13")

    def test_selected_skip_is_never_pass(self) -> None:
        log = make_serial_log(
            [
                "TEST r=1 id=1 name=int_alu status=PASS",
                "TEST r=1 id=2 name=fpu_arith status=PASS",
                "TEST r=1 id=3 name=mmx_alu status=SKIP reason=missing_mmx",
            ],
            summary_line="SUMMARY rounds=1 tests=4 pass=2 fail=0 skip=2 fault=0 ms=60",
        )
        parsed = rc.parse_serial_log(log)
        stats = {
            "hx87_enabled": 0,
            "sse_fast_enabled": 0,
            "hx87_fast": 0,
            "hx87_soft": 100,
            "sse_fast": 0,
            "sse_soft": 0,
        }
        res = rc.classify_run(
            parsed, MINI_WORKLOADS, {}, fp_stats=stats, mode_name="tcg-softfloat"
        )
        self.assertEqual(res["run_status"], "INCOMPLETE_SKIP")
        self.assertEqual(res["selected_counts"]["skip"], 1)
        self.assertEqual(res["skipped_records"][0]["reason"], "missing_mmx")

    def test_missing_done_is_infrastructure_error(self) -> None:
        log = make_serial_log(
            [
                "TEST r=1 id=1 name=int_alu status=PASS",
                "TEST r=1 id=2 name=fpu_arith status=PASS",
                "TEST r=1 id=3 name=mmx_alu status=PASS",
            ],
            summary_line="SUMMARY rounds=1 tests=4 pass=3 fail=0 skip=1 fault=0 ms=60",
            include_done=False,
        )
        parsed = rc.parse_serial_log(log)
        res = rc.classify_run(
            parsed, MINI_WORKLOADS, {"exited_before_done": True, "exit_code": -11}, mode_name="tcg-softfloat"
        )
        self.assertEqual(res["run_status"], "INFRASTRUCTURE_ERROR")
        self.assertTrue(any("DONE" in e for e in res["infra_errors"]))

    def test_fatal_and_summary_mismatch_are_infrastructure_error(self) -> None:
        log = make_serial_log(
            [
                "TEST r=1 id=1 name=int_alu status=PASS",
                "TEST r=1 id=2 name=fpu_arith status=PASS",
                "TEST r=1 id=3 name=mmx_alu status=PASS",
            ],
            summary_line="SUMMARY rounds=1 tests=99 pass=3 fail=0 skip=1 fault=0 ms=60",
            fatal_line="FATAL double fault at 0x101000",
        )
        parsed = rc.parse_serial_log(log)
        stats = {
            "hx87_enabled": 0,
            "sse_fast_enabled": 0,
            "hx87_fast": 0,
            "hx87_soft": 100,
            "sse_fast": 0,
            "sse_soft": 0,
        }
        res = rc.classify_run(
            parsed, MINI_WORKLOADS, {}, fp_stats=stats, mode_name="tcg-softfloat"
        )
        self.assertEqual(res["run_status"], "INFRASTRUCTURE_ERROR")
        self.assertTrue(any("FATAL" in e for e in res["infra_errors"]))
        self.assertTrue(any("SUMMARY count mismatch" in e for e in res["infra_errors"]))

    def test_timeout_status(self) -> None:
        log = make_serial_log(
            ["TEST r=1 id=1 name=int_alu status=PASS"],
            summary_line=None,
            include_done=False,
        )
        parsed = rc.parse_serial_log(log)
        res = rc.classify_run(
            parsed, MINI_WORKLOADS, {"timed_out": True, "elapsed_seconds": 300.0}, mode_name="tcg-softfloat"
        )
        self.assertEqual(res["run_status"], "TIMEOUT")

    def test_softfloat_stats_guard_catches_unexpected_hx87_fast_hits(self) -> None:
        log = make_serial_log(
            [
                "TEST r=1 id=1 name=int_alu status=PASS",
                "TEST r=1 id=2 name=fpu_arith status=PASS",
                "TEST r=1 id=3 name=mmx_alu status=PASS",
            ],
            summary_line="SUMMARY rounds=1 tests=4 pass=3 fail=0 skip=1 fault=0 ms=60",
        )
        parsed = rc.parse_serial_log(log)
        bad_stats = {
            "hx87_enabled": 0,
            "sse_fast_enabled": 0,
            "hx87_fast": 5,
            "hx87_soft": 100,
            "sse_fast": 0,
            "sse_soft": 0,
        }
        res = rc.classify_run(
            parsed, MINI_WORKLOADS, {}, fp_stats=bad_stats, mode_name="tcg-softfloat"
        )
        self.assertEqual(res["run_status"], "INFRASTRUCTURE_ERROR")
        self.assertTrue(any("Y2KBOX_FP_PATH_STATS mismatch" in e for e in res["infra_errors"]))

    def test_cross_mode_comparison_detects_divergence(self) -> None:
        m1 = {
            "mode": "tcg-softfloat",
            "run_status": "PASS",
            "selected_results": [
                {"name": "int_alu", "status": "PASS", "sum": "11111111"},
                {"name": "fpu_arith", "status": "PASS", "sum": "22222222"},
                {"name": "mmx_alu", "status": "PASS", "sum": "33333333"},
            ],
        }
        m2 = {
            "mode": "tcg-combined",
            "run_status": "FAIL",
            "selected_results": [
                {"name": "int_alu", "status": "PASS", "sum": "11111111"},
                {"name": "fpu_arith", "status": "FAIL", "sum": "deadbeef"},
                {"name": "mmx_alu", "status": "PASS", "sum": "33333333"},
            ],
        }
        m3 = {"mode": "kvm", "run_status": "SKIPPED_NO_KVM", "selected_results": []}
        m4 = {"mode": "broken", "run_status": "INFRASTRUCTURE_ERROR", "selected_results": []}
        diff = rc.compare_modes([m1, m2, m3, m4], MINI_WORKLOADS["selected"])
        self.assertEqual(diff["compared_modes"], ["tcg-softfloat", "tcg-combined"])
        self.assertEqual(diff["divergence_count"], 1)
        self.assertEqual(diff["divergences"][0]["workload"], "fpu_arith")
        self.assertTrue(diff["tcg_checksum_compared"])
        self.assertEqual(diff["tcg_checksum_divergence_count"], 1)

    def test_manifest_and_pin_files_load_cleanly(self) -> None:
        pin = rc.load_pin_file(SCRIPT_DIR / "UPSTREAM_PIN")
        self.assertEqual(len(pin["UPSTREAM_COMMIT"]), 40)
        self.assertEqual(pin["UPSTREAM_LICENSE"], "MIT")
        wl = rc.load_workloads(SCRIPT_DIR / "workloads.json")
        self.assertEqual(wl["target_cpu"], "xp-p4")
        self.assertGreaterEqual(len(wl["selected"]), 50)
        self.assertIn("cpu_model_contract", wl["harness_injected"])


    def test_strict_gates_pass_when_all_modes_pass_and_hx87_fast_exercised(self) -> None:
        m_sf = {
            "mode": "tcg-softfloat",
            "run_status": "PASS",
            "selected_counts": {"expected": 3, "pass": 3, "fail": 0, "fault": 0, "skip": 0, "missing": 0},
            "fp_path_stats": {"hx87_enabled": 0, "sse_fast_enabled": 0, "hx87_fast": 0, "hx87_soft": 1000, "sse_fast": 0, "sse_soft": 0},
            "selected_results": [
                {"name": "int_alu", "status": "PASS", "sum": "11111111"},
                {"name": "fpu_arith", "status": "PASS", "sum": "22222222"},
                {"name": "mmx_alu", "status": "PASS", "sum": "33333333"},
            ],
        }
        m_cb = {
            "mode": "tcg-combined",
            "run_status": "PASS",
            "selected_counts": {"expected": 3, "pass": 3, "fail": 0, "fault": 0, "skip": 0, "missing": 0},
            "fp_path_stats": {"hx87_enabled": 1, "sse_fast_enabled": 1, "hx87_fast": 500, "hx87_soft": 50, "sse_fast": 0, "sse_soft": 0},
            "selected_results": [
                {"name": "int_alu", "status": "PASS", "sum": "11111111"},
                {"name": "fpu_arith", "status": "PASS", "sum": "22222222"},
                {"name": "mmx_alu", "status": "PASS", "sum": "33333333"},
            ],
        }
        m_kvm = {
            "mode": "kvm",
            "run_status": "PASS",
            "selected_counts": {"expected": 3, "pass": 3, "fail": 0, "fault": 0, "skip": 0, "missing": 0},
            "fp_path_stats": None,
            "selected_results": [
                {"name": "int_alu", "status": "PASS", "sum": "11111111"},
                {"name": "fpu_arith", "status": "PASS", "sum": "22222222"},
                {"name": "mmx_alu", "status": "PASS", "sum": "33333333"},
            ],
        }
        comp = rc.compare_modes([m_sf, m_cb, m_kvm], MINI_WORKLOADS["selected"])
        ev = rc.evaluate_strict_gates([m_sf, m_cb, m_kvm], comp, require_kvm=True, require_hx87_fast=True)
        self.assertTrue(ev["passed"])
        self.assertEqual(ev["violation_count"], 0)

    def test_strict_gates_reject_skipped_no_kvm_zero_hx87_fast_and_divergences(self) -> None:
        m_sf = {
            "mode": "tcg-softfloat",
            "run_status": "PASS",
            "selected_counts": {"expected": 3, "pass": 3, "fail": 0, "fault": 0, "skip": 0, "missing": 0},
            "fp_path_stats": {"hx87_enabled": 0, "sse_fast_enabled": 0, "hx87_fast": 0, "hx87_soft": 1000, "sse_fast": 0, "sse_soft": 0},
            "selected_results": [
                {"name": "int_alu", "status": "PASS", "sum": "11111111"},
                {"name": "fpu_arith", "status": "PASS", "sum": "22222222"},
                {"name": "mmx_alu", "status": "PASS", "sum": "33333333"},
            ],
        }
        m_cb = {
            "mode": "tcg-combined",
            "run_status": "PASS",
            "selected_counts": {"expected": 3, "pass": 3, "fail": 0, "fault": 0, "skip": 0, "missing": 0},
            "fp_path_stats": {"hx87_enabled": 1, "sse_fast_enabled": 1, "hx87_fast": 0, "hx87_soft": 1000, "sse_fast": 0, "sse_soft": 0},
            "selected_results": [
                {"name": "int_alu", "status": "PASS", "sum": "11111111"},
                {"name": "fpu_arith", "status": "PASS", "sum": "deadbeef"},
                {"name": "mmx_alu", "status": "PASS", "sum": "33333333"},
            ],
        }
        m_kvm = {
            "mode": "kvm",
            "run_status": "SKIPPED_NO_KVM",
            "reason": "/dev/kvm missing",
            "selected_counts": {"expected": 3, "pass": 0, "fail": 0, "fault": 0, "skip": 0, "missing": 3},
            "selected_results": [],
        }
        comp = rc.compare_modes([m_sf, m_cb, m_kvm], MINI_WORKLOADS["selected"])
        ev = rc.evaluate_strict_gates([m_sf, m_cb, m_kvm], comp, require_kvm=True, require_hx87_fast=True)
        self.assertFalse(ev["passed"])
        self.assertEqual(ev["violation_count"], 3)
        joined = "\n".join(ev["violations"])
        self.assertIn("SKIPPED_NO_KVM" if "SKIPPED_NO_KVM" in joined else "KVM was requested", joined)
        self.assertIn("hx87_fast > 0", joined)
        self.assertIn("checksum divergence", joined)


    def test_parse_fp_path_stats_with_hx87_jit_fields(self) -> None:
        """Verify parser accepts optional hx87 JIT trampoline stats fields."""
        line = (
            "Y2KBOX_FP_PATH_STATS hx87_enabled=1 sse_fast_enabled=1 "
            "hx87_fast=1234 hx87_soft=56 sse_fast=78 sse_soft=9 "
            "hx87_jit_enabled=1 hx87_jit_fast=1200\n"
        )
        parsed = rc.parse_fp_path_stats(line)
        self.assertIsNotNone(parsed)
        assert parsed is not None
        self.assertEqual(parsed["hx87_fast"], 1234)
        self.assertEqual(parsed["hx87_jit_enabled"], 1)
        self.assertEqual(parsed["hx87_jit_fast"], 1200)

    def test_parse_fp_path_stats_with_hsse_jit_fields(self) -> None:
        """Verify parser accepts optional hx87 + hsse JIT trampoline stats fields."""
        line = (
            "Y2KBOX_FP_PATH_STATS hx87_enabled=1 sse_fast_enabled=1 "
            "hx87_fast=1234 hx87_soft=56 sse_fast=789 sse_soft=9 "
            "hx87_jit_enabled=1 hx87_jit_fast=1200 "
            "hsse_jit_enabled=1 hsse_jit_fast=750\n"
        )
        parsed = rc.parse_fp_path_stats(line)
        self.assertIsNotNone(parsed)
        assert parsed is not None
        self.assertEqual(parsed["sse_fast"], 789)
        self.assertEqual(parsed["hx87_jit_enabled"], 1)
        self.assertEqual(parsed["hx87_jit_fast"], 1200)
        self.assertEqual(parsed["hsse_jit_enabled"], 1)
        self.assertEqual(parsed["hsse_jit_fast"], 750)


if __name__ == "__main__":
    unittest.main()
