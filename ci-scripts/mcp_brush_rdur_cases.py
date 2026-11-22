"""Qualify the journal intents of the brush preset and brush resource writers (R-DUR, W7L-2).

Every brush write into a shared root records, before its first file effect, the intent naming
each file it may change with the revision expected before and planned after. `operation.status`
judges the write from that intent and the files as they are now: a completed write as applied,
a worker killed at its intent as not applied, one killed after its handler as applied.
"""

from __future__ import annotations

import hashlib
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_brush_preset_cases import MYPAINT_BRUSH, abr_file, preset_root, stored
from mcp_case import acceptance_case
from mcp_studio_palette_cases import call, refuse, shared_worker
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

FAULTS = "needs --test-write-fault, which the adapter never passes"
PRESETS = ("brush_presets",)
LIBRARY = ("library",)


def file_revision(path: Path) -> str:
    return "sha256:" + hashlib.sha256(path.read_bytes()).hexdigest()


def _create(revision: str, operation: str) -> dict[str, Any]:
    return {
        "root": "brush_presets",
        "engine": "vector",
        "normalize": True,
        "expected_file_revision": revision,
        "name": "Agent pen",
        "parameters": {"size": {"min": 1, "max": 4}},
        "operation_id": operation,
    }


def _rows(verdict: dict[str, Any]) -> list[tuple[str, str | None, str | None]]:
    return [
        (row["path"], row["expected_revision"], row["planned_revision"])
        for row in verdict["evidence"]["shared_files"]
    ]


def _status(case: NativeAcceptance, worker: Worker, operation: str) -> dict[str, Any]:
    return call(case, worker, "operation.status", {"operation_id": operation})


def _crash(
    case: NativeAcceptance,
    roots: dict[str, Path],
    point: str,
    method: str,
    params: dict[str, Any],
) -> None:
    """Run one write on a worker that crashes at `point`, and wait for it to end."""
    operation = params["operation_id"]
    case.worker.close()
    case.worker = Worker(
        case.executable,
        case.workspace,
        case.inputs,
        case.directory / f"brush-rdur-{operation}.stderr.log",
        shared_roots=roots,
        shared_write=tuple(roots),
        test_arguments=(
            "--test-write-fault",
            f"{point}:crash",
            "--test-fault-operation",
            operation,
        ),
    )
    case.addCleanup(case.worker.close)
    try:
        case.worker.call(method, params)
    except (RuntimeError, TimeoutError):
        pass
    else:
        raise AssertionError(f"the worker survived the {point} crash")
    # The crash ends the process; wait for it so closing it is not a failure.
    case.worker.process.wait(timeout=10)


def _interrupted(case: NativeAcceptance, roots: dict[str, Path], operation: str) -> dict[str, Any]:
    reader = shared_worker(case, roots, tuple(roots))
    answer = _status(case, reader, operation)
    reader.close()
    case.assertEqual(answer["state"], "interrupted", answer)
    return answer["verdict"]


@acceptance_case
def brush_writes_record_their_intents(case: NativeAcceptance) -> None:
    """A completed preset replacement and ABR tip import report, from their intents, every
    file they planned at its planned revision (W7L-2)."""
    root = preset_root(case, ("brush_vector.txt",))
    library = case.directory / "rdur-library"
    library.mkdir()
    roots = {"brush_presets": root, "library": library}
    worker = shared_worker(case, roots, PRESETS + LIBRARY)
    revision = file_revision(root / "brush_vector.txt")
    created = call(case, worker, "brush.preset.create", _create(revision, "rdur-create"))
    answer = _status(case, worker, "rdur-create")
    case.assertEqual(answer["verdict"]["kind"], "applied", answer)
    case.assertEqual(
        _rows(answer["verdict"]),
        [
            ("brush_vector.txt", revision, created["file_revision"]),
            (created["recovery_path"], None, revision),
        ],
    )
    abr = case.inputs / "rdur-tips.abr"
    abr.write_bytes(abr_file())
    params = {"root": "library", "path": str(abr), "operation_id": "rdur-abr"}
    tips = call(case, worker, "brush.tip.import_abr", params)
    answer = _status(case, worker, "rdur-abr")
    case.assertEqual(answer["verdict"]["kind"], "applied", answer)
    case.assertEqual(
        _rows(answer["verdict"]),
        [(item["path"], None, file_revision(library / item["path"])) for item in tips["imported"]],
    )


