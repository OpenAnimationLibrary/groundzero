import assert from "node:assert/strict";
import {
  chmod,
  lstat,
  mkdir,
  mkdtemp,
  realpath,
  rmdir,
  symlink,
  unlink,
  writeFile,
} from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, expect, test } from "vitest";
import type { LaunchEnvironment } from "#mcp/locate";
import { parseOptions, resolveLaunch, sameSpelling } from "#mcp/options";
import { workerArguments } from "#mcp/worker";

const FULL_AUTHORITY = ["--grants", "draft,file,inspect,job", "--domains", "all"];

const directories: string[] = [];
const links: string[] = [];
const files: string[] = [];

async function workspace(): Promise<string> {
  const path = await realpath(await mkdtemp(join(tmpdir(), "groundzero-options-")));
  directories.push(path);
  return path;
}

afterEach(async () => {
  for (const path of links.splice(0)) await unlink(path);
  for (const path of files.splice(0)) await unlink(path);
  for (const path of directories.splice(0).reverse()) await rmdir(path);
});

function mediaTool(path: string, name: string): string {
  return join(path, name + (process.platform === "win32" ? ".exe" : ""));
}

async function mediaTools(path: string): Promise<void> {
  for (const name of ["ffmpeg", "ffprobe"]) {
    const tool = mediaTool(path, name);
    await writeFile(tool, "fixture", { mode: 0o700 });
    files.push(tool);
  }
}

test("accepts a fixed canonical media pair without adding filesystem read grants", async () => {
  const path = await workspace();
  const media = await workspace();
  await mediaTools(media);
  const options = await parseOptions([
    "--executable",
    process.execPath,
    "--workspace",
    path,
    "--media-tools",
    media,
  ]);
  assert(!("liveSession" in options));
  expect(options.mediaToolsDirectory).toBe(media);
  expect(options.inputRoots).toEqual([]);
});

test("rejects relative, missing, and incomplete media tool directories", async () => {
  const path = await workspace();
  const args = ["--executable", process.execPath, "--workspace", path, "--media-tools"];
  const invalid = "Invalid --media-tools directory: ";
  await expect(parseOptions([...args, "relative"])).rejects.toThrow(
    `${invalid}Directory must be absolute`,
  );
  await expect(parseOptions([...args, ""])).rejects.toThrow(`${invalid}Directory must be absolute`);
  await expect(parseOptions([...args, join(path, "missing")])).rejects.toThrow(invalid);
  await expect(parseOptions([...args, path])).rejects.toThrow(invalid);
  const tool = mediaTool(path, "ffmpeg");
  await writeFile(tool, "fixture", { mode: 0o700 });
  files.push(tool);
  await expect(parseOptions([...args, path])).rejects.toThrow(invalid);
  await expect(parseOptions([...args, path, "--media-tools", path])).rejects.toThrow(
    "at most once",
  );
});

test("refuses a single-valued launch option given twice, naming the flag", async () => {
  const path = await workspace();
  const executable = ["--executable", process.execPath];
  await expect(
    parseOptions([...executable, "--workspace", path, "--workspace", path]),
  ).rejects.toThrow("Specify --workspace at most once");
  await expect(
    parseOptions([...executable, "--executable", process.execPath, "--workspace", path]),
  ).rejects.toThrow("Specify --executable at most once");
});

test("rejects symlink media directories and symlink executables", async () => {
  const path = await workspace();
  await mediaTools(path);
  const args = ["--executable", process.execPath, "--workspace", path, "--media-tools"];
  const alias = join(path, "alias");
  await symlink(path, alias, "dir");
  links.push(alias);
  await expect(parseOptions([...args, alias])).rejects.toThrow(/--media-tools .*symlink/);
  const linked = await workspace();
  const tool = mediaTool(linked, "ffmpeg");
  await symlink(mediaTool(path, "ffmpeg"), tool, "file");
  links.push(tool);
  await expect(parseOptions([...args, linked])).rejects.toThrow(
    /--media-tools .*canonical regular/,
  );
});

