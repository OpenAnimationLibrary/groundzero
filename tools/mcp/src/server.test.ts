import { Client, InMemoryTransport } from "@modelcontextprotocol/client";
import { afterEach, expect, test, vi } from "vitest";
import { ADAPTER_ERRORS, ERROR_ENVELOPE, outputSchema, sessionEffects } from "#mcp/declarations";
import { WorkerError } from "#mcp/errors";
import { createLiveServer, createServer } from "#mcp/server";
import type { NativeApi } from "#mcp/server";
import { TOOLSET_TOOLS } from "#mcp/toolsets";

const tool = {
  name: "scene.rename",
  description: "Rename the private scene",
  inputSchema: {
    type: "object",
    additionalProperties: false,
    required: ["name", "operation_id", "expected_revision"],
    properties: {
      name: { type: "string", maxLength: 80 },
      operation_id: { type: "string" },
      expected_revision: { type: "string" },
    },
  },
  annotations: {
    readOnlyHint: false,
    destructiveHint: true,
    idempotentHint: true,
    openWorldHint: false,
  },
};

const renamed = {
  type: "object",
  additionalProperties: false,
  required: ["name", "revision"],
  properties: { name: { type: "string" }, revision: { type: "string" } },
};

const declared = {
  outputSchema: outputSchema(renamed),
  effects: {
    ...sessionEffects("read"),
    class: "document_write",
    document: "writes",
    overwrites: true,
    no_op: "revision_kept",
    after_change_failure: "partially_applied",
    retry: "receipt_replay",
    grants: ["inspect", "draft"],
  },
  errors: ["invalid_params", "revision_conflict"],
};

const closers: (() => Promise<void>)[] = [];
// Holds a call named "slow" until a test lets it go.
const slow = { promise: Promise.resolve(), release: () => {} };
const liveBuild = {
  application: "groundzero" as const,
  version: "1.8",
  build_digest: "c".repeat(64),
};

async function connected(server: ReturnType<typeof createServer>): Promise<Client> {
  const client = new Client({ name: "adapter-test", version: "1.0.0" });
  const [clientTransport, serverTransport] = InMemoryTransport.createLinkedPair();
  await server.connect(serverTransport);
  await client.connect(clientTransport);
  closers.push(async () => {
    await client.close();
    await server.close();
  });
  return client;
}

const describe = {
  name: "tool.describe",
  description: "Describe tools",
  inputSchema: {
    type: "object",
    additionalProperties: false,
    required: ["names"],
    properties: { names: { type: "array", items: { type: "string" }, maxItems: 16 } },
  },
  annotations: { ...tool.annotations, readOnlyHint: true, destructiveHint: false },
  outputSchema: outputSchema({
    type: "object",
    additionalProperties: false,
    required: ["tools"],
    properties: {
      tools: {
        type: "array",
        items: {
          type: "object",
          additionalProperties: false,
          properties: {
            name: { type: "string" },
            toolset: { type: "string" },
            inputSchema: { type: "object" },
            effects: { type: "object" },
            errors: { type: "array" },
            outputSchema: { type: "object" },
          },
        },
      },
    },
  }),
  effects: sessionEffects("read"),
  errors: ["invalid_params", "unknown_tool"],
};

/** What the worker's tool.describe returns: no description. */
function workerDeclarations(names: string[]) {
  const { inputSchema } = tool;
  return { tools: names.map((name) => ({ name, toolset: "core", inputSchema, ...declared })) };
}

async function session(strict = false, api: Partial<NativeApi> = {}) {
  const request = vi.fn(async (method: string, params: Record<string, unknown> = {}) => {
    if (method === "automation.capabilities") {
      return {
        protocol_version: 6,
        tools: [
          { ...tool, ...declared, toolset: "core" },
          { ...describe, toolset: "core" },
        ],
        next_offset: null,
        toolsets: [{ name: "core", description: "Core tools", tools: [tool.name, describe.name] }],
      };
    }
    if (method === "tool.describe") return workerDeclarations(params["names"] as string[]);
    if (params["name"] === "explode") throw new WorkerError("REVISION_CONFLICT", "stale");
    if (params["name"] === "slow") await slow.promise;
    return { name: params["name"], revision: "next" };
  });
  const close = vi.fn();
  const client = await connected(
    createServer({ request, close, ...api }, ["core"], () => {}, strict),
  );
  return { client, request, close };
}

