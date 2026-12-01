"""Open each old-scene corpus scene read-only, render it through the worker, compare baselines.

The corpus, its baselines and the rules that keep the baselines honest are described in
`mcp_corpus_compare.py`. These cases run it through the worker: every scene is opened from a read
root, inspected, left alone by a no-op session, rendered, and compared with its stored frames under
the scene's declared policy; the batch renderer of the same build is then asked for the same
frames, which shows that the baselines still describe this build; and a scene that has been changed
on disk must fail the comparison. The structure of each scene (`mcp_corpus_structure.py`) is read
before and after the editable import, a save as a package and a reopen, and must be the same.
"""

from __future__ import annotations

import base64
import os
import shutil
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_corpus_compare import CORPUS, check, compare_scene, load_manifest
from mcp_corpus_structure import differences, options_off, read_structure, without_sub_xsheets
from mcp_import_cases import plan
from mcp_import_job_cases import _without_sub_xsheets, adopt, imported, worker_identity
from mcp_native_oracle import OracleError, find_tcomposer, render_with_tcomposer
from mcp_scene_access_cases import _op, discard, open_scene, project_id, wait
from mcp_studio_palette_cases import call, tree_digest
from mcp_w2_cases import _noise_png

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance


def _install(case: NativeAcceptance, name: str, root: Path = CORPUS) -> Path:
    """Copy one corpus project under the read root and return its scene."""
    target = case.inputs / "corpus" / name
    shutil.copytree(root / name, target)
    return target / "scenes" / "shot.tnz"


def _read(case: NativeAcceptance, tool: str, document: str) -> list[dict[str, Any]]:
    read = {"document_id": document, "expected_revision": "0", "limit": 128}
    return call(case, case.worker, tool, read)["items"]


def _inspect(
    case: NativeAcceptance,
    name: str,
    opened: dict[str, Any],
    *,
    renderable: bool = True,
    root: Path = CORPUS,
) -> None:
    """Check what the scene reads as: what its construction says it holds."""
    expected = load_manifest(root / "manifest.json")["scenes"][name]["expected"]
    document = opened["document_id"]
    cast = _read(case, "cast.list", document)
    case.assertEqual(len(cast), expected["levels"], name)
    case.assertEqual(len({row["level_id"] for row in cast}), len(cast), name)
    states = {row["load_status"] for row in cast}
    case.assertLessEqual(states, {"loaded", "not_applicable"}, name)
    case.assertIn("loaded", states, name)
    case.assertEqual(opened["counts"]["levels"], expected["levels"], name)
    case.assertGreaterEqual(opened["counts"]["frames"], 6, name)
    case.assertIs(opened["render"]["renderable"], renderable, opened["render"])
    case.assertEqual(opened["load"]["levels_failed"], 0, name)


def _check_effects(case: NativeAcceptance, name: str, document: str, root: Path = CORPUS) -> None:
    """The effects the scene file declares are in the loaded graph, enabled but for the bypassed."""
    scene = load_manifest(root / "manifest.json")["scenes"][name]
    graph = call(case, case.worker, "fx.graph", {"document_id": document})
    nodes = {node["type"]: node for node in graph["effects"] if node["type"] in scene["effects"]}
    case.assertEqual(sorted(nodes), sorted(scene["effects"]), name)
    for kind, node in nodes.items():
        case.assertEqual(node["enabled"], kind not in scene["bypassed"], f"{name} {kind}")


def _render_frames(case: NativeAcceptance, document: str, folder: Path) -> list[Path]:
    """Render frames 0 to 5 at 32 by 32 through the worker and write them as files."""
    manifest = load_manifest()["frames"]
    request = {
        "document_id": document,
        "expected_revision": "0",
        "start_frame": manifest["first"],
        "end_frame": manifest["last"],
        "step": 1,
        "width": manifest["width"],
        "height": manifest["height"],
        "operation_id": _op(case),
    }
    job = call(case, case.worker, "render.submit", request)["job_id"]
    case.assertEqual(wait(case, case.worker, job)["status"], "completed")
    artifacts = call(case, case.worker, "job.result", {"job_id": job})["artifacts"]
    folder.mkdir(parents=True)
    written = []
    for artifact in sorted(artifacts, key=lambda item: item["frame"]):
        image = call(case, case.worker, "artifact.read", {"artifact_id": artifact["artifact_id"]})
        path = folder / f"frame.{artifact['frame'] + 1:04d}.png"
        path.write_bytes(base64.b64decode(image["image"]["data"], validate=True))
        written.append(path)
    return written


