"""Prove the --load stage records how slow the machine was for each run, and nothing more.

The factors come from a calibration workload the app times at the start and end of every live
run, against an idle reference taken before the load starts. They explain a run; they never
move a budget or turn a failing run into a passing one.
"""

from __future__ import annotations

import argparse
import contextlib
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_live
import mcp_slowdown

CHECKSUM = "16e2cdfa51e5f3"


def probe(median: float, checksum: str = CHECKSUM, qos: str | None = "user-interactive") -> bytes:
    record: dict[str, Any] = {
        "samples_ms": [median] * 5,
        "median_ms": median,
        "checksum": checksum,
    }
    if qos:
        record["qos"] = qos
    return (json.dumps(record) + "\n").encode()


def completed(output: bytes) -> subprocess.CompletedProcess[bytes]:
    return subprocess.CompletedProcess([], 0, stdout=output)


def point(median: float, checksum: str = CHECKSUM, qos: str = "user-interactive") -> dict[str, Any]:
    return {"samples_ms": [median] * 5, "median_ms": median, "checksum": checksum, "qos": qos}


REFERENCE = {"reference_ms": 12.0, "checksum": CHECKSUM}


class IdleReferenceTest(unittest.TestCase):
    def test_the_probe_is_launched_without_input_and_the_fastest_launch_is_the_reference(
        self,
    ) -> None:
        outputs = [probe(14.0), probe(12.5), probe(13.0)]
        with mock.patch("mcp_slowdown.subprocess.run", side_effect=map(completed, outputs)) as run:
            reference = mcp_slowdown.idle_reference(Path("/app/OpenToonz"))
        self.assertEqual(reference["reference_ms"], 12.5)
        self.assertEqual(reference["launch_medians_ms"], [14.0, 12.5, 13.0])
        self.assertEqual(reference["checksum"], CHECKSUM)
        self.assertEqual(reference["qos"], ["user-interactive"])
        self.assertEqual(run.call_count, 3)
        for call in run.call_args_list:
            self.assertEqual(call.args[0], ["/app/OpenToonz", "--test-live-calibration"])
            self.assertEqual(call.kwargs["stdin"], subprocess.DEVNULL)

    def test_launches_that_timed_different_work_are_refused(self) -> None:
        outputs = [probe(12.0), probe(12.0, checksum="ff")]
        with (
            mock.patch("mcp_slowdown.subprocess.run", side_effect=map(completed, outputs)),
            self.assertRaisesRegex(AssertionError, "different results"),
        ):
            mcp_slowdown.idle_reference(Path("/app/OpenToonz"), launches=2)

    def test_a_platform_without_qos_names_none(self) -> None:
        outputs = [probe(12.0, qos=None)] * 2
        with mock.patch("mcp_slowdown.subprocess.run", side_effect=map(completed, outputs)):
            reference = mcp_slowdown.idle_reference(Path("/app/OpenToonz"), launches=2)
        self.assertEqual(reference["qos"], [])

    def test_a_probe_that_fails_to_run_is_not_swallowed(self) -> None:
        error = subprocess.CalledProcessError(2, ["/app/OpenToonz"])
        with (
            mock.patch("mcp_slowdown.subprocess.run", side_effect=error),
            self.assertRaises(subprocess.CalledProcessError),
        ):
            mcp_slowdown.idle_reference(Path("/app/OpenToonz"))


class SlowdownTest(unittest.TestCase):
    def test_factors_are_the_timings_over_the_reference_and_factor_is_the_larger(self) -> None:
        native = {"calibration": {"start": point(18.0), "end": point(42.0)}}
        result = mcp_slowdown.slowdown(REFERENCE, native)
        self.assertEqual(
            result,
            {
                "reference_ms": 12.0,
                "start_ms": 18.0,
                "start_factor": 1.5,
                "end_ms": 42.0,
                "end_factor": 3.5,
                "qos": "user-interactive",
                "factor": 3.5,
            },
        )

    def test_a_run_as_fast_as_idle_has_factor_one(self) -> None:
        native = {"calibration": {"start": point(12.0), "end": point(12.0)}}
        self.assertEqual(mcp_slowdown.slowdown(REFERENCE, native)["factor"], 1.0)

    def test_a_run_that_ended_before_its_end_calibration_keeps_the_start(self) -> None:
        native = {"calibration": {"start": point(24.0), "end": {}}}
        result = mcp_slowdown.slowdown(REFERENCE, native)
        self.assertEqual(result["factor"], 2.0)
        self.assertNotIn("end_factor", result)

    def test_a_timing_of_other_work_is_refused_not_scaled(self) -> None:
        native = {"calibration": {"start": point(12.0, checksum="ff"), "end": point(12.0)}}
        result = mcp_slowdown.slowdown(REFERENCE, native)
        self.assertEqual(list(result), ["error"])
        self.assertIn("start", result["error"])

    def test_no_calibration_says_so(self) -> None:
        for native in ({}, {"calibration": {}}, {"calibration": {"start": {}, "end": {}}}):
            with self.subTest(native=native):
                self.assertEqual(
                    mcp_slowdown.slowdown(REFERENCE, native),
                    {"error": "The run wrote no calibration record"},
                )


