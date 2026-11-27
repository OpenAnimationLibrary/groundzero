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
import math
import struct
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_failure_cases import _fault_worker
from mcp_finishing_cases import _artwork, _preflight_failure, _scale_keys
from mcp_fx_authoring_cases import _close_worker, _graph, _node, _output, _pixels, _reject_unchanged
from mcp_output_root_cases import _flags, _granted, _roots
from mcp_particles_cases import PARTICLES, RANDOM_ACCESS, SIZE, _scene, _set
from mcp_png import decode_png
from mcp_render_cases import _artifacts, _read

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

CACHE = "STD_particleCacheFx"
ROOT = "particles"
STALE = "PARTICLE_CACHE_STALE"
RANGE = {"start_frame": 0, "end_frame": 5}
SHOWN = 3
INT32_MAX = 2**31 - 1
# The formats the installed writers write, which the export's schema offers (Partio's classic
# binary, ASCII and point cloud writers, with RenderMan points that only write).
WRITABLE = ("bgeo", "geo", "pdb", "ptc", "prt", "pda", "pdc", "bin", "rib")
# Capture bounds, in the camera's pixels (origin at the camera's centre, y up). EVERYTHING holds
# every sprite of the baked frames; ELSEWHERE is far beyond where a drop reaches in them.
BOUNDS_SIDES = ("x0", "y0", "x1", "y1")
EVERYTHING = {"x0": -1500.0, "y0": -1500.0, "x1": 1500.0, "y1": 1500.0}
ELSEWHERE = {"x0": 5000.0, "y0": 5000.0, "x1": 5040.0, "y1": 5040.0}
# The least distance, in pixels, between two sprite tops that a split of them may rely on.
SPLIT_GAP = 1e-3
# How long the source's exposure is in the placement case, and the placement it is given.
EXPOSED = 9
PLACEMENT = (
    ("x", "inch", ((0, 0.04), (8, -0.02))),
    ("rotation", "degree", ((0, 0), (8, 30))),
)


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


def _package(case: NativeAcceptance, record: dict[str, Any]) -> Path:
    """The package folder in the private directory of a finished bake or export job."""
    return case.workspace / record["outputs"]["directory"] / "package"


def _baked_ids(case: NativeAcceptance, bake: dict[str, Any]) -> dict[int, list[int]]:
    """The ids of the particles each baked frame drew, from the frame's own draw record."""
    frames = _package(case, bake) / "frames"
    ids = {}
    for frame in range(RANGE["start_frame"], RANGE["end_frame"] + 1):
        record = json.loads((frames / f"{frame:08d}.draws.json").read_text(encoding="utf-8"))
        ids[frame] = sorted(int(draw["id"]) for draw in record["draws"])
    return ids


def _pda(case: NativeAcceptance, path: Path) -> tuple[list[str], list[int]]:
    """The attribute names of an exported ASCII particle frame and the ids of its particles."""
    lines = path.read_text(encoding="utf-8").splitlines()
    names = lines[lines.index("ATTRIBUTES") + 1].split()
    kinds = lines[lines.index("TYPES") + 1].split()
    case.assertIn("id", names, path.name)
    column = sum(3 if kind == "V" else 1 for kind in kinds[: names.index("id")])
    rows = [row.split() for row in lines[lines.index("BEGIN DATA") + 1 :] if row.strip()]
    return names, sorted(int(float(row[column])) for row in rows)


def _column_of(case: NativeAcceptance, document: str, effect: str) -> str:
    graph = _graph(case, document)["effects"]
    return next(entry["column_id"] for entry in graph if entry["fx_id"] == effect)


def _exposure(case: NativeAcceptance, document: str, column: str) -> list[bool]:
    """Whether each of the first rows of a column is empty."""
    window = {"document_id": document, "column_id": column, "start_frame": 0}
    cells = case.success("column.cells", {**window, "length": EXPOSED + 3})["cells"]
    return [cell["empty"] for cell in cells]


def _sample(
    case: NativeAcceptance, document: str, object_id: str, channel: str, unit: str
) -> list[float]:
    """A placement channel at a few frames."""
    target = {"object_id": object_id, "channel": channel, "unit": unit}
    result = case.success(
        "animation.sample", {"document_id": document, **target, "frames": [0, 2, 4, 8]}
    )
    return [value["value"] for value in result["values"]]


