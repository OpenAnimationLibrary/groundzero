"""Acceptance cases for render output fidelity: deep profiles, pipelines, conversions, omissions.

Each EXR artifact is decoded by `mcp_exr.py`, a standard-library reader that shares no code with
OpenEXR, and the worker's frames are compared with what the native batch renderer `tcomposer`
writes for the same configured scene. Comparisons are exact: the profiles are lossless and both
renderers run the same native pipeline, so no tolerance is stated for any channel, alpha
included.
"""

from __future__ import annotations

import base64
import hashlib
import shutil
import struct
from fractions import Fraction
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_exr import ExrImage, decode_exr_file
from mcp_native_oracle import OracleError, compare_files, find_tcomposer, render_with_tcomposer
from mcp_png import decode_png, decode_png16
from mcp_scene_access_cases import portable_scene_text
from mcp_tiff import decode_tiff16
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

RED_HALF = (255, 0, 0, 128)
# Half transparent and dark. The card premultiplies in 8 bits, to 5, 10 and 15 of the alpha 128,
# and the 16-bit file stores each as that value times 65535 over 128: 2559.96, 5119.92, 7679.88.
# Rounded they are 2560, 5120 and 7680; truncating the division stores each one step low.
DARK_HALF = (10, 20, 30, 128)
DARK_HALF_PNG16 = (2560, 5120, 7680, 32896)
OPAQUE = (200, 100, 50, 255)
SIZE = {"width": 24, "height": 16}
# A camera of 128 by 96 pixels at 128 pixels to the inch, rendered at its own size.
CAMERA = {"width_px": 128, "height_px": 96, "width_in": 1.0, "height_in": 0.75}
FRAME16 = {"width": 128, "height": 96}
COLOR_SPACE = {
    "transfer": "power",
    "gamma": 2.2,
    "referred": "display",
    "display_lut": "never_applied",
    "primaries": "unspecified",
    "tagged": False,
    "range": "full",
}
INTERMEDIATE = "fx_integer_intermediate"


def _half(value: float) -> float:
    return struct.unpack("<e", struct.pack("<e", value))[0]


def _single(value: float) -> float:
    return struct.unpack("<f", struct.pack("<f", value))[0]


def _card(
    case: NativeAcceptance, name: str, color: tuple[int, int, int, int] = RED_HALF
) -> tuple[str, str]:
    document = case.create(name)
    effect = case.mutate("fx.create", document, type="colorCardFx", frame_count=2)
    case.mutate(
        "fx.parameter.set",
        document,
        fx_id=effect["fx_id"],
        parameter="color",
        value=list(color),
    )
    case.mutate("fx.terminal.set", document, fx_id=effect["fx_id"], enabled=True)
    return document, effect["fx_id"]


def _completed(case: NativeAcceptance, job: dict[str, Any]) -> list[dict[str, Any]]:
    status = case.wait_job(job["job_id"])
    case.assertEqual(status["status"], "completed", status)
    return case.success("job.result", {"job_id": job["job_id"]})["artifacts"]


def _kinds(conversions: list[dict[str, Any]], avoidable: bool) -> list[str]:
    wanted = "avoidable" if avoidable else "inherent"
    return [row["kind"] for row in conversions if row["class"] == wanted]


def _exr(case: NativeAcceptance, artifact: dict[str, Any]) -> ExrImage:
    path = case.workspace / artifact["workspace_relative_path"]
    data = path.read_bytes()
    case.assertEqual(len(data), artifact["size_bytes"])
    case.assertEqual(hashlib.sha256(data).hexdigest(), artifact["sha256"])
    image = decode_exr_file(path)
    case.assertEqual((image.width, image.height), (artifact["width"], artifact["height"]))
    case.assertEqual([channel.name for channel in image.channels], ["A", "B", "G", "R"])
    case.assertEqual({channel.sample for channel in image.channels}, {artifact["sample"]})
    case.assertEqual(image.compression, "zip")
    return image


