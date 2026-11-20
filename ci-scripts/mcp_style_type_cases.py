"""Qualify the style type catalog and the type fields of palette.inspect (W5 item 18)."""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

REFUSALS = {
    "raster_pattern": "library_resource",
    "vector_pattern": "library_resource",
    "vector_brush": "reserved_brush_resources",
    "mypaint": "reserved_brush_resources",
    "airbrush_raster": "not_offered_by_editor",
    "no_color_raster": "not_offered_by_editor",
    "blend_raster": "not_offered_by_editor",
    "cleanup_color": "cleanup_palette_only",
    "cleanup_black": "cleanup_palette_only",
    "linear_gradient": "not_in_profile",
    "radial_gradient": "not_in_profile",
}
PARAM_TYPES = {"bool", "int", "enum", "double", "file_path"}


def catalog(test: NativeAcceptance, palette: str = "any") -> list[dict[str, Any]]:
    """Return every record of palette.style_types, following next_offset."""
    records: list[dict[str, Any]] = []
    offset = 0
    while True:
        page = test.success(
            "palette.style_types", {"offset": offset, "limit": 16, "palette": palette}
        )
        test.assertEqual(page["profile"], "styles-v1")
        records.extend(page["types"])
        if page["next_offset"] is None:
            test.assertEqual(len(records), page["total"])
            return records
        offset = page["next_offset"]


def _check_param(test: NativeAcceptance, kind: str, index: int, param: dict[str, Any]) -> None:
    where = (kind, index)
    test.assertEqual(param["index"], index, where)
    test.assertTrue(param["native_name"], where)
    test.assertIn(param["type"], PARAM_TYPES, where)
    test.assertEqual(param["writable"], param["type"] != "file_path", where)
    if param["type"] in {"int", "double"}:
        low, high = param["minimum"], param["maximum"]
        if low is not None and high is not None:
            test.assertLessEqual(low, high, where)
    else:
        test.assertIsNone(param["minimum"], where)
    if param["type"] == "enum":
        test.assertTrue(param["items"], where)
        if param["default"] is not None:
            test.assertIn(param["default"], param["items"], where)


@acceptance_case
def style_catalog_describes_every_class(test: NativeAcceptance) -> None:
    """The catalog lists each registered class once, with typed parameters (DRW-09 #1)."""
    records = catalog(test)
    kinds = [record["kind"] for record in records]
    test.assertEqual(len(kinds), len(set(kinds)), "a kind is listed twice")
    test.assertEqual(len({record["tag"] for record in records}), len(records))
    by_kind = {record["kind"]: record for record in records}
    solid = by_kind["solid"]
    test.assertEqual((solid["tag"], solid["admission"], solid["refusal"]), (3, "admitted", None))
    test.assertEqual(len(solid["color_params"]), 1)
    for record in records:
        for index, param in enumerate(record["params"]):
            _check_param(test, record["kind"], index, param)
        test.assertEqual(record["admission"] == "refused", record["refusal"] is not None)
        if record["refusal"] is not None:
            test.assertEqual(record["writer_tools"], [], record["kind"])
    for kind, reason in REFUSALS.items():
        if kind in by_kind:
            test.assertEqual(by_kind[kind]["refusal"], reason, kind)
    admitted = [record for record in records if record["admission"] == "admitted"]
    test.assertGreater(len(admitted), 20, "the profile admits procedural classes")


@acceptance_case
def style_catalog_filters_and_pages(test: NativeAcceptance) -> None:
    """The palette filter keeps classes that suit it, and pages are stable."""
    everything = catalog(test)
    raster = catalog(test, "toonz_raster")
    vector = catalog(test, "vector")
    test.assertTrue(all("toonz_raster" in record["palettes"] for record in raster))
    test.assertTrue(all("vector" in record["palettes"] for record in vector))
    test.assertLess(len(raster), len(everything))
    test.assertIn("solid", {record["kind"] for record in raster})
    first = test.success("palette.style_types", {"offset": 0, "limit": 3})
    test.assertEqual(first["types"], everything[:3])
    test.assertEqual(first["next_offset"], 3)
    past = test.success("palette.style_types", {"offset": 256, "limit": 4})
    test.assertEqual((past["types"], past["next_offset"]), ([], None))
    test.schema_failure("palette.style_types", {"palette": "cleanup"})
    test.schema_failure("palette.style_types", {"limit": 129})
    test.schema_failure("palette.style_types", {"surprise": True})


@acceptance_case
def palette_inspect_reports_types(test: NativeAcceptance) -> None:
    """palette.inspect names the class of each style and reads its colors (DRW-09 #2)."""
    document = test.create("Style types")
    level = test.mutate("level.create", document, name="Ink", format="vector")["level_id"]
    color = {"r": 10, "g": 20, "b": 30, "a": 255}
    created = test.mutate(
        "palette.create_style", document, level_id=level, name="Paint", color=color
    )
    styles = test.success("palette.inspect", {"document_id": document, "level_id": level})["styles"]
    test.assertEqual(styles[0]["kind"], "solid")
    test.assertTrue(styles[0]["paged"] and not styles[0]["removed"])
    paint = styles[created["style_id"]]
    test.assertEqual(paint["kind"], "solid")
    test.assertEqual(paint["type"], {"tag": 3, "admission": "admitted"})
    test.assertEqual(paint["colors"], [color])
    test.assertEqual(paint["params"], [])
    test.assertIsNone(paint["texture"])
