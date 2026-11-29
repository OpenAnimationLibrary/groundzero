# GroundZero compared with OpenToonz

GroundZero is built from the OpenToonz source. This page compares it with stock OpenToonz at the
commit GroundZero is based on: OpenToonz `master` at `fd1dd94f5` (18 October 2026), after the
1.8.0 release (see [CHANGELOG.md](../CHANGELOG.md)). Everything not listed here works as it does
in OpenToonz. The [guides](README.md) describe each GroundZero feature.

## Features that differ

Only rows where the two differ. "No" means stock OpenToonz has no such feature.

### Drawing and painting

| Feature | OpenToonz | GroundZero |
| --- | --- | --- |
| Vector Brush Paint modes | Normal only, with Draw Order | Normal, Paint Fills, Paint Behind, Paint Inside, Paint Selection |
| Speed-sensitive vector line width | No | Fluid Width |
| Photoshop `.abr` brush tips | No | Imported as tips for the full-colour Brush |
| Pump tool | Pump only | Also Width, Opacity Brush, thicken and thin modes |
| Width profiles for whole strokes | No | Built-in shapes and a saved library |
| Opacity per vector stroke | No | Overall opacity and an envelope along the stroke |
| Selection tool Envelope | No | Envelope with eight handles |
| Free Deform on several frames | No | Yes, and an Onion Skin Frames mode |
| Gradient fills | Numbers in the Style Editor | Gradient Transform tool with handles, Make Unique Style |
| Outline shapes from brush strokes | No | Convert Brush Strokes to Outline Shapes |
| Review of fills after a reshape | No | Review Fills |
| Line Art and Colour Art layers | No | Four art layers, Art Layer Manager, Create Colour Art |
| Lasso Cutter tool | No | Yes, keeps the cut fills |
| Animated pencil texture | No | Line Boil and Boil Hold on Texture styles |
| Inbetween stroke matching | No hints | Stroke pairs, zone hints, automatic matching, ease curve |
| Assisted cel painting | No | Cadmium, with local models (Windows x64) |

### Viewer and drawing aids

| Feature | OpenToonz | GroundZero |
| --- | --- | --- |
| Aspect ratio guides and letterbox | No | 1.66, 16:9, 1.85, 2.39, 2.40, custom, and a 4:3 Center-Cut Guide |
| Outside-camera colour | Preview background colour | Optional custom colour with opacity |
| Pegbar Guide | No | From `.fdg` peg-hole files |
| Light Table | No | View with opacity and per-column exclusion |
| Onion skin ghost fade | Paper Thickness and per-marker opacity | Also Ghost Fade: opacity, tint and step for all ghosts |
| Motion paths | No | Show Trajectory in the Animate tool, Motion Arcs overlay, Spacing Chart panel |
| Outline View per column | No | Yes |
| View checks in renders | No | Render Active Checks |
| GPU compositing in the viewer | No | Optional, experimental |

### Animation and rigging

| Feature | OpenToonz | GroundZero |
| --- | --- | --- |
| Offset (additive) animation layers | No | On columns, pegbars, camera and table |
| Master Controllers, Poses, Library panels | No | Yes |
| Rig view in the Stage Schematic | No | Published channels as ports, port filter |
| Rig Mapping, Rig Breakdown, Rig Ease | No | Yes |
| Motion Presets panel | No | Yes, with stock presets |
| Plastic tool | Animate mode without IK | Inverse kinematics, columns that follow bones |
| Stage object tilt (X and Y rotation) | No | Yes |
| Symbols | Sub-xsheets | Also Convert to Symbol, Symbol Timing, Symbols panel, Distribute to Layers and Frames |
| Spine export | No | Export to Spine JSON, with Plastic meshes |

### Timeline, Xsheet and Function Editor

| Feature | OpenToonz | GroundZero |
| --- | --- | --- |
| Time remap per column | No | Curve with Hold, Loop and Reverse |
| Column groups | No | Nestable, foldable groups |
| Storyboard pane | No | Panel cards, notes, reordering that moves timing |
| Annotation columns | No | Yes |
| Insert Blank Drawing, frame navigation past the end | No | Yes |
| Function Editor workflow | Spreadsheet and graph | Also search, Edit Keys, channel sets, comparison curves, breakdown keys, ease presets |
| Colour space interpolation of palette keys | No | Yes, and live palette keys in the Function Editor |

### Effects

| Feature | OpenToonz | GroundZero |
| --- | --- | --- |
| SeExpr effects | No | Expression Generator, Color, Surface and Attribute, and SeExpr animation |
| Deformer effects | No (Plastic skeletons only) | Envelope, Envelope Plus, Curve, Free-Form, Bone, Shape Aware, Deformer Stack; Deform Strokes and Bake to vector |
| Cel, comic and compositing effects | No | 10 Cel effects, Motion Lines, Burst Lines, Dot Screen, Watercolour, Rough Stroke, Light Wrap, Matte Choke and others |
| Cut-out shading | No | Auto-Patch, Colour Override, Tone / Highlight, Light Shading, Colour Script |
| 3D effects | No | GLB Model, 3D Transformer, 3D Plane, Three-Point Light |
| Colour effects | No | 3D LUT Bake, Reference Color Match, Neural Texture Style, EXR AOV Switchboard |
| Particle caches | No | Particle Cache FX, bake and import |
| Multiplane depth of field | No | Focus blur and haze by column distance |
| External-program effects | Run | Run only when Preferences > Preview/Render > Run External Effect Programs is on (off by default) |
| GIF output | No Optimize option | Optimize on by default: at most 5 fps and 32 colours |

### Files, import and export

