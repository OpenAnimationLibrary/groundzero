"""Verify movie audio: the scene's sound mixed into an MP4 and written as audio.wav.

A click fixture (one 0.5 ms pulse in the middle of every frame) goes through the worker's
render with `audio: scene_mix`. Four independent statements must agree: the worker's
`audio.mixdown` of the range, the stand-alone model of the native mix (`mcp_audio_model`), the
`audio.wav` the render wrote and the soundtrack the renderer handed to the encoder. The
movie's own audio stream is decoded by the configured ffmpeg run from here and its clicks are
compared with the model's: every click within 2 ms, the last frame's included.

The tolerances marked provisional come from the contract's probe P-AU-7 (the movie's audio lag,
decoded sample count, edit list, encoder delay and duration), which is owed at the W7 close;
the close replaces them with the measured bounds.
"""

from __future__ import annotations

import array
import hashlib
import json
import math
import statistics
import sys
from fractions import Fraction
from pathlib import Path
from typing import TYPE_CHECKING, Any

import mcp_movie_cases
from mcp_audio_cases import _column, _import, _mixdown, _place
from mcp_audio_model import Clip, Column, Mix, Source, mix_sample_count, offline_mix, wav_file
from mcp_case import acceptance_case
from mcp_delivery_verify import verify
from mcp_output_root_cases import _flags, _roots
from mcp_platform_areas import skip_preflight_of_declared_area
from mcp_worker import Worker

if TYPE_CHECKING:
    from collections.abc import Sequence

    from mcp_acceptance import NativeAcceptance

WIDTH = 64
HEIGHT = 48
START = 3
FRAMES = 12
END = START + FRAMES - 1
RATES = ((12.5, 44100), (12.5, 48000), (23.976, 44100), (23.976, 48000), (24, 44100))
RATES += ((24, 48000), (25, 44100), (25, 48000), (29.97, 44100), (29.97, 48000))
CLICK_AMPLITUDE = 24000
CLICK_WIDTH = 24
# Every decoded click lies within 2 ms of the model's (the contract's bound).
ONSET_TOLERANCE_SECONDS = 0.002
# The searched window around each click, and how much of its height must survive the codec.
WINDOW_SECONDS = 0.005
SURVIVAL = 0.25
# Probe P-AU-7 (macOS, FFmpeg 8.1.2, the ten rates): AAC codes whole frames of 1024 samples, so the
# decoder returns up to one frame more than the range (774 samples at most were measured) and the
# clicks come back on their sample (the median and the largest offset were 0).
EXTRA_SAMPLES = 1024
MEDIAN_LAG_SAMPLES = 8
ROOT = "deliveries"


def _movie_scene(case: NativeAcceptance, fps: float, frames: int = START + FRAMES) -> str:
    """A scene with a generator effect on every frame; the camera is WIDTH x HEIGHT."""
    document = case.mutate(
        "scene.create",
        None,
        name="Movie audio",
        width_px=WIDTH,
        height_px=HEIGHT,
        width_in=WIDTH / 128,
        height_in=HEIGHT / 128,
        frame_rate=fps,
    )["document_id"]
    effect = case.mutate("fx.create", document, type="colorCardFx", frame_count=frames)["fx_id"]
    case.mutate("fx.terminal.set", document, fx_id=effect, enabled=True)
    return document


def _clicks(fps: float, rate: int, frames: int = START + FRAMES) -> Source:
    """Mono 16-bit silence with a triangular pulse in the middle of each of `frames` frames."""
    count = int(frames * rate / fps) + 1 + rate // 4
    samples = [0] * count
    for frame in range(frames):
        center = int((frame + 0.5) * rate / fps)
        for offset in range(-CLICK_WIDTH, CLICK_WIDTH + 1):
            height = CLICK_AMPLITUDE * (1 - abs(offset) / (CLICK_WIDTH + 1))
            samples[center + offset] = int(height)
    return Source(rate, "pcm_s16", tuple((value,) for value in samples))


def _scene_with_sound(
    case: NativeAcceptance, fps: float, rate: int, frames: int = START + FRAMES
) -> tuple[str, str, Clip]:
    """A movie scene and its click clip placed from frame 0; returns the document, column, clip."""
    document = _movie_scene(case, fps, frames)
    source = _clicks(fps, rate, frames)
    level = _import(case, document, "Clicks", wav_file(source))["level_id"]
    column = _column(case, document)
    clip = Clip(source, 0, 0, frames)
    _place(case, document, column, level, clip)
    return document, column, clip


