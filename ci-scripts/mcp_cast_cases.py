"""Qualify the cast toolset (contract w7-library-cast §3) through the native worker."""

from __future__ import annotations

import json
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_audio_model import tone, wav_file
from mcp_case import acceptance_case
from mcp_rig_cases import _drawing, _level, _read, _refused, _revision, _scene

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

CONSUMERS = {
    "scope": "this_document",
    "inventory_complete": True,
    "other_open_documents": "not_shared_private_copies",
    "unopened_or_external": "none_possible_private_copies",
    "shared_files_written": [],
}


SCHEMA = frozenset({"invalid_params", "INVALID_ARGUMENTS"})


def _invalid(case: NativeAcceptance, method: str, document: str, **params: Any) -> None:
    """Refused as invalid by the input schema (adapter or worker) or the handler."""
    error = case.failure(method, case.write_params(document, params))
    case.assertIn(error["code"], SCHEMA, error)
    case.assertEqual(_revision(case, document), case.revisions[document])


def _organization(case: NativeAcceptance, document: str) -> dict[str, Any]:
    return _read(case, "cast.organization", document)


def _folder(organized: dict[str, Any], name: str) -> dict[str, Any]:
    return next(item for item in organized["folders"] if item["name"] == name)


def _row(organized: dict[str, Any], level: str) -> dict[str, Any]:
    return next(item for item in organized["levels"] if item["level_id"] == level)


def _shape(organized: dict[str, Any]) -> dict[str, Any]:
    """The organization by names and paths, which a reopen keeps; handles do not survive it."""
    paths = {item["folder_id"]: item["native_path"] for item in organized["folders"]}
    names = {item["level_id"]: item["name"] for item in organized["levels"]}
    return {
        "folders": sorted((item["native_path"], item["kind"]) for item in organized["folders"]),
        "levels": sorted(
            (item["name"], paths[item["folder_id"]], tuple(item["tags"]), json.dumps(item["cover"]))
            for item in organized["levels"]
        ),
        "collections": [
            (item["name"], sorted(names[level] for level in item["level_ids"]))
            for item in organized["collections"]
        ],
    }


def _organized_scene(case: NativeAcceptance, name: str) -> dict[str, Any]:
    """A scene with a nested folder, a tagged and covered level and a collection."""
    document = _scene(case, name)
    hero = _level(case, document, "Hero", 2)
    prop = _level(case, document, "Prop", 1)
    root = _folder(_organization(case, document), "Cast")["folder_id"]
    folder = case.mutate("cast.folder.create", document, parent_id=root, name="Characters")
    case.assertEqual(folder["consumers"], CONSUMERS)
    case.assertIsNone(folder["previous"])
    characters = folder["folder"]["folder_id"]
    case.mutate("cast.folder.create", document, parent_id=characters, name="Épisode 2")
    case.mutate(
        "cast.levels.update",
        document,
        level_ids=[hero],
        folder_id=characters,
        tags=["Lead", "日本"],
        cover=_drawing(2),
    )
    collection = case.mutate(
        "cast.collection.create", document, name="Act 1", level_ids=[hero, prop]
    )
    return {
        "document": document,
        "hero": hero,
        "prop": prop,
        "root": root,
        "characters": characters,
        "collection": collection["collection"]["collection_id"],
    }


