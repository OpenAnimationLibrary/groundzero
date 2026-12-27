# Render a layered EXR sequence

1. Choose EXR in Output Settings. Use a fresh output name. Under More Settings open **EXR Render Passes**. Clear every option to return to standard output.
2. For named layers, add a Utility EXR Pass FX to each desired branch. Connect Source and rename the node, for example Ink or Background. Taps can end a branch or feed another FX. Use unique names without periods. Connect 3D Render Pass directly to a tap for raw numerical output.
3. For automatic 3D layers, enable Coverage or Projected Depth. Each visible native model column contributes its own Col1_Coverage or Col1_Depth layer. The default depth endpoints are -10 and 0. Depth is coverage weighted and normalized. Use a manually configured 3D Render Pass and a named tap for shared-depth groups or other endpoints.
4. For individual column layers, enable Selected Xsheet columns and select the column headers before clicking Render. Selection is read at render time. The scene saves the option only. Col2 always means the second column. The layer includes column and camera placement, before downstream schematic effects.
5. Choose the interactive Render command. Inspect a numbered output in the EXR inspector and import selected layers. Beauty uses the unprefixed channels. Each extra layer has its own RGBA channels.

## Scope and verification

Use progressive frames with uniform scale and unchanged timing. Disable aspect export, Flat Render, clapperboard, stereo and Multiple Rendering. Batch rendering and tcomposer do not process these options. The packer writes one flat ZIP scanline EXR per frame, up to 31 extra passes within its 512 MiB plane budget. Allow space for temporary EXRs for one frame. Existing destinations stop the job before rendering. Cancellation takes effect between passes and retains published frames.

For a smoke test use frames 1 through 5 with step 2. Hold one drawing, leave another blank on frame 3, and move the camera. Select two nonadjacent column headers. Check frame numbers 1, 3 and 5, a transparent blank, identical layer names, and alignment against Beauty. Compare a direct 3D tap to its automatic equivalent with non-unit output gamma. Verify rejected duplicates, hidden columns, cancellation and save/reload. Clear all options and compare ordinary output with a baseline.

For individual depth samples per pixel, use [Export Deep EXR](DEEP_EXR_RENDER.md). Layered EXR passes store separate flat images. The optional scene field `exrPasses` uses the same flags as OT3D. Clear all passes before saving for older versions that do not recognize the field.
