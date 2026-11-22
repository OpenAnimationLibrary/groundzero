import { WorkerError, isObject } from "#mcp/errors";
import { LIVE_DRAWING_TOOLS } from "#mcp/live-drawing-tools";
import { LIVE_FX_TOOLS } from "#mcp/live-fx-tools";
import { LIVE_INTAKE_FILE_TOOLS, LIVE_INTAKE_TOOLS } from "#mcp/live-intake-tools";
import { LIVE_RECOVERY_TOOLS } from "#mcp/live-recovery-tools";
import { LIVE_SHEET_TOOLS } from "#mcp/live-sheet-tools";

export const LIVE_REQUEST_BYTES = 64 * 1024;
export const LIVE_RESPONSE_BYTES = 1024 * 1024;
export const LIVE_PENDING_REQUESTS = 4;
/** The tools every live editor catalog carries. */
export const LIVE_CORE_TOOLS = new Set([
  "live.status",
  "live.inspect",
  "live.receipt",
  "live.capabilities",
]);
/** The tools the live core lists in every editor hello. */
export const LIVE_EDITOR_TOOLS: readonly string[] = [
  ...LIVE_CORE_TOOLS,
  "live.history.undo",
  "live.history.redo",
  "live.session.get",
  "live.session.set",
];
/** The tools the editor lists only when the person granted a folder (R-F1). */
export const LIVE_FILE_TOOLS: readonly string[] = [
  "live.document.save",
  "live.document.open",
  "live.document.hash",
];
/** The qualified tools of the live domains: each domain adds its own list here, once. */
export const LIVE_DOMAIN_TOOLS: readonly string[] = [
  ...LIVE_SHEET_TOOLS,
  ...LIVE_FX_TOOLS,
  ...LIVE_INTAKE_TOOLS,
  ...LIVE_DRAWING_TOOLS,
  ...LIVE_RECOVERY_TOOLS,
];
/** The domain tools the editor lists only when the person granted a folder (R-F1). */
export const LIVE_DOMAIN_FILE_TOOLS: readonly string[] = [...LIVE_INTAKE_FILE_TOOLS];
/** Every tool a live editor may advertise; the editor's catalog is a subset holding the core. */
export const LIVE_TOOL_NAMES = new Set([
  ...LIVE_EDITOR_TOOLS,
  ...LIVE_FILE_TOOLS,
  ...LIVE_DOMAIN_TOOLS,
  ...LIVE_DOMAIN_FILE_TOOLS,
]);

/** The exact, sorted tool names an editor's hello lists.
 *
 * Args:
 *   fileTools: Whether the person granted a folder to this live instance.
 * Returns:
 *   The core's tools, the file tools when granted, and every domain's tools.
 */
export function liveEditorCatalog(fileTools: boolean): string[] {
  return [
    ...LIVE_EDITOR_TOOLS,
    ...LIVE_DOMAIN_TOOLS,
    ...(fileTools ? [...LIVE_FILE_TOOLS, ...LIVE_DOMAIN_FILE_TOOLS] : []),
  ].sort();
}

/** Live tools the adapter answers itself under --live-discover. */
export const LIVE_ADAPTER_TOOLS = new Set(["live.attach"]);

/** Require a catalog of known, unique live tools that holds every core tool.
 *
 * Args:
 *   names: Tool names of one live catalog.
 * Returns:
 *   Whether the catalog is one an editor of this protocol can advertise.
 */
export function validLiveCatalog(names: string[]): boolean {
  const unique = new Set(names);
  return (
    unique.size === names.length &&
    names.every((name) => LIVE_TOOL_NAMES.has(name)) &&
    [...LIVE_CORE_TOOLS].every((name) => unique.has(name))
  );
}

export const LIVE_PROTOCOL = "groundzero-live-v2";
const REFUSAL_CODES = new Set([
  "protocol_mismatch",
  "build_mismatch",
  "authentication_failed",
  "live_unavailable",
  "invalid_capabilities",
  "live_security",
  "connector_io",
  "invalid_frame",
  "admission_closed",
  "no_instance",
  "several_instances",
]);
const MISMATCH_CODES = new Set(["protocol_mismatch", "build_mismatch"]);
export const LIVE_RECOVERY =
  "Reconnect to the same instance and query live.receipt with the original operation_id. " +
  "Do not blindly replay edits; a new instance requires inspection.";

/** Why a live edit's expected_fingerprint is stale; fingerprints follow the undo history. */
export type StaleTargetReason = "content_changed" | "history_changed";

/** Details of a stale_target refusal: retry with current_fingerprint after re-checking. */
export interface StaleTargetDetails {
  reason: StaleTargetReason;
  current_fingerprint: string;
  [context: string]: unknown;
}

