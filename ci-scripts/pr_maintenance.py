"""Recognise maintenance changes that need tool checks rather than native builds.

An unknown path or semantic change falls back to native qualification. This is a
small allowlist, not a file-extension rule: runtime dependencies, scripts and
workflow commands remain build-affecting changes.
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
from pathlib import Path

DEV_TOOLS = frozenset({"oxfmt", "oxlint", "vitest"})
ROUTING_FILES = frozenset(
    {
        ".github/workflows/pr_checks.yml",
        "ci-scripts/pr_maintenance.py",
        "ci-scripts/tests/test_pr_maintenance.py",
    }
)
DEV_FAMILY = re.compile(r"(?:oxfmt|oxlint|vitest)@|@(?:oxfmt|oxlint|vitest)/")
ACTION_PIN = re.compile(
    r"^(\s*(?:-\s+)?uses:\s+[^\s@]+)@[0-9a-f]{40}(?:\s+#\s+v[\w.+-]+)?\s*$",
    re.MULTILINE,
)
RECORDER_CACHE = re.compile(
    r"(?m)^(\s*key: otdev-recorder-windows-2025-x64)"
    r"(?:-msys2-\d+\.\d+\.\d+)?"
    r"(-\$\{\{ hashFiles\('\.github/ot-dev/recorder/build-ffmpeg\.sh'\) \}\})$"
)


def workflow_execution(text: str) -> str:
    """Keep commands and inputs, dropping only scheduling metadata and comments.

    Track step indentation and literal blocks so a similarly named input, env
    value or line in a shell script cannot disappear as scheduling metadata.
    """
    kept: list[str] = []
    jobs = False
    steps_indent: int | None = None
    step_indent: int | None = None
    scalar_indent: int | None = None
    ignored_indent: int | None = None
    for line in text.splitlines(keepends=True):
        stripped = line.strip()
        indent = len(line) - len(line.lstrip())
        if scalar_indent is not None:
            if not stripped or indent > scalar_indent:
                line = line.replace(
                    "(inputs.baseline_only || github.event_name == 'push')",
                    "inputs.baseline_only",
                ).replace(
                    "(github.event_name == 'push' || inputs.baseline_only)",
                    "inputs.baseline_only",
                )
                kept.append(line)
                continue
            scalar_indent = None
        if ignored_indent is not None:
            if not stripped or indent > ignored_indent:
                continue
            ignored_indent = None
        if stripped.startswith("#"):
            continue
        if stripped and indent == 0:
            jobs = stripped == "jobs:"
        step = re.match(r"^(\s*)-\s+\w[\w-]*:", line)
        if steps_indent is not None and stripped:
            if step and len(step.group(1)) in {steps_indent, steps_indent + 2}:
                step_indent = len(step.group(1)) + 2
            elif indent <= steps_indent:
                steps_indent = step_indent = None
        if jobs and stripped == "steps:":
            steps_indent = indent
            step_indent = None
        field = re.match(r"^\s*(if|timeout-minutes):", line)
        if jobs and field and (indent == 4 or indent == step_indent):
            ignored_indent = indent
            continue
        scalar = re.match(r"^(\s*)(-\s+)?[\w-]+:\s*[|>][-+]?\s*$", line)
        if scalar:
            scalar_indent = len(scalar.group(1)) + (len(scalar.group(2)) if scalar.group(2) else 0)
        line = line.replace(
            "(inputs.baseline_only || github.event_name == 'push')", "inputs.baseline_only"
        ).replace(
            "(github.event_name == 'push' || inputs.baseline_only)", "inputs.baseline_only"
        )
        kept.append(line)
    return "".join(kept)


def workflow_shape(text: str) -> str:
    """Ignore orchestration, immutable action pins and the recorder cache version."""
    return RECORDER_CACHE.sub(r"\1\2", ACTION_PIN.sub(r"\1@PIN", workflow_execution(text)))


def dev_tools_only(before: str, after: str) -> bool:
    """Keep the runtime, scripts and every non-allowlisted dependency identical."""
    old, new = json.loads(before), json.loads(after)
    for name in DEV_TOOLS:
        left = old.get("devDependencies", {}).pop(name, None)
        right = new.get("devDependencies", {}).pop(name, None)
        if not isinstance(left, str) or not isinstance(right, str):
            return False
        # A major update needs a deliberate review of the qualification path.
        if not re.fullmatch(r"\d+\.\d+\.\d+", left) or not re.fullmatch(
            r"\d+\.\d+\.\d+", right
        ):
            return False
        if left.split(".")[0] != right.split(".")[0]:
            return False
    return old == new


def lock_shape(text: str) -> str:
    """Remove only allowlisted dev-tool records from the existing pnpm lock format.

    All other records, including shared transitive dependencies and the pnpm
    bootstrap document, still compare byte for byte. A frozen install validates
    that the surviving lock is consistent with package.json.
    """
    result: list[str] = []
    section = ""
    dev = False
    omitted = False
    for line in text.splitlines(keepends=True):
        if line and not line[0].isspace() and not line.startswith("#"):
            section = line.strip().removesuffix(":")
            dev = False
            omitted = False
        if section in {"packages", "snapshots"}:
            record = re.match(r"^  (\S.*):(?:\s.*)?$", line)
            if record:
                key = record.group(1).strip("'\"")
                omitted = DEV_FAMILY.match(key) is not None
        elif section == "importers":
            if re.match(r"^    \S", line):
                dev = line.strip() == "devDependencies:"
                omitted = False
            record = re.match(r"^      ([^:]+):\s*$", line)
            if record:
                omitted = dev and record.group(1).strip("'\"") in DEV_TOOLS
        if not omitted:
            result.append(line)
    return "".join(result)


def dependabot_shape(text: str) -> str:
    """Allow the existing adapter's Node 22 types constraint, and comments."""
    text = re.sub(r"(?m)^\s*#.*\n", "", text)
    return text.replace(
        '    ignore:\n      - dependency-name: "@types/node"\n'
        '        versions: [">=23"]\n',
        "",
    )


