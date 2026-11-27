"""Prove the rig matrix check fails for each way the matrix could overstate what is proven."""

from __future__ import annotations

import copy
import sys
import unittest
from pathlib import Path
from typing import Any
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_census
import mcp_drawing_matrix
import mcp_rig_matrix as matrix
import mcp_rig_matrix_absence as absence
from mcp_drawing_matrix_evidence import Reach

CASE = "ci-scripts/mcp_acceptance.py::test_rig_hook_attach_renders_and_reopens"
STRINGS = frozenset(
    {
        "rig.pin.set",
        "scene.open",
        "scene.save_copy",
        "error",
        "world_changes",
        "render.preview",
        "revision_conflict",
    }
)
CALLS = frozenset({"mutate", "failure"})
TOOL = {"origin": "worker", "toolset": "rigging", "writes": True}


def reach(
    strings: frozenset[str] = STRINGS,
    calls: frozenset[str] = CALLS,
    module: str = "mcp_rig_cases",
) -> Reach:
    return Reach(strings, calls, "A case", module)


def census() -> dict[str, Any]:
    return {
        "platforms": {"qualified": ["macOS"], "not_recorded": ["Linux"]},
        "outcomes": [
            {"domain": "Rigging", "classification": "exposed", "tools": ["rig.pin.set"]},
            {"domain": "Rigging", "classification": "compositional", "tools": ["object.create"]},
        ],
        "tools": {
            "rig.pin.set": TOOL,
            "rig.skeleton.inspect": {**TOOL, "writes": False},
            "live.rig.pin.set": {**TOOL, "toolset": "rigging"},
            "job.status": {**TOOL, "toolset": "core", "writes": False},
        },
    }


def data() -> dict[str, Any]:
    scope = {
        "toolsets": ["rigging"],
        "prefixes": ["motion_path."],
        "names": [],
        "planned": {"timeline.retime": "Timing T3 has not landed yet in this worker"},
        "job_tools": [],
        "outside": {"live.": "Live variants are qualified by the live journeys"},
        "neutral": {},
    }
    rows = {
        tool: {column: matrix.seed_cell(column, tool, entry, scope) for column in matrix.COLUMN_IDS}
        for tool, entry in census()["tools"].items()
        if tool in {"rig.pin.set", "rig.skeleton.inspect"}
    }
    rows["rig.pin.set"]["reopen"] = {"status": "proven", "cases": [CASE]}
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
        with mock.patch.object(mcp_drawing_matrix, "reach_of", return_value=found or reach()):
            return matrix.check_rows(changed, census())

    def test_a_consistent_matrix_has_no_problem(self) -> None:
        self.assertEqual(self.problems(data()), [])

    def test_a_rig_tool_without_a_row_fails(self) -> None:
        changed = data()
        del changed["rows"]["rig.skeleton.inspect"]
        found = self.problems(changed)
        self.assertEqual(len(found), 1)
        self.assertIn("rig.skeleton.inspect has no parity row", found[0])

    def test_a_live_twin_needs_no_row(self) -> None:
        self.assertNotIn("live.rig.pin.set", data()["rows"])
        self.assertEqual(self.problems(data()), [])

    def test_a_row_for_a_removed_tool_fails(self) -> None:
        changed = data()
        changed["rows"]["rig.gone"] = changed["rows"]["rig.pin.set"]
        self.assertIn("rig.gone is for a tool that is gone", self.problems(changed)[0])

    def test_a_proven_cell_needs_a_case(self) -> None:
        changed = data()
        changed["rows"]["rig.pin.set"]["pixels"] = {"status": "proven", "cases": []}
        self.assertIn("proven without a case", self.problems(changed)[0])

    def test_a_case_that_does_not_exist_fails(self) -> None:
        with mock.patch.object(mcp_drawing_matrix, "reach_of", return_value=None):
            found = matrix.check_rows(data(), census())
        self.assertIn("is not an acceptance case", found[0])

    def test_a_schema_only_case_is_refused(self) -> None:
        found = self.problems(data(), reach(module="mcp_declaration_cases"))
        self.assertIn("only checks schemas", found[0])

    def test_a_case_that_does_not_name_the_tool_is_refused(self) -> None:
        found = self.problems(data(), reach(strings=STRINGS - {"rig.pin.set"}))
        self.assertTrue(any("does not name rig.pin.set" in line for line in found))

    def test_a_case_without_the_calls_the_proof_needs_is_refused(self) -> None:
        found = self.problems(data(), reach(strings=STRINGS - {"scene.open"}))
        self.assertTrue(any("never uses scene.open" in line for line in found))

    def test_a_refusal_proof_needs_a_refusal(self) -> None:
        changed = data()
        changed["rows"]["rig.pin.set"]["partial_failure"] = {"status": "proven", "cases": [CASE]}
        quiet = reach(strings=STRINGS - {"error"}, calls=frozenset({"mutate"}))
        self.assertTrue(any("checks no refusal" in line for line in self.problems(changed, quiet)))

    def test_undo_is_never_proven(self) -> None:
        changed = data()
        changed["rows"]["rig.pin.set"]["undo"] = {"status": "proven", "cases": [CASE]}
        self.assertTrue(any("never proven" in line for line in self.problems(changed)))

    def test_a_tool_that_reports_world_changes_cannot_call_the_proof_not_applicable(self) -> None:
        changed = data()
        changed["rows"]["rig.pin.set"]["world_changes"] = {
            "status": "not_applicable",
            "reason": "this tool is said to report no world change",
        }
        with mock.patch.object(matrix, "reports_world_changes", return_value=True):
            found = self.problems(changed)
        self.assertTrue(any("carries world_changes" in line for line in found))

    def test_a_job_tool_cannot_call_cancellation_not_applicable(self) -> None:
        changed = data()
        changed["scope"]["job_tools"] = ["rig.pin.set"]
        found = self.problems(changed)
        self.assertTrue(any("runs as a job" in line for line in found))


