"""The W7 parity matrix: what each audio, storyboard, lip-sync, Library, cast, reference,
recovery and export tool is proven.

`mcp_w7_matrix.json` holds one row for every worker tool in scope (the toolsets, prefixes and
names of its `scope`, read against the census) and one cell for every proof such a tool owes:
save and reopen, stale revision and retry, cancellation of its job, a refusal that leaves the
document and the files whole, a fractional frame rate, a mix without an output device, and undo.
A cell is `proven` (and names the acceptance cases that show it), `not_proven` (a gap, with the
reason), `not_applicable` (with the reason) or `not_available` (undo: the detached worker keeps no
history). `doc/mcp_w7_parity.md` is generated from the data. It is the fourth matrix, after
`mcp_drawing_matrix.py`, `mcp_fx_matrix.py` and `mcp_rig_matrix.py`, and shares the first one's
cell checks and platform runs; its case reader (`mcp_w7_matrix_evidence.py`) also sees fractional
frame rates. A case that only compares schemas proves nothing.

    mcp_w7_matrix.py                       check the data and the document (no worker)
    mcp_w7_matrix.py --executable APP      also compare with the live catalog of APP
    mcp_w7_matrix.py --update              regenerate: add a row for every tool in scope, drop
                                           rows of removed tools, fill the cells the census, the
                                           revision table and the scope decide, rewrite the
                                           document; never changes a cell someone filled
    mcp_w7_matrix.py --suggest TOOL        list the cases that name TOOL and the proofs each
                                           can show
    mcp_w7_matrix.py --document PATH       write the document to PATH
    mcp_w7_matrix.py record --executable APP --reason WHY --proof P [--proof P ...]
                                           store a run: the identity APP reports and the
                                           `replay.py` proofs of the cited cases

The check fails when

- a tool in scope has no row, a tool of a W7 family (`mcp_w7_matrix_absence.FAMILIES`) is
  advertised without one, or a row is for a tool that is gone or out of scope: run `--update`;
- a cell is `proven` without a case, or names a case that does not exist, does not name the tool,
  never drives a worker, lacks the calls the proof needs (a save and reopen, a stale revision, a
  job cancel, a refusal, a fractional frame rate, an offline mix) or is a schema-only case;
- a cell that is not proven has no reason, undo is proven, or a tool that runs as a job has its
  cancellation marked not applicable;
- a tool of the families declares or describes undo, or plays sound on an output device;
- a platform is labelled complete although a case it cites was not run and passed by its latest
  run in both client modes, so a subset run cannot be labelled complete;
- the generated document differs from the data.
"""

from __future__ import annotations

import argparse
import json
import sys
from collections import Counter
from pathlib import Path
from typing import Any

import mcp_census
import mcp_drawing_matrix as drawing
import mcp_w7_matrix_absence as absence
import mcp_w7_matrix_evidence as evidence
from mcp_w7_matrix_text import render_document

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / "ci-scripts"
DATA_PATH = SCRIPTS / "mcp_w7_matrix.json"
DOCUMENT_PATH = ROOT / "doc" / "mcp_w7_parity.md"
DOCUMENT_RELATIVE = "doc/mcp_w7_parity.md"
ACCEPTANCE_MODULE = "mcp_acceptance"
SCHEMA_VERSION = 1
MINIMUM_REASON = drawing.MINIMUM_REASON
STATUSES = drawing.STATUSES
GAP_REASON = drawing.GAP_REASON
COLUMNS: tuple[dict[str, Any], ...] = (
    {
        "id": "reopen",
        "title": "Reopen",
        "proof": "an edit saved to a package and reopened, compared with the state before",
        "needs": [["scene.open"], ["scene.save_copy", "scene.save"]],
    },
    {
        "id": "stale_revision",
        "title": "Stale revision, retry",
        "proof": "a call with an old revision is refused unchanged; an exact retry replays",
        "needs": [["revision_conflict", "stale_revision"]],
    },
    {
        "id": "cancellation",
        "title": "Cancellation",
        "proof": "a running job is cancelled and leaves the document and the files as they were",
        "needs": [["job.cancel"]],
    },
    {
        "id": "partial_failure",
        "title": "Whole on refusal",
        "proof": "a refused or interrupted call leaves the document and the files whole",
        "needs": [],
        "refusal": True,
    },
    {
        "id": "fractional_rate",
        "title": "Fractional rate",
        "proof": "a scene at 23.976, 29.97 or 12.5 frames per second gives the exact result",
        "needs": [[evidence.FRACTIONAL_RATE]],
    },
    {
        "id": "mix_no_device",
        "title": "Mix without a device",
        "proof": "the offline mix is made and compared with no audio output device in use",
        "needs": [["audio.mixdown"]],
    },
    {
        "id": "undo",
        "title": "Undo",
        "proof": "undo is not offered: the detached worker keeps no history",
        "needs": [],
    },
)
COLUMN_IDS = tuple(column["id"] for column in COLUMNS)
UNDO_REASON = (
    "undo is not available in the detached worker: it keeps no history, the tool's effect row "
    "says undo none and its description offers none; the inverse is a sequence of operations "
    "built from what each call returned"
)
READ_REASON = drawing.READ_REASON
SYNC_REASON = drawing.SYNC_REASON