@acceptance_case(shared_worker=True)
def cast_organization_round_trip(case: NativeAcceptance) -> None:
    """Folders, tags, cover and collections survive a package save and reopen (PRD-07 #5)."""
    scene = _organized_scene(case, "Cast round trip")
    document = scene["document"]
    organized = _organization(case, document)
    case.assertTrue(organized["complete"])
    hero = _row(organized, scene["hero"])
    case.assertEqual(hero["folder_id"], scene["characters"])
    case.assertEqual((hero["tags"], hero["cover"]), (["Lead", "日本"], _drawing(2)))
    case.assertEqual(hero["collection_ids"], [scene["collection"]])
    case.assertEqual(_row(organized, scene["prop"])["folder_id"], scene["root"])
    listed = _read(case, "cast.list", document)["items"]
    row = next(item for item in listed if item["level_id"] == scene["hero"])
    case.assertEqual(
        (row["folder_id"], row["collection_ids"], row["role"]),
        (scene["characters"], [scene["collection"]], "drawing"),
    )
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "cast-pkg"))
    manifest = json.loads((Path(saved["package_directory"]) / "manifest.json").read_text())
    record = manifest["cast_organization"]
    case.assertIn("Cast/Characters/Épisode 2", record["folders"])
    case.assertEqual(record["collections"][0]["name"], "Act 1")
    case.assertNotIn("cast_collections", [item["class"] for item in manifest["not_contained"]])
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    case.assertEqual(_shape(_organization(case, reopened)), _shape(organized))
    scene_path = str(Path(saved["package_directory"]) / "scene.tnz")
    read_only = case.mutate("scene.open_read_only", None, path=scene_path, project_id="standalone")[
        "document_id"
    ]
    case.revisions[read_only] = "0"
    case.assertEqual(
        _shape(_organization(case, read_only))["folders"], _shape(organized)["folders"]
    )
    _refused(case, "cast.folder.create", read_only, "read_only_document", parent_id="x", name="X")


@acceptance_case(shared_worker=True)
def cast_previous_restores_with_the_inverse_call(case: NativeAcceptance) -> None:
    """Each write returns previous; the inverse call built from it restores the organization."""
    scene = _organized_scene(case, "Cast inverse")
    document = scene["document"]
    before = _shape(_organization(case, document))
    updated = case.mutate(
        "cast.levels.update", document, level_ids=[scene["hero"]], tags=[], cover=None
    )
    previous = updated["previous"][0]
    case.mutate(
        "cast.levels.update",
        document,
        level_ids=[scene["hero"]],
        tags=previous["tags"],
        cover=previous["cover"],
    )
    renamed = case.mutate(
        "cast.folder.rename", document, folder_id=scene["characters"], name="Cast Members"
    )
    case.mutate(
        "cast.folder.rename",
        document,
        folder_id=scene["characters"],
        name=renamed["previous"]["name"],
    )
    changed = case.mutate(
        "cast.collection.update",
        document,
        collection_id=scene["collection"],
        name="Act 2",
        members={"mode": "remove", "level_ids": [scene["prop"]]},
    )
    case.mutate(
        "cast.collection.update",
        document,
        collection_id=scene["collection"],
        name=changed["previous"]["name"],
        members={"mode": "replace", "level_ids": changed["previous"]["level_ids"]},
    )
    case.assertEqual(_shape(_organization(case, document)), before)
    unchanged = case.mutate(
        "cast.levels.update", document, level_ids=[scene["hero"]], tags=["Lead", "日本"]
    )
    case.assertFalse(unchanged["changed"])


