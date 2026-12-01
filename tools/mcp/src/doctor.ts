import { spawn } from "node:child_process";
import type { ChildProcessWithoutNullStreams } from "node:child_process";
import { createHash, randomUUID } from "node:crypto";
import { once } from "node:events";
import { readFile, readdir } from "node:fs/promises";
import { join } from "node:path";
import { createInterface } from "node:readline";
import { newEvidence, splitBundleArguments, writeBundle } from "#mcp/bundle";
import type { BundleRequest, Evidence } from "#mcp/bundle";
import { KEPT_SESSIONS, SESSION_LOG_BYTES, logDirectory } from "#mcp/diagnostic-log";
import { isObject } from "#mcp/errors";
import { EXECUTABLE_VARIABLE, processEnvironment } from "#mcp/locate";
import type { ApplicationSource, LaunchEnvironment } from "#mcp/locate";
import { resolveLaunch } from "#mcp/options";
import type { DetachedOptions, ResolvedLaunch, WorkspaceOrigin } from "#mcp/options";
import { RELEASE_FILE, releasePlaces, releaseReader, requireRelease } from "#mcp/release";
import type { ReleaseCheck } from "#mcp/release";

/** The name both clients register the server under. */
export const SERVER_NAME = "groundzero";
const MINIMUM_NODE = [22, 12] as const;
const REQUEST_TIMEOUT_MS = 60_000;
/** How long the bundle waits for the server to say what it can run, once the checks are over. */
export const RUNTIME_TIMEOUT_MS = 20_000;
const CLOSE_TIMEOUT_MS = 10_000;
const FRAME_SIZE = 16;
const MAX_STDERR_CHARS = 4_000;

type Print = (line: string) => void;
type Json = Record<string, unknown>;

/** The exact text that adds this server to each client. */
export interface SetupLines {
  claude: string;
  codex: string;
  codexToml: string;
}

const PLAIN_POSIX = /^[A-Za-z0-9_/.,:=@%+-]+$/u;
const PLAIN_WINDOWS = /^[A-Za-z0-9_\\/.,:=@%+-]+$/u;

function shellWord(word: string, platform: NodeJS.Platform): string {
  if (platform === "win32") {
    return PLAIN_WINDOWS.test(word) ? word : `"${word.replaceAll('"', '\\"')}"`;
  }
  return PLAIN_POSIX.test(word) ? word : `'${word.replaceAll("'", "'\\''")}'`;
}

function tomlString(value: string): string {
  return JSON.stringify(value).replaceAll("\u007f", "\\u007F");
}

/** Build the line for Claude Code, the line for Codex and the equivalent Codex block.
 *
 * Args:
 *   command: The absolute path of the Node.js that runs the adapter.
 *   args: The adapter's `cli.js` and its launch arguments.
 *   platform: Decides how the command lines quote words.
 * Returns:
 *   `claude mcp add --scope user …`, `codex mcp add …` and a `[mcp_servers.groundzero]` table.
 */
export function setupLines(command: string, args: string[], platform: NodeJS.Platform): SetupLines {
  const words = [command, ...args].map((word) => shellWord(word, platform)).join(" ");
  const toml = [
    `[mcp_servers.${SERVER_NAME}]`,
    `command = ${tomlString(command)}`,
    `args = [${args.map(tomlString).join(", ")}]`,
    "startup_timeout_sec = 30",
    "tool_timeout_sec = 120",
  ];
  return {
    claude: `claude mcp add --scope user ${SERVER_NAME} -- ${words}`,
    codex: `codex mcp add ${SERVER_NAME} -- ${words}`,
    codexToml: toml.join("\n"),
  };
}

class Report {
  failures = 0;
  constructor(private readonly print: Print) {}
  ok(step: string, detail: string): void {
    this.print(`  ok    ${step.padEnd(12)} ${detail}`);
  }
  note(step: string, detail: string): void {
    this.print(`  note  ${step.padEnd(12)} ${detail}`);
  }
  fail(step: string, detail: string): void {
    this.failures += 1;
    this.print(`  FAIL  ${step.padEnd(12)} ${detail}`);
  }
}

