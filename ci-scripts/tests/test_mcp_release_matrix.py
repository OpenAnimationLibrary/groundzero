"""Prove the release matrix takes its states only from recorded runs of the installed build."""

from __future__ import annotations

import contextlib
import io
import sys
import tempfile
import unittest
from collections import Counter
from pathlib import Path
from typing import Any
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_release_matrix as matrix
import mcp_release_matrix_rows as rows
import mcp_release_states as states

DIGEST = "ab" * 32
OTHER_DIGEST = "cd" * 32
CASE = "ci-scripts/mcp_acceptance.py::test_audio_mixdown_matches_independent_model"
TEST = "test_audio_mixdown_matches_independent_model"
IDENTITY = {
    "build": f"groundzero 1.8 digest {DIGEST}",
    "operating_system": "macos 27.2",
    "cpu": "arm64 (built for arm64)",
    "qt": "built 5.15.19, running 5.15.19",
    "graphics_backend": "cocoa",
    "fonts": "usable True",
    "codec": "mp4 media tools configured True",
}


def results(passed: list[str] | None = None, **kinds: Any) -> dict[str, Any]:
    """One client mode's results."""
    return {
        "passed": passed or [],
        "failed": kinds.get("failed", []),
        "skipped": kinds.get("skipped", {}),
    }


def run(**changes: Any) -> dict[str, Any]:
    """A well-formed run record of the macOS platform."""
    found: dict[str, Any] = {
        "platform": "macOS",
        "recorded": "2026-11-28 10:00:00",
        "reason": "the release run of the installed archive on the close build",
        "build": {
            "digest": DIGEST,
            "version": "1.8",
            "archive": "GroundZero-1.8-macOS-arm64.zip",
            "archive_sha256": "1" * 64,
            "executable_sha256": "2" * 64,
            "source_commit": "3" * 40,
        },
        "identity": dict(IDENTITY),
        "cases": {"worker": results([TEST]), "sdk": results([TEST])},
        "journeys": {},
        "faults": {},
    }
    found.update(changes)
    return found


def data_of(*recorded: dict[str, Any]) -> dict[str, Any]:
    """Matrix data whose macOS platform has the given run as its latest."""
    found: dict[str, Any] = {
        "schema_version": 1,
        "platforms": {"macOS": {"latest_run": None}, "Linux": {"latest_run": None}},
        "runs": {},
    }
    if recorded:
        found["runs"]["macOS-1"] = recorded[0]
        found["platforms"]["macOS"]["latest_run"] = "macOS-1"
    return found


class CaseStateTest(unittest.TestCase):
    """A case is passed only when a run says so in both client modes."""

    def test_no_run_leaves_a_case_unverified(self) -> None:
        self.assertEqual(states.case_state(None, TEST), (states.UNVERIFIED, states.NO_RUN))

    def test_a_pass_needs_both_client_modes(self) -> None:
        worker_only = run(cases={"worker": results([TEST]), "sdk": results()})
        state, why = states.case_state(worker_only, TEST)
        self.assertEqual(state, states.UNVERIFIED)
        self.assertIn("sdk", why)

    def test_a_pass_in_both_modes_is_passed(self) -> None:
        self.assertEqual(states.case_state(run(), TEST), (states.PASSED, ""))

    def test_a_worker_only_case_skipped_through_the_client_is_passed(self) -> None:
        skipped = {TEST: "worker-only: needs the --test-path-swap test hook"}
        found = run(cases={"worker": results([TEST]), "sdk": results(skipped=skipped)})
        self.assertEqual(states.case_state(found, TEST), (states.PASSED, ""))

    def test_a_failure_in_either_mode_is_failed(self) -> None:
        for broken in ("worker", "sdk"):
            cases = {"worker": results([TEST]), "sdk": results([TEST])}
            cases[broken] = results(failed=[TEST])
            state, why = states.case_state(run(cases=cases), TEST)
            self.assertEqual(state, states.FAILED)
            self.assertIn(broken, why)

    def test_a_skip_with_its_reason_is_unavailable(self) -> None:
        skipped = {TEST: "ffmpeg is not configured"}
        found = run(cases={"worker": results(skipped=skipped), "sdk": results([TEST])})
        state, why = states.case_state(found, TEST)
        self.assertEqual(state, states.UNAVAILABLE)
        self.assertIn("ffmpeg", why)

    def test_a_skip_through_the_client_for_another_reason_is_unavailable(self) -> None:
        skipped = {TEST: "no desktop session"}
        found = run(cases={"worker": results([TEST]), "sdk": results(skipped=skipped)})
        self.assertEqual(states.case_state(found, TEST)[0], states.UNAVAILABLE)


