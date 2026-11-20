"""Run the live FX GUI suite and compare each edit made three ways by saved-scene digest.

The native suite `mcp-live-fx` (`tests/mcp_live_fx_test.cpp`) runs in the normal editor
window. It writes `mcp-live-fx/evidence.json` (probes P-LF-1 to P-LF-3 and the refusal
proofs) and one folder per edit under `mcp-live-fx/fx-oracle/<case>/`:

    case.json          {"tool": detached tool, "input": {...}, "routes": [...]}
    scenes/before.tnz  the root scene before the edit
    scenes/<route>.tnz the scene after the live tool ("live") and the editor's command
                       ("editor")

This script then applies the same input with the detached tool through a real worker (open the
before scene read-only, import it as an editable document, run the tool, save a copy) and
requires every route's canonical scene digest to equal the detached one (rule R-T4). Effect
handles in the input are references by name: {"$fx": "Blur"}.

Usage: python3 ci-scripts/mcp_live_fx_oracle.py --executable APP --stuff DIR --output DIR
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import sys
import tempfile
import time
import traceback
from pathlib import Path
from typing import Any

from mcp_live import confirm_process_group_exit
from mcp_scene_access_cases import project_xml, scenes_xml
from mcp_worker import Worker
from run_harness_tests import annotation
from run_native_ui_test import isolated_fixture, run_captured_process

SUITE = "mcp-live-fx"
ORACLE_FOLDER = "fx-oracle"
PROJECT = "FxOracle"
TERMINAL = {"completed", "failed", "cancelled"}
# Save metadata that differs between routes and says nothing about the scene: the writer's
# name, the save history, cast identities and every file location.
DROPPED_ELEMENTS = ("generator", "history", "path")
DROPPED_ATTRIBUTES = ("castId", "castUnsaved")


class OracleMismatch(AssertionError):
    """A route's saved scene differs from the detached tool's."""


def canonical_scene(text: str) -> str:
    """Return a scene file's text without save metadata and with whitespace collapsed.

    Args:
        text: A .tnz file as the native writer wrote it.
    """
    for element in DROPPED_ELEMENTS:
        text = re.sub(rf"<{element}\b[^>]*>.*?</{element}>", f"<{element}/>", text, flags=re.S)
    for attribute in DROPPED_ATTRIBUTES:
        text = re.sub(rf'\s{attribute}="[^"]*"', "", text)
    return re.sub(r"\s+", " ", text).strip()


LINK = re.compile(r"<paramsLinkedTo> <\w+ id='(\d+)'/> </paramsLinkedTo>")


def block_id(block: str) -> str:
    """The stream object id an effect block defines."""
    found = re.search(r"<\w+ id='(\d+)'>", block)
    return found.group(1) if found else ""


def ring_roots(blocks: list[str]) -> dict[str, str]:
    """Each linked effect's id mapped to the id of the block that wrote the shared params."""
    targets = {block_id(block): LINK.search(block) for block in blocks}
    roots: dict[str, str] = {}
    for identity in targets:
        root, seen = identity, set()
        while (link := targets.get(root)) and root not in seen:
            seen.add(root)
            root = link.group(1)
        roots[identity] = root
    return roots


def linked_form(blocks: list[str]) -> list[str]:
    """Write every member of a linked group alike: the shared params plus the group's fxIds.

    The native writer gives the params to the member it writes first (address order) and a
    paramsLinkedTo reference to the others.
    """
    by_id = {block_id(block): block for block in blocks}
    roots = ring_roots(blocks)
    members: dict[str, list[str]] = {}
    for identity, root in roots.items():
        fx_id = re.findall(r"<fxId> (\S+) </fxId>", by_id[identity])[-1:]
        members.setdefault(root, []).extend(fx_id)
    result = []
    for block in blocks:
        root = roots[block_id(block)]
        if len(members[root]) < 2:
            result.append(block)
            continue
        params = re.search(r"<params>.*?</params>", by_id[root])
        shared = params.group(0) if params else ""
        ring = f" <ring> {' '.join(sorted(members[root]))} </ring>"
        result.append(LINK.sub(lambda _: shared, block).replace("</fxnode>", ring + " </fxnode>"))
    return result


