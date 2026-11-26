"""Plastic meshes, rigidity and skeletons (contract w6-deformers R6) and their render check."""

from __future__ import annotations

import sys
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_deformer_cases import _worker_png
from mcp_gradient_cases import _batch_matches
from mcp_native_oracle import decode_file
from mcp_runtime_cases import _environment, _use_worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance


def _plastic_render(case: NativeAcceptance, *probes: str) -> dict[str, Any]:
    params = {"probes": list(probes)} if probes else {}
    return case.success("runtime.inspect", params)["graphics"]["plastic_render"]


@acceptance_case
def plastic_render_is_checked_inside_the_worker(case: NativeAcceptance) -> None:
    """Report PA-2's in-worker Plastic render check: not run, then qualified, cached.

    render.capabilities carries the same verdict. Under Qt's offscreen platform on macOS,
    which has no OpenGL, the check is unavailable.
    """
    case.assertEqual(
        _plastic_render(case), {"status": "not_run", "reason": "probe_not_run", "elapsed_ms": 0}
    )
    checked = _plastic_render(case, "graphics")
    case.assertEqual((checked["status"], checked["reason"]), ("qualified", None), checked)
    case.assertEqual(_plastic_render(case), checked)
    capabilities = case.success("render.capabilities", {})
    case.assertEqual(capabilities["graphics"]["plastic_render"], checked)
    if sys.platform != "darwin":
        return
    with _environment(QT_QPA_PLATFORM="offscreen"):
        _use_worker(case, "offscreen")
        unavailable = _plastic_render(case, "graphics")
    case.assertEqual(unavailable["status"], "unavailable", unavailable)
    case.assertEqual(unavailable["reason"], "cleared_tile", unavailable)


FIRST = {"number": 1, "suffix": ""}
SPACE = {"sharing": "all_exposures", "coordinate_space": "raster_pixels_lower_left"}
RED = {"r": 220, "g": 30, "b": 30, "a": 255}
OPTIONS = {"edge_length_inch": 0.05, "margin_px": 2, "max_vertices": 1000}
DPI = 120


def _bar_column(case: NativeAcceptance, document: str, rows: int = 2) -> dict[str, str]:
    """A 32 by 32 RGBA drawing at 120 DPI with an 8 by 24 red bar in its middle, exposed."""
    level = case.mutate("level.create", document, name="Bar", format="rgba8")["level_id"]
    target = {"level_id": level, "drawing_id": FIRST}
    case.mutate("drawing.create", document, **target, format="rgba8", width=32, height=32, dpi=DPI)
    bar = {
        "kind": "area",
        "mask": {"kind": "rect", "rect": {"x": 12, "y": 4, "width": 8, "height": 24}},
    }
    fill = {"color": RED, "fill_depth": 0, "empty_only": False}
    case.mutate("raster.fill", document, **target, **SPACE, mode=bar, toonz_raster=None, rgba8=fill)
    column = case.mutate("column.create", document, name="Bar")["column_id"]
    case.mutate("column.expose", document, column_id=column, **target, start_frame=0, length=rows)
    return {"level": level, "column": column}


def _mesh(case: NativeAcceptance, document: str, column: str, **options: Any) -> dict[str, Any]:
    arguments = {**OPTIONS, **options}
    return case.mutate(
        "plastic.mesh.create", document, column_id=column, name="Bar_mesh", **arguments
    )


def _read(case: NativeAcceptance, document: str, tool: str, **params: Any) -> dict[str, Any]:
    """A read at the document's current revision."""
    revision = case.revisions[document]
    return case.success(tool, {"document_id": document, "expected_revision": revision, **params})


def _inspect_mesh(case: NativeAcceptance, document: str, level: str) -> list[dict[str, Any]]:
    return _read(case, document, "plastic.mesh.inspect", level_id=level, drawing_id=FIRST)["meshes"]


def _objects(case: NativeAcceptance, document: str) -> dict[str, dict[str, Any]]:
    objects = _read(case, document, "rig.inspect")["objects"]
    return {item["column_id"]: item for item in objects if item.get("column_id")}


def _refused(
    case: NativeAcceptance, document: str, tool: str, params: dict[str, Any], code: str
) -> dict[str, Any]:
    revision = case.revisions[document]
    error = case.failure(
        tool,
        {"document_id": document, "expected_revision": revision, "operation_id": tool, **params},
    )
    case.assertEqual(error["code"], code, error)
    case.assertEqual(case.revisions[document], revision)
    return error


