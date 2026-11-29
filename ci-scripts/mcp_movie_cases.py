"""Verify native MP4 delivery with independent metadata and decoded-pixel oracles."""

from __future__ import annotations

import hashlib
import json
import math
import os
import re
import shutil
import stat
import subprocess
from fractions import Fraction
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_scene_access_cases import discard, open_scene
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance


WIDTH = 320
HEIGHT = 240
FRAME_RATE = 12
START_FRAME = 10
COLORS = (
    (240, 32, 16, 128),
    (16, 240, 64, 128),
    (32, 48, 240, 128),
    (240, 192, 32, 128),
    (16, 224, 240, 128),
    (208, 32, 224, 128),
)


def _fidelity_rate(fidelity: dict[str, Any]) -> Fraction:
    rate = fidelity["frame_rate"]
    return Fraction(rate["numerator"], rate["denominator"])


def _media_directory(case: NativeAcceptance) -> Path:
    directory = case.media_tools
    if directory is None:
        case.fail(
            "Movie qualification requires --media-tools with real ffmpeg and ffprobe binaries"
        )
    return directory


def _binary(directory: Path, name: str) -> Path:
    return directory / (name + ".exe" if os.name == "nt" else name)


def _close_worker(case: NativeAcceptance, worker: Worker) -> None:
    worker.close()
    diagnostics = worker.log_path.read_text(encoding="utf-8", errors="replace")
    case.assertEqual(worker.process.returncode, 0, diagnostics)


def _start_configured_worker(case: NativeAcceptance, directory: Path) -> None:
    case.workspace = case.directory / "movie-workspace"
    case.workspace.mkdir()
    case.worker = Worker(
        case.executable,
        case.workspace,
        case.inputs,
        case.directory / "movie-worker.stderr.log",
        media_tools=directory,
    )
    case.addCleanup(_close_worker, case, case.worker)


def _fixture(case: NativeAcceptance) -> tuple[str, str]:
    document = case.mutate(
        "scene.create",
        None,
        name="Movie temporal colors",
        width_px=WIDTH,
        height_px=HEIGHT,
        width_in=2.5,
        height_in=1.875,
        frame_rate=FRAME_RATE,
    )["document_id"]
    effect = case.mutate(
        "fx.create", document, type="colorCardFx", frame_count=START_FRAME + len(COLORS)
    )["fx_id"]
    for frame, color in enumerate(COLORS, START_FRAME):
        case.mutate(
            "fx.parameter.set_key",
            document,
            fx_id=effect,
            parameter="color",
            frame=frame,
            value=list(color),
        )
    case.mutate("fx.terminal.set", document, fx_id=effect, enabled=True)
    return document, effect


def _options() -> dict[str, Any]:
    return {
        "profile": "opaque8-mp4",
        "start_frame": START_FRAME,
        "end_frame": START_FRAME + len(COLORS) - 1,
        "step": 1,
        "width": WIDTH,
        "height": HEIGHT,
    }


def _movie_artifact(case: NativeAcceptance, job: dict[str, Any]) -> dict[str, Any]:
    status = case.wait_job(job["job_id"])
    case.assertEqual(status["status"], "completed", status)
    case.assertIs(status["writers_closed"], True)
    case.assertEqual(status["completed_frames"], len(COLORS))
    case.assertEqual(status["failed_frames"], 0)
    case.assertEqual(status["profile"], "opaque8-mp4")
    case.assertEqual(status["frame_rate"], FRAME_RATE)
    result = case.success("job.result", {"job_id": job["job_id"]})
    case.assertNotIn("image", result)
    case.assertEqual(len(result["artifacts"]), 1, result)
    return result["artifacts"][0]


