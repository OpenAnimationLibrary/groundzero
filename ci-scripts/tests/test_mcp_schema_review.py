"""Prove the output-schema review lists the fields a reviewer read under `read` and nothing else.

Fields once sat under `carried`, with a `proven_by` case, until a reviewer read their handler
(W6F-2 read the last of them). The check no longer reads either key, so one left in the file
would be accepted silently as a note and prove nothing.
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


if __name__ == "__main__":
    unittest.main()