@acceptance_case
def mesh_create_budget_and_wiring(case: NativeAcceptance) -> None:
    """DRW-20 #1, F1: a raster column's drawing becomes a mesh level and a mesh column wired as
    the editor's Create Mesh wires it; the vertex budget and empty drawings are refused before
    any change; the mesh survives save and reopen exactly."""
    document = case.create("Mesh")
    bar = _bar_column(case, document)
    empty = case.mutate("level.create", document, name="Blank", format="rgba8")["level_id"]
    blank = {"level_id": empty, "drawing_id": FIRST}
    case.mutate("drawing.create", document, **blank, format="rgba8", width=8, height=8, dpi=DPI)
    hollow = case.mutate("column.create", document, name="Blank")["column_id"]
    case.mutate("column.expose", document, column_id=hollow, **blank, start_frame=0, length=1)
    budget = {"column_id": bar["column"], "name": "Bar_mesh", **OPTIONS, "max_vertices": 16}
    error = _refused(case, document, "plastic.mesh.create", budget, "resource_limit")
    case.assertEqual(error["details"]["reason"], "vertex_budget", error)
    nothing = {"column_id": hollow, "name": "Blank_mesh", **OPTIONS}
    error = _refused(case, document, "plastic.mesh.create", nothing, "unsupported_geometry")
    case.assertEqual(error["details"]["reason"], "empty_mesh", error)
    created = _mesh(case, document, bar["column"])
    case.assertEqual(created["source_kind"], "raster")
    case.assertEqual(created["texture_column_id"], bar["column"])
    case.assertEqual([item["drawing_id"] for item in created["meshes"]], [FIRST])
    built = created["meshes"][0]
    case.assertGreaterEqual(built["vertices"], 3)
    case.assertLessEqual(built["vertices"], 1000)
    objects = _objects(case, document)
    mesh_object = objects[created["mesh_column_id"]]
    texture = objects[bar["column"]]
    case.assertEqual(texture["parent_id"], mesh_object["object_id"])
    case.assertEqual(mesh_object["parent_handle"], texture["parent_handle"])
    case.assertEqual(mesh_object["name"], "Bar_mesh")
    mesh_cells = {"document_id": document, "column_id": created["mesh_column_id"]}
    cells = case.success("column.cells", {**mesh_cells, "start_frame": 0, "length": 3})
    shown = [cell.get("drawing_id") for cell in cells["cells"]]
    case.assertEqual(shown[:2], [FIRST, FIRST], cells)
    meshes = _inspect_mesh(case, document, created["mesh_level_id"])
    bar_drawing = {"level_id": bar["level"], "drawing_id": FIRST}
    pinned = {"document_id": document, "expected_revision": case.revisions[document]}
    error = case.failure("plastic.mesh.inspect", {**pinned, **bar_drawing})
    case.assertEqual(
        (error["code"], error["details"]["reason"]), ("unsupported_level", "not_a_mesh_level")
    )
    vertices = [vertex for mesh in meshes for vertex in mesh["vertices"]]
    case.assertEqual(len(vertices), built["vertices"])
    case.assertEqual(sum(len(mesh["faces"]) for mesh in meshes), built["faces"])
    # The bar spans 8 by 24 pixels at 120 DPI around the centre; the mesh adds its margin.
    reach = (4 + 2 + 1) / DPI, (12 + 2 + 1) / DPI
    case.assertTrue(all(abs(v["x"]) <= reach[0] and abs(v["y"]) <= reach[1] for v in vertices))
    case.assertTrue(all(v["rigidity"] == 1 for v in vertices))
    again = {"column_id": bar["column"], "name": "Other", **OPTIONS}
    error = _refused(case, document, "plastic.mesh.create", again, "unsupported_target")
    case.assertEqual(error["details"]["reason"], "already_meshed", error)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "mesh"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    levels = case.success("scene.summary", {"document_id": reopened})["levels"]
    level = next(item["level_id"] for item in levels if item["name"] == "Bar_mesh")
    case.assertEqual(_inspect_mesh(case, reopened, level), meshes)


