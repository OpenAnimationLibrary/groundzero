"""Expression and similar-shape keys on stage channels, and the expressions toolset (E1).

A channel driven by an expression is sampled against values computed here from the keys of the
channel it references; the keys and samples survive save and reopen. Every refusal of the
admission profile (contract w6-structure section 4.1) names its error and leaves the revision
unchanged.
"""

from __future__ import annotations

import hashlib
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_png import write_fixture

if TYPE_CHECKING:
    from collections.abc import Sequence

    from mcp_acceptance import NativeAcceptance

ROTATION = {"channel": "rotation", "unit": "degree"}
SCALE = {"channel": "scale", "unit": "scalar"}
TOLERANCE = 1e-6


def _peg(case: NativeAcceptance, document: str, name: str) -> str:
    return case.mutate("object.create", document, kind="pegbar", name=name)["object_id"]


def _driver(case: NativeAcceptance, document: str) -> str:
    """A pegbar whose rotation runs linearly from 0 at frame 0 to 90 at frame 24."""
    driver = _peg(case, document, "Driver")
    keys = [
        {"frame": 0, "value": 0, "interpolation": "linear"},
        {"frame": 24, "value": 90, "interpolation": "linear"},
    ]
    case.mutate("animation.set_keys", document, object_id=driver, **ROTATION, keys=keys)
    return driver


def _driver_value(frame: float) -> float:
    return 90 * min(max(frame, 0), 24) / 24


def _expression_keys(text: str, unit: str = "degree") -> list[dict[str, Any]]:
    return [
        {"frame": 0, "interpolation": "expression", "expression": {"text": text, "unit": unit}},
        {"frame": 24, "value": 0, "interpolation": "linear"},
    ]


def _sample(
    case: NativeAcceptance, document: str, object_id: str, channel: dict[str, str], frames: list
) -> list[float]:
    result = case.success(
        "animation.sample",
        {"document_id": document, "object_id": object_id, **channel, "frames": frames},
    )
    return [value["value"] for value in result["values"]]


def _keys(case: NativeAcceptance, document: str, object_id: str, channel: dict[str, str]) -> list:
    result = case.success(
        "animation.keys", {"document_id": document, "object_id": object_id, **channel}
    )
    return result["keys"]


def _assert_close(
    case: NativeAcceptance, actual: Sequence[float], expected: Sequence[float]
) -> None:
    case.assertEqual(len(actual), len(expected))
    for left, right in zip(actual, expected, strict=True):
        case.assertAlmostEqual(left, right, delta=TOLERANCE)


def _reopen(case: NativeAcceptance, document: str, folder: str) -> tuple[str, dict[str, str]]:
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / folder))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    objects = case.success("scene.summary", {"document_id": reopened})["objects"]
    return reopened, {item["name"]: item["object_id"] for item in objects}


FRAMES = [0, 0.25, 1, 6, 11.5, 12, 17.75, 23]


@acceptance_case(shared_worker=True)
def expression_keys_follow_their_reference_and_reopen(case: NativeAcceptance) -> None:
    """An expression and a similar-shape key sample as computed from the driver, and reopen."""
    document = case.create()
    driver = _driver(case, document)
    follower = _peg(case, document, "Follower")
    shaped = _peg(case, document, "Shaped")
    binding = [{"name": "drv", "object_id": driver}]
    written = case.mutate(
        "animation.set_keys",
        document,
        object_id=follower,
        **ROTATION,
        keys=_expression_keys("$drv.rot * 2 + 1"),
        bindings=binding,
    )
    expression = written["keys"][0]["expression"]
    case.assertEqual(written["keys"][0]["interpolation"], "expression")
    case.assertNotIn("$", expression["text"])
    case.assertEqual(expression["unit"], "degree")
    case.assertEqual(expression["references"][0]["object_id"], driver)
    case.assertEqual(expression["references"][0]["channel"], "rotation")
    similar = [
        {
            "frame": 0,
            "value": 1,
            "interpolation": "similar_shape",
            "expression": {"text": "$drv.rot"},
            "offset_frames": 0,
        },
        {"frame": 24, "value": 2, "interpolation": "linear"},
    ]
    case.mutate(
        "animation.set_keys", document, object_id=shaped, **SCALE, keys=similar, bindings=binding
    )
    expected = [2 * _driver_value(frame) + 1 for frame in FRAMES]
    shape = [1 + _driver_value(frame) / 90 for frame in FRAMES]
    _assert_close(case, _sample(case, document, follower, ROTATION, FRAMES), expected)
    _assert_close(case, _sample(case, document, shaped, SCALE, FRAMES), shape)
    reopened, objects = _reopen(case, document, "expression-reopen")
    case.assertEqual(
        _keys(case, reopened, objects["Follower"], ROTATION)[0]["expression"]["text"],
        expression["text"],
    )
    _assert_close(case, _sample(case, reopened, objects["Follower"], ROTATION, FRAMES), expected)
    _assert_close(case, _sample(case, reopened, objects["Shaped"], SCALE, FRAMES), shape)
    plain = {"frame": 0, "value": 5, "interpolation": "linear"}
    case.mutate("animation.set_keys", document, object_id=follower, **ROTATION, keys=[plain])
    keys = _keys(case, document, follower, ROTATION)
    case.assertEqual(keys[0]["interpolation"], "linear")
    case.assertNotIn("expression", keys[0])
    _assert_close(case, _sample(case, document, follower, ROTATION, [12]), [2.5])


def _refused(
    case: NativeAcceptance,
    document: str,
    object_id: str,
    keys: list[dict[str, Any]],
    channel: dict[str, str] = ROTATION,
    bindings: list[dict[str, str]] | None = None,
) -> dict[str, Any]:
    revision = case.revisions[document]
    request: dict[str, Any] = {"object_id": object_id, **channel, "keys": keys}
    if bindings:
        request["bindings"] = bindings
    error = case.failure("animation.set_keys", case.write_params(document, request))
    summary = case.success("scene.summary", {"document_id": document})
    case.assertEqual(summary["revision"], revision)
    return error


