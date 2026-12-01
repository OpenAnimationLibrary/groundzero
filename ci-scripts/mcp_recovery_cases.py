"""The editor's recovery copies and media cache: previewed read only (PRD-22).

`recovery.list` reads the folder a person grants as an input root: one row per recovery folder
the editor's recovery mode wrote (`<date>_<time>_<scene>/` with `recovery.ini`), its state
(`complete`, `partial` or `unreadable` with a reason), its save time and expiry, the levels it
could not copy and where the original scene is now. It never opens a copy, never marks one as
a rollback point and never changes a file. A copy opens through `scene.open_read_only`,
`scene.import_plan` and `scene.import_editable`, whose losses are the dependency check.

`media_cache.preview` reads the editor's FFmpeg import cache the same way: generations with their
size, last access and lease, and the `would_remove` list the editor's own cleanup would act on.
It takes no lock, creates no lock file and removes nothing; the domain test
`AutomationMediaCacheTests` compares `would_remove` with `MediaCache::trim` on a scratch copy.

The recovery fixtures are written here in the INI form `QSettings` writes (the model in `_ini`); the
domain test `AutomationRecoveryTests` writes the same folders through the editor's own manifest
writer, and probe P-RX-2 compares the two writers.
"""

from __future__ import annotations

import hashlib
import os
import shutil
import subprocess
import sys
import time
import uuid
from datetime import datetime, timedelta, timezone
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_import_cases import plan
from mcp_import_job_cases import adopt, imported
from mcp_scene_access_cases import kept_base_package, open_scene, portable_scene_text
from mcp_studio_palette_cases import call, refuse, tree_digest
from mcp_worker import SYSTEM_FOLDER

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

COMPLETE = "20260105_120000_Shot"
PARTIAL = "20260105_110000_Shot"
GARBAGE = "20260105_100000_Cut"
NO_SCENE = "20260105_090000_Gone"
SAVED = datetime(2026, 1, 5, 12, 0, 0, tzinfo=timezone.utc)
OPEN_WITH = ["scene.open_read_only", "scene.import_plan", "scene.import_editable"]
TRICKY = 'Shot, "two" \\ \u00e9'


def _escaped(value: str) -> str:
    """One INI value the way QSettings writes it: quoted when it holds a separator."""
    text = value.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")
    if any(mark in text for mark in ",;=") or text != text.strip():
        return f'"{text}"'
    return text


def _ini(
    scene_file: str,
    scene_name: str,
    original: str,
    saved_at: datetime,
    copied: list[tuple[str, str]],
    uncopied: list[str],
) -> str:
    """The text of a recovery.ini of version 1, as the editor's manifest writer lays it out."""
    stamp = saved_at.strftime("%Y-%m-%dT%H:%M:%S.000Z")
    lines = [
        "[Recovery]",
        "application=GroundZero",
        f"originalScene={_escaped(original)}",
        "project=/outside/project/project.xml",
        f"savedAt={stamp}",
        f"sceneFile={_escaped(scene_file)}",
        f"sceneName={_escaped(scene_name)}",
        "version=1",
        "",
        "[copiedLevels]",
    ]
    for index, (before, after) in enumerate(copied, start=1):
        lines += [f"{index}\\copy={_escaped(after)}", f"{index}\\original={_escaped(before)}"]
    lines += [f"size={len(copied)}", "", "[uncopiedLevels]"]
    lines += [f"{index}\\original={_escaped(text)}" for index, text in enumerate(uncopied, start=1)]
    lines += [f"size={len(uncopied)}", ""]
    return "\n".join(lines)


def _copy(root: Path, name: str, **fields: Any) -> Path:
    """A recovery folder: the scene, scenes.xml and recovery.ini."""
    folder = root / name
    folder.mkdir(parents=True)
    (folder / "Shot.tnz").write_text("<tnz/>")
    (folder / "scenes.xml").write_text('<parentProject type="projectFolder">".."</parentProject>')
    manifest: dict[str, Any] = {
        "scene_file": "Shot.tnz",
        "scene_name": "Shot",
        "original": "/outside/scenes/Shot.tnz",
        "saved_at": SAVED,
        "copied": [],
        "uncopied": [],
    }
    (folder / "recovery.ini").write_text(_ini(**{**manifest, **fields}), encoding="utf-8")
    return folder


