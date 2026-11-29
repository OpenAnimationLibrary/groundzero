"""Qualify palette.style.remap: merge, delete and remap with usage evidence (W5 item 18)."""

from __future__ import annotations

import base64
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_png import decode_png

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DRAWING = {"number": 1, "suffix": ""}
SPACE = {"coordinate_space": "drawing_native", "sharing": "all_exposures"}
CORNERS = [(-1, -1), (0, -1), (1, -1), (1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1)]
GREEN = {"r": 20, "g": 200, "b": 40, "a": 255}
BLUE = {"r": 30, "g": 40, "b": 220, "a": 255}
RED = {"r": 220, "g": 30, "b": 40, "a": 255}


def _square(centre: float, style: int = 1) -> dict[str, Any]:
    points = [{"x": centre + 10 * a, "y": 10 * b, "thickness": 0.6} for a, b in CORNERS]
    return {"action": "add", "style_id": style, "closed": True, "points": points}


def _scene(test: NativeAcceptance) -> tuple[str, str, dict[str, int]]:
    """Two outlined squares painted green and blue, and a third style nothing uses."""
    document = test.mutate(
        "scene.create",
        None,
        name="Remap",
        width_px=128,
        height_px=128,
        width_in=128 / 120,
        height_in=128 / 120,
        frame_rate=24,
    )["document_id"]
    level = test.mutate("level.create", document, name="Ink", format="vector")["level_id"]
    test.mutate("drawing.create", document, level_id=level, drawing_id=DRAWING, format="vector")
    styles = {
        name: test.mutate("palette.create_style", document, level_id=level, name=name, color=color)[
            "style_id"
        ]
        for name, color in (("green", GREEN), ("blue", BLUE), ("spare", RED))
    }
    target = {"level_id": level, "drawing_id": DRAWING, **SPACE}
    test.mutate("vector.edit", document, **target, edits=[_square(-20), _square(20)])
    for centre, name in ((-20, "green"), (20, "blue")):
        test.mutate("vector.fill", document, **target, x=centre, y=0, style_id=styles[name])
    column = test.mutate("column.create", document, name="Squares")["column_id"]
    test.mutate(
        "column.expose",
        document,
        level_id=level,
        drawing_id=DRAWING,
        column_id=column,
        start_frame=0,
        length=1,
    )
    return document, level, styles


def _usage_job(test: NativeAcceptance, document: str, level: str, **more: Any) -> str:
    job = test.mutate(
        "drawing.analysis.submit", document, level_id=level, check="style_usage", **more
    )
    test.assertEqual(test.wait_job(job["job_id"])["status"], "completed")
    return job["job_id"]


def _regions(test: NativeAcceptance, document: str, level: str, style: int) -> int:
    job = _usage_job(test, document, level, style_ids=[style])
    rows = test.success("job.result", {"job_id": job})["rows"]
    return sum(row["regions"] for row in rows if row["row_kind"] == "style_usage")


def _pixels(test: NativeAcceptance, document: str) -> list[tuple[int, int, int, int]]:
    job = test.mutate("render.preview", document, frame=0, width=128, height=128)
    test.assertEqual(test.wait_job(job["job_id"])["status"], "completed")
    artifact = test.success("job.result", {"job_id": job["job_id"]})["artifacts"][0]
    image = test.success("artifact.read", {"artifact_id": artifact["artifact_id"]})["image"]
    return decode_png(base64.b64decode(image["data"]))[2]


def _styles(test: NativeAcceptance, document: str, level: str) -> dict[int, dict[str, Any]]:
    result = test.success(
        "palette.inspect", {"document_id": document, "level_id": level, "limit": 128}
    )
    return {style["style_id"]: style for style in result["styles"]}