test.skipIf(process.platform === "win32")("rejects non-executable media tools", async () => {
  const path = await workspace();
  await mediaTools(path);
  await chmod(mediaTool(path, "ffprobe"), 0o600);
  await expect(
    parseOptions(["--executable", process.execPath, "--workspace", path, "--media-tools", path]),
  ).rejects.toThrow("Invalid --media-tools directory");
});

test("passes configured lip-sync tools and expected digests to the worker", async () => {
  const path = await workspace();
  const media = await workspace();
  await mediaTools(media);
  const lipsync = await workspace();
  const rhubarb = mediaTool(lipsync, "rhubarb");
  await writeFile(rhubarb, "fixture", { mode: 0o700 });
  files.push(rhubarb);
  const digest = "a".repeat(64);
  const options = await parseOptions([
    "--executable",
    process.execPath,
    "--workspace",
    path,
    "--media-tools",
    media,
    "--media-tools-sha256",
    `ffmpeg=${digest},ffprobe=${digest}`,
    "--lipsync-tools",
    lipsync,
    "--lipsync-tools-sha256",
    `rhubarb=${digest},res=${digest}`,
  ]);
  assert(!("liveSession" in options));
  expect(workerArguments(options)).toEqual(
    expect.arrayContaining([
      "--media-tools-sha256",
      `ffmpeg=${digest},ffprobe=${digest}`,
      "--lipsync-tools",
      lipsync,
      "--lipsync-tools-sha256",
      `rhubarb=${digest},res=${digest}`,
    ]),
  );
});

test("refuses lip-sync tools without rhubarb and malformed expected digests", async () => {
  const path = await workspace();
  const empty = await workspace();
  const args = ["--executable", process.execPath, "--workspace", path];
  await expect(parseOptions([...args, "--lipsync-tools", empty])).rejects.toThrow(
    "Invalid --lipsync-tools directory",
  );
  const digest = "a".repeat(64);
  await expect(
    parseOptions([...args, "--lipsync-tools-sha256", `rhubarb=${digest}`]),
  ).rejects.toThrow("--lipsync-tools-sha256 requires --lipsync-tools");
  const media = await workspace();
  await mediaTools(media);
  for (const value of [`ffmpeg=${digest},ffmpeg=${digest}`, `rhubarb=${digest}`, "ffmpeg=AB"]) {
    await expect(
      parseOptions([...args, "--media-tools", media, "--media-tools-sha256", value]),
    ).rejects.toThrow("--media-tools-sha256 takes NAME=HEX pairs");
  }
});

/** A machine with no installed application and an empty home folder. */
async function bareMachine(): Promise<LaunchEnvironment> {
  const home = await workspace();
  return { env: {}, platform: process.platform, home, adapterFile: join(home, "cli.js") };
}

test("names what to set when no application is given or found", async () => {
  const machine = await bareMachine();
  await expect(parseOptions([], machine)).rejects.toThrow(
    /GroundZero application not found[\s\S]*GROUNDZERO_EXECUTABLE[\s\S]*--executable/u,
  );
  await expect(parseOptions(["--executable", "relative"], machine)).rejects.toThrow(
    "--executable names no usable application: relative is not an absolute path",
  );
});

test("canonicalizes executable and deduplicates explicit input roots", async () => {
  const path = await workspace();
  const options = await parseOptions([
    "--executable",
    process.execPath,
    "--workspace",
    path,
    "--input-root",
    path,
    "--input-root",
    path,
  ]);
  expect(options).toEqual({
    executable: await realpath(process.execPath),
    workspace: path,
    inputRoots: [path],
    grants: ["draft", "file", "inspect", "job"],
    domains: ["all"],
    toolsets: ["starter"],
    strictResults: false,
  });
});

