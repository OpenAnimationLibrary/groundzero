# Storyboard pane

**Windows > Storyboard** opens the Storyboard pane. It shows the navigation
tags of the xsheet as panel cards: each tag starts a panel that lasts until the
next tag (the last one until the end of the scene) and its label is the panel
caption.

## Use

- **Caption**: the Caption field holds the label of the navigation tag of the
  current panel.
- **Notes**: the Notes field under Caption holds a free one-line text for the
  current panel. The notes are shown in the tooltip of the card.
- **Play Animatic** starts at the first frame of the current panel and pauses
  at its last frame. It uses the same mechanism as Short Play (the viewer's
  stop-at frame, `FlipConsole::setStopAt`). With no current panel it plays
  from the first frame to the end.
- **Reorder**: drag a card and drop it on the left half of another card to
  move the panel before it, or on the right half to move it after it. The
  pane asks "Move pictures, sound, tags, camera, rig and effect timing
  together?" with three buttons:
  - **Move Native Timing** moves the cells of the panel (every column), its
    navigation tag, its sound clips and the keyframes of the animated channels
    (columns, pegbars, camera, offset layers, Plastic skeleton, sound gain and
    FX parameters) together, so the panel keeps its caption, color and notes.
    Sound clips that cross a panel boundary are split with their source
    offsets, and sub-xsheets keep their local timing. Keys and interpolation
    move intact where the cut can be represented; the last frame of each panel
    holds until its cut.
  - **Bake Unsupported Timing** does the same and also samples, at every scene
    frame, the curves that cannot be cut exactly: expressions, cycles,
    interpolation that cannot be split, and time remap (which is rebased with
    its source exposures). Those curves lose their editable expressions and
    their original subframe interpolation, and cycles become finite keys.
  - **Cancel** leaves everything as it is.

  With **Move Native Timing**, a move that needs baking is refused and the
  message says why. Locked columns, locked Function Editor channels and locked
  stage objects also refuse the move: unlock them first. The move is a single
  undo step ("Move Storyboard Timing"). Notes edits are undoable too.
- **Camera Thumbnails** (off by default; the choice is remembered in the
  user settings, `StoryboardCameraThumbnails`, not in the scene): each card
  shows a small camera render of the first frame of the panel, made by the
  icon generator (`IconGenerator::getXsheetFrameIcon`, the same renderer as
  the sub-xsheet icons, drawn by the camera stand with the scene background).
  With the option off, each card shows the topmost visible drawing on the
  first frame, or the frame number if there is no drawing.

## Thumbnail scheduling

When a saved room opens with Storyboard visible, the pane defers reading
the navigation tags and setting up previews. It requests thumbnails only
for cards in view, one at a time, after scrolling or resizing settles for
250 ms. New requests and updates to displayed icons pause during a stroke,
mouse drag or playback and resume automatically. Hiding the pane or changing
the sheet discards pending requests. Rendering already handed to Groundzero's
icon worker follows its normal lifecycle.

Camera previews use the existing 500 ms delay after an xsheet change
(cells, columns or tags), a scene switch or enabling **Camera Thumbnails**.
Scrolling reuses cached renders. Drawing edits alone leave the camera cache
intact. Toggle **Camera Thumbnails** off and on to refresh it after drawing.

This scheduling adapts the
[visible preview queue in the OpenAnimationLibrary fork of Ztoryc](https://github.com/OpenAnimationLibrary/ztoryc/blob/21cb5d4c04ca279947bef2dcddc4d1bb22ed2d16/toonz/sources/toonz/storyboardpanel.cpp#L3203-L3277).
Franco Bianco and Claude Sonnet 4.6 contributed the
[viewport filter and scroll delay](https://github.com/OpenAnimationLibrary/ztoryc/commit/aad607180930164318ca6cb6284b0842c80f061b).
Franco Bianco and Claude Fable 5 contributed the
[incremental preview queue](https://github.com/OpenAnimationLibrary/ztoryc/commit/59e7ffe8358c15999710f030677e45ac892dc86b).
Ztoryc additions and modifications are copyright © 2025–2026 Franco Bianco /
Matitanimata, under the [BSD 3-Clause license](../stuff/doc/Ztoryc-LICENSE.txt).

## File format and compatibility

The notes are stored in the navigation tags of the xsheet, as an optional last
value of a `<tag>` element, written only when the notes are not empty:

    <tag> 12 "label" 255 0 255 "notes" </tag>

A tag without notes keeps the five-value form that older builds write, and
scenes saved by older builds load normally. **Older builds cannot open a scene
that uses notes**:
their loader reads the five values of a tag and then expects the end of the
tag, so it throws on the extra value.

## Limitations

- A move over more than two million exposure snapshots or sampled keys is
  refused; split the scene into smaller sub-xsheets first.
- The tag of a removed xsheet frame restored by the undo of "Remove Frame"
  does not get its notes back (it restores the label only).
- Notes are a single line.
- The camera thumbnails are rendered on the icon worker thread from the live
  xsheet, like the sub-xsheet icons: a render that overlaps an edit can show
  a mixed state until the next regeneration.