@acceptance_case
def mesh_create_refusals_before_change(case: NativeAcceptance) -> None:
    """PA-1, PA-3, PA-4: a remapped column, a name in use, a mesh column and a missing column
    are refused with the revision unchanged."""
    document = case.create("MeshRefusals")
    bar = _bar_column(case, document, rows=3)
    taken = {"column_id": bar["column"], "name": "Bar", **OPTIONS}
    _refused(case, document, "plastic.mesh.create", taken, "name_conflict")
    missing = {"column_id": "column_missing", "name": "M", **OPTIONS}
    _refused(case, document, "plastic.mesh.create", missing, "invalid_handle")
    reverse = {"kind": "preset", "preset": "reverse", "start_row": 0, "length": 3}
    case.mutate("column.remap.set", document, column_id=bar["column"], remap=reverse)
    remapped = {"column_id": bar["column"], "name": "M", **OPTIONS}
    error = _refused(case, document, "plastic.mesh.create", remapped, "unsupported_target")
    case.assertEqual(error["details"]["reason"], "time_remap_active", error)


@acceptance_case
def rigidity_and_remesh_report_their_changes(case: NativeAcceptance) -> None:
    """DRW-20 #3, #4: rigidity writes only flexible or rigid and survives reopen; a remesh
    rebuilds from the texture, resets rigidity and reports its drawings."""
    document = case.create("Rigidity")
    bar = _bar_column(case, document)
    created = _mesh(case, document, bar["column"])
    level = created["mesh_level_id"]
    target = {"level_id": level, "drawing_id": FIRST, "mesh_index": 0}
    rigid = [{"index": 0, "rigidity": "rigid"}, {"index": 1, "rigidity": "rigid"}]
    changed = case.mutate("plastic.rigidity.set", document, **target, vertices=rigid)
    case.assertEqual(changed["changed_vertices"], 2)
    revision = case.revisions[document]
    same = case.mutate("plastic.rigidity.set", document, **target, vertices=rigid)
    case.assertEqual((same["changed_vertices"], same["revision"]), (0, revision))
    meshes = _inspect_mesh(case, document, level)
    case.assertEqual([v["rigidity"] for v in meshes[0]["vertices"][:3]], [10000, 10000, 1])
    outside = {**target, "vertices": [{"index": 4095, "rigidity": "rigid"}]}
    _refused(case, document, "plastic.rigidity.set", outside, "invalid_params")
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "rigid"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    levels = case.success("scene.summary", {"document_id": reopened})["levels"]
    copy = next(item["level_id"] for item in levels if item["name"] == "Bar_mesh")
    case.assertEqual(_inspect_mesh(case, reopened, copy), meshes)
    remeshed = case.mutate(
        "plastic.mesh.remesh",
        document,
        level_id=level,
        drawing_ids=[FIRST],
        **{**OPTIONS, "edge_length_inch": 0.1},
    )
    case.assertEqual(remeshed["rigidity_reset"], True)
    case.assertEqual(remeshed["skeleton_vertices_outside"], [])
    case.assertEqual([d["drawing_id"] for d in remeshed["drawings"]], [FIRST])
    case.assertLess(remeshed["drawings"][0]["vertices"], created["meshes"][0]["vertices"])
    after = _inspect_mesh(case, document, level)
    case.assertTrue(all(v["rigidity"] == 1 for mesh in after for v in mesh["vertices"]))
    case.assertEqual(sum(len(m["vertices"]) for m in after), remeshed["drawings"][0]["vertices"])


def _vertex(name: str, parent: int, x: float, y: float) -> dict[str, Any]:
    return {"name": name, "parent": parent, "position": {"x": x, "y": y}}


ARM = [_vertex("Root", -1, 0, -0.08), _vertex("Mid", 0, 0, 0), _vertex("Tip", 1, 0, 0.08)]


def _rig(case: NativeAcceptance, document: str) -> dict[str, str]:
    """The bar's mesh with skeleton 1 (Root, Mid, Tip) on its mesh column."""
    bar = _bar_column(case, document)
    created = _mesh(case, document, bar["column"])
    column = created["mesh_column_id"]
    case.mutate("plastic.skeleton.create", document, column_id=column, skeleton_id=1, vertices=ARM)
    return {**bar, "mesh_column": column, "mesh_level": created["mesh_level_id"]}


def _skeletons(case: NativeAcceptance, document: str, column: str) -> dict[str, Any]:
    return _read(case, document, "plastic.skeleton.inspect", column_id=column, frame=0)


def _edit(case: NativeAcceptance, document: str, column: str, edit: dict, skeleton: int = 1):
    return case.mutate(
        "plastic.skeleton.edit", document, column_id=column, skeleton_id=skeleton, edit=edit
    )


def _rename(name: str, new_name: str, shared: str = "refuse_if_shared") -> dict[str, Any]:
    return {
        "kind": "rename_vertex",
        "name": name,
        "new_name": new_name,
        "shared_animation_policy": shared,
        "handle_policy": "refuse",
    }


