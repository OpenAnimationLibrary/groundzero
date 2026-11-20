import { lstat, mkdir, mkdtemp, realpath, rm, symlink } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, expect, test } from "vitest";
import type { LaunchEnvironment } from "#mcp/locate";
import { defaultWorkspace, defaultWorkspacePath, refuseBroadWorkspace } from "#mcp/workspace";

const posix = test.skipIf(process.platform === "win32");
const scratch: string[] = [];

afterEach(async () => {
  for (const directory of scratch.splice(0)) await rm(directory, { recursive: true, force: true });
});

async function home(): Promise<string> {
  const path = await realpath(await mkdtemp(join(tmpdir(), "groundzero-home-")));
  scratch.push(path);
  return path;
}

function machine(
  path: string,
  platform: NodeJS.Platform = process.platform,
  env: Record<string, string> = {},
): LaunchEnvironment {
  return { env, platform, home: path, adapterFile: join(path, "cli.js") };
}

test("the default workspace lies in the per-user application data area", () => {
  expect(defaultWorkspacePath(machine("/Users/ann", "darwin"))).toBe(
    "/Users/ann/Library/Application Support/GroundZero/mcp-workspace",
  );
  expect(defaultWorkspacePath(machine("/home/ann", "linux"))).toBe(
    "/home/ann/.local/share/groundzero/mcp-workspace",
  );
  expect(defaultWorkspacePath(machine("/home/ann", "linux", { XDG_DATA_HOME: "/data/ann" }))).toBe(
    "/data/ann/groundzero/mcp-workspace",
  );
  expect(defaultWorkspacePath(machine("/home/ann", "linux", { XDG_DATA_HOME: "rel" }))).toBe(
    "/home/ann/.local/share/groundzero/mcp-workspace",
  );
  expect(
    defaultWorkspacePath(machine("C:\\Users\\ann", "win32", { LOCALAPPDATA: "D:\\Local" })),
  ).toBe("D:\\Local\\GroundZero\\mcp-workspace");
  expect(defaultWorkspacePath(machine("C:\\Users\\ann", "win32"))).toBe(
    "C:\\Users\\ann\\AppData\\Local\\GroundZero\\mcp-workspace",
  );
  expect(() => defaultWorkspacePath(machine("", "linux"))).toThrow(
    "the home folder is unknown. Fix: set HOME",
  );
});

posix("the default workspace is created once, private to the user", async () => {
  const path = await home();
  const first = await defaultWorkspace(machine(path));
  expect(first.created).toBe(true);
  expect(first.path.startsWith(path)).toBe(true);
  expect((await lstat(first.path)).mode & 0o777).toBe(0o700);
  expect(await defaultWorkspace(machine(path))).toEqual({ path: first.path, created: false });
});

posix("a link in the default workspace's place is refused, not followed", async () => {
  const path = await home();
  const wanted = defaultWorkspacePath(machine(path));
  const elsewhere = join(path, "elsewhere");
  await mkdir(elsewhere);
  await mkdir(join(wanted, ".."), { recursive: true });
  await symlink(elsewhere, wanted, "dir");
  await expect(defaultWorkspace(machine(path))).rejects.toThrow(
    `Cannot use the default workspace ${wanted}: it exists and is not a plain directory. ` +
      "Fix: make it a writable directory or pass --folder ABSOLUTE_DIR.",
  );
});

posix("a project folder is accepted; home, its parents and the root are not", async () => {
  const path = await home();
  const project = join(path, "Documents", "Shot");
  await mkdir(project, { recursive: true });
  await refuseBroadWorkspace("--folder", project, machine(path));
  await refuseBroadWorkspace("--folder", await home(), machine(path));
  for (const broad of [path, join(path, ".."), "/"]) {
    await expect(refuseBroadWorkspace("--folder", broad, machine(path))).rejects.toThrow(
      "is a drive root, your home folder or a folder that contains it",
    );
  }
  await expect(
    refuseBroadWorkspace("--workspace", "C:\\", machine("C:\\Users\\ann", "win32")),
  ).rejects.toThrow("Invalid --workspace directory: C:\\ is a drive root");
  await expect(
    refuseBroadWorkspace("--folder", "C:\\USERS", machine("C:\\Users\\ann", "win32")),
  ).rejects.toThrow("Invalid --folder directory");
  await refuseBroadWorkspace(
    "--folder",
    "C:\\Users\\ann\\Shot",
    machine("C:\\Users\\ann", "win32"),
  );
});
