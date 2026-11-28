import { createHash } from "node:crypto";
import {
  chmod,
  mkdir,
  mkdtemp,
  readFile,
  readdir,
  realpath,
  rm,
  stat,
  symlink,
  writeFile,
} from "node:fs/promises";
import { tmpdir } from "node:os";
import path, { join } from "node:path";
import { fileURLToPath } from "node:url";
import { afterEach, expect, test } from "vitest";
import { LOG_TAIL_BYTES, newEvidence, splitBundleArguments, writeBundle } from "#mcp/bundle";
import type { BundleFile, BundleManifest, Evidence } from "#mcp/bundle";
import { DiagnosticLog, FAILURE_LOG, logDirectory } from "#mcp/diagnostic-log";
import { runDoctor } from "#mcp/doctor";
import type { LaunchEnvironment } from "#mcp/locate";
import { REDACTION_RULES, baseRedactor } from "#mcp/redact";

const fixture = (await import(new URL("../fixtures/fake-native.mjs", import.meta.url).href)) as {
  fakeNativeExecutable: () => Promise<{ directory: string; executable: string }>;
};
const cli = fileURLToPath(new URL("../dist/cli.js", import.meta.url));
const posix = test.skipIf(process.platform === "win32");

// Planted where a secret or a private place could leak: environment variables, folder and file
// names, launch arguments, worker output, runtime reports and the logs of other versions.
const TOKEN = "ab12cd34".repeat(8);
const FARM_SECRET = "gzq-farm-secret-sentinel-4f9c2e71";
const API_KEY = "sk-ant-api03-GZQsentinelKEY0123456789abcd";
const EMAIL = "gzq.sentinel@example.org";
const HOME_NAME = "gzq-sentinel-home";
const DIGEST = "9f".repeat(32);
const SENTINELS = [TOKEN, FARM_SECRET, API_KEY, "GZQsentinelKEY", EMAIL, "gzq.sentinel", HOME_NAME];

const scratch: string[] = [];

afterEach(async () => {
  for (const directory of scratch.splice(0)) await rm(directory, { recursive: true, force: true });
});

async function machine() {
  const base = await realpath(await mkdtemp(join(tmpdir(), "groundzero-bundle-")));
  scratch.push(base);
  const home = join(base, HOME_NAME);
  await mkdir(home);
  return { base, home };
}

async function files(root: string, below = ""): Promise<string[]> {
  const found: string[] = [];
  for (const entry of await readdir(join(root, below), { withFileTypes: true })) {
    const relative = path.posix.join(below.replaceAll("\\", "/"), entry.name);
    if (entry.isDirectory()) found.push(...(await files(root, relative)));
    else found.push(relative);
  }
  return found.sort();
}

async function everyByte(root: string): Promise<string> {
  const parts: string[] = [];
  for (const file of await files(root)) parts.push(await readFile(join(root, file), "utf8"));
  return parts.join("\n");
}

function expectNoSentinel(text: string): void {
  for (const sentinel of SENTINELS)
    expect(text, `the bundle holds ${sentinel}`).not.toContain(sentinel);
}

async function readManifest(bundle: string): Promise<BundleManifest> {
  return JSON.parse(await readFile(join(bundle, "manifest.json"), "utf8")) as BundleManifest;
}

async function expectManifestListsEverything(bundle: string): Promise<BundleFile[]> {
  const manifest = await readManifest(bundle);
  const listed = manifest.files.map((file) => file.path).sort();
  expect(listed).toEqual((await files(bundle)).filter((file) => file !== "manifest.json"));
  for (const file of manifest.files) {
    const data = await readFile(join(bundle, file.path));
    expect(data.length, file.path).toBe(file.bytes);
    expect(createHash("sha256").update(data).digest("hex"), file.path).toBe(file.sha256);
  }
  return manifest.files;
}

function environmentFor(base: string, home: string): LaunchEnvironment {
  const install = join(base, "install", "GroundZero.app", "Contents", "Resources", "mcp");
  return {
    env: {
      HOME: home,
      GZQ_FARM_SECRET: FARM_SECRET,
      ANTHROPIC_API_KEY: API_KEY,
      GROUNDZERO_LIVE_TOKEN: TOKEN,
      GROUNDZERO_EXECUTABLE: join(home, "GroundZero.app"),
    },
    platform: process.platform,
    home,
    adapterFile: join(install, "dist", "cli.js"),
  };
}

