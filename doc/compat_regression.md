# Compatibility regression check

The `Compat` job of `.github/workflows/tests_linux.yml` shows that a branch does
not change the behaviour of existing content compared with `edition`. It builds
one small tool twice, from `edition` and from the branch the run was started on,
runs the same workload with both and fails if any output differs.

The `Linux Tests` workflow runs nightly (03:03 UTC) and on manual dispatch
(Actions > Linux Tests > Run workflow, with the branch to compare selected); it does not
run on pull requests. The nightly run compares `edition` with itself.

## The tool

`toonz/sources/toonzlib/tests/compat_regression.cpp`, target
`compat_regression` (CMake option `BUILD_COMPAT_REGRESSION`, on with
`BUILD_TESTS`; it is not a ctest test).

    compat_regression [--require-rendering] <repository root> <output folder>
    compat_regression --load <scene.tnz> <output folder>
    compat_regression --resave <scene.tnz>

The first form writes:

| Output | Content |
| --- | --- |
| `pli/<key>.txt` | every `.pli` file of the repository (`thirdparty` excluded), as the level reader loads it: frame ids, per stroke its style, group depth, outline options (cap, join, miter) and control points (x, y, thickness), the regions, the palette pages and styles (id, tag, main colour, name) |
| `pli/<key>.pli` | the frames saved again with the level writer |
| `pli/<key>.<frame>.png` | each frame drawn by the vector renderer (128x128) |
| `scene.tnz`, `levels/` | a small scene built in memory: three columns of PLI levels (copied into `levels/`), a pegbar with keys, column keys, a blur FX with keys |
| `scene_dump.txt` | that scene loaded back: levels, columns and cells, stage objects with their keys and values at a few frames, FX nodes with their ports and parameter values, terminal FX nodes |
| `scene.<row>.png` | rows 1, 6 and 12 rendered through `buildSceneFx()` |
| `manifest.txt` | what was done, skipped or failed |

`<key>` is the path of the level in the repository, with `/` replaced by `__`
and spaces by `_`. With `--require-rendering` (first form only), a missing
OpenGL context or a failed scene render is an error and the tool exits with
status 1; without it the tool skips the PNG files. With `--load`, the tool writes
only `scene_dump.txt`, for a scene saved by the other build.

With `--resave`, the tool loads the scene without its resources, names its first
column and saves the scene over itself, as a batch tool that never starts an
editor saves it. `ci-scripts/mcp_corpus_old_gui_cases.py` compares that file
with the one the editor saves for the same scene, with the live bridge off and
on, for the old-format corpus (`ci-scripts/fixtures/corpus_old`).

The same source file is compiled in the `edition` tree (the job copies it, and
adds the CMake block between the `# compat_regression: begin` and `end` markers
when the `edition` tree does not have it), so it may use only the API that
`edition` has.

## The comparison

The job runs each tool on its own checkout (`out_base/`, `out_new/`), then the
new tool on the scene of the base one (`cross_new/`) and the base tool on the
scene of the new one (`cross_base/`). Every file of `out_base/` and `out_new/`
must be identical byte for byte (scene files after the normalisation below), and
each cross dump must be identical to the
dump of the scene it loaded. It reports one notice with the counts, one error
per differing file (the first 10, with the start of the `diff -u`, or the
number of differing pixels and the largest channel difference for a PNG) and
one error with all the differing names.

## What is normalised

- The scene holds no absolute path: the levels are copied next to the scene
  and loaded with the scene folder alias (`$scenefolder/levels/...`), and the
  generator written into the scene is `compat_regression` for both builds.
- The terminal FX nodes of a scene file are written in the order of their
  addresses (`TFxSet` is a `std::set` of pointers), which can differ between
  two builds: the comparison sorts the lines of the `<terminal>` block. The
  scene has a single internal FX for the same reason, and the dumps sort the
  FX nodes and stage objects by name.
- The levels of a cast folder are listed in the order of their addresses, so the
  comparison sorts the `<level id=.../>` items of such a line, and a level gets a
  random cast id when the scene is made, so the comparison checks that `castId`
  is present and ignores its value.
- Column FX nodes are dumped by type and column only: the time remap parameters
  of a column FX are saved only when used.

## Limits

- The renders need an OpenGL context: the job runs the tools under `xvfb-run`
  with the Mesa software renderer. The job passes `--require-rendering`, so it
  fails when rendering is unavailable: a tool exits with an error without a
  context, and the comparison reports an error when either `manifest.txt` does
  not say `opengl yes` or when `scene.1.png`, `scene.6.png` or `scene.12.png` is
  missing or empty in either output.
- The workload covers the PLI files of the repository and one synthetic scene.
  Raster and toonz raster levels, sub-xsheets and most FX are not exercised.
