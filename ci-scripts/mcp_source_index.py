"""Resolve the function a call in the worker's sources runs, by structure rather than by name.

The schema checks follow a handler into the functions it calls. A name alone does not say
which function that is: common names (`toJson`, `front`, `measure`) are defined in many files,
and a call inside a condition (`if (list.front().node >= 0) {`) looks like a definition to a
text pattern. This module indexes the function definitions of every source by their place in
the code: namespace (anonymous ones included), class, `static`, and the body's braces, counted
outside string literals and comments. A call is resolved the way the compiler looks it up, as
far as the text shows: a method of the caller's own class first (for an unqualified call), then
a definition in the caller's own file, then one in the caller's namespace or an enclosing one,
then any other definition the caller can see. A definition in an anonymous namespace or a
`static` one is visible only in its own file; a member call (`x.f()`, `p->f()`) resolves only
to methods and a qualified call (`A::f()`) only to definitions under `A`. When several
definitions remain at the first tier that has any, the call resolves to all of them and a
check counts only what they all do.

With clang and a compile database of this checkout (`compile_commands.json`, written by the
CMake option CMAKE_EXPORT_COMPILE_COMMANDS), `ClangCalls` reads the calls clang itself resolved
(`clang -Xclang -ast-dump=json`), and those call sites use clang's answer instead.
"""

from __future__ import annotations

import json
import os
import re
import shlex
import shutil
import subprocess
import sys
from collections.abc import Iterable, Iterator
from concurrent.futures import ProcessPoolExecutor
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

TOKENS = re.compile(r"[{};()]")
STRING = re.compile(
    r'R"\((?:.|\n)*?\)"|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])\'|//[^\n]*|/\*(?:.|\n)*?\*/'
)
NAMESPACE = re.compile(r"(?:inline\s+)?namespace\s*([\w:]*)\s*")
RECORD = re.compile(r"(?:class|struct|union)\s+(?:\[\[[^\]]*\]\]\s*)?(\w+)[^()]*")
ENUM = re.compile(r"enum\b")
NAME = re.compile(r"((?:~?\w+\s*::\s*)*(?:operator\s*(?:\(\)|[^\s\w(]+)|~?\w+))\s*\(")
DIRECTIVE = re.compile(r"(?m)^[ \t]*#.*$")
ACCESS = re.compile(r"\b(?:public|private|protected)\s*:(?!:)")
ASSIGNMENT = re.compile(r"(?<![=!<>])=(?!=)")
QUALIFIER = re.compile(r"((?:\w+\s*::\s*)+)$")
BASE = re.compile(
    r"(?:public|protected|private)?\s*(?:virtual\s+)?([\w:]+)\s*(?:<[^{]*?>)?\s*(?:,|$)"
)
RECEIVER = re.compile(r"\b(\w+)\s*(?:\.|->)\s*$")
NOT_TYPES = frozenset({"auto", "const", "return", "else", "case", "delete", "new", "throw"})
NOT_NAMES = frozenset(
    {"if", "for", "while", "switch", "return", "sizeof", "decltype", "alignas", "alignof",
     "noexcept", "static_assert", "catch", "throw", "new", "delete", "case"}
)  # fmt: skip
CLANG_FILTER = "GroundzeroAutomation"
FUNCTION_KINDS = frozenset(
    {"FunctionDecl", "CXXMethodDecl", "CXXConstructorDecl", "CXXDestructorDecl",
     "CXXConversionDecl"}
)  # fmt: skip


def masked(text: str) -> str:
    """Blank string and character literals and comments, keeping offsets, so braces are code."""
    return STRING.sub(lambda match: " " * len(match.group(0)), text)


@dataclass(frozen=True)
class Definition:
    """One function definition: where it lives and the span of its body.

    Attributes:
        name: The unqualified name.
        owner: The classes it belongs to and the qualifiers it was defined with (`A::f`).
        namespace: The namespaces around it, "" for an anonymous one.
        internal: Visible only in its own file (anonymous namespace or `static`).
        file: The index of its file.
        head: The offset where its declaration starts (return type, name, parameters).
        start: The offset just after the body's opening brace.
        end: The offset of the body's closing brace.
    """

    name: str
    owner: tuple[str, ...]
    namespace: tuple[str, ...]
    internal: bool
    file: int
    head: int
    start: int
    end: int


