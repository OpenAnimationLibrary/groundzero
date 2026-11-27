"""Write the old-format corpus: corpus scenes rewritten into the forms older releases saved.

    mcp_corpus_old_build.py scenes   write fixtures/corpus_old (the projects and manifest.json)
    mcp_corpus_old_build.py check    require that the committed projects are what `scenes` writes

Where the scenes come from. The repository holds no scene file saved by an older release, and a
scene may not be downloaded. What it does hold is the loaders of those releases' formats: the
scene loader reads a scene of any version stamp, a root tag of `tab` as well as `tnz`, and the
forms older versions wrote that its version gates still read. Each scene here is a scene of
`fixtures/corpus` (made for this repository by `mcp_corpus_build.py`, which the repository's
BSD 3-Clause licence covers) rewritten, by text, into one of those forms:

- the stamp of OpenToonz 1.4 (scene version 71.0) and of the 70.x scenes before it, which a
  current release reads and, for a PNG level, treats differently (below);
- the root tag `tab` the first Toonz scenes had;
- the stamp 1.19 of a Toonz 6 scene, with the combination effects' ports named `Up` and `Down`
  as `TImageCombinationFx::compatibilityTranslatePort` reads them for any version before 1.20,
  and no `<generator>` tag;
- a PNG level with the Premultiply option on in a 71.0 scene. PNG files are premultiplied on
  loading since 71.1, so the editor and the batch renderer turn that option off when they open
  an older scene (`iocommand.cpp`, `tcomposer.cpp`); the worker does the same. Its twin is the
  same scene stamped 71.1 with the option off, which is how the scene would be saved today.

These are rewrites, not scenes an older release saved: the manifest says so (`provenance`), and
what they prove is that the forms the loaders still accept open, render and save as the scene
they were rewritten from does. Each scene names that scene (`twin`); its baselines are recorded
at the close, from the batch renderer of the build, with `mcp_corpus_build.py baselines
--corpus old`, and the corpus check holds them to the twin's baselines frame by frame, so a
recording cannot take a defect of an old form in as the expected picture.
"""

from __future__ import annotations

import argparse
import re
import shutil
import struct
import sys
import tempfile
import zlib
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from mcp_corpus_compare import (
    CORPUS,
    CORPUS_OLD,
    digest,
    dump_manifest,
    load_manifest,
    scene_files,
)

SIGNATURE = b"\x89PNG\r\n\x1a\n"
LICENCE = "BSD-3-Clause, the licence of this repository (LICENSE.txt)"
CURRENT_HEADER = re.compile(r'^<tnz framecount="(\d+)" version="71\.1">', re.MULTILINE)
GENERATOR = re.compile(r'  <generator>\n    "OpenToonz 1\.8"\n  </generator>\n')
FIRST_INFO = '<info dpix="120.000000" dpiy="120.000000"/>'
CASES = "mcp_corpus_old_cases.py"
COMPARED = (
    "old_corpus_scenes_open_read_only_render_and_match_their_baselines",
    "old_corpus_baselines_are_reproduced_by_this_builds_batch_renderer",
    "old_scene_saved_with_the_bridge_disabled_gives_the_files_of_the_batch_tools",
)


@dataclass(frozen=True)
class OldScene:
    """One scene of the corpus: what it is rewritten from and the form it is rewritten into."""

    name: str
    base: str
    twin: tuple[str, str]
    version: str
    root: str = "tnz"
    generator: str | None = None
    premultiply: bool = False
    translucent_png: bool = False
    note: str = ""


