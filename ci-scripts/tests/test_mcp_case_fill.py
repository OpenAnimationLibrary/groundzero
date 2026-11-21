"""Prove the catalog-wide cases build calls every published input schema admits."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_limit_cases as limits

HANDLE = {"type": "string", "pattern": "^[A-Za-z0-9_-]+$", "minLength": 1}


class FillTest(unittest.TestCase):
    def test_const_property_gets_its_value(self) -> None:
        schema = {
            "type": "object",
            "properties": {"sharing": {"const": "all_attached"}, "mode": {"const": 2}},
            "required": ["sharing", "mode"],
        }
        self.assertEqual(limits._fill(schema), {"sharing": "all_attached", "mode": 2})

    def test_pattern_call_keeps_a_const_sibling(self) -> None:
        """The refused call differs from a valid one only at the pattern, so the worker refuses
        it for the pattern whatever order it checks properties in (W6I-1)."""
        schema = {
            "type": "object",
            "properties": {"a_mode": {"const": "fixed"}, "path_id": HANDLE},
            "required": ["a_mode", "path_id"],
        }
        route = (("property", "path_id"),)
        self.assertEqual(
            limits._instance(schema, route, "bad\n"), {"a_mode": "fixed", "path_id": "bad\n"}
        )

    def test_one_value_enum_is_still_filled(self) -> None:
        schema = {"type": "string", "enum": ["only"]}
        self.assertEqual(limits._fill(schema), "only")


if __name__ == "__main__":
    unittest.main()
