"""Every version field the worker reads refuses a version it does not know (ARC-14).

A file written by a newer build, or stamped with something that is no version, must be refused
with a declared error and a message that names the versions, never read as the version this
build knows. One case for each field the worker reads from a file:

  scene file `<tnz version>`        newer, unreadable          invalid_scene (cause)
  Library template scene            newer, unreadable          invalid_library_item (cause)
  project file `<version>`          newer                      invalid_project (cause), and
                                                               flagged by project.list
  Library item sidecar `version`    newer, unreadable          invalid_library_item (reason);
                                                               library.list flags it
  package `manifest.json` version   other than 1               invalid_package (reason)
  journal `FORMAT` version          unknown (newer: journal    journal_unavailable (reason)
                                    cases)
  recovery `recovery.ini` version   other than 1               unreadable copy (reason)
  level file versions               PLI newer than 150.1 or    failed level, row names the version
                                    older than 5.5; palette
                                    newer than 71.0            failed level

The other fields the worker reads have their cases beside their code: the SeExpr program
(mcp_seexpr_refusal_cases), the reference snapshot manifest (mcp_reference_cases), the `.tzm`
meta file and the assistance component manifests (their native domain tests) and the live
bridge handshake (the live protocol tests).
"""

from __future__ import annotations

import json
import re
import shutil
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_corpus_compare import CORPUS
from mcp_journal_cases import SCENE, created_scene, journal_directory, restart
from mcp_library_cases import _build_library, _package_scene
from mcp_library_write_cases import _pins, character, library_root, publish_new, writer
from mcp_recovery_cases import COMPLETE, _copy, _list
from mcp_scene_access_cases import _op, discard, host_processes, open_scene, project_id
from mcp_studio_palette_cases import call, refuse, shared_worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

SCENE_VERSION = "71.1"
PROJECT_VERSION = "70.1"
STAMP = re.compile(r' version="[^"]*"')
PROJECT_STAMP = re.compile(r"(<version>\s*)\d+ \d+(\s*</version>)")


def _install(case: NativeAcceptance, name: str) -> Path:
    """Copy one corpus project under the read root, replacing an earlier copy, and return it."""
    target = case.inputs / "corpus" / name
    shutil.rmtree(target, ignore_errors=True)
    shutil.copytree(CORPUS / name, target)
    return target


def _stamped(scene: Path, stamp: str | None) -> None:
    """Rewrite the version attribute of a scene's root tag, or remove it."""
    text = scene.read_text(encoding="utf-8")
    replacement = "" if stamp is None else f' version="{stamp}"'
    changed = STAMP.sub(replacement, text, count=1)
    scene.write_text(changed, encoding="utf-8")


def _refused(
    case: NativeAcceptance, scene: Path, name: str, code: str, **extra: Any
) -> dict[str, Any]:
    """Open a scene read only, require the typed refusal and return the whole error."""
    params = {
        "path": str(scene),
        "project_id": project_id(case, case.worker, name),
        "operation_id": _op(case),
        **extra,
    }
    error = case.failure("scene.open_read_only", params)
    case.assertEqual(error["code"], code, error)
    return error


def _nothing_kept(case: NativeAcceptance) -> None:
    """A refused open leaves no document and no scene host behind."""
    case.assertEqual(case.success("automation.list_documents", {})["documents"], [])
    case.assertEqual(host_processes(case.worker), [])


