# Reference Color Match and Neural Texture Style

Two FXs in **Image Adjust** restyle a shot from a reference image:

- **Reference Color Match** is a native colour transform. It maps the colours of
  a representative source sample onto a reference with one mapping for the whole
  shot. It uses no model, network or training.
- **Neural Texture Style** restyles texture with a CPU model, from a reference
  captured in the scene. It needs the optional neural component that the
  application packages carry.

Both keep the current alpha exactly and take optional **Mask** and
**ProtectInk** inputs next to **Source**. The source and the reference are SDR
sRGB images.

## How Reference Color Match works

The transform uses alpha-weighted statistics in OKLab, with a bounded
per-channel contrast ratio and optional preservation of OKLab lightness. Input
and output are SDR sRGB. A profile contains statistics, not image paths or
pixels. Normalized source/reference crops, sample basenames and SHA-256
fingerprints of normalized sampled RGBA pixels are retained for explicit
relinking. Files and absolute paths are never embedded.

The artist captures a look once from a representative source and reference, and
the same mapping is used throughout the shot. This avoids frame-dependent
pumping and tile-dependent statistics. It is color matching, not semantic
recoloring, texture synthesis, or color-managed HDR grading.

The FX follows 3D LUT Bake's nonlinear RGB and premultiplication conventions.
Its profile is a non-animatable parameter saved with the scene and included in
the render identity. Changing the profile is undoable. Imported profiles are
copied into the scene, so they need no external file at render time.

## Reference Color Match workflow

In the FX Schematic choose **Image Adjust > Reference Color Match**. Connect
Source, open **Create / Edit Color Profile...**, load a representative source
image and a reference (**Load / Replace Image...**), set normalized crops
(**Left %**, **Top %**, **Width %**, **Height %**) and optional sampling masks
(**Sampling Mask...**, **Clear Mask**), then **Preview**. **Use Profile** embeds
the result in the scene and participates in ordinary FX undo. Use the standard
FX intensity control for animated blending. **Clear** restores pass-through. A
missing profile is pass-through; a malformed profile is an error.

The source and reference samples can be replaced explicitly in the editor.
Original images and their paths are not retained in a profile. To revise a
captured look later, load the samples again. Matching fingerprints verify the
relink without changing the captured look; differing replacements require a new
Preview. Recorded sampling masks must be relinked or explicitly cleared before
recomputing. Missing source images never prevent using the stored statistics.
Fingerprints describe decoded and downsampled pixels, not original file bytes;
decoder differences can require explicit recapture. **Strength %** and
**Preserve lightness** can be adjusted on an imported profile.
**Export Profile...** saves a portable `.gzcolor` file. **Import Profile...**
copies its contents into the scene, so later edits to that file cannot change
an existing render.

Connect Mask to restrict the rendered effect and ProtectInk to protect explicit
ink coverage. Both use premultiplied luminance: opaque white is full coverage;
black or transparent is none. An ink image with black strokes must first be
converted to a white coverage mask. Sampling masks in the editor influence
statistics only; they are not the FX application mask. Protected pixels and
alpha remain unchanged. Float inputs are treated as SDR; out-of-range
transformed RGB is clipped. This is not HDR or automatic ICC/OCIO color
management.

Color Model's context menu offers **Match Palette to Reference Colors...** for
raster references. Reference Panel offers **Match Colors...** for its current
image/PSD layer. View rotation and opacity do not affect sampling. Review the
before/after swatches in the Review Palette Mapping dialog and explicitly check
the styles to apply. All rows start unchecked, protecting ink by default.
Transparent style zero, linked styles, non-solid styles and animated/locked
palettes are excluded or rejected. The whole batch is one undo step; IDs,
names, alpha and drawing geometry are retained. Shared palette edits affect all
drawings using that palette.

**Export LUT...** writes a 33-point creative `.cube` for the existing 3D LUT
Bake FX. Interpolation approximates the analytic color transform. Avoid
applying the profile and its exported LUT twice. A creative look is not monitor
calibration.

## Reference Color Match limits

- Image loading refuses dimensions above 16 megapixels before decode and
  samples at most 1024 by 1024. Qt decode formats may allocate a full source
  image before downsampling.
- The editor retains two source images and two sampling masks, and runs one
  analysis job at a time. A changed input cancels the current job and
  invalidates its result. Analysis and preview check cancellation on every row;
  decoder calls themselves are not interruptible. Closing the dialog cancels
  work and joins it before releasing its state.
- The native FX holds no persistent image or model cache. Profiles are limited
  to 4096 characters and parsed per tile; the render cache identity includes
  the serialized profile and the connected mask inputs.
- Render tiles above 16 megapixels fail with an error. Two optional mask
  rasters and an atomic output copy bound this node's additional working
  storage to at most 768 MiB for float RGBA at that limit, excluding upstream
  rendering. Ordinary 1080p tiles use much less.
- The transform has no previous-frame dependency and no random seed.

## Neural Texture Style workflow

Choose **Image Adjust > Neural Texture Style**, connect Source and optionally
Mask / ProtectInk, then **Create / Edit Texture Reference...**. Load a
representative source sample, a reference and an optional reference sampling
mask. Set the reference crop and preview. White mask pixels include the
reference; excluded or transparent areas are composited onto white before model
input. This is image preprocessing, not a neural model trained to understand
masks. The captured 256-square reference is embedded in the scene, so missing
original files never change its look. Relinking originals is necessary only to
recapture a different crop or mask. Changing the reference clears its old mask
unless the original fingerprint matches. **Import Profile...** and **Export
Profile...** use `.gzstyle` files. Color Model's **Create Neural Texture
Profile...** and Reference Panel's **Texture Profile...** create these profiles
from their existing images. FX profile changes use normal undo.

