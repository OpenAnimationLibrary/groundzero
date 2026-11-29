# Free Deform on several frames, and the Onion Skin Frames mode

The vector Selection tool's Free Deform moves the corners of the selection box
and bends everything inside it to follow. It works on the current frame or, with
the **Mode** option, on several frames at once, including the frames the onion
skin shows.

## Line thickness

Unless **Preserve Thickness** is on, a line gets thicker or thinner where the
drawing is stretched or squeezed: the thickness is multiplied by the square
root of how much a small piece of surface around that point grows. A 2x
stretch in both directions means 4x the area, so lines become 2x thicker; a
pure move changes nothing. The scale is measured at the original point, with
the exact derivatives of the deformation, so a real distortion (a corner
pinched, a skew) gives the right width. A box with no width or no height has no
defined area scale, so the thickness is left alone there.

## Free Deform on several frames

The **Mode** option of the Selection tool lets Move, Rotate, Scale and Free
Deform act on more than the current frame.

- Hold **Ctrl** and drag a corner (or an edge) of the selection box. In the
  Standard mode this deforms the current frame. In the modes that cover several
  frames (Selected Frames, Onion Skin Frames, Whole Level) it deforms all of
  them.
- Every frame of the mode keeps its own selection box. The handle you drag is
  moved by the same distance in every box (an edge handle moves the two corners
  of that edge), and when you release the mouse each frame is deformed from
  its own original strokes to its own box. Frames with a different box size are
  fine, and a frame with nothing selected is left alone.
- It is one undo step: undo restores the strokes of every frame together.
- Preserve Thickness is honoured in all frames.

## Onion Skin Frames mode

The **Onion Skin Frames** entry of **Mode** (right after Selected Frames)
selects the whole drawing of the current frame and of the frames the onion skin
currently shows for the current level, and edits them together.

- When you edit the level (filmstrip), the onion skin marks are drawing
  positions in the level. When you edit the scene, they are rows of the current
  column, and only the cells that hold a drawing of the current level count.
- The current frame is always included, the same way as in the other modes.
- If the onion skin is off, has no frame marked, or Shift and Trace is on (the
  onion skin is not drawn then), only the current frame is edited.
- The frames are taken again whenever the selection is refreshed and when you
  press the mouse button, so changing the current frame or the onion skin marks
  is picked up without switching modes.
- Move, Rotate, Scale and Free Deform all work through the same code as Selected
  Frames. The Adjust Thickness window and Sort with Palette Order also follow
  the onion skin frames when this mode is on.

## Files and scenes

Nothing extra is saved. A deformed stroke is an ordinary stroke, so scenes and
levels open in older versions unchanged.

## For developers

The thickness maths is in `toonz/sources/include/tools/bilineardeform.h`, which
has no GUI code. Its test target is `bilineardeform_test`
(`toonz/sources/tnztools/tests/bilineardeform_test.cpp`).