@acceptance_case
def a_scene_saved_by_a_newer_version_is_refused_and_older_ones_open(case: NativeAcceptance) -> None:
    """A scene stamped newer than 71.1 is refused naming both versions; 71.1 and older open.

    The refusal is the typed invalid_scene with cause newer_version, the scene's version and the
    newest this build reads, and a message that states both. The same scene stamped 71.1, 71.0,
    70.1 and 1.19 opens and reports the version it was stamped with.
    """
    name = "png_pan"
    scene = _install(case, name) / "scenes" / "shot.tnz"
    for stamp in ("71.2", "72.0", "100.1"):
        _stamped(scene, stamp)
        error = _refused(case, scene, name, "invalid_scene")
        details = error["details"]
        case.assertEqual(details["cause"], "newer_version", error)
        case.assertEqual(details["scene_version"], stamp, error)
        case.assertEqual(details["supported_version"], SCENE_VERSION, error)
        case.assertIn(stamp, error["message"])
        case.assertIn(SCENE_VERSION, error["message"])
        _nothing_kept(case)
    for stamp in (SCENE_VERSION, "71.0", "70.1", "1.19"):
        _stamped(scene, stamp)
        opened = open_scene(case, case.worker, scene, project_id(case, case.worker, name))
        case.assertEqual(opened["source"]["scene_version"], stamp, stamp)
        discard(case, case.worker, opened["document_id"])


@acceptance_case
def a_scene_without_a_readable_version_is_refused(case: NativeAcceptance) -> None:
    """A version that is missing, zero or not major.minor is refused as unknown_version.

    The refusal echoes what the file said (bounded) and the newest version this build reads. A
    root tag that is no scene at all is left to the native parser: cause rejected.
    """
    name = "png_pan"
    folder = _install(case, name)
    scene = folder / "scenes" / "shot.tnz"
    original = scene.read_text(encoding="utf-8")
    for stamp in (None, "0.0", "seventy", "71", "71.1.2", "-1.0", "71.1x", ""):
        _stamped(scene, stamp)
        error = _refused(case, scene, name, "invalid_scene")
        details = error["details"]
        case.assertEqual(details["cause"], "unknown_version", (stamp, error))
        case.assertEqual(details["scene_version"], stamp or "", (stamp, error))
        case.assertEqual(details["supported_version"], SCENE_VERSION, error)
        scene.write_text(original, encoding="utf-8")
    scene.write_text(original.replace("<tnz ", "<notascene ", 1), encoding="utf-8")
    error = _refused(case, scene, name, "invalid_scene")
    case.assertEqual(error["details"]["cause"], "rejected", error)
    _nothing_kept(case)


@acceptance_case
def a_project_saved_by_a_newer_version_is_refused(case: NativeAcceptance) -> None:
    """A project file whose version is newer than 70.1 is refused; 70.1 and older open it."""
    name = "png_pan"
    folder = _install(case, name)
    scene = folder / "scenes" / "shot.tnz"
    project = folder / f"{name}_otprj.xml"
    original = project.read_text(encoding="utf-8")
    case.assertTrue(PROJECT_STAMP.search(original), "the corpus project carries no version")
    for major, minor in ((70, 2), (71, 0), (80, 0)):
        text = PROJECT_STAMP.sub(rf"\g<1>{major} {minor}\g<2>", original, count=1)
        project.write_text(text, encoding="utf-8")
        error = _refused(case, scene, name, "invalid_project")
        details = error["details"]
        case.assertEqual(details["cause"], "newer_version", error)
        case.assertEqual(details["project_version"], f"{major}.{minor}", error)
        case.assertEqual(details["supported_version"], PROJECT_VERSION, error)
        case.assertIn(f"{major}.{minor}", error["message"])
        _nothing_kept(case)
    for major, minor in ((70, 1), (70, 0), (60, 3)):
        text = PROJECT_STAMP.sub(rf"\g<1>{major} {minor}\g<2>", original, count=1)
        project.write_text(text, encoding="utf-8")
        opened = open_scene(case, case.worker, scene, project_id(case, case.worker, name))
        discard(case, case.worker, opened["document_id"])


