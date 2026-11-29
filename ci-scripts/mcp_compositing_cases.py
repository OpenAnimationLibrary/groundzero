"""Qualify the compositing modes (w8-fx-families S9a, D-FF-9: built, not gating the W8 exit).

Twenty-nine effect types: the 22 ino blend modes and the seven core combinations. Their native
versions, bounds, the required Back input of the blends (a diagnostic on the node and a render
refusal), five modes against their formulas on two different cards, the Source group of the six
combinations that have one, presets through a copy and a reopen, and the float behaviour (every
one of them computes in float).
"""

from __future__ import annotations

from typing import TYPE_CHECKING

from mcp_case import acceptance_case
from mcp_cel_comic_cases import _parameters
from mcp_finishing_cases import _preflight_failure
from mcp_fx_authoring_cases import (
    _artwork_fixture,
    _close_worker,
    _output,
    _wired_effect,
    presets_cover_native_types,
)
from mcp_fx_port_cases import _cards, _set
from mcp_png import Pixel, decode_png
from mcp_procedural_cases import check_bounds

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

INO_MODES = (
    "Add",
    "ColorBurn",
    "ColorDodge",
    "CrossDissolve",
    "Darken",
    "DarkerColor",
    "Divide",
    "HardLight",
    "HardMix",
    "Lighten",
    "LighterColor",
    "LinearBurn",
    "LinearDodge",
    "LinearLight",
    "Multiply",
    "Over",
    "Overlay",
    "PinLight",
    "Screen",
    "SoftLight",
    "Subtract",
    "VividLight",
)
INO_BLENDS = tuple(f"STD_ino{mode}Fx" for mode in INO_MODES)
# The core combinations; every one but atop composites a Source group in port order.
COMBINATIONS = ("addFx", "atopFx", "colorBurnFx", "colorDodgeFx", "maxFx", "minFx", "subFx")
GROUPED = tuple(kind for kind in COMBINATIONS if kind != "atopFx")
COMPOSITING_TYPES = INO_BLENDS + COMBINATIONS
HALF_EXR = "rgba-half-exr"
INTERMEDIATE = "fx_integer_intermediate"
NONLINEAR = 2
# Two different opaque cards; with the nonlinear colour space each mode is its formula on the
# 8-bit channels (multiply 200 * 100 / 255 = 78.4, screen 255 - 55 * 155 / 255 = 221.6, and so on).
FORE = (200, 100, 50, 255)
BACK = (100, 200, 150, 255)
FORMULAS: dict[str, Pixel] = {
    "STD_inoMultiplyFx": (78, 78, 29, 255),
    "STD_inoDarkenFx": (100, 100, 50, 255),
    "STD_inoLightenFx": (200, 200, 150, 255),
    "STD_inoAddFx": (255, 255, 200, 255),
    "STD_inoScreenFx": (222, 222, 171, 255),
}
ROUNDING = 2


def _card(case: NativeAcceptance, document: str, color: tuple[int, ...]) -> str:
    card = case.mutate("fx.create", document, type="colorCardFx", frame_count=13)["fx_id"]
    case.mutate("fx.parameter.set", document, fx_id=card, parameter="color", value=list(color))
    return card


def _midtone(case: NativeAcceptance, document: str) -> str:
    """An opaque mid-tone source: a blend of it with itself changes with its opacity."""
    return _card(case, document, (200, 120, 60, 255))


@acceptance_case
def compositing_catalog_bounds_and_refusals(case: NativeAcceptance) -> None:
    """Each type lists its native version and inputs, and its bounds hold before mutation."""
    effects = case.success("fx.catalog", {"types": list(COMPOSITING_TYPES)})["effects"]
    catalog = {entry["type"]: entry for entry in effects}
    case.assertEqual(set(catalog), set(COMPOSITING_TYPES))
    for kind, entry in catalog.items():
        blend = kind in INO_BLENDS
        case.assertEqual(entry["replay_class"], "stateless", kind)
        case.assertEqual(entry["seed_parameters"], [], kind)
        case.assertEqual(entry["native_fx_version"], 2 if blend else 1, kind)
        case.assertEqual(entry["required_inputs"], ["Back"] if blend else [], kind)
        case.assertTrue(all(parameter["supported"] for parameter in entry["parameters"]), kind)
    document, artwork = _artwork_fixture(case)
    for kind in INO_BLENDS:
        effect = _wired_effect(case, document, kind, artwork)
        schemas = _parameters(case, document, effect)
        opacity = (0, 10) if kind == "STD_inoAddFx" else (0, 1)
        for name, expected in (("opacity", opacity), ("gammaAdjust", (-5, 5))):
            schema = schemas[name]["schema"]
            case.assertEqual((schema["minimum"], schema["maximum"]), expected, f"{kind} {name}")
        if kind in ("STD_inoAddFx", "STD_inoMultiplyFx"):
            bounds = {"opacity": opacity, "gammaAdjust": (-5, 5)}
            check_bounds(case, document, effect, kind, bounds)
    add = _wired_effect(case, document, "addFx", artwork)
    check_bounds(case, document, add, "addFx", {"value": (0, 100)})
    _close_worker(case)


