"""Generate and check doc/mcp_fx_exclusions.md: every FX type is admitted or has a reason.

Usage: python3 ci-scripts/mcp_fx_exclusions.py [--root DIR] [--write]

The registered types are the effects the source declares (`FX_PLUGIN_IDENTIFIER`,
`FX_IDENTIFIER` and `FX_IDENTIFIER_IS_HIDDEN` in the files the libraries build). The admitted
types are the rows of the profile table (`automation_fx_family_*.cpp`). Every other registered
type needs a row in `mcp_fx_exclusions.json` (status, reason, source). The script fails when a
registered type has neither, when a row names a type that is admitted or not registered, when
the hidden-plumbing rows differ from the scene content's class table, when the admitted count
differs from the census claim or the table's constant, and when the committed document is not
what the tables generate. `--write` regenerates the document.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

REPOSITORY = Path(__file__).resolve().parent.parent
SOURCES = Path("toonz/sources")
DOCUMENT = Path("doc/mcp_fx_exclusions.md")
LIBRARIES = ("stdfx", "common/tfx", "tnzbase", "toonzlib", "toonz")
REGISTRATION = re.compile(
    r"\b(FX_PLUGIN_IDENTIFIER|FX_IDENTIFIER_IS_HIDDEN|FX_IDENTIFIER)"
    r"\s*\(\s*[A-Za-z0-9_:]+\s*,\s*\"([^\"]+)\"\s*\)"
)
COMMENT = re.compile(r"//[^\n]*|/\*.*?\*/", re.DOTALL)
ROW = re.compile(r"\b(?:Row|AutomationFxTypeProfile)\s*\(\s*\"([^\"]+)\"")
STATUSES = {
    "excluded": "Excluded",
    "deferred": "Deferred",
    "later": "Admitted later",
    "dropped": "Dropped by the owner",
    "internal": "Internal (never created by an agent)",
}
CLASSES = {
    "builtin_admitted": "In the profile table: created, edited and rendered by the tools.",
    "procedure": "In the profile table, a SeExpr program: renders in an editable scene only.",
    "file_resource": "Reads a named file or cache: blocks a read-only scene's render anywhere.",
    "external_code": "Runs a program or plugin: blocks a read-only scene's render anywhere.",
    "internal": "Hidden plumbing the scene builder or the renderer makes: renders as stored.",
    "builtin_other": "Any other native effect: blocks a read-only scene only where it renders.",
}


def strip_comments(text: str) -> str:
    """Return C++ text without its comments."""
    return COMMENT.sub("", text)


def listed_sources(library: Path) -> set[str] | None:
    """The .cpp files a library's CMakeLists names, or None when it has none."""
    path = library / "CMakeLists.txt"
    if not path.exists():
        return None
    return set(re.findall(r"([A-Za-z0-9_./-]+\.cpp)", path.read_text(encoding="utf-8")))


def registered_types(root: Path) -> set[str]:
    """Every effect type the built libraries declare, hidden ones included."""
    found: set[str] = set()
    for name in LIBRARIES:
        library = root / SOURCES / name
        listed = listed_sources(library)
        for path in sorted(library.rglob("*")):
            relative = path.relative_to(library).as_posix()
            if path.suffix not in {".cpp", ".inc"} or relative.startswith("tests/"):
                continue
            if path.suffix == ".cpp" and listed is not None and relative not in listed:
                continue
            text = strip_comments(path.read_text(encoding="utf-8", errors="replace"))
            for kind, identifier in REGISTRATION.findall(text):
                found.add(f"STD_{identifier}" if kind == "FX_PLUGIN_IDENTIFIER" else identifier)
    return found


def admitted_types(root: Path) -> dict[str, str]:
    """Profile table type -> the family file's name, in table order."""
    admitted: dict[str, str] = {}
    folder = root / SOURCES / "toonz"
    for path in sorted(folder.glob("automation_fx_family_*.cpp")):
        family = path.stem.removeprefix("automation_fx_family_")
        for kind in ROW.findall(path.read_text(encoding="utf-8")):
            admitted[kind] = family
    return admitted


