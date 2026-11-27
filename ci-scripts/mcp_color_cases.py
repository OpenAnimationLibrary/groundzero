"""LUT, EXR AOV and reference colour match effects (contract w8-colour, slice S8).

The three effects read only resources: a file parameter takes a resource_id and reads back the
resource it names. HDR and raw data reach a display output only when the request accepts the
named conversion; a LUT that can clip HDR and a display LUT that is never applied are reported;
a changed LUT fails the render before any job; colour match profiles come from two samples,
a resource or a render frame each.
"""

from __future__ import annotations

import shutil
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_exr import decode_exr_file
from mcp_png import write_fixture
from mcp_resource_fixtures import cube_text, deep_exr_bytes, exr_bytes, warm

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

SIZE = {"width": 16, "height": 16}
FRAMES = {"start_frame": 0, "end_frame": 0, **SIZE}
HDR = {"R": 2.0, "G": 0.5, "B": 0.25, "A": 1.0}
STORE = ".groundzero-resources"


def _write(path: Path, data: bytes) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return path


def _import(case: NativeAcceptance, document: str, kind: str, path: Path, **extra: Any) -> dict:
    request = {"kind": kind, "path": str(path), "name": path.stem, **extra}
    return case.mutate("resource.import", document, **request)["resource"]


def _set(case: NativeAcceptance, document: str, fx: str, parameter: str, value: Any) -> None:
    case.mutate("fx.parameter.set", document, fx_id=fx, parameter=parameter, value=value)


def _aov(case: NativeAcceptance, document: str, resource: str, raw: bool = False) -> str:
    fx = case.mutate("fx.create", document, type="STD_openExrAovFx", frame_count=1)["fx_id"]
    _set(case, document, fx, "exrFile", {"resource_id": resource})
    if raw:
        _set(case, document, fx, "interpretation", 1)
    case.mutate("fx.terminal.set", document, fx_id=fx, enabled=True)
    return fx


def _lut_over_card(case: NativeAcceptance, document: str, resource: str) -> str:
    card = case.mutate("fx.create", document, type="colorCardFx", frame_count=1)["fx_id"]
    _set(case, document, card, "color", [200, 100, 50, 255])
    lut = case.mutate("fx.create", document, type="STD_lut3DBakeFx")["fx_id"]
    case.mutate("fx.connect", document, fx_id=lut, port="Source", source_fx_id=card)
    _set(case, document, lut, "lutFile", {"resource_id": resource})
    case.mutate("fx.terminal.set", document, fx_id=lut, enabled=True)
    return lut


def _preflight(case: NativeAcceptance, document: str, profile: str, **extra: Any) -> dict:
    request = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        "kind": "sequence",
        "profile": profile,
        **FRAMES,
        **extra,
    }
    return case.success("render.preflight", request)


def _conversions(report: dict[str, Any], kind: str) -> list[dict[str, Any]]:
    return [row for row in report["effective"]["conversions"] if row["kind"] == kind]


def _render(case: NativeAcceptance, document: str, profile: str, **extra: Any) -> list[dict]:
    job = case.mutate("render.submit", document, profile=profile, **FRAMES, **extra)
    status = case.wait_job(job["job_id"])
    case.assertEqual(status["status"], "completed", status)
    result = case.success("job.result", {"job_id": job["job_id"]})
    return [job, *result["artifacts"]]


