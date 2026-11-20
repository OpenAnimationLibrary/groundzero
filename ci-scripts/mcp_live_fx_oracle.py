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


DEFINITION = re.compile(r"<(\w+) id='(\d+)'>((?:(?!<\w+ id='\d+'>).)*?)</\1>")
REFERENCE = re.compile(r"<(\w+) id='(\d+)'/>")
LINK = re.compile(r"<paramsLinkedTo> <\w+ id='(\d+)'/> </paramsLinkedTo>")


def extract_objects(text: str) -> tuple[str, dict[str, str]]:
    """Move every stream object definition out of the text, leaving a reference in its place.

    The native stream writes an object where it first occurs (inside another effect's port,
    for one) and numbers objects in that order, so both depend on the writer's order.
    """
    objects: dict[str, str] = {}
    while found := DEFINITION.search(text):
        tag, identity, body = found.groups()
        objects[identity] = f"<{tag}> {body.strip()} </{tag}>"
        text = text[: found.start()] + f"<{tag} id='{identity}'/>" + text[found.end() :]
    return text, objects


def stable_names(text: str, objects: dict[str, str]) -> dict[str, str]:
    """A name per object id: its type and fxId, else its place in a walk of the references."""
    names: dict[str, str] = {}
    pending = [found.group(2) for found in REFERENCE.finditer(text)]
    while pending:
        identity = pending.pop(0)
        if identity in names or identity not in objects:
            continue
        body = objects[identity]
        fx_id = re.findall(r"<fxId> (\S+) </fxId>", body)
        tag = body[1 : body.index(">")]
        own = fx_id[-1] if fx_id and fx_id[-1] != '""' else f"#{len(names)}"
        names[identity] = f"{tag}:{own}"
        pending.extend(found.group(2) for found in REFERENCE.finditer(body))
    return names


def shared_params(objects: dict[str, str]) -> dict[str, str]:
    """Each linked member's params and group, written alike whichever member held them.

    The native writer gives the params to the member it writes first and a paramsLinkedTo
    reference to the others.
    """
    roots: dict[str, str] = {}
    for identity in objects:
        root, seen = identity, set()
        while (link := LINK.search(objects.get(root, ""))) and root not in seen:
            seen.add(root)
            root = link.group(1)
        roots[identity] = root
    groups: dict[str, list[str]] = {}
    for identity, root in roots.items():
        groups.setdefault(root, []).append(identity)
    result = {}
    for root, members in groups.items():
        params = re.search(r"<params>.*?</params>", objects.get(root, ""))
        for identity in members if len(members) > 1 else []:
            result[identity] = f"{params.group(0) if params else ''} <ring/>"
    return result


def sort_blocks(text: str, section: str) -> str:
    """Sort the fxnode blocks of one graph section, which the writer orders by address."""
    match = re.search(rf"<{section}>(.*?)</{section}>", text)
    if not match:
        return text
    blocks = sorted(re.findall(r"<fxnode>.*?</fxnode>", match.group(1)))
    return text[: match.start(1)] + " ".join(blocks) + text[match.end(1) :]


def sorted_internal(text: str) -> str:
    """Return canonical text independent of the native writer's address order.

    `TFxSet::saveData` walks a std::set<TFx*> (BUGS E27, E28), so two equal graphs can be
    written in different orders, define an effect at a different first occurrence, number
    stream objects differently and give a linked group's params to a different member. The
    definitions are moved into a table named by type and fxId, linked members share their
    params and the internal and terminal sections are sorted; every reference is kept.
    """
    reduced, objects = extract_objects(text)
    names = stable_names(reduced, objects)
    shared = shared_params(objects)
    for identity, params in shared.items():
        body = re.sub(r"<params>.*?</params>", "", objects[identity], count=1)
        objects[identity] = re.sub(r"\s+", " ", LINK.sub("", body)) + " " + params

    def rename(value: str) -> str:
        return REFERENCE.sub(lambda found: f"<{names.get(found.group(2), found.group(2))}/>", value)

    reduced = sort_blocks(sort_blocks(rename(reduced), "internal"), "terminal")
    table = sorted(f"{names.get(key, key)} = {rename(body)}" for key, body in objects.items())
    return reduced + " || " + " | ".join(table)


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
