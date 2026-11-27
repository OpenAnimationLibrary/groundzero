"""The release capability matrix: what the installed build is shown to do, with its denominators.

Every released tool and domain capability (census outcome) and every release journey has a state
for each platform: passed, failed, unavailable or unverified. The rows are not stored. They are
derived on every load from the capability census, the journey registry
(`mcp_release_journeys.json`), the parity matrices and the sources of the acceptance cases; the
only stored data is the recorded runs of the installed archive in `mcp_release_matrix.json`, and a
state other than unverified exists only because a recorded run says so. `doc/mcp_release_matrix.md`
is generated from all of it, with the number of tools, outcomes and journeys in each state per
domain and platform.

    mcp_release_matrix.py                    check the data, the registry and the document (no
                                             worker)
    mcp_release_matrix.py --executable APP   also compare each platform's latest run with the build
                                             of APP, the installed application
    mcp_release_matrix.py --update           rewrite the document
    mcp_release_matrix.py --document PATH    write the document to PATH
    mcp_release_matrix.py --cases            list the acceptance cases the installed archive must
                                             run to decide the matrix (the close runs them)
    mcp_release_matrix.py record --run RUN.json --reason WHY [--live REPORT.json]
                                             store the run `mcp_release_journeys.py` wrote

The check fails when

- the data names a platform the census does not, a platform's latest run is not recorded, or a
  run lacks its reason, its build identity, either client mode or a result list;
- a run's build digest differs from the digest its own identity reports, or (with `--executable`)
  from the digest of the application it is compared with: a pass of another build is no pass;
- the journey registry names a script, step, case or fault case that does not exist, a case that
  needs a test option the installed build refuses, or an applicability the census contradicts;
- the stored document differs from the one generated now.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
from collections import Counter
from pathlib import Path
from typing import Any

import mcp_census
import mcp_drawing_matrix as drawing
import mcp_drawing_matrix_absence as absence
import mcp_drawing_matrix_journeys as parity_journeys
import mcp_fx_matrix as fx
import mcp_release_journey_registry as registry_module
import mcp_release_matrix_rows as rows
import mcp_release_states as states
import mcp_rig_matrix as rig
import mcp_w7_matrix as w7
from mcp_release_matrix_text import render_document

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / "ci-scripts"
DATA_PATH = SCRIPTS / "mcp_release_matrix.json"
DOCUMENT_PATH = ROOT / "doc" / "mcp_release_matrix.md"
DOCUMENT_RELATIVE = "doc/mcp_release_matrix.md"
SCHEMA_VERSION = 1
MINIMUM_REASON = 20
DIGEST_LENGTH = 64
RUN_FIELDS = ("platform", "recorded", "reason", "build", "identity", "cases")
BUILD_FIELDS = ("digest", "version", "archive", "archive_sha256", "executable_sha256")
PARITY = (
    ("Drawing", drawing, "doc/mcp_drawing_parity.md"),
    ("Rig", rig, "doc/mcp_rig_parity.md"),
    ("W7 production", w7, "doc/mcp_w7_parity.md"),
)


def load_data(path: Path = DATA_PATH) -> dict[str, Any]:
    """Read the recorded runs."""
    return json.loads(path.read_text(encoding="utf-8"))


def dump_data(data: dict[str, Any]) -> str:
    """Serialize the recorded runs with a stable layout."""
    return json.dumps(data, indent=1, ensure_ascii=False) + "\n"


def required_cases(census: dict[str, Any], registry: dict[str, Any]) -> list[str]:
    """The acceptance case ids the installed archive must run: every deciding case and carrier."""
    coverage = mcp_census.tool_coverage(census["tools"])
    found: dict[str, None] = {}
    for tool, entry in census["tools"].items():
        case, _reason = rows.deciding_case(tool, entry, coverage)
        if case:
            found[case] = None
    found.update(dict.fromkeys(registry_module.carrier_cases(registry)))
    return sorted(found)


def _digest_of(run: dict[str, Any] | None) -> str:
    return "" if run is None else run["build"]["digest"]


def same_build(run: dict[str, Any] | None, digest: str, release: dict[str, Any] | None) -> str:
    """Whether a parity matrix's run was made on the build the release run covers."""
    if run is None:
        return "no run"
    if release is None:
        return "no release run to compare"
    return "yes" if digest == _digest_of(release) else "no"


def _parity_platform(
    pdata: dict[str, Any], platform: str, release: dict[str, Any] | None
) -> dict[str, str]:
    latest = pdata["platforms"][platform].get("latest_run")
    run = None if latest is None else pdata["runs"][latest]
    summary = drawing.platform_summary(pdata, platform)
    digest = parity_journeys.identity_digest(run) if run else ""
    return {
        "run": latest or "",
        "digest": digest,
        "summary": f"{summary['verified']} of {summary['cited']} cited cases",
        "same_build": same_build(run, digest, release),
    }


