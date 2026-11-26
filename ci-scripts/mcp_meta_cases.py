"""META assistants and replicators (w5-styles-raster item 20, slices M1 to M4).

A META level (`.tzm`) holds assistant and replicator objects per drawing. These cases check
the type catalog, the objects as drawing content (create, inspect, edit, save, reopen and the
editor's own loader), the lifecycle of META levels and the refusal of foreign files.
"""

from __future__ import annotations

import itertools
import json
from dataclasses import dataclass
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_scene_access_cases import _project, discard, open_scene, project_id
from mcp_studio_palette_cases import call

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

ASSISTANTS = (
    "assistantEllipse",
    "assistantFisheye",
    "assistantLine",
    "assistantPerspective",
    "assistantVanishingPoint",
)
REPLICATORS = (
    "replicatorAffine",
    "replicatorGrid",
    "replicatorJitter",
    "replicatorMirror",
    "replicatorStar",
)


def _types(case: NativeAcceptance) -> dict[str, dict[str, Any]]:
    catalog = case.success("assistants.types", {})
    case.assertEqual(catalog["profile"], "assistants-v1")
    case.assertEqual(catalog["multiplier_limit"], 256)
    return {row["type"]: row for row in catalog["types"]}


def _names(rows: list[dict[str, Any]]) -> set[str]:
    return {row["name"] for row in rows}


@acceptance_case
def assistant_types_list_every_registered_type(case: NativeAcceptance) -> None:
    """List the five assistants and five replicators with their controls; jitter is refused.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    types = _types(case)
    case.assertEqual(sorted(types), sorted(ASSISTANTS + REPLICATORS))
    for name, row in types.items():
        properties = _names(row["properties"])
        case.assertNotIn("enabled", properties, name)
        expected = {"skipFirst", "skipLast"} if name in REPLICATORS else {"magnetism"}
        case.assertLessEqual(expected, properties, name)
        jitter = name == "replicatorJitter"
        case.assertEqual(row["creatable"], not jitter, name)
        case.assertEqual(row["refusal"], "nondeterministic" if jitter else None, name)
    case.assertEqual(_names(types["assistantLine"]["points"]), {"a", "b", "grid0", "grid1"})
    case.assertEqual(_names(types["replicatorMirror"]["points"]), {"a", "b"})
    count = next(row for row in types["replicatorStar"]["properties"] if row["name"] == "count")
    case.assertEqual(count["type"], "int")
    case.assertIsNotNone(count["maximum"])
    magnetism = next(
        row for row in types["assistantLine"]["properties"] if row["name"] == "magnetism"
    )
    case.assertEqual((magnetism["type"], magnetism["minimum"]), ("double", 0))
    case.assertEqual(case.success("assistants.types", {})["types"], list(types.values()))


DRAWING = {"number": 1, "suffix": ""}
DIGEST = r"^sha256:[0-9a-f]{64}$"
OPERATIONS = itertools.count()
GRID_COUNTS = [
    {"name": "countA", "value": 4},
    {"name": "countAInv", "value": 0},
    {"name": "countB", "value": 2},
    {"name": "countBInv", "value": 0},
]


def _point(name: str, x: float, y: float) -> dict[str, Any]:
    return {"name": name, "x": x, "y": y}


def _add(kind: str, points: list[dict[str, Any]], **extra: Any) -> dict[str, Any]:
    return {
        "op": "add",
        "at_index": extra.pop("at_index", 0),
        "type": kind,
        "enabled": True,
        "points": points,
        "properties": extra.pop("properties", []),
    }


def _ref(view: dict[str, Any]) -> dict[str, Any]:
    return {"index": view["index"], "object_digest": view["object_digest"]}


def meta_drawing(case: NativeAcceptance, document: str, name: str = "Guides") -> dict[str, Any]:
    """Create a META level and its drawing 1; return the drawing's target."""
    level = case.mutate("level.create", document, name=name, format="meta")
    case.assertEqual(level["format"], "meta")
    target = {"level_id": level["level_id"], "drawing_id": DRAWING}
    created = case.mutate("drawing.create", document, **target, format="meta")
    case.assertEqual((created["format"], created["object_count"]), ("meta", 0))
    return target


def inspect(case: NativeAcceptance, document: str, target: dict[str, Any]) -> dict[str, Any]:
    """Read a META drawing's objects at the document's current revision."""
    params = {"document_id": document, "expected_revision": case.revisions[document], **target}
    return case.success("assistants.inspect", params)


