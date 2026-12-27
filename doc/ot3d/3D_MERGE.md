# 3D Merge and scene editing

Connect native model columns to **3D Merge** in the FX browser's **3D** category.
The node has expandable typed model inputs; connecting the last spare input
adds another. The original **Foreground** and **Background** port names remain
for scene compatibility, followed by Model1, Model2, and so on.

New nodes enable **Shared Depth**: nearer geometry wins at each pixel,
independently of input order. All native A:M and native GLB columns use the
scene camera and can intersect correctly. Models remain immutable sources;
merging does not concatenate or duplicate their triangle arrays. Textures,
material shaders, per-source wireframe, opacity, lighting, and geometry
transforms remain available before raster output.

Old saved nodes retain foreground-over-background composition. Enable Shared
Depth explicitly to upgrade one. Disable it when intentionally compositing
sources with independent camera/projection conventions. Shared Depth rejects
incompatible cameras rather than comparing unrelated depth values. The regular
2D Over node keeps its existing behavior. Coincident surfaces still require
an intentional separation to avoid ambiguous depth ties. In Shared Depth mode,
source opacity is evaluated on the participating surfaces; legacy composition
retains its post-coverage layer fades.

## Move the group

Connect **models → 3D Merge → 3D Transformer → shared lighting → Xsheet/2D FX**.
Use the Transformer's Geometry target and Position, Rotation, and Scale controls
to adjust the whole group. Individual model columns retain their own placement.
The native regression covers translation, rotation, and nonuniform scale across
49 columns, together with typed-port cloning and scene persistence.

## Work with Preview off

New Viewers show native A:M and GLB models with flat shading. Use
**View > 3D Wireframe** to see the triangle edges in the active Viewer.
These are the edges of the preview mesh, which can differ from an A:M spline
cage. Preview and final rendering keep their own settings. A Model FX set
explicitly to Wireframe continues to show edges.

In the normal camera view, place a drawing column above a model to trace or
animate over it. With equal Z and stacking order, put the drawing to the
right of the model in the Xsheet. A background drawing goes to its left.

Select the Merge or its downstream 3D Transformer/lighting node in the FX
Schematic. The normal Viewer displays that group's geometry and transforms,
replacing its original model columns. This uses geometry queries, not Preview
or raster input evaluation. Camera view and the orbiting 3D view are supported.
The Control Point Editor keeps its existing source-editing display.

The group snapshot is cached until an FX, model, frame, scene, or stage-object
change invalidates it. Groups above one million display triangles use wireframe
bounding boxes where world bounds are available. Ordinary model viewing also
shows bounds for extra models instead of dropping the remaining columns when
its detail budget is exhausted. This keeps large layouts navigable without
changing the full render geometry.

## Frame the camera without resizing models

Choose **View > Frame 3D Group with Camera** with the group/controller selected.
Without a selected 3D group, the command frames visible native model columns.
It computes bounds in the current camera's coordinates, preserves camera
orientation, and moves the camera to include every bounds corner with a 10%
margin. It then fits the camera outline in the Viewer. The camera move is keyed
at the current frame and supports Undo/Redo; existing keys are restored on Undo.
Model geometry, instance scale, camera resolution, and field dimensions remain
unchanged. Current-camera rigs must remain in front of the legacy table plane.

A:M model coordinates are converted from centimeters using
`Stage::inch / 2.54`. OT3D's default camera field is 16 by 9 inches, approximately
406 by 229 mm at the table plane. A 72-meter village is consequently much larger
than that default field. Large camera/model Z values alone do not establish an
incorrect import scale. The framing command calculates the needed distance
instead of requiring a guessed offset or a destructive model resize. Framing
uses the scene camera; separate per-branch camera FX require their own setup.

Customized menubars can add `MI_3DWireframe` and `MI_Frame3DGroupCamera` through
the menu editor. Both commands are registered for shortcut configuration.

## Validation and remaining work

Portable rendering tests cover 49 immutable sources, input-order-independent
visibility, intersecting depth planes, nested affine placement, source alpha
and filters, common contours, incompatible camera diagnostics, cancellation,
and legacy layer composition. Camera framing tests use a 72-meter scene,
rotated/portrait cameras, and an initially distant camera. Native application
regressions cover 49-column group transforms, geometry unprojection, typed
clone/reload, and old-scene composition defaults.

Full Windows application execution, interactive manipulator acceptance, camera
Undo/Redo, and scene save/reopen remain application validation gates. Shared
Depth groups currently use the software renderer and ordinary Viewer; GPU Live
Render reports an unsupported-group diagnostic. Apply Toon Line after a shared
depth merge for a common contour; branch-specific contour styles and cast
shadows are follow-up work. Additional layout tools such as frame-selection,
group pivots, model picking and a scene outliner can build on these groups.

The choreography loader and dense-model parsing/tessellation changes remain in
the separate choreography import PR. These changes do not include user assets.
