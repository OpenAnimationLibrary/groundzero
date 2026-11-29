import { Client, InMemoryTransport } from "@modelcontextprotocol/client";
import { readFile } from "node:fs/promises";
import { afterEach, expect, test, vi } from "vitest";
import { outputSchema, sessionEffects } from "#mcp/declarations";
import { createServer } from "#mcp/server";
import { MAX_EXPOSED_TOOLS, STARTER_TOOLS, TOOLSET_TOOLS } from "#mcp/toolsets";

function nativeTool(name: string) {
  return {
    name,
    description: `Native ${name}`,
    inputSchema: { type: "object", additionalProperties: false, properties: {} },
    annotations: { readOnlyHint: true, destructiveHint: false, idempotentHint: true },
    outputSchema: outputSchema({ type: "object" }),
    effects: { ...sessionEffects("read"), document: "reads" },
    errors: ["invalid_params"],
  };
}

interface Group {
  name: string;
  tools: string[];
}

function capabilities(groups: Group[]) {
  return {
    protocol_version: 6,
    next_offset: null,
    tools: groups.flatMap((group) => group.tools.map((name) => nativeTool(name))),
    toolsets: groups.map((group) => ({
      name: group.name,
      description: `The ${group.name} tools`,
      tools: group.tools,
    })),
  };
}

const groups: Group[] = [
  { name: "core", tools: ["scene.summary", "scene.create"] },
  { name: "audio", tools: ["audio.inspect", "audio.mixdown"] },
  { name: "rigging", tools: ["rig.inspect"] },
];

const closers: (() => Promise<void>)[] = [];

afterEach(async () => {
  for (const close of closers.splice(0)) await close();
});

async function session(
  toolsets?: string[],
  catalog = capabilities(groups),
  reply: (method: string) => unknown = (method) => ({ ok: method }),
  domains: string[] = ["all"],
) {
  const request = vi.fn(async (method: string) =>
    method === "automation.capabilities" ? catalog : reply(method),
  );
  const server = createServer({ request, close: () => {} }, toolsets, undefined, false, domains);
  const client = new Client({ name: "toolset-test", version: "1.0.0" });
  const changes = vi.fn();
  client.setNotificationHandler("notifications/tools/list_changed", async () => changes());
  const [clientTransport, serverTransport] = InMemoryTransport.createLinkedPair();
  await server.connect(serverTransport);
  await client.connect(clientTransport);
  closers.push(async () => {
    await client.close();
    await server.close();
  });
  return { client, request, changes };
}

async function names(client: Client): Promise<string[]> {
  return (await client.listTools()).tools.map((tool) => tool.name);
}

const toolsetNames = TOOLSET_TOOLS.map((tool) => tool.name);
const starterRow = {
  name: "starter",
  description: expect.stringContaining("Always listed"),
  enabled: true,
  granted: true,
};

test("exposes only core and the toolset tools by default", async () => {
  const { client } = await session();
  expect(await names(client)).toEqual(["scene.summary", "scene.create", ...toolsetNames]);
});

test("refuses a tool of a disabled toolset without calling the worker", async () => {
  const { client, request } = await session();
  const result = await client.callTool({ name: "audio.mixdown", arguments: {} });
  expect(result.isError).toBe(true);
  expect(result.structuredContent).toMatchObject({
    error: { code: "TOOLSET_DISABLED", details: { toolset: "audio" } },
  });
  expect(request).toHaveBeenCalledTimes(1);
});

test("lists toolsets with counts and enabled state", async () => {
  const { client } = await session();
  const result = await client.callTool({ name: "toolsets.list", arguments: {} });
  expect(result.structuredContent).toEqual({
    toolsets: [
      { ...starterRow, tool_count: 2 },
      { name: "core", description: "The core tools", tool_count: 2, enabled: true, granted: true },
      {
        name: "audio",
        description: "The audio tools",
        tool_count: 2,
        enabled: false,
        granted: true,
      },
      {
        name: "rigging",
        description: "The rigging tools",
        tool_count: 1,
        enabled: false,
        granted: true,
      },
    ],
    exposed_tool_count: 2,
  });
});

