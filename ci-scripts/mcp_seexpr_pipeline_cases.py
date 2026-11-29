"""SeExpr effects in the render and the sheet (contract w8-procedures, slice S6, W7 close).

A generator holds float values above 1 in a float profile and the 8-bit preview clamps them. A
column that holds or feeds a SeExpr effect is moved, refused, deleted and disconnected without
the program, its controls or its keys changing, and a handle the delete retired answers stale.
"""

from __future__ import annotations

import base64
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_exr import decode_exr_file
from mcp_png import decode_png
from mcp_seexpr_cases import (
    _apply,
    _generator,
    _inspect,
    _node,
    _parameters,
    _program,
    _scene,
)

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

SIZE = {"width": 32, "height": 32}
ONE = {"number": 1, "suffix": ""}
GAIN_KEY = "seexprControl_gain__value"
# The EXR writer linearizes with the native colour-space gamma 2.2, then premultiplies by alpha
# 0.5: straight red 4 reaches 4 ** 2.2 * 0.5, about 10.56, above 1.
EXR_GAMMA = 2.2
STRAIGHT = (4.0, 0.5, 0.25)
HDR_PIXEL = (*(value**EXR_GAMMA * 0.5 for value in STRAIGHT), 0.5)


def _center(pixels: list[Any]) -> Any:
    return pixels[SIZE["height"] // 2 * SIZE["width"] + SIZE["width"] // 2]


def _preview_pixel(case: NativeAcceptance, document: str) -> tuple[int, int, int, int]:
    job = case.mutate("render.preview", document, frame=0, **SIZE)
    case.assertEqual(case.wait_job(job["job_id"])["status"], "completed")
    artifacts = case.success("job.result", {"job_id": job["job_id"]})["artifacts"]
    image = case.success("artifact.read", {"artifact_id": artifacts[0]["artifact_id"]})
    _width, _height, pixels = decode_png(base64.b64decode(image["image"]["data"], validate=True))
    return _center(pixels)


def _float_pixel(case: NativeAcceptance, document: str, profile: str, sample: str) -> Any:
    job = case.mutate(
        "render.submit", document, profile=profile, start_frame=0, end_frame=0, **SIZE
    )
    case.assertEqual(case.wait_job(job["job_id"])["status"], "completed")
    artifact = case.success("job.result", {"job_id": job["job_id"]})["artifacts"][0]
    case.assertEqual((artifact["kind"], artifact["sample"]), ("exr", sample))
    shared = case.workspace.parent.name == "workspace"
    root = case.workspace.parent if shared else case.workspace
    image = decode_exr_file(root / artifact["workspace_relative_path"])
    return image.pixel(SIZE["width"] // 2, SIZE["height"] // 2)


@acceptance_case(shared_worker=True)
def float_profiles_keep_values_above_one_and_the_preview_clamps_them(
    case: NativeAcceptance,
) -> None:
    """FXR-14 #4: a program whose red is 4 at alpha 0.5 reaches a half and a float EXR
    unclamped, linearized with gamma 2.2 and premultiplied (red about 10.56, above 1); the 8-bit
    preview of the same revision clamps the red to the alpha, so its straight red is 255."""
    document = _scene(case)
    effect = _generator(case, document)
    case.mutate("fx.terminal.set", document, fx_id=effect, enabled=True)
    for name in ("width", "height"):
        case.mutate("fx.parameter.set", document, fx_id=effect, parameter=name, value=32)
    _apply(case, document, effect, _program("[4,0.5,0.25]", "0.5"))
    red, green, blue, alpha = _preview_pixel(case, document)
    for got, wanted in ((red, 255), (green, 128), (blue, 64), (alpha, 128)):
        case.assertLessEqual(abs(got - wanted), 3, (red, green, blue, alpha))
    for profile, sample in (("rgba-half-exr", "half"), ("rgba-float-exr", "float")):
        with case.subTest(profile=profile):
            pixel = _float_pixel(case, document, profile, sample)
            for got, wanted in zip(pixel, HDR_PIXEL, strict=True):
                case.assertAlmostEqual(got, wanted, delta=max(1e-4, wanted * 1e-3), msg=pixel)
            case.assertGreater(pixel[0], 1.0)
            straight_red = 4.0**EXR_GAMMA
            case.assertAlmostEqual(pixel[0] / pixel[3], straight_red, delta=straight_red * 1e-3)


def _column_fx(case: NativeAcceptance, document: str, column: str) -> str:
    graph = case.success("fx.graph", {"document_id": document})
    return next(node["fx_id"] for node in graph["effects"] if node.get("column_id") == column)


def _order(case: NativeAcceptance, document: str) -> list[str]:
    summary = case.success("scene.summary", {"document_id": document})
    return [column["column_id"] for column in summary["columns"]]


def _keyed_generator(case: NativeAcceptance, document: str) -> tuple[str, str]:
    """A generator with a gain control keyed at frame 3: its effect and its column."""
    created = case.mutate("fx.create", document, type="STD_seexprGeneratorFx", frame_count=4)
    effect = created["fx_id"]
    gain = {"id": "gain", "name": "gain", "type": "scalar", "value": 1, "min": 0, "max": 4}
    _apply(case, document, effect, _program("[$u * gain, 0, 0]", "1", [gain]))
    case.mutate(
        "fx.parameter.set_key", document, fx_id=effect, parameter=GAIN_KEY, frame=3, value=2
    )
    return effect, created["column_id"]


def _move_and_refuse(
    case: NativeAcceptance, document: str, effect: str, holder: str
) -> tuple[str, dict[str, Any]]:
    """Move the generator's column, refuse the column tools that belong to other kinds, and
    return the program and the parameters the effect kept throughout."""
    stored = _inspect(case, document, effect)["document_text"]
    keyed = _parameters(case, document, effect)
    order = _order(case, document)
    moved = case.mutate(
        "column.move",
        document,
        column_ids=[holder],
        before_position=0 if order.index(holder) else len(order),
    )
    case.assertTrue(moved["moved"])
    case.assertNotEqual(_order(case, document), order)
    duplicate = {"name": "Copy", "parent_policy": "table", "fx_policy": "column_only"}
    for method, extra in (("column.duplicate", duplicate), ("column.delete", {})):
        with case.subTest(method=method):
            params = case.write_params(document, {"column_id": holder, **extra})
            error = case.handler_failure(method, params, "incompatible_column")
            if method == "column.duplicate":
                case.assertEqual(error["details"]["owner_tool"], "fx.duplicate")
    case.assertEqual(_inspect(case, document, effect)["document_text"], stored)
    case.assertEqual(_parameters(case, document, effect), keyed)
    return stored, keyed


def _reopen_generator(
    case: NativeAcceptance, document: str, stored: str, keyed: dict[str, Any]
) -> None:
    """The saved package, opened beside the document, holds the moved generator's program and
    the key of its control."""
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "seexpr-sheet"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    node = _node(case, reopened, "STD_seexprGeneratorFx")
    case.assertEqual(_inspect(case, reopened, node)["document_text"], stored)
    kept = _parameters(case, reopened, node)[GAIN_KEY]
    case.assertEqual((kept["value"], kept["keyframes"]), (keyed[GAIN_KEY]["value"], [3.0]))


def _color_effect(case: NativeAcceptance, document: str, source: str, rgb: str) -> str:
    """A SeExpr colour effect fed by `source` and given a program that names its channels."""
    color = case.mutate("fx.create", document, type="STD_seexprColorFx")["fx_id"]
    case.mutate("fx.connect", document, fx_id=color, port="Source", source_fx_id=source)
    _apply(case, document, color, _program(rgb, "$a"))
    return color


def _level_column(case: NativeAcceptance, document: str, level: str, name: str) -> str:
    column = case.mutate("column.create", document, name=name)["column_id"]
    case.mutate(
        "column.expose",
        document,
        column_id=column,
        level_id=level,
        drawing_id=ONE,
        start_frame=0,
        length=4,
    )
    return column


def _refuse_cycles(case: NativeAcceptance, document: str, tint: str, chained: str) -> None:
    graph = case.success("fx.graph", {"document_id": document})
    loops = (
        {"fx_id": tint, "port": "Source", "source_fx_id": chained},
        {"fx_id": chained, "port": "Source", "source_fx_id": chained},
    )
    for params in loops:
        case.handler_failure("fx.connect", case.write_params(document, params), "GRAPH_CYCLE")
    case.assertEqual(case.success("fx.graph", {"document_id": document}), graph)


def _retire_by_delete(
    case: NativeAcceptance, document: str, column: str, retired: tuple[str, str]
) -> None:
    """Deleting the column that feeds the chain needs a policy; the exclusive policy removes
    the chain, and its handles then answer stale."""
    params = case.write_params(document, {"column_id": column})
    error = case.handler_failure("column.delete", params, "has_dependents")
    case.assertEqual(error["details"]["reason"], "fx_consumers")
    deleted = case.mutate("column.delete", document, column_id=column, fx_policy="delete_exclusive")
    case.assertLessEqual(set(retired), set(deleted["fx_removed"]))
    for handle in retired:
        with case.subTest(handle=handle):
            stale = case.failure("fx.seexpr.inspect", {"document_id": document, "fx_id": handle})
            case.assertEqual(stale["code"], "invalid_handle")


@acceptance_case(shared_worker=True)
def column_operations_keep_seexpr_programs_and_retire_stale_handles(
    case: NativeAcceptance,
) -> None:
    """FXR-14 F4: moving a column that holds a SeExpr generator keeps its program, controls and
    keys, and its duplicate and delete belong to fx.duplicate and fx.delete; a cycle through
    SeExpr colour effects is refused; deleting the column that feeds colour effects needs a
    policy, removes the effects of the exclusive branch and leaves their handles stale, and the
    disconnect policy leaves the other effect with its program. The saved package of the moved
    generator reopens with its program and key."""
    document, level, first = case.populated_scene()
    effect, holder = _keyed_generator(case, document)
    stored, keyed = _move_and_refuse(case, document, effect, holder)
    _reopen_generator(case, document, stored, keyed)
    second = _level_column(case, document, level["level_id"], "Second")
    tint = _color_effect(
        case, document, _column_fx(case, document, first["column_id"]), "[$b,$g,$r]"
    )
    other = _color_effect(case, document, _column_fx(case, document, second), "[$g,$r,$b]")
    chained = case.mutate("fx.create", document, type="STD_seexprColorFx")["fx_id"]
    case.mutate("fx.connect", document, fx_id=chained, port="Source", source_fx_id=tint)
    _refuse_cycles(case, document, tint, chained)
    other_text = _inspect(case, document, other)["document_text"]
    _retire_by_delete(case, document, first["column_id"], (tint, chained))
    detached = case.mutate("column.delete", document, column_id=second, fx_policy="disconnect")
    case.assertIn(other, detached["fx_disconnected"])
    case.assertEqual(_inspect(case, document, other)["document_text"], other_text)
    case.assertEqual(_inspect(case, document, effect)["document_text"], stored)
