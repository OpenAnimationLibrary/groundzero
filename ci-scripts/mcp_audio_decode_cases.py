"""Exercise compressed audio import: audio.decode jobs, audio.import of their result, refusals.

The success cases run the pinned FFmpeg of `--media-tools` through a worker whose helpers are
contained. On macOS and Linux a worker started directly is not contained, so these cases pass in
SDK mode only, where the adapter's supervisor contains the worker; a platform that offers no OS
sandbox (Linux) skips them with the reason the worker reports. The refusal cases that need no
program run in both modes.
"""

from __future__ import annotations

import hashlib
import os
import random
import shutil
import subprocess
import sys
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

# extension, encoder arguments, container, codec, lossy
FIXTURES = (
    ("mp3", ("-c:a", "libmp3lame"), "mp3", "mp3", True),
    ("ogg", ("-c:a", "libvorbis"), "ogg", "vorbis", True),
    ("opus", ("-c:a", "libopus"), "ogg", "opus", True),
    ("flac", ("-c:a", "flac"), "flac", "flac", False),
    ("m4a", ("-c:a", "aac"), "m4a", "aac", True),
    ("alac.m4a", ("-c:a", "alac"), "m4a", "alac", False),
    ("aac", ("-c:a", "aac", "-f", "adts"), "aac", "aac", True),
)
EDITOR_ARGUMENTS = ("-f", "s16le", "-ac", "2", "-ar", "44100", "-")
WAV_HEADER_BYTES = 44


def _tool(case: NativeAcceptance, name: str) -> Path:
    directory = case.media_tools
    if directory is None:
        case.fail("Compressed audio qualification requires --media-tools with real FFmpeg")
    return directory / (name + (".exe" if os.name == "nt" else ""))


def _run(case: NativeAcceptance, arguments: list[str]) -> bytes:
    done = subprocess.run(arguments, capture_output=True, timeout=120, check=False)
    case.assertEqual(done.returncode, 0, done.stderr.decode("utf-8", errors="replace"))
    return done.stdout


def _make(
    case: NativeAcceptance,
    name: str,
    encoder: tuple[str, ...],
    rate: int = 44100,
    channels: int = 2,
) -> Path | None:
    """Encode one second of a tone with the pinned FFmpeg; None when it has no such encoder."""
    path = case.inputs / name
    source = f"sine=frequency=440:duration=1:sample_rate={rate}"
    arguments = [str(_tool(case, "ffmpeg")), "-hide_banner", "-loglevel", "error", "-f", "lavfi"]
    arguments += ["-i", source, "-ac", str(channels), *encoder, str(path)]
    done = subprocess.run(arguments, capture_output=True, timeout=120, check=False)
    return path if done.returncode == 0 and path.exists() else None


def _contained_worker(case: NativeAcceptance, **options: Any) -> None:
    """Replace the case's worker with one that has the media tools; skip when uncontained."""
    case.workspace = case.directory / f"decode-workspace-{len(list(case.directory.iterdir()))}"
    case.workspace.mkdir()
    media = options.pop("media_tools", case.media_tools)
    log = case.workspace.with_suffix(".stderr.log")
    worker = Worker(case.executable, case.workspace, case.inputs, log, media_tools=media, **options)
    case.worker = worker
    case.addCleanup(worker.close)


def _require_contained(case: NativeAcceptance) -> None:
    report = case.success("runtime.inspect", {})["sandbox"]
    if not report["helpers_contained"]:
        case.skipTest(
            "this worker does not contain its helpers (direct worker on macOS and Linux, or no "
            f"OS sandbox on this platform: mode {report['mode']}); run in SDK mode"
        )


def _decode(case: NativeAcceptance, path: Path, **params: Any) -> dict[str, Any]:
    started = case.success("audio.decode", case.write_params(None, {"path": str(path), **params}))
    case.assertEqual(started["kind"], "audio_decode")
    case.assertEqual(started["lane"], "audio")
    case.assertEqual(started["executor"], "configured_program")
    case.assertIsNone(started["document_id"])
    return case.wait_job(started["job_id"])


def _editor_pcm(case: NativeAcceptance, path: Path) -> bytes:
    """What the editor's own decode (TSoundTrackReaderFFmpeg) yields from the same FFmpeg."""
    return _run(case, [str(_tool(case, "ffmpeg")), "-y", "-i", str(path), *EDITOR_ARGUMENTS])


