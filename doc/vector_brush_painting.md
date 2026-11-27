# Brush Paint modes

The vector Brush has a **Paint** option with five values:

- **Normal** (the default): the Brush adds a line, and the **Draw Order**
  option (Over All, Under All, Palette Order) says where the new stroke goes.
- **Paint Fills**: the stroke you draw becomes a filled shape that is put
  **under the lines** of the drawing, so the existing lines stay on top, as if
  you painted the colours under the inks.
- **Paint Behind**: the same filled shape, put **behind everything** in the
  drawing. It only shows where the drawing was empty.
- **Paint Inside**: the stroke paints only inside the editable filled region
  where it starts.
- **Paint Selection**: the stroke paints only inside the strokes and closed
  shapes you selected with the Selection tool before switching to Brush.

Each of the four paint modes produces editable, grouped vector fill contours.
The Paint option is on the Brush tool options bar, next to **Draw Order**
(vector levels only), and in the Tool Properties panel with the other Brush
options. The other brushes (Toonz Raster, Raster, MyPaint) do not have it.

## Paint Fills and Paint Behind

When you lift the pen, the stroke is turned into the shape it draws, the same
shape that **Level > Optimize > Convert Brush Strokes to Outline Shapes** makes
(see `contour_editor.md`): a closed outline that follows the visible edge of
the stroke, with its caps and joins, and that is filled with the current
style. The brush stroke itself is not kept. The shape follows the width of the
stroke at every point, so **Pressure** and **Fluid Width** change its shape as
they change the width of a normal stroke.

- **Paint Fills** puts the shape just below the lowest Line Art stroke (the
  lowest stroke that has some width), or on top when the drawing has no Line
  Art. The areas of the drawing inside the shape take the current style, also
  those that already had a fill: you paint over the fills, never over the
  lines.
- **Paint Behind** puts the shape at the bottom of the drawing. Inside the
  shape only the areas that had no fill take the current style; areas that
  were already filled keep their colour, because they are in front of it.

Each stroke is one undo step. Undo removes the shape and gives back the fills
that were there before.

### Difference from Under All

**Under All** is a Draw Order of the Normal mode: it puts the brush stroke,
which is still a line, at the bottom of the drawing. The line is drawn, its
width can be edited, and it does not fill anything. Paint Fills and Paint
Behind do not keep a line at all: they leave a filled area, and that area
fills the parts of the drawing it covers.

## Paint Inside

Start the stroke in an editable, filled region. Painting stays within that
region, excluding its holes. The region's existing colour outside the new paint
remains intact. A start in a hole, an unfilled region, or an excluded Art Layer
does not paint freely. Enter the group that you want to edit when working
within a group.

## Paint Selection

Select strokes or closed shapes with the Selection tool, then switch to Brush.
The selected stroke outlines and closed areas form the paint mask. An unfilled
child region remains a hole even when both its boundary and the surrounding
boundary are selected.

The mask records the selected stroke identities, geometry, outline options,
group depth and filled topology. Reordering unrelated strokes or adding new
paint does not invalidate it. Editing or deleting selected boundaries, changing
their group depth or Art Layer eligibility, leaving their entered group, or
replacing the source drawing requires a new selection. Paint Selection never
silently uses an abandoned drawing left alive by undo. Mask capture and
validation discover regions on detached copies, so merely switching tools or
rejecting a stale selection cannot round the live drawing's control points.

**Selection Mask:** is enabled only in Paint Selection. **Current Drawing** is
the default. It applies the selection only to the drawing where it was made. To
intentionally use that same area in other drawings, choose **Same Area on All
Drawings**. This reuses the selected area in drawing coordinates; it does not
guess correspondences between stroke indices. The setting belongs to the
current tool session, not to saved brush presets.

Paint Inside and Paint Selection use the brush's centerline and variable width,
then intersect its outline with the vector mask. Existing fills and other
groups keep their own boundaries and styles. Closed brush loops use separate
inner and outer outline cycles, preserving the hole instead of joining the two
sides with a cap seam.

## How it works with the other options

- **Draw Order** is used only by Normal. In every other mode it is greyed out
  (in the options bar its tooltip says why).
- **Break**, **Auto Group** and **Auto Fill** are not used: the whole stroke
  becomes one shape, and the shape is filled anyway.