@acceptance_case
def a_package_manifest_of_another_version_is_refused(case: NativeAcceptance) -> None:
    """A package whose manifest names a version other than 1 is refused before the registry.

    The refusal is invalid_package with reason manifest_version, the manifest's version and the
    version this build reads. A copy that was not altered still opens, so the refusals are the
    version's, and nothing is opened by a refused attempt.
    """
    document, _level, _column = case.populated_scene()
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "original"))
    restart(case, "checker")
    before = case.success("automation.list_documents", {})
    for index, version in enumerate((2, 0, 1.5, "1", None, [1]), start=1):
        copy = case.workspace / f"version-{index}"
        shutil.copytree(saved["package_directory"], copy)
        manifest = json.loads((copy / "manifest.json").read_text(encoding="utf-8"))
        manifest["version"] = version
        (copy / "manifest.json").write_text(json.dumps(manifest, indent=4), encoding="utf-8")
        error = case.failure("scene.open", case.write_params(None, {"path": str(copy)}))
        case.assertEqual(error["code"], "invalid_package", (version, error))
        case.assertEqual(error["details"]["reason"], "manifest_version", (version, error))
        case.assertEqual(error["details"]["supported_version"], 1, error)
        if isinstance(version, int | float):
            case.assertEqual(error["details"]["manifest_version"], version, error)
            case.assertIn(str(version), error["message"])
        else:
            case.assertIsNone(error["details"]["manifest_version"], error)
        case.assertEqual(case.success("automation.list_documents", {}), before)
    control = case.workspace / "version-control"
    shutil.copytree(saved["package_directory"], control)
    opened = case.mutate("scene.open", None, path=str(control))
    case.assertTrue(opened["relocated"], opened)


def _format(case: NativeAcceptance, text: str) -> None:
    (journal_directory(case) / "FORMAT").write_text(text, encoding="utf-8")


@acceptance_case
def a_journal_of_an_unknown_format_version_refuses_writes(case: NativeAcceptance) -> None:
    """A FORMAT line with a missing, zero, fractional or non-numeric version is unknown_format.

    Newer versions are newer_format (mcp_journal_cases). An unknown one is never written to and
    reads still answer, the same as a newer one; the journal of version 1 is writable again.
    """
    created_scene(case)
    heads = '{"format":"groundzero-journal"'
    variants = (
        heads + "}",
        heads + ',"version":0}',
        heads + ',"version":-3}',
        heads + ',"version":1.5}',
        heads + ',"version":"1"}',
        heads + ',"version":null}',
    )
    for index, text in enumerate(variants):
        case.worker.close()
        _format(case, text + "\n")
        restart(case, f"unknown-format-{index}")
        journal = case.success("journal.status", {})
        case.assertEqual(
            (journal["available"], journal["state"], journal["unavailable_reason"]),
            (False, "unavailable", "unknown_format"),
            text,
        )
        refused = case.write_params(None, {**SCENE, "name": f"Refused{index}"})
        error = case.failure("scene.create", refused)
        case.assertEqual(error["code"], "journal_unavailable", error)
        case.assertEqual(error["details"]["reason"], "unknown_format", error)
    case.worker.close()
    _format(case, heads + ',"version":1}\n')
    restart(case, "known-format")
    case.assertTrue(case.success("journal.status", {})["available"])
    case.mutate("scene.create", None, **{**SCENE, "name": "Writable"})


def _recovery_folder(root: Path, version: str | None) -> str:
    """A recovery copy whose manifest carries the given version line, or none."""
    folder = _copy(root, COMPLETE)
    manifest = folder / "recovery.ini"
    text = manifest.read_text(encoding="utf-8")
    line = "" if version is None else f"version={version}"
    manifest.write_text(text.replace("version=1", line, 1), encoding="utf-8")
    return folder.name


@acceptance_case
def a_recovery_manifest_of_another_version_is_unreadable(case: NativeAcceptance) -> None:
    """A recovery.ini whose version is not 1 lists as an unreadable copy with its reason.

    Version 1 is the control: the same folder lists as complete.
    """
    for version in ("2", "0", "99", "one", None):
        root = case.inputs / f"recovery-{version}"
        folder = _recovery_folder(root, version)
        row = next(row for row in _list(case, root)["copies"] if row["folder"] == folder)
        case.assertEqual(row["state"], "unreadable", (version, row))
        case.assertEqual(row["details"]["reason"], "manifest_version", (version, row))
        case.assertIsNone(row["scene_file"], row)
    control = case.inputs / "recovery-control"
    folder = _recovery_folder(control, "1")
    row = next(row for row in _list(case, control)["copies"] if row["folder"] == folder)
    case.assertEqual(row["state"], "complete", row)