test("enabling a toolset exposes its tools and announces the change once", async () => {
  const { client, request, changes } = await session();
  const enabled = await client.callTool({
    name: "toolsets.enable",
    arguments: { names: ["audio"] },
  });
  expect(enabled.structuredContent).toMatchObject({ changed: true, exposed_tool_count: 4 });
  await vi.waitFor(() => expect(changes).toHaveBeenCalledTimes(1));
  expect(await names(client)).toContain("audio.mixdown");
  const call = await client.callTool({ name: "audio.mixdown", arguments: {} });
  expect(call.structuredContent).toEqual({ ok: "audio.mixdown" });
  expect(request).toHaveBeenLastCalledWith("audio.mixdown", {});
  const again = await client.callTool({ name: "toolsets.enable", arguments: { names: ["audio"] } });
  expect(again.structuredContent).toMatchObject({ changed: false });
  expect(changes).toHaveBeenCalledTimes(1);
});

test("disabling hides tools again but never disables core", async () => {
  const { client, changes } = await session(["audio"]);
  const core = await client.callTool({ name: "toolsets.disable", arguments: { names: ["core"] } });
  expect(core.structuredContent).toMatchObject({ error: { code: "TOOLSET_REQUIRED" } });
  await client.callTool({ name: "toolsets.disable", arguments: { names: ["audio"] } });
  await vi.waitFor(() => expect(changes).toHaveBeenCalledTimes(1));
  expect(await names(client)).not.toContain("audio.mixdown");
});

test("disabling a toolset withdraws its tools from calls, not only from the listing", async () => {
  const { client, request, changes } = await session(["audio"]);
  const before = await client.callTool({ name: "audio.mixdown", arguments: {} });
  expect(before.structuredContent).toEqual({ ok: "audio.mixdown" });
  await client.callTool({ name: "toolsets.disable", arguments: { names: ["audio"] } });
  await vi.waitFor(() => expect(changes).toHaveBeenCalledTimes(1));
  const calls = request.mock.calls.length;
  const after = await client.callTool({ name: "audio.mixdown", arguments: {} });
  expect(after.structuredContent).toMatchObject({
    error: { code: "TOOLSET_DISABLED", details: { toolset: "audio" } },
  });
  expect(request).toHaveBeenCalledTimes(calls);
  await client.callTool({ name: "toolsets.enable", arguments: { names: ["audio"] } });
  await vi.waitFor(() => expect(changes).toHaveBeenCalledTimes(2));
  const again = await client.callTool({ name: "audio.mixdown", arguments: {} });
  expect(again.structuredContent).toEqual({ ok: "audio.mixdown" });
});

test("rejects unknown toolset names without changing the session", async () => {
  const { client, changes } = await session();
  const result = await client.callTool({
    name: "toolsets.enable",
    arguments: { names: ["audio", "nonexistent"] },
  });
  expect(result.structuredContent).toMatchObject({
    error: { code: "UNKNOWN_TOOLSET", details: { unknown: ["nonexistent"] } },
  });
  expect(await names(client)).not.toContain("audio.mixdown");
  expect(changes).not.toHaveBeenCalled();
});

test("refuses to expose more than the tool limit and keeps the session unchanged", async () => {
  const large = (prefix: string, count: number) =>
    Array.from({ length: count }, (_, index) => `${prefix}.tool${index}`);
  const catalog = capabilities([
    { name: "core", tools: large("core", 200) },
    { name: "extra", tools: large("extra", MAX_EXPOSED_TOOLS - 199) },
  ]);
  const { client } = await session(undefined, catalog);
  const result = await client.callTool({
    name: "toolsets.enable",
    arguments: { names: ["extra"] },
  });
  expect(result.structuredContent).toMatchObject({
    error: { code: "TOOLSET_LIMIT", details: { exposed_tool_count: MAX_EXPOSED_TOOLS + 1 } },
  });
  expect((await names(client)).length).toBe(200 + TOOLSET_TOOLS.length);
});

