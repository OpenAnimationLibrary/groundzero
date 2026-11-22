"""Step 5 of the W7 production journey: the character in the Library, inserted and posed.

A character is published as a template (then as a new revision: the previous level folder is
kept untouched), opened read-only from a pinned private copy of the Library item, imported as an
editable document carrying its Library origin, and inserted into a second document with
`library.insert`. A pose set is published and loaded into another rig. The worker holds the
Library root for writing (`--shared-root library=`, `--shared-write library`), so every call of
these steps runs inside the shared-file guard: only the declared Library tools may change it.
"""

from __future__ import annotations

from typing import TYPE_CHECKING

from mcp_library_write_cases import (
    ONE,
    _imported,
    _load,
    _offsets,
    _open_item,
    _pins,
    _poses,
    character,
    publish_new,
    publish_revision,
)
from mcp_studio_palette_cases import tree_digest

if TYPE_CHECKING:
    from pathlib import Path

    from mcp_w7_journey_base import JourneyCase


def template(case: JourneyCase, root: Path) -> tuple[str, list[str]]:
    """Publish the character, then a revision of it; return the character's document."""
    document = character(case)
    published = publish_new(case, document)
    case.assertEqual(
        (published["item_revision"], published["level_folder"]), (1, "templates/Hero_r1")
    )
    first = tree_digest(root / "templates" / "Hero_r1")
    revised = publish_revision(case, document, published)
    case.assertEqual((revised["item_id"], revised["item_revision"]), (published["item_id"], 2))
    case.assertEqual(revised["retained_level_folders"], ["templates/Hero_r1"])
    case.assertEqual(tree_digest(root / "templates" / "Hero_r1"), first)
    return document, [
        "library.publish makes the character a template; a new revision keeps the previous "
        "level folder byte for byte and the sidecar's item id",
    ]


def insertion(case: JourneyCase) -> list[str]:
    """Open the template read-only, import it editable, insert it into a second document."""
    opened = _open_item(case, "Hero", _pins(case, "Hero"))
    origin = opened["library_origin"]
    case.assertEqual(opened["load"]["levels_failed"], 0)
    source = _imported(case, opened["document_id"])
    case.assertEqual(source["provenance"]["source"]["library_origin"], origin)
    target = case.create("Shot")
    own = case.mutate("level.create", target, name="Hero", format="vector")["level_id"]
    case.mutate("drawing.create", target, level_id=own, drawing_id=ONE, format="vector")
    arguments = {
        "source_document_id": source["document_id"],
        "source_revision": case.revisions[source["document_id"]],
        "name": "HeroRig",
        "column_index": 0,
        "start_frame": 2,
        "camera": "keep_source",
    }
    refused = case.failure(
        "library.insert", case.write_params(target, {**arguments, "level_collision": "reject"})
    )
    case.assertEqual(refused["code"], "name_conflict")
    inserted = case.mutate("library.insert", target, **arguments, level_collision="rename")
    case.assertEqual(inserted["instance_rows"], {"start_row": 2, "end_row": 3})
    case.assertEqual([row["renamed"] for row in inserted["level_map"]], [True])
    saved = case.mutate("scene.save_copy", target, directory=str(case.workspace / "shot"))
    case.assertTrue(saved["verified_drawings"] >= 1)
    return [
        "scene.open_read_only library_item, scene.import_plan and scene.import_editable carry the "
        "Library origin; library.insert adds the character to a second document as a sub-xsheet "
        "(a name collision is refused, then renamed) and the shot saves"
    ]


def poses(case: JourneyCase) -> list[str]:
    """A pose set published from one rig and loaded into another by name."""
    source = _poses(case)
    case.mutate("pose.capture", source["document"], name="Reach", frame=5)
    published = case.mutate(
        "library.pose_set.publish",
        source["document"],
        name="Moves",
        target={"mode": "new", "on_collision": "reject"},
    )
    case.assertEqual((published["kind"], published["poses"]), ("pose_set", 1))
    target = _poses(case)
    loaded = _load(case, target["document"], published["file_revision"], collision_policy="refuse")
    case.assertEqual(loaded["added"], ["Reach"])
    case.assertEqual(_offsets(case, target["document"]), _offsets(case, source["document"]))
    return ["library.pose_set.publish and .load carry a pose into another rig by name"]


def run(case: JourneyCase, root: Path) -> list[str]:
    """Step 5: the template, its insertion and the pose set."""
    _document, proved = template(case, root)
    proved += insertion(case)
    proved += poses(case)
    return proved
