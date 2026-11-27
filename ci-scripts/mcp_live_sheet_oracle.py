"""Compare one sheet edit made three ways by saved-scene digest (W4 live sheet, rule R-T4).

The live GUI fixture (`tests/mcp_live_sheet_oracle_test.cpp`) writes one folder per case under
`<fixture>/sheet-oracle/<case>/`, laid out as a project the worker can open:

    case.json          {"tool": detached tool or null, "input": {...}, "routes": [...],
                        "expect": "equal" (the default) or "report" (a probe)}
    scenes/before.tnz  the root scene before the edit
    scenes/<route>.tnz the scene after the edit by each GUI route ("live", "editor")
    drawings/...       the level files the scenes name as +drawings/...
    src/...            files a case's input names (an import's source), when it has any

The live FX suite (`tests/mcp_live_fx_test.cpp`) writes its cases the same way under
`<fixture>/fx-oracle/<case>/`, with no level files; `mcp_live_fx_oracle.py` runs that suite and
compares its cases with this module.

This module applies the same input with the detached tool through a real worker (open the
before scene read-only, import it as an editable document, run the tool, save a copy) and
requires every route's canonical scene digest to equal the detached one (a "report" case records
the first difference instead). Handles in the input are references the worker's document
resolves: {"$column": index}, {"$level": name}, {"$object": name}, {"$fx": name}; {"$path":
relative} is a path inside the case's project. A case whose input names an effect, or whose
detached tool is an `fx.` tool, compares the FX canonical form (`mcp_live_fx_canonical.py`), which
ignores the writer's address order of effects and linked parameters.

Usage: python3 ci-scripts/mcp_live_sheet_oracle.py --executable APP --fixture DIR --work DIR
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import sys
import time
from pathlib import Path
from typing import Any

from mcp_live_fx_canonical import sorted_internal
from mcp_scene_access_cases import project_xml, scenes_xml
from mcp_worker import Worker

# The live sheet tools the SDK journey must exercise, one tuple per domain slice; each slice adds
# its names to its own tuple only.
CELLS_TOOLS: tuple[str, ...] = (
    "live.cells.set",
    "live.cells.insert",
    "live.cells.remove",
    "live.cells.replace",
    "live.cells.retime",
)

COLUMNS_TOOLS: tuple[str, ...] = (
    "live.column.create",
    "live.column.move",
    "live.column.update",
    "live.column.delete",
    "live.column.duplicate",
)

SETTINGS_TOOLS: tuple[str, ...] = ("live.scene.settings", "live.scene.output.set")

OBJECTS_TOOLS: tuple[str, ...] = (
    "live.object.create",
    "live.object.rename",
    "live.object.parent",
    "live.object.delete",
    "live.object.group",
    "live.object.pivot.set",
    "live.object.handles.set",
)

CAMERA_TOOLS: tuple[str, ...] = (
    "live.camera.create",
    "live.camera.update",
    "live.camera.select",
    "live.camera.duplicate",
    "live.camera.remove",
)

CURVES_TOOLS: tuple[str, ...] = (
    "live.animation.set_keys",
    "live.animation.delete_keys",
    "live.animation.move_keys",
    "live.animation.duplicate_keys",
    "live.animation.insert_breakdown",
    "live.animation.set_cycle",
)

SHEET_TOOLS = (
    CELLS_TOOLS + COLUMNS_TOOLS + SETTINGS_TOOLS + OBJECTS_TOOLS + CAMERA_TOOLS + CURVES_TOOLS
)
ORACLE_FOLDER = "sheet-oracle"
PROJECT = "SheetOracle"
TERMINAL = {"completed", "failed", "cancelled"}
# Save metadata that differs between routes and says nothing about the scene: the writer's
# name, the save history, cast identities and every file location.
DROPPED_ELEMENTS = ("generator", "history", "path")
DROPPED_ATTRIBUTES = ("castId", "castUnsaved")


class OracleMismatch(AssertionError):
    """A route's saved scene differs from the detached tool's."""


# FX sets the writer saves in pointer order (TFxSet), so their order is not scene content.
UNORDERED_SETS = ("terminal", "internal")
# A cast folder's level references: the writer lists them in heap-address order
# (TLevelSet's folder table is keyed by level pointer, BUGS E31), so two processes differ.
FOLDER_LEVELS = re.compile(r"<levels>((?:\s*<level id='\d+'/>)+)\s*</levels>")
FOLDER_ENTRY = re.compile(r"<level id='(\d+)'/>")


def _sorted_set(match: re.Match[str]) -> str:
    nodes = sorted(re.findall(r"<fxnode>.*?</fxnode>", match.group(2), flags=re.S))
    return f"<{match.group(1)}>{''.join(nodes)}</{match.group(1)}>"


def _sorted_folder(match: re.Match[str]) -> str:
    ids = sorted(int(entry) for entry in FOLDER_ENTRY.findall(match.group(1)))
    return "<levels>" + "".join(f"<level id='{entry}'/>" for entry in ids) + "</levels>"


def canonical_scene(text: str) -> str:
    """Return a scene file's text without save metadata and with whitespace collapsed.

    Args:
        text: A .tnz file as the native writer wrote it.
    """
    for element in DROPPED_ELEMENTS:
        text = re.sub(rf"<{element}\b[^>]*>.*?</{element}>", f"<{element}/>", text, flags=re.S)
    for attribute in DROPPED_ATTRIBUTES:
        text = re.sub(rf'\s{attribute}="[^"]*"', "", text)
    text = FOLDER_LEVELS.sub(_sorted_folder, text)
    text = re.sub(r"\s+", " ", text).strip()
    for element in UNORDERED_SETS:
        text = re.sub(rf"<({element})>(.*?)</{element}>", _sorted_set, text, flags=re.S)
    return text


def scene_text(path: Path, effects: bool = False) -> str:
    """A scene file's canonical text; with `effects`, also independent of the FX address order."""
    text = canonical_scene(path.read_text(encoding="utf-8"))
    return sorted_internal(text) if effects else text


