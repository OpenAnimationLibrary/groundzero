"""Prove the structure reading ignores what a document makes up and names what really differs."""

from __future__ import annotations

import copy
import sys
import unittest
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_corpus_structure as structure


def level(identifier: str, name: str, form: str = "vector", drawings: int = 2) -> dict[str, Any]:
    return {
        "level_id": identifier,
        "name": name,
        "format": form,
        "drawings": [{"number": number, "suffix": ""} for number in range(1, drawings + 1)],
    }


def column(identifier: str, name: str, position: int) -> dict[str, Any]:
    return {
        "column_id": identifier,
        "object_id": f"object_{identifier}",
        "name": name,
        "kind": "vector",
        "position": position,
        "last_frame": 3,
        "visible": True,
        "camstand_visible": True,
        "preview_visible": True,
        "locked": False,
        "opacity": 255,
        "color_filter_id": 0,
    }


def output() -> dict[str, Any]:
    return {
        "bpp": 32,
        "frame_rate": 24,
        "linear_color_space": False,
        "shrink": 1,
        "step": 1,
        "range": {"kind": "all"},
        "aspect_export": {
            "mode": "none",
            "ratio": 1.7,
            "color": {"r": 0, "g": 0, "b": 0, "a": 255},
        },
    }


def readings(prefix: str = "a") -> dict[str, Any]:
    """The raw answers for a two-column scene; the prefix changes every id the document makes."""
    levels = [level(f"{prefix}_l1", "Ink"), level(f"{prefix}_l2", "Sub", "subxsheet", 0)]
    summary = {
        "frame_rate": 24,
        "frame_count": 3,
        "camera": {"width_px": 32, "height_px": 32, "width_in": 16, "height_in": 16},
        "columns": [column(f"{prefix}_c1", "Col1", 0), column(f"{prefix}_c2", "Col2", 1)],
        "levels": levels,
        "objects": [
            {
                "object_id": f"{prefix}_o1",
                "kind": "table",
                "name": "Table",
                "parent_id": None,
                "locked": False,
            },
            {
                "object_id": f"{prefix}_o2",
                "kind": "column",
                "name": "Col1",
                "parent_id": f"{prefix}_o1",
                "locked": False,
            },
        ],
    }

    def ink() -> dict[str, Any]:
        return {"level_id": f"{prefix}_l1", "drawing_id": {"number": 1, "suffix": ""}}

    cells = [
        {"result": {"cells": [ink(), ink(), {"empty": True}]}},
        {"error": {"code": "incompatible_column"}},
    ]
    ports = [{"name": "Source", "type": "image", "connected": True, "source_fx_id": f"{prefix}_f2"}]
    graph = {
        "xsheet_fx_id": f"{prefix}_f0",
        "current_output_fx_id": f"{prefix}_f0",
        "effects": [
            {
                "fx_id": f"{prefix}_f1",
                "type": "blurFx",
                "name": "Blur",
                "column_index": 0,
                "enabled": True,
                "terminal": True,
                "ports": ports,
            },
            {
                "fx_id": f"{prefix}_f2",
                "type": "columnFx",
                "name": "Col1",
                "column_index": 0,
                "enabled": True,
                "terminal": False,
                "ports": [],
            },
        ],
    }
    properties = {
        "background_color": {"r": 255, "g": 255, "b": 255, "a": 0},
        "column_filters_on_render": False,
        "field_guide": {"size": 16, "aspect_ratio": 1.7},
        "markers": {"interval": 6, "start_frame": 0},
        "sync_color_settings": True,
        "output": output(),
        "preview": output(),
    }
    return {"summary": summary, "cells": cells, "graph": graph, "properties": properties}


def with_a_trailing_column(prefix: str = "a") -> dict[str, Any]:
    """The two-column scene whose second column shows a level of its own, with that column's
    stage object, its column effect and an effect it feeds."""
    raw = readings(prefix)
    raw["summary"]["levels"].append(level(f"{prefix}_l3", "Gone"))
    gone = {"level_id": f"{prefix}_l3", "drawing_id": {"number": 1, "suffix": ""}}
    raw["cells"][1] = {"result": {"cells": [gone, gone, gone]}}
    raw["summary"]["objects"].append(
        {
            "object_id": f"object_{prefix}_c2",
            "kind": "column",
            "name": "Col2",
            "parent_id": f"{prefix}_o1",
            "locked": False,
        }
    )
    raw["graph"]["effects"] += [
        {
            "fx_id": f"{prefix}_f3",
            "type": "columnFx",
            "name": "Col2",
            "column_id": f"{prefix}_c2",
            "column_index": 1,
            "enabled": True,
            "terminal": True,
            "ports": [],
        },
        {
            "fx_id": f"{prefix}_f4",
            "type": "glowFx",
            "name": "Glow",
            "enabled": True,
            "terminal": False,
            "ports": [
                {
                    "name": "Light",
                    "type": "image",
                    "connected": True,
                    "source_fx_id": f"{prefix}_f3",
                }
            ],
        },
    ]
    return raw


def read(raw: dict[str, Any]) -> dict[str, Any]:
    return structure.structure_of(raw["summary"], raw["cells"], raw["graph"], raw["properties"])


