"""An editable import that drops a column an expression sits behind (scene-structure 5.5).

The import job removes a column the editable profile does not admit (here a mesh column). Every
expression that names a later column is renumbered with the column it names, and an expression
that names the dropped column itself refuses the whole import, so no scene is adopted with a
reference that now reads another column or none.
"""

from __future__ import annotations

import shutil
from pathlib import Path
from typing import TYPE_CHECKING

from mcp_case import acceptance_case
from mcp_import_cases import plan
from mcp_import_job_cases import adopt, finish, imported, start
from mcp_rig_cases import _column, _level, _scene, _square
from mcp_scene_access_cases import discard, open_scene
from mcp_studio_palette_cases import call

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

ROTATION = {"channel": "rotation", "unit": "degree"}
MESH_LEVEL = (
    "<level id='2402'>\nMesh \n<path> \"$scenefolder/assets/shape.mesh\" </path>\n</level>\n"
)
MESH_COLUMN = (
    "<meshColumn id='2412'> <cells> <cell> 0 2 <level id='2402'/> 1 0 "
    "</cell> </cells> </meshColumn>\n"
)


def _with_mesh_column_first(text: str) -> str:
    """Add a mesh column before every column of a saved scene, so each shifts up by one."""
    text = text.replace("</levels>", MESH_LEVEL + "</levels>", 1)
    return text.replace("<columns>", "<columns>\n" + MESH_COLUMN, 1)


def _user_scene(case: NativeAcceptance, name: str, columns: list[str], reference: int) -> Path:
    """A scene whose columns are `columns` in the seed worker scene, a follower peg that reads
    `col<reference>.rot`, and a mesh column in front of them, as a user's scene has it."""
    document = _scene(case, name)
    level = _level(case, document, "Ink", 1)
    _square(case, document, level, (0, 0))
    objects = {title: _column(case, document, title, level, [1, 1]) for title in columns}
    follower = case.mutate("object.create", document, kind="pegbar", name="Follower")["object_id"]
    driven = objects[columns[reference - 1]]["object_id"]
    keys = [
        {
            "frame": 0,
            "interpolation": "expression",
            "expression": {"text": "$d.rot * 2 + 1", "unit": "degree"},
        },
        {"frame": 24, "value": 0, "interpolation": "linear"},
    ]
    bindings = [{"name": "d", "object_id": driven}]
    case.mutate(
        "animation.set_keys",
        document,
        object_id=follower,
        **ROTATION,
        keys=keys,
        bindings=bindings,
    )
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    folder = case.inputs / "import-expression" / name
    shutil.copytree(saved["package_directory"], folder)
    scene = folder / "scene.tnz"
    scene.write_text(_with_mesh_column_first(scene.read_text(encoding="utf-8")), encoding="utf-8")
    return scene


def _follower_text(case: NativeAcceptance, document: str) -> tuple[str, str]:
    """The follower's expression text and the object it names."""
    objects = case.success("scene.summary", {"document_id": document})["objects"]
    follower = next(item["object_id"] for item in objects if item["name"] == "Follower")
    keys = case.success(
        "animation.keys", {"document_id": document, "object_id": follower, **ROTATION}
    )["keys"]
    expression = keys[0]["expression"]
    return expression["text"], expression["references"][0]["object_id"]


@acceptance_case
def import_renumbers_expressions_behind_a_dropped_column(case: NativeAcceptance) -> None:
    """An import that drops the mesh column in front of Filler and Driven renumbers the follower's
    col2 reference (the first level column, once the mesh column is in front) to col1, and the
    reference names that first column's object."""
    scene = _user_scene(case, "renumber", ["Filler", "Driven"], 2)
    opened = open_scene(case, case.worker, scene, "standalone")
    result = plan(case, case.worker, opened["document_id"])
    kinds = {row["kind"] for row in [*result["losses"], *result["blockers"]]}
    case.assertIn("column_not_admitted", kinds, result)
    case.assertEqual(result["blockers"], [], result)
    record = imported(case, case.worker, opened["document_id"])
    adopted = adopt(case, case.worker, record["job_id"])["document_id"]
    text, named = _follower_text(case, adopted)
    columns = case.success("scene.summary", {"document_id": adopted})["columns"]
    case.assertEqual(len(columns), 2)
    case.assertEqual(text, "col1.rot * 2 + 1")
    case.assertEqual(named, columns[0]["object_id"])
    discard(case, case.worker, opened["document_id"])


@acceptance_case
def import_refuses_an_expression_that_names_the_dropped_column(case: NativeAcceptance) -> None:
    """An import that would drop the mesh column a follower's expression names fails whole with
    import_verification_failed, and no editable document is adopted."""
    scene = _user_scene(case, "refuse", ["Filler"], 1)
    opened = open_scene(case, case.worker, scene, "standalone")
    result = plan(case, case.worker, opened["document_id"])
    editable = [
        item["document_id"]
        for item in call(case, case.worker, "automation.list_documents", {})["documents"]
        if item["access"] == "editable"
    ]
    started = start(
        case,
        case.worker,
        opened["document_id"],
        result["plan_digest"],
        [row["kind"] for row in result["losses"]],
    )
    case.assertNotIn("error", started, started)
    record = finish(case, case.worker, started["result"]["job_id"])
    case.assertEqual(record["status"], "failed", record)
    case.assertEqual(record["failure"]["code"], "import_verification_failed", record)
    after = [
        item["document_id"]
        for item in call(case, case.worker, "automation.list_documents", {})["documents"]
        if item["access"] == "editable"
    ]
    case.assertEqual(after, editable)
    discard(case, case.worker, opened["document_id"])