def _decoded_pcm(case: NativeAcceptance, record: dict[str, Any]) -> bytes:
    wav = case.workspace / record["outputs"]["directory"] / "decoded.wav"
    return wav.read_bytes()[WAV_HEADER_BYTES:]


@acceptance_case
def decoded_pcm_equals_native_reader(case: NativeAcceptance) -> None:
    """Each admitted container decodes to the editor's PCM, byte for byte, and imports as such.

    The decoded WAV of the worker's job equals the pinned FFmpeg run with the editor's command
    (`-f s16le -ac 2 -ar 44100`), `audio.import decoded_job_id` stores that PCM with its origin,
    and a 48 kHz mono file and a six channel file report resampled and downmixed.
    """
    _contained_worker(case)
    _require_contained(case)
    document = case.create()
    for extension, encoder, container, codec, lossy in FIXTURES:
        with case.subTest(extension=extension):
            path = _make(case, f"tone.{extension}", encoder)
            if path is None:
                case.skipTest(f"the pinned FFmpeg cannot encode {codec}")
            record = _decode(case, path)
            case.assertEqual(record["status"], "completed", record)
            result = case.success("job.result", {"job_id": record["job_id"]})
            editor = _editor_pcm(case, path)
            case.assertEqual(_decoded_pcm(case, record), editor)
            digest = hashlib.sha256(editor).hexdigest()
            case.assertEqual(result["decoded"]["pcm_sha256"], digest)
            case.assertEqual(result["source"]["container"], container)
            case.assertEqual(result["source"]["codec"], codec)
            case.assertIs(result["lossy_source"], lossy)
            case.assertEqual(result["label"], "externally_generated")
            imported = case.mutate(
                "audio.import", document, decoded_job_id=record["job_id"], name=f"Tone {extension}"
            )["source"]
            case.assertEqual(imported["pcm_sha256"], digest)
            case.assertEqual(imported["decoded_by"], "ffmpeg")
            case.assertEqual(imported["label"], "externally_generated")
            case.assertIs(imported["lossy_source"], lossy)
            origin = imported["origin"]
            case.assertEqual(origin["kind"], "decoded")
            case.assertEqual(origin["codec"], codec)
            case.assertEqual(origin["source_sha256"], result["source"]["sha256"])
            case.assertEqual(origin["decoder_sha256"], result["decoder"]["ffmpeg_sha256"])
    resampled = _make(case, "mono48.flac", ("-c:a", "flac"), rate=48000, channels=1)
    surround = _make(case, "surround.flac", ("-c:a", "flac"), channels=6)
    for path, field in ((resampled, "resampled"), (surround, "downmixed")):
        if path is not None:
            result = case.success("job.result", {"job_id": _decode(case, path)["job_id"]})
            case.assertIs(result[field], True)


@acceptance_case
def decode_import_takes_only_a_completed_job(case: NativeAcceptance) -> None:
    """`audio.import` refuses an unknown or unfinished job, both arguments and neither."""
    document = case.create()
    unknown = case.failure(
        "audio.import",
        case.write_params(document, {"decoded_job_id": "job_unknown", "name": "Nothing"}),
    )
    case.assertEqual(unknown["code"], "unknown_job")
    for params in ({}, {"path": "x.wav", "decoded_job_id": "job_x"}):
        error = case.failure("audio.import", case.write_params(document, {"name": "A", **params}))
        case.assertEqual(error["code"], "invalid_params")


@acceptance_case
def decode_import_refuses_a_changed_file(case: NativeAcceptance) -> None:
    """A decoded WAV that changes after its job verified it is not imported."""
    _contained_worker(case)
    _require_contained(case)
    path = _make(case, "tone.flac", ("-c:a", "flac"))
    if path is None:
        case.skipTest("the pinned FFmpeg cannot encode flac")
    record = _decode(case, path)
    case.assertEqual(record["status"], "completed", record)
    wav = case.workspace / record["outputs"]["directory"] / "decoded.wav"
    data = bytearray(wav.read_bytes())
    data[WAV_HEADER_BYTES + 100] ^= 0x55
    wav.write_bytes(bytes(data))
    document = case.create()
    changed = {"decoded_job_id": record["job_id"], "name": "Changed"}
    error = case.failure("audio.import", case.write_params(document, changed))
    case.assertEqual(error["code"], "invalid_asset", error)


