"""The rig parity matrix: what each rigging, animation and timing tool is proven.

`mcp_rig_matrix.json` holds one row for every worker tool in scope (the toolsets, prefixes and
names of its `scope`, read against the census) and one cell for every proof such a tool owes: save
and reopen, rendered pixels against an expectation made another way, stale revision and retry,
cancellation of its job, a refusal that leaves the scene whole, the world-change report and undo.
A cell is `proven` (and names the acceptance cases that show it), `not_proven` (a gap, with the
reason), `not_applicable` (with the reason) or `not_available` (undo: the detached worker keeps
no history, D-W6R-1). `doc/mcp_rig_parity.md` is generated from the data. It is the third matrix,
after `mcp_drawing_matrix.py` and `mcp_fx_matrix.py`, and shares the first one's evidence reader
(`mcp_drawing_matrix_evidence.py`), cell checks and platform runs.

    mcp_rig_matrix.py                       check the data and the document (no worker)
    mcp_rig_matrix.py --executable APP      also compare with the live catalog of APP
    mcp_rig_matrix.py --update              regenerate: add a row for every tool in scope, drop
                                            rows of removed tools, fill the cells the census, the
                                            revision table and the output schemas decide, rewrite
                                            the document; never changes a cell someone filled
    mcp_rig_matrix.py --suggest TOOL        list the cases that name TOOL and the proofs each
                                            can show
    mcp_rig_matrix.py --document PATH       write the document to PATH
    mcp_rig_matrix.py record --executable APP --reason WHY --proof P [--proof P ...]
                                            store a run: the identity APP reports and the
                                            `replay.py` proofs of the cited cases

The check fails when

- a tool in scope has no row, or a row is for a tool that is gone or out of scope: run `--update`;
- a tool of a W6 family (`mcp_rig_matrix_absence.FAMILIES`) is advertised without a row in this
  matrix or the drawing matrix, or a rig tool declares or describes undo;
- a cell is `proven` without a case, or names a case that does not exist, does not name the tool,
  never drives a worker, lacks the calls the proof needs (a save and reopen, a render or a read of
  pixels, a stale revision, a job cancel, a refusal) or is a schema-only case (DRW-22 F3);
- a cell that is not proven has no reason, undo is proven, a tool whose output schema carries
  `world_changes` has that cell marked not applicable, or a tool that runs as a job has its
  cancellation marked not applicable;
- a platform is labelled complete although a case it cites was not run and passed by its latest
  run in both client modes, or by a recorded journey of that run (the rig journey:
  `mcp_drawing_matrix_journeys.py`), so a subset run cannot be labelled complete;
- the generated document differs from the data.
"""

from __future__ import annotations

import argparse
import functools
import json
import sys
from collections import Counter
from pathlib import Path
from typing import Any

import mcp_census
import mcp_drawing_matrix as drawing
import mcp_rig_matrix_absence as absence
from mcp_rig_matrix_text import render_document

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / "ci-scripts"
DATA_PATH = SCRIPTS / "mcp_rig_matrix.json"
DOCUMENT_PATH = ROOT / "doc" / "mcp_rig_parity.md"
DOCUMENT_RELATIVE = "doc/mcp_rig_parity.md"
OUTPUT_SCHEMAS_PATH = ROOT / "toonz" / "sources" / "toonz" / "automation_output_schemas.json"
SCHEMA_VERSION = 1
MINIMUM_REASON = drawing.MINIMUM_REASON
STATUSES = drawing.STATUSES
UNPROVEN = drawing.UNPROVEN
GAP_REASON = drawing.GAP_REASON
RIG_DOMAIN = "Rigging"
COLUMNS: tuple[dict[str, Any], ...] = (
    {
        "id": "reopen",
        "title": "Reopen",
        "proof": "an edit saved to a package and reopened, compared with a native read",
        "needs": [["scene.open"], ["scene.save_copy", "scene.save"]],
    },
    {
        "id": "pixels",
        "title": "Pixels",
        "proof": "rendered or read pixels compared with an expectation made another way",
        "needs": [["render.preview", "render.submit", "raster.read_pixels", "raster.export_png"]],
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
        "proof": "a running job is cancelled and leaves the document as it was",
        "needs": [["job.cancel"]],
    },
    {
        "id": "partial_failure",
        "title": "Whole on refusal",
        "proof": "a refused call or batch leaves the scene and its revision unchanged",
        "needs": [],
        "refusal": True,
    },
    {
        "id": "world_changes",
        "title": "World-change report",
        "proof": "the result reports the stage placement the edit moved, and it matches a render",
        "needs": [["world_changes", "world_placement_preserved"]],
    },
    {
        "id": "undo",
        "title": "Undo",
        "proof": "undo is not offered: the detached worker keeps no history (D-W6R-1)",
        "needs": [],
    },
)
COLUMN_IDS = tuple(column["id"] for column in COLUMNS)
UNDO_REASON = (
    "undo is not available in the detached worker: it keeps no history, the tool's effect row "
    "says undo none and its description offers none (D-W6R-1)"
)
READ_REASON = drawing.READ_REASON
SYNC_REASON = drawing.SYNC_REASON
NO_REPORT_REASON = (
    "the result carries no world_changes report: the tool's output schema has none, so it names "
    "no stage placement that it moves"
)


