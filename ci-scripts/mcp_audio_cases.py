"""Exercise detached audio import, clips, volume, packages and exact mixdown on the worker."""

from __future__ import annotations

import base64
import hashlib
import json
import struct
from pathlib import Path
from typing import TYPE_CHECKING, Any

import mcp_lipsync_cases
import mcp_movie_cases
from mcp_audio_model import (
    Clip,
    Column,
    GainKey,
    Mix,
    Source,
    aifc_file,
    aiff_file,
    canonical,
    constant,
    int32_source,
    offline_mix,
    pcm_sha256,
    tone,
    wav_extensible,
    wav_file,
    waveform,
)
from mcp_case import acceptance_case

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

FIXTURE_RATES = ((12.5, 22050), (23.976, 44100), (24, 48000), (25, 44100), (29.97, 48000))


def _scene(case: NativeAcceptance, fps: float = 24) -> str:
    return case.mutate(
        "scene.create", None, name="Audio", width_px=32, height_px=32, frame_rate=fps
    )["document_id"]


def _read(case: NativeAcceptance, method: str, document: str, **params: Any) -> dict[str, Any]:
    return case.success(
        method, {"document_id": document, "expected_revision": case.revisions[document], **params}
    )


def _inspect(case: NativeAcceptance, document: str) -> dict[str, Any]:
    return _read(case, "audio.inspect", document)


def _write(case: NativeAcceptance, name: str, data: bytes) -> str:
    path = case.inputs / name
    path.write_bytes(data)
    return str(path)


def _import(case: NativeAcceptance, document: str, name: str, data: bytes) -> dict[str, Any]:
    path = _write(case, name + ".audio", data)
    source = case.mutate("audio.import", document, path=path, name=name)["source"]
    case.assertNotIn("label", source, "the worker parsed this file itself; no program made it")
    return source


def _column(case: NativeAcceptance, document: str, volume: int = 1000) -> str:
    column = case.mutate("audio.column.create", document, name="Sound", volume_permille=volume)
    return column["column"]["column_id"]


def _placement(clip: Clip) -> dict[str, int]:
    return {
        "timeline_start_frame": clip.timeline,
        "source_start_frame": clip.start,
        "frame_count": clip.count,
    }


def _place_params(column: str, level: str, clip: Clip) -> dict[str, Any]:
    return {
        "column_id": column,
        "level_id": level,
        "placement": _placement(clip),
        "overlap_policy": "reject",
    }


def _place(
    case: NativeAcceptance, document: str, column: str, level: str, clip: Clip
) -> dict[str, Any]:
    return case.mutate("audio.clip.place", document, **_place_params(column, level, clip))["clip"]


def _reject(
    case: NativeAcceptance, document: str, method: str, params: dict[str, Any], code: str
) -> dict[str, Any]:
    before = _inspect(case, document)
    summary = case.success("scene.summary", {"document_id": document})
    error = case.failure(method, case.write_params(document, params))
    case.assertEqual(error["code"], code, error)
    case.assertEqual(_inspect(case, document), before)
    case.assertEqual(case.success("scene.summary", {"document_id": document}), summary)
    return error


def _mix_params(start: int, end: int, output: Path) -> dict[str, Any]:
    return {
        "start_frame": start,
        "end_frame": end,
        "output_path": str(output),
        "format_policy": "native_mix",
    }


def _mixdown(case: NativeAcceptance, document: str, start: int, end: int) -> dict[str, Any]:
    case.operations += 1
    output = case.workspace / f"mix-{case.operations}.wav"
    result = case.mutate("audio.mixdown", document, **_mix_params(start, end, output))
    case.assertEqual(result["revision"], case.revisions[document])
    return result


def _assert_mix(case: NativeAcceptance, result: dict[str, Any], expected: Mix) -> None:
    data = Path(result["output_path"]).read_bytes()
    case.assertEqual(result["pcm_sha256"], expected.sha256())
    case.assertEqual(data, expected.wav())
    case.assertEqual(result["sha256"], hashlib.sha256(data).hexdigest())
    case.assertEqual(result["sample_count"], len(expected.frames))
    case.assertEqual(result["size_bytes"], len(data))
    case.assertEqual(result["format"]["codec"], expected.codec)
    case.assertEqual(result["full_scale_sample_count"], expected.full_scale_count())
    case.assertAlmostEqual(result["peak"], expected.peak(), places=9)
    case.assertEqual(result["silent"], expected.peak() == 0)


def _raw_wav(tag: int, channels: int, bits: int, data: bytes, align: int | None = None) -> bytes:
    block = channels * bits // 8 if align is None else align
    fmt = struct.pack("<HHIIHH", tag, channels, 8000, 8000 * block, block, bits)
    body = b"WAVEfmt " + struct.pack("<I", 16) + fmt + b"data" + struct.pack("<I", len(data))
    return b"RIFF" + struct.pack("<I", len(body + data)) + body + data


def _aiff_with_bits(bits: int) -> bytes:
    data = bytearray(aiff_file(constant(8000, "pcm_s24", 4, 1)))
    data[26:28] = struct.pack(">h", bits)
    return bytes(data)


def _bad_sources() -> dict[str, tuple[bytes, str]]:
    oversized = _raw_wav(1, 1, 16, bytes(8))
    oversized = oversized[:40] + struct.pack("<I", 0x7FFFFFF0) + oversized[44:]
    return {
        "zero-align": (_raw_wav(1, 1, 16, bytes(8), align=0), "invalid_asset"),
        "oversized": (oversized, "invalid_asset"),
        "truncated": (_raw_wav(1, 1, 16, bytes(8))[:-3], "invalid_asset"),
        "empty": (_raw_wav(1, 1, 16, b""), "invalid_asset"),
        "partial": (_raw_wav(1, 1, 16, bytes(3)), "invalid_asset"),
        "nan": (wav_file(Source(8000, "pcm_f32", ((float("nan"),),))), "invalid_asset"),
        "extensible-short": (_raw_wav(0xFFFE, 1, 16, bytes(8)), "invalid_asset"),
        "extensible-padded": (
            wav_extensible(int32_source(8000, 4), valid_bits=24),
            "unsupported_format",
        ),
        "three-channels": (_raw_wav(1, 3, 16, bytes(12)), "unsupported_format"),
        "float64": (_raw_wav(3, 1, 64, bytes(16)), "unsupported_format"),
        "aifc-short": (aiff_file(constant(8000, "pcm_s16", 4, 1), b"AIFC"), "invalid_asset"),
        "aifc-ulaw": (
            aifc_file(constant(8000, "pcm_s16", 4, 1), b"ulaw"),
            "unsupported_format",
        ),
        "aiff40": (_aiff_with_bits(40), "unsupported_format"),
        "low-rate": (wav_file(constant(4000, "pcm_s16", 8, 1)), "unsupported_format"),
        "mp3": (b"ID3" + bytes(64), "unsupported_format"),
    }


def _expected_source(data: bytes, source: Source, fps: float) -> dict[str, Any]:
    frames = source.frame_count(fps)
    per_frame = source.rate / fps
    return {
        "sample_count": len(source.frames),
        "pcm_sha256": pcm_sha256(source),
        "source_sha256": hashlib.sha256(data).hexdigest(),
        "size_bytes": len(data),
        "native_frame_count": frames,
        "samples_per_frame": per_frame,
        "frame_rate": fps,
        "clip_count": 0,
        "lossy_source": False,
        "unreachable_tail_samples": max(0, len(source.frames) - int(frames * per_frame)),
    }


