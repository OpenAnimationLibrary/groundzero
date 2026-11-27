"""SeExpr program refusals and repairs (contract w8-procedures, slice S6, W7 close).

Each case drives a refusal the native code enforces and shows what stays as it was: the
program, its revision and the keys of its controls. The detached worker keeps no undo, so the
inverse of an apply is the earlier program applied again.
"""

from __future__ import annotations

import hashlib
import json
import os
import re
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_seexpr_cases import (
    _apply,
    _generator,
    _inspect,
    _node,
    _parameters,
    _program,
    _read_only,
    _refused,
    _same_program,
    _scene,
)
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

GAIN_KEY = "seexprControl_gain__value"
EXTRA_FUNCTION = "GROUNDZERO_TEST_SEEXPR_EXTRA_FUNCTION"
ACTIVE_LIMIT = 128
STORED_LIMIT = 512
GENERATOR_TYPE = "STD_seexprGeneratorFx"
SEEXPR_TYPES = [GENERATOR_TYPE, "STD_seexprColorFx"]


def _gain() -> dict[str, Any]:
    return {
        "id": "gain",
        "name": "gain",
        "type": "scalar",
        "value": 1,
        "min": 0,
        "max": 4,
    }


def _controls(count: int, prefix: str) -> list[dict[str, Any]]:
    return [
        {
            "id": f"{prefix}{number}",
            "name": f"{prefix}{number}",
            "type": "scalar",
            "value": 0,
        }
        for number in range(count)
    ]


def _control_rows(case: NativeAcceptance, document: str, effect: str) -> dict[str, Any]:
    """The rows of the effect's control parameters, by name."""
    rows = _parameters(case, document, effect)
    return {name: row for name, row in rows.items() if name.startswith("seexprControl_")}


def _changed_registry_worker(case: NativeAcceptance, function: str) -> None:
    """Replace the case's worker with a test build told to hold one more function in its SeExpr
    registry (the test hook of automation_fx_seexpr.cpp), on the same workspace and inputs."""
    case.worker.close()
    os.environ[EXTRA_FUNCTION] = function
    try:
        case.worker = Worker(
            case.executable,
            case.workspace,
            case.inputs,
            case.directory / "registry.stderr.log",
        )
        case.worker.call("automation.capabilities", {})
    finally:
        del os.environ[EXTRA_FUNCTION]
    case.addCleanup(case.worker.close)


def _validate(case: NativeAcceptance, document: str, effect: str, draft: str) -> dict[str, Any]:
    return case.success(
        "fx.seexpr.validate", {"document_id": document, "fx_id": effect, "draft": draft}
    )


@acceptance_case(shared_worker=True)
def refused_draft_keeps_keys_and_the_earlier_draft_is_the_inverse(
    case: NativeAcceptance,
) -> None:
    """FXR-14 #1: a refused draft leaves a control's keys and values as they were. The worker
    keeps no undo and no tool offers one, so the inverse of an apply is the earlier program
    applied again, which keeps the keys too."""
    tools = {tool["name"]: tool for tool in case.capabilities()["tools"]}
    case.assertEqual(tools["fx.seexpr.apply"]["effects"]["undo"], "none")
    case.assertEqual(tools["fx.seexpr.apply"]["effects"]["rollback"], "never_claimed")
    undo_tools = [name for name in tools if re.search(r"(^|\.)(undo|redo)(\.|$)", name)]
    case.assertEqual(undo_tools, [])
    document = _scene(case)
    effect = _generator(case, document)
    _apply(case, document, effect, _program("[$u * gain, 0, 0]", "1", [_gain()]))
    case.mutate(
        "fx.parameter.set_key",
        document,
        fx_id=effect,
        parameter=GAIN_KEY,
        frame=3,
        value=2,
    )
    first = _inspect(case, document, effect)
    keys = _control_rows(case, document, effect)
    case.assertEqual(keys[GAIN_KEY]["keyframes"], [3.0])
    error = _refused(case, document, effect, _program("[1,\n  broken(", "1", []))
    case.assertEqual(error["code"], "INVALID_DOCUMENT")
    case.assertEqual(_control_rows(case, document, effect), keys)
    _apply(case, document, effect, _program("[$v * gain, 0, 0]", "1", [_gain()]))
    applied = case.revisions[document]
    changed = _inspect(case, document, effect)
    case.assertNotEqual(changed["document_sha256"], first["document_sha256"])
    case.assertEqual(_control_rows(case, document, effect)[GAIN_KEY]["keyframes"], [3.0])
    _apply(case, document, effect, first["document_text"])
    case.assertNotEqual(case.revisions[document], applied)
    _same_program(case, _inspect(case, document, effect)["document_text"], first["document_text"])
    case.assertEqual(_control_rows(case, document, effect), keys)