@acceptance_case
def decode_refusals(case: NativeAcceptance) -> None:
    """Every refusal of a decode that needs no program, then each R-PROG reason with tools.

    A compressed file given to `audio.import` points at `audio.decode`; a path outside the input
    roots, a link, a missing file, a WAV, a file over 160 MiB and a worker without tools are
    refused with their codes; a tool tree that is quarantined (macOS), writable by its group,
    changed after its pin or different from its expected digest names that reason.
    """
    garbage = case.inputs / "garbage.mp3"
    garbage.write_bytes(b"not audio at all")
    # An installed adapter configures its bundled media tools: only a worker without them
    # shows the unconfigured refusal (the raw worker runs this case without them).
    if case.success("automation.capabilities", {})["authority"]["media_tools"] is None:
        unconfigured = case.failure("audio.decode", case.write_params(None, {"path": str(garbage)}))
        case.assertEqual(unconfigured["code"], "decoder_unavailable")
        case.assertIn(
            unconfigured["details"]["reason"], {"not_configured", "unsupported_containment"}
        )
    wav = case.inputs / "tone.wav"
    wav.write_bytes(b"RIFF")
    unsupported = case.failure("audio.decode", case.write_params(None, {"path": str(wav)}))
    case.assertEqual(unsupported["code"], "unsupported_format")
    case.assertEqual(unsupported["details"]["next"], "audio.import")
    case.assertEqual(
        case.failure("audio.decode", case.write_params(None, {"path": str(case.inputs / "x.mp4")}))[
            "code"
        ],
        "unsupported_format",
    )
    missing = case.failure(
        "audio.decode", case.write_params(None, {"path": str(case.inputs / "absent.mp3")})
    )
    case.assertIn(missing["code"], {"invalid_asset", "decoder_unavailable"})
    outside = case.directory / "outside.mp3"
    outside.write_bytes(b"ID3")
    for name, path in (("outside", outside), ("link", _link(case, outside))):
        error = case.failure("audio.decode", case.write_params(None, {"path": str(path)}))
        case.assertIn(error["code"], {"path_denied", "invalid_path"}, name)
    huge = case.inputs / "huge.mp3"
    with huge.open("wb") as handle:
        handle.truncate(160 * 1024 * 1024 + 1)
    case.assertEqual(
        case.failure("audio.decode", case.write_params(None, {"path": str(huge)}))["code"],
        "resource_limit",
    )
    document = case.create()
    hint = case.failure(
        "audio.import", case.write_params(document, {"path": str(garbage), "name": "Compressed"})
    )
    case.assertEqual(hint["code"], "unsupported_format")
    case.assertEqual(hint["details"].get("next"), "audio.decode")
    _tool_tree_reasons(case, garbage)


def _link(case: NativeAcceptance, target: Path) -> Path:
    link = case.inputs / "linked.mp3"
    link.symlink_to(target)
    return link


def _copy_tools(case: NativeAcceptance, name: str) -> Path:
    directory = case.directory / name
    directory.mkdir()
    for tool in ("ffmpeg", "ffprobe"):
        shutil.copy2(_tool(case, tool), directory / _tool(case, tool).name)
    return directory


def _reason(case: NativeAcceptance, path: Path) -> str:
    error = case.failure("audio.decode", case.write_params(None, {"path": str(path)}))
    case.assertEqual(error["code"], "decoder_unavailable", error)
    return str(error["details"]["reason"])


def _tool_tree_reasons(case: NativeAcceptance, path: Path) -> None:
    """The R-PROG reasons of a tool tree; they need the real binaries, not a contained worker."""
    if case.media_tools is None:
        return
    if os.name != "nt":
        # Windows has no group-write bit, so no tool tree can break this rule there.
        shared = _copy_tools(case, "tools-shared")
        (shared / _tool(case, "ffmpeg").name).chmod(0o775)
        _contained_worker(case, media_tools=shared)
        case.assertEqual(_reason(case, path), "tool_permissions")
    wrong = _copy_tools(case, "tools-digest")
    _contained_worker(
        case,
        media_tools=wrong,
        test_arguments=("--media-tools-sha256", f"ffmpeg={'0' * 64},ffprobe={'0' * 64}"),
    )
    case.assertEqual(_reason(case, path), "hash_mismatch")
    changed = _copy_tools(case, "tools-changed")
    _contained_worker(case, media_tools=changed)
    case.success("runtime.inspect", {"probes": ["media"]})
    (changed / _tool(case, "ffmpeg").name).chmod(0o755)
    with (changed / _tool(case, "ffmpeg").name).open("ab") as handle:
        handle.write(b"\0")
    # A modified signed binary may fail its signature before its pin is compared.
    case.assertIn(_reason(case, path), {"changed", "invalid_signature"})
    if sys.platform == "darwin":
        _quarantined(case, path)


