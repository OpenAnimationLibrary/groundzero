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

// One change a client holds ready: read from a fresh inspection, not yet sent.
async function queued(io, client, kind, value) {
  const snapshot = await fresh(io, client);
  const target = io.stage(snapshot, kind);
  const request = io.edit(snapshot, target, value);
  return { client, kind, value, tool: target.tool, request };
}

/** A person edits while two clients hold queued changes (W4 exit journey).
 *
 * Both clients read the scene and prepare a change. The person's edit lands first, so both
 * queued changes are stale and alter nothing. Queued again from one fresh document and sent
 * together, exactly one applies and the other, read before it, is stale; that client reads
 * again and applies. The person's Undo then steps back over both agent entries and their own.
 *
 * Args:
 *   io: phase, inspect, call, success, failure, stage and edit helpers bound to the report.
 *   first: The SDK client that queues a camera key.
 *   second: The SDK client that queues a pegbar key.
 */
export async function queuedBesidePerson(io, first, second) {
  const start = (await io.phase("snapshot")).native;
  const both = async () => [
    await queued(io, first, "camera", start.camera_x.keys[1][1] + 11),
    await queued(io, second, "pegbar", start.peg_x.keys[1][1] + 12),
  ];
  const early = await both();
  const edited = (await io.phase("human-stage-edit")).native;
  assert.notDeepEqual(edited.peg_x, start.peg_x);
  assert.equal(edited.history_count, start.history_count + 1);
  await Promise.all(
    early.map(({ client, tool, request }) => io.failure(client, tool, request, "stale_target")),
  );
  const kept = (await io.phase("snapshot")).native;
  assert.deepEqual(kept, edited, "A stale queued change altered the person's work");
  const late = await both();
  const answers = await Promise.all(
    late.map(({ client, tool, request }) => io.call(client, tool, request)),
  );
  const refused = answers.filter((answer) => answer.isError === true);
  assert.equal(refused.length, 1, "Of two changes read from one document exactly one applies");
  assert.equal(refused[0].structuredContent.error.code, "stale_target");
  const loser = late[answers.indexOf(refused[0])];
  const applied = (await io.phase("snapshot")).native;
  assert.equal(applied.history_count, edited.history_count + 1);
  const untouched = loser.kind === "camera" ? "camera_x" : "peg_x";
  assert.deepEqual(applied[untouched], edited[untouched]);
  const again = await queued(io, loser.client, loser.kind, loser.value);
  await io.success(again.client, again.tool, again.request);
  const done = (await io.phase("snapshot")).native;
  assert.equal(done.history_count, edited.history_count + 2);
  assert.equal(done.camera_x.keys[1][1], start.camera_x.keys[1][1] + 11);
  assert.equal(done.peg_x.keys[1][1], start.peg_x.keys[1][1] + 12);
  await io.phase("human-undo");
  assert.deepEqual((await io.phase("human-undo")).native.peg_x, edited.peg_x);
  const back = (await io.phase("human-undo")).native;
  assert.deepEqual(back.camera_x, start.camera_x);
  assert.deepEqual(back.peg_x, start.peg_x);
  await io.phase("history-reset");
  const retired = { scene_epoch: again.request.scene_epoch };
  await io.failure(first, "live.inspect", retired, "scene_changed");
}
