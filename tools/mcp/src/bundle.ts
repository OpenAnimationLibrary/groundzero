import { createHash } from "node:crypto";
import { lstat, mkdir, open, readdir, rm, writeFile } from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import { addLaunchPlaces } from "#mcp/diagnostics";
import { FAILURE_LOG, SESSION_LOG, logDirectory, redactClipped } from "#mcp/diagnostic-log";
import { isObject } from "#mcp/errors";
import type { LaunchEnvironment } from "#mcp/locate";
import type { ResolvedLaunch } from "#mcp/options";
import { REDACTION_RULES, baseRedactor } from "#mcp/redact";
import type { Redactor } from "#mcp/redact";
import type { ReleaseCheck } from "#mcp/release";

export const BUNDLE_SCHEMA = 1;
/** The most of one log a bundle takes: its newest lines. */
export const LOG_TAIL_BYTES = 1024 * 1024;
/** The most adapter log bytes in one bundle, newest sessions first. */
export const ADAPTER_LOG_BYTES = 8 * 1024 * 1024;
const EDITOR_LOG = /^diagnostics(?:\.[1-3])?\.log$/u;

/** What a person asked of `doctor --bundle`. */
export interface BundleRequest {
  /** The folder to make; it must not exist. */
  directory: string;
  /** The editor's diagnostic log folder, when the person names it. */
  editorLogs?: string;
}

/** What the doctor run learned, for the bundle. */
export interface Evidence {
  /** The launch arguments the person gave, without the bundle's own. */
  args: string[];
  /** Whether the run should also ask the server what it can run. */
  bundling: boolean;
  /** Every line the doctor printed. */
  report: string[];
  launch?: ResolvedLaunch;
  release?: ReleaseCheck;
  /** The worker's identity from `automation.capabilities`. */
  worker?: Record<string, unknown>;
  /** The `runtime.inspect` result, or why there is none. */
  runtime?: Record<string, unknown>;
  runtimeProblem?: string;
  /** The tail of what the server wrote to standard error during the run. */
  serverStderr: string;
}

export function newEvidence(args: string[], bundling: boolean): Evidence {
  return { args, bundling, report: [], serverStderr: "" };
}

/** One file of the bundle, as the manifest lists it. */
export interface BundleFile {
  path: string;
  what: string;
  bytes: number;
  sha256: string;
  /** The size of the log this is the tail of, when the log was cut. */
  original_bytes?: number;
}

/** What the bundle lists about itself in `manifest.json`. */
export interface BundleManifest {
  schema: number;
  created: string;
  files: BundleFile[];
}

const USAGE =
  "doctor --bundle FOLDER [--editor-logs EDITOR_LOG_FOLDER] [launch arguments]: " +
  "FOLDER is a new folder to write; the editor's log folder is the one its Diagnostics " +
  "settings open";

function flagValue(args: string[], index: number, flag: string): [string, number] {
  const given = args[index] ?? "";
  if (given.startsWith(`${flag}=`)) return [given.slice(flag.length + 1), index];
  const value = args[index + 1];
  if (value === undefined || value === "" || value.startsWith("--")) {
    throw new Error(`${flag} needs a value. Usage: ${USAGE}`);
  }
  return [value, index + 1];
}

function flagName(argument: string): "--bundle" | "--editor-logs" | undefined {
  for (const flag of ["--bundle", "--editor-logs"] as const) {
    if (argument === flag || argument.startsWith(`${flag}=`)) return flag;
  }
  return undefined;
}

/** Separate the bundle's own arguments from the launch arguments doctor checks.
 *
 * Args:
 *   args: The arguments after `doctor`.
 *   cwd: What a relative folder is relative to.
 * Returns:
 *   The launch arguments, and the request when `--bundle` was given. Throws, naming the usage,
 *   when a flag has no value or `--editor-logs` comes without `--bundle`.
 */
