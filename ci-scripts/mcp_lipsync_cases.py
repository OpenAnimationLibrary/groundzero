"""Exercise lip-sync timing import and application through the actual worker."""

from __future__ import annotations

import hashlib
import json
import shutil
import subprocess
import sys
from dataclasses import dataclass
from fractions import Fraction
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_audio_model import constant, tone, wav_file
from mcp_case import acceptance_case
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

EXTENDED = ("A", "B", "C", "D", "E", "F", "G", "H", "X")
PRESTON = ("ai", "e", "o", "u", "fv", "l", "mbp", "wq", "etc", "rest")


@dataclass(frozen=True)
class Cue:
    start: int
    shape: str
    end: int | None = None


def _drawing(number: int) -> dict[str, Any]:
    return {"number": number, "suffix": ""}


def _seconds(micro: int) -> str:
    return f"{micro // 1_000_000}.{micro % 1_000_000:06d}"


def dat_file(cues: list[Cue]) -> bytes:
    lines = ["MohoSwitch1", *(f"{cue.start} {cue.shape}" for cue in cues), ""]
    return "\r\n".join(lines).encode()


def tsv_file(cues: list[Cue]) -> bytes:
    return "".join(f"{_seconds(cue.start)}\t{cue.shape}\n" for cue in cues).encode()


def json_file(cues: list[Cue]) -> bytes:
    mouth = [
        {"start": cue.start / 1e6, "end": (cue.end or 0) / 1e6, "value": cue.shape} for cue in cues
    ]
    return json.dumps(
        {"metadata": {"soundFile": "line.wav", "duration": 2.5}, "mouthCues": mouth}
    ).encode()


@dataclass(frozen=True)
class Timing:
    start: int
    fps: Fraction
    frames: bool
    hold: int | None = None


def _frame(timing: Timing, value: int) -> int:
    if timing.frames:
        return timing.start + value - 1
    return timing.start + int(Fraction(value, 1_000_000) * timing.fps)


def oracle_spans(cues: list[Cue], timing: Timing) -> tuple[list[tuple[int, int, str]], list[int]]:
    """Return (first, last, shape) spans and dropped cue indices with exact rationals."""
    spans: list[tuple[int, int, str]] = []
    dropped: list[int] = []
    for index, cue in enumerate(cues):
        first = _frame(timing, cue.start)
        if index + 1 < len(cues):
            following = _frame(timing, cues[index + 1].start)
        elif timing.hold is not None:
            following = timing.hold + 1
        elif cue.end is not None and not timing.frames:
            following = _frame(timing, cue.end)
        else:
            following = first + 1
        if following > first:
            spans.append((first, following - 1, cue.shape))
        else:
            dropped.append(index)
    return spans, dropped


def oracle_runs(spans: list[tuple[int, int, str]], mapping: dict[str, int]) -> list[list[Any]]:
    runs: list[list[Any]] = []
    for first, last, shape in spans:
        number = mapping[shape]
        if runs and runs[-1][2] == number and runs[-1][1] + 1 == first:
            runs[-1][1] = last
        else:
            runs.append([first, last, number, ""])
    return runs


def _runs_sha256(runs: list[list[Any]]) -> str:
    return hashlib.sha256(json.dumps(runs, separators=(",", ":")).encode()).hexdigest()


def _drawing_scene(case: NativeAcceptance, fps: float, drawings: int) -> tuple[str, str, str]:
    document = case.mutate(
        "scene.create", None, name="Lipsync", width_px=32, height_px=32, frame_rate=fps
    )["document_id"]
    level = case.mutate("level.create", document, name="Mouth", format="vector")["level_id"]
    for number in range(1, drawings + 1):
        case.mutate(
            "drawing.create",
            document,
            level_id=level,
            drawing_id=_drawing(number),
            format="vector",
        )
    column = case.mutate("column.create", document, name="Lips")["column_id"]
    return document, level, column


def _import(case: NativeAcceptance, name: str, data: bytes, **params: Any) -> dict[str, Any]:
    path = case.inputs / name
    path.write_bytes(data)
    imported = case.mutate("lipsync.import", None, path=str(path), **params)
    case.assertNotIn("label", imported, "the worker only parsed this file; no recognizer ran")
    return imported


def _apply_params(
    level: str, column: str, analysis: str, fps: float, start: int, mapping: dict[str, int]
) -> dict[str, Any]:
    return {
        "analysis_id": analysis,
        "column_id": column,
        "level_id": level,
        "start_frame": start,
        "expected_frame_rate": fps,
        "mapping": [{"shape": s, "drawing_id": _drawing(n)} for s, n in mapping.items()],
        "unmapped_policy": {"kind": "reject"},
        "end_policy": {"kind": "last_cue_end"},
        "overwrite": "replace_range",
    }


