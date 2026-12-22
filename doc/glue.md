# Glue for columns and pegbars

Use Glue to reposition several pieces of artwork from whichever piece is
easiest to grab. Each piece retains its own parent and animation channels.

1. In the Stage Schematic select at least two independent columns or pegbars.
   Right-click a selected node and choose **Constraints → Glue Selected Objects…**.
2. Choose a strength from 0 to 100%. Assigning Glue preserves existing offsets.
3. In the Viewer, use **Animate → Position** to drag any member. The selected
   member moves normally. Other eligible members move by the chosen percentage
   of the drag, using stage coordinates even under rotated or scaled parents.
4. Right-click a member to **Edit Glue Strength…** or **Remove Glue from Group**.
   Removal leaves the animation you have already made in place.

## What gets keyed

Each drag edits ordinary X and Y keys on the current frame. Undo the gesture
once to restore all participants. Arrow nudges use the same path. A 100% drag
preserves spacing at the edited frame. A weaker drag changes the spacing.
At 0% the other members receive no keys. Glue does not replay a constraint
during rendering or alter previously authored curves at every frame.
Numeric edits, Repeat, trajectory handles, rotation and scaling stay individual.

Each object can belong to one group in its current Xsheet. Remove an existing
group before regrouping. A parent and its descendant cannot be glued together.
If reparenting later creates that combination, shared movement pauses until the
hierarchy is corrected. Normal parenting continues to apply.

Use ordinary XY objects. Locked objects, empty or audio/note columns, path,
IK and cyclic objects, and objects with expression, file or similar-shape
position channels do not participate in shared edits. A follower under a
singular parent transform is skipped.

## Focused Windows check

Use a scene copy. Older builds may reject scenes containing the new glue tag.

- Glue three columns at 100%. Drag the first, then the last. Check spacing,
  undo and redo once per gesture, including on a frame without keys.
- Try 50% and move one member 20 stage units. Expect 10 units on each
  follower. Lock one follower and check that its keys stay untouched.
- Save, reopen and try another member. Remove Glue, drag independently,
  then undo the drag and removal to restore the group.
