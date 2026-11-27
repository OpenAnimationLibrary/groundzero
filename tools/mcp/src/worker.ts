import { spawn } from "node:child_process";
import type { ChildProcess } from "node:child_process";
import type { ChildProcessWithoutNullStreams } from "node:child_process";
import { randomUUID } from "node:crypto";
import { fileURLToPath } from "node:url";
import { Diagnostics } from "#mcp/diagnostics";
import { WorkerError, isObject } from "#mcp/errors";
import type { LossCause, WorkerLoss } from "#mcp/jobs-ledger";
import type { WorkerOptions } from "#mcp/options";

export const MAX_FRAME_BYTES = 8 * 1024 * 1024;
const MAX_REQUEST_BYTES = 256 * 1024;
const MAX_PENDING_REQUESTS = 16;
// Longer than the native worker's own 3 s shutdown deadline after end of input, so the
// worker ends itself, having removed what it must, before any signal is sent.
export const CLOSE_GRACE_MS = 4_000;
const decoder = new TextDecoder("utf-8", { fatal: true });

interface PendingRequest {
  resolve: (value: unknown) => void;
  reject: (error: Error) => void;
  timeout: ReturnType<typeof setTimeout>;
  tool: string;
  operationId: string | undefined;
}

/** A write that was sent and not answered when its worker was lost. */
export interface PendingOperation {
  tool: string;
  operation_id: string;
}

const LOST_RECOVERY =
  "Do not replay writes in this session. Start a new session on the same workspace and " +
  "call operation.status for each operation_id in pending_operations: the workspace " +
  "journal tells whether it completed, failed or was interrupted";

function nativeError(value: unknown): WorkerError {
  if (!isObject(value) || typeof value["code"] !== "string") {
    throw new Error("Expected a structured native error");
  }
  if (typeof value["message"] !== "string" || !isObject(value["details"])) {
    throw new Error("Expected an error message and details object");
  }
  return new WorkerError(value["code"], value["message"], value["details"]);
}

/** A bounded, private NDJSON connection to exactly one native worker process. */
export class WorkerConnection {
  private readonly child: ChildProcessWithoutNullStreams;
  private buffer: Buffer = Buffer.alloc(0);
  private readonly pending = new Map<string, PendingRequest>();
  private failure: WorkerError | undefined;
  private shutdownTimer: ReturnType<typeof setTimeout> | undefined;
  private nativeExit: string | undefined;
  private lossCause: LossCause | undefined;
  private killed = false;
  private exitCode: number | null = null;
  private exitSignal: string | null = null;

  /** Own a started worker or supervisor, the leader of its own process group.
   *
   * Args:
   *   child: The process this adapter started.
   *   timeoutMs: Upper bound for one native response.
   *   supervised: Whether the child is the POSIX helper supervisor.
   *   diagnostics: Where the worker's exit and loss are recorded; nowhere when absent.
   */
  constructor(
    child: ChildProcess,
    private readonly timeoutMs = 120_000,
    private readonly supervised = false,
    private readonly diagnostics?: Diagnostics,
  ) {
    requirePipes(child);
    this.child = child;
    child.stdout.on("data", (chunk: Buffer) => this.receive(chunk));
    child.stdout.on("error", (error: Error) => this.fail(error.message));
    child.stdin.on("error", (error: Error) => this.fail(error.message));
    child.on("error", (error: Error) => this.fail(error.message, "worker_exit"));
    child.on("message", (message: unknown) => {
      if (!isObject(message) || message["type"] !== "native-exit") return;
      this.nativeExit =
        `Native worker exited (code ${String(message["code"])}, ` +
        `signal ${String(message["signal"])})`;
    });
    child.on("exit", () => {
      if (this.shutdownTimer) clearTimeout(this.shutdownTimer);
    });
    child.on("close", (code, signal) => {
      this.exitCode = code;
      this.exitSignal = signal;
      this.diagnostics?.event("worker.exit", { code, signal });
      this.fail(
        this.nativeExit ?? `Worker exited (code ${String(code)}, signal ${String(signal)})`,
        "worker_exit",
      );
    });
  }

