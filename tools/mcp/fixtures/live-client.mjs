#!/usr/bin/env node
import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";
import { readFile, writeFile } from "node:fs/promises";
import { isAbsolute, join } from "node:path";
import { createInterface } from "node:readline";
import { parseArgs } from "node:util";
import { Client } from "@modelcontextprotocol/client";
import { StdioClientTransport } from "@modelcontextprotocol/client/stdio";
import { handoffJourney } from "#fixtures/live-document";
import { blurParameters, fxDependencies, fxGraph, fxRefusals } from "#fixtures/live-fx";
import { verifyLiveSecurity } from "#fixtures/live-security";
import { drawingJourney } from "#fixtures/live-drawing";
import { levelSettingsJourney } from "#fixtures/live-intake";
import { recoveryJourney, sessionJourney } from "#fixtures/live-session";
import { sheetJourney } from "#fixtures/live-sheet";
import { liveEditorCatalog } from "#mcp/live-protocol";
import { liveToolset } from "#mcp/live-toolsets";
import { queuedBesidePerson, undoJourney } from "#fixtures/live-undo";

// The exact catalog of an editor that granted a folder, as the journey's editor does.
const tools = liveEditorCatalog(true);
const pending = new Map();
let sequence = 0;
const input = createInterface({ input: process.stdin, crlfDelay: Infinity });
input.on("line", (line) => {
  assert(Buffer.byteLength(line) <= 65536, "Native phase response exceeds 64 KiB");
  const response = JSON.parse(line);
  const request = pending.get(response.id);
  assert(request, "Native fixture returned an unrelated phase response");
  pending.delete(response.id);
  clearTimeout(request.timer);
  request.resolve(response.result);
});

function phase(name) {
  const id = `phase-${++sequence}`;
  return new Promise((resolve, reject) => {
    const timer = setTimeout(() => {
      pending.delete(id);
      reject(new Error(`Native phase ${name} exceeded 10 seconds`));
    }, 10_000);
    pending.set(id, { resolve, timer });
    process.stdout.write(JSON.stringify({ id, phase: name }) + "\n");
  });
}

function options() {
  const { values } = parseArgs({
    options: {
      executable: { type: "string" },
      adapter: { type: "string" },
      session: { type: "string" },
      root: { type: "string" },
      evidence: { type: "string" },
    },
    strict: true,
    allowPositionals: false,
  });
  for (const name of ["executable", "adapter", "session", "root", "evidence"]) {
    assert(values[name] && isAbsolute(values[name]), `Fixture ${name} must be absolute`);
  }
  return values;
}

// `toolsets` starts the adapter with --toolsets: the catalog is then those toolsets' tools.
async function connect(context, label, { discover = false, toolsets } = {}) {
  const client = new Client(
    { name: `groundzero-live-${label}`, version: "1.0.0" },
    { versionNegotiation: { mode: { pin: "2026-07-28" } } },
  );
  const transport = new StdioClientTransport({
    command: process.execPath,
    args: [
      context.adapter,
      "--executable",
      context.executable,
      ...(discover ? ["--live-discover"] : ["--live-session", context.session]),
      ...(toolsets ? ["--toolsets", toolsets.join(",")] : []),
    ],
    env: { ...process.env },
    stderr: "inherit",
  });
  const slot = { client, label, closed: false };
  try {
    await client.connect(transport);
    const catalog = await client.listTools();
    assert.equal(catalog.nextCursor, undefined);
    const listed = catalog.tools.map((tool) => tool.name).sort();
    const enabled = tools.filter((name) => !toolsets || toolsets.includes(liveToolset(name)));
    if (discover) assert.deepEqual(listed, [...enabled, "live.attach"].sort());
    else assert.deepEqual(listed, enabled);
    slot.listed = listed;
    return slot;
  } catch (error) {
    await client.close();
    throw error;
  }
}

async function close(slot, report) {
  if (!slot || slot.closed) return;
  await slot.client.close();
  slot.closed = true;
  report.clients_closed += 1;
}

async function call(slot, name, args, report) {
  const response = await slot.client.callTool({ name, arguments: args });
  assert(response.structuredContent && typeof response.structuredContent === "object");
  assert(
    response.content.every((item) => item.type === "text"),
    "Live tools cannot return images",
  );
  report.calls.push({ client: slot.label, tool: name, args, result: response.structuredContent });
  return response;
}

async function success(slot, name, args, report) {
  const response = await call(slot, name, args, report);
  assert.notEqual(response.isError, true, JSON.stringify(response.structuredContent));
  return response.structuredContent;
}

