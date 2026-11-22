"""Link a carried output field to the acceptance case that reads it, and promote it after a run.

A field the checker cannot follow to its writer stays under `carried` until a reviewer has read
the writer and a case has read the field in the state that writes it. The entry of its tool in
automation_output_schema_proofs.json lists the case under `proven_by` (field to
`module.function`, the module a file of ci-scripts). The check only confirms that the case still
exists and that its field is still carried; it proves nothing. After the acceptance layer has
run those cases green, `mcp_schema_required.py --promote-cases` moves every such field from
`carried` to `read` and drops its `proven_by` entry. A case that failed is removed from
`proven_by` first, and its field stays carried.
"""

from __future__ import annotations

import re
from pathlib import Path
from typing import Any

CASES = Path(__file__).resolve().parent
REFERENCE = re.compile(r"([a-z][a-z0-9_]*)\.([A-Za-z_][A-Za-z0-9_]*)")


def case_exists(reference: str, directory: Path = CASES) -> bool:
    """Whether `module.function` names an acceptance case of a file in the directory."""
    found = REFERENCE.fullmatch(reference)
    if found is None:
        return False
    module, function = found.groups()
    path = directory / f"{module}.py"
    if not path.is_file():
        return False
    pattern = rf"^@acceptance_case[^\n]*\ndef {function}\("
    return re.search(pattern, path.read_text(encoding="utf-8"), re.MULTILINE) is not None


def stale_cases(tool: str, entry: Any, directory: Path = CASES) -> list[str]:
    """Name each `proven_by` entry whose field is not carried or whose case does not exist."""
    if not isinstance(entry, dict):
        return []
    carried = entry.get("carried", {})
    messages = []
    for field, reference in sorted(entry.get("proven_by", {}).items()):
        if field not in carried:
            messages.append(f"{tool}: proven_by names {field}, which is not carried; remove it")
        elif not case_exists(reference, directory):
            messages.append(f"{tool}: the case {reference} for {field} does not exist")
    return messages


def awaiting_count(review: dict[str, Any]) -> int:
    """How many carried fields name a case the close has yet to run."""
    return sum(len(entry.get("proven_by", {})) for entry in review.values())


def promote(review: dict[str, Any]) -> list[str]:
    """Move every field with a `proven_by` case from `carried` to `read`; name what moved."""
    moved = []
    for tool, entry in sorted(review.items()):
        for field in sorted(entry.pop("proven_by", {})):
            if entry.get("carried", {}).pop(field, None) is not None:
                entry.setdefault("read", []).append(field)
                moved.append(f"{tool}.{field}")
        entry["read"] = sorted(entry.get("read", []))
        if not entry.get("carried", True):
            del entry["carried"]
    return moved
