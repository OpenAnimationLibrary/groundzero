"""Qualify the procedural backgrounds, distortion and cel motion blur family (w8-fx-families S3a).

Fourteen effect types: their bounds and refusals, fractal noise's enum subset and conical pin,
warp's required warper, the replay class and seeds of the two cel blurs, presets through a copy
and a reopen, the float behaviour each type states and the four recipes. `STD_iwa_TileFx` (S3b)
is not admitted: its tile placement is not fixed for the Shrink case (BUGS E17,
records/w7-probes/procedural.md).
"""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_cel_comic_cases import _parameters, _render, _seed_row, _value
from mcp_finishing_cases import _preflight_failure
from mcp_fx_authoring_cases import (
    _artwork_fixture,
    _close_worker,
    _disk,
    _output,
    _reject_unchanged,
    _wired_effect,
    presets_cover_native_types,
)
from mcp_recipe_cases import run_recipe_literally

if TYPE_CHECKING:
    from collections.abc import Mapping

    from mcp_acceptance import NativeAcceptance

PROCEDURAL_TYPES = (
    "checkBoardFx",
    "STD_iwa_SpinGradientFx",
    "STD_fourPointsGradientFx",
    "STD_inopnCloudsFx",
    "STD_iwa_FractalNoiseFx",
    "STD_kaleidoFx",
    "STD_alphaDistanceGradientFx",
    "STD_warpFx",
    "STD_rippleFx",
    "STD_randomWaveFx",
    "STD_linearWaveFx",
    "STD_perlinNoiseFx",
    "STD_celDirectionalBlurFx",
    "STD_celRadialBlurFx",
)
# The seed parameter of each seeded type.
SEEDS = {"STD_celDirectionalBlurFx": "noiseSeed", "STD_celRadialBlurFx": "seed"}
# Types whose native effect does not compute in float: a float pipeline names each as an integer
# intermediate. The other generators enable float and, since N-W8-1, so do their columns.
INTEGER_ONLY = {"STD_fourPointsGradientFx", "STD_randomWaveFx", "STD_linearWaveFx"}
# Admitted ranges narrower than the native ones (fx-finishing S3); points are bounded per axis.
BOUNDS: dict[str, dict[str, tuple[float, float]]] = {
    "STD_iwa_SpinGradientFx": {"center": (-1e5, 1e5)},
    "STD_fourPointsGradientFx": {"Point_1": (-1e5, 1e5)},
    "STD_inopnCloudsFx": {"size": (1, 1000), "z": (-1e4, 1e4)},
    "STD_iwa_FractalNoiseFx": {"offsetTurbulence": (-1e5, 1e5), "subOffset": (-1e3, 1e3)},
    "STD_kaleidoFx": {"center": (-500, 500), "angle": (-3600, 3600)},
    "STD_alphaDistanceGradientFx": {"outsideThreshold": (0, 128), "blurSize": (0, 128)},
    "STD_warpFx": {"intensity": (-100, 100)},
    "STD_rippleFx": {
        "period": (1, 1e4),
        "count": (0, 1000),
        "center": (-1e4, 1e4),
        "scalex": (1, 1000),
    },
    "STD_randomWaveFx": {"evolution": (0, 1e4), "positionx": (-1e4, 1e4)},
    "STD_linearWaveFx": {"period": (1, 1e4), "amplitude": (-1000, 1000), "phase": (-3600, 3600)},
    "STD_perlinNoiseFx": {"size": (1, 200), "evolution": (0, 1e4)},
    "STD_celDirectionalBlurFx": {"angle": (-3600, 3600), "frontStrength": (0, 256)},
    "STD_celRadialBlurFx": {
        "center": (-1e4, 1e4),
        "outerStrength": (0, 500),
        "outerOffset": (0, 250),
    },
}
# Values that make the seed draw something: noise variation on, over a blur that reaches.
SEEDED_VALUES: dict[str, dict[str, Any]] = {
    "STD_celDirectionalBlurFx": {
        "frontStrength": 12,
        "backStrength": 12,
        "noiseVariation": 100,
        "noiseThickness": 3,
        "noiseType": 1,
    },
    "STD_celRadialBlurFx": {
        "outerStrength": 20,
        "noiseVariation": 100,
        "noiseThickness": 3,
        "noiseType": 1,
    },
}
HALF_EXR = "rgba-half-exr"
INTERMEDIATE = "fx_integer_intermediate"


