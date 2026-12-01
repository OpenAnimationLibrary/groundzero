"""Qualify native text creation, replay, refusal purity, and editable PLI output."""

from __future__ import annotations

import base64
import hashlib
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_png import Pixel, decode_png

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DRAWING = {"number": 1, "suffix": ""}
TEST_FONT = "GroundZero Test Sans"


def _font(case: NativeAcceptance) -> dict[str, Any]:
    """The bundled test font, so the glyphs are the same on every host."""
    page = case.success("text.fonts", {"family_prefix": TEST_FONT, "offset": 0, "limit": 64})
    for item in page["families"]:
        if item["family"] == TEST_FONT and "Regular" in item["styles"]:
            return {"family": TEST_FONT, "style": "Regular", "size_points": 32}
    case.fail(f"Native text fixture needs {TEST_FONT}: run ci-scripts/install_test_font.py")
    raise AssertionError("unreachable")


def _marks_font(case: NativeAcceptance) -> dict[str, Any]:
    """A font of the host that has combining marks and the zero width joiner.

    The bundled font holds printable ASCII only, so a cluster with a mark in it falls back to
    another face and is refused. Arial and Helvetica ship with macOS, Arial with Windows, and
    DejaVu Sans or Liberation Sans come with the Linux runners' fonts.
    """
    for family in ("Arial", "Helvetica", "DejaVu Sans", "Liberation Sans"):
        page = case.success("text.fonts", {"family_prefix": family, "offset": 0, "limit": 64})
        for item in page["families"]:
            if item["family"] != family:
                continue
            for style in ("Regular", "Book"):
                if style in item["styles"]:
                    return {"family": family, "style": style, "size_points": 32}
    case.fail(
        "The grapheme cases need an installed Arial, Helvetica, DejaVu Sans or Liberation Sans"
    )
    raise AssertionError("unreachable")


def _fixture(case: NativeAcceptance) -> tuple[str, dict[str, Any]]:
    document = case.mutate(
        "scene.create",
        None,
        name="Editable native text",
        width_px=64,
        height_px=64,
        width_in=1.2,
        height_in=1.2,
        frame_rate=24,
    )["document_id"]
    level = case.mutate("level.create", document, name="Text outlines", format="vector")
    return document, {
        "level_id": level["level_id"],
        "drawing_id": DRAWING,
        "text": "OB",
        "font": _font(case),
        "baseline": {"x": 0, "y": 0},
        "style_id": 1,
    }


def _geometry(case: NativeAcceptance, document: str, level: str) -> dict[str, Any]:
    return case.success(
        "vector.inspect",
        {"document_id": document, "level_id": level, "drawing_id": DRAWING, "limit": 128},
    )


def _pixels(case: NativeAcceptance, document: str) -> list[Pixel]:
    job = case.mutate("render.preview", document, frame=0, width=256, height=256)
    state = case.wait_job(job["job_id"])
    case.assertEqual(state["status"], "completed", state)
    case.assertIs(state["writers_closed"], True)
    artifact = case.success("job.result", {"job_id": job["job_id"]})["artifacts"][0]
    result = case.success("artifact.read", {"artifact_id": artifact["artifact_id"]})
    data = base64.b64decode(result["image"]["data"], validate=True)
    case.assertEqual(hashlib.sha256(data).hexdigest(), artifact["sha256"])
    width, height, pixels = decode_png(data)
    case.assertEqual((width, height), (256, 256))
    return pixels


def _reopen(case: NativeAcceptance, document: str) -> tuple[str, str]:
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "text-package"))
    case.mutate("scene.discard", document)
    opened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    summary = case.success("scene.summary", {"document_id": opened})
    case.assertEqual(len(summary["levels"]), 1)
    case.assertEqual(summary["levels"][0]["drawings"], [DRAWING])
    return opened, summary["levels"][0]["level_id"]


