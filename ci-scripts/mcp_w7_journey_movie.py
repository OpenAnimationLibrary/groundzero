"""Steps 6 and 7 of the W7 production journey: a movie with sound, and Lottie.

Step 6 renders frames 3 to 14 with `render.submit` profile `opaque8-mp4` and `audio: scene_mix`.
Four statements must agree: the worker's `audio.mixdown` of the range, the independent model
(`mcp_audio_model`), the `audio.wav` the render wrote, and the soundtrack the renderer handed to
the encoder (`encoder_input_pcm_sha256`). The movie's own audio stream is decoded by the
configured FFmpeg, run from here, and every click of the model is found within 2 ms. The delivery
publishes `movie.mp4` with `audio.wav`. Step 7 plans a Lottie export, is refused until its losses
are accepted, runs the job and publishes it through delivery (D-RX7-7: Lottie only).
"""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_audio_cases import _mixdown
from mcp_audio_model import Mix, offline_mix
from mcp_delivery_verify import verify
from mcp_export_cases import _finished, _losses, _plan, _publish, _request, _submit
from mcp_movie_audio_cases import END, START, _artifacts, _check_movie, _effective, _options
from mcp_movie_cases import _binary
from mcp_w7_journey_dialogue import FPS, Dialogue, model_from_worker

if TYPE_CHECKING:
    from mcp_w7_journey_base import JourneyCase

DELIVERIES = "deliveries"
EXPORTS = "exports"
LOTTIE_RANGE = {"start_frame": 0, "end_frame": 11}


def check_audio_file(
    case: JourneyCase, artifact: dict[str, Any], mix: Mix, mixdown: dict[str, Any]
) -> None:
    """audio.wav is the model's mix of the range byte for byte and the mixdown's columns."""
    data = (case.workspace / artifact["workspace_relative_path"]).read_bytes()
    case.assertEqual(data, mix.wav())
    case.assertEqual(artifact["pcm_sha256"], mix.sha256())
    case.assertEqual(artifact["sha256"], hashlib.sha256(data).hexdigest())
    case.assertEqual((artifact["start_frame"], artifact["end_frame"]), (START, END))
    case.assertEqual(artifact["sample_count"], len(mix.frames))
    case.assertEqual(artifact["included_columns"], mixdown["included_columns"])
    case.assertEqual(artifact["excluded_columns"], mixdown["excluded_columns"])


def movie(case: JourneyCase, dialogue: Dialogue) -> tuple[str, Mix, list[str]]:
    """Render the movie with the scene's mix; check the four statements and the decoded clicks."""
    document = dialogue.document
    mixdown = _mixdown(case, document, START, END)
    mix = offline_mix(model_from_worker(case, dialogue), START, END, FPS)
    case.assertEqual(mixdown["pcm_sha256"], mix.sha256())
    job = case.mutate("render.submit", document, **_options("scene_mix"))
    _effective(case, job, True)
    film, audio = _artifacts(case, job["job_id"], 2)
    case.assertEqual((film["kind"], audio["kind"]), ("movie", "audio"))
    case.assertEqual(audio["pcm_sha256"], mixdown["pcm_sha256"])
    check_audio_file(case, audio, mix, mixdown)
    _check_movie(case, film, mix, mixdown["pcm_sha256"], FPS, "journey")
    return (
        job["job_id"],
        mix,
        [
            "the movie's audio stream, decoded by the pinned FFmpeg, has every click of the "
            "audio.mixdown within the P-AU-7 tolerances; its encoder_input_pcm_sha256 and "
            "audio.wav equal the mixdown's digest and the model's mix"
        ],
    )


def delivery(case: JourneyCase, root: Path, job: str, mix: Mix) -> list[str]:
    """`delivery.publish` writes `movie.mp4` and `audio.wav`; the delivery verifies."""
    items = [{"job_id": job, "folder": "movie"}]
    request = {"destination": {"root": DELIVERIES, "path": "shots/take1"}, "items": items}
    (root / "shots").mkdir(exist_ok=True)
    planned = case.success("delivery.preflight", request)
    case.assertEqual((planned["ready"], planned["first_failure"]), (True, None), planned)
    rows = {row["path"]: row for row in planned["files"]}
    case.assertEqual(rows["movie/audio.wav"]["role"], "audio")
    published = case.success("delivery.publish", case.write_params(None, request))
    directory = root / "shots" / "take1"
    verified = verify(
        directory, published["manifest_sha256"], _binary(case.launch.media_tools, "ffprobe")
    )
    case.assertEqual(verified["files"], planned["files_total"])
    case.assertEqual((directory / "movie" / "audio.wav").read_bytes(), mix.wav())
    manifest = json.loads((directory / "delivery.json").read_text(encoding="utf-8"))
    folder = manifest["folders"][0]
    case.assertEqual(folder["audio"]["pcm_sha256"], mix.sha256())
    return ["delivery.publish with audio.wav verifies against the manifest and equals the mix"]


def lottie(case: JourneyCase, root: Path, dialogue: Dialogue) -> list[str]:
    """Plan a Lottie export, accept its losses, run it and publish it through delivery."""
    document = dialogue.document
    plan = _plan(case, document, **LOTTIE_RANGE)
    case.assertTrue(plan["ready"], plan)
    losses = _losses(plan["losses"])
    case.assertIn("sound", losses)
    refused = case.failure(
        "export.submit",
        case.write_params(
            document,
            {**_request(case, document, **LOTTIE_RANGE), "plan_digest": plan["plan_digest"]}
            | {"accept_losses": []},
        ),
    )
    case.assertEqual(refused["code"], "losses_not_accepted", refused)
    case.assertEqual(sorted(refused["details"]["missing"]), sorted(losses))
    started = _submit(case, document, plan, tuple(sorted(losses)), **LOTTIE_RANGE)
    record = _finished(case, started)
    case.assertEqual(record["status"], "completed", record)
    case.assertEqual(
        case.success("job.result", {"job_id": started["job_id"]})["losses"], plan["losses"]
    )
    published = _publish(case, root, started["job_id"], "journey")
    case.assertTrue(published["published"])
    animation = json.loads((root / "journey" / "lottie" / "animation.json").read_text("utf-8"))
    case.assertTrue(animation["layers"])
    return [
        "export.preflight names the losses; export.submit is refused until they are accepted "
        "(losses_not_accepted); the Lottie job publishes through delivery.publish"
    ]
