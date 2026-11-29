"""Prove the break-check plan: units, lanes, what cannot run, and the test commands per kind."""

from __future__ import annotations

import argparse
import os
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_break_lanes as lanes
import mcp_break_store as store
import mcp_break_tests as runner
import mcp_break_units as plan


def guard(name: str, file: str, *tests: dict[str, Any], native: bool = False) -> dict[str, Any]:
    return {
        "id": name,
        "file": file,
        "find": "a",
        "replace": "b",
        "why": "fixture",
        "tests": list(tests),
        "native": native,
    }


ACCEPTANCE = {"kind": "acceptance", "names": ["alpha", "beta"]}
LIVE = {"kind": "live", "names": ["oneEntryAndThreeWays"]}
GUI = {"kind": "gui", "script": "mcp_live_fx_oracle"}
UNIT = {"kind": "unit", "pattern": "test_x.py"}


def options(**changes: Any) -> argparse.Namespace:
    values = {
        "app": Path("/app/OpenToonz"),
        "node": Path("/bin/node"),
        "adapter": Path("/adapter"),
        "adapter_build": "tsc",
        "native_build": "build {worktree} {build}",
        "native_app": "{build}/app",
        "gate": "gate.py",
        "gui_slots": 16,
        "media_tools": None,
        "env": ["QT_QPA_PLATFORM=cocoa"],
    }
    return argparse.Namespace(**{**values, **changes})


class UnitsTest(unittest.TestCase):
    def test_guards_of_one_file_form_chunks_and_exclusive_work_goes_last(self) -> None:
        many = [guard(f"g{n}", "a.cpp", ACCEPTANCE, native=True) for n in range(5)]
        window = [guard("w", "b.cpp", LIVE, native=True)]
        units = plan.make_units([*window, *many], {}, chunk=2)
        self.assertEqual([len(unit.guards) for unit in units], [2, 2, 1, 1])
        self.assertEqual(units[-1].file, "b.cpp")
        self.assertGreater(units[-1].exclusive_seconds, 0)
        self.assertEqual(units[0].exclusive_seconds, 0)

    def test_acceptance_time_uses_the_recorded_durations(self) -> None:
        seconds = plan.test_seconds(ACCEPTANCE, {"test_alpha": 100.0, "test_beta": 50.0})
        self.assertEqual(seconds, plan.ESTIMATES["acceptance_start"] + 150.0)

    def test_lanes_stay_within_the_tree_budget_the_free_disk_and_the_units(self) -> None:
        self.assertEqual(plan.choose_lanes(8, 100, 4.0, 60.0, 500.0, 15.0), 8)
        self.assertEqual(plan.choose_lanes(20, 100, 4.0, 60.0, 500.0, 15.0), 15)
        self.assertEqual(plan.choose_lanes(20, 100, 4.0, 60.0, 55.0, 15.0), 10)
        self.assertEqual(plan.choose_lanes(8, 3, 4.0, 60.0, 500.0, 15.0), 3)
        self.assertEqual(plan.choose_lanes(8, 3, 4.0, 60.0, 10.0, 15.0), 1)

    def test_the_estimate_adds_exclusive_work_to_the_lane_work_divided_by_the_lanes(self) -> None:
        unit = plan.Unit("a.cpp", (), 800.0, 100.0)
        result = plan.estimate([unit], 4, seeding=False)
        self.assertEqual(result["wall_seconds"], 800.0 / 4 + 100.0)

    def test_guards_are_selected_by_id_and_by_kind(self) -> None:
        table = [guard("a", "x", UNIT), guard("b", "x", UNIT, LIVE), guard("c", "x", GUI)]
        self.assertEqual([g["id"] for g in plan.select_guards(table, ["a", "b"], [])], ["a", "b"])
        self.assertEqual([g["id"] for g in plan.select_guards(table, [], ["unit"])], ["a"])
        chosen = plan.select_guards(table, [], ["unit", "live"])
        self.assertEqual([g["id"] for g in chosen], ["a", "b"])


