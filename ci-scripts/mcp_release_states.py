"""The four states of the release matrix and how a recorded run decides each of them.

A state other than `unverified` exists only because a recorded run says so:

- `passed`: the deciding case passed in the raw worker and through the MCP client (a case marked
  worker-only is skipped through the client and counts once the worker passed it), or every step
  a journey carries passed in each mode it names;
- `failed`: the run saw it fail in either mode;
- `unavailable`: the run skipped it, and says why (no media tools, no desktop session, ...);
- `unverified`: no run covers it, the run has no result for it, or the evidence belongs to
  another build. Nothing is claimed.

`fold` combines the states of the parts of one claim (the tools of an outcome, the carriers of
a journey); a claim is passed only when every part passed.
"""

from __future__ import annotations

from collections.abc import Iterable
from typing import Any

PASSED = "passed"
FAILED = "failed"
UNAVAILABLE = "unavailable"
UNVERIFIED = "unverified"
STATES = (PASSED, FAILED, UNAVAILABLE, UNVERIFIED)
NOT_APPLICABLE = "not applicable"
WORKER_ONLY = "worker-only"
MODES = ("worker", "sdk")
NO_RUN = "no run is recorded for this platform"

State = tuple[str, str]


def case_test(case_id: str) -> str:
    """The test method of a case id `<file>::<test>`."""
    return case_id.partition("::")[2]


def _mode_result(entry: dict[str, Any], test: str) -> tuple[str, str]:
    if test in entry["failed"]:
        return "failed", ""
    if test in entry["passed"]:
        return "passed", ""
    if test in entry["skipped"]:
        return "skipped", entry["skipped"][test]
    return "absent", ""


def case_state(run: dict[str, Any] | None, test: str) -> State:
    """The state a run gives one acceptance case, with the reason for any state but passed.

    Args:
        run: The recorded run, or none when the platform has no run.
        test: The test method name, for example `test_audio_mixdown_matches_independent_model`.
    """
    if run is None:
        return UNVERIFIED, NO_RUN
    results = {mode: _mode_result(run["cases"][mode], test) for mode in MODES}
    for mode, (status, _reason) in results.items():
        if status == "failed":
            return FAILED, f"failed in the {mode} client mode"
    for mode, (status, _reason) in results.items():
        if status == "absent":
            return UNVERIFIED, f"the run has no result for it in the {mode} client mode"
    worker, sdk = results["worker"], results["sdk"]
    if worker[0] == "skipped":
        return UNAVAILABLE, f"skipped in the worker mode: {worker[1]}"
    if sdk[0] == "skipped" and not sdk[1].startswith(WORKER_ONLY):
        return UNAVAILABLE, f"skipped through the client: {sdk[1]}"
    return PASSED, ""


def fold(states: Iterable[str]) -> str:
    """The state of a claim made of parts: failed if any failed, passed only if all passed.

    Parts that are neither (some unverified, some unavailable) make the claim unverified when
    any part is unverified, else unavailable. A claim with no part is unverified.
    """
    found = set(states)
    if not found:
        return UNVERIFIED
    if FAILED in found:
        return FAILED
    if found == {PASSED}:
        return PASSED
    return UNVERIFIED if UNVERIFIED in found else UNAVAILABLE


def _step_state(entry: dict[str, Any], steps: list[str]) -> State:
    if not steps:
        status = entry.get("status")
        if status == "passed":
            return PASSED, ""
        if status == "failed":
            return FAILED, "the journey failed"
        return UNVERIFIED, "the journey recorded no result for this mode"
    results = [entry["steps"].get(step) for step in steps]
    if "failed" in results:
        failed = steps[results.index("failed")]
        return FAILED, f"step {failed!r} failed"
    if None in results:
        return UNVERIFIED, f"step {steps[results.index(None)]!r} is not in the report"
    return PASSED, ""


def script_state(run: dict[str, Any] | None, carrier: dict[str, Any]) -> State:
    """The state a run gives the steps of one journey script, in every mode the carrier names."""
    if run is None:
        return UNVERIFIED, NO_RUN
    script = carrier["script"]
    recorded = run.get("journeys", {}).get(script)
    if recorded is None:
        return UNVERIFIED, f"the run did not run {script}"
    states: list[str] = []
    reason = ""
    for mode in carrier["modes"]:
        entry = recorded["modes"].get(mode)
        found = (UNVERIFIED, f"{script} recorded no {mode} mode") if entry is None else None
        state, why = found or _step_state(entry, carrier["steps"])
        states.append(state)
        reason = reason or why
    return fold(states), reason


def faults_state(run: dict[str, Any] | None, carrier: dict[str, Any]) -> State:
    """The state a run gives the installed-fault cases a carrier names."""
    if run is None:
        return UNVERIFIED, NO_RUN
    recorded = run.get("faults", {})
    states: list[str] = []
    reason = ""
    for name in carrier["cases"]:
        status = recorded.get(name)
        state = {"passed": PASSED, "failed": FAILED, "skipped": UNAVAILABLE}.get(
            status or "", UNVERIFIED
        )
        states.append(state)
        if state != PASSED and not reason:
            reason = f"installed fault case {name} {status or 'was not run'}"
    return fold(states), reason


def live_state(run: dict[str, Any] | None) -> State:
    """The state of the live-editor journey: its report counts only for the run's own build."""
    if run is None:
        return UNVERIFIED, NO_RUN
    live = run.get("live")
    if live is None:
        return UNVERIFIED, "no live journey report is recorded for this build"
    if live["build_digest"] != run["build"]["digest"]:
        return UNVERIFIED, "the live journey ran on another build than the installed archive"
    if live["status"] == "passed":
        return PASSED, ""
    return FAILED, "the live journey failed"


def carrier_state(run: dict[str, Any] | None, carrier: dict[str, Any]) -> State:
    """The state of one carrier of a release journey, by its kind."""
    kind = carrier["kind"]
    if kind == "case":
        return case_state(run, case_test(carrier["id"]))
    if kind == "journey":
        return script_state(run, carrier)
    if kind == "faults":
        return faults_state(run, carrier)
    return live_state(run)
