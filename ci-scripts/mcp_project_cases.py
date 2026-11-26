"""Exercise the project inspection read: its shape, its bound and what it refuses."""

from __future__ import annotations

import shutil
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_scene_access_cases import _project, kept_base_package, project_id

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DOCUMENT_LIMIT = 32
SHAPE = {
    "mode": "private_workspace",
    "arbitrary_scene_open": True,
    "live_gui_mutation": False,
}
READ_ONLY_LIMIT = 4


def _shape(result: dict[str, Any], open_read_only: int) -> dict[str, Any]:
    counts = {"open": open_read_only, "max": READ_ONLY_LIMIT}
    return {**SHAPE, "read_only_documents": counts, "documents": result["documents"]}


@acceptance_case
def project_inspect_reports_the_private_workspace(case: NativeAcceptance) -> None:
    """Report the fixed capabilities and exactly the documents the worker lists."""
    empty = case.success("project.inspect", {})
    case.assertEqual(empty, _shape({"documents": []}, 0))
    document = case.create()
    inspected = case.success("project.inspect", {})
    case.assertEqual(inspected, _shape(inspected, 0))
    listed = case.success("automation.list_documents", {})["documents"]
    case.assertEqual(inspected["documents"], listed)
    case.assertEqual([entry["document_id"] for entry in listed], [document])
    case.assertEqual(listed[0]["revision"], case.revisions[document])
    case.mutate("scene.settings", document, frame_rate=25)
    case.assertEqual(case.success("project.inspect", {})["documents"][0]["revision"], "2")
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "inspect"))
    opened = case.success(
        "scene.open_read_only",
        case.write_params(None, {"path": saved["scene_path"], "project_id": "standalone"}),
    )
    after = case.success("project.inspect", {})
    case.assertEqual(after, _shape(after, 1))
    access = {row["document_id"]: row["access"] for row in after["documents"]}
    case.assertEqual(access[opened["document_id"]], "read_only")


@acceptance_case
def project_inspect_is_bounded_and_read_only(case: NativeAcceptance) -> None:
    """Never list more documents than a worker admits, and never change one by reading."""
    documents = [case.create(f"Scene {index}") for index in range(DOCUMENT_LIMIT)]
    listed = case.success("project.inspect", {})["documents"]
    case.assertEqual(sorted(entry["document_id"] for entry in listed), sorted(documents))
    before = case.success("automation.list_documents", {})
    for _repeat in range(3):
        case.assertEqual(case.success("project.inspect", {})["documents"], listed)
    case.assertEqual(case.success("automation.list_documents", {}), before)
    refused = case.failure("scene.create", case.write_params(None, {"name": "Over the limit"}))
    case.assertEqual(refused["code"], "resource_limit", refused)
    case.assertEqual(case.success("project.inspect", {})["documents"], listed)


@acceptance_case
def project_inspect_refuses_arguments(case: NativeAcceptance) -> None:
    """Accept no arguments: any named property fails the schema and changes nothing."""
    document = case.create()
    before = case.success("project.inspect", {})
    for params in (
        {"document_id": document},
        {"path": "/"},
        {"expected_revision": case.revisions[document]},
    ):
        case.schema_failure("project.inspect", params)
        case.assertEqual(case.success("project.inspect", {}), before)
    case.assertEqual(case.success("scene.summary", {"document_id": document})["revision"], "1")


@acceptance_case
def project_deleted_under_a_worker_is_reported_gone(case: NativeAcceptance) -> None:
    """A project whose file is deleted after project.list is gone: inspecting it is not_found,
    listing its scenes and opening one of them name the missing project file, a new listing no
    longer shows it, and the worker's documents stay as they were. Deleting the whole folder
    leaves the same answers."""
    scene = _project(kept_base_package(case), case.inputs, "Gone", "drawings")
    identity = project_id(case, case.worker, "Gone")
    case.assertEqual(case.success("project.inspect", {"project_id": identity})["name"], "Gone")
    case.assertTrue(case.success("project.scenes", {"project_id": identity})["items"])
    documents = case.success("automation.list_documents", {})
    (case.inputs / "Gone" / "Gone_otprj.xml").unlink()
    error = case.failure("project.inspect", {"project_id": identity})
    case.assertEqual((error["code"], error["details"]["hint"]), ("not_found", "project.list"))
    opening = case.write_params(None, {"path": str(scene), "project_id": identity})
    for method, params in (
        ("project.scenes", {"project_id": identity}),
        ("scene.open_read_only", opening),
    ):
        with case.subTest(method=method):
            error = case.failure(method, params)
            case.assertEqual(
                (error["code"], error["details"]["cause"]), ("invalid_project", "missing")
            )
    case.assertEqual(case.success("automation.list_documents", {}), documents)
    shutil.rmtree(case.inputs / "Gone")
    names = [row["name"] for row in case.success("project.list", {"limit": 64})["projects"]]
    case.assertNotIn("Gone", names)
    case.assertEqual(case.failure("project.inspect", {"project_id": identity})["code"], "not_found")
    reopening = case.write_params(None, {"path": str(scene), "project_id": identity})
    case.assertEqual(case.failure("scene.open_read_only", reopening)["code"], "not_found")
    case.assertEqual(case.success("automation.list_documents", {}), documents)
