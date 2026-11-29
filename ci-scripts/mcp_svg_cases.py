"""Exercise SVG conversion jobs: pre-scanned import with loss reports and verified export."""

from __future__ import annotations

import time
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

TERMINAL = {"completed", "failed", "canceled", "deadline_exceeded"}
FIRST = {"number": 1, "suffix": ""}
SECOND = {"number": 2, "suffix": "c"}
SQUARE = (
    '<svg xmlns="http://www.w3.org/2000/svg" width="40" height="40">'
    '<path d="M5 5 L35 5 L35 35 L5 35 Z" fill="#ff0000" stroke="#0000ff"/></svg>'
)
GRADIENT = (
    '<svg xmlns="http://www.w3.org/2000/svg" width="40" height="40">'
    '<defs><linearGradient id="g"><stop offset="0" stop-color="#000"/></linearGradient></defs>'
    '<g><path d="M5 5 L35 5 L35 35 Z" fill="url(#g)"/>'
    '<path d="M5 30 L35 30 L20 38 Z" fill="#00ff00"/><text x="1" y="1">t</text></g></svg>'
)


def _wait(case: NativeAcceptance, job: str) -> dict[str, Any]:
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        record = case.success("job.status", {"job_id": job})
        if record["status"] in TERMINAL:
            return record
        time.sleep(0.05)
    raise AssertionError(f"SVG job {job} did not end within 120 seconds")


def _files(case: NativeAcceptance, texts: dict[str, str]) -> list[str]:
    paths = []
    for name, text in texts.items():
        path = Path(case.inputs) / name
        path.write_text(text, encoding="utf-8")
        paths.append(str(path))
    return paths


def _import_params(paths: list[str], policy: str) -> dict[str, Any]:
    drawings = [FIRST, SECOND]
    return {
        "source": {
            "kind": "files",
            "files": [{"path": p, "drawing": d} for p, d in zip(paths, drawings)],
        },
        "on_unsupported_content": policy,
        "on_drawing_failure": "fail_job",
    }


@acceptance_case
def svg_import_reports_what_the_reader_drops(case: NativeAcceptance) -> None:
    """DRW-15 F3: dropped SVG content is refused or imported with a report per drawing."""
    paths = _files(case, {"square.svg": SQUARE, "gradient.svg": GRADIENT})
    document = case.create("SVG import")
    revision = case.revisions[document]
    params = case.write_params(document, _import_params(paths, "refuse"))
    error = case.failure("conversion.svg_import", params)
    case.assertEqual(error["code"], "unsupported_content", error)
    case.assertEqual(error["details"]["file_index"], 1)
    case.assertIn("gradients", error["details"]["losses"])
    case.assertEqual(case.revisions[document], revision)
    started = case.mutate(
        "conversion.svg_import", document, **_import_params(paths, "import_with_report")
    )
    record = _wait(case, started["job_id"])
    case.assertEqual(record["status"], "completed", record)
    rows = case.success("job.result", {"job_id": started["job_id"]})["rows"]
    case.assertEqual([row["drawing"] for row in rows], [FIRST, SECOND])
    case.assertEqual(rows[0]["losses"], [])
    case.assertEqual(rows[1]["losses"], ["gradients", "group_hierarchy", "paint_servers", "text"])
    level = case.mutate(
        "conversion.publish",
        document,
        job_id=started["job_id"],
        name="Imported",
        exposures="none",
        failed_drawings="refuse",
    )["level"]
    case.assertEqual((level["format"], level["drawings"]), ("vector", [FIRST, SECOND]))
    palette = case.success(
        "palette.inspect", {"document_id": document, "level_id": level["level_id"]}
    )
    colors = {tuple(style["color"][k] for k in "rgba") for style in palette["styles"]}
    case.assertIn((255, 0, 0, 255), colors)
    case.assertIn((0, 0, 255, 255), colors)


def _vector_level(case: NativeAcceptance, document: str) -> str:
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


@acceptance_case
def svg_export_publishes_verified_files(case: NativeAcceptance) -> None:
    """DRW-15 F3: one verified SVG per drawing in a new directory; nothing is replaced."""
    document = case.create("SVG export")
    level = _vector_level(case, document)
    target = Path(case.workspace) / "exported-svg"
    params = {
        "source": {"kind": "level", "level_id": level},
        "output_directory": str(target),
        "stroke_mode": "centerline",
        "opacity_raster_scale": 4,
        "on_drawing_failure": "fail_job",
    }
    started = case.mutate("conversion.svg_export", document, **params)
    record = _wait(case, started["job_id"])
    case.assertEqual(record["status"], "completed", record)
    case.assertEqual(record["outputs"]["directory"], target.as_posix())
    written = sorted(path.name for path in target.iterdir())
    case.assertEqual(len(written), 1, written)
    case.assertIn("<svg", (target / written[0]).read_text(encoding="utf-8"))
    rows = case.success("job.result", {"job_id": started["job_id"]})["rows"]
    case.assertEqual((rows[0]["output"]["format"], rows[0]["losses"]), ("svg", []))
    error = case.failure("conversion.svg_export", case.write_params(document, params))
    case.assertEqual(error["code"], "already_exists", error)