@acceptance_case
def merge_with_complete_usage(test: NativeAcceptance) -> None:
    """A merge moves every region of the source to the target, then unpages the source."""
    document, level, styles = _scene(test)
    green, blue = styles["green"], styles["blue"]
    before = _pixels(test, document)
    test.assertIn((20, 200, 40, 255), before)
    job = _usage_job(test, document, level)
    request = {
        "level_id": level,
        "style_ids": [green],
        "to_style_id": blue,
        "remove_sources": True,
        "usage_job_id": job,
    }
    plan = test.mutate("palette.style.remap", document, **request, dry_run=True)
    test.assertEqual(
        (plan["scope"], plan["usage_complete"], plan["external_consumers"]),
        ("whole_level", True, "none_document_owned_copy"),
    )
    test.assertEqual((plan["losses"], plan["removed_style_ids"]), (["removed_style"], [green]))
    test.assertEqual((plan["affected_total"], plan["affected"][0]["regions"]), (1, 1))
    test.assertEqual(_regions(test, document, level, green), 1)
    refused = test.handler_failure(
        "palette.style.remap",
        test.write_params(document, request | {"dry_run": False}),
        "losses_not_accepted",
    )
    test.assertEqual(refused["details"]["missing"], ["removed_style"])
    done = test.mutate(
        "palette.style.remap",
        document,
        **request,
        dry_run=False,
        plan_digest=plan["plan_digest"],
        accept_losses=["removed_style"],
    )
    test.assertTrue(done["changed"])
    test.assertEqual(done["affected"][0]["content_digest"], plan["affected"][0]["content_digest"])
    current = _styles(test, document, level)
    test.assertEqual((current[green]["paged"], current[green]["removed"]), (False, True))
    test.assertEqual(current[green]["kind"], "solid")
    test.assertEqual(len(current), len(_styles(test, document, level)))
    test.assertEqual(_regions(test, document, level, green), 0)
    test.assertEqual(_regions(test, document, level, blue), 2)
    after = _pixels(test, document)
    test.assertNotIn((20, 200, 40, 255), after, "the source color is still rendered")
    test.assertIn((30, 40, 220, 255), after)
    saved = test.mutate("scene.save_copy", document, directory=str(test.workspace / "remapped"))
    opened = test.mutate("scene.open", None, path=saved["package_directory"])
    summary = test.success("scene.summary", {"document_id": opened["document_id"]})
    reopened = _styles(test, opened["document_id"], summary["levels"][0]["level_id"])
    for number, style in current.items():
        for key in ("kind", "params", "colors", "paged", "removed", "name"):
            test.assertEqual(reopened[number][key], style[key], (number, key))
    test.assertEqual(_pixels(test, opened["document_id"]), after)
    again = test.mutate("palette.create_style", document, level_id=level, name="After", color=GREEN)
    test.assertEqual(again["style_id"], len(current))


@acceptance_case
def delete_refuses_used(test: NativeAcceptance) -> None:
    """A style that drawings use cannot be deleted without a target; an unused one can."""
    document, level, styles = _scene(test)
    job = _usage_job(test, document, level)
    request = {"level_id": level, "to_style_id": None, "remove_sources": True, "usage_job_id": job}
    used = test.handler_failure(
        "palette.style.remap",
        test.write_params(document, request | {"style_ids": [styles["green"]], "dry_run": True}),
        "in_use",
    )
    test.assertEqual(used["details"]["affected_total"], 1)
    spare = request | {"style_ids": [styles["spare"]]}
    plan = test.mutate("palette.style.remap", document, **spare, dry_run=True)
    test.assertEqual((plan["affected_total"], plan["losses"]), (0, ["removed_style"]))
    test.mutate(
        "palette.style.remap",
        document,
        **spare,
        dry_run=False,
        plan_digest=plan["plan_digest"],
        accept_losses=["removed_style"],
    )
    test.assertTrue(_styles(test, document, level)[styles["spare"]]["removed"])
    reserved = request | {"dry_run": True, "to_style_id": 2}
    test.handler_failure(
        "palette.style.remap",
        test.write_params(document, reserved | {"style_ids": [1]}),
        "invalid_params",
    )
    for style_id in (0, 4096):
        test.schema_failure(
            "palette.style.remap",
            test.write_params(document, reserved | {"style_ids": [style_id]}),
        )


@acceptance_case
def removed_style_is_not_attachable_to_vector_writes(test: NativeAcceptance) -> None:
    """A style removed by a remap cannot be given to a stroke or a fill (M46).

    The removed style keeps its slot in the palette, so a check that only asks whether the id
    exists would accept it and the level would then be refused at save (`tombstone_in_use`).
    Every vector write that names a style refuses it with `not_paged`, the drawing stays as it
    was, and a paged style is still accepted.
    """
    document, level, styles = _scene(test)
    green, blue = styles["green"], styles["blue"]
    request = {
        "level_id": level,
        "style_ids": [green],
        "to_style_id": blue,
        "remove_sources": True,
        "usage_job_id": _usage_job(test, document, level),
    }
    plan = test.mutate("palette.style.remap", document, **request, dry_run=True)
    test.mutate(
        "palette.style.remap",
        document,
        **request,
        dry_run=False,
        plan_digest=plan["plan_digest"],
        accept_losses=["removed_style"],
    )
    test.assertTrue(_styles(test, document, level)[green]["removed"])
    target = {"level_id": level, "drawing_id": DRAWING, **SPACE}
    attempts = {
        "vector.edit": {**target, "edits": [_square(0, green)]},
        "vector.fill": {**target, "x": 20, "y": 0, "style_id": green},
    }
    for method, arguments in attempts.items():
        params = test.write_params(document, arguments)
        error = test.handler_failure(method, params, "unsupported_style")
        test.assertEqual(error["details"]["reason"], "not_paged", (method, error))
        test.assertEqual(error["details"]["style_id"], green, (method, error))
    apart = [{"x": x, "y": 40, "thickness": 0.6} for x in (-5, 0, 5)]
    stroke = {"action": "add", "style_id": blue, "closed": False, "points": apart}
    added = test.mutate("vector.edit", document, **target, edits=[stroke])
    test.assertTrue(added["changed"], "a paged style was refused")