@acceptance_case
def particles_export_keeps_particle_ids_and_motion(case: NativeAcceptance) -> None:
    """The ids a bake drew are the ids of the exported frames, and an export holds no artwork.

    Each baked frame records the birth id of every particle it drew; the export of the cache as
    an ASCII particle database must list the same ids, unique and inside the 32-bit range its
    format keeps, with the velocity attribute (C1, C4).
    """
    document, node, _artwork = _ready(case)
    bake = _bake(case, document, node)
    baked = _baked_ids(case, bake)
    case.assertTrue(baked[RANGE["end_frame"]], "The bake recorded no particle")
    for frame, ids in baked.items():
        case.assertEqual(len(set(ids)), len(ids), frame)
        case.assertTrue(all(0 <= identity <= INT32_MAX for identity in ids), frame)
    resource = _replaced(case, document, node, bake["job_id"])["resource_id"]
    started = case.mutate(
        "particles.cache.export", document, resource_id=resource, format="pda", allow_lossy=True
    )
    exported = case.wait_job(started["job_id"])
    case.assertEqual(exported["status"], "completed", exported)
    package = _package(case, exported)
    for frame, ids in baked.items():
        names, found = _pda(case, package / "frames" / f"{frame:06d}.pda")
        case.assertEqual(found, ids, frame)
        case.assertIn("velocity", names, frame)
    manifest = json.loads((package / "cache.otpc").read_text(encoding="utf-8"))
    case.assertEqual(manifest["artwork"], [])
    case.assertNotIn("native", manifest["extra"])
    _close_worker(case)


@acceptance_case
def particles_export_offers_only_formats_the_writers_write(case: NativeAcceptance) -> None:
    """A read-only, a modern BGEO or an unknown format and any compression never start a job.

    The export's schema lists the formats the installed writers write and has no compression
    field, so the handler's own unsupported_format never needs to answer: the schema refuses
    first, through the worker and the client alike (C1, F2).
    """
    document, node, _artwork = _ready(case)
    resource = _replaced(case, document, node, _bake(case, document, node)["job_id"])["resource_id"]
    tools = {tool["name"]: tool for tool in case.capabilities()["tools"]}
    offered = tools["particles.cache.export"]["inputSchema"]["properties"]["format"]["enum"]
    case.assertEqual(sorted(offered), sorted(WRITABLE))
    for format_name in ("mc", "pts", "bgeo.sc", "bgeo.gz", "xyz"):
        request = {"resource_id": resource, "format": format_name}
        with case.subTest(format=format_name):
            case.schema_failure("particles.cache.export", case.write_params(document, request))
    request = {"resource_id": resource, "format": "pda", "compression": "gzip"}
    case.schema_failure("particles.cache.export", case.write_params(document, request))
    case.assertEqual(case.success("job.list", {"kind": "particle_export"})["total"], 0)
    _close_worker(case)


@acceptance_case
def particles_replace_keeps_exposure_and_placement(case: NativeAcceptance) -> None:
    """The cache has the source's exposure and the source's placement animation (C3)."""
    document, _object, artwork = _artwork(case)
    node = case.mutate("fx.create", document, type=PARTICLES, frame_count=EXPOSED)["fx_id"]
    case.mutate("fx.connect", document, fx_id=node, port="Texture1", source_fx_id=artwork)
    _output(case, document, node)
    _set(case, document, node, RANDOM_ACCESS)
    source = _column_of(case, document, node)
    placed = case.mutate("column.update", document, column_id=source, preview_visible=True)
    for channel, unit, keys in PLACEMENT:
        frames = [
            {"frame": frame, "value": value, "interpolation": "linear"} for frame, value in keys
        ]
        case.mutate(
            "animation.set_keys",
            document,
            object_id=placed["object_id"],
            channel=channel,
            unit=unit,
            keys=frames,
        )
    replaced = _replaced(case, document, node, _bake(case, document, node)["job_id"])
    cache = _column_of(case, document, replaced["cache_fx_id"])
    moved = case.mutate("column.update", document, column_id=cache, preview_visible=True)
    expected = [False] * EXPOSED + [True] * 3
    case.assertEqual(_exposure(case, document, source), expected)
    case.assertEqual(_exposure(case, document, cache), expected)
    for channel, unit, _keys in PLACEMENT:
        mine = _sample(case, document, placed["object_id"], channel, unit)
        case.assertTrue(any(mine), channel)
        case.assertEqual(_sample(case, document, moved["object_id"], channel, unit), mine, channel)
    _close_worker(case)