@acceptance_case(shared_worker=True)
def expression_refusals_are_typed(case: NativeAcceptance) -> None:
    """Each refusal of the admission profile has its code and changes nothing."""
    document = case.create()
    driver = _driver(case, document)
    follower = _peg(case, document, "Follower")
    bind = [{"name": "drv", "object_id": driver}]
    cases = [
        ("1 2", "parse_error", "trailing_tokens"),
        ("$drv.x", "unsupported_reference", "preference_dependent_unit"),
        ("col9.cell", "unsupported_reference", "missing_object"),
        ("fx.nosuchfx99.value", "unsupported_reference", "fx_reference"),
        ("col1.CELL", "parse_error", "unknown_channel"),
        ("random(0, 1)", "invalid_params", "function_not_admitted"),
        ("cycle(f)", "invalid_params", "cycle_period"),
        ("peg99.rot", "unsupported_reference", "missing_object"),
        ("1 / 0", "invalid_params", "non_finite"),
        ("(" * 25 + "1" + ")" * 25, "resource_limit", "nesting"),
    ]
    for text, code, reason in cases:
        error = _refused(case, document, follower, _expression_keys(text), bindings=bind)
        case.assertEqual((error["code"], error["details"].get("reason")), (code, reason), text)
    wrong_unit = _refused(case, document, follower, _expression_keys("1", "mm"))
    case.assertEqual(wrong_unit["code"], "invalid_unit")
    open_ended = [
        {"frame": 0, "interpolation": "expression", "expression": {"text": "1", "unit": "degree"}}
    ]
    case.assertEqual(
        _refused(case, document, follower, open_ended)["details"]["reason"], "missing_end_key"
    )
    depth = _refused(
        case, document, follower, _expression_keys("1"), {"channel": "z", "unit": "native_z"}
    )
    case.assertEqual(depth["code"], "unsupported_interpolation")


@acceptance_case(shared_worker=True)
def expression_cycles_are_refused_with_their_path(case: NativeAcceptance) -> None:
    """A reference cycle is refused before any native evaluation, naming the curves."""
    document = case.create()
    first = _peg(case, document, "First")
    second = _peg(case, document, "Second")
    case.mutate(
        "animation.set_keys",
        document,
        object_id=first,
        **ROTATION,
        keys=_expression_keys("$other.rot + 1"),
        bindings=[{"name": "other", "object_id": second}],
    )
    error = _refused(
        case,
        document,
        second,
        _expression_keys("$other.rot + 1"),
        bindings=[{"name": "other", "object_id": first}],
    )
    case.assertEqual(error["code"], "cycle")
    case.assertEqual(error["details"]["reason"], "cycle")
    path = [(step["object_id"], step["channel"]) for step in error["details"]["path"]]
    case.assertEqual(path[0], path[-1])
    case.assertEqual({item[0] for item in path}, {first, second})
    itself = _refused(
        case,
        document,
        first,
        _expression_keys("$me.rot(f - 1) + 1"),
        bindings=[{"name": "me", "object_id": first}],
    )
    case.assertEqual(itself["code"], "cycle")
    case.assertEqual(itself["details"]["reason"], "cycle")


@acceptance_case(shared_worker=True)
def fx_channels_refuse_expression_keys(case: NativeAcceptance) -> None:
    """Expression keys stay refused on effect channels (SA-8)."""
    document = case.create()
    blur = case.mutate("fx.create", document, type="STD_blurFx", name="Blur")["fx_id"]
    revision = case.revisions[document]
    error = case.failure(
        "animation.set_keys",
        case.write_params(
            document,
            {
                "fx_id": blur,
                "channel": "value",
                "unit": "native_fxLength",
                "keys": _expression_keys("1", "mm"),
            },
        ),
    )
    case.assertEqual(error["code"], "unsupported_interpolation")
    case.assertEqual(error["details"]["reason"], "expression_target")
    case.assertEqual(case.success("scene.summary", {"document_id": document})["revision"], revision)


@acceptance_case(shared_worker=True)
def key_records_refuse_fields_of_another_kind(case: NativeAcceptance) -> None:
    """A record with a field its interpolation does not take is invalid_params naming it."""
    document = case.create()
    peg = _peg(case, document, "Peg")
    linear = [
        {"frame": 0, "value": 0, "interpolation": "linear", "outgoing": {"frames": 2}},
        {"frame": 10, "value": 1, "interpolation": "linear"},
    ]
    error = _refused(case, document, peg, linear)
    case.assertEqual((error["code"], error["details"]["field"]), ("invalid_params", "outgoing"))
    unvalued = [
        {"frame": 0, "interpolation": "linear"},
        {"frame": 10, "value": 1, "interpolation": "linear"},
    ]
    error = _refused(case, document, peg, unvalued)
    case.assertEqual((error["code"], error["details"]["field"]), ("invalid_params", "value"))


@acceptance_case(shared_worker=True)
def expression_validate_and_dependencies_report_without_writing(case: NativeAcceptance) -> None:
    """validate diagnoses each key and dependencies lists the edges; the revision is kept."""
    document = case.create()
    driver = _driver(case, document)
    follower = _peg(case, document, "Follower")
    bindings = [{"name": "drv", "object_id": driver}]
    revision = case.revisions[document]
    report = case.success(
        "expression.validate",
        {
            "document_id": document,
            "expected_revision": revision,
            "object_id": follower,
            "channel": "rotation",
            "keys": _expression_keys("$drv.rot + 1"),
            "bindings": bindings,
        },
    )
    case.assertTrue(report["valid"])
    first = report["diagnostics"][0]
    case.assertEqual(first["status"], "ok")
    case.assertEqual(first["references"][0]["object_id"], driver)
    case.assertEqual(first["sampled"]["start_frame"], 0)
    case.assertEqual(first["sampled"]["end_frame"], 23)
    case.assertAlmostEqual(first["sampled"]["maximum"], _driver_value(23) + 1, delta=TOLERANCE)
    case.assertEqual(report["reference_units"]["angle"], "degree")
    bad = case.success(
        "expression.validate",
        {
            "document_id": document,
            "expected_revision": revision,
            "object_id": follower,
            "channel": "rotation",
            "keys": _expression_keys("$drv.y"),
            "bindings": bindings,
        },
    )
    case.assertFalse(bad["valid"])
    case.assertEqual(bad["diagnostics"][0]["status"], "unsupported_reference")
    case.assertEqual(case.success("scene.summary", {"document_id": document})["revision"], revision)
    case.mutate(
        "animation.set_keys",
        document,
        object_id=follower,
        **ROTATION,
        keys=_expression_keys("$drv.rot + 1"),
        bindings=bindings,
    )
    graph = case.success(
        "expression.dependencies",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "target": {"kind": "object", "object_id": driver},
            "direction": "incoming",
        },
    )
    case.assertEqual(graph["total"], 1)
    edge = graph["edges"][0]
    case.assertEqual(edge["from"], {"object_id": follower, "channel": "rotation", "frame": 0})
    case.assertEqual(edge["to"]["object_id"], driver)
    case.assertEqual((graph["complete"], graph["ignored"]), (True, []))
    case.assertEqual(graph["curves"][0]["status"], "valid")


