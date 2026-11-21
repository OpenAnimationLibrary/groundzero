"""Hook tracking (rigging R5) and the in-worker offscreen GL check its vector frames need."""

from __future__ import annotations

import sys
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_runtime_cases import _environment, _use_worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

SIZE = 64
DPI = 64.0
BLOCK = 8
STEP = (3, 2)
CORNER = (20, 24)
TRACKING = {"threshold": 0.2, "sensitivity": 10}
PRECISION = {"coordinate_policy": "native_roundtrip", "max_coordinate_error_inch": 1e-4}
Point = tuple[float, float]


def _offscreen_gl(case: NativeAcceptance, *probes: str) -> dict[str, Any]:
    params = {"probes": list(probes)} if probes else {}
    return case.success("runtime.inspect", params)["graphics"]["offscreen_gl"]


@acceptance_case
def offscreen_gl_is_checked_inside_the_worker(case: NativeAcceptance) -> None:
    """Report P10's in-worker TOfflineGL check: not run, then qualified, cached.

    Under Qt's offscreen platform on macOS, which has no OpenGL, it is unavailable.
    """
    case.assertEqual(
        _offscreen_gl(case), {"status": "not_run", "reason": "probe_not_run", "elapsed_ms": 0}
    )
    checked = _offscreen_gl(case, "graphics")
    case.assertEqual((checked["status"], checked["reason"]), ("qualified", None), checked)
    case.assertEqual(_offscreen_gl(case), checked)
    if sys.platform != "darwin":
        return
    with _environment(QT_QPA_PLATFORM="offscreen"):
        _use_worker(case, "offscreen")
        unavailable = _offscreen_gl(case, "graphics")
    case.assertEqual(
        (unavailable["status"], unavailable["reason"]), ("unavailable", "no_context"), unavailable
    )


def _drawing(number: int, suffix: str = "") -> dict[str, Any]:
    return {"number": number, "suffix": suffix}


def _scene(case: NativeAcceptance, name: str) -> str:
    return case.mutate(
        "scene.create",
        None,
        name=name,
        width_px=SIZE,
        height_px=SIZE,
        width_in=SIZE / DPI,
        height_in=SIZE / DPI,
        frame_rate=24,
    )["document_id"]


def _block_pixels() -> list[dict[str, int]]:
    """A textured 8 by 8 block, so each offset matches only once."""
    return [
        {"r": 40 + 25 * x, "g": 230 - 25 * y, "b": (x * y * 37) % 256, "a": 255}
        for y in range(BLOCK)
        for x in range(BLOCK)
    ]


def _patch(case: NativeAcceptance, document: str, target: dict[str, Any], corner: Point) -> None:
    case.mutate(
        "raster.patch",
        document,
        **target,
        coordinate_space="raster_pixels_lower_left",
        x=int(corner[0]),
        y=int(corner[1]),
        width=BLOCK,
        height=BLOCK,
        sharing="all_exposures",
        pixels=_block_pixels(),
    )


def _raster_level(case: NativeAcceptance, document: str, corners: dict[int, Point | None]) -> str:
    """An RGBA8 level whose drawing n has the block at corners[n] (None: blank)."""
    level = case.mutate("level.create", document, name="Tracked", format="rgba8")["level_id"]
    for number, corner in corners.items():
        target = {"level_id": level, "drawing_id": _drawing(number)}
        case.mutate(
            "drawing.create", document, **target, format="rgba8", width=SIZE, height=SIZE, dpi=DPI
        )
        if corner is not None:
            _patch(case, document, target, corner)
    return level


def _expose(
    case: NativeAcceptance, document: str, level: str, drawings: list[dict[str, Any]]
) -> str:
    column = case.mutate("column.create", document, name="Tracked")["column_id"]
    for row, drawing in enumerate(drawings):
        case.mutate(
            "column.expose",
            document,
            column_id=column,
            level_id=level,
            drawing_id=drawing,
            start_frame=row,
            length=1,
            overwrite=True,
        )
    return column


def _column(case: NativeAcceptance, document: str, level: str, numbers: list[int]) -> str:
    return _expose(case, document, level, [_drawing(number) for number in numbers])


