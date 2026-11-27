"""Qualify native FX copies, bypass state, and published presets through real pixels."""

from __future__ import annotations

import base64
import hashlib
import json
import re
import struct
import zlib
from collections.abc import Callable, Mapping, Sequence
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_png import SIGNATURE, Pixel, decode_png, fixture_pixel
from mcp_resource_fixtures import RESOURCE_FIXTURES, particle_cache

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance


COLORS: dict[int, Pixel] = {
    0: (24, 72, 192, 255),
    6: (112, 56, 104, 255),
    12: (200, 40, 16, 255),
}

# A colour match profile as color.match.analyze writes it (toonzlib/colormatch.cpp serialize).
COLOR_MATCH_PROFILE = json.dumps(
    {
        "version": 1,
        "space": "srgb-oklab",
        "sourceMean": [0.6, 0.02, 0.03],
        "sourceDeviation": [0.1, 0.02, 0.02],
        "referenceMean": [0.55, 0.05, 0.06],
        "referenceDeviation": [0.12, 0.03, 0.03],
        "sourceCrop": [0, 0, 1, 1],
        "referenceCrop": [0, 0, 1, 1],
        "preserveLightness": True,
        "strength": 1,
    },
    separators=(",", ":"),
)

NATIVE_PRESETS: dict[str, dict[str, Any]] = {
    "colorCardFx": {"color": [24, 72, 192, 255]},
    "STD_iwa_LinearGradientFx": {
        "startPoint": [-4, 0],
        "endPoint": [4, 0],
        "startColor": [24, 72, 192, 255],
        "endColor": [200, 40, 16, 255],
    },
    "STD_radialGradientFx": {
        "period": 5,
        "innerperiod": 1,
        "color1": [24, 72, 192, 255],
        "color2": [200, 40, 16, 255],
    },
    "overFx": {},
    "STD_blurFx": {"value": 1},
    "STD_glowFx": {"value": 1, "brightness": 25, "fade": 100, "color": [40, 80, 160, 255]},
    "STD_brightContFx": {"brightness": 40, "contrast": 30},
    "STD_hsvScaleFx": {"hue": 90, "value_scale": 80},
    "multFx": {"value": -64},
    "screenFx": {},
    "inFx": {},
    "outFx": {},
    "invertFx": {},
    "blendFx": {},
    "STD_iwa_BloomFx": {"size": 6, "gain": 4, "decay": 2},
    "STD_lightWrapFx": {"width": 12, "softness": 2, "intensity": 2, "blend": 1},
    "STD_backlitFx": {"value": 6, "fade": 60, "color": [255, 200, 40, 255]},
    "STD_bodyHighLightFx": {"mode": 1, "point": [4, -4], "blur": 2, "transparency": 0.8},
    "STD_lightSpotFx": {"a": 6, "b": 3, "softness": 1, "color": [255, 220, 120, 255]},
    "STD_targetSpotFx": {"z": 50, "angle": 30, "color": [120, 220, 255, 255]},
    "STD_directionalBlurFx": {"intensity": 6, "angle": 45},
    "STD_localBlurFx": {"value": 6},
    "STD_posterizeFx": {"levels": 2},
    "STD_solarizeFx": {"maximum": 1.5, "peak_edge": 60},
    "STD_sharpenFx": {"intensity": 200},
    "STD_embossFx": {"intensity": 0.8, "radius": 2},
    "STD_erodeDilateFx": {"radius": -3},
    "STD_matteChokeFx": {"amount": -3, "feather": 2},
    "STD_channelMixerFx": {"red_to_green": 1, "green_to_green": 0},
    "STD_gammaFx": {"value": 2},
    "STD_iwa_AdjustExposureFx": {"scale": 1, "gammaAdjust": 1},
    # Deformers: control points moved 4 native units (0.075 inch) off their rest pose.
    "STD_envelopeDeformerFx": {
        "point1": [-196, -200],
        "point2": [4, -200],
        "point3": [204, -200],
        "point4": [204, 0],
        "point5": [204, 200],
        "point6": [4, 200],
        "point7": [-196, 200],
        "point8": [-196, 0],
    },
    "STD_envelopeDeformerPlusFx": {
        "point1": [-196, -200],
        "point2": [4, -200],
        "point3": [204, -200],
        "point4": [204, 0],
        "point5": [204, 200],
        "point6": [4, 200],
        "point7": [-196, 200],
        "point8": [-196, 0],
    },
    "STD_curveDeformerFx": {"point2": [-66.67, 4], "point3": [66.67, 4]},
    "STD_freeFormDeformerFx": {
        "point6": [-62.67, -66.67],
        "point7": [70.67, -66.67],
        "point10": [-62.67, 66.67],
        "point11": [70.67, 66.67],
    },
    "STD_boneDeformerFx": {
        "point1": [-196, 0],
        "point2": [-96, 0],
        "point3": [4, 0],
        "point4": [104, 0],
        "point5": [204, 0],
    },
    "STD_shapeAwareDeformerFx": {
        "cageOn": True,
        "cage1": [-146, -150],
        "cage2": [154, -150],
        "cage3": [154, 150],
        "cage4": [-146, 150],
    },
    "STD_deformerStackFx": {
        "a_point1": [-196, -200],
        "a_point2": [4, -200],
        "a_point3": [204, -200],
        "a_point4": [204, 0],
        "a_point5": [204, 200],
        "a_point6": [4, 200],
        "a_point7": [-196, 200],
        "a_point8": [-196, 0],
    },
    # Cel, comic and print finishing (w8-fx-families S2).
    "STD_celColorKeepFx": {"color001": [255, 0, 0, 255]},
    "STD_celSmootherFx": {"smoothRange": 24},
    "STD_celSmoother2Fx": {"smoothRange": 12, "smoothness": 40},
    "STD_watercolourFx": {"wobble": 8, "granulation": 0.6, "seed": 9},
    "STD_celBoilFx": {"amplitude": 6, "seed": 9},
    "STD_celEdgeLinesFx": {"gap": 4, "weight001": 6},
    "STD_printProcessFx": {"cellSize": 4, "seed": 9},
    "STD_celColorExpandFx": {"radius": 12},
    "STD_celColorKeyFx": {"use001": 1, "key001": [255, 0, 0, 255], "threshold001": 0.1},
    "STD_celBoundaryBlurFx": {"amount": 12},
    "STD_flowDisplaceFx": {"strength": 24, "noiseAmplitude": 8, "seed": 9},
    "STD_dotScreenFx": {"spacing": 4, "seed": 9},
    "STD_motionLinesFx": {"lines": 30, "thickness": 12, "seed": 9},
    "STD_burstLinesFx": {
        "innerRadius": 0,
        "outerRadius": 40,
        "lines": 30,
        "thickness": 12,
        "seed": 9,
    },
    # Gradients, levels and palette-aware effects (w8-fx-families S4a).
    "STD_diamondGradientFx": {
        "size": 30,
        "colors": [
            {"position": 0, "color": [255, 220, 120, 255]},
            {"position": 1, "color": [20, 40, 160, 255]},
        ],
    },
    "STD_squareGradientFx": {"size": 40},
    "STD_multiLinearGradientFx": {"period": 20, "wave_amplitude": 4},
    "STD_multiRadialGradientFx": {"period": 15},
    "STD_cloudsFx": {"size": 20, "evolution": 5},
    "STD_starGlowFx": {"gain": 4, "verticalLength": 12, "horizontalLength": 12},
    "STD_adjustLevelsFx": {"out_rgb": [40, 200], "gamma_rgb": 1.5},
    "STD_colourOverrideFx": {"style1": 1, "color1": [255, 0, 0, 255]},
    "STD_outBorderFx": {"Thickness": 12},
    "STD_calligraphicFx": {"Thickness": 12, "Color_Index": [1]},
    "STD_paletteFilterFx": {"keep": 1, "indexes": [1, [2, 3]]},
    # Procedural backgrounds, distortion and cel motion blur (w8-fx-families S3a).
    "checkBoardFx": {"color1": [24, 72, 192, 255], "color2": [200, 40, 16, 255], "size": 8},
    "STD_iwa_SpinGradientFx": {
        "startColor": [24, 72, 192, 255],
        "endColor": [200, 40, 16, 255],
        "endAngle": 200,
    },
    "STD_fourPointsGradientFx": {"Color_1": [24, 72, 192, 255], "Point_1": [4, 4]},
    "STD_inopnCloudsFx": {"size": 20, "z": 3},
    "STD_iwa_FractalNoiseFx": {"fractalType": 1, "scale": 200, "evolution": 20},
    "STD_kaleidoFx": {"count": 6, "angle": 15},
    # At the matrix camera (256 pixels over a quarter inch) a unit is 19 pixels: the displacing
    # intensities stay under the extent limit of 1,024 pixels, the default alpha distance
    # threshold of 128 units would reach 2,400, and the median must finish in seconds.
    "STD_alphaDistanceGradientFx": {
        "insideThreshold": 6,
        "outsideThreshold": 8,
        "gradationColor": [24, 72, 192, 255],
    },
    "STD_warpFx": {"intensity": 8, "sensitivity": 4},
    "STD_rippleFx": {"period": 8, "count": 6, "intensity": 8},
    "STD_randomWaveFx": {"intensity": 8, "evolution": 3},
    "STD_linearWaveFx": {"intensity": 8, "period": 12, "amplitude": 20},
    "STD_perlinNoiseFx": {"size": 20, "intensity": 50, "evolution": 3},
    "STD_celDirectionalBlurFx": {
        "angle": 30,
        "frontStrength": 6,
        "backStrength": 6,
        "noiseSeed": 9,
    },
    "STD_celRadialBlurFx": {"outerStrength": 20, "innerStrength": 10, "seed": 9},
    # Compositing modes (w8-fx-families S9a). Blending a source with itself gives the source back
    # for darken, lighten, darker and lighter colour, over, pin light and cross dissolve, so their
    # presets are empty; compositing_blend_modes_follow_their_formulas blends two different cards.
    "STD_inoAddFx": {"opacity": 0.5},
    "STD_inoColorBurnFx": {"opacity": 0.5},
    "STD_inoColorDodgeFx": {"opacity": 0.5},
    "STD_inoCrossDissolveFx": {},
    "STD_inoDarkenFx": {},
    "STD_inoDarkerColorFx": {},
    "STD_inoDivideFx": {"opacity": 0.5},
    "STD_inoHardLightFx": {"opacity": 0.5},
    "STD_inoHardMixFx": {"opacity": 0.5},
    "STD_inoLightenFx": {},
    "STD_inoLighterColorFx": {},
    "STD_inoLinearBurnFx": {"opacity": 0.5},
    "STD_inoLinearDodgeFx": {"opacity": 0.5},
    "STD_inoLinearLightFx": {"opacity": 0.5},
    "STD_inoMultiplyFx": {"opacity": 0.5},
    "STD_inoOverFx": {},
    "STD_inoOverlayFx": {"opacity": 0.5},
    "STD_inoPinLightFx": {},
    "STD_inoScreenFx": {"opacity": 0.5},
    "STD_inoSoftLightFx": {"opacity": 0.5},
    "STD_inoSubtractFx": {"opacity": 0.5},
    "STD_inoVividLightFx": {"opacity": 0.5},
    "addFx": {"value": 50},
    "atopFx": {},
    "colorBurnFx": {},
    "colorDodgeFx": {},
    "maxFx": {},
    "minFx": {},
    "subFx": {},
    # Remaining filters (w8-fx-families S9b). The scene camera is a quarter inch wide, so a unit is
    # about 2.4 pixels; the quadrant artwork has pure channels, so the level presets move an output
    # range and the colour ones shift hue.
    "STD_inoBlurFx": {"radius": 1.5},
    "STD_inoChannelSelectorFx": {"red_channel": 2, "blue_channel": 0},
    "STD_inoDensityFx": {"density": 0.5},
    "STD_inoLevelMasterFx": {"out": [0.2, 0.8]},
    "STD_inoLevelrgbaFx": {"red_out": [0.2, 0.8], "blu_gamma": 2},
    "STD_inoMaxMinFx": {"radius": 2},
    "STD_inoMedianFilterFx": {"radius": 3},
    "STD_inoMedianFx": {"radius": 1},
    "STD_inoMotionBlurFx": {"x2": 4, "y2": 0},
    "STD_inoNegateFx": {"red": False},
    "STD_inoWarphvFx": {"h_maxlen": 3, "v_maxlen": 3},
    "STD_inohlsAddFx": {"lightness": 0.6},
    "STD_inohlsAdjustFx": {"shift_hue": 90},
    "STD_inohsvAddFx": {"value": 0.6},
    "STD_inohsvAdjustFx": {"shift_hue": 90},
    "STD_autoMatteFx": {"color": [255, 0, 0, 255], "threshold": 0.3},
    "STD_castShadowFx": {"color": [0, 0, 255, 255], "fade": 20},
    "STD_colorEmbossFx": {"intensity": 1, "radius": 2},
    "STD_colourScriptFx": {"hue": 90, "lightness": 40},
    # The texture is the source, so the default quads give its pixels back with either
    # distortion, and "value" acts only in the add and subtract modes. The two moved corners
    # shrink the texture onto the source; moving one corner alone changes nothing under the
    # bilinear distortion (BUGS.md E34).
    "STD_cornerPinFx": {
        "distort_type": 1,
        "bottom_left_a": [-100, -100],
        "top_right_a": [100, 100],
        "value": 50,
    },
    "STD_edgeExtendFx": {"radius": 3, "extendAlpha": 1},
    "STD_fadeFx": {"value": 25},
    "STD_hsvKeyFx": {"invert": True},
    "STD_iwa_DirectionalBlurFx": {"intensity": 3, "bidirectional": True},
    "STD_iwa_RainbowFx": {"radius": 8, "intensity": 2},
    "STD_iwa_SpectrumFx": {"intensity": 4, "thickMax": 1.0},
    "STD_localTransparencyFx": {"value": 50},
    "STD_multiToneFx": {
        "colors": [
            {"position": 0, "color": [0, 0, 64, 255]},
            {"position": 1, "color": [255, 230, 80, 255]},
        ]
    },
    "STD_nothingFx": {},
    "STD_rgbKeyFx": {"invert": True},
    "STD_rgbmCutFx": {"r_range": [0, 100]},
    "STD_rgbmFadeFx": {"color": [255, 0, 0, 255], "intensity": 60},
    "STD_rgbmScaleFx": {"red": 50, "blue": 200},
    "STD_tileFx": {"margin": -2, "xMirror": True},
    "STD_toneHighlightFx": {
        "intensity": 0.9,
        "color": [255, 240, 120, 255],
        "protectLines": False,
    },
    # Text and Time Code (w8-fx-families S4b).
    "STD_iwa_TextFx": {"text": "GZ", "textColor": [255, 255, 255, 255], "showBorder": True},
    "STD_iwa_TimeCodeFx": {"size": 40, "showBox": True},
    # Colour (w8-colour S8): a file parameter names a resource fixture, imported per document.
    "STD_lut3DBakeFx": {"lutFile": {"resource_fixture": "warm_cube"}},
    "STD_openExrAovFx": {"exrFile": {"resource_fixture": "two_layer_exr"}},
    "STD_referenceColorMatchFx": {"profile": COLOR_MATCH_PROFILE},
    # Particles (w8-particles S5): a random_access node, the matrix fixture of the contract.
    "STD_particlesFx": {
        "top_layer": 1,
        "lifetime": [20, 20],
        "gravity": 4,
        "opacity": [60, 100],
    },
    # Particle cache (w8-particles S7): its cache is a two-frame package of the resource fixtures.
    "STD_particleCacheFx": {
        "cacheFile": {"resource_fixture": "particle_cache"},
        "defaultSize": 4,
    },
    # Procedures (w8-procedures S6): the default programs; a generator's canvas sets its u and v,
    # and the colour effect's default program is the identity, so no value changes its pixels.
    "STD_seexprGeneratorFx": {"width": 24, "height": 24},
    "STD_seexprColorFx": {},
}

