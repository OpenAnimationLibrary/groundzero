"""Nested-group writes (w5-nested-groups NG-2 and NG-3).

`vector.group.create`, `vector.group.remove` and `vector.order.move` take `parent_depth`: the
container whose children the call edits, 0 being the drawing root. Writes inside a group are
built from the editor's own root calls and verified before publication, so a nested drawing
saves, reopens in a fresh worker process, edits inside and renders as the batch renderer does.
"""

from __future__ import annotations

import os
import random
from typing import TYPE_CHECKING, Any

import mcp_nested_group_model as model
import mcp_vector_roles_cases as roles
from mcp_case import acceptance_case
from mcp_journal_cases import restart

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DEEPEST = 8
PAINTS = [
    {"r": 30 + 25 * depth, "g": 200 - 20 * depth, "b": 40 + 20 * depth, "a": 255}
    for depth in range(DEEPEST + 1)
]


def _spans(groups: list[dict[str, Any]]) -> list[dict[str, Any]]:
    return [{key: value for key, value in row.items() if key != "content_digest"} for row in groups]


def _structure(case: NativeAcceptance, document: str, target: dict) -> dict[str, Any]:
    return case.success("vector.structure", {"document_id": document, **target})


def _write(
    case: NativeAcceptance, document: str, target: dict, method: str, **params: Any
) -> dict[str, Any]:
    return case.mutate(method, document, **target, sharing="all_exposures", **params)


def _squares(case: NativeAcceptance, document: str, target: dict, depth: int) -> list[int]:
    """depth+1 concentric closed squares, and a paint for each."""
    ink = roles.style(case, document, target["level_id"], roles.INK)
    paints = [roles.style(case, document, target["level_id"], PAINTS[i]) for i in range(depth + 1)]
    sizes = [6.5 - 0.7 * index for index in range(depth + 1)]
    roles.add(case, document, target, [roles.square(size, 0.2, ink) for size in sizes])
    return paints


def _paint(case: NativeAcceptance, document: str, target: dict, paints: list[int]) -> None:
    """Fill each square, near its right side, with its own paint."""
    for index, paint in enumerate(paints):
        roles.fill(case, document, target, (6.5 - 0.7 * index - 0.35, 0), paint)


def _loader_nest(case: NativeAcceptance, document: str, target: dict, depth: int) -> None:
    """Square i at depth i, built bottom up with root groups, as the PLI loader does."""
    for first in range(depth - 1, -1, -1):
        _write(
            case,
            document,
            target,
            "vector.group.create",
            first_index=first,
            count=depth + 1 - first,
        )


def _composed_nest(case: NativeAcceptance, document: str, target: dict, depth: int) -> None:
    """The same tree built top down: each group created inside its parent (D-NG-1)."""
    for level in range(depth):
        _write(
            case,
            document,
            target,
            "vector.group.create",
            first_index=level,
            count=depth + 1 - level,
            parent_depth=level,
        )


def _ladder(case: NativeAcceptance, document: str) -> dict[int, dict[str, Any]]:
    """Painted nests of depth 1 to 8; the deepest also has an ungrouped root stroke."""
    targets = {}
    for depth in range(1, DEEPEST + 1):
        target = roles.target_of(roles.drawing(case, document, f"Depth {depth}"))
        paints = _squares(case, document, target, depth)
        _composed_nest(case, document, target, depth)
        _paint(case, document, target, paints)
        groups = _structure(case, document, target)["groups"]
        case.assertEqual(max(row["depth"] for row in groups), depth)
        targets[depth] = target
    roles.add(case, document, targets[DEEPEST], [roles.segment((-3, -9), (3, -9), 1)])
    return targets


def _snapshot(case: NativeAcceptance, document: str, targets: dict[int, dict]) -> dict[int, Any]:
    return {
        depth: (
            roles.digest(case, document, target),
            _spans(_structure(case, document, target)["groups"]),
        )
        for depth, target in targets.items()
    }


def _fresh_reopen(
    case: NativeAcceptance, document: str, targets: dict[int, dict], name: str
) -> tuple[str, dict[int, dict]]:
    """Save, start a new worker process, reopen; every drawing reads back unchanged."""
    before = _snapshot(case, document, targets)
    levels = case.success("scene.summary", {"document_id": document})["levels"]
    order = [row["level_id"] for row in levels]
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    restart(case, name)
    case.revisions.clear()
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    rows = case.success("scene.summary", {"document_id": reopened})["levels"]
    moved = {
        depth: {**target, "level_id": rows[order.index(target["level_id"])]["level_id"]}
        for depth, target in targets.items()
    }
    case.assertEqual(_snapshot(case, reopened, moved), before)
    return reopened, moved