@dataclass
class _Skip:
    """A brace block whose inside holds no definitions: a body or a data initializer."""

    definition: Definition | None
    depth: int = 0
    keep_statement: bool = False


@dataclass
class _Scanner:
    """Walks one file's masked code and records its definitions and namespace spans."""

    code: str
    file: int
    stack: list[tuple[str, tuple[str, ...], int]] = field(default_factory=list)
    skip: _Skip | None = None
    statement: int = 0
    paren: int = 0
    definitions: list[Definition] = field(default_factory=list)
    namespaces: list[tuple[int, int, tuple[str, ...]]] = field(default_factory=list)
    bases: dict[str, set[str]] = field(default_factory=dict)

    def run(self) -> None:
        for match in TOKENS.finditer(self.code):
            if self.skip is not None:
                self._inside(match.group(), match.start())
            else:
                self._outside(match.group(), match.start())

    def _inside(self, char: str, index: int) -> None:
        skip = self.skip
        assert skip is not None
        if char == "{":
            skip.depth += 1
        elif char == "}" and skip.depth:
            skip.depth -= 1
        elif char == "}":
            if skip.definition is not None:
                start = skip.definition.start
                self.definitions.append(_with_span(skip.definition, start, index))
            if not skip.keep_statement:
                self.statement = index + 1
            self.skip = None

    def _outside(self, char: str, index: int) -> None:
        if char in "()":
            self.paren = max(0, self.paren + (1 if char == "(" else -1))
        elif char == ";" and not self.paren:
            self.statement = index + 1
        elif char == "{":
            self._open(index)
        elif char == "}" and self.stack:
            kind, names, start = self.stack.pop()
            if kind == "namespace":
                self.namespaces.append((start, index, self._namespace() + names))
            self.statement = index + 1

    def _open(self, index: int) -> None:
        text = DIRECTIVE.sub("", self.code[self.statement : index])
        text = _without_template(ACCESS.sub("", text)).strip()
        if self.paren:
            self.skip = _Skip(None, keep_statement=True)
            return
        namespace = NAMESPACE.fullmatch(text)
        if namespace is not None or text == "extern":
            names = tuple(namespace.group(1).split("::")) if namespace else ()
            self.stack.append(("namespace", names, index + 1))
            self.statement = index + 1
            return
        record = RECORD.match(text)
        if record is not None and not ENUM.match(text):
            self.stack.append(("class", (record.group(1),), index + 1))
            inherited = text.partition(":")[2]
            self.bases.setdefault(record.group(1), set()).update(
                name.split("::")[-1] for name in BASE.findall(inherited)
            )
            self.statement = index + 1
            return
        self.skip = self._function(text, index)

    def _function(self, text: str, index: int) -> _Skip:
        found = _function_name(text)
        if found is None:
            return _Skip(None)
        qualifiers, name, rest = found
        if rest.lstrip().startswith(":") and re.search(r"[\w>]\s*$", rest):
            # A member's brace initializer in a constructor's initializer list.
            return _Skip(None, keep_statement=True)
        namespace = self._namespace()
        static = re.match(r"static\b", text) is not None and not self._owner()
        definition = Definition(
            name=name,
            owner=self._owner() + qualifiers,
            namespace=namespace,
            internal=static or "" in namespace,
            file=self.file,
            head=self.statement,
            start=index + 1,
            end=index + 1,
        )
        return _Skip(definition)

    def _namespace(self) -> tuple[str, ...]:
        names: tuple[str, ...] = ()
        for kind, parts, _start in self.stack:
            if kind == "namespace":
                names += parts
        return names

    def _owner(self) -> tuple[str, ...]:
        return tuple(parts[0] for kind, parts, _start in self.stack if kind == "class")


