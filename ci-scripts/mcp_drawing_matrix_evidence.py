"""What an acceptance case reaches, read from the sources of `ci-scripts/mcp_*.py`.

The drawing parity matrix (`mcp_drawing_matrix.py`) names a case for every proof it claims. This
module answers, without a worker, what a named case can show: the tool names and other literals in
its call graph (through helpers, imports and the module constants they read), the refusal helpers
it calls, and its first docstring line. A cell is refused when the case does not name the tool it
claims to prove, or lacks the calls the proof needs.
"""

from __future__ import annotations

import ast
import re
from dataclasses import dataclass
from pathlib import Path
from typing import Any

ACCEPTANCE = "ci-scripts/mcp_acceptance.py"
ACCEPTANCE_MODULE = "mcp_acceptance"
FIXTURE_NAMES = frozenset({"self", "case", "test"})
MATRIX_CASE = re.compile(r"^test_revision_matrix_(\w+)$")
REFUSAL_CALLS = frozenset({"failure", "handler_failure", "schema_failure"})
# Exit journeys a cell may cite as `<file>::<function>`, by module. Their steps call the worker
# through the journey's own session object, whose `call` the call graph does not follow.
JOURNEYS = {"ci-scripts/mcp_w6_journey.py": "mcp_w6_journey"}
WORKER_CALLS = frozenset(
    {"success", "mutate", "failure", "handler_failure", "schema_failure", "call", "exchange"}
)


@dataclass(frozen=True)
class Reach:
    """What one case can show.

    Attributes:
        strings: Every string literal in the case, its helpers and the constants they read.
        calls: The names of every function and method the call graph calls.
        summary: The first line of the case's docstring, or an empty string.
        module: The case module's name.
    """

    strings: frozenset[str]
    calls: frozenset[str]
    summary: str
    module: str

    @property
    def refuses(self) -> bool:
        """Whether the case checks a refusal: a failure helper, or the `error` of a raw response."""
        return bool(self.calls & REFUSAL_CALLS) or "error" in self.strings

    @property
    def drives_a_worker(self) -> bool:
        """Whether the case calls tools of a worker at all, rather than only building data."""
        return bool(self.calls & WORKER_CALLS)


class Sources:
    """The parsed `mcp_*.py` sources: functions, module constants and import aliases."""

    def __init__(self, scripts: Path) -> None:
        self.trees = {
            path.stem: ast.parse(path.read_text(encoding="utf-8"))
            for path in sorted(scripts.glob("mcp_*.py"))
        }
        self.functions: dict[str, dict[str, ast.FunctionDef]] = {}
        self.constants: dict[str, dict[str, ast.expr]] = {}
        self.imported: dict[str, dict[str, tuple[str, str]]] = {}
        self.aliases: dict[str, dict[str, str]] = {}
        for name, tree in self.trees.items():
            self.functions[name] = {
                node.name: node for node in ast.walk(tree) if isinstance(node, ast.FunctionDef)
            }
            self.constants[name] = _module_constants(tree)
            self.imported[name], self.aliases[name] = self._imports(tree)

    def _imports(self, tree: ast.Module) -> tuple[dict[str, tuple[str, str]], dict[str, str]]:
        names: dict[str, tuple[str, str]] = {}
        aliases: dict[str, str] = {}
        for node in tree.body:
            if isinstance(node, ast.ImportFrom) and node.module in self.trees:
                for item in node.names:
                    names[item.asname or item.name] = (node.module, item.name)
            elif isinstance(node, ast.Import):
                for item in node.names:
                    if item.name in self.trees:
                        aliases[item.asname or item.name] = item.name
        return names, aliases

    def resolve(self, module: str, node: ast.Call) -> tuple[str, str] | None:
        """The module and function a call goes to, if it is one of these sources' own."""
        function = node.func
        if isinstance(function, ast.Name):
            if function.id in self.functions[module]:
                return module, function.id
            return self.imported[module].get(function.id)
        if isinstance(function, ast.Attribute) and isinstance(function.value, ast.Name):
            owner = function.value.id
            if owner in FIXTURE_NAMES:
                return ACCEPTANCE_MODULE, function.attr
            target = self.aliases[module].get(owner) or (owner if owner in self.trees else None)
            return (target, function.attr) if target else None
        return None

    def reach(self, module: str, name: str) -> Reach | None:
        """The literals and calls reachable from a function, or none if it is not defined."""
        start = self.functions.get(module, {}).get(name)
        if start is None:
            return None
        strings: set[str] = set()
        calls: set[str] = set()
        seen: set[tuple[str, str]] = set()
        pending = [(module, name)]
        while pending:
            where = pending.pop()
            function = self.functions.get(where[0], {}).get(where[1])
            if where in seen or function is None:
                continue
            seen.add(where)
            self._visit(where[0], function, strings, calls, pending)
        return Reach(frozenset(strings), frozenset(calls), _summary(start), module)

    def _visit(
        self,
        module: str,
        function: ast.FunctionDef,
        strings: set[str],
        calls: set[str],
        pending: list[tuple[str, str]],
    ) -> None:
        for node in ast.walk(function):
            if isinstance(node, ast.Constant) and isinstance(node.value, str):
                strings.add(node.value)
            elif isinstance(node, ast.Call):
                calls.add(_call_name(node))
                target = self.resolve(module, node)
                if target:
                    pending.append(target)
            elif isinstance(node, ast.Name) and isinstance(node.ctx, ast.Load):
                strings |= self._constant_strings(module, node.id)

    def _constant_strings(self, module: str, name: str) -> set[str]:
        source, name = self.imported[module].get(name, (module, name))
        value = self.constants.get(source, {}).get(name)
        if value is None:
            return set()
        return {
            leaf.value
            for leaf in ast.walk(value)
            if isinstance(leaf, ast.Constant) and isinstance(leaf.value, str)
        }