class FoldTest(unittest.TestCase):
    """A claim made of parts is no better than its worst part."""

    def test_a_failed_part_fails_the_claim(self) -> None:
        self.assertEqual(states.fold([states.PASSED, states.FAILED, states.UNVERIFIED]), "failed")

    def test_only_all_parts_passed_is_passed(self) -> None:
        self.assertEqual(states.fold([states.PASSED, states.PASSED]), states.PASSED)
        self.assertNotEqual(states.fold([states.PASSED, states.UNAVAILABLE]), states.PASSED)

    def test_an_unverified_part_outweighs_an_unavailable_one(self) -> None:
        self.assertEqual(states.fold([states.UNAVAILABLE, states.UNVERIFIED]), states.UNVERIFIED)
        self.assertEqual(states.fold([states.UNAVAILABLE, states.PASSED]), states.UNAVAILABLE)

    def test_a_claim_without_parts_is_unverified(self) -> None:
        self.assertEqual(states.fold([]), states.UNVERIFIED)


class JourneyStateTest(unittest.TestCase):
    """A journey is decided by the steps it names, in each mode it names."""

    CARRIER = {
        "kind": "journey",
        "script": "mcp_w7_journey.py",
        "modes": ["worker", "sdk"],
        "steps": ["one", "two"],
    }

    def journeys(self, worker: dict[str, str], sdk: dict[str, str]) -> dict[str, Any]:
        modes = {
            "worker": {"status": "passed", "steps": worker},
            "sdk": {"status": "passed", "steps": sdk},
        }
        return {"mcp_w7_journey.py": {"modes": modes}}

    def test_every_step_in_every_mode_passes(self) -> None:
        both = {"one": "passed", "two": "passed"}
        found = run(journeys=self.journeys(both, both))
        self.assertEqual(states.carrier_state(found, self.CARRIER), (states.PASSED, ""))

    def test_a_step_the_carrier_does_not_name_does_not_decide_it(self) -> None:
        both = {"one": "passed", "two": "passed"}
        other = {"one": "passed", "two": "passed", "three": "failed"}
        found = run(journeys=self.journeys(both, other))
        self.assertEqual(states.carrier_state(found, self.CARRIER)[0], states.PASSED)
        broken = {"one": "passed", "two": "failed"}
        found = run(journeys=self.journeys(both, broken))
        state, why = states.carrier_state(found, self.CARRIER)
        self.assertEqual(state, states.FAILED)
        self.assertIn("two", why)

    def test_a_step_missing_from_the_report_is_unverified(self) -> None:
        both = {"one": "passed"}
        found = run(journeys=self.journeys(both, both))
        state, why = states.carrier_state(found, self.CARRIER)
        self.assertEqual(state, states.UNVERIFIED)
        self.assertIn("two", why)

    def test_a_script_the_run_did_not_run_is_unverified(self) -> None:
        self.assertEqual(states.carrier_state(run(), self.CARRIER)[0], states.UNVERIFIED)

    def test_a_whole_script_carrier_takes_the_mode_status(self) -> None:
        carrier = {"kind": "journey", "script": "mcp_shot.py", "modes": ["worker"], "steps": []}
        shot = {"mcp_shot.py": {"modes": {"worker": {"status": "failed", "steps": {}}}}}
        self.assertEqual(states.carrier_state(run(journeys=shot), carrier)[0], states.FAILED)
        shot["mcp_shot.py"]["modes"]["worker"]["status"] = "passed"
        self.assertEqual(states.carrier_state(run(journeys=shot), carrier)[0], states.PASSED)

    def test_the_live_journey_counts_only_for_the_runs_own_build(self) -> None:
        carrier = {"kind": "live"}
        own = run(live={"status": "passed", "build_digest": DIGEST})
        other = run(live={"status": "passed", "build_digest": OTHER_DIGEST})
        self.assertEqual(states.carrier_state(own, carrier)[0], states.PASSED)
        state, why = states.carrier_state(other, carrier)
        self.assertEqual(state, states.UNVERIFIED)
        self.assertIn("another build", why)
        self.assertEqual(states.carrier_state(run(), carrier)[0], states.UNVERIFIED)

    def test_fault_cases_are_decided_one_by_one(self) -> None:
        carrier = {"kind": "faults", "cases": ["kill_after_rename", "disk_full"]}
        found = run(faults={"kill_after_rename": "passed", "disk_full": "skipped"})
        self.assertEqual(states.carrier_state(found, carrier)[0], states.UNAVAILABLE)
        found = run(faults={"kill_after_rename": "passed"})
        self.assertEqual(states.carrier_state(found, carrier)[0], states.UNVERIFIED)
        found = run(faults={"kill_after_rename": "failed", "disk_full": "passed"})
        self.assertEqual(states.carrier_state(found, carrier)[0], states.FAILED)


