import { constants } from "node:fs";
import { access, lstat, realpath } from "node:fs/promises";
import { isAbsolute, join, resolve, sep, win32 } from "node:path";
import { parseArgs } from "node:util";
import { liveToolsetState } from "#mcp/live-toolsets";
import { installedMediaTools, locateApplication, processEnvironment } from "#mcp/locate";
import type { LaunchEnvironment, LocatedApplication } from "#mcp/locate";
import { defaultWorkspace, refuseBroadWorkspace } from "#mcp/workspace";

export interface SharedRoot {
  role: string;
  path: string;
  writable: boolean;
}

/** A granted output root: a named directory outside every other root. */
export interface OutputRoot {
  name: string;
  path: string;
  /** Whether packages and deliveries in it may be removed or replaced. */
  modify: boolean;
}

export interface WorkerOptions {
  executable: string;
  workspace: string;
  inputRoots: string[];
  mediaToolsDirectory?: string;
  /** Expected SHA-256 of the media tools, NAME=HEX[,NAME=HEX] as given (R-PROG-3). */
  mediaToolsSha256?: string;
  lipsyncToolsDirectory?: string;
  /** Expected SHA-256 of rhubarb and its res/ tree, NAME=HEX[,NAME=HEX] as given. */
  lipsyncToolsSha256?: string;
  sharedRoots?: SharedRoot[];
  outputRoots?: OutputRoot[];
  /** Grant classes, always with inspect. */
  grants: string[];
  /** Granted toolsets, or ["all"]. */
  domains: string[];
}

const SHARED_ROLES = new Set(["studio_palettes", "project_palettes", "library", "brush_presets"]);
const GRANT_CLASSES = new Set(["inspect", "draft", "file", "job"]);
const TOOLSET_NAME = /^[a-z][a-z0-9-]{0,31}$/;
const OUTPUT_ROOT_NAME = /^[a-z][a-z0-9_-]{0,31}$/;
const RESERVED_ROOT_NAMES = new Set(["workspace", "input"]);
const MAX_OUTPUT_ROOTS = 8;
/** Today's full authority: what a session may do unless --grants narrows it. */
export const DEFAULT_GRANTS = "inspect,draft,file,job";

export interface DetachedOptions extends WorkerOptions {
  toolsets: string[];
  /** Refuse results outside their output schema instead of flagging them (tests). */
  strictResults: boolean;
}

export interface LiveOptions {
  executable: string;
  /** An explicit session file, or undefined to find the editor (--live-discover). */
  liveSession: string | undefined;
  /** Toolsets listed besides core; ["all"], the default, lists every live tool. */
  toolsets: string[];
  strictResults: boolean;
}

export type AdapterOptions = DetachedOptions | LiveOptions;

/** Whether `given` spells the entry the way `canonical`, its real path, does. On win32 the
 * real path also rewrites the drive letter's case, the case of each name and the separators
 * of a path that follows no link, so those are the same spelling there; a short (8.3) name
 * or a linked folder still differs. */
export function sameSpelling(
  canonical: string,
  given: string,
  platform: string = process.platform,
): boolean {
  if (platform !== "win32") return canonical === given;
  return win32.normalize(canonical).toLowerCase() === win32.normalize(given).toLowerCase();
}

async function directory(path: string): Promise<string> {
  if (!isAbsolute(path)) throw new Error(`Directory must be absolute: ${path}`);
  const info = await lstat(path);
  if (!info.isDirectory() || info.isSymbolicLink()) {
    throw new Error(`Directory must exist and must not be a symlink: ${path}`);
  }
  const canonical = await realpath(path);
  if (!sameSpelling(canonical, resolve(path))) {
    throw new Error(`Use the canonical directory path: ${canonical}`);
  }
  return canonical;
}

/** A configured program directory (R-PROG-1, R-PROG-2): canonical, each executable a regular
 * file directly inside it. The worker checks the rest of the tree on first use. */
async function toolDirectory(path: string, names: string[]): Promise<string> {
  const canonical = await directory(path);
  const extension = process.platform === "win32" ? ".exe" : "";
  for (const name of names) {
    const tool = join(canonical, name + extension);
    const info = await lstat(tool);
    if (!info.isFile() || info.isSymbolicLink() || (await realpath(tool)) !== tool) {
      throw new Error(`Configured program must be a canonical regular executable file: ${tool}`);
    }
    await access(tool, constants.X_OK);
  }
  return canonical;
}

const DIGEST = /^[0-9a-f]{64}$/u;

