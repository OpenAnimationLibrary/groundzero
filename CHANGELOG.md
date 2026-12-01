# Changelog

What GroundZero adds to and changes in OpenToonz. The newest release is at the top.

GroundZero is based on OpenToonz `master` at commit
`fd1dd94f5969aab3c98ce80879e671d532db068e` ("Fix Geometry Tool thickness on vector levels
(#7185)", 18 October 2026), the last OpenToonz commit merged into `edition`. That commit comes
after the OpenToonz 1.8.0 release (19 June 2026), and the source still reports version 1.8. The
work of the OT-Dev fork (OpenAnimationLibrary/opentoonz-dev) that OpenToonz did not have at that
commit is listed here as part of GroundZero. Later OpenToonz versions may contain some of it.

[The comparison with OpenToonz](doc/comparison_with_opentoonz.md) compares the two
applications area by area; the [guides](doc/README.md) describe each feature.

## Unreleased: first GroundZero release

### MCP server and Live Automation

- A local MCP server (`tools/mcp`) that lets an AI client such as Claude Code or Codex create,
  edit, render and save scenes through typed tools; see [tools/mcp/README.md](tools/mcp/README.md).
- Detached sessions: each session runs its own GroundZero worker process on its own documents,
  reading and writing only the folders it was given.
- Live sessions: **Windows > Live Automation** lets an agent inspect or edit the scene open in the
  editor, after you press **Connect**, in *Inspect only* or *Edit* mode and only in the folders
  you add.
- Each live edit is one undo step named *Live Automation: ...*; **Revoke**, **Disconnect** and
  **Stop Live Automation** in the status bar end an agent's access.
- The Live Automation panel copies the line that adds the server to Claude Code or Codex.
- Tools cover scenes, levels, drawing and painting, palettes and styles, the Xsheet, cameras,
  animation curves and expressions, rigs, deformers, poses, effects, audio and lip sync,
  sub-xsheets, storyboards, the shared Library, renders to PNG and MP4, and scene checks.
- Tools are grouped in toolsets; a session lists a small starter set and enables more on request.
- `doctor` checks an install and prints the client setup lines; a diagnostic bundle collects
  logs for a bug report.
- A workspace journal records each operation, so an interrupted operation is reported as
  completed or interrupted and an exact retry never runs twice.
- The adapter refuses an application, worker or live editor from a different release.

### Packaging

- Release downloads for macOS on Apple silicon (a disk image to drag `GroundZero.app` from onto
  Applications) and Windows x64 (a zip), each with a `.sha256` checksum, the MCP adapter and the
  Node.js that runs it, `NOTICES` and a CycloneDX bill of materials (`sbom.json`). The downloads
  are not signed or notarized.
- An installed application keeps your settings, layouts, library and projects in a per-user
  folder (`~/Library/Application Support/GroundZero/stuff` on macOS,
  `%LOCALAPPDATA%\GroundZero\stuff` on Windows), copied from a template on first start; a later
  release updates only the files you have not changed. A `portablestuff` folder is used first.
- Qt Virtual Keyboard (GPL or commercial only) is not shipped.

### Changed behaviour

- External-program effects do not run unless **Preferences > Preview/Render > Run External
  Effect Programs** is on (off by default).
- The render farm controller and servers start only with a shared secret in
  `config/secret.txt` of the farm root, and the submitting editor needs the same secret; peers of
  the previous protocol are refused.
- The PSD writers and the 16-bit PNG reader round instead of truncating, so semi-transparent
  pixels can differ by one step per channel from files written before.
- PSD levels and references with semi-transparent pixels load premultiplied and match the same
  picture saved as PNG.
- A palette BMP with coloured entries opens in colour; 4-bit, top-down and 4-bit run-length
  coded BMPs open as their pixels.
- A `.tzm` file with an unreadable number fails to load and names the number, instead of loading
  0 in its place.
- Raster Fill stores a translucent colour premultiplied.
- Lasso and polygon fills on vector drawings also paint nested regions and no longer paint a
  region the lasso cuts through; the rectangle fill decides "only unpainted" per region.
- Lock Alpha on a Toonz Raster brush sets the ink id along the whole stroke.
- Bake Deformers into Vector Level keeps points to 1/32768 unit instead of 1/256.

### Fixes

- Movie export: the WebM, APNG, MOV and MP4 writers get the exact frame rate, and movie and
  soundtrack exports keep the sound of the last frame.
- The PNG writer has a 16-bit option, and the TIFF writer declares its alpha as associated.
- Loaders refuse a PSD cut short, PLI and palette files of an unknown version (naming the
  version), and BMP depths they cannot read, instead of reading past the data.
- Scenes keep unknown top-level data through import, edit and save.
- A level's custom DPI and colour space gamma, mesh levels and Plastic skeleton vertices are
  saved with full precision.
- Expressions: a reference cycle no longer overflows the stack, and tokens after an expression
  are refused.
- Undo: the raster Eraser undoes with the options of its press, a deleted object gets its groups,
  node and lock back, and Load Level and Expose Level undo removes the column they created.
- Spiral, Cast Shadow and Spin Gradient give the same pixels on any tile; Free Distort and
  Corner Pin clear tiles no input lands on.
- Dragging in the FX Browser with no xsheet no longer crashes.
- The editor's diagnostic log redacts secrets.

## GroundZero additions to OpenToonz

Everything below is in GroundZero and was not in OpenToonz at the base commit named above.

### Drawing and brushes

- Vector Brush **Paint** modes: Paint Fills, Paint Behind, Paint Inside and Paint Selection.
- **Fluid Width**: the vector Brush thins the line where the pen moves fast.
- Photoshop `.abr` brush tips for the full-colour Brush (File > Import > Import Photoshop
  Brushes (ABR)...).
- Pump tool modes: Width, Opacity Brush, and thicken and thin brushes.
- Width profiles: taper, swell and saved width shapes for whole strokes (Level > Width Profile).
- Stroke opacity: an opacity per stroke and an opacity envelope along a stroke.
- Selection tool: an **Envelope** option, Free Deform on several frames and an Onion Skin Frames
  mode; line thickness after a Free Deform follows the change of area.
- **Gradient Transform** tool for linear and radial gradient fills, with Make Unique Style.
- Convert Brush Strokes to Outline Shapes (Level > Optimize).
- **Review Fills** before accepting a reshape in the Selection and Control Point Editor tools.
- Line Art and Colour Art layers on Toonz Vector levels, the Art Layer Manager and Create Colour
  Art from Line Art.
- **Lasso Cutter** tool for Toonz Vector levels, which keeps the fills it cuts.
- Animated pencil texture: Line Boil and Boil Hold on Texture styles.
- Inbetween matching: stroke pairs, zone hints, automatic matching, a custom ease curve and a
  choice for unmatched strokes.
- Cadmium assisted cel painting from painted reference drawings, with local models (Windows x64).

### Viewer and drawing aids

- Aspect ratio guides (1.66, 16:9, 1.85, 2.39, 2.40 and custom), a letterbox, a 4:3
  Center-Cut Guide and a custom outside-camera colour with opacity.
- Pegbar Guide drawn from `.fdg` peg-hole files.
- Light Table view with an opacity setting and per-column exclusion.
- Ghost Fade: opacity, tint and step for all onion skin ghosts.
- Motion Arcs overlay and a Spacing Chart panel.
- Per-column Outline View.
- Render Active Checks: View checks in rendered images.
- Lock Selection in Viewer for columns that should not be picked.
- Opt-in GPU compositing of raster levels in the viewer.

### Animation and rigging

- Offset layers: additive animation layers on columns, pegbars, the camera and the table.
- Master Controllers panel with sliders, a 2D pad, pose blending and drawing swap bake.
- Poses panel for additive, weighted rig poses, and a shared **Library** of rigs, symbols and
  pose sets.
- Rig view in the Stage Schematic, with published channels as node ports and a port filter.
- Rig Mapping: copy an animation between rigs by part name.
- Rig Breakdown and Rig Ease for every animated channel of the selected columns.
- Motion Presets panel with stock presets.
- Plastic tool: inverse kinematics in Animate mode, and columns that follow skeleton bones.
- X and Y rotation (tilt) channels for stage objects.
- Show Trajectory option of the Animate tool.
- Drawing Substitution and Substitution Slider panels.
- Symbols: Convert to Symbol, Symbol Timing and a Symbols panel; Distribute to Layers and
  Distribute to Frames.
- Spine JSON export, including Plastic meshes as mesh attachments.

### Timeline, Xsheet and Function Editor

- Per-column time remap curve with Hold, Loop and Reverse presets.
- Nestable, foldable column groups in the Xsheet.
- Insert Blank Drawing, and frame navigation past the scene end.
- Annotation columns for per-frame notes.
- Storyboard pane with panel notes, reordering that moves timing, bounded play and camera
  thumbnails.
- Function Editor: channel search, Fit Selected, Edit Keys, channel sets, comparison curves,
  breakdown keys and ease presets.
- Colour space interpolation for palette keys, and live palette keys in the Function Editor.

### Effects

- SeExpr: Expression Generator, Expression Color, Expression Surface and Expression Attribute,
  with a native formula editor, and SeExpr animation expressions.
- Deformers: Envelope Deformer, Envelope Deformer Plus, Curve Deformer, Free-Form Deformer,
  Bone Deformer, Shape Aware Deformer and Deformer Stack, with Deform Strokes and Bake
  Deformers into Vector Level.
- Cut-out and cel shading: Auto-Patch, Colour Override, Tone / Highlight, Light Shading and
  Colour Script.
- Cel effects: Cel Boil, Cel Boundary Blur, Cel Color Expand, Cel Color Keep, Cel Color Key,
  Cel Directional Blur, Cel Edge Lines, Cel Radial Blur, Cel Smoother and Cel Smoother v2.
- Comic and paint effects: Motion Lines, Burst Lines, Dot Screen, Watercolour and Rough Stroke.
- Compositing: Alpha Distance Gradient, Auto Matte, Edge Extend, Flow Displace, Light Wrap,
  Matte Choke, Print Process and Star Glow.
- 3D: GLB Model, 3D Transformer, 3D Plane and Three-Point Light.
- Colour: 3D LUT Bake, Reference Color Match, Neural Texture Style and EXR AOV Switchboard.
- Particle Cache FX that plays recorded particle motion with OpenToonz artwork.
- Multiplane Depth: focus blur and haze by column distance, as a scene setting.
- GIF output has an Optimize option, on by default (at most 5 fps and 32 colours; turn it off for
  the other GIF settings).

### Audio

- Animatable sound column volume.
- A level meter next to the Soundtrack button.

### File formats, import and export

- Export Lottie, Export Texture Atlas, Export Layered PSD, Export Animated SVG and Export PDF.
- A PSD level writer.
- PDF files load as raster levels (needs Poppler's `pdftoppm`).
- A dedicated EXR level type, built on OpenEXR 3.5 instead of TinyEXR.
- Optional compressed scene files (Preferences > Saving > Compress Scene Files).
- Particle caches: import, bake and export (File > Particle Caches).
- PureRef boards in the Reference panel, which holds several images.

### Interface and scene management

- Workflow menu with room sets (2D Tradigital, Cutout Digital, Stop-Motion, Characters) and
  launchers for related applications.
- Command Palette and Widget Inspector, the Charcoal, Midnight, Slate and Synthwave themes, and
  local diagnostic logs.
- Scene Check panel, and a check of the scene before rendering.
- Scene Cast: filters, a docked inspector, tags, covers, named collections and Library origins.
- Manage Media Cache, with a budget and cleanup of unused media.
- Recovery copies of open scenes, with File > Recovery Status....
- Plugin Manager for third-party FX plugins (Preferences > Addons).
- Create 3D LUT from Images in the File Browser, with the external OTLUT program.
- Save and Render in the Render menu.
- More JavaScript and Python scripting: image pixels, level frames, scene columns, rendering a
  frame and the scene open in the editor.

### Performance

- Faster scene save and load: no flush per line on save, and frame ids parsed with one compiled
  expression on load.
- The image cache can free memory on macOS and Linux, which now report memory shortage.
- Undo sizes are measured once and count held image data.

### Stability

- Unix crash reports are written signal-safely and shown on the next start.
- Windows Explorer thumbnails are rendered in a separate process, so the thumbnail provider loads
  no Qt or Toonz libraries.
- Hardened PSD, PLI, EXR and compressed-scene loaders, with fuzz tests.
- Many fixes found by the tests and by AddressSanitizer runs in CI.

### Building

- CI builds and tests on Linux, macOS and Windows for every pull request, with nightly
  sanitizer and compatibility runs.
- An experimental Qt 6 build (`-DOT_QT_MAJOR_VERSION=6`).
- Windows: OpenBLAS is built from its pinned 0.3.34 source with the build's own MSVC
  (`ci-scripts/install_openblas_windows.ps1`), in place of a prebuilt 2013 library whose large-page
  allocator turned off every privilege of the process. The prebuilt third-party archive the
  Windows build downloads is checked against its SHA-256.
