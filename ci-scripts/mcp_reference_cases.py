"""Reference columns, PureRef snapshots and intake.refresh (PRD-14, W7 LC-2 and LC-6)."""

from __future__ import annotations

import base64
import hashlib
import json
import os
import shutil
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_intake_cases import png
from mcp_png import Pixel, decode_png

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

SIZE = 32
FIRST = {"number": 1, "suffix": ""}
GENERATION = "import-ab12cd"


def _write(path: Path, data: bytes) -> str:
    """Write a file, move its modified time ahead so a rewrite is never in the same tick."""
    before = path.stat().st_mtime if path.exists() else None
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    if before is not None:
        os.utime(path, (before + 10, before + 10))
    return hashlib.sha256(data).hexdigest()


def _files(directory: Path, shades: dict[str, int], size: tuple[int, int] = (4, 4)) -> None:
    for name, shade in shades.items():
        _write(directory / name, png(size=size, shade=shade, density=None))


def _import(case: NativeAcceptance, document: str, **params: Any) -> dict[str, Any]:
    choices = {
        "storage": "copy",
        "on_existing": "refuse",
        "dpi_policy": "value",
        "dpi": 120,
        "exposure": "none",
    }
    return case.mutate("intake.import", document, **{**choices, **params})


def _refused(case: NativeAcceptance, document: str, code: str, **params: Any) -> dict[str, Any]:
    choices = {
        "storage": "copy",
        "on_existing": "refuse",
        "dpi_policy": "value",
        "dpi": 120,
        "exposure": "none",
    }
    request = case.write_params(document, {**choices, **params})
    return case.handler_failure("intake.import", request, code)


def _reference(case: NativeAcceptance, document: str, **params: Any) -> dict[str, Any]:
    choices = {"exposure": "reference_column", "reference_opacity": 128, "frame_count": 24}
    return _import(case, document, **{**choices, **params})


def _references(case: NativeAcceptance, document: str, **extra: Any) -> dict[str, Any]:
    return case.success(
        "reference.list",
        {"document_id": document, "expected_revision": case.revisions[document], **extra},
    )


def _level_names(case: NativeAcceptance, document: str) -> list[str]:
    summary = case.success("scene.summary", {"document_id": document})
    return [item["name"] for item in summary["levels"]]


def _snapshot_params(document: str, source: Path) -> dict[str, Any]:
    return {
        "document_id": document,
        "source_directory": str(source),
        "source_kind": "pureref_snapshot",
    }


def _provenance(case: NativeAcceptance, document: str, level: str) -> dict[str, Any]:
    return case.success("intake.provenance", {"document_id": document, "level_id": level})


def _render(case: NativeAcceptance, document: str, frame: int) -> list[Pixel]:
    job = case.mutate("render.preview", document, frame=frame, width=SIZE, height=SIZE)
    case.assertEqual(case.wait_job(job["job_id"])["status"], "completed")
    artifacts = case.success("job.result", {"job_id": job["job_id"]})["artifacts"]
    artifact = case.success("artifact.read", {"artifact_id": artifacts[0]["artifact_id"]})
    width, height, pixels = decode_png(base64.b64decode(artifact["image"]["data"], validate=True))
    case.assertEqual((width, height), (SIZE, SIZE))
    return pixels


def _snapshot(
    root: Path, items: dict[str, tuple[int, tuple[int, int]]], *, generation: str = GENERATION
) -> dict[str, Any]:
    """Write a snapshot folder in the editor's cache layout: manifest beside its generation."""
    folder = root / generation
    entries = []
    for name, (shade, size) in items.items():
        _write(folder / name, png(size=size, shade=shade, density=None))
        label = "Board overview" if name == "overview.png" else Path(name).stem
        entries.append({"file": name, "label": label})
    manifest = {
        "version": 1,
        "source": "/boards/shot.pur",
        "generation": generation,
        "includeImages": any(name != "overview.png" for name in items),
        "items": entries,
    }
    _write(root / "manifest.json", json.dumps(manifest).encode())
    return manifest


BOARD = {
    "overview.png": (10, (8, 8)),
    "images/a.png": (50, (4, 4)),
    "images/b.png": (90, (6, 5)),
}


