"""Qualify particles (w8-particles S5, fx-finishing S5): admission, replay classes, preflight.

`STD_particlesFx` takes one Texture1 level column and never a Control port. Its per-parameter
admission, its two derived replay classes (`random_access` and `sequential`), the budgets, the
five render preflight reasons, the `particles` result block and the recipes rain, snow and
dust-motes are checked here. The probes behind the `random_access` promise (P-PT-1, P-PT-2) ran at
the W7 close and dropped the whole-birth-rate condition: `records/w7-probes/particles.md`.
"""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_finishing_cases import _artwork, _preflight_failure, _scale_keys
from mcp_fx_authoring_cases import (
    _close_worker,
    _graph,
    _node,
    _output,
    _pixels,
    _reject_unchanged,
    _reopen,
    presets_cover_native_types,
)
from mcp_png import Pixel, decode_png
from mcp_recipe_cases import run_recipe_literally
from mcp_render_cases import _artifacts, _read

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

PARTICLES = "STD_particlesFx"
SIZE = 32
FRAME = 6
HALF_EXR = "rgba-half-exr"
DEFAULT_FAR_SCALE = 0.3
DEFAULT_FAR_OPACITY = 0.5
# The "Column" choice of the animation parameter: a particle shows the artwork row that equals
# the number of ticks it has lived, modulo the artwork's length.
COLUMN_CYCLE = 2
GAP_ROWS = 9
LATER = 12
INTERMEDIATE = "fx_integer_intermediate"
SEQUENTIAL = "PARTICLE_SEQUENTIAL_REPLAY"
# A node that meets every random_access condition: Older on top, no trail, one static scale, no
# scale step and one depth layer. Drops fall from the middle of the frame.
RANDOM_ACCESS: dict[str, Any] = {
    "top_layer": 1,
    "birth_rate": 4,
    "lifetime": [20, 20],
    "gravity": 2,
    "scale": [100, 100],
}
PINNED_OFF = (
    "source_ctrl",
    "multi_source",
    "source_gradation",
    "lifetime_ctrl",
    "speed_ctrl",
    "speeda_ctrl",
    "speeda_use_gradient",
    "perspective_distribution",
    "scale_ctrl",
    "scale_ctrl_all",
    "rot_ctrl",
    "gravity_ctrl",
    "friction_ctrl",
    "scattering_x_ctrl",
    "scattering_y_ctrl",
    "opacity_ctrl",
    "scale_step_ctrl",
    "motion_blur",
    "birth_color_ctrl",
    "fadein_color_ctrl",
    "fadeout_color_ctrl",
    "pick_color_for_every_frame",
    "collision_ctrl",
)
# Admitted bounds, per parameter, as the contract lists them (both ends of a range).
BOUNDS: dict[str, tuple[float, float]] = {
    "birth_rate": (0, 200),
    "lifetime": (1, 600),
    "gravity": (0, 100),
    "scale": (1, 400),
    "trail": (0, 8),
    "turbulence": (0, 100),
    "step": (1, 12),
    "random_seed": (0, 2147483647),
    "starting_frame": (-1000, 1000000),
}
Fixture = tuple[str, str, str, str]


def _parameters(case: NativeAcceptance, document: str, effect: str, frame: int = 0) -> dict:
    # The particle node has more than the 64 parameters of a default page.
    entries = case.success(
        "fx.parameter.get", {"document_id": document, "fx_id": effect, "frame": frame, "limit": 512}
    )["parameters"]
    return {entry["name"]: entry for entry in entries}


def _set(
    case: NativeAcceptance, document: str, effect: str, values: dict[str, Any] | None = None
) -> None:
    for name, value in (values or {}).items():
        case.mutate("fx.parameter.set", document, fx_id=effect, parameter=name, value=value)


def _scene(case: NativeAcceptance, values: dict[str, Any] | None = None) -> Fixture:
    """A document with a level column as artwork and a particle node on the current output.

    Returns:
        The document, the particle node's fx_id, the artwork column's fx_id and its column_id.
    """
    document, _object, artwork = _artwork(case)
    node = case.mutate("fx.create", document, type=PARTICLES, frame_count=13)["fx_id"]
    case.mutate("fx.connect", document, fx_id=node, port="Texture1", source_fx_id=artwork)
    _output(case, document, node)
    _set(case, document, node, values)
    column = next(
        entry["column_id"]
        for entry in _graph(case, document)["effects"]
        if entry["fx_id"] == artwork
    )
    return document, node, artwork, column


