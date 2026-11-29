"""Qualify project creation, duplication and explicit project binding of drafts."""

from __future__ import annotations

from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_access import allow_writing, deny_writing
from mcp_case import acceptance_case

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

ALPHANUMERIC = {
    "use_standard": False,
    "accept_non_alphabet_suffix": True,
    "letter_count_for_suffix": 4,
    "no_separator_format_allowed": False,
}
SCENE_DEPENDENT = {"alias": "extras", "path": "$scenefolder/extras", "use_scene_path": True}


def _folders(drawings: str) -> list[dict[str, Any]]:
    return [
        {"alias": "drawings", "path": drawings},
        {"alias": "scenes", "path": "scenes"},
        {"alias": "outputs", "path": "outputs"},
        SCENE_DEPENDENT,
    ]


def _create(case: NativeAcceptance, name: str, drawings: str, fps: float) -> dict[str, Any]:
    return case.mutate(
        "project.create",
        None,
        directory=str(case.workspace / "projects" / name),
        folders=_folders(drawings),
        file_path_rules=ALPHANUMERIC,
        scene_defaults={
            "frame_rate": fps,
            "camera_width_px": 640,
            "camera_height_px": 360,
            "camera_width_in": 8,
            "camera_height_in": 4.5,
        },
    )


def _inspect(case: NativeAcceptance, project: str) -> dict[str, Any]:
    return case.success("project.inspect", {"project_id": project})


def _folder(record: dict[str, Any], alias: str) -> dict[str, Any]:
    return next(folder for folder in record["folders"] if folder["alias"] == alias)


@acceptance_case
def project_create_verifies_and_reloads(case: NativeAcceptance) -> None:
    """A project made from explicit settings reloads with its aliases, alphanumeric rules
    and scene-dependent folder, and leaves another project unchanged; names never
    collide."""
    (case.workspace / "projects").mkdir()
    first = _create(case, "ShowA", "art", 25)
    second = _create(case, "ShowB", "drawings", 12)
    reread = _inspect(case, first["project_id"])
    case.assertEqual(reread["file_path_rules"], ALPHANUMERIC)
    case.assertEqual(reread["scene_defaults"]["frame_rate"], 25)
    drawings = _folder(reread, "drawings")
    case.assertEqual(drawings["authority"], "workspace")
    case.assertTrue(drawings["resolved_path"].endswith("projects/ShowA/art"), drawings)
    case.assertTrue(drawings["exists"])
    case.assertTrue(_folder(reread, "extras")["scene_dependent"])
    listed = case.success("project.list", {"limit": 64})
    case.assertIn(first["project_id"], {row["project_id"] for row in listed["projects"]})
    case.assertEqual(_inspect(case, second["project_id"])["file_revision"], second["file_revision"])
    taken = case.failure(
        "project.create",
        case.write_params(None, {"directory": str(case.workspace / "projects" / "ShowA")}),
    )
    case.assertEqual(taken["code"], "already_exists", taken)
    (case.workspace / "elsewhere").mkdir()
    named = case.failure(
        "project.create",
        case.write_params(None, {"directory": str(case.workspace / "elsewhere" / "showa")}),
    )
    case.assertEqual(named["code"], "name_conflict", named)
    case.assertFalse((case.workspace / "elsewhere" / "showa").exists())


@acceptance_case
def project_create_publishes_nothing_on_failure(case: NativeAcceptance) -> None:
    """A parent folder that refuses writes ends the creation before anything appears."""
    locked = case.workspace / "locked"
    locked.mkdir()
    deny_writing(locked)
    try:
        error = case.failure(
            "project.create", case.write_params(None, {"directory": str(locked / "Show")})
        )
    finally:
        allow_writing(locked)
    case.assertIs(error["details"].get("published"), False, error)
    case.assertEqual(list(locked.iterdir()), [])


@acceptance_case(
    worker_only="needs --test-write-fault project:staged, which the adapter never passes"
)
def project_create_refuses_a_definition_that_rereads_differently(case: NativeAcceptance) -> None:
    """A staged project that reads back unlike the request is refused before publication."""
    from mcp_failure_cases import _fault_worker

    _fault_worker(case, "project-staged", "--test-write-fault", "project:staged")
    target = case.workspace / "Show"
    error = case.failure("project.create", case.write_params(None, {"directory": str(target)}))
    details = error["details"]
    case.assertEqual(
        (error["code"], details["stage"], details["published"]), ("native_error", "verify", False)
    )
    case.assertFalse(target.exists())