def _quarantined(case: NativeAcceptance, path: Path) -> None:
    """A quarantined program is refused by name and never started (probe P-AU-5, AM-W7A-22)."""
    marked = _copy_tools(case, "tools-quarantined")
    program = marked / _tool(case, "ffmpeg").name
    program.chmod(0o700)
    subprocess.run(
        ["xattr", "-w", "com.apple.quarantine", "0081;00000000;Safari;", str(program)], check=True
    )
    # The worker refuses a tool that is not executable when it starts (--media-tools), so the
    # fixture stays executable: a missed quarantine check would decode instead of refusing.
    _contained_worker(case, media_tools=marked)
    case.assertIn(_reason(case, path), {"quarantined", "tool_permissions"})


def _corrupt(path: Path, seed: int) -> Path:
    data = bytearray(path.read_bytes())
    generator = random.Random(seed)
    for _ in range(max(8, len(data) // 200)):
        data[generator.randrange(len(data))] = generator.randrange(256)
    broken = path.with_name(f"fuzz{seed}-{path.name}")
    broken.write_bytes(bytes(data))
    return broken


@acceptance_case
def decode_failures_are_typed(case: NativeAcceptance) -> None:
    """Bad inputs end as typed job failures, never a crash of the worker (probe P-AU-4).

    A file that does not begin as its extension says, a codec outside the container's list, and
    seeded corruptions of every fixture end terminal: completed with fewer samples, or failed as
    `decoder_failed` with a cause.
    """
    _contained_worker(case)
    _require_contained(case)
    fake = case.inputs / "fake.mp3"
    fake.write_bytes(b"RIFF" + bytes(64))
    record = _decode(case, fake)
    case.assertEqual(record["status"], "failed", record)
    case.assertEqual(record["failure"]["code"], "decoder_failed")
    case.assertEqual(record["failure"]["cause"], "rejected")
    case.assertIsNone(record["outputs"]["directory"])
    case.assertFalse((case.workspace / "audio-jobs" / record["job_id"]).exists())
    wrapped = _make(case, "mp3inside.m4a", ("-c:a", "libmp3lame", "-f", "mp4"))
    if wrapped is not None:
        outside = _decode(case, wrapped)
        case.assertEqual(outside["status"], "failed", outside)
        case.assertEqual(outside["failure"]["cause"], "rejected")
    for extension, encoder, _container, _codec, _lossy in FIXTURES:
        path = _make(case, f"seed.{extension}", encoder)
        if path is None:
            continue
        for seed in range(3):
            ended = _decode(case, _corrupt(path, seed))
            case.assertIn(ended["status"], {"completed", "failed"}, ended)
            if ended["status"] == "failed":
                case.assertEqual(ended["failure"]["code"], "decoder_failed", ended)
            case.assertTrue(case.success("runtime.inspect", {}), "the worker stopped answering")


@acceptance_case
def decode_cancel_and_busy_lane(case: NativeAcceptance) -> None:
    """A second decode meets `audio_busy`; a cancel ends the job with its directory removed.

    The decode of a long file may finish before the second call or the cancel arrives; the case
    accepts that ending and checks the records agree with what happened.
    """
    _contained_worker(case)
    _require_contained(case)
    path = case.inputs / "long.flac"
    done = subprocess.run(
        [str(_tool(case, "ffmpeg")), "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i"]
        + ["sine=frequency=330:duration=590:sample_rate=44100", "-ac", "2", str(path)],
        capture_output=True,
        timeout=300,
        check=False,
    )
    if done.returncode != 0:
        case.skipTest("the pinned FFmpeg cannot encode the long fixture")
    started = case.success("audio.decode", case.write_params(None, {"path": str(path)}))
    job = started["job_id"]
    second = case.worker.call("audio.decode", case.write_params(None, {"path": str(path)}))
    if "error" in second:
        case.assertEqual(second["error"]["code"], "audio_busy")
        case.assertEqual(second["error"]["details"]["active_job_id"], job)
    canceled = case.success("job.cancel", case.write_params(None, {"job_id": job}))
    ended = case.wait_job(job)
    case.assertIn(ended["status"], {"canceled", "completed"}, canceled)
    directory = case.workspace / "audio-jobs" / job
    case.assertEqual(directory.exists(), ended["status"] == "completed")
    case.assertIs(ended["cancellation"]["effective"], ended["status"] == "canceled")
