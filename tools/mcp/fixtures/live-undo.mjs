import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";

// Agent undo and redo through two real SDK clients beside a person who edits, undoes and redoes
// in the same editor (live core contract, slice H2). `io` carries the journey's helpers.

function step(snapshot, entryId, token) {
  return {
    instance_id: snapshot.instance_id,
    scene_epoch: snapshot.scene_epoch,
    operation_id: randomUUID(),
    entry_id: entryId,
    history_token: token,
  };
}

function cameraAt(native, value) {
  assert.deepEqual(native.camera_x.keys, [
    [0, 0],
    [10, value],
  ]);
}

async function fresh(io, client) {
  const snapshot = await io.inspect(client);
  assert.match(snapshot.history.token, /^[0-9a-f]{64}$/);
  assert.match(snapshot.document_fingerprint, /^[0-9a-f]{64}$/);
  return snapshot;
}

async function agentEdit(io, client, value) {
  const snapshot = await fresh(io, client);
  const target = io.stage(snapshot, "camera");
  const result = await io.success(client, target.tool, io.edit(snapshot, target, value));
  const history = result.history;
  assert.equal(history.entries_added, 1);
  assert.equal(history.index_after, history.index_before + 1);
  assert.match(history.entry_id, /^[0-9a-f-]{36}$/);
  return { snapshot, history };
}

async function ownStep(io, client, edit, redo) {
  const snapshot = await fresh(io, client);
  const tool = redo ? "live.history.redo" : "live.history.undo";
  const result = await io.success(
    client,
    tool,
    step(snapshot, edit.history.entry_id, snapshot.history.token),
  );
  assert.equal(result.entry_id, edit.history.entry_id);
  assert.equal(result.domain, "curves");
  assert.equal(result.history.index_after, result.history.index_before + (redo ? 1 : -1));
  assert.equal(result.history.entries_added, 0);
  assert.match(result.after_fingerprint, /^[0-9a-f]{64}$/);
  return result;
}

async function refused(io, client, edit, expected) {
  const { code, redo = false, token } = expected;
  const snapshot = await fresh(io, client);
  const before = (await io.phase("snapshot")).native;
  const tool = redo ? "live.history.redo" : "live.history.undo";
  const request = step(snapshot, edit.history.entry_id, token ?? snapshot.history.token);
  await io.failure(client, tool, request, code);
  assert.deepEqual((await io.phase("snapshot")).native, before, `${code} changed native state`);
}

/** Run the agent undo journey and leave the camera key at its starting value.
 *
 * Args:
 *   io: phase, inspect, success, failure, stage and edit helpers bound to the report.
 *   first: The first SDK client; its steps are undone.
 *   second: The second SDK client, which must not undo the first one's steps.
 */
export async function undoJourney(io, first, second) {
  const start = (await io.phase("snapshot")).native;
  const original = start.camera_x.keys[1][1];
  const edit = await agentEdit(io, first, original + 4);
  await ownStep(io, first, edit, false);
  cameraAt((await io.phase("snapshot")).native, original);
  await ownStep(io, first, edit, true);
  cameraAt((await io.phase("snapshot")).native, original + 4);
  // human-edit-over-agent: the person's newer step is never undone by the agent.
  await io.phase("human-stage-edit");
  await refused(io, first, edit, { code: "history_not_owned" });
  // human-undo-agent-redo: the person undoes both steps; the agent may redo only its own.
  await io.phase("human-undo");
  cameraAt((await io.phase("human-undo")).native, original);
  await ownStep(io, first, edit, true);
  cameraAt((await io.phase("snapshot")).native, original + 4);
  // two-clients: the second client cannot undo the first one's step; a stale token refuses.
  await refused(io, second, edit, { code: "history_changed" });
  await refused(io, first, edit, { code: "history_changed", token: edit.history.token });
  // trim: a step trimmed from the history is history_trimmed.
  const back = await agentEdit(io, first, original);
  assert.equal(back.history.redo_discarded, 1);
  await io.phase("history-trim");
  await refused(io, first, back, { code: "history_trimmed" });
  cameraAt((await io.phase("history-reset")).native, original);
  await io.failure(
    first,
    "live.inspect",
    { scene_epoch: back.snapshot.scene_epoch },
    "scene_changed",
  );
}