def _failed_levels(opened: dict[str, Any]) -> list[dict[str, Any]]:
    return [row for row in opened["content"]["unsupported"] if row["reason"] == "level_load_failed"]


def _open_level_variant(case: NativeAcceptance, name: str, change: Any) -> dict[str, Any]:
    """Install a fresh copy of a corpus project, let `change` edit it, and open its scene."""
    folder = _install(case, name)
    change(folder)
    return open_scene(
        case, case.worker, folder / "scenes" / "shot.tnz", project_id(case, case.worker, name)
    )


def _newer_pli(folder: Path) -> None:
    pli = folder / "drawings" / "level-0.pli"
    header = bytearray(pli.read_bytes())
    assert bytes(header[:4]) == b"PLIM", "the corpus vector level is not a PLI file"
    header[4] = 151
    pli.write_bytes(bytes(header))


def _older_pli(folder: Path) -> None:
    pli = folder / "drawings" / "level-0.pli"
    header = bytearray(pli.read_bytes())
    assert bytes(header[:4]) == b"PLIM", "the corpus vector level is not a PLI file"
    header[4], header[5] = 5, 4
    pli.write_bytes(bytes(header))


def _newer_palette(folder: Path) -> None:
    palette = folder / "drawings" / "level-1.tpl"
    text = palette.read_text(encoding="utf-8")
    assert "71 0" in text, "the corpus palette carries no version"
    palette.write_text(text.replace("71 0", "72 0", 1), encoding="utf-8")


@acceptance_case
def a_level_file_of_an_unsupported_format_version_fails_its_level_and_says_so(
    case: NativeAcceptance,
) -> None:
    """A PLI newer or older than the reader knows, or a palette newer than the loader knows,
    fails the level.

    The scene opens; the level's load fails (levels_failed, one level_load_failed row) and the
    row of the vector file names the version the file says and this build does not read (151.0,
    which is newer than 150.1, and 5.4, which is older than 5.5, the oldest the reader reads), and
    the row of the palette names its version (72.0, newer than 71.0). The reader gives each a typed
    error of its own, so none of them is the generic "level reader rejected it". The untouched
    scene opens with no failed level.
    """
    name = "mixed_levels"
    control = _open_level_variant(case, name, lambda folder: None)
    case.assertEqual(control["load"]["levels_failed"], 0, control["load"])
    case.assertEqual(_failed_levels(control), [])
    discard(case, case.worker, control["document_id"])
    vector = _open_level_variant(case, name, _newer_pli)
    case.assertEqual(vector["load"]["levels_failed"], 1, vector["load"])
    rows = _failed_levels(vector)
    case.assertEqual(len(rows), 1, vector["content"])
    case.assertIn("newer version of its format (151.0)", rows[0]["detail"])
    discard(case, case.worker, vector["document_id"])
    older = _open_level_variant(case, name, _older_pli)
    case.assertEqual(older["load"]["levels_failed"], 1, older["load"])
    rows = _failed_levels(older)
    case.assertEqual(len(rows), 1, older["content"])
    case.assertIn("older version of its format (5.4)", rows[0]["detail"])
    discard(case, case.worker, older["document_id"])
    palette = _open_level_variant(case, name, _newer_palette)
    case.assertEqual(palette["load"]["levels_failed"], 1, palette["load"])
    rows = _failed_levels(palette)
    case.assertEqual(len(rows), 1, palette["content"])
    case.assertIn("newer version of its format (72.0)", rows[0]["detail"])
    discard(case, case.worker, palette["document_id"])


def _listed_project(case: NativeAcceptance, name: str) -> dict[str, Any]:
    rows = call(case, case.worker, "project.list", {"limit": 64})["projects"]
    return next(row for row in rows if row["name"] == name)