export function splitBundleArguments(
  args: string[],
  cwd: string = process.cwd(),
): { launch: string[]; request?: BundleRequest } {
  const launch: string[] = [];
  const given: Partial<Record<"--bundle" | "--editor-logs", string>> = {};
  let index = 0;
  while (index < args.length) {
    const argument = args[index] ?? "";
    const flag = flagName(argument);
    if (flag === undefined) {
      launch.push(argument);
      index += 1;
      continue;
    }
    const [value, last] = flagValue(args, index, flag);
    given[flag] = value;
    index = last + 1;
  }
  if (given["--bundle"] === undefined) {
    if (given["--editor-logs"] !== undefined) {
      throw new Error(`--editor-logs only goes with --bundle. Usage: ${USAGE}`);
    }
    return { launch };
  }
  const request: BundleRequest = { directory: path.resolve(cwd, given["--bundle"]) };
  if (given["--editor-logs"] !== undefined) {
    request.editorLogs = path.resolve(cwd, given["--editor-logs"]);
  }
  return { launch, request };
}

/** The redactor for a bundle: the machine, the launch, every folder named on the command line
 * and the build digests the release and the worker report, which are not secrets. */
function bundleRedactor(environment: LaunchEnvironment, evidence: Evidence): Redactor {
  const redactor = baseRedactor(environment);
  if (evidence.launch !== undefined) addLaunchPlaces(redactor, evidence.launch.options);
  for (const argument of evidence.args) redactor.addPlace("argument", argument);
  for (const digest of publicDigests(evidence)) redactor.addPublicDigest(digest);
  return redactor;
}

function publicDigests(evidence: Evidence): string[] {
  const digests = evidence.release === undefined ? [] : [evidence.release.release.buildDigest];
  const build = isObject(evidence.worker?.["build"]) ? evidence.worker["build"] : {};
  const reported = build["build_digest"];
  return typeof reported === "string" ? [...digests, reported] : digests;
}

/** The newest `limit` bytes of a file, from the start of a whole line. */
async function readTail(file: string, limit: number): Promise<{ text: string; size: number }> {
  const handle = await open(file, "r");
  try {
    const { size } = await handle.stat();
    const length = Math.min(size, limit);
    const buffer = Buffer.alloc(length);
    await handle.read(buffer, 0, length, size - length);
    const text = buffer.toString("utf8");
    if (length === size) return { text, size };
    return { text: text.slice(text.indexOf("\n") + 1), size };
  } finally {
    await handle.close();
  }
}

/** Writes the bundle's files into a folder it made, redacting every line. */
class BundleFolder {
  readonly files: BundleFile[] = [];

  constructor(
    private readonly directory: string,
    private readonly redactor: Redactor,
  ) {}

  async create(): Promise<void> {
    try {
      await mkdir(this.directory, { mode: 0o700 });
    } catch (error) {
      const code = (error as NodeJS.ErrnoException).code;
      if (code === "EEXIST") {
        throw new Error(
          `${this.directory} already exists; a bundle is never written over anything. ` +
            "Fix: name a folder that does not exist yet.",
          { cause: error },
        );
      }
      if (code === "ENOENT") {
        throw new Error(
          `${path.dirname(this.directory)} does not exist. Fix: name a folder inside one that does.`,
          { cause: error },
        );
      }
      throw error;
    }
  }

  async text(name: string, what: string, content: string, original?: number): Promise<void> {
    const lines = content.split("\n").map((line) => redactClipped(this.redactor, line));
    await this.put(name, what, lines.join("\n"), original);
  }

  async json(name: string, what: string, value: unknown): Promise<void> {
    await this.put(name, what, `${JSON.stringify(this.redactor.value(value), null, 2)}\n`);
  }

  async copyLog(source: string, name: string, what: string): Promise<void> {
    const { text, size } = await readTail(source, LOG_TAIL_BYTES);
    await this.text(name, what, text, size > LOG_TAIL_BYTES ? size : undefined);
  }

  private async put(name: string, what: string, data: string, original?: number): Promise<void> {
    const file = path.join(this.directory, name);
    await mkdir(path.dirname(file), { recursive: true, mode: 0o700 });
    await writeFile(file, data, { flag: "wx", mode: 0o600 });
    const bytes = Buffer.byteLength(data);
    const sha256 = createHash("sha256").update(data).digest("hex");
    this.files.push({
      path: name.replaceAll("\\", "/"),
      what,
      bytes,
      sha256,
      ...(original === undefined ? {} : { original_bytes: original }),
    });
  }
}

