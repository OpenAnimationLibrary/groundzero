"""Prove the drawing matrix check fails for each way the matrix could overstate what is proven."""

from __future__ import annotations

import copy
import sys
import unittest
from pathlib import Path
from typing import Any
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_census
import mcp_drawing_matrix as matrix
import mcp_drawing_matrix_absence as absence
from mcp_drawing_matrix_evidence import Reach

CASE = "ci-scripts/mcp_acceptance.py::test_vector_drawing_data_survives_native_roundtrip"
STRINGS = frozenset(
    {"vector.edit", "scene.open", "scene.save_copy", "vector", "error", "revision_conflict"}
)
CALLS = frozenset({"mutate", "failure"})


def reach(
    strings: frozenset[str] = STRINGS,
    calls: frozenset[str] = CALLS,
    module: str = "mcp_drawing_cases",
) -> Reach:
    return Reach(strings, calls, "A case", module)


def census() -> dict[str, Any]:
    tool = {"origin": "worker", "toolset": "vector", "writes": True}
    return {
        "platforms": {"qualified": ["macOS"], "not_recorded": ["Linux"]},
        "outcomes": [{"domain": "Vector drawing", "tools": ["vector.edit", "job.status"]}],
        "tools": {"vector.edit": tool, "vector.inspect": {**tool, "writes": False}},
    }