def _diagnostic_codes(case: NativeAcceptance, document: str, effect: str) -> list[str]:
    return [item["code"] for item in _node(case, document, effect)["diagnostics"]]


def _conditions(case: NativeAcceptance, document: str, effect: str) -> list[str]:
    for item in _node(case, document, effect)["diagnostics"]:
        if item["code"] == SEQUENTIAL:
            return item["conditions"]
    return []


def _particle_blocks(status: dict[str, Any]) -> list[dict[str, Any]]:
    return status["particles"]


def _preview(case: NativeAcceptance, document: str, frame: int) -> tuple[list[Pixel], dict]:
    job = case.mutate("render.preview", document, frame=frame, width=SIZE, height=SIZE)
    status = case.wait_job(job["job_id"])
    case.assertEqual(status["status"], "completed", status)
    return _pixels(case, document, frame), status


def _job(
    case: NativeAcceptance, document: str, start: int, end: int, step: int = 1
) -> tuple[dict[int, list[Pixel]], dict[str, Any]]:
    """Every frame of a sequence job as decoded pixels, and the finished job record."""
    request = {"start_frame": start, "end_frame": end, "step": step, "width": SIZE, "height": SIZE}
    job = case.mutate("render.submit", document, **request)
    frames = {}
    for artifact in _artifacts(case, job):
        _result, data = _read(case, artifact)
        frames[artifact["frame"]] = decode_png(data)[2]
    return frames, case.success("job.status", {"job_id": job["job_id"]})


@acceptance_case
def particles_catalog_pins_bounds_and_ports(case: NativeAcceptance) -> None:
    """The catalog lists the row, the pins and bounds hold, and Control is never connectable."""
    entry = case.success("fx.catalog", {"types": [PARTICLES]})["effects"][0]
    case.assertEqual(entry["seed_parameters"], ["random_seed"])
    case.assertEqual(entry["required_inputs"], ["Texture1"])
    case.assertEqual(entry["native_fx_version"], 1)
    groups = {group["prefix"]: group for group in entry["port_groups"]}
    case.assertEqual((groups["Texture"]["max_ports"], groups["Texture"]["editable"]), (1, True))
    case.assertFalse(groups["Control"]["editable"])
    constraints = {item["id"] for item in entry["constraints"]}
    case.assertEqual(constraints, {"particle_live_budget", "particle_draw_budget"})
    document, node, artwork, _column = _scene(case)
    parameters = _parameters(case, document, node)
    for name in PINNED_OFF:
        schema = parameters[name]["schema"]
        case.assertIn("const", schema, name)
        case.assertIn(schema["const"], (0, False), name)
    for name, (low, high) in BOUNDS.items():
        schema = parameters[name]["schema"]
        limits = schema["items"] if schema["type"] == "array" else schema
        case.assertEqual((limits["minimum"], limits["maximum"]), (low, high), name)
    params = {"fx_id": node, "parameter": "multi_source", "value": True}
    _reject_unchanged(case, document, "fx.parameter.set", params, "OUT_OF_RANGE")
    control = {"fx_id": node, "port": "Control1", "source_fx_id": artwork}
    _reject_unchanged(case, document, "fx.connect", control, "PORT_NOT_ADMITTED")
    group = {"fx_id": node, "group": "Control", "sources": [artwork]}
    _reject_unchanged(case, document, "fx.port_group.set", group, "unknown_port_group")
    other = case.mutate("fx.create", document, type="colorCardFx", frame_count=13)["fx_id"]
    group = {"fx_id": node, "group": "Texture", "sources": [artwork, other]}
    _reject_unchanged(case, document, "fx.port_group.set", group, "resource_limit")
    ports = case.mutate(
        "fx.port_group.set", document, fx_id=node, group="Texture", sources=[artwork]
    )
    case.assertEqual([port["name"] for port in ports["ports"]], ["Texture1"])
    _close_worker(case)


