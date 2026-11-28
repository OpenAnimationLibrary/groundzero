# Width tool and width profiles

Two ways to shape the thickness of a vector line:

- **Width mode of the Pump tool**: drag on a stroke to make it thicker or
  thinner at that spot.
- **Width profiles**: give whole strokes a thickness shape (tapered ends, a
  swelling middle) in one command, and save the shape of a stroke you like to
  use again.

Nothing here changes the level or scene file format. A width is just the
thickness stored in the control points of a stroke, which every vector level
already has. A drawing that does not use the feature is saved exactly as
before.

## Width mode (Pump tool)

1. Choose the **Pump tool** and set **Mode** to **Width**.
2. Press on a vector stroke, close to its line. You can press on the line
   itself or a few pixels outside its edge.
3. Keep the button down and drag. The circle drawn on the stroke is the new
   thickness at that spot, and the edge of the line follows the pointer: drag
   away from the line to make it thicker, towards the line to make it
   thinner.
4. Release. The whole drag is one undo step.

Details:

- A control point is added where you pressed, unless one is already within
  about two pixels. Adding a point does not change the shape of the line.
- The change fades out smoothly along the stroke on both sides, so no spike
  appears. **Width Falloff** (1 to 100, in screen pixels) sets how far it
  reaches. A larger value makes a broad swelling, a smaller one a narrow
  bump. Where there is no control point at the end of the fade, one is added
  so that the fade ends cleanly. The value is remembered between sessions.
- A press that does not move (less than about two pixels) changes nothing and
  adds no undo step.
- Thickness is kept between a hairline (0.05) and 250 (both are the radius of
  the line, in drawing units), so a line cannot vanish and cannot grow
  without end.
- Strokes with no thickness (the invisible boundaries used for fills) cannot
  be picked. When strokes overlap, the one drawn on top is picked. Only
  strokes of the group you are inside can be edited, as with the other Pump
  modes.
- The other Pump modes are Pump, Thicken Brush, Thin Brush and Opacity Brush.

## Width profiles

A width profile is a list of points: a position along the stroke (0 at the
start, 1 at the end, measured by length) and a thickness ratio (0 to 1) of
the stroke's largest thickness. Applying a profile keeps the shape of the
stroke and its largest thickness and changes the thickness along it.

The commands are in the **Level > Width Profile** menu. They work on the
strokes selected with the **Selection tool** (vector drawing):

| Command | Result |
|---|---|
| Uniform Width | The same thickness all along (the stroke's largest) |
| Taper Start | Starts as a point and reaches full thickness over the first 35% of the stroke |
| Taper End | Full thickness, then tapers to a point over the last 35% |
| Taper Both Ends | Pointed at both ends, full thickness in the middle |
| Pulse | Thin at both ends (a quarter of full), swelling to full in the middle |
| Apply Saved Width Profile... | Opens the Width Profiles dialog to choose a saved profile |
| Save Width Profile From Selected Stroke... | Asks for a name for the thickness shape of the selected stroke, then opens the Width Profiles dialog with it in the list |

The five built-in commands apply at once, in Replace mode at 100% strength.
Each command is a single undo step, whatever the number of selected strokes.
All of them appear in the shortcut editor, so you can give them shortcuts or
put them on a command bar. The Selection tool context menu does not list the
profile commands; use the Level menu or a shortcut. A room that has its own
saved menu bar shows the Width Profile submenu only after you add it with the
menu bar customization or reset the menus.

### Width Profiles dialog

Both **Apply Saved Width Profile...** and **Save Width Profile From Selected
Stroke...** open the same **Width Profiles** dialog. It shows the saved
profiles in a list and a preview of the thickness shape. The preview uses the
thickness of the selected stroke when exactly one stroke is selected, and a
uniform reference stroke otherwise. It changes no artwork.

- **Apply:** chooses how the profile is combined with the stroke: **Replace
  pressure** gives the stroke the shape of the profile; **Multiply pressure**
  multiplies the stroke's own widths (for instance the variation that came from
  pen pressure) by the profile.
- **Strength:** (0 to 100%) blends between the stroke's original widths and the
  result. At 0% nothing changes.