def _shape(case: NativeAcceptance, document: str) -> dict[str, Any]:
    """Each effect's type, switches and connections, without the handles' revision."""
    shape = {}
    for entry in _graph(case, document)["effects"]:
        ports = [(port["name"], port.get("source_fx_id")) for port in entry["ports"]]
        shape[entry["fx_id"]] = (entry["type"], entry["enabled"], entry["terminal"], ports)
    return shape


@acceptance_case
def particles_replace_is_undone_by_inverse_operations(case: NativeAcceptance) -> None:
    """Enable the node, route the output to it, delete the cache and its resource: as before.

    The detached worker keeps no history, so the way back from a replacement is a sequence of
    operations; it must restore the graph and the pixels the node gave (C3).
    """
    document, node, _artwork, _column = _scene(case, RANDOM_ACCESS)
    before = _shape(case, document)
    shown = _pixels(case, document, SHOWN)
    case.assertTrue(any(pixel[3] for pixel in shown), "The node drew no particles")
    replaced = _replaced(case, document, node, _bake(case, document, node)["job_id"])
    case.assertNotEqual(_shape(case, document), before)
    case.mutate("fx.enabled.set", document, fx_id=node, enabled=True)
    _output(case, document, node)
    case.mutate("fx.delete", document, fx_id=replaced["cache_fx_id"])
    wanted = before[node][2]
    if _node(case, document, node)["terminal"] != wanted:
        case.mutate("fx.terminal.set", document, fx_id=node, enabled=wanted)
    removed = case.mutate("resource.remove", document, resource_id=replaced["resource_id"])
    case.assertEqual(removed["removed"], replaced["resource_id"])
    case.assertEqual(_shape(case, document), before)
    case.assertEqual(case.success("resource.list", {"document_id": document})["resources"], [])
    case.assertEqual(_pixels(case, document, SHOWN), shown)
    _close_worker(case)


@acceptance_case
def particles_cache_summary_reports_motion_appearance_and_artwork(case: NativeAcceptance) -> None:
    """A baked cache lists its frames and says it holds motion, baked appearance and artwork.

    The resource's summary reads the package: every frame ok, the velocity attribute, the native
    draw records and the sprites and records the manifest names, the digest of the node it was
    baked from. A package saved with it reopens with the resource verified (C4).
    """
    document, node, _artwork = _ready(case)
    bake = _bake(case, document, node)
    replaced = _replaced(case, document, node, bake["job_id"])
    full = {"document_id": document, "resource_id": replaced["resource_id"], "detail": "full"}
    summary = case.success("resource.list", full)["detail"]["summary"]
    frames = [(entry["frame"], entry["status"]) for entry in summary["frames"]]
    case.assertEqual(frames, [(frame, "ok") for frame in range(RANGE["end_frame"] + 1)])
    case.assertEqual((summary["first_frame"], summary["last_frame"]), (0, RANGE["end_frame"]))
    case.assertEqual(summary["fps"], 24)
    case.assertIs(summary["motion"], True)
    case.assertIs(summary["baked_appearance"], True)
    sprites = list((_package(case, bake) / "artwork").glob("*.otsprite"))
    case.assertTrue(sprites, "The bake wrote no sprite")
    case.assertEqual(summary["artwork"], len(sprites) + len(frames))
    case.assertEqual(summary["source"]["digest"], bake["particle_cache"]["source_digest"])
    case.assertTrue(summary["source"]["fx_id"])
    rows = case.success("resource.list", {"document_id": document})["resources"]
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "cache-pkg"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    checked = case.success("resource.list", {"document_id": reopened, "verify": True})
    case.assertEqual(
        [(row["resource_id"], row["sha256"], row["status"]) for row in checked["resources"]],
        [(row["resource_id"], row["sha256"], "ok") for row in rows],
    )
    case.assertIn(CACHE, {entry["type"] for entry in _graph(case, reopened)["effects"]})
    _close_worker(case)


@acceptance_case
def particles_cache_stays_fresh_after_a_package_reopens(case: NativeAcceptance) -> None:
    """A cache saved in a package and reopened is not stale and renders as it did (C4).

    A package rebases the artwork level from the worker's private file to
    `$scenefolder/assets/level-N`, so a source digest that names the level by its path would
    turn the reopened cache `PARTICLE_CACHE_STALE` and refuse every render of it.
    """
    document, node, _artwork = _ready(case)
    replaced = _replaced(case, document, node, _bake(case, document, node)["job_id"])
    case.assertEqual(_node(case, document, replaced["cache_fx_id"])["diagnostics"], [])
    before = _pixels(case, document, SHOWN)
    case.assertTrue(any(pixel[3] for pixel in before), "The cache drew no particle")
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "cache-fresh"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    graph = _graph(case, reopened)["effects"]
    cache = next(entry["fx_id"] for entry in graph if entry["type"] == CACHE)
    codes = [item["code"] for item in _node(case, reopened, cache)["diagnostics"]]
    case.assertNotIn(STALE, codes)
    case.assertEqual(_pixels(case, reopened, SHOWN), before)
    _close_worker(case)


