"""Qualify the cel, comic and print finishing family (w8-fx-families S2).

Fourteen effect types: their bounds and refusals, presets through a copy and a reopen, the
replay class and seeds recorded in fx.catalog and in every render's fx_provenance, constant-only
seed keys, copy independence and the float behaviour each type states.
"""

from __future__ import annotations

import struct
import zlib
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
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
from mcp_png import SIGNATURE
from mcp_recipe_cases import run_recipe_literally

if TYPE_CHECKING:
    from pathlib import Path

    from mcp_acceptance import NativeAcceptance

CEL_TYPES = (
    "STD_celColorKeepFx",
    "STD_celSmootherFx",
    "STD_celSmoother2Fx",
    "STD_watercolourFx",
    "STD_celBoilFx",
    "STD_celEdgeLinesFx",
    "STD_printProcessFx",
    "STD_celColorExpandFx",
    "STD_celColorKeyFx",
    "STD_celBoundaryBlurFx",
    "STD_flowDisplaceFx",
    "STD_dotScreenFx",
    "STD_motionLinesFx",
    "STD_burstLinesFx",
)
SEEDED = {
    "STD_watercolourFx",
    "STD_celBoilFx",
    "STD_printProcessFx",
    "STD_flowDisplaceFx",
    "STD_dotScreenFx",
    "STD_motionLinesFx",
    "STD_burstLinesFx",
}
# Generators convert to 16 bits at their column wrapper in a float pipeline (until N-W8-1).
WRAPPER = {"STD_motionLinesFx", "STD_burstLinesFx"}
# Admitted ranges narrower than the native ones (fx-finishing S2); points are bounded per axis.
BOUNDS: dict[str, dict[str, tuple[float, float]]] = {
    "STD_celBoilFx": {"amplitude": (0, 32)},
    "STD_celEdgeLinesFx": {"gap": (0, 16), "weight001": (0, 64)},
    "STD_printProcessFx": {"offsetCyanX": (-64, 64)},
    "STD_celColorExpandFx": {"radius": (0, 64)},
    "STD_celColorKeyFx": {"thin": (-64, 64), "blur": (0, 64)},
    "STD_celBoundaryBlurFx": {"amount": (1, 64), "repeats": (0, 4)},
    "STD_flowDisplaceFx": {"strength": (-128, 128), "noiseAmplitude": (0, 64)},
    "STD_dotScreenFx": {"spacing": (2, 64), "softness": (0, 10), "rampStart1": (-1e5, 1e5)},
    "STD_motionLinesFx": {"width": (64, 1e5), "lines": (0, 500), "thickness": (0, 200)},
    "STD_burstLinesFx": {"lines": (0, 500), "center": (-1e5, 1e5)},
}
HALF_EXR = "rgba-half-exr"
INTERMEDIATE = "fx_integer_intermediate"


def _parameters(case: NativeAcceptance, document: str, effect: str) -> dict[str, Any]:
    params = {"document_id": document, "fx_id": effect, "frame": 0}
    return {item["name"]: item for item in case.success("fx.parameter.get", params)["parameters"]}


def _value(schema: dict[str, Any], number: float) -> Any:
    return [number, number] if schema["type"] == "array" else number


def _check_bounds(case: NativeAcceptance, document: str, effect: str, kind: str) -> None:
    """Advertised bounds, both endpoints accepted, just outside refused with nothing changed."""
    for name, (low, high) in BOUNDS.get(kind, {}).items():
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


def _catalog(case: NativeAcceptance) -> dict[str, dict[str, Any]]:
    effects = case.success("fx.catalog", {"types": list(CEL_TYPES)})["effects"]
    return {entry["type"]: entry for entry in effects}


@acceptance_case
def cel_comic_catalog_bounds_and_refusals(case: NativeAcceptance) -> None:
    """Each type is listed with its replay class and seeds, and its bounds hold before mutation."""
    catalog = _catalog(case)
    case.assertEqual(set(catalog), set(CEL_TYPES))
    for kind, entry in catalog.items():
        seeded = kind in SEEDED
        case.assertEqual(entry["replay_class"], "seeded_stateless" if seeded else "stateless")
        case.assertEqual(entry["seed_parameters"], ["seed"] if seeded else [], kind)
        case.assertTrue(all(parameter["supported"] for parameter in entry["parameters"]), kind)
    document, artwork = _artwork_fixture(case)
    for kind in BOUNDS:
        _check_bounds(case, document, _wired_effect(case, document, kind, artwork), kind)
    blur = _wired_effect(case, document, "STD_celBoundaryBlurFx", artwork)
    case.mutate("fx.parameter.set", document, fx_id=blur, parameter="amount", value=64)
    params = {"fx_id": blur, "parameter": "repeats", "value": 3}
    _reject_unchanged(case, document, "fx.parameter.set", params, "PARAMETER_CONSTRAINT")
    case.mutate("fx.parameter.set", document, fx_id=blur, parameter="repeats", value=2)
    _close_worker(case)


