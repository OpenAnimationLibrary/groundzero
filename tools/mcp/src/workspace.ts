import { lstat, mkdir, realpath } from "node:fs/promises";
import path from "node:path";
import type { LaunchEnvironment } from "#mcp/locate";

/** The folder a session works in when no `--folder` or `--workspace` is given: in the
 * per-user application data area, never synced documents, and never the home folder itself. */
export function defaultWorkspacePath(environment: LaunchEnvironment): string {
  const { platform, home, env } = environment;
  if (!path.isAbsolute(home) && !path.win32.isAbsolute(home)) {
    throw new Error(
      "Cannot choose the default workspace: the home folder is unknown. " +
        "Fix: set HOME (USERPROFILE on Windows) or pass --folder ABSOLUTE_DIR.",
    );
  }
  if (platform === "darwin") {
    return path.posix.join(home, "Library", "Application Support", "GroundZero", "mcp-workspace");
  }
  if (platform === "win32") {
    const local = env["LOCALAPPDATA"] ?? path.win32.join(home, "AppData", "Local");
    return path.win32.join(local, "GroundZero", "mcp-workspace");
  }
  const xdg = env["XDG_DATA_HOME"];
  const data = xdg && path.posix.isAbsolute(xdg) ? xdg : path.posix.join(home, ".local", "share");
  return path.posix.join(data, "groundzero", "mcp-workspace");
}

export interface DefaultWorkspace {
  path: string;
  created: boolean;
}

/** Create the default workspace on first use, private to the user, and return its canonical
 * path. A link or a file in its place is refused, never followed. */
export async function defaultWorkspace(environment: LaunchEnvironment): Promise<DefaultWorkspace> {
  const wanted = defaultWorkspacePath(environment);
  let created = false;
  try {
    created = (await mkdir(wanted, { recursive: true, mode: 0o700 })) !== undefined;
    const info = await lstat(wanted);
    if (!info.isDirectory() || info.isSymbolicLink()) {
      throw new Error("it exists and is not a plain directory");
    }
  } catch (error) {
    const reason = error instanceof Error ? error.message : String(error);
    throw new Error(
      `Cannot use the default workspace ${wanted}: ${reason}. ` +
        "Fix: make it a writable directory or pass --folder ABSOLUTE_DIR.",
      { cause: error },
    );
  }
  return { path: await realpath(wanted), created };
}

function within(child: string, parent: string, platform: NodeJS.Platform): boolean {
  const { relative, isAbsolute } = platform === "win32" ? path.win32 : path.posix;
  const fold = (value: string) => (platform === "win32" ? value.toLowerCase() : value);
  const rest = relative(fold(parent), fold(child));
  return rest === "" || (!rest.startsWith("..") && !isAbsolute(rest));
}

/** Refuse a workspace that is the home folder, contains it, or is a file-system root: a session
 * writes anywhere in its workspace, and no setting grants the whole home folder. */
export async function refuseBroadWorkspace(
  flag: string,
  directory: string,
  environment: LaunchEnvironment,
): Promise<void> {
  const { platform } = environment;
  const parsed = (platform === "win32" ? path.win32 : path.posix).parse(directory);
  let home = environment.home;
  try {
    home = await realpath(home);
  } catch {
    // A home folder that does not exist cannot lie inside the workspace.
  }
  if (parsed.root === directory || within(home, directory, platform)) {
    throw new Error(
      `Invalid ${flag} directory: ${directory} is a drive root, your home folder or a folder ` +
        "that contains it. Fix: name the project folder itself, such as one inside Documents.",
    );
  }
}