ORIGINAL_TYPES = (
    "colorCardFx",
    "STD_iwa_LinearGradientFx",
    "STD_radialGradientFx",
    "overFx",
    "STD_blurFx",
    "STD_glowFx",
)


def _close_worker(case: NativeAcceptance) -> None:
    case.worker.close()
    diagnostics = case.worker.log_path.read_text(encoding="utf-8", errors="replace")
    case.assertEqual(case.worker.process.returncode, 0, diagnostics)


def _scene(case: NativeAcceptance) -> str:
    return case.mutate(
        "scene.create",
        None,
        name="FX authoring",
        width_px=32,
        height_px=32,
        width_in=0.25,
        height_in=0.25,
        frame_rate=24,
    )["document_id"]


def _graph(case: NativeAcceptance, document: str) -> dict[str, Any]:
    return case.success("fx.graph", {"document_id": document})


def _node(case: NativeAcceptance, document: str, effect: str) -> dict[str, Any]:
    return next(node for node in _graph(case, document)["effects"] if node["fx_id"] == effect)


def _output(case: NativeAcceptance, document: str, effect: str) -> None:
    case.mutate(
        "fx.connect",
        document,
        fx_id=_graph(case, document)["current_output_fx_id"],
        port="source",
        source_fx_id=effect,
    )


