"""Relink and make-local (PRD-07, W7 LC-4): cast.relink.probe, cast.level.relink, make_local."""

from __future__ import annotations

import hashlib
import os
import shutil
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_intake_cases import png
from mcp_rig_cases import _column, _level, _square

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

CRASH_MARKER = b"GROUNDZERO-TEST-CRASH"
ZERO_DIGEST = "0" * 64


def _write(path: Path, data: bytes) -> str:
    """Write a file, move its modified time ahead so a rewrite is never in the same tick."""
    before = path.stat().st_mtime if path.exists() else None
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    if before is not None:
        os.utime(path, (before + 10, before + 10))
    return hashlib.sha256(data).hexdigest()


def _images(
    directory: Path, shades: dict[str, int], size: tuple[int, int] = (4, 4)
) -> dict[str, str]:
    """Write PNG files whose pixels depend on their shade; return each file's SHA-256."""
    return {
        name: _write(directory / name, png(size=size, shade=shade, density=None))
        for name, shade in shades.items()
    }


def _sequence(directory: Path, prefix: str, numbers: dict[int, int]) -> dict[str, str]:
    """Write <prefix>.<number>.png for each number with its shade; return the SHA-256 by name."""
    return _images(
        directory, {f"{prefix}.{number:04d}.png": shade for number, shade in numbers.items()}
    )


def _tree(directory: Path) -> dict[str, tuple[str, float]]:
    """Every file under a folder with its hash and modified time: what a read must not change."""
    return {
        str(path.relative_to(directory)): (
            hashlib.sha256(path.read_bytes()).hexdigest(),
            path.stat().st_mtime,
        )
        for path in sorted(directory.rglob("*"))
        if path.is_file()
    }


def _import(
    case: NativeAcceptance, document: str, directory: Path, name: str, **selection: Any
) -> str:
    imported = case.mutate(
        "intake.import",
        document,
        source_directory=str(directory),
        name=name,
        storage=selection.pop("storage", "copy"),
        on_existing="refuse",
        dpi_policy="value",
        dpi=120,
        exposure="none",
        **selection,
    )
    return imported["level"]["level_id"]


def _probe(
    case: NativeAcceptance, document: str, level: str, directory: Path, **selection: Any
) -> tuple[str, dict[str, Any]]:
    """Start a relink probe, wait for it and return its job id and its result."""
    started = case.mutate(
        "cast.relink.probe",
        document,
        level_id=level,
        source_directory=str(directory),
        **selection,
    )
    case.assertEqual(started["kind"], "relink_probe")
    case.assertEqual(started["lane"], "analysis")
    final = case.wait_job(started["job_id"])
    case.assertEqual(final["status"], "completed", final)
    return started["job_id"], case.success("job.result", {"job_id": started["job_id"]})


def _relink(
    case: NativeAcceptance, document: str, level: str, job: str, report: dict[str, Any]
) -> dict[str, Any]:
    return case.mutate(
        "cast.level.relink",
        document,
        level_id=level,
        probe_job_id=job,
        probe_digest=report["probe_digest"],
    )


def _relink_refused(
    case: NativeAcceptance,
    document: str,
    code: str,
    level: str,
    job: str,
    digest: str,
) -> dict[str, Any]:
    request = case.write_params(
        document, {"level_id": level, "probe_job_id": job, "probe_digest": digest}
    )
    error = case.failure("cast.level.relink", request)
    case.assertEqual(error["code"], code, error)
    return error


def _numbers(case: NativeAcceptance, document: str, level: str) -> list[int]:
    inspected = case.success("level.inspect", {"document_id": document, "level_id": level})
    return [item["number"] for item in inspected["drawings"]]


def _provenance(case: NativeAcceptance, document: str, level: str) -> dict[str, Any]:
    return case.success("intake.provenance", {"document_id": document, "level_id": level})


def _numbers_of(ids: list[dict[str, Any]]) -> list[int]:
    return [item["number"] for item in ids]