test("rejects symlink grants and unknown CLI options", async () => {
  const path = await workspace();
  const link = join(path, "alias");
  await symlink(path, link, "dir");
  links.push(link);
  const args = ["--executable", process.execPath, "--workspace", link];
  await expect(parseOptions(args)).rejects.toThrow(/Invalid --workspace directory: .*symlink/);
  await expect(parseOptions([...args, "--allow-everything"])).rejects.toThrow();
});

test("rejects absent directories and relative roots", async () => {
  const path = await workspace();
  const args = ["--executable", process.execPath, "--workspace", path];
  const invalid = "Invalid --input-root directory: ";
  await expect(parseOptions([...args, "--input-root", join(path, "missing")])).rejects.toThrow(
    invalid,
  );
  await expect(parseOptions([...args, "--input-root", "relative"])).rejects.toThrow(
    `${invalid}Directory must be absolute`,
  );
  await expect(
    parseOptions(["--executable", process.execPath, "--workspace", "relative"]),
  ).rejects.toThrow("Invalid --workspace directory: Directory must be absolute");
});

test("selects the trusted non-GUI connector without reading a session grant", async () => {
  const path = await workspace();
  const session = join(path, "session-native-will-validate.json");
  expect(await parseOptions(["--executable", process.execPath, "--live-session", session])).toEqual(
    {
      executable: await realpath(process.execPath),
      liveSession: session,
      toolsets: ["all"],
      strictResults: false,
    },
  );
});

test("live attachment lists every toolset by default and accepts a toolset list", async () => {
  const path = await workspace();
  const live = ["--executable", process.execPath, "--live-session", join(path, "session")];
  await expect(parseOptions(live)).resolves.toMatchObject({ toolsets: ["all"] });
  await expect(parseOptions([...live, "--toolsets", "core"])).resolves.toMatchObject({
    toolsets: ["core"],
  });
  const discover = ["--executable", process.execPath, "--live-discover", "--toolsets"];
  await expect(parseOptions([...discover, "sheet,rigging"])).resolves.toMatchObject({
    liveSession: undefined,
    toolsets: ["sheet", "rigging"],
  });
});

test("live attachment refuses unknown, malformed and repeated toolset lists", async () => {
  const path = await workspace();
  const live = ["--executable", process.execPath, "--live-session", join(path, "session")];
  await expect(parseOptions([...live, "--toolsets", "sheet,audio"])).rejects.toMatchObject({
    code: "UNKNOWN_TOOLSET",
    message: "Unknown toolset: audio",
  });
  await expect(parseOptions([...live, "--toolsets", "Sheet"])).rejects.toThrow(
    "--toolsets must be a comma-separated list of distinct toolset names, or all",
  );
  await expect(
    parseOptions([...live, "--toolsets", "sheet", "--toolsets", "rigging"]),
  ).rejects.toThrow("Specify --toolsets at most once");
});

test("live attachment refuses the starter view, which belongs to detached core", async () => {
  const path = await workspace();
  const live = ["--executable", process.execPath, "--live-session", join(path, "session")];
  await expect(parseOptions([...live, "--toolsets", "starter"])).rejects.toMatchObject({
    code: "UNKNOWN_TOOLSET",
    message: "Unknown toolset: starter",
  });
  const discover = ["--executable", process.execPath, "--live-discover"];
  await expect(parseOptions([...discover, "--toolsets", "sheet,starter"])).rejects.toMatchObject({
    code: "UNKNOWN_TOOLSET",
  });
});

test.each([
  "--folder",
  "--workspace",
  "--input-root",
  "--media-tools",
  "--shared-root",
  "--shared-write",
])("rejects detached grants with live attachment: %s", async (flag) => {
  const path = await workspace();
  await expect(
    parseOptions([
      "--executable",
      process.execPath,
      "--live-session",
      join(path, "session.json"),
      flag,
      path,
    ]),
  ).rejects.toThrow("cannot be combined");
});

