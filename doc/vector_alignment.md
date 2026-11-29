# Vector alignment and distribution

Based on [Tahoma2D PR #1275](https://github.com/tahoma2d/tahoma2d/pull/1275),
**Vector Control Point/Stroke Alignment Commands**, by John Dancel
(manongjohn). Its BSD 3-Clause notice is in `stuff/doc/Tahoma2D-LICENSE.txt`.

Open **Windows > Align and Distribute Panel**. With the Selection Tool, select
vector strokes or groups. With the Control Point Editor Tool, select control
points on one stroke. The panel offers left, right, top, bottom, two center
alignments, and horizontal/vertical distribution. All eight commands can also
be assigned shortcuts or added to a command bar. Set Linear Control Point and
Set Nonlinear Control Point are registered commands as well.

Saved Windows room menus gain the panel entry when loaded, so room layouts do
not need to be reset and customized menus do not need to be removed. A panel
entry already present in a submenu keeps its placement and label.

## References and scope

- Stroke alignment: Selection Area, First Selected, Last Selected, Smallest
  Object, Largest Object, or Camera Area.
- Control points: Selection Area, First Selected, or Last Selected.
- Distribution: centers are evenly spaced between the two outer objects,
  which stay fixed. Camera Area distribution puts the outer object edges on
  the camera bounds and evenly spaces the centers.
- A group counts as one object. Entered groups are respected; nested groups
  move together without changing internal positions.
- First/Last Selected uses click order. Bulk selections have the existing
  deterministic stroke/control-point index order.
- Stroke alignment follows the Selection tool's current, selected-drawings or
  whole-level scope (the Selected Frames and Whole Level modes), including its
  style/boundary filters. Every unique drawing is processed once, including
  drawings held at multiple scene rows. Eligible objects are aligned
  independently in each drawing: the selection bounds and the first and last
  objects are calculated for that drawing, and first/last follows stacking
  order in batch scopes and click order in a manual selection. A Camera Area
  reference uses the current scene time for all drawings. Drawings outside the
  scope are unchanged. The whole operation is one undo entry and retains painted
  regions and entered groups. Raster drawings are unsupported. Control-point
  alignment edits the active drawing only.
- Camera bounds use the current animated camera and column placement. A
  rotated camera is represented by its axis-aligned bounds in drawing space.
- Read-only levels/frames, locked columns, and active editing drags are
  guarded. Commands that would change nothing add no undo entry.

## Review before applying

Stroke alignment and distribution open a native before/after preview before
changing artwork. The drawing selector lists every drawing whose positions
would change. Both swatches use common bounds so movement remains visible;
the dialog names the operation, reference and drawing scope. Apply uses the
displayed positions as one undo step, retaining fills, groups, stroke opacity
and opacity envelopes. Cancel leaves every drawing and the undo history intact.
An operation that changes nothing opens no dialog and creates no undo entry.

Switching scene, level, frame, column or tool dismisses review, including a
different scene row that holds the same drawing. Apply also verifies every
reviewed source's identity, geometry, groups, fills and palette appearance.
If a script or asset reload changes another reviewed drawing while the dialog
is open, the entire operation is rejected; run it again to inspect fresh
results. Accepted changes use the existing native drawing format and survive
normal level saves; there is no separate preview state to save.
