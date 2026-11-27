"""Qualify the remaining filters (w8-fx-families S9b, D-FF-9: built, not gating the W8 exit).

Thirty-five effect types: fifteen from the ino set and twenty others (`STD_lightShadingFx` is
not admitted until the two-tiling probe, and `STD_autoPatchFx` until an input is shown to change
its output, records/w7-probes/filters.md). Their native versions,
bounds and extents, the quad rule of cast shadow and corner pin, the ino blur's refused
Reference input, the source box limit of auto matte and tile, colour script's short text, the
Toonz level source the palette types need, presets through a copy and a reopen, and the float
behaviour each type states.
"""

from __future__ import annotations

from typing import TYPE_CHECKING

from mcp_case import acceptance_case
from mcp_cel_comic_cases import _parameters
from mcp_finishing_cases import _preflight_failure
from mcp_fx_authoring_cases import (
    _artwork_fixture,
    _close_worker,
    _graph,
    _output,
    _pixels,
    _reject_unchanged,
    _wired_effect,
    presets_cover_native_types,
)
from mcp_png import decode_png
from mcp_procedural_cases import check_bounds
from mcp_titles_palette_cases import TOONZ_SOURCE, _diagnostics, _toonz_source

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

INO_FILTERS = (
    "STD_inoBlurFx",
    "STD_inoChannelSelectorFx",
    "STD_inoDensityFx",
    "STD_inoLevelMasterFx",
    "STD_inoLevelrgbaFx",
    "STD_inoMaxMinFx",
    "STD_inoMedianFilterFx",
    "STD_inoMedianFx",
    "STD_inoMotionBlurFx",
    "STD_inoNegateFx",
    "STD_inoWarphvFx",
    "STD_inohlsAddFx",
    "STD_inohlsAdjustFx",
    "STD_inohsvAddFx",
    "STD_inohsvAdjustFx",
)
OTHER_FILTERS = (
    "STD_autoMatteFx",
    "STD_castShadowFx",
    "STD_colorEmbossFx",
    "STD_edgeExtendFx",
    "STD_fadeFx",
    "STD_hsvKeyFx",
    "STD_iwa_DirectionalBlurFx",
    "STD_iwa_RainbowFx",
    "STD_iwa_SpectrumFx",
    "STD_localTransparencyFx",
    "STD_multiToneFx",
    "STD_nothingFx",
    "STD_rgbKeyFx",
    "STD_rgbmCutFx",
    "STD_rgbmFadeFx",
    "STD_rgbmScaleFx",
    "STD_tileFx",
    "STD_toneHighlightFx",
)
# Act on the palette data of a Toonz level: they need a Toonz raster or vector level source.
PALETTE_FILTERS = ("STD_colourScriptFx", "STD_cornerPinFx")
FILTER_TYPES = INO_FILTERS + OTHER_FILTERS + PALETTE_FILTERS
DISTORTIONS = ("STD_castShadowFx", "STD_cornerPinFx")
# Native version 2: Rainbow and Spectrum take the gamma of the colour space; the rest are 1.
VERSION_TWO = ("STD_iwa_RainbowFx", "STD_iwa_SpectrumFx")
# Types whose native effect has no float computation: a float pipeline names each as an integer
# intermediate. The other effects, and the generator column of Rainbow, compute in float.
INTEGER_ONLY = (
    "STD_inoMedianFilterFx",
    "STD_inoMedianFx",
    "STD_inoMotionBlurFx",
    "STD_inoNegateFx",
    "STD_castShadowFx",
    "STD_colorEmbossFx",
    "STD_cornerPinFx",
    "STD_multiToneFx",
    "STD_rgbmCutFx",
    "STD_rgbmScaleFx",
    "STD_toneHighlightFx",
)
# Admitted ranges narrower than the native ones (contract.json remaining_types); points are
# bounded per axis.
BOUNDS: dict[str, dict[str, tuple[float, float]]] = {
    "STD_inoBlurFx": {"radius": (0, 50)},
    "STD_inoChannelSelectorFx": {"red_source": (1, 4), "alpha_source": (1, 4)},
    "STD_inoMaxMinFx": {"radius": (0, 15), "degree": (0, 180)},
    "STD_inoMedianFilterFx": {"radius": (0, 8)},
    "STD_inoMedianFx": {"radius": (0, 2)},
    "STD_inoMotionBlurFx": {
        "x1": (-200, 200),
        "y2": (-200, 200),
        "scale": (0, 2),
        "zanzo_length": (0, 200),
    },
    "STD_inoWarphvFx": {"h_maxlen": (0, 50), "v_maxlen": (0, 50)},
    "STD_inohlsAdjustFx": {
        "scale_hue": (0, 10),
        "shift_hue": (-360, 360),
        "shift_lightness": (-1, 1),
        "shift_saturation": (-1, 1),
    },
    "STD_inohsvAdjustFx": {
        "scale_value": (0, 10),
        "shift_hue": (-360, 360),
        "shift_value": (-1, 1),
    },
    "STD_castShadowFx": {"bottom_left_b": (-1000, 1000), "up_blur": (0, 50)},
    "STD_colorEmbossFx": {"radius": (0.1, 10)},
    "STD_cornerPinFx": {"top_right_a": (-1000, 1000)},
    "STD_edgeExtendFx": {"radius": (0, 64)},
    "STD_iwa_DirectionalBlurFx": {"angle": (-3600, 3600), "intensity": (0, 32)},
    "STD_iwa_RainbowFx": {"center": (-1e5, 1e5), "radius": (1, 10000)},
    "STD_rgbmScaleFx": {"red": (0, 1000), "matte": (0, 1000)},
    "STD_tileFx": {"margin": (-100, 100)},
    "STD_toneHighlightFx": {"softness": (0, 50)},
}
HALF_EXR = "rgba-half-exr"
INTERMEDIATE = "fx_integer_intermediate"
SMALL_RENDER = {"start_frame": 0, "end_frame": 0, "width": 32, "height": 32}