@acceptance_case(shared_worker=True)
def expression_sampling_budget_and_cost_limit(case: NativeAcceptance) -> None:
    """Sampling past 20,000,000 node evaluations, or a curve over 100,000 nodes, is refused."""
    document = case.create()
    base = _peg(case, document, "Base")
    wide = _peg(case, document, "Wide")
    wider = _peg(case, document, "Wider")
    case.mutate(
        "animation.set_keys",
        document,
        object_id=base,
        **ROTATION,
        keys=_expression_keys("+".join(["1"] * 300)),
    )
    sum_of_base = "+".join(["$b.rot"] * 32)
    case.mutate(
        "animation.set_keys",
        document,
        object_id=wide,
        **ROTATION,
        keys=_expression_keys(sum_of_base),
        bindings=[{"name": "b", "object_id": base}],
    )
    error = case.failure(
        "animation.sample",
        {"document_id": document, "object_id": wide, **ROTATION, "frames": list(range(400))},
    )
    case.assertEqual(error["code"], "resource_limit")
    _assert_close(case, _sample(case, document, wide, ROTATION, [3]), [32 * 300])
    error = _refused(
        case,
        document,
        wider,
        _expression_keys("$w.rot + $w.rot"),
        bindings=[{"name": "w", "object_id": wide}],
    )
    case.assertEqual((error["code"], error["details"]["reason"]), ("resource_limit", "cost"))


def _bake(case: NativeAcceptance, document: str, object_id: str, **request: Any) -> dict:
    targets = [{"object_id": object_id, "channel": "rotation"}]
    return case.mutate("expression.bake", document, targets=targets, **request)


@acceptance_case(shared_worker=True)
def bake_reports_range_and_loss(case: NativeAcceptance) -> None:
    """A baked segment keeps its sampled values, reports its loss and drops the live link."""
    document = case.create()
    driver = _driver(case, document)
    follower = _peg(case, document, "Follower")
    squared = _peg(case, document, "Squared")
    binding = [{"name": "drv", "object_id": driver}]
    keys = _expression_keys("$drv.rot * 2")
    case.mutate(
        "animation.set_keys", document, object_id=follower, **ROTATION, keys=keys, bindings=binding
    )
    case.mutate(
        "animation.set_keys",
        document,
        object_id=squared,
        **ROTATION,
        keys=_expression_keys("f * f"),
    )
    revision = case.revisions[document]
    crossing = case.failure(
        "expression.bake",
        case.write_params(
            document,
            {
                "targets": [{"object_id": follower, "channel": "rotation"}],
                "range": {"start_frame": 5, "end_frame": 24},
                "step": 1,
                "new_key_interpolation": "linear",
            },
        ),
    )
    case.assertEqual(crossing["details"]["reason"], "segment_crosses_range")
    case.assertEqual(case.success("scene.summary", {"document_id": document})["revision"], revision)
    whole = {"start_frame": 0, "end_frame": 24}
    exact = _bake(case, document, follower, range=whole, step=1, new_key_interpolation="linear")
    row = exact["baked"][0]
    case.assertEqual(row["segments_removed"][0]["kind"], "expression")
    case.assertEqual(row["sampled_frames"], 24)
    report = row["bake_report"]
    case.assertEqual(report["exact_at"], "all_integer_frames_in_range")
    case.assertEqual(report["max_abs_deviation"], 0)
    case.assertIn("expression", report["interpolation_lost"])
    case.assertTrue(report["live_link_lost"])
    integers = list(range(24))
    _assert_close(
        case,
        _sample(case, document, follower, ROTATION, integers),
        [2 * _driver_value(frame) for frame in integers],
    )
    interpolations = {key["interpolation"] for key in _keys(case, document, follower, ROTATION)}
    case.assertEqual(interpolations, {"linear"})
    stepped = _bake(case, document, squared, range=whole, step=4, new_key_interpolation="linear")
    stepped_report = stepped["baked"][0]["bake_report"]
    case.assertEqual(stepped_report["exact_at"], "sampled_frames_only")
    case.assertGreater(stepped_report["max_abs_deviation"], 0)
    case.assertEqual(stepped["baked"][0]["sampled_frames"], 6)
    again = _bake(case, document, follower, range=whole, step=1, new_key_interpolation="linear")
    case.assertEqual(again["baked"][0]["segments_removed"], [])
    case.assertEqual(again["revision"], stepped["revision"])


@acceptance_case(shared_worker=True)
def rebind_then_delete(case: NativeAcceptance) -> None:
    """Rebinding moves a dependent to another object; the old one can then be deleted."""
    document = case.create()
    first = _driver(case, document)
    second = _peg(case, document, "Second")
    case.mutate(
        "animation.set_keys",
        document,
        object_id=second,
        **ROTATION,
        keys=[{"frame": 0, "value": 10, "interpolation": "constant"}],
    )
    follower = _peg(case, document, "Follower")
    case.mutate(
        "animation.set_keys",
        document,
        object_id=follower,
        **ROTATION,
        keys=_expression_keys("$a.rot + 1"),
        bindings=[{"name": "a", "object_id": first}],
    )
    revision = case.revisions[document]
    cyclic = case.failure(
        "expression.rebind",
        case.write_params(
            document,
            {
                "from": {"object_id": first},
                "to": {"object_id": follower},
                "scope": {"kind": "sheet"},
            },
        ),
    )
    case.assertEqual(cyclic["code"], "cycle")
    case.assertEqual(case.success("scene.summary", {"document_id": document})["revision"], revision)
    moved = case.mutate(
        "expression.rebind",
        document,
        **{"from": {"object_id": first}, "to": {"object_id": second}, "scope": {"kind": "sheet"}},
    )
    case.assertEqual(len(moved["rewritten"]), 1)
    rewrite = moved["rewritten"][0]
    case.assertEqual((rewrite["object_id"], rewrite["frame"]), (follower, 0))
    case.assertNotEqual(rewrite["before"], rewrite["after"])
    references = _keys(case, document, follower, ROTATION)[0]["expression"]["references"]
    case.assertEqual(references[0]["object_id"], second)
    case.mutate(
        "object.delete", document, object_id=first, children_policy="refuse", report_frames=[0]
    )
    _assert_close(case, _sample(case, document, follower, ROTATION, [0, 5, 23]), [11, 11, 11])


