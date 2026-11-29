"""What the release bill of materials knows about one component, and how a licence is checked.

A component is a program or library the archive ships: its name, version, licence (an SPDX
expression), a source, the files of the archive it accounts for and the licence texts that go
into NOTICES. A component with no licence the script knows is an error, never a blank:
every problem of a run is collected and reported together, so one run names everything to fix.
"""

from __future__ import annotations

import re
from collections.abc import Iterable
from dataclasses import dataclass, field
from pathlib import Path

# SPDX identifiers the release accepts. Reading a new component's licence text and adding its
# identifier here is the way to accept it; a licence that is not listed stops the package.
LICENSES = frozenset(
    {
        "0BSD",
        "Apache-2.0",
        "BSD-2-Clause",
        "BSD-2-Clause-Patent",
        "BSD-2-Clause-Views",
        "BSD-3-Clause",
        "BSD-3-Clause-Open-MPI",
        "BSL-1.0",
        "FTL",
        "GFDL-1.3-only",
        "GPL-2.0-only",
        "GPL-2.0-or-later",
        "GPL-3.0-only",
        "GPL-3.0-or-later",
        "IJG",
        "ISC",
        "LGPL-2.0-or-later",
        "LGPL-2.1-only",
        "LGPL-2.1-or-later",
        "LGPL-3.0-only",
        "LGPL-3.0-or-later",
        "MIT",
        "MPL-2.0",
        "OFL-1.1-no-RFN",
        "Zlib",
        "libpng-2.0",
        "libtiff",
    }
)
EXCEPTIONS = frozenset({"GCC-exception-3.1", "LLVM-exception"})
CUSTOM_PREFIX = "LicenseRef-"
OPERATORS = frozenset({"AND", "OR", "WITH"})
TOKEN = re.compile(r"\(|\)|[A-Za-z0-9.+:-]+")
LICENSE_FILE = re.compile(r"^(licen[sc]e|copying|copyright|notice|unlicense)", re.IGNORECASE)
MAX_TEXT_BYTES = 1 << 20
FALLBACK_TEXTS = Path(__file__).resolve().parent / "release_licenses"


class SbomError(RuntimeError):
    """The bill of materials cannot be made; the message lists every problem found."""


@dataclass(frozen=True)
class Component:
    """One thing the archive ships.

    Attributes:
        name: The component's name.
        version: The version that is in the archive.
        license: An SPDX licence expression.
        source: Where the component's source comes from, a URL.
        kind: "application", "library" or "framework".
        purl: A package URL, when the ecosystem has one.
        files: Archive files (relative to the application folder) the component accounts for.
        texts: (file label, content) of each licence text for NOTICES.
        hashes: (algorithm, lowercase hex) of the source distribution.
        linkage: "dynamic" for a native library the archive holds as files, "static" for code
            compiled into others; empty for programs and packages.
        notes: Paragraphs NOTICES prints under the component's source: where it is in the
            archive and how the application uses it, for the components a licence obliges to.
    """

    name: str
    version: str
    license: str
    source: str
    kind: str = "library"
    purl: str = ""
    files: tuple[str, ...] = ()
    texts: tuple[tuple[str, str], ...] = ()
    hashes: tuple[tuple[str, str], ...] = ()
    linkage: str = ""
    notes: tuple[str, ...] = ()

    @property
    def label(self) -> str:
        """Return "name version", how problems and NOTICES name the component."""
        return f"{self.name} {self.version}"


@dataclass
class Problems:
    """The problems a run found; none of them stops the run until the end."""

    found: list[str] = field(default_factory=list)

    def add(self, message: str) -> None:
        """Record one problem.

        Args:
            message: What is wrong and what to change.
        """
        self.found.append(message)

    def raise_any(self) -> None:
        """Raise SbomError naming every recorded problem, when there is one."""
        if self.found:
            listing = "\n".join(f"  - {message}" for message in self.found)
            raise SbomError(f"{len(self.found)} problem(s) in the bill of materials:\n{listing}")


def license_problem(expression: str) -> str | None:
    """Return why a licence expression is not accepted, or None when it is.

    Args:
        expression: An SPDX licence expression such as "MIT" or "(A OR B) AND C".
    """
    tokens = TOKEN.findall(expression)
    if not tokens or "".join(tokens) != re.sub(r"\s+", "", expression):
        return f"licence {expression!r} is not an SPDX expression"
    previous = ""
    for token in tokens:
        problem = _shape_problem(token, previous) or _name_problem(token, previous)
        if problem:
            return f"licence {expression!r}: {problem}"
        previous = token
    return _ending_problem(tokens, expression)


