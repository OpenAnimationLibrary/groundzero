"""Exercise conversion jobs: vectorize, rasterize, verification, cancellation and publication."""

from __future__ import annotations

import os
import time
from collections.abc import Generator
from contextlib import contextmanager
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_scan_cleanup_cases import _png
from mcp_scene_access_cases import corpus, open_scene
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

TERMINAL = {"completed", "failed", "canceled", "deadline_exceeded"}
SIZE = 64
DPI = 120
FIRST = {"number": 1, "suffix": ""}
SECOND = {"number": 2, "suffix": "a"}
CENTERLINE = {
    "mode": "centerline",
    "threshold": 8,
    "accuracy": 9,
    "despeckling": 5,
    "max_thickness": 200,
    "thickness_ratio_first": 100,
    "thickness_ratio_last": 100,
    "make_frame": False,
    "paint_fill": False,
    "align_boundary_strokes": False,
}
CAMERA = {"width": SIZE, "height": SIZE, "dpi": DPI}
WHITE = {"kind": "opaque", "color": [255, 255, 255]}
INK = {"ink": 1, "paint": 0, "tone": 0}


def _bar(x: int, y: int, width: int, height: int) -> dict[str, Any]:
    return {
        "coordinate_space": "raster_pixels_lower_left",
        "x": x,
        "y": y,
        "width": width,
        "height": height,
        "pixels": [INK] * (width * height),
    }


def _scan_level(case: NativeAcceptance, document: str) -> tuple[str, str]:
    """A Toonz raster level whose drawings 1 and 2a hold an ink-1 square ring.

    Rows 0-1 of a column expose drawing 1, rows 2-3 drawing 2a.
    """
    level = case.mutate("level.create", document, name="Scan", format="toonzRaster")
    level_id = level["level_id"]
    first = {"level_id": level_id, "drawing_id": FIRST}
    case.mutate(
        "drawing.create", document, **first, format="toonzRaster", width=SIZE, height=SIZE, dpi=DPI
    )
    for bar in (_bar(12, 12, 40, 3), _bar(12, 49, 40, 3), _bar(12, 15, 3, 34), _bar(49, 15, 3, 34)):
        case.mutate("raster.patch", document, **first, **bar, sharing="all_exposures")
    case.mutate("drawing.clone", document, **first, destination_drawing_id=SECOND)
    column = case.mutate("column.create", document, name="Scan column")["column_id"]
    for drawing, start in ((FIRST, 0), (SECOND, 2)):
        case.mutate(
            "column.expose",
            document,
            column_id=column,
            level_id=level_id,
            drawing_id=drawing,
            start_frame=start,
            length=2,
        )
    return level_id, column


def _vector_level(case: NativeAcceptance, document: str) -> str:
    """A vector level whose drawing 1 is a closed square stroke of style 1 around the origin."""
    level = case.mutate("level.create", document, name="Ink", format="vector")["level_id"]
    target = {"level_id": level, "drawing_id": FIRST}
    case.mutate("drawing.create", document, **target, format="vector")
    ring = [(-10, -10), (10, -10), (10, 10), (-10, 10), (-10, -10)]
    stroke = {
        "action": "add",
        "style_id": 1,
        "closed": True,
        "points": [{"x": x, "y": y, "thickness": 2} for x, y in ring],
    }
    case.mutate(
        "vector.edit",
        document,
        **target,
        coordinate_space="drawing_native",
        sharing="all_exposures",
        edits=[stroke],
    )
    return level


def _source(level: str, *drawings: dict[str, Any]) -> dict[str, Any]:
    source: dict[str, Any] = {"kind": "level", "level_id": level}
    if drawings:
        source["drawings"] = list(drawings)
    return source


def _vectorize(case: NativeAcceptance, document: str, source: dict[str, Any]) -> dict[str, Any]:
    return case.mutate(
        "conversion.vectorize",
        document,
        source=source,
        settings=CENTERLINE,
        on_drawing_failure="fail_job",
    )


def _rasterize(
    case: NativeAcceptance,
    document: str,
    level: str,
    output_format: str,
    background: dict[str, Any] | None = None,
) -> dict[str, Any]:
    ground = background or WHITE
    extra = {"background": ground} if output_format == "rgba8" else {}
    return case.mutate(
        "conversion.rasterize",
        document,
        source=_source(level),
        output_format=output_format,
        camera=CAMERA,
        antialias=True,
        on_drawing_failure="fail_job",
        **extra,
    )