def _center_inch(corner: Point) -> Point:
    """The block's centre as a raster hook position: inches from the drawing's centre."""
    return ((corner[0] + BLOCK / 2 - SIZE / 2) / DPI, (corner[1] + BLOCK / 2 - SIZE / 2) / DPI)


def _hook(case: NativeAcceptance, document: str, level: str, number: int, at: Point) -> None:
    case.mutate(
        "hook.set",
        document,
        level_id=level,
        hook_number=number,
        unit="inch",
        positions=[{"drawing_id": _drawing(1), "a": {"x": at[0], "y": at[1]}}],
        **PRECISION,
    )


def _regions(
    case: NativeAcceptance, document: str, level: str, hooks: list[int], side: float = 0.25
) -> dict[str, Any]:
    regions = [{"hook_number": hook, "width_inch": side, "height_inch": side} for hook in hooks]
    return case.mutate("tracker.regions.set", document, level_id=level, regions=regions)


def _inspect(case: NativeAcceptance, document: str, level: str) -> dict[str, Any]:
    return case.success(
        "hook.inspect",
        {"document_id": document, "expected_revision": case.revisions[document], "level_id": level},
    )


def _moving(drawings: int) -> dict[int, Point | None]:
    return {
        number: (CORNER[0] + STEP[0] * (number - 1), CORNER[1] + STEP[1] * (number - 1))
        for number in range(1, drawings + 1)
    }


def _fixture(
    case: NativeAcceptance, name: str, corners: dict[int, Point | None]
) -> tuple[str, str, str]:
    document = _scene(case, name)
    level = _raster_level(case, document, corners)
    column = _column(case, document, level, sorted(corners))
    _hook(case, document, level, 1, _center_inch(CORNER))
    _regions(case, document, level, [1])
    return document, level, column


def _analyze(
    case: NativeAcceptance, document: str, level: str, column: str, end: int
) -> dict[str, Any]:
    params = {"level_id": level, "column_id": column, "start_row": 0, "end_row": end}
    return case.mutate("tracker.analyze", document, **params, **TRACKING)


def _refused(
    case: NativeAcceptance, method: str, document: str, code: str, **params: Any
) -> dict[str, Any]:
    revision = case.revisions[document]
    error = case.failure(method, case.write_params(document, params))
    case.assertEqual(error["code"], code, error)
    listed = case.success("automation.list_documents", {})["documents"]
    current = next(item["revision"] for item in listed if item["document_id"] == document)
    case.assertEqual(current, revision, "a refusal changed the document")
    return error


def _results(case: NativeAcceptance, job: str) -> tuple[dict[str, Any], list[dict[str, Any]]]:
    first = case.success("job.result", {"job_id": job, "limit": 256})
    rows = list(first["rows"])
    offset = first["next_offset"]
    while offset is not None:
        page = case.success("job.result", {"job_id": job, "offset": offset, "limit": 256})
        rows += page["rows"]
        offset = page["next_offset"]
    return first, rows


def _apply(
    case: NativeAcceptance, document: str, ended: dict[str, Any], rows: list[int]
) -> dict[str, Any]:
    return case.mutate(
        "tracker.apply",
        document,
        job_id=ended["job_id"],
        source_digest=ended["tracking"]["source_digest"],
        selections=[{"hook_number": 1, "rows": rows}],
    )


def _hooks_by_number(case: NativeAcceptance, document: str, level: str) -> dict[int, Any]:
    return {hook["hook_number"]: hook for hook in _inspect(case, document, level)["hooks"]}


