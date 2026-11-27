import { realpathSync } from "node:fs";
import { tmpdir } from "node:os";
import path from "node:path";
import { isObject } from "#mcp/errors";
import type { LaunchEnvironment } from "#mcp/locate";

const SECRET = "[secret]";
const MAX_DEPTH = 64;
const MIN_SECRET_CHARS = 8;
const SECRET_NAME =
  "(?:token|secret|passw(?:or)?d|passphrase|credential|api[_-]?key|private[_-]?key|access[_-]?key)";
const SECRET_KEY = new RegExp(SECRET_NAME, "iu");
const NAMED_SECRET = new RegExp(
  `((?<![\\w.-])[\\w.-]*${SECRET_NAME}[\\w.-]*["']?\\s*[:=]\\s*)("[^"]*"|'[^']*'|[^\\s,;&}\\]]+)`,
  "giu",
);
const FLAG_SECRET = new RegExp(
  `(--[\\w-]*${SECRET_NAME}[\\w-]*\\s+)(?!-)("[^"]*"|'[^']*'|\\S+)`,
  "giu",
);
const PRIVATE_KEY =
  /-----BEGIN [A-Z ]*PRIVATE KEY-----[\s\S]*?(?:-----END [A-Z ]*PRIVATE KEY-----|$)/gu;
