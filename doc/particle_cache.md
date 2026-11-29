# Particle caches and OT artwork

The Particle Cache FX (in the Render group of Add FX) brings recorded particle
motion into the FX Schematic. Connect OT drawings or animated artwork to its
`Artwork` inputs, then composite the result with ordinary effects. The
companion bake command records OT's Particles and Tiled Particles effects into
a reusable cache package.

The feature is built on the complete Partio core library, including its
readers, writers, attribute data model and spatial-query implementation. Partio
does not simulate fluids, smoke, cloth or particles, and it does not render
artwork. Native simulation and sprite rendering are OT functionality.

The Particle Cache FX has no entry in the English label table
(`stuff/config/current.txt`), so FX Settings show its controls by their
parameter ids (`cacheFps`, `sceneFps`, `useBakedAppearance`,
`useManifestMapping` and so on). This guide uses those ids where a control has
no label. The options inside the controls ("Hold Samples", "Artwork Scale" and
the like) have their own names.

## Import motion and draw the particles

For falling leaves prepared in another application:

1. Export the motion in a Partio-supported format. Include a stable particle ID,
   position and, where available, size, rotation, velocity and age.
2. Choose **File > Particle Caches > Import Particle Cache...**. Select a cache
   file or the `cache.otpc` manifest of an OT cache package. A numbered cache
   file can identify its sibling sequence.
3. Inspect the attribute list and use the **Attribute Mapping** tab of the import
   dialog to match the source names. Position is required. Optional attributes have defaults. Set units
   and axes so the imported motion fits the drawing plane.
4. Connect leaf drawings or an animated leaf level to `Artwork1`, `Artwork2`,
   and further inputs of the Particle Cache FX. Artwork is rendered through
   OT's existing FX inputs, including raster, Toonz Raster and vector sources.
5. Set the cache and scene frame rates in FX Settings (`cacheFps` and
   `sceneFps`). A `cacheFps` of zero uses the package's rate; a bare sequence
   starts with the library adapter's default metadata. The import command
   initializes `sceneFps` from the scene. If the scene rate changes afterwards,
   update this control explicitly.
6. Choose cache artwork indices, stable-ID random assignment, or the other
   available assignment modes. Choose a fixed drawing, the cached drawing frame,
   cycling by particle age, or cycling by scene frame.
7. Adjust size, tint, opacity and ordering, then connect downstream FX or render
   through the Xsheet as usual.

The imported sequence is exposed at the current scene frame. Its initial column
duration follows the sequence's metadata frame rate; a static file uses ordinary
zerary-FX exposure behavior. Timing controls can hold, loop, reverse or retime
playback. Edit the column exposure when extending a loop or changing duration.

The inspector (**File > Particle Caches > Particle Cache Inspector...**) can
reopen or relink a selected cache, inspect attributes and change mappings with
undo. Its mapping is saved on the FX and does not modify the input file. To
enter attribute names directly in FX Settings, turn off `useManifestMapping`
(on the Mapping page). In that mode the inspector displays the active mapping
read-only and can relink the cache without changing animated mapping controls.
Turn `useManifestMapping` back on to edit mappings in the inspector.

Stable IDs identify particles across frames. Particle row order is not an
identity. The `interpolation` control offers **Hold Samples** (the default) and
**Interpolate Stable IDs**, which requires valid identities and handles
births/deaths explicitly. Missing files and missing
attributes are different errors. Missing-frame behavior is selectable, so an
intentional gap can hold or become transparent without hiding a corrupt file.

## Bake native snow or sparks

1. Build the effect with OT's **Particles** or **Tiled Particles** generator and
   connect artwork and control images as usual.
2. Select that generator in the FX Schematic and choose **File > Particle Caches
   > Bake Particle Effect...**.
3. Set the first and last frames, choose 8-bit or 16-bit artwork precision, and
   choose a new destination folder. Existing folders are never overwritten.
