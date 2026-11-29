import { constants } from "node:fs";
import { access, lstat, readFile, realpath, stat } from "node:fs/promises";
import { homedir } from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

/** The environment variable that names the GroundZero application. */
export const EXECUTABLE_VARIABLE = "GROUNDZERO_EXECUTABLE";
/** Executable names an installed GroundZero may carry, newest first. */
const EXECUTABLE_NAMES = ["GroundZero", "OpenToonz"];

/** What the launch defaults depend on, so tests can stand in for the machine. */
export interface LaunchEnvironment {
  env: Record<string, string | undefined>;
  platform: NodeJS.Platform;
  home: string;
  /** The adapter's own `dist/cli.js`, which an installed application carries. */
  adapterFile: string;
}

/** How the application was found. */
export type ApplicationSource = "flag" | "environment" | "bundled" | "installed";

export interface LocatedApplication {
  executable: string;
  source: ApplicationSource;
}

/** The environment of this process. */
export function processEnvironment(): LaunchEnvironment {
  return {
    env: process.env,
    platform: process.platform,
    home: homedir(),
    adapterFile: fileURLToPath(new URL("./cli.js", import.meta.url)),
  };
}

function paths(platform: NodeJS.Platform): path.PlatformPath {
  return platform === "win32" ? path.win32 : path.posix;
}

function executableFiles(directory: string, platform: NodeJS.Platform): string[] {
  const extension = platform === "win32" ? ".exe" : "";
  return EXECUTABLE_NAMES.map((name) => paths(platform).join(directory, name + extension));
}

/** The application that carries this adapter: `GroundZero.app/Contents/Resources/mcp/dist/cli.js`
 * on macOS, `<install>/mcp/dist/cli.js` beside the executable elsewhere. */
export function bundledCandidates(environment: LaunchEnvironment): string[] {
  const { dirname, basename } = paths(environment.platform);
  const mcp = dirname(dirname(environment.adapterFile));
  if (basename(mcp) !== "mcp") return [];
  const root = dirname(mcp);
  if (environment.platform !== "darwin") return executableFiles(root, environment.platform);
  const contents = dirname(root);
  const bundle = dirname(contents);
  if (basename(root) !== "Resources" || basename(contents) !== "Contents") return [];
  return bundle.endsWith(".app") ? [bundle] : [];
}

/** Where an installed GroundZero keeps its ffmpeg and ffprobe: `Contents/Resources/ffmpeg` inside
 * a macOS bundle, `ffmpeg` beside the executable elsewhere, which is also where the editor's
 * FFmpeg Path looks. Whether anything is there is for the caller to find out. */
export function installedMediaTools(executable: string, platform: NodeJS.Platform): string {
  const { dirname, basename, join } = paths(platform);
  const folder = dirname(executable);
  const contents = dirname(folder);
  if (platform === "darwin" && basename(folder) === "MacOS" && basename(contents) === "Contents") {
    return join(contents, "Resources", "ffmpeg");
  }
  return join(folder, "ffmpeg");
}

/** The fixed places an installer puts GroundZero, per platform. */
export function installedCandidates(environment: LaunchEnvironment): string[] {
  const { platform, home, env } = environment;
  const { join } = paths(platform);
  if (platform === "darwin") {
    return [join("/Applications", "GroundZero.app"), join(home, "Applications", "GroundZero.app")];
  }
  if (platform === "win32") {
    const programs = env["ProgramFiles"] ?? "C:\\Program Files";
    const local = env["LOCALAPPDATA"] ?? join(home, "AppData", "Local");
    return [
      ...executableFiles(join(programs, "GroundZero"), platform),
      ...executableFiles(join(local, "Programs", "GroundZero"), platform),
    ];
  }
  return executableFiles(join("/opt", "groundzero", "bin"), platform);
}

async function exists(file: string): Promise<boolean> {
  try {
    await lstat(file);
    return true;
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code === "ENOENT") return false;
    throw error;
  }
}

