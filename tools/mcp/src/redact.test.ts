import { readFileSync } from "node:fs";
import { expect, test } from "vitest";
import { REDACTION_RULES, Redactor, baseRedactor, secretValues } from "#mcp/redact";

const DIGEST = "0123456789abcdef".repeat(4);
const FARM_SECRET = "gzq-farm-secret-sentinel-0123456789";

function machine(): Redactor {
  const redactor = new Redactor("linux");
  redactor.addPlace("home", "/home/ann");
  redactor.addPlace("workspace", "/srv/shots/film one");
  redactor.addSecret(FARM_SECRET);
  redactor.addPublicDigest(DIGEST);
  return redactor;
}

test("replaces the folders it knows by their label and keeps the rest of the path", () => {
  const text = machine().text("open /home/ann/Documents/a.tnz and /srv/shots/film one/scene.tnz");
  expect(text).toBe("open [home]/Documents/a.tnz and [workspace]/scene.tnz");
});

test("a folder is replaced whole, never a longer name that starts with it", () => {
  const text = machine().text("/home/annette/x");
  expect(text).not.toContain("annette");
  expect(text).toBe("[home]/x");
});

test("hides the home folder of any person, with or without spaces in the name", () => {
  const redactor = machine();
  expect(redactor.text("/Users/bob/Music/x.wav")).toBe("[home]/Music/x.wav");
  expect(redactor.text(String.raw`C:\Users\Bob Smith\Desktop\a.tnz`)).toBe(
    String.raw`[home]\Desktop\a.tnz`,
  );
  expect(redactor.text("C:/Users/bob/a.tnz")).toBe("[home]/a.tnz");
});

test("leaves the shared and public user folders alone", () => {
  const text = "/Users/Shared/Library and C:\\Users\\Public\\x";
  expect(machine().text(text)).toBe(text);
});

test("removes a token, a farm secret, an API key, an e-mail address and a home path", () => {
  const redactor = machine();
  const planted = [
    "GROUNDZERO_TOKEN=abc123def456",
    "live token " + DIGEST.replace("0123", "4567"),
    `the farm said ${FARM_SECRET}`,
    "key sk-ant-api03-ABCDEFGHIJKLMNOPQRSTUV and ghp_" + "a1B2c3D4e5".repeat(4),
    "aws AKIAIOSFODNN7EXAMPLE",
    "mail ann.lee+tag@example.net",
    "Authorization: Bearer abcdefghijklmnop",
    "see https://ann:hunter2@example.org/x",
    '{"api_key":"abc123XYZ","name":"film"}',
    "--password hunter22 --folder x",
    "blob " + "aB3".repeat(12),
    "-----BEGIN PRIVATE KEY-----\nMIIEvQIBADANBg\n-----END PRIVATE KEY-----",
    "eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0NTY3ODkwIn0.dozjgNryP4J3jVmNHl0w5N",
  ];
  const text = redactor.text(planted.join("\n"));
  for (const sentinel of [
    "abc123def456",
    FARM_SECRET,
    DIGEST.replace("0123", "4567"),
    "ABCDEFGHIJKLMNOPQRSTUV",
    "a1B2c3D4e5",
    "AKIAIOSFODNN7EXAMPLE",
    "ann.lee",
    "abcdefghijklmnop",
    "hunter2",
    "abc123XYZ",
    "hunter22",
    "aB3aB3aB3",
    "MIIEvQIBADANBg",
    "dozjgNryP4J3jVmNHl0w5N",
  ]) {
    expect(text).not.toContain(sentinel);
  }
  expect(text).toContain('{"api_key":"[secret]","name":"film"}');
  expect(text).toContain("https://[secret]@example.org/x");
  expect(text).toContain("--password [secret] --folder x");
  expect(text).toContain("mail [email]");
});

test("keeps the build digests it was told are public and hides every other long hex value", () => {
  const redactor = machine();
  expect(redactor.text(`build digest ${DIGEST}`)).toBe(`build digest ${DIGEST}`);
  expect(redactor.text(`build digest ${DIGEST.toUpperCase()}`)).toContain(DIGEST.toUpperCase());
  expect(redactor.text(`token ${"f".repeat(64)}`)).toBe("token [secret]");
  expect(redactor.text(`one ${"e".repeat(128)}`)).toBe("one [secret]");
});

test("does not touch words and names that only resemble a secret", () => {
  const plain = [
    "keyframe=3 authority: workspace monkey",
    "abcdEFGH0123abcdEFGH0123abcdEFG",
    "this_is_a_long_but_plain_file_name_2",
    "GroundZero-0.1.0-macOS-arm64.zip",
  ].join("\n");
  expect(machine().text(plain)).toBe(plain);
});

test("hides a secret-named key's value in JSON and redacts every string and key", () => {
  const redactor = machine();
  const value = redactor.value({
    "/home/ann/x": ["/home/ann/y", { token: "plain-looking", farm_secret: { a: 1 } }],
    count: 3,
    ok: true,
    none: null,
    mail: "ann@example.com",
  });
  expect(value).toEqual({
    "[home]/x": ["[home]/y", { token: "[secret]", farm_secret: "[secret]" }],
    count: 3,
    ok: true,
    none: null,
    mail: "[email]",
  });
});

test("matches a Windows folder in either case, with either slash and doubled inside JSON", () => {
  const redactor = new Redactor("win32");
  redactor.addPlace("workspace", String.raw`C:\Shots\Film One`);
  const text = String.raw`a c:/shots/film one/a.tnz b C:\\Shots\\Film One\\b.tnz c C:\Shots\Film One\c.tnz`;
  expect(redactor.text(text)).toBe(
    String.raw`a [workspace]/a.tnz b [workspace]\\b.tnz c [workspace]\c.tnz`,
  );
});