/** One NAME=HEX entry: a name from `names`, not yet seen, and a 64-digit lowercase digest. */
function validToolDigest(entry: string, seen: Set<string>, names: string[]): boolean {
  const [name = "", digest = "", ...rest] = entry.split("=");
  if (!names.includes(name) || seen.has(name) || !DIGEST.test(digest) || rest.length > 0) {
    return false;
  }
  seen.add(name);
  return true;
}

/** NAME=HEX[,NAME=HEX] with each name once from `names`; the worker checks it again. */
function toolDigests(flag: string, value: string | undefined, names: string[]): string | undefined {
  if (value === undefined) return undefined;
  const seen = new Set<string>();
  for (const entry of value.split(",")) {
    if (!validToolDigest(entry, seen, names)) {
      throw new Error(
        `${flag} takes NAME=HEX pairs separated by commas, each name once from ` +
          `${names.join(", ")}, each HEX 64 lowercase hexadecimal digits`,
      );
    }
  }
  return value;
}

const LAUNCH_OPTIONS = {
  executable: { type: "string" },
  folder: { type: "string" },
  workspace: { type: "string" },
  "input-root": { type: "string", multiple: true },
  "media-tools": { type: "string" },
  "media-tools-sha256": { type: "string" },
  "lipsync-tools": { type: "string" },
  "lipsync-tools-sha256": { type: "string" },
  "shared-root": { type: "string", multiple: true },
  "shared-write": { type: "string", multiple: true },
  "output-root": { type: "string", multiple: true },
  "output-modify": { type: "string", multiple: true },
  "live-session": { type: "string" },
  "live-discover": { type: "boolean" },
  toolsets: { type: "string" },
  grants: { type: "string" },
  domains: { type: "string" },
  "strict-results": { type: "boolean" },
} as const;

/** Name a flag and its value joined in one argument, as a client's args list often has them. */
function refuseJoinedArgument(args: string[]): void {
  for (const arg of args) {
    const [flag = "", ...rest] = arg.split(/\s+/u);
    if (rest.length === 0 || !flag.startsWith("--") || !(flag.slice(2) in LAUNCH_OPTIONS)) continue;
    const value = arg.slice(flag.length).trim();
    throw new Error(
      `"${arg}" is one argument, but ${flag} and its value must be separate array elements: ` +
        `${JSON.stringify(flag)}, ${JSON.stringify(value)}`,
    );
  }
}

function launchArguments(args: string[]) {
  refuseJoinedArgument(args);
  const { values, tokens } = parseArgs({
    args,
    options: LAUNCH_OPTIONS,
    strict: true,
    allowPositionals: false,
    tokens: true,
  });
  const single = [
    "executable",
    "folder",
    "workspace",
    "media-tools",
    "media-tools-sha256",
    "lipsync-tools",
    "lipsync-tools-sha256",
    "live-session",
    "toolsets",
  ];
  for (const name of [...single, "grants", "domains"]) {
    if (tokens.filter((token) => token.kind === "option" && token.name === name).length > 1) {
      throw new Error(`Specify --${name} at most once`);
    }
  }
  if (values.folder !== undefined && values.workspace !== undefined) {
    throw new Error("Give --folder or --workspace, not both: each names the session's workspace");
  }
  return values;
}

type LaunchArguments = ReturnType<typeof launchArguments>;

const DETACHED_ONLY = [
  "folder",
  "workspace",
  "input-root",
  "media-tools",
  "media-tools-sha256",
  "lipsync-tools",
  "lipsync-tools-sha256",
  "shared-root",
  "shared-write",
  "output-root",
  "output-modify",
  "grants",
  "domains",
] as const;

function liveOptions(executable: string, values: LaunchArguments): LiveOptions {
  if (DETACHED_ONLY.some((name) => values[name] !== undefined)) {
    throw new Error(
      "--live-session and --live-discover cannot be combined with folder, workspace, " +
        "input-root, media-tools, lipsync-tools, their -sha256 digests, shared-root, " +
        "shared-write, output-root, output-modify, " +
        "grants, or domains",
    );
  }
  const toolsets = liveToolsetNames(values.toolsets);
  const strictResults = values["strict-results"] === true;
  const liveSession = values["live-session"];
  if (values["live-discover"] === true) {
    if (liveSession !== undefined) {
      throw new Error("Use either --live-session or --live-discover, not both");
    }
    return { executable, liveSession: undefined, toolsets, strictResults };
  }
  if (liveSession === undefined || !isAbsolute(liveSession) || liveSession.includes("\0")) {
    throw new Error("--live-session must be an absolute session-file path");
  }
  return { executable, liveSession, toolsets, strictResults };
}