@acceptance_case(shared_worker=True)
def duplicate_control_ids_and_control_limits_are_refused(
    case: NativeAcceptance,
) -> None:
    """FXR-14 F1: two controls with one id (active or archived), two active controls with one
    variable name, a reserved name, 129 active controls and 513 stored controls are each
    refused with the program and the revision unchanged; 128 active and 512 stored pass."""
    document = _scene(case)
    effect = _generator(case, document)
    gain = _gain()
    program = "[gain, 0, 0]"
    refusals = {
        "two active controls share an id": (
            _program(program, "1", [gain, {**gain, "name": "other"}]),
            "duplicate control ID",
        ),
        "an archived control repeats an active id": (
            _program(program, "1", [gain], archive=[{**gain, "name": "old"}]),
            "duplicate control ID",
        ),
        "two active controls share a variable": (
            _program(program, "1", [gain, {**gain, "id": "second"}]),
            "duplicate or reserved control variable",
        ),
        "a control takes a reserved variable": (
            _program(program, "1", [gain, {**gain, "id": "clock", "name": "frame"}]),
            "duplicate or reserved control variable",
        ),
    }
    for label, (draft, reason) in refusals.items():
        with case.subTest(refusal=label):
            error = _refused(case, document, effect, draft)
            case.assertEqual(error["code"], "INVALID_DOCUMENT")
            case.assertIn(reason, error["message"] + json.dumps(error["details"]))
            case.assertEqual(error["details"]["diagnostics"][0]["field"], "document")
    active = _controls(ACTIVE_LIMIT, "c")
    old = _controls(STORED_LIMIT - ACTIVE_LIMIT, "old")
    for draft in (
        _program("[0,0,0]", "1", active),
        _program("[0,0,0]", "1", active, archive=old),
    ):
        case.assertTrue(_validate(case, document, effect, draft)["valid"])
    over = {
        "129 active controls": _program("[0,0,0]", "1", _controls(ACTIVE_LIMIT + 1, "c")),
        "513 stored controls": _program(
            "[0,0,0]",
            "1",
            active,
            archive=_controls(STORED_LIMIT - ACTIVE_LIMIT + 1, "old"),
        ),
    }
    for label, draft in over.items():
        with case.subTest(limit=label):
            case.assertFalse(_validate(case, document, effect, draft)["valid"])
            error = _refused(case, document, effect, draft)
            case.assertEqual(error["code"], "RESOURCE_LIMIT")
            case.assertEqual(error["details"]["diagnostics"][0]["field"], "controls")


@acceptance_case(shared_worker=True)
def unknown_types_backends_versions_and_host_functions_are_refused(
    case: NativeAcceptance,
) -> None:
    """FXR-14 F2: a control type, a backend, a document version, an engine, a function policy
    and a function this worker does not define are each refused, by validate and by apply, with
    the program and the revision unchanged."""
    document = _scene(case)
    effect = _generator(case, document)
    odd = {"id": "mood", "name": "mood", "type": "spiral", "value": 0}
    backend = _program("[1,0,0]", backend="cuda")
    refusals = {
        "a control type the worker does not know": (
            _program("[mood,0,0]", "1", [odd]),
            "INVALID_DOCUMENT",
            "document",
        ),
        "a backend that is not the interpreter": (
            backend,
            "UNAVAILABLE_BACKEND",
            "document",
        ),
        "a document version from the future": (
            _program("[1,0,0]", version=2),
            "UNSUPPORTED_DOCUMENT_VERSION",
            "document",
        ),
        "another expression engine": (
            _program("[1,0,0]", engine="SeExpr9-0000"),
            "UNSUPPORTED_DOCUMENT_VERSION",
            "document",
        ),
        "another function policy": (
            _program("[1,0,0]", functionPolicy=2),
            "UNSUPPORTED_DOCUMENT_VERSION",
            "document",
        ),
        "a function only a host defines": (
            _program("[deepWater($u),0,0]"),
            "INVALID_DOCUMENT",
            "rgb",
        ),
    }
    for label, (draft, code, field) in refusals.items():
        with case.subTest(refusal=label):
            report = _validate(case, document, effect, draft)
            case.assertFalse(report["valid"])
            case.assertEqual(report["diagnostics"][0]["field"], field)
            error = _refused(case, document, effect, draft)
            case.assertEqual(error["code"], code)
            case.assertEqual(error["details"]["diagnostics"][0]["field"], field)
    case.assertIn("cuda", _refused(case, document, effect, backend)["message"])