class SeedTests(unittest.TestCase):
    def test_a_read_has_nothing_to_reopen_or_undo(self) -> None:
        scope = data()["scope"]
        entry = {**TOOL, "writes": False}
        for column in matrix.COLUMN_IDS:
            cell = matrix.seed_cell(column, "rig.skeleton.inspect", entry, scope)
            self.assertEqual(cell["status"], "not_applicable", column)

    def test_a_write_has_no_undo_and_a_gap_for_every_other_proof(self) -> None:
        scope = data()["scope"]
        with mock.patch.object(matrix, "reports_world_changes", return_value=True):
            seeds = {c: matrix.seed_cell(c, "rig.pin.set", TOOL, scope) for c in matrix.COLUMN_IDS}
        self.assertEqual(seeds["undo"]["status"], "not_available")
        self.assertEqual(seeds["cancellation"]["status"], "not_applicable")
        self.assertEqual(seeds["reopen"]["status"], "not_proven")
        self.assertEqual(seeds["world_changes"]["status"], "not_proven")

    def test_a_neutral_entry_wins_by_its_longest_prefix(self) -> None:
        scope = data()["scope"]
        scope["neutral"] = {
            "pixels": {
                "note.": "annotations are never rendered at all",
                "note.update": "an update edits only the text, which is never rendered",
            }
        }
        cell = matrix.seed_cell("pixels", "note.update", TOOL, scope)
        self.assertEqual(cell["status"], "not_applicable")
        self.assertIn("update edits", cell["reason"])

    def test_update_keeps_a_filled_cell_and_reseeds_a_gap(self) -> None:
        changed = data()
        changed["rows"]["rig.pin.set"]["pixels"] = {"status": "proven", "cases": [CASE]}
        listed = census()
        with mock.patch.object(matrix, "reports_world_changes", return_value=False):
            matrix.update_rows(changed, listed)
        row = changed["rows"]["rig.pin.set"]
        self.assertEqual(row["pixels"], {"status": "proven", "cases": [CASE]})
        self.assertEqual(row["reopen"]["cases"], [CASE])
        self.assertEqual(sorted(changed["rows"]), ["rig.pin.set", "rig.skeleton.inspect"])