def _with_span(definition: Definition, start: int, end: int) -> Definition:
    return Definition(
        definition.name,
        definition.owner,
        definition.namespace,
        definition.internal,
        definition.file,
        definition.head,
        start,
        end,
    )


def _without_template(text: str) -> str:
    """Drop a leading `template <...>` from a declaration's text."""
    stripped = text.lstrip()
    if not stripped.startswith("template"):
        return text
    depth = 0
    for index, char in enumerate(stripped):
        depth += {"<": 1, ">": -1}.get(char, 0)
        if char == ">" and depth == 0:
            return stripped[index + 1 :]
    return text


def _angles(text: str) -> int:
    text = text.replace("->", "")
    return text.count("<") - text.count(">")


def _function_name(text: str) -> tuple[tuple[str, ...], str, str] | None:
    """The qualifiers, name and text after the parameters of the function `text` declares."""
    for match in NAME.finditer(text):
        prefix = text[: match.start()]
        if _angles(prefix) != 0:
            continue
        if ASSIGNMENT.search(prefix):
            return None
        parts = tuple(part.strip() for part in match.group(1).split("::"))
        if parts[-1] in NOT_NAMES:
            return None
        return parts[:-1], parts[-1], text[_closing(text, match.end() - 1) + 1 :]
    return None


def _closing(text: str, opening: int) -> int:
    depth = 0
    for index in range(opening, len(text)):
        depth += {"(": 1, ")": -1}.get(text[index], 0)
        if depth == 0:
            return index
    return len(text) - 1


def call_site(code: str, position: int) -> tuple[bool, tuple[str, ...]]:
    """Whether the call whose name starts at position is a member call, and its qualifiers."""
    before = code[max(0, position - 200) : position].rstrip()
    member = before.endswith((".", "->"))
    qualified = QUALIFIER.search(before)
    if qualified is None:
        return member, ()
    parts = tuple(part.strip() for part in qualified.group(1).split("::") if part.strip())
    return member, parts


