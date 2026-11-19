import { Client } from "@modelcontextprotocol/client";
import { StdioClientTransport } from "@modelcontextprotocol/client/stdio";
import { execFileSync, spawnSync } from "node:child_process";
import { mkdir, readFile, rm } from "node:fs/promises";
import { dirname, join } from "node:path";
import { setTimeout as pause } from "node:timers/promises";
import { fileURLToPath } from "node:url";
import { afterEach, expect, test } from "vitest";
import { locateApplication } from "#mcp/locate";
import { STARTER_TOOLS } from "#mcp/toolsets";

interface DocumentedClient {
  command: string;
  args: string[];
  text: string;
  addCommand: string;
  startupTimeoutSec?: number;
  toolTimeoutSec?: number;
}

interface Fixtures {
  fake: { fakeNativeExecutable: () => Promise<{ directory: string; executable: string }> };
  readme: {
    documentedClients: (readme: string) => Record<"claude" | "codex", DocumentedClient>;
    substituteArguments: (args: string[], paths: Record<string, string>) => string[];
  };
}

const fixtures = {
  fake: await import(new URL("../fixtures/fake-native.mjs", import.meta.url).href),
  readme: await import(new URL("../fixtures/readme-configs.mjs", import.meta.url).href),
} as Fixtures;
const readmeText = await readFile(new URL("../README.md", import.meta.url), "utf8");
const documented = fixtures.readme.documentedClients(readmeText);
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

async function useConfiguration(client: DocumentedClient, granted: Grants): Promise<string[]> {
  const args = fixtures.readme.substituteArguments(client.args, granted.paths);
  const transport = new StdioClientTransport({
    command: client.command,
    args,
    env: { PATH: `${dirname(process.execPath)}:${process.env["PATH"] ?? ""}` },
    stderr: "pipe",
  });
  const stderr: string[] = [];
  transport.stderr?.on("data", (chunk: Buffer) => stderr.push(String(chunk)));
  const session = new Client({ name: "readme-check", version: "0" });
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
  "the %s configuration in the README starts a working server",
  async (name) => {
    const granted = await grants();
    const names = await useConfiguration(documented[name], granted);
    expect(names).toContain("probe.echo");
    expect(names).toContain("probe.sound");
    expect(names).toContain("probe.joint");
    expect(names).toContain("toolsets.list");
    expect(await stopped(granted.directory)).toBe(true);
  },
);

test("the two README configurations launch the same server", () => {
  expect(documented.codex.command).toBe(documented.claude.command);
  expect(documented.codex.args).toEqual(documented.claude.args);
  expect(documented.codex.startupTimeoutSec).toBe(30);
  expect(documented.codex.toolTimeoutSec).toBe(120);
});

test.each(["claude", "codex"] as const)("the %s add command matches its configuration", (name) => {
  const client = documented[name];
  const tokens = client.addCommand.replaceAll("\\\n", " ").trim().split(/\s+/u);
  const scope = name === "claude" ? ["--scope", "user"] : [];
  const prefix = [name, "mcp", "add", ...scope, "groundzero", "--"];
  expect(tokens.slice(0, prefix.length)).toEqual(prefix);
  expect(tokens.slice(prefix.length)).toEqual([client.command, ...client.args]);
});

// Each launch is refused before anything is created; HOME is a file, so a default workspace
// could not be made even if a launch reached it.
const failureEnvironment = { PATH: process.env["PATH"] ?? "", HOME: "/dev/null" };
const documentedFailures: [string[], Record<string, string>, string][] = [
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

posix.each(documentedFailures)(
  "the README message for %j %j is what the server prints",
  (args, env, message) => {
    const run = spawnSync(process.execPath, [cli, ...args], {
      encoding: "utf8",
      input: "",
      env: { ...failureEnvironment, ...env },
    });
    expect(run.status).toBe(1);
    expect(run.stderr).toContain(message);
    expect(readmeText).toContain(message);
  },
);

test("the README names the message for an application that is not found", async () => {
  const machine = { env: {}, platform: "linux" as const, home: "/home/ann", adapterFile: cli };
  const error = await locateApplication(undefined, machine).catch((caught: unknown) => caught);
  const first = (error as Error).message.split("\n")[0] ?? "";
  expect(first).toBe("GroundZero application not found. Looked in:");
  expect(readmeText).toContain(first);
});

test("the README names error codes the adapter still reports", async () => {
  const sources = await Promise.all(
    ["worker.ts", "server.ts"].map((name) =>
      readFile(new URL(`./${name}`, import.meta.url), "utf8"),
    ),
  );
  for (const code of ["WORKER_UNAVAILABLE", "INCOMPATIBLE_WORKER"]) {
    expect(readmeText).toContain(code);
    expect(sources.join("")).toContain(code);
  }
});

test("the README lists exactly the starter tools", () => {
  const block = /<!-- starter-tools -->\n([\s\S]*?)\n\n/u.exec(readmeText)?.[1] ?? "";
  const listed = [...block.matchAll(/`([^`]+)`/gu)].map((match) => match[1]);
  expect(listed).toEqual([...STARTER_TOOLS]);
});
