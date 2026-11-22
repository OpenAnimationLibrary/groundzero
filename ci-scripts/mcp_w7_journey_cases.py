"""The fragment the W7 journey builds on: sound, panels, lip-sync and cells in one scene that
survives a save to an output root, a move within it and a reopen by a new worker.

The full journey (`mcp_w7_journey.py`) adds the Library, relinked levels, movie audio and the
recovery steps; this fragment holds what must already work before it can: PRD-10 #3 with sound
and cells together."""

from __future__ import annotations

import shutil
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_audio_cases import _column, _import, _inspect, _mixdown, _place
from mcp_audio_cases import _without_ids as _sound_without_ids
from mcp_audio_model import Clip, tone, wav_file
from mcp_case import acceptance_case
from mcp_journal_cases import restart
from mcp_lipsync_cases import DAT_CUES, DAT_MAPPING, _apply_params, _cell_runs, _drawing, dat_file
from mcp_lipsync_cases import _import as _import_timing
from mcp_output_root_cases import _granted, _roots
from mcp_reopen_cases import _frames, _without_ids
from mcp_storyboard_cases import _comparable, _create, _panels

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

ROOT = "deliveries"
LIPS = "Lips"
MIXED_FRAMES = 24


def _mouth(case: NativeAcceptance, document: str) -> tuple[str, str]:
    """A vector level of five empty drawings and a column for it, as lip-sync needs."""
    level = case.mutate("level.create", document, name="Mouth", format="vector")["level_id"]
    for number in range(1, 6):
        case.mutate(
            "drawing.create",
            document,
            level_id=level,
            drawing_id=_drawing(number),
            format="vector",
        )
    column = case.mutate("column.create", document, name=LIPS)["column_id"]
    return level, column


def _dialogue(case: NativeAcceptance, document: str) -> None:
    source = tone(48000, "pcm_s16", 48000, step=173)
    level = _import(case, document, "Dialogue", wav_file(source))["level_id"]
    column = _column(case, document, 900)
    _place(case, document, column, level, Clip(source, 0, 0, 20))


def _production_scene(case: NativeAcceptance) -> tuple[str, str]:
    """Cells, a dialogue clip, two storyboard panels and a lip-sync run in one scene."""
    document, _art, _column_record = case.populated_scene()
    _dialogue(case, document)
    _create(case, document, 0, "Opening", "Hello")
    _create(case, document, 12, "Reply", "Goodbye")
    level, column = _mouth(case, document)
    timing = _import_timing(
        case,
        "speech.dat",
        dat_file(DAT_CUES),
        format="papagayo_dat",
        shape_set="preston_blair",
        frame_rate=24,
    )
    applied = case.mutate(
        "lipsync.apply",
        document,
        **_apply_params(level, column, timing["analysis_id"], 24, 4, DAT_MAPPING),
    )
    case.assertGreater(applied["runs_count"], 0)
    return document, column


def _lips_column(case: NativeAcceptance, document: str) -> str:
    columns = case.success("scene.summary", {"document_id": document})["columns"]
    return next(column["column_id"] for column in columns if column["name"] == LIPS)


def _state(case: NativeAcceptance, document: str, column: str) -> dict[str, Any]:
    """What the fragment compares: pixels, the mix, the sound sheet, the panels and the lips."""
    mix = _mixdown(case, document, 0, MIXED_FRAMES)
    return {
        "frames": _frames(case, document),
        "mix": Path(mix["output_path"]).read_bytes(),
        "mix_sha256": mix["pcm_sha256"],
        "audio": _sound_without_ids(_inspect(case, document)),
        "panels": _without_ids(_comparable(_panels(case, document))),
        "lips": _cell_runs(case, document, column, 0, MIXED_FRAMES),
    }


@acceptance_case
def production_scene_survives_an_output_root_a_move_and_a_new_worker(
    case: NativeAcceptance,
) -> None:
    """A scene with sound, panels, lip-sync and cells is saved into an output root, moved inside
    it, and opened by a later worker from the new place: the pixels of three frames, the
    offline mix byte for byte, the sound sheet, the panels and the lip runs equal the original's,
    and the original's preview is unchanged by the save."""
    root = _roots(case, ROOT)[ROOT]
    (root / "shots").mkdir()
    flags = ("--output-root", f"{ROOT}={root}")
    _granted(case, flags)
    document, column = _production_scene(case)
    before = _state(case, document, column)
    saved = case.mutate("scene.save_copy", document, directory="shots/journey", root=ROOT)
    case.assertIs(saved["registered"], True)
    case.assertEqual(_state(case, document, column)["frames"], before["frames"])
    restart(case, "journey-second", *flags)
    (root / "moved").mkdir()
    shutil.move(root / "shots" / "journey", root / "moved" / "journey")
    opened = case.mutate("scene.open", None, path="moved/journey", root=ROOT)
    case.assertEqual(opened["package_id"], saved["package_id"])
    case.assertIs(opened["relocated"], True)
    reopened = opened["document_id"]
    after = _state(case, reopened, _lips_column(case, reopened))
    case.assertEqual(after["mix_sha256"], before["mix_sha256"])
    case.assertEqual(after["mix"], before["mix"])
    for name in ("frames", "audio", "panels", "lips"):
        with case.subTest(state=name):
            case.assertEqual(after[name], before[name])