def _module_constants(tree: ast.Module) -> dict[str, ast.expr]:
    found: dict[str, ast.expr] = {}
    for node in tree.body:
        if isinstance(node, ast.Assign) and node.value is not None:
            for target in node.targets:
                if isinstance(target, ast.Name):
                    found[target.id] = node.value
        elif isinstance(node, ast.AnnAssign) and node.value is not None:
            if isinstance(node.target, ast.Name):
                found[node.target.id] = node.value
    return found


def _call_name(node: ast.Call) -> str:
    function = node.func
    if isinstance(function, ast.Name):
        return function.id
    return function.attr if isinstance(function, ast.Attribute) else ""


def _summary(function: ast.FunctionDef) -> str:
    text = ast.get_docstring(function) or ""
    return text.strip().splitlines()[0] if text.strip() else ""


def case_function(marked: dict[str, tuple[str, ast.FunctionDef]], test: str) -> tuple[str, str]:
    """The module and function name that define the acceptance test `test_<name>`."""
    if test in marked:
        module, function = marked[test]
        return module, function.name
    return ACCEPTANCE_MODULE, test


def journey_reach(reach: Reach) -> Reach:
    """What a cited exit-journey function shows: its call graph, which drives a worker."""
    return Reach(reach.strings, reach.calls | {"call"}, reach.summary, reach.module)


def matrix_reach(group: str, tools: frozenset[str]) -> Reach:
    """What `test_revision_matrix_<group>` shows: it runs every entry of the group's table."""
    return Reach(
        strings=frozenset({*tools, "revision_conflict"}),
        calls=frozenset({"failure", "success"}),
        summary=f"Run every tool of the `{group}` group of the revision table: stale revision, "
        "exact retry, no-op and late retry",
        module="mcp_revision_cases",
    )


def revision_groups(
    matrix: dict[str, Any], stale_kinds: tuple[str, ...]
) -> dict[str, frozenset[str]]:
    """The tools, by group, whose revision-table entry runs the stale-revision call."""
    groups: dict[str, set[str]] = {}
    for key, entry in matrix["tools"].items():
        if entry["kind"] in stale_kinds and entry.get("success"):
            groups.setdefault(entry["group"], set()).add(entry.get("tool", key))
    return {group: frozenset(tools) for group, tools in groups.items()}