function plantedEvidence(base: string, home: string, environment: LaunchEnvironment): Evidence {
  const workspace = join(home, "Shots", `film-${EMAIL}`);
  const executable = join(home, "GroundZero.app", "Contents", "MacOS", "GroundZero");
  const media = join(home, "bin");
  const args = [
    "--folder",
    workspace,
    "--media-tools",
    media,
    "--media-tools-sha256",
    `ffmpeg=${TOKEN}`,
  ];
  const evidence = newEvidence(args, true);
  evidence.report = [
    "GroundZero MCP doctor",
    `  ok    Workspace    ${workspace} (named by --folder)`,
    `  FAIL  Worker       farm secret: ${FARM_SECRET} token=${TOKEN} ${EMAIL} ${home}/x`,
    `  ok    Release      GroundZero 1.2.3, build digest ${DIGEST}`,
  ];
  evidence.launch = {
    options: {
      executable,
      workspace,
      inputRoots: [join(home, "Input")],
      mediaToolsDirectory: media,
      mediaToolsSha256: `ffmpeg=${TOKEN}`,
      sharedRoots: [{ role: "library", path: join(home, "Lib"), writable: false }],
      outputRoots: [{ name: "renders", path: join(home, "Out"), modify: true }],
      grants: ["inspect", "draft"],
      domains: ["all"],
      toolsets: ["core"],
      strictResults: false,
    },
    application: { executable, source: "flag" },
    workspace: { path: workspace, source: "folder", created: false },
  };
  evidence.release = {
    release: { version: "1.2.3", buildDigest: DIGEST, protocolVersion: 6, adapterVersion: "1.2.3" },
    releaseFile: join(
      base,
      "install",
      "GroundZero.app",
      "Contents",
      "Resources",
      "mcp",
      "release.json",
    ),
    adapterFile: environment.adapterFile,
    executable,
  };
  evidence.worker = { build: { version: "1.2.3", build_digest: DIGEST }, note: `contact ${EMAIL}` };
  evidence.runtime = {
    media: { file: join(media, "ffmpeg"), token: TOKEN, versionLine: `ffmpeg api_key=${API_KEY}` },
    platform: { os: "macos" },
  };
  evidence.serverStderr = `native said farm secret: ${FARM_SECRET}\n${join(home, "x")}`;
  return evidence;
}

async function plantLogs(
  environment: LaunchEnvironment,
  base: string,
  evidence: Evidence,
): Promise<string> {
  // The adapter's logs are where the session that is bundled keeps them (its named folder).
  const directory = logDirectory(environment, evidence.launch?.workspace);
  const log = DiagnosticLog.open(directory, baseRedactor(environment));
  log.event("session.start", { mode: "detached" });
  log.event("stderr", { source: "worker", line: `farm secret: ${FARM_SECRET} ${EMAIL}` });
  log.failure("worker.lost", { cause: "worker_exit" });
  log.close();
  // A log an older or other version wrote, with the secrets still in it.
  const old = `{"t":"2025-01-01T00:00:00.000Z","event":"stderr","line":"${TOKEN} ${EMAIL} ${API_KEY}"}\n`;
  await writeFile(join(directory, "session-20250101-000000000-1.log"), old);
  const editor = join(base, "editor");
  await mkdir(editor);
  const line = `2026-11-27T12:00:00.000Z [info] [Qt] opened ${environment.home}/a.tnz ${EMAIL} token=${TOKEN}\n`;
  await writeFile(
    join(editor, "diagnostics.log"),
    line.repeat(Math.ceil((LOG_TAIL_BYTES * 2.5) / line.length)),
  );
  await writeFile(join(editor, "diagnostics.1.log"), line);
  await writeFile(join(editor, "core.12345"), `a core file with ${FARM_SECRET}`);
  await writeFile(join(editor, "crash.dmp"), `a dump with ${FARM_SECRET}`);
  await writeFile(join(editor, "notes.txt"), `notes with ${FARM_SECRET}`);
  return editor;
}

