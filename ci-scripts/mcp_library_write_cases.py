"""Qualify Library template publication, rename and delete (contract w7-library-cast LC-7).

Every write runs on a worker started with `--shared-root library=...` and
`--shared-write library`; the files it leaves are hashed here independently, the published
template is reopened in a scene host from the root, and the workspace journal's verdict is
checked against the files after a crash between the ordered commits (R-DUR).
"""

from __future__ import annotations

import hashlib
import time
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_rig_cases import _column, _keys, _level, _read, _refused, _scene
from mcp_scene_access_cases import portable_scene_text
from mcp_studio_palette_cases import call, refuse, shared_worker, tree_digest
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

FAULTS = "needs --test-write-fault, which the adapter never passes"
ONE = {"number": 1, "suffix": ""}


def file_revision(path: Path) -> str:
    return "sha256:" + hashlib.sha256(path.read_bytes()).hexdigest()


def library_root(case: NativeAcceptance) -> Path:
    root = case.directory / "library"
    (root / "templates").mkdir(parents=True, exist_ok=True)
    return root


def writer(case: NativeAcceptance, root: Path, *flags: str) -> Worker:
    """Switch the case to a worker writing the Library root, on the case's workspace."""
    case.worker.close()
    case.worker = Worker(
        case.executable,
        case.workspace,
        case.inputs,
        case.directory / f"library-{len(flags)}-{case.operations}.stderr.log",
        shared_roots={"library": root},
        shared_write=("library",),
        test_arguments=flags,
    )
    case.addCleanup(case.worker.close)
    return case.worker


def character(case: NativeAcceptance) -> str:
    """A document with one vector level exposed for two frames in one column."""
    document = case.create("Character")
    level = case.mutate("level.create", document, name="Hero", format="vector")["level_id"]
    case.mutate("drawing.create", document, level_id=level, drawing_id=ONE, format="vector")
    column = case.mutate("column.create", document, name="Body")["column_id"]
    case.mutate(
        "cells.set",
        document,
        columns=[
            {
                "column_id": column,
                "start_frame": 0,
                "runs": [{"level_id": level, "drawing_id": ONE, "length": 2}],
            }
        ],
        overwrite=False,
    )
    return document


def publish_new(
    case: NativeAcceptance, document: str, name: str = "Hero", **extra: Any
) -> dict[str, Any]:
    target = {"mode": "new", "on_collision": extra.pop("on_collision", "reject")}
    return case.mutate("library.publish", document, name=name, kind="rig", target=target, **extra)


def revision_request(
    case: NativeAcceptance, document: str, published: dict[str, Any], **extra: Any
) -> dict[str, Any]:
    return {
        "operation": "library.publish",
        "document_id": document,
        "expected_revision": case.revisions[document],
        "name": published["name"],
        "kind": "symbol",
        "target": {
            "mode": "new_revision",
            "item_id": published["item_id"],
            "expected_item_revision": published["item_revision"],
            "expected_file_revision": published["file_revision"],
        },
        **extra,
    }


def preview(case: NativeAcceptance, request: dict[str, Any]) -> dict[str, Any]:
    return case.success("library.preview", {"request": request})


def publish_revision(
    case: NativeAcceptance, document: str, published: dict[str, Any], **extra: Any
) -> dict[str, Any]:
    request = revision_request(case, document, published, **extra)
    planned = preview(case, request)
    target = {**request["target"], "write_policy": "write_through"}
    target["plan_digest"] = planned["plan_digest"]
    args = {k: v for k, v in request.items() if k not in {"operation", "document_id"}}
    args.pop("expected_revision")
    return case.mutate("library.publish", document, **{**args, "target": target})


def commit(case: NativeAcceptance, method: str, request: dict[str, Any]) -> dict[str, Any]:
    planned = preview(case, {"operation": method, **request})
    return case.mutate(
        method, None, **request, write_policy="write_through", plan_digest=planned["plan_digest"]
    )


def reopened_counts(case: NativeAcceptance, root: Path, name: str) -> dict[str, Any]:
    """Open the published template from the root in a scene host of a fresh worker."""
    reader = Worker(
        case.executable,
        case.workspace,
        root,
        case.directory / f"reader-{name}.stderr.log",
        shared_roots={"library": root},
    )
    case.addCleanup(reader.close)
    opened = call(
        case,
        reader,
        "scene.open_read_only",
        {
            "path": str(root / "templates" / f"{name}.tnz"),
            "project_id": "standalone",
            "operation_id": f"reopen-{name}",
        },
    )
    case.assertEqual(opened["load"]["levels_failed"], 0, opened)
    return opened["counts"]


def _check_new(case: NativeAcceptance, root: Path, published: dict[str, Any]) -> None:
    templates = root / "templates"
    case.assertEqual(published["item_revision"], 1)
    case.assertIsNone(published["previous_item_revision"])
    case.assertEqual(published["level_folder"], "templates/Hero_r1")
    case.assertEqual(published["file_revision"], file_revision(templates / "Hero.tnz"))
    case.assertEqual(published["sidecar_file_revision"], file_revision(templates / "Hero.libinfo"))
    case.assertEqual(
        [row["action"] for row in published["effects"]["shared_files"]],
        ["directory_created", "created", "created"],
    )
    case.assertEqual(
        [row["path"] for row in published["effects"]["shared_files"]][1:],
        ["templates/Hero.libinfo", "templates/Hero.tnz"],
    )
    case.assertEqual(
        sorted(published["published_files"]),
        sorted(
            path.relative_to(root).as_posix() for path in templates.rglob("*") if path.is_file()
        ),
    )
    case.assertIn("unconfigured_projects", published["consumers"]["completeness"]["reasons"])
    case.assertEqual(published["consumers"]["completeness"]["status"], "partial")
    scene = portable_scene_text((templates / "Hero.tnz").read_text())
    case.assertIn('"$scenefolder/Hero_r1/level-0.pli"', scene)
    case.assertNotIn("assets/", scene)


