import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";
import { mkdir, readFile } from "node:fs/promises";
import { basename, join, relative } from "node:path";
import { setTimeout as delay } from "node:timers/promises";
import { Client } from "@modelcontextprotocol/client";
import { StdioClientTransport } from "@modelcontextprotocol/client/stdio";

// The handoff of a saved draft to the live editor (contract w4-live-core, item 14; J16): the
// detached server builds a scene and saves a package inside the folder the person granted, the
// live client opens it by the package's own digest, the person edits, the agent's earlier
// fingerprint is refused, and after a new inspection its next edit is applied. The other tools
// that need a granted folder then run once each on the opened scene: an import, a save, a digest.

const SHA256 = /^[0-9a-f]{64}$/;
const BUILT_KEYS = [
  [0, 0],
  [10, 1],
];

// A detached server whose workspace lies inside the granted folder. The hand-off uses only
// core tools, and every toolset together lists more tools than a session may expose.
async function detachedServer(context) {
  const workspace = join(context.root, "workspace");
  await mkdir(workspace);
  const client = new Client(
    { name: "groundzero-handoff-detached", version: "1.0.0" },
    { versionNegotiation: { mode: { pin: "2026-07-28" } } },
  );
  const transport = new StdioClientTransport({
    command: process.execPath,
    args: [
      context.adapter,
      "--executable",
      context.executable,
      "--workspace",
      workspace,
      "--toolsets",
      "core",
    ],
    env: { ...process.env },
    stderr: "inherit",
  });
  await client.connect(transport);
  const used = [];
  let operations = 0;
  const call = async (name, args) => {
    const response = await client.callTool({
      name,
      arguments: { ...args, operation_id: `handoff-${++operations}` },
    });
    assert.notEqual(response.isError, true, JSON.stringify(response.structuredContent));
    used.push(name);
    return response.structuredContent;
  };
  return { call, used, workspace, close: () => client.close() };
}

// A scene whose camera x is keyed at frames 0 and 10, saved as a self-contained package.
async function buildPackage(server, context) {
  const created = await server.call("scene.create", {
    name: "Handoff",
    width_px: 32,
    height_px: 32,
    width_in: 32 / 120,
    height_in: 32 / 120,
    frame_rate: 24,
  });
  const keyed = await server.call("animation.set_keys", {
    document_id: created.document_id,
    expected_revision: created.revision,
    object_id: created.camera.object_id,
    channel: "x",
    unit: "inch",
    keys: BUILT_KEYS.map(([frame, value]) => ({ frame, value, interpolation: "linear" })),
  });
  const saved = await server.call("scene.save_copy", {
    document_id: created.document_id,
    expected_revision: keyed.revision,
    directory: join(server.workspace, "handoff"),
  });
  const manifest = JSON.parse(await readFile(saved.manifest_path, "utf8"));
  const scene = manifest.files.find((file) => file.path === manifest.scene_file);
  assert.match(scene.sha256, SHA256);
  return {
    path: relative(context.root, saved.scene_path).replaceAll("\\", "/"),
    sha256: scene.sha256,
  };
}

function write(snapshot) {
  return {
    instance_id: snapshot.instance_id,
    scene_epoch: snapshot.scene_epoch,
    operation_id: randomUUID(),
    expected_fingerprint: snapshot.document_fingerprint,
  };
}

// The inspect with the epoch from before the open is refused as scene_changed. A request that
// reaches the editor while it still finishes the load is answered gui_busy before its epoch is
// looked at (W7F-1), so the probe asks again until the busy reasons clear, up to 10 s, and
// fails naming them if they do not.
async function staleInspectRefused(io, client, staleEpoch) {
  let reasons = [];
  for (let attempt = 0; attempt < 100; attempt += 1) {
    const response = await io.call(client, "live.inspect", { scene_epoch: staleEpoch });
    assert.equal(response.isError, true, "An inspect of a replaced scene unexpectedly succeeded");
    const { code, details } = response.structuredContent.error;
    if (code !== "gui_busy") {
      assert.equal(code, "scene_changed", JSON.stringify(response.structuredContent));
      return;
    }
    reasons = details?.reasons ?? [];
    await delay(100);
  }
  assert.fail(`The editor stayed busy after the open: ${JSON.stringify(reasons)}`);
}

