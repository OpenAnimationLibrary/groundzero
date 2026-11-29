import {
  ProtocolError,
  ProtocolErrorCode,
  Server,
  fromJsonSchema,
} from "@modelcontextprotocol/server";
import type { CallToolResult, JsonSchemaType, Tool } from "@modelcontextprotocol/server";
import {
  ADAPTER_ERRORS,
  EFFECTS_SCHEMA,
  ERRORS_SCHEMA,
  conformingResult,
  successValidator,
} from "#mcp/declarations";
import type { Validator } from "#mcp/declarations";
import type { CallRecord, CallState } from "#mcp/diagnostics";
import { WorkerError, errorCode, errorResult, isObject } from "#mcp/errors";
import { boundedResult, toolResult } from "#mcp/results";
import { JobLedger } from "#mcp/jobs-ledger";
import type { WorkerLoss } from "#mcp/jobs-ledger";
import { briefListing } from "#mcp/listing";
import { validLiveCatalog } from "#mcp/live-protocol";
import type { LiveHello } from "#mcp/live-protocol";
import { liveToolsetState } from "#mcp/live-toolsets";
import { requireRelease } from "#mcp/release";
import type { ReleaseReader, ReportedBuild } from "#mcp/release";
import { ToolsetState, parseToolsets, toolsetDeclaration } from "#mcp/toolsets";

export interface NativeApi {
  request: (method: string, params?: Record<string, unknown>) => Promise<unknown>;
  close: () => void;
  /** How the worker was lost, once it was. */
  loss?: () => WorkerLoss | undefined;
  /** The release record this adapter was packaged with, read when the native side is first
   * used; it yields undefined for a source checkout, which has none. */
  releaseCheck?: ReleaseReader;
  /** Told how each tool call ended, for the adapter's diagnostic log. */
  recordCall?: ((record: CallRecord) => void) | undefined;
}

interface NativeTool extends Tool {
  description: string;
  annotations: NonNullable<Tool["annotations"]>;
  effects?: Record<string, unknown>;
  errors?: string[];
}

const objectSchema = {
  type: "object",
  required: ["type"],
  properties: { type: { const: "object" } },
};

function descriptorSchema(declared: boolean): Parameters<typeof fromJsonSchema>[0] {
  const required = ["name", "description", "inputSchema", "annotations"];
  return {
    type: "object" as const,
    required: declared ? [...required, "outputSchema", "effects", "errors"] : required,
    properties: {
      name: { type: "string", pattern: "^[a-zA-Z0-9_.-]{1,128}$" },
      description: { type: "string", maxLength: 8192 },
      inputSchema: objectSchema,
      outputSchema: objectSchema,
      annotations: {
        type: "object",
        properties: {
          readOnlyHint: { type: "boolean" },
          destructiveHint: { type: "boolean" },
          idempotentHint: { type: "boolean" },
          openWorldHint: { type: "boolean" },
        },
      },
      effects: EFFECTS_SCHEMA,
      errors: ERRORS_SCHEMA,
    },
  };
}

const MAX_CATALOG_TOOLS = 1024;
const CATALOG_PAGE = 64;

async function discover(
  worker: NativeApi,
  requested: string[],
  domains: string[],
): Promise<ToolsetState> {
  const first = await worker.request("automation.capabilities", {
    limit: CATALOG_PAGE,
    declarations: true,
  });
  if (!isObject(first) || first["protocol_version"] !== 6) {
    throw new WorkerError("INCOMPATIBLE_WORKER", "Expected native automation protocol version 6");
  }
  const check = await worker.releaseCheck?.();
  if (check !== undefined) requireRelease(check, workerBuild(first), 6);
  const entries = await catalogPages(worker, first);
  const tools = (await catalog(entries, true)).map(describing);
  return new ToolsetState(parseToolsets(first["toolsets"], tools), tools, requested, domains);
}

/** The build identity the worker reports, which a packaged adapter compares with its release. */
function workerBuild(capabilities: Record<string, unknown>): ReportedBuild {
  const worker = capabilities["worker"];
  const build = isObject(worker) ? worker["build"] : undefined;
  if (
    !isObject(build) ||
    typeof build["version"] !== "string" ||
    typeof build["build_digest"] !== "string"
  ) {
    throw new WorkerError(
      "INCOMPATIBLE_WORKER",
      "The native worker did not report its build, so it cannot be matched with this adapter's " +
        "release. Fix: reinstall GroundZero from its archive.",
    );
  }
  return { version: build["version"], build_digest: build["build_digest"] };
}

