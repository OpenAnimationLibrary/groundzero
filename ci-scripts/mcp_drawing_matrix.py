"""The drawing parity matrix: what each drawing, palette, raster and conversion tool is proven.

`mcp_drawing_matrix.json` holds one row for every worker tool in scope (the prefixes and names of
its `scope`, read against the census) and one cell for every proof a drawing tool owes: save and
reopen in PLI, TLV and PNG, rendered pixels, stale revision and retry, cancellation, a refusal that
leaves the drawing whole, and undo. A cell is `proven` (and names the acceptance cases that show
it), `not_proven` (a gap, with the reason), `not_applicable` (with the reason) or `not_available`
(undo, until live drawing undo exists). `doc/mcp_drawing_parity.md` is generated from the data.

    mcp_drawing_matrix.py                       check the data and the document (no worker)
    mcp_drawing_matrix.py --executable APP      also compare with the live catalog of APP
    mcp_drawing_matrix.py --update              regenerate: add a row for every tool in scope,
                                                drop rows of removed tools, fill the cells the
                                                census and the revision table decide, rewrite the
                                                document; never changes a cell someone filled
    mcp_drawing_matrix.py --suggest TOOL        list the cases that name TOOL
    mcp_drawing_matrix.py --document PATH       write the document to PATH
    mcp_drawing_matrix.py record --executable APP --reason WHY --proof P [--proof P ...]
                                                [--journey live=REPORT.json]
                                                store a run: the identity APP reports, the
                                                `replay.py` proofs of the cited cases and the
                                                report of the live-editor journey that ran the
                                                native cases no proof lists

The check fails when

- a tool in scope has no row, or a row is for a tool that is gone or out of scope: run `--update`;
- a cell is `proven` without a case, or names a case that does not exist, does not name the tool,
  never drives a worker, lacks the calls the proof needs (a save and reopen, a render or a read of
  pixels, a stale revision, a job cancel, a refusal) or is a schema-only case (DRW-22 F3);
- a cell that is not proven has no reason, or undo is claimed by a tool;
- a platform is labelled complete although a case it cites was not run and passed by its latest
  run in both client modes, or by a recorded journey of that run (the live editor's native cases
  and the rig journey: `mcp_drawing_matrix_journeys.py`), so a subset run cannot be labelled
  complete;
- a capability recorded as absent (style erasure offered as reversible, live drawing undo) is
  advertised by a tool in scope, or one recorded as proven names no case that shows it;
- the generated document differs from the data.
"""

from __future__ import annotations

import argparse
import functools
import json
import re
import sys
from collections import Counter
from pathlib import Path
from typing import Any

