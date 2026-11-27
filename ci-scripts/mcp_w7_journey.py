"""Journey W7 (production): dialogue, storyboard, lip-sync, cast, Library, movie, Lottie, collect.

One scripted journey on the packaged copy of the app, run with the raw worker and through the MCP
SDK client and the adapter, each on its own fresh roots, then in the packaged editor
(`mcp_w7_journey_live.py`). A run passes only if every mode it was asked for (`--modes`; all
three by default) passes. The steps (`records/w7-exit-journey.md` maps each to the exit
checklist):

1. dialogue of four kinds of file (WAV, AIFC, 32-bit integer, mp3), clips, a gain curve, the
   mixdown and the waveform against the model;
2. storyboard panels and a reviewed move of one section (split sound clips, notes, cell marks,
   an expression, a remapped column), its inverse applied and the move applied again;
3. lip-sync by Rhubarb (the test-built fake) and by an L1 timing file; a stale analysis;
4. the cast: folders, tags, cover, a collection, a reference column, relink, make-local,
   duplicates, removal;
5. the Library: the character as a template and a new revision, inserted through the editable
   import, a pose set published and loaded;
6. a movie with sound whose audio equals the offline mix, published with `audio.wav`;
7. Lottie with its losses accepted;
8. the collection saved into an output root, moved, opened by a new worker and compared;
9. interruptions: a canceled relink probe, a save stopped by a fault point, a recovery copy;
10. the named refusals.

Every call runs inside the shared-file guard (`mcp_shared_guard`), which `mcp_worker.Worker.call`
applies to each `--shared-root` and `--output-root` of the launch.

Usage: python3 ci-scripts/mcp_w7_journey.py --executable APP --node NODE --adapter TOOLS_MCP_DIR
    --output DIR --media-tools DIR [--fake-rhubarb PATH] [--modes worker,sdk,live]
"""

from __future__ import annotations

import os
from pathlib import Path

import mcp_w7_journey_cast as cast_step
import mcp_w7_journey_collect as collect_step
import mcp_w7_journey_dialogue as dialogue_step
import mcp_w7_journey_library as library_step
import mcp_w7_journey_lipsync as lipsync_step
import mcp_w7_journey_movie as movie_step
import mcp_w7_journey_refusals as refusals_step
import mcp_w7_journey_storyboard as storyboard_step
from mcp_w7_journey_base import (
    INTERRUPTED,
    JOURNEY_W7,
    SHARED,
    Journey,
    main,
)
from mcp_w7_journey_live import run_live

NAME = "w7-production"
DRAWING_COLUMNS = ["Artwork", "Steps", "Art column", "Local column", "Show", "Mouth two lips"]
REAL_RHUBARB = "GZ_RHUBARB_DIR"


def author(journey: Journey) -> tuple[dialogue_step.Dialogue, storyboard_step.Section]:
    """Steps 1 to 3: dialogue, the section's move and lip-sync."""
    case = journey.case
    with journey.step(
        "dialogue: four kinds of file, clips, gain, mix, waveform", JOURNEY_W7
    ) as step:
        dialogue, proved = dialogue_step.run(case)
        step["proved"] += proved
    with journey.step("storyboard panels and a reviewed move of one section", JOURNEY_W7) as step:
        section, proved = storyboard_step.run(case, dialogue)
        step["proved"] += proved
    with journey.step("lip-sync by Rhubarb and by a timing file", JOURNEY_W7) as step:
        step["proved"] += lipsync_step.run(case, dialogue)
    real = os.environ.get(REAL_RHUBARB)
    if real:
        journey.independent(
            "lip-sync with a real Rhubarb",
            lambda: lipsync_step.real_recognizer(case, Path(real)),
            JOURNEY_W7,
        )
    return dialogue, section


def production(journey: Journey, dialogue: dialogue_step.Dialogue) -> None:
    """Steps 4 to 7: the cast, the Library, the movie with sound, Lottie."""
    case = journey.case
    roots = journey.facts["roots"]
    with journey.step(
        "cast: organization, references, relink, duplicates, removal", JOURNEY_W7
    ) as step:
        _cast, proved = cast_step.run(case, dialogue.document)
        step["proved"] += proved
    with journey.step("Library: template, revision, insertion, pose set", SHARED) as step:
        step["proved"] += library_step.run(case, roots["library"])
    with journey.step("movie with sound from the offline mix", JOURNEY_W7) as step:
        job, mix, proved = movie_step.movie(case, dialogue)
        step["proved"] += proved + movie_step.delivery(case, roots["deliveries"], job, mix)
    with journey.step("Lottie with its losses accepted", JOURNEY_W7) as step:
        step["proved"] += movie_step.lottie(case, roots["exports"], dialogue)


def compose(journey: Journey) -> None:
    """Run the ten steps; the refusals run on the document the new worker reopened."""
    case = journey.case
    dialogue, section = author(journey)
    production(journey, dialogue)
    roots = journey.facts["roots"]
    with journey.step(
        "collection: save, move, reopen in a new worker, compare", JOURNEY_W7
    ) as step:
        found, proved = collect_step.collect(case, dialogue.document, roots["collections"])
        step["proved"] += proved + collect_step.reopen(case, found)
    journey.facts["package"] = str(found.package)
    journey.facts["names"] = {
        **collect_step.names(case, found.document),
        "drawing_columns": DRAWING_COLUMNS,
    }
    with journey.step(
        "interruptions: relink probe, stopped save, recovery copy", INTERRUPTED
    ) as step:
        step["proved"] += collect_step.interruptions(case, found, roots["collections"])
    refusals_step.run(journey, case, found.document, section.first_plan)


if __name__ == "__main__":
    main(NAME, __doc__.splitlines()[0], compose, run_live)