@acceptance_case(shared_worker=True)
def cast_refusals_change_nothing(case: NativeAcceptance) -> None:
    """Native hazards are refused before the native call; the revision stays (P-LC-5)."""
    scene = _organized_scene(case, "Cast refusals")
    document = scene["document"]
    audio = _folder(_organization(case, document), "Audio")["folder_id"]
    for name in ("Ep.01", " Lead", "Lead ", "a/b", "a\\b"):
        _invalid(case, "cast.folder.create", document, parent_id=scene["root"], name=name)
    _refused(
        case,
        "cast.folder.create",
        document,
        "name_conflict",
        parent_id=scene["root"],
        name="characters",
    )
    _refused(
        case, "cast.folder.create", document, "unsupported_target", parent_id=audio, name="Music"
    )
    for folder in (scene["root"], audio):
        _refused(
            case, "cast.folder.rename", document, "unsupported_target", folder_id=folder, name="X"
        )
        _refused(
            case,
            "cast.folder.remove",
            document,
            "unsupported_target",
            folder_id=folder,
            levels="move_to_default",
        )
    error = _refused(
        case,
        "cast.folder.remove",
        document,
        "in_use",
        folder_id=scene["characters"],
        levels="refuse_if_any",
    )
    case.assertEqual(error["details"]["level_ids"], [scene["hero"]])
    for tags in (["a", "A"], ["x,y"], [" padded"], ["t"] * 33):
        _invalid(case, "cast.levels.update", document, level_ids=[scene["hero"]], tags=tags)
    _refused(
        case,
        "cast.levels.update",
        document,
        "missing_drawing",
        level_ids=[scene["hero"]],
        cover=_drawing(7),
    )
    _refused(
        case,
        "cast.levels.update",
        document,
        "invalid_params",
        level_ids=[scene["hero"], scene["prop"]],
        cover=None,
    )
    _refused(
        case,
        "cast.levels.update",
        document,
        "unsupported_target",
        level_ids=[scene["prop"]],
        folder_id=audio,
    )
    _refused(case, "cast.collection.create", document, "name_conflict", name="act 1", level_ids=[])
    _refused(
        case, "cast.collection.update", document, "not_found", collection_id="missing", name="X"
    )
    removed = case.mutate(
        "cast.folder.remove", document, folder_id=scene["characters"], levels="move_to_default"
    )
    case.assertEqual((removed["removed_folders"], removed["moved_level_ids"]), (2, [scene["hero"]]))
    _refused(
        case,
        "cast.folder.rename",
        document,
        "invalid_handle",
        folder_id=scene["characters"],
        name="X",
    )


@acceptance_case(shared_worker=True)
def cast_sound_levels_stay_in_audio(case: NativeAcceptance) -> None:
    """A sound level is in Audio, has the sound role and cannot leave it or take a cover."""
    document = _scene(case, "Cast sound")
    path = case.inputs / "cast-tone.wav"
    path.write_bytes(wav_file(tone(44100, "pcm_s16", 4410)))
    sound = case.mutate("audio.import", document, path=str(path), name="Tone")["source"]["level_id"]
    organized = _organization(case, document)
    row = _row(organized, sound)
    case.assertEqual(
        (row["folder_id"], row["role"]), (_folder(organized, "Audio")["folder_id"], "sound")
    )
    root = _folder(organized, "Cast")["folder_id"]
    _refused(
        case,
        "cast.levels.update",
        document,
        "unsupported_target",
        level_ids=[sound],
        folder_id=root,
    )
    _refused(
        case,
        "cast.levels.update",
        document,
        "unsupported_level",
        level_ids=[sound],
        cover=_drawing(1),
    )
    tagged = case.mutate("cast.levels.update", document, level_ids=[sound], tags=["Dialogue"])
    case.assertEqual(tagged["levels"][0]["tags"], ["Dialogue"])


def _nested(case: NativeAcceptance, name: str) -> dict[str, Any]:
    """A level exposed only inside a sub-xsheet, an unused level and the definition."""
    document = _scene(case, name)
    inner = _level(case, document, "Inner", 1)
    unused = _level(case, document, "Unused", 1)
    nest = case.mutate(
        "subxsheet.create",
        document,
        name="Nest",
        column_position=0,
        start_row=0,
        source={"kind": "empty", "camera": "match_parent"},
    )
    path = [{"column_id": nest["instance_column_id"], "level_id": nest["definition"]["level_id"]}]
    column = case.mutate("column.create", document, name="Inner", sheet_path=path)["column_id"]
    case.mutate(
        "column.expose",
        document,
        column_id=column,
        level_id=inner,
        drawing_id=_drawing(1),
        start_frame=0,
        length=2,
        sheet_path=path,
    )
    return {
        "document": document,
        "inner": inner,
        "unused": unused,
        "definition": nest["definition"]["level_id"],
        "instance": nest["instance_column_id"],
    }


