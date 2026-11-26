"""Cast, relink and consolidation cases that close the W7 gaps of PRD-07 (#2 to #4, #7, F4, F6, F9).

Equal bytes with another hook, option or drawing number, a locked or read-only source, a usage
walk past its bound, a canceled search or probe, a recorded Library origin, and a removed level
restored from the package saved before it.
"""

from __future__ import annotations

import os
import stat
import time
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_cast_cases import _organization, _organized_scene, _shape, _stroke
from mcp_relink_cases import (
    ZERO_DIGEST,
    _images,
    _import,
    _linked,
    _numbers,
    _probe,
    _probe_folders,
    _provenance,
    _relink,
    _relink_refused,
    _sequence,
    _tree,
)
from mcp_rig_cases import _column, _drawing, _hook, _level, _read, _refused, _revision, _scene

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

WIDE_END = 999999
HOLD = "needs --test-write-fault {}, which the adapter never passes"


def _twin_scene(case: NativeAcceptance, name: str) -> dict[str, Any]:
    """A level, its duplicate exposed in a column and a different level; no search yet."""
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
    return {"document": document, "hero": hero, "twin": twin, "other": other, "column": column}


def _search(case: NativeAcceptance, scene: dict[str, Any]) -> str:
    """Search the whole cast for duplicates and wait for the completed job."""
    job = case.mutate("cast.duplicates.submit", scene["document"])["job_id"]
    case.assertEqual(case.wait_job(job)["status"], "completed")
    return job


def _plan_args(scene: dict[str, Any], job: str) -> dict[str, Any]:
    return {
        "job_id": job,
        "survivor_level_id": scene["hero"],
        "duplicate_level_ids": [scene["twin"]],
    }


def _rows(case: NativeAcceptance, job: str) -> dict[str, dict[str, Any]]:
    result = case.success("job.result", {"job_id": job})
    return {row["level_id"]: row for row in result["rows"]}


def _blocked_plan(
    case: NativeAcceptance, scene: dict[str, Any], job: str, reasons: list[str]
) -> dict[str, Any]:
    """The consolidation plan names exactly `reasons`, has no digest, and cast.consolidate
    refuses it with the same blockers."""
    plan = _read(case, "cast.consolidation.plan", scene["document"], **_plan_args(scene, job))
    case.assertEqual([item["reason"] for item in plan["blockers"]], reasons)
    case.assertFalse(plan["admissible"])
    case.assertIsNone(plan["plan_digest"])
    error = _refused(
        case,
        "cast.consolidate",
        scene["document"],
        "unsupported_target",
        **_plan_args(scene, job),
        plan_digest=ZERO_DIGEST,
    )
    case.assertEqual([item["reason"] for item in error["details"]["blockers"]], reasons)
    return plan


@acceptance_case(shared_worker=True)
def duplicates_with_another_hook_are_one_group_but_not_interchangeable(
    case: NativeAcceptance,
) -> None:
    """Equal bytes with other native metadata are a candidate group, never a merge (PRD-07 #3).

    A hook on the twin is level metadata the serialized drawings do not carry: both levels
    group, the native rule reports `metadata` and the plan blocks the pair as `incompatible`.
    """
    scene = _twin_scene(case, "Hook twin")
    document = scene["document"]
    _hook(case, document, scene["twin"], 1, {1: (0.1, 0.2)})
    job = _search(case, scene)
    rows = _rows(case, job)
    hero, twin = rows[scene["hero"]], rows[scene["twin"]]
    case.assertEqual((hero["group"], twin["group"]), (0, 0))
    case.assertEqual(hero["content_sha256"], twin["content_sha256"])
    case.assertEqual((hero["differences"], twin["differences"]), ([], ["metadata"]))
    case.assertFalse(twin["compatible_with_group_first"])
    _blocked_plan(case, scene, job, ["incompatible"])
    names = sorted(row["name"] for row in _organization(case, document)["levels"])
    case.assertEqual(names, ["Hero", "Other", "Twin"])


