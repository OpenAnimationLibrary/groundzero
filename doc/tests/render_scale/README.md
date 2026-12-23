# Render Scale

Preview, Output and Tasks use Scale. For a 1920 × 1080 camera, 2 renders
3840 × 2160 and -2 renders 960 × 540. Values 0 and -1 reset to 1 (native).
Scale accepts three decimal places. Positive fractions multiply directly.
Negative factors below -1 divide by their magnitude. Values from -1 through
zero reset to native. Round each dimension to the nearest pixel (ties up).
For MP4 and WebM use the nearest even size, with a minimum of two pixels.
This changes previous truncation on odd dimensions. Camera settings stay fixed.

Check 1.333 on a 1920 × 1080 camera. Expect 2559 × 1440 for PNG and
2560 × 1440 for MP4. Check 0.75, 1.25 and -1.5 after reopening scenes and
batch tasks. Up/Down steps by 0.1, Shift changes by 1 and Ctrl by 0.01.
Double-click restores 1.000. Use 1 before sharing with integer-only builds.

Scenes and tcomposer retain the Shrink convention. An existing Shrink 2
opens as Scale -2. Use `-shrink -2` for Scale 2. Reset enlarged scenes to
Scale 1 before opening in older builds that lack enlargement support.

## Image quality

The FX tree renders at the enlarged resolution. Vector levels and procedural FX
are evaluated at that resolution; raster inputs use the existing Resample Balance
selection. Start with **Lanczos window, rad = 3** for raster enlargement, then
compare with Mitchell or High for the particular artwork. Existing filter choices
are preserved. Preview has its own filter setting.

No FFmpeg post-render resize or AI upscaler is introduced. A future AI option can
be a separate output processing stage. Doubling each dimension makes four times
as many pixels, so rendering and cache memory requirements increase accordingly.

## Automated checks

The standalone test compiles the production scaling helper with OpenToonz's actual
geometry implementation. It needs a C++17 compiler and CMake, without Qt:

```
cmake -S doc/tests/render_scale -B build-render-scale
cmake --build build-render-scale
ctest --test-dir build-render-scale --output-on-failure
```

It checks native, zero, positive and negative values; the fixed camera origin;
off-center subcamera coordinates; non-mirrored transforms; odd resolutions;
inclusive subcamera edges; and dimension overflow.

## Application checks before merge

- Use vector, Toonz Raster and RGBA raster levels with a procedural FX and
  camera animation. Compare Scale 1 and 2: composition must match and a saved
  PNG must have exactly twice the width and height. Check 3 and an odd-sized
  camera as well. Compare Lanczos 3 with the other resampling filters.
- Preview the full camera and an off-center subcamera in both the Main Viewer
  (Apply Scale to Main Viewer enabled/disabled) and FX Preview. Pan, zoom,
  change frames, and switch 2 / -2 / 1: no stale pixels, clipping or mirroring.
- Check the FX histogram in camera view after changing Preview Scale.
- Render a sequence, a movie, stereo outputs, multimedia output and a
  clapperboard. The clapperboard must match the output size with readable text.
  Open the result in Flipbook and confirm signed render values never reach
  image-reader shrink settings.
- Save/reload independent negative Preview and Output settings. Add a task,
  edit its Scale, and render it via tcomposer; compare with the interactive PNG.
- Exercise rendered Animated SVG export and confirm asset dimensions and framing.
- Retest negative Scale values to confirm the existing reduction behavior.