/** Read every page of the native tool descriptors, which come a page at a time. */
async function catalogPages(worker: NativeApi, first: Record<string, unknown>): Promise<unknown[]> {
  const entries: unknown[] = [];
  let page: Record<string, unknown> = first;
  for (;;) {
    const tools = page["tools"];
    if (!Array.isArray(tools)) throw new WorkerError("INVALID_CATALOG", "Expected a tools page");
    entries.push(...tools);
    const next = page["next_offset"];
    if (next === null) return entries;
    if (typeof next !== "number" || entries.length > MAX_CATALOG_TOOLS) {
      throw new WorkerError("INVALID_CATALOG", "Invalid native tool catalog paging");
    }
    const result = await worker.request("automation.capabilities", {
      limit: CATALOG_PAGE,
      offset: next,
      declarations: true,
    });
    if (!isObject(result)) throw new WorkerError("INVALID_CATALOG", "Expected a tools page");
    page = result;
  }
}

const ROOT_KEYWORDS = ["oneOf", "anyOf", "allOf", "not", "$ref"];

/** Several clients and model APIs accept only a plain object at the root of an input schema. */
function requirePlainRoot(tool: NativeTool): void {
  const schema: Record<string, unknown> = tool.inputSchema;
  const keyword = ROOT_KEYWORDS.find((name) => name in schema);
  if (schema["type"] !== "object" || keyword !== undefined) {
    throw new WorkerError(
      "INVALID_CATALOG",
      `The input schema of ${tool.name} must be a plain object at its root` +
        (keyword === undefined ? "" : `, without ${keyword}`),
    );
  }
}

function forwarded(tool: NativeTool): Tool {
  const entry: Tool = {
    name: tool.name,
    description: tool.description,
    inputSchema: tool.inputSchema,
    annotations: tool.annotations,
  };
  if (tool.outputSchema !== undefined) entry.outputSchema = tool.outputSchema;
  return entry;
}

async function catalog(entries: unknown, declared: boolean): Promise<Tool[]> {
  if (!Array.isArray(entries) || entries.length > MAX_CATALOG_TOOLS) {
    throw new WorkerError(
      "INVALID_CATALOG",
      `Expected at most ${MAX_CATALOG_TOOLS} native tool descriptors`,
    );
  }
  const schema = fromJsonSchema<NativeTool>(descriptorSchema(declared));
  const tools: Tool[] = [];
  const names = new Set<string>();
  for (const entry of entries) {
    const parsed = await schema["~standard"].validate(entry);
    if (parsed.issues) throw new WorkerError("INVALID_CATALOG", "Invalid native tool descriptor");
    const tool = parsed.value;
    requirePlainRoot(tool);
    if (names.has(tool.name)) {
      throw new WorkerError("INVALID_CATALOG", "Duplicate native tool name");
    }
    names.add(tool.name);
    tools.push(forwarded(tool));
  }
  return tools;
}

/** Build an MCP server exposing the enabled toolsets of this native binary.
 *
 * Negotiation needs nothing from the worker: its catalog is read, and a deferred worker
 * launched, when a client first lists or calls tools.
 *
 * Args:
 *   worker: A private worker whose lifetime ends when the MCP connection closes.
 *   toolsets: Toolsets enabled at start in addition to core; "all" enables every toolset.
 *   unavailable: Told once when the catalog cannot be read, for the adapter's diagnostics.
 *   strict: Refuse results outside their output schema.
 *   domains: The toolsets the launch grants, or ["all"]; no other toolset can be enabled.
 * Returns:
 *   A new MCP server ready for one connection's protocol negotiation.
 */
export function createServer(
  worker: NativeApi,
  toolsets: string[] = ["core"],
  unavailable: (error: WorkerError) => void = () => {},
  strict = false,
  domains: string[] = ["all"],
): Server {
  let loading: Promise<Catalog> | undefined;
  const load = () =>
    (loading ??= discover(worker, toolsets, domains)
      .then((state) => compile(state.all(), state, false))
      .catch((error: unknown) => {
        const failure = catalogFailure(error);
        unavailable(failure);
        throw failure;
      }));
  return serverWithTools(worker, load, { live: false, strict });
}

