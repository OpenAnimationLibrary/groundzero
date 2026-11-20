import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";

// Live cells, slice S2 of the W4 live sheet contract, through two real SDK clients: each tool
// is one history entry, a retry returns the stored receipt and a changed retry conflicts, a
// person's edit since the read is stale, and an open modal dialog refuses before any change.
// `io` carries the journey's helpers (live-client.mjs journeyHelpers).

const drawing = (number) => ({ number, suffix: "" });

function fixture(snapshot) {
  const column = snapshot.columns.find((item) => item.name === "Cells journey");
  const level = snapshot.levels.find((item) => item.name === "CellsJourney");
  assert(column && level, "The cells journey fixture is missing from live.inspect");
  return { column: column.column_id, level: level.level_id };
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
  const { column, level } = fixture(snapshot);
  const request = {
    ...envelope(snapshot),
    overwrite: false,
    columns: [
      {
        column_id: column,
        start_frame: 6,
        runs: [{ level_id: level, drawing_id: drawing(2), length: 2 }],
      },
    ],
  };
  const written = await io.success(first, "live.cells.set", request);
  assert.equal(written.history.entries_added, 1);
  const replayed = await io.success(second, "live.cells.set", request);
  assert.deepEqual(replayed.history, written.history);
  await io.failure(second, "live.cells.set", { ...request, overwrite: true }, "operation_conflict");
  await io.roundTrip(first, "live.cells.set", snapshot, written);
}

async function staleAndModal(io, client) {
  let snapshot = await io.inspect(client);
  const insert = (read) => ({
    ...envelope(read),
    column_ids: [fixture(read).column],
    start_frame: 1,
    length: 1,
  });
  const stale = insert(snapshot);
  await io.phase("cells-person-edit");
  await io.failure(client, "live.cells.insert", stale, "stale_target");
  snapshot = await io.inspect(client);
  const blocked = insert(snapshot);
  await io.phase("modal-open");
  await io.failure(client, "live.cells.insert", blocked, "gui_busy");
  await io.phase("modal-close");
}

/** Run the cells journey; first and second are the two attached clients. */
export async function liveCellsJourney(io, first, second) {
  await io.phase("cells-fixture");
  await retry(io, first, second);
  await staleAndModal(io, second);
  const interval = (read, length) => ({
    column_ids: [fixture(read).column],
    start_frame: 1,
    length,
  });
  await oneEntry(io, first, "live.cells.insert", (read) => interval(read, 2));
  await oneEntry(io, first, "live.cells.remove", (read) => interval(read, 1));
  await oneEntry(io, first, "live.cells.retime", (read) => ({
    ...interval(read, 4),
    operation: { kind: "reverse" },
  }));
  await oneEntry(io, second, "live.cells.replace", (read) => ({
    ...interval(read, 6),
    mapping: {
      kind: "drawings",
      pairs: [
        {
          from: { level_id: fixture(read).level, drawing_id: drawing(1) },
          to: { level_id: fixture(read).level, drawing_id: drawing(3) },
        },
      ],
    },
  }));
}