def _wait(case: NativeAcceptance, job: str) -> dict[str, Any]:
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        record = case.success("job.status", {"job_id": job})
        case.assertEqual((record["lane"], record["executor"]), ("conversion", "conversion_helper"))
        if record["status"] in TERMINAL:
            return record
        time.sleep(0.05)
    raise AssertionError(f"Conversion job {job} did not end within 120 seconds")


def _middle_row(case: NativeAcceptance, document: str, level: str) -> list[dict[str, int]]:
    return case.success(
        "raster.read_pixels",
        {
            "document_id": document,
            "level_id": level,
            "drawing_id": FIRST,
            "coordinate_space": "raster_pixels_lower_left",
            "x": 0,
            "y": SIZE // 2,
            "width": SIZE,
            "height": 1,
        },
    )["pixels"]


def _publish(
    case: NativeAcceptance, document: str, job: str, name: str, exposures: str = "none"
) -> dict[str, Any]:
    return case.mutate(
        "conversion.publish",
        document,
        job_id=job,
        name=name,
        exposures=exposures,
        failed_drawings="refuse",
    )


def _digests(case: NativeAcceptance, document: str, level: str) -> list[str]:
    inspected = case.success("level.inspect", {"document_id": document, "level_id": level})
    return [
        case.success(
            "drawing.inspect", {"document_id": document, "level_id": level, "drawing_id": drawing}
        )["content_digest"]
        for drawing in inspected["drawings"]
    ]


def _cells(case: NativeAcceptance, document: str, column: str) -> list[dict[str, Any]]:
    cells = case.success(
        "column.cells",
        {"document_id": document, "column_id": column, "start_frame": 0, "length": 4},
    )["cells"]
    return [{"level_id": cell.get("level_id"), "drawing_id": cell["drawing_id"]} for cell in cells]


def _refused(
    case: NativeAcceptance, method: str, document: str, code: str, **params: Any
) -> dict[str, Any]:
    revision = case.revisions[document]
    error = case.failure(method, case.write_params(document, params))
    case.assertEqual(error["code"], code, error)
    case.assertEqual(case.revisions[document], revision)
    return error


@contextmanager
def _faulted(case: NativeAcceptance, fault: str) -> Generator[None]:
    """Run with a worker whose conversion helpers carry a test fault.

    The fault travels in the environment, so a worker the adapter starts gets it too.
    """
    case.worker.close()
    os.environ["GROUNDZERO_TEST_CHILD_FAULT"] = fault
    try:
        case.worker = Worker(
            case.executable, case.workspace, case.inputs, case.directory / f"{fault}.stderr.log"
        )
        case.worker.call("automation.capabilities", {})
    finally:
        del os.environ["GROUNDZERO_TEST_CHILD_FAULT"]
    case.addCleanup(case.worker.close)
    yield


@acceptance_case(shared_worker=True)
def conversion_capabilities_describe_every_mode(case: NativeAcceptance) -> None:
    """DRW-15 #2: modes, parameters, formats, OpenGL need, background rule and limits."""
    catalog = case.success("conversion.capabilities", {})
    modes = {mode["mode"]: mode for mode in catalog["modes"]}
    case.assertLessEqual(
        {"centerline", "outline", "rasterize_rgba8", "rasterize_toonz_raster"}, set(modes)
    )
    threshold = next(p for p in modes["centerline"]["parameters"] if p["name"] == "threshold")
    case.assertEqual((threshold["minimum"], threshold["maximum"], threshold["default"]), (1, 10, 8))
    case.assertEqual(threshold["native_mapping"], "x 25")
    case.assertTrue(modes["rasterize_rgba8"]["gl_required"])
    case.assertFalse(modes["rasterize_toonz_raster"]["gl_required"])
    case.assertEqual(
        catalog["rasterize_background"],
        {"native_default": "opaque_white", "transparent_qualified": True},
    )
    case.assertEqual(catalog["helper"]["memory_bytes"], 2147483648)
    case.assertEqual(catalog["limits"]["drawings_per_job"], 256)
    case.assertTrue(any("flatSource" in item for item in catalog["omitted_native_features"]))
    refused = case.failure("conversion.capabilities", {"mode": "centerline"})
    case.assertIn(refused["code"], {"invalid_params", "INVALID_ARGUMENTS"}, refused)


