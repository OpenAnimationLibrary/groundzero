"""The old-format corpus through the worker: open, inspect, render, compare, import and reopen.

`fixtures/corpus_old` holds corpus scenes rewritten into the forms older releases saved
(`mcp_corpus_old_build.py` says which, where they come from and under which licence). These cases
run the corpus rules of `mcp_corpus_compare.py` on it, the same ones the current corpus is held
to:

- every scene opens read only from a read root, reports the version it is stamped with, renders
  through the worker and equals its recorded baselines, which equal the baselines of the scene it
  was rewritten from (the corpus check holds the twin relation);
- the batch renderer of the same build renders the same frames;
- the structure of each scene (`mcp_corpus_structure.py`) is the same before and after the
  editable import, a save as a package and a reopen.

The baselines are recorded at the close, once, with
`mcp_corpus_build.py baselines --corpus old --tcomposer <path> --reason <why>`; until then the
corpus check fails with that instruction, so a case cannot pass on a corpus nothing rendered.
The editor's side (the bridge off and on) is `mcp_corpus_old_gui_cases.py`.
"""

from __future__ import annotations

from typing import TYPE_CHECKING

from mcp_case import acceptance_case
from mcp_corpus_cases import (
    _check_effects,
    _inspect,
    _install,
    _render_frames,
    check_structure,
    reproduce_with_batch_renderer,
)
from mcp_corpus_compare import CORPUS_OLD, check, compare_scene, load_manifest
from mcp_import_job_cases import worker_identity
from mcp_scene_access_cases import discard, open_scene, project_id
from mcp_studio_palette_cases import call

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

MANIFEST = CORPUS_OLD / "manifest.json"


@acceptance_case
def old_corpus_scenes_open_read_only_render_and_match_their_baselines(
    case: NativeAcceptance,
) -> None:
    """Open every old-format scene, check what it reports, render it and compare its baselines.

    Each scene reports the version stamp the corpus gave it; a scene whose PNG level asked for
    premultiplication in a scene saved before 71.1 reports that level as reset, and no other
    scene reports any. The worker's frames equal the recorded baselines under the scene's policy.
    """
    case.assertEqual(check(CORPUS_OLD), [], "the old-scene corpus does not match its manifest")
    manifest = load_manifest(MANIFEST)
    identity = worker_identity(case)
    for name, scene in manifest["scenes"].items():
        with case.subTest(scene=name):
            installed = _install(case, name, CORPUS_OLD)
            opened = open_scene(case, case.worker, installed, project_id(case, case.worker, name))
            document = opened["document_id"]
            _inspect(case, name, opened, root=CORPUS_OLD)
            _check_effects(case, name, document, CORPUS_OLD)
            origin = scene["origin"]
            case.assertEqual(opened["source"]["scene_version"], origin["scene_version"], name)
            reset = opened["source"]["legacy_png_premultiply_reset"]
            case.assertEqual(len(reset), 1 if origin["premultiply_option"] else 0, (name, reset))
            status = call(
                case,
                case.worker,
                "scene.source_status",
                {"document_id": document, "expected_revision": "0"},
            )
            case.assertFalse(status["changed"], status)
            frames = _render_frames(case, document, case.directory / "worker" / name)
            problems = compare_scene(manifest, name, frames, CORPUS_OLD, identity)
            case.assertEqual(problems, [], name)
            discard(case, case.worker, document)
    case.assertEqual(case.success("automation.list_documents", {})["documents"], [])


@acceptance_case
def old_corpus_baselines_are_reproduced_by_this_builds_batch_renderer(
    case: NativeAcceptance,
) -> None:
    """Render each old-format scene with the build's batch renderer and compare the baselines."""
    reproduce_with_batch_renderer(case, CORPUS_OLD)


@acceptance_case
def old_corpus_scene_structure_survives_import_save_reopen(case: NativeAcceptance) -> None:
    """Each old-format scene reads the same before and after an import, a save and a reopen."""
    check_structure(case, CORPUS_OLD)