@acceptance_case(shared_worker=True)
def duplicates_with_another_level_option_are_one_group_but_not_interchangeable(
    case: NativeAcceptance,
) -> None:
    """Equal bytes with another native level option are a candidate group, never a merge (#3).

    The antialias softness of a raster level is an option the serialized pixels do not carry.
    """
    document = _scene(case, "Option twin")
    paint = case.mutate("level.import", document, path=str(case.fixture), name="Paint", dpi=120)
    twin = case.mutate("level.duplicate", document, level_id=paint["level_id"], name="PaintTwin")
    twin_id = twin["level"]["level_id"]
    case.mutate(
        "level.settings.set", document, level_id=twin_id, settings={"antialias_softness": 10}
    )
    job = case.mutate("cast.duplicates.submit", document)["job_id"]
    case.assertEqual(case.wait_job(job)["status"], "completed")
    rows = _rows(case, job)
    first, second = rows[paint["level_id"]], rows[twin_id]
    case.assertEqual((first["group"], second["group"]), (0, 0))
    case.assertEqual(first["content_sha256"], second["content_sha256"])
    case.assertIn("options", second["differences"])
    case.assertFalse(second["compatible_with_group_first"])
    plan = _read(
        case,
        "cast.consolidation.plan",
        document,
        job_id=job,
        survivor_level_id=paint["level_id"],
        duplicate_level_ids=[twin_id],
    )
    case.assertEqual([item["reason"] for item in plan["blockers"]], ["incompatible"])
    case.assertIsNone(plan["plan_digest"])


@acceptance_case(shared_worker=True)
def duplicates_with_other_drawing_numbers_are_never_merged(case: NativeAcceptance) -> None:
    """Another drawing number is no duplicate that can merge, whatever the pixels hold (#3).

    A level the twin of the first one but for the number of its second drawing either does not
    group (the serialization names the number) or groups with `drawing_ids` among its
    differences; the plan blocks it either way and has no digest.
    """
    scene = _twin_scene(case, "Renumbered twin")
    document = scene["document"]
    case.mutate(
        "drawing.renumber",
        document,
        level_id=scene["twin"],
        mapping=[{"drawing_id": _drawing(2), "destination_drawing_id": _drawing(3)}],
        sharing="all_exposures",
    )
    job = _search(case, scene)
    twin = _rows(case, job)[scene["twin"]]
    if twin["group"] is not None:
        case.assertIn("drawing_ids", twin["differences"])
    plan = _read(case, "cast.consolidation.plan", document, **_plan_args(scene, job))
    reasons = {item["reason"] for item in plan["blockers"]}
    case.assertTrue(reasons and reasons <= {"not_identical", "incompatible"}, reasons)
    case.assertFalse(plan["admissible"])
    case.assertIsNone(plan["plan_digest"])
    _refused(
        case,
        "cast.consolidate",
        document,
        "unsupported_target",
        **_plan_args(scene, job),
        plan_digest=ZERO_DIGEST,
    )


@acceptance_case(shared_worker=True)
def consolidation_refuses_a_locked_exposing_column(case: NativeAcceptance) -> None:
    """A locked column that shows a duplicate blocks its consolidation until it is unlocked (F6).

    The plan names `locked_column`, has no digest and cast.consolidate merges nothing; once the
    column is unlocked and the cast searched again, the same pair merges.
    """
    scene = _twin_scene(case, "Locked twin")
    document = scene["document"]
    case.mutate("column.update", document, column_id=scene["column"], locked=True)
    job = _search(case, scene)
    _blocked_plan(case, scene, job, ["locked_column"])
    names = sorted(row["name"] for row in _organization(case, document)["levels"])
    case.assertEqual(names, ["Hero", "Other", "Twin"])
    case.mutate("column.update", document, column_id=scene["column"], locked=False)
    again = _search(case, scene)
    plan = _read(case, "cast.consolidation.plan", document, **_plan_args(scene, again))
    case.assertTrue(plan["admissible"], plan["blockers"])
    case.assertRegex(plan["plan_digest"], "^[0-9a-f]{64}$")
    merged = case.mutate(
        "cast.consolidate", document, **_plan_args(scene, again), plan_digest=plan["plan_digest"]
    )
    case.assertEqual(merged["removed_level_ids"], [scene["twin"]])