/** Expose the authenticated editor's live catalog, narrowed to the selected toolsets.
 *
 * Args:
 *   connection: Native connector whose closure leaves the editor running.
 *   hello: Authenticated native hello containing the active permission mode.
 *   strict: Refuse results outside their output schema.
 *   toolsets: Toolsets listed besides core; "all" lists every live tool.
 * Returns:
 *   An MCP server with no detached-worker tools or fallback.
 */
export async function createLiveServer(
  connection: NativeApi,
  hello: LiveHello,
  strict = false,
  toolsets: string[] = ["all"],
): Promise<Server> {
  requireRelease(await connection.releaseCheck?.(), hello.build);
  const tools = await catalog(hello.tools, false);
  if (!validLiveCatalog(tools.map((tool) => tool.name))) {
    throw new WorkerError("INVALID_CATALOG", "Expected a known live editor catalog");
  }
  const compiled = liveCatalog(tools, toolsets);
  return serverWithTools(connection, async () => compiled, { live: true, strict });
}

const LIVE_UUID = "^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$";
const READ_ONLY = {
  readOnlyHint: true,
  destructiveHint: false,
  idempotentHint: true,
  openWorldHint: false,
};

/** The adapter-side live.attach tool of --live-discover. */
export const ATTACH_TOOL: Tool = {
  name: "live.attach",
  description:
    "Attach to one listening editor by its instance_id when several are listening " +
    "(live.status lists them).",
  inputSchema: {
    type: "object",
    properties: {
      instance_id: { type: "string", minLength: 1, maxLength: 128, pattern: LIVE_UUID },
    },
    required: ["instance_id"],
    additionalProperties: false,
  },
  annotations: READ_ONLY,
};

const UNATTACHED_STATUS: Tool = {
  name: "live.status",
  description: "Read whether an editor is attached and list the listening editors.",
  inputSchema: { type: "object", properties: {}, additionalProperties: false },
  annotations: READ_ONLY,
};

/** One --live-discover session: the connector finds the editor, live.attach chooses one.
 *
 * With no editor or several, every call but live.status and live.attach is LIVE_UNAVAILABLE
 * with the cause, and live.status lists the instances; nothing in it depends on the client.
 */
class DiscoverSession implements NativeApi {
  private connection: LiveConnectionLike | undefined;
  private refusal: WorkerError | undefined;
  catalog: Catalog;

  constructor(
    private readonly launch: (instanceId?: string) => LiveConnectionLike,
    private readonly changed: () => Promise<void>,
    private readonly toolsets: string[],
    private readonly readRelease?: ReleaseReader,
    readonly recordCall?: (record: CallRecord) => void,
  ) {
    this.catalog = liveCatalog([UNATTACHED_STATUS, ATTACH_TOOL], toolsets);
  }

  async attach(instanceId?: string): Promise<Record<string, unknown>> {
    const next = this.launch(instanceId);
    let hello: LiveHello;
    try {
      hello = await next.ready;
    } catch (error) {
      next.close();
      if (error instanceof WorkerError && instanceId === undefined) this.refusal = error;
      throw error;
    }
    const tools = await this.checked(next, hello);
    this.connection?.close();
    this.connection = next;
    this.refusal = undefined;
    this.catalog = liveCatalog([...tools, ATTACH_TOOL], this.toolsets);
    await this.changed();
    return {
      instance_id: hello.instanceId,
      mode: hello.mode,
      protocol: hello.protocol,
      build: hello.build,
    };
  }

  /** The editor's catalog, once its build matches this adapter's release; else it is closed. */
  private async checked(next: LiveConnectionLike, hello: LiveHello): Promise<Tool[]> {
    try {
      requireRelease(await this.readRelease?.(), hello.build);
      const tools = await catalog(hello.tools, false);
      if (!validLiveCatalog(tools.map((tool) => tool.name))) {
        throw new WorkerError("INVALID_CATALOG", "Expected a known live editor catalog");
      }
      return tools;
    } catch (error) {
      next.close();
      throw error;
    }
  }

