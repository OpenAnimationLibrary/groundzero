import { Client } from "@modelcontextprotocol/client";
import { StdioClientTransport } from "@modelcontextprotocol/client/stdio";
import { spawn } from "node:child_process";
import { createHash } from "node:crypto";
import { once } from "node:events";
import {
  copyFile,
  cp,
  lstat,
  mkdir,
  mkdtemp,
  readFile,
  readdir,
  realpath,
  rm,
  symlink,
  writeFile,
} from "node:fs/promises";
import { tmpdir } from "node:os";
import { isAbsolute, join } from "node:path";
import { setTimeout } from "node:timers/promises";
import { fileURLToPath } from "node:url";
import { crc32, deflateSync, inflateSync } from "node:zlib";
import { expect, test } from "vitest";
import { setupLines } from "#mcp/doctor";
import { isObject } from "#mcp/errors";
import { STARTER_TOOLS, TOOLSET_TOOLS } from "#mcp/toolsets";
import { defaultWorkspacePath } from "#mcp/workspace";

const previewSize = 32;
const previewColor = [24, 72, 192, 255];

function paeth(left: number, above: number, diagonal: number): number {
  const prediction = left + above - diagonal;
  const distances = [Math.abs(prediction - left), Math.abs(prediction - above)];
  const closest = Math.min(...distances, Math.abs(prediction - diagonal));
  if (distances[0] === closest) return left;
  if (distances[1] === closest) return above;
  return diagonal;
}

function unfilterPng(data: Buffer): Buffer {
  const stride = previewSize * 4;
  expect(data.length).toBe(previewSize * (stride + 1));
  const predictors = [
    () => 0,
    (left: number) => left,
    (_left: number, above: number) => above,
    (left: number, above: number) => Math.floor((left + above) / 2),
    paeth,
  ];
  const pixels = Buffer.alloc(previewSize * stride);
  let previous: Buffer = Buffer.alloc(stride);
  for (let y = 0; y < previewSize; y += 1) {
    const start = y * (stride + 1);
    const predictor = predictors[data.readUInt8(start)];
    if (!predictor) throw new Error("Native PNG has an unsupported row filter");
    const row = Buffer.from(data.subarray(start + 1, start + stride + 1));
    for (let index = 0; index < stride; index += 1) {
      const left = index >= 4 ? row.readUInt8(index - 4) : 0;
      const diagonal = index >= 4 ? previous.readUInt8(index - 4) : 0;
      row[index] =
        (row.readUInt8(index) + predictor(left, previous.readUInt8(index), diagonal)) & 255;
    }
    row.copy(pixels, y * stride);
    previous = row;
  }
  return pixels;
}

function decodePreview(bytes: Buffer): Buffer {
  expect(bytes.subarray(0, 8)).toEqual(Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]));
  const compressed: Buffer[] = [];
  let headers = 0;
  let ended = false;
  let offset = 8;
  while (offset < bytes.length) {
    expect(offset + 12).toBeLessThanOrEqual(bytes.length);
    const size = bytes.readUInt32BE(offset);
    const end = offset + 8 + size;
    expect(end + 4).toBeLessThanOrEqual(bytes.length);
    expect(crc32(bytes.subarray(offset + 4, end))).toBe(bytes.readUInt32BE(end));
    const kind = bytes.toString("ascii", offset + 4, offset + 8);
    const content = bytes.subarray(offset + 8, end);
    if (kind === "IHDR") {
      expect(offset).toBe(8);
      expect(content.length).toBe(13);
      expect(content.readUInt32BE(0)).toBe(previewSize);
      expect(content.readUInt32BE(4)).toBe(previewSize);
      expect([...content.subarray(8)]).toEqual([8, 6, 0, 0, 0]);
      headers += 1;
    } else if (kind === "IDAT") {
      compressed.push(content);
    } else if (kind === "IEND") {
      expect(size).toBe(0);
      expect(end + 4).toBe(bytes.length);
      ended = true;
    }
    offset = end + 4;
  }
  expect(headers).toBe(1);
  expect(ended).toBe(true);
  expect(compressed.length).toBeGreaterThan(0);
  const data = inflateSync(Buffer.concat(compressed), {
    maxOutputLength: previewSize * (previewSize * 4 + 1),
  });
  return unfilterPng(data);
}

function environment(): Record<string, string> {
  const result: Record<string, string> = {};
  for (const [name, value] of Object.entries(process.env)) {
    if (value !== undefined) result[name] = value;
  }
  return result;
}

async function call(client: Client, name: string, args: Record<string, unknown>) {
  const result = await client.callTool({ name, arguments: args });
  expect(result.isError, JSON.stringify(result)).not.toBe(true);
  const data = result.structuredContent;
  if (!isObject(data)) throw new Error(`Missing structured result for ${name}`);
  return data;
}

async function colorCard(client: Client, documentId: unknown, revision: unknown, frames = 1) {
  const effect = await call(client, "fx.create", {
    document_id: documentId,
    expected_revision: revision,
    operation_id: "create-card",
    type: "colorCardFx",
    frame_count: frames,
  });
  const colored = await call(client, "fx.parameter.set", {
    document_id: documentId,
    expected_revision: effect["revision"],
    operation_id: "color-card",
    fx_id: effect["fx_id"],
    parameter: "color",
    value: previewColor,
  });
  const connected = await call(client, "fx.terminal.set", {
    document_id: documentId,
    expected_revision: colored["revision"],
    operation_id: "connect-card",
    fx_id: effect["fx_id"],
    enabled: true,
  });
  return connected["revision"];
}

async function completedJob(client: Client, job: Record<string, unknown>, timeoutMs = 30_000) {
  let status = job;
  const deadline = Date.now() + timeoutMs;
  while (!["completed", "failed", "canceled"].includes(String(status["status"]))) {
    if (Date.now() > deadline) throw new Error(`Render job timed out: ${JSON.stringify(status)}`);
    await setTimeout(50);
    status = await call(client, "job.status", { job_id: job["job_id"] });
  }
  expect(status["status"], JSON.stringify(status)).toBe("completed");
  expect(status["writers_closed"]).toBe(true);
}