class DecidingCaseTest(unittest.TestCase):
    """The case that decides a tool is one the installed build can run."""

    ENTRY = {
        "origin": "worker",
        "toolset": "audio",
        "writes": True,
        "tests": [
            "ci-scripts/mcp_acceptance.py::test_needs_a_hook",
            "ci-scripts/mcp_acceptance.py::test_plain",
            "toonz/sources/toonz/tests/automation_audio_test.cpp",
        ],
    }

    def test_a_case_that_needs_a_test_option_is_passed_over(self) -> None:
        case, why = rows.deciding_case(
            "audio.clip.place", self.ENTRY, {}, lambda case: not case.endswith("needs_a_hook")
        )
        self.assertEqual(case, "ci-scripts/mcp_acceptance.py::test_plain")
        self.assertEqual(why, "")

    def test_a_case_the_census_did_not_list_decides_when_every_listed_one_needs_an_option(
        self,
    ) -> None:
        other = "ci-scripts/mcp_acceptance.py::test_unlisted"
        coverage = {other: Counter({"audio.clip.place": 2})}
        case, _why = rows.deciding_case(
            "audio.clip.place", self.ENTRY, coverage, lambda case: case == other
        )
        self.assertEqual(case, other)

    def test_a_tool_whose_cases_all_need_an_option_has_no_deciding_case(self) -> None:
        case, why = rows.deciding_case("audio.clip.place", self.ENTRY, {}, lambda _case: False)
        self.assertIsNone(case)
        self.assertEqual(why, rows.HOOK_REASON)

    def test_a_tool_no_acceptance_case_calls_says_so(self) -> None:
        entry = {**self.ENTRY, "tests": []}
        case, why = rows.deciding_case("audio.clip.place", entry, {}, lambda _case: True)
        self.assertIsNone(case)
        self.assertEqual(why, rows.NONE_REASON)

    def test_a_live_bridge_tool_has_no_deciding_case(self) -> None:
        entry = {**self.ENTRY, "origin": "live_bridge", "tests": ["tools/mcp/src/live.test.ts"]}
        case, why = rows.deciding_case("live.audio.clip", entry, {}, lambda _case: True)
        self.assertIsNone(case)
        self.assertEqual(why, rows.LIVE_REASON)


def census() -> dict[str, Any]:
    tool = {"origin": "worker", "toolset": "audio", "writes": True, "tests": [CASE]}
    return {
        "platforms": {"qualified": ["macOS"], "not_recorded": ["Linux"]},
        "tools": {"audio.mixdown": tool, "audio.inspect": {**tool, "writes": False}},
        "outcomes": [
            {
                "id": "audio.mixdown_outcome",
                "domain": "Production assets and timing",
                "classification": "exposed",
                "tools": ["audio.mixdown", "audio.inspect"],
                "disposition": {"kind": "implemented"},
            },
            {
                "id": "audio.later",
                "domain": "Production assets and timing",
                "classification": "optional",
                "tools": [],
                "disposition": {"kind": "planned", "milestone": "optional", "reason": "later"},
            },
        ],
    }


