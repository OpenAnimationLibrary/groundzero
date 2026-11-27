# Compact scene files

An optional way to save the scene file (`.tnz`) compressed. It is off unless the
preference is turned on.

## Use

**Preferences > Saving > Compress Scene Files (smaller, loads faster; older
versions can't open them)** (off by default). When it is
on, every scene save (Save Scene, Save All, autosave, Save Scene As, Save a
Copy, sub-xsheet export) writes the scene compressed. Turning it off writes
plain XML again from the next save. GroundZero opens both kinds, so a project
can mix them. The preference only affects the scene file; levels, palettes and
the `.bak` backup copy are saved the same way either way (the backup is a plain
copy of the previous file, whatever its kind).

## File format

The compression is the one `TOStream` already has
(`common/tstream/tstream.cpp`, used for compressed `.tpl` palettes). It is LZ4,
which tnzbase links.

```
offset  size  content
0       4     "TABc"
4       4     0x0A0B0C0D, written in the byte order of the writer
8       4     decompressed size of the XML
12      4     compressed size
16      n     one LZ4 frame holding the usual `.tnz` XML
```

`TIStream` recognizes the file by the first byte ("T" instead of "<") and
decompresses it into memory, so every reader of scenes
(`ToonzScene::loadTnzFile`, `loadFrameCount`, the file browser, the farm)
reads a compressed scene with no change. Files written on a machine of the
other endianness are read too.

## Safety

- The scene is written to `<name>.tnz.tmp` and then replaces the scene file.
  `TOStream` writes a compressed file only when it is destroyed and cannot
  report a failure then, so after the write `ToonzScene` checks that the
  temporary file starts with `TABc` and otherwise deletes it and throws,
  leaving the previous scene untouched.
- The reader rejects as corrupted files a truncated header or payload, a
  declared size that LZ4 could not reach, and a declared size smaller than the
  data.

## Lazy level loading

Compression does not change level loading. `TXshSimpleLevel::load` only reads the frame list of a
level (`TLevelReader::loadInfo`) and registers empty frames; images are read
on demand through the image cache when a frame is first drawn or rendered.
Loading a scene is therefore dominated by parsing the XML and by the level
frame lists, which is where the compression helps when the file is large or
on slow storage.

## Compatibility

The preference is GroundZero's; the file format is not. The scene reader of
OpenToonz 1.8 (`TIStream`) already decompresses a file that starts with `TABc`,
so the code path to read a compressed scene exists in stock OpenToonz too. That
has not been tested with stock OpenToonz builds, and tools that read the XML
directly cannot read a compressed scene, so save plain scenes to exchange them.
Plain scenes are the usual XML. The preference is stored in the user profile
only.

## Test

`toonzlib/tests/compressed_stream_test.cpp` (CMake option
`BUILD_STREAM_TESTS`, on with `BUILD_TESTS`; the header comment has a build
line): round-trips a scene-shaped document through `TOStream` (compressed and
plain) and `TIStream`, and checks that damaged files are rejected.