def _edit_inside(case: NativeAcceptance, document: str, target: dict, depth: int) -> None:
    """Inside every group G_k (own square k-1, then G_k+1): group and ungroup the own square,
    move the child group below it and back; the drawing ends as it began."""
    before = roles.digest(case, document, target)
    for level in range(1, depth + 1):
        own = level - 1
        if level == depth:
            # The innermost group owns two squares that paint as one ring: taking one out
            # into a subgroup would repaint them, so it is refused (P-NG-8). parent_depth
            # reaches 7 at most.
            if level == DEEPEST:
                continue
            request = {**target, "sharing": "all_exposures", "first_index": own, "count": 1}
            request["parent_depth"] = level
            error = case.failure("vector.group.create", case.write_params(document, request))
            case.assertEqual(error["details"]["reason"], "painted_boundary", error)
            continue
        created = _write(
            case,
            document,
            target,
            "vector.group.create",
            first_index=own,
            count=1,
            parent_depth=level,
        )
        case.assertEqual(created["entered_context"]["restored"], "same")
        _write(case, document, target, "vector.group.remove", first_index=own, parent_depth=level)
        moved = _write(
            case,
            document,
            target,
            "vector.order.move",
            first_index=level,
            count=depth + 1 - level,
            before_index=own,
            parent_depth=level,
        )
        case.assertIs(moved["changed"], True)
        _write(
            case,
            document,
            target,
            "vector.order.move",
            first_index=depth,
            count=1,
            before_index=own,
            parent_depth=level,
        )
    case.assertEqual(roles.digest(case, document, target), before)


@acceptance_case
def depth_ladder_edit_inside_after_fresh_reopen(case: NativeAcceptance) -> None:
    """Nests of depth 1 to 8 save, reopen in a new process, edit at every depth and reopen.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Depth ladder")
    targets = _ladder(case, document)
    document, targets = _fresh_reopen(case, document, targets, "ladder-1")
    for depth, target in targets.items():
        _edit_inside(case, document, target, depth)
    # A root group over the depth-8 nest and its ungrouped stroke would be 9 deep.
    deepest = targets[DEEPEST]
    error = case.failure(
        "vector.group.create",
        case.write_params(
            document,
            {**deepest, "sharing": "all_exposures", "first_index": 0, "count": DEEPEST + 2},
        ),
    )
    case.assertEqual((error["code"], error["details"]["reason"]), ("resource_limit", "depth_limit"))
    document, targets = _fresh_reopen(case, document, targets, "ladder-2")
    # The top column, the depth-8 drawing, shows its innermost square at the centre.
    probes = {(16, 16): tuple(PAINTS[DEEPEST].values())}
    roles.verify_saved(case, document, list(targets.values()), "ladder-render", probes)


@acceptance_case
def composition_matches_loader_built_tree(case: NativeAcceptance) -> None:
    """A tree composed inside groups equals the one the loader's root calls build (P-NG-4).

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Composition")
    for depth in range(1, DEEPEST + 1):
        loader = roles.target_of(roles.drawing(case, document, f"Loader {depth}"))
        composed = roles.target_of(roles.drawing(case, document, f"Composed {depth}"))
        paints = {id(t): _squares(case, document, t, depth) for t in (loader, composed)}
        _loader_nest(case, document, loader, depth)
        _composed_nest(case, document, composed, depth)
        for target in (loader, composed):
            _paint(case, document, target, paints[id(target)])
        case.assertEqual(
            _spans(_structure(case, document, loader)["groups"]),
            _spans(_structure(case, document, composed)["groups"]),
        )
        read = {"limit": 128}
        strokes = [
            roles._without_ids(
                case.success("vector.inspect", {"document_id": document, **t, **read})["strokes"]
            )
            for t in (loader, composed)
        ]
        case.assertEqual(strokes[0], strokes[1])


def _refusals(case: NativeAcceptance, document: str, target: dict) -> None:
    """G1 {square 0, G2 {squares 1, 2}}, then an ungrouped segment 3."""
    grouping = "unsupported_grouping"
    attempts = [
        ("vector.group.create", {"first_index": 1, "count": 1}, grouping, "partial_group"),
        (
            "vector.group.create",
            {"first_index": 0, "count": 3, "parent_depth": 1},
            grouping,
            "single_child_group",
        ),
        (
            "vector.group.create",
            {"first_index": 0, "count": 1, "parent_depth": 3},
            "invalid_params",
            "no_container",
        ),
        ("vector.group.remove", {"first_index": 1, "parent_depth": 0}, "invalid_params", None),
        (
            "vector.order.move",
            {"first_index": 2, "count": 1, "before_index": 4, "parent_depth": 2},
            grouping,
            "cross_group_move",
        ),
        (
            "vector.order.move",
            {"first_index": 3, "count": 1, "before_index": 2, "parent_depth": 0},
            grouping,
            "split_destination",
        ),
        (
            "vector.group.create",
            {"first_index": 0, "count": 4, "parent_depth": 9},
            case.schema_code(),
            None,
        ),
    ]
    for method, params, code, reason in attempts:
        with case.subTest(method=method, params=params):
            revision = case.revisions[document]
            before = (roles.digest(case, document, target), _structure(case, document, target))
            request = {**target, "sharing": "all_exposures", **params}
            error = case.failure(method, case.write_params(document, request))
            case.assertEqual(error["code"], code, error)
            if reason:
                case.assertEqual(error["details"]["reason"], reason, error)
            after = (roles.digest(case, document, target), _structure(case, document, target))
            case.assertEqual(after, before)
            case.assertEqual(case.revisions[document], revision)