def edit(
    case: NativeAcceptance, document: str, target: dict[str, Any], operations: list[Any]
) -> dict[str, Any]:
    """Apply one batch of operations to a META drawing."""
    return case.mutate(
        "assistants.edit",
        document,
        **target,
        sharing="all_exposures",
        coordinate_space="drawing_native",
        operations=operations,
    )


def guide_fixture(case: NativeAcceptance, document: str, target: dict[str, Any]) -> dict[str, Any]:
    """A perspective and a line assistant, then a mirror and a 4 by 2 grid replication."""
    return edit(
        case,
        document,
        target,
        [
            _add("assistantPerspective", [_point("o", 0, 0), _point("x", 100, 0)]),
            _add(
                "assistantLine",
                [_point("a", -40, 10), _point("b", 60.123456789012345, 30)],
                at_index=1,
                properties=[{"name": "magnetism", "value": 0.5}],
            ),
            _add("replicatorMirror", [_point("a", 0, 0), _point("b", 0, 50)], at_index=2),
            _add(
                "replicatorGrid",
                [_point("center", 0, 0), _point("a", 20, 0), _point("b", 0, 20)],
                at_index=3,
                properties=GRID_COUNTS,
            ),
        ],
    )


@acceptance_case
def perspective_line_mirror_grid_reopen(case: NativeAcceptance) -> None:
    """Create assistants and an ordered replication, save, reopen and read the same objects.

    The META column does not change the render: META drawings are never rendered.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, _, _ = case.populated_scene()
    target = meta_drawing(case, document)
    column = case.mutate("column.create", document, name="Guides")["column_id"]
    case.mutate("column.expose", document, column_id=column, start_frame=0, length=4, **target)
    before = case.preview(document)
    result = guide_fixture(case, document, target)
    case.assertTrue(result["changed"])
    types = [view["type"] for view in result["objects"]]
    case.assertEqual(
        types, ["assistantPerspective", "assistantLine", "replicatorMirror", "replicatorGrid"]
    )
    case.assertEqual(result["chain_multiplier"], 2 * 8)
    read = inspect(case, document, target)
    case.assertEqual(read["objects"], result["objects"])
    case.assertEqual(read["content_digest"], result["content_digest"])
    case.assertRegex(read["content_digest"], DIGEST)
    case.assertEqual((read["exposures"], read["sharing"]), (4, "all_exposures"))
    line = read["objects"][1]
    case.assertEqual(
        {point["name"]: (point["x"], point["y"]) for point in line["points"]}["a"], (-40, 10)
    )
    case.assertIn({"name": "magnetism", "value": 0.5}, line["properties"])
    case.assertTrue(all(view["editable"] for view in read["objects"]))
    case.assertEqual([view["multiplier"] for view in read["objects"]], [None, None, 2, 8])
    case.assertEqual(case.preview(document), before, "A META edit changed the render")
    vector = case.mutate("level.create", document, name="Ink", format="vector")["level_id"]
    case.mutate("drawing.create", document, level_id=vector, drawing_id=DRAWING, format="vector")
    drawing = case.success("drawing.inspect", {"document_id": document, **target})
    case.assertEqual(drawing["content_digest"], read["content_digest"])
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "meta"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    level = next(
        row
        for row in case.success("scene.summary", {"document_id": reopened})["levels"]
        if row["name"] == "Guides"
    )
    again = inspect(case, reopened, {"level_id": level["level_id"], "drawing_id": DRAWING})
    case.assertEqual(again["objects"], read["objects"])
    case.assertEqual(again["content_digest"], read["content_digest"])
    case.assertEqual(case.preview(reopened), before)


@dataclass
class Drawing:
    """A META drawing of a case and the objects it must still hold after a refusal."""

    document: str
    target: dict[str, Any]
    objects: list[Any]


def _refused(
    case: NativeAcceptance, drawing: Drawing, operations: list[Any], code: str
) -> dict[str, Any]:
    params = {
        "document_id": drawing.document,
        "expected_revision": case.revisions[drawing.document],
        "operation_id": f"refused-{code}-{next(OPERATIONS)}",
        **drawing.target,
        "sharing": "all_exposures",
        "coordinate_space": "drawing_native",
        "operations": operations,
    }
    error = case.failure("assistants.edit", params)
    case.assertEqual(error["code"], code, error)
    after = inspect(case, drawing.document, drawing.target)["objects"]
    case.assertEqual(after, drawing.objects)
    return error


@acceptance_case
def assistant_edits_refuse_before_changing(case: NativeAcceptance) -> None:
    """Refuse stale references, uncreatable types, bad values and degenerate controls.

    Each refusal names its reason and leaves the revision and the objects unchanged; an
    exact no-op keeps the revision.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Meta refusals")
    target = meta_drawing(case, document)
    first = guide_fixture(case, document, target)["objects"]
    line = first[1]
    moved = edit(case, document, target, [{"op": "move", "object": _ref(line), "to_index": 0}])
    case.assertEqual(moved["objects"][0]["object_digest"], line["object_digest"])
    drawing = Drawing(document, target, inspect(case, document, target)["objects"])
    stale = _refused(case, drawing, [{"op": "remove", "object": _ref(first[0])}], "stale_target")
    case.assertEqual(stale["details"]["reason"], "object_changed")
    for kind, refusal in (
        ("assistantRuler", "unregistered"),
        ("replicatorJitter", "nondeterministic"),
    ):
        error = _refused(case, drawing, [_add(kind, [])], "unsupported_kind")
        case.assertEqual(error["details"]["refusal"], refusal)
    strong = [{"name": "magnetism", "value": 2}]
    error = _refused(
        case, drawing, [_add("assistantLine", [], properties=strong)], "invalid_params"
    )
    case.assertEqual(error["details"]["reason"], "out_of_range")
    error = _refused(case, drawing, [_add("assistantLine", [_point("c", 0, 0)])], "invalid_params")
    case.assertEqual(error["details"]["reason"], "unknown_point")
    same = [_point("a", 5, 5), _point("b", 5, 5)]
    _refused(case, drawing, [_add("assistantLine", same)], "unsupported_geometry")
    flat = [_point("center", 0, 0), _point("a", 10, 0), _point("b", 20, 0)]
    _refused(case, drawing, [_add("replicatorGrid", flat)], "unsupported_geometry")
    star = [_point("center", 0, 0), _point("a", 0, 9)]
    many = [{"name": "count", "value": 31}]
    _refused(case, drawing, [_add("replicatorStar", star, properties=many)], "resource_limit")
    revision = case.revisions[document]
    noop = {"op": "update", "object": _ref(drawing.objects[0]), "enabled": None}
    unchanged = edit(case, document, target, [{**noop, "points": [], "properties": []}])
    case.assertFalse(unchanged["changed"])
    case.assertEqual(case.revisions[document], revision)


