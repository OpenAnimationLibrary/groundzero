"""Keep the worker's META and raster editing code clear of the reserved brush work.

w5-styles-raster reserved boundary: `automation_meta*.cpp` and `automation_raster*.cpp` call
only toonzlib, tcore, trop and the per-object assistant functions. They include no tnztools
brush, eraser, fill or selection tool header and never call the scene scans
`scanReplicators` or `scanAssistants`, which need a TTool (reserved refactor N-B4).
"""

from __future__ import annotations

import re
import unittest
from pathlib import Path

SOURCES = Path(__file__).resolve().parents[2] / "toonz" / "sources" / "toonz"
FORBIDDEN = {
    r'#\s*include\s*[<"]tools/[^>"]*(?:brush|eraser|fill|selection)[^>"]*[>"]': "a brush header",
    r"\bscanReplicators\b": "scanReplicators",
    r"\bscanAssistants\b": "scanAssistants",
}


def boundary_sources() -> list[Path]:
    """The worker sources the boundary covers."""
    return sorted([*SOURCES.glob("automation_meta*.cpp"), *SOURCES.glob("automation_raster*.cpp")])


def violations(text: str) -> list[str]:
    """Name each forbidden include or call in a source text, comments dropped."""
    code = "\n".join(line.split("//", 1)[0] for line in text.splitlines())
    return [name for pattern, name in FORBIDDEN.items() if re.search(pattern, code)]


class BrushBoundary(unittest.TestCase):
    """The META and raster files stay on their side of the reserved boundary."""

    def test_sources_exist(self) -> None:
        self.assertTrue((SOURCES / "automation_meta.cpp").is_file())

    def test_no_brush_header_or_scene_scan(self) -> None:
        for path in boundary_sources():
            with self.subTest(source=path.name):
                self.assertEqual(violations(path.read_text(encoding="utf-8")), [])

    def test_the_patterns_find_what_they_forbid(self) -> None:
        text = '#include "tools/toonzrasterbrushtool.h"\nTReplicator::scanReplicators(t);\n'
        self.assertEqual(violations(text), ["a brush header", "scanReplicators"])
        self.assertEqual(violations("// scanAssistants is reserved\n"), [])


if __name__ == "__main__":
    unittest.main()