def _pixels(case: NativeAcceptance, document: str, frame: int) -> list[Pixel]:
    job = case.mutate("render.preview", document, frame=frame, width=32, height=32)
    status = case.wait_job(job["job_id"])
    case.assertEqual(status["status"], "completed", status)
    case.assertTrue(status["writers_closed"])
    artifacts = case.success("job.result", {"job_id": job["job_id"]})["artifacts"]
    case.assertEqual(len(artifacts), 1)
    image = case.success("artifact.read", {"artifact_id": artifacts[0]["artifact_id"]})
    data = base64.b64decode(image["image"]["data"], validate=True)
    case.assertEqual(hashlib.sha256(data).hexdigest(), artifacts[0]["sha256"])
    width, height, pixels = decode_png(data)
    case.assertEqual((width, height), (32, 32))
    case.assertEqual(image["source_revision"], case.revisions[document])
    return pixels


def _color_keys(case: NativeAcceptance, document: str, effect: str) -> None:
    for frame in (0, 12):
        case.mutate(
            "fx.parameter.set_key",
            document,
            fx_id=effect,
            parameter="color",
            frame=frame,
            value=list(COLORS[frame]),
        )


def _assert_colors(case: NativeAcceptance, document: str) -> None:
    for frame, color in COLORS.items():
        case.assertEqual(set(_pixels(case, document, frame)), {color}, frame)


