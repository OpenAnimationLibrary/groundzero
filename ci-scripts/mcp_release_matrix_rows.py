"""Derive the rows of the release capability matrix from the census, the registry and the runs.

Nothing here is stored: every row follows from the census (tools, outcomes, domains), the
sources of the cases (which case decides a tool, and whether it can run on the installed build),
the journey registry and the recorded runs. A change to any of them changes the rows, and the
generated document then differs from the stored one until it is regenerated.
"""

from __future__ import annotations

import functools
from collections import Counter
from collections.abc import Callable
from typing import Any

import mcp_census
import mcp_drawing_matrix as drawing
import mcp_release_journey_registry as registry_module
import mcp_release_states as states
from mcp_drawing_matrix_evidence import Reach, case_function

ACCEPTANCE = registry_module.ACCEPTANCE
LIVE_REASON = (
    "the live-editor cases run in the editor window of a test build (mcp_live.py, CTest); none "
    "drives the installed editor, so only a live journey report of the installed build decides it"
)
HOOK_REASON = (
    "every acceptance case that calls it needs a test option that the installed build refuses"
)
NONE_REASON = "no acceptance case calls it"
RELEASED = "implemented"


@functools.cache
def case_reach(case_id: str) -> Reach | None:
    """What an acceptance case reaches, or none when no such case exists."""
    path, _, name = case_id.partition("::")
    if path != ACCEPTANCE or not name.startswith("test_"):
        return None
    module, function = case_function(mcp_census.marked_cases(), name)
    return drawing.sources().reach(module, function)


def runs_on_installed(case_id: str) -> bool:
    """Whether a case exists and needs no test option, so the installed build can run it."""
    reach = case_reach(case_id)
    return reach is not None and not registry_module.needs_test_hook(reach.strings)


def deciding_case(
    tool: str,
    entry: dict[str, Any],
    coverage: dict[str, Counter[str]],
    runnable: Callable[[str], bool] = runs_on_installed,
) -> tuple[str | None, str]:
    """The acceptance case that decides a tool on the installed build, or why none can.

    The census lists the cases that call the tool most; the first of them that can run on the
    installed build decides it. A tool whose listed cases all need a test option is decided by
    the next most using case that does not. A live-bridge tool has no such case.

    Args:
        tool: The tool name.
        entry: The tool's census entry.
        coverage: For each acceptance case, how often its call graph names each tool.
        runnable: Whether a case can run on the installed build.
    """
    listed = [test for test in entry["tests"] if test.startswith(f"{ACCEPTANCE}::")]
    others = sorted(
        (case for case, counts in coverage.items() if counts[tool] and case not in listed),
        key=lambda case: (-coverage[case][tool], case),
    )
    for case in [*listed, *others]:
        if runnable(case):
            return case, ""
    if entry["origin"] == "live_bridge":
        return None, LIVE_REASON
    return None, HOOK_REASON if listed or others else NONE_REASON


def domains_of(census: dict[str, Any]) -> tuple[list[str], dict[str, list[str]]]:
    """The domains in census order, and the domains each tool is delivered under."""
    order: dict[str, None] = {}
    by_tool: dict[str, dict[str, None]] = {}
    for outcome in census["outcomes"]:
        order.setdefault(outcome["domain"])
        for tool in outcome["tools"]:
            by_tool.setdefault(tool, {})[outcome["domain"]] = None
    return list(order), {tool: list(found) for tool, found in by_tool.items()}


def run_of(data: dict[str, Any], platform: str) -> dict[str, Any] | None:
    """The latest recorded run of a platform, or none."""
    latest = data["platforms"][platform].get("latest_run")
    return None if latest is None else data["runs"][latest]


def tool_rows(
    data: dict[str, Any],
    census: dict[str, Any],
    coverage: dict[str, Counter[str]],
    runnable: Callable[[str], bool] = runs_on_installed,
) -> list[dict[str, Any]]:
    """One row per census tool: its domains, deciding case and its state on each platform."""
    _order, by_tool = domains_of(census)
    rows = []
    for tool, entry in census["tools"].items():
        case, reason = deciding_case(tool, entry, coverage, runnable)
        platform_states = {}
        for platform in data["platforms"]:
            run = run_of(data, platform)
            if case is None:
                platform_states[platform] = (states.UNVERIFIED, reason if run else states.NO_RUN)
            else:
                platform_states[platform] = states.case_state(run, states.case_test(case))
        rows.append(
            {
                "tool": tool,
                "origin": entry["origin"],
                "toolset": entry["toolset"],
                "writes": entry["writes"],
                "domains": by_tool.get(tool, []),
                "case": case,
                "reason": reason,
                "states": platform_states,
            }
        )
    return rows


