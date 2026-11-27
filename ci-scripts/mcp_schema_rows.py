"""Follow a required field nested in a result to the code that builds the object holding it.

`mcp_schema_required` proves a field the handler writes on every path. A field of a row
(`channels[].unit`) or of a nested object is not written by the handler: a function builds the
row, and the handler calls it from a loop or under a condition. The field is still on every
row, because the builder writes it on every path. This module follows the schema path of such a
field to its builders, the way the code assembles the result:

- the property `name` of an object is found where a function writes `"name"`, and its value is
  one call, a variable, an object literal, a `QJsonArray{...}`, or a conditional of those;
- a variable is what it was declared with (an object variable also keeps the keys later written
  into it outside a condition, less the keys removed) or, for an array, the values appended;
- an array's elements are the values its builder appends.

A builder writes a key on every path when each of its `return` statements carries it. The field
is proven when the builders of every place the schema requires it write it. Anything the walk
cannot follow (a chained call, an array filled by a helper, a literal built from a loop) proves
nothing, and the field is required only when a reviewer lists it under `read`.
"""

from __future__ import annotations

import re
from collections.abc import Callable
from dataclasses import dataclass, replace
from typing import Any, NamedTuple

from mcp_source_index import Definition, SourceIndex

Chain = tuple[str, ...]
KeysOf = Callable[[Definition], set[str]]
Definite = Callable[[Definition, int], Callable[[int, int], bool]]
LITERAL = "<literal>"
CALLEE = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
SINGLE_CALL = re.compile(r"(?:[A-Za-z_]\w*\s*(?:::|\.|->)\s*)*([A-Za-z_]\w*)\s*\(")
APPEND = re.compile(r"\b([A-Za-z_]\w*)\s*\.\s*(?:append|push_back|prepend|emplace_back)\s*\(")
RETURN = re.compile(r"\breturn\b")
LAMBDA = re.compile(r"\]\s*(?:\([^()]*\))?\s*(?:mutable\s*)?(?:->\s*[\w:<>&\s]+)?$")
EMPTY = re.compile(r"QJsonValue\s*\(\s*\)|QJsonArray\s*(?:\(\s*\)|\{\s*\})|-?[\d.]+|true|false")
IDENTIFIER = re.compile(r"[A-Za-z_]\w*")
COMPUTED = re.compile(r"insert\(\s*[A-Za-z_]\w*\s*,\s*|\[\s*[A-Za-z_]\w*\s*\]\s*=\s*")
MEMBER = re.compile(r"(?:[A-Za-z_]\w*\s*(?:\.|->)\s*)+([A-Za-z_]\w*)")
WRAPPER = re.compile(r"(?:QJsonValue|QJsonObject|QJsonArray|std::move)\s*\(")
NOT_A_VALUE = frozenset({"QJsonValue", "QJsonObject", "QJsonArray", "QString", "int", "double"})
SAFE_CALLEES = frozenset(
    {"insert", "append", "push_back", "prepend", "emplace_back", "QJsonValue", "QJsonObject",
     "QJsonArray", "move", "size", "isEmpty", "count", "for", "if", "while", "switch", "return"}
)  # fmt: skip
DEPTH = 3


def required_paths(schema: Any, chain: Chain = ()) -> dict[str, list[Chain]]:
    """Map each required field name to the schema paths that require it.

    A path lists the property names above the field, `[]` for array elements and `|` for one
    alternative of a `oneOf`.
    """
    found: dict[str, list[Chain]] = {}
    children: list[tuple[Any, Chain]] = []
    if isinstance(schema, list):
        children = [(item, (*chain, "|")) for item in schema]
    elif isinstance(schema, dict):
        for key in schema.get("required", []):
            found.setdefault(key, []).append(chain)
        children = [
            (nested, (*chain, name)) for name, nested in schema.get("properties", {}).items()
        ]
        if "items" in schema:
            children.append((schema["items"], (*chain, "[]")))
        if "oneOf" in schema:
            children.append((schema["oneOf"], chain))
    for nested, where in children:
        for key, wheres in required_paths(nested, where).items():
            found.setdefault(key, []).extend(wheres)
    return found