def _check_artifact(case: NativeAcceptance, artifact: dict[str, Any]) -> Path:
    expected = {
        "kind": "movie",
        "mime_type": "video/mp4",
        "width": WIDTH,
        "height": HEIGHT,
        "frame_count": len(COLORS),
        "frame_rate": FRAME_RATE,
        "source_frame_rate": FRAME_RATE,
        "pixel_format": "yuv420p",
        "container": "mp4",
        "alpha": "opaque",
        "matte": "black",
        "start_frame": START_FRAME,
        "end_frame": START_FRAME + len(COLORS) - 1,
        "step": 1,
    }
    for key, value in expected.items():
        case.assertEqual(artifact[key], value, key)
    case.assertIs(artifact["audio"], False)
    case.assertNotIn("image", artifact)
    fidelity = artifact["fidelity"]
    case.assertEqual(
        {key: fidelity[key] for key in ("format", "profile", "sample", "bit_depth", "alpha")},
        {
            "format": "mp4",
            "profile": "opaque8-mp4",
            "sample": "uint8",
            "bit_depth": 8,
            "alpha": "opaque",
        },
    )
    case.assertEqual(fidelity["frame_count"], len(COLORS))
    case.assertEqual(_fidelity_rate(fidelity), Fraction(FRAME_RATE))
    case.assertEqual(fidelity["color_space"]["range"], "limited")
    case.assertIsNone(fidelity["audio"])
    case.assertEqual(
        fidelity["conversions"],
        ["yuv420_subsampling", "lossy_video_codec", "alpha_flattened_black"],
    )
    relative = Path(artifact["workspace_relative_path"])
    case.assertFalse(relative.is_absolute())
    path = (case.workspace / relative).resolve()
    case.assertTrue(path.is_relative_to(case.workspace.resolve()), path)
    case.assertEqual(path.suffix.lower(), ".mp4")
    data = path.read_bytes()
    case.assertGreater(len(data), 0)
    case.assertEqual(artifact["size_bytes"], len(data))
    case.assertEqual(artifact["sha256"], hashlib.sha256(data).hexdigest())
    error = case.failure("artifact.read", {"artifact_id": artifact["artifact_id"]})
    case.assertEqual(error["code"], "unsupported_artifact_kind")
    return path


def _run_tool(
    case: NativeAcceptance, name: str, arguments: list[str], *, timeout: int = 60
) -> bytes:
    result = subprocess.run(
        [str(_binary(_media_directory(case), name)), *arguments],
        stdin=subprocess.DEVNULL,
        capture_output=True,
        timeout=timeout,
        check=False,
    )
    (case.directory / f"{name}.stderr.log").write_bytes(result.stderr)
    case.assertEqual(result.returncode, 0, result.stderr.decode("utf-8", errors="replace"))
    return result.stdout


def _frame_sync_args(case: NativeAcceptance) -> list[str]:
    output = _run_tool(case, "ffmpeg", ["-hide_banner", "-h", "full"], timeout=8)
    help_text = output + (case.directory / "ffmpeg.stderr.log").read_bytes()
    if b"-fps_mode" in help_text:
        return ["-fps_mode", "passthrough"]
    if b"-vsync" in help_text:
        return ["-vsync", "0"]
    raise AssertionError("Configured FFmpeg has no supported frame passthrough option")


def _probe(case: NativeAcceptance, path: Path, artifact: dict[str, Any]) -> None:
    output = _run_tool(
        case,
        "ffprobe",
        ["-v", "error", "-count_frames", "-show_streams", "-show_format", "-of", "json", str(path)],
    )
    (case.directory / "independent-ffprobe.json").write_bytes(output)
    probe = json.loads(output)
    case.assertEqual(len(probe["streams"]), 1, probe)
    stream = probe["streams"][0]
    case.assertEqual(stream["codec_type"], "video")
    case.assertTrue(stream["codec_name"])
    case.assertEqual(artifact["codec"], stream["codec_name"])
    case.assertEqual((stream["width"], stream["height"]), (WIDTH, HEIGHT))
    case.assertEqual(stream["pix_fmt"], "yuv420p")
    case.assertEqual(int(stream["nb_read_frames"]), len(COLORS))
    case.assertEqual(Fraction(stream["avg_frame_rate"]), Fraction(FRAME_RATE))
    case.assertIn("mp4", probe["format"]["format_name"].split(","))
    case.assertEqual(artifact["major_brand"], probe["format"]["tags"]["major_brand"])
    duration = float(probe["format"]["duration"])
    case.assertAlmostEqual(duration, len(COLORS) / FRAME_RATE, delta=0.001)
    case.assertEqual(artifact["duration_seconds"], duration)