@acceptance_case
def cel_comic_presets_copy_and_reopen_first_half(case: NativeAcceptance) -> None:
    """Presets of six cel types replay on a copy and after a reopen with equal pixels."""
    presets_cover_native_types(case, CEL_TYPES[:1] + CEL_TYPES[2:7])


def _disk(case: NativeAcceptance, document: str) -> str:
    """A disk on transparency: color expansion fills transparent pixels, which artwork lacks."""
    disk = case.mutate("fx.create", document, type="STD_radialGradientFx", frame_count=13)
    values = {
        "period": 3,
        "innerperiod": 3,
        "color1": [240, 200, 120, 255],
        "color2": [0, 0, 0, 0],
    }
    for name, value in values.items():
        case.mutate("fx.parameter.set", document, fx_id=disk["fx_id"], parameter=name, value=value)
    return disk["fx_id"]


@acceptance_case
def cel_comic_presets_copy_and_reopen_second_half(case: NativeAcceptance) -> None:
    """Presets of six more types (two generators) replay on a copy and after a reopen."""
    presets_cover_native_types(case, CEL_TYPES[8:])


@acceptance_case
def cel_color_expand_preset_copy_and_reopen(case: NativeAcceptance) -> None:
    """Cel color expand's preset replays over a disk: the artwork has no transparency to fill."""
    presets_cover_native_types(case, ("STD_celColorExpandFx",), _disk)


def _write_staircase(path: Path, size: int = 32) -> None:
    """Two opaque colors 16 code values apart, split along the diagonal in one-pixel steps.

    The preset's range (24) groups them as one color, the default (6) keeps them apart.
    """
    rows = bytearray()
    for y in range(size):
        rows.append(0)
        for x in range(size):
            rows.extend((200, 80, 60, 255) if x > y else (184, 80, 60, 255))

    def chunk(kind: bytes, data: bytes) -> bytes:
        checksum = zlib.crc32(kind + data)
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", checksum)

    header = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    path.write_bytes(
        SIGNATURE
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", zlib.compress(bytes(rows)))
        + chunk(b"IEND", b"")
    )


def _staircase(case: NativeAcceptance, document: str) -> str:
    """A 32 x 32 raster with a stair-stepped diagonal edge, exposed in a column of its own."""
    path = case.inputs / "staircase.png"
    _write_staircase(path)
    level = case.mutate("level.import", document, path=str(path), name="Staircase", dpi=128)
    column = case.mutate("column.create", document, name="Staircase")
    case.mutate(
        "column.expose",
        document,
        column_id=column["column_id"],
        level_id=level["level_id"],
        drawing_id={"number": 1, "suffix": ""},
        start_frame=0,
        length=13,
    )
    return next(
        node["fx_id"]
        for node in _graph(case, document)["effects"]
        if node.get("column_id") == column["column_id"]
    )


@acceptance_case
def cel_smoother_preset_copy_and_reopen(case: NativeAcceptance) -> None:
    """Cel smoother's preset replays over a stair-stepped edge: straight edges have no steps."""
    presets_cover_native_types(case, ("STD_celSmootherFx",), _staircase)


def _render(case: NativeAcceptance, document: str, frame: int) -> tuple[list[Any], list[Any]]:
    """The pixels of a preview render and the fx_provenance its job recorded."""
    job = case.mutate("render.preview", document, frame=frame, width=32, height=32)
    status = case.wait_job(job["job_id"])
    case.assertEqual(status["status"], "completed", status)
    return _pixels(case, document, frame), status["fx_provenance"]


def _seed_row(provenance: list[dict[str, Any]], effect: str) -> dict[str, Any]:
    return next(row for row in provenance if row["fx_id"] == effect)