def documentation(path: str) -> bool:
    """Plain documentation needs no adapter or native build."""
    return Path(path).suffix.lower() in {".md", ".rst"}


def qualifies(changes: dict[str, tuple[str | None, str | None]]) -> bool:
    """Return true only when every changed file is recognised maintenance.

    Routing changes are validated by focused fixtures and workflow lint. They
    cannot make a mixed pull request cheap: every other changed path is checked.
    """
    if not changes:
        return False
    for path, (before, after) in changes.items():
        if documentation(path) or path in ROUTING_FILES:
            continue
        if before is None or after is None:
            return False
        if path == "tools/mcp/package.json":
            if not dev_tools_only(before, after):
                return False
        elif path == "tools/mcp/pnpm-lock.yaml":
            if lock_shape(before) != lock_shape(after):
                return False
        elif path == ".github/dependabot.yml":
            if dependabot_shape(before) != dependabot_shape(after):
                return False
        elif re.fullmatch(r"\.github/workflows/[^/]+\.yml", path):
            if workflow_shape(before) != workflow_shape(after):
                return False
        else:
            return False
    return True


def scope(changes: dict[str, tuple[str | None, str | None]]) -> dict[str, bool]:
    """Choose the cheap lane and whether it needs adapter dependency checks."""
    try:
        maintenance = qualifies(changes)
    except (ValueError, TypeError, KeyError):
        maintenance = False
    return {
        "maintenance": maintenance,
        "docs": maintenance and all(documentation(path) for path in changes),
        "tooling": maintenance
        and any(path in {"tools/mcp/package.json", "tools/mcp/pnpm-lock.yaml"} for path in changes),
    }


def git(*args: str) -> str:
    return subprocess.check_output(["git", *args], text=True)


def source(ref: str, path: str) -> str | None:
    result = subprocess.run(
        ["git", "show", f"{ref}:{path}"], capture_output=True, text=True,
        encoding="utf-8", errors="replace", check=False
    )
    return result.stdout if result.returncode == 0 else None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base")
    parser.add_argument("head")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    # Compare the PR delta, including deletions and both sides of renames.
    base = git("merge-base", args.base, args.head).strip()
    paths = git("diff", "--name-only", "--no-renames", base, args.head).splitlines()
    changes = {path: (source(base, path), source(args.head, path)) for path in paths}
    output = "".join(
        f"{name}={str(value).lower()}\n" for name, value in scope(changes).items()
    )
    print(output, end="")
    if args.output:
        with args.output.open("a", encoding="utf-8") as stream:
            stream.write(output)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
