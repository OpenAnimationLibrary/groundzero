# Shape tweens

A shape tween generates the inbetweens of two Toonz Vector drawings live, with
the same interpolation as the **Inbetween** command. They are not stored as
drawings: editing either key updates them. The drawing files are unchanged, and
the tween is saved in the scene.

## Creating a tween

1. Draw key A, and key B on a later frame of the same column and level. The
   frames between them hold A.
2. Select any cell holding A and choose **Xsheet > Create Shape Tween** (also in
   **Cells > Shape Tween** and the cell's right-click menu).

| Cell | Glyph | Shows |
| --- | --- | --- |
| Key A | ordinary drawing cell | drawing A |
| Inbetween frame | chevron | its own inbetween |
| Hold frame | line | the previous frame |
| Broken range | marks in the error color | drawing A (the tween is skipped) |

A range is broken when it no longer holds one drawing followed by another of the
same level. Nothing is deleted: restore the cells (or undo) and it works again.

## How inbetweens are made

As with the Inbetween command, stroke 1 of A becomes stroke 1 of B, stroke 2
becomes stroke 2, and so on: draw both keys in the same stroke order. Strokes
past the smaller count are left out of the inbetweens, and fills are found
again on each inbetween and take the keys' colors.

## Timing and settings

- **Set as hold frame** / **Set as inbetween frame** change the selected cells.
  Hold frames don't change the shape of the other inbetweens.
- **Reframe on 1's** / **2's** / **3's** / **4's** on cells inside a tween (up to
  key B's first cell) set an inbetween frame every 1 to 4 frames for the whole
  range. Unlike on drawings, the tween keeps its length. Reframe refuses a selection that
  holds a tween and other cells, and whole columns with a tween, since it would
  collapse the tween.
- **Shape Tween Settings...** sets the easing: Linear, Ease in, Ease out,
  or Ease in and out.

## Editing

- Using a drawing tool on an inbetween or hold frame asks to convert the frame:
  it becomes a new drawing of the level, a key splitting the tween in two.
  **Convert inbetween to drawing** does the same for all the selected cells
  at once: each pose gets its own drawing, which its holds share.
- Inserting or removing cells inside a range stretches or shrinks the tween.
- Copying a whole range (from A's first cell to the row before B) pastes the
  tween with it; part of a range pastes as holds of A. Pasting or dropping
  cells over a whole range replaces its tween. **Paste as Drawings** bakes each
  copied inbetween into a new drawing.

## Limits

- Toonz Vector levels only; both keys from the same level.
- Exports which write cells rather than images (XDTS, Export Xsheet to PDF) see
  the tween's cells as holds of drawing A.
- In the viewport, a tween cell under a Plastic mesh is shown undeformed; renders
  deform it.
- A drawing tool's frame range mode edits drawings, including a tween's keys.

## Groundzero integration and follow-ups

Adapted from konero's [OpenToonz #7315](https://github.com/opentoonz/opentoonz/pull/7315),
pinned to `c90e9cee259f1b684c3c1b85df98a66df9de6ee6` (source base
`7dc554613a3a2254128cc854c61d0db152143743`). Original authorship and BSD
licensing are retained. This is the initial experimental ST1/ST2 slice.

- The live range uses default index matching through Groundzero's existing
  `TInbetween`, including its stroke opacity/envelopes and Hide Line masks.
  Paired mask endpoints interpolate; unmatched masks and mode changes switch at
  the midpoint. Existing Filmstrip pair/zone/automatic matching remains available
  there; live range matching settings and connection retention are follow-ups.
- **Vector Actions are skipped throughout a valid live tween range**, including
  key A and holds of A. Keys and `.vact` bindings remain intact; removing the
  tween restores normal Action evaluation. Creation/settings and the Action
  menu explain this. Convert a pose to an actual drawing before creating or
  binding an Action to its own control points. No CP identity is guessed from
  a generated pose, even if counts happen to match.
- Conversion and Paste as Drawings bake only the Shape Tween stage. They do not
  bake Actions or live stroke deformers. Undo groups drawings, exposures and
  range splits. The original endpoint drawings are retained.
- Render/preview use the column's remapped source row for tween timing. Action
  time outside live ranges remains scene/output time. The current editable
  Viewer column retains Groundzero's existing unremapped authoring behavior.
- Cached frames include geometry, fills, groups, opacity/envelopes and mask
  endpoints/modes in their identity. Render workers use the existing isolated
  image-loading path. Generated frames are shared and read-only.
- The source's scripting additions, next-stroke matching overlay, global
  connection-retention preference, and Timeline row-height changes are deferred.
  Saved room menus gain the Shape Tween commands when a Cells menu is present.
- Live metadata is limited to 4 MiB, 4096 ranges per column and one million rows
  per range. Malformed/oversized entries are skipped. Unsupported metadata
  versions are discarded rather than interpreted as the current format.

Stock OpenToonz readers without this feature may ignore/drop the scene's tween
attribute and show A holds. Existing Hide Line PLI and Action-bearing scene
compatibility limits still apply. Save an explicit converted copy for interchange;
this feature does not promise lossless round trips through older readers.

Builds and tests run in CI. The existing native morph workflow target includes
adapted source range/pose/hold/insert/remove/clone/Viewer fixtures, real column
save/load, and Groundzero cache/Action-separation cases. No local build or product
test was run for this port. Windows UI interaction, conversion undo/redo,
rendered output, Qt 6 and Apple silicon behavior remain unqualified until CI and
application testing provide evidence.
