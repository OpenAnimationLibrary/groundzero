"""Prove the W7 matrix check fails for each way the matrix could overstate what is proven."""

from __future__ import annotations

import sys
import tempfile
import textwrap
import unittest
from pathlib import Path
from typing import Any
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_census
import mcp_w7_matrix as matrix
import mcp_w7_matrix_absence as absence
import mcp_w7_matrix_evidence as evidence
from mcp_drawing_matrix_evidence import Reach

CASE = "ci-scripts/mcp_acceptance.py::test_audio_clip_update_survives_save_and_reopen"
STRINGS = frozenset(
    {
        "audio.clip.update",
        "scene.open",
        "scene.save_copy",
        "error",
        "revision_conflict",
        "audio.mixdown",
        evidence.FRACTIONAL_RATE,
    }
)
CALLS = frozenset({"mutate", "failure"})
TOOL = {"origin": "worker", "toolset": "audio", "writes": True}


def reach(
    strings: frozenset[str] = STRINGS,
    calls: frozenset[str] = CALLS,
    module: str = "mcp_audio_cases",
) -> Reach:
    return Reach(strings, calls, "A case", module)


def census() -> dict[str, Any]:
    return {
        "platforms": {"qualified": ["macOS"], "not_recorded": ["Linux"]},
        "outcomes": [],
        "tools": {
            "audio.clip.update": TOOL,
            "audio.inspect": {**TOOL, "writes": False},
            "live.audio.clip.update": {**TOOL, "origin": "live_bridge"},
            "job.status": {**TOOL, "toolset": "core", "writes": False},
        },
    }


def data() -> dict[str, Any]:
    scope = {
        "toolsets": [],
        "prefixes": ["audio."],
        "names": [],
        "planned": {},
        "job_tools": [],
        "outside": {"live.": "Live variants are qualified by the live journeys"},
        "neutral": {},
    }
    rows = {
        tool: {column: matrix.seed_cell(column, tool, entry, scope) for column in matrix.COLUMN_IDS}
        for tool, entry in census()["tools"].items()
        if tool in {"audio.clip.update", "audio.inspect"}
    }
    rows["audio.clip.update"]["reopen"] = {"status": "proven", "cases": [CASE]}
    return {
        "schema_version": 1,
        "scope": scope,
        "platforms": {"macOS": {"latest_run": None}, "Linux": {"latest_run": None}},
        "runs": {},
        "capabilities": {
            name: {"state": "absent", "why": "Not offered until its row is proven"}
            for name in absence.RULES
        },
        "rows": rows,
    }


class RowTests(unittest.TestCase):
    def problems(self, changed: dict[str, Any], found: Reach | None = None) -> list[str]:
        with mock.patch.object(evidence, "reach_of", return_value=found or reach()):
            return matrix.check_rows(changed, census())

    def test_a_consistent_matrix_has_no_problem(self) -> None:
        self.assertEqual(self.problems(data()), [])

    def test_a_tool_in_scope_without_a_row_fails(self) -> None:
        changed = data()
        del changed["rows"]["audio.inspect"]
        found = self.problems(changed)
        self.assertEqual(len(found), 1)
        self.assertIn("audio.inspect has no parity row", found[0])

    def test_a_row_for_a_removed_tool_fails(self) -> None:
        changed = data()
        changed["rows"]["audio.gone"] = changed["rows"]["audio.clip.update"]
        self.assertIn("audio.gone is for a tool that is gone", self.problems(changed)[0])

    def test_a_case_without_a_fractional_rate_cannot_prove_that_column(self) -> None:
        changed = data()
        changed["rows"]["audio.clip.update"]["fractional_rate"] = {
            "status": "proven",
            "cases": [CASE],
        }
        plain = reach(strings=STRINGS - {evidence.FRACTIONAL_RATE})
        found = self.problems(changed, plain)
        self.assertTrue(any("never uses <fractional" in line for line in found))
        self.assertEqual(self.problems(changed), [])

    def test_a_mix_proof_needs_the_offline_mix(self) -> None:
        changed = data()
        changed["rows"]["audio.clip.update"]["mix_no_device"] = {
            "status": "proven",
            "cases": [CASE],
        }
        silent = reach(strings=STRINGS - {"audio.mixdown"})
        found = self.problems(changed, silent)
        self.assertTrue(any("never uses audio.mixdown" in line for line in found))

    def test_a_schema_only_case_is_refused(self) -> None:
        found = self.problems(data(), reach(module="mcp_declaration_cases"))
        self.assertIn("only checks schemas", found[0])

    def test_undo_is_never_proven(self) -> None:
        changed = data()
        changed["rows"]["audio.clip.update"]["undo"] = {"status": "proven", "cases": [CASE]}
        self.assertTrue(any("never proven" in line for line in self.problems(changed)))

    def test_a_job_tool_cannot_call_cancellation_not_applicable(self) -> None:
        changed = data()
        changed["scope"]["job_tools"] = ["audio.clip.update"]
        self.assertTrue(any("runs as a job" in line for line in self.problems(changed)))


