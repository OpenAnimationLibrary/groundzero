"""Prove the break-check runner kills a guarded test, reports a survivor and restores the tree."""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_break_checks as breaks

GUARDED = "def limit(value):\n    if value > 10:\n        return 10\n    return value\n"
LIGHTLY_TESTED = "def label(value):\n    return 'big' if value > 100 else 'small'\n"
TEST = (
    "import sys, unittest\nsys.path.insert(0, 'ci-scripts')\n"
    "import guarded\n\n\nclass Guarded(unittest.TestCase):\n"
    "    def test_limit(self):\n        self.assertEqual(guarded.limit(50), 10)\n"
    "    def test_label(self):\n        self.assertEqual(guarded.label(1), 'small')\n"
)
# Builds nothing real: it copies the guarded file, so the "app" changes with every patch.
FAKE_BUILD = (
    "import pathlib, shutil, sys, time\n"
    "tree, build = (pathlib.Path(item) for item in sys.argv[1:3])\n"
    "(build / 'app').mkdir(parents=True, exist_ok=True)\n"
    "shutil.copy(tree / 'ci-scripts' / 'guarded.py', build / 'app' / 'app')\n"
    "(build / 'app' / 'stamp').write_text(str(time.time_ns()))\n"
)
# A build that succeeds and produces nothing.
IDLE_BUILD = (
    "import pathlib, sys\npathlib.Path(sys.argv[2], 'app').mkdir(parents=True, exist_ok=True)\n"
)


def git(root: Path, *arguments: str) -> None:
    subprocess.run(["git", "-C", str(root), *arguments], check=True, capture_output=True)


def make_repository(root: Path) -> None:
    (root / "ci-scripts" / "tests").mkdir(parents=True)
    (root / "ci-scripts" / "guarded.py").write_text(GUARDED + "\n\n" + LIGHTLY_TESTED)
    (root / "ci-scripts" / "tests" / "test_guarded.py").write_text(TEST)
    git(root, "init", "-q")
    git(root, "config", "user.name", "test")
    git(root, "config", "user.email", "test@users.noreply.github.com")
    git(root, "add", "-A")
    git(root, "commit", "-q", "-m", "fixture")


def guard(name: str, find: str, replace: str, **extra: Any) -> dict[str, Any]:
    return {
        "id": name,
        "file": "ci-scripts/guarded.py",
        "find": find,
        "replace": replace,
        "why": "fixture",
        "tests": [{"kind": "unit", "pattern": "test_guarded.py"}],
        **extra,
    }


class PatchTest(unittest.TestCase):
    def test_the_text_to_break_must_occur_exactly_once(self) -> None:
        text = "a\nb\na\n"
        self.assertEqual(breaks.apply_patch(text, guard("g", "b", "c")), "a\nc\na\n")
        with self.assertRaises(ValueError):
            breaks.apply_patch(text, guard("g", "a", "c"))
        with self.assertRaises(ValueError):
            breaks.apply_patch(text, guard("g", "z", "c"))


class SkipTest(unittest.TestCase):
    def test_a_skipped_case_is_red_in_the_baseline_and_only_that_case(self) -> None:
        import mcp_break_tests as tests

        group = {"kind": "acceptance", "names": ["decode", "import"]}
        text = "SKIPPED: test_decode: helpers are not contained\n"
        self.assertEqual(tests.red_keys(group, tests.SKIPPED_EXIT, text), {"acceptance:decode"})
        self.assertEqual(tests.red_keys(group, 0, text), set())
        reason = tests.red_reason({"tests": [group]}, {"acceptance:decode"})
        self.assertEqual(reason, "acceptance:decode fails or skips before anything is broken")

    def test_sdk_cases_get_their_own_baseline_groups(self) -> None:
        import mcp_break_tests as tests

        guards = [
            {"tests": [{"kind": "acceptance", "names": ["a", "b"]}]},
            {"tests": [{"kind": "acceptance", "names": ["c"], "client": "sdk"}]},
        ]
        self.assertEqual(
            tests.baseline_tests(guards),
            [
                {"kind": "acceptance", "names": ["a", "b"]},
                {"kind": "acceptance", "names": ["c"], "client": "sdk"},
            ],
        )


class QuietTest(unittest.TestCase):
    def test_an_editor_window_step_waits_for_a_quiet_machine(self) -> None:
        import mcp_break_tests as tests

        loads = iter([(12.0, 0, 0), (9.0, 0, 0), (3.0, 0, 0), (3.0, 0, 0)])
        log = Path(tempfile.mkdtemp(prefix="gzq-bt-", dir="/tmp")) / "quiet.log"
        self.addCleanup(shutil.rmtree, log.parent, ignore_errors=True)
        original = (tests.os.getloadavg, tests.QUIET_POLL_SECONDS)
        tests.os.getloadavg, tests.QUIET_POLL_SECONDS = (lambda: next(loads)), 0
        try:
            tests.wait_for_quiet(log)
        finally:
            tests.os.getloadavg, tests.QUIET_POLL_SECONDS = original
        self.assertIn("1-minute load 3.0, quiet", log.read_text())
        self.assertRaises(StopIteration, next, loads)