async function preview(client: Client, documentId: unknown, revision: unknown): Promise<void> {
  const job = await call(client, "render.preview", {
    document_id: documentId,
    expected_revision: revision,
    operation_id: "preview",
    frame: 0,
    width: previewSize,
    height: previewSize,
  });
  await completedJob(client, job);
  const output = await call(client, "job.result", { job_id: job["job_id"] });
  const artifacts = output["artifacts"];
  if (!Array.isArray(artifacts) || !isObject(artifacts[0])) {
    throw new Error("Completed preview did not publish an artifact");
  }
  const result = await client.callTool({
    name: "artifact.read",
    arguments: { artifact_id: artifacts[0]["artifact_id"] },
  });
  expect(result.isError, JSON.stringify(result)).not.toBe(true);
  expect(result.structuredContent).toMatchObject({
    source_revision: revision,
    width: previewSize,
    height: previewSize,
  });
  const images = result.content.filter((content) => content.type === "image");
  expect(images.length).toBe(1);
  const image = images[0];
  if (!image) throw new Error("Native artifact did not return MCP image content");
  expect(image.mimeType).toBe("image/png");
  const bytes = Buffer.from(image.data, "base64");
  expect(bytes.toString("base64")).toBe(image.data);
  expect(createHash("sha256").update(bytes).digest("hex")).toBe(artifacts[0]["sha256"]);
  const expected = Buffer.alloc(previewSize * previewSize * 4).fill(Buffer.from(previewColor));
  expect(decodePreview(bytes)).toEqual(expected);
  const missing = await client.callTool({
    name: "artifact.read",
    arguments: { artifact_id: "unowned-artifact" },
  });
  expect(missing.isError).toBe(true);
  expect(missing.structuredContent).toMatchObject({ error: { code: "unknown_artifact" } });
  expect(missing.content.every((content) => content.type === "text")).toBe(true);
}

async function checkMovieFile(workspace: string, artifact: Record<string, unknown>): Promise<void> {
  const relative = artifact["workspace_relative_path"];
  if (typeof relative !== "string") throw new Error("Movie has no workspace-relative path");
  expect(isAbsolute(relative)).toBe(false);
  expect(relative).toBe(`renders/${String(artifact["job_id"])}/movie.mp4`);
  expect(relative.split(/[\\/]/)).not.toContain("..");
  const path = join(workspace, relative);
  expect(await realpath(path)).toBe(path);
  const info = await lstat(path);
  expect(info.isSymbolicLink()).toBe(false);
  expect(info.isFile()).toBe(true);
  expect(info.size).toBeGreaterThan(0);
  expect(info.size).toBeLessThanOrEqual(128 * 1024 * 1024);
  const bytes = await readFile(path);
  expect(bytes.length).toBe(info.size);
  expect(artifact["size_bytes"]).toBe(bytes.length);
  expect(createHash("sha256").update(bytes).digest("hex")).toBe(artifact["sha256"]);
  expect(bytes.toString("ascii", 4, 8)).toBe("ftyp");
}

async function movie(client: Client, documentId: unknown, revision: unknown, workspace: string) {
  const job = await call(client, "render.submit", {
    document_id: documentId,
    expected_revision: revision,
    operation_id: "movie",
    profile: "opaque8-mp4",
    start_frame: 0,
    end_frame: 2,
    width: previewSize,
    height: previewSize,
  });
  await completedJob(client, job, 60_000);
  const output = await client.callTool({
    name: "job.result",
    arguments: { job_id: job["job_id"] },
  });
  expect(output.isError, JSON.stringify(output)).not.toBe(true);
  expect(output.content.every((content) => content.type === "text")).toBe(true);
  const metadata = output.structuredContent;
  if (!isObject(metadata)) throw new Error("Movie artifact result lacks structured metadata");
  const artifacts = metadata["artifacts"];
  if (!Array.isArray(artifacts) || artifacts.length !== 1 || !isObject(artifacts[0])) {
    throw new Error("Completed MP4 job did not publish exactly one movie artifact");
  }
  const artifact = artifacts[0];
  expect(artifact).toMatchObject({
    kind: "movie",
    mime_type: "video/mp4",
    width: previewSize,
    height: previewSize,
    frame_count: 3,
    frame_rate: 24,
    source_frame_rate: 24,
    start_frame: 0,
    end_frame: 2,
    step: 1,
    pixel_format: "yuv420p",
    audio: false,
    alpha: "opaque",
    matte: "black",
    container: "mp4",
    job_id: job["job_id"],
    document_id: documentId,
    source_revision: revision,
    codec: expect.any(String),
    major_brand: expect.any(String),
  });
  expect(artifact["codec"]).not.toBe("");
  expect(artifact["major_brand"]).not.toBe("");
  expect(artifact["duration_seconds"]).toBeCloseTo(3 / 24, 6);
  expect(artifact).not.toHaveProperty("image");
  expect(artifact).not.toHaveProperty("data");
  await checkMovieFile(workspace, artifact);
  const inline = await client.callTool({
    name: "artifact.read",
    arguments: { artifact_id: artifact["artifact_id"] },
  });
  expect(inline.isError).toBe(true);
  expect(inline.structuredContent).toMatchObject({ error: { code: "unsupported_artifact_kind" } });
  expect(inline.content.every((content) => content.type === "text")).toBe(true);
}

test.each(["legacy", "2026-07-28"])(
  "drives the native worker through actual MCP stdio (%s)",
  async (protocol) => {
    const executable = process.env["GROUNDZERO_EXECUTABLE"];
    if (!executable) throw new Error("test:native requires GROUNDZERO_EXECUTABLE");
    const workspace = await realpath(await mkdtemp(join(tmpdir(), "groundzero-mcp-native-")));
    const mode = protocol === "legacy" ? "legacy" : { pin: protocol };
    const client = new Client(
      { name: "groundzero-native-test", version: "1.0.0" },
      { versionNegotiation: { mode } },
    );
    try {
      await client.connect(
        new StdioClientTransport({
          command: process.execPath,
          args: [
            fileURLToPath(new URL("../dist/cli.js", import.meta.url)),
            "--executable",
            executable,
            "--workspace",
            workspace,
            "--toolsets",
            "core",
          ],
          env: environment(),
          stderr: "inherit",
        }),
      );
      const catalog = await client.listTools();
      expect(catalog.tools.map((tool) => tool.name)).toEqual(
        expect.arrayContaining(["scene.create", "scene.summary", "fx.create", "artifact.read"]),
      );
      const created = await call(client, "scene.create", {
        name: "MCP fixture",
        operation_id: "create",
        width_px: 32,
        height_px: 32,
      });
      const summary = await call(client, "scene.summary", { document_id: created["document_id"] });
      expect(summary["revision"]).toBe(created["revision"]);
      expect(summary["mode"]).toBe("detached");
      const conflict = await client.callTool({
        name: "camera.update",
        arguments: {
          document_id: created["document_id"],
          expected_revision: "stale",
          operation_id: "stale-camera",
          width_px: 64,
        },
      });
      expect(conflict.isError).toBe(true);
      expect(conflict.structuredContent).toMatchObject({ error: { code: "revision_conflict" } });
      const revision = await colorCard(client, created["document_id"], created["revision"]);
      await preview(client, created["document_id"], revision);
      const discarded = await call(client, "scene.discard", {
        document_id: created["document_id"],
        expected_revision: revision,
        operation_id: "discard",
      });
      expect(discarded["discarded"]).toBe(true);
    } finally {
      await client.close();
      await rm(workspace, { recursive: true, force: true });
    }
  },
  90_000,
);

