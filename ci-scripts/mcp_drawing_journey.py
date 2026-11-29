"""Journey W5: draw, paint, link, animate, save, reopen and render one character scene (DRW-22).

One scripted journey through the detached worker, run once with the raw worker and once through
the MCP SDK client and the adapter, each on its own fresh workspace:

- a character drawn in a vector level: outlines (`vector.shape.add`, `brush.stroke`), a body
  ring filled around an unfilled hole, text, and nested groups (the eyes in the head group)
  filled after nesting;
- a Toonz raster background painted with `raster.patch` and a stroke of a brush preset
  (`brush.preset.apply`, `brush.stroke.raster`);
- a studio palette linked into the character's palette (a linked style refuses keys), one style
  animated with keys, and the body ring repainted with a linear gradient set from its region's
  handles (`palette.create_style` kind `linear_gradient`, `palette.gradient.set`);
- one pencil scan vectorized as a conversion job and published as a vector level;
- the scene saved, reopened in a new worker process and compared with what it was: editable
  structure (levels, drawings, groups, strokes, palette, links, keys), native pixels of the
  raster drawing, and the renders of `render.preview` and `render.submit` (`profile`), with
  each part checked at its pixel (the hole shows the grass, the eye changes colour);
- an unsupported font, format, style and brush, each refused or reported by name;
- a conversion job and a cleanup job cancelled on the reopened scene (their helpers carry the
  test fault `convert-hang`, so each is still running when it is cancelled), with the document,
  the saved package and the scans unchanged;
- in the `live` mode, the packaged editor draws one fill and one stroke on the saved character
  drawing (`mcp_drawing_journey_live.py`), each undone, redone and compared with the detached
  tools.

A step the later steps do not need (the gradient, each unsupported kind, the cancellations) fails
on its own and the journey goes on; the report lists every failure. Through the SDK client every
session starts with `core` and enables only the toolsets a step's calls need
(`tools/mcp/fixtures/native-client.mjs`); the report records them per step and the journey fails
if a session enabled every toolset. The live session lists `core,brushes,vector` only.

Usage: python3 ci-scripts/mcp_drawing_journey.py --executable APP --node NODE
    --adapter TOOLS_MCP_DIR --output DIR
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import sys
import time
import traceback
from collections.abc import Callable, Generator
from contextlib import contextmanager
from pathlib import Path
from typing import Any

from mcp_brush_preset_cases import TOONZ_FIELDS, preset_file
from mcp_conversion_cases import CENTERLINE
from mcp_drawing_journey_live import live_edits, live_journey
from mcp_png import Pixel, decode_png
from mcp_scan_cleanup_cases import SETTINGS as CLEANUP_SETTINGS
from mcp_scan_cleanup_cases import scan as cleanup_page
from mcp_shot import Canvas, write_art
from mcp_worker import SDK_CLIENT, Worker
from run_harness_tests import annotation

MODES = ("worker", "sdk", "live")
INSTALLED_HELP = (
    "the application is an installed release build, which refuses the test options of the "
    "acceptance suite: the steps that need one are left out and say so"
)
NOT_RUN_INSTALLED = (
    "not run on the installed build: the step needs a test fault that the shipped worker refuses"
)
DRAWING = {"number": 1, "suffix": ""}
SIZE, DPI, FRAMES = 128, 120, 12
# 120 DPI over Stage::inch (53.333 units): 2.25 camera pixels per drawing unit, origin centred.
UNIT = 2.25
SPACE = {"coordinate_space": "drawing_native", "sharing": "all_exposures"}
STUDIO_PATH = "Global Palettes/Courier.tpl"
STUDIO_ID = "1700000002_2222222222222222222"
# Studio palette styles as (name, native tag and colour); studio palettes load solid styles only.
STUDIO_STYLES = [
    ("color_0", "3 255 255 255 0"),
    ("Ink", "3 20 20 30 255"),
    ("Skin", "3 250 210 170 255"),
]
INK, SKIN, EYE = (20, 20, 30, 255), (250, 210, 170, 255), (40, 90, 200, 255)
SKY = {"r": 120, "g": 180, "b": 240, "a": 255}
GRASS = {"r": 60, "g": 160, "b": 70, "a": 255}
HORIZON = {"r": 20, "g": 70, "b": 30, "a": 255}
EYE_LATE = {"r": 230, "g": 40, "b": 40, "a": 255}
COAT = {"r": 200, "g": 140, "b": 60, "a": 255}
GRADIENT_MAIN = {"r": 250, "g": 120, "b": 20, "a": 255}
GRADIENT_POINT = {"r": 120, "g": 20, "b": 160, "a": 255}
MISSING_FONT = "Journey Missing Sans"
MYPAINT_PRESET, MYPAINT_BRUSH = "Wet ink", "journey-wet.myb"
HORIZON_PRESET = "Horizon pen"
SCAN, CLEANUP_SCAN = "scans/head.png", "scans/page.png"
PAPER: Pixel = (250, 248, 240, 255)
PENCIL: Pixel = (40, 40, 48, 255)
FONT_FAMILIES = ("Arial", "DejaVu Sans", "Liberation Sans")
# Points of the character in drawing units: body ring around a hole, head, two eyes.
BODY, BELLY, HEAD = (0.0, -12.0), (0.0, -12.0), (0.0, 10.0)
EYES = ((-3.0, 12.0), (3.0, 12.0))
RING_POINT = (9.5, -12.0)


class JourneyError(AssertionError):
    """A journey step whose evidence differs from what the step requires."""


def require(condition: bool, message: str) -> None:
    """Fail the running step with an actionable message."""
    if not condition:
        raise JourneyError(message)


def camera_pixel(x: float, y: float) -> tuple[int, int]:
    """The rendered pixel (column, row from the top) of a drawing point."""
    return round(SIZE / 2 + x * UNIT), round(SIZE / 2 - y * UNIT)


def rgba_dict(color: tuple[int, int, int, int]) -> dict[str, int]:
    return dict(zip("rgba", color, strict=True))


def census_toolsets(scripts: Path) -> dict[str, str]:
    """The toolset of every worker tool, as the SDK fixture reads it."""
    census = json.loads((scripts / "mcp_census.json").read_text(encoding="utf-8"))
    return {
        name: entry["toolset"]
        for name, entry in census["tools"].items()
        if entry.get("origin") == "worker"
    }


class Session:
    """One worker (raw or through the SDK client) with revisions, receipts and a call log."""

    def __init__(self, journey: Journey, label: str) -> None:
        self.journey = journey
        self.label = label
        self.revisions: dict[str, str] = {}
        self.operations = 0
        self.worker = Worker(
            journey.executable,
            journey.workspace,
            journey.inputs,
            journey.output / f"{label}.stderr.log",
            shared_roots=journey.shared_roots,
        )
        journey.session = self

    def call(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        """Send one call and record its toolset under the running step."""
        self.journey.record_call(method)
        return self.worker.call(method, params)

    def read(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        """Require a successful result."""
        response = self.call(method, params)
        require("error" not in response, f"{method} failed: {response.get('error')}")
        result = response["result"]
        require(isinstance(result, dict), f"{method} returned a nonobject result")
        return result

    def params(self, document: str | None, params: dict[str, Any]) -> dict[str, Any]:
        """Attach a unique receipt and the document's current revision."""
        self.operations += 1
        result = {**params, "operation_id": f"journey-{self.label}-{self.operations}"}
        if document is not None:
            result.update(document_id=document, expected_revision=self.revisions[document])
        return result

    def write(self, method: str, document: str | None, **params: Any) -> dict[str, Any]:
        """Apply a write and keep the revision it returned."""
        result = self.read(method, self.params(document, params))
        if "document_id" in result and isinstance(result.get("revision"), str):
            self.revisions[result["document_id"]] = result["revision"]
        return result

    def refuse(self, method: str, document: str | None, code: str, **params: Any) -> dict:
        """Require a structured refusal with `code` that leaves the revision as it was."""
        before = self.revisions.get(document) if document else None
        response = self.call(method, self.params(document, params))
        if "error" not in response and document is not None:
            self.revisions[document] = response["result"].get("revision", before)
        require("error" in response, f"{method} succeeded where {code} was required")
        error = response["error"]
        require(error.get("code") == code, f"{method}: expected {code}, got {error}")
        if document is not None:
            summary = self.read("scene.summary", {"document_id": document})
            require(summary["revision"] == before, f"{method} refusal moved the revision")
        return error

    def wait(self, job: str, deadline: float = 240) -> dict[str, Any]:
        """Poll a job to a terminal state."""
        stop = time.monotonic() + deadline
        while time.monotonic() < stop:
            status = self.read("job.status", {"job_id": job})
            if status["status"] in {"completed", "failed", "canceled", "deadline_exceeded"}:
                return status
            time.sleep(0.1)
        raise JourneyError(f"Job {job} did not end within {deadline} s")

    def artifact(self, item: dict[str, Any], name: str) -> list[Pixel]:
        """Read a PNG artifact, check its receipt and keep it under previews/."""
        result = self.read("artifact.read", {"artifact_id": item["artifact_id"]})
        data = base64.b64decode(result["image"]["data"], validate=True)
        require(hashlib.sha256(data).hexdigest() == item["sha256"], "artifact checksum differs")
        width, height, pixels = decode_png(data)
        require((width, height) == (SIZE, SIZE), f"artifact {name} is {width}x{height}")
        (self.journey.output / "previews" / f"{name}.png").write_bytes(data)
        return pixels

    def toolsets(self) -> list[str] | None:
        """The toolsets the SDK session has enabled, or None for the raw worker."""
        if self.journey.mode != "sdk":
            return None
        listed = self.read("toolsets.list", {})
        return sorted(row["name"] for row in listed["toolsets"] if row["enabled"])

    def close(self) -> None:
        """Stop the worker and require a clean exit."""
        if self.journey.session is self:
            self.journey.session = None
        self.worker.close()
        code = self.worker.process.returncode
        require(code == 0, f"{self.label} exited with {code}; see {self.label}.stderr.log")


