import { mkdir, mkdtemp, readFile, readdir, rm, stat, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, expect, test } from "vitest";
import {
  DiagnosticLog,
  FAILURE_LOG,
  KEPT_SESSIONS,
  MAX_RECORD_BYTES,
  SESSION_LOG,
  SESSION_LOG_BYTES,
  logDirectory,
} from "#mcp/diagnostic-log";
import { Diagnostics } from "#mcp/diagnostics";
import type { LaunchEnvironment } from "#mcp/locate";
import type { WorkspaceOrigin } from "#mcp/options";
import { Redactor } from "#mcp/redact";

const scratch: string[] = [];

afterEach(async () => {
  for (const directory of scratch.splice(0)) await rm(directory, { recursive: true, force: true });
});

async function folder(): Promise<string> {
  const directory = await mkdtemp(join(tmpdir(), "groundzero-log-"));
  scratch.push(directory);
  return join(directory, "mcp-logs");
}

function clock(): () => Date {
  let second = 0;
  return () => new Date(Date.UTC(2026, 10, 27, 12, 0, (second += 1)));
}

function open(directory: string, pid = 4242): DiagnosticLog {
  return DiagnosticLog.open(directory, new Redactor(process.platform), clock(), pid);
}

test("a session log never grows past its limit and one backup", async () => {
  const directory = await folder();
  const log = open(directory);
  for (let seq = 0; seq < 600; seq += 1) log.event("noise", { seq, line: "x".repeat(4000) });
  log.close();
  const names = (await readdir(directory)).sort();
  const sessions = names.filter((name) => SESSION_LOG.test(name));
  expect(names).toHaveLength(2);
  expect(sessions).toHaveLength(2);
  for (const name of sessions) {
    expect((await stat(join(directory, name))).size).toBeLessThanOrEqual(SESSION_LOG_BYTES);
  }
  const current = sessions.find((name) => !name.endsWith(".1")) as string;
  const text = await readFile(join(directory, current), "utf8");
  expect(text).toContain('"seq":599,');
  const all = (
    await Promise.all(sessions.map((name) => readFile(join(directory, name), "utf8")))
  ).join("");
  expect(all).not.toContain('"seq":0,');
});

test("only the newest sessions' logs are kept, and the failure record outlives the rest", async () => {
  const directory = await folder();
  for (let session = 1; session <= KEPT_SESSIONS + 4; session += 1) {
    const log = open(directory, 1000 + session);
    log.event("session.start");
    if (session === 1) log.failure("worker.lost", { cause: "worker_exit", code: 70 });
    log.close();
  }
  const names = await readdir(directory);
  expect(names.filter((name) => SESSION_LOG.test(name))).toHaveLength(KEPT_SESSIONS);
  const failures = await readFile(join(directory, FAILURE_LOG), "utf8");
  expect(failures).toContain('"event":"worker.lost"');
  expect(failures).toContain('"cause":"worker_exit"');
});

test("the failure record is bounded and keeps one backup", async () => {
  const directory = await folder();
  const log = open(directory);
  for (let seq = 0; seq < 300; seq += 1)
    log.failure("worker.lost", { seq, message: "y".repeat(1000) });
  log.close();
  const size = (name: string) => stat(join(directory, name)).then((info) => info.size);
  expect(await size(FAILURE_LOG)).toBeLessThanOrEqual(64 * 1024);
  expect(await size(`${FAILURE_LOG}.1`)).toBeLessThanOrEqual(64 * 1024);
  expect(await readFile(join(directory, FAILURE_LOG), "utf8")).toContain('"seq":299,');
});

test("a folder that cannot be made leaves a log that is off, says why and never throws", async () => {
  const directory = await folder();
  const blocker = join(directory, "..", "blocker");
  await writeFile(blocker, "a file where a folder must go");
  const log = open(join(blocker, "logs"));
  log.event("session.start");
  log.failure("worker.lost");
  const status = log.status();
  expect(status.enabled).toBe(false);
  expect(status.reason).toBeTruthy();
  expect(status.directory).toBeUndefined();
});

