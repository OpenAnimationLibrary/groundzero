# Generated vector brushes — Grain experiment

[OpenToonz discussion 7334](https://github.com/opentoonz/opentoonz/discussions/7334#discussioncomment-20539778) by lapiz-de-color-producciones asks whether artists could vary their own shapes along a stroke. Grain isolates the placement question with one elongated diamond. It is a stroke style, so the centerline remains editable. The renderer draws the grains together. They cannot be selected individually.

## Try it

On a vector level, select a spare palette style. In the Style Editor choose **Vector → Generated → Grain**, then open **Settings**. Draw a thick S curve with changing pressure. Edit the style while watching the same stroke. Changes affect all strokes sharing that palette style.

1. Set Scatter and both rotations to 0 and both scales to 0.4. Lower Density to 0.5. Look for a narrow row of diamonds following the tangent.
2. Raise Scatter to 1, set scale to 0.08–0.32 and rotation to −45° through 45°. Try Density 4. Compare the broken edges with Chalk at a similar width.
3. Set Fade In to 0.25 and Fade Out to 0.5. Reverse the stroke direction to see which end fades. Adjust Border Fade independently.
4. Compare viewer, preview and rendered output at the same framing. Pan, zoom, duplicate a frame and reload the saved palette. Check for flicker, missing chips, stale settings and clipped marks. Use a copy of your palette. Other builds may not recognize experimental tag 202.

| Setting | Range | Meaning |
| --- | --- | --- |
| Density | 0–16 | Marks per stroke length unit, rounded up across the path. Zero hides the stroke. |
| Minimum / Maximum Scale | 0–1 | Diamond half-length as a fraction of local stroke radius. Half-width is 45% of half-length. |
| Minimum / Maximum Rotation | −180° to 180° | Angle relative to the tangent. |
| Scatter | 0–1 | Fraction of available lateral travel after reserving room for the mark. |
| Border Fade | 0–1 | Outer fraction of normalized lateral travel where opacity falls toward zero. |
| Fade In / Fade Out | 0–1 | Fractions of path length. Overlapping ramps multiply. Zero disables a ramp. |

Equal endpoints lock a value. Reversed endpoints sample the same interval in reverse. Scatter changes location, whereas Chalk's Noise control has different behavior. Narrow strokes may lose subpixel grains. Density stays constant along the path as width changes, so broad areas look sparser.

## How to add a generated style

Start in `toonz/sources/colorfx/`. Compare `TChalkStrokeStyle2` (Chalk, tag 123) with `TGrainStrokeStyle` in `strokestyles.h` and `strokestyles.cpp`.

1. Choose a unique numeric palette tag and brush ID. Check obsolete tags too. Implement cloning, main color, translated description, parameter names, types, ranges and accessors. Preserve field order in load/save. Grain stores color then nine doubles in table order, minimum before maximum. Version incompatible formats before publication.
2. Register the prototype in `colorfx.cpp` via `initColorFx()`. The Generated chooser in `../toonzqt/styleeditor.cpp` creates a style by tag. Saving selected vectors as a custom brush does not register a C++ generator.
3. For cached geometry derive from `TOptimizedStrokeStyleT<Doubles>`. Invalidate with `updateVersionNumber()` when geometry settings change. Grain samples once per equal arc-length interval with seeded jitter. It skips zero tangents and nonpositive widths and caps work at 65,536 candidates across the entire stroke.
4. In `drawStroke`, apply the current color function and multiply alpha by cached coverage. The cache stores five doubles per mark (center, half-axis, coverage). A fixed seed keeps unchanged paths repeatable. Editing length or density can redistribute every mark. Test animation before relying on temporal coherence.

## Where to go next

Keep stretched Vector brushes for continuous artwork and Trail for repeated motifs or sequences. Test a shared placement routine with a second shape before extracting a general engine. Next, try one selected vector motif with explicit origin, normalized bounds and a palette-color rule. Decide how to embed it for portable scenes and prevent recursive styles before adding multiple motifs, noise or region fills. Compare against Trail for the same motif and measure redraw cost on long strokes.
