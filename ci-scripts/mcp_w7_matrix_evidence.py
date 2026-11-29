"""What an acceptance case reaches, for the W7 parity matrix.

The reader is the drawing matrix's (`mcp_drawing_matrix_evidence.py`) with one addition: a case
that uses a fractional frame rate (a float literal such as 23.976 or 29.97 in its call graph,
through its helpers and the constants they read) reaches the marker `FRACTIONAL_RATE`, which the
fractional-rate column of `mcp_w7_matrix.py` needs. The base reader collects only strings, and a
frame rate is a number.
"""

from __future__ import annotations

import ast
import functools
from typing import Any

import mcp_census
import mcp_drawing_matrix as drawing
from mcp_drawing_matrix_evidence import (
    ACCEPTANCE,
    MATRIX_CASE,
    Reach,
    Sources,
    case_function,
    journey_reach,
    matrix_reach,
    revision_groups,
)
from mcp_revision_cases import STALE_KINDS

FRACTIONAL_RATE = "<fractional frame rate>"
FRACTIONAL_RATES = frozenset({11.988, 12.5, 14.985, 23.976, 29.97, 47.952, 59.94, 119.88})
JOURNEYS = {
    "ci-scripts/mcp_w6_journey.py": "mcp_w6_journey",
    "ci-scripts/mcp_w7_journey.py": "mcp_w7_journey",
}


def _has_rate(tree: ast.AST) -> bool:
    return any(
        isinstance(node, ast.Constant)
        and isinstance(node.value, float)
        and node.value in FRACTIONAL_RATES
        for node in ast.walk(tree)
    )


class RateSources(Sources):
    """The case sources, also noting a fractional frame rate as `FRACTIONAL_RATE`."""

    def _visit(
        self,
        module: str,
        function: ast.FunctionDef,
        strings: set[str],
        calls: set[str],
        pending: list[tuple[str, str]],
    ) -> None:
        super()._visit(module, function, strings, calls, pending)
        if _has_rate(function):
            strings.add(FRACTIONAL_RATE)

    def _constant_strings(self, module: str, name: str) -> set[str]:
        found = super()._constant_strings(module, name)
        source, name = self.imported[module].get(name, (module, name))
        value = self.constants.get(source, {}).get(name)
        if value is not None and _has_rate(value):
            found.add(FRACTIONAL_RATE)
        return found


@functools.cache
def sources() -> RateSources:
    """The parsed case sources, read once."""
    return RateSources(drawing.SCRIPTS)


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
        groups = revision_groups(drawing.revision_table(), STALE_KINDS)
        group = matched.group(1)
        return matrix_reach(group, groups[group]) if group in groups else None
    module, function = case_function(mcp_census.marked_cases(), name)
    return sources().reach(module, function)


def case_problems(where: str, case_id: str, tool: str, column: dict[str, Any]) -> list[str]:
    """Every way a cited case fails to show the proof of `column` for `tool`."""
    reach = reach_of(case_id)
    if reach is None:
        return [f"{where}: {case_id} is not an acceptance case of {ACCEPTANCE}"]
    found = []
    if reach.module in drawing.SCHEMA_ONLY_MODULES:
        found.append(f"{where}: {case_id} only checks schemas or declarations (DRW-22 F3)")
    if not reach.drives_a_worker:
        found.append(f"{where}: {case_id} never calls a worker, so it cannot show native behaviour")
    if tool not in reach.strings:
        found.append(f"{where}: {case_id} does not name {tool}")
    for group in column["needs"]:
        if not set(group) & reach.strings:
            names = " or ".join(group)
            found.append(f"{where}: {case_id} never uses {names}, which this proof needs")
    if column.get("refusal") and not reach.refuses:
        found.append(f"{where}: {case_id} checks no refusal, which this proof needs")
    return found