def _check_red(case: NativeAcceptance, image: ExrImage, rounded: Any) -> None:
    """Premultiplied linear red: straight red 1.0 stays 1.0, so R equals A."""
    alpha = rounded(128 / 255)
    expected = (rounded(alpha), 0.0, 0.0, alpha)
    values = {image.pixel(x, y) for y in range(image.height) for x in range(image.width)}
    case.assertEqual(values, {expected})


def _integer_effect(case: NativeAcceptance, document: str, card: str) -> str:
    """An identity HSV scale over the card: an effect that computes in 16 bits, not float.

    A generator column computes in float when its effect does (N-W8-1), so the card alone makes
    no integer intermediate.
    """
    hsv = case.mutate("fx.create", document, type="STD_hsvScaleFx")["fx_id"]
    case.mutate("fx.connect", document, fx_id=hsv, port="Source", source_fx_id=card)
    case.mutate("fx.terminal.set", document, fx_id=card, enabled=False)
    case.mutate("fx.terminal.set", document, fx_id=hsv, enabled=True)
    return hsv


@acceptance_case
def exr_profiles_decode_and_report_conversions(case: NativeAcceptance) -> None:
    """Render half and float EXR: avoidable conversions refused, then accepted and recorded."""
    document, card = _card(case, "EXR card")
    effect = _integer_effect(case, document, card)
    sequence = {"start_frame": 0, "end_frame": 1, **SIZE}
    report = case.success(
        "render.preflight",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "kind": "sequence",
            "profile": "rgba-half-exr",
            **sequence,
        },
    )
    case.assertEqual((report["ready"], report["first_failure"]), (False, "conversions"))
    effective = report["effective"]
    case.assertEqual(_kinds(effective["conversions"], False), ["half_float_range"])
    intermediate = [row for row in effective["conversions"] if row["kind"] == INTERMEDIATE]
    case.assertEqual([row["fx_id"] for row in intermediate], [effect])
    case.assertEqual(effective["color"]["pipeline"]["bpp"], 128)
    case.assertEqual(effective["color"]["output"]["transfer"], "linear")
    case.assertEqual(effective["alpha"], "premultiplied")
    error = case.failure(
        "render.submit", case.write_params(document, {"profile": "rgba-half-exr", **sequence})
    )
    case.assertEqual(error["code"], "unaccepted_conversion", error)
    case.assertEqual(error["details"]["conversions"], [INTERMEDIATE])
    case.assertFalse((case.workspace / "renders").exists())
    for profile, sample, rounded in (
        ("rgba-half-exr", "half", _half),
        ("rgba-float-exr", "float", _single),
    ):
        job = case.mutate(
            "render.submit",
            document,
            profile=profile,
            accept_conversions=[INTERMEDIATE],
            **sequence,
        )
        accepted = [row for row in job["effective"]["conversions"] if row["kind"] == INTERMEDIATE]
        case.assertEqual([row["accepted"] for row in accepted], [True])
        artifacts = _completed(case, job)
        case.assertEqual([row["kind"] for row in artifacts], ["exr", "exr"])
        case.assertEqual({row["sample"] for row in artifacts}, {sample})
        for artifact in artifacts:
            _check_red(case, _exr(case, artifact), rounded)
        refused = case.failure("artifact.read", {"artifact_id": artifacts[0]["artifact_id"]})
        case.assertEqual(refused["code"], "unsupported_artifact_kind")
        case.assertEqual(refused["details"]["hint"], "job.result")