def _fixtures(root: Path) -> None:
    """Two usable copies, an unreadable manifest, a copy without its scene file and a stray."""
    _copy(
        root,
        COMPLETE,
        scene_name=TRICKY,
        copied=[("/outside/levels/a.pli", "levels/a.pli")],
    )
    _copy(
        root,
        PARTIAL,
        saved_at=SAVED - timedelta(hours=1),
        original=str(root.resolve().parent / "scenes" / "Shot.tnz"),
        uncopied=["/outside/levels/b.pli", "Level (no source path)"],
    )
    garbage = root / GARBAGE
    garbage.mkdir()
    (garbage / "recovery.ini").write_text("this is not an ini file\n")
    gone = _copy(root, NO_SCENE, saved_at=SAVED - timedelta(hours=3))
    (gone / "Shot.tnz").unlink()
    (root / "notes").mkdir()
    (root / "notes" / "recovery.ini").write_text("ignored")


def _list(case: NativeAcceptance, root: Path, **extra: Any) -> dict[str, Any]:
    return case.success("recovery.list", {"recovery_directory": str(root), **extra})


def _copy_named(listing: dict[str, Any], name: str) -> dict[str, Any]:
    return next(row for row in listing["copies"] if row["folder"] == name)


@acceptance_case
def recovery_list_states(case: NativeAcceptance) -> None:
    """List complete, partial and unreadable copies, newest first, and change nothing.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    root = case.inputs / "recovery"
    _fixtures(root)
    before = tree_digest(case.inputs)
    listing = _list(case, root, limit=64)
    case.assertEqual(Path(listing["recovery_directory"]).resolve(), root.resolve())
    case.assertEqual([row["folder"] for row in listing["copies"]][:2], [COMPLETE, PARTIAL])
    case.assertEqual(listing["total"], 4, listing)
    case.assertTrue(listing["complete"], listing)
    case.assertEqual(listing["session_marker"], "absent")
    complete = _copy_named(listing, COMPLETE)
    case.assertEqual(complete["state"], "complete", complete)
    case.assertEqual(complete["scene_name"], TRICKY)
    case.assertEqual(complete["saved_at"], "2026-01-05T12:00:00.000Z")
    case.assertEqual(complete["expires_at"], "2026-01-19T12:00:00.000Z")
    case.assertIs(complete["rollback_point"], False)
    case.assertEqual(complete["open_with"], OPEN_WITH)
    case.assertEqual(complete["project_link"], "present")
    case.assertEqual((complete["copied_count"], complete["uncopied_count"]), (1, 0))
    case.assertEqual(
        Path(complete["scene_file"]).resolve(), (root / COMPLETE / "Shot.tnz").resolve()
    )
    outside = complete["original_scene"]
    placed = (outside["name"], outside["root"], outside["exists"])
    case.assertEqual(placed, ("Shot.tnz", None, None))
    partial = _copy_named(listing, PARTIAL)
    case.assertEqual(partial["state"], "partial", partial)
    case.assertEqual(
        partial["uncopied"],
        [
            {"name": "b.pli", "note": "changes_not_copied"},
            {"name": "Level", "note": "no source path"},
        ],
    )
    moved = partial["original_scene"]
    case.assertEqual((moved["path"], moved["exists"]), ("scenes/Shot.tnz", False), moved)
    case.assertEqual(_copy_named(listing, GARBAGE)["state"], "unreadable")
    gone = _copy_named(listing, NO_SCENE)
    case.assertEqual(gone["state"], "unreadable")
    case.assertEqual(gone["details"]["reason"], "scene_file_missing")
    case.assertIsNone(gone["scene_file"])
    case.assertEqual(tree_digest(case.inputs), before)


@acceptance_case
def recovery_list_pages_and_marks_the_session(case: NativeAcceptance) -> None:
    """Page the copies and the levels of one copy, report the session marker, refuse outside.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    root = case.inputs / "recovery-pages"
    _fixtures(root)
    first = _list(case, root, limit=3)
    case.assertEqual((len(first["copies"]), first["next_offset"]), (3, 3), first)
    last = _list(case, root, limit=3, offset=3)
    case.assertEqual((len(last["copies"]), last["next_offset"]), (1, None), last)
    (root / "session.lock").write_text("")
    case.assertEqual(_list(case, root)["session_marker"], "present")
    levels = _list(case, root, copy=PARTIAL, level_limit=1)["levels"]
    case.assertEqual((levels["total"], len(levels["rows"]), levels["next_offset"]), (2, 1, 1))
    case.assertEqual(levels["rows"][0]["kind"], "uncopied")
    refuse(
        case,
        case.worker,
        "recovery.list",
        {"recovery_directory": str(SYSTEM_FOLDER)},
        "path_denied",
    )
    absent = {"recovery_directory": str(root), "copy": "20250101_000000_Absent"}
    refuse(case, case.worker, "recovery.list", absent, "not_found")
    stray = {"recovery_directory": str(root), "copy": "notes"}
    refuse(case, case.worker, "recovery.list", stray, "invalid_params")