@acceptance_case
def project_duplicate_copies_the_definition_only(case: NativeAcceptance) -> None:
    """A duplicate carries folders, rules and defaults but no asset, and names the
    folders that still point outside it."""
    (case.workspace / "projects").mkdir()
    source = _create(case, "Source", "art", 24)
    art = case.workspace / "projects" / "Source" / "art"
    (art / "hero.png").write_bytes(case.fixture.read_bytes())
    copy = case.mutate(
        "project.duplicate",
        None,
        project_id=source["project_id"],
        directory=str(case.workspace / "projects" / "Copy"),
    )
    case.assertEqual(copy["source_project_id"], source["project_id"])
    case.assertIs(copy["assets_copied"], False)
    case.assertEqual(copy["shared_folders"], [])
    case.assertEqual(copy["file_path_rules"], source["file_path_rules"])
    case.assertEqual(copy["scene_defaults"], source["scene_defaults"])
    copied_art = case.workspace / "projects" / "Copy" / "art"
    case.assertTrue(copied_art.is_dir())
    # TProject::save leaves a scenes.xml pointer in each folder it creates; the
    # source's assets stay where they are.
    case.assertEqual([path.name for path in copied_art.iterdir()], ["scenes.xml"])


@acceptance_case
def drafts_bind_explicit_projects(case: NativeAcceptance) -> None:
    """Two drafts bound to two projects at once take each project's defaults unless
    told otherwise, report their binding, and an edit of one changes neither the
    other, the project files nor the worker's private project."""
    (case.workspace / "projects").mkdir()
    show_a = _create(case, "DraftA", "art", 25)
    show_b = _create(case, "DraftB", "drawings", 12)
    private = case.success("project.inspect", {})
    first = case.mutate("scene.create", None, name="A", project_id=show_a["project_id"])
    second = case.mutate(
        "scene.create", None, name="B", project_id=show_b["project_id"], frame_rate=30
    )
    case.assertEqual(first["frame_rate"], 25)
    case.assertEqual(first["camera"]["width_px"], 640)
    case.assertEqual(second["frame_rate"], 30)
    case.assertEqual(first["project"]["project_id"], show_a["project_id"])
    case.assertIs(first["project"]["file_path_rules_applied"], False)
    case.assertEqual(second["project"]["name"], "DraftB")
    case.mutate("scene.settings", first["document_id"], frame_rate=48)
    summary = case.success("scene.summary", {"document_id": second["document_id"]})
    case.assertEqual(summary["frame_rate"], 30)
    case.assertEqual(summary["project"], second["project"])
    for project in (show_a, show_b):
        case.assertEqual(
            _inspect(case, project["project_id"])["file_revision"], project["file_revision"]
        )
    case.assertEqual(case.success("project.inspect", {})["mode"], private["mode"])
    level = case.mutate("level.create", first["document_id"], name="Ink", format="vector")
    case.mutate(
        "drawing.create",
        first["document_id"],
        level_id=level["level_id"],
        drawing_id={"number": 1, "suffix": ""},
        format="vector",
    )
    case.mutate("scene.save_copy", first["document_id"], directory=str(case.workspace / "draft-a"))
    art = case.workspace / "projects" / "DraftA" / "art"
    case.assertEqual([path.name for path in art.iterdir()], ["scenes.xml"])
    plain = case.mutate("scene.create", None, name="Plain")
    case.assertIsNone(plain["project"])
    unknown = case.failure(
        "scene.create", case.write_params(None, {"name": "Lost", "project_id": "project_x"})
    )
    case.assertEqual(unknown["code"], "not_found", unknown)


BAD_ALIASES = ("Upper", "9lives", "has-dash", "has space", "_lead", "café")
BAD_PATHS = (
    "../escape",
    "a/../b",
    "/absolute",
    "$scenefolder/..",
    "$other/x",
    "a//b",
    "trailing/",
    "back\\slash",
)