def _reopen(case: NativeAcceptance, document: str) -> tuple[str, dict[str, str]]:
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "fx-scene"))
    case.mutate("scene.discard", document)
    restored = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    names = {node["name"]: node["fx_id"] for node in _graph(case, restored)["effects"]}
    return restored, names


@acceptance_case
def fx_duplicate_and_enable_preserve_native_roundtrip(case: NativeAcceptance) -> None:
    """Keep copied animation independent, generator exposure ownership, and native bypass."""
    document = _scene(case)
    source = case.mutate("fx.create", document, type="colorCardFx", name="Source", frame_count=13)
    _color_keys(case, document, source["fx_id"])
    copy = case.mutate(
        "fx.duplicate",
        document,
        fx_id=source["fx_id"],
        name="独立 copy",
        frame_count=13,
    )
    case.assertNotEqual(copy["fx_id"], source["fx_id"])
    case.assertNotEqual(copy["column_id"], source["column_id"])
    case.assertEqual(copy["native_fx_version"], source["native_fx_version"])
    case.assertEqual(copy["ports"], [])
    case.assertFalse(copy["terminal"])
    cells = case.success(
        "column.cells",
        {
            "document_id": document,
            "column_id": copy["column_id"],
            "start_frame": 0,
            "length": 14,
        },
    )["cells"]
    case.assertEqual([cell["empty"] for cell in cells], [False] * 13 + [True])
    _output(case, document, copy["fx_id"])
    _assert_colors(case, document)
    case.mutate("fx.rename", document, fx_id=copy["fx_id"], name="Independent")
    revision = case.revisions[document]
    case.assertFalse(
        case.mutate("fx.rename", document, fx_id=copy["fx_id"], name="Independent")["changed"]
    )
    case.assertEqual(case.revisions[document], revision)
    case.mutate(
        "fx.parameter.set_key",
        document,
        fx_id=copy["fx_id"],
        parameter="color",
        frame=0,
        value=[240, 16, 80, 255],
    )
    case.assertEqual(set(_pixels(case, document, 0)), {(240, 16, 80, 255)})
    _output(case, document, source["fx_id"])
    _assert_colors(case, document)
    case.mutate("fx.enabled.set", document, fx_id=source["fx_id"], enabled=False)
    case.assertEqual(set(_pixels(case, document, 6)), {(0, 0, 0, 0)})
    revision = case.revisions[document]
    case.assertFalse(
        case.mutate("fx.enabled.set", document, fx_id=source["fx_id"], enabled=False)["changed"]
    )
    case.assertEqual(case.revisions[document], revision)
    case.mutate("fx.enabled.set", document, fx_id=source["fx_id"], enabled=True)
    restored, names = _reopen(case, document)
    _assert_colors(case, restored)
    _output(case, restored, names["Independent"])
    case.assertEqual(set(_pixels(case, restored, 0)), {(240, 16, 80, 255)})
    _close_worker(case)


