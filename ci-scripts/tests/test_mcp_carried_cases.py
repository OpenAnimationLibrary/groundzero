"""Prove a carried field is linked to a case that exists, and moves only on promotion.

`proven_by` names the acceptance case that reads a carried field. The check confirms the link
and counts it; it never lets the field leave `carried` by itself (W6B-2: a proof that was only
believed). `--promote-cases` moves the fields after the cases ran.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_schema_required as required
from mcp_schema_cases import awaiting_count, case_exists, promote, stale_cases

CASES = """
from mcp_case import acceptance_case

@acceptance_case
def reads_the_field(case):
    pass

@acceptance_case(shared_worker=True)
def reads_it_in_a_shared_worker(case):
    pass

def helper(case):
    pass
"""


class CaseLinkTest(unittest.TestCase):
    def setUp(self) -> None:
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.path = Path(self.directory.name)
        (self.path / "mcp_demo_cases.py").write_text(CASES, encoding="utf-8")

    def test_a_case_is_a_decorated_function_of_a_file(self) -> None:
        self.assertTrue(case_exists("mcp_demo_cases.reads_the_field", self.path))
        self.assertTrue(case_exists("mcp_demo_cases.reads_it_in_a_shared_worker", self.path))

    def test_a_helper_a_missing_function_and_a_missing_file_are_not_cases(self) -> None:
        for reference in (
            "mcp_demo_cases.helper",
            "mcp_demo_cases.renamed",
            "mcp_other_cases.reads_the_field",
            "reads_the_field",
            "../mcp_demo_cases.reads_the_field",
        ):
            self.assertFalse(case_exists(reference, self.path), reference)

    def test_a_link_to_a_vanished_case_or_an_uncarried_field_is_reported(self) -> None:
        entry = {
            "carried": {"size": "if_block", "kind": "if_block"},
            "proven_by": {
                "size": "mcp_demo_cases.reads_the_field",
                "kind": "mcp_demo_cases.renamed",
                "name": "mcp_demo_cases.reads_the_field",
            },
        }
        messages = stale_cases("demo.tool", entry, self.path)
        self.assertEqual(len(messages), 2)
        self.assertIn("kind", messages[0])
        self.assertIn("does not exist", messages[0])
        self.assertIn("name, which is not carried", messages[1])

    def test_a_link_leaves_the_field_carried_and_counted(self) -> None:
        schema = {"type": "object", "required": ["status", "detail"], "properties": {}}
        handler = (
            "namespace GroundzeroAutomation {\n"
            "QJsonValue runDemo(Context&, const QJsonObject&) {\n"
            '  return QJsonObject{{"status", 1}};\n}\n'
            'const Handlers handlers{{"demo.tool", runDemo}};\n}\n'
        )
        source = required.tree({Path("automation_a.cpp"): handler})
        entry = {
            "read": [],
            "carried": {"detail": "if_block"},
            "proven_by": {"detail": "mcp_demo_cases.reads_the_field"},
        }
        messages = required.problems({"demo.tool": schema}, {"demo.tool": entry}, source)
        self.assertEqual(
            [item for item in messages if "unproven" in item or "required" in item], []
        )
        self.assertEqual(awaiting_count({"demo.tool": entry}), 1)
        self.assertEqual(required.carried_count({"demo.tool": entry}), 1)


class PromotionTest(unittest.TestCase):
    def test_promotion_moves_only_the_fields_with_a_case(self) -> None:
        review = {
            "demo.tool": {
                "handler": "runDemo",
                "read": ["id"],
                "carried": {"size": "if_block", "kind": "cross_file_name"},
                "proven_by": {"size": "mcp_demo_cases.reads_the_field"},
            },
            "other.tool": {"read": [], "carried": {"x": "if_block"}},
        }
        moved = promote(review)
        self.assertEqual(moved, ["demo.tool.size"])
        self.assertEqual(review["demo.tool"]["read"], ["id", "size"])
        self.assertEqual(review["demo.tool"]["carried"], {"kind": "cross_file_name"})
        self.assertNotIn("proven_by", review["demo.tool"])
        self.assertEqual(review["other.tool"]["carried"], {"x": "if_block"})

    def test_promotion_drops_an_emptied_carried_list(self) -> None:
        review = {
            "demo.tool": {
                "read": [],
                "carried": {"size": "if_block"},
                "proven_by": {"size": "mcp_demo_cases.reads_the_field"},
            }
        }
        promote(review)
        self.assertEqual(review["demo.tool"], {"read": ["size"]})


class ShippedProofsTest(unittest.TestCase):
    def test_no_required_field_is_carried_without_a_reading(self) -> None:
        review = json.loads(required.REVIEW.read_text(encoding="utf-8"))
        carried = sorted(
            f"{tool}.{field}"
            for tool, entry in review.items()
            for field in entry.get("carried", {})
        )
        self.assertEqual(carried, [], "read the handler and list the field under read")


if __name__ == "__main__":
    unittest.main()
