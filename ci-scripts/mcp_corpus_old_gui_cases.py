"""The old-format corpus through the editor: the bridge off, the bridge on and the batch tools.

Usage:
  mcp_corpus_old_gui_cases.py --executable EDITOR --stuff STUFF --compat compat_regression
      --output NEW_DIR

The editor is the build's own, started the way a person starts it: no live automation option and
no MCP registered. Its native suite `mcp-old-scene` (toonz/sources/toonz/tests) opens each scene of
`fixtures/corpus_old` with the editor's loader, names the first column, saves with the editor's
save and renders frames 0 to 5 with the editor's movie renderer. Two cases are decided from it:

old_scene_saved_with_the_bridge_disabled_gives_the_files_of_the_batch_tools
    The scene files the editor saves with the bridge off equal the files `compat_regression
    --resave` saves for the same scene: a process that links the scene library and none of the
    bridge, the editor's own load and save left out. The two are compared as text after the
    lines that differ between any two saves are removed (the generator, which names the program,
    and the content history, which holds the time); the frames the editor renders equal the
    recorded baselines of the scene under its policy. A scene whose PNG level asked for
    premultiplication in a scene saved before 71.1 is left out of the file comparison: the
    editor turns the option off on load and says so, a batch save of the loaded scene does not,
    which is the editor's documented load behaviour and not the bridge's; its frames are compared.

old_corpus_renders_the_same_in_an_editor_with_live_automation_on   (W7CL-51)
    The same run with Live Automation on for the whole run (mode edit, the bridge started
    before the first scene is loaded and stopped after the last frame): its frames equal the
    frames of the run with the bridge off, frame for frame, and the recorded baselines, and the
    scene files it saves equal the ones the bridge-off run saved.

Both need a desktop session or a virtual display, the way `mcp_live_disabled.py` does.
"""

from __future__ import annotations

import argparse
import difflib
import json
import os
import re
import shutil
import subprocess
import tempfile
import traceback
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from mcp_corpus_compare import CORPUS_OLD, check, compare_scene, load_manifest
from mcp_native_oracle import OracleError, Policy, compare_files
from run_harness_tests import annotation
from run_native_ui_test import isolated_fixture, run_captured_process

SUITE = "mcp-old-scene"
EDITOR_SECONDS = 1800
VOLATILE = (
    re.compile(r"[ \t]*<generator>.*?</generator>[ \t]*\n", re.DOTALL),
    re.compile(r"[ \t]*<history>.*?</history>[ \t]*\n", re.DOTALL),
)
FRAMES = 6


@dataclass
class Run:
    """What one launch of the editor left: the scenes it saved and the frames it rendered."""

    label: str
    live: bool
    scenes: dict[str, str]
    frames: dict[str, list[Path]]


def normalized(text: str) -> str:
    """A saved scene without what differs between any two saves of it.

    Args:
        text: The scene file.

    Returns:
        The text without the generator block, which names the program that wrote it, and the
        history block, which holds the time and the machine of the save.
    """
    for pattern in VOLATILE:
        text = pattern.sub("", text)
    return text


def _copy_projects(manifest: dict[str, Any], destination: Path) -> dict[str, Path]:
    scenes = {}
    for name in manifest["scenes"]:
        shutil.copytree(CORPUS_OLD / name, destination / name)
        scenes[name] = destination / name / "scenes" / "shot.tnz"
    return scenes