def _decoded_colors(case: NativeAcceptance, path: Path) -> None:
    decoded = _run_tool(
        case,
        "ffmpeg",
        [
            "-v",
            "error",
            "-i",
            str(path),
            "-map",
            "0:v:0",
            *_frame_sync_args(case),
            "-f",
            "rawvideo",
            "-pix_fmt",
            "rgb24",
            "pipe:1",
        ],
    )
    frame_bytes = WIDTH * HEIGHT * 3
    case.assertEqual(len(decoded), len(COLORS) * frame_bytes)
    measurements = []
    for index, color in enumerate(COLORS):
        frame = decoded[index * frame_bytes : (index + 1) * frame_bytes]
        expected = tuple(round(channel * color[3] / 255) for channel in color[:3])
        maximum_error = max(abs(value - expected[offset % 3]) for offset, value in enumerate(frame))
        # Match the native MP4 regression tolerance for this writer's fixed bitrate profile.
        case.assertLessEqual(maximum_error, 12, f"Frame {START_FRAME + index}: {expected}")
        measurements.append({"frame": START_FRAME + index, "maximum_rgb_error": maximum_error})
    (case.directory / "decoded-frame-proof.json").write_text(
        json.dumps(measurements, indent=2) + "\n", encoding="utf-8"
    )


@acceptance_case
def movie_snapshot_metadata_and_pixels(case: NativeAcceptance) -> None:
    """Decode distinct translucent frames after source edits and discard.

    Args:
        case: A fresh acceptance fixture with explicit media-tool configuration.
    """
    _start_configured_worker(case, _media_directory(case))
    document, effect = _fixture(case)
    revision = case.revisions[document]
    job = case.mutate("render.submit", document, **_options())
    case.mutate(
        "fx.parameter.set_key",
        document,
        fx_id=effect,
        parameter="color",
        frame=START_FRAME,
        value=[255, 255, 255, 255],
    )
    case.mutate("scene.settings", document, frame_rate=24)
    case.mutate("scene.discard", document)
    artifact = _movie_artifact(case, job)
    (case.directory / "movie-artifact.json").write_text(
        json.dumps(artifact, indent=2) + "\n", encoding="utf-8"
    )
    case.assertEqual(artifact["document_id"], document)
    case.assertEqual(artifact["source_revision"], revision)
    case.assertEqual(artifact["job_id"], job["job_id"])
    path = _check_artifact(case, artifact)
    _probe(case, path, artifact)
    _decoded_colors(case, path)


def _reject_submit(
    case: NativeAcceptance, document: str, options: dict[str, Any], code: str
) -> None:
    before = case.success("scene.summary", {"document_id": document})
    paths = set(case.workspace.rglob("*"))
    error = case.failure("render.submit", case.write_params(document, options))
    case.assertEqual(error["code"], code)
    case.assertEqual(case.success("scene.summary", {"document_id": document}), before)
    case.assertEqual(set(case.workspace.rglob("*")), paths)


@acceptance_case
def movie_without_media_tools_is_rejected(case: NativeAcceptance) -> None:
    """Keep MP4 disabled without explicit configuration while PNG remains usable.

    Args:
        case: A fresh worker launched without media tools.
    """
    document = case.create("No media tools")
    _reject_submit(case, document, _options(), "render_unavailable")
    case.assertTrue(case.preview(document))