@acceptance_case
def skeleton_edit_rename_policies(case: NativeAcceptance) -> None:
    """DRW-20 #2, F2 (PA-5): skeletons in inches; a rename never joins animation and splits a
    shared name only on request; the root stays; limits and rest moves are separate writes;
    delete and detach follow the native order; the rig survives save and reopen."""
    document = case.create("Skeleton")
    rig = _rig(case, document)
    column = rig["mesh_column"]
    inspected = _skeletons(case, document, column)
    case.assertEqual(inspected["active_skeleton_id"], 1)
    vertices = inspected["skeletons"][0]["vertices"]
    case.assertEqual([v["name"] for v in vertices], ["Root", "Mid", "Tip"])
    case.assertEqual([v["parent"] for v in vertices], [-1, 0, 1])
    case.assertEqual([v["hook_number"] for v in vertices], [1, 2, 3])
    case.assertEqual(vertices[2]["rest"], {"x": 0, "y": 0.08})
    case.assertEqual(vertices[2]["deformed"], vertices[2]["rest"])
    kinds = {item["kind"] for item in inspected["dependents"]}
    case.assertEqual(kinds, {"child_object"})
    second = [_vertex("Root", -1, 0, -0.08), _vertex("Tip", 0, 0, 0.08)]
    case.mutate(
        "plastic.skeleton.create", document, column_id=column, skeleton_id=2, vertices=second
    )
    target = {"column_id": column, "skeleton_id": 1}
    joined = {**target, "edit": _rename("Tip", "Root")}
    _refused(case, document, "plastic.skeleton.edit", joined, "name_conflict")
    shared = {**target, "edit": _rename("Tip", "End")}
    error = _refused(case, document, "plastic.skeleton.edit", shared, "has_dependents")
    case.assertEqual(error["details"]["reason"], "shared_animation", error)
    split = _edit(case, document, column, _rename("Tip", "End", "move_channels"))
    case.assertEqual(split["moved_channels"], ["angle", "distance", "so"])
    case.assertEqual([v["name"] for v in split["vertices"]], ["Root", "Mid", "End"])
    knee = _edit(case, document, column, _rename("Mid", "Knee"))
    case.assertEqual(knee["moved_channels"], [])
    root = {
        **target,
        "edit": {"kind": "remove_vertex", "name": "Root", "dependents_policy": "refuse"},
    }
    error = _refused(case, document, "plastic.skeleton.edit", root, "invalid_params")
    case.assertEqual(error["details"]["reason"], "root_vertex", error)
    twice = {**target, "edit": {"kind": "add_vertex", "vertex": _vertex("Knee", 0, 0.05, 0)}}
    _refused(case, document, "plastic.skeleton.edit", twice, "name_conflict")
    limits = {"kind": "set_limits", "name": "Knee", "min_angle": -45, "max_angle": 45}
    limited = _edit(case, document, column, {**limits, "interpolate": False})
    case.assertEqual(
        [(v["min_angle"], v["max_angle"], v["interpolate"]) for v in limited["vertices"]][1],
        (-45, 45, False),
    )
    revision = case.revisions[document]
    same = _edit(case, document, column, {**limits, "interpolate": False})
    case.assertEqual(same["revision"], revision)
    moved = _edit(
        case,
        document,
        column,
        {"kind": "move_rest", "name": "Knee", "position": {"x": 0.01, "y": 0}},
    )
    case.assertEqual(moved["vertices"][1]["rest"], {"x": 0.01, "y": 0})
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "rig"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    columns = case.success("scene.summary", {"document_id": reopened})["columns"]
    copy = next(item["column_id"] for item in columns if item["name"] == "Bar_mesh")
    before = _skeletons(case, document, column)
    after = _skeletons(case, reopened, copy)
    case.assertEqual(after["skeletons"], before["skeletons"])
    deleted = case.mutate(
        "plastic.skeleton.delete",
        document,
        column_id=column,
        skeleton_id=2,
        keys_policy="refuse_if_selected",
    )
    case.assertEqual((deleted["removed_keys"], deleted["deformation_removed"]), (0, False))
    detached = case.mutate(
        "plastic.deformation.detach", document, column_id=column, dependents_policy="refuse"
    )
    case.assertEqual((detached["skeletons_removed"], detached["keys_removed"]), (1, 0))
    missing = {"column_id": column, "frame": 0}
    error = case.failure(
        "plastic.skeleton.inspect",
        {"document_id": document, "expected_revision": case.revisions[document], **missing},
    )
    case.assertEqual(error["code"], "not_found", error)