@acceptance_case
def library_publish_new_and_revision_keep_earlier_folders(case: NativeAcceptance) -> None:
    """Publish a template, then a revision into a fresh level folder: the earlier folder is
    untouched, the sidecar keeps the id and counts up, and the template reopens natively with
    the document's structure (PRD-08 #3, #7, #9, F2, F9, F10)."""
    root = library_root(case)
    writer(case, root)
    document = character(case)
    published = publish_new(case, document)
    _check_new(case, root, published)
    inspected = case.success("library.inspect", {"kind": "template", "name": "Hero"})
    case.assertEqual(inspected["identity"]["item_id"], published["item_id"])
    case.assertIs(inspected["dependencies_complete"], True)
    case.assertEqual({row["location"] for row in inspected["template"]["levels"]}, {"item_folder"})
    first_folder = tree_digest(root / "templates" / "Hero_r1")
    request = revision_request(case, document, published)
    plan = preview(case, request)["plan"]
    case.assertEqual(
        (plan["level_folder"]["before"], plan["level_folder"]["after"]), ("Hero_r1", "Hero_r2")
    )
    case.assertEqual(
        [(row["path"], row["action"]) for row in plan["targets"]],
        [
            ("templates/Hero_r2", "create"),
            ("templates/Hero.tnz", "replace"),
            ("templates/Hero.libinfo", "replace"),
        ],
    )
    revised = publish_revision(case, document, published)
    case.assertEqual((revised["item_id"], revised["item_revision"]), (published["item_id"], 2))
    case.assertEqual(revised["item_kind"], "symbol")
    case.assertEqual(revised["retained_level_folders"], ["templates/Hero_r1"])
    case.assertEqual(tree_digest(root / "templates" / "Hero_r1"), first_folder)
    recovery = [root / row["path"] for row in revised["effects"]["recovery"]]
    case.assertEqual(
        [file_revision(path) for path in recovery],
        [published["file_revision"], published["sidecar_file_revision"]],
    )
    sidecar = (root / "templates" / "Hero.libinfo").read_text()
    case.assertIn("<supersededLevelFolder>Hero_r1</supersededLevelFolder>", sidecar)
    case.assertIn("<levelFolder>Hero_r2</levelFolder>", sidecar)
    counts = reopened_counts(case, root, "Hero")
    case.assertEqual((counts["levels"], counts["columns"], counts["frames"]), (1, 1, 2))
    again = publish_new(case, document, on_collision="suffix")
    case.assertEqual((again["name"], again["level_folder"]), ("Hero2", "templates/Hero2_r1"))
    clash = case.failure(
        "library.publish",
        case.write_params(
            document,
            {"name": "hero", "kind": "rig", "target": {"mode": "new", "on_collision": "reject"}},
        ),
    )
    case.assertEqual(clash["code"], "already_exists")


def _claim(root: Path, name: str, folder: str) -> None:
    """A second template whose sidecar claims the first one's level folder."""
    templates = root / "templates"
    (templates / f"{name}.tnz").write_bytes((templates / "Villain.tnz").read_bytes())
    (templates / f"{name}.libinfo").write_text(
        '<?xml version="1.0"?>\n<libraryItem version="1"><id>other-item</id>'
        "<revision>1</revision><kind>rig</kind><sourceScene></sourceScene>"
        f"<levelFolder>{folder}</levelFolder></libraryItem>\n"
    )


@acceptance_case
def library_rename_and_delete_keep_recovery_and_claimed_folders(case: NativeAcceptance) -> None:
    """Rename keeps identity and folder; delete moves the item, sidecar and its unclaimed
    folder into recovery, and keeps a folder another item's sidecar claims (PRD-08 #5,
    #6, F5, F6, F7)."""
    root = library_root(case)
    writer(case, root)
    document = character(case)
    published = publish_new(case, document)
    renamed = commit(
        case,
        "library.rename",
        {
            "name": "Hero",
            "new_name": "Villain",
            "expected_file_revision": published["file_revision"],
        },
    )
    case.assertEqual(
        (renamed["item_id"], renamed["level_folder"]), (published["item_id"], "Hero_r1")
    )
    templates = root / "templates"
    case.assertEqual(
        sorted(path.name for path in templates.iterdir()),
        ["Hero_r1", "Villain.libinfo", "Villain.tnz"],
    )
    _claim(root, "Copy", "Hero_r1")
    before = tree_digest(templates / "Hero_r1")
    request = {
        "name": "Villain",
        "expected_file_revision": published["file_revision"],
        "on_known_consumers": "reject",
    }
    plan = preview(case, {"operation": "library.delete", **request})["plan"]
    case.assertEqual(plan["level_folder"]["retained"][0]["claimed_by"], ["Copy"])
    deleted = commit(case, "library.delete", request)
    case.assertEqual(tree_digest(templates / "Hero_r1"), before)
    case.assertEqual(deleted["retained"][0]["reason"], "claimed_by_other_items")
    case.assertFalse((templates / "Villain.tnz").exists())
    kept = root / deleted["recovery_folder"] / "templates"
    case.assertEqual(file_revision(kept / "Villain.tnz.gzrecovery"), published["file_revision"])
    copy_revision = file_revision(templates / "Copy.tnz")
    gone = commit(
        case,
        "library.delete",
        {"name": "Copy", "expected_file_revision": copy_revision, "on_known_consumers": "reject"},
    )
    case.assertEqual(
        [row["path"] for row in gone["effects"]["shared_files"]],
        ["templates/Copy.tnz", "templates/Copy.libinfo", "templates/Hero_r1"],
    )
    case.assertEqual(sorted(path.name for path in templates.iterdir()), [])
    case.assertEqual(case.success("library.list", {"kind": "template"})["items"], [])