def _save(case: NativeAcceptance, document: str, effect: str, name: str) -> dict[str, Any]:
    revision = case.revisions[document]
    result = case.mutate(
        "fx.preset.save", document, fx_id=effect, directory=str(case.workspace / name)
    )
    case.assertEqual(case.revisions[document], revision)
    manifest = result["manifest"]
    path = Path(result["preset_directory"])
    case.assertEqual(json.loads((path / "manifest.json").read_text()), manifest)
    data = (path / "effect.preset").read_bytes()
    case.assertEqual(manifest["sha256"], hashlib.sha256(data).hexdigest())
    case.assertEqual(manifest["size_bytes"], len(data))
    case.assertEqual(manifest["source_revision"], revision)
    return result


def _artwork_fixture(case: NativeAcceptance) -> tuple[str, str]:
    document = _scene(case)
    level = case.mutate("level.import", document, path=str(case.fixture), name="Quadrants", dpi=128)
    column = case.mutate("column.create", document, name="Artwork")
    case.mutate(
        "column.expose",
        document,
        column_id=column["column_id"],
        level_id=level["level_id"],
        drawing_id={"number": 1, "suffix": ""},
        start_frame=0,
        length=13,
    )
    source = next(
        node["fx_id"]
        for node in _graph(case, document)["effects"]
        if node.get("column_id") == column["column_id"]
    )
    return document, source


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


def _blur_fixture(case: NativeAcceptance) -> tuple[str, str, str]:
    document, source = _artwork_fixture(case)
    blur = case.mutate("fx.create", document, type="STD_blurFx", name="Original blur")["fx_id"]
    case.mutate("fx.connect", document, fx_id=blur, port="Source", source_fx_id=source)
    _output(case, document, blur)
    return document, source, blur


@acceptance_case
def fx_presets_preserve_keys_and_target_graph(case: NativeAcceptance) -> None:
    """Transfer a keyed native blur while retaining target routing and exact bypass pixels."""
    document, artwork, blur = _blur_fixture(case)
    for frame, value in ((0, 0), (12, 1)):
        case.mutate(
            "fx.parameter.set_key",
            document,
            fx_id=blur,
            parameter="value",
            frame=frame,
            value=value,
        )
    original = {frame: _pixels(case, document, frame) for frame in COLORS}
    expected = [fixture_pixel(x, y, 32) for y in range(32) for x in range(32)]
    case.assertEqual(original[0], expected)
    case.assertNotEqual(original[6], original[0])
    case.assertNotEqual(original[12], original[6])
    preset = _save(case, document, blur, "blur-look")
    duplicate = case.mutate("fx.duplicate", document, fx_id=blur, name="Disconnected blur")
    case.assertTrue(all(not port["connected"] for port in duplicate["ports"]))
    case.assertFalse(duplicate["terminal"])
    target = case.mutate("fx.create", document, type="STD_blurFx", name="Target blur")["fx_id"]
    case.mutate("fx.connect", document, fx_id=target, port="Source", source_fx_id=artwork)
    _output(case, document, target)
    before = _node(case, document, target)
    applied = case.mutate(
        "fx.preset.apply", document, fx_id=target, directory=preset["preset_directory"]
    )
    case.assertTrue(applied["changed"])
    case.assertEqual(applied["affected_fx_ids"], [target])
    case.assertEqual(_node(case, document, target), before)
    for frame in COLORS:
        case.assertEqual(_pixels(case, document, frame), original[frame], frame)
    revision = case.revisions[document]
    case.assertFalse(
        case.mutate(
            "fx.preset.apply", document, fx_id=target, directory=preset["preset_directory"]
        )["changed"]
    )
    case.assertEqual(case.revisions[document], revision)
    case.mutate("fx.enabled.set", document, fx_id=target, enabled=False)
    case.assertEqual(_pixels(case, document, 12), expected)
    restored, names = _reopen(case, document)
    case.assertFalse(_node(case, restored, names["Target blur"])["enabled"])
    case.assertEqual(_pixels(case, restored, 12), expected)
    case.mutate("fx.enabled.set", restored, fx_id=names["Target blur"], enabled=True)
    for frame in COLORS:
        case.assertEqual(_pixels(case, restored, frame), original[frame], frame)
    _close_worker(case)


def _reject_unchanged(
    case: NativeAcceptance, document: str, method: str, params: dict[str, Any], code: str
) -> None:
    before = _graph(case, document)
    revision = case.revisions[document]
    target = {"document_id": document, "fx_id": params.get("fx_id"), "frame": 6}
    owned = any(node["fx_id"] == target["fx_id"] for node in before["effects"])
    parameters = case.success("fx.parameter.get", target) if owned else None
    error = case.failure(method, case.write_params(document, params))
    case.assertEqual(error["code"], code, error)
    case.assertEqual(_graph(case, document), before)
    if owned:
        case.assertEqual(case.success("fx.parameter.get", target), parameters)
    case.assertEqual(case.success("scene.summary", {"document_id": document})["revision"], revision)