def load_data(path: Path = DATA_PATH) -> dict[str, Any]:
    """Read the matrix data."""
    return json.loads(path.read_text(encoding="utf-8"))


def dump_data(data: dict[str, Any]) -> str:
    """Serialize the data with a stable layout."""
    return json.dumps(data, indent=1, ensure_ascii=False) + "\n"


def is_outside(scope: dict[str, Any], tool: str) -> bool:
    """Whether the scope declares a tool, or its prefix, outside."""
    outside = scope["outside"]
    return tool in outside or any(tool.startswith(p) for p in outside if p[-1] == ".")


def tools_in_scope(data: dict[str, Any], tools: dict[str, Any]) -> list[str]:
    """The tools the scope names by toolset, prefix or name, less those declared outside.

    Args:
        data: The matrix data.
        tools: The census's tools, or the live descriptors; each entry names its `toolset`.
    """
    scope = data["scope"]

    def kept(name: str) -> bool:
        if is_outside(scope, name):
            return False
        return (
            name in scope["names"]
            or name.startswith(tuple(scope["prefixes"]))
            or tools[name].get("toolset") in scope["toolsets"]
        )

    return sorted(name for name in tools if kept(name))


def _neutral_reason(scope: dict[str, Any], column: str, tool: str) -> str | None:
    """The reason a proof does not apply to a tool, by the longest matching scope entry."""
    entries = scope["neutral"].get(column, {})
    matches = [key for key in entries if tool.startswith(key)]
    return entries[max(matches, key=len)] if matches else None


def seed_cell(
    column: str, tool: str, entry: dict[str, Any], scope: dict[str, Any]
) -> dict[str, Any]:
    """The cell the census, the scope and the revision table decide for a tool and a proof."""
    writes = entry["writes"]
    if column == "undo":
        return {
            "status": "not_available" if writes else "not_applicable",
            "reason": UNDO_REASON if writes else READ_REASON,
        }
    if not writes:
        return {"status": "not_applicable", "reason": READ_REASON}
    neutral = _neutral_reason(scope, column, tool)
    if neutral:
        return {"status": "not_applicable", "reason": neutral}
    if column == "cancellation" and tool not in scope["job_tools"]:
        return {"status": "not_applicable", "reason": SYNC_REASON}
    stale = drawing.stale_case(tool)
    if column == "stale_revision" and stale:
        return {"status": "proven", "cases": [stale]}
    return {"status": "not_proven", "reason": GAP_REASON}


def update_rows(data: dict[str, Any], census: dict[str, Any]) -> None:
    """Add a row for every tool in scope and drop rows of tools that left it."""
    rows: dict[str, Any] = {}
    for tool in tools_in_scope(data, census["tools"]):
        old = data["rows"].get(tool, {})
        entry = census["tools"][tool]
        rows[tool] = {
            column: old[column]
            if column in old and not drawing.is_seed_gap(old[column])
            else seed_cell(column, tool, entry, data["scope"])
            for column in COLUMN_IDS
        }
    data["rows"] = rows


