"""Prove the release journeys' registry, the runner's command lines and the log readers."""

from __future__ import annotations

import contextlib
import copy
import io
import os
import re
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_install_cases as install
import mcp_release_journey_registry as registry
import mcp_release_journeys as runner
import mcp_release_matrix_record as recording
import mcp_release_stage as stage
from mcp_drawing_matrix_evidence import Reach

PLAIN = "ci-scripts/mcp_acceptance.py::test_plain"
HOOKED = "ci-scripts/mcp_acceptance.py::test_hooked"


def reach_of(case_id: str) -> Reach | None:
    """Two stand-in cases: one plain, one that passes a test option."""
    strings = {PLAIN: frozenset({"scene.open"}), HOOKED: frozenset({"--test-write-fault"})}
    if case_id not in strings:
        return None
    return Reach(strings[case_id], frozenset({"success"}), "A case", "mcp_acceptance")


def census() -> dict[str, Any]:
    def outcome(name: str, kind: str) -> dict[str, Any]:
        return {"id": name, "disposition": {"kind": kind}}

    return {
        "outcomes": [
            outcome("a.released", "implemented"),
            outcome("b.released", "implemented"),
            outcome("c.planned", "planned"),
            outcome("d.unsupported", "unsupported"),
        ]
    }


def journey(**changes: Any) -> dict[str, Any]:
    found: dict[str, Any] = {
        "title": "A journey",
        "applies": "yes",
        "why": "the tools it uses are released and its case shows them working end to end",
        "outcomes": ["a.released", "b.released"],
        "carriers": [{"kind": "case", "id": PLAIN}],
    }
    found.update(changes)
    return found


def whole(**changes: Any) -> dict[str, Any]:
    """A registry in which every journey is the same well-formed one."""
    return {
        "schema_version": 1,
        "journeys": {name: {**journey(), **changes} for name in registry.JOURNEY_IDS},
    }


