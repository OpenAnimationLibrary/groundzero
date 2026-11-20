import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";

// The live FX tools through a real SDK client beside a person who undoes and edits in the same
// editor (W4 live FX contract, LF1 to LF4). The journey scene holds two unconnected Blurs: "Live
// default blur" (value 2, no keys) and "Live keyed blur" (keys 2 at frame 0 and 6 at frame 10).
// `io` carries the journey's helpers.

function effect(snapshot, name) {
  const found = snapshot.fx.find((item) => item.name === name);
  assert(found, `Missing native ${name}`);
  return found;
}

function write(snapshot, fields) {
  return {
    instance_id: snapshot.instance_id,
    scene_epoch: snapshot.scene_epoch,
    operation_id: randomUUID(),
    expected_fingerprint: snapshot.document_fingerprint,
    ...fields,
  };
}

function oneEntry(result) {
  assert.equal(result.state, "completed");
  assert.equal(result.changed, true);
  assert.equal(result.undo_entry_added, true);
  assert.equal(result.history.entries_added, 1);
  assert.notEqual(result.before_fingerprint, result.after_fingerprint);
}

// One live FX edit read from a fresh inspection, then the person's Undo; returns the result.
async function editThenUndo(io, client, tool, fields) {
  const snapshot = await io.inspect(client);
  const before = (await io.phase("snapshot")).native;
  const result = await io.success(client, tool, write(snapshot, fields(snapshot)));
  oneEntry(result);
  await io.roundTrip(client, tool, snapshot, result);
  const after = (await io.phase("snapshot")).native;
  // The person's earlier Undo left a redo step, which a new entry replaces: the index moves.
  assert.equal(after.history_index, before.history_index + 1);
  assert.equal(after.dirty, true);
  await io.phase("human-undo");
  return result;
}

// fx.parameter.set and fx.parameter.set_key on the two Blurs, undone and redone by the person.
export async function blurParameters(io, client) {
  for (const [name, field, fields] of [
    ["Live default blur", "blur", { parameter: "value", value: 4 }],
    ["Live keyed blur", "keyed_blur", { parameter: "value", value: 8, frame: 10 }],
  ]) {
    const snapshot = await io.inspect(client);
    const before = (await io.phase("snapshot")).native;
    const tool = "frame" in fields ? "live.fx.parameter.set_key" : "live.fx.parameter.set";
    const target = effect(snapshot, name).fx_id;
    const result = await io.success(client, tool, write(snapshot, { fx_id: target, ...fields }));
    oneEntry(result);
    await io.roundTrip(client, tool, snapshot, result);
    assert.deepEqual(result.affected_fx_ids, [target]);
    assert.equal(result.linked_group_id, null);
    const after = (await io.phase("snapshot")).native;
    if (tool.endsWith("set_key")) assert.equal(after[field].midpoint, (2 + 8) / 2);
    else assert.equal(after[field].default, 4);
    assert.deepEqual((await io.phase("human-undo")).native[field], before[field]);
    assert.deepEqual((await io.phase("human-redo")).native[field], after[field]);
    await io.phase("human-undo");
  }
}

// Wiring, creation, deletion, output choice and unlink, each one undo step the person reverses;
// choosing the current output and unlinking an unlinked effect change nothing.
export async function fxGraph(io, client) {
  const name = (snapshot, label) => effect(snapshot, label).fx_id;
  const terminal = await editThenUndo(io, client, "live.fx.terminal.set", (s) => ({
    fx_id: name(s, "Live default blur"),
    enabled: true,
  }));
  assert.equal(terminal.terminal, true);
  const connected = await editThenUndo(io, client, "live.fx.connect", (s) => ({
    fx_id: name(s, "Live keyed blur"),
    port: "Source",
    source_fx_id: name(s, "Live default blur"),
  }));
  assert.equal(connected.graph_delta.entries[0].kind, "edge");
  const created = await editThenUndo(io, client, "live.fx.create", () => ({
    type: "STD_glowFx",
    name: "Live glow",
  }));
  assert.equal(created.name, "Live glow");
  assert(!(await io.inspect(client)).fx.some((item) => item.name === "Live glow"));
  await io.phase("human-redo");
  await editThenUndo(io, client, "live.fx.delete", (s) => ({ fx_id: name(s, "Live glow") }));
  await io.phase("human-undo");
  await fxUnchanged(io, client);
  await outputAndLink(io, client, name);
  await disconnectAfterConnect(io, client, name);
}