function message(error: unknown): string {
  return error instanceof Error ? error.message : String(error);
}

/** At most this many characters of a refusal's details are printed. */
const DETAILS_LIMIT = 1200;

/** A refusal's details as one line, so a failed check says what the worker saw (a render
 * that could not start names the graphics probe's result and how its helper ended), not
 * only that it failed. */
export function detailsNote(details: unknown): string {
  if (!isObject(details) || Object.keys(details).length === 0) return "";
  const text = JSON.stringify(details);
  const shown = text.length > DETAILS_LIMIT ? `${text.slice(0, DETAILS_LIMIT)}…` : text;
  return `\n        details: ${shown}`;
}

/** A minimal MCP client over the server's stdio, so the check runs exactly what a client runs. */
export class StdioSession {
  private readonly child: ChildProcessWithoutNullStreams;
  private readonly pending = new Map<number, (reply: Json) => void>();
  private next = 0;
  private stderr = "";
  private exited: string | undefined;
  private unanswered = false;

  constructor(command: string, args: string[], env: Record<string, string | undefined>) {
    this.child = spawn(command, args, { env, stdio: ["pipe", "pipe", "pipe"], windowsHide: true });
    this.child.stderr.setEncoding("utf8").on("data", (chunk: string) => {
      this.stderr = (this.stderr + chunk).slice(-MAX_STDERR_CHARS);
    });
    createInterface({ input: this.child.stdout }).on("line", (line) => this.receive(line));
    this.child.on("close", (code, signal) => {
      this.exited = `the server exited (code ${String(code)}, signal ${String(signal)})`;
      for (const answer of this.pending.values()) answer({ error: { message: this.exited } });
      this.pending.clear();
    });
  }

  /** What the server wrote to standard error, for a failure report. */
  diagnostics(): string {
    return this.stderr.trim();
  }

  /** Whether a request has gone unanswered, so that asking the server more would only wait. */
  get silent(): boolean {
    return this.unanswered;
  }

  private receive(line: string): void {
    let reply: unknown;
    try {
      reply = JSON.parse(line);
    } catch {
      this.stderr += `\nUnexpected output on the protocol stream: ${line.slice(0, 200)}`;
      return;
    }
    if (!isObject(reply) || typeof reply["id"] !== "number") return;
    this.pending.get(reply["id"])?.(reply);
    this.pending.delete(reply["id"]);
  }

  async request(
    method: string,
    params: Json = {},
    timeoutMs: number = REQUEST_TIMEOUT_MS,
    what: string = method,
  ): Promise<Json> {
    if (this.exited) throw new Error(this.exited);
    const id = (this.next += 1);
    const reply = await new Promise<Json>((resolve) => {
      const timer = setTimeout(() => {
        this.unanswered = true;
        resolve({
          error: { message: `the server did not answer ${what} within ${timeoutMs / 1000} s` },
        });
      }, timeoutMs);
      this.pending.set(id, (value) => {
        clearTimeout(timer);
        resolve(value);
      });
      this.child.stdin.write(`${JSON.stringify({ jsonrpc: "2.0", id, method, params })}\n`);
    });
    const error = reply["error"];
    if (isObject(error)) throw new Error(String(error["message"]));
    const result = reply["result"];
    if (!isObject(result)) throw new Error(`${method} returned no result`);
    return result;
  }

  notify(method: string): void {
    this.child.stdin.write(`${JSON.stringify({ jsonrpc: "2.0", method })}\n`);
  }

  /** Call a tool and return its structured result; a tool error becomes an exception. */
  async tool(name: string, args: Json = {}, timeoutMs: number = REQUEST_TIMEOUT_MS): Promise<Json> {
    const result = await this.request("tools/call", { name, arguments: args }, timeoutMs, name);
    const data = result["structuredContent"];
    if (!isObject(data)) throw new Error(`${name} returned no structured result`);
    if (result["isError"] === true) {
      const error = isObject(data["error"]) ? data["error"] : {};
      throw new Error(
        `${name}: ${String(error["code"])}: ${String(error["message"])}` +
          detailsNote(error["details"]),
      );
    }
    return data;
  }