def _check_import(
    case: NativeAcceptance, document: str, name: str, data: bytes, source: Source
) -> dict[str, Any]:
    imported = _import(case, document, name, data)
    expected = _expected_source(data, source, 25)
    case.assertEqual({key: imported[key] for key in expected}, expected)
    case.assertEqual(imported["format"]["codec"], source.codec)
    case.assertEqual(imported["format"]["channels"], source.channels)
    case.assertEqual(imported["format"]["sample_rate"], source.rate)
    return imported


@acceptance_case
def audio_import_inspect_and_bounded_parser(case: NativeAcceptance) -> None:
    """Admit WAV/AIFF PCM exactly and refuse every malformed or unadmitted file unchanged."""
    document = _scene(case, 25)
    sources = {
        "mono16": tone(48000, "pcm_s16", 4800),
        "stereo24": tone(44100, "pcm_s24", 4411, channels=2),
        "u8": tone(22050, "pcm_u8", 2206),
        "float": tone(32000, "pcm_f32", 3200, channels=2),
    }
    imported = [_check_import(case, document, n, wav_file(s), s) for n, s in sources.items()]
    case.assertEqual({item["decoded_by"] for item in imported}, {"native_wav"})
    aiff = tone(16000, "pcm_s16", 1601, channels=2)
    record = _check_import(case, document, "aiff16", aiff_file(aiff), aiff)
    case.assertEqual((record["container"], record["decoded_by"]), ("aiff", "native_aiff"))
    signed = tone(8000, "pcm_s8", 801)
    case.assertEqual(
        _check_import(case, document, "s8", aiff_file(signed), signed)["format"]["sample_type"],
        "signed_int",
    )
    inspected = _inspect(case, document)
    case.assertEqual([item["name"] for item in inspected["sources"]], [*sources, "aiff16", "s8"])
    case.assertEqual(inspected["mix"]["format"], None)
    case.assertTrue(inspected["frame_rate_native_stable"])
    for name, (data, code) in _bad_sources().items():
        with case.subTest(source=name):
            path = _write(case, name + ".bad", data)
            _reject(case, document, "audio.import", {"path": path, "name": name}, code)
    _reject(
        case,
        document,
        "audio.import",
        {"path": str(case.inputs / "missing.wav"), "name": "missing"},
        "invalid_asset",
    )
    link = case.inputs / "link.wav"
    link.symlink_to(case.inputs / "mono16.audio")
    _reject(case, document, "audio.import", {"path": str(link), "name": "link"}, "path_denied")
    level = case.success(
        "level.inspect", {"document_id": document, "level_id": imported[0]["level_id"]}
    )
    case.assertEqual((level["format"], level["drawings"]), ("sound", []))


def _clip_fixture(case: NativeAcceptance) -> tuple[str, str, str, Source]:
    document = _scene(case, 24)
    source = constant(8000, "pcm_s16", 8000, 100)
    level = _import(case, document, "Dialogue", wav_file(source))["level_id"]
    return document, level, _column(case, document, 600), source


def _clip_rejections(case: NativeAcceptance, document: str, column: str, level: str) -> None:
    source = constant(8000, "pcm_s16", 8000, 100)
    error = _reject(
        case,
        document,
        "audio.clip.place",
        _place_params(column, level, Clip(source, 12, 0, 2)),
        "audio_overlap",
    )
    case.assertEqual(
        error["details"]["conflicts"], [{"column_id": column, "timeline_start_frame": 10}]
    )
    joined = _reject(
        case,
        document,
        "audio.clip.place",
        _place_params(column, level, Clip(source, 14, 6, 2)),
        "invalid_params",
    )
    case.assertEqual(joined["details"]["reason"], "contiguous_clip")
    bounds = _reject(
        case,
        document,
        "audio.clip.place",
        _place_params(column, level, Clip(source, 30, 20, 5)),
        "invalid_params",
    )
    case.assertEqual(bounds["details"]["native_frame_count"], 24)
    other = case.mutate("column.create", document, name="Art")["column_id"]
    _reject(
        case,
        document,
        "audio.clip.place",
        _place_params(other, level, Clip(source, 0, 0, 1)),
        "incompatible_column",
    )
    case.mutate("column.update", document, column_id=column, locked=True)
    _reject(
        case,
        document,
        "audio.column.set_volume",
        {"column_id": column, "volume_permille": 1},
        "locked",
    )
    _reject(
        case,
        document,
        "audio.clip.remove",
        {"clip": {"column_id": column, "timeline_start_frame": 10}},
        "locked",
    )
    case.mutate("column.update", document, column_id=column, locked=False)


def _volume_and_receipts(case: NativeAcceptance, document: str, column: str) -> None:
    revision = case.revisions[document]
    same = case.mutate("audio.column.set_volume", document, column_id=column, volume_permille=600)
    case.assertEqual((same["changed"], same["revision"]), (False, revision))
    request = case.write_params(document, {"column_id": column, "volume_permille": 250})
    changed = case.success("audio.column.set_volume", request)
    case.revisions[document] = changed["revision"]
    case.assertEqual(case.success("audio.column.set_volume", request), changed)
    conflict = dict(request, volume_permille=251)
    case.assertEqual(
        case.failure("audio.column.set_volume", conflict)["code"], "operation_conflict"
    )
    stale = case.write_params(document, {"column_id": column, "volume_permille": 9})
    stale["expected_revision"] = revision
    case.assertEqual(case.failure("audio.column.set_volume", stale)["code"], "revision_conflict")
    read = {"document_id": document, "expected_revision": revision}
    case.assertEqual(case.failure("audio.inspect", read)["code"], "revision_conflict")


@acceptance_case
def audio_clip_edits_reject_before_mutation(case: NativeAcceptance) -> None:
    """Place, update and remove clips by key, refusing overlap, joins, bounds and locks."""
    document, level, column, source = _clip_fixture(case)
    placed = _place(case, document, column, level, Clip(source, 10, 2, 4))
    case.assertEqual(
        {
            k: placed[k]
            for k in (
                "native_start_frame",
                "timeline_end_frame",
                "source_sample_start",
                "source_sample_end_inclusive",
            )
        },
        {
            "native_start_frame": 8,
            "timeline_end_frame": 13,
            "source_sample_start": 666,
            "source_sample_end_inclusive": 2000,
        },
    )
    _clip_rejections(case, document, column, level)
    _volume_and_receipts(case, document, column)
    key = {"column_id": column, "timeline_start_frame": 10}
    same = case.mutate(
        "audio.clip.update",
        document,
        clip=key,
        overlap_policy="reject",
        placement=_placement(Clip(source, 10, 2, 4)),
    )
    case.assertFalse(same["changed"])
    moved = case.mutate(
        "audio.clip.update",
        document,
        clip=key,
        overlap_policy="reject",
        placement=_placement(Clip(source, 0, 3, 9)),
    )
    case.assertEqual(
        (moved["clip"]["timeline_start_frame"], moved["clip"]["native_start_frame"]), (0, -3)
    )
    _reject(case, document, "audio.clip.remove", {"clip": key}, "not_found")
    _reject(case, document, "scene.settings", {"frame_rate": 25}, "timing_conflict")
    removed = case.mutate(
        "audio.clip.remove", document, clip={"column_id": column, "timeline_start_frame": 0}
    )
    case.assertEqual(removed["removed"], moved["clip"])
    inspected = _inspect(case, document)
    case.assertEqual(inspected["columns"][0]["clips"], [])
    case.assertEqual(inspected["sources"][0]["clip_count"], 0)
    case.mutate("scene.settings", document, frame_rate=24000 / 1001)
    _reject(
        case,
        document,
        "audio.clip.place",
        _place_params(column, level, Clip(source, 0, 0, 1)),
        "timing_conflict",
    )
    case.mutate("scene.settings", document, frame_rate=24)
    for index in range(256):
        _place(case, document, column, level, Clip(source, index * 2, 0, 1))
    _reject(
        case,
        document,
        "audio.clip.place",
        _place_params(column, level, Clip(source, 600, 0, 1)),
        "resource_limit",
    )