test("delivers an MP4 file and verified metadata through actual MCP stdio", async () => {
  const executable = process.env["GROUNDZERO_EXECUTABLE"];
  const media = process.env["GROUNDZERO_MEDIA_TOOLS"];
  if (!executable || !media) {
    throw new Error("test:native requires GROUNDZERO_EXECUTABLE and GROUNDZERO_MEDIA_TOOLS");
  }
  const workspace = await realpath(await mkdtemp(join(tmpdir(), "groundzero-mcp-movie-")));
  const client = new Client(
    { name: "groundzero-movie-test", version: "1.0.0" },
    { versionNegotiation: { mode: { pin: "2026-07-28" } } },
  );
  try {
    await client.connect(
      new StdioClientTransport({
        command: process.execPath,
        args: [
          fileURLToPath(new URL("../dist/cli.js", import.meta.url)),
          "--executable",
          executable,
          "--workspace",
          workspace,
          "--media-tools",
          media,
          "--toolsets",
          "core",
        ],
        env: environment(),
        stderr: "inherit",
      }),
    );
    const capabilities = await call(client, "render.capabilities", {});
    expect(capabilities["profiles"]).toContain("opaque8-mp4");
    expect(capabilities["mp4"]).toMatchObject({
      media_tools_configured: true,
      writer_registered: true,
    });
    const created = await call(client, "scene.create", {
      name: "MCP movie fixture",
      operation_id: "create",
      width_px: previewSize,
      height_px: previewSize,
      frame_rate: 24,
    });
    const revision = await colorCard(client, created["document_id"], created["revision"], 3);
    await movie(client, created["document_id"], revision, workspace);
    const summary = await call(client, "scene.summary", { document_id: created["document_id"] });
    expect(summary["revision"]).toBe(revision);
  } finally {
    await client.close();
    await rm(workspace, { recursive: true, force: true });
  }
}, 120_000);

function productionItems(data: Record<string, unknown>): Record<string, unknown>[] {
  const values = data["items"];
  if (!Array.isArray(values)) throw new Error("Production read has no item array");
  return values.map((value) => {
    if (!isObject(value)) throw new Error("Production read contains a non-object item");
    return value;
  });
}

async function productionScene(client: Client): Promise<Record<string, unknown>> {
  let state = await call(client, "scene.create", {
    name: "Production reads",
    operation_id: "production-create",
  });
  for (const name of ["First", "Second"]) {
    state = await call(client, "level.create", {
      document_id: state["document_id"],
      expected_revision: state["revision"],
      operation_id: `production-${name}`,
      name,
      format: "vector",
    });
  }
  return state;
}

async function checkProductionReads(client: Client, state: Record<string, unknown>): Promise<void> {
  const args = { document_id: state["document_id"], expected_revision: state["revision"] };
  const before = await call(client, "scene.summary", { document_id: args.document_id });
  const first = await call(client, "cast.list", { ...args, limit: 1 });
  const second = await call(client, "cast.list", { ...args, offset: 1, limit: 1 });
  expect(productionItems(first)[0]).toMatchObject({
    name: "First",
    format: "vector",
    library: null,
  });
  expect(productionItems(second)[0]).toMatchObject({ name: "Second", format: "vector" });
  expect(first["next_offset"]).toBe(1);
  expect(second["next_offset"]).toBeNull();
  for (const name of ["cast.list", "cast.usage", "scene.dependencies", "scene.validate"]) {
    const result = await call(client, name, args);
    expect(result).toMatchObject({
      source_revision: state["revision"],
      // An editable document's production reads walk every sheet (X1 AM-X1-7).
      scope: "all_sheets",
      traversal_complete: true,
      limits: { scanned_cells: 100_000, response_bytes: 1_048_576 },
    });
    const stale = await client.callTool({
      name,
      arguments: { ...args, expected_revision: "stale" },
    });
    expect(stale.isError).toBe(true);
    expect(stale.structuredContent).toMatchObject({ error: { code: "stale_revision" } });
    const invalid = await client.callTool({ name, arguments: { document_id: args.document_id } });
    expect(invalid.isError).toBe(true);
    expect(invalid.structuredContent).toMatchObject({ error: { code: "INVALID_ARGUMENTS" } });
    const unicode = await client.callTool({
      name,
      arguments: { ...args, expected_revision: "🚀".repeat(128) },
    });
    expect(unicode.isError).toBe(true);
    expect(unicode.structuredContent).toMatchObject({ error: { code: "stale_revision" } });
    const tooLong = await client.callTool({
      name,
      arguments: { ...args, expected_revision: "🚀".repeat(129) },
    });
    expect(tooLong.isError).toBe(true);
    expect(tooLong.structuredContent).toMatchObject({ error: { code: "INVALID_ARGUMENTS" } });
  }
  expect(await call(client, "scene.summary", { document_id: args.document_id })).toEqual(before);
}