The FX Settings page has **Texture Reference**, **Style Strength**, **Temporal
History %**, **Shot First Frame** and **Shot Last Frame**:

- **Shot First Frame** and **Shot Last Frame** are displayed one-based frame
  numbers (default 1 and 120). Outside that range the FX passes through. A range
  is limited to 120 frames; split longer sequences at intentional shot
  boundaries.
- **Temporal History %** is shot-locked, defaults to 70 and is limited to 85.
  Zero requests independent frame styling.
- **Style Strength** supports animation, starts at 35% to retain most source
  detail, and zero is exact passthrough. Full strength is available, and the
  reference editor previews raw full-strength model output. A striped reference
  may intentionally yield saturated streaks; use a gentler reference and
  partial strength for a subtler treatment.

Fractional shutter samples use independent inference rather than inventing a
history between integer drawings. Current full-resolution alpha and explicit
ink/mask inputs are restored after texture generation. The untouched
contribution of float HDR pixels is retained at partial strength, but model
inference is SDR.

## How the temporal pass works

The temporal pass uses OpenCV Farneback forward and backward flow between source
frames. It rejects history outside bounds, on alpha disagreement, inconsistent
motion or excessive color residual; explicit shot boundaries and conservative
cut/overlap guards reset history. Exact held inputs reuse the same stylized
image. Results depend on canonical history from the shot start, not on the last
frame viewed. Editing an earlier input changes the results downstream of it. A
checkpoint cache of 72 MiB, enough for a whole 120-frame shot, may evict
results without changing output.

Exact integer pans use integer history samples only after every overlapping
source and coverage pixel matches, sufficient visible coverage is present, and
phase correlation supplies a bounded candidate. The history percentage still
controls blending. This avoids interpolation-induced texture drift on
translated drawings; deformation and occlusion use the checked flow. Newly
revealed regions always start with fresh model output. Large, spatially
coherent unmatched regions reset history for the whole frame: otherwise fresh
reveal patches can have a different tone from retained texture around them.
Smaller rejected regions feather surrounding history over twelve model pixels.
These fallbacks prefer avoiding stale contours and rectangular reveal seams
over retaining history through every change.

## Neural Texture Style limits

- Every frame is sampled on the fixed camera domain into a letterboxed
  384-square canvas. Texture resolution therefore remains 384 pixels:
  upsampling preserves placement and original alpha, not fine synthesized
  texture. The FX does not restore full-resolution detail. The camera must be
  finite. Sampling is independent of requested output tiles and occupied
  artwork bounds.
- A shot is at most 120 frames.
- Fast or deforming motion, flat regions and occlusions can give poor results
  and need review. Cold random seeks and nested temporal FX can be expensive
  because all prior dependencies in the shot are sampled.
- The FX cannot make every arbitrary reference temporally coherent or recover
  detail the model loses.
- One process is leased per bounded inference batch of at most 120 frames. It
  keeps the compiled models and one embedding within that batch, then exits;
  idle sessions hold no worker. Cancellation discards partial responses and
  unpublished results; individual optical-flow calls finish before cancellation
  is observed.
- Requests to the worker have 30-second deadlines. Queue waiting can be
  cancelled and uses first-in first-out admission with at most eight admitted
  waiters; it does not time out because a valid long batch is active.
  Additional callers receive cancellable backpressure.
- The renderer reserves about 840 MiB plus working memory for its output tiles
  for the worker, history, cache and flow. Output tiles are capped at 16
  megapixels. The worker is designed to stay under 512 MiB; this is a design
  bound, not an operating-system memory limit.

## Neural component and models

The component directory (`neural-style` beside the executable) contains only
the helper, the native LiteRT library, two verified models, hashes and notices.
It is supplied by the application package, never by a scene or a download
during rendering. Manifest checksums detect corruption; authenticity depends on
the trusted package distribution. The application validates the manifest,
component hashes and model pins before it launches the helper, and the helper
validates the model tensor types, shapes and fixed dimensions. No
model-supplied code or Python pickle data is executed, and the local pipes
carry no network inference requests. Source builds without the component keep
Reference Color Match and show an explicit component-unavailable error for
Neural Texture Style.

The helper exchanges bounded GZS1 packets with the application. Style
prediction takes a 256-square RGB image and produces a 100-value embedding;
content transfer takes that embedding and a 384-square RGB image and returns a
384-square RGB image. The protocol carries no RGBA, shot ids, digests or
timing. Source alpha, masks and protected ink stay in the application and are
restored after inference.

## Model licence

The official Google publisher pages identify **Version 1** of both
[256-int8-prediction](https://www.kaggle.com/models/google/arbitrary-image-stylization-v1/tfLite/256-int8-prediction)
and
[256-int8-transfer](https://www.kaggle.com/models/google/arbitrary-image-stylization-v1/tfLite/256-int8-transfer)
as **Apache-2.0**. Their source links name the corresponding Google/Magenta
TFHub artifacts. Preserve these links, the publisher identity, the exact
downloaded sizes, the SHA-256 hashes and the license notices in any distributed
model manifest. The runtime's license alone is not the model license.