async function failure(slot, name, args, code, report) {
  const response = await call(slot, name, args, report);
  assert.equal(response.isError, true, "A rejected edit unexpectedly succeeded");
  assert.equal(response.structuredContent.error.code, code);
}

async function inspect(slot, report) {
  const status = await success(slot, "live.status", {}, report);
  assert.equal(typeof status.scene_epoch, "string", JSON.stringify(status));
  const result = await success(slot, "live.inspect", { scene_epoch: status.scene_epoch }, report);
  assert.equal(result.consistency, "qualified_target_dependencies_v1");
  assert.deepEqual(result.unsupported, []);
  return result;
}

// The keyed x channel of the first stage object of `kind`, as live.animation.set_keys edits it,
// with the snapshot's document fingerprint.
function stage(snapshot, kind) {
  const object = snapshot.stage_objects.find((item) => item.kind === kind);
  assert(object, `Missing native ${kind}`);
  const curve = object.curves.find((item) => item.channel === "x");
  assert(curve, `Missing keyed ${kind} x curve`);
  return {
    tool: "live.animation.set_keys",
    object_id: object.object_id,
    channel: "x",
    unit: "inch",
    curve,
    expected_fingerprint: snapshot.document_fingerprint,
  };
}

// The existing linear key at frame 10 set to `value`.
function edit(snapshot, target, value) {
  return {
    instance_id: snapshot.instance_id,
    scene_epoch: snapshot.scene_epoch,
    operation_id: randomUUID(),
    expected_fingerprint: target.expected_fingerprint,
    object_id: target.object_id,
    channel: target.channel,
    unit: target.unit,
    keys: [{ frame: 10, value, interpolation: "linear" }],
  };
}

function changed(result, after) {
  assert.equal(result.state, "completed");
  assert.equal(result.changed, true);
  assert.equal(result.undo_entry_added, true);
  assert.equal(result.keys.find((key) => key.frame === 10).value, after);
  assert.notEqual(result.before_fingerprint, result.after_fingerprint);
}

function metadataPreserved(before, after, frame, value) {
  const expected = structuredClone(before);
  const key = expected.keys.find((item) => item.frame === frame);
  assert(key, "Expected existing native key is missing");
  key.value = value;
  assert.deepEqual(after, expected, "A scalar edit changed untouched curve metadata");
}

function sameHistory(before, after) {
  assert.equal(after.history_count, before.history_count);
  assert.equal(after.history_index, before.history_index);
  assert.equal(after.dirty, before.dirty);
}

async function stageJourney(first, second, report) {
  const original = await inspect(first, report);
  const peer = await inspect(second, report);
  assert.deepEqual(peer, original, "Two SDK clients did not observe the same handles and snapshot");
  const nativeBefore = (await phase("snapshot")).native;
  const target = stage(original, "camera");
  const request = edit(original, target, 3);
  const applied = await success(first, target.tool, request, report);
  changed(applied, 3);
  const nativeAfter = (await phase("snapshot")).native;
  assert.equal(nativeAfter.history_count, nativeBefore.history_count + 1);
  assert.deepEqual(nativeAfter.camera_x.keys, [
    [0, 0],
    [10, 3],
  ]);
  assert.equal(nativeAfter.camera_x.midpoint, 1.5);
  assert.equal(nativeAfter.dirty, true);
  const observed = await inspect(second, report);
  metadataPreserved(target.curve, stage(observed, "camera").curve, 10, 3);
  await failure(second, target.tool, edit(peer, stage(peer, "camera"), 4), "stale_target", report);
  assert.deepEqual(await success(second, target.tool, request, report), applied);
  await failure(
    second,
    target.tool,
    { ...request, keys: [{ frame: 10, value: 4, interpolation: "linear" }] },
    "operation_conflict",
    report,
  );
  await redoPreservation(second, report, nativeBefore, nativeAfter);
  await close(first, report);
  assert.deepEqual(await success(second, target.tool, request, report), applied);
  const receipt = await success(
    second,
    "live.receipt",
    { operation_id: request.operation_id },
    report,
  );
  assert.equal(receipt.state, "completed");
  assert.deepEqual(receipt.result, applied);
  assert.equal((await phase("snapshot")).native.history_count, nativeAfter.history_count);
}

