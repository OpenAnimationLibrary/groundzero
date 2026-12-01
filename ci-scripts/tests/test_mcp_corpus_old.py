"""Prove the old-format corpus is what it says and that its rules fail for each way to fool them."""

from __future__ import annotations

import re
import shutil
import sys
import tempfile
import unittest
from dataclasses import replace
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_corpus_compare as corpus
import mcp_corpus_old_build as old


def unrecord(root: Path, manifest: dict[str, Any]) -> None:
    """Put a copy of the corpus in the state before its baselines were recorded.

    The tests start from this state whether or not the repository's corpus has been recorded:
    no baseline frame, no recorded source hash, no generator note, no per-platform recording and
    an empty history.
    """
    shutil.rmtree(root / "baselines", ignore_errors=True)
    manifest.pop("generator_baselines", None)
    manifest.pop("reference_identity", None)
    manifest["history"] = []
    for scene in manifest["scenes"].values():
        scene["baseline"] = {"files": {}, "rendered_from": None}
        for recorded in ("renderer_dependent", "cross_platform", "platform_baselines"):
            scene.pop(recorded, None)
    (root / "manifest.json").write_text(corpus.dump_manifest(manifest), encoding="utf-8")


def record(root: Path, manifest: dict[str, Any], altered: str | None = None) -> None:
    """Stand in for the recording at the close: give each scene its twin's frames.

    A scene whose twin is not in the current corpus (the premultiply pair) gets the frames of
    png_pan, so the pair is recorded identically. `altered` names one scene whose first frame is
    replaced by another scene's. The recording is made on the current corpus's reference
    renderer, as the close's was, so a renderer-dependent twin's reference frames hold.
    """
    current = corpus.load_manifest(corpus.CORPUS / "manifest.json")
    if current.get("reference_identity"):
        manifest["reference_identity"] = current["reference_identity"]
    reference = corpus.CORPUS / "baselines" / "png_pan"
    for name, scene in manifest["scenes"].items():
        twin = scene.get("twin")
        in_current = twin is not None and twin["corpus"] == "current"
        source = corpus.CORPUS / "baselines" / twin["scene"] if in_current else reference
        target = root / "baselines" / name
        shutil.copytree(source, target)
        if name == altered:
            other = corpus.CORPUS / "baselines" / "holds_blanks" / "frame.0001.png"
            shutil.copyfile(other, sorted(target.glob("*.png"))[0])
        scene["baseline"] = {
            "files": corpus.baseline_files(root, name),
            "rendered_from": scene["scene_sha256"],
        }
    manifest["history"].append(
        {
            "when": "2026-11-27 00:00:00",
            "reason": "stand-in for the recording at the close, for this test",
            "generator_sha256": "0" * 64,
            "baseline_set_sha256": corpus.baseline_set(manifest),
            "changes": [
                {"scene": n, "before": {}, "after": s["baseline"]["files"]}
                for n, s in manifest["scenes"].items()
            ],
        }
    )
    (root / "manifest.json").write_text(corpus.dump_manifest(manifest), encoding="utf-8")