// The live open: a path that leaves the folder and another file's digest are refused; the
// package's digest opens it in a new epoch with an empty history, as the editor itself reports.
async function openPackage(io, client, root, built) {
  const before = await io.inspect(client);
  const open = (fields) => ({
    ...write(before),
    source: "path",
    root,
    path: built.path,
    expected_sha256: built.sha256,
    unsaved_policy: "cancel_if_dirty",
    ...fields,
  });
  await io.failure(
    client,
    "live.document.open",
    open({ path: "../scene.tnz" }),
    "permission_denied",
  );
  await io.failure(
    client,
    "live.document.open",
    open({ expected_sha256: "0".repeat(64) }),
    "handoff_unqualified",
  );
  const opened = await io.success(client, "live.document.open", open({}));
  assert.equal(opened.outcome, "opened", JSON.stringify(opened));
  assert.equal(opened.state, "completed");
  assert.equal(opened.history_reset, true);
  assert.equal(opened.previous_epoch, before.scene_epoch);
  assert.deepEqual(opened.saved, { written: 0, unchanged: 0, failed: 0 });
  assert.equal(opened.document.root, root);
  assert.equal(opened.document.path, built.path);
  assert.equal(opened.document.sha256, built.sha256);
  assert.equal(opened.resources.missing, 0);
  assert.equal(opened.resources.outside_roots, 0);
  assert.match(opened.resources.manifest_sha256, SHA256);
  const native = (await io.phase("handoff-open")).handoff;
  assert.equal(native.scene_sha256, built.sha256, "The editor holds another scene file");
  assert.equal(native.untitled, false);
  assert.equal(native.project_current, true);
  assert.equal(native.dirty, false);
  assert.equal(native.history_count, 0);
  assert.deepEqual(native.camera_x_keys, BUILT_KEYS);
  await staleInspectRefused(io, client, before.scene_epoch);
  const agent = await io.inspect(client);
  assert.notEqual(agent.scene_epoch, before.scene_epoch);
  assert.equal(opened.scene_epoch, agent.scene_epoch, "The open's receipt names the old epoch");
  return agent;
}

// SCN-03 #1: detached work beside the person's unsaved live scene leaves that scene alone.
async function detachedBesideDirtyScene(io, client, server, fresh) {
  const draft = await server.call("scene.create", {
    name: "Beside",
    width_px: 32,
    height_px: 32,
    width_in: 32 / 120,
    height_in: 32 / 120,
    frame_rate: 24,
  });
  await server.call("scene.discard", {
    document_id: draft.document_id,
    expected_revision: draft.revision,
  });
  const after = await io.inspect(client);
  assert.equal(after.document_fingerprint, fresh.document_fingerprint);
  assert.equal(after.document.dirty, true);
}

function importRequest(snapshot, root, fields) {
  return {
    ...write(snapshot),
    root,
    source_directory: "src",
    sequence_prefix: "seq",
    sequence_extension: "png",
    name: "seq",
    storage: "link",
    on_existing: "refuse",
    dpi_policy: "value",
    dpi: 120,
    on_gap: "refuse",
    exposure: "new_column",
    start_frame: 0,
    ...fields,
  };
}

// One import of the two-frame sequence: the result's handles and fingerprint are the ones the
// next inspection shows, with the level's two drawings exposed from frame 0 in its column.
async function importOnce(io, client, root) {
  const before = await io.inspect(client);
  const imported = await io.success(client, "live.intake.import", importRequest(before, root, {}));
  assert.equal(imported.outcome, "created", JSON.stringify(imported));
  assert.equal(imported.name, "seq");
  assert.equal(imported.storage, "link");
  assert.equal(imported.drawings, 2);
  assert.equal(imported.dpi, 120);
  assert.equal(imported.copied_files, null);
  assert.equal(imported.files_kept_on_undo, false);
  assert.equal(imported.changed, true);
  assert.equal(imported.undo_entry_added, true);
  assert.deepEqual(
    [imported.exposure.start_frame, imported.exposure.length, imported.history.entries_added],
    [0, 2, 1],
  );
  const after = await io.inspect(client);
  assert.equal(after.document_fingerprint, imported.after_fingerprint);
  const level = after.levels.find((item) => item.level_id === imported.level_id);
  assert.equal(level.name, "seq");
  assert.equal(level.drawing_count, 2);
  const column = after.columns.find((item) => item.column_id === imported.exposure.column_id);
  assert.deepEqual(
    column.exposures.map((cell) => [cell.level_id, cell.start, cell.drawing_id.number]),
    [
      [level.level_id, 0, 1],
      [level.level_id, 1, 2],
    ],
  );
  return { before, imported, after };
}