class RunSlowdownTest(unittest.TestCase):
    def setUp(self) -> None:
        self.directory = tempfile.TemporaryDirectory()
        self.fixture = Path(self.directory.name)

    def tearDown(self) -> None:
        self.directory.cleanup()

    def test_without_a_reference_nothing_is_recorded(self) -> None:
        self.assertIsNone(mcp_slowdown.run_slowdown(None, self.fixture))

    def test_the_factors_are_read_from_the_runs_native_evidence(self) -> None:
        native = {"status": "failed", "calibration": {"start": point(24.0), "end": point(36.0)}}
        (self.fixture / "native.json").write_text(json.dumps(native), encoding="utf-8")
        result = mcp_slowdown.run_slowdown(REFERENCE, self.fixture)
        self.assertEqual((result["start_factor"], result["end_factor"]), (2.0, 3.0))

    def test_a_run_that_left_no_native_evidence_still_gets_a_record(self) -> None:
        result = mcp_slowdown.run_slowdown(REFERENCE, self.fixture)
        self.assertIn("No native evidence", result["error"])

    def test_unreadable_native_evidence_still_gets_a_record(self) -> None:
        (self.fixture / "native.json").write_text("{not json", encoding="utf-8")
        result = mcp_slowdown.run_slowdown(REFERENCE, self.fixture)
        self.assertIn("No native evidence", result["error"])


class DescribeAndSummarizeTest(unittest.TestCase):
    def test_describe_gives_both_factors_and_the_qos(self) -> None:
        record = mcp_slowdown.slowdown(
            REFERENCE, {"calibration": {"start": point(12.0), "end": point(30.0)}}
        )
        self.assertEqual(
            mcp_slowdown.describe(record),
            "slowdown start 1.00x, end 2.50x, app thread user-interactive",
        )

    def test_describe_is_empty_without_a_record_and_explains_an_error(self) -> None:
        self.assertEqual(mcp_slowdown.describe(None), "")
        self.assertEqual(
            mcp_slowdown.describe({"error": "No native evidence"}),
            "slowdown unknown: No native evidence",
        )

    def test_the_summary_counts_runs_and_spans_their_factors(self) -> None:
        reports = [
            {"status": "passed", "slowdown": {"factor": 1.0}},
            {"status": "failed", "slowdown": {"factor": 3.0}},
            {"status": "failed", "slowdown": {"error": "no record"}},
            {"status": "passed", "slowdown": {"factor": 2.0}},
        ]
        summary = mcp_slowdown.summarize(REFERENCE, reports)
        self.assertEqual((summary["passed"], summary["failed"]), (2, 2))
        self.assertEqual(summary["factor_range"], {"lowest": 1.0, "median": 2.0, "highest": 3.0})
        self.assertEqual(
            [(run["run"], run["status"]) for run in summary["runs"]],
            [(1, "passed"), (2, "failed"), (3, "failed"), (4, "passed")],
        )

    def test_a_series_without_factors_has_no_range(self) -> None:
        summary = mcp_slowdown.summarize(None, [{"status": "passed"}])
        self.assertNotIn("factor_range", summary)
        self.assertEqual(summary["runs"][0]["slowdown"], None)