def check_bounds(
    case: NativeAcceptance,
    document: str,
    effect: str,
    kind: str,
    bounds: Mapping[str, tuple[float, float]],
) -> None:
    """Advertised bounds, both endpoints accepted, just outside refused with nothing changed."""
    for name, (low, high) in bounds.items():
        schema = _parameters(case, document, effect)[name]["schema"]
        limits = schema["items"] if schema["type"] == "array" else schema
        case.assertEqual((limits["minimum"], limits["maximum"]), (low, high), f"{kind} {name}")
        outside = 1 if limits["type"] == "integer" else 0.001
        for number in (low - outside, high + outside):
            params = {"fx_id": effect, "parameter": name, "value": _value(schema, number)}
            _reject_unchanged(case, document, "fx.parameter.set", params, "OUT_OF_RANGE")
        # Ends in the low endpoint, so a later parameter's endpoints meet no constraint.
        for number in (low, high, low):
            value = _value(schema, number)
            case.mutate("fx.parameter.set", document, fx_id=effect, parameter=name, value=value)


@acceptance_case
def procedural_catalog_bounds_and_refusals(case: NativeAcceptance) -> None:
    """Each type is listed with its replay class and seeds, and its bounds hold before mutation."""
    effects = case.success("fx.catalog", {"types": list(PROCEDURAL_TYPES)})["effects"]
    catalog = {entry["type"]: entry for entry in effects}
    case.assertEqual(set(catalog), set(PROCEDURAL_TYPES))
    for kind, entry in catalog.items():
        seed = SEEDS.get(kind)
        case.assertEqual(entry["replay_class"], "seeded_stateless" if seed else "stateless", kind)
        case.assertEqual(entry["seed_parameters"], [seed] if seed else [], kind)
        case.assertTrue(all(parameter["supported"] for parameter in entry["parameters"]), kind)
    case.assertEqual(catalog["STD_warpFx"]["required_inputs"], ["warper"])
    extents = {item["name"]: item for item in catalog["STD_warpFx"]["extent_parameters"]}
    expected = {"name": "intensity", "coefficient": 5.74, "max_px": 1024}
    case.assertEqual(extents["intensity"], expected)
    document, artwork = _artwork_fixture(case)
    for kind, bounds in BOUNDS.items():
        effect = _wired_effect(case, document, kind, artwork)
        check_bounds(case, document, effect, kind, bounds)
    _close_worker(case)


@acceptance_case
def procedural_fractal_noise_subset_and_pins(case: NativeAcceptance) -> None:
    """Fractal noise admits the fractal types 0, 1, 2, 3, 6 and 7 and keeps conical off."""
    document, _artwork = _artwork_fixture(case)
    noise = case.mutate("fx.create", document, type="STD_iwa_FractalNoiseFx", frame_count=13)
    effect = noise["fx_id"]
    entries = _parameters(case, document, effect)
    case.assertEqual(entries["fractalType"]["schema"]["enum"], [0, 1, 2, 3, 6, 7])
    case.assertEqual(entries["doConical"]["schema"]["const"], False)
    for value in (4, 5):
        params = {"fx_id": effect, "parameter": "fractalType", "value": value}
        _reject_unchanged(case, document, "fx.parameter.set", params, "OUT_OF_RANGE")
    params = {"fx_id": effect, "parameter": "doConical", "value": True}
    _reject_unchanged(case, document, "fx.parameter.set", params, "OUT_OF_RANGE")
    for value in (7, 6, 0):
        params = {"fx_id": effect, "parameter": "fractalType", "value": value}
        case.mutate("fx.parameter.set", document, **params)
    case.mutate("fx.parameter.set", document, fx_id=effect, parameter="doConical", value=False)
    _close_worker(case)


