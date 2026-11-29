"""SeExpr procedures (contract w8-procedures, slice S6): fx.seexpr.inspect, .validate and .apply.

A SeExpr effect holds a program, a JSON document the worker admits under procedure policy 1:
interpreter only, a pinned function registry, bounded sizes, no console output, no string control
that names a file. `fx.seexpr.validate` runs exactly apply's checks without storing anything; an
`apply` that is refused leaves the program and the revision as they were; a read-only scene's
program is blocked from rendering but still readable; a render that spends more steps than its
frame budget, or whose program gives a nonfinite colour or samples beyond its radius, ends as
`expression_failed` with the effect, the channel and the cause.
"""

from __future__ import annotations

import base64
import json
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_png import decode_png

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DEFAULT_PROGRAM = ("[$u,$v,0.5]", "1")


def _program(rgb: str, alpha: str = "1", controls: list | None = None, **extra: Any) -> str:
    """A document's text the way the worker stores it: compact JSON with sorted keys."""
    document = {"version": 1, "rgb": rgb, "alpha": alpha, "controls": controls or [], **extra}
    return json.dumps(document, separators=(",", ":"), sort_keys=True)


def _same_program(case: NativeAcceptance, stored: str, draft: str) -> None:
    """The effect stores a draft in its canonical form (engine, policy and registry fields added,
    removed controls archived): compare the program and the control ids the draft states."""
    kept, given = json.loads(stored), json.loads(draft)
    case.assertEqual((kept["rgb"], kept["alpha"]), (given["rgb"], given["alpha"]))
    case.assertEqual(
        [control["id"] for control in kept["controls"]],
        [control["id"] for control in given["controls"]],
    )


def _scene(case: NativeAcceptance) -> str:
    return case.create("Procedures")


def _generator(case: NativeAcceptance, document: str, **extra: Any) -> str:
    return case.mutate("fx.create", document, type="STD_seexprGeneratorFx", frame_count=4, **extra)[
        "fx_id"
    ]


def _inspect(case: NativeAcceptance, document: str, effect: str) -> dict[str, Any]:
    return case.success("fx.seexpr.inspect", {"document_id": document, "fx_id": effect})


def _apply_params(
    case: NativeAcceptance, document: str, effect: str, draft: str, sha: str | None = None
) -> dict[str, Any]:
    sha = sha or _inspect(case, document, effect)["document_sha256"]
    return case.write_params(
        document, {"fx_id": effect, "expected_source_sha256": sha, "draft": draft}
    )


def _apply(case: NativeAcceptance, document: str, effect: str, draft: str) -> dict[str, Any]:
    result = case.success("fx.seexpr.apply", _apply_params(case, document, effect, draft))
    case.revisions[document] = result["revision"]
    return result


def _refused(case: NativeAcceptance, document: str, effect: str, draft: str) -> dict[str, Any]:
    """Refuse an apply; the program and the revision stay as they were."""
    before = _inspect(case, document, effect)
    revision = case.revisions[document]
    error = case.failure("fx.seexpr.apply", _apply_params(case, document, effect, draft))
    case.assertEqual(_inspect(case, document, effect)["document_sha256"], before["document_sha256"])
    case.assertEqual(case.success("scene.summary", {"document_id": document})["revision"], revision)
    return error


def _parameters(case: NativeAcceptance, document: str, effect: str) -> dict[str, dict[str, Any]]:
    result = case.success("fx.parameter.get", {"document_id": document, "fx_id": effect})
    return {row["name"]: row for row in result["parameters"]}


def _render_status(case: NativeAcceptance, document: str) -> dict[str, Any]:
    """Preview frame 0 and return the finished job's status."""
    job = case.mutate("render.preview", document, frame=0, width=32, height=32)
    return case.wait_job(job["job_id"])


def _fail_render(case: NativeAcceptance, document: str) -> dict[str, Any]:
    """Preview frame 0 and return the failed job's failure."""
    status = _render_status(case, document)
    case.assertEqual(status["status"], "failed", status)
    return status["failure"]


