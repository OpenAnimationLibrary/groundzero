"""Qualify particle caches (w8-particles S7): bake, replace, stale refusal, export.

`particles.bake.submit` records a node into a package in its job directory,
`particles.cache.replace` puts a `STD_particleCacheFx` in the node's place in one revision and
disables the node, a changed source makes every render fail `cache_stale`, and
`particles.cache.export` writes the cache in another particle format and publishes it through
delivery. Probe P-PT-3 (bake order, cache against
capture, cancel) is owed at the W7 close: `records/w7-probes/particles.md`.
"""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_finishing_cases import _preflight_failure
from mcp_fx_authoring_cases import _close_worker, _graph, _node, _output, _pixels, _reject_unchanged
from mcp_output_root_cases import _flags, _granted, _roots
from mcp_particles_cases import PARTICLES, RANDOM_ACCESS, SIZE, _scene, _set

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

CACHE = "STD_particleCacheFx"
ROOT = "particles"
STALE = "PARTICLE_CACHE_STALE"
RANGE = {"start_frame": 0, "end_frame": 5}
SHOWN = 3


def _bake(case: NativeAcceptance, document: str, node: str, **extra: Any) -> dict[str, Any]:
    params = {"fx_id": node, "width": SIZE, "height": SIZE, **RANGE, **extra}
    started = case.mutate("particles.bake.submit", document, **params)
    case.assertEqual(started["kind"], "particle_bake", started)
    record = case.wait_job(started["job_id"])
    case.assertEqual(record["status"], "completed", record)
    return record


def _replaced(case: NativeAcceptance, document: str, node: str, job: str) -> dict[str, Any]:
    before = int(case.revisions[document])
    result = case.mutate("particles.cache.replace", document, fx_id=node, job_id=job)
    case.assertEqual(int(result["revision"]), before + 1, result)
    return result


def _ready(case: NativeAcceptance) -> tuple[str, str, str]:
    """A document with a random_access particle node on the output, and its artwork column."""
    document, node, artwork, _column = _scene(case, RANDOM_ACCESS)
    return document, node, artwork


@acceptance_case
def particles_cache_seed_is_a_recorded_seed(case: NativeAcceptance) -> None:
    """The cache's seed picks each particle's artwork source and jitters its trail, so the
    catalog lists it as the seed of a seeded stateless effect and a render records it."""
    entry = case.success("fx.catalog", {"types": [CACHE]})["effects"][0]
    case.assertEqual(
        (entry["replay_class"], entry["seed_parameters"]), ("seeded_stateless", ["seed"])
    )
    _close_worker(case)


@acceptance_case
def particles_replace_keeps_source_and_one_revision(case: NativeAcceptance) -> None:
    """Bake and replace: one revision, node kept and disabled, consumers on the cache (#1, #2)."""
    document, node, artwork = _ready(case)
    record = _bake(case, document, node)
    block = record["particle_cache"]
    case.assertEqual((block["fx_id"], block["start_frame"], block["end_frame"]), (node, 0, 5))
    case.assertRegex(block["source_digest"], "^[0-9a-f]{64}$")
    result = case.success("job.result", {"job_id": record["job_id"]})
    names = {row["path"] for row in result["files"]}
    case.assertIn("cache.otpc", names)
    case.assertEqual(result["source_digest"], block["source_digest"])
    replaced = _replaced(case, document, node, record["job_id"])
    case.assertEqual((replaced["source_fx_id"], replaced["source_enabled"]), (node, False))
    case.assertRegex(replaced["resource_id"], "^res_[0-9a-f]{32}$")
    graph = _graph(case, document)
    effects = {entry["fx_id"]: entry for entry in graph["effects"]}
    cache = effects[replaced["cache_fx_id"]]
    case.assertEqual(cache["type"], CACHE)
    case.assertFalse(effects[node]["enabled"])
    case.assertEqual(effects[node]["type"], PARTICLES)
    artwork_port = next(port for port in cache["ports"] if port["name"] == "Artwork1")
    case.assertEqual(artwork_port["source_fx_id"], artwork)
    output = effects[graph["current_output_fx_id"]]
    case.assertEqual(output["ports"][0]["source_fx_id"], replaced["cache_fx_id"])
    case.assertEqual(_node(case, document, replaced["cache_fx_id"])["diagnostics"], [])
    case.assertTrue(any(pixel[3] for pixel in _pixels(case, document, SHOWN)))
    resources = case.success("resource.list", {"document_id": document})["resources"]
    case.assertEqual([row["resource_id"] for row in resources], [replaced["resource_id"]])
    _close_worker(case)