@acceptance_case(shared_worker=True)
def file_parameters_take_resources_and_read_them_back(case: NativeAcceptance) -> None:
    """A LUT parameter takes a resource_id of its kind, refuses a path, and reads back the id."""
    document = case.create()
    lut = _import(case, document, "lut", _write(case.inputs / "warm.cube", cube_text(3, warm)))
    image = case.inputs / "frame.png"
    write_fixture(image, size=8)
    picture = _import(case, document, "reference_image", image)
    fx = _lut_over_card(case, document, lut["resource_id"])
    got = case.success("fx.parameter.get", {"document_id": document, "fx_id": fx})
    values = {row["name"]: row.get("value") for row in got["parameters"]}
    case.assertEqual(values["lutFile"], {"resource_id": lut["resource_id"]})
    for value, code in (
        (str(case.inputs / "warm.cube"), "UNSUPPORTED_PARAMETER"),
        ({"resource_id": picture["resource_id"]}, "INVALID_PARAMS"),
        ({"resource_id": "res_" + "0" * 32}, "INVALID_PARAMS"),
    ):
        params = case.write_params(document, {"fx_id": fx, "parameter": "lutFile", "value": value})
        case.assertEqual(case.failure("fx.parameter.set", params)["code"], code, value)
    rows = case.success(
        "resource.list", {"document_id": document, "resource_id": lut["resource_id"]}
    )
    case.assertEqual(rows["resources"][0]["users"], [{"fx_id": fx, "parameter": "lutFile"}])
    removal = case.write_params(document, {"resource_id": lut["resource_id"]})
    case.assertEqual(case.failure("resource.remove", removal)["code"], "in_use")


@acceptance_case(shared_worker=True)
def raw_normal_pass_refused_to_png_kept_in_exr(case: NativeAcceptance) -> None:
    """Raw data to a PNG is refused until accepted; raw data to a float EXR is no conversion."""
    document = case.create()
    normals = {"R": -1.0, "G": 0.5, "B": 1.0, "A": 1.0}
    resource = _import(
        case, document, "exr_sequence", _write(case.inputs / "n.exr", exr_bytes(4, 4, normals))
    )
    fx = _aov(case, document, resource["resource_id"], raw=True)
    png = _preflight(case, document, "rgba8-png")
    case.assertEqual(png["first_failure"], "conversions")
    raw = _conversions(png, "raw_data_as_display")
    case.assertEqual([(row["fx_id"], row["accepted"]) for row in raw], [(fx, False)])
    error = case.failure(
        "render.submit", case.write_params(document, {"profile": "rgba8-png", **FRAMES})
    )
    case.assertEqual(error["code"], "unaccepted_conversion")
    case.assertIn("raw_data_as_display", error["details"]["conversions"])
    exr = _preflight(case, document, "rgba-float-exr")
    case.assertEqual(_conversions(exr, "raw_data_as_display"), [])
    case.assertEqual(_conversions(exr, "hdr_source_quantized"), [])
    job, *artifacts = _render(case, document, "rgba-float-exr")
    row = next(item for item in job["fx_provenance"] if item["fx_id"] == fx)
    case.assertEqual((row["interpretation"], row["output_mode"]), ("raw_data", "layer"))
    case.assertEqual(row["resource"]["resource_id"], resource["resource_id"])
    case.assertEqual(row["resource_frames"], {"single": True})
    case.assertTrue(artifacts)


@acceptance_case(shared_worker=True)
def hdr_survives_float_pipeline(case: NativeAcceptance) -> None:
    """Values above 1 pass the AOV into a float EXR; an integer pipeline must accept quantizing."""
    document = case.create()
    resource = _import(
        case, document, "exr_sequence", _write(case.inputs / "h.exr", exr_bytes(16, 16, HDR))
    )
    fx = _aov(case, document, resource["resource_id"])
    quantized = _conversions(_preflight(case, document, "rgba8-png"), "hdr_source_quantized")
    case.assertEqual([row["fx_id"] for row in quantized], [fx])
    float_report = _preflight(case, document, "rgba-float-exr")
    case.assertEqual(_conversions(float_report, "hdr_source_quantized"), [])
    case.assertEqual(float_report["effective"]["color"]["output"]["display_lut"], "never_applied")
    _job, artifact, *_rest = _render(case, document, "rgba-float-exr")
    image = decode_exr_file(_store(case).parent / artifact["workspace_relative_path"])
    red = max(image.pixel(x, y)[0] for y in range(image.height) for x in range(image.width))
    case.assertGreater(red, 1.0, "an HDR value was clipped in the float pipeline")