@acceptance_case
def particles_budget_over_limit_parameter_constraint(case: NativeAcceptance) -> None:
    """Live particles over 5000 and draws over 20000 are refused before anything changes (F1)."""
    document, node, _artwork, _column = _scene(case, {"lifetime": [30, 30]})
    over = {"fx_id": node, "parameter": "birth_rate", "value": 200}
    error = case.failure("fx.parameter.set", case.write_params(document, over))
    case.assertEqual(error["code"], "PARAMETER_CONSTRAINT", error)
    case.assertEqual(error["details"]["constraint"], "particle_live_budget")
    case.assertEqual(_parameters(case, document, node)["birth_rate"]["value"], 10)
    _set(case, document, node, {"lifetime": [100, 100], "birth_rate": 50, "trail": [0, 2]})
    draws = {"fx_id": node, "parameter": "trail", "value": [0, 8]}
    error = case.failure("fx.parameter.set", case.write_params(document, draws))
    case.assertEqual(error["code"], "PARAMETER_CONSTRAINT", error)
    case.assertEqual(error["details"]["constraint"], "particle_draw_budget")
    unordered = {"fx_id": node, "parameter": "lifetime", "value": [50, 40]}
    _reject_unchanged(case, document, "fx.parameter.set", unordered, "OUT_OF_RANGE")
    _close_worker(case)


def _failed(case: NativeAcceptance, document: str, node: str, reason: str, **fields: Any) -> dict:
    details = _preflight_failure(case, document, "render.preview", {"frame": 0})
    case.assertEqual((details["reason"], details["fx_id"]), (reason, node), details)
    for name, value in fields.items():
        case.assertEqual(details[name], value, name)
    return details


@acceptance_case
def particles_hidden_texture_missing_input(case: NativeAcceptance) -> None:
    """A hidden or unconnected Texture1 is missing_input, and a visible column renders."""
    document, node, _artwork, column = _scene(case)
    case.assertEqual(len(_pixels(case, document, 0)), SIZE * SIZE)
    case.mutate("column.update", document, column_id=column, preview_visible=False)
    _failed(case, document, node, "missing_input", port="Texture1", cause="hidden")
    case.mutate("column.update", document, column_id=column, preview_visible=True)
    case.mutate("fx.disconnect", document, fx_id=node, port="Texture1")
    _failed(case, document, node, "missing_input", cause="unconnected")
    codes = _diagnostic_codes(case, document, node)
    case.assertIn("REQUIRED_INPUT_MISSING", codes)
    _close_worker(case)


@acceptance_case
def particles_generator_texture_artwork_unbounded(case: NativeAcceptance) -> None:
    """A generator as Texture1 loops without end: artwork_unbounded, never a render."""
    document, node, _artwork, _column = _scene(case)
    card = case.mutate("fx.create", document, type="colorCardFx", frame_count=13)["fx_id"]
    case.mutate("fx.connect", document, fx_id=node, port="Texture1", source_fx_id=card)
    _failed(case, document, node, "artwork_unbounded", cause="generator")
    _close_worker(case)


@acceptance_case
def particles_zero_scale_key_singular_transform(case: NativeAcceptance) -> None:
    """A column scale key at 0 makes the node's placement singular at that frame (F3)."""
    document, node, _artwork, _column = _scene(case)
    column = next(
        entry["column_id"] for entry in _graph(case, document)["effects"] if entry["fx_id"] == node
    )
    updated = case.mutate("column.update", document, column_id=column, preview_visible=True)
    _scale_keys(case, document, updated["object_id"], "scale", ((0, 0),))
    details = _failed(case, document, node, "singular_transform", frame=0)
    case.assertLess(abs(details["determinant"]), 1e-6)
    _scale_keys(case, document, updated["object_id"], "scale", ((0, 1),))
    case.assertEqual(len(_pixels(case, document, 0)), SIZE * SIZE)
    _close_worker(case)


@acceptance_case
def particles_simulation_range_over_2000_ticks_refused(case: NativeAcceptance) -> None:
    """A first frame that replays more than 2000 ticks from the starting frame is refused."""
    document, node, _artwork, _column = _scene(case, {"starting_frame": -1000})
    details = _preflight_failure(case, document, "render.preview", {"frame": 1500})
    case.assertEqual((details["reason"], details["fx_id"]), ("simulation_range", node))
    case.assertEqual((details["ticks"], details["max_ticks"]), (2501, 2000))
    _set(case, document, node, {"starting_frame": 1})
    case.assertEqual(len(_pixels(case, document, 12)), SIZE * SIZE)
    _close_worker(case)