@acceptance_case
def stale_usage_refused(test: NativeAcceptance) -> None:
    """A usage job of another revision, or not covering the level or the sources, is refused."""
    document, level, styles = _scene(test)
    green, blue = styles["green"], styles["blue"]
    base = {"level_id": level, "style_ids": [green], "to_style_id": blue, "remove_sources": False}

    def refusal(job: str, reason: str) -> None:
        params = test.write_params(document, base | {"usage_job_id": job, "dry_run": True})
        error = test.handler_failure("palette.style.remap", params, "stale_analysis")
        test.assertEqual(error["details"]["reason"], reason, error)

    partial = _usage_job(test, document, level, drawing_ids=[DRAWING])
    refusal(partial, "drawings")
    narrow = _usage_job(test, document, level, style_ids=[blue])
    refusal(narrow, "styles")
    old = _usage_job(test, document, level)
    test.mutate("palette.rename_style", document, level_id=level, style_id=blue, name="Navy")
    refusal(old, "revision")
    unknown = test.write_params(document, base | {"usage_job_id": "no-such-job", "dry_run": True})
    test.handler_failure("palette.style.remap", unknown, "unknown_job")
    fresh = _usage_job(test, document, level)
    plan = test.mutate("palette.style.remap", document, **base, usage_job_id=fresh, dry_run=True)
    test.assertEqual(plan["affected_total"], 1)
    test.mutate("palette.update_style", document, level_id=level, style_id=blue, color=RED)
    refusal(fresh, "revision")


@acceptance_case
def toonz_raster_remap(test: NativeAcceptance) -> None:
    """Toonz raster ink and paint indices move to the target and the source is removed."""
    document = test.create("Raster remap")
    level = test.mutate("level.create", document, name="Paint", format="toonzRaster")["level_id"]
    test.mutate(
        "drawing.create",
        document,
        level_id=level,
        drawing_id=DRAWING,
        format="toonzRaster",
        width=4,
        height=2,
        dpi=120,
    )
    first = test.mutate("palette.create_style", document, level_id=level, name="A", color=GREEN)
    second = test.mutate("palette.create_style", document, level_id=level, name="B", color=BLUE)
    a, b = first["style_id"], second["style_id"]
    pixels = [{"ink": a, "paint": 0, "tone": 0}] * 3 + [{"ink": 0, "paint": a, "tone": 255}] * 5
    test.mutate(
        "raster.patch",
        document,
        level_id=level,
        drawing_id=DRAWING,
        sharing="all_exposures",
        coordinate_space="raster_pixels_lower_left",
        x=0,
        y=0,
        width=4,
        height=2,
        pixels=pixels,
    )
    job = _usage_job(test, document, level)
    request = {
        "level_id": level,
        "style_ids": [a],
        "to_style_id": b,
        "remove_sources": False,
        "usage_job_id": job,
    }
    plan = test.mutate("palette.style.remap", document, **request, dry_run=True)
    row = plan["affected"][0]
    test.assertEqual((row["ink_pixels"], row["paint_pixels"]), (3, 5))
    test.mutate("palette.style.remap", document, **request, dry_run=False)
    read = test.success(
        "raster.read_pixels",
        {
            "document_id": document,
            "level_id": level,
            "drawing_id": DRAWING,
            "coordinate_space": "raster_pixels_lower_left",
            "x": 0,
            "y": 0,
            "width": 4,
            "height": 2,
        },
    )
    test.assertEqual(sorted({pixel["ink"] for pixel in read["pixels"]}), [0, b])
    test.assertEqual(sorted({pixel["paint"] for pixel in read["pixels"]}), [0, b])
    test.assertEqual(sum(pixel["ink"] == b for pixel in read["pixels"]), 3)