class ReadingTest(unittest.TestCase):
    def test_two_documents_of_one_scene_read_the_same(self) -> None:
        self.assertEqual(structure.differences(read(readings("a")), read(readings("b"))), [])

    def test_the_reading_names_cells_by_level_and_drawing(self) -> None:
        cells = read(readings())["columns"][0]["cells"]
        self.assertEqual(cells, ["Ink/vector#1", "Ink/vector#1", ""])
        self.assertEqual(
            read(readings())["columns"][1]["cells"], {"refused": "incompatible_column"}
        )

    def test_a_moved_cell_is_named(self) -> None:
        raw = readings("b")
        raw["cells"][0]["result"]["cells"][1]["drawing_id"]["number"] = 2
        found = structure.differences(read(readings("a")), read(raw))
        self.assertEqual(found, ["scene.columns[0].cells[1]: 'Ink/vector#1' -> 'Ink/vector#2'"])

    def test_a_changed_column_setting_is_named(self) -> None:
        raw = readings("b")
        raw["summary"]["columns"][1]["preview_visible"] = False
        found = structure.differences(read(readings("a")), read(raw))
        self.assertEqual(found, ["scene.columns[1].preview_visible: True -> False"])

    def test_a_dropped_level_or_drawing_is_named(self) -> None:
        raw = readings("b")
        raw["summary"]["levels"][0]["drawings"].pop()
        found = structure.differences(read(readings("a")), read(raw))
        self.assertEqual(len(found), 1)
        self.assertIn("scene.levels[", found[0])

    def test_a_rewired_or_disabled_effect_is_named(self) -> None:
        raw = readings("b")
        raw["graph"]["effects"][0]["ports"][0]["source_fx_id"] = "b_f0"
        raw["graph"]["effects"][1]["enabled"] = False
        found = structure.differences(read(readings("a")), read(raw))
        self.assertEqual(len(found), 2, found)
        self.assertTrue(any(".enabled: True -> False" in line for line in found), found)
        self.assertTrue(any(".from: " in line for line in found), found)

    def test_a_changed_option_or_camera_is_named(self) -> None:
        raw = readings("b")
        raw["properties"]["output"]["aspect_export"]["mode"] = "crop"
        raw["summary"]["camera"]["width_px"] = 64
        found = structure.differences(read(readings("a")), read(raw))
        self.assertEqual(len(found), 2, found)

    def test_a_missing_column_is_a_difference_not_an_error(self) -> None:
        raw = readings("b")
        raw["summary"]["columns"].pop()
        raw["cells"].pop()
        found = structure.differences(read(readings("a")), read(raw))
        self.assertTrue(found)


class ExpectationTest(unittest.TestCase):
    def test_sub_xsheet_levels_leave_the_reading_of_a_scene_with_losses(self) -> None:
        reading = read(readings())
        self.assertEqual(len(reading["levels"]), 2)
        kept = structure.without_sub_xsheets(reading)
        self.assertEqual([row["level"] for row in kept["levels"]], ["Ink/vector"])
        self.assertEqual(kept["columns"], reading["columns"])

    def test_an_old_scene_reads_every_new_option_off(self) -> None:
        self.assertEqual(structure.options_off(read(readings())), [])
        raw = readings()
        raw["properties"]["preview"]["aspect_export"]["mode"] = "letterbox"
        raw["properties"]["column_filters_on_render"] = True
        found = structure.options_off(read(raw))
        self.assertEqual(len(found), 2, found)
        self.assertIn("preview", found[0])

    def test_trailing_columns_the_save_drops_leave_with_their_objects_and_effects(self) -> None:
        raw = with_a_trailing_column()
        expected = structure.structure_of(
            raw["summary"],
            raw["cells"],
            raw["graph"],
            raw["properties"],
            frozenset({"a_l3"}),
            dropped=1,
        )
        saved = with_a_trailing_column("b")
        saved["summary"]["columns"].pop()
        saved["summary"]["columns"][0]["last_frame"] = 1
        saved["summary"]["frame_count"] = 2
        saved["summary"]["objects"].pop()
        saved["cells"].pop()
        saved["graph"]["effects"] = [
            row for row in saved["graph"]["effects"] if row["fx_id"] != "b_f3"
        ]
        saved["graph"]["effects"][-1]["ports"][0] = {"name": "Light", "type": "image"}
        self.assertEqual(structure.differences(expected, read(saved)), [])
        self.assertEqual(expected["frame_count"], 2)

    def test_a_dropped_column_that_still_shows_cells_is_a_failure(self) -> None:
        raw = with_a_trailing_column()
        with self.assertRaisesRegex(AssertionError, "'Col2', which is not empty"):
            structure.structure_of(
                raw["summary"], raw["cells"], raw["graph"], raw["properties"], dropped=1
            )

    def test_unequal_lists_are_one_difference(self) -> None:
        before = copy.deepcopy(read(readings()))
        after = copy.deepcopy(before)
        after["objects"].pop()
        self.assertEqual(len(structure.differences(before, after)), 1)


if __name__ == "__main__":
    unittest.main()