def _recovery_scene(case: NativeAcceptance, root: Path, name: str, absolute: str = "") -> Path:
    """A recovery folder around the base scene: levels next to it, or at an absolute path."""
    base = kept_base_package(case)
    folder = root / name
    shutil.copytree(base / "assets", folder / "assets")
    text = portable_scene_text((base / "scene.tnz").read_text())
    if absolute:
        text = text.replace("$scenefolder/assets/", absolute)
    (folder / "Shot.tnz").write_text(text)
    (folder / "recovery.ini").write_text(
        _ini("Shot.tnz", "Shot", "/outside/scenes/Shot.tnz", SAVED, [], []), encoding="utf-8"
    )
    return folder


@acceptance_case
def recovery_copy_opens_through_editable_import(case: NativeAcceptance) -> None:
    """A listed copy opens read only, plans its losses and imports into a new draft.

    A copy whose levels sit at absolute paths outside every root reports them as losses; the
    recovery folder is the same before and after, and the import is a new document.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    root = case.inputs / "recovery-open"
    _recovery_scene(case, root, "20260106_080000_Shot")
    _recovery_scene(case, root, "20260106_070000_Shot", absolute="/nowhere/recovery-levels/")
    before = tree_digest(root)
    listing = _list(case, root)
    whole = _copy_named(listing, "20260106_080000_Shot")
    case.assertEqual(whole["state"], "complete", whole)
    opened = open_scene(case, case.worker, whole["scene_file"], "standalone")
    whole_losses = plan(case, case.worker, opened["document_id"])["losses"]
    case.assertNotIn("level_load_failed", {row["kind"] for row in whole_losses}, whole_losses)
    record = imported(case, case.worker, opened["document_id"])
    adopted = adopt(case, case.worker, record["job_id"])["document_id"]
    case.assertNotEqual(adopted, opened["document_id"])
    summary = call(case, case.worker, "scene.summary", {"document_id": adopted})
    case.assertIn("Ink", [item["name"] for item in summary["levels"]])
    external = _copy_named(listing, "20260106_070000_Shot")
    loose = open_scene(case, case.worker, external["scene_file"], "standalone")
    kinds = {row["kind"] for row in plan(case, case.worker, loose["document_id"])["losses"]}
    case.assertIn("level_load_failed", kinds)
    case.assertEqual(tree_digest(root), before)


DAY = 86400


def _generation(root: Path, label: str, size: int, age_days: float, complete: bool = True) -> str:
    """One cache generation of `size` bytes last read `age_days` ago; returns its folder name."""
    name = "import-v2-" + hashlib.sha256(label.encode()).hexdigest()
    folder = name + (".frames" if complete else ".partial-abc123")
    (root / folder).mkdir(parents=True)
    (root / folder / "1.png").write_bytes(b"x" * (size - 100))
    (root / folder / "2.png").write_bytes(b"x" * 100)
    stamp = time.time() - age_days * DAY
    if complete:
        (root / f"{name}.txt").write_bytes(b"0123456789")
        access = root / f"{name}.access"
        access.write_text("2026-01-01T00:00:00Z")
        os.utime(access, (stamp, stamp))
    else:
        os.utime(root / folder, (stamp, stamp))
    return name


def _lock(path: Path, pid: int, host: str = "") -> None:
    """A lock file in QLockFile's layout: process id, application, host. QLockFile ends each
    line with '\\n' alone, so the bytes are written without Windows' newline translation."""
    path.write_bytes(f"{pid}\nGroundZero\n{host}\n".encode())


def _dead_pid() -> int:
    child = subprocess.Popen([sys.executable, "-c", "pass"])
    child.wait()
    return child.pid


