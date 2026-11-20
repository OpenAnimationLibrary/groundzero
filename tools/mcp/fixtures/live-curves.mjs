import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";

// Live curves, slice S7 of the W4 live sheet contract, through two real SDK clients on the y
// channel of the live fixture's peg: each tool is one history entry, a retry returns the stored
// receipt and a changed retry conflicts, a person's key since the read is stale, and an open
// modal dialog refuses before any change. A cycle leaves the scene outside the qualified read
// profile at this base, so the journey's cycle is undone by the agent before any further read.
// Slice S7b: the same tools on the value channel of the journey scene's "Live keyed blur" (an
// effect channel, fx_id): one entry naming the effect, the detached bounds, a stale read after
// the person's key, set_cycle refused for an effect, and the journey's keys removed again.
// `io` carries the journey's helpers (live-client.mjs journeyHelpers).

const PEG = "Live fixture peg";
const BLUR = "Live keyed blur";
const BLUR_VALUE = { channel: "value", unit: "native_fxLength" };

function pegOf(snapshot) {
  const peg = snapshot.stage_objects.find((item) => item.name === PEG);
  assert(peg, `The object ${PEG} is missing from live.inspect`);
  return peg.object_id;
}

function envelope(snapshot) {
  return {
    instance_id: snapshot.instance_id,
    scene_epoch: snapshot.scene_epoch,
    operation_id: randomUUID(),
    expected_fingerprint: snapshot.document_fingerprint,
  };
}

function channel(snapshot, fields) {
  return {
    ...envelope(snapshot),
    object_id: pegOf(snapshot),
    channel: "y",
    unit: "inch",
    ...fields,
  };
}

function linear(frame, value) {
  return { frame, value, interpolation: "linear" };
}

async function oneEntry(io, client, tool, fields) {
  const snapshot = await io.inspect(client);
  const result = await io.success(client, tool, channel(snapshot, fields));
  assert.equal(result.changed, true, tool);
  assert.equal(result.history.entries_added, 1, tool);
  assert.equal(result.history.index_after, result.history.index_before + 1, tool);
  assert.match(result.history.entry_id, /^[0-9a-f-]{36}$/);
  assert.equal(result.channel, "y");
  assert(JSON.stringify(result).length <= 4096, `${tool} receipt exceeds 4096 bytes`);
  await io.roundTrip(client, tool, snapshot, result);
  return { snapshot, result };
}

async function retry(io, first, second) {
  const snapshot = await io.inspect(first);
  const request = channel(snapshot, { keys: [linear(0, 1), linear(12, 3), linear(24, 2)] });
  const written = await io.success(first, "live.animation.set_keys", request);
  assert.equal(written.history.entries_added, 1);
  assert.equal(written.key_count, 3);
  const replayed = await io.success(second, "live.animation.set_keys", request);
  assert.deepEqual(replayed.history, written.history);
  await io.failure(
    second,
    "live.animation.set_keys",
    { ...request, keys: [linear(0, 2)] },
    "operation_conflict",
  );
  await io.roundTrip(first, "live.animation.set_keys", snapshot, written);
}

async function staleAndModal(io, client) {
  const stale = channel(await io.inspect(client), { frames: [24], frame_offset: 1 });
  await io.phase("curves-person-edit");
  await io.failure(client, "live.animation.move_keys", stale, "stale_target");
  const blocked = channel(await io.inspect(client), { frames: [24], frame_offset: 1 });
  await io.phase("modal-open");
  await io.failure(client, "live.animation.move_keys", blocked, "gui_busy");
  await io.phase("modal-close");
}

