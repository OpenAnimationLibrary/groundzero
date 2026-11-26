"""Steps 3 and 4 of the W7 effects journey: a SeExpr procedure, and the grade.

Step 3 validates and applies a SeExpr program to a generator (a draft that fails the policy leaves
the program and the revision as they were), renders it equal before and after a reopen, and ends
a program that spends more than its frame budget as `expression_failed`. Step 4 grades the look:
a LUT through `resource.import` and `STD_lut3DBakeFx`, a colour-match profile made from a render
frame, and an EXR AOV of raw data that an 8-bit render refuses (`unaccepted_conversion`,
`raw_data_as_display`) until the request accepts the conversion.
"""

from __future__ import annotations

from typing import TYPE_CHECKING

from mcp_color_cases import _aov, _conversions, _import, _preflight, _render, _write
from mcp_fx_authoring_cases import _output, _pixels
from mcp_png import write_fixture
from mcp_resource_fixtures import cube_text, exr_bytes, warm
from mcp_seexpr_cases import (
    _apply,
    _fail_render,
    _generator,
    _inspect,
    _program,
    _refused,
    _same_program,
)
from mcp_w7_fx_journey_look import Look, node_of_type, output_source, reopen

if TYPE_CHECKING:
    from mcp_w7_journey_base import JourneyCase

GENERATOR = "STD_seexprGeneratorFx"
RAW = "raw_data_as_display"
QUANTIZED = "hdr_source_quantized"
NORMALS = {"R": -1.0, "G": 0.5, "B": 1.0, "A": 1.0}


def heavy_program() -> str:
    """A program that doubles its work twelve times: more steps a pixel than the frame budget."""
    levels = ["def FLOAT f0(FLOAT a){a*0.5}"]
    levels += [f"def FLOAT f{n}(FLOAT a){{f{n - 1}(a)+f{n - 1}(a)}}" for n in range(1, 13)]
    return _program(" ".join(levels) + " [f12($u),0,0]")


def procedure(case: JourneyCase) -> list[str]:
    """Validate, apply, render equal before and after a reopen; a budget breach ends named."""
    document = case.create("Procedures")
    effect = _generator(case, document)
    case.mutate("fx.terminal.set", document, fx_id=effect, enabled=True)
    for name in ("width", "height"):
        case.mutate("fx.parameter.set", document, fx_id=effect, parameter=name, value=32)
    source = _inspect(case, document, effect)
    broken = _program("[1,\n  broken(")
    report = case.success(
        "fx.seexpr.validate", {"document_id": document, "fx_id": effect, "draft": broken}
    )
    case.assertFalse(report["valid"])
    case.assertEqual(report["diagnostics"][0]["field"], "rgb")
    error = _refused(case, document, effect, broken)
    case.assertEqual(error["code"], "INVALID_DOCUMENT")
    case.assertEqual(_inspect(case, document, effect)["document_sha256"], source["document_sha256"])
    good = _program("[$v,$u,0.5]")
    checked = case.success(
        "fx.seexpr.validate",
        {"document_id": document, "fx_id": effect, "draft": good, "sample_frames": [0, 3]},
    )
    case.assertTrue(checked["valid"])
    _apply(case, document, effect, good)
    _same_program(case, _inspect(case, document, effect)["document_text"], good)
    before = _pixels(case, document, 0)
    case.assertEqual(_pixels(case, document, 0), before)
    restored = reopen(case, document, "procedure-reopen")
    case.assertEqual(_pixels(case, restored, 0), before)
    node = node_of_type(case, restored, GENERATOR)
    _apply(case, restored, node, heavy_program())
    failure = _fail_render(case, restored)
    case.assertEqual(failure["code"], "expression_failed")
    case.assertEqual(
        (failure["details"]["fx_id"], failure["details"]["cause"]), (node, "frame_budget")
    )
    return [
        "fx.seexpr.validate and fx.seexpr.apply: an invalid draft is refused (INVALID_DOCUMENT) "
        "and leaves the program and the revision; a valid one renders equal twice and after a "
        "reopen",
        "a program over its frame budget ends the render expression_failed naming the effect, "
        "the channel and the cause (frame_budget)",
    ]


