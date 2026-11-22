"""Step 1 of the W7 production journey: dialogue of four kinds of file in one scene.

A WAV, a canonicalized AIFC, a 32-bit integer WAV (canonicalized to float32) and, where the
worker contains its helpers, an mp3 through `audio.decode` and `audio.import decoded_job_id`.
Clips are placed, a gain curve is set with `audio.gain.set`, and `audio.mixdown` and
`audio.waveform` are compared with the independent model (`mcp_audio_model`). A raw worker on
macOS and Linux cannot contain a helper (R-PROG-6), so there the decode ends in its named
refusal and the mp3 clip is left out; the SDK client's worker runs the whole path.
"""

from __future__ import annotations

import hashlib
import math
from dataclasses import dataclass, field
from typing import TYPE_CHECKING

from mcp_audio_cases import (
    _assert_mix,
    _check_canonical,
    _check_source_waveform,
    _import,
    _inspect,
    _mixdown,
    _place,
    _waveform,
)
from mcp_audio_decode_cases import FIXTURES, _decode, _editor_pcm, _make
from mcp_audio_model import (
    Clip,
    Column,
    GainKey,
    Source,
    aifc_file,
    canonical,
    int32_source,
    offline_mix,
    wav_file,
    waveform,
)
from mcp_movie_audio_cases import _clicks
from mcp_w7_journey_base import require

if TYPE_CHECKING:
    from mcp_w7_journey_base import JourneyCase

RATE = 48000
FPS = 24
PER_FRAME = RATE // FPS
CLICK_FRAMES = 24
WIDTH = 64
HEIGHT = 48
ART_FRAMES = 45
# Where each clip sits: frames of the timeline. Only the clicks and the two s16 dialogue clips
# lie inside the ranges that are mixed (0 to 29), so the model, which converts only channel
# counts, covers every mix; the float32 and the mp3 clips sit after them.
DIALOGUE_AT = 12
AIFC_AT = 24
INT32_AT = 36
MP3_AT = 40
MIXED_END = 29
GAIN = (GainKey(12, 1.0), GainKey(23, 0.4))


@dataclass
class Dialogue:
    """What step 1 leaves for the steps after it.

    Attributes:
        document: The production scene.
        sources: Level handles by source name.
        columns: Sound column handles by name.
        source_of: The model's decoded source of each imported level the model can mix.
        mp3: Whether the mp3 was decoded and placed.
    """

    document: str
    sources: dict[str, str] = field(default_factory=dict)
    columns: dict[str, str] = field(default_factory=dict)
    source_of: dict[str, Source] = field(default_factory=dict)
    mp3: bool = False


def sine(count: int, amplitude: int, hertz: int) -> Source:
    """Mono 16-bit sine of `count` samples at 48 kHz."""
    samples = (round(amplitude * math.sin(2 * math.pi * hertz * i / RATE)) for i in range(count))
    return Source(RATE, "pcm_s16", tuple((float(value),) for value in samples))


def create_scene(case: JourneyCase) -> str:
    """The production scene: a 64 x 48 camera at 24 frames per second and a PNG column."""
    document = case.mutate(
        "scene.create",
        None,
        name="Journey",
        width_px=WIDTH,
        height_px=HEIGHT,
        width_in=WIDTH / 128,
        height_in=HEIGHT / 128,
        frame_rate=FPS,
    )["document_id"]
    level = case.mutate("level.import", document, path=str(case.fixture), name="Art", dpi=128)
    column = case.mutate("column.create", document, name="Artwork")
    case.mutate(
        "column.expose",
        document,
        column_id=column["column_id"],
        level_id=level["level_id"],
        drawing_id={"number": 1, "suffix": ""},
        start_frame=0,
        length=ART_FRAMES,
    )
    return document


def sound_column(case: JourneyCase, document: str, name: str) -> str:
    created = case.mutate("audio.column.create", document, name=name, volume_permille=1000)
    return created["column"]["column_id"]


