"""Structured exports: export.preflight, export.submit and their publication through delivery.

The structural oracle is independent of the exporter: the runs of each drawing that
column.cells reports are the layers' in and out points, the shape layers hold the strokes of
their drawing, a keyed column position moves by the pixels rig.evaluate's placements give,
and the composition is the camera and the scene's frame rate.
"""

from __future__ import annotations

import hashlib
import json
import os
from fractions import Fraction
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_audio_model import tone, wav_file
from mcp_case import acceptance_case
from mcp_output_root_cases import _flags, _granted, _roots
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

ROOT = "exports"
RANGE = {"start_frame": 0, "end_frame": 3}
PIXELS_PER_INCH = 120
FIRST = {"number": 1, "suffix": ""}
SECOND = {"number": 2, "suffix": ""}
CHECKS = ["range", "size", "lane", "retention", "storage"]
LOSS_CODES = {
    "fx",
    "fx_columns",
    "color_filter",
    "clipping_mask",
    "z_depth",
    "stacking_order",
    "shear",
    "plastic_or_mesh",
    "sound",
    "nested_too_deep",
    "other_level_type",
    "raster_render_failed",
    "special_style_main_color",
    "opacity_envelope_uniform",
}
FAULT = "export-raster-failure"
# What a plan's digest covers besides the revision it was made for.
PLAN_CONTENT = ("options", "composition", "camera", "representation", "losses", "estimate")


def _square(half: int) -> dict[str, Any]:
    ring = [(-half, -half), (half, -half), (half, half), (-half, half), (-half, -half)]
    return {
        "action": "add",
        "style_id": 1,
        "closed": True,
        "points": [{"x": x, "y": y, "thickness": 2} for x, y in ring],
    }


def _expose(
    case: NativeAcceptance, document: str, column: str, level: str, drawing: dict, **span: int
) -> None:
    case.mutate(
        "column.expose",
        document,
        column_id=column,
        level_id=level,
        drawing_id=drawing,
        **span,
    )


def _scene(case: NativeAcceptance, raster: bool = True, frame_rate: float = 24) -> dict[str, Any]:
    """A 32 x 32 scene at 24 frames per second: a vector column showing drawing 1 (two
    strokes) on frames 0 and 1 and drawing 2 (one stroke) on frames 2 and 3, its x position
    keyed 0 to 1 inch over the four frames, and a raster column of an imported PNG."""
    document = (
        case.create("Export")
        if frame_rate == 24
        else case.mutate(
            "scene.create",
            None,
            name="Export",
            width_px=32,
            height_px=32,
            width_in=32 / 120,
            height_in=32 / 120,
            frame_rate=frame_rate,
        )["document_id"]
    )
    ink = case.mutate("level.create", document, name="Ink", format="vector")["level_id"]
    for drawing, strokes in ((FIRST, 2), (SECOND, 1)):
        target = {"level_id": ink, "drawing_id": drawing}
        case.mutate("drawing.create", document, **target, format="vector")
        edits = [_square(6 * (index + 1)) for index in range(strokes)]
        case.mutate(
            "vector.edit",
            document,
            **target,
            coordinate_space="drawing_native",
            sharing="all_exposures",
            edits=edits,
        )
    column = case.mutate("column.create", document, name="Ink")
    _expose(case, document, column["column_id"], ink, FIRST, start_frame=0, length=2)
    _expose(case, document, column["column_id"], ink, SECOND, start_frame=2, length=2)
    keys = [
        {"frame": 0, "value": 0, "interpolation": "linear"},
        {"frame": 3, "value": 1, "interpolation": "linear"},
    ]
    case.mutate(
        "animation.set_keys",
        document,
        object_id=column["object_id"],
        channel="x",
        unit="inch",
        keys=keys,
    )
    scene = {"document": document, "ink": ink, "column": column, "strokes": {1: 2, 2: 1}}
    if raster:
        level = case.mutate(
            "level.import", document, path=str(case.fixture), name="Quadrants", dpi=PIXELS_PER_INCH
        )
        pixels = case.mutate("column.create", document, name="Pixels")
        _expose(
            case, document, pixels["column_id"], level["level_id"], FIRST, start_frame=0, length=4
        )
        scene |= {"raster": level["level_id"], "pixels": pixels}
    return scene