def _cell_runs(case: NativeAcceptance, document: str, column: str, first: int, last: int) -> list:
    cells = case.success(
        "column.cells",
        {
            "document_id": document,
            "column_id": column,
            "start_frame": first,
            "length": last - first + 1,
        },
    )["cells"]
    runs: list[list[Any]] = []
    for cell in cells:
        number = None if cell["empty"] else cell["drawing_id"]["number"]
        if runs and runs[-1][2] == number and runs[-1][1] + 1 == cell["frame"]:
            runs[-1][1] = cell["frame"]
        else:
            runs.append([cell["frame"], cell["frame"], number, ""])
    return runs


def _check_apply(
    case: NativeAcceptance,
    document: str,
    column: str,
    result: dict[str, Any],
    runs: list[list[Any]],
) -> None:
    case.assertEqual(result["runs_sha256"], _runs_sha256(runs))
    case.assertEqual(result["runs_count"], len(runs))
    case.assertEqual((result["first_frame"], result["last_frame"]), (runs[0][0], runs[-1][1]))
    padded = _cell_runs(case, document, column, runs[0][0] - 1, runs[-1][1] + 1)
    case.assertEqual(padded[1:-1], runs)
    case.assertIsNone(padded[0][2])
    case.assertIsNone(padded[-1][2])


DAT_CUES = [
    Cue(1, "rest"),
    Cue(4, "ai"),
    Cue(6, "e"),
    Cue(9, "other"),
    Cue(12, "MBP"),
    Cue(15, "rest"),
]
DAT_MAPPING = {"rest": 1, "ai": 2, "e": 3, "etc": 4, "mbp": 5}


@acceptance_case
def lipsync_dat_import_inspect_and_apply(case: NativeAcceptance) -> None:
    """Apply a Papagayo file from its first key's frame and keep it through a package."""
    document, level, column = _drawing_scene(case, 24, 5)
    imported = _import(
        case,
        "speech.dat",
        dat_file(DAT_CUES),
        format="papagayo_dat",
        shape_set="preston_blair",
        frame_rate=24,
    )
    case.assertEqual(imported["cue_count"], 6)
    case.assertEqual(imported["shapes_used"], ["ai", "e", "mbp", "etc", "rest"])
    case.assertEqual(
        imported["timebase"], {"kind": "frames", "frame_rate": 24, "first_frame_number": 1}
    )
    case.assertIsNone(imported["linked_source"])
    page = case.success(
        "lipsync.inspect", {"analysis_id": imported["analysis_id"], "offset": 2, "limit": 3}
    )
    case.assertEqual([cue["shape"] for cue in page["cues"]], ["e", "etc", "mbp"])
    case.assertEqual(page["next_offset"], 5)
    canonical = [
        Cue(c.start, {"other": "etc", "MBP": "mbp"}.get(c.shape, c.shape)) for c in DAT_CUES
    ]
    spans, dropped = oracle_spans(canonical, Timing(10, Fraction(24), True))
    runs = oracle_runs(spans, DAT_MAPPING)
    request = case.write_params(
        document, _apply_params(level, column, imported["analysis_id"], 24, 10, DAT_MAPPING)
    )
    applied = case.success("lipsync.apply", request)
    case.revisions[document] = applied["revision"]
    case.assertEqual((applied["dropped_cue_count"], dropped), (0, []))
    _check_apply(case, document, column, applied, runs)
    case.assertEqual(case.success("lipsync.apply", request), applied)
    conflict = dict(request, start_frame=11)
    case.assertEqual(case.failure("lipsync.apply", conflict)["code"], "operation_conflict")
    again = case.mutate(
        "lipsync.apply",
        document,
        **_apply_params(level, column, imported["analysis_id"], 24, 10, DAT_MAPPING),
    )
    case.assertEqual((again["changed"], again["revision"]), (False, applied["revision"]))
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "lips"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    case.assertEqual(
        _cell_runs(
            case,
            reopened,
            case.success("scene.summary", {"document_id": reopened})["columns"][0]["column_id"],
            10,
            24,
        ),
        runs,
    )


SHORT_CUES = [Cue(1, "mbp"), Cue(3, "ai"), Cue(5, "etc")]


def _dat(case: NativeAcceptance, name: str, cues: list[Cue]) -> str:
    imported = _import(
        case,
        name,
        dat_file(cues),
        format="papagayo_dat",
        shape_set="preston_blair",
        frame_rate=24,
    )
    return imported["analysis_id"]