class RegistryCheckTest(unittest.TestCase):
    """The registry cannot say more than the census and the scripts allow."""

    def problems(self, found: dict[str, Any]) -> list[str]:
        return registry.check_registry(found, census(), reach_of)

    def test_a_well_formed_registry_has_no_problem(self) -> None:
        self.assertEqual(self.problems(whole()), [])

    def test_the_journeys_are_j01_to_j18_in_order(self) -> None:
        found = whole()
        del found["journeys"]["J18"]
        self.assertTrue(any("J01 to J18" in item for item in self.problems(found)))

    def test_a_case_that_needs_a_test_option_cannot_carry_a_journey(self) -> None:
        found = whole(carriers=[{"kind": "case", "id": HOOKED}])
        self.assertTrue(any("test option" in item for item in self.problems(found)))

    def test_a_case_that_does_not_exist_cannot_carry_a_journey(self) -> None:
        found = whole(carriers=[{"kind": "case", "id": f"{registry.ACCEPTANCE}::test_gone"}])
        self.assertTrue(any("does not exist" in item for item in self.problems(found)))

    def test_a_journey_that_does_not_apply_has_no_carrier_and_no_released_outcome(self) -> None:
        found = whole(applies="no", outcomes=["c.planned"], carriers=[])
        self.assertEqual(self.problems(found), [])
        found = whole(applies="no", outcomes=["a.released"], carriers=[])
        self.assertTrue(any("the census decides" in item for item in self.problems(found)))
        found = whole(applies="no", outcomes=["c.planned"])
        self.assertTrue(any("no carrier" in item for item in self.problems(found)))

    def test_a_journey_that_applies_needs_released_outcomes_and_a_carrier(self) -> None:
        found = whole(outcomes=["a.released", "c.planned"])
        self.assertTrue(any("the census decides" in item for item in self.problems(found)))
        found = whole(carriers=[])
        self.assertTrue(any("needs a carrier" in item for item in self.problems(found)))

    def test_a_journey_that_applies_in_part_names_released_and_unreleased_outcomes(self) -> None:
        found = whole(applies="partly", outcomes=["a.released", "d.unsupported"])
        self.assertEqual(self.problems(found), [])
        found = whole(applies="partly", outcomes=["a.released"])
        self.assertTrue(any("the census decides" in item for item in self.problems(found)))

    def test_an_outcome_the_census_lacks_is_named(self) -> None:
        found = whole(outcomes=["a.released", "z.gone"])
        self.assertTrue(any("z.gone" in item for item in self.problems(found)))

    def test_a_step_the_script_does_not_have_is_refused(self) -> None:
        carrier = {
            "kind": "journey",
            "script": "mcp_w7_journey.py",
            "modes": ["worker"],
            "steps": ["a step that is not in the script"],
        }
        self.assertTrue(
            any("has no step" in item for item in self.problems(whole(carriers=[carrier])))
        )

    def test_a_script_the_close_does_not_run_is_refused(self) -> None:
        carrier = {"kind": "journey", "script": "mcp_unknown.py", "modes": ["worker"], "steps": []}
        self.assertTrue(
            any("not a journey script" in item for item in self.problems(whole(carriers=[carrier])))
        )

    def test_a_fault_case_the_matrix_lacks_is_refused(self) -> None:
        carrier = {"kind": "faults", "cases": ["kill_after_rename", "no_such_fault"]}
        found = self.problems(whole(carriers=[carrier]))
        self.assertEqual(len(found), 18)
        self.assertTrue(all("no_such_fault" in item for item in found))

    def test_a_reason_is_required(self) -> None:
        self.assertTrue(any("say why" in item for item in self.problems(whole(why="short"))))

    def test_the_real_registry_names_scripts_steps_and_faults_that_exist(self) -> None:
        real = registry.load_registry()
        for name, entry in real["journeys"].items():
            for carrier in entry["carriers"]:
                if carrier["kind"] == "journey":
                    self.assertIn(carrier["script"], registry.SCRIPTS, name)
                    self.assertEqual(
                        registry._script_problems(name, carrier), [], f"{name} {carrier['script']}"
                    )
                if carrier["kind"] == "faults":
                    self.assertLessEqual(set(carrier["cases"]), registry.fault_names(), name)

    def test_the_installed_build_refuses_what_the_registry_calls_a_test_option(self) -> None:
        self.assertTrue(registry.needs_test_hook(["--test-write-fault"]))
        self.assertTrue(registry.needs_test_hook(["GROUNDZERO_TEST_CHILD_FAULT"]))
        self.assertFalse(registry.needs_test_hook(["scene.open", "--output-root"]))