class Journey:
    """The run of one mode: its folders, sessions, steps and report."""

    def __init__(self, arguments: argparse.Namespace, mode: str) -> None:
        self.mode = mode
        self.output = arguments.output / mode
        for name in ("workspace", "inputs", "previews", "studio", "brush-presets"):
            (self.output / name).mkdir(parents=True)
        self.workspace = self.output / "workspace"
        self.inputs = self.output / "inputs"
        self.shared_roots = {
            "studio_palettes": self.output / "studio",
            "brush_presets": self.output / "brush-presets",
        }
        native = arguments.executable
        if mode == "sdk":
            os.environ["GROUNDZERO_NATIVE_EXECUTABLE"] = str(native)
            os.environ["PATH"] = f"{arguments.node.parent}:{os.environ['PATH']}"
            self.executable = arguments.adapter / "fixtures" / SDK_CLIENT
        else:
            self.executable = native
        self.toolset_of = census_toolsets(Path(__file__).resolve().parent)
        self.steps: list[dict[str, Any]] = []
        self.report: dict[str, Any] = {"mode": mode, "status": "running", "steps": self.steps}
        self.facts: dict[str, Any] = {}
        self.failures: list[str] = []
        self.recording: dict[str, Any] | None = None
        self.session: Session | None = None

    def record_call(self, method: str) -> None:
        """Count a call and its toolset under the running step."""
        if self.recording is None:
            return
        self.recording["calls"] += 1
        self.recording["toolsets"].add(self.toolset_of.get(method, "adapter"))

    @contextmanager
    def step(self, name: str) -> Generator[dict[str, Any]]:
        """Record one step: its calls, toolsets, proofs and the SDK session's enabled toolsets."""
        record: dict[str, Any] = {"step": name, "calls": 0, "toolsets": set(), "proved": []}
        self.steps.append(record)
        self.recording = record
        started = time.monotonic()
        yield record
        record["seconds"] = round(time.monotonic() - started, 2)
        used = record["toolsets"] - {"adapter"}
        self.recording = None
        enabled = self.session.toolsets() if self.session else None
        record["toolsets"] = sorted(used)
        if enabled is None:
            return
        record["enabled_toolsets"] = enabled
        every = set(self.toolset_of.values())
        require(used <= set(enabled) | {"core"}, f"{name}: a needed toolset is not enabled")
        require(not every <= set(enabled), f"{name}: the session enabled every toolset")

    def independent(self, name: str, action: Callable[[], str]) -> bool:
        """Run a step the later steps do not need: a failure is recorded and the journey goes on.

        Returns:
            Whether the step passed.
        """
        try:
            with self.step(name) as record:
                record["proved"].append(action())
        except Exception as error:
            message = f"{type(error).__name__}: {error}"
            self.recording = None
            self.steps[-1]["failed"] = message
            self.failures.append(f"{name}: {message}")
            if isinstance(self.steps[-1]["toolsets"], set):
                self.steps[-1]["toolsets"] = sorted(self.steps[-1]["toolsets"])
            return False
        return True


def studio_text() -> bytes:
    """The studio palette file: each style carries its global name (`-<palette id>-<index>`)."""
    body = "".join(
        f'<style>"|-{STUDIO_ID}-{index}" "{name}" {data}</style>'
        for index, (name, data) in enumerate(STUDIO_STYLES)
    )
    return (
        f'<palette name="{STUDIO_ID}">\n<version>71 0</version><styles>{body}</styles>'
        "<stylepages><page><name>colors</name><indices>0 1 2</indices></page></stylepages>"
        "</palette>\n"
    ).encode()