@acceptance_case
def library_writes_refuse_stale_plans_grants_and_known_consumers(
    case: NativeAcceptance,
) -> None:
    """A plan older than the files, a write without the grant and a delete of an item a
    scene in the workspace names are refused before any file changes (PRD-08 #6, #8, F8)."""
    root = library_root(case)
    writer(case, root)
    document = character(case)
    published = publish_new(case, document)
    request = revision_request(case, document, published)
    planned = preview(case, request)
    (root / "templates" / "Hero.libinfo").write_text(
        (root / "templates" / "Hero.libinfo").read_text().replace("rig", "symbol")
    )
    before = tree_digest(root)
    target = {
        **request["target"],
        "write_policy": "write_through",
        "plan_digest": planned["plan_digest"],
    }
    stale = case.failure(
        "library.publish",
        case.write_params(document, {"name": "Hero", "kind": "symbol", "target": target}),
    )
    case.assertEqual((stale["code"], stale["details"]["scope"]), ("revision_conflict", "plan"))
    case.assertEqual(tree_digest(root), before)
    (case.workspace / "consumer.tnz").write_text(
        f'<tnz><level libraryOrigin="{published["item_id"]}"/></tnz>'
    )
    delete = {
        "name": "Hero",
        "expected_file_revision": published["file_revision"],
        "on_known_consumers": "reject",
    }
    in_use = case.failure("library.preview", {"request": {"operation": "library.delete", **delete}})
    case.assertEqual(in_use["code"], "in_use")
    case.assertEqual(in_use["details"]["consumers"]["known_files"], 1)
    reader = shared_worker(case, {"library": root})
    denied = refuse(
        case,
        reader,
        "library.rename",
        {
            "name": "Hero",
            "new_name": "Other",
            "expected_file_revision": published["file_revision"],
            "write_policy": "write_through",
            "plan_digest": "plan:" + "0" * 64,
            "operation_id": "denied",
        },
        "path_denied",
    )
    case.assertEqual(denied["reason"], "write_not_granted")
    case.assertEqual(tree_digest(root), before)


@acceptance_case
def library_thumbnail_comes_from_a_retained_render(case: NativeAcceptance) -> None:
    """A rendered PNG frame becomes the template icon; once its job is discarded the
    artifact is unavailable and nothing is written."""
    root = library_root(case)
    writer(case, root)
    document = character(case)
    job = case.mutate("render.submit", document, start_frame=0, end_frame=0, width=32, height=32)
    case.assertEqual(case.wait_job(job["job_id"])["status"], "completed")
    artifact = case.success("job.result", {"job_id": job["job_id"]})["artifacts"][0]
    published = publish_new(case, document, thumbnail_artifact_id=artifact["artifact_id"])
    icon = root / "templates" / "sceneIcons" / "Hero .png"
    case.assertEqual(published["thumbnail"]["file_revision"], file_revision(icon))
    thumbnail = case.success("library.thumbnail", {"kind": "template", "name": "Hero"})
    case.assertEqual(thumbnail["source_file_revision"], file_revision(icon))
    case.mutate("job.discard", None, job_id=job["job_id"])
    before = tree_digest(root)
    gone = case.failure(
        "library.preview",
        {
            "request": revision_request(
                case, document, published, thumbnail_artifact_id=artifact["artifact_id"]
            )
        },
    )
    case.assertEqual(gone["code"], "artifacts_unavailable")
    case.assertEqual(tree_digest(root), before)


def _status(case: NativeAcceptance, operation: str) -> dict[str, Any]:
    return case.success("operation.status", {"operation_id": operation})


def _faulted(case: NativeAcceptance, root: Path, point: str, operation: str) -> Worker:
    return writer(case, root, "--test-write-fault", point, "--test-fault-operation", operation)


@acceptance_case(worker_only=FAULTS)
def library_crash_between_commits_reports_each_file(case: NativeAcceptance) -> None:
    """A worker killed between the ordered commits of a publication leaves an intent; the
    next worker's operation.status names every planned file as found now, and an exact retry
    never runs again (P-LC-12, PRD-08 F4, F6)."""
    root = library_root(case)
    for point, verdict, found in (
        ("journal:shared-intent", "not_applied", ["absent", "absent", "absent"]),
        ("library:step-2", "mixed", ["planned_revision", "planned_revision", "absent"]),
        ("library:step-3", "applied", ["planned_revision"] * 3),
    ):
        name = "Hero-" + point.split(":")[1]
        operation = f"crash-{name}"
        _faulted(case, root, f"{point}:crash", operation)
        document = character(case)
        params = case.write_params(
            document,
            {"name": name, "kind": "rig", "target": {"mode": "new", "on_collision": "reject"}},
        )
        params["operation_id"] = operation
        try:
            case.worker.call("library.publish", params)
        except (RuntimeError, TimeoutError):
            pass
        else:
            raise AssertionError(f"the worker survived the {point} crash")
        # The crash ends the process; wait for it so closing it is not a failure.
        case.worker.process.wait(timeout=10)
        writer(case, root)
        answer = _status(case, operation)
        case.assertEqual((answer["state"], answer["verdict"]["kind"]), ("interrupted", verdict))
        rows = answer["verdict"]["evidence"]["shared_files"]
        case.assertEqual([row["found"] for row in rows], found, rows)
        case.assertEqual(
            [row["path"] for row in rows],
            [f"templates/{name}_r1", f"templates/{name}.libinfo", f"templates/{name}.tnz"],
        )
        retried = case.failure("library.publish", params)
        case.assertEqual(retried["code"], "operation_interrupted")