  async request(method: string, params: Record<string, unknown> = {}): Promise<unknown> {
    if (method === "live.attach") return this.attach(String(params["instance_id"]));
    if (this.connection) return this.connection.request(method, params);
    const unattached = this.unattached();
    if (method === "live.status") return { attached: false, ...unattached };
    throw new WorkerError("LIVE_UNAVAILABLE", "No editor is attached; use live.attach", {
      ...unattached,
      outcome_unknown: false,
    });
  }

  private unattached(): { cause: unknown; instances: unknown } {
    const details = this.refusal?.details ?? {};
    return { cause: details["cause"] ?? "no_instance", instances: details["instances"] ?? [] };
  }

  close(): void {
    this.connection?.close();
  }
}

/** The part of a live connection the discover session uses. */
export interface LiveConnectionLike {
  readonly ready: Promise<LiveHello>;
  request(method: string, params?: Record<string, unknown>): Promise<unknown>;
  close(): void;
}

/** Serve --live-discover: attach to the one listening editor, or wait for live.attach.
 *
 * Args:
 *   launch: Starts the native connector, for one chosen instance or to find the only one.
 *   strict: Refuse results outside their output schema (tests).
 *   toolsets: Toolsets listed besides core; "all" lists every live tool.
 *   releaseCheck: Reads the release record of a packaged adapter; an editor whose build is not
 *     that release is refused at attach.
 *   recordCall: Told how each tool call ended, for the adapter's diagnostic log.
 * Returns:
 *   An MCP server that announces its new catalog after each attach.
 */
export async function createDiscoverServer(
  launch: (instanceId?: string) => LiveConnectionLike,
  strict = false,
  toolsets: string[] = ["all"],
  releaseCheck?: ReleaseReader,
  recordCall?: (record: CallRecord) => void,
): Promise<Server> {
  let server: Server | undefined;
  const changed = async () => {
    await server?.sendToolListChanged().catch(() => undefined);
  };
  const session = new DiscoverSession(launch, changed, toolsets, releaseCheck, recordCall);
  try {
    await session.attach();
  } catch (error) {
    if (!(error instanceof WorkerError) || error.code !== "LIVE_UNAVAILABLE") throw error;
  }
  server = serverWithTools(session, async () => session.catalog, {
    live: true,
    strict,
    listChanged: true,
  });
  return server;
}

interface Compiled {
  tool: Tool;
  input: Validator;
  output: Validator | undefined;
}

interface Catalog {
  /** Which tools the session lists and may call. */
  toolsets: ToolsetState;
  /** The detached session's toolsets, which its toolset tools switch; none in live mode. */
  state: ToolsetState | undefined;
  validators: Map<string, Compiled>;
}

/** A live catalog: the whole catalog is validated, the selected toolsets are listed. */
function liveCatalog(tools: Tool[], toolsets: string[]): Catalog {
  return compile(tools, liveToolsetState(tools, toolsets), true);
}

function compile(tools: Tool[], toolsets: ToolsetState, live: boolean): Catalog {
  const validators = new Map(
    tools.map((tool) => [
      tool.name,
      {
        tool,
        // SDK Tool permits optional undefined fields; native JSON cannot contain them.
        // fromJsonSchema compiles and validates the unchanged schema before any call.
        input: fromJsonSchema<Record<string, unknown>>(tool.inputSchema as JsonSchemaType),
        output: successValidator(tool),
      },
    ]),
  );
  return { toolsets, state: live ? undefined : toolsets, validators };
}

function catalogFailure(error: unknown): WorkerError {
  if (error instanceof WorkerError) return error;
  const reason = error instanceof Error ? error.message : String(error);
  return new WorkerError("INVALID_CATALOG", `Invalid native tool catalog: ${reason}`);
}

async function listedCatalog(load: () => Promise<Catalog>): Promise<Catalog> {
  try {
    return await load();
  } catch (error) {
    const failure = catalogFailure(error);
    throw new ProtocolError(
      ProtocolErrorCode.InternalError,
      `${failure.code}: ${failure.message}`,
      {
        code: failure.code,
        details: failure.details,
      },
    );
  }
}

