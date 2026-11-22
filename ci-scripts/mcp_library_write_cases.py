"""Qualify Library template publication, rename and delete (contract w7-library-cast LC-7).

Every write runs on a worker started with `--shared-root library=...` and
`--shared-write library`; the files it leaves are hashed here independently, the published
template is reopened in a scene host from the root, and the workspace journal's verdict is
checked against the files after a crash between the ordered commits (R-DUR).
"""

from __future__ import annotations

import hashlib
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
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
        sorted(str(path.relative_to(root)) for path in templates.rglob("*") if path.is_file()),
    )
    case.assertIn("unconfigured_projects", published["consumers"]["completeness"]["reasons"])
    case.assertEqual(published["consumers"]["completeness"]["status"], "partial")
    scene = (templates / "Hero.tnz").read_text()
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