def _opaque(path: Path) -> int:
    _width, _height, pixels = decode_file(path)
    return sum(1 for pixel in pixels if pixel[3] > 0)


@acceptance_case
def plastic_render_matches_the_batch_renderer(case: NativeAcceptance) -> None:
    """PA-2, P11 open item: a Plastic rig renders in the worker, through the preflight's own
    Plastic check, and equals the batch renderer's frame of the saved package exactly."""
    document = case.create("PlasticRender")
    _rig(case, document)
    rendered = _worker_png(case, document, 0, case.directory / "worker")
    case.assertGreater(_opaque(rendered), 0, "the Plastic frame is blank")
    check = case.success("runtime.inspect", {})["graphics"]["plastic_render"]
    case.assertEqual(check["status"], "qualified", check)
    _batch_matches(case, document, rendered, "plastic-batch", 0)


def _animation(case: NativeAcceptance, document: str, tool: str, **params: Any) -> dict[str, Any]:
    """An animation read, which takes no expected revision."""
    return case.success(tool, {"document_id": document, **params})


def _plastic_keys(
    case: NativeAcceptance, document: str, column: str, channel: str, **target: Any
) -> list[dict[str, Any]]:
    unit = {"vertex_angle": "degree", "vertex_distance": "inch"}.get(channel, "scalar")
    params = {"column_id": column, "channel": channel, "unit": unit, **target}
    return _animation(case, document, "animation.keys", **params)["keys"]


def _key(frame: int, value: float, interpolation: str = "linear") -> dict[str, Any]:
    return {"frame": frame, "value": value, "interpolation": interpolation}


def _tip(case: NativeAcceptance, document: str, column: str, frame: int) -> dict[str, float]:
    inspected = _read(case, document, "plastic.skeleton.inspect", column_id=column, frame=frame)
    return inspected["skeletons"][0]["vertices"][2]["deformed"]


def _plastic_channel_refusals(case: NativeAcceptance, document: str, column: str) -> None:
    """PA-8 refusals: each leaves the revision unchanged."""
    ids = {"column_id": column, "channel": "plastic_skeleton_id", "unit": "scalar"}
    error = _refused(
        case,
        document,
        "animation.set_keys",
        {**ids, "keys": [_key(4, 5, "constant")]},
        "invalid_argument",
    )
    case.assertEqual(error["details"]["reason"], "skeleton_id_value", error)
    error = _refused(
        case, document, "animation.set_keys", {**ids, "keys": [_key(4, 1)]}, "invalid_argument"
    )
    case.assertEqual(error["details"]["reason"], "constant_keys", error)
    distance = {"column_id": column, "channel": "vertex_distance", "unit": "inch"}
    unnamed = {**distance, "keys": [_key(0, 0)]}
    _refused(case, document, "animation.set_keys", unnamed, "invalid_params")
    unknown = {**unnamed, "plastic_vertex": "Elbow"}
    _refused(case, document, "animation.set_keys", unknown, "unsupported_channel")
    native = {**unnamed, "plastic_vertex": "Tip", "unit": "native_fxLength"}
    _refused(case, document, "animation.set_keys", native, "invalid_unit")


def _plastic_listing(case: NativeAcceptance, document: str, column: str) -> None:
    """animation.channels of a mesh column: the skeleton id and three channels per vertex."""
    listed = _animation(case, document, "animation.channels", column_id=column)
    case.assertEqual(listed["value_space"], "plastic")
    names = [(c["channel"], c["target"].get("plastic_vertex")) for c in listed["channels"]]
    vertex = ["vertex_angle", "vertex_distance", "vertex_so"]
    expected = [("plastic_skeleton_id", None)]
    expected += [(channel, name) for name in ("Root", "Mid", "Tip") for channel in vertex]
    case.assertEqual(sorted(names, key=str), sorted(expected, key=str))
    ids = listed["channels"][[n for n, _ in names].index("plastic_skeleton_id")]
    case.assertEqual(
        (ids["kind"], ids["interpolations"], ids["value_bounds"]),
        ("plastic_skeleton_id", ["constant"], [1, 1]),
    )
    tip = _animation(case, document, "animation.channels", column_id=column, plastic_vertex="Tip")
    units = {c["channel"]: (c["unit"], c["kind"], c["writable"]) for c in tip["channels"]}
    case.assertEqual(
        units,
        {
            "vertex_angle": ("degree", "plastic_vertex", True),
            "vertex_distance": ("inch", "plastic_vertex", True),
            "vertex_so": ("scalar", "plastic_vertex", True),
        },
    )