@acceptance_case
def compositing_blend_back_is_required(case: NativeAcceptance) -> None:
    """A blend reports its open Back, and a render with it open is refused before any pixel."""
    document = case.create("Blend back")
    for kind in INO_BLENDS:
        node = case.mutate("fx.create", document, type=kind)
        case.assertEqual([item["code"] for item in node["diagnostics"]], ["REQUIRED_INPUT_MISSING"])
        case.assertEqual(node["diagnostics"][0]["port"], "Back", kind)
    fore = _card(case, document, FORE)
    blend = case.mutate("fx.create", document, type="STD_inoMultiplyFx")["fx_id"]
    case.mutate("fx.connect", document, fx_id=blend, port="Fore", source_fx_id=fore)
    _output(case, document, blend)
    request = {"start_frame": 0, "end_frame": 0, "width": 32, "height": 32}
    details = _preflight_failure(case, document, "render.submit", request)
    case.assertEqual((details["reason"], details["fx_id"]), ("missing_input", blend))
    case.assertEqual((details["port"], details["frame"]), ("Back", 0))
    back = _card(case, document, BACK)
    connected = case.mutate("fx.connect", document, fx_id=blend, port="Back", source_fx_id=back)
    case.assertEqual(connected["diagnostics"], [])
    width, height, pixels = decode_png(case.preview(document))
    case.assertEqual((width, height, len(pixels)), (32, 32, 32 * 32))
    _close_worker(case)


@acceptance_case
def compositing_blend_modes_follow_their_formulas(case: NativeAcceptance) -> None:
    """Multiply, darken, lighten, add and screen of two opaque cards give their formulas."""
    document = case.create("Blend formulas")
    fore = _card(case, document, FORE)
    back = _card(case, document, BACK)
    for kind, expected in FORMULAS.items():
        blend = case.mutate("fx.create", document, type=kind)["fx_id"]
        case.mutate(
            "fx.parameter.set", document, fx_id=blend, parameter="colorSpaceMode", value=NONLINEAR
        )
        case.mutate("fx.connect", document, fx_id=blend, port="Fore", source_fx_id=fore)
        case.mutate("fx.connect", document, fx_id=blend, port="Back", source_fx_id=back)
        _output(case, document, blend)
        _width, _height, pixels = decode_png(case.preview(document))
        far = [p for p in pixels if any(abs(a - b) > ROUNDING for a, b in zip(p, expected))]
        case.assertEqual(far, [], f"{kind} expected {expected}")
    _close_worker(case)


@acceptance_case
def compositing_combinations_take_a_source_group(case: NativeAcceptance) -> None:
    """Six combinations list and edit a Source group of 2 to 64 ports; atop and the blends none."""
    document = case.create("Combination groups")
    entries = case.fx_catalog(full=True)["effects"]
    groups = {
        entry["type"]: entry.get("port_groups") or []
        for entry in entries
        if entry["type"] in COMPOSITING_TYPES
    }
    editable = [{"prefix": "Source", "min_ports": 2, "max_ports": 64, "editable": True}]
    for kind in COMPOSITING_TYPES:
        case.assertEqual(groups[kind], editable if kind in GROUPED else [], kind)
    cards = _cards(case, document)
    for kind in GROUPED:
        effect = case.mutate("fx.create", document, type=kind)["fx_id"]
        grown = _set(case, document, effect, cards[:3])
        # Three sources, and the editor's normal form keeps one empty port after them.
        expected = (["Source3", "Source4"], [])
        case.assertEqual((grown["ports_added"], grown["ports_removed"]), expected, kind)
        _output(case, document, effect)
        _width, _height, pixels = decode_png(case.preview(document))
        case.assertEqual(len(pixels), 32 * 32, kind)
    _close_worker(case)


def _presets(case: NativeAcceptance, kinds: tuple[str, ...]) -> None:
    presets_cover_native_types(case, kinds, _midtone)


@acceptance_case
def compositing_ino_presets_copy_and_reopen_first(case: NativeAcceptance) -> None:
    """Presets of the first six ino blends replay on a copy and after a reopen."""
    _presets(case, INO_BLENDS[:6])


@acceptance_case
def compositing_ino_presets_copy_and_reopen_second(case: NativeAcceptance) -> None:
    """Presets of the next six ino blends replay on a copy and after a reopen."""
    _presets(case, INO_BLENDS[6:12])


@acceptance_case
def compositing_ino_presets_copy_and_reopen_third(case: NativeAcceptance) -> None:
    """Presets of the next five ino blends replay on a copy and after a reopen."""
    _presets(case, INO_BLENDS[12:17])


@acceptance_case
def compositing_ino_presets_copy_and_reopen_fourth(case: NativeAcceptance) -> None:
    """Presets of the last five ino blends replay on a copy and after a reopen."""
    _presets(case, INO_BLENDS[17:])


@acceptance_case
def compositing_combination_presets_copy_and_reopen(case: NativeAcceptance) -> None:
    """Presets of the seven core combinations replay on a copy and after a reopen."""
    _presets(case, COMBINATIONS)


@acceptance_case
def compositing_float_behaviour_matches_conversion_rows(case: NativeAcceptance) -> None:
    """Every type computes in float: a float-pipeline preflight names none as an intermediate."""
    document, artwork = _artwork_fixture(case)
    created = {kind: _wired_effect(case, document, kind, artwork) for kind in COMPOSITING_TYPES}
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
    case.assertEqual(named & set(created.values()), set(), rows)
    _close_worker(case)
