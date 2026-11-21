"""Check that every required output-schema field is written on every success path.

A field may be required only when its tool's handler, or a function it calls without a
condition in any automation source, writes the key outside any if, loop, switch, lambda or
conditional expression; or when a reviewer read the handler and lists the key under `read`
in automation_output_schema_proofs.json. Every tool with an output schema needs a review
entry, so a new tool cannot arrive with fields required by observation alone. `--relax`
drops every required field that is neither proven nor read, and records the entries.

A call is followed into the function the compiler would run (mcp_source_index): by the
structure of the sources, or, with clang and a compile database of this checkout
(`--compile-commands`, or MCP_COMPILE_COMMANDS), by clang's own resolution. A call that may
run one of several definitions proves only the keys all of them write. Fields listed under
`carried` were proven only while calls were resolved by name alone (into `if (...) {` blocks
and same-named functions of other files); they are accepted, and counted, until a reviewer
reads the handler and moves them to `read` or makes them optional.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from collections.abc import Iterator
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from mcp_schema_keys import CALL, HANDLER, ROOT, SCHEMAS, SOURCES, WRITTEN, sources
from mcp_source_index import (
    Definition,
    SourceIndex,
    clang_available,
    clang_calls,
    default_database,
    intersection,
    masked,
)

REVIEW = SOURCES / "automation_output_schema_proofs.json"
WRITE_KEYS = {"document_id", "revision", "operation_id"}
CONTROL = re.compile(r"(\bif|\bfor|\bwhile|\bswitch|\bcatch|\])\s*$")
GUARD = re.compile(r"\s*(if|else|for|while|case|default)\b")
METHOD = re.compile(
    r'method\s*==\s*"([a-z_]+(?:\.[a-z_]+)+)"\s*\)\s*return\s+'
    r"(?:[A-Za-z_][A-Za-z0-9_]*::)*(?:[A-Za-z_][A-Za-z0-9_]*(?:->|\.))?([A-Za-z_][A-Za-z0-9_]*)\("
)
DEPTH = 3


def _opening(code: str, close: int) -> int:
    depth = 0
    for index in range(close, -1, -1):
        depth += {")": 1, "(": -1}.get(code[index], 0)
        if depth == 0:
            return index
    return 0


def _control(code: str, brace: int) -> bool:
    before = code[:brace].rstrip()
    if before.endswith(("else", "do", "try", "mutable")):
        return True
    if not before.endswith(")"):
        return before.endswith("]")
    return bool(CONTROL.search(code[: _opening(code, len(before) - 1)].rstrip()))


def control_spans(code: str, start: int, end: int) -> list[tuple[int, int]]:
    """Return the spans of the control and lambda blocks between start and end."""
    spans, stack = [], []
    for index in range(start, end):
        if code[index] == "{":
            stack.append((index, _control(code, index)))
        elif code[index] == "}" and stack:
            opened, control = stack.pop()
            if control:
                spans.append((opened, index))
    return spans


def guarded(code: str, start: int, position: int) -> bool:
    """Whether the statement holding position starts with a condition or is a ternary."""
    statement = max(start, *(code.rfind(mark, start, position) + 1 for mark in ";{}"))
    segment = code[statement:position]
    return bool(GUARD.match(segment)) or "?" in segment


Sources = list[tuple[str, str]]


@dataclass
class Tree:
    """The sources, their masked twins, the call resolution over them and a key cache."""

    files: Sources
    index: SourceIndex
    cache: dict[tuple[int, int, int], set[str]] = field(default_factory=dict)


def tree(texts: dict[Path, str], database: Path | None = None, jobs: int = 4) -> Tree:
    """Index the sources; with a compile database and clang, take clang's call resolution."""
    files = [(text, masked(text)) for text in texts.values()]
    index = SourceIndex([code for _text, code in files])
    if database is not None:
        index.clang = clang_calls(index, list(texts), database, jobs)
    return Tree(files, index)