def _skeleton_ids_and_reopen(case: NativeAcceptance, document: str, column: str) -> None:
    """Skeleton-id keys select skeleton 2 from frame 3; PA-8 refusals; the keys reopen."""
    case.mutate(
        "plastic.skeleton.create",
        document,
        column_id=column,
        skeleton_id=2,
        vertices=[_vertex("Root", -1, 0, -0.08), _vertex("Tip", 0, 0, 0.08)],
    )
    selected = [_key(0, 1, "constant"), _key(3, 2, "constant")]
    keyed = case.mutate(
        "animation.set_keys",
        document,
        column_id=column,
        channel="plastic_skeleton_id",
        unit="scalar",
        keys=selected,
    )
    case.assertEqual([k["value"] for k in keyed["keys"]], [1, 2])
    for frame, active in ((0, 1), (2, 1), (3, 2)):
        inspected = _read(case, document, "plastic.skeleton.inspect", column_id=column, frame=frame)
        case.assertEqual(inspected["active_skeleton_id"], active, frame)
    _plastic_channel_refusals(case, document, column)
    error = _refused(
        case,
        document,
        "plastic.skeleton.delete",
        {"column_id": column, "skeleton_id": 2, "keys_policy": "refuse_if_selected"},
        "has_dependents",
    )
    case.assertEqual(
        (error["details"]["reason"], error["details"]["frames"]), ("selecting_keys", [3])
    )
    before = {
        channel: _plastic_keys(case, document, column, channel, plastic_vertex="Tip")
        for channel in ("vertex_angle", "vertex_distance")
    }
    before_ids = _plastic_keys(case, document, column, "plastic_skeleton_id")
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "keys"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    columns = case.success("scene.summary", {"document_id": reopened})["columns"]
    copy = next(item["column_id"] for item in columns if item["name"] == "Bar_mesh")
    for channel, keys in before.items():
        case.assertEqual(_plastic_keys(case, reopened, copy, channel, plastic_vertex="Tip"), keys)
    case.assertEqual(_plastic_keys(case, reopened, copy, "plastic_skeleton_id"), before_ids)


@acceptance_case
def plastic_channels_key_vertices_and_skeleton_ids(case: NativeAcceptance) -> None:
    """PA-8, DRW-21 F2: a mesh column lists its Plastic channels; the key tools write vertex
    angles in degrees, distances in the skeleton's inches and skeleton ids as constant keys of
    attached skeletons; the deformed skeleton follows the keys and they survive reopen."""
    document = case.create("PlasticChannels")
    rig = _rig(case, document)
    column = rig["mesh_column"]
    _plastic_listing(case, document, column)
    target = {"column_id": column, "plastic_vertex": "Tip"}
    longer = [_key(0, 0), _key(2, 0.05)]
    written = case.mutate(
        "animation.set_keys",
        document,
        **target,
        channel="vertex_distance",
        unit="inch",
        keys=longer,
    )
    case.assertEqual([k["value"] for k in written["keys"]], [0, 0.05])
    case.assertEqual((written["plastic_vertex"], written["value_space"]), ("Tip", "plastic"))
    # The skeleton's own evaluation, in inches: Tip rests 0.08 above Mid and moves away.
    case.assertAlmostEqual(_tip(case, document, column, 2)["y"], 0.13, places=9)
    case.assertAlmostEqual(_tip(case, document, column, 1)["y"], 0.105, places=9)
    sampled = _animation(
        case,
        document,
        "animation.sample",
        **target,
        channel="vertex_distance",
        unit="inch",
        frames=[0, 1, 2],
    )
    case.assertEqual([round(v["value"], 9) for v in sampled["values"]], [0, 0.025, 0.05])
    case.mutate(
        "animation.set_keys",
        document,
        **target,
        channel="vertex_angle",
        unit="degree",
        keys=[_key(0, 0), _key(2, 90)],
    )
    turned = _tip(case, document, column, 2)
    case.assertAlmostEqual(turned["x"], -0.13, places=9)
    case.assertAlmostEqual(turned["y"], 0, places=9)
    moved = case.mutate(
        "animation.move_keys",
        document,
        **target,
        channel="vertex_distance",
        unit="inch",
        frames=[2],
        frame_offset=2,
        value_offset=0.05,
    )
    case.assertEqual([(k["frame"], k["value"]) for k in moved["keys"]], [(0, 0), (4, 0.1)])
    _skeleton_ids_and_reopen(case, document, column)
    deleted = case.mutate(
        "animation.delete_keys",
        document,
        **target,
        channel="vertex_distance",
        unit="inch",
        frames=[4],
    )
    case.assertEqual([k["frame"] for k in deleted["keys"]], [0])