@acceptance_case
def scene_pipeline_conversions_and_omissions(case: NativeAcceptance) -> None:
    """Stored output settings are listed; under the scene pipeline each one must be accepted."""
    document, _effect = _card(case, "Scene pipeline")
    case.mutate(
        "scene.output.set", document, apply_to=["output"], settings={"bpp": 64, "shrink": 2}
    )
    sequence = {"start_frame": 0, "end_frame": 0, **SIZE}
    default = case.mutate("render.submit", document, **sequence)
    effective = default["effective"]
    case.assertEqual(effective["omissions"], [{"setting": "shrink", "scene": 2}])
    case.assertEqual(_kinds(effective["conversions"], True), [])
    case.assertEqual(effective["color"]["scene_settings"]["bpp"], 64)
    case.assertEqual(effective["color"]["pipeline"]["bpp"], 32)
    baseline = _completed(case, default)[0]
    params = case.write_params(document, {"pipeline": "scene", **sequence})
    error = case.failure("render.submit", params)
    case.assertEqual(error["code"], "unaccepted_conversion", error)
    case.assertEqual(
        error["details"]["conversions"], ["quantize_to_8bit", "output_setting_ignored"]
    )
    accepted = ["quantize_to_8bit", "output_setting_ignored"]
    job = case.mutate(
        "render.submit", document, pipeline="scene", accept_conversions=accepted, **sequence
    )
    case.assertEqual(job["effective"]["color"]["pipeline"]["channel_bits"], 16)
    ignored = [
        row["setting"]
        for row in job["effective"]["conversions"]
        if row["kind"] == "output_setting_ignored"
    ]
    case.assertEqual(ignored, ["shrink"])
    deep = _completed(case, job)[0]
    first = case.success("artifact.read", {"artifact_id": baseline["artifact_id"]})
    second = case.success("artifact.read", {"artifact_id": deep["artifact_id"]})
    pixels = [
        decode_png(base64.b64decode(result["image"]["data"]))[2] for result in (first, second)
    ]
    case.assertEqual(pixels[0], pixels[1], "a 16-bit pipeline changed an 8-bit card's pixels")


def _oracle_worker(case: NativeAcceptance) -> None:
    case.worker.close()
    case.workspace = case.directory / "oracle-workspace"
    case.workspace.mkdir()
    case.worker = Worker(
        case.executable,
        case.workspace,
        case.inputs,
        case.directory / "oracle.stderr.log",
        test_arguments=("--test-render-fault", "keep-oracle-scene"),
    )
    case.addCleanup(case.worker.close)
    case.revisions.clear()


PROJECT = (
    "<project>\n  <version>\n    70 1 \n  </version>\n  <folders>\n"
    + "".join(
        f'    <folder name="{name}" path="{name}"/>\n'
        for name in ("inputs", "drawings", "scenes", "extras", "outputs")
    )
    + "  </folders>\n</project>\n"
)


def _as_project(snapshot: Path, destination: Path) -> Path:
    """The worker's configured scene as a project the batch renderer can open."""
    destination.mkdir(parents=True)
    (destination / "scenes").mkdir()
    if (snapshot / "assets").is_dir():
        shutil.copytree(snapshot / "assets", destination / "drawings")
    (destination / "oracle_otprj.xml").write_text(PROJECT, encoding="utf-8")
    (destination / "scenes" / "scenes.xml").write_text(
        '<parentProject type="projectFolder">\n  ".."\n</parentProject>\n', encoding="utf-8"
    )
    text = portable_scene_text((snapshot / "oracle.tnz").read_text(encoding="utf-8"))
    scene = destination / "scenes" / "oracle.tnz"
    scene.write_text(text.replace("$scenefolder/assets/", "+drawings/"), encoding="utf-8")
    return scene


def _native_frames(
    case: NativeAcceptance, tcomposer: Path, job: dict[str, Any], name: str, extension: str
) -> list[Path]:
    snapshot = case.workspace / "renders" / job["job_id"] / "snapshot"
    scene = _as_project(snapshot, case.directory / "batch" / name)
    output = case.directory / "batch" / f"{name}-frames"
    output.mkdir()
    try:
        return render_with_tcomposer(
            tcomposer,
            scene,
            output,
            range(job["start_frame"], job["end_frame"] + 1),
            stuff=case.directory / "batch" / "stuff",
            extension=extension,
        )
    except OracleError as error:
        case.fail(str(error))
        raise