/** The executable a macOS bundle names in its Info.plist. */
async function bundleExecutable(bundle: string): Promise<string> {
  const plist = path.join(bundle, "Contents", "Info.plist");
  let text: string;
  try {
    text = await readFile(plist, "utf8");
  } catch {
    throw new Error(`${bundle} has no readable Contents/Info.plist`);
  }
  const name = /<key>CFBundleExecutable<\/key>\s*<string>([^<]+)<\/string>/u.exec(text)?.[1];
  if (!name || name.includes("/")) {
    throw new Error(
      `${plist} does not name its executable in XML; give the file inside Contents/MacOS instead`,
    );
  }
  return path.join(bundle, "Contents", "MacOS", name);
}

/** Resolve a named application, a macOS `.app` bundle or the executable file, to its canonical
 * executable.
 *
 * Args:
 *   given: The absolute path a person or the environment named.
 * Returns:
 *   The canonical path of a regular executable file.
 */
export async function applicationExecutable(given: string): Promise<string> {
  if (!path.isAbsolute(given)) throw new Error(`${given} is not an absolute path`);
  let file = given;
  try {
    if (given.endsWith(".app") && (await stat(given)).isDirectory()) {
      file = await bundleExecutable(given);
    }
    file = await realpath(file);
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code === "ENOENT") {
      throw new Error(`${file} does not exist`, { cause: error });
    }
    throw error;
  }
  if (!(await lstat(file)).isFile()) throw new Error(`${file} is not a regular file`);
  try {
    await access(file, constants.X_OK);
  } catch (error) {
    throw new Error(`${file} is not executable`, { cause: error });
  }
  return file;
}

async function named(given: string, label: string, fix: string): Promise<string> {
  try {
    return await applicationExecutable(given);
  } catch (error) {
    const reason = error instanceof Error ? error.message : String(error);
    throw new Error(`${label} names no usable application: ${reason}. ${fix}`, { cause: error });
  }
}

function notFound(searched: string[]): Error {
  const list = searched.map((place) => `  ${place}`).join("\n");
  return new Error(
    `GroundZero application not found. Looked in:\n${list}\n` +
      `Fix: install GroundZero in one of those places, set ${EXECUTABLE_VARIABLE} to the ` +
      "application (the .app bundle on macOS, otherwise the GroundZero executable), or pass " +
      "--executable ABSOLUTE_PATH.",
  );
}

/** Find the GroundZero application: the flag, then the environment variable, then the
 * application carrying this adapter, then the fixed install locations.
 *
 * Args:
 *   flag: The `--executable` value, if given.
 *   environment: The process environment, platform, home and adapter location.
 * Returns:
 *   The canonical executable and where it was found. Throws with every place searched and what
 *   to set when nothing is found; a flag or variable that names no application is an error,
 *   never skipped.
 */
export async function locateApplication(
  flag: string | undefined,
  environment: LaunchEnvironment,
): Promise<LocatedApplication> {
  if (flag !== undefined) {
    const fix = "Give the absolute path of GroundZero.app or of its executable.";
    return { executable: await named(flag, "--executable", fix), source: "flag" };
  }
  const variable = environment.env[EXECUTABLE_VARIABLE];
  if (variable !== undefined && variable !== "") {
    const fix = `Correct ${EXECUTABLE_VARIABLE} or unset it.`;
    return { executable: await named(variable, EXECUTABLE_VARIABLE, fix), source: "environment" };
  }
  const places: [string, ApplicationSource][] = [
    ...bundledCandidates(environment).map((place): [string, ApplicationSource] => [
      place,
      "bundled",
    ]),
    ...installedCandidates(environment).map((place): [string, ApplicationSource] => [
      place,
      "installed",
    ]),
  ];
  for (const [place, source] of places) {
    if (!(await exists(place))) continue;
    const fix = `Repair or remove ${place}, or pass --executable ABSOLUTE_PATH.`;
    return { executable: await named(place, place, fix), source };
  }
  throw notFound([`${EXECUTABLE_VARIABLE} (not set)`, ...places.map(([place]) => place)]);
}
