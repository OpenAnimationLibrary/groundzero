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

What is genuine. The repository does hold vector drawings that older releases saved: the PLI
files of `stuff/library` (custom styles and vector brushes) carry the file versions 5.5, 6.4, 6.6
and 71.0. One of each version is placed, byte for byte, as the only level of a scene made from the
corpus scene `holds_blanks` (`GENUINE`); the scene around the drawing is written today, the
drawing is not. Their baselines are recorded at the close the same way, and no twin exists to hold
them to, so what the recording shows is what the build draws from a file an older release made.
The manifest names each source file and its digest, and the generator refuses a source whose
version is not the one stated.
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
    sha256_file,
)

SIGNATURE = b"\x89PNG\r\n\x1a\n"
LICENCE = "BSD-3-Clause, the licence of this repository (LICENSE.txt)"
REPOSITORY = Path(__file__).resolve().parents[1]
GENUINE_LICENCE = (
    f"{LICENCE}; the PLI files of stuff/library/custom styles and stuff/library/vector brushes "
    "are not among the exceptions it lists"
)
GENUINE_BASE = "holds_blanks"
# The tag that starts a drawing in a PLI file (`PliTag::IMAGE_BEGIN_GOBJ`).
IMAGE_BEGIN = 22
CELLS = re.compile(r"<cells>.*?</cells>", re.DOTALL)
CURRENT_HEADER = re.compile(r'^<tnz framecount="(\d+)" version="71\.1">', re.MULTILINE)
GENERATOR = re.compile(r'  <generator>\n    "OpenToonz 1\.8"\n  </generator>\n')
FIRST_INFO = '<info dpix="120.000000" dpiy="120.000000"/>'
CASES = "mcp_corpus_old_cases.py"
COMPARED = (
    "old_corpus_scenes_open_read_only_render_and_match_their_baselines",
    "old_corpus_baselines_are_reproduced_by_this_builds_batch_renderer",
    "old_corpus_genuine_pli_levels_are_the_repositorys_files_and_read_with_their_drawings",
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


@dataclass(frozen=True)
class GenuineLevel:
    """One vector drawing an older release saved, placed unchanged in a scene of today."""

    name: str
    source: str
    version: tuple[int, int]
    frames: tuple[int, ...]
    note: str


GENUINE = (
    GenuineLevel(
        "pli_v5_5_custom_style",
        "stuff/library/custom styles/pare2.pli",
        (5, 5),
        (1, 2),
        "a custom style of the oldest file version the reader still reads, two drawings",
    ),
    GenuineLevel(
        "pli_v6_4_vector_brush",
        "stuff/library/vector brushes/toonz vector brushes/thickening.pli",
        (6, 4),
        (1,),
        "a Toonz vector brush saved as file version 6.4",
    ),
    GenuineLevel(
        "pli_v6_6_vector_brush",
        "stuff/library/vector brushes/toonz vector brushes/buttonhole.pli",
        (6, 6),
        (1,),
        "a Toonz vector brush saved as file version 6.6, which adds the drawing's letter suffix",
    ),
    GenuineLevel(
        "pli_v71_0_vector_brush",
        "stuff/library/vector brushes/ink regular taper.pli",
        (71, 0),
        (1,),
        "an OpenToonz vector brush saved as file version 71.0",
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


def pli_version(data: bytes) -> tuple[int, int]:
    """The file version a PLI states: the two bytes after its `PLIM` magic."""
    if data[:4] != b"PLIM":
        raise SystemExit("not a PLI file: it does not start with PLIM")
    return data[4], data[5]


def _tag_header(data: bytes, offset: int) -> tuple[int, int, int]:
    """The type of the tag at `offset`, the length of its data and the offset where that starts.

    The type is the low bits of the first byte, or of a 16-bit word after a 0xFF byte; the top
    two bits say whether the length takes none, one, two or four bytes (`readTagHeader`).
    """
    first = data[offset]
    if first == 0xFF:
        (word,) = struct.unpack_from("<H", data, offset + 1)
        kind, size_class, offset = word & 0x3FFF, word >> 14, offset + 3
    else:
        kind, size_class, offset = first & 0x3F, first >> 6, offset + 1
    layout = {0: "", 1: "<B", 2: "<H", 3: "<I"}[size_class]
    if not layout:
        return kind, 0, offset
    (length,) = struct.unpack_from(layout, data, offset)
    return kind, length, offset + struct.calcsize(layout)


def _first_tag(data: bytes) -> int:
    """The offset of a PLI file's first tag: after the magic, the version, the creator, the file
    length, the frame count and the autoclose bytes (`ParsedPliImp::loadInfo`)."""
    version = pli_version(data)
    offset = 6
    if version >= (5, 8):
        (size,) = struct.unpack_from("<H", data, offset)
        offset += 2 + size
    offset += 4 + 2
    if version < (5, 7):
        offset += 1
    if version >= (6, 5):
        offset += 1
    return offset + 2


def pli_frames(data: bytes) -> list[int]:
    """The drawing numbers a PLI file holds, read from its tags as the reader reads them."""
    major, minor = pli_version(data)
    try:
        offset, frames = _first_tag(data), []
        while True:
            kind, length, offset = _tag_header(data, offset)
            if kind == 0:
                return frames
            if kind != IMAGE_BEGIN:
                offset += length
                continue
            (number,) = struct.unpack_from("<H", data, offset)
            offset += 2
            if major >= 150:
                (size,) = struct.unpack_from("<I", data, offset)
                offset += 4 + size
            else:
                offset += (1 if (major, minor) >= (6, 6) else 0) + length - 2
            frames.append(number)
    except (IndexError, struct.error) as error:
        raise SystemExit(f"a PLI file whose tags end too soon: {error}") from error


def _source_bytes(spec: GenuineLevel) -> bytes:
    """The repository file of a genuine level, which must be what the spec says it is."""
    data = (REPOSITORY / spec.source).read_bytes()
    if pli_version(data) != spec.version:
        raise SystemExit(f"{spec.source} is PLI {pli_version(data)}, not {spec.version}")
    if pli_frames(data) != list(spec.frames):
        raise SystemExit(f"{spec.source} holds drawings {pli_frames(data)}, not {spec.frames}")
    return data


def genuine_cells(frames: tuple[int, ...]) -> list[tuple[int, int, int]]:
    """Rows 0 to 5 shared out among the drawings, each held for as long as the others: start,
    length and drawing number."""
    length = 6 // len(frames)
    return [(index * length, length, frame) for index, frame in enumerate(frames)]


def genuine_scene(text: str, spec: GenuineLevel) -> str:
    """The base scene with its one level exposed as the genuine drawings are numbered."""
    rows = "".join(
        f"          <cell>\n            {start} {length} <level id='1'/>{frame:04d} 0 \n"
        "          </cell>\n"
        for start, length, frame in genuine_cells(spec.frames)
    )
    if len(CELLS.findall(text)) != 1:
        raise SystemExit(f"{GENUINE_BASE}: not the one column this tool rewrites")
    return CELLS.sub(lambda _match: f"<cells>\n{rows}          </cells>", text, count=1)


def write_genuine(spec: GenuineLevel, root: Path) -> None:
    """Write one genuine level's project: the base project with its level replaced."""
    source, target = CORPUS / GENUINE_BASE, root / spec.name
    shutil.rmtree(target, ignore_errors=True)
    shutil.copytree(source, target)
    (target / f"{GENUINE_BASE}_otprj.xml").rename(target / f"{spec.name}_otprj.xml")
    scene = target / "scenes" / "shot.tnz"
    scene.write_bytes(genuine_scene(scene.read_bytes().decode("utf-8"), spec).encode("utf-8"))
    (target / "drawings" / "level-0.pli").write_bytes(_source_bytes(spec))


def _genuine_entry(spec: GenuineLevel, root: Path, current: dict[str, Any]) -> dict[str, Any]:
    base = current["scenes"][GENUINE_BASE]
    files = scene_files(root, spec.name)
    major, minor = spec.version
    return {
        "baseline": {"files": {}, "rendered_from": None},
        "bypassed": [],
        "description": f"One vector level, the genuine PLI {major}.{minor} file {spec.source} "
        f"(drawings {', '.join(str(frame) for frame in spec.frames)}) held across the six "
        f"frames; {spec.note}. No probe names a pixel: where the drawing falls in the 32 by 32 "
        "camera is read from the recording",
        "effects": [],
        "expected": {"levels": 1},
        "files": files,
        "origin": {
            "kind": "genuine_pli",
            "licence": GENUINE_LICENCE,
            "source_file": spec.source,
            "source_sha256": sha256_file(REPOSITORY / spec.source),
            "pli_version": f"{major}.{minor}",
            "frames": list(spec.frames),
            "rewritten_from": f"fixtures/corpus/{GENUINE_BASE}",
            "root_tag": "tnz",
            "scene_version": "71.1",
            "generator": "OpenToonz 1.8",
            "premultiply_option": False,
        },
        "policy": base["policy"],
        "probes": [],
        "read_only_render": base["read_only_render"],
        "scene_sha256": digest(files),
    }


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
            "scenes an older release made. The four pli_* scenes hold, unchanged, a vector "
            "drawing an older release did save (a PLI file of stuff/library, each scene's origin "
            "names it and its digest) in a scene written today. Baselines are recorded from the "
            "batch renderer of the build and held to the twin's baselines where a twin exists.",
        },
        "scenes": {
            **{spec.name: _scene_entry(spec, root, current) for spec in SCENES},
            **{spec.name: _genuine_entry(spec, root, current) for spec in GENUINE},
        },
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
    for level in GENUINE:
        write_genuine(level, root)
    manifest.write_bytes(dump_manifest(build_manifest(root)).encode("utf-8"))


def _differences(name: str, made_in: Path, kept_in: Path) -> list[str]:
    made, kept = scene_files(made_in, name), scene_files(kept_in, name)
    return [
        f"{name}/{path} is not what mcp_corpus_old_build.py writes"
        for path in sorted(set(made) | set(kept))
        if made.get(path) != kept.get(path)
    ]


def check_projects(root: Path = CORPUS_OLD) -> list[str]:
    """Say where the committed projects differ from what `write_projects` writes."""
    found: list[str] = []
    with tempfile.TemporaryDirectory() as scratch:
        folder = Path(scratch)
        for spec in SCENES:
            write_project(spec, folder)
            found += _differences(spec.name, folder, root)
        for level in GENUINE:
            write_genuine(level, folder)
            found += _differences(level.name, folder, root)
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
