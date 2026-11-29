"""Qualify the W8 exit items on the FX tools: determinism, provenance, admission and recipes.

The cases hold what the effect families do not each prove: a render is the same twice and
after a reopen, a render job names the native version, replay class and seeds of every effect
it ran (version-3 types, macro members and read-only scenes too), a read-only scene holding
an effect of the newer admission classes is blocked by the rule the class carries, and a
recipe run on a source that reaches nothing says so. An expression key on an effect parameter
is refused by name, and a read-only scene that holds one renders natively (W8 decision 4).
"""

from __future__ import annotations

import base64
import re
from collections.abc import Callable
from pathlib import Path
from typing import TYPE_CHECKING, Any

import mcp_fx_authoring_cases as fx
from mcp_case import acceptance_case
from mcp_png import Pixel, decode_png
from mcp_recipe_run import RecipeRun, recipe_inputs, run_step, run_steps, substitute
from mcp_scene_access_cases import (
    _admitted,
    _variant,
    discard,
    kept_base_package,
    open_scene,
    with_effect,
)
from mcp_studio_palette_cases import call

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

FRAMES = (0, 6, 12)
PROVENANCE_KEYS = {"fx_id", "type", "native_fx_version", "replay_class", "seeds"}


def _frame_hashes(case: NativeAcceptance, document: str) -> tuple[str, dict[int, str]]:
    """Submit one three-frame job; return its id and the artifact SHA-256 of each frame."""
    job = case.mutate(
        "render.submit", document, start_frame=0, end_frame=12, step=6, width=32, height=32
    )
    status = case.wait_job(job["job_id"])
    case.assertEqual(status["status"], "completed", status)
    case.assertTrue(status["writers_closed"])
    artifacts = case.success("job.result", {"job_id": job["job_id"]})["artifacts"]
    case.assertEqual([artifact["frame"] for artifact in artifacts], list(FRAMES))
    return job["job_id"], {artifact["frame"]: artifact["sha256"] for artifact in artifacts}


@acceptance_case
def render_twice_equal_and_reopen_equal(case: NativeAcceptance) -> None:
    """Render a keyed three-frame job twice and again after a reopen: equal artifacts per frame."""
    document, _artwork, blur = fx._blur_fixture(case)
    for frame, value in ((0, 0), (12, 8)):
        case.mutate(
            "fx.parameter.set_key",
            document,
            fx_id=blur,
            parameter="value",
            frame=frame,
            value=value,
        )
    first_job, first = _frame_hashes(case, document)
    second_job, second = _frame_hashes(case, document)
    case.assertNotEqual(first_job, second_job)
    case.assertEqual(len(set(first.values())), len(FRAMES), "the keyed frames must differ")
    case.assertEqual(second, first)
    restored, _names = fx._reopen(case, document)
    _job, reopened = _frame_hashes(case, restored)
    case.assertEqual(reopened, first)
    fx._close_worker(case)


def _preview(case: NativeAcceptance, document: str) -> tuple[dict[str, Any], list[Pixel]]:
    """Render frame 0; return the finished job and its pixels (any document, read-only too)."""
    job = case.mutate("render.preview", document, frame=0, width=32, height=32)
    status = case.wait_job(job["job_id"])
    case.assertEqual(status["status"], "completed", status)
    artifacts = case.success("job.result", {"job_id": job["job_id"]})["artifacts"]
    case.assertEqual(len(artifacts), 1)
    image = case.success("artifact.read", {"artifact_id": artifacts[0]["artifact_id"]})
    _width, _height, pixels = decode_png(base64.b64decode(image["image"]["data"], validate=True))
    return status, pixels


def _connect_first(
    case: NativeAcceptance, document: str, effect: dict[str, Any], source: str
) -> str:
    """Connect `source` to the first port of a created effect; return the effect's id."""
    port = effect["ports"][0]["name"]
    case.mutate("fx.connect", document, fx_id=effect["fx_id"], port=port, source_fx_id=source)
    return effect["fx_id"]


