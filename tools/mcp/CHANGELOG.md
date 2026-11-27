# Changelog

The release notes of the GroundZero MCP server and the editor builds that carry it. The
version of a release is the one in its archive name and in `mcp/release.json`. Limits that
remain are in [docs/known-limits.md](docs/known-limits.md); how to go back to an earlier
release is in [docs/uninstall-and-rollback.md](docs/uninstall-and-rollback.md).

## Unreleased: release archives

### Added

- **Release archives** for macOS (Apple silicon) and Windows (x64): one folder that holds the
  editor, the MCP adapter, a Node.js 22.23.5 for it, `NOTICES` and a CycloneDX 1.5 `sbom.json`.
  The archives are unsigned and not notarized; each has a `.sha256` file. A manual workflow
  builds them without the test targets and runs the install cases on each. See
  [docs/install.md](docs/install.md).
- **Version handshake.** `mcp/release.json` records the application's version and build
  digest; the adapter refuses a worker or editor that reports another release with
  `INCOMPATIBLE_WORKER`.
- **A per-user stuff folder.** The installed application does not write into its own folder:
  settings, library and projects are a copy of a read-only template in `GroundZero/stuff` in
  your per-user data folder, brought up to date when the template changes without replacing
  files you changed.
- **Set up a client from the editor.** Windows > Live Automation shows copy buttons for Claude
  Code and Codex; the lines they copy work right after an install, with the Node.js and adapter
  inside the application. See [docs/connect.md](docs/connect.md).
- **Diagnostics.** `doctor --bundle FOLDER [--editor-logs FOLDER]` writes a redacted
  diagnostic bundle, only when asked. The adapter keeps a bounded, redacted log in
  `mcp-logs`, and what the worker and the live connector write to standard error is bounded
  and redacted before it is passed on. The editor's diagnostic log redacts secrets in every
  record it saves. See [docs/troubleshooting.md](docs/troubleshooting.md).
- **Refusals for versions this build does not read.** A scene or project from a newer format,
  a scene with no readable version, a package manifest of another version, a journal format
  this build does not read and a PLI level outside 5.5 to 150.1 fail with a code that names
  the versions. See [docs/compatibility.md](docs/compatibility.md).
- `scene.open_read_only` reports `source.legacy_png_premultiply_reset`, the PNG levels whose
  Premultiply option it turned off because the scene is older than 71.1, as the editor does.
- `vector.stroke.edit` accepts `smooth: true`. A smooth join moves both end points, so the
  result and the dry run list each one in `moved_end_points` and give the farthest move in
  `endpoint_moved_by`.
- `live.document.open` cancelled as `other_project` names the project, in `project`.
- Render farm peers authenticate with a shared secret (see below).

### Changed: differences from earlier builds

Files already saved are not rewritten by any of these; each entry says what an existing file
shows now.

**Images and files**

- **16-bit PNG and PSD alpha round.** The PSD writers and the 16-bit PNG reader used a
  division that truncated. They round to the nearest value now. A 16-bit PNG with
  semi-transparent pixels reopens up to one step brighter per channel than before, and a PSD
  written now differs from one written earlier from the same drawing by at most one step per
  channel in semi-transparent pixels.
- **PSD levels and references with semi-transparent pixels load premultiplied.** Edges were
  too bright because the editor treats the raster as premultiplied and the reader returned
  straight colour. They now match the same picture saved as PNG. Files are not changed;
  a scene that references such a PSD looks different, correctly (darker at semi-transparent
  edges). Opaque, greyscale and bitmap PSDs are the same.
- **BMP.** A palette BMP with any coloured entry opens in color as a 32-bit raster (a level
  made from it reports 24 bits per pixel instead of 8); a palette that is all grey opens as
  before. A 4-bit BMP opens as its pixels (it opened as shifted rows). Top-down BMPs and
  4-bit run-length coded BMPs now open; an RLE8 file that relied on a delta or a run longer
  than the row now reads as the format says. A top-down BMP with run-length coding, which the
  format does not allow, is refused with an error.
- **`.tzm` files with an unreadable number fail to load.** The error names the number, its row
  and column and the file. They used to load with 0 in its place, and a save wrote the 0 back.
  A file whose numbers all read, which is every file the writer produces, loads as before.

**Drawing and painting**

- **Raster Fill stores a translucent color premultiplied.** The Fill tool on a raster level
  wrote the straight color into a premultiplied raster, so a translucent fill came out too
  bright and reopened different. Opaque fills are unchanged; drawings filled earlier keep their
  pixels.
- **Lock Alpha on a Toonz raster brush.** The ink id is set along the whole stroke, not only
  by its last dab (`brush.stroke.raster` with `lock_alpha`). A pixel the brush does not cover
  keeps the ink id it had.
- **Lasso and polygon fills on vector drawings.** They also paint regions nested inside the
  lasso (a ring, its hole and an island), no longer paint a region or recolour a stroke that
  the lasso cuts through, and "only unpainted" in
  the rectangle fill decides for each region instead of for the top-level ones. The Fill
  check and the gap check of the viewer, which use the same call, now also show unpainted
  regions inside painted ones. Nothing already painted changes. `vector.fill` follows the
  same rules.
- **Create Colour Art keeps the painted regions** of the strokes it copies. Known limit: if you
  then delete the Line Art stroke a copy lies on, the copy's region comes back unpainted.
- **A removed palette style cannot be used again.** `vector.edit`, `vector.fill`, the vector
  geometry writers and brush strokes refuse a style that sits on no palette page
  (`unsupported_style`, reason `not_paged`). Strokes that already carry such an id still load.
- **Baked deformer points keep their precision.** A deformer bake rounds to the vector level's
  grid of 1/16384 unit instead of 1/128, so a baked point stays within 1/32768 unit of the
  deformed value instead of 1/256. Drawings baked earlier are not touched.

**MCP tools**

- **A live edit that fails partway is restored.** Live column and camera create and
  duplicate, pegbar create and column move undo themselves with the edit's own inverse when a later
  step fails: the error carries `details.restored` true, no history entry is added and live
  writes stay on. Before, the session answered `partially_applied` and turned live writes
  off. An edit that cannot be undone still answers `partially_applied`.
- **`fx.macro.create` and `subxsheet.collapse` refuse to take away an effect a stage
  expression names** (`has_dependents`, reason `expression_references`), as `fx.delete` does.
  They used to leave an expression that no longer resolved, which the next expression write,
  save or reopen refused. The collapse plan reports a blocking item and is not admissible.

**Render farm**

- **The farm needs a shared secret.** The controller and the servers start only with a secret in
  `config/secret.txt` of the farm root, and the editor that submits to them needs the same one.
  The secret is the first line that is not empty or a `#` comment: 32 to 256 visible characters,
  for example the output of `openssl rand -hex 32`. Create the file on every machine
  (controller, servers and the editor), readable only by the account that runs the services, and
  restart the controller and the servers. Peers of the previous protocol version are refused. A
  server serves at most 64 connections at once, and the controller checks the name, address and
  port a server announces with `attachServer` and `detachServer`.

### Third-party programs

The archives carry `NOTICES` and `sbom.json`. FFmpeg and the LZO helpers are separate
programs that GroundZero starts as processes; see the README's
[Third-party programs](README.md#third-party-programs). Qt Virtual Keyboard is not shipped.