class RowsTest(unittest.TestCase):
    """The rows follow the census and the run; none is stored."""

    def rows_for(self, data: dict[str, Any]) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
        found = rows.tool_rows(data, census(), {}, lambda _case: True)
        return found, rows.outcome_rows(data, census(), found)

    def test_without_a_run_every_tool_and_outcome_is_unverified(self) -> None:
        tools, outcomes = self.rows_for(data_of())
        for row in tools:
            self.assertEqual(row["states"]["macOS"][0], states.UNVERIFIED)
        self.assertEqual(outcomes[0]["states"]["macOS"], states.UNVERIFIED)

    def test_a_passed_case_passes_its_tools_and_the_outcome_that_holds_them(self) -> None:
        tools, outcomes = self.rows_for(data_of(run()))
        self.assertEqual({row["states"]["macOS"][0] for row in tools}, {states.PASSED})
        self.assertEqual(outcomes[0]["states"]["macOS"], states.PASSED)

    def test_another_platform_is_not_covered_by_a_macos_run(self) -> None:
        tools, outcomes = self.rows_for(data_of(run()))
        self.assertEqual({row["states"]["Linux"][0] for row in tools}, {states.UNVERIFIED})
        self.assertEqual(outcomes[0]["states"]["Linux"], states.UNVERIFIED)

    def test_a_failed_case_fails_the_outcome(self) -> None:
        broken = run(cases={"worker": results(failed=[TEST]), "sdk": results([TEST])})
        _tools, outcomes = self.rows_for(data_of(broken))
        self.assertEqual(outcomes[0]["states"]["macOS"], states.FAILED)

    def test_an_outcome_that_is_not_released_has_no_state(self) -> None:
        _tools, outcomes = self.rows_for(data_of(run()))
        self.assertEqual(outcomes[1]["states"], {})
        self.assertEqual(outcomes[1]["kind"], "planned")

    def test_a_platform_is_complete_only_when_everything_passed(self) -> None:
        data = data_of(run())
        tools, outcomes = self.rows_for(data)
        labels = rows.platform_labels(data, tools, outcomes, [])
        self.assertEqual(labels, {"macOS": "complete", "Linux": "no run"})
        tools[0]["states"]["macOS"] = (states.UNVERIFIED, "")
        self.assertEqual(rows.platform_labels(data, tools, outcomes, [])["macOS"], "incomplete")
        tools[0]["states"]["macOS"] = (states.FAILED, "")
        self.assertEqual(rows.platform_labels(data, tools, outcomes, [])["macOS"], "failed")

    def test_an_applicable_journey_that_is_unverified_keeps_the_platform_incomplete(self) -> None:
        data = data_of(run())
        tools, outcomes = self.rows_for(data)
        journeys = [
            {"applies": "yes", "states": {"macOS": (states.UNVERIFIED, ""), "Linux": ("", "")}}
        ]
        self.assertEqual(
            rows.platform_labels(data, tools, outcomes, journeys)["macOS"], "incomplete"
        )
        journeys[0]["applies"] = "no"
        self.assertEqual(rows.platform_labels(data, tools, outcomes, journeys)["macOS"], "complete")


class RunRecordTest(unittest.TestCase):
    """A recorded run must describe one build and both client modes."""

    def problems(self, found: dict[str, Any]) -> list[str]:
        return matrix.run_problems("macOS-1", found, data_of())

    def test_a_whole_run_has_no_problem(self) -> None:
        self.assertEqual(self.problems(run()), [])

    def test_a_run_needs_a_reason(self) -> None:
        self.assertTrue(any("reason" in item for item in self.problems(run(reason="x"))))

    def test_a_run_needs_both_client_modes(self) -> None:
        found = run(cases={"worker": results([TEST])})
        self.assertTrue(any("both client modes" in item for item in self.problems(found)))

    def test_the_build_digest_must_be_the_one_the_identity_reports(self) -> None:
        found = run()
        found["build"] = {**found["build"], "digest": OTHER_DIGEST}
        self.assertTrue(any("differs" in item for item in self.problems(found)))

    def test_the_build_must_say_which_archive_it_is(self) -> None:
        found = run()
        found["build"] = {key: value for key, value in found["build"].items() if key != "archive"}
        self.assertTrue(any("archive" in item for item in self.problems(found)))

    def test_a_run_of_an_unknown_platform_is_refused(self) -> None:
        self.assertTrue(any("platform" in item for item in self.problems(run(platform="Amiga"))))

    def test_a_journey_script_the_close_does_not_run_is_refused(self) -> None:
        found = run(journeys={"mcp_unknown.py": {"modes": {}}})
        self.assertTrue(any("mcp_unknown.py" in item for item in self.problems(found)))

    def test_a_latest_run_of_another_platform_is_refused(self) -> None:
        data = data_of(run(platform="Linux"))
        self.assertTrue(
            any("another platform" in item for item in matrix.check_data(data, census()))
        )

    def test_the_data_must_name_the_censuss_platforms(self) -> None:
        data = data_of()
        del data["platforms"]["Linux"]
        self.assertTrue(
            any("differ from the census" in item for item in matrix.check_data(data, census()))
        )

    def test_the_document_is_written_only_to_the_path_the_caller_gives(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "matrix.md"
            arguments = ["mcp_release_matrix.py", "--document", str(path)]
            with (
                mock.patch.object(sys, "argv", arguments),
                contextlib.redirect_stdout(io.StringIO()),
            ):
                status = matrix.main()
            self.assertEqual(status, 0)
            written = path.read_text(encoding="utf-8")
            self.assertTrue(written.startswith("# Release capability matrix"))
            self.assertIn(
                "Works with MCP clients such as Claude Code and Codex. "
                "Tested with the reference MCP client.",
                written,
            )
            self.assertEqual([item.name for item in Path(folder).iterdir()], ["matrix.md"])


if __name__ == "__main__":
    unittest.main()