class SourceIndex:
    """The function definitions of a set of sources and the call resolution over them."""

    def __init__(self, codes: list[str]) -> None:
        """Index the definitions of each masked source text.

        Args:
            codes: Source texts with string literals and comments blanked, offsets kept.
        """
        self.codes = codes
        self.definitions: list[Definition] = []
        self.namespaces: list[list[tuple[int, int, tuple[str, ...]]]] = []
        self.bases: dict[str, set[str]] = {}
        for file, code in enumerate(codes):
            scanner = _Scanner(code, file)
            scanner.run()
            self.definitions += scanner.definitions
            self.namespaces.append(scanner.namespaces)
            for name, bases in scanner.bases.items():
                self.bases.setdefault(name, set()).update(bases)
        self.by_name: dict[str, list[Definition]] = {}
        self.by_start: dict[tuple[int, int], Definition] = {}
        self.by_file: list[list[Definition]] = [[] for _code in codes]
        for definition in self.definitions:
            self.by_name.setdefault(definition.name, []).append(definition)
            self.by_start[(definition.file, definition.start)] = definition
            self.by_file[definition.file].append(definition)
        self.clang: dict[tuple[int, int], list[Definition]] = {}

    def enclosing(self, file: int, position: int) -> Definition | None:
        """The innermost definition whose body holds position."""
        found = None
        for definition in self.by_file[file]:
            if definition.start <= position <= definition.end:
                if found is None or definition.start > found.start:
                    found = definition
        return found

    def namespace_at(self, file: int, position: int) -> tuple[str, ...]:
        """The namespaces around a position."""
        inside = [span for span in self.namespaces[file] if span[0] <= position <= span[1]]
        return max(inside, key=lambda span: span[0])[2] if inside else ()

    def resolve(
        self, file: int, position: int, name: str, caller: Definition | None = None
    ) -> list[Definition]:
        """The definitions a call or reference to name at position can run.

        Args:
            file: The index of the file holding the call.
            position: The offset of the called name.
            name: The called name, unqualified.
            caller: The definition holding the call, when the caller knows it.
        """
        if (file, position) in self.clang:
            return self.clang[(file, position)]
        member, qualifier = call_site(self.codes[file], position)
        caller = caller or self.enclosing(file, position)
        namespace = caller.namespace if caller else self.namespace_at(file, position)
        candidates = [
            item for item in self.by_name.get(name, []) if not item.internal or item.file == file
        ]
        if qualifier:
            candidates = [
                item for item in candidates if qualifier[-1] in item.owner + item.namespace
            ]
        if member:
            candidates = self._receiver_methods(file, position, caller, candidates)
        own_class = caller.owner if caller and not member and not qualifier else ()
        return _nearest(candidates, file, namespace, own_class)

    def _receiver_methods(
        self, file: int, position: int, caller: Definition | None, candidates: list[Definition]
    ) -> list[Definition]:
        """The methods a member call can run; those of the receiver's class when it is known."""
        methods = [item for item in candidates if item.owner]
        kind = self.receiver_type(file, position, caller)
        if kind is None:
            return methods
        # A virtual call runs the class's method or a subclass's override; a receiver of a
        # class no source defines a method for (QJsonArray::append) runs none of them.
        classes = self.subclasses(kind)
        return [item for item in methods if item.owner[-1:] and item.owner[-1] in classes]

    def subclasses(self, kind: str) -> set[str]:
        """The class and every class the sources derive from it, directly or not."""
        found = {kind}
        grew = True
        while grew:
            more = {name for name, bases in self.bases.items() if bases & found} - found
            found |= more
            grew = bool(more)
        return found

    def receiver_type(self, file: int, position: int, caller: Definition | None) -> str | None:
        """The class of the object a member call at position is made on, when the text says.

        A named object takes the type of its last declaration in the caller (parameters
        included); a call's result takes the return type of the function it runs.
        """
        code = self.codes[file]
        before = code[max(0, position - 200) : position].rstrip()
        before = before.removesuffix(".").removesuffix("->").rstrip()
        if caller is None or not before:
            return None
        if before.endswith(")"):
            opening = _opening(code, code.rfind(")", 0, position))
            window = max(0, opening - 100)
            called = re.search(r"(\w+)\s*$", code[window:opening])
            if called is None:
                return None
            targets = self.resolve(file, window + called.start(1), called.group(1), caller)
            return self.return_type(targets[0]) if len(targets) == 1 else None
        receiver = re.search(r"(\w+)$", before)
        if receiver is None or before[: receiver.start()].rstrip().endswith((".", "->", "::")):
            # A member of another object (`baked.report.f()`): its type is not declared here.
            return None
        return _declared_type(code, receiver.group(1), caller.head, position)

    def return_type(self, definition: Definition) -> str | None:
        """The class a function returns, as its declaration spells it."""
        code = self.codes[definition.file]
        head = code[definition.head : definition.start]
        name = re.escape(definition.name)
        found = re.search(
            rf"\b(\w+)\s*(?:<[^;(){{}}]*>)?\s*[&*]*\s*(?:\w+\s*::\s*)*{name}\s*\(", head
        )
        if found is None or found.group(1) in NOT_TYPES:
            return None
        return found.group(1)


def _declared_type(code: str, name: str, begin: int, end: int) -> str | None:
    """The type the last declaration of name between begin and end gives it."""
    declared = re.compile(
        rf"\b(\w+)\s*(?:<[^;(){{}}]*>)?\s*(?:const\s*)?[&*]*\s*\b{re.escape(name)}\s*[;,)=({{]"
    )
    types = [match.group(1) for match in declared.finditer(code, begin, end)]
    types = [item for item in types if item not in NOT_TYPES]
    return types[-1] if types else None


def _opening(code: str, close: int) -> int:
    depth = 0
    for index in range(close, max(-1, close - 2000), -1):
        depth += {")": 1, "(": -1}.get(code[index], 0)
        if depth == 0:
            return index
    return close