test("live attachment requires an explicit executable and a single absolute session path", async () => {
  const path = await workspace();
  const session = join(path, "session.json");
  await expect(parseOptions(["--live-session", session])).rejects.toThrow("Usage:");
  const installed = await bareMachine();
  installed.env["GROUNDZERO_EXECUTABLE"] = process.execPath;
  await expect(parseOptions(["--live-session", session], installed)).rejects.toThrow(
    "Usage: groundzero-mcp --executable ABSOLUTE_FILE " +
      "(--live-session ABSOLUTE_SESSION_FILE | --live-discover)",
  );
  await expect(parseOptions(["--live-discover"], installed)).rejects.toThrow("Usage:");
  const prefix = ["--executable", process.execPath, "--live-session"];
  await expect(parseOptions([...prefix, "relative"])).rejects.toThrow("absolute");
  await expect(parseOptions([...prefix, ""])).rejects.toThrow("absolute");
  await expect(parseOptions([...prefix, session, "--live-session", session])).rejects.toThrow(
    "at most once",
  );
});

test("selects the starter view by default and accepts a distinct toolset list", async () => {
  const path = await workspace();
  const base = ["--executable", process.execPath, "--workspace", path];
  const defaults = await parseOptions(base);
  assert(!("liveSession" in defaults));
  expect(defaults.toolsets).toEqual(["starter"]);
  const chosen = await parseOptions([...base, "--toolsets", "audio,rigging"]);
  assert(!("liveSession" in chosen));
  expect(chosen.toolsets).toEqual(["audio", "rigging"]);
  const all = await parseOptions([...base, "--toolsets", "all"]);
  assert(!("liveSession" in all));
  expect(all.toolsets).toEqual(["all"]);
});

test.each(["", "audio,", "Audio", "audio,audio", "audio rigging", "../core"])(
  "rejects the toolset list %j",
  async (value) => {
    const path = await workspace();
    const args = ["--executable", process.execPath, "--workspace", path, "--toolsets", value];
    await expect(parseOptions(args)).rejects.toThrow("--toolsets");
  },
);

test("rejects repeated toolset lists", async () => {
  const path = await workspace();
  const base = ["--executable", process.execPath, "--workspace", path];
  await expect(
    parseOptions([...base, "--toolsets", "audio", "--toolsets", "rigging"]),
  ).rejects.toThrow("--toolsets");
});

test("grants explicit shared roots read-only unless a write role is named", async () => {
  const path = await workspace();
  const studio = await workspace();
  const library = await workspace();
  const options = await parseOptions([
    "--executable",
    process.execPath,
    "--workspace",
    path,
    "--shared-root",
    `studio_palettes=${studio}`,
    "--shared-root",
    `library=${library}`,
    "--shared-write",
    "library",
  ]);
  assert(!("liveSession" in options));
  expect(options.sharedRoots).toEqual([
    { role: "studio_palettes", path: studio, writable: false },
    { role: "library", path: library, writable: true },
  ]);
  expect(workerArguments(options)).toEqual([
    "--automation-worker",
    "--workspace",
    path,
    ...FULL_AUTHORITY,
    "--shared-root",
    `studio_palettes=${studio}`,
    "--shared-root",
    `library=${library}`,
    "--shared-write",
    "library",
  ]);
});

test("passes no shared roots unless they are granted", async () => {
  const path = await workspace();
  const options = await parseOptions(["--executable", process.execPath, "--workspace", path]);
  assert(!("liveSession" in options));
  expect(options.sharedRoots).toBeUndefined();
  expect(workerArguments(options)).toEqual([
    "--automation-worker",
    "--workspace",
    path,
    ...FULL_AUTHORITY,
  ]);
});