test("toolsets.enable refuses an ungranted toolset", async () => {
  const { client, changes } = await session(undefined, capabilities(groups), undefined, ["audio"]);
  const before = await names(client);
  const refused = await client.callTool({
    name: "toolsets.enable",
    arguments: { names: ["audio", "rigging"] },
  });
  expect(refused.isError).toBe(true);
  expect(refused.structuredContent).toMatchObject({
    error: { code: "GRANT_REQUIRED", details: { toolsets: ["rigging"] } },
  });
  expect(await names(client)).toEqual(before);
  expect(changes).not.toHaveBeenCalled();
  const listed = await client.callTool({ name: "toolsets.list", arguments: {} });
  expect(listed.structuredContent).toMatchObject({
    toolsets: [
      { name: "starter", granted: true },
      { name: "core", granted: true },
      { name: "audio", granted: true },
      { name: "rigging", granted: false },
    ],
  });
  const enabled = await client.callTool({
    name: "toolsets.enable",
    arguments: { names: ["audio"] },
  });
  expect(enabled.structuredContent).toMatchObject({ changed: true });
});

test("all enables only the granted toolsets", async () => {
  const { client } = await session(["all"], capabilities(groups), undefined, ["audio"]);
  expect(await names(client)).toEqual([
    "scene.summary",
    "scene.create",
    "audio.inspect",
    "audio.mixdown",
    ...toolsetNames,
  ]);
});

test("selects toolsets at startup, including all", async () => {
  const { client } = await session(["all"]);
  expect(await names(client)).toEqual([...groups.flatMap((group) => group.tools), ...toolsetNames]);
  const { client: unknown } = await session(["nonexistent"]);
  await expect(names(unknown)).rejects.toMatchObject({ data: { code: "UNKNOWN_TOOLSET" } });
});

test.each([
  [
    "a tool in two toolsets",
    [
      { name: "core", tools: ["a"] },
      { name: "x", tools: ["a"] },
    ],
    ["a"],
  ],
  ["a tool in no toolset", [{ name: "core", tools: ["a"] }], ["a", "b"]],
  ["no core toolset", [{ name: "audio", tools: ["a"] }], ["a"]],
  ["a reserved tool name", [{ name: "core", tools: ["toolsets.list"] }], ["toolsets.list"]],
])("rejects a native catalog with %s", async (_label, toolsets, tools) => {
  const catalog = {
    protocol_version: 6,
    next_offset: null,
    tools: tools.map((name) => nativeTool(name)),
    toolsets: toolsets.map((group) => ({ ...group, description: "Tools" })),
  };
  const { client } = await session(undefined, catalog);
  await expect(names(client)).rejects.toMatchObject({ data: { code: "INVALID_CATALOG" } });
});

test("toolset tools are listed lean and described on request", async () => {
  const { client } = await session();
  const listed = (await client.listTools()).tools.filter((tool) =>
    tool.name.startsWith("toolsets."),
  );
  expect(listed.map((tool) => tool.name)).toEqual(toolsetNames);
  for (const tool of listed) {
    expect(tool).not.toHaveProperty("outputSchema");
    expect(tool).not.toHaveProperty("_meta");
  }
  expect(listed[0]?.annotations?.readOnlyHint).toBe(true);
  for (const [name, args] of [
    ["toolsets.list", {}],
    ["toolsets.enable", { names: ["audio"] }],
    ["toolsets.disable", { names: ["audio"] }],
  ] as const) {
    const result = await client.callTool({ name, arguments: args });
    expect(result.isError).toBeUndefined();
    expect(result._meta?.["groundzero/output_mismatch"]).toBeUndefined();
  }
});

function toolsetState(configured: boolean, reasons: string[] = []) {
  return {
    compiled: true,
    installed: null,
    configured,
    loaded: null,
    verified: "not_applicable",
    usable: configured,
    activation: { kind: "toolset", name: "audio" },
    reasons,
  };
}

