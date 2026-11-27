"""Record a run of the cases the drawing parity matrix cites.

    mcp_drawing_matrix.py record --executable APP --reason WHY --proof P [--proof P ...]
                                 [--journey NAME=REPORT.json ...] [--scratch DIR]

APP is the OpenToonz application bundle (or its executable) that ran the cases. Each proof is the
`proof.json` that `scripts/replay.py` wrote for one client mode: one with `--client native` (the
raw worker) and one with `--client sdk` (through the adapter). The run stores the identity that
APP's worker reports through `runtime.inspect` and `render.capabilities` (build, operating
system, Qt, graphics backend, fonts and codec) and which cases passed, failed or were skipped in
each mode, then regenerates `doc/mcp_drawing_parity.md`. It refuses in CI and without a reason.
A `--journey live=REPORT.json` (the report of `mcp_live.py` for the same build) records that the
native live-editor cases the matrix cites passed; see `mcp_drawing_matrix_journeys.py`.
`--scratch` names the folder the worker's files go in (a short one in the temporary folder when
it is not given).
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import tempfile
import time
from pathlib import Path
from typing import Any

import mcp_census
import mcp_drawing_matrix as matrix
import mcp_drawing_matrix_journeys as journeys
from mcp_worker import Worker, short_scratch

MINIMUM_REASON = 20
PLATFORMS = {"darwin": "macOS", "linux": "Linux", "win32": "Windows"}
CLIENTS = {"native": "worker", "sdk": "sdk"}


def identity_of(worker: Worker) -> dict[str, str]:
    """The identity fields the worker reports for the run, as flat text."""
    report = worker.call("runtime.inspect", {"probes": ["media", "graphics"]})["result"]
    codec = worker.call("render.capabilities", {})["result"]["mp4"]
    platform, build = report["platform"], report["worker"]["build"]
    return {
        "build": f"{build['application']} {build['version']} digest {build['build_digest']}",
        "operating_system": f"{platform['os']} {platform['os_version']}",
        "cpu": f"{platform['cpu_architecture']} (built for {platform['build_cpu_architecture']})",
        "qt": f"built {platform['qt_build_version']}, running {platform['qt_runtime_version']}",
        "graphics_backend": f"{report['graphics']['qpa_platform']}, probe "
        f"{report['graphics']['probe'] or 'not run'}",
        "fonts": f"usable {report['fonts']['state']['usable']}",
        "codec": f"mp4 media tools configured {codec['media_tools_configured']}, "
        f"encoder {codec['encoder']}, writer registered {codec['writer_registered']}",
    }


def read_identity(executable: Path, scratch: Path | None = None) -> dict[str, str]:
    """Start a worker of the executable and read what it says it is."""
    with tempfile.TemporaryDirectory(prefix="dmx-", dir=short_scratch(scratch)) as folder:
        base = Path(folder)
        for name in ("workspace", "inputs"):
            (base / name).mkdir()
        worker = Worker(executable, base / "workspace", base / "inputs", base / "worker.log")
        try:
            return identity_of(worker)
        finally:
            worker.close()


def _test_name(identifier: str) -> str:
    return identifier.split(" ", 1)[0].rsplit(".", 1)[-1]


def client_record(proof: dict[str, Any]) -> dict[str, Any]:
    """The cases a replay proof ran, split into passed, failed and skipped."""
    failed = {_test_name(item[0]) for item in [*proof["failures"], *proof["errors"]]}
    skipped = {_test_name(item[0]): item[1] for item in proof["skipped"]}
    ran = [_test_name(name) for name in proof["test_names"]]
    return {
        "commit": proof["source_commit"],
        "binary_sha256": proof["binary_sha256"],
        "passed": sorted(set(ran) - failed - set(skipped)),
        "failed": sorted(failed),
        "skipped": dict(sorted(skipped.items())),
    }


def clients_of(proofs: list[dict[str, Any]]) -> dict[str, Any]:
    """The per-mode records of the proofs, one for each client mode."""
    clients: dict[str, Any] = {}
    for proof in proofs:
        mode = CLIENTS[proof["client"]]
        if mode in clients:
            raise SystemExit(f"two proofs for the {proof['client']} client")
        clients[mode] = client_record(proof)
    if set(clients) != {"worker", "sdk"}:
        raise SystemExit("give one proof of --client native and one of --client sdk")
    return clients


def journeys_of(specs: list[str]) -> dict[str, Any]:
    """The journey evidence of `NAME=REPORT.json` arguments: each report condensed, once."""
    kept: dict[str, Any] = {}
    for spec in specs:
        name, _, path = spec.partition("=")
        if name in kept:
            raise SystemExit(f"two reports for the {name} journey")
        if not path or not Path(path).is_file():
            raise SystemExit(f"--journey needs NAME=REPORT.json; {spec!r} names no report")
        try:
            report = json.loads(Path(path).read_text(encoding="utf-8"))
            kept[name] = journeys.condense(name, report)
        except (ValueError, AttributeError) as problem:
            raise SystemExit(f"--journey {name}: {problem}") from problem
    return kept


def record(
    executable: Path,
    reason: str,
    proof_paths: list[Path],
    journey_specs: list[str] | None = None,
    scratch: Path | None = None,
) -> str:
    """Store a run as the latest of this platform and regenerate the document."""
    if os.environ.get("CI"):
        raise SystemExit("the matrix is never recorded in CI; run this by hand")
    if len(reason.strip()) < MINIMUM_REASON:
        raise SystemExit(f"give a --reason of at least {MINIMUM_REASON} characters")
    platform = PLATFORMS[sys.platform]
    proofs = [json.loads(path.read_text(encoding="utf-8")) for path in proof_paths]
    clients = clients_of(proofs)
    data, census = matrix.load_data(), mcp_census.load_census()
    stamp = time.strftime("%Y%m%d-%H%M%S")
    name = f"{platform}-{stamp}"
    data["runs"][name] = {
        "platform": platform,
        "recorded": time.strftime("%Y-%m-%d %H:%M:%S"),
        "reason": reason,
        "identity": read_identity(executable, scratch),
        "clients": clients,
    }
    if journey_specs:
        data["runs"][name]["journeys"] = journeys_of(journey_specs)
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
    parser.add_argument("--scratch", type=Path)
    arguments = parser.parse_args(argv)
    executable = arguments.executable
    if executable.suffix == ".app":
        executable = executable / "Contents" / "MacOS" / "OpenToonz"
    os.environ.setdefault("QT_QPA_PLATFORM", "cocoa" if sys.platform == "darwin" else "xcb")
    name = record(
        executable, arguments.reason, arguments.proof, arguments.journey, arguments.scratch
    )
    print(f"drawing matrix: recorded run {name}")
    return 0