def editor_run(arguments: argparse.Namespace, label: str, live: bool) -> Run:
    """Start the editor once on every scene of the corpus and keep what it saved and rendered.

    Args:
        arguments: The editor, its stuff folder and the output folder.
        label: Names the run in the output folder.
        live: Whether Live Automation is on for the whole run.

    Returns:
        The saved scene text of each scene and the paths of its rendered frames, copied into
        the output folder before the launch's disposable folder is removed.
    """
    manifest = load_manifest(CORPUS_OLD / "manifest.json")
    state: dict[str, Any] = {"safe_to_release": True}
    kept = arguments.output / label
    grants = tempfile.mkdtemp(prefix="gzd-", dir="/tmp" if os.name != "nt" else None)
    try:
        with isolated_fixture(arguments.stuff, arguments.executable, None, state) as (
            directory,
            environment,
        ):
            projects = _copy_projects(manifest, directory / "projects")
            fixture = directory / "mcp-old-scene"
            fixture.mkdir()
            configuration = {
                "scenes": [{"name": n, "scene": str(path)} for n, path in projects.items()],
                "output": str(directory / "frames"),
                "live": live,
                "mode": "edit",
                "grants": str(Path(grants).resolve()),
            }
            (fixture / "config.json").write_text(json.dumps(configuration), encoding="utf-8")
            environment["GROUNDZERO_NATIVE_UI_SUITE"] = SUITE
            try:
                result = run_captured_process(
                    [str(arguments.executable), "--test-native-ui"],
                    cwd=directory,
                    environment=environment,
                    timeout=EDITOR_SECONDS,
                    runtime_state=state,
                )
            finally:
                kept.mkdir(parents=True)
                (kept / "output.txt").write_bytes(state.get("output", b""))
            evidence = json.loads((fixture / "evidence.json").read_text(encoding="utf-8"))
            if result.returncode != 0 or evidence.get("status") != "passed":
                raise AssertionError(f"the {label} launch failed; inspect {label}/output.txt")
            shutil.copy(fixture / "evidence.json", kept / "evidence.json")
            shutil.copytree(directory / "frames", kept / "frames")
            return Run(
                label,
                live,
                {n: path.read_text(encoding="utf-8") for n, path in projects.items()},
                {n: sorted((kept / "frames" / n).glob("*.png")) for n in projects},
            )
    finally:
        shutil.rmtree(grants, ignore_errors=True)


def batch_save(arguments: argparse.Namespace, manifest: dict[str, Any]) -> dict[str, str]:
    """Save each scene as `compat_regression --resave` does, in a copy of its project.

    Args:
        arguments: The tool's path.
        manifest: The corpus manifest.

    Returns:
        The saved scene text of each scene.
    """
    saved = {}
    environment = {**os.environ, "QT_QPA_PLATFORM": os.environ.get("QT_QPA_PLATFORM", "offscreen")}
    with tempfile.TemporaryDirectory(prefix="gz-old-batch-") as scratch:
        scenes = _copy_projects(manifest, Path(scratch))
        for name, scene in scenes.items():
            result = subprocess.run(
                [str(arguments.compat), "--resave", str(scene)],
                capture_output=True,
                text=True,
                timeout=300,
                env=environment,
                check=False,
            )
            if result.returncode != 0:
                raise AssertionError(f"compat_regression --resave {name}: {result.stderr[-1500:]}")
            saved[name] = scene.read_text(encoding="utf-8")
    return saved


def _text_difference(name: str, wanted: str, got: str, labels: tuple[str, str]) -> list[str]:
    lines = difflib.unified_diff(
        normalized(wanted).splitlines(),
        normalized(got).splitlines(),
        f"{labels[0]}/{name}",
        f"{labels[1]}/{name}",
        lineterm="",
        n=1,
    )
    return list(lines)[:40]


def saved_scene_problems(
    manifest: dict[str, Any], first: dict[str, str], second: dict[str, str], labels: tuple[str, str]
) -> list[str]:
    """Where two saves of the corpus scenes differ, leaving out the scenes the editor changes.

    Args:
        manifest: The corpus manifest.
        first: Saved scene text by scene name.
        second: Saved scene text by scene name.
        labels: What each save is, for the report.

    Returns:
        One entry per scene that differs, with the start of the difference.
    """
    found = []
    for name, scene in manifest["scenes"].items():
        if scene["origin"]["premultiply_option"]:
            continue
        if normalized(first[name]) != normalized(second[name]):
            diff = _text_difference(name, first[name], second[name], labels)
            found.append(f"{name}: the saved scenes differ\n" + "\n".join(diff))
    return found


def render_problems(manifest: dict[str, Any], run: Run) -> list[str]:
    """Where the editor's frames differ from the recorded baselines of their scenes.

    Args:
        manifest: The corpus manifest.
        run: The editor launch that rendered them.

    Returns:
        The comparison's problems, prefixed with the run.
    """
    found = []
    for name in manifest["scenes"]:
        frames = run.frames[name]
        if len(frames) != FRAMES:
            found.append(f"{run.label} {name}: {len(frames)} frames rendered, {FRAMES} needed")
            continue
        found += [
            f"{run.label} {problem}"
            for problem in compare_scene(manifest, name, frames, CORPUS_OLD)
        ]
    return found


