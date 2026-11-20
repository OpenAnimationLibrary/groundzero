import type { Tool } from "@modelcontextprotocol/server";
import { isObject } from "#mcp/errors";

/** The longest tool description a detached session lists whole. */
export const LISTED_DESCRIPTION_LENGTH = 160;
/** Ends a listed description that tool.describe returns whole. */
export const DESCRIPTION_CONTINUES = " See tool.describe.";

/** Rules a call is checked against that a caller does not need to choose a tool. */
const LIMITS = new Set([
  "minLength",
  "maxLength",
  "pattern",
  "minimum",
  "maximum",
  "exclusiveMinimum",
  "exclusiveMaximum",
  "multipleOf",
  "minItems",
  "maxItems",
  "uniqueItems",
  "minProperties",
  "maxProperties",
]);
/** Keywords whose values are data or names, never schemas. */
const SCHEMA_DATA = new Set(["enum", "const", "default", "required"]);

function unlisted(keyword: string, value: unknown): boolean {
  if (keyword === "additionalProperties") return value === false;
  return keyword === "description" || LIMITS.has(keyword);
}

function listedProperties(properties: unknown): unknown {
  if (!isObject(properties)) return properties;
  const listed = Object.entries(properties).map(
    ([name, property]) => [name, listedSchema(property)] as const,
  );
  return Object.fromEntries(listed);
}

function listedSchema(schema: unknown): unknown {
  if (Array.isArray(schema)) return schema.map(listedSchema);
  if (!isObject(schema)) return schema;
  const result: Record<string, unknown> = {};
  for (const [keyword, value] of Object.entries(schema)) {
    if (unlisted(keyword, value)) continue;
    if (SCHEMA_DATA.has(keyword)) result[keyword] = value;
    else if (keyword === "properties") result[keyword] = listedProperties(value);
    else result[keyword] = listedSchema(value);
  }
  return result;
}

function listedDescription(description: string): string {
  if (description.length <= LISTED_DESCRIPTION_LENGTH) return description;
  const end = description.indexOf(". ");
  const sentence = end < 0 ? description : description.slice(0, end + 1);
  if (sentence.length <= LISTED_DESCRIPTION_LENGTH) return sentence + DESCRIPTION_CONTINUES;
  const space = description.lastIndexOf(" ", LISTED_DESCRIPTION_LENGTH);
  const cut = space > 0 ? space : LISTED_DESCRIPTION_LENGTH;
  return `${description.slice(0, cut)}...${DESCRIPTION_CONTINUES}`;
}

/** A tool as a detached session lists it: what a caller needs to choose it and form a call.
 *
 * The input schema keeps every property name, type, enum, constant, default and required
 * list, and leaves out the limits (lengths, ranges, counts, patterns), the closed-object
 * rule and the property descriptions. A description over LISTED_DESCRIPTION_LENGTH
 * characters is listed up to its first sentence, or up to its last whole word within that
 * length. tool.describe returns the whole schema and description, and calls are still
 * checked against the whole schema.
 *
 * Args:
 *   tool: The tool with its whole input schema and description.
 * Returns:
 *   The entry for tools/list.
 */
export function briefListing(tool: Tool): Tool {
  const entry = { ...tool, inputSchema: listedSchema(tool.inputSchema) as Tool["inputSchema"] };
  if (tool.description !== undefined) entry.description = listedDescription(tool.description);
  return entry;
}