def _place_clip(
    case: JourneyCase, document: str, dialogue: Dialogue, name: str, level: str, clip: Clip
) -> None:
    column = sound_column(case, document, name)
    dialogue.columns[name] = column
    _place(case, document, column, level, clip)


def import_and_place(case: JourneyCase, document: str) -> Dialogue:
    """The WAV, the clicks, the AIFC and the 32-bit file: imported, checked, placed."""
    dialogue = Dialogue(document)
    clicks = _clicks(FPS, RATE, CLICK_FRAMES)
    voice = sine(3 * RATE // 2, 4000, 440)
    aifc = sine(RATE, 3000, 330)
    wide = int32_source(RATE, 2 * PER_FRAME)
    files = {
        "Clicks": wav_file(clicks),
        "Voice": wav_file(voice),
        "Aifc": aifc_file(aifc, b"NONE"),
        "Wide": wav_file(wide),
    }
    records = {name: _import(case, document, name, data) for name, data in files.items()}
    dialogue.sources = {name: record["level_id"] for name, record in records.items()}
    _check_canonical(case, records["Aifc"], files["Aifc"], aifc, "aifc")
    _check_canonical(case, records["Wide"], files["Wide"], wide, "wav")
    case.assertEqual(records["Voice"]["origin"]["kind"], "file")
    placements = (
        ("Clicks", Clip(clicks, 0, 0, CLICK_FRAMES)),
        ("Voice", Clip(voice, DIALOGUE_AT, 0, 12)),
        ("Aifc", Clip(aifc, AIFC_AT, 0, 12)),
        ("Wide", Clip(canonical(wide)[0], INT32_AT, 0, 2)),
    )
    for name, clip in placements:
        _place_clip(case, document, dialogue, name, dialogue.sources[name], clip)
        dialogue.source_of[dialogue.sources[name]] = clip.source
    return dialogue


def set_gain(case: JourneyCase, dialogue: Dialogue) -> None:
    """A gain curve on the dialogue column; the model's mix follows it sample for sample."""
    keys = [key.json() for key in GAIN]
    result = case.mutate(
        "audio.gain.set", dialogue.document, column_id=dialogue.columns["Voice"], keys=keys
    )
    case.assertEqual(result["previous_keys"], [])
    case.assertEqual(result["key_count"], len(GAIN))


def model_from_worker(case: JourneyCase, dialogue: Dialogue) -> list[Column]:
    """The model's columns for the clips the worker now holds (after a move or a volume change).

    The positions and gain keys come from `audio.inspect`; the samples are the fixtures' own, so
    the model stays independent of the worker's mix. A column of a source the model cannot mix
    (the decoded mp3) is left out.
    """
    columns = []
    for row in _inspect(case, dialogue.document)["columns"]:
        sources = [dialogue.source_of.get(clip["level_id"]) for clip in row["clips"]]
        if not row["clips"] or None in sources:
            continue
        clips = [
            Clip(
                source,
                clip["timeline_start_frame"],
                clip["source_start_frame"],
                clip["frame_count"],
            )
            for clip, source in zip(row["clips"], sources, strict=True)
            if source is not None
        ]
        keys = tuple(GainKey(k["frame"], k["value"], k["interpolation"]) for k in row["gain_keys"])
        columns.append(Column(clips, row["volume_permille"], row["audible"], keys))
    return columns


def check_mix(case: JourneyCase, dialogue: Dialogue, start: int, end: int) -> str:
    """`audio.mixdown` of a range equals the model's offline mix of the placed clips."""
    result = _mixdown(case, dialogue.document, start, end)
    expected = offline_mix(model_from_worker(case, dialogue), start, end, FPS)
    _assert_mix(case, result, expected)
    return f"audio.mixdown of frames {start} to {end} equals the model sample for sample"


def check_waveforms(case: JourneyCase, dialogue: Dialogue, sources: dict[str, Source]) -> list[str]:
    """`audio.waveform` of three sources and of the mix equals the model's buckets."""
    for name, source in sources.items():
        _check_source_waveform(case, dialogue.document, dialogue.sources[name], source, 64)
    mix = offline_mix(model_from_worker(case, dialogue), 0, MIXED_END, FPS)
    params = {"start_frame": 0, "end_frame": MIXED_END, "bucket_count": 96}
    result = _waveform(case, dialogue.document, target_kind="mix", **params)
    case.assertEqual(result["buckets"], waveform(mix.frames, mix.codec, 96))
    case.assertEqual(result["pcm_sha256"], mix.sha256())
    return [
        f"audio.waveform of {len(sources)} sources and of the mix equals the model's buckets "
        "(64 and 96 buckets)"
    ]


def decode_mp3(case: JourneyCase, dialogue: Dialogue) -> str:
    """The mp3 through `audio.decode` then `audio.import decoded_job_id`; or its named refusal."""
    document = dialogue.document
    path = _make(case, "narration.mp3", FIXTURES[0][1])
    require(path is not None, "the pinned FFmpeg cannot encode mp3")
    assert path is not None
    if not case.contained():
        error = case.failure("audio.decode", case.write_params(None, {"path": str(path)}))
        case.assertEqual(error["code"], "decoder_unavailable", error)
        case.assertEqual(error["details"]["reason"], "unsupported_containment", error)
        return (
            "a raw worker cannot contain a helper: audio.decode ends decoder_unavailable "
            "(unsupported_containment); the mp3 clip is proved in sdk mode"
        )
    record = _decode(case, path)
    case.assertEqual(record["status"], "completed", record)
    result = case.success("job.result", {"job_id": record["job_id"]})
    digest = hashlib.sha256(_editor_pcm(case, path)).hexdigest()
    case.assertEqual(result["decoded"]["pcm_sha256"], digest)
    imported = case.mutate(
        "audio.import", document, decoded_job_id=record["job_id"], name="Narration"
    )["source"]
    case.assertEqual(imported["pcm_sha256"], digest)
    case.assertEqual(imported["decoded_by"], "ffmpeg")
    case.assertIs(imported["lossy_source"], True)
    column = sound_column(case, document, "Narration")
    placement = {"timeline_start_frame": MP3_AT, "source_start_frame": 0, "frame_count": 12}
    case.mutate(
        "audio.clip.place",
        document,
        column_id=column,
        level_id=imported["level_id"],
        placement=placement,
        overlap_policy="reject",
    )
    dialogue.sources["Narration"], dialogue.columns["Narration"], dialogue.mp3 = (
        imported["level_id"],
        column,
        True,
    )
    return (
        "the mp3 decoded by the pinned FFmpeg equals the editor's own decode byte for byte and "
        "imports from its job"
    )


def run(case: JourneyCase) -> tuple[Dialogue, list[str]]:
    """Step 1: the scene, the sources, the clips, the gain curve, the mix and the waveforms."""
    document = create_scene(case)
    dialogue = import_and_place(case, document)
    proved = [
        "WAV, AIFC and a 32-bit integer WAV import as the model's canonical sources "
        "(origin, pcm_sha256) and place as clips"
    ]
    proved.append(check_mix(case, dialogue, 0, MIXED_END))
    set_gain(case, dialogue)
    proved.append(check_mix(case, dialogue, 0, MIXED_END))
    inspected = _inspect(case, document)
    voice = dialogue.columns["Voice"]
    keys = next(c["gain_keys"] for c in inspected["columns"] if c["column_id"] == voice)
    case.assertEqual([key["frame"] for key in keys], [key.frame for key in GAIN])
    sources = {
        "Voice": sine(3 * RATE // 2, 4000, 440),
        "Aifc": sine(RATE, 3000, 330),
        "Wide": canonical(int32_source(RATE, 2 * PER_FRAME))[0],
    }
    proved += check_waveforms(case, dialogue, sources)
    proved.append(decode_mp3(case, dialogue))
    return dialogue, proved
