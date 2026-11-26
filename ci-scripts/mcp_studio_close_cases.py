"""Studio palette cases that close PRD-09 (#1, #3, #6, #8, F5): the animated flag, the revisions
of import and move receipts, the write policy and the plan's statement about unknown consumers,
what a receipt names, and a write step that fails.

Every case runs on a worker started with `--shared-root studio_palettes=...` and
`--shared-write studio_palettes`, as the cases of `mcp_studio_write_cases.py` do.
"""

from __future__ import annotations

from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_palette_link_cases import PALETTE_ID, WARM, WARM_STYLES, level, pin, refuse, studio_text
from mcp_rig_cases import _revision
from mcp_studio_lifecycle_cases import ROOT, commit, preview, revision
from mcp_studio_palette_cases import tree_digest
from mcp_studio_write_cases import GLOBAL, leftovers, linked_level, publish, writable_studio
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

FAULT = "needs --test-write-fault {}, which the adapter never passes"
MOVING_ID = "1700000002_2222222222222222222"
ANIMATION = (
    '<animation><style id="1"><keyframe frame="0">color_1 3 10 20 30 255</keyframe>'
    '<keyframe frame="5">color_1 3 90 80 70 255</keyframe></style></animation>'
)
COLORS = "studio_palette.reference_colors.apply"


def animated_palette(palette_id: str) -> bytes:
    """The Warm palette with two keyframes on its style 1, as the native writer lays them out."""
    return studio_text(palette_id, WARM_STYLES).replace(
        b"</palette>", ANIMATION.encode() + b"</palette>"
    )


@acceptance_case
def studio_palette_inspect_reports_an_animated_palette(case: NativeAcceptance) -> None:
    """An animated studio palette is inspected as animated, with the keys of each style, and
    the writes that would reach it refuse it; a plain palette is not animated (PRD-09 #1).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    root = writable_studio(case)
    moving = root / GLOBAL / "Moving.tpl"
    moving.write_bytes(animated_palette(MOVING_ID))
    plain = case.success("studio_palette.inspect", {"root": ROOT, "path": WARM})
    case.assertFalse(plain["animated"])
    path = f"{GLOBAL}/Moving.tpl"
    inspected = case.success("studio_palette.inspect", {"root": ROOT, "path": path})
    case.assertTrue(inspected["animated"])
    case.assertEqual(inspected["palette_id"], MOVING_ID)
    case.assertEqual([style["keyframe_count"] for style in inspected["styles"]], [0, 2, 0, 0])
    colors = [{"style_id": 2, "color": {"r": 1, "g": 2, "b": 3}}]
    request = {"operation": COLORS, "root": ROOT, "path": path, "colors": colors}
    request["expected_file_revision"] = revision(moving)
    refused = case.failure("studio_palette.preview", {"request": request})
    case.assertEqual(refused["code"], "unsupported_palette")
    case.assertEqual(refused["details"]["reason"], "out_of_profile")
    source = case.inputs / "Moving.tpl"
    source.write_bytes(animated_palette("moving_2"))
    details = refuse(
        case,
        "studio_palette.import",
        None,
        "unsupported_palette",
        source_path=str(source),
        root=ROOT,
        folder="",
        name="Moving",
        on_collision="reject",
    )
    case.assertEqual(details["reason"], "animated")
    case.assertFalse((root / "Moving.tpl").exists())


@acceptance_case
def studio_palette_import_and_move_receipts_carry_the_files_revision(
    case: NativeAcceptance,
) -> None:
    """The receipts of an import and of a move carry the revision of the file at its new
    place, equal to the file's SHA-256 hashed here (PRD-09 #3).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    root = writable_studio(case)
    source = case.inputs / "Receipt.tpl"
    source.write_bytes(studio_text("receipt_1", WARM_STYLES))
    imported = case.mutate(
        "studio_palette.import",
        None,
        source_path=str(source),
        root=ROOT,
        folder=GLOBAL,
        name="Receipt",
        on_collision="reject",
    )
    written = root / imported["path"]
    case.assertEqual(imported["file_revision"], revision(written))
    case.assertEqual(imported["source"]["file_revision"], revision(source))
    case.assertEqual(
        [
            (row["path"], row["action"], row["file_revision"])
            for row in imported["effects"]["shared_files"]
        ],
        [(imported["path"], "created", revision(written))],
    )
    moved = commit(
        case,
        "studio_palette.move",
        {
            "root": ROOT,
            "path": imported["path"],
            "destination_folder": GLOBAL,
            "new_name": "Receipt Moved.tpl",
            "expected_revision": imported["file_revision"],
        },
    )
    destination = root / moved["destination"]
    case.assertEqual(moved["file_revision"], revision(destination))
    row = moved["effects"]["shared_files"][0]
    case.assertEqual(
        (row["action"], row["path"], row["destination"]),
        ("moved", imported["path"], moved["destination"]),
    )
    case.assertEqual(
        (row["previous_file_revision"], row["file_revision"]),
        (imported["file_revision"], revision(destination)),
    )
    case.assertFalse(written.exists())