def unconditional(source: Tree, definition: Definition, depth: int = DEPTH) -> set[str]:
    """Return the keys a function writes on every path, following unconditional calls.

    Args:
        source: The indexed sources.
        definition: The function.
        depth: How many call levels to follow.
    """
    cache_key = (definition.file, definition.start, depth)
    if cache_key in source.cache:
        return source.cache[cache_key]
    source.cache[cache_key] = set()
    text, code = source.files[definition.file]
    start, end = definition.start, definition.end
    spans = control_spans(code, start, end)

    def plain(position: int) -> bool:
        inside = any(opened < position < closed for opened, closed in spans)
        return not inside and not guarded(code, start, position)

    keys = {
        next(group for group in match.groups() if group)
        for match in WRITTEN.finditer(text, start, end)
        if plain(match.start())
    }
    if depth > 0:
        for call in CALL.finditer(code, start, end):
            if plain(call.start()):
                targets = source.index.resolve(
                    definition.file, call.start(1), call.group(1), definition
                )
                keys |= intersection(unconditional(source, item, depth - 1) for item in targets)
    source.cache[cache_key] = keys
    return keys


def required_keys(schema: Any) -> set[str]:
    """Return every field name a schema requires, at any depth."""
    if isinstance(schema, list):
        return set().union(*(required_keys(item) for item in schema))
    if not isinstance(schema, dict):
        return set()
    keys = set(schema.get("required", []))
    for nested in schema.get("properties", {}).values():
        keys |= required_keys(nested)
    for word in ("items", "oneOf"):
        keys |= required_keys(schema.get(word))
    return keys


def handlers(source: Tree) -> Iterator[tuple[str, str, list[Definition]]]:
    """Each tool a handler table or method dispatch names, its handler and its definitions."""
    for file, (text, _code) in enumerate(source.files):
        for match in [*HANDLER.finditer(text), *METHOD.finditer(text)]:
            tool, handler = match.group(1), match.group(2)
            name = handler.split("::")[-1]
            position = match.start(2) + len(handler) - len(name)
            yield tool, handler, source.index.resolve(file, position, name)


def proven(source: Tree) -> dict[str, tuple[str, set[str]]]:
    """Map each tool with a handler entry to its handler and its unconditional keys."""
    result = {}
    for tool, handler, targets in handlers(source):
        if tool not in result:
            keys = intersection(unconditional(source, item) for item in targets)
            result[tool] = (handler, keys)
    return result


CAUSES = frozenset(
    {"if_block", "cross_file_name", "lambda_or_virtual", "not_written", "conditional"}
)


def _listed(entry: Any, word: str) -> set[str]:
    return set(entry.get(word, [])) if isinstance(entry, dict) else set()


def unproven(tool: str, schema: Any, found: tuple[str, set[str]] | None, entry: Any) -> set[str]:
    """Return the required fields of one tool that neither the tooling nor a reader proved.

    Fields under `carried` were counted as proven only while calls were resolved by name; they
    are accepted until a reviewer moves them to `read` or makes them optional.
    """
    keys = found[1] if found else set()
    accepted = _listed(entry, "read") | _listed(entry, "carried")
    return required_keys(schema) - keys - accepted - WRITE_KEYS


def _stale(key: str, cause: Any, required: set[str], read: set[str], keys: set[str]) -> str:
    if cause not in CAUSES:
        return f"has cause {cause!r}, not one of {', '.join(sorted(CAUSES))}"
    if key not in required:
        return "no longer required; remove it from carried"
    if key in read:
        return "also under read; remove it from carried"
    if key in keys:
        return "now proven by its handler; remove it from carried"
    return ""