class CommandTest(unittest.TestCase):
    """Each journey script is called with the options it takes, and only those."""

    CONTEXT: dict[str, Any] = {
        "executable": Path("/installed/OpenToonz"),
        "node": Path("/installed/node"),
        "adapter": Path("/stage"),
        "media_tools": Path("/media"),
        "fake_rhubarb": Path("/fake/rhubarb"),
    }

    def command(self, script: str, **changes: Any) -> list[str]:
        context = {**self.CONTEXT, **changes}
        return runner.journey_command(script, context, Path("/out") / script)

    def test_the_shot_takes_no_node_and_no_modes(self) -> None:
        found = self.command("mcp_shot.py")
        self.assertIn("--media-tools", found)
        self.assertNotIn("--node", found)
        self.assertNotIn("--modes", found)
        self.assertNotIn("--installed", found)

    def test_a_script_with_steps_that_need_a_test_option_is_told_it_is_installed(self) -> None:
        for script, row in registry.SCRIPTS.items():
            if script == "mcp_shot.py":
                continue
            found = self.command(script)
            self.assertEqual("--installed" in found, row["flag"], script)
            wanted = "worker,sdk" if runner.SDK_SUPPORTED else "worker"
            self.assertEqual(found[found.index("--modes") + 1], wanted)

    def test_the_w6_and_drawing_journeys_take_no_media_tools(self) -> None:
        self.assertNotIn("--media-tools", self.command("mcp_w6_journey.py"))
        self.assertNotIn("--media-tools", self.command("mcp_drawing_journey.py"))
        self.assertIn("--media-tools", self.command("mcp_w7_journey.py"))
        self.assertIn("--media-tools", self.command("mcp_w7_fx_journey.py"))

    def test_only_the_dialogue_journey_takes_the_fake_recognizer(self) -> None:
        self.assertIn("--fake-rhubarb", self.command("mcp_w7_journey.py"))
        self.assertNotIn("--fake-rhubarb", self.command("mcp_w7_fx_journey.py"))
        self.assertNotIn("--fake-rhubarb", self.command("mcp_w7_journey.py", fake_rhubarb=None))

    def test_every_flagged_script_accepts_the_flag(self) -> None:
        for script, row in registry.SCRIPTS.items():
            text = (registry.SCRIPTS_DIR / script).read_text(encoding="utf-8")
            sources = text
            if script.startswith("mcp_w7"):
                sources += (registry.SCRIPTS_DIR / "mcp_w7_journey_base.py").read_text("utf-8")
            self.assertEqual('"--installed"' in sources, row["flag"], script)


class RunRecordTest(unittest.TestCase):
    """What the runner reports about a run, and what recording keeps of it."""

    RUN: dict[str, Any] = {
        "cases": {
            "worker": {"passed": ["test_a"], "failed": [], "skipped": {}},
            "sdk": {"passed": ["test_a"], "failed": [], "skipped": {}},
        },
        "journeys": {"mcp_shot.py": {"modes": {"worker": {"status": "passed", "steps": {}}}}},
        "faults": {"kill_after_rename": "passed"},
    }

    def test_a_run_of_passes_passes_everything(self) -> None:
        self.assertTrue(runner.passed_everything(self.RUN))

    def test_a_failed_case_journey_or_fault_does_not(self) -> None:
        broken = copy.deepcopy(self.RUN)
        broken["cases"]["sdk"]["failed"] = ["test_b"]
        self.assertFalse(runner.passed_everything(broken))
        broken = copy.deepcopy(self.RUN)
        broken["journeys"]["mcp_shot.py"]["modes"]["worker"]["status"] = "failed"
        self.assertFalse(runner.passed_everything(broken))
        broken = copy.deepcopy(self.RUN)
        broken["faults"]["kill_after_rename"] = "failed"
        self.assertFalse(runner.passed_everything(broken))

    def test_a_journey_that_wrote_no_report_is_not_a_pass(self) -> None:
        broken = copy.deepcopy(self.RUN)
        broken["journeys"]["mcp_shot.py"] = {"modes": {}, "error": "wrote no proof.json"}
        self.assertFalse(runner.passed_everything(broken))
        self.assertIn("wrote no proof.json", "\n".join(runner.summarize(broken)))

    def test_recording_keeps_the_steps_and_drops_the_timing(self) -> None:
        full = {
            **self.RUN,
            "platform": "macOS",
            "recorded": "2026-11-28 10:00:00",
            "build": {},
            "identity": {},
            "journeys": {
                "mcp_shot.py": {
                    "modes": {"worker": {"status": "passed", "steps": {}}},
                    "seconds": 9,
                }
            },
        }
        entry = recording.run_entry(full, "a reason of some length here", None)
        self.assertEqual(
            entry["journeys"], {"mcp_shot.py": {"modes": full["journeys"]["mcp_shot.py"]["modes"]}}
        )
        self.assertNotIn("live", entry)
        live = {"status": "passed", "build_digest": "ab" * 32}
        self.assertEqual(
            recording.run_entry(full, "a reason of some length here", live)["live"], live
        )

    def test_a_run_file_that_lacks_a_part_is_refused(self) -> None:
        with self.assertRaises(SystemExit):
            recording.run_entry({"platform": "macOS"}, "a reason of some length here", None)