class BlockedTest(unittest.TestCase):
    def test_what_a_guard_needs_decides_whether_it_can_run(self) -> None:
        native = guard("n", "a.cpp", ACCEPTANCE, native=True)
        self.assertEqual(plan.blocked_reason(native, options()), "")
        self.assertIn("--native-build", plan.blocked_reason(native, options(native_build=None)))
        self.assertIn(
            "--app", plan.blocked_reason(guard("a", "a.py", ACCEPTANCE), options(app=None))
        )
        live = guard("l", "a.cpp", LIVE, native=True)
        self.assertIn("--adapter", plan.blocked_reason(live, options(adapter=None)))
        adapter = guard("t", "tools/mcp/src/x.ts", LIVE)
        self.assertIn("--adapter-build", plan.blocked_reason(adapter, options(adapter_build=None)))
        self.assertEqual(plan.blocked_reason(guard("u", "a.py", UNIT), options(app=None)), "")


class ReferencesTest(unittest.TestCase):
    def setUp(self) -> None:
        self.root = Path(tempfile.mkdtemp(prefix="gzq-bp-", dir="/tmp"))
        self.addCleanup(shutil.rmtree, self.root, ignore_errors=True)
        (self.root / "ci-scripts/tests").mkdir(parents=True)
        (self.root / "ci-scripts/tests/test_x.py").write_text("")
        (self.root / "ci-scripts/script.py").write_text("")
        (self.root / "toonz/sources/toonz/tests").mkdir(parents=True)
        (self.root / "toonz/sources/toonz/automation.cpp").write_text('{"AutomationAlphaTests", f}')
        (self.root / "toonz/sources/toonz/tests/mcp_live_a_test.cpp").write_text('named("caseOne"')
        (self.root / "a.cpp").write_text("")

    def problems(self, *tests: dict[str, Any]) -> str:
        found = plan.check_references(self.root, [guard("g", "a.cpp", *tests)], {"test_alpha"})
        return found.get("g", "")

    def test_a_guard_whose_names_all_exist_has_no_problem(self) -> None:
        good = [UNIT, {"kind": "static", "script": "script"}]
        good += [{"kind": "acceptance", "names": ["alpha"]}]
        good += [{"kind": "domain", "names": ["AutomationAlphaTests"]}]
        good += [{"kind": "live", "names": ["caseOne", "mcp_live_a_test.cpp::caseOne (copy)"]}]
        self.assertEqual(self.problems(*good), "")

    def test_each_kind_names_what_is_missing(self) -> None:
        self.assertIn("no unit test file", self.problems({"kind": "unit", "pattern": "test_y.py"}))
        self.assertIn("nothing.py", self.problems({"kind": "gui", "script": "nothing"}))
        self.assertIn("gamma", self.problems({"kind": "acceptance", "names": ["alpha", "gamma"]}))
        self.assertIn("Other", self.problems({"kind": "domain", "names": ["AutomationOtherTests"]}))
        self.assertIn("caseTwo", self.problems({"kind": "live", "names": ["caseTwo"]}))
        self.assertIn(
            "no.cpp::caseOne", self.problems({"kind": "live", "names": ["no.cpp::caseOne"]})
        )

    def test_a_missing_patched_file_is_reported(self) -> None:
        missing = guard("g", "gone.cpp", UNIT)
        found = plan.check_references(self.root, [missing], set())
        self.assertIn("gone.cpp does not exist", found["g"])