@acceptance_case
def unknown_version_program_is_kept_by_import_and_repaired_by_apply(
    case: NativeAcceptance,
) -> None:
    """FXR-14 #5: a program of a version this worker cannot run is shown exactly as stored with
    its reason, opening it never writes its scene file, and the editable import keeps it as
    written: no loss is listed, it stays unevaluable, a render of it is refused by preflight
    naming the program, applying the same text again is refused, and a version 1 program applied
    over it repairs it so that the effect is admitted and renders."""
    document = _scene(case)
    effect = _generator(case, document)
    case.mutate("fx.terminal.set", document, fx_id=effect, enabled=True)
    program = _program("[$v,$u,0.25]")
    _apply(case, document, effect, program)
    opened = _read_only(case, document, "seexpr-keep", future=True)
    read_only = opened["document_id"]
    scene_file = case.inputs / "seexpr-keep" / "scene.tnz"
    written = scene_file.read_bytes()
    node = _node(case, read_only, "STD_seexprGeneratorFx")
    shown = case.success("fx.seexpr.inspect", {"document_id": read_only, "fx_id": node})
    _same_program(case, shown["document_text"], program)
    case.assertEqual(json.loads(shown["document_text"])["version"], 2)
    digest = hashlib.sha256(shown["document_text"].encode()).hexdigest()
    case.assertEqual(shown["document_sha256"], digest)
    case.assertEqual((shown["evaluable"], shown["admitted"]), (False, False))
    case.assertIn("version 2", shown["diagnostics"][0]["message"])
    plan = case.success("scene.import_plan", {"document_id": read_only})
    case.assertNotIn("fx_not_admitted", [loss["kind"] for loss in plan["losses"]])
    request = {
        "document_id": read_only,
        "expected_revision": opened["revision"],
        "plan_digest": plan["plan_digest"],
        "accept_losses": sorted({loss["kind"] for loss in plan["losses"]}),
    }
    job = case.success("scene.import_editable", case.write_params(None, request))
    case.assertEqual(case.wait_job(job["job_id"])["status"], "completed")
    imported = case.mutate("scene.open", None, import_job_id=job["job_id"])["document_id"]
    kept = _node(case, imported, "STD_seexprGeneratorFx")
    held = _inspect(case, imported, kept)
    case.assertEqual(held["document_sha256"], shown["document_sha256"])
    case.assertEqual((held["version"], held["evaluable"], held["admitted"]), (2, False, False))
    frames = {"start_frame": 0, "end_frame": 0, "width": 32, "height": 32}
    revision = case.revisions[imported]
    report = case.success(
        "render.preflight",
        {"document_id": imported, "expected_revision": revision, "kind": "sequence", **frames},
    )
    case.assertEqual((report["ready"], report["first_failure"]), (False, "fx_extent"), report)
    check = next(item for item in report["checks"] if item["id"] == "fx_extent")
    case.assertEqual(
        (check["code"], check["details"]["reason"]),
        ("fx_preflight_failed", "program_unsupported_version"),
        check,
    )
    graph = case.success("fx.graph", {"document_id": imported})
    case.assertIn(check["details"]["fx_id"], [entry["fx_id"] for entry in graph["effects"]])
    refused = _refused(case, imported, kept, shown["document_text"])
    case.assertEqual(refused["code"], "UNSUPPORTED_DOCUMENT_VERSION")
    _apply(case, imported, kept, program)
    repaired = _inspect(case, imported, kept)
    _same_program(case, repaired["document_text"], program)
    case.assertEqual((repaired["version"], repaired["evaluable"]), (1, True))
    job = case.mutate("render.preview", imported, frame=0, width=32, height=32)
    case.assertEqual(case.wait_job(job["job_id"])["status"], "completed")
    case.assertEqual(scene_file.read_bytes(), written)


