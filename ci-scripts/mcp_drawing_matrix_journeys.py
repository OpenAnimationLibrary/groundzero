"""Evidence from recorded journeys for the cited cases no replay proof can contain.

A replay `proof.json` lists the acceptance tests of a client mode. Some cases a parity matrix
cites run elsewhere: the drawing matrix's undo cells name cases of the native live-editor suite
(`mcp_live_drawing_test.cpp::<function>`, run inside the editor window by `mcp_live.py`), and the
rig matrix names `mcp_w6_journey.py::run_mode`, a function of the exit journey. A recorded run may
carry the `report.json` of the journey that runs them:

    mcp_drawing_matrix.py record ... --journey live=REPORT.json
    mcp_rig_matrix.py record ... --journey rig=REPORT.json

A journey's evidence counts only when its report says `passed`. The live suite's evidence must also
name the build the run recorded (the report's `build_digest` equals the digest the run's identity
reports); the rig journey's evidence must show both client modes passed. A subset run still
cannot be labelled complete: every cited case must be verified by a proof or by journey evidence.
"""

from __future__ import annotations

import re
from typing import Any

LIVE_DRAWING_SOURCE = "toonz/sources/toonz/tests/mcp_live_drawing_test.cpp"
RIG_JOURNEY_SOURCE = "ci-scripts/mcp_w6_journey.py"
# The file of a cited case, and the journey whose report carries it.
CARRIERS = {LIVE_DRAWING_SOURCE: "live", RIG_JOURNEY_SOURCE: "rig"}
JOURNEYS = ("live", "rig")
RIG_MODES = ("worker", "sdk")
STATUSES = ("passed", "failed", "missing")
DIGEST = re.compile(r"digest (\w+)")


def condense(journey: str, report: dict[str, Any]) -> dict[str, Any]:
    """The part of a journey's `report.json` a run keeps.

    Args:
        journey: `live` (mcp_live.py's report) or `rig` (mcp_w6_journey.py's report).
        report: The parsed report.

    Returns:
        The status, and the build digest (live) or the status of each client mode (rig).
    """
    if journey not in JOURNEYS:
        raise ValueError(f"unknown journey {journey!r}; the journeys are {JOURNEYS}")
    kept: dict[str, Any] = {"status": report.get("status", "missing")}
    if journey == "live":
        kept["build_digest"] = report.get("build_digest", "")
        return kept
    kept["executable_sha256"] = report.get("executable_sha256", "")
    modes = report.get("modes", {})
    kept["modes"] = {mode: entry.get("status", "missing") for mode, entry in modes.items()}
    return kept


def identity_digest(run: dict[str, Any]) -> str:
    """The build digest a run's identity reports, or the empty string."""
    found = DIGEST.search(run.get("identity", {}).get("build", ""))
    return found[1] if found else ""


def journey_of(case_id: str) -> str | None:
    """The journey whose report carries a cited case, or none if only a proof can."""
    return CARRIERS.get(case_id.partition("::")[0])


def carries(run: dict[str, Any], case_id: str) -> bool:
    """Whether a recorded journey of the run passed the cited case."""
    journey = journey_of(case_id)
    evidence = run.get("journeys", {}).get(journey) if journey else None
    if not evidence or evidence.get("status") != "passed":
        return False
    if journey == "live":
        digest = evidence.get("build_digest", "")
        return bool(digest) and digest == identity_digest(run)
    return all(evidence.get("modes", {}).get(mode) == "passed" for mode in RIG_MODES)


def failed(run: dict[str, Any], case_id: str) -> bool:
    """Whether a recorded journey of the run failed the cited case."""
    journey = journey_of(case_id)
    evidence = run.get("journeys", {}).get(journey) if journey else None
    return bool(evidence) and evidence.get("status") == "failed"


def problems(name: str, run: dict[str, Any]) -> list[str]:
    """What is wrong with the journey evidence a run carries."""
    found = []
    for journey, evidence in run.get("journeys", {}).items():
        if journey not in JOURNEYS:
            found.append(f"run {name}: unknown journey {journey}")
        elif evidence.get("status") not in STATUSES:
            found.append(f"run {name}: journey {journey} has no recorded status")
        elif (
            journey == "live"
            and evidence["status"] == "passed"
            and not evidence.get("build_digest")
        ):
            found.append(f"run {name}: the live journey passed without naming its build digest")
    return found
