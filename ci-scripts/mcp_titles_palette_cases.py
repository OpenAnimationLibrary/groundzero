"""Qualify the gradients, levels and palette-aware effects of the titles family (S4a).

Twelve effect types of w8-fx-families S4a: their bounds, pins and constraint, the range and
spectrum parameter kinds through the tools, presets through a copy and a reopen, the float
behaviour each type states, TOONZ_LEVEL_SOURCE_REQUIRED for the palette types (FXR-09 F2) and
the two recipes.
"""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_fx_authoring_cases import (
    _artwork_fixture,
    _close_worker,
    _graph,
    _output,
    _pixels,
    _reject_unchanged,
    _reopen,
    _wired_effect,
    presets_cover_native_types,
)
from mcp_recipe_cases import run_recipe_literally

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

GENERATORS = (
    "STD_diamondGradientFx",
    "STD_squareGradientFx",
    "STD_multiLinearGradientFx",
    "STD_multiRadialGradientFx",
    "STD_spiralFx",
    "STD_cloudsFx",
)
FILTERS = ("STD_starGlowFx", "STD_adjustLevelsFx")
PALETTE = (
    "STD_colourOverrideFx",
    "STD_outBorderFx",
    "STD_calligraphicFx",
    "STD_paletteFilterFx",
)
TITLES_S4A = GENERATORS + FILTERS + PALETTE
# Admitted ranges narrower than the native ones (fx-finishing S4).
BOUNDS: dict[str, dict[str, tuple[float, float]]] = {
    "STD_diamondGradientFx": {"size": (1, 1e4)},
    "STD_multiLinearGradientFx": {"period": (0.01, 1e5), "wave_frequency": (-1e4, 1e4)},
    "STD_multiRadialGradientFx": {"count": (0, 1000), "cycle": (0, 1e5)},
    "STD_spiralFx": {"phase": (-1e4, 1e4)},
    "STD_cloudsFx": {"size": (1, 200), "evolution": (0, 1e6)},
    "STD_starGlowFx": {"gain": (0, 100), "verticalLength": (0, 64)},
    "STD_adjustLevelsFx": {"gamma_rgb": (0.1, 10), "in_r": (0, 255)},
}
# Parameters held at one value: another is OUT_OF_RANGE.
PINS = {"STD_spiralFx": ("type", 0, 1), "STD_outBorderFx": ("Noise", 0, 5)}
TOONZ_SOURCE = "TOONZ_LEVEL_SOURCE_REQUIRED"
HALF_EXR = "rgba-half-exr"
INTERMEDIATE = "fx_integer_intermediate"


def _parameters(case: NativeAcceptance, document: str, effect: str) -> dict[str, Any]:
    params = {"document_id": document, "fx_id": effect, "frame": 0}
    return {item["name"]: item for item in case.success("fx.parameter.get", params)["parameters"]}


def _value(schema: dict[str, Any], number: float) -> Any:
    return [number, number] if schema["type"] == "array" else number


def _check_bounds(case: NativeAcceptance, document: str, effect: str, kind: str) -> None:
    """Advertised bounds, both endpoints accepted, just outside refused with nothing changed."""
    for name, (low, high) in BOUNDS[kind].items():
        schema = _parameters(case, document, effect)[name]["schema"]
        limits = schema["items"] if schema["type"] == "array" else schema
        case.assertEqual((limits["minimum"], limits["maximum"]), (low, high), f"{kind} {name}")
        outside = 1 if limits["type"] == "integer" else 0.001
        for number in (low - outside, high + outside):
            params = {"fx_id": effect, "parameter": name, "value": _value(schema, number)}
            _reject_unchanged(case, document, "fx.parameter.set", params, "OUT_OF_RANGE")
        for number in (low, high, low):
            value = _value(schema, number)
            case.mutate("fx.parameter.set", document, fx_id=effect, parameter=name, value=value)


def _catalog(case: NativeAcceptance) -> dict[str, dict[str, Any]]:
    effects = case.success("fx.catalog", {"types": list(TITLES_S4A)})["effects"]
    return {entry["type"]: entry for entry in effects}