4. Choose the capture area. **Camera framing** is the default: it captures the
   camera's output pixel area at every frame, following animated column, parent
   and camera placement, including rotation and scale. **Custom FX area** lets
   you enter bounds that stay fixed in the particle effect's coordinates. Its
   initial bounds enclose the camera area at the first frame when the source is
   visible; otherwise they start at the camera's physical size. After you edit
   them, changing the first frame preserves your edits. Expand or reposition
   those bounds when controls or tiled particles need a larger evaluation
   region. Sampling density follows the camera's output resolution.
5. Leave **Use the completed cache in this scene** enabled to switch playback
   after a successful bake. The original generator and its inputs remain in the
   scene as an editable source node. For a zerary column, its
   exposure and stage placement stay on the cached playback. Undo restores the
   procedural source; undo does not delete exported files. Standalone sources
   retain an optional `Placement` connection so the cache inherits the same
   eligible input-column placement without rendering that source again.
6. Save and reopen the scene, or collect the project to move it to another
   machine. The package includes the recorded appearance required for playback.

Select a generator belonging to the current Xsheet. If a source is inside a
macro, explode the macro before baking; the command does not rewrite macro
membership or its exposed parameter interface. Gaps in the generator's column
exposure and frames where its column is behind the camera are recorded as empty
frames. Singular or invalid transforms report an error.

Native generators evaluate at whole frames. The command records every selected
frame rather than pretending that their integer simulations support arbitrary
subframe evaluation. Native trails and motion-blur contributions are captured
as ordered draw records.

Scene Multiplane Depth remains on the column during cached playback. Camera
framing includes the extra particle area needed by its blur, including under
rotated or sheared placement. Native weather depth size and opacity are also
recorded in the particle data for export and replacement artwork.

Procedural artwork inputs with unlimited duration are sampled over a fixed
range: frame 1 through the later of the bake's last frame and the scene's last
frame. This range stays the same for every captured sample, so random or cycling
artwork selection does not change its frame count during the bake. Finite artwork
inputs keep their own duration. The package records the procedural range's last
frame as the zero-based `artworkLastFrame` metadata value.

Prepared appearance is **individual particle artwork with transforms and draw
order**, not a flattened image of the whole effect. It preserves native color,
opacity, trails, blur and Tiled Particles' prepared image fragments. Sprite
assets use a versioned lossless channel format. Native sampling is nonlinear
8/16-bit; the cache renderer converts for linear output and can produce
8/16-bit or floating-point rasters. Selecting a higher output precision cannot
recover detail absent from the recorded artwork.

The captured artwork has finite resolution. Enlarging it greatly after baking
can reveal resampling. Rebake at a suitable camera resolution when higher
detail is needed. The capture region is also part of the result: camera framing
keeps the output viewport fixed while the local evaluation area follows the
scene transforms; a custom area keeps the local rectangle fixed instead. A
cache does not rerun an infinite control image when you change the camera after
baking. Custom areas under rotation or shear evaluate the enclosing output
pixel rectangle.

Native tiled-particle initialization depends on the evaluation viewport. The
bake uses a private causal replay with the chosen viewport for each frame. A
preview warmed with a different viewport or legacy simulation history can
therefore differ; comparisons must account for that framing and history.
Ordinary animated column and camera transforms are sampled per frame, rather
than freezing their placement at the first frame.

Baking replays births causally so a surviving particle keeps its identity and
random state after earlier particles expire. Legacy random-stack cold renders
can skip expired births and consume a different random sequence; comparing with
sequential live playback avoids that legacy history difference. Upstream native
particle controls are evaluated in private state as part of the capture too.

To reuse the motion with different drawings, turn off `useBakedAppearance`
(Cache page), connect replacement artwork and choose the appropriate size and
artwork modes. For native scale values, setting `sizeMode` to **Artwork Scale**
interprets the size as an artwork multiplier. The appearance is built from the
recorded particle data; native prepared fragments and recorded trails are used
only in baked-appearance mode. Generic trail and motion-blur controls apply to the replacement-artwork
path.