  /** Send one request without retrying an operation whose outcome may be unknown.
   *
   * Args:
   *   method: Exact native operation name.
   *   params: JSON arguments validated against the operation's schema.
   * Returns:
   *   The native result, or a rejected promise carrying a structured WorkerError.
   */
  request(method: string, params: Record<string, unknown> = {}): Promise<unknown> {
    if (this.failure) return Promise.reject(this.failure);
    if (this.pending.size >= MAX_PENDING_REQUESTS) {
      return Promise.reject(new WorkerError("BUSY", "Too many pending native operations"));
    }
    const id = randomUUID();
    const frame = `${JSON.stringify({ id, method, params })}\n`;
    if (Buffer.byteLength(frame) > MAX_REQUEST_BYTES) {
      return Promise.reject(new WorkerError("LIMIT_EXCEEDED", "Request exceeds 256 KiB"));
    }
    const operation = params["operation_id"];
    const operationId = typeof operation === "string" ? operation : undefined;
    return new Promise((resolve, reject) => {
      const timeout = setTimeout(
        () => this.fail(`Timed out waiting for ${method}`, "request_timeout"),
        this.timeoutMs,
      );
      this.pending.set(id, { resolve, reject, timeout, tool: method, operationId });
      this.child.stdin.write(frame, (error) => {
        if (error) this.fail(`Cannot write native request: ${error.message}`);
      });
    });
  }

  /** Close the private worker when the MCP client disconnects.
   *
   * The worker sees the end of its input, as when run directly, so it can cancel renders and
   * remove their partial output itself; it is stopped by signal only after a short grace period.
   */
  close(): void {
    this.fail("MCP connection closed", "client_disconnect", true);
  }

  /** How the worker was lost, once it was; undefined while it serves. */
  loss(): WorkerLoss | undefined {
    if (!this.lossCause) return undefined;
    return {
      cause: this.lossCause,
      adapter_killed_worker: this.killed,
      exit_code: this.exitCode,
      signal: this.exitSignal,
    };
  }

  private fail(message: string, cause: LossCause = "protocol_failure", graceful = false): void {
    if (this.failure) return;
    this.lossCause = cause;
    const operations = this.pendingOperations();
    this.failure = new WorkerError("WORKER_UNAVAILABLE", message, {
      outcome_unknown: this.pending.size > 0,
      pending_operations: operations,
      recovery: LOST_RECOVERY,
    });
    this.recordLoss(message, cause, operations.length);
    for (const pending of this.pending.values()) {
      clearTimeout(pending.timeout);
      pending.reject(this.failure);
    }
    this.pending.clear();
    this.buffer = Buffer.alloc(0);
    if (this.child.exitCode !== null || this.child.signalCode !== null) return;
    if (!graceful) {
      this.stop();
      return;
    }
    this.child.stdin.end();
    this.shutdownTimer = setTimeout(() => this.stop(), CLOSE_GRACE_MS);
    this.shutdownTimer.unref();
  }

  // A closed connection is an event; any other loss is a failure the failure record keeps.
  private recordLoss(message: string, cause: LossCause, writes: number): void {
    const fields = { cause, message, pending_requests: this.pending.size, pending_writes: writes };
    if (cause === "client_disconnect") this.diagnostics?.event("worker.closed", fields);
    else this.diagnostics?.failure("worker.lost", fields);
  }

  // The writes sent and not answered, which a later session settles by operation_id.
  private pendingOperations(): PendingOperation[] {
    const operations: PendingOperation[] = [];
    for (const pending of this.pending.values()) {
      if (pending.operationId === undefined) continue;
      operations.push({ tool: pending.tool, operation_id: pending.operationId });
    }
    return operations;
  }

  private stop(): void {
    if (this.supervised) {
      this.stopSupervisor();
      return;
    }
    this.signal("SIGTERM");
    this.shutdownTimer = setTimeout(() => this.signal("SIGKILL"), 2_000);
    this.shutdownTimer.unref();
  }

  private stopSupervisor(): void {
    if (!this.child.connected) {
      this.signal("SIGTERM");
      return;
    }
    this.killed = true;
    this.child.send("stop", (error: Error | null) => {
      if (error) this.signal("SIGTERM");
    });
  }

  // Signals go only through the child's handle and only before it is reaped: an unreaped
  // child keeps its process ID, and so the ID of the group it leads, from being reused.
  // Node reaps a child and records its exit status in one step, so there is no window.
  private signal(name: NodeJS.Signals): void {
    if (this.child.exitCode !== null || this.child.signalCode !== null) return;
    this.killed = true;
    this.child.kill(name);
  }