// The person adds a second output node and a linked pair of Blurs, so the output choice and
// the unlink change the document: each is one undo step the agent and the person reverse.
async function outputAndLink(io, client, name) {
  await io.phase("fx-output-and-linked-pair");
  const linked = (await io.inspect(client)).fx.filter((item) => item.linked_group_id !== null);
  assert.deepEqual(linked.map((item) => item.name).sort(), [
    "Live linked blur",
    "Live linked blur twin",
  ]);
  const second = (snapshot) => name(snapshot, "Live second output");
  const selected = await editThenUndo(io, client, "live.fx.output.select", (s) => ({
    fx_id: second(s),
  }));
  assert.notEqual(selected.graph_delta, null);
  const restored = await io.inspect(client);
  assert.notEqual(restored.fx.find((item) => item.current_output).fx_id, second(restored));
  const unlinked = await editThenUndo(io, client, "live.fx.link.remove", (s) => ({
    fx_id: name(s, "Live linked blur twin"),
  }));
  assert.notEqual(unlinked.graph_delta, null);
  const relinked = (await io.inspect(client)).fx.filter((item) => item.linked_group_id !== null);
  assert.equal(relinked.length, 2);
}

async function fxUnchanged(io, client) {
  const snapshot = await io.inspect(client);
  const output = snapshot.fx.find((item) => item.current_output);
  for (const [tool, fx] of [
    ["live.fx.output.select", output.fx_id],
    ["live.fx.link.remove", effect(snapshot, "Live default blur").fx_id],
  ]) {
    const before = (await io.phase("snapshot")).native;
    const result = await io.success(client, tool, write(snapshot, { fx_id: fx }));
    assert.equal(result.changed, false);
    assert.equal(result.history.entries_added, 0);
    assert.equal(result.graph_delta, null);
    assert.equal((await io.phase("snapshot")).native.history_count, before.history_count);
  }
}

async function disconnectAfterConnect(io, client, name) {
  const snapshot = await io.inspect(client);
  await io.success(
    client,
    "live.fx.connect",
    write(snapshot, {
      fx_id: name(snapshot, "Live keyed blur"),
      port: "Source",
      source_fx_id: name(snapshot, "Live default blur"),
    }),
  );
  await editThenUndo(io, client, "live.fx.disconnect", (s) => ({
    fx_id: name(s, "Live keyed blur"),
    port: "Source",
  }));
  await io.phase("human-undo");
}

// Modal dialog, stale document and a removed effect refuse before any change.
export async function fxRefusals(io, client) {
  let snapshot = await io.inspect(client);
  const request = () =>
    write(snapshot, { fx_id: effect(snapshot, "Live default blur").fx_id, enabled: true });
  const before = (await io.phase("modal-open")).native;
  await io.failure(client, "live.fx.terminal.set", request(), "gui_busy");
  assert.deepEqual((await io.phase("modal-close")).native, before);
  const stale = request();
  await io.phase("human-stage-edit");
  await io.failure(client, "live.fx.terminal.set", stale, "stale_target");
  await io.phase("human-undo");
  snapshot = await io.inspect(client);
  const target = request();
  await io.phase("fx-reinsert");
  await io.failure(client, "live.fx.terminal.set", target, "target_deleted");
}

// A change the person makes outside the history (suppressed observer, replaced parameter object)
// makes the document fingerprint stale; a fresh inspection reads a new one.
export async function fxDependencies(io, client) {
  for (const phase of ["fx-suppressed-edit", "fx-parameter-replace"]) {
    const snapshot = await io.inspect(client);
    const fields = {
      fx_id: effect(snapshot, "Live default blur").fx_id,
      parameter: "value",
      value: 5,
    };
    const observed = (await io.phase(phase)).native;
    await io.failure(client, "live.fx.parameter.set", write(snapshot, fields), "stale_target");
    assert.deepEqual((await io.phase("snapshot")).native, observed);
    const fresh = await io.inspect(client);
    assert.notEqual(fresh.document_fingerprint, snapshot.document_fingerprint);
  }
}
