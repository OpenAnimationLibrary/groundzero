"""Check the live core's static rules: live edits never use the editor's current context.

Rule R-X3 of the W4 live core contract: no `automation_live_*.cpp` file other than the session
file and the busy probe reads the editor's current selection, frame, column, object, level,
tool, palette, FX or the clipboard. Notifications (`notify*Changed`) stay allowed. A second
rule: `TUndoManager::skip` has no caller outside `common/tcore/tundo.cpp`, because a callback
that calls it would let one undo or redo run into the next entry.

Usage: python3 ci-scripts/mcp_live_rules.py [--root DIR]
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

LIVE_SOURCES = "toonz/sources/toonz"
# The session tools read and set the current context on purpose; the busy probe reads the
# tool and the current sheet to refuse while the person works.
CONTEXT_ALLOWED = {"automation_live_session.cpp", "automation_live_startup.cpp"}
CONTEXT_DENYLIST = {
    r"\bgetCurrentSelection\s*\(": "the current selection",
    r"\bgetCurrentFrame\s*\(": "the current frame",
    r"\bgetCurrentColumn\s*\(": "the current column",
    r"\bgetCurrentObject\s*\(": "the current object",
    r"\bgetCurrentLevel\s*\(": "the current level",
    r"\bgetCurrentTool\s*\(": "the current tool",
    r"\bgetCurrentPalette\s*\(": "the current palette",
    r"\bgetCurrentFx\s*\(\s*\)\s*->\s*getFx\s*\(": "the current FX",
    r"\bclipboard\s*\(": "the clipboard",
}
# The one place an exception to R-X3 is granted: file name -> handle getters that file may call
# only as the receiver of a notification, as in `getCurrentPalette()->notifyPaletteChanged()`.
# Each entry needs an adopted contract amendment. None is granted yet.
NOTIFY_ONLY: dict[str, frozenset[str]] = {}
NOTIFY_CALL = re.compile(r"\s*\)\s*->\s*notify\w*\s*\(")
GETTER = re.compile(r"getCurrent\w+")
SKIP_CALL = r"\bmanager\s*\(\s*\)\s*->\s*skip\s*\(|\bTUndoManager\s*::\s*skip\s*\("
SKIP_OWNER = "toonz/sources/common/tcore/tundo.cpp"


def code_of(path: Path) -> str:
    """Return a C++ file's text with line comments dropped, keeping line numbers."""
    lines = path.read_text(encoding="utf-8").splitlines()
    return "\n".join(line.split("//", 1)[0] for line in lines)


def line_of(code: str, offset: int) -> int:
    """Return the 1-based line number of an offset into a text."""
    return code.count("\n", 0, offset) + 1


def notify_only(file_name: str, code: str, match: re.Match[str], allowed: dict) -> bool:
    """Whether one match is a granted notification-only use of a current handle."""
    getter = GETTER.search(match.group(0))
    granted = allowed.get(file_name, frozenset())
    return bool(getter and getter.group(0) in granted and NOTIFY_CALL.match(code, match.end()))


def context_violations(
    root: Path, allowed: dict[str, frozenset[str]] | None = None
) -> list[tuple[str, int, str]]:
    """Find live sources that read the editor's current context (R-X3).

    Args:
        root: The repository root.
        allowed: Notification-only exceptions; NOTIFY_ONLY when not given.
    """
    grants = NOTIFY_ONLY if allowed is None else allowed
    found = []
    for path in sorted((root / LIVE_SOURCES).glob("automation_live_*.cpp")):
        if path.name in CONTEXT_ALLOWED:
            continue
        code = code_of(path)
        name = path.relative_to(root).as_posix()
        for pattern, what in CONTEXT_DENYLIST.items():
            for match in re.finditer(pattern, code):
                if notify_only(path.name, code, match, grants):
                    continue
                message = f"A live edit file reads {what}; take it as an explicit argument"
                found.append((name, line_of(code, match.start()), message))
    return found


def skip_violations(root: Path) -> list[tuple[str, int, str]]:
    """Find callers of TUndoManager::skip outside the undo manager itself."""
    found = []
    for path in sorted((root / "toonz/sources").rglob("*.cpp")):
        name = path.relative_to(root).as_posix()
        if name == SKIP_OWNER:
            continue
        try:
            code = code_of(path)
        except UnicodeDecodeError:
            continue
        for match in re.finditer(SKIP_CALL, code):
            message = "TUndoManager::skip lets one undo or redo run into the next entry"
            found.append((name, line_of(code, match.start()), message))
    return found


def live_rule_violations(root: Path) -> list[tuple[str, int, str]]:
    """Every live core static rule violation under a repository root."""
    return context_violations(root) + skip_violations(root)


def main() -> int:
    """Print one annotation per violation; exit 1 when there is any."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    violations = live_rule_violations(args.root)
    for filename, line, what in violations:
        print(f"::error file={filename},line={line},title=Live core rule::{what}")
    return int(bool(violations))


if __name__ == "__main__":
    sys.exit(main())
