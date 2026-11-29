"""Run the live FX GUI suite and compare each edit made three ways by saved-scene digest.

The native suite `mcp-live-fx` (`tests/mcp_live_fx_test.cpp`) runs in the normal editor
window. It writes `mcp-live-fx/evidence.json` (probes P-LF-1 to P-LF-3 and the refusal
proofs) and one folder per edit under `mcp-live-fx/fx-oracle/<case>/`, laid out as
`mcp_live_sheet_oracle.py` lays out its cases:

    case.json          {"tool": detached tool, "input": {...}, "routes": [...]}
    scenes/before.tnz  the root scene before the edit
    scenes/<route>.tnz the scene after the live tool ("live") and the editor's command
                       ("editor")

This script runs the suite, then compares its cases with `mcp_live_sheet_oracle.py`, the one
place that applies the detached tool through a real worker and holds the canonical scene form
(rule R-T4). Effect handles in the input are references by name: {"$fx": "Blur"}.

Usage: python3 ci-scripts/mcp_live_fx_oracle.py --executable APP --stuff DIR --output DIR
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import sys
import tempfile
import traceback
from pathlib import Path
from typing import Any

from mcp_live import FX_TOOLS, confirm_process_group_exit, require_by_hand_cases
from mcp_live_sheet_oracle import OracleMismatch, oracle_cases, verify_case
from run_harness_tests import annotation
from run_native_ui_test import isolated_fixture, run_captured_process

SUITE = "mcp-live-fx"
ORACLE_FOLDER = "fx-oracle"


def checked_case(executable: Path, case: Path, work: Path) -> dict[str, Any]:
    """verify_case, with a route or detached tool that fails recorded as the case's error."""
    try:
        return verify_case(executable, case, work)
    except OracleMismatch as error:
        return {"case": case.name, "digests": {}, "error": str(error)}


def verify_fixture(executable: Path, fixture: Path, work: Path) -> list[dict[str, Any]]:
    """Verify every oracle case the GUI suite wrote, so one report names every failing case."""
    return [
        checked_case(executable, case, work / case.name)
        for case in oracle_cases(fixture, ORACLE_FOLDER)
    ]


def mismatched(results: list[dict[str, Any]]) -> list[str]:
    """The cases where a route's digest differs from the detached tool's or a tool failed."""
    return [result["case"] for result in results if "error" in result]


def oracle(executable: Path, fixture: Path) -> list[dict[str, Any]]:
    """Run the oracle over a retained fixture folder."""
    scratch = None if os.name == "nt" else "/tmp"
    with tempfile.TemporaryDirectory(prefix="gzf-", dir=scratch) as work:
        # The worker compares canonical paths: /tmp is a link on macOS.
        return verify_fixture(executable, fixture, Path(work).resolve())


def run_suite(arguments: argparse.Namespace, report: dict[str, Any]) -> None:
    """Run the GUI suite in an isolated profile, then the oracle over its cases."""
    state: dict[str, Any] = {"safe_to_release": True}
    with isolated_fixture(arguments.stuff, arguments.executable, None, state) as (
        directory,
        environment,
    ):
        fixture = directory / SUITE
        fixture.mkdir()
        environment["GROUNDZERO_NATIVE_UI_SUITE"] = SUITE
        try:
            result = run_captured_process(
                [str(arguments.executable), "--test-native-ui"],
                cwd=directory,
                environment=environment,
                timeout=600,
                runtime_state=state,
            )
        finally:
            (arguments.output / "native-output.txt").write_bytes(state.get("output", b""))
        confirm_process_group_exit(state)
        report["native_exit_code"] = result.returncode
        evidence = json.loads((fixture / "evidence.json").read_text(encoding="utf-8"))
        report["evidence"] = evidence
        shutil.copytree(fixture, arguments.output / "evidence")
        if result.returncode != 0 or evidence.get("status") != "passed":
            raise AssertionError(f"The live FX suite failed: {evidence.get('error')}")
    report["oracle"] = oracle(arguments.executable, arguments.output / "evidence")
    failed = mismatched(report["oracle"])
    if failed:
        rows = [row for row in report["oracle"] if "error" in row]
        details = "\n".join(f"{row['case']}: {row['error']}" for row in rows)
        raise OracleMismatch(f"Routes differ from the detached tool in: {failed}\n{details}")
    report["by_hand_cases"] = require_by_hand_cases(FX_TOOLS, report["oracle"])


def parse_arguments() -> argparse.Namespace:
    """Accept the application, its stuff folder and a new output directory."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    for option in ("executable", "stuff", "output"):
        parser.add_argument(f"--{option}", type=Path, required=True)
    arguments = parser.parse_args()
    arguments.executable = arguments.executable.resolve(strict=True)
    arguments.stuff = arguments.stuff.resolve(strict=True)
    arguments.output = arguments.output.resolve()
    arguments.output.mkdir(parents=True, exist_ok=False)
    return arguments


def main() -> int:
    """Write the report and an annotation for any failure; zero only when all routes agree."""
    arguments = parse_arguments()
    report: dict[str, Any] = {"status": "failed"}
    try:
        run_suite(arguments, report)
        report["status"] = "passed"
    except (AssertionError, KeyError, OSError, ValueError, RuntimeError):
        report["error"] = traceback.format_exc()
        annotation("Live FX qualification failed", report["error"])
    (arguments.output / "report.json").write_text(
        json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8"
    )
    return 0 if report["status"] == "passed" else 1


if __name__ == "__main__":
    sys.exit(main())