@acceptance_case
def fx_authoring_rejections_preserve_document(case: NativeAcceptance) -> None:
    """Reject invalid names, foreign handles, structural copies, stale revisions and locks."""
    document = _scene(case)
    card = case.mutate("fx.create", document, type="colorCardFx", frame_count=2)
    for name in ("", "x" * 257, "control\nname"):
        params = {"fx_id": card["fx_id"], "name": name}
        _reject_unchanged(case, document, "fx.rename", params, case.schema_code())
    structural = _graph(case, document)["current_output_fx_id"]
    _reject_unchanged(case, document, "fx.duplicate", {"fx_id": structural}, "UNSUPPORTED_FX")
    blur = case.mutate("fx.create", document, type="STD_blurFx")["fx_id"]
    _reject_unchanged(
        case, document, "fx.duplicate", {"fx_id": blur, "frame_count": 2}, "INVALID_PARAMS"
    )
    other = _scene(case)
    _reject_unchanged(
        case, other, "fx.rename", {"fx_id": card["fx_id"], "name": "Foreign"}, "invalid_handle"
    )
    stale = case.write_params(document, {"fx_id": card["fx_id"], "enabled": False})
    case.mutate("fx.rename", document, fx_id=card["fx_id"], name="Renamed")
    case.assertEqual(case.failure("fx.enabled.set", stale)["code"], "revision_conflict")
    case.mutate("column.update", document, column_id=card["column_id"], locked=True)
    for method, values in (
        ("fx.rename", {"name": "Locked"}),
        ("fx.enabled.set", {"enabled": False}),
        ("fx.duplicate", {}),
    ):
        _reject_unchanged(case, document, method, {"fx_id": card["fx_id"], **values}, "locked")
    _close_worker(case)


@acceptance_case
def fx_preset_integrity_and_file_receipts(case: NativeAcceptance) -> None:
    """Reject tampering before mutation and replay exact file receipts after source edits."""
    document = _scene(case)
    card = case.mutate("fx.create", document, type="colorCardFx", frame_count=13)["fx_id"]
    _color_keys(case, document, card)
    target = case.mutate("fx.create", document, type="colorCardFx", frame_count=13)["fx_id"]
    params = case.write_params(
        document, {"fx_id": card, "directory": str(case.workspace / "color-look")}
    )
    saved = case.success("fx.preset.save", params)
    case.assertEqual(saved["revision"], case.revisions[document])
    case.mutate("fx.rename", document, fx_id=card, name="Edited after file publication")
    case.assertEqual(case.success("fx.preset.save", params), saved)
    directory = Path(saved["preset_directory"])
    _output(case, document, target)
    before = _node(case, document, target)
    case.mutate("fx.preset.apply", document, fx_id=target, directory=str(directory))
    case.assertEqual(_node(case, document, target), before)
    _assert_colors(case, document)
    case.mutate(
        "fx.parameter.set_key",
        document,
        fx_id=card,
        parameter="color",
        frame=0,
        value=[7, 9, 11, 255],
    )
    case.assertEqual(set(_pixels(case, document, 0)), {COLORS[0]})
    _preset_path_rejections(case, document, target, directory)
    for filename, replacement, code in (
        ("manifest.json", b" ", "INVALID_PRESET"),
        ("effect.preset", b"altered", "INVALID_PRESET"),
        ("effect.preset", b"x" * (1024 * 1024 + 1), "RESOURCE_LIMIT"),
    ):
        path = directory / filename
        previous = path.read_bytes()
        path.write_bytes(replacement)
        _reject_unchanged(
            case, document, "fx.preset.apply", {"fx_id": target, "directory": str(directory)}, code
        )
        path.write_bytes(previous)
    restored, names = _reopen(case, document)
    _assert_colors(case, restored)
    case.assertIn("Edited after file publication", names)
    other = _scene(case)
    independent = case.mutate("fx.create", other, type="colorCardFx", frame_count=13)["fx_id"]
    case.mutate("fx.preset.apply", other, fx_id=independent, directory=str(directory))
    _output(case, other, independent)
    _assert_colors(case, other)
    _close_worker(case)


def _preset_path_rejections(
    case: NativeAcceptance, document: str, effect: str, directory: Path
) -> None:
    _reject_unchanged(
        case,
        document,
        "fx.preset.save",
        {"fx_id": effect, "directory": str(directory)},
        "ALREADY_EXISTS",
    )
    _reject_unchanged(
        case,
        document,
        "fx.preset.save",
        {"fx_id": effect, "directory": "relative-preset"},
        "INVALID_PARAMS",
    )
    _reject_unchanged(
        case,
        document,
        "fx.preset.save",
        {"fx_id": effect, "directory": str(case.inputs / "denied")},
        "path_denied",
    )
    _reject_unchanged(
        case,
        document,
        "fx.preset.apply",
        {"fx_id": effect, "directory": str(case.workspace / "unregistered")},
        "UNREGISTERED_PRESET",
    )
    blur = case.mutate("fx.create", document, type="STD_blurFx")["fx_id"]
    _reject_unchanged(
        case,
        document,
        "fx.preset.apply",
        {"fx_id": blur, "directory": str(directory)},
        "INCOMPATIBLE_PRESET",
    )
    extra = directory / "unrecorded.txt"
    extra.write_text("unexpected file", encoding="utf-8")
    _reject_unchanged(
        case,
        document,
        "fx.preset.apply",
        {"fx_id": effect, "directory": str(directory)},
        "INVALID_PRESET",
    )
    extra.unlink()