def _nearest(
    candidates: list[Definition], file: int, namespace: tuple[str, ...], owner: tuple[str, ...]
) -> list[Definition]:
    for tier in _tiers(candidates, file, namespace, owner):
        if tier:
            return tier
    return []


def _tiers(
    candidates: list[Definition], file: int, namespace: tuple[str, ...], owner: tuple[str, ...]
) -> Iterator[list[Definition]]:
    if owner:
        yield [item for item in candidates if item.owner[-1:] == owner[-1:]]
    yield [item for item in candidates if item.file == file]
    scope = namespace
    while scope:
        yield [item for item in candidates if _named(item.namespace) == _named(scope)]
        scope = scope[:-1]
    yield candidates


def _named(namespace: tuple[str, ...]) -> tuple[str, ...]:
    return tuple(part for part in namespace if part)


# ---------------------------------------------------------------------- clang


@dataclass
class _Unit:
    """What one translation unit's AST says: its definitions and the targets of its calls."""

    definitions: list[tuple[str, int]] = field(default_factory=list)
    calls: list[tuple[int, str]] = field(default_factory=list)
    names: dict[str, str] = field(default_factory=dict)


@dataclass
class _Walk:
    """Walks one AST dump, following the file each printed location belongs to."""

    main: str
    unit: _Unit = field(default_factory=_Unit)
    file: str = ""

    def location(self, loc: Any) -> int | None:
        """Read one printed location; its offset when it is in the main file."""
        if not isinstance(loc, dict):
            return None
        if "spellingLoc" in loc:
            self.location(loc["spellingLoc"])
            return self.location(loc.get("expansionLoc"))
        self.file = loc.get("file", self.file)
        offset = loc.get("offset")
        return offset if offset is not None and self.file == self.main else None

    def node(self, node: dict[str, Any], function: str | None) -> None:
        """Record one node and its children; function is the key of a parent definition."""
        self.location(node.get("loc"))
        span = node.get("range", {})
        begin = self.location(span.get("begin"))
        # An expression's range ends at the referenced name (`f` of `ns::f`, `g` of `x.g`).
        end = self.location(span.get("end"))
        kind = node.get("kind")
        if kind == "CompoundStmt" and function is not None and begin is not None:
            self.unit.definitions.append((function, begin))
        self._reference(node, end)
        mangled = node.get("mangledName") if kind in FUNCTION_KINDS else None
        if mangled is not None:
            self.unit.names[node["id"]] = _linkage_key(mangled, self.main)
        for child in node.get("inner", []):
            self.node(child, self.unit.names.get(node["id"]) if mangled else None)

    def _reference(self, node: dict[str, Any], offset: int | None) -> None:
        kind = node.get("kind")
        target = None
        if kind == "DeclRefExpr" and node.get("referencedDecl", {}).get("kind") in FUNCTION_KINDS:
            target = node["referencedDecl"]["id"]
        elif kind == "MemberExpr":
            target = node.get("referencedMemberDecl")
        if target is not None and offset is not None:
            self.unit.calls.append((offset, target))


def _linkage_key(mangled: str, main: str) -> str:
    """A key naming one function across units; internal functions are keyed by their unit."""
    internal = mangled.startswith(("__ZL", "_ZL")) or "_GLOBAL__N" in mangled
    return f"{main}|{mangled}" if internal else mangled


def _objects(text: str) -> Iterator[Any]:
    decoder = json.JSONDecoder()
    index = 0
    while True:
        while index < len(text) and text[index].isspace():
            index += 1
        if index >= len(text):
            return
        value, index = decoder.raw_decode(text, index)
        yield value


def _command(entry: dict[str, Any], source: Path) -> list[str]:
    """The compile command of a database entry, turned into an AST dump of source."""
    arguments = entry.get("arguments") or shlex.split(entry["command"])
    command: list[str] = []
    skip = False
    for argument in arguments:
        if skip:
            skip = False
        elif argument in ("-o", "-MF", "-MT", "-MQ"):
            skip = True
        elif argument in ("-c", "-MD", "-MMD") or argument.endswith("ccache"):
            continue
        elif Path(argument).name == source.name:
            command.append(str(source))
        else:
            command.append(argument)
    dump = ["-Xclang", "-ast-dump=json", "-Xclang", f"-ast-dump-filter={CLANG_FILTER}"]
    return [*command, "-fsyntax-only", *dump]


