"""Steps 1 and 2 of the W7 effects journey: a look from recipes, then particles and their cache.

Step 1 runs three recipes literally, each on the output of the one before: `cel-edge-boil`
(seeded), `fractal-cloud-sky` and `title-card` (an installed font). Step 2 adds the `rain` recipe
(a `random_access` node: a frame is equal in a preview, in any job and after a reopen), shows a
`sequential` node labelled cold, bakes the rain node into a cache package
(`particles.bake.submit`), replaces the node by the cache (`particles.cache.replace`) and edits the
source node: every render then fails `cache_stale` until the edit is undone.

The cache tools are the ones of contract `w8-particles` S7 (`mcp/w7-particles`, the slice's cases
are `mcp_particle_cache_cases.py`); the calls below are the shapes those cases use.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import TYPE_CHECKING, Any

from mcp_finishing_cases import _artwork, _preflight_failure
from mcp_fx_authoring_cases import _graph, _node, _pixels
from mcp_particles_cases import (
    FRAME,
    PARTICLES,
    RANDOM_ACCESS,
    _conditions,
    _job,
    _parameters,
    _particle_blocks,
    _preview,
    _scene,
    _set,
)
from mcp_png import write_fixture
from mcp_recipe_run import recipe_inputs, require_capabilities, require_deliverables, run_steps

if TYPE_CHECKING:
    from mcp_recipe_run import RecipeRun
    from mcp_w7_journey_base import JourneyCase

CACHE = "STD_particleCacheFx"
STALE = "PARTICLE_CACHE_STALE"
SHOWN = 3
ONE = {"number": 1, "suffix": ""}
BAKE_RANGE = {"start_frame": 0, "end_frame": 5}


@dataclass
class Look:
    """The look document and the nodes later steps use.

    Attributes:
        document: The look's document.
        artwork: The artwork column's effect.
        last: The effect the output is rewired to by the latest recipe (before a reopen).
        particles: The rain node (or, once it is replaced, the node the cache stands for).
        cache: The cache effect, once the node is replaced.
        seeds: The seed each seeded recipe was run with.
        resources: The LUT and the reference image the grade imported.
    """

    document: str
    artwork: str
    last: str = ""
    particles: str = ""
    cache: str = ""
    seeds: dict[str, Any] = field(default_factory=dict)
    resources: dict[str, Any] = field(default_factory=dict)


def node_of_type(case: JourneyCase, document: str, kind: str) -> str:
    """The first effect of a type in the document's graph."""
    return next(node["fx_id"] for node in _graph(case, document)["effects"] if node["type"] == kind)


def reopen(case: JourneyCase, document: str, name: str) -> str:
    """Save a copy under a name of its own, discard the document and open the copy."""
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    case.mutate("scene.discard", document)
    return case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]


def output_source(case: JourneyCase, document: str) -> str:
    """The effect the document's current output reads."""
    graph = _graph(case, document)
    output = next(
        node for node in graph["effects"] if node["fx_id"] == graph["current_output_fx_id"]
    )
    return output["ports"][0]["source_fx_id"]


def recipe(
    case: JourneyCase, document: str, recipe_id: str, source: str, **given: Any
) -> tuple[RecipeRun, str]:
    """Run a recipe as `fx.recipe.list` gives it; return the run and the effect it ends on."""
    recipes = case.success("fx.recipe.list", {"recipe_id": recipe_id})["recipes"]
    case.assertEqual(len(recipes), 1)
    listed = recipes[0]
    case.assertTrue(listed["available"], listed["missing_types"])
    require_capabilities(case, listed)
    inputs = recipe_inputs(listed, {"document_id": document, "source_fx_id": source, **given})
    run = run_steps(case, listed, inputs)
    require_deliverables(case, run)
    return run, run.results[listed["ownership"]["creates"][-1]]["fx_id"]