class CommandsTest(unittest.TestCase):
    def setting(self, **changes: Any) -> runner.Setting:
        settings = {
            "tree": Path("/repo"),
            "app": Path("/app/OpenToonz"),
            "options": options(),
            "adapter": Path("/adapter"),
        }
        return runner.Setting(**{**settings, **changes})

    def test_a_gui_step_holds_all_slots_and_gets_the_trees_stuff(self) -> None:
        step = runner.gui_steps(GUI, self.setting())[0]
        self.addCleanup(shutil.rmtree, step.scratch, ignore_errors=True)
        self.assertEqual(step.weight, 16)
        self.assertIn("ci-scripts/mcp_live_fx_oracle.py", step.argv)
        self.assertEqual(step.argv[step.argv.index("--stuff") + 1], "/repo/stuff")
        self.assertEqual(step.env["QT_QPA_PLATFORM"], "cocoa")

    def test_a_live_step_names_the_node_the_adapter_and_its_client(self) -> None:
        step = runner.live_steps(LIVE, self.setting())[0]
        self.addCleanup(shutil.rmtree, step.scratch, ignore_errors=True)
        self.assertIn("ci-scripts/mcp_live.py", step.argv)
        self.assertEqual(step.argv[step.argv.index("--adapter") + 1], "/adapter/dist/cli.js")
        self.assertEqual(
            step.argv[step.argv.index("--client") + 1], "/adapter/fixtures/live-client.mjs"
        )

    def test_a_domain_step_selects_the_named_groups(self) -> None:
        test = {"kind": "domain", "names": ["AutomationAlphaTests", "AutomationBetaTests"]}
        step = runner.domain_steps(test, self.setting())[0]
        self.addCleanup(shutil.rmtree, step.scratch, ignore_errors=True)
        self.assertIn("--test-domains", step.argv)
        self.assertEqual(
            step.env["GROUNDZERO_DOMAIN_TESTS"], "AutomationAlphaTests,AutomationBetaTests"
        )
        self.assertEqual(step.weight, 1)

    def test_an_acceptance_step_runs_the_runner_on_the_tree_and_the_app(self) -> None:
        step = runner.acceptance_steps(ACCEPTANCE, self.setting())[0]
        self.assertEqual(step.argv[step.argv.index("--acceptance-worktree") + 1], "/repo")
        self.assertEqual(step.argv[-2:], ["alpha", "beta"])

    def test_only_a_command_with_a_weight_goes_through_the_gate(self) -> None:
        opts = options()
        self.assertEqual(runner.gated(["x"], 3, opts), ["gate.py", "3", "x"])
        self.assertEqual(runner.gated(["x"], 0, opts), ["x"])
        self.assertEqual(runner.gated(["x"], 3, options(gate=None)), ["x"])


class VerdictTest(unittest.TestCase):
    def test_failures_name_the_failing_cases(self) -> None:
        text = "FAIL: test_alpha (mcp_acceptance.NativeAcceptance.test_alpha)\nFAILED (failures=1)"
        verdict = runner.verdict_of_failure(ACCEPTANCE, 1, text)
        self.assertEqual(verdict.killed_by, "alpha")
        domain = {"kind": "domain", "names": ["AutomationAlphaTests"]}
        text = "automation-worker: domain tests: AutomationAlphaTests: boom\n"
        self.assertEqual(
            runner.verdict_of_failure(domain, 2, text).killed_by, "AutomationAlphaTests"
        )

    def test_a_timeout_is_a_kill_and_says_so(self) -> None:
        verdict = runner.verdict_of_failure(UNIT, runner.TIMED_OUT, "")
        self.assertTrue(verdict.failed)
        self.assertIn("timed out", verdict.killed_by)

    def test_a_live_failure_that_names_no_case_of_the_guard_is_noted(self) -> None:
        seen = runner.verdict_of_failure(LIVE, 1, "named: oneEntryAndThreeWays: refused")
        self.assertEqual((seen.killed_by, seen.note), ("oneEntryAndThreeWays", ""))
        unseen = runner.verdict_of_failure(LIVE, 1, "some other failure")
        self.assertIn("no case named", unseen.note)

    def test_the_baseline_runs_each_case_once_and_blames_only_what_failed(self) -> None:
        guards = [
            guard("a", "x", {"kind": "acceptance", "names": ["a", "b"]}),
            guard("b", "x", {"kind": "acceptance", "names": ["b", "c"]}, LIVE, GUI, UNIT),
            guard("c", "x", LIVE),
        ]
        tests = runner.baseline_tests(guards)
        self.assertEqual(
            [t["names"] for t in tests if t["kind"] == "acceptance"], [["a", "b", "c"]]
        )
        self.assertEqual(sorted(t["kind"] for t in tests), ["acceptance", "gui", "live", "unit"])
        red = runner.red_keys(tests[0], 1, "ERROR: test_b (x.y)\n")
        self.assertEqual(red, {"acceptance:b"})
        self.assertEqual(
            runner.red_keys(tests[0], 1, "crashed"),
            {"acceptance:a", "acceptance:b", "acceptance:c"},
        )
        self.assertIn("acceptance:b", runner.red_reason(guards[0], red))
        self.assertEqual(runner.red_reason(guards[2], red), "")


