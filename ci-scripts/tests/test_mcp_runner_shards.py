"""Prove the shard plan keeps every test once and the shard judge catches what a shard hid."""

from __future__ import annotations

import contextlib
import io
import json
import os
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_acceptance
import mcp_release_stage as stage
import mcp_shards as shards


class Plan(unittest.TestCase):
    def test_every_test_lands_in_exactly_one_shard(self) -> None:
        names = [f"test_{index}" for index in range(23)]
        plan = shards.plan(names, {"test_3": 50.0, "test_7": 20.0}, 4)
        self.assertEqual(len(plan), 4)
        self.assertEqual(sorted(name for shard in plan for name in shard), sorted(names))

    def test_the_longest_tests_are_spread_first(self) -> None:
        durations = {"test_a": 10.0, "test_b": 10.0, "test_c": 1.0, "test_d": 1.0}
        plan = shards.plan(sorted(durations), durations, 2)
        self.assertEqual(
            [sorted(shard) for shard in plan], [["test_a", "test_c"], ["test_b", "test_d"]]
        )

    def test_serial_tests_share_the_first_shard_and_count_as_its_load(self) -> None:
        serial = sorted(shards.SERIAL_TESTS)
        names = [*serial, "test_x", "test_y"]
        durations = {name: 30.0 for name in serial} | {"test_x": 5.0, "test_y": 5.0}
        plan = shards.plan(names, durations, 3)
        self.assertEqual(plan[0], serial)
        self.assertEqual(sorted(plan[1] + plan[2]), ["test_x", "test_y"])

    def test_fewer_tests_than_shards_leaves_no_empty_shard(self) -> None:
        self.assertEqual(shards.plan(["test_a"], {}, 8), [["test_a"]])

    def test_a_shard_count_below_one_is_refused(self) -> None:
        with self.assertRaises(ValueError):
            shards.shard_count("0")


# Stands in for `mcp_acceptance.py --output <folder> --only <file>`: it records when it ran and
# the tests it was given, reports each as passed (as the unittest runner's verbose lines do), and
# fails the test named by FAKE_FAIL.
FAKE_ACCEPTANCE = textwrap.dedent(
    """
    import json, os, sys, time
    from pathlib import Path

    arguments = sys.argv[1:]
    output = Path(arguments[arguments.index("--output") + 1])
    names = Path(arguments[arguments.index("--only") + 1]).read_text().split()
    started = time.time()
    time.sleep(0.4)
    failing = os.environ.get("FAKE_FAIL", "")
    lines = []
    for name in names:
        outcome = "FAIL" if name == failing else "ok"
        lines.append(f"{name} (mcp_acceptance.NativeAcceptance.{name}) ... {outcome}")
    (output / "acceptance.txt").write_text("\\n".join(lines) + "\\n")
    (output / "durations.json").write_text(json.dumps({name: 1.0 for name in names}))
    (output / "ran.json").write_text(json.dumps({"started": started, "ended": time.time()}))
    sys.exit(1 if failing in names else 0)
    """
)


