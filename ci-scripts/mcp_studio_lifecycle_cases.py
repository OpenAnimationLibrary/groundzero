"""Qualify previewed in-place studio palette writes: update, recolor, move, delete."""

from __future__ import annotations

import hashlib
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_palette_link_cases import PALETTE_ID, WARM, WARM_STYLES, level, pin, refuse, studio_text
from mcp_studio_write_cases import GLOBAL, writable_studio

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

ROOT = "studio_palettes"


def revision(path: Path) -> str:
    return "sha256:" + hashlib.sha256(path.read_bytes()).hexdigest()


def preview(case: NativeAcceptance, request: dict[str, Any]) -> dict[str, Any]:
    return case.success("studio_palette.preview", {"request": request})


def commit(
    case: NativeAcceptance, method: str, request: dict[str, Any], document: str | None = None
) -> dict[str, Any]:
    planned = preview(case, {"operation": method, **request})
    drop = ("document_id", "expected_revision") if document else ()
    args = {k: v for k, v in request.items() if k not in drop}
    return case.mutate(
        method, document, **args, write_policy="write_through", plan_digest=planned["plan_digest"]
    )


def recovered(root: Path, effects: dict[str, Any]) -> Path:
    return root / effects["recovery"][0]["path"]


def _check_stale_plan(case: NativeAcceptance, root: Path, document: str, level_id: str) -> None:
    request = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        "level_id": level_id,
        "root": ROOT,
        "path": WARM,
        "expected_file_revision": revision(root / WARM),
    }
    planned = preview(case, {"operation": "studio_palette.update", **request})
    (root / "Global Palettes/Other.tpl").write_bytes(
        studio_text(PALETTE_ID, WARM_STYLES).replace(b'"|-', b'"|+')
    )
    details = refuse(
        case,
        "studio_palette.update",
        document,
        "revision_conflict",
        level_id=level_id,
        root=ROOT,
        path=WARM,
        expected_file_revision=request["expected_file_revision"],
        write_policy="write_through",
        plan_digest=planned["plan_digest"],
    )
    case.assertEqual(details["scope"], "plan")
    (root / "Global Palettes/Other.tpl").unlink()


@acceptance_case
def studio_palette_update_replaces_with_recovery(case: NativeAcceptance) -> None:
    """Replace a studio palette from a level palette after a preview; keep the old bytes."""
    root = writable_studio(case)
    document = case.create("Update")
    level_id = level(case, document, "vector")
    case.mutate(
        "palette.studio.load",
        document,
        level_id=level_id,
        source=pin(root),
        mode="replace",
        link="off",
    )
    case.mutate(
        "palette.create_style",
        document,
        level_id=level_id,
        name="New",
        color={"r": 9, "g": 8, "b": 7, "a": 255},
    )
    before = revision(root / WARM)
    request = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        "level_id": level_id,
        "root": ROOT,
        "path": WARM,
        "expected_file_revision": before,
    }
    plan = preview(case, {"operation": "studio_palette.update", **request})["plan"]
    case.assertEqual(plan["style_changes"]["added"], [4])
    case.assertEqual(plan["requires"]["write_policy"], "write_through")
    _check_stale_plan(case, root, document, level_id)
    updated = commit(case, "studio_palette.update", request, document)
    case.assertEqual(updated["previous_revision"], before)
    case.assertEqual(updated["file_revision"], plan["targets"][0]["planned_file_revision"])
    case.assertEqual(revision(root / WARM), updated["file_revision"])
    case.assertEqual(revision(recovered(root, updated["effects"])), before)
    inspected = case.success("studio_palette.inspect", {"root": ROOT, "path": WARM})
    case.assertEqual((inspected["palette_id"], inspected["style_count"]), (PALETTE_ID, 5))
    case.assertEqual({style["link"]["state"] for style in inspected["styles"]}, {"source"})
    listing = case.success("studio_palette.list", {"root": ROOT, "folder": ""})
    case.assertEqual([entry["name"] for entry in listing["entries"]], [GLOBAL])