function versions(evidence: Evidence, environment: LaunchEnvironment): unknown {
  const release = evidence.release;
  return {
    release:
      release === undefined
        ? null
        : {
            version: release.release.version,
            build_digest: release.release.buildDigest,
            protocol_version: release.release.protocolVersion,
            adapter_version: release.release.adapterVersion,
            record: release.releaseFile,
          },
    adapter: {
      node: process.versions.node,
      platform: environment.platform,
      architecture: process.arch,
      os: `${os.type()} ${os.release()}`,
    },
    worker: evidence.worker ?? null,
  };
}

function launchSettings(launch: ResolvedLaunch): unknown {
  const { options, application, workspace } = launch;
  if ("liveSession" in options) {
    return { mode: "live", application_source: application.source, toolsets: options.toolsets };
  }
  return {
    mode: "detached",
    application_source: application.source,
    workspace_source: workspace?.source ?? null,
    workspace_created_by_this_run: workspace?.created ?? null,
    grants: options.grants,
    domains: options.domains,
    toolsets: options.toolsets,
    strict_results: options.strictResults,
    input_roots: options.inputRoots.length,
    media_tools: {
      configured: options.mediaToolsDirectory !== undefined,
      digests_pinned: options.mediaToolsSha256 !== undefined,
    },
    lipsync_tools: {
      configured: options.lipsyncToolsDirectory !== undefined,
      digests_pinned: options.lipsyncToolsSha256 !== undefined,
    },
    shared_roots: (options.sharedRoots ?? []).map(({ role, writable }) => ({ role, writable })),
    output_roots: (options.outputRoots ?? []).map(({ name, modify }) => ({ name, modify })),
  };
}

// Names only: no value of any variable is read into the bundle.
function settings(evidence: Evidence, environment: LaunchEnvironment): unknown {
  const names = Object.keys(environment.env).filter((name) => name.startsWith("GROUNDZERO_"));
  return {
    arguments: evidence.args,
    launch: evidence.launch === undefined ? null : launchSettings(evidence.launch),
    groundzero_variables_set: names.sort(),
  };
}

async function regularFiles(directory: string, accept: (name: string) => boolean) {
  const found: { name: string; mtimeMs: number }[] = [];
  for (const name of await readdir(directory)) {
    if (!accept(name)) continue;
    const info = await lstat(path.join(directory, name));
    if (info.isFile()) found.push({ name, mtimeMs: info.mtimeMs });
  }
  return found.sort((a, b) => b.mtimeMs - a.mtimeMs);
}

const isFailureLog = (name: string) => name.startsWith(FAILURE_LOG);

async function addAdapterLogs(folder: BundleFolder, directory: string): Promise<string> {
  let found: { name: string; mtimeMs: number }[];
  try {
    found = await regularFiles(directory, (name) => isFailureLog(name) || SESSION_LOG.test(name));
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code === "ENOENT") return "no adapter log folder yet";
    throw error;
  }
  // The failure record comes first: it outlives the sessions that wrote to it.
  const ordered = [
    ...found.filter((log) => isFailureLog(log.name)),
    ...found.filter((log) => !isFailureLog(log.name)),
  ];
  let total = 0;
  let left = 0;
  for (const { name } of ordered) {
    const source = path.join(directory, name);
    const size = Math.min((await lstat(source)).size, LOG_TAIL_BYTES);
    if (total + size > ADAPTER_LOG_BYTES) {
      left += 1;
      continue;
    }
    total += size;
    await folder.copyLog(source, `logs/adapter/${name}`, "adapter log");
  }
  return left === 0
    ? `${String(ordered.length)} logs`
    : `${String(left)} older logs left out for size`;
}

async function addEditorLogs(folder: BundleFolder, directory: string): Promise<string> {
  const names = await regularFiles(directory, (name) => EDITOR_LOG.test(name));
  for (const { name } of names) {
    await folder.copyLog(
      path.join(directory, name),
      `logs/editor/${name}`,
      "editor diagnostic log",
    );
  }
  return `${String(names.length)} editor logs`;
}