afterEach(async () => {
  slow.release();
  for (const close of closers.splice(0)) await close();
});

test("advertises only tools implemented by the current native worker", async () => {
  const { client } = await session();
  const result = await client.listTools();
  expect(result.tools.map((entry) => entry.name)).toEqual([
    tool.name,
    describe.name,
    ...TOOLSET_TOOLS.map((entry) => entry.name),
  ]);
});

test("lists name, description, annotations and a brief input schema", async () => {
  const { client, request } = await session();
  const [listed] = (await client.listTools()).tools;
  const { additionalProperties: _closed, ...schema } = tool.inputSchema;
  const properties = { ...schema.properties, name: { type: "string" } };
  expect(listed).toEqual({ ...tool, inputSchema: { ...schema, properties } });
  const long = { name: "x".repeat(81), operation_id: "rename", expected_revision: "r1" };
  const refused = await client.callTool({ name: tool.name, arguments: long });
  expect(refused.structuredContent).toMatchObject({ error: { code: "INVALID_ARGUMENTS" } });
  const extra = { name: "Shot", operation_id: "rename", expected_revision: "r1", note: "x" };
  const unknown = await client.callTool({ name: tool.name, arguments: extra });
  expect(unknown.structuredContent).toMatchObject({ error: { code: "INVALID_ARGUMENTS" } });
  expect(request).not.toHaveBeenCalledWith(tool.name, expect.anything());
});

test("describes native and toolset tools whole, with the adapter's own error codes", async () => {
  const { client, request } = await session(true);
  const names = [tool.name, "toolsets.list"];
  const result = await client.callTool({ name: describe.name, arguments: { names } });
  expect(result.isError).not.toBe(true);
  expect(request).toHaveBeenLastCalledWith(describe.name, { names: [tool.name] });
  const tools = (result.structuredContent as { tools: Record<string, unknown>[] }).tools;
  expect(tools.map((entry) => entry["name"])).toEqual(names);
  expect(tools[0]).toEqual({
    name: tool.name,
    description: tool.description,
    toolset: "core",
    inputSchema: tool.inputSchema,
    ...declared,
    errors: [...declared.errors, ...ADAPTER_ERRORS],
  });
  expect(tools[1]).toMatchObject({
    description: TOOLSET_TOOLS[0]?.description,
    inputSchema: { type: "object", additionalProperties: false, properties: {} },
    effects: { class: "read", document: "none" },
  });
});

test("declares the description in the output schema of tool.describe", async () => {
  const { client } = await session(true);
  const args = { names: [describe.name] };
  const result = await client.callTool({ name: describe.name, arguments: args });
  expect(result.structuredContent).toMatchObject({
    tools: [
      {
        description: describe.description,
        outputSchema: {
          oneOf: [{ properties: { tools: { items: { properties: { description: {} } } } } }, {}],
        },
      },
    ],
  });
});

test("lists a long description shortened and describes it whole", async () => {
  const description = `Rename the private scene. ${"The new name must be unused. ".repeat(8)}`;
  const request = vi.fn(async (method: string) => {
    const entries = [
      { ...tool, description, ...declared, toolset: "core" },
      { ...describe, toolset: "core" },
    ];
    if (method === "tool.describe") return workerDeclarations([tool.name]);
    return {
      protocol_version: 6,
      tools: entries,
      next_offset: null,
      toolsets: [{ name: "core", description: "Core tools", tools: [tool.name, describe.name] }],
    };
  });
  const server = createServer({ request, close: vi.fn() }, ["core"], () => {}, true);
  const client = await connected(server);
  const [listed] = (await client.listTools()).tools;
  expect(listed?.description).toBe("Rename the private scene. See tool.describe.");
  const args = { names: [tool.name] };
  const result = await client.callTool({ name: describe.name, arguments: args });
  expect(result.structuredContent).toMatchObject({ tools: [{ name: tool.name, description }] });
});