def expression_end(code: str, start: int, limit: int) -> int:
    """Where the expression starting at start ends: a comma, semicolon or closer of its own."""
    depth = 0
    for index in range(start, limit):
        char = code[index]
        if char in "([{":
            depth += 1
        elif char in ")]}":
            if depth == 0:
                return index
            depth -= 1
        elif char in ",;" and depth == 0:
            return index
    return limit


def closing(code: str, opening: int, limit: int) -> int:
    """The offset of the bracket that closes the one at opening, or limit."""
    pairs = {"(": ")", "{": "}", "[": "]"}
    depth = 0
    for index in range(opening, limit):
        if code[index] == code[opening]:
            depth += 1
        elif code[index] == pairs[code[opening]]:
            depth -= 1
            if depth == 0:
                return index
    return limit


def conditional(code: str, start: int, end: int) -> tuple[int, int] | None:
    """The `?` and `:` of a conditional expression that spans start to end, at its top level."""
    depth, question = 0, -1
    for index in range(start, end):
        char = code[index]
        if char in "([{":
            depth += 1
        elif char in ")]}":
            depth -= 1
        elif depth == 0 and char == "?" and question < 0:
            question = index
        elif (
            depth == 0 and char == ":" and question >= 0 and "::" not in code[index - 1 : index + 2]
        ):
            return question, index
    return None


def split_items(code: str, start: int, end: int) -> list[tuple[int, int]]:
    """The comma separated items between start and end, at their top level."""
    items, depth, begin = [], 0, start
    for index in range(start, end):
        char = code[index]
        depth += 1 if char in "([{" else -1 if char in ")]}" else 0
        if char == "," and depth == 0:
            items.append((begin, index))
            begin = index + 1
    return [*items, (begin, end)]


class Producer(NamedTuple):
    """Code that builds one object: a function or a literal, and the keys a variable adds.

    Attributes:
        code: The function, or the object literal as a span of its function.
        plus: Keys written into the variable that holds the object, outside any condition.
        minus: Keys removed from that variable.
        scope: The function holding the variable, searched for the writes that fill it.
    """

    code: Definition
    plus: frozenset[str] = frozenset()
    minus: frozenset[str] = frozenset()
    scope: Definition | None = None


@dataclass
class Value:
    """What an expression holds: the objects it builds, as elements when it is an array."""

    producers: list[Producer]
    array: bool = False