def _blocked_render(case: NativeAcceptance, name: str, opened: dict[str, Any]) -> None:
    """A scene the read-only render profile refuses: the refusal is typed."""
    case.assertFalse(opened["render"]["renderable"], opened["render"])
    request = {
        "document_id": opened["document_id"],
        "expected_revision": "0",
        "frame": 0,
        "width": 32,
        "height": 32,
        "operation_id": _op(case),
    }
    response = case.worker.call("render.preview", request)
    case.assertIn("error", response, f"{name} is listed as blocked but rendered")
    case.assertEqual(response["error"]["details"]["check"], "render_admission")


def _check_blocked_scene(case: NativeAcceptance, name: str, opened: dict[str, Any]) -> None:
    _inspect(case, name, opened, renderable=False)
    _check_effects(case, name, opened["document_id"])
    _blocked_render(case, name, opened)


def _check_rendered_scene(
    case: NativeAcceptance,
    manifest: dict[str, Any],
    identity: str | None,
    name: str,
    opened: dict[str, Any],
) -> None:
    document = opened["document_id"]
    frames = _render_frames(case, document, case.directory / "worker" / name)
    _inspect(case, name, opened)
    _check_effects(case, name, document)
    status = call(
        case,
        case.worker,
        "scene.source_status",
        {"document_id": document, "expected_revision": "0"},
    )
    case.assertFalse(status["changed"], status)
    case.assertEqual(compare_scene(manifest, name, frames, identity=identity), [], name)


@acceptance_case
def corpus_scenes_open_read_only_render_and_match_their_baselines(case: NativeAcceptance) -> None:
    """Open every corpus scene, inspect it, change nothing, render it and compare its baselines."""
    case.assertEqual(check(), [], "the corpus does not match its manifest")
    manifest = load_manifest()
    identity = worker_identity(case)
    before = tree_digest(case.inputs)
    for name, scene in manifest["scenes"].items():
        with case.subTest(scene=name):
            opened = open_scene(
                case, case.worker, _install(case, name), project_id(case, case.worker, name)
            )
            # A failed scene must not hold its document: the next scenes would meet the limit.
            try:
                if scene["read_only_render"] == "blocked":
                    _check_blocked_scene(case, name, opened)
                else:
                    _check_rendered_scene(case, manifest, identity, name, opened)
            finally:
                discard(case, case.worker, opened["document_id"])
    case.assertEqual(case.success("automation.list_documents", {})["documents"], [])
    installed = case.inputs / "corpus"
    case.assertEqual(sorted(path.name for path in installed.iterdir()), sorted(manifest["scenes"]))
    case.assertTrue(before != tree_digest(case.inputs), "the corpus was installed")


def reproduce_with_batch_renderer(case: NativeAcceptance, root: Path) -> None:
    """Render each scene of the corpus at `root` with the build's own batch renderer and compare
    the stored baselines.

    The batch renderer is the `tcomposer` target of the build next to the application; a build
    made without it cannot run this case (build it with the build tool's `--target tcomposer`).
    The case skips then, unless `GZ_REQUIRE_BATCH_RENDERER` is set, as a qualification run
    sets it: a required backend that is missing fails the run.
    """
    tcomposer = find_tcomposer(case.native_executable.parent)
    if tcomposer is None:
        message = (
            f"no tcomposer next to {case.native_executable.name}: build the tcomposer target of "
            "this build to qualify the corpus baselines against it"
        )
        if os.environ.get("GZ_REQUIRE_BATCH_RENDERER"):
            case.fail(message)
        case.skipTest(message)
        return
    manifest = load_manifest(root / "manifest.json")
    # The batch renderer draws vector levels with the same GL implementation as the worker.
    identity = worker_identity(case)
    for name in manifest["scenes"]:
        with case.subTest(scene=name):
            project = case.directory / "batch" / name
            shutil.copytree(root / name, project)
            output = case.directory / "batch" / f"{name}-frames"
            output.mkdir()
            try:
                frames = render_with_tcomposer(
                    tcomposer,
                    project / "scenes" / "shot.tnz",
                    output,
                    range(manifest["frames"]["first"], manifest["frames"]["last"] + 1),
                    stuff=case.directory / "batch" / "stuff",
                )
            except OracleError as error:
                case.fail(str(error))
            problems = compare_scene(manifest, name, frames, root, identity)
            case.assertEqual(problems, [], name)