def _request(case: NativeAcceptance, document: str, **extra: Any) -> dict[str, Any]:
    return {"document_id": document, "format": "lottie", **RANGE, **extra}


def _plan(case: NativeAcceptance, document: str, **extra: Any) -> dict[str, Any]:
    params = {**_request(case, document, **extra), "expected_revision": case.revisions[document]}
    return case.success("export.preflight", params)


def _submit(
    case: NativeAcceptance,
    document: str,
    plan: dict[str, Any],
    accept: tuple[str, ...] = (),
    **extra: Any,
) -> dict[str, Any]:
    params = _request(case, document, **extra)
    return case.mutate(
        "export.submit", document, **params, plan_digest=plan["plan_digest"], accept_losses=accept
    )


def _finished(case: NativeAcceptance, started: dict[str, Any]) -> dict[str, Any]:
    record = case.wait_job(started["job_id"])
    case.assertEqual(record["kind"], "structured_export", record)
    return record


def _publish(case: NativeAcceptance, root: Path, job: str, path: str = "take") -> dict[str, Any]:
    items = [{"job_id": job, "folder": "lottie"}]
    destination = {"root": ROOT, "path": path}
    planned = case.success("delivery.preflight", {"destination": destination, "items": items})
    case.assertEqual((planned["ready"], planned["first_failure"]), (True, None), planned)
    params = case.write_params(None, {"destination": destination, "items": items})
    return case.success("delivery.publish", params)


def _granted_scene(
    case: NativeAcceptance, raster: bool = True, frame_rate: float = 24
) -> tuple[Path, dict[str, Any]]:
    root = _roots(case, ROOT)[ROOT]
    _granted(case, _flags({ROOT: root}))
    return root, _scene(case, raster, frame_rate)


def _losses(rows: list[dict[str, Any]]) -> dict[str, dict[str, Any]]:
    return {row["code"]: row for row in rows}


def _runs(case: NativeAcceptance, document: str, column: str) -> list[tuple[int, int, int]]:
    """The runs of equal drawings on rows 0 to 3: (drawing number, in, out), out exclusive."""
    cells = case.success(
        "column.cells",
        {
            "document_id": document,
            "column_id": column,
            "start_frame": 0,
            "length": 4,
            "evaluation": "remapped",
        },
    )["cells"]
    runs: list[tuple[int, int, int]] = []
    for row, cell in enumerate(cells):
        number = cell["drawing_id"]["number"]
        if runs and runs[-1][0] == number and runs[-1][2] == row:
            runs[-1] = (number, runs[-1][1], row + 1)
        else:
            runs.append((number, row, row + 1))
    return runs


def _strokes(layer: dict[str, Any]) -> int:
    return sum(1 for shape in layer["shapes"] if shape.get("nm") == "Stroke")


def _animation(published: Path) -> dict[str, Any]:
    return json.loads((published / "lottie" / "animation.json").read_text(encoding="utf-8"))


def _layers(animation: dict[str, Any], kind: int) -> list[dict[str, Any]]:
    return [layer for layer in animation["layers"] if layer["ty"] == kind]


