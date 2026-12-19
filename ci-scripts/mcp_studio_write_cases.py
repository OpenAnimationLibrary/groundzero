"""Qualify additive studio palette writes and consumer discovery on the native worker."""

from __future__ import annotations

import json
import re
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_palette_link_cases import PALETTE_ID, WARM, WARM_STYLES, level, pin, refuse, studio_text
from mcp_studio_palette_cases import call, shared_worker, tree_digest
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

MINTED = re.compile(r"^[0-9]{10}_[0-9]{19}$")
GLOBAL = "Global Palettes"


def writable_studio(case: NativeAcceptance, *, write: bool = True) -> Path:
    """Build a studio root with the Warm palette and switch the case to a worker writing it."""
    root = case.directory / "studio"
    (root / GLOBAL).mkdir(parents=True)
    (root / WARM).write_bytes(studio_text(PALETTE_ID, WARM_STYLES))
    # Retire the default worker before the replacement opens the same journal.
    # Explicit concurrent readers in the individual cases remain independent.
    case.worker.close()
    case.worker = shared_worker(
        case, {"studio_palettes": root}, ("studio_palettes",) if write else ()
    )
    return root


def linked_level(case: NativeAcceptance, root: Path) -> tuple[str, str]:
    """A vector level whose palette carries Warm's styles linked on."""
    document = case.create("Publish")
    level_id = level(case, document, "vector")
    case.mutate(
        "palette.studio.load",
        document,
        level_id=level_id,
        source=pin(root),
        mode="merge",
        link="on",
    )
    return document, level_id


def publish(case: NativeAcceptance, document: str, level_id: str, **extra: Any) -> dict[str, Any]:
    params = {"level_id": level_id, "root": "studio_palettes", "folder": GLOBAL, "name": "Hero"}
    return case.mutate("studio_palette.publish", document, **{**params, **extra})


def leftovers(root: Path) -> list[str]:
    return sorted(path.name for path in root.rglob(".g*"))


def _check_published(case: NativeAcceptance, root: Path, published: dict[str, Any]) -> None:
    case.assertRegex(published["palette_id"], MINTED)
    case.assertEqual(published["path"], f"{GLOBAL}/Hero.tpl")
    case.assertEqual(published["style_count"], 5)
    case.assertEqual([row["style_id"] for row in published["dropped_links"]], [2, 3, 4])
    created = published["effects"]["shared_files"][0]
    case.assertEqual(
        (created["action"], created["file_revision"]), ("created", published["file_revision"])
    )
    reader = shared_worker(case, {"studio_palettes": root})
    inspected = call(
        case,
        reader,
        "studio_palette.inspect",
        {"root": "studio_palettes", "path": published["path"]},
    )
    case.assertEqual(inspected["palette_id"], published["palette_id"])
    case.assertEqual(inspected["file_revision"], published["file_revision"])
    case.assertEqual({style["link"]["state"] for style in inspected["styles"]}, {"source"})
    case.assertEqual(inspected["styles"][2]["color"], {"r": 10, "g": 20, "b": 30, "a": 255})


@acceptance_case
def studio_palette_publish_rebinds_and_never_overwrites(case: NativeAcceptance) -> None:
    """Publish a level palette under a new id, drop foreign links, refuse or suffix collisions."""
    root = writable_studio(case)
    document, level_id = linked_level(case, root)
    revision = case.revisions[document]
    published = publish(case, document, level_id, on_collision="reject")
    case.assertEqual(case.revisions[document], revision)
    _check_published(case, root, published)
    before = (root / published["path"]).read_bytes()
    details = refuse(
        case,
        "studio_palette.publish",
        document,
        "already_exists",
        level_id=level_id,
        root="studio_palettes",
        folder=GLOBAL,
        name="hero",
        on_collision="reject",
    )
    case.assertEqual(details["name"], "hero.tpl")
    again = publish(case, document, level_id, on_collision="suffix")
    case.assertEqual(again["path"], f"{GLOBAL}/Hero2.tpl")
    case.assertNotEqual(again["palette_id"], published["palette_id"])
    case.assertEqual((root / published["path"]).read_bytes(), before)
    case.assertEqual(leftovers(root), [])