def _fan_out(depth: int) -> str:
    """Function definitions whose call f<depth>(x) evaluates its leaf 2**depth times."""
    levels = ["def FLOAT f0(FLOAT a){a*0.5}"]
    levels += [f"def FLOAT f{n}(FLOAT a){{f{n - 1}(a)+f{n - 1}(a)}}" for n in range(1, depth + 1)]
    return " ".join(levels)


@acceptance_case(shared_worker=True)
def preset_of_another_program_is_refused_and_the_effect_kept(case: NativeAcceptance) -> None:
    """W7SE-1: a preset saved with program A does not apply to an effect holding program B.

    A SeExpr effect's parameters follow its program, so the two effects have different parameter
    counts; copying one container into the other would run past the shorter one. The apply is
    refused with `INCOMPATIBLE_PRESET` before anything is copied, the program, parameters and
    revision stay as they were, and the same preset still applies to an effect that holds
    program A.
    """
    document = _scene(case)
    gain = {"id": "gain", "name": "gain", "type": "scalar", "value": 0.5, "min": 0, "max": 1}
    bias = {"id": "bias", "name": "bias", "type": "scalar", "value": 0.25, "min": 0, "max": 1}
    one, two = [gain], [gain, bias]
    source = _generator(case, document)
    _apply(case, document, source, _program("[$u * gain, $v, 0.5]", "1", one))
    saved = case.mutate(
        "fx.preset.save", document, fx_id=source, directory=str(case.workspace / "program-a")
    )
    other = _generator(case, document)
    _apply(case, document, other, _program("[$u * gain, $v * bias, 0.5]", "1", two))
    before = (_inspect(case, document, other), _parameters(case, document, other))
    revision = case.revisions[document]
    params = case.write_params(document, {"fx_id": other, "directory": saved["preset_directory"]})
    error = case.failure("fx.preset.apply", params)
    case.assertEqual(error["code"], "INCOMPATIBLE_PRESET", error)
    after = (_inspect(case, document, other), _parameters(case, document, other))
    case.assertEqual(after, before)
    summary = case.success("scene.summary", {"document_id": document})
    case.assertEqual(summary["revision"], revision)
    same = _generator(case, document)
    _apply(case, document, same, _program("[$u * gain, $v, 0.5]", "1", one))
    case.mutate("fx.preset.apply", document, fx_id=same, directory=saved["preset_directory"])


@acceptance_case(shared_worker=True)
def invalid_draft_keeps_source_and_revision(case: NativeAcceptance) -> None:
    """FXR-14 #1 and F1: a draft that fails the policy changes neither the program nor the revision,
    and validate reports it with positions without changing anything."""
    document = _scene(case)
    effect = _generator(case, document)
    before = _inspect(case, document, effect)
    stored = json.loads(before["document_text"])
    case.assertEqual((stored["rgb"], stored["alpha"], stored["controls"]), (*DEFAULT_PROGRAM, []))
    broken = _program("[1,\n  broken(")
    report = case.success(
        "fx.seexpr.validate", {"document_id": document, "fx_id": effect, "draft": broken}
    )
    case.assertFalse(report["valid"])
    first = report["diagnostics"][0]
    case.assertEqual(first["field"], "rgb")
    case.assertGreaterEqual(first["line"], 1)
    case.assertGreaterEqual(first["begin"], 0)
    case.assertEqual(report["samples"], [])
    error = _refused(case, document, effect, broken)
    case.assertEqual(error["code"], "INVALID_DOCUMENT")
    case.assertEqual(error["details"]["diagnostics"][0]["field"], "rgb")
    stale = case.write_params(
        document,
        {"fx_id": effect, "expected_source_sha256": "0" * 64, "draft": _program("[0,1,0]")},
    )
    case.assertEqual(case.failure("fx.seexpr.apply", stale)["code"], "DOCUMENT_CHANGED")
    good = _program("[$v,$u,0.5]")
    sampled = case.success(
        "fx.seexpr.validate",
        {"document_id": document, "fx_id": effect, "draft": good, "sample_frames": [0, 3]},
    )
    case.assertTrue(sampled["valid"])
    case.assertEqual([sample["frame"] for sample in sampled["samples"]], [0, 3])
    case.assertEqual(sampled["samples"][0]["rgb"], [0.5, 0.5, 0.5])
    case.assertEqual(
        case.revisions[document],
        case.success("scene.summary", {"document_id": document})["revision"],
    )
    applied = _apply(case, document, effect, good)
    _same_program(case, _inspect(case, document, effect)["document_text"], good)
    stored = _inspect(case, document, effect)["document_sha256"]
    case.assertEqual(applied["document_sha256"], stored)
    case.assertIsNotNone(applied["graph_delta"])


