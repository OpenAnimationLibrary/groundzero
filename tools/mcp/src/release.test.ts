import { Client, InMemoryTransport } from "@modelcontextprotocol/client";
import { mkdir, mkdtemp, realpath, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { afterEach, expect, test, vi } from "vitest";
import { outputSchema, sessionEffects } from "#mcp/declarations";
import { WorkerError } from "#mcp/errors";
import type { LiveHello } from "#mcp/live-protocol";
import {
  RELEASE_FILE,
  readRelease,
  releaseFilePath,
  releasePlaces,
  releaseReader,
  requireRelease,
} from "#mcp/release";
import type { ReleaseCheck, ReleaseReader } from "#mcp/release";
import { createDiscoverServer, createLiveServer, createServer } from "#mcp/server";
import type { LiveConnectionLike } from "#mcp/server";

const scratch: string[] = [];
const closers: (() => Promise<void>)[] = [];

afterEach(async () => {
  for (const close of closers.splice(0)) await close();
  for (const directory of scratch.splice(0)) await rm(directory, { recursive: true, force: true });
});

const DIGEST = "a".repeat(64);
const OTHER_DIGEST = "b".repeat(64);
const record = {
  schema: 1,
  version: "1.8",
  build_digest: DIGEST,
  protocol_version: 6,
  adapter_version: "0.1.0",
};

/** An installed adapter's folder, `<root>/mcp/dist/cli.js`, with the record written as given. */
async function installed(
  contents: string | undefined,
  name = "GroundZero mcp ünï 動画",
): Promise<string> {
  const root = await realpath(await mkdtemp(join(tmpdir(), "groundzero-release-")));
  scratch.push(root);
  const mcp = join(root, name, "mcp");
  await mkdir(join(mcp, "dist"), { recursive: true });
  if (contents !== undefined) await writeFile(join(mcp, RELEASE_FILE), contents);
  return join(mcp, "dist", "cli.js");
}

function checkOf(
  adapterFile: string,
  executable = "/Apps/GroundZero.app/Contents/MacOS/OpenToonz",
) {
  return {
    release: {
      version: record.version,
      buildDigest: DIGEST,
      protocolVersion: 6,
      adapterVersion: record.adapter_version,
    },
    releaseFile: releaseFilePath(adapterFile),
    adapterFile,
    executable,
  } satisfies ReleaseCheck;
}

test("the record sits beside dist/, also in a folder with spaces and Unicode", async () => {
  const adapter = await installed(JSON.stringify(record));
  expect(releaseFilePath(adapter)).toBe(adapter.replace(join("dist", "cli.js"), RELEASE_FILE));
  expect(await readRelease(adapter)).toEqual({
    release: {
      version: "1.8",
      buildDigest: DIGEST,
      protocolVersion: 6,
      adapterVersion: "0.1.0",
    },
    releaseFile: releaseFilePath(adapter),
  });
});

test("the record of a macOS archive also names the oldest macOS it starts on", async () => {
  const minimum = { version: "27.2", file: "Contents/Frameworks/liblz4.1.dylib" };
  const adapter = await installed(JSON.stringify({ ...record, minimum_system: minimum }));
  expect(await readRelease(adapter)).toEqual({
    release: {
      version: "1.8",
      buildDigest: DIGEST,
      protocolVersion: 6,
      adapterVersion: "0.1.0",
    },
    releaseFile: releaseFilePath(adapter),
  });
});

test("a source checkout has no record and is matched by the native protocol alone", async () => {
  const adapter = await installed(undefined);
  expect(await readRelease(adapter)).toBeUndefined();
  expect(await releaseReader(adapter, "/app")()).toBeUndefined();
  expect(() => requireRelease(undefined, { version: "9", build_digest: DIGEST }, 6)).not.toThrow();
});

const BAD_RECORDS: [string, string][] = [
  ["it is not JSON", "{not json"],
  ["it is not a JSON object", "[]"],
  ["it must have exactly the fields", JSON.stringify({ ...record, extra: 1 })],
  [
    "it must have exactly the fields",
    JSON.stringify({ schema: 1, version: "1.8", build_digest: DIGEST }),
  ],
  [
    "it must have exactly the fields",
    JSON.stringify({
      schema: 1,
      build_digest: DIGEST,
      protocol_version: 6,
      adapter_version: "0.1.0",
      minimum_system: { version: "27.2", file: "a" },
    }),
  ],
  ["schema 2 is not supported", JSON.stringify({ ...record, schema: 2 })],
  [
    "minimum_system must be an object with exactly",
    JSON.stringify({ ...record, minimum_system: "27.2" }),
  ],
  [
    "minimum_system must be an object with exactly",
    JSON.stringify({ ...record, minimum_system: { version: "27.2" } }),
  ],
  [
    "minimum_system must be an object with exactly",
    JSON.stringify({ ...record, minimum_system: { version: "27.2", file: "a", extra: 1 } }),
  ],
  [
    "minimum_system version must be a macOS version",
    JSON.stringify({ ...record, minimum_system: { version: "27", file: "a" } }),
  ],
  [
    "minimum_system file must be text",
    JSON.stringify({ ...record, minimum_system: { version: "27.2", file: "" } }),
  ],
  [
    "build_digest must be 64 lowercase",
    JSON.stringify({ ...record, build_digest: "A".repeat(64) }),
  ],
  ["build_digest must be 64 lowercase", JSON.stringify({ ...record, build_digest: "abc" })],
  [
    "protocol_version must be a positive integer",
    JSON.stringify({ ...record, protocol_version: 0 }),
  ],
  [
    "protocol_version must be a positive integer",
    JSON.stringify({ ...record, protocol_version: 6.5 }),
  ],
  ["a version must be text", JSON.stringify({ ...record, version: "" })],
  ["a version must be text", JSON.stringify({ ...record, adapter_version: 1 })],
  ["a version must be text", JSON.stringify({ ...record, version: "v".repeat(65) })],
  ["it is too large", JSON.stringify({ ...record, version: "v".repeat(5000) })],
];

test.each(BAD_RECORDS)("a damaged record is refused, never skipped: %s", async (reason, text) => {
  const adapter = await installed(text);
  const refusal = await readRelease(adapter).catch((error: unknown) => error);
  expect(refusal).toBeInstanceOf(WorkerError);
  expect(refusal).toMatchObject({ code: "INCOMPATIBLE_WORKER" });
  const message = (refusal as WorkerError).message;
  expect(message).toContain(`[adapter]/${RELEASE_FILE} is not a valid GroundZero release record`);
  expect(message).not.toContain(dirname(releaseFilePath(adapter)));
  expect(message).toContain(reason);
  expect(message).toContain("Fix: reinstall GroundZero from its archive");
});

test("an unreadable record is refused by its error code, with no path", async () => {
  const adapter = await installed(undefined);
  await mkdir(releaseFilePath(adapter));
  const refusal = await readRelease(adapter).catch((error: unknown) => error);
  expect(refusal).toMatchObject({
    code: "INCOMPATIBLE_WORKER",
    message: expect.stringMatching(/it cannot be read \(E[A-Z]+\)/u),
  });
  expect((refusal as WorkerError).message).not.toContain(dirname(releaseFilePath(adapter)));
});

test("a matching build passes", () => {
  const check = checkOf("/Apps/GroundZero.app/Contents/Resources/mcp/dist/cli.js");
  expect(() => requireRelease(check, { version: "1.8", build_digest: DIGEST }, 6)).not.toThrow();
});

const MISMATCHES: [string, { version: string; build_digest: string }, number, string[]][] = [
  ["version", { version: "1.9", build_digest: DIGEST }, 6, ["version"]],
  ["digest", { version: "1.8", build_digest: OTHER_DIGEST }, 6, ["build_digest"]],
  ["both", { version: "1.9", build_digest: OTHER_DIGEST }, 6, ["version", "build_digest"]],
  ["protocol", { version: "1.8", build_digest: DIGEST }, 7, ["protocol"]],
];

test.each(MISMATCHES)(
  "a %s mismatch is refused, naming both builds and the fix, and the places by label",
  (_name, build, protocol, differs) => {
    const adapter = "/Users/ann/GroundZero Ünï.app/Contents/Resources/mcp/dist/cli.js";
    const executable = "/Volumes/Other Disk/GroundZero.app/Contents/MacOS/OpenToonz";
    let refusal: unknown;
    try {
      requireRelease(checkOf(adapter, executable), build, protocol);
    } catch (error) {
      refusal = error;
    }
    expect(refusal).toBeInstanceOf(WorkerError);
    const error = refusal as WorkerError;
    expect(error.code).toBe("INCOMPATIBLE_WORKER");
    expect(error.details["differs"]).toEqual(differs);
    for (const text of [
      "application [app]",
      "adapter [adapter]/dist/cli.js",
      "release [adapter]/release.json",
      `version ${build.version}`,
      `build digest ${build.build_digest}`,
      `version ${record.version}`,
      `build digest ${DIGEST}`,
      "reinstall GroundZero from its archive",
      "--executable at the application this adapter came with",
    ]) {
      expect(error.message).toContain(text);
    }
    const sent = `${error.message}\n${JSON.stringify(error.details)}`;
    for (const place of ["Ann", "ann", "Other Disk", "Ünï", "/Users", "/Volumes", "OpenToonz"]) {
      expect(sent).not.toContain(place);
    }
  },
);

test("doctor is told the paths the labels of a refusal stand for", () => {
  const adapter = "/Apps/GroundZero.app/Contents/Resources/mcp/dist/cli.js";
  const executable = "/Apps/GroundZero.app/Contents/MacOS/OpenToonz";
  expect(releasePlaces(adapter, executable)).toEqual([
    ["[app]", executable],
    ["[adapter]", "/Apps/GroundZero.app/Contents/Resources/mcp"],
  ]);
  expect(releasePlaces(adapter)).toEqual([
    ["[adapter]", "/Apps/GroundZero.app/Contents/Resources/mcp"],
  ]);
});

const probe = {
  name: "probe.echo",
  description: "Return nothing.",
  inputSchema: { type: "object", additionalProperties: false, properties: {} },
  annotations: {
    readOnlyHint: true,
    destructiveHint: false,
    idempotentHint: true,
    openWorldHint: false,
  },
  outputSchema: outputSchema({ type: "object" }),
  effects: sessionEffects("read"),
  errors: ["invalid_params"],
  toolset: "core",
};

function capabilities(worker: unknown, protocol = 6) {
  return {
    protocol_version: protocol,
    ...(worker === undefined ? {} : { worker }),
    tools: [probe],
    tool_count: 1,
    next_offset: null,
    toolsets: [{ name: "core", description: "Core tools", tools: [probe.name] }],
  };
}

const reported = { application: "groundzero", version: "1.8", build_digest: DIGEST };
const reader =
  (check: ReleaseCheck | undefined): ReleaseReader =>
  async () =>
    check;

async function detached(catalog: unknown, releaseCheck?: ReleaseReader): Promise<Client> {
  const request = vi.fn(async () => catalog);
  const api = {
    request,
    close: () => {},
    ...(releaseCheck === undefined ? {} : { releaseCheck }),
  };
  const server = createServer(api, ["core"], () => {});
  const client = new Client({ name: "release-test", version: "1.0.0" });
  const [clientTransport, serverTransport] = InMemoryTransport.createLinkedPair();
  await server.connect(serverTransport);
  await client.connect(clientTransport);
  closers.push(async () => {
    await client.close();
    await server.close();
  });
  return client;
}

const NAMES_BOTH = {
  message: expect.stringContaining(`build digest ${OTHER_DIGEST}`) as unknown,
  data: { code: "INCOMPATIBLE_WORKER" },
};

test("a worker of the release this adapter was packaged with lists its tools", async () => {
  const check = checkOf("/gz/mcp/dist/cli.js");
  const client = await detached(capabilities({ instance_id: "w", build: reported }), reader(check));
  expect((await client.listTools()).tools.map((entry) => entry.name)).toContain("probe.echo");
});

test("a worker of another build is refused before any tool is listed", async () => {
  const check = checkOf("/gz/mcp/dist/cli.js");
  const other = { ...reported, build_digest: OTHER_DIGEST };
  const client = await detached(capabilities({ instance_id: "w", build: other }), reader(check));
  await expect(client.listTools()).rejects.toMatchObject(NAMES_BOTH);
  const call = await client.callTool({ name: "probe.echo", arguments: {} });
  expect(call.structuredContent).toMatchObject({ error: { code: "INCOMPATIBLE_WORKER" } });
});

test("a worker that reports another native protocol is refused as before", async () => {
  const check = checkOf("/gz/mcp/dist/cli.js");
  const client = await detached(capabilities({ build: reported }, 7), reader(check));
  await expect(client.listTools()).rejects.toMatchObject({ data: { code: "INCOMPATIBLE_WORKER" } });
});

test("a packaged adapter refuses a worker that does not report its build", async () => {
  const check = checkOf("/gz/mcp/dist/cli.js");
  for (const worker of [undefined, {}, { build: { version: "1.8" } }, { build: "1.8" }]) {
    const client = await detached(capabilities(worker), reader(check));
    await expect(client.listTools()).rejects.toMatchObject({
      message: expect.stringContaining("did not report its build"),
      data: { code: "INCOMPATIBLE_WORKER" },
    });
  }
});

test("a source checkout lists a worker that reports no build, as before", async () => {
  const client = await detached(capabilities(undefined), reader(undefined));
  expect((await client.listTools()).tools.length).toBeGreaterThan(0);
  const bare = await detached(capabilities(undefined));
  expect((await bare.listTools()).tools.length).toBeGreaterThan(0);
});

test("a damaged record is refused when the worker is first used", async () => {
  const damaged = async (): Promise<ReleaseCheck | undefined> => {
    throw new WorkerError("INCOMPATIBLE_WORKER", "/gz/mcp/release.json is not a valid record");
  };
  const client = await detached(capabilities({ build: reported }), damaged);
  await expect(client.listTools()).rejects.toMatchObject({
    message: expect.stringContaining("/gz/mcp/release.json is not a valid record"),
    data: { code: "INCOMPATIBLE_WORKER" },
  });
});

const liveNames = [
  "live.status",
  "live.inspect",
  "live.animation.set_keys",
  "live.receipt",
  "live.capabilities",
];

function hello(build: { version: string; build_digest: string }): LiveHello {
  return {
    protocol: "groundzero-live-v2",
    build: { application: "groundzero", ...build },
    instanceId: "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa",
    clientId: "cccccccc-cccc-4ccc-8ccc-cccccccccccc",
    mode: "edit",
    tools: liveNames.map((name) => ({
      name,
      description: "Native fixture tool",
      inputSchema: { type: "object", properties: {}, additionalProperties: false },
      annotations: { readOnlyHint: true },
    })),
    limits: {},
  };
}

test("a live editor is matched with the release at attach", async () => {
  const check = checkOf("/gz/mcp/dist/cli.js");
  const api = { request: async () => ({}), close: () => {}, releaseCheck: reader(check) };
  await expect(
    createLiveServer(api, hello({ version: "1.8", build_digest: DIGEST })),
  ).resolves.toBeDefined();
  await expect(
    createLiveServer(api, hello({ version: "1.8", build_digest: OTHER_DIGEST })),
  ).rejects.toMatchObject({
    code: "INCOMPATIBLE_WORKER",
    message: expect.stringContaining(OTHER_DIGEST),
  });
  await expect(
    createLiveServer(
      { request: async () => ({}), close: () => {} },
      hello({ version: "9.9", build_digest: OTHER_DIGEST }),
    ),
  ).resolves.toBeDefined();
});

function editor(build: { version: string; build_digest: string }) {
  const close = vi.fn();
  const connection: LiveConnectionLike = {
    ready: Promise.resolve(hello(build)),
    request: async () => ({}),
    close,
  };
  return { connection, close };
}

test("live discovery refuses an editor of another build and closes its connection", async () => {
  const check = checkOf("/gz/mcp/dist/cli.js");
  const wrong = editor({ version: "1.8", build_digest: OTHER_DIGEST });
  await expect(
    createDiscoverServer(() => wrong.connection, false, ["all"], reader(check)),
  ).rejects.toMatchObject({ code: "INCOMPATIBLE_WORKER" });
  expect(wrong.close).toHaveBeenCalledTimes(1);
  const right = editor({ version: "1.8", build_digest: DIGEST });
  await expect(
    createDiscoverServer(() => right.connection, false, ["all"], reader(check)),
  ).resolves.toBeDefined();
  expect(right.close).not.toHaveBeenCalled();
});

test("live.attach refuses a chosen editor of another build, naming both", async () => {
  const check = checkOf("/gz/mcp/dist/cli.js");
  const wrong = editor({ version: "1.7", build_digest: OTHER_DIGEST });
  const none: LiveConnectionLike = {
    ready: Promise.reject(
      new WorkerError("LIVE_UNAVAILABLE", "refused", { cause: "no_instance", instances: [] }),
    ),
    request: async () => ({}),
    close: () => {},
  };
  const server = await createDiscoverServer(
    (instanceId) => (instanceId === undefined ? none : wrong.connection),
    false,
    ["all"],
    reader(check),
  );
  const client = new Client({ name: "release-test", version: "1.0.0" });
  const [clientTransport, serverTransport] = InMemoryTransport.createLinkedPair();
  await server.connect(serverTransport);
  await client.connect(clientTransport);
  closers.push(async () => {
    await client.close();
    await server.close();
  });
  const attached = await client.callTool({
    name: "live.attach",
    arguments: { instance_id: "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa" },
  });
  expect(attached.isError).toBe(true);
  expect(attached.structuredContent).toMatchObject({
    error: {
      code: "INCOMPATIBLE_WORKER",
      message: expect.stringContaining(`build digest ${OTHER_DIGEST}`),
    },
  });
  expect(wrong.close).toHaveBeenCalledTimes(1);
});