SECOND = {"number": 2, "suffix": ""}
THIRD = {"number": 3, "suffix": "a"}


def _level_row(case: NativeAcceptance, document: str, name: str) -> dict[str, Any]:
    levels = case.success("scene.summary", {"document_id": document})["levels"]
    return next(row for row in levels if row["name"] == name)


def _copies_keep_objects(case: NativeAcceptance, document: str, target: dict[str, Any]) -> None:
    """drawing.clone and drawing.renumber keep a drawing's objects exactly."""
    objects = inspect(case, document, target)["objects"]
    level = target["level_id"]
    clone = case.mutate("drawing.clone", document, **target, destination_drawing_id=SECOND)
    case.assertEqual((clone["format"], clone["object_count"]), ("meta", len(objects)))
    second = {"level_id": level, "drawing_id": SECOND}
    case.assertEqual(inspect(case, document, second)["objects"], objects)
    case.mutate(
        "drawing.renumber",
        document,
        level_id=level,
        sharing="all_exposures",
        mapping=[{"drawing_id": SECOND, "destination_drawing_id": THIRD}],
    )
    third = {"level_id": level, "drawing_id": THIRD}
    case.assertEqual(inspect(case, document, third)["objects"], objects)
    removed = case.mutate("drawing.remove", document, **third)
    case.assertEqual(removed["removed"], THIRD)


def _duplicate_is_independent(case: NativeAcceptance, document: str, level: str) -> str:
    """level.duplicate makes an independent META level: editing it leaves the source."""
    source = {"level_id": level, "drawing_id": DRAWING}
    before = inspect(case, document, source)
    copy = case.mutate("level.duplicate", document, level_id=level, name="Guides copy")
    case.assertEqual(copy["level"]["format"], "meta")
    target = {"level_id": copy["level"]["level_id"], "drawing_id": DRAWING}
    copied = inspect(case, document, target)
    case.assertEqual(copied["objects"], before["objects"])
    edit(case, document, target, [{"op": "remove", "object": _ref(copied["objects"][0])}])
    case.assertEqual(inspect(case, document, source)["objects"], before["objects"])
    return target["level_id"]