def parity_rows(data: dict[str, Any]) -> list[dict[str, Any]]:
    """The cells and latest run of the drawing, rig, W7 and FX matrices, per platform."""
    found = []
    for name, module, document in PARITY:
        pdata = module.load_data()
        cells: Counter[str] = Counter()
        for column in module.totals(pdata).values():
            cells.update(column)
        platforms = {
            platform: _parity_platform(pdata, platform, rows.run_of(data, platform))
            for platform in data["platforms"]
        }
        found.append(
            {
                "name": name,
                "doc": document,
                "rows": f"{len(pdata['rows'])} tool rows",
                "cells": cells,
                "platforms": platforms,
            }
        )
    found.append(_fx_parity(data))
    return found


def _fx_parity(data: dict[str, Any]) -> dict[str, Any]:
    fdata = fx.load_data()
    types = fx.admitted_types()
    cells: Counter[str] = Counter()
    platforms = {}
    for platform in data["platforms"]:
        summary = fx.platform_summary(fdata, platform, types)
        cells.update(summary["counts"])
        latest = fdata["platforms"][platform].get("latest_run")
        run = None if latest is None else fdata["runs"][latest]
        digest = parity_journeys.identity_digest(run) if run else ""
        platforms[platform] = {
            "run": latest or "",
            "digest": digest,
            "summary": f"{summary['counts']['passed']} of {summary['total']} cells passed",
            "same_build": same_build(run, digest, rows.run_of(data, platform)),
        }
    return {
        "name": "FX render",
        "doc": "doc/mcp_fx_render_matrix.md",
        "rows": f"{len(types)} admitted types, {len(fdata['formats'])} formats, "
        f"{len(fdata['platforms'])} platforms",
        "cells": cells,
        "platforms": platforms,
    }


def platform_facts(data: dict[str, Any], labels: dict[str, str]) -> dict[str, dict[str, Any]]:
    """The identity of each platform's latest run, for the document."""
    facts = {}
    for platform in data["platforms"]:
        run = rows.run_of(data, platform)
        build = run["build"] if run else {}
        facts[platform] = {
            "label": labels[platform],
            "run": data["platforms"][platform].get("latest_run") or "",
            "digest": build.get("digest", ""),
            "version": build.get("version", ""),
            "archive": build.get("archive", ""),
            "recorded": run["recorded"] if run else "",
            "reason": run["reason"] if run else "",
            "identity": run["identity"] if run else {},
            "source_commit": build.get("source_commit", "unknown") if run else "",
        }
    return facts


def build_model(
    data: dict[str, Any], census: dict[str, Any], registry: dict[str, Any]
) -> dict[str, Any]:
    """Derive every row of the matrix."""
    coverage = mcp_census.tool_coverage(census["tools"])
    tools = rows.tool_rows(data, census, coverage)
    outcomes = rows.outcome_rows(data, census, tools)
    journeys = rows.journey_rows(data, registry)
    labels = rows.platform_labels(data, tools, outcomes, journeys)
    return {
        "platforms": list(data["platforms"]),
        "platform": platform_facts(data, labels),
        "tools": tools,
        "outcomes": outcomes,
        "journeys": journeys,
        "domains": rows.domain_rows(data, census, tools, outcomes),
        "parity": parity_rows(data),
    }


def check_document(text: str, path: Path = DOCUMENT_PATH) -> list[str]:
    """The stored document must equal the one generated now."""
    if not path.is_file():
        return [f"{DOCUMENT_RELATIVE} does not exist; run mcp_release_matrix.py --update"]
    if path.read_text(encoding="utf-8") != text:
        return [f"{DOCUMENT_RELATIVE} is stale; run mcp_release_matrix.py --update"]
    return []


def _result_problems(name: str, run: dict[str, Any]) -> list[str]:
    cases = run["cases"]
    if set(cases) != set(states.MODES):
        return [f"run {name}: needs the results of both client modes (worker and sdk)"]
    found = []
    for mode, entry in cases.items():
        for key, kind in (("passed", list), ("failed", list), ("skipped", dict)):
            if not isinstance(entry.get(key), kind):
                found.append(f"run {name}: the {mode} results have no {key} {kind.__name__}")
    return found + _journey_problems(name, run.get("journeys", {}))


def _journey_problems(name: str, journeys: dict[str, Any]) -> list[str]:
    found = []
    for script, recorded in journeys.items():
        if script not in registry_module.SCRIPTS:
            found.append(f"run {name}: {script} is not a journey script")
        for mode, entry in recorded["modes"].items():
            if entry["status"] not in {"passed", "failed"}:
                found.append(f"run {name}: {script} {mode} has no passed or failed status")
    return found