@acceptance_case
def procedural_warp_reports_its_missing_warper(case: NativeAcceptance) -> None:
    """Warp reports REQUIRED_INPUT_MISSING for its warper until one is connected."""
    document, artwork = _artwork_fixture(case)
    warp = case.mutate("fx.create", document, type="STD_warpFx")
    case.assertEqual([item["code"] for item in warp["diagnostics"]], ["REQUIRED_INPUT_MISSING"])
    case.assertEqual(warp["diagnostics"][0]["port"], "warper")
    fields = {"fx_id": warp["fx_id"], "source_fx_id": artwork}
    case.mutate("fx.connect", document, port="Source", **fields)
    connected = case.mutate("fx.connect", document, port="warper", **fields)
    case.assertEqual(connected["diagnostics"], [])
    _close_worker(case)


@acceptance_case
def procedural_extent_refuses_a_wide_displacement(case: NativeAcceptance) -> None:
    """Warp pads its input by 5.74 times its intensity: a render past 1,024 px is refused."""
    document, artwork = _artwork_fixture(case)
    warp = _wired_effect(case, document, "STD_warpFx", artwork)
    case.mutate("fx.parameter.set", document, fx_id=warp, parameter="intensity", value=100)
    _output(case, document, warp)
    large = {"start_frame": 0, "end_frame": 0, "width": 2048, "height": 2048}
    details = _preflight_failure(case, document, "render.submit", large)
    case.assertEqual((details["reason"], details["fx_id"]), ("extent", warp))
    case.assertEqual((details["parameter"], details["max_px"]), ("intensity", 1024))
    case.assertGreater(details["extent_px"], 1024)
    _close_worker(case)


@acceptance_case
def procedural_tile_is_not_admitted(case: NativeAcceptance) -> None:
    """Tile is outside the profile: it is not listed and a call to create it fails (S3b)."""
    catalog = case.fx_catalog()
    case.assertNotIn("STD_iwa_TileFx", {entry["type"] for entry in catalog["effects"]})
    document, _artwork = _artwork_fixture(case)
    error = case.failure("fx.create", case.write_params(document, {"type": "STD_iwa_TileFx"}))
    case.assertIn(error["code"], ("UNSUPPORTED_FX", case.schema_code()), error)
    _close_worker(case)


@acceptance_case
def procedural_presets_copy_and_reopen_first_half(case: NativeAcceptance) -> None:
    """Presets of the first seven types replay on a copy and after a reopen with equal pixels."""
    presets_cover_native_types(case, PROCEDURAL_TYPES[:7])


@acceptance_case
def procedural_presets_copy_and_reopen_second_half(case: NativeAcceptance) -> None:
    """Presets of the other seven types replay on a copy and after a reopen with equal pixels."""
    presets_cover_native_types(case, PROCEDURAL_TYPES[7:])