@acceptance_case(shared_worker=True)
def controls_keep_keys_across_rename_reorder_archive(case: NativeAcceptance) -> None:
    """FXR-14 #2 (narrowed by D-SE-8): a control keeps its keys when it is renamed, reordered or
    archived and brought back; a changed type needs a new id."""
    document = _scene(case)
    effect = _generator(case, document)
    gain = {"id": "gain", "name": "gain", "type": "scalar", "value": 1, "min": 0, "max": 4}
    other = {"id": "tint", "name": "tint", "type": "scalar", "value": 0.5, "min": 0, "max": 1}
    _apply(case, document, effect, _program("[$u * gain, tint, 0]", "1", [gain, other]))
    case.mutate(
        "fx.parameter.set_key",
        document,
        fx_id=effect,
        parameter="seexprControl_gain__value",
        frame=3,
        value=2,
    )
    keyed = _parameters(case, document, effect)["seexprControl_gain__value"]
    case.assertEqual(keyed["keyframes"], [3.0])
    renamed = {**gain, "name": "level", "label": "Level"}
    reordered = _program("[$u * level, tint, 0]", "1", [other, renamed])
    _apply(case, document, effect, reordered)
    case.assertEqual(
        [row["id"] for row in _inspect(case, document, effect)["controls"]], ["tint", "gain"]
    )
    case.assertEqual(
        _parameters(case, document, effect)["seexprControl_gain__value"]["keyframes"], [3.0]
    )
    archived = _program("[$u, tint, 0]", "1", [other], archive=[renamed])
    _apply(case, document, effect, archived)
    inspected = _inspect(case, document, effect)
    case.assertEqual([row["id"] for row in inspected["archived_controls"]], ["gain"])
    case.assertNotIn("seexprControl_gain__value", _parameters(case, document, effect))
    _apply(case, document, effect, reordered)
    restored = _parameters(case, document, effect)["seexprControl_gain__value"]
    case.assertEqual(restored["keyframes"], [3.0])
    vector = {"id": "gain", "name": "level", "type": "vector", "value": [0, 0, 0]}
    error = _refused(case, document, effect, _program("[1,0,0]", "1", [other, vector]))
    case.assertEqual(error["code"], "INVALID_DOCUMENT")
    successor = {**vector, "id": "gain_xyz"}
    archive = [renamed]
    _apply(case, document, effect, _program("[1,0,0]", "1", [other, successor], archive=archive))


@acceptance_case(shared_worker=True)
def inspect_reports_policy_and_backends(case: NativeAcceptance) -> None:
    """FXR-14 #3: inspect gives the program whole with its SHA-256, the policy, the backends, the
    registry hash and the limits."""
    document = _scene(case)
    effect = _generator(case, document)
    result = _inspect(case, document, effect)
    case.assertEqual(
        (result["version"], result["backend"], result["function_policy"], result["evaluable"]),
        (1, "interpreter", 1, True),
    )
    case.assertTrue(result["admitted"])
    case.assertEqual(len(result["document_sha256"]), 64)
    case.assertEqual(len(result["registry_sha256"]), 64)
    case.assertEqual(result["diagnostics"], [])
    capabilities = result["capabilities"]
    case.assertFalse(capabilities["backends"]["llvm"])
    case.assertTrue(capabilities["backends"]["interpreter"])
    case.assertEqual(sum(len(names) for names in capabilities["builtins"].values()), 99)
    case.assertEqual(capabilities["bounds"]["frame_steps_per_pixel"], 2000)
    case.assertEqual(
        case.success("fx.seexpr.inspect", {"document_id": document, "fx_id": effect})[
            "registry_sha256"
        ],
        result["registry_sha256"],
    )
    card = case.mutate("fx.create", document, type="colorCardFx", frame_count=1)["fx_id"]
    refused = case.failure("fx.seexpr.inspect", {"document_id": document, "fx_id": card})
    case.assertEqual(refused["code"], "UNSUPPORTED_FX")