  /** End the session as a client does, by closing standard input. */
  async close(): Promise<void> {
    if (this.exited) return;
    const closed = once(this.child, "close");
    this.child.stdin.end();
    const timer = setTimeout(() => this.child.kill("SIGKILL"), CLOSE_TIMEOUT_MS);
    await closed;
    clearTimeout(timer);
  }
}

async function listTools(session: StdioSession): Promise<{ count: number; bytes: number }> {
  let count = 0;
  let bytes = 0;
  let cursor: unknown;
  do {
    const page = await session.request("tools/list", cursor === undefined ? {} : { cursor });
    const tools = page["tools"];
    if (!Array.isArray(tools)) throw new Error("tools/list returned no tools");
    count += tools.length;
    bytes += JSON.stringify(tools).length;
    cursor = page["nextCursor"];
  } while (typeof cursor === "string");
  return { count, bytes };
}

async function finishedJob(session: StdioSession, started: Json): Promise<Json> {
  let job = started;
  const deadline = Date.now() + REQUEST_TIMEOUT_MS;
  while (job["terminal"] !== true) {
    if (Date.now() > deadline) throw new Error("the test render did not finish within 60 s");
    await new Promise((resolve) => setTimeout(resolve, 100));
    job = await session.tool("job.status", { job_id: started["job_id"] });
  }
  if (job["status"] !== "completed") {
    throw new Error(`the test render ${String(job["status"])}: ${JSON.stringify(job["failure"])}`);
  }
  return job;
}

/** Find the rendered frame in the workspace and check it is the artifact the job reported. */
async function renderedFrame(workspace: string, job: Json, artifact: Json): Promise<string> {
  const outputs = isObject(job["outputs"]) ? job["outputs"] : {};
  const frames = join(workspace, String(outputs["directory"]), "frames");
  for (const name of await readdir(frames)) {
    const file = join(frames, name);
    const digest = createHash("sha256")
      .update(await readFile(file))
      .digest("hex");
    if (digest === artifact["sha256"]) return file;
  }
  throw new Error(`no file in ${frames} matches the rendered artifact`);
}

/** Create a small scene, render one frame, find it in the workspace, then discard the scene. */
async function renderCheck(session: StdioSession, workspace: string, report: Report) {
  const id = randomUUID();
  const scene = await session.tool("scene.create", {
    name: "GroundZero doctor",
    operation_id: `doctor-create-${id}`,
    width_px: FRAME_SIZE,
    height_px: FRAME_SIZE,
  });
  const started = await session.tool("render.preview", {
    document_id: scene["document_id"],
    expected_revision: scene["revision"],
    operation_id: `doctor-render-${id}`,
    frame: 0,
    width: FRAME_SIZE,
    height: FRAME_SIZE,
  });
  const job = await finishedJob(session, started);
  const worker = isObject(job["worker"]) ? job["worker"] : {};
  const build = isObject(worker["build"]) ? worker["build"] : {};
  report.ok(
    "Build",
    `GroundZero ${String(build["version"])}, build digest ${String(build["build_digest"])}`,
  );
  const result = await session.tool("job.result", { job_id: job["job_id"] });
  const artifacts = Array.isArray(result["artifacts"]) ? (result["artifacts"] as unknown[]) : [];
  const artifact = artifacts.find(isObject);
  if (!artifact) throw new Error("the test render published no frame");
  report.ok("Render", `test frame written to ${await renderedFrame(workspace, job, artifact)}`);
  await session.tool("scene.discard", {
    document_id: scene["document_id"],
    expected_revision: scene["revision"],
    operation_id: `doctor-discard-${id}`,
  });
}