test("defaults to today's full authority and passes narrowed grants to the worker", async () => {
  const path = await workspace();
  const base = ["--executable", process.execPath, "--workspace", path];
  const defaults = await parseOptions(base);
  assert(!("liveSession" in defaults));
  expect(workerArguments(defaults)).toEqual([
    "--automation-worker",
    "--workspace",
    path,
    ...FULL_AUTHORITY,
  ]);
  const narrowed = await parseOptions([
    ...base,
    "--grants",
    "job,inspect",
    "--domains",
    "audio,core",
  ]);
  assert(!("liveSession" in narrowed));
  expect(workerArguments(narrowed)).toEqual([
    "--automation-worker",
    "--workspace",
    path,
    "--grants",
    "inspect,job",
    "--domains",
    "audio,core",
  ]);
});

test.each([
  ["--grants", ""],
  ["--grants", "draft"],
  ["--grants", "inspect,inspect"],
  ["--grants", "inspect,live"],
  ["--grants", "inspect,"],
  ["--domains", ""],
  ["--domains", "all,core"],
  ["--domains", "core,core"],
  ["--domains", "Audio"],
])("rejects %s %j", async (flag, value) => {
  const path = await workspace();
  const args = ["--executable", process.execPath, "--workspace", path, flag, value];
  await expect(parseOptions(args)).rejects.toThrow(flag);
});

test("refuses repeated grant options and grant options for the live editor", async () => {
  const path = await workspace();
  const base = ["--executable", process.execPath, "--workspace", path];
  for (const flag of ["--grants", "--domains"]) {
    const value = flag === "--grants" ? "inspect" : "core";
    await expect(parseOptions([...base, flag, value, flag, value])).rejects.toThrow(flag);
    const live = ["--executable", process.execPath, "--live-session", join(path, "session")];
    await expect(parseOptions([...live, flag, value])).rejects.toThrow("domains");
  }
});

test("options require granted toolsets", async () => {
  const path = await workspace();
  const base = ["--executable", process.execPath, "--workspace", path];
  await expect(parseOptions([...base, "--domains", "core", "--toolsets", "audio"])).rejects.toThrow(
    "--toolsets names toolsets outside --domains: audio",
  );
  const granted = await parseOptions([...base, "--domains", "audio", "--toolsets", "core,audio"]);
  assert(!("liveSession" in granted));
  expect(granted.toolsets).toEqual(["core", "audio"]);
  const all = await parseOptions([...base, "--domains", "core", "--toolsets", "all"]);
  assert(!("liveSession" in all));
  expect(all.toolsets).toEqual(["all"]);
});

test("rejects unsafe, overlapping and ambiguous shared root grants", async () => {
  const path = await workspace();
  const studio = await workspace();
  const inside = join(path, "inside");
  await mkdir(inside);
  directories.push(inside);
  const alias = join(path, "alias");
  await symlink(studio, alias, "dir");
  links.push(alias);
  const cases: [string[], string][] = [
    [["--shared-root", studio], "ROLE=ABSOLUTE_DIR"],
    [["--shared-root", `elsewhere=${studio}`], "ROLE=ABSOLUTE_DIR"],
    [["--shared-root", "library=relative"], "Invalid --shared-root library directory"],
    [["--shared-root", `library=${join(path, "missing")}`], "Invalid --shared-root library"],
    [["--shared-root", `library=${alias}`], "symlink"],
    [["--shared-root", `library=${studio}`, "--shared-root", `library=${studio}`], "at most once"],
    [["--shared-root", `library=${inside}`], "overlap"],
    [
      ["--shared-root", `library=${studio}`, "--shared-root", `studio_palettes=${studio}`],
      "overlap",
    ],
    [["--shared-write", "library"], "configured"],
    [
      [
        "--shared-root",
        `library=${studio}`,
        "--shared-write",
        "library",
        "--shared-write",
        "library",
      ],
      "configured",
    ],
  ];
  for (const [extra, message] of cases) {
    await expect(
      parseOptions(["--executable", process.execPath, "--workspace", path, ...extra]),
    ).rejects.toThrow(message);
  }
});

test("--strict-results selects strict result checks for tests", async () => {
  const options = await parseOptions([
    "--executable",
    process.execPath,
    "--workspace",
    await realpath(tmpdir()),
    "--strict-results",
  ]);
  expect(options.strictResults).toBe(true);
});