@acceptance_case(shared_worker=True)
def validate_refuses_other_effects_and_unknown_handles(case: NativeAcceptance) -> None:
    """fx.seexpr.validate names only a SeExpr effect of the document: another effect is
    UNSUPPORTED_FX and an unknown handle invalid_handle, and nothing changes."""
    document = _scene(case)
    _generator(case, document)
    card = case.mutate("fx.create", document, type="colorCardFx", frame_count=1)["fx_id"]
    revision = case.revisions[document]
    draft = _program("[1,0,0]")
    other = case.failure(
        "fx.seexpr.validate", {"document_id": document, "fx_id": card, "draft": draft}
    )
    case.assertEqual(other["code"], "UNSUPPORTED_FX")
    unknown = case.failure(
        "fx.seexpr.validate", {"document_id": document, "fx_id": "fx_missing", "draft": draft}
    )
    case.assertEqual(unknown["code"], "invalid_handle")
    case.assertEqual(case.success("scene.summary", {"document_id": document})["revision"], revision)


@acceptance_case(shared_worker=True)
def llvm_backend_refused(case: NativeAcceptance) -> None:
    """D-SE-2: the interpreter is the only backend, in a build with LLVM too."""
    document = _scene(case)
    effect = _generator(case, document)
    draft = _program("[1,0,0]", backend="llvm")
    error = _refused(case, document, effect, draft)
    case.assertEqual(error["code"], "UNAVAILABLE_BACKEND")
    report = case.success(
        "fx.seexpr.validate", {"document_id": document, "fx_id": effect, "draft": draft}
    )
    case.assertFalse(report["valid"])


@acceptance_case(shared_worker=True)
def printf_refused(case: NativeAcceptance) -> None:
    """D-SE-7: printf fails to compile, a string control naming a file is refused, and a program
    over its size limits is refused as a limit."""
    document = _scene(case)
    effect = _generator(case, document)
    error = _refused(case, document, effect, _program('printf("x"); [1,0,0]'))
    case.assertEqual(error["code"], "INVALID_DOCUMENT")
    path = {
        "id": "pick",
        "name": "pick",
        "type": "string",
        "value": "",
        "annotationType": "file",
    }
    error = _refused(case, document, effect, _program("[1,0,0]", "1", [path]))
    case.assertEqual(error["code"], "INVALID_DOCUMENT")
    error = _refused(case, document, effect, _program("[" + "0," * 40000 + "0,0]"))
    case.assertEqual(error["code"], "RESOURCE_LIMIT")


@acceptance_case(shared_worker=True)
def registry_mismatch_refuses(case: NativeAcceptance) -> None:
    """FXR-14 F2: the worker's registry is the pinned one (the refusing half needs a build with an
    extra function: probe P-SE-4, owed at the W7 close). Inspect names the same digest every read
    and admits the program."""
    document = _scene(case)
    effect = _generator(case, document)
    first = _inspect(case, document, effect)
    second = _inspect(case, document, effect)
    case.assertEqual(first["registry_sha256"], second["registry_sha256"])
    case.assertTrue(first["admitted"])


