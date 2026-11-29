import { mkdir, mkdtemp, realpath, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import { afterEach, expect, test } from "vitest";
import {
  applicationExecutable,
  bundledCandidates,
  installedCandidates,
  installedMediaTools,
  locateApplication,
} from "#mcp/locate";
import type { LaunchEnvironment } from "#mcp/locate";

const posix = test.skipIf(process.platform === "win32");
const scratch: string[] = [];

afterEach(async () => {
  for (const directory of scratch.splice(0)) await rm(directory, { recursive: true, force: true });
});

async function folder(): Promise<string> {
  const path = await realpath(await mkdtemp(join(tmpdir(), "groundzero-locate-")));
  scratch.push(path);
  return path;
}

function machine(home: string, platform: NodeJS.Platform = "darwin"): LaunchEnvironment {
  return { env: {}, platform, home, adapterFile: join(home, "adapter", "dist", "cli.js") };
}

/** A macOS bundle whose Info.plist names its executable, as the packaged application has. */
async function bundle(parent: string, name = "GroundZero.app", plist = true): Promise<string> {
  const path = join(parent, name);
  await mkdir(join(path, "Contents", "MacOS"), { recursive: true });
  await writeFile(join(path, "Contents", "MacOS", "OpenToonz"), "#!/bin/sh\n", { mode: 0o755 });
  const info = plist
    ? "<plist><dict>\n<key>CFBundleExecutable</key>\n<string>OpenToonz</string>\n</dict></plist>"
    : "bplist00";
  await writeFile(join(path, "Contents", "Info.plist"), info);
  return path;
}

test("install locations per platform", () => {
  expect(installedCandidates(machine("/Users/ann"))).toEqual([
    "/Applications/GroundZero.app",
    "/Users/ann/Applications/GroundZero.app",
  ]);
  const windows = machine("C:\\Users\\ann", "win32");
  windows.env = { ProgramFiles: "C:\\Program Files", LOCALAPPDATA: "C:\\Users\\ann\\AppData\\L" };
  expect(installedCandidates(windows)).toEqual([
    "C:\\Program Files\\GroundZero\\GroundZero.exe",
    "C:\\Program Files\\GroundZero\\OpenToonz.exe",
    "C:\\Users\\ann\\AppData\\L\\Programs\\GroundZero\\GroundZero.exe",
    "C:\\Users\\ann\\AppData\\L\\Programs\\GroundZero\\OpenToonz.exe",
  ]);
  expect(installedCandidates(machine("/home/ann", "linux"))).toEqual([
    "/opt/groundzero/bin/GroundZero",
    "/opt/groundzero/bin/OpenToonz",
  ]);
});

test("the ffmpeg folder of an installed application, per platform", () => {
  const bundleExecutable = "/Apps/GroundZero.app/Contents/MacOS/OpenToonz";
  expect(installedMediaTools(bundleExecutable, "darwin")).toBe(
    "/Apps/GroundZero.app/Contents/Resources/ffmpeg",
  );
  expect(
    installedMediaTools("/Volumes/Ünï Disk/GroundZero 2.app/Contents/MacOS/OpenToonz", "darwin"),
  ).toBe("/Volumes/Ünï Disk/GroundZero 2.app/Contents/Resources/ffmpeg");
  // A bare executable on macOS, and the other platforms, keep it beside the executable.
  expect(installedMediaTools("/build/OpenToonz", "darwin")).toBe("/build/ffmpeg");
  expect(installedMediaTools(bundleExecutable, "linux")).toBe(
    "/Apps/GroundZero.app/Contents/MacOS/ffmpeg",
  );
  expect(installedMediaTools("/opt/gz/GroundZero", "linux")).toBe("/opt/gz/ffmpeg");
  expect(installedMediaTools("D:\\GZ\\OpenToonz.exe", "win32")).toBe("D:\\GZ\\ffmpeg");
});

test("an adapter carried by the application finds that application", () => {
  const mac = machine("/Users/ann");
  mac.adapterFile = "/Apps/GroundZero.app/Contents/Resources/mcp/dist/cli.js";
  expect(bundledCandidates(mac)).toEqual(["/Apps/GroundZero.app"]);
  mac.adapterFile = "/src/groundzero/tools/mcp/dist/cli.js";
  expect(bundledCandidates(mac)).toEqual([]);
  const linux = machine("/home/ann", "linux");
  linux.adapterFile = "/opt/gz/mcp/dist/cli.js";
  expect(bundledCandidates(linux)).toEqual(["/opt/gz/GroundZero", "/opt/gz/OpenToonz"]);
  const windows = machine("C:\\Users\\ann", "win32");
  windows.adapterFile = "D:\\GZ\\mcp\\dist\\cli.js";
  expect(bundledCandidates(windows)).toEqual(["D:\\GZ\\GroundZero.exe", "D:\\GZ\\OpenToonz.exe"]);
});

test("an adapter in a folder with spaces and Unicode still finds the application carrying it", () => {
  const mac = machine("/Users/ann");
  mac.adapterFile =
    "/Volumes/Ünï Disk/動画 Apps/GroundZero 2.app/Contents/Resources/mcp/dist/cli.js";
  expect(bundledCandidates(mac)).toEqual(["/Volumes/Ünï Disk/動画 Apps/GroundZero 2.app"]);
  const windows = machine("C:\\Users\\ann", "win32");
  windows.adapterFile = "D:\\Program Files\\Ünï 動画\\GroundZero\\mcp\\dist\\cli.js";
  expect(bundledCandidates(windows)).toEqual([
    "D:\\Program Files\\Ünï 動画\\GroundZero\\GroundZero.exe",
    "D:\\Program Files\\Ünï 動画\\GroundZero\\OpenToonz.exe",
  ]);
  windows.adapterFile = "\\\\server\\share dir\\GroundZero\\mcp\\dist\\cli.js";
  expect(bundledCandidates(windows)).toEqual([
    "\\\\server\\share dir\\GroundZero\\GroundZero.exe",
    "\\\\server\\share dir\\GroundZero\\OpenToonz.exe",
  ]);
});

posix(
  "the adapter's own path survives a file URL with spaces, Unicode and reserved characters",
  () => {
    for (const folder of ["/a b/Ünï 動画", "/100% sure/#1 take?", "/plain"]) {
      const module = pathToFileURL(`${folder}/mcp/dist/locate.js`);
      expect(fileURLToPath(new URL("./cli.js", module))).toBe(`${folder}/mcp/dist/cli.js`);
    }
  },
);

posix(
  "a bundle in a folder with spaces and Unicode is found as the carrying application",
  async () => {
    const home = await folder();
    const carrying = await bundle(join(home, "Ünï Disk", "動画 Apps"), "GroundZero 2.app");
    const environment = machine(home);
    environment.adapterFile = join(carrying, "Contents", "Resources", "mcp", "dist", "cli.js");
    expect(await locateApplication(undefined, environment)).toEqual({
      executable: join(carrying, "Contents", "MacOS", "OpenToonz"),
      source: "bundled",
    });
  },
);

posix("a bundle resolves to the executable its Info.plist names", async () => {
  const parent = await folder();
  const app = await bundle(parent);
  const executable = join(app, "Contents", "MacOS", "OpenToonz");
  expect(await applicationExecutable(app)).toBe(executable);
  expect(await applicationExecutable(executable)).toBe(executable);
  const binary = await bundle(parent, "Binary.app", false);
  await expect(applicationExecutable(binary)).rejects.toThrow(
    "does not name its executable in XML; give the file inside Contents/MacOS instead",
  );
  await writeFile(join(parent, "plain"), "data", { mode: 0o644 });
  await expect(applicationExecutable(join(parent, "plain"))).rejects.toThrow("is not executable");
  await expect(applicationExecutable(parent)).rejects.toThrow("is not a regular file");
  await expect(applicationExecutable(join(parent, "missing"))).rejects.toThrow("does not exist");
});

posix("the flag, then the variable, then the carrying application, then installs", async () => {
  const home = await folder();
  const darwin = machine(home);
  const installed = await bundle(join(home, "Applications"));
  const executable = join(installed, "Contents", "MacOS", "OpenToonz");
  expect(await locateApplication(undefined, darwin)).toEqual({ executable, source: "installed" });
  const carrying = await bundle(join(home, "Carrying"));
  darwin.adapterFile = join(carrying, "Contents", "Resources", "mcp", "dist", "cli.js");
  expect(await locateApplication(undefined, darwin)).toEqual({
    executable: join(carrying, "Contents", "MacOS", "OpenToonz"),
    source: "bundled",
  });
  darwin.env["GROUNDZERO_EXECUTABLE"] = installed;
  expect(await locateApplication(undefined, darwin)).toEqual({ executable, source: "environment" });
  expect(await locateApplication(process.execPath, darwin)).toEqual({
    executable: await realpath(process.execPath),
    source: "flag",
  });
});

posix("a named application that does not work is an error, never skipped", async () => {
  const home = await folder();
  await bundle(join(home, "Applications"));
  const darwin = machine(home);
  darwin.env["GROUNDZERO_EXECUTABLE"] = join(home, "Gone.app");
  await expect(locateApplication(undefined, darwin)).rejects.toThrow(
    `GROUNDZERO_EXECUTABLE names no usable application: ${join(home, "Gone.app")} does not ` +
      "exist. Correct GROUNDZERO_EXECUTABLE or unset it.",
  );
  await expect(locateApplication("relative/app", darwin)).rejects.toThrow(
    "--executable names no usable application: relative/app is not an absolute path",
  );
  darwin.env = {};
  await writeFile(join(home, "Applications", "GroundZero.app", "Contents", "Info.plist"), "");
  await expect(locateApplication(undefined, darwin)).rejects.toThrow(
    `Repair or remove ${join(home, "Applications", "GroundZero.app")}`,
  );
});

test("nothing found names every place searched and what to set", async () => {
  const home = await folder();
  const linux = machine(home, "linux");
  linux.env["GROUNDZERO_EXECUTABLE"] = "";
  const error = await locateApplication(undefined, linux).catch((caught: unknown) => caught);
  expect(error).toBeInstanceOf(Error);
  expect((error as Error).message).toBe(
    "GroundZero application not found. Looked in:\n" +
      "  GROUNDZERO_EXECUTABLE (not set)\n" +
      "  /opt/groundzero/bin/GroundZero\n" +
      "  /opt/groundzero/bin/OpenToonz\n" +
      "Fix: install GroundZero in one of those places, set GROUNDZERO_EXECUTABLE to the " +
      "application (the .app bundle on macOS, otherwise the GroundZero executable), or pass " +
      "--executable ABSOLUTE_PATH.",
  );
});
