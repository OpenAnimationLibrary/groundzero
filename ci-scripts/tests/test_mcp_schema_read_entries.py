"""Prove the output-schema review lists the fields a reviewer read under `read` and nothing else.

Fields once sat under `carried`, with a `proven_by` case, until a reviewer read their handler
(W6F-2 read the last of them). The check no longer reads either key, so one left in the file
would be accepted silently as a note and prove nothing.

Both files are also kept in the order the checker writes them (W8-53): a file out of that order
makes the next `--relax` run rewrite the whole of it.
"""

from __future__ import annotations

import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_schema_required as required


class ShippedReviewTest(unittest.TestCase):
    def test_no_entry_carries_a_field_or_names_a_case(self) -> None:
        review = json.loads(required.REVIEW.read_text(encoding="utf-8"))
        leftovers = sorted(
            f"{tool}.{key}"
            for tool, entry in review.items()
            for key in ("carried", "proven_by")
            if key in entry
        )
        self.assertEqual(leftovers, [], "read the handler and list the field under read")


class ShippedFilesTest(unittest.TestCase):
    def test_each_file_is_the_text_the_checker_writes(self) -> None:
        for path in (required.SCHEMAS, required.REVIEW):
            text = path.read_text(encoding="utf-8")
            self.assertEqual(
                text,
                required.canonical(json.loads(text)),
                f"{path.name} is out of order; rewrite it with mcp_schema_required.canonical",
            )

    def test_the_text_keeps_a_list_in_its_order_and_sorts_every_object(self) -> None:
        data = {"b": [3, 1, 2], "a": {"z": 1, "y": {"d": 0, "c": 0}}}
        text = required.canonical(data)
        self.assertEqual(json.loads(text), data)
        self.assertEqual(json.loads(text)["b"], [3, 1, 2])
        self.assertLess(text.index('"a"'), text.index('"b"'))
        self.assertLess(text.index('"y"'), text.index('"z"'))
        self.assertLess(text.index('"c"'), text.index('"d"'))
        self.assertTrue(text.endswith("}\n"))


if __name__ == "__main__":
    unittest.main()