def _cache(root: Path) -> dict[str, str]:
    """A cache with an old, a leased, a stale, a foreign-host and a partial generation."""
    root.mkdir(parents=True)
    old = _generation(root, "old", 3000, 5)
    leased = _generation(root, "leased", 2000, 4)
    stale = _generation(root, "stale", 1000, 3)
    foreign = _generation(root, "foreign", 1000, 2)
    partial = _generation(root, "partial", 500, 1, complete=False)
    _lock(root / f"{leased}.lease-aaaa", os.getpid())
    _lock(root / f"{stale}.lease-bbbb", _dead_pid())
    _lock(root / f"{foreign}.lease-cccc", os.getpid(), "elsewhere.example")
    retired = root / f".retired-import-v2-{'0' * 64}-{uuid.uuid4()}"
    retired.mkdir()
    (retired / "frame.png").write_bytes(b"x" * 700)
    (root / ".policy.json").write_text('{"version": 1, "budgetBytes": "4000"}')
    (root / "movie.mov").write_bytes(b"x" * 12345)
    (root / "export-scratch").mkdir()
    return {
        "old": old,
        "leased": leased,
        "stale": stale,
        "foreign": foreign,
        "partial": partial,
        "retired": retired.name,
    }


def _preview(case: NativeAcceptance, root: Path, **extra: Any) -> dict[str, Any]:
    return case.success("media_cache.preview", {"cache_directory": str(root), **extra})


def _row(preview: dict[str, Any], name: str) -> dict[str, Any]:
    return next(row for row in preview["generations"] if row["name"] == name)


@acceptance_case
def media_cache_preview_lists_leases_and_the_plan(case: NativeAcceptance) -> None:
    """Show each generation's lease and the evictions the budget needs, and change nothing.

    The leased generation is never listed for removal; the stale one is, like the editor's own
    cleanup; a lease of another host protects its generation. The retired folder goes first.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    root = case.inputs / "media-cache"
    names = _cache(root)
    before = tree_digest(case.inputs)
    preview = _preview(case, root)
    case.assertEqual(preview["total_generations"], 5, preview)
    case.assertEqual(
        [row["name"] for row in preview["generations"]][:2], [names["old"], names["leased"]]
    )
    leases = {key: _row(preview, names[key])["lease"] for key in names if key != "retired"}
    case.assertEqual(
        leases,
        {
            "old": "none",
            "leased": "active",
            "stale": "stale",
            "foreign": "foreign_host",
            "partial": "none",
        },
    )
    case.assertEqual(preview["budget_bytes"], 4000)
    case.assertEqual(preview["target_bytes"], 4000)
    removed = [row["folder"] for row in preview["would_remove"]]
    case.assertEqual(
        removed, [names["retired"], names["old"] + ".frames", names["stale"] + ".frames"]
    )
    case.assertTrue(_row(preview, names["old"])["would_remove"])
    case.assertFalse(_row(preview, names["leased"])["would_remove"])
    case.assertEqual(preview["total_bytes"], 3010 + 2010 + 1010 + 1010 + 500 + 700)
    case.assertEqual(preview["bytes_after"], 2010 + 1010 + 500)
    case.assertEqual((preview["execution"], preview["advisory"]), ("editor_only", True))
    case.assertEqual(preview["gate"], "free")
    case.assertTrue(preview["complete"], preview)
    case.assertEqual(tree_digest(case.inputs), before)
    case.assertFalse((root / ".manage.lock").exists() or (root / ".cleanup.lock").exists())


@acceptance_case
def media_cache_preview_target_gate_and_foreign_entries(case: NativeAcceptance) -> None:
    """A target overrides the budget, a held gate is reported, foreign entries are not sized.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    root = case.inputs / "media-cache-gate"
    names = _cache(root)
    everything = _preview(case, root, target_bytes=0)
    gone = {row["folder"] for row in everything["would_remove"]}
    inactive = {
        names["old"] + ".frames",
        names["stale"] + ".frames",
        names["partial"] + ".partial-abc123",
    }
    case.assertEqual(gone, inactive | {names["retired"]})
    case.assertEqual(everything["target_bytes"], 0)
    case.assertEqual(everything["foreign_entries"], 2)
    case.assertEqual(sorted(everything["foreign_sample"]), ["export-scratch", "movie.mov"])
    case.assertEqual(_preview(case, root, limit=2)["next_offset"], 2)
    _lock(root / ".manage.lock", os.getpid())
    case.assertEqual(_preview(case, root)["gate"], "held")
    _lock(root / ".manage.lock", _dead_pid())
    case.assertEqual(_preview(case, root)["gate"], "stale")
    refuse(
        case,
        case.worker,
        "media_cache.preview",
        {"cache_directory": str(SYSTEM_FOLDER)},
        "path_denied",
    )