class OldCorpusTest(unittest.TestCase):
    def setUp(self) -> None:
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name) / "corpus_old"
        shutil.copytree(corpus.CORPUS_OLD, self.root)
        self.manifest = corpus.load_manifest(self.root / "manifest.json")
        unrecord(self.root, self.manifest)

    def test_the_committed_corpus_passes_the_static_check_recorded_or_not(self) -> None:
        self.assertEqual(corpus.check(corpus.CORPUS_OLD, unrecorded_ok=True), [])

    def test_a_corpus_passes_while_its_baselines_await_recording(self) -> None:
        self.assertEqual(corpus.check(self.root, unrecorded_ok=True), [])

    def test_the_acceptance_check_fails_until_the_baselines_are_recorded(self) -> None:
        found = corpus.check(self.root)
        self.assertEqual(len(found), len(self.manifest["scenes"]))
        self.assertTrue(all("mcp_corpus_build.py baselines --corpus old" in line for line in found))

    def test_some_scenes_recorded_and_some_not_fails_even_when_recording_is_awaited(self) -> None:
        names = list(self.manifest["scenes"])
        scene = self.manifest["scenes"][names[0]]
        scene["baseline"] = {"files": {"frame.0001.png": "0" * 64}, "rendered_from": "1" * 64}
        (self.root / "manifest.json").write_text(corpus.dump_manifest(self.manifest), "utf-8")
        found = corpus.check(self.root, unrecorded_ok=True)
        self.assertTrue(any("baselines are not recorded" in line for line in found), found)

    def test_the_projects_are_what_the_generator_writes(self) -> None:
        self.assertEqual(old.check_projects(corpus.CORPUS_OLD), [])

    def test_a_changed_project_is_not_what_the_generator_writes(self) -> None:
        scene = self.root / "png_pan_v71_0" / "scenes" / "shot.tnz"
        scene.write_text(scene.read_text(encoding="utf-8") + " ", encoding="utf-8")
        self.assertTrue(any("png_pan_v71_0" in p for p in old.check_projects(self.root)))
        self.assertTrue(
            any(
                "differs from the manifest" in p
                for p in corpus.check(self.root, unrecorded_ok=True)
            )
        )

    def test_every_scene_names_a_twin_that_exists(self) -> None:
        current = corpus.load_manifest(corpus.CORPUS / "manifest.json")["scenes"]
        for name, scene in self.manifest["scenes"].items():
            twin = scene.get("twin")
            if twin is None:
                continue
            pool = current if twin["corpus"] == "current" else self.manifest["scenes"]
            self.assertIn(twin["scene"], pool, name)
            self.assertNotEqual(twin["scene"], name)

    def test_the_forms_are_the_ones_the_loaders_read(self) -> None:
        def text(name: str) -> str:
            return (self.root / name / "scenes" / "shot.tnz").read_text(encoding="utf-8")

        self.assertTrue(
            text("raster_effects_tab_v71_0").startswith('<tab framecount="6" version="71.0">')
        )
        self.assertIn("<Up>", text("builtin_effects_v1_19"))
        self.assertNotIn("<Source1>", text("builtin_effects_v1_19"))
        self.assertNotIn("<generator>", text("builtin_effects_v1_19"))
        self.assertIn('premultiply="1"', text("png_alpha_v71_0"))
        self.assertNotIn("premultiply", text("png_alpha_v71_1"))
        self.assertIn('version="71.0"', text("png_alpha_v71_0"))
        self.assertIn('version="71.1"', text("png_alpha_v71_1"))

    def test_the_premultiply_pair_shares_its_drawing(self) -> None:
        names = ("png_alpha_v71_0", "png_alpha_v71_1")
        drawings = [(self.root / n / "drawings" / "level-0.0001.png").read_bytes() for n in names]
        self.assertEqual(drawings[0], drawings[1])
        self.assertEqual(drawings[0], old.translucent_png())

    def test_a_scene_not_in_the_form_the_tool_rewrites_is_refused(self) -> None:
        with self.assertRaises(SystemExit):
            old.rewrite('<tnz framecount="1" version="71.0"></tnz>', old.SCENES[0])

    def test_recorded_baselines_that_equal_their_twins_pass(self) -> None:
        record(self.root, self.manifest)
        self.assertEqual(corpus.check(self.root), [])

    def test_a_baseline_that_differs_from_its_twin_fails(self) -> None:
        record(self.root, self.manifest, altered="vector_effects_v71_0")
        found = [line for line in corpus.check(self.root) if "twin" in line]
        self.assertTrue(found, "an altered baseline passed the twin check")
        self.assertTrue(all("vector_effects" in line for line in found), found)

    def renderer_dependent_twin(self) -> str:
        """Record the corpus and return a rewrite whose twin is renderer-dependent, if any."""
        record(self.root, self.manifest)
        current = corpus.load_manifest(corpus.CORPUS / "manifest.json")["scenes"]
        for name, scene in self.manifest["scenes"].items():
            twin = scene.get("twin")
            if twin and twin["corpus"] == "current":
                if current[twin["scene"]].get("renderer_dependent"):
                    return name
        self.skipTest("no twin in the current corpus is renderer-dependent")

    def test_a_renderer_dependent_twin_of_another_reference_renderer_fails(self) -> None:
        name = self.renderer_dependent_twin()
        self.manifest["reference_identity"] = "linux-x86_64-some-other-renderer"
        (self.root / "manifest.json").write_text(
            corpus.dump_manifest(self.manifest), encoding="utf-8"
        )
        found = [line for line in corpus.check(self.root) if line.startswith(f"{name}:")]
        self.assertTrue(any("reference renderer is not" in line for line in found), found)

    def test_a_platform_set_that_differs_from_its_twins_set_fails(self) -> None:
        name = self.renderer_dependent_twin()
        twin = self.manifest["scenes"][name]["twin"]["scene"]
        twin_scene = corpus.load_manifest(corpus.CORPUS / "manifest.json")["scenes"][twin]
        identity = sorted(twin_scene["platform_baselines"])[0]
        scene = self.manifest["scenes"][name]
        scene["renderer_dependent"] = True
        scene["cross_platform"] = twin_scene["cross_platform"]
        folder = corpus.platform_folder(self.root, identity, name)
        shutil.copytree(corpus.platform_folder(corpus.CORPUS, identity, twin), folder)
        first = sorted(folder.glob("*.png"))[0]
        shutil.copyfile(corpus.CORPUS / "baselines" / twin / first.name, first)
        provenance = twin_scene["platform_baselines"][identity]
        scene["platform_baselines"] = {
            identity: {
                **{key: provenance[key] for key in corpus.PLATFORM_FIELDS},
                "files": corpus.platform_files(self.root, identity, name),
                "rendered_from": scene["scene_sha256"],
            }
        }
        self.manifest["history"][-1]["baseline_set_sha256"] = corpus.baseline_set(self.manifest)
        (self.root / "manifest.json").write_text(
            corpus.dump_manifest(self.manifest), encoding="utf-8"
        )
        found = [line for line in corpus.check(self.root) if f"on {identity}" in line]
        self.assertTrue(any("against its twin" in line for line in found), found)

    def test_each_genuine_level_is_the_repositorys_file_byte_for_byte(self) -> None:
        for spec in old.GENUINE:
            source = (old.REPOSITORY / spec.source).read_bytes()
            kept = (self.root / spec.name / "drawings" / "level-0.pli").read_bytes()
            self.assertEqual(kept, source, spec.name)
            origin = self.manifest["scenes"][spec.name]["origin"]
            self.assertEqual(origin["kind"], "genuine_pli", spec.name)
            self.assertEqual(
                origin["source_sha256"], corpus.sha256_file(old.REPOSITORY / spec.source)
            )
            self.assertEqual(origin["pli_version"], "{}.{}".format(*spec.version), spec.name)

    def test_the_genuine_levels_are_one_of_each_file_version_the_repository_holds(self) -> None:
        self.assertEqual(
            sorted(spec.version for spec in old.GENUINE), [(5, 5), (6, 4), (6, 6), (71, 0)]
        )
        for spec in old.GENUINE:
            versions = {
                old.pli_version(path.read_bytes())
                for path in (old.REPOSITORY / "stuff" / "library").rglob("*.pli")
            }
            self.assertIn(spec.version, versions, spec.name)

    def test_a_genuine_scene_exposes_each_drawing_of_its_file(self) -> None:
        self.assertEqual(old.genuine_cells((1,)), [(0, 6, 1)])
        self.assertEqual(old.genuine_cells((1, 2)), [(0, 3, 1), (3, 3, 2)])
        for spec in old.GENUINE:
            text = (self.root / spec.name / "scenes" / "shot.tnz").read_text(encoding="utf-8")
            cells = re.findall(r"(\d+) (\d+) <level id='1'/>(\d{4}) 0 ", text)
            expected = [(str(a), str(b), f"{c:04d}") for a, b, c in old.genuine_cells(spec.frames)]
            self.assertEqual(cells, expected, spec.name)

    def test_the_drawings_the_manifest_names_are_the_ones_the_file_holds(self) -> None:
        for spec in old.GENUINE:
            data = (old.REPOSITORY / spec.source).read_bytes()
            self.assertEqual(old.pli_frames(data), list(spec.frames), spec.name)
            origin = self.manifest["scenes"][spec.name]["origin"]
            self.assertEqual(origin["frames"], list(spec.frames), spec.name)

    def test_a_source_that_is_not_what_the_spec_says_is_refused(self) -> None:
        spec = old.GENUINE[1]
        for wrong in (
            replace(spec, version=(6, 6)),
            replace(spec, frames=(1, 2)),
            replace(spec, source="ci-scripts/fixtures/corpus/holds_blanks/scenes/shot.tnz"),
        ):
            with self.assertRaises(SystemExit, msg=wrong):
                old._source_bytes(wrong)

    def test_a_pli_file_that_ends_inside_its_tags_is_refused(self) -> None:
        data = (old.REPOSITORY / old.GENUINE[3].source).read_bytes()
        with self.assertRaises(SystemExit):
            old.pli_frames(data[: len(data) // 2])

    def test_a_scene_that_is_not_the_one_column_the_tool_rewrites_is_refused(self) -> None:
        with self.assertRaises(SystemExit):
            old.genuine_scene("<tnz><cells></cells><cells></cells></tnz>", old.GENUINE[0])

    def test_a_first_recording_changes_no_existing_frame_and_needs_no_review(self) -> None:
        record(self.root, self.manifest)
        last = corpus.load_manifest(self.root / "manifest.json")["history"][-1]
        self.assertEqual(corpus.changed_frames(last), {})


if __name__ == "__main__":
    unittest.main()