def _set(case: NativeAcceptance, document: str, effect: str, name: str, value: Any) -> None:
    case.mutate("fx.parameter.set", document, fx_id=effect, parameter=name, value=value)


@acceptance_case
def titles_palette_catalog_bounds_and_refusals(case: NativeAcceptance) -> None:
    """Each type is listed, stateless and editable; bounds, pins and the clouds rule hold."""
    catalog = _catalog(case)
    case.assertEqual(set(catalog), set(TITLES_S4A))
    for kind, entry in catalog.items():
        case.assertEqual((entry["replay_class"], entry["seed_parameters"]), ("stateless", []))
        case.assertTrue(all(parameter["supported"] for parameter in entry["parameters"]), kind)
    kinds = {item["name"]: item["kind"] for item in catalog["STD_calligraphicFx"]["parameters"]}
    case.assertEqual(kinds["Color_Index"], "style_index_list")
    document, artwork = _artwork_fixture(case)
    for kind in BOUNDS:
        _check_bounds(case, document, _wired_effect(case, document, kind, artwork), kind)
    for kind, (name, value, other) in PINS.items():
        effect = _wired_effect(case, document, kind, artwork)
        case.assertEqual(_parameters(case, document, effect)[name]["schema"]["const"], value)
        params = {"fx_id": effect, "parameter": name, "value": other}
        _reject_unchanged(case, document, "fx.parameter.set", params, "OUT_OF_RANGE")
    clouds = _wired_effect(case, document, "STD_cloudsFx", artwork)
    _set(case, document, clouds, "min", 0.4)
    params = {"fx_id": clouds, "parameter": "max", "value": 0.4}
    _reject_unchanged(case, document, "fx.parameter.set", params, "PARAMETER_CONSTRAINT")
    _close_worker(case)


@acceptance_case
def range_keys_set_both_ends(case: NativeAcceptance) -> None:
    """A range key sets both ends at its frame; one end alone or a reversed range is refused."""
    document, artwork = _artwork_fixture(case)
    levels = _wired_effect(case, document, "STD_adjustLevelsFx", artwork)
    _output(case, document, levels)
    params = {"fx_id": levels, "parameter": "out_rgb", "value": [200, 40]}
    _reject_unchanged(case, document, "fx.parameter.set", params, "OUT_OF_RANGE")
    for frame, value in ((0, [0, 255]), (12, [60, 180])):
        case.mutate(
            "fx.parameter.set_key",
            document,
            fx_id=levels,
            parameter="out_rgb",
            frame=frame,
            value=value,
        )
    entry = _parameters(case, document, levels)["out_rgb"]
    case.assertEqual((entry["kind"], entry["keyframes"]), ("range", [0, 12]))
    middle = case.success(
        "fx.parameter.get", {"document_id": document, "fx_id": levels, "frame": 6}
    )
    sample = next(item for item in middle["parameters"] if item["name"] == "out_rgb")
    case.assertEqual(sample["value"], [30, 217.5])
    channels = case.success("animation.channels", {"document_id": document, "fx_id": levels})
    names = {item["channel"]: item for item in channels["channels"]}
    case.assertIn("out_rgb.min", names)
    case.assertIn("out_rgb.max", names)
    unit = names["out_rgb.min"]["unit"]
    key = [{"frame": 20, "value": 10, "interpolation": "linear"}]
    request = {"fx_id": levels, "channel": "out_rgb.min", "unit": unit, "keys": key}
    _reject_unchanged(case, document, "animation.set_keys", request, "UNSUPPORTED_PARAMETER")
    frames = {frame: _pixels(case, document, frame) for frame in (0, 12)}
    case.assertNotEqual(frames[0], frames[12])
    restored, _names = _reopen(case, document)
    _output(case, restored, _node_of_type(case, restored, "STD_adjustLevelsFx"))
    for frame, pixels in frames.items():
        case.assertEqual(_pixels(case, restored, frame), pixels, frame)
    _close_worker(case)


def _node_of_type(case: NativeAcceptance, document: str, kind: str) -> str:
    return next(node["fx_id"] for node in _graph(case, document)["effects"] if node["type"] == kind)