@acceptance_case(shared_worker=True)
def expression_reads_refuse_stale_revisions_and_unknown_objects(case: NativeAcceptance) -> None:
    """The two expression reads refuse a stale revision and an unknown handle by name."""
    document = case.create()
    peg = _peg(case, document, "Peg")
    current = case.revisions[document]
    validate = {
        "document_id": document,
        "expected_revision": current,
        "object_id": "object_missing",
        "channel": "rotation",
        "keys": _expression_keys("1"),
    }
    case.assertEqual(case.failure("expression.validate", validate)["code"], "invalid_handle")
    stale = {**validate, "object_id": peg, "expected_revision": "0"}
    case.assertEqual(case.failure("expression.validate", stale)["code"], "stale_revision")
    graph = {
        "document_id": document,
        "expected_revision": "0",
        "target": {"kind": "sheet"},
        "direction": "both",
    }
    case.assertEqual(case.failure("expression.dependencies", graph)["code"], "stale_revision")
    unknown = {
        **graph,
        "expected_revision": current,
        "target": {"kind": "object", "object_id": "x"},
    }
    case.assertEqual(case.failure("expression.dependencies", unknown)["code"], "invalid_handle")


# ---- E1b: structural column writes renumber references (scene-structure 5.5, SA-9) ----


def _column(case: NativeAcceptance, document: str, name: str, **params: Any) -> dict[str, Any]:
    return case.mutate("column.create", document, name=name, **params)


def _driven_scene(case: NativeAcceptance) -> tuple[str, dict[str, Any], str, list[float]]:
    """A document whose column Driven animates rotation 0 to 90 and a pegbar that follows it."""
    document = case.create()
    driven = _column(case, document, "Driven")
    keys = [
        {"frame": 0, "value": 0, "interpolation": "linear"},
        {"frame": 24, "value": 90, "interpolation": "linear"},
    ]
    case.mutate(
        "animation.set_keys", document, object_id=driven["object_id"], **ROTATION, keys=keys
    )
    follower = _peg(case, document, "Follower")
    case.mutate(
        "animation.set_keys",
        document,
        object_id=follower,
        **ROTATION,
        keys=_expression_keys("$d.rot * 2 + 1"),
        bindings=[{"name": "d", "object_id": driven["object_id"]}],
    )
    return document, driven, follower, [2 * _driver_value(frame) + 1 for frame in FRAMES]


def _follows(
    case: NativeAcceptance, document: str, follower: str, driven: str, expected: list[float]
) -> str:
    """The follower still names the driven object and samples as before; returns its text."""
    expression = _keys(case, document, follower, ROTATION)[0]["expression"]
    case.assertEqual(expression["references"][0]["object_id"], driven)
    _assert_close(case, _sample(case, document, follower, ROTATION, FRAMES), expected)
    return expression["text"]


def _refused_write(
    case: NativeAcceptance, method: str, document: str, code: str, **params: Any
) -> dict[str, Any]:
    before = case.revisions[document]
    error = case.failure(method, case.write_params(document, params))
    case.assertEqual(error["code"], code)
    case.assertEqual(case.success("scene.summary", {"document_id": document})["revision"], before)
    return error


def _expose(case: NativeAcceptance, document: str, columns: list[str]) -> None:
    """One drawing in each column, so the save keeps them (it drops trailing empty columns)."""
    level = case.mutate("level.create", document, name="Ink", format="vector")["level_id"]
    drawing = {"number": 1, "suffix": ""}
    case.mutate("drawing.create", document, level_id=level, drawing_id=drawing, format="vector")
    run = {"level_id": level, "drawing_id": drawing, "length": 1}
    case.mutate(
        "cells.set",
        document,
        columns=[{"column_id": column, "start_frame": 0, "runs": [run]} for column in columns],
        overwrite=False,
    )


@acceptance_case(shared_worker=True)
def reorder_rewrites_references(case: NativeAcceptance) -> None:
    """Column inserts, moves, duplicates and deletes renumber references to the moved columns.

    Only the column token changes; samples equal the stored expectation after every write and
    after save and reopen, and each result counts the keys it rewrote (copies included).
    """
    document, driven, follower, expected = _driven_scene(case)
    target = driven["object_id"]
    first = _column(case, document, "First", position=0)
    case.mutate(
        "animation.set_keys",
        document,
        object_id=first["object_id"],
        **ROTATION,
        keys=_expression_keys("$d.rot + 5"),
        bindings=[{"name": "d", "object_id": target}],
    )
    case.assertEqual(_follows(case, document, follower, target, expected), "col2.rot * 2 + 1")
    inserted = _column(case, document, "Before", position=0)
    case.assertEqual(inserted["expressions_rewritten"], 2)
    case.assertEqual(_follows(case, document, follower, target, expected), "col3.rot * 2 + 1")
    moved = case.mutate(
        "column.move", document, column_ids=[driven["column_id"]], before_position=0
    )
    case.assertEqual(moved["expressions_rewritten"], 2)
    case.assertEqual(_follows(case, document, follower, target, expected), "col1.rot * 2 + 1")
    unaffected = case.mutate(
        "column.move", document, column_ids=[first["column_id"]], before_position=1
    )
    case.assertEqual(unaffected["expressions_rewritten"], 0)
    copy = case.mutate(
        "column.duplicate",
        document,
        column_id=first["column_id"],
        name="Copy",
        position=0,
        parent_policy="table",
        fx_policy="column_only",
    )
    case.assertEqual(copy["expressions_rewritten"], 3)
    case.assertEqual(_follows(case, document, follower, target, expected), "col2.rot * 2 + 1")
    copied = _keys(case, document, copy["column"]["object_id"], ROTATION)[0]["expression"]
    case.assertEqual(copied["references"][0]["object_id"], target)
    deleted = case.mutate("column.delete", document, column_id=copy["column"]["column_id"])
    case.assertEqual(deleted["expressions_rewritten"], 2)
    text = _follows(case, document, follower, target, expected)
    case.assertEqual(text, "col1.rot * 2 + 1")
    shifted = [_driver_value(frame) + 5 for frame in FRAMES]
    _assert_close(case, _sample(case, document, first["object_id"], ROTATION, FRAMES), shifted)
    _expose(case, document, [driven["column_id"], first["column_id"]])
    reopened, objects = _reopen(case, document, "expression-reorder")
    case.assertEqual(
        _keys(case, reopened, objects["Follower"], ROTATION)[0]["expression"]["text"], text
    )
    _assert_close(case, _sample(case, reopened, objects["Follower"], ROTATION, FRAMES), expected)
    _assert_close(case, _sample(case, reopened, objects["First"], ROTATION, FRAMES), shifted)