@acceptance_case(shared_worker=True)
def negative_value_survives_a_float_exr(case: NativeAcceptance) -> None:
    """A raw pass with a red of -1 goes through the AOV into a float EXR and decodes as -1;
    blue and alpha at 1 are unchanged and green stays positive."""
    document = case.create()
    values = {"R": -1.0, "G": 0.5, "B": 1.0, "A": 1.0}
    resource = _import(
        case, document, "exr_sequence", _write(case.inputs / "n16.exr", exr_bytes(16, 16, values))
    )
    _aov(case, document, resource["resource_id"], raw=True)
    _job, artifact, *_rest = _render(case, document, "rgba-float-exr")
    image = decode_exr_file(_store(case).parent / artifact["workspace_relative_path"])
    drawn = [
        image.pixel(x, y)
        for y in range(image.height)
        for x in range(image.width)
        if image.pixel(x, y)[3] == 1.0
    ]
    case.assertTrue(drawn, "the AOV drew no opaque pixel")
    for red, green, blue, alpha in drawn:
        case.assertEqual((red, blue, alpha), (-1.0, 1.0, 1.0))
        case.assertTrue(0.0 < green <= 1.0, green)


@acceptance_case(shared_worker=True)
def lut_on_hdr_reports_sdr_clip(case: NativeAcceptance) -> None:
    """A LUT in a float pipeline is the named conversion lut_sdr_clip; in 8 bits it is none."""
    document = case.create()
    lut = _import(case, document, "lut", _write(case.inputs / "id.cube", cube_text(2)))
    fx = _lut_over_card(case, document, lut["resource_id"])
    clip = _conversions(_preflight(case, document, "rgba-float-exr"), "lut_sdr_clip")
    case.assertEqual([(row["fx_id"], row["accepted"]) for row in clip], [(fx, False)])
    case.assertEqual(_conversions(_preflight(case, document, "rgba8-png"), "lut_sdr_clip"), [])
    accepted = _preflight(case, document, "rgba-float-exr", accept_conversions=["lut_sdr_clip"])
    case.assertEqual([row["accepted"] for row in _conversions(accepted, "lut_sdr_clip")], [True])


@acceptance_case(shared_worker=True)
def changed_lut_fails_preflight(case: NativeAcceptance) -> None:
    """A LUT store copy changed behind the worker fails the render as dependency_changed."""
    document = case.create()
    lut = _import(case, document, "lut", _write(case.inputs / "c.cube", cube_text(2, warm)))
    _lut_over_card(case, document, lut["resource_id"])
    _render(case, document, "rgba8-png")
    stored = next(_store(case).glob(lut["sha256"] + "*"))
    stored.chmod(0o644)
    stored.write_bytes(cube_text(2))
    report = _preflight(case, document, "rgba8-png")
    case.assertEqual(report["first_failure"], "dependencies")
    error = case.failure(
        "render.submit", case.write_params(document, {"profile": "rgba8-png", **FRAMES})
    )
    case.assertEqual(
        (error["code"], error["details"]["reason"]), ("fx_preflight_failed", "dependency_changed")
    )
    case.assertEqual(error["details"]["resource_id"], lut["resource_id"])


def _store(case: NativeAcceptance) -> Path:
    shared = case.workspace.parent.name == "workspace"
    return (case.workspace.parent if shared else case.workspace) / STORE


@acceptance_case(shared_worker=True)
def one_d_lut_and_deep_exr_refused_at_import(case: NativeAcceptance) -> None:
    """A 1D LUT and a deep-only EXR never become resources."""
    document = case.create()
    one_d = _write(case.inputs / "one.cube", b"LUT_1D_SIZE 2\n0 0 0\n1 1 1\n")
    deep = _write(case.inputs / "deep.exr", deep_exr_bytes())
    for kind, path in (("lut", one_d), ("exr_sequence", deep)):
        request = case.write_params(document, {"kind": kind, "path": str(path), "name": "Bad"})
        error = case.failure("resource.import", request)
        case.assertEqual((error["code"], error["details"]["cause"]), ("invalid_asset", "rejected"))