def _outer_contour(geometry: dict[str, Any]) -> int:
    """The index of the stroke with the largest bounding box: a glyph's outer contour.

    The outer contour bounds the glyph's paint, so deleting it loses painted area. Which index it
    has depends on the order the font lists its contours, so it is read from the geometry.
    """

    def area(stroke: dict[str, Any]) -> float:
        xs = [point["x"] for point in stroke["points"]]
        ys = [point["y"] for point in stroke["points"]]
        return (max(xs) - min(xs)) * (max(ys) - min(ys))

    return max(geometry["strokes"], key=area)["index"]


def _close(case: NativeAcceptance) -> None:
    case.worker.close()
    case.assertEqual(case.worker.process.returncode, 0, case.worker.log_path.read_text())


@acceptance_case
def text_outline_round_trip_and_edit(case: NativeAcceptance) -> None:
    """Create and replay actual text, save/reopen PLI, then edit its native geometry.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, target = _fixture(case)
    params = case.write_params(document, target)
    result = case.success("vector.text.create", params)
    case.revisions[document] = result["revision"]
    case.assertEqual(result["geometry_revision"], result["revision"])
    case.assertEqual(result["source_recipe"], {"text": target["text"], "font": target["font"]})
    case.assertIs(result["semantic_text_persisted"], False)
    case.assertEqual(result["editable_as"], "native_vector_strokes")
    case.assertEqual(case.success("vector.text.create", params), result)
    before = _geometry(case, document, target["level_id"])
    case.assertGreater(before["total"], 1)
    case.assertEqual(result["stroke_indices"], list(range(before["total"])))
    case.assertEqual(result["group_index"], 0)
    summary = case.success("scene.summary", {"document_id": document})
    case.assertEqual(summary["columns"], [])
    column = case.mutate("column.create", document, name="Text exposure")
    case.mutate(
        "column.expose",
        document,
        level_id=target["level_id"],
        drawing_id=DRAWING,
        column_id=column["column_id"],
        start_frame=0,
        length=1,
    )
    pixels = _pixels(case, document)
    case.assertTrue(any(pixel[3] for pixel in pixels), "Text rendered no visible pixels")
    opened, level = _reopen(case, document)
    after = _geometry(case, opened, level)
    case.assertEqual(after["total"], before["total"])
    for prior, current in zip(before["strokes"], after["strokes"], strict=True):
        for key in ("index", "style_id", "closed"):
            case.assertEqual(prior[key], current[key])
        case.assertEqual(len(prior["points"]), len(current["points"]))
    case.assertEqual(_pixels(case, opened), pixels)
    remove = {
        "level_id": level,
        "drawing_id": DRAWING,
        "coordinate_space": "drawing_native",
        "sharing": "all_exposures",
        "edits": [{"action": "delete", "index": _outer_contour(after)}],
    }
    refused = case.failure("vector.edit", case.write_params(opened, remove))
    case.assertEqual(refused["code"], "losses_not_accepted")
    case.assertIn("painted_region_lost", refused["details"]["missing"])
    case.mutate(
        "vector.edit",
        opened,
        **remove,
        plan_digest=refused["details"]["plan_digest"],
        accept_losses=refused["details"]["plan"]["unrequested"],
    )
    case.assertEqual(_geometry(case, opened, level)["total"], before["total"] - 1)
    case.assertNotEqual(_pixels(case, opened), pixels)
    _close(case)


def _reject(case: NativeAcceptance, document: str, target: dict[str, Any], expected: str) -> None:
    before = case.success("scene.summary", {"document_id": document})
    palette = case.success(
        "palette.inspect", {"document_id": document, "level_id": target["level_id"]}
    )
    error = case.failure("vector.text.create", case.write_params(document, target))
    case.assertEqual(error["code"], expected, error)
    case.assertEqual(case.success("scene.summary", {"document_id": document}), before)
    case.assertEqual(
        case.success("palette.inspect", {"document_id": document, "level_id": target["level_id"]}),
        palette,
    )


@acceptance_case
def text_rejections_preserve_drawing(case: NativeAcceptance) -> None:
    """Reject invalid content and stale/reused writes without publishing partial art.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, target = _fixture(case)
    for text, code in ((" \t\n", "unsupported_outline"), ("\n" * 32, "resource_limit")):
        _reject(case, document, {**target, "text": text}, code)
    _reject(case, document, {**target, "text": "\r"}, "invalid_params")
    _reject(case, document, {**target, "text": "\U0010ffff"}, "missing_glyph")
    font = {**target["font"], "family": "MCP must refuse absent font"}
    _reject(case, document, {**target, "font": font}, "font_not_found")
    _reject(case, document, {**target, "style_id": 4095}, "invalid_params")
    _reject(case, document, {**target, "baseline": {"x": 32768, "y": 0}}, "resource_limit")
    params = case.write_params(document, target)
    result = case.success("vector.text.create", params)
    case.revisions[document] = result["revision"]
    before = _geometry(case, document, target["level_id"])
    _reject(case, document, target, "already_exists")
    stale = {**params, "operation_id": "fresh-stale-text"}
    case.assertEqual(case.failure("vector.text.create", stale)["code"], "revision_conflict")
    case.assertEqual(
        case.failure("vector.text.create", {**params, "text": "AB"})["code"], "operation_conflict"
    )
    case.assertEqual(_geometry(case, document, target["level_id"]), before)
    case.assertEqual(case.success("vector.text.create", params), result)
    _close(case)


