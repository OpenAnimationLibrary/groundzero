"""Compare one live intake edit made three ways by saved-scene digest (W4 live intake, rule R-T4).

The live GUI fixture (`tests/mcp_live_intake_test.cpp`) writes one folder per case under
`<fixture>/intake-oracle/<case>/`:

    case.json          {"tool": detached tool, "input": {...}, "routes": [...], "expect": ...}
    scenes/before.tnz  the scene before the edit
    scenes/<route>.tnz the scene after the edit by each GUI route ("live", "editor")
    drawings/, src/    the level files the scenes and the input name

This module applies the same input with the detached tool through a real worker (open the before
scene read-only, import it as an editable document, run the tool, save a copy) and compares every
route's canonical scene digest with the detached one. `expect` "equal" fails on a difference;
"report" (a probe) records the first difference instead. References in the input are resolved
against the worker's document and the case folder: {"$level": name}, {"$path": relative}.

Usage: python3 ci-scripts/mcp_live_intake_oracle.py --executable APP --fixture DIR --work DIR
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

from mcp_scene_access_cases import project_xml, scenes_xml
from mcp_worker import Worker

ORACLE_FOLDER = "intake-oracle"
TERMINAL = {"completed", "failed", "cancelled"}
# Save metadata that differs between routes and says nothing about the scene: the writer's
# name, the save history, cast identities and every file location.
DROPPED_ELEMENTS = ("generator", "history", "path")
DROPPED_ATTRIBUTES = ("castId", "castUnsaved")


class OracleMismatch(AssertionError):
    """A route's saved scene differs from the detached tool's."""


# A cast folder's level references: the writer lists them in heap-address order
# (TLevelSet's folder table is keyed by level pointer, BUGS E31), so two processes differ.
FOLDER_LEVELS = re.compile(r"<levels>((?:\s*<level id='\d+'/>)+)\s*</levels>")
FOLDER_ENTRY = re.compile(r"<level id='(\d+)'/>")


# The terminal FX list is also written in heap-address order (BUGS E27).
TERMINAL_NODES = re.compile(
    r"<terminal>((?:\s*<fxnode>\s*<\w+ id='\d+'/>\s*</fxnode>)+)\s*</terminal>"
)
TERMINAL_ENTRY = re.compile(r"<fxnode>\s*(<\w+ id='(\d+)'/>)\s*</fxnode>")


def _sorted_terminal(match: re.Match[str]) -> str:
    entries = sorted(TERMINAL_ENTRY.findall(match.group(1)), key=lambda entry: int(entry[1]))
    return "<terminal>" + "".join(f"<fxnode>{node}</fxnode>" for node, _ in entries) + "</terminal>"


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
    text = TERMINAL_NODES.sub(_sorted_terminal, text)
    return re.sub(r"\s+", " ", text).strip()


def scene_digest(path: Path) -> str:
    """The SHA-256 of a scene file's canonical text."""
    return hashlib.sha256(canonical_scene(path.read_text(encoding="utf-8")).encode()).hexdigest()