@acceptance_case(worker_only=FAULTS)
def library_failed_step_rolls_back(case: NativeAcceptance) -> None:
    """A step that fails after others took effect undoes them newest first and reports
    partially_applied rolled_back; the templates are as they were (PRD-08 F6)."""
    root = library_root(case)
    _faulted(case, root, "library:step-2", "rolled-back")
    document = character(case)
    published = publish_new(case, document)
    request = revision_request(case, document, published)
    planned = preview(case, request)
    before = tree_digest(root / "templates")
    params = case.write_params(
        document,
        {
            "name": "Hero",
            "kind": "symbol",
            "target": {
                **request["target"],
                "write_policy": "write_through",
                "plan_digest": planned["plan_digest"],
            },
        },
    )
    params["operation_id"] = "rolled-back"
    failed = case.failure("library.publish", params)
    case.assertEqual(failed["code"], "partially_applied")
    case.assertEqual(failed["details"]["outcome"], "rolled_back")
    case.assertEqual(
        [row["path"] for row in failed["details"]["files"]],
        ["templates/Hero_r2", "templates/Hero.tnz"],
    )
    case.assertEqual(tree_digest(root / "templates"), before)
    case.assertEqual(_status(case, "rolled-back")["verdict"]["kind"], "not_applied")


@acceptance_case(worker_only=FAULTS)
def library_publish_refuses_a_template_that_does_not_reopen(case: NativeAcceptance) -> None:
    """A staged template whose level files are lost before the scene host reopens it is
    refused before any Library file changes (AM-W7L-9, PRD-08 #3, F2)."""
    root = library_root(case)
    _faulted(case, root, "library:reopen", "unreopened")
    document = character(case)
    before = tree_digest(root)
    params = case.write_params(
        document,
        {"name": "Hero", "kind": "rig", "target": {"mode": "new", "on_collision": "reject"}},
    )
    params["operation_id"] = "unreopened"
    refused = case.failure("library.publish", params)
    case.assertEqual((refused["code"], refused["details"]["stage"]), ("invalid_package", "reopen"))
    case.assertGreater(refused["details"]["levels_failed"], 0)
    case.assertEqual(tree_digest(root), before)
    published = publish_new(case, document)
    case.assertEqual(published["reopened"]["checked_in"], "scene_host")
    case.assertEqual(published["reopened"]["drawings"], published["drawings"])


def _poses(case: NativeAcceptance, base: bool = True) -> dict[str, Any]:
    """A peg and a column whose x and rotation change between frames 0 and 5."""
    document = _scene(case, "Poses")
    peg = case.mutate("object.create", document, name="Rig", kind="pegbar")["object_id"]
    arm = _column(case, document, "Arm", _level(case, document, "Art", 1), [1])["object_id"]
    _keys(case, document, peg, "x", "inch", f0=0, f5=1)
    _keys(case, document, arm, "rotation", "degree", f0=0, f5=30)
    if base:
        case.mutate("pose.base.set", document, object_ids=[peg, arm], frame=0)
    return {"document": document, "peg": peg, "arm": arm}


def _load(case: NativeAcceptance, document: str, revision: str, **extra: Any) -> dict[str, Any]:
    params = {"name": "Moves", "expected_file_revision": revision, **extra}
    params.setdefault("base_policy", "keep_scene_base")
    return case.mutate("library.pose_set.load", document, **params)


def _offsets(case: NativeAcceptance, document: str) -> dict[str, list[float]]:
    params = {"document_id": document, "expected_revision": case.revisions[document]}
    found = {}
    for row in case.success("pose.inspect", params)["poses"]:
        pose = case.success("pose.inspect", {**params, "pose_id": row["pose_id"]})["pose"]
        found[pose["name"]] = sorted(entry["offset"] for entry in pose["entries"])
    return found


