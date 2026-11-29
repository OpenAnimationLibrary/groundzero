import { Client, InMemoryTransport } from "@modelcontextprotocol/client";
import { readFileSync } from "node:fs";
import { afterEach, expect, test, vi } from "vitest";
import { LIVE_ADAPTER_TOOLS, LIVE_TOOL_NAMES, liveEditorCatalog } from "#mcp/live-protocol";
import type { LiveHello } from "#mcp/live-protocol";
import {
  CORE_DETACHED_LIVE_TOOLSETS,
  LIVE_TOOLSET_NAMES,
  liveToolset,
  liveToolsetState,
} from "#mcp/live-toolsets";
import { createDiscoverServer, createLiveServer } from "#mcp/server";

interface CensusTool {
  origin: string;
  toolset: string;
}

const census = JSON.parse(
  readFileSync(new URL("../../../ci-scripts/mcp_census.json", import.meta.url), "utf8"),
) as { tools: Record<string, CensusTool> };

/** The toolset the census, which is checked against the native catalog, gives a live tool. */
function detachedToolset(name: string): string {
  const detached = census.tools[name.slice("live.".length)];
  return detached?.origin === "worker" ? detached.toolset : "core";
}

const everyLiveTool = [...LIVE_TOOL_NAMES, ...LIVE_ADAPTER_TOOLS];
const catalog = liveEditorCatalog(true);
const closers: (() => Promise<void>)[] = [];
afterEach(async () => {
  for (const close of closers.splice(0)) await close();
});

function hello(): LiveHello {
  return {
    protocol: "groundzero-live-v2",
    build: { application: "groundzero", version: "1.8", build_digest: "c".repeat(64) },
    instanceId: "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa",
    clientId: "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb",
    mode: "edit",
    tools: catalog.map((name) => ({
      name,
      description: "Native fixture tool",
      inputSchema: { type: "object", properties: {}, additionalProperties: false },
      annotations: { readOnlyHint: true },
    })),
    limits: {},
  };
}

async function session(toolsets?: string[]) {
  const request = vi.fn(async (method: string) => ({ method }));
  const server = await createLiveServer({ request, close: () => {} }, hello(), false, toolsets);
  const client = new Client({ name: "live-toolsets-test", version: "1.0.0" });
  const [clientTransport, serverTransport] = InMemoryTransport.createLinkedPair();
  await server.connect(serverTransport);
  await client.connect(clientTransport);
  closers.push(async () => {
    await client.close();
    await server.close();
  });
  return { client, request };
}

async function listed(client: Client): Promise<string[]> {
  return (await client.listTools()).tools.map((tool) => tool.name).sort();
}

/** The toolset the census gives a live tool, or its listed move out of core. */
function expectedToolset(name: string): string {
  return CORE_DETACHED_LIVE_TOOLSETS[name] ?? detachedToolset(name);
}

function inToolsets(toolsets: string[]): string[] {
  return catalog.filter((name) => toolsets.includes(expectedToolset(name)));
}

test("every live tool is in the toolset of its detached tool, or in core", () => {
  for (const name of everyLiveTool) {
    expect([name, liveToolset(name)]).toEqual([name, expectedToolset(name)]);
  }
});

test("a live tool moved out of core has its detached tool in core and a known toolset", () => {
  const detached = new Set(Object.values(census.tools).map((tool) => tool.toolset));
  for (const [name, toolset] of Object.entries(CORE_DETACHED_LIVE_TOOLSETS)) {
    expect([name, detachedToolset(name)]).toEqual([name, "core"]);
    expect([name, detached.has(toolset)]).toEqual([name, true]);
    expect(LIVE_TOOL_NAMES.has(name)).toBe(true);
  }
});