def _wide_scene(case: NativeAcceptance, name: str) -> dict[str, Any]:
    """The twin scene with two columns that each span a million rows of another level.

    Together with the twin's column they pass the usage walk's bounds: 1,000,000 cells for a
    level's scan and 2,000,000 for the removal inventory.
    """
    scene = _twin_scene(case, name)
    wide = []
    for label in ("Wide A", "Wide B"):
        column = case.mutate("column.create", scene["document"], name=label)["column_id"]
        for frame in (0, WIDE_END):
            case.mutate(
                "column.expose",
                scene["document"],
                column_id=column,
                level_id=scene["other"],
                drawing_id=_drawing(1),
                start_frame=frame,
                length=1,
            )
        wide.append(column)
    return {**scene, "wide": wide}


def _truncated_removal_plan(case: NativeAcceptance, plan: dict[str, Any]) -> None:
    case.assertFalse(plan["inventory"]["complete"])
    case.assertEqual(plan["inventory"]["reasons"], ["budget"])
    case.assertIsNone(plan["plan_digest"])
    case.assertEqual(plan["removable_level_ids"], [])
    case.assertEqual(len(plan["levels"]), 3)
    for row in plan["levels"]:
        case.assertFalse(row["removable"])
        case.assertEqual(row["blockers"][0], "inventory_incomplete")
        case.assertIsNone(row["removal_digest"])
    case.assertEqual(
        {row["reason"] for row in plan["blocked"]}, {"inventory_incomplete", "exposed"}
    )


@acceptance_case
def plans_over_a_truncated_walk_name_the_blocker_and_carry_no_digest(
    case: NativeAcceptance,
) -> None:
    """Past its bounds a usage walk blocks the removal and consolidation plans (PRD-07 #4, #7, F9).

    The consolidation plan blocks the duplicate as `inventory_incomplete` (cell_limit) and the
    removal plan reports an incomplete inventory (budget), a blocker on every level and no
    digest anywhere; with the wide columns gone the same plan is complete and has its digest.
    """
    scene = _wide_scene(case, "Truncated plans")
    document = scene["document"]
    job = _search(case, scene)
    plan = _read(case, "cast.consolidation.plan", document, **_plan_args(scene, job))
    blocker = plan["blockers"][0]
    case.assertEqual(
        (blocker["level_id"], blocker["reason"], blocker["detail"]),
        (scene["twin"], "inventory_incomplete", "cell_limit"),
    )
    _blocked_plan(case, scene, job, ["inventory_incomplete"])
    _truncated_removal_plan(case, _read(case, "cast.removal.plan", document))
    for column in scene["wide"]:
        case.mutate("column.delete", document, column_id=column)
    complete = _read(case, "cast.removal.plan", document)
    case.assertTrue(complete["inventory"]["complete"])
    case.assertEqual(complete["inventory"]["reasons"], [])
    case.assertRegex(complete["plan_digest"], "^[0-9a-f]{64}$")