def _board_import(
    case: NativeAcceptance, document: str, source: Path, **params: Any
) -> dict[str, Any]:
    return _import(
        case,
        document,
        source_directory=str(source),
        source_kind="pureref_snapshot",
        name="Board",
        dpi_policy="value",
        dpi=72,
        **params,
    )


@acceptance_case
def reference_column_import_and_list(case: NativeAcceptance) -> None:
    """Import images as a reference column and read it back with its view operations (PRD-14 #1).

    The column is the native flag state preview off, camera stand on; `reference.list` reads it
    from the flags, `column.update` turning preview on ends it, and a package keeps it.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("References")
    source = case.inputs / "refs"
    _files(source, {"front.png": 20, "side.png": 60})
    imported = _reference(
        case,
        document,
        source_directory=str(source),
        file_names=["front.png", "side.png"],
        name="Turnaround",
        start_frame=4,
    )
    exposure = imported["exposure"]
    case.assertEqual(
        (exposure["kind"], exposure["opacity"], exposure["start_frame"], exposure["length"]),
        ("reference_column", 128, 4, 24),
    )
    case.assertEqual((exposure["preview_visible"], exposure["camstand_visible"]), (False, True))
    listed = _references(case, document)
    case.assertEqual(listed["total"], 1)
    case.assertEqual(listed["scope"], "scene")
    case.assertEqual(listed["board_editing"], "external_pureref_only")
    case.assertEqual(listed["user_profile_reference_panel"], "not_accessible_from_worker")
    case.assertEqual(listed["view_operations"]["member"], "cells.set")
    case.assertEqual(listed["view_operations"]["opacity"], "column.update")
    case.assertIn("pan_zoom_rotate_flip", listed["external_only"])
    row = listed["references"][0]
    case.assertEqual(row["column_id"], exposure["column_id"])
    case.assertEqual(
        (row["preview_visible"], row["camstand_visible"], row["render_excluded"]),
        (False, True, True),
    )
    case.assertEqual((row["opacity_byte"], row["first_frame"], row["last_frame"]), (128, 4, 27))
    case.assertEqual(row["cell_count"], 24)
    run = row["shown"][0]
    case.assertEqual((run["first_frame"], run["last_frame"], run["drawing_id"]), (4, 27, FIRST))
    level = row["levels"][0]
    case.assertEqual(
        (level["recorded"], level["storage"], level["source_kind"]), (True, "copy", "files")
    )
    case.assertEqual([m["name"] for m in level["members"]], ["front.png", "side.png"])
    expected = hashlib.sha256((source / "front.png").read_bytes()).hexdigest()
    case.assertEqual(level["members"][0]["sha256"], expected)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "refs-pkg"))
    manifest = json.loads((Path(saved["package_directory"]) / "manifest.json").read_text())
    case.assertNotIn("reference_images", [item["class"] for item in manifest["not_contained"]])
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    again = _references(case, reopened)["references"][0]
    keys = ("preview_visible", "camstand_visible", "opacity_byte", "first_frame", "last_frame")
    case.assertEqual([again[key] for key in keys], [row[key] for key in keys])
    case.mutate("column.update", document, column_id=row["column_id"], preview_visible=True)
    case.assertEqual(_references(case, document)["total"], 0)


@acceptance_case
def reference_column_pages_and_refuses_what_it_cannot_keep(case: NativeAcceptance) -> None:
    """Page two references; refuse a link, missing span fields and a stray opacity (PRD-14 F3).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("References")
    source = case.inputs / "refs-two"
    _files(source, {"one.png": 20, "two.png": 60})
    for name in ("one.png", "two.png"):
        _reference(
            case,
            document,
            source_directory=str(source),
            file_names=[name],
            name=Path(name).stem,
        )
    first = _references(case, document, limit=1)
    case.assertEqual((first["total"], first["next_offset"], len(first["references"])), (2, 1, 1))
    second = _references(case, document, offset=1, limit=1)
    case.assertEqual((second["next_offset"], len(second["references"])), (None, 1))
    selection = {"source_directory": str(source), "file_names": ["one.png"], "name": "Refused"}
    error = _refused(
        case,
        document,
        "invalid_params",
        **selection,
        exposure="reference_column",
        reference_opacity=128,
        frame_count=4,
        storage="link",
    )
    case.assertEqual(error["details"]["reason"], "reference_requires_copy")
    error = _refused(
        case,
        document,
        "invalid_params",
        **selection,
        exposure="reference_column",
        reference_opacity=128,
    )
    case.assertEqual(error["details"]["reason"], "reference_fields")
    error = _refused(
        case, document, "invalid_params", **selection, exposure="new_column", frame_count=4
    )
    case.assertEqual(error["details"]["reason"], "reference_fields")
    case.assertEqual(sorted(_level_names(case, document)), ["one", "two"])


