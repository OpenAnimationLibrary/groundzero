import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";
import { mkdir, readFile } from "node:fs/promises";
import { basename, join, relative } from "node:path";
import { Client } from "@modelcontextprotocol/client";
import { StdioClientTransport } from "@modelcontextprotocol/client/stdio";

// The handoff of a saved draft to the live editor (contract w4-live-core, item 14; J16): the
// detached server builds a scene and saves a package inside the folder the person granted, the
// live client opens it by the package's own digest, the person edits, the agent's earlier
// fingerprint is refused, and after a new inspection its next edit is applied.

const SHA256 = /^[0-9a-f]{64}$/;
const BUILT_KEYS = [
  [0, 0],
  [10, 1],
];

// A detached server whose workspace lies inside the granted folder.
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
      "all",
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
  assert.equal(native.dirty, false);
  assert.equal(native.history_count, 0);
  assert.deepEqual(native.camera_x_keys, BUILT_KEYS);
  await io.failure(client, "live.inspect", { scene_epoch: before.scene_epoch }, "scene_changed");
  const agent = await io.inspect(client);
  assert.notEqual(agent.scene_epoch, before.scene_epoch);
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

/** Build a package detached, open it live, and edit after the person did.
 *
 * Args:
 *   io: phase, inspect, stage, edit, success and failure helpers bound to the report.
 *   context: The adapter and executable paths and the folder the editor granted.
 *   client: The live SDK client.
 * Returns:
 *   The package's scene digest, the detached tools that built it, and the camera keys the
 *   editor held at the end.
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
    return { package_sha256: built.sha256, detached: server.used, final_keys: final.camera_x_keys };
  } finally {
    await server.close();
  }
}