test("runtime.inspect reports which toolsets this session has enabled", async () => {
  const runtimeGroups = [{ name: "core", tools: ["runtime.inspect"] }, ...groups.slice(1)];
  const native = {
    platform: { os: "macos" },
    toolsets: [
      { name: "audio", state: toolsetState(true) },
      { name: "rigging", state: { ...toolsetState(true), activation: { kind: "toolset" } } },
    ],
  };
  const { client } = await session(["audio"], capabilities(runtimeGroups), () => native);
  const enabled = await client.callTool({ name: "runtime.inspect", arguments: {} });
  expect(enabled.structuredContent).toEqual({
    platform: { os: "macos" },
    toolsets: [
      { name: "audio", state: toolsetState(true) },
      {
        name: "rigging",
        state: {
          ...toolsetState(false, ["toolset_disabled"]),
          activation: { kind: "toolset" },
        },
      },
    ],
  });
  await client.callTool({ name: "toolsets.disable", arguments: { names: ["audio"] } });
  const disabled = await client.callTool({ name: "runtime.inspect", arguments: {} });
  const reported = disabled.structuredContent as { toolsets: unknown[] };
  expect(reported.toolsets).toContainEqual({
    name: "audio",
    state: toolsetState(false, ["toolset_disabled"]),
  });
});

test("other native results pass through unchanged", async () => {
  const native = { toolsets: [{ name: "audio", state: toolsetState(true) }] };
  const { client } = await session(["all"], capabilities(groups), () => native);
  const result = await client.callTool({ name: "audio.inspect", arguments: {} });
  expect(result.structuredContent).toEqual(native);
});

test.each(["oneOf", "anyOf", "allOf", "not", "$ref"])(
  "rejects a native tool whose input schema has %s at its root",
  async (keyword) => {
    const catalog = capabilities(groups);
    const [first] = catalog.tools;
    if (!first) throw new Error("fixture catalog is empty");
    first.inputSchema = { ...first.inputSchema, [keyword]: [] } as typeof first.inputSchema;
    const { client } = await session(undefined, catalog);
    await expect(names(client)).rejects.toThrow(`${first.name} must be a plain object`);
  },
);

const starterGroups: Group[] = [
  { name: "core", tools: ["scene.summary", "fx.create", "scene.create"] },
  { name: "audio", tools: ["audio.inspect"] },
  { name: "rigging", tools: ["rig.inspect"] },
];

test("the starter view lists only the starter tools of core until core is enabled", async () => {
  const { client, request, changes } = await session(["starter"], capabilities(starterGroups));
  expect(await names(client)).toEqual(["scene.summary", "scene.create", ...toolsetNames]);
  const hidden = await client.callTool({ name: "fx.create", arguments: {} });
  expect(hidden.structuredContent).toMatchObject({
    error: { code: "TOOLSET_DISABLED", details: { toolset: "core" } },
  });
  expect(request).toHaveBeenCalledTimes(1);
  const listed = await client.callTool({ name: "toolsets.list", arguments: {} });
  expect(listed.structuredContent).toEqual({
    toolsets: [
      { ...starterRow, tool_count: 2 },
      { name: "core", description: "The core tools", tool_count: 3, enabled: false, granted: true },
      {
        name: "audio",
        description: "The audio tools",
        tool_count: 1,
        enabled: false,
        granted: true,
      },
      {
        name: "rigging",
        description: "The rigging tools",
        tool_count: 1,
        enabled: false,
        granted: true,
      },
    ],
    exposed_tool_count: 2,
  });
  const enabled = await client.callTool({
    name: "toolsets.enable",
    arguments: { names: ["core"] },
  });
  expect(enabled.structuredContent).toMatchObject({ changed: true, exposed_tool_count: 3 });
  await vi.waitFor(() => expect(changes).toHaveBeenCalledTimes(1));
  expect(await names(client)).toEqual([
    "scene.summary",
    "fx.create",
    "scene.create",
    ...toolsetNames,
  ]);
  const called = await client.callTool({ name: "fx.create", arguments: {} });
  expect(called.structuredContent).toEqual({ ok: "fx.create" });
  for (const name of ["starter", "core"]) {
    const refused = await client.callTool({
      name: "toolsets.disable",
      arguments: { names: [name] },
    });
    expect(refused.structuredContent).toMatchObject({ error: { code: "TOOLSET_REQUIRED" } });
  }
});

test("the starter view widens no grant", async () => {
  const catalog = capabilities(starterGroups);
  const { client } = await session(["starter", "audio"], catalog, undefined, ["audio"]);
  expect(await names(client)).toEqual([
    "scene.summary",
    "scene.create",
    "audio.inspect",
    ...toolsetNames,
  ]);
  const refused = await client.callTool({
    name: "toolsets.enable",
    arguments: { names: ["rigging"] },
  });
  expect(refused.structuredContent).toMatchObject({ error: { code: "GRANT_REQUIRED" } });
  const hidden = await client.callTool({ name: "rig.inspect", arguments: {} });
  expect(hidden.structuredContent).toMatchObject({ error: { code: "TOOLSET_DISABLED" } });
});