@acceptance_case(
    worker_only="needs --test-render-fault keep-oracle-scene, which the adapter never passes"
)
def deep_profiles_match_the_native_batch_renderer(case: NativeAcceptance) -> None:
    """Worker EXR and PNG frames equal tcomposer's for the same configured scene, exactly."""
    tcomposer = find_tcomposer(case.native_executable.parent)
    if tcomposer is None:
        case.skipTest("no tcomposer next to the application: build the tcomposer target")
        return
    _oracle_worker(case)
    document, _effect = _card(case, "Oracle card")
    sequence = {"start_frame": 0, "end_frame": 1, **SIZE}
    for profile, extension in (
        ("rgba-half-exr", "exr"),
        ("rgba-float-exr", "exr"),
        ("rgba8-png", "png"),
    ):
        with case.subTest(profile=profile):
            accept = [INTERMEDIATE] if extension == "exr" else []
            extra: dict[str, Any] = {"accept_conversions": accept} if accept else {}
            job = case.mutate("render.submit", document, profile=profile, **sequence, **extra)
            artifacts = _completed(case, job)
            native = _native_frames(case, tcomposer, job, profile, extension)
            case.assertEqual(len(native), len(artifacts))
            frames = case.workspace / "renders" / job["job_id"] / "frames"
            for artifact, expected in zip(artifacts, native, strict=True):
                if extension == "png":
                    difference = compare_files(expected, frames / expected.name)
                    case.assertTrue(difference.equal, difference.problems)
                    continue
                theirs = decode_exr_file(expected)
                mine = _exr(case, artifact)
                case.assertEqual(mine.samples, theirs.samples, profile)


def _stage(case: NativeAcceptance, name: str) -> str:
    return case.mutate("scene.create", None, name=name, **CAMERA)["document_id"]


def _flat(case: NativeAcceptance, color: tuple[int, int, int, int]) -> str:
    document = _stage(case, "Flat card")
    effect = case.mutate("fx.create", document, type="colorCardFx", frame_count=1)["fx_id"]
    case.mutate("fx.parameter.set", document, fx_id=effect, parameter="color", value=list(color))
    case.mutate("fx.terminal.set", document, fx_id=effect, enabled=True)
    return document


def _gradient(case: NativeAcceptance) -> str:
    """A radial gradient between two opaque colours over the whole frame (16-bit arithmetic)."""
    document = _stage(case, "Gradient")
    effect = case.mutate("fx.create", document, type="STD_radialGradientFx", frame_count=1)["fx_id"]
    values = {
        "period": 40,
        "innerperiod": 0,
        "color1": [240, 200, 120, 255],
        "color2": [8, 24, 200, 255],
    }
    for name, value in values.items():
        case.mutate("fx.parameter.set", document, fx_id=effect, parameter=name, value=value)
    case.mutate("fx.terminal.set", document, fx_id=effect, enabled=True)
    return document


def _frame(
    case: NativeAcceptance,
    document: str,
    profile: str,
    size: dict[str, int] | None = None,
    **extra: Any,
) -> dict[str, Any]:
    """Render frame 0 in `profile` and return its artifact."""
    job = case.mutate(
        "render.submit",
        document,
        profile=profile,
        start_frame=0,
        end_frame=0,
        **(size or FRAME16),
        **extra,
    )
    return _completed(case, job)[0]


def _file(case: NativeAcceptance, artifact: dict[str, Any]) -> bytes:
    data = (case.workspace / artifact["workspace_relative_path"]).read_bytes()
    case.assertEqual(len(data), artifact["size_bytes"])
    case.assertEqual(hashlib.sha256(data).hexdigest(), artifact["sha256"])
    return data


Decoded = tuple[int, int, list[tuple[int, int, int, int]]]


def _png8(case: NativeAcceptance, artifact: dict[str, Any]) -> Decoded:
    result = case.success("artifact.read", {"artifact_id": artifact["artifact_id"]})
    return decode_png(base64.b64decode(result["image"]["data"]))


def _png16(case: NativeAcceptance, artifact: dict[str, Any]) -> Decoded:
    return decode_png16(_file(case, artifact))


def _tiff16(case: NativeAcceptance, artifact: dict[str, Any]) -> Decoded:
    image = decode_tiff16(_file(case, artifact))
    case.assertEqual(image.extra_samples, [1], "the TIFF does not declare associated alpha")
    return image.width, image.height, image.pixels


def _rate(fidelity: dict[str, Any]) -> Fraction:
    rate = fidelity["frame_rate"]
    return Fraction(rate["numerator"], rate["denominator"])