@acceptance_case
def movie_options_reject_unsupported_values(case: NativeAcceptance) -> None:
    """Reject unsupported movie dimensions and sampling before touching native state.

    Args:
        case: A fresh acceptance fixture with explicit media-tool configuration.
    """
    _start_configured_worker(case, _media_directory(case))
    document = case.create("Unsupported movie settings")
    for override in ({"width": 319}, {"height": 239}, {"step": 2}):
        _reject_submit(case, document, {**_options(), **override}, "unsupported_render_settings")
    for override in (
        {"profile": "webm"},
        {"format": "mp4"},
        {"quality": 50},
        {"scale": 50},
        {"audio": True},
    ):
        _reject_submit(case, document, {**_options(), **override}, case.schema_code())
    params = case.write_params(document, {"frame": 0, "profile": "opaque8-mp4"})
    case.schema_failure("render.preview", params)


def _unpublished(case: NativeAcceptance, job: dict[str, Any], expected: str) -> None:
    status = case.wait_job(job["job_id"])
    case.assertEqual(status["status"], expected, status)
    case.assertIs(status["writers_closed"], True)
    error = case.failure("job.result", {"job_id": job["job_id"]})
    case.assertEqual(error["code"], "artifacts_unavailable")


@acceptance_case
def movie_cancellation_publishes_no_artifact(case: NativeAcceptance) -> None:
    """Cancel a real movie job and require closed writers before terminal status.

    Args:
        case: A fresh acceptance fixture with explicit media-tool configuration.
    """
    _start_configured_worker(case, _media_directory(case))
    document, _effect = _fixture(case)
    before = case.success("scene.summary", {"document_id": document})
    job = case.mutate("render.submit", document, **{**_options(), "end_frame": 129})
    canceled = case.success("job.cancel", case.write_params(None, {"job_id": job["job_id"]}))
    case.assertIn(canceled["status"], {"cancellation_requested", "canceled"})
    _unpublished(case, job, "canceled")
    case.assertEqual(case.success("scene.summary", {"document_id": document}), before)
    case.assertTrue(case.preview(document))


def _private_media(case: NativeAcceptance) -> Path:
    source = _media_directory(case)
    directory = case.directory / "private-media-tools"
    directory.mkdir()
    for name in ("ffmpeg", "ffprobe"):
        shutil.copy2(_binary(source, name), _binary(directory, name))
    for library in source.glob("*.dll"):
        shutil.copy2(library, directory / library.name)
    return directory.resolve()


@acceptance_case
def movie_writer_failure_publishes_no_artifact(case: NativeAcceptance) -> None:
    """Fail a real writer after successful startup without publishing partial output.

    Args:
        case: A fresh acceptance fixture with explicit media-tool configuration.
    """
    directory = _private_media(case)
    _start_configured_worker(case, directory)
    document, _effect = _fixture(case)
    before = case.success("scene.summary", {"document_id": document})
    # The real probe rejects encoder-only arguments; startup already admitted both real tools.
    encoder = _binary(directory, "ffmpeg")
    encoder.chmod(encoder.stat().st_mode | stat.S_IWUSR)
    encoder.unlink()
    shutil.copy2(_binary(directory, "ffprobe"), encoder)
    job = case.mutate("render.submit", document, **_options())
    _unpublished(case, job, "failed")
    case.assertEqual(case.success("scene.summary", {"document_id": document}), before)
    case.assertTrue(case.preview(document))


# Rates a scene can hold that are not whole numbers: the decimal forms of the broadcast rates,
# their exact fractions (as the doubles 24000/1001 and 30000/1001), 59.94 and 12.5.
FRACTIONAL_RATES = (23.976, 29.97, 24000 / 1001, 30000 / 1001, 59.94, 12.5)
RATE_FRAMES = 12


def _rate_scene(case: NativeAcceptance, fps: float) -> str:
    document = case.mutate(
        "scene.create",
        None,
        name="Fractional rate",
        width_px=64,
        height_px=48,
        width_in=0.5,
        height_in=0.375,
        frame_rate=fps,
    )["document_id"]
    effect = case.mutate("fx.create", document, type="colorCardFx", frame_count=RATE_FRAMES)
    case.mutate("fx.terminal.set", document, fx_id=effect["fx_id"], enabled=True)
    return document