/** What a packaged adapter's release record says, and that the running worker is that release. */
function describeRelease(release: ReleaseCheck | undefined, report: Report): void {
  if (release === undefined) {
    report.note(
      "Release",
      `no ${RELEASE_FILE} beside dist/: a source checkout, so only the native protocol is checked`,
    );
    return;
  }
  const { version, buildDigest, adapterVersion } = release.release;
  report.ok(
    "Release",
    `GroundZero ${version}, build digest ${buildDigest}, adapter ${adapterVersion} ` +
      `(${release.releaseFile})`,
  );
}

function matchRelease(release: ReleaseCheck | undefined, capabilities: Json, report: Report) {
  if (release === undefined) return;
  const worker = isObject(capabilities["worker"]) ? capabilities["worker"] : {};
  const build = isObject(worker["build"]) ? worker["build"] : {};
  requireRelease(
    release,
    { version: String(build["version"]), build_digest: String(build["build_digest"]) },
    Number(capabilities["protocol_version"]),
  );
  report.ok("Match", "the application's build is the release this adapter was shipped with");
}

/** Ask the server what it can run, for the bundle; why it could not say is kept instead.
 *
 * runtime.inspect is in the starter view every session starts with, so no toolset is enabled
 * first. A server that has not answered a request already is not asked again, and one that is
 * asked waits RUNTIME_TIMEOUT_MS at most, so a hung server cannot hold the bundle for
 * minutes. */
export async function collectRuntime(session: StdioSession, evidence: Evidence): Promise<void> {
  if (session.silent) {
    evidence.runtimeProblem =
      "the server did not answer an earlier request, so runtime.inspect was not asked";
    return;
  }
  try {
    evidence.runtime = await session.tool(
      "runtime.inspect",
      { probes: ["graphics", "media", "lipsync"] },
      RUNTIME_TIMEOUT_MS,
    );
  } catch (error) {
    evidence.runtimeProblem = message(error);
  }
}

/** What the labels of a release refusal stand for. The refusal names places by label because it
 * is also what an MCP client reads; the person at this terminal is told the paths here. */
function placesNote(places: [string, string][]): string {
  return places.map(([label, location]) => `\n        ${label} is ${location}`).join("");
}

const STEP_FIXES: Record<string, string> = {
  Release:
    "\n        Fix: reinstall GroundZero from its archive, or point --executable at the " +
    "application this adapter came with.",
  Server:
    "\n        Fix: INCOMPATIBLE_WORKER means the application and this adapter come from " +
    "different releases; reinstall GroundZero from its archive, or point --executable at the " +
    "application this adapter came with. Otherwise the server's message above names it.",
  Worker: "\n        Fix: the worker started but did not answer; reinstall GroundZero.",
  Render:
    "\n        Fix: the server works but could not render; the message above says why. " +
    "Rendering needs a graphics session: a logged-in desktop, or Xvfb on Linux.",
};

function serverSaid(stderr: string): string {
  return stderr ? `\n        server said: ${stderr.replaceAll("\n", "\n        ")}` : "";
}

/** Start the server exactly as a client would, list its tools and render one frame. */
async function serverCheck(
  command: [string, string[]],
  env: Record<string, string | undefined>,
  options: DetachedOptions,
  report: Report,
  evidence: Evidence,
): Promise<boolean> {
  const session = new StdioSession(command[0], command[1], env);
  let step = "Server";
  try {
    await session.request("initialize", {
      protocolVersion: "2025-06-18",
      capabilities: {},
      clientInfo: { name: "groundzero-doctor", version: "1" },
    });
    session.notify("notifications/initialized");
    const tools = await listTools(session);
    const kib = Math.round(tools.bytes / 1024);
    report.ok(
      "Server",
      `started; ${tools.count} tools listed (${kib} KiB) from toolsets ` +
        options.toolsets.join(","),
    );
    step = "Worker";
    const capabilities = await session.tool("automation.capabilities", { limit: 1 });
    report.ok(
      "Worker",
      `native protocol ${String(capabilities["protocol_version"])}, ` +
        `${String(capabilities["tool_count"])} tools in all toolsets`,
    );
    if (isObject(capabilities["worker"])) evidence.worker = capabilities["worker"];
    step = "Release";
    matchRelease(evidence.release, capabilities, report);
    step = "Render";
    await renderCheck(session, options.workspace, report);
  } catch (error) {
    const release = evidence.release;
    const places =
      release !== undefined && (step === "Server" || step === "Release")
        ? placesNote(releasePlaces(release.adapterFile, release.executable))
        : "";
    report.fail(
      step,
      message(error) + places + serverSaid(session.diagnostics()) + STEP_FIXES[step],
    );
  } finally {
    if (evidence.bundling && step !== "Server") await collectRuntime(session, evidence);
    evidence.serverStderr = session.diagnostics();
    await session.close();
  }
  return step !== "Server";
}