def _model_scene(
    case: NativeAcceptance, fps: float, rate: int
) -> tuple[str, list[Column], list[str]]:
    document = _scene(case, fps)
    a = tone(rate, "pcm_s16", rate, step=97)
    b = tone(rate, "pcm_s16", 2 * rate, step=211)
    levels = {
        id(source): _import(case, document, name, wav_file(source))["level_id"]
        for name, source in (("A", a), ("B", b))
    }
    columns = [
        Column([Clip(a, 0, 1, 5), Clip(b, 7, 3, 4)], 1000),
        Column([Clip(b, 2, 0, 9)], 750),
        Column([Clip(a, 0, 0, 6)], 0),
        Column([Clip(a, 1, 0, 3)], 1000, audible=False),
        Column([], 500),
        Column([Clip(a, 4, 2, 1)], 1000),
    ]
    ids = []
    for column in columns:
        ids.append(_column(case, document, column.volume_permille))
        for clip in column.clips:
            _place(case, document, ids[-1], levels[id(clip.source)], clip)
        if not column.audible:
            case.mutate("column.update", document, column_id=ids[-1], visible=False)
    return document, columns, ids


@acceptance_case
def audio_mixdown_matches_independent_model(case: NativeAcceptance) -> None:
    """Match the native offline mix sample for sample at fractional and integer rates."""
    for fps, rate in FIXTURE_RATES:
        document, columns, ids = _model_scene(case, fps, rate)
        for start, end in ((1, 9), (5, 9), (1, 6), (0, 12), (3, 3)):
            with case.subTest(fps=fps, rate=rate, start=start, end=end):
                expected = offline_mix(columns, start, end, fps)
                result = _mixdown(case, document, start, end)
                _assert_mix(case, result, expected)
                case.assertEqual(result["included_columns"], [ids[i] for i in expected.included])
                case.assertEqual(
                    result["excluded_columns"],
                    [{"column_id": ids[i], "reason": r} for i, r in expected.excluded],
                )
        case.mutate("scene.discard", document)


@acceptance_case(
    worker_only="needs --test-write-fault audio:no_device, which the adapter never passes"
)
def audio_offline_mixdown_with_no_output_device(case: NativeAcceptance) -> None:
    """Match the independent model on a worker whose sound columns find no audio output device.

    The worker is started with the device hidden: a sound column asked for the device's format
    answers NoDevice, as on a machine without one. A mix that needed the device would fail
    here instead of equalling the model, so the case says which condition it ran in (PRD-12 #4).
    """
    from mcp_failure_cases import _fault_worker

    _fault_worker(case, "no-audio-device", "--test-write-fault", "audio:no_device")
    for fps, rate in ((23.976, 44100), (29.97, 48000)):
        document, columns, ids = _model_scene(case, fps, rate)
        for start, end in ((1, 9), (0, 12), (3, 3)):
            with case.subTest(fps=fps, rate=rate, start=start, end=end):
                expected = offline_mix(columns, start, end, fps)
                result = _mixdown(case, document, start, end)
                _assert_mix(case, result, expected)
                case.assertEqual(result["included_columns"], [ids[i] for i in expected.included])
        case.mutate("scene.discard", document)


def _format_case(
    case: NativeAcceptance, columns: list[Column], start: int, end: int, fps: float = 24
) -> None:
    document = _scene(case, fps)
    levels: dict[int, str] = {}
    for column in columns:
        identifier = _column(case, document, column.volume_permille)
        for clip in column.clips:
            if id(clip.source) not in levels:
                name = f"S{len(levels)}"
                data = (
                    aiff_file(clip.source)
                    if clip.source.codec == "pcm_s8"
                    else wav_file(clip.source)
                )
                levels[id(clip.source)] = _import(case, document, name, data)["level_id"]
            _place(case, document, identifier, levels[id(clip.source)], clip)
    _assert_mix(case, _mixdown(case, document, start, end), offline_mix(columns, start, end, fps))
    case.mutate("scene.discard", document)


@acceptance_case
def audio_mixdown_formats_and_saturation(case: NativeAcceptance) -> None:
    """Promote 8-bit mixes, saturate integers, keep float overs and convert channel counts."""
    unsigned = tone(22050, "pcm_u8", 22050, step=7)
    _format_case(
        case,
        [Column([Clip(unsigned, 1, 0, 8)], 1000), Column([Clip(unsigned, 3, 2, 8)], 500)],
        0,
        11,
    )
    signed = tone(8000, "pcm_s8", 8000, step=3)
    _format_case(case, [Column([Clip(signed, 0, 0, 6)], 750)], 0, 7)
    wide = tone(48000, "pcm_s24", 48000, channels=2, step=5001)
    narrow = tone(48000, "pcm_s24", 48000, step=7919)
    _format_case(
        case, [Column([Clip(wide, 0, 0, 10)], 1000), Column([Clip(narrow, 2, 1, 10)], 250)], 0, 12
    )
    loud = constant(44100, "pcm_f32", 44100, 0.75, channels=2)
    _format_case(
        case, [Column([Clip(loud, 0, 0, 5)], 1000), Column([Clip(loud, 1, 0, 5)], 1000)], 0, 6, 25
    )
    hot = constant(44100, "pcm_s16", 44100, 30000)
    _format_case(
        case, [Column([Clip(hot, 0, 0, 4)], 1000), Column([Clip(hot, 2, 0, 4)], 1000)], 0, 6, 29.97
    )


def _without_ids(audio: dict[str, Any]) -> dict[str, Any]:
    text = json.dumps(audio, sort_keys=True)
    result = json.loads(text)
    for key in ("document_id", "revision"):
        result.pop(key)
    for source in result["sources"]:
        source.pop("level_id")
    for column in result["columns"]:
        column.pop("column_id")
        column.pop("object_id")
        for clip in column["clips"]:
            clip.pop("column_id")
            clip.pop("level_id")
    result["mix"].pop("audible_columns")
    result["mix"].pop("excluded_columns")
    return result


def _package_scene(case: NativeAcceptance) -> tuple[str, list[str], str]:
    document = _scene(case, 23.976)
    dialogue = tone(44100, "pcm_s16", 44100, channels=2, step=331)
    music = constant(44100, "pcm_s16", 88200, -1200, channels=2)
    one = _import(case, document, "Dialogue", wav_file(dialogue))["level_id"]
    two = _import(case, document, "Music", wav_file(music))["level_id"]
    ids = [_column(case, document, 900), _column(case, document, 1000), _column(case, document)]
    _place(case, document, ids[0], one, Clip(dialogue, 0, 3, 12))
    _place(case, document, ids[0], two, Clip(music, 14, 0, 6))
    _place(case, document, ids[2], two, Clip(music, 2, 10, 30))
    case.mutate("column.update", document, column_id=ids[2], visible=False, name="Muted")
    return document, ids, one