def _revision(case: NativeAcceptance, document: str) -> str:
    documents = case.success("automation.list_documents", {})["documents"]
    return next(item["revision"] for item in documents if item["document_id"] == document)


def _probe_folders(case: NativeAcceptance) -> list[Path]:
    """The private folders of relink probes under the worker's workspace."""
    return sorted(case.workspace.rglob("relink-probe-*"))


def _pli_source(case: NativeAcceptance, name: str) -> Path:
    """A folder holding ink.pli, a two-drawing vector level another document saved."""
    maker = case.create(f"Maker {name}")
    ink = _level(case, maker, "Ink", 2)
    _square(case, maker, ink, (0, 0))
    saved = case.mutate("scene.save_copy", maker, directory=str(case.workspace / f"{name}-maker"))
    source = case.inputs / f"{name}-source"
    source.mkdir()
    shutil.copy(Path(saved["package_directory"]) / "assets" / "level-0.pli", source / "ink.pli")
    return source


@acceptance_case
def relink_probe_then_relink(case: NativeAcceptance) -> None:
    """Probe a replacement sequence, then relink: covered, dropped and added drawings (PRD-07 #1).

    The level keeps its handle, name, tags, folder and exposures; its drawings become the
    source's; the intake record names the new source; the input root is not touched; a package
    keeps all of it.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Relink")
    old = case.inputs / "relink-old"
    _images(old, {"a.png": 10, "b.png": 20, "c.png": 30})
    level = _import(case, document, old, "Art", file_names=["a.png", "b.png", "c.png"])
    _column(case, document, "Col", level, [1, 2])
    case.mutate("cast.levels.update", document, level_ids=[level], tags=["Hero"])
    new = case.inputs / "relink-new"
    digests = _sequence(new, "scan", {1: 110, 2: 120, 4: 140})
    tree = _tree(new)
    job, report = _probe(
        case, document, level, new, sequence_prefix="scan", sequence_extension="png"
    )
    case.assertEqual(_numbers_of(report["covered"]), [1, 2])
    case.assertEqual(_numbers_of(report["unexposed_missing"]), [3])
    case.assertEqual(_numbers_of(report["added"]), [4])
    case.assertEqual(report["exposed_missing"], [])
    case.assertEqual(report["blockers"], [])
    case.assertEqual((report["type_match"], report["source_type"]), (True, "raster"))
    case.assertEqual(report["size"]["same"], True)
    case.assertEqual({item["name"]: item["sha256"] for item in report["sources"]}, digests)
    case.assertEqual(len(report["probe_digest"]), 64)
    case.assertEqual(_numbers(case, document, level), [1, 2, 3])
    expected = case.revisions[document]
    relinked = _relink(case, document, level, job, report)
    case.assertTrue(relinked["changed"])
    case.assertEqual(_numbers_of(relinked["drawings_replaced"]), [1, 2])
    case.assertEqual(_numbers_of(relinked["drawings_dropped"]), [3])
    case.assertEqual(_numbers_of(relinked["drawings_added"]), [4])
    case.assertTrue(relinked["previous_sources"]["recorded"])
    case.assertEqual(
        [item["name"] for item in relinked["previous_sources"]["sources"]],
        ["a.png", "b.png", "c.png"],
    )
    case.assertEqual(_numbers(case, document, level), [1, 2, 4])
    row = next(
        item
        for item in case.success(
            "cast.organization",
            {"document_id": document, "expected_revision": case.revisions[document]},
        )["levels"]
        if item["level_id"] == level
    )
    case.assertEqual((row["name"], row["tags"]), ("Art", ["Hero"]))
    record = _provenance(case, document, level)
    case.assertEqual((record["storage"], record["level_path"]), ("copy", "private_store"))
    case.assertEqual(record["source_directory"], new.resolve().as_posix())
    case.assertEqual({item["name"]: item["sha256"] for item in record["sources"]}, digests)
    case.assertEqual(record["relinked_from"]["at_revision"], expected)
    case.assertEqual(record["relinked_from"]["source_directory"], new.resolve().as_posix())
    case.assertIsNone(record["made_local"])
    case.assertEqual(_tree(new), tree)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "relink-pkg"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    summary = case.success("scene.summary", {"document_id": reopened})
    again = next(item for item in summary["levels"] if item["name"] == "Art")
    case.assertEqual(_numbers(case, reopened, again["level_id"]), [1, 2, 4])
    kept = _provenance(case, reopened, again["level_id"])
    case.assertEqual(kept["relinked_from"]["at_revision"], expected)


@acceptance_case
def relink_vector_level_from_pli(case: NativeAcceptance) -> None:
    """Relink a vector level from a .pli another document saved; a raster level cannot (PRD-07 #1).

    The probe reports the palette and the drawings of the .pli in a contained helper; a source
    of the wrong type is a `type_change` blocker and `incompatible_level` at the relink.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    source = _pli_source(case, "pli")
    document = case.create("Target")
    target = _level(case, document, "Target", 3)
    _column(case, document, "Col", target, [1, 2])
    job, report = _probe(case, document, target, source, file_names=["ink.pli"])
    case.assertEqual(report["source_type"], "vector")
    case.assertEqual(_numbers_of(report["covered"]), [1, 2])
    case.assertEqual(_numbers_of(report["unexposed_missing"]), [3])
    case.assertEqual(report["blockers"], [])
    case.assertTrue(report["palette"]["present"])
    case.assertTrue(report["palette"]["admitted"])
    case.assertEqual(report["size"]["level"], None)
    relinked = _relink(case, document, target, job, report)
    case.assertEqual(_numbers_of(relinked["drawings_dropped"]), [3])
    case.assertEqual(_numbers(case, document, target), [1, 2])
    raster = case.create("Raster")
    pictures = case.inputs / "pli-raster"
    _images(pictures, {"r.png": 40})
    level = _import(case, raster, pictures, "Pic", file_names=["r.png"])
    wrong, mismatch = _probe(case, raster, level, source, file_names=["ink.pli"])
    case.assertFalse(mismatch["type_match"])
    case.assertEqual([item["code"] for item in mismatch["blockers"]][:1], ["type_change"])
    _relink_refused(case, raster, "incompatible_level", level, wrong, mismatch["probe_digest"])
    case.assertEqual(_numbers(case, raster, level), [1])


@acceptance_case
def relink_refuses_missing_exposed_drawing(case: NativeAcceptance) -> None:
    """A source that lacks a drawing a sheet shows is a blocker and the level is untouched (F2).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Missing")
    old = case.inputs / "missing-old"
    _images(old, {"a.png": 10, "b.png": 20, "c.png": 30})
    level = _import(case, document, old, "Art", file_names=["a.png", "b.png", "c.png"])
    _column(case, document, "Col", level, [1, 2, 3])
    new = case.inputs / "missing-new"
    _images(new, {"a.png": 70, "b.png": 80})
    job, report = _probe(case, document, level, new, file_names=["a.png", "b.png"])
    case.assertEqual(_numbers_of(report["exposed_missing"]), [3])
    case.assertEqual([item["code"] for item in report["blockers"]], ["exposed_missing"])
    before = case.revisions[document]
    _relink_refused(case, document, "missing_drawing", level, job, report["probe_digest"])
    case.assertEqual(_revision(case, document), before)
    case.assertEqual(_numbers(case, document, level), [1, 2, 3])


@acceptance_case
def relink_refuses_changed_copy_and_document(case: NativeAcceptance) -> None:
    """A relink applies only the probe of the current revision, with its copies and digest (F3).

    A write after the probe is `revision_conflict` (scope plan); a private copy that no longer
    matches its hash is `artifacts_unavailable`; a digest that is not the probe's is refused.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Changed")
    old = case.inputs / "changed-old"
    _images(old, {"a.png": 10, "b.png": 20})
    level = _import(case, document, old, "Art", file_names=["a.png", "b.png"])
    new = case.inputs / "changed-new"
    _images(new, {"a.png": 60, "b.png": 70})
    job, report = _probe(case, document, level, new, file_names=["a.png", "b.png"])
    error = _relink_refused(case, document, "invalid_params", level, job, ZERO_DIGEST)
    case.assertEqual(error["details"]["reason"], "probe_digest")
    copies = [path for folder in _probe_folders(case) for path in folder.glob("a.png")]
    case.assertEqual(len(copies), 1)
    kept = copies[0].read_bytes()
    copies[0].write_bytes(kept[:-1] + bytes([kept[-1] ^ 1]))
    error = _relink_refused(
        case, document, "artifacts_unavailable", level, job, report["probe_digest"]
    )
    case.assertEqual(error["details"]["reason"], "copy_changed")
    copies[0].write_bytes(kept)
    case.mutate("level.rename", document, level_id=level, name="Renamed")
    error = _relink_refused(case, document, "revision_conflict", level, job, report["probe_digest"])
    case.assertEqual(error["details"]["scope"], "plan")
    case.assertEqual(_numbers(case, document, level), [1, 2])
    _relink_refuses_changed_level_copy(case)


def _relink_refuses_changed_level_copy(case: NativeAcceptance) -> None:
    """A .pli copy that still decodes but no longer matches its hash is not relinked."""
    document = case.create("Changed level")
    target = _level(case, document, "Target", 2)
    job, report = _probe(
        case, document, target, _pli_source(case, "changed"), file_names=["ink.pli"]
    )
    copies = [path for folder in _probe_folders(case) for path in folder.glob("ink.pli")]
    case.assertEqual(len(copies), 1)
    kept = copies[0].read_bytes()
    changed = kept.replace(b"Marker", b"Marked")
    case.assertNotEqual(changed, kept, "the palette's style name is in the copy")
    copies[0].write_bytes(changed)
    error = _relink_refused(
        case, document, "artifacts_unavailable", target, job, report["probe_digest"]
    )
    case.assertEqual(error["details"]["reason"], "copy_changed")
    copies[0].write_bytes(kept)
    _relink(case, document, target, job, report)


@acceptance_case
def relink_probe_cancel_leaves_nothing(case: NativeAcceptance) -> None:
    """A canceled probe leaves no private folder and no plan to apply (PRD-07 F4).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Cancel")
    old = case.inputs / "cancel-old"
    _images(old, {"a.png": 10})
    level = _import(case, document, old, "Art", file_names=["a.png"])
    large = case.inputs / "cancel-large"
    large.mkdir()
    names = [f"p{index:03d}.png" for index in range(256)]
    for name in names:
        with (large / name).open("wb") as handle:
            handle.truncate(3 * 1024 * 1024)
    before = case.revisions[document]
    started = case.mutate(
        "cast.relink.probe", document, level_id=level, source_directory=str(large), file_names=names
    )
    canceled = case.success("job.cancel", case.write_params(None, {"job_id": started["job_id"]}))
    final = case.wait_job(started["job_id"])
    case.assertIn(final["status"], {"canceled", "completed", "failed"}, canceled)
    if final["status"] == "canceled":
        case.assertEqual(_probe_folders(case), [])
        error = case.failure("job.result", {"job_id": started["job_id"]})
        case.assertEqual(error["code"], "result_unavailable", error)
        _relink_refused(case, document, "result_unavailable", level, started["job_id"], ZERO_DIGEST)
    case.assertEqual(_revision(case, document), before)
    case.assertEqual(_numbers(case, document, level), [1])


@acceptance_case
def relink_refuses_locked_column(case: NativeAcceptance) -> None:
    """A level shown by a locked column is not relinked until it is unlocked (PRD-07 F6).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Locked")
    old = case.inputs / "locked-old"
    _images(old, {"a.png": 10, "b.png": 20})
    level = _import(case, document, old, "Art", file_names=["a.png", "b.png"])
    column = _column(case, document, "Col", level, [1, 2])
    new = case.inputs / "locked-new"
    _images(new, {"a.png": 90, "b.png": 100})
    case.mutate("column.update", document, column_id=column["column_id"], locked=True)
    job, report = _probe(case, document, level, new, file_names=["a.png", "b.png"])
    case.assertEqual(report["blockers"], [])
    error = _relink_refused(case, document, "locked", level, job, report["probe_digest"])
    case.assertEqual(error["details"]["column_ids"], [column["column_id"]])
    case.assertEqual(_numbers(case, document, level), [1, 2])
    case.mutate("column.update", document, column_id=column["column_id"], locked=False)
    _relink_refused(case, document, "revision_conflict", level, job, report["probe_digest"])
    again, fresh = _probe(case, document, level, new, file_names=["a.png", "b.png"])
    relinked = _relink(case, document, level, again, fresh)
    case.assertTrue(relinked["changed"])


@acceptance_case
def relink_uses_private_copy_after_source_change(case: NativeAcceptance) -> None:
    """The relink uses the probe's copies even when the source changes or goes (PRD-07 F10).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Private")
    old = case.inputs / "private-old"
    _images(old, {"a.png": 10})
    level = _import(case, document, old, "Art", file_names=["a.png"])
    new = case.inputs / "private-new"
    digests = _images(new, {"a.png": 150})
    job, report = _probe(case, document, level, new, file_names=["a.png"])
    _write(new / "a.png", png(size=(4, 4), shade=222, density=None))
    shutil.rmtree(new)
    _relink(case, document, level, job, report)
    record = _provenance(case, document, level)
    case.assertEqual([item["sha256"] for item in record["sources"]], [digests["a.png"]])
    case.assertEqual(record["level_path"], "private_store")
    case.assertEqual(_numbers(case, document, level), [1])


@acceptance_case
def relink_probe_failure_is_typed(case: NativeAcceptance) -> None:
    """A source that crashes the decoder or is not a level fails the probe by name (P-LC-8).

    A test build's crash marker ends the helper: the job fails `invalid_asset` naming the file
    and the worker keeps serving. A build without the marker answers the file corrupt: a
    completed probe with a `source_corrupt` blocker. Either way the level is untouched.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Crash")
    level = _level(case, document, "Ink", 1)
    source = case.inputs / "crash-source"
    _write(source / "boom.pli", CRASH_MARKER + b"\0" * 64)
    started = case.mutate(
        "cast.relink.probe",
        document,
        level_id=level,
        source_directory=str(source),
        file_names=["boom.pli"],
    )
    final = case.wait_job(started["job_id"])
    if final["status"] == "failed":
        case.assertEqual(final["failure"]["code"], "invalid_asset", final)
        case.assertIn("boom.pli", final["failure"]["message"])
    else:
        report = case.success("job.result", {"job_id": started["job_id"]})
        case.assertEqual([item["code"] for item in report["blockers"]][:1], ["source_corrupt"])
    case.assertEqual(_numbers(case, document, level), [1])
    _write(source / "plain.pli", b"not a level file")
    _job, report = _probe(case, document, level, source, file_names=["plain.pli"])
    case.assertEqual([item["code"] for item in report["blockers"]][:1], ["source_corrupt"])


def _linked(
    case: NativeAcceptance, document: str, name: str, folder: str
) -> tuple[str, Path, dict[str, str]]:
    source = case.inputs / folder
    digests = _sequence(source, "shot", {1: 10, 2: 20, 3: 30})
    level = _import(
        case,
        document,
        source,
        name,
        storage="link",
        sequence_prefix="shot",
        sequence_extension="png",
    )
    return level, source, digests


@acceptance_case
def make_local_keeps_origin_and_switches_ownership(case: NativeAcceptance) -> None:
    """Make a linked level read private copies; the input root is only read (PRD-07 #2, F11).

    Provenance reads `linked_source` before and `private_store` after, the record keeps the
    sources and gains `made_local`, the input root's tree is unchanged, the level keeps its
    drawings when the source is deleted, and a package keeps the record.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Local")
    level, source, digests = _linked(case, document, "Local", "link-keep")
    _column(case, document, "Col", level, [1, 2, 3])
    before = _provenance(case, document, level)
    case.assertEqual((before["storage"], before["level_path"]), ("link", "linked_source"))
    tree = _tree(source)
    expected = case.revisions[document]
    made = case.mutate("cast.level.make_local", document, level_id=level)
    case.assertTrue(made["changed"])
    case.assertEqual(made["previous_storage"], "link")
    case.assertEqual({item["name"]: item["sha256"] for item in made["copied"]}, digests)
    case.assertEqual(made["consumers"]["scope"], "this_document")
    after = _provenance(case, document, level)
    case.assertEqual((after["storage"], after["level_path"]), ("copy", "private_store"))
    case.assertEqual(after["made_local"], {"from": "link", "at_revision": expected})
    case.assertEqual(
        [item["sha256"] for item in after["sources"]],
        [item["sha256"] for item in before["sources"]],
    )
    case.assertEqual(_tree(source), tree)
    case.assertEqual(_numbers(case, document, level), [1, 2, 3])
    again = case.mutate("cast.level.make_local", document, level_id=level)
    case.assertFalse(again["changed"])
    case.assertEqual(again["previous_storage"], "copy")
    shutil.rmtree(source)
    case.assertEqual(_numbers(case, document, level), [1, 2, 3])
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "local-pkg"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    summary = case.success("scene.summary", {"document_id": reopened})
    kept = next(item for item in summary["levels"] if item["name"] == "Local")
    record = _provenance(case, reopened, kept["level_id"])
    case.assertEqual(record["made_local"]["from"], "link")
    case.assertEqual(record["level_path"], "package")
    case.assertEqual(_numbers(case, reopened, kept["level_id"]), [1, 2, 3])
    plain = _revision(case, document)
    nothing = case.mutate("cast.level.make_local", document, level_id=level)
    case.assertFalse(nothing["changed"])
    case.assertEqual(_revision(case, document), plain)


@acceptance_case
def make_local_refuses_changed_source(case: NativeAcceptance) -> None:
    """A linked source that differs from its record by size, time or hash stops the copy (F11).

    Each differing source is listed with its reason; nothing is copied and the level still
    reads the input root.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Stale")
    level, source, _digests = _linked(case, document, "Stale", "link-stale")
    before = case.revisions[document]
    target = source / "shot.0002.png"
    original = target.read_bytes()
    modified = target.stat().st_mtime
    changed = bytearray(original)
    changed[-5] ^= 1
    target.write_bytes(bytes(changed))
    os.utime(target, (modified, modified))
    request = case.write_params(document, {"level_id": level})
    error = case.failure("cast.level.make_local", request)
    case.assertEqual(error["code"], "source_changed", error)
    listed = {item["name"]: item["reason"] for item in error["details"]["sources"]}
    case.assertIn(listed.get("shot.0002.png"), {"sha256", "size_or_modified"})
    _write(target, original)
    os.utime(target, (modified, modified))
    (source / "shot.0003.png").unlink()
    error = case.failure("cast.level.make_local", case.write_params(document, {"level_id": level}))
    case.assertEqual(error["code"], "source_changed", error)
    case.assertEqual(
        {item["name"]: item["reason"] for item in error["details"]["sources"]},
        {"shot.0003.png": "missing"},
    )
    record = _provenance(case, document, level)
    case.assertEqual((record["storage"], record["level_path"]), ("link", "linked_source"))
    case.assertEqual(case.revisions[document], before)