test("returns a nonconforming result unchanged, flagged, with only its paths on stderr", async () => {
  const { client, request } = await session();
  await client.listTools();
  const stderr = vi.spyOn(process.stderr, "write").mockImplementation(() => true);
  request.mockResolvedValueOnce({ name: "Shot", revision: 7 } as never);
  const args = { name: "Shot", operation_id: "rename-8", expected_revision: "epoch:6" };
  const result = await client.callTool({ name: tool.name, arguments: args });
  const lines = stderr.mock.calls.map(([line]) => String(line));
  stderr.mockRestore();
  expect(result.isError).toBeUndefined();
  expect(result.structuredContent).toEqual({ name: "Shot", revision: 7 });
  expect(result._meta).toEqual({ "groundzero/output_mismatch": true });
  expect(lines).toEqual([
    "groundzero-mcp: scene.rename result does not match its output schema at revision\n",
  ]);
});

test("a strict session refuses nonconforming content and reports the applied write", async () => {
  const { client, request } = await session(true);
  await client.listTools();
  request.mockResolvedValueOnce({ name: "Shot", revision: 7 } as never);
  const args = { name: "Shot", operation_id: "rename-8", expected_revision: "epoch:6" };
  const result = await client.callTool({ name: tool.name, arguments: args });
  expect(result.isError).toBe(true);
  expect(result.structuredContent).toMatchObject({
    error: {
      code: "INVALID_RESULT",
      details: { tool: tool.name, outcome: "applied", operation_id: "rename-8" },
    },
  });
  const issues = (result.structuredContent as { error: { details: { issues: string[] } } }).error
    .details.issues;
  expect(issues).toEqual(["revision"]);
});

test("names every failing path of a nonconforming result", async () => {
  const { client, request } = await session(true);
  await client.listTools();
  request.mockResolvedValueOnce({ name: 4, revision: 7, stray: "x" } as never);
  const args = { name: "Shot", operation_id: "rename-10", expected_revision: "epoch:6" };
  const result = await client.callTool({ name: tool.name, arguments: args });
  const details = (result.structuredContent as { error: { details: { issues: string[] } } }).error
    .details;
  expect(details.issues).toEqual(["(result)", "name", "revision"]);
});

test("error results conform to the error envelope of every output schema", async () => {
  const { client, request } = await session();
  request.mockRejectedValueOnce(new WorkerError("revision_conflict", "Scene changed", { a: 1 }));
  const args = { name: "Shot", operation_id: "rename-9", expected_revision: "epoch:6" };
  const failure = await client.callTool({ name: tool.name, arguments: args });
  const invalid = await client.callTool({ name: tool.name, arguments: { name: 1 } });
  for (const result of [failure, invalid]) {
    expect(result.isError).toBe(true);
    const content = result.structuredContent as { error: Record<string, unknown> };
    expect(Object.keys(content)).toEqual(["error"]);
    expect(Object.keys(content.error).sort()).toEqual(
      [...ERROR_ENVELOPE.properties.error.required].sort(),
    );
  }
});

test.each([
  { ...declared, outputSchema: { type: "array" } },
  { ...declared, outputSchema: renamed },
  { ...declared, outputSchema: { type: "object", oneOf: [renamed, renamed] } },
  { ...declared, effects: undefined },
  { ...declared, outputSchema: undefined },
  { ...declared, errors: [] },
  { ...declared, effects: { ...declared.effects, class: "writes_everything" } },
])("rejects a catalog whose output schema or declarations are malformed", async (fields) => {
  const tools = [{ ...tool, ...fields, toolset: "core" }];
  await expectUnusableCatalog(
    { protocol_version: 6, tools, toolsets: core([tool.name]) },
    /^INVALID_CATALOG$/u,
  );
});