def outcome_rows(
    data: dict[str, Any], census: dict[str, Any], tools: list[dict[str, Any]]
) -> list[dict[str, Any]]:
    """One row per census outcome; a released outcome takes the fold of its tools' states."""
    by_name = {row["tool"]: row for row in tools}
    rows = []
    for outcome in census["outcomes"]:
        kind = outcome["disposition"]["kind"]
        row = {
            "id": outcome["id"],
            "domain": outcome["domain"],
            "classification": outcome["classification"],
            "kind": kind,
            "tools": len(outcome["tools"]),
            "requires": outcome.get("requires", ""),
            "reason": outcome["disposition"].get("reason", ""),
            "milestone": outcome["disposition"].get("milestone", ""),
            "states": {},
        }
        if kind == RELEASED:
            for platform in data["platforms"]:
                found = [by_name[tool]["states"][platform][0] for tool in outcome["tools"]]
                row["states"][platform] = states.fold(found)
        rows.append(row)
    return rows


def journey_rows(data: dict[str, Any], registry: dict[str, Any]) -> list[dict[str, Any]]:
    """One row per release journey with the state each platform's run gives it."""
    rows = []
    for name, journey in registry["journeys"].items():
        platform_states: dict[str, tuple[str, str]] = {}
        for platform in data["platforms"]:
            if journey["applies"] == "no":
                platform_states[platform] = (states.NOT_APPLICABLE, "")
                continue
            run = run_of(data, platform)
            parts = [states.carrier_state(run, carrier) for carrier in journey["carriers"]]
            reason = next((why for state, why in parts if state != states.PASSED and why), "")
            platform_states[platform] = (states.fold(state for state, _ in parts), reason)
        rows.append({"id": name, **journey, "states": platform_states})
    return rows


def count_states(values: list[str]) -> Counter[str]:
    """How many of each state, with every state present."""
    found = Counter(values)
    return Counter({state: found.get(state, 0) for state in states.STATES})


def domain_rows(
    data: dict[str, Any],
    census: dict[str, Any],
    tools: list[dict[str, Any]],
    outcomes: list[dict[str, Any]],
) -> list[dict[str, Any]]:
    """For each domain, how many tools and released outcomes are in each state per platform.

    A tool delivered under several domains counts under each, so the domain rows add up to more
    than the distinct tools; the totals row of the document counts each tool once.
    """
    order, _by_tool = domains_of(census)
    rows = []
    for domain in order:
        in_domain = [row for row in tools if domain in row["domains"]]
        released = [row for row in outcomes if row["domain"] == domain and row["kind"] == RELEASED]
        withheld = Counter(
            row["kind"] for row in outcomes if row["domain"] == domain and row["kind"] != RELEASED
        )
        rows.append(
            {
                "domain": domain,
                "tools": len(in_domain),
                "decided": sum(1 for row in in_domain if row["case"]),
                "released": len(released),
                "withheld": withheld,
                "tool_states": {
                    platform: count_states([row["states"][platform][0] for row in in_domain])
                    for platform in data["platforms"]
                },
                "outcome_states": {
                    platform: count_states([row["states"][platform] for row in released])
                    for platform in data["platforms"]
                },
            }
        )
    return rows


def platform_labels(
    data: dict[str, Any],
    tools: list[dict[str, Any]],
    outcomes: list[dict[str, Any]],
    journeys: list[dict[str, Any]],
) -> dict[str, str]:
    """`no run`, `failed`, `incomplete` or `complete` for each platform, from the states."""
    labels = {}
    for platform in data["platforms"]:
        if run_of(data, platform) is None:
            labels[platform] = "no run"
            continue
        found = [row["states"][platform][0] for row in tools]
        found += [row["states"][platform] for row in outcomes if row["kind"] == RELEASED]
        found += [row["states"][platform][0] for row in journeys if row["applies"] != "no"]
        if states.FAILED in found:
            labels[platform] = "failed"
        else:
            labels[platform] = "complete" if set(found) == {states.PASSED} else "incomplete"
    return labels