def _write(
    case: NativeAcceptance, document: str, target: dict[str, Any], **extra: Any
) -> dict[str, Any]:
    return case.mutate("vector.text.create", document, **{**target, **extra})


def _refused(
    case: NativeAcceptance, document: str, target: dict[str, Any], code: str, **extra: Any
) -> dict[str, Any]:
    params = case.write_params(document, {**target, **extra})
    error = case.failure("vector.text.create", params)
    case.assertEqual(error["code"], code, error)
    return error


def _span(width_of: dict[str, Any]) -> tuple[float, float]:
    box = width_of["bounds"]
    return box["x1"] - box["x0"], box["y1"] - box["y0"]


def _next_drawing(target: dict[str, Any], number: int) -> dict[str, Any]:
    return {**target, "drawing_id": {"number": number, "suffix": ""}}


@acceptance_case
def markdown_on_application_layout(case: NativeAcceptance) -> None:
    """Markdown uses the application's layout in the selected family; code and images refuse.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, target = _fixture(case)
    source = "# Title\n\nSome **bold** and *italic* words\n\n- one\n- two"
    result = _write(case, document, target, format="markdown", text=source)
    elements = {row["element"]: row["count"] for row in result["markdown_elements"]}
    case.assertEqual(elements["list_item"], 2)
    for name in ("heading", "strong", "emphasis", "list"):
        case.assertGreaterEqual(elements[name], 1, name)
    case.assertEqual({run["family"] for run in result["font_runs"]}, {target["font"]["family"]})
    plain = _write(case, document, _next_drawing(target, 2), text="OB")
    case.assertEqual((plain["format"], plain["markdown_elements"]), ("plain", []))
    third = _next_drawing(target, 3)
    error = _refused(case, document, third, "invalid_params", preserve_line_breaks=True)
    case.assertIn("Markdown", error["message"])
    for number, text in ((3, "a `code` span"), (4, "```\ncode\n```")):
        error = _refused(
            case,
            document,
            _next_drawing(target, number),
            "font_fallback",
            format="markdown",
            text=text,
        )
        case.assertEqual(error["details"].get("reason"), "code_font", (text, error))
    image = "![alt](missing.png)\n\ntext"
    error = _refused(
        case,
        document,
        _next_drawing(target, 5),
        "unsupported_outline",
        format="markdown",
        text=image,
    )
    case.assertEqual(error["details"]["reason"], "markdown_image")
    flowed = _write(
        case,
        document,
        _next_drawing(target, 6),
        format="markdown",
        text="one\ntwo",
        preserve_line_breaks=False,
    )
    kept = _write(case, document, _next_drawing(target, 7), format="markdown", text="one\ntwo")
    case.assertGreater(_span(kept)[1], 1.5 * _span(flowed)[1], "line breaks kept")
    _close(case)


@acceptance_case
def y_axis_multiline_grapheme_vertical(case: NativeAcceptance) -> None:
    """The Y conversion is stated; multiline, grapheme and vertical text lay out as the editor's.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, target = _fixture(case)
    baseline = {"x": 10, "y": 20}
    across = _write(case, document, target, text="OB\nBO", baseline=baseline)
    scale = across["native_units_per_qt_pixel"]
    axis = across["y_axis"]
    case.assertEqual((axis["source"], axis["target"]), ("qt_down", "drawing_up"))
    case.assertEqual(axis["matrix"], [scale, 0, 0, -scale, 10, 20])
    case.assertNotIn("vertical_layout", across)
    one = _write(case, document, _next_drawing(target, 2), text="OB", baseline=baseline)
    case.assertGreater(_span(across)[1], 1.5 * _span(one)[1], "two lines")
    down = _write(
        case,
        document,
        _next_drawing(target, 3),
        text="OB\nBO",
        baseline=baseline,
        orientation="vertical",
    )
    case.assertEqual(down["vertical_layout"], "rotated_lines")
    wide, high = _span(across)
    turned = _span(down)
    case.assertAlmostEqual(turned[0], high, delta=0.05 * high)
    case.assertAlmostEqual(turned[1], wide, delta=0.05 * wide)
    marked = {**target, "font": _marks_font(case)}
    for number, text in ((4, "e\u0301"), (5, "a\u200db"), (6, "A\tB")):
        shaped = _write(case, document, _next_drawing(marked, number), text=text)
        case.assertTrue(shaped["stroke_indices"], text)
    flag = _refused_any(case, document, _next_drawing(target, 7), "\U0001f1ef\U0001f1f5")
    case.assertIn(flag, {"missing_glyph", "font_fallback", "unsupported_outline"})
    _close(case)