import mcp_census
import mcp_drawing_matrix_absence as absence
import mcp_drawing_matrix_journeys as journeys
from mcp_drawing_matrix_evidence import (
    ACCEPTANCE,
    JOURNEYS,
    MATRIX_CASE,
    Reach,
    Sources,
    case_function,
    journey_reach,
    matrix_reach,
    revision_groups,
)
from mcp_drawing_matrix_text import render_document
from mcp_live_drawing_oracle import DRAWING_TOOLS as LIVE_DRAWING_TOOLS
from mcp_revision_cases import STALE_KINDS

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / "ci-scripts"
DATA_PATH = SCRIPTS / "mcp_drawing_matrix.json"
DOCUMENT_PATH = ROOT / "doc" / "mcp_drawing_parity.md"
DOCUMENT_RELATIVE = "doc/mcp_drawing_parity.md"
CENSUS_PATH = SCRIPTS / "mcp_census.json"
REVISION_MATRIX_PATH = SCRIPTS / "mcp_revision_matrix.json"
SCHEMA_VERSION = 1
MINIMUM_REASON = 12
STATUSES = ("proven", "not_proven", "not_applicable", "not_available")
UNPROVEN = ("not_proven", "not_applicable", "not_available")
GAP_REASON = "no case in the suite shows this yet"
# Modules whose cases compare schemas, declarations or generated text, never drawing behaviour. A
# cell that cites one of their cases proves nothing about a drawing (DRW-22 F3).
SCHEMA_ONLY_MODULES = frozenset(
    {
        "mcp_census_cases",
        "mcp_declaration_cases",
        "mcp_error_text_cases",
        "mcp_output_cases",
        "mcp_protocol_cases",
        "mcp_schema_keys",
        "mcp_schema_required",
    }
)
DOMAINS = ("Vector drawing", "Raster artwork and palettes")
FORMAT_COLUMNS = {"reopen_pli": "pli", "reopen_tlv": "tlv", "reopen_png": "png"}
FORMATS = tuple(FORMAT_COLUMNS.values())
COLUMNS: tuple[dict[str, Any], ...] = (
    {
        "id": "reopen_pli",
        "title": "Reopen PLI",
        "proof": "a vector drawing saved to a package and reopened, compared with the reader",
        "needs": [["scene.open"], ["scene.save_copy", "scene.save"], ["vector"]],
    },
    {
        "id": "reopen_tlv",
        "title": "Reopen TLV",
        "proof": "a Toonz raster drawing saved to a package and reopened, compared exactly",
        "needs": [["scene.open"], ["scene.save_copy", "scene.save"], ["toonzRaster"]],
    },
    {
        "id": "reopen_png",
        "title": "Reopen PNG",
        "proof": "an RGBA drawing saved to a package and reopened, compared exactly",
        "needs": [["scene.open"], ["scene.save_copy", "scene.save"], ["rgba8"]],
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
        "proof": "a refused call or batch leaves the drawing and its revision unchanged",
        "needs": [],
        "refusal": True,
    },
    {
        "id": "undo",
        "title": "Undo",
        "proof": "an editor undo restores the drawing: the live variant's undo and redo",
        "needs": [],
    },
)
COLUMN_IDS = tuple(column["id"] for column in COLUMNS)
UNDO_REASON = (
    "undo needs a live variant, which this tool has not: a detached drawing keeps no history and "
    "the tool's result says undo_available false"
)
# The live journey's native drawing cases (contract w5-live-drawing): an undo cell of a tool with
# a qualified live variant names its case here as LIVE_CASES::<function>.
LIVE_CASES = journeys.LIVE_DRAWING_SOURCE
LIVE_UNDO_CASE = re.compile(r"^\w+ (\w+)\(Session&", re.MULTILINE)
READ_REASON = "a read changes nothing, so there is nothing to reopen, retry, cancel or undo"
SYNC_REASON = "one synchronous call applied whole or refused; no job exists to cancel"


def load_data(path: Path = DATA_PATH) -> dict[str, Any]:
    """Read the matrix data."""
    return json.loads(path.read_text(encoding="utf-8"))


def dump_data(data: dict[str, Any]) -> str:
    """Serialize the data with a stable layout."""
    return json.dumps(data, indent=1, ensure_ascii=False) + "\n"


def tools_in_scope(data: dict[str, Any], names: dict[str, Any]) -> list[str]:
    """The tools named by the scope: by prefix or name, less those declared outside."""
    scope = data["scope"]
    outside = scope["outside"]

    def kept(tool: str) -> bool:
        if tool in outside or any(
            tool.startswith(prefix) for prefix in outside if prefix[-1] == "."
        ):
            return False
        return tool in scope["names"] or tool.startswith(tuple(scope["prefixes"]))

    return sorted(tool for tool in names if kept(tool))


def domain_tools(census: dict[str, Any]) -> set[str]:
    """Every tool the census lists under an outcome of a drawing domain."""
    return {
        tool
        for outcome in census["outcomes"]
        if outcome["domain"] in DOMAINS
        for tool in outcome["tools"]
    }


@functools.cache
def sources(scripts: Path = SCRIPTS) -> Sources:
    """The parsed case sources, read once."""
    return Sources(scripts)


@functools.cache
def revision_table() -> dict[str, Any]:
    """The revision table, read once."""
    return json.loads(REVISION_MATRIX_PATH.read_text(encoding="utf-8"))


def reach_of(case_id: str) -> Reach | None:
    """What a cited case can show, or none when no such acceptance case or journey step exists."""
    path, _, name = case_id.partition("::")
    if path in JOURNEYS:
        reach = sources().reach(JOURNEYS[path], name)
        return None if reach is None else journey_reach(reach)
    if path != ACCEPTANCE or not name.startswith("test_"):
        return None
    matched = MATRIX_CASE.match(name)
    if matched:
        groups = revision_groups(revision_table(), STALE_KINDS)
        group = matched.group(1)
        return matrix_reach(group, groups[group]) if group in groups else None
    module, function = case_function(mcp_census.marked_cases(), name)
    return sources().reach(module, function)


def formats_of(data: dict[str, Any], tool: str) -> list[str]:
    """The drawing formats (pli, tlv, png) a tool acts on: the longest matching scope entry."""
    formats = data["scope"]["formats"]
    matches = [key for key in formats if tool.startswith(key)]
    return formats[max(matches, key=len)] if matches else list(FORMATS)