@acceptance_case
def particles_random_access_frame_equal_everywhere(case: NativeAcceptance) -> None:
    """P-PT-1 as a case: frame N is the same in a preview, in any job and after a reopen."""
    document, node, _artwork, _column = _scene(case, RANDOM_ACCESS)
    case.assertEqual(_diagnostic_codes(case, document, node), [])
    preview, status = _preview(case, document, FRAME)
    block = _particle_blocks(status)[0]
    case.assertEqual((block["replay_mode"], block["history"]), ("random_access", "cold"))
    case.assertTrue(any(pixel[3] for pixel in preview), "The preview drew no particles")
    for start, step in ((0, 1), (FRAME - 5, 1), (FRAME, 1), (0, 2)):
        frames, record = _job(case, document, start, FRAME, step)
        if FRAME in frames:
            case.assertEqual(frames[FRAME], preview, (start, step))
        row = _particle_blocks(record)[0]
        case.assertEqual((row["replay_mode"], row["history"]), ("random_access", "cold"))
    restored, _names = _reopen(case, document)
    case.assertEqual(_pixels(case, restored, FRAME), preview)
    _close_worker(case)


@acceptance_case
def particles_sequential_preview_labelled_cold_and_job_rerun_equal(case: NativeAcceptance) -> None:
    """A sequential node: previews are cold, a job is labelled, an identical rerun is equal."""
    values = dict(RANDOM_ACCESS, top_layer=0)
    document, node, _artwork, _column = _scene(case, values)
    case.assertEqual(_conditions(case, document, node), ["top_layer"])
    case.assertEqual(
        case.success("fx.catalog", {"types": [PARTICLES]})["effects"][0]["replay_class"],
        "sequential",
    )
    preview, status = _preview(case, document, 3)
    block = _particle_blocks(status)[0]
    case.assertEqual((block["replay_mode"], block["history"]), ("sequential", "cold"))
    first, record = _job(case, document, 3, 9, 2)
    again, _record = _job(case, document, 3, 9, 2)
    case.assertEqual(first, again)
    case.assertEqual(first[3], preview)
    row = _particle_blocks(record)[0]
    case.assertEqual(row["replay_mode"], "sequential")
    case.assertEqual((row["history"], row["history_start"]), ("warm_from_job_start", 3))
    provenance = next(item for item in record["fx_provenance"] if item["fx_id"] == node)
    case.assertEqual(provenance["replay_class"], "sequential")
    case.assertEqual(provenance["seeds"], {"random_seed": 1})
    case.assertNotIn("particles", provenance)
    _close_worker(case)


@acceptance_case
def particles_fractional_birth_rate_stays_random_access(case: NativeAcceptance) -> None:
    """A fractional or keyed birth rate does not keep a node from random_access (P-PT-2, BUGS E18):
    frame N has the same pixels in a preview and in jobs that start before it or skip frames."""
    document, node, _artwork, _column = _scene(case, dict(RANDOM_ACCESS, birth_rate=2.5))
    case.assertEqual(_conditions(case, document, node), [])
    preview, status = _preview(case, document, FRAME)
    block = _particle_blocks(status)[0]
    case.assertEqual((block["replay_mode"], block["history"]), ("random_access", "cold"))
    case.assertTrue(any(pixel[3] for pixel in preview), "The preview drew no particles")
    for start, step in ((0, 1), (2, 1), (0, 2)):
        frames, _record = _job(case, document, start, FRAME, step)
        case.assertEqual(frames[FRAME], preview, (start, step))
    for frame, value in ((0, 2), (6, 4)):
        case.mutate(
            "fx.parameter.set_key",
            document,
            fx_id=node,
            parameter="birth_rate",
            frame=frame,
            value=value,
        )
    case.assertEqual(_conditions(case, document, node), [], "Linear keys pass fractions")
    _close_worker(case)


@acceptance_case
def particles_conditions_list_every_failed_class_condition(case: NativeAcceptance) -> None:
    """fx.graph names each condition that keeps a node from random_access, and only those."""
    document, node, _artwork, _column = _scene(case, RANDOM_ACCESS)
    cases = {
        "trail": {"trail": [0, 2]},
        "scale": {"scale": [60, 100]},
        "scale_step": {"scale_step": [0, 1]},
        "depth_layers": {"depth_layers": 2},
        "top_layer": {"top_layer": 3},
    }
    for condition, values in cases.items():
        before = {name: _parameters(case, document, node)[name]["value"] for name in values}
        _set(case, document, node, values)
        case.assertEqual(_conditions(case, document, node), [condition])
        _set(case, document, node, before)
        case.assertEqual(_conditions(case, document, node), [], condition)
    _close_worker(case)


