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
run one of several definitions proves only the keys all of them write. A value chosen by a
condition (`auto result = meta ? A() : B();`) has the keys both choices write. A field of a row
or of a nested object is proven by the functions that build that object (mcp_schema_rows): the
handler may call a row builder from a loop or under a condition, because every row has what
the builder writes on every one of its returns. Fields listed under
`carried` were proven only while calls were resolved by name alone (into `if (...) {` blocks
and same-named functions of other files); they are accepted, and counted, until a reviewer
reads the handler and moves them to `read` or makes them optional.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from collections.abc import Callable, Iterator
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from mcp_schema_cases import awaiting_count, promote, stale_cases
from mcp_schema_keys import CALL, HANDLER, ROOT, SCHEMAS, SOURCES, WRITTEN, sources
from mcp_schema_rows import Walk, conditional, expression_end, required_paths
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
VALUE = re.compile(r"\breturn\b|(?<![=!<>+\-*/%&|^])=(?!=)")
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
    walk: Walk | None = None


def tree(texts: dict[Path, str], database: Path | None = None, jobs: int = 4) -> Tree:
    """Index the sources; with a compile database and clang, take clang's call resolution."""
    files = [(text, masked(text)) for text in texts.values()]
    index = SourceIndex([code for _text, code in files])
    if database is not None:
        index.clang = clang_calls(index, list(texts), database, jobs)
    source = Tree(files, index)
    source.walk = Walk(
        index,
        [text for text, _code in files],
        lambda item: unconditional(source, item),
        lambda item, origin: definite_before(source, item, origin),
    )
    return source


def definite_before(
    source: Tree, definition: Definition, origin: int
) -> Callable[[int, int], bool]:
    """Return the test for a write that has run by a later position on every path from origin.

    A write counts when it comes first, no condition opened after origin holds it without
    also holding the later position, and its statement does not start with a condition.
    """
    _text, code = source.files[definition.file]
    spans = [
        span for span in control_spans(code, definition.start, definition.end) if span[0] > origin
    ]

    def definite(position: int, later: int) -> bool:
        inside = any(
            opened < position < closed and not opened < later < closed for opened, closed in spans
        )
        return position < later and not inside and not guarded(code, origin, position)

    return definite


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
    keys |= chosen_keys(source, definition, plain)
    if depth > 0:
        for call in CALL.finditer(code, start, end):
            if plain(call.start()):
                targets = source.index.resolve(
                    definition.file, call.start(1), call.group(1), definition
                )
                keys |= intersection(unconditional(source, item, depth - 1) for item in targets)
    source.cache[cache_key] = keys
    return keys


def chosen_keys(source: Tree, definition: Definition, plain: Callable[[int], bool]) -> set[str]:
    """Return the keys of a value chosen by a condition: what both of its choices carry.

    `auto result = meta ? A() : B();` and `return flag ? A() : B();` run one of the two calls,
    so the object has the keys that both of them write on every path.
    """
    code = source.files[definition.file][1]
    keys: set[str] = set()
    for mark in VALUE.finditer(code, definition.start, definition.end):
        stop = expression_end(code, mark.end(), definition.end)
        if conditional(code, mark.end(), stop) and plain(mark.start()) and source.walk:
            keys |= source.walk.expression_keys(definition, mark.end(), stop) or set()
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


Found = tuple[str, set[str], list[Definition]]


def proven(source: Tree) -> dict[str, Found]:
    """Map each tool with a handler entry to its handler, its unconditional keys and its code."""
    result = {}
    for tool, handler, targets in handlers(source):
        if tool not in result:
            keys = intersection(unconditional(source, item) for item in targets)
            result[tool] = (handler, keys, targets)
    return result


def nested(source: Tree, schema: Any, found: Found | None) -> set[str]:
    """Return the required fields of rows and nested objects that their builders always write."""
    if found is None or source.walk is None:
        return set()
    return {
        key
        for key, paths in required_paths(schema).items()
        if key not in found[1] and source.walk.proves(found[2], key, paths)
    }


CAUSES = frozenset(
    {"if_block", "cross_file_name", "lambda_or_virtual", "not_written", "conditional"}
)


def _listed(entry: Any, word: str) -> set[str]:
    return set(entry.get(word, [])) if isinstance(entry, dict) else set()


def written(source: Tree, schema: Any, found: Found | None) -> set[str]:
    """Return the fields a tool's handler and the builders of its rows write on every path."""
    if found is None:
        return set()
    return found[1] | nested(source, schema, found)


def unproven(schema: Any, keys: set[str], entry: Any) -> set[str]:
    """Return the required fields of one tool that neither the tooling nor a reader proved.

    Fields under `carried` were counted as proven only while calls were resolved by name; they
    are accepted until a reviewer moves them to `read` or makes them optional.
    """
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
        keys = written(source, schema, found.get(tool))
        messages += stale_carried(tool, schema, review[tool], keys)
        messages += stale_cases(tool, review[tool])
        for key in sorted(unproven(schema, keys, review[tool])):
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
        drop = unproven(schema, written(source, schema, found.get(tool)), entry)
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
        "--promote-cases",
        action="store_true",
        help="after the acceptance layer ran green: move fields with a proven_by case to read",
    )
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
    if args.promote_cases:
        moved = promote(review)
        REVIEW.write_text(json.dumps(review, indent=2) + "\n", encoding="utf-8")
        print(f"schema required: {len(moved)} carried fields moved to read: {', '.join(moved)}")
        return 0
    messages = problems(schemas, review, source)
    for message in messages:
        print(f"schema required: {message}")
    print(
        f"schema required: {len(schemas)} schemas, {len(messages)} problems, "
        f"{carried_count(review)} carried fields still to review, "
        f"{awaiting_count(review)} of them awaiting the run of their case"
    )
    return 1 if messages else 0


if __name__ == "__main__":
    sys.exit(main())
