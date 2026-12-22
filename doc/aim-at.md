# Aim At in the Stage Schematic

Right-click a column or pegbar and choose **Constraints → Aim At…**.
Choose a target by ID and name. The positive X axis points from the object's
pivot to the target pivot. If the artwork points up, try an offset of −90°.
Influence blends the shortest turn from the animated pose. Zero leaves the
pose unchanged. Coincident pivots keep the authored rotation.

**Child Objects (automatic)** turns each direct child independently, including
children attached later. A child's own Aim At takes precedence. Reopen the
dialog and select the same scope to edit it. Use the corresponding Remove
command to restore the original motion. Assignment and removal support Undo
and Redo. Deleting the target removes its links.

## Quick Windows check

1. Draw a right-facing arrow, move its pivot to the tail and add a target pegbar.
2. Aim at the pegbar. Move it above the arrow on the same frame. The tip
   should turn upward and the tail should stay put. With zero base rotation,
   50% influence should give a 45° turn.
3. Key the target on another frame, scrub, save a copy and reopen it.
   Remove the aim and undo. Check that the original rotation keys are intact.

Only objects with assignments write constraint records. Older Groundzero and
stock OpenToonz builds may reject scenes containing those records. Use a copy.
This port supports only Aim At. Other OT-Dev constraint types are not retained.