async function toolsetCall(
  state: ToolsetState,
  server: Server,
  name: string,
  args: Record<string, unknown>,
): Promise<Record<string, unknown>> {
  if (name === "toolsets.list") return state.list();
  const names = args["names"] as string[];
  const changed = name === "toolsets.enable" ? state.enable(names) : state.disable(names);
  if (changed) await server.sendToolListChanged();
  return { ...state.list(), changed };
}

interface Mode {
  live: boolean;
  strict: boolean;
  /** Announce catalog changes (the detached toolsets and --live-discover attach). */
  listChanged?: boolean;
}

/** A listed tool: no output schema, which the adapter keeps for its own result checks. */
function listed(tool: Tool): Tool {
  const { outputSchema: _kept, ...entry } = tool;
  return entry;
}

/** tool.describe as a detached session answers it: every declaration also carries the
 * description, which the tool list may shorten. */
function describing(tool: Tool): Tool {
  if (tool.name !== "tool.describe" || tool.outputSchema === undefined) return tool;
  const outputSchema = structuredClone(tool.outputSchema);
  const declaration = successDeclaration(outputSchema);
  if (declaration === undefined) return tool;
  declaration["description"] = { type: "string", maxLength: 8192 };
  return { ...tool, outputSchema };
}

/** The properties of one declaration in the success shape of tool.describe. */
function successDeclaration(outputSchema: unknown): Record<string, unknown> | undefined {
  const branches = isObject(outputSchema) ? outputSchema["oneOf"] : undefined;
  let node: unknown = Array.isArray(branches) ? branches[0] : undefined;
  for (const key of ["properties", "tools", "items", "properties"]) {
    node = isObject(node) ? node[key] : undefined;
  }
  return isObject(node) ? node : undefined;
}

/** A worker's declaration with the adapter's own error codes and, from the catalog, the
 * whole description and the output schema this session checks results against. */
function declaration(tool: Record<string, unknown>, known: Tool | undefined): unknown {
  const errors = tool["errors"] as unknown[];
  const added = ADAPTER_ERRORS.filter((code) => !errors.includes(code));
  const { name, ...declared } = tool;
  return {
    name,
    description: known?.description,
    ...declared,
    outputSchema: known?.outputSchema ?? tool["outputSchema"],
    errors: [...errors, ...added],
  };
}

async function describedTools(
  state: ToolsetState,
  worker: NativeApi,
  names: string[],
): Promise<Record<string, unknown>> {
  const native = names.filter((name) => !state.isToolsetTool(name));
  const reply = native.length > 0 ? await worker.request("tool.describe", { names: native }) : {};
  const remote = isObject(reply) && Array.isArray(reply["tools"]) ? reply["tools"] : [];
  const catalog = new Map(state.all().map((tool) => [tool.name, tool]));
  const described = new Map<unknown, unknown>();
  for (const tool of remote) {
    if (!isObject(tool) || !Array.isArray(tool["errors"])) continue;
    described.set(tool["name"], declaration(tool, catalog.get(String(tool["name"]))));
  }
  return {
    tools: names.map((name) =>
      state.isToolsetTool(name) ? toolsetDeclaration(name) : described.get(name),
    ),
  };
}

function serverWithTools(worker: NativeApi, load: () => Promise<Catalog>, mode: Mode): Server {
  const { live, strict } = mode;
  const server = new Server(
    { name: "groundzero", version: "0.1.0" },
    { capabilities: { tools: live && !mode.listChanged ? {} : { listChanged: true } } },
  );
  server.onclose = () => worker.close();
  const ledger = new JobLedger();
  server.setRequestHandler("tools/list", async () => {
    const { toolsets, state } = await listedCatalog(load);
    if (state === undefined) return { tools: toolsets.enabledTools().map(listed) };
    return { tools: state.visible().map((tool) => briefListing(listed(tool))) };
  });
  server.setRequestHandler("tools/call", async (request, context) => {
    const account: CallAccount = { started: performance.now(), tool: UNKNOWN_TOOL };
    let result: CallToolResult;
    try {
      boundedResult({ content: [] }, context.mcpReq.id);
      const { toolsets, state, validators } = await load();
      const name = request.params.name;
      const compiled = validators.get(name);
      if (!compiled) throw new WorkerError("UNKNOWN_TOOL", `Unknown tool: ${name}`);
      account.tool = name;
      toolsets.requireEnabled(name);
      const args = await validArguments(compiled.input, request.params.arguments ?? {});
      const call = { state, worker, ledger, name, args, signal: context.mcpReq.signal };
      result = await conformingResult(
        { tool: compiled.tool, validator: compiled.output, args, strict },
        state?.isToolsetTool(name) === true
          ? toolResult(await toolsetCall(state, server, name, args))
          : nativeToolResult(await nativeValue(call), live),
      );
    } catch (error) {
      account.failure = errorCode(error);
      result = errorResult(error);
    }
    worker.recordCall?.(callRecord(account, context.mcpReq.id, context.mcpReq.signal));
    try {
      return boundedResult(result, context.mcpReq.id);
    } catch (error) {
      await server.close();
      throw error;
    }
  });
  return server;
}

