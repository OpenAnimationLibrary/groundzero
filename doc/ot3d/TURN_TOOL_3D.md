# Turn Tool: Z rotation in the 3D Viewer

Choose **3D Rotation: Z Roll** in the Turn Tool options, then drag horizontally.
Alternatively, hold **Ctrl before starting a drag** for Z roll while the tool
is in **X/Y Orbit** mode. Normal X/Y orbit keeps its existing behavior.

**Rotate by Step** and **Step Angle** apply to Z roll; holding Alt at the start
of the drag bypasses snapping. Rotate Left/Right commands also roll the 3D view.
**Reset Rotation** clears the roll. Reset View and the Left/Right/Top presets
return to unrolled views.

Z roll is a view orientation, saved with the Viewer room settings. It does not
key a scene camera or rotate model geometry. Old room settings start at zero
roll. Drawing and geometry queries share the same roll/pitch/yaw matrix; pointer
projection removes roll before solving the existing X/Y stage-plane mapping.

Native camera regression checks cover positive/negative roll, repeated turns,
side/top orbit angles, depth preservation and reverse pointer rotation. Windows
Viewer testing remains required for drag controls, picking, point-edit overlays,
pan/zoom, resets and save/reload of Viewer settings. This is separate follow-on
work and is not part of the #59–#61 alpha.7 package.
