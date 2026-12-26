# GroundZero MCP

This local stdio server exposes the typed automation operations implemented by GroundZero to an
MCP client. A detached session owns a separate native process and its own documents, and works
in a project folder with no editor open. A live session attaches to an editor that you started
with live automation turned on, and edits the scene you have open.

Works with MCP clients such as Claude Code and Codex. Tested with the reference MCP client.

To install, connect and fix a problem, read [Install](#install),
[Connect from the editor](#connect-from-the-editor),
[Connect without the editor](#connect-without-the-editor) and
[Troubleshooting](#troubleshooting). [Uninstall, disable and roll back](#uninstall-disable-and-roll-back),
[Compatibility refusals](#compatibility-refusals), [Known limits](#known-limits) and
[Third-party programs and licences](#third-party-programs-and-licences) follow.

## Install

A release is one archive per system: a disk image on macOS, a zip on Windows. It holds the
editor, the MCP adapter, the Node.js that runs the adapter, and the licence notices (`NOTICES`)
with a bill of materials (`sbom.json`). Nothing else is installed, and nothing is registered with
Claude Code or Codex: you add the server to a client yourself.

| System | Archive | Application inside |
| --- | --- | --- |
| macOS, Apple silicon | `GroundZero-<version>-macOS-arm64.dmg` | `GroundZero.app`, beside a link to `Applications` |
| Windows, 64-bit | `GroundZero-<version>-Windows-x64.zip` | `GroundZero\OpenToonz.exe` |

Each archive has a file with the same name and `.sha256` added beside it. There is no archive
for Intel Macs or Linux, and the archives are neither signed nor notarized.

1. **Check the download.** Do not run an archive whose checksum differs from its `.sha256`
   file, which names the archive in the form `shasum` reads:

   ```sh
   shasum -a 256 -c GroundZero-<version>-macOS-arm64.dmg.sha256
   ```

   ```powershell
   (Get-FileHash GroundZero-<version>-Windows-x64.zip -Algorithm SHA256).Hash.ToLower()
   ```

   On Windows, compare the printed value with the first word of the `.sha256` file.
2. **macOS.** Open the disk image and drag `GroundZero.app` onto the `Applications` folder
   beside it, then eject the disk image (drag it to the Trash or press its eject button in the
   Finder). Another folder works too, including one you cannot write to: the application never
   writes into its own folder. Do not start the application from the disk image itself. The
   disk image is not notarized, so macOS blocks the first start of a downloaded copy. Once,
   right-click `GroundZero.app` in `/Applications`, choose Open and confirm, or remove the
   quarantine mark:

   ```sh
   xattr -dr com.apple.quarantine /Applications/GroundZero.app
   ```

3. **Windows.** Unzip the archive into a folder of your choice, for example
   `%LOCALAPPDATA%\Programs\GroundZero`, and start `OpenToonz.exe` from the unzipped
   `GroundZero` folder. Windows may warn before it starts an unsigned download.
4. **Check the install.** Run `doctor` with the Node.js inside the archive; no other Node.js
   is needed:

   ```sh
   /Applications/GroundZero.app/Contents/Resources/mcp/node/bin/node \
     /Applications/GroundZero.app/Contents/Resources/mcp/dist/cli.js doctor
   ```

   On Windows the same files are `<install folder>\mcp\node\node.exe` and
   `<install folder>\mcp\dist\cli.js`. Its test render needs a logged-in desktop session.

**Where your files go.** On its first start the editor makes your own copy of its settings,
library and projects (the stuff folder) from a read-only template inside the application:
`~/Library/Application Support/GroundZero/stuff` on macOS and
`%LOCALAPPDATA%\GroundZero\stuff` on Windows. Profiles, layouts, library items and projects
you make live there. A later release brings up to date only the files you have not changed
and never replaces your work. The adapter keeps its default workspace and its logs in the same
`GroundZero` folder (`mcp-workspace` and `mcp-logs`).

**One release only.** The adapter, the application and the native worker must come from the
same release. The archive records the application's version and build digest in
`mcp/release.json`, and the adapter refuses a worker or editor that reports another with
`INCOMPATIBLE_WORKER`. Never copy parts of one release into another; replace the whole folder.

**Not in the archive.** The Neural Style host. Both archives carry the FFmpeg programs for
movies and sound, which the editor and the server use unless you name others (see
[Third-party programs and licences](#third-party-programs-and-licences)).

**Update.** Close the editor and install the new release in place of the old one. On macOS,
drag `GroundZero.app` from the new disk image onto `Applications` and choose Replace, which
swaps the whole application; the new copy carries the quarantine mark again, so open it once
with a right click and Open, or run the `xattr` line above. On Windows, delete the old
`GroundZero` folder and unzip the new archive in its place; never unpack over the old folder,
since files of two releases in one folder are refused. Your stuff folder, workspace and logs
stay as they are: template files you did not change are updated, those you changed are kept,
and a file the new template no longer has is removed only if you never changed it. The lines
you pasted into a client name absolute paths, so add the server again if the application's
path changed.

## Connect from the editor

This path goes from a fresh install to an agent editing in the editor. It uses Claude Code;
Codex works the same way with the lines named below. Any client that can launch a stdio server
can use the adapter: [Connect without the editor](#connect-without-the-editor) says how to
read the line for another one.

1. **Install** GroundZero ([Install](#install)).
2. **Open the panel and press Connect.** In the editor open **Windows > Live Automation**.
   Live automation is off at every start until you press Connect, and nothing listens before
   that.
   - Choose the mode. *Inspect only* lets the agent read; *Edit* lets it change the open scene.
     An agent in *Inspect only* that tries to write is refused with `permission_denied`.
   - Under *Folders the agent may open and save*, press *Add Folder...* for each folder the
     agent may use. With none, the agent can still read and edit the open scene; opening or
     saving a scene needs a folder here.
   - Press **Connect**. The status changes from *Off* to *Listening* and then shows the number
     of attached clients. The mode and the folder list are fixed while it listens; press
     *Disconnect* to change them.
3. **Copy the line for your client and run it.** *Set up a client*, at the bottom of the panel,
   has three copy buttons:

   | Button | What it copies |
   | --- | --- |
   | Copy for Claude Code | `claude mcp add --scope user groundzero-live -- ...` |
   | Copy for Codex | `codex mcp add groundzero-live -- ...` |
   | Copy Codex config | a `[mcp_servers.groundzero-live]` block for `~/.codex/config.toml`, with Codex's start-up and tool time limits |

   Paste the line into a terminal and run it once. It names the Node.js and the adapter inside
   the application, then `--executable` with the editor's own path and `--live-discover`, so it
   works right after an install with no Node.js of yours. If the panel shows a message instead
   of lines, the application has no adapter or Node.js where it expects them; reinstall from the
   archive. The lines hold absolute paths: if you move or reinstall the application, copy them
   again and replace the entry in your client.
4. **Prompt a live edit and see it in the editor.** Start Claude Code. `claude mcp list`
   should show `groundzero-live` as connected, and `/mcp` in a session lists its tools. Ask for
   an edit, for example "Add a column to the open scene and expose a drawing in the first ten
   cells." The panel's *Clients* list names the client and *Agent steps* lists each step with
   whether it is still in the editor's history. The change appears in the scene, and the
   History panel shows an entry named *Live Automation: ...* for it. One agent edit is one
   undo step, so your own Undo reverses it. With several editors, or none listening, only
   `live.status` and `live.attach` are listed until the client attaches to one.

You stay in control: *Revoke* on a client closes it and refuses new ones until you press
*Allow New Clients*, *Disconnect* ends the session, and *Stop Live Automation* in the status
bar does the same from the main window. A live edit that has already started is never cut
short. A live session reaches only the open scene and the folders you added in the panel.

## Connect without the editor

A detached session starts its own native worker and works in a project folder. The two kinds
of session can run side by side: `groundzero` (detached) and `groundzero-live` (the open
editor).

1. Install GroundZero ([Install](#install)). The archive carries the adapter and the Node.js
   that runs it; `/opt/groundzero-mcp/dist/cli.js` below stands for
   `GroundZero.app/Contents/Resources/mcp/dist/cli.js` on macOS and
   `<install folder>\mcp\dist\cli.js` on Windows.
2. Check the setup:

   ```sh
   node /opt/groundzero-mcp/dist/cli.js doctor
   ```

   It finds GroundZero, starts the server and a worker, renders a test frame and prints the
   exact lines that add the server to Claude Code and to Codex. If GroundZero is not installed
   in a standard place, add `--executable` and the path of `GroundZero.app` (macOS) or of the
   GroundZero executable.
3. Paste the line it printed, which looks like one of these:

   ```sh
   claude mcp add --scope user groundzero -- node /opt/groundzero-mcp/dist/cli.js
   codex mcp add groundzero -- node /opt/groundzero-mcp/dist/cli.js
   ```

   `doctor` also prints a `[mcp_servers.groundzero]` block for `~/.codex/config.toml`, with a
   start-up limit of 30 seconds and a tool limit of 120 seconds. Any other MCP client that can
   start a stdio server takes the same command and arguments; only its configuration file
   differs. Name `node` by its absolute path if the client does not start with your shell's
   `PATH`, and give each flag and its value as separate arguments.

Then start the client and prompt, for example "Create a 1920x1080 scene with a blue color card
and render frame 1." `claude mcp list` prints `groundzero: ... Connected` when the handshake
worked, `codex mcp list` shows the configuration Codex read, and `/mcp` inside a session lists
the server's tools. To check the connection end to end, ask the client to call
`automation.list_documents`; a new session answers `{"documents":[]}`.

### Options and defaults

Every default is the narrowest one with which a first prompt works. `doctor` takes the same
options as the server and repeats the ones you give in the lines it prints.

| Setting | Default | Change it with |
| --- | --- | --- |
| Application | found as below | `--executable PATH` |
| Workspace | the per-user folder below, created on first use with owner-only access | `--folder DIR` (or `--workspace DIR`, the same grant) |
| Other readable folders | none | `--input-root DIR`, repeatable |
| Output roots, shared roots | none | `--output-root NAME=DIR`, `--shared-root ROLE=DIR` |
| Movie output | the application's own `ffmpeg` and `ffprobe` when it carries them (both archives do), else off | `--media-tools DIR` |
| Tools listed | the starter tools | `--toolsets`, or `toolsets.enable` during a session |
| Grants and domains | every grant class, every toolset | `--grants`, `--domains` |

The default workspace is in the per-user application data folder, not in Documents, which
macOS guards with a privacy prompt and which iCloud or OneDrive may sync while the worker
holds files open: `~/Library/Application Support/GroundZero/mcp-workspace` on macOS,
`%LOCALAPPDATA%\GroundZero\mcp-workspace` on Windows and
`$XDG_DATA_HOME/groundzero/mcp-workspace` (or `~/.local/share/groundzero/mcp-workspace`)
elsewhere. A workspace, default or named, is refused when it is a drive root, the home folder
or a folder that contains it. Paths outside the workspace and the input roots are refused with
`path_denied`. To work on your own artwork, give the folder that holds it, for example
`--folder /work/animation` after `cli.js`, in the `doctor` command and in the line it
prints: the session then reads the artwork in that folder and writes its render output and
saved scenes there.

Render output is not a place to keep files. A render writes its frames to
`renders/job_<id>` in the workspace, one folder per render job, and the folder belongs to
the worker that made it. It stays until you release it with `job.discard` or until that worker
ends: the next worker that starts in the same workspace removes every `renders/job_*` folder
whose worker has ended. A worker also retains at most 32 render jobs, so a long session
releases finished ones with `job.discard` too. To keep a render, enable the `delivery` toolset
and publish the finished job with `delivery.publish` into an output root you named when you
started the server (`--output-root NAME=DIR`); it copies the verified files into a new folder
below that root, and nothing sweeps that folder. Scenes saved with `scene.save_copy` are not
swept.

The adapter finds GroundZero in this order, and the first one named or present is used; one
that is named but does not work is an error, never skipped:

1. `--executable PATH`;
2. the `GROUNDZERO_EXECUTABLE` environment variable;
3. the application that carries this adapter;
4. the install locations: `/Applications/GroundZero.app` and `~/Applications/GroundZero.app`
   on macOS, `%ProgramFiles%\GroundZero` and `%LOCALAPPDATA%\Programs\GroundZero` on Windows,
   `/opt/groundzero/bin` on Linux.

`--executable` and `GROUNDZERO_EXECUTABLE` take `GroundZero.app` itself on macOS. This lookup
is for detached sessions only: a live attachment (`--live-session`, `--live-discover`) starts
the trusted connector, finds the editor in a per-user private folder (the adapter never reads
the session file) and still needs `--executable`.

With no `--toolsets`, a session lists a small starter set, in the order of a first job:
`automation.capabilities`, `runtime.inspect` (a read that says what the worker can run, so a
first session needs no other toolset to see it), `automation.list_documents`, `tool.describe`
and `operation.status`; then `scene.create`, `scene.open`, `scene.summary`, `scene.settings`,
`scene.save_copy` and `scene.discard`; `level.create`, `level.import`, `column.create`,
`column.expose` and `column.cells`; `camera.inspect` and `camera.update`;
`animation.channels`, `animation.keys` and `animation.set_keys`; `render.preview`,
`render.submit`, `job.status`, `job.result` and `artifact.read`; plus the `toolsets.*` tools.
The rest is one step away, under the same grants:
`toolsets.list` lists every toolset, `toolsets.enable` with `core` (or `audio`, `rigging` and
so on) lists its tools in the running session, and `tool.describe` returns any tool's full
declaration. Claude Code reloads its tool list when the server reports the change. Codex's
documentation does not say that it does, so in Codex start the server with the toolsets you
want instead, for example `--toolsets core` or `--toolsets all` after `cli.js`.

## Troubleshooting

Start with `doctor`. If it cannot explain the problem, write a diagnostic bundle and read it
before you share it. Nothing here asks you to send a scene, a project or a workspace: the
bundle holds none of them.

### Run doctor

```sh
node /path/to/mcp/dist/cli.js doctor
```

With an installed release use the Node.js and adapter inside the application (paths in
[Install](#install)). Give `doctor` the options your client passes to the server (`--folder`,
`--executable`, `--media-tools` and so on): it checks that launch. It prints one line per
check, `ok`, `note` or `FAIL`, and exits 0 when no check failed.

| Check | A failure usually means | What to do |
| --- | --- | --- |
| Node.js | Node.js is older than 22.12 | Use the Node.js in the application's `mcp/node` folder, or install Node.js 22 |
| Setup | An option is wrong, no application was found or the one named does not run, the workspace folder is refused, or you gave a live option | The line names the cause. Pass `--executable` with `GroundZero.app` or the editor's executable; pass `--folder` with an existing absolute folder that is not your home folder; leave out `--live-session`, since `doctor` checks detached sessions |
| Release | The adapter's `release.json` is damaged, or the application is not the release the adapter shipped with | Reinstall from one archive; do not mix files of two releases |
| Server | The server did not start or list its tools | The message and the server's own standard error follow the line |
| Worker | The native worker started but did not answer | Reinstall; if it repeats, write a bundle |
| Render | The server works but the test render failed | The message says why; rendering needs a logged-in desktop session |

`note` lines are information: where the logs are, that MP4 output is off when the application
carries no `ffmpeg` and you gave no `--media-tools`, and what files the session may read and
write.

### Write a diagnostic bundle

```sh
node /path/to/mcp/dist/cli.js doctor --bundle ./gz-bundle [--editor-logs FOLDER] [options]
```

`--bundle` takes a folder that does not exist yet, inside one that does. It is created with
owner-only access, nothing is written over an existing folder, and a bundle that cannot be
finished is removed again. It holds:

```
doctor.txt        what doctor printed
versions.json     the release record, the Node.js and operating-system versions, the worker's build
runtime.json      what the worker reports it can run
settings.json     the launch settings without paths or secrets, and the names (never the
                  values) of any GROUNDZERO_ environment variables
server-stderr.txt what the server wrote to standard error during the run
logs/adapter/     the adapter's logs, the failure record first, cut to their newest 1 MiB each
                  and 8 MiB in all
logs/editor/      the editor's diagnostic logs, only when you pass --editor-logs
manifest.json     every file with its size and SHA-256, what was left out, and the redaction rules
```

It never holds scene, project, drawing, image or media files, anything in the workspace (the
journal included), environment values, crash dumps, the arguments or results of a tool call,
or the live session file. Every line passes a redactor that removes home folders, the folders
you named, your login name (shown as `[user]`), values after names such as token, secret or
password, Authorization values, URL credentials, API-key shapes, e-mail addresses and long
hexadecimal or mixed-case strings, except hexadecimal values labelled digest, sha256 or
checksum, which are content digests and stay; it errs toward hiding too much. `doctor --bundle`
waits at most 20 seconds for a server that does not answer, and the bundle says the server did
not. Nothing is sent anywhere: read the bundle, zip the folder
yourself and attach it to your report.

The editor writes diagnostic logs only if you turn them on (Preferences, Diagnostics, *Save
local diagnostic logs*, off by default), so turn it on before you reproduce the problem.
*Open Log Folder* opens the folder to pass as `--editor-logs`, and *Delete Saved Logs* removes
them. The editor keeps one 5 MiB file and three backups.

### Logs

| What | Where | Kept |
| --- | --- | --- |
| Adapter, one file per session | `mcp-logs` in the per-user GroundZero folder, or `.groundzero-logs` in the folder you name with `--folder` or `--workspace`; `session-<date>-<time>-<process id>.log` | 512 KiB and one `.1` backup per session; the last 8 sessions |
| Adapter failure record | `failures.log` beside the session logs | 64 KiB and one `.1` backup, shared by all sessions of that log folder |
| Editor diagnostics | the folder *Open Log Folder* opens | 5 MiB and three backups; off until you turn it on |

The per-user GroundZero folder is `~/Library/Application Support/GroundZero` on macOS,
`%LOCALAPPDATA%\GroundZero` on Windows and `$XDG_DATA_HOME/groundzero` (or
`~/.local/share/groundzero`) elsewhere. A session that names its own folder creates nothing
there: its logs stay in `.groundzero-logs` inside that folder, a name the worker reserves, and
`doctor` with the same `--folder` prints that folder and bundles its logs. The adapter logs are
JSON lines. They record what a session did, never what a call carried: no arguments, scene names
or file contents. Each tool call leaves one `call` record with the request id, the tool, the
duration in milliseconds, the state (`ok`, `error` or `cancelled`) and the error code. A log that
cannot be written turns itself off and says why (`doctor` prints where the log is); it never stops a session. Your
client keeps its own server log too; see its documentation for where.

### Start-up messages

A start that fails prints one of these lines on the server's standard error, which the client
shows in its server log or error message. Run the same command in a terminal, or run `doctor`
with the same options, to see it directly.

| Message | Meaning |
| --- | --- |
| `"--folder /work/animation" is one argument, but --folder and its value must be separate array elements` | A flag and its value share one list item. Give them as two items: `"--folder", "/work/animation"`. |
| `GroundZero application not found. Looked in:` | No option or variable names the application and it is not installed in a standard place. The message lists each place it looked; pass `--executable` or set `GROUNDZERO_EXECUTABLE`. |
| `GROUNDZERO_EXECUTABLE names no usable application` | The variable names a missing file, a file that is not executable or a bundle without a readable `Info.plist`. Correct it or unset it. |
| `Invalid --folder directory: Directory must be absolute` | A directory is relative, missing, or a symlink such as `/tmp` on macOS; the message names the canonical path to use. |
| `is a drive root, your home folder or a folder that contains it` | `--folder` or `--workspace` names the home folder or a parent of it. Name the project folder itself. |
| `Cannot use the default workspace` | The default workspace could not be created, or something other than a plain directory is in its place. The message names the path; fix it or pass `--folder`. |
| `WORKER_UNAVAILABLE: Native worker exited` | The application starts but is not the GroundZero binary. The adapter reports this when the worker is first needed, such as when the client lists tools, not at startup. |
| `INCOMPATIBLE_WORKER` | The application and the adapter are not from the same release. The message names both builds and both paths. Reinstall GroundZero from its archive, or point `--executable` at the application this adapter came with. |

### Common refusals

Tool errors carry a stable `code` that identifies the cause whatever language the client shows.

| Code or message | Where | What it means and what to do |
| --- | --- | --- |
| `path_denied` | file tools | The path is outside the workspace and the input roots, or is reserved (`.groundzero`). Name the folder with `--folder` or `--input-root`. |
| `TOOLSET_DISABLED` | a tool outside the listed toolsets | Enable the toolset (`toolsets.enable`), or start the server with `--toolsets`. A live session cannot enable one later. |
| `render_unavailable` with `media_tools_not_configured` | MP4 renders, movie import | The application carries no `ffmpeg` (a build tree) and you named none. Start the server with `--media-tools` naming the folder that holds `ffmpeg` and `ffprobe`. |
| `journal_unavailable` | any write | The workspace journal cannot be written: a network volume (`unsupported_volume`), or a journal format this build does not read (`newer_format`, `unknown_format`). Reads still work. Use a workspace on a local volume, or the build that wrote it. |
| `operation_interrupted` | retry of a write | The worker died before it recorded the outcome and the write is never run again; the `verdict` says whether the change was published. Inspect, then act. |
| `invalid_scene` with cause `newer_version` or `unknown_version` | opening a scene | The scene was saved by a newer format than this build reads, or carries no readable version. See [Compatibility refusals](#compatibility-refusals). |
| `LIVE_UNAVAILABLE`, cause `no_instance` | live session | No editor is listening: open Windows > Live Automation and press Connect. With several editors, choose one with `live.attach`. |
| `LIVE_UNAVAILABLE`, cause `admission_closed` | live session | You revoked a client and have not pressed *Allow New Clients*. |
| `LIVE_INCOMPATIBLE` | live attach | The editor and the connector differ in protocol or build. Start both from one release. |
| `permission_denied` | live write | The panel is in *Inspect only*, or the scene file or folder is not one you added in the panel. |
| `gui_busy`, `deadline_exceeded` | live call | The editor's main thread is busy. A queued call is refused with `gui_busy` when its client disconnects or its grant is revoked or stopped, and with `deadline_exceeded` after 2 seconds; it never runs later. Read `live.receipt` for the outcome before you retry. |
| `partially_applied` | live write | The edit failed after the editor began changing the scene and could not be undone. Live writes stop until the session is restarted; inspect the document first. An edit that was undone reports the failure itself, with `restored` true in its details. |

### When you report a problem

Say what you did and what you expected, give the output of `doctor` and attach the bundle. Do
not attach scenes, projects or renders unless a maintainer asks and you have checked them
yourself. Keep the failing client's exact message.

## Uninstall, disable and roll back

The archive installs nothing outside its own folder and registers nothing with any client, so
there is no uninstaller and nothing to undo in a client you did not set up yourself. What is
left after you delete the application is your own data, listed below.

**Disable without uninstalling.** Pick the smallest step that does what you need.

| To | Do this |
| --- | --- |
| Stop an agent now, in the editor | Press *Disconnect* in Windows > Live Automation, or *Stop Live Automation* in the status bar. *Revoke* on one client closes only that client and refuses new ones until you press *Allow New Clients*. |
| Keep the editor and stop all MCP use | Remove the server from each client: delete its entry from `.mcp.json` or `~/.codex/config.toml`, or use the client's own command (for example `claude mcp remove groundzero-live`, `codex mcp remove groundzero`). |
| Never start live automation | Do not press Connect. Live automation is off at every start of the editor. |
| Limit what a server may do | Start it with `--grants`, `--domains` or `--toolsets`; with none of the folder options a session reaches only its own workspace. |
| Take the bridge out of the application | Delete the `mcp` folder inside the application (`GroundZero.app/Contents/Resources/mcp` on macOS, `<install folder>\mcp` on Windows). The editor still starts, with no live session and no listening socket, and the Live Automation panel says the copy has no adapter. |

**Uninstall.** Quit the editor and remove the server from your clients (above). Delete the
application: move `GroundZero.app` from `/Applications` (or the folder you dragged it to) to
the Trash on macOS, delete the unzipped `GroundZero` folder on Windows. The downloaded disk
image is not needed after the install and can be deleted too. The application folder never
holds your work. Deleting the application does not touch your per-user data:

| System | Location | What it holds |
| --- | --- | --- |
| macOS | `~/Library/Application Support/GroundZero/stuff` | your copy of the editor's settings, library and projects; scenes saved in its projects are here |
| macOS | `~/Library/Application Support/GroundZero/mcp-workspace` | the default MCP workspace: render output (removed once the worker that made it has ended), saved scenes and packages, and the journal (`.groundzero`) of sessions that did not name `--folder` |
| macOS | `~/Library/Application Support/GroundZero/mcp-logs` | the adapter's logs |
| macOS | `~/Library/Application Support/OpenToonz`, `~/Library/Caches/OpenToonz` | the editor's local data (its diagnostic logs if you turned them on) and caches |
| macOS | the editor's `.plist` file in `~/Library/Preferences`, its folder in `~/Library/Saved Application State` | the editor's settings and saved window state |
| Windows | `%LOCALAPPDATA%\GroundZero` | `stuff`, `mcp-workspace` and `mcp-logs`, as above |
| Windows | `%LOCALAPPDATA%\OpenToonz`, `%APPDATA%\OpenToonz` | the editor's local data and caches |
| Windows | the registry key `HKEY_CURRENT_USER\Software\OpenToonz` | a few editor settings Qt keeps, such as the Live Automation folder list |

Copy out any scene, project or render you want to keep before you delete a folder. A folder you
gave with `--folder`, scenes saved elsewhere and anything in your own projects outside `stuff`
are never touched by the application or by this list. Reinstalling later makes a fresh copy of
the stuff folder from the template.

**Roll back to the previous release.** Keep the previous disk image or zip. Quit the editor
and every client session that uses the server, delete the whole current application and install
the previous release in its place (drag `GroundZero.app` from the previous disk image on macOS,
unzip the previous archive on Windows). Never copy single files between releases: a mixed
folder is refused with `INCOMPATIBLE_WORKER`. Run `doctor` from the previous release and, if the
application moved, add the server to your client again from the lines it prints or from the
panel. A rollback leaves your own files in the stuff folder as they are, returns template files
you did not change to the previous release's version, and keeps the files in the default
workspace. It does not decide three things for you:

- **Scenes and packages.** Install, update and rollback never touch a scene. Whether the
  previous release opens a scene the newer one saved is that release's own rule; this build
  stamps the scenes it saves as scene version 71.1 and projects as project version 70.1. Keep a
  copy of the scenes you edited with the newer release.
- **The workspace journal.** A build that does not read the journal's format refuses writes in
  that workspace (`journal_unavailable`, reason `newer_format`) and still answers reads. Give
  the rolled-back build a workspace of its own (`--folder`) or return to the release that wrote
  it.
- **Client entries.** The lines you pasted name absolute paths; if the folder changed, replace
  them.

To move forward again, install the newer release the same way.

## Compatibility refusals

A file or record whose version this build does not read is refused with a stable code, a
reason and the versions found and supported, before anything is changed. It is never read as
an older format, and an error never asks you to edit the file. A build always writes the
current version: a scene it saves carries scene version 71.1 and a project carries project
version 70.1. Older files are read by the loaders the editor uses.

| Content | This build reads | Refused | Error |
| --- | --- | --- | --- |
| Scene file | scene versions up to 71.1 (older stamps and the older root tag are read) | a newer version, or a stamp that is not a version | `invalid_scene`, `details.cause` `newer_version` or `unknown_version`, with the scene and supported versions |
| Project file | project versions up to 70.1 | a newer version | `invalid_project`, `details.cause` `newer_version` |
| Package manifest | manifest version 1 | any other version | `invalid_package`, `details.reason` `manifest_version` |
| Workspace journal | the format this build writes | an unknown or newer format | `journal_unavailable`, `details.reason` `unknown_format` or `newer_format`; writes are refused and reads still answer |
| Vector level (PLI) | versions 5.5 to 150.1 | an older or a newer version | the worker refuses the level and its row names the version |
| Intake snapshot manifest, recovery copy | manifest version 1 | any other version | `unsupported_format`, `details.reason` `manifest_version`; a recovery copy is listed as unreadable |
| Release record (`mcp/release.json`) | schema 1, exactly the fields it names | a damaged or different record | `INCOMPATIBLE_WORKER` |
| Application, adapter and worker | the same version, build digest and native protocol | any difference | `INCOMPATIBLE_WORKER` |
| Live editor and connector | the same live protocol and build digest | a difference in either | `LIVE_INCOMPATIBLE`, `details.cause` `protocol_mismatch` or `build_mismatch` |

A source checkout has no `release.json`; there the adapter checks the native protocol only.

Opening an older scene read-only does what the editor and the batch renderer do: a PNG level
whose Premultiply option is on in a scene older than 71.1 has it turned off, because PNG files
are premultiplied on loading since 71.1, so an old scene renders as it does in the editor.

When you hit a refusal: open a newer scene, project, package or journal with the release that
wrote it, or save a copy there in a format this build reads, and do not edit the version by
hand. For `INCOMPATIBLE_WORKER` or `LIVE_INCOMPATIBLE`, install one release and start
everything from it. Refusal codes are fixed ASCII; the messages and the translated editor text
may change between releases, so key scripts on the code and the `details` fields.

## Known limits

What this release does not do, or does only in part.

| Area | Limit |
| --- | --- |
| Platforms | Archives for macOS on Apple silicon and Windows x64 only. Test results of the detached tools are recorded for macOS only. Renders are exact within one platform and build; nothing is claimed across platforms. |
| Signing | The archives are neither signed nor notarized: macOS needs the quarantine step ([Install](#install)) and Windows may warn. |
| Movies and Neural Style | MP4 output, video import and compressed audio use the FFmpeg inside the archive; a build tree carries none, so there they need an FFmpeg you install and name ([Third-party programs and licences](#third-party-programs-and-licences)). The archive does not carry the Neural Style host. |
| Network volumes | The workspace journal refuses a network file system (`unsupported_volume`): writes are refused there and reads still answer. |
| Workspace | A detached session's worker is a separate process, which is not an operating system sandbox for native image readers. The workspace must not be modified concurrently by another process. |
| Content the editable profile does not admit | Importing a scene as an editable package cannot hold every effect, column or level. What it cannot hold is kept byte for byte only in the package's source copy (`provenance/source-scene.tnz`), not in the editable scene. The import names every such node in `left_in_source_copy`, with two ways back: open the source copy in the editor, or import the original scene again once the node can be admitted. Unknown top-level scene tags are kept in the editable scene. |
| Create Colour Art | It keeps the painted regions. If you then delete the Line Art stroke that a copy lies on, the copy's region comes back unpainted. |
| Removed palette styles | A deleted style keeps its slot. In a saved vector level it reads back with the name `color` and the editor paints the slot red. New strokes, fills and brush strokes that name such a style are refused (`unsupported_style`, reason `not_paged`); strokes that already carry it still load. |
| Live edits | A live edit that has begun runs to completion on the editor's main thread; a disconnect, a revoke or *Stop Live Automation* does not interrupt it, and only queued work is refused. An edit that fails after it began changing the scene is undone with its own inverse when it has one; one that cannot be undone is not rolled back (`partially_applied`) and live writes stop until the session restarts. |
| Live scope | A live session edits the open scene and reaches only the folders you added in the panel. Render and file work happen in a detached session. |
| Accessibility and language | The Live Automation panel is made of standard Qt controls. Keyboard-only use, focus order, screen-reader labels, high contrast and language switching of the panel have not been tested. The adapter's and the worker's messages are English only; error codes, tool names and the fields of `details` do not change with the language. |

## Third-party programs and licences

Each archive carries the `ffmpeg` and `ffprobe` programs: in
`GroundZero.app/Contents/Resources/ffmpeg` on macOS, and in the `ffmpeg` folder beside
`OpenToonz.exe` on Windows (`ffmpeg.exe`, `ffprobe.exe` and the licence text of that build,
`LICENSE`). The editor uses them for MP4 export, video import and sound unless you set another
FFmpeg in Preferences (FFmpeg Path, which defaults to that folder), and the server uses them for
MP4 output unless you give `--media-tools DIR`, which runs only the `ffmpeg` and `ffprobe` of
that folder.

The macOS package is distributed under the terms of the GNU General Public License, version 3,
because FFmpeg, x264 and x265 are GPL libraries that the application loads. `NOTICES` in the
package has the licence texts and, for every component, its exact version and a link to its
source archive; the source of GroundZero itself stays under the BSD-3-Clause licence in this
repository, and the commit tagged for the release is the corresponding source of the package.

The Windows archive's FFmpeg is a static build (gyan.dev "essentials") of one pinned release,
which the release workflow checks against its SHA-256 before it packages the programs. The build
is licensed as the GPL version 3 or later. The application starts `ffmpeg.exe` and
`ffprobe.exe` as separate programs and does not link FFmpeg. `NOTICES` and `sbom.json` list the
programs with that licence, the release and a link to its source archive.

The full list of bundled third-party libraries and their licences is in the `NOTICES` file in
the package, with a CycloneDX 1.5 bill of materials in `sbom.json`
(`GroundZero.app/Contents/Resources` on macOS, the application folder on Windows).

The LZO helpers, `lzocompress` and `lzodecompress`, are in the archive next to the editor's
executable. They are separate programs under the GPL version 2 or later, built from
`thirdparty/lzo/driver` and the LZO 2.03 library in `thirdparty/lzo/2.03` of this repository
(the licence is in `thirdparty/lzo/2.03/COPYING`); the library's upstream is
<https://www.oberhumer.com/opensource/lzo/>. The editor starts them as processes to compress
and decompress raster data and talks to them through their standard input and output.

Qt Virtual Keyboard, which Qt offers only under the GPL version 3 or a commercial licence, is
not shipped.