@acceptance_case(shared_worker=True)
def delete_refuses_expression_dependents(case: NativeAcceptance) -> None:
    """Deleting a column or a pegbar an expression names is refused with the dependent keys.

    rig.dependents lists the expression consumers; the revision is unchanged; after a rebind
    the column can be deleted.
    """
    document, driven, follower, expected = _driven_scene(case)
    error = _refused_write(
        case, "column.delete", document, "has_dependents", column_id=driven["column_id"]
    )
    case.assertEqual(error["details"]["reason"], "expression_references")
    consumers = [
        row for row in error["details"]["dependents"] if row["kind"] == "expression_consumer"
    ]
    case.assertEqual([row["object_id"] for row in consumers], [follower])
    read = case.success(
        "rig.dependents",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "target": {"kind": "object", "object_id": driven["object_id"]},
        },
    )
    case.assertIn(
        ("expression_consumer", follower),
        [(row["kind"], row["object_id"]) for row in read["dependents"]],
    )
    peg = _peg(case, document, "Peg")
    reader = _peg(case, document, "Reader")
    case.mutate(
        "animation.set_keys",
        document,
        object_id=reader,
        **ROTATION,
        keys=_expression_keys("$p.rot"),
        bindings=[{"name": "p", "object_id": peg}],
    )
    error = _refused_write(
        case,
        "object.delete",
        document,
        "has_dependents",
        object_id=peg,
        children_policy="refuse",
        report_frames=[0],
    )
    case.assertEqual(error["details"]["reason"], "expression_references")
    _follows(case, document, follower, driven["object_id"], expected)
    spare = _column(case, document, "Spare")
    case.mutate(
        "expression.rebind",
        document,
        **{
            "from": {"object_id": driven["object_id"]},
            "to": {"object_id": spare["object_id"]},
            "scope": {"kind": "sheet"},
        },
    )
    case.mutate("column.delete", document, column_id=driven["column_id"])
    keys = _keys(case, document, follower, ROTATION)
    case.assertEqual(keys[0]["expression"]["references"][0]["object_id"], spare["object_id"])
    case.assertEqual(keys[0]["expression"]["text"], "col1.rot * 2 + 1")


@acceptance_case(shared_worker=True)
def other_column_writes_renumber_or_refuse(case: NativeAcceptance) -> None:
    """Every other tool that inserts or removes a column renumbers references or refuses.

    A sub-xsheet instance column (subxsheet.create, subxsheet.instance.set), a generator
    effect's column (fx.create, fx.delete) and an appended sound column keep the follower on
    its column; a generator never replaces a column a caller made (W6E-9).
    """
    document, driven, follower, expected = _driven_scene(case)
    target = driven["object_id"]
    created = case.mutate(
        "subxsheet.create",
        document,
        name="Nest",
        source={"kind": "empty", "camera": "match_parent"},
        column_position=0,
        start_row=0,
    )
    case.assertEqual(created["expressions_rewritten"], 1)
    case.assertEqual(_follows(case, document, follower, target, expected), "col2.rot * 2 + 1")
    definition = created["definition"]["level_id"]
    path = [{"column_id": created["instance_column_id"], "level_id": definition}]
    level = case.mutate("level.create", document, name="Ink", format="vector")["level_id"]
    drawing = {"number": 1, "suffix": ""}
    case.mutate("drawing.create", document, level_id=level, drawing_id=drawing, format="vector")
    inner = case.mutate("column.create", document, name="Inner", sheet_path=path)["column_id"]
    case.mutate(
        "cells.set",
        document,
        sheet_path=path,
        columns=[
            {
                "column_id": inner,
                "start_frame": 0,
                "runs": [{"level_id": level, "drawing_id": drawing, "length": 1}],
            }
        ],
        overwrite=False,
    )
    case.mutate(
        "subxsheet.instance.set",
        document,
        level_id=definition,
        target={"kind": "new_column", "column_position": 0, "name": "Again"},
        start_row=0,
        length=1,
        timing={"mode": "loop", "start_frame": 0},
    )
    case.assertEqual(_follows(case, document, follower, target, expected), "col3.rot * 2 + 1")

    document, driven, follower, expected = _driven_scene(case)
    target = driven["object_id"]
    beside = case.mutate("fx.create", document, type="colorCardFx", frame_count=5)
    case.assertEqual(_follows(case, document, follower, target, expected), "col1.rot * 2 + 1")
    case.mutate("fx.delete", document, fx_id=beside["fx_id"])
    level = case.mutate("level.create", document, name="Ink", format="vector")["level_id"]
    case.mutate("drawing.create", document, level_id=level, drawing_id=drawing, format="vector")
    case.mutate(
        "cells.set",
        document,
        columns=[
            {
                "column_id": driven["column_id"],
                "start_frame": 0,
                "runs": [{"level_id": level, "drawing_id": drawing, "length": 1}],
            }
        ],
        overwrite=False,
    )
    generator = case.mutate("fx.create", document, type="colorCardFx", frame_count=5)
    case.assertEqual(_follows(case, document, follower, target, expected), "col1.rot * 2 + 1")
    case.mutate("column.move", document, column_ids=[generator["column_id"]], before_position=0)
    case.assertEqual(_follows(case, document, follower, target, expected), "col2.rot * 2 + 1")
    case.mutate("fx.delete", document, fx_id=generator["fx_id"])
    case.assertEqual(_follows(case, document, follower, target, expected), "col1.rot * 2 + 1")
    case.mutate("audio.column.create", document, name="Voice", volume_permille=1000)
    case.assertEqual(_follows(case, document, follower, target, expected), "col1.rot * 2 + 1")


# ---- E3: file curves (contract w6-structure section 4.2) ----

