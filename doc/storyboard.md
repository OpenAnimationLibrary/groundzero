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
  The renders are cached and regenerated 500 ms after the last change of the
  xsheet (cells, columns, tags) or a scene switch. Drawing edits do not
  regenerate them, so painting with the pane open does not queue a camera
  render per panel after every stroke: toggle the option off and on to
  refresh the thumbnails after drawing. With the option off each card shows
  the drawing of the first frame.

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
