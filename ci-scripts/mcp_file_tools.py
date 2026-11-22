"""Every tool that names a file or directory, and how to drive each one at the file boundary.

The catalog decides which tools belong here: a tool with a parameter that names a path must have
an entry in PATH_TOOLS, and every entry must name a tool that still exists.
"""

from __future__ import annotations

import hashlib
import re
import shutil
import uuid
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_audio_model import tone, wav_file
from mcp_brush_preset_cases import FILES as PRESET_FILES
from mcp_brush_preset_cases import MYPAINT_BRUSH, abr_file
from mcp_library_cases import _package_scene
from mcp_lipsync_cases import Cue, tsv_file
from mcp_png import write_fixture
from mcp_scene_access_cases import project_xml
from mcp_vector_opacity_cases import _fixture as _vector_fixture
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

PATH_PARAMETER = re.compile(r"(?:^|_)(?:path|directory|dir|folder|root|file)$")
SHARED_TOOLSET = "shared-library"
State = dict[str, Any]


@dataclass(frozen=True)
class PathTool:
    """One catalog tool and the means to call it with any path text.

    Attributes:
        name: The catalog tool name.
        parameters: The catalog parameters that name a path, as found by the catalog check.
        mode: read (existing input), write (new output) or published (an object this worker made).
        suffix: Extension a valid path must carry.
        missing: Codes the tool answers for a permitted path that holds nothing usable.
        prepare: Builds the documents the call needs and returns them as state.
        drive: Calls the tool with the given path text and returns the raw response.
        place: Puts a valid object at a path: the input, the colliding output or the publication.
    """

    name: str
    parameters: tuple[str, ...]
    mode: str
    suffix: str
    missing: frozenset[str]
    prepare: Callable[[NativeAcceptance], State]
    drive: Callable[[NativeAcceptance, State, str], dict[str, Any]]
    place: Callable[[NativeAcceptance, State, Path], None]
    pinned: bool = True


def invoke(
    case: NativeAcceptance, method: str, document: str | None, **params: Any
) -> dict[str, Any]:
    """Call a mutating tool with a fresh receipt and track the revision of a success."""
    response = case.worker.call(method, case.write_params(document, params))
    result = response.get("result")
    if document is not None and isinstance(result, dict) and "revision" in result:
        case.revisions[document] = result["revision"]
    return response


def _root_worker(case: NativeAcceptance, roots: dict[str, Path], write: tuple[str, ...]) -> Worker:
    """A second worker with explicit shared roots; the case keeps one at a time.

    A catalog-wide case calls a driver for every tool and scenario: left open until the case
    ended, about eighty of these workers were alive at once (11 GiB). The one before is closed
    here, and the last one with the case. It carries the race's --test-path-swap arguments when
    a race case armed them, so a tool that needs a shared root is raced on the worker that
    calls it.
    """
    if case.root_worker is not None:
        case.root_worker.close()
    worker = Worker(
        case.executable,
        case.workspace,
        case.inputs,
        case.directory / f"file-roots-{uuid.uuid4().hex[:6]}.stderr.log",
        shared_roots=roots,
        shared_write=write,
        test_arguments=case.path_swap_arguments,
    )
    case.root_worker = worker
    case.addCleanup(worker.close)
    return worker


def _preset_root(case: NativeAcceptance) -> State:
    """A writable brush_presets root and a worker that may write it."""
    root = case.directory / f"file-presets-{case.operations}"
    root.mkdir()
    worker = _root_worker(case, {"brush_presets": root}, ("brush_presets",))
    return {"worker": worker, "root": root}


