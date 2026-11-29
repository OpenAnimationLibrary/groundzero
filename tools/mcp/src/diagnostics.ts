import type { Readable } from "node:stream";
import { DiagnosticLog, logDirectory } from "#mcp/diagnostic-log";
import type { LogFields } from "#mcp/diagnostic-log";
import { processEnvironment } from "#mcp/locate";
import type { LaunchEnvironment } from "#mcp/locate";
import type { AdapterOptions, WorkspaceOrigin } from "#mcp/options";
import { baseRedactor } from "#mcp/redact";
import type { Redactor } from "#mcp/redact";
import { StderrRelay, relayStderr } from "#mcp/stderr-relay";

function writeStandardError(text: string): void {
  try {
    process.stderr.write(text);
  } catch {
    // A standard error that cannot be written to has nowhere to report that it cannot.
  }
}

/** The most characters of a request id that a call record keeps. */
export const MAX_REQUEST_ID_CHARS = 64;

/** How one tool call ended: the result reached the client, the call failed or was cancelled. */
export type CallState = "ok" | "error" | "cancelled";

/** What the adapter knows of one tool call once it is answered: never what it carried.
 *
 * The request id is the client's own, the tool is a name from the catalog, and the error
 * category is the code the client was given; neither arguments nor results are part of it.
 */
export interface CallRecord {
  requestId: string | number;
  tool: string;
  durationMs: number;
  state: CallState;
  /** The error code of a failed call; undefined for one that succeeded. */
  errorCategory?: string;
}

/** The folder that holds an application: its `.app` bundle on macOS, else its own folder. */
function applicationFolder(executable: string): string {
  const bundle = /^(.*?\.app)(?:[\\/]|$)/iu.exec(executable)?.[1];
  return bundle ?? executable.replace(/[\\/][^\\/]*$/u, "");
}

/** Teach a redactor the folders a launch was given, so that no log names them.
 *
 * Args:
 *   redactor: The redactor to teach.
 *   options: The validated launch: the application and every folder the session may use.
 */
export function addLaunchPlaces(redactor: Redactor, options: AdapterOptions): void {
  redactor.addPlace("app", applicationFolder(options.executable));
  if ("liveSession" in options) return;
  redactor.addPlace("workspace", options.workspace);
  for (const root of options.inputRoots) redactor.addPlace("input", root);
  redactor.addPlace("media-tools", options.mediaToolsDirectory);
  redactor.addPlace("lipsync-tools", options.lipsyncToolsDirectory);
  for (const root of options.sharedRoots ?? []) redactor.addPlace("shared", root.path);
  for (const root of options.outputRoots ?? []) redactor.addPlace("output", root.path);
}

/** What the adapter says about itself and its children: redacted, bounded and logged.
 *
 * Everything that reaches the client's standard error or the adapter's log passes through
 * here, so one redactor and one set of bounds govern both.
 */
export class Diagnostics {
  constructor(
    readonly redactor: Redactor,
    readonly log: DiagnosticLog,
    private readonly stderr: (text: string) => void = writeStandardError,
  ) {}

  /** Start this process's log where `logDirectory` puts it for the session's workspace: in the
   * per-user folder unless the person named the workspace. A log that cannot start is off. */
  static start(
    environment: LaunchEnvironment = processEnvironment(),
    workspace?: WorkspaceOrigin,
  ): Diagnostics {
    const redactor = baseRedactor(environment);
    try {
      const directory = logDirectory(environment, workspace);
      return new Diagnostics(redactor, DiagnosticLog.open(directory, redactor));
    } catch (error) {
      const reason = error instanceof Error ? error.message : String(error);
      return new Diagnostics(redactor, DiagnosticLog.off(redactor, reason));
    }
  }

  /** The bounds and the redaction without a log file, for a child launched outside the CLI. */
  static quiet(environment: LaunchEnvironment = processEnvironment()): Diagnostics {
    const redactor = baseRedactor(environment);
    return new Diagnostics(redactor, DiagnosticLog.off(redactor, "not started by the CLI"));
  }

  /** Redact the folders of a validated launch from now on. */
  learn(options: AdapterOptions): void {
    addLaunchPlaces(this.redactor, options);
  }

  event(name: string, fields: LogFields = {}): void {
    this.log.event(name, fields);
  }

  /** Record how one tool call ended, so that a client's request, the tool it ran, how long it
   * took and its error category can be matched with the worker's own records. */
  call(record: CallRecord): void {
    this.log.event("call", {
      request_id: String(record.requestId).slice(0, MAX_REQUEST_ID_CHARS),
      tool: record.tool,
      duration_ms: record.durationMs,
      state: record.state,
      error: record.errorCategory ?? null,
    });
  }

  /** Keep a failure in this session's log and in the record that outlives the session. */
  failure(name: string, fields: LogFields = {}): void {
    this.log.failure(name, fields);
  }

  /** Print a failure on standard error, redacted, and keep it as `failure` does. */
  report(name: string, message: string): void {
    this.stderr(`${this.redactor.text(message)}\n`);
    this.log.failure(name, { message });
  }

  /** Pass a child's standard error on, bounded and redacted, and log it. */
  relay(stream: Readable, source: string): void {
    relayStderr(
      stream,
      new StderrRelay({
        source,
        redact: (text) => this.redactor.text(text),
        write: this.stderr,
        record: (line) => this.log.event("stderr", { source, line }),
        dropped: (lines, bytes) => this.log.event("stderr.dropped", { source, lines, bytes }),
      }),
    );
  }
}