def _scene_tool_changes(case: NativeAcceptance, document: str, ids: list[str], level: str) -> None:
    summary = case.success("scene.summary", {"document_id": document})
    case.assertEqual({column["kind"] for column in summary["columns"]}, {"sound"})
    case.assertEqual({item["format"] for item in summary["levels"]}, {"sound"})
    cells = {"document_id": document, "column_id": ids[0], "start_frame": 0, "length": 2}
    case.assertEqual(case.failure("column.cells", cells)["code"], "incompatible_column")
    _reject(
        case, document, "column.update", {"column_id": ids[0], "opacity": 0.5}, "invalid_params"
    )
    _reject(case, document, "scene.settings", {"frame_rate": 30}, "timing_conflict")
    art = case.mutate("column.create", document, name="Art")["column_id"]
    _reject(
        case,
        document,
        "column.expose",
        {
            "column_id": art,
            "level_id": level,
            "drawing_id": {"number": 1, "suffix": ""},
            "start_frame": 0,
            "length": 1,
        },
        "incompatible_column",
    )
    case.mutate("column.delete", document, column_id=art)


def _package_rejections(case: NativeAcceptance, document: str, ids: list[str]) -> None:
    case.mutate("column.update", document, column_id=ids[1], locked=True)
    target = {"directory": str(case.workspace / "refused")}
    _reject(case, document, "scene.save_copy", target, "unsupported_column")
    case.mutate("column.update", document, column_id=ids[1], locked=False)
    trailing = _column(case, document)
    level = _inspect(case, document)["sources"][1]["level_id"]
    _place(case, document, trailing, level, Clip(constant(44100, "pcm_s16", 2, 0), 40, 0, 1))
    _reject(case, document, "scene.save_copy", target, "unsupported_column")
    case.mutate("column.delete", document, column_id=trailing)


@acceptance_case
def audio_save_reopen_render_and_scene_tools(case: NativeAcceptance) -> None:
    """Round-trip sound through packages bit for bit and keep renders device-free."""
    document, ids, level = _package_scene(case)
    _scene_tool_changes(case, document, ids, level)
    _package_rejections(case, document, ids)
    before = _inspect(case, document)
    mix = _mixdown(case, document, 0, 21)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "package"))
    info = case.success("scene.package_info", {"path": saved["package_directory"]})
    case.assertEqual(info["frame_rate"], 23.976)
    case.assertEqual(
        [entry["path"] for entry in info["sounds"]], ["assets/sound-0.wav", "assets/sound-1.wav"]
    )
    case.assertEqual([column["position"] for column in info["sound_columns"]], [0, 1, 2])
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    case.assertEqual(_without_ids(_inspect(case, reopened)), _without_ids(before))
    again = _mixdown(case, reopened, 0, 21)
    case.assertEqual(Path(again["output_path"]).read_bytes(), Path(mix["output_path"]).read_bytes())
    preview = case.preview(document)
    case.assertTrue(preview.startswith(b"\x89PNG"))
    asset = Path(saved["package_directory"]) / "assets" / "sound-0.wav"
    asset.write_bytes(asset.read_bytes()[:-2] + b"\x01\x02")
    reopen = case.write_params(None, {"path": saved["package_directory"]})
    case.assertEqual(case.failure("scene.open", reopen)["code"], "invalid_package")
    case.assertEqual(_without_ids(_inspect(case, reopened)), _without_ids(before))
    case.mutate("scene.save_copy", reopened, directory=str(case.workspace / "resaved"))


def _mixdown_failures(case: NativeAcceptance, document: str) -> None:
    existing = case.workspace / "existing.wav"
    existing.write_bytes(b"keep")
    for params, code in (
        (_mix_params(5, 4, case.workspace / "a.wav"), "invalid_params"),
        (_mix_params(0, 1, existing), "already_exists"),
        (_mix_params(0, 1, case.workspace / "missing" / "a.wav"), "missing_parent"),
        (_mix_params(0, 1, case.workspace / "a.mp3"), "invalid_path"),
        (_mix_params(0, 1, case.inputs / "a.wav"), "path_denied"),
        (_mix_params(0, 14400, case.workspace / "long.wav"), "resource_limit"),
        (_mix_params(0, 5640, case.workspace / "big.wav"), "resource_limit"),
    ):
        with case.subTest(code=code, output=params["output_path"]):
            _reject(case, document, "audio.mixdown", params, code)
    case.assertEqual(existing.read_bytes(), b"keep")


@acceptance_case
def audio_mixdown_rejections_and_receipts(case: NativeAcceptance) -> None:
    """Refuse unsafe outputs and budgets before writing, and replay exact retries."""
    document = _scene(case, 24)
    source = tone(48000, "pcm_s24", 48000 * 4, channels=2)
    level = _import(case, document, "Wide", wav_file(source))["level_id"]
    column = _column(case, document)
    error = _reject(
        case,
        document,
        "audio.mixdown",
        _mix_params(0, 1, case.workspace / "none.wav"),
        "invalid_params",
    )
    case.assertEqual(error["details"]["audible_columns"], 0)
    _place(case, document, column, level, Clip(source, 0, 0, 90))
    _mixdown_failures(case, document)
    request = case.write_params(document, _mix_params(0, 3, case.workspace / "retry.wav"))
    first = case.success("audio.mixdown", request)
    case.assertEqual(case.success("audio.mixdown", request), first)
    changed = dict(request, end_frame=4)
    case.assertEqual(case.failure("audio.mixdown", changed)["code"], "operation_conflict")
    case.assertEqual(
        sorted(p.name for p in case.workspace.glob("*.wav")), ["existing.wav", "retry.wav"]
    )
    unstable = _scene(case, 30000 / 1001)
    _reject(
        case,
        unstable,
        "audio.mixdown",
        _mix_params(0, 1, case.workspace / "b.wav"),
        "timing_conflict",
    )


@acceptance_case
def audio_movie_render_stays_video_only(case: NativeAcceptance) -> None:
    """Render MP4 from a scene with audible sound without adding an audio stream."""
    mcp_movie_cases._start_configured_worker(case, mcp_movie_cases._media_directory(case))
    document, _effect = mcp_movie_cases._fixture(case)
    source = tone(48000, "pcm_s16", 48000 * 2, channels=2)
    level = _import(case, document, "Score", wav_file(source))["level_id"]
    column = _column(case, document)
    _place(case, document, column, level, Clip(source, 0, 0, 20))
    job = case.mutate("render.submit", document, **mcp_movie_cases._options())
    artifact = mcp_movie_cases._movie_artifact(case, job)
    path = mcp_movie_cases._check_artifact(case, artifact)
    mcp_movie_cases._probe(case, path, artifact)
    case.assertEqual(_inspect(case, document)["columns"][0]["audible"], True)


AIFF24_CASES = (
    (1, 24000, 25, 1),
    (2, 24000, 25, 1),
    (1, 24000, 25, 1920),
    (2, 24000, 25, 2880),
    (1, 22075, 25, 883),
    (2, 22075, 25, 2649),
    (1, 22075, 25, 4411),
)


def _aiff24_source(rate: int, channels: int, count: int) -> Source:
    """A ramp whose last sample sits at full scale, so an unconverted tail cannot match."""
    ramp = tone(rate, "pcm_s24", count, channels, step=100003)
    edge = (8388607.0, -8388608.0)
    last = tuple(edge[channel % 2] for channel in range(channels))
    return Source(rate, "pcm_s24", (*ramp.frames[:-1], last))


