"""Steps 5, 6 and 7 of the W7 effects journey: determinism, named failures, exclusions.

Step 5 renders the graded look twice (identical pixels, cap 0), saves it, reopens it and renders
again (identical once more); every job's `fx_provenance` carries each effect's type, native
version, replay class and seeds. Step 6 meets the failures that must never end in a completed
job: a resource file changed behind the worker (`dependency_changed`), a font the host lacks
(`missing_font`) and a deadline (`deadline_exceeded`, machine dependent). Step 7 checks the
exclusions: `mcp_fx_exclusions.py` passes, and an excluded `iwa_Bokeh` type and the 3D type
`STD_glbModelFx` are refused with the reason the document gives.
"""

from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_color_cases import _store
from mcp_finishing_cases import _artwork, _create
from mcp_fx_authoring_cases import _node, _output
from mcp_particles_cases import _parameters
from mcp_resource_fixtures import cube_text
from mcp_scene_access_cases import _project, open_scene, project_id
from mcp_w7_fx_journey_look import Look, node_of_type, reopen
from mcp_w7_journey_base import NOT_RUN_INSTALLED, Launch

if TYPE_CHECKING:
    from mcp_w7_journey_base import JourneyCase

LAST_FRAME = 5
REQUEST = {
    "profile": "rgba8-png",
    "start_frame": 0,
    "end_frame": LAST_FRAME,
    "width": 32,
    "height": 32,
}
PROVENANCE = ("fx_id", "type", "native_fx_version", "replay_class", "seeds")
NO_FAMILY = "GroundZero No Such Family"
DEADLINE_MS = 1500
EXCLUDED = ("STD_iwa_BokehFx", "STD_iwa_BokehRefFx", "STD_iwa_BokehAdvancedFx")
THREE_D = "STD_glbModelFx"
TABLE = Path(__file__).resolve().parent / "mcp_fx_exclusions.json"


def render(case: JourneyCase, document: str) -> tuple[dict[str, Any], list[str]]:
    """A PNG sequence job of the look: its finished record and the digests of its frames."""
    job = case.mutate("render.submit", document, **REQUEST)
    record = case.wait_job(job["job_id"])
    case.assertEqual(record["status"], "completed", record)
    artifacts = case.success("job.result", {"job_id": job["job_id"]})["artifacts"]
    case.assertEqual(len(artifacts), LAST_FRAME + 1)
    return record, [artifact["sha256"] for artifact in artifacts]


def provenance(case: JourneyCase, record: dict[str, Any], look: Look) -> None:
    """Every job names each effect's type, version, replay class and seeds."""
    rows = record["fx_provenance"]
    case.assertTrue(rows, "a job without fx_provenance")
    for row in rows:
        for key in PROVENANCE:
            case.assertIn(key, row, row)
        case.assertIsInstance(row["native_fx_version"], int)
    seeded = [row["seeds"] for row in rows if row["seeds"]]
    case.assertTrue(seeded, "no seeded effect recorded its seed")
    case.assertTrue(
        any(look.seeds["cel-edge-boil"] in row.values() for row in seeded), "the boil's seed"
    )


def twice_and_reopened(case: JourneyCase, look: Look) -> list[str]:
    """Render twice (equal), save and reopen, render again (equal); provenance on every job."""
    first, digests = render(case, look.document)
    second, again = render(case, look.document)
    case.assertEqual(again, digests, "two renders of one revision differ")
    restored = reopen(case, look.document, "look-reopen-two")
    look.document = restored
    third, reopened = render(case, restored)
    case.assertEqual(reopened, digests, "the reopened render differs")
    for record in (first, second, third):
        provenance(case, record, look)
    return [
        f"the graded look renders {len(digests)} frames twice with identical pixels, and again "
        "after a save and a reopen",
        "every job's fx_provenance lists each effect's type, native version, replay class and "
        "seeds (the boil's seed included)",
    ]


def changed_resource(case: JourneyCase, look: Look) -> str:
    """A LUT store copy changed behind the worker fails the render as `dependency_changed`."""
    resource = look.resources["lut"]
    stored = next(_store(case).glob(resource["sha256"] + "*"))
    stored.chmod(0o644)
    stored.write_bytes(cube_text(2))
    error = case.failure("render.submit", case.write_params(look.document, REQUEST))
    case.assertEqual(error["code"], "fx_preflight_failed", error)
    case.assertEqual(error["details"]["reason"], "dependency_changed")
    case.assertEqual(error["details"]["resource_id"], resource["resource_id"])
    return "a changed LUT file ends fx_preflight_failed (dependency_changed) before any job exists"