const STALE_TARGET_REASONS = new Set<unknown>(["content_changed", "history_changed"]);

export interface LiveBuild {
  application: "groundzero";
  version: string;
  build_digest: string;
}

export interface LiveHello {
  protocol: string;
  build: LiveBuild;
  instanceId: string;
  clientId: string;
  mode: "inspect" | "edit";
  tools: unknown[];
  limits: Record<string, unknown>;
}

const uuid = /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i;
const sha256 = /^[0-9a-f]{64}$/;
const decoder = new TextDecoder("utf-8", { fatal: true });

/** Require exact envelope fields before accepting connector data.
 *
 * Args:
 *   value: Parsed native envelope.
 *   fields: Complete allowed and required key set.
 */
export function exactFields(value: Record<string, unknown>, fields: string[]): void {
  const keys = Object.keys(value);
  if (keys.length !== fields.length || keys.some((key) => !fields.includes(key))) {
    throw new Error("Unexpected live protocol envelope fields");
  }
}

function checkDepth(value: unknown, depth: number): void {
  if (depth > 24) throw new Error("Live JSON nesting exceeds 24 levels");
  if (typeof value === "number" && !Number.isFinite(value)) {
    throw new Error("Live JSON contains a non-finite number");
  }
  if (Array.isArray(value)) {
    for (const item of value) checkDepth(item, depth + 1);
  } else if (isObject(value)) {
    for (const item of Object.values(value)) checkDepth(item, depth + 1);
  }
}

/** Decode a bounded native response without evaluating or normalizing its contents.
 *
 * Args:
 *   bytes: One complete framed response body.
 * Returns:
 *   Finite JSON values within the protocol nesting limit.
 */
export function decodeLiveJson(bytes: Buffer): unknown {
  const value: unknown = JSON.parse(decoder.decode(bytes));
  checkDepth(value, 0);
  return value;
}

/** Validate the authenticated connector hello and its fixed transport contract.
 *
 * Args:
 *   value: First message forwarded after native peer authentication.
 * Returns:
 *   The instance, active permission mode, exact catalog, and advertised limits.
 */
export function liveHello(value: unknown): LiveHello {
  if (!isObject(value)) throw new Error("Expected an authenticated live hello");
  if ("refusal" in value) throw liveRefusal(value);
  exactFields(value, ["protocol", "build", "instance_id", "client_id", "mode", "tools", "limits"]);
  if (value["protocol"] !== LIVE_PROTOCOL) {
    throw new Error("Live hello uses another bridge protocol");
  }
  const mode = value["mode"];
  if (mode !== "inspect" && mode !== "edit") throw new Error("Unknown live permission mode");
  const { tools, limits } = liveCatalog(value["tools"], value["limits"]);
  return {
    protocol: LIVE_PROTOCOL,
    build: liveBuild(value["build"]),
    instanceId: liveIdentity(value["instance_id"]),
    clientId: liveIdentity(value["client_id"]),
    mode,
    tools,
    limits,
  };
}

function liveCatalog(tools: unknown, limits: unknown) {
  if (
    !Array.isArray(tools) ||
    !isObject(limits) ||
    !validLiveCatalog(tools.map((tool: unknown) => (isObject(tool) ? String(tool["name"]) : "")))
  ) {
    throw new Error("Live hello requires a known live catalog and limits");
  }
  checkLimits(limits);
  return { tools, limits };
}

function liveBuild(value: unknown): LiveBuild {
  if (!isObject(value)) throw new Error("Live build identity must be an object");
  exactFields(value, ["application", "version", "build_digest"]);
  const version = value["version"];
  const digest = value["build_digest"];
  if (
    value["application"] !== "groundzero" ||
    typeof version !== "string" ||
    version.length < 1 ||
    version.length > 64 ||
    typeof digest !== "string" ||
    !sha256.test(digest)
  ) {
    throw new Error("Invalid live build identity");
  }
  return { application: "groundzero", version, build_digest: digest };
}

function peerIdentity(value: unknown, nullableBuild: boolean): unknown {
  if (value === null) return null;
  if (!isObject(value)) throw new Error("Invalid live refusal identity");
  exactFields(value, ["protocol", "build"]);
  const protocol = value["protocol"];
  if (typeof protocol !== "string" || protocol.length < 1 || protocol.length > 64) {
    throw new Error("Invalid live refusal protocol");
  }
  const build = nullableBuild && value["build"] === null ? null : liveBuild(value["build"]);
  return { protocol, build };
}

/** Map the connector's one framed refusal, sent instead of a hello, to an MCP error.
 *
 * Args:
 *   value: The connector's first frame, holding only a refusal.
 * Returns:
 *   LIVE_INCOMPATIBLE for a protocol or build mismatch, else LIVE_UNAVAILABLE naming the cause.
 */
