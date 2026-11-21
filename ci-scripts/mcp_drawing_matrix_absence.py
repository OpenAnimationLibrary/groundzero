"""The absence check of the drawing parity matrix.

Some drawing capabilities are not offered until their row is proven: raster and Toonz-raster
erasure as a reversible edit (PRD-09 #4, DRW-09 F2), live drawing undo outside the writes the live
journey qualifies (item 21 of the W5 ledger) and nested-group writes (DRW-06).
`mcp_drawing_matrix.json` records each as `absent` or `proven`. An absent capability that a tool
advertises fails the check; a proven one must name, for every tool that carries it, a case that
shows it.

Each rule reads a tool descriptor as `automation.capabilities` lists it (name, description, input
schema, effects). Handed only names, as the static check is, a rule can still match on the name.
"""

from __future__ import annotations

import re
from collections.abc import Callable
from typing import Any

from mcp_drawing_matrix_evidence import Reach
from mcp_live_drawing_oracle import DRAWING_TOOLS as QUALIFIED_LIVE_DRAWING

IDENTITY_FIELDS = ("build", "operating_system", "cpu", "qt", "graphics_backend", "fonts", "codec")
MINIMUM_REASON = 12
DRAWING_PREFIXES = ("drawing.", "vector.", "raster.", "palette.", "brush.", "text.", "assistants.")
LIVE_DRAWING = re.compile(r"^live\.(drawing|vector|raster|palette|brush|text|assistants)\b")
UNDO_NAME = re.compile(r"(^|\.)(undo|redo)(\.|$)")
UNDO_CLAIM = re.compile(r"(?<!not )(?<!not be )\b(undoable|reversible)\b", re.IGNORECASE)
ERASER = re.compile(r"(^|\.)(erase|clear)(\.|$)")
NESTED_TEXT = re.compile(r"\bnest(ed|s|ing)?\b", re.IGNORECASE)
GROUP_TOOLS = ("vector.group.", "vector.order.", "vector.strokes.")

Descriptors = dict[str, dict[str, Any]]


def _claims_undo(tool: dict[str, Any]) -> bool:
    declared = tool.get("effects", {}).get("undo", "none")
    return declared != "none" or bool(UNDO_CLAIM.search(tool.get("description", "")))


def reversible_erase(tools: Descriptors) -> list[str]:
    """Raster or brush erasers that declare or describe themselves as undoable or reversible."""
    return [
        name
        for name, tool in tools.items()
        if name.startswith(("raster.", "brush.")) and ERASER.search(name) and _claims_undo(tool)
    ]


def live_drawing_undo(tools: Descriptors) -> list[str]:
    """Live drawing writes outside the qualified list of the live journey, drawing undo and redo
    tools, and drawing tools that declare undo.

    The qualified live drawing writes (contract w5-live-drawing) are proven one undo step each by
    the live journey (`ci-scripts/mcp_live.py`, `mcp_live_drawing_oracle.py`); their detached
    tools' undo cells name those cases.
    """
    found = []
    for name, tool in tools.items():
        drawing = name.startswith(DRAWING_PREFIXES)
        unqualified = LIVE_DRAWING.match(name) and name not in QUALIFIED_LIVE_DRAWING
        if unqualified or (drawing and UNDO_NAME.search(name)):
            found.append(name)
        elif drawing and tool.get("effects", {}).get("undo", "none") != "none":
            found.append(name)
    return found


def nested_group_write(tools: Descriptors) -> list[str]:
    """Group tools that take a parent depth or describe nested groups."""
    found = []
    for name, tool in tools.items():
        if not name.startswith(GROUP_TOOLS):
            continue
        properties = tool.get("inputSchema", {}).get("properties", {})
        if "parent_depth" in properties or NESTED_TEXT.search(tool.get("description", "")):
            found.append(name)
    return found


RULES: dict[str, Callable[[Descriptors], list[str]]] = {
    "reversible_raster_erase": reversible_erase,
    "live_drawing_undo": live_drawing_undo,
    "nested_group_write": nested_group_write,
}


def entry_problems(name: str, entry: dict[str, Any], hits: list[str], described: bool) -> list[str]:
    found = []
    state = entry.get("state")
    if len(entry.get("why", "").strip()) < MINIMUM_REASON:
        found.append(f"capability {name}: the reason is missing")
    if state == "absent" and hits:
        found.append(
            f"capability {name} is recorded as absent but {', '.join(sorted(hits))} advertise it: "
            "prove its row (cases for each tool) and record it as proven, or take it out"
        )
    if state == "proven" and described and not hits:
        found.append(f"capability {name} is recorded as proven but no tool advertises it")
    if state not in {"absent", "proven"}:
        found.append(f"capability {name}: state {state!r} is not absent or proven")
    return found


def proof_problems(
    name: str,
    entry: dict[str, Any],
    hits: list[str],
    reach_of: Callable[[str], Reach | None],
) -> list[str]:
    if entry.get("state") != "proven":
        return [f"capability {name}: absent, so it names no cases"] if entry.get("cases") else []
    found = [
        f"capability {name}: {tool} carries it but names no case that shows it"
        for tool in sorted(hits)
        if not entry.get("cases", {}).get(tool)
    ]
    for tool, cases in sorted(entry.get("cases", {}).items()):
        for case_id in cases:
            reach = reach_of(case_id)
            if reach is None or not reach.drives_a_worker or tool not in reach.strings:
                found.append(f"capability {name}: {case_id} does not show {tool}")
    return found


def check_capabilities(
    data: dict[str, Any],
    census: dict[str, Any],
    tools: Descriptors | None,
    reach_of: Callable[[str], Reach | None],
    rules: dict[str, Callable[[Descriptors], list[str]]] | None = None,
    rules_file: str = "mcp_drawing_matrix_absence.py",
) -> list[str]:
    """Every capability must be recorded, and no absent one may be advertised.

    Args:
        data: The matrix data, with its `capabilities`.
        census: The capability census.
        tools: The live descriptors by name, or none when only the census is at hand.
        reach_of: What a cited case can show.
        rules: The rule of each capability; the drawing rules when not given.
        rules_file: The module that holds the rules, named in the failure message.
    """
    rules = RULES if rules is None else rules
    recorded = data["capabilities"]
    found = [
        f"capability {name} has no rule in {rules_file}"
        for name in sorted(set(recorded) - set(rules))
    ]
    found += [
        f"capability {name} is not recorded under capabilities"
        for name in sorted(set(rules) - set(recorded))
    ]
    described = tools is not None
    names = tools if tools is not None else {name: {"name": name} for name in census["tools"]}
    for name, rule in rules.items():
        if name not in recorded:
            continue
        hits = rule(names)
        found += entry_problems(name, recorded[name], hits, described)
        found += proof_problems(
            name, recorded[name], hits if described else _names_only(recorded[name]), reach_of
        )
    return found


def _names_only(entry: dict[str, Any]) -> list[str]:
    """Without descriptors the tools that carry a capability are the ones its cases name."""
    return list(entry.get("cases", {}))