SCENES = (
    OldScene(
        "vector_effects_v71_0",
        "vector_effects",
        ("current", "vector_effects"),
        "71.0",
        generator="OpenToonz 1.4.0",
        note="the stamp and generator of an OpenToonz 1.4 save",
    ),
    OldScene(
        "raster_effects_tab_v71_0",
        "raster_effects",
        ("current", "raster_effects"),
        "71.0",
        root="tab",
        generator="OpenToonz 1.4.0",
        note="the root tag `tab` of the first Toonz scenes, with a 71.0 stamp",
    ),
    OldScene(
        "keyed_effects_v70_1",
        "keyed_effects",
        ("current", "keyed_effects"),
        "70.1",
        generator="OpenToonz 1.3.1",
        note="a 70.x stamp, the version series before OpenToonz 1.4",
    ),
    OldScene(
        "builtin_effects_v1_19",
        "builtin_effects",
        ("current", "builtin_effects"),
        "1.19",
        note="the stamp 1.19, no generator tag and the Over effects' ports named Up and Down",
    ),
    OldScene(
        "png_pan_v71_0",
        "png_pan",
        ("current", "png_pan"),
        "71.0",
        generator="OpenToonz 1.4.0",
        note="a PNG level with the option off, as an OpenToonz 1.4 scene saves one",
    ),
    OldScene(
        "png_alpha_v71_1",
        "png_pan",
        ("", ""),
        "71.1",
        generator="OpenToonz 1.8",
        translucent_png=True,
        note="a PNG level with translucent pixels, saved as this release saves it (the twin)",
    ),
    OldScene(
        "png_alpha_v71_0",
        "png_pan",
        ("old", "png_alpha_v71_1"),
        "71.0",
        generator="OpenToonz 1.4.0",
        premultiply=True,
        translucent_png=True,
        note="the same PNG level with Premultiply on in a 71.0 scene, which is turned off on load",
    ),
)


def _chunk(kind: bytes, data: bytes) -> bytes:
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def translucent_png(size: int = 32) -> bytes:
    """A deterministic 8-bit RGBA picture whose alpha rises from 64 across the width.

    The rows are stored uncompressed so the bytes do not depend on the zlib that wrote them.
    """
    rows = b""
    for y in range(size):
        row = bytearray([0])
        for x in range(size):
            row += bytes((255, min(255, y * 8), 128, 64 + x * 4))
        rows += bytes(row)
    header = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    return (
        SIGNATURE
        + _chunk(b"IHDR", header)
        + _chunk(b"IDAT", zlib.compress(rows, 0))
        + _chunk(b"IEND", b"")
    )


def rewrite(text: str, spec: OldScene) -> str:
    """Rewrite a 71.1 `tnz` scene into the form `spec` names."""
    found = CURRENT_HEADER.search(text)
    if found is None or "</tnz>" not in text or GENERATOR.search(text) is None:
        raise SystemExit(f"{spec.base}: not the 71.1 form this tool rewrites")
    header = f'<{spec.root} framecount="{found.group(1)}" version="{spec.version}">'
    text = CURRENT_HEADER.sub(header, text, count=1)
    text = text.replace("</tnz>", f"</{spec.root}>")
    legacy = f'  <generator>\n    "{spec.generator}"\n  </generator>\n' if spec.generator else ""
    text = GENERATOR.sub(lambda _match: legacy, text, count=1)
    if spec.premultiply:
        if text.count(FIRST_INFO) != 1:
            raise SystemExit(f"{spec.base}: no single level info to turn Premultiply on in")
        text = text.replace(FIRST_INFO, FIRST_INFO[:-2] + ' premultiply="1"/>', 1)
    if spec.version.startswith("1."):
        text = _old_port_names(text)
    return text


def _old_port_names(text: str) -> str:
    """Name the ports of the combination effects as versions before 1.20 did."""
    for new, old in (("Source1", "Up"), ("Source2", "Down")):
        text = text.replace(f"<{new}>", f"<{old}>").replace(f"</{new}>", f"</{old}>")
    return text


def write_project(spec: OldScene, root: Path) -> None:
    """Write one scene's project: the base project with its scene rewritten."""
    source, target = CORPUS / spec.base, root / spec.name
    shutil.rmtree(target, ignore_errors=True)
    shutil.copytree(source, target)
    (target / f"{spec.base}_otprj.xml").rename(target / f"{spec.name}_otprj.xml")
    scene = target / "scenes" / "shot.tnz"
    text = rewrite(scene.read_bytes().decode("utf-8"), spec)
    scene.write_bytes(text.encode("utf-8"))
    if spec.translucent_png:
        (target / "drawings" / "level-0.0001.png").write_bytes(translucent_png())