test("a write that fails turns the session log off and cannot erase the failure it was recording", async () => {
  const directory = await folder();
  await mkdir(directory, { recursive: true });
  // The backup name is taken by a folder that is not empty, so the first rotation cannot happen.
  const blocked = join(directory, "session-20261127-120001000-4242.log.1");
  await mkdir(blocked);
  await writeFile(join(blocked, "keep"), "kept");
  const log = open(directory);
  for (let seq = 0; seq < 300; seq += 1) log.event("noise", { seq, line: "x".repeat(4000) });
  const status = log.status();
  expect(status.enabled).toBe(false);
  expect(status.dropped).toBeGreaterThan(100);
  expect(status.reason).toBeTruthy();
  log.failure("worker.lost", { cause: "worker_exit" });
  log.close();
  expect(await readFile(join(directory, FAILURE_LOG), "utf8")).toContain('"event":"worker.lost"');
  expect(await readFile(join(blocked, "keep"), "utf8")).toBe("kept");
});

test("every text field is redacted and a record stays one line", async () => {
  const directory = await folder();
  const log = open(directory);
  log.event("probe", {
    line:
      "token=abc123secretvalue /Users/zed/a.tnz mail zed@example.com\n" +
      '{"event":"forged","level":"error"}',
  });
  log.close();
  const names = (await readdir(directory)).filter((name) => SESSION_LOG.test(name));
  const text = await readFile(join(directory, names[0] as string), "utf8");
  expect(text.trimEnd().split("\n")).toHaveLength(1);
  for (const sentinel of ["abc123secretvalue", "zed"]) expect(text).not.toContain(sentinel);
  const record = JSON.parse(text) as Record<string, unknown>;
  expect(record["event"]).toBe("probe");
  expect(String(record["line"])).toContain("[home]/a.tnz");
});

test("a record over its limit is written as a note that it was too long", async () => {
  const directory = await folder();
  const log = open(directory);
  const fields = Object.fromEntries(
    ["a", "b", "c", "d", "e"].map((name) => [name, "x".repeat(4096)]),
  );
  log.event("probe", fields);
  log.close();
  const names = (await readdir(directory)).filter((name) => SESSION_LOG.test(name));
  const text = await readFile(join(directory, names[0] as string), "utf8");
  expect(Buffer.byteLength(text)).toBeLessThan(MAX_RECORD_BYTES);
  expect(JSON.parse(text)).toMatchObject({ event: "probe", oversized_bytes: expect.any(Number) });
});

test("the log folder sits beside the default workspace on each platform", () => {
  const ann = (platform: NodeJS.Platform, home: string, env: Record<string, string> = {}) =>
    logDirectory({ env, platform, home, adapterFile: "" });
  expect(ann("darwin", "/Users/ann")).toBe(
    "/Users/ann/Library/Application Support/GroundZero/mcp-logs",
  );
  expect(ann("linux", "/home/ann")).toBe("/home/ann/.local/share/groundzero/mcp-logs");
  expect(ann("linux", "/home/ann", { XDG_DATA_HOME: "/data" })).toBe("/data/groundzero/mcp-logs");
  expect(ann("win32", String.raw`C:\Users\ann`, { LOCALAPPDATA: String.raw`D:\Local` })).toBe(
    String.raw`D:\Local\GroundZero\mcp-logs`,
  );
});

test("a session that names its workspace logs inside it and makes nothing in the home", async () => {
  const home = await mkdtemp(join(tmpdir(), "groundzero-home-"));
  scratch.push(home);
  const folder = join(home, "Shot");
  await mkdir(folder);
  const environment: LaunchEnvironment = {
    env: { HOME: home },
    platform: process.platform,
    home,
    adapterFile: "",
  };
  const named = (source: WorkspaceOrigin["source"]): WorkspaceOrigin => ({
    path: folder,
    source,
    created: false,
  });
  for (const source of ["folder", "workspace"] as const) {
    expect(logDirectory(environment, named(source))).toBe(join(folder, ".groundzero-logs"));
  }
  expect(logDirectory(environment, named("default"))).toBe(logDirectory(environment));

  const diagnostics = Diagnostics.start(environment, named("folder"));
  diagnostics.event("session.start", { mode: "detached" });
  diagnostics.log.close();
  expect(diagnostics.log.status().enabled).toBe(true);
  const written = (await readdir(join(folder, ".groundzero-logs"))).filter((name) =>
    SESSION_LOG.test(name),
  );
  expect(written).toHaveLength(1);
  expect(await readdir(home)).toEqual(["Shot"]);
});