// Cycle on, then the agent's own undo, so the scene is qualified again for the next read.
async function cycleAndUndo(io, client) {
  const { snapshot, result } = await oneEntry(io, client, "live.animation.set_cycle", {
    enabled: true,
  });
  assert.equal(result.cycle, true);
  // The round trip in oneEntry moved the history: undo from a fresh token.
  const current = await io.inspect(client);
  const undone = await io.success(client, "live.history.undo", {
    instance_id: snapshot.instance_id,
    scene_epoch: snapshot.scene_epoch,
    operation_id: randomUUID(),
    entry_id: result.history.entry_id,
    history_token: current.history.token,
  });
  assert.equal(undone.entry_id, result.history.entry_id);
  assert.equal(undone.history.index_after, undone.history.index_before - 1);
}

function blurOf(snapshot) {
  const blur = snapshot.fx.find((item) => item.name === BLUR);
  assert(blur, `The effect ${BLUR} is missing from live.inspect`);
  return blur.fx_id;
}

function effectChannel(snapshot, fields) {
  return { ...envelope(snapshot), fx_id: blurOf(snapshot), ...BLUR_VALUE, ...fields };
}

// One live key edit on the blur's value: one entry that names the effect alone (no linked
// group) and a graph_delta with the blur's parameter change.
async function oneEffectEntry(io, client, tool, fields) {
  const snapshot = await io.inspect(client);
  const result = await io.success(client, tool, effectChannel(snapshot, fields));
  const blur = blurOf(snapshot);
  assert.equal(result.history.entries_added, 1, tool);
  assert.equal(result.fx_id, blur);
  assert.deepEqual(result.affected_fx_ids, [blur]);
  assert.equal(result.linked_group_id, null);
  assert.deepEqual(
    result.graph_delta.entries.map((entry) => [entry.kind, entry.fx_id, entry.parameters_changed]),
    [["node", blur, ["value"]]],
  );
  assert(JSON.stringify(result).length <= 4096, `${tool} receipt exceeds 4096 bytes`);
  return result;
}

async function effectKeys(io, first, second) {
  const set = await oneEffectEntry(io, first, "live.animation.set_keys", {
    keys: [{ frame: 47, value: 4, interpolation: "linear" }],
  });
  assert(set.keys.some((key) => key.frame === 47));
  await io.failure(
    second,
    "live.animation.set_keys",
    effectChannel(await io.inspect(second), {
      keys: [{ frame: 47, value: 500, interpolation: "linear" }],
    }),
    "OUT_OF_RANGE",
  );
  // set_cycle stays on stage channels: its schema has no fx_id, so the client refuses it.
  await io.failure(
    second,
    "live.animation.set_cycle",
    effectChannel(await io.inspect(second), { enabled: true }),
    "INVALID_ARGUMENTS",
  );
  const stale = effectChannel(await io.inspect(second), { frames: [47], frame_offset: 1 });
  await io.phase("curves-person-fx-edit");
  await io.failure(second, "live.animation.move_keys", stale, "stale_target");
  const removed = await oneEffectEntry(io, second, "live.animation.delete_keys", {
    frames: [30, 47],
  });
  assert.equal(removed.key_count, set.key_count - 1);
}

/** Run the curve journey; first and second are the two attached clients. */
export async function liveCurvesJourney(io, first, second) {
  await retry(io, first, second);
  await staleAndModal(io, second);
  const moved = await oneEntry(io, first, "live.animation.move_keys", {
    frames: [24],
    frame_offset: 2,
    value_offset: 0.5,
  });
  assert.deepEqual(moved.result.moved_frames, [26]);
  const copied = await oneEntry(io, second, "live.animation.duplicate_keys", {
    frames: [0],
    frame_offset: 30,
  });
  assert.deepEqual(copied.result.created_frames, [30]);
  const breakdown = await oneEntry(io, first, "live.animation.insert_breakdown", {
    frame: 18,
    favour_percent: 50,
  });
  assert.equal(breakdown.result.inserted_frame, 18);
  await oneEntry(io, second, "live.animation.delete_keys", { frames: [30] });
  await cycleAndUndo(io, first);
  await effectKeys(io, first, second);
}