def _shown(row: dict[str, Any]) -> list[tuple[int, int, dict[str, Any]]]:
    return [(run["first_frame"], run["last_frame"], run["drawing_id"]) for run in row["shown"]]


@acceptance_case
def reference_column_opacity_shown_member_and_removal(case: NativeAcceptance) -> None:
    """Adjust a reference's opacity and shown member, read both back, and remove it (SCN-17 #4).

    reference.list names column.update for the opacity and cells.set for the member shown over
    a frame range; each is read back from the column, a package keeps them, the column stays a
    reference and column.delete removes it while its images stay in the cast.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("References")
    source = case.inputs / "refs-adjust"
    _files(source, {"front.png": 20, "side.png": 60})
    imported = _reference(
        case,
        document,
        source_directory=str(source),
        file_names=["front.png", "side.png"],
        name="Turnaround",
        start_frame=4,
    )
    column = imported["exposure"]["column_id"]
    row = _references(case, document)["references"][0]
    level = row["levels"][0]["level_id"]
    front, side = (member["drawing_id"] for member in row["levels"][0]["members"])
    case.assertNotEqual(front, side)
    case.assertEqual(_shown(row), [(4, 27, front)])
    case.mutate("column.update", document, column_id=column, opacity=0.2)
    row = _references(case, document)["references"][0]
    case.assertEqual((row["opacity_byte"], row["locked"]), (51, False))
    case.assertEqual(_shown(row), [(4, 27, front)])
    run = {"level_id": level, "drawing_id": side, "length": 6}
    case.mutate(
        "cells.set",
        document,
        columns=[{"column_id": column, "start_frame": 4, "runs": [run]}],
        overwrite=True,
    )
    listed = _references(case, document)
    case.assertEqual(listed["total"], 1)
    row = listed["references"][0]
    case.assertEqual(_shown(row), [(4, 9, side), (10, 27, front)])
    case.assertEqual((row["cell_count"], row["opacity_byte"]), (24, 51))
    case.assertEqual(
        (row["preview_visible"], row["camstand_visible"], row["render_excluded"]),
        (False, True, True),
    )
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "refs-adjust"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    again = _references(case, reopened)["references"][0]
    case.assertEqual((again["opacity_byte"], _shown(again)), (51, _shown(row)))
    case.mutate("column.delete", document, column_id=column)
    case.assertEqual(_references(case, document)["total"], 0)
    columns = case.success("scene.summary", {"document_id": document})["columns"]
    case.assertNotIn(column, [item["column_id"] for item in columns])
    case.assertIn("Turnaround", _level_names(case, document))


@acceptance_case
def reference_list_refuses_a_stale_revision_an_unknown_document_and_a_bad_page(
    case: NativeAcceptance,
) -> None:
    """reference.list is a pinned read: a stale revision, no document or a zero limit is refused.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("References")
    case.mutate("column.create", document, name="Bump")
    ahead = str(int(case.revisions[document]) + 1)
    error = case.failure("reference.list", {"document_id": document, "expected_revision": ahead})
    case.assertEqual(error["code"], "stale_revision", error)
    case.assertEqual(error["details"]["revision"], case.revisions[document])
    error = case.failure(
        "reference.list", {"document_id": "document_absent", "expected_revision": "0"}
    )
    case.assertEqual(error["code"], "document_not_found", error)
    error = case.failure(
        "reference.list",
        {"document_id": document, "expected_revision": case.revisions[document], "limit": 0},
    )
    case.assertEqual(error["code"], case.schema_code(), error)
    case.assertEqual(_references(case, document)["total"], 0)