def _png_bytes(path: Path) -> bytes:
    return path.read_bytes()


@acceptance_case
def rest_rigidity_keys_are_separate_writes(case: NativeAcceptance) -> None:
    """DRW-20 #3: a vertex key changes only the keyed frames' render and no rest position or
    rigidity; a rest move and a rigidity write change no key; the keyed frame equals the batch
    renderer's frame of the saved package."""
    document = case.create("PlasticSeparate")
    rig = _rig(case, document)
    column = rig["mesh_column"]
    still = [_worker_png(case, document, f, case.directory / f"still{f}") for f in (0, 1)]
    rest = _read(case, document, "plastic.skeleton.inspect", column_id=column, frame=0)
    meshes = _inspect_mesh(case, document, rig["mesh_level"])
    # Mid turns the bar's upper half about Root.
    target = {"column_id": column, "plastic_vertex": "Mid"}
    case.mutate(
        "animation.set_keys",
        document,
        **target,
        channel="vertex_angle",
        unit="degree",
        keys=[_key(0, 0), _key(1, 60)],
    )
    bent = [_worker_png(case, document, f, case.directory / f"bent{f}") for f in (0, 1)]
    case.assertEqual(_png_bytes(bent[0]), _png_bytes(still[0]), "frame 0 must not move")
    case.assertNotEqual(_png_bytes(bent[1]), _png_bytes(still[1]), "frame 1 must bend")
    after = _read(case, document, "plastic.skeleton.inspect", column_id=column, frame=0)
    case.assertEqual(
        [v["rest"] for v in after["skeletons"][0]["vertices"]],
        [v["rest"] for v in rest["skeletons"][0]["vertices"]],
    )
    case.assertEqual(_inspect_mesh(case, document, rig["mesh_level"]), meshes)
    keys = _plastic_keys(case, document, column, "vertex_angle", plastic_vertex="Mid")
    case.mutate(
        "plastic.rigidity.set",
        document,
        level_id=rig["mesh_level"],
        drawing_id=FIRST,
        mesh_index=0,
        vertices=[{"index": 0, "rigidity": "rigid"}],
    )
    _edit(
        case,
        document,
        column,
        {"kind": "move_rest", "name": "Tip", "position": {"x": 0, "y": 0.07}},
    )
    case.assertEqual(
        _plastic_keys(case, document, column, "vertex_angle", plastic_vertex="Mid"), keys
    )
    _batch_matches(
        case, document, _worker_png(case, document, 1, case.directory / "final"), "keyed", 1
    )


def _hang(case: NativeAcceptance, document: str, column: str) -> dict[str, Any]:
    """A drawing column under the mesh column, hanging from the vertex Tip by name."""
    level = case.mutate("level.create", document, name="Hat", format="rgba8")["level_id"]
    target = {"level_id": level, "drawing_id": FIRST}
    case.mutate("drawing.create", document, **target, format="rgba8", width=8, height=8, dpi=DPI)
    hat = case.mutate("column.create", document, name="Hat")["column_id"]
    case.mutate("column.expose", document, column_id=hat, **target, start_frame=0, length=2)
    objects = _objects(case, document)
    peg, mesh_object = objects[hat]["object_id"], objects[column]["object_id"]
    case.mutate(
        "object.parent",
        document,
        object_id=peg,
        parent_id=mesh_object,
        placement_policy="preserve_local",
    )
    hang = {
        "object_id": peg,
        "placement_policy": "native_no_compensation",
        "report_frames": [0],
        "parent_handle": {"kind": "skeleton_vertex", "vertex_name": "Tip"},
    }
    return {"peg": peg, "hang": hang, "hung": case.mutate("object.handles.set", document, **hang)}


def _parent_handle(case: NativeAcceptance, document: str, name: str) -> dict[str, Any]:
    objects = _read(case, document, "rig.inspect")["objects"]
    return next(item["parent_handle"] for item in objects if item["name"] == name)