@acceptance_case
def library_pose_set_publish_and_load_merge_by_name(case: NativeAcceptance) -> None:
    """A pose library published as a pose set loads into another rig by name, with each
    collision policy and base policy deciding, and a new revision keeps the previous file
    in recovery (PRD-08 #4, F3; DRW-21 #1 import/export, F3; AM-W7L-15)."""
    root = library_root(case)
    writer(case, root)
    source = _poses(case)
    case.mutate("pose.capture", source["document"], name="Reach", frame=5)
    published = case.mutate(
        "library.pose_set.publish",
        source["document"],
        name="Moves",
        target={"mode": "new", "on_collision": "reject"},
    )
    case.assertEqual(
        (published["kind"], published["item_revision"], published["poses"]), ("pose_set", 1, 1)
    )
    case.assertEqual(published["published_files"], ["poses/Moves.tposes", "poses/Moves.libinfo"])
    case.assertEqual(published["file_revision"], file_revision(root / "poses" / "Moves.tposes"))
    inspected = case.success("library.inspect", {"kind": "pose_set", "name": "Moves"})
    case.assertEqual([pose["name"] for pose in inspected["pose_set"]["poses"]], ["Reach"])
    case.assertEqual(inspected["identity"]["kind"], "poseSet")
    target = _poses(case)
    case.mutate("pose.capture", target["document"], name="Reach", frame=3)
    revision = published["file_revision"]
    clash = case.failure(
        "library.pose_set.load",
        case.write_params(
            target["document"],
            {
                "name": "Moves",
                "expected_file_revision": revision,
                "collision_policy": "refuse",
                "base_policy": "keep_scene_base",
            },
        ),
    )
    case.assertEqual((clash["code"], clash["details"]["names"]), ("name_conflict", ["Reach"]))
    kept = _load(case, target["document"], revision, collision_policy="skip_existing")
    case.assertEqual((kept["kept"], kept["changed"]), (["Reach"], False))
    replaced = _load(case, target["document"], revision, collision_policy="replace_same_name")
    case.assertEqual((replaced["replaced"], replaced["changed"]), (["Reach"], True))
    case.assertEqual(_offsets(case, target["document"]), _offsets(case, source["document"]))
    bare = _poses(case, base=False)
    needs = case.failure(
        "library.pose_set.load",
        case.write_params(
            bare["document"],
            {
                "name": "Moves",
                "expected_file_revision": revision,
                "collision_policy": "refuse",
                "base_policy": "keep_scene_base",
            },
        ),
    )
    case.assertEqual(needs["details"]["reason"], "base_required")
    adopted = _load(
        case,
        bare["document"],
        revision,
        collision_policy="refuse",
        base_policy="adopt_when_missing",
    )
    case.assertEqual((adopted["added"], adopted["base"]), (["Reach"], "adopted_set_base"))
    case.mutate("pose.capture", source["document"], name="Wave", frame=4)
    request = {
        "operation": "library.pose_set.publish",
        "document_id": source["document"],
        "expected_revision": case.revisions[source["document"]],
        "name": "Moves",
        "target": {
            "mode": "new_revision",
            "item_id": published["item_id"],
            "expected_item_revision": 1,
            "expected_file_revision": revision,
        },
    }
    planned = preview(case, request)
    revised = case.mutate(
        "library.pose_set.publish",
        source["document"],
        name="Moves",
        target={
            **request["target"],
            "write_policy": "write_through",
            "plan_digest": planned["plan_digest"],
        },
    )
    case.assertEqual((revised["item_revision"], revised["poses"]), (2, 2))
    kept_file = root / revised["effects"]["recovery"][0]["path"]
    case.assertEqual(file_revision(kept_file), revision)


@acceptance_case
def library_pose_set_load_refuses_changed_and_damaged_files(case: NativeAcceptance) -> None:
    """A pose set changed since it was pinned, or one the helper cannot read, leaves the
    document as it was (PRD-08 F1, DRW-21 F3)."""
    root = library_root(case)
    writer(case, root)
    source = _poses(case)
    case.mutate("pose.capture", source["document"], name="Reach", frame=5)
    published = case.mutate(
        "library.pose_set.publish",
        source["document"],
        name="Moves",
        target={"mode": "new", "on_collision": "reject"},
    )
    target = _poses(case)
    before = case.revisions[target["document"]]
    stale = case.failure(
        "library.pose_set.load",
        case.write_params(
            target["document"],
            {
                "name": "Moves",
                "expected_file_revision": "sha256:" + "0" * 64,
                "collision_policy": "refuse",
                "base_policy": "keep_scene_base",
            },
        ),
    )
    case.assertEqual(
        (stale["code"], stale["details"]["scope"]), ("revision_conflict", "shared_file")
    )
    (root / "poses" / "Moves.tposes").write_bytes(b'<poseSet version="1"><pose><name>')
    damaged = case.failure(
        "library.pose_set.load",
        case.write_params(
            target["document"],
            {
                "name": "Moves",
                "expected_file_revision": file_revision(root / "poses" / "Moves.tposes"),
                "collision_policy": "refuse",
                "base_policy": "keep_scene_base",
            },
        ),
    )
    case.assertEqual(damaged["code"], "invalid_library_item")
    case.assertEqual(_offsets(case, target["document"]), {})
    case.assertEqual(case.revisions[target["document"]], before)
    case.assertNotEqual(published["file_revision"], file_revision(root / "poses" / "Moves.tposes"))


