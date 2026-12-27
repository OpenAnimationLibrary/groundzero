# Render and reopen a Deep EXR

1. In the main Xsheet, expose two drawings in separate columns. Overlap them
   and give them different Z positions. Keep both preview eyes on.
2. Choose **File → Export Deep EXR**. Pick the current frame or a range of
   Xsheet rows. The range uses the start, end and step from Output Settings,
   defaulting to the scene length. Rows are evaluated at scene time without
   applying output time stretch. The current camera supplies the resolution.
3. Choose a new filename. For a sequence, entering `shot.exr` produces
   `shot.0001.exr`, `shot.0002.exr` and so on, numbered by Xsheet row.
   Gaps produce transparent frames. Each frame is closed before it is
   published. Existing files are protected. Stopping between frames keeps
   completed files.
4. Hide the original columns, then use **Load Level** on the file or sequence.
   Check for **Deep EXR level** in Level Settings. The Viewer shows a
   composite. Exporting that level again reads the original samples.
5. Add another visible drawing and export to a new name. At an overlapping
   pixel the new file contains all the original points plus the new drawing.
   To check ties, give two source columns equal Z and change their SO.

## What each point stores

Each preview-visible drawing column supplies one sample wherever its rendered
alpha is nonzero, including behind opaque art. Samples use lossless ZIPS
compression and deep scanlines. Color is premultiplied and scene-linear.

| Channel | Storage | Meaning |
| --- | --- | --- |
| R, G, B, A | FLOAT | Color and coverage, including HDR color |
| Z | FLOAT | Camera distance in native stage units, 1000 + camera Z − column Z |
| ColumnZ | FLOAT | Evaluated stage Z before conversion to camera distance |
| SO | FLOAT | Evaluated stacking order, including negative values |
| ColumnIndex | UINT | Zero-based source column at render time |

Depth and SO include parent transforms and animation. The nearest point comes
first. Equal depths use descending SO and then descending column index. SO
never shifts Z. A new export is a rendered image. It does not reconstruct the
original Xsheet, keyframes or editable drawings.

## Existing Deep EXR inputs

Keep deep inputs at their original placement with camera-matched resolution
and DPI, neutral Z and SO, and no column filters or opacity edits. The file
already contains individual depths. The renderer reads the selected part of
the exposed frame directly. A single deep input keeps sample order, channel
types and values. For a merge, all data and display windows must match.

Compatible channels are combined by name. HALF and FLOAT pairs promote to
FLOAT. UINT identifiers stay integers. Missing auxiliary values use zero,
except missing ZBack uses Z. Identical depth, SO and index ties prefer the
first input and keep the original order within that input.

Use **Save Level As** for a byte-exact copy of the original, including
unselected parts and custom header attributes. Rendering writes a new single
part. See [Deep EXR levels](EXR_DOCUMENT_AND_DEEP.md) for preview limits
and scene compatibility.

## Scope

The exporter reads drawing columns directly, including their camera placement.
It omits scene backgrounds, downstream schematic effects and non-drawing
columns. Hide masks, tilted drawings, sub-scenes and 3D models before export.
Deep tiles, volume intervals and transformed deep inputs are outside this
first workflow. Ordinary EXR output is unchanged.

The 512 MiB per-image transport budget includes pointer grids. Large frames,
many channels or dense overlaps can exceed it. The renderer processes drawing
bands separately. Mixing deep inputs also needs memory for the input images
and the merged output. CI coverage includes `deepexrrender`, `exrdocument`
and `tiio_exr_level`.