@acceptance_case
def sixteen_bit_output_decodes_to_the_bit(case: NativeAcceptance) -> None:
    """16-bit PNG and TIFF frames decode, with an independent reader, to the card's colour
    widened to 16 bits exactly and to the same gradient values from both files, with more than
    256 levels; 8-bit output is unchanged."""
    card = _flat(case, OPAQUE)
    widened = tuple(channel * 257 for channel in OPAQUE)
    eight = _frame(case, card, "rgba8-png")
    case.assertEqual(set(_png8(case, eight)[2]), {OPAQUE}, "8-bit output changed")
    case.assertEqual((eight["fidelity"]["bit_depth"], eight["fidelity"]["sample"]), (8, "uint8"))
    decoders = (("rgba16-png", "png16", _png16), ("rgba16-tiff", "tiff16", _tiff16))
    for profile, kind, decode in decoders:
        with case.subTest(profile=profile):
            artifact = _frame(case, card, profile)
            case.assertEqual(
                (artifact["kind"], artifact["sample"], artifact["transfer"]),
                (kind, "uint16", "power"),
            )
            width, height, pixels = decode(case, artifact)
            case.assertEqual((width, height), (128, 96))
            case.assertEqual(set(pixels), {widened}, "the card is not its colour times 257")
            case.assertEqual(artifact["fidelity"]["bit_depth"], 16)
            refused = case.failure("artifact.read", {"artifact_id": artifact["artifact_id"]})
            case.assertEqual(refused["code"], "unsupported_artifact_kind")
    gradient = _gradient(case)
    decoded = {}
    for profile, _kind, decode in decoders:
        decoded[profile] = decode(case, _frame(case, gradient, profile))[2]
    case.assertEqual(decoded["rgba16-png"], decoded["rgba16-tiff"], "the 16-bit files disagree")
    levels = {pixel[0] for pixel in decoded["rgba16-png"]}
    case.assertGreater(len(levels), 256, "no more than 8 bits of red were written")
    narrow = _png8(case, _frame(case, gradient, "rgba8-png"))[2]
    for wide, small in zip(decoded["rgba16-png"], narrow, strict=True):
        for sixteen, eight_bit in zip(wide[:3], small[:3], strict=True):
            case.assertLessEqual(abs(round(sixteen / 257) - eight_bit), 1, (wide, small))


@acceptance_case
def alpha_convention_is_declared_and_met_by_each_format(case: NativeAcceptance) -> None:
    """A half-transparent red pixel comes back straight from a PNG, premultiplied from a TIFF
    and an EXR, and the artifact and its fidelity record say which. A half-transparent dark
    pixel comes back from a 16-bit PNG with each channel exactly the premultiplied channel
    divided by the alpha and rounded, never truncated."""
    document, _effect = _card(case, "Alpha card")
    small = {"width": 24, "height": 16}
    straight = {"rgba8-png": RED_HALF, "rgba16-png": (65535, 0, 0, 32896)}
    for profile, expected in straight.items():
        with case.subTest(profile=profile):
            artifact = _frame(case, document, profile, small)
            decode = _png8 if profile == "rgba8-png" else _png16
            case.assertEqual(set(decode(case, artifact)[2]), {expected})
            case.assertEqual((artifact["alpha"], artifact["fidelity"]["alpha"]), ("straight",) * 2)
    dark, _dark_effect = _card(case, "Alpha dark card", DARK_HALF)
    stored = _png16(case, _frame(case, dark, "rgba16-png", small))
    case.assertEqual(set(stored[2]), {DARK_HALF_PNG16}, "a 16-bit PNG stored a channel low")
    tiff = _frame(case, document, "rgba16-tiff", small)
    case.assertEqual(set(_tiff16(case, tiff)[2]), {(32896, 0, 0, 32896)})
    case.assertEqual((tiff["alpha"], tiff["fidelity"]["alpha"]), ("premultiplied",) * 2)
    for profile, rounded, depth in (
        ("rgba-half-exr", _half, 16),
        ("rgba-float-exr", _single, 32),
    ):
        with case.subTest(profile=profile):
            artifact = _frame(case, document, profile, small)
            _check_red(case, _exr(case, artifact), rounded)
            fidelity = artifact["fidelity"]
            case.assertEqual((artifact["alpha"], fidelity["alpha"]), ("premultiplied",) * 2)
            case.assertEqual((fidelity["bit_depth"], fidelity["format"]), (depth, "exr"))
            case.assertEqual(fidelity["color_space"]["transfer"], "linear")