@acceptance_case
def regions_set_dense_and_inspect(case: NativeAcceptance) -> None:
    """Regions replace the whole list with dense ids, read back, survive reopen and clear."""
    document = _scene(case, "Regions")
    level = _raster_level(case, document, {1: CORNER, 2: CORNER})
    for hook in (1, 2, 3):
        _hook(case, document, level, hook, _center_inch(CORNER))
    regions = _regions(case, document, level, [3, 1])
    case.assertEqual(
        [(r["hook_number"], r["tracker_object_id"]) for r in regions["regions"]], [(3, 0), (1, 1)]
    )
    case.assertEqual(regions["undo"], "none")
    revision = case.revisions[document]
    _regions(case, document, level, [3, 1])
    case.assertEqual(case.revisions[document], revision)
    hooks = _hooks_by_number(case, document, level)
    case.assertEqual(
        hooks[3]["region"], {"tracker_object_id": 0, "width_inch": 0.25, "height_inch": 0.25}
    )
    case.assertIsNone(hooks[2]["region"])
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "regions"))
    other = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    reopened = case.success("scene.summary", {"document_id": other})["levels"][0]["level_id"]
    again = _hooks_by_number(case, other, reopened)
    case.assertEqual(
        (again[3]["region"], again[1]["region"]), (hooks[3]["region"], hooks[1]["region"])
    )
    missing = [{"hook_number": 9, "width_inch": 0.25, "height_inch": 0.25}]
    _refused(case, "tracker.regions.set", document, "not_found", level_id=level, regions=missing)
    wide = [{"hook_number": 1, "width_inch": 5, "height_inch": 0.25}]
    case.schema_failure(
        "tracker.regions.set", case.write_params(document, {"level_id": level, "regions": wide})
    )
    cleared = case.mutate("tracker.regions.set", document, level_id=level, regions=[])
    case.assertEqual(cleared["regions"], [])
    case.assertTrue(all(h["region"] is None for h in _inspect(case, document, level)["hooks"]))


@acceptance_case
def analyze_known_translation_then_apply_selected(case: NativeAcceptance) -> None:
    """Track a block moving by a known step per drawing, then apply two selected rows."""
    document, level, column = _fixture(case, "Translation", _moving(6))
    job = _analyze(case, document, level, column, 5)
    case.assertEqual((job["kind"], job["lane"]), ("tracker_analysis", "analysis"))
    ended = case.wait_job(job["job_id"])
    case.assertEqual(ended["status"], "completed", ended)
    tracking = ended["tracking"]
    case.assertEqual((tracking["last_row"], tracking["frames_done"]), (5, 6))
    case.assertEqual(tracking["downsample_scale"], 1)
    result, rows = _results(case, job["job_id"])
    case.assertEqual((result["status"], len(rows)), ("completed", 5))
    for row in rows:
        moved = row["row"]
        expected = _center_inch((CORNER[0] + STEP[0] * moved, CORNER[1] + STEP[1] * moved))
        case.assertEqual((row["hook_number"], row["state"]), (1, "tracked"), row)
        case.assertAlmostEqual(row["position"]["x"], expected[0], delta=1.5 / DPI, msg=row)
        case.assertAlmostEqual(row["position"]["y"], expected[1], delta=1.5 / DPI, msg=row)
    applied = _apply(case, document, ended, [2, 4])
    keys = {key["drawing_id"]["number"]: key for key in applied["hooks"][0]["keys"]}
    case.assertEqual(sorted(keys), [3, 5])
    by_row = {row["row"]: row for row in rows}
    for row, number in ((2, 3), (4, 5)):
        case.assertAlmostEqual(keys[number]["a"]["x"], by_row[row]["position"]["x"], places=4)
        case.assertAlmostEqual(keys[number]["a"]["y"], by_row[row]["position"]["y"], places=4)
        case.assertEqual(keys[number]["a"], keys[number]["b"])
    inspected = _inspect(case, document, level)["hooks"][0]
    case.assertEqual(sorted(key["drawing_id"]["number"] for key in inspected["keys"]), [1, 3, 5])
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "applied"))
    other = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    reopened = case.success("scene.summary", {"document_id": other})["levels"][0]["level_id"]
    case.assertEqual(_inspect(case, other, reopened)["hooks"][0]["keys"], inspected["keys"])


