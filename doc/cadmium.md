Cadmium assisted paint
=====================

Model predictions are suggestions and need artist review.

Cadmium suggests flat fills from already painted reference drawings. It runs
locally using pretrained models. No account, hosted inference service, or model
training is needed. Once the runtime and models are installed, painting works
offline.

Cadmium is built into every build. Its worker, a separate program, is built for
Windows x64 only: Windows x64 packages carry `cadmium-sidecar.exe` beside the
application executable, and Cadmium finds it there by default. There is no
worker for macOS or Linux.

Starting
--------

Select drawings in the Level Strip and right-click. The **Cadmium Assisted
Paint** submenu has:

- **Cadmium: Mark Selected as References**
- **Cadmium: Clear Selected Reference Marks**
- **Cadmium: Paint Selected Drawings...**

The commands are enabled for Toonz Vector, Toonz Raster and Raster levels.

Setup and startup
-----------------

The startup window (group **Cadmium Assisted Paint**) and **Preferences >
Cadmium** both expose **Cadmium startup mode**:

- Off: keep the local worker stopped.
- Load when needed: start when paint generation is requested; this is the default.
- Preload at startup: initialize models in the background after the main window
  appears. This reduces first-use loading delay and uses memory earlier.

The choice is remembered automatically. No configuration-file editing is needed.
The startup window shows **Cadmium Settings...** for the rest of the settings,
which Preferences shows directly: **Runtime** (the worker executable; keep its
runtime libraries and manifest beside it), **Model folder**, **Unload after
inactivity** (in minutes; "Keep loaded" never unloads), **Load Models**,
**Unload Models**, the model set, **Download Verified Models...** and **Cancel
Download**. **Unload Models** is also in the paint dialog. Use it to release the
worker's memory; the next request then needs another model load. The inactivity
timeout does the same automatically. Closing the application stops its worker.

The models are never bundled. They are downloaded on request, in one of two
sets: the universal models (about 1.9 GB) or the universal and Windows
acceleration models (about 3.5 GB). Choose a model folder, then download the
set. Downloads verify file sizes and checksums before installation. Existing
verified model files can also be installed offline by selecting their folder.

## Model license

