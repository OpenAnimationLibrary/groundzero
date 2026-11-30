"""Prove a refusal of an undeclared area still fails and only a declared one is skipped."""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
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


class FakeCase:
    """A case whose worker declares `declared` unavailable and answers every call with
    `answer`, which writes `writes` into the root first."""

    def __init__(self, declared: list[str], answer: dict[str, Any], root: Path, writes: str = ""):
        self.calls: list[str] = []

        def call(method: str, _params: dict[str, Any]) -> dict[str, Any]:
            self.calls.append(method)
            if writes:
                (root / writes).write_text("x")
            areas.skip_declared_refusal(answer, lambda: declared)
            return answer

        self.worker = SimpleNamespace(call=call)
        self.declared = declared

    def success(self, method: str, _params: dict[str, Any]) -> dict[str, Any]:
        self.calls.append(method)
        return {"unavailable_areas": self.declared}


class UnbuiltAreas(unittest.TestCase):
    def test_a_declared_area_skips_and_a_built_one_runs(self) -> None:
        fixture: Any = FakeCase(["resource_store"], {"id": "1", "result": {}}, Path("."))
        with self.assertRaisesRegex(unittest.SkipTest, "resource_store is not built"):
            areas.skip_unbuilt_area(fixture, "resource_store")
        areas.skip_unbuilt_area(fixture, "output_roots")
        self.assertEqual(fixture.calls, ["automation.capabilities"] * 2)


class HeldCalls(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def held(self, case: FakeCase) -> None:
        fixture: Any = case
        areas.refused_before_held(fixture, areas.OUTPUT_ROOTS, "scene.save_copy", {}, self.root)

    def test_a_built_area_is_not_called(self) -> None:
        case = FakeCase([], {"id": "1", "result": {}}, self.root)
        self.held(case)
        self.assertEqual(case.calls, ["automation.capabilities"])

    def test_a_declared_area_is_met_in_the_foreground_and_skips(self) -> None:
        case = FakeCase(["output_roots"], refusal({"unavailable_area": "output_roots"}), self.root)
        with self.assertRaisesRegex(unittest.SkipTest, "output_roots is not built"):
            self.held(case)
        self.assertEqual(case.calls, ["automation.capabilities", "scene.save_copy"])

    def test_an_answer_against_the_declaration_fails(self) -> None:
        case = FakeCase(["output_roots"], {"id": "1", "result": {}}, self.root)
        with self.assertRaisesRegex(AssertionError, "declares output_roots unavailable"):
            self.held(case)

    def test_a_refusal_for_another_area_fails(self) -> None:
        declared = ["output_roots", "resource_store"]
        case = FakeCase(declared, refusal({"unavailable_area": "resource_store"}), self.root)
        with self.assertRaisesRegex(AssertionError, "refused for another area"):
            self.held(case)

    def test_a_refusal_that_wrote_into_the_root_fails(self) -> None:
        answer = refusal({"unavailable_area": "output_roots"})
        case = FakeCase(["output_roots"], answer, self.root, writes="stray")
        with self.assertRaisesRegex(AssertionError, "changed"):
            self.held(case)


if __name__ == "__main__":
    unittest.main()