test("reads every page of the native tool catalog", async () => {
  const second = { ...tool, name: "scene.retitle" };
  const request = vi.fn(async (_method: string, params: Record<string, unknown> = {}) => {
    const offset = params["offset"] ?? 0;
    return {
      protocol_version: 6,
      tools: [{ ...(offset === 0 ? tool : second), ...declared }],
      next_offset: offset === 0 ? 1 : null,
      toolsets: [{ name: "core", description: "Core tools", tools: [tool.name, second.name] }],
    };
  });
  const client = await connected(createServer({ request, close: vi.fn() }));
  const names = (await client.listTools()).tools.map((listed) => listed.name);
  expect(names).toEqual([tool.name, second.name, ...TOOLSET_TOOLS.map((listed) => listed.name)]);
  expect(request.mock.calls).toEqual([
    ["automation.capabilities", { limit: 64, declarations: true }],
    ["automation.capabilities", { limit: 64, offset: 1, declarations: true }],
  ]);
});

test("refuses a catalog page that never ends", async () => {
  const request = vi.fn(async () => ({
    protocol_version: 6,
    tools: [{ ...tool, ...declared }],
    next_offset: 1,
    toolsets: [{ name: "core", description: "Core tools", tools: [tool.name] }],
  }));
  const client = await connected(createServer({ request, close: vi.fn() }));
  await expect(client.listTools()).rejects.toThrow(/INVALID_CATALOG|catalog/u);
});

test("passes operation identities unchanged to native mutations", async () => {
  const { client, request } = await session();
  const args = { name: "Shot", operation_id: "rename-7", expected_revision: "epoch:6" };
  const result = await client.callTool({ name: tool.name, arguments: args });
  expect(result.structuredContent).toEqual({ name: "Shot", revision: "next" });
  expect(request).toHaveBeenLastCalledWith(tool.name, args);
});

test.each([
  { name: "Shot" },
  { name: 42, operation_id: "rename-7", expected_revision: "epoch:6" },
  { name: "Shot", operation_id: "rename-7", expected_revision: "epoch:6", script: "anything" },
])("rejects invalid mutation arguments before they reach native state", async (args) => {
  const { client, request } = await session();
  const result = await client.callTool({ name: tool.name, arguments: args });
  expect(result.isError).toBe(true);
  expect(request).toHaveBeenCalledTimes(1);
});

test("rejects unadvertised method names", async () => {
  const { client, request } = await session();
  const result = await client.callTool({ name: "execute_script", arguments: {} });
  expect(result.isError).toBe(true);
  expect(request).toHaveBeenCalledTimes(1);
});

test("keeps native failures visible as tool errors", async () => {
  const { client, request } = await session();
  request.mockRejectedValueOnce(new WorkerError("REVISION_CONFLICT", "Scene changed"));
  const result = await client.callTool({
    name: tool.name,
    arguments: { name: "Shot", operation_id: "rename-7", expected_revision: "epoch:6" },
  });
  expect(result.isError).toBe(true);
  expect(result.structuredContent).toMatchObject({ error: { code: "REVISION_CONFLICT" } });
});

const core = (names: string[]) => [{ name: "core", description: "Core tools", tools: names }];

test.each([
  { protocol_version: 1, tools: [{ ...tool, ...declared }], toolsets: core([tool.name]) },
  {
    protocol_version: 6,
    tools: [
      { ...tool, ...declared },
      { ...tool, ...declared },
    ],
    toolsets: core([tool.name]),
  },
  { protocol_version: 6, tools: [{ name: "missing-schema" }], toolsets: core(["missing-schema"]) },
  {
    protocol_version: 6,
    tools: Array.from({ length: 1025 }, (_, i) => ({ ...tool, ...declared, name: `tool.${i}` })),
    toolsets: core(Array.from({ length: 1025 }, (_, i) => `tool.${i}`)),
  },
])("rejects an incompatible or malformed native catalog on first use", async (catalog) => {
  await expectUnusableCatalog(catalog, /^(INCOMPATIBLE_WORKER|INVALID_CATALOG)$/u);
});

test.each([0, 2, 5, 7, "6", null])(
  "refuses native protocol version %s, older or newer, before exposing any tool",
  async (version) => {
    const catalog = { protocol_version: version, tools: [{ ...tool, ...declared }] };
    await expectUnusableCatalog(
      { ...catalog, toolsets: core([tool.name]) },
      /^INCOMPATIBLE_WORKER$/u,
    );
  },
);