function toolsetNames(value: string | undefined): string[] {
  if (value === undefined) return ["starter"];
  const names = value.split(",");
  if (
    names.length > 64 ||
    names.some((name) => !TOOLSET_NAME.test(name)) ||
    new Set(names).size !== names.length
  ) {
    throw new Error("--toolsets must be a comma-separated list of distinct toolset names, or all");
  }
  return names;
}

/** The live --toolsets list: every live tool unless named, an unknown name refused at start. */
function liveToolsetNames(value: string | undefined): string[] {
  const names = value === undefined ? ["all"] : toolsetNames(value);
  liveToolsetState([], names);
  return names;
}

function distinct(flag: string, value: string): string[] {
  const names = value.split(",");
  if (names.includes("") || new Set(names).size !== names.length) {
    throw new Error(`${flag} must be a comma-separated list of distinct names`);
  }
  return names;
}

function grantNames(value: string = DEFAULT_GRANTS): string[] {
  const grants = distinct("--grants", value);
  const unknown = grants.filter((grant) => !GRANT_CLASSES.has(grant));
  if (unknown.length > 0) {
    throw new Error(`--grants names unknown grant classes: ${unknown.join(", ")}`);
  }
  if (!grants.includes("inspect")) throw new Error("--grants must contain inspect");
  return grants.sort();
}

function domainNames(value = "all"): string[] {
  const domains = distinct("--domains", value);
  if (domains.includes("all") && domains.length > 1) {
    throw new Error("--domains takes all alone or a list of toolset names");
  }
  if (domains.length > 64 || domains.some((name) => !TOOLSET_NAME.test(name))) {
    throw new Error("--domains must name toolsets, or all");
  }
  return domains.sort();
}

/** Require the toolsets shown at start to be granted domains; "all" shows every granted one. */
function grantedToolsets(toolsets: string[], domains: string[]): string[] {
  if (domains.includes("all")) return toolsets;
  const outside = toolsets.filter(
    (name) => !["all", "core", "starter"].includes(name) && !domains.includes(name),
  );
  if (outside.length > 0) {
    throw new Error(`--toolsets names toolsets outside --domains: ${outside.join(", ")}`);
  }
  return toolsets;
}

function overlapping(first: string, second: string): boolean {
  const within = (path: string, root: string) =>
    path === root || path.startsWith(root.endsWith(sep) ? root : root + sep);
  return within(first, second) || within(second, first);
}

async function granted(flag: string, check: Promise<string>): Promise<string> {
  try {
    return await check;
  } catch (error) {
    const reason = error instanceof Error ? error.message : String(error);
    throw new Error(`Invalid ${flag} directory: ${reason}`, { cause: error });
  }
}

async function sharedRootGrants(values: LaunchArguments): Promise<Map<string, string>> {
  const roots = new Map<string, string>();
  for (const grant of values["shared-root"] ?? []) {
    const separator = grant.indexOf("=");
    const role = grant.slice(0, Math.max(separator, 0));
    if (!SHARED_ROLES.has(role)) {
      throw new Error(
        "--shared-root requires ROLE=ABSOLUTE_DIR with ROLE studio_palettes, " +
          "project_palettes, library or brush_presets",
      );
    }
    if (roots.has(role)) throw new Error(`Specify --shared-root ${role} at most once`);
    roots.set(role, await granted(`--shared-root ${role}`, directory(grant.slice(separator + 1))));
  }
  return roots;
}

async function sharedRoots(
  values: LaunchArguments,
  workspace: string,
): Promise<SharedRoot[] | undefined> {
  const roots = await sharedRootGrants(values);
  const writes = values["shared-write"] ?? [];
  if (new Set(writes).size !== writes.length || writes.some((role) => !roots.has(role))) {
    throw new Error("--shared-write must name a configured --shared-root role at most once");
  }
  const paths = [workspace, ...roots.values()];
  for (const [index, path] of paths.entries()) {
    if (paths.slice(index + 1).some((other) => overlapping(path, other))) {
      throw new Error("--shared-root must not overlap the workspace or another shared root");
    }
  }
  if (roots.size === 0) return undefined;
  return [...roots].map(([role, path]) => ({ role, path, writable: writes.includes(role) }));
}