@acceptance_case(shared_worker=True)
def render_matches_native_hdr_alpha_linear(case: NativeAcceptance) -> None:
    """FXR-14 #4: a program's colour and alpha reach the pixels as the native evaluation gives them
    (the HDR and linear-colour comparison on EXR is probe P-SE-3, owed at the W7 close)."""
    document = _scene(case)
    effect = _generator(case, document)
    case.mutate("fx.terminal.set", document, fx_id=effect, enabled=True)
    case.mutate("fx.parameter.set", document, fx_id=effect, parameter="width", value=32)
    case.mutate("fx.parameter.set", document, fx_id=effect, parameter="height", value=32)
    _apply(case, document, effect, _program("[0.25,0.5,0.75]", "0.5"))
    job = case.mutate("render.preview", document, frame=0, width=32, height=32)
    status = case.wait_job(job["job_id"])
    case.assertEqual(status["status"], "completed", status)
    artifacts = case.success("job.result", {"job_id": job["job_id"]})["artifacts"]
    image = case.success("artifact.read", {"artifact_id": artifacts[0]["artifact_id"]})
    _width, _height, pixels = decode_png(base64.b64decode(image["image"]["data"], validate=True))
    red, green, blue, alpha = pixels[len(pixels) // 2]
    for got, wanted in ((red, 64), (green, 128), (blue, 191), (alpha, 128)):
        case.assertLessEqual(abs(got - wanted), 3, (red, green, blue, alpha))


@acceptance_case(shared_worker=True)
def budget_nonfinite_radius_end_in_expression_failed(case: NativeAcceptance) -> None:
    """FXR-14 F3: a render whose program spends more than 2000 steps a pixel, gives a nonfinite
    colour or samples beyond its radius ends as expression_failed naming the effect, the channel
    and the cause."""
    document = _scene(case)
    effect = _generator(case, document)
    case.mutate("fx.terminal.set", document, fx_id=effect, enabled=True)
    levels = ["def FLOAT f0(FLOAT a){a*0.5}"]
    levels += [f"def FLOAT f{n}(FLOAT a){{f{n - 1}(a)+f{n - 1}(a)}}" for n in range(1, 13)]
    heavy = _program(" ".join(levels) + " [f12($u),0,0]")
    _apply(case, document, effect, heavy)
    failure = _fail_render(case, document)
    case.assertEqual(failure["code"], "expression_failed")
    details = failure["details"]
    case.assertEqual(
        (details["fx_id"], details["channel"], details["cause"]), (effect, "rgb", "frame_budget")
    )
    case.assertIsInstance(details["frame"], int)
    _apply(case, document, effect, _program("[1/($u-$u),0,0]"))
    details = _fail_render(case, document)["details"]
    case.assertEqual((details["fx_id"], details["cause"]), (effect, "nonfinite"))
    case.mutate("fx.delete", document, fx_id=effect)
    color = case.mutate("fx.create", document, type="STD_seexprColorFx")["fx_id"]
    card = case.mutate("fx.create", document, type="colorCardFx", frame_count=4)["fx_id"]
    case.mutate("fx.connect", document, fx_id=color, port="Source", source_fx_id=card)
    case.mutate("fx.terminal.set", document, fx_id=color, enabled=True)
    _apply(case, document, color, _program("sample_rgb(100,0)", "1"))
    details = _fail_render(case, document)["details"]
    case.assertEqual((details["fx_id"], details["cause"]), (color, "sample_radius"))


@acceptance_case(shared_worker=True)
def frame_budget_limits_each_channel_program(case: NativeAcceptance) -> None:
    """W7SE-2 (contract D-SE-3, one step limit per frame and program): an alpha program that
    spends more than its own limit ends the render as frame_budget naming the alpha channel,
    though the colour program beside it spends almost nothing, and the programs that fit one
    limit each render together."""
    document = _scene(case)
    effect = _generator(case, document)
    case.mutate("fx.terminal.set", document, fx_id=effect, enabled=True)
    # The fan-out doubles with each depth, so the first depth whose alpha program alone runs out
    # spends between one and two limits: more than its own, less than the two programs' together.
    status: dict[str, Any] = {}
    depth = 0
    for depth in range(13):
        _apply(case, document, effect, _program("[0,0,0]", f"{_fan_out(depth)} f{depth}($u)"))
        status = _render_status(case, document)
        if status["status"] == "failed":
            break
    case.assertEqual(status["status"], "failed", "no fan-out depth ran out of steps")
    case.assertGreater(depth, 0)
    details = status["failure"]["details"]
    case.assertEqual(status["failure"]["code"], "expression_failed")
    case.assertEqual(
        (details["fx_id"], details["channel"], details["cause"]), (effect, "alpha", "frame_budget")
    )
    # One depth less fits the limit in each program, in both together
    fits = _fan_out(depth - 1)
    both = _program(f"{fits} [f{depth - 1}($u),0,0]", f"{fits} f{depth - 1}($u)")
    _apply(case, document, effect, both)
    case.assertEqual(_render_status(case, document)["status"], "completed")


def _read_only(
    case: NativeAcceptance,
    document: str,
    name: str,
    future: bool = False,
    replace: tuple[str, str] | None = None,
) -> dict[str, Any]:
    """The saved scene of document, opened read-only; `future` first changes the program's
    document version to 2, however the scene file spells the quotes around it, and `replace`
    swaps one text of the scene file (which it must hold) for another."""
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    text = (Path(saved["package_directory"]) / "scene.tnz").read_text(encoding="utf-8")
    if future:
        spellings = ("&quot;version&quot;:1", '\\"version\\":1', '"version":1')
        old = next((spelling for spelling in spellings if spelling in text), "")
        case.assertTrue(old, "the scene file does not hold the program's version")
        text = text.replace(old, old[:-1] + "2")
    if replace:
        case.assertIn(replace[0], text)
        text = text.replace(*replace)
    folder = case.inputs / name
    folder.mkdir(parents=True, exist_ok=True)
    scene = folder / "scene.tnz"
    scene.write_text(text, encoding="utf-8")
    opened = case.mutate("scene.open_read_only", None, path=str(scene), project_id="standalone")
    case.revisions[opened["document_id"]] = opened["revision"]
    return opened


def _node(case: NativeAcceptance, document: str, kind: str) -> str:
    graph = case.success("fx.graph", {"document_id": document})
    return next(entry["fx_id"] for entry in graph["effects"] if entry["type"] == kind)


@acceptance_case(shared_worker=True)
def read_only_scene_blocked_but_inspectable(case: NativeAcceptance) -> None:
    """D-SE-4: a read-only scene's SeExpr effect blocks renders as external code, its program is
    readable, and importing it into an editable document validates and admits the program."""
    document = _scene(case)
    effect = _generator(case, document)
    case.mutate("fx.terminal.set", document, fx_id=effect, enabled=True)
    program = _program("[$v,$u,0.25]")
    _apply(case, document, effect, program)
    opened = _read_only(case, document, "seexpr-readonly")
    read_only = opened["document_id"]
    node = _node(case, read_only, "STD_seexprGeneratorFx")
    shown = case.success("fx.seexpr.inspect", {"document_id": read_only, "fx_id": node})
    _same_program(case, shown["document_text"], program)
    case.assertEqual(shown["read_only_render"], "blocked_external_code")
    case.assertFalse(shown["admitted"])
    blocked = case.failure(
        "render.preview", case.write_params(read_only, {"frame": 0, "width": 32, "height": 32})
    )
    case.assertEqual(blocked["code"], "render_blocked", blocked)
    plan = case.success("scene.import_plan", {"document_id": read_only})
    case.assertNotIn("fx_not_admitted", [loss["kind"] for loss in plan["losses"]])
    request = {
        "document_id": read_only,
        "expected_revision": opened["revision"],
        "plan_digest": plan["plan_digest"],
        "accept_losses": [],
    }
    job = case.success("scene.import_editable", case.write_params(None, request))
    case.assertEqual(case.wait_job(job["job_id"])["status"], "completed")
    imported = case.mutate("scene.open", None, import_job_id=job["job_id"])["document_id"]
    copy = _node(case, imported, "STD_seexprGeneratorFx")
    case.assertTrue(_inspect(case, imported, copy)["admitted"])
    _same_program(case, _inspect(case, imported, copy)["document_text"], program)


@acceptance_case(shared_worker=True)
def unknown_version_repairable_not_evaluable(case: NativeAcceptance) -> None:
    """FXR-14 #5: a document of a version this build cannot run is kept as it is and shown, not
    evaluable, and an import keeps it as written instead of dropping its effect (the repair is
    shown by seexpr_refusal_cases)."""
    document = _scene(case)
    _generator(case, document)
    opened = _read_only(case, document, "seexpr-future", future=True)
    read_only = opened["document_id"]
    node = _node(case, read_only, "STD_seexprGeneratorFx")
    shown = case.success("fx.seexpr.inspect", {"document_id": read_only, "fx_id": node})
    case.assertEqual(shown["version"], 2)
    case.assertFalse(shown["evaluable"])
    case.assertFalse(shown["admitted"])
    case.assertTrue(shown["diagnostics"])
    plan = case.success("scene.import_plan", {"document_id": read_only})
    case.assertNotIn("fx_not_admitted", [loss["kind"] for loss in plan["losses"]])


@acceptance_case(shared_worker=True)
def duplicate_rebuilds_controls_not_macro(case: NativeAcceptance) -> None:
    """FXR-14 F4: a duplicate holds the same program with its controls rebuilt, with independent
    values, and a macro refuses SeExpr effects; the program and its controls persist through a
    saved package and a reopen."""
    document = _scene(case)
    effect = _generator(case, document)
    control = {"id": "gain", "name": "gain", "type": "scalar", "value": 1, "min": 0, "max": 4}
    program = _program("[$u * gain, 0, 0]", "1", [control])
    _apply(case, document, effect, program)
    stored = _inspect(case, document, effect)["document_text"]
    copy = case.mutate("fx.duplicate", document, fx_id=effect, name="Twin", frame_count=4)
    twin = copy["fx_id"]
    case.assertNotEqual(twin, effect)
    case.assertEqual(_inspect(case, document, twin)["document_text"], stored)
    case.mutate(
        "fx.parameter.set",
        document,
        fx_id=twin,
        parameter="seexprControl_gain__value",
        value=3,
    )
    values = [
        _parameters(case, document, fx)["seexprControl_gain__value"]["value"]
        for fx in (effect, twin)
    ]
    case.assertEqual(values, [1, 3])
    macro = case.write_params(document, {"fx_ids": [effect, twin], "name": "Pair"})
    case.assertEqual(case.failure("fx.macro.create", macro)["code"], "INVALID_MACRO")
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "seexpr-pkg"))
    case.mutate("scene.discard", document)
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    names = {
        node["name"]: node["fx_id"]
        for node in case.success("fx.graph", {"document_id": reopened})["effects"]
    }
    case.assertEqual(_inspect(case, reopened, names["Twin"])["document_text"], stored)
    kept = _parameters(case, reopened, names["Twin"])["seexprControl_gain__value"]
    case.assertEqual(kept["value"], 3)
    case.mutate("fx.delete", reopened, fx_id=names["Twin"])