@acceptance_case
def program_the_policy_refuses_is_dropped_by_import(case: NativeAcceptance) -> None:
    """FXR-14 #5 and D-SE-4: only a program of another version is kept as written; one the policy
    refuses for any other reason (here it does not compile) is an fx_not_admitted loss, the
    editable import drops its effect and the imported document holds none."""
    document = _scene(case)
    effect = _generator(case, document)
    _apply(case, document, effect, _program("[$v,$u,0.2501]"))
    broken = ("0.2501]", "0.2501")
    opened = _read_only(case, document, "seexpr-refused", replace=broken)
    read_only = opened["document_id"]
    node = _node(case, read_only, GENERATOR_TYPE)
    shown = case.success("fx.seexpr.inspect", {"document_id": read_only, "fx_id": node})
    case.assertFalse(shown["evaluable"])
    case.assertEqual(shown["diagnostics"][0]["field"], "rgb")
    plan = case.success("scene.import_plan", {"document_id": read_only})
    dropped = [loss for loss in plan["losses"] if loss["kind"] == "fx_not_admitted"]
    case.assertEqual(len(dropped), 1, plan["losses"])
    request = {
        "document_id": read_only,
        "expected_revision": opened["revision"],
        "plan_digest": plan["plan_digest"],
        "accept_losses": sorted({loss["kind"] for loss in plan["losses"]}),
    }
    job = case.success("scene.import_editable", case.write_params(None, request))
    case.assertEqual(case.wait_job(job["job_id"])["status"], "completed")
    imported = case.mutate("scene.open", None, import_job_id=job["job_id"])["document_id"]
    graph = case.success("fx.graph", {"document_id": imported})
    case.assertNotIn(GENERATOR_TYPE, [entry["type"] for entry in graph["effects"]])


def _inspect_saved_generator(case: NativeAcceptance, name: str) -> dict[str, Any]:
    """Inspect the generator of the scene saved as `name`, opened read-only in the case's worker."""
    scene = case.inputs / name / "scene.tnz"
    opened = case.mutate("scene.open_read_only", None, path=str(scene), project_id="standalone")
    node = _node(case, opened["document_id"], GENERATOR_TYPE)
    return case.success("fx.seexpr.inspect", {"document_id": opened["document_id"], "fx_id": node})


def _pinned_inspect(case: NativeAcceptance, name: str) -> dict[str, Any]:
    """In the pinned worker: apply a program, save the scene as `name` for a later worker to open
    read-only, and return the program's inspection."""
    document = _scene(case)
    effect = _generator(case, document)
    _apply(case, document, effect, _program("[$v,$u,0.25]"))
    pinned = _inspect(case, document, effect)
    case.assertTrue(pinned["admitted"])
    case.assertEqual([row for row in pinned["diagnostics"] if "registry" in row["message"]], [])
    _read_only(case, document, name)
    return pinned


def _require_registry_disclosed(
    case: NativeAcceptance, pinned: dict[str, Any], changed: dict[str, Any]
) -> None:
    case.assertNotEqual(changed["registry_sha256"], pinned["registry_sha256"])
    case.assertFalse(changed["admitted"])
    named = [row for row in changed["diagnostics"] if "registry_changed" in row["message"]]
    case.assertEqual([row["field"] for row in named], ["document"])


@acceptance_case
def registry_change_is_disclosed_by_inspect(case: NativeAcceptance) -> None:
    """FXR-14 F2: in a worker whose function registry differs from the pin (a test build told of
    one more function), inspect names the change in its diagnostics and reports another registry
    digest, and the program is not admitted. The pinned worker admits the same program."""
    pinned = _pinned_inspect(case, "seexpr-registry")
    _changed_registry_worker(case, "host_only_function")
    _require_registry_disclosed(case, pinned, _inspect_saved_generator(case, "seexpr-registry"))