def _refused_any(case: NativeAcceptance, document: str, target: dict[str, Any], text: str) -> str:
    params = case.write_params(document, {**target, "text": text})
    return case.failure("vector.text.create", params)["code"]


def _proof(first: Any, count: Any, current: str, generated: str, policy: str) -> dict[str, Any]:
    return {
        "first_index": first,
        "count": count,
        "current_content_digest": current,
        "generated_content_digest": generated,
        "modification_policy": policy,
    }


@acceptance_case
def regenerate_owned_result_after_digest_check(case: NativeAcceptance) -> None:
    """A result is regenerated on a new drawing or in an appended group, never unchecked.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, target = _fixture(case)
    made = _write(case, document, target)
    owned = made["owned"]
    case.assertEqual((owned["first_index"], owned["count"]), (None, None))
    case.assertEqual(owned["content_digest"], made["content_digest"])
    proof = _proof(
        None, None, owned["content_digest"], owned["content_digest"], "refuse_if_modified"
    )
    dry = _write(case, document, target, text="BO", replace=proof, dry_run=True)
    case.assertEqual((dry["changed"], dry["dry_run"]), (False, True))
    case.assertEqual(dry["plan"]["unrequested"], [], "owned paint is replaced, not lost")
    again = _write(case, document, target, text="BO", replace=proof)
    case.assertTrue(again["changed"])
    case.assertFalse(again["replaced_modified_content"])
    case.assertNotEqual(again["owned"]["content_digest"], owned["content_digest"])
    stale = _refused(case, document, target, "stale_target", text="OB", replace=proof)
    case.assertEqual(stale["details"]["reason"], "content_changed")
    face = {"x": 60, "y": 0}
    added = _write(case, document, target, text="I", placement="append_group", baseline=face)
    group = added["owned"]
    case.assertEqual(group["count"], 1)
    case.assertEqual(added["plan"]["unrequested"], [])
    before = [row["points"] for row in _geometry(case, document, target["level_id"])["strokes"]]
    mine = _proof(
        group["first_index"],
        1,
        group["content_digest"],
        group["content_digest"],
        "refuse_if_modified",
    )
    swapped = _write(
        case, document, target, text="T", placement="append_group", baseline=face, replace=mine
    )
    case.assertEqual(swapped["owned"]["first_index"], group["first_index"])
    after = _geometry(case, document, target["level_id"])["strokes"]
    case.assertEqual([row["points"] for row in after[: len(before) - 1]], before[:-1])
    bad = _proof(
        group["first_index"],
        2,
        group["content_digest"],
        group["content_digest"],
        "refuse_if_modified",
    )
    error = _refused(
        case,
        document,
        target,
        "unsupported_target",
        text="T",
        placement="append_group",
        replace=bad,
    )
    case.assertIn("flat group", error["message"])
    _close(case)


@acceptance_case
def modified_result_needs_explicit_replacement(case: NativeAcceptance) -> None:
    """Regeneration after the artist changed the result is refused unless it says so.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, target = _fixture(case)
    made = _write(case, document, target)
    generated = made["owned"]["content_digest"]
    case.mutate(
        "vector.transform",
        document,
        level_id=target["level_id"],
        drawing_id=DRAWING,
        coordinate_space="drawing_native",
        sharing="all_exposures",
        thickness_mode="preserve",
        matrix={"a11": 1, "a12": 0, "a13": 2, "a21": 0, "a22": 1, "a23": 0},
    )
    current = case.success(
        "drawing.inspect",
        {"document_id": document, "level_id": target["level_id"], "drawing_id": DRAWING},
    )["content_digest"]
    case.assertNotEqual(current, generated)
    refuse = _proof(None, None, current, generated, "refuse_if_modified")
    error = _refused(case, document, target, "unsupported_target", text="BO", replace=refuse)
    case.assertEqual(error["details"]["reason"], "modified_since_generated")
    case.assertEqual(
        _geometry(case, document, target["level_id"])["total"], made["stroke_indices"][-1] + 1
    )
    force = _proof(None, None, current, generated, "replace_modified")
    forced = _write(case, document, target, text="BO", replace=force)
    case.assertTrue(forced["replaced_modified_content"])
    _close(case)