def _graded_scene(case: NativeAcceptance) -> tuple[str, dict[str, str]]:
    """A colour card through Bloom and Adjust Exposure (native version 3 both) to the output."""
    document = fx._scene(case)
    card = case.mutate("fx.create", document, type="colorCardFx", frame_count=13)
    bloom = case.mutate("fx.create", document, type="STD_iwa_BloomFx")
    bloom_id = _connect_first(case, document, bloom, card["fx_id"])
    exposure = case.mutate("fx.create", document, type="STD_iwa_AdjustExposureFx")
    exposure_id = _connect_first(case, document, exposure, bloom_id)
    fx._output(case, document, exposure_id)
    return document, {"card": card["fx_id"], "bloom": bloom_id, "exposure": exposure_id}


def _versions(case: NativeAcceptance) -> dict[str, int]:
    catalog = case.fx_catalog(full=True)
    return {entry["type"]: entry["native_fx_version"] for entry in catalog["effects"]}


def _plain(row: dict[str, Any]) -> tuple[Any, ...]:
    return (row["type"], row["native_fx_version"], row["replay_class"], row["seeds"])


@acceptance_case
def fx_provenance_names_versions_and_macro_members(case: NativeAcceptance) -> None:
    """A render job records version, replay class and seeds per effect, a macro's members too."""
    versions = _versions(case)
    document, ids = _graded_scene(case)
    job = case.mutate("render.preview", document, frame=0, width=32, height=32)
    rows = {row["fx_id"]: row for row in job["fx_provenance"]}
    case.assertEqual(len(rows), len(job["fx_provenance"]), "one row per effect")
    for name, expected in (("bloom", "STD_iwa_BloomFx"), ("exposure", "STD_iwa_AdjustExposureFx")):
        row = rows[ids[name]]
        case.assertEqual(set(row), PROVENANCE_KEYS, row)
        case.assertEqual((row["type"], row["native_fx_version"]), (expected, 3))
        case.assertEqual((row["replay_class"], row["seeds"]), ("stateless", {}))
    case.assertIn("colorCardFx", {row["type"] for row in rows.values()})
    case.assertEqual(case.wait_job(job["job_id"])["fx_provenance"], job["fx_provenance"])
    blur = case.mutate("fx.create", document, type="STD_blurFx")
    blur_id = _connect_first(case, document, blur, ids["exposure"])
    glow = case.mutate("fx.create", document, type="STD_glowFx")
    glow_id = _connect_first(case, document, glow, blur_id)
    fx._output(case, document, glow_id)
    grouped = case.mutate("fx.macro.create", document, fx_ids=[blur_id, glow_id], name="Soft")
    macro = grouped["node"]["fx_id"]
    keys = {item["source_fx_id"]: item["member_key"] for item in grouped["member_mapping"]}
    fx._output(case, document, macro)
    job = case.mutate("render.preview", document, frame=0, width=32, height=32)
    members = {row["member_key"]: row for row in job["fx_provenance"] if "member_key" in row}
    case.assertEqual(set(members), {keys[blur_id], keys[glow_id]})
    for source, kind in ((blur_id, "STD_blurFx"), (glow_id, "STD_glowFx")):
        row = members[keys[source]]
        case.assertEqual(set(row), PROVENANCE_KEYS | {"member_key"}, row)
        case.assertEqual((row["fx_id"], row["type"]), (macro, kind))
        case.assertEqual(row["native_fx_version"], versions[kind])
        case.assertEqual((row["replay_class"], row["seeds"]), ("stateless", {}))
    case.assertFalse({blur_id, glow_id} & {row["fx_id"] for row in job["fx_provenance"]})
    fx._close_worker(case)


def _read_only_copy(
    case: NativeAcceptance,
    document: str,
    name: str,
    edit: Callable[[str], str] | None = None,
) -> dict[str, Any]:
    """Save a copy of the document, optionally rewrite its scene text, open it read-only."""
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    text = (Path(saved["package_directory"]) / "scene.tnz").read_text(encoding="utf-8")
    folder = case.inputs / name
    folder.mkdir(parents=True, exist_ok=True)
    scene = folder / "scene.tnz"
    scene.write_text(edit(text) if edit else text, encoding="utf-8")
    opened = case.mutate("scene.open_read_only", None, path=str(scene), project_id="standalone")
    case.revisions[opened["document_id"]] = opened["revision"]
    return opened