test("ignores a file-system root and a relative folder as places", () => {
  const redactor = new Redactor("linux");
  redactor.addPlace("root", "/");
  redactor.addPlace("relative", "relative/dir");
  redactor.addPlace("empty", undefined);
  expect(redactor.text("/usr/bin relative/dir")).toBe("/usr/bin relative/dir");
});

test("an exact secret too short to be one is not hidden everywhere it appears", () => {
  const redactor = new Redactor("linux");
  redactor.addSecret("short");
  expect(redactor.text("a short word")).toBe("a short word");
});

test("takes the values of secret-named environment variables and no others", () => {
  const long = "x".repeat(40);
  const values = secretValues({
    FARM_SECRET: long,
    PATH: "/usr/bin",
    API_KEY: "short",
    GIT_AUTHOR_NAME: "Ann Lee",
    MY_AUTH_TOKEN: "abcdefgh12345678",
    AUTHORITY: "authority-value-long",
    UNSET: undefined,
  });
  expect(values).toEqual([long, "short", "abcdefgh12345678"]);
});

test("a machine redactor hides secret environment values and its own folders", () => {
  const redactor = baseRedactor({
    env: { GROUNDZERO_FARM_SECRET: FARM_SECRET },
    platform: process.platform,
    home: "/home/ann",
    adapterFile: "/opt/gz/mcp/dist/cli.js",
  });
  const text = redactor.text(`secret ${FARM_SECRET} in /home/ann/x and /opt/gz/mcp/dist/cli.js`);
  expect(text).toBe("secret [secret] in [home]/x and [adapter]/dist/cli.js");
});

test("hides the login name as a word wherever it stands and leaves its own labels alone", () => {
  const redactor = new Redactor("linux");
  redactor.addPlace("home", "/home/zoe-lee");
  redactor.addUserName("Zoe-Lee");
  redactor.addUserName("home");
  redactor.addUserName("al");
  expect(redactor.text("Welcome, zoe-lee! /home/zoe-lee/a.tnz by ZOE-LEE (zoe-leeson, al)")).toBe(
    "Welcome, [user]! [home]/a.tnz by [user] (zoe-leeson, al)",
  );
});

test("a machine redactor takes the login name from the environment and the home folder", () => {
  const redactor = baseRedactor({
    env: { USERNAME: "Jordan Pike" },
    platform: "win32",
    home: String.raw`C:\Users\Jordan Pike`,
    adapterFile: String.raw`C:\GZ\mcp\dist\cli.js`,
  });
  expect(redactor.text("session of jordan pike ended")).toBe("session of [user] ended");
  const posix = baseRedactor({
    env: { USER: "kim" },
    platform: "linux",
    home: "/export/people/kimberly",
    adapterFile: "/opt/gz/mcp/dist/cli.js",
  });
  expect(posix.text("kim and kimberly in /export/people/kimberly/x")).toBe(
    "[user] and [user] in [home]/x",
  );
});

test("a hexadecimal run named as a digest is kept and an unnamed or other-named one is not", () => {
  const redactor = new Redactor("linux");
  const run = "ab".repeat(32);
  expect(redactor.text(`{"plan_digest":"${run}"}`)).toBe(`{"plan_digest":"${run}"}`);
  expect(redactor.text(`manifest_sha256=${run}`)).toBe(`manifest_sha256=${run}`);
  expect(redactor.text(`checksum: ${run}`)).toBe(`checksum: ${run}`);
  expect(redactor.text(`digest ${run}`)).toBe("digest [secret]");
  expect(redactor.text(`nonce: ${run}`)).toBe("nonce: [secret]");
  expect(redactor.text(`digest: ${run} and token ${run}`)).toBe(
    `digest: ${run} and token [secret]`,
  );
});

test("every rule it applies is listed for the person who reads a bundle", () => {
  expect(REDACTION_RULES.length).toBeGreaterThanOrEqual(9);
  expect(REDACTION_RULES.join(" ")).toContain("e-mail");
});

interface SentinelCase {
  rule: string;
  name: string;
  input: string;
  absent: string[];
  present: string[];
}

interface Sentinels {
  rules: string[];
  cases: SentinelCase[];
  unchanged: string[];
}

// The editor's diagnostic writer applies the same rules and reads the same file in
// toonz/sources/toonz/tests/nativediagnosticswriter_test.cpp, so the two cannot drift apart.
function sharedSentinels(): Sentinels {
  const file = new URL("../fixtures/redaction-sentinels.json", import.meta.url);
  return JSON.parse(readFileSync(file, "utf8")) as Sentinels;
}

test("the shared sentinels are gone from the output and what must stay stays", () => {
  const { cases } = sharedSentinels();
  const redactor = new Redactor("linux");
  for (const planted of cases) {
    const text = redactor.text(planted.input);
    for (const gone of planted.absent) expect(text, planted.name).not.toContain(gone);
    for (const kept of planted.present) expect(text, planted.name).toContain(kept);
  }
});

test("the shared texts that are no secret come out as they went in", () => {
  const redactor = new Redactor("linux");
  for (const plain of sharedSentinels().unchanged) expect(redactor.text(plain)).toBe(plain);
});

test("the shared sentinels cover every rule they list, and each case names one of them", () => {
  const { rules, cases } = sharedSentinels();
  expect(rules.length).toBeGreaterThanOrEqual(12);
  for (const rule of rules) expect(cases.some((planted) => planted.rule === rule)).toBe(true);
  for (const planted of cases) expect(rules).toContain(planted.rule);
});