/** The name a call record carries for a tool the catalog does not hold. */
const UNKNOWN_TOOL = "(unknown)";

interface CallAccount {
  started: number;
  /** The catalog name of the tool, which the client chose among the listed ones. */
  tool: string;
  failure?: string;
}

function callState(call: CallAccount, signal: AbortSignal): CallState {
  if (signal.aborted) return "cancelled";
  return call.failure === undefined ? "ok" : "error";
}

// A call whose MCP request was cancelled is abandoned, whatever it came to.
function callRecord(call: CallAccount, id: string | number, signal: AbortSignal): CallRecord {
  const record: CallRecord = {
    requestId: id,
    tool: call.tool,
    durationMs: Math.round(performance.now() - call.started),
    state: callState(call, signal),
  };
  if (call.failure !== undefined) record.errorCategory = call.failure;
  return record;
}

interface NativeCall {
  state: ToolsetState | undefined;
  worker: NativeApi;
  ledger: JobLedger;
  name: string;
  args: Record<string, unknown>;
  signal: AbortSignal;
}

async function nativeValue(call: NativeCall): Promise<unknown> {
  const { state, worker, ledger, name, args, signal } = call;
  if (name === "tool.describe" && state !== undefined) {
    return describedTools(state, worker, args["names"] as string[]);
  }
  return sessionResult(state, name, await ledgerRequest(worker, ledger, name, args, signal));
}

function sessionResult(state: ToolsetState | undefined, name: string, value: unknown): unknown {
  return state !== undefined && name === "runtime.inspect" ? state.sessionRuntime(value) : value;
}

// A native call whose job records go to the session ledger. A cancelled MCP request is
// abandoned, never cancelled natively: a job it started is recorded as such. After the
// worker is lost, job.status and job.list answer from the ledger, which forgets the jobs
// job.discard released.
async function ledgerRequest(
  worker: NativeApi,
  ledger: JobLedger,
  name: string,
  args: Record<string, unknown>,
  signal: AbortSignal,
): Promise<unknown> {
  try {
    const value = await worker.request(name, args);
    if (name === "job.discard") ledger.forget(String(args["job_id"]));
    else ledger.observe(value, signal.aborted);
    return name === "job.list" ? ledger.annotate(value) : value;
  } catch (error) {
    const answer = ledgerAnswer(worker, ledger, name, args, error);
    if (answer === undefined) throw error;
    return answer;
  }
}

function ledgerAnswer(
  worker: NativeApi,
  ledger: JobLedger,
  name: string,
  args: Record<string, unknown>,
  error: unknown,
): unknown {
  const loss = worker.loss?.();
  if (!(error instanceof WorkerError) || error.code !== "WORKER_UNAVAILABLE" || !loss) {
    return undefined;
  }
  if (name === "job.list") return ledger.list(args, loss);
  return name === "job.status" ? ledger.status(String(args["job_id"]), loss) : undefined;
}

async function validArguments(
  validator: Validator,
  args: Record<string, unknown>,
): Promise<Record<string, unknown>> {
  const parsed = await validator["~standard"].validate(args);
  if (parsed.issues) {
    throw new WorkerError("INVALID_ARGUMENTS", "Tool arguments do not match its input schema", {
      issues: parsed.issues.map((issue) => issue.message),
    });
  }
  return parsed.value;
}

function nativeToolResult(value: unknown, live: boolean): CallToolResult {
  if (live && isObject(value) && "image" in value) {
    throw new WorkerError("INVALID_RESULT", "Live inspection does not return image artifacts");
  }
  return toolResult(value);
}