@acceptance_case
def studio_palette_writes_need_the_write_grant_and_the_lock(case: NativeAcceptance) -> None:
    """Refuse writes to a read-only root and while another host holds the root's lock."""
    root = writable_studio(case, write=False)
    document = case.create("Grant")
    level_id = level(case, document, "vector")
    before = tree_digest(root)
    details = refuse(
        case,
        "studio_palette.publish",
        document,
        "path_denied",
        level_id=level_id,
        root="studio_palettes",
        folder=GLOBAL,
        name="X",
        on_collision="reject",
    )
    case.assertEqual(details["reason"], "write_not_granted")
    case.assertEqual(tree_digest(root), before)
    case.worker = shared_worker(case, {"studio_palettes": root}, ("studio_palettes",))
    lock = root / ".groundzero.lock"
    lock.write_text(json.dumps({"host": "another-machine.invalid", "pid": 1}))
    details = refuse(
        case,
        "studio_palette.folder.create",
        None,
        "locked",
        root="studio_palettes",
        parent=GLOBAL,
        name="Props",
    )
    case.assertEqual(details["kind"], "shared_lock")
    case.assertEqual(details["holder"]["host"], "another-machine.invalid")
    case.assertFalse((root / GLOBAL / "Props").exists())
    lock.unlink()
    created = case.mutate(
        "studio_palette.folder.create", None, root="studio_palettes", parent=GLOBAL, name="Props"
    )
    case.assertTrue(created["created"])
    case.assertFalse(lock.exists())


@acceptance_case
def studio_palette_folder_create_is_additive(case: NativeAcceptance) -> None:
    """Create a folder once; a repeat is a no-op and case-folded twins or files are refused."""
    root = writable_studio(case)
    created = case.mutate(
        "studio_palette.folder.create", None, root="studio_palettes", parent=GLOBAL, name="Props"
    )
    case.assertEqual((created["path"], created["created"]), (f"{GLOBAL}/Props", True))
    case.assertEqual(created["effects"]["shared_files"][0]["action"], "directory_created")
    again = case.mutate(
        "studio_palette.folder.create", None, root="studio_palettes", parent=GLOBAL, name="Props"
    )
    case.assertFalse(again["created"])
    case.assertEqual(again["effects"]["shared_files"], [])
    for name in ("props", "Warm.tpl"):
        refuse(
            case,
            "studio_palette.folder.create",
            None,
            "already_exists",
            root="studio_palettes",
            parent=GLOBAL,
            name=name,
        )
    refuse(
        case,
        "studio_palette.folder.create",
        None,
        "not_found",
        root="studio_palettes",
        parent="Absent",
        name="Props",
    )
    case.assertTrue((root / GLOBAL / "Props").is_dir())


@acceptance_case
def studio_palette_import_reads_tpl_and_pli(case: NativeAcceptance) -> None:
    """Import a level palette file and a vector level's palette as new studio palettes."""
    root = writable_studio(case)
    source = case.inputs / "Loose.tpl"
    source.write_bytes(studio_text("loose_1", WARM_STYLES))
    imported = case.mutate(
        "studio_palette.import",
        None,
        source_path=str(source),
        root="studio_palettes",
        folder="",
        name="Loose",
        on_collision="reject",
    )
    case.assertEqual((imported["source"]["format"], imported["style_count"]), ("tpl", 4))
    case.assertEqual(len(imported["dropped_links"]), 4)
    case.assertRegex(imported["palette_id"], MINTED)
    document = case.create("Vector source")
    level_id = level(case, document, "vector")
    case.mutate(
        "palette.create_style",
        document,
        level_id=level_id,
        name="Lime",
        color={"r": 1, "g": 250, "b": 3, "a": 255},
    )
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "vector-pkg"))
    pli = next(Path(saved["package_directory"]).rglob("*.pli"))
    from_pli = case.mutate(
        "studio_palette.import",
        None,
        source_path=str(pli),
        root="studio_palettes",
        folder=GLOBAL,
        name="FromVector",
        on_collision="reject",
    )
    case.assertEqual((from_pli["source"]["format"], from_pli["style_count"]), ("pli", 3))
    inspected = case.success(
        "studio_palette.inspect", {"root": "studio_palettes", "path": from_pli["path"]}
    )
    case.assertEqual(inspected["styles"][2]["name"], "Lime")
    texture = case.inputs / "Texture.tpl"
    texture.write_bytes(
        studio_text("tex_1", WARM_STYLES[:2]).replace(
            b'"Sky Blue \xc3\xa9" 3 10 20 30 255', b"line 2 1 2 3 255 0 1"
        )
    )
    refuse(
        case,
        "studio_palette.import",
        None,
        "unsupported_style",
        source_path=str(texture),
        root="studio_palettes",
        folder="",
        name="Texture",
        on_collision="reject",
    )
    case.assertFalse((root / "Texture.tpl").exists())


