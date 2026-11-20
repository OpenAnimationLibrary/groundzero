import { Client, InMemoryTransport } from "@modelcontextprotocol/client";
import { afterEach, expect, test, vi } from "vitest";
import { WorkerError } from "#mcp/errors";
import type { LiveHello } from "#mcp/live-protocol";
import { parseOptions } from "#mcp/options";
import { createDiscoverServer } from "#mcp/server";
import type { LiveConnectionLike } from "#mcp/server";

const closers: (() => Promise<void>)[] = [];
afterEach(async () => {
  for (const close of closers.splice(0)) await close();
});

const build = { application: "groundzero" as const, version: "1.8", build_digest: "c".repeat(64) };
const instances = [
  { instance_id: "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa", pid: 11, mode: "edit" },
  { instance_id: "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb", pid: 12, mode: "inspect" },
];
const core = [
  "live.status",
  "live.inspect",
  "live.stage.set_key_value",
  "live.fx.set_scalar_value",
  "live.receipt",
  "live.capabilities",
];

function hello(instanceId: string): LiveHello {
  return {
    protocol: "groundzero-live-v2",
    build,
    instanceId,
    clientId: "cccccccc-cccc-4ccc-8ccc-cccccccccccc",
    mode: "edit",
    tools: core.map((name) => ({
      name,
      description: "Native fixture tool",
      inputSchema: { type: "object", properties: {}, additionalProperties: false },
      annotations: { readOnlyHint: true },
    })),
    limits: {},
  };
}

function refused(cause: string, listed: unknown[]): LiveConnectionLike {
  return {
    ready: Promise.reject(
      new WorkerError("LIVE_UNAVAILABLE", "refused", { cause, instances: listed }),
    ),
    request: async () => ({}),
    close: () => {},
  };
}

function attached(instanceId: string): LiveConnectionLike & { calls: string[] } {
  const calls: string[] = [];
  return {
    calls,
    ready: Promise.resolve(hello(instanceId)),
    request: async (method: string) => {
      calls.push(method);
      return { instance_id: instanceId, method };
    },
    close: () => {},
  };
}

async function connected(launch: (id?: string) => LiveConnectionLike) {
  const server = await createDiscoverServer(launch);
  const client = new Client({ name: "live-discover-test", version: "1.0.0" });
  const changed = vi.fn();
  client.setNotificationHandler("notifications/tools/list_changed", changed);
  const [clientTransport, serverTransport] = InMemoryTransport.createLinkedPair();
  await server.connect(serverTransport);
  await client.connect(clientTransport);
  closers.push(async () => {
    await client.close();
    await server.close();
  });
  return { client, changed };
}

async function names(client: Client): Promise<string[]> {
  return (await client.listTools()).tools.map((tool) => tool.name).sort();
}

test("attaches to the one listening editor and adds live.attach to its catalog", async () => {
  const connection = attached(instances[0]?.instance_id ?? "");
  const { client } = await connected(() => connection);
  expect(await names(client)).toEqual([...core, "live.attach"].sort());
  await client.callTool({ name: "live.inspect", arguments: {} });
  expect(connection.calls).toEqual(["live.inspect"]);
});

test.each([
  ["no_instance", []],
  ["several_instances", instances],
])("with %s lists the instances and waits for live.attach", async (cause, listed) => {
  const launch = vi.fn((id?: string) => (id === undefined ? refused(cause, listed) : attached(id)));
  const { client, changed } = await connected(launch);
  expect(await names(client)).toEqual(["live.attach", "live.status"]);
  const status = await client.callTool({ name: "live.status", arguments: {} });
  expect(status.structuredContent).toEqual({ attached: false, cause, instances: listed });
  const chosen = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
  const attachedResult = await client.callTool({
    name: "live.attach",
    arguments: { instance_id: chosen },
  });
  expect(attachedResult.structuredContent).toMatchObject({ instance_id: chosen, mode: "edit" });
  expect(launch).toHaveBeenLastCalledWith(chosen);
  await vi.waitFor(() => expect(changed).toHaveBeenCalled());
  expect(await names(client)).toEqual([...core, "live.attach"].sort());
});

test("a refused attach keeps the session unattached and names the cause", async () => {
  const launch = (id?: string) =>
    id === undefined ? refused("several_instances", instances) : refused("no_instance", []);
  const { client } = await connected(launch);
  const result = await client.callTool({
    name: "live.attach",
    arguments: { instance_id: "dddddddd-dddd-4ddd-8ddd-dddddddddddd" },
  });
  expect(result.isError).toBe(true);
  expect(result.structuredContent).toMatchObject({ error: { code: "LIVE_UNAVAILABLE" } });
  const status = await client.callTool({ name: "live.status", arguments: {} });
  expect(status.structuredContent).toMatchObject({ attached: false, cause: "several_instances" });
});

test("--live-discover excludes --live-session and every detached option", async () => {
  const executable = process.execPath;
  await expect(
    parseOptions(["--executable", executable, "--live-discover"]),
  ).resolves.toMatchObject({ liveSession: undefined });
  await expect(
    parseOptions(["--executable", executable, "--live-discover", "--live-session", "/tmp/s"]),
  ).rejects.toThrow("either --live-session or --live-discover");
  await expect(
    parseOptions(["--executable", executable, "--live-discover", "--workspace", "/tmp"]),
  ).rejects.toThrow("cannot be combined");
});