test.each([
  [["--workspace /work/animation"], "--workspace", "/work/animation"],
  [
    ["--executable", process.execPath, "--input-root  /work/reference "],
    "--input-root",
    "/work/reference",
  ],
  [["--toolsets audio,rigging"], "--toolsets", "audio,rigging"],
])("names a flag and its value joined in one argument %j", async (args, flag, value) => {
  const message =
    `is one argument, but ${flag} and its value must be separate array elements: ` +
    `${JSON.stringify(flag)}, ${JSON.stringify(value)}`;
  await expect(parseOptions(args)).rejects.toThrow(message);
});

test("leaves other unknown options and a value with spaces to the usual errors", async () => {
  await expect(parseOptions(["--bogus value"])).rejects.toThrow("Unknown option");
  const path = await workspace();
  await expect(
    parseOptions(["--executable", process.execPath, "--workspace", `${path} extra`]),
  ).rejects.toThrow("Invalid --workspace directory");
});

test("output roots are validated like shared roots", async () => {
  const path = await workspace();
  const renders = await workspace();
  const archive = await workspace();
  const options = await parseOptions([
    "--executable",
    process.execPath,
    "--workspace",
    path,
    "--output-root",
    `renders=${renders}`,
    "--output-root",
    `archive=${archive}`,
    "--output-modify",
    "archive",
  ]);
  assert(!("liveSession" in options));
  expect(options.outputRoots).toEqual([
    { name: "renders", path: renders, modify: false },
    { name: "archive", path: archive, modify: true },
  ]);
  expect(workerArguments(options).slice(-6)).toEqual([
    "--output-root",
    `renders=${renders}`,
    "--output-root",
    `archive=${archive}`,
    "--output-modify",
    "archive",
  ]);
  const inside = join(path, "inside");
  await mkdir(inside);
  directories.push(inside);
  const alias = join(renders, "alias");
  await symlink(archive, alias);
  links.push(alias);
  const base = ["--executable", process.execPath, "--workspace", path];
  const refused: [string[], string][] = [
    [["--output-root", renders], "NAME=ABSOLUTE_DIR"],
    [["--output-root", `workspace=${renders}`], "not workspace or input"],
    [["--output-root", `input=${renders}`], "not workspace or input"],
    [["--output-root", `Renders=${renders}`], "NAME=ABSOLUTE_DIR"],
    [["--output-root", "renders=relative"], "Invalid --output-root renders directory"],
    [["--output-root", `renders=${alias}`], "symlink"],
    [["--output-root", `renders=${inside}`], "overlap"],
    [["--output-root", `renders=${path}`], "overlap"],
    [["--output-root", `a=${renders}`, "--output-root", `b=${renders}`], "overlap"],
    [
      ["--output-root", `renders=${renders}`, "--output-root", `renders=${archive}`],
      "at most once",
    ],
    [["--output-modify", "renders"], "configured --output-root"],
    [["--input-root", renders, "--output-root", `renders=${renders}`], "overlap"],
  ];
  for (const [args, message] of refused) {
    await expect(parseOptions([...base, ...args])).rejects.toThrow(message);
  }
  const many = Array.from({ length: 9 }, (_, index) => ["--output-root", `r${index}=${renders}`]);
  await expect(parseOptions([...base, ...many.flat()])).rejects.toThrow("at most 8");
  await expect(
    parseOptions([
      "--executable",
      process.execPath,
      "--live-session",
      join(path, "session"),
      "--output-root",
      `renders=${renders}`,
    ]),
  ).rejects.toThrow("output-root");
});