@acceptance_case(shared_worker=True)
def procedural_texture_recipe_builds_a_texture(case: NativeAcceptance) -> None:
    """The procedural-texture recipe's steps, run by hand, give a generator whose program is the
    recipe's default and whose frame renders."""
    recipes = case.success("fx.recipe.list", {"recipe_id": "procedural-texture"})["recipes"]
    case.assertEqual(len(recipes), 1)
    recipe = recipes[0]
    case.assertTrue(recipe["available"])
    program = next(item for item in recipe["inputs"] if item["name"] == "program")
    draft = program["schema"]["default"]
    document = _scene(case)
    effect = _generator(case, document, name="Procedural texture")
    case.mutate("fx.terminal.set", document, fx_id=effect, enabled=True)
    _apply(case, document, effect, draft)
    case.mutate("fx.parameter.set", document, fx_id=effect, parameter="seed", value=3)
    job = case.mutate("render.preview", document, frame=0, width=32, height=32)
    case.assertEqual(case.wait_job(job["job_id"])["status"], "completed")
    provenance = case.success("job.status", {"job_id": job["job_id"]})["fx_provenance"]
    row = next(entry for entry in provenance if entry["fx_id"] == effect)
    case.assertEqual(row["function_policy"], 1)
    case.assertEqual(len(row["document_sha256"]), 64)
    case.assertEqual(row["seeds"], {"seed": 3})
