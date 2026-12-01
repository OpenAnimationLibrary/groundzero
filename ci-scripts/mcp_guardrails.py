"""Keep MCP implementation changes free of planning and agent review artifacts."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path, PurePosixPath

from mcp_live_rules import live_rule_violations

# Source files that run inside a read-only scene host process.
SCENE_HOST_SOURCES = (
    "toonz/sources/toonz/automation_scene_host.cpp",
    "toonz/sources/toonz/automation_scene_content.cpp",
    "toonz/sources/toonz/automation_scene_source.cpp",
    "toonz/sources/toonz/automation_scene_inventory.cpp",
    # The import plan and job run in the host; the job writes its package only
    # through writeVerifiedPackage.
    "toonz/sources/toonz/automation_import.cpp",
    "toonz/sources/toonz/automation_import_job.cpp",
)
# Native calls a scene host must never make: they bind or load through the
# editor's project roots, discard load errors, write files, or create stage
# objects on a read path.
SCENE_HOST_DENYLIST = {
    r"\bToonzScene::load\b|\bscene(?:->|\.)load\s*\(": "ToonzScene::load",
    r"\bloadNoResources\s*\(": "ToonzScene::loadNoResources",
    r"\bloadResources\s*\(": "ToonzScene::loadResources",
    r"\bloadSceneProject\s*\(": "TProjectManager::loadSceneProject",
    r"\bgetProjectRoots\s*\(": "TProjectManager::getProjectRoots",
    r"\bcreateSandboxIfNeeded\s*\(": "TProjectManager::createSandboxIfNeeded",
    r"(?:->|\.|::)save(?:Copy|Palette|AsDefault|Data)?\s*\(": "a native save",
    r"\bgetStageObject\s*\([^;]*,\s*true\s*\)": "getStageObject(id, true)",
}


def scene_host_violations(root: Path) -> list[tuple[str, int, str]]:
    """Find denylisted native calls in the scene host sources, ignoring comments.

    Comments are dropped line by line, then each pattern is searched across the
    whole file, so a call split over several lines is still found.
    """
    found = []
    for name in SCENE_HOST_SOURCES:
        path = root / name
        if not path.is_file():
            found.append((name, 0, "the scene host source is missing"))
            continue
        lines = path.read_text(encoding="utf-8").splitlines()
        code = "\n".join(line.split("//", 1)[0] for line in lines)
        for pattern, call in SCENE_HOST_DENYLIST.items():
            for match in re.finditer(pattern, code):
                found.append((name, code.count("\n", 0, match.start()) + 1, call))
    return found


# QJsonObject::take(key) in Qt 5.15.2, the Windows build's Qt, moves the value out before it
# detaches, so it empties the value in every copy that shares the object (fixed in later 5.15
# releases, which macOS and Linux use). The automation sources read the value and remove the key.
JSON_TAKE = re.compile(r"\.take\(\s*(?:\"|u\"|QString|QLatin1String|QStringLiteral)")


def json_take_violations(root: Path) -> list[tuple[str, int, str]]:
    """Find QJsonObject::take calls by key in the automation sources, ignoring comments."""
    found = []
    folder = root / "toonz/sources/toonz"
    paths = sorted(folder.glob("automation*.cpp")) + sorted(folder.glob("automation*.h"))
    paths += sorted((folder / "tests").glob("automation*.cpp"))
    for path in paths:
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        for number, line in enumerate(lines, 1):
            if JSON_TAKE.search(line.split("//", 1)[0]):
                found.append((path.relative_to(root).as_posix(), number, "QJsonObject::take"))
    return found


def source_rule_violations(root: Path) -> list[tuple[str, int, str]]:
    """Annotate and return every source rule broken: scene host calls, live rules, take()."""
    violations = scene_host_violations(root)
    for filename, line, call in violations:
        print(
            f"::error file={filename},line={line},title=Scene host denylist::"
            f"A scene host must not call {call}"
        )
    live = live_rule_violations(root)
    for filename, line, what in live:
        print(f"::error file={filename},line={line},title=Live core rule::{what}")
    violations += live
    taken = json_take_violations(root)
    for filename, line, _call in taken:
        print(
            f"::error file={filename},line={line},title=QJsonObject::take::"
            "Qt 5.15.2's take() changes every shared copy; read the value, then remove the key"
        )
    return violations + taken


def main() -> int:
    """Check the proposal diff against its base, and the scene host sources' calls."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", required=True, help="Trusted base commit or branch")
    args = parser.parse_args()
    root = Path(
        subprocess.run(
            ["git", "rev-parse", "--show-toplevel"], check=True, stdout=subprocess.PIPE, text=True
        ).stdout.strip()
    )
    violations = source_rule_violations(root)
    diff = subprocess.run(
        ["git", "diff", "--name-only", "--diff-filter=AMR", "-z", f"{args.base}...HEAD", "--"],
        check=True,
        stdout=subprocess.PIPE,
    )
    filenames = diff.stdout.decode("utf-8").split("\0")
    changes_mcp = any(
        name.startswith(("tools/mcp/", "ci-scripts/mcp_")) or "/automation_" in name
        for name in filenames
    )
    if not changes_mcp:
        return int(bool(violations))
    forbidden = []
    for filename in filenames:
        if not filename:
            continue
        path = PurePosixPath(filename)
        directories = {part.lower() for part in path.parts[:-1]}
        planning_path = any(
            re.search(r"(^|[-_.])(plans?|planning|reviews?)([-_.]|$)", part, re.IGNORECASE)
            for part in path.parts
        )
        if directories.intersection({".agents", ".codex"}) or planning_path:
            forbidden.append(filename)
    for filename in forbidden:
        print(
            f"::error file={filename},title=MCP proposal scope::"
            "Keep planning and agent review artifacts outside the implementation diff"
        )
    return int(bool(forbidden or violations))


if __name__ == "__main__":
    sys.exit(main())