@acceptance_case
def filters_catalog_bounds_and_refusals(case: NativeAcceptance) -> None:
    """Each type lists its native version and inputs, and its bounds hold before mutation."""
    effects = case.success("fx.catalog", {"types": list(FILTER_TYPES)})["effects"]
    catalog = {entry["type"]: entry for entry in effects}
    case.assertEqual(set(catalog), set(FILTER_TYPES))
    for kind, entry in catalog.items():
        case.assertEqual(entry["replay_class"], "stateless", kind)
        case.assertEqual(entry["seed_parameters"], [], kind)
        case.assertEqual(entry["native_fx_version"], 2 if kind in VERSION_TWO else 1, kind)
        case.assertEqual(entry["required_inputs"], [], kind)
        case.assertTrue(all(parameter["supported"] for parameter in entry["parameters"]), kind)
    extents = {item["name"]: item for item in catalog["STD_inoBlurFx"]["extent_parameters"]}
    case.assertEqual(extents["radius"], {"name": "radius", "coefficient": 1, "max_px": 1024})
    for kind in DISTORTIONS:
        case.assertEqual([item["id"] for item in catalog[kind]["constraints"]], ["distort_quad"])
    document, artwork = _artwork_fixture(case)
    for kind, bounds in BOUNDS.items():
        effect = _wired_effect(case, document, kind, artwork)
        check_bounds(case, document, effect, kind, bounds)
    _close_worker(case)


@acceptance_case
def filters_light_shading_is_not_admitted(case: NativeAcceptance) -> None:
    """Light shading is outside the profile until the two-tiling probe shows it equal, and auto
    patch until an input is shown to change its output."""
    catalog = case.fx_catalog()
    admitted = {entry["type"] for entry in catalog["effects"]}
    document, _artwork = _artwork_fixture(case)
    for kind in ("STD_lightShadingFx", "STD_autoPatchFx"):
        case.assertNotIn(kind, admitted)
        error = case.failure("fx.create", case.write_params(document, {"type": kind}))
        case.assertIn(error["code"], ("UNSUPPORTED_FX", case.schema_code()), error)
    _close_worker(case)