def drop_column(case: JourneyCase, document: str) -> str:
    """A small PNG as a visible level column: the drop the rain recipe draws as particles."""
    path = case.inputs / "drop.png"
    write_fixture(path, size=8)
    level = case.mutate("level.import", document, path=str(path), name="Drop", dpi=128)
    column = case.mutate("column.create", document, name="Drop")
    case.mutate(
        "column.expose",
        document,
        column_id=column["column_id"],
        level_id=level["level_id"],
        drawing_id=ONE,
        start_frame=0,
        length=13,
    )
    return next(
        node["fx_id"]
        for node in _graph(case, document)["effects"]
        if node.get("column_id") == column["column_id"]
    )


def build(case: JourneyCase) -> tuple[Look, list[str]]:
    """Step 1: the three recipes, chained on one artwork column."""
    document, _object, artwork = _artwork(case)
    look = Look(document, artwork)
    boil, last = recipe(case, document, "cel-edge-boil", artwork)
    look.seeds["cel-edge-boil"] = boil.inputs["seed"]
    sky, last = recipe(case, document, "fractal-cloud-sky", last)
    title, last = recipe(case, document, "title-card", last)
    look.last = last
    created = {
        result["fx_id"]
        for run in (boil, sky, title)
        for result in run.results.values()
        if "fx_id" in result
    }
    for node in _graph(case, document)["effects"]:
        if node["fx_id"] in created:
            case.assertEqual(node["diagnostics"], [], node["type"])
    first, later = _pixels(case, document, 0), _pixels(case, document, FRAME)
    case.assertTrue(any(pixel[3] for pixel in first), "the look drew nothing")
    case.assertNotEqual(first, later, "the boil and the clouds never change")
    return look, [
        "cel-edge-boil (seed 7), fractal-cloud-sky and title-card run as listed, each on the "
        "output of the one before, with clean diagnostics and a rendered, changing look"
    ]


def rain(case: JourneyCase, look: Look) -> list[str]:
    """The rain recipe over the look; a frame is equal in a preview and in any job."""
    drop = drop_column(case, look.document)
    run, over = recipe(
        case,
        look.document,
        "rain",
        look.last,
        texture_fx_id=drop,
        emission_center=[0, 0],
        emission_width=12,
        emission_height=12,
    )
    look.last, look.particles = over, run.results["particles"]["fx_id"]
    look.seeds["rain"] = run.inputs["seed"]
    preview, status = _preview(case, look.document, FRAME)
    block = _particle_blocks(status)[0]
    case.assertEqual((block["replay_mode"], block["history"]), ("random_access", "cold"))
    case.assertTrue(any(pixel[3] for pixel in preview), "the preview drew no rain")
    for start, step in ((0, 1), (FRAME - 3, 1), (0, 2)):
        frames, record = _job(case, look.document, start, FRAME, step)
        if FRAME in frames:
            case.assertEqual(frames[FRAME], preview, (start, step))
        row = _particle_blocks(record)[0]
        case.assertEqual((row["replay_mode"], row["history"]), ("random_access", "cold"))
    return [
        "rain is random_access: frame 6 is the same in a preview and in three jobs of other "
        "ranges and steps, each labelled cold"
    ]


def sequential(case: JourneyCase) -> list[str]:
    """A sequential node: its preview is labelled cold and a job is labelled warm from its start."""
    document, node, _artwork_fx, _column = _scene(case, dict(RANDOM_ACCESS, top_layer=0))
    case.assertEqual(_conditions(case, document, node), ["top_layer"])
    entry = case.success("fx.catalog", {"types": [PARTICLES]})["effects"][0]
    case.assertEqual(entry["replay_class"], "sequential")
    _preview_pixels, status = _preview(case, document, 3)
    block = _particle_blocks(status)[0]
    case.assertEqual((block["replay_mode"], block["history"]), ("sequential", "cold"))
    first, record = _job(case, document, 3, 9, 2)
    again, _record = _job(case, document, 3, 9, 2)
    case.assertEqual(first, again)
    row = _particle_blocks(record)[0]
    case.assertEqual((row["history"], row["history_start"]), ("warm_from_job_start", 3))
    return [
        "a sequential node (top_layer 0) is labelled cold in a preview and warm_from_job_start in "
        "a job, and an identical job reruns equal (D-PT-1)"
    ]