def _recolor(root: Path) -> dict[str, Any]:
    """A reference-color write that recolors the Warm palette's own style 2."""
    return {
        "root": ROOT,
        "path": WARM,
        "expected_file_revision": revision(root / WARM),
        "colors": [{"style_id": 2, "color": {"r": 1, "g": 2, "b": 3}}],
    }


@acceptance_case
def studio_palette_write_through_needs_a_policy_and_the_plan_states_unknown_consumers(
    case: NativeAcceptance,
) -> None:
    """A shared write without write_policy is refused with the root unchanged, and its plan
    names the open document that links the palette, says the inventory is partial because
    unopened scenes stay unknown, and warns what a delete does to them (PRD-09 #6).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    root = writable_studio(case)
    linked_level(case, root)
    before = tree_digest(root)
    request = _recolor(root)
    planned = preview(case, {"operation": COLORS, **request})
    plan = planned["plan"]
    case.assertEqual(
        plan["requires"], {"write_policy": "write_through", "known_consumers_decision": False}
    )
    case.assertEqual(plan["warnings"], ["editor_memory_can_overwrite"])
    consumers = plan["consumers"]
    case.assertEqual(consumers["known_open_documents"], 1)
    case.assertEqual(consumers["completeness"]["status"], "partial")
    case.assertIn("unopened_scenes_outside_scanned_roots", consumers["completeness"]["reasons"])
    case.schema_failure(
        COLORS, case.write_params(None, {**request, "plan_digest": planned["plan_digest"]})
    )
    delete = {"root": ROOT, "path": WARM, "expected_file_revision": revision(root / WARM)}
    delete["on_known_consumers"] = "proceed"
    planned = preview(case, {"operation": "studio_palette.delete", **delete})
    case.assertTrue(planned["plan"]["requires"]["known_consumers_decision"])
    case.assertEqual(
        planned["plan"]["warnings"],
        ["editor_memory_can_overwrite", "unknown_consumers_stop_updating"],
    )
    case.schema_failure(
        "studio_palette.delete",
        case.write_params(None, {**delete, "plan_digest": planned["plan_digest"]}),
    )
    case.assertEqual(tree_digest(root), before)


@acceptance_case
def studio_palette_receipt_names_its_files_and_consumers_and_claims_nothing_downstream(
    case: NativeAcceptance,
) -> None:
    """A shared-write receipt lists the file it replaced and the copy it kept, binds the
    consumers scan the plan read, and says nothing about the consumers having been updated or
    validated: the open document that links the palette is unchanged (PRD-09 #8).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    root = writable_studio(case)
    document, _level = linked_level(case, root)
    document_revision = case.revisions[document]
    before = revision(root / WARM)
    request = _recolor(root)
    plan = preview(case, {"operation": COLORS, **request})["plan"]
    target = {"kind": "studio_palette", "palette_id": PALETTE_ID}
    found = case.success("shared.consumers", {"target": target})
    case.assertEqual(plan["consumers"]["consumers_digest"], found["consumers_digest"])
    applied = commit(case, COLORS, request)
    case.assertEqual(applied["consumers_digest"], found["consumers_digest"])
    case.assertEqual(applied["palette_id"], PALETTE_ID)
    effects = applied["effects"]
    case.assertEqual(
        [
            (row["path"], row["action"], row["previous_file_revision"], row["file_revision"])
            for row in effects["shared_files"]
        ],
        [(WARM, "replaced", before, applied["file_revision"])],
    )
    case.assertEqual([row["file_revision"] for row in effects["recovery"]], [before])
    case.assertEqual((effects["document"], effects["native_undo"]), (None, "none"))
    for claim in ("consumers", "validated", "consumers_updated", "downstream"):
        case.assertNotIn(claim, applied)
    case.assertEqual(_revision(case, document), document_revision)


def _faulted_studio(case: NativeAcceptance, point: str, operation: str) -> Path:
    """The Warm studio root and a worker that fails `point` in the write named `operation`."""
    root = writable_studio(case)
    case.worker.close()
    case.worker = Worker(
        case.executable,
        case.workspace,
        case.inputs,
        case.directory / "studio-fault.stderr.log",
        shared_roots={"studio_palettes": root},
        shared_write=("studio_palettes",),
        test_arguments=("--test-write-fault", point, "--test-fault-operation", operation),
    )
    case.addCleanup(case.worker.close)
    return root


@acceptance_case(worker_only=FAULT.format("studio:publish"))
def studio_palette_publish_step_failure_leaves_nothing(case: NativeAcceptance) -> None:
    """A publication whose commit step fails is io_error at stage publish, not published: no
    palette, no staging and no lock are left, and the same publication then succeeds
    (PRD-09 F5). A studio writer is one step, so there is no partial state to report.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    root = _faulted_studio(case, "studio:publish", "publish-fails")
    document, level_id = linked_level(case, root)
    before, revision_before = tree_digest(root), case.revisions[document]
    params = case.write_params(
        document,
        {
            "level_id": level_id,
            "root": ROOT,
            "folder": GLOBAL,
            "name": "Hero",
            "on_collision": "reject",
        },
    )
    params["operation_id"] = "publish-fails"
    failed = case.failure("studio_palette.publish", params)
    case.assertEqual(
        (failed["code"], failed["details"]["cause_code"]), ("partially_applied", "io_error")
    )
    case.assertEqual(
        (failed["details"]["stage"], failed["details"]["published"]), ("publish", False)
    )
    case.assertEqual(tree_digest(root), before)
    case.assertEqual(leftovers(root), [])
    case.assertEqual(_revision(case, document), revision_before)
    published = publish(case, document, level_id, on_collision="reject")
    case.assertEqual(revision(root / published["path"]), published["file_revision"])


@acceptance_case(worker_only=FAULT.format("studio:replace"))
def studio_palette_update_step_failure_keeps_the_palette(case: NativeAcceptance) -> None:
    """An update whose replace step fails is io_error at stage publish naming the recovery path
    it would have used: the palette is the bytes it was, no recovery copy or staging is left,
    and the same plan then replaces it (PRD-09 F5).

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    root = _faulted_studio(case, "studio:replace", "replace-fails")
    document = case.create("Update fault")
    level_id = level(case, document, "vector")
    load = {"level_id": level_id, "source": pin(root), "mode": "replace", "link": "off"}
    case.mutate("palette.studio.load", document, **load)
    color = {"r": 9, "g": 8, "b": 7, "a": 255}
    case.mutate("palette.create_style", document, level_id=level_id, name="New", color=color)
    before = revision(root / WARM)
    request = {"level_id": level_id, "root": ROOT, "path": WARM, "expected_file_revision": before}
    planned = preview(
        case,
        {
            "operation": "studio_palette.update",
            "document_id": document,
            "expected_revision": case.revisions[document],
            **request,
        },
    )
    params = case.write_params(
        document,
        {**request, "write_policy": "write_through", "plan_digest": planned["plan_digest"]},
    )
    params["operation_id"] = "replace-fails"
    failed = case.failure("studio_palette.update", params)
    case.assertEqual(
        (failed["code"], failed["details"]["cause_code"], failed["details"]["stage"]),
        ("partially_applied", "io_error", "publish"),
    )
    case.assertTrue(failed["details"]["recovery_path"].startswith(".groundzero-recovery/"))
    case.assertEqual(revision(root / WARM), before)
    case.assertEqual(list(root.rglob("*.gzrecovery")), [])
    case.assertEqual(leftovers(root), [])
    case.assertEqual(_revision(case, document), case.revisions[document])
    updated = commit(
        case,
        "studio_palette.update",
        {**request, "document_id": document, "expected_revision": case.revisions[document]},
        document,
    )
    case.assertEqual(updated["previous_revision"], before)
    case.assertEqual(revision(root / WARM), updated["file_revision"])
