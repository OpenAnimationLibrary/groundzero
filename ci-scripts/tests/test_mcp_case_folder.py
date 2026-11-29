"""Case folder names: whole test names off Windows, short and still distinct on Windows."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from mcp_acceptance import WINDOWS_CASE_PREFIX, case_folder_prefix

LONG = "test_studio_palette_write_through_keeps_the_receipt_of_every_style_it_rewrote"


class CaseFolderPrefix(unittest.TestCase):
    def test_a_name_is_kept_whole_off_windows(self) -> None:
        self.assertEqual(case_folder_prefix(LONG, windows=False), LONG + "-")

    def test_a_short_name_is_kept_whole_on_windows(self) -> None:
        self.assertEqual(case_folder_prefix("test_open", windows=True), "test_open-")

    def test_a_long_name_is_shortened_on_windows(self) -> None:
        prefix = case_folder_prefix(LONG, windows=True)
        self.assertEqual(len(prefix), WINDOWS_CASE_PREFIX + 10)
        self.assertTrue(prefix.startswith(LONG[:WINDOWS_CASE_PREFIX] + "-"))

    def test_names_sharing_a_start_stay_distinct_on_windows(self) -> None:
        other = LONG[:-1] + "s"
        self.assertNotEqual(
            case_folder_prefix(LONG, windows=True), case_folder_prefix(other, windows=True)
        )


if __name__ == "__main__":
    unittest.main()
