import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";

// Live cameras, slice S6 of the W4 live sheet contract, through two real SDK clients: each tool
// is one history entry, a retry returns the stored receipt and a changed retry conflicts, a
// person's edit since the read is stale, and an open modal dialog refuses before any change. The
// journey removes every camera it makes. `io` carries the journey's helpers (live-client.mjs
// journeyHelpers).

function cameraNamed(snapshot, name) {
  const camera = snapshot.stage_objects.find(
    (item) => item.kind === "camera" && item.name === name,
  );
  assert(camera, `The camera ${name} is missing from live.inspect`);
  return camera.object_id;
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

async function retry(io, first, second) {
  const snapshot = await io.inspect(first);
  const request = {
    ...envelope(snapshot),
    name: "Journey camera",
    width_px: 640,
    height_px: 360,
    width_in: 16,
    height_in: 9,
  };
  const written = await io.success(first, "live.camera.create", request);
  assert.equal(written.history.entries_added, 1);
  assert.equal(written.camera.name, "Journey camera");
  assert.deepEqual(written.camera.roles, []);
  const replayed = await io.success(second, "live.camera.create", request);
  assert.deepEqual(replayed.history, written.history);
  await io.failure(
    second,
    "live.camera.create",
    { ...request, width_px: 320 },
    "operation_conflict",
  );
  await io.roundTrip(first, "live.camera.create", snapshot, written);
}

async function staleAndModal(io, client) {
  const update = (read) => ({
    ...envelope(read),
    camera_id: cameraNamed(read, "Journey camera"),
    width_px: 800,
    height_px: 450,
  });
  const stale = update(await io.inspect(client));
  await io.phase("camera-person-edit");
  await io.failure(client, "live.camera.update", stale, "stale_target");
  const blocked = update(await io.inspect(client));
  await io.phase("modal-open");
  await io.failure(client, "live.camera.update", blocked, "gui_busy");
  await io.phase("modal-close");
}

/** Run the camera journey; first and second are the two attached clients. */
export async function liveCameraJourney(io, first, second) {
  await retry(io, first, second);
  await staleAndModal(io, second);
  const journey = (read) => cameraNamed(read, "Journey camera");
  await oneEntry(io, first, "live.camera.update", (read) => ({
    camera_id: journey(read),
    width_px: 800,
    height_px: 450,
  }));
  const copy = await oneEntry(io, second, "live.camera.duplicate", (read) => ({
    camera_id: journey(read),
    name: "Journey copy",
    parent_policy: "none",
  }));
  assert.equal(copy.independent_curves, true);
  assert.deepEqual(copy.layer_map, []);
  const selected = await oneEntry(io, first, "live.camera.select", (read) => ({
    camera_id: cameraNamed(read, "Journey copy"),
    roles: ["preview"],
  }));
  assert.equal(typeof selected.preview_camera_id, "string");
  await oneEntry(io, second, "live.camera.remove", (read) => ({
    camera_id: cameraNamed(read, "Journey copy"),
    replacement: { preview: journey(read) },
    children_policy: "refuse",
  }));
  const removed = await oneEntry(io, first, "live.camera.remove", (read) => ({
    camera_id: journey(read),
    replacement: { preview: read.camera_roles.output_camera_id },
    children_policy: "refuse",
  }));
  assert.equal(removed.preview_camera_id, removed.output_camera_id);
}
