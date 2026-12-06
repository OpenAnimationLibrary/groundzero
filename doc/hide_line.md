# Hide Line Tool (experimental)

Hide Line hides parts of **vector** strokes while keeping their geometry editable.
Use **Unhide** to reveal those parts again. This port is work in progress; the
options below describe the imported implementation, not a claim that every path
has been verified in Groundzero.

The feature originates in [OpenToonz PR #6973](https://github.com/opentoonz/opentoonz/pull/6973)
by [Ahl76](https://github.com/Ahl76), imported from source commit
[`c548e09a1debad859787391d75e8732622f716af`](https://github.com/Ahl76/opentoonz/commit/c548e09a1debad859787391d75e8732622f716af)
and adapted to Groundzero. See the [port plan](development/active-opentoonz-prs.md#first-pilot-hide-line-tool)
for integration notes.

## Start with one drawing

1. Select a drawing in a vector level and choose **Hide Line Tool** from the
   toolbar (default shortcut **K**).
2. Choose a **Mode** and **Type**, then draw over or around the ink to hide.
3. Enable **View > Hide Line Indicators** (default **Shift+K**) to inspect the
   hidden portions. Enable **Unhide** and repeat the gesture to restore ink.
   Ordinary Undo/Redo is also available.

| Mode | Ink | Fill boundary |
| --- | --- | --- |
| **Invisible** (Fill-block) | Hidden | Still blocks fill, useful for an invisible closing line. |
| **Hidden** (Fill-through) | Hidden | Lets fill pass through the affected portion; filled regions may change. |

The indicators are editing guides: **solid orange** marks Invisible portions and
**dashed green** marks Hidden portions. Turning indicators off does not unhide the
ink. They are intended for the interactive viewer and are excluded from final
rendering, icons and image-pattern rendering.

## Tool options

| Option | Use |
| --- | --- |
| **Normal** | Brush over portions to hide; **Size** controls the brush area. |
| **Segment** | Cross a line to hide its touched segment between intersections or stroke ends. |
| **Freehand** | Draw a closed boundary to hide whole strokes contained within it. |
| **Lasso** | With Normal, draw a closed boundary to hide only the stroke portions inside it. |
| **Selective** | Restrict changes to strokes using the currently selected palette style. |
| **Unhide** | Remove hide information from the affected portions, restoring their ordinary ink/fill behavior. |
| **Follow Ink** | For Segment/Freehand frame-range guides, preview the affected ink rather than only the gesture outline. |
| **Frame Range** | Apply between paired gestures on existing drawings of the same level. |
| **Interpolation** | Choose Linear, Ease In, Ease Out or Ease In/Out for frame-range guide movement. |

For **Frame Range**, draw the first guide on one drawing, move to another drawing
in the same level, and draw its matching end guide. The implementation interpolates
across existing level drawings between those endpoints. Hold **Ctrl** when adding
more start guides, then draw the same number of end guides in matching order;
colored, numbered previews show the pairs. Hold **Shift** when completing the end
guides to use that endpoint as the start of another range. These extended
interactions remain experimental.

## Saving and current limits

Hide information is stored with the vector level in a new PLI data tag. Keep an
original copy when exchanging files with stock OpenToonz or older readers: they
may reject the new data or lose it when opening/resaving, and visible ink or fill
behavior may differ. A lossless round trip with those readers is not established.

Conversion to **Toonz Raster** may restore masked portions as ordinary ink. Work
on a copy and inspect the result; conversion does not preserve editable hide
ranges. Other conversion/export routes and preservation through complex editing
operations also remain to be tried in Groundzero.

No local builds or product tests were run for this initial port. Qt 6 and native
Apple silicon behavior, including the legacy OpenGL editing overlay, has not yet
been validated for this feature. Known failures and untried paths can be recorded
and improved incrementally without treating this experimental tool as complete.