def _aiff24_scene(
    case: NativeAcceptance, fps: float, source: Source
) -> tuple[str, str, Clip, bytes]:
    document = _scene(case, fps)
    data = aiff_file(source)
    record = _check_import(case, document, "Wide", data, source)
    case.assertEqual((record["container"], record["decoded_by"]), ("aiff", "native_aiff"))
    case.assertEqual(record["format"]["codec"], "pcm_s24")
    frames = max(1, int(len(source.frames) / source.rate * fps))
    clip = Clip(source, 0, 0, frames)
    column = _column(case, document)
    _place(case, document, column, record["level_id"], clip)
    if clip.count < 2:
        filler = constant(source.rate, "pcm_s24", source.rate, 0)
        level = _import(case, document, "Filler", wav_file(filler))["level_id"]
        _place(case, document, _column(case, document), level, Clip(filler, 0, 0, 3))
    return document, column, clip, data


@acceptance_case
def audio_aiff24_round_trips_every_sample(case: NativeAcceptance) -> None:
    """Import, mix, save and reopen 24-bit AIFF with the decoded PCM equal sample for sample."""
    for channels, rate, fps, count in AIFF24_CASES:
        with case.subTest(channels=channels, rate=rate, count=count):
            source = _aiff24_source(rate, channels, count)
            document, column, clip, data = _aiff24_scene(case, fps, source)
            end = clip.count - 1
            mixable = clip.count > 1
            expected = offline_mix([Column([clip], 1000)], 0, end, fps) if mixable else None
            if expected:
                _assert_mix(case, _mixdown(case, document, 0, end), expected)
            saved = case.mutate(
                "scene.save_copy",
                document,
                directory=str(case.workspace / f"aiff24-{channels}-{rate}-{count}"),
            )
            info = case.success("scene.package_info", {"path": saved["package_directory"]})
            aiff = [entry["path"] for entry in info["sounds"] if entry["path"].endswith(".aif")]
            case.assertEqual(len(aiff), 1)
            case.assertEqual((Path(saved["package_directory"]) / aiff[0]).read_bytes(), data)
            reopened = case.mutate("scene.open", None, path=saved["package_directory"])
            record = _inspect(case, reopened["document_id"])["sources"][0]
            case.assertEqual(record["pcm_sha256"], pcm_sha256(source))
            case.assertEqual(record["sample_count"], count)
            if expected:
                _assert_mix(case, _mixdown(case, reopened["document_id"], 0, end), expected)
            case.mutate("scene.discard", reopened["document_id"])
            case.mutate("scene.discard", document)


GAIN_END = 14


def _gain_columns(a: Source, b: Source) -> list[Column]:
    """Columns whose curves cover constant and linear segments, one key, and a trimmed head."""
    return [
        Column(
            [Clip(a, 0, 3, 6), Clip(b, 8, 1, 6)],
            1000,
            gain=(
                GainKey(0, 1.0),
                GainKey(4, 0.25, "constant"),
                GainKey(7, 0.8),
                GainKey(11, 0.0),
            ),
        ),
        Column([Clip(b, 2, 0, 10)], 750, gain=(GainKey(2, 0.5), GainKey(9, 0.9, "constant"))),
        Column([Clip(a, 1, 0, 12)], 500, gain=(GainKey(5, 0.3, "constant"),)),
    ]


def _gain_scene(
    case: NativeAcceptance, fps: float, rate: int
) -> tuple[str, list[Column], list[str]]:
    document = _scene(case, fps)
    a = tone(rate, "pcm_s16", rate, step=97)
    b = tone(rate, "pcm_s16", 2 * rate, step=211)
    levels = {
        id(source): _import(case, document, name, wav_file(source))["level_id"]
        for name, source in (("A", a), ("B", b))
    }
    columns = _gain_columns(a, b)
    ids = []
    for column in columns:
        ids.append(_column(case, document, column.volume_permille))
        for clip in column.clips:
            _place(case, document, ids[-1], levels[id(clip.source)], clip)
    return document, columns, ids


def _set_gain(
    case: NativeAcceptance, document: str, column: str, keys: list[dict[str, Any]]
) -> dict[str, Any]:
    return case.mutate("audio.gain.set", document, column_id=column, keys=keys)


def _keys(column: Column) -> list[dict[str, Any]]:
    return [key.json() for key in column.gain]


def _apply_gains(
    case: NativeAcceptance, document: str, columns: list[Column], ids: list[str]
) -> None:
    for column, identifier in zip(columns, ids, strict=True):
        result = _set_gain(case, document, identifier, _keys(column))
        case.assertEqual(result["previous_keys"], [])
        case.assertEqual(result["key_count"], len(column.gain))
        case.assertTrue(result["changed"])
        case.assertFalse(result["older_reader_compatible"])


def _gain_refusals(case: NativeAcceptance, document: str, ids: list[str]) -> None:
    keys = [GainKey(4, 0.5).json(), GainKey(4, 0.6).json()]
    error = _reject(
        case, document, "audio.gain.set", {"column_id": ids[0], "keys": keys}, "invalid_params"
    )
    case.assertEqual(error["details"]["reason"], "keys_not_increasing")
    case.mutate("column.update", document, column_id=ids[1], locked=True)
    _reject(case, document, "audio.gain.set", {"column_id": ids[1], "keys": []}, "locked")
    case.mutate("column.update", document, column_id=ids[1], locked=False)
    other = case.mutate("column.create", document, name="Art")["column_id"]
    _reject(
        case, document, "audio.gain.set", {"column_id": other, "keys": []}, "incompatible_column"
    )
    case.mutate("column.delete", document, column_id=other)


def _gain_no_op(case: NativeAcceptance, document: str, column: Column, identifier: str) -> None:
    revision = case.revisions[document]
    same = _set_gain(case, document, identifier, _keys(column))
    case.assertFalse(same["changed"])
    case.assertEqual(same["revision"], revision)
    case.assertEqual(same["previous_keys"], _keys(column))


@acceptance_case
def audio_gain_curve_round_trip(case: NativeAcceptance) -> None:
    """Set constant and linear gain keys, mix them exactly, and keep them through reopen."""
    for fps, rate in ((23.976, 44100), (24, 48000)):
        with case.subTest(fps=fps, rate=rate):
            document, columns, ids = _gain_scene(case, fps, rate)
            _apply_gains(case, document, columns, ids)
            inspected = _inspect(case, document)
            case.assertEqual(
                [c["gain_keys"] for c in inspected["columns"]], [_keys(c) for c in columns]
            )
            case.assertFalse(inspected["older_reader_compatible"])
            case.assertEqual(inspected["columns"][0]["clips"][0]["native_start_frame"], -3)
            expected = offline_mix(columns, 0, GAIN_END, fps)
            _assert_mix(case, _mixdown(case, document, 0, GAIN_END), expected)
            _gain_no_op(case, document, columns[0], ids[0])
            _gain_refusals(case, document, ids)
            directory = case.workspace / f"gain-{rate}"
            saved = case.mutate("scene.save_copy", document, directory=str(directory))
            info = case.success("scene.package_info", {"path": saved["package_directory"]})
            digests = [column["gain_sha256"] for column in info["sound_columns"]]
            case.assertEqual(digests, [c["gain_sha256"] for c in inspected["columns"]])
            reopened = case.mutate("scene.open", None, path=saved["package_directory"])
            reopened_id = reopened["document_id"]
            case.assertEqual(_without_ids(_inspect(case, reopened_id)), _without_ids(inspected))
            _assert_mix(case, _mixdown(case, reopened_id, 0, GAIN_END), expected)
            case.mutate("scene.discard", reopened_id)
            case.mutate("scene.discard", document)