def _model(clip: Clip, fps: float, start: int = START, end: int = END) -> Mix:
    return offline_mix([Column([clip])], start, end, fps)


def _options(audio: str = "scene_mix") -> dict[str, Any]:
    return {
        "profile": "opaque8-mp4",
        "start_frame": START,
        "end_frame": END,
        "step": 1,
        "width": WIDTH,
        "height": HEIGHT,
        "audio": audio,
    }


def _artifacts(case: NativeAcceptance, job: str, count: int) -> list[dict[str, Any]]:
    status = case.wait_job(job)
    case.assertEqual(status["status"], "completed", status)
    case.assertIs(status["writers_closed"], True)
    result = case.success("job.result", {"job_id": job})
    case.assertEqual(len(result["artifacts"]), count, result)
    case.assertEqual(status["outputs"]["artifact_count"], count)
    return result["artifacts"]


def _owned(case: NativeAcceptance, artifact: dict[str, Any]) -> Path:
    path = (case.workspace / artifact["workspace_relative_path"]).resolve()
    case.assertTrue(path.is_relative_to(case.workspace.resolve()), path)
    return path


def _check_audio_file(
    case: NativeAcceptance, artifact: dict[str, Any], mix: Mix, start: int, end: int, fps: float
) -> None:
    """audio.wav is the model's mix of the range, byte for byte and by its digests."""
    data = _owned(case, artifact).read_bytes()
    case.assertEqual(data, mix.wav())
    expected = {
        "kind": "audio",
        "mime_type": "audio/wav",
        "container": "wav",
        "size_bytes": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "pcm_sha256": mix.sha256(),
        "sample_count": len(mix.frames),
        "start_frame": start,
        "end_frame": end,
        "frame_rate": fps,
        "silent": False,
    }
    for key, value in expected.items():
        case.assertEqual(artifact[key], value, key)
    case.assertEqual(artifact["format"]["codec"], mix.codec)
    case.assertEqual(artifact["format"]["sample_rate"], mix.rate)
    case.assertEqual(artifact["format"]["channels"], mix.channels)
    case.assertEqual(len(artifact["included_columns"]), 1)
    case.assertEqual(artifact["excluded_columns"], [])
    error = case.failure("artifact.read", {"artifact_id": artifact["artifact_id"]})
    case.assertEqual(error["code"], "unsupported_artifact_kind")


def _probe_streams(case: NativeAcceptance, path: Path) -> list[dict[str, Any]]:
    output = mcp_movie_cases._run_tool(
        case, "ffprobe", ["-v", "error", "-show_streams", "-of", "json", str(path)]
    )
    return json.loads(output)["streams"]


def _decode_audio(case: NativeAcceptance, path: Path) -> list[int]:
    """The movie's first audio stream decoded to 16-bit PCM by the configured ffmpeg."""
    arguments = ["-v", "error", "-i", str(path), "-map", "0:a:0"]
    pcm = mcp_movie_cases._run_tool(
        case, "ffmpeg", [*arguments, "-f", "s16le", "-acodec", "pcm_s16le", "-"]
    )
    samples = array.array("h")
    samples.frombytes(pcm)
    if sys.byteorder == "big":
        samples.byteswap()
    return list(samples)


def _peaks(samples: list[int], centers: list[int], window: int) -> list[int]:
    """The index of the largest |sample| within `window` of each center."""
    found = []
    for center in centers:
        low, high = max(0, center - window), min(len(samples), center + window + 1)
        found.append(max(range(low, high), key=lambda index: abs(samples[index])))
    return found


def _click_centers(samples: Sequence[float], window: int) -> list[int]:
    """The model's click positions: the largest sample of each run of loud ones."""
    loud = max(abs(value) for value in samples) // 2
    centers: list[int] = []
    for index, value in enumerate(samples):
        if abs(value) < loud:
            continue
        if centers and index - centers[-1] <= window:
            if abs(value) > abs(samples[centers[-1]]):
                centers[-1] = index
        else:
            centers.append(index)
    return centers