@acceptance_case
def particles_bake_refuses_a_singular_transform(case: NativeAcceptance) -> None:
    """A node whose placement is singular is refused before a job; at scale 1 it bakes (F4)."""
    document, node, _artwork = _ready(case)
    column = _column_of(case, document, node)
    placed = case.mutate("column.update", document, column_id=column, preview_visible=True)
    _scale_keys(case, document, placed["object_id"], "scale", ((0, 0),))
    request = {"fx_id": node, "width": SIZE, "height": SIZE, **RANGE}
    details = _preflight_failure(case, document, "particles.bake.submit", request)
    case.assertEqual(
        (details["reason"], details["fx_id"], details["frame"]), ("singular_transform", node, 0)
    )
    case.assertLess(abs(details["determinant"]), 1e-6)
    _scale_keys(case, document, placed["object_id"], "scale", ((0, 1),))
    case.assertEqual(_bake(case, document, node)["status"], "completed")
    _close_worker(case)


def _resources(case: NativeAcceptance, document: str) -> list[dict[str, Any]]:
    return case.success("resource.list", {"document_id": document})["resources"]


@acceptance_case
def particles_replace_refuses_a_singular_transform(case: NativeAcceptance) -> None:
    """A replace is refused where a bake would be, from a job and from a resource (F4).

    The source digest holds the node's parameters and artwork, not the placement of the node's
    own column, so a bake that completed can be followed by a placement no bake would take. The
    refusal creates no effect and no resource; at scale 1 both replaces go through.
    """
    document, node, _artwork = _ready(case)
    column = _column_of(case, document, node)
    placed = case.mutate("column.update", document, column_id=column, preview_visible=True)
    job = _bake(case, document, node)["job_id"]
    _scale_keys(case, document, placed["object_id"], "scale", ((0, 0),))
    details = _preflight_failure(
        case, document, "particles.cache.replace", {"fx_id": node, "job_id": job}
    )
    case.assertEqual(
        (details["reason"], details["fx_id"], details["frame"]),
        ("singular_transform", node, RANGE["start_frame"]),
    )
    case.assertLess(abs(details["determinant"]), 1e-6)
    case.assertNotIn(CACHE, {entry["type"] for entry in _graph(case, document)["effects"]})
    case.assertEqual(_resources(case, document), [])
    _scale_keys(case, document, placed["object_id"], "scale", ((0, 1),))
    replaced = _replaced(case, document, node, job)
    _scale_keys(case, document, placed["object_id"], "scale", ((0, 0),))
    graph, resources = _graph(case, document), _resources(case, document)
    again = {"fx_id": node, "resource_id": replaced["resource_id"]}
    details = _preflight_failure(case, document, "particles.cache.replace", again)
    case.assertEqual((details["reason"], details["fx_id"]), ("singular_transform", node))
    case.assertEqual(_graph(case, document), graph)
    case.assertEqual(_resources(case, document), resources)
    _scale_keys(case, document, placed["object_id"], "scale", ((0, 1),))
    before = int(case.revisions[document])
    second = case.mutate("particles.cache.replace", document, **again)
    case.assertEqual(int(second["revision"]), before + 1, second)
    case.assertNotEqual(second["cache_fx_id"], replaced["cache_fx_id"])
    _close_worker(case)


