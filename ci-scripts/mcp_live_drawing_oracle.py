"""Compare one live drawing edit with the detached tool by its drawing record (w5-live-drawing).

The live GUI fixture (`tests/mcp_live_drawing_test.cpp`) writes one folder per case under
`<fixture>/drawing-oracle/<case>/`, laid out as `mcp_live_sheet_oracle.py` lays out its cases:

    case.json          {"tool": detached tool, "input": {...}, "kind": "drawing" or "style",
                        "level": level name, "style_id": style or null,
                        "records": {route: record}}
    scenes/before.tnz  the root scene before the edit
    drawings/...       the level files the scene names as +drawings/...

A drawing edit changes a level file, not the scene file, so the routes are compared by what the
drawing holds after them: the drawing's `content_digest` (as `drawing.inspect` reports it) for a
drawing edit, and the style's record from `palette.inspect` (its keys, and its colour when it has
none) for a style edit. This module applies the case's input with the detached tool through a real
worker on the before scene and requires every GUI route's record ("live", and "editor" where the
editor has the command) to equal the detached one.

Usage: python3 ci-scripts/mcp_live_drawing_oracle.py --executable APP --fixture DIR --work DIR
"""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
from pathlib import Path
from typing import Any

from mcp_live_sheet_oracle import (
    OracleMismatch,
    call,
    handles,
    import_editable,
    make_project,
    operation,
    resolve,
)
from mcp_worker import Worker

ORACLE_FOLDER = "drawing-oracle"
# The live drawing tools, by slice of the contract.
DRAWING_TOOLS: tuple[str, ...] = (
    "live.brush.stroke",
    "live.vector.fill",
    "live.raster.patch",
    "live.palette.update_style",
    "live.vector.group.create",
    "live.vector.group.remove",
    "live.vector.order.move",
)


def style_record(style: dict[str, Any]) -> dict[str, Any]:
    """The part of a palette.inspect style the live fixture records."""
    record = {"keyframes": style["keyframes"], "animation": style["animation"]}
    if not style["keyframes"]:
        record["color"] = style["color"]
    return record


def detached_record(worker: Worker, document: str, level: str, record: dict[str, Any]) -> Any:
    """Read the drawing record of the case's target from the detached document."""
    if record["kind"] == "style":
        style = record["style_id"]
        read = call(
            worker,
            "palette.inspect",
            {"document_id": document, "level_id": level, "offset": style, "limit": 1},
        )
        return style_record(read["styles"][0])
    read = call(
        worker,
        "drawing.inspect",
        {"document_id": document, "level_id": level, "drawing_id": record["input"]["drawing_id"]},
    )
    return read["content_digest"]


def detached_value(executable: Path, case: Path, record: dict[str, Any], work: Path) -> Any:
    """Apply the case's input with the detached tool and return the drawing record."""
    inputs = work / "inputs"
    project = make_project(case, inputs)
    workspace = work / "workspace"
    workspace.mkdir(parents=True)
    worker = Worker(executable, workspace, inputs, work / "worker.log")
    try:
        document = import_editable(worker, project / "scenes" / "before.tnz")
        summary = call(worker, "scene.summary", {"document_id": document})
        table = handles(summary)
        params = resolve(record["input"], table, project)
        params |= {
            "document_id": document,
            "expected_revision": summary["revision"],
            "operation_id": operation(worker),
        }
        call(worker, record["tool"], params)
        return detached_record(worker, document, table["$level"][record["level"]], record)
    finally:
        worker.close()


def digest(value: Any) -> str:
    """The SHA-256 of a record's canonical JSON."""
    return hashlib.sha256(json.dumps(value, sort_keys=True).encode()).hexdigest()


def verify_case(executable: Path, case: Path, work: Path) -> dict[str, Any]:
    """Compare every GUI route of one case with the detached tool; return the digests."""
    record = json.loads((case / "case.json").read_text(encoding="utf-8"))
    expected = detached_value(executable, case, record, work)
    digests = {"detached": digest(expected)}
    for route, value in record["records"].items():
        digests[route] = digest(value)
        if value != expected:
            raise OracleMismatch(
                f"{case.name}: the {route} route's drawing differs from the detached "
                f"{record['tool']}: {json.dumps(value)} != {json.dumps(expected)}"
            )
    return {"case": case.name, "tool": record["tool"], "digests": digests}


def verify_fixture(executable: Path, fixture: Path, work: Path) -> list[dict[str, Any]]:
    """Verify every drawing oracle case the GUI fixture wrote; there must be at least one."""
    cases = sorted(path for path in (fixture / ORACLE_FOLDER).glob("*") if path.is_dir())
    if not cases:
        raise OracleMismatch("The live fixture wrote no drawing oracle case")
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
        print(f"::error title=Live drawing oracle::{error}")
        return 1
    print(json.dumps(results, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