@acceptance_case
def movie_carries_fractional_frame_rates(case: NativeAcceptance) -> None:
    """Scenes at 23.976, 29.97, their exact fractions, 59.94 and 12.5 frames per second render
    movies that ffprobe decodes at the scene's rate as a fraction, with every frame, and whose
    artifact says the same fraction in its metadata and its fidelity record."""
    _start_configured_worker(case, _media_directory(case))
    for fps in FRACTIONAL_RATES:
        with case.subTest(fps=fps):
            document = _rate_scene(case, fps)
            job = case.mutate(
                "render.submit",
                document,
                profile="opaque8-mp4",
                start_frame=0,
                end_frame=RATE_FRAMES - 1,
                step=1,
                width=64,
                height=48,
            )
            status = case.wait_job(job["job_id"])
            case.assertEqual(status["status"], "completed", status)
            artifact = case.success("job.result", {"job_id": job["job_id"]})["artifacts"][0]
            path = (case.workspace / artifact["workspace_relative_path"]).resolve()
            output = _run_tool(
                case,
                "ffprobe",
                ["-v", "error", "-count_frames", "-show_streams", "-show_format", "-of", "json"]
                + [str(path)],
            )
            probe = json.loads(output)
            stream = probe["streams"][0]
            expected = Fraction(fps).limit_denominator(1001000)
            case.assertEqual(Fraction(stream["avg_frame_rate"]), expected)
            case.assertEqual(int(stream["nb_read_frames"]), RATE_FRAMES)
            case.assertAlmostEqual(
                float(probe["format"]["duration"]), RATE_FRAMES / float(expected), delta=0.002
            )
            case.assertEqual(artifact["frame_count"], RATE_FRAMES)
            rational = artifact["frame_rate_rational"]
            case.assertEqual(Fraction(rational["numerator"], rational["denominator"]), expected)
            case.assertEqual(_fidelity_rate(artifact["fidelity"]), expected)
            case.assertEqual(artifact["fidelity"]["frame_count"], RATE_FRAMES)


def _with_stored_rate(case: NativeAcceptance, fps: float, stored: str) -> str:
    """Write `stored` as the frame rate of a plain copy of a saved scene file, import that scene
    and open the import.

    A saved package cannot carry the edit: its manifest holds the scene file's digest and the
    worker admits only the packages it registered, so an edited package is never opened. A scene
    file somebody else wrote is read and imported instead, and keeps the rate it stores."""
    document = _rate_scene(case, fps)
    folder = case.workspace / f"saved-{stored}"
    saved = case.mutate("scene.save_copy", document, directory=str(folder))
    scenes = sorted(Path(saved["package_directory"]).rglob("*.tnz"))
    case.assertEqual(len(scenes), 1, scenes)
    text = scenes[0].read_text(encoding="utf-8")
    edited = re.sub(r"<fps>[^<]*</fps>", f"<fps>{stored}</fps>", text, count=1)
    case.assertNotEqual(edited, text, "the scene file has no <fps> element to edit")
    source = case.inputs / f"stored-{stored}" / "scene.tnz"
    source.parent.mkdir()
    source.write_text(edited, encoding="utf-8")
    # Imported on use: at module level it closes an import cycle through mcp_failure_cases.
    from mcp_import_job_cases import imported

    read_only = open_scene(case, case.worker, source, "standalone")["document_id"]
    record = imported(case, case.worker, read_only)
    opened = case.mutate("scene.open", None, import_job_id=record["job_id"])
    discard(case, case.worker, read_only)
    return opened["document_id"]