def data() -> dict[str, Any]:
    rows = {}
    for tool, entry in census()["tools"].items():
        rows[tool] = {
            column: matrix._seed_cell(column, tool, entry, ["pli"]) for column in matrix.COLUMN_IDS
        }
    rows["vector.edit"]["reopen_pli"] = {"status": "proven", "cases": [CASE]}
    return {
        "schema_version": 1,
        "scope": {
            "prefixes": ["vector."],
            "names": [],
            "outside": {"job.status": "Generic job read shared by every job tool"},
        },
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
        with mock.patch.object(matrix, "reach_of", return_value=found or reach()):
            return matrix.check_rows(changed, census())

    def test_a_consistent_matrix_has_no_problem(self) -> None:
        self.assertEqual(self.problems(data()), [])

    def test_a_drawing_tool_without_a_row_fails(self) -> None:
        changed = data()
        del changed["rows"]["vector.inspect"]
        found = self.problems(changed)
        self.assertEqual(len(found), 1)
        self.assertIn("vector.inspect has no parity row", found[0])

    def test_a_row_for_a_removed_tool_fails(self) -> None:
        changed = data()
        changed["rows"]["vector.gone"] = changed["rows"]["vector.edit"]
        self.assertIn("vector.gone is for a tool that is gone", self.problems(changed)[0])

    def test_an_unproven_cell_needs_its_reason(self) -> None:
        changed = data()
        changed["rows"]["vector.edit"]["pixels"] = {"status": "not_proven", "reason": "no"}
        self.assertIn("needs its reason", self.problems(changed)[0])

    def test_a_proven_cell_needs_a_case(self) -> None:
        changed = data()
        changed["rows"]["vector.edit"]["pixels"] = {"status": "proven", "cases": []}
        self.assertIn("proven without a case", self.problems(changed)[0])

    def test_a_case_that_does_not_exist_fails(self) -> None:
        with mock.patch.object(matrix, "reach_of", return_value=None):
            found = matrix.check_rows(data(), census())
        self.assertIn("is not an acceptance case", found[0])

    def test_a_schema_only_case_is_refused(self) -> None:
        found = self.problems(data(), reach(module="mcp_declaration_cases"))
        self.assertIn("only checks schemas", found[0])

    def test_a_case_that_never_drives_a_worker_is_refused(self) -> None:
        found = self.problems(data(), reach(calls=frozenset()))
        self.assertTrue(any("never calls a worker" in line for line in found))

    def test_a_case_that_does_not_name_the_tool_is_refused(self) -> None:
        found = self.problems(data(), reach(strings=STRINGS - {"vector.edit"}))
        self.assertTrue(any("does not name vector.edit" in line for line in found))

    def test_a_case_without_the_calls_the_proof_needs_is_refused(self) -> None:
        found = self.problems(data(), reach(strings=STRINGS - {"scene.open"}))
        self.assertTrue(any("never uses scene.open" in line for line in found))

    def test_a_refusal_proof_needs_a_refusal(self) -> None:
        changed = data()
        changed["rows"]["vector.edit"]["partial_failure"] = {"status": "proven", "cases": [CASE]}
        quiet = reach(strings=STRINGS - {"error"}, calls=frozenset({"mutate"}))
        found = self.problems(changed, quiet)
        self.assertTrue(any("checks no refusal" in line for line in found))

    def test_undo_is_proven_only_by_a_qualified_live_variant(self) -> None:
        changed = data()
        changed["rows"]["vector.edit"]["undo"] = {"status": "proven", "cases": [CASE]}
        found = self.problems(changed)
        self.assertTrue(any("has none" in line for line in found))

    def test_a_live_undo_proof_names_a_live_drawing_case(self) -> None:
        missing = {"status": "proven", "cases": [f"{matrix.LIVE_CASES}::noSuchCase"]}
        found = matrix._live_undo_problems("vector.fill / undo", "vector.fill", missing)
        self.assertTrue(any("is not a case of" in line for line in found))
        shown = {"status": "proven", "cases": [f"{matrix.LIVE_CASES}::concurrentEdits"]}
        self.assertEqual(matrix._live_undo_problems("w", "vector.fill", shown), [])

    def test_only_undo_can_be_not_available(self) -> None:
        changed = data()
        reason = "undo is not built and this is a long enough reason"
        changed["rows"]["vector.edit"]["pixels"] = {"status": "not_available", "reason": reason}
        self.assertIn("only undo can be not_available", self.problems(changed)[0])


class ScopeAndPlatformTests(unittest.TestCase):
    def test_a_drawing_outcome_tool_must_be_in_scope_or_outside(self) -> None:
        changed, listed = data(), census()
        listed["outcomes"][0]["tools"].append("convert.vectorize")
        found = matrix.check_scope(changed, listed)
        self.assertIn("convert.vectorize", found[0])

    def test_a_subset_run_cannot_be_labelled_complete(self) -> None:
        changed = data()
        revision = matrix.stale_case("vector.edit")
        self.assertIsNotNone(revision)
        changed["rows"]["vector.edit"]["pixels"] = {"status": "proven", "cases": [CASE + "2"]}
        passed = [matrix.case_test(CASE), matrix.case_test(revision or "")]
        changed["runs"]["r1"] = {
            "platform": "macOS",
            "reason": "A recorded run of part of the cited cases",
            "identity": dict.fromkeys(absence.IDENTITY_FIELDS, "x"),
            "clients": {
                "worker": {"passed": passed, "failed": [], "skipped": {}},
                "sdk": {"passed": passed, "failed": [], "skipped": {}},
            },
        }
        changed["platforms"]["macOS"] = {"latest_run": "r1", "complete": True}
        found = matrix.check_platforms(changed, census())
        self.assertIn("a subset run cannot be labelled complete", found[0])
        changed["rows"]["vector.edit"]["pixels"] = {"status": "not_proven", "reason": "x" * 20}
        self.assertEqual(matrix.check_platforms(changed, census()), [])

    def test_a_run_needs_both_client_modes(self) -> None:
        changed = data()
        changed["runs"]["r1"] = {
            "platform": "macOS",
            "reason": "A recorded run of the raw worker only",
            "identity": dict.fromkeys(absence.IDENTITY_FIELDS, "x"),
            "clients": {"worker": {"passed": [], "failed": [], "skipped": {}}},
        }
        self.assertIn("both client modes", matrix.check_platforms(changed, census())[0])


class JourneyEvidenceTests(unittest.TestCase):
    LIVE = "toonz/sources/toonz/tests/mcp_live_drawing_test.cpp::rasterTiles"
    RIG = "ci-scripts/mcp_w6_journey.py::run_mode"
    DIGEST = "ab12cd34"

    def recorded(self, journeys: dict[str, Any]) -> dict[str, Any]:
        changed = data()
        passed = [matrix.case_test(CASE)]
        identity = dict.fromkeys(absence.IDENTITY_FIELDS, "x")
        identity["build"] = f"groundzero 1.8 digest {self.DIGEST}"
        changed["rows"]["vector.edit"]["pixels"] = {"status": "proven", "cases": [self.LIVE]}
        changed["rows"]["vector.edit"]["reopen_png"] = {"status": "proven", "cases": [self.RIG]}
        changed["runs"]["r1"] = {
            "platform": "macOS",
            "reason": "A recorded run with journey evidence",
            "identity": identity,
            "clients": {
                "worker": {"passed": passed, "failed": [], "skipped": {}},
                "sdk": {"passed": passed, "failed": [], "skipped": {}},
            },
            "journeys": journeys,
        }
        changed["platforms"]["macOS"] = {"latest_run": "r1"}
        return changed

    def verified(self, journeys: dict[str, Any]) -> set[str]:
        return matrix.verified_cases(self.recorded(journeys), "macOS")

    def test_a_passed_live_journey_of_the_same_build_verifies_its_native_cases(self) -> None:
        live = {"live": {"status": "passed", "build_digest": self.DIGEST}}
        self.assertIn(self.LIVE, self.verified(live))
        self.assertNotIn(self.RIG, self.verified(live))

    def test_a_journey_of_another_build_or_a_failed_one_verifies_nothing(self) -> None:
        other = {"live": {"status": "passed", "build_digest": "ffff"}}
        self.assertNotIn(self.LIVE, self.verified(other))
        failed = {"live": {"status": "failed", "build_digest": self.DIGEST}}
        self.assertNotIn(self.LIVE, self.verified(failed))
        changed = self.recorded(failed)
        self.assertIn(self.LIVE, matrix.failed_cases(changed, "macOS"))

    def test_the_rig_journey_needs_both_client_modes_passed(self) -> None:
        modes = {"worker": "passed", "sdk": "passed", "live": "failed"}
        both = {"rig": {"status": "passed", "modes": modes}}
        self.assertIn(self.RIG, self.verified(both))
        only = {"rig": {"status": "passed", "modes": {"worker": "passed"}}}
        self.assertNotIn(self.RIG, self.verified(only))

    def test_a_run_without_the_journeys_still_cannot_be_labelled_complete(self) -> None:
        changed = self.recorded({})
        changed["platforms"]["macOS"] = {"latest_run": "r1", "complete": True}
        found = matrix.check_platforms(changed, census())
        self.assertIn("a subset run cannot be labelled complete", found[0])
        live = {"live": {"status": "passed", "build_digest": self.DIGEST}}
        rig = {"rig": {"status": "passed", "modes": {"worker": "passed", "sdk": "passed"}}}
        changed = self.recorded({**live, **rig})
        revision = matrix.stale_case("vector.edit")
        self.assertIsNotNone(revision)
        changed["rows"]["vector.edit"]["cancellation"] = {"status": "proven", "cases": [CASE]}
        passed = [matrix.case_test(CASE), matrix.case_test(revision or "")]
        for entry in changed["runs"]["r1"]["clients"].values():
            entry["passed"] = passed
        changed["platforms"]["macOS"] = {"latest_run": "r1", "complete": True}
        self.assertEqual(matrix.platform_summary(changed, "macOS")["complete"], True)

    def test_a_malformed_journey_record_is_reported(self) -> None:
        changed = self.recorded({"live": {"status": "passed", "build_digest": ""}, "other": {}})
        found = matrix.check_platforms(changed, census())
        self.assertTrue(any("without naming its build digest" in text for text in found))
        self.assertTrue(any("unknown journey other" in text for text in found))


class CapabilityTests(unittest.TestCase):
    def check(
        self, tools: dict[str, dict[str, Any]], recorded: dict[str, Any] | None = None
    ) -> list[str]:
        changed = copy.deepcopy(data())
        changed["capabilities"].update(recorded or {})
        with mock.patch.object(matrix, "reach_of", return_value=reach()):
            named = reach(strings=STRINGS | {"vector.group.create"})
            return absence.check_capabilities(changed, census(), tools, lambda _case: named)

    def test_nothing_advertised_passes(self) -> None:
        self.assertEqual(self.check({"vector.edit": {"name": "vector.edit"}}), [])

    def test_a_tool_that_declares_undo_fails(self) -> None:
        tool = {"effects": {"undo": "single_step"}}
        found = self.check({"vector.edit": tool})
        self.assertIn("live_drawing_undo is recorded as absent", found[0])

    def test_a_live_drawing_write_fails(self) -> None:
        self.assertIn("live.vector.edit", self.check({"live.vector.edit": {}})[0])

    def test_a_reversible_eraser_fails(self) -> None:
        tool = {"description": "Erase a Toonz raster style; the erase is reversible with undo."}
        found = self.check({"raster.style.erase": tool})
        self.assertIn("reversible_raster_erase", found[0])

    def test_a_negated_claim_is_not_a_claim(self) -> None:
        tool = {"description": "Clear pixels. The clear is not undoable."}
        self.assertEqual(self.check({"raster.area.clear": tool}), [])

    def test_a_nested_group_write_fails_until_proven(self) -> None:
        tool = {"inputSchema": {"properties": {"parent_depth": {}}}}
        found = self.check({"vector.group.create": tool})
        self.assertIn("nested_group_write is recorded as absent", found[0])
        proven = {
            "nested_group_write": {
                "state": "proven",
                "why": "The nested cases save, reopen, render and refuse",
                "cases": {"vector.group.create": [CASE]},
            }
        }
        self.assertEqual(self.check({"vector.group.create": tool}, proven), [])

    def test_a_proven_capability_names_a_case_for_each_tool(self) -> None:
        tool = {"inputSchema": {"properties": {"parent_depth": {}}}}
        proven = {
            "nested_group_write": {
                "state": "proven",
                "why": "Proven by the nested cases of the suite",
            }
        }
        self.assertIn("names no case", self.check({"vector.group.create": tool}, proven)[0])


class RepositoryTests(unittest.TestCase):
    def test_the_stored_matrix_is_current_and_renders(self) -> None:
        stored, listed = matrix.load_data(), mcp_census.load_census()
        self.assertEqual(matrix.check_data(stored, listed), [])
        self.assertIn("# Drawing parity matrix", matrix.document_of(stored, listed))

    def test_every_drawing_tool_of_the_census_has_a_row(self) -> None:
        stored, listed = matrix.load_data(), mcp_census.load_census()
        self.assertEqual(
            sorted(matrix.tools_in_scope(stored, listed["tools"])), sorted(stored["rows"])
        )

    def test_the_stale_revision_cell_follows_the_revision_table(self) -> None:
        stored = matrix.load_data()
        for tool, row in stored["rows"].items():
            if matrix.stale_case(tool) and row["stale_revision"]["status"] != "proven":
                self.fail(f"{tool} is in the revision table but its stale cell is not proven")


if __name__ == "__main__":
    unittest.main()