def _check_structure(
    case: NativeAcceptance, scene: dict[str, Any], animation: dict[str, Any], files: bool
) -> None:
    """The structure of the animation against what the document says, not the exporter."""
    document = scene["document"]
    case.assertEqual((animation["w"], animation["h"], animation["fr"]), (32, 32, 24))
    case.assertEqual((animation["ip"], animation["op"]), (0, 4))
    runs = _runs(case, document, scene["column"]["column_id"])
    shapes = _layers(animation, 4)
    case.assertEqual(sorted((s["ip"], s["op"]) for s in shapes), [(a, b) for _, a, b in runs])
    by_run = {(layer["ip"], layer["op"]): layer for layer in shapes}
    for number, start, end in runs:
        case.assertEqual(_strokes(by_run[(start, end)]), scene["strokes"][number], (number, runs))
    images = _layers(animation, 2)
    case.assertEqual([(i["ip"], i["op"]) for i in images], [(0, 4)])
    asset = next(a for a in animation["assets"] if a["id"] == images[0]["refId"])
    if files:
        case.assertEqual((asset["e"], asset["u"]), (0, "images/"))
    else:
        case.assertEqual(asset["e"], 1)
        case.assertTrue(asset["p"].startswith("data:image/png;base64,"))
    # The null layer of the vector column moves as far as the document's placements say
    placements = case.success(
        "rig.evaluate",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "object_ids": [scene["column"]["object_id"]],
            "frames": [0, 3],
        },
    )["samples"]
    expected = (placements[1]["placement"]["dx_inch"] - placements[0]["placement"]["dx_inch"]) * (
        PIXELS_PER_INCH
    )
    null = next(layer for layer in _layers(animation, 3) if layer["nm"] == "Ink")
    keys = null["ks"]["p"]["k"]
    case.assertAlmostEqual(keys[-1]["s"][0] - keys[0]["s"][0], expected, delta=1e-2)


@acceptance_case
def preflight_separates_editable_and_flattened(case: NativeAcceptance) -> None:
    """FXR-20 #1: the preflight says per column whether it exports as editable vector
    layers, raster images (embedded or files) or not at all, names the camera as the
    composition, points to a render for a pixel-exact delivery and writes nothing."""
    document = _scene(case)["document"]
    before = case.success("scene.summary", {"document_id": document})
    embedded = _plan(case, document)
    case.assertEqual([check["name"] for check in embedded["checks"]], CHECKS)
    case.assertEqual((embedded["ready"], embedded["first_failure"]), (True, None), embedded)
    kinds = {row["name"]: row["representations"] for row in embedded["representation"]}
    case.assertEqual(kinds, {"Ink": ["editable_vector"], "Pixels": ["embedded_raster"]})
    case.assertEqual(embedded["camera"]["representation"], "composition")
    case.assertEqual(
        embedded["composition"],
        {"width": 32, "height": 32, "frame_rate": 24, **RANGE, "frames": 4},
    )
    case.assertEqual(embedded["flattened_alternative"]["tool"], "render.submit")
    case.assertIn("rgba8-png", embedded["flattened_alternative"]["profiles"])
    case.assertEqual([row["code"] for row in embedded["possible_losses"]], ["raster_render_failed"])
    case.assertEqual(embedded["estimate"]["files"], 1)
    files = _plan(case, document, options={"images": "files", "name": "take"})
    kinds = {row["name"]: row["representations"] for row in files["representation"]}
    case.assertEqual(kinds["Pixels"], ["raster_files"])
    case.assertEqual(files["estimate"]["files"], 2)
    case.assertEqual(files["options"], {"images": "files", "name": "take"})
    case.assertNotEqual(files["plan_digest"], embedded["plan_digest"])
    case.assertEqual(_plan(case, document)["plan_digest"], embedded["plan_digest"])
    case.assertEqual(case.success("scene.summary", {"document_id": document}), before)
    outside = _plan(case, document, start_frame=0, end_frame=40)
    case.assertEqual((outside["ready"], outside["first_failure"]), (False, "range"))
    case.assertEqual(outside["checks"][0]["code"], "invalid_params")