@acceptance_case
def particles_stale_cache_refused(case: NativeAcceptance) -> None:
    """An edit of the source node fails renders as cache_stale; restoring it renders (D-PT-4)."""
    document, node, _artwork, _column = _scene(case, RANDOM_ACCESS)
    record = _bake(case, document, node)
    baked = record["particle_cache"]["source_digest"]
    cache = _replaced(case, document, node, record["job_id"])["cache_fx_id"]
    case.assertEqual(len(_pixels(case, document, SHOWN)), SIZE * SIZE)
    _set(case, document, node, {"gravity": 5})
    codes = [item["code"] for item in _node(case, document, cache)["diagnostics"]]
    case.assertIn(STALE, codes)
    details = _preflight_failure(case, document, "render.preview", {"frame": SHOWN})
    case.assertEqual((details["reason"], details["fx_id"]), ("cache_stale", cache))
    case.assertEqual(details["source_fx_id"], node)
    case.assertEqual(details["baked_digest"], baked)
    case.assertNotEqual(details["current_digest"], baked)
    case.assertEqual(
        _preflight_failure(case, document, "render.submit", {"start_frame": 0, "end_frame": 2})[
            "reason"
        ],
        "cache_stale",
    )
    _set(case, document, node, {"gravity": RANDOM_ACCESS["gravity"]})
    case.assertEqual(_node(case, document, cache)["diagnostics"], [])
    case.assertEqual(len(_pixels(case, document, SHOWN)), SIZE * SIZE)
    _close_worker(case)


@acceptance_case
def particles_bake_ranges_give_equal_cache_frames(case: NativeAcceptance) -> None:
    """Every baked frame is a cold replay: a shorter bake renders a frame as a longer one does."""
    document, node, _artwork, _column = _scene(case, RANDOM_ACCESS)
    long_job = _bake(case, document, node)["job_id"]
    first = _replaced(case, document, node, long_job)["cache_fx_id"]
    short = _bake(case, document, node, start_frame=2, end_frame=5)["job_id"]
    second = _replaced(case, document, node, short)["cache_fx_id"]
    _output(case, document, first)
    longer = _pixels(case, document, SHOWN)
    _output(case, document, second)
    shorter = _pixels(case, document, SHOWN)
    case.assertEqual(shorter, longer)
    case.assertTrue(any(pixel[3] for pixel in longer))
    _close_worker(case)


@acceptance_case
def particles_bake_cancel_leaves_no_package(case: NativeAcceptance) -> None:
    """A canceled bake leaves no package and no result; the job directory is gone."""
    document, node, _artwork, _column = _scene(
        case, dict(RANDOM_ACCESS, birth_rate=8, lifetime=[600, 600])
    )
    params = {"fx_id": node, "width": 512, "height": 512, "start_frame": 0, "end_frame": 119}
    started = case.mutate("particles.bake.submit", document, **params)
    case.success("job.cancel", case.write_params(None, {"job_id": started["job_id"]}))
    final = case.wait_job(started["job_id"])
    case.assertIn(final["status"], ("canceled", "completed"), final)
    if final["status"] == "canceled":
        directory = case.workspace / "renders" / started["job_id"]
        case.assertFalse(directory.exists())
        error = case.failure("job.result", {"job_id": started["job_id"]})
        case.assertEqual(error["code"], "result_unavailable", error)
        replace = case.write_params(document, {"fx_id": node, "job_id": started["job_id"]})
        case.assertEqual(
            case.failure("particles.cache.replace", replace)["code"], "job_not_completed"
        )
    _close_worker(case)