@acceptance_case
def filters_ino_blur_does_not_admit_a_reference(case: NativeAcceptance) -> None:
    """Connecting the ino blur's Reference is refused as `PORT_NOT_ADMITTED`, changing nothing,
    so no render ever carries it."""
    document, artwork = _artwork_fixture(case)
    blur = _wired_effect(case, document, "STD_inoBlurFx", artwork)
    _output(case, document, blur)
    _width, _height, pixels = decode_png(case.preview(document))
    case.assertEqual(len(pixels), 32 * 32)
    params = {"fx_id": blur, "port": "Reference", "source_fx_id": artwork}
    _reject_unchanged(case, document, "fx.connect", params, "PORT_NOT_ADMITTED")
    error = case.failure("fx.connect", case.write_params(document, params))
    case.assertEqual(
        (error["details"]["reason"], error["details"]["port"]), ("port_not_admitted", "Reference")
    )
    _width, _height, after = decode_png(case.preview(document))
    case.assertEqual(after, pixels)
    _close_worker(case)


def _blank_drawing(case: NativeAcceptance, document: str, size: int, dpi: int) -> str:
    """A blank Toonz raster drawing of size x size pixels at dpi, exposed in a new column."""
    level = case.mutate("level.create", document, name=f"Blank {dpi}", format="toonzRaster")
    target = {"level_id": level["level_id"], "drawing_id": {"number": 1, "suffix": ""}}
    case.mutate(
        "drawing.create", document, **target, format="toonzRaster", width=size, height=size, dpi=dpi
    )
    column = case.mutate("column.create", document, name=f"Blank {dpi}")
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
def filters_source_box_is_bounded_for_auto_matte_and_tile(case: NativeAcceptance) -> None:
    """Auto matte and tile refuse a Source box over 4 megapixels and render a small one."""
    document, _artwork = _artwork_fixture(case)
    wide = _blank_drawing(case, document, 128, 4)
    small = _blank_drawing(case, document, 64, 128)
    for kind in ("STD_autoMatteFx", "STD_tileFx"):
        effect = case.mutate("fx.create", document, type=kind)["fx_id"]
        case.mutate("fx.connect", document, fx_id=effect, port="Source", source_fx_id=small)
        _output(case, document, effect)
        _width, _height, pixels = decode_png(case.preview(document))
        case.assertEqual(len(pixels), 32 * 32, kind)
        case.mutate("fx.connect", document, fx_id=effect, port="Source", source_fx_id=wide)
        details = _preflight_failure(case, document, "render.submit", SMALL_RENDER)
        case.assertEqual((details["reason"], details["fx_id"]), ("source_box", effect), kind)
        case.assertGreater(details["box_px"], details["max_px"], kind)
    _close_worker(case)


def _refuse_constraint(
    case: NativeAcceptance, document: str, effect: str, parameter: str, value: list[float]
) -> None:
    params = {"fx_id": effect, "parameter": parameter, "value": value}
    _reject_unchanged(case, document, "fx.parameter.set", params, "PARAMETER_CONSTRAINT")


@acceptance_case
def filters_distortion_quads_stay_non_degenerate(case: NativeAcceptance) -> None:
    """Cast shadow and corner pin refuse short edges, collinear corners and a ratio over 4."""
    document, artwork = _artwork_fixture(case)
    for kind in DISTORTIONS:
        effect = _wired_effect(case, document, kind, artwork)
        # An edge of half a unit; three corners on one line; a destination edge 80 times its
        # source edge. The default quads are +-400 squares.
        _refuse_constraint(case, document, effect, "bottom_right_b", [-399.5, -400])
        _refuse_constraint(case, document, effect, "top_left_b", [0, -400])
        _refuse_constraint(case, document, effect, "bottom_right_b", [-390, -400])
        _refuse_constraint(case, document, effect, "bottom_right_a", [-399.5, -400])
        good = {"fx_id": effect, "parameter": "bottom_right_b", "value": [300, -400]}
        case.mutate("fx.parameter.set", document, **good)
        # Linear keys that pass through a zero-length edge between two good keys are refused,
        # and a key that is not linear is refused as an unsupported shape.
        keys = {"fx_id": effect, "parameter": "bottom_right_b"}
        case.mutate("fx.parameter.set_key", document, frame=0, value=[300, -400], **keys)
        params = {**keys, "frame": 12, "value": [-1000, -400]}
        _reject_unchanged(case, document, "fx.parameter.set_key", params, "PARAMETER_CONSTRAINT")
        case.mutate("fx.parameter.set_key", document, frame=12, value=[100, -400], **keys)
        channels = case.success("animation.channels", {"document_id": document, "fx_id": effect})
        names = {item["channel"]: item for item in channels["channels"]}
        case.assertIn("bottom_right_b.x", names, kind)
        ease = [
            {
                "frame": 0,
                "value": 300,
                "interpolation": "ease_in_out",
                "outgoing": {"frames": 2},
            },
            {
                "frame": 12,
                "value": 100,
                "interpolation": "linear",
                "incoming": {"kind": "ease", "frames": 2},
            },
        ]
        unit = names["bottom_right_b.x"]["unit"]
        request = {"fx_id": effect, "channel": "bottom_right_b.x", "unit": unit, "keys": ease}
        _reject_unchanged(case, document, "animation.set_keys", request, "UNSUPPORTED_PARAMETER")
    _close_worker(case)