class LiveStageTest(unittest.TestCase):
    """The recording is wired into the live runner without touching its pass rule."""

    def setUp(self) -> None:
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name)
        self.annotations: list[Any] = []

    def tearDown(self) -> None:
        self.directory.cleanup()

    def arguments(self, repeat: int, load: bool) -> argparse.Namespace:
        output = self.root / "out"
        output.mkdir()
        return argparse.Namespace(
            executable=Path("/app/OpenToonz"),
            stuff=self.root,
            node=self.root,
            adapter=self.root,
            client=self.root,
            windows_mesa=None,
            repeat=repeat,
            load=load,
            output=output,
        )

    def app(self, outcomes: list[tuple[int, float]]) -> Any:
        """A stand-in for the app process: it writes the native evidence a real one would."""
        remaining = iter(outcomes)

        def run_captured_process(
            command: list[str], *, cwd: Path, **_: Any
        ) -> subprocess.CompletedProcess[bytes]:
            code, milliseconds = next(remaining)
            native = {"calibration": {"start": point(milliseconds), "end": point(milliseconds)}}
            (cwd / "mcp-live" / "native.json").write_text(json.dumps(native), encoding="utf-8")
            return subprocess.CompletedProcess(command, code)

        return run_captured_process

    def run_main(
        self,
        arguments: argparse.Namespace,
        outcomes: list[tuple[int, float]],
        events: list[str] | None = None,
    ) -> tuple[int, str]:
        """Run mcp_live.main with the app, the load and the idle probe replaced."""
        events = events if events is not None else []

        @contextlib.contextmanager
        def fixture(*_: Any) -> Any:
            yield Path(tempfile.mkdtemp(dir=self.root)), {}

        @contextlib.contextmanager
        def load() -> Any:
            events.append("load started")
            yield 12
            events.append("load ended")

        def reference(executable: Path) -> dict[str, Any]:
            events.append("reference taken")
            return REFERENCE

        passed = {"status": "passed", "cases": []}
        with (
            mock.patch.object(mcp_live, "parse_arguments", return_value=arguments),
            mock.patch.object(mcp_live, "isolated_fixture", fixture),
            mock.patch.object(mcp_live, "run_captured_process", self.app(outcomes)),
            mock.patch.object(mcp_live, "cpu_load", load),
            mock.patch.object(mcp_live, "idle_reference", reference),
            mock.patch.object(mcp_live, "sheet_oracle", return_value=passed),
            mock.patch.object(mcp_live, "drawing_oracle", return_value=passed),
            mock.patch.object(mcp_live, "require_by_hand_cases", return_value={}),
            mock.patch.object(mcp_live, "require_editor_route_cases"),
            mock.patch.object(mcp_live, "confirm_process_group_exit"),
            mock.patch.object(mcp_live, "validate_evidence"),
            mock.patch.object(mcp_live, "annotation") as annotation,
            open(self.root / "stdout.txt", "w") as stream,
            contextlib.redirect_stdout(stream),
        ):
            code = mcp_live.main()
        self.annotations = annotation.call_args_list
        return code, (self.root / "stdout.txt").read_text()

    def report(self, arguments: argparse.Namespace, *run: str) -> dict[str, Any]:
        path = arguments.output.joinpath(*run, "report.json")
        return json.loads(path.read_text(encoding="utf-8"))

    def test_every_run_records_its_factors_and_the_series_is_summarized(self) -> None:
        arguments = self.arguments(repeat=3, load=True)
        events: list[str] = []
        code, stdout = self.run_main(arguments, [(0, 12.0), (1, 36.0), (0, 24.0)], events)
        self.assertEqual(code, 1)
        self.assertEqual(events, ["reference taken", "load started", "load ended"])
        reports = [self.report(arguments, f"run-{number}") for number in (1, 2, 3)]
        self.assertEqual([report["status"] for report in reports], ["passed", "failed", "passed"])
        self.assertEqual([report["slowdown"]["factor"] for report in reports], [1.0, 3.0, 2.0])
        summary = json.loads((arguments.output / "summary.json").read_text(encoding="utf-8"))
        self.assertEqual((summary["passed"], summary["failed"]), (2, 1))
        self.assertEqual(summary["factor_range"]["highest"], 3.0)
        self.assertEqual(summary["reference"], REFERENCE)
        self.assertIn(
            "run 2: failed, slowdown start 3.00x, end 3.00x, app thread user-interactive", stdout
        )

    def test_a_failing_run_stays_failed_whatever_its_factor(self) -> None:
        arguments = self.arguments(repeat=1, load=True)
        code, _ = self.run_main(arguments, [(1, 12.0)])
        self.assertEqual(code, 1)
        report = self.report(arguments)
        self.assertEqual((report["status"], report["slowdown"]["factor"]), ("failed", 1.0))

    def test_a_passing_run_stays_passed_however_slow_the_machine_was(self) -> None:
        arguments = self.arguments(repeat=1, load=True)
        code, _ = self.run_main(arguments, [(0, 120.0)])
        self.assertEqual(code, 0)
        report = self.report(arguments)
        self.assertEqual((report["status"], report["slowdown"]["factor"]), ("passed", 10.0))

    def test_the_failure_annotation_carries_the_factors(self) -> None:
        arguments = self.arguments(repeat=1, load=True)
        self.run_main(arguments, [(1, 30.0)])
        title, message = self.annotations[0].args
        self.assertEqual(title, "Live MCP GUI qualification failed")
        self.assertTrue(message.startswith("slowdown start 2.50x, end 2.50x"))
        self.assertIn("AssertionError", message)

    def test_without_load_no_reference_is_taken_and_nothing_is_recorded(self) -> None:
        arguments = self.arguments(repeat=1, load=False)
        events: list[str] = []
        code, stdout = self.run_main(arguments, [(0, 12.0)], events)
        self.assertEqual(code, 0)
        self.assertEqual(events, [])
        self.assertNotIn("slowdown", self.report(arguments))
        self.assertNotIn("run 1", stdout)
        self.assertFalse((arguments.output / "summary.json").exists())

    def test_an_unreadable_reference_stops_the_stage_before_any_run(self) -> None:
        arguments = self.arguments(repeat=2, load=True)
        error = subprocess.CalledProcessError(2, ["/app/OpenToonz"])
        with (
            mock.patch.object(mcp_live, "parse_arguments", return_value=arguments),
            mock.patch.object(mcp_live, "idle_reference", side_effect=error),
            mock.patch.object(mcp_live, "run_once") as run_once,
            mock.patch.object(mcp_live, "annotation") as annotation,
        ):
            code = mcp_live.main()
        self.assertEqual(code, 1)
        run_once.assert_not_called()
        self.assertEqual(annotation.call_args.args[0], "Live MCP slowdown reference failed")


if __name__ == "__main__":
    unittest.main()
