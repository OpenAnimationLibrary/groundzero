"""Prove a failed native domain test run names the tests that failed, not only its tail."""

from __future__ import annotations

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_acceptance
from mcp_acceptance import domain_failures

PASSING = "automation-worker: domain test passed: AutomationFxTests\n"
PROGRESS = "automation-jobs-test: lanes PASS\nprobe P-2: two runs give drawing digest sha256:ab\n"


class DomainFailuresTest(unittest.TestCase):
    def test_a_failed_test_is_named_with_its_cause_among_many_passes(self) -> None:
        text = (
            PASSING * 200
            + "automation-worker: domain tests: AutomationJobsTests: lanes: took 9 s\n"
            + PASSING * 200
            + "automation-worker: domain tests: 1 of 401 failed\n"
        )
        failed = domain_failures(text).splitlines()
        self.assertEqual(
            failed,
            [
                "automation-worker: domain tests: AutomationJobsTests: lanes: took 9 s",
                "automation-worker: domain tests: 1 of 401 failed",
            ],
        )

    def test_a_multi_line_cause_is_kept_whole_up_to_the_next_worker_line(self) -> None:
        text = (
            PASSING
            + "automation-worker: domain tests: AutomationFxTests: bad receipt\n"
            + '{"code": "resource_limit"}\n'
            + "probe P-2: two runs differ\n"
            + PASSING
            + PROGRESS
        )
        self.assertEqual(
            domain_failures(text).splitlines(),
            [
                "automation-worker: domain tests: AutomationFxTests: bad receipt",
                '{"code": "resource_limit"}',
                "probe P-2: two runs differ",
            ],
        )

    def test_a_cleanup_failure_and_an_unknown_name_are_reported(self) -> None:
        text = (
            "automation-worker: domain test cleanup: AutomationFxTests: closing its documents "
            "failed: boom\n"
            "automation-worker: domain tests: NoSuchTest: no domain test has this name\n"
        )
        self.assertEqual(len(domain_failures(text).splitlines()), 2)

    def test_a_domain_timeout_reports_the_child_log(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            case = mcp_acceptance.NativeAcceptance("test_native_domain_regressions")
            case.directory = Path(directory)
            case.inputs = case.directory / "inputs"
            case.executable = case.directory / "OpenToonz"

            def expired(command, **kwargs):
                kwargs["stdout"].write(b"last completed domain: AutomationFxTests\n")
                kwargs["stdout"].flush()
                raise subprocess.TimeoutExpired(command, kwargs["timeout"])

            with mock.patch("mcp_acceptance.subprocess.run", side_effect=expired):
                with self.assertRaisesRegex(AssertionError, "last completed domain"):
                    case.run_domain_tests("timeout-evidence")

    def test_a_clean_run_reports_nothing(self) -> None:
        text = PASSING + PROGRESS + "automation-worker: domain tests passed: 1\n"
        self.assertEqual(domain_failures(text), "")


if __name__ == "__main__":
    unittest.main()
