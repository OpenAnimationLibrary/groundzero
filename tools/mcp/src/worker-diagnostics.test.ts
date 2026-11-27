import { spawn } from "node:child_process";
import type { ChildProcess } from "node:child_process";
import { EventEmitter, once } from "node:events";
import { mkdtemp, readFile, readdir, rm, stat } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { PassThrough } from "node:stream";
import { afterEach, expect, test } from "vitest";
import { DiagnosticLog, FAILURE_LOG, SESSION_LOG, SESSION_LOG_BYTES } from "#mcp/diagnostic-log";
import { Diagnostics } from "#mcp/diagnostics";
import { Redactor } from "#mcp/redact";
import { RELAY_TOTAL_BYTES } from "#mcp/stderr-relay";
import { WorkerConnection } from "#mcp/worker";

const posix = test.skipIf(process.platform === "win32");
const scratch: string[] = [];

afterEach(async () => {
  for (const directory of scratch.splice(0)) await rm(directory, { recursive: true, force: true });
});

async function session() {
  const directory = await mkdtemp(join(tmpdir(), "groundzero-worker-log-"));
  scratch.push(directory);
  const redactor = new Redactor(process.platform);
  const written: string[] = [];
  const diagnostics = new Diagnostics(redactor, DiagnosticLog.open(directory, redactor), (text) =>
    written.push(text),
  );
  return { directory, diagnostics, written };
}

async function records(directory: string, file: string): Promise<Record<string, unknown>[]> {
  const text = await readFile(join(directory, file), "utf8");
  return text
    .trimEnd()
    .split("\n")
    .map((line) => JSON.parse(line) as Record<string, unknown>);
}

async function sessionFile(directory: string): Promise<string> {
  const names = await readdir(directory);
  return names.find((name) => SESSION_LOG.test(name) && !name.endsWith(".1")) as string;
}

class FakeChild extends EventEmitter {
  readonly stdin = new PassThrough();
  readonly stdout = new PassThrough();
  readonly stderr = new PassThrough();
  readonly pid = 4242;
  exitCode: number | null = null;
  signalCode: NodeJS.Signals | null = null;
  connected = false;
  kill = () => true;
  send = () => true;
}

posix("a worker lost to a timeout is a failure that the failure record keeps", async () => {
  const { directory, diagnostics } = await session();
  const child = spawn("/bin/sleep", ["30"], { stdio: ["pipe", "pipe", "pipe"] });
  const closed = once(child, "close");
  const connection = new WorkerConnection(child, 200, false, diagnostics);
  const write = { operation_id: "op-sentinel-0001" };
  await expect(connection.request("scene.create", write)).rejects.toMatchObject({
    code: "WORKER_UNAVAILABLE",
  });
  await closed;
  diagnostics.log.close();
  const [lost] = await records(directory, FAILURE_LOG);
  expect(lost).toMatchObject({
    level: "error",
    event: "worker.lost",
    cause: "request_timeout",
    pending_requests: 1,
    pending_writes: 1,
  });
  const logged = await readFile(join(directory, await sessionFile(directory)), "utf8");
  expect(logged).toContain('"event":"worker.exit"');
  expect(logged).toContain('"signal":"SIGTERM"');
  expect(logged).not.toContain("op-sentinel-0001");
});

test("a client that closes the connection is an event, not a failure", async () => {
  const { directory, diagnostics } = await session();
  const child = new FakeChild();
  const connection = new WorkerConnection(
    child as unknown as ChildProcess,
    1_000,
    false,
    diagnostics,
  );
  connection.close();
  child.exitCode = 0;
  child.emit("exit", 0, null);
  diagnostics.log.close();
  const [closed] = await records(directory, await sessionFile(directory));
  expect(closed).toMatchObject({
    level: "info",
    event: "worker.closed",
    cause: "client_disconnect",
  });
  expect(await readdir(directory)).not.toContain(FAILURE_LOG);
});

test("a child that floods standard error is passed on to a bound and logged to a bound", async () => {
  const { directory, diagnostics, written } = await session();
  const script =
    "for (let i = 0; i < 30000; i += 1) console.error('line ' + i + ' ' + 'z'.repeat(100));";
  const child = spawn(process.execPath, ["-e", script], { stdio: ["ignore", "ignore", "pipe"] });
  diagnostics.relay(child.stderr, "worker");
  await once(child, "close");
  diagnostics.log.close();
  expect(written.join("").length).toBeLessThanOrEqual(RELAY_TOTAL_BYTES + 200);
  expect(written.filter((line) => line.includes("the rest is dropped"))).toHaveLength(1);
  const logs = (await readdir(directory)).filter((name) => SESSION_LOG.test(name));
  expect(logs).toHaveLength(2);
  for (const name of logs) {
    expect((await stat(join(directory, name))).size).toBeLessThanOrEqual(SESSION_LOG_BYTES);
  }
  const dropped = (await Promise.all(logs.map((name) => records(directory, name)))).flat();
  expect(dropped.some((record) => record["event"] === "stderr.dropped")).toBe(true);
});

test("a call record names the request, tool, duration, state and error category", async () => {
  const { directory, diagnostics } = await session();
  diagnostics.call({ requestId: 7, tool: "scene.create", durationMs: 12, state: "ok" });
  diagnostics.call({
    requestId: "req-8",
    tool: "scene.save",
    durationMs: 3,
    state: "error",
    errorCategory: "REVISION_CONFLICT",
  });
  diagnostics.log.close();
  const calls = (await records(directory, await sessionFile(directory))).filter(
    (record) => record["event"] === "call",
  );
  expect(calls).toMatchObject([
    {
      level: "info",
      request_id: "7",
      tool: "scene.create",
      duration_ms: 12,
      state: "ok",
      error: null,
    },
    {
      request_id: "req-8",
      tool: "scene.save",
      duration_ms: 3,
      state: "error",
      error: "REVISION_CONFLICT",
    },
  ]);
  expect(Object.keys(calls[0] as object).sort()).toEqual(
    ["duration_ms", "error", "event", "level", "request_id", "state", "t", "tool"].sort(),
  );
});

test("a request id is clipped and redacted, and a flood of calls stays within the log bound", async () => {
  const { directory, diagnostics } = await session();
  for (let id = 0; id < 8000; id += 1) {
    diagnostics.call({ requestId: id, tool: "scene.create", durationMs: id, state: "ok" });
  }
  diagnostics.call({
    requestId: `token=abc123secretvalue${"x".repeat(500)}`,
    tool: "scene.create",
    durationMs: 1,
    state: "ok",
  });
  diagnostics.log.close();
  const names = (await readdir(directory)).filter((name) => SESSION_LOG.test(name));
  expect(names).toHaveLength(2);
  for (const name of names) {
    expect((await stat(join(directory, name))).size).toBeLessThanOrEqual(SESSION_LOG_BYTES);
  }
  const newest = await readFile(join(directory, await sessionFile(directory)), "utf8");
  expect(newest).toContain('"request_id":"7999"');
  expect(newest).toContain('"request_id":"token=[secret]"');
  expect(newest).not.toContain("abc123secretvalue");
});