@acceptance_case
def reference_column_never_renders(case: NativeAcceptance) -> None:
    """A scene renders the same bytes with and without its reference column (PRD-14 #4).

    Turning the column's preview on makes it artwork and the render changes, so the equality
    is the flag's doing and not an empty image.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document, _level, _column = case.populated_scene()
    before = _render(case, document, 0)
    source = case.inputs / "refs-render"
    _files(source, {"wash.png": 120}, size=(SIZE, SIZE))
    imported = _reference(
        case,
        document,
        source_directory=str(source),
        file_names=["wash.png"],
        name="Wash",
        reference_opacity=255,
        frame_count=25,
    )
    case.assertEqual(_render(case, document, 0), before)
    column = imported["exposure"]["column_id"]
    case.mutate("column.update", document, column_id=column, preview_visible=True)
    case.assertNotEqual(_render(case, document, 0), before)


@acceptance_case
def snapshot_import_without_pureref(case: NativeAcceptance) -> None:
    """Import an exported PureRef snapshot folder; PureRef is never started (PRD-14 #2).

    Members keep their exported sizes, labels and export names go into the intake record,
    and a reference column shows the board overview.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Board")
    source = case.inputs / "board"
    _snapshot(source, BOARD)
    report = case.success("intake.preflight", _snapshot_params(document, source))
    case.assertEqual((report["selection"], report["source_kind"]), ("snapshot", "pureref_snapshot"))
    case.assertEqual(report["snapshot"]["generation"], GENERATION)
    case.assertEqual(
        [row["name"] for row in report["files"]], ["overview.png", "images/a.png", "images/b.png"]
    )
    case.assertTrue(report["importable"])
    case.assertFalse(report["summary"]["uniform_size"])
    imported = _board_import(
        case,
        document,
        source,
        exposure="reference_column",
        reference_opacity=100,
        frame_count=12,
    )
    numbers = [row["drawing_id"]["number"] for row in imported["drawings"]]
    case.assertEqual(numbers, [1, 2, 3])
    case.assertEqual([row["label"] for row in imported["drawings"]], ["Board overview", "a", "b"])
    level = imported["level"]["level_id"]
    record = _provenance(case, document, level)
    case.assertEqual(record["source_kind"], "pureref_snapshot")
    case.assertEqual(record["snapshot"]["generation"], GENERATION)
    case.assertEqual(record["source_directory"], str(source.resolve()))
    case.assertEqual([row["source_status"] for row in record["sources"]], ["unchanged"] * 3)
    shown = _references(case, document)["references"][0]["shown"][0]
    case.assertEqual((shown["drawing_id"], shown["last_frame"]), (FIRST, 11))


def _manifest_refusal(
    case: NativeAcceptance, document: str, source: Path, code: str, reason: str
) -> None:
    error = case.failure("intake.preflight", _snapshot_params(document, source))
    case.assertEqual((error["code"], error["details"].get("reason")), (code, reason), error)


@acceptance_case
def snapshot_path_grammar(case: NativeAcceptance) -> None:
    """A manifest naming an unsafe path, a bad version or a wrong shape is refused (PRD-14 F4).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Grammar")
    source = case.inputs / "grammar"
    manifest = _snapshot(source, {"overview.png": (10, (4, 4)), "images/a.png": (50, (4, 4))})
    path = source / "manifest.json"

    def refuse(items: list[Any] | None, code: str, reason: str, **changes: Any) -> None:
        body = {**manifest, **changes}
        if items is not None:
            body["items"] = items
        _write(path, json.dumps(body).encode())
        _manifest_refusal(case, document, source, code, reason)

    overview = {"file": "overview.png", "label": "Board overview"}
    for bad in (
        "../x.png",
        "images/../x.png",
        "/etc/x.png",
        "images/sub/x.png",
        "images/x.jpg",
        "images\\x.png",
        "images/",
        "other/x.png",
    ):
        refuse([overview, {"file": bad, "label": "x"}], "invalid_asset", "manifest_item_path")
    refuse([{"file": "images/a.png", "label": "a"}], "invalid_asset", "manifest_overview")
    refuse(
        [overview, {"file": "images/a.png"}, {"file": "images/A.png"}],
        "invalid_asset",
        "manifest_item_repeated",
    )
    refuse([overview, {"file": "images/a.png", "label": 5}], "invalid_asset", "manifest_item_label")
    refuse(
        [overview, {"file": "images/a.png", "label": "x" * 256}],
        "invalid_asset",
        "manifest_item_label",
    )
    refuse([], "invalid_asset", "manifest_items")
    refuse(None, "unsupported_format", "manifest_version", version=2)
    refuse(None, "invalid_asset", "manifest_generation", generation="../evil")
    refuse(None, "invalid_asset", "manifest_generation", generation="import-")
    _write(path, b"[1, 2]")
    _manifest_refusal(case, document, source, "invalid_asset", "manifest_json")
    _write(path, b" " * (16 * 1024 * 1024 + 1))
    error = case.failure("intake.preflight", _snapshot_params(document, source))
    case.assertEqual(
        (error["code"], error["details"]["limit"]), ("resource_limit", "manifest_bytes")
    )
    path.unlink()
    _manifest_refusal(case, document, source, "not_found", "manifest_missing")
    case.assertEqual(_level_names(case, document), [])


@acceptance_case(
    worker_only="needs --test-write-fault intake:manifest_moving, which the adapter never passes"
)
def snapshot_moving_manifest_conflict(case: NativeAcceptance) -> None:
    """A manifest that never holds still across readings is revision_conflict (PRD-14 F5).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    from mcp_failure_cases import _fault_worker

    _fault_worker(case, "manifest-moving", "--test-write-fault", "intake:manifest_moving")
    document = case.create("Moving")
    source = case.inputs / "moving"
    _snapshot(source, {"overview.png": (10, (4, 4))})
    _manifest_refusal(case, document, source, "revision_conflict", "manifest_moving")


def _sequence_level(case: NativeAcceptance, document: str, source: Path, **params: Any) -> str:
    _files(source, {"shot.0001.png": 10, "shot.0002.png": 20, "shot.0003.png": 30})
    choices = {"name": "Shot", **params}
    imported = _import(
        case,
        document,
        source_directory=str(source),
        sequence_prefix="shot",
        sequence_extension="png",
        **choices,
    )
    return imported["level"]["level_id"]


def _refresh(
    case: NativeAcceptance, document: str, level: str, policy: str, **params: Any
) -> dict[str, Any]:
    return case.mutate("intake.refresh", document, level_id=level, removed_policy=policy, **params)


@acceptance_case
def refresh_replaces_adds_and_keeps_what_is_exposed(case: NativeAcceptance) -> None:
    """Refresh changes by SHA-256, adds a new frame, and keeps a dropped frame still exposed.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Refresh")
    source = case.inputs / "refresh-seq"
    level = _sequence_level(case, document, source, exposure="new_column", start_frame=0)
    report = case.success(
        "intake.preflight",
        {
            "document_id": document,
            "source_directory": str(source),
            "sequence_prefix": "shot",
            "sequence_extension": "png",
            "name": "Shot",
        },
    )
    digest = report["plan_digest"]
    unchanged = _refresh(case, document, level, "drop", expected_source_digest=digest)
    case.assertEqual(unchanged["outcome"], "unchanged")
    revision = case.revisions[document]
    changed = _write(source / "shot.0002.png", png(size=(4, 4), shade=99, density=None))
    (source / "shot.0003.png").unlink()
    _write(source / "shot.0004.png", png(size=(4, 4), shade=77, density=None))
    stale = case.write_params(
        document,
        {"level_id": level, "removed_policy": "drop", "expected_source_digest": digest},
    )
    error = case.handler_failure("intake.refresh", stale, "source_changed")
    case.assertEqual(case.revisions[document], revision)
    case.assertIn("source_digest", error["details"])
    refreshed = _refresh(case, document, level, "drop")
    case.assertEqual(refreshed["outcome"], "refreshed")
    case.assertEqual([row["name"] for row in refreshed["members_changed"]], ["shot.0002.png"])
    case.assertEqual(refreshed["members_changed"][0]["sha256"], changed)
    case.assertEqual([row["name"] for row in refreshed["added"]], ["shot.0004.png"])
    case.assertEqual(refreshed["removed"], [])
    case.assertEqual(
        [(row["name"], row["reason"]) for row in refreshed["kept"]], [("shot.0003.png", "in_use")]
    )
    numbers = [row["number"] for row in refreshed["level"]["drawings"]]
    case.assertEqual(numbers, [1, 2, 3, 4])
    record = _provenance(case, document, level)
    case.assertEqual(record["copies"], 4)
    sha = {row["name"]: row["sha256"] for row in record["sources"]}
    case.assertEqual(sha["shot.0002.png"], changed)
    case.assertEqual(_refresh(case, document, level, "drop")["outcome"], "unchanged")


@acceptance_case
def refresh_drops_an_unexposed_member_under_drop_only(case: NativeAcceptance) -> None:
    """A removed member nothing exposes is dropped by `drop` and kept by `keep` (PRD-14 F6).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Dropping")
    source = case.inputs / "refresh-drop"
    level = _sequence_level(case, document, source)
    (source / "shot.0003.png").unlink()
    kept = _refresh(case, document, level, "keep")
    case.assertEqual(kept["removed"], [])
    case.assertEqual([row["reason"] for row in kept["kept"]], ["policy_keep"])
    dropped = _refresh(case, document, level, "drop")
    case.assertEqual(dropped["outcome"], "refreshed")
    case.assertEqual([row["name"] for row in dropped["removed"]], ["shot.0003.png"])
    case.assertEqual([row["number"] for row in dropped["level"]["drawings"]], [1, 2])
    record = _provenance(case, document, level)
    case.assertEqual((record["total_sources"], record["copies"]), (2, 2))


@acceptance_case
def refresh_failure_keeps_previous(case: NativeAcceptance) -> None:
    """A changed source that cannot be read changes nothing (PRD-14 F1).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Keeping")
    source = case.inputs / "refresh-bad"
    level = _sequence_level(case, document, source)
    before = _provenance(case, document, level)
    good = png(size=(4, 4), shade=99, density=None)
    _write(source / "shot.0001.png", good)
    _write(source / "shot.0002.png", good[: len(good) * 6 // 10])
    request = case.write_params(document, {"level_id": level, "removed_policy": "drop"})
    case.handler_failure("intake.refresh", request, "invalid_asset")
    after = _provenance(case, document, level)
    case.assertEqual(
        [row["sha256"] for row in after["sources"]], [row["sha256"] for row in before["sources"]]
    )
    case.assertEqual(after["copies"], before["copies"])


@acceptance_case
def refresh_failure_leaves_the_shown_member_unchanged(case: NativeAcceptance) -> None:
    """A refresh that fails changes nothing reference.list shows (PRD-14 #3).

    There is no cancel: intake.refresh is one synchronous call, applied whole or refused whole,
    so the failure is the only way a refresh ends without a new manifest.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Shown")
    source = case.inputs / "refresh-shown"
    _files(source, {"shot.0001.png": 10, "shot.0002.png": 20, "shot.0003.png": 30})
    imported = _reference(
        case,
        document,
        source_directory=str(source),
        sequence_prefix="shot",
        sequence_extension="png",
        name="Shot",
    )
    level = imported["level"]["level_id"]
    before = _references(case, document)
    row = before["references"][0]
    case.assertEqual(row["column_id"], imported["exposure"]["column_id"])
    case.assertEqual(row["shown"][0]["drawing_id"], FIRST)
    good = png(size=(4, 4), shade=99, density=None)
    _write(source / "shot.0001.png", good)
    _write(source / "shot.0002.png", good[: len(good) * 6 // 10])
    request = case.write_params(document, {"level_id": level, "removed_policy": "drop"})
    case.handler_failure("intake.refresh", request, "invalid_asset")
    after = _references(case, document)
    case.assertEqual(after["references"], before["references"])
    case.assertEqual(after["total"], before["total"])


@acceptance_case
def refresh_from_a_stale_revision_is_refused_after_a_first_refresh(case: NativeAcceptance) -> None:
    """Two refreshes of one level from one reading: the second is revision_conflict (PRD-14 F4).

    The first refresh moves the revision; the second quotes the revision both read, is refused
    and leaves the level as the first made it.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Twice")
    source = case.inputs / "refresh-twice"
    level = _sequence_level(case, document, source)
    changed = _write(source / "shot.0002.png", png(size=(4, 4), shade=99, density=None))
    read = case.revisions[document]
    first = _refresh(case, document, level, "drop")
    case.assertEqual(first["outcome"], "refreshed")
    case.assertNotEqual(case.revisions[document], read)
    second = {
        "document_id": document,
        "expected_revision": read,
        "operation_id": "refresh-from-the-same-reading",
        "level_id": level,
        "removed_policy": "drop",
    }
    case.handler_failure("intake.refresh", second, "revision_conflict")
    record = _provenance(case, document, level)
    case.assertEqual(record["copies"], 3)
    sha = {row["name"]: row["sha256"] for row in record["sources"]}
    case.assertEqual(sha["shot.0002.png"], changed)
    case.assertEqual(_refresh(case, document, level, "drop")["outcome"], "unchanged")


@acceptance_case(
    worker_only="needs --test-write-fault intake:manifest_moving, which the adapter never passes"
)
def refresh_moving_manifest_conflict(case: NativeAcceptance) -> None:
    """A manifest that never holds still makes intake.refresh revision_conflict (PRD-14 F4).

    The fault is armed for the write named refresh-moving only, so the import that made the
    level read its manifest once and a refresh under another name finds it unchanged.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    from mcp_failure_cases import _fault_worker

    _fault_worker(
        case,
        "refresh-moving",
        "--test-write-fault",
        "intake:manifest_moving",
        "--test-fault-operation",
        "refresh-moving",
    )
    document = case.create("Moving refresh")
    source = case.inputs / "moving-refresh"
    _snapshot(source, BOARD)
    level = _board_import(case, document, source)["level"]["level_id"]
    case.assertEqual(_refresh(case, document, level, "drop")["outcome"], "unchanged")
    request = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        "operation_id": "refresh-moving",
        "level_id": level,
        "removed_policy": "drop",
    }
    error = case.handler_failure("intake.refresh", request, "revision_conflict")
    case.assertEqual(error["details"]["reason"], "manifest_moving")


@acceptance_case
def absent_source_changes_nothing(case: NativeAcceptance) -> None:
    """A source folder that is gone is not_found; a linked level has nothing to refresh (F5).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Absent")
    source = case.inputs / "refresh-gone"
    level = _sequence_level(case, document, source)
    linked_source = case.inputs / "refresh-linked"
    linked = _sequence_level(case, document, linked_source, storage="link", name="Linked")
    request = case.write_params(document, {"level_id": linked, "removed_policy": "keep"})
    error = case.handler_failure("intake.refresh", request, "invalid_params")
    case.assertEqual(error["details"]["reason"], "storage_link")
    shutil.rmtree(source)
    request = case.write_params(document, {"level_id": level, "removed_policy": "drop"})
    case.handler_failure("intake.refresh", request, "not_found")
    case.assertEqual(_provenance(case, document, level)["copies"], 3)


@acceptance_case
def renamed_member_is_removed_and_added(case: NativeAcceptance) -> None:
    """A snapshot member renamed in a new generation is one removal and one addition (F4).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Renamed")
    source = case.inputs / "renamed"
    _snapshot(source, BOARD)
    level = _board_import(case, document, source)["level"]["level_id"]
    renamed = {
        "overview.png": BOARD["overview.png"],
        "images/c.png": BOARD["images/a.png"],
        "images/b.png": BOARD["images/b.png"],
    }
    _snapshot(source, renamed, generation="import-ef34ab")
    shutil.rmtree(source / GENERATION)
    refreshed = _refresh(case, document, level, "drop")
    case.assertEqual(refreshed["outcome"], "refreshed")
    case.assertEqual([row["name"] for row in refreshed["added"]], ["images/c.png"])
    case.assertEqual([row["name"] for row in refreshed["removed"]], ["images/a.png"])
    case.assertEqual(refreshed["members_changed"], [])
    case.assertEqual([row["number"] for row in refreshed["level"]["drawings"]], [1, 3, 4])
    record = _provenance(case, document, level)
    case.assertEqual(record["snapshot"]["generation"], "import-ef34ab")
    case.assertEqual([row["label"] for row in record["sources"]], ["Board overview", "c", "b"])