@acceptance_case
def corpus_baselines_are_reproduced_by_this_builds_batch_renderer(case: NativeAcceptance) -> None:
    """Render each scene with the build's own batch renderer and compare the stored baselines."""
    reproduce_with_batch_renderer(case, CORPUS)


@acceptance_case
def a_corpus_scene_changed_on_disk_fails_its_comparison(case: NativeAcceptance) -> None:
    """Repaint the PNG a scene shows: the worker's render no longer matches, and says where."""
    name = "png_pan"
    scene = _install(case, name)
    asset = next((scene.parent.parent / "drawings").glob("*.png"))
    original = asset.read_bytes()
    _noise_png(asset, 32, 7)
    case.assertNotEqual(asset.read_bytes(), original)
    opened = open_scene(case, case.worker, scene, project_id(case, case.worker, name))
    frames = _render_frames(case, opened["document_id"], case.directory / "changed")
    problems = compare_scene(load_manifest(), name, frames, identity=worker_identity(case))
    case.assertTrue(problems, "a repainted level passed the comparison")
    case.assertTrue(any("differs by" in problem for problem in problems), problems)
    case.assertEqual(check(), [], "the corpus itself must be untouched")
    discard(case, case.worker, opened["document_id"])


@acceptance_case
def a_corpus_effect_changed_on_disk_fails_its_comparison(case: NativeAcceptance) -> None:
    """Raise the gamma of the raster scene's effect in its file: the render no longer matches.

    The change leaves the drawings and the structure alone, so only a comparison of pixels
    under the effect can notice it.
    """
    name = "raster_effects"
    scene = _install(case, name)
    original = scene.read_text(encoding="utf-8")
    changed = original.replace("1.6000000000000001", "2.2000000000000002")
    case.assertNotEqual(changed, original, "the gamma value is not in the scene file")
    scene.write_text(changed, encoding="utf-8")
    opened = open_scene(case, case.worker, scene, project_id(case, case.worker, name))
    frames = _render_frames(case, opened["document_id"], case.directory / "changed-effect")
    problems = compare_scene(load_manifest(), name, frames, identity=worker_identity(case))
    case.assertTrue(problems, "a changed effect passed the comparison")
    case.assertTrue(any("differs by" in problem for problem in problems), problems)
    case.assertEqual(check(), [], "the corpus itself must be untouched")
    discard(case, case.worker, opened["document_id"])


def _reopened_package(
    case: NativeAcceptance, name: str, opened: dict[str, Any]
) -> tuple[dict[str, Any], int]:
    """Import the open scene with every loss accepted, save it as a package and reopen that;
    return the reopened document and how many trailing empty columns the save dropped."""
    record = imported(case, case.worker, opened["document_id"])
    adopted = adopt(case, case.worker, record["job_id"])
    package = case.workspace / f"pkg-{name}"
    saved = call(
        case,
        case.worker,
        "scene.save_copy",
        {
            "document_id": adopted["document_id"],
            "expected_revision": adopted["revision"],
            "directory": str(package),
            "operation_id": _op(case),
        },
    )
    reopened = call(
        case, case.worker, "scene.open", {"path": str(package), "operation_id": _op(case)}
    )
    return reopened, len(saved["trailing_empty_columns_dropped"])


def _without_lost_items(
    case: NativeAcceptance, name: str, scene: Path, dropped: int
) -> dict[str, Any]:
    """What a read-only open of the scene with its sub-xsheets emptied reads as, without the
    `dropped` trailing columns."""
    variant = open_scene(
        case, case.worker, _without_sub_xsheets(scene), project_id(case, case.worker, name)
    )
    reading = without_sub_xsheets(read_structure(case, case.worker, variant, dropped=dropped))
    discard(case, case.worker, variant["document_id"])
    return reading