@acceptance_case
def export_runs_verifies_and_matches_the_structure(case: NativeAcceptance) -> None:
    """RX-4: the job runs in a helper and is verified; the published animation matches the
    runs, strokes, placements, size and frame rate the document gives, with images embedded
    and as files."""
    root, scene = _granted_scene(case)
    document = scene["document"]
    variants: tuple[dict[str, Any], ...] = ({}, {"options": {"images": "files", "name": "take"}})
    for index, options in enumerate(variants):
        plan = _plan(case, document, **options)
        started = _submit(case, document, plan, **options)
        case.assertEqual(started["kind"], "structured_export")
        case.assertEqual(started["export"]["plan_digest"], plan["plan_digest"])
        record = _finished(case, started)
        case.assertEqual((record["status"], record["failure"]), ("completed", None), record)
        case.assertEqual(record["termination"]["forced_processes"], [])
        result = case.success("job.result", {"job_id": started["job_id"]})
        case.assertEqual(result["losses"], plan["losses"])
        case.assertEqual(result["content_layers"], plan["estimate"]["layers"])
        roles = [row["role"] for row in result["files"]]
        case.assertEqual(roles[0], "animation")
        case.assertEqual(roles.count("image"), index)
        _publish(case, root, started["job_id"], f"take{index}")
        _check_structure(case, scene, _animation(root / f"take{index}"), bool(index))
        record = case.success("job.status", {"job_id": started["job_id"]})
        case.assertEqual(record["export"]["editable_layers"], 2)


@acceptance_case
def export_keeps_a_fractional_frame_rate(case: NativeAcceptance) -> None:
    """A 23.976 frames per second scene exports with that rate and the frames its range names."""
    root, scene = _granted_scene(case, raster=False, frame_rate=23.976)
    document = scene["document"]
    plan = _plan(case, document)
    started = _submit(case, document, plan)
    record = _finished(case, started)
    case.assertEqual((record["status"], record["failure"]), ("completed", None), record)
    _publish(case, root, started["job_id"], "fractional")
    animation = _animation(root / "fractional")
    case.assertAlmostEqual(animation["fr"], 23.976, places=3)
    case.assertEqual((animation["ip"], animation["op"]), (0, 4))
    case.assertEqual(sorted(s["ip"] for s in _layers(animation, 4)), [0, 2])
    result = case.success("job.result", {"job_id": started["job_id"]})
    fidelity = result["fidelity"]
    case.assertEqual(
        (fidelity["format"], fidelity["alpha"], fidelity["bit_depth"], fidelity["color_space"]),
        ("lottie", "straight", None, None),
    )
    rate = fidelity["frame_rate"]
    case.assertEqual(Fraction(rate["numerator"], rate["denominator"]), Fraction(2997, 125))
    case.assertEqual(fidelity["frame_count"], animation["op"] - animation["ip"])
    case.assertEqual(
        fidelity["omissions"], list(dict.fromkeys(row["code"] for row in result["losses"]))
    )


@acceptance_case
def export_losses_typed_and_required(case: NativeAcceptance) -> None:
    """FXR-20 #2, F2: a document with an FX column, a colour filter, depth and sound lists
    each code with its treatment and targets, the submission is refused until every code is
    accepted, and the job's losses equal the plan's."""
    root, scene = _granted_scene(case, raster=False)
    document, ink = scene["document"], scene["column"]
    case.mutate("column.update", document, column_id=ink["column_id"], color_filter_id=2)
    case.mutate(
        "animation.set_keys",
        document,
        object_id=ink["object_id"],
        channel="z",
        unit="native_z",
        keys=[{"frame": 0, "value": 10, "interpolation": "linear"}],
    )
    card = case.mutate("fx.create", document, type="colorCardFx", name="Card", frame_count=4)
    path = case.inputs / "tone.wav"
    path.write_bytes(wav_file(tone(8000, "pcm_s16", 8000)))
    source = case.mutate("audio.import", document, path=str(path), name="Tone")["source"]
    sound = case.mutate("audio.column.create", document, name="Sound", volume_permille=1000)
    case.mutate(
        "audio.clip.place",
        document,
        column_id=sound["column"]["column_id"],
        level_id=source["level_id"],
        placement={"timeline_start_frame": 0, "source_start_frame": 0, "frame_count": 4},
        overlap_policy="reject",
    )
    plan = _plan(case, document)
    rows = _losses(plan["losses"])
    case.assertEqual(
        set(rows), {"fx_columns", "color_filter", "z_depth", "sound"} & LOSS_CODES, rows
    )
    case.assertEqual({row["treatment"] for row in rows.values()}, {"omitted"})
    case.assertEqual(rows["color_filter"]["targets"], [ink["column_id"]])
    case.assertEqual(rows["z_depth"]["targets"], [ink["column_id"]])
    case.assertEqual(rows["sound"]["targets"], [sound["column"]["column_id"]])
    case.assertEqual(rows["fx_columns"]["targets"], [card["column_id"]])
    case.assertEqual(sum(row["total_targets"] for row in rows.values()), 4)
    shown = {row["name"]: row["losses"] for row in plan["representation"]}
    case.assertEqual(shown["Ink"], ["color_filter", "z_depth"])
    revision = case.revisions[document]
    error = case.failure(
        "export.submit",
        case.write_params(
            document,
            {**_request(case, document), "plan_digest": plan["plan_digest"], "accept_losses": []},
        ),
    )
    case.assertEqual(error["code"], "losses_not_accepted", error)
    case.assertEqual(sorted(error["details"]["missing"]), sorted(rows))
    stale = "plan:" + "0" * 64
    error = case.failure(
        "export.submit",
        case.write_params(
            document,
            {**_request(case, document), "plan_digest": stale, "accept_losses": sorted(rows)},
        ),
    )
    case.assertEqual(error["code"], "plan_changed", error)
    case.assertEqual(error["details"]["plan_digest"], plan["plan_digest"])
    case.assertEqual(case.revisions[document], revision)
    started = _submit(case, document, plan, tuple(sorted(rows)))
    record = _finished(case, started)
    case.assertEqual(record["status"], "completed", record)
    case.assertEqual(
        case.success("job.result", {"job_id": started["job_id"]})["losses"], plan["losses"]
    )
    case.assertEqual(record["export"]["losses_applied"], len(rows))


