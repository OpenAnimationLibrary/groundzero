# 3D LUT Bake FX

Add **Image Adjust > 3D LUT Bake** in the FX Schematic. Connect the completed
composition to **Source**, and connect this FX to the output. Use **Browse...**
to select a `.cube` or `.3dl`, or copy the current monitor's LUT path from
Preferences. An empty path passes through. The standard FX Intensity control
can blend the effect with its source. Open **Help** in FX Settings for the
[illustrated guide](../stuff/doc/3DLUTBakeFx.pdf).

The scene saves the path, so later Preferences changes do not affect the FX.
Render copies resolve scene and project aliases such as
`$scenefolder/looks/dusk.cube` and `+extras/dusk.cube`. The LUT stays external.
When sharing a scene, supply the file at a path each render computer can read.

## Compare looks in the Visual LUT Browser

1. Select a **3D LUT Bake** node with a connected **Source** in the FX
   Schematic. Open **Windows > Visual LUT Browser**. Drag the title bar to
   dock the panel.
2. Use **LUTs > Choose LUTs…** to replace the list. Select multiple files
   together with Ctrl or Shift. **Add LUTs…** and **Add Folder…** append
   files without clearing previous choices. Folder loading includes readable
   .cube and .3dl files in that directory only. Duplicate paths are skipped.
3. **Max** limits visible LUTs to 1–6, initially four. Check the loaded
   count beside it. With one file, increasing Max still shows one image.
   The dropdown above each image selects another loaded LUT. Choosing a
   visible look swaps the two positions. Hover over a name for its full path.
4. **View > Show Original** adds the ungraded input without using a LUT slot.
   **Match FX Intensity** blends each look with that input at the current
   frame's FX intensity. Both options start off. Scrub and pause to compare
   another frame. Use **Refresh** after editing a file externally.
5. Click **Apply** or double-click a thumbnail to assign its LUT in one
   undoable edit. The assigned thumbnail has a border and a **Current**
   label. Neither gesture changes intensity or its keyframes. Invalid files
   show an error and cannot be applied.

The panel captures the preview camera framing of the node's input once per
source update. All looks start from that same image, even when the node
already has a LUT. By default thumbnails show full-strength looks on an 8-bit per
channel nonlinear image, up to 384 pixels on its longest side. They exclude
downstream effects and Viewer display calibration.
Use Preview to judge the final composite. The browser accepts files up to 128 MiB each. It loads only visible
choices, one table at a time. No thumbnail or browser state is saved in
the scene. Apply uses the existing Groundzero Bake FX parameter. Stock
OpenToonz needs the same FX to reproduce the look.

## Comparing the look

1. Preview the finished, opaque composition with its look LUT enabled in Preferences.
2. Assign that file to the Bake FX and disable the Preferences display LUT using
   **Toggle Active LUT**. Otherwise the look is applied twice in the Viewer.
3. Render the output. Inspect the rendered file with the same display LUT disabled.

Keep your normal monitor calibration active when it is different from the
creative LUT. A monitor correction depends on the display it was made for.
Save the unbaked source, since a forward LUT cannot recover clipped colors.

## File compatibility

Preferences and the FX share a parser and a trilinear sampler. They accept
3D `.cube` tables with 2 to 129 points per axis, including input domains or
`LUT_3D_INPUT_RANGE`. The FX does not perform automatic log, gamut or OCIO
conversions.

For Lustre `.3dl`, use a `3DMESH` header and a strictly increasing uniform
grid from zero to 255, 1023, 4095 or 65535. A one-code rounding difference
is allowed at the upper endpoint and interior points. The optional `LUT8`
footer may include `gamma 1`. A headerless Flame table, a nonuniform shaper,
a limited-range grid or unexpected trailing data produces a diagnostic.

**Existing projects** may reference a file for which earlier builds ignored
the grid values or footer. If validation fails, re-export the intended
transform as a supported table and reselect it. The scene format and the
sampling of supported LUTs are unchanged.

## Processing

The LUT is evaluated in OpenToonz's nonlinear RGB, matching the display path.
When linear rendering is enabled, the existing FX framework converts around this
node using the scene color-space gamma. There is no additional gamma parameter.
Use a LUT authored for those input values. This is an SDR look bake: transformed
RGB is clipped to 0–1 consistently for 8-bit, 16-bit and floating-point rasters.
Floating-point rendering avoids intermediate 8-bit quantization.

RGB is unpremultiplied before lookup and premultiplied afterward; alpha is
preserved. Zero-alpha pixels are cleared. To match the displayed background and
antialiased edges, composite the actual delivery background before the LUT.
Applying a nonlinear LUT before compositing a transparent export onto a new
background can give a different result from transforming the finished composite.

LUT data is shared as an immutable snapshot among concurrent tiles. File path,
modification time, size and availability participate in render-cache identity;
normal file edits therefore invalidate prior results on the next evaluation.
Do not edit a LUT during an active render. Changes that deliberately preserve both
file size and modification time require touching/resaving the file. An unavailable
or malformed assigned file produces a render exception with the FX identifier
and path instead of silently using an old LUT.

## For developers

Configure with `-DBUILD_LUT3D_TESTS=ON` and build `lut3dbake_test`. Run it with the
normal OpenToonz runtime libraries on the search path.

The executable compiles the production FX source and tests analytic nonlinear
color transforms, cube and 3dl channel ordering, interpolation, domains, malformed
files, 8/16-bit and float processing, partial/zero alpha, bypass, SDR clipping,
file-change cache invalidation, missing-file failure, concurrent tiles, Unicode
paths, and FX serialization. It does not exercise interactive file dialogs or
compare the OpenGL display to an actual output encode.

The offscreen `ui_lutfileparamfield` regression also exercises the browser's
default grid, independent channel inversions with partial alpha, a Lustre
identity table, invalid choices, smaller selections and undoable coded paths.
For an application check, start with an assigned nonidentity LUT and a
moving subject. Compare four looks including an identity table, scrub the
timeline and switch nodes during an update. Check that the identity follows
the new node's input, all four frames align and no superseded image appears.
Verify Apply and double-click each change only the file, then undo, redo and reopen the
saved scene to check relative paths.