async function redoPreservation(client, report, original, applied) {
  const undone = (await phase("human-undo")).native;
  assert.deepEqual(
    undone.camera_x,
    original.camera_x,
    "Native Undo failed to restore the full curve",
  );
  const snapshot = await inspect(client, report);
  const target = stage(snapshot, "camera");
  const noChange = await success(client, target.tool, edit(snapshot, target, 1), report);
  assert.equal(noChange.changed, false);
  assert.equal(noChange.undo_entry_added, false);
  assert.equal(noChange.before_fingerprint, noChange.after_fingerprint);
  await failure(
    client,
    target.tool,
    { ...edit(snapshot, target, 2), unit: "degree" },
    "invalid_unit",
    report,
  );
  await failure(
    client,
    target.tool,
    { ...edit(snapshot, target, 2), channel: "path_position", unit: "percent" },
    "unsupported_target",
    report,
  );
  const rejected = (await phase("snapshot")).native;
  sameHistory(undone, rejected);
  assert.deepEqual(rejected.camera_x, undone.camera_x);
  const redone = (await phase("human-redo")).native;
  assert.deepEqual(redone.camera_x, applied.camera_x, "Native Redo branch was discarded");
  assert.equal(redone.history_count, applied.history_count);
  assert.equal(redone.history_index, applied.history_index);
}

async function staleHumanEdit(client, report) {
  const before = await inspect(client, report);
  const target = stage(before, "pegbar");
  const observed = (await phase("human-stage-edit")).native;
  await failure(client, target.tool, edit(before, target, 5), "stale_target", report);
  const after = (await phase("snapshot")).native;
  assert.deepEqual(after, observed, "Rejected stale edit changed native state or history");
}

// A locked camera or curve, read after the lock, refuses the edit before any change.
async function lockedTarget(client, report, kind) {
  const before = (await phase("snapshot")).native;
  const locked = (await phase(`${kind}-lock`)).native;
  assert.equal(kind === "camera" ? locked.camera_locked : locked.camera_x.editor_locked, true);
  sameHistory(before, locked);
  const snapshot = await inspect(client, report);
  const target = stage(snapshot, "camera");
  await failure(client, target.tool, edit(snapshot, target, 6), "locked", report);
  assert.deepEqual((await phase("snapshot")).native, locked);
  assert.deepEqual((await phase(`${kind}-unlock`)).native, before);
}

// A cycle on a stage base channel keeps the scene qualified, as the detached
// tools admit it.
async function cycleStaysQualified(client, report) {
  const snapshot = await inspect(client, report);
  const before = (await phase("snapshot")).native;
  const cycled = (await phase("cycle-enable")).native;
  assert.equal(cycled.camera_x.cycle, true);
  sameHistory(before, cycled);
  const qualified = await success(
    client,
    "live.inspect",
    { scene_epoch: snapshot.scene_epoch },
    report,
  );
  assert.deepEqual(qualified.unsupported, []);
  assert.deepEqual((await phase("snapshot")).native, cycled);
  assert.deepEqual((await phase("cycle-disable")).native, before);
}

async function restrictionsPreserveRedo(client, report) {
  const applied = (await phase("snapshot")).native;
  const undone = (await phase("human-undo")).native;
  await lockedTarget(client, report, "camera");
  await lockedTarget(client, report, "curve");
  await cycleStaysQualified(client, report);
  assert.deepEqual((await phase("snapshot")).native, undone);
  const redone = (await phase("human-redo")).native;
  assert.deepEqual(redone.keyed_blur, applied.keyed_blur);
  assert.equal(redone.history_count, applied.history_count);
  assert.equal(redone.history_index, applied.history_index);
}

async function dependencyChanges(client, report) {
  const snapshot = await inspect(client, report);
  const camera = stage(snapshot, "camera");
  const previous = (await phase("snapshot")).native;
  const resized = (await phase("camera-size-edit")).native;
  sameHistory(previous, resized);
  assert.equal(resized.camera_width_in, previous.camera_width_in + 0.125);
  await failure(client, camera.tool, edit(snapshot, camera, 4), "stale_target", report);
}

async function excludedArtwork(client, report) {
  const snapshot = await inspect(client, report);
  const before = (await phase("snapshot")).native;
  const changedArtwork = (await phase("excluded-artwork-edit")).native;
  sameHistory(before, changedArtwork);
  assert.notDeepEqual(changedArtwork.art_pixel, before.art_pixel);
  assert.notDeepEqual(changedArtwork.art_palette, before.art_palette);
  assert.deepEqual(changedArtwork.art_pixel, [211, 31, 77, 255]);
  assert.deepEqual(changedArtwork.art_palette, [17, 149, 233, 255]);
  const after = await inspect(client, report);
  assert.equal(
    after.document_fingerprint,
    snapshot.document_fingerprint,
    "Excluded artwork content was incorrectly represented as a document dependency",
  );
  assert.equal(after.consistency, "qualified_target_dependencies_v1");
}