def run_problems(name: str, run: dict[str, Any], data: dict[str, Any]) -> list[str]:
    """What is wrong with one recorded run."""
    found = [f"run {name}: no {field}" for field in RUN_FIELDS if field not in run]
    if found:
        return found
    if run["platform"] not in data["platforms"]:
        found.append(f"run {name}: unknown platform {run['platform']}")
    if len(run["reason"].strip()) < MINIMUM_REASON:
        found.append(f"run {name}: the reason is missing or too short")
    found += [
        f"run {name}: build has no {field}" for field in BUILD_FIELDS if not run["build"].get(field)
    ]
    found += [
        f"run {name}: no {field} identity"
        for field in absence.IDENTITY_FIELDS
        if not run["identity"].get(field)
    ]
    digest = run["build"].get("digest", "")
    if len(digest) != DIGEST_LENGTH:
        found.append(f"run {name}: the build digest is not a SHA-256")
    if parity_journeys.identity_digest(run) != digest:
        found.append(f"run {name}: the build digest differs from the one its identity reports")
    return found + _result_problems(name, run)


def check_data(data: dict[str, Any], census: dict[str, Any]) -> list[str]:
    """Every way the recorded runs do not describe a platform's build."""
    found = [] if data.get("schema_version") == SCHEMA_VERSION else ["schema_version differs"]
    named = sorted([*census["platforms"]["qualified"], *census["platforms"]["not_recorded"]])
    if sorted(data["platforms"]) != named:
        found.append(f"platforms {sorted(data['platforms'])} differ from the census's {named}")
    for platform, entry in data["platforms"].items():
        latest = entry.get("latest_run")
        if latest is None:
            continue
        if latest not in data["runs"]:
            found.append(f"platform {platform}: latest_run {latest!r} is not recorded")
        elif data["runs"][latest].get("platform") != platform:
            found.append(f"platform {platform}: latest_run {latest} is a run of another platform")
    for name, run in data["runs"].items():
        found += run_problems(name, run, data)
    return found


def installed_digest(executable: Path) -> str:
    """The build digest the installed application reports for itself."""
    shown = subprocess.run(
        [str(executable), "--automation-build-manifest"],
        capture_output=True,
        timeout=120,
        check=True,
    )
    return str(json.loads(shown.stdout)["build_digest"])


def check_build(data: dict[str, Any], executable: Path) -> list[str]:
    """Each platform's latest run must be a run of this application's build."""
    digest = installed_digest(executable)
    found = []
    for platform in data["platforms"]:
        run = rows.run_of(data, platform)
        if run is not None and run["build"]["digest"] != digest:
            found.append(
                f"platform {platform}: its latest run is of build {run['build']['digest'][:12]}, "
                f"not of {digest[:12]}, the build of {executable.name}: record a new run"
            )
    return found


def main() -> int:
    """Check the matrix, regenerate its document, list the cases to run, or record a run."""
    if sys.argv[1:2] == ["record"]:
        import mcp_release_matrix_record as recording

        return recording.main(sys.argv[2:])
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--update", action="store_true")
    parser.add_argument("--document", type=Path)
    parser.add_argument("--cases", action="store_true")
    parser.add_argument("--executable", type=Path)
    arguments = parser.parse_args()
    data, census = load_data(), mcp_census.load_census()
    registry = registry_module.load_registry()
    if arguments.cases:
        print("\n".join(case.partition("::")[2] for case in required_cases(census, registry)))
        return 0
    problems = check_data(data, census)
    problems += registry_module.check_registry(registry, census, rows.case_reach)
    if problems:
        return report(problems)
    model = build_model(data, census, registry)
    text = render_document(model)
    if arguments.update:
        DOCUMENT_PATH.parent.mkdir(parents=True, exist_ok=True)
        DOCUMENT_PATH.write_text(text, encoding="utf-8")
    if arguments.document:
        arguments.document.write_text(text, encoding="utf-8")
    problems = check_document(text)
    if arguments.executable:
        problems += check_build(data, arguments.executable)
    if not problems:
        print(
            f"release matrix: {len(model['tools'])} tools, {len(model['outcomes'])} outcomes, "
            f"{len(model['journeys'])} journeys, {len(data['runs'])} runs"
        )
    return report(problems)


def report(problems: list[str]) -> int:
    """Print each problem and return the exit status."""
    for problem in problems:
        print(f"release matrix: {problem}")
    return int(bool(problems))


if __name__ == "__main__":
    sys.exit(main())