@acceptance_case
def particles_bake_and_replace_refuse_macro_sources(case: NativeAcceptance) -> None:
    """A particle node cannot join a macro, and a macro or its member is no source (F4).

    Macros hold over, Blur and Glow effects only, so no particle node is ever macro-internal;
    the macro itself is not a particle node and its members' handles are retired.
    """
    document, node, artwork, _column = _scene(case, RANDOM_ACCESS)
    blur = case.mutate("fx.create", document, type="STD_blurFx", name="Blur")["fx_id"]
    case.mutate("fx.connect", document, fx_id=blur, port="Source", source_fx_id=artwork)
    glow = case.mutate("fx.create", document, type="STD_glowFx", name="Glow")["fx_id"]
    case.mutate("fx.connect", document, fx_id=glow, port="Source", source_fx_id=blur)
    over = case.mutate("fx.create", document, type="overFx", name="Over")["fx_id"]
    case.mutate("fx.connect", document, fx_id=over, port="Source1", source_fx_id=node)
    members = case.write_params(document, {"fx_ids": [node, over], "name": "Particles"})
    case.assertEqual(case.failure("fx.macro.create", members)["code"], "INVALID_MACRO")
    macro = case.mutate("fx.macro.create", document, fx_ids=[blur, glow], name="Grouped")
    macro_id = macro["node"]["fx_id"]
    graph = _graph(case, document)
    revision = case.revisions[document]
    bake = {"width": SIZE, "height": SIZE, **RANGE}
    for source, code in ((macro_id, "UNSUPPORTED_FX"), (blur, "invalid_handle")):
        with case.subTest(source=source, code=code):
            request = case.write_params(document, {"fx_id": source, **bake})
            case.assertEqual(case.failure("particles.bake.submit", request)["code"], code)
            request = case.write_params(document, {"fx_id": source, "job_id": "job_unused"})
            case.assertEqual(case.failure("particles.cache.replace", request)["code"], code)
    case.assertEqual(_graph(case, document), graph)
    case.assertEqual(case.success("scene.summary", {"document_id": document})["revision"], revision)
    _close_worker(case)


