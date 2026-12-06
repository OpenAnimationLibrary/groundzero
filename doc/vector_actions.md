# Vector Actions (experimental)

Animate a held vector drawing by keying its control point offsets over time.
This port adapts [OT3D #38](https://github.com/OpenAnimationLibrary/ot3d/pull/38)
at `b5165f282560931d69d9cfae4bb5870a8dfc2cd5`, on top of Groundzero's
[Hide Line Tool](hide_line.md). Runtime behavior and Qt 6/native Apple silicon
builds remain unqualified; this is an experimental implementation.

## Create and edit an Action

1. Expose one vector drawing across the frames to animate. Select its first
   Action frame, then right-click the drawing in the Viewer or its Xsheet cell.
2. Choose **Action > Create Action…** and choose a `.vact` file. **Load Action…**
   attaches a previously saved Action to a drawing with the same ordered stroke
   and control point layout. One Action is attached per column, to one level and
   drawing ID; other drawings in that column are unaffected.
3. Select the **Control Point Editor**. Move to a later exposed frame and move
   anchors or handles to create offset keys. Rectangular and Freehand selection,
   moving several points, and the selection box's rotate/scale handles are
   available; Shift constrains proportional scaling. Escape cancels a gesture.
4. Use **Action > Show Control Point in Function Editor…** to choose a keyed
   point. Its X/Y offset channels use linear interpolation. Retiming a point key
   moves its X/Y pair together. Values hold before/after its first/last key within
   the Action's active frames; creating a point's first key after the start also
   inserts a zero-offset key at the start.
5. **Set Start to This Frame** moves the Action's time origin. **Remove Action**
   detaches the animation without changing the source vector drawing.

Keys use seconds from the start frame at the scene frame rate. They follow
scene/output time. Time Remap selects the source exposure independently and does
not retime Action keys. The editable current column retains Groundzero's native
unremapped Xsheet authoring view. Changing the scene frame rate changes the
frames on which stored seconds fall.

## Hidden geometry and source drawings

Offsets are applied to cloned vector images, leaving the shared source drawing
unchanged. Existing thickness, stroke opacity/profiles, groups and Hide Line
ranges are retained. Hidden and Invisible parts move with the rest of their
stroke. Invisible still preserves its fill barrier; Hidden still permits fill
through. This feature does not key the visibility masks themselves.

The editor respects the source drawing's current group and Art Layer eligibility.
Ordinary drawing edits still edit the source. Adding/removing control points,
splitting/joining or reordering strokes can invalidate an Action. Version 1 checks
ordered point counts and open/closed flags; it cannot detect a reorder or
replacement that happens to have identical counts. Retain the original and create
or deliberately rebind an Action after structural changes.

## Saving and compatibility

The `.tnz` scene embeds the Action keys and binding, so reopening it does not
depend on the external `.vact` file. **Save Action…** explicitly writes the
reusable file; scene saves and **Save All** do not silently overwrite it. A
**File Differs** label and Save All feedback identify external differences.
**Reload Action from File…** replaces the embedded version after confirmation.
Undo restores scene edits, not external file writes.

Older Groundzero and stock OpenToonz readers may reject an Action-bearing scene.
This batch adds no bake-to-native-drawings command or lossless downgrade path.
Keep editable originals and use rendered interchange when necessary.

## Current limits and next addition

- Actions target one drawing per column and store XY offsets, with linear keys.
  There are no thickness, mask-visibility or arbitrary topology animation tracks.
- Plastic's Viewer texture path still bypasses Action poses; it can disagree with
  final rendering, which evaluates the Action before downstream deformation.
- Fill review covers the current edited pose. Animated fills, all export paths,
  and platform runtime interactions have not been validated for this port.
- No A:M model, `.act` or 3D dependency is added. Nothing scans or starts a service
  at ordinary launch.

[OpenToonz #7315 Shape Tweens](https://github.com/opentoonz/opentoonz/pull/7315)
by konero is the **next vector addition**, not part of this port. It adds live
ranges between two drawings; Vector Actions animate one drawing's points. The
[integration plan](development/vector-animation.md) covers their shared evaluator,
Hide Line/opacity correspondence, topology conflicts, caching, undo and explicit
conversion. Combining an Action with generated tween geometry needs that follow-up
work; matching only stroke counts is insufficient.