@acceptance_case(shared_worker=True)
def exr_selection_must_name_a_choice_of_the_resource(case: NativeAcceptance) -> None:
    """Layers and channels come from resource.list; anything else is refused by name."""
    document = case.create()
    layered = exr_bytes(4, 4, {**HDR, "normal.X": -1.0, "normal.Y": 1.0, "normal.Z": 0.0})
    resource = _import(case, document, "exr_sequence", _write(case.inputs / "l.exr", layered))
    fx = _aov(case, document, resource["resource_id"])
    _set(case, document, fx, "layer", "normal")
    _set(case, document, fx, "redChannel", "X")
    sampled = exr_bytes(4, 4, {**HDR, "Y": 0.5}, sampling={"Y": 2})
    chroma = _import(case, document, "exr_sequence", _write(case.inputs / "y.exr", sampled))
    subsampled = _aov(case, document, chroma["resource_id"])
    params = case.write_params(
        document, {"fx_id": subsampled, "parameter": "channel", "value": "Y"}
    )
    error = case.failure("fx.parameter.set", params)
    case.assertEqual(
        (error["code"], error["details"]["reason"]), ("PARAMETER_CONSTRAINT", "subsampled")
    )
    for parameter, value in (("layer", "specular"), ("redChannel", "W"), ("part", "name:none")):
        params = case.write_params(document, {"fx_id": fx, "parameter": parameter, "value": value})
        error = case.failure("fx.parameter.set", params)
        case.assertEqual(error["code"], "PARAMETER_CONSTRAINT", (parameter, error))
        case.assertEqual(error["details"]["constraint"], "exr_selection_in_resource")


@acceptance_case(shared_worker=True)
def sequence_frames_follow_the_resource(case: NativeAcceptance) -> None:
    """An AOV reads frame + frameOffset; a frame the sequence lacks fails the preflight."""
    document = case.create()
    pattern = case.inputs / "seq" / "beauty.##.exr"
    for frame in (1, 2):
        _write(pattern.parent / f"beauty.0{frame}.exr", exr_bytes(4, 4, HDR))
    resource = _import(
        case, document, "exr_sequence", pattern, first_frame=1, last_frame=2, name="Beauty"
    )
    fx = _aov(case, document, resource["resource_id"])
    case.assertTrue(_preflight(case, document, "rgba-float-exr")["ready"])
    _set(case, document, fx, "frameOffset", 5)
    report = _preflight(case, document, "rgba-float-exr")
    check = next(row for row in report["checks"] if row["id"] == "fx_extent")
    case.assertEqual(check["code"], "fx_preflight_failed")
    case.assertEqual(check["details"]["reason"], "resource_frame_missing")
    case.assertEqual(check["details"]["resource_frame"], 5)


@acceptance_case(shared_worker=True)
def colour_effects_survive_save_and_reopen(case: NativeAcceptance) -> None:
    """A package carries the LUT; the reopened effect reads back the same resource and renders."""
    document = case.create()
    lut = _import(case, document, "lut", _write(case.inputs / "keep.cube", cube_text(3, warm)))
    _lut_over_card(case, document, lut["resource_id"])
    _job, before, *_rest = _render(case, document, "rgba8-png")
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "colour"))
    moved = case.workspace / "colour-moved"
    shutil.copytree(saved["package_directory"], moved)
    reopened = case.mutate("scene.open", None, path=str(moved))["document_id"]
    graph = case.success("fx.graph", {"document_id": reopened})
    lut_node = next(node for node in graph["effects"] if node.get("type") == "STD_lut3DBakeFx")
    got = case.success("fx.parameter.get", {"document_id": reopened, "fx_id": lut_node["fx_id"]})
    values = {row["name"]: row.get("value") for row in got["parameters"]}
    case.assertEqual(values["lutFile"]["resource_id"], lut["resource_id"])
    _job, after, *_rest = _render(case, reopened, "rgba8-png")
    case.assertEqual(before["sha256"], after["sha256"])


