# Native 3D in Groundzero

Experimental integration from [OpenAnimationLibrary/ot3d](https://github.com/OpenAnimationLibrary/ot3d/tree/b5b0ed9aab35283833c655c3a6fb8cd2d68012ba) by OpenAnimationLibrary Development and Rodney. The other guides here describe the source implementation. Groundzero keeps its existing rooms, application name, packaging and external OT3D launcher.

## First scene

1. In a new project open **Windows → Primitive Library**. Drag a cube and sphere into the Viewer. Alternatively load a GLB or A:M model as a level. Use **File → Import** for A:M choreography and keep referenced model files available.
2. Enable **3D Wireframe** in View. Select a model column and use the Animate Tool rotation controls. Try the Turn Tool for view rotation.
3. Connect both columns to **3D Merge** in the FX Schematic. Add a Three-Point Light downstream. Check model overlap, camera framing, Live Render, Preview and a final render.
4. Save to a new scene and reopen it. Verify column placement and FX connections. Test a copy of an A:M model with control point edits, an Action attachment and bone animation separately.

## Compatibility and validation

Use copies for testing. Stock OpenToonz and older Groundzero builds cannot be relied on to load native model levels, new channels, constraints, bindings or 3D effects. Render to an image sequence for interchange. The EXR document library is for inspection and sample transport. It does not turn the Viewer into a deep compositor.

Before merging, compare an existing 2D scene against edition, including Shape Tweens, palette keys, Vector Actions, tilt, camera focus and procedural surfaces. Verify saved room menus separately from the default template. Check Windows and macOS builds, Qt 6, GPU context shutdown and undo/redo. Mixed procedural and native material graphs need specific testing. Avoid combining this branch with separate constraint work until the stage-object implementation has been reconciled.