@acceptance_case
def nested_refusals_leave_drawing_unchanged(case: NativeAcceptance) -> None:
    """Every refused nested write names its reason and changes nothing.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Nested refusals")
    target = roles.target_of(roles.drawing(case, document, "Refusals"))
    paints = _squares(case, document, target, 2)
    roles.add(case, document, target, [roles.segment((-3, -9), (3, -9), 1)])
    _composed_nest(case, document, target, 2)
    _paint(case, document, target, paints)
    _refusals(case, document, target)


@acceptance_case
def nested_root_group_ungroup_reorder_roundtrip(case: NativeAcceptance) -> None:
    """Root writes on nested drawings: nest whole groups, move and ungroup them (NG-2).

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Nested root")
    target = roles.target_of(roles.drawing(case, document, "Root"))
    paints = _squares(case, document, target, 3)
    _loader_nest(case, document, target, 2)
    roles.add(case, document, target, [roles.segment((-3, -9), (3, -9), 1)])
    nested = _write(case, document, target, "vector.group.create", first_index=0, count=4)
    case.assertEqual(max(row["depth"] for row in nested["groups"]), 3)
    case.assertEqual(
        nested["entered_context"], {"before_depth": 0, "after_depth": 0, "restored": "same"}
    )
    _paint(case, document, target, paints)
    moved = _write(
        case, document, target, "vector.order.move", first_index=0, count=4, before_index=5
    )
    case.assertEqual([row["index"] for row in moved["order_mapping"]], [1, 2, 3, 4, 0])
    back = _write(
        case, document, target, "vector.order.move", first_index=1, count=4, before_index=0
    )
    case.assertEqual([row["index"] for row in back["order_mapping"]], [4, 0, 1, 2, 3])
    lifted = _write(case, document, target, "vector.group.remove", first_index=0)
    case.assertEqual(max(row["depth"] for row in lifted["groups"]), 2)
    document, targets = _fresh_reopen(case, document, {0: target}, "nested-root")
    probes = {(16, 16): tuple(PAINTS[3].values())}
    roles.verify_saved(case, document, [targets[0]], "nested-root-render", probes)


def _flat_drawing(
    case: NativeAcceptance, document: str, level: str, number: int, strokes: int
) -> dict[str, Any]:
    """Short parallel segments far apart: no regions, so only the tree matters."""
    target = {"level_id": level, "drawing_id": {"number": number, "suffix": ""}}
    case.mutate("drawing.create", document, **target, format="vector")
    edits = [roles.segment((0, 3 * index), (1, 3 * index), 1, 0.2) for index in range(strokes)]
    roles.add(case, document, target, edits)
    return target


def _compare(case: NativeAcceptance, expected: model.Outcome, response: dict, context: Any) -> None:
    if expected.code is not None:
        case.assertIn("error", response, context)
        error = response["error"]
        case.assertEqual(error["code"], expected.code, context)
        if expected.reason:
            case.assertEqual(error["details"].get("reason"), expected.reason, context)
        return
    case.assertNotIn("error", response, context)
    result = response["result"]
    case.assertEqual(_spans(result["groups"]), model.spans(expected.paths), context)
    positions = [row["index"] for row in result["order_mapping"]]
    case.assertEqual([expected.order.index(i) for i in range(len(positions))], positions, context)


@acceptance_case
def nested_group_writes_agree_with_the_model(case: NativeAcceptance) -> None:
    """Seeded random trees and requests: the worker's admission and trees equal the model (P-NG-5).

    GROUNDZERO_NG_PROPERTY_CASES sets the number of drawings (8 requests each; 1250 for the
    probe's 10,000 requests).

    Args:
        case: A fresh native worker acceptance fixture.
    """
    drawings = int(os.environ.get("GROUNDZERO_NG_PROPERTY_CASES", "40"))
    document = case.create("Property")
    level = case.mutate("level.create", document, name="Trees", format="vector")["level_id"]
    for seed in range(drawings):
        chooser = random.Random(seed)
        strokes = chooser.randrange(2, 13)
        target = _flat_drawing(case, document, level, seed + 1, strokes)
        drawing = model.Drawing([() for _ in range(strokes)])
        for step in range(8):
            request = model.requests(drawing, chooser)
            expected = model.apply(drawing, request["method"], request["params"])
            params = case.write_params(
                document, {**target, "sharing": "all_exposures", **request["params"]}
            )
            response = case.worker.call(request["method"], params)
            _compare(case, expected, response, (seed, step, request))
            if "result" in response:
                case.revisions[document] = response["result"]["revision"]
