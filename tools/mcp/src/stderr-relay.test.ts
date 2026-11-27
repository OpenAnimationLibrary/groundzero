import { once } from "node:events";
import { PassThrough } from "node:stream";
import { expect, test } from "vitest";
import { Redactor } from "#mcp/redact";
import { RELAY_LINE_CHARS, StderrRelay, relayStderr } from "#mcp/stderr-relay";

function relay(limitBytes?: number) {
  const written: string[] = [];
  const recorded: string[] = [];
  const dropped: [number, number][] = [];
  const redactor = new Redactor("linux");
  const instance = new StderrRelay({
    source: "worker",
    redact: (text) => redactor.text(text),
    write: (text) => written.push(text),
    record: (line) => recorded.push(line),
    dropped: (lines, bytes) => dropped.push([lines, bytes]),
    ...(limitBytes === undefined ? {} : { limitBytes }),
  });
  return { instance, written, recorded, dropped };
}

test("passes whole lines on across chunk boundaries, with their line endings", () => {
  const { instance, written } = relay();
  instance.push("first li");
  instance.push("ne\nsecond\r\nthird");
  instance.end();
  expect(written).toEqual(["first line\n", "second\n", "third\n"]);
});

test("redacts each line before it is passed on or recorded", () => {
  const { instance, written, recorded } = relay();
  instance.push("token=abc123secretvalue in /Users/zed/x\n");
  expect(written).toEqual(["token=[secret] in [home]/x\n"]);
  expect(recorded).toEqual(["token=[secret] in [home]/x"]);
});

test("a line repeated is passed on once, with how many times it came again", () => {
  const { instance, written } = relay();
  instance.push("same\nsame\nsame\nsame\nother\nx\nx\nx");
  instance.end();
  expect(written).toEqual([
    "same\n",
    "(the line above was repeated 3 more times)\n",
    "other\n",
    "x\n",
    "(the line above was repeated 2 more times)\n",
  ]);
});

test("a flood of one line passes on two lines", () => {
  const { instance, written } = relay();
  instance.push("boom\n".repeat(100_000));
  instance.end();
  expect(written).toEqual(["boom\n", "(the line above was repeated 99999 more times)\n"]);
});

test("a long line is cut and marked", () => {
  const { instance, written } = relay();
  instance.push(`${"q".repeat(RELAY_LINE_CHARS + 900)}\n`);
  expect(written).toEqual([`${"q".repeat(RELAY_LINE_CHARS)} [truncated]\n`]);
});

test("a line with no end is cut where it stands and the rest of it is dropped", () => {
  const { instance, written } = relay();
  instance.push("q".repeat(40_000));
  instance.push("more of the same line\nnext\n");
  expect(written).toEqual([`${"q".repeat(RELAY_LINE_CHARS)} [truncated]\n`, "next\n"]);
});

test("stops at its byte limit, says so once and reports what it dropped", () => {
  const { instance, written, recorded, dropped } = relay(1000);
  for (let index = 0; index < 100; index += 1) {
    instance.push(`${String(index).padStart(3, "0")}-${"z".repeat(46)}\n`);
  }
  instance.end();
  const notices = written.filter((line) => line.includes("the rest is dropped"));
  expect(notices).toHaveLength(1);
  expect(notices[0]).toContain("worker: standard error passed 1000 bytes");
  const passed = written.filter((line) => !line.includes("the rest is dropped"));
  expect(passed.join("")).toHaveLength(19 * 51);
  expect(recorded).toHaveLength(19 + 1);
  expect(dropped).toEqual([[81, 81 * 51]]);
  instance.end();
  expect(dropped).toHaveLength(1);
});

test("feeds a stream through the relay until it ends, joining split characters", async () => {
  const { instance, written } = relay();
  const stream = new PassThrough();
  relayStderr(stream, instance);
  stream.write("a\nb");
  stream.write(Buffer.from([0xc3]));
  stream.write(Buffer.from([0xa9, 0x0a]));
  stream.end();
  await once(stream, "end");
  expect(written).toEqual(["a\n", "bé\n"]);
});