@acceptance_case
def relink_probe_over_a_truncated_walk_blocks_the_relink(case: NativeAcceptance) -> None:
    """A level whose exposures pass the scan bound is probed with an `inventory_incomplete`
    blocker and its relink is refused as `resource_limit`, level and revision untouched
    (PRD-07 #7, F9).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Wide relink")
    old = case.inputs / "wide-old"
    _images(old, {"a.png": 10, "b.png": 20})
    level = _import(case, document, old, "Art", file_names=["a.png", "b.png"])
    first = _column(case, document, "Wide A", level, [1, 2])
    case.mutate(
        "column.expose",
        document,
        column_id=first["column_id"],
        level_id=level,
        drawing_id=_drawing(1),
        start_frame=WIDE_END,
        length=1,
    )
    _column(case, document, "Wide B", level, [1])
    new = case.inputs / "wide-new"
    _images(new, {"a.png": 60, "b.png": 70})
    job, report = _probe(case, document, level, new, file_names=["a.png", "b.png"])
    blockers = {item["code"]: item["detail"] for item in report["blockers"]}
    case.assertEqual(blockers, {"inventory_incomplete": "cell_limit"})
    before = case.revisions[document]
    error = _relink_refused(case, document, "resource_limit", level, job, report["probe_digest"])
    case.assertEqual(error["details"]["blockers"][0]["code"], "inventory_incomplete")
    case.assertEqual(_revision(case, document), before)
    case.assertEqual(_numbers(case, document, level), [1, 2])


def _modes(directory: Path) -> dict[Path, int]:
    return {path: stat.S_IMODE(path.stat().st_mode) for path in [directory, *directory.iterdir()]}


def _freeze(case: NativeAcceptance, directory: Path) -> dict[Path, int]:
    """Make a source folder read-only; the cleanup restores it so the case folder can go."""
    modes = _modes(directory)
    for path in modes:
        path.chmod(0o555 if path == directory else 0o444)

    def restore() -> None:
        for path, mode in modes.items():
            os.chmod(path, mode | stat.S_IWUSR)

    case.addCleanup(restore)
    return _modes(directory)


@acceptance_case
def read_only_sources_are_read_and_never_written(case: NativeAcceptance) -> None:
    """A relink and a make-local read sources that are read-only and leave them as they were (F6).

    Neither tool writes an input root: the files, their times and their modes are the same
    after a relink from one read-only folder and a make-local of another.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Read only")
    old = case.inputs / "frozen-old"
    _images(old, {"a.png": 10})
    level = _import(case, document, old, "Art", file_names=["a.png"])
    new = case.inputs / "frozen-new"
    _sequence(new, "scan", {1: 110})
    frozen = _freeze(case, new)
    tree = _tree(new)
    job, report = _probe(
        case, document, level, new, sequence_prefix="scan", sequence_extension="png"
    )
    case.assertEqual(report["blockers"], [])
    case.assertTrue(_relink(case, document, level, job, report)["changed"])
    linked, source, _digests = _linked(case, document, "Frozen", "frozen-link")
    held = _freeze(case, source)
    kept = _tree(source)
    case.assertTrue(case.mutate("cast.level.make_local", document, level_id=linked)["changed"])
    case.assertEqual((_tree(new), _tree(source)), (tree, kept))
    case.assertEqual((_modes(new), _modes(source)), (frozen, held))
    case.assertEqual(_provenance(case, document, linked)["level_path"], "private_store")


@acceptance_case(shared_worker=True)
def a_removed_level_returns_with_the_package_saved_before(case: NativeAcceptance) -> None:
    """The previous state of a removed level is the package saved before (PRD-07 #4).

    The detached worker keeps no undo history: a level with its folder, tags, cover and
    collection is removed from a planned digest, and the package saved before the removal
    opens with all of it back.
    """
    scene = _organized_scene(case, "Removed and restored")
    document, hero = scene["document"], scene["hero"]
    before = _shape(_organization(case, document))
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "pre-removal"))
    plan = _read(case, "cast.removal.plan", document, level_ids=[hero])
    case.assertEqual(plan["removable_level_ids"], [hero])
    removed = case.mutate(
        "level.remove",
        document,
        level_id=hero,
        exposure_policy="refuse",
        collection_policy="drop",
        removal_digest=plan["levels"][0]["removal_digest"],
    )
    case.assertEqual(removed["collection_memberships_dropped"], 1)
    after = _organization(case, document)
    case.assertEqual([row["name"] for row in after["levels"]], ["Prop"])
    case.assertNotEqual(_shape(after), before)
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    restored = _organization(case, reopened)
    case.assertEqual(_shape(restored), before)
    row = next(item for item in restored["levels"] if item["name"] == "Hero")
    case.assertEqual(_numbers(case, reopened, row["level_id"]), [1, 2])


def _held_job(case: NativeAcceptance, job: str, kind: str) -> None:
    """The job stays running while the fault holds it."""
    time.sleep(0.4)
    held = case.success("job.status", {"job_id": job})
    case.assertEqual((held["kind"], held["status"]), (kind, "running"), held)


