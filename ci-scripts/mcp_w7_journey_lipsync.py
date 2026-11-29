"""Step 3 of the W7 production journey: lip-sync by an analysis and by a timing file.

`lipsync.analyze` runs Rhubarb (the test-built fake one, or a real one when `GZ_RHUBARB_DIR` is
set) on the dialogue as a job; `lipsync.apply` writes its cues to a mouth level. An L1 timing file
(`lipsync.import`) is applied to a second mouth, and its cells equal the exact-rational model. An
analysis of the mix goes `stale_analysis` once the linked audio changes. A raw worker cannot
contain a helper (R-PROG-6), so there `lipsync.analyze` ends in its named refusal and only the
timing file runs; the SDK client's worker runs everything.
"""

from __future__ import annotations

from fractions import Fraction
from typing import TYPE_CHECKING, Any

from mcp_lipsync_cases import (
    DAT_CUES,
    DAT_MAPPING,
    Cue,
    Timing,
    _analyze_params,
    _apply_params,
    _check_apply,
    _drawing,
    _voice_scene,
    dat_file,
    oracle_runs,
    oracle_spans,
)
from mcp_lipsync_cases import _import as import_timing
from mcp_w7_journey_base import Launch
from mcp_w7_journey_dialogue import FPS, Dialogue

if TYPE_CHECKING:
    from pathlib import Path

    from mcp_w7_journey_base import JourneyCase

TIMING_START = 2
ANALYSIS_START = 12
SHAPES = dict(zip("ABCDEF", range(1, 7), strict=True))
MIX_LINK = {"kind": "mix", "start_frame": 12, "end_frame": 23}


def mouth(case: JourneyCase, document: str, name: str, drawings: int) -> tuple[str, str]:
    """A vector level of empty drawings and a column for it, as lip-sync needs."""
    level = case.mutate("level.create", document, name=name, format="vector")["level_id"]
    for number in range(1, drawings + 1):
        case.mutate(
            "drawing.create",
            document,
            level_id=level,
            drawing_id=_drawing(number),
            format="vector",
        )
    column = case.mutate("column.create", document, name=f"{name} lips")["column_id"]
    return level, column


def timing_file(case: JourneyCase, document: str) -> str:
    """An L1 Papagayo timing file applied to a second mouth; its cells equal the model's."""
    level, column = mouth(case, document, "Mouth two", 5)
    imported = import_timing(
        case,
        "journey.dat",
        dat_file(DAT_CUES),
        format="papagayo_dat",
        shape_set="preston_blair",
        frame_rate=FPS,
    )
    case.assertEqual(imported["cue_count"], len(DAT_CUES))
    cues = [Cue(c.start, {"other": "etc", "MBP": "mbp"}.get(c.shape, c.shape)) for c in DAT_CUES]
    spans, dropped = oracle_spans(cues, Timing(TIMING_START, Fraction(FPS), True))
    runs = oracle_runs(spans, DAT_MAPPING)
    params = _apply_params(level, column, imported["analysis_id"], FPS, TIMING_START, DAT_MAPPING)
    applied = case.mutate("lipsync.apply", document, **params)
    case.assertEqual((applied["dropped_cue_count"], dropped), (0, []))
    _check_apply(case, document, column, applied, runs)
    return "an L1 Papagayo timing file applies to a second mouth; its cells equal the model's"


def _analysis(case: JourneyCase, document: str, **extra: Any) -> dict[str, Any]:
    """Start `lipsync.analyze`, wait for the job and return its result."""
    started = case.success("lipsync.analyze", case.write_params(document, extra))
    case.assertEqual(started["kind"], "lipsync_analysis")
    case.assertEqual(case.wait_job(started["job_id"])["status"], "completed")
    return case.success("job.result", {"job_id": started["job_id"]})


def analysis(case: JourneyCase, dialogue: Dialogue) -> str:
    """Rhubarb's cues for the dialogue apply to the first mouth; or the named refusal."""
    document = dialogue.document
    voice = dialogue.sources["Voice"]
    level, column = mouth(case, document, "Mouth", 6)
    params = _analyze_params(voice, "hello there")
    if not case.contained():
        error = case.failure("lipsync.analyze", case.write_params(document, params))
        case.assertEqual(error["code"], "recognizer_unavailable", error)
        case.assertEqual(error["details"]["reason"], "unsupported_containment", error)
        return (
            "a raw worker cannot contain a helper: lipsync.analyze ends recognizer_unavailable "
            "(unsupported_containment); the analysis path is proved in sdk mode"
        )
    result = _analysis(case, document, **params)
    case.assertEqual(result["link"]["level_id"], voice)
    page = case.success(
        "lipsync.inspect", {"analysis_id": result["analysis_id"], "offset": 0, "limit": 4}
    )
    case.assertEqual([cue["shape"] for cue in page["cues"]], ["A", "B", "C", "D"])
    request = _apply_params(level, column, result["analysis_id"], FPS, ANALYSIS_START, SHAPES)
    applied = case.mutate("lipsync.apply", document, **request)
    case.assertGreater(applied["runs_count"], 1)
    return "lipsync.analyze with the fake Rhubarb and lipsync.apply write a mouth level"


def stale_analysis(case: JourneyCase, dialogue: Dialogue) -> str:
    """An analysis of the mix is `stale_analysis` once a column's volume changes the mix."""
    document = dialogue.document
    if not case.contained():
        return "stale_analysis needs an analysis: proved in sdk mode"
    params = {**_analyze_params(dialogue.sources["Voice"]), "audio": MIX_LINK}
    result = _analysis(case, document, **params)
    case.assertEqual(result["link"]["start_frame"], MIX_LINK["start_frame"])
    case.mutate(
        "audio.column.set_volume",
        document,
        column_id=dialogue.columns["Voice"],
        volume_permille=750,
    )
    level, column = mouth(case, document, "Mouth three", 1)
    stale = _apply_params(level, column, result["analysis_id"], FPS, 0, dict.fromkeys("ABCDEF", 1))
    error = case.handler_failure(
        "lipsync.apply", case.write_params(document, stale), "stale_analysis"
    )
    case.assertEqual(error["code"], "stale_analysis")
    return "lipsync.apply of an analysis of the mix is stale_analysis after the mix changed"


def real_recognizer(case: JourneyCase, directory: Path) -> list[str]:
    """A real Rhubarb (`GZ_RHUBARB_DIR`) analyses a voice in a private worker; its version shows."""
    launch = Launch(
        media_tools=case.launch.media_tools,
        lipsync_tools=directory,
        outputs=case.launch.outputs,
    )
    with case.private(launch):
        if not case.contained():
            return ["a real Rhubarb needs a contained worker: proved in sdk mode"]
        document, level = _voice_scene(case)
        result = _analysis(case, document, **_analyze_params(level))
        case.assertTrue(result["rhubarb"]["version"])
        return [f"a real Rhubarb {result['rhubarb']['version']} analysed the voice"]


def run(case: JourneyCase, dialogue: Dialogue) -> list[str]:
    """Step 3: the analysis, the timing file and the stale analysis."""
    return [
        analysis(case, dialogue),
        timing_file(case, dialogue.document),
        stale_analysis(case, dialogue),
    ]