const URL_CREDENTIALS = /\b([a-z][a-z0-9+.-]*:\/\/)[^\s/@:]+:[^\s/@]+@/giu;
const AUTHORIZATION = /\b(authorization["']?\s*[:=]\s*)(?:(?:bearer|basic|token)\s+)?[^\s,;"']+/giu;
const BEARER = /\b(bearer\s+)[A-Za-z0-9._~+/=-]{8,}/giu;
const KEY_SHAPES = new RegExp(
  [
    String.raw`\b(?:sk|pk|rk)-[A-Za-z0-9_-]{16,}`,
    String.raw`\bgh[pousr]_[A-Za-z0-9]{20,}`,
    String.raw`\bgithub_pat_[A-Za-z0-9_]{20,}`,
    String.raw`\bAKIA[0-9A-Z]{16}\b`,
    String.raw`\bxox[abprs]-[A-Za-z0-9-]{10,}`,
    String.raw`\bAIza[0-9A-Za-z_-]{30,}`,
    String.raw`\bey[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{8,}`,
  ].join("|"),
  "gu",
);
const EMAIL = /(?<![A-Za-z0-9._%+-])[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)+/gu;
const WINDOWS_HOME =
  /[A-Za-z]:[\\/]+Users[\\/]+(?!(?:Public|Default|All Users)(?![\w.-]))[^\s\\/"'<>|:*?]+(?: [^\s\\/"'<>|:*?]+)*/giu;
const POSIX_HOME = /\/(?:Users|home)\/(?!(?:Shared|Public)(?![\w.-]))[^\s/\\"'`<>|:;,()[\]{}]+/gu;
const HEX_RUN = /(?<![0-9A-Fa-f])[0-9A-Fa-f]{64,}(?![0-9A-Fa-f])/gu;
// What ends the text before a hexadecimal run that its writer named a digest: a content digest
// is not a secret, and a token written in hex has no such name.
const DIGEST_LABEL = /(?:digest|sha-?256|checksum)["']?\s*[:=]\s*["']?$/iu;
const LABEL_WINDOW_CHARS = 48;
const MIN_USER_CHARS = 3;
const OPAQUE_RUN = /(?<![A-Za-z0-9_-])[A-Za-z0-9_-]{32,}(?![A-Za-z0-9_-])/gu;

/** The rules a person can read about, in the order they apply; the bundle manifest lists them. */
export const REDACTION_RULES = [
  "environment variables named like a token, secret, password or key: their values everywhere",
  "folders the session was given or installed in, the home folder and the temporary folder",
  "the home folder of any user, whatever its name, on macOS, Linux and Windows",
  "values that follow a name such as token, secret, password, api key or credential",
  "Authorization and Bearer values, private key blocks and credentials inside URLs",
  "API-key-shaped strings (sk-, ghp_, AKIA, xox, AIza, JSON web tokens)",
  "e-mail addresses",
  "the login name of the person running the session, as a word",
  "hexadecimal runs of 64 or more characters, other than values named digest, sha256 or checksum",
  "other opaque runs of 32 or more letters and digits that mix upper case, lower case and digits",
] as const;

function escaped(text: string): string {
  return text.replaceAll(/[.*+?^${}()|[\]\\]/gu, String.raw`\$&`);
}

function hiddenByKey(key: string, item: unknown): boolean {
  if (!SECRET_KEY.test(key)) return false;
  return typeof item === "string" || (typeof item === "object" && item !== null);
}

function mixedCase(run: string): boolean {
  return /\d/u.test(run) && /[a-z]/u.test(run) && /[A-Z]/u.test(run);
}

function namedDigest(whole: string, offset: number): boolean {
  return DIGEST_LABEL.test(whole.slice(Math.max(0, offset - LABEL_WINDOW_CHARS), offset));
}

function quoted(value: string): string {
  const quote = value[0];
  return quote === '"' || quote === "'" ? `${quote}${SECRET}${quote}` : SECRET;
}

interface Place {
  label: string;
  location: string;
}

/** Removes secrets and private places from text and JSON before they reach a log or a bundle.
 *
 * A place is a folder the session was given, installed in or runs from; it is replaced by its
 * label, so `/Users/ann/Shots/a.tnz` becomes `[workspace]/a.tnz` and the structure that helps a
 * reader stays. Secrets are replaced by `[secret]`. The rules over-redact on purpose: a
 * diagnostic that hides a harmless string is better than one that carries a credential.
 */
export class Redactor {
  private readonly places: Place[] = [];
  private readonly secrets = new Set<string>();
  private readonly publicDigests = new Set<string>();
  private readonly userNames = new Set<string>();
  private placeRegex: RegExp | undefined;
  private userRegex: RegExp | undefined;
  private readonly foldCase: boolean;
  private readonly windows: boolean;

  /** A redactor for paths spelled the way this platform spells them. */
  constructor(platform: NodeJS.Platform) {
    this.windows = platform === "win32";
    this.foldCase = this.windows || platform === "darwin";
  }

  /** Replace this folder, and everything below it, by `[label]`.
   *
   * Args:
   *   label: A short name without brackets, such as `workspace`.
   *   location: An absolute path; a file-system root, a drive root and a relative path are
   *     ignored, since replacing them would hide every path.
   */
  addPlace(label: string, location: string | undefined): void {
    const trimmed = this.usable(location);
    if (trimmed === undefined || this.places.some((place) => place.location === trimmed)) return;
    this.places.push({ label, location: trimmed });
    this.placeRegex = undefined;
  }

  /** Replace every occurrence of this exact value, whatever it looks like. */
  addSecret(value: string | undefined): void {
    if (value !== undefined && value.length >= MIN_SECRET_CHARS) this.secrets.add(value);
  }

  /** Replace this login name wherever it stands as a word, outside a path too.
   *
   * A name shorter than three characters is ignored: it would hide too much of every line. A
   * word inside brackets is left alone, so the labels this redactor writes stay readable. */
  addUserName(name: string | undefined): void {
    const trimmed = name?.trim();
    if (trimmed === undefined || [...trimmed].length < MIN_USER_CHARS) return;
    this.userNames.add(trimmed.toLowerCase());
    this.userRegex = undefined;
  }

  /** Keep this 64-digit hexadecimal value: it names a build and is not a credential. */
  addPublicDigest(value: string): void {
    this.publicDigests.add(value.toLowerCase());
  }

  /** The text with every secret and private place replaced. */
  text(value: string): string {
    let result = value;
    for (const secret of [...this.secrets].sort((a, b) => b.length - a.length)) {
      result = result.replaceAll(secret, SECRET);
    }
    result = this.replacePlaces(result);
    result = result.replaceAll(WINDOWS_HOME, "[home]").replaceAll(POSIX_HOME, "[home]");
    return this.replacePatterns(this.replaceUsers(result));
  }

  /** A copy of a JSON value with every string, and every object key, redacted; the string or
   * structure under a key named like a secret is replaced whole. */
  value<T>(input: T, depth = 0): T {
    if (typeof input === "string") return this.text(input) as T;
    if (depth > MAX_DEPTH) return "[too deep]" as T;
    if (Array.isArray(input)) return input.map((item) => this.value(item, depth + 1)) as T;
    if (!isObject(input)) return input;
    const copy: Record<string, unknown> = {};
    for (const [key, item] of Object.entries(input)) {
      copy[this.text(key)] = hiddenByKey(key, item) ? SECRET : this.value(item, depth + 1);
    }
    return copy as T;
  }

  // The location without a trailing separator, or undefined when it is no folder worth hiding.
  private usable(location: string | undefined): string | undefined {
    if (location === undefined) return undefined;
    const flavour = this.windows ? path.win32 : path.posix;
    if (!flavour.isAbsolute(location) && !path.win32.isAbsolute(location)) return undefined;
    const trimmed = location.replace(/[\\/]+$/u, "");
    return trimmed.length < 2 || flavour.parse(location).root === location ? undefined : trimmed;
  }

  private replacePatterns(value: string): string {
    return value
      .replaceAll(PRIVATE_KEY, SECRET)
      .replaceAll(URL_CREDENTIALS, `$1${SECRET}@`)
      .replaceAll(AUTHORIZATION, `$1${SECRET}`)
      .replaceAll(BEARER, `$1${SECRET}`)
      .replaceAll(NAMED_SECRET, (_all, name: string, secret: string) => name + quoted(secret))
      .replaceAll(FLAG_SECRET, (_all, name: string, secret: string) => name + quoted(secret))
      .replaceAll(KEY_SHAPES, SECRET)
      .replaceAll(EMAIL, "[email]")
      .replaceAll(HEX_RUN, (run: string, offset: number, whole: string) =>
        this.publicDigests.has(run.toLowerCase()) || namedDigest(whole, offset) ? run : SECRET,
      )
      .replaceAll(OPAQUE_RUN, (run) => (mixedCase(run) ? SECRET : run));
  }

  private replaceUsers(value: string): string {
    if (this.userNames.size === 0) return value;
    this.userRegex ??= new RegExp(
      `(?<![\\p{L}\\p{N}_\\[])(?:${[...this.userNames]
        .sort((a, b) => b.length - a.length)
        .map(escaped)
        .join("|")})(?![\\p{L}\\p{N}_\\]])`,
      "giu",
    );
    return value.replaceAll(this.userRegex, "[user]");
  }

  private replacePlaces(value: string): string {
    const pattern = this.placePattern();
    if (pattern === undefined) return value;
    return value.replaceAll(pattern, (match: string) => {
      const found = this.places.find((place) => this.same(match, place.location));
      return `[${found?.label ?? "folder"}]`;
    });
  }

  private same(match: string, location: string): boolean {
    const normal = (value: string) => {
      const slashed = value.replaceAll(/\\+/gu, "/");
      return this.foldCase ? slashed.toLowerCase() : slashed;
    };
    return normal(match) === normal(location);
  }

  private placePattern(): RegExp | undefined {
    if (this.places.length === 0) return undefined;
    this.placeRegex ??= new RegExp(
      `(?:${this.spellings().join("|")})(?![A-Za-z0-9_.-])`,
      this.foldCase ? "giu" : "gu",
    );
    return this.placeRegex;
  }

  // Each place as written, with forward slashes, with backslashes and, on Windows, with the
  // doubled backslashes that a path takes inside JSON text, longest first.
  private spellings(): string[] {
    const spelled = new Set<string>();
    for (const { location } of this.places) {
      spelled.add(escaped(location));
      if (!this.windows) continue;
      const slashed = location.replaceAll("\\", "/");
      spelled.add(escaped(slashed));
      spelled.add(escaped(slashed.replaceAll("/", "\\")));
      spelled.add(escaped(slashed.replaceAll("/", "\\\\")));
    }
    return [...spelled].sort((a, b) => b.length - a.length);
  }
}

const SECRET_VARIABLE =
  /(?:token|secret|passw(?:or)?d|passphrase|credential|auth(?!or)|(?:api|private|access|secret)[_-]?key)/iu;

/** The values of the environment variables whose names mark them as secrets. */
export function secretValues(env: Record<string, string | undefined>): string[] {
  const values: string[] = [];
  for (const [name, value] of Object.entries(env)) {
    if (value !== undefined && SECRET_VARIABLE.test(name)) values.push(value);
  }
  return values;
}

function canonical(location: string): string | undefined {
  try {
    return realpathSync(location);
  } catch {
    return undefined;
  }
}

/** A redactor that knows the machine: the home and temporary folders, the folders this adapter
 * runs from and every secret-named environment variable.
 *
 * Args:
 *   environment: The environment, platform, home folder and adapter location.
 * Returns:
 *   A redactor to which a session adds the folders it is given.
 */
export function baseRedactor(environment: LaunchEnvironment): Redactor {
  const redactor = new Redactor(environment.platform);
  for (const value of secretValues(environment.env)) redactor.addSecret(value);
  const flavour = environment.platform === "win32" ? path.win32 : path.posix;
  for (const name of [
    environment.env["USER"],
    environment.env["USERNAME"],
    environment.env["LOGNAME"],
    flavour.basename(environment.home),
  ]) {
    redactor.addUserName(name);
  }
  const mcp = flavour.dirname(flavour.dirname(environment.adapterFile));
  const places: [string, string][] = [
    ["home", environment.home],
    ["adapter", mcp],
    ["tmp", tmpdir()],
  ];
  for (const [label, location] of places) {
    redactor.addPlace(label, location);
    redactor.addPlace(label, canonical(location));
  }
  return redactor;
}