def _scene_entry(spec: OldScene, root: Path, current: dict[str, Any]) -> dict[str, Any]:
    base = current["scenes"][spec.base]
    files = scene_files(root, spec.name)
    reference = base if spec.twin[0] == "current" else None
    entry: dict[str, Any] = {
        "baseline": {"files": {}, "rendered_from": None},
        "bypassed": base["bypassed"],
        "description": f"{base['description']}; {spec.note}",
        "effects": base["effects"],
        "expected": base["expected"],
        "files": files,
        "origin": {
            "licence": LICENCE,
            "rewritten_from": f"fixtures/corpus/{spec.base}",
            "root_tag": spec.root,
            "scene_version": spec.version,
            "generator": spec.generator,
            "premultiply_option": spec.premultiply,
        },
        "policy": base["policy"],
        "probes": [] if spec.translucent_png else base["probes"],
        "read_only_render": base["read_only_render"],
        "scene_sha256": digest(files),
    }
    if spec.twin[0]:
        entry["twin"] = {"corpus": spec.twin[0], "scene": spec.twin[1]}
    del reference
    return entry


def build_manifest(root: Path) -> dict[str, Any]:
    """The manifest of the corpus the projects under `root` make; baselines are not recorded."""
    current = load_manifest(CORPUS / "manifest.json")
    return {
        "comparisons": {
            "assisted_save_reopen": {
                "cases": ["old_corpus_scene_structure_survives_import_save_reopen"],
                "status": "compared",
                "what": "every scene is imported through the editable import, saved as a package "
                "and reopened, and reads the same before and after (corpus_cases)",
            },
            "bridge_disabled": {
                "cases": list(COMPARED),
                "status": "compared",
                "what": "every scene is rendered by two processes that never start the live "
                "bridge, the worker and the batch renderer, and an old scene opened, edited "
                "and saved by the editor with the bridge off gives the files the batch tools "
                "give",
            },
            "bridge_enabled": {
                "cases": ["old_corpus_renders_the_same_in_an_editor_with_live_automation_on"],
                "status": "compared",
                "what": "the editor with Live Automation on opens each scene and renders its "
                "frames, which equal those the editor with the bridge off renders and the "
                "baselines (W7CL-51)",
            },
        },
        "frames": current["frames"],
        "generator_scenes": {"tool": "mcp_corpus_old_build.py scenes"},
        "history": [],
        "provenance": {
            "human_review": "none",
            "kind": "rewritten_to_older_formats",
            "licence": LICENCE,
            "note": "Corpus scenes rewritten by ci-scripts/mcp_corpus_old_build.py into forms "
            "older releases saved and the loaders still read. No scene saved by an older release "
            "exists in the repository and none may be downloaded: these are rewrites, not "
            "scenes an older release made. Baselines are recorded from the batch renderer of "
            "the build and held to the twin's baselines.",
        },
        "scenes": {spec.name: _scene_entry(spec, root, current) for spec in SCENES},
        "schema_version": 1,
    }


def write_scenes(root: Path = CORPUS_OLD) -> None:
    """Write every project and the manifest; refuse once baselines have been recorded."""
    manifest = root / "manifest.json"
    if manifest.is_file() and load_manifest(manifest)["history"]:
        raise SystemExit("baselines are recorded; scenes are not rewritten under them")
    root.mkdir(parents=True, exist_ok=True)
    for spec in SCENES:
        write_project(spec, root)
    manifest.write_bytes(dump_manifest(build_manifest(root)).encode("utf-8"))


def check_projects(root: Path = CORPUS_OLD) -> list[str]:
    """Say where the committed projects differ from what `write_projects` writes."""
    found = []
    with tempfile.TemporaryDirectory() as scratch:
        for spec in SCENES:
            write_project(spec, Path(scratch))
            made, kept = scene_files(Path(scratch), spec.name), scene_files(root, spec.name)
            found += [
                f"{spec.name}/{path} is not what mcp_corpus_old_build.py writes"
                for path in sorted(set(made) | set(kept))
                if made.get(path) != kept.get(path)
            ]
    return found


def main() -> int:
    """Write the corpus, or check that the committed projects are what the tool writes."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("scenes", help="write the projects and the manifest")
    commands.add_parser("check", help="check the committed projects against what scenes writes")
    arguments = parser.parse_args()
    if arguments.command == "scenes":
        write_scenes()
        return 0
    problems = check_projects()
    for problem in problems:
        print(f"corpus_old: {problem}")
    return int(bool(problems))


if __name__ == "__main__":
    sys.exit(main())
