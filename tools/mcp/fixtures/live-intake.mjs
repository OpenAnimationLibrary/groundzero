import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";

// Live level settings through two SDK clients (contract w4-live-fx, slice LI1): one change is
// one history step the agent can undo; the same settings again change nothing; an older
// fingerprint is refused.

const LEVEL = "Excluded artwork content";

function level(snapshot) {
  const found = snapshot.levels.find((item) => item.name === LEVEL);
  assert(found && found.properties, `Missing native level ${LEVEL} with its properties`);
  return found;
}

function request(snapshot, fields) {
  return {
    instance_id: snapshot.instance_id,
    scene_epoch: snapshot.scene_epoch,
    operation_id: randomUUID(),
    expected_fingerprint: snapshot.document_fingerprint,
    level_id: level(snapshot).level_id,
    ...fields,
  };
}

/** Set, repeat and undo a premultiply change; a second client's stale fingerprint is refused.
 *
 * Args:
 *   io: phase, inspect, success and failure helpers bound to the report.
 *   first: The SDK client that edits.
 *   second: The SDK client whose fingerprint goes stale.
 */
export async function levelSettingsJourney(io, first, second) {
  const before = await io.inspect(first);
  const stale = await io.inspect(second);
  const wanted = !level(before).properties.premultiply;
  const settings = { settings: { premultiply: wanted }, coupling: "clear_other" };
  const result = await io.success(first, "live.level.settings.set", request(before, settings));
  assert.equal(result.changed, true);
  assert.deepEqual(result.changed_settings, ["premultiply"]);
  assert.equal(result.history.entries_added, 1);
  assert.match(result.history.entry_id, /^[0-9a-f-]{36}$/);
  assert.equal(result.settings.premultiply.value, wanted);
  const after = await io.inspect(first);
  assert.equal(level(after).properties.premultiply, wanted);
  assert.equal(after.document_fingerprint, result.after_fingerprint);
  const repeat = await io.success(first, "live.level.settings.set", request(after, settings));
  assert.equal(repeat.changed, false);
  assert.equal(repeat.history.entries_added, 0);
  await io.failure(second, "live.level.settings.set", request(stale, settings), "stale_target");
  await io.roundTrip(first, "live.level.settings.set", before, result);
  const current = await io.inspect(first);
  await io.success(first, "live.history.undo", {
    instance_id: current.instance_id,
    scene_epoch: current.scene_epoch,
    operation_id: randomUUID(),
    entry_id: result.history.entry_id,
    history_token: current.history.token,
  });
  assert.equal(level(await io.inspect(first)).properties.premultiply, !wanted);
}