test("the bundle holds the bounded logs, versions, runtime and settings, and none of what was planted", async () => {
  const { base, home } = await machine();
  const environment = environmentFor(base, home);
  const evidence = plantedEvidence(base, home, environment);
  const editor = await plantLogs(environment, base, evidence);
  const bundle = join(base, "out");
  const manifest = await writeBundle(
    { directory: bundle, editorLogs: editor },
    evidence,
    environment,
  );

  expectNoSentinel(await everyByte(bundle));
  const listed = await expectManifestListsEverything(bundle);
  expect(manifest.files).toEqual(listed);
  expect(listed.map((file) => file.path)).toEqual(
    expect.arrayContaining([
      "doctor.txt",
      "versions.json",
      "settings.json",
      "runtime.json",
      "server-stderr.txt",
      `logs/adapter/${FAILURE_LOG}`,
      "logs/adapter/session-20250101-000000000-1.log",
      "logs/editor/diagnostics.log",
      "logs/editor/diagnostics.1.log",
    ]),
  );
  const names = await files(bundle);
  expect(names.filter((name) => /core|\.dmp|notes/u.test(name))).toEqual([]);
  const editorLog = listed.find(
    (file) => file.path === "logs/editor/diagnostics.log",
  ) as BundleFile;
  expect(editorLog.bytes).toBeLessThanOrEqual(LOG_TAIL_BYTES);
  expect(editorLog.original_bytes).toBeGreaterThan(LOG_TAIL_BYTES);

  const doctor = await readFile(join(bundle, "doctor.txt"), "utf8");
  expect(doctor).toContain("[workspace]");
  expect(doctor).toContain("[secret]");
  expect(doctor).toContain("[email]");
  expect(doctor).toContain(`build digest ${DIGEST}`);
  const versions = JSON.parse(await readFile(join(bundle, "versions.json"), "utf8")) as {
    release: Record<string, unknown>;
  };
  expect(versions.release).toMatchObject({ version: "1.2.3", build_digest: DIGEST });
});

test("the settings name what was granted and no path, secret or variable value", async () => {
  const { base, home } = await machine();
  const environment = environmentFor(base, home);
  const bundle = join(base, "out");
  await writeBundle({ directory: bundle }, plantedEvidence(base, home, environment), environment);
  const settings = JSON.parse(await readFile(join(bundle, "settings.json"), "utf8")) as Record<
    string,
    unknown
  >;
  expect(settings["launch"]).toMatchObject({
    mode: "detached",
    grants: ["inspect", "draft"],
    input_roots: 1,
    media_tools: { configured: true, digests_pinned: true },
    shared_roots: [{ role: "library", writable: false }],
    output_roots: [{ name: "renders", modify: true }],
  });
  expect(settings["groundzero_variables_set"]).toEqual([
    "GROUNDZERO_EXECUTABLE",
    "GROUNDZERO_LIVE_TOKEN",
  ]);
  const text = JSON.stringify(settings);
  expect(text).not.toContain(home);
  expectNoSentinel(text);
});

test("the manifest says what it leaves out and which rules every line passed", async () => {
  const { base, home } = await machine();
  const environment = environmentFor(base, home);
  const bundle = join(base, "out");
  await writeBundle({ directory: bundle }, plantedEvidence(base, home, environment), environment);
  const manifest = JSON.parse(await readFile(join(bundle, "manifest.json"), "utf8")) as {
    redaction: { rules: string[] };
    left_out: string[];
    logs: Record<string, string>;
  };
  expect(manifest.redaction.rules).toEqual([...REDACTION_RULES]);
  expect(manifest.left_out.join("\n")).toMatch(/crash dumps, core files and memory images/u);
  expect(manifest.left_out.join("\n")).toMatch(/workspace journal/u);
  expect(manifest.logs["editor"]).toMatch(/not requested/u);
});