MOTION_SOURCE = (
    b"frame;angle;dx\r\n# sampled at 24 fps\r\n0;10;0\r\n1;20.5;0.25\n2;-30;0.5\r\n3;45;1\n"
)
MOTION = [(10, 0), (20.5, 0.25), (-30, 0.5), (45, 1)]
MOTION_FORMAT = {"separator": "semicolon", "header_rows": 1}


def _import_curve(
    case: NativeAcceptance, document: str, path: str, name: str, **format_: Any
) -> dict[str, Any]:
    request = {"path": path, "name": name, "format": format_ or MOTION_FORMAT}
    return case.mutate("curve_data.import", document, **request)["curve_data"]


def _file_keys(curve: str, field: int, unit: str, end: int = 6) -> list[dict[str, Any]]:
    reference = {"curve_data_id": curve, "field": field, "unit": unit}
    return [
        {"frame": 0, "interpolation": "file", "file": reference},
        {"frame": end, "value": 0, "interpolation": "linear"},
    ]


def _curve_data(case: NativeAcceptance, document: str, **extra: Any) -> dict[str, Any]:
    request = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        **extra,
    }
    return case.success("curve_data.inspect", request)


def _refused_import(case: NativeAcceptance, document: str, request: dict[str, Any]) -> dict:
    revision = case.revisions[document]
    error = case.failure("curve_data.import", case.write_params(document, request))
    summary = case.success("scene.summary", {"document_id": document})
    case.assertEqual(summary["revision"], revision)
    return error


def _check_file_curve_samples(case: NativeAcceptance, document: str, peg: str) -> None:
    rotation = _sample(case, document, peg, ROTATION, [0, 1, 2, 3, 4, 5])
    # Rows past the table read the channel default, as natively.
    _assert_close(case, rotation, [angle for angle, _ in MOTION] + [0, 0])
    x = _sample(case, document, peg, {"channel": "x", "unit": "inch"}, [0, 1, 2, 3])
    _assert_close(case, x, [dx for _, dx in MOTION])


@acceptance_case(shared_worker=True)
def file_curve_import_units_diagnostics(case: NativeAcceptance) -> None:
    """Curve data drives two channels in their units, renders, survives reopen and bakes."""
    document = case.create()
    peg = _peg(case, document, "Driven")
    source = case.inputs / "motion.csv"
    source.write_bytes(MOTION_SOURCE)
    data = _import_curve(case, document, str(source), "Motion")
    case.assertEqual((data["rows"], data["fields"], data["copy"]), (4, 3, "verified"))
    digest = hashlib.sha256(MOTION_SOURCE).hexdigest()
    case.assertEqual(data["provenance"]["source_sha256"], digest)
    case.assertEqual(data["provenance"]["source_bytes"], len(MOTION_SOURCE))
    case.assertEqual(data["provenance"]["source_root"], "input_root")
    case.assertEqual(Path(data["provenance"]["source_path"]).name, "motion.csv")
    case.assertFalse(Path(data["provenance"]["source_path"]).is_absolute())
    case.assertEqual(data["field_ranges"][1], {"minimum": -30, "maximum": 45})
    case.assertEqual(data["users"], [])
    curve = data["curve_data_id"]
    keys = _file_keys(curve, 1, "degree")
    case.mutate("animation.set_keys", document, object_id=peg, **ROTATION, keys=keys)
    x_keys = _file_keys(curve, 2, "inch")
    x_channel = {"channel": "x", "unit": "inch"}
    case.mutate("animation.set_keys", document, object_id=peg, **x_channel, keys=x_keys)
    _check_file_curve_samples(case, document, peg)
    key = _keys(case, document, peg, ROTATION)[0]
    case.assertEqual(key["interpolation"], "file")
    case.assertEqual(
        key["file"], {"curve_data_id": curve, "field": 1, "field_number": 2, "unit": "degree"}
    )
    diagnostics = case.success(
        "expression.validate",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "object_id": peg,
            "channel": "rotation",
            "keys": keys,
        },
    )
    case.assertEqual(diagnostics["diagnostics"][0]["status"], "ok", diagnostics)
    refusals = [
        (_file_keys(curve, 1, "cm"), "invalid_unit"),
        (_file_keys(curve, 3, "degree"), "invalid_argument"),
        (_file_keys("curve_data_missing", 1, "degree"), "invalid_handle"),
    ]
    for refused_keys, code in refusals:
        case.assertEqual(_refused(case, document, peg, refused_keys)["code"], code)
    z_keys = _file_keys(curve, 0, "inch")
    z = _refused(case, document, peg, z_keys, {"channel": "z", "unit": "native_z"})
    case.assertEqual(z["code"], "unsupported_interpolation")
    case.assertEqual(z["details"]["reason"], "expression_target")
    removal = case.write_params(document, {"curve_data_id": curve})
    before = case.revisions[document]
    in_use = case.failure("curve_data.remove", removal)
    case.assertEqual(in_use["code"], "in_use")
    summary = case.success("scene.summary", {"document_id": document})
    case.assertEqual(summary["revision"], before)
    case.assertEqual(len(in_use["details"]["users"]), 2)
    job = case.mutate("render.preview", document, frame=2, width=32, height=32)
    case.assertEqual(case.wait_job(job["job_id"])["status"], "completed")
    reopened, objects = _reopen(case, document, "file-curves")
    listed = _curve_data(case, reopened)["datasets"]
    case.assertEqual(len(listed), 1)
    for field in ("name", "rows", "fields", "canonical_sha256", "provenance", "field_ranges"):
        case.assertEqual(listed[0][field], data[field])
    case.assertEqual(listed[0]["copy"], "verified")
    case.assertEqual(len(listed[0]["users"]), 2)
    _check_file_curve_samples(case, reopened, objects["Driven"])
    window = {"field": 1, "start_row": 1, "length": 9}
    values = _curve_data(case, reopened, curve_data_id=listed[0]["curve_data_id"], values=window)
    case.assertEqual(values["values"], [20.5, -30, 45])
    again = _import_curve(case, reopened, str(source), "Motion again")
    case.assertEqual(again["canonical_sha256"], data["canonical_sha256"])
    bake = {
        "targets": [{"object_id": objects["Driven"], "channel": "rotation"}],
        "range": {"start_frame": 0, "end_frame": 6},
        "step": 1,
        "new_key_interpolation": "linear",
    }
    baked = case.mutate("expression.bake", reopened, **bake)["baked"][0]
    case.assertEqual(baked["segments_removed"][0]["kind"], "file")
    _assert_close(
        case,
        _sample(case, reopened, objects["Driven"], ROTATION, [0, 1, 2, 3]),
        [angle for angle, _ in MOTION],
    )
    removed = case.mutate("curve_data.remove", reopened, curve_data_id=again["curve_data_id"])
    case.assertEqual(removed["removed_curve_data_id"], again["curve_data_id"])
    case.assertEqual(len(_curve_data(case, reopened)["datasets"]), 1)
    final, _objects = _reopen(case, reopened, "file-curves-removed")
    case.assertEqual([item["name"] for item in _curve_data(case, final)["datasets"]], ["Motion"])


