import {
  closeSync,
  fstatSync,
  lstatSync,
  mkdirSync,
  openSync,
  readdirSync,
  renameSync,
  rmSync,
  writeSync,
} from "node:fs";
import path from "node:path";
import type { LaunchEnvironment } from "#mcp/locate";
import type { WorkspaceOrigin } from "#mcp/options";
import type { Redactor } from "#mcp/redact";
import { defaultWorkspacePath } from "#mcp/workspace";

/** One session's log: this size, then one backup of it, so a session keeps at most twice this. */
export const SESSION_LOG_BYTES = 512 * 1024;
/** The failure record every session shares, and its one backup. */
export const FAILURE_LOG_BYTES = 64 * 1024;
/** Sessions whose logs are kept, this one included; older ones are deleted when a session starts. */
export const KEPT_SESSIONS = 8;
/** The longest record, in bytes; a longer one is written as a note that it was too long. */
export const MAX_RECORD_BYTES = 16 * 1024;
/** The most characters of one text field of a record. */
export const MAX_FIELD_CHARS = 4096;
// Text is clipped before it is redacted, and a little more is dropped at the cut, so that a
// secret cut in half by the clip cannot escape a rule that needs its whole length.
export const MAX_REDACTED_INPUT_CHARS = 16 * 1024;
export const CUT_MARGIN_CHARS = 128;

export const LOG_DIRECTORY = "mcp-logs";
/** Where a session that names its own workspace keeps its logs, inside that workspace. The
 * worker reserves every `.groundzero-` name there, so no tool can read or write the logs. */
export const WORKSPACE_LOG_DIRECTORY = ".groundzero-logs";
export const FAILURE_LOG = "failures.log";
export const SESSION_LOG = /^session-\d{8}-\d{9}-\d+\.log(?:\.1)?$/u;

/** A value a record may carry: text, numbers, flags and null, never an object. */
export type LogField = string | number | boolean | null;
export type LogFields = Record<string, LogField>;

/** Whether the log is on, where it is and what it has done; shown by doctor and the bundle. */
export interface LogStatus {
  directory: string | undefined;
  enabled: boolean;
  /** Why the log is off, or the first failure that turned it off. */
  reason: string | undefined;
  written: number;
  dropped: number;
}

/** The folder of the adapter's logs for a session.
 *
 * A session in the default workspace keeps them beside it, in the per-user folder. A session
 * whose workspace the person named with `--folder` or `--workspace` keeps them inside that
 * workspace and creates nothing in the per-user folder.
 *
 * Args:
 *   environment: The environment, platform and home folder to resolve with.
 *   workspace: The session's workspace; absent for a live session, which has none.
 * Returns:
 *   `<named workspace>/.groundzero-logs` or `<per-user GroundZero folder>/mcp-logs`; throws
 *   when the home folder is unknown and the per-user folder is needed.
 */
export function logDirectory(environment: LaunchEnvironment, workspace?: WorkspaceOrigin): string {
  const flavour = environment.platform === "win32" ? path.win32 : path.posix;
  if (workspace !== undefined && workspace.source !== "default") {
    return flavour.join(workspace.path, WORKSPACE_LOG_DIRECTORY);
  }
  return flavour.join(flavour.dirname(defaultWorkspacePath(environment)), LOG_DIRECTORY);
}

/** Text safe to hand to a redactor: clipped, and cut short of a possible half secret. */
export function clipForRedaction(value: string): string {
  if (value.length <= MAX_REDACTED_INPUT_CHARS) return value;
  return value.slice(0, MAX_REDACTED_INPUT_CHARS - CUT_MARGIN_CHARS);
}

/** The redacted text, clipped first when it is long, and marked when it was clipped. */
export function redactClipped(redactor: Redactor, value: string): string {
  const clipped = clipForRedaction(value);
  return redactor.text(clipped) + (clipped.length === value.length ? "" : " [cut]");
}

/** Append-only lines in one file that never grows past its limit: when the next line would
 * pass it, the file becomes `<file>.1`, replacing the older backup, and a new file starts.
 * A failure turns the file off and is counted; it is never thrown. */
class RotatingFile {
  written = 0;
  dropped = 0;
  failure: string | undefined;
  private fd: number | undefined;
  private size = 0;
  private closed = false;

  constructor(
    private readonly file: string,
    private readonly limit: number,
    // Another process appends to a shared file, so its size is read before every line.
    private readonly shared: boolean,
  ) {}

  append(line: string): void {
    if (this.failure !== undefined || this.closed) {
      this.dropped += 1;
      return;
    }
    try {
      const bytes = Buffer.from(`${line}\n`, "utf8");
      const fd = this.roomFor(bytes.length);
      if (writeSync(fd, bytes) !== bytes.length) throw new Error("short write");
      this.size += bytes.length;
      this.written += 1;
    } catch (error) {
      this.failure = error instanceof Error ? error.message : String(error);
      this.dropped += 1;
      this.close();
    }
  }

  close(): void {
    this.closed = true;
    if (this.fd === undefined) return;
    try {
      closeSync(this.fd);
    } catch {
      // The descriptor is released either way; there is nothing to recover.
    }
    this.fd = undefined;
  }

  // The descriptor to write `length` bytes to, after rotating when they would pass the limit.
  private roomFor(length: number): number {
    const fd = this.open();
    if (this.shared) this.size = fstatSync(fd).size;
    const full = this.size > 0 && this.size + length > this.limit;
    return full ? this.rotate(fd) : fd;
  }