test("compiles and rejects invalid native schemas before accepting tool calls", async () => {
  const invalid = {
    ...tool,
    ...declared,
    inputSchema: { type: "object", properties: { name: { type: "not-a-schema-type" } } },
  };
  const catalog = { protocol_version: 6, tools: [invalid], toolsets: core([tool.name]) };
  await expectUnusableCatalog(catalog, /^INVALID_CATALOG$/u);
});

async function expectUnusableCatalog(catalog: unknown, code: RegExp): Promise<void> {
  const request = vi.fn(async () => catalog);
  const unavailable = vi.fn();
  const client = await connected(createServer({ request, close: () => {} }, ["core"], unavailable));
  expect(request).not.toHaveBeenCalled();
  await expect(client.listTools()).rejects.toMatchObject({
    code: -32603,
    data: { code: expect.stringMatching(code) },
  });
  const call = await client.callTool({ name: tool.name, arguments: {} });
  expect(call.structuredContent).toMatchObject({ error: { code: expect.stringMatching(code) } });
  expect(request).toHaveBeenCalledTimes(1);
  expect(unavailable).toHaveBeenCalledTimes(1);
  expect(unavailable.mock.calls[0]?.[0]).toBeInstanceOf(WorkerError);
}

test("negotiates without the worker and reads its catalog once, on first use", async () => {
  const { client, request } = await session();
  expect(request).not.toHaveBeenCalled();
  await client.listTools();
  await client.listTools();
  expect(request.mock.calls).toEqual([
    ["automation.capabilities", { limit: 64, declarations: true }],
  ]);
});

function liveCatalog() {
  return [
    "live.status",
    "live.inspect",
    "live.animation.set_keys",
    "live.receipt",
    "live.capabilities",
  ].map((name) => ({
    ...tool,
    name,
    inputSchema: {
      type: "object" as const,
      additionalProperties: false,
      required: ["operation_id", "expected_fingerprint"],
      properties: {
        operation_id: { type: "string" as const },
        expected_fingerprint: { type: "string" as const },
      },
    },
  }));
}

async function liveSession(mode: "inspect" | "edit") {
  const request = vi.fn(async (_method: string, params: Record<string, unknown> = {}) => ({
    mode,
    operation_id: params["operation_id"],
  }));
  const server = await createLiveServer(
    { request, close: () => {} },
    {
      protocol: "groundzero-live-v2",
      build: liveBuild,
      instanceId: "aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa",
      clientId: "bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb",
      mode,
      tools: liveCatalog(),
      limits: {},
    },
  );
  const client = new Client({ name: "live-adapter-test", version: "1.0.0" });
  const [clientTransport, serverTransport] = InMemoryTransport.createLinkedPair();
  await server.connect(serverTransport);
  await client.connect(clientTransport);
  closers.push(async () => {
    await client.close();
    await server.close();
  });
  return { client, request };
}

test.each(["inspect", "edit"] as const)(
  "uses only the authenticated live catalog, listed whole, in %s mode",
  async (mode) => {
    const { client, request } = await liveSession(mode);
    expect((await client.listTools()).tools).toEqual(liveCatalog());
    expect(request).not.toHaveBeenCalled();
    const args = { operation_id: "shared-operation", expected_fingerprint: "a".repeat(64) };
    await client.callTool({ name: "live.animation.set_keys", arguments: args });
    expect(request).toHaveBeenLastCalledWith("live.animation.set_keys", args);
    const rejected = await client.callTool({ name: "scene.create", arguments: {} });
    expect(rejected.isError).toBe(true);
    expect(request).toHaveBeenCalledTimes(1);
  },
);

test("retains native live permission decisions", async () => {
  const { client, request } = await liveSession("inspect");
  const args = { operation_id: "same-operation", expected_fingerprint: "b".repeat(64) };
  request.mockRejectedValueOnce(
    new WorkerError("permission_denied", "This session is inspect-only"),
  );
  const denied = await client.callTool({ name: "live.animation.set_keys", arguments: args });
  expect(denied.structuredContent).toMatchObject({ error: { code: "permission_denied" } });
});