def sorted_internal(text: str) -> str:
    """Return canonical text with the internal effects in fxId order and object ids renumbered.

    The native writer saves internal effects in heap-address order (`TFxSet::saveData` walks a
    std::set<TFx*>), so two equal graphs can be written in different orders, with their
    stream object ids numbered in that order and a linked group's params written by whichever
    member comes first. Linked members are written alike, the blocks are sorted by fxId and
    every `id='N'` is renumbered by first appearance, a bijection that keeps references; the
    terminal links are then sorted too.
    """
    match = re.search(r"<internal>(.*?)</internal>", text)
    if match:
        blocks = linked_form(re.findall(r"<fxnode>.*?</fxnode>", match.group(1)))
        blocks.sort(key=lambda block: re.findall(r"<fxId> (\S+) </fxId>", block)[-1:])
        text = text[: match.start(1)] + " ".join(blocks) + text[match.end(1) :]
    numbers: dict[str, str] = {}
    text = re.sub(
        r"id='(\d+)'",
        lambda found: f"id='{numbers.setdefault(found.group(1), str(len(numbers)))}'",
        text,
    )
    # Terminal links are written in the same address order (BUGS E27).
    match = re.search(r"<terminal>(.*?)</terminal>", text)
    if match:
        blocks = sorted(re.findall(r"<fxnode>.*?</fxnode>", match.group(1)))
        text = text[: match.start(1)] + " ".join(blocks) + text[match.end(1) :]
    return text


def scene_digest(path: Path) -> str:
    """The SHA-256 of a scene file's canonical text, internal effects in a stable order."""
    canonical = sorted_internal(canonical_scene(path.read_text(encoding="utf-8")))
    return hashlib.sha256(canonical.encode()).hexdigest()