@acceptance_case
def export_publishes_only_through_delivery(case: NativeAcceptance) -> None:
    """FXR-20 #4: an export exists only in its private job directory until delivery
    publishes it; the destination never replaces, a canceled job leaves nothing and has no
    files to publish."""
    root, scene = _granted_scene(case)
    document = scene["document"]
    plan = _plan(case, document, options={"images": "files", "name": "take"})
    started = _submit(case, document, plan, options={"images": "files", "name": "take"})
    record = _finished(case, started)
    case.assertEqual(record["status"], "completed", record)
    case.assertEqual(os.listdir(root), [])
    published = _publish(case, root, started["job_id"])
    case.assertTrue(published["published"])
    tree = sorted(path.relative_to(root).as_posix() for path in root.rglob("*") if path.is_file())
    case.assertEqual(tree[0], "take/delivery.json")
    case.assertIn("take/lottie/animation.json", tree)
    case.assertEqual(len([name for name in tree if "/images/" in name]), 1)
    manifest = json.loads((root / "take" / "delivery.json").read_text(encoding="utf-8"))
    folder = manifest["folders"][0]
    case.assertEqual((folder["kind"], folder["profile"]), ("lottie", None))
    case.assertEqual(folder["structured"]["format"], "lottie")
    case.assertEqual(folder["structured"]["losses"], plan["losses"])
    listed = {row["path"]: row for row in manifest["files"]}
    for name, row in listed.items():
        if name != "delivery.json":
            digest = hashlib.sha256((root / "take" / name).read_bytes()).hexdigest()
            case.assertEqual(row["sha256"], digest, name)
    items = [{"job_id": started["job_id"], "folder": "lottie"}]
    again = case.write_params(None, {"destination": {"root": ROOT, "path": "take"}, "items": items})
    case.assertEqual(case.failure("delivery.publish", again)["code"], "already_exists")
    canceled = _submit(case, document, plan, options={"images": "files", "name": "take"})
    case.success("job.cancel", case.write_params(None, {"job_id": canceled["job_id"]}))
    final = case.wait_job(canceled["job_id"])
    if final["status"] == "canceled":
        directory = case.workspace / "renders" / canceled["job_id"]
        case.assertFalse(directory.exists(), os.listdir(case.workspace / "renders"))
        error = case.failure("job.result", {"job_id": canceled["job_id"]})
        case.assertEqual(error["code"], "result_unavailable", error)
        refused = {"destination": {"root": ROOT, "path": "never"}}
        refused["items"] = [{"job_id": canceled["job_id"], "folder": "lottie"}]
        planned = case.success("delivery.preflight", refused)
        case.assertEqual((planned["ready"], planned["first_failure"]), (False, "jobs"))
        case.assertFalse((root / "never").exists())
    case.assertNotIn("never", os.listdir(root))