// live.intake.import: the two-frame PNG sequence the runner put under src/ becomes a linked
// level in a new column; a folder outside is refused. On the package's sheet, which has no
// column, the agent's undo removes the level and its cells and the editor keeps one empty
// column; from that sheet the import is one step the agent undoes and redoes exactly.
async function importSequence(io, client, root) {
  const start = await io.inspect(client);
  await io.failure(
    client,
    "live.intake.import",
    importRequest(start, root, { source_directory: ".." }),
    "path_denied",
  );
  const first = await importOnce(io, client, root);
  await io.success(client, "live.history.undo", {
    instance_id: first.after.instance_id,
    scene_epoch: first.after.scene_epoch,
    operation_id: randomUUID(),
    entry_id: first.imported.history.entry_id,
    history_token: first.after.history.token,
  });
  const undone = await io.inspect(client);
  assert.deepEqual(undone.levels, []);
  assert(undone.columns.length > 0, "The sheet has no column to import beside");
  assert(undone.columns.every((column) => column.exposures.length === 0));
  const second = await importOnce(io, client, root);
  await io.roundTrip(client, "live.intake.import", second.before, second.imported);
}

// live.document.save and live.document.hash: scene_only writes the opened scene file in place
// and leaves the scene clean; the digest the save reports is the one the hash tool computes and
// the one of the file the editor holds; paths that leave the folder are refused or denied.
async function saveAndHash(io, client, root, built) {
  const before = await io.inspect(client);
  await io.failure(
    client,
    "live.document.save",
    { ...write(before), mode: "save_as", root, path: "../outside.tnz" },
    "permission_denied",
  );
  const saved = await io.success(client, "live.document.save", {
    ...write(before),
    mode: "scene_only",
  });
  assert.equal(saved.outcome, "saved", JSON.stringify(saved));
  assert.equal(saved.state, "completed");
  assert.equal(saved.written, 1);
  assert.equal(saved.failed, 0);
  assert.deepEqual(saved.failures, []);
  assert.equal(saved.dirty_after, false);
  assert.match(saved.manifest_sha256, SHA256);
  assert.equal(saved.document.root, root);
  assert.equal(saved.document.path, built.path);
  assert.match(saved.document.sha256, SHA256);
  assert.notEqual(saved.document.sha256, built.sha256);
  const hashed = await io.success(client, "live.document.hash", {
    files: [
      { root, path: built.path },
      { root, path: "../outside.tnz" },
    ],
  });
  const [scene, outside] = hashed.files;
  assert.equal(scene.content_sha256, saved.document.sha256);
  assert(["computed", "cached"].includes(scene.hash_state), scene.hash_state);
  assert(scene.size > 0);
  assert.equal(outside.hash_state, "denied");
  assert.equal(outside.content_sha256, null);
  const native = (await io.phase("handoff-reinspect")).handoff;
  assert.equal(native.scene_sha256, saved.document.sha256);
  assert.equal(native.dirty, false);
  assert.equal(native.levels, 1);
  return saved.document.sha256;
}

/** Build a package detached, open it live, edit after the person did, import, save and hash.
 *
 * Args:
 *   io: phase, inspect, stage, edit, success and failure helpers bound to the report.
 *   context: The adapter and executable paths and the folder the editor granted.
 *   client: The live SDK client.
 * Returns:
 *   The package's scene digest, the detached tools that built it, the camera keys the editor
 *   held at the end and the digest of the scene file the live save wrote.
 */
export async function handoffJourney(io, context, client) {
  const root = basename(context.root);
  const server = await detachedServer(context);
  try {
    const built = await buildPackage(server, context);
    const agent = await openPackage(io, client, root, built);
    const target = io.stage(agent, "camera");
    const edited = (await io.phase("handoff-artist-edit")).handoff;
    assert.deepEqual(edited.camera_x_keys, [BUILT_KEYS[0], [10, 1.25]]);
    assert.equal(edited.dirty, true);
    assert.equal(edited.history_count, 1);
    await io.failure(client, target.tool, io.edit(agent, target, 3), "stale_target");
    assert.deepEqual((await io.phase("handoff-reinspect")).handoff, edited);
    const fresh = await io.inspect(client);
    assert.notEqual(fresh.document_fingerprint, agent.document_fingerprint);
    await detachedBesideDirtyScene(io, client, server, fresh);
    const next = io.stage(fresh, "camera");
    const applied = await io.success(client, next.tool, io.edit(fresh, next, 3));
    assert.equal(applied.changed, true);
    assert.equal(applied.undo_entry_added, true);
    const final = (await io.phase("handoff-reinspect")).handoff;
    assert.deepEqual(final.camera_x_keys, [BUILT_KEYS[0], [10, 3]]);
    assert.equal(final.history_count, 2);
    await importSequence(io, client, root);
    return {
      package_sha256: built.sha256,
      detached: server.used,
      final_keys: final.camera_x_keys,
      saved_sha256: await saveAndHash(io, client, root, built),
    };
  } finally {
    await server.close();
  }
}