def horizon_preset() -> tuple[tuple[str, str], ...]:
    """The Toonz raster preset of the brush tests, renamed, drawn over all and not alpha-locked."""
    changed = {"Name": f'"{HORIZON_PRESET}"', "Draw_Order": "0 ", "Modifier_LockAlpha": "0 "}
    return tuple((tag, changed.get(tag, value)) for tag, value in TOONZ_FIELDS)


def mypaint_preset() -> str:
    """A full-colour preset that names a MyPaint brush the library does not hold."""
    fields: list[tuple[str, str]] = []
    for tag, value in TOONZ_FIELDS:
        if tag == "HasMyPaint":
            continue
        fields.append((tag, f'"{MYPAINT_PRESET}"' if tag == "Name" else value))
        if tag == "StyleInfoVersion":
            fields += [("HasMyPaint", "1 "), ("MyPaintPath", f'"{MYPAINT_BRUSH}" ')]
    return preset_file("1 19", tuple(fields))


def write_inputs(journey: Journey) -> None:
    """The studio palette, the brush preset files and the unsupported files the journey uses."""
    studio = journey.shared_roots["studio_palettes"] / STUDIO_PATH
    studio.parent.mkdir(parents=True)
    studio.write_bytes(studio_text())
    presets = journey.shared_roots["brush_presets"]
    (presets / "brush_toonzraster.txt").write_text(preset_file("1 19", horizon_preset()))
    (presets / "brush_raster.txt").write_text(mypaint_preset())
    (journey.inputs / "scans").mkdir()
    write_art(journey.inputs / SCAN, scan_art())
    (journey.inputs / CLEANUP_SCAN).write_bytes(cleanup_page())
    formats = journey.inputs / "formats"
    formats.mkdir()
    # A Photoshop large document (version 2): named as psd and refused, as intake reads PSD only.
    large = b"8BPS\x00\x02" + bytes(6) + b"\x00\x03\x00\x00\x00\x04\x00\x00\x00\x04\x00\x08\x00\x03"
    (formats / "layers.png").write_bytes(large)


def create_scene(session: Session) -> str:
    """A 128-pixel square camera at 120 DPI and 24 frames per second."""
    created = session.write(
        "scene.create",
        None,
        name="Courier",
        width_px=SIZE,
        height_px=SIZE,
        width_in=SIZE / DPI,
        height_in=SIZE / DPI,
        frame_rate=24,
    )
    return created["document_id"]


def studio_revision(journey: Journey) -> str:
    path = journey.shared_roots["studio_palettes"] / STUDIO_PATH
    return "sha256:" + hashlib.sha256(path.read_bytes()).hexdigest()


def link_studio_palette(session: Session, document: str) -> dict[str, Any]:
    """A vector level whose palette takes the studio palette's styles, linked."""
    level = session.write("level.create", document, name="Courier", format="vector")["level_id"]
    target = {"level_id": level, "drawing_id": DRAWING}
    session.write("drawing.create", document, **target, format="vector")
    source = {
        "root": "studio_palettes",
        "path": STUDIO_PATH,
        "expected_file_revision": studio_revision(session.journey),
    }
    loaded = session.write(
        "palette.studio.load", document, level_id=level, source=source, mode="merge", link="on"
    )
    styles = {row["source_style_id"]: row["style_id"] for row in loaded["style_map"]}
    require(sorted(styles) == [1, 2], f"studio styles mapped: {loaded['style_map']}")
    links = session.read(
        "palette.links",
        {
            "document_id": document,
            "expected_revision": session.revisions[document],
            "level_id": level,
        },
    )
    require(links["linked_style_count"] == 2, f"linked styles: {links['linked_style_count']}")
    eye = session.write(
        "palette.create_style", document, level_id=level, name="Eye", color=rgba_dict(EYE)
    )["style_id"]
    return {**target, "ink": styles[1], "skin": styles[2], "eye": eye}


def ellipse(center: tuple[float, float], radius_x: float, radius_y: float) -> dict[str, Any]:
    x, y = center
    return {
        "kind": "ellipse",
        "center": {"x": x, "y": y},
        "radius_x": radius_x,
        "radius_y": radius_y,
        "rotation_degrees": 0,
    }


def outline(
    session: Session,
    document: str,
    art: dict[str, Any],
    shape: dict,
    paint: int | None = None,
    drawing: dict[str, Any] = DRAWING,
) -> int:
    """Add one closed Line Art outline in the linked ink; return its stroke index.

    With `paint` the shape is its own group, filled with that style as it is added; the fill
    covers what lies under it, so the write quotes its dry run's plan and accepts that.
    """
    request = {
        "level_id": art["level_id"],
        "drawing_id": drawing,
        "sharing": "all_exposures",
        "shape": shape,
        "role": "line_art",
        "radius": 0.5,
        "style_id": art["ink"],
        "outline": {"cap": "round", "join": "round", "miter_lower": 0, "miter_upper": 4},
        "winding": "counterclockwise",
        "auto_group": paint is not None,
        "fill_style_id": paint,
    }
    if paint is not None:
        planned = session.read(
            "vector.shape.add", session.params(document, {**request, "dry_run": True})
        )
        require(planned["plan"]["unrequested"] == ["newly_covered"], f"plan: {planned['plan']}")
        request.update(accept_losses=["newly_covered"], plan_digest=planned["plan_digest"])
    return session.write("vector.shape.add", document, **request)["stroke_index"]


def vector_brush(style: int) -> dict[str, Any]:
    return {
        "engine": "vector",
        "style_id": style,
        "size": {"min": 1, "max": 2},
        "accuracy": 20,
        "smooth": 0,
        "pressure_sensitivity": False,
        "break_sharp_angles": False,
        "fluid_width": 0,
        "cap": "round",
        "join": "round",
        "miter_limit": 4,
        "paint_mode": "normal",
        "draw_order": "over_all",
        "auto_close": False,
        "auto_fill": False,
        "auto_group": False,
        "art_layer": "off",
        "fitting": {"pixel_size": 1},
    }


def draw_arm(session: Session, document: str, art: dict[str, Any]) -> None:
    """An open arm stroke drawn with the vector brush engine."""
    samples = [
        {"x": 11.0 + 0.8 * index, "y": -10.0 + 0.6 * index, "t_ms": 8 * index}
        for index in range(14)
    ]
    drawn = session.write(
        "brush.stroke",
        document,
        level_id=art["level_id"],
        drawing_id=DRAWING,
        sharing="all_exposures",
        brush=vector_brush(art["ink"]),
        samples=samples,
        pressure_input="none",
        assistance={"mode": "off"},
    )
    added = drawn["vector"]["strokes_added"]
    require(len(added) == 1 and drawn["vector"]["stroke_count_after"] == 6, f"arm: {added}")


def fill(session: Session, document: str, art: dict, point: tuple, style: int) -> dict:
    return session.write(
        "vector.fill",
        document,
        level_id=art["level_id"],
        drawing_id=DRAWING,
        **SPACE,
        x=point[0],
        y=point[1],
        style_id=style,
    )