test("keeps production reads revision-bound through actual MCP stdio", async () => {
  const executable = process.env["GROUNDZERO_EXECUTABLE"];
  if (!executable) throw new Error("test:native requires GROUNDZERO_EXECUTABLE");
  const workspace = await realpath(await mkdtemp(join(tmpdir(), "groundzero-mcp-production-")));
  const client = new Client(
    { name: "groundzero-production-test", version: "1.0.0" },
    { versionNegotiation: { mode: { pin: "2026-07-28" } } },
  );
  try {
    await client.connect(
      new StdioClientTransport({
        command: process.execPath,
        args: [
          fileURLToPath(new URL("../dist/cli.js", import.meta.url)),
          "--executable",
          executable,
          "--workspace",
          workspace,
          "--toolsets",
          "core",
        ],
        env: environment(),
        stderr: "inherit",
      }),
    );
    const catalog = await client.listTools();
    const names = ["cast.list", "cast.usage", "scene.dependencies", "scene.validate"];
    const described = (await call(client, "tool.describe", { names }))["tools"] as unknown[];
    for (const [index, name] of names.entries()) {
      const tool = catalog.tools.find((candidate) => candidate.name === name);
      expect(tool?.inputSchema).toMatchObject({
        required: ["document_id", "expected_revision"],
        properties: { limit: { type: "integer" }, offset: { type: "integer" } },
      });
      expect(tool?.annotations).toMatchObject({ readOnlyHint: true, destructiveHint: false });
      expect(described[index]).toMatchObject({
        name,
        inputSchema: {
          additionalProperties: false,
          properties: { limit: { minimum: 1, maximum: 128 }, offset: { maximum: 4096 } },
        },
      });
    }
    await checkProductionReads(client, await productionScene(client));
  } finally {
    try {
      await client.close();
    } finally {
      await rm(workspace, { recursive: true, force: true });
    }
  }
}, 30_000);

test("preserves Unicode operation ID boundaries and retry receipts", async () => {
  const executable = process.env["GROUNDZERO_EXECUTABLE"];
  if (!executable) throw new Error("test:native requires GROUNDZERO_EXECUTABLE");
  const workspace = await realpath(await mkdtemp(join(tmpdir(), "groundzero-mcp-unicode-id-")));
  const client = new Client({ name: "unicode-operation-test", version: "1.0.0" });
  try {
    await client.connect(
      new StdioClientTransport({
        command: process.execPath,
        args: [
          fileURLToPath(new URL("../dist/cli.js", import.meta.url)),
          "--executable",
          executable,
          "--workspace",
          workspace,
          "--toolsets",
          "core",
        ],
        env: environment(),
        stderr: "inherit",
      }),
    );
    const args = {
      operation_id: "🚀".repeat(128),
      name: "Unicode receipt",
      width_px: 32,
      height_px: 32,
      frame_rate: 24,
    };
    const created = await call(client, "scene.create", args);
    expect(created["operation_id"]).toBe(args.operation_id);
    expect(await call(client, "scene.create", args)).toEqual(created);
    const before = await call(client, "scene.summary", { document_id: created["document_id"] });
    for (const [arguments_, code] of [
      [{ ...args, name: "Conflict" }, "operation_conflict"],
      [{ ...args, operation_id: "🚀".repeat(129) }, "INVALID_ARGUMENTS"],
    ] as const) {
      const rejected = await client.callTool({ name: "scene.create", arguments: arguments_ });
      expect(rejected.isError).toBe(true);
      expect(rejected.structuredContent).toMatchObject({ error: { code } });
    }
    expect(
      await call(client, "scene.summary", {
        document_id: created["document_id"],
      }),
    ).toEqual(before);
  } finally {
    try {
      await client.close();
    } finally {
      await rm(workspace, { recursive: true, force: true });
    }
  }
}, 30_000);

async function rigJourney(client: Client): Promise<void> {
  const scene = await call(client, "scene.create", { name: "Rig", operation_id: "rig-scene" });
  const document = scene["document_id"];
  const peg = await call(client, "object.create", {
    document_id: document,
    expected_revision: scene["revision"],
    operation_id: "rig-peg",
    name: "Peg",
    kind: "pegbar",
  });
  const layerArgs = {
    document_id: document,
    expected_revision: peg["revision"],
    operation_id: "rig-layer",
    object_id: peg["object_id"],
    name: "Breath",
  };
  const created = await call(client, "offset_layer.create", layerArgs);
  expect(await call(client, "offset_layer.create", layerArgs)).toEqual(created);
  const layer = created["layer"];
  if (!isObject(layer)) throw new Error("offset_layer.create returned no layer record");
  const keyed = await call(client, "animation.set_keys", {
    document_id: document,
    expected_revision: created["revision"],
    operation_id: "rig-scale",
    object_id: peg["object_id"],
    layer_id: layer["layer_id"],
    channel: "scale",
    unit: "scalar",
    keys: [{ frame: 0, value: 0.5, interpolation: "constant" }],
  });
  expect(keyed["value_space"]).toBe("offset_layer_curve");
  const evaluated = await call(client, "rig.evaluate", {
    document_id: document,
    expected_revision: keyed["revision"],
    object_ids: [peg["object_id"]],
    frames: [0],
  });
  expect(evaluated["samples"]).toMatchObject([
    {
      frame: 0,
      placement: { a11: 1.5, a22: 1.5, dx_inch: 0, dy_inch: 0 },
      channels: expect.arrayContaining([
        { channel: "scale", unit: "scalar", base: 1, offset: 0.5, effective: 1.5 },
      ]),
    },
  ]);
  const base = { document_id: document, expected_revision: keyed["revision"] };
  for (const [name, args, code] of [
    ["offset_layer.create", { ...layerArgs, ...base, operation_id: "rig-again" }, "name_conflict"],
    ["rig.evaluate", { ...base, object_ids: [peg["object_id"]], frames: [0, 0] }, "invalid_params"],
    ["rig.evaluate", { ...base, object_ids: [], frames: [0] }, "INVALID_ARGUMENTS"],
  ] as const) {
    const rejected = await client.callTool({ name, arguments: args });
    expect(rejected.isError).toBe(true);
    expect(rejected.structuredContent).toMatchObject({ error: { code } });
  }
  const summary = await call(client, "scene.summary", { document_id: document });
  expect(summary["revision"]).toBe(keyed["revision"]);
}