class ScopeAndPlatformTests(unittest.TestCase):
    def test_an_exposed_rigging_outcome_tool_must_be_in_scope_or_outside(self) -> None:
        listed = census()
        listed["outcomes"][0]["tools"].append("pose.apply")
        listed["tools"]["pose.apply"] = {**TOOL, "toolset": "poses"}
        self.assertIn("pose.apply", matrix.check_scope(data(), listed)[0])

    def test_a_compositional_outcome_does_not_widen_the_scope(self) -> None:
        self.assertEqual(matrix.check_scope(data(), census()), [])

    def test_a_planned_tool_that_is_advertised_must_move_to_names(self) -> None:
        listed = census()
        listed["tools"]["timeline.retime"] = {**TOOL, "toolset": "sheet"}
        self.assertIn("move it to scope.names", matrix.check_scope(data(), listed)[0])

    def test_a_name_that_is_neither_advertised_nor_planned_fails(self) -> None:
        changed = data()
        changed["scope"]["names"] = ["cells.retimee"]
        self.assertIn(
            "not in the census and not under scope.planned",
            matrix.check_scope(changed, census())[0],
        )

    def test_a_subset_run_cannot_be_labelled_complete(self) -> None:
        changed = data()
        changed["rows"]["rig.pin.set"]["pixels"] = {"status": "proven", "cases": [CASE + "2"]}
        passed = [mcp_drawing_matrix.case_test(CASE)]
        changed["runs"]["r1"] = {
            "platform": "macOS",
            "reason": "A recorded run of part of the cited cases",
            "identity": dict.fromkeys(absence.drawing_absence.IDENTITY_FIELDS, "x"),
            "clients": {
                "worker": {"passed": passed, "failed": [], "skipped": {}},
                "sdk": {"passed": passed, "failed": [], "skipped": {}},
            },
        }
        changed["platforms"]["macOS"] = {"latest_run": "r1", "complete": True}
        found = mcp_drawing_matrix.check_platforms(changed, census())
        self.assertIn("a subset run cannot be labelled complete", found[0])


class AbsenceTests(unittest.TestCase):
    def check(
        self,
        tools: dict[str, dict[str, Any]],
        listed: dict[str, Any] | None = None,
        changed: dict[str, Any] | None = None,
    ) -> list[str]:
        changed = changed or data()
        scope = set(matrix.tools_in_scope(changed, tools))
        named = reach()
        return absence.check_capabilities(
            changed, listed or census(), tools, lambda _case: named, scope
        )

    def test_nothing_advertised_beyond_the_rows_passes(self) -> None:
        self.assertEqual(self.check({"rig.pin.set": {"toolset": "rigging"}}), [])

    def test_a_tool_that_declares_undo_fails(self) -> None:
        tool = {"toolset": "rigging", "effects": {"undo": "one_native_undo_entry"}}
        self.assertIn("rig_undo is recorded as absent", self.check({"rig.pin.set": tool})[0])

    def test_a_description_that_offers_undo_fails(self) -> None:
        tool = {"toolset": "rigging", "description": "Pin a bone. The pin is undoable."}
        self.assertIn("rig_undo is recorded as absent", self.check({"rig.pin.set": tool})[0])

    def test_a_description_that_denies_undo_is_not_a_claim(self) -> None:
        tool = {"toolset": "rigging", "description": "Pin a bone. There is no undo."}
        self.assertEqual(self.check({"rig.pin.set": tool}), [])

    def test_a_live_twin_may_carry_undo(self) -> None:
        tool = {"toolset": "rigging", "effects": {"undo": "one_native_undo_entry"}}
        self.assertEqual(self.check({"live.rig.pin.set": tool}), [])

    def test_a_tool_named_undo_fails(self) -> None:
        listed = census()
        listed["tools"]["rig.undo"] = TOOL
        found = self.check({"rig.undo": {"toolset": "rigging"}}, listed)
        self.assertTrue(any("rig_undo is recorded as absent" in line for line in found))

    def test_a_solver_tool_fails_until_proven(self) -> None:
        found = self.check({"rig.ik.solve": {"toolset": "rigging"}})
        self.assertTrue(any("ik_solver_tool is recorded as absent" in line for line in found))

    def test_pose_file_exchange_fails_until_proven(self) -> None:
        found = self.check({"pose.export": {"toolset": "poses"}})
        self.assertTrue(any("pose_file_exchange is recorded as absent" in line for line in found))

    def test_a_further_retarget_tool_fails_until_proven(self) -> None:
        found = self.check({"retarget.map_mechanism": {"toolset": "rigging"}})
        self.assertTrue(
            any("cross_mechanism_rig_mapping is recorded as absent" in line for line in found)
        )

    def test_a_retarget_input_naming_a_mechanism_fails_until_proven(self) -> None:
        schema = {"properties": {"target_mechanism": {"type": "string"}}}
        tool = {"toolset": "rigging", "inputSchema": schema}
        found = self.check({"retarget.apply": tool})
        self.assertTrue(
            any("cross_mechanism_rig_mapping is recorded as absent" in line for line in found)
        )

    def test_a_retarget_input_naming_proportions_fails_until_proven(self) -> None:
        schema = {"properties": {"proportion_compensation": {"type": "boolean"}}}
        tool = {"toolset": "rigging", "inputSchema": schema}
        found = self.check({"retarget.apply": tool})
        self.assertTrue(
            any("proportion_compensation is recorded as absent" in line for line in found)
        )

    def test_propose_and_apply_as_they_are_offer_neither(self) -> None:
        schema = {
            "properties": {
                name: {"type": "string"}
                for name in (
                    "source_root_id",
                    "target_root_id",
                    "mapping_digest",
                    "pairs",
                    "channels",
                    "value_mode",
                    "key_mode",
                    "frame_range",
                )
            }
        }
        tools = {
            "retarget.propose": {"toolset": "rigging"},
            "retarget.apply": {"toolset": "rigging", "inputSchema": schema},
        }
        with mock.patch.object(absence, "drawing_rows", return_value=set(tools)):
            self.assertEqual(self.check(tools), [])

    def test_a_family_tool_without_a_row_in_either_matrix_fails(self) -> None:
        found = self.check({"tracker.analyze": {"toolset": "rigging"}})
        self.assertTrue(any("tracker.analyze is advertised" in line for line in found))

    def test_a_family_tool_with_a_drawing_matrix_row_passes(self) -> None:
        with mock.patch.object(absence, "drawing_rows", return_value={"inbetween.review"}):
            self.assertEqual(self.check({"inbetween.review": {"toolset": "inbetween"}}), [])

    def test_a_proven_capability_names_a_case_for_each_tool(self) -> None:
        changed = copy.deepcopy(data())
        changed["capabilities"]["ik_solver_tool"] = {
            "state": "proven",
            "why": "The solver is proven by the IK cases",
        }
        found = self.check({"rig.ik.solve": {"toolset": "rigging"}}, None, changed)
        self.assertTrue(any("names no case" in line for line in found))


