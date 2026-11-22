"""Record a run of the cases the rig parity matrix cites.

    mcp_rig_matrix.py record --executable APP --reason WHY --proof P [--proof P ...]
                             [--journey NAME=REPORT.json ...]

APP is the OpenToonz application bundle (or its executable) that ran the cases. Each proof is the
`proof.json` that `scripts/replay.py` wrote for one client mode: one with `--client native` (the
raw worker) and one with `--client sdk` (through the adapter). The run stores the identity that
APP's worker reports through `runtime.inspect` and `render.capabilities` and which cases passed,
failed or were skipped in each mode, then regenerates `doc/mcp_rig_parity.md`. It refuses in CI
and without a reason. The proofs and the identity are read as the drawing matrix reads them. A
`--journey rig=REPORT.json` (the report of `mcp_w6_journey.py`) records that the journey the
matrix cites passed in both client modes; see `mcp_drawing_matrix_journeys.py`.
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import time
from pathlib import Path

import mcp_census
import mcp_drawing_matrix_record as drawing_record
import mcp_rig_matrix as matrix

MINIMUM_REASON = drawing_record.MINIMUM_REASON


def record(
    executable: Path, reason: str, proof_paths: list[Path], journey_specs: list[str] | None = None
) -> str:
    """Store a run as the latest of this platform and regenerate the document."""
    if os.environ.get("CI"):
        raise SystemExit("the matrix is never recorded in CI; run this by hand")
    if len(reason.strip()) < MINIMUM_REASON:
        raise SystemExit(f"give a --reason of at least {MINIMUM_REASON} characters")
    platform = drawing_record.PLATFORMS[sys.platform]
    proofs = [json.loads(path.read_text(encoding="utf-8")) for path in proof_paths]
    clients = drawing_record.clients_of(proofs)
    data, census = matrix.load_data(), mcp_census.load_census()
    name = f"{platform}-{time.strftime('%Y%m%d-%H%M%S')}"
    data["runs"][name] = {
        "platform": platform,
        "recorded": time.strftime("%Y-%m-%d %H:%M:%S"),
        "reason": reason,
        "identity": drawing_record.read_identity(executable),
        "clients": clients,
    }
    if journey_specs:
        data["runs"][name]["journeys"] = drawing_record.journeys_of(journey_specs)
    data["platforms"][platform]["latest_run"] = name
    matrix.DATA_PATH.write_text(matrix.dump_data(data), encoding="utf-8")
    matrix.DOCUMENT_PATH.write_text(matrix.document_of(data, census), encoding="utf-8")
    return name


def main(argv: list[str]) -> int:
    """Record one run."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0], prog="record")
    parser.add_argument("--executable", type=Path, required=True)
    parser.add_argument("--reason", default="")
    parser.add_argument("--proof", type=Path, action="append", required=True)
    parser.add_argument("--journey", action="append", default=[], metavar="NAME=REPORT.json")
    arguments = parser.parse_args(argv)
    executable = arguments.executable
    if executable.suffix == ".app":
        executable = executable / "Contents" / "MacOS" / "OpenToonz"
    os.environ.setdefault("QT_QPA_PLATFORM", "cocoa" if sys.platform == "darwin" else "xcb")
    name = record(executable, arguments.reason, arguments.proof, arguments.journey)
    print(f"rig matrix: recorded run {name}")
    return 0