@acceptance_case
def refusals_before_the_job(case: NativeAcceptance) -> None:
    """Missing regions, an empty range, a region outside the image and bad values start nothing."""
    document = _scene(case, "Refusals")
    level = _raster_level(case, document, _moving(3))
    column = _column(case, document, level, [1, 2, 3])
    params = {"level_id": level, "column_id": column, "start_row": 0, "end_row": 2, **TRACKING}
    error = _refused(case, "tracker.analyze", document, "unsupported_target", **params)
    case.assertEqual(error["details"]["reason"], "no_regions")
    _hook(case, document, level, 1, (0.45, 0.45))
    _regions(case, document, level, [1])
    error = _refused(case, "tracker.analyze", document, "unsupported_target", **params)
    case.assertEqual(error["details"], {"reason": "region_outside_image", "hook_number": 1})
    _hook(case, document, level, 1, _center_inch(CORNER))
    error = _refused(
        case, "tracker.analyze", document, "invalid_params", **{**params, "end_row": 0}
    )
    case.assertEqual(error["details"]["reason"], "empty_range")
    error = _refused(
        case, "tracker.analyze", document, "unsupported_target", **{**params, "end_row": 3}
    )
    case.assertEqual(error["details"], {"reason": "row_not_this_level", "row": 3})
    case.schema_failure("tracker.analyze", case.write_params(document, {**params, "threshold": 2}))
    too_many = [{"hook_number": hook, "width_inch": 0.1, "height_inch": 0.1} for hook in range(31)]
    case.schema_failure(
        "tracker.regions.set", case.write_params(document, {"level_id": level, "regions": too_many})
    )
    case.assertEqual(case.success("job.list", {"kind": "tracker_analysis"})["total"], 0)


def _suffixed_column(case: NativeAcceptance, document: str, level: str) -> str:
    target = {"level_id": level, "drawing_id": _drawing(2)}
    case.mutate("drawing.clone", document, **target, destination_drawing_id=_drawing(2, "a"))
    return _expose(case, document, level, [_drawing(1), _drawing(2, "a"), _drawing(3)])


@acceptance_case
def sparse_suffixed_held_refused_and_stale_digest(case: NativeAcceptance) -> None:
    """Held, sparse and suffixed rows are refused; a changed drawing makes apply stale."""
    document = _scene(case, "Sequences")
    level = _raster_level(case, document, {**_moving(4), 6: CORNER})
    _hook(case, document, level, 1, _center_inch(CORNER))
    _regions(case, document, level, [1])
    common = {"level_id": level, "start_row": 0, "end_row": 2, **TRACKING}
    for numbers, reason, row in (([1, 1, 2], "held", 1), ([1, 2, 6], "sparse", 2)):
        column = _column(case, document, level, numbers)
        error = _refused(
            case, "tracker.analyze", document, "unsupported_drawing_id", column_id=column, **common
        )
        case.assertEqual(error["details"], {"reason": reason, "row": row})
    column = _suffixed_column(case, document, level)
    error = _refused(
        case, "tracker.analyze", document, "unsupported_drawing_id", column_id=column, **common
    )
    case.assertEqual(error["details"], {"reason": "suffixed", "row": 1})
    column = _column(case, document, level, [1, 2, 3, 4])
    ended = case.wait_job(_analyze(case, document, level, column, 3)["job_id"])
    _patch(case, document, {"level_id": level, "drawing_id": _drawing(3)}, (40, 4))
    stale = {"job_id": ended["job_id"], "source_digest": ended["tracking"]["source_digest"]}
    error = _refused(
        case,
        "tracker.apply",
        document,
        "stale_target",
        **stale,
        selections=[{"hook_number": 1, "rows": [2]}],
    )
    case.assertEqual(error["details"], {"reason": "source_changed", "rows": [2]})
    error = _refused(
        case,
        "tracker.apply",
        document,
        "stale_target",
        **{**stale, "source_digest": "0" * 64},
        selections=[{"hook_number": 1, "rows": [1]}],
    )
    case.assertEqual(error["details"]["reason"], "source_digest_mismatch")
    applied = _apply(case, document, ended, [1])
    case.assertEqual([key["drawing_id"]["number"] for key in applied["hooks"][0]["keys"]], [2])


@acceptance_case
def lost_target_null_and_apply_refused(case: NativeAcceptance) -> None:
    """A target that leaves the frame is lost with no position, and apply refuses it."""
    document, level, column = _fixture(case, "Lost", {**_moving(3), 4: None})
    ended = case.wait_job(_analyze(case, document, level, column, 3)["job_id"])
    case.assertEqual(ended["status"], "completed", ended)
    _, rows = _results(case, ended["job_id"])
    lost = next(row for row in rows if row["row"] == 3)
    case.assertEqual((lost["state"], lost["position"]), ("lost", None), lost)
    case.assertEqual(ended["tracking"]["proposals"]["lost"], 1)
    revision = case.revisions[document]
    error = _refused(
        case,
        "tracker.apply",
        document,
        "unsupported_target",
        job_id=ended["job_id"],
        source_digest=ended["tracking"]["source_digest"],
        selections=[{"hook_number": 1, "rows": [1, 3]}],
    )
    case.assertEqual(error["details"], {"reason": "lost_target", "hook_number": 1, "row": 3})
    case.assertEqual(case.revisions[document], revision)
    case.assertEqual(len(_inspect(case, document, level)["hooks"][0]["keys"]), 1)