class RepositoryTests(unittest.TestCase):
    def test_the_stored_matrix_is_current_and_renders(self) -> None:
        stored, listed = matrix.load_data(), mcp_census.load_census()
        self.assertEqual(matrix.check_data(stored, listed), [])
        self.assertIn("# Rig parity matrix", matrix.document_of(stored, listed))

    def test_every_rig_tool_of_the_census_has_a_row(self) -> None:
        stored, listed = matrix.load_data(), mcp_census.load_census()
        self.assertEqual(
            sorted(matrix.tools_in_scope(stored, listed["tools"])), sorted(stored["rows"])
        )

    def test_every_w6_family_tool_of_the_census_has_a_row(self) -> None:
        stored, listed = matrix.load_data(), mcp_census.load_census()
        self.assertEqual(absence.check_families(stored, listed["tools"]), [])

    def test_the_stale_revision_cell_follows_the_revision_table(self) -> None:
        stored = matrix.load_data()
        for tool, row in stored["rows"].items():
            if mcp_drawing_matrix.stale_case(tool) and row["stale_revision"]["status"] != "proven":
                self.fail(f"{tool} is in the revision table but its stale cell is not proven")


class JourneyCitationTests(unittest.TestCase):
    def test_a_journey_step_shows_its_tools_and_drives_a_worker(self) -> None:
        shown = mcp_drawing_matrix.reach_of("ci-scripts/mcp_w6_journey.py::run_mode")
        assert shown is not None
        self.assertTrue(shown.drives_a_worker)
        self.assertLessEqual({"tracker.apply", "render.submit", "scene.open"}, shown.strings)

    def test_a_missing_journey_function_is_not_a_case(self) -> None:
        self.assertIsNone(mcp_drawing_matrix.reach_of("ci-scripts/mcp_w6_journey.py::nothing"))

    def test_another_script_is_not_a_journey(self) -> None:
        self.assertIsNone(mcp_drawing_matrix.reach_of("ci-scripts/mcp_shot.py::main"))


if __name__ == "__main__":
    unittest.main()