@acceptance_case
def library_pose_set_merge_needs_a_draft_and_is_undone_by_inverse_calls(
    case: NativeAcceptance,
) -> None:
    """A pose merge changes a draft in memory and no file: a read-only document is refused
    (read_only_document), a package saved before the merge reopens as the library was, and the
    inverse calls (pose.update with the replaced pose's entries, pose.delete of the added pose)
    restore the merged draft to the same poses and base (PRD-08 #4, D-LC7-14)."""
    root = library_root(case)
    writer(case, root)
    source = _poses(case)
    case.mutate("pose.capture", source["document"], name="Reach", frame=5)
    wave = case.mutate("pose.capture", source["document"], name="Wave", frame=5)["pose"]
    only = [{"object_id": source["peg"], "channel": "x", "offset": 2}]
    case.mutate("pose.update", source["document"], pose_id=wave["pose_id"], entries=only)
    new_set = {"mode": "new", "on_collision": "reject"}
    published = case.mutate(
        "library.pose_set.publish", source["document"], name="Moves", target=new_set
    )
    revision = published["file_revision"]
    target = _poses(case)
    document = target["document"]
    reach = case.mutate("pose.capture", document, name="Reach", frame=5)["pose"]
    only = [{"object_id": target["peg"], "channel": "x", "offset": 3}]
    case.mutate("pose.update", document, pose_id=reach["pose_id"], entries=only)
    case.mutate("pose.capture", document, name="Mine", frame=5)
    before = _offsets(case, document)
    case.assertEqual(before, {"Reach": [3], "Mine": [1, 30]})
    previous = _read(case, "pose.inspect", document, pose_id=reach["pose_id"])["pose"]
    base = _read(case, "pose.inspect", document)["base"]
    checkpoint = case.mutate(
        "scene.save_copy", document, directory=str(case.workspace / "pose-checkpoint")
    )
    scene = Path(checkpoint["package_directory"]) / "scene.tnz"
    opened = case.mutate("scene.open_read_only", None, path=str(scene), project_id="standalone")
    read_only = opened["document_id"]
    case.revisions[read_only] = "0"
    error = _refused(
        case,
        "library.pose_set.load",
        read_only,
        "read_only_document",
        name="Moves",
        expected_file_revision=revision,
        collision_policy="replace_same_name",
        base_policy="keep_scene_base",
    )
    case.assertEqual(error["details"]["reason"], "mutation")
    merged = _load(case, document, revision, collision_policy="replace_same_name")
    case.assertEqual(
        (merged["added"], merged["replaced"], merged["kept"], merged["changed"]),
        (["Wave"], ["Reach"], [], True),
    )
    after = _offsets(case, document)
    case.assertEqual(after, {"Reach": [1, 30], "Mine": [1, 30], "Wave": [2]})
    reopened = case.mutate("scene.open", None, path=checkpoint["package_directory"])
    case.assertEqual(_offsets(case, reopened["document_id"]), before)
    case.mutate("pose.update", document, pose_id=reach["pose_id"], entries=previous["entries"])
    listed = _read(case, "pose.inspect", document)["poses"]
    added = next(item for item in listed if item["name"] == "Wave")
    case.mutate("pose.delete", document, pose_id=added["pose_id"])
    case.assertEqual(_offsets(case, document), before)
    case.assertEqual(_read(case, "pose.inspect", document)["base"], base)


@acceptance_case
def library_pose_set_naming_a_missing_object_is_refused_and_other_poses_stay(
    case: NativeAcceptance,
) -> None:
    """A pose set that names a stage object the scene lacks is refused by the pose library's
    admission and the scene's library is restored; a set whose objects exist adds its poses
    and leaves the scene's other poses as they were (DRW-21 F3)."""
    root = library_root(case)
    writer(case, root)
    source = _poses(case)
    document = source["document"]
    case.mutate("pose.capture", document, name="Reach", frame=5)
    new_set = {"mode": "new", "on_collision": "reject"}
    narrow = case.mutate("library.pose_set.publish", document, name="Moves", target=new_set)
    extra = case.mutate("object.create", document, name="Extra", kind="pegbar")["object_id"]
    _keys(case, document, extra, "x", "inch", f0=0, f5=2)
    objects = [source["peg"], source["arm"], extra]
    case.mutate("pose.base.set", document, object_ids=objects, frame=0)
    case.mutate("pose.capture", document, name="Spread", frame=5)
    wide = case.mutate("library.pose_set.publish", document, name="Wide", target=new_set)
    target = _poses(case)
    mine = target["document"]
    case.mutate("pose.capture", mine, name="Mine", frame=3)
    before = _offsets(case, mine)
    revision = case.success("scene.summary", {"document_id": mine})["revision"]
    params = {"name": "Wide", "expected_file_revision": wide["file_revision"]}
    refused = case.failure(
        "library.pose_set.load",
        case.write_params(
            mine, {**params, "collision_policy": "refuse", "base_policy": "keep_scene_base"}
        ),
    )
    case.assertEqual(refused["code"], "invalid_params")
    case.assertIsInstance(refused["details"]["object"], str)
    case.assertEqual(_offsets(case, mine), before)
    case.assertEqual(case.success("scene.summary", {"document_id": mine})["revision"], revision)
    loaded = _load(case, mine, narrow["file_revision"], collision_policy="refuse")
    case.assertEqual((loaded["added"], loaded["replaced"], loaded["kept"]), (["Reach"], [], []))
    after = _offsets(case, mine)
    case.assertEqual(sorted(after), ["Mine", "Reach"])
    case.assertEqual(after["Mine"], before["Mine"])


@acceptance_case
def library_pose_set_naming_the_table_is_refused_and_the_scene_stays(
    case: NativeAcceptance,
) -> None:
    """pose.base.set and pose.update refuse the table as a pose object (unsupported_target), so
    a pose set that names it, written into the Library by hand, is refused the same way and the
    scene's poses and revision stay as they were (DRW-21 #1); the set as published loads."""
    root = library_root(case)
    writer(case, root)
    source = _poses(case)
    case.mutate("pose.capture", source["document"], name="Reach", frame=5)
    published = case.mutate(
        "library.pose_set.publish",
        source["document"],
        name="Moves",
        target={"mode": "new", "on_collision": "reject"},
    )
    path = root / "poses" / "Moves.tposes"
    text = path.read_bytes()
    case.assertIn(b"Peg1", text)
    case.assertNotIn(b"Table", text)
    target = _poses(case)
    mine = target["document"]
    case.mutate("pose.capture", mine, name="Mine", frame=3)
    before = _offsets(case, mine)
    revision = case.success("scene.summary", {"document_id": mine})["revision"]
    path.write_bytes(text.replace(b"Peg1", b"Table"))
    params = {"collision_policy": "refuse", "base_policy": "keep_scene_base", "name": "Moves"}
    refused = case.failure(
        "library.pose_set.load",
        case.write_params(mine, {**params, "expected_file_revision": file_revision(path)}),
    )
    case.assertEqual(refused["code"], "unsupported_target", refused)
    case.assertEqual(_offsets(case, mine), before)
    case.assertEqual(case.success("scene.summary", {"document_id": mine})["revision"], revision)
    case.assertLess(text.index(b"Peg1"), text.index(b"</base>"))
    path.write_bytes(text.replace(b"Peg1", b"Table", 1))
    base_only = case.failure(
        "library.pose_set.load",
        case.write_params(mine, {**params, "expected_file_revision": file_revision(path)}),
    )
    case.assertEqual(base_only["code"], "unsupported_target", base_only)
    case.assertEqual(_offsets(case, mine), before)
    _refuse_table_in_a_pose_that_is_not_merged(case, path, text)
    path.write_bytes(text)
    loaded = _load(case, mine, file_revision(path), collision_policy="refuse")
    case.assertEqual(loaded["added"], ["Reach"])
    case.assertEqual(sorted(_offsets(case, mine)), ["Mine", "Reach"])
    case.assertEqual(published["poses"], 1)