class TimedTest(unittest.TestCase):
    TIMED = "journal_at_its_full_limits_stays_within_budget"
    OTHER = "operation_conflict_is_refused"

    def setting(self) -> Any:
        import mcp_break_tests as tests

        options = argparse.Namespace(gate="gate", env=[], media_tools=None, gui_slots=16)
        return tests.Setting(tree=Path("/tree"), app=Path("/app/OpenToonz"), options=options)

    def test_the_cases_that_read_the_clock_are_marked(self) -> None:
        import mcp_break_tests as tests

        marked = {
            "start_reads_the_journal_after_its_checkpoint",
            "calls_at_the_receipt_limit_stay_within_budget",
            "read_only_inventory_bounds_its_rows",
            self.TIMED,
        }
        self.assertLessEqual(marked, tests.timed_cases())
        self.assertNotIn(self.OTHER, tests.timed_cases())

    def test_a_timed_case_runs_alone_on_a_quiet_machine_after_the_others(self) -> None:
        import mcp_break_tests as tests

        group = {"kind": "acceptance", "names": [self.TIMED, self.OTHER]}
        steps = tests.acceptance_steps(group, self.setting())
        self.assertEqual(
            [(step.names, step.weight, step.quiet) for step in steps],
            [((self.OTHER,), 1, False), ((self.TIMED,), 16, True)],
        )
        self.assertEqual(steps[1].argv[-1], self.TIMED)
        self.assertEqual(tests.gated(steps[1].argv, 16, self.setting().options)[:2], ["gate", "16"])

    def test_a_group_of_one_kind_of_case_is_one_step(self) -> None:
        import mcp_break_tests as tests

        for names in ([self.OTHER, "another"], [self.TIMED]):
            group = {"kind": "acceptance", "names": names}
            self.assertEqual(len(tests.acceptance_steps(group, self.setting())), 1)

    def test_a_failing_timed_step_makes_only_its_own_cases_red_in_the_baseline(self) -> None:
        import mcp_break_tests as tests

        log = Path(tempfile.mkdtemp(prefix="gzq-bt-", dir="/tmp")) / "baseline.log"
        self.addCleanup(shutil.rmtree, log.parent, ignore_errors=True)
        group = {"kind": "acceptance", "names": [self.OTHER, self.TIMED]}
        original = tests.run_step
        tests.run_step = lambda step, setting, path: (1 if step.names == (self.TIMED,) else 0, "")
        try:
            red = tests.run_baseline_test(group, self.setting(), log)
        finally:
            tests.run_step = original
        self.assertEqual(red, {f"acceptance:{self.TIMED}"})


class NativeFailureTest(unittest.TestCase):
    def test_a_failed_journey_keeps_its_failing_lines_and_drops_its_scratch(self) -> None:
        import mcp_break_tests as tests

        root = Path(tempfile.mkdtemp(prefix="gzq-bt-", dir="/tmp"))
        self.addCleanup(shutil.rmtree, root, ignore_errors=True)
        scratch, log = root / "scratch", root / "journey.log"
        (scratch / "run").mkdir(parents=True)
        (scratch / "run" / "native-output.txt").write_text(
            "step one: PASS\nstep two: FAIL (18 ms)\n"
        )
        script = "import sys; sys.exit(3)"
        step = tests.Step([sys.executable, "-c", script], 0, 60, {}, scratch)
        setting = argparse.Namespace(options=argparse.Namespace(gate=""), tree=root)
        code, _text = tests.run_step(step, setting, log)
        self.assertEqual(code, 3)
        self.assertIn("step two: FAIL (18 ms)", log.read_text())
        self.assertNotIn("step one: PASS", log.read_text())
        self.assertFalse(scratch.exists())