@acceptance_case
def particles_frame_fields_are_integers(case: NativeAcceptance) -> None:
    """Every frame field of a particles block is an integer, and the block names its inputs (F4)."""
    document, node, _artwork, column = _scene(case, RANDOM_ACCESS)
    _preview_frame, status = _preview(case, document, FRAME)
    block = _particle_blocks(status)[0]
    for name in ("random_seed", "starting_frame", "step", "history_start", "simulated_ticks"):
        value = block[name]
        case.assertTrue(isinstance(value, int) and not isinstance(value, bool), (name, value))
    case.assertEqual(block["fx_id"], node)
    case.assertEqual((block["random_seed"], block["starting_frame"], block["step"]), (1, 1, 1))
    case.assertEqual(block["simulated_ticks"], FRAME)
    case.assertEqual(block["camera"], {"width": SIZE, "height": SIZE})
    artwork = block["artwork"]
    case.assertEqual(artwork["column_id"], column)
    case.assertEqual((artwork["first_row"], artwork["row_count"]), (0, 13))
    low, high = block["determinant_range"]
    case.assertGreater(low, 0)
    case.assertLessEqual(low, high)
    _close_worker(case)


@acceptance_case
def particles_exposure_gap_renders_without_particles(case: NativeAcceptance) -> None:
    """A gap in the artwork's exposure is no error: the frame has no particles and the run goes on.

    With the Column animation a particle shows the artwork row that equals the number of ticks it
    has lived. Particles that stand still and an artwork cleared at rows 0 to 8 leave nothing to
    draw until the first particles are nine ticks old (F3).
    """
    values = dict(RANDOM_ACCESS, gravity=0, speed=[0, 0], animation=COLUMN_CYCLE)
    document, node, _artwork, column = _scene(case, values)
    drawn, _status = _preview(case, document, FRAME)
    case.assertTrue(any(pixel[3] for pixel in drawn), "The whole exposure drew no particles")
    case.mutate("cells.clear", document, column_ids=[column], start_frame=0, length=GAP_ROWS)
    empty, status = _preview(case, document, FRAME)
    case.assertEqual(set(empty), {(0, 0, 0, 0)})
    block = _particle_blocks(status)[0]
    case.assertEqual(block["fx_id"], node)
    artwork = block["artwork"]
    case.assertEqual(artwork["column_id"], column)
    case.assertEqual((artwork["first_row"], artwork["row_count"]), (GAP_ROWS, 13 - GAP_ROWS))
    case.assertEqual(block["simulated_ticks"], FRAME)
    later, _status = _preview(case, document, LATER)
    case.assertTrue(any(pixel[3] for pixel in later), "The simulation did not go on")
    frames, record = _job(case, document, 0, LATER)
    for frame in range(GAP_ROWS):
        case.assertEqual(set(frames[frame]), {(0, 0, 0, 0)}, frame)
    case.assertEqual(frames[LATER], later)
    case.assertEqual(_particle_blocks(record)[0]["artwork"]["first_row"], GAP_ROWS)
    _close_worker(case)


@acceptance_case
def particles_depth_and_keys_survive_reopen(case: NativeAcceptance) -> None:
    """Depth layers, animated parameters, spectra and the seed survive a save and a reopen."""
    document, node, _artwork, _column = _scene(case, {"depth_layers": 3, "random_seed": 9})
    for frame, value in ((0, 1), (8, 5)):
        case.mutate(
            "fx.parameter.set_key",
            document,
            fx_id=node,
            parameter="gravity",
            frame=frame,
            value=value,
        )
    colors = [
        {"position": 0, "color": [255, 0, 0, 255]},
        {"position": 1, "color": [0, 0, 255, 255]},
    ]
    _set(case, document, node, {"birth_color": colors})
    before = _parameters(case, document, node, 4)
    restored, _names = _reopen(case, document)
    effects = _graph(case, restored)["effects"]
    again = next(entry["fx_id"] for entry in effects if entry["type"] == PARTICLES)
    after = _parameters(case, restored, again, 4)
    for name in ("depth_layers", "random_seed", "gravity", "birth_color", "starting_frame"):
        case.assertEqual(after[name]["value"], before[name]["value"], name)
    case.assertEqual(after["gravity"]["keyframes"], before["gravity"]["keyframes"])
    _close_worker(case)


