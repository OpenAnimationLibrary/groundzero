import assert from "node:assert/strict";

/** The example paths the client configurations use, by role. */
export const placeholders = {
  cli: "/opt/groundzero-mcp/dist/cli.js",
  executable: "/opt/groundzero/bin/Groundzero",
  workspace: "/work/animation",
  inputRoot: "/work/reference",
};

/** The command a client starts, as `doctor` prints it when `node` is on the client's PATH. */
export const exampleCommand = "node";

/** The launch arguments of a configuration that sets every option the lines can carry. */
export const exampleArguments = [
  placeholders.cli,
  "--executable",
  placeholders.executable,
  "--folder",
  placeholders.workspace,
  "--input-root",
  placeholders.inputRoot,
  "--toolsets",
  "audio,rigging",
];

const SERVER_NAME = "groundzero";
const PLACEHOLDER_PREFIXES = ["/opt/", "/work/"];
const CLAUDE_PREFIX = ["claude", "mcp", "add", "--scope", "user", SERVER_NAME, "--"];
const CODEX_PREFIX = ["codex", "mcp", "add", SERVER_NAME, "--"];

function words(line, prefix) {
  assert(!/['"\\]/u.test(line), `The line needs quoting, which this check does not model: ${line}`);
  const tokens = line.trim().split(/\s+/u);
  assert.deepEqual(tokens.slice(0, prefix.length), prefix, `Unexpected start of: ${line}`);
  const [command, ...args] = tokens.slice(prefix.length);
  assert(command, `The line names no command: ${line}`);
  return { command, args };
}

function allowedKeys(entry, allowed, label) {
  for (const key of Object.keys(entry)) {
    assert(allowed.includes(key), `${label} uses "${key}", which the check does not model`);
  }
}

function tomlAssignments(text) {
  const lines = text.split("\n");
  assert.equal(lines.shift(), `[mcp_servers.${SERVER_NAME}]`, "Unexpected Codex table header");
  const assignments = new Map();
  let key = "";
  let value = "";
  for (const line of lines) {
    const start = /^([a-z_]+) = (.*)$/u.exec(line);
    if (start && value === "") [, key, value] = start;
    else value += line;
    const open = (value.match(/\[/gu) ?? []).length;
    const close = (value.match(/\]/gu) ?? []).length;
    if (value !== "" && open === close) {
      assignments.set(key, JSON.parse(value.replace(/,\s*\]/gu, "]")));
      value = "";
    }
  }
  assert.equal(value, "", "Unterminated array in the Codex block");
  return assignments;
}

function codexConfig(text) {
  const assignments = tomlAssignments(text);
  allowedKeys(
    Object.fromEntries(assignments),
    ["command", "args", "startup_timeout_sec", "tool_timeout_sec"],
    "The Codex block",
  );
  return {
    command: assignments.get("command"),
    args: assignments.get("args"),
    startupTimeoutSec: assignments.get("startup_timeout_sec"),
    toolTimeoutSec: assignments.get("tool_timeout_sec"),
  };
}

/** Read the lines `doctor` and the Live Automation panel print for each client.
 *
 * Args:
 *   lines: The `claude` and `codex` shell lines and the `codexToml` block.
 * Returns:
 *   For each client its launch command and arguments and the lines it was read from. Claude
 *   Code's `text` is the project `.mcp.json` that starts the same server.
 */
export function printedClients(lines) {
  const claude = words(lines.claude, CLAUDE_PREFIX);
  const codex = words(lines.codex, CODEX_PREFIX);
  return {
    claude: {
      ...claude,
      addCommand: lines.claude,
      text: JSON.stringify({ mcpServers: { [SERVER_NAME]: claude } }, null, 2),
    },
    codex: {
      ...codexConfig(lines.codexToml),
      addCommand: lines.codex,
      addWords: codex,
      text: lines.codexToml,
    },
  };
}

/** Replace the example paths in text, for example a whole configuration file. */
export function substituteText(text, paths) {
  let result = text;
  for (const [role, example] of Object.entries(placeholders)) {
    assert(paths[role], `No path given for ${role}`);
    result = result.replaceAll(
      JSON.stringify(example).slice(1, -1),
      JSON.stringify(paths[role]).slice(1, -1),
    );
  }
  return result;
}

/** Replace the example paths in launch arguments and refuse any left over. */
export function substituteArguments(args, paths) {
  const byExample = new Map(
    Object.entries(placeholders).map(([role, path]) => [path, paths[role]]),
  );
  return args.map((arg) => {
    assert(
      byExample.has(arg) || !PLACEHOLDER_PREFIXES.some((prefix) => arg.startsWith(prefix)),
      `Unknown example path: ${arg}`,
    );
    return byExample.get(arg) ?? arg;
  });
}