def _hanging_refusals(case: NativeAcceptance, document: str, column: str, peg: str) -> None:
    """Removing the vertex, renaming it without retargeting, deleting the last skeleton or
    detaching the deformation would leave the column hanging from nothing."""
    target = {"column_id": column, "skeleton_id": 1}
    remove = {"kind": "remove_vertex", "name": "Tip", "dependents_policy": "refuse"}
    attempts = [
        ("plastic.skeleton.edit", {**target, "edit": remove}),
        ("plastic.skeleton.edit", {**target, "edit": _rename("Tip", "End")}),
        ("plastic.skeleton.delete", {**target, "keys_policy": "refuse_if_selected"}),
        ("plastic.deformation.detach", {"column_id": column, "dependents_policy": "refuse"}),
    ]
    for tool, params in attempts:
        error = _refused(case, document, tool, params, "has_dependents")
        case.assertEqual(error["details"]["reason"], "child_handles", (tool, error))
        case.assertEqual(error["details"]["object_ids"], [peg], (tool, error))


@acceptance_case
def skeleton_vertex_handles_hang_and_retarget(case: NativeAcceptance) -> None:
    """DRW-20 #2, DRW-21 F2: object.handles.set hangs a column from a Plastic skeleton vertex by
    name (native H0:<name>) and the column follows the vertex's keys; a vertex no skeleton has
    or a parent without a deformation is refused; removing, renaming, deleting or detaching
    is refused while it hangs, and a rename retargets it only on request; it survives reopen."""
    document = case.create("VertexHandles")
    rig = _rig(case, document)
    column = rig["mesh_column"]
    hanging = _hang(case, document, column)
    peg, hang = hanging["peg"], hanging["hang"]
    vertex = {"kind": "skeleton_vertex", "native": "H0:Tip", "vertex_name": "Tip"}
    case.assertEqual(hanging["hung"]["parent_handle"], vertex)
    case.assertEqual(_parent_handle(case, document, "Hat"), vertex)
    elbow = {**hang, "parent_handle": {"kind": "skeleton_vertex", "vertex_name": "Elbow"}}
    error = _refused(case, document, "object.handles.set", elbow, "invalid_params")
    case.assertEqual(error["details"]["vertex_name"], "Elbow", error)
    aside = {"kind": "move_rest", "name": "Root", "position": {"x": 0.06, "y": -0.08}}
    _edit(case, document, column, aside)
    case.mutate(
        "animation.set_keys",
        document,
        column_id=column,
        plastic_vertex="Mid",
        channel="vertex_angle",
        unit="degree",
        keys=[_key(0, 0), _key(1, 90)],
    )
    placed = _read(case, document, "rig.evaluate", object_ids=[peg], frames=[0, 1])["samples"]
    rest, turned = (sample["placement"] for sample in placed)
    # Hanging does not move the column at rest. Mid turning 90 degrees about Root, which is
    # 0.06 inch right of the column's origin and 0.08 below it, turns the Mid-Tip bone with it
    # and the column's origin from (0, 0) to (-0.02, -0.14).
    case.assertAlmostEqual(rest["dx_inch"], 0, places=9)
    case.assertAlmostEqual(rest["dy_inch"], 0, places=9)
    case.assertAlmostEqual(turned["dx_inch"], -0.02, places=6)
    case.assertAlmostEqual(turned["dy_inch"], -0.14, places=6)
    _hanging_refusals(case, document, column, peg)
    retarget = {**_rename("Tip", "End"), "handle_policy": "retarget_child_handles"}
    renamed = _edit(case, document, column, retarget)
    case.assertEqual(renamed["retargeted_handles"], [{"object_id": peg, "parent_handle": "H0:End"}])
    moved = {"kind": "skeleton_vertex", "native": "H0:End", "vertex_name": "End"}
    case.assertEqual(_parent_handle(case, document, "Hat"), moved)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "hang"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    case.assertEqual(_parent_handle(case, reopened, "Hat"), moved)
    case.mutate(
        "plastic.skeleton.create",
        document,
        column_id=column,
        skeleton_id=2,
        vertices=[_vertex("Root", -1, 0, -0.08), _vertex("Crown", 0, 0, 0.05)],
    )
    crown = {**hang, "parent_handle": {"kind": "skeleton_vertex", "vertex_name": "Crown"}}
    case.mutate("object.handles.set", document, **crown)
    only = {"column_id": column, "skeleton_id": 2, "keys_policy": "refuse_if_selected"}
    error = _refused(case, document, "plastic.skeleton.delete", only, "has_dependents")
    case.assertEqual(error["details"]["object_ids"], [peg], error)