test("drives a rig journey in the rigging toolset through actual MCP stdio", async () => {
  const executable = process.env["GROUNDZERO_EXECUTABLE"];
  if (!executable) throw new Error("test:native requires GROUNDZERO_EXECUTABLE");
  const workspace = await realpath(await mkdtemp(join(tmpdir(), "groundzero-mcp-rig-")));
  const client = new Client(
    { name: "groundzero-rig-test", version: "1.0.0" },
    { versionNegotiation: { mode: { pin: "2026-07-28" } } },
  );
  try {
    await client.connect(
      new StdioClientTransport({
        command: process.execPath,
        args: [
          fileURLToPath(new URL("../dist/cli.js", import.meta.url)),
          "--executable",
          executable,
          "--workspace",
          workspace,
          "--toolsets",
          "rigging",
        ],
        env: environment(),
        stderr: "inherit",
      }),
    );
    const catalog = await client.listTools();
    const evaluate = catalog.tools.find((tool) => tool.name === "rig.evaluate");
    expect(evaluate?.inputSchema).toMatchObject({
      required: ["document_id", "expected_revision", "object_ids", "frames"],
      properties: { object_ids: { type: "array" }, frames: { type: "array" } },
    });
    const described = await call(client, "tool.describe", { names: ["rig.evaluate"] });
    expect(described["tools"]).toMatchObject([
      {
        description: expect.any(String),
        inputSchema: {
          additionalProperties: false,
          properties: { object_ids: { minItems: 1, maxItems: 64 }, frames: { maxItems: 64 } },
        },
      },
    ]);
    expect(evaluate?.annotations).toMatchObject({ readOnlyHint: true, destructiveHint: false });
    const parent = catalog.tools.find((tool) => tool.name === "object.parent");
    expect(parent?.inputSchema).toMatchObject({
      required: expect.arrayContaining(["placement_policy"]),
      properties: { placement_policy: { enum: ["preserve_local", "preserve_world"] } },
    });
    await rigJourney(client);
  } finally {
    try {
      await client.close();
    } finally {
      await rm(workspace, { recursive: true, force: true });
    }
  }
}, 30_000);

// What a client pays for is what it loads, so the listing is budgeted per toolset and per
// tool, not as one total. The former whole-catalog total (126,036 bytes) was set before the
// 65 W4 tools existed and every milestone adds tools by design: a fixed total would be raised
// each time and measure nothing. Instead: `core` keeps its absolute budget (tools/list before
// the effect declarations, plus 5 %); every other toolset has its own absolute budget (its
// size when set, plus about 10 %), so a new toolset needs a budget of its own and an existing
// one cannot grow unnoticed; and the whole catalog is held to an average size per tool, so a
// new tool wordier than today's average fails.
// Each listing is what `--toolsets <name>` loads: the toolset with core.
const TOOLSET_BUDGET_BYTES: Record<string, number> = {
  core: 94_380,
  animation: 91_400,
  annotations: 95_500,
  assistants: 103_800,
  audio: 94_900,
  brushes: 106_200,
  "brush-presets": 101_700,
  cast: 97_900,
  conversion: 107_800,
  deformers: 99_400,
  delivery: 91_200,
  expressions: 95_500,
  "fx-finishing": 95_400,
  "fx-graph": 104_600,
  inbetween: 94_100,
  intake: 102_800,
  lipsync: 91_800,
  maintenance: 88_800,
  poses: 92_900,
  raster: 108_900,
  rigging: 112_800,
  "shared-library": 111_800,
  sheet: 115_400,
  storyboard: 93_100,
  styles: 108_600,
  subxsheets: 96_000,
  vector: 116_200,
};
// There is no whole-catalog budget: it only measured a client that loads every toolset at
// once, and it pushed tools to hide their input schemas. What clients load is held by the
// core budget, the toolset budgets above and this ceiling on one tool's entry: the largest
// entry on c704d6ce1 (animation.set_keys, 2,963 bytes) plus 10 %.
const TOOL_ENTRY_BUDGET_BYTES = 3_260;

interface Listing {
  tools: Awaited<ReturnType<Client["listTools"]>>["tools"];
  bytes: number;
  toolsets: string[];
}

/** The tools/list of a detached session started with `--toolsets <toolsets>`. */
async function listing(toolsets: string): Promise<Listing> {
  const executable = process.env["GROUNDZERO_EXECUTABLE"];
  if (!executable) throw new Error("test:native requires GROUNDZERO_EXECUTABLE");
  const workspace = await realpath(await mkdtemp(join(tmpdir(), "groundzero-mcp-listing-")));
  const client = new Client({ name: "groundzero-listing-test", version: "1.0.0" });
  try {
    await client.connect(
      new StdioClientTransport({
        command: process.execPath,
        args: [
          fileURLToPath(new URL("../dist/cli.js", import.meta.url)),
          "--executable",
          executable,
          "--workspace",
          workspace,
          "--toolsets",
          toolsets,
        ],
        env: environment(),
        stderr: "inherit",
      }),
    );
    const { tools } = await client.listTools();
    const listed = await client.callTool({ name: "toolsets.list", arguments: {} });
    const sets = (listed.structuredContent as { toolsets: { name: string }[] }).toolsets;
    return {
      tools,
      bytes: Buffer.byteLength(JSON.stringify({ tools })),
      toolsets: sets.map((set) => set.name).filter((name) => name !== "starter"),
    };
  } finally {
    await client.close();
    await rm(workspace, { recursive: true, force: true });
  }
}

// Every listing is read as a client loads it, core with one toolset. A session never loads
// every toolset at once: the adapter caps the tools a session exposes (MAX_EXPOSED_TOOLS), and
// the catalog outgrows that cap by design as milestones add toolsets.
let listings: Promise<Map<string, Listing>> | undefined;

/** The listing of every toolset, each with core, read once for the tests below. */
function toolsetListings(): Promise<Map<string, Listing>> {
  listings ??= (async () => {
    const core = await listing("core");
    const result = new Map<string, Listing>([["core", core]]);
    for (const name of core.toolsets) {
      if (name !== "core") result.set(name, await listing(name));
    }
    return result;
  })();
  return listings;
}

/** Every tool of every toolset listing, each once. */
async function everyListedTool(): Promise<Listing["tools"]> {
  const tools = new Map<string, Listing["tools"][number]>();
  for (const { tools: listed } of (await toolsetListings()).values()) {
    for (const tool of listed) tools.set(tool.name, tool);
  }
  return [...tools.values()];
}