def string_list(text: str, anchor: str) -> list[str]:
    """The string literals of the braced list that follows `anchor`."""
    start = text.index(anchor)
    body = text[start : text.index("}", start)]
    return re.findall(r"\"([^\"]+)\"", body)


def class_lists(root: Path) -> tuple[list[str], list[str]]:
    """The file-reading and the hidden-plumbing lists of the scene content class table."""
    path = root / SOURCES / "toonz" / "automation_scene_content.cpp"
    text = strip_comments(path.read_text(encoding="utf-8"))
    files = string_list(text, "static const QStringList files = {")
    internal = string_list(text, 'static const QStringList types = {"affineFx"')
    return files, internal


def census_count(root: Path) -> int:
    """The admitted-type claim of the census."""
    census = json.loads((root / "ci-scripts" / "mcp_census.json").read_text(encoding="utf-8"))
    return int(census["claims"]["fx_builtins"])


def constant_count(root: Path) -> int:
    """kAutomationFxAdmittedTypes of the profile table."""
    text = (root / SOURCES / "toonz" / "automation_fx_profile_types.h").read_text(encoding="utf-8")
    match = re.search(r"kAutomationFxAdmittedTypes\s*=\s*(\d+)", text)
    if match is None:
        raise ValueError("automation_fx_profile_types.h does not define kAutomationFxAdmittedTypes")
    return int(match.group(1))


def load_rows(root: Path) -> list[dict[str, str]]:
    """The reasons table."""
    path = root / "ci-scripts" / "mcp_fx_exclusions.json"
    return json.loads(path.read_text(encoding="utf-8"))


def row_problems(rows: list[dict[str, str]]) -> list[str]:
    """Problems with the rows' own shape: fields, statuses and duplicates."""
    problems = []
    seen: set[str] = set()
    for row in rows:
        kind = row.get("type", "")
        if set(row) != {"type", "status", "reason", "source"}:
            problems.append(f"row {kind!r} must hold exactly type, status, reason and source")
        elif row["status"] not in STATUSES:
            problems.append(f"{kind}: status {row['status']!r} is not one of {sorted(STATUSES)}")
        elif not row["reason"].strip() or not row["source"].strip():
            problems.append(f"{kind}: the reason and the source must not be empty")
        if kind in seen:
            problems.append(f"{kind}: more than one row")
        seen.add(kind)
    return problems


def coverage_problems(
    registered: set[str], admitted: dict[str, str], rows: list[dict[str, str]]
) -> list[str]:
    """Registered types without a decision, and rows that contradict the table."""
    named = {row["type"] for row in rows}
    problems = [
        f"{kind}: registered, neither admitted nor listed in mcp_fx_exclusions.json"
        for kind in sorted(registered - set(admitted) - named)
    ]
    problems += [
        f"{kind}: has a row but is admitted; remove the row"
        for kind in sorted(named & set(admitted))
    ]
    problems += [
        f"{kind}: has a row but no source registers it; remove the row"
        for kind in sorted(named - registered - set(admitted))
    ]
    problems += [
        f"{kind}: in the profile table but no source registers it"
        for kind in sorted(set(admitted) - registered)
    ]
    return problems


def table_problems(
    root: Path, admitted: dict[str, str], rows: list[dict[str, str]], internal: list[str]
) -> list[str]:
    """The counts and lists the document repeats must agree with their sources."""
    problems = []
    hidden = sorted(row["type"] for row in rows if row["status"] == "internal")
    if hidden != sorted([*internal, "macroFx"]):
        problems.append(
            f"internal rows {hidden} differ from the class table's plumbing {sorted(internal)}"
            " plus macroFx"
        )
    for name, count in (
        ("census fx_builtins", census_count(root)),
        ("kAutomationFxAdmittedTypes", constant_count(root)),
    ):
        if count != len(admitted):
            problems.append(f"{name} is {count}; the profile table has {len(admitted)} rows")
    return problems