def _seeded_blur(case: NativeAcceptance, kind: str) -> None:
    """Seeds are recorded in provenance, replayed, and constant-keyed (FXR-09 #3 for S3a)."""
    seed = SEEDS[kind]
    document, artwork = _artwork_fixture(case)
    effect = _wired_effect(case, document, kind, artwork)
    for name, value in SEEDED_VALUES[kind].items():
        case.mutate("fx.parameter.set", document, fx_id=effect, parameter=name, value=value)
    _output(case, document, effect)
    first, provenance = _render(case, document, 0)
    row = _seed_row(provenance, effect)
    case.assertEqual((row["replay_class"], row["seeds"]), ("seeded_stateless", {seed: 1}), kind)
    case.assertEqual(_render(case, document, 0)[0], first, kind)
    case.mutate("fx.parameter.set", document, fx_id=effect, parameter=seed, value=2)
    second, provenance = _render(case, document, 0)
    case.assertNotEqual(second, first, kind)
    case.assertEqual(_seed_row(provenance, effect)["seeds"], {seed: 2}, kind)
    case.mutate("fx.parameter.set", document, fx_id=effect, parameter=seed, value=1)
    case.mutate("fx.parameter.set_key", document, fx_id=effect, parameter=seed, frame=0, value=1)
    case.mutate("fx.parameter.set_key", document, fx_id=effect, parameter=seed, frame=6, value=2)
    channels = case.success("animation.channels", {"document_id": document, "fx_id": effect})
    channel = next(item for item in channels["channels"] if item["channel"] == seed)
    case.assertEqual((channel["interpolations"], channel["step_bounds"]), (["constant"], [1, 1]))
    held, provenance = _render(case, document, 5)
    case.assertEqual(_seed_row(provenance, effect)["seeds"], {seed: [[0, 1], [6, 2]]}, kind)
    keyed, _provenance = _render(case, document, 6)
    case.assertEqual(held, first, kind)
    case.assertEqual(keyed, second, kind)
    linear = [{"frame": 0, "value": 1, "interpolation": "linear"}]
    request = {"fx_id": effect, "channel": seed, "unit": channel["unit"], "keys": linear}
    _reject_unchanged(case, document, "animation.set_keys", request, "UNSUPPORTED_PARAMETER")
    copy = case.mutate("fx.duplicate", document, fx_id=effect, name="Seed copy")["fx_id"]
    case.mutate("fx.parameter.set_key", document, fx_id=copy, parameter=seed, frame=0, value=9)
    case.assertEqual(_parameters(case, document, effect)[seed]["value"], 1)
    _close_worker(case)


@acceptance_case
def procedural_directional_blur_seed_is_recorded_and_replayed(case: NativeAcceptance) -> None:
    """Cel directional blur's noise seed: equal when equal, different otherwise, constant keys."""
    _seeded_blur(case, "STD_celDirectionalBlurFx")


@acceptance_case
def procedural_radial_blur_seed_is_recorded_and_replayed(case: NativeAcceptance) -> None:
    """Cel radial blur's seed: equal when equal, different otherwise, constant keys."""
    _seeded_blur(case, "STD_celRadialBlurFx")


@acceptance_case
def procedural_float_behaviour_matches_conversion_rows(case: NativeAcceptance) -> None:
    """A float-pipeline preflight names exactly the types whose native effect has no float."""
    document, artwork = _artwork_fixture(case)
    created = {kind: _wired_effect(case, document, kind, artwork) for kind in PROCEDURAL_TYPES}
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


def _subject_inputs(case: NativeAcceptance) -> dict[str, Any]:
    """A disk on transparency as the subject, so the backdrop or haze shows around it."""
    document, _artwork = _artwork_fixture(case)
    return {"document_id": document, "source_fx_id": _disk(case, document)}


@acceptance_case
def recipe_fractal_cloud_sky_runs_literally(case: NativeAcceptance) -> None:
    """Run the fractal cloud sky recipe as listed and qualify its checks."""
    run_recipe_literally(case, "fractal-cloud-sky", _subject_inputs)


@acceptance_case
def recipe_heat_haze_runs_literally(case: NativeAcceptance) -> None:
    """Run the heat haze recipe as listed and qualify its checks."""
    run_recipe_literally(case, "heat-haze", _subject_inputs)


@acceptance_case
def recipe_kaleidoscope_background_runs_literally(case: NativeAcceptance) -> None:
    """Run the kaleidoscope background recipe as listed and qualify its checks."""
    run_recipe_literally(case, "kaleidoscope-background", _subject_inputs)


@acceptance_case
def recipe_spin_gradient_backdrop_runs_literally(case: NativeAcceptance) -> None:
    """Run the spin gradient backdrop recipe as listed and qualify its checks."""
    run_recipe_literally(case, "spin-gradient-backdrop", _subject_inputs)