  private open(): number {
    if (this.fd !== undefined) return this.fd;
    this.fd = openSync(this.file, "a", 0o600);
    this.size = fstatSync(this.fd).size;
    return this.fd;
  }

  private rotate(fd: number): number {
    closeSync(fd);
    this.fd = undefined;
    renameSync(this.file, `${this.file}.1`);
    this.size = 0;
    return this.open();
  }
}

/** Delete the logs of the oldest sessions, so that `keep` sessions are left. */
function pruneSessions(directory: string, keep: number): void {
  const newest = new Map<string, number>();
  for (const name of readdirSync(directory)) {
    if (!SESSION_LOG.test(name)) continue;
    const info = lstatSync(path.join(directory, name));
    if (!info.isFile()) continue;
    const session = name.replace(/\.1$/u, "");
    newest.set(session, Math.max(newest.get(session) ?? 0, info.mtimeMs));
  }
  const stale = [...newest].sort((a, b) => b[1] - a[1]).slice(keep);
  for (const [session] of stale) {
    for (const name of [session, `${session}.1`]) {
      try {
        rmSync(path.join(directory, name), { force: true });
      } catch {
        // A log another process still holds open is left for the next session to delete.
      }
    }
  }
}

function privateDirectory(directory: string): void {
  mkdirSync(directory, { recursive: true, mode: 0o700 });
  const info = lstatSync(directory);
  if (!info.isDirectory() || info.isSymbolicLink()) {
    throw new Error(`${directory} is not a plain directory`);
  }
}

interface LogParts {
  redactor: Redactor;
  directory: string | undefined;
  session: RotatingFile | undefined;
  failures: RotatingFile | undefined;
  reason: string | undefined;
  now: () => Date;
}

/** The adapter's bounded log: one file per session and one failure record all sessions share.
 *
 * Every record is one JSON line with a time, a level and an event name; every text in it has
 * passed the redactor. The log holds what the session did, never what a call carried: no
 * arguments, scene names, file contents or environment. A write that fails turns the log off
 * and is reported by `status()`; it never throws, so a log cannot hide the failure it records.
 */
export class DiagnosticLog {
  private constructor(private readonly parts: LogParts) {}

  /** Start this process's session log in `directory`, deleting the oldest sessions' logs.
   * A folder that cannot be made or written leaves a log that is off and says why. */
  static open(
    directory: string,
    redactor: Redactor,
    now: () => Date = () => new Date(),
    pid: number = process.pid,
  ): DiagnosticLog {
    try {
      privateDirectory(directory);
      pruneSessions(directory, KEPT_SESSIONS - 1);
      // Digits only: a name that mixes letters and digits reads as a secret to the redactor.
      const digits = now().toISOString().replaceAll(/\D/gu, "");
      const stamp = `${digits.slice(0, 8)}-${digits.slice(8)}`;
      const session = new RotatingFile(
        path.join(directory, `session-${stamp}-${String(pid)}.log`),
        SESSION_LOG_BYTES,
        false,
      );
      const failures = new RotatingFile(path.join(directory, FAILURE_LOG), FAILURE_LOG_BYTES, true);
      const parts = { redactor, directory, session, failures, reason: undefined, now };
      return new DiagnosticLog(parts);
    } catch (error) {
      return DiagnosticLog.off(redactor, error instanceof Error ? error.message : String(error));
    }
  }

  /** A log that writes nothing, for a session with nowhere to write or no wish to. */
  static off(
    redactor: Redactor,
    reason: string,
    now: () => Date = () => new Date(),
  ): DiagnosticLog {
    const parts = {
      redactor,
      directory: undefined,
      session: undefined,
      failures: undefined,
      reason,
      now,
    };
    return new DiagnosticLog(parts);
  }

  /** Record something that happened. */
  event(name: string, fields: LogFields = {}): void {
    this.parts.session?.append(this.record("info", name, fields));
  }

  /** Record a failure in this session's log and in the failure record that outlives it. */
  failure(name: string, fields: LogFields = {}): void {
    const line = this.record("error", name, fields);
    this.parts.session?.append(line);
    this.parts.failures?.append(line);
  }

  status(): LogStatus {
    const { session, failures, directory, reason } = this.parts;
    const files = [session, failures].filter((file) => file !== undefined);
    const broken = files.find((file) => file.failure !== undefined);
    return {
      directory,
      enabled: session !== undefined && broken === undefined,
      reason: reason ?? broken?.failure,
      written: session?.written ?? 0,
      dropped: files.reduce((total, file) => total + file.dropped, 0),
    };
  }

  /** Release the files; a later record is dropped. */
  close(): void {
    this.parts.session?.close();
    this.parts.failures?.close();
  }

  private record(level: string, event: string, fields: LogFields): string {
    const time = this.parts.now().toISOString();
    const body: Record<string, LogField> = { t: time, level, event };
    for (const [name, value] of Object.entries(fields)) {
      body[name] =
        typeof value === "string"
          ? redactClipped(this.parts.redactor, value).slice(0, MAX_FIELD_CHARS)
          : value;
    }
    const line = JSON.stringify(body);
    if (Buffer.byteLength(line) <= MAX_RECORD_BYTES) return line;
    return JSON.stringify({ t: time, level, event, oversized_bytes: Buffer.byteLength(line) });
  }
}