def class_of(kind: str, family: str | None, files: list[str], internal: list[str]) -> str:
    """The admission class the scene content assigns a type."""
    if kind in {"externalProgramFx", "STD_externalProgramFx"}:
        return "external_code"
    if kind in files:
        return "file_resource"
    if family is not None:
        return "procedure" if family == "procedures" else "builtin_admitted"
    return "internal" if kind in internal or kind == "macroFx" else "builtin_other"


def render(
    admitted: dict[str, str], rows: list[dict[str, str]], files: list[str], internal: list[str]
) -> str:
    """The exclusions document."""
    lines = [
        "# FX types the tools do not admit",
        "",
        "Generated by `ci-scripts/mcp_fx_exclusions.py` from the profile table, the scene content",
        "class table and `ci-scripts/mcp_fx_exclusions.json`. Do not edit; run the script with",
        "`--write`. It fails when a registered effect type is neither admitted nor listed here.",
        "",
        f"{len(admitted)} types are admitted; {len(rows)} registered types are not.",
        "",
        "## Admission classes",
        "",
        "| Class | Meaning | Types |",
        "|---|---|---:|",
    ]
    classes = {kind: class_of(kind, family, files, internal) for kind, family in admitted.items()}
    classes.update({row["type"]: class_of(row["type"], None, files, internal) for row in rows})
    for name, meaning in CLASSES.items():
        count = sum(1 for value in classes.values() if value == name)
        lines.append(f"| `{name}` | {meaning} | {count} |")
    lines += ["", "## Admitted types by family", ""]
    families: dict[str, list[str]] = {}
    for kind, family in admitted.items():
        families.setdefault(family, []).append(kind)
    for family, kinds in sorted(families.items()):
        lines.append(f"- **{family}** ({len(kinds)}): " + ", ".join(f"`{kind}`" for kind in kinds))
    for status, title in STATUSES.items():
        chosen = sorted((row for row in rows if row["status"] == status), key=lambda r: r["type"])
        if not chosen:
            continue
        lines += ["", f"## {title} ({len(chosen)})", "", "| Type | Class | Reason | Source |"]
        lines.append("|---|---|---|---|")
        for row in chosen:
            kind = class_of(row["type"], None, files, internal)
            lines.append(f"| `{row['type']}` | `{kind}` | {row['reason']} | {row['source']} |")
    lines += [
        "",
        "## Not in the registry",
        "",
        "Plugin effects and `SHADER_*` effects register at run time and are never admitted;",
        "a scene holding one is `external_code` (FXR-21 or a separate contract).",
        "",
    ]
    return "\n".join(lines)


def check(root: Path, write: bool) -> list[str]:
    """Run every check; with `write`, regenerate the document first."""
    registered = registered_types(root)
    admitted = admitted_types(root)
    rows = load_rows(root)
    files, internal = class_lists(root)
    problems = row_problems(rows)
    if problems:
        return problems
    problems = coverage_problems(registered, admitted, rows)
    problems += table_problems(root, admitted, rows, internal)
    if problems:
        return problems
    text = render(admitted, rows, files, internal)
    path = root / DOCUMENT
    if write:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
    elif not path.exists() or path.read_text(encoding="utf-8") != text:
        problems.append(f"{DOCUMENT} is out of date; run mcp_fx_exclusions.py --write")
    return problems


def main(argv: list[str]) -> int:
    """Entry point; returns the process status."""
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--root", type=Path, default=REPOSITORY)
    parser.add_argument("--write", action="store_true")
    options = parser.parse_args(argv)
    problems = check(options.root, options.write)
    for problem in problems:
        print(problem, file=sys.stderr)
    if not problems:
        print("every registered effect type is admitted or has a reason")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