class RunTest(unittest.TestCase):
    def setUp(self) -> None:
        self.directory = Path(tempfile.mkdtemp(prefix="gzq-bt-", dir="/tmp"))
        self.addCleanup(shutil.rmtree, self.directory, ignore_errors=True)
        self.repo = self.directory / "repo"
        self.repo.mkdir()
        make_repository(self.repo)

    def options(self, *extra: str, output: str = "out") -> argparse.Namespace:
        arguments = ["--repo", str(self.repo), "--output", str(self.directory / output), *extra]
        return breaks.parse_arguments(arguments)

    def statuses(self, guards: list[dict[str, Any]], *extra: str) -> dict[str, str]:
        outcomes = breaks.break_all(guards, self.options(*extra))
        return {outcome.guard: outcome.status for outcome in outcomes}

    def native_arguments(self, script: str) -> list[str]:
        path = self.directory / "build.py"
        path.write_text(script)
        build = f"{sys.executable} {path} {{worktree}} {{build}}"
        trees = str(self.directory / "trees")
        return ["--native-build", build, "--native-app", "{build}/app/app", "--build-root", trees]

    def test_a_guard_that_a_test_notices_is_killed_and_one_that_none_does_is_reported(self) -> None:
        guards = [
            guard("limit", "if value > 10:", "if value > 1000:"),
            guard("label", "'big' if value > 100", "'big' if value > 1000"),
        ]
        self.assertEqual(
            self.statuses(guards, "--lanes", "2"), {"limit": "killed", "label": "survived"}
        )
        text = (self.repo / "ci-scripts" / "guarded.py").read_text()
        self.assertEqual(text, GUARDED + "\n\n" + LIGHTLY_TESTED)
        self.assertEqual(list((self.directory / "out" / "lanes").iterdir()), [])

    def test_every_guard_has_a_log_and_a_saved_result(self) -> None:
        self.statuses([guard("limit", "if value > 10:", "if value > 1000:")])
        out = self.directory / "out"
        self.assertIn("test_limit", (out / "logs" / "limit.log").read_text())
        saved = json.loads((out / "results" / "limit.json").read_text())
        self.assertEqual(saved["outcome"]["status"], "killed")

    def test_the_report_names_survivors_and_missing_guards_and_fails(self) -> None:
        options = self.options()
        guards = [guard("label", "'big' if value > 100", "'big'"), guard("a", "x", "y")]
        outcomes = breaks.break_all(guards[:1], options)
        self.assertEqual(outcomes[0].status, "killed")
        survivor = breaks.Outcome("label", "survived", "every named test still passed")
        self.assertEqual(breaks.write_report([survivor], options, guards[:1]), 1)
        gaps = (options.output / "break-gaps.md").read_text()
        self.assertIn("- label (survived)", gaps)
        results = json.loads((options.output / "break-results.json").read_text())
        self.assertEqual(results["guards"][0]["guard"], "label")
        killed = breaks.Outcome("label", "killed")
        self.assertEqual(breaks.write_report([killed], options, guards[:1]), 0)
        self.assertEqual(breaks.write_report([killed], options, guards), 1)
        results = json.loads((options.output / "break-results.json").read_text())
        self.assertEqual(results["missing"], ["a"])

    def test_a_test_that_fails_before_anything_is_broken_makes_its_guards_errors(self) -> None:
        (self.repo / "ci-scripts" / "guarded.py").write_text("def limit(v):\n    return v\n")
        git(self.repo, "commit", "-q", "-am", "break the fixture")
        outcomes = breaks.break_all([guard("limit", "return v", "return 0")], self.options())
        self.assertEqual(outcomes[0].status, "error")
        self.assertIn("fails or skips before anything is broken", outcomes[0].detail)

    def test_an_acceptance_guard_without_an_app_is_not_run(self) -> None:
        acceptance = guard("limit", "x", "y")
        acceptance["tests"] = [{"kind": "acceptance", "names": ["anything"]}]
        self.assertEqual(self.statuses([acceptance]), {"limit": "not run"})

    def test_a_native_guard_without_a_build_command_is_not_run(self) -> None:
        native = guard("limit", "if value > 10:", "if value > 1000:", native=True)
        self.assertEqual(self.statuses([native]), {"limit": "not run"})

    def test_a_patch_that_no_longer_applies_is_invalid(self) -> None:
        self.assertEqual(self.statuses([guard("old", "text gone", "x")]), {"old": "invalid"})

    def test_a_native_guard_rebuilds_in_its_lane_and_runs_its_tests(self) -> None:
        extra = [*self.native_arguments(FAKE_BUILD), "--lanes", "2"]
        guards = [
            guard("limit", "if value > 10:", "if value > 1000:", native=True),
            guard("label", "'big' if value > 100", "'big' if value > 1000", native=True),
        ]
        self.assertEqual(self.statuses(guards, *extra), {"limit": "killed", "label": "survived"})
        self.assertEqual(list((self.directory / "trees").iterdir()), [])

    def test_a_build_that_changes_nothing_is_an_error(self) -> None:
        native = guard("limit", "if value > 10:", "if value > 1000:", native=True)
        outcome = breaks.break_all([native], self.options(*self.native_arguments(IDLE_BUILD)))[0]
        self.assertEqual(outcome.status, "error")
        self.assertIn("changed no file", outcome.detail)

    def test_a_commit_that_does_not_build_stops_the_run(self) -> None:
        native = guard("limit", "if value > 10:", "if value > 1000:", native=True)
        extra = self.native_arguments("raise SystemExit(3)\n")
        with self.assertRaises(SystemExit):
            breaks.break_all([native], self.options(*extra))

    def test_a_stopped_run_resumes_without_rerunning_finished_guards(self) -> None:
        guards = [guard("limit", "if value > 10:", "if value > 1000:")]
        self.statuses(guards)
        log = self.directory / "out" / "logs" / "limit.log"
        before = log.read_text()
        self.assertEqual(self.statuses(guards, "--resume"), {"limit": "killed"})
        self.assertEqual(log.read_text(), before)
        with self.assertRaises(SystemExit):
            breaks.break_all(guards, self.options())

    def test_anchors_are_checked_against_the_committed_text(self) -> None:
        good = guard("limit", "if value > 10:", "if value > 1000:")
        stale = guard("old", "text that is gone", "x")
        outcomes = breaks.check_anchors(self.repo, [good, stale])
        self.assertEqual([o.status for o in outcomes], ["applies", "invalid"])

    def test_anchors_match_the_bytes_and_require_native_for_app_tests(self) -> None:
        source = self.repo / "toonz" / "sources" / "x.cpp"
        source.parent.mkdir(parents=True)
        source.write_bytes(b"int a() {\r\n  return 1;\r\n}\r\n")
        git(self.repo, "add", "-A")
        git(self.repo, "commit", "-q", "-m", "native file")
        app_test = [{"kind": "acceptance", "names": ["limit"]}]
        native = {"file": "toonz/sources/x.cpp", "tests": app_test}
        guards = [
            {**guard("crlf", "{\n  return 1;", "{\n  return 0;"), **native, "native": True},
            {**guard("flagless", "return 1;", "return 0;"), **native},
            {**guard("source-scan", "return 1;", "return 0;"), "file": "toonz/sources/x.cpp"},
            {**guard("native", "return 1;", "return 0;"), **native, "native": True},
        ]
        problems = {item["id"]: breaks.anchor_problem(self.repo, item) for item in guards}
        self.assertIn("occurs 0 times", problems["crlf"])
        self.assertIn('no "native": true', problems["flagless"])
        self.assertEqual((problems["source-scan"], problems["native"]), ("", ""))

    def test_anchors_report_a_test_that_does_not_exist(self) -> None:
        orphan = guard("limit", "if value > 10:", "if value > 1000:")
        orphan["tests"] = [{"kind": "unit", "pattern": "test_nothing.py"}]
        outcome = breaks.check_anchors(self.repo, [orphan])[0]
        self.assertEqual(outcome.status, "invalid")
        self.assertIn("no unit test file matches", outcome.detail)

    def test_the_plan_runs_nothing_and_says_what_cannot_run(self) -> None:
        table = self.directory / "guards.json"
        native = guard("limit", "if value > 10:", "if value > 1000:", native=True)
        table.write_text(json.dumps([native, guard("label", "'big'", "'small'")]))
        arguments = ["--repo", str(self.repo), "--guards", str(table), "--plan"]
        self.assertEqual(breaks.main(arguments), 0)
        self.assertFalse((self.directory / "out").exists())