def _seed_cell(column: str, tool: str, entry: dict[str, Any], formats: list[str]) -> dict[str, Any]:
    """The cell the census, the scope and the revision table decide for a tool and a proof."""
    writes = entry["writes"]
    if column in FORMAT_COLUMNS and FORMAT_COLUMNS[column] not in formats and writes:
        label = FORMAT_COLUMNS[column].upper()
        return {"status": "not_applicable", "reason": f"this tool does not act on {label} drawings"}
    if column == "undo":
        reason = UNDO_REASON if writes else READ_REASON
        return {"status": "not_available" if writes else "not_applicable", "reason": reason}
    if not writes:
        return {"status": "not_applicable", "reason": READ_REASON}
    if column == "cancellation" and not tool.endswith(".submit"):
        return {"status": "not_applicable", "reason": SYNC_REASON}
    stale = stale_case(tool)
    if column == "stale_revision" and stale:
        return {"status": "proven", "cases": [stale]}
    return {"status": "not_proven", "reason": GAP_REASON}


def stale_case(tool: str) -> str | None:
    """The revision-table case that sends a stale revision to this tool, if its entry does."""
    for group, tools in revision_groups(revision_table(), STALE_KINDS).items():
        if tool in tools:
            return f"{ACCEPTANCE}::test_revision_matrix_{group}"
    return None


def update_rows(data: dict[str, Any], census: dict[str, Any]) -> None:
    """Add a row for every tool in scope and drop rows of tools that left it."""
    rows: dict[str, Any] = {}
    for tool in tools_in_scope(data, census["tools"]):
        old = data["rows"].get(tool, {})
        entry, formats = census["tools"][tool], formats_of(data, tool)
        rows[tool] = {
            column: old[column]
            if column in old and not is_seed_gap(old[column])
            else _seed_cell(column, tool, entry, formats)
            for column in COLUMN_IDS
        }
    data["rows"] = rows


def is_seed_gap(cell: dict[str, Any]) -> bool:
    """A cell nobody filled: the gap `--update` itself wrote, which it may decide again."""
    return cell["status"] == "not_proven" and cell.get("reason") == GAP_REASON


def cell_shape(where: str, cell: dict[str, Any], column: str) -> list[str]:
    status = cell.get("status")
    if status not in STATUSES:
        return [f"{where}: status {status!r} is not one of {list(STATUSES)}"]
    found = []
    if status == "proven" and not cell.get("cases"):
        found.append(f"{where}: proven without a case; name the case that shows it")
    if status in UNPROVEN and len(cell.get("reason", "").strip()) < MINIMUM_REASON:
        found.append(f"{where}: a {status} cell needs its reason")
    if status in UNPROVEN and cell.get("cases"):
        found.append(f"{where}: a {status} cell must not name cases")
    if status == "not_available" and column != "undo":
        found.append(f"{where}: only undo can be not_available")
    return found


def _live_undo_problems(where: str, tool: str, cell: dict[str, Any]) -> list[str]:
    """An undo cell is proven only for a qualified live variant, by the live journey's cases."""
    if cell.get("status") != "proven":
        return []
    if f"live.{tool}" not in LIVE_DRAWING_TOOLS:
        return [f"{where}: undo is proven only by a qualified live variant, and {tool} has none"]
    defined = set(LIVE_UNDO_CASE.findall((ROOT / LIVE_CASES).read_text(encoding="utf-8")))
    found = []
    for case_id in cell.get("cases", []):
        file, _, function = case_id.partition("::")
        if file != LIVE_CASES or function not in defined:
            found.append(f"{where}: {case_id} is not a case of {LIVE_CASES}")
    return found


def case_problems(where: str, case_id: str, tool: str, column: dict[str, Any]) -> list[str]:
    reach = reach_of(case_id)
    if reach is None:
        return [f"{where}: {case_id} is not an acceptance case of {ACCEPTANCE}"]
    found = []
    if reach.module in SCHEMA_ONLY_MODULES:
        found.append(f"{where}: {case_id} only checks schemas or declarations (DRW-22 F3)")
    if not reach.drives_a_worker:
        found.append(f"{where}: {case_id} never calls a worker, so it cannot show native behaviour")
    if tool not in reach.strings:
        found.append(f"{where}: {case_id} does not name {tool}")
    for group in column["needs"]:
        if not set(group) & reach.strings:
            found.append(
                f"{where}: {case_id} never uses {' or '.join(group)}, which this proof needs"
            )
    if column.get("refusal") and not reach.refuses:
        found.append(f"{where}: {case_id} checks no refusal, which this proof needs")
    return found