@acceptance_case
def shared_consumers_lists_documents_and_scanned_palettes(case: NativeAcceptance) -> None:
    """Find an open document and a level palette file linked to a studio palette id."""
    root = writable_studio(case)
    document, level_id = linked_level(case, root)
    level_palette = root / "Scene palettes" / "Level.tpl"
    level_palette.parent.mkdir()
    level_palette.write_bytes(
        studio_text(PALETTE_ID, WARM_STYLES)
        .replace(f' name="{PALETTE_ID}"'.encode(), b"")
        .replace(f'"|-{PALETTE_ID}-1"'.encode(), f'"|+{PALETTE_ID}-1"'.encode())
    )
    found = case.success(
        "shared.consumers", {"target": {"kind": "studio_palette", "palette_id": PALETTE_ID}}
    )
    case.assertEqual(
        [
            (row["level_id"], row["style_ids"], row["relationship"])
            for row in found["open_documents"]
        ],
        [(level_id, [2, 3, 4], "link_on")],
    )
    rows = {(row["path"], row["relationship"]): row for row in found["files"]}
    case.assertEqual(
        sorted(rows),
        [("Scene palettes/Level.tpl", "link_off"), ("Scene palettes/Level.tpl", "link_on")],
    )
    case.assertEqual(rows["Scene palettes/Level.tpl", "link_off"]["occurrences"], 3)
    case.assertEqual(rows["Scene palettes/Level.tpl", "link_on"]["file_kind"], "level_palette")
    case.assertEqual(found["completeness"]["status"], "partial")
    case.assertIn("unopened_scenes_outside_scanned_roots", found["completeness"]["reasons"])
    case.assertRegex(found["consumers_digest"], r"^consumers:[0-9a-f]{64}$")
    case.mutate("palette.link.set", document, level_id=level_id, style_ids=[2, 3, 4], state="none")
    after = case.success(
        "shared.consumers", {"target": {"kind": "studio_palette", "palette_id": PALETTE_ID}}
    )
    case.assertEqual(after["open_documents"], [])
    case.assertNotEqual(after["consumers_digest"], found["consumers_digest"])
    case.schema_failure(
        "shared.consumers", {"target": {"kind": "studio_palette", "palette_id": "bad id"}}
    )