| Feature | OpenToonz | GroundZero |
| --- | --- | --- |
| Lottie, Texture Atlas, Layered PSD, Animated SVG, PDF export | No | Yes |
| PSD level writer | No | Yes |
| PDF as raster levels | No | Yes, with Poppler's `pdftoppm` |
| EXR reading | TinyEXR | OpenEXR 3.5, with an EXR level type |
| Compressed scene files | No preference | Preferences > Saving > Compress Scene Files (off by default) |
| Reference panel | No | Several images, PSD layers and PureRef boards |

### Interface, scripting and tools

| Feature | OpenToonz | GroundZero |
| --- | --- | --- |
| Room sets | Default and Studio Ghibli | Also 2D Tradigital, Cutout Digital, Stop-Motion and Characters, in a Workflow menu |
| Command Palette, Widget Inspector | No | Yes |
| Themes | 8 | Also Charcoal, Midnight, Slate and Synthwave |
| Scene Check | No | Panel, and an optional check before rendering |
| Scene Cast | Folders and levels | Also filters, inspector, tags, covers, named collections |
| Media cache management | Clear Cache Folder | Also Manage Media Cache with a budget |
| Autosave recovery | Autosave | Also recovery copies and File > Recovery Status... |
| Plugin Manager | No | Preferences > Addons |
| Scripting | Image, Level, Scene, StageObject, Renderer and others | Also pixels, level frames, scene columns, frame renders, the open scene |
| AI automation | No | MCP server with detached and live sessions ([tools/mcp/README.md](../tools/mcp/README.md)) |
| Render farm | No authentication | Controller, servers and submitter share a secret; other peers are refused |

### Install and build

| Feature | OpenToonz | GroundZero |
| --- | --- | --- |
| Downloads | Installers from opentoonz.github.io | Unsigned archives on GitHub Releases for macOS (Apple silicon) and Windows x64 |
| Where settings live | A stuff folder set at install (for example `C:\OpenToonz stuff`) | In an installed archive, a per-user stuff folder copied from a template on first start |
| Build dependencies | Qt 5, Boost, OpenCV and the libraries in `thirdparty` | The same, plus Bison 3.8.2, Flex 2.6.4 and Python 3.10+ for SeExpr; OpenEXR, Partio and SeExpr are downloaded at configure time |

## File compatibility

### OpenToonz files in GroundZero

GroundZero opens scenes, levels and palettes saved by OpenToonz. A few things look or behave
differently when they open:

- PSD levels and references with semi-transparent pixels load premultiplied, so their edges are
  darker than in OpenToonz and match the same picture saved as PNG.
- A palette BMP with coloured entries opens in colour; 4-bit, top-down and 4-bit run-length
  coded BMPs open as their pixels.
- A `.tzm` file with a number that cannot be read fails to load instead of loading 0.
- External-program effects do not run until the preference above is on.

### GroundZero files in OpenToonz

A scene or level that uses none of the GroundZero features saves as OpenToonz saves it: the scene
version (71.1) and the PLI versions are the same. A file that uses one of them can lose that data,
render differently or fail to open. The Scene Check panel lists what a scene uses when **Older-build
Compatibility** is on ([scene_checker.md](scene_checker.md)).

Stock OpenToonz cannot open:

- a scene with storyboard notes, published rig channels or offset layers: its loader stops on
  the extra data;
- a vector level (PLI 150.1) with an opacity envelope on any stroke;
- a PDF level: it has no PDF reader.

Stock OpenToonz opens but loses or ignores:

- time remap (shows the original timing), column Color Effects, multiplane depth settings, tilt
  and camera depth channels, and SeExpr animation;
- effects it does not have: OpenToonz creates a placeholder external-program effect for an
  effect type it does not know, so the effect does not render as in GroundZero;
- the overall opacity of vector strokes (the drawing opens at full opacity) and Line Boil on
  Texture styles (the texture stays still);
- morph hints, Scene Cast tags, covers and collections, Library origins, pose libraries and
  Function Editor channel identities, which it drops when it saves the scene.

Compressed scenes use the `TABc` LZ4 header that the OpenToonz scene reader already handles; this
has not been tested with stock OpenToonz builds, so save plain scenes to exchange them.

Files that only GroundZero reads or writes: particle caches (`.otpc`), colour profiles
(`.gzcolor`), texture references (`.gzstyle`) and motion presets (`.tnzmotion`).

## Removed or changed in behaviour

- The render farm needs a shared secret on every machine; GroundZero farm peers do not work with
  OpenToonz controllers or servers.
- External-program effects are off by default.
- GIF output is optimized by default (see the table).
- The PSD writers and the 16-bit PNG reader round instead of truncating, so semi-transparent
  pixels can differ by one step per channel from files OpenToonz writes.
- Raster Fill stores a translucent colour premultiplied.
- Lasso and polygon fills on vector drawings also paint nested regions and do not paint a region
  the lasso cuts through.
- Release archives do not include Qt Virtual Keyboard or the Neural Style host. Both carry an
  FFmpeg for movie formats; Preferences (FFmpeg Path) can name another.
- Intel Macs are not supported. There are no release archives for Linux; build from source
  there.

## What stays the same

- The file formats: `.tnz` scenes, `.pli` vector levels, `.tlv` Toonz Raster levels, `.tpl`
  palettes, and every raster and movie format OpenToonz reads and writes.
- The tools, the Xsheet and Timeline, the FX and Stage Schematics, the Function Editor, the
  Flipbook, the batch renderer and the existing effects and their parameters. A few render fixes
  to existing effects are listed in the changelog.
- The stuff folder layout, the Default and Studio Ghibli rooms, shortcuts and the eleven
  translations.
- The executable is still named `OpenToonz` and the application reports version 1.8.
- The source licence: Modified BSD, as in OpenToonz.