@acceptance_case
def cancel_keeps_partial_results_and_never_writes(case: NativeAcceptance) -> None:
    """A canceled job keeps the frames it tracked and wrote nothing."""
    document, level, column = _fixture(case, "Cancel", _moving(12))
    revision = case.revisions[document]
    job = _analyze(case, document, level, column, 11)
    case.success("job.cancel", case.write_params(None, {"job_id": job["job_id"]}))
    ended = case.wait_job(job["job_id"])
    case.assertIn(ended["status"], {"canceled", "completed"}, ended)
    case.assertEqual(case.revisions[document], revision)
    result, rows = _results(case, job["job_id"])
    case.assertEqual(len(rows), max(ended["tracking"]["frames_done"] - 1, 0))
    if result["status"] == "canceled":
        case.assertEqual(result["reasons"], ["canceled"])
    case.assertEqual(len(_inspect(case, document, level)["hooks"][0]["keys"]), 1)
    error = _refused(
        case,
        "tracker.apply",
        document,
        "invalid_params",
        job_id=job["job_id"],
        source_digest=ended["tracking"]["source_digest"],
        selections=[{"hook_number": 1, "rows": [99]}],
    )
    case.assertEqual(error["details"]["reason"], "no_proposal")


STAGE_INCH = 53.33333


def _vector_square(
    case: NativeAcceptance, document: str, level: str, number: int, center: Point, style: int
) -> None:
    half = 0.1 * STAGE_INCH
    cx, cy = center[0] * STAGE_INCH, center[1] * STAGE_INCH
    corners = [(-1, -1), (0, -1), (1, -1), (1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1)]
    target = {
        "level_id": level,
        "drawing_id": _drawing(number),
        "coordinate_space": "drawing_native",
        "sharing": "all_exposures",
    }
    points = [{"x": cx + dx * half, "y": cy + dy * half, "thickness": 0.5} for dx, dy in corners]
    edit = {"action": "add", "style_id": style, "closed": True, "points": points}
    case.mutate("vector.edit", document, **target, edits=[edit])
    case.mutate("vector.fill", document, **target, x=cx, y=cy, style_id=style)


@acceptance_case
def vector_frames_rasterized_in_the_worker_track(case: NativeAcceptance) -> None:
    """Vector frames are rasterized on the worker's application thread and tracked (TA-8)."""
    document = _scene(case, "Vector tracking")
    level = case.mutate("level.create", document, name="Square", format="vector")["level_id"]
    color = {"r": 200, "g": 60, "b": 30, "a": 255}
    style = case.mutate(
        "palette.create_style", document, level_id=level, name="Marker", color=color
    )["style_id"]
    step = 0.05
    for number in range(1, 5):
        case.mutate(
            "drawing.create", document, level_id=level, drawing_id=_drawing(number), format="vector"
        )
        _vector_square(case, document, level, number, (step * (number - 1), 0.0), style)
    column = _column(case, document, level, [1, 2, 3, 4])
    _hook(case, document, level, 1, (0.0, 0.0))
    _regions(case, document, level, [1], side=0.3)
    ended = case.wait_job(_analyze(case, document, level, column, 3)["job_id"])
    case.assertEqual((ended["status"], ended["tracking"]["source"]), ("completed", "vector"), ended)
    _, rows = _results(case, ended["job_id"])
    for row in rows:
        case.assertEqual(row["state"], "tracked", row)
        case.assertAlmostEqual(row["position"]["x"], step * row["row"], delta=2 / STAGE_INCH)
        case.assertAlmostEqual(row["position"]["y"], 0.0, delta=2 / STAGE_INCH)
