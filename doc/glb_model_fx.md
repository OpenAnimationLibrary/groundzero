# GLB Model FX

Add **3D > GLB Model** from the FX Schematic, choose a `.glb` file, and connect
the output to the scene output or another raster FX. This is a zerary source
with no input port. It renders opaque grayscale or material-colored surfaces over a
transparent background, using the same CPU renderer for preview and final output.
The source model is never edited or written.

For a first test, set **Display Style** to **Solid** and **Lighting** to
**Headlight**. If the model is outside the view, adjust its Position, Camera
Distance, and Orthographic Height. There is no
automatic recentering or fitting: original model coordinates remain meaningful.

## Controls

| Page | Controls | Behavior |
| --- | --- | --- |
| Model | GLB File, Browse, Clear | Browse stores an absolute path. Clear restores transparent output and does not delete the model. |
| Model | Position X/Y/Z | Translation in model units, after scaling and rotation. |
| Model | Rotation X/Y/Z | Degrees, applied around the model origin in X, then Y, then Z order. |
| Model | Scale (%) | Uniform instance scale in percent; 100 preserves model size. |
| Animation | Animation | **Static Pose** (the default) shows the base geometry. **Embedded Animation** evaluates one GLB clip. |
| Animation | Clip | Blank selects the first embedded clip. Enter an exact clip name, or `#N` (1-based) for unnamed/duplicate clips. |
| Animation | Playback FPS | Maps OpenToonz's zero-based render frame to GLB seconds. The initial default is 24 fps. |
| Animation | Time Offset (seconds) | Source-time offset in seconds. It may be animated. |
| Animation | Speed | Playback multiplier; 0 freezes, negative values play backward. It may be animated. |
| Animation | Loop Mode | **Clamp** holds sampler endpoint values outside their ranges. **Loop** wraps by the selected clip's last key time. |
| Camera | Projection | Orthographic or perspective. The camera is on +Z, looking toward the origin, with +Y up. |
| Camera | Camera Distance | Distance from the origin in model units. Move the camera beyond the model's front surface. |
| Camera | Orthographic Height | Model-space height represented by the fixed 1,000-unit FX image plane. Larger values make the model smaller. |
| Camera | Vertical Field of View | Perspective view angle in degrees, on the same fixed image plane. |
| Camera | Near Clip, Far Clip | Positive distances from the camera. Far Clip must exceed Near Clip. Crossing surfaces are clipped before projection. |
| Appearance | Display Style | **Solid** (the default) or **Wireframe**: filled surfaces or visible triangle edges, with depth testing. Hidden edges are suppressed. |
| Appearance | Color Mode | **Grayscale** (the default) or **Material Colors**. |
| Appearance | Lighting | **Unlit** (the default) or **Headlight**: flat colors or faceted shading from a light at the camera. Wireframe is unlit, and the control is shown only for Solid. |
| Materials | Material | Selector, color and keyframe diamond: lists the chosen GLB's materials; edit or animate the selected material's RGB color. |

The fixed image plane is centered at the FX origin, independent of output
resolution, preview zoom, camera-box size, and tile boundaries. OpenToonz's
ordinary 2D affine is applied after 3D projection, so column/stage transforms,
preview zoom and output scaling work normally. Orthographic Height is not an
automatic fit to the current scene camera frame.

Numeric controls retain ordinary FX keyframing. File and mode selectors are
non-animated. Scene save/reopen, FX presets, cloning, reset, and undo/redo retain
the parameter values through the standard FX framework.

## Embedded animation playback

Embedded playback is opt-in: a scene keeps the static GLB appearance until
**Animation > Embedded Animation** is selected. It evaluates
node translation, quaternion rotation and scale channels and to deform skinned
meshes using the GLB joint hierarchy, inverse bind matrices and every retained
`JOINTS_n` / `WEIGHTS_n` influence set. Rigid animated nodes work without a skin.
The renderer evaluates the requested frame directly; it never advances a hidden
animation clock, so out-of-order tiles, subframes and render clones produce the
same pose for the same inputs.

The time mapping is explicit:

```text
sourceSeconds = Time Offset + (OpenToonz frame / Playback FPS) * Speed
```

The GLB's sampler timestamps remain seconds. **Playback FPS** only maps OpenToonz
frames to those seconds; it does not retime or rewrite source keys. The FX does
not read the scene FPS, which keeps rendering deterministic across
preview/final contexts and makes the mapping visible to the user. Set Playback
FPS to the scene rate when that is the desired relationship.

**Clamp** passes the resulting source time to the evaluator, whose individual
samplers hold their first/last values outside their key ranges. **Loop** wraps by
the selected clip's `lastKeyTime`, with exact end time returning to zero. Negative
speed and negative pre-wrap time are supported. A zero-duration clip cannot loop
and produces an explicit render error.

`STEP`, `LINEAR`, and `CUBICSPLINE` node animation are supported. Linear rotations
use shortest-path quaternion interpolation; cubic quaternion results are
normalized. Partial channels retain the node's authored values for components the
clip does not animate.