@acceptance_case
def registry_arity_change_is_disclosed_by_inspect(case: NativeAcceptance) -> None:
    """FXR-14 F2: the pin holds each builtin's fewest and most arguments, so a worker where one
    keeps its name and changes its arity (pow takes one to two arguments, not two) is a changed
    registry like one with a function more: another digest, a diagnostic, not admitted. A function
    defined exactly as the pin has it (hsi, four to five) changes nothing."""
    pinned = _pinned_inspect(case, "seexpr-arity")
    _changed_registry_worker(case, "hsi/4/5")
    same = _inspect_saved_generator(case, "seexpr-arity")
    case.assertEqual(same["registry_sha256"], pinned["registry_sha256"])
    case.assertEqual([row for row in same["diagnostics"] if "registry" in row["message"]], [])
    _changed_registry_worker(case, "pow/1/2")
    _require_registry_disclosed(case, pinned, _inspect_saved_generator(case, "seexpr-arity"))


@acceptance_case
def seexpr_types_are_unavailable_under_a_changed_registry(case: NativeAcceptance) -> None:
    """FXR-14 F2: in a worker whose function registry differs from the pin no SeExpr effect can be
    held, so fx.create of either type is refused with a code fx.create declares and the revision
    is unchanged, while the catalog and the recipe list report the types unavailable instead of
    failing. Other effects are created as before."""
    _changed_registry_worker(case, "host_only_function")
    document = case.create("Changed registry")
    revision = case.revisions[document]
    for kind in SEEXPR_TYPES:
        with case.subTest(type=kind):
            params = case.write_params(document, {"type": kind, "frame_count": 4})
            error = case.failure("fx.create", params)
            case.assertEqual(error["code"], "UNAVAILABLE_FX", error)
            case.assertEqual(error["details"]["cause"], "registry_changed")
            case.assertEqual(
                case.success("scene.summary", {"document_id": document})["revision"], revision
            )
    listed = case.success("fx.catalog", {"types": SEEXPR_TYPES})["effects"]
    case.assertEqual(
        [(row["type"], row["available"]) for row in listed],
        [(kind, False) for kind in SEEXPR_TYPES],
    )
    case.assertTrue(all("registry" in row["reason"] for row in listed), listed)
    recipes = case.success("fx.recipe.list", {"recipe_id": "procedural-texture"})["recipes"]
    case.assertEqual([row["available"] for row in recipes], [False])
    case.assertEqual(recipes[0]["missing_types"], [GENERATOR_TYPE])
    case.mutate("fx.create", document, type="colorCardFx", frame_count=4)


def _saved_package(case: NativeAcceptance, document: str, name: str) -> str:
    """Save the document as a package under the workspace, where a later worker finds it."""
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    return str(saved["package_directory"])


@acceptance_case
def package_with_a_seexpr_effect_is_unavailable_under_a_changed_registry(
    case: NativeAcceptance,
) -> None:
    """FXR-14 F2: in a worker whose function registry differs from the pin, scene.open of a
    package that holds a SeExpr effect (a generator, or a filter on a card) answers UNAVAILABLE_FX
    with cause registry_changed and the type, a code scene.open declares, where it threw an
    undeclared PARAMETER_CONSTRAINT. A package without either type opens as before."""
    generated = _scene(case)
    _generator(case, generated)
    filtered = case.create("Filter package")
    color = case.mutate("fx.create", filtered, type="STD_seexprColorFx")["fx_id"]
    card = case.mutate("fx.create", filtered, type="colorCardFx", frame_count=4)["fx_id"]
    case.mutate("fx.connect", filtered, fx_id=color, port="Source", source_fx_id=card)
    plain = case.create("Plain package")
    case.mutate("fx.create", plain, type="colorCardFx", frame_count=4)
    packages = {
        GENERATOR_TYPE: _saved_package(case, generated, "seexpr-open-generator"),
        "STD_seexprColorFx": _saved_package(case, filtered, "seexpr-open-filter"),
    }
    plain_package = _saved_package(case, plain, "seexpr-open-plain")
    _changed_registry_worker(case, "host_only_function")
    declared = {tool["name"]: tool for tool in case.capabilities()["tools"]}["scene.open"]
    case.assertIn("UNAVAILABLE_FX", declared["errors"])
    for kind, path in packages.items():
        with case.subTest(type=kind):
            error = case.failure("scene.open", case.write_params(None, {"path": path}))
            case.assertEqual(error["code"], "UNAVAILABLE_FX", error)
            case.assertEqual(error["details"]["cause"], "registry_changed")
            case.assertEqual(error["details"]["type"], kind)
    opened = case.mutate("scene.open", None, path=plain_package)
    case.assertIn("document_id", opened)