function nodeProblem(version: string): string | undefined {
  const [major = 0, minor = 0] = version.split(".").map(Number);
  if (major > MINIMUM_NODE[0] || (major === MINIMUM_NODE[0] && minor >= MINIMUM_NODE[1])) {
    return undefined;
  }
  return `Node.js ${version} is too old. Fix: install Node.js 22 (22.12 or later).`;
}

const SOURCES: Record<ApplicationSource, string> = {
  flag: "named by --executable",
  environment: `named by ${EXECUTABLE_VARIABLE}`,
  bundled: "the application that carries this adapter",
  installed: "installed location",
};

function describeWorkspace(origin: WorkspaceOrigin): string {
  if (origin.source !== "default") return `${origin.path} (named by --${origin.source})`;
  return `${origin.path} (default${origin.created ? ", created now" : ""})`;
}

function reportGrants(options: DetachedOptions, origin: WorkspaceOrigin, report: Report): void {
  report.ok("Workspace", describeWorkspace(origin));
  report.note(
    "Files",
    "the session reads and writes only the workspace" +
      (options.inputRoots.length > 0 ? ` and reads ${options.inputRoots.join(", ")}` : "") +
      (origin.source === "default" ? "; add --folder ABSOLUTE_DIR to work in your own folder" : ""),
  );
  if (options.mediaToolsDirectory === undefined) {
    report.note("Movies", "MP4 output is off: add --media-tools DIR (ffmpeg and ffprobe) for it");
  }
}

/** The arguments the client starts the adapter with: the person's own, plus the application
 * when only the environment variable named it, since a client may not pass it on. */
function clientArguments(args: string[], launch: ResolvedLaunch, environment: LaunchEnvironment) {
  const variable = environment.env[EXECUTABLE_VARIABLE];
  const named = launch.application.source === "environment" && variable !== undefined;
  return [environment.adapterFile, ...(named ? ["--executable", variable] : []), ...args];
}

function checkNode(report: Report): void {
  const node = process.versions.node;
  const problem = nodeProblem(node);
  if (problem) report.fail("Node.js", problem);
  else report.ok("Node.js", `${node} at ${process.execPath}`);
}

function summary(report: Report, print: Print): number {
  print("");
  print(
    report.failures === 0
      ? "Everything works. Add the server with one of the lines above, then start prompting."
      : `${report.failures} check(s) failed. Fix them and run doctor again.`,
  );
  return report.failures === 0 ? 0 : 1;
}

function printLines(lines: SetupLines, print: Print): void {
  print("");
  print("Add the server to Claude Code, for all your projects:");
  print(`  ${lines.claude}`);
  print("");
  print("Add the server to Codex with this line:");
  print(`  ${lines.codex}`);
  print("or put this block in ~/.codex/config.toml instead (it also sets Codex's time limits):");
  for (const line of lines.codexToml.split("\n")) print(`  ${line}`);
}

/** Say where the adapter keeps its logs and how a person collects them. */
function describeLogs(
  environment: LaunchEnvironment,
  report: Report,
  workspace: WorkspaceOrigin,
): void {
  let directory: string;
  try {
    directory = logDirectory(environment, workspace);
  } catch (error) {
    report.note("Logs", `the adapter keeps no log: ${message(error)}`);
    return;
  }
  const kib = (SESSION_LOG_BYTES * 2) / 1024;
  report.note(
    "Logs",
    `${directory} keeps the last ${KEPT_SESSIONS} sessions, at most ${kib} KiB each, and ` +
      "nothing leaves this computer. To collect them for a bug report run doctor again " +
      "with --bundle NEW_FOLDER",
  );
}