def regions_at(session: Session, document: str, art: dict, point: tuple) -> list[dict]:
    """The region rows that hold a point, innermost first, from one vector.regions read."""
    query = {
        "document_id": document,
        "expected_revision": session.revisions[document],
        "level_id": art["level_id"],
        "drawing_id": DRAWING,
        "query": "point",
        "point": {"x": point[0], "y": point[1]},
        "limit": 128,
    }
    found = session.read("vector.regions", query)
    rows = {row["region_id"]: row for row in found["regions"]}
    holding = found["point"]["containing_innermost_first"]
    require(holding and all(item in rows for item in holding), f"regions at {point}: {found}")
    return [rows[item] for item in holding]


def draw_outlines(session: Session, document: str, art: dict[str, Any]) -> list[int]:
    """Body ring (outer and inner outline), head, two eyes and a brushed arm."""
    indices = [
        outline(session, document, art, ellipse(BODY, 12, 10)),
        outline(session, document, art, ellipse(BELLY, 5, 4)),
        outline(session, document, art, ellipse(HEAD, 8, 8)),
        *(outline(session, document, art, ellipse(eye, 1.5, 1.5)) for eye in EYES),
    ]
    require(indices == [0, 1, 2, 3, 4], f"outline indices {indices}")
    draw_arm(session, document, art)
    return indices


def group_head(session: Session, document: str, art: dict[str, Any]) -> list[dict[str, Any]]:
    """Group the head with its eyes, then the eyes inside it: groups two levels deep."""
    target = {"level_id": art["level_id"], "drawing_id": DRAWING, "sharing": "all_exposures"}
    session.write("vector.group.create", document, **target, first_index=2, count=3)
    session.write("vector.group.create", document, **target, first_index=3, count=2, parent_depth=1)
    structure = session.read(
        "vector.structure",
        {"document_id": document, "level_id": art["level_id"], "drawing_id": DRAWING},
    )
    groups = structure["groups"]
    require(max(row["depth"] for row in groups) == 2, f"groups are not nested: {groups}")
    return groups


def paint_ring(session: Session, document: str, art: dict[str, Any]) -> None:
    """Fill the body ring; the belly inside it stays a hole (read while the groups are flat)."""
    art["coat"] = session.write(
        "palette.create_style", document, level_id=art["level_id"], name="Coat", color=COAT
    )["style_id"]
    fill(session, document, art, RING_POINT, art["coat"])
    hole, ring = regions_at(session, document, art, BELLY)[:2]
    require(ring["style_id"] == art["coat"], f"ring region is style {ring['style_id']}")
    require(hole["style_id"] == 0, f"the belly hole was painted: {hole}")
    require(hole["parent_region_id"] == ring["region_id"], "the hole is not inside the ring")


def restyled_box(result: dict[str, Any]) -> dict[str, float]:
    """The bounding box of the one region a fill restyled, from its plan."""
    restyled = result["plan"]["regions"]["restyled"]
    require(len(restyled) == 1, f"the fill restyled {len(restyled)} regions: {restyled}")
    return restyled[0]["bbox"]


def inside(box: dict[str, float], center: tuple[float, float], radius: float) -> bool:
    """Whether a box lies within a circle's bounding square (with a stroke's width spare)."""
    x, y = center
    spare = radius + 1
    return (
        box["x0"] >= x - spare
        and box["x1"] <= x + spare
        and box["y0"] >= y - spare
        and box["y1"] <= y + spare
    )


def paint_face(session: Session, document: str, art: dict[str, Any]) -> list[str]:
    """Fill the face in the head group, then each eye inside the group nested in it.

    Each fill's plan names the one region it restyled: the head's for the face, the eye's own
    for each eye (M56: before its fix, an eye's fill restyled the head's region).
    """
    face = restyled_box(fill(session, document, art, (HEAD[0], HEAD[1] - 4), art["skin"]))
    require(inside(face, HEAD, 8) and not inside(face, EYES[0], 1.5), f"face region: {face}")
    for eye in EYES:
        box = restyled_box(fill(session, document, art, eye, art["eye"]))
        require(inside(box, eye, 1.5), f"the fill at {eye} restyled the region {box}")
    return [
        "face fill restyled the head group's region only",
        "each eye fill restyled only the eye's region in the nested group",
    ]


def use_gradient(session: Session, document: str, art: dict[str, Any]) -> str:
    """Repaint the ring with a new linear gradient style and set it from the region's handles.

    The gradient is created with palette.create_style (amendment AM-DT-2-13).
    """
    gradient = session.write(
        "palette.create_style",
        document,
        level_id=art["level_id"],
        name="Coat gradient",
        kind="linear_gradient",
        color=GRADIENT_MAIN,
        colors=[{"index": 1, "color": GRADIENT_POINT}],
        params=[],
    )["style_id"]
    fill(session, document, art, RING_POINT, gradient)
    ring = regions_at(session, document, art, RING_POINT)[0]
    require(ring["style_id"] == gradient, f"ring region is style {ring['style_id']}")
    session.write(
        "palette.gradient.set",
        document,
        level_id=art["level_id"],
        style_id=gradient,
        target={"kind": "static"},
        param_policy="native_roundtrip",
        max_param_error=0.001,
        style_scope="all_users_of_style",
        geometry={
            "space": "region_handles_linear",
            "drawing_id": DRAWING,
            "region_id": ring["region_id"],
            "center": {"x": BODY[0], "y": BODY[1]},
            "head": {"x": BODY[0], "y": BODY[1] + 9},
        },
    )
    art["gradient"] = gradient
    return "a linear gradient created and set from the ring region's handles"


def font(session: Session) -> dict[str, Any]:
    """The first installed family of the text cases, at a size that fits under the body."""
    for family in FONT_FAMILIES:
        page = session.read("text.fonts", {"family_prefix": family, "offset": 0, "limit": 64})
        for item in page["families"]:
            if item["family"] != family:
                continue
            for style in ("Regular", "Book"):
                if style in item["styles"]:
                    return {"family": family, "style": style, "size_points": 10}
    raise JourneyError(f"none of {FONT_FAMILIES} is installed")


def write_text(session: Session, document: str, art: dict[str, Any]) -> dict[str, Any]:
    """Editable outline text appended to the character drawing as its own group."""
    art["font"] = font(session)
    written = session.write(
        "vector.text.create",
        document,
        level_id=art["level_id"],
        drawing_id=DRAWING,
        text="GZ",
        font=art["font"],
        baseline={"x": 13, "y": -26},
        style_id=art["ink"],
        placement="append_group",
    )
    return written