def frames_problems(manifest: dict[str, Any], first: Run, second: Run) -> list[str]:
    """Where two launches' frames of the same scene differ, under the scene's own policy.

    Args:
        manifest: The corpus manifest.
        first: One launch.
        second: The other.

    Returns:
        One entry per differing frame.
    """
    found = []
    for name, scene in manifest["scenes"].items():
        policy = Policy(**scene["policy"])
        for left, right in zip(first.frames[name], second.frames[name], strict=True):
            try:
                difference = compare_files(left, right, policy)
            except OracleError as error:
                found.append(f"{name} {left.name}: {error}")
                continue
            found += [f"{name} {left.name}: {problem}" for problem in difference.problems]
    return found


def old_scene_saved_with_the_bridge_disabled_gives_the_files_of_the_batch_tools(
    arguments: argparse.Namespace, off: Run
) -> dict[str, Any]:
    """Decide the bridge-disabled comparison from the bridge-off launch and the batch save.

    Args:
        arguments: The tool paths.
        off: The launch with Live Automation off.

    Returns:
        What was compared, for the report; raises AssertionError when anything differs.
    """
    manifest = load_manifest(CORPUS_OLD / "manifest.json")
    problems = check(CORPUS_OLD)
    batch = batch_save(arguments, manifest)
    problems += saved_scene_problems(manifest, off.scenes, batch, ("editor-bridge-off", "batch"))
    problems += render_problems(manifest, off)
    if problems:
        raise AssertionError("\n".join(problems))
    return {"scenes": len(manifest["scenes"]), "frames_per_scene": FRAMES}


def old_corpus_renders_the_same_in_an_editor_with_live_automation_on(
    arguments: argparse.Namespace, off: Run, on: Run
) -> dict[str, Any]:
    """Decide W7CL-51 from the launch with the bridge on beside the one with it off.

    Args:
        arguments: The tool paths.
        off: The launch with Live Automation off.
        on: The launch with Live Automation on for the whole run.

    Returns:
        What was compared, for the report; raises AssertionError when anything differs.
    """
    del arguments
    manifest = load_manifest(CORPUS_OLD / "manifest.json")
    problems = frames_problems(manifest, off, on)
    problems += render_problems(manifest, on)
    problems += saved_scene_problems(
        manifest, off.scenes, on.scenes, ("editor-bridge-off", "editor-bridge-on")
    )
    if problems:
        raise AssertionError("\n".join(problems))
    return {"scenes": len(manifest["scenes"]), "frames_per_scene": FRAMES}


def parse_arguments() -> argparse.Namespace:
    """Accept the editor, its stuff folder, the batch tool and a new output folder."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    for option in ("executable", "stuff", "compat", "output"):
        parser.add_argument(f"--{option}", type=Path, required=True)
    arguments = parser.parse_args()
    for option in ("executable", "stuff", "compat"):
        setattr(arguments, option, getattr(arguments, option).resolve(strict=True))
    arguments.output = arguments.output.resolve()
    arguments.output.mkdir(parents=True, exist_ok=False)
    return arguments


FAILURES = (AssertionError, KeyError, OSError, ValueError, subprocess.SubprocessError)


def _decide(report: dict[str, Any], name: str, decide: Callable[[], dict[str, Any]]) -> None:
    """Run one decision and record whether it held, with an annotation when it did not."""
    try:
        report["cases"][name] = {"status": "passed", "evidence": decide()}
    except FAILURES:
        error = traceback.format_exc()[-6000:]
        report["cases"][name] = {"status": "failed", "error": error}
        annotation(f"Old-scene corpus case {name} failed", error)


def main() -> int:
    """Run both cases and write the report.

    Returns:
        Zero only when both pass.
    """
    arguments = parse_arguments()
    report: dict[str, Any] = {"cases": {}}
    try:
        off = editor_run(arguments, "bridge-off", live=False)
    except FAILURES:
        report["bridge_off_launch"] = traceback.format_exc()[-6000:]
        annotation("Old-scene corpus bridge-off launch failed", report["bridge_off_launch"])
    else:
        disabled = old_scene_saved_with_the_bridge_disabled_gives_the_files_of_the_batch_tools
        enabled = old_corpus_renders_the_same_in_an_editor_with_live_automation_on
        _decide(report, disabled.__name__, lambda: disabled(arguments, off))
        _decide(
            report,
            enabled.__name__,
            lambda: enabled(arguments, off, editor_run(arguments, "bridge-on", live=True)),
        )
    (arguments.output / "report.json").write_text(
        json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8"
    )
    passed = len(report["cases"]) == 2 and all(
        row["status"] == "passed" for row in report["cases"].values()
    )
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