@acceptance_case(shared_worker=True)
def curve_data_path_denied_missing_malformed(case: NativeAcceptance) -> None:
    """Every refused source names its error, a parse error its row and column; nothing changes."""
    document = case.create()
    outside = Path("/groundzero-outside-every-root/data.csv")
    link = case.inputs / "link.csv"
    good = case.inputs / "good.csv"
    good.write_bytes(b"1,2\n3,4\n")
    link.symlink_to(good)
    malformed = case.inputs / "malformed.csv"
    malformed.write_bytes(b"1,2\n3,x\n")
    exponent = case.inputs / "exponent.csv"
    exponent.write_bytes(b"1e5\n")
    comma = {"separator": "comma", "header_rows": 0}
    for path, code in (
        (str(outside), "path_denied"),
        (str(link), "path_denied"),
        (str(case.inputs / "missing.csv"), "not_found"),
        (str(case.inputs), "invalid_asset"),
    ):
        request = {"path": path, "name": "Data", "format": comma}
        case.assertEqual(_refused_import(case, document, request)["code"], code, path)
    located = _refused_import(
        case, document, {"path": str(malformed), "name": "Data", "format": comma}
    )
    case.assertEqual(located["code"], "parse_error")
    case.assertEqual((located["details"]["row"], located["details"]["column"]), (2, 3))
    request = {"path": str(exponent), "name": "Data", "format": comma}
    number = _refused_import(case, document, request)
    case.assertEqual((number["code"], number["details"]["reason"]), ("parse_error", "number"))
    _import_curve(case, document, str(good), "Data", **comma)
    duplicate = {"path": str(good), "name": "Data", "format": comma}
    case.assertEqual(_refused_import(case, document, duplicate)["code"], "name_conflict")
    case.assertEqual(len(_curve_data(case, document)["datasets"]), 1)
    stale = {"document_id": document, "expected_revision": "0"}
    case.assertEqual(case.failure("curve_data.inspect", stale)["code"], "stale_revision")
    unknown = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        "curve_data_id": "curve_data_missing",
    }
    case.assertEqual(case.failure("curve_data.inspect", unknown)["code"], "not_found")


# ---- W6E-9 and W6E-10: empty columns a caller made ----


def _column_ids(case: NativeAcceptance, document: str) -> list[str]:
    columns = case.success("scene.summary", {"document_id": document})["columns"]
    return [column["column_id"] for column in columns]


@acceptance_case(shared_worker=True)
def generator_keeps_a_callers_empty_column(case: NativeAcceptance) -> None:
    """fx.create of a generator goes after an empty column a caller made, keeping its keys."""
    document = case.create()
    empty = _column(case, document, "Empty")
    keys = [{"frame": 0, "value": 30, "interpolation": "constant"}]
    case.mutate("animation.set_keys", document, object_id=empty["object_id"], **ROTATION, keys=keys)
    generator = case.mutate("fx.create", document, type="colorCardFx", frame_count=3)
    case.assertEqual(_column_ids(case, document), [empty["column_id"], generator["column_id"]])
    case.assertEqual(_keys(case, document, empty["object_id"], ROTATION)[0]["value"], 30)
    reopened, objects = _reopen(case, document, "generator-after-empty")
    case.assertEqual(len(_column_ids(case, reopened)), 2)
    case.assertEqual(_keys(case, reopened, objects["Empty"], ROTATION)[0]["value"], 30)


@acceptance_case(shared_worker=True)
def expression_on_a_dropped_column_is_refused_before_saving(case: NativeAcceptance) -> None:
    """A save that would drop an empty column an expression names is refused by name first."""
    document, driven, follower, expected = _driven_scene(case)
    before = case.revisions[document]
    request = {"directory": str(case.workspace / "dropped")}
    error = case.failure("scene.save_copy", case.write_params(document, request))
    case.assertEqual(error["code"], "unsupported_column")
    case.assertEqual(error["details"]["reason"], "expression_reference_dropped")
    case.assertEqual(error["details"]["column"], "col1")
    case.assertFalse((case.workspace / "dropped").exists())
    case.assertEqual(case.revisions[document], before)
    _expose(case, document, [driven["column_id"]])
    reopened, objects = _reopen(case, document, "kept")
    _follows(case, reopened, objects["Follower"], objects["Driven"], expected)


@acceptance_case(shared_worker=True)
def intake_import_column_keeps_references(case: NativeAcceptance) -> None:
    """An intake import exposed in a new column leaves every reference on its column."""
    document, driven, follower, expected = _driven_scene(case)
    source = case.inputs / "intake-sequence"
    source.mkdir()
    for number in (1, 2):
        write_fixture(source / f"shot.{number:04d}.png")
    request = {
        "source_directory": str(source),
        "sequence_prefix": "shot",
        "sequence_extension": "png",
        "name": "Shot",
    }
    plan = case.success("intake.preflight", {"document_id": document, **request})
    result = case.mutate(
        "intake.import",
        document,
        **request,
        storage="copy",
        on_existing="refuse",
        dpi_policy="value",
        dpi=150,
        exposure="new_column",
        start_frame=0,
        on_gap="hold",
        plan_digest=plan["plan_digest"],
    )
    case.assertEqual(result["outcome"], "created")
    columns = _column_ids(case, document)
    case.assertEqual(columns[0], driven["column_id"])
    case.assertEqual(len(columns), 2)
    case.assertEqual(
        _follows(case, document, follower, driven["object_id"], expected), "col1.rot * 2 + 1"
    )