@acceptance_case(
    worker_only="needs the --test-child-fault test hook, which the adapter never passes"
)
def export_reports_unrenderable_raster(case: NativeAcceptance) -> None:
    """FXR-20 F3: a raster drawing the renderer cannot make is raster_render_failed, never a
    silent hole: the job fails unless the code was accepted, and then lists it."""
    case.worker.close()
    case.worker = Worker(
        case.executable,
        case.workspace,
        case.inputs,
        case.directory / "export-fault.stderr.log",
        test_arguments=("--test-child-fault", FAULT),
    )
    case.addCleanup(case.worker.close)
    scene = _scene(case)
    document = scene["document"]
    plan = _plan(case, document)
    case.assertNotIn("raster_render_failed", _losses(plan["losses"]))
    refused = _finished(case, _submit(case, document, plan))
    case.assertEqual(refused["status"], "failed", refused)
    case.assertEqual(refused["failure"]["code"], "losses_not_accepted", refused)
    accepted = _finished(case, _submit(case, document, plan, ("raster_render_failed",)))
    case.assertEqual(accepted["status"], "completed", accepted)
    result = case.success("job.result", {"job_id": accepted["job_id"]})
    row = _losses(result["losses"])["raster_render_failed"]
    case.assertEqual((row["treatment"], row["targets"]), ("omitted", [scene["raster"]]))
    case.assertEqual(result["content_layers"], plan["estimate"]["layers"] - 1)


@acceptance_case
def export_refuses_what_it_cannot_plan(case: NativeAcceptance) -> None:
    """A range outside the scene fails its check and is refused before any job exists; a
    document edited after the plan makes its digest stale."""
    scene = _scene(case)
    document = scene["document"]
    plan = _plan(case, document)
    outside = _plan(case, document, end_frame=40)
    case.assertEqual((outside["ready"], outside["first_failure"]), (False, "range"))
    error = case.failure(
        "export.submit",
        case.write_params(
            document,
            {
                **_request(case, document, end_frame=40),
                "plan_digest": outside["plan_digest"],
                "accept_losses": [],
            },
        ),
    )
    case.assertEqual((error["code"], error["details"]["check"]), ("invalid_params", "range"))
    case.assertEqual(case.success("job.list", {"kind": "structured_export"})["total"], 0)
    case.mutate("column.update", document, column_id=scene["column"]["column_id"], name="Ink 2")
    stale = case.failure(
        "export.submit",
        case.write_params(
            document,
            {**_request(case, document), "plan_digest": plan["plan_digest"], "accept_losses": []},
        ),
    )
    case.assertEqual(stale["code"], "plan_changed", stale)
    error = case.failure(
        "export.preflight",
        {**_request(case, document), "expected_revision": "0"},
    )
    case.assertEqual(error["code"], "stale_revision", error)
    _revision_alone_makes_a_plan_stale(case, scene)


def _revision_alone_makes_a_plan_stale(case: NativeAcceptance, scene: dict[str, Any]) -> None:
    """An edit the export does not show still moves the revision, and the plan names it."""
    document = scene["document"]
    plan = _plan(case, document)
    case.mutate("cast.levels.update", document, level_ids=[scene["ink"]], tags=["Hero"])
    again = _plan(case, document)
    case.assertNotEqual(again["source_revision"], plan["source_revision"])
    for key in PLAN_CONTENT:
        case.assertEqual(again[key], plan[key], key)
    stale = case.failure(
        "export.submit",
        case.write_params(
            document,
            {**_request(case, document), "plan_digest": plan["plan_digest"], "accept_losses": []},
        ),
    )
    case.assertEqual(stale["code"], "plan_changed", stale)