@acceptance_case
def filters_colour_script_keep_prefix_is_short_text(case: NativeAcceptance) -> None:
    """Colour script's style prefix is empty by default, at most 64 units, never blank."""
    document, artwork = _artwork_fixture(case)
    script = _wired_effect(case, document, "STD_colourScriptFx", artwork)
    entry = _parameters(case, document, script)["keepPrefix"]
    case.assertEqual((entry["kind"], entry["value"]), ("text", ""))
    case.assertEqual((entry["schema"]["minLength"], entry["schema"]["maxLength"]), (0, 64))
    too_long = {"fx_id": script, "parameter": "keepPrefix", "value": "x" * 65}
    _reject_unchanged(case, document, "fx.parameter.set", too_long, "OUT_OF_RANGE")
    blank = {"fx_id": script, "parameter": "keepPrefix", "value": "   "}
    _reject_unchanged(case, document, "fx.parameter.set", blank, "INVALID_PARAMS")
    for value in ("Skin", "x" * 64, ""):
        case.mutate("fx.parameter.set", document, fx_id=script, parameter="keepPrefix", value=value)
    _close_worker(case)


@acceptance_case
def filters_palette_types_need_a_toonz_source(case: NativeAcceptance) -> None:
    """Auto patch, colour script and corner pin report TOONZ_LEVEL_SOURCE_REQUIRED off a cel."""
    document, artwork = _artwork_fixture(case)
    cel = _toonz_source(case, document)
    for kind in PALETTE_FILTERS:
        node = case.mutate("fx.create", document, type=kind)
        effect, port = node["fx_id"], node["ports"][0]["name"]
        case.assertEqual([item["code"] for item in node["diagnostics"]], [TOONZ_SOURCE], kind)
        case.mutate("fx.connect", document, fx_id=effect, port=port, source_fx_id=artwork)
        case.assertEqual(_diagnostics(case, document, effect), [TOONZ_SOURCE], kind)
        case.mutate("fx.connect", document, fx_id=effect, port=port, source_fx_id=cel)
        case.assertEqual(_diagnostics(case, document, effect), [], kind)
    _close_worker(case)


def _disk_source(case: NativeAcceptance, document: str) -> str:
    """A disk on transparency, which edge extend grows into the empty ring around it."""
    disk = case.mutate("fx.create", document, type="STD_radialGradientFx", frame_count=13)
    values = {"period": 3, "innerperiod": 3, "color1": [240, 200, 120, 255], "color2": [0, 0, 0, 0]}
    for name, value in values.items():
        case.mutate("fx.parameter.set", document, fx_id=disk["fx_id"], parameter=name, value=value)
    return disk["fx_id"]


# The default quadrant artwork is opaque: edge extend needs transparency to extend into.
OWN_SOURCES = {"STD_edgeExtendFx": _disk_source}


def _presets(case: NativeAcceptance, kinds: tuple[str, ...]) -> None:
    presets_cover_native_types(case, kinds, own_sources=OWN_SOURCES)


@acceptance_case
def filters_ino_presets_copy_and_reopen_first(case: NativeAcceptance) -> None:
    """Presets of the first five ino filters replay on a copy and after a reopen."""
    _presets(case, INO_FILTERS[:5])


