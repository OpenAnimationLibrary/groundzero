"""The folder a recording run keeps its worker's files in is not a path of one machine."""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from mcp_worker import short_scratch

SCRIPTS = Path(__file__).resolve().parents[1]
RECORDERS = ("mcp_drawing_matrix_record.py", "mcp_fx_matrix_record.py")


class ShortScratchTest(unittest.TestCase):
    def test_a_folder_that_was_asked_for_is_made_and_returned_canonical(self) -> None:
        with tempfile.TemporaryDirectory() as parent:
            asked = Path(parent) / "nested" / "scratch"
            folder = short_scratch(asked)
            self.assertTrue(folder.is_dir())
            self.assertEqual(folder, asked.resolve())

    def test_the_default_exists_and_is_canonical_and_short(self) -> None:
        folder = short_scratch()
        self.assertTrue(folder.is_dir())
        self.assertEqual(folder, folder.resolve())
        self.assertEqual(folder.name, "gzq")
        if Path("/tmp").is_dir():
            self.assertLess(len(str(folder)), 40)

    def test_a_folder_that_exists_is_kept(self) -> None:
        with tempfile.TemporaryDirectory() as parent:
            marker = Path(parent) / "kept.txt"
            marker.write_text("kept", encoding="utf-8")
            short_scratch(Path(parent))
            self.assertTrue(marker.is_file())

    def test_no_recorder_names_a_folder_of_one_machine(self) -> None:
        for name in RECORDERS:
            text = (SCRIPTS / name).read_text(encoding="utf-8")
            self.assertNotIn("/private/tmp", text, name)
            self.assertIn("--scratch", text, name)


if __name__ == "__main__":
    unittest.main()