def animate_eye(session: Session, document: str, art: dict[str, Any]) -> list[dict[str, Any]]:
    """Key the eye style from blue at frame 0 to red at frame 10; a linked style refuses keys."""
    blue = rgba_dict(EYE)
    keys = [
        {
            "frame": 0,
            "value": {"kind": "solid", "color": blue},
            "timing": "linear",
            "color_space": "palette_rgb",
        },
        {
            "frame": 10,
            "value": {"kind": "solid", "color": EYE_LATE},
            "timing": "linear",
            "color_space": "palette_rgb",
        },
    ]
    linked = session.refuse(
        "palette.keys.set",
        document,
        "unsupported_style",
        level_id=art["level_id"],
        style_id=art["skin"],
        keys=keys,
    )
    require(linked["details"].get("reason") == "linked", f"linked style refusal: {linked}")
    session.write(
        "palette.keys.set", document, level_id=art["level_id"], style_id=art["eye"], keys=keys
    )
    samples = session.read(
        "palette.style.sample",
        {
            "document_id": document,
            "expected_revision": session.revisions[document],
            "level_id": art["level_id"],
            "style_ids": [art["eye"]],
            "frames": [0, 5, 10],
        },
    )["samples"]
    require(len({json.dumps(row, sort_keys=True) for row in samples}) == 3, "eye is not animated")
    return samples


def raster_style(session: Session, document: str, level: str, name: str, color: dict) -> int:
    created = session.write(
        "palette.create_style", document, level_id=level, name=name, color=color
    )
    return created["style_id"]


def patch(session: Session, document: str, target: dict, y: int, height: int, paint: int) -> None:
    """Paint a full-width band of the background with one paint style."""
    session.write(
        "raster.patch",
        document,
        **target,
        coordinate_space="raster_pixels_lower_left",
        sharing="all_exposures",
        x=0,
        y=y,
        width=SIZE,
        height=height,
        pixels=[{"ink": 0, "paint": paint, "tone": 255}] * (SIZE * height),
    )


def preset_brush(session: Session, document: str, level: str) -> dict[str, Any]:
    """Apply the Toonz raster preset to the background level; return the brush it gives."""
    listed = session.read("brush.preset.list", {"root": "brush_presets", "engine": "toonz_raster"})
    found = [row for row in listed["presets"] if row["name"] == HORIZON_PRESET]
    require(len(found) == 1, f"presets listed: {listed['presets']}")
    preset = found[0]
    applied = session.write(
        "brush.preset.apply",
        document,
        level_id=level,
        root="brush_presets",
        engine="toonz_raster",
        name=preset["name"],
        record_digest=preset["record_digest"],
        target={"kind": "create_style", "name": "Horizon", "color": HORIZON},
    )
    require(applied["action"] == "created", f"preset applied as {applied['action']}")
    return {"preset": preset["name"], "brush": applied["brush"], "style": applied["style_id"]}