@acceptance_case
def a_project_of_a_newer_version_is_flagged_by_the_listing_and_refused_by_inspect(
    case: NativeAcceptance,
) -> None:
    """project.list reports the version a project file states and flags a newer one as
    newer_version; project.inspect refuses it as invalid_project naming both versions.

    A project stamped 70.1 and older lists as ok with its version and inspects normally, so the
    refusals are the version's.
    """
    name = "png_pan"
    project = _install(case, name) / f"{name}_otprj.xml"
    original = project.read_text(encoding="utf-8")
    for major, minor in ((70, 2), (71, 0), (80, 0)):
        stamped = PROJECT_STAMP.sub(rf"\g<1>{major} {minor}\g<2>", original, count=1)
        project.write_text(stamped, encoding="utf-8")
        row = _listed_project(case, name)
        case.assertEqual((row["status"], row["version"]), ("newer_version", f"{major}.{minor}"))
        details = refuse(
            case,
            case.worker,
            "project.inspect",
            {"project_id": row["project_id"]},
            "invalid_project",
        )
        case.assertEqual(details["cause"], "newer_version", details)
        case.assertEqual(details["project_version"], f"{major}.{minor}", details)
        case.assertEqual(details["supported_version"], PROJECT_VERSION, details)
    for major, minor in ((70, 1), (70, 0), (60, 3)):
        stamped = PROJECT_STAMP.sub(rf"\g<1>{major} {minor}\g<2>", original, count=1)
        project.write_text(stamped, encoding="utf-8")
        row = _listed_project(case, name)
        case.assertEqual((row["status"], row["version"]), ("ok", f"{major}.{minor}"))
        inspected = call(case, case.worker, "project.inspect", {"project_id": row["project_id"]})
        case.assertEqual(inspected["version"], f"{major}.{minor}", inspected)


@acceptance_case
def a_library_template_scene_of_a_newer_version_is_refused(case: NativeAcceptance) -> None:
    """library.inspect of a template stamped newer than 71.1, or with a stamp that is no
    version, is refused as invalid_library_item naming the version; the same scene stamped
    71.1 inspects.

    The template is parsed in a helper, so the refusal is the helper's, passed on with its cause
    and versions.
    """
    library = case.directory / "library"
    _build_library(case, _package_scene(case), library)
    scene = (library / "templates" / "Rig.tnz").read_text(encoding="utf-8")
    for name, stamp in (("Newer", "72.0"), ("Garbled", "seventy")):
        stamped = STAMP.sub(f' version="{stamp}"', scene, count=1)
        (library / "templates" / f"{name}.tnz").write_text(stamped, encoding="utf-8")
    worker = shared_worker(case, {"library": library})
    call(case, worker, "library.inspect", {"kind": "template", "name": "Rig"})
    newer = worker.call("library.inspect", {"kind": "template", "name": "Newer"})["error"]
    case.assertEqual(newer["code"], "invalid_library_item", newer)
    case.assertEqual(newer["details"]["cause"], "newer_version", newer)
    case.assertEqual(newer["details"]["scene_version"], "72.0", newer)
    case.assertEqual(newer["details"]["supported_version"], SCENE_VERSION, newer)
    case.assertIn("72.0", newer["message"])
    garbled = refuse(
        case,
        worker,
        "library.inspect",
        {"kind": "template", "name": "Garbled"},
        "invalid_library_item",
    )
    case.assertEqual(garbled["cause"], "unknown_version", garbled)
    case.assertEqual(garbled["scene_version"], "seventy", garbled)


def _versioned_sidecar(name: str, version: str | None) -> str:
    attribute = "" if version is None else f' version="{version}"'
    return (
        f'<?xml version="1.0"?><libraryItem{attribute}><id>{name}-id</id>'
        "<revision>1</revision><kind>rig</kind><sourceScene>Shot</sourceScene></libraryItem>"
    )


