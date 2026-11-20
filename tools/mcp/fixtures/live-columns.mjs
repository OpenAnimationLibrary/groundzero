import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";

// Live columns, slice S3 of the W4 live sheet contract, through two real SDK
// clients: each tool is one history entry, a retry returns the stored receipt
// and a changed retry conflicts, the person's column move since the read makes
// an edit stale, and an open modal dialog refuses before any change. `io`
// carries the journey's helpers (live-client.mjs journeyHelpers).

function columnNamed(snapshot, name) {
  const column = snapshot.columns.find((item) => item.name === name);
  assert(column, `The column ${name} is missing from live.inspect`);
  return column.column_id;
}

const journeyColumn = (snapshot) => columnNamed(snapshot, "Columns journey");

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
  const request = { ...envelope(snapshot), name: "Columns retry", position: 0 };
  const written = await io.success(first, "live.column.create", request);
  assert.equal(written.history.entries_added, 1);
  const replayed = await io.success(second, "live.column.create", request);
  assert.deepEqual(replayed.history, written.history);
  await io.failure(second, "live.column.create", { ...request, position: 1 }, "operation_conflict");
  await io.roundTrip(first, "live.column.create", snapshot, written);
}

async function staleAndModal(io, client) {
  let snapshot = await io.inspect(client);
  const stale = {
    ...envelope(snapshot),
    column_id: journeyColumn(snapshot),
    opacity: 0.5,
  };
  await io.phase("columns-person-move");
  await io.failure(client, "live.column.update", stale, "stale_target");
  snapshot = await io.inspect(client);
  const blocked = { ...envelope(snapshot), column_id: journeyColumn(snapshot) };
  await io.phase("modal-open");
  await io.failure(client, "live.column.delete", blocked, "gui_busy");
  await io.phase("modal-close");
}

/** Run the columns journey; first and second are the two attached clients. */
export async function liveColumnsJourney(io, first, second) {
  await io.phase("columns-fixture");
  await retry(io, first, second);
  await staleAndModal(io, second);
  await oneEntry(io, first, "live.column.update", (read) => ({
    column_id: journeyColumn(read),
    camstand_visible: false,
  }));
  await oneEntry(io, first, "live.column.move", (read) => ({
    column_ids: [journeyColumn(read)],
    before_position: read.columns.length,
  }));
  const copy = await oneEntry(io, second, "live.column.duplicate", (read) => ({
    column_id: journeyColumn(read),
    name: "Columns copy",
    parent_policy: "same_parent",
    fx_policy: "column_only",
  }));
  assert.equal(copy.column.name, "Columns copy");
  assert.equal(copy.shared_levels.length, 1);
  for (const name of ["Columns copy", "Columns retry"]) {
    const removed = await oneEntry(io, first, "live.column.delete", (read) => ({
      column_id: columnNamed(read, name),
    }));
    assert.equal(removed.deleted, true);
  }
}