def missing_font(case: JourneyCase, look: Look) -> str:
    """A saved scene opened where its font is missing is diagnosed and cannot render."""
    text = node_of_type(case, look.document, "STD_iwa_TextFx")
    family = _parameters(case, look.document, text)["font"]["value"]["family"]
    saved = case.mutate("scene.save_copy", look.document, directory=str(case.workspace / "title"))
    package = Path(saved["package_directory"])
    (package / "assets").mkdir(exist_ok=True)
    scene = _project(package, case.inputs / "fontless", "Fontless", "drawings")
    scene.write_text(scene.read_text(encoding="utf-8").replace(family, NO_FAMILY), encoding="utf-8")
    opened = open_scene(case, case.worker, scene, project_id(case, case.worker, "Fontless"))
    restored = opened["document_id"]
    node = node_of_type(case, restored, "STD_iwa_TextFx")
    codes = [item["code"] for item in _node(case, restored, node)["diagnostics"]]
    case.assertEqual(codes, ["FONT_UNAVAILABLE"])
    request = {"kind": "sequence", "start_frame": 0, "end_frame": 0, "width": 32, "height": 32}
    report = case.success(
        "render.preflight", {"document_id": restored, "expected_revision": "0", **request}
    )
    case.assertFalse(report["ready"])
    check = next(item for item in report["checks"] if item["id"] == report["first_failure"])
    case.assertEqual(
        (check["code"], check["details"]["reason"]), ("fx_preflight_failed", "missing_font")
    )
    return (
        f"a scene whose font {family!r} is not installed opens, is diagnosed and refuses to "
        "render (missing_font)"
    )


def deadline(case: JourneyCase) -> str:
    """A slow render ends `deadline_exceeded` without artifacts (machine dependent)."""
    if case.through_sdk:
        return (
            "worker-only: --test-render-deadline-ms is never passed through the adapter; the "
            "deadline is proved in worker mode (machine dependent)"
        )
    if case.installed:
        return NOT_RUN_INSTALLED
    launch = Launch(
        media_tools=case.launch.media_tools,
        extra=("--test-render-deadline-ms", str(DEADLINE_MS)),
    )
    with case.private(launch):
        document, _target, artwork = _artwork(case)
        wrap = _create(case, document, "STD_lightWrapFx")
        for port in ("Source", "Background"):
            case.mutate("fx.connect", document, fx_id=wrap, port=port, source_fx_id=artwork)
        case.mutate("fx.parameter.set", document, fx_id=wrap, parameter="softness", value=20)
        _output(case, document, wrap)
        slow = {"start_frame": 0, "end_frame": 12, "width": 192, "height": 192}
        job = case.mutate("render.submit", document, **slow)
        ended = case.wait_job(job["job_id"])
        case.assertEqual(ended["status"], "deadline_exceeded", ended)
        case.assertIsNone(ended["failure"], ended)
        error = case.failure("job.result", {"job_id": job["job_id"]})
        case.assertEqual(error["code"], "artifacts_unavailable")
    return "a render past its deadline ends deadline_exceeded with no artifacts (machine dependent)"


def exclusions(case: JourneyCase, repository: Path | None) -> list[str]:
    """The exclusion table checks; excluded and 3D types are refused as the document says."""
    rows = {row["type"]: row for row in json.loads(TABLE.read_text(encoding="utf-8"))}
    proved = [_exclusion_script(case, repository)]
    document = case.create("Excluded")
    listed = {entry["type"] for entry in case.fx_catalog()["effects"]}
    for kind in (*EXCLUDED, THREE_D):
        row = rows[kind]
        case.assertIn(row["status"], {"excluded", "dropped"}, row)
        case.assertNotIn(kind, listed)
        error = case.refuse("fx.create", document, "UNSUPPORTED_FX", type=kind)
        case.assertEqual(error["details"]["type"], kind)
        proved.append(
            f"{kind} is refused (UNSUPPORTED_FX); the document says "
            f"{row['status']}: {row['reason']}"
        )
    return proved


def _exclusion_script(case: JourneyCase, repository: Path | None) -> str:
    """Run `mcp_fx_exclusions.py` against a checkout of the sources, when the run has one."""
    root = repository or Path(__file__).resolve().parent.parent
    if not (root / "toonz" / "sources").is_dir():
        return "mcp_fx_exclusions.py is run by the static layer (this run has no source checkout)"
    script = Path(__file__).resolve().parent / "mcp_fx_exclusions.py"
    done = subprocess.run(
        [sys.executable, str(script), "--root", str(root)],
        capture_output=True,
        text=True,
        timeout=120,
        check=False,
    )
    case.assertEqual(done.returncode, 0, done.stdout + done.stderr)
    return "mcp_fx_exclusions.py passes: every registered type is admitted or has its reason"


def failures(case: JourneyCase, look: Look) -> list[str]:
    """Step 6: the changed resource, the missing font and the deadline."""
    return [missing_font(case, look), changed_resource(case, look), deadline(case)]
