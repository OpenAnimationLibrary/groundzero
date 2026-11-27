import { Client } from "@modelcontextprotocol/client";
import { StdioClientTransport } from "@modelcontextprotocol/client/stdio";
import { execFileSync, spawnSync } from "node:child_process";
import { mkdir, rm } from "node:fs/promises";
import { dirname, join } from "node:path";
import { setTimeout as pause } from "node:timers/promises";
import { fileURLToPath } from "node:url";
import { afterEach, expect, test } from "vitest";
import { setupLines } from "#mcp/doctor";

interface PrintedClient {
  command: string;
  args: string[];
  text: string;
  addCommand: string;
  addWords?: { command: string; args: string[] };
  startupTimeoutSec?: number;
  toolTimeoutSec?: number;
}

interface Fixtures {
  fake: { fakeNativeExecutable: () => Promise<{ directory: string; executable: string }> };
  clients: {
    exampleCommand: string;
    exampleArguments: string[];
    printedClients: (
      lines: ReturnType<typeof setupLines>,
    ) => Record<"claude" | "codex", PrintedClient>;
    substituteArguments: (args: string[], paths: Record<string, string>) => string[];
  };
}

const fixtures = {
  fake: await import(new URL("../fixtures/fake-native.mjs", import.meta.url).href),
  clients: await import(new URL("../fixtures/client-configs.mjs", import.meta.url).href),
} as Fixtures;
// What `doctor` and the Live Automation panel print, read back into the command each client runs.
const printed = fixtures.clients.printedClients(
  setupLines(fixtures.clients.exampleCommand, fixtures.clients.exampleArguments, "linux"),
);
const cli = fileURLToPath(new URL("../dist/cli.js", import.meta.url));
const posix = test.skipIf(process.platform === "win32");
const scratch: string[] = [];

afterEach(async () => {
  for (const directory of scratch.splice(0)) await rm(directory, { recursive: true, force: true });
});

interface Grants {
  paths: Record<string, string>;
  directory: string;
}

async function grants(): Promise<Grants> {
  const { directory, executable } = await fixtures.fake.fakeNativeExecutable();
  scratch.push(directory);
  const workspace = join(directory, "animation");
  const inputRoot = join(directory, "reference");
  await mkdir(workspace);
  await mkdir(inputRoot);
  return { directory, paths: { cli, executable, workspace, inputRoot } };
}

function processesMentioning(directory: string): string[] {
  const listing = execFileSync("/bin/ps", ["-A", "-o", "command="], { encoding: "utf8" });
  return listing.split("\n").filter((line) => line.includes(directory));
}

async function stopped(directory: string): Promise<boolean> {
  const deadline = performance.now() + 5_000;
  while (performance.now() < deadline) {
    if (processesMentioning(directory).length === 0) return true;
    await pause(50);
  }
  return false;
}

function textOf(result: Awaited<ReturnType<Client["callTool"]>>): string {
  const [first] = result.content as { type: string; text?: string }[];
  return first?.text ?? "";
}

async function useConfiguration(client: PrintedClient, granted: Grants): Promise<string[]> {
  const args = fixtures.clients.substituteArguments(client.args, granted.paths);
  const transport = new StdioClientTransport({
    command: client.command,
    args,
    env: { PATH: `${dirname(process.execPath)}:${process.env["PATH"] ?? ""}` },
    stderr: "pipe",
  });
  const stderr: string[] = [];
  transport.stderr?.on("data", (chunk: Buffer) => stderr.push(String(chunk)));
  const session = new Client({ name: "client-lines-check", version: "0" });
  await session.connect(transport);
  const names = (await session.listTools()).tools.map((tool) => tool.name);
  expect(textOf(await session.callTool({ name: "probe.echo", arguments: { value: 7 } }))).toBe(
    '{"value":7}',
  );
  expect(textOf(await session.callTool({ name: "toolsets.list", arguments: {} }))).toContain(
    '"audio"',
  );
  await session.close();
  expect(stderr.join("")).toBe("");
  return names;
}

posix.each(["claude", "codex"] as const)(
  "the %s line that doctor prints starts a working server",
  async (name) => {
    const granted = await grants();
    const names = await useConfiguration(printed[name], granted);
    expect(names).toContain("probe.echo");
    expect(names).toContain("probe.sound");
    expect(names).toContain("probe.joint");
    expect(names).toContain("toolsets.list");
    expect(await stopped(granted.directory)).toBe(true);
  },
);

test("the Claude Code line, the Codex line and the Codex block launch the same server", () => {
  expect(printed.claude.command).toBe(fixtures.clients.exampleCommand);
  expect(printed.claude.args).toEqual(fixtures.clients.exampleArguments);
  expect(printed.codex.addWords).toEqual({
    command: printed.claude.command,
    args: printed.claude.args,
  });
  expect(printed.codex.command).toBe(printed.claude.command);
  expect(printed.codex.args).toEqual(printed.claude.args);
  expect(printed.codex.startupTimeoutSec).toBe(30);
  expect(printed.codex.toolTimeoutSec).toBe(120);
});

// Each launch is refused before anything is created; HOME is a file, so a default workspace
// could not be made even if a launch reached it.
const failureEnvironment = { PATH: process.env["PATH"] ?? "", HOME: "/dev/null" };
const refusedLaunches: [string[], Record<string, string>, string][] = [
  [
    ["--folder /work/animation"],
    {},
    '"--folder /work/animation" is one argument, but --folder and its value must be ' +
      "separate array elements",
  ],
  [
    [],
    { GROUNDZERO_EXECUTABLE: "/nonexistent/GroundZero.app" },
    "GROUNDZERO_EXECUTABLE names no usable application",
  ],
  [
    ["--executable", "/bin/sh", "--folder", "relative"],
    {},
    "Invalid --folder directory: Directory must be absolute",
  ],
  [
    ["--executable", "/bin/sh", "--folder", "/"],
    {},
    "is a drive root, your home folder or a folder that contains it",
  ],
  [["--executable", "/bin/sh"], {}, "Cannot use the default workspace"],
];

posix.each(refusedLaunches)(
  "a launch with %j %j is refused with its message on standard error",
  (args, env, message) => {
    const run = spawnSync(process.execPath, [cli, ...args], {
      encoding: "utf8",
      input: "",
      env: { ...failureEnvironment, ...env },
    });
    expect(run.status).toBe(1);
    expect(run.stderr).toContain(message);
  },
);