test("the live toolsets partition the live tools, so none can vanish", () => {
  const tools = everyLiveTool.map((name) => ({
    name,
    inputSchema: { type: "object" as const },
  }));
  const owners = new Map<string, string[]>();
  for (const toolset of LIVE_TOOLSET_NAMES) {
    for (const tool of liveToolsetState(tools, [toolset]).enabledTools()) {
      owners.set(tool.name, [...(owners.get(tool.name) ?? []), toolset]);
    }
  }
  for (const name of everyLiveTool) {
    const expected = liveToolset(name) === "core" ? LIVE_TOOLSET_NAMES : [liveToolset(name)];
    expect([name, owners.get(name)]).toEqual([name, expected]);
  }
  const all = liveToolsetState(tools, ["all"]).enabledTools();
  expect(all.map((tool) => tool.name)).toEqual(everyLiveTool);
});

test("the core live toolset holds the tools only the live editor has", () => {
  for (const name of [
    "live.status",
    "live.inspect",
    "live.capabilities",
    "live.receipt",
    "live.history.undo",
    "live.history.redo",
    "live.session.get",
    "live.session.set",
    "live.attach",
  ]) {
    expect([name, liveToolset(name)]).toEqual([name, "core"]);
  }
});

test("without toolsets, and with all, a live session lists the whole catalog", async () => {
  expect(await listed((await session()).client)).toEqual(catalog);
  expect(await listed((await session(["all"])).client)).toEqual(catalog);
});

test("the core toolset alone lists exactly the core live tools", async () => {
  const names = await listed((await session(["core"])).client);
  expect(names).toEqual(inToolsets(["core"]));
  expect(names).toContain("live.status");
  expect(names).not.toContain("live.cells.set");
  expect(names.length).toBeLessThan(catalog.length);
});

test.each([["sheet"], ["rigging"], ["fx-graph"], ["intake"], ["sheet", "rigging"]])(
  "the %s toolsets list their live tools and the core ones",
  async (...toolsets) => {
    const names = await listed((await session(toolsets)).client);
    expect(names).toEqual(inToolsets(["core", ...toolsets]));
    expect(names.length).toBeGreaterThan(inToolsets(["core"]).length);
  },
);

test("a call to a live tool outside the selected toolsets never reaches the editor", async () => {
  const { client, request } = await session(["rigging"]);
  const refused = await client.callTool({ name: "live.cells.set", arguments: {} });
  expect(refused.isError).toBe(true);
  expect(refused.structuredContent).toEqual({
    error: {
      code: "TOOLSET_DISABLED",
      message: 'Enable the "sheet" toolset to use live.cells.set',
      details: { toolset: "sheet" },
    },
  });
  expect(request).not.toHaveBeenCalled();
  await client.callTool({ name: "live.object.rename", arguments: {} });
  await client.callTool({ name: "live.status", arguments: {} });
  expect(request.mock.calls.map(([method]) => method)).toEqual([
    "live.object.rename",
    "live.status",
  ]);
});

test("an unknown toolset name is refused with the names a live session has", async () => {
  await expect(session(["audio"])).rejects.toMatchObject({
    code: "UNKNOWN_TOOLSET",
    message: "Unknown toolset: audio",
    details: { unknown: ["audio"], available: LIVE_TOOLSET_NAMES },
  });
});

test("a discovered session lists its toolsets and live.attach", async () => {
  const launch = () => ({
    ready: Promise.resolve(hello()),
    request: async () => ({}),
    close: () => {},
  });
  const server = await createDiscoverServer(launch, false, ["core"]);
  const client = new Client({ name: "live-toolsets-test", version: "1.0.0" });
  const [clientTransport, serverTransport] = InMemoryTransport.createLinkedPair();
  await server.connect(serverTransport);
  await client.connect(clientTransport);
  closers.push(async () => {
    await client.close();
    await server.close();
  });
  expect(await listed(client)).toEqual([...inToolsets(["core"]), "live.attach"].sort());
  const refused = await client.callTool({ name: "live.cells.set", arguments: {} });
  expect(refused.structuredContent).toMatchObject({ error: { code: "TOOLSET_DISABLED" } });
});