def _stop(position: float, color: list[int]) -> dict[str, Any]:
    return {"position": position, "color": color}


@acceptance_case
def spectrum_is_static_and_replaces_its_stops(case: NativeAcceptance) -> None:
    """A spectrum is written whole: 2 to 16 stops, no keys; the render follows the stops."""
    document, _artwork = _artwork_fixture(case)
    node = case.mutate("fx.create", document, type="STD_diamondGradientFx", frame_count=13)
    effect = node["fx_id"]
    _output(case, document, effect)
    before = _pixels(case, document, 0)
    stops = [_stop(0, [255, 0, 0, 255]), _stop(0.5, [0, 255, 0, 255]), _stop(1, [0, 0, 255, 255])]
    _set(case, document, effect, "colors", stops)
    entry = _parameters(case, document, effect)["colors"]
    case.assertEqual((entry["kind"], entry["value"], entry["keyframes"]), ("spectrum", stops, []))
    after = _pixels(case, document, 0)
    case.assertNotEqual(after, before)
    keyed = {"fx_id": effect, "parameter": "colors", "frame": 3, "value": stops}
    _reject_unchanged(case, document, "fx.parameter.set_key", keyed, "NOT_ANIMATABLE")
    many = [_stop(index / 16, [index, 0, 0, 255]) for index in range(17)]
    params = {"fx_id": effect, "parameter": "colors", "value": many}
    _reject_unchanged(case, document, "fx.parameter.set", params, "OUT_OF_RANGE")
    backwards = [_stop(0.5, [0, 0, 0, 255]), _stop(0.25, [0, 0, 0, 255])]
    params = {"fx_id": effect, "parameter": "colors", "value": backwards}
    _reject_unchanged(case, document, "fx.parameter.set", params, "INVALID_PARAMS")
    _set(case, document, effect, "colors", stops[:1] + stops[2:])
    case.assertEqual(len(_parameters(case, document, effect)["colors"]["value"]), 2)
    _close_worker(case)


@acceptance_case
def titles_gradient_presets_copy_and_reopen(case: NativeAcceptance) -> None:
    """Presets of the six generators replay on a copy and after a reopen with equal pixels."""
    presets_cover_native_types(case, GENERATORS)


@acceptance_case
def titles_filter_presets_copy_and_reopen(case: NativeAcceptance) -> None:
    """Presets of star glow and adjust levels replay on a copy and after a reopen."""
    presets_cover_native_types(case, FILTERS)


def _toonz_source(case: NativeAcceptance, document: str) -> str:
    """A Toonz raster level: an ink-outlined square painted with style 1, on transparency."""
    level = case.mutate("level.create", document, name="Cel", format="toonzRaster")
    target = {"level_id": level["level_id"], "drawing_id": {"number": 1, "suffix": ""}}
    case.mutate(
        "drawing.create", document, **target, format="toonzRaster", width=32, height=32, dpi=128
    )
    pixels = []
    for y in range(32):
        for x in range(32):
            inside = 8 <= x < 24 and 8 <= y < 24
            edge = inside and (x in (8, 23) or y in (8, 23))
            if edge:
                pixels.append({"ink": 1, "paint": 1, "tone": 0})
            elif inside:
                pixels.append({"ink": 1, "paint": 1, "tone": 255})
            else:
                pixels.append({"ink": 0, "paint": 0, "tone": 255})
    case.mutate(
        "raster.patch",
        document,
        **target,
        coordinate_space="raster_pixels_lower_left",
        x=0,
        y=0,
        width=32,
        height=32,
        sharing="all_exposures",
        pixels=pixels,
    )
    column = case.mutate("column.create", document, name="Cel")
    case.mutate(
        "column.expose",
        document,
        column_id=column["column_id"],
        level_id=level["level_id"],
        drawing_id=target["drawing_id"],
        start_frame=0,
        length=13,
    )
    return next(
        node["fx_id"]
        for node in _graph(case, document)["effects"]
        if node.get("column_id") == column["column_id"]
    )