async function outputRootGrants(values: LaunchArguments): Promise<Map<string, string>> {
  const roots = new Map<string, string>();
  const grants = values["output-root"] ?? [];
  if (grants.length > MAX_OUTPUT_ROOTS) {
    throw new Error(`Specify at most ${MAX_OUTPUT_ROOTS} --output-root options`);
  }
  for (const grant of grants) {
    const separator = grant.indexOf("=");
    const name = grant.slice(0, Math.max(separator, 0));
    if (!OUTPUT_ROOT_NAME.test(name) || RESERVED_ROOT_NAMES.has(name)) {
      throw new Error(
        "--output-root requires NAME=ABSOLUTE_DIR with NAME of lowercase letters, digits, " +
          "_ or -, starting with a letter, and not workspace or input",
      );
    }
    if (roots.has(name)) throw new Error(`Specify --output-root ${name} at most once`);
    roots.set(name, await granted(`--output-root ${name}`, directory(grant.slice(separator + 1))));
  }
  return roots;
}

/** Output roots: separate from the workspace, input and shared roots and from each other. */
async function outputRoots(
  values: LaunchArguments,
  others: string[],
): Promise<OutputRoot[] | undefined> {
  const roots = await outputRootGrants(values);
  const modify = values["output-modify"] ?? [];
  if (new Set(modify).size !== modify.length || modify.some((name) => !roots.has(name))) {
    throw new Error("--output-modify must name a configured --output-root at most once");
  }
  const paths = [...roots.values()];
  for (const [index, path] of paths.entries()) {
    const rest = [...others, ...paths.slice(index + 1)];
    if (rest.some((other) => overlapping(path, other))) {
      throw new Error(
        "--output-root must not overlap the workspace, an input root, a shared root " +
          "or another output root",
      );
    }
  }
  if (roots.size === 0) return undefined;
  return [...roots].map(([name, path]) => ({ name, path, modify: modify.includes(name) }));
}

/** Where a session's workspace came from. */
export type WorkspaceSource = "folder" | "workspace" | "default";

export interface WorkspaceOrigin {
  path: string;
  source: WorkspaceSource;
  /** Whether this launch created the default workspace. */
  created: boolean;
}

/** The named folder, or the default workspace, created on first use. */
async function sessionWorkspace(
  values: LaunchArguments,
  environment: LaunchEnvironment,
): Promise<WorkspaceOrigin> {
  const named = values.folder !== undefined ? "folder" : "workspace";
  const given = values.folder ?? values.workspace;
  if (given === undefined) return { ...(await defaultWorkspace(environment)), source: "default" };
  const path = await granted(`--${named}`, directory(given));
  await refuseBroadWorkspace(`--${named}`, path, environment);
  return { path, source: named, created: false };
}

interface ConfiguredTools {
  mediaToolsDirectory?: string;
  mediaToolsSha256?: string;
  lipsyncToolsDirectory?: string;
  lipsyncToolsSha256?: string;
}

interface ToolSet {
  directory?: string;
  digests?: string;
}

/** One tool folder flag and its approved digests; a digest flag needs its folder flag. */
async function toolSet(
  flag: string,
  folder: string | undefined,
  digestValue: string | undefined,
  folderNames: string[],
  digestNames: string[],
): Promise<ToolSet> {
  const approved =
    folder === undefined
      ? undefined
      : await granted(`--${flag}`, toolDirectory(folder, folderNames));
  const digests = toolDigests(`--${flag}-sha256`, digestValue, digestNames);
  if (digests !== undefined && approved === undefined) {
    throw new Error(`--${flag}-sha256 requires --${flag}`);
  }
  const set: ToolSet = {};
  if (approved !== undefined) set.directory = approved;
  if (digests !== undefined) set.digests = digests;
  return set;
}

/** The ffmpeg folder the application carries, when it has one: the macOS package and any package
 * that ships ffmpeg and ffprobe beside the executable. A folder that is not there is no default
 * (a build tree, a package without them); one that is there but unusable is a damaged install. */
async function installedMedia(
  executable: string,
  platform: NodeJS.Platform,
): Promise<string | undefined> {
  const folder = installedMediaTools(executable, platform);
  try {
    if (!(await lstat(folder)).isDirectory()) return undefined;
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code === "ENOENT") return undefined;
    throw error;
  }
  try {
    // The folder is derived from the executable's path, which a launcher may spell another way
    // (drive-letter or folder case, short names, a linked parent); only a folder a person names
    // must be given in its canonical form.
    return await toolDirectory(await realpath(folder), ["ffmpeg", "ffprobe"]);
  } catch (error) {
    const reason = error instanceof Error ? error.message : String(error);
    throw new Error(
      `The ffmpeg folder installed with GroundZero is unusable: ${reason}. ` +
        "Fix: reinstall GroundZero, or name another folder with --media-tools DIR.",
      { cause: error },
    );
  }
}