@acceptance_case
def sixteen_bit_profiles_state_their_conversions(case: NativeAcceptance) -> None:
    """The 16-bit profiles are listed with their sample and alpha; a float scene pipeline into
    one must accept quantizing and clipping, an 8-bit one widening, and each acceptance is
    recorded in the artifact's fidelity; a 16-bit profile no format carries is refused."""
    table = {
        row["profile"]: row for row in case.success("render.capabilities", {})["profile_table"]
    }
    for name, alpha in (("rgba16-png", "straight"), ("rgba16-tiff", "premultiplied")):
        row = table[name]
        case.assertEqual(
            (row["sample"], row["alpha"], row["pipeline_bpp"], row["transfer"]),
            ("uint16", alpha, 64, "power"),
        )
    document, _effect = _card(case, "Sixteen bit conversions")
    sequence = {"start_frame": 0, "end_frame": 0, **SIZE}
    cases = (
        (128, "rgba16-png", ["quantize_to_16bit", "clip_hdr"], ["depremultiply_rounding"]),
        (32, "rgba16-tiff", ["widen_8bit_pipeline"], []),
    )
    for bpp, profile, avoidable, inherent in cases:
        with case.subTest(profile=profile, bpp=bpp):
            case.mutate("scene.output.set", document, apply_to=["output"], settings={"bpp": bpp})
            params = case.write_params(
                document, {"profile": profile, "pipeline": "scene", **sequence}
            )
            error = case.failure("render.submit", params)
            case.assertEqual(error["code"], "unaccepted_conversion", error)
            case.assertEqual(error["details"]["conversions"], avoidable)
            job = case.mutate(
                "render.submit",
                document,
                profile=profile,
                pipeline="scene",
                accept_conversions=avoidable,
                **sequence,
            )
            artifact = _completed(case, job)[0]
            case.assertEqual(artifact["fidelity"]["conversions"], [*inherent, *avoidable])
    case.mutate("scene.output.set", document, apply_to=["output"], settings={"bpp": 64})
    native = _frame(case, document, "rgba16-png", SIZE, pipeline="scene")
    case.assertEqual(native["fidelity"]["conversions"], ["depremultiply_rounding"])
    refused = case.write_params(document, {"profile": "rgba16-mp4", **sequence})
    case.schema_failure("render.submit", refused)


@acceptance_case
def fidelity_record_states_what_each_export_keeps(case: NativeAcceptance) -> None:
    """Every PNG frame of a sequence and an EXR frame carry the fidelity record: format, depth,
    colour space, alpha, the frame rate as a fraction, the frame count and what was converted."""
    document, _effect = _card(case, "Fidelity card")
    job = case.mutate(
        "render.submit", document, profile="rgba8-png", start_frame=0, end_frame=1, **SIZE
    )
    for artifact in _completed(case, job):
        case.assertEqual(
            artifact["fidelity"],
            {
                "format": "png",
                "profile": "rgba8-png",
                "sample": "uint8",
                "bit_depth": 8,
                "color_space": COLOR_SPACE,
                "alpha": "straight",
                "frame_rate": {"numerator": 24, "denominator": 1},
                "frame_count": 2,
                "audio": None,
                "conversions": ["depremultiply_rounding"],
                "omissions": [],
            },
        )
    case.mutate("scene.settings", document, frame_rate=23.976)
    exr = _frame(case, document, "rgba-half-exr", SIZE)["fidelity"]
    case.assertEqual(_rate(exr), Fraction(2997, 125))
    case.assertEqual(exr["conversions"], ["half_float_range"])
    linear = {**COLOR_SPACE, "transfer": "linear", "referred": "linear_light"}
    case.assertEqual(exr["color_space"], linear)