@acceptance_case
def missing_font_is_named_in_the_refusal(case: NativeAcceptance) -> None:
    """A font family or style that is not installed is named in the refusal (journey defect M58).

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, target = _fixture(case)
    family = {**target["font"], "family": "MCP absent family"}
    error = _refused(case, document, target, "font_not_found", font=family)
    case.assertEqual(error["details"], {"family": "MCP absent family", "style": family["style"]})
    style = {**target["font"], "style": "MCP absent style"}
    error = _refused(case, document, target, "font_not_found", font=style)
    case.assertEqual(
        error["details"], {"family": target["font"]["family"], "style": "MCP absent style"}
    )
    _close(case)


@acceptance_case
def full_colour_text_reported_separately(case: NativeAcceptance) -> None:
    """text.fonts states what text creation offers; full-colour text is not Type-tool parity.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    page = case.success("text.fonts", {"family_prefix": "", "offset": 0, "limit": 1})
    offered = page["capabilities"]
    case.assertIn("markdown", offered["formats"])
    case.assertEqual(offered["markdown_dialect"], "github_no_html")
    case.assertEqual(offered["orientations"], ["horizontal", "vertical"])
    case.assertEqual(offered["vertical_layout"], "rotated_lines")
    case.assertIs(offered["type_tool_parity"], False)
    case.assertEqual(
        offered["targets"],
        {
            "vector": "outlines",
            "toonz_raster": "not_offered",
            "full_colour": "separate_raster_composite_capability_not_offered",
        },
    )
    _close(case)