def _blockers(plan: dict[str, Any], level: str) -> list[str]:
    return next(row["blockers"] for row in plan["levels"] if row["level_id"] == level)


@acceptance_case(shared_worker=True)
def removal_plan_walks_nested_sheets(case: NativeAcceptance) -> None:
    """The usage inventory covers sub-xsheet instances and definitions (PRD-07 #4, F9)."""
    scene = _nested(case, "Removal nested")
    document = scene["document"]
    plan = _read(case, "cast.removal.plan", document)
    case.assertTrue(plan["inventory"]["complete"])
    case.assertEqual(plan["removable_level_ids"], [scene["unused"]])
    case.assertEqual(_blockers(plan, scene["inner"]), ["exposed"])
    case.assertIn("unsupported_level", _blockers(plan, scene["definition"]))
    exposed = next(row for row in plan["blocked"] if row["level_id"] == scene["inner"])
    case.assertEqual((exposed["column_id"], exposed["first_frame"]), (None, 0))
    case.assertRegex(plan["plan_digest"], "^[0-9a-f]{64}$")
    case.mutate("column.delete", document, column_id=scene["instance"])
    again = _read(case, "cast.removal.plan", document)
    case.assertEqual(_blockers(again, scene["inner"]), ["exposed"])
    case.mutate("cast.levels.update", document, level_ids=[scene["unused"]], tags=["keep"])
    kept = _read(case, "cast.removal.plan", document)
    case.assertEqual(kept["removable_level_ids"], [])
    case.assertNotEqual(kept["plan_digest"], again["plan_digest"])
    listed = _read(case, "cast.removal.plan", document, include_keep_tagged=True)
    case.assertEqual(listed["removable_level_ids"], [scene["unused"]])


def _stroke(case: NativeAcceptance, document: str, level: str, number: int, x: float) -> None:
    points = [
        {"x": x, "y": 0, "thickness": 1},
        {"x": x + 1, "y": 1, "thickness": 1},
        {"x": x + 2, "y": 0, "thickness": 1},
    ]
    case.mutate(
        "vector.edit",
        document,
        level_id=level,
        drawing_id=_drawing(number),
        coordinate_space="drawing_native",
        sharing="all_exposures",
        edits=[{"action": "add", "style_id": 1, "closed": False, "points": points}],
    )


def _twins(case: NativeAcceptance, name: str) -> dict[str, Any]:
    """A level, its duplicate exposed in a column, and a different level."""
    document = _scene(case, name)
    hero = _level(case, document, "Hero", 2)
    _stroke(case, document, hero, 1, 0)
    twin = case.mutate("level.duplicate", document, level_id=hero, name="Twin")["level"]["level_id"]
    other = _level(case, document, "Other", 2)
    _stroke(case, document, other, 2, 4)
    column = case.mutate("column.create", document, name="Show")["column_id"]
    case.mutate(
        "column.expose",
        document,
        column_id=column,
        level_id=twin,
        drawing_id=_drawing(2),
        start_frame=0,
        length=3,
    )
    job = case.mutate("cast.duplicates.submit", document)["job_id"]
    case.assertEqual(case.wait_job(job)["status"], "completed")
    return {"document": document, "hero": hero, "twin": twin, "other": other, "job": job}


@acceptance_case(shared_worker=True)
def duplicates_are_candidates_only(case: NativeAcceptance) -> None:
    """Equal native serializations form a group; the search changes nothing (PRD-07 #3)."""
    scene = _twins(case, "Duplicates")
    before = _organization(case, scene["document"])
    rows = {
        row["level_id"]: row for row in case.success("job.result", {"job_id": scene["job"]})["rows"]
    }
    case.assertEqual((rows[scene["hero"]]["group"], rows[scene["twin"]]["group"]), (0, 0))
    case.assertTrue(rows[scene["twin"]]["compatible_with_group_first"])
    case.assertIsNone(rows[scene["other"]]["group"])
    case.assertEqual(_organization(case, scene["document"]), before)
    case.assertEqual(_revision(case, scene["document"]), case.revisions[scene["document"]])