@acceptance_case
def audio_gain_empty_column_keys_refuse_save(case: NativeAcceptance) -> None:
    """Refuse to save gain keys on a clipless column, which native scenes drop."""
    document = _scene(case, 24)
    source = constant(8000, "pcm_s16", 8000, 100)
    level = _import(case, document, "Tone", wav_file(source))["level_id"]
    _place(case, document, _column(case, document), level, Clip(source, 0, 0, 6))
    empty = _column(case, document)
    _set_gain(case, document, empty, [GainKey(0, 0.5).json()])
    target = {"directory": str(case.workspace / "empty-gain")}
    _reject(case, document, "scene.save_copy", target, "unsupported_column")
    _set_gain(case, document, empty, [])
    case.assertTrue(_inspect(case, document)["older_reader_compatible"])
    case.mutate("scene.save_copy", document, **target)


@acceptance_case
def audio_gain_inverse_restores_mix(case: NativeAcceptance) -> None:
    """Re-setting the previous keys a gain write returned restores the starting mix exactly."""
    document, columns, ids = _gain_scene(case, 29.97, 48000)
    _set_gain(case, document, ids[1], _keys(columns[1]))
    start = _mixdown(case, document, 0, GAIN_END)
    plain = [Column(c.clips, c.volume_permille) for c in columns]
    plain[1] = columns[1]
    _assert_mix(case, start, offline_mix(plain, 0, GAIN_END, 29.97))
    write = _set_gain(case, document, ids[1], _keys(columns[2]))
    case.assertEqual(write["previous_keys"], _keys(columns[1]))
    changed = _mixdown(case, document, 0, GAIN_END)
    case.assertNotEqual(changed["pcm_sha256"], start["pcm_sha256"])
    inverse = _set_gain(case, document, ids[1], write["previous_keys"])
    case.assertEqual(inverse["previous_keys"], _keys(columns[2]))
    case.assertEqual(_mixdown(case, document, 0, GAIN_END)["pcm_sha256"], start["pcm_sha256"])
    cleared = _set_gain(case, document, ids[1], [])
    case.assertTrue(cleared["older_reader_compatible"])
    plain[1] = Column(columns[1].clips, columns[1].volume_permille)
    _assert_mix(case, _mixdown(case, document, 0, GAIN_END), offline_mix(plain, 0, GAIN_END, 29.97))


def _waveform(case: NativeAcceptance, document: str, **params: Any) -> dict[str, Any]:
    result = _read(case, "audio.waveform", document, **params)
    case.assertEqual(result["revision"], case.revisions[document])
    case.assertEqual(result["normalization"], "full_scale_permille")
    return result


def _check_source_waveform(
    case: NativeAcceptance, document: str, level: str, source: Source, buckets: int | None
) -> dict[str, Any]:
    extra = {} if buckets is None else {"bucket_count": buckets}
    result = _waveform(case, document, target_kind="source", level_id=level, **extra)
    count = min(512 if buckets is None else buckets, len(source.frames))
    case.assertEqual(result["bucket_count"], count)
    case.assertEqual(result["buckets"], waveform(source.frames, source.codec, count))
    case.assertEqual(result["pcm_sha256"], pcm_sha256(source))
    case.assertEqual(result["sample_count"], len(source.frames))
    case.assertEqual(result["first_sample"], 0)
    case.assertEqual(result["format"]["codec"], source.codec)
    case.assertAlmostEqual(result["samples_per_bucket"], len(source.frames) / count)
    return result


def _check_image(case: NativeAcceptance, result: dict[str, Any], width: int, height: int) -> None:
    case.assertEqual(result["image"]["mimeType"], "image/png")
    data = base64.b64decode(result["image"]["data"], validate=True)
    case.assertTrue(data.startswith(b"\x89PNG\r\n\x1a\n"))
    case.assertEqual(struct.unpack(">II", data[16:24]), (width, height))


WAVEFORM_SOURCES = (
    tone(22050, "pcm_u8", 3000, step=7),
    tone(8000, "pcm_s8", 2000, step=3),
    tone(44100, "pcm_s16", 44100, channels=2, step=211),
    tone(48000, "pcm_s24", 9000, channels=2, step=5001),
    tone(44100, "pcm_f32", 7000, step=13),
    constant(8000, "pcm_s16", 5, -32768),
)


@acceptance_case
def audio_waveform_matches_model(case: NativeAcceptance) -> None:
    """Match per-bucket minimum and maximum of sources and the gain mix with the model."""
    document, columns, ids = _gain_scene(case, 24, 48000)
    _apply_gains(case, document, columns, ids)
    for index, source in enumerate(WAVEFORM_SOURCES):
        data = aiff_file(source) if source.codec == "pcm_s8" else wav_file(source)
        level = _import(case, document, f"W{index}", data)["level_id"]
        for buckets in (None, 7, 4096):
            with case.subTest(codec=source.codec, buckets=buckets):
                _check_source_waveform(case, document, level, source, buckets)
    mix = offline_mix(columns, 2, GAIN_END, 24)
    for buckets in (1, 300, 4096):
        with case.subTest(target="mix", buckets=buckets):
            params = {"start_frame": 2, "end_frame": GAIN_END, "bucket_count": buckets}
            result = _waveform(case, document, target_kind="mix", **params)
            case.assertEqual(result["buckets"], waveform(mix.frames, mix.codec, buckets))
            case.assertEqual(result["pcm_sha256"], mix.sha256())
            case.assertEqual(result["sample_count"], len(mix.frames))
            case.assertEqual(result["first_sample"], 2 * 2000)
            case.assertNotIn("image", result)
    imaged = _waveform(
        case, document, target_kind="mix", start_frame=0, end_frame=5, include_image=True
    )
    _check_image(case, imaged, 512, 128)
    level = _inspect(case, document)["sources"][0]["level_id"]
    tall = {"bucket_count": 2048, "include_image": True, "image_height": 512}
    _check_image(
        case, _waveform(case, document, target_kind="source", level_id=level, **tall), 2048, 512
    )


@acceptance_case
def audio_waveform_refusals(case: NativeAcceptance) -> None:
    """Refuse mixed-up targets, oversized images and silent or overlong mixes."""
    document = _scene(case, 24)
    source = constant(8000, "pcm_s16", 8000, 100)
    level = _import(case, document, "Tone", wav_file(source))["level_id"]
    for params, code in (
        ({"target_kind": "source"}, "invalid_params"),
        ({"target_kind": "source", "level_id": level, "start_frame": 0}, "invalid_params"),
        ({"target_kind": "mix", "start_frame": 0}, "invalid_params"),
        (
            {"target_kind": "mix", "level_id": level, "start_frame": 0, "end_frame": 1},
            "invalid_params",
        ),
        ({"target_kind": "mix", "start_frame": 0, "end_frame": 1}, "invalid_params"),
        ({"target_kind": "source", "level_id": level, "image_height": 64}, "invalid_params"),
        (
            {
                "target_kind": "source",
                "level_id": level,
                "bucket_count": 4096,
                "include_image": True,
            },
            "invalid_params",
        ),
    ):
        with case.subTest(params=params):
            error = case.failure("audio.waveform", _waveform_params(case, document, params))
            case.assertEqual(error["code"], code, error)
    _place(case, document, _column(case, document), level, Clip(source, 0, 0, 24))
    long = {"target_kind": "mix", "start_frame": 0, "end_frame": 14400}
    error = case.failure("audio.waveform", _waveform_params(case, document, long))
    case.assertEqual(error["code"], "resource_limit", error)
    unstable = _scene(case, 30000 / 1001)
    mix = {"target_kind": "mix", "start_frame": 0, "end_frame": 1}
    error = case.failure("audio.waveform", _waveform_params(case, unstable, mix))
    case.assertEqual(error["code"], "timing_conflict", error)


