#!/usr/bin/env node
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { isAbsolute, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { Client } from "@modelcontextprotocol/client";
import { StdioClientTransport } from "@modelcontextprotocol/client/stdio";

const maxRequestBytes = 8 * 1024 * 1024;
const maxResponseBytes = 9 * 1024 * 1024;
const maxImageBytes = 4 * 1024 * 1024;
const decoder = new TextDecoder("utf-8", { fatal: true });
const imageTools = new Set(["artifact.read", "library.thumbnail"]);
// Tools that return an image only when the call asks for one (include_image).
const optionalImageTools = new Set(["audio.waveform"]);
const protocolVersion = "2026-07-28";
const workerGrants = new Set([
  "--workspace",
  "--input-root",
  "--media-tools",
  "--media-tools-sha256",
  "--lipsync-tools",
  "--lipsync-tools-sha256",
  "--shared-root",
  "--shared-write",
  "--output-root",
  "--output-modify",
  "--grants",
  "--domains",
]);

function object(value) {
  return value !== null && typeof value === "object" && !Array.isArray(value);
}

function keys(value, expected) {
  assert.deepEqual(Object.keys(value).sort(), [...expected].sort(), "Unexpected fixture schema");
}

/** Parse one complete test request without accepting product configuration changes.
 *
 * Args:
 *   frame: A bounded UTF-8 NDJSON frame without its newline.
 * Returns:
 *   The original request identity, advertised method name, and object arguments, and
 *   `cancel: true` when the test wants the call cancelled through MCP once it is sent.
 */
export function parseRequest(frame) {
  assert(frame.length <= maxRequestBytes, "Fixture request exceeds 8 MiB");
  const request = JSON.parse(decoder.decode(frame));
  assert(object(request), "Fixture request must be an object");
  keys(
    request,
    "cancel" in request ? ["id", "method", "params", "cancel"] : ["id", "method", "params"],
  );
  assert(!("cancel" in request) || request.cancel === true, "Fixture cancel must be true");
  assert.equal(typeof request.id, "string", "Fixture request ID must be a string");
  assert(request.id.length > 0 && request.id.length <= 128, "Invalid fixture request ID");
  assert.equal(typeof request.method, "string", "Fixture method must be a string");
  assert(/^[A-Za-z0-9._-]{1,128}$/.test(request.method), "Invalid fixture method name");
  assert(object(request.params), "Fixture arguments must be an object");
  return request;
}

/** Read bounded NDJSON, rejecting truncated final frames instead of replaying them.
 *
 * Args:
 *   input: An asynchronous stream of binary chunks from the acceptance fixture.
 * Yields:
 *   Complete frames whose bytes remain valid across chunk boundaries.
 */
export async function* readFrames(input) {
  let buffered = Buffer.alloc(0);
  for await (const chunk of input) {
    buffered = Buffer.concat([buffered, chunk]);
    let newline = buffered.indexOf(10);
    while (newline >= 0) {
      assert(newline <= maxRequestBytes, "Fixture request exceeds 8 MiB");
      const frame = buffered.subarray(0, newline);
      buffered = buffered.subarray(newline + 1);
      yield frame;
      newline = buffered.indexOf(10);
    }
    assert(buffered.length <= maxRequestBytes, "Fixture request exceeds 8 MiB");
  }
  assert.equal(buffered.length, 0, "Fixture input ended during a request");
}

function imagePayload(image) {
  keys(image, ["type", "mimeType", "data"]);
  assert.equal(image.mimeType, "image/png", "MCP artifact must contain a PNG image");
  assert.equal(typeof image.data, "string", "MCP image data must be base64 text");
  assert(image.data.length <= Math.ceil(maxImageBytes / 3) * 4, "MCP image is too large");
  const bytes = Buffer.from(image.data, "base64");
  assert(bytes.length <= maxImageBytes, "MCP image is too large");
  assert.equal(bytes.toString("base64"), image.data, "MCP image has invalid base64");
  assert.deepEqual(bytes.subarray(0, 8), Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]));
  return { mimeType: image.mimeType, data: image.data };
}

function responseImages(response) {
  assert(object(response), "MCP tool result must be an object");
  assert(object(response.structuredContent), "MCP tool result lacks structured metadata");
  assert(!("image" in response.structuredContent), "Image bytes must come from MCP ImageContent");
  assert(Array.isArray(response.content), "MCP tool result lacks content");
  assert(
    response.content.length > 0 && response.content.length <= 2,
    "Unexpected MCP content count",
  );
  const images = [];
  for (const content of response.content) {
    assert(object(content), "MCP content must be an object");
    if (content.type === "image") images.push(imagePayload(content));
    else {
      assert.equal(content.type, "text", "Unexpected MCP content type");
      assert.equal(typeof content.text, "string", "MCP text content must be a string");
    }
  }
  return images;
}

