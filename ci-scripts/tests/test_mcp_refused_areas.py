"""Prove a refusal of an undeclared area still fails and only a declared one is skipped."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_platform_areas as areas


def refusal(details: dict[str, Any]) -> dict[str, Any]:
    return {"id": "1", "error": {"code": "root_unavailable", "message": "no", "details": details}}


def never() -> list[str]:
    raise AssertionError("the declared areas were read for an answer that names none")


class DeclaredRefusals(unittest.TestCase):
    def test_a_declared_area_skips_the_case_and_names_it(self) -> None:
        with self.assertRaisesRegex(unittest.SkipTest, "output_roots is not built"):
            areas.skip_declared_refusal(
                refusal({"unavailable_area": "output_roots"}), lambda: ["output_roots"]
            )

    def test_an_area_the_worker_does_not_declare_fails(self) -> None:
        with self.assertRaisesRegex(AssertionError, "does not declare"):
            areas.skip_declared_refusal(refusal({"unavailable_area": "output_roots"}), list)
        with self.assertRaisesRegex(AssertionError, "does not declare"):
            areas.skip_declared_refusal(
                refusal({"unavailable_area": "output_roots"}), lambda: ["resource_store"]
            )

    def test_the_same_code_without_the_detail_is_left_to_the_case(self) -> None:
        areas.skip_declared_refusal(refusal({}), never)
        areas.skip_declared_refusal(refusal({"unavailable_area": 3}), never)
        areas.skip_declared_refusal({"id": "1", "error": {"code": "root_unavailable"}}, never)

    def test_a_result_is_left_alone(self) -> None:
        areas.skip_declared_refusal({"id": "1", "result": {"unavailable_area": "x"}}, never)


if __name__ == "__main__":
    unittest.main()