@acceptance_case(shared_worker=True)
def analyze_from_render_frame(case: NativeAcceptance) -> None:
    """A profile from a render frame and a reference image sets the colour match effect."""
    document = case.create()
    image = case.inputs / "reference.png"
    write_fixture(image, size=16)
    reference = _import(case, document, "reference_image", image)
    card = case.mutate("fx.create", document, type="colorCardFx", frame_count=1)["fx_id"]
    _set(case, document, card, "color", [200, 100, 50, 255])
    case.mutate("fx.terminal.set", document, fx_id=card, enabled=True)
    job, frame, *_rest = _render(case, document, "rgba8-png")
    request = {
        "document_id": document,
        "source": {"job_id": job["job_id"], "frame": 0},
        "reference": {"resource_id": reference["resource_id"]},
    }
    unknown = {**request, "reference": {"resource_id": "res_" + "0" * 32}}
    case.assertEqual(case.failure("color.match.analyze", unknown)["code"], "invalid_handle")
    analysis = case.success("color.match.analyze", request)
    case.assertFalse(analysis["scaled"])
    case.assertEqual(len(analysis["sample_digests"]), 2)
    match = case.mutate("fx.create", document, type="STD_referenceColorMatchFx")["fx_id"]
    case.mutate("fx.connect", document, fx_id=match, port="Source", source_fx_id=card)
    _set(case, document, match, "profile", analysis["profile"])
    bad = case.write_params(document, {"fx_id": match, "parameter": "profile", "value": "{}"})
    case.assertEqual(case.failure("fx.parameter.set", bad)["code"], "INVALID_PARAMS")
    case.assertTrue(frame["sha256"])


def _read_only_plan(case: NativeAcceptance, scene: Path) -> tuple[dict, dict]:
    opened = case.mutate("scene.open_read_only", None, path=str(scene), project_id="standalone")
    plan = case.success("scene.import_plan", {"document_id": opened["document_id"]})
    return opened, plan


def _import_request(opened: dict[str, Any], plan: dict[str, Any]) -> dict[str, Any]:
    return {
        "document_id": opened["document_id"],
        "expected_revision": opened["revision"],
        "plan_digest": plan["plan_digest"],
        "accept_losses": [],
    }


@acceptance_case(shared_worker=True)
def editable_import_admits_files_in_read_roots(case: NativeAcceptance) -> None:
    """Slice R2: a read-only scene's LUT inside a read root becomes a resource of the import;
    one outside every root refuses the import as forbidden_dependency."""
    document = case.create()
    lut = _import(case, document, "lut", _write(case.inputs / "r2.cube", cube_text(3, warm)))
    _lut_over_card(case, document, lut["resource_id"])
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "r2-source"))
    scene = Path(saved["package_directory"]) / "scene.tnz"
    opened, plan = _read_only_plan(case, scene)
    case.assertTrue(plan["importable"], plan)
    case.assertNotIn("fx_not_admitted", [loss["kind"] for loss in plan["losses"]])
    job = case.success(
        "scene.import_editable", case.write_params(None, _import_request(opened, plan))
    )
    case.assertEqual(case.wait_job(job["job_id"])["status"], "completed")
    imported = case.mutate("scene.open", None, import_job_id=job["job_id"])["document_id"]
    rows = case.success("resource.list", {"document_id": imported, "verify": True})["resources"]
    case.assertEqual([(row["sha256"], row["status"]) for row in rows], [(lut["sha256"], "ok")])
    case.assertEqual(len(rows[0]["users"]), 1)
    outside = case.inputs / "r2-outside"
    shutil.copytree(scene.parent, outside)
    text = (outside / "scene.tnz").read_text()
    stored = f"$scenefolder/resources/{lut['sha256']}.cube"
    case.assertIn(stored, text)
    (outside / "scene.tnz").write_text(
        text.replace(stored, "/groundzero-outside-every-root/x.cube")
    )
    blocked_doc, blocked = _read_only_plan(case, outside / "scene.tnz")
    case.assertFalse(blocked["importable"])
    case.assertEqual([item["kind"] for item in blocked["blockers"]], ["forbidden_dependency"])
    request = case.write_params(None, _import_request(blocked_doc, blocked))
    case.assertEqual(case.failure("scene.import_editable", request)["code"], "forbidden_dependency")