def _refuse_table_in_a_pose_that_is_not_merged(
    case: NativeAcceptance, path: Path, text: bytes
) -> None:
    """A set that names the table is refused although the scene keeps its own pose of the same
    name (skip_existing) and its own base, so no entry of the table reaches the pose library to
    be admitted afterwards: the set's entries are refused as they are read."""
    owner = _poses(case)["document"]
    case.mutate("pose.capture", owner, name="Reach", frame=3)
    before = _offsets(case, owner)
    revision = case.success("scene.summary", {"document_id": owner})["revision"]
    params = {"collision_policy": "skip_existing", "base_policy": "keep_scene_base"}
    path.write_bytes(text)
    kept = _load(case, owner, file_revision(path), **params)
    case.assertEqual((kept["kept"], kept["added"], kept["changed"]), (["Reach"], [], False))
    path.write_bytes(text.replace(b"Peg1", b"Table"))
    refused = case.failure(
        "library.pose_set.load",
        case.write_params(
            owner, {**params, "name": "Moves", "expected_file_revision": file_revision(path)}
        ),
    )
    case.assertEqual(refused["code"], "unsupported_target", refused)
    case.assertEqual(_offsets(case, owner), before)
    case.assertEqual(case.success("scene.summary", {"document_id": owner})["revision"], revision)


def _open_item(case: NativeAcceptance, name: str, pins: dict[str, Any]) -> dict[str, Any]:
    item = {"kind": "template", "name": name, **pins}
    params = {"library_item": item, "project_id": "standalone"}
    return case.mutate("scene.open_read_only", None, **params)


def _pins(case: NativeAcceptance, name: str) -> dict[str, str]:
    inspected = case.success("library.inspect", {"kind": "template", "name": name})
    return {
        "expected_file_revision": inspected["file_revision"],
        "expected_dependency_digest": inspected["dependency_digest"],
    }


def _imported(case: NativeAcceptance, document: str) -> dict[str, Any]:
    """Import a read-only document with every listed loss accepted and adopt it."""
    plan = case.success("scene.import_plan", {"document_id": document})
    job = case.mutate(
        "scene.import_editable",
        None,
        document_id=document,
        expected_revision="0",
        plan_digest=plan["plan_digest"],
        accept_losses=[row["kind"] for row in plan["losses"]],
    )["job_id"]
    case.assertEqual(case.wait_job(job)["status"], "completed")
    opened = case.mutate("scene.open", None, import_job_id=job)
    case.revisions[opened["document_id"]] = opened["revision"]
    return opened


@acceptance_case
def library_insert_via_import(case: NativeAcceptance) -> None:
    """A published template opens read-only from a pinned private copy, imports as an
    editable document carrying its Library origin, and inserts as a new sub-xsheet with its
    levels copied, renamed on collision, at the requested column and frame (PRD-08 #1, #2;
    AM-W7L-10, AM-W7L-12)."""
    root = library_root(case)
    writer(case, root)
    published = publish_new(case, character(case))
    opened = _open_item(case, "Hero", _pins(case, "Hero"))
    origin = opened["library_origin"]
    case.assertEqual((origin["item_id"], origin["revision"]), (published["item_id"], 1))
    case.assertEqual(opened["load"]["levels_failed"], 0)
    source = _imported(case, opened["document_id"])
    case.assertEqual(source["provenance"]["source"]["library_origin"], origin)
    target = case.create("Shot")
    own = case.mutate("level.create", target, name="Hero", format="vector")["level_id"]
    case.mutate("drawing.create", target, level_id=own, drawing_id=ONE, format="vector")
    args = {
        "source_document_id": source["document_id"],
        "source_revision": case.revisions[source["document_id"]],
        "name": "HeroRig",
        "column_index": 0,
        "start_frame": 2,
        "camera": "keep_source",
    }
    plain = {**args, "source_document_id": target, "source_revision": case.revisions[target]}
    plain_target = case.create("Other")
    unrelated = case.failure(
        "library.insert",
        case.write_params(plain_target, {**plain, "level_collision": "rename"}),
    )
    case.assertEqual(unrelated["details"]["reason"], "no_library_origin")
    refused = case.failure(
        "library.insert", case.write_params(target, {**args, "level_collision": "reject"})
    )
    case.assertEqual(refused["code"], "name_conflict")
    inserted = case.mutate("library.insert", target, **args, level_collision="rename")
    case.assertEqual(inserted["instance_rows"], {"start_row": 2, "end_row": 3})
    case.assertEqual(
        [(row["source_name"], row["name"], row["renamed"]) for row in inserted["level_map"]],
        [("Hero", "Hero_2", True)],
    )
    case.assertEqual((inserted["copied_file_residues"], inserted["item_current_revision"]), ([], 1))
    saved = case.mutate("scene.save_copy", target, directory=str(case.workspace / "shot"))
    case.assertTrue(saved["verified_drawings"] >= 1)
    tnz = (case.workspace / "shot" / "scene.tnz").read_text()
    case.assertIn(published["item_id"], tnz)
    reopened = case.mutate("scene.open", None, path=str(case.workspace / "shot"))
    case.assertNotEqual(reopened["document_id"], target)