@acceptance_case(worker_only=HOLD.format("cast:duplicates_hold"))
def canceled_duplicates_search_ends_canceled_and_changes_nothing(case: NativeAcceptance) -> None:
    """A search held while it runs is canceled: no rows, no plan and an untouched document (F4).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    from mcp_failure_cases import _fault_worker

    _fault_worker(case, "duplicates-hold", "--test-write-fault", "cast:duplicates_hold")
    scene = _twin_scene(case, "Canceled search")
    document = scene["document"]
    before = _organization(case, document)
    job = case.mutate("cast.duplicates.submit", document)["job_id"]
    _held_job(case, job, "cast_duplicates")
    asked = case.success("job.cancel", case.write_params(None, {"job_id": job}))
    case.assertIn(asked["status"], {"cancellation_requested", "canceled"})
    ended = case.wait_job(job)
    case.assertEqual(ended["status"], "canceled", ended)
    case.assertIsNone(ended["duplicates"]["groups"])
    case.assertEqual(case.failure("job.result", {"job_id": job})["code"], "result_unavailable")
    plan = {"document_id": document, "expected_revision": case.revisions[document]}
    error = case.failure("cast.consolidation.plan", {**plan, **_plan_args(scene, job)})
    case.assertEqual(error["code"], "result_unavailable")
    case.assertEqual(_revision(case, document), case.revisions[document])
    case.assertEqual(_organization(case, document), before)


@acceptance_case(worker_only=HOLD.format("cast:relink_hold"))
def relink_probe_cancel_always_ends_canceled(case: NativeAcceptance) -> None:
    """A probe held before its first copy is canceled: no private folder, no result, no plan
    to apply and an untouched level (PRD-07 F4).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    from mcp_failure_cases import _fault_worker

    _fault_worker(case, "relink-hold", "--test-write-fault", "cast:relink_hold")
    document = case.create("Held probe")
    old = case.inputs / "held-old"
    _images(old, {"a.png": 10})
    level = _import(case, document, old, "Art", file_names=["a.png"])
    new = case.inputs / "held-new"
    _images(new, {"a.png": 60})
    before = case.revisions[document]
    started = case.mutate(
        "cast.relink.probe",
        document,
        level_id=level,
        source_directory=str(new),
        file_names=["a.png"],
    )
    job = started["job_id"]
    _held_job(case, job, "relink_probe")
    case.assertEqual(len(_probe_folders(case)), 1)
    asked = case.success("job.cancel", case.write_params(None, {"job_id": job}))
    case.assertEqual(asked["status"], "canceled")
    case.assertEqual(case.wait_job(job)["status"], "canceled")
    case.assertEqual(_probe_folders(case), [])
    case.assertEqual(case.failure("job.result", {"job_id": job})["code"], "result_unavailable")
    _relink_refused(case, document, "result_unavailable", level, job, ZERO_DIGEST)
    case.assertEqual(_revision(case, document), before)
    case.assertEqual(_numbers(case, document, level), [1])


def _library_row(case: NativeAcceptance, document: str, level: str) -> dict[str, Any]:
    items = _read(case, "cast.list", document)["items"]
    return next(row for row in items if row["level_id"] == level)


@acceptance_case(worker_only=HOLD.format("intake:library_origin"))
def make_local_leaves_a_recorded_library_origin_alone(case: NativeAcceptance) -> None:
    """A linked level that also records a native Library origin keeps that origin through
    make-local while its ownership moves from the input root to the private store (PRD-07 #2).

    A test fault makes the import record the origin a level inserted from the Library has
    (`local_copy`); make-local copies the files, rewrites the intake record and never reads
    or writes the origin.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    from mcp_failure_cases import _fault_worker

    _fault_worker(case, "origin", "--test-write-fault", "intake:library_origin")
    document = case.create("Origin")
    level, source, _digests = _linked(case, document, "Origin", "origin-link")
    _column(case, document, "Col", level, [1, 2, 3])
    before = _library_row(case, document, level)
    recorded = before["library"]
    case.assertEqual(
        (recorded["relationship"], recorded["item_id"], recorded["item_path"]),
        ("local_copy", "test-library-item", "templates/Origin.tnz"),
    )
    case.assertEqual((recorded["kind"], recorded["revision"]), ("rig", 3))
    case.assertEqual(_provenance(case, document, level)["level_path"], "linked_source")
    tree = _tree(source)
    case.assertTrue(case.mutate("cast.level.make_local", document, level_id=level)["changed"])
    after = _library_row(case, document, level)
    case.assertEqual(after["library"], recorded)
    case.assertEqual(after["native_cast_id"], before["native_cast_id"])
    case.assertNotEqual(after["coded_path"], before["coded_path"])
    record = _provenance(case, document, level)
    case.assertEqual(
        (record["level_path"], record["made_local"]["from"]), ("private_store", "link")
    )
    case.assertFalse(case.mutate("cast.level.make_local", document, level_id=level)["changed"])
    case.assertEqual(_library_row(case, document, level)["library"], recorded)
    case.assertEqual(_tree(source), tree)