class TimedShard(unittest.TestCase):
    NAMES = [f"test_{index:02d}" for index in range(12)]
    TIMED = frozenset({"test_03", "test_08"})

    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.base = Path(folder.name)
        self.script = self.base / "fake_acceptance.py"
        self.script.write_text(FAKE_ACCEPTANCE)
        self.output = self.base / "out"
        self.output.mkdir()

    def run_shards(self, count: int = 3, fail: str = "") -> int:
        command = [sys.executable, str(self.script)]
        environment = {**os.environ, "FAKE_FAIL": fail}
        with mock.patch.dict(os.environ, environment), mock.patch.object(shards, "annotation"):
            with contextlib.redirect_stdout(io.StringIO()):
                return shards.run(self.NAMES, count, self.output, command, self.TIMED)

    def given(self, folder: Path) -> list[str]:
        return (folder / "tests.txt").read_text().split()

    def test_the_timed_tests_are_in_no_shard_but_their_own(self) -> None:
        self.assertEqual(self.run_shards(), 0)
        for folder in sorted(self.output.glob("shard-*")):
            names = set(self.given(folder))
            if folder.name == shards.TIMED_FOLDER:
                self.assertEqual(names, self.TIMED)
            else:
                self.assertEqual(names & self.TIMED, set(), folder.name)
        every = [name for folder in self.output.glob("shard-*") for name in self.given(folder)]
        self.assertEqual(sorted(every), sorted(self.NAMES))

    def test_the_timed_process_starts_after_every_shard_has_ended(self) -> None:
        self.assertEqual(self.run_shards(), 0)
        ran = {
            folder.name: json.loads((folder / "ran.json").read_text())
            for folder in self.output.glob("shard-*")
        }
        timed = ran.pop(shards.TIMED_FOLDER)
        self.assertGreater(len(ran), 1)
        self.assertGreaterEqual(timed["started"], max(item["ended"] for item in ran.values()))

    def test_the_timed_tests_are_reported_with_their_own_outcome(self) -> None:
        self.assertEqual(self.run_shards(), 0)
        results = stage.read_results(self.output)
        self.assertEqual(
            {name for name, (state, _) in results.items() if state == "passed"}, set(self.NAMES)
        )
        self.assertEqual(
            set(json.loads((self.output / shards.DURATIONS_NAME).read_text())), set(self.NAMES)
        )
        self.assertEqual(self.run_shards(fail="test_08"), 1)
        results = stage.read_results(self.output)
        self.assertEqual(results["test_08"][0], "failed")
        self.assertEqual(results["test_03"][0], "passed")

    def test_without_timed_tests_there_is_no_timed_process(self) -> None:
        command = [sys.executable, str(self.script)]
        with mock.patch.object(shards, "annotation"), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(shards.run(self.NAMES, 2, self.output, command), 0)
        self.assertFalse((self.output / shards.TIMED_FOLDER).exists())

    def test_all_timed_tests_leave_no_parallel_shard(self) -> None:
        command = [sys.executable, str(self.script)]
        with mock.patch.object(shards, "annotation"), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(
                shards.run(self.NAMES, 3, self.output, command, frozenset(self.NAMES)), 0
            )
        self.assertEqual([path.name for path in self.output.glob("shard-*")], [shards.TIMED_FOLDER])

    def test_the_suites_own_timed_cases_are_taken_out_of_the_shards(self) -> None:
        names = sorted(
            name for name in vars(mcp_acceptance.NativeAcceptance) if name.startswith("test_")
        )
        timed = mcp_acceptance.timed_test_names()
        self.assertGreaterEqual(len(timed), 4)
        self.assertIn("test_native_domain_regressions", timed)
        shared, alone = shards.split_timed(names, timed)
        self.assertEqual(set(alone), timed)
        self.assertEqual(sorted(shared + alone), names)
        planned = {name for shard in shards.plan(shared, {}, 8) for name in shard}
        self.assertEqual(planned & timed, set())


class Judge(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.output = Path(folder.name)
        self.shard = shards.Shard(0, ["test_a", "test_b"], self.output / "shard-0")
        self.shard.output.mkdir()
        self.shard.process = subprocess.Popen([sys.executable, "-c", "pass"])
        self.shard.process.wait()

    def report(self, *names: str) -> None:
        durations = {name: 1.0 for name in names}
        (self.shard.output / shards.DURATIONS_NAME).write_text(json.dumps(durations))

    def test_a_shard_that_reported_every_test_has_no_problem(self) -> None:
        self.report("test_a", "test_b")
        self.assertEqual(self.shard.problems(), [])

    def test_a_shard_that_ended_early_is_a_failure(self) -> None:
        self.report("test_a")
        self.assertIn("without reporting 1 test(s), first test_b", self.shard.problems()[0])

    def test_a_shard_that_reported_nothing_is_a_failure(self) -> None:
        self.assertIn("without reporting 2 test(s)", self.shard.problems()[0])

    def test_a_worker_that_missed_its_exit_deadline_is_a_failure(self) -> None:
        self.report("test_a", "test_b")
        case = self.shard.output / "test_a-x"
        case.mkdir()
        (case / "worker.stderr.stalled-exit.txt").write_text("no sampler")
        self.assertIn("missed the exit deadline", self.shard.problems()[0])

    def test_the_judged_run_fails_and_records_durations(self) -> None:
        self.report("test_a")
        with mock.patch.object(shards, "annotation") as annotate:
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(shards._judge([self.shard], self.output), 1)
        annotate.assert_called_once()
        recorded = json.loads((self.output / shards.DURATIONS_NAME).read_text())
        self.assertEqual(recorded, {"test_a": 1.0})


if __name__ == "__main__":
    unittest.main()