def _waveform_params(
    case: NativeAcceptance, document: str, params: dict[str, Any]
) -> dict[str, Any]:
    return {"document_id": document, "expected_revision": case.revisions[document], **params}


@acceptance_case
def audio_waveform_stale_revision(case: NativeAcceptance) -> None:
    """Refuse a waveform read at a revision the document has moved past, before any work."""
    document = _scene(case, 24)
    source = tone(8000, "pcm_s16", 8000, step=31)
    level = _import(case, document, "Tone", wav_file(source))["level_id"]
    column = _column(case, document)
    _place(case, document, column, level, Clip(source, 0, 0, 12))
    stale = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        "target_kind": "mix",
        "start_frame": 0,
        "end_frame": 11,
    }
    before = case.success("audio.waveform", stale)
    _set_gain(case, document, column, [GainKey(0, 0.5).json()])
    error = case.failure("audio.waveform", stale)
    case.assertEqual(error["code"], "revision_conflict", error)
    case.assertEqual(error["details"]["revision"], case.revisions[document])
    after = _waveform(case, document, target_kind="mix", start_frame=0, end_frame=11)
    case.assertNotEqual(after["pcm_sha256"], before["pcm_sha256"])


def _wider_fixtures() -> list[tuple[str, bytes, Source, str]]:
    """Files admitted only by canonicalization: name, bytes, decoded source, container."""
    s16 = tone(44100, "pcm_s16", 4410, channels=2, step=211)
    s24 = tone(48000, "pcm_s24", 4800, channels=2, step=5001)
    s8 = tone(8000, "pcm_s8", 800, step=3)
    u8 = tone(22050, "pcm_u8", 2206, step=7)
    f32 = tone(44100, "pcm_f32", 4410, step=13)
    rounded = int32_source(48000, 4800, channels=2)
    exact = Source(48000, "pcm_s32", tuple((float(i * 256 - (1 << 30)),) for i in range(4800)))
    return [
        ("aifc-none-16", aifc_file(s16, b"NONE"), s16, "aifc"),
        ("aifc-sowt-24", aifc_file(s24, b"sowt"), s24, "aifc"),
        ("aifc-fl32", aifc_file(f32, b"fl32"), f32, "aifc"),
        ("aifc-none-8", aifc_file(s8, b"NONE"), s8, "aifc"),
        ("aifc-none-32", aifc_file(rounded, b"NONE"), rounded, "aifc"),
        ("extensible-16", wav_extensible(s16), s16, "wav_extensible"),
        ("extensible-u8", wav_extensible(u8), u8, "wav_extensible"),
        ("extensible-float", wav_extensible(f32), f32, "wav_extensible"),
        ("extensible-32", wav_extensible(exact), exact, "wav_extensible"),
        ("wav-32", wav_file(rounded), rounded, "wav"),
        ("aiff-32", aiff_file(exact), exact, "aiff"),
    ]


def _canonical_file(source: Source) -> bytes:
    return aiff_file(source) if source.codec == "pcm_s8" else wav_file(source)


def _check_canonical(
    case: NativeAcceptance, record: dict[str, Any], data: bytes, source: Source, container: str
) -> Source:
    stored, lossy = canonical(source)
    case.assertEqual(record["pcm_sha256"], pcm_sha256(stored))
    case.assertEqual(record["format"]["codec"], stored.codec)
    case.assertEqual(record["container"], "aiff" if stored.codec == "pcm_s8" else "wav")
    case.assertEqual(record["source_sha256"], hashlib.sha256(_canonical_file(stored)).hexdigest())
    conversion = "int32_to_float32" if source.codec == "pcm_s32" else "none"
    expected = {
        "kind": "canonicalized",
        "container": container,
        "source_sha256": hashlib.sha256(data).hexdigest(),
        "conversion": conversion,
        "lossy": lossy,
    }
    case.assertEqual(record["origin"], expected)
    return stored


@acceptance_case
def audio_import_wider_formats_canonical(case: NativeAcceptance) -> None:
    """Admit AIFC, extensible WAV and 32-bit integers as canonical copies that reopen exactly."""
    document = _scene(case, 25)
    columns: list[Column] = []
    for name, data, source, container in _wider_fixtures():
        with case.subTest(fixture=name):
            record = _import(case, document, name, data)
            stored = _check_canonical(case, record, data, source, container)
            column = Column([Clip(stored, 0, 0, 2)], 1000)
            identifier = _column(case, document)
            _place(case, document, identifier, record["level_id"], column.clips[0])
            _assert_mix(case, _mixdown(case, document, 0, 1), offline_mix([column], 0, 1, 25))
            case.mutate("column.delete", document, column_id=identifier)
            columns.append(column)
    plain = _import(case, document, "Plain", wav_file(tone(8000, "pcm_s16", 800)))
    case.assertEqual(plain["origin"]["kind"], "file")
    case.assertFalse(plain["origin"]["lossy"])
    before = _inspect(case, document)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "wider"))
    info = case.success("scene.package_info", {"path": saved["package_directory"]})
    origins = {entry["name"]: entry["origin"] for entry in info["sounds"]}
    case.assertEqual(origins, {s["name"]: s["origin"] for s in before["sources"]})
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    after = _inspect(case, reopened)
    case.assertEqual(
        [s["origin"] for s in after["sources"]], [s["origin"] for s in before["sources"]]
    )
    case.assertEqual(_without_ids(after), _without_ids(before))


def _removal_scene(
    case: NativeAcceptance,
) -> tuple[str, dict[str, str], list[str], dict[str, Source]]:
    document = _scene(case, 24)
    sources = {
        "A": tone(8000, "pcm_s16", 8000, step=31),
        "B": tone(8000, "pcm_s16", 16000, step=53),
    }
    levels = {
        name: _import(case, document, name, wav_file(s))["level_id"] for name, s in sources.items()
    }
    columns = [_column(case, document), _column(case, document)]
    _place(case, document, columns[0], levels["A"], Clip(sources["A"], 0, 2, 5))
    _place(case, document, columns[0], levels["B"], Clip(sources["B"], 6, 0, 8))
    _place(case, document, columns[1], levels["A"], Clip(sources["A"], 3, 0, 10))
    return document, levels, columns, sources


def _removal_refusals(
    case: NativeAcceptance, document: str, levels: dict[str, str], columns: list[str]
) -> None:
    refuse = {"level_id": levels["A"], "exposure_policy": "refuse"}
    usage = _reject(case, document, "level.remove", refuse, "in_use")["details"]["usage"]
    rows = [(row["column_id"], row["first_frame"], row["last_frame"]) for row in usage["rows"]]
    case.assertEqual(rows, [(columns[0], 0, 4), (columns[1], 3, 12)])
    case.assertEqual(usage["cells"], 15)
    replace = {
        "level_id": levels["A"],
        "exposure_policy": "replace",
        "replacement_level_id": levels["B"],
    }
    error = _reject(case, document, "level.remove", replace, "invalid_params")
    case.assertEqual(error["details"]["reason"], "sound_level")
    case.mutate("column.update", document, column_id=columns[1], locked=True)
    clear = {"level_id": levels["A"], "exposure_policy": "clear"}
    _reject(case, document, "level.remove", clear, "locked")
    case.mutate("column.update", document, column_id=columns[1], locked=False)


def _stale_link(case: NativeAcceptance, document: str, level: str) -> dict[str, Any]:
    path = case.inputs / "removed.tsv"
    path.write_bytes(b"0.000000\tA\n")
    link = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        "level_id": level,
    }
    return case.mutate(
        "lipsync.import",
        None,
        path=str(path),
        format="rhubarb_tsv",
        shape_set="rhubarb_basic",
        source_link=link,
    )


