#!/usr/bin/env node
// An NDJSON bridge from a Python journey to a live editor through the real SDK client and the
// adapter: each input line {"id", "method", "params"} becomes one MCP tool call, and its
// validated result comes back as {"id", "result"} or {"id", "error"}, as native-client.mjs does
// for detached workers.
//
// Usage: live-bridge.mjs --executable APP --session FILE --toolsets LIST
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";
import { parseArgs } from "node:util";
import { Client } from "@modelcontextprotocol/client";
import { StdioClientTransport } from "@modelcontextprotocol/client/stdio";
import { bridgeResult, parseRequest, readFrames } from "./native-client.mjs";

const protocolVersion = "2026-07-28";
const maxResponseBytes = 9 * 1024 * 1024;

function options() {
  const { values } = parseArgs({
    options: {
      executable: { type: "string" },
      session: { type: "string" },
      toolsets: { type: "string" },
    },
  });
  for (const name of ["executable", "session", "toolsets"]) {
    assert(values[name], `--${name} is required`);
  }
  assert.notEqual(values.toolsets, "all", "A live journey names its toolsets");
  return values;
}

async function writeFrame(response) {
  const frame = JSON.stringify(response) + "\n";
  assert(Buffer.byteLength(frame) <= maxResponseBytes, "Bridge response exceeds 9 MiB");
  await new Promise((resolveWrite, rejectWrite) => {
    process.stdout.write(frame, (error) => (error ? rejectWrite(error) : resolveWrite()));
  });
}

async function main() {
  const values = options();
  const cli = fileURLToPath(new URL("../dist/cli.js", import.meta.url));
  const transport = new StdioClientTransport({
    command: process.execPath,
    args: [
      cli,
      "--executable",
      values.executable,
      "--live-session",
      values.session,
      "--toolsets",
      values.toolsets,
    ],
    env: Object.fromEntries(Object.entries(process.env).filter(([, value]) => value !== undefined)),
    stderr: "inherit",
  });
  const client = new Client(
    { name: "groundzero-journey-live", version: "1.0.0" },
    { versionNegotiation: { mode: "auto" } },
  );
  await client.connect(transport);
  try {
    assert.equal(client.getNegotiatedProtocolVersion(), protocolVersion, "Unexpected protocol");
    const listed = await client.listTools();
    await writeFrame({ id: "tools", result: { tools: listed.tools.map((tool) => tool.name) } });
    for await (const frame of readFrames(process.stdin)) {
      const request = parseRequest(frame);
      const response = await client.callTool({ name: request.method, arguments: request.params });
      await writeFrame({ id: request.id, ...bridgeResult(request.method, response) });
    }
  } finally {
    await client.close();
  }
}

main().catch((error) => {
  process.stderr.write(`live bridge failed: ${String(error)}\n`);
  process.exitCode = 1;
});