def _ending_problem(tokens: list[str], expression: str) -> str | None:
    """Return why a licence expression ends wrongly or leaves a bracket open, or None."""
    if tokens[-1] in OPERATORS or tokens[-1] == "(":
        return f"licence {expression!r} ends where an operand is missing"
    if tokens.count("(") != tokens.count(")"):
        return f"licence {expression!r} has unbalanced brackets"
    return None


def _shape_problem(token: str, previous: str) -> str | None:
    """Return why a token cannot follow the previous one in an expression, or None."""
    after_operand = previous not in {"", "(", *OPERATORS}
    if token == ")":
        return None if after_operand else "a bracket closes where an operand is missing"
    if token in OPERATORS:
        return None if after_operand else f"{token} follows something that is not an operand"
    return "an operand follows an operand" if after_operand else None


def _name_problem(token: str, previous: str) -> str | None:
    """Return why a token names an unaccepted licence or exception, or None."""
    if token in {"(", ")"} or token in OPERATORS:
        return None
    if previous == "WITH":
        return None if token in EXCEPTIONS else f"{token!r} is not an accepted exception"
    if token in LICENSES or token.startswith(CUSTOM_PREFIX):
        return None
    return f"{token!r} is not an accepted licence identifier (see LICENSES)"


def is_gpl(expression: str) -> bool:
    """Return whether a licence expression names a GPL licence (not the LGPL).

    Args:
        expression: An SPDX licence expression.
    """
    return any(token.startswith(("GPL-", "AGPL-")) for token in TOKEN.findall(expression))


def is_only_gpl(expression: str) -> bool:
    """Return whether every licence an expression names is a GPL one (not the LGPL).

    A mixed expression ("0BSD AND GPL-2.0-or-later" for a library whose tools are GPL, or a
    "BSD-3-Clause OR GPL-2.0-only" choice) is not: part or all of it is free of the GPL. A GPL
    licence with an exception names the exception too, so it is not "only GPL" either.

    Args:
        expression: An SPDX licence expression.
    """
    operands = [t for t in TOKEN.findall(expression) if t not in OPERATORS and t not in "()"]
    return bool(operands) and all(t.startswith(("GPL-", "AGPL-")) for t in operands)


def read_text(path: Path) -> str:
    """Return a licence text file, decoded as UTF-8 with undecodable bytes replaced.

    Args:
        path: The file; it must not exceed MAX_TEXT_BYTES.
    """
    if path.stat().st_size > MAX_TEXT_BYTES:
        raise SbomError(f"{path.name} is larger than {MAX_TEXT_BYTES} bytes; it is not a licence")
    return path.read_bytes().decode("utf-8", errors="replace").replace("\r\n", "\n")


def license_files(folder: Path) -> list[Path]:
    """Return the licence files at the top of a folder, sorted by name.

    Args:
        folder: A source or install folder.
    """
    if not folder.is_dir():
        return []
    return sorted(p for p in folder.iterdir() if p.is_file() and LICENSE_FILE.match(p.name))


def fallback_text(expression: str) -> tuple[str, str] | None:
    """Return the repository's own copy of the text of a single licence, when it keeps one.

    Args:
        expression: The component's licence expression.
    """
    path = FALLBACK_TEXTS / f"{expression}.txt"
    return (path.name, read_text(path)) if path.is_file() else None


def load_texts(paths: Iterable[Path], root: Path | None = None) -> tuple[tuple[str, str], ...]:
    """Read licence files into (label, content) pairs; the label is relative to root when given.

    Args:
        paths: The files to read.
        root: A folder the labels are made relative to.
    """
    texts = []
    for path in paths:
        label = path.relative_to(root).as_posix() if root else path.name
        texts.append((label, read_text(path)))
    return tuple(texts)


def check_component(component: Component, problems: Problems) -> None:
    """Record every problem of one component: each required field, the licence, its text.

    Args:
        component: The component to check.
        problems: Where the problems go.
    """
    for name in ("name", "version", "license", "source"):
        if not getattr(component, name).strip():
            problems.add(f"{component.label or '(unnamed)'}: no {name}")
    reason = license_problem(component.license) if component.license.strip() else None
    if reason:
        problems.add(f"{component.label}: {reason}")
    if not component.texts:
        problems.add(
            f"{component.label}: no licence text found for {component.license}. Fix: ship the "
            f"text with the component, or add {FALLBACK_TEXTS.name}/<licence>.txt"
        )