async function checkSetup(
  args: string[],
  print: Print,
  environment: LaunchEnvironment,
  evidence: Evidence,
): Promise<number> {
  const report = new Report(print);
  print("GroundZero MCP doctor");
  checkNode(report);
  let launch: ResolvedLaunch;
  try {
    launch = await resolveLaunch(args, environment);
  } catch (error) {
    report.fail("Setup", message(error));
    return 1;
  }
  evidence.launch = launch;
  const { options, workspace, application } = launch;
  if (workspace === undefined || "liveSession" in options) {
    report.fail("Setup", "doctor checks detached sessions. Fix: leave out --live-session.");
    return 1;
  }
  report.ok("Application", `${application.executable} (${SOURCES[application.source]})`);
  reportGrants(options, workspace, report);
  describeLogs(environment, report, workspace);
  const clientArgs = clientArguments(args, launch, environment);
  const env = { ...environment.env };
  delete env[EXECUTABLE_VARIABLE];
  let release: ReleaseCheck | undefined;
  try {
    release = await releaseReader(environment.adapterFile, application.executable)();
  } catch (error) {
    report.fail("Release", message(error) + placesNote(releasePlaces(environment.adapterFile)));
    return 1;
  }
  if (release !== undefined) evidence.release = release;
  describeRelease(release, report);
  const command: [string, string[]] = [process.execPath, clientArgs];
  const started = await serverCheck(command, env, options, report, evidence);
  if (started) printLines(setupLines(process.execPath, clientArgs, environment.platform), print);
  return summary(report, print);
}

/** Write the bundle that was asked for and say what it holds; false when it could not be made. */
async function exportBundle(
  request: BundleRequest,
  evidence: Evidence,
  environment: LaunchEnvironment,
  print: Print,
): Promise<boolean> {
  print("");
  try {
    const manifest = await writeBundle(request, evidence, environment);
    print(`Bundle: ${request.directory} (${manifest.files.length} files, listed in manifest.json)`);
    print("  It holds no scene, project or workspace files and no environment values, and");
    print("  nothing was sent anywhere. Read it, then zip the folder and share it yourself.");
    return true;
  } catch (error) {
    new Report(print).fail("Bundle", message(error));
    return false;
  }
}

/** Check the setup a client would start and print the lines that add it to each client.
 *
 * With `--bundle FOLDER` it also writes a diagnostic bundle there, whatever the checks found:
 * the report, the versions, what the worker can run, the launch settings and the bounded logs,
 * all redacted, with a manifest that lists them. Nothing else ever writes one.
 *
 * Args:
 *   args: The launch arguments to check, the same ones the client will be given, and
 *     optionally `--bundle FOLDER` and `--editor-logs EDITOR_LOG_FOLDER`.
 *   print: Receives each output line.
 *   environment: The environment, platform, home folder and adapter location to resolve with.
 * Returns:
 *   The process exit code: 0 when every check passed and any bundle was written, 1 otherwise.
 *   Every failure names its fix.
 */
export async function runDoctor(
  args: string[],
  print: Print,
  environment: LaunchEnvironment = processEnvironment(),
): Promise<number> {
  let split: ReturnType<typeof splitBundleArguments>;
  try {
    split = splitBundleArguments(args);
  } catch (error) {
    print("GroundZero MCP doctor");
    new Report(print).fail("Setup", message(error));
    return 1;
  }
  const evidence = newEvidence(split.launch, split.request !== undefined);
  const record: Print = (line) => {
    evidence.report.push(line);
    print(line);
  };
  const code = await checkSetup(split.launch, record, environment, evidence);
  if (split.request === undefined) return code;
  return (await exportBundle(split.request, evidence, environment, print)) ? code : 1;
}