@acceptance_case
def a_library_sidecar_of_a_newer_version_is_flagged_and_refuses_writes(
    case: NativeAcceptance,
) -> None:
    """library.list flags a sidecar newer than 1.0, or with no readable version, as
    unsupported_version and reads 1 and 1.0; a write that needs the item refuses it as
    invalid_library_item naming the version and changes nothing.

    The editor reads the same sidecar as before, so the item's files are left as they were.
    """
    library = case.directory / "library"
    _build_library(case, _package_scene(case), library)
    templates = library / "templates"
    scene = (templates / "Rig.tnz").read_text(encoding="utf-8")
    versions = {"Same": "1.0", "Newer": "2", "Minor": "1.1", "Garbled": "abc", "Bare": None}
    for name, version in versions.items():
        (templates / f"{name}.tnz").write_text(scene, encoding="utf-8")
        (templates / f"{name}.libinfo").write_text(_versioned_sidecar(name, version))
    worker = shared_worker(case, {"library": library})
    rows = call(case, worker, "library.list", {"kind": "template"})["items"]
    statuses = {row["name"]: row["identity"]["status"] for row in rows if row["name"] in versions}
    expected = {name: "unsupported_version" for name in versions}
    expected["Same"] = "recorded"
    case.assertEqual(statuses, expected)
    root = library_root(case)
    writer(case, root)
    published = publish_new(case, character(case))
    sidecar = root / "templates" / f"{published['name']}.libinfo"
    text = sidecar.read_text(encoding="utf-8")
    case.assertIn('version="1"', text)
    sidecar.write_text(text.replace('version="1"', 'version="2"', 1), encoding="utf-8")
    request = {
        "operation": "library.delete",
        "name": published["name"],
        "expected_file_revision": published["file_revision"],
        "on_known_consumers": "reject",
    }
    error = case.failure("library.preview", {"request": request})
    case.assertEqual(error["code"], "invalid_library_item", error)
    case.assertEqual(error["details"]["reason"], "newer_version", error)
    case.assertEqual(error["details"]["sidecar_version"], "2.0", error)
    case.assertEqual(error["details"]["supported_version"], "1.0", error)
    case.assertIn("2.0", error["message"])
    case.assertTrue((root / "templates" / f"{published['name']}.tnz").is_file())
    case.assertEqual(
        sidecar.read_text(encoding="utf-8"), text.replace('version="1"', 'version="2"', 1)
    )


@acceptance_case
def a_library_item_of_an_unsupported_version_is_not_insertable_for_that_reason(
    case: NativeAcceptance,
) -> None:
    """A sidecar this build does not read is named unsupported_version when inserting (W8-72).

    The inspected template says it cannot be inserted because of the sidecar's version, not
    because no identity was recorded, and opening it from the Library refuses with the same
    reason. With the sidecar gone the reason is identity_not_recorded again.
    """
    root = library_root(case)
    writer(case, root)
    published = publish_new(case, character(case))
    name = published["name"]
    sidecar = root / "templates" / f"{name}.libinfo"
    text = sidecar.read_text(encoding="utf-8")
    case.assertIn('version="1"', text)
    sidecar.write_text(text.replace('version="1"', 'version="2"', 1), encoding="utf-8")
    inspected = case.success("library.inspect", {"kind": "template", "name": name})
    case.assertEqual(inspected["identity"]["status"], "unsupported_version", inspected)
    reasons = inspected["template"]["not_insertable_reasons"]
    case.assertIn("unsupported_version", reasons)
    case.assertNotIn("identity_not_recorded", reasons)
    item = {"kind": "template", "name": name, **_pins(case, name)}
    request = case.write_params(None, {"library_item": item, "project_id": "standalone"})
    refused = case.failure("scene.open_read_only", request)
    case.assertEqual(refused["code"], "invalid_library_item", refused)
    case.assertEqual(refused["details"]["reason"], "unsupported_version", refused)
    sidecar.unlink()
    legacy = case.success("library.inspect", {"kind": "template", "name": name})
    case.assertEqual(legacy["identity"]["status"], "not_recorded", legacy)
    legacy_reasons = legacy["template"]["not_insertable_reasons"]
    case.assertIn("identity_not_recorded", legacy_reasons)
    case.assertNotIn("unsupported_version", legacy_reasons)