test("rejects a live catalog that adds detached authority or omits an approved method", async () => {
  const entries = liveCatalog();
  const repeated = [...entries, entries[0] ?? tool];
  for (const tools of [entries.slice(1), [...entries.slice(1), tool], repeated]) {
    await expect(
      createLiveServer(
        { request: async () => ({}), close: () => {} },
        {
          protocol: "groundzero-live-v2",
          build: liveBuild,
          instanceId: "aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa",
          clientId: "bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb",
          mode: "edit",
          tools,
          limits: {},
        },
      ),
    ).rejects.toMatchObject({ code: "INVALID_CATALOG" });
  }
});

test("accepts a live catalog that adds known live tools to the core", async () => {
  const history = ["live.history.undo", "live.history.redo"].map((name) => ({
    ...tool,
    name,
    inputSchema: { type: "object" as const, additionalProperties: false, properties: {} },
  }));
  const server = await createLiveServer(
    { request: async () => ({}), close: () => {} },
    {
      protocol: "groundzero-live-v2",
      build: liveBuild,
      instanceId: "aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa",
      clientId: "bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb",
      mode: "edit",
      tools: [...liveCatalog(), ...history],
      limits: {},
    },
  );
  const client = new Client({ name: "live-adapter-test", version: "1.0.0" });
  const [clientTransport, serverTransport] = InMemoryTransport.createLinkedPair();
  await server.connect(serverTransport);
  await client.connect(clientTransport);
  closers.push(async () => {
    await client.close();
    await server.close();
  });
  const names = (await client.listTools()).tools.map((entry) => entry.name);
  expect(names).toContain("live.history.undo");
  expect(names).toContain("live.history.redo");
});

const SENTINEL = "gzq-argument-sentinel-7d1f";

function writeCall(name: string, extra: Record<string, unknown> = {}) {
  const arguments_ = { name, operation_id: "op-1", expected_revision: "r1", ...extra };
  return { name: tool.name, arguments: arguments_ };
}

test("tells its recorder how each call ended: the tool and the error code, no arguments", async () => {
  const recordCall = vi.fn();
  const { client } = await session(false, { recordCall });
  await client.callTool(writeCall(SENTINEL));
  await client.callTool(writeCall("explode"));
  await client.callTool(writeCall("Shot", { note: SENTINEL }));
  await client.callTool({ name: `no.such.${SENTINEL}`, arguments: {} });
  const records = recordCall.mock.calls.map(([record]) => record as Record<string, unknown>);
  expect(
    records.map((record) => [record["tool"], record["state"], record["errorCategory"]]),
  ).toEqual([
    [tool.name, "ok", undefined],
    [tool.name, "error", "REVISION_CONFLICT"],
    [tool.name, "error", "INVALID_ARGUMENTS"],
    ["(unknown)", "error", "UNKNOWN_TOOL"],
  ]);
  expect(new Set(records.map((record) => record["requestId"])).size).toBe(records.length);
  for (const record of records) {
    expect(record["durationMs"]).toBeGreaterThanOrEqual(0);
    expect(JSON.stringify(record)).not.toContain(SENTINEL);
  }
});

test("a call whose request was cancelled is recorded as cancelled", async () => {
  const recordCall = vi.fn();
  const { client } = await session(false, { recordCall });
  slow.promise = new Promise<void>((resolve) => {
    slow.release = resolve;
  });
  const cancel = new AbortController();
  const answered = client.callTool(writeCall("slow"), { signal: cancel.signal });
  const refused = expect(answered).rejects.toBeDefined();
  // Let the call reach the worker, then let the cancellation reach the server before the
  // worker answers.
  await new Promise((resolve) => setImmediate(resolve));
  cancel.abort();
  await new Promise((resolve) => setImmediate(resolve));
  slow.release();
  await refused;
  await vi.waitFor(() => expect(recordCall).toHaveBeenCalledTimes(1));
  expect(recordCall.mock.calls[0]?.[0]).toMatchObject({ tool: tool.name, state: "cancelled" });
});