@acceptance_case
def titles_palette_presets_copy_and_reopen(case: NativeAcceptance) -> None:
    """Presets of the four palette types replay over a Toonz raster level, copied and reopened."""
    presets_cover_native_types(case, PALETTE, _toonz_source)


def _diagnostics(case: NativeAcceptance, document: str, effect: str) -> list[str]:
    node = next(item for item in _graph(case, document)["effects"] if item["fx_id"] == effect)
    return [item["code"] for item in node["diagnostics"]]


@acceptance_case
def palette_effect_needs_toonz_source(case: NativeAcceptance) -> None:
    """FXR-09 F2: on a generated source a palette effect is diagnosed and changes nothing.

    On a Toonz raster level column the diagnostic clears and the effect changes the pixels.
    """
    document, _artwork = _artwork_fixture(case)
    gradient = case.mutate("fx.create", document, type="STD_squareGradientFx", frame_count=13)
    recolor = case.mutate("fx.create", document, type="STD_colourOverrideFx")["fx_id"]
    case.assertEqual(_diagnostics(case, document, recolor), [TOONZ_SOURCE])
    case.mutate(
        "fx.connect", document, fx_id=recolor, port="Source", source_fx_id=gradient["fx_id"]
    )
    _set(case, document, recolor, "style1", 1)
    _set(case, document, recolor, "color1", [255, 0, 0, 255])
    case.assertEqual(_diagnostics(case, document, recolor), [TOONZ_SOURCE])
    _output(case, document, gradient["fx_id"])
    plain = _pixels(case, document, 0)
    _output(case, document, recolor)
    case.assertEqual(_pixels(case, document, 0), plain)
    cel = _toonz_source(case, document)
    _output(case, document, cel)
    unchanged = _pixels(case, document, 0)
    case.mutate("fx.connect", document, fx_id=recolor, port="Source", source_fx_id=cel)
    case.assertEqual(_diagnostics(case, document, recolor), [])
    _output(case, document, recolor)
    recolored = _pixels(case, document, 0)
    case.assertNotEqual(recolored, unchanged)
    _close_worker(case)


@acceptance_case
def titles_float_behaviour_matches_conversion_rows(case: NativeAcceptance) -> None:
    """A float-pipeline preflight names the generators and palette types as integer steps."""
    document, artwork = _artwork_fixture(case)
    created = {kind: _wired_effect(case, document, kind, artwork) for kind in TITLES_S4A}
    over = case.mutate("fx.create", document, type="overFx")["fx_id"]
    sources = list(created.values())
    case.mutate("fx.port_group.set", document, fx_id=over, group="Source", sources=sources)
    _output(case, document, over)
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
    named = {row.get("fx_id") for row in rows}
    expected = {created[kind] for kind in GENERATORS + PALETTE}
    case.assertEqual(named & set(created.values()), expected, rows)
    _close_worker(case)


def _disk_inputs(case: NativeAcceptance) -> dict[str, Any]:
    """A disk on transparency as the subject, so the backdrop shows around it."""
    document, _artwork = _artwork_fixture(case)
    disk = case.mutate("fx.create", document, type="STD_radialGradientFx", frame_count=13)
    values = {"period": 3, "innerperiod": 3, "color1": [240, 200, 120, 255], "color2": [0, 0, 0, 0]}
    for name, value in values.items():
        _set(case, document, disk["fx_id"], name, value)
    return {"document_id": document, "source_fx_id": disk["fx_id"]}


def _toonz_inputs(case: NativeAcceptance) -> dict[str, Any]:
    document, _artwork = _artwork_fixture(case)
    return {"document_id": document, "source_fx_id": _toonz_source(case, document)}


@acceptance_case
def recipe_spectrum_backdrop_runs_literally(case: NativeAcceptance) -> None:
    """Run the spectrum backdrop recipe as listed and qualify its checks."""
    run_recipe_literally(case, "spectrum-backdrop", _disk_inputs)


@acceptance_case
def recipe_palette_recolor_runs_literally(case: NativeAcceptance) -> None:
    """Run the palette recolor recipe as listed and qualify its checks."""
    run_recipe_literally(case, "palette-recolor", _toonz_inputs)