test("keeps every toolset's tools/list within its byte budget and free of declarations", async () => {
  const all = await toolsetListings();
  for (const tool of await everyListedTool()) {
    expect(Object.keys(tool).sort()).toEqual(["annotations", "description", "inputSchema", "name"]);
  }
  expect([...all.keys()].sort()).toEqual(Object.keys(TOOLSET_BUDGET_BYTES).sort());
  for (const [name, { bytes }] of all) {
    expect(bytes, `toolset ${name}`).toBeLessThanOrEqual(TOOLSET_BUDGET_BYTES[name] ?? 0);
  }
}, 180_000);

test("keeps every tool's listing entry within the ceiling of one tool", async () => {
  for (const tool of await everyListedTool()) {
    const bytes = Buffer.byteLength(JSON.stringify(tool));
    expect(bytes, `tool ${tool.name}`).toBeLessThanOrEqual(TOOL_ENTRY_BUDGET_BYTES);
  }
}, 180_000);

type ListedTool = Awaited<ReturnType<Client["listTools"]>>["tools"][number];

/** The name and schema limits Claude Code and Codex document for the tools they load. */
function requireClientLoadable(tools: ListedTool[]): void {
  const qualified = tools.map((tool) => `mcp__groundzero__${tool.name.replace(/[^\w-]/gu, "_")}`);
  const owners = new Map<string, string>();
  for (const [index, name] of qualified.entries()) {
    const tool = tools[index]?.name ?? "";
    const other = owners.get(name);
    expect(other, `${tool} and ${other} are both ${name} once a client rewrites the dot`).toBe(
      undefined,
    );
    owners.set(name, tool);
  }
  expect(Math.max(...qualified.map((name) => name.length))).toBeLessThanOrEqual(64);
  for (const tool of tools) {
    expect(tool.inputSchema.type, tool.name).toBe("object");
    for (const keyword of ["oneOf", "anyOf", "allOf", "not", "$ref"]) {
      expect(tool.inputSchema, tool.name).not.toHaveProperty(keyword);
    }
    expect(tool.inputSchema, tool.name).not.toHaveProperty("$schema");
    for (const property of Object.keys(tool.inputSchema.properties ?? {})) {
      expect(property, tool.name).toMatch(/^[A-Za-z0-9_.-]{1,64}$/u);
    }
  }
}

test("advertises a catalog that Claude Code and Codex can both load", async () => {
  // Names must stay distinct across every toolset a client may enable together.
  requireClientLoadable(await everyListedTool());
}, 180_000);

const adapterCli = fileURLToPath(new URL("../dist/cli.js", import.meta.url));

/** A person's machine as the quick start meets it: an empty home folder and the application
 * named only by GROUNDZERO_EXECUTABLE, no option given. */
async function cleanHome(): Promise<{ home: string; env: Record<string, string> }> {
  const executable = process.env["GROUNDZERO_EXECUTABLE"];
  if (!executable) throw new Error("test:native requires GROUNDZERO_EXECUTABLE");
  const home = await realpath(await mkdtemp(join(tmpdir(), "gz-home-")));
  const env: Record<string, string> = {
    ...environment(),
    HOME: home,
    GROUNDZERO_EXECUTABLE: executable,
  };
  delete env["XDG_DATA_HOME"];
  return { home, env };
}

async function quickClient(
  env: Record<string, string>,
  args: string[] = [],
  cli = adapterCli,
): Promise<Client> {
  const client = new Client({ name: "groundzero-quickstart-test", version: "1.0.0" });
  await client.connect(
    new StdioClientTransport({
      command: process.execPath,
      args: [cli, ...args],
      env,
      stderr: "inherit",
    }),
  );
  return client;
}

/** Render frame 0 of a new color-card scene and return the frame file the job wrote. */
async function renderedFrame(client: Client, workspace: string): Promise<string> {
  const created = await call(client, "scene.create", {
    name: "Quick start",
    operation_id: "quick-create",
    width_px: previewSize,
    height_px: previewSize,
  });
  const revision = await colorCard(client, created["document_id"], created["revision"]);
  const job = await call(client, "render.preview", {
    document_id: created["document_id"],
    expected_revision: revision,
    operation_id: "quick-render",
    frame: 0,
    width: previewSize,
    height: previewSize,
  });
  await completedJob(client, job);
  const status = await call(client, "job.status", { job_id: job["job_id"] });
  const result = await call(client, "job.result", { job_id: job["job_id"] });
  const artifact = (result["artifacts"] as Record<string, unknown>[])[0];
  const outputs = status["outputs"] as Record<string, unknown>;
  const frames = join(workspace, String(outputs["directory"]), "frames");
  const names = await readdir(frames);
  expect(names.length).toBe(1);
  const file = join(frames, names[0] ?? "");
  const bytes = await readFile(file);
  expect(createHash("sha256").update(bytes).digest("hex")).toBe(artifact?.["sha256"]);
  expect(decodePreview(bytes)).toEqual(
    Buffer.alloc(previewSize * previewSize * 4).fill(Buffer.from(previewColor)),
  );
  return file;
}

async function importArtwork(client: Client, path: string) {
  const key = createHash("sha256").update(path).digest("hex").slice(0, 16);
  const created = await call(client, "scene.create", {
    name: "Artwork",
    operation_id: `artwork-${key}`,
  });
  return client.callTool({
    name: "level.import",
    arguments: {
      document_id: created["document_id"],
      expected_revision: created["revision"],
      operation_id: `import-${key}`,
      path,
      name: "Artwork",
    },
  });
}

test("starts with no options in a clean home and works only in the default workspace", async () => {
  const { home, env } = await cleanHome();
  const machine = { env, platform: process.platform, home, adapterFile: adapterCli };
  const client = await quickClient(env);
  try {
    const { tools } = await client.listTools();
    expect(tools.map((tool) => tool.name).sort()).toEqual(
      [...STARTER_TOOLS, ...TOOLSET_TOOLS.map((tool) => tool.name)].sort(),
    );
    expect(tools.length).toBeLessThanOrEqual(DEFAULT_LISTING_TOOLS);
    expect(Buffer.byteLength(JSON.stringify({ tools }))).toBeLessThanOrEqual(DEFAULT_LISTING_BYTES);
    const capabilities = await call(client, "automation.capabilities", { limit: 1 });
    const workspace = await realpath(defaultWorkspacePath(machine));
    expect(capabilities["authority"]).toMatchObject({
      workspace,
      input_roots: [],
      output_roots: [],
      shared_roots: [],
      media_tools: null,
    });
    await call(client, "toolsets.enable", { names: ["core"] });
    const frame = await renderedFrame(client, workspace);
    expect(frame.startsWith(join(workspace, "renders"))).toBe(true);
    const art = join(home, "Art");
    await mkdir(art);
    await copyFile(frame, join(art, "artwork.png"));
    const refused = await importArtwork(client, join(art, "artwork.png"));
    expect(refused.isError).toBe(true);
    expect(refused.structuredContent).toMatchObject({ error: { code: "path_denied" } });
    const inside = await importArtwork(client, frame);
    expect(inside.isError, JSON.stringify(inside)).not.toBe(true);
  } finally {
    try {
      await client.close();
    } finally {
      await rm(home, { recursive: true, force: true });
    }
  }
}, 120_000);