def stale_carried(tool: str, schema: Any, entry: Any, keys: set[str]) -> list[str]:
    """Name each carried field that is proven, read, no longer required or badly classed.

    The carried list can only shrink: a field leaves it once a proof, a reading or a schema
    change covers it, and the check fails until it does.
    """
    carried = entry.get("carried", {}) if isinstance(entry, dict) else {}
    required, read = required_keys(schema), _listed(entry, "read")
    messages = []
    for key, cause in sorted(carried.items()):
        reason = _stale(key, cause, required, read, keys)
        if reason:
            messages.append(f"{tool}: carried field {key} {reason}")
    return messages


def problems(schemas: dict[str, Any], review: dict[str, Any], source: Tree) -> list[str]:
    """Name every tool without a review entry and every unproven required field."""
    found = proven(source)
    messages = []
    for tool, schema in sorted(schemas.items()):
        if tool not in review:
            messages.append(
                f"{tool}: no entry in automation_output_schema_proofs.json; read its handler "
                "and add one, listing under read the required fields you confirmed"
            )
            continue
        keys = found[tool][1] if tool in found else set()
        messages += stale_carried(tool, schema, review[tool], keys)
        for key in sorted(unproven(tool, schema, found.get(tool), review[tool])):
            messages.append(
                f"{tool}: {key} is required but not written on every success path; make it "
                "optional or list it under read after checking the handler"
            )
    return messages


def carried_count(review: dict[str, Any]) -> int:
    """How many required fields are still accepted without a proof or a reading."""
    return sum(len(_listed(entry, "carried")) for entry in review.values())


def relax(schema: Any, keep: set[str]) -> Any:
    """Return the schema with every required field outside keep made optional."""
    if isinstance(schema, list):
        return [relax(item, keep) for item in schema]
    if not isinstance(schema, dict):
        return schema
    result = dict(schema)
    if "required" in result:
        result["required"] = [key for key in result["required"] if key in keep]
    if "properties" in result:
        result["properties"] = {
            key: relax(value, keep) for key, value in result["properties"].items()
        }
    for word in ("items", "oneOf"):
        if word in result:
            result[word] = relax(result[word], keep)
    return result


def apply_relax(schemas: dict[str, Any], review: dict[str, Any], source: Tree) -> int:
    """Make unproven required fields optional, write both files, return the change count."""
    found = proven(source)
    changed = 0
    for tool, schema in sorted(schemas.items()):
        entry = review.setdefault(tool, {"read": []})
        drop = unproven(tool, schema, found.get(tool), entry)
        changed += len(drop)
        schemas[tool] = relax(schema, required_keys(schema) - drop)
        entry["handler"] = found[tool][0] if tool in found else None
    SCHEMAS.write_text(json.dumps(schemas, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    REVIEW.write_text(json.dumps(review, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return changed


def main() -> int:
    """Check required fields, or with --relax apply the rule to the schema file."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--relax", action="store_true")
    parser.add_argument(
        "--compile-commands",
        type=Path,
        default=default_database(ROOT),
        help="compile_commands.json of a build of this checkout, for clang's call resolution",
    )
    parser.add_argument("--jobs", type=int, default=4, help="clang processes at once")
    args = parser.parse_args()
    schemas = json.loads(SCHEMAS.read_text(encoding="utf-8"))
    review = json.loads(REVIEW.read_text(encoding="utf-8")) if REVIEW.exists() else {}
    database = args.compile_commands if clang_available(args.compile_commands) else None
    source = tree(sources(), database, args.jobs)
    resolution = f"clang AST ({len(source.index.clang)} call sites)" if database else "source text"
    print(f"schema required: calls resolved by {resolution}")
    if args.relax:
        print(f"schema required: {apply_relax(schemas, review, source)} required flags dropped")
        return 0
    messages = problems(schemas, review, source)
    for message in messages:
        print(f"schema required: {message}")
    print(
        f"schema required: {len(schemas)} schemas, {len(messages)} problems, "
        f"{carried_count(review)} carried fields still to review"
    )
    return 1 if messages else 0


if __name__ == "__main__":
    sys.exit(main())
