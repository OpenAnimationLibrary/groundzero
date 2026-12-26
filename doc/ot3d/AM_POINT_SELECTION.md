# A:M point selection in the Viewer

On an editable native A:M model column, choose the **Selection Tool**. This
binding selects model control points. Raster/vector Selection Tool bindings
continue to use their existing behavior.

- Click a point, or drag a rectangular/freehand region. Shift/Ctrl-click toggles
  points; Shift/Ctrl-region adds points. Welded occurrences share one selection.
- Drag a selected point or the interior of the selection box to translate.
- Drag a corner to scale about the selection center; hold Shift for uniform scale.
- Drag the circular handle above the box to rotate about its center.
- Escape cancels a drag and restores its starting geometry or Action binding.
- Right-click **Create Point Group...** to save the selected point IDs under a
  unique name (up to 80 characters). **Select Point Group** recalls a set;
  **Delete Point Group** removes it. Group edits and transforms support Undo/Redo.

Transforms act in the current Viewer plane, preserving each point's eye depth.
A common reference depth keeps a depth-spanning selection from warping under
perspective. These are plane controls; independent XYZ axis gizmos are deferred.
Select points from another view to reach hidden or overlapping points. Preview
must be off. The Control Point Editor retains spline-bias handles.

Without an attached Action, edits change the scene-local model shape. With an
Action, they write position keys at the current row using the existing Action
workflow. Bone/Plastic deformation inversion is not part of this tool.

Named groups belong to the model level and are shared by its instances in the
scene; they are selection sets, independent of imported surface/material groups.
They are saved in the scene and never written into the source MDL. Groups are
bound to the source revision: replacing the source suspends them until the
original source is restored. Creating groups against a replacement source replaces
that suspended set. Older OT3D versions may reject scenes containing the new group
data; keep an original scene copy for rollback.

Validation covers common-depth transform math and native group validation,
scene persistence, source suspension and restoration. Interactive Windows
acceptance remains required: picking, box/freehand selection, all transform
handles, group create/recall/delete, Undo/Redo, Escape and scene save/reopen,
with and without an attached Action.