// A handle the membership change retired is refused as target_deleted, also with the fingerprint
// of a fresh inspection.
async function membershipRetirement(client, report, name, choose) {
  const before = await inspect(client, report);
  const target = choose(before);
  const observed = (await phase(name)).native;
  const after = await inspect(client, report);
  await failure(
    client,
    target.tool,
    { ...edit(after, target, 7), expected_fingerprint: after.document_fingerprint },
    "target_deleted",
    report,
  );
  const replacement = choose(after);
  assert.notEqual(replacement.object_id ?? replacement.fx_id, target.object_id ?? target.fx_id);
  assert.deepEqual((await phase("snapshot")).native, observed);
}

async function sceneRetirement(client, report) {
  const before = await inspect(client, report);
  const target = stage(before, "camera");
  const absent = (await phase("scene-null")).native;
  assert.equal(absent.scene_present, false);
  await failure(
    client,
    "live.inspect",
    { scene_epoch: before.scene_epoch },
    "scene_changed",
    report,
  );
  await phase("scene-reinstate");
  await failure(client, target.tool, edit(before, target, 9), "scene_changed", report);
  const reinstated = await inspect(client, report);
  assert.notEqual(reinstated.scene_epoch, before.scene_epoch);
  assert.notEqual(stage(reinstated, "camera").object_id, target.object_id);
  await phase("history-reset");
  await failure(
    client,
    "live.inspect",
    { scene_epoch: reinstated.scene_epoch },
    "scene_changed",
    report,
  );
  const reset = await inspect(client, report);
  assert.notEqual(reset.scene_epoch, reinstated.scene_epoch);
  assert.equal((await phase("snapshot")).native.history_count, 0);
}

async function destructiveSceneReplacement(client, report) {
  const before = await inspect(client, report);
  const replaced = (await phase("scene-replace")).native;
  assert.equal(replaced.original_scene_current, false);
  await failure(
    client,
    "live.inspect",
    { scene_epoch: before.scene_epoch },
    "scene_changed",
    report,
  );
  const newScene = await inspect(client, report);
  assert.notEqual(newScene.scene_epoch, before.scene_epoch);
  assert(newScene.stage_objects.every((item) => item.curves.length === 0));
  const restored = (await phase("scene-reinstate")).native;
  assert.equal(restored.original_scene_current, true);
  await failure(
    client,
    "live.inspect",
    { scene_epoch: newScene.scene_epoch },
    "scene_changed",
    report,
  );
  const cleared = await inspect(client, report);
  assert(
    cleared.stage_objects.every((item) => item.curves.length === 0),
    "Native New Scene clears the retired scene before its pointer can be reinstated",
  );
}

