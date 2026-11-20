// Live sheet tools the editor may advertise, one list per domain slice of the W4 live sheet
// contract; each slice adds its tool names to its own list only.

export const LIVE_CELLS_TOOLS: readonly string[] = [
  "live.cells.set",
  "live.cells.insert",
  "live.cells.remove",
  "live.cells.replace",
  "live.cells.retime",
];

export const LIVE_COLUMNS_TOOLS: readonly string[] = [
  "live.column.create",
  "live.column.move",
  "live.column.update",
  "live.column.delete",
  "live.column.duplicate",
];

export const LIVE_SETTINGS_TOOLS: readonly string[] = [
  "live.scene.settings",
  "live.scene.output.set",
];

export const LIVE_OBJECTS_TOOLS: readonly string[] = [
  "live.object.create",
  "live.object.rename",
  "live.object.parent",
  "live.object.delete",
  "live.object.group",
  "live.object.pivot.set",
  "live.object.handles.set",
];

export const LIVE_CAMERA_TOOLS: readonly string[] = [
  "live.camera.create",
  "live.camera.update",
  "live.camera.select",
  "live.camera.duplicate",
  "live.camera.remove",
];

export const LIVE_CURVES_TOOLS: readonly string[] = [
  "live.animation.set_keys",
  "live.animation.delete_keys",
  "live.animation.move_keys",
  "live.animation.duplicate_keys",
  "live.animation.insert_breakdown",
  "live.animation.set_cycle",
];

/** Every live sheet tool, in slice order. */
export const LIVE_SHEET_TOOLS: readonly string[] = [
  ...LIVE_CELLS_TOOLS,
  ...LIVE_COLUMNS_TOOLS,
  ...LIVE_SETTINGS_TOOLS,
  ...LIVE_OBJECTS_TOOLS,
  ...LIVE_CAMERA_TOOLS,
  ...LIVE_CURVES_TOOLS,
];