@acceptance_case
def studio_palette_reference_colors_rewrite_own_styles(case: NativeAcceptance) -> None:
    """Recolor a studio palette's own styles keeping alpha; refuse locked and linked styles."""
    root = writable_studio(case)
    request = {
        "root": ROOT,
        "path": WARM,
        "expected_file_revision": revision(root / WARM),
        "colors": [
            {"style_id": 2, "color": {"r": 1, "g": 2, "b": 3}},
            {"style_id": 3, "color": {"r": 200, "g": 100, "b": 50}},
        ],
    }
    applied = commit(case, "studio_palette.reference_colors.apply", request)
    case.assertEqual((applied["changed_style_ids"], applied["unchanged_style_ids"]), ([2], [3]))
    styles = case.success("studio_palette.inspect", {"root": ROOT, "path": WARM})["styles"]
    case.assertEqual(styles[2]["color"], {"r": 1, "g": 2, "b": 3, "a": 255})
    case.assertEqual(styles[3]["color"], {"r": 200, "g": 100, "b": 50, "a": 255})
    linked = root / GLOBAL / "Linked.tpl"
    linked.write_bytes(
        studio_text("linked_1", WARM_STYLES).replace(b'"|-linked_1-2"', b'"|+Other_9-1"')
    )
    foreign = {
        **request,
        "path": f"{GLOBAL}/Linked.tpl",
        "expected_file_revision": revision(linked),
    }
    failure = case.failure(
        "studio_palette.preview",
        {"request": {"operation": "studio_palette.reference_colors.apply", **foreign}},
    )
    case.assertEqual(failure["code"], "unsupported_style")
    locked = root / GLOBAL / "Locked.tpl"
    locked.write_bytes(
        studio_text("locked_1", WARM_STYLES).replace(b"</palette>", b"<lock>1</lock></palette>")
    )
    held = {**request, "path": f"{GLOBAL}/Locked.tpl", "expected_file_revision": revision(locked)}
    failure = case.failure(
        "studio_palette.preview",
        {"request": {"operation": "studio_palette.reference_colors.apply", **held}},
    )
    case.assertEqual(failure["code"], "locked")


@acceptance_case
def studio_palette_move_keeps_ids_and_never_overwrites(case: NativeAcceptance) -> None:
    """Move a palette and a folder within the root; case-only renames work, collisions refuse."""
    root = writable_studio(case)
    case.mutate("studio_palette.folder.create", None, root=ROOT, parent=GLOBAL, name="Sub")
    request = {
        "root": ROOT,
        "path": WARM,
        "destination_folder": f"{GLOBAL}/Sub",
        "new_name": "Warm Moved.tpl",
        "expected_revision": revision(root / WARM),
    }
    moved = commit(case, "studio_palette.move", request)
    case.assertEqual(moved["destination"], f"{GLOBAL}/Sub/Warm Moved.tpl")
    case.assertFalse((root / WARM).exists())
    found = case.success("studio_palette.find", {"palette_id": PALETTE_ID})
    case.assertEqual([match["path"] for match in found["matches"]], [moved["destination"]])
    case_only = {**request, "path": moved["destination"], "new_name": "warm moved.tpl"}
    renamed = commit(case, "studio_palette.move", case_only)
    case.assertEqual(sorted(p.name for p in (root / GLOBAL / "Sub").iterdir()), ["warm moved.tpl"])
    stale = {
        "operation": "studio_palette.move",
        "root": ROOT,
        "path": f"{GLOBAL}/Sub",
        "destination_folder": "",
        "new_name": "Sub",
        "expected_revision": "tree:" + "0" * 64,
    }
    failure = case.failure("studio_palette.preview", {"request": stale})
    case.assertEqual(failure["code"], "revision_conflict")
    tree = failure["details"]["revision"]
    folder_request = {k: v for k, v in stale.items() if k != "operation"}
    folder = commit(case, "studio_palette.move", {**folder_request, "expected_revision": tree})
    case.assertEqual(folder["destination"], "Sub")
    case.assertTrue((root / "Sub" / renamed["destination"].split("/")[-1]).is_file())
    (root / GLOBAL / "Taken.tpl").write_bytes(b"x")
    failure = case.failure(
        "studio_palette.preview",
        {
            "request": {
                "operation": "studio_palette.move",
                "root": ROOT,
                "path": "Sub/warm moved.tpl",
                "destination_folder": GLOBAL,
                "new_name": "taken.tpl",
                "expected_revision": revision(root / "Sub/warm moved.tpl"),
            }
        },
    )
    case.assertEqual(failure["code"], "already_exists")


