# Palette to LUT Generator

Right-click in the Palette window's style area or page tabs and choose
**Create 3D LUT from Palette Keys...**. The same style-area action is available
in the Studio Palette viewer. Export reads a snapshot, including unsaved edits;
it does not change drawings, the scene frame, palette keys, or palette locking.

1. Use the current palette, or **Reference Palette...** to open any `.tpl` file.
2. Set the source and target frames (defaults: 1 and 2).
3. Check the source and target swatches in the style table. A style's key dropdown
   can override either global frame using one of that style's saved keys.
4. Set **Tolerance** globally or individually. This is Euclidean RGB distance in
   0–255 units, with smooth falloff. A higher value affects more neighboring
   shades; 25.5 corresponds to radius 0.1 in normalized RGB.
5. Choose a 33 or 65 point grid. **Preview** shows the actual baked result for
   each usable style, hue/value ramps, grayscale and the maximum anchor error.
6. **Export LUT...** writes a standard `.cube` with overwrite confirmation and
   atomic replacement. Use it with the existing LUT effects or Bake command.


## Quick start for artists

Make a drawing with a small number of opaque solid-color styles. The LUT is a
reusable **color transform**, so you can use the same look on other drawings
or a finished composite.

### Create the two palette looks

1. Expose the original drawing on frames 1 and 2 (hold the same drawing).
   In the Palette, select a solid-color style, set its original color on frame
   1, and click **Set Key** (the diamond in the Palette toolbar). Enable the
   **KeyFrame** toolbar button via **Visible Toolbar Buttons** if it is hidden. Make sure the
   palette is unlocked while editing keys.
2. Repeat for each style to be transformed. On frame 2, select each of those
   styles, set another key, and edit the keyed color in the Style Editor.
   Check the swatches when switching between frames 1 and 2. Do not delete
   existing keys if they are already present. Keep the drawing itself unchanged.

   | Style | Source key, frame 1 | Target key, frame 2 |
   | --- | --- | --- |
   | Coat | RGB 255, 0, 0 | RGB 9, 255, 0 |
   | Ink | RGB 0, 0, 0 | unchanged (or omit its keys) |

   This defines red-to-green and leaves black unchanged. You can map any
   number of opaque solid styles, including coordinated highlights and shadows.
   The source and target keys need not be adjacent; the UI uses 1-based frames.

### Export and use the look

1. Right-click the palette style area or page tab and select
   **Create 3D LUT from Palette Keys...**.
2. Set Source Frame to 1 and Target Frame to 2. Inspect the swatches and
   the Status column; verify each intended change says Change. To use
   individual style keys at different frames, use the Source Key and Target
   Key dropdowns instead of the global frames.
3. Start with Tolerance 25.5 and Grid Size 33. Preview, then export a .cube file.
4. Open the LUT Browser to compare the look, or add **3D LUT Bake** in the FX
   Schematic. Connect the original-color drawing (or composite) to the FX and
   choose the exported .cube file. Set Intensity to 100% for the full result.
   Disable the same display LUT if it is enabled in Preferences to avoid
   applying the look twice.

Apply the LUT to the source-colored drawing, for example frame 1. Frame 2
already uses the target palette colors; applying the same LUT again there can
give a different result. A LUT affects the same RGB regardless of which
style, level or pixel produced it. Keep palette-key animation for changes
that should be unique to individual style IDs.

### Try a ready-made palette

In the generator, choose **Load Example Palette**. It opens
`library/luts/examples/PaletteKeys.tpl` under the installed stuff directory.
You can also choose **Reference Palette...** to load a saved palette of your own.
The example uses the same red-to-green mapping above. Choose frames 1 and 2,
Preview, and export. Existing drawings and palette data are not changed by
generation. This is also a useful small regression fixture for beginners.

### Troubleshooting

- **No changes:** set explicit palette keys on both frames for at least one
  included opaque solid style. Merely changing the style on two frames without
  setting keys does not define a mapping.
- **Conflicting mappings:** two styles with identical source RGB cannot map to
  different targets in a LUT. Make the instructions agree or choose distinct
  source colors.
- **Nearby colors or error:** lower the tolerance or choose grid size 65, and
  check that important preserved colors do not conflict with the mapping.