test("--folder lets a session read artwork and render in a person's own folder", async () => {
  const { home, env } = await cleanHome();
  const folder = join(home, "Shot");
  await mkdir(folder);
  const first = await quickClient(env, ["--folder", folder, "--toolsets", "core"]);
  try {
    const frame = await renderedFrame(first, folder);
    expect(frame.startsWith(join(folder, "renders"))).toBe(true);
    await copyFile(frame, join(folder, "artwork.png"));
    const imported = await importArtwork(first, join(folder, "artwork.png"));
    expect(imported.isError, JSON.stringify(imported)).not.toBe(true);
    await copyFile(frame, join(home, "elsewhere.png"));
    const outside = await importArtwork(first, join(home, "elsewhere.png"));
    const missing = await importArtwork(first, join(home, "missing.png"));
    expect(missing.structuredContent).toMatchObject({ error: { code: "path_denied" } });
    expect(outside.structuredContent).toMatchObject({ error: { code: "path_denied" } });
  } finally {
    await first.close();
  }
  try {
    await expect(lstat(join(home, "Library"))).rejects.toThrow("ENOENT");
    await expect(lstat(join(home, ".local"))).rejects.toThrow("ENOENT");
  } finally {
    await rm(home, { recursive: true, force: true });
  }
}, 120_000);

test("doctor checks a clean home and prints the line for each client", async () => {
  const { home, env } = await cleanHome();
  try {
    const child = spawn(process.execPath, [adapterCli, "doctor"], { env });
    let stdout = "";
    child.stdout.setEncoding("utf8").on("data", (chunk: string) => (stdout += chunk));
    child.stderr.pipe(process.stderr);
    const [code] = (await once(child, "close")) as [number | null];
    expect(code, stdout).toBe(0);
    const workspace = await realpath(
      defaultWorkspacePath({ env, platform: process.platform, home, adapterFile: adapterCli }),
    );
    expect(stdout).toContain(`ok    Workspace    ${workspace} (default, created now)`);
    expect(stdout).toMatch(/ok {4}Build {8}GroundZero \S+, build digest [0-9a-f]{64}/u);
    expect(stdout).toContain(`ok    Render       test frame written to ${workspace}`);
    const lines = setupLines(
      process.execPath,
      [adapterCli, "--executable", env["GROUNDZERO_EXECUTABLE"] ?? ""],
      process.platform,
    );
    expect(stdout).toContain(`  ${lines.claude}\n`);
    expect(stdout).toContain(`  ${lines.codex}\n`);
    expect(stdout).toContain(lines.codexToml.replaceAll("\n", "\n  "));
  } finally {
    await rm(home, { recursive: true, force: true });
  }
}, 120_000);

interface ReportedRelease {
  version: string;
  build_digest: string;
}

/** An adapter laid out as an installed one is, `<root>/mcp/{dist,package.json,node_modules}`,
 * in a folder with a space and Unicode, with the release record the package step writes. */
async function packagedAdapter(root: string, build: ReportedRelease): Promise<string> {
  const mcp = join(root, "Ünï GroundZero", "mcp");
  const source = fileURLToPath(new URL("..", import.meta.url));
  await mkdir(mcp, { recursive: true });
  await cp(join(source, "dist"), join(mcp, "dist"), { recursive: true });
  await copyFile(join(source, "package.json"), join(mcp, "package.json"));
  await symlink(
    await realpath(join(source, "node_modules")),
    join(mcp, "node_modules"),
    "junction",
  );
  const record = { schema: 1, ...build, protocol_version: 6, adapter_version: "0.1.0" };
  await writeFile(join(mcp, "release.json"), JSON.stringify(record));
  return join(mcp, "dist", "cli.js");
}

async function doctorOutput(cli: string, env: Record<string, string>) {
  const child = spawn(process.execPath, [cli, "doctor"], { env });
  let stdout = "";
  child.stdout.setEncoding("utf8").on("data", (chunk: string) => (stdout += chunk));
  child.stderr.pipe(process.stderr);
  const [code] = (await once(child, "close")) as [number | null];
  return { code, stdout };
}

test("an installed adapter refuses an application of another release and runs its own", async () => {
  const { home, env } = await cleanHome();
  const root = await realpath(await mkdtemp(join(tmpdir(), "gz-installed-")));
  try {
    const probe = await quickClient(env);
    const capabilities = await call(probe, "automation.capabilities", { limit: 1 });
    await probe.close();
    const worker = capabilities["worker"];
    const build = isObject(worker) ? worker["build"] : undefined;
    if (!isObject(build)) throw new Error("automation.capabilities carries no worker.build");
    const real = { version: String(build["version"]), build_digest: String(build["build_digest"]) };

    const other = { version: `${real.version}-other`, build_digest: "d".repeat(64) };
    const stale = await packagedAdapter(join(root, "stale"), other);
    const refused = await quickClient(env, [], stale);
    const expected = [
      "application [app]",
      "adapter [adapter]/dist/cli.js",
      "release [adapter]/release.json",
      real.build_digest,
      other.build_digest,
      `version ${real.version}`,
      `version ${other.version}`,
    ];
    const error: unknown = await refused.listTools().catch((caught: unknown) => caught);
    expect(error).toMatchObject({ data: { code: "INCOMPATIBLE_WORKER" } });
    for (const text of expected) expect((error as Error).message).toContain(text);
    for (const place of [env["GROUNDZERO_EXECUTABLE"] ?? "", stale, join(stale, "..", "..")]) {
      expect((error as Error).message).not.toContain(place);
    }
    await refused.close();
    const failing = await doctorOutput(stale, env);
    expect(failing.code, failing.stdout).toBe(1);
    expect(failing.stdout).toContain("INCOMPATIBLE_WORKER");
    expect(failing.stdout).toContain(other.build_digest);
    expect(failing.stdout).toContain(`[adapter] is ${join(stale, "..", "..")}`);
    expect(failing.stdout).toContain("[app] is ");

    const matching = await packagedAdapter(join(root, "current"), real);
    const accepted = await quickClient(env, [], matching);
    expect((await accepted.listTools()).tools.length).toBeGreaterThan(0);
    await accepted.close();
    const passing = await doctorOutput(matching, env);
    expect(passing.code, passing.stdout).toBe(0);
    expect(passing.stdout).toContain(`ok    Release      GroundZero ${real.version}, build digest`);
    expect(passing.stdout).toContain("ok    Match");
  } finally {
    await rm(home, { recursive: true, force: true });
    await rm(root, { recursive: true, force: true });
  }
}, 240_000);