/** The media and lip-sync tool folders and their approved digests. Without --media-tools or its
 * digests, the application's own ffmpeg and ffprobe are used when it carries them. */
async function configuredTools(
  values: LaunchArguments,
  executable: string,
  platform: NodeJS.Platform,
): Promise<ConfiguredTools> {
  const named = values["media-tools"] !== undefined || values["media-tools-sha256"] !== undefined;
  const media = await toolSet(
    "media-tools",
    values["media-tools"],
    values["media-tools-sha256"],
    ["ffmpeg", "ffprobe"],
    ["ffmpeg", "ffprobe"],
  );
  if (!named) {
    const installed = await installedMedia(executable, platform);
    if (installed !== undefined) media.directory = installed;
  }
  const lipsync = await toolSet(
    "lipsync-tools",
    values["lipsync-tools"],
    values["lipsync-tools-sha256"],
    ["rhubarb"],
    ["rhubarb", "res"],
  );
  const tools: ConfiguredTools = {};
  if (media.directory !== undefined) tools.mediaToolsDirectory = media.directory;
  if (media.digests !== undefined) tools.mediaToolsSha256 = media.digests;
  if (lipsync.directory !== undefined) tools.lipsyncToolsDirectory = lipsync.directory;
  if (lipsync.digests !== undefined) tools.lipsyncToolsSha256 = lipsync.digests;
  return tools;
}

async function detachedOptions(
  executable: string,
  values: LaunchArguments,
  environment: LaunchEnvironment,
): Promise<{ options: DetachedOptions; workspace: WorkspaceOrigin }> {
  const inputRoots = await Promise.all(
    (values["input-root"] ?? []).map((root) => granted("--input-root", directory(root))),
  );
  const grants = grantNames(values.grants);
  const domains = domainNames(values.domains);
  const toolsets = grantedToolsets(toolsetNames(values.toolsets), domains);
  const tools = await configuredTools(values, executable, environment.platform);
  const origin = await sessionWorkspace(values, environment);
  const workspace = origin.path;
  const options: DetachedOptions = {
    executable,
    workspace,
    inputRoots: [...new Set(inputRoots)],
    grants,
    domains,
    toolsets,
    strictResults: values["strict-results"] === true,
    ...tools,
  };
  const shared = await sharedRoots(values, workspace);
  if (shared !== undefined) options.sharedRoots = shared;
  const others = [workspace, ...inputRoots, ...(shared ?? []).map((root) => root.path)];
  const output = await outputRoots(values, others);
  if (output !== undefined) options.outputRoots = output;
  return { options, workspace: origin };
}

/** A validated launch and where its application and workspace came from. */
export interface ResolvedLaunch {
  options: AdapterOptions;
  application: LocatedApplication;
  /** The detached session's workspace; absent for a live attachment. */
  workspace?: WorkspaceOrigin;
}

/** Validate a launch and fill in what a detached session was not given: the application from
 * the environment variable or an install location, and the default workspace, created on first
 * use. A live attachment still needs an explicit --executable.
 *
 * Args:
 *   args: CLI arguments without the Node executable and script.
 *   environment: The environment, platform, home folder and adapter location to resolve with.
 * Returns:
 *   The options and where the application and the workspace were found. Every refusal names
 *   what to change.
 */
export async function resolveLaunch(
  args: string[],
  environment: LaunchEnvironment = processEnvironment(),
): Promise<ResolvedLaunch> {
  const values = launchArguments(args);
  // A live attachment starts the trusted connector, so it is always named, never looked up.
  const live = values["live-session"] !== undefined || values["live-discover"] === true;
  if (live && values.executable === undefined) {
    throw new Error(
      "Usage: groundzero-mcp --executable ABSOLUTE_FILE " +
        "(--live-session ABSOLUTE_SESSION_FILE | --live-discover)",
    );
  }
  const application = await locateApplication(values.executable, environment);
  if (live) {
    return { options: liveOptions(application.executable, values), application };
  }
  const detached = await detachedOptions(application.executable, values, environment);
  return { options: detached.options, application, workspace: detached.workspace };
}

/** Validate the selected native worker or existing-editor connector launch.
 *
 * Args:
 *   args: CLI arguments without the Node executable and script.
 *   environment: The environment, platform, home folder and adapter location to resolve with.
 * Returns:
 *   Fixed detached filesystem grants or a trusted executable and explicit live session path.
 */
export async function parseOptions(
  args: string[],
  environment: LaunchEnvironment = processEnvironment(),
): Promise<AdapterOptions> {
  return (await resolveLaunch(args, environment)).options;
}
