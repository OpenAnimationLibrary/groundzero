"""Prove the sheet oracle's scene digest ignores save metadata and nothing else."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_live_sheet_oracle as oracle

SCENE = """<tnz framecount="6" version="71.1">
  <generator>
    "OpenToonz 1.8"
  </generator>
  <levelSet><levels><level id='1'>
    <path castId="911c653e" castUnsaved="1">
      "+drawings/level-0.pli"
    </path></level></levels></levelSet>
  <xsheet><columns><levelColumn id='2'><cells>
    0 2 <level id='1'/>0001 0
  </cells></levelColumn></columns></xsheet>
  <history>
    "saved 2026-11-19 by someone"
  </history>
</tnz>
"""


class SceneDigest(unittest.TestCase):
    def test_save_metadata_is_ignored(self) -> None:
        other = (
            SCENE.replace("OpenToonz 1.8", "GroundZero 2")
            .replace("911c653e", "00000000")
            .replace('castUnsaved="1"', 'castUnsaved="0"')
            .replace("+drawings/level-0.pli", "/elsewhere/level-0.pli")
            .replace("2026-11-19 by someone", "2027-01-01")
            .replace("\n    ", "\n\t")
        )
        self.assertEqual(oracle.canonical_scene(SCENE), oracle.canonical_scene(other))

    def test_a_changed_cell_changes_the_digest(self) -> None:
        held = SCENE.replace("0 2 <level id='1'/>0001", "0 3 <level id='1'/>0001")
        self.assertNotEqual(oracle.canonical_scene(SCENE), oracle.canonical_scene(held))

    def test_fx_sets_compare_as_sets(self) -> None:
        first = (
            "<terminal> <fxnode> <A id='3'/> </fxnode> <fxnode> <A id='5'/> </fxnode> </terminal>"
        )
        second = (
            "<terminal> <fxnode> <A id='5'/> </fxnode> <fxnode> <A id='3'/> </fxnode> </terminal>"
        )
        self.assertEqual(oracle.canonical_scene(first), oracle.canonical_scene(second))
        other = second.replace("id='3'", "id='4'")
        self.assertNotEqual(oracle.canonical_scene(first), oracle.canonical_scene(other))

    def test_references_resolve_to_detached_handles(self) -> None:
        table = {"$column": {2: "column_9"}, "$level": {"Art": "level_3"}, "$object": {}}
        value = {
            "columns": [{"column_id": {"$column": 2}, "runs": [{"level_id": {"$level": "Art"}}]}],
            "source_directory": {"$path": "src"},
        }
        self.assertEqual(
            oracle.resolve(value, table, Path("/project")),
            {
                "columns": [{"column_id": "column_9", "runs": [{"level_id": "level_3"}]}],
                "source_directory": "/project/src",
            },
        )

    def test_folder_level_order_is_not_scene_content(self) -> None:
        first = "<levels> <level id='7'/> <level id='2'/> </levels>"
        second = "<levels> <level id='2'/> <level id='7'/> </levels>"
        self.assertEqual(oracle.canonical_scene(first), oracle.canonical_scene(second))


if __name__ == "__main__":
    unittest.main()
