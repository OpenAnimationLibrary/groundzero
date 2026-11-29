# Smarter morphing

The vector Inbetween command of the Filmstrip can match the strokes of two key
drawings by manual pairs, zone hints or automatic matching, can follow a custom
velocity curve, and lets you choose what happens to strokes that have no
match. With none of these options used, the strokes are matched by index order.

Manual pairs and zone hints are saved as versioned metadata in the scene. They
belong to a particular level and pair of drawings, not to session-wide stroke
IDs. Older builds ignore this authoring metadata and drop it if they resave the
scene; drawings and rendered animation remain compatible.

Open **Inbetween** from the Filmstrip with two key drawings selected.

## Matching order

Strokes of the two key drawings are matched in this order of priority:

1. the manual stroke pairs (Pair Strokes for Inbetween, "Use Stroke Pairs"),
2. the zone hints ("Use Zone Hints"),
3. the automatic matching ("Match Strokes Automatically", off by default),
4. the index order, for whatever is left.

A stroke is used by one pair only; a conflicting lower priority pair is dropped.

## Stroke pairs

Select a stroke on one key drawing and run **Pair Strokes for Inbetween**; the
strokes are marked. Select the matching stroke on another drawing of the same
level and run it again. To pair several strokes at once, select the same
number of strokes in the same order on both drawings. Pairing a stroke again
replaces its previous pair. In the Inbetween dialog, **Use Stroke Pairs (N)**
turns the pairs of the two key drawings on or off; the checkbox shows the number
of pairs and is hidden when there are none.

## Automatic matching

`TInbetween::autoCorrespondence(first, last)` minimises the total of a cost per
candidate pair:

```
cost = 1.0  * centroid distance / diagonal of the bounding box of both images
     + 0.5  * (|dwidth| + |dheight|) of the stroke bounding boxes / diagonal
     + 0.5  * |dlength| / max(length)
     + 0.25 * (style ids differ)
```

The centroid is the mean of the control points. The assignment is the
Hungarian method (`include/tinbetweenmatch.h`), so it is optimal and not
greedy: min(stroke counts) pairs are made, the surplus strokes of the drawing
with more strokes are left out, like with the index order matching.

## Zone hints

**Add Inbetween Zone Hint from Selection**: select strokes on a key drawing and run it to
record the bounding box of the selection as the source zone; select the
strokes of the matching zone on the other key drawing and run it again to
record the target zone. Strokes of the first drawing whose centroid is in the
source zone are matched with strokes of the other whose centroid is in the
target zone, nearest first (distance measured from the center of each zone).
**Clear Inbetween Stroke Pairs** clears the zone hints too. A hint stops
applying when its anchor stroke is deleted, changed beyond file quantization,
or becomes ambiguous.
The two steps are scoped to the level and frame ID, including frame suffixes.
Renumbering frames remaps the hints. Pairing and clearing hints are undoable.
Save the scene after editing hints; exporting a standalone PLI does not carry
scene authoring metadata. In the Inbetween dialog, **Use Zone Hints (N)** turns
the hints on or off, with the same count and hiding as for pairs.

The three commands **Pair Strokes for Inbetween**, **Add Inbetween Zone Hint
from Selection** and **Clear Inbetween Stroke Pairs** are in the context menu of
the Selection tool (the first two when strokes are selected, Clear when the
level has hints or a marked stroke) and in the shortcut editor. They are not in
the Level menu.

## Velocity curve

The **Interpolation:** list has a **Custom** entry (the last one) with the
sliders **Slow Start:** and **Slow End:** (0-100%). The in-between parameter t
goes through the cubic Bezier (0,0) (a,0) (1-b,1) (1,1), with a = slow start
and b = slow end; 0% / 0% is linear, and the curve is always increasing. The
other entries are Linear, Ease In, Ease Out and Ease In / Ease Out.

The dialog remembers the last values of the sliders and of the automatic
matching checkbox in the user settings.

## Limits

- Zone hints use the bounding box of the selection and stroke centroids.
  Editing an anchor invalidates the corresponding hint rather than guessing
  which new stroke it was intended to identify.
- The other tools that use `TInbetween` (the morph based erasers and the fill
  tool preview) keep the index order matching.

## Correspondence review and unmatched strokes

The Inbetween dialog shows the first drawing, the actual generated vector drawing,
and the last drawing in native vector previews. A position slider evaluates the
same interpolation and correspondence implementation used by the command. The
review lists manual, zone, automatic and index-fallback matches; selecting a row
highlights both source strokes. Appearing/disappearing strokes are listed too.
Cancel does not edit drawings or create an undo entry.

Choose a policy for unmatched strokes with **Unmatched strokes:**:

- **Omit unmatched strokes (legacy)** leaves them out of the generated
  drawing.
- **Hold unmatched strokes** keeps each unmatched stroke unchanged between the
  key drawings.
- **Shrink disappearing / grow appearing strokes** scales each unmatched stroke
  around its own bounds center, including its thickness: disappearing strokes
  scale by `1-t`, appearing strokes by `t`. It does not fade a region's fill.
- **Fade disappearing / appearing stroke opacity** multiplies the unmatched
  stroke's own opacity by `1-t` when disappearing or `t` when appearing.
  Geometry, width, group membership and the stroke's opacity envelope (see
  `stroke_opacity.md`) are retained. Repeated previews and generation start
  from the key drawings, so the multiplier does not accumulate. Fade is
  unavailable when an unmatched stroke bounds a painted region, including a
  nested fill or a hole in a painted region. The dialog explains the limitation
  and disables Inbetween; direct generation rejects the same case before
  changing drawings or history. Match those boundaries or select another
  policy. Matched fills and unpainted closed strokes remain supported;
  independent animated region opacity is not implemented.

The key drawings remain unchanged. Generated drawings retain native strokes,
groups, styles and transferred region colors. The Filmstrip command generates
every intermediate drawing before applying any of them, then records one undo
transaction. An invalid or unrepresentable envelope leaves drawings and history
unchanged. Frame suffixes bound both the operation and redo exactly.
Disappearing strokes retain their first-drawing stack positions. Appearing
strokes follow that stack in last-drawing order; their group identifiers are
remapped to avoid collisions between drawings.
Use the actual preview to inspect overlaps before committing.

## Saved hints

`morphHintsV1` is an optional attribute of the existing level `info` element.
It contains bounded versioned JSON: frame IDs, pair/zone records and sampled
stroke anchors. No PLI chunk format changes are needed. Coordinates are compared
with a quantization tolerance of 1/128 drawing unit; ambiguous identical strokes
are rejected rather than rebound by index. Unknown versions are retained but
cannot be edited until explicitly cleared. The record limit is 2048 and the
encoded payload limit is 2 MiB.