def scene_digest(path: Path, effects: bool = False) -> str:
    """The SHA-256 of a scene file's canonical text."""
    return hashlib.sha256(scene_text(path, effects).encode()).hexdigest()


def first_difference(left: Path, right: Path, effects: bool = False, context: int = 160) -> str:
    """Where two scenes' canonical texts first differ, for the failure message."""
    a = scene_text(left, effects)
    b = scene_text(right, effects)
    pairs = enumerate(zip(a, b, strict=False))
    index = next((i for i, (x, y) in pairs if x != y), min(len(a), len(b)))
    start, end = max(0, index - context // 2), index + context
    return f"{left.name}: ...{a[start:end]}...\n{right.name}: ...{b[start:end]}..."


def make_project(case: Path, inputs: Path) -> Path:
    """Copy the case's scenes and drawings into a project under the worker's input root."""
    project = inputs / PROJECT
    shutil.copytree(case / "scenes", project / "scenes")
    if (case / "drawings").is_dir():
        shutil.copytree(case / "drawings", project / "drawings")
    else:
        (project / "drawings").mkdir()
    if (case / "src").is_dir():
        shutil.copytree(case / "src", project / "src")
    folders = {"drawings": "drawings", "scenes": "scenes", "extras": "extras", "outputs": "outputs"}
    (project / f"{PROJECT}_otprj.xml").write_text(project_xml(folders), encoding="utf-8")
    (project / "scenes" / "scenes.xml").write_text(scenes_xml(), encoding="utf-8")
    return project


def call(worker: Worker, method: str, params: dict[str, Any]) -> dict[str, Any]:
    """Call the worker and require a result."""
    response = worker.call(method, params)
    if "error" in response:
        raise OracleMismatch(f"{method} failed: {response['error']}")
    return response["result"]


def operation(worker: Worker) -> str:
    """A fresh operation id for one write of this worker."""
    return f"sheet-oracle-{worker.sequence + 1}"


def wait(worker: Worker, job: str) -> dict[str, Any]:
    """Poll a job until it ends."""
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        status = call(worker, "job.status", {"job_id": job})
        if status["status"] in TERMINAL:
            return status
        time.sleep(0.05)
    raise OracleMismatch(f"Job {job} did not finish within 120 s")


def import_editable(worker: Worker, scene: Path) -> str:
    """Open a scene read-only, import it with every planned loss accepted, adopt it."""
    listing = call(worker, "project.list", {"limit": 64})
    project = next(row["project_id"] for row in listing["projects"] if row["name"] == PROJECT)
    params = {"path": str(scene), "project_id": project, "operation_id": operation(worker)}
    source = call(worker, "scene.open_read_only", params)["document_id"]
    plan = call(worker, "scene.import_plan", {"document_id": source})
    job = call(
        worker,
        "scene.import_editable",
        {
            "document_id": source,
            "expected_revision": "0",
            "plan_digest": plan["plan_digest"],
            "accept_losses": [row["kind"] for row in plan["losses"]],
            "operation_id": operation(worker),
        },
    )["job_id"]
    status = wait(worker, job)
    if status["status"] != "completed":
        raise OracleMismatch(f"The import of {scene.name} did not complete: {status}")
    adopted = call(worker, "scene.open", {"import_job_id": job, "operation_id": operation(worker)})
    return adopted["document_id"]


def handles(summary: dict[str, Any]) -> dict[str, dict[Any, str]]:
    """Detached handles by column position, level name and object name."""
    return {
        "$column": {row["position"]: row["column_id"] for row in summary["columns"]},
        "$level": {row["name"]: row["level_id"] for row in summary["levels"]},
        "$object": {row["name"]: row["object_id"] for row in summary["objects"]},
    }


def names_effects(value: Any) -> bool:
    """Whether an input holds an {"$fx": name} reference."""
    if isinstance(value, dict):
        return set(value) == {"$fx"} or any(names_effects(item) for item in value.values())
    if isinstance(value, list):
        return any(names_effects(item) for item in value)
    return False


def uses_effects(record: dict[str, Any]) -> bool:
    """Whether a case's scenes hold an effect graph the canonical form must reorder.

    Args:
        record: The case's case.json: an input naming an effect, or an `fx.` detached tool.
    """
    return names_effects(record["input"]) or (record["tool"] or "").startswith("fx.")


def effect_handles(worker: Worker, document: str) -> dict[Any, str]:
    """Detached effect handles by effect name."""
    graph = call(worker, "fx.graph", {"document_id": document, "limit": 512})
    return {row["name"]: row["fx_id"] for row in graph["effects"]}


def resolve(value: Any, table: dict[str, dict[Any, str]], project: Path) -> Any:
    """Replace every reference in an input with the detached handle or the project's path."""
    if isinstance(value, dict):
        if set(value) == {"$path"}:
            return str(project / value["$path"])
        if len(value) == 1 and next(iter(value)) in table:
            kind, key = next(iter(value.items()))
            return table[kind][key]
        return {name: resolve(item, table, project) for name, item in value.items()}
    if isinstance(value, list):
        return [resolve(item, table, project) for item in value]
    return value


def detached_scene(executable: Path, case: Path, record: dict[str, Any], work: Path) -> Path:
    """Apply the case's input with the detached tool and return the saved scene file."""
    inputs = work / "inputs"
    project = make_project(case, inputs)
    workspace = work / "workspace"
    workspace.mkdir(parents=True)
    worker = Worker(executable, workspace, inputs, work / "worker.log")
    try:
        document = import_editable(worker, project / "scenes" / "before.tnz")
        summary = call(worker, "scene.summary", {"document_id": document})
        revision = summary["revision"]
        if record["tool"]:
            table = handles(summary)
            if names_effects(record["input"]):
                table["$fx"] = effect_handles(worker, document)
            params = resolve(record["input"], table, project)
            params |= {
                "document_id": document,
                "expected_revision": revision,
                "operation_id": operation(worker),
            }
            result = call(worker, record["tool"], params)
            if "job_id" in result and wait(worker, result["job_id"])["status"] != "completed":
                raise OracleMismatch(f"The detached {record['tool']} job did not complete")
            revision = call(worker, "scene.summary", {"document_id": document})["revision"]
        target = workspace / "saved"
        call(
            worker,
            "scene.save_copy",
            {
                "document_id": document,
                "expected_revision": revision,
                "directory": str(target),
                "operation_id": operation(worker),
            },
        )
    finally:
        worker.close()
    # A package holds its scene at the top and the imported source under provenance/.
    scene = target / "scene.tnz"
    if not scene.is_file():
        raise OracleMismatch("The detached save wrote no scene.tnz")
    return scene


def verify_case(executable: Path, case: Path, work: Path) -> dict[str, Any]:
    """Compare every GUI route of one case with the detached tool; return the digests."""
    record = json.loads((case / "case.json").read_text(encoding="utf-8"))
    detached = detached_scene(executable, case, record, work)
    shutil.copy2(detached, case / "scenes" / "detached.tnz")
    effects = uses_effects(record)
    expected = scene_digest(detached, effects)
    digests = {"detached": expected}
    differences = {}
    for route in record["routes"]:
        saved = case / "scenes" / f"{route}.tnz"
        digests[route] = scene_digest(saved, effects)
        if digests[route] == expected:
            continue
        differences[route] = first_difference(detached, saved, effects)
        if record.get("expect", "equal") == "equal":
            raise OracleMismatch(
                f"{case.name}: the {route} route differs from the detached tool\n"
                + differences[route]
            )
    result = {"case": case.name, "tool": record["tool"], "digests": digests}
    if differences:
        result["differences"] = differences
    return result


def oracle_cases(fixture: Path, folder: str = ORACLE_FOLDER) -> list[Path]:
    """The case folders a GUI suite wrote under `folder` of the fixture; there must be one."""
    cases = sorted(path for path in (fixture / folder).glob("*") if path.is_dir())
    if not cases:
        raise OracleMismatch(f"The live fixture wrote no {folder} case")
    return cases


def verify_fixture(executable: Path, fixture: Path, work: Path) -> list[dict[str, Any]]:
    """Verify every oracle case the GUI fixture wrote; there must be at least one."""
    return [verify_case(executable, case, work / case.name) for case in oracle_cases(fixture)]


def main() -> int:
    """Verify a retained fixture folder and print the digests as JSON."""
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("executable", "fixture", "work"):
        parser.add_argument(f"--{option}", type=Path, required=True)
    arguments = parser.parse_args()
    try:
        results = verify_fixture(
            arguments.executable.resolve(strict=True),
            arguments.fixture.resolve(strict=True),
            arguments.work.resolve(),
        )
    except OracleMismatch as error:
        print(f"::error title=Live sheet oracle::{error}")
        return 1
    print(json.dumps(results, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
