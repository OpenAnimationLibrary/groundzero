"""An independent model of the nested-group writes (w5-nested-groups, probe P-NG-5).

A drawing is the group chain of each stroke, root first, as abstract labels; a group is one
label, so a group split into runs or interleaved with its own strokes is visible as such. The
model applies `vector.group.create`, `vector.group.remove` and `vector.order.move` with their
`parent_depth` the way the contract states them (section 3) and predicts either the refusal
(code and `details.reason`) or the resulting order and group spans, which the property case
compares with the worker.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any

WRITE_DEPTH = 8

Path = tuple[int, ...]


@dataclass
class Outcome:
    """A predicted refusal (`code`, `reason`) or result (`order`, `paths`, `changed`)."""

    code: str | None = None
    reason: str | None = None
    order: list[int] = field(default_factory=list)
    paths: list[Path] = field(default_factory=list)
    changed: bool = False


@dataclass
class Drawing:
    """Stroke chains root first; `next_label` names the next new group."""

    paths: list[Path]
    next_label: int = 0


def spans(paths: list[Path]) -> list[dict[str, Any]]:
    """Group spans as vector.structure reports them (without digests)."""
    result: list[dict[str, Any]] = []
    stack: list[int] = []
    previous: Path = ()
    for position, path in enumerate(paths):
        common = 0
        while common < min(len(path), len(previous)) and path[common] == previous[common]:
            common += 1
        del stack[common:]
        while len(stack) < len(path):
            parent = stack[-1] if stack else None
            stack.append(len(result))
            node = {"parent_index": parent, "first_index": position, "count": 0}
            result.append({"index": len(result), **node, "depth": len(stack)})
        for node in stack:
            result[node]["count"] += 1
        previous = path
    return result


def _runs(indices: list[int]) -> bool:
    return not indices or max(indices) - min(indices) + 1 == len(indices)


def tree_issue(paths: list[Path]) -> tuple[str, str] | None:
    """The refusal of every write on a drawing that would not reopen as it is."""
    if any(len(path) > WRITE_DEPTH for path in paths):
        return ("resource_limit", "depth_limit")
    members: dict[Path, list[int]] = {}
    own: dict[Path, list[int]] = {}
    for index, path in enumerate(paths):
        for depth in range(1, len(path) + 1):
            members.setdefault(path[:depth], []).append(index)
        if path:
            own.setdefault(path, []).append(index)
    if not all(_runs(indices) for indices in members.values()):
        return ("unsupported_grouping", "split_group")
    if not all(_runs(indices) for indices in own.values()):
        return ("unsupported_grouping", "interleaved_strokes")
    return None


@dataclass
class _Box:
    first: int
    end: int
    children: list[tuple[int, int, bool]]  # first, count, is a group
    own: list[int]


def _container(paths: list[Path], depth: int, first: int) -> _Box | None:
    if depth == 0:
        start, end = 0, len(paths)
    else:
        if len(paths[first]) < depth:
            return None
        prefix = paths[first][:depth]
        inside = [index for index, path in enumerate(paths) if path[:depth] == prefix]
        start, end = inside[0], inside[-1] + 1
    children: list[tuple[int, int, bool]] = []
    own = []
    index = start
    while index < end:
        if len(paths[index]) == depth:
            children.append((index, 1, False))
            own.append(index)
            index += 1
            continue
        prefix = paths[index][: depth + 1]
        stop = index
        while stop < end and paths[stop][: depth + 1] == prefix:
            stop += 1
        children.append((index, stop - index, True))
        index = stop
    return _Box(start, end, children, own)


def _covered(box: _Box, first: int, count: int) -> list[tuple[int, int, bool]] | None:
    chosen = [child for child in box.children if first <= child[0] < first + count]
    if first < box.first or not chosen or chosen[0][0] != first:
        return None
    if sum(child[1] for child in chosen) != count:
        return None
    return chosen


def _refuse(reason: str, code: str = "unsupported_grouping") -> Outcome:
    return Outcome(code=code, reason=reason)


def _create(drawing: Drawing, box: _Box, depth: int, first: int, count: int) -> Outcome:
    paths = drawing.paths
    chosen = _covered(box, first, count)
    if chosen is None:
        return _refuse("partial_group")
    order = list(range(len(paths)))
    if len(chosen) == 1 and chosen[0][2]:
        return Outcome(order=order, paths=list(paths))
    if depth > 0 and first == box.first and first + count == box.end:
        return _refuse("single_child_group")
    if not _runs([i for i in box.own if first <= i < first + count]):
        return _refuse("interleaved_strokes")
    if depth > 0 and not _runs([i for i in box.own if not first <= i < first + count]):
        return _refuse("interleaved_strokes")
    if max(len(path) for path in paths[first : first + count]) + 1 > WRITE_DEPTH:
        return _refuse("depth_limit", "resource_limit")
    label = drawing.next_label
    drawing.next_label += 1
    result = [
        path[:depth] + (label,) + path[depth:] if first <= index < first + count else path
        for index, path in enumerate(paths)
    ]
    return Outcome(order=order, paths=result, changed=True)


def _remove(box: _Box, paths: list[Path], depth: int, first: int) -> Outcome:
    if not paths[first]:
        return Outcome(code="not_found")
    target = next((c for c in box.children if c[2] and c[0] == first), None)
    if target is None:
        return Outcome(code="invalid_params")
    span = range(target[0], target[0] + target[1])
    if depth > 0 and not _runs(box.own + [i for i in span if len(paths[i]) == depth + 1]):
        return _refuse("interleaved_strokes")
    result = [
        path[:depth] + path[depth + 1 :] if i in span else path for i, path in enumerate(paths)
    ]
    return Outcome(order=list(range(len(paths))), paths=result, changed=True)


def _move(box: _Box, paths: list[Path], depth: int, move: tuple[int, int, int]) -> Outcome:
    first, count, before = move
    chosen = _covered(box, first, count)
    if chosen is None or (any(child[2] for child in chosen) and len(chosen) > 1):
        return _refuse("partial_group")
    if before > len(paths):
        return Outcome(code="invalid_params")
    if not box.first <= before <= box.end:
        return _refuse("cross_group_move")
    order = list(range(len(paths)))
    if first <= before <= first + count:
        return Outcome(order=order, paths=list(paths))
    if before not in {box.first, box.end, *(child[0] for child in box.children)}:
        return _refuse("split_destination")
    unit = order[first : first + count]
    rest = order[:first] + order[first + count :]
    at = before if before < first else before - count
    order = rest[:at] + unit + rest[at:]
    if depth > 0 and not _runs([order.index(index) for index in box.own]):
        return _refuse("interleaved_strokes")
    return Outcome(order=order, paths=[paths[index] for index in order], changed=True)


def apply(drawing: Drawing, method: str, params: dict[str, int]) -> Outcome:
    """Predict a write; on success `drawing` takes the result."""
    paths = drawing.paths
    issue = tree_issue(paths)
    if issue:
        return Outcome(code=issue[0], reason=issue[1])
    first = params["first_index"]
    depth = params.get("parent_depth", 0)
    count = params.get("count", 1)
    if first > len(paths) - count:
        return Outcome(code="invalid_params")
    box = _container(paths, depth, first)
    if box is None:
        return Outcome(code="invalid_params", reason="no_container")
    if method == "vector.group.create":
        outcome = _create(drawing, box, depth, first, count)
    elif method == "vector.group.remove":
        outcome = _remove(box, paths, depth, first)
    else:
        outcome = _move(box, paths, depth, (first, count, params["before_index"]))
    if outcome.code is None:
        drawing.paths = outcome.paths
    return outcome


def requests(drawing: Drawing, chooser: Any) -> dict[str, Any]:
    """A random request that names real children often enough to be admitted."""
    paths = drawing.paths
    depth = chooser.choice(range(max(len(path) for path in paths) + 1))
    first = chooser.randrange(len(paths))
    box = _container(paths, depth, first)
    starts = [child[0] for child in box.children] if box else [first]
    first = chooser.choice(starts)
    ends = [child[0] + child[1] for child in box.children if child[0] >= first] if box else []
    count = chooser.choice(ends or [first + 1]) - first
    method = chooser.choice(["vector.group.create", "vector.group.remove", "vector.order.move"])
    params: dict[str, Any] = {"first_index": first, "parent_depth": depth}
    if method != "vector.group.remove":
        params["count"] = max(count, 1)
    if method == "vector.order.move":
        bounds = [box.first, box.end, *(c[0] for c in box.children)] if box else [0]
        params["before_index"] = chooser.choice(bounds + [chooser.randrange(len(paths) + 1)])
    return {"method": method, "params": params}