@acceptance_case
def audio_level_remove_sound_source(case: NativeAcceptance) -> None:
    """Remove a sound source: refuse while clips play it, or clear them first (P-AU-12)."""
    document, levels, columns, sources = _removal_scene(case)
    analysis = _stale_link(case, document, levels["A"])["analysis_id"]
    _removal_refusals(case, document, levels, columns)
    clear = {"level_id": levels["A"], "exposure_policy": "clear"}
    removed = case.mutate("level.remove", document, **clear)
    case.assertEqual((removed["cells_cleared"], removed["cells_replaced"]), (15, 0))
    case.assertEqual(removed["usage_before"]["cells"], 15)
    inspected = _inspect(case, document)
    case.assertEqual([s["name"] for s in inspected["sources"]], ["B"])
    clips = [[c["timeline_start_frame"] for c in col["clips"]] for col in inspected["columns"]]
    case.assertEqual(clips, [[6], []])
    remaining = [Column([Clip(sources["B"], 6, 0, 8)])]
    _assert_mix(case, _mixdown(case, document, 0, 13), offline_mix(remaining, 0, 13, 24))
    gone = {"document_id": document, "level_id": levels["A"]}
    case.assertEqual(case.failure("level.inspect", gone)["code"], "invalid_handle")
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "removed"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    expected = _without_ids(inspected)
    expected["columns"] = expected["columns"][:1]  # a trailing empty column is not saved
    case.assertEqual(_without_ids(_inspect(case, reopened)), expected)
    unused = {"level_id": levels["B"], "exposure_policy": "refuse"}
    _reject(case, document, "level.remove", unused, "in_use")
    case.mutate(
        "audio.clip.remove", document, clip={"column_id": columns[0], "timeline_start_frame": 6}
    )
    case.mutate("level.remove", document, **unused)
    case.assertEqual(_inspect(case, document)["sources"], [])
    lips_document, lips_level, lips_column = mcp_lipsync_cases._drawing_scene(case, 24, 1)
    params = mcp_lipsync_cases._apply_params(lips_level, lips_column, analysis, 24, 0, {"A": 1})
    error = case.failure("lipsync.apply", case.write_params(lips_document, params))
    case.assertEqual(error["code"], "stale_analysis", error)


def _stable(inspected: dict[str, Any]) -> dict[str, Any]:
    """An `audio.inspect` result without the revision, which every write moves."""
    return {key: value for key, value in inspected.items() if key != "revision"}


def _clip_key(column: str, timeline: int) -> dict[str, Any]:
    return {"column_id": column, "timeline_start_frame": timeline}


def _update_clip(
    case: NativeAcceptance, document: str, column: str, timeline: int, placement: Clip
) -> dict[str, Any]:
    return case.mutate(
        "audio.clip.update",
        document,
        clip=_clip_key(column, timeline),
        overlap_policy="reject",
        placement=_placement(placement),
    )["clip"]


@acceptance_case
def audio_clip_inverse_by_operations_restores_the_start(case: NativeAcceptance) -> None:
    """Place, update, remove and re-place give back the starting `audio.inspect` and mix digest.

    The detached worker keeps no history, so the inverse is a sequence of operations built from
    what each call returned; no audio tool offers or declares undo."""
    document = _scene(case, 29.97)
    source = tone(48000, "pcm_s16", 48000 * 2, step=211)
    level = _import(case, document, "Dialogue", wav_file(source))["level_id"]
    column = _column(case, document, 900)
    kept, moving = Clip(source, 0, 2, 8), Clip(source, 12, 0, 6)
    _place(case, document, column, level, kept)
    _place(case, document, column, level, moving)
    end = 36
    start_inspect = _stable(_inspect(case, document))
    start_mix = _mixdown(case, document, 0, end)
    _assert_mix(case, start_mix, offline_mix([Column([kept, moving], 900)], 0, end, 29.97))
    extra, moved = Clip(source, 30, 5, 4), Clip(source, 20, 3, 7)
    _place(case, document, column, level, extra)
    _update_clip(case, document, column, 12, moved)
    removed = case.mutate("audio.clip.remove", document, clip=_clip_key(column, 0))["removed"]
    changed = _mixdown(case, document, 0, end)
    case.assertNotEqual(changed["pcm_sha256"], start_mix["pcm_sha256"])
    case.assertNotEqual(_stable(_inspect(case, document)), start_inspect)
    again = Clip(source, removed["timeline_start_frame"], removed["source_start_frame"], 8)
    case.assertEqual(removed["frame_count"], again.count)
    case.mutate("audio.clip.place", document, **_place_params(column, removed["level_id"], again))
    _update_clip(case, document, column, 20, moving)
    case.mutate("audio.clip.remove", document, clip=_clip_key(column, 30))
    case.assertEqual(_stable(_inspect(case, document)), start_inspect)
    restored = _mixdown(case, document, 0, end)
    case.assertEqual(restored["pcm_sha256"], start_mix["pcm_sha256"])
    first_file, last_file = Path(start_mix["output_path"]), Path(restored["output_path"])
    case.assertEqual(last_file.read_bytes(), first_file.read_bytes())
    for tool in case.capabilities()["tools"]:
        if tool["name"].startswith("audio."):
            with case.subTest(tool=tool["name"]):
                case.assertEqual(tool["effects"].get("undo", "none"), "none")
                case.assertNotRegex(tool["name"], r"(^|\.)(undo|redo)(\.|$)")


@acceptance_case
def audio_clip_update_survives_save_and_reopen_at_a_fractional_rate(
    case: NativeAcceptance,
) -> None:
    """`audio.clip.update` at 23.976 keeps a negative native start and the exact mix through two
    package round trips, the second after another update of the reopened clip (R10)."""
    document = _scene(case, 23.976)
    source = tone(44100, "pcm_s16", 44100 * 2, step=127)
    level = _import(case, document, "Dialogue", wav_file(source))["level_id"]
    column = _column(case, document, 800)
    _place(case, document, column, level, Clip(source, 6, 4, 10))
    first = Clip(source, 2, 9, 12)
    updated = _update_clip(case, document, column, 6, first)
    case.assertEqual(
        (updated["native_start_frame"], updated["timeline_start_frame"]), (-7, first.timeline)
    )
    end = 18
    _assert_mix(
        case, _mixdown(case, document, 0, end), offline_mix([Column([first], 800)], 0, end, 23.976)
    )
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "first"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    inspected = _inspect(case, reopened)
    clip = inspected["columns"][0]["clips"][0]
    case.assertEqual(
        (
            clip["native_start_frame"],
            clip["timeline_start_frame"],
            clip["source_start_frame"],
            clip["frame_count"],
        ),
        (-7, 2, 9, 12),
    )
    case.assertEqual(_without_ids(inspected), _without_ids(_inspect(case, document)))
    _assert_mix(
        case, _mixdown(case, reopened, 0, end), offline_mix([Column([first], 800)], 0, end, 23.976)
    )
    second = Clip(source, 3, 11, 8)
    moved = _update_clip(case, reopened, inspected["columns"][0]["column_id"], 2, second)
    case.assertEqual(moved["native_start_frame"], -8)
    resaved = case.mutate("scene.save_copy", reopened, directory=str(case.workspace / "second"))
    again = case.mutate("scene.open", None, path=resaved["package_directory"])["document_id"]
    case.assertEqual(_without_ids(_inspect(case, again)), _without_ids(_inspect(case, reopened)))
    _assert_mix(
        case, _mixdown(case, again, 0, end), offline_mix([Column([second], 800)], 0, end, 23.976)
    )
