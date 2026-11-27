"""Prove that sources the build dropped do not return: the farm client's `runcasm` command lines."""

from __future__ import annotations

import re
import unittest
from pathlib import Path

FARM = Path(__file__).resolve().parents[2] / "toonz" / "sources" / "toonzfarm"
RUNCASM_COMMAND = re.compile(r'"runcasm\s')


class FarmSourcesTest(unittest.TestCase):
    def test_no_farm_source_builds_a_runcasm_command_line(self) -> None:
        paths = sorted(p for p in FARM.rglob("*") if p.suffix in {".cpp", ".h"})
        self.assertGreater(len(paths), 20)
        found = [
            str(path.relative_to(FARM))
            for path in paths
            if "tests" not in path.relative_to(FARM).parts
            and RUNCASM_COMMAND.search(path.read_text(errors="replace"))
        ]
        self.assertEqual(found, [], "the farm builds no runcasm task; the controller refuses it")


if __name__ == "__main__":
    unittest.main()