def first_difference(left: Path, right: Path, context: int = 160) -> str:
    """Where two scenes' canonical texts first differ, for the failure message."""
    a = sorted_internal(canonical_scene(left.read_text(encoding="utf-8")))
    b = sorted_internal(canonical_scene(right.read_text(encoding="utf-8")))
    pairs = enumerate(zip(a, b, strict=False))
    index = next((i for i, (x, y) in pairs if x != y), min(len(a), len(b)))
    start, end = max(0, index - context // 2), index + context
    return f"{left.name}: ...{a[start:end]}...\n{right.name}: ...{b[start:end]}..."


def call(worker: Worker, method: str, params: dict[str, Any]) -> dict[str, Any]:
    """Call the worker and require a result."""
    response = worker.call(method, params)
    if "error" in response:
        raise OracleMismatch(f"{method} failed: {response['error']}")
    return response["result"]


def operation(worker: Worker) -> str:
    """A fresh operation id for one write of this worker."""
    return f"fx-oracle-{worker.sequence + 1}"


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
    folder = scene.parent.parent.resolve()
    project = next(
        row["project_id"] for row in listing["projects"] if Path(row["folder"]).resolve() == folder
    )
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


def effect_handles(worker: Worker, document: str) -> dict[str, str]:
    """Detached effect handles by effect name."""
    graph = call(worker, "fx.graph", {"document_id": document, "limit": 512})
    return {row["name"]: row["fx_id"] for row in graph["effects"]}


def resolve(value: Any, table: dict[str, str]) -> Any:
    """Replace every {"$fx": name} reference with the detached document's handle."""
    if isinstance(value, dict):
        if set(value) == {"$fx"}:
            return table[value["$fx"]]
        return {name: resolve(item, table) for name, item in value.items()}
    if isinstance(value, list):
        return [resolve(item, table) for item in value]
    return value


def make_project(case: Path) -> None:
    """Add the project files the worker needs around the fixture's scenes."""
    folders = {"drawings": "drawings", "scenes": "scenes", "extras": "extras", "outputs": "outputs"}
    (case / f"{PROJECT}_otprj.xml").write_text(project_xml(folders), encoding="utf-8")
    (case / "scenes" / "scenes.xml").write_text(scenes_xml(), encoding="utf-8")


def detached_scene(executable: Path, case: Path, record: dict[str, Any], work: Path) -> Path:
    """Apply the case's input with the detached tool and return the saved scene file."""
    make_project(case)
    workspace = (work / "workspace").resolve()
    workspace.mkdir(parents=True)
    worker = Worker(executable, workspace, case, work / "worker.log")
    try:
        document = import_editable(worker, case / "scenes" / "before.tnz")
        params = resolve(record["input"], effect_handles(worker, document))
        revision = call(worker, "scene.summary", {"document_id": document})["revision"]
        params |= {
            "document_id": document,
            "expected_revision": revision,
            "operation_id": operation(worker),
        }
        call(worker, record["tool"], params)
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
    # An imported document's package also carries its source scene.
    scenes = sorted(path for path in target.rglob("*.tnz") if "provenance" not in path.parts)
    if len(scenes) != 1:
        names = [str(path.relative_to(target)) for path in scenes]
        raise OracleMismatch(f"The detached save wrote {len(scenes)} scene files: {names}")
    return scenes[0]


def verify_case(executable: Path, case: Path, work: Path) -> dict[str, Any]:
    """Compare every GUI route of one case with the detached tool; return the digests."""
    record = json.loads((case / "case.json").read_text(encoding="utf-8"))
    detached = detached_scene(executable, case, record, work)
    expected = scene_digest(detached)
    digests = {"detached": expected}
    shutil.copy2(detached, case / "scenes" / "detached.tnz")
    mismatches = []
    for route in record["routes"]:
        saved = case / "scenes" / f"{route}.tnz"
        digests[route] = scene_digest(saved)
        if digests[route] != expected:
            mismatches.append(route)
    result = {"case": case.name, "tool": record["tool"], "digests": digests}
    if mismatches:
        result["first_difference"] = first_difference(
            detached, case / "scenes" / f"{mismatches[0]}.tnz"
        )
    return result


def checked_case(executable: Path, case: Path, work: Path) -> dict[str, Any]:
    """verify_case, with a detached tool that fails recorded as the case's error."""
    try:
        return verify_case(executable, case, work)
    except OracleMismatch as error:
        return {"case": case.name, "digests": {}, "error": str(error)}


def verify_fixture(executable: Path, fixture: Path, work: Path) -> list[dict[str, Any]]:
    """Verify every oracle case the GUI suite wrote; there must be at least one."""
    cases = sorted(path for path in (fixture / ORACLE_FOLDER).glob("*") if path.is_dir())
    if not cases:
        raise OracleMismatch("The live FX suite wrote no oracle case")
    return [checked_case(executable, case, work / case.name) for case in cases]


def mismatched(results: list[dict[str, Any]]) -> list[str]:
    """The cases that failed or where a route's digest differs from the detached tool's."""
    return [
        result["case"]
        for result in results
        if "error" in result or len(set(result["digests"].values())) != 1
    ]


def oracle(executable: Path, fixture: Path) -> list[dict[str, Any]]:
    """Run the oracle over a retained fixture folder."""
    scratch = None if os.name == "nt" else "/tmp"
    with tempfile.TemporaryDirectory(prefix="gzf-", dir=scratch) as work:
        return verify_fixture(executable, fixture, Path(work))


def run_suite(arguments: argparse.Namespace, report: dict[str, Any]) -> None:
    """Run the GUI suite in an isolated profile, then the oracle over its cases."""
    state: dict[str, Any] = {"safe_to_release": True}
    with isolated_fixture(arguments.stuff, arguments.executable, None, state) as (
        directory,
        environment,
    ):
        fixture = directory / SUITE
        fixture.mkdir()
        environment["GROUNDZERO_NATIVE_UI_SUITE"] = SUITE
        try:
            result = run_captured_process(
                [str(arguments.executable), "--test-native-ui"],
                cwd=directory,
                environment=environment,
                timeout=600,
                runtime_state=state,
            )
        finally:
            (arguments.output / "native-output.txt").write_bytes(state.get("output", b""))
        confirm_process_group_exit(state)
        report["native_exit_code"] = result.returncode
        evidence = json.loads((fixture / "evidence.json").read_text(encoding="utf-8"))
        report["evidence"] = evidence
        shutil.copytree(fixture, arguments.output / "evidence")
        if result.returncode != 0 or evidence.get("status") != "passed":
            raise AssertionError(f"The live FX suite failed: {evidence.get('error')}")
    report["oracle"] = oracle(arguments.executable, arguments.output / "evidence")
    failed = mismatched(report["oracle"])
    if failed:
        raise OracleMismatch(f"Routes differ from the detached tool in: {failed}")


def parse_arguments() -> argparse.Namespace:
    """Accept the application, its stuff folder and a new output directory."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    for option in ("executable", "stuff", "output"):
        parser.add_argument(f"--{option}", type=Path, required=True)
    arguments = parser.parse_args()
    arguments.executable = arguments.executable.resolve(strict=True)
    arguments.stuff = arguments.stuff.resolve(strict=True)
    arguments.output = arguments.output.resolve()
    arguments.output.mkdir(parents=True, exist_ok=False)
    return arguments


def main() -> int:
    """Write the report and an annotation for any failure; zero only when all routes agree."""
    arguments = parse_arguments()
    report: dict[str, Any] = {"status": "failed"}
    try:
        run_suite(arguments, report)
        report["status"] = "passed"
    except (AssertionError, KeyError, OSError, ValueError, RuntimeError):
        report["error"] = traceback.format_exc()
        annotation("Live FX qualification failed", report["error"])
    (arguments.output / "report.json").write_text(
        json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8"
    )
    return 0 if report["status"] == "passed" else 1


if __name__ == "__main__":
    sys.exit(main())