@acceptance_case
def clone_duplicate_remove_collect(case: NativeAcceptance) -> None:
    """META levels and drawings take the level and drawing lifecycle; no setting applies.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Meta lifecycle")
    target = meta_drawing(case, document)
    level = target["level_id"]
    guide_fixture(case, document, target)
    _copies_keep_objects(case, document, target)
    copy = _duplicate_is_independent(case, document, level)
    renamed = case.mutate("level.rename", document, level_id=copy, name="Guides two")
    case.assertEqual(renamed["level"]["format"], "meta")
    described = case.success("level.inspect", {"document_id": document, "level_id": level})
    case.assertEqual(described["format"], "meta")
    case.assertFalse(
        any(
            row["applicable"]
            for row in described["settings"].values()
            if isinstance(row, dict) and "applicable" in row
        )
    )
    params = case.write_params(document, {"level_id": level, "settings": {"dpi": 240}})
    error = case.failure("level.settings.set", params)
    case.assertIn("not_applicable", json.dumps(error), error)
    cast = case.success(
        "cast.list", {"document_id": document, "expected_revision": case.revisions[document]}
    )
    kinds = {row["name"]: (row["kind"], row["format"]) for row in cast["items"]}
    case.assertEqual(kinds["Guides"], ("meta", "meta"))
    case.mutate("level.remove", document, level_id=copy, exposure_policy="refuse")
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "life"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    again = _level_row(case, reopened, "Guides")
    case.assertEqual(again["format"], "meta")
    reread = inspect(case, reopened, {"level_id": again["level_id"], "drawing_id": DRAWING})
    case.assertEqual(reread["objects"], inspect(case, document, target)["objects"])


def _saved_meta_package(case: NativeAcceptance, name: str) -> tuple[Path, dict[str, Any]]:
    document = case.create(name)
    target = meta_drawing(case, document)
    guide_fixture(case, document, target)
    read = inspect(case, document, target)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    return Path(saved["package_directory"]), read


def _open_user_scene(
    case: NativeAcceptance, package: Path, name: str
) -> tuple[dict[str, Any], Path]:
    scene = _project(package, case.inputs / name, name, "drawings")
    opened = open_scene(case, case.worker, scene, project_id(case, case.worker, name))
    return opened, scene


@acceptance_case
def inventory_reports_meta(case: NativeAcceptance) -> None:
    """The editor's loader reads a saved META level back with the same objects (P-M5, P-M8).

    A read-only user scene loads its .tzm through the helper pre-parse; its inventory
    reports kind meta, and assistants.inspect and drawing.inspect read the same objects and
    digest as the document that saved it.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    package, read = _saved_meta_package(case, "MetaUser")
    opened, _ = _open_user_scene(case, package, "MetaUser")
    document = opened["document_id"]
    level = _level_row(case, document, "Guides")
    case.assertEqual((level["format"], level["kind"]), ("meta", "meta"))
    target = {"level_id": level["level_id"], "drawing_id": DRAWING}
    params = {"document_id": document, "expected_revision": "0", **target}
    user = call(case, case.worker, "assistants.inspect", params)
    case.assertEqual(user["objects"], read["objects"])
    case.assertEqual(user["content_digest"], read["content_digest"])
    drawing = call(case, case.worker, "drawing.inspect", {"document_id": document, **target})
    case.assertEqual(drawing["content_digest"], read["content_digest"])
    discard(case, case.worker, document)


MALFORMED = {
    "version": lambda text: text.replace('"version": 0', '"version": 1'),
    "nan": lambda text: text.replace('"magnetism": 0.5', '"magnetism": -nan'),
    "range": lambda text: text.replace('"magnetism": 0.5', '"magnetism": 7'),
    "escape": lambda text: text.replace('"tzm"', '"\\u0074zm"', 1),
    "nesting": lambda text: text.replace(
        '"objects":', '"deep": ' + "[" * 20 + "]" * 20 + ', "objects":', 1
    ),
    "infinity": lambda text: text.replace('"objects":', '"note": -inf, "objects":', 1),
}