@acceptance_case
def particles_bake_and_replace_refuse_bad_requests(case: NativeAcceptance) -> None:
    """Limits, node kinds, the one-of rule and a source that changed after the bake."""
    document, node, _artwork, _column = _scene(case, RANDOM_ACCESS)
    base = {"fx_id": node, "width": SIZE, "height": SIZE}
    long = case.write_params(document, {**base, "start_frame": 0, "end_frame": 120})
    case.assertEqual(case.failure("particles.bake.submit", long)["code"], "RESOURCE_LIMIT")
    backwards = case.write_params(document, {**base, "start_frame": 4, "end_frame": 2})
    case.assertEqual(case.failure("particles.bake.submit", backwards)["code"], "INVALID_PARAMS")
    card = case.mutate("fx.create", document, type="colorCardFx", frame_count=13)["fx_id"]
    other = case.write_params(document, {**base, **RANGE, "fx_id": card})
    case.assertEqual(case.failure("particles.bake.submit", other)["code"], "UNSUPPORTED_FX")
    neither = {"fx_id": node}
    _reject_unchanged(case, document, "particles.cache.replace", neither, "INVALID_PARAMS")
    both = {"fx_id": node, "job_id": "job_x", "resource_id": "res_" + "0" * 32}
    _reject_unchanged(case, document, "particles.cache.replace", both, "INVALID_PARAMS")
    unknown = {"fx_id": node, "resource_id": "res_" + "0" * 32}
    _reject_unchanged(case, document, "particles.cache.replace", unknown, "invalid_handle")
    job = _bake(case, document, node)["job_id"]
    _set(case, document, node, {"gravity": 7})
    stale = case.write_params(document, {"fx_id": node, "job_id": job})
    error = case.failure("particles.cache.replace", stale)
    case.assertEqual(error["code"], "INVALID_PARAMS", error)
    case.assertEqual(error["details"]["reason"], "source_changed")
    graph = _graph(case, document)
    case.assertNotIn(CACHE, {entry["type"] for entry in graph["effects"]})
    _close_worker(case)


@acceptance_case
def particles_cache_missing_frame_is_invalid_package(case: NativeAcceptance) -> None:
    """A cache frame that is missing from a saved package refuses the reopen (PRD-10 F3, #4)."""
    document, node, _artwork, _column = _scene(case, RANDOM_ACCESS)
    job = _bake(case, document, node)["job_id"]
    replaced = _replaced(case, document, node, job)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "cache-scene"))
    package = Path(saved["package_directory"])
    files = sorted(
        path
        for path in (package / "resources").rglob("*")
        if path.is_file() and path.name != "cache.otpc"
    )
    case.assertTrue(files, "The saved package carries no cache frame")
    files[0].unlink()
    error = case.failure("scene.open", case.write_params(None, {"path": str(package)}))
    case.assertEqual(error["code"], "invalid_package", error)
    case.assertEqual(error["details"]["resource_id"], replaced["resource_id"])
    case.assertEqual(error["details"]["cause"], "missing")
    _close_worker(case)


@acceptance_case
def particles_export_lossy_refused_and_published(case: NativeAcceptance) -> None:
    """A lossy write needs allow_lossy; an export publishes through delivery with its hashes."""
    root = _roots(case, ROOT)[ROOT]
    _granted(case, _flags({ROOT: root}))
    document, node, _artwork, _column = _scene(case, RANDOM_ACCESS)
    replaced = _replaced(case, document, node, _bake(case, document, node)["job_id"])
    resource = replaced["resource_id"]
    rib = case.write_params(document, {"resource_id": resource, "format": "rib"})
    case.assertEqual(case.failure("particles.cache.export", rib)["code"], "lossy_write_not_allowed")
    unknown = case.write_params(document, {"resource_id": "res_" + "0" * 32, "format": "pda"})
    case.assertEqual(case.failure("particles.cache.export", unknown)["code"], "invalid_handle")
    started = case.mutate(
        "particles.cache.export", document, resource_id=resource, format="pda", allow_lossy=True
    )
    case.assertEqual(started["kind"], "particle_export", started)
    record = case.wait_job(started["job_id"])
    case.assertEqual(record["status"], "completed", record)
    result = case.success("job.result", {"job_id": started["job_id"]})
    case.assertTrue(result["files"])
    case.assertEqual({row["role"] for row in result["files"]}, {"particles"})
    items = [{"job_id": started["job_id"], "folder": "cache"}]
    destination = {"root": ROOT, "path": "take"}
    planned = case.success("delivery.preflight", {"destination": destination, "items": items})
    case.assertEqual((planned["ready"], planned["first_failure"]), (True, None), planned)
    published = case.success(
        "delivery.publish", case.write_params(None, {"destination": destination, "items": items})
    )
    case.assertTrue(published["published"])
    manifest = json.loads((root / "take" / "delivery.json").read_text(encoding="utf-8"))
    case.assertEqual(manifest["folders"][0]["structured"]["format"], "pda")
    for row in manifest["files"]:
        if row["path"] != "delivery.json":
            digest = hashlib.sha256((root / "take" / row["path"]).read_bytes()).hexdigest()
            case.assertEqual(row["sha256"], digest, row["path"])
            case.assertEqual(row["role"], "particles", row["path"])
    _close_worker(case)