- **Edges and alpha:** a LUT changes RGB, preserves alpha and affects pixels
  near the source color smoothly. Inspect antialiased edges in the actual
  composite and choose tolerance accordingly.

## Style rules

- Only opaque solid-color styles contribute RGB instructions initially.
- A checked style with explicit keys at both chosen frames maps its source RGB
  to its target RGB. Extra keys do not participate.
- Unchecked styles, styles missing either key and identical keyed colors act as
  preservation constraints at their evaluated source RGB.
- Transparent style 0, partially transparent colors and complex styles are
  skipped and identified in the table. LUTs cannot encode palette alpha changes.
- Deleted/unpaged style slots are excluded.
- Duplicate source RGB values with different targets are rejected, including a
  changed style conflicting with a preservation constraint. Identical duplicates
  merge using the larger tolerance.

The transform starts from identity and uses local RGB displacement with smooth
falloff. Trilinear constraints enforce changed and preserved colors on the baked
grid. If the grid cannot resolve nearby competing mappings within 0.25/255 per
channel, generation fails with guidance to increase resolution or revise them.
Even zero tolerance needs a grid-sized neighborhood: a finite interpolated LUT
cannot represent an isolated discontinuous exact-color replacement. The influence
can extend by one lattice cell around a tolerance boundary.

Palette RGB values are used in their existing encoding without an implicit color
space conversion. Apply the LUT to matching RGB encoding. This is a color-based
transform: it does not retain style IDs or isolate characters/layers.

## Shared OTLUT implementation

The source snapshot in `thirdparty/otlut` is BSD-licensed and attributed to
OpenAnimationLibrary/otlut PR #1. `otlut_core` is linked into the Palette dialog
and the bundled standalone executable. Palette fitting and paired-image fitting
share the internal LUT representation and writers but use separate policies:
palette fitting is local and constrained; image fitting fills unsampled cells.

The File and Scene Browsers use a common cancellable helper service, validate
generated output with OpenToonz's production LUT reader and atomically commit it.
The bundled executable remains usable independently for image pairs and explicit
color pairs; Preferences can still select a different executable.

```text
otlut --source original.png --target graded.png --output look.cube --size 33
otlut --color-pairs pairs.txt --output look.cube --size 33
```

Color-pair files are UTF-8 text, one whitespace-separated row per color:

```text
# source R G B   target R G B   tolerance   optional label
1 0 0           0.0352941176 1 0   0.1     red_to_green
0 0 0           0 0 0             0.1     preserve_black
```

The seven numeric values use normalized 0–1 coordinates. Comment and blank lines
are accepted; labels describe conflicts. The native adapter owns TPL parsing,
while this format and the core API allow other callers to supply correspondences.

No build-time download is needed. The pinned stb decoder and its license notice
are included. Groundzero Windows packaging includes `otlut.exe` and the license notices; macOS
bundles copy the helper into Contents/MacOS; Linux installs it alongside OpenToonz.

## Validation

Standalone checks:

```text
cmake -S toonz/sources/otlut -B otlut-tests -DOTLUT_BUILD_TESTS=ON
cmake --build otlut-tests --config Release
ctest --test-dir otlut-tests -C Release --output-on-failure
```

Tests cover the supplied `example_keys.tpl`, its zero-based stored frame numbers,
red-to-green mapping, black preservation, tolerance/falloff, zero tolerance,
conflicting mappings, unresolvable nearby colors, cancellation, cube ordering,
image-pair regression and preservation of an existing output on failure.
The supplied `simple_palette_cycle.tpl` regression covers three cyclic mappings
near grid planes at both supported sizes, including saturated target channels.
When built inside OpenToonz with Qt, an additional production-reader test checks
palette, identity and asymmetric transforms in `.cube` and `.3dl` formats.
The Qt task test verifies error recovery and repeated generation followed by
nested dialog event loops, with no polling of a consumed future.
Groundzero's focused PR checks enable `BUILD_OTLUT_TESTS=ON` and run these
checks in the existing native build jobs. The standalone three-platform CI
workflow is available for manual dispatch.

Manual application checks: verify both context-menu locations, referenced Studio
palettes, unsaved edits, per-style key overrides, small-screen table scrolling,
preview, cancellation, and overwrite confirmation. Confirm image-pair commands
still produce and load a nonidentity LUT using the bundled helper.