@acceptance_case
def fx_provenance_survives_a_read_only_render(case: NativeAcceptance) -> None:
    """A read-only scene's render records the same provenance as the editable scene's."""
    document, _ids = _graded_scene(case)
    editable, _pixels = _preview(case, document)
    opened = _read_only_copy(case, document, "provenance-read-only")
    read_only = opened["document_id"]
    graph = case.success("fx.graph", {"document_id": read_only})
    present = {node["fx_id"] for node in graph["effects"]}
    status, _pixels = _preview(case, read_only)
    case.assertTrue(status["fx_provenance"], "a read-only render must record its effects")
    case.assertTrue({row["fx_id"] for row in status["fx_provenance"]} <= present)
    case.assertEqual(
        sorted(map(repr, map(_plain, status["fx_provenance"]))),
        sorted(map(repr, map(_plain, editable["fx_provenance"]))),
    )
    fx._close_worker(case)


@acceptance_case
def recipe_on_an_unconnected_source_is_diagnosed(case: NativeAcceptance) -> None:
    """A recipe run on a source that reaches no level leaves a diagnostic: not clean, not hidden."""
    listed = case.success("fx.recipe.list", {"recipe_id": "palette-recolor"})["recipes"]
    case.assertEqual(len(listed), 1)
    document = fx._scene(case)
    source = case.mutate("fx.create", document, type="STD_blurFx", name="Open source")
    case.assertTrue(all(not port["connected"] for port in source["ports"]))
    inputs = recipe_inputs(listed[0], {"document_id": document, "source_fx_id": source["fx_id"]})
    run = run_steps(case, listed[0], inputs)
    recolor = run.results["recolor"]["fx_id"]
    node = fx._node(case, document, recolor)
    codes = [item["code"] for item in node["diagnostics"]]
    case.assertEqual(codes, ["TOONZ_LEVEL_SOURCE_REQUIRED"], node["diagnostics"])
    clean = [check for check in listed[0]["checks"] if check["kind"] == "diagnostics_clean"]
    case.assertEqual(len(clean), 1, "the recipe must check that its effects are diagnosis-free")
    gone = case.mutate("fx.create", document, type="STD_blurFx", name="Deleted source")["fx_id"]
    case.mutate("fx.delete", document, fx_id=gone)
    stale = recipe_inputs(listed[0], {"document_id": document, "source_fx_id": gone})
    refused = RecipeRun(listed[0], stale)
    for step in listed[0]["steps"][:2]:
        run_step(case, refused, step)
    connect = listed[0]["steps"][2]
    arguments = substitute(connect["arguments"], refused.inputs, refused.results)
    failure = case.failure(
        connect["tool"], case.write_params(arguments.pop("document_id"), arguments)
    )
    case.assertEqual(failure["code"], "invalid_handle", failure)
    fx._close_worker(case)


ADMISSION_EFFECTS = {
    # name -> (type, blocker "reason/rule" when connected, blocker when only present or "")
    "seexpr_color": ("STD_seexprColorFx", "external_code/anywhere", "external_code/anywhere"),
    "seexpr_generator": (
        "STD_seexprGeneratorFx",
        "external_code/anywhere",
        "external_code/anywhere",
    ),
    "lut": ("STD_lut3DBakeFx", "file_resource/anywhere", "file_resource/anywhere"),
    "exr_aov": ("STD_openExrAovFx", "file_resource/anywhere", "file_resource/anywhere"),
    "glb_model": ("STD_glbModelFx", "file_resource/anywhere", "file_resource/anywhere"),
    "seexpr_attribute": ("STD_seexprAttributeFx", "unsupported_fx/rendered", ""),
}