def _trailing_empty(structure: dict[str, Any]) -> int:
    """How many columns at the end of a reading expose no cell."""
    count = 0
    for column in reversed(structure["columns"]):
        if not isinstance(column["cells"], list) or any(column["cells"]):
            break
        count += 1
    return count


def _emptied_levels(losses: list[dict[str, Any]]) -> frozenset[str]:
    """The levels a plan drops and whose cells the import empties."""
    return frozenset(
        sample["level_id"]
        for row in losses
        if row["kind"] == "level_not_admitted" and row["effect"] == "emptied"
        for sample in row["samples"]
    )


def _without_dropped_levels(
    case: NativeAcceptance, structure: dict[str, Any], losses: list[dict[str, Any]]
) -> dict[str, Any]:
    """The reading without the levels a plan drops: for a repeated name, one row of that name for
    each listed sample, the later ones, as the import keeps the first level of each name; for a
    palette over the persistence profile's limits, the row of the level, which the import
    removes altogether."""
    levels = list(structure["levels"])
    for row in losses:
        if row["kind"] != "level_not_admitted":
            continue
        case.assertEqual(len(row["samples"]), row["count"], "the plan lists every dropped level")
        for sample in row["samples"]:
            named = [
                i
                for i, level in enumerate(levels)
                if level["level"].startswith(sample["name"] + "/")
            ]
            over_palette = sample["detail"].startswith("palette_limit:")
            needed = 1 if over_palette else 2
            case.assertGreaterEqual(
                len(named), needed, f"{sample['name']}: no level of this name to drop"
            )
            del levels[named[-1]]
    return {**structure, "levels": levels}


def check_structure(case: NativeAcceptance, root: Path) -> None:
    """Each scene of the corpus at `root` reads the same before and after an import, a save as
    a package and a reopen.

    The reading holds the columns and their settings, every column's cells, the levels and their
    drawings, the effect graph and its wiring, the camera, the stage objects and the scene and
    output options. A no-op session (the import plan) leaves the reading as it was; a scene with
    a loss in its plan reads as the scene without the lost items; the trailing columns that are
    empty, or emptied by the import, are left out with their objects and effects, as the import's
    package or the save drops them; an option that older scenes never set reads as off in the
    scene and in its package.
    """
    worker = case.worker
    for name in load_manifest(root / "manifest.json")["scenes"]:
        with case.subTest(scene=name):
            scene = _install(case, name, root)
            opened = open_scene(case, worker, scene, project_id(case, worker, name))
            before = read_structure(case, worker, opened)
            case.assertEqual(options_off(before), [], name)
            losses = plan(case, worker, opened["document_id"])["losses"]
            kinds = {row["kind"] for row in losses}
            case.assertEqual(differences(before, read_structure(case, worker, opened)), [], name)
            case.assertEqual(tree_digest(scene.parent.parent), tree_digest(root / name), name)
            case.assertLessEqual(
                kinds,
                {"sub_xsheet", "level_not_admitted"},
                f"{name}: no expectation for these losses",
            )
            reopened, dropped = _reopened_package(case, name, opened)
            if "sub_xsheet" in kinds:
                expected = _without_lost_items(case, name, scene, dropped)
            else:
                emptied = _emptied_levels(losses)
                # The import publishes a package, which drops the trailing columns it empties
                # before the save sees them: the save reports only those still there.
                trailing = _trailing_empty(read_structure(case, worker, opened, emptied))
                dropped = max(dropped, trailing)
                expected = read_structure(case, worker, opened, emptied, dropped)
            expected = _without_dropped_levels(case, expected, losses)
            after = read_structure(case, worker, reopened)
            case.assertEqual(differences(expected, after), [], name)
            case.assertEqual(options_off(after), [], name)
            discard(case, worker, opened["document_id"])


@acceptance_case
def corpus_scene_structure_survives_import_save_reopen(case: NativeAcceptance) -> None:
    """Each scene reads the same before and after an import, a save as a package and a reopen."""
    check_structure(case, CORPUS)