@acceptance_case
def particles_depth_size_and_opacity_survive_reopen(case: NativeAcceptance) -> None:
    """Far size held and far opacity keyed, both off their defaults, survive a reopen (C3)."""
    values = dict(RANDOM_ACCESS, depth_layers=4, depth_far_scale=0.25)
    document, node, _artwork, _column = _scene(case, values)
    for frame, value in ((0, 0.75), (8, 0.125)):
        case.mutate(
            "fx.parameter.set_key",
            document,
            fx_id=node,
            parameter="depth_far_opacity",
            frame=frame,
            value=value,
        )
    before = _parameters(case, document, node, 4)
    case.assertEqual(before["depth_far_scale"]["value"], 0.25)
    case.assertNotEqual(before["depth_far_scale"]["value"], DEFAULT_FAR_SCALE)
    keyed = [_parameters(case, document, node, frame)["depth_far_opacity"] for frame in (0, 8)]
    case.assertEqual([entry["value"] for entry in keyed], [0.75, 0.125])
    case.assertNotIn(DEFAULT_FAR_OPACITY, [entry["value"] for entry in keyed])
    shown = _pixels(case, document, 4)
    case.assertTrue(any(pixel[3] for pixel in shown), "The preview drew no particles")
    restored, _names = _reopen(case, document)
    effects = _graph(case, restored)["effects"]
    again = next(entry["fx_id"] for entry in effects if entry["type"] == PARTICLES)
    after = _parameters(case, restored, again, 4)
    for name in ("depth_layers", "depth_far_scale", "depth_far_opacity"):
        case.assertEqual(after[name]["value"], before[name]["value"], name)
    case.assertEqual(after["depth_far_scale"]["value"], 0.25)
    case.assertEqual(
        after["depth_far_opacity"]["keyframes"], before["depth_far_opacity"]["keyframes"]
    )
    for frame, expected in zip((0, 8), keyed, strict=True):
        found = _parameters(case, restored, again, frame)["depth_far_opacity"]
        case.assertEqual(found["value"], expected["value"], frame)
    case.assertEqual(_pixels(case, restored, 4), shown)
    _close_worker(case)


@acceptance_case
def particles_float_pipeline_names_integer_intermediate(case: NativeAcceptance) -> None:
    """Sprites render at 32 bits: a float pipeline names the effect as an integer intermediate."""
    document, node, _artwork, _column = _scene(case, RANDOM_ACCESS)
    report = case.success(
        "render.preflight",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "kind": "sequence",
            "profile": HALF_EXR,
            "start_frame": 0,
            "end_frame": 0,
            "width": 16,
            "height": 16,
        },
    )
    rows = [row for row in report["effective"]["conversions"] if row["kind"] == INTERMEDIATE]
    case.assertIn(node, {row.get("fx_id") for row in rows}, rows)
    _close_worker(case)


@acceptance_case
def particles_presets_copy_and_reopen(case: NativeAcceptance) -> None:
    """The particles preset replays on a copy and after a reopen with equal pixels."""
    presets_cover_native_types(case, [PARTICLES])


def _recipe_inputs(case: NativeAcceptance) -> dict[str, Any]:
    """The artwork as subject and texture, with the emission area made to fit the small camera."""
    document, _object, artwork = _artwork(case)
    return {
        "document_id": document,
        "source_fx_id": artwork,
        "texture_fx_id": artwork,
        "emission_center": [0, 0],
        "emission_width": 12,
        "emission_height": 12,
    }


@acceptance_case
def recipe_rain_runs_literally(case: NativeAcceptance) -> None:
    """Run the rain recipe as listed and qualify its checks."""
    run_recipe_literally(case, "rain", _recipe_inputs)


@acceptance_case
def recipe_snow_runs_literally(case: NativeAcceptance) -> None:
    """Run the snow recipe as listed and qualify its checks."""
    run_recipe_literally(case, "snow", _recipe_inputs)


@acceptance_case
def recipe_dust_motes_runs_literally(case: NativeAcceptance) -> None:
    """Run the dust motes recipe as listed and qualify its checks."""
    run_recipe_literally(case, "dust-motes", _recipe_inputs)