/** Adapt validated MCP results only for the existing Python acceptance fixture.
 *
 * Args:
 *   method: The advertised MCP tool called by the fixture.
 *   response: Its SDK-validated result with structured metadata and content.
 * Returns:
 *   A native-shaped test outcome, recovering images exclusively from ImageContent
 *   and only for the tools declared to return one.
 */
export function bridgeResult(method, response) {
  const images = responseImages(response);
  const metadata = response.structuredContent;
  if (response.isError === true) {
    assert.equal(images.length, 0, "MCP errors cannot contain images");
    keys(metadata, ["error"]);
    assert(object(metadata.error), "MCP tool error lacks structured details");
    keys(metadata.error, ["code", "message", "details"]);
    assert.equal(typeof metadata.error.code, "string");
    assert.equal(typeof metadata.error.message, "string");
    assert(object(metadata.error.details), "MCP error details must be an object");
    return { error: metadata.error };
  }
  assert(response.isError === undefined || response.isError === false, "Invalid MCP error flag");
  if (imageTools.has(method)) {
    assert.equal(images.length, 1, `${method} must return one MCP ImageContent`);
    return { result: { ...metadata, image: images[0] } };
  }
  if (optionalImageTools.has(method) && images.length === 1) {
    return { result: { ...metadata, image: images[0] } };
  }
  assert.equal(images.length, 0, "Unexpected image from a tool that declares none");
  return { result: metadata };
}

/** The toolset of every native tool, from the census the repository keeps checked against the
 * worker's catalog.
 *
 * Args:
 *   path: The census file.
 * Returns:
 *   A map from each worker tool name to its toolset.
 */
export function censusToolsets(
  path = new URL("../../../ci-scripts/mcp_census.json", import.meta.url),
) {
  const census = JSON.parse(readFileSync(path, "utf8"));
  const toolsets = new Map();
  for (const [name, entry] of Object.entries(census.tools)) {
    if (entry.origin === "worker") toolsets.set(name, entry.toolset);
  }
  return toolsets;
}

/** Turn the worker command line this fixture stands in for into the adapter's.
 *
 * Args:
 *   argv: Worker arguments: --automation-worker, then filesystem grants and launch authority.
 *   executable: The absolute native executable the adapter launches.
 *   cli: The adapter entry point.
 * Returns:
 *   Adapter arguments listing core with strict result checks, with the grants passed on
 *   unchanged so the adapter alone validates them. A real client never loads every toolset
 *   (the adapter caps a session's tools), so the fixture enables the others as a case calls
 *   their tools (ToolsetSession).
 */
export function adapterArguments(argv, executable, cli) {
  const [mode, ...grants] = argv;
  assert.equal(mode, "--automation-worker", "This executable is only an acceptance-test fixture");
  for (const token of grants) {
    assert(!token.startsWith("-") || workerGrants.has(token), `Not a worker grant: ${token}`);
  }
  assert(executable && isAbsolute(executable), "GROUNDZERO_NATIVE_EXECUTABLE must be absolute");
  return [cli, "--executable", executable, "--toolsets", "core", "--strict-results", ...grants];
}

async function writeFrame(response) {
  const frame = JSON.stringify(response) + "\n";
  assert(Buffer.byteLength(frame) <= maxResponseBytes, "Fixture response exceeds 9 MiB");
  await new Promise((resolveWrite, rejectWrite) => {
    process.stdout.write(frame, (error) => {
      if (error) rejectWrite(error);
      else resolveWrite();
    });
  });
}

/** Send a tool call and cancel it through MCP as soon as it has been written to the adapter.
 *
 * Args:
 *   client: The connected SDK client.
 *   transport: Its stdio transport, observed so the cancellation follows the request.
 *   request: The parsed fixture request.
 * Returns:
 *   The client's own outcome: a fixture error saying it gave the call up, never a server claim.
 */
export async function cancelledCall(client, transport, request) {
  const abort = new AbortController();
  const send = transport.send;
  transport.send = async (message, ...rest) => {
    await send.call(transport, message, ...rest);
    if (message.method === "tools/call") abort.abort(new Error("Cancelled by the test"));
  };
  try {
    const params = { name: request.method, arguments: request.params };
    await client.callTool(params, { signal: abort.signal });
  } catch (error) {
    if (!abort.signal.aborted) throw error;
    const message = `The client cancelled the MCP request: ${String(error)}`;
    return { error: { code: "MCP_REQUEST_CANCELLED", message, details: {} } };
  } finally {
    transport.send = send;
  }
  throw new Error("A cancelled MCP request returned a result");
}

async function listedNames(client) {
  const catalog = await client.listTools();
  assert.equal(catalog.nextCursor, undefined, "Unexpected paginated tool catalog");
  const names = new Set(catalog.tools.map((tool) => tool.name));
  assert.equal(names.size, catalog.tools.length, "Duplicate MCP tool names");
  return names;
}

/** The toolsets a session lists: core, plus each toolset a case calls a tool of, enabled when
 * first needed. When enabling one would pass the adapter's cap, the toolsets earlier cases
 * enabled are disabled and it is tried once more, so only one case's own toolsets can exceed
 * the cap, and then the call fails with the adapter's refusal.
 */