class TableTest(unittest.TestCase):
    def test_every_guard_of_the_table_names_a_file_a_unique_id_and_a_test(self) -> None:
        table = json.loads(breaks.GUARDS.read_text())
        root = Path(__file__).resolve().parents[2]
        kinds = ("unit", "static", "acceptance", "domain", "gui", "live")
        self.assertEqual(len({g["id"] for g in table}), len(table))
        for entry in table:
            self.assertTrue((root / entry["file"]).is_file(), entry["id"])
            self.assertTrue(entry["tests"], entry["id"])
            self.assertNotEqual(entry["find"], entry["replace"], entry["id"])
            for test in entry["tests"]:
                self.assertIn(test["kind"], kinds, entry["id"])

    def test_every_patch_applies_once_to_the_text_of_this_checkout(self) -> None:
        table = json.loads(breaks.GUARDS.read_text())
        root = Path(__file__).resolve().parents[2]
        for entry in table:
            text = (root / entry["file"]).read_text(encoding="utf-8")
            breaks.apply_patch(text, entry)

    def test_every_test_a_guard_names_exists(self) -> None:
        table = json.loads(breaks.GUARDS.read_text())
        root = Path(__file__).resolve().parents[2]
        self.assertEqual(breaks.check_references(root, table), {})


if __name__ == "__main__":
    unittest.main()