@acceptance_case
def lipsync_apply_is_undone_by_applying_the_earlier_analysis_or_a_package(
    case: NativeAcceptance,
) -> None:
    """The cells an apply replaced come back by applying the earlier analysis again (PRD-13 #4).

    lipsync.apply returns no inverse and the worker keeps no history (D-AU7-13), but an analysis
    is immutable: a shorter one written over a longer one is undone by applying the longer one
    again, and a package saved before the second apply holds the same cells.
    """
    document, level, column = _drawing_scene(case, 24, 5)
    longer = _dat(case, "longer.dat", DAT_CUES)
    shorter = _dat(case, "shorter.dat", SHORT_CUES)
    first = case.mutate(
        "lipsync.apply", document, **_apply_params(level, column, longer, 24, 10, DAT_MAPPING)
    )
    before = _cell_runs(case, document, column, 9, 25)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "lips-before"))
    second = case.mutate(
        "lipsync.apply", document, **_apply_params(level, column, shorter, 24, 10, DAT_MAPPING)
    )
    case.assertTrue(second["changed"])
    case.assertNotEqual(second["runs_sha256"], first["runs_sha256"])
    case.assertNotEqual(_cell_runs(case, document, column, 9, 25), before)
    undone = case.mutate(
        "lipsync.apply", document, **_apply_params(level, column, longer, 24, 10, DAT_MAPPING)
    )
    case.assertTrue(undone["changed"])
    case.assertEqual(undone["runs_sha256"], first["runs_sha256"])
    case.assertEqual(_cell_runs(case, document, column, 9, 25), before)
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    columns = case.success("scene.summary", {"document_id": reopened})["columns"]
    case.assertEqual(_cell_runs(case, reopened, columns[0]["column_id"], 9, 25), before)


def _boundary_cues(fps: Fraction, frames: int) -> list[Cue]:
    starts: list[int] = [0]
    for frame in range(1, frames):
        boundary = Fraction(frame, 1) / fps * 1_000_000
        exact = int(boundary)
        for micro in (exact - 1, exact, exact + 1):
            if micro > starts[-1]:
                starts.append(micro)
    return [Cue(micro, EXTENDED[index % len(EXTENDED)]) for index, micro in enumerate(starts)]


def _linked_source(case: NativeAcceptance) -> tuple[str, dict[str, Any]]:
    owner = case.mutate("scene.create", None, name="Voice", frame_rate=24)["document_id"]
    path = case.inputs / "voice.wav"
    path.write_bytes(wav_file(constant(16000, "pcm_s16", 16000, 900)))
    source = case.mutate("audio.import", owner, path=str(path), name="Voice")["source"]
    link = {
        "document_id": owner,
        "expected_revision": case.revisions[owner],
        "level_id": source["level_id"],
    }
    return owner, {"link": link, "pcm": source["pcm_sha256"]}


def _rational_case(case: NativeAcceptance, text: str, link: dict[str, Any]) -> None:
    fps = Fraction(text)
    document, level, column = _drawing_scene(case, float(text), len(EXTENDED))
    mapping = {shape: index + 1 for index, shape in enumerate(EXTENDED)}
    # A cue exactly on a frame boundary that binary floating point misplaces.
    exact = {"23.976": 125_000_000, "29.97": 100_000_000, "12.5": 2_320_000}[text]
    cues = [*_boundary_cues(fps, 8), Cue(exact - 1, "G"), Cue(exact, "H")]
    tsv = _import(
        case,
        f"line-{text}.tsv",
        tsv_file(cues),
        format="rhubarb_tsv",
        shape_set="rhubarb_extended",
        source_link=link["link"],
    )
    case.assertEqual(tsv["linked_source"]["pcm_sha256"], link["pcm"])
    spans, dropped = oracle_spans(cues, Timing(3, fps, False))
    applied = case.mutate(
        "lipsync.apply",
        document,
        **_apply_params(level, column, tsv["analysis_id"], float(text), 3, mapping),
    )
    case.assertEqual(applied["dropped_cue_count"], len(dropped))
    case.assertEqual([cue["index"] for cue in applied["dropped_cues"]], dropped)
    _check_apply(case, document, column, applied, oracle_runs(spans, mapping))
    ends = [Cue(c.start, c.shape, n.start) for c, n in zip(cues, cues[1:], strict=False)]
    data = json_file(ends)
    analysis = _import(
        case, f"line-{text}.json", data, format="rhubarb_json", shape_set="rhubarb_extended"
    )["analysis_id"]
    start = 3200
    hold = _frame(Timing(start, fps, False), ends[-1].start) + 5
    params = _apply_params(level, column, analysis, float(text), start, mapping)
    params["end_policy"] = {"kind": "hold_until_frame", "frame": hold}
    held = case.mutate("lipsync.apply", document, **params)
    spans, _dropped = oracle_spans(ends, Timing(start, fps, False, hold))
    _check_apply(case, document, column, held, oracle_runs(spans, mapping))