def first_difference(left: Path, right: Path, context: int = 160) -> str:
    """Where two scenes' canonical texts first differ, for the failure message."""
    a = canonical_scene(left.read_text(encoding="utf-8"))
    b = canonical_scene(right.read_text(encoding="utf-8"))
    pairs = enumerate(zip(a, b, strict=False))
    index = next((i for i, (x, y) in pairs if x != y), min(len(a), len(b)))
    start, end = max(0, index - context // 2), index + context
    return f"{left.name}: ...{a[start:end]}...\n{right.name}: ...{b[start:end]}..."


def make_project(case: Path) -> None:
    """Add the project files the worker needs around the fixture's scenes and drawings."""
    folders = {"drawings": "drawings", "scenes": "scenes", "extras": "extras", "outputs": "outputs"}
    # A project is a folder holding <folder name>_otprj.xml.
    (case / f"{case.name}_otprj.xml").write_text(project_xml(folders), encoding="utf-8")
    (case / "scenes" / "scenes.xml").write_text(scenes_xml(), encoding="utf-8")


def call(worker: Worker, method: str, params: dict[str, Any]) -> dict[str, Any]:
    """Call the worker and require a result."""
    response = worker.call(method, params)
    if "error" in response:
        raise OracleMismatch(f"{method} failed: {response['error']}")
    return response["result"]


def operation(worker: Worker) -> str:
    """A fresh operation id for one write of this worker."""
    return f"intake-oracle-{worker.sequence + 1}"


def wait(worker: Worker, job: str) -> dict[str, Any]:
    """Poll a job until it ends."""
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        status = call(worker, "job.status", {"job_id": job})
        if status["status"] in TERMINAL:
            return status
        time.sleep(0.05)
    raise OracleMismatch(f"Job {job} did not finish within 120 s")


def import_editable(worker: Worker, scene: Path, name: str) -> str:
    """Open a scene read-only, import it with every planned loss accepted, adopt it."""
    listing = call(worker, "project.list", {"limit": 64})
    projects = [row["project_id"] for row in listing["projects"] if row["name"] == name]
    if not projects:
        raise OracleMismatch(f"The worker lists no project {name}: {listing}")
    project = projects[0]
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


def resolve(value: Any, levels: dict[str, str], case: Path) -> Any:
    """Replace every reference in an input with the worker's handle or the case's path."""
    if isinstance(value, dict):
        if set(value) == {"$level"}:
            return levels[value["$level"]]
        if set(value) == {"$path"}:
            return str(case / value["$path"])
        return {name: resolve(item, levels, case) for name, item in value.items()}
    if isinstance(value, list):
        return [resolve(item, levels, case) for item in value]
    return value


def apply_tool(worker: Worker, document: str, record: dict[str, Any], case: Path) -> None:
    """Run the case's detached tool on the document, waiting for it when it is a job."""
    summary = call(worker, "scene.summary", {"document_id": document})
    levels = {row["name"]: row["level_id"] for row in summary["levels"]}
    params = resolve(record["input"], levels, case)
    params |= {
        "document_id": document,
        "expected_revision": summary["revision"],
        "operation_id": operation(worker),
    }
    result = call(worker, record["tool"], params)
    if "job_id" in result and wait(worker, result["job_id"])["status"] != "completed":
        raise OracleMismatch(f"The detached {record['tool']} job did not complete")


def detached_scene(executable: Path, case: Path, record: dict[str, Any], work: Path) -> Path:
    """Apply the case's input with the detached tool and return the saved scene file."""
    make_project(case)
    workspace = work / "workspace"
    workspace.mkdir(parents=True)
    worker = Worker(executable, workspace, case, work / "worker.log")
    target = workspace / "saved"
    try:
        document = import_editable(worker, case / "scenes" / "before.tnz", case.name)
        apply_tool(worker, document, record, case)
        revision = call(worker, "scene.summary", {"document_id": document})["revision"]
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
    # A package keeps the scene it was imported from under provenance/.
    scenes = sorted(path for path in target.rglob("*.tnz") if "provenance" not in path.parts)
    if len(scenes) != 1:
        raise OracleMismatch(f"The detached save wrote {len(scenes)} scene files")
    return scenes[0]


def verify_case(executable: Path, case: Path, work: Path) -> dict[str, Any]:
    """Compare every GUI route of one case with the detached tool; return the digests."""
    record = json.loads((case / "case.json").read_text(encoding="utf-8"))
    detached = detached_scene(executable, case, record, work)
    shutil.copy2(detached, case / "scenes" / "detached.tnz")
    expected = scene_digest(detached)
    result: dict[str, Any] = {"case": case.name, "tool": record["tool"]}
    digests = {"detached": expected}
    differences = {}
    for route in record["routes"]:
        saved = case / "scenes" / f"{route}.tnz"
        digests[route] = scene_digest(saved)
        if digests[route] == expected:
            continue
        differences[route] = first_difference(detached, saved)
        if record["expect"] == "equal":
            raise OracleMismatch(
                f"{case.name}: the {route} route differs from the detached tool\n"
                + differences[route]
            )
    result["digests"] = digests
    result["differences"] = differences
    return result


def verify_fixture(executable: Path, fixture: Path, work: Path) -> list[dict[str, Any]]:
    """Verify every oracle case the GUI fixture wrote; there must be at least one."""
    cases = sorted(path for path in (fixture / ORACLE_FOLDER).glob("*") if path.is_dir())
    if not cases:
        raise OracleMismatch("The live fixture wrote no intake oracle case")
    return [verify_case(executable, case, work / case.name) for case in cases]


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
        print(f"::error title=Live intake oracle::{error}")
        return 1
    print(json.dumps(results, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
