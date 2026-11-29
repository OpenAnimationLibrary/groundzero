import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";

// Live drawing writes through two SDK clients (contract w5-live-drawing, slices LD1 to LD4): each
// edit is one history step the agent undoes and redoes; a dry run changes nothing; a read taken
// before another client's edit is refused as stale.

const ART = "Live drawing art";
const PAINT = "Live drawing paint";
const DRAWING = { drawing_id: { number: 1, suffix: "" }, sharing: "all_exposures" };

function levelId(snapshot, name) {
  const found = snapshot.levels.find((item) => item.name === name);
  assert(found, `Missing native level ${name}`);
  return found.level_id;
}

function request(snapshot, name, fields) {
  return {
    instance_id: snapshot.instance_id,
    scene_epoch: snapshot.scene_epoch,
    operation_id: randomUUID(),
    expected_fingerprint: snapshot.document_fingerprint,
    level_id: levelId(snapshot, name),
    ...fields,
  };
}

function stroke() {
  const samples = Array.from({ length: 12 }, (_, index) => ({
    x: -30 + (60 * index) / 11,
    y: -60 + 3 * index,
    t_ms: 8 * index,
  }));
  const brush = {
    engine: "vector",
    style_id: 1,
    size: { min: 3, max: 3 },
    accuracy: 20,
    smooth: 0,
    pressure_sensitivity: false,
    break_sharp_angles: false,
    fluid_width: 0,
    cap: "round",
    join: "round",
    miter_limit: 4,
    paint_mode: "normal",
    draw_order: "over_all",
    auto_close: false,
    auto_fill: false,
    auto_group: false,
    art_layer: "off",
    fitting: { pixel_size: 1 },
  };
  return { ...DRAWING, brush, samples, pressure_input: "none", assistance: { mode: "off" } };
}

// Each edit in turn, on the drawing the previous ones left: A, then the group of B, C, D with B
// and C grouped inside it; the brush adds E on top.
const EDITS = [
  [
    "live.vector.fill",
    ART,
    { ...DRAWING, coordinate_space: "drawing_native", style_id: 2, x: 0, y: 0 },
  ],
  ["live.brush.stroke", ART, stroke()],
  [
    "live.raster.patch",
    PAINT,
    {
      ...DRAWING,
      coordinate_space: "raster_pixels_lower_left",
      x: 1,
      y: 1,
      width: 1,
      height: 1,
      pixels: [{ r: 200, g: 0, b: 0, a: 255 }],
    },
  ],
  ["live.palette.update_style", ART, { style_id: 2, color: { r: 10, g: 200, b: 10, a: 255 } }],
  ["live.vector.order.move", ART, { ...DRAWING, first_index: 1, count: 3, before_index: 0 }],
  ["live.vector.group.remove", ART, { ...DRAWING, first_index: 0 }],
  ["live.vector.group.create", ART, { ...DRAWING, first_index: 2, count: 2 }],
];

/** Apply, undo and redo every live drawing write; refuse a stale read; a dry run changes nothing.
 *
 * Args:
 *   io: phase, inspect, success, failure and roundTrip helpers bound to the report.
 *   first: The SDK client that edits.
 *   second: The SDK client whose read goes stale.
 */
export async function drawingJourney(io, first, second) {
  const dry = await io.inspect(first);
  const preview = await io.success(
    first,
    "live.vector.fill",
    request(dry, ART, { ...EDITS[0][2], dry_run: true }),
  );
  assert.equal(preview.changed, false);
  assert.equal(preview.history.entries_added, 0);
  const stale = await io.inspect(second);
  for (const [tool, name, fields] of EDITS) {
    const before = await io.inspect(first);
    const result = await io.success(first, tool, request(before, name, fields));
    assert.equal(result.changed, true, `${tool} changed nothing`);
    assert.equal(result.history.entries_added, 1);
    assert.match(result.history.entry_id, /^[0-9a-f-]{36}$/);
    assert(Buffer.byteLength(JSON.stringify(result)) <= 4096, `${tool} result over 4096 bytes`);
    await io.roundTrip(first, tool, before, result);
  }
  // Every write refuses the read the second client made before the edits. Each refusal names
  // its tool literally, so the matrix check counts it as that tool's negative test.
  const refused = new Map(
    EDITS.map(([tool, name, fields]) => [tool, request(stale, name, fields)]),
  );
  const target = "stale_target";
  await io.failure(second, "live.vector.fill", refused.get("live.vector.fill"), target);
  await io.failure(second, "live.brush.stroke", refused.get("live.brush.stroke"), target);
  await io.failure(second, "live.raster.patch", refused.get("live.raster.patch"), target);
  await io.failure(
    second,
    "live.palette.update_style",
    refused.get("live.palette.update_style"),
    target,
  );
  await io.failure(second, "live.vector.order.move", refused.get("live.vector.order.move"), target);
  await io.failure(
    second,
    "live.vector.group.remove",
    refused.get("live.vector.group.remove"),
    target,
  );
  await io.failure(
    second,
    "live.vector.group.create",
    refused.get("live.vector.group.create"),
    target,
  );
}
