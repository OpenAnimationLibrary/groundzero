"""Every advertised live edit needs a case equal three ways: live, by hand and detached."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_live
from mcp_live import require_by_hand_cases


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


if __name__ == "__main__":
    unittest.main()