- **New...** adds a profile and asks for its name. It starts from the
  **Selected stroke** (when one stroke is selected) or from one of the
  built-in shapes.
- **Rename...**, **Delete...** edit the list. **Import...** adds the profiles
  of a text file, asking before it replaces a profile of the same name; a file
  with any invalid line is rejected as a whole. **Export...** writes the
  selected profile to a separate file; it cannot overwrite the library file.
- **Save Library** saves the list and closes the dialog. **Save and Apply**
  saves the list and also applies the selected profile to the selection (it is
  disabled when there is nothing to apply it to). **Cancel** keeps the library
  and the artwork unchanged. Edits to the list are saved only with Save Library
  or Save and Apply.

A profile name has 1 to 64 characters, without tabs or line breaks, and does
not start with `#`. A profile saved with an existing name replaces it after
you confirm. If the library changed in another window, or another window is
saving it, the dialog reports an error instead of overwriting it.

### Which strokes are changed

- In the single-drawing modes of the Selection tool's **Mode:** option
  (Standard, Same Style, Boundary Strokes), the selected strokes of the current
  drawing are changed. In the multi-frame modes (Selected Frames, Onion Skin
  Frames, Whole Level, and the Same Style and Boundaries variants on selected
  frames or the whole level), the profile is applied to the strokes that mode
  selects in every target drawing. A drawing exposed at several rows is edited
  once. All the drawings are one undo step.
- Strokes with no thickness (the invisible fill boundaries) are skipped. If no
  selected stroke has thickness, nothing changes.
- The Art Layer filters and the group each drawing is entered in are respected:
  only strokes of the entered group, and of an editable Art Layer, are changed.
- If any target drawing is read-only, you get a message and no drawing is
  changed. If the drawing, the selection or the editing context changes while
  the dialog is open, nothing is applied and you get a message.

### Notes

- In Replace mode the tips of a taper are a very thin line (0.05), not zero,
  so the stroke never disappears. In Multiply mode each width is the stroke's
  own width times the profile, so a taper can reach zero width at its tips.
- Saving a profile asks for exactly one selected stroke. The thickness is
  sampled along its length and simplified to a few points. The ratio is
  relative to that stroke's largest thickness, so a profile saved from a thin
  stroke can be applied to a thick one.
- Saved profiles are kept for the user, not in the scene, in the text file
  `width_profiles.txt` in the configuration folder of the OpenToonz stuff
  folder. Each line is a name, a tab, then `position:ratio` pairs separated
  by commas (lines starting with `#` are comments). The file can be at most
  4 MiB, with up to 4096 points per profile.

## Limits

- Width mode edits one stroke per drag. It changes the thickness of the
  control points near the pressed point; it does not offer a different width
  on each side of the line (a stroke has a single thickness per point).
- A drag adds up to three control points to the stroke. Dragging many times in
  the same area does not add more once points are close enough to each other.
- Closed strokes (circles, shapes) are handled with the fade wrapping around
  the closing point, but a taper profile applied to a closed stroke makes the
  stroke thin at the point where it closes.
- Profiles are positions by length, not by control point, so a stroke with
  evenly or unevenly spaced points gets the same shape.
- In Replace mode a profile replaces the thickness the stroke had; only its
  largest thickness is kept. Use Multiply to keep the variation.
- A profile applies to vector drawings only.

## For developers

The arithmetic (evaluating a profile, the built-in profiles, building a
profile from thickness samples, mapping a profile to control points, blending
with the original widths, the falloff of a width change, and the text format of
saved profiles) is in `toonz/sources/include/tools/widthprofile.h`, which has
no dependency on strokes or the interface. The dialog is in
`toonz/sources/include/tools/widthprofilemanager.h`. The Width mode is in
`toonz/sources/tnztools/pumptool.cpp`, and the selection commands are in
`toonz/sources/tnztools/widthprofilecommands.cpp`.

The tests are the `widthprofile_test` and `widthprofilemanager_test` targets in
`toonz/sources/tnztools/tests`. `widthprofile_test` has no Qt dependency and
can also be compiled on its own from the repo root:

```sh
g++ -std=c++17 -Itoonz/sources/include \
  toonz/sources/tnztools/tests/widthprofile_test.cpp \
  -o widthprofile_test
./widthprofile_test
```