@acceptance_case
def library_item_revised_before_open_conflicts(case: NativeAcceptance) -> None:
    """Pins taken before a new revision refuse the open; a template naming a missing level
    refuses as an invalid item; nothing is opened (PRD-08 F1)."""
    root = library_root(case)
    writer(case, root)
    document = character(case)
    published = publish_new(case, document)
    pins = _pins(case, "Hero")
    publish_revision(case, document, published)
    stale = case.failure(
        "scene.open_read_only",
        case.write_params(
            None,
            {
                "library_item": {"kind": "template", "name": "Hero", **pins},
                "project_id": "standalone",
            },
        ),
    )
    case.assertEqual(
        (stale["code"], stale["details"]["scope"]), ("revision_conflict", "shared_file")
    )
    fresh = _pins(case, "Hero")
    (root / "templates" / "Hero_r2" / "level-0.pli").write_bytes(b"changed")
    changed = case.failure(
        "scene.open_read_only",
        case.write_params(
            None,
            {
                "library_item": {"kind": "template", "name": "Hero", **fresh},
                "project_id": "standalone",
            },
        ),
    )
    case.assertEqual(changed["details"]["scope"], "dependencies")
    case.assertEqual(case.success("automation.list_documents", {})["documents"][1:], [])


@acceptance_case(worker_only=FAULTS)
def library_crash_staging_is_removed_by_the_root_writer(case: NativeAcceptance) -> None:
    """W7L-1: a publication killed after its first commit leaves its staging folder in
    `templates/`; workers without the root or reading it only leave it, the next worker
    writing the root removes it and names it in the verdict."""
    root = library_root(case)
    operation = "crash-staged"
    _faulted(case, root, "library:step-1:crash", operation)
    document = character(case)
    params = case.write_params(
        document,
        {"name": "Hero", "kind": "rig", "target": {"mode": "new", "on_collision": "reject"}},
    )
    params["operation_id"] = operation
    try:
        case.worker.call("library.publish", params)
    except (RuntimeError, TimeoutError):
        pass
    else:
        raise AssertionError("the worker survived the library:step-1 crash")
    case.worker.process.wait(timeout=10)
    staged = sorted(path.name for path in (root / "templates").glob(".gz-stage-*"))
    case.assertEqual(len(staged), 1, staged)
    for roots, write in (({}, ()), ({"library": root}, ())):
        other = shared_worker(case, roots, write)
        answer = call(case, other, "operation.status", {"operation_id": operation})
        case.assertFalse(answer["verdict"]["reconciled"], answer)
        case.assertNotIn("staging_removed", answer["verdict"]["evidence"])
        other.close()
    case.assertTrue((root / "templates" / staged[0]).is_dir())
    writer(case, root)
    verdict = _status(case, operation)["verdict"]
    case.assertEqual((verdict["kind"], verdict["reconciled"]), ("mixed", True), verdict)
    case.assertEqual(
        verdict["evidence"]["staging_removed"],
        [{"root": "library", "path": f"templates/{staged[0]}"}],
    )
    case.assertEqual(verdict["evidence"]["staging_left"], [])
    case.assertEqual(list((root / "templates").glob(".gz-stage-*")), [])


# Deletes past the 16 full receipts of the small journal limits.
RETIRED_DELETES = 40


def _recovery_folders(root: Path) -> list[str]:
    folder = root / ".groundzero-recovery"
    return sorted(path.name for path in folder.iterdir()) if folder.is_dir() else []


def _publish_and_delete(case: NativeAcceptance, name: str) -> str:
    """Publish a new item and delete it into recovery; return the delete's operation id."""
    document = character(case)
    published = publish_new(case, document, name=name)
    request = {
        "name": name,
        "expected_file_revision": published["file_revision"],
        "on_known_consumers": "reject",
    }
    planned = preview(case, {"operation": "library.delete", **request})
    write = {**request, "write_policy": "write_through", "plan_digest": planned["plan_digest"]}
    params = case.write_params(None, write)
    case.success("library.delete", params)
    case.success("scene.discard", case.write_params(document, {}))
    return params["operation_id"]


@acceptance_case(worker_only="needs --test-journal-limits, which the adapter never passes")
def library_recovery_of_settled_writes_is_retired(case: NativeAcceptance) -> None:
    """A deleted item stays in recovery while its receipt names the folder; once the journal
    compacts the receipt the next Library write retires the folder, so many deletes leave a
    bounded folder."""
    root = library_root(case)
    writer(case, root, "--test-journal-limits", "small")
    for index in range(RETIRED_DELETES):
        _publish_and_delete(case, f"Item{index}")
    # Compaction runs between requests, one sealed segment a second.
    for _second in range(6):
        case.success("automation.list_documents", {})
        time.sleep(1)
    last = _publish_and_delete(case, "Last")
    folders = _recovery_folders(root)
    case.assertLessEqual(len(folders), 17, folders)
    newest = hashlib.sha256(last.encode()).hexdigest()[:8]
    case.assertTrue(folders and folders[-1].endswith("-" + newest), folders)
