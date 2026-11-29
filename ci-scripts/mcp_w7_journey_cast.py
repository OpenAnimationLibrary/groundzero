"""Step 4 of the W7 production journey: the cast of the scene, its references and its files.

Folders, tags, a cover and a collection; a reference column from `intake.import` read by
`reference.list`; an intake level relinked from a new source through `cast.relink.probe` and
`cast.level.relink` (the probe reads a private copy, the input root stays as it was); a linked
intake level made local; duplicates found and consolidated; `cast.removal.plan` and `level.remove`
with its `removal_digest`. The handles the refusals of step 10 need are kept in `Cast`.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import TYPE_CHECKING

from mcp_cast_cases import _folder, _organization, _stroke
from mcp_reference_cases import _files, _reference, _references
from mcp_relink_cases import (
    _images,
    _import,
    _linked,
    _numbers,
    _numbers_of,
    _probe,
    _provenance,
    _relink,
    _sequence,
    _tree,
)
from mcp_rig_cases import _column, _drawing, _level, _read

if TYPE_CHECKING:
    from mcp_w7_journey_base import JourneyCase


@dataclass
class Cast:
    """Handles of the cast that later steps and the refusals use.

    Attributes:
        levels: Level handles by name.
        trees: Hashes of the input folders the cast tools only read.
    """

    levels: dict[str, str] = field(default_factory=dict)
    trees: dict[str, dict] = field(default_factory=dict)


def organize(case: JourneyCase, document: str, cast: Cast) -> str:
    """Folders, tags, a cover and a collection on levels of the scene."""
    for name, drawings in (("Hero", 2), ("Prop", 1), ("Unused", 1)):
        cast.levels[name] = _level(case, document, name, drawings)
    _stroke(case, document, cast.levels["Hero"], 1, 0)
    root = _folder(_organization(case, document), "Cast")["folder_id"]
    created = case.mutate("cast.folder.create", document, parent_id=root, name="Characters")
    characters = created["folder"]["folder_id"]
    case.mutate(
        "cast.levels.update",
        document,
        level_ids=[cast.levels["Hero"]],
        folder_id=characters,
        tags=["Lead"],
        cover=_drawing(2),
    )
    collection = case.mutate(
        "cast.collection.create",
        document,
        name="Act 1",
        level_ids=[cast.levels["Hero"], cast.levels["Prop"]],
    )
    organized = _organization(case, document)
    row = next(item for item in organized["levels"] if item["level_id"] == cast.levels["Hero"])
    case.assertEqual((row["folder_id"], row["tags"]), (characters, ["Lead"]))
    case.assertEqual(row["collection_ids"], [collection["collection"]["collection_id"]])
    return "cast.folder.create, cast.levels.update and cast.collection.create organize the cast"


def references(case: JourneyCase, document: str) -> str:
    """A reference column from `intake.import`, listed by `reference.list`, never rendered."""
    source = case.inputs / "references"
    _files(source, {"front.png": 20, "side.png": 60})
    imported = _reference(
        case,
        document,
        source_directory=str(source),
        file_names=["front.png", "side.png"],
        name="Turnaround",
        start_frame=4,
    )
    column = imported["exposure"]["column_id"]
    listed = _references(case, document)
    row = next(item for item in listed["references"] if item["column_id"] == column)
    case.assertEqual((row["render_excluded"], row["cell_count"]), (True, 24))
    return "intake.import makes a reference column that reference.list reads and render excludes"


def relink(case: JourneyCase, document: str, cast: Cast) -> list[str]:
    """Probe a new source on a private copy, relink the intake level, keep the input root."""
    old = case.inputs / "relink-old"
    _images(old, {"a.png": 10, "b.png": 20, "c.png": 30})
    art = _import(case, document, old, "Scans", file_names=["a.png", "b.png", "c.png"])
    cast.levels["Scans"] = art
    _column(case, document, "Art column", art, [1, 2])
    new = case.inputs / "relink-new"
    digests = _sequence(new, "scan", {1: 110, 2: 120, 4: 140})
    cast.trees["relink-new"] = _tree(new)
    job, report = _probe(case, document, art, new, sequence_prefix="scan", sequence_extension="png")
    case.assertEqual(_numbers_of(report["covered"]), [1, 2])
    case.assertEqual(_numbers_of(report["added"]), [4])
    revision = case.revisions[document]
    relinked = _relink(case, document, art, job, report)
    case.assertEqual(_numbers_of(relinked["drawings_dropped"]), [3])
    case.assertEqual(_numbers(case, document, art), [1, 2, 4])
    record = _provenance(case, document, art)
    case.assertEqual(record["relinked_from"]["at_revision"], revision)
    case.assertEqual({row["name"]: row["sha256"] for row in record["sources"]}, digests)
    case.assertEqual(_tree(new), cast.trees["relink-new"])
    local, _source, copied = _linked(case, document, "Local", "link-local")
    _column(case, document, "Local column", local, [1, 2, 3])
    made = case.mutate("cast.level.make_local", document, level_id=local)
    case.assertEqual({row["name"]: row["sha256"] for row in made["copied"]}, copied)
    after = _provenance(case, document, local)
    case.assertEqual((after["storage"], after["level_path"]), ("copy", "private_store"))
    return [
        "cast.relink.probe reads a private copy and cast.level.relink replaces the covered "
        "drawings, drops the missing and adds the new; the source folder's tree is unchanged",
        "cast.level.make_local switches a linked intake level to private copies with its record",
    ]


def duplicates(case: JourneyCase, document: str, cast: Cast) -> str:
    """Two equal levels are found by `cast.duplicates.submit` and consolidated by its plan."""
    hero = cast.levels["Hero"]
    twin = case.mutate("level.duplicate", document, level_id=hero, name="Twin")["level"]["level_id"]
    show = case.mutate("column.create", document, name="Show")["column_id"]
    case.mutate(
        "column.expose",
        document,
        column_id=show,
        level_id=twin,
        drawing_id=_drawing(1),
        start_frame=0,
        length=3,
    )
    job = case.mutate("cast.duplicates.submit", document)["job_id"]
    case.assertEqual(case.wait_job(job)["status"], "completed")
    rows = {row["level_id"]: row for row in case.success("job.result", {"job_id": job})["rows"]}
    case.assertEqual(rows[hero]["group"], rows[twin]["group"])
    arguments = {"job_id": job, "survivor_level_id": hero, "duplicate_level_ids": [twin]}
    plan = _read(case, "cast.consolidation.plan", document, **arguments)
    case.assertTrue(plan["admissible"])
    merged = case.mutate("cast.consolidate", document, **arguments, plan_digest=plan["plan_digest"])
    case.assertEqual(merged["removed_level_ids"], [twin])
    return "cast.duplicates.submit groups equal levels; cast.consolidate merges them from its plan"


def removal(case: JourneyCase, document: str, cast: Cast) -> str:
    """`cast.removal.plan` names a removable level; `level.remove` takes its `removal_digest`."""
    unused = cast.levels["Unused"]
    plan = _read(case, "cast.removal.plan", document, level_ids=[unused])
    case.assertEqual(plan["removable_level_ids"], [unused])
    digest = plan["levels"][0]["removal_digest"]
    removed = case.mutate(
        "level.remove", document, level_id=unused, exposure_policy="refuse", removal_digest=digest
    )
    case.assertEqual(removed["files_deleted"], 0)
    return "level.remove with the plan's removal_digest removes the unused level and no file"


def run(case: JourneyCase, document: str) -> tuple[Cast, list[str]]:
    """Step 4: organization, references, relink, make-local, duplicates and removal."""
    cast = Cast()
    proved = [organize(case, document, cast), references(case, document)]
    proved += relink(case, document, cast)
    proved += [duplicates(case, document, cast), removal(case, document, cast)]
    return cast, proved