def _project_ids(case: NativeAcceptance) -> set[str]:
    listed = case.success("project.list", {"limit": 64})
    return {row["project_id"] for row in listed["projects"]}


def _refused_definition(
    case: NativeAcceptance, name: str, folders: list[dict[str, Any]], word: str
) -> None:
    """A folder list the grammar refuses: invalid_params naming the field, nothing created."""
    target = case.workspace / "projects" / name
    known = _project_ids(case)
    params = case.write_params(None, {"directory": str(target), "folders": folders})
    error = case.failure("project.create", params)
    case.assertEqual(error["code"], "invalid_params", error)
    case.assertIn(word, error["message"].lower())
    case.assertFalse(target.exists(), f"{name} left a folder behind")
    case.assertEqual(_project_ids(case), known)


@acceptance_case
def project_create_refuses_alias_and_path_grammar_violations(case: NativeAcceptance) -> None:
    """A folder alias outside [a-z][a-z0-9_]{0,31}, a repeated alias, and a folder path that
    climbs out, is absolute, names an unknown alias or is not a clean relative path are each
    refused before anything is written; an empty or over-long alias is a schema violation."""
    (case.workspace / "projects").mkdir()
    for index, alias in enumerate(BAD_ALIASES):
        with case.subTest(alias=alias):
            _refused_definition(case, f"Alias{index}", [{"alias": alias, "path": "art"}], "alias")
    for index, path in enumerate(BAD_PATHS):
        with case.subTest(path=path):
            _refused_definition(case, f"Path{index}", [{"alias": "art", "path": path}], "path")
    twice = [{"alias": "art", "path": "a"}, {"alias": "art", "path": "b"}]
    _refused_definition(case, "Twice", twice, "alias")
    for name, alias in (("Empty", ""), ("Long", "a" * 33)):
        with case.subTest(alias=name):
            target = case.workspace / "projects" / name
            params = case.write_params(
                None, {"directory": str(target), "folders": [{"alias": alias, "path": "art"}]}
            )
            case.schema_failure("project.create", params)
            case.assertFalse(target.exists())
    longest = "a" * 32
    ok = _create(case, "Fine", longest, 24)
    case.assertIn(ok["project_id"], _project_ids(case))


@acceptance_case
def project_duplicate_of_an_unknown_id_is_not_found(case: NativeAcceptance) -> None:
    """A project_id this worker never listed or created is `not_found`, naming project.list, and
    nothing is created at the destination."""
    (case.workspace / "projects").mkdir()
    known = _project_ids(case)
    target = case.workspace / "projects" / "Orphan"
    params = case.write_params(None, {"project_id": "project_x", "directory": str(target)})
    error = case.failure("project.duplicate", params)
    case.assertEqual(error["code"], "not_found", error)
    case.assertEqual(error["details"]["hint"], "project.list")
    case.assertFalse(target.exists())
    case.assertEqual(_project_ids(case), known)
    standalone = case.write_params(None, {"project_id": "standalone", "directory": str(target)})
    case.assertEqual(case.failure("project.duplicate", standalone)["code"], "invalid_params")
    case.assertFalse(target.exists())


@acceptance_case
def project_file_deleted_between_list_and_inspect(case: NativeAcceptance) -> None:
    """A project whose file is deleted after `project.list` is refused as `not_found` by
    `project.inspect` and `project.duplicate`, creates nothing, and leaves the other projects
    and the worker usable."""
    (case.workspace / "projects").mkdir()
    vanishing = _create(case, "Vanishing", "art", 24)["project_id"]
    staying = _create(case, "Staying", "art", 25)
    case.assertIn(vanishing, _project_ids(case))
    project_file = Path(_inspect(case, vanishing)["project_file"])
    project_file.unlink()
    error = case.failure("project.inspect", {"project_id": vanishing})
    case.assertEqual(error["code"], "not_found", error)
    target = case.workspace / "projects" / "Copy"
    copy = case.failure(
        "project.duplicate",
        case.write_params(None, {"project_id": vanishing, "directory": str(target)}),
    )
    case.assertEqual(copy["code"], "not_found", copy)
    case.assertFalse(target.exists())
    case.assertEqual(
        _inspect(case, staying["project_id"])["file_revision"], staying["file_revision"]
    )
    case.success("project.inspect", {})