def check_rows(data: dict[str, Any], census: dict[str, Any]) -> list[str]:
    """Every way the rows miss a tool in scope, or claim more than their cases show."""
    wanted = set(tools_in_scope(data, census["tools"]))
    found = [
        f"drawing tool {tool} has no parity row: run mcp_drawing_matrix.py --update, then fill "
        "its cells or leave them as gaps"
        for tool in sorted(wanted - set(data["rows"]))
    ]
    found += [
        f"row {tool} is for a tool that is gone or out of scope: run mcp_drawing_matrix.py --update"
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
            found += cell_shape(where, cell, name)
            if name == "undo":
                found += _live_undo_problems(where, tool, cell)
                continue
            for case_id in cell.get("cases", []):
                found += case_problems(where, case_id, tool, columns[name])
    return found


def check_scope(data: dict[str, Any], census: dict[str, Any]) -> list[str]:
    """A tool the census files under a drawing outcome must be in scope or declared outside."""
    scope = set(tools_in_scope(data, census["tools"]))
    outside = data["scope"]["outside"]
    found = []
    for tool in sorted(domain_tools(census) - scope):
        if tool not in outside and not any(tool.startswith(p) for p in outside if p[-1] == "."):
            found.append(
                f"{tool} is listed under a drawing outcome of the census but is neither in the "
                "matrix scope nor under scope.outside: add its prefix to scope.prefixes, or say "
                "why it is outside"
            )
    found += [
        f"scope.outside {key}: the reason is missing"
        for key, reason in sorted(outside.items())
        if len(reason.strip()) < MINIMUM_REASON
    ]
    return found


def cited_cases(data: dict[str, Any]) -> list[str]:
    """Every case any cell or capability names, once, in order."""
    cases: dict[str, None] = {}
    for row in data["rows"].values():
        for cell in row.values():
            cases.update(dict.fromkeys(cell.get("cases", [])))
    for entry in data["capabilities"].values():
        for names in entry.get("cases", {}).values():
            cases.update(dict.fromkeys(names))
    return list(cases)


def case_test(case_id: str) -> str:
    """The test method name of a cited case."""
    return case_id.partition("::")[2]


def verified_cases(data: dict[str, Any], platform: str) -> set[str]:
    """The cited cases the platform's latest run passed in both client modes."""
    latest = data["platforms"][platform].get("latest_run")
    if latest is None:
        return set()
    run = data["runs"][latest]
    clients = run["clients"]
    passed = {name: set(entry["passed"]) for name, entry in clients.items()}
    skipped = {name: set(entry["skipped"]) for name, entry in clients.items()}
    verified = set()
    for case_id in cited_cases(data):
        name = case_test(case_id)
        worker_ok = name in passed.get("worker", set())
        sdk_ok = name in passed.get("sdk", set()) or name in skipped.get("sdk", set())
        if (worker_ok and sdk_ok) or journeys.carries(run, case_id):
            verified.add(case_id)
    return verified


def failed_cases(data: dict[str, Any], platform: str) -> list[str]:
    """The cited cases the platform's latest run saw fail, in either client mode."""
    latest = data["platforms"][platform].get("latest_run")
    if latest is None:
        return []
    run = data["runs"][latest]
    failed = {name for entry in run["clients"].values() for name in entry["failed"]}
    return [
        case
        for case in cited_cases(data)
        if case_test(case) in failed or journeys.failed(run, case)
    ]


def platform_summary(data: dict[str, Any], platform: str) -> dict[str, Any]:
    """Cases cited, cases the latest run verified, those it saw fail, and whether all passed."""
    cited = cited_cases(data)
    verified = verified_cases(data, platform) & set(cited)
    complete = bool(cited) and len(verified) == len(cited)
    return {
        "cited": len(cited),
        "verified": len(verified),
        "complete": complete,
        "failed": failed_cases(data, platform),
    }


def check_platforms(data: dict[str, Any], census: dict[str, Any]) -> list[str]:
    """Platforms come from the census; a label of complete must be earned by the latest run."""
    found = []
    named = [*census["platforms"]["qualified"], *census["platforms"]["not_recorded"]]
    if sorted(data["platforms"]) != sorted(named):
        found.append(
            f"platforms {sorted(data['platforms'])} differ from the census's {sorted(named)}"
        )
    for platform, entry in data["platforms"].items():
        latest = entry.get("latest_run")
        if latest is not None and latest not in data["runs"]:
            found.append(f"platform {platform}: latest_run {latest!r} is not recorded")
            continue
        stated = entry.get("complete")
        if stated is not None and stated != platform_summary(data, platform)["complete"]:
            summary = platform_summary(data, platform)
            found.append(
                f"platform {platform}: labelled complete={stated}, but its latest run verified "
                f"{summary['verified']} of {summary['cited']} cited cases in both client modes; "
                "a subset run cannot be labelled complete"
            )
    for name, run in data["runs"].items():
        found += _run_problems(name, run, data)
    return found


def _run_problems(name: str, run: dict[str, Any], data: dict[str, Any]) -> list[str]:
    found = []
    if run["platform"] not in data["platforms"]:
        found.append(f"run {name}: unknown platform {run['platform']}")
    if len(run.get("reason", "").strip()) < MINIMUM_REASON:
        found.append(f"run {name}: the reason is missing or too short")
    for field in absence.IDENTITY_FIELDS:
        if not run.get("identity", {}).get(field):
            found.append(f"run {name}: no {field} identity from runtime.inspect")
    if set(run.get("clients", {})) != {"worker", "sdk"}:
        found.append(f"run {name}: needs the proofs of both client modes (worker and sdk)")
    return found + journeys.problems(name, run)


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
    found += check_scope(data, census) + check_rows(data, census) + check_platforms(data, census)
    found += absence.check_capabilities(data, census, tools, reach_of)
    return found


def check_live(
    data: dict[str, Any], census: dict[str, Any], capabilities: dict[str, Any]
) -> list[str]:
    """Compare the matrix with the catalog of a running worker, descriptions included."""
    tools = {tool["name"]: tool for tool in capabilities["tools"]}
    found = check_data(data, census, tools)
    live = set(tools_in_scope(data, tools))
    rows = {tool for tool in data["rows"] if census["tools"][tool]["origin"] == "worker"}
    found += [
        f"the worker advertises drawing tool {t} with no parity row" for t in sorted(live - rows)
    ]
    found += [f"row {t} is for a tool this worker does not advertise" for t in sorted(rows - live)]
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
        {case: reach_of(case) for case in cited_cases(data)},
        {platform: platform_summary(data, platform) for platform in data["platforms"]},
        totals(data),
    )


