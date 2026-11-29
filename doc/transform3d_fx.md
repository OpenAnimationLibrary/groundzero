# 3D Transformer and 3D Plane

Both FXs are in the **3D** group of Add FX, with GLB Model, Expression Surface
and Three-Point Light. 3D Plane puts a raster image on a plane in 3D space. 3D
Transformer moves, rotates and scales a 3D source (a GLB Model or a 3D Plane)
without flattening it to pixels first.

## 3D Transformer

Add **3D > 3D Transformer** in the FX Schematic and connect a compatible 3D
source to its `Source` port. The node applies an additional animated model-space
transform without flattening the source to pixels. It can be connected directly
to the scene output or placed before another 3D-aware node such as Three-Point
Light. Multiple 3D Transformer nodes may be chained; they are evaluated from the
source outward.

The `Source` port accepts only 3D sources; a normal raster FX cannot be
connected to it. An unconnected transformer renders transparent.

### Parameters

The settings page is called Transform.

| Control | Behavior |
| --- | --- |
| Canvas Gizmo | Selects Translate, Rotate, or Scale handles shown by the Edit Tool. This selector is saved but not animated. |
| Position X/Y/Z | Translation in model units. |
| Rotation X/Y/Z | Euler rotation in degrees, applied in X, Y, Z order. |
| Scale X (%), Scale Y (%), Scale Z (%) | Independent axis scale in percent. `100` preserves the incoming size. Scale must remain positive. |

All nine transform values use normal OpenToonz FX keyframes and Function Editor
channels. The input model and its GLB file are never modified.

### Canvas gizmo

Select the 3D Transformer node, choose the **Edit Tool**, and choose a Canvas
Gizmo mode in FX Settings:

- **Translate** shows red X, green Y, and blue Z arrows. Drag an axis to change
  only that component. Drag the center square for free XY movement.
- **Rotate** shows separate X, Y, and Z rotation rings. Drag a ring to change its
  corresponding Euler angle.
- **Scale** shows axis boxes for nonuniform scale. Drag the center box for
  uniform proportional scaling of the current X/Y/Z values.

Hold **Alt** for the Edit Tool's existing precision-drag behavior. Hold **Shift**
to snap translation, rotation, or scale to practical increments.

The gizmo uses the conventional X-red, Y-green, Z-blue axis colors. The X and Y
rotation rings are flattened so all three axes remain selectable from the 2D
canvas; a single 2D angle control would be unable to distinguish true X, Y and Z
rotation. Translation and scale use the same FX-gadget undo, selection,
keyframe and picking path as other FX gadgets.

The gizmo is drawn on the canvas only. The FX swatch shows the effect of every
transform but has no gizmo and takes no Edit Tool input.

Position X and Y place the gizmo using the GLB Model default orthographic mapping
(100 canvas units per model unit), so it initially tracks a default GLB source.
The actual transform remains model-space and is exact. The gizmo does not read
the source's camera: a source with a changed camera, projection, or its own
upstream translation can render away from the overlay.

### Transform order and rendering

The GLB Model node's transform is evaluated first. Each downstream 3D Transformer
then applies scale, X/Y/Z rotation, and translation. The camera transform,
clipping, projection, face lighting, depth testing, antialiasing, and raster
output occur afterward. This preserves correct silhouettes and face normals for
nonuniform scaling and allows Three-Point Light to shade the transformed model.

The ordered transform stack participates in the GLB render cache identity.
Clones, scene persistence, presets, preview, final render, 8/16/float output and
render cancellation use the normal FX framework paths.

## 3D Plane

Connect an image or raster FX to **3D > 3D Plane** (its settings page is titled
Image Plane), then connect 3D Plane to **3D Transformer**. 3D Plane centers the
source's finite bounding box on a two-sided, camera-facing plane. At the
default orthographic view, one source pixel occupies one output pixel. The plane
has no visible background: the source's premultiplied alpha defines its
silhouette, including antialiased edges and holes.

The source is evaluated once per requested scene at its native pixel
coordinates. The plane accepts a finite source bounding box of at most 8192
pixels per side and 16 megapixels in total. An unbounded generator needs a
bounded input or crop before this FX. The input's box is centered on the plane;
any offset from the scene origin is removed. Animated raster inputs are
evaluated at the requested frame.

3D Transformer supplies position, rotation, and scale before the plane is
projected. 3D Plane uses orthographic projection and nearest-neighbor texture
samples; camera crossings are culled. 3D Plane has no transform controls of its
own.

A plane lit by Three-Point Light keeps its colours: the image is an unlit
surface, unless an Expression Surface is attached.

The renderer samples the input's RGBA texture inside two triangles. Zero-alpha
texels leave the depth sample empty; there is no colored rectangular backing.
Transparent raster data is never converted to an alpha threshold or polygon
outline.
