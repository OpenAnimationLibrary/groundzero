# Stroke opacity

A vector stroke has an **overall opacity** (0 to 100%, 100% by default) and
can have an **opacity envelope**, a curve that changes the opacity along the
stroke from its start to its end. The overall opacity, the envelope value and
the alpha of the palette colour multiply. A stroke at 100% with no envelope is
drawn and saved exactly as a stroke of any other drawing.

## Overall opacity

**Pump tool, Opacity Brush.** Choose **Opacity Brush** in the Pump tool's
**Mode** option. The mode uses **Size**, **Strength**, **Opacity:** (the target,
in percent) and **Along Stroke**. Dragging over strokes moves their opacity
toward the target, more at the center of the brush, so a few passes build up
the fade. A stroke is touched when any part of its width is under the brush.
Strokes of other groups and hidden zero-thickness strokes are not touched. One
undo covers the whole drag.

With **Along Stroke** on, only the part of a stroke under the brush moves
toward the target: the brush writes an opacity envelope instead of changing the
overall opacity (see "Files and older builds" for what that does to the file).

**Selection tool, Opacity.** The **Opacity:** field of the vector Selection
tool sets the opacity (percent) of the selected strokes, with undo. It also
reads the selection: it shows the shared opacity of the selected strokes,
**Mixed** when they differ, and **No selection** (disabled) when nothing is
selected. Selecting, changing frames or leaving the field without editing
changes nothing and adds no undo entry. Typing a value applies it to all the
selected strokes as one operation.

## Opacity envelope

Select vector strokes and choose **Level > Edit Stroke Opacity Envelope...**,
or the same command in the Selection tool's context menu. The curve uses the
normalized distance along each stroke: 0 is the start and 1 is the end. Drag
knots in the curve view, or edit their exact length and opacity (both 0 to 1)
in the table.

- **Add Knot** inserts a knot half way between two knots.
- **Add Step** creates two values at the same length, for a change with no
  transition.
- **Remove** deletes the selected knots.
- **Clear Envelope** removes the envelope (uniform opacity).
- **Fade In** and **Fade Out** replace it with a straight ramp up or down.

The dialog edits detached copies and shows a preview. **Cancel** leaves the
drawing, the scene's changed state and the undo history unchanged. When the
selected strokes have different envelopes, **Apply** becomes available after an
explicit edit or preset. Apply replaces the envelope on all selected strokes in
the current drawing as one undoable operation. Each stroke keeps its own
overall opacity, which multiplies its envelope. Switching frame, level, column,
scene or tool closes the editor without applying.

A valid envelope has finite knots with lengths and opacities within 0 to 1,
starts at length 0, ends at length 1, is ordered by length and has at most two
knots at any one length. An envelope holds at most 65,536 knots; the editor
adds knots up to 256 and keeps denser envelopes made by joins without
truncating them. For a step exactly at an endpoint, the outermost knot controls
the cap and the inner knot controls the adjacent segment.

### Other tools and the envelope

- **Morphing** interpolates the overall opacity and the envelope
  independently, using the union of both envelopes' knot positions so that
  steps stay steps. Hold, shrink and grow of unmatched strokes keep the source
  envelope. Because the two are separate controls, equal effective endpoint
  opacities can give a different intermediate product.
- **Cutter** and **Eraser** keep the original opacity at each surviving
  position. **Reversing** a stroke reverses the envelope and keeps the cap
  values.
- **Tape** joins keep both strokes' overall opacity and envelopes, including
  reversed endpoints. The new connecting segment interpolates between the two
  endpoint opacities. Straight extensions hold the adjoining endpoint's
  opacity; smooth extensions keep the envelope along the reshaped stroke.
  Joined strokes can fold their overall opacities into the envelope so that
  different source values stay visible.
- **Pump** width edits keep the full envelope.

A split or join that would give a stroke more than the knot limit is refused
with a message, and the drawing is left unchanged.

## Rendering

The renderer draws the stroke with its own style, then multiplies the result
once by the overall opacity and the envelope. This holds for every stroke
style (solid, outline, pattern, vector brush, MyPaint and generated styles) in
the viewers and in renders, and keeps brush spacing, decorative overlap and
translucent texture alpha. At each pixel the envelope uses the normalized
length of the closest centerline point; exact ties use the earlier position. A
stroke at opacity 0 is not drawn. A fill region under a semi-transparent stroke
is not changed.

A stroke with an overall opacity below 100% or an envelope is drawn into an
off-screen buffer first, which needs OpenGL framebuffer support. With only an
overall opacity the buffer is blended on the GPU; with an envelope the pixels
are read back and multiplied one by one, and a style whose extent is not
bounded uses the whole viewport for the buffer.

## SVG export

Centerline and outline SVG strokes keep their opacity: the palette alpha times
the overall opacity is written as `stroke-opacity` or `fill-opacity`.

SVG has no along-path opacity, so only the strokes that have an envelope are
rasterized and embedded as PNG images; every other path stays a vector. This
works for solid colour styles, raster and vector Trail pattern styles and
Circlets. A stroke with an envelope and any other stroke style makes the export
fail with a message, before the destination file is replaced. The SVG writer
option **Opacity envelope raster scale** (1 to 16, default 4) sets the pixels
per drawing unit of those images; the image is also limited to 8,190 pixels
along its longest side. The result is a visual export: the SVG importer
refuses a file that holds such images and asks for the original PLI drawing to
edit the envelopes.

## Files and older builds

- **Overall opacity** is stored in the stroke's outline options tag, only when
  it is not 100%, as a trailing value in thousandths. The PLI version does not
  change. Older builds, including stock OpenToonz, read the fields they know,
  skip the opacity, and open the drawing at full opacity. They lose the
  opacity if they save the drawing.
- **Envelopes** need PLI 150.1, which stores the knots as exact 64-bit values.
  A level is written as 150.1 when any of its drawings has an envelope, and it
  keeps that version while later drawings have none. Drawings without
  envelopes keep the version selection they had. Earlier editions reject a
  150.1 file instead of silently dropping the envelope. The Scene Checker warns
  about levels that have opacity envelopes. The reader accepts at most 65,536
  knots per stroke and rejects malformed, invalid or truncated data with an
  error.

## Limits

- The overall opacity is per stroke. Opacity that changes along a stroke needs
  an envelope.
- Vector drawings only. Raster levels have no per-stroke opacity.
- An envelope cannot be exported to SVG as vector data (see "SVG export").
- The Paint modes of the Brush (see `vector_brush_painting.md`) and Convert
  Brush Strokes to Outline Shapes (see `contour_editor.md`) turn strokes into
  filled shapes: guides with an envelope are refused by the Paint modes, and
  the conversion refuses opacity profiles that vary along a stroke.
