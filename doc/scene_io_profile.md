# Scene save and load benchmark

`toonz/sources/toonzlib/tests/scenebench_test.cpp` times the save and the load of a large
synthetic scene file, phase by phase, and fails when what it loads differs from what it saved.

## The benchmark

It is registered as the ctest test `scenebench` (CMake option
`BUILD_SCENEBENCH_TESTS`, on with `BUILD_TESTS`). The `tests` job of the Nightly workflow runs it with the other tests, then
again with `ctest -V -R '^(scenebench|seexpr_animation)$'`, and shows every line
starting with `NOTICE:` as a notice of the run. The
[paired benchmarks](paired_benchmarks.md) run it with `--repeat 1` to compare two
builds.

It runs headless (`QCoreApplication`, an empty temporary stuff folder as in
`scriptengine_test.cpp`, the sandbox project) and builds in memory:

- 200 level columns of 500 cells (`--columns`, `--rows`), each with its own
  vector level (`--levels`, without drawings: only the scene file is
  measured). A third of the columns have random frame ids, which save as one
  `<cell>` entry per cell; a third are on twos (one entry per two cells); a
  third are on ones (one entry per run of 24 cells);
- 20 pegbars (`--pegbars`) with x, y and rotation keys every 4 frames, every
  column parented to one and keyed on x every 10 frames;
- a `blendFx` node between each column and the xsheet node, with its value
  keyed every 8 frames.

Each phase runs 3 times (`--repeat N`) and prints the median as
`NOTICE: <phase> <ms> ms (<count> <unit>)`, after the single runs. A phase
that throws prints `NOTICE: <phase> failed: <what>` and the others still run.
Any failed phase or round-trip comparison makes the test fail (exit code 1).
Comparisons include exact drawing placements and frame IDs, column and level
counts, keyframe counts, and internal and terminal FX counts. The output includes
the dense scene size, build time and summary, followed by the sparse-scene phases.

A separate sparse fixture keeps the dense benchmark workload unchanged. It has
two occupied columns separated by an empty column with a keyframe, followed by
512 empty columns (`--trailing-columns N`). The `save sparse plain` and
`save sparse compressed` phases time scene serialization only; setup, reload and
validation run outside the timer. They report the number of trailing columns.
Checks compare plain xsheet bytes before and after padding, round-trip the
interior column state, expand and shrink the occupied range between saves, and
exercise an entirely empty padded sheet. These are metadata fixtures; they do
not measure drawing-file serialization or end-to-end resource loading.

| Phase | What it measures |
|---|---|
| `save plain` | `ToonzScene::saveCopy`: the whole scene file written by `writeSceneFile`, as every scene save does, without the icon, the backups and the levels |
| `save compressed` | The same with the Compress Scene Files preference on ([compact scene files](compact_scene.md)) |
| `xsheet saveData plain stream` | `TXsheet::saveData` alone through a plain `TOStream`, using buffered writes and a final checked flush |
| `xsheet saveData compressed stream` | The same through a compressed `TOStream`: written to memory, then LZ4 and one write |
| `write plain bytes` | One `QFile` write of the plain scene's bytes: the floor of the file write |
| `load plain`, `load compressed` | `ToonzScene::loadTnzFile` into a new scene: the parse and the object building (not the level frame lists) |
| `free loaded scene` | Destroying a loaded scene |
| `read plain bytes` | One `QFile` read of the plain file: the floor of the file read |
| `open compressed` | The `TIStream` constructor on the compressed file: read, LZ4 decompression and the copies into the `istringstream` |
| `parse plain`, `parse compressed` | A `TIStream` walk of every tag, attribute and value without building objects: `load` minus `parse` is the object building |
| `scan plain` | `TIStream::skipCurrentTag` over the root tag: the character by character reading alone |
| `cell frame id regex` | The cost of compiling the frame id regular expression once per entry. The loader compiles it once and reuses it, so this phase is a reference cost, not a loader step |
| `cell frame id expand` | `TFrameId::expand` once per entry, as `TXshLevelColumn::saveData` does |
| `cell level lookups` | What `fixBiancoProblem` does for each cell after every load: a cell copy and two lookups by level name |
| `save sparse plain`, `save sparse compressed` | Scene saves with a configurable empty column tail, isolating the serialization-boundary scan from dense cell work |

How to read the numbers: `save plain` against `write plain bytes` gives the
serialisation cost; `load plain` against `parse plain` against `scan plain`
against `read plain bytes` splits the load into object building, tag parsing,
character reading and I/O. The three `cell` phases tell how much of the load
and save a single per cell step explains.

## Not measured

- The scene icon: `ToonzScene::save` renders frame 0 at every explicit save
  (`makeSceneIcon` in `toonz/sources/toonzlib/toonzscene.cpp`), and it makes the
  backups and looks up the project. It needs real drawings; time it in the
  application.
- The levels: `IoCmd::saveScene` (`toonz/sources/toonz/iocommand.cpp`) saves the
  dirty levels, and `ToonzScene::load` reads the frame list of every level
  (`loadResources`). The benchmark levels have no files.
- Sub-xsheets, sound and palette columns, Plastic deformations.