def _tool_cell_problems(
    where: str, tool: str, name: str, cell: dict[str, Any], data: dict[str, Any]
) -> list[str]:
    """What a cell claims that the job list or the undo rule contradicts."""
    found = []
    status = cell.get("status")
    if name == "undo" and status == "proven":
        found.append(f"{where}: undo is never proven; the detached worker has none")
    if name == "cancellation" and status == "not_applicable" and tool in data["scope"]["job_tools"]:
        found.append(f"{where}: the tool runs as a job, so its cancellation is owed")
    return found


def check_rows(data: dict[str, Any], census: dict[str, Any]) -> list[str]:
    """Every way the rows miss a tool in scope, or claim more than their cases show."""
    wanted = set(tools_in_scope(data, census["tools"]))
    found = [
        f"W7 tool {tool} has no parity row: run mcp_w7_matrix.py --update, then fill its "
        "cells or leave them as gaps"
        for tool in sorted(wanted - set(data["rows"]))
    ]
    found += [
        f"row {tool} is for a tool that is gone or out of scope: run mcp_w7_matrix.py --update"
        for tool in sorted(set(data["rows"]) - wanted)
    ]
    columns = {column["id"]: column for column in COLUMNS}
    for tool in sorted(set(data["rows"]) & wanted):
        row = data["rows"][tool]
        found += [f"{tool}: no cell for {c}" for c in COLUMN_IDS if c not in row]
        for name, cell in row.items():
            where = f"{tool} / {name}"
            if name not in columns:
                found.append(f"{where}: not a column")
                continue
            found += drawing.cell_shape(where, cell, name)
            found += _tool_cell_problems(where, tool, name, cell, data)
            if name == "undo":
                continue
            for case_id in cell.get("cases", []):
                found += evidence.case_problems(where, case_id, tool, columns[name])
    return found


def check_scope(data: dict[str, Any], census: dict[str, Any]) -> list[str]:
    """Scope data must be whole: reasons given, planned tools not yet real, names known."""
    scope = data["scope"]
    found = []
    for tool, reason in sorted(scope["planned"].items()):
        if tool in census["tools"]:
            found.append(f"scope.planned {tool} is advertised now: move it to scope.names")
        if len(reason.strip()) < MINIMUM_REASON:
            found.append(f"scope.planned {tool}: the reason is missing")
    found += [
        f"scope.names {tool} is not in the census and not under scope.planned"
        for tool in sorted(set(scope["names"]) - set(census["tools"]) - set(scope["planned"]))
    ]
    found += [
        f"scope.job_tools {tool} is not a tool of the census"
        for tool in sorted(set(scope["job_tools"]) - set(census["tools"]))
    ]
    found += [
        f"scope.outside {key}: the reason is missing"
        for key, reason in sorted(scope["outside"].items())
        if len(reason.strip()) < MINIMUM_REASON
    ]
    for column, entries in scope["neutral"].items():
        found += [
            f"scope.neutral {column} {key}: the column does not exist or the reason is missing"
            for key, reason in sorted(entries.items())
            if column not in COLUMN_IDS or len(reason.strip()) < MINIMUM_REASON
        ]
    return found


def cited_cases(data: dict[str, Any]) -> list[str]:
    """Every case any cell or capability names, once, in order."""
    return drawing.cited_cases(data)


def check_data(
    data: dict[str, Any],
    census: dict[str, Any],
    tools: dict[str, dict[str, Any]] | None = None,
) -> list[str]:
    """Every way the data does not describe the tools, or states more than its cases show.

    Args:
        data: The matrix data.
        census: The capability census.
        tools: The live descriptors by name, when a worker's catalog is at hand; the census's
            own tool names stand in otherwise, which checks names but not descriptions.
    """
    found = [] if data.get("schema_version") == SCHEMA_VERSION else ["schema_version differs"]
    found += check_scope(data, census) + check_rows(data, census)
    found += drawing.check_platforms(data, census)
    scope = set(tools_in_scope(data, tools if tools is not None else census["tools"]))
    found += absence.check_capabilities(data, census, tools, evidence.reach_of, scope)
    return found