@acceptance_case
def lipsync_rhubarb_rational_timing(case: NativeAcceptance) -> None:
    """Map microsecond cues to frames with exact rationals at 23.976, 29.97 and 12.5 fps."""
    owner, link = _linked_source(case)
    for text in ("23.976", "29.97", "12.5"):
        with case.subTest(frame_rate=text):
            _rational_case(case, text, link)
    analysis = _import(
        case,
        "stale.tsv",
        tsv_file([Cue(0, "A")]),
        format="rhubarb_tsv",
        shape_set="rhubarb_basic",
        source_link=link["link"],
    )["analysis_id"]
    document, level, column = _drawing_scene(case, 24, 1)
    case.mutate("scene.discard", owner)
    params = _apply_params(level, column, analysis, 24, 0, {"A": 1})
    error = case.failure("lipsync.apply", case.write_params(document, params))
    case.assertEqual(error["code"], "stale_analysis")


MALFORMED: tuple[tuple[str, bytes, dict[str, Any], str], ...] = (
    ("header.dat", b"1 rest\n", {"format": "papagayo_dat", "frame_rate": 24}, "invalid_asset"),
    (
        "order.dat",
        b"MohoSwitch1\n3 ai\n2 e\n",
        {"format": "papagayo_dat", "frame_rate": 24},
        "invalid_asset",
    ),
    (
        "noise.dat",
        b"MohoSwitch1\n1 ai\n# comment\n",
        {"format": "papagayo_dat", "frame_rate": 24},
        "invalid_asset",
    ),
    ("rate.dat", b"MohoSwitch1\n1 ai\n", {"format": "papagayo_dat"}, "invalid_params"),
    ("digits.tsv", b"0.1234567\tA\n", {"format": "rhubarb_tsv"}, "invalid_asset"),
    ("shape.tsv", b"0.00\tX\n", {"format": "rhubarb_tsv"}, "invalid_asset"),
    (
        "gap.json",
        json_file([Cue(0, "A", 100000), Cue(200000, "B", 300000)]),
        {"format": "rhubarb_json"},
        "invalid_asset",
    ),
    ("large.tsv", b"0" * (1024 * 1024 + 1), {"format": "rhubarb_tsv"}, "resource_limit"),
)


def _apply_rejections(
    case: NativeAcceptance, document: str, level: str, column: str, analysis: str
) -> None:
    sound_column = case.mutate("audio.column.create", document, name="Voice", volume_permille=1000)[
        "column"
    ]["column_id"]
    path = case.inputs / "own.wav"
    path.write_bytes(wav_file(constant(16000, "pcm_s16", 16000, 1)))
    sound = case.mutate("audio.import", document, path=str(path), name="Own")["source"]
    base = _apply_params(level, column, analysis, 24, 0, {"ai": 1, "etc": 2})
    for change, code in (
        ({"expected_frame_rate": 25}, "timing_conflict"),
        ({"mapping": [{"shape": "ai", "drawing_id": _drawing(1)}]}, "invalid_params"),
        (
            {
                "mapping": [
                    {"shape": "ai", "drawing_id": _drawing(1)},
                    {"shape": "etc", "drawing_id": _drawing(7)},
                ]
            },
            "missing_drawing",
        ),
        ({"column_id": sound_column}, "incompatible_column"),
        ({"level_id": sound["level_id"]}, "unsupported_level"),
        ({"analysis_id": "analysis_missing"}, "invalid_handle"),
        ({"end_policy": {"kind": "hold_until_frame", "frame": 0}}, "invalid_params"),
    ):
        with case.subTest(code=code, change=change):
            before = _cell_runs(case, document, column, 0, 8)
            error = case.failure("lipsync.apply", case.write_params(document, {**base, **change}))
            case.assertEqual(error["code"], code, error)
            case.assertEqual(_cell_runs(case, document, column, 0, 8), before)
            if code == "invalid_params" and "mapping" in change:
                case.assertEqual(error["details"]["unmapped_shapes"], ["etc"])
    case.mutate("column.update", document, column_id=column, locked=True)
    error = case.failure("lipsync.apply", case.write_params(document, base))
    case.assertEqual(error["code"], "locked")


@acceptance_case
def lipsync_rejections_preserve_cells(case: NativeAcceptance) -> None:
    """Refuse malformed files and invalid applies before any record or cell changes."""
    for name, data, params, code in MALFORMED:
        with case.subTest(file=name):
            path = case.inputs / name
            path.write_bytes(data)
            shape_set = "preston_blair" if name.endswith(".dat") else "rhubarb_basic"
            error = case.failure(
                "lipsync.import",
                case.write_params(None, {"path": str(path), "shape_set": shape_set, **params}),
            )
            case.assertEqual(error["code"], code, error)
            if code == "invalid_asset" and not name.endswith(".json"):
                case.assertIn("line", error["details"])
    document, level, column = _drawing_scene(case, 24, 2)
    analysis = _import(
        case,
        "short.dat",
        dat_file([Cue(1, "ai"), Cue(3, "etc")]),
        format="papagayo_dat",
        shape_set="preston_blair",
        frame_rate=24,
    )
    late = _import(
        case,
        "late.dat",
        dat_file([Cue(1, "ai")]),
        format="papagayo_dat",
        shape_set="preston_blair",
        frame_rate=25,
    )
    params = _apply_params(level, column, late["analysis_id"], 24, 0, {"ai": 1})
    error = case.failure("lipsync.apply", case.write_params(document, params))
    case.assertEqual(error["code"], "timing_conflict")
    _apply_rejections(case, document, level, column, analysis["analysis_id"])


