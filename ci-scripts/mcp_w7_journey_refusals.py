"""Step 10 of the W7 production journey: the named refusals, each leaving the revision unchanged.

`audio_busy` (a second analysis while one runs), `recognizer_unavailable` (a worker with no
Rhubarb), `decoder_unavailable` (a quarantined FFmpeg tree), `revision_conflict` scope `plan` (a
stale move digest), `losses_not_accepted` (a Lottie export), `in_use` (a level a column shows),
`source_changed` (make-local of a linked level whose source changed) and
`collection_policy_required` (removing a collection member). They run on the document the new
worker opened from the collected package, or on a private worker or scratch document where the
refusal needs another launch. Each refusal is its own step: one that fails does not hide the rest.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
from pathlib import Path
from typing import TYPE_CHECKING

from mcp_audio_decode_cases import FIXTURES, _make
from mcp_export_cases import _losses, _plan, _request
from mcp_lipsync_cases import _analyze_params, _refused, _voice_scene
from mcp_relink_cases import _linked
from mcp_storyboard_move_cases import _move as _move_request
from mcp_storyboard_move_cases import _plan as _move_plan
from mcp_w7_journey_base import Launch, tool_directory
from mcp_w7_journey_collect import names
from mcp_w7_journey_movie import LOTTIE_RANGE
from mcp_w7_journey_storyboard import MOVE_ARGS, POLICY

if TYPE_CHECKING:
    from collections.abc import Callable

    from mcp_w7_journey_base import Journey, JourneyCase

QUARANTINE = "0081;00000000;Safari;"
GROUP_WRITABLE = 0o775


def busy(case: JourneyCase, document: str) -> list[str]:
    """A second analysis while one runs is `audio_busy` naming the active job."""
    if not case.contained():
        return [
            "audio_busy needs a job that runs, and a raw worker cannot contain a helper: sdk mode"
        ]
    voice = names(case, document)["levels"]["Voice"]
    first = case.success(
        "lipsync.analyze", case.write_params(document, _analyze_params(voice, "fake:hang"))
    )
    error = case.failure(
        "lipsync.analyze", case.write_params(document, _analyze_params(voice, "hello"))
    )
    case.assertEqual(error["code"], "audio_busy", error)
    case.assertEqual(error["details"]["active_job_id"], first["job_id"])
    case.success("job.cancel", case.write_params(None, {"job_id": first["job_id"]}))
    case.wait_job(first["job_id"])
    return ["a second lipsync.analyze while one runs is audio_busy naming the active job"]


def no_recognizer(case: JourneyCase) -> list[str]:
    """A worker launched without Rhubarb answers `recognizer_unavailable` (not_configured)."""
    launch = Launch(media_tools=case.launch.media_tools, outputs=case.launch.outputs)
    with case.private(launch):
        document, level = _voice_scene(case)
        reason = _refused(case, document, level)
        case.assertEqual(reason, "not_configured")
    return ["a worker without --lipsync-tools answers recognizer_unavailable (not_configured)"]


def quarantined_tools(case: JourneyCase) -> Path:
    """A copy of the media tools that no worker may start: quarantined (macOS) or group-writable."""
    marked = case.directory / "tools-quarantined"
    marked.mkdir()
    for tool in ("ffmpeg", "ffprobe"):
        shutil.copy2(
            tool_directory(case.launch.media_tools, tool),
            marked / (tool + (".exe" if os.name == "nt" else "")),
        )
    program = tool_directory(marked, "ffmpeg")
    if sys.platform == "darwin":
        program.chmod(0o700)
        subprocess.run(
            ["xattr", "-w", "com.apple.quarantine", QUARANTINE, str(program)], check=True
        )
        # The worker refuses a tool that is not executable when it starts (--media-tools), so
        # the fixture stays executable: a missed quarantine check would decode, not refuse.
    else:
        program.chmod(GROUP_WRITABLE)
    return marked


def no_decoder(case: JourneyCase) -> list[str]:
    """A quarantined FFmpeg tree answers `decoder_unavailable` and is never started."""
    source = _make(case, "refused.mp3", FIXTURES[0][1])
    case.assertIsNotNone(source)
    marked = quarantined_tools(case)
    launch = Launch(media_tools=marked, outputs=case.launch.outputs, pin=False)
    with case.private(launch):
        error = case.failure("audio.decode", case.write_params(None, {"path": str(source)}))
        case.assertEqual(error["code"], "decoder_unavailable", error)
        case.assertIn(error["details"]["reason"], {"quarantined", "tool_permissions"})
    return [f"a quarantined media tool is decoder_unavailable ({error['details']['reason']})"]


def stale_digest(case: JourneyCase, document: str, first_plan: str) -> list[str]:
    """A move digest from an earlier plan is `revision_conflict` with scope `plan`."""
    bake = _move_request(*MOVE_ARGS, timing="bake", clips="split_at_cuts", annotation_policy=POLICY)
    current = _move_plan(case, document, bake, limit=512)
    case.assertNotEqual(current["plan_digest"], first_plan)
    stale = case.write_params(document, dict(bake, plan_digest=first_plan))
    error = case.handler_failure("storyboard.move_range", stale, "revision_conflict")
    case.assertEqual(error["details"]["scope"], "plan")
    case.assertEqual(error["details"]["plan_digest"], current["plan_digest"])
    return ["storyboard.move_range with a stale plan digest is revision_conflict, scope plan"]


def losses(case: JourneyCase, document: str) -> list[str]:
    """A Lottie export that accepts no loss is `losses_not_accepted` naming the missing codes."""
    plan = _plan(case, document, **LOTTIE_RANGE)
    missing = sorted(_losses(plan["losses"]))
    params = {**_request(case, document, **LOTTIE_RANGE), "plan_digest": plan["plan_digest"]}
    error = case.refuse(
        "export.submit", document, "losses_not_accepted", **params, accept_losses=[]
    )
    case.assertEqual(sorted(error["details"]["missing"]), missing)
    return ["export.submit without accepting its losses is losses_not_accepted"]


def in_use(case: JourneyCase, document: str) -> list[str]:
    """A level a column shows is not removed under `exposure_policy` refuse: `in_use`."""
    level = names(case, document)["levels"]["Art"]
    case.refuse("level.remove", document, "in_use", level_id=level, exposure_policy="refuse")
    return ["level.remove of an exposed level is in_use"]


def collection_member(case: JourneyCase, document: str) -> list[str]:
    """A member of a collection is removed only with a stated `collection_policy`."""
    level = names(case, document)["levels"]["Prop"]
    error = case.refuse(
        "level.remove", document, "invalid_params", level_id=level, exposure_policy="refuse"
    )
    case.assertEqual(error["details"]["reason"], "collection_policy_required")
    return ["level.remove of a collection member is refused collection_policy_required"]


def changed_source(case: JourneyCase) -> list[str]:
    """Make-local of a linked level whose source file changed is `source_changed`."""
    document = case.create("Stale")
    level, folder, _digests = _linked(case, document, "Stale", "link-stale")
    target = folder / "shot.0002.png"
    original, modified = target.read_bytes(), target.stat().st_mtime
    target.write_bytes(original[:-5] + bytes([original[-5] ^ 1]) + original[-4:])
    os.utime(target, (modified, modified))
    error = case.refuse("cast.level.make_local", document, "source_changed", level_id=level)
    listed = {item["name"]: item["reason"] for item in error["details"]["sources"]}
    case.assertIn(listed.get("shot.0002.png"), {"sha256", "size_or_modified"})
    return ["cast.level.make_local of a linked level whose source changed is source_changed"]


def run(journey: Journey, case: JourneyCase, document: str, first_plan: str) -> None:
    """Step 10: every refusal as a step of its own."""
    checks: dict[str, Callable[[], list[str]]] = {
        "audio_busy": lambda: busy(case, document),
        "recognizer_unavailable": lambda: no_recognizer(case),
        "decoder_unavailable": lambda: no_decoder(case),
        "revision_conflict (stale move digest)": lambda: stale_digest(case, document, first_plan),
        "losses_not_accepted": lambda: losses(case, document),
        "in_use": lambda: in_use(case, document),
        "source_changed": lambda: changed_source(case),
        "collection_policy_required": lambda: collection_member(case, document),
    }
    if os.name == "nt":
        # Windows has no quarantine mark and no group-write bit, so no tool tree can be made
        # that the worker refuses for permissions.
        del checks["decoder_unavailable"]
    for name, check in checks.items():
        journey.independent(f"refusal {name}", check, "named refusals leave the revision as it was")
