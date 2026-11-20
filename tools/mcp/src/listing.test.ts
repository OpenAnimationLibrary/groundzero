import { expect, test } from "vitest";
import { DESCRIPTION_CONTINUES, LISTED_DESCRIPTION_LENGTH, briefListing } from "#mcp/listing";

const annotations = {
  readOnlyHint: false,
  destructiveHint: true,
  idempotentHint: true,
  openWorldHint: false,
};

function tool(description: string, inputSchema: Record<string, unknown> = {}) {
  return {
    name: "scene.rename",
    description,
    inputSchema: { type: "object" as const, ...inputSchema },
    annotations,
  };
}

test("lists names, types, enums, constants, defaults and required lists at every depth", () => {
  const key = {
    type: "object",
    required: ["kind", "frame"],
    properties: { kind: { enum: ["key"], type: "string" }, frame: { type: "integer" } },
  };
  const properties = {
    mode: { type: "string", enum: ["add", "replace"], default: "add" },
    unit: { const: "inch" },
  };
  const closed = { ...key, additionalProperties: false };
  const schema = {
    additionalProperties: false,
    required: ["mode", "rows"],
    properties: {
      ...properties,
      rows: { type: "array", items: { oneOf: [closed, { type: "null" }] } },
    },
  };
  expect(briefListing(tool("Rename", schema)).inputSchema).toEqual({
    type: "object",
    required: ["mode", "rows"],
    properties: {
      ...properties,
      rows: { type: "array", items: { oneOf: [key, { type: "null" }] } },
    },
  });
});

test("leaves out limits, the closed-object rule and property descriptions", () => {
  const schema = {
    additionalProperties: false,
    minProperties: 1,
    maxProperties: 4,
    properties: {
      name: { type: "string", minLength: 1, maxLength: 80, pattern: "^[a-z]+$" },
      opacity: { type: "number", minimum: 0, maximum: 1, description: "Zero is transparent." },
      step: { type: "integer", exclusiveMinimum: 0, exclusiveMaximum: 9, multipleOf: 2 },
      ids: {
        type: "array",
        minItems: 1,
        maxItems: 64,
        uniqueItems: true,
        items: { type: "object", additionalProperties: false, properties: {} },
      },
    },
  };
  expect(briefListing(tool("Rename", schema)).inputSchema).toEqual({
    type: "object",
    properties: {
      name: { type: "string" },
      opacity: { type: "number" },
      step: { type: "integer" },
      ids: { type: "array", items: { type: "object", properties: {} } },
    },
  });
});

test("keeps an open-object rule and properties named like the keywords it leaves out", () => {
  const schema = {
    required: ["description", "pattern"],
    properties: {
      description: { type: "string", maxLength: 4, enum: ["maxLength"], default: "maxLength" },
      pattern: { type: "object", additionalProperties: { type: "integer", minimum: 0 } },
      maximum: { type: "object", additionalProperties: true },
    },
  };
  expect(briefListing(tool("Rename", schema)).inputSchema).toEqual({
    type: "object",
    required: ["description", "pattern"],
    properties: {
      description: { type: "string", enum: ["maxLength"], default: "maxLength" },
      pattern: { type: "object", additionalProperties: { type: "integer" } },
      maximum: { type: "object", additionalProperties: true },
    },
  });
});

test("does not change the tool it is given", () => {
  const whole = tool("Rename", { properties: { name: { type: "string", maxLength: 80 } } });
  const copy = structuredClone(whole);
  briefListing(whole);
  expect(whole).toEqual(copy);
});

test("lists a description of the stated length whole", () => {
  const description = `${"a".repeat(LISTED_DESCRIPTION_LENGTH - 8)}. Whole.`;
  expect(description).toHaveLength(LISTED_DESCRIPTION_LENGTH);
  expect(briefListing(tool(description)).description).toBe(description);
});

test("lists the first sentence of a longer description", () => {
  const description = `Rename the scene. ${"Later rows never shift. ".repeat(8)}`;
  expect(briefListing(tool(description)).description).toBe(
    `Rename the scene.${DESCRIPTION_CONTINUES}`,
  );
});

test("cuts a longer first sentence at its last whole word within the stated length", () => {
  const words = "word ".repeat(40);
  const listed = briefListing(tool(`${words}end. Second sentence.`)).description;
  expect(listed).toBe(`${"word ".repeat(32).trimEnd()}...${DESCRIPTION_CONTINUES}`);
  const unbroken = briefListing(tool("x".repeat(LISTED_DESCRIPTION_LENGTH + 1))).description;
  expect(unbroken).toBe(`${"x".repeat(LISTED_DESCRIPTION_LENGTH)}...${DESCRIPTION_CONTINUES}`);
});

test("lists a tool without a description as it is", () => {
  const { description: _none, ...bare } = tool("Rename");
  expect(briefListing(bare)).toEqual(bare);
});