# ---------------------------------------------------------------------------
# lipsync.analyze with the fake Rhubarb that the build places in its mcp-fixtures folder. A job
# runs only in a worker whose helpers are contained: through the SDK client on macOS, never on
# Linux (no OS sandbox), so the success and failure cases skip themselves otherwise.

FAKE_RHUBARB = "mcp_fake_rhubarb"
# The program name the worker looks for in a tool directory (executableFile adds .exe on Windows).
RHUBARB = "rhubarb.exe" if sys.platform == "win32" else "rhubarb"
EXECUTABLE = 0o755
READABLE = 0o644
DEADLINE_MS = 10000


def _tools(case: NativeAcceptance, name: str = "rhubarb-tools", sphinx: bool = True) -> Path:
    """A private tool directory holding a copy of the fake Rhubarb and a small res/ tree."""
    fake = case.program_fixture(FAKE_RHUBARB)
    directory = case.directory / name
    (directory / "res").mkdir(parents=True)
    shutil.copy2(fake, directory / RHUBARB)
    (directory / RHUBARB).chmod(EXECUTABLE)
    (directory / "res" / "words").write_bytes(b"words")
    (directory / "res" / "words").chmod(READABLE)
    if sphinx:
        (directory / "res" / "sphinx").mkdir()
        (directory / "res" / "sphinx" / "model").write_bytes(b"model")
        (directory / "res" / "sphinx" / "model").chmod(READABLE)
    return directory


def _recognizer_worker(case: NativeAcceptance, tools: Path | None, *extra: str) -> None:
    case.workspace = case.directory / f"recognizer-workspace-{len(list(case.directory.iterdir()))}"
    case.workspace.mkdir()
    arguments = (*(("--lipsync-tools", str(tools)) if tools else ()), *extra)
    log = case.workspace.with_suffix(".stderr.log")
    worker = Worker(case.executable, case.workspace, case.inputs, log, test_arguments=arguments)
    case.worker = worker
    case.addCleanup(worker.close)


def _contained(case: NativeAcceptance) -> bool:
    return bool(case.success("runtime.inspect", {})["sandbox"]["helpers_contained"])


def _require_contained(case: NativeAcceptance) -> None:
    if not _contained(case):
        case.skipTest(
            "this worker does not contain its helpers (a direct worker on macOS or Linux, or "
            "no OS sandbox on this platform); run in SDK mode"
        )


def _voice_scene(case: NativeAcceptance) -> tuple[str, str]:
    document = case.mutate("scene.create", None, name="Voice", frame_rate=24)["document_id"]
    path = case.inputs / "analysis-voice.wav"
    path.write_bytes(wav_file(tone(16000, "pcm_s16", 24000)))
    level = case.mutate("audio.import", document, path=str(path), name="Voice")["source"][
        "level_id"
    ]
    return document, level


def _analyze_params(level: str, dialog: str = "", **extra: Any) -> dict[str, Any]:
    return {
        "audio": {"kind": "source", "level_id": level},
        "dialog_text": dialog,
        "recognizer": "phonetic",
        "shape_set": "rhubarb_basic",
        **extra,
    }


def _start(case: NativeAcceptance, document: str, params: dict[str, Any]) -> dict[str, Any]:
    started = case.success("lipsync.analyze", case.write_params(document, params))
    case.assertEqual(started["kind"], "lipsync_analysis")
    case.assertEqual(started["lane"], "audio")
    case.assertEqual(started["executor"], "configured_program")
    case.assertEqual(started["document_id"], document)
    return started


def _job_directory(case: NativeAcceptance, job: str) -> Path:
    return case.workspace / "audio-jobs" / job