The models are downloaded from the `models-v2` release of
[latentspacelabs/cadmium-oss](https://github.com/latentspacelabs/cadmium-oss),
pinned by name, size and SHA-256 in `toonz/cadmiumruntime.cpp` and
`toonz/cadmiuminstaller.cpp`. That repository, including the ONNX models it
publishes, is licensed under the Apache License 2.0 (its `LICENSE` and
`NOTICE`). Groundzero does not ship the models: they are downloaded only when
the user asks. A package that bundles them must include that license and the
repository's `NOTICE`. The repository does not describe the training data,
which is outside Groundzero's control.

Painting
--------

1. Open a supported level in the Level Strip.
2. Mark already painted reference drawings in the reference gutter or context
   menu. Reference marks are independent of selection and onion skin.
3. Select target drawings and open Cadmium Assisted Paint.
4. Check the painted references assigned to each target. Select one or several
   marked drawings and choose which reference to display during review.
5. For full-color artwork, choose transparent line art, approved paper extraction,
   or a linked clean-line level. Inspect extraction before approving it. Painted
   flattened references generally need clean-line input or approved extraction.
6. Generate proposals. Generation does not modify drawings.
7. Inspect each result, select regions directly in the comparison view, resolve
   conflicting fills, and protect or skip regions. Mark the result reviewed
   before applying a reviewed batch.
8. Apply accepted proposals or discard them. Correct paint using existing tools.

Repeated exposures of a drawing are processed once. Editing a target, reference,
palette, or vector geometry invalidates affected proposals. Changing scenes must
never redirect a proposal to another document.

Existing paint is protected by default. Explicit repaint mode permits replacing
paint in accepted regions. Full-color white paper and white paint cannot be
distinguished perfectly from pixels alone: inspect the chosen source mode and
protection behavior before applying.

Toonz Raster results retain native palette paint, inks, and antialiasing tone.
Vector results update native region fills while retaining strokes and geometry.
Full-color results create a new level in the scene cast and preserve the source;
insert the result into the scene where required. Supported sample precision and
image geometry are retained. The model uses display-color proxies; accepted
full-color fills use exact native reference samples, including high-bit-depth
and HDR values. Distinct native fills sharing one model color require an explicit
reference-fill choice. References without a dominant flat native fill need
another reference or an explicit skip.
Undo and redo replay stored accepted results without
running the model again.

Review and corrections
----------------------

The comparison view provides synchronized before/after inspection, a draggable
wipe, and a reference overlay with adjustable opacity. Zoom, pan, fit, and
full-size inspection use the same drawing coordinates in each comparison.
Click a paint region to select its decision in the region table. The context
menu offers fill choices, skip, protection, and unlocking for regeneration.
Selected and protected regions are highlighted in the comparison view.

Choosing a fill or explicitly skipping a region locks that decision. Protecting
a region keeps its existing artwork and its decision while other regions are
generated. Unlock a decision when it should receive another prediction. Native
palette drawings also support choosing a supported existing palette style.
Full-color choices retain the exact reference samples, including values that
look identical in the model's display-color proxy.

Using several references
------------------------

Each checked reference is processed separately by the existing pretrained model.
Fills supported by every contributing reference can be selected automatically.
Disagreement, missing support, or multiple exact native fills remain unresolved
until the artist chooses a fill or skips the region. The workflow does not
silently average native colors or replace different palette styles with one
display color. Manual locked choices and protected regions remain under artist
control while references are combined.

Adding references increases inference time and may expose additional conflicts.
The reference set is limited to 32 drawings per target. Use a smaller reference
set or batch when the proposal memory budget is reached.

Selective regeneration
----------------------

Generation can target the drawing being inspected, unresolved regions, or the
selected regions. Accepted locked decisions and protected regions are retained
when their region geometry is unchanged. Unlock a region before requesting a
new prediction for it. Regeneration clears the drawing's reviewed status when
its decisions change; inspect it again before applying a reviewed batch.

Region numbers alone do not establish identity after artwork edits. If a
selected region changed or disappeared, generate a new drawing proposal and
select the current region. Vector geometry changes can require whole-drawing
regeneration. Changing reference assignments or native palette information can
also invalidate decisions even when the drawing still looks similar.
Changing extraction or clean-line settings clears the old analysis and region
decisions so the new line mask can be inspected before generation.

Saving review sessions
----------------------

Save the scene before retaining a painting session across application restarts.
Session controls save, restore, and clear reference assignments, proposals,
locked and protected decisions, and review progress. Completed decisions and
generation progress are also autosaved. Recovery uses the last completed
atomic save; an interrupted write does not replace the previous saved session.
Unfinished generation can continue after reopening the saved scene.

Review sessions are stored in local application data and do not embed source
artwork or pretrained models. Scene reference marks remain part of the scene.
A local session does not automatically travel with a scene copied to another
computer. Restoring a session checks its target drawings, references, native
regions, palette, and input settings against the current scene before enabling
application of the proposals. Changed or unavailable inputs require fresh
generation rather than applying stale decisions.
Resuming replaces the open review state; only saved entries that pass validation
can be applied. If saved input settings are unavailable, the open session keeps
its existing settings and decisions.

Input limits
------------

The workflow targets solid flat cel painting. Animated and procedural palettes
need a separate policy and are rejected where native style identity cannot be
preserved. Equal-colored native styles can require explicit region decisions.

Vector analysis uses the model's analysis scale. Tiny or hidden regions omitted
at that scale are reported and left unchanged. An open contour may have no native
fillable region; repair it with the existing vector tools and regenerate.
Complex paths or regions lost during model preparation can fail safely with an
error.

Computer guidance
-----------------

Recommended: Windows 11 x64, a modern four-core or better processor, 16 GB
system memory, and an SSD with about 10 GB free. Large scenes benefit from 32 GB
memory. These are recommendations, not minimum requirements.

CPU processing is supported. Compatible DirectX 12 hardware can accelerate
inference through DirectML. A particular GPU brand or CUDA installation is not
required. No minimum graphics memory or frame latency is specified.

The universal models occupy approximately 1.89 GB. Adding Windows accelerator
models increases this to approximately 3.52 GB. Downloads, updates, source
drawings, and temporary working data require additional space. Preloading avoids
some model-loading delay; it does not remove inference work.