@acceptance_case
def vectorize_keeps_drawing_ids_and_style_ids(case: NativeAcceptance) -> None:
    """DRW-15 #1, F2: a staged, verified vector level; the source and revision stay unchanged."""
    document = case.create("Vectorize")
    level, column = _scan_level(case, document)
    before = _digests(case, document, level)
    revision = case.revisions[document]
    started = _vectorize(case, document, _source(level))
    case.assertEqual((started["kind"], started["lane"]), ("vectorize", "conversion"))
    case.assertEqual(started["progress"]["unit"], "drawings")
    record = _wait(case, started["job_id"])
    case.assertEqual(record["status"], "completed", record)
    case.assertEqual(record["progress"]["done"], 2)
    case.assertEqual(case.revisions[document], revision)
    case.assertEqual(_digests(case, document, level), before)
    result = case.success("job.result", {"job_id": started["job_id"]})
    case.assertEqual([row["drawing"] for row in result["rows"]], [FIRST, SECOND])
    for row in result["rows"]:
        case.assertEqual(row["outcome"], "converted")
        case.assertEqual(row["preserved"], {"drawing_id": True, "palette": "source_style_ids_kept"})
        case.assertGreater(row["output"]["strokes"], 0)
        case.assertEqual(row["source"]["width"], SIZE)
    summary = result["summary"]
    case.assertTrue(summary["staged"])
    case.assertEqual(summary["palette"]["source"], "source_clone")
    case.assertEqual(summary["palette"]["added"], 0)
    case.assertFalse(summary["gl_used"])
    case.assertEqual(summary["input_sha256"], record["inputs"]["snapshot_manifest_sha256"])
    published = _publish(
        case, document, started["job_id"], "Scan vector", "retarget_source_exposures"
    )
    new_level = published["level"]
    case.assertEqual((new_level["format"], new_level["drawings"]), ("vector", [FIRST, SECOND]))
    case.assertEqual(published["exposures_retargeted"], {"cells": 4, "columns": 1})
    case.assertEqual(
        _cells(case, document, column),
        [
            {"level_id": new_level["level_id"], "drawing_id": d}
            for d in (FIRST, FIRST, SECOND, SECOND)
        ],
    )
    case.assertEqual(_digests(case, document, level), before)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "vectorized"))
    opened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    levels = case.success("scene.summary", {"document_id": opened})["levels"]
    reopened = next(item for item in levels if item["name"] == "Scan vector")
    case.assertEqual(reopened["drawings"], [FIRST, SECOND])
    case.assertEqual(
        _digests(case, opened, reopened["level_id"]),
        [row["output"]["content_digest"] for row in result["rows"]],
    )