def _unit(job: tuple[list[str], str, str]) -> _Unit:
    command, directory, main = job
    result = subprocess.run(command, cwd=directory, capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(
            f"clang could not parse {main}: {result.stderr.strip()[:800]}; give a compile "
            "database of this checkout, or run without one to resolve calls by text"
        )
    walk = _Walk(main)
    sys.setrecursionlimit(max(sys.getrecursionlimit(), 20000))
    for value in _objects(result.stdout):
        walk.node(value, None)
    return walk.unit


def clang_available(database: Path | None) -> bool:
    """Whether clang and a compile database are both present."""
    return database is not None and database.is_file() and shutil.which("clang") is not None


def clang_calls(
    index: SourceIndex, paths: list[Path], database: Path, jobs: int
) -> dict[tuple[int, int], list[Definition]]:
    """Map each call site clang resolved to the definitions it runs.

    A call clang resolved to a function outside the worker's namespace maps to no definition,
    so a library call (`QList::front`) never borrows a same-named worker function. A call to a
    worker function without a body (a pure virtual method, whose overriders clang does not
    name) or with a body the text index did not find is left to the text resolver.

    Args:
        index: The text index of the same sources, in the same order as paths.
        paths: The source files.
        database: compile_commands.json of a build of this checkout.
        jobs: How many clang processes run at once.
    """
    entries = {Path(entry["file"]).name: entry for entry in json.loads(database.read_text())}
    missing = [path.name for path in paths if path.name not in entries]
    if missing:
        raise RuntimeError(f"{database} has no compile command for {', '.join(missing[:5])}")
    work = [
        (_command(entries[path.name], path), entries[path.name]["directory"], str(path))
        for path in paths
    ]
    with ProcessPoolExecutor(max_workers=jobs) as pool:
        units = list(pool.map(_unit, work))
    return _resolved(index, paths, units)


def _resolved(
    index: SourceIndex, paths: list[Path], units: list[_Unit]
) -> dict[tuple[int, int], list[Definition]]:
    bodies: dict[str, Definition] = {}
    for file, unit in enumerate(units):
        offsets = _characters(paths[file])
        for key, begin in unit.definitions:
            found = index.by_start.get((file, offsets(begin) + 1))
            if found is not None:
                bodies[key] = found
    calls: dict[tuple[int, int], list[Definition]] = {}
    for file, unit in enumerate(units):
        offsets = _characters(paths[file])
        for offset, target in unit.calls:
            key = unit.names.get(target)
            if key in bodies:
                calls[(file, offsets(offset))] = [bodies[key]]
            elif key is None:
                calls[(file, offsets(offset))] = []
    return calls


def _characters(path: Path) -> Any:
    """A function from a byte offset of the file to its character offset."""
    data = path.read_bytes()
    if data.isascii():
        return lambda offset: offset
    starts = [index for index in range(len(data)) if (data[index] & 0xC0) != 0x80]
    position = {byte: character for character, byte in enumerate(starts)}
    return lambda offset: position.get(offset, offset)


def default_database(root: Path) -> Path | None:
    """The compile database named by MCP_COMPILE_COMMANDS, or one at the checkout's root."""
    named = os.environ.get("MCP_COMPILE_COMMANDS")
    if named:
        return Path(named)
    for candidate in (root / "compile_commands.json", root / "build" / "compile_commands.json"):
        if candidate.is_file():
            return candidate
    return None


def intersection(sets: Iterable[set[str]]) -> set[str]:
    """What every set holds; nothing for no sets."""
    result: set[str] | None = None
    for item in sets:
        result = set(item) if result is None else result & item
    return result or set()