export function liveRefusal(value: Record<string, unknown>): WorkerError {
  const { code, message, connector, editor, instances } = refusalFields(value);
  if (MISMATCH_CODES.has(code)) {
    return new WorkerError("LIVE_INCOMPATIBLE", message, {
      cause: code,
      connector,
      editor,
      recovery: "Start the editor and the adapter from one build.",
    });
  }
  return new WorkerError("LIVE_UNAVAILABLE", message, {
    cause: code,
    outcome_unknown: false,
    instance_id: null,
    recovery: LIVE_RECOVERY,
    ...(instances === undefined ? {} : { instances }),
  });
}

function refusalDetails(details: unknown) {
  if (!isObject(details)) throw new Error("Invalid live refusal details");
  const listed = "instances" in details;
  exactFields(details, listed ? ["connector", "editor", "instances"] : ["connector", "editor"]);
  return {
    connector: peerIdentity(details["connector"], false),
    editor: peerIdentity(details["editor"], true),
    instances: listed ? instanceList(details["instances"]) : undefined,
  };
}

function instanceList(value: unknown): unknown[] {
  if (!Array.isArray(value) || value.length > 8 || !value.every(isObject)) {
    throw new Error("Invalid live instance list");
  }
  return value;
}

function refusalFields(value: Record<string, unknown>) {
  exactFields(value, ["refusal"]);
  const refusal = value["refusal"];
  if (!isObject(refusal)) throw new Error("Invalid live refusal");
  exactFields(refusal, ["code", "message", "details"]);
  const { code, message, details } = refusal;
  if (typeof code !== "string" || !REFUSAL_CODES.has(code)) {
    throw new Error("Unknown live refusal code");
  }
  if (typeof message !== "string" || message.length < 1 || message.length > 512) {
    throw new Error("Invalid live refusal message");
  }
  return { code, message, ...refusalDetails(details) };
}

function liveIdentity(value: unknown): string {
  if (typeof value !== "string" || !uuid.test(value)) {
    throw new Error("Live hello requires UUID instance and client identities");
  }
  return value;
}

function checkLimits(limits: Record<string, unknown>): void {
  if (
    limits["request_bytes"] !== LIVE_REQUEST_BYTES ||
    limits["response_bytes"] !== LIVE_RESPONSE_BYTES ||
    limits["pending_per_client"] !== LIVE_PENDING_REQUESTS
  ) {
    throw new Error("Live endpoint transport limits are incompatible");
  }
}

/** Serialize a single bounded request; transport identity is not an operation receipt.
 *
 * Args:
 *   id: Unique connection-local request identity.
 *   method: One approved live method name.
 *   params: Schema-validated arguments, including the original operation UUID for writes.
 * Returns:
 *   A four-byte big-endian header followed by at most 64 KiB of JSON.
 */
export function liveRequest(id: string, method: string, params: Record<string, unknown>): Buffer {
  if (!LIVE_TOOL_NAMES.has(method)) {
    throw new WorkerError("UNKNOWN_TOOL", "The operation is not in the live catalog");
  }
  checkDepth(params, 1);
  const body = Buffer.from(JSON.stringify({ id, method, params }));
  if (body.length > LIVE_REQUEST_BYTES) {
    throw new WorkerError("resource_limit", "Live request exceeds 64 KiB", {
      outcome: "not_started",
    });
  }
  const frame = Buffer.allocUnsafe(4 + body.length);
  frame.writeUInt32BE(body.length);
  body.copy(frame, 4);
  return frame;
}

/** Preserve a native domain failure as a structured MCP tool error.
 *
 * Args:
 *   value: Native error envelope from an authenticated connection.
 * Returns:
 *   The unchanged domain code, diagnostic, and details.
 */
export function liveError(value: unknown): WorkerError {
  if (!isObject(value)) throw new Error("Expected a structured live error");
  exactFields(value, ["code", "message", "details"]);
  if (
    typeof value["code"] !== "string" ||
    typeof value["message"] !== "string" ||
    !isObject(value["details"])
  ) {
    throw new Error("Invalid live error fields");
  }
  if (value["code"] === "stale_target") staleTargetDetails(value["details"]);
  return new WorkerError(value["code"], value["message"], value["details"]);
}

function staleTargetDetails(details: Record<string, unknown>): StaleTargetDetails {
  const { reason, current_fingerprint: current } = details;
  if (!STALE_TARGET_REASONS.has(reason) || typeof current !== "string" || !sha256.test(current)) {
    throw new Error("A stale_target error requires its reason and current fingerprint");
  }
  return details as StaleTargetDetails;
}
