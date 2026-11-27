"""Journey W7 (effects): a look, particles and their cache, SeExpr, grade, determinism, failures.

One scripted journey on the packaged copy of the app, run with the raw worker and through the MCP
SDK client and the adapter, then in the packaged editor (`mcp_w7_journey_live.py`). A run passes
only if every mode it was asked for (`--modes`; all three by default) passes. The steps
(`records/w7-exit-journey.md` maps each to the exit checklist):

1. a look from recipes: `cel-edge-boil` (seeded), `fractal-cloud-sky`, `title-card` (a font);
2. particles: `rain` (random_access) and a sequential node labelled cold, `particles.bake.submit`,
   `particles.cache.replace`, and the `cache_stale` refusal after an edit of the source node;
3. a SeExpr procedure: validate, apply, an invalid draft leaves the source, a budget breach ends
   `expression_failed`;
4. the grade: a LUT through `resource.import` and `STD_lut3DBakeFx`, a colour-match profile from a
   render frame, an EXR AOV of raw data refused until accepted;
5. render twice (identical pixels), save, reopen, render (identical again); seeds and versions in
   every job's `fx_provenance`;
6. failures that never end in a completed job: `dependency_changed`, `missing_font`,
   `deadline_exceeded`;
7. the exclusions: `mcp_fx_exclusions.py`, an excluded type and a 3D type refused as documented.

Usage: python3 ci-scripts/mcp_w7_fx_journey.py --executable APP --node NODE --adapter
    TOOLS_MCP_DIR --output DIR --media-tools DIR [--repository CHECKOUT] [--modes worker,sdk,live]
"""

from __future__ import annotations

from functools import partial

import mcp_w7_fx_journey_grade as grade_step
import mcp_w7_fx_journey_look as look_step
import mcp_w7_fx_journey_proof as proof_step
from mcp_w7_journey_base import (
    EXCLUDED,
    JOURNEY_W8,
    NAMED_FAILURES,
    PROVENANCE,
    Journey,
    main,
    prepare_plain,
)
from mcp_w7_journey_collect import names
from mcp_w7_journey_live import run_live

NAME = "w7-effects"
DRAWING_COLUMNS = ["Artwork", "Drop"]


def compose(journey: Journey) -> None:
    """Run the seven steps on one look, then keep its package for the live mode."""
    case = journey.case
    with journey.step("a look from recipes", JOURNEY_W8) as step:
        look, proved = look_step.build(case)
        step["proved"] += proved
    with journey.step("particles: classes, bake, cache, stale refusal", NAMED_FAILURES) as step:
        step["proved"] += look_step.particles(case, look)
    with journey.step("a SeExpr procedure", NAMED_FAILURES) as step:
        step["proved"] += grade_step.procedure(case)
    with journey.step("grade: LUT, colour match, raw AOV", JOURNEY_W8) as step:
        step["proved"] += grade_step.lut_and_match(case, look)
        step["proved"] += grade_step.raw_aov(case)
    with journey.step("render twice, save, reopen, render", PROVENANCE) as step:
        step["proved"] += proof_step.twice_and_reopened(case, look)
        saved = case.mutate(
            "scene.save_copy", look.document, directory=str(case.workspace / "look-package")
        )
        journey.facts["package"] = saved["package_directory"]
        journey.facts["names"] = {**names(case, look.document), "drawing_columns": DRAWING_COLUMNS}
    with journey.step("failures: changed file, missing font, deadline", NAMED_FAILURES) as step:
        step["proved"] += proof_step.failures(case, look)
    with journey.step("exclusions: Bokeh and 3D refused as documented", EXCLUDED) as step:
        step["proved"] += proof_step.exclusions(case, journey.arguments.repository)


if __name__ == "__main__":
    main(NAME, __doc__.splitlines()[0], compose, partial(run_live, effects=True), prepare_plain)