test("naming a toolset without starter still lists core whole", async () => {
  const { client } = await session(["audio"], capabilities(starterGroups));
  expect(await names(client)).toEqual([
    "scene.summary",
    "fx.create",
    "scene.create",
    "audio.inspect",
    ...toolsetNames,
  ]);
});

test("a native toolset may not take the starter name", async () => {
  const catalog = capabilities([...groups, { name: "starter", tools: ["x.y"] }]);
  const { client } = await session(undefined, catalog);
  await expect(names(client)).rejects.toThrow("Toolset starter is reserved");
});

test("lists and calls a starter tool of a disabled toolset the launch grants", async () => {
  const animated: Group[] = [
    ...starterGroups,
    { name: "animation", tools: ["animation.set_keys"] },
  ];
  const { client } = await session(["starter"], capabilities(animated));
  expect(await names(client)).toEqual([
    "scene.summary",
    "scene.create",
    "animation.set_keys",
    ...toolsetNames,
  ]);
  const called = await client.callTool({ name: "animation.set_keys", arguments: {} });
  expect(called.structuredContent).toEqual({ ok: "animation.set_keys" });
  const listed = await client.callTool({ name: "toolsets.list", arguments: {} });
  expect(listed.structuredContent).toMatchObject({
    toolsets: [{ ...starterRow, tool_count: 3 }, { name: "core" }, { name: "audio" }, {}, {}],
    exposed_tool_count: 3,
  });
  const enabled = await client.callTool({
    name: "toolsets.enable",
    arguments: { names: ["core", "animation"] },
  });
  expect(enabled.structuredContent).toMatchObject({ changed: true, exposed_tool_count: 4 });
  const ungranted = await session(["starter", "audio"], capabilities(animated), undefined, [
    "audio",
  ]);
  expect(await names(ungranted.client)).not.toContain("animation.set_keys");
});

interface CensusTool {
  toolset?: string;
  origin?: string;
  writes?: boolean;
}

async function census(): Promise<{ tools: Record<string, CensusTool> }> {
  return JSON.parse(
    await readFile(new URL("../../../ci-scripts/mcp_census.json", import.meta.url), "utf8"),
  ) as { tools: Record<string, CensusTool> };
}

test("every starter tool belongs to a native toolset in the census", async () => {
  const { tools } = await census();
  for (const name of STARTER_TOOLS) {
    expect(tools[name]?.origin, name).toBe("worker");
    expect(tools[name]?.toolset, name).toMatch(/^[a-z][a-z0-9-]*$/u);
  }
  expect(new Set(STARTER_TOOLS).size).toBe(STARTER_TOOLS.length);
});

test("the starter view lists runtime.inspect, a read, and fits the exposed-tool limit", async () => {
  const { tools } = await census();
  expect(STARTER_TOOLS).toContain("runtime.inspect");
  expect(tools["runtime.inspect"]).toMatchObject({ origin: "worker", writes: false });
  expect(STARTER_TOOLS.length + TOOLSET_TOOLS.length).toBeLessThanOrEqual(MAX_EXPOSED_TOOLS);
});

test("the starter view lists runtime.inspect and answers it before core is enabled", async () => {
  const runtimeGroups: Group[] = [
    { name: "core", tools: ["scene.summary", "fx.create", "scene.create", "runtime.inspect"] },
    ...starterGroups.slice(1),
  ];
  const { client } = await session(["starter"], capabilities(runtimeGroups), () => ({
    platform: { os: "macos" },
  }));
  expect(await names(client)).toEqual([
    "scene.summary",
    "scene.create",
    "runtime.inspect",
    ...toolsetNames,
  ]);
  const inspected = await client.callTool({ name: "runtime.inspect", arguments: {} });
  expect(inspected.isError).not.toBe(true);
  expect(inspected.structuredContent).toEqual({ platform: { os: "macos" } });
});