def lut_and_match(case: JourneyCase, look: Look) -> list[str]:
    """A LUT and a colour-match profile on the look's output; the look still renders."""
    document = look.document
    resource = _import(
        case, document, "lut", _write(case.inputs / "grades" / "warm.cube", cube_text(3, warm))
    )
    lut = case.mutate("fx.create", document, type="STD_lut3DBakeFx")["fx_id"]
    case.mutate(
        "fx.connect", document, fx_id=lut, port="Source", source_fx_id=output_source(case, document)
    )
    value = {"resource_id": resource["resource_id"]}
    case.mutate("fx.parameter.set", document, fx_id=lut, parameter="lutFile", value=value)
    _output(case, document, lut)
    got = case.success("fx.parameter.get", {"document_id": document, "fx_id": lut})
    case.assertEqual({row["name"]: row.get("value") for row in got["parameters"]}["lutFile"], value)
    case.assertTrue(any(pixel[3] for pixel in _pixels(case, document, 3)))
    image = case.inputs / "reference.png"
    write_fixture(image, size=32)
    reference = _import(case, document, "reference_image", image)
    job = case.mutate(
        "render.submit",
        document,
        profile="rgba8-png",
        start_frame=0,
        end_frame=0,
        width=32,
        height=32,
    )
    case.assertEqual(case.wait_job(job["job_id"])["status"], "completed")
    analysis = case.success(
        "color.match.analyze",
        {
            "document_id": document,
            "source": {"job_id": job["job_id"], "frame": 0},
            "reference": {"resource_id": reference["resource_id"]},
        },
    )
    case.assertEqual(len(analysis["sample_digests"]), 2)
    match = case.mutate("fx.create", document, type="STD_referenceColorMatchFx")["fx_id"]
    case.mutate("fx.connect", document, fx_id=match, port="Source", source_fx_id=lut)
    case.mutate(
        "fx.parameter.set", document, fx_id=match, parameter="profile", value=analysis["profile"]
    )
    _output(case, document, match)
    case.assertTrue(any(pixel[3] for pixel in _pixels(case, document, 3)))
    look.resources = {"lut": resource, "reference": reference}
    return [
        "a LUT enters through resource.import, STD_lut3DBakeFx reads it back by resource_id, and "
        "the graded look renders",
        "color.match.analyze makes a profile from a render frame and a reference image; "
        "STD_referenceColorMatchFx takes it",
    ]


def raw_aov(case: JourneyCase) -> list[str]:
    """Raw data in an EXR AOV is refused to an 8-bit PNG until the conversions are accepted: the
    raw data shown as display colour and the HDR source quantized to 8 bits."""
    document = case.create("Grade")
    path = _write(case.inputs / "aov" / "normals.exr", exr_bytes(4, 4, NORMALS))
    resource = _import(case, document, "exr_sequence", path)
    effect = _aov(case, document, resource["resource_id"], raw=True)
    report = _preflight(case, document, "rgba8-png")
    case.assertEqual(report["first_failure"], "conversions")
    case.assertEqual(
        [(row["fx_id"], row["accepted"]) for row in _conversions(report, RAW)], [(effect, False)]
    )
    request = {"profile": "rgba8-png", "start_frame": 0, "end_frame": 0, "width": 16, "height": 16}
    error = case.failure("render.submit", case.write_params(document, request))
    case.assertEqual(error["code"], "unaccepted_conversion", error)
    case.assertIn(RAW, error["details"]["conversions"])
    both = [RAW, QUANTIZED]
    accepted = _preflight(case, document, "rgba8-png", accept_conversions=both)
    case.assertEqual([row["accepted"] for row in _conversions(accepted, RAW)], [True])
    _job, frame, *_rest = _render(case, document, "rgba8-png", accept_conversions=both)
    case.assertTrue(frame["sha256"])
    return [
        "an EXR AOV of raw data is refused to rgba8-png (unaccepted_conversion, "
        "raw_data_as_display) and renders once the request accepts the conversion"
    ]
