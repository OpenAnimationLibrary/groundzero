import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";

// The person's session through two SDK clients (live core contract, slice S1): reading
// changes nothing, a set changes only the frame or selection, and a person's newer choice
// refuses an older token.

async function read(io, client) {
  const status = await io.success(client, "live.status", {});
  const session = await io.success(client, "live.session.get", {
    scene_epoch: status.scene_epoch,
  });
  assert.match(session.session_token, /^[0-9a-f]{64}$/);
  assert.equal(session.frame_type, "scene");
  return session;
}

function setRequest(snapshot, session, fields) {
  return {
    instance_id: snapshot.instance_id,
    scene_epoch: session.scene_epoch,
    operation_id: randomUUID(),
    expected_session_token: session.session_token,
    ...fields,
  };
}

function sameDocument(before, after) {
  assert.equal(after.history_count, before.history_count);
  assert.equal(after.history_index, before.history_index);
  assert.equal(after.dirty, before.dirty);
  assert.deepEqual(after.camera_x, before.camera_x);
}

/** Read and set the person's frame; a stale token after the person's change refuses.
 *
 * Args:
 *   io: phase, inspect, success and failure helpers bound to the report.
 *   first: The SDK client that sets the session.
 *   second: The SDK client that reads it.
 */
export async function sessionJourney(io, first, second) {
  const snapshot = await io.inspect(first);
  const before = (await io.phase("snapshot")).native;
  const session = await read(io, second);
  assert.deepEqual((await io.phase("snapshot")).native, before, "A session read changed state");
  const result = await io.success(
    first,
    "live.session.set",
    setRequest(snapshot, session, { frame: 6 }),
  );
  assert.deepEqual(result.applied, ["frame"]);
  assert.equal(result.history_unchanged, true);
  assert.equal(result.fingerprint_unchanged, true);
  assert.notEqual(result.session_token, session.session_token);
  const moved = (await io.phase("snapshot")).native;
  assert.equal(moved.frame, 6);
  sameDocument(before, moved);
  assert.equal((await read(io, second)).frame, 6);
  const stale = await read(io, first);
  assert.equal((await io.phase("person-frame")).native.frame, 4);
  await io.failure(
    first,
    "live.session.set",
    setRequest(snapshot, stale, { frame: 8 }),
    "session_changed",
  );
  const kept = (await io.phase("snapshot")).native;
  assert.equal(kept.frame, 4, "A stale session set overwrote the person's frame");
  sameDocument(before, kept);
  await io.failure(
    first,
    "live.session.set",
    setRequest(snapshot, await read(io, first), { selection: { kind: "fx" } }),
    "unsupported_target",
  );
}

/** Read the recovery status and ask for a retry while recovery mode is off (RX-L): the read
 * changes nothing, and the retry is refused by name and turns no preference on.
 *
 * Args:
 *   io: phase, inspect, success and failure helpers bound to the report.
 *   client: The SDK client that asks.
 */
export async function recoveryJourney(io, client) {
  const snapshot = await io.inspect(client);
  const epoch = (await io.success(client, "live.status", {})).scene_epoch;
  const before = (await io.phase("snapshot")).native;
  const status = await io.success(client, "live.recovery.status", { scene_epoch: epoch });
  assert.equal(status.state, "disabled");
  assert.equal(status.recovery_mode_enabled, false);
  assert.deepEqual((await io.phase("snapshot")).native, before, "A recovery read changed state");
  await io.failure(client, "live.recovery.status", { scene_epoch: "999999999" }, "scene_changed");
  await io.failure(
    client,
    "live.recovery.retry",
    {
      instance_id: snapshot.instance_id,
      scene_epoch: epoch,
      operation_id: randomUUID(),
    },
    "unsupported_target",
  );
  assert.deepEqual((await io.phase("snapshot")).native, before, "A refused retry changed state");
}