@acceptance_case(
    worker_only="needs --test-write-fault cast:digest_moving, which the adapter never passes"
)
def duplicates_with_unstable_digest_are_no_candidates(case: NativeAcceptance) -> None:
    """A level whose two native serializations differ is digest_unstable and no candidate."""
    from mcp_failure_cases import _fault_worker

    _fault_worker(case, "digest-moving", "--test-write-fault", "cast:digest_moving")
    scene = _twins(case, "Unstable")
    result = case.success("job.result", {"job_id": scene["job"]})
    for row in result["rows"]:
        case.assertFalse(row["digest_stable"], row)
        case.assertIsNone(row["content_sha256"])
        case.assertIsNone(row["group"])
    plan = _read(
        case,
        "cast.consolidation.plan",
        scene["document"],
        job_id=scene["job"],
        survivor_level_id=scene["hero"],
        duplicate_level_ids=[scene["twin"]],
    )
    case.assertEqual([item["reason"] for item in plan["blockers"]], ["digest_unstable"])
    case.assertFalse(plan["admissible"])
    case.assertIsNone(plan["plan_digest"])


@acceptance_case(shared_worker=True)
def stale_consolidation_plan(case: NativeAcceptance) -> None:
    """A plan digest from before a change is refused; the current one consolidates (F7)."""
    scene = _twins(case, "Consolidation")
    document = scene["document"]
    plan_args = {
        "job_id": scene["job"],
        "survivor_level_id": scene["hero"],
        "duplicate_level_ids": [scene["twin"]],
    }
    plan = _read(case, "cast.consolidation.plan", document, **plan_args)
    case.assertTrue(plan["admissible"])
    blocked = _read(
        case,
        "cast.consolidation.plan",
        document,
        **{**plan_args, "duplicate_level_ids": [scene["other"]]},
    )
    case.assertEqual(blocked["blockers"][0]["reason"], "not_identical")
    case.assertIsNone(blocked["plan_digest"])
    _refused(
        case,
        "cast.consolidate",
        document,
        "unsupported_target",
        **{**plan_args, "duplicate_level_ids": [scene["other"]], "plan_digest": "0" * 64},
    )
    _refused(
        case, "cast.consolidate", document, "revision_conflict", **plan_args, plan_digest="0" * 64
    )
    merged = case.mutate("cast.consolidate", document, **plan_args, plan_digest=plan["plan_digest"])
    case.assertEqual(merged["removed_level_ids"], [scene["twin"]])
    case.assertEqual(merged["effects"]["cells_rewritten"], 3)
    error = case.failure(
        "cast.consolidation.plan",
        {"document_id": document, "expected_revision": case.revisions[document], **plan_args},
    )
    case.assertEqual(error["code"], "revision_conflict")
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "merged"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    names = sorted(row["name"] for row in _organization(case, reopened)["levels"])
    case.assertEqual(names, ["Hero", "Other"])