@acceptance_case
def particles_cache_replays_on_another_viewport(case: NativeAcceptance) -> None:
    """A cache baked for a 32 pixel camera renders at 16 and at 64 pixels and draws particles (F4).

    The bake records camera bounds only; the replay is placed by the render's own affine, so
    a viewport of another size is neither refused nor empty.
    """
    document, node, _artwork = _ready(case)
    _replaced(case, document, node, _bake(case, document, node)["job_id"])
    for side in (SIZE // 2, SIZE * 2):
        job = case.mutate(
            "render.submit",
            document,
            start_frame=SHOWN,
            end_frame=SHOWN,
            step=1,
            width=side,
            height=side,
        )
        width, height, pixels = decode_png(_read(case, _artifacts(case, job)[0])[1])
        case.assertEqual((width, height), (side, side))
        case.assertTrue(any(pixel[3] for pixel in pixels), f"No particle at {side} pixels")
    _close_worker(case)


@acceptance_case
def particles_bake_records_the_camera_size_it_was_given(case: NativeAcceptance) -> None:
    """The job result and every baked frame carry the camera size the bake was asked for (#2).

    The bake takes the camera's width and height as its bounds and nothing else: the record
    states them, the package says it captured the camera framing, and each frame's pixel
    domain is that size (24 pixels, not the scene's 32).
    """
    document, node, _artwork = _ready(case)
    side = SIZE * 3 // 4
    bake = _bake(case, document, node, width=side, height=side)
    block = bake["particle_cache"]
    case.assertEqual((block["width"], block["height"]), (side, side))
    manifest = json.loads((_package(case, bake) / "cache.otpc").read_text(encoding="utf-8"))
    case.assertEqual(manifest["extra"]["captureFraming"], "camera")
    frames = _package(case, bake) / "frames"
    for frame in range(RANGE["start_frame"], RANGE["end_frame"] + 1):
        record = json.loads((frames / f"{frame:08d}.draws.json").read_text(encoding="utf-8"))
        x0, y0, x1, y1 = record["pixelDomain"]
        case.assertEqual((x1 - x0, y1 - y0), (side, side), frame)
    _close_worker(case)


@acceptance_case(
    worker_only="needs --test-write-fault particles:verify, which the adapter never passes"
)
def particles_bake_whose_package_fails_validation_is_not_kept(case: NativeAcceptance) -> None:
    """A baked package that fails its validation never completes the job or stays on disk (#2).

    The fault removes a frame file after the package is written; the job fails with
    verification_failed, its folder is gone, it has no result and no replace can use it, and
    the document is as it was.
    """
    _fault_worker(case, "bake-verify", "--test-write-fault", "particles:verify")
    document, node, _artwork, _column = _scene(case, RANDOM_ACCESS)
    revision = case.success("scene.summary", {"document_id": document})["revision"]
    started = case.mutate(
        "particles.bake.submit", document, fx_id=node, width=SIZE, height=SIZE, **RANGE
    )
    record = case.wait_job(started["job_id"])
    case.assertEqual(record["status"], "failed", record)
    case.assertEqual(
        (record["failure"]["code"], record["failure"]["phase"]), ("verification_failed", "bake")
    )
    case.assertFalse((case.workspace / "renders" / started["job_id"]).exists())
    error = case.failure("job.result", {"job_id": started["job_id"]})
    case.assertEqual(error["code"], "result_unavailable", error)
    replace = case.write_params(document, {"fx_id": node, "job_id": started["job_id"]})
    case.assertEqual(case.failure("particles.cache.replace", replace)["code"], "job_not_completed")
    case.assertEqual(case.success("scene.summary", {"document_id": document})["revision"], revision)
    case.assertNotIn(CACHE, {entry["type"] for entry in _graph(case, document)["effects"]})
    _close_worker(case)


def _frame_records(case: NativeAcceptance, bake: dict[str, Any]) -> dict[int, dict[str, Any]]:
    """Each baked frame's native record: its render affine, pixel domain and draws."""
    frames = _package(case, bake) / "frames"
    return {
        frame: json.loads((frames / f"{frame:08d}.draws.json").read_text(encoding="utf-8"))
        for frame in range(RANGE["start_frame"], RANGE["end_frame"] + 1)
    }


def _apply(affine: list[float], x: float, y: float) -> tuple[float, float]:
    """A point through an affine written as a11, a12, a13, a21, a22, a23."""
    return (
        affine[0] * x + affine[1] * y + affine[2],
        affine[3] * x + affine[4] * y + affine[5],
    )


def _sprite_box(
    case: NativeAcceptance, bake: dict[str, Any], frame: dict[str, Any], draw: dict[str, Any]
) -> tuple[float, float, float, float]:
    """A drawn sprite as a box in output pixels.

    The sprite file's header gives its size; its corners go through the draw's affine into the
    world and through the frame's render affine out of it.
    """
    header = (_package(case, bake) / draw["artwork"]).read_bytes()[:16]
    magic, _version, width, height = struct.unpack("<IIii", header)
    case.assertEqual(magic, 0x5350544F, "Not a baked sprite")
    corners = [
        _apply(frame["renderAffine"], *_apply(draw["affine"], x, y))
        for x, y in ((0, 0), (width, 0), (0, height), (width, height))
    ]
    xs, ys = [x for x, _y in corners], [y for _x, y in corners]
    return min(xs), min(ys), max(xs), max(ys)


def _touches(box: tuple[float, float, float, float], bounds: dict[str, float]) -> bool:
    """Whether a sprite box overlaps bounds, as a bake with bounds decides to keep it."""
    return (
        box[0] < bounds["x1"]
        and box[2] > bounds["x0"]
        and box[1] < bounds["y1"]
        and box[3] > bounds["y0"]
    )


def _boxes(case: NativeAcceptance, bake: dict[str, Any]) -> dict[int, list[tuple[Any, str]]]:
    """Each baked frame's sprite boxes with the birth ids they were drawn for."""
    return {
        frame: [(_sprite_box(case, bake, record, draw), draw["id"]) for draw in record["draws"]]
        for frame, record in _frame_records(case, bake).items()
    }


def _ids(case: NativeAcceptance, bake: dict[str, Any]) -> dict[int, list[str]]:
    """The birth id of every sprite each baked frame draws, in draw order."""
    return {
        frame: [draw["id"] for draw in record["draws"]]
        for frame, record in _frame_records(case, bake).items()
    }


def _same_rect(case: NativeAcceptance, found: dict[str, float], wanted: dict[str, float]) -> None:
    """A reported rectangle names exactly its four sides (the output schema requires each) and
    holds the wanted numbers."""
    case.assertEqual(sorted(found), sorted(BOUNDS_SIDES))
    for side in BOUNDS_SIDES:
        case.assertAlmostEqual(found[side], wanted[side], places=6, msg=side)


def _manifest_extra(case: NativeAcceptance, bake: dict[str, Any]) -> dict[str, Any]:
    manifest = json.loads((_package(case, bake) / "cache.otpc").read_text(encoding="utf-8"))
    return manifest["extra"]


@acceptance_case
def particles_bake_without_bounds_captures_the_camera_frame(case: NativeAcceptance) -> None:
    """A bake with no bounds captures the camera frame and keeps every sprite (W7CL-48).

    The job record and result, and the package's manifest, say the framing is the camera's and
    give its bounds: half the camera's size either side of its centre. Bounds that hold every
    sprite keep exactly the sprites the bake without bounds kept, so the default crops nothing.
    """
    document, node, _artwork = _ready(case)
    side = SIZE * 3 // 4
    camera = {"x0": -side / 2, "y0": -side / 2, "x1": side / 2, "y1": side / 2}
    plain = _bake(case, document, node, width=side, height=side)
    block = plain["particle_cache"]
    case.assertEqual(block["framing"], "camera")
    _same_rect(case, block["bounds"], camera)
    result = case.success("job.result", {"job_id": plain["job_id"]})
    case.assertEqual(result["framing"], "camera")
    _same_rect(case, result["bounds"], camera)
    extra = _manifest_extra(case, plain)
    case.assertEqual(extra["captureFraming"], "camera")
    _same_rect(case, extra["captureBounds"], camera)
    sprites = [box for rows in _boxes(case, plain).values() for box, _identity in rows]
    case.assertTrue(all(_touches(box, EVERYTHING) for box in sprites), "A sprite lies too far")
    wide = _bake(case, document, node, width=side, height=side, bounds=EVERYTHING)
    case.assertEqual(wide["particle_cache"]["framing"], "custom")
    case.assertEqual(_ids(case, wide), _ids(case, plain))
    case.assertGreater(block["draws"], 0)
    case.assertEqual(wide["particle_cache"]["draws"], block["draws"])
    _close_worker(case)


@acceptance_case
def particles_bake_bounds_keep_the_sprites_that_touch_them(case: NativeAcceptance) -> None:
    """A bake with bounds records them and keeps the sprites whose box overlaps them (W7CL-48).

    The bounds are a band of the camera's pixels above a line that falls between two sprite
    tops of the unbounded bake, so some sprites are kept and some are not. The job record, its
    result and the package's manifest carry the bounds, each frame's pixel domain is their
    origin and size, the draws each frame keeps are exactly the unbounded bake's sprites whose
    box overlaps them, the job counts them, and the cache's summary names the bounds.
    """
    document, node, _artwork = _ready(case)
    plain = _bake(case, document, node)
    boxes = _boxes(case, plain)
    tops = sorted({round(box[3], 6) for rows in boxes.values() for box, _identity in rows})
    gaps = [(high - low, (high + low) / 2) for low, high in zip(tops, tops[1:])]
    case.assertTrue(gaps and max(gaps)[0] > SPLIT_GAP, "The bake drew no two sprites apart")
    bounds = {"x0": -1000.0, "y0": max(gaps)[1], "x1": 1000.0, "y1": 1000.0}
    cropped = _bake(case, document, node, bounds=bounds)
    block = cropped["particle_cache"]
    case.assertEqual(block["framing"], "custom")
    _same_rect(case, block["bounds"], bounds)
    _same_rect(case, case.success("job.result", {"job_id": cropped["job_id"]})["bounds"], bounds)
    extra = _manifest_extra(case, cropped)
    case.assertEqual(extra["captureFraming"], "custom")
    _same_rect(case, extra["captureBounds"], bounds)
    kept = _frame_records(case, cropped)
    for frame, record in kept.items():
        wanted = [identity for box, identity in boxes[frame] if _touches(box, bounds)]
        case.assertEqual([draw["id"] for draw in record["draws"]], wanted, frame)
        x0, y0, x1, y1 = record["pixelDomain"]
        case.assertAlmostEqual(x0, bounds["x0"], places=6)
        case.assertAlmostEqual(y0, bounds["y0"], places=6)
        case.assertAlmostEqual(x1 - x0, 2000, places=6)
        case.assertAlmostEqual(y1 - y0, math.ceil(bounds["y1"] - bounds["y0"]), places=6)
    total = sum(len(record["draws"]) for record in kept.values())
    case.assertEqual(block["draws"], total)
    case.assertTrue(0 < total < plain["particle_cache"]["draws"], "The bounds kept no split")
    resource = _replaced(case, document, node, cropped["job_id"])["resource_id"]
    full = {"document_id": document, "resource_id": resource, "detail": "full"}
    capture = case.success("resource.list", full)["detail"]["summary"]["capture"]
    case.assertEqual(capture["framing"], "custom")
    _same_rect(case, capture["bounds"], bounds)
    _close_worker(case)


@acceptance_case
def particles_cache_of_the_camera_bounds_renders_as_the_default(case: NativeAcceptance) -> None:
    """A cache baked with the camera frame as its bounds renders the camera as the default does.

    Cropping to the camera frame drops only sprites that overlap no pixel of it, so the frame a
    render shows is the one the bake without bounds gives; both caches replace the node, so
    replace and render both take the bounded package (W7CL-48).
    """
    document, node, _artwork = _ready(case)
    camera = {"x0": -SIZE / 2, "y0": -SIZE / 2, "x1": SIZE / 2, "y1": SIZE / 2}
    first = _replaced(case, document, node, _bake(case, document, node)["job_id"])
    bounded = _bake(case, document, node, bounds=camera)
    case.assertEqual(bounded["particle_cache"]["framing"], "custom")
    second = _replaced(case, document, node, bounded["job_id"])
    case.assertNotEqual(second["resource_id"], first["resource_id"])
    _output(case, document, first["cache_fx_id"])
    plain = _pixels(case, document, SHOWN)
    case.assertTrue(any(pixel[3] for pixel in plain), "The default cache drew no particle")
    _output(case, document, second["cache_fx_id"])
    case.assertEqual(_pixels(case, document, SHOWN), plain)
    _close_worker(case)


@acceptance_case
def particles_bake_bounds_that_exclude_the_particles_capture_none(case: NativeAcceptance) -> None:
    """Bounds that no particle reaches give a cache that draws nothing (W7CL-48).

    The bake does not fail: it completes with no sprite in any frame and says so (`draws` is 0),
    the package is a valid cache whose frames all list as ok and whose summary names the bounds,
    and a replace of the node by it renders no pixel where the default cache rendered some.
    """
    document, node, _artwork = _ready(case)
    plain = _bake(case, document, node)
    case.assertGreater(plain["particle_cache"]["draws"], 0)
    first = _replaced(case, document, node, plain["job_id"])
    _output(case, document, first["cache_fx_id"])
    case.assertTrue(any(pixel[3] for pixel in _pixels(case, document, SHOWN)))
    empty = _bake(case, document, node, bounds=ELSEWHERE)
    case.assertEqual(empty["particle_cache"]["draws"], 0)
    for frame, record in _frame_records(case, empty).items():
        case.assertEqual(record["draws"], [], frame)
    second = _replaced(case, document, node, empty["job_id"])
    full = {"document_id": document, "resource_id": second["resource_id"], "detail": "full"}
    summary = case.success("resource.list", full)["detail"]["summary"]
    case.assertEqual({entry["status"] for entry in summary["frames"]}, {"ok"})
    _same_rect(case, summary["capture"]["bounds"], ELSEWHERE)
    _output(case, document, second["cache_fx_id"])
    case.assertFalse(any(pixel[3] for pixel in _pixels(case, document, SHOWN)))
    _close_worker(case)


@acceptance_case
def particles_bake_refuses_bad_bounds(case: NativeAcceptance) -> None:
    """Bounds that are malformed, empty or too large start no job (W7CL-48).

    The input schema refuses a missing, an unknown or a non-numeric side, a coordinate beyond
    1,000,000 pixels and a bounds that is not an object. The handler refuses a rectangle with no
    area as INVALID_PARAMS (reason not_positive) and one over the native capture's limits, 16384
    pixels a side or 512 MiB of raster, as RESOURCE_LIMIT.
    """
    document, node, _artwork = _ready(case)
    base = {"fx_id": node, "width": SIZE, "height": SIZE, **RANGE}
    good = {"x0": 0, "y0": 0, "x1": 8, "y1": 8}
    malformed = (
        {"x0": 0, "y0": 0, "x1": 8},
        {**good, "z": 1},
        {**good, "x1": "8"},
        {**good, "x1": 2_000_000},
        [0, 0, 8, 8],
    )
    for bounds in malformed:
        with case.subTest(bounds=bounds):
            request = case.write_params(document, {**base, "bounds": bounds})
            case.schema_failure("particles.bake.submit", request)
    empty = ({**good, "x1": 0}, {**good, "y1": -8})
    for bounds in empty:
        with case.subTest(bounds=bounds):
            error = case.failure(
                "particles.bake.submit", case.write_params(document, {**base, "bounds": bounds})
            )
            case.assertEqual(error["code"], "INVALID_PARAMS", error)
            case.assertEqual(error["details"]["reason"], "not_positive", error)
    huge = (
        {"x0": -10000, "y0": -10, "x1": 10000, "y1": 10},
        {"x0": -8000, "y0": -8000, "x1": 8000, "y1": 8000},
    )
    for bounds in huge:
        with case.subTest(bounds=bounds):
            error = case.failure(
                "particles.bake.submit", case.write_params(document, {**base, "bounds": bounds})
            )
            case.assertEqual(error["code"], "RESOURCE_LIMIT", error)
            case.assertEqual(error["details"]["max_side_px"], 16384, error)
    case.assertEqual(case.success("job.list", {"kind": "particle_bake"})["total"], 0)
    _close_worker(case)
