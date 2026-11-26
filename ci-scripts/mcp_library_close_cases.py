"""Library insertion, write policy, consumers and interrupted moves that close PRD-08 (#1, #2, #6,
#8, F6).

Every case runs on a worker started with `--shared-root library=...` and `--shared-write
library`, as the cases of `mcp_library_write_cases.py` do, and uses their helpers.
"""

from __future__ import annotations

from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_library_write_cases import (
    FAULTS,
    _faulted,
    _imported,
    _open_item,
    _pins,
    _status,
    character,
    commit,
    file_revision,
    library_root,
    preview,
    publish_new,
    publish_revision,
    revision_request,
    writer,
)
from mcp_rig_cases import _revision
from mcp_studio_palette_cases import tree_digest

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

CONSUMERS_ID = "^consumers:[0-9a-f]{64}$"
IMAGE_SUFFIXES = {".pli", ".tlv", ".tpl", ".png", ".tnz"}


def _imported_item(case: NativeAcceptance) -> dict[str, Any]:
    """Publish the Hero template, open it from its pins and import it as an editable document."""
    writer(case, library_root(case))
    publish_new(case, character(case))
    opened = _open_item(case, "Hero", _pins(case, "Hero"))
    return _imported(case, opened["document_id"])


def _size(camera: dict[str, Any]) -> tuple[int, int]:
    return camera["width_px"], camera["height_px"]


def _shot(case: NativeAcceptance, name: str, columns: tuple[str, ...] = ()) -> str:
    """A target document whose camera is 64 by 48 pixels, with the named empty columns."""
    document = case.create(name)
    camera = case.success("camera.inspect", {"document_id": document})["camera_id"]
    case.mutate(
        "camera.update",
        document,
        camera_id=camera,
        width_px=64,
        height_px=48,
        width_in=64 / 120,
        height_in=48 / 120,
    )
    for column in columns:
        case.mutate("column.create", document, name=column)
    return document


def _insert_params(
    case: NativeAcceptance, source: dict[str, Any], name: str, **extra: Any
) -> dict[str, Any]:
    return {
        "source_document_id": source["document_id"],
        "source_revision": _revision(case, source["document_id"]),
        "name": name,
        "column_index": 0,
        "start_frame": 0,
        "camera": "keep_source",
        "level_collision": "rename",
        **extra,
    }


def _inserted_camera(case: NativeAcceptance, shot: str, inserted: dict[str, Any]) -> tuple:
    """The pixel size of the camera of the sub-xsheet a library.insert made."""
    definition = case.success(
        "subxsheet.inspect",
        {
            "document_id": shot,
            "expected_revision": case.revisions[shot],
            "level_id": inserted["definition"]["level_id"],
        },
    )
    return _size(definition["sheet"]["camera"])


def _camera_choice(case: NativeAcceptance, source: dict[str, Any]) -> None:
    """keep_source leaves the template's camera on the sub-xsheet, match_parent copies the
    target's size and resolution onto it and never changes the target's camera."""
    template = _size(case.success("camera.inspect", {"document_id": source["document_id"]}))
    case.assertNotEqual(template, (64, 48))
    kept_shot = _shot(case, "Keep camera")
    kept = case.mutate("library.insert", kept_shot, **_insert_params(case, source, "HeroKeep"))
    case.assertEqual(_inserted_camera(case, kept_shot, kept), template)
    matched_shot = _shot(case, "Match camera")
    matched = case.mutate(
        "library.insert",
        matched_shot,
        **_insert_params(case, source, "HeroMatch", camera="match_parent"),
    )
    case.assertEqual(_inserted_camera(case, matched_shot, matched), (64, 48))
    parent = case.success("camera.inspect", {"document_id": matched_shot})
    case.assertEqual(_size(parent), (64, 48))


def _column_position(case: NativeAcceptance, source: dict[str, Any]) -> None:
    """The instance takes the requested column and start frame, shifting the columns after it,
    and a column past the sheet's last is refused with nothing inserted."""
    shot = _shot(case, "Place", ("Back", "Front"))
    placed = case.mutate(
        "library.insert",
        shot,
        **_insert_params(case, source, "HeroPlaced", column_index=1, start_frame=3),
    )
    case.assertEqual(placed["shifted_columns"], 1)
    case.assertEqual(placed["instance_rows"], {"start_row": 3, "end_row": 4})
    columns = case.success("scene.summary", {"document_id": shot})["columns"]
    positions = {row["name"]: row["position"] for row in columns}
    case.assertEqual((positions["Back"], positions["Front"]), (0, 2))
    case.assertEqual(
        [row["position"] for row in columns if row["column_id"] == placed["instance_column_id"]],
        [1],
    )
    past = case.write_params(shot, _insert_params(case, source, "HeroPast", column_index=9))
    case.handler_failure("library.insert", past, "invalid_params")