def load_data(path: Path = DATA_PATH) -> dict[str, Any]:
    """Read the matrix data."""
    return json.loads(path.read_text(encoding="utf-8"))


def dump_data(data: dict[str, Any]) -> str:
    """Serialize the data with a stable layout."""
    return json.dumps(data, indent=1, ensure_ascii=False) + "\n"


@functools.cache
def output_schemas() -> dict[str, Any]:
    """The success shape of every tool, read once from the worker's schema file."""
    return json.loads(OUTPUT_SCHEMAS_PATH.read_text(encoding="utf-8"))


def reports_world_changes(tool: str, live: dict[str, dict[str, Any]] | None = None) -> bool:
    """Whether the tool's output schema has a world-change report.

    Args:
        tool: The tool's name.
        live: The worker's descriptors, which carry each `outputSchema`; the schema file of the
            repository stands in when no worker is at hand (the replay fixtures lack it).
    """
    schema = live.get(tool, {}).get("outputSchema", {}) if live else output_schemas().get(tool, {})
    text = json.dumps(schema)
    return "world_changes" in text or "world_placement_preserved" in text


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


def rig_outcome_tools(census: dict[str, Any]) -> set[str]:
    """Every tool the census lists under an exposed outcome of the Rigging domain."""
    return {
        tool
        for outcome in census["outcomes"]
        if outcome["domain"] == RIG_DOMAIN and outcome["classification"] == "exposed"
        for tool in outcome["tools"]
    }


def seed_cell(
    column: str, tool: str, entry: dict[str, Any], scope: dict[str, Any]
) -> dict[str, Any]:
    """The cell the census, the scope, the output schemas and the revision table decide."""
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
    if column == "world_changes" and not reports_world_changes(tool):
        return {"status": "not_applicable", "reason": NO_REPORT_REASON}
    stale = drawing.stale_case(tool)
    if column == "stale_revision" and stale:
        return {"status": "proven", "cases": [stale]}
    return {"status": "not_proven", "reason": GAP_REASON}


def _neutral_reason(scope: dict[str, Any], column: str, tool: str) -> str | None:
    """The reason a proof does not apply to a tool, by the longest matching scope entry."""
    entries = scope["neutral"].get(column, {})
    matches = [key for key in entries if tool.startswith(key)]
    return entries[max(matches, key=len)] if matches else None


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
    where: str,
    tool: str,
    name: str,
    cell: dict[str, Any],
    data: dict[str, Any],
    live: dict[str, dict[str, Any]] | None,
) -> list[str]:
    """What a cell claims that the catalog, the output schemas or the job list contradict."""
    found = []
    status, scope = cell.get("status"), data["scope"]
    if name == "undo" and status == "proven":
        found.append(f"{where}: undo is never proven; the detached worker has none (D-W6R-1)")
    if name == "world_changes" and status == "not_applicable" and reports_world_changes(tool, live):
        found.append(f"{where}: the tool's output schema carries world_changes, so prove it")
    if name == "cancellation" and status == "not_applicable" and tool in scope["job_tools"]:
        found.append(f"{where}: the tool runs as a job, so its cancellation is owed")
    return found