test("a bundle without any evidence still says why the runtime is missing", async () => {
  const { base, home } = await machine();
  const environment = environmentFor(base, home);
  const bundle = join(base, "out");
  await writeBundle({ directory: bundle }, newEvidence([], true), environment);
  const runtime = JSON.parse(await readFile(join(bundle, "runtime.json"), "utf8")) as Record<
    string,
    unknown
  >;
  expect(runtime).toEqual({ unavailable: "the server did not start" });
  const names = await files(bundle);
  expect(names).toEqual([
    "doctor.txt",
    "manifest.json",
    "runtime.json",
    "server-stderr.txt",
    "settings.json",
    "versions.json",
  ]);
});

test("a bundle is never written over anything and needs its parent folder", async () => {
  const { base, home } = await machine();
  const environment = environmentFor(base, home);
  const taken = join(base, "taken");
  await mkdir(taken);
  await writeFile(join(taken, "keep"), "kept");
  await expect(
    writeBundle({ directory: taken }, newEvidence([], true), environment),
  ).rejects.toThrow(/already exists/u);
  expect(await readFile(join(taken, "keep"), "utf8")).toBe("kept");
  const orphan = join(base, "missing", "bundle");
  await expect(
    writeBundle({ directory: orphan }, newEvidence([], true), environment),
  ).rejects.toThrow(/does not exist/u);
});

test("an editor log folder that cannot be read stops the bundle before it is made", async () => {
  const { base, home } = await machine();
  const environment = environmentFor(base, home);
  const bundle = join(base, "out");
  await expect(
    writeBundle(
      { directory: bundle, editorLogs: join(base, "no-such-folder") },
      newEvidence([], true),
      environment,
    ),
  ).rejects.toThrow();
  await expect(stat(bundle)).rejects.toThrow();
});

posix(
  "only the editor's own log names are taken, and a link in their place is not followed",
  async () => {
    const { base, home } = await machine();
    const environment = environmentFor(base, home);
    const editor = join(base, "editor");
    await mkdir(editor);
    const outside = join(base, "outside.txt");
    await writeFile(outside, `outside ${FARM_SECRET}`);
    await symlink(outside, join(editor, "diagnostics.2.log"));
    await writeFile(join(editor, "diagnostics.log"), "one line\n");
    const bundle = join(base, "out");
    await writeBundle(
      { directory: bundle, editorLogs: editor },
      newEvidence([], true),
      environment,
    );
    expect((await files(bundle)).filter((name) => name.startsWith("logs/editor/"))).toEqual([
      "logs/editor/diagnostics.log",
    ]);
    expectNoSentinel(await everyByte(bundle));
  },
);

posix("a bundle that cannot be finished is removed, not left looking whole", async () => {
  if (process.getuid?.() === 0) return;
  const { base, home } = await machine();
  const environment = environmentFor(base, home);
  const editor = join(base, "editor");
  await mkdir(editor);
  const unreadable = join(editor, "diagnostics.log");
  await writeFile(unreadable, "secret line\n");
  await chmod(unreadable, 0o000);
  const bundle = join(base, "out");
  await expect(
    writeBundle({ directory: bundle, editorLogs: editor }, newEvidence([], true), environment),
  ).rejects.toThrow();
  await expect(stat(bundle)).rejects.toThrow();
});

test("splits the bundle's arguments from the launch arguments", () => {
  expect(
    splitBundleArguments(["--folder", "/x", "--bundle", "/b", "--editor-logs=/e"], "/c"),
  ).toEqual({
    launch: ["--folder", "/x"],
    request: { directory: path.resolve("/b"), editorLogs: path.resolve("/e") },
  });
  expect(splitBundleArguments(["--bundle=out"], "/work")).toEqual({
    launch: [],
    request: { directory: path.resolve("/work", "out") },
  });
  expect(splitBundleArguments(["--folder", "/x"])).toEqual({ launch: ["--folder", "/x"] });
});

test.each([
  [["--bundle"], /--bundle needs a value/u],
  [["--bundle", "--folder", "/x"], /--bundle needs a value/u],
  [["--bundle", "/b", "--editor-logs"], /--editor-logs needs a value/u],
  [["--editor-logs", "/e"], /only goes with --bundle/u],
])("refuses the arguments %j", (args, message) => {
  expect(() => splitBundleArguments(args)).toThrow(message);
});