@acceptance_case
def seeds_are_recorded_and_replayed(case: NativeAcceptance) -> None:
    """Provenance seeds come from the table: same seed equal, different seed different (FXR-09 #3).

    A keyed seed takes constant keys only, so the render changes exactly at the key, and a
    copy of the effect keeps its own seed.
    """
    document, artwork = _artwork_fixture(case)
    effect = _wired_effect(case, document, "STD_dotScreenFx", artwork)
    # The seed draws the dots' random jitter and size: both on, else the seed draws nothing.
    for name, value in (("spacing", 4), ("jitter", 1), ("sizeRandom", 1)):
        case.mutate("fx.parameter.set", document, fx_id=effect, parameter=name, value=value)
    _output(case, document, effect)
    first, provenance = _render(case, document, 0)
    row = _seed_row(provenance, effect)
    case.assertEqual((row["replay_class"], row["seeds"]), ("seeded_stateless", {"seed": 1}))
    case.assertEqual(_render(case, document, 0)[0], first)
    case.mutate("fx.parameter.set", document, fx_id=effect, parameter="seed", value=2)
    second, provenance = _render(case, document, 0)
    case.assertNotEqual(second, first)
    case.assertEqual(_seed_row(provenance, effect)["seeds"], {"seed": 2})
    case.mutate("fx.parameter.set", document, fx_id=effect, parameter="seed", value=1)
    case.mutate("fx.parameter.set_key", document, fx_id=effect, parameter="seed", frame=0, value=1)
    case.mutate("fx.parameter.set_key", document, fx_id=effect, parameter="seed", frame=6, value=2)
    channels = case.success("animation.channels", {"document_id": document, "fx_id": effect})
    seed = next(item for item in channels["channels"] if item["channel"] == "seed")
    case.assertEqual((seed["interpolations"], seed["step_bounds"]), (["constant"], [1, 1]))
    held, provenance = _render(case, document, 5)
    case.assertEqual(_seed_row(provenance, effect)["seeds"], {"seed": [[0, 1], [6, 2]]})
    keyed, _provenance = _render(case, document, 6)
    case.assertEqual(held, _render(case, document, 0)[0])
    case.assertEqual(keyed, second)
    linear = [{"frame": 0, "value": 1, "interpolation": "linear"}]
    request = {"fx_id": effect, "channel": "seed", "unit": seed["unit"], "keys": linear}
    _reject_unchanged(case, document, "animation.set_keys", request, "UNSUPPORTED_PARAMETER")
    copy = case.mutate("fx.duplicate", document, fx_id=effect, name="Seed copy")["fx_id"]
    case.mutate("fx.parameter.set_key", document, fx_id=copy, parameter="seed", frame=0, value=9)
    original = _parameters(case, document, effect)["seed"]
    case.assertEqual(original["value"], 1)
    _close_worker(case)


@acceptance_case
def cel_comic_float_behaviour_matches_conversion_rows(case: NativeAcceptance) -> None:
    """A float-pipeline preflight names exactly the generators as integer intermediates."""
    document, artwork = _artwork_fixture(case)
    created = {kind: _wired_effect(case, document, kind, artwork) for kind in CEL_TYPES}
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
    expected = {created[kind] for kind in WRAPPER}
    case.assertEqual(named & set(created.values()), expected, rows)
    _close_worker(case)


def _source_inputs(case: NativeAcceptance) -> dict[str, Any]:
    document, artwork = _artwork_fixture(case)
    return {"document_id": document, "source_fx_id": artwork}


@acceptance_case
def recipe_cel_edge_boil_runs_literally(case: NativeAcceptance) -> None:
    """Run the cel edge boil recipe as listed and qualify its checks."""
    run_recipe_literally(case, "cel-edge-boil", _source_inputs)


@acceptance_case
def recipe_comic_speed_lines_runs_literally(case: NativeAcceptance) -> None:
    """Run the comic speed lines recipe as listed and qualify its checks."""
    run_recipe_literally(case, "comic-speed-lines", _source_inputs)


@acceptance_case
def recipe_halftone_print_runs_literally(case: NativeAcceptance) -> None:
    """Run the halftone print recipe as listed and qualify its checks."""
    run_recipe_literally(case, "halftone-print", _source_inputs)


@acceptance_case
def recipe_watercolour_wash_runs_literally(case: NativeAcceptance) -> None:
    """Run the watercolour wash recipe as listed and qualify its checks."""
    run_recipe_literally(case, "watercolour-wash", _source_inputs)
