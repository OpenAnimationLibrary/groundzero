# Eraser and reversible lines

Press **E** for the Eraser in **Delete** mode. Press **K** to return to the
last reversible mode. The first time you use K, the defaults are **Invisible**
and **Segment**. Existing Hide Line commands and custom bindings still work.
Use **Mode** to choose what happens to the ink and **Type** to choose the
gesture. On Toonz Raster the former Lines and Areas control is called **Target**.

## Try a divider

Draw a rectangle and divide it into two with a single line. Make three
unpainted copies. Turn off gap closing and reference fills. Choose **Segment**
and cross just the divider. Fill the left half of each copy.

| Mode | Visible result | Where Fill goes | Unhide |
| --- | --- | --- | --- |
| **Delete** (default) | Divider removed | Both halves | Use Undo to recover the line |
| **Hidden** | No divider | Both halves | Restores the divider |
| **Invisible** | No divider | Left half | Restores the divider |

**Shift+K** toggles **View > Hide Line Indicators**. Orange marks Invisible
ink and patterned green marks Hidden ink. These are viewer guides. Toggle
**Unhide** in either reversible mode and repeat the gesture to reveal either
kind of ink. This preserves paint applied after the line was masked. When
working with painted vector shapes, opening a boundary can merge regions.
Use Undo to return to the earlier colors and boundaries.

## Gestures and settings

- **Segment** works on vector and Toonz Raster ink. Cross one or more arms
  or tap near one. A tie at a crossing can produce no selection. Move onto
  the arm you want and check the preview. Delete protects already masked
  portions. Applying the other reversible mode changes the overlap only.
- **Selective** uses the current palette style. On vector levels, the
  entered group and active Art Layer limit segment selection. **Savebox**
  on Toonz Raster shares the Fill preference. Segment always targets lines.
- For vector masks, **Normal** brushes over part of a line. Use **Size** to
  change the width or **Lasso** to mask the portions inside a closed guide.
  **Freehand** masks whole enclosed strokes. **Follow Ink** previews affected
  ink on Segment and Freehand range guides.
- **Rectangular** and **Polyline** are Delete gestures. On Toonz Raster the
  reversible modes use Segment only. Full-color raster keeps its ordinary
  Eraser.

For **Frame Range**, choose Linear, Ease In, Ease Out or Ease In/Out. Draw a
start guide, move to the end drawing, and draw a matching guide. In a scene,
stay in one column and level. A hold counts as a single exposure. Segment
combines hits when a drawing recurs. In the Level Strip, existing drawing IDs
determine the order. Both directions work. One Undo restores the range.
Hold **Shift** at the end to chain another range. When masking vector lines,
hold **Ctrl** to add more start guides. Match the numbered pairs in order.
Finish a range before changing tools or modes.

## Saving, converting and exchanging drawings

Groundzero stores vector masks as PLI stroke ranges. A masked Toonz Raster
drawing stores its original ink style, coverage and mode inside its TLV
frame. No transparent palette style or companion file is required. A style
edit still applies when ink is revealed. Save, close and reopen a fully
masked drawing before using the feature in production.

Whole-drawing conversion from PLI to TLV can preserve editable masks. One
Toonz Raster pixel holds a single ink, so visible ink wins at a crossing.
Between two masked samples, Invisible takes precedence to retain the fill
boundary. Drawing over a masked pixel can replace its original ink. Reducing
a selection can drop samples. A mask cannot reconstruct ink lost in those
operations. Individual-stroke transfers, effects and other export paths can
flatten the result. Inspect converted drawings with indicators and Unhide.

Keep the original PLI or TLV for editing. Stock OpenToonz and older reader
compatibility is unverified. Other readers may reject a PLI extension or
discard mask information on resave. For an appearance-only copy, render to
an RGBA image sequence such as PNG. The exported pixels carry no editable
mask or indicator colors.

## Origin

The vector feature originates in [OpenToonz PR #6973](https://github.com/opentoonz/opentoonz/pull/6973)
by [Ahl76](https://github.com/Ahl76), imported from source commit
[`c548e09a1debad859787391d75e8732622f716af`](https://github.com/Ahl76/opentoonz/commit/c548e09a1debad859787391d75e8732622f716af)
in [Groundzero #214](https://github.com/OpenAnimationLibrary/groundzero/pull/214).
