import type { Readable } from "node:stream";
import { CUT_MARGIN_CHARS, MAX_REDACTED_INPUT_CHARS, clipForRedaction } from "#mcp/diagnostic-log";

/** The longest line passed on, in characters, after redaction; a longer one is cut. */
export const RELAY_LINE_CHARS = 4096;
/** The most bytes one child process may pass on in its life; the rest is counted and dropped. */
export const RELAY_TOTAL_BYTES = 1024 * 1024;
const TRUNCATED = " [truncated]";

/** Where a relayed line goes: the client's standard error, and the log. */
export interface RelayOutput {
  /** The child this standard error belongs to, such as `worker`. */
  source: string;
  redact: (text: string) => string;
  /** Receives each line that is passed on, with its line ending. */
  write: (text: string) => void;
  /** Receives each line that is passed on, for the log. */
  record: (line: string) => void;
  /** Receives, once, what was dropped over the limit. */
  dropped: (lines: number, bytes: number) => void;
  limitBytes?: number;
}

/** Passes a child's standard error on line by line, so that a noisy child cannot fill a disk.
 *
 * Every line is redacted, then cut at RELAY_LINE_CHARS. A line the same as the one before is
 * not repeated: a count of repeats is passed on in its place. Once the child has passed on
 * RELAY_TOTAL_BYTES the rest is dropped, one notice says so, and `dropped` receives the totals
 * when the child's output ends. Nothing here throws into the stream that feeds it.
 */
export class StderrRelay {
  private partial = "";
  private discarding = false;
  private previous: string | undefined;
  private repeats = 0;
  private sent = 0;
  private exhausted = false;
  private droppedLines = 0;
  private droppedBytes = 0;
  private readonly limit: number;

  constructor(private readonly output: RelayOutput) {
    this.limit = output.limitBytes ?? RELAY_TOTAL_BYTES;
  }

  /** Take the next text the child wrote. */
  push(chunk: string): void {
    let data = chunk;
    if (this.discarding) {
      const newline = data.indexOf("\n");
      if (newline < 0) {
        this.drop(data.length);
        return;
      }
      this.drop(newline + 1);
      data = data.slice(newline + 1);
      this.discarding = false;
    }
    data = this.partial + data;
    let start = 0;
    for (let end = data.indexOf("\n"); end >= 0; end = data.indexOf("\n", start)) {
      this.line(data.slice(start, end));
      start = end + 1;
    }
    this.partial = data.slice(start);
    if (this.partial.length > MAX_REDACTED_INPUT_CHARS) this.overlong();
  }

  /** The child's output ended: pass on the last line and report what was dropped. */
  end(): void {
    if (this.partial !== "") this.line(this.partial);
    this.partial = "";
    this.flushRepeats();
    if (this.droppedLines > 0) this.output.dropped(this.droppedLines, this.droppedBytes);
    this.droppedLines = 0;
    this.droppedBytes = 0;
  }

  private overlong(): void {
    const kept = this.partial.slice(0, MAX_REDACTED_INPUT_CHARS - CUT_MARGIN_CHARS);
    this.drop(this.partial.length - kept.length);
    this.partial = "";
    this.discarding = true;
    this.line(kept);
  }

  private line(raw: string): void {
    const text = raw.endsWith("\r") ? raw.slice(0, -1) : raw;
    if (this.exhausted) {
      this.drop(text.length + 1, true);
      return;
    }
    if (text === this.previous) {
      this.repeats += 1;
      return;
    }
    this.flushRepeats();
    this.previous = text;
    this.pass(this.cut(this.output.redact(clipForRedaction(text))));
  }

  private cut(text: string): string {
    return text.length > RELAY_LINE_CHARS ? text.slice(0, RELAY_LINE_CHARS) + TRUNCATED : text;
  }

  private flushRepeats(): void {
    if (this.repeats === 0) return;
    const count = this.repeats;
    this.repeats = 0;
    this.pass(`(the line above was repeated ${String(count)} more times)`);
  }

  private pass(text: string): void {
    const bytes = Buffer.byteLength(text) + 1;
    if (this.exhausted || this.sent + bytes > this.limit) {
      this.stop(bytes);
      return;
    }
    this.sent += bytes;
    this.output.write(`${text}\n`);
    this.output.record(text);
  }

  private stop(bytes: number): void {
    if (!this.exhausted) {
      this.exhausted = true;
      const notice =
        `${this.output.source}: standard error passed ${String(this.limit)} bytes; ` +
        "the rest is dropped";
      this.output.write(`${notice}\n`);
      this.output.record(notice);
    }
    this.drop(bytes, true);
  }

  private drop(bytes: number, line = false): void {
    this.droppedBytes += bytes;
    if (line) this.droppedLines += 1;
  }
}

/** Feed a child's standard error through a relay until it ends or closes.
 *
 * Args:
 *   stream: The child's standard error.
 *   relay: Where its lines go.
 */
export function relayStderr(stream: Readable, relay: StderrRelay): void {
  stream.setEncoding("utf8");
  stream.on("data", (chunk: string) => relay.push(chunk));
  stream.once("end", () => relay.end());
  stream.once("close", () => relay.end());
}