@acceptance_case
def read_only_admission_covers_the_newer_fx_classes(case: NativeAcceptance) -> None:
    """Procedure and file-reading effects block a read-only scene anywhere; others only when
    rendered. The scene opens, is inspectable and never reads the file or runs the program."""
    base = kept_base_package(case)
    text = (base / "scene.tnz").read_text()
    worker = case.worker
    identifier = 4100
    for name, (kind, connected, present) in ADMISSION_EFFECTS.items():
        identifier += 1
        node = f"<{kind} id='{identifier}'> <name> {name} </name> </{kind}>"
        reference = f"<{kind} id='{identifier}'/>"
        for label, scene, blocker in (
            ("connected", with_effect(text, node, reference), connected),
            ("present", with_effect(text, node), present or None),
        ):
            opened = open_scene(
                case, worker, _variant(case, base, f"{name}-{label}", scene), "standalone"
            )
            # The checks run in order: a connected EXR AOV that names no resource fails
            # fx_extent before the admission check blocks the scene.
            exr = kind == "STD_openExrAovFx" and label == "connected"
            refusal = "fx_preflight_failed" if exr else "render_blocked"
            _admitted(case, opened, f"{name}/{label}", blocker, refusal)
            graph = call(case, worker, "fx.graph", {"document_id": opened["document_id"]})
            case.assertIn(kind, {effect["type"] for effect in graph["effects"]}, name)
            discard(case, worker, opened["document_id"])
    fx._close_worker(case)


def _expression_scene(case: NativeAcceptance) -> str:
    """A radial gradient through a blur of 2 to the output; the only animated parameter later."""
    document = fx._scene(case)
    disk = case.mutate("fx.create", document, type="STD_radialGradientFx", frame_count=13)
    for name, value in (("period", 6), ("innerperiod", 1)):
        case.mutate("fx.parameter.set", document, fx_id=disk["fx_id"], parameter=name, value=value)
    blur = case.mutate("fx.create", document, type="STD_blurFx")
    blur_id = _connect_first(case, document, blur, disk["fx_id"])
    case.mutate("fx.parameter.set", document, fx_id=blur_id, parameter="value", value=2)
    fx._output(case, document, blur_id)
    return document


def _with_expression_key(text: str) -> str:
    """Give the blur's `value` one native expression key, as an older scene file could."""
    pattern = r"(<STD_blurFx id='\d+'>\s*<params>\s*<value>\s*<default>[^<]*</default>)"
    keyed, count = re.subn(pattern, r'\1 <keyframes> <Ex> 0 "2" default </Ex> </keyframes>', text)
    if count != 1:
        raise AssertionError("the saved scene does not hold the blur's value as expected")
    return keyed


@acceptance_case
def fx_parameter_expressions_are_refused_and_read_only_renders(case: NativeAcceptance) -> None:
    """W8 decision 4: no expression key on an effect parameter; a scene holding one renders."""
    document = _expression_scene(case)
    graph = case.success("fx.graph", {"document_id": document})
    blur = next(node["fx_id"] for node in graph["effects"] if node["type"] == "STD_blurFx")
    revision = case.revisions[document]
    keys = [
        {"frame": 0, "interpolation": "expression", "expression": {"text": "1", "unit": "mm"}},
        {"frame": 24, "value": 0, "interpolation": "linear"},
    ]
    error = case.failure(
        "animation.set_keys",
        case.write_params(
            document,
            {"fx_id": blur, "channel": "value", "unit": "native_fxLength", "keys": keys},
        ),
    )
    case.assertEqual(error["code"], "unsupported_interpolation", error)
    case.assertEqual(error["details"]["reason"], "expression_target", error)
    case.assertEqual(case.success("scene.summary", {"document_id": document})["revision"], revision)
    _status, editable = _preview(case, document)
    opened = _read_only_copy(case, document, "expression-read-only", _with_expression_key)
    case.assertTrue(opened["render"]["renderable"], opened["render"])
    status, rendered = _preview(case, opened["document_id"])
    case.assertEqual(len(rendered), len(editable))
    case.assertTrue(any(pixel[3] for pixel in rendered), "the expression scene rendered empty")
    case.assertTrue(any(row["type"] == "STD_blurFx" for row in status["fx_provenance"]))
    fx._close_worker(case)
