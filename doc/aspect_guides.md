# Aspect ratio guides, letterbox and pegbar guides

Viewing and output tools for working in a given aspect ratio: aspect ratio
guides and a letterbox overlay in the Viewer and the Flipbook, a colour for the
area outside the camera, pegbar alignment guides, and export to an aspect
ratio.

## Aspect ratio guides and letterbox

**View > Aspect Ratio Guides** (also in the Viewer and Flipbook right-click
menus, the viewer title bar's show/hide menu, and the safe area button's menu)
holds one toggle per guide:

| Guide | Ratio | Colour |
|---|---|---|
| 4:3 Center-Cut Guide | 1.33:1 | cyan |
| 1.66:1 Guide (European Widescreen) | 1.66:1 | violet |
| 16:9 Guide (1.78:1) | 1.78:1 | green |
| 1.85:1 Guide (Theatrical Widescreen) | 1.85:1 | yellow |
| 2.39:1 Guide (Scope, DCI) | 2.39:1 | orange |
| 2.40:1 Guide (Anamorphic Scope) | 2.40:1 | red |
| Custom Aspect Ratio Guide | typed in the settings | white |

- Any number of guides can be on at once. Each is centred in the camera (the
  image, in the Flipbook), drawn dashed in its colour, and labelled with its
  ratio in its top left corner.
- **Letterbox Outside Aspect Guides** shades the frame outside each active
  guide. With two guides on, the area outside both is shaded twice, so each
  band reads separately.
- **Aspect Ratio Guide Settings...** sets the **Custom Aspect Ratio:** (`2.2`,
  `2.2:1`, `21:9` or `21/9`) and the **Letterbox Color:** with its opacity
  (default black, 70%).
- Every toggle and setting is kept in the user's settings, not in the scene.
- Every command is in the shortcut editor, under View.

## Outside Camera colour

In Camera view, the area outside the camera box is filled with the **Preview
BG Color** at full opacity. In **Preferences > Colors**, the group **Custom
Outside Camera Color** (off by default) replaces it with **Outside Camera
Color:**, a colour with an opacity (default dark grey at 70%), so that the table
and the art outside the frame can show through dimmed. The table disc keeps its
own **Table Color**.

## Pegbar alignment guides

**View > Pegbar Guide** draws, on the table like the Field Guide:

- the field boundary: the field size of the file (`fld_12_...` is 12 field)
  or, for a file without one, the Field Guide size of the Scene Settings, at
  the Field Guide aspect ratio;
- the registration holes to size: the round centre hole and the two slots;
- the paper edge behind the pegs, dashed;
- the name of the file by the centre hole.

**View > Pegbar Guide Settings...** picks the field guide file (every `.fdg`
in `stuff/config/fdg`: Acme and Oxberry 10, 12, 15 and 16 field, Japanese TV
and film; a file a studio adds shows up too), the side of the pegs (top,
bottom, left, right) and the colour. They are kept in the user's settings;
scenes are unchanged.

The holes come from the same files and values as the clean-up autocenter,
so the guide matches what the clean-up registers to. Toonz 4.6 (on SGI IRIX)
used these Acme and Oxberry standards.

## Export to an aspect ratio

Output Settings > More Settings:

- **Aspect Ratio:** None (the default), 4:3, 1.66:1, 16:9, 1.85:1, 2.39:1,
  2.40:1 or Custom (typed as `2.2`, `2.2:1` or `21:9`).
- **Fit:** **Letterbox (keep the frame size)** keeps the frame size and fills
  outside the ratio with the **Bar Color:** (with opacity, so the bars can be
  transparent in a PNG); **Crop (output only the ratio)** writes only the part
  inside the ratio, centred, its sizes rounded down to even numbers for the
  movie encoders (1920x1080 at 1.85:1 gives 1920x1038, at 2.39:1 1920x802).

The camera and the framing do not change: the frames are rendered at the camera
size and fitted when they are written, after the color space conversion and
before the frame numbering, so the numbers stay in the picture. It applies to
every render written to a file (Render, Fast Render, batch and farm renders
through `tcomposer`), to both eyes of a stereoscopic render, and the
clapperboard is drawn at the written size. The Preview (to the Flipbook) is not
fitted; use the guides and the letterbox overlay to see the result.

The setting is saved in the scene, in the output settings, only when it is
used. A scene that uses it opens only in builds that have it; OpenToonz builds
without it reject the unknown tag.

## For developers

The guide math is in `include/toonz/cameraguide.h` (the centred rect, the typed
ratio, the letterbox bars), tested by `cameraguide_test`. The pegbar layout math
is in `include/toonz/pegbarguide.h`, tested by `pegbarguide_test`. The export
size and the scene file with and without the setting are tested by
`aspectexport_test`. `fxrender_test` (`stdfx/tests/fxrender`) has two reference
images that go through `TOutputProperties::fitToAspectRatio`, the function the
renderer calls when it writes a frame: `aspect_letterbox_239` (half transparent
red bars at 2.39:1) and `aspect_crop_185` (a crop to 1.85:1).
