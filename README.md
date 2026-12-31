# GroundZero

<p align="center">
  <img src="toonz/sources/toonz/Resources/splash.svg" width="610" alt="OpenToonz Groundzero splash with a glitched wordmark">
</p>

GroundZero is a 2D animation application by **Open Animation Library**, built on
[OpenToonz](https://github.com/opentoonz/opentoonz). It keeps everything OpenToonz does and adds
tools for drawing, rigging, timing, effects and export, plus a local MCP server that lets an AI
client such as Claude Code or Codex work in your scenes.

## What GroundZero adds

- **Drawing:** Brush Paint modes (Paint Fills, Behind, Inside, Selection), Fluid Width, width
  profiles, stroke opacity and opacity envelopes, Envelope and Gradient Transform, Photoshop
  brush tips, Line Art and Colour Art layers.
- **Animation and rigging:** offset layers, Master Controllers, poses and a shared Library, the
  Rig view, Rig Mapping, Motion Presets, Plastic inverse kinematics, time remap, column groups
  and a Storyboard pane.
- **Effects:** SeExpr expression effects, deformers that work on vector strokes, cel, comic and
  watercolour effects, cut-out shading, GLB 3D models, Particle Cache, LUT and colour matching.
- **Export:** Lottie, Texture Atlas, Layered PSD, Animated SVG, PDF and Spine.
- **Viewer aids:** aspect ratio guides and letterbox, Pegbar Guide, Light Table, Ghost Fade,
  Motion Arcs and Spacing Chart.
- **AI automation:** an MCP server with detached sessions and live editing of the open scene.

[CHANGELOG.md](CHANGELOG.md) lists every addition and fix, and
[the comparison with OpenToonz](doc/comparison_with_opentoonz.md) shows what differs and which
files open in both.

## Download and install

Look for Windows alphas marked **Pre-release** on
[GitHub Releases](https://github.com/OpenAnimationLibrary/groundzero/releases).
Windows x64 downloads are `.zip` archives. A macOS disk image (`.dmg`) for Apple silicon
may arrive separately. Each download has a `.sha256` file. Intel Macs are unsupported.
Linux users can build from source.

The downloads are not signed or notarized.

- **macOS:** open the `.dmg` and drag `GroundZero.app` onto the `Applications` folder beside it
  (or into another folder), then eject the disk image. macOS blocks the first start of a
  downloaded copy: right-click `GroundZero.app` in `/Applications`, choose Open and confirm, or
  remove the quarantine mark once:

  ```sh
  xattr -dr com.apple.quarantine /Applications/GroundZero.app
  ```

- **Windows:** unzip the archive into a folder of your choice and start `OpenToonz.exe` from the
  `GroundZero` folder. Windows may warn before it starts an unsigned download.

Your settings, layouts, library and projects go to a per-user folder
(`~/Library/Application Support/GroundZero/stuff` on macOS, `%LOCALAPPDATA%\GroundZero\stuff` on
Windows). Both downloads carry an FFmpeg for movie formats; Preferences (FFmpeg Path) can name
another. Checking a download, updating and uninstalling are described in
[tools/mcp/README.md](tools/mcp/README.md#install).

## Connect an AI client

1. In GroundZero open **Windows > Live Automation**.
2. Choose *Inspect only* or *Edit*, add the folders the agent may use, and press **Connect**.
3. Under *Set up a client*, press **Copy for Claude Code** or **Copy for Codex** and run the
   copied line once in a terminal.

The agent's edits appear in the open scene, each as one undo step. Nothing listens until you
press Connect, and **Disconnect** or **Stop Live Automation** ends it. Sessions without the
editor, every tool and troubleshooting are in [tools/mcp/README.md](tools/mcp/README.md).

## Build from source

The [build guides](doc/README.md#building-and-testing) cover
[Windows](doc/how_to_build_win.md), [macOS](doc/how_to_build_macosx.md),
[Linux](doc/how_to_build_linux.md) and [BSD](doc/how_to_build_bsd.md). The application target
and executable are still named `OpenToonz`.

## Guides

[doc/README.md](doc/README.md) lists the user guides for each feature and the developer guides.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). Report problems in
[this repository's issues](https://github.com/OpenAnimationLibrary/groundzero/issues). The
default branch is `edition`.

## Licence

- The source outside `thirdparty` and `stuff/library/mypaint brushes` is under the Modified BSD
  License ([LICENSE.txt](LICENSE.txt)), as in OpenToonz.
- Files in `thirdparty` keep their own licences, given in their READMEs or sources; the MyPaint
  brushes are covered by `stuff/library/mypaint brushes/Licenses.txt`.
- Parts adapted from Tahoma2D and Ztoryc are credited in `stuff/doc/Tahoma2D-LICENSE.txt` and
  `stuff/doc/Ztoryc-LICENSE.txt`.
- The release archives include GPL programs, the LZO helpers and the FFmpeg programs that the
  editor starts as separate processes, and the macOS archive also includes GPL libraries (the
  x264 and x265 encoders used by the FFmpeg libraries that OpenCV loads). `NOTICES` in each
  archive gives the licence of every component and where to get the exact source of each GPL
  one.

## OpenToonz

OpenToonz is published by [DWANGO](https://dwango.co.jp/) and is based on Toonz Studio Ghibli
Version, originally developed by Digital Video, S.p.A., Rome, Italy, and customized by Studio
Ghibli. GroundZero keeps that source history, its licence and its contributors. For stock
OpenToonz, see [opentoonz.github.io](https://opentoonz.github.io/).