@acceptance_case
def library_insert_camera_choice_and_column_position_take_effect(case: NativeAcceptance) -> None:
    """The camera choice and the column of an insertion change the document as asked (PRD-08 #1).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    source = _imported_item(case)
    _camera_choice(case, source)
    _column_position(case, source)


def _structure(case: NativeAcceptance, document: str) -> dict[str, Any]:
    """The scene's shape by names and positions, which an undo must give back."""
    summary = case.success("scene.summary", {"document_id": document})
    return {
        "frame_count": summary["frame_count"],
        "columns": [(row["name"], row["position"]) for row in summary["columns"]],
        "levels": sorted(row["name"] for row in summary["levels"]),
    }


def _level_files(case: NativeAcceptance) -> list[str]:
    """Every level, palette and scene file under the worker's workspace."""
    return sorted(
        str(path.relative_to(case.workspace))
        for path in Path(case.workspace).rglob("*")
        if path.is_file() and path.suffix in IMAGE_SUFFIXES
    )


@acceptance_case
def library_insert_is_undone_by_the_inverse_calls_and_leaves_no_files(
    case: NativeAcceptance,
) -> None:
    """Deleting the instance column and the definition and removing the copied levels gives
    back the scene as it was and leaves no files, as `copied_file_residues` says (PRD-08 #2).

    The detached worker has no native insertion undo; the inverse calls and the saved package
    are its undo.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    source = _imported_item(case)
    shot = _shot(case, "Undo", ("Back",))
    before, files = _structure(case, shot), _level_files(case)
    inserted = case.mutate("library.insert", shot, **_insert_params(case, source, "HeroRig"))
    case.assertEqual(inserted["copied_file_residues"], [])
    case.assertEqual(_level_files(case), files)
    case.assertNotEqual(_structure(case, shot), before)
    case.mutate("column.delete", shot, column_id=inserted["instance_column_id"])
    case.mutate("subxsheet.delete", shot, level_id=inserted["definition"]["level_id"])
    for row in inserted["level_map"]:
        case.mutate("level.remove", shot, level_id=row["level_id"], exposure_policy="refuse")
    case.assertEqual(_structure(case, shot), before)
    case.assertEqual(_level_files(case), files)
    saved = case.mutate("scene.save_copy", shot, directory=str(case.workspace / "undone-shot"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    again = _structure(case, reopened)
    case.assertEqual((again["levels"], again["frame_count"]), (before["levels"], 0))


def _check_consumers(case: NativeAcceptance, consumers: dict[str, Any], files: int) -> None:
    """Known files, no known open documents and a partial inventory with its reasons."""
    case.assertEqual((consumers["known_open_documents"], consumers["known_files"]), (0, files))
    case.assertRegex(consumers["consumers_digest"], CONSUMERS_ID)
    completeness = consumers["completeness"]
    case.assertEqual(completeness["status"], "partial")
    case.assertIn("unconfigured_projects", completeness["reasons"])
    case.assertIn("unopened_scenes_outside_scanned_roots", completeness["reasons"])


def _same_consumers(case: NativeAcceptance, receipt: dict[str, Any], plan: dict[str, Any]) -> None:
    """The receipt reports the consumers the plan did: the same digest, counts and reasons."""
    for key in ("consumers_digest", "known_open_documents", "known_files"):
        case.assertEqual(receipt["consumers"][key], plan["consumers"][key])
    case.assertEqual(
        receipt["consumers"]["completeness"]["reasons"],
        plan["consumers"]["completeness"]["reasons"],
    )
    case.assertEqual(receipt["warnings"], plan["warnings"])


@acceptance_case
def library_rename_and_delete_report_their_consumers_and_completeness(
    case: NativeAcceptance,
) -> None:
    """A rename and a completed delete report the known linked-file consumers and say their
    inventory is partial, in the plan and in the receipt (PRD-08 #6).

    A scene in the workspace names the item. The rename plan and receipt count it and warn that
    path consumers are unknown; the delete needs a decision about it, counts it and warns that
    unknown consumers lose the item; an item with no recorded identity says so.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    root = library_root(case)
    writer(case, root)
    published = publish_new(case, character(case))
    (case.workspace / "consumer.tnz").write_text(
        f'<tnz><level libraryOrigin="{published["item_id"]}"/></tnz>'
    )
    rename = {
        "name": "Hero",
        "new_name": "Villain",
        "expected_file_revision": published["file_revision"],
    }
    plan = preview(case, {"operation": "library.rename", **rename})["plan"]
    _check_consumers(case, plan["consumers"], 1)
    case.assertEqual(plan["warnings"], ["editor_memory_can_overwrite", "path_consumers_unknown"])
    case.assertFalse(plan["requires"]["known_consumers_decision"])
    _same_consumers(case, commit(case, "library.rename", rename), plan)
    delete = {
        "name": "Villain",
        "expected_file_revision": published["file_revision"],
        "on_known_consumers": "proceed",
    }
    plan = preview(case, {"operation": "library.delete", **delete})["plan"]
    _check_consumers(case, plan["consumers"], 1)
    case.assertTrue(plan["requires"]["known_consumers_decision"])
    case.assertEqual(
        plan["warnings"], ["editor_memory_can_overwrite", "unknown_consumers_lose_the_item"]
    )
    _same_consumers(case, commit(case, "library.delete", delete), plan)
    loose = root / "templates" / "Loose.tnz"
    loose.write_bytes(b"<tnz/>")
    unrecorded = {
        "name": "Loose",
        "expected_file_revision": file_revision(loose),
        "on_known_consumers": "reject",
    }
    plan = preview(case, {"operation": "library.delete", **unrecorded})["plan"]
    case.assertEqual(plan["item"]["identity"], "not_recorded")
    case.assertEqual(
        plan["consumers"]["completeness"]["reasons"],
        ["identity_not_recorded", "unconfigured_projects", "unopened_scenes_outside_scanned_roots"],
    )


@acceptance_case
def library_write_through_needs_a_policy_and_the_plan_warns_of_unknown_consumers(
    case: NativeAcceptance,
) -> None:
    """A write over a Library file without write_policy is refused with the tree unchanged, and
    the plan warns that unknown consumers are not updated and that an editor's memory can
    overwrite the file (PRD-08 #8).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    root = library_root(case)
    writer(case, root)
    document = character(case)
    published = publish_new(case, document)
    request = revision_request(case, document, published)
    planned = preview(case, request)
    plan = planned["plan"]
    case.assertEqual(
        plan["requires"], {"write_policy": "write_through", "known_consumers_decision": False}
    )
    case.assertEqual(
        plan["warnings"],
        [
            "editor_memory_can_overwrite",
            "linked_consumers_keep_previous_folder",
            "unknown_consumers_not_updated",
        ],
    )
    before = tree_digest(root)
    for extra in ({}, {"plan_digest": planned["plan_digest"]}):
        params = case.write_params(
            document, {"name": "Hero", "kind": "symbol", "target": {**request["target"], **extra}}
        )
        refused = case.failure("library.publish", params)
        case.assertEqual(refused["code"], "invalid_params")
        case.assertIn("write_policy", refused["message"])
    unpolicied = {"name": "Hero", "plan_digest": planned["plan_digest"]}
    for method, rest in (
        ("library.rename", {"new_name": "Villain"}),
        ("library.delete", {"on_known_consumers": "reject"}),
    ):
        params = case.write_params(
            None, {**unpolicied, **rest, "expected_file_revision": published["file_revision"]}
        )
        case.schema_failure(method, params)
    case.assertEqual(tree_digest(root), before)
    revised = publish_revision(case, document, published)
    case.assertEqual(revised["warnings"], plan["warnings"])


def _check_rolled_back(case: NativeAcceptance, failed: dict[str, Any], paths: list[str]) -> None:
    """The write failed after `paths` took effect and every step was undone."""
    case.assertEqual(failed["code"], "partially_applied")
    details = failed["details"]
    case.assertEqual((details["outcome"], details["cause_code"]), ("rolled_back", "io_error"))
    case.assertEqual([row["path"] for row in details["files"]], paths)
    case.assertEqual(details["recovery"], [])


def _fails_at(
    case: NativeAcceptance, method: str, request: dict[str, Any], operation: str
) -> dict[str, Any]:
    """Commit a previewed write under the fault's operation id and return its refusal."""
    planned = preview(case, {"operation": method, **request})
    params = case.write_params(
        None, {**request, "write_policy": "write_through", "plan_digest": planned["plan_digest"]}
    )
    params["operation_id"] = operation
    return case.failure(method, params)


@acceptance_case(worker_only=FAULTS)
def library_failed_rename_and_delete_steps_roll_back(case: NativeAcceptance) -> None:
    """A rename or a delete that fails between its ordered moves undoes the moves it made and
    reports partially_applied rolled_back with the files; the item is whole and the same plan
    then succeeds (PRD-08 F6).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    root = library_root(case)
    _faulted(case, root, "library:step-1", "rename-fails")
    published = publish_new(case, character(case))
    templates = root / "templates"
    before = tree_digest(templates)
    rename = {
        "name": "Hero",
        "new_name": "Villain",
        "expected_file_revision": published["file_revision"],
    }
    failed = _fails_at(case, "library.rename", rename, "rename-fails")
    _check_rolled_back(case, failed, ["templates/Hero.libinfo"])
    case.assertEqual(tree_digest(templates), before)
    case.assertEqual(_status(case, "rename-fails")["verdict"]["kind"], "not_applied")
    case.assertEqual(commit(case, "library.rename", rename)["new_name"], "Villain")
    _faulted(case, root, "library:step-2", "delete-fails")
    delete = {
        "name": "Villain",
        "expected_file_revision": published["file_revision"],
        "on_known_consumers": "reject",
    }
    before = tree_digest(templates)
    failed = _fails_at(case, "library.delete", delete, "delete-fails")
    _check_rolled_back(case, failed, ["templates/Villain.tnz", "templates/Villain.libinfo"])
    case.assertEqual(tree_digest(templates), before)
    case.assertEqual(_status(case, "delete-fails")["verdict"]["kind"], "not_applied")
    deleted = commit(case, "library.delete", delete)
    kept = root / deleted["recovery_folder"] / "templates" / "Villain.tnz.gzrecovery"
    case.assertEqual(file_revision(kept), published["file_revision"])
    case.assertFalse((templates / "Villain.tnz").exists())


@acceptance_case(worker_only=FAULTS)
def library_crash_between_delete_moves_reports_each_file(case: NativeAcceptance) -> None:
    """A worker killed after a delete's first move leaves an intent that operation.status
    judges per file: the template is in recovery, the sidecar and level folder are still
    where they were, and an exact retry never runs again (PRD-08 F6).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    root = library_root(case)
    writer(case, root)
    published = publish_new(case, character(case))
    _faulted(case, root, "library:step-1:crash", "crash-delete")
    request = {
        "name": "Hero",
        "expected_file_revision": published["file_revision"],
        "on_known_consumers": "reject",
    }
    planned = preview(case, {"operation": "library.delete", **request})
    params = case.write_params(
        None, {**request, "write_policy": "write_through", "plan_digest": planned["plan_digest"]}
    )
    params["operation_id"] = "crash-delete"
    try:
        case.worker.call("library.delete", params)
    except (RuntimeError, TimeoutError):
        pass
    else:
        raise AssertionError("the worker survived the library:step-1 crash")
    case.worker.process.wait(timeout=10)
    writer(case, root)
    answer = _status(case, "crash-delete")
    case.assertEqual((answer["state"], answer["verdict"]["kind"]), ("interrupted", "mixed"))
    rows = answer["verdict"]["evidence"]["shared_files"]
    case.assertEqual(
        [(row["path"], row["found"]) for row in rows if "gzrecovery" not in row["path"]],
        [
            ("templates/Hero.tnz", "absent"),
            ("templates/Hero.libinfo", "expected_revision"),
            ("templates/Hero_r1", "expected_revision"),
        ],
    )
    recovered = [row for row in rows if row["path"].endswith("Hero.tnz.gzrecovery")]
    case.assertEqual([row["found"] for row in recovered], ["planned_revision"])
    case.assertEqual(file_revision(root / recovered[0]["path"]), published["file_revision"])
    retried = case.failure("library.delete", params)
    case.assertEqual(retried["code"], "operation_interrupted")