@acceptance_case
def filters_ino_presets_copy_and_reopen_second(case: NativeAcceptance) -> None:
    """Presets of the next five ino filters replay on a copy and after a reopen."""
    _presets(case, INO_FILTERS[5:10])


@acceptance_case
def filters_ino_presets_copy_and_reopen_third(case: NativeAcceptance) -> None:
    """Presets of the last five ino filters replay on a copy and after a reopen."""
    _presets(case, INO_FILTERS[10:])


@acceptance_case
def filters_other_presets_copy_and_reopen_first(case: NativeAcceptance) -> None:
    """Presets of the first six other filters replay on a copy and after a reopen."""
    _presets(case, OTHER_FILTERS[:6])


@acceptance_case
def filters_other_presets_copy_and_reopen_second(case: NativeAcceptance) -> None:
    """Presets of the next six other filters replay on a copy and after a reopen."""
    _presets(case, OTHER_FILTERS[6:12])


@acceptance_case
def filters_other_presets_copy_and_reopen_third(case: NativeAcceptance) -> None:
    """Presets of the last six other filters replay on a copy and after a reopen."""
    _presets(case, OTHER_FILTERS[12:])


@acceptance_case
def filters_palette_presets_copy_and_reopen(case: NativeAcceptance) -> None:
    """Presets of the three palette-aware filters replay over a Toonz raster level."""
    presets_cover_native_types(case, PALETTE_FILTERS, _toonz_source, own_sources=OWN_SOURCES)


# The corners of the default Corner Pin quads (the same for source and destination).
CORNER_PIN_CORNERS = {
    "bottom_left": (-400, -400),
    "bottom_right": (400, -400),
    "top_left": (-400, 400),
    "top_right": (400, 400),
}


@acceptance_case
def filters_corner_pin_bilinear_follows_each_moved_corner(case: NativeAcceptance) -> None:
    """Under the bilinear distortion, moving any one corner of the destination or the source quad
    changes the render of a Toonz raster cel that is its own texture (E34). A move of 20 units
    along an edge leaves part of the texture on the tile: the inverse of the mapping returned a
    root that is no preimage, and its NaN bound lost the whole texture. A move of 400 units out
    along a diagonal puts the texture off the tile and leaves none of it: the cel's own pixels
    were kept in its place. The two renders differ from each other and from the unmoved one."""
    document, _artwork = _artwork_fixture(case)
    cel = _toonz_source(case, document)
    corner_pin = _wired_effect(case, document, "STD_cornerPinFx", cel)
    _output(case, document, corner_pin)
    case.mutate("fx.parameter.set", document, fx_id=corner_pin, parameter="distort_type", value=1)
    baseline = _pixels(case, document, 6)
    for quad in ("a", "b"):
        for corner, (x, y) in CORNER_PIN_CORNERS.items():
            parameter = f"{corner}_{quad}"
            outward = (400 * (1 if x > 0 else -1), 400 * (1 if y > 0 else -1))
            renders = {}
            for how, (dx, dy) in {"edge": (20, 0), "diagonal": outward}.items():
                case.mutate(
                    "fx.parameter.set",
                    document,
                    fx_id=corner_pin,
                    parameter=parameter,
                    value=[x + dx, y + dy],
                )
                renders[how] = _pixels(case, document, 6)
                case.assertNotEqual(renders[how], baseline, f"{parameter} moved along the {how}")
            case.assertNotEqual(renders["edge"], renders["diagonal"], parameter)
            case.mutate(
                "fx.parameter.set", document, fx_id=corner_pin, parameter=parameter, value=[x, y]
            )
    case.assertEqual(_pixels(case, document, 6), baseline)
    _close_worker(case)


@acceptance_case
def filters_float_behaviour_matches_conversion_rows(case: NativeAcceptance) -> None:
    """A float-pipeline preflight names exactly the types whose native effect has no float."""
    document, artwork = _artwork_fixture(case)
    created = {kind: _wired_effect(case, document, kind, artwork) for kind in FILTER_TYPES}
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
    expected = {created[kind] for kind in INTEGER_ONLY}
    case.assertEqual(named & set(created.values()), expected, rows)
    _close_worker(case)