def reopened(case: JourneyCase, look: Look) -> list[str]:
    """Save the look and reopen it: the rain frame equals the one rendered before."""
    before = _pixels(case, look.document, FRAME)
    document = reopen(case, look.document, "look-reopen-one")
    look.document = document
    look.particles = node_of_type(case, document, PARTICLES)
    case.assertEqual(_pixels(case, document, FRAME), before)
    return ["after a save and a reopen the look's frame 6, rain included, is equal"]


def bake(case: JourneyCase, look: Look) -> dict[str, Any]:
    """`particles.bake.submit` on the rain node; the finished job's record."""
    params = {"fx_id": look.particles, "width": 32, "height": 32, **BAKE_RANGE}
    started = case.mutate("particles.bake.submit", look.document, **params)
    case.assertEqual(started["kind"], "particle_bake", started)
    record = case.wait_job(started["job_id"])
    case.assertEqual(record["status"], "completed", record)
    return record


def cache(case: JourneyCase, look: Look) -> list[str]:
    """Bake, replace the node by the cache, edit the source: every render fails `cache_stale`."""
    record = bake(case, look)
    baked = record["particle_cache"]["source_digest"]
    case.assertRegex(baked, "^[0-9a-f]{64}$")
    revision = int(case.revisions[look.document])
    replaced = case.mutate(
        "particles.cache.replace", look.document, fx_id=look.particles, job_id=record["job_id"]
    )
    case.assertEqual(int(replaced["revision"]), revision + 1, replaced)
    look.cache = replaced["cache_fx_id"]
    case.assertEqual(
        (replaced["source_fx_id"], replaced["source_enabled"]), (look.particles, False)
    )
    graph = {entry["fx_id"]: entry for entry in _graph(case, look.document)["effects"]}
    case.assertEqual(graph[look.cache]["type"], CACHE)
    case.assertFalse(graph[look.particles]["enabled"])
    case.assertTrue(any(pixel[3] for pixel in _pixels(case, look.document, SHOWN)))
    gravity = _parameters(case, look.document, look.particles)["gravity"]["value"]
    _set(case, look.document, look.particles, {"gravity": gravity + 1})
    codes = [item["code"] for item in _node(case, look.document, look.cache)["diagnostics"]]
    case.assertIn(STALE, codes)
    preview = _preflight_failure(case, look.document, "render.preview", {"frame": SHOWN})
    case.assertEqual((preview["reason"], preview["fx_id"]), ("cache_stale", look.cache))
    case.assertEqual((preview["baked_digest"], preview["source_fx_id"]), (baked, look.particles))
    job = {"start_frame": 0, "end_frame": 2}
    submit = _preflight_failure(case, look.document, "render.submit", job)
    case.assertEqual(submit["reason"], "cache_stale")
    _set(case, look.document, look.particles, {"gravity": gravity})
    case.assertEqual(_node(case, look.document, look.cache)["diagnostics"], [])
    case.assertTrue(any(pixel[3] for pixel in _pixels(case, look.document, SHOWN)))
    return [
        "particles.bake.submit and particles.cache.replace (one revision) put a cache in the rain "
        "node's place",
        "an edit of the source node makes render.preview and render.submit fail cache_stale "
        "(fx_preflight_failed, the baked and current digests named) until the edit is undone",
    ]


def particles(case: JourneyCase, look: Look) -> list[str]:
    """Step 2: the rain's class, the sequential node, a reopen, the cache and its stale refusal."""
    proved = rain(case, look)
    proved += sequential(case)
    proved += reopened(case, look)
    proved += cache(case, look)
    return proved