@acceptance_case
def analysis_job_with_fake_rhubarb(case: NativeAcceptance) -> None:
    """A source and a mix are analysed in a private job directory and apply with a fresh link.

    The job directory holds `input.wav`, `dialog.txt` and `output.json`; the analysis registers
    with the recognizer and a `source_link`; `lipsync.apply` writes its cells; a mix analysis
    applies while its mix is unchanged, at the revision it was made at and after a write, and
    is `stale_analysis` once the mix changes although its digest was kept before (W7P-4);
    `job.discard` removes the directory. Needs a contained worker (SDK mode on macOS).
    """
    _recognizer_worker(case, _tools(case))
    _require_contained(case)
    document, level = _voice_scene(case)
    started = _start(case, document, _analyze_params(level, "hello there"))
    directory = _job_directory(case, started["job_id"])
    case.assertEqual(case.wait_job(started["job_id"])["status"], "completed")
    case.assertEqual((directory / "dialog.txt").read_bytes(), b"hello there")
    case.assertTrue((directory / "input.wav").exists() and (directory / "output.json").exists())
    result = case.success("job.result", {"job_id": started["job_id"]})
    case.assertEqual(result["recognizer"], "phonetic")
    case.assertEqual(result["label"], "externally_generated")
    case.assertEqual(result["link"]["level_id"], level)
    case.assertEqual(result["rhubarb"]["version"], "1.13.0")
    case.assertEqual(result["dialog_sha256"], hashlib.sha256(b"hello there").hexdigest(), result)
    inspected = case.success(
        "lipsync.inspect", {"analysis_id": result["analysis_id"], "offset": 0, "limit": 4}
    )
    case.assertEqual(inspected["recognizer"], "phonetic")
    case.assertEqual(inspected["label"], "externally_generated")
    case.assertEqual([cue["shape"] for cue in inspected["cues"]], ["A", "B", "C", "D"])
    _apply_analysis(case, document, result["analysis_id"])
    _mix_analysis_goes_stale(case, document, level)
    case.success("job.discard", case.write_params(None, {"job_id": started["job_id"]}))
    case.assertFalse(directory.exists())


def _apply_analysis(case: NativeAcceptance, document: str, analysis: str) -> None:
    mouth = case.mutate("level.create", document, name="Mouth", format="vector")["level_id"]
    for number in range(1, 7):
        case.mutate(
            "drawing.create", document, level_id=mouth, drawing_id=_drawing(number), format="vector"
        )
    column = case.mutate("column.create", document, name="Lips")["column_id"]
    params = _apply_params(mouth, column, analysis, 24, 0, dict(zip("ABCDEF", range(1, 7))))
    applied = case.mutate("lipsync.apply", document, **params)
    case.assertGreater(applied["runs_count"], 1)


def _mix_analysis_goes_stale(case: NativeAcceptance, document: str, level: str) -> None:
    column = case.mutate("audio.column.create", document, name="Voice", volume_permille=1000)[
        "column"
    ]["column_id"]
    case.mutate(
        "audio.clip.place",
        document,
        column_id=column,
        level_id=level,
        overlap_policy="reject",
        placement={"timeline_start_frame": 0, "source_start_frame": 0, "frame_count": 24},
    )
    mouth = case.mutate("level.create", document, name="Mouth two", format="vector")["level_id"]
    case.mutate("drawing.create", document, level_id=mouth, drawing_id=_drawing(1), format="vector")
    targets = [
        case.mutate("column.create", document, name=f"Lips {name}")["column_id"]
        for name in ("two", "three", "four")
    ]
    mapping = dict.fromkeys("ABCDEF", 1)
    params = {**_analyze_params(level), "audio": {"kind": "mix", "start_frame": 0, "end_frame": 12}}
    started = _start(case, document, params)
    case.assertEqual(case.wait_job(started["job_id"])["status"], "completed")
    result = case.success("job.result", {"job_id": started["job_id"]})
    case.assertEqual(result["link"]["start_frame"], 0)
    case.assertNotIn("level_id", result["link"])
    analysis = result["analysis_id"]
    # The digest of the mix is kept per document revision (W7P-4): the first apply reads the
    # one the analysis made, the second comes after a write and mixes the range again.
    for target in targets[:2]:
        case.mutate(
            "lipsync.apply", document, **_apply_params(mouth, target, analysis, 24, 0, mapping)
        )
    case.mutate("audio.column.set_volume", document, column_id=column, volume_permille=500)
    stale = _apply_params(mouth, targets[2], analysis, 24, 0, mapping)
    error = case.failure("lipsync.apply", case.write_params(document, stale))
    case.assertEqual(error["code"], "stale_analysis")