- **Snap** and **Auto Close**: a closed stroke in Paint Fills or Paint Behind
  paints a ring, the area the stroke covers; its inside is not filled.
- **Shift** straight lines and **Smooth** work as usual; the shape follows the
  final stroke.
- **Assistants** that draw more than one stroke (mirrors and the like): each
  of those strokes becomes its own shape, all in the same undo step.
- **Group editing**: when you are inside a group, the shape goes inside it,
  under the lines (or at the bottom) of that group. Outside a group, a shape
  that would land inside a group is placed just below that group.
- **Art Layer**: a brush with the Colour Art target has no width, so a paint
  mode refuses it (see "When nothing is painted").

## Frame Range and Guided Drawing

Range painting interpolates brush centerlines first, then applies the selected
Paint mode to each destination drawing; every drawing of the range gets its
own shape. Paint Inside requires every generated stroke to start in an editable
filled region. Paint Selection requires either the originating drawing or the
explicit same-area setting. All destinations are checked before a range is
changed. A rejected range produces no undo entry and does not dirty the scene.

Guided painting, including Guided Drawing with Auto Inbetween, keeps the
chosen Paint mode. It requires explicitly picked brush centerlines with nonzero
width from the current vector level. Filled contour shapes cannot serve as
those centerline guides. The back and front ranges are both checked before
either is generated. The current gesture is painted once, and existing guide
endpoints are retained. The current gesture and its generated drawings share
one undo step. Undo addresses actual drawing IDs, including drawings exposed at
rows with different numbers.

## When nothing is painted

A paint mode never falls back to a Normal stroke. It shows a warning and draws
nothing when:

- the current style cannot fill an area (for example a pattern or trail brush
  style); use a fill-capable palette style. Native gradient fill styles are
  accepted;
- the brush has no width: Size 0, or the **Art Layer** option set to Colour
  Art. Use a nonzero width and a Line Art target;
- a guide stroke has a stroke opacity below 100% or an opacity envelope, which
  one filled contour style cannot represent (transparent palette colours are
  fine);
- Paint Inside starts outside an editable filled region, Paint Selection has
  no current selection mask, or its mask is stale;
- the level is read-only or the column is locked.

A single click (a stroke of length zero) paints nothing in Paint Fills and
Paint Behind, and neither does a stroke whose outline cannot be made. Warnings
open after the gesture releases its image locks.

## Limits

- The shape is a Colour Art outline (a closed stroke of width 0), like the
  shapes of Convert Brush Strokes to Outline Shapes. Edit it with the
  **Control Point Editor** or the Selection tool, as any outline shape. It
  cannot be turned back into a brush stroke; undo is the way back.
- The fill is a flat fill with the current style: the effect of a textured or
  generated brush style along the stroke is not kept.
- Fills of other groups are not changed, and a group's own fills are drawn
  over a shape placed below that group.
- As for other outline shapes, a very thick stroke on a tight curve can give a
  shape with small overlaps on the inside of the curve.

## Presets and saved settings

- The mode is part of a Brush preset, like Draw Order and Fluid Width. A
  preset only stores it (as `Paint_Mode`, with the value `PaintFills`,
  `PaintBehind`, `PaintInside` or `PaintSelection`) when it is not Normal, so
  presets saved with Normal are unchanged, and builds that do not know the tag
  skip it. A preset without the tag, or with an unknown value, loads as Normal.
- With the `<custom>` preset, the last value is kept in the user settings
  (`VectorBrushPaintMode`), not in scenes.
- The shapes are ordinary closed strokes of width 0 with filled areas, so
  scenes and levels open in older versions unchanged.

## For developers

- The rule for the place of the shape and the saved names are in
  `toonz/sources/include/tools/brushpaintmode.h`, which has no GUI
  dependency; its test target is `brushpaintmode_test`
  (`toonz/sources/tnztools/tests/brushpaintmode_test.cpp`).
- `addPaintModeShape` in `tnztools/vectorbrushbuilder.cpp` makes the outline
  with `ContourOutline::makeOutlineStroke`, adds it on top and moves it down as
  Arrange > Send Back does (`TVectorImage::moveStrokes`, only to places
  `canMoveStrokes` allows), recomputes the regions and fills the regions of the
  shape's group whose inside point lies in the outline. The undo is the
  snapshot undo of the Auto Group option (`UndoVectorAutoOptions`).
