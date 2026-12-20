"""Qualify the style type catalog and the type fields of palette.inspect (W5 item 18)."""

from __future__ import annotations

import base64
import hashlib
import json
import shutil
import sys
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_native_oracle import decode_file, find_tcomposer, render_with_tcomposer
from mcp_png import decode_png, write_fixture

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


RED = {"r": 220, "g": 30, "b": 40, "a": 255}
BLUE = {"r": 20, "g": 60, "b": 230, "a": 200}
DRAWING = {"number": 1, "suffix": ""}
VARIANTS = ("default", "min", "max", "mid")


def procedural(records: list[dict[str, Any]]) -> list[dict[str, Any]]:
    """The admitted procedural classes of the vector palette."""
    return [
        record
        for record in records
        if record["admission"] == "admitted"
        and record["category"] in {"region_procedural", "stroke_procedural"}
    ]


def _value(param: dict[str, Any], variant: str) -> Any:
    """The value of a variant for one parameter, or None to keep the class default."""
    if variant == "default" or param["type"] == "file_path":
        return None
    low, high = param["minimum"], param["maximum"]
    if param["type"] == "bool":
        return variant == "max"
    if param["type"] == "enum":
        return param["items"][{"min": 0, "max": -1, "mid": len(param["items"]) // 2}[variant]]
    if low is None or high is None:
        return None
    if param["type"] == "int":
        return {"min": low, "max": high, "mid": (low + high) // 2}[variant]
    return {"min": low, "max": high, "mid": (low + high) / 2 + (high - low) * 0.0123456789}[variant]


def parameters(record: dict[str, Any], variant: str) -> list[dict[str, Any]]:
    """The params of a request that sets every parameter to the variant's value."""
    entries = []
    for param in record["params"]:
        value = _value(param, variant)
        if value is not None:
            entries.append(
                {"index": param["index"], "native_name": param["native_name"], "value": value}
            )
    return entries


def _inspect_all(test: NativeAcceptance, document: str, level: str) -> dict[int, dict[str, Any]]:
    styles: dict[int, dict[str, Any]] = {}
    offset: int | None = 0
    while offset is not None:
        page = test.success(
            "palette.inspect",
            {"document_id": document, "level_id": level, "offset": offset, "limit": 128},
        )
        styles.update({style["style_id"]: style for style in page["styles"]})
        offset = page["next_offset"]
    return styles


def _vector_level(test: NativeAcceptance, document: str, name: str = "Ink") -> str:
    level = test.mutate("level.create", document, name=name, format="vector")["level_id"]
    test.mutate("drawing.create", document, level_id=level, drawing_id=DRAWING, format="vector")
    return level


def _create(test: NativeAcceptance, document: str, level: str, record, variant: str) -> int:
    colors = [{"index": i, "color": BLUE} for i in range(1, len(record["color_params"]))]
    created = test.mutate(
        "palette.create_style",
        document,
        level_id=level,
        name=f"{record['kind']} {variant}",
        color=RED,
        kind=record["kind"],
        params=parameters(record, variant),
        colors=colors,
    )
    return created["style_id"]


@acceptance_case
def procedural_round_trip(test: NativeAcceptance) -> None:
    """Each admitted class keeps its default, minimum, maximum and interior values on reopen."""
    records = procedural(catalog(test, "vector"))
    document = test.create("Procedural round trip")
    level = _vector_level(test, document)
    created = {
        (record["kind"], variant): _create(test, document, level, record, variant)
        for record in records
        for variant in VARIANTS
    }
    before = _inspect_all(test, document, level)
    saved = test.mutate("scene.save_copy", document, directory=str(test.workspace / "styles"))
    opened = test.mutate("scene.open", None, path=saved["package_directory"])
    summary = test.success("scene.summary", {"document_id": opened["document_id"]})
    after = _inspect_all(test, opened["document_id"], summary["levels"][0]["level_id"])
    for (kind, variant), style_id in created.items():
        where = (kind, variant)
        for key in ("kind", "params", "colors", "name"):
            test.assertEqual(after[style_id][key], before[style_id][key], (where, key))
        test.assertEqual(before[style_id]["kind"], kind, where)


@acceptance_case
def wrong_param_type_whole_batch(test: NativeAcceptance) -> None:
    """One wrong entry refuses the whole call and nothing is clamped (DRW-09 F3)."""
    document = test.create("Whole batch")
    level = _vector_level(test, document)
    fur = next(record for record in procedural(catalog(test, "vector")) if record["kind"] == "fur")
    style = _create(test, document, level, fur, "mid")
    before = _inspect_all(test, document, level)[style]
    good = {"index": 1, "native_name": "Size", "value": 0.25}
    request = {"level_id": level, "style_id": style, "target": {"kind": "static"}, "colors": []}
    refusals = {
        "wrong_type": {"index": 0, "native_name": "Angle", "value": "steep"},
        "out_of_range": {"index": 0, "native_name": "Angle", "value": 181},
        "param_name_mismatch": {"index": 0, "native_name": "Slope", "value": 10},
        "index_out_of_range": {"index": 7, "native_name": "Size", "value": 0.5},
        "duplicate_index": {"index": 1, "native_name": "Size", "value": 0.5},
    }
    for reason, bad in refusals.items():
        params = request | {"params": [good, bad]}
        error = test.handler_failure(
            "palette.style.set_params", test.write_params(document, params), "invalid_params"
        )
        test.assertEqual(error["details"]["reason"], reason, error)
        test.assertEqual(error["details"]["entries"][0]["reason"], reason, error)
        test.assertEqual(_inspect_all(test, document, level)[style], before, reason)
    test.schema_failure(
        "palette.style.set_params",
        test.write_params(document, request | {"style_id": 4096, "params": [good]}),
    )
    test.schema_failure(
        "palette.style.set_params",
        test.write_params(document, request | {"params": [{**good, "value": 1e12}]}),
    )
    test.schema_failure(
        "palette.style.set_params",
        test.write_params(document, request | {"params": [{**good, "native_name": ""}]}),
    )
    changed = test.mutate("palette.style.set_params", document, **request, params=[good])
    test.assertTrue(changed["changed"])
    test.assertEqual(changed["params"][1]["value"], 0.25)
    repeat = test.mutate("palette.style.set_params", document, **request, params=[good])
    test.assertFalse(repeat["changed"])
    test.assertEqual(repeat["revision"], changed["revision"])
    solid = test.mutate("palette.create_style", document, level_id=level, name="S", color=RED)
    owner = test.handler_failure(
        "palette.style.set_params",
        test.write_params(document, request | {"style_id": solid["style_id"], "params": []}),
        "unsupported_style",
    )
    test.assertEqual(owner["details"]["owner_tool"], "palette.update_style")


@acceptance_case
def recolor_is_not_type_replacement(test: NativeAcceptance) -> None:
    """A recolor keeps the class; a type replacement keeps id, name, page and color (DRW-09 #2)."""
    document = test.create("Replace type")
    level = _vector_level(test, document)
    page = test.mutate("palette.page.create", document, level_id=level, name="Textures")
    test.assertEqual(page["page_count"], 2)
    style = test.mutate(
        "palette.create_style",
        document,
        level_id=level,
        name="Keyed",
        color=RED,
        page_index=1,
    )["style_id"]
    for frame, color in ((0, RED), (12, BLUE)):
        test.mutate(
            "palette.update_style",
            document,
            level_id=level,
            style_id=style,
            keyframe=frame,
            color=color,
        )
    base = {"level_id": level, "style_id": style, "kind": "fur", "params": [], "colors": []}
    plan = test.mutate("palette.style.replace_type", document, **base, dry_run=True)
    test.assertTrue(plan["dry_run"])
    test.assertEqual((plan["losses"], plan["discarded_keys"]), (["discarded_keys"], [0, 12]))
    test.assertEqual(plan["kind"], "fur")
    test.assertEqual(_inspect_all(test, document, level)[style]["kind"], "solid")
    refused = test.handler_failure(
        "palette.style.replace_type",
        test.write_params(document, base | {"dry_run": False}),
        "losses_not_accepted",
    )
    test.assertEqual(refused["details"]["missing"], ["discarded_keys"])
    stale = test.write_params(
        document,
        base
        | {
            "dry_run": False,
            "plan_digest": "sha256:" + "0" * 64,
            "accept_losses": ["discarded_keys"],
        },
    )
    error = test.handler_failure("palette.style.replace_type", stale, "plan_changed")
    test.assertEqual(error["details"]["plan_digest"], plan["plan_digest"])
    done = test.mutate(
        "palette.style.replace_type",
        document,
        **base,
        dry_run=False,
        plan_digest=plan["plan_digest"],
        accept_losses=["discarded_keys"],
    )
    after = _inspect_all(test, document, level)[style]
    test.assertEqual(
        (done["previous_kind"], after["kind"], done["page_index"]), ("solid", "fur", 1)
    )
    test.assertEqual((after["name"], after["colors"][0]), ("Keyed", RED))
    test.assertEqual(after["keyframes"], [])
    recolor = test.mutate(
        "palette.style.set_params",
        document,
        level_id=level,
        style_id=style,
        target={"kind": "static"},
        params=[],
        colors=[{"index": 0, "color": BLUE}],
    )
    test.assertEqual((recolor["kind"], recolor["colors"][0]), ("fur", BLUE))
    same = test.write_params(document, base | {"dry_run": False})
    test.handler_failure("palette.style.replace_type", same, "invalid_params")


def _grid(test: NativeAcceptance, records: list[dict[str, Any]]) -> tuple[str, str]:
    unit = 33.3
    document = test.mutate(
        "scene.create",
        None,
        name="Grid",
        width_px=640,
        height_px=400,
        width_in=640 / 120,
        height_in=400 / 120,
        frame_rate=24,
    )["document_id"]
    level = _vector_level(test, document)
    target = {"level_id": level, "drawing_id": DRAWING, "sharing": "all_exposures"}
    space = {"coordinate_space": "drawing_native"}
    for number, record in enumerate(records):
        x, y = (number % 8 - 3.5) * unit, (2 - number // 8) * unit
        style = _create(test, document, level, record, "default")
        if record["category"] == "stroke_procedural":
            points = [(x - 11, y - 6), (x, y + 8), (x + 11, y - 6)]
            test.mutate(
                "vector.edit",
                document,
                **target,
                **space,
                edits=[
                    {
                        "action": "add",
                        "style_id": style,
                        "points": [{"x": a, "y": b, "thickness": 2.5} for a, b in points],
                    }
                ],
            )
            continue
        corners = [(-1, -1), (0, -1), (1, -1), (1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1)]
        outline = [{"x": x + 10 * a, "y": y + 10 * b, "thickness": 0.6} for a, b in corners]
        test.mutate(
            "vector.edit",
            document,
            **target,
            **space,
            edits=[{"action": "add", "style_id": 1, "closed": True, "points": outline}],
        )
        test.mutate("vector.fill", document, **target, **space, x=x, y=y, style_id=style)
    column = test.mutate("column.create", document, name="Grid")["column_id"]
    test.mutate(
        "column.expose",
        document,
        level_id=level,
        drawing_id=DRAWING,
        column_id=column,
        start_frame=0,
        length=1,
    )
    return document, level


def _worker_pixels(
    test: NativeAcceptance, document: str, width: int = 640, height: int = 400
) -> list[tuple[int, int, int, int]]:
    job = test.mutate("render.preview", document, frame=0, width=width, height=height)
    test.assertEqual(test.wait_job(job["job_id"])["status"], "completed")
    artifact = test.success("job.result", {"job_id": job["job_id"]})["artifacts"][0]
    image = test.success("artifact.read", {"artifact_id": artifact["artifact_id"]})["image"]
    return decode_png(base64.b64decode(image["data"]))[2]


def _check_style_pixels(test, kind, ours, theirs):
    """Reject systematic differences and changes to the silhouette."""
    test.assertEqual(len(ours), len(theirs), kind)
    if ours == theirs:
        return
    # The macOS worker and standalone GL renderer can round a bicolor
    # sample to adjacent 8-bit RGB values. Allow only one such pixel in
    # the entire tile. Artistic solid can instead differ by one alpha
    # step on a partially covered pixel with identical RGB.
    rounded = False
    for index, (a, b) in enumerate(zip(ours, theirs, strict=True)):
        if a == b:
            continue
        if sys.platform == "darwin" and not rounded:
            rgb_close = all(abs(a[c] - b[c]) <= 1 for c in range(3))
            bicolor = kind == "bicolor" and a[3] == b[3] and rgb_close
            artistic = (
                kind == "artistic_solid"
                and a[:3] == b[:3]
                and 0 < a[3] < 255
                and 0 < b[3] < 255
                and abs(a[3] - b[3]) == 1
            )
            if bicolor or artistic:
                rounded = True
                continue
        test.fail(f"{kind} pixel {index}: worker {a}, tcomposer {b}")


@acceptance_case(worker_only="the batch renderer reads the package the worker saved on disk")
def procedural_styles_render_like_tcomposer(test: NativeAcceptance) -> None:
    """Each admitted class renders consistently in the worker and in tcomposer (P-ST-3)."""
    tcomposer = find_tcomposer(test.native_executable.parent)
    if tcomposer is None:
        test.skipTest("no tcomposer next to the application: build the tcomposer target")
        return
    from mcp_corpus_build import to_project

    records = procedural(catalog(test, "vector"))
    test.assertLessEqual(len(records), 40)
    document, _level = _grid(test, records)
    pixels = _worker_pixels(test, document)
    saved = test.mutate("scene.save_copy", document, directory=str(test.workspace / "grid"))
    project = test.directory / "batch"
    to_project(Path(saved["package_directory"]), project, "grid")
    frames = test.directory / "frames"
    frames.mkdir()
    rendered = render_with_tcomposer(
        tcomposer,
        project / "grid" / "scenes" / "shot.tnz",
        frames,
        range(0, 1),
        stuff=test.directory / "stuff",
    )
    width, _height, batch = decode_file(rendered[0])
    for number, record in enumerate(records):
        left, top = (number % 8) * 80, (number // 8) * 80
        rows = [(top + y) * width + left for y in range(80)]
        ours = [pixels[row + x] for row in rows for x in range(80)]
        theirs = [batch[row + x] for row in rows for x in range(80)]
        _check_style_pixels(test, record["kind"], ours, theirs)
        test.assertTrue(any(pixel[3] for pixel in ours), f"{record['kind']} drew nothing")
    shutil.rmtree(project, ignore_errors=True)


def _textured_square(test: NativeAcceptance, name: str, texture: Path) -> tuple[str, str, int]:
    """A 128 pixel scene whose one square shows a texture style made from the file."""
    document = test.mutate(
        "scene.create",
        None,
        name=name,
        width_px=128,
        height_px=128,
        width_in=128 / 120,
        height_in=128 / 120,
        frame_rate=24,
    )["document_id"]
    level = _vector_level(test, document)
    style = test.mutate(
        "palette.texture_style.create",
        document,
        level_id=level,
        name="Texture",
        page_index=0,
        path=str(texture),
        color={"r": 255, "g": 255, "b": 255, "a": 255},
        params=[],
    )
    target = {"level_id": level, "drawing_id": DRAWING, "sharing": "all_exposures"}
    space = {"coordinate_space": "drawing_native"}
    corners = [(-1, -1), (0, -1), (1, -1), (1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1)]
    outline = [{"x": 20 * a, "y": 20 * b, "thickness": 0.6} for a, b in corners]
    test.mutate(
        "vector.edit",
        document,
        **target,
        **space,
        edits=[{"action": "add", "style_id": 1, "closed": True, "points": outline}],
    )
    test.mutate("vector.fill", document, **target, **space, x=0, y=0, style_id=style["style_id"])
    column = test.mutate("column.create", document, name="Square")["column_id"]
    test.mutate(
        "column.expose",
        document,
        level_id=level,
        drawing_id=DRAWING,
        column_id=column,
        start_frame=0,
        length=1,
    )
    return document, level, style["style_id"]


def _texture_refusals(test: NativeAcceptance, document: str, level: str, good: Path) -> None:
    for suffix in ("bmp", "jpg", "tif", "gif"):
        path = test.inputs / f"refused.{suffix}"
        path.write_bytes(b"BM not converted")
        request = {"level_id": level, "name": "T", "page_index": 0, "color": RED, "params": []}
        error = test.handler_failure(
            "palette.texture_style.create",
            test.write_params(document, request | {"path": str(path)}),
            "unsupported_format",
        )
        test.assertEqual(error["details"]["format"], suffix)
    deep = test.inputs / "deep.png"
    write_fixture(deep, depth=16)
    request = {"level_id": level, "name": "T", "page_index": 0, "color": RED, "path": str(deep)}
    error = test.handler_failure(
        "palette.texture_style.create",
        test.write_params(document, request | {"params": []}),
        "unsupported_precision",
    )
    test.assertEqual(error["details"]["bit_depth"], 16)
    reserved = {"index": 7, "native_name": "Load From File", "value": "x.png"}
    error = test.handler_failure(
        "palette.texture_style.create",
        test.write_params(document, request | {"path": str(good), "params": [reserved]}),
        "invalid_params",
    )
    test.assertEqual(error["details"]["reason"], "file_param_reserved")
    outside = request | {"path": str(test.directory / "elsewhere.png"), "params": []}
    test.handler_failure(
        "palette.texture_style.create", test.write_params(document, outside), "path_denied"
    )


@acceptance_case
def palette_style_color_follows_the_main_color_of_the_style(test: NativeAcceptance) -> None:
    """`color` is a style's main color: palette.inspect reports it for a texture too, whose main
    color is the average of its file, while palette.create_style, .update_style, .rename_style
    and .clone_style, whose results require it, only handle solid, gradient and procedural
    styles and refuse the texture (M40)."""
    texture = test.inputs / "textured-main-color.png"
    write_fixture(texture)
    document, level, textured = _textured_square(test, "Textured main color", texture)
    test.assertIn("color", _inspect_all(test, document, level)[textured])
    solid = test.mutate("palette.create_style", document, level_id=level, name="Solid", color=RED)
    sky = test.mutate(
        "palette.create_style",
        document,
        level_id=level,
        name="Sky",
        color=RED,
        kind="linear_gradient",
    )
    test.assertEqual(solid["color"], RED)
    test.assertIn("color", sky)
    green = {"r": 1, "g": 2, "b": 3, "a": 255}
    updated = test.mutate(
        "palette.update_style", document, level_id=level, style_id=solid["style_id"], color=green
    )
    test.assertEqual(updated["color"], green)
    for style in (solid["style_id"], sky["style_id"]):
        target = {"level_id": level, "style_id": style}
        renamed = test.mutate("palette.rename_style", document, **target, name=f"Named {style}")
        copied = test.mutate(
            "palette.clone_style", document, **target, name=f"Copy {style}", page_index=0
        )
        for result in (renamed, copied):
            test.assertIn("color", result)
            test.assertIn("color", _inspect_all(test, document, level)[result["style_id"]])
    target = {"level_id": level, "style_id": textured}
    for method, extra in (
        ("palette.update_style", {"color": RED}),
        ("palette.rename_style", {"name": "Renamed texture"}),
        ("palette.clone_style", {"name": "Copied texture", "page_index": 0}),
    ):
        test.handler_failure(
            method, test.write_params(document, {**target, **extra}), "unsupported_style"
        )


@acceptance_case
def texture_document_owned(test: NativeAcceptance) -> None:
    """A texture is a PNG the document owns, pinned by hash, packaged and reopened (P-ST-5)."""
    first, second = test.inputs / "first.png", test.inputs / "second.png"
    write_fixture(first)
    write_fixture(second, size=48)
    document, level, style = _textured_square(test, "Texture A", first)
    info = _inspect_all(test, document, level)[style]
    digest = hashlib.sha256(first.read_bytes()).hexdigest()
    test.assertEqual(
        info["texture"], {"file_sha256": f"sha256:{digest}", "width": 32, "height": 32}
    )
    coded = f"$scenefolder/assets/textures/{digest}.png"
    test.assertEqual(info["params"][7]["value"], coded)
    test.assertEqual(info["kind"], "texture")
    _texture_refusals(test, document, level, first)
    scratch = test.create("Raster palette")
    shapes = test.mutate("level.create", scratch, name="Paint", format="toonzRaster")["level_id"]
    request = {"level_id": shapes, "name": "T", "page_index": 0, "color": RED, "params": []}
    error = test.handler_failure(
        "palette.texture_style.create",
        test.write_params(scratch, request | {"path": str(first)}),
        "unsupported_style",
    )
    test.assertEqual(error["details"]["reason"], "palette_kind")
    before = _worker_pixels(test, document, 128, 128)
    test.assertGreater(len({pixel for pixel in before if pixel[3]}), 20, "no texture was drawn")
    other, _other_level, _style = _textured_square(test, "Texture B", second)
    elsewhere = _worker_pixels(test, other, 128, 128)
    test.assertNotEqual(before, elsewhere)
    test.assertEqual(_worker_pixels(test, document, 128, 128), before)
    saved = test.mutate("scene.save_copy", document, directory=str(test.workspace / "texture"))
    package = Path(saved["package_directory"])
    manifest = json.loads((package / "manifest.json").read_text(encoding="utf-8"))
    files = {entry["path"]: entry["sha256"] for entry in manifest["files"]}
    texture_file = f"assets/textures/{digest}.png"
    test.assertEqual(files[texture_file], digest)
    test.assertEqual((package / texture_file).read_bytes(), first.read_bytes())
    opened = test.mutate("scene.open", None, path=str(package))
    summary = test.success("scene.summary", {"document_id": opened["document_id"]})
    reopened_level = summary["levels"][0]["level_id"]
    reopened = _inspect_all(test, opened["document_id"], reopened_level)[style]
    test.assertEqual(reopened["texture"], info["texture"])
    test.assertEqual(_worker_pixels(test, opened["document_id"], 128, 128), before)
    (package / texture_file).write_bytes(b"changed")
    test.failure("scene.open", test.write_params(None, {"path": str(package)}))


@acceptance_case(worker_only="the batch renderer reads the package the worker saved on disk")
def texture_styles_render_like_tcomposer(test: NativeAcceptance) -> None:
    """A texture style renders identically in the worker and in tcomposer."""
    tcomposer = find_tcomposer(test.native_executable.parent)
    if tcomposer is None:
        test.skipTest("no tcomposer next to the application: build the tcomposer target")
        return
    from mcp_corpus_build import to_project

    texture = test.inputs / "tcomposer.png"
    write_fixture(texture)
    document, _level, _style = _textured_square(test, "Texture C", texture)
    pixels = _worker_pixels(test, document, 128, 128)
    saved = test.mutate("scene.save_copy", document, directory=str(test.workspace / "texture"))
    package = Path(saved["package_directory"])
    project = test.directory / "batch"
    to_project(package, project, "texture")
    shutil.copytree(
        package / "assets" / "textures", project / "texture" / "scenes" / "assets" / "textures"
    )
    frames = test.directory / "frames"
    frames.mkdir()
    rendered = render_with_tcomposer(
        tcomposer,
        project / "texture" / "scenes" / "shot.tnz",
        frames,
        range(0, 1),
        stuff=test.directory / "stuff",
    )
    _width, _height, batch = decode_file(rendered[0])
    test.assertEqual(pixels, batch)
