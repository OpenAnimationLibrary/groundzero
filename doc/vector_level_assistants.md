# Draw with Vector Guides

Use a neighboring Toonz Vector drawing as a guide for a new Brush stroke.
**Vector Guides** starts off. Groundzero remembers the setting separately for
Toonz Vector, Toonz Raster and Raster brushes, independently of brush presets.

1. In scene editing mode, expose a vector drawing in the Xsheet column immediately
   to the left or right of the drawing column. Keep its camera stand visibility
   on. You can turn Preview visibility off.
2. Select the destination cell and the Brush tool. In Tool Options or Tool
   Properties, enable **Assistants**, then check **Vector Guides**. Turning off
   **Assistants** disables both kinds of guidance.
3. Start within 32 drawing units of a visible reference centerline. The range is
   measured in destination pixels for raster levels and native drawing units
   for vector levels. Move along the curve to select it.

Enabled assistants and active replicators take priority over Vector Guides.
When neither is active, the brush uses your initial direction and distance to
choose a guide. The selected curve is highlighted. Attraction builds gradually
to at most 90% and fades with distance. The brush stays on the selected curve
through crossings and can follow a closed loop repeatedly in either direction.
Keep drawing past an open end or pull away to release the guide. Lift the pen
before picking a different guide.

The brush reads the neighboring exposure at the current scene frame, including
time remapping, shape tweens and vector Action poses. It uses column placements
and destination DPI. Mask columns, empty cells, zero-opacity columns, hidden or
invisible stroke intervals, and fully transparent or zero-width lines are
ignored. The guide follows the vector geometry before effects or mesh deformation.

The reference drawing stays unchanged. Pressure, tilt, timing and brush style
still come from the Brush tool. Vector output remains editable and respects the
usual Accuracy and Smooth settings. No new scene or level data is required.

## Verification

CI covers curve selection, crossings, loops, release, sparse samples and replay
in `ui_vector_assistants`. The `brushstroke` test exercises the Brush with an
adjacent drawing, hidden lines and assistant or replicator priority.
`brushpreset` checks the default property values after loading presets.

For an interactive check, try a pressure-sensitive stroke on each destination
level type, including Pencil and MyPaint where available. Compare the result
with Vector Guides off, undo and redo, then try transformed reference columns,
different raster DPI, held exposures, remapped frames and animated vector poses.

Adapted from [OT-Dev #250](https://github.com/OpenAnimationLibrary/opentoonz-dev/pull/250)
by Rodney Baker with assistance from OpenAI Codex.