function adapterLogFolder(environment: LaunchEnvironment, evidence: Evidence): string {
  try {
    return logDirectory(environment, evidence.launch?.workspace);
  } catch {
    return path.join(environment.home, "no-log-folder");
  }
}

const LEFT_OUT = [
  "scene, project, drawing, image and media files, and everything else in the workspace",
  "the workspace journal and the operation records in it",
  "the values of environment variables: only the names that start with GROUNDZERO_ are listed",
  "crash dumps, core files and memory images",
  "the arguments and results of any tool call",
  "the live session file and the secret it holds",
];

function manifest(folder: BundleFolder, notes: Record<string, string>): unknown {
  return {
    schema: BUNDLE_SCHEMA,
    created: new Date().toISOString(),
    about:
      "A diagnostic bundle for a GroundZero MCP problem report. It was written because " +
      "`doctor --bundle` was run, was not sent anywhere and holds only the files listed here. " +
      "Read them, then zip the folder and share it yourself.",
    files: folder.files,
    logs: notes,
    left_out: LEFT_OUT,
    redaction: {
      rules: REDACTION_RULES,
      note: "Every line of every file passed these rules. They err toward hiding too much.",
    },
    limits: {
      adapter_log_bytes: ADAPTER_LOG_BYTES,
      log_tail_bytes_per_file: LOG_TAIL_BYTES,
    },
  };
}

/** Write a diagnostic bundle: a new folder of redacted files and a manifest that lists them.
 *
 * It holds the doctor report, the release and runtime versions, what the worker reports it can
 * run, the launch settings without paths or secrets, and the bounded logs: the adapter's, and
 * the editor's when `request.editorLogs` names its folder. The folder is made with mode 0700 and
 * is never written over anything; it is removed again if it cannot be finished.
 *
 * Args:
 *   request: The folder to make and, optionally, the editor's log folder.
 *   evidence: What the doctor run learned.
 *   environment: The environment, platform, home folder and adapter location.
 * Returns:
 *   The manifest as written.
 */
export async function writeBundle(
  request: BundleRequest,
  evidence: Evidence,
  environment: LaunchEnvironment,
): Promise<BundleManifest> {
  const redactor = bundleRedactor(environment, evidence);
  if (request.editorLogs !== undefined) await readdir(request.editorLogs);
  const folder = new BundleFolder(request.directory, redactor);
  await folder.create();
  try {
    const notes: Record<string, string> = {};
    await folder.text("doctor.txt", "what doctor printed", evidence.report.join("\n"));
    await folder.json(
      "versions.json",
      "release record, Node.js, OS and the worker's build",
      versions(evidence, environment),
    );
    await folder.json(
      "settings.json",
      "launch settings: no paths, no secrets",
      settings(evidence, environment),
    );
    await folder.json(
      "runtime.json",
      "what the worker reports it can run (runtime.inspect)",
      evidence.runtime ?? { unavailable: evidence.runtimeProblem ?? "the server did not start" },
    );
    await folder.text(
      "server-stderr.txt",
      "the server's standard error during doctor",
      evidence.serverStderr,
    );
    notes["adapter"] = await addAdapterLogs(folder, adapterLogFolder(environment, evidence));
    notes["editor"] =
      request.editorLogs === undefined
        ? "not requested: pass --editor-logs with the folder the editor's Diagnostics settings open"
        : await addEditorLogs(folder, request.editorLogs);
    // The file digests are not secrets, though they look like the long values redaction hides.
    for (const file of folder.files) redactor.addPublicDigest(file.sha256);
    const text = `${JSON.stringify(redactor.value(manifest(folder, notes)), null, 2)}\n`;
    await writeFile(path.join(request.directory, "manifest.json"), text, {
      flag: "wx",
      mode: 0o600,
    });
    return JSON.parse(text) as BundleManifest;
  } catch (error) {
    await rm(request.directory, { recursive: true, force: true });
    throw error;
  }
}