def check_live(
    data: dict[str, Any], census: dict[str, Any], capabilities: dict[str, Any]
) -> list[str]:
    """Compare the matrix with the catalog of a running worker, descriptions and jobs included."""
    tools = {tool["name"]: tool for tool in capabilities["tools"]}
    found = check_data(data, census, tools)
    live = set(tools_in_scope(data, tools))
    rows = {tool for tool in data["rows"] if census["tools"][tool]["origin"] == "worker"}
    found += [f"the worker advertises W7 tool {t} with no parity row" for t in sorted(live - rows)]
    found += [f"row {t} is for a tool this worker does not advertise" for t in sorted(rows - live)]
    jobs = {t for t in live if tools[t]["effects"]["job"] == "starts"}
    scope = data["scope"]
    found += [
        f"{t} starts a job (effects.job) but is not in scope.job_tools"
        for t in sorted(jobs - set(scope["job_tools"]))
    ]
    found += [
        f"scope.job_tools {t} starts no job in this worker's catalog"
        for t in sorted(set(scope["job_tools"]) & live - jobs)
    ]
    return found


def totals(data: dict[str, Any]) -> dict[str, Counter[str]]:
    """Cells by status for each column."""
    counts: dict[str, Counter[str]] = {column: Counter() for column in COLUMN_IDS}
    for row in data["rows"].values():
        for column, cell in row.items():
            counts[column][cell["status"]] += 1
    return counts


def document_of(data: dict[str, Any], census: dict[str, Any]) -> str:
    """The generated document for the data."""
    return render_document(
        data,
        census,
        COLUMNS,
        {case: evidence.reach_of(case) for case in cited_cases(data)},
        {platform: drawing.platform_summary(data, platform) for platform in data["platforms"]},
        totals(data),
    )


def check_document(
    data: dict[str, Any], census: dict[str, Any], path: Path = DOCUMENT_PATH
) -> list[str]:
    """The stored document must equal the one generated from the data."""
    if not path.is_file():
        return [f"{DOCUMENT_RELATIVE} does not exist; run mcp_w7_matrix.py --update"]
    if path.read_text(encoding="utf-8") != document_of(data, census):
        return [f"{DOCUMENT_RELATIVE} is stale; run mcp_w7_matrix.py --update"]
    return []


def suggest(tool: str) -> list[str]:
    """The acceptance cases that name a tool, with the proofs of this matrix each can show."""
    marked = mcp_census.marked_cases()
    source = evidence.sources()
    names = [
        *marked,
        *sorted(name for name in source.functions[ACCEPTANCE_MODULE] if name.startswith("test_")),
    ]
    lines = []
    for name in dict.fromkeys(names):
        module, function = evidence.case_function(marked, name)
        reach = source.reach(module, function)
        if reach and tool in reach.strings:
            kinds = [c["id"] for c in COLUMNS if drawing.satisfies(reach, c)]
            lines.append(f"{evidence.ACCEPTANCE}::{name}  [{', '.join(kinds)}]  {reach.summary}")
    return lines


def main() -> int:
    """Check the matrix, regenerate it, or record a run."""
    if sys.argv[1:2] == ["record"]:
        import mcp_w7_matrix_record as recording

        return recording.main(sys.argv[2:])
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--update", action="store_true")
    parser.add_argument("--document", type=Path)
    parser.add_argument("--suggest")
    parser.add_argument("--executable", type=Path)
    arguments = parser.parse_args()
    if arguments.suggest:
        print("\n".join(suggest(arguments.suggest)) or "no case names that tool")
        return 0
    data = load_data()
    census = mcp_census.load_census()
    if arguments.update:
        update_rows(data, census)
        DATA_PATH.write_text(dump_data(data), encoding="utf-8")
        DOCUMENT_PATH.parent.mkdir(parents=True, exist_ok=True)
        DOCUMENT_PATH.write_text(document_of(data, census), encoding="utf-8")
    if arguments.document:
        arguments.document.write_text(document_of(data, census), encoding="utf-8")
    problems = check_data(data, census) + check_document(data, census)
    if arguments.executable:
        capabilities, _fx = mcp_census.fetch_catalog(arguments.executable)
        problems += check_live(data, census, capabilities)
    for problem in problems:
        print(f"w7 matrix: {problem}")
    if not problems:
        cells = sum(len(row) for row in data["rows"].values())
        print(f"w7 matrix: {len(data['rows'])} tools, {cells} cells, {len(data['runs'])} runs")
    return int(bool(problems))


if __name__ == "__main__":
    sys.exit(main())