def _preset_import(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    root: Path = state["root"]
    target = root / "brush_vector.txt"
    revision = "absent"
    if target.exists():
        revision = "sha256:" + hashlib.sha256(target.read_bytes()).hexdigest()
    case.operations += 1
    params = {
        "operation_id": f"file-preset-{case.operations}",
        "root": "brush_presets",
        "engine": "vector",
        "expected_file_revision": revision,
        "path": path,
    }
    return state["worker"].call("brush.preset.import", params)


def _preset_file(_case: NativeAcceptance, _state: State, path: Path) -> None:
    # A name of its own, never the path: a denied path must not reach the root.
    name = f"Placed {uuid.uuid4().hex}"
    path.write_text(PRESET_FILES["brush_vector.txt"].replace("Editor plain", name))


def _library_root(case: NativeAcceptance) -> State:
    """A writable library root and a worker that may write it."""
    root = case.directory / f"file-library-{case.operations}"
    root.mkdir()
    return {"worker": _root_worker(case, {"library": root}, ("library",)), "root": root}


def _write_library(case: NativeAcceptance, state: State, method: str, **params: Any) -> Any:
    case.operations += 1
    call = {"operation_id": f"file-library-{case.operations}", "root": "library", **params}
    return state["worker"].call(method, call)


def _resource_import(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    name = f"placed-{case.operations + 1}.myb"
    return _write_library(
        case, state, "brush.resource.import", kind="mypaint_brush", path=path, name=name
    )


def _abr_import(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    return _write_library(
        case, state, "brush.tip.import_abr", path=path, prefix=f"p{case.operations + 1}-"
    )


def _myb_file(_case: NativeAcceptance, _state: State, path: Path) -> None:
    path.write_text(MYPAINT_BRUSH)


def _abr(_case: NativeAcceptance, _state: State, path: Path) -> None:
    path.write_bytes(abr_file(1))


def _name(case: NativeAcceptance, prefix: str) -> str:
    return f"{prefix}{case.operations + 1}"


def _png(_case: NativeAcceptance, _state: State, path: Path) -> None:
    write_fixture(path)


def _wav(_case: NativeAcceptance, _state: State, path: Path) -> None:
    path.write_bytes(wav_file(tone(48000, "pcm_s16", 24000)))


def _csv(_case: NativeAcceptance, _state: State, path: Path) -> None:
    path.write_bytes(b"0,1\n2,3\n")


def _cube(_case: NativeAcceptance, _state: State, path: Path) -> None:
    """A LUT whose title, a digest of its path, makes its bytes and its resource unique."""
    title = f'TITLE "{hashlib.sha256(str(path).encode()).hexdigest()}"\n'.encode()
    path.write_bytes(
        title + b"LUT_3D_SIZE 2\n" + b"0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n"
    )


def _timing(_case: NativeAcceptance, _state: State, path: Path) -> None:
    path.write_bytes(tsv_file([Cue(0, "A"), Cue(500_000, "B")]))


def _file(_case: NativeAcceptance, _state: State, path: Path) -> None:
    path.write_bytes(b"existing destination\n")


def _directory(_case: NativeAcceptance, _state: State, path: Path) -> None:
    path.mkdir()
    (path / "existing.txt").write_bytes(b"existing destination\n")


def _project_folder(_case: NativeAcceptance, _state: State, path: Path) -> None:
    path.mkdir(parents=True, exist_ok=True)
    (path / "tahomaproject.xml").write_text(project_xml({}))


def _list_projects(case: NativeAcceptance, _state: State, path: str) -> dict[str, Any]:
    return case.worker.call("project.list", {"folder": path})


def _recovery_folder(_case: NativeAcceptance, _state: State, path: Path) -> None:
    path.mkdir(parents=True, exist_ok=True)


def _list_recovery(case: NativeAcceptance, _state: State, path: str) -> dict[str, Any]:
    return case.worker.call("recovery.list", {"recovery_directory": path})


def _list_cache(case: NativeAcceptance, _state: State, path: str) -> dict[str, Any]:
    return case.worker.call("media_cache.preview", {"cache_directory": path})


def _packaged(case: NativeAcceptance) -> State:
    existing = case.workspace / "rig-package"
    return {"package": existing if existing.is_dir() else _package_scene(case)}


def _scene_file(_case: NativeAcceptance, state: State, path: Path) -> None:
    package: Path = state["package"]
    shutil.copyfile(package / "scene.tnz", path)
    if not (path.parent / "assets").exists():
        shutil.copytree(package / "assets", path.parent / "assets")


def _open_read_only(case: NativeAcceptance, _state: State, path: str) -> dict[str, Any]:
    response = invoke(case, "scene.open_read_only", None, path=path, project_id="standalone")
    result = response.get("result")
    if isinstance(result, dict):
        case.revisions[result["document_id"]] = result["revision"]
        invoke(case, "scene.discard", result["document_id"])
    return response


def _document(case: NativeAcceptance) -> State:
    return {"document": case.create("Boundary")}


def _populated(case: NativeAcceptance) -> State:
    document, level, _column = case.populated_scene()
    return {"document": document, "level": level["level_id"], "drawing": 1}


def _drawing(state: State) -> dict[str, Any]:
    state["drawing"] += 1
    return {"number": state["drawing"], "suffix": ""}


def _level_import(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    name = _name(case, "Level")
    return invoke(case, "level.import", state["document"], path=path, name=name, dpi=120)


def _png_import(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    return invoke(
        case,
        "raster.import_png",
        state["document"],
        level_id=state["level"],
        drawing_id=_drawing(state),
        path=path,
        dpi=120,
    )


def _vector_level(case: NativeAcceptance) -> State:
    document = case.create("Boundary")
    level = case.mutate("level.create", document, name="Ink", format="vector")
    return {"document": document, "level": level["level_id"]}


def _texture_create(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    return invoke(
        case,
        "palette.texture_style.create",
        state["document"],
        level_id=state["level"],
        name=_name(case, "Texture"),
        page_index=0,
        path=path,
        color={"r": 255, "g": 255, "b": 255, "a": 255},
        params=[],
    )


def _png_export(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    drawing = {"number": 1, "suffix": ""}
    return invoke(
        case,
        "raster.export_png",
        state["document"],
        level_id=state["level"],
        drawing_id=drawing,
        path=path,
    )


def _source_folder(_case: NativeAcceptance, _state: State, path: Path) -> None:
    path.mkdir(parents=True, exist_ok=True)
    write_fixture(path / "a.png")


def _intake_preflight(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    params = {"document_id": state["document"], "source_directory": path, "file_names": ["a.png"]}
    return case.worker.call("intake.preflight", params)


def _intake_import(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    return invoke(
        case,
        "intake.import",
        state["document"],
        source_directory=path,
        file_names=["a.png"],
        name=_name(case, "Intake"),
        storage="copy",
        on_existing="refuse",
        dpi_policy="value",
        dpi=120,
        exposure="none",
    )


def _relink_probe(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    params = case.write_params(
        state["document"],
        {"level_id": state["level"], "source_directory": path, "file_names": ["a.png"]},
    )
    return _job_done(case, case.worker.call("cast.relink.probe", params))


CLEANUP_SETTINGS: dict[str, Any] = {
    "line_processing": "none",
    "camera": {"width_px": 64, "height_px": 64, "width_inch": 0.64},
    "rotate": 0,
    "flip_x": False,
    "flip_y": False,
    "offset_x": 0,
    "offset_y": 0,
    "autocenter": {"type": "none"},
    "sharpness": 90,
    "despeckling": 0,
    "antialias": "standard",
    "on_empty_drawing": "keep",
}
CONVERSION_SETTINGS: dict[str, dict[str, Any]] = {
    "conversion.vectorize": {
        "mode": "centerline",
        "threshold": 8,
        "accuracy": 9,
        "despeckling": 5,
        "max_thickness": 200,
        "thickness_ratio_first": 100,
        "thickness_ratio_last": 100,
        "make_frame": False,
        "paint_fill": False,
        "align_boundary_strokes": False,
    },
    "conversion.to_toonz_raster": {
        "antialias": "keep",
        "color_tolerance": 0,
        "autoclose": False,
        "dpi": 100,
    },
    "cleanup.submit": CLEANUP_SETTINGS,
    "cleanup.preview": CLEANUP_SETTINGS,
}


def _scan_job(method: str) -> Callable[[NativeAcceptance, State, str], dict[str, Any]]:
    """Start a conversion job on one scan file; a started job is waited for and released,
    so the next call finds the conversion lane free."""

    def drive(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
        params = case.write_params(
            state["document"],
            {
                "source": {
                    "kind": "files",
                    "files": [{"path": path, "drawing": {"number": 1, "suffix": ""}}],
                    "source_dpi": 100,
                },
                "settings": CONVERSION_SETTINGS[method],
                "on_drawing_failure": "continue",
                **({"view": "processed"} if method == "cleanup.preview" else {}),
            },
        )
        return _job_done(case, case.worker.call(method, params))

    return drive


SQUARE_SVG = (
    '<svg xmlns="http://www.w3.org/2000/svg" width="20" height="20">'
    '<path d="M2 2 L18 2 L18 18 L2 18 Z" fill="#ff0000"/></svg>'
)


def _svg(_case: NativeAcceptance, _state: State, path: Path) -> None:
    path.write_text(SQUARE_SVG, encoding="utf-8")


def _job_done(case: NativeAcceptance, response: dict[str, Any]) -> dict[str, Any]:
    """Wait for a started conversion job and release it, so the lane is free again.

    A conversion job reads and publishes caller paths after its call returned, so the
    outcome the file cases judge is the job's: a job that did not complete is returned
    as the error its failure names.
    """
    job = response.get("result", {}).get("job_id")
    if not job:
        return response
    final = case.wait_job(job)
    case.success("job.discard", case.write_params(None, {"job_id": job}))
    if final["status"] == "completed":
        return response
    failure = final.get("failure") or {}
    return {
        "id": response.get("id"),
        "error": {
            "code": failure.get("code", final["status"]),
            "message": failure.get("message", ""),
            "details": {"job_id": job, "status": final["status"], "phase": failure.get("phase")},
        },
    }


def _svg_import(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    params = case.write_params(
        state["document"],
        {
            "source": {
                "kind": "files",
                "files": [{"path": path, "drawing": {"number": 1, "suffix": ""}}],
            },
            "on_unsupported_content": "import_with_report",
            "on_drawing_failure": "continue",
        },
    )
    return _job_done(case, case.worker.call("conversion.svg_import", params))


def _svg_export_job(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    params = case.write_params(
        state["document"],
        {
            "source": {"kind": "level", "level_id": state["target"]["level_id"]},
            "output_directory": path,
            "stroke_mode": "centerline",
            "opacity_raster_scale": 4,
            "on_drawing_failure": "continue",
        },
    )
    return _job_done(case, case.worker.call("conversion.svg_export", params))


def _directory(_case: NativeAcceptance, _state: State, path: Path) -> None:
    path.mkdir(parents=True, exist_ok=True)


def _vector(case: NativeAcceptance) -> State:
    document, target = _vector_fixture(case)
    return {"document": document, "target": target}


def _svg_export(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    return invoke(
        case,
        "vector.export_svg",
        state["document"],
        **state["target"],
        path=path,
        stroke_mode="outline",
    )


def _audio_import(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    return invoke(case, "audio.import", state["document"], path=path, name=_name(case, "Sound"))


def _curve_import(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    return invoke(
        case,
        "curve_data.import",
        state["document"],
        path=path,
        name=_name(case, "Curve"),
        format={"separator": "comma", "header_rows": 0},
    )


def _effect_resource_import(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    return invoke(
        case, "resource.import", state["document"], kind="lut", path=path, name=_name(case, "Lut")
    )


def _lipsync_import(case: NativeAcceptance, _state: State, path: str) -> dict[str, Any]:
    return invoke(
        case,
        "lipsync.import",
        None,
        path=path,
        format="rhubarb_tsv",
        shape_set="rhubarb_basic",
    )


def _mixable(case: NativeAcceptance) -> State:
    document = case.create("Boundary")
    source = case.inputs / "boundary-tone.wav"
    source.write_bytes(wav_file(tone(48000, "pcm_s16", 48000)))
    level = case.mutate("audio.import", document, path=str(source), name="Tone")["source"]
    column = case.mutate("audio.column.create", document, name="Sound", volume_permille=1000)
    placement = {"timeline_start_frame": 0, "source_start_frame": 0, "frame_count": 12}
    case.mutate(
        "audio.clip.place",
        document,
        column_id=column["column"]["column_id"],
        level_id=level["level_id"],
        placement=placement,
        overlap_policy="reject",
    )
    return {"document": document}


def _mixdown(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    return invoke(
        case,
        "audio.mixdown",
        state["document"],
        start_frame=0,
        end_frame=6,
        output_path=path,
        format_policy="native_mix",
    )


def _save_copy(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    return invoke(case, "scene.save_copy", state["document"], directory=path)


def _with_effect(case: NativeAcceptance) -> State:
    state = _document(case)
    effect = case.mutate("fx.create", state["document"], type="STD_blurFx")
    state["fx"] = effect["fx_id"]
    return state


def _preset_save(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    return invoke(case, "fx.preset.save", state["document"], fx_id=state["fx"], directory=path)


def _preset_apply(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    return invoke(case, "fx.preset.apply", state["document"], fx_id=state["fx"], directory=path)


def _publish_package(case: NativeAcceptance, state: State, path: Path) -> None:
    case.mutate("scene.save_copy", state["document"], directory=str(path))


def _publish_preset(case: NativeAcceptance, state: State, path: Path) -> None:
    case.mutate("fx.preset.save", state["document"], fx_id=state["fx"], directory=str(path))


def _open_package(case: NativeAcceptance, _state: State, path: str) -> dict[str, Any]:
    return invoke(case, "scene.open", None, path=path)


def _package_info(case: NativeAcceptance, _state: State, path: str) -> dict[str, Any]:
    return case.worker.call("scene.package_info", {"path": path})


def _nested(case: NativeAcceptance) -> State:
    """A document with one sub-xsheet whose sheet shows a drawing."""
    document, level, _column = case.populated_scene()
    created = case.mutate(
        "subxsheet.create",
        document,
        name="Nest",
        column_position=0,
        start_row=0,
        source={"kind": "empty", "camera": "match_parent"},
    )
    definition = created["definition"]["level_id"]
    path = [{"column_id": created["instance_column_id"], "level_id": definition}]
    inner = case.mutate("column.create", document, name="Inner", sheet_path=path)
    case.mutate(
        "column.expose",
        document,
        column_id=inner["column_id"],
        level_id=level["level_id"],
        drawing_id={"number": 1, "suffix": ""},
        start_frame=0,
        length=2,
        sheet_path=path,
    )
    return {"document": document, "definition": definition}


def _export(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    return invoke(
        case,
        "subxsheet.export_package",
        state["document"],
        level_id=state["definition"],
        directory=path,
    )


def _publish_export(case: NativeAcceptance, state: State, path: Path) -> None:
    case.mutate(
        "subxsheet.export_package",
        state["document"],
        level_id=state["definition"],
        directory=str(path),
    )


def _nest_package(case: NativeAcceptance, state: State, path: str) -> dict[str, Any]:
    source = {
        "kind": "package",
        "path": path,
        "camera": "keep_source",
        "level_collision": "rename",
    }
    return invoke(
        case,
        "subxsheet.create",
        state["document"],
        name=_name(case, "Nested"),
        column_position=0,
        start_row=0,
        source=source,
    )


READ_ONLY_REFUSED = frozenset({"not_found", "invalid_path", "invalid_scene", "unsupported_type"})
SOURCE_MISSING = frozenset({"not_found", "invalid_path", "io_error"})
INPUT_MISSING = frozenset({"invalid_asset", "io_error", "asset_unavailable", "invalid_params"})
OUTPUT_FAILED = frozenset(
    {"io_error", "missing_parent", "package_write_failed", "PRESET_WRITE_FAILED"}
)
UNREGISTERED = frozenset(
    {"unregistered_package", "UNREGISTERED_PRESET", "INVALID_PRESET", "invalid_package"}
)

PATH_TOOLS: dict[str, PathTool] = {
    tool.name: tool
    for tool in (
        *(
            PathTool(
                method,
                ("source.files.[].path",),
                "read",
                ".png",
                INPUT_MISSING,
                _document,
                _scan_job(method),
                _png,
            )
            for method in CONVERSION_SETTINGS
        ),
        PathTool(
            "conversion.svg_import",
            ("source.files.[].path",),
            "read",
            ".svg",
            INPUT_MISSING,
            _document,
            _svg_import,
            _svg,
        ),
        PathTool(
            "conversion.svg_export",
            ("output_directory",),
            "write",
            "",
            OUTPUT_FAILED | {"already_exists", "missing_parent"},
            _vector,
            _svg_export_job,
            _directory,
        ),
        PathTool(
            "level.import", ("path",), "read", ".png", INPUT_MISSING, _document, _level_import, _png
        ),
        PathTool(
            "raster.import_png",
            ("path",),
            "read",
            ".png",
            INPUT_MISSING,
            _populated,
            _png_import,
            _png,
        ),
        PathTool(
            "palette.texture_style.create",
            ("path",),
            "read",
            ".png",
            INPUT_MISSING,
            _vector_level,
            _texture_create,
            _png,
        ),
        PathTool(
            "audio.import", ("path",), "read", ".wav", INPUT_MISSING, _document, _audio_import, _wav
        ),
        PathTool(
            "curve_data.import",
            ("path",),
            "read",
            ".csv",
            INPUT_MISSING | {"not_found"},
            _document,
            _curve_import,
            _csv,
        ),
        PathTool(
            "resource.import",
            ("path",),
            "read",
            ".cube",
            INPUT_MISSING | {"not_found", "unsupported_format"},
            _document,
            _effect_resource_import,
            _cube,
        ),
        PathTool(
            "intake.preflight",
            ("source_directory",),
            "read",
            "",
            SOURCE_MISSING,
            _document,
            _intake_preflight,
            _source_folder,
            pinned=False,
        ),
        PathTool(
            "intake.import",
            ("source_directory",),
            "read",
            "",
            SOURCE_MISSING,
            _document,
            _intake_import,
            _source_folder,
            pinned=False,
        ),
        PathTool(
            "cast.relink.probe",
            ("source_directory",),
            "read",
            "",
            SOURCE_MISSING,
            _populated,
            _relink_probe,
            _source_folder,
            pinned=False,
        ),
        PathTool(
            "vector.export_svg",
            ("path",),
            "write",
            ".svg",
            OUTPUT_FAILED,
            _vector,
            _svg_export,
            _file,
        ),
        PathTool(
            "brush.preset.import",
            ("path",),
            "read",
            ".txt",
            INPUT_MISSING,
            _preset_root,
            _preset_import,
            _preset_file,
        ),
        PathTool(
            "brush.resource.import",
            ("path",),
            "read",
            ".myb",
            INPUT_MISSING,
            _library_root,
            _resource_import,
            _myb_file,
        ),
        PathTool(
            "brush.tip.import_abr",
            ("path",),
            "read",
            ".abr",
            INPUT_MISSING,
            _library_root,
            _abr_import,
            _abr,
        ),
        PathTool(
            "lipsync.import",
            ("path",),
            "read",
            ".tsv",
            INPUT_MISSING,
            _document,
            _lipsync_import,
            _timing,
        ),
        PathTool(
            "project.list",
            ("folder",),
            "read",
            "",
            READ_ONLY_REFUSED,
            _document,
            _list_projects,
            _project_folder,
            pinned=False,
        ),
        PathTool(
            "recovery.list",
            ("recovery_directory",),
            "read",
            "",
            READ_ONLY_REFUSED,
            _document,
            _list_recovery,
            _recovery_folder,
            pinned=False,
        ),
        PathTool(
            "media_cache.preview",
            ("cache_directory",),
            "read",
            "",
            READ_ONLY_REFUSED,
            _document,
            _list_cache,
            _recovery_folder,
            pinned=False,
        ),
        PathTool(
            "scene.open_read_only",
            ("path",),
            "read",
            ".tnz",
            READ_ONLY_REFUSED,
            _packaged,
            _open_read_only,
            _scene_file,
            pinned=False,
        ),
        PathTool(
            "raster.export_png",
            ("path",),
            "write",
            ".png",
            OUTPUT_FAILED,
            _populated,
            _png_export,
            _file,
        ),
        PathTool(
            "audio.mixdown",
            ("output_path",),
            "write",
            ".wav",
            OUTPUT_FAILED,
            _mixable,
            _mixdown,
            _file,
        ),
        PathTool(
            "scene.save_copy",
            ("directory",),
            "write",
            "",
            OUTPUT_FAILED,
            _document,
            _save_copy,
            _directory,
        ),
        PathTool(
            "fx.preset.save",
            ("directory",),
            "write",
            "",
            OUTPUT_FAILED,
            _with_effect,
            _preset_save,
            _directory,
        ),
        PathTool(
            "scene.open",
            ("path",),
            "published",
            "",
            UNREGISTERED,
            _document,
            _open_package,
            _publish_package,
        ),
        PathTool(
            "scene.package_info",
            ("path",),
            "published",
            "",
            UNREGISTERED,
            _document,
            _package_info,
            _publish_package,
        ),
        PathTool(
            "subxsheet.export_package",
            ("directory",),
            "write",
            "",
            OUTPUT_FAILED,
            _nested,
            _export,
            _directory,
        ),
        PathTool(
            "subxsheet.create",
            ("source.path",),
            "published",
            "",
            UNREGISTERED,
            _nested,
            _nest_package,
            _publish_export,
        ),
        PathTool(
            "fx.preset.apply",
            ("directory",),
            "published",
            "",
            UNREGISTERED,
            _with_effect,
            _preset_apply,
            _publish_preset,
        ),
    )
}

SHARED_TOOLS = {
    "shared.roots": (),
    "studio_palette.list": ("root", "folder"),
    "studio_palette.inspect": ("root", "path"),
    "studio_palette.find": (),
    "library.list": (),
    "library.inspect": (),
    "library.thumbnail": (),
    "library.preview": (),
    "library.publish": (),
    "library.rename": (),
    "library.delete": (),
    "library.insert": (),
    "library.pose_set.publish": (),
    "library.pose_set.load": (),
    "brush.preset.list": (),
    "brush.preset.inspect": (),
    "brush.resource.list": (),
    "brush.resource.inspect": ("root", "path"),
    "brush.preset.create": (),
    "brush.preset.update": (),
    "brush.preset.delete": (),
    "brush.preset.import": ("root", "path"),
    "brush.preset.apply": (),
    "brush.resource.import": ("root", "path"),
    "brush.tip.import_abr": ("root", "path"),
    "shared.consumers": (),
    "studio_palette.publish": ("root",),
    "studio_palette.import": ("root", "source_path"),
    "studio_palette.folder.create": ("root",),
    "studio_palette.preview": ("request.root",),
    "studio_palette.update": ("root",),
    "studio_palette.reference_colors.apply": ("root",),
    "studio_palette.move": ("root",),
    "studio_palette.delete": ("root",),
    "studio_palette.folder.delete": ("root",),
    "palette.links": (),
    "palette.studio.load": ("source.root",),
    "palette.link.set": (),
    "palette.link.update": ("sources.[].root",),
    "palette.reference_colors.apply": (),
    "palette.color_model.inspect": (),
    "palette.color_model.set": ("image_path",),
    "palette.color_model.repick": (),
    "palette.color_model.remove": (),
}
HANDLE_TOOLS = {"artifact.read": ("artifact_id",)}
PROJECT_TOOLS = {
    "project.scenes": ("folder",),
    "project.create": ("directory", "folders.[].path"),
    "project.duplicate": ("directory",),
}
# Package tools whose path cases live in mcp_collection_cases.py (preflight) and
# mcp_cleanup_cases.py (removal), not yet in the boundary matrix.
PACKAGE_TOOLS = {"scene.save_preflight": ("directory",), "package.remove": ("directory",)}
# Delivery tools take a destination below an output root only; their boundary cases live in
# mcp_delivery_cases.py, as mcp_output_root_cases.py holds the package tools' output-root rows.
DELIVERY_TOOLS = {
    "delivery.preflight": ("destination.path",),
    "delivery.publish": ("destination.path",),
}


# A tool that runs a configured program on a file reads its path only when the worker has the
# program; its boundary cases live in mcp_audio_decode_cases.py, which starts such a worker.
PROGRAM_TOOLS = {"audio.decode": ("path",)}


def path_parameters(schema: Any, prefix: str = "") -> list[str]:
    """Return the dotted names of every property in a schema that names a file system path."""
    found: list[str] = []
    if not isinstance(schema, dict):
        return found
    for key, value in schema.get("properties", {}).items():
        # A patterned string is a name (an output root's), never a path.
        named = isinstance(value, dict) and "pattern" in value
        if PATH_PARAMETER.search(key) and not named and value.get("type") == "string":
            found.append(prefix + key)
        found.extend(path_parameters(value, f"{prefix}{key}."))
    found.extend(path_parameters(schema.get("items"), f"{prefix}[]."))
    return found


# The tables of tools whose path parameters other case files cover, and where to extend them.
SEPARATE_CASES = (
    (PACKAGE_TOOLS, "its cases and PACKAGE_TOOLS in ci-scripts/mcp_file_tools.py"),
    (
        DELIVERY_TOOLS,
        "its cases in ci-scripts/mcp_delivery_cases.py and DELIVERY_TOOLS in mcp_file_tools.py",
    ),
    (
        PROJECT_TOOLS,
        "its cases in ci-scripts/mcp_file_project_cases.py and PROJECT_TOOLS in mcp_file_tools.py",
    ),
    (
        PROGRAM_TOOLS,
        "its cases in ci-scripts/mcp_audio_decode_cases.py and PROGRAM_TOOLS in mcp_file_tools.py",
    ),
)


def _separate_problem(name: str, found: tuple[str, ...]) -> str | None:
    """None for a tool no separate table lists; else its problem, or an empty string."""
    for table, where in SEPARATE_CASES:
        if name in table:
            if table[name] == found:
                return ""
            return f"{name} now takes path parameters {list(found)}: extend {where}"
    return None


def _tool_problem(tool: dict[str, Any]) -> str:
    """Return what is wrong with one catalog tool's coverage, or an empty string."""
    name = tool["name"]
    found = tuple(path_parameters(tool["inputSchema"]))
    if tool.get("toolset") == SHARED_TOOLSET:
        if name in SHARED_TOOLS:
            return ""
        return (
            f"{name} is a new shared-library tool: add it to SHARED_TOOLS in "
            "ci-scripts/mcp_file_tools.py and give it cases in mcp_file_shared_cases.py"
        )
    separate = _separate_problem(name, found)
    if separate is not None:
        return separate
    covered = PATH_TOOLS[name].parameters if name in PATH_TOOLS else None
    if found and covered != found and name not in SHARED_TOOLS:
        return (
            f"{name} takes path parameters {list(found)}: add or fix its PathTool entry in "
            "ci-scripts/mcp_file_tools.py (mode, suffix, prepare, drive and place) so the "
            "boundary matrix drives it"
        )
    return ""


def unqualified_tools(tools: list[dict[str, Any]]) -> list[str]:
    """Return what is wrong between the catalog and the qualification table, as messages."""
    problems = [message for tool in tools if (message := _tool_problem(tool))]
    names = {tool["name"] for tool in tools}
    qualified = (
        set(PATH_TOOLS)
        | set(SHARED_TOOLS)
        | set(HANDLE_TOOLS)
        | set(PROJECT_TOOLS)
        | set(PACKAGE_TOOLS)
        | set(DELIVERY_TOOLS)
        | set(PROGRAM_TOOLS)
    )
    for name in sorted(qualified - names):
        problems.append(f"{name} is qualified in mcp_file_tools.py but absent from the catalog")
    return problems
