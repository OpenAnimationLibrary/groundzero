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


if __name__ == "__main__":
    unittest.main()
