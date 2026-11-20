import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";

// Live scene and output settings, slice S4 of the W4 live sheet contract, through two real SDK
// clients: each tool is one history entry the agent can undo, a retry returns the stored
// receipt and a changed retry conflicts, a person's change since the read is stale, and an open
// modal dialog or settings window refuses before any change. Every agent edit is undone again,
// so the later journeys see the scene's own settings.
// `io` carries the journey's helpers (live-client.mjs journeyHelpers).

function envelope(snapshot) {
  return {
    instance_id: snapshot.instance_id,
    scene_epoch: snapshot.scene_epoch,
    operation_id: randomUUID(),
    expected_fingerprint: snapshot.document_fingerprint,
  };
}

function outputStep(snapshot) {
  const step = snapshot.scene_properties.output.step;
  return { apply_to: ["output"], settings: { step: step === 3 ? 2 : 3 } };
}

function frameRate(snapshot) {
  return { frame_rate: snapshot.scene.fps === 12 ? 15 : 12 };
}

async function agentUndo(io, client, written) {
  const snapshot = await io.inspect(client);
  const result = await io.success(client, "live.history.undo", {
    instance_id: snapshot.instance_id,
    scene_epoch: snapshot.scene_epoch,
    operation_id: randomUUID(),
    entry_id: written.history.entry_id,
    history_token: snapshot.history.token,
  });
  assert.equal(result.entry_id, written.history.entry_id);
  assert.equal(result.domain, "settings");
  assert.equal(result.history.index_after, result.history.index_before - 1);
}

async function oneEntry(io, client, tool, fields) {
  const snapshot = await io.inspect(client);
  const result = await io.success(client, tool, { ...envelope(snapshot), ...fields(snapshot) });
  assert.equal(result.changed, true, tool);
  assert.equal(result.history.entries_added, 1, tool);
  assert.equal(result.history.index_after, result.history.index_before + 1, tool);
  assert.match(result.history.entry_id, /^[0-9a-f-]{36}$/);
  assert.notEqual(result.after_fingerprint, result.before_fingerprint, tool);
  await io.roundTrip(client, tool, snapshot, result);
  await agentUndo(io, client, result);
  return result;
}

async function retry(io, first, second) {
  const snapshot = await io.inspect(first);
  const request = { ...envelope(snapshot), ...outputStep(snapshot) };
  const written = await io.success(first, "live.scene.output.set", request);
  assert.equal(written.history.entries_added, 1);
  assert.deepEqual(written.changed_fields, ["output"]);
  const replayed = await io.success(second, "live.scene.output.set", request);
  assert.deepEqual(replayed.history, written.history);
  await io.failure(
    second,
    "live.scene.output.set",
    { ...request, settings: { step: request.settings.step + 1 } },
    "operation_conflict",
  );
  await agentUndo(io, first, written);
}

async function refusals(io, client) {
  let snapshot = await io.inspect(client);
  const stale = { ...envelope(snapshot), ...frameRate(snapshot) };
  await io.phase("settings-person-edit");
  await io.failure(client, "live.scene.settings", stale, "stale_target");
  snapshot = await io.inspect(client);
  await io.phase("modal-open");
  await io.failure(
    client,
    "live.scene.settings",
    { ...envelope(snapshot), ...frameRate(snapshot) },
    "gui_busy",
  );
  await io.phase("modal-close");
  snapshot = await io.inspect(client);
  await io.phase("settings-window-open");
  await io.failure(
    client,
    "live.scene.output.set",
    { ...envelope(snapshot), ...outputStep(snapshot) },
    "gui_busy",
  );
  await io.phase("settings-window-close");
}

/** Run the settings journey; first and second are the two attached clients. */
export async function liveSettingsJourney(io, first, second) {
  await retry(io, first, second);
  await refusals(io, second);
  await oneEntry(io, first, "live.scene.settings", frameRate);
  await oneEntry(io, second, "live.scene.output.set", outputStep);
}