Morph-weight keys are retained by the loader but morph target deltas and
deformation are not supported; a selected clip containing such channels reports
that limitation without pretending they were applied. `KHR_animation_pointer`
material, camera or light property animation is not evaluated. Embedded GLB
channels are read-only runtime data: they are **not** copied into the Function
Editor, and they cannot be overridden there.

## Rendering scope

- Indexed and non-indexed triangle lists, strips and fans, including shared mesh
  instances and node transforms. The declared default scene is used; if none is
  declared, the first scene is used with a diagnostic warning.
- Static/base geometry remains the default. When Embedded Animation is enabled,
  node TRS animation and skeletal skinning are evaluated before projection.
- Opaque, two-sided geometry, with optional material base colors. Textures,
  material alpha, emissive properties, vertex colors and imported normals are not
  shaded. Headlight uses geometric face normals after deformation and is
  intentionally faceted.
- Morph deformation and imported cameras and lights are not supported.
- Point and line primitives are skipped with a diagnostic warning. A scene
  without triangle surfaces, or entirely outside the clip range, is transparent.
- Four coverage/depth samples per pixel produce premultiplied antialiased RGB
  output at 8-bit, 16-bit, and floating-point precision. Normal downstream FX
  and Over compositing can use the resulting raster.

## Material colors and native OpenToonz animation

Choose **Appearance > Color Mode > Material Colors**, then open **Materials**.
The selector lists the GLB's material names, with numbered labels to distinguish
duplicates. Unnamed entries use `Material N`. Geometry without an assigned
material uses an additional white `Default material`. All parts sharing one
material use the same color override.

Select a material, adjust its color, and click the diamond to set a key. Move to
another frame, change the color, and click the diamond again. These are native
OpenToonz color parameters: the FX interpolates between keys, and color edits and
key changes support undo/redo. As with other animated FX controls, changing a
color between existing keys previews the change until you set a key. The FX
dialog and Function Editor share the same curves. After a material is edited or
keyed in the FX dialog, it appears in the Function Editor's FX listing under
**Materials > material name > Red, Green, Blue**. The listing updates as overrides
are created; untouched materials do not create scene parameters merely by being
viewed. Enable **Show All Channels** to include unkeyed RGB curves.

The channel groups use parameter identity rather than material names or row
positions, preserving active curves when another material is added. Retained
overrides from a replaced or unavailable GLB are labeled
`Inactive material N`; restoring the original file restores their active names.
Reset removes their listing and clears stale curve selections. Material channels
are not registered as expression-reference names.

The list is read-only discovery; just opening it does not add parameters to the
scene. The first edit stores a scene-owned override. Scene/preset persistence
and FX cloning retain its color curves. The source GLB remains untouched.

Identity uses the SHA-256 of the GLB contents plus the material index, rather than
the name or list position alone. Moving an unchanged GLB keeps its overrides.
Changing its contents creates new material identities: prior overrides remain
stored but inactive, with a notice in the editor. Restoring the original file
contents restores those associations and animation. Colors are not migrated
automatically between edited or re-exported models.

Base-color factors are linear in glTF and are converted to sRGB for display.
Overrides use OpenToonz's native RGB controls; interpolation is sampled at full
parameter precision for 16-bit/float rendering. Headlight modulation occurs in
linear light in material mode. No textures, metallic/specular response, emissive
shading, vertex colors, or material transparency are evaluated. A textured model
may therefore look quite different from its textured appearance in another app.

## Files, errors and memory

The loader remains [read-only](glb_loader.md). Missing, malformed or unsupported
files, invalid camera settings, unknown clips, invalid animation data or invalid
skin bindings produce a render error with the FX identifier, reason and source
path. An empty file field is intentionally transparent.

Only absolute or ordinary filesystem-relative paths are supported. Relative
paths use the application's working directory; project aliases and dependency
collection are not implemented. Use Browse for an unambiguous saved reference.

Immutable loaded data and up to eight recently projected poses/frames are
shared by render clones, so concurrent frames, preview tiles and downstream 3D
nodes do not evict one another. Least recently used projections are dropped
first, and older ones also when their geometry exceeds 256 MiB in total. A
mutex protects file loading and cache lookup; projection and rasterization run
without holding it, and requests for a projection that another thread is
preparing wait for that result. Clip index and evaluated source time are part
of the projected-scene cache identity. Changing file path, modification time, size or availability
invalidates the loader and raster cache keys on the next render request.
Replacing a file while preserving both its timestamp and size is not detected;
use a different filename in that case. There is no background file watcher, so
request a new preview after externally changing the source.

Projected geometry has a separate 256 MiB budget, including vector growth.
Temporary tile data is also bounded; the FX reports its memory needs to the
render scheduler and processes large direct requests in row bands. These are
resource limits, not a restriction to simple models. Render cancellation is
checked during geometry preparation and rasterization.

## For developers

The loader, pose evaluator and renderer build and test without OpenToonz; see
[Read-only GLB loader](glb_loader.md) for the standalone build, the tests and
the `glb_inspect` and `glb_render` utilities. `glb_render` is a static
command-line rendering utility. GLB Model FX playback is tested through the FX
tests (`celfx_glbmodelfx`, `celfx_threepointlightfx`, `celfx_transform3dfx`).