## Interchange and formats

Select a Particle Cache FX and choose **File > Particle Caches > Export Particle
Cache...** to export its
original particle data into a new directory. This does not bake downstream FX,
timing controls or the entire OT scene into another application's renderer.
Collect the OT project to share artwork and native effects.

The writer menu follows Partio's actual format registry:

| Capability | Extensions (including aliases) |
|---|---|
| Read and write | `bgeo`, `bhclassic`, `geo`, `hclassic`, `pdb`, `pdb32`, `pdb64`, `pda`, `ptc`, `ptf`, `pdc`, `prt`, `bin`, `itbl`, `atbl` |
| Read only | `mc`, `pts` |
| Write only | `rib` |

The dispatcher also accepts trailing `.gz`. Reader/writer support is specific
to the implementations in the pinned Partio version. In particular, BGEO is
**legacy version 5**; modern binary-JSON BGEO and `.bgeo.sc` are unsupported.
For Houdini interchange, use a compatible legacy export such as `.bhclassic`.

BIN versions 12 and 13 can store 64-bit particle IDs. Partio's integer attribute
model uses signed 32-bit values, so IDs outside that range report an error rather
than losing identity through integer narrowing.

Compression is handled by the OT adapter for every format, including codecs
that do not implement a gzip wrapper themselves. Gzip checksums and truncation
are checked before parsing. Filename extension matching is case-insensitive.

Formats do not all store the same attributes or types. Export checks for data
loss and fails unless the user explicitly allows unsupported attributes to be
omitted. RIB is write-only and cannot be validated by reimport through Partio;
it requires that explicit opt-in and produces output frame files, not a playable
OT cache package. Readable exports can include an OT manifest. Generic data
exports do not claim to retain native prepared sprite appearance.

## Packages, projects and failures

An OT package contains `cache.otpc`, particle frame files, and any native sprite
assets referenced by the manifest. Keep the package together. Scene references
use project-aware paths; collection handles package contents and relinking is
available through the inspector. Native input and control image levels remain
ordinary scene resources, because the original generator stays editable.

Writes use a temporary staging location and publish only after validation.
Cancellation, read failure or write failure must leave the scene and existing
destination untouched. A successful bake can therefore be kept without switching
the scene, or used immediately with a scene undo operation.

The implementation imposes explicit memory and input limits rather than loading
unbounded data: particle frames are limited to ten million particles and 1 GiB
of decoded attribute data, and the manifest supports up to 100,000 samples.
Native capture limits the raster dimension to 16,384, artwork memory to 512 MiB
per capture and draw count to one million. Oversized, malformed or unsupported
inputs report errors. The shared particle-frame and sprite caches have bounded
memory and reload changed files.

## For developers

A portable example project with external motion and native Standard/Tiled
Particles scenes, editable PNG artwork, cache packages and previews is built by
the Linux Build workflow. See the [example guide](particlecache-examples/README.md)
for the artifact and opening instructions.

- `toonz/cmake/Partio.cmake` pins and builds the complete upstream core, with
  zlib required. Separate Partio applications and Python bindings are not needed
  by OT's native C++ workflow.
- `toonzlib/particlecache.cpp` owns generic data, mappings, format capabilities,
  package parsing, playback and verified interchange writes.
- `stdfx/particlecachefx.cpp` owns deterministic sprite rendering and FX controls.
- `stdfx/particlebake.cpp` and the capture hooks evaluate native simulation in
  isolated state; `particlebakeio.cpp` stores and reloads native draw packages.
- `toonz/particlecachepopup.cpp` owns native import, inspection, export and bake
  commands. Shared scene preparation expands the scene FX tree and uses the
  renderer's request calculations to obtain the native generator's affine and
  viewport, including column-depth blur margins. Scene-resource discovery tracks
  cache assets separately from levels.

Upstream: [Partio](https://github.com/wdas/partio),
[license](https://github.com/wdas/partio/blob/main/LICENSE).