@acceptance_case
def fx_preset_capacity_keeps_exact_replay(case: NativeAcceptance) -> None:
    """Enforce preset and receipt quotas without invalidating exact file publication retries."""
    document = _scene(case)
    effect = case.mutate("fx.create", document, type="STD_blurFx")["fx_id"]
    first_params = case.write_params(
        document, {"fx_id": effect, "directory": str(case.workspace / "preset-0")}
    )
    first = case.success("fx.preset.save", first_params)
    for index in range(1, 128):
        _save(case, document, effect, f"preset-{index}")
    _reject_unchanged(
        case,
        document,
        "fx.preset.save",
        {"fx_id": effect, "directory": str(case.workspace / "one-too-many")},
        "RESOURCE_LIMIT",
    )
    case.assertFalse((case.workspace / "one-too-many").exists())
    case.mutate("fx.rename", document, fx_id=effect, name="Revision after capacity")
    case.assertEqual(case.success("fx.preset.save", first_params), first)
    # Receipts leave memory once the journal holds them, so no number of writes is refused.
    for _index in range(2048):
        params = case.write_params(document, {"fx_id": effect, "name": "Revision after capacity"})
        response = case.success("fx.rename", params)
        case.assertEqual(response["revision"], case.revisions[document])
    case.assertEqual(case.success("fx.preset.save", first_params), first)
    _close_worker(case)


def preset_value(case: NativeAcceptance, document: str, value: Any) -> Any:
    """A preset value, with a resource fixture written, imported and named by its resource_id."""
    if not (isinstance(value, dict) and "resource_fixture" in value):
        return value
    if value["resource_fixture"] == "particle_cache":
        path = case.inputs / "preset-resources" / "particle-cache"
        if not path.exists():
            particle_cache(path)
        request = {"kind": "particle_cache", "path": str(path), "name": "Cache"}
    else:
        kind, name, make = RESOURCE_FIXTURES[value["resource_fixture"]]
        path = case.inputs / "preset-resources" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(make())
        request = {"kind": kind, "path": str(path), "name": path.stem}
    resource = case.mutate("resource.import", document, **request)["resource"]
    return {"resource_id": resource["resource_id"]}


# Input ports a type does not admit: a render with one connected is refused.
UNADMITTED_PORTS = {
    "STD_inoBlurFx": ("Reference",),
    "STD_particlesFx": ("Control1",),
    "STD_particleCacheFx": ("Placement1",),
}


def _wired_effect(case: NativeAcceptance, document: str, kind: str, artwork: str) -> str:
    node = case.mutate("fx.create", document, type=kind, frame_count=13)
    for port in node["ports"]:
        if port["name"] in UNADMITTED_PORTS.get(kind, ()):
            continue
        case.mutate(
            "fx.connect", document, fx_id=node["fx_id"], port=port["name"], source_fx_id=artwork
        )
    return node["fx_id"]


def presets_cover_native_types(
    case: NativeAcceptance,
    kinds: Sequence[str],
    make_source: Callable[[NativeAcceptance, str], str] | None = None,
    own_sources: Mapping[str, Callable[[NativeAcceptance, str], str]] | None = None,
) -> None:
    """Compare actual copied and reopened renders for each listed native preset factory.

    Each type takes four preview renders, so keep a call within the worker's 32-job limit.

    Args:
        case: A fresh native worker acceptance fixture.
        kinds: Native FX types from NATIVE_PRESETS to cover.
        make_source: Creates the effect wired to every input; defaults to the quadrant artwork.
        own_sources: Creates the source of the named types instead, where the default shows no
            change for their values.
    """
    document, artwork = _artwork_fixture(case)
    if make_source is not None:
        artwork = make_source(case, document)
    references = {}
    parameters = {}
    for kind in kinds:
        values = NATIVE_PRESETS[kind]
        own = (own_sources or {}).get(kind)
        base = own(case, document) if own else artwork
        source = _wired_effect(case, document, kind, base)
        _output(case, document, source)
        baseline = _pixels(case, document, 6)
        for parameter, value in values.items():
            case.mutate(
                "fx.parameter.set",
                document,
                fx_id=source,
                parameter=parameter,
                value=preset_value(case, document, value),
            )
        references[kind] = _pixels(case, document, 6)
        if values:
            case.assertNotEqual(references[kind], baseline, kind)
        else:
            case.assertEqual(references[kind], baseline, kind)
        parameters[kind] = case.success(
            "fx.parameter.get", {"document_id": document, "fx_id": source, "frame": 6}
        )["parameters"]
        preset = _save(case, document, source, "native-" + kind)
        target = _wired_effect(case, document, kind, base)
        case.mutate("fx.rename", document, fx_id=target, name="Target " + kind)
        graph = _node(case, document, target)
        applied = case.mutate(
            "fx.preset.apply", document, fx_id=target, directory=preset["preset_directory"]
        )
        case.assertEqual(applied["changed"], bool(values), kind)
        # A node's diagnostics follow its parameter values (a particle node's replay class).
        before, after = dict(graph), dict(_node(case, document, target))
        for node in (before, after):
            node.pop("diagnostics", None)
        case.assertEqual(after, before)
        _output(case, document, target)
        case.assertEqual(_pixels(case, document, 6), references[kind], kind)
    restored, names = _reopen(case, document)
    for kind in kinds:
        target = names["Target " + kind]
        actual = case.success(
            "fx.parameter.get", {"document_id": restored, "fx_id": target, "frame": 6}
        )["parameters"]
        case.assertEqual(actual, parameters[kind], kind)
        _output(case, restored, target)
        case.assertEqual(_pixels(case, restored, 6), references[kind], kind)
    _close_worker(case)