@acceptance_case(worker_only="needs --test-write-fault, which the adapter never passes")
def studio_palette_crash_reports_its_files(case: NativeAcceptance) -> None:
    """The studio palette writers record the same intents: a worker killed after publishing
    a palette is reported as applied, one killed before as not applied (decision 7)."""
    studio = case.directory / "studio"
    (studio / "Global Palettes").mkdir(parents=True)
    (studio / WARM).write_bytes(studio_text(PALETTE_ID, WARM_STYLES))
    for point, verdict in (
        ("journal:shared-intent", "not_applied"),
        ("journal:handler", "applied"),
    ):
        name = "Hero-" + point.split(":")[1]
        case.worker.close()
        case.worker = Worker(
            case.executable,
            case.workspace,
            case.inputs,
            case.directory / f"studio-{verdict}.stderr.log",
            shared_roots={"studio_palettes": studio},
            shared_write=("studio_palettes",),
            test_arguments=("--test-write-fault", f"{point}:crash", "--test-fault-operation", name),
        )
        case.addCleanup(case.worker.close)
        document = case.create("Palette")
        level = case.mutate("level.create", document, name="Ink", format="vector")["level_id"]
        params = case.write_params(
            document,
            {
                "level_id": level,
                "root": "studio_palettes",
                "folder": "Global Palettes",
                "name": name,
                "on_collision": "reject",
            },
        )
        params["operation_id"] = name
        try:
            case.worker.call("studio_palette.publish", params)
        except (RuntimeError, TimeoutError):
            pass
        else:
            raise AssertionError(f"the worker survived the {point} crash")
        case.worker.process.wait(timeout=10)
        reader = shared_worker(case, {"studio_palettes": studio}, ("studio_palettes",))
        answer = call(case, reader, "operation.status", {"operation_id": name})
        case.assertEqual(answer["verdict"]["kind"], verdict, answer)
        row = answer["verdict"]["evidence"]["shared_files"][0]
        case.assertEqual(row["path"], f"Global Palettes/{name}.tpl")


@acceptance_case(worker_only="needs --test-write-fault, which the adapter never passes")
def studio_palette_crash_staging_is_removed_by_the_root_writer(case: NativeAcceptance) -> None:
    """W7L-1: a publication killed after staging leaves its `.gz-stage-` folder beside the
    target; a worker without the root leaves it, the next worker writing the root removes it
    and names it in the verdict."""
    studio = case.directory / "studio"
    (studio / GLOBAL).mkdir(parents=True)
    name = "Hero-staged"
    case.worker.close()
    case.worker = Worker(
        case.executable,
        case.workspace,
        case.inputs,
        case.directory / "studio-staged.stderr.log",
        shared_roots={"studio_palettes": studio},
        shared_write=("studio_palettes",),
        test_arguments=(
            "--test-write-fault",
            "journal:shared-intent:crash",
            "--test-fault-operation",
            name,
        ),
    )
    case.addCleanup(case.worker.close)
    document = case.create("Palette")
    level_id = case.mutate("level.create", document, name="Ink", format="vector")["level_id"]
    params = case.write_params(
        document,
        {
            "level_id": level_id,
            "root": "studio_palettes",
            "folder": GLOBAL,
            "name": name,
            "on_collision": "reject",
        },
    )
    params["operation_id"] = name
    try:
        case.worker.call("studio_palette.publish", params)
    except (RuntimeError, TimeoutError):
        pass
    else:
        raise AssertionError("the worker survived the journal:shared-intent crash")
    case.worker.process.wait(timeout=10)
    staged = sorted(path.name for path in (studio / GLOBAL).glob(".gz-stage-*"))
    case.assertEqual(len(staged), 1, staged)
    other = shared_worker(case, {})
    answer = call(case, other, "operation.status", {"operation_id": name})
    case.assertEqual(answer["verdict"]["evidence"]["found"], "root_not_granted", answer)
    case.assertFalse(answer["verdict"]["reconciled"])
    other.close()
    case.assertTrue((studio / GLOBAL / staged[0]).is_dir())
    reader = shared_worker(case, {"studio_palettes": studio}, ("studio_palettes",))
    verdict = call(case, reader, "operation.status", {"operation_id": name})["verdict"]
    case.assertEqual((verdict["kind"], verdict["reconciled"]), ("not_applied", True), verdict)
    case.assertEqual(
        verdict["evidence"]["staging_removed"],
        [{"root": "studio_palettes", "path": f"{GLOBAL}/{staged[0]}"}],
    )
    case.assertEqual(verdict["evidence"]["staging_left"], [])
    case.assertEqual(list((studio / GLOBAL).glob(".gz-stage-*")), [])