class LogReaderTest(unittest.TestCase):
    """The verbose output of the acceptance runner gives each test's result."""

    LOG = "\n".join(
        [
            "test_a (mcp_acceptance.NativeAcceptance.test_a) ... ok",
            "test_b (mcp_acceptance.NativeAcceptance.test_b) ... FAIL",
            "test_c (mcp_acceptance.NativeAcceptance.test_c) ... ERROR",
            "test_d (mcp_acceptance.NativeAcceptance.test_d) ... skipped 'worker-only: hooked'",
            "test_e (mcp_acceptance.NativeAcceptance.test_e)",
            "A docstring line ... ok",
            "Ran 5 tests in 1.0s",
        ]
    )

    def test_each_outcome_is_read(self) -> None:
        found = stage.parse_results(self.LOG)
        self.assertEqual(found["test_a"], ("passed", ""))
        self.assertEqual(found["test_b"], ("failed", ""))
        self.assertEqual(found["test_c"], ("failed", ""))
        self.assertEqual(found["test_d"], ("skipped", "worker-only: hooked"))
        self.assertEqual(found["test_e"], ("passed", ""))
        self.assertEqual(len(found), 5)

    def test_the_record_splits_passed_failed_and_skipped(self) -> None:
        record = stage.case_record(stage.parse_results(self.LOG))
        self.assertEqual(record["passed"], ["test_a", "test_e"])
        self.assertEqual(record["failed"], ["test_b", "test_c"])
        self.assertEqual(record["skipped"], {"test_d": "worker-only: hooked"})

    def test_every_shard_log_below_a_folder_is_merged(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            for shard, text in (
                ("shard-0", self.LOG.splitlines()[0]),
                ("shard-1", self.LOG.splitlines()[1]),
            ):
                (Path(folder) / shard).mkdir()
                (Path(folder) / shard / "acceptance.txt").write_text(text + "\n", encoding="utf-8")
            self.assertEqual(set(stage.read_results(Path(folder))), {"test_a", "test_b"})

    def test_a_journey_report_keeps_the_status_of_each_step(self) -> None:
        report = {
            "modes": {
                "worker": {
                    "status": "failed",
                    "steps": [{"step": "one"}, {"step": "two", "failed": "boom"}],
                },
                "sdk": {"status": "passed", "steps": [{"step": "one"}]},
            }
        }
        found = stage.condense_journey("mcp_w7_journey.py", report)
        self.assertEqual(
            found["modes"]["worker"],
            {"status": "failed", "steps": {"one": "passed", "two": "failed"}},
        )
        self.assertEqual(found["modes"]["sdk"]["status"], "passed")

    def test_the_shot_proof_is_one_worker_mode(self) -> None:
        self.assertEqual(
            stage.condense_journey("mcp_shot.py", {"status": "passed"}),
            {"modes": {"worker": {"status": "passed", "steps": {}}}},
        )
        self.assertEqual(
            stage.condense_journey("mcp_shot.py", {"status": "running"})["modes"]["worker"][
                "status"
            ],
            "failed",
        )


class PersonEnvironmentTest(unittest.TestCase):
    """The run is made as a person: the machine's environment, their own home, no overrides."""

    def test_the_person_keeps_the_machines_path_and_loses_the_loader_overrides(self) -> None:
        machine = {"PATH": "/usr/bin:/bin", "DYLD_LIBRARY_PATH": "/build", "QT_QPA_PLATFORM": "x"}
        with mock.patch.dict(os.environ, machine, clear=True):
            with stage.as_person(Path("/person")):
                self.assertEqual(os.environ["PATH"], "/usr/bin:/bin")
                self.assertEqual(os.environ["HOME"], str(Path("/person")))
                self.assertNotIn("DYLD_LIBRARY_PATH", os.environ)
                self.assertNotIn("QT_QPA_PLATFORM", os.environ)
            self.assertEqual(dict(os.environ), machine)

    @unittest.skipUnless(runner.SDK_SUPPORTED, "the SDK client mode needs a POSIX host")
    def test_the_client_runs_with_the_installed_node_first_when_the_path_is_unset(self) -> None:
        node = Path("/installed/node/bin/node")
        seen: list[str] = []

        def record(*_: Any, **__: Any) -> dict[str, Any]:
            seen.append(os.environ.get("PATH", ""))
            return {}

        context = {
            "media_tools": Path("/media"),
            "fixtures": Path("/build/mcp-fixtures"),
            "executable": Path("/installed/OpenToonz"),
            "node": node,
            "adapter": Path("/adapter"),
        }
        bin_folder = str(node.parent)
        for machine, expected in (
            ({}, bin_folder),
            ({"PATH": "/bin"}, os.pathsep.join([bin_folder, "/bin"])),
        ):
            with mock.patch.dict(os.environ, machine, clear=True):
                with mock.patch.object(runner, "run_mode_cases", record):
                    runner.run_cases(["test_a"], context, Path("/out"), 1)
                self.assertEqual(dict(os.environ), machine)
            self.assertEqual(seen[-1], expected)


class CasesFixturesTest(unittest.TestCase):
    """The cases run beside an unpacked archive, with no build tree above it, and still find the
    test-only programs: the run names the build's folder for them, as it names the media tools."""

    def commands(self, *, sdk: bool) -> list[list[str]]:
        found: list[list[str]] = []

        def record(
            _names: list[str],
            _count: int,
            _output: Path,
            command: list[str],
            timed: frozenset[str],
        ) -> int:
            self.assertIn("test_journal_at_its_full_limits_stays_within_budget", timed)
            found.append(command)
            return 0

        with tempfile.TemporaryDirectory() as folder:
            context = {
                "media_tools": Path("/media"),
                "fixtures": Path("/build/mcp-fixtures"),
                "executable": Path("/installed/OpenToonz"),
                "node": Path("/installed/node"),
                "adapter": Path("/stage"),
            }
            with mock.patch.object(runner, "SDK_SUPPORTED", sdk):
                with mock.patch.object(runner.mcp_shards, "run", record):
                    runner.run_cases(["test_a"], context, Path(folder), 1)
        return found

    def test_every_mode_is_given_the_fixtures_folder(self) -> None:
        for sdk in (False, True):
            commands = self.commands(sdk=sdk)
            self.assertEqual(len(commands), 2 if sdk else 1)
            for command in commands:
                self.assertEqual(command[command.index("--fixtures") + 1], "/build/mcp-fixtures")
                self.assertEqual(command[command.index("--media-tools") + 1], "/media")

    def arguments(self, *extra: str) -> Any:
        with tempfile.TemporaryDirectory() as folder:
            base = Path(folder).resolve()
            for name in ("media", "fixtures", "other"):
                (base / name).mkdir()
            (base / "fixtures" / "mcp_fake_rhubarb").write_bytes(b"")
            (base / "archive.zip").write_bytes(b"")
            argv = ["--archive", str(base / "archive.zip"), "--media-tools", str(base / "media")]
            argv += [
                "--output",
                str(base / "out"),
                *(item.replace("@", str(base)) for item in extra),
            ]
            return runner.parse_arguments(argv), base

    def test_the_fake_recognizers_folder_is_the_default_fixtures_folder(self) -> None:
        found, base = self.arguments("--fake-rhubarb", "@/fixtures/mcp_fake_rhubarb")
        self.assertEqual(found.fixtures, base / "fixtures")

    def test_a_named_fixtures_folder_wins(self) -> None:
        found, base = self.arguments(
            "--fixtures", "@/other", "--fake-rhubarb", "@/fixtures/mcp_fake_rhubarb"
        )
        self.assertEqual(found.fixtures, base / "other")
        self.assertEqual(found.fake_rhubarb, base / "fixtures" / "mcp_fake_rhubarb")

    def test_the_cases_are_refused_without_any_fixtures_folder(self) -> None:
        for only in ("cases", "cases,journeys", None):
            extra = ["--only", only] if only else []
            with contextlib.redirect_stderr(io.StringIO()) as error:
                with self.assertRaises(SystemExit):
                    self.arguments(*extra)
            self.assertIn("--fixtures", error.getvalue())

    def test_the_other_phases_need_no_fixtures_folder(self) -> None:
        found, _ = self.arguments("--only", "journeys,faults")
        self.assertIsNone(found.fixtures)


class StageAdapterTest(unittest.TestCase):
    """The staged adapter runs the installed `dist` beside the checkout's client."""

    def tree(self, base: Path) -> tuple[Path, Path]:
        app = base / install.APPLICATION
        (install.adapter(app) / "dist").mkdir(parents=True)
        (install.adapter(app) / "dist" / "cli.js").write_text("installed", encoding="utf-8")
        source = base / "checkout" / "tools" / "mcp"
        (source / "fixtures").mkdir(parents=True)
        (base / "checkout" / "ci-scripts").mkdir()
        (base / "checkout" / "ci-scripts" / "mcp_census.json").write_text("census", "utf-8")
        (source / "fixtures" / "native-client.mjs").write_text("client", encoding="utf-8")
        (source / "node_modules").mkdir()
        (source / "package.json").write_text("{}", encoding="utf-8")
        return app, source

    def test_dist_is_the_installed_one_and_the_client_is_the_checkouts(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            app, source = self.tree(Path(folder).resolve())
            staged = stage.stage_adapter(app, source, Path(folder).resolve() / "stage")
            self.assertEqual((staged / "dist").resolve(), (install.adapter(app) / "dist").resolve())
            self.assertEqual(
                (staged / "node_modules").resolve(), (source / "node_modules").resolve()
            )
            self.assertEqual(
                (staged / "fixtures" / "native-client.mjs").read_text("utf-8"), "client"
            )
            self.assertEqual((staged / "dist" / "cli.js").read_text("utf-8"), "installed")

    def test_the_census_is_where_the_client_looks_for_it(self) -> None:
        client = (Path(runner.__file__).parent.parent / "tools" / "mcp" / "fixtures").joinpath(
            "native-client.mjs"
        )
        looked = re.search(
            r'new URL\("([^"]*mcp_census\.json)", import\.meta\.url\)', client.read_text("utf-8")
        )
        self.assertIsNotNone(looked, "the client no longer reads the census beside its checkout")
        with tempfile.TemporaryDirectory() as folder:
            app, source = self.tree(Path(folder).resolve())
            staged = stage.stage_adapter(app, source, Path(folder).resolve() / "stage")
            found = os.path.normpath(staged / "fixtures" / looked.group(1))
            self.assertEqual(Path(found).read_text("utf-8"), "census")

    def test_a_checkout_without_a_census_is_named(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            app, source = self.tree(Path(folder).resolve())
            (source.parents[1] / "ci-scripts" / "mcp_census.json").unlink()
            with self.assertRaises(install.CaseFailure) as refused:
                stage.stage_adapter(app, source, Path(folder).resolve() / "stage")
            self.assertIn("mcp_census.json", str(refused.exception))

    def test_missing_dependencies_are_named(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            app, source = self.tree(Path(folder).resolve())
            (source / "node_modules").rmdir()
            with self.assertRaises(install.CaseFailure) as refused:
                stage.stage_adapter(app, source, Path(folder).resolve() / "stage")
            self.assertIn("node_modules", str(refused.exception))


if __name__ == "__main__":
    unittest.main()