@acceptance_case
def studio_palette_delete_respects_known_consumers(case: NativeAcceptance) -> None:
    """Refuse deleting a palette an open document links unless asked, then keep it in recovery."""
    root = writable_studio(case)
    document = case.create("Consumer")
    level_id = level(case, document, "vector")
    case.mutate(
        "palette.studio.load",
        document,
        level_id=level_id,
        source=pin(root),
        mode="merge",
        link="on",
    )
    before = revision(root / WARM)
    request = {"root": ROOT, "path": WARM, "expected_file_revision": before}
    failure = case.failure(
        "studio_palette.preview",
        {
            "request": {
                "operation": "studio_palette.delete",
                **request,
                "on_known_consumers": "reject",
            }
        },
    )
    case.assertEqual(failure["code"], "in_use")
    plan = preview(
        case, {"operation": "studio_palette.delete", **request, "on_known_consumers": "proceed"}
    )
    case.assertTrue(plan["plan"]["requires"]["known_consumers_decision"])
    case.assertEqual(plan["plan"]["consumers"]["known_open_documents"], 1)
    deleted = commit(case, "studio_palette.delete", {**request, "on_known_consumers": "proceed"})
    case.assertFalse((root / WARM).exists())
    kept = root / deleted["recovery_path"]
    case.assertEqual(revision(kept), before)
    case.assertTrue(deleted["recovery_path"].startswith(".groundzero-recovery/"))
    case.assertTrue(kept.name.endswith(".tpl.gzrecovery"))
    case.assertEqual(case.success("studio_palette.find", {"palette_id": PALETTE_ID})["matches"], [])
    links = case.success(
        "palette.links",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "level_id": level_id,
        },
    )
    case.assertEqual(links["styles"][2]["source"]["status"], "missing")
    case.assertEqual(links["styles"][2]["color"], {"r": 10, "g": 20, "b": 30, "a": 255})


@acceptance_case
def studio_palette_folder_delete_removes_only_empty_folders(case: NativeAcceptance) -> None:
    """Remove an empty folder and its OS metadata files; refuse non-empty and pinned folders."""
    root = writable_studio(case)
    (root / GLOBAL / "Empty").mkdir()
    (root / GLOBAL / "Empty" / ".DS_Store").write_bytes(b"meta")
    removed = case.mutate("studio_palette.folder.delete", None, root=ROOT, path=f"{GLOBAL}/Empty")
    case.assertTrue(removed["removed"])
    case.assertFalse((root / GLOBAL / "Empty").exists())
    (root / GLOBAL / "Full").mkdir()
    (root / GLOBAL / "Full" / "Keep.tpl").write_bytes(b"x")
    refuse(
        case,
        "studio_palette.folder.delete",
        None,
        "already_exists",
        root=ROOT,
        path=f"{GLOBAL}/Full",
    )
    refuse(case, "studio_palette.folder.delete", None, "invalid_path", root=ROOT, path=GLOBAL)
    case.assertTrue((root / GLOBAL / "Full" / "Keep.tpl").exists())