@acceptance_case
def rasterize_vector_to_rgba_and_toonz_raster(case: NativeAcceptance) -> None:
    """DRW-15 #1, #4: the opaque background is reported and the stroke lands where it should."""
    document = case.create("Rasterize")
    level = _vector_level(case, document)
    started = _rasterize(case, document, level, "rgba8")
    record = _wait(case, started["job_id"])
    case.assertEqual(record["status"], "completed", record)
    result = case.success("job.result", {"job_id": started["job_id"]})
    case.assertEqual(result["summary"]["background"], {"alpha": "opaque", "color": [255, 255, 255]})
    case.assertTrue(result["summary"]["gl_used"])
    row = result["rows"][0]
    case.assertEqual((row["output"]["width"], row["output"]["dpi"]), (SIZE, DPI))
    flat = _publish(case, document, started["job_id"], "Flat")["level"]
    case.assertEqual(flat["format"], "rgba8")
    line = _middle_row(case, document, flat["level_id"])
    white = {"r": 255, "g": 255, "b": 255, "a": 255}
    case.assertEqual((line[0], line[SIZE // 2], line[SIZE - 1]), (white, white, white))
    dark = [x for x, pixel in enumerate(line) if pixel["r"] < 128]
    case.assertTrue(dark and min(dark) < SIZE // 2 < max(dark), dark)
    clear = _rasterize(case, document, level, "rgba8", {"kind": "transparent"})
    case.assertEqual(_wait(case, clear["job_id"])["status"], "completed")
    clear_result = case.success("job.result", {"job_id": clear["job_id"]})
    case.assertEqual(clear_result["summary"]["background"], {"alpha": "straight", "color": None})
    glass = _publish(case, document, clear["job_id"], "Glass")["level"]
    line = _middle_row(case, document, glass["level_id"])
    case.assertEqual([line[x]["a"] for x in (0, SIZE // 2, SIZE - 1)], [0, 0, 0])
    covered = {x for x, pixel in enumerate(line) if pixel["a"] > 0}
    case.assertTrue(set(dark) <= covered, (dark, sorted(covered)))
    case.assertTrue(all(line[x]["a"] == 255 for x in dark[1:-1] if x - 1 in dark and x + 1 in dark))
    indexed = _rasterize(case, document, level, "toonzRaster")
    case.assertEqual(_wait(case, indexed["job_id"])["status"], "completed")
    toonz = _publish(case, document, indexed["job_id"], "Indexed")["level"]
    described = case.success(
        "drawing.inspect",
        {"document_id": document, "level_id": toonz["level_id"], "drawing_id": FIRST},
    )
    case.assertEqual(described["dpi"], [DPI, DPI])
    source_palette = case.success("palette.inspect", {"document_id": document, "level_id": level})
    copied_palette = case.success(
        "palette.inspect", {"document_id": document, "level_id": toonz["level_id"]}
    )
    case.assertEqual(
        [style["style_id"] for style in copied_palette["styles"]],
        [style["style_id"] for style in source_palette["styles"]],
    )


@acceptance_case
def conversion_refusals_change_nothing(case: NativeAcceptance) -> None:
    """DRW-15 F1: unsupported sources, drawings, backgrounds and sizes are refused up front."""
    document = case.create("Refusals")
    scan, _ = _scan_level(case, document)
    ink = _vector_level(case, document)
    common = {"on_drawing_failure": "fail_job"}
    _refused(
        case,
        "conversion.vectorize",
        document,
        "unsupported_type",
        source=_source(ink),
        settings=CENTERLINE,
        **common,
    )
    error = _refused(
        case,
        "conversion.vectorize",
        document,
        "missing_drawing",
        source=_source(scan, {"number": 9, "suffix": ""}),
        settings=CENTERLINE,
        **common,
    )
    case.assertEqual(error["details"]["drawings"], [{"number": 9, "suffix": ""}])
    other_mode = {**CENTERLINE, "max_colors": 8}
    error = _refused(
        case,
        "conversion.vectorize",
        document,
        "invalid_params",
        source=_source(scan),
        settings=other_mode,
        **common,
    )
    case.assertEqual(error["details"]["field"], "settings.max_colors")
    raster = {"output_format": "rgba8", "camera": CAMERA, "antialias": True, **common}
    _refused(
        case,
        "conversion.rasterize",
        document,
        "unsupported_type",
        source=_source(scan),
        background=WHITE,
        **raster,
    )
    _refused(
        case,
        "conversion.rasterize",
        document,
        "invalid_params",
        source=_source(ink),
        background={"kind": "transparent", "color": [0, 0, 0]},
        **raster,
    )
    _refused(
        case,
        "conversion.rasterize",
        document,
        "invalid_params",
        source=_source(ink),
        **raster,
    )
    huge = {
        **raster,
        "output_format": "toonzRaster",
        "camera": {**CAMERA, "width": 8192, "height": 8192},
    }
    _refused(case, "conversion.rasterize", document, "resource_limit", source=_source(ink), **huge)
    case.assertEqual(case.success("job.list", {"kind": "vectorize"})["jobs"], [])


@acceptance_case
def conversion_publish_checks_the_source_and_the_name(case: NativeAcceptance) -> None:
    """DRW-15 F2: retargeting needs the snapshot's content, every exposed drawing and no lock."""
    document = case.create("Publish")
    level, column = _scan_level(case, document)
    partial = _vectorize(case, document, _source(level, FIRST))
    case.assertEqual(_wait(case, partial["job_id"])["status"], "completed")
    error = _refused(
        case,
        "conversion.publish",
        document,
        "missing_drawing",
        job_id=partial["job_id"],
        name="Partial",
        exposures="retarget_source_exposures",
        failed_drawings="refuse",
    )
    case.assertEqual(error["details"]["drawings"], [SECOND])
    whole = _vectorize(case, document, _source(level))
    case.assertEqual(_wait(case, whole["job_id"])["status"], "completed")
    case.mutate("column.update", document, column_id=column, locked=True)
    _refused(
        case,
        "conversion.publish",
        document,
        "locked",
        job_id=whole["job_id"],
        name="Locked",
        exposures="retarget_source_exposures",
        failed_drawings="refuse",
    )
    case.mutate("column.update", document, column_id=column, locked=False)
    case.mutate(
        "raster.patch",
        document,
        level_id=level,
        drawing_id=FIRST,
        **_bar(0, 0, 2, 2),
        sharing="all_exposures",
    )
    _refused(
        case,
        "conversion.publish",
        document,
        "source_changed",
        job_id=whole["job_id"],
        name="Changed",
        exposures="retarget_source_exposures",
        failed_drawings="refuse",
    )
    _refused(
        case,
        "conversion.publish",
        document,
        "name_conflict",
        job_id=whole["job_id"],
        name="Scan",
        exposures="none",
        failed_drawings="refuse",
    )
    staged = case.workspace / "conversions" / whole["job_id"] / "output"
    stray = staged / "added-after-verification.txt"
    stray.write_text("not one of the verified files")
    error = _refused(
        case,
        "conversion.publish",
        document,
        "invalid_artifact",
        job_id=whole["job_id"],
        name="Tampered",
        exposures="none",
        failed_drawings="refuse",
    )
    case.assertIn("no longer matches", error["message"])
    stray.unlink()
    first = _publish(case, document, whole["job_id"], "Copy one")["level"]
    second = _publish(case, document, whole["job_id"], "Copy two")["level"]
    case.assertNotEqual(first["level_id"], second["level_id"])
    retry = _vectorize(case, document, {"kind": "job_input", "job_id": whole["job_id"]})
    retried = _wait(case, retry["job_id"])
    case.assertEqual(retried["status"], "completed")
    case.assertEqual(
        retried["inputs"]["snapshot_manifest_sha256"],
        case.success("job.status", {"job_id": whole["job_id"]})["inputs"][
            "snapshot_manifest_sha256"
        ],
    )
    case.success("job.discard", case.write_params(None, {"job_id": whole["job_id"]}))
    _refused(
        case,
        "conversion.publish",
        document,
        "job_discarded",
        job_id=whole["job_id"],
        name="Gone",
        exposures="none",
        failed_drawings="refuse",
    )


@acceptance_case
def conversion_cancel_and_helper_faults_publish_nothing(case: NativeAcceptance) -> None:
    """DRW-15 F2: a cancelled, crashed or unverifiable job ends terminal and stages nothing."""
    with _faulted(case, "convert-hang"):
        document = case.create("Hang")
        level, _ = _scan_level(case, document)
        started = _vectorize(case, document, _source(level))
        busy = case.failure(
            "conversion.vectorize",
            case.write_params(
                document,
                {
                    "source": _source(level),
                    "settings": CENTERLINE,
                    "on_drawing_failure": "fail_job",
                },
            ),
        )
        case.assertEqual(busy["code"], "conversion_busy")
        case.assertEqual(busy["details"]["active_job_id"], started["job_id"])
        case.success("job.cancel", case.write_params(None, {"job_id": started["job_id"]}))
        record = _wait(case, started["job_id"])
        case.assertEqual(record["status"], "canceled")
        case.assertEqual(record["termination"]["forced_processes"], ["conversion_helper"])
        _refused(
            case,
            "conversion.publish",
            document,
            "result_unavailable",
            job_id=started["job_id"],
            name="Never",
            exposures="none",
            failed_drawings="refuse",
        )
    for fault, cause in (("convert-crash", "crashed"), ("bad-output", "unverified")):
        with _faulted(case, fault):
            document = case.create(fault)
            level, _ = _scan_level(case, document)
            record = _wait(case, _vectorize(case, document, _source(level))["job_id"])
            case.assertEqual(record["status"], "failed")
            case.assertEqual(
                (record["failure"]["code"], record["failure"]["cause"]),
                ("conversion_failed", cause),
            )
            levels = case.success("scene.summary", {"document_id": document})["levels"]
            case.assertEqual([item["name"] for item in levels], ["Scan"])


def _ring_png() -> bytes:
    """A 64 x 64 greyscale scan at 120 DPI with a dark square ring."""
    rows = []
    for y in range(SIZE):
        row = bytearray(b"\xff" * SIZE)
        for x in range(SIZE):
            ring = 12 <= x < 52 and 12 <= y < 52 and not (15 <= x < 49 and 15 <= y < 49)
            row[x] = 0 if ring else 255
        rows.append(bytes(row))
    return _png(SIZE, SIZE, rows, DPI)


@acceptance_case
def to_toonz_raster_converts_scans_unpainted(case: NativeAcceptance) -> None:
    """DRW-15 #3: the native converter on scans, the antialias mode and DPI stated."""
    path = case.inputs / "ring.png"
    path.write_bytes(_ring_png())
    document = case.create("Convert")
    source = {"kind": "files", "files": [{"path": str(path), "drawing": SECOND}]}
    settings = {"antialias": "keep", "color_tolerance": 0, "autoclose": False, "dpi": 200}
    _refused(
        case,
        "conversion.to_toonz_raster",
        document,
        "invalid_params",
        source=source,
        settings={**settings, "antialias_value": 50},
        on_drawing_failure="fail_job",
    )
    started = case.mutate(
        "conversion.to_toonz_raster",
        document,
        source=source,
        settings=settings,
        on_drawing_failure="fail_job",
    )
    record = _wait(case, started["job_id"])
    case.assertEqual(record["status"], "completed", record)
    row = case.success("job.result", {"job_id": started["job_id"]})["rows"][0]
    case.assertEqual((row["drawing"], row["output"]["format"]), (SECOND, "toonzRaster"))
    case.assertEqual(row["preserved"]["palette"], "new_palette")
    level = _publish(case, document, started["job_id"], "Inked")["level"]
    described = case.success(
        "drawing.inspect",
        {"document_id": document, "level_id": level["level_id"], "drawing_id": SECOND},
    )
    case.assertEqual(described["dpi"], [200, 200])
    case.assertEqual((described["width"], described["height"]), (SIZE, SIZE))


@acceptance_case
def read_only_levels_convert_through_their_scene_host(case: NativeAcceptance) -> None:
    """DRW-15 (V5): a level of a user scene opened read-only is the source of a job; its
    scene host writes the snapshot and the result is published into an editable draft."""
    scenes = corpus(case)
    read_only = open_scene(case, case.worker, scenes["B"], "standalone")["document_id"]
    levels = case.success("scene.summary", {"document_id": read_only})["levels"]
    ink = next(level["level_id"] for level in levels if level["name"] == "Ink")
    document = case.create("From read-only")
    source = {"kind": "read_only_level", "source_document_id": read_only, "level_id": ink}
    started = case.mutate(
        "conversion.rasterize",
        document,
        source=source,
        output_format="toonzRaster",
        camera=CAMERA,
        antialias=True,
        on_drawing_failure="fail_job",
    )
    record = _wait(case, started["job_id"])
    case.assertEqual(record["status"], "completed", record)
    case.assertTrue(record["inputs"]["source_fingerprint"].startswith("source:"), record)
    level = _publish(case, document, started["job_id"], "From user scene")["level"]
    case.assertEqual(level["format"], "toonzRaster")
    _refused(
        case,
        "conversion.publish",
        document,
        "unsupported_target",
        job_id=started["job_id"],
        name="Retargeted",
        exposures="retarget_source_exposures",
        failed_drawings="refuse",
    )
    error = _refused(
        case,
        "conversion.rasterize",
        document,
        "invalid_params",
        source={**source, "source_document_id": document},
        output_format="toonzRaster",
        camera=CAMERA,
        antialias=True,
        on_drawing_failure="fail_job",
    )
    case.assertEqual(error["details"]["field"], "source.source_document_id")
