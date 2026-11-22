"""The W4 exit checks of the live journey: by-hand cases and the exact catalog."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path
from typing import Any
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_live
from mcp_live import (
    CORE_TOOLS,
    DOCUMENT_TOOLS,
    DRAWING_TOOLS,
    FX_TOOLS,
    INTAKE_TOOLS,
    RECOVERY_TOOLS,
    REFUSED_RECOVERY_TOOL,
    SHEET_TOOLS,
    require_by_hand_cases,
    validate_catalog,
)


def case(tool: str, **digests: str) -> dict[str, object]:
    return {"case": tool, "tool": tool, "digests": digests}


class ByHandCasesTest(unittest.TestCase):
    def test_a_three_way_case_counts_for_its_tool(self) -> None:
        cases = [case("cells.set", live="a", editor="a", detached="a")] * 2
        self.assertEqual(require_by_hand_cases(("live.cells.set",), cases), {"live.cells.set": 2})

    def test_a_case_without_the_editor_route_does_not_count(self) -> None:
        cases = [case("cells.set", live="a", detached="a")]
        with self.assertRaisesRegex(AssertionError, "live.cells.set"):
            require_by_hand_cases(("live.cells.set",), cases)

    def test_an_unequal_case_does_not_count(self) -> None:
        cases = [case("cells.set", live="a", editor="b", detached="a")]
        with self.assertRaisesRegex(AssertionError, "No live, by-hand and detached case"):
            require_by_hand_cases(("live.cells.set",), cases)

    def test_a_tool_with_no_case_fails(self) -> None:
        with self.assertRaisesRegex(AssertionError, "live.fx.connect"):
            require_by_hand_cases(("live.fx.connect",), [])

    def test_a_listed_exception_passes_until_it_is_proven(self) -> None:
        listed = {"live.cells.set": "a reason"}
        with mock.patch.object(mcp_live, "BY_HAND_EXCEPTIONS", listed):
            self.assertEqual(require_by_hand_cases(("live.cells.set",), []), {"live.cells.set": 0})
            proven = [case("cells.set", live="a", editor="a", detached="a")]
            with self.assertRaisesRegex(AssertionError, "exception but proven"):
                require_by_hand_cases(("live.cells.set",), proven)


def journey() -> dict[str, Any]:
    catalog = sorted(
        {
            *CORE_TOOLS,
            *FX_TOOLS,
            *SHEET_TOOLS,
            *INTAKE_TOOLS,
            *DRAWING_TOOLS,
            *DOCUMENT_TOOLS,
            *RECOVERY_TOOLS,
        }
    )
    edits = sorted({*FX_TOOLS, *SHEET_TOOLS, *INTAKE_TOOLS, *DRAWING_TOOLS})
    refused = {"error": {"code": "unsupported_target"}}
    calls = [
        {
            "tool": tool,
            "result": refused if tool == REFUSED_RECOVERY_TOOL else {"state": "completed"},
        }
        for tool in catalog
    ]
    return {"catalog": catalog, "calls": calls, "round_trips": edits}


class ExactCatalogTest(unittest.TestCase):
    def test_the_qualified_catalog_exercised_and_round_tripped_passes(self) -> None:
        validate_catalog(journey())

    def test_an_advertised_tool_outside_the_qualified_edits_fails(self) -> None:
        sdk = journey()
        sdk["catalog"] = [*sdk["catalog"], "live.cells.paint"]
        with self.assertRaisesRegex(AssertionError, "advertise the exact live catalog"):
            validate_catalog(sdk)

    def test_a_qualified_edit_the_editor_does_not_advertise_fails(self) -> None:
        sdk = journey()
        sdk["catalog"] = [tool for tool in sdk["catalog"] if tool != "live.cells.set"]
        with self.assertRaisesRegex(AssertionError, "advertise the exact live catalog"):
            validate_catalog(sdk)

    def test_a_tool_that_was_only_refused_is_not_exercised(self) -> None:
        sdk = journey()
        for call in sdk["calls"]:
            if call["tool"] == "live.cells.set":
                call["result"] = {"error": {"code": "TOOLSET_DISABLED"}}
        with self.assertRaisesRegex(AssertionError, "exercise the exact live catalog"):
            validate_catalog(sdk)

    def test_the_recovery_retry_must_be_refused_by_name(self) -> None:
        sdk = journey()
        for call in sdk["calls"]:
            if call["tool"] == REFUSED_RECOVERY_TOOL:
                call["result"] = {"error": {"code": "invalid_params"}}
        with self.assertRaisesRegex(AssertionError, "refused by name"):
            validate_catalog(sdk)

    def test_an_edit_without_a_round_trip_fails(self) -> None:
        sdk = journey()
        sdk["round_trips"].remove("live.fx.output.select")
        with self.assertRaisesRegex(AssertionError, "live.fx.output.select"):
            validate_catalog(sdk)


if __name__ == "__main__":
    unittest.main()