class Walk:
    """The builders of nested values over one indexed source tree."""

    def __init__(
        self, index: SourceIndex, texts: list[str], keys_of: KeysOf, definite: Definite
    ) -> None:
        """Bind the index, the source texts, the unconditional keys and the write-order test.

        Args:
            index: The call resolution over the masked sources.
            texts: The sources with their string literals.
            keys_of: The keys a function writes outside any condition.
            definite: For a function and the offset of a variable's declaration, the test for
                whether a write at one offset has run by another offset on every path from the
                declaration to it.
        """
        self.index = index
        self.texts = texts
        self.keys_of = keys_of
        self.definite = definite
        self.reach: dict[tuple[Definition, int], list[Definition]] = {}
        self.shapes: dict[Definition, frozenset[str]] = {}
        self.active: set[tuple[Definition, int, int]] = set()

    def code(self, definition: Definition) -> str:
        """The masked source of a definition's file."""
        return self.index.codes[definition.file]

    def reachable(self, definition: Definition, depth: int = DEPTH) -> list[Definition]:
        """The function itself and every function it calls, at any place, to depth levels."""
        if (definition, depth) in self.reach:
            return self.reach[(definition, depth)]
        found = [definition]
        self.reach[(definition, depth)] = found
        if depth > 0:
            for call in CALLEE.finditer(self.code(definition), definition.start, definition.end):
                for target in self.index.resolve(
                    definition.file, call.start(1), call.group(1), definition
                ):
                    found += [
                        item for item in self.reachable(target, depth - 1) if item not in found
                    ]
        return found

    def shape(self, definition: Definition) -> frozenset[str]:
        """The keys an object built by a function or literal always has."""
        if definition in self.shapes:
            return self.shapes[definition]
        self.shapes[definition] = frozenset()
        if definition.name == LITERAL:
            keys = self.literal_keys(definition)
        else:
            keys = self.returned_keys(definition)
        self.shapes[definition] = keys
        return keys

    def literal_keys(self, literal: Definition) -> frozenset[str]:
        """The keys at the top level of an object literal (`{{"a", 1}, {"b", 2}}`)."""
        text, code = self.texts[literal.file], self.code(literal)
        found = set()
        for match in re.finditer(
            r'\{\s*"([a-z_][a-z0-9_]*)"\s*,', text[literal.start : literal.end]
        ):
            before = code[literal.start : literal.start + match.start()]
            if before.count("{") == before.count("}"):
                found.add(match.group(1))
        return frozenset(found)

    def returns(self, definition: Definition) -> list[tuple[int, int]]:
        """The spans of the expressions a function returns, leaving out its lambdas' returns."""
        code, skipped = self.code(definition), self.lambda_spans(definition)
        found = []
        for returned in RETURN.finditer(code, definition.start, definition.end):
            if not any(opened < returned.start() < ended for opened, ended in skipped):
                found.append((returned.end(), expression_end(code, returned.end(), definition.end)))
        return found

    def returned_keys(self, definition: Definition) -> frozenset[str]:
        """The keys every `return` of a function carries; the function's own when it has none."""
        spans = self.returns(definition)
        if not spans:
            return frozenset(self.keys_of(definition))
        sets = [self.expression_keys(definition, start, end) for start, end in spans]
        kept = [item for item in sets if item is not None]
        return frozenset(set.intersection(*kept)) if kept else frozenset()

    def lambda_spans(self, definition: Definition) -> list[tuple[int, int]]:
        """The bodies of the lambdas inside a function."""
        code, spans = self.code(definition), []
        for index in range(definition.start, definition.end):
            if code[index] == "{" and LAMBDA.search(
                code[max(definition.start, index - 300) : index].rstrip()
            ):
                spans.append((index, closing(code, index, definition.end)))
        return spans

    def expression_keys(self, definition: Definition, start: int, end: int) -> set[str] | None:
        """The keys an expression's object always has: none when it cannot be told, None when
        the expression holds no object (null, a number, an empty array)."""
        value = self.value(definition, start, end)
        if value is None or value.array:
            return set()
        if not value.producers:
            return None
        return set.intersection(*(set(self.keys(item)) for item in value.producers))

    def keys(self, producer: Producer) -> frozenset[str]:
        """The keys a producer's object always has."""
        return (self.shape(producer.code) | producer.plus) - producer.minus

    def value(self, definition: Definition, start: int, end: int) -> Value | None:
        """The objects an expression builds, or None when the walk cannot tell."""
        where = (definition, start, end)
        if where in self.active:
            return None
        self.active.add(where)
        try:
            return self._value(definition, start, end)
        finally:
            self.active.discard(where)

    def _value(self, definition: Definition, start: int, end: int) -> Value | None:
        code = self.code(definition)
        while start < end and code[start].isspace():
            start += 1
        while end > start and code[end - 1].isspace():
            end -= 1
        text = code[start:end]
        if not text or EMPTY.fullmatch(text):
            return Value([])
        split = conditional(code, start, end)
        if split:
            return self._either(
                self.value(definition, split[0] + 1, split[1]),
                self.value(definition, split[1] + 1, end),
            )
        wrapped = WRAPPER.match(text)
        if wrapped and closing(code, start + wrapped.end() - 1, end) == end - 1:
            return self.value(definition, start + wrapped.end(), end - 1)
        return self._named_value(definition, start, end, text)

    def _named_value(self, definition: Definition, start: int, end: int, text: str) -> Value | None:
        """The objects a variable, a member, a literal or a call holds."""
        member = MEMBER.fullmatch(text)
        if IDENTIFIER.fullmatch(text):
            return self.variable(definition, text, start)
        if member:
            return self.member(definition, member.group(1))
        literal = self._literal(definition, start, end)
        if literal is not None:
            return literal
        targets = self._called(definition, start, end)
        return Value([Producer(item) for item in targets]) if targets else None

    @staticmethod
    def _either(first: Value | None, second: Value | None) -> Value | None:
        if first is None or second is None:
            return None
        if first.producers and second.producers and first.array != second.array:
            return None
        return Value(first.producers + second.producers, first.array or second.array)

    def _literal(self, definition: Definition, start: int, end: int) -> Value | None:
        code = self.code(definition)
        head = re.match(r"(QJsonObject|QJsonArray)?\s*\{", code[start:end])
        if head is None:
            return None
        opening = start + head.end() - 1
        if closing(code, opening, end) != end - 1:
            return None
        if head.group(1) != "QJsonArray":
            literal = replace(
                definition, name=LITERAL, head=opening, start=opening + 1, end=end - 1
            )
            return Value([Producer(literal)])
        found: list[Producer] = []
        for first, last in split_items(code, opening + 1, end - 1):
            item = self.value(definition, first, last)
            if item is None or item.array:
                return None
            found += item.producers
        return Value(found, True)

    def _called(self, definition: Definition, start: int, end: int) -> list[Definition]:
        code = self.code(definition)
        match = SINGLE_CALL.match(code, start, end)
        if match is None or code[closing(code, match.end() - 1, end) + 1 : end].strip():
            return []
        if match.group(1) in NOT_A_VALUE:
            return []
        return self.index.resolve(definition.file, match.start(1), match.group(1), definition)

    def variable(self, definition: Definition, name: str, use: int) -> Value | None:
        """The objects a local variable holds where it is used: what it was declared with and
        has been given since, or what was appended."""
        definition = self.function_of(definition)
        code = self.code(definition)
        declaration = re.compile(
            rf"\b(QJsonObject|QJsonArray|auto|QJsonValue)(?:\s+|\s*&\s*)"
            rf"(?:\w+\s*,\s*)*{name}\b\s*([=;{{(,])"
        )
        found = list(declaration.finditer(code, definition.start, definition.end))
        if len(found) != 1:
            return None if found else self._captured(definition, name)
        kind, terminator, opening = found[0].group(1), found[0].group(2), found[0].end(2)
        assigned = terminator == ";" and kind != "QJsonArray"
        if self.escapes(definition, name, found[0].end(), assigned=assigned):
            return None
        if assigned:
            return self._assigned_variable(definition, name, (found[0].start(), use))
        if kind == "QJsonArray":
            return self._array(definition, name, terminator, opening)
        if terminator == "=":
            end = expression_end(code, opening, definition.end)
            value = self.value(definition, opening, end)
        elif terminator == "{":
            end = closing(code, opening - 1, definition.end) + 1
            value = self.value(definition, opening - 1, end)
        else:
            return None
        if value is None or value.array or not value.producers:
            return value
        return self._with_edits(definition, name, (found[0].start(), use), value)

    def _captured(self, definition: Definition, name: str) -> Value | None:
        """The objects a lambda's init-capture (`[report = build(x)]`) holds, when the lambda's
        definition starts at its capture list (a function's starts at its return type)."""
        code = self.code(definition)
        if code[definition.head] != "[":
            return None
        captures = closing(code, definition.head, definition.start)
        found = list(re.finditer(rf"[\[,]\s*{name}\s*=(?!=)", code[definition.head : captures]))
        if len(found) != 1:
            return None
        begin = definition.head + found[0].end()
        return self.value(definition, begin, expression_end(code, begin, captures))

    def _array(
        self, definition: Definition, name: str, terminator: str, opening: int
    ) -> Value | None:
        """An array variable: what it was declared with, if anything, and what was appended."""
        code = self.code(definition)
        if terminator in ";,":
            return self._filled(definition, name)
        if terminator == "{" and closing(code, opening - 1, definition.end) == opening:
            return self._filled(definition, name)
        if terminator != "=":
            return None
        initial = self.value(definition, opening, expression_end(code, opening, definition.end))
        if initial is None or initial.array:
            return None
        rows = self.elements(initial.producers) if initial.producers else []
        appended = self._filled(definition, name, required=False)
        if rows is None or appended is None:
            return None
        return Value(rows + appended.producers, True)

    def member(self, definition: Definition, name: str) -> Value | None:
        """The objects held by a member of a struct: what the reachable code assigns to it or
        appends to it, when it never leaves through a call that could change it."""
        objects: list[Producer] = []
        rows: list[Producer] = []
        is_array = any(
            re.search(rf"\bQJsonArray\s+(?:\w+\s*,\s*)*{name}\b", text) for text in self.texts
        )
        for code in self.reachable(definition):
            if self.escapes(code, name, code.start, member=True):
                return None
            written = self._assigned(code, name, is_array)
            filled = self._filled(code, name, required=False)
            if written is None or filled is None:
                return None
            objects += written[0]
            rows += written[1] + filled.producers
        if objects and rows:
            return None
        return Value(rows, True) if rows else Value(objects) if objects else None

    def _assigned(
        self, code: Definition, name: str, is_array: bool
    ) -> tuple[list[Producer], list[Producer]] | None:
        """The objects and the rows a function assigns to a member."""
        objects: list[Producer] = []
        rows: list[Producer] = []
        assigned = re.compile(rf"(?<!\w)(?:\w+\s*(?:\.|->)\s*)+{name}\s*=(?!=)")
        for write in assigned.finditer(self.texts[code.file], code.start, code.end):
            end = expression_end(self.code(code), write.end(), code.end)
            value = self.value(code, write.end(), end)
            if value is None:
                return None
            if value.array:
                rows += value.producers
            elif is_array and value.producers:
                inner = self.elements(value.producers)
                if inner is None:
                    return None
                rows += inner
            else:
                objects += value.producers
        return objects, rows

    def _assigned_variable(
        self, definition: Definition, name: str, span: tuple[int, int]
    ) -> Value | None:
        """A variable declared without a value: null, or whatever each assignment gave it."""
        code = self.code(definition)
        values: list[Producer] = []
        for write in re.finditer(rf"(?<![\w.>]){name}\s*=(?!=)", code[span[0] : definition.end]):
            start = span[0] + write.end()
            value = self.value(definition, start, expression_end(code, start, definition.end))
            if value is None or value.array:
                return None
            values += value.producers
        if not values:
            return Value([])
        return self._with_edits(definition, name, span, Value(values))

    def escapes(
        self,
        definition: Definition,
        name: str,
        declared: int,
        member: bool = False,
        assigned: bool = False,
    ) -> bool:
        """Whether a variable is assigned again, handed to a call that may change it, captured
        by a lambda, or loses a key the walk cannot name."""
        code, text = self.code(definition), self.texts[definition.file]
        dynamic = re.compile(rf'\b{name}\s*\.\s*(?:remove|take|erase)\s*\(\s*(?!")')
        if dynamic.search(text, declared, definition.end):
            return True
        before = r"(?<=[.>])" if member else r"(?<![\w.>])"
        for use in re.finditer(rf"{before}{name}\b", code[declared : definition.end]):
            position, after = declared + use.start(), code[declared + use.end() :][:60].lstrip()
            if re.match(r"=(?!=)", after):
                if member or assigned:
                    continue
                return True
            if after.startswith((".", "[", "->")):
                continue
            opener = self._opener(code, position, declared)
            if opener == "[":
                return True
            if opener == "(" and not self._read_only(definition, position, declared):
                return True
        return False

    @staticmethod
    def _opener(code: str, position: int, limit: int) -> str:
        """The nearest bracket opened before position and still open there."""
        depth = {")": 0, "}": 0, "]": 0}
        pairs = {"(": ")", "{": "}", "[": "]"}
        for index in range(position - 1, limit - 1, -1):
            char = code[index]
            if char in depth:
                depth[char] += 1
            elif char in pairs:
                if depth[pairs[char]] == 0:
                    return char
                depth[pairs[char]] -= 1
        return ""

    def _callee(self, code: str, position: int, limit: int) -> tuple[str, int, int]:
        """The name, offset and open parenthesis of the call that holds position."""
        index, depth = position - 1, 0
        while index >= limit:
            depth += {")": 1, "(": -1}.get(code[index], 0)
            if depth < 0:
                break
            index -= 1
        found = re.search(r"([A-Za-z_]\w*)\s*$", code[max(limit, index - 80) : index])
        if found is None:
            return "", index, index
        return found.group(1), max(limit, index - 80) + found.start(1), index

    def _read_only(self, definition: Definition, position: int, limit: int) -> bool:
        """Whether the call holding position takes that argument as a value or a const reference."""
        code = self.code(definition)
        name, name_at, opening = self._callee(code, position, limit)
        if name in SAFE_CALLEES:
            return True
        targets = self.index.resolve(definition.file, name_at, name, definition) if name else []
        argument = len(split_items(code, opening + 1, position)) - 1
        return bool(targets) and all(self._takes_value(item, argument) for item in targets)

    def _takes_value(self, target: Definition, argument: int) -> bool:
        """Whether a function's parameter takes its argument as a value or a const reference."""
        code = self.code(target)
        head = re.search(rf"\b{re.escape(target.name)}\s*\(", code[target.head : target.start])
        if head is None:
            return False
        opening = target.head + head.end() - 1
        params = split_items(code, opening + 1, closing(code, opening, target.start))
        if argument >= len(params):
            return False
        text = code[params[argument][0] : params[argument][1]].split("=")[0]
        return "const" in text or not re.search(r"[&*]", text)

    def function_of(self, definition: Definition) -> Definition:
        """The function holding a code span: an object literal's own function, else itself."""
        if definition.name != LITERAL:
            return definition
        return self.index.enclosing(definition.file, definition.start) or definition

    def _with_edits(
        self, definition: Definition, name: str, span: tuple[int, int], value: Value
    ) -> Value:
        """An object variable's producers with the keys written into or removed from it between
        its declaration and its use."""
        origin, use = span
        definite = self.definite(definition, origin)
        writes = re.compile(
            rf'\b{name}\s*\.\s*insert\(\s*"([a-z_]\w*)"|\b{name}\s*\[\s*"([a-z_]\w*)"\s*\]\s*='
        )
        plus = {
            next(group for group in match.groups() if group)
            for match in writes.finditer(self.texts[definition.file], origin, use)
            if definite(match.start(), use)
        }
        removed = re.compile(rf'\b{name}\s*\.\s*remove\(\s*"([a-z_]\w*)"')
        minus = {
            match.group(1) for match in removed.finditer(self.texts[definition.file], origin, use)
        }
        return Value(
            [
                Producer(item.code, frozenset(plus), frozenset(minus), definition)
                for item in value.producers
            ]
        )

    def _filled(self, definition: Definition, name: str, required: bool = True) -> Value | None:
        """The values appended to an array variable; the array holds their objects."""
        code = self.code(definition)
        found: list[Producer] = []
        for append in APPEND.finditer(code, definition.start, definition.end):
            if append.group(1) != name:
                continue
            end = expression_end(code, append.end(), definition.end)
            item = self.value(definition, append.end(), end)
            if item is None or item.array:
                return None
            found += item.producers
        return Value(found, True) if found or not required else None

    def elements(self, producers: list[Producer], depth: int = 2) -> list[Producer] | None:
        """The objects in the arrays the functions of an array's builder return."""
        found: list[Producer] = []
        for producer in producers:
            for start, end in self.returns(producer.code):
                value = self.value(producer.code, start, end)
                if value is None:
                    return None
                if value.array:
                    found += value.producers
                elif value.producers:
                    inner = self.elements(value.producers, depth - 1) if depth > 0 else None
                    if inner is None:
                        return None
                    found += inner
        return found or None

    def named(self, states: list[Producer], name: str) -> Value | None:
        """The objects built for the property `name` wherever the states' code writes it.

        A property written under a computed name (`result.insert(setting, QJsonObject{...})`
        in a loop) counts for every name: its object literal must carry the field as well.
        """
        sites = re.compile(
            rf'\{{\s*"{name}"\s*,\s*|insert\(\s*"{name}"\s*,\s*|\[\s*"{name}"\s*\]\s*=\s*'
        )
        found: list[Producer] = []
        arrays: set[bool] = set()
        for state in states:
            for code in self.search(state):
                text = self.texts[code.file]
                for site in sites.finditer(text, code.start, code.end):
                    end = expression_end(self.code(code), site.end(), code.end)
                    value = self.value(code, site.end(), end)
                    if value is None:
                        return None
                    found += value.producers
                    if value.producers:
                        arrays.add(value.array)
                found += self._computed(code)
        if len(arrays) > 1:
            return None
        return Value(found, arrays.pop() if arrays else False)

    def _computed(self, code: Definition) -> list[Producer]:
        """The object literals a function writes under a name held in a variable."""
        found: list[Producer] = []
        for site in COMPUTED.finditer(self.texts[code.file], code.start, code.end):
            end = expression_end(self.code(code), site.end(), code.end)
            literal = self._literal(code, site.end(), end)
            if literal is not None and not literal.array:
                found += literal.producers
        return found

    def search(self, state: Producer) -> list[Definition]:
        """The code to search for the properties of an object: its builder and its callees."""
        scope = [state.scope] if state.scope else []
        return [*self.reachable(state.code), *scope]

    def producers(self, handlers: list[Definition], chain: Chain) -> list[Producer] | None:
        """The builders of the object a schema path ends in; None when the walk cannot tell.

        An empty list means the path is only ever written as nothing (null or an empty array),
        so no object of that shape exists to lack a field.
        """
        states, array = [Producer(item) for item in handlers], False
        for step in chain:
            if step == "|":
                continue
            if step == "[]":
                states = states if array else self.elements(states)
                array = False
            elif array:
                return None
            else:
                value = self.named(states, step)
                if value is not None and not value.producers and self._empty(states, step):
                    return []
                if value is None or not value.producers:
                    return None
                states, array = value.producers, value.array
            if states is None:
                return None
        return None if array else states

    def _empty(self, states: list[Producer], step: str) -> bool:
        """Whether the property is only ever written as an empty array, in all of the sources."""
        pattern = re.compile(rf'"{step}"\s*,\s*QJsonArray\s*(?:\(\s*\)|\{{\s*\}})')
        reached = [code for state in states for code in self.search(state)]
        writes = re.compile(rf'"{step}"\s*(?:,|\]\s*=)')
        for file, text in enumerate(self.texts):
            for write in writes.finditer(text):
                inside = [
                    item
                    for item in reached
                    if item.file == file and item.start <= write.start() < item.end
                ]
                if not inside or not pattern.match(text, write.start()):
                    return False
        return True

    def proves(self, handlers: list[Definition], key: str, paths: list[Chain]) -> bool:
        """Whether the builders of every place requiring key write it on every path."""
        for chain in paths:
            if not any(step not in {"|"} for step in chain):
                return False
            states = self.producers(handlers, chain)
            if states is None:
                return False
            if states and key not in set.intersection(*(set(self.keys(item)) for item in states)):
                return False
        return True
