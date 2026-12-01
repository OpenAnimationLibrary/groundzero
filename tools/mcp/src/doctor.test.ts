import { mkdir, mkdtemp, realpath, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { afterEach, expect, test, vi } from "vitest";
import { newEvidence } from "#mcp/bundle";
import {
  RUNTIME_TIMEOUT_MS,
  StdioSession,
  collectRuntime,
  detailsNote,
  runDoctor,
  setupLines,
} from "#mcp/doctor";
import type { LaunchEnvironment } from "#mcp/locate";

const fixture = (await import(new URL("../fixtures/fake-native.mjs", import.meta.url).href)) as {
  fakeNativeExecutable: () => Promise<{ directory: string; executable: string }>;
};
const cli = fileURLToPath(new URL("../dist/cli.js", import.meta.url));
const posix = test.skipIf(process.platform === "win32");
const scratch: string[] = [];

afterEach(async () => {
  vi.useRealTimers();
  for (const directory of scratch.splice(0)) await rm(directory, { recursive: true, force: true });
});

async function home(): Promise<string> {
  const path = await realpath(await mkdtemp(join(tmpdir(), "groundzero-doctor-")));
  scratch.push(path);
  return path;
}

async function doctor(args: string[], environment: LaunchEnvironment) {
  const lines: string[] = [];
  const code = await runDoctor(args, (line) => lines.push(line), environment);
  return { code, text: lines.join("\n") };
}

test("the printed lines add the same server to Claude Code and Codex", () => {
  const lines = setupLines(
    "/usr/local/bin/node",
    ["/opt/gz mcp/dist/cli.js", "--folder", "/Users/ann/Ann's Shot"],
    "darwin",
  );
  expect(lines.claude).toBe(
    "claude mcp add --scope user groundzero -- /usr/local/bin/node " +
      "'/opt/gz mcp/dist/cli.js' --folder '/Users/ann/Ann'\\''s Shot'",
  );
  expect(lines.codex).toBe(
    "codex mcp add groundzero -- /usr/local/bin/node " +
      "'/opt/gz mcp/dist/cli.js' --folder '/Users/ann/Ann'\\''s Shot'",
  );
  expect(lines.codexToml).toBe(
    [
      "[mcp_servers.groundzero]",
      'command = "/usr/local/bin/node"',
      `args = ["/opt/gz mcp/dist/cli.js", "--folder", "/Users/ann/Ann's Shot"]`,
      "startup_timeout_sec = 30",
      "tool_timeout_sec = 120",
    ].join("\n"),
  );
  const windows = setupLines(
    "C:\\Program Files\\nodejs\\node.exe",
    ["C:\\GZ\\mcp\\dist\\cli.js", "--folder", 'D:\\Art "B"'],
    "win32",
  );
  expect(windows.claude).toBe(
    'claude mcp add --scope user groundzero -- "C:\\Program Files\\nodejs\\node.exe" ' +
      'C:\\GZ\\mcp\\dist\\cli.js --folder "D:\\Art \\"B\\""',
  );
  expect(windows.codexToml).toContain(
    'args = ["C:\\\\GZ\\\\mcp\\\\dist\\\\cli.js", "--folder", "D:\\\\Art \\"B\\""]',
  );
});

test("a missing application stops the check with the fix", async () => {
  const path = await home();
  const machine = { env: {}, platform: "linux" as const, home: path, adapterFile: cli };
  const { code, text } = await doctor([], machine);
  expect(code).toBe(1);
  expect(text).toContain("FAIL  Setup        GroundZero application not found");
  expect(text).toContain("Fix: install GroundZero in one of those places");
  expect(text).not.toContain("claude mcp add");
  expect(text).not.toContain("mcp-workspace");
});

test("a live attachment is not what doctor checks", async () => {
  const path = await home();
  const machine = { env: {}, platform: process.platform, home: path, adapterFile: cli };
  const args = ["--executable", process.execPath, "--live-session", join(path, "s.json")];
  const { code, text } = await doctor(args, machine);
  expect(code).toBe(1);
  expect(text).toContain("Fix: leave out --live-session");
});

posix("a server that lists tools gets its lines even when a later check fails", async () => {
  const path = await home();
  const { directory, executable } = await fixture.fakeNativeExecutable();
  scratch.push(directory);
  const folder = join(path, "Shot");
  await mkdir(folder);
  const machine = {
    env: { ...process.env, GROUNDZERO_EXECUTABLE: executable },
    platform: process.platform,
    home: path,
    adapterFile: cli,
  };
  const { code, text } = await doctor(["--folder", folder], machine);
  expect(code).toBe(1);
  expect(text).toContain(`ok    Application  ${executable} (named by GROUNDZERO_EXECUTABLE)`);
  expect(text).toContain(`ok    Workspace    ${folder} (named by --folder)`);
  expect(text).toMatch(/ok {4}Server {7}started; \d+ tools listed/u);
  expect(text).toContain("FAIL  Worker");
  expect(text).toMatch(/note {2}Release {6}no release\.json beside dist\/: a source checkout/u);
  const lines = setupLines(
    process.execPath,
    [cli, "--executable", executable, "--folder", folder],
    process.platform,
  );
  expect(text).toContain(`  ${lines.claude}\n`);
  expect(text).toContain(`  ${lines.codex}\n`);
  expect(text).toContain(lines.codexToml.replaceAll("\n", "\n  "));
  expect(text).toContain("1 check(s) failed. Fix them and run doctor again.");
});

posix("a damaged release record stops the check before the server starts", async () => {
  const path = await home();
  const { directory, executable } = await fixture.fakeNativeExecutable();
  scratch.push(directory);
  const mcp = join(path, "GroundZero Ünï", "mcp");
  await mkdir(join(mcp, "dist"), { recursive: true });
  await writeFile(join(mcp, "release.json"), '{"schema": 2}');
  const machine = {
    env: { ...process.env, GROUNDZERO_EXECUTABLE: executable },
    platform: process.platform,
    home: path,
    adapterFile: join(mcp, "dist", "cli.js"),
  };
  const { code, text } = await doctor([], machine);
  expect(code).toBe(1);
  expect(text).toContain("FAIL  Release");
  expect(text).toContain("[adapter]/release.json is not a valid GroundZero release record");
  expect(text).toContain(`[adapter] is ${mcp}`);
  expect(text).toContain("Fix: reinstall GroundZero from its archive");
  expect(text).not.toContain("claude mcp add");
});

// A server that reads its input and never answers: the bundle may not wait on it for the
// full request limit, and a server already known not to answer is not asked at all.
posix(
  "the bundle gives a silent server a short, stated time and then says it did not answer",
  async () => {
    vi.useFakeTimers();
    const silent = new StdioSession(
      process.execPath,
      ["-e", "process.stdin.resume()"],
      process.env as Record<string, string | undefined>,
    );
    const first = newEvidence([], true);
    const asked = collectRuntime(silent, first);
    await vi.advanceTimersByTimeAsync(RUNTIME_TIMEOUT_MS);
    await asked;
    expect(first.runtime).toBeUndefined();
    expect(first.runtimeProblem).toBe(
      `the server did not answer runtime.inspect within ${RUNTIME_TIMEOUT_MS / 1000} s`,
    );
    expect(silent.silent).toBe(true);
    const second = newEvidence([], true);
    await collectRuntime(silent, second);
    expect(second.runtimeProblem).toContain("did not answer an earlier request");
    const closed = silent.close();
    await vi.advanceTimersByTimeAsync(0);
    await closed;
  },
);

// A session starts with the starter view, which lists runtime.inspect: the server answers only
// that tool, so the bundle must not enable a toolset first.
const STARTER_SERVER = `
const readline = require("node:readline");
readline.createInterface({ input: process.stdin }).on("line", (line) => {
  const { id, params } = JSON.parse(line);
  const reply = (structuredContent, isError = false) =>
    console.log(JSON.stringify({ jsonrpc: "2.0", id, result: { structuredContent, isError } }));
  if (params.name === "runtime.inspect") {
    reply({ worker: { build: {} }, platform: {}, graphics: {} });
  } else {
    reply({ error: { code: "UNEXPECTED_CALL", message: params.name } }, true);
  }
});
`;

posix(
  "the bundle gets the worker's runtime report from a starter session without enabling a toolset",
  async () => {
    const session = new StdioSession(
      process.execPath,
      ["-e", STARTER_SERVER],
      process.env as Record<string, string | undefined>,
    );
    const evidence = newEvidence([], true);
    await collectRuntime(session, evidence);
    await session.close();
    expect(evidence.runtimeProblem).toBeUndefined();
    expect(evidence.runtime).toEqual({ worker: { build: {} }, platform: {}, graphics: {} });
  },
);

test("a refusal's details are printed on one capped line, and empty details add nothing", () => {
  expect(detailsNote(undefined)).toBe("");
  expect(detailsNote({})).toBe("");
  expect(detailsNote(["not", "an", "object"])).toBe("");
  const probe = { probe_result: "no_context", probe_endings: [] };
  expect(detailsNote(probe)).toBe(`\n        details: ${JSON.stringify(probe)}`);
  const long = detailsNote({ text: "x".repeat(5000) });
  expect(long.endsWith("…")).toBe(true);
  expect(long.length).toBeLessThan(1300);
});