export class ToolsetSession {
  constructor(client, toolsets = censusToolsets()) {
    this.client = client;
    this.toolsets = toolsets;
    this.enabled = [];
    this.names = new Set();
  }

  async refresh() {
    this.names = await listedNames(this.client);
  }

  async change(tool, names) {
    const response = await this.client.callTool({ name: tool, arguments: { names } });
    return response.isError === true ? response.structuredContent?.error : undefined;
  }

  /** Make `method` listed if its toolset can be enabled; return the refusal otherwise. */
  async require(method) {
    if (this.names.has(method)) return undefined;
    const toolset = this.toolsets.get(method);
    if (!toolset || toolset === "core") return undefined;
    let refusal = await this.change("toolsets.enable", [toolset]);
    if (refusal?.code === "TOOLSET_LIMIT" && this.enabled.length > 0) {
      await this.change("toolsets.disable", this.enabled);
      this.enabled = [];
      refusal = await this.change("toolsets.enable", [toolset]);
    }
    if (!refusal) this.enabled.push(toolset);
    await this.refresh();
    return refusal;
  }
}

async function serve(client, transport) {
  const session = new ToolsetSession(client);
  await session.refresh();
  let calls = 0;
  let images = 0;
  for await (const frame of readFrames(process.stdin)) {
    const request = parseRequest(frame);
    const refusal = await session.require(request.method);
    // A name no toolset knows is sent anyway: the adapter answers UNKNOWN_TOOL, which a case that
    // calls a tool that does not exist wants to see (and the adapter log to record).
    assert(
      session.names.has(request.method) || !session.toolsets.has(request.method),
      `Unadvertised MCP tool: ${request.method}` +
        (refusal ? ` (${refusal.code}: ${refusal.message})` : ""),
    );
    const outcome = request.cancel
      ? await cancelledCall(client, transport, request)
      : bridgeResult(
          request.method,
          await client.callTool({ name: request.method, arguments: request.params }),
        );
    await writeFrame({ id: request.id, ...outcome });
    calls += 1;
    if (outcome.result?.image) images += 1;
  }
  process.stderr.write(`groundzero-mcp-shot-client: ${calls} MCP calls; ${images} MCP images\n`);
}

async function connect(client) {
  const args = adapterArguments(
    process.argv.slice(2),
    process.env["GROUNDZERO_NATIVE_EXECUTABLE"],
    fileURLToPath(new URL("../dist/cli.js", import.meta.url)),
  );
  const transport = new StdioClientTransport({
    command: process.execPath,
    args,
    env: Object.fromEntries(Object.entries(process.env).filter(([, value]) => value !== undefined)),
    stderr: "inherit",
  });
  await client.connect(transport);
  assert.equal(client.getNegotiatedProtocolVersion(), protocolVersion, "Unexpected MCP protocol");
  return transport;
}

async function main() {
  // Pinning would probe on a sibling process whose stderr the SDK discards, hiding why an
  // adapter refused its launch. "auto" relaunches such an adapter as the session process, whose
  // stderr is kept; connect() still requires the modern protocol version.
  const client = new Client(
    { name: "groundzero-shot-fixture", version: "1.0.0" },
    { versionNegotiation: { mode: "auto" } },
  );
  let closing = false;
  let failure;
  let closePromise;
  const close = () => {
    closing = true;
    closePromise ??= client.close();
    return closePromise;
  };
  const stop = (error) => {
    failure ??= error;
    process.stdin.destroy();
    void close().catch((closeError) => {
      failure ??= closeError;
    });
  };
  const interrupted = () => stop(new Error("MCP shot fixture was interrupted"));
  client.onclose = () => {
    if (!closing) {
      failure ??= new Error("MCP adapter disconnected unexpectedly");
      process.stdin.destroy();
    }
  };
  process.once("SIGTERM", interrupted);
  process.once("SIGINT", interrupted);
  process.stdout.once("error", stop);
  try {
    await serve(client, await connect(client));
  } catch (error) {
    failure ??= error;
  } finally {
    await close();
    process.removeListener("SIGTERM", interrupted);
    process.removeListener("SIGINT", interrupted);
    process.stdout.removeListener("error", stop);
  }
  if (failure) throw failure;
}

/** End the process once its output is written, without the heap teardown a natural exit runs.
 *
 * The acceptance harness times how long this process takes to exit once its input ends. On a
 * busy machine the teardown of Node's heap took seconds, with every stream already closed
 * (W7CL-42, M3), so the fixture leaves as soon as `stdout` and `stderr` are drained.
 *
 * Args:
 *   code: The exit status.
 */
function exitAfterOutput(code) {
  process.stdout.write("", () => process.stderr.write("", () => process.exit(code)));
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  main().then(
    () => exitAfterOutput(0),
    (error) => {
      process.stderr.write(`MCP shot fixture failed: ${String(error)}\n`);
      exitAfterOutput(1);
    },
  );
}