test("a launch with only the application works in the default workspace and nowhere else", async () => {
  const machine = await bareMachine();
  machine.env["GROUNDZERO_EXECUTABLE"] = process.execPath;
  const launch = await resolveLaunch([], machine);
  assert(!("liveSession" in launch.options));
  expect(launch.application).toEqual({
    executable: await realpath(process.execPath),
    source: "environment",
  });
  expect(launch.workspace?.source).toBe("default");
  expect(launch.workspace?.created).toBe(true);
  expect(launch.options.workspace.startsWith(machine.home)).toBe(true);
  expect(launch.options.inputRoots).toEqual([]);
  expect(launch.options.outputRoots).toBeUndefined();
  expect(launch.options.sharedRoots).toBeUndefined();
  expect(launch.options.mediaToolsDirectory).toBeUndefined();
  expect(launch.options.toolsets).toEqual(["starter"]);
  expect(workerArguments(launch.options)).toEqual([
    "--automation-worker",
    "--workspace",
    launch.options.workspace,
    ...FULL_AUTHORITY,
  ]);
  const again = await resolveLaunch([], machine);
  expect(again.workspace).toEqual({ ...launch.workspace, created: false });
  const created: string[] = [];
  for (let path = launch.options.workspace; path !== machine.home; path = join(path, "..")) {
    created.push(path);
  }
  directories.push(...created.reverse());
});

/** An application folder with an executable, and its ffmpeg folder beside it when `media`. */
async function applicationWithMedia(
  media: boolean,
): Promise<{ executable: string; tools: string }> {
  const app = await workspace();
  const executable = join(app, "OpenToonz");
  await writeFile(executable, "fixture", { mode: 0o700 });
  files.push(executable);
  const tools = join(app, "ffmpeg");
  if (media) {
    await mkdir(tools);
    directories.push(tools);
    await mediaTools(tools);
  }
  return { executable, tools };
}

test("an application that carries ffmpeg and ffprobe gives its worker that folder by default", async () => {
  const machine = await bareMachine();
  const { executable, tools } = await applicationWithMedia(true);
  const args = ["--executable", executable, "--workspace", await workspace()];
  const launch = await resolveLaunch(args, machine);
  assert(!("liveSession" in launch.options));
  expect(launch.options.mediaToolsDirectory).toBe(tools);
  expect(launch.options.mediaToolsSha256).toBeUndefined();
  expect(workerArguments(launch.options)).toEqual(expect.arrayContaining(["--media-tools", tools]));
});

test("an application reached by a non-canonical path still gives its worker its ffmpeg", async () => {
  const machine = await bareMachine();
  const { executable, tools } = await applicationWithMedia(true);
  const canonical = await realpath(executable);
  const linked = canonical.startsWith("/private/") ? canonical.slice("/private".length) : undefined;
  if (linked === undefined) return;
  const args = ["--executable", linked, "--workspace", await workspace()];
  const launch = await resolveLaunch(args, machine);
  assert(!("liveSession" in launch.options));
  expect(launch.options.mediaToolsDirectory).toBe(await realpath(tools));
});

test("--media-tools replaces the application's own ffmpeg and a digest alone is refused", async () => {
  const machine = await bareMachine();
  const { executable } = await applicationWithMedia(true);
  const other = await workspace();
  await mediaTools(other);
  const base = ["--executable", executable, "--workspace", await workspace()];
  const launch = await resolveLaunch([...base, "--media-tools", other], machine);
  assert(!("liveSession" in launch.options));
  expect(launch.options.mediaToolsDirectory).toBe(other);
  const digest = "a".repeat(64);
  await expect(
    resolveLaunch([...base, "--media-tools-sha256", `ffmpeg=${digest},ffprobe=${digest}`], machine),
  ).rejects.toThrow("--media-tools-sha256 requires --media-tools");
});

