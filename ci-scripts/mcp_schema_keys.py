"""Check the worker's output schemas against the result keys its handlers write.

Every property an output schema names must be a key some automation source writes into a
JSON object; a name no handler writes is a typo or a removed field. `--report` also lists,
per tool, the keys its handler and the functions it calls in the same file write that the
tool's schema does not name, for a reviewer to place or dismiss. Calls are resolved by the
structure of the sources (mcp_source_index), not by name alone.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Any

from mcp_source_index import Definition, SourceIndex, masked

ROOT = Path(__file__).resolve().parents[1]
SOURCES = ROOT / "toonz" / "sources" / "toonz"
SCHEMAS = SOURCES / "automation_output_schemas.json"
ADAPTER = ROOT / "tools" / "mcp" / "src"
ADAPTER_KEY = re.compile(r"\b([a-z][a-z0-9]*_[a-z0-9_]+):\s")
KEY = r'"([a-z_][a-z0-9_]*)"'
WRITTEN = re.compile(rf"\{{\s*{KEY}\s*,|insert\(\s*{KEY}\s*,|\[\s*{KEY}\s*\]\s*=|{KEY}\s*:(?!:)")
HANDLER = re.compile(r'\{\s*"([a-z_]+(?:\.[a-z_]+)+)"\s*,\s*([A-Za-z_][A-Za-z0-9_:]*)\s*\}')
CALL = re.compile(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*\(")


def schema_keys(schema: Any) -> set[str]:
    """Return every property name a schema names, at any depth."""
    if isinstance(schema, list):
        return set().union(*(schema_keys(item) for item in schema))
    if not isinstance(schema, dict):
        return set()
    keys = set(schema.get("properties", {}))
    for nested in schema.get("properties", {}).values():
        keys |= schema_keys(nested)
    for word in ("items", "oneOf"):
        keys |= schema_keys(schema.get(word))
    return keys


def written_keys(text: str) -> set[str]:
    """Return the keys a source text writes into JSON objects, in code or embedded JSON."""
    return {next(group for group in match.groups() if group) for match in WRITTEN.finditer(text)}


def sources() -> dict[Path, str]:
    """Read every automation source file, in name order."""
    return {
        path: path.read_text(encoding="utf-8") for path in sorted(SOURCES.glob("automation_*.cpp"))
    }


def adapter_keys() -> set[str]:
    """Return the snake_case keys the adapter writes into results it answers itself."""
    keys: set[str] = set()
    for path in ADAPTER.glob("*.ts"):
        if not path.name.endswith(".test.ts"):
            keys |= set(ADAPTER_KEY.findall(path.read_text(encoding="utf-8")))
    return keys


def unemitted(schemas: dict[str, Any], texts: dict[Path, str]) -> list[str]:
    """Name every schema property that no automation source or adapter answer writes."""
    written = set().union(*(written_keys(text) for text in texts.values())) | adapter_keys()
    return [
        f"{tool}: the output schema names {key}, which no automation source writes; "
        "remove it from automation_output_schemas.json or fix its name"
        for tool, schema in sorted(schemas.items())
        for key in sorted(schema_keys(schema) - written)
    ]


def handler_keys(index: SourceIndex, texts: list[str], definition: Definition) -> set[str]:
    """Return the keys a handler and the functions it calls in its own file write."""
    file, code = definition.file, index.codes[definition.file]
    keys = written_keys(texts[file][definition.start : definition.end])
    for call in CALL.finditer(code, definition.start, definition.end):
        for target in index.resolve(file, call.start(1), call.group(1), definition):
            if target.file == file and target != definition:
                keys |= written_keys(texts[file][target.start : target.end])
    return keys


def unlisted(schemas: dict[str, Any], texts: dict[Path, str]) -> dict[str, list[str]]:
    """Map each tool to the keys its handler writes that its schema does not name."""
    contents = list(texts.values())
    index = SourceIndex([masked(text) for text in contents])
    report: dict[str, list[str]] = {}
    for file, text in enumerate(contents):
        for match in HANDLER.finditer(text):
            tool, handler = match.group(1), match.group(2)
            if tool not in schemas:
                continue
            name = handler.split("::")[-1]
            position = match.start(2) + len(handler) - len(name)
            written = set().union(
                *(
                    handler_keys(index, contents, item)
                    for item in index.resolve(file, position, name)
                )
            )
            missing = written - schema_keys(schemas[tool])
            if missing:
                report[tool] = sorted(missing)
    return report


def main() -> int:
    """Check, or with --report also list, schema keys against handler keys."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--report", action="store_true")
    args = parser.parse_args()
    schemas = json.loads(SCHEMAS.read_text(encoding="utf-8"))
    texts = sources()
    problems = unemitted(schemas, texts)
    for problem in problems:
        print(f"schema keys: {problem}")
    if args.report:
        print(json.dumps(unlisted(schemas, texts), indent=1))
    print(f"schema keys: {len(schemas)} schemas, {len(problems)} problems")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