@acceptance_case(shared_worker=True)
def different_palettes_not_identical(case: NativeAcceptance) -> None:
    """Equal drawings with another palette are no duplicate and cannot be merged (F5)."""
    document = _scene(case, "Palettes")
    hero = _level(case, document, "Hero", 1)
    _stroke(case, document, hero, 1, 0)
    twin = case.mutate("level.duplicate", document, level_id=hero, name="Twin")["level"]["level_id"]
    case.mutate(
        "palette.create_style",
        document,
        level_id=twin,
        name="Red",
        color={"r": 200, "g": 30, "b": 30, "a": 255},
    )
    job = case.mutate("cast.duplicates.submit", document, level_ids=[hero, twin])["job_id"]
    case.assertEqual(case.wait_job(job)["status"], "completed")
    rows = case.success("job.result", {"job_id": job})["rows"]
    case.assertEqual([row["group"] for row in rows], [None, None])
    # A finished job answers a cancel with its record, which carries the duplicates block.
    finished = case.success("job.cancel", case.write_params(None, {"job_id": job}))
    case.assertEqual((finished["kind"], finished["status"]), ("cast_duplicates", "completed"))
    case.assertIn("duplicates", finished)
    plan = _read(
        case,
        "cast.consolidation.plan",
        document,
        job_id=job,
        survivor_level_id=hero,
        duplicate_level_ids=[twin],
    )
    case.assertEqual([item["reason"] for item in plan["blockers"]], ["not_identical"])


@acceptance_case(shared_worker=True)
def cast_reads_refuse_stale_and_unknown_handles(case: NativeAcceptance) -> None:
    """The cast reads refuse an old revision and a level that is not in the cast."""
    document = _scene(case, "Cast reads")
    level = _level(case, document, "Hero", 1)
    stale = {"document_id": document, "expected_revision": "0"}
    for method in ("cast.organization", "cast.removal.plan"):
        case.assertEqual(case.failure(method, stale)["code"], "stale_revision")
    case.mutate("level.remove", document, level_id=level, exposure_policy="refuse")
    error = case.failure(
        "cast.removal.plan",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "level_ids": [level],
        },
    )
    case.assertEqual(error["code"], "invalid_handle")


def _digest(case: NativeAcceptance, document: str, level: str) -> str:
    plan = _read(case, "cast.removal.plan", document, level_ids=[level])
    return plan["levels"][0]["removal_digest"]


@acceptance_case(shared_worker=True)
def removal_digest_rechecked(case: NativeAcceptance) -> None:
    """level.remove recomputes the level's removal digest (PRD-07 #4, #7)."""
    document = _scene(case, "Removal digest")
    level = _level(case, document, "Spare", 1)
    digest = _digest(case, document, level)
    case.mutate("cast.levels.update", document, level_ids=[level], tags=["keep"])
    error = _refused(
        case,
        "level.remove",
        document,
        "revision_conflict",
        level_id=level,
        exposure_policy="refuse",
        removal_digest=digest,
    )
    case.assertEqual(error["details"]["scope"], "plan")
    removed = case.mutate(
        "level.remove",
        document,
        level_id=level,
        exposure_policy="refuse",
        removal_digest=_digest(case, document, level),
    )
    case.assertEqual(removed["files_deleted"], 0)


@acceptance_case(shared_worker=True)
def collection_policy_required(case: NativeAcceptance) -> None:
    """A collection member is removed only with a stated collection_policy (PRD-07 #4)."""
    document = _scene(case, "Removal policy")
    kept = _level(case, document, "Kept", 1)
    dropped = _level(case, document, "Dropped", 1)
    case.mutate("cast.collection.create", document, name="Set", level_ids=[kept, dropped])
    error = _refused(
        case, "level.remove", document, "invalid_params", level_id=kept, exposure_policy="refuse"
    )
    case.assertEqual(error["details"]["reason"], "collection_policy_required")
    dormant = case.mutate(
        "level.remove",
        document,
        level_id=kept,
        exposure_policy="refuse",
        collection_policy="keep_dormant",
    )
    case.assertEqual(
        (dormant["collection_memberships_dormant"], dormant["collection_memberships_dropped"]),
        (1, 0),
    )
    gone = case.mutate(
        "level.remove",
        document,
        level_id=dropped,
        exposure_policy="refuse",
        collection_policy="drop",
    )
    case.assertEqual(gone["collection_memberships_dropped"], 1)
    collection = _organization(case, document)["collections"][0]
    case.assertEqual((collection["level_ids"], collection["dormant_members"]), ([], 1))