test("an application with no ffmpeg folder, or only a file of that name, has no movie tools", async () => {
  const machine = await bareMachine();
  const { executable } = await applicationWithMedia(false);
  const base = ["--executable", executable, "--workspace", await workspace()];
  const bare = await resolveLaunch(base, machine);
  assert(!("liveSession" in bare.options));
  expect(bare.options.mediaToolsDirectory).toBeUndefined();
  const file = join(join(executable, ".."), "ffmpeg");
  await writeFile(file, "a program, as a package manager keeps it beside node", { mode: 0o700 });
  files.push(file);
  const beside = await resolveLaunch(base, machine);
  assert(!("liveSession" in beside.options));
  expect(beside.options.mediaToolsDirectory).toBeUndefined();
});

test("an application whose ffmpeg folder lacks ffprobe is a damaged install the message names", async () => {
  const machine = await bareMachine();
  const { executable, tools } = await applicationWithMedia(true);
  await unlink(mediaTool(tools, "ffprobe"));
  files.splice(files.indexOf(mediaTool(tools, "ffprobe")), 1);
  await expect(
    resolveLaunch(["--executable", executable, "--workspace", await workspace()], machine),
  ).rejects.toThrow(
    /ffmpeg folder installed with GroundZero is unusable.*reinstall.*--media-tools/su,
  );
});

test("--folder names the workspace a person keeps their artwork and renders in", async () => {
  const machine = await bareMachine();
  const folder = join(machine.home, "Shot");
  await mkdir(folder);
  directories.push(folder);
  const args = ["--executable", process.execPath, "--folder", folder];
  const launch = await resolveLaunch(args, machine);
  expect(launch.workspace).toEqual({ path: folder, source: "folder", created: false });
  expect(launch.options).toMatchObject({ workspace: folder, inputRoots: [] });
  await expect(parseOptions([...args, "--workspace", folder], machine)).rejects.toThrow(
    "Give --folder or --workspace, not both",
  );
  await expect(parseOptions([...args, "--folder", folder], machine)).rejects.toThrow(
    "Specify --folder at most once",
  );
  await expect(
    parseOptions(["--executable", process.execPath, "--folder", "relative"], machine),
  ).rejects.toThrow("Invalid --folder directory: Directory must be absolute");
});

test.each(["--folder", "--workspace"])(
  "%s never grants the home folder, a folder holding it or a root",
  async (flag) => {
    const machine = await bareMachine();
    const parent = join(machine.home, "..");
    for (const path of [machine.home, await realpath(parent), "/"]) {
      await expect(
        parseOptions(["--executable", process.execPath, flag, path], machine),
      ).rejects.toThrow(`Invalid ${flag} directory: ${path} is a drive root, your home folder`);
    }
  },
);

test("a refused launch creates no default workspace", async () => {
  const machine = await bareMachine();
  machine.env["GROUNDZERO_EXECUTABLE"] = process.execPath;
  await expect(parseOptions(["--toolsets", "Bad"], machine)).rejects.toThrow("--toolsets");
  await expect(parseOptions(["--grants", "draft"], machine)).rejects.toThrow("inspect");
  await expect(lstat(join(machine.home, "Library"))).rejects.toThrow("ENOENT");
  await expect(lstat(join(machine.home, ".local"))).rejects.toThrow("ENOENT");
});

test("a Windows directory matches its real path in any case and separator, never a short name", () => {
  expect(sameSpelling("C:\\Work\\Shots", "c:\\work\\shots", "win32")).toBe(true);
  expect(sameSpelling("C:\\Work\\Shots", "C:/Work/Shots", "win32")).toBe(true);
  expect(sameSpelling("C:\\Users\\runneradmin\\Temp", "C:\\Users\\RUNNER~1\\Temp", "win32")).toBe(
    false,
  );
  expect(sameSpelling("D:\\Real\\Shots", "C:\\Linked\\Shots", "win32")).toBe(false);
});

test("elsewhere a directory matches its real path only letter for letter", () => {
  expect(sameSpelling("/work/Shots", "/work/Shots", "linux")).toBe(true);
  expect(sameSpelling("/work/Shots", "/work/shots", "linux")).toBe(false);
  expect(sameSpelling("/private/var/work", "/var/work", "darwin")).toBe(false);
});