def paint_background(session: Session, document: str) -> dict[str, Any]:
    """Sky over grass with raster.patch, a horizon painted with a brush preset."""
    level = session.write("level.create", document, name="Backdrop", format="toonzRaster")
    target = {"level_id": level["level_id"], "drawing_id": DRAWING}
    session.write(
        "drawing.create", document, **target, format="toonzRaster", width=SIZE, height=SIZE, dpi=DPI
    )
    sky = raster_style(session, document, target["level_id"], "Sky", SKY)
    grass = raster_style(session, document, target["level_id"], "Grass", GRASS)
    patch(session, document, target, SIZE // 2, SIZE // 2, sky)
    patch(session, document, target, 0, SIZE // 2, grass)
    applied = preset_brush(session, document, target["level_id"])
    line = [{"x": 2.0 + 2.0 * index, "y": SIZE / 2 + 0.5, "t_ms": 6 * index} for index in range(63)]
    stroke = session.write(
        "brush.stroke.raster",
        document,
        **target,
        sharing="all_exposures",
        brush=applied["brush"],
        samples=line,
        pressure_input="none",
        assistance={"mode": "off"},
    )
    require(stroke["raster"]["changed_pixels"] > 0, "the preset brush painted nothing")
    middle = session.read(
        "raster.read_pixels",
        {
            "document_id": document,
            **target,
            "coordinate_space": "raster_pixels_lower_left",
            "x": SIZE // 2,
            "y": SIZE // 2,
            "width": 1,
            "height": 1,
        },
    )["pixels"][0]
    require(middle.get("ink") == applied["style"], f"horizon pixel is {middle}: {stroke['raster']}")
    return {
        **target,
        "sky": sky,
        "grass": grass,
        "horizon": applied["style"],
        "preset": applied["preset"],
    }


def expose(session: Session, document: str, levels: list[tuple[str, str]]) -> None:
    """One column per level, in stacking order, every frame of the shot."""
    for name, level in levels:
        column = session.write("column.create", document, name=name)["column_id"]
        session.write(
            "column.expose",
            document,
            column_id=column,
            level_id=level,
            drawing_id=DRAWING,
            start_frame=0,
            length=FRAMES,
        )


# Handles and counters a session gives anew: document, level, column and object handles, the
# revision counters, and the in-memory stroke ids (`native_id`, renumbered by the PLI loader).
IDENTITIES = {
    "document_id",
    "level_id",
    "column_id",
    "object_id",
    "revision",
    "expected_revision",
    "geometry_revision",
    "native_id",
}


def strip(value: Any) -> Any:
    """A read with the identities a reopened document gives anew taken out."""
    if isinstance(value, dict):
        return {key: strip(item) for key, item in value.items() if key not in IDENTITIES}
    if isinstance(value, list):
        return [strip(item) for item in value]
    return value


def paged(session: Session, method: str, params: dict, key: str) -> list[Any]:
    rows: list[Any] = []
    offset: int | None = 0
    while offset is not None:
        page = session.read(method, {**params, "offset": offset, "limit": 128})
        rows.extend(page[key])
        offset = page.get("next_offset")
    return rows


def level_record(session: Session, document: str, row: dict[str, Any]) -> dict[str, Any]:
    """What the tools say about one level: drawing, palette, links, and vector structure."""
    base = {"document_id": document, "level_id": row["level_id"]}
    target = {**base, "drawing_id": DRAWING}
    record = {
        "level": strip(row),
        "drawing": strip(session.read("drawing.inspect", target)),
        "palette": strip(paged(session, "palette.inspect", base, "styles")),
    }
    if row.get("format") == "vector" or record["drawing"].get("format") == "vector":
        record["structure"] = strip(session.read("vector.structure", target))
        record["strokes"] = strip(paged(session, "vector.inspect", target, "strokes"))
        links = {**base, "expected_revision": session.revisions[document]}
        record["links"] = strip(session.read("palette.links", links))
    return record


def snapshot(session: Session, document: str) -> dict[str, Any]:
    """Editable structure of the scene, by level name, without per-document identities."""
    summary = session.read("scene.summary", {"document_id": document})
    return {
        "columns": strip(summary.get("columns")),
        "levels": {row["name"]: level_record(session, document, row) for row in summary["levels"]},
    }


def pixel_digest(pixels: list[Any]) -> str:
    return hashlib.sha256(json.dumps(pixels).encode()).hexdigest()


def preview(session: Session, document: str, frame: int, label: str) -> list[Pixel]:
    """One frame through render.preview; the document keeps its revision."""
    revision = session.revisions[document]
    job = session.write("render.preview", document, frame=frame, width=SIZE, height=SIZE)
    status = session.wait(job["job_id"])
    require(status["status"] == "completed", f"preview {label}: {status}")
    artifacts = session.read("job.result", {"job_id": job["job_id"]})["artifacts"]
    require(len(artifacts) == 1, f"preview {label} gave {len(artifacts)} artifacts")
    require(session.revisions[document] == revision, "a preview changed the document")
    return session.artifact(artifacts[0], label)


def render_sequence(session: Session, document: str, label: str) -> dict[int, str]:
    """Every frame through render.submit with the rgba8-png profile; digests by frame."""
    job = session.write(
        "render.submit",
        document,
        start_frame=0,
        end_frame=FRAMES - 1,
        width=SIZE,
        height=SIZE,
        profile="rgba8-png",
    )
    status = session.wait(job["job_id"])
    require(status["status"] == "completed", f"render {label}: {status}")
    artifacts = session.read("job.result", {"job_id": job["job_id"]})["artifacts"]
    require(len(artifacts) == FRAMES, f"render {label} gave {len(artifacts)} frames")
    return {
        item["frame"]: pixel_digest(session.artifact(item, f"{label}-{item['frame']:02d}"))
        for item in artifacts
    }


def at(pixels: list[Pixel], point: tuple[int, int]) -> Pixel:
    column, row = point
    return pixels[row * SIZE + column]


def rgba(color: dict[str, int]) -> Pixel:
    return (color["r"], color["g"], color["b"], color["a"])


def check_frame(pixels: list[Pixel], frame: int, gradient: bool) -> dict[str, Any]:
    """The rendered frame shows each part where it was drawn, the hole showing the grass."""
    eye = rgba_dict(EYE) if frame == 0 else EYE_LATE
    expected = {
        "sky": ((2, 2), rgba(SKY)),
        "grass": ((2, SIZE - 3), rgba(GRASS)),
        "belly hole": (camera_pixel(*BELLY), rgba(GRASS)),
        "face": (camera_pixel(HEAD[0], HEAD[1] - 4), SKIN),
        "eye": (camera_pixel(*EYES[0]), rgba(eye)),
    }
    seen = {name: at(pixels, point) for name, (point, _color) in expected.items()}
    for name, (point, color) in expected.items():
        require(tuple(seen[name]) == tuple(color), f"frame {frame} {name} at {point}: {seen[name]}")
    top = at(pixels, camera_pixel(0, -5))
    bottom = at(pixels, camera_pixel(0, -19))
    if gradient:
        require(top[3] == 255 and bottom[3] == 255, "the gradient ring is not opaque")
        require(top != bottom, f"the ring is not a gradient: {top} == {bottom}")
        require(rgba(GRASS) not in (top, bottom), "the ring shows the grass")
    else:
        require(top == bottom == rgba(COAT), f"the solid ring is {top}, {bottom}")
    return {name: list(value) for name, value in seen.items()} | {
        "ring_top": list(top),
        "ring_bottom": list(bottom),
    }


def compose(session: Session, journey: Journey) -> tuple[str, dict[str, Any]]:
    """Run the authoring steps of the journey; return the document and what they made."""
    with journey.step("create the scene and link the studio palette") as step:
        document = create_scene(session)
        art = link_studio_palette(session, document)
        step["proved"].append("studio styles Ink and Skin linked; palette.links reports both")
    with journey.step("draw outlines, fill the body around a hole, add text") as step:
        draw_outlines(session, document, art)
        paint_ring(session, document, art)
        text = write_text(session, document, art)
        step["proved"] += [
            "five shape outlines and one vector brush stroke",
            "ring painted around an unpainted hole inside it (vector.regions)",
            f"text 'GZ': {len(text['stroke_indices'])} outline strokes in {art['font']['family']}",
        ]
    journey.independent("use a gradient on the ring", lambda: use_gradient(session, document, art))
    with journey.step("nest the head's groups and fill inside them") as step:
        groups = group_head(session, document, art)
        step["proved"].append(f"nested groups: {len(groups)} rows, deepest 2 (eyes in the head)")
        step["proved"] += paint_face(session, document, art)
    with journey.step("paint the raster background with a patch and a brush preset") as step:
        background = paint_background(session, document)
        step["proved"].append(f"horizon painted with preset {background['preset']!r}")
    with journey.step("vectorize one scan") as step:
        vectorized = vectorize_scan(session, journey, document)
        step["proved"].append(
            f"conversion.vectorize job published as level 'Scan ink': {vectorized['strokes']} "
            "editable strokes"
        )
    with journey.step("animate the eye style") as step:
        animate_eye(session, document, art)
        expose(
            session, document, [("Backdrop", background["level_id"]), ("Courier", art["level_id"])]
        )
        step["proved"].append(
            "eye style sampled at frames 0, 5, 10: three colours; "
            "a linked style refuses keys (reason linked)"
        )
    journey.facts.update(art=art, background=background)
    return document, art | {"background": background}


def render_and_check(session: Session, journey: Journey, document: str, label: str) -> dict:
    """Previews of frames 0 and 10, checked by part, and the whole sequence's digests."""
    first = preview(session, document, 0, f"{label}-preview-00")
    last = preview(session, document, 10, f"{label}-preview-10")
    gradient = "gradient" in journey.facts["art"]
    return {
        "preview": {"0": check_frame(first, 0, gradient), "10": check_frame(last, 10, gradient)},
        "preview_digests": {"0": pixel_digest(first), "10": pixel_digest(last)},
        "sequence": render_sequence(session, document, label),
    }


def background_pixels(session: Session, document: str, target: dict[str, Any]) -> str:
    """The digest of every native pixel of the background drawing."""
    rows = []
    for y in range(0, SIZE, SIZE // 2):
        rows.extend(
            session.read(
                "raster.read_pixels",
                {
                    "document_id": document,
                    **target,
                    "coordinate_space": "raster_pixels_lower_left",
                    "x": 0,
                    "y": y,
                    "width": SIZE,
                    "height": SIZE // 2,
                },
            )["pixels"]
        )
    return pixel_digest(rows)


def first_level(session: Session, document: str, name: str) -> str:
    levels = session.read("scene.summary", {"document_id": document})["levels"]
    found = [row["level_id"] for row in levels if row["name"] == name]
    require(len(found) == 1, f"level {name!r} found {len(found)} times")
    return found[0]


def save_reopen_render(journey: Journey, session: Session, document: str) -> Session:
    """Save a package, reopen it in a new worker process and compare everything with before."""
    with journey.step("render before saving") as step:
        backdrop = {"level_id": journey.facts["background"]["level_id"], "drawing_id": DRAWING}
        before = {
            "structure": snapshot(session, document),
            "pixels": background_pixels(session, document, backdrop),
            "render": render_and_check(session, journey, document, "before"),
        }
        step["proved"].append("frames 0 and 10 show sky, grass, hole, face, eye, gradient")
    with journey.step("save, reopen in a new worker, compare and render") as step:
        saved = session.write(
            "scene.save_copy", document, directory=str(journey.workspace / "courier")
        )
        session.close()
        session = Session(journey, "reopened")
        opened = session.write("scene.open", None, path=saved["package_directory"])
        reopened = opened["document_id"]
        backdrop = {"level_id": first_level(session, reopened, "Backdrop"), "drawing_id": DRAWING}
        after = {
            "structure": snapshot(session, reopened),
            "pixels": background_pixels(session, reopened, backdrop),
            "render": render_and_check(session, journey, reopened, "after"),
        }
        for part in ("structure", "pixels", "render"):
            if after[part] != before[part]:
                (journey.output / f"{part}-before.json").write_text(json.dumps(before[part]))
                (journey.output / f"{part}-after.json").write_text(json.dumps(after[part]))
            require(after[part] == before[part], f"the reopened {part} differs from before")
        step["proved"] += [
            "editable structure equal after reopening (levels, groups, strokes, palette, links)",
            "native background pixels equal after reopening",
            f"render.preview and render.submit ({FRAMES} frames, rgba8-png) equal after reopening",
        ]
    journey.facts.update(package=saved["package_directory"], reopened=reopened)
    return session


def unsupported_font(session: Session, document: str, level: str, art: dict) -> str:
    missing = {**art["font"], "family": MISSING_FONT}
    error = session.refuse(
        "vector.text.create",
        document,
        "font_not_found",
        level_id=level,
        drawing_id={"number": 2, "suffix": ""},
        text="GZ",
        font=missing,
        baseline={"x": 0, "y": 0},
        style_id=art["ink"],
    )
    require(MISSING_FONT in json.dumps(error), f"the font is not named: {error}")
    return f"font: font_not_found names {MISSING_FONT!r}"


def unsupported_format(session: Session, journey: Journey, document: str) -> str:
    report = session.read(
        "intake.preflight",
        {
            "document_id": document,
            "source_directory": str(journey.inputs / "formats"),
            "file_names": ["layers.png"],
        },
    )
    row = report["files"][0]
    require((row["format"], row["status"]) == ("psd", "unsupported_format"), f"{row}")
    require(not report["importable"], "a Photoshop file was called importable")
    return "format: intake.preflight names layers.png as psd (a large document), unsupported_format"


def unsupported_style(session: Session, document: str, backdrop: str) -> str:
    """A vector-only style kind asked of the Toonz raster palette is refused by its name."""
    error = session.refuse(
        "palette.create_style",
        document,
        "unsupported_style",
        level_id=backdrop,
        name="Fur",
        kind="fur",
        color=HORIZON,
        colors=[],
        params=[],
    )
    details = error["details"]
    require(details.get("kind") == "fur", f"the style kind is not named: {error}")
    return f"style: kind fur on a Toonz raster palette refused, reason {details.get('reason')}"


def unsupported_brush(session: Session, document: str, backdrop: str) -> str:
    inspected = session.read(
        "brush.preset.inspect",
        {"root": "brush_presets", "engine": "fullcolor", "name": MYPAINT_PRESET},
    )
    missing = [row for row in inspected["resources"] if row["status"] != "available"]
    named = [(row["kind"], row["path"], row["status"]) for row in missing]
    require(named == [("mypaint_brush", MYPAINT_BRUSH, "missing")], f"resources: {named}")
    error = session.refuse(
        "brush.preset.apply",
        document,
        "unsupported_type",
        level_id=backdrop,
        root="brush_presets",
        engine="fullcolor",
        name=MYPAINT_PRESET,
        record_digest=inspected["record_digest"],
        target={"kind": "create_style", "name": "Wet", "color": HORIZON},
    )
    require(error["details"].get("engine") == "fullcolor", f"the engine is not named: {error}")
    return (
        f"brush: preset {MYPAINT_PRESET!r} names its missing MyPaint brush {MYPAINT_BRUSH!r}; "
        "applied to the Toonz raster level it is refused unsupported_type, engine fullcolor"
    )


def unsupported(journey: Journey, session: Session) -> None:
    """An unsupported font, format, style and brush, each refused or reported by name.

    Each is its own step: one that is not named does not hide the others.
    """
    document = journey.facts["reopened"]
    art = journey.facts["art"]
    level = first_level(session, document, "Courier")
    backdrop = first_level(session, document, "Backdrop")
    checks = {
        "font": lambda: unsupported_font(session, document, level, art),
        "format": lambda: unsupported_format(session, journey, document),
        "style": lambda: unsupported_style(session, document, backdrop),
        "brush": lambda: unsupported_brush(session, document, backdrop),
    }
    for kind, check in checks.items():
        journey.independent(f"report an unsupported {kind} by name", check)


def files_source(path: Path) -> dict[str, Any]:
    return {"kind": "files", "files": [{"path": str(path), "drawing": DRAWING}]}


def scan_art() -> Canvas:
    """A pencil scan of the character's head: a dark ring and two eyes on white paper."""
    art = Canvas(SIZE, SIZE)
    art.rectangle((0, 0, SIZE, SIZE), PAPER)
    art.ellipse((34, 24, 94, 84), PENCIL)
    art.ellipse((40, 30, 88, 78), PAPER)
    for x in (52, 72):
        art.ellipse((x - 4, 46, x + 4, 54), PENCIL)
    return art


def vectorize_scan(session: Session, journey: Journey, document: str) -> dict[str, Any]:
    """Vectorize the scan as a job and publish it as a new vector level."""
    source = {**files_source(journey.inputs / SCAN), "source_dpi": DPI}
    job = session.write(
        "conversion.vectorize",
        document,
        source=source,
        settings=CENTERLINE,
        on_drawing_failure="fail_job",
    )
    status = session.wait(job["job_id"])
    require(status["status"] == "completed", f"vectorize: {status}")
    level = session.write(
        "conversion.publish",
        document,
        job_id=job["job_id"],
        name="Scan ink",
        exposures="none",
        failed_drawings="refuse",
    )["level"]
    target = {"document_id": document, "level_id": level["level_id"], "drawing_id": DRAWING}
    drawing = session.read("drawing.inspect", target)
    strokes = paged(session, "vector.inspect", target, "strokes")
    require(
        level["format"] == "vector" and len(strokes) > 0, f"no strokes from the scan: {drawing}"
    )
    return {"strokes": len(strokes), "job": job["job_id"]}


def tree_digest(folder: Path) -> dict[str, str]:
    return {
        str(path.relative_to(folder)): hashlib.sha256(path.read_bytes()).hexdigest()
        for path in sorted(folder.rglob("*"))
        if path.is_file()
    }


def cancel_jobs(journey: Journey) -> list[str]:
    """Cancel a vectorize and a cleanup job on the reopened package; nothing changes.

    The conversion helpers of this worker carry the test fault `convert-hang`, so each job is
    still running when it is cancelled; the adapter passes the environment to its worker.
    """
    package = Path(journey.facts["package"])
    scan = journey.inputs / SCAN
    files_before = tree_digest(package)
    scans_before = tree_digest(journey.inputs / "scans")
    os.environ["GROUNDZERO_TEST_CHILD_FAULT"] = "convert-hang"
    try:
        session = Session(journey, "cancel")
    finally:
        del os.environ["GROUNDZERO_TEST_CHILD_FAULT"]
    document = session.write("scene.open", None, path=str(package))["document_id"]
    before = snapshot(session, document)
    requests = {
        "conversion.vectorize": {
            "source": {**files_source(scan), "source_dpi": DPI},
            "settings": CENTERLINE,
            "on_drawing_failure": "fail_job",
        },
        "cleanup.submit": {
            "source": files_source(journey.inputs / CLEANUP_SCAN),
            "settings": CLEANUP_SETTINGS,
            "on_drawing_failure": "continue",
        },
    }
    proved = []
    for tool, request in requests.items():
        job = session.write(tool, document, **request)
        session.read("job.cancel", session.params(None, {"job_id": job["job_id"]}))
        status = session.wait(job["job_id"])
        require(status["status"] == "canceled", f"{tool} ended {status['status']}")
        session.refuse(
            "conversion.publish",
            document,
            "result_unavailable",
            job_id=job["job_id"],
            name="Never",
            exposures="none",
            failed_drawings="refuse",
        )
        proved.append(f"{tool}: canceled; publish refused result_unavailable")
    require(snapshot(session, document) == before, "a cancelled job changed the document")
    session.close()
    require(tree_digest(package) == files_before, "a cancelled job changed the saved package")
    require(tree_digest(journey.inputs / "scans") == scans_before, "a job changed the scans")
    return [*proved, "document, saved package and scans unchanged"]


def cancel_step(journey: Journey, installed: bool) -> None:
    """Cancel the jobs, or on an installed build say the step is left out.

    The jobs hang through a test fault of the worker, which the shipped worker refuses.
    """
    name = "cancel a conversion and a cleanup job"
    if installed:
        with journey.step(name) as step:
            step["proved"].append(NOT_RUN_INSTALLED)
        return
    journey.independent(name, lambda: "; ".join(cancel_jobs(journey)))


def run_mode(arguments: argparse.Namespace, mode: str) -> dict[str, Any]:
    """Run the whole journey in one mode; the report keeps every step and every failure."""
    journey = Journey(arguments, mode)
    write_inputs(journey)
    try:
        session = Session(journey, "author")
        document, _art = compose(session, journey)
        session = save_reopen_render(journey, session, document)
        unsupported(journey, session)
        session.close()
        cancel_step(journey, arguments.installed)
    except Exception as error:
        message = f"{type(error).__name__}: {error}"
        if journey.recording is not None:
            journey.recording["failed"] = message
        journey.failures.append(message)
        journey.report["traceback"] = traceback.format_exc()
    finally:
        try:
            if journey.session is not None:
                journey.session.close()
        except Exception as error:
            journey.failures.append(f"closing the worker: {error}")
    for step in journey.steps:
        if isinstance(step["toolsets"], set):
            step["toolsets"] = sorted(step["toolsets"])
    for failure in journey.failures:
        annotation(f"Drawing journey ({mode})", failure)
    journey.report.update(
        status="failed" if journey.failures else "passed",
        failures=journey.failures,
        package=journey.facts.get("package"),
        styles={key: journey.facts["art"][key] for key in ("ink", "skin")}
        if "art" in journey.facts
        else None,
    )
    return journey.report


def run_live(arguments: argparse.Namespace, worker: dict[str, Any] | None) -> dict[str, Any]:
    """Draw on the worker mode's saved scene in the live editor (mcp_drawing_journey_live)."""
    output = arguments.output / "live"
    output.mkdir()
    report: dict[str, Any] = {"mode": "live", "proved": []}
    paths = {
        "executable": arguments.executable,
        "node": arguments.node,
        "adapter": arguments.adapter,
    }
    try:
        require(bool(worker and worker.get("package")), "the worker mode saved no package")
        assert worker is not None
        styles = worker["styles"]
        edits = live_edits(styles["ink"], styles["skin"], vector_brush(styles["ink"]))
        report["proved"] = live_journey(paths, Path(worker["package"]), output, edits)
        report["status"] = "passed"
    except Exception as error:
        report.update(status="failed", failures=[f"{type(error).__name__}: {error}"])
        report["traceback"] = traceback.format_exc()
        annotation("Drawing journey (live)", report["failures"][0])
    return report


def parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    for option in ("executable", "node", "adapter", "output"):
        parser.add_argument(f"--{option}", type=Path, required=True)
    parser.add_argument("--modes", default=",".join(MODES))
    parser.add_argument("--installed", action="store_true", help=INSTALLED_HELP)
    arguments = parser.parse_args()
    for option in ("executable", "node", "adapter"):
        setattr(arguments, option, getattr(arguments, option).resolve(strict=True))
    arguments.output = arguments.output.resolve()
    arguments.output.mkdir(parents=True, exist_ok=False)
    return arguments


def main() -> int:
    """Run the journey in each mode and write report.json; exit 0 only if every mode passed."""
    arguments = parse_arguments()
    modes = [mode for mode in arguments.modes.split(",") if mode]
    require(bool(modes) and set(modes) <= set(MODES), f"unknown modes {modes}")
    # A packaged copy must run on its own libraries: no loader or Qt overrides reach it.
    for key in [key for key in os.environ if key.startswith(("DYLD_", "QT_"))]:
        del os.environ[key]
    executable = arguments.executable
    report: dict[str, Any] = {
        "journey": "w5-drawing",
        "executable": str(executable),
        "executable_sha256": hashlib.sha256(executable.read_bytes()).hexdigest(),
        "bundled_stuff": (executable.parents[1] / "portablestuff").is_dir()
        or (executable.parents[2] / "portablestuff").is_dir(),
        "modes": {},
    }
    for mode in modes:
        if mode == "live":
            report["modes"][mode] = run_live(arguments, report["modes"].get("worker"))
        else:
            report["modes"][mode] = run_mode(arguments, mode)
    # A run is judged by the modes it was asked for: all three by default.
    passed = all(item["status"] == "passed" for item in report["modes"].values())
    report["status"] = "passed" if passed else "failed"
    (arguments.output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps({"status": report["status"], "report": str(arguments.output / "report.json")}))
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