async function doctor(args: string[], environment: LaunchEnvironment) {
  const lines: string[] = [];
  const code = await runDoctor(args, (line) => lines.push(line), environment);
  return { code, text: lines.join("\n") };
}

posix(
  "doctor writes a bundle only when asked, and nothing planted reaches it or the adapter's logs",
  async () => {
    const { base, home } = await machine();
    const { directory, executable } = await fixture.fakeNativeExecutable();
    scratch.push(directory);
    const wrapper = join(directory, "noisy-native");
    const noise =
      `worker note: token=${TOKEN} farm secret: ${FARM_SECRET} key ${API_KEY} ` +
      `mail ${EMAIL} at ${home}/Library/x`;
    await writeFile(wrapper, `#!/bin/sh\necho "${noise}" >&2\nexec '${executable}' "$@"\n`, {
      mode: 0o755,
    });
    const folder = join(base, `Shots-${EMAIL}`);
    await mkdir(folder);
    const env = {
      ...process.env,
      HOME: home,
      USERPROFILE: home,
      LOCALAPPDATA: join(home, "AppData", "Local"),
      XDG_DATA_HOME: join(home, ".local", "share"),
      GROUNDZERO_EXECUTABLE: wrapper,
      GZQ_FARM_SECRET: FARM_SECRET,
      ANTHROPIC_API_KEY: API_KEY,
      GROUNDZERO_LIVE_TOKEN: TOKEN,
    };
    const environment: LaunchEnvironment = {
      env,
      platform: process.platform,
      home,
      adapterFile: cli,
    };
    const bundle = join(base, "out", "bundle");
    await mkdir(join(base, "out"));

    const plain = await doctor(["--folder", folder], environment);
    expect(plain.text).not.toContain("Bundle:");
    await expect(stat(bundle)).rejects.toThrow();

    const asked = await doctor(["--folder", folder, "--bundle", bundle], environment);
    expect(asked.text).toContain(`Bundle: ${bundle}`);
    expect(asked.text).not.toContain("FAIL  Bundle");
    expect(asked.text).not.toMatch(/mcp add .*--bundle/u);

    await expectManifestListsEverything(bundle);
    expectNoSentinel(await everyByte(bundle));
    expectNoSentinel(await everyByte(home));
    // A session that names its folder keeps its adapter log in that folder, not in the home.
    expectNoSentinel(await everyByte(join(folder, ".groundzero-logs")));
    const names = await files(bundle);
    expect(names).toEqual(
      expect.arrayContaining(["doctor.txt", "runtime.json", "server-stderr.txt", "settings.json"]),
    );
    const sessions = names.filter((name) => name.startsWith("logs/adapter/session-"));
    expect(sessions.length).toBeGreaterThan(0);
    const relayed = (
      await Promise.all(sessions.map((name) => readFile(join(bundle, name), "utf8")))
    )
      .filter((text) => text.includes("worker note:"))
      .join("\n");
    expect(relayed).toContain("token=[secret]");
    expect(relayed).toContain("[email]");
    expect(relayed).toContain("[home]/Library/x");
    expect(await readFile(join(bundle, "doctor.txt"), "utf8")).toContain("[workspace]");

    const again = await doctor(["--folder", folder, "--bundle", bundle], environment);
    expect(again.code).toBe(1);
    expect(again.text).toMatch(/FAIL {2}Bundle {7}.*already exists/u);
  },
  60_000,
);

test("doctor refuses bundle arguments it cannot use, with the usage", async () => {
  const { base, home } = await machine();
  const environment: LaunchEnvironment = {
    env: {},
    platform: process.platform,
    home,
    adapterFile: cli,
  };
  const missing = await doctor(["--bundle"], environment);
  expect(missing.code).toBe(1);
  expect(missing.text).toMatch(
    /FAIL {2}Setup {8}--bundle needs a value\. Usage: doctor --bundle FOLDER/u,
  );
  const alone = await doctor(["--editor-logs", join(base, "e")], environment);
  expect(alone.code).toBe(1);
  expect(alone.text).toContain("--editor-logs only goes with --bundle");
});