@acceptance_case
def movie_refuses_a_frame_rate_it_cannot_carry(case: NativeAcceptance) -> None:
    """A scene file that stores a rate below 1 or above 240 is refused for a movie in preflight
    and at submission as unsupported_render_settings (mp4_frame_rate), before any job; an image
    sequence of the same scene is not refused."""
    _start_configured_worker(case, _media_directory(case))
    for stored in ("0.5", "300"):
        with case.subTest(stored=stored):
            document = _with_stored_rate(case, 24, stored)
            params = {
                "document_id": document,
                "expected_revision": case.revisions[document],
                "kind": "sequence",
                "profile": "opaque8-mp4",
                "start_frame": 0,
                "end_frame": 3,
                "width": 64,
                "height": 48,
            }
            report = case.success("render.preflight", params)
            case.assertEqual(report["first_failure"], "dimensions")
            check = next(row for row in report["checks"] if row["id"] == "dimensions")
            case.assertEqual(check["code"], "unsupported_render_settings")
            case.assertEqual(check["details"]["reason"], "mp4_frame_rate")
            skipped = ("kind", "expected_revision")
            submit = {key: value for key, value in params.items() if key not in skipped}
            error = case.failure("render.submit", case.write_params(document, submit))
            case.assertEqual(error["code"], "unsupported_render_settings", error)
            case.assertEqual(error["details"]["reason"], "mp4_frame_rate")
            case.assertFalse((case.workspace / "renders").exists())
            png = {**params, "profile": "rgba8-png"}
            case.assertTrue(case.success("render.preflight", png)["ready"])


LONG_MOVIE_FRAMES = 240
MOVIE_FRAME_CEILING = 7200
SEQUENCE_FRAME_CEILING = 120
FRAME_SLACK_BYTES = 64 * 1024


def _long_scene(case: NativeAcceptance, width: int, height: int, frames: int) -> str:
    document = case.mutate(
        "scene.create",
        None,
        name="Long render",
        width_px=width,
        height_px=height,
        width_in=width / 128,
        height_in=height / 128,
        frame_rate=24,
    )["document_id"]
    effect = case.mutate("fx.create", document, type="colorCardFx", frame_count=frames)
    case.mutate("fx.terminal.set", document, fx_id=effect["fx_id"], enabled=True)
    return document


def _movie_reserve(width: int, height: int, frames: int, fps: float) -> int:
    """The worker's movieReserveBytes: three times the writer's bit rate a frame, the slack a
    frame and one RGBA key frame."""
    kilobits = width * height // 150 * 90 // 100
    return frames * (3 * math.ceil(kilobits * 125 / fps) + FRAME_SLACK_BYTES) + width * height * 4


@acceptance_case
def movie_longer_than_an_image_sequence_completes(case: NativeAcceptance) -> None:
    """A 240-frame 1280x720 MP4 at 24 fps, twice the image-sequence ceiling, is admitted with
    the movie reservation, its submit result keeps its schema, and it completes as one verified
    movie of every frame (W8-109, W8-111). A frame over the movie ceiling, and one over the
    image-sequence ceiling, is still refused with render_limit."""
    _start_configured_worker(case, _media_directory(case))
    document = _long_scene(case, 1280, 720, LONG_MOVIE_FRAMES)
    movie = {"profile": "opaque8-mp4", "start_frame": 0, "step": 1, "width": 1280, "height": 720}
    capabilities = case.success("render.capabilities", {})
    case.assertEqual(
        (capabilities["max_frames"], capabilities["max_movie_frames"]),
        (SEQUENCE_FRAME_CEILING, MOVIE_FRAME_CEILING),
    )
    job = case.mutate("render.submit", document, **movie, end_frame=LONG_MOVIE_FRAMES - 1)
    case.assertEqual(
        job["limits"]["storage_reserved_bytes"],
        _movie_reserve(1280, 720, LONG_MOVIE_FRAMES, 24),
    )
    status = case.wait_job(job["job_id"])
    case.assertEqual(status["status"], "completed", status)
    case.assertEqual(status["completed_frames"], LONG_MOVIE_FRAMES)
    artifacts = case.success("job.result", {"job_id": job["job_id"]})["artifacts"]
    case.assertEqual(len(artifacts), 1, artifacts)
    case.assertEqual(
        (artifacts[0]["kind"], artifacts[0]["frame_count"], artifacts[0]["frame_rate"]),
        ("movie", LONG_MOVIE_FRAMES, 24),
    )
    case.assertLessEqual(artifacts[0]["size_bytes"], job["limits"]["storage_reserved_bytes"])
    small = {"start_frame": 0, "step": 1, "width": 64, "height": 36}
    for profile, ceiling in (
        ("opaque8-mp4", MOVIE_FRAME_CEILING),
        ("rgba8-png", SEQUENCE_FRAME_CEILING),
    ):
        with case.subTest(profile=profile):
            params = {**small, "profile": profile, "end_frame": ceiling}
            error = case.failure("render.submit", case.write_params(document, params))
            case.assertEqual(error["code"], "render_limit", error)
            case.assertEqual(
                (error["details"]["frame_count"], error["details"]["max_frames"]),
                (ceiling + 1, ceiling),
            )