def check_rows(
    data: dict[str, Any], census: dict[str, Any], live: dict[str, dict[str, Any]] | None = None
) -> list[str]:
    """Every way the rows miss a tool in scope, or claim more than their cases show."""
    wanted = set(tools_in_scope(data, census["tools"]))
    found = [
        f"rig tool {tool} has no parity row: run mcp_rig_matrix.py --update, then fill its "
        "cells or leave them as gaps"
        for tool in sorted(wanted - set(data["rows"]))
    ]
    found += [
        f"row {tool} is for a tool that is gone or out of scope: run mcp_rig_matrix.py --update"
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
            found += _tool_cell_problems(where, tool, name, cell, data, live)
            if name == "undo":
                continue
            for case_id in cell.get("cases", []):
                found += drawing.case_problems(where, case_id, tool, columns[name])
    return found


def check_scope(data: dict[str, Any], census: dict[str, Any]) -> list[str]:
    """Scope data must be whole: reasons given, planned tools not yet real, outcomes covered."""
    scope = data["scope"]
    in_scope = set(tools_in_scope(data, census["tools"]))
    found = []
    for tool in sorted(rig_outcome_tools(census) - in_scope):
        if not is_outside(scope, tool):
            found.append(
                f"{tool} is listed under an exposed Rigging outcome of the census but is neither "
                "in the matrix scope nor under scope.outside: add it to the scope, or say why it "
                "is outside"
            )
    for tool, reason in sorted(scope["planned"].items()):
        if tool in census["tools"]:
            found.append(f"scope.planned {tool} is advertised now: move it to scope.names")
        if len(reason.strip()) < MINIMUM_REASON:
            found.append(f"scope.planned {tool}: the reason is missing")
    found += [
        f"scope.names {tool} is not in the census and not under scope.planned"
        for tool in sorted(set(scope["names"]) - set(census["tools"]))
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
    found += check_scope(data, census) + check_rows(data, census, tools)
    found += drawing.check_platforms(data, census)
    scope = set(tools_in_scope(data, tools if tools is not None else census["tools"]))
    found += absence.check_capabilities(data, census, tools, drawing.reach_of, scope)
    return found


def check_live(
    data: dict[str, Any], census: dict[str, Any], capabilities: dict[str, Any]
) -> list[str]:
    """Compare the matrix with the catalog of a running worker, descriptions and jobs included."""
    tools = {tool["name"]: tool for tool in capabilities["tools"]}
    found = check_data(data, census, tools)
    live = set(tools_in_scope(data, tools))
    rows = {tool for tool in data["rows"] if census["tools"][tool]["origin"] == "worker"}
    found += [f"the worker advertises rig tool {t} with no parity row" for t in sorted(live - rows)]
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
        {case: drawing.reach_of(case) for case in cited_cases(data)},
        {platform: drawing.platform_summary(data, platform) for platform in data["platforms"]},
        totals(data),
    )


def check_document(
    data: dict[str, Any], census: dict[str, Any], path: Path = DOCUMENT_PATH
) -> list[str]:
    """The stored document must equal the one generated from the data."""
    if not path.is_file():
        return [f"{DOCUMENT_RELATIVE} does not exist; run mcp_rig_matrix.py --update"]
    if path.read_text(encoding="utf-8") != document_of(data, census):
        return [f"{DOCUMENT_RELATIVE} is stale; run mcp_rig_matrix.py --update"]
    return []


def suggest(tool: str) -> list[str]:
    """The acceptance cases that name a tool, with the proofs of this matrix each can show."""
    return drawing.suggest(tool, COLUMNS)


def main() -> int:
    """Check the matrix, regenerate it, or record a run."""
    if sys.argv[1:2] == ["record"]:
        import mcp_rig_matrix_record as recording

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
        print(f"rig matrix: {problem}")
    if not problems:
        cells = sum(len(row) for row in data["rows"].values())
        print(f"rig matrix: {len(data['rows'])} tools, {cells} cells, {len(data['runs'])} runs")
    return int(bool(problems))


if __name__ == "__main__":
    sys.exit(main())