@acceptance_case
def malformed_tzm_refused_not_rewritten(case: NativeAcceptance) -> None:
    """A malformed or unknown-version .tzm is a named row, never loaded or rewritten.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    package, _ = _saved_meta_package(case, "MetaBad")
    tzm = next((package / "assets").glob("*.tzm"))
    original = tzm.read_text()
    case.assertIn('"magnetism": 0.5', original)
    for label, damage in MALFORMED.items():
        damaged = damage(original)
        case.assertNotEqual(damaged, original, label)
        tzm.write_text(damaged)
        opened, scene = _open_user_scene(case, package, f"MetaBad{label}")
        document = opened["document_id"]
        rows = [row for row in opened["content"]["unsupported"] if row["name"] == "Guides"]
        case.assertEqual([row["reason"] for row in rows], ["unsupported_meta"], label)
        files = list((scene.parent.parent / "drawings").glob("*.tzm"))
        case.assertEqual([path.read_text() for path in files], [damaged], label)
        discard(case, case.worker, document)
        case.assertEqual([path.read_text() for path in files], [damaged], label)
    tzm.write_text(original)


def _preview(
    case: NativeAcceptance, document: str, target: dict[str, Any], **extra: Any
) -> dict[str, Any]:
    params = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        **target,
        "coordinate_space": "drawing_native",
        "guide_samples": [],
        **extra,
    }
    return case.success("assistants.preview", params)


def _copies(result: dict[str, Any]) -> dict[tuple[int, ...], list[tuple[float, float]]]:
    return {
        tuple(copy["replicator_path"]): [
            (round(point["x"], 9), round(point["y"], 9)) for point in copy["points"]
        ]
        for copy in result["copies"]
    }


@acceptance_case
def preview_geometry(case: NativeAcceptance) -> None:
    """Replicate a polyline through a mirror and a grid, and read a line's guideline.

    The copies are the mirror image across x = 0 and the grid's shift by 30 along x, each
    named by the replicators that made it; a disabled replicator takes no part; too many
    points are refused before computing.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Meta preview")
    target = meta_drawing(case, document)
    grid = [_point("center", 0, 0), _point("a", 30, 0), _point("b", 0, 30)]
    counts = [{"name": "countB", "value": 1}, *GRID_COUNTS[1:2], *GRID_COUNTS[3:]]
    counts.append({"name": "countA", "value": 2})
    objects = edit(
        case,
        document,
        target,
        [
            _add("replicatorMirror", [_point("a", 0, 0), _point("b", 0, 50)]),
            _add("replicatorGrid", grid, at_index=1, properties=counts),
            _add(
                "assistantLine",
                [_point("a", 0, 0), _point("b", 40, 0)],
                at_index=2,
                properties=[{"name": "magnetism", "value": 0.5}],
            ),
        ],
    )["objects"]
    polyline = [{"x": 10, "y": 5}, {"x": 20, "y": 15}]
    result = _preview(case, document, target, polyline=polyline, guide_samples=[{"x": 5, "y": 20}])
    case.assertEqual(
        _copies(result),
        {
            (): [(10, 5), (20, 15)],
            (0,): [(-10, 5), (-20, 15)],
            (1,): [(40, 5), (50, 15)],
            (0, 1): [(20, 5), (10, 15)],
        },
    )
    case.assertEqual(result["points_total"], 8)
    case.assertEqual(result["content_digest"], inspect(case, document, target)["content_digest"])
    line = [guide for guide in result["guides"] if guide["object_index"] == 2]
    case.assertTrue(line, result["guides"])
    case.assertAlmostEqual(line[0]["nearest"]["y"], 0)
    case.assertAlmostEqual(line[0]["nearest"]["x"], 5)
    case.assertAlmostEqual(line[0]["magnetism"], 0.5)
    off = {"op": "update", "object": _ref(objects[0]), "enabled": False}
    edit(case, document, target, [{**off, "points": [], "properties": []}])
    single = _preview(case, document, target, polyline=polyline)
    case.assertEqual(sorted(_copies(single)), [(), (1,)])
    many = [{"x": index % 100, "y": index // 100} for index in range(4096)]
    wide = {"op": "update", "object": _ref(inspect(case, document, target)["objects"][1])}
    edit(
        case,
        document,
        target,
        [{**wide, "enabled": None, "points": [], "properties": [{"name": "countA", "value": 32}]}],
    )
    params = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        **target,
        "coordinate_space": "drawing_native",
        "polyline": many,
        "guide_samples": [],
    }
    case.assertEqual(case.failure("assistants.preview", params)["code"], "resource_limit")