@acceptance_case
def recognizer_unavailable_reasons(case: NativeAcceptance) -> None:
    """Each reason a recognizer cannot run is typed, and runtime.inspect reports the state.

    Not configured, a quarantined program (macOS), a digest that differs from the expected one, a
    resource changed after the pin, an unqualified version, a tree without the pocketsphinx
    models and a worker that cannot contain its helpers each answer `recognizer_unavailable`
    with `details.reason`, or show it in `runtime.inspect lipsync`.
    """
    document, level = _voice_scene(case)
    case.assertEqual(_refused(case, document, level), "not_configured")
    case.assertIs(case.capabilities()["lipsync_tools_configured"], False)
    case.assertIsNone(case.capabilities()["authority"]["lipsync_tools"])
    tools = _tools(case)
    _recognizer_worker(case, tools)
    document, level = _voice_scene(case)
    capabilities = case.capabilities()
    case.assertIs(capabilities["lipsync_tools_configured"], True)
    case.assertEqual(capabilities["authority"]["lipsync_tools"], tools.as_posix())
    report = case.success("runtime.inspect", {"probes": ["lipsync"]})["lipsync"]
    case.assertEqual(report["version"], "1.13.0")
    case.assertEqual(report["recognizers"], {"pocketsphinx": True, "phonetic": True})
    case.assertEqual(len(report["rhubarb"]["sha256"]), 64)
    case.assertEqual(report["res"]["files"], 2)
    if not _contained(case):
        case.assertEqual(_refused(case, document, level), "unsupported_containment")
    _digest_and_change_reasons(case)
    _version_and_models(case)


def _refused(case: NativeAcceptance, document: str, level: str) -> str:
    """The reason a phonetic analysis of the source is refused with `recognizer_unavailable`."""
    error = case.failure("lipsync.analyze", case.write_params(document, _analyze_params(level)))
    case.assertEqual(error["code"], "recognizer_unavailable", error)
    return str(error["details"]["reason"])


def _digest_and_change_reasons(case: NativeAcceptance) -> None:
    wrong = _tools(case, "rhubarb-digest")
    _recognizer_worker(case, wrong, "--lipsync-tools-sha256", f"rhubarb={'0' * 64},res={'0' * 64}")
    document, level = _voice_scene(case)
    case.assertEqual(_refused(case, document, level), "hash_mismatch")
    changed = _tools(case, "rhubarb-changed")
    _recognizer_worker(case, changed)
    document, level = _voice_scene(case)
    case.success("runtime.inspect", {"probes": ["lipsync"]})
    (changed / "res" / "words").write_bytes(b"other words")
    case.assertEqual(_refused(case, document, level), "changed")
    if sys.platform == "darwin":
        marked = _tools(case, "rhubarb-quarantined")
        program = marked / "rhubarb"
        subprocess.run(
            ["xattr", "-w", "com.apple.quarantine", "0081;00000000;Safari;", str(program)],
            check=True,
        )
        # The worker refuses a tool that is not executable when it starts (--lipsync-tools), so
        # the fixture stays executable: a missed quarantine check would analyse instead.
        _recognizer_worker(case, marked)
        document, level = _voice_scene(case)
        case.assertIn(_refused(case, document, level), {"quarantined", "tool_permissions"})


def _version_and_models(case: NativeAcceptance) -> None:
    old = _tools(case, "rhubarb-old", sphinx=False)
    (old / "res" / "fake-version").write_bytes(b"1.12.0\n")
    (old / "res" / "fake-version").chmod(READABLE)
    _recognizer_worker(case, old)
    report = case.success("runtime.inspect", {"probes": ["lipsync"]})["lipsync"]
    case.assertIn("unqualified_version", report["state"]["reasons"])
    models = _tools(case, "rhubarb-nomodels", sphinx=False)
    _recognizer_worker(case, models)
    report = case.success("runtime.inspect", {"probes": ["lipsync"]})["lipsync"]
    case.assertEqual(report["recognizers"], {"pocketsphinx": False, "phonetic": True})
    if _contained(case):
        document, level = _voice_scene(case)
        sent = case.write_params(document, _analyze_params(level, recognizer="pocketsphinx"))
        error = case.failure("lipsync.analyze", sent)
        case.assertEqual(error["details"]["reason"], "recognizer_missing")


FAILURES = (
    ("fake:exit", "exit_status", "failed"),
    ("fake:crash", "crashed", "failed"),
    ("fake:malformed", "malformed_output", "failed"),
    ("fake:big_output", "output_limit", "failed"),
    ("fake:big_stdout", "output_limit", "failed"),
    ("fake:big_stderr", "output_limit", "failed"),
    ("fake:memory", "memory", "failed"),
    ("fake:hang", "timeout", "deadline_exceeded"),
)


@acceptance_case
def recognizer_failures(case: NativeAcceptance) -> None:
    """Exit status, crash, memory, oversized and malformed output and a hang end typed.

    A failure is `recognizer_failed` with its `cause`; a run past `deadline_ms` is
    `deadline_exceeded`; every job directory is gone afterwards. Needs a contained worker.
    """
    _recognizer_worker(case, _tools(case))
    _require_contained(case)
    document, level = _voice_scene(case)
    for dialog, cause, status in FAILURES:
        with case.subTest(mode=dialog):
            params = _analyze_params(level, dialog, deadline_ms=DEADLINE_MS)
            started = _start(case, document, params)
            ended = case.wait_job(started["job_id"])
            case.assertEqual(ended["status"], status, ended)
            if status == "failed":
                case.assertEqual(ended["failure"]["code"], "recognizer_failed")
                case.assertEqual(ended["failure"]["cause"], cause, ended)
            else:
                case.assertEqual(ended["termination"]["forced_processes"], ["lipsync_tools"])
            case.assertIsNone(ended["outputs"]["directory"])
            case.assertFalse(_job_directory(case, started["job_id"]).exists())