@acceptance_case
def fx_presets_cover_each_admitted_native_type(case: NativeAcceptance) -> None:
    """Require the full admitted catalog and replay presets for the original six factories."""
    catalog = case.fx_catalog()
    case.assertEqual({effect["type"] for effect in catalog["effects"]}, set(NATIVE_PRESETS))
    presets_cover_native_types(case, ORIGINAL_TYPES)


@acceptance_case
def preset_file_and_revision_are_separate(case: NativeAcceptance) -> None:
    """Saving a preset writes a file and keeps the revision; applying one is the scene edit."""
    tools = {tool["name"]: tool["effects"] for tool in case.capabilities()["tools"]}
    case.assertEqual(tools["fx.preset.save"]["files"], ["writes_caller_path"])
    case.assertEqual(tools["fx.preset.save"]["document"], "reads")
    case.assertEqual(tools["fx.preset.apply"]["files"], ["reads_roots"])
    case.assertEqual(tools["fx.preset.apply"]["document"], "writes")
    document, artwork, blur = _blur_fixture(case)
    case.mutate("fx.parameter.set", document, fx_id=blur, parameter="value", value=3)
    revision = case.revisions[document]
    preset = _save(case, document, blur, "separate-look")
    case.assertEqual(case.revisions[document], revision)
    case.assertEqual(preset["revision"], revision)
    directory = Path(preset["preset_directory"])
    stored = (directory / "effect.preset").read_bytes()
    target = case.mutate("fx.create", document, type="STD_blurFx", name="Target")["fx_id"]
    case.mutate("fx.connect", document, fx_id=target, port="Source", source_fx_id=artwork)
    before_apply = case.revisions[document]
    applied = case.mutate("fx.preset.apply", document, fx_id=target, directory=str(directory))
    case.assertTrue(applied["changed"])
    case.assertNotEqual(case.revisions[document], before_apply)
    case.assertEqual((directory / "effect.preset").read_bytes(), stored)
    case.mutate("fx.parameter.set", document, fx_id=blur, parameter="value", value=5)
    later = _save(case, document, blur, "separate-look-later")
    case.assertNotEqual(later["manifest"]["source_revision"], revision)
    first = json.loads((directory / "manifest.json").read_text())
    case.assertEqual(first["source_revision"], revision)
    _close_worker(case)


def _blur_value(case: NativeAcceptance, document: str, effect: str) -> Any:
    parameters = case.success("fx.parameter.get", {"document_id": document, "fx_id": effect})
    return next(row["value"] for row in parameters["parameters"] if row["name"] == "value")


@acceptance_case
def preset_apply_inverse_is_detached(case: NativeAcceptance) -> None:
    """The worker keeps no undo and no tool offers one (W8 decision 4); the inverse of a preset
    apply is the earlier value set again or the package saved before it reopened, neither of
    which touches the preset file, and the preset applies again afterwards."""
    tools = {tool["name"]: tool["effects"] for tool in case.capabilities()["tools"]}
    for name in ("fx.preset.apply", "fx.preset.save", "fx.parameter.set", "fx.macro.expand"):
        case.assertEqual((tools[name]["undo"], tools[name]["rollback"]), ("none", "never_claimed"))
    case.assertEqual([name for name in tools if re.search(r"(^|\.)(undo|redo)(\.|$)", name)], [])
    document, artwork, blur = _blur_fixture(case)
    case.mutate("fx.parameter.set", document, fx_id=blur, parameter="value", value=3)
    preset = _save(case, document, blur, "inverse-look")
    stored = (Path(preset["preset_directory"]) / "effect.preset").read_bytes()
    target = case.mutate("fx.create", document, type="STD_blurFx", name="Target")["fx_id"]
    case.mutate("fx.connect", document, fx_id=target, port="Source", source_fx_id=artwork)
    case.mutate("fx.parameter.set", document, fx_id=target, parameter="value", value=1)
    _output(case, document, target)
    earlier = _pixels(case, document, 0)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "pre-apply"))
    directory = preset["preset_directory"]
    case.mutate("fx.preset.apply", document, fx_id=target, directory=directory)
    case.assertEqual(_blur_value(case, document, target), 3)
    case.assertNotEqual(_pixels(case, document, 0), earlier)
    applied = case.revisions[document]
    case.mutate("fx.parameter.set", document, fx_id=target, parameter="value", value=1)
    case.assertEqual(_blur_value(case, document, target), 1)
    case.assertEqual(_pixels(case, document, 0), earlier)
    case.assertNotEqual(case.revisions[document], applied)
    case.assertEqual((Path(directory) / "effect.preset").read_bytes(), stored)
    again = case.mutate("fx.preset.apply", document, fx_id=target, directory=directory)
    case.assertTrue(again["changed"])
    case.assertEqual(_blur_value(case, document, target), 3)
    case.mutate("scene.discard", document)
    restored = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    names = {node["name"]: node["fx_id"] for node in _graph(case, restored)["effects"]}
    case.assertEqual(_blur_value(case, restored, names["Target"]), 1)
    case.assertEqual(_pixels(case, restored, 0), earlier)
    _close_worker(case)