// The document a snapshot describes, with every handle replaced by its order of first appearance:
// an undone removal gives the member a new handle (R-O4), and view state is not content.
const CONTENT = [
  "scene",
  "levels",
  "columns",
  "stage_objects",
  "fx",
  "scene_properties",
  "camera_roles",
  "scene_content",
];
// A linked group is named by its first member's handle (fxlink_<handle>).
const HANDLE = /^(fxlink_)?[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/;

function content(snapshot) {
  const order = new Map();
  return JSON.stringify(
    CONTENT.map((section) => snapshot[section]),
    (key, value) => {
      if (key === "dirty") return undefined;
      if (typeof value !== "string" || !HANDLE.test(value)) return value;
      if (!order.has(value)) order.set(value, `#${order.size}`);
      return order.get(value);
    },
  );
}

// Equal texts, or a failure that shows both around their first difference.
function same(actual, expected, message) {
  if (actual === expected) return;
  let at = 0;
  while (actual[at] === expected[at]) at += 1;
  const around = (text) => text.slice(Math.max(0, at - 160), at + 160);
  assert.fail(`${message}\n  now:    ${around(actual)}\n  wanted: ${around(expected)}`);
}

// The W4 exit proof for one advertised edit: after it was applied (`before` was read just before
// it), the agent undoes it and the document is what it was, then redoes it and the document is
// what the edit made it.
async function roundTrip(slot, tool, before, result, report) {
  const step = (snapshot) => ({
    instance_id: snapshot.instance_id,
    scene_epoch: snapshot.scene_epoch,
    operation_id: randomUUID(),
    entry_id: result.history.entry_id,
    history_token: snapshot.history.token,
  });
  const after = await inspect(slot, report);
  await success(slot, "live.history.undo", step(after), report);
  const undone = await inspect(slot, report);
  same(content(undone), content(before), `${tool}: agent undo did not restore the scene`);
  await success(slot, "live.history.redo", step(undone), report);
  const redone = await inspect(slot, report);
  same(content(redone), content(after), `${tool}: agent redo did not reapply the edit`);
  report.round_trips.push(tool);
}

function journeyHelpers(report) {
  return {
    phase,
    stage,
    edit,
    roundTrip: (slot, tool, before, result) => roundTrip(slot, tool, before, result, report),
    call: (slot, name, args) => call(slot, name, args, report),
    inspect: (slot) => inspect(slot, report),
    success: (slot, name, args) => success(slot, name, args, report),
    failure: (slot, name, args, code) => failure(slot, name, args, code, report),
  };
}

async function journey(context, report, slots) {
  assert.equal((await verifyLiveSecurity(context, phase)).status, "passed");
  await connectPair(context, report, slots);
  report.concurrent_clients = 2;
  const [first, second] = slots;
  const capabilities = await success(first, "live.capabilities", {}, report);
  assert.equal(capabilities.mode, "edit");
  assert.equal(capabilities.protocol, "groundzero-live-v2");
  const status = await success(second, "live.status", {}, report);
  assert.deepEqual(status.build, capabilities.build);
  report.capabilities_build = capabilities.build;
  assert(capabilities.fingerprint_exclusions.includes("pixels"));
  assert(capabilities.fingerprint_exclusions.includes("palette_colors_and_animation"));
  await undoJourney(journeyHelpers(report), first, second);
  await sessionJourney(journeyHelpers(report), first, second);
  await recoveryJourney(journeyHelpers(report), first);
  await queuedBesidePerson(journeyHelpers(report), first, second);
  report.queued_beside_person_observed = true;
  await stageJourney(first, second, report);
  await blurParameters(journeyHelpers(report), second);
  await restrictionsPreserveRedo(second, report);
  await staleHumanEdit(second, report);
  await dependencyChanges(second, report);
  await fxDependencies(journeyHelpers(report), second);
  await fxGraph(journeyHelpers(report), second);
  await excludedArtwork(second, report);
  await membershipRetirement(second, report, "peg-reinsert", (snapshot) =>
    stage(snapshot, "pegbar"),
  );
  await fxRefusals(journeyHelpers(report), second);
  // The stage journey closed the first client; the domain journeys run with two again.
  const partner = await connect(context, "domains");
  slots.push(partner);
  report.clients = slots.length;
  await sheetJourney(journeyHelpers(report), partner, second);
  await levelSettingsJourney(journeyHelpers(report), partner, second);
  await drawingJourney(journeyHelpers(report), partner, second);
  await close(partner, report);
  await coreToolsetClient(context, report, slots);
  await sceneRetirement(second, report);
  const before = (await phase("snapshot")).native;
  const stopped = (await phase("stop")).native;
  assert.deepEqual(stopped, before, "Stopping the bridge changed native scene state");
  await failure(second, "live.status", {}, "LIVE_UNAVAILABLE", report);
  await close(second, report);
  const stoppedEdit = await stopDuringCommit(context, report, slots);
  await activeShutdown(context, report, slots, stoppedEdit);
}

// A client started with --toolsets core lists the core live tools only (connect compares the
// list) and is refused every other advertised tool by the adapter, before the editor sees it.
async function coreToolsetClient(context, report, slots) {
  const client = await connect(context, "core-toolset", { toolsets: ["core"] });
  slots.push(client);
  report.clients = slots.length;
  const hidden = tools.filter((name) => liveToolset(name) !== "core");
  assert(hidden.includes("live.cells.set") && !client.listed.includes("live.cells.set"));
  const status = await success(client, "live.status", {}, report);
  const before = (await phase("snapshot")).native;
  for (const name of hidden) {
    await failure(client, name, { scene_epoch: status.scene_epoch }, "TOOLSET_DISABLED", report);
  }
  assert.deepEqual((await phase("snapshot")).native, before);
  report.core_toolset_refusals = hidden.length;
  await close(client, report);
}

async function connectPair(context, report, slots) {
  const results = await Promise.allSettled([connect(context, "first"), connect(context, "second")]);
  for (const result of results) {
    if (result.status === "fulfilled") slots.push(result.value);
  }
  report.clients = slots.length;
  for (const result of results) {
    if (result.status === "rejected") throw result.reason;
  }
  report.catalog = slots[0].listed;
  report.concurrent_connections_observed = true;
}

async function stopDuringCommit(context, report, slots) {
  await phase("restart");
  const client = await connect(context, "history-stop");
  slots.push(client);
  report.clients = slots.length;
  const snapshot = await inspect(client, report);
  const target = stage(snapshot, "camera");
  const previous = target.curve.keys.find((item) => item.frame === 10).value;
  const value = previous + 2;
  const before = (await phase("arm-stop-on-history")).native;
  const response = await call(client, target.tool, edit(snapshot, target, value), report);
  if (response.isError) {
    assert.equal(response.structuredContent.error.code, "LIVE_UNAVAILABLE");
    assert.equal(response.structuredContent.error.details.outcome_unknown, true);
  } else {
    changed(response.structuredContent, previous, value);
  }
  const observed = await phase("snapshot");
  assert.equal(observed.stop_during_history, true);
  const after = observed.native;
  assert.equal(after.history_count, before.history_count + 1);
  assert.equal(after.history_index, before.history_index + 1);
  assert.deepEqual(after.camera_x.keys, [
    [0, 0],
    [10, value],
  ]);
  assert.equal(after.camera_x.midpoint, value / 2);
  assert.equal(after.dirty, true);
  assert.deepEqual((await phase("human-undo")).native.camera_x, before.camera_x);
  assert.deepEqual((await phase("human-redo")).native.camera_x, after.camera_x);
  assert.equal((await phase("snapshot")).native.history_count, after.history_count);
  await failure(client, "live.status", {}, "LIVE_UNAVAILABLE", report);
  await close(client, report);
  report.stop_during_commit_observed = true;
  return { curve: target.curve, value };
}

// The last editor session is found through the per-user discovery directory, as the
// panel's setup lines connect: --live-discover, then live.attach if several editors listen.
// A quitting editor still answers status from its cached observations until its quit closes
// the connection: the connector must report it gone within two seconds.
async function unavailableSoon(slot, report) {
  for (let attempt = 0; attempt < 40; attempt += 1) {
    const response = await call(slot, "live.status", {}, report);
    if (response.isError === true) {
      assert.equal(response.structuredContent.error.code, "LIVE_UNAVAILABLE");
      return;
    }
    await new Promise((resolve) => {
      setTimeout(resolve, 50);
    });
  }
  assert.fail("The live connector still answered two seconds after the editor shut down");
}

async function activeShutdown(context, report, slots, stoppedEdit) {
  const restarted = await phase("restart-discover");
  const client = await connect(context, "shutdown", { discover: true });
  slots.push(client);
  report.clients = slots.length;
  const status = await success(client, "live.status", {}, report);
  if (status.instance_id !== restarted.instance_id) {
    await success(client, "live.attach", { instance_id: restarted.instance_id }, report);
  }
  report.discovered = true;
  const snapshot = await inspect(client, report);
  metadataPreserved(stoppedEdit.curve, stage(snapshot, "camera").curve, 10, stoppedEdit.value);
  await destructiveSceneReplacement(client, report);
  report.handoff = await handoffJourney(journeyHelpers(report), context, client);
  const before = (await phase("snapshot")).native;
  assert.deepEqual((await phase("shutdown")).native, before);
  await unavailableSoon(client, report);
  await assert.rejects(readFile(context.session), { code: "ENOENT" });
  report.active_shutdown_observed = true;
}

async function main() {
  const context = options();
  const report = { status: "failed", clients: 0, clients_closed: 0, calls: [], round_trips: [] };
  const slots = [];
  try {
    await journey(context, report, slots);
    report.status = "passed";
  } catch (error) {
    report.error = String(error.stack ?? error);
  } finally {
    const results = await Promise.allSettled(slots.map((slot) => close(slot, report)));
    for (const result of results) {
      if (result.status === "rejected") {
        report.status = "failed";
        report.close_error = String(result.reason);
      }
    }
    await writeFile(join(context.evidence, "sdk.json"), JSON.stringify(report, null, 2) + "\n");
    input.close();
  }
  if (report.status !== "passed") throw new Error(report.error ?? report.close_error);
}

main().catch((error) => {
  process.stderr.write(`live-sdk-fixture: ${error.stack ?? error}\n`);
  process.exitCode = 1;
});
