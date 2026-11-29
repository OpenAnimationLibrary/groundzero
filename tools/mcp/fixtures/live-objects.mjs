import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";

// Live stage objects, slice S5 of the W4 live sheet contract, through two real SDK clients:
// each tool is one history entry, a person's edit since the read is stale, an open modal dialog
// refuses before any change, a retry returns the stored receipt and a changed retry conflicts.
// live.object.delete is refused until the core's current-object fallback lands.
// `io` carries the journey's helpers (live-client.mjs journeyHelpers).

function objectNamed(snapshot, name) {
  const object = snapshot.stage_objects.find((item) => item.name === name);
  assert(object, `The objects journey object ${name} is missing from live.inspect`);
  return object.object_id;
}

function envelope(snapshot) {
  return {
    instance_id: snapshot.instance_id,
    scene_epoch: snapshot.scene_epoch,
    operation_id: randomUUID(),
    expected_fingerprint: snapshot.document_fingerprint,
  };
}

async function oneEntry(io, client, tool, fields) {
  const snapshot = await io.inspect(client);
  const result = await io.success(client, tool, { ...envelope(snapshot), ...fields(snapshot) });
  assert.equal(result.changed, true, tool);
  assert.equal(result.history.entries_added, 1, tool);
  assert.equal(result.history.index_after, result.history.index_before + 1, tool);
  assert.match(result.history.entry_id, /^[0-9a-f-]{36}$/);
  await io.roundTrip(client, tool, snapshot, result);
  return result;
}

const handles = (snapshot, letter) => ({
  object_id: objectNamed(snapshot, "Journey peg"),
  placement_policy: "native_no_compensation",
  report_frames: [0],
  handle: { kind: "peg_hole", letter },
});

async function staleAndModal(io, client) {
  let snapshot = await io.inspect(client);
  const stale = { ...envelope(snapshot), ...handles(snapshot, "C") };
  await io.phase("objects-person-edit");
  await io.failure(client, "live.object.handles.set", stale, "stale_target");
  snapshot = await io.inspect(client);
  const blocked = { ...envelope(snapshot), ...handles(snapshot, "C") };
  await io.phase("modal-open");
  await io.failure(client, "live.object.handles.set", blocked, "gui_busy");
  await io.phase("modal-close");
}

async function retry(io, first, second) {
  const snapshot = await io.inspect(first);
  const request = {
    ...envelope(snapshot),
    object_id: objectNamed(snapshot, "Journey peg"),
    name: "Journey renamed",
  };
  const written = await io.success(first, "live.object.rename", request);
  assert.equal(written.history.entries_added, 1);
  const replayed = await io.success(second, "live.object.rename", request);
  assert.deepEqual(replayed.history, written.history);
  await io.failure(
    second,
    "live.object.rename",
    { ...request, name: "Journey other" },
    "operation_conflict",
  );
  await io.roundTrip(first, "live.object.rename", snapshot, written);
}

/** Run the stage objects journey; first and second are the two attached clients. */
export async function liveObjectsJourney(io, first, second) {
  await io.phase("objects-fixture");
  await staleAndModal(io, second);
  await oneEntry(io, first, "live.object.create", () => ({ name: "Journey new", kind: "pegbar" }));
  await oneEntry(io, first, "live.object.parent", (read) => ({
    object_id: objectNamed(read, "Journey peg"),
    parent_id: objectNamed(read, "Journey new"),
    placement_policy: "preserve_local",
  }));
  await oneEntry(io, second, "live.object.group", (read) => ({
    object_ids: [objectNamed(read, "Journey peg"), objectNamed(read, "Journey new")],
    name: "Journey rig",
  }));
  await oneEntry(io, second, "live.object.pivot.set", (read) => ({
    object_id: objectNamed(read, "Journey peg"),
    unit: "inch",
    center: { x: 0.25, y: 0.5 },
    policy: { kind: "keep_offset" },
    coordinate_policy: "native_roundtrip",
    max_coordinate_error_inch: 0.001,
    report_frames: [0],
  }));
  await oneEntry(io, first, "live.object.handles.set", (read) => handles(read, "D"));
  // "Journey peg" is its child: the delete reattaches it to the table, and the scene's
  // unconnected effects stay (the scope check refuses a delete that removes them).
  const deleted = await oneEntry(io, second, "live.object.delete", (read) => ({
    object_id: objectNamed(read, "Journey new"),
    children_policy: "reattach_to_parent",
    report_frames: [0],
  }));
  assert.equal(deleted.reattached.length, 1);
  await retry(io, first, second);
}