class CommandTest(unittest.TestCase):
    def test_a_command_that_outlives_its_limit_is_stopped_with_its_children(self) -> None:
        directory = Path(tempfile.mkdtemp(prefix="gzq-bc-", dir="/tmp"))
        self.addCleanup(shutil.rmtree, directory, ignore_errors=True)
        log = directory / "log"
        code, _ = runner.run_command(["sleep", "60"], directory, log, 1)
        self.assertEqual(code, runner.TIMED_OUT)
        self.assertIn("[timed out]", log.read_text())
        code, text = runner.run_command(["echo", "hello"], directory, log, 30)
        self.assertEqual((code, text.strip().splitlines()[-1]), (0, "hello"))


class StoreTest(unittest.TestCase):
    def setUp(self) -> None:
        self.root = Path(tempfile.mkdtemp(prefix="gzq-bs-", dir="/tmp"))
        self.addCleanup(shutil.rmtree, self.root, ignore_errors=True)

    def test_only_final_results_of_an_unchanged_guard_are_resumed(self) -> None:
        run = store.Store(self.root, "c" * 40, resume=False)
        known = guard("a/b", "x", UNIT)
        run.save(known, store.Outcome("a/b", "killed", killed_by="t"))
        again = store.Store(self.root, "c" * 40, resume=True)
        self.assertEqual(again.load(known).killed_by, "t")
        self.assertIsNone(again.load({**known, "replace": "other"}))
        run.save(known, store.Outcome("a/b", "error", "build failed"))
        self.assertIsNone(again.load(known))

    def test_a_run_of_another_commit_or_without_resume_is_refused(self) -> None:
        store.Store(self.root, "c" * 40, resume=False)
        with self.assertRaises(SystemExit):
            store.Store(self.root, "c" * 40, resume=False)
        with self.assertRaises(SystemExit):
            store.Store(self.root, "d" * 40, resume=True)

    def test_the_baseline_is_kept_for_a_resumed_run(self) -> None:
        run = store.Store(self.root, "c" * 40, resume=False)
        self.assertIsNone(run.load_baseline())
        run.save_baseline({"unit:x"})
        self.assertEqual(run.load_baseline(), {"unit:x"})


class FingerprintTest(unittest.TestCase):
    def test_the_fingerprint_changes_when_a_file_beside_the_app_is_rewritten(self) -> None:
        root = Path(tempfile.mkdtemp(prefix="gzq-bf-", dir="/tmp"))
        self.addCleanup(shutil.rmtree, root, ignore_errors=True)
        app = root / "app"
        self.assertEqual(lanes.fingerprint(app), ())
        app.write_text("one")
        before = lanes.fingerprint(app)
        written = app.stat()
        app.write_text("one")
        os.utime(app, ns=(written.st_atime_ns, written.st_mtime_ns + 1_000_000_000))
        self.assertNotEqual(lanes.fingerprint(app), before)


if __name__ == "__main__":
    unittest.main()