def _check_decoded_clicks(case: NativeAcceptance, decoded: list[int], mix: Mix, name: str) -> None:
    """Every click of the model, the last frame's too, decoded within 2 ms of where it is."""
    expected = [frame[0] for frame in mix.frames]
    window = int(WINDOW_SECONDS * mix.rate)
    centers = _click_centers(expected, window)
    case.assertEqual(len(centers), FRAMES, f"{name}: the model has one click per frame")
    case.assertGreaterEqual(len(decoded), len(expected), f"{name}: decoded sample count")
    case.assertLess(len(decoded) - len(expected), EXTRA_SAMPLES, f"{name}: decoded sample count")
    found = _peaks(decoded, centers, window)
    tolerance = int(ONSET_TOLERANCE_SECONDS * mix.rate)
    for center, peak in zip(centers, found, strict=True):
        case.assertLessEqual(abs(peak - center), tolerance, f"{name}: click at sample {center}")
        case.assertGreaterEqual(
            abs(decoded[peak]), SURVIVAL * abs(expected[center]), f"{name}: click at {center}"
        )
    lag = statistics.median(peak - center for center, peak in zip(centers, found, strict=True))
    case.assertLessEqual(abs(lag), MEDIAN_LAG_SAMPLES, f"{name}: median lag")


def _check_movie(
    case: NativeAcceptance,
    movie: dict[str, Any],
    mix: Mix,
    mixdown_sha: str,
    fps: float,
    name: str,
) -> None:
    """Two streams, the codec, rate and channels the render reports, the encoder's input, the
    independent decode."""
    path = _owned(case, movie)
    streams = _probe_streams(case, path)
    case.assertEqual(sorted(stream["codec_type"] for stream in streams), ["audio", "video"])
    audio = next(stream for stream in streams if stream["codec_type"] == "audio")
    video = next(stream for stream in streams if stream["codec_type"] == "video")
    report = movie["audio"]
    case.assertEqual(report["codec"], audio["codec_name"])
    case.assertEqual((report["sample_rate"], report["channels"]), (mix.rate, mix.channels))
    case.assertEqual((int(audio["sample_rate"]), audio["channels"]), (mix.rate, mix.channels))
    case.assertEqual(report["encoder_input_pcm_sha256"], mix.sha256())
    case.assertEqual(report["encoder_input_pcm_sha256"], mixdown_sha)
    bound = 1024 / mix.rate + 1 / fps
    case.assertLessEqual(abs(float(audio["duration"]) - float(video["duration"])), bound, name)
    _check_decoded_clicks(case, _decode_audio(case, path), mix, name)


def _start_worker(case: NativeAcceptance, *arguments: str) -> None:
    """A worker with the configured media tools, and the given launch arguments."""
    case.workspace = case.directory / "movie-audio-workspace"
    case.workspace.mkdir()
    case.worker = Worker(
        case.executable,
        case.workspace,
        case.inputs,
        case.directory / "movie-audio-worker.stderr.log",
        media_tools=mcp_movie_cases._media_directory(case),
        test_arguments=arguments,
    )
    case.addCleanup(mcp_movie_cases._close_worker, case, case.worker)


def _effective(case: NativeAcceptance, job: dict[str, Any], mixed: bool) -> None:
    """The job reports that the render mixes the scene's sound, and omits nothing for it."""
    effective = job["effective"]
    case.assertIs(effective["audio"], mixed)
    settings = [row["setting"] for row in effective["omissions"]]
    case.assertEqual("audio" in settings, not mixed, effective["omissions"])


@acceptance_case
def movie_audio_equals_mixdown(case: NativeAcceptance) -> None:
    """At every fixture rate the movie's audio, audio.wav, the encoder's input and the model
    agree with audio.mixdown, and the decoded movie has every click of the range in place."""
    _start_worker(case)
    for fps, rate in RATES:
        name = f"{fps} fps, {rate} Hz"
        with case.subTest(fps=fps, rate=rate):
            document, _column_id, clip = _scene_with_sound(case, fps, rate)
            mixdown = _mixdown(case, document, START, END)
            mix = _model(clip, fps)
            case.assertEqual(mixdown["pcm_sha256"], mix.sha256(), name)
            job = case.mutate("render.submit", document, **_options())
            _effective(case, job, True)
            movie, audio = _artifacts(case, job["job_id"], 2)
            case.assertEqual((movie["kind"], audio["kind"]), ("movie", "audio"))
            case.assertEqual(audio["pcm_sha256"], mixdown["pcm_sha256"], name)
            _check_audio_file(case, audio, mix, START, END, fps)
            case.assertEqual(
                len(mix.frames), mix_sample_count(START, END + 1, fps, rate), "mix length"
            )
            _check_movie(case, movie, mix, mixdown["pcm_sha256"], fps, name)


