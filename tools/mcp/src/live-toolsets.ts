import type { Tool } from "@modelcontextprotocol/server";
import { ToolsetState } from "#mcp/toolsets";
import type { ToolsetDescriptor } from "#mcp/toolsets";

const CORE = "core";
const LIVE_PREFIX = "live.";

// The detached tools outside core that have a live tool, under the toolset the native catalog
// gives them. live-toolsets.test.ts compares every live tool with the census, which the census
// check ties to the native catalog, so this cannot drift from the detached toolsets.
const DETACHED_TOOLSETS: Readonly<Record<string, readonly string[]>> = {
  sheet: [
    "camera.create",
    "camera.duplicate",
    "camera.remove",
    "camera.select",
    "cells.insert",
    "cells.remove",
    "cells.replace",
    "cells.retime",
    "cells.set",
    "column.duplicate",
    "column.move",
    "level.settings.set",
    "scene.output.set",
  ],
  rigging: [
    "object.delete",
    "object.group",
    "object.handles.set",
    "object.pivot.set",
    "object.rename",
  ],
  animation: [
    "animation.delete_keys",
    "animation.duplicate_keys",
    "animation.insert_breakdown",
    "animation.move_keys",
    "animation.set_cycle",
    "animation.set_keys",
  ],
  "fx-graph": ["fx.link.remove"],
  intake: ["intake.import"],
  brushes: ["brush.stroke"],
  vector: ["vector.fill", "vector.group.create", "vector.group.remove", "vector.order.move"],
};

// Live tools whose detached tool sits in core: the core takes no new tools, so each goes to the
// non-core toolset that holds the writes of its kind (contract w5-live-drawing, AM-LD-4).
export const CORE_DETACHED_LIVE_TOOLSETS: Readonly<Record<string, string>> = {
  "live.raster.patch": "raster",
  "live.palette.update_style": "shared-library",
};

const OWNERS = new Map([
  ...Object.entries(DETACHED_TOOLSETS).flatMap(([toolset, tools]) =>
    tools.map((tool) => [LIVE_PREFIX + tool, toolset] as const),
  ),
  ...Object.entries(CORE_DETACHED_LIVE_TOOLSETS),
]);

/** The toolsets that hold live tools, core first. */
export const LIVE_TOOLSET_NAMES: readonly string[] = [
  CORE,
  ...new Set([...Object.keys(DETACHED_TOOLSETS), ...Object.values(CORE_DETACHED_LIVE_TOOLSETS)]),
];

/** The toolset of a live tool.
 *
 * Args:
 *   name: A live tool name.
 * Returns:
 *   The toolset of the detached tool it is named after (`live.cells.set` after `cells.set`),
 *   or core for a tool only the live editor has and for one whose detached tool is in core.
 */
export function liveToolset(name: string): string {
  return OWNERS.get(name) ?? CORE;
}

function liveToolsets(names: string[]): ToolsetDescriptor[] {
  return LIVE_TOOLSET_NAMES.map((toolset) => ({
    name: toolset,
    description: `The live tools of the ${toolset} toolset.`,
    tools: names.filter((name) => liveToolset(name) === toolset),
  }));
}

/** Which live tools one session lists and may call, by the detached server's rules.
 *
 * Args:
 *   tools: The tools of this session's catalog.
 *   requested: The --toolsets names; core is always enabled and "all" enables every toolset.
 * Returns:
 *   The session's toolsets; an unknown name throws UNKNOWN_TOOLSET.
 */
export function liveToolsetState(tools: Tool[], requested: string[]): ToolsetState {
  const toolsets = liveToolsets(tools.map((tool) => tool.name));
  return new ToolsetState(toolsets, tools, requested, ["all"], false);
}