@acceptance_case
def second_analysis_is_audio_busy(case: NativeAcceptance) -> None:
    """While an analysis runs, a second one and a decode are refused `audio_busy`."""
    _recognizer_worker(case, _tools(case))
    _require_contained(case)
    document, level = _voice_scene(case)
    first = _start(case, document, _analyze_params(level, "fake:hang"))
    error = case.failure("lipsync.analyze", case.write_params(document, _analyze_params(level)))
    case.assertEqual(error["code"], "audio_busy")
    case.assertEqual(error["details"]["active_job_id"], first["job_id"])
    case.success("job.cancel", case.write_params(None, {"job_id": first["job_id"]}))


@acceptance_case
def cancel_reports_after_exit(case: NativeAcceptance) -> None:
    """`job.cancel` kills Rhubarb, removes the job directory and only then reports canceled."""
    _recognizer_worker(case, _tools(case))
    _require_contained(case)
    document, level = _voice_scene(case)
    started = _start(case, document, _analyze_params(level, "fake:hang"))
    canceled = case.success("job.cancel", case.write_params(None, {"job_id": started["job_id"]}))
    case.assertEqual(canceled["status"], "canceled", canceled)
    case.assertIs(canceled["cancellation"]["effective"], True)
    case.assertEqual(canceled["termination"]["mode"], "forced")
    case.assertEqual(canceled["termination"]["forced_processes"], ["lipsync_tools"])
    case.assertFalse(_job_directory(case, started["job_id"]).exists())
    again = _start(case, document, _analyze_params(level))
    case.assertEqual(case.wait_job(again["job_id"])["status"], "completed")


def _analysis_pages(case: NativeAcceptance, analysis: str) -> list[dict[str, Any]]:
    """Every `lipsync.inspect` page of an analysis, two cues at a time."""
    pages: list[dict[str, Any]] = []
    offset: int | None = 0
    while offset is not None:
        page = case.success(
            "lipsync.inspect", {"analysis_id": analysis, "offset": offset, "limit": 2}
        )
        pages.append(page)
        offset = page["next_offset"]
    return pages


@acceptance_case
def lipsync_analysis_is_unchanged_by_applies_and_a_discarded_sound(
    case: NativeAcceptance,
) -> None:
    """An analysis keeps its digest and every `lipsync.inspect` page through two applies and
    after its linked sound level is removed and its document discarded (PRD-13 #1); a later
    apply is refused as stale and leaves the cells as they were."""
    owner, link = _linked_source(case)
    cues = [Cue(micro, shape) for micro, shape in ((0, "X"), (250_000, "A"), (500_000, "B"))]
    cues += [Cue(750_000, "C"), Cue(1_000_000, "X")]
    imported = _import(
        case,
        "kept.tsv",
        tsv_file(cues),
        format="rhubarb_tsv",
        shape_set="rhubarb_extended",
        source_link=link["link"],
    )
    analysis = imported["analysis_id"]
    before = _analysis_pages(case, analysis)
    case.assertEqual(sum(len(page["cues"]) for page in before), len(cues))
    case.assertEqual({page["digest"] for page in before}, {imported["digest"]})
    document, level, column = _drawing_scene(case, 24, len(EXTENDED))
    mapping = {shape: index + 1 for index, shape in enumerate(EXTENDED)}
    first = case.mutate(
        "lipsync.apply", document, **_apply_params(level, column, analysis, 24, 0, mapping)
    )
    case.assertEqual(_analysis_pages(case, analysis), before)
    second = case.mutate(
        "lipsync.apply", document, **_apply_params(level, column, analysis, 24, 40, mapping)
    )
    case.assertEqual(_analysis_pages(case, analysis), before)
    case.assertNotEqual(first["revision"], second["revision"])
    applied = _cell_runs(case, document, column, 0, 80)
    removal = {"level_id": link["link"]["level_id"], "exposure_policy": "refuse"}
    case.mutate("level.remove", owner, **removal)
    case.assertEqual(_analysis_pages(case, analysis), before)
    case.mutate("scene.discard", owner)
    case.assertEqual(_analysis_pages(case, analysis), before)
    stale = _apply_params(level, column, analysis, 24, 80, mapping)
    error = case.failure("lipsync.apply", case.write_params(document, stale))
    case.assertEqual(error["code"], "stale_analysis", error)
    case.assertEqual(_cell_runs(case, document, column, 0, 80), applied)
    case.assertEqual(_analysis_pages(case, analysis), before)
