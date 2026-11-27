# Install GroundZero from a release archive

A release is one archive per system, unpacked into a folder you choose. It holds the
editor, the MCP adapter, the Node.js that runs the adapter, and the licence notices. Nothing
else is installed, and nothing is registered with Claude Code or Codex: you add the server to
a client yourself (see [Connect a client](connect.md)).

| System | Archive | Application inside |
| --- | --- | --- |
| macOS, Apple silicon | `GroundZero-<version>-macOS-arm64.zip` | `GroundZero.app` |
| Windows, 64-bit | `GroundZero-<version>-Windows-x64.zip` | `GroundZero\OpenToonz.exe` |

Each archive has a file with the same name and `.sha256` added beside it. There is no archive
for Intel Macs or for Linux. The archives are neither signed nor notarized.

## Check the download

The `.sha256` file holds the checksum and the archive's name, in the form `shasum` reads.

```sh
shasum -a 256 -c GroundZero-<version>-macOS-arm64.zip.sha256
```

```powershell
(Get-FileHash GroundZero-<version>-Windows-x64.zip -Algorithm SHA256).Hash.ToLower()
```

On Windows, compare the printed value with the first word of the `.sha256` file. Do not run an
archive whose checksum differs.

## macOS

1. Unzip the archive (double-click it in Finder).
2. Move `GroundZero.app` where you keep applications, for example `/Applications`. Any folder
   works, including one with spaces or non-ASCII letters in its name, or one you cannot write
   to: the application never writes into its own folder.
3. The archive is not notarized, so macOS blocks the first start of a downloaded copy. Do one
   of these once:
   - Right-click `GroundZero.app`, choose Open, and confirm.
   - Or remove the quarantine mark in a terminal:

     ```sh
     xattr -dr com.apple.quarantine /Applications/GroundZero.app
     ```

## Windows

1. Unzip the archive into a folder of your choice, for example
   `%LOCALAPPDATA%\Programs\GroundZero` or `%ProgramFiles%\GroundZero`. The application never
   writes into its own folder, so a folder you cannot write to is fine.
2. Start `OpenToonz.exe` from the unzipped `GroundZero` folder.

The archive is unsigned, so Windows may warn before it starts a downloaded program.

## First start and where your files go

On its first start the editor makes your own copy of its settings, library and projects
folders (called the stuff folder) from a read-only template inside the application:

| System | Stuff folder |
| --- | --- |
| macOS | `~/Library/Application Support/GroundZero/stuff` |
| Windows | `%LOCALAPPDATA%\GroundZero\stuff` |

The copy is yours: profiles, layouts, library items and projects you make live there. A later
release brings up to date only the files you have not changed, and never replaces your work.
The MCP adapter keeps its default workspace and its logs in the same per-user `GroundZero`
folder (`mcp-workspace` and `mcp-logs`); see
[Uninstall, disable and roll back](uninstall-and-rollback.md) for the full list.

## What the archive checks for itself

The adapter, the application and the native worker must come from the same release. The
archive records the application's version and build digest in `mcp/release.json`, and the
adapter refuses a worker or editor that reports another one with `INCOMPATIBLE_WORKER`. Never
copy parts of one release into another; replace the whole folder.
[Troubleshooting](troubleshooting.md) lists the message.

## What is not in the archive

- **FFmpeg.** Movie output, video import and compressed audio need an FFmpeg program you
  install yourself. In the editor, set its path in Preferences (FFmpeg Path). For MCP, name the
  folder that holds `ffmpeg` and `ffprobe` with `--media-tools`; without it MP4 output is off.
  See [Third-party programs](../README.md#third-party-programs).
- **The Neural Style host.** The archive does not carry it.

## Check the install

Run `doctor` with the Node.js inside the archive (no other Node.js is needed):

```sh
/Applications/GroundZero.app/Contents/Resources/mcp/node/bin/node \
  /Applications/GroundZero.app/Contents/Resources/mcp/dist/cli.js doctor
```

On Windows, the same files are `<install folder>\mcp\node\node.exe` and
`<install folder>\mcp\dist\cli.js`. Its test render needs a logged-in desktop session. The
release workflow runs the same check on each archive after it is built; the cases it runs are
listed in `ci-scripts/mcp_install_cases.py`.

## Update

Close the editor, remove the old application folder, and unpack the new archive in its place.
Do not unpack over the old folder: files of two releases in one folder are refused by the
version check above. Your stuff folder, workspace and logs stay as they are; template files
you did not change are updated, template files you changed are kept, and a file the new
template no longer has is removed only if you never changed it. Add the server to your client
again if the application's path changed, since the lines you pasted name absolute paths. To go
back to the previous release, see [Uninstall, disable and roll back](uninstall-and-rollback.md).