def _numbered_column(case: NativeAcceptance, document: str, numbers: list[int]) -> dict[str, Any]:
    """A column that shows drawing numbers[row] on each row; a repeated number is one drawing
    shown on several rows."""
    level = case.mutate("level.create", document, name="Numbers", format="vector")["level_id"]
    for number in dict.fromkeys(numbers):
        drawing = {"number": number, "suffix": ""}
        case.mutate("drawing.create", document, level_id=level, drawing_id=drawing, format="vector")
    column = case.mutate("column.create", document, name="Numbered")
    for row, number in enumerate(numbers):
        case.mutate(
            "column.expose",
            document,
            column_id=column["column_id"],
            level_id=level,
            drawing_id={"number": number, "suffix": ""},
            start_frame=row,
            length=1,
            overwrite=True,
        )
    return column


@acceptance_case(shared_worker=True)
def cell_reference_reads_the_current_row(case: NativeAcceptance) -> None:
    """col<n>.cell is admitted: at frame f it reads the drawing number of row f (W6E-1), keeps
    doing so after save and reopen, and names the column like any column reference, so deleting
    the column is refused while the expression names it (SA-7)."""
    document = case.create()
    numbers = [3, 1, 4, 1, 5, 9]
    column = _numbered_column(case, document, numbers)
    follower = _peg(case, document, "Follower")
    written = case.mutate(
        "animation.set_keys",
        document,
        object_id=follower,
        **ROTATION,
        keys=_expression_keys("$c.cell"),
        bindings=[{"name": "c", "object_id": column["object_id"]}],
    )
    reference = written["keys"][0]["expression"]["references"][0]
    case.assertEqual((reference["token"], reference["channel"]), ("col1", "cell"))
    rows = list(range(len(numbers)))
    _assert_close(case, _sample(case, document, follower, ROTATION, rows), numbers)
    error = case.failure(
        "column.delete", case.write_params(document, {"column_id": column["column_id"]})
    )
    case.assertEqual(error["code"], "has_dependents")
    reopened, objects = _reopen(case, document, "cell-reopen")
    _assert_close(case, _sample(case, reopened, objects["Follower"], ROTATION, rows), numbers)


@acceptance_case(shared_worker=True)
def fx_reference_names_an_effect_curve(case: NativeAcceptance) -> None:
    """fx.<id>.<parameter> is admitted when the sheet's own checker finds that curve: the key is
    written, reports the effect as its reference, samples and reopens; an effect or parameter the
    sheet lacks is refused as fx_reference; the effect cannot be deleted while a stage expression
    names it, and can once the key no longer does (SA-7)."""
    document = case.create()
    blur = case.mutate("fx.create", document, type="STD_blurFx")
    follower = _peg(case, document, "Follower")
    # The editor's default name of an effect is also its saved id.
    token = f"fx.{blur['name']}"
    written = case.mutate(
        "animation.set_keys",
        document,
        object_id=follower,
        **ROTATION,
        keys=_expression_keys(f"{token}.value * 0 + 3"),
    )
    reference = written["keys"][0]["expression"]["references"][0]
    case.assertEqual(
        (reference["token"], reference["channel"], reference["object_id"]),
        (token, "fx_parameter", None),
    )
    frames = [0, 5, 12]
    _assert_close(case, _sample(case, document, follower, ROTATION, frames), [3, 3, 3])
    for text in (f"{token}.nosuchparameter + 1", "fx.nosuchfx99.value + 1"):
        error = _refused(case, document, follower, _expression_keys(text))
        case.assertEqual(
            (error["code"], error["details"]["reason"]), ("unsupported_reference", "fx_reference")
        )
    blocked = case.failure("fx.delete", case.write_params(document, {"fx_id": blur["fx_id"]}))
    case.assertEqual(
        (blocked["code"], blocked["details"]["reason"]), ("has_dependents", "expression_references")
    )
    reopened, objects = _reopen(case, document, "fx-reference-reopen")
    _assert_close(case, _sample(case, reopened, objects["Follower"], ROTATION, frames), [3, 3, 3])
    plain = {"frame": 0, "value": 5, "interpolation": "linear"}
    case.mutate("animation.set_keys", document, object_id=follower, **ROTATION, keys=[plain])
    case.mutate("fx.delete", document, fx_id=blur["fx_id"])


@acceptance_case(shared_worker=True)
def similar_shape_cycle_records_its_unit(case: NativeAcceptance) -> None:
    """cycle() inside a similar-shape key on x is admitted: the written key records the channel's
    unit, which the saved scene carries, so the key samples the same after reopen whatever
    length unit the user prefers (SA-7, W6E-7)."""
    document = case.create()
    shaped = _peg(case, document, "Shaped")
    channel = {"channel": "x", "unit": "inch"}
    keys = [
        {
            "frame": 0,
            "value": 0,
            "interpolation": "similar_shape",
            "expression": {"text": "cycle(2) + f"},
            "offset_frames": 0,
        },
        {"frame": 10, "value": 4, "interpolation": "linear"},
    ]
    case.mutate("animation.set_keys", document, object_id=shaped, **channel, keys=keys)
    frames = [0, 2, 5, 9]
    before = _sample(case, document, shaped, channel, frames)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "cycle-unit"))
    text = (Path(saved["package_directory"]) / "scene.tnz").read_text(errors="replace")
    case.assertRegex(text, r"<SimShape[^>]*unit=.inch.")
    reopened, objects = _reopen(case, document, "cycle-unit-reopen")
    _assert_close(case, _sample(case, reopened, objects["Shaped"], channel, frames), before)


@acceptance_case(shared_worker=True)
def complete_expression_is_admitted_and_text_after_it_is_not(case: NativeAcceptance) -> None:
    """An expression with nothing after it, however it nests, is admitted and sampled; the same
    text with a token after it is parse_error (trailing_tokens), which the editor's parser also
    refuses since W6E-3, so the worker's refusal names a syntax error and no native limit
    (SA-7)."""
    document = case.create()
    follower = _peg(case, document, "Follower")
    case.mutate(
        "animation.set_keys",
        document,
        object_id=follower,
        **ROTATION,
        keys=_expression_keys("((1)) + (sin(0) + 2)"),
    )
    _assert_close(case, _sample(case, document, follower, ROTATION, [0, 7]), [3, 3])
    for text in ("(1))", "1 2", "sin(0) 3"):
        error = _refused(case, document, follower, _expression_keys(text))
        case.assertEqual(
            (error["code"], error["details"]["reason"]), ("parse_error", "trailing_tokens"), text
        )
