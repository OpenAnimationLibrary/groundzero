"""Record a run of the installed release archive in the release capability matrix.

    mcp_release_matrix.py record --run RUN.json --reason WHY [--live REPORT.json]

RUN.json is the file `mcp_release_journeys.py` wrote: the identity the installed worker reported,
the archive and its release record, the result of each deciding case in the raw worker and through
the MCP client, the status of each journey script and step, and each installed-fault case. The run
becomes the latest of its platform and the document is regenerated. `--live` is the `report.json`
of `mcp_live.py`; it counts for J16 only when it names the build digest the run's identity
reports. The command refuses in CI, without a reason, and a run the check would fail.
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import time
from pathlib import Path
from typing import Any

import mcp_census
import mcp_release_journey_registry as registry_module
import mcp_release_matrix as matrix
from mcp_release_matrix_text import render_document

RUN_KEYS = ("platform", "recorded", "build", "identity", "cases", "journeys", "faults")


def live_evidence(path: Path | None) -> dict[str, str] | None:
    """The part of an `mcp_live.py` report a run keeps: its status and the build it ran on."""
    if path is None:
        return None
    report = json.loads(path.read_text(encoding="utf-8"))
    return {
        "status": str(report.get("status", "missing")),
        "build_digest": report.get("build_digest", ""),
    }


def run_entry(run: dict[str, Any], reason: str, live: dict[str, str] | None) -> dict[str, Any]:
    """The record stored for a run: what `mcp_release_journeys.py` wrote, with the reason."""
    missing = [key for key in RUN_KEYS if key not in run]
    if missing:
        raise SystemExit(f"the run file lacks {', '.join(missing)}")
    entry = {key: run[key] for key in RUN_KEYS}
    entry["reason"] = reason
    entry["journeys"] = {
        script: {"modes": recorded["modes"]} for script, recorded in run["journeys"].items()
    }
    if live is not None:
        entry["live"] = live
    return entry


def record(run_path: Path, reason: str, live_path: Path | None) -> str:
    """Store a run as the latest of its platform and regenerate the document."""
    if os.environ.get("CI"):
        raise SystemExit("the matrix is never recorded in CI; run this by hand")
    if len(reason.strip()) < matrix.MINIMUM_REASON:
        raise SystemExit(f"give a --reason of at least {matrix.MINIMUM_REASON} characters")
    entry = run_entry(
        json.loads(run_path.read_text(encoding="utf-8")), reason, live_evidence(live_path)
    )
    data, census = matrix.load_data(), mcp_census.load_census()
    name = f"{entry['platform']}-{time.strftime('%Y%m%d-%H%M%S')}"
    problems = matrix.run_problems(name, entry, data)
    if problems:
        raise SystemExit("\n".join(problems))
    data["runs"][name] = entry
    data["platforms"][entry["platform"]]["latest_run"] = name
    registry = registry_module.load_registry()
    matrix.DATA_PATH.write_text(matrix.dump_data(data), encoding="utf-8")
    model = matrix.build_model(data, census, registry)
    matrix.DOCUMENT_PATH.write_text(render_document(model), encoding="utf-8")
    return name


def main(argv: list[str]) -> int:
    """Record one run."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0], prog="record")
    parser.add_argument("--run", type=Path, required=True)
    parser.add_argument("--reason", default="")
    parser.add_argument("--live", type=Path)
    arguments = parser.parse_args(argv)
    print(f"release matrix: recorded run {record(arguments.run, arguments.reason, arguments.live)}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