@acceptance_case
def render_job_reserving_two_gib_keeps_its_schema(case: NativeAcceptance) -> None:
    """A 120-frame 2048x2048 PNG sequence reserves almost the whole 2 GiB job budget; its
    render.submit, job.status and job.cancel results keep their output schemas (W8-111)."""
    document = _long_scene(case, 2048, 2048, SEQUENCE_FRAME_CEILING)
    job = case.mutate(
        "render.submit",
        document,
        profile="rgba8-png",
        start_frame=0,
        end_frame=SEQUENCE_FRAME_CEILING - 1,
        step=1,
        width=2048,
        height=2048,
    )
    reserved = SEQUENCE_FRAME_CEILING * (2048 * 2048 * 4 + FRAME_SLACK_BYTES)
    case.assertEqual(job["limits"]["storage_reserved_bytes"], reserved)
    status = case.success("job.status", {"job_id": job["job_id"]})
    case.assertEqual(status["limits"]["storage_reserved_bytes"], reserved)
    case.success("job.cancel", case.write_params(None, {"job_id": job["job_id"]}))
    ended = case.wait_job(job["job_id"])
    case.assertIn(ended["status"], {"canceled", "completed"}, ended)
    case.assertEqual(ended["limits"]["storage_reserved_bytes"], reserved)


@acceptance_case
def read_only_movie_is_refused_as_png_only_before_the_writer(case: NativeAcceptance) -> None:
    """A read-only document asked for an MP4, on a worker with media tools, is refused by
    render_admission as read_only_png_only; the writer, media-tool and encoder checks are not
    applicable to it, so a missing movie writer can never be the reason given."""
    _start_configured_worker(case, _media_directory(case))
    document = _rate_scene(case, 24)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "saved"))
    scenes = sorted(Path(saved["package_directory"]).rglob("*.tnz"))
    case.assertEqual(len(scenes), 1, scenes)
    source = case.inputs / "read-only-movie" / "scene.tnz"
    source.parent.mkdir()
    shutil.copy2(scenes[0], source)
    read_only = open_scene(case, case.worker, source, "standalone")["document_id"]
    request = {
        "document_id": read_only,
        "expected_revision": "0",
        "profile": "opaque8-mp4",
        "start_frame": 0,
        "end_frame": RATE_FRAMES - 1,
        "step": 1,
        "width": 64,
        "height": 48,
    }
    error = case.failure("render.submit", case.write_params(None, request))
    case.assertEqual(
        (error["code"], error["details"]["reason"]), ("render_unavailable", "read_only_png_only")
    )
    report = case.success("render.preflight", {**request, "kind": "sequence"})
    statuses = {
        row["id"]: (row["status"], row["details"].get("reason")) for row in report["checks"]
    }
    for skipped in ("writer", "media_tools", "encoder"):
        case.assertEqual(statuses[skipped], ("not_applicable", "read_only_png_only"), statuses)
    case.assertEqual(statuses["render_admission"][0], "fail", statuses)
    discard(case, case.worker, read_only)