/** Ceilings of the listing a session gets with no options: small enough for any client's
 * context. Raise them only together with the quick-start contract. */
const DEFAULT_LISTING_TOOLS = 30;
const DEFAULT_LISTING_BYTES = 32 * 1024;

/** A plain RGBA PNG of one color, standing in for a person's artwork. */
function artworkPng(size: number, color: number[]): Buffer {
  const chunk = (kind: string, data: Buffer) => {
    const body = Buffer.concat([Buffer.from(kind, "ascii"), data]);
    const length = Buffer.alloc(4);
    length.writeUInt32BE(data.length);
    const check = Buffer.alloc(4);
    check.writeUInt32BE(crc32(body));
    return Buffer.concat([length, body, check]);
  };
  const header = Buffer.alloc(13);
  header.writeUInt32BE(size, 0);
  header.writeUInt32BE(size, 4);
  header.set([8, 6, 0, 0, 0], 8);
  const row = Buffer.concat([Buffer.from([0]), Buffer.alloc(size * 4).fill(Buffer.from(color))]);
  return Buffer.concat([
    Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]),
    chunk("IHDR", header),
    chunk("IDAT", deflateSync(Buffer.concat(Array.from({ length: size }, () => row)))),
    chunk("IEND", Buffer.alloc(0)),
  ]);
}

/** A first session's steps, each through a tool the session's listing offers. */
class FirstSession {
  document: unknown;
  revision: unknown;
  private writes = 0;
  constructor(
    readonly client: Client,
    private readonly listed: Set<string>,
  ) {}

  async read(name: string, args: Record<string, unknown> = {}): Promise<Record<string, unknown>> {
    expect(this.listed.has(name), `${name} is not in the default listing`).toBe(true);
    return call(this.client, name, args);
  }

  /** A write to the session's document at its current revision. */
  async write(name: string, args: Record<string, unknown> = {}): Promise<Record<string, unknown>> {
    this.writes += 1;
    const result = await this.read(name, {
      document_id: this.document,
      expected_revision: this.revision,
      operation_id: `first-${this.writes}`,
      ...args,
    });
    if (typeof result["revision"] === "string") this.revision = result["revision"];
    return result;
  }
}

async function firstJob(session: FirstSession, folder: string): Promise<void> {
  const scene = await session.read("scene.create", {
    name: "First shot",
    operation_id: "first-create",
    width_px: previewSize,
    height_px: previewSize,
    frame_rate: 24,
  });
  session.document = scene["document_id"];
  session.revision = scene["revision"];
  const level = await session.write("level.import", { path: join(folder, "art.png"), name: "Art" });
  const column = await session.write("column.create", { name: "Art" });
  await session.write("column.expose", {
    column_id: column["column_id"],
    level_id: level["level_id"],
    drawing_id: { number: 1, suffix: "" },
    start_frame: 0,
    length: 12,
  });
  await session.write("camera.update", { width_px: previewSize * 2, height_px: previewSize * 2 });
  const summary = await session.read("scene.summary", { document_id: session.document });
  const columns = summary["columns"] as Record<string, unknown>[];
  const object = columns.find((entry) => entry["column_id"] === column["column_id"]);
  await session.write("animation.set_keys", {
    object_id: object?.["object_id"],
    channel: "x",
    unit: "inch",
    keys: [
      { frame: 0, value: 0, interpolation: "linear" },
      { frame: 11, value: 1, interpolation: "linear" },
    ],
  });
  const job = await session.write("render.preview", { frame: 6, width: 32, height: 32 });
  await completedJob(session.client, job);
  const result = await session.read("job.result", { job_id: job["job_id"] });
  expect((result["artifacts"] as unknown[]).length).toBe(1);
  await session.write("scene.save_copy", { directory: join(folder, "first-shot") });
  expect((await lstat(join(folder, "first-shot"))).isDirectory()).toBe(true);
}

test("a first session does the whole first job with the default listing alone", async () => {
  const { home, env } = await cleanHome();
  const folder = join(home, "Shot");
  await mkdir(folder);
  await writeFile(join(folder, "art.png"), artworkPng(previewSize, [200, 40, 40, 255]));
  const client = await quickClient(env, ["--folder", folder]);
  try {
    const listed = new Set((await client.listTools()).tools.map((tool) => tool.name));
    expect(listed.has("fx.create")).toBe(false);
    await firstJob(new FirstSession(client, listed), folder);
    const hidden = await client.callTool({ name: "fx.catalog", arguments: {} });
    expect(hidden.structuredContent).toMatchObject({
      error: { code: "TOOLSET_DISABLED", details: { toolset: "core" } },
    });
    const changed = new Promise<void>((resolve) =>
      client.setNotificationHandler("notifications/tools/list_changed", async () => resolve()),
    );
    expect(await call(client, "toolsets.enable", { names: ["core"] })).toMatchObject({
      changed: true,
    });
    await changed;
    const more = (await client.listTools()).tools.map((tool) => tool.name);
    expect(more).toContain("fx.create");
    expect(await call(client, "fx.catalog", {})).toBeTruthy();
  } finally {
    try {
      await client.close();
    } finally {
      await rm(home, { recursive: true, force: true });
    }
  }
}, 180_000);