@acceptance_case(worker_only=FAULTS)
def brush_preset_crash_reports_its_files(case: NativeAcceptance) -> None:
    """A preset replacement killed at its intent is not applied, its staging removed by the
    next worker writing the root; one killed after its handler is applied, the preset file at
    its planned revision (W7L-2)."""
    for point, kind, found in (
        ("journal:shared-intent", "not_applied", ["expected_revision", "absent"]),
        ("journal:handler", "applied", ["planned_revision", "planned_revision"]),
    ):
        root = case.directory / f"presets-{point.split(':')[1]}"
        root.mkdir()
        (root / "brush_vector.txt").write_bytes(stored("brush_vector.txt"))
        revision = file_revision(root / "brush_vector.txt")
        operation = "preset-" + point.split(":")[1]
        roots = {"brush_presets": root}
        _crash(case, roots, point, "brush.preset.create", _create(revision, operation))
        verdict = _interrupted(case, roots, operation)
        case.assertEqual(verdict["kind"], kind, verdict)
        rows = verdict["evidence"]["shared_files"]
        case.assertEqual([row["found"] for row in rows], found, rows)
        case.assertEqual(
            (rows[0]["path"], rows[0]["expected_revision"]), ("brush_vector.txt", revision)
        )
        case.assertTrue(rows[1]["path"].startswith(".groundzero-recovery/"), rows)
        now = file_revision(root / "brush_vector.txt")
        case.assertEqual(now, rows[0]["planned_revision"] if kind == "applied" else revision)
        if kind == "not_applied":
            staged = verdict["evidence"]["staging_removed"]
            case.assertEqual(len(staged), 1, staged)
            case.assertRegex(staged[0]["path"], r"^\.groundzero-stage-[0-9a-f-]{36}$")
        case.assertEqual(list(root.glob(".groundzero-stage-*")), [])


@acceptance_case(worker_only=FAULTS)
def brush_resource_crash_reports_its_files(case: NativeAcceptance) -> None:
    """A resource import killed after its handler is applied; an ABR import killed at its
    intent names every tip it would publish, none published (W7L-2)."""
    library = case.directory / "rdur-library"
    library.mkdir()
    roots = {"library": library}
    pen = case.inputs / "rdur-pen.myb"
    pen.write_text(MYPAINT_BRUSH)
    params = {"root": "library", "kind": "mypaint_brush", "path": str(pen)}
    _crash(
        case,
        roots,
        "journal:handler",
        "brush.resource.import",
        {**params, "operation_id": "rdur-pen"},
    )
    verdict = _interrupted(case, roots, "rdur-pen")
    case.assertEqual(verdict["kind"], "applied", verdict)
    case.assertEqual(_rows(verdict), [("mypaint brushes/rdur-pen.myb", None, file_revision(pen))])
    abr = case.inputs / "rdur-tips.abr"
    abr.write_bytes(abr_file())
    params = {"root": "library", "path": str(abr), "operation_id": "rdur-abr"}
    _crash(case, roots, "journal:shared-intent", "brush.tip.import_abr", params)
    verdict = _interrupted(case, roots, "rdur-abr")
    case.assertEqual(verdict["kind"], "not_applied", verdict)
    rows = verdict["evidence"]["shared_files"]
    case.assertEqual(
        [(row["path"], row["found"]) for row in rows],
        [("brushtips/tip_001.png", "absent"), ("brushtips/tip_002.png", "absent")],
    )
    case.assertEqual(list(library.glob("brushtips/*")), [])


@acceptance_case(worker_only=FAULTS)
def brush_preset_lock_of_a_crashed_writer_is_reclaimed(case: NativeAcceptance) -> None:
    """A preset writer killed while holding the presets root's lock leaves it; the next writer
    on the same root reclaims it from the dead holder and writes, and the lock goes (W7L-3)."""
    root = case.directory / "presets-lock"
    root.mkdir()
    (root / "brush_vector.txt").write_bytes(stored("brush_vector.txt"))
    revision = file_revision(root / "brush_vector.txt")
    roots = {"brush_presets": root}
    _crash(case, roots, "journal:shared-intent", "brush.preset.create", _create(revision, "held"))
    case.assertTrue((root / ".groundzero.lock").is_file())
    writer = shared_worker(case, roots, PRESETS)
    created = call(case, writer, "brush.preset.create", _create(revision, "after-crash"))
    case.assertEqual(created["file_revision_before"], revision)
    case.assertEqual(file_revision(root / "brush_vector.txt"), created["file_revision"])
    case.assertFalse((root / ".groundzero.lock").exists())


@acceptance_case(worker_only=FAULTS)
def brush_resource_failed_staging_leaves_nothing(case: NativeAcceptance) -> None:
    """A resource import whose staging fails is refused io_error and leaves no staged file in
    the Library root; the same import then succeeds (W7L-4)."""
    library = case.directory / "stage-library"
    library.mkdir()
    pen = case.inputs / "stage-pen.myb"
    pen.write_text(MYPAINT_BRUSH)
    params = {"root": "library", "kind": "mypaint_brush", "path": str(pen)}
    worker = Worker(
        case.executable,
        case.workspace,
        case.inputs,
        case.directory / "brush-stage-fault.stderr.log",
        shared_roots={"library": library},
        shared_write=LIBRARY,
        test_arguments=("--test-write-fault", "brush:stage", "--test-fault-operation", "staged"),
    )
    case.addCleanup(worker.close)
    refuse(case, worker, "brush.resource.import", {**params, "operation_id": "staged"}, "io_error")
    case.assertEqual([path.name for path in library.rglob("*") if path.is_file()], [])
    imported = call(case, worker, "brush.resource.import", {**params, "operation_id": "again"})
    case.assertEqual(imported["path"], "mypaint brushes/stage-pen.myb")
    case.assertEqual(
        sorted(path.name for path in library.rglob("*") if path.is_file()), ["stage-pen.myb"]
    )