  private receive(chunk: Buffer): void {
    if (this.failure) return;
    this.buffer = Buffer.concat([this.buffer, chunk]);
    let newline = this.buffer.indexOf(10);
    while (newline >= 0) {
      if (newline > MAX_FRAME_BYTES) return this.fail("Native response exceeds 8 MiB");
      const frame = this.buffer.subarray(0, newline);
      this.buffer = this.buffer.subarray(newline + 1);
      try {
        this.respond(JSON.parse(decoder.decode(frame)) as unknown);
      } catch (error) {
        return this.fail(`Invalid native response: ${String(error)}`);
      }
      if (this.failure) return;
      newline = this.buffer.indexOf(10);
    }
    if (this.buffer.length > MAX_FRAME_BYTES) this.fail("Native response exceeds 8 MiB");
  }

  private respond(value: unknown): void {
    if (!isObject(value) || typeof value["id"] !== "string") {
      throw new Error("Expected an object with a string request id");
    }
    const pending = this.pending.get(value["id"]);
    if (!pending) throw new Error("Unknown or repeated native request id");
    if ("result" in value === "error" in value) {
      throw new Error("Expected exactly one of result and error");
    }
    if ("error" in value) {
      pending.reject(nativeError(value["error"]));
    } else {
      pending.resolve(value["result"]);
    }
    clearTimeout(pending.timeout);
    this.pending.delete(value["id"]);
  }
}

function requirePipes(child: ChildProcess): asserts child is ChildProcessWithoutNullStreams {
  if (!child.stdin || !child.stdout || !child.stderr) {
    throw new Error("The native worker requires private stdio pipes");
  }
}

/** Return the native worker arguments that fix every filesystem grant at launch.
 *
 * Args:
 *   options: Validated canonical workspace, input, media, lip-sync and shared-root grants.
 * Returns:
 *   Arguments after the executable: the launch authority, always explicit, then the roots,
 *   read-only shared roots unless granted for writing.
 */
export function workerArguments(options: WorkerOptions): string[] {
  const args = ["--automation-worker", "--workspace", options.workspace];
  args.push("--grants", options.grants.join(","), "--domains", options.domains.join(","));
  for (const root of options.inputRoots) args.push("--input-root", root);
  if (options.mediaToolsDirectory) args.push("--media-tools", options.mediaToolsDirectory);
  if (options.mediaToolsSha256) args.push("--media-tools-sha256", options.mediaToolsSha256);
  if (options.lipsyncToolsDirectory) args.push("--lipsync-tools", options.lipsyncToolsDirectory);
  if (options.lipsyncToolsSha256) args.push("--lipsync-tools-sha256", options.lipsyncToolsSha256);
  return [...args, ...sharedRootArguments(options), ...outputRootArguments(options)];
}

/** Shared roots, read-only unless a write role is named. */
function sharedRootArguments(options: WorkerOptions): string[] {
  const roots = options.sharedRoots ?? [];
  const writes = roots.filter((root) => root.writable);
  return [
    ...roots.flatMap((root) => ["--shared-root", `${root.role}=${root.path}`]),
    ...writes.flatMap((root) => ["--shared-write", root.role]),
  ];
}

/** Output roots, with the removal grant where it was given. */
function outputRootArguments(options: WorkerOptions): string[] {
  const roots = options.outputRoots ?? [];
  const modify = roots.filter((root) => root.modify);
  return [
    ...roots.flatMap((root) => ["--output-root", `${root.name}=${root.path}`]),
    ...modify.flatMap((root) => ["--output-modify", root.name]),
  ];
}

/** Spawn the configured executable with filesystem grants fixed in its arguments.
 *
 * Args:
 *   options: Validated executable and canonical workspace and input directories.
 *   diagnostics: Where the worker's standard error and loss go; its standard error is bounded
 *     and redacted either way.
 * Returns:
 *   A private connection owned by the caller until close.
 */
export function launchWorker(
  options: WorkerOptions,
  diagnostics: Diagnostics = Diagnostics.quiet(),
): WorkerConnection {
  const args = workerArguments(options);
  const supervised = process.platform !== "win32";
  const command = supervised ? process.execPath : options.executable;
  const launchArgs = supervised
    ? [fileURLToPath(new URL("./supervisor.js", import.meta.url)), options.executable, ...args]
    : args;
  const child = spawn(command, launchArgs, {
    cwd: options.workspace,
    stdio: supervised ? ["pipe", "pipe", "pipe", "ipc"] : ["pipe", "pipe", "pipe"],
    detached: supervised,
    windowsHide: true,
    shell: false,
  });
  requirePipes(child);
  diagnostics.relay(child.stderr, "worker");
  diagnostics.event("worker.launch", { supervised });
  return new WorkerConnection(child, 120_000, supervised, diagnostics);
}