def check_document(
    data: dict[str, Any], census: dict[str, Any], path: Path = DOCUMENT_PATH
) -> list[str]:
    """The stored document must equal the one generated from the data."""
    if not path.is_file():
        return [f"{DOCUMENT_RELATIVE} does not exist; run mcp_drawing_matrix.py --update"]
    if path.read_text(encoding="utf-8") != document_of(data, census):
        return [f"{DOCUMENT_RELATIVE} is stale; run mcp_drawing_matrix.py --update"]
    return []


def suggest(tool: str, columns: tuple[dict[str, Any], ...] = COLUMNS) -> list[str]:
    """The acceptance cases that name a tool, with what each one reaches and which proofs of
    `columns` it can show."""
    marked = mcp_census.marked_cases()
    names = [
        *marked,
        *sorted(n for n in sources().functions[ACCEPTANCE_MODULE] if n.startswith("test_")),
    ]
    lines = []
    for name in dict.fromkeys(names):
        module, function = case_function(marked, name)
        reach = sources().reach(module, function)
        if reach and tool in reach.strings:
            kinds = [c["id"] for c in columns if satisfies(reach, c)]
            lines.append(f"{ACCEPTANCE}::{name}  [{', '.join(kinds)}]  {reach.summary}")
    return lines


ACCEPTANCE_MODULE = "mcp_acceptance"


def satisfies(reach: Reach, column: dict[str, Any]) -> bool:
    if column["id"] == "undo" or not reach.drives_a_worker:
        return False
    if column.get("refusal") and not reach.refuses:
        return False
    return all(set(group) & reach.strings for group in column["needs"])


def main() -> int:
    """Check the matrix, regenerate it, or record a run."""
    if sys.argv[1:2] == ["record"]:
        import mcp_drawing_matrix_record as recording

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
        print(f"drawing matrix: {problem}")
    if not problems:
        cells = sum(len(row) for row in data["rows"].values())
        print(f"drawing matrix: {len(data['rows'])} tools, {cells} cells, {len(data['runs'])} runs")
    return int(bool(problems))


if __name__ == "__main__":
    sys.exit(main())