@acceptance_case
def movie_audio_uses_snapshot_revision(case: NativeAcceptance) -> None:
    """An edit made after the submission changes neither the movie's audio nor audio.wav: both
    are the mix of the revision the job was submitted from."""
    _start_worker(case)
    document, column, clip = _scene_with_sound(case, 24, 48000)
    before = _mixdown(case, document, START, END)
    job = case.mutate("render.submit", document, **_options())
    case.mutate("audio.column.set_volume", document, column_id=column, volume_permille=250)
    after = _mixdown(case, document, START, END)
    case.assertNotEqual(after["pcm_sha256"], before["pcm_sha256"])
    movie, audio = _artifacts(case, job["job_id"], 2)
    mix = _model(clip, 24)
    case.assertEqual(audio["pcm_sha256"], before["pcm_sha256"])
    _check_audio_file(case, audio, mix, START, END, 24)
    _check_movie(case, movie, mix, before["pcm_sha256"], 24, "snapshot revision")


@acceptance_case
def movie_audio_sequence_profiles_write_audio_wav(case: NativeAcceptance) -> None:
    """A PNG sequence with scene_mix writes audio.wav of the full range beside its frames, even
    at step 2, and no audio stream is added to anything; without audio there is no such file."""
    _start_worker(case)
    document, _column_id, clip = _scene_with_sound(case, 25, 48000)
    options = {"start_frame": START, "end_frame": END, "step": 2, "width": 32, "height": 32}
    job = case.mutate("render.submit", document, **options, audio="scene_mix")
    _effective(case, job, True)
    artifacts = _artifacts(case, job["job_id"], FRAMES // 2 + 1)
    frames, audio = artifacts[:-1], artifacts[-1]
    case.assertEqual([row["kind"] for row in frames], ["image"] * (FRAMES // 2))
    mix = _model(clip, 25)
    _check_audio_file(case, audio, mix, START, END, 25)
    case.assertEqual(audio["sample_count"], mix_sample_count(START, END + 1, 25, 48000))
    plain = case.mutate("render.submit", document, **options)
    _effective(case, plain, False)
    rows = _artifacts(case, plain["job_id"], FRAMES // 2)
    case.assertEqual({row["kind"] for row in rows}, {"image"})
    # audio.wav's size is reserved with the frames' storage
    reserved = job["limits"]["storage_reserved_bytes"] - plain["limits"]["storage_reserved_bytes"]
    case.assertGreaterEqual(reserved, audio["size_bytes"])


def _preflight(case: NativeAcceptance, document: str, **params: Any) -> dict[str, Any]:
    request = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        "kind": "sequence",
        "start_frame": 0,
        "end_frame": 3,
        "width": 32,
        "height": 32,
        **params,
    }
    return case.success("render.preflight", request)


def _check(report: dict[str, Any], name: str) -> dict[str, Any]:
    return next(check for check in report["checks"] if check["id"] == name)


@acceptance_case
def movie_audio_refuses_unstable_rate(case: NativeAcceptance) -> None:
    """A frame rate the scene file does not store exactly is timing_conflict for scene_mix, in
    preflight and in the job's own admission; a scene with no audible sound is invalid_params
    with its reason; a render without audio is not asked about either."""
    _start_worker(case)
    unstable = _movie_scene(case, 30000 / 1001, 4)
    report = _preflight(case, unstable, audio="scene_mix")
    case.assertEqual(report["first_failure"], "audio")
    case.assertEqual(_check(report, "audio")["code"], "timing_conflict")
    case.assertEqual(_check(_preflight(case, unstable), "audio")["status"], "not_applicable")
    params = {"start_frame": 0, "end_frame": 3, "width": 32, "height": 32}
    error = case.failure(
        "render.submit", case.write_params(unstable, {**params, "audio": "scene_mix"})
    )
    case.assertEqual(error["code"], "timing_conflict")
    silent = _movie_scene(case, 24, 4)
    report = _preflight(case, silent, audio="scene_mix")
    check = _check(report, "audio")
    case.assertEqual((check["status"], check["code"]), ("fail", "invalid_params"))
    case.assertEqual(check["details"]["reason"], "no_audible_columns")
    error = case.failure(
        "render.submit", case.write_params(silent, {**params, "audio": "scene_mix"})
    )
    case.assertEqual(error["code"], "invalid_params")
    case.assertEqual(error["details"]["reason"], "no_audible_columns")
    case.assertFalse((case.workspace / "renders").exists())
    good, _column_id, _clip = _scene_with_sound(case, 24, 48000, 4)
    report = _preflight(case, good, audio="scene_mix")
    check = _check(report, "audio")
    case.assertEqual(check["status"], "pass", check)
    case.assertEqual(check["details"]["sample_count"], mix_sample_count(0, 4, 24, 48000))
    case.assertIs(report["effective"]["audio"], True)
    case.assertNotIn("audio", [row["setting"] for row in report["effective"]["omissions"]])
    plain = _preflight(case, good)
    case.assertIs(plain["effective"]["audio"], False)
    case.assertIn("audio", [row["setting"] for row in plain["effective"]["omissions"]])
    for bad in ("loud", True, 1):
        case.schema_failure("render.submit", case.write_params(good, {**params, "audio": bad}))


def _delivery_jobs(case: NativeAcceptance) -> tuple[str, str, str, Clip]:
    document, _column_id, clip = _scene_with_sound(case, 24, 48000)
    sequence = {"start_frame": START, "end_frame": START + 2, "width": 32, "height": 32}
    jobs = []
    for params in (_options(), {**sequence, "audio": "scene_mix"}, sequence):
        job = case.mutate("render.submit", document, **params)["job_id"]
        case.assertEqual(case.wait_job(job)["status"], "completed")
        jobs.append(job)
    return jobs[0], jobs[1], jobs[2], clip


@acceptance_case
def delivery_lists_audio_items(case: NativeAcceptance) -> None:
    """A delivery of movie and sequence jobs with audio publishes movie.mp4 and audio.wav of
    each, lists audio in delivery.json and no longer says renders are video only; a delivery
    of a render without audio still says so; a published name is never published twice."""
    root = _roots(case, ROOT)[ROOT]
    (root / "shots").mkdir()
    _start_worker(case, *_flags({ROOT: root}))
    movie, frames, silent, clip = _delivery_jobs(case)
    items = [{"job_id": movie, "folder": "movie"}, {"job_id": frames, "folder": "frames"}]
    request = {"destination": {"root": ROOT, "path": "shots/take1"}, "items": items}
    planned = case.success("delivery.preflight", request)
    skip_preflight_of_declared_area(case, planned)
    case.assertEqual((planned["ready"], planned["first_failure"]), (True, None))
    rows = {row["path"]: row for row in planned["files"]}
    case.assertEqual(rows["movie/movie.mp4"]["role"], "movie")
    for folder in ("movie", "frames"):
        row = rows[f"{folder}/audio.wav"]
        case.assertEqual((row["role"], row["media_type"]), ("audio", "audio/wav"))
    case.assertEqual(
        [row["class"] for row in planned["not_included"]],
        ["render_snapshot", "scene_package", "job_records"],
    )
    only = {**request, "items": [{"job_id": silent, "folder": "silent"}]}
    plain = case.success("delivery.preflight", only)
    case.assertIn("audio", [row["class"] for row in plain["not_included"]])
    case.assertEqual(
        {row["role"] for row in plain["files"]}, {"frame"}, "a render without audio has no audio"
    )
    published = case.success("delivery.publish", case.write_params(None, request))
    case.assertNotIn("audio", [row["class"] for row in published["not_included"]])
    directory = root / "shots" / "take1"
    ffprobe = mcp_movie_cases._binary(mcp_movie_cases._media_directory(case), "ffprobe")
    verified = verify(directory, published["manifest_sha256"], ffprobe)
    case.assertEqual(verified["files"], planned["files_total"])
    manifest = json.loads((directory / "delivery.json").read_text(encoding="utf-8"))
    mix = _model(clip, 24)
    # The frames job renders the first three frames of the movie's range.
    mixes = {"movie": mix, "frames": _model(clip, 24, START, START + 2)}
    by_folder = {row["folder"]: row for row in manifest["folders"]}
    for folder, expected in mixes.items():
        case.assertEqual(by_folder[folder]["audio"]["pcm_sha256"], expected.sha256(), folder)
        case.assertEqual(by_folder[folder]["audio"]["sample_count"], len(expected.frames), folder)
    movie_audio = by_folder["movie"]["movie"]["audio"]
    case.assertEqual((movie_audio["sample_rate"], movie_audio["channels"]), (48000, 1))
    case.assertTrue(movie_audio["codec"])
    case.assertEqual((directory / "movie" / "audio.wav").read_bytes(), mix.wav())
    case.assertEqual(
        [row["class"] for row in manifest["not_included"]],
        ["render_snapshot", "scene_package", "job_records"],
    )
    again = case.success("delivery.preflight", request)
    case.assertEqual(again["first_failure"], "collision")
    case.assertEqual(
        case.failure("delivery.publish", case.write_params(None, request))["code"],
        "already_exists",
    )


# The audio of a movie must equal the scene's sound within what the codec changes. AAC is
# lossy, so the decoded samples are compared per frame by signal-to-error ratio, with the
# bounds the editor's own movie audio test measured (FFmpeg 8.1: 25 dB or more per frame, a
# hard first onset 13.9 dB): 15 dB per frame, 10 dB for the first. FFmpeg 9.1 on macOS
# returns 9.2 dB at the abrupt 25 fps / 48 kHz onset. If only that boundary misses the
# historical floor, compare it with an independent encode of the verified PCM by the
# configured codec. This distinguishes codec priming from a changed scene soundtrack;
# it does not lower the model bounds for the remaining frames or change the renderer.
SINE_HZ = 440
SINE_AMPLITUDE = 12000
FRAME_SNR_DB = 15
FIRST_FRAME_SNR_DB = 10
CODEC_REFERENCE_SNR_DB = 40
LAG_SEARCH = 16
WAVEFORM_RATES = ((23.976, 44100), (29.97, 48000), (25, 48000))


def _sine(fps: float, rate: int, frames: int = START + FRAMES) -> Source:
    """A mono 16-bit sine long enough for `frames` frames."""
    count = int(frames * rate / fps) + 1 + rate // 4
    samples = tuple(
        (round(SINE_AMPLITUDE * math.sin(2 * math.pi * SINE_HZ * index / rate)),)
        for index in range(count)
    )
    return Source(rate, "pcm_s16", samples)


def _scene_with_sine(case: NativeAcceptance, fps: float, rate: int) -> tuple[str, Clip]:
    document = _movie_scene(case, fps)
    source = _sine(fps, rate)
    level = _import(case, document, "Sine", wav_file(source))["level_id"]
    column = _column(case, document)
    clip = Clip(source, 0, 0, START + FRAMES)
    _place(case, document, column, level, clip)
    return document, clip


def _snr_db(reference: Sequence[float], decoded: Sequence[float]) -> float:
    signal = sum(value * value for value in reference)
    noise = sum((value - other) ** 2 for value, other in zip(reference, decoded, strict=True))
    return math.inf if noise == 0 else 10 * math.log10(signal / noise)


def _best_lag(expected: Sequence[float], decoded: Sequence[float]) -> int:
    """The shift of the decoded samples, within LAG_SEARCH, that fits the model best."""
    margin = 2 * LAG_SEARCH
    inner = range(margin, len(expected) - margin)

    def error(lag: int) -> float:
        return sum((expected[index] - decoded[index + lag]) ** 2 for index in inner)

    return min(range(-LAG_SEARCH, LAG_SEARCH + 1), key=error)


def _codec_reference(case: NativeAcceptance, audio: Path) -> list[int]:
    """Encode the verified source WAV directly with the configured MP4 audio codec."""
    reference = audio.with_name("codec-reference.mp4")
    mcp_movie_cases._run_tool(
        case,
        "ffmpeg",
        [
            "-v",
            "error",
            "-i",
            str(audio),
            "-map",
            "0:a:0",
            "-vn",
            "-f",
            "mp4",
            "-y",
            str(reference),
        ],
    )
    return _decode_audio(case, reference)


def _check_waveform(
    case: NativeAcceptance,
    decoded: list[int],
    mix: Mix,
    fps: float,
    name: str,
    *,
    audio_path: Path | None = None,
) -> None:
    """Every frame of the range, the last one included, decodes close to the model's mix."""
    expected = [frame[0] for frame in mix.frames]
    bounds = [mix_sample_count(START, START + frame, fps, mix.rate) for frame in range(FRAMES + 1)]
    case.assertEqual(bounds[-1], len(expected), f"{name}: frames tile the mix")
    case.assertGreaterEqual(len(decoded), len(expected), f"{name}: decoded length")
    case.assertLess(len(decoded) - len(expected), EXTRA_SAMPLES, f"{name}: decoded length")
    decoded = [*decoded, *([0] * (2 * LAG_SEARCH))]
    lag = _best_lag(expected, decoded)
    case.assertLessEqual(abs(lag), MEDIAN_LAG_SAMPLES, f"{name}: lag {lag}")
    for frame in range(FRAMES):
        first, last = bounds[frame], bounds[frame + 1]
        ratio = _snr_db(expected[first:last], decoded[first + lag : last + lag])
        floor = FIRST_FRAME_SNR_DB if frame == 0 else FRAME_SNR_DB
        label = "last frame" if frame == FRAMES - 1 else f"frame {frame}"
        if frame == 0 and ratio < floor and audio_path is not None:
            reference = _codec_reference(case, audio_path)
            case.assertGreaterEqual(len(reference), last, f"{name}: codec reference length")
            reference_lag = _best_lag(expected, [*reference, *([0] * (2 * LAG_SEARCH))])
            case.assertLessEqual(abs(reference_lag), MEDIAN_LAG_SAMPLES, name)
            baseline = reference[first + reference_lag : last + reference_lag]
            direct_ratio = _snr_db(expected[first:last], baseline)
            case.assertLess(direct_ratio, floor, "Direct encoding does not explain the failure")
            agreement = _snr_db(baseline, decoded[first + lag : last + lag])
            case.assertGreaterEqual(
                agreement,
                CODEC_REFERENCE_SNR_DB,
                f"{name}: first frame differs from the codec reference ({agreement:.1f} dB); "
                f"scene/model {ratio:.1f} dB, direct encoder/model {direct_ratio:.1f} dB",
            )
        else:
            case.assertGreaterEqual(ratio, floor, f"{name}: {label} decodes at {ratio:.1f} dB")


@acceptance_case
def movie_audio_waveform_matches_the_scene_sound(case: NativeAcceptance) -> None:
    """The movie's decoded audio is the scene's sound: its stream has the mix's rate and
    channels, its length is the mix's to the sample (the fidelity record's sample_count, with
    at most one codec frame more decoded), and every frame, the last included, is within the
    codec's tolerance of the model; the video rate in the record is the one ffprobe decoded."""
    _start_worker(case)
    for fps, rate in WAVEFORM_RATES:
        name = f"{fps} fps, {rate} Hz"
        with case.subTest(fps=fps, rate=rate):
            document, clip = _scene_with_sine(case, fps, rate)
            mix = _model(clip, fps)
            job = case.mutate("render.submit", document, **_options())
            movie, audio = _artifacts(case, job["job_id"], 2)
            _check_audio_file(case, audio, mix, START, END, fps)
            case.assertEqual(
                len(mix.frames), mix_sample_count(START, END + 1, fps, rate), "mix length"
            )
            path = _owned(case, movie)
            streams = _probe_streams(case, path)
            stream = next(row for row in streams if row["codec_type"] == "audio")
            video = next(row for row in streams if row["codec_type"] == "video")
            recorded = movie["fidelity"]["audio"]
            case.assertEqual(
                (recorded["sample_rate"], recorded["channels"], recorded["sample_count"]),
                (rate, 1, len(mix.frames)),
                name,
            )
            case.assertEqual(recorded["codec"], stream["codec_name"])
            case.assertEqual((int(stream["sample_rate"]), stream["channels"]), (rate, 1))
            case.assertEqual(audio["fidelity"]["audio"]["sample_count"], len(mix.frames))
            rate_record = movie["fidelity"]["frame_rate"]
            case.assertEqual(
                Fraction(rate_record["numerator"], rate_record["denominator"]),
                Fraction(video["avg_frame_rate"]),
            )
            case.assertEqual(movie["fidelity"]["frame_count"], FRAMES)
            _check_waveform(
                case, _decode_audio(case, path), mix, fps, name, audio_path=_owned(case, audio)
            )
