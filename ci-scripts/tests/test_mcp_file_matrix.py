"""Prove which file-boundary scenarios Windows leaves out, and that the others stay in."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_file_matrix as matrix

LABELS = [scenario[0] for scenario in [*matrix.COMMON, *sum(matrix.BY_MODE.values(), [])]]


class WindowsSkips(unittest.TestCase):
    def test_nothing_is_left_out_off_windows(self) -> None:
        with mock.patch.object(matrix.os, "name", "posix"):
            self.assertEqual([label for label in LABELS if matrix.windows_skip(label)], [])

    def test_windows_leaves_out_only_permission_bits_and_fifos(self) -> None:
        with mock.patch.object(matrix.os, "name", "nt"):
            skipped = {label: matrix.windows_skip(label) for label in LABELS}
        left_out = {label for label, reason in skipped.items() if reason}
        self.assertEqual(
            left_out,
            {"unreadable folder", "read-only folder", "named pipe", "named pipe as destination"},
        )
        self.assertIn("ACL", skipped["unreadable folder"])
        self.assertIn("FIFO", skipped["named pipe"])

    def test_every_label_windows_names_is_a_scenario_or_a_shared_probe(self) -> None:
        shared = {"unreadable file"}
        self.assertEqual((matrix.CHMOD_DENIES | matrix.FIFOS) - set(LABELS), shared)


class WindowsLength(unittest.TestCase):
    """The worker refuses an absolute path longer than 259 UTF-16 units on Windows."""

    def overlong(self, path: str) -> bool:
        with mock.patch.object(matrix.os, "name", "nt"):
            return matrix.windows_overlong(path)

    def test_the_limit_is_measured_on_the_cleaned_absolute_path(self) -> None:
        root = matrix.os.path.abspath(matrix.os.sep)
        at_limit = root + "n" * (matrix.WINDOWS_PATH_UNITS - len(root))
        self.assertFalse(self.overlong(at_limit))
        self.assertTrue(self.overlong(at_limit + "n"))
        # The worker cleans the path first: a doubled separator or a trailing one is no unit.
        self.assertFalse(self.overlong(at_limit + matrix.os.sep))

    def test_a_character_beyond_the_basic_plane_takes_two_units(self) -> None:
        root = matrix.os.path.abspath(matrix.os.sep)
        name = "n" * (matrix.WINDOWS_PATH_UNITS - len(root) - 1)
        self.assertFalse(self.overlong(root + name + "n"))
        self.assertTrue(self.overlong(root + name + chr(0x1F600)))

    def test_nothing_is_too_long_off_windows(self) -> None:
        with mock.patch.object(matrix.os, "name", "posix"):
            self.assertFalse(matrix.windows_overlong("/" + "n" * 4000))


if __name__ == "__main__":
    unittest.main()