class SeedTests(unittest.TestCase):
    def test_a_read_has_nothing_to_reopen_or_undo(self) -> None:
        scope = data()["scope"]
        for column in matrix.COLUMN_IDS:
            cell = matrix.seed_cell(column, "audio.inspect", {**TOOL, "writes": False}, scope)
            self.assertEqual(cell["status"], "not_applicable", column)

    def test_a_write_has_no_undo_and_a_gap_for_every_other_proof(self) -> None:
        scope = data()["scope"]
        seeds = {
            column: matrix.seed_cell(column, "audio.clip.update", TOOL, scope)
            for column in matrix.COLUMN_IDS
        }
        self.assertEqual(seeds["undo"]["status"], "not_available")
        self.assertEqual(seeds["cancellation"]["status"], "not_applicable")
        self.assertEqual(seeds["mix_no_device"]["status"], "not_proven")
        self.assertEqual(seeds["fractional_rate"]["status"], "not_proven")

    def test_a_neutral_entry_wins_by_its_longest_prefix(self) -> None:
        scope = data()["scope"]
        scope["neutral"] = {
            "fractional_rate": {
                "audio.": "the sound tools of this family all use the frame rate",
                "audio.clip.update": "an update keeps the clip's frames and only its source",
            }
        }
        cell = matrix.seed_cell("fractional_rate", "audio.clip.update", TOOL, scope)
        self.assertEqual(cell["status"], "not_applicable")
        self.assertIn("keeps the clip's frames", cell["reason"])


class AbsenceTests(unittest.TestCase):
    def test_a_family_tool_without_a_row_fails_even_outside_the_scope_data(self) -> None:
        tools = {"cast.new_tool": TOOL, "live.cast.new_tool": TOOL, "scene.open": TOOL}
        found = absence.check_families(data(), tools)
        self.assertEqual(len(found), 1)
        self.assertIn("cast.new_tool is advertised", found[0])

    def test_a_tool_that_describes_undo_is_found_and_a_denial_is_not(self) -> None:
        tools = {
            "audio.clip.update": {"description": "Move a clip. Undo restores the old place."},
            "audio.clip.place": {"description": "Place a clip. There is no undo."},
            "audio.clip.remove": {"effects": {"undo": "native"}, "description": "Remove."},
        }
        found = absence.w7_undo(tools, set(tools))
        self.assertEqual(found, ["audio.clip.remove", "audio.clip.update"])

    def test_an_output_device_tool_is_found_by_its_name(self) -> None:
        tools = {"audio.play": {}, "audio.mixdown": {}, "audio.monitor": {}}
        self.assertEqual(absence.output_device_tool(tools, set()), ["audio.monitor", "audio.play"])


class EvidenceTests(unittest.TestCase):
    def reach_of(self, source: str, function: str) -> Reach:
        with tempfile.TemporaryDirectory() as directory:
            Path(directory, "mcp_fake_cases.py").write_text(textwrap.dedent(source))
            found = evidence.RateSources(Path(directory)).reach("mcp_fake_cases", function)
        assert found is not None
        return found

    def test_a_fractional_rate_literal_in_a_case_or_its_constants_is_seen(self) -> None:
        source = """
            RATES = ((24, 48000), (23.976, 44100))
            def direct(case):
                case.call("scene.create", frame_rate=29.97)
            def through_a_constant(case):
                for rate, _ in RATES:
                    case.call("scene.create", frame_rate=rate)
            def whole(case):
                case.call("scene.create", frame_rate=24)
                case.call("scene.create", frame_rate=0.5)
        """
        self.assertIn(evidence.FRACTIONAL_RATE, self.reach_of(source, "direct").strings)
        self.assertIn(evidence.FRACTIONAL_RATE, self.reach_of(source, "through_a_constant").strings)
        self.assertNotIn(evidence.FRACTIONAL_RATE, self.reach_of(source, "whole").strings)


class RepositoryTests(unittest.TestCase):
    def test_the_stored_matrix_is_current_and_renders(self) -> None:
        stored, listed = matrix.load_data(), mcp_census.load_census()
        self.assertEqual(matrix.check_data(stored, listed), [])
        self.assertIn("# W7 parity matrix", matrix.document_of(stored, listed))


if __name__ == "__main__":
    unittest.main()
