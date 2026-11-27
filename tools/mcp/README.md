# Groundzero MCP

This local stdio server exposes the typed automation operations implemented by
Groundzero. Detached sessions own separate native processes and documents. Live
sessions attach to an editor explicitly launched with live automation enabled.

To install, connect and fix a problem, read [Install](#install),
[Connect from the editor](#connect-from-the-editor), [Quick start](#quick-start) (no editor),
[Defaults](#defaults), [Connect a client](#connect-a-client) and
[Troubleshooting](#troubleshooting). [Uninstall, disable and roll back](#uninstall-disable-and-roll-back),
[Compatibility](#compatibility-with-older-and-newer-files), [Known limits](#known-limits),
[Differences from earlier builds](#differences-from-earlier-builds) and
[Third-party programs](#third-party-programs) follow. The rest of this file is the reference
for the tools and options.

## Install

A release is one archive per system, unpacked into a folder you choose. It holds the editor,
this adapter, the Node.js that runs the adapter, and the licence notices (`NOTICES`) with a
bill of materials (`sbom.json`). Nothing else is installed, and nothing is registered with
Claude Code or Codex: you add the server to a client yourself.

| System | Archive | Application inside |
| --- | --- | --- |
| macOS, Apple silicon | `GroundZero-<version>-macOS-arm64.zip` | `GroundZero.app` |
| Windows, 64-bit | `GroundZero-<version>-Windows-x64.zip` | `GroundZero\OpenToonz.exe` |

Each archive has a file with the same name and `.sha256` added beside it. There is no archive
for Intel Macs or Linux, and the archives are neither signed nor notarized.

1. **Check the download.** Do not run an archive whose checksum differs from its `.sha256`
   file, which names the archive in the form `shasum` reads:

   ```sh
   shasum -a 256 -c GroundZero-<version>-macOS-arm64.zip.sha256
   ```

   ```powershell
   (Get-FileHash GroundZero-<version>-Windows-x64.zip -Algorithm SHA256).Hash.ToLower()
   ```

   On Windows, compare the printed value with the first word of the `.sha256` file.
2. **macOS.** Unzip the archive and move `GroundZero.app` where you keep applications, for
   example `/Applications`. Any folder works, including one you cannot write to: the
   application never writes into its own folder. The archive is not notarized, so macOS blocks
   the first start of a downloaded copy. Once, right-click `GroundZero.app`, choose Open and
   confirm, or remove the quarantine mark:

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
   `<install folder>\mcp\dist\cli.js`. Its test render needs a logged-in desktop session. The
   release workflow runs the same check on each archive after it is built.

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

**Not in the archive.** The FFmpeg program for movies and sound (see
[Third-party programs](#third-party-programs)) and the Neural Style host.

**Update.** Close the editor, remove the old application folder and unpack the new archive in
its place; never unpack over the old folder, since files of two releases in one folder are
refused. Your stuff folder, workspace and logs stay as they are: template files you did not
change are updated, those you changed are kept, and a file the new template no longer has is
removed only if you never changed it. The lines you pasted into a client name absolute paths,
so add the server again if the application's path changed.

## Connect from the editor

This path goes from a fresh install to an agent editing in the editor. It uses Claude Code;
Codex works the same way with the lines named below. Any client that can launch a stdio server
can use the adapter: [Connect a client](#connect-a-client) shows the configuration files.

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
short; see [Live editor sessions](#live-editor-sessions).

To work without the editor, use the Quick start below. The two can run side by side:
`groundzero` (detached) and `groundzero-live` (the open editor).

## Quick start

1. Install GroundZero from its release archive ([Install](#install)). The archive
   carries this adapter and the Node.js that runs it, so nothing else is needed; the
   `/opt/groundzero-mcp/dist/cli.js` below stands for the adapter inside the application
   (`GroundZero.app/Contents/Resources/mcp/dist/cli.js` on macOS). To work from a source
   checkout instead, install Node.js 22 (22.12 or later) and this adapter from the same build
   as GroundZero.
2. Check the setup:

   ```sh
   node /opt/groundzero-mcp/dist/cli.js doctor
   ```

   It finds GroundZero, starts the server and a worker, renders a test frame and
   prints the exact line that adds the server to Claude Code and to Codex. If
   GroundZero is not installed in a standard place, add `--executable` and the path
   of `GroundZero.app` (macOS) or of the GroundZero executable to the command.
3. Paste the line it printed, which looks like one of these:

   ```sh
   claude mcp add --scope user groundzero -- node /opt/groundzero-mcp/dist/cli.js
   codex mcp add groundzero -- node /opt/groundzero-mcp/dist/cli.js
   ```

Then start the client and prompt, for example "Create a 1920x1080 scene with a blue
color card and render frame 1." With no other option the session reads and writes
only its own workspace, created on first use, and renders land in its `renders`
folder. To work on your own artwork, give the folder that holds it:
`--folder /Users/ann/Shots/opening` after `cli.js`, in the doctor command and in the
line it prints. The session then reads the artwork in that folder and writes its
renders and saved scenes there.

## Defaults

Every default is the narrowest one with which a first prompt works.

| Setting | Default | Change it with |
| --- | --- | --- |
| Application | found as below | `--executable PATH` |
| Workspace | the per-user folder below, created on first use with owner-only access | `--folder DIR` (or `--workspace DIR`, the same grant) |
| Other readable folders | none | `--input-root DIR`, repeatable |
| Output roots, shared roots | none | `--output-root NAME=DIR`, `--shared-root ROLE=DIR` |
| Movie output | off | `--media-tools DIR` |
| Tools listed | the starter tools below | `--toolsets`, or `toolsets.enable` during a session |
| Grants and domains | every grant class, every toolset | `--grants`, `--domains` |

The default workspace is in the per-user application data folder, not in
Documents, which macOS guards with a privacy prompt and which iCloud or OneDrive
may sync while the worker holds files open:

| Platform | Default workspace |
| --- | --- |
| macOS | `~/Library/Application Support/GroundZero/mcp-workspace` |
| Windows | `%LOCALAPPDATA%\GroundZero\mcp-workspace` |
| Linux | `$XDG_DATA_HOME/groundzero/mcp-workspace`, or `~/.local/share/groundzero/mcp-workspace` |

A workspace, default or named, is refused when it is a drive root, the home folder
or a folder that contains it: a session may write anywhere in its workspace, and no
setting grants the whole home folder. Paths outside the workspace and the input
roots are refused with `path_denied`.

The adapter finds GroundZero in this order, and the first one named or present is
used; one that is named but does not work is an error, never skipped:

1. `--executable PATH`;
2. the `GROUNDZERO_EXECUTABLE` environment variable;
3. the application that carries this adapter, at
   `GroundZero.app/Contents/Resources/mcp/dist/cli.js` on macOS and
   `<install folder>/mcp/dist/cli.js` elsewhere;
4. the install locations: `/Applications/GroundZero.app` and
   `~/Applications/GroundZero.app` on macOS,
   `%ProgramFiles%\GroundZero` and `%LOCALAPPDATA%\Programs\GroundZero` on Windows,
   `/opt/groundzero/bin` on Linux, each holding `GroundZero` or `OpenToonz`.

`--executable` and `GROUNDZERO_EXECUTABLE` take `GroundZero.app` itself on macOS;
the adapter starts the executable its `Info.plist` names.
This lookup is for detached sessions only: a live attachment (`--live-session`, `--live-discover`) starts
the trusted connector and still needs `--executable`.

With no `--toolsets`, a session lists the starter tools: the tools a first session
needs to create or open a scene, import artwork, expose it in cells, set the camera,
key a move, render and save, plus the three `toolsets.*` tools. All but
`animation.set_keys` (in the `animation` toolset) are `core` tools. That keeps the
listing to 28 tools and about 25 KiB; the whole of `core` is over a hundred tools. The starter tools are:

<!-- starter-tools -->
`automation.capabilities`, `automation.list_documents`, `tool.describe`, `operation.status`, `scene.create`,
`scene.open`, `scene.summary`, `scene.settings`, `scene.save_copy`, `scene.discard`,
`level.create`, `level.import`, `column.create`, `column.expose`, `column.cells`,
`camera.inspect`, `camera.update`, `animation.channels`, `animation.keys`,
`animation.set_keys`, `render.preview`, `render.submit`, `job.status`, `job.result`,
`artifact.read`.

The rest is one step away, under the same grants: `toolsets.list` lists every
toolset, `toolsets.enable` with `core` (or `audio`, `rigging` and so on) lists its
tools in the running session, and `tool.describe` returns any tool's full
declaration. Claude Code reloads its tool list when the server reports the change.
Codex's documentation does not say that it does, so in Codex start the server with
the toolsets you want instead, for example `--toolsets core` or `--toolsets all`
after `cli.js`. Naming any toolset in `--toolsets` without `starter` lists `core`
whole, as before.

`doctor` takes the same options as the server and checks, in order: the Node.js
version; that the application is found and executable; the workspace; that the
server starts as a client would start it and lists its tools; the native protocol
version; the application version and build digest; and a one-frame test render,
which it finds in the workspace. It then prints the line for Claude Code
(`claude mcp add --scope user …`, which adds the server for all your projects), the
line for Codex (`codex mcp add …`) and the equivalent `~/.codex/config.toml` block
with Codex's start-up and tool time limits. The lines name the `node` that ran
doctor by its absolute path, since a client may not start with your shell's `PATH`,
and repeat every option you gave doctor; an application found only through
`GROUNDZERO_EXECUTABLE` is written out as `--executable`, since a client does not
pass your shell's variables on. It exits with 0 when every check passed and 1
otherwise; each failed check says what to change.

## Connect a client

The adapter is a local stdio server that the MCP client starts itself, so the same
command works in any client that can launch a stdio server. `doctor` prints the
configuration for your machine; these two examples are the same server configured
by hand for Claude Code and for Codex, with every option spelled out. Replace each
example path with its absolute installed path.

<!-- client-config: claude -->
```json
{
  "mcpServers": {
    "groundzero": {
      "command": "node",
      "args": [
        "/opt/groundzero-mcp/dist/cli.js",
        "--executable",
        "/opt/groundzero/bin/Groundzero",
        "--folder",
        "/work/animation",
        "--input-root",
        "/work/reference",
        "--toolsets",
        "audio,rigging"
      ]
    }
  }
}
```

<!-- client-config: codex -->
```toml
[mcp_servers.groundzero]
command = "node"
args = [
  "/opt/groundzero-mcp/dist/cli.js",
  "--executable", "/opt/groundzero/bin/Groundzero",
  "--folder", "/work/animation",
  "--input-root", "/work/reference",
  "--toolsets", "audio,rigging",
]
startup_timeout_sec = 30
tool_timeout_sec = 120
```

- `command` and the first argument start the adapter with Node.js 22. Give the
  absolute path of `node` if the client does not start with your shell's `PATH`.
- `--executable` is the Groundzero application from the same build as the adapter:
  `GroundZero.app` or the file inside its `Contents/MacOS` directory on macOS, the
  executable elsewhere. Leave it out when the application is installed (see Defaults).
- `--folder` is the existing project folder the session reads and writes; without
  it the session uses its default workspace.
- `--input-root` adds one more existing directory the session may read; repeat it for
  each directory.
- `--toolsets` names the toolsets to advertise. Without it a session lists the
  starter tools (see Defaults); naming toolsets lists `core` whole plus those.
- `startup_timeout_sec` is how long Codex waits for the server to start and list its
  tools, 10 seconds unless set; the first listing starts the native worker, which can
  take several seconds on a busy machine.
- `tool_timeout_sec` is Codex's limit on one tool call, 60 seconds unless set. The
  adapter itself gives a native call up to 120 seconds.

Each flag and its value are separate list items. Neither client needs an
environment variable for the server.

**Claude Code.** Save the first snippet as `.mcp.json` in the project directory
(Claude Code asks once whether to trust a project's servers), or save it anywhere and
start `claude --mcp-config ./groundzero.mcp.json`. The equivalent command adds the
server to your own Claude Code configuration, for all your projects, instead:

<!-- client-command: claude -->
```sh
claude mcp add --scope user groundzero -- node /opt/groundzero-mcp/dist/cli.js --executable /opt/groundzero/bin/Groundzero --folder /work/animation --input-root /work/reference --toolsets audio,rigging
```

`claude mcp list` starts each configured server and prints `groundzero: … ✔ Connected`
when the handshake worked. Inside a session, `/mcp` lists the server and its tools.

**Codex.** Put the second snippet in `~/.codex/config.toml`, or in a trusted
project's `.codex/config.toml`. The equivalent command writes the `command` and `args`
entries to that file; add `startup_timeout_sec` and `tool_timeout_sec` yourself
afterwards:

<!-- client-command: codex -->
```sh
codex mcp add groundzero -- node /opt/groundzero-mcp/dist/cli.js --executable /opt/groundzero/bin/Groundzero --folder /work/animation --input-root /work/reference --toolsets audio,rigging
```

`codex mcp list` and `codex mcp get groundzero` show the configuration Codex read;
they do not start the server. Inside a session, `/mcp verbose` starts it and lists its
tools.

To check the connection end to end, ask the client to call `automation.list_documents`;
a new session answers `{"documents":[]}`. Clients may rewrite the dot in a tool name,
so read the exact names from `/mcp`.

A start that fails prints one of these lines on the server's standard error, which
the client shows in its server log or error message. Run the same command in a
terminal, or run `doctor` with the same options, to see it directly.

| Message | Meaning |
| --- | --- |
| `"--folder /work/animation" is one argument, but --folder and its value must be separate array elements` | A flag and its value share one list item. Give them as two items: `"--folder", "/work/animation"`. |
| `GroundZero application not found. Looked in:` | No option or variable names the application and it is not installed in a standard place. The message lists each place it looked; pass `--executable` or set `GROUNDZERO_EXECUTABLE`. |
| `GROUNDZERO_EXECUTABLE names no usable application` | The variable names a missing file, a file that is not executable or a bundle without a readable `Info.plist`. Correct it or unset it. |
| `Invalid --folder directory: Directory must be absolute` | A directory is relative, missing, or a symlink such as `/tmp` on macOS; the message names the canonical path to use. |
| `is a drive root, your home folder or a folder that contains it` | `--folder` or `--workspace` names the home folder or a parent of it. Name the project folder itself. |
| `Cannot use the default workspace` | The default workspace could not be created, or something other than a plain directory is in its place. The message names the path; fix it or pass `--folder`. |
| `WORKER_UNAVAILABLE: Native worker exited` | The application starts but is not the Groundzero binary. The adapter reports this when the worker is first needed, such as when the client lists tools, not at startup. |
| `INCOMPATIBLE_WORKER` | The application and the adapter are not from the same release. An installed adapter carries `mcp/release.json`, the version and build digest of the application it was packaged with, and refuses a worker or editor that reports another; the message names both builds and both paths. Reinstall GroundZero from its archive, or point `--executable` at the application this adapter came with. A source checkout has no `release.json` and is checked by native protocol only. A `release.json` that is damaged is refused the same way. |

Any other MCP client that can start a stdio server takes the same command and
arguments; only the file format differs.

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
| Setup | An option is wrong, no application was found or the one named does not run, the workspace folder is refused, or you gave a live option | The line names the cause. Pass `--executable` with `GroundZero.app` or the editor's executable ([Defaults](#defaults)); pass `--folder` with an existing absolute folder that is not your home folder; leave out `--live-session`, since `doctor` checks detached sessions |
| Release | The adapter's `release.json` is damaged, or the application is not the release the adapter shipped with | Reinstall from one archive; do not mix files of two releases |
| Server | The server did not start or list its tools | The message and the server's own standard error follow the line |
| Worker | The native worker started but did not answer | Reinstall; if it repeats, write a bundle |
| Render | The server works but the test render failed | The message says why; rendering needs a logged-in desktop session |

`note` lines are information: where the logs are, that MP4 output is off until you give
`--media-tools`, and what files the session may read and write.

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
you named, values after names such as token, secret or password, Authorization values, URL
credentials, API-key shapes, e-mail addresses and long hexadecimal or mixed-case strings; it
errs toward hiding too much. Nothing is sent anywhere: read the bundle, zip the folder
yourself and attach it to your report.

The editor writes diagnostic logs only if you turn them on (Preferences, Diagnostics, *Save
local diagnostic logs*, off by default), so turn it on before you reproduce the problem.
*Open Log Folder* opens the folder to pass as `--editor-logs`, and *Delete Saved Logs* removes
them. The editor keeps one 5 MiB file and three backups.

### Logs

| What | Where | Kept |
| --- | --- | --- |
| Adapter, one file per session | `mcp-logs` in the per-user GroundZero folder, `session-<date>-<time>-<process id>.log` | 512 KiB and one `.1` backup per session; the last 8 sessions |
| Adapter failure record | `mcp-logs/failures.log` in the per-user GroundZero folder | 64 KiB and one `.1` backup, shared by all sessions |
| Editor diagnostics | the folder *Open Log Folder* opens | 5 MiB and three backups; off until you turn it on |

The per-user GroundZero folder is `~/Library/Application Support/GroundZero` on macOS,
`%LOCALAPPDATA%\GroundZero` on Windows and `$XDG_DATA_HOME/groundzero` (or
`~/.local/share/groundzero`) elsewhere. The adapter logs are JSON lines. They record what a
session did, never what a call carried: no arguments, scene names or file contents. Each tool
call leaves one `call` record with the request id, the tool, the duration in milliseconds, the
state (`ok`, `error` or `cancelled`) and the error code, so that a client's request can be
matched with the worker's own records. What the worker and the live connector write to standard
error is passed to your client's server log and to the session log after redaction, each line
cut at 4,096 characters, repeats counted and at most 1 MiB passed on per process. A log that
cannot be written turns itself off and says why (`doctor` prints where the log is); it never
stops a session. Your client keeps its own server log too; see its documentation for where.

### Common refusals

The start-up messages are in the table under [Connect a client](#connect-a-client). Tool
errors carry a stable `code` that identifies the cause whatever language the client shows.

| Code or message | Where | What it means and what to do |
| --- | --- | --- |
| `path_denied` | file tools | The path is outside the workspace and the input roots, or is reserved (`.groundzero`). Name the folder with `--folder` or `--input-root`. |
| `TOOLSET_DISABLED` | a tool outside the listed toolsets | Enable the toolset (`toolsets.enable`), or start the server with `--toolsets`. A live session cannot enable one later. |
| `render_unavailable` with `media_tools_not_configured` | MP4 renders, movie import | Start the server with `--media-tools` naming the folder that holds `ffmpeg` and `ffprobe`. |
| `journal_unavailable` | any write | The workspace journal cannot be written: a network volume (`unsupported_volume`), or a journal format this build does not read (`newer_format`, `unknown_format`). Reads still work. Use a workspace on a local volume, or the build that wrote it. |
| `operation_interrupted` | retry of a write | The worker died before it recorded the outcome and the write is never run again; the `verdict` says whether the change was published. Inspect, then act. |
| `invalid_scene` with cause `newer_version` or `unknown_version` | opening a scene | The scene was saved by a newer format than this build reads, or carries no readable version. See [Compatibility](#compatibility-with-older-and-newer-files). |
| `LIVE_UNAVAILABLE`, cause `no_instance` | live session | No editor is listening: open Windows > Live Automation and press Connect. With several editors, choose one with `live.attach`. |
| `LIVE_UNAVAILABLE`, cause `admission_closed` | live session | You revoked a client and have not pressed *Allow New Clients*. |
| `LIVE_INCOMPATIBLE` | live attach | The editor and the connector differ in protocol or build. Start both from one release. |
| `permission_denied` | live write | The panel is in *Inspect only*, or the scene file or folder is not one you added in the panel. |
| `gui_busy`, `deadline_exceeded` | live call | The editor's main thread is busy. A queued call is refused with `gui_busy` when its client disconnects or its grant is revoked or stopped, and with `deadline_exceeded` after 2 seconds; it never runs later. Read `live.receipt` for the outcome before you retry. |
| `partially_applied` | live write | The edit failed after the editor began changing the scene and could not be undone. Live writes stop until the session is restarted; inspect the document first. An edit that was undone reports the failure itself, with `restored` true in its details. |

The journal codes are described under
[The workspace journal](#the-workspace-journal-and-durable-receipts) and the live codes under
[Live editor sessions](#live-editor-sessions).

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
| Limit what a server may do | Start it with `--grants`, `--domains` or `--toolsets` ([Defaults](#defaults)); with none of the folder options a session reaches only its own workspace. |
| Take the bridge out of the application | Delete the `mcp` folder inside the application (`GroundZero.app/Contents/Resources/mcp` on macOS, `<install folder>\mcp` on Windows). The editor still starts, with no live session and no listening socket, and the Live Automation panel says the copy has no adapter. |

**Uninstall.** Quit the editor and remove the server from your clients (above). Delete the
application: move `GroundZero.app` to the Trash on macOS, delete the unzipped `GroundZero`
folder on Windows. The application folder never holds your work. Deleting the application does
not touch your per-user data:

| System | Location | What it holds |
| --- | --- | --- |
| macOS | `~/Library/Application Support/GroundZero/stuff` | your copy of the editor's settings, library and projects; scenes saved in its projects are here |
| macOS | `~/Library/Application Support/GroundZero/mcp-workspace` | the default MCP workspace: renders, saved scenes and packages, and the journal (`.groundzero`) of sessions that did not name `--folder` |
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

**Roll back to the previous release.** Keep the previous archive. Quit the editor and every
client session that uses the server, delete the whole current application folder and unpack the
previous archive in its place. Never copy single files between releases: a mixed folder is
refused with `INCOMPATIBLE_WORKER`. Run `doctor` from the previous release and, if the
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

To move forward again, unpack the newer archive the same way.

## Compatibility with older and newer files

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
| Vector level (PLI) | versions 5.5 to 150.1 | an older or a newer version | the MCP worker refuses the level and its row names the version |
| Intake snapshot manifest, recovery copy | manifest version 1 | any other version | `unsupported_format`, `details.reason` `manifest_version`; a recovery copy is listed as unreadable |
| Release record (`mcp/release.json`) | schema 1, exactly the fields it names | a damaged or different record | `INCOMPATIBLE_WORKER` |
| Application, adapter and worker | the same version, build digest and native protocol | any difference | `INCOMPATIBLE_WORKER` |
| Live editor and connector | the same live protocol (`groundzero-live-v2`) and build digest | a difference in either | `LIVE_INCOMPATIBLE`, `details.cause` `protocol_mismatch` or `build_mismatch` |

A source checkout has no `release.json`; there the adapter checks the native protocol only.

Opening an older scene read-only does what the editor and the batch renderer do: a PNG level
whose Premultiply option is on in a scene older than 71.1 has it turned off, because PNG files
are premultiplied on loading since 71.1. `scene.open_read_only` lists those levels under
`legacy_png_premultiply_reset` in its `source`, so an old scene renders as it does in the
editor.

When you hit a refusal: open a newer scene, project, package or journal with the release that
wrote it, or save a copy there in a format this build reads, and do not edit the version by
hand. For `INCOMPATIBLE_WORKER` or `LIVE_INCOMPATIBLE`, install one release and start
everything from it. Refusal codes are fixed ASCII; the messages and the translated editor text
may change between releases, so key scripts on the code and the `details` fields.

## Known limits

What this release does not do, or does only in part. A limit marked *next release* is a
decided deferral.

| Area | Limit |
| --- | --- |
| Platforms | Archives for macOS on Apple silicon and Windows x64 only. Test results of the detached tools are recorded for macOS only; the release workflow builds the Windows archive and puts it through the same install cases. Renders are exact within one platform and build; nothing is claimed across platforms. |
| Signing | The archives are neither signed nor notarized: macOS needs the quarantine step ([Install](#install)) and Windows may warn. |
| Movies and Neural Style | MP4 output, video import and compressed audio need an FFmpeg you install and name ([Third-party programs](#third-party-programs)). The archive does not carry the Neural Style host. |
| Network volumes | The workspace journal refuses a network file system (`unsupported_volume`): writes are refused there and reads still answer. |
| Content the editable profile does not admit (*next release*) | Importing a scene as an editable package cannot hold every effect, column or level. What it cannot hold is kept byte for byte only in the package's source copy (`provenance/source-scene.tnz`), not in the editable scene. The import names every such node in `left_in_source_copy`, with two ways back: open the source copy in the editor, or import the original scene again once the node can be admitted. Unknown top-level scene tags are kept in the editable scene. |
| Create Colour Art | It keeps the painted regions. If you then delete the Line Art stroke that a copy lies on, the copy's region comes back unpainted. |
| Removed palette styles | A deleted style keeps its slot. In a saved vector level it reads back with the name `color` and the editor paints the slot red. New strokes, fills and brush strokes that name such a style are refused (`unsupported_style`, reason `not_paged`); strokes that already carry it still load. |
| Old scenes | The old-format check uses scenes rewritten into older forms, and four scenes that hold a drawing an older release saved (PLI versions 5.5, 6.4, 6.6 and 71.0) inside a scene written today. No scene saved by an older release is checked. |
| Live edits | A live edit that has begun runs to completion on the editor's main thread; a disconnect, a revoke or *Stop Live Automation* does not interrupt it, and only queued work is refused. An edit that fails after it began changing the scene is undone with its own inverse when it has one; one that cannot be undone is not rolled back (`partially_applied`) and live writes stop until the session restarts. |
| Live scope | A live session edits the open scene and reaches only the folders you added in the panel. Render and file work happen in a detached session. |
| Accessibility and language | The Live Automation panel is made of standard Qt controls, and the status bar has a *Stop Live Automation* button and a status label with an accessible name. Keyboard-only use, focus order, screen-reader labels, high contrast and language switching of the panel have not been tested. The editor's own text is translatable; the adapter's and the worker's messages are English only. Error codes, tool names and the fields of `details` do not change with the language. |

The installed release is exercised with 19 fault cases that fail a worker or its surroundings
from outside the process: kills timed from the journal's own records and the staging folder, a
held journal lock, a full or read-only disk, a killed adapter, a client that hangs up, and
request and job cancels. After a kill in the admit, staging, intent, rename and outcome
windows, they check that the journal recovers with its history intact and reports the
operation as completed or interrupted, that a package folder is whole or absent, that an exact
retry is never run twice, that the next call works, and that your files and earlier packages
are untouched. The limits of that evidence: a timing window that can be missed is struck up to
five times and the case passes when one strike hit it; the torn journal line is constructed
while no worker runs, because a crash in the middle of an append cannot be timed from outside;
a journal append on a completely full disk is not injected; power loss and the order of disk
flushes are not tested; and the shipped binary has no test hooks and refuses the `--test-*`
options.

## Differences from earlier builds

Files already saved are not rewritten by any of these; each entry says what an existing file
shows now.

- **16-bit PNG and PSD alpha round.** The PSD writers and the 16-bit PNG reader truncated; they
  round to the nearest value now. A 16-bit PNG with semi-transparent pixels reopens up to one
  step brighter per channel, and a PSD written now differs from one written earlier by at most
  one step per channel in semi-transparent pixels.
- **PSD levels and references with semi-transparent pixels load premultiplied.** Their edges
  were too bright because the editor treats the raster as premultiplied and the reader returned
  straight colour. They now match the same picture saved as PNG, so a scene that references
  such a PSD looks darker at semi-transparent edges, correctly. Opaque, greyscale and bitmap
  PSDs are the same.
- **BMP.** A palette BMP with any coloured entry opens in colour as a 32-bit raster (a level
  made from it reports 24 bits per pixel instead of 8); an all-grey palette opens as before. A
  4-bit BMP opens as its pixels (it opened as shifted rows). Top-down BMPs and 4-bit
  run-length coded BMPs now open, and an RLE8 file that relied on a delta or a run longer than
  the row reads as the format says. A top-down BMP with run-length coding, which the format
  does not allow, is refused.
- **`.tzm` files with an unreadable number fail to load**, naming the number, its row and
  column and the file. They used to load with 0 in its place, and a save wrote the 0 back.
- **Raster Fill stores a translucent colour premultiplied.** A translucent fill used to come
  out too bright and reopen different. Opaque fills and drawings filled earlier are unchanged.
- **Lock Alpha on a Toonz raster brush** sets the ink id along the whole stroke, not only with
  its last dab (`brush.stroke.raster` with `lock_alpha`); a pixel the brush does not cover keeps
  its ink id.
- **Lasso and polygon fills on vector drawings** also paint regions nested inside the lasso (a
  ring, its hole and an island) and no longer paint a region or recolour a stroke that the lasso
  cuts through; "only unpainted" in the rectangle fill decides for each region. The viewer's
  fill and gap checks, which use the same call, also show unpainted regions inside painted
  ones. `vector.fill` follows the same rules.
- **A removed palette style cannot be used again.** `vector.edit`, `vector.fill`, the vector
  geometry writers and brush strokes refuse a style that sits on no palette page
  (`unsupported_style`, reason `not_paged`).
- **Baked deformer points keep their precision.** A deformer bake rounds to the vector level's
  grid of 1/16384 unit instead of 1/128, so a baked point stays within 1/32768 unit of the
  deformed value instead of 1/256.
- **A live edit that fails partway is restored.** Live column and camera create and duplicate,
  pegbar create and column move undo themselves with the edit's own inverse when a later step
  fails: the error carries `restored` true in its details, no history entry is added and live
  writes stay on. Before, the session answered `partially_applied` and turned live writes off.
- **`fx.macro.create` and `subxsheet.collapse` refuse to take away an effect a stage expression
  names** (`has_dependents`, reason `expression_references`), as `fx.delete` does. They used to
  leave an expression that no longer resolved, which the next expression write, save or reopen
  refused.
- **The render farm needs a shared secret.** The controller and the servers start only with a
  secret in `config/secret.txt` of the farm root, and the editor that submits to them needs
  the same one. The secret is the first line that is not empty or a `#` comment: 32 to 256
  visible characters, for example the output of `openssl rand -hex 32`. Create the file on every
  machine, readable only by the account that runs the services, and restart the controller and
  the servers. Peers of the previous protocol version are refused.

## Third-party programs

The release archives carry `NOTICES`, the licence of the application and of every third-party
component with its text, and `sbom.json`, a CycloneDX 1.5 bill of materials
(`GroundZero.app/Contents/Resources` on macOS, the application folder on Windows). Two
programs are separate GPL programs that GroundZero starts as processes, not libraries linked
into it, and `NOTICES` says where to get the exact source of each:

- **FFmpeg** for movies and sound is your own program, set in the editor's Preferences (FFmpeg
  Path) or with `--media-tools DIR` for MCP, which runs only the `ffmpeg` and `ffprobe` of that
  folder; the FFmpeg libraries that come with OpenCV (webcam capture) are under their own
  licence in `NOTICES`. The program's licence is the one of the build you install (the FFmpeg
  project builds it under the LGPL or the GPL); take the program and its source from the same place,
  for example <https://ffmpeg.org/>.
- **The LZO helpers**, `lzocompress` and `lzodecompress`, are in the archive next to the
  editor's executable. They are programs under the GPL version 2 or later, built from
  `thirdparty/lzo/driver` and the LZO 2.03 library in `thirdparty/lzo/2.03` of this
  repository (the licence is in `thirdparty/lzo/2.03/COPYING`); the library's upstream is
  <https://www.oberhumer.com/opensource/lzo/>. The editor starts them to compress and
  decompress raster data and talks to them through their standard input and output.

Qt Virtual Keyboard, which Qt offers only under the GPL version 3 or a commercial licence,
is not shipped.

## Install the adapter from a CI artifact

CI builds and tests the adapter; the `groundzero-mcp-adapter` artifact contains
`dist`, `package.json`, the resolved lockfile, and installation settings. The
runtime dependency is the official MCP TypeScript server SDK. Extract the artifact,
then install its runtime dependencies from that directory:

```sh
corepack prepare pnpm@12.21.0 --activate
corepack pnpm audit --prod --audit-level=moderate
corepack pnpm install --prod --frozen-lockfile --ignore-scripts
```

## Detached sessions

The options above set the filesystem grants of a detached session. A named
workspace (`--folder` or `--workspace`) must already exist and use a canonical
directory path without symlinks. Add `--input-root /work/reference` for each
additional existing directory the worker may read. Writes stay inside the
workspace. Besides what the tools write, the worker keeps its journal in the
workspace's `.groundzero` folder, its private settings in a `runtime_<id>` folder
that the next worker removes, and render jobs in `renders/<job_id>`. Several
sessions may share a workspace; these roots are fixed at launch and cannot be
broadened by a tool call. A single-valued option such as `--folder` or
`--media-tools` given twice is refused with the flag named. Reads admit a hard link
inside a root like the file it names, since the two are indistinguishable; outputs
are published without replacing anything, so a hard link never lets a tool change a
file outside the root. A destination file system that can neither create a name
exclusively nor hard-link a finished file (FAT and exFAT) is refused with
`publication_unsupported` and nothing is written. The executable must include native automation support and its
normal libraries, codecs, and application resources.

Movie rendering requires an explicit `--media-tools /opt/groundzero/media` startup
argument naming a canonical directory containing regular executable `ffmpeg` and
`ffprobe` files (`.exe` on Windows); symlinks are rejected. This optional grant is
fixed for the session and does not add an input root. Without it, media helpers
are disabled; the worker does not discover them through `PATH`.

Configured programs (FFmpeg now, Rhubarb with `--lipsync-tools DIR` for lip-sync
analysis) follow one rule. Their directory comes only from the launch option. On
first use the worker checks the tree (regular files and directories only, no links,
nothing writable by group or others, no `com.apple.quarantine` attribute, a code
signature that verifies when the program has one) and pins the SHA-256 of each
program; `--media-tools-sha256 ffmpeg=HEX,ffprobe=HEX` and
`--lipsync-tools-sha256 rhubarb=HEX,res=HEX` give expected digests, and a mismatch
makes the feature unavailable. Before every run the tree is checked again; a file
that changed keeps the feature unavailable until a new worker starts. A quarantined
program is never started, so no system dialog can appear: remove the attribute
(`xattr -d com.apple.quarantine FILE`) or install the program from a trusted source.
Every run gets a fixed environment (`PATH=/usr/bin:/bin`, `LC_ALL=C`, and `HOME` and
`TMPDIR` set to its job directory), a null standard input, a fixed argument list and
parent-enforced bounds on time, memory and output. `runtime.inspect probes:
["media"]` also reports `audio_decoders` and `audio_demuxers`, the FFmpeg decoders
and demuxers compressed audio import needs.

Shared studio palettes and the Library are reachable only through explicit
`--shared-root ROLE=DIR` arguments, at most one per role: `studio_palettes`,
`project_palettes`, `library` or `brush_presets`. Each directory must be canonical, must not be a
symlink, and must not overlap the workspace or another shared root; input roots
may overlap. Shared roots are read-only. `--shared-write ROLE` records a write
grant for a configured role; the current tools only read. The worker never uses
the editor's own STUDIOPALETTE or LIBRARY folders. Without a grant, the tools
stay listed and return `root_unavailable`.

Output roots are named directories outside the workspace where finished work may
be published: `--output-root NAME=DIR`, at most 8. `NAME` is lowercase letters,
digits, `_` or `-`, starting with a letter, and not `workspace` or `input`; `DIR`
is a canonical directory, not a symlink, that neither equals, contains nor lies
inside the workspace, an input root, a shared root or another output root.
`--output-modify NAME` additionally grants removal and replacement in that root.
`automation.capabilities` lists them under `authority` as `output_roots`, each
`{name, path, modify}`, and the authority digest covers them, so a write recorded under one set
of output roots is `operation_conflict` (`grant_changed`) when retried under
another. An output root is reached only through descriptors pinned to it, one
component at a time, never through a link or a case or normalization variant of a
stored name; no path tool reaches it by an absolute path.

`scene.save_copy`, `scene.open` and `scene.package_info` take an optional `root`;
their path is then relative to that output root, with at most 1,024 characters and
16 components, forward slashes, no `.` or `..`, and a new last component of letters,
digits, `.`, `_` or `-` that does not start with `.groundzero-` (otherwise
`invalid_path` with `details.reason` `grammar` or `reserved`). A root not granted is
`root_unavailable`. The package is written and verified in private storage as
always, then copied into a staging container `.groundzero-staging-<16 hex>` in the
destination's parent, which carries an ownership claim: each file is created
exclusively, hashed while written against the manifest (a staged file that changed is
refused with `details.reason: staged_changed`), flushed to the disk, reopened without
following links and hashed again; then the package directory is renamed to its name
without replacing anything and the empty container removed. A name that exists or
appears is refused; a volume without a no-replace rename is `publication_unsupported`.
The journal records the container before it is made and the intent before the rename;
a later worker that holds the same root removes a container whose claim no live
worker holds (only the files the manifest names, its marker and the folders they
leave empty; anything else stays and is listed in `journal.status.last_recovery
.staging_residue`), and a worker without the root reports `found: root_not_granted`.
Results name the package by `location` only, its `path` spelled as the file system
stores the names (read from the published directory itself, so a parent moved during
the save is named where the package went): `package_directory`, `scene_path` and
`manifest_path` are null in an output root. Every save also reports
`manifest_sha256`, `files`, `bytes`, `save_mode` and `staging` (`private_rename` in
the workspace, `private_then_copy` in an output root), and every manifest states
`save_mode: self_contained` and `not_contained`, the fixed list of what a package
never holds (models, fonts, plugins, project settings and editor view state, each with
its reason). Reference columns are in the package: their flags, opacity and cells are
scene content that a reopen compares. Cast folders, level tags and covers
and collections are in the package: its manifest records them under `cast_organization`
when they differ from the native default, and a reopen that reads them back differently is
`invalid_package`.

`package.remove` (`directory`, optional `root`, `expected_package_id`, `operation_id`)
removes a package only when its `manifest.json` hashes to `expected_package_id`, that id
is registered and the directory holds exactly the registered manifest's files: each
present, regular, with one link, unchanged in size and SHA-256, nothing else and no
link (otherwise `unregistered_package` or `invalid_package` with `details.reason`
`missing_file`, `changed_file`, `unlisted_entry`, `link` or `hard_link`). In an output
root it needs `--output-modify` for that root (`modify_not_granted`). It is refused
`in_use` while a running worker saves, opens (`scene.open` records which package it
copies from) or removes the package at that location. The journal records the intent
with each file's identity (device, inode, size, modification time); the directory is
then renamed beside itself to `.groundzero-trash-<16 hex>` without replacing, so it
disappears at once, and only files whose identity is unchanged are deleted. Whatever
else is there afterwards stays: the result lists it as `residue` (at most 64 names,
`residue_count`) and names the remaining `trash` location, else `trash` is null. The
result also gives `files_removed` and `bytes_freed`. A removal interrupted after the
rename is finished by the next worker that holds the root (with modify there), by the
same rule; its `operation.status` verdict is `published` once the package left its
place and `not_published` while it is still there. Removal keeps the registration, so
a copy of the same bytes elsewhere still opens.

The `delivery` toolset publishes finished renders into an output root (start the
adapter with `--toolsets delivery`; `--domains` must allow it). A delivery is a new
directory holding one folder per completed render job of this worker
(`render.submit` sequences of any profile, PNG, EXR or MP4, and `render.preview`
frames) and `delivery.json`. Both tools take `destination {root, path}` (the path
grammar and refusals above; the parent must already exist) and `items`, 1 to 8
`{job_id, folder}`: each job and each folder once (`folder` is letters, digits, `.`,
`_` or `-`, not `delivery.json`; otherwise `invalid_params` with `details.reason`
`duplicate_job`, `duplicate_folder` or `reserved_folder`). Files keep the job's names
(`frame.0001.png`, numbered scene frame + 1, or `movie.mp4`).

- `delivery.preflight` writes nothing. It runs nine checks in order, each `{name,
  state, code, detail}`: `root`, `path` (a link or variant spelling on the way:
  `path_denied`), `parent` (`missing_parent`, `destination_unwritable`), `collision`
  (`already_exists`), `jobs` (`job_discarded` for a job released by `job.discard`,
  `unknown_job`, `artifacts_unavailable` for a job not completed or of an earlier
  worker, `unsupported_target` with `reason` `not_a_render_job` or `scene_host_job`
  for a read-only document's render), `artifacts` (each job file still the regular
  file the render verified, at its size: `invalid_artifact`), `filesystem`
  (`publication_unsupported` once a publication on that volume was refused), `space`
  (free bytes at least the delivery's exact size plus 4 MiB: `insufficient_space`) and
  `journal`. A failing check is a result: `ready` false and `first_failure`. It
  reports the `plan` (`location`, `files` and `bytes` including `delivery.json`,
  `manifest_bytes`, `free_bytes`, `same_volume_as_workspace`, `folders`), one page of
  the planned `files` in publication order (`offset`, `limit` up to 256, default 64;
  each `{path, folder, role, frame, size_bytes, sha256, media_type}`), `files_total`,
  `next_offset` (null on the last page) and `not_included`.
- `delivery.publish` (`operation_id`) runs the same checks and refuses on the first
  failure before writing anything, with that check's code and `details.check`. It
  then copies each job file into a staging container in the destination's parent,
  hashing every byte against the digest the render verified, re-reads each copy and
  publishes the directory by one rename that never replaces (the engine of
  `scene.save_copy` above, with the same journal records and recovery). The result is
  `published`, `location` (stored spelling), `manifest_sha256` (delivery.json's
  SHA-256, which binds every file's), `content_sha256`, `files`, `bytes`, `folders`
  and `not_included`. An exact retry returns the recorded result and writes nothing,
  after a restart too (`receipt.source: journal`).

### Structured exports (`export.preflight`, `export.submit`)

A Lottie export writes the camera view of a frame range as an editable animation:
shape layers for vector drawings, image layers for raster drawings, precomposition
layers for sub-xsheets, one null layer per column with its placement keyed frame by
frame. Both tools take `document_id`, `format` (`lottie`), `start_frame` and `end_frame`
(scene rows, default the whole scene) and `options {images: embed | files, name}`.
Editable documents only: a read-only scene goes through `scene.import_editable` first.

- `export.preflight` (`expected_revision`) writes nothing. It runs the exporter's own
  classification without rendering raster drawings and reports `representation`: per
  column its `representations` (`editable_vector`, `embedded_raster` or
  `raster_files`, `precomposition`, `omitted`) and the codes of its losses, `camera`
  (the composition), `losses`, `possible_losses`, `estimate {layers, files, bytes}`,
  `composition`, five `checks` (`range`, `size`, `lane`, `retention`, `storage`: each
  `{name, state, code, detail}`; a failing check is a result, `ready` false),
  `flattened_alternative` (`render.submit` and its profiles, for a pixel-exact
  delivery) and `plan_digest`. A loss is `{code, treatment, count, targets,
  total_targets}`: `treatment` is `approximated` or `omitted`; `targets` are up to 64
  column, object or level handles. The codes are `fx`, `fx_columns`, `color_filter`,
  `clipping_mask`, `z_depth`, `stacking_order`, `shear`, `plastic_or_mesh`, `sound`,
  `nested_too_deep`, `other_level_type`, `raster_render_failed`,
  `special_style_main_color` and `opacity_envelope_uniform`. `raster_render_failed`
  only a render can tell: `possible_losses` lists it when the range has raster
  drawings.
- `export.submit` (`operation_id`, `plan_digest`, `accept_losses`, `deadline_ms` up to
  600,000) recomputes the plan (`plan_changed` with the current digest), requires every
  loss code of the plan in `accept_losses` (`losses_not_accepted`, `details.missing`;
  `raster_render_failed` may be listed beforehand) and the checks (`invalid_params`,
  `resource_limit`, `render_busy`, `render_limit`), then starts a `structured_export`
  job on the render lane. The document is written as a verified private snapshot; a
  contained helper process of this executable (no network, no GPU, 600 s, 2 GiB)
  reopens it, runs the exporter, renders raster drawings with the native level writers
  and writes `animation.json` and `images/` in the job's private directory. The worker
  then verifies: the animation parses (at most 64 MiB, no repeated key), every image
  asset is embedded or a file that exists, no file is unreferenced, the layer count,
  frame span, composition size and frame rate equal the plan's and the losses equal
  the plan's. A mismatch fails the job (`export_verification_failed`); a canceled or
  failed job leaves nothing. `job.status` carries `export` (`plan_digest`, range,
  size, `content_layers`, `editable_layers`, `files`, `bytes`); `job.result` pages
  `files` (`{path, role, size_bytes, sha256, media_type}`) and lists `losses`.
- `delivery.preflight` and `delivery.publish` accept the job as an item: its folder
  holds `animation.json` and `images/`, roles `animation` and `image`, and
  `delivery.json` lists it with kind `lottie` and a `structured` block (format, losses,
  editable layers, composition). Nothing is ever written to a path the caller names.

A failure after copying began is `partially_applied` with `details.cause_code`
`delivery_write_failed` (a refused rename is `publication_unsupported` itself),
`details.stage` (`stage`, `copy`, `verify`, `flush`, `publish`), `details.reason`
(`no_space`, `not_writable`, `device_lost`, `io_error`, `staged_changed` when a job
file changed since its render, `copy_changed`, `name_taken`) and how far it got, file
by file in the order the preflight lists: `files_total`, `files_copied`,
`failed_file`, `not_reached`, `published: false` and `container_left`. Nothing ever
exists under the final name before the rename.

`delivery.json` (format `groundzero-delivery`, version 1; compact UTF-8, sorted keys,
no absolute path) holds `publication {operation_id, request_sha256 (SHA-256 of the
compact sorted request without operation_id), published_utc}`, `producer
{application, version, build_digest, source_commit: null, platform, media_tools}`,
one `folders` row per job as its record states it (`job_id`, `kind`, `profile`,
`document_id`, `source_revision`, `snapshot_manifest_sha256`, `source_fingerprint`,
`frames`, `frame_rate`, `width`, `height`, `alpha`, `color`, `conversions`,
`omissions`, `fx_provenance`, `movie`, `files`, `bytes`), every file as `{path,
folder, role, frame, size_bytes, sha256, media_type}`, `not_included` and `totals`.
`not_included` names what a delivery never holds: the render snapshot
(`private_to_job`), the scene package (`publish_with_scene_save_copy`), audio
(`renders_are_video_only`, listed only when no item carries audio) and the job
records (`in_the_journal`). A job that mixed the scene's sound adds its `audio.wav`
(role `audio`, `media_type` `audio/wav`) to its folder, and its folder row an `audio`
record; a movie's `movie.audio` names its codec, rate and channels.

The `conversion` toolset converts levels as jobs on their own lane (one active
conversion job, 32 retained, busy answer `conversion_busy`, beside the render and
analysis lanes; start the adapter with `--toolsets conversion`). A job never changes
the document: at submission the worker writes a snapshot of the source drawings into a
private job folder, a helper process (this executable with `--conversion-helper
convert`, at most 2 GiB and `deadline_ms`, 10 s to 600 s, default 300 s) converts the
snapshot with the native converters and writes a staged level, and a second, fresh
helper (`--conversion-helper verify`) decodes every staged drawing, checks it against
the document profile and records each file's SHA-256 and each drawing's
`content_digest`. Only then is the job `completed`. A helper ends with its worker,
contained launch or not.

- `conversion.capabilities` lists each mode (`centerline`, `outline`,
  `rasterize_rgba8`, `rasterize_toonz_raster`) with its parameters (kind, bounds,
  editor default, unit, native mapping), formats, whether it needs OpenGL, palette
  behaviour and known losses, plus limits and the converters left out.
- `conversion.vectorize` (RGBA or Toonz raster source) and `conversion.rasterize`
  (vector source; `output_format` `rgba8` or `toonzRaster`, `camera {width, height,
  dpi}`, `antialias`; RGBA needs `background`: `{kind: opaque, color}` or `{kind:
  transparent}`, whose edges are stored with straight alpha) take `source` `{kind:
  level, level_id, drawings?}` (at most 256 drawings) or `{kind: job_input, job_id}`
  (the earlier job's snapshot again, other settings on identical bytes) and
  `on_drawing_failure` (`fail_job` or `continue`). Every vectorizer setting is
  required; no default is applied. Drawing ids are kept exactly, suffixes included; a
  Toonz raster source's palette is cloned with its style ids. `job.result` returns a
  `summary` (settings and input digests, palette, background, whether OpenGL was used,
  helper time and peak memory, staged files) and one row per drawing (outcome,
  failure, losses, output counts, size, DPI and `content_digest`, source facts).
- `conversion.publish` adds a completed job's output as a new level named `name`; it
  re-hashes every staged file and each decoded drawing against what the verify helper
  recorded (`invalid_artifact` otherwise). `exposures: retarget_source_exposures`
  rewrites every cell showing the source level to the new level with the same drawing
  id, only when the source still has the snapshot's content (`source_changed`), every
  exposed drawing was converted (`missing_drawing`) and no exposing column is locked
  (`locked`). `failed_drawings: refuse` refuses a job with failed drawings; `omit`
  publishes the rest and lists them. A job publishes any number of times until
  `job.discard` releases it.

- Every tool that takes a `level` source also takes `{kind: read_only_level,
  source_document_id, level_id, drawings?}`: a level of a user scene opened with
  `scene.open_read_only`, whose scene host checks the scene's source files and writes
  the snapshot; the record's `inputs.source_fingerprint` names them. Its result is
  published into an editable document; it cannot retarget exposures.
- `conversion.vectorize`, `cleanup.*` and `conversion.to_toonz_raster` also take
  `source {kind: files, files: [{path, drawing}], source_dpi?}`: up to 256 8-bit PNG
  or single-page TIFF scans in input roots (at most 256 MiB, 12,000 pixels a side and 67,108,864 pixels
  each; 16,777,216 for vectorize). Each is copied into the job folder and hashed, and a
  bounded header reader refuses deep (`unsupported_precision`), palette
  (`unsupported_format`), oversized (`resource_limit`) or broken (`invalid_asset`) files
  before any decoder runs; a scan without a DPI needs `source_dpi`.
- `cleanup.submit` cleans scans or RGBA drawings into a staged level: Toonz raster with
  `line_processing` `greyscale` or `color` (the Toonz palette of the job's cleanup
  palette: `black` and up to 7 `colors`), RGBA with `none`. `settings` hold the camera
  (`width_px`, `height_px`, `width_inch`; output DPI 10 to 2400, source DPI within 16
  times of it), `rotate`, `flip_x`, `flip_y`, `offset_x`, `offset_y`, `sharpness`,
  `despeckling`, `antialias` (`standard`, `none`, `morphological` with
  `morphological_intensity`), `autocenter` (`none`, or `field_guide` with one of the
  nine shipped guides, embedded and pinned by digest, `peg_side` and `on_failure`) and
  `on_empty_drawing`. Every setting is captured in the job and lives only in its helper,
  so jobs cannot mix settings; closest field, auto-adjust and the transparency check are
  fixed and listed by `conversion.capabilities`. Each row carries a `registration`:
  the affine from source to output pixels, its angle, the source and output centres,
  `empty_output` and the autocenter outcome.
- `cleanup.preview` does the same for at most 4 drawings with `view` `processed` or
  `camera_test`, stages no level and gives each row a `preview_artifact_id` that
  `artifact.read` returns as a PNG of at most 1024 pixels a side.
- `conversion.to_toonz_raster` converts RGBA line drawings or scans to an unpainted Toonz
  raster level with the native converter: `antialias` (`keep`, or `add` and `remove`
  with `antialias_value`), `color_tolerance`, `autoclose` and `dpi`.

- `conversion.svg_import` converts up to 64 SVG files (`source {kind: files, files}`)
  into a staged vector level. Before the native reader runs, an XML pre-scan of each
  copy (at most 8 MiB, 100,000 elements, 64 levels, an svg root) refuses ids, units and
  rgb() colours longer than the reader's buffers (`invalid_asset`) and lists what the
  reader drops: gradients, text, images, masks, clip paths, patterns, style sheets,
  hidden elements, percentages, paint servers, references, filters and group hierarchy.
  `on_unsupported_content: refuse` answers `unsupported_content` with the file and its
  losses; `import_with_report` imports and lists them in each row's `losses`.
- `conversion.svg_export` writes one SVG per vector drawing (`stroke_mode`,
  `opacity_raster_scale` 1 to 16) and, once a fresh helper has checked every file, moves
  them in one step into `output_directory`, a new directory in the workspace whose
  parent exists (`already_exists`, `missing_parent`); the record's `outputs.directory`
  names it. Strokes with an opacity envelope are written as images by the native writer
  (OpenGL) and counted in the drawing's `losses`.

A cancelled job (`job.cancel` kills its helper: `termination.forced_processes`
`["conversion_helper"]`), a job past its deadline and a failed one stage nothing;
`failure.code` is `conversion_failed` with `failure.cause` `crashed`, `memory`,
`rejected`, `unverified` or `native`.
`ci-scripts/mcp_delivery_verify.py DIR [--manifest-sha256 X] [--ffprobe PATH]`
checks a delivery with the standard library alone.

What a session may do is fixed at launch, with no prompts and no tool that changes
it. `--grants LIST` names grant classes, comma-separated:

- `inspect`: reads, `scene.open_read_only`, discarding a read-only document, and
  job reads (`job.status`, `job.list`, `job.result`). Always required.
- `draft`: create, change and discard editable documents, including the private
  copies imports make in the workspace.
- `file`: write a new file or directory at a path the caller names
  (`scene.save_copy`, `raster.export_png`, `audio.mixdown`, `fx.preset.save`).
- `job`: start or cancel jobs: renders, neural previews and analysis jobs.

`--domains LIST` names the toolsets the session may use, or `all`; `core` is always
granted. The defaults, `--grants inspect,draft,file,job --domains all`, are the
full authority, so the configuration above needs neither option. For example,
`--grants inspect --domains core` gives a review session that can open scenes
read-only, read them and read jobs, and nothing more. Each tool needs the grants
its effect declaration lists (`tool.describe`); a call outside them returns
`grant_denied`, whose details give the `tool`, the classes it is `missing`, its
`domain`, and the session's `granted` classes and `granted_domains`. Nothing is
recorded for a denied call: no receipt, no revision change, no file. An unknown
class, a list without `inspect`, a repeated name, `all` with other names, or a
repeated option stops the adapter at startup; an unknown toolset name stops the
worker, so the first tool call reports `WORKER_UNAVAILABLE`.
`automation.capabilities` returns the session's `authority`: its grants and
domains, the workspace, input roots, shared roots and media tools, and their
SHA-256 `digest`. Write receipts are bound to that digest.

Native tools are grouped into toolsets, so a session only carries the tool
definitions it needs. With no `--toolsets` only the `starter` view is listed;
`toolsets.enable` with `core` lists the rest of `core`, and with `animation` the
rest of the curve writes. Any `--toolsets` list that does
not name `starter` lists `core` whole, which is always granted and cannot be
disabled: add others at launch with `--toolsets audio,rigging`, or use
`--toolsets all` for every granted toolset. `starter` itself is listed by
`toolsets.list`, cannot be disabled, and widens no grant: a starter tool of a toolset
outside `--domains` is not listed.
Unknown names, and toolsets outside `--domains`, stop the adapter at startup.
During a session:

- `toolsets.list` reports each toolset, what it covers, its tool count, whether
  the launch grants it and whether it is enabled.
- `toolsets.enable` and `toolsets.disable` take `{"names": [...]}`. They change
  the advertised tool list and send `notifications/tools/list_changed`. Both are
  idempotent, and `core` cannot be disabled. Enabling a toolset outside
  `--domains` returns `GRANT_REQUIRED`, naming them in its details' `toolsets`, and
  changes nothing.
- Calling a tool whose toolset is disabled returns `TOOLSET_DISABLED`, with the
  toolset in `details.toolset`. Nothing reaches the worker.
- A session exposes at most 256 native tools. A request that would exceed this
  returns `TOOLSET_LIMIT` and leaves the enabled toolsets unchanged.

Every successful tool result carries its JSON as a text block as well as structured
content, so a client that shows the model only text still has the data. A result and
its structured copy must together fit 9 MiB, or the call fails with `RESULT_TOO_LARGE`.
`automation.capabilities` describes the tools a page at a time (`limit` up to 64,
default 16, and `offset`); repeat with `next_offset` until it is null. A descriptor
carries its `effects`, `errors` and `outputSchema` only when the call passes
`declarations: true`, which keeps the default page small. The adapter reads every page
itself.

The adapter waits up to 30 seconds from launching the native worker for its private
handshake, since a cold start on a loaded machine spends most of that loading the
executable. A worker that does not answer in time fails the call with a message that
says the handshake timed out and after how many milliseconds.

The adapter requires native automation protocol version 6. An older or newer
worker is refused with `INCOMPATIBLE_WORKER`. When `mcp/release.json` sits beside
`dist/` (an installed adapter), the adapter also compares its `version` and
`build_digest` with the build identity the worker, or the editor at `--live-session` and
`--live-discover`, reports, and refuses a different one with `INCOMPATIBLE_WORKER`;
`doctor` prints the release and whether it matches.

Ask the MCP host to list tools to see the capabilities of that binary. Tool input
schemas describe their exact arguments and bounds. Frames start at zero. Native
drawing numbers range from 1 to 65535 for vector levels and from 1 to 999999 for
RGBA8 and Toonz raster levels; lowercase ASCII suffixes are preserved. Writes
require an `operation_id`; changes to an existing document also require its latest
`expected_revision`. Operation IDs must be unique within a workspace (use UUIDs):
every write's admission and outcome are recorded in the workspace journal, so an
exact retry returns the recorded result even in a later worker, and never runs
twice. Document handles expire when their worker exits; a document ID names the
worker that issued it (`document_<8 hex>_<uuid>`), and an earlier worker's ID is
refused with `document_not_found`, `details.reason` `other_worker` (with
`worker_instance_id` and `worker_alive`) or `not_issued`.

A write that changes what a picture shows returns `visual_review {status:
"awaiting_visual_review", family, preview_tool: "render.preview"}` beside its result, and
declares it in its output schema: the result has not been looked at, so a client reports
success only after it has previewed the frames the change reaches (`render.preview`, then
`artifact.read`). `family` is `drawing` for the brush, vector, raster, deformer bake and
in-between writes and `recipe` for the tools the steps of `fx.recipe.list` write with
(`fx.create`, `fx.connect`, `fx.parameter.set`, `fx.parameter.set_key`, `fx.seexpr.apply`,
the `animation.*` key writes, `object.create`, `object.parent`, `object.pivot.set`,
`offset_layer.create`, `level.import`, `column.create`, `column.expose`). A dry run, a write
that changes nothing and a read carry no marker. The server does not track the review: the
marker is the same for any client, and the live (`live.*`) tools do not carry it.

### The workspace journal and durable receipts

The worker keeps one journal per workspace in `<workspace>/.groundzero/journal`,
shared by every worker on that workspace: append-only JSON-lines segments of at
most 16 MiB, each line prefixed with the SHA-256 of its JSON, results over 32 KiB in
`blobs/`, and damaged or torn data moved to `quarantine/`. Appends hold an
operating-system file lock for one write; every record but a release is flushed to
the disk before the step that depends on it, and a write's reply is sent only after
its outcome is flushed. No tool reads or writes under `.groundzero`: such paths are
refused with `path_denied`, `details.reason` `reserved`.

- An exact retry of a write the journal holds returns the recorded result with
  `receipt {source: "journal", recorded_by_worker, recorded_at_ms,
  handles_expired}` (`handles_expired` is true when another worker recorded it, so
  its document, job and object IDs are no longer usable), or the recorded error
  with the same `receipt` in its details. A retry under different arguments or launch grants is
  `operation_conflict` (`details.reason` `grant_changed` for the grants).
- An operation another live worker admitted and has not finished is
  `operation_in_progress`. One whose worker died before recording its outcome is
  never run again: a retry is `operation_interrupted` with a `verdict`:
  `lost_with_worker` (its change lived in that worker's memory), `not_published` or
  `published`/`published_changed` (a file publication, checked against the digest
  its intent recorded before the final rename), or `job_unknown`. A publication
  whose `location` lies in a root this worker does not hold is reported with
  `found: "root_not_granted"` and left for a worker that holds it.
- `operation.status {operation_id}` reports what the journal holds for one ID and
  what a retry would do; `operation.list` lists operations newest first (default:
  unresolved, meaning in progress or interrupted), paged with `before_seq`;
  `journal.status` reports the format, size, retention, writers and whether they
  are alive, the last start-up recovery and any damage. All three only read.
- At start a worker reads the journal under its lock: a torn last line is cut off
  into `quarantine/`, a segment with a damaged line is copied there and rewritten
  without it (`state: "damaged"`; a lookup that finds nothing is then
  `unknown_damaged`), operations and jobs of dead workers are reconciled (a
  package found published is registered), and old settled operations beyond the
  newest 16,384 are compacted to stubs, whose retry
  is `receipt_expired`.
- Between requests, once a second, a worker records the end of every job it has
  seen end, its scene hosts' included, and takes one bounded retention step that
  rewrites at most one sealed segment: the stub rule above, job records beyond the
  newest 4,096, package registrations beyond the newest 4,096 or 512 MiB of
  manifests (an expired mark stays), and past 1 GiB the oldest settled
  operations.
- When the journal cannot be written (`unsupported_volume` for a network file
  system, `newer_format` or `unknown_format` for a journal whose version this
  build does not read, `lock_unavailable`, `io_error`, `flush_failed`) every
  write is refused with `journal_unavailable` and reads still answer;
  `automation.capabilities` reports `journal {available, state, format_version,
  path}`. A write that cannot get the lock within 5 s is `journal_busy` and admits
  nothing.

The tool list stays small: each tool carries its name, description, input schema
and annotations. The annotations follow from the tool's effects: `readOnlyHint`
for reads, `destructiveHint` for writes that can overwrite, `idempotentHint`
always, and `openWorldHint: false` because no tool reaches a network or an outside
service. `tool.describe` with `{"names": [...]}` (1 to 16 tool names, the toolset
tools included) returns each tool's full declaration; `automation.capabilities` with
`declarations: true` returns them a page at a time.

In a detached session the tool list is brief. A listed input schema keeps every
property name, type, `enum`, `const`, `default` and `required` list, at every depth,
and leaves out the limits (`minLength`, `maxLength`, `pattern`, `minimum`,
`maximum`, `exclusiveMinimum`, `exclusiveMaximum`, `multipleOf`, `minItems`,
`maxItems`, `uniqueItems`, `minProperties`, `maxProperties`), the closed-object
rule (`additionalProperties: false`) and the property descriptions. A description over 160 characters is listed up to its first
sentence, or up to its last whole word within 160 characters followed by `...`, and
then ends with `See tool.describe.` A call is still checked against the whole
schema: a value outside a limit, or an unknown property, is refused as
`INVALID_ARGUMENTS`. A live session lists the editor's tools whole, since it has no
`tool.describe`.

A declaration gives:

- `description`: the whole description.
- `inputSchema`: the whole input schema, with everything the tool list leaves out.
- `effects`: the class (`read`, `document_write`, `document_lifecycle`,
  `job_start`, `job_control` or `session`), the effect on documents, the files read
  or written, the jobs and helper processes started (`processes`: `parse_helper`,
  `media_tools`, `neural_helper`, `scene_host`, `conversion_helper`, `lipsync_tools`),
  whether existing state can be
  changed or removed (`overwrites`), and the grants needed. Writes keep no undo
  history, never claim a rollback, replay their receipt on retry, keep the
  revision on an exact no-op, and report `partially_applied` when they fail after
  a change began. `dry_run: plan_only` marks a write that accepts `dry_run: true`:
  it returns the plan of what the write would change, changes nothing, keeps the
  revision and records no receipt, so the same `operation_id` can commit the write
  afterwards.
- `errors`: every error code the tool can return, the adapter's own included. An
  unknown name returns `unknown_tool`, which lists the unknown names in its details.
- `outputSchema`: the structured content (the result without its image) or the
  error envelope `{error: {code, message, details}}` that every error result
  carries, with messages of at most 2,048 characters.

The adapter checks every successful result against its tool's output schema. A
result that does not match is still returned, because its work may already have
happened: the reply carries `_meta["groundzero/output_mismatch"]: true`, and the
adapter writes one line to stderr naming the tool and the failing paths, never the
values. Launched with `--strict-results`, as the acceptance tests do, the adapter
instead returns `INVALID_RESULT` with the tool, `outcome` (`applied` for a write,
`none` for a read), the `operation_id` and at most 16 failing paths.

Workers keep up to 2,048 ordinary write receipts in memory within a 64 MiB serialized
budget. Past that, the oldest receipts the workspace journal holds leave memory and no
write is refused: an exact retry of such an operation is answered from the journal with
the result it recorded, unchanged (a later worker adds a `receipt`), until journal
retention turns it into a stub (`receipt_expired`). A receipt the journal does not hold
is never dropped; a worker whose journal is unavailable refuses writes as before. The
first cancellation for each retained job, at most 64, has separate reserved receipt
capacity, capped at 16 KiB per result. Status queries remain available, and reusing an
operation ID for different arguments always conflicts.

The native profile supports detached scenes, PNG imports, exposures, camera and
peg animation, vector strokes and fills, RGBA8 and Toonz raster pixels, and palette
styles of the `styles-v1` profile (solid and the procedural classes of `palette.style_types`). Its FX catalog, profile `builtin-2d-v2`, admits 150 builtins: color
card, linear and radial gradients, over, blur, glow, brightness/contrast, HSV
adjustment, multiply, screen, inside/outside matte, RGB inversion and cross-dissolve,
plus the finishing filters bloom, light wrap, backlit, body highlight, light spot,
target spot, directional and local blur, posterize, solarize, sharpen, emboss,
erode/dilate, matte choke, channel mixer, gamma and exposure, the seven deformers
(envelope, envelope plus, curve, free-form, bone, shape-aware and the deformer stack), and
fourteen cel, comic and print finishing effects (cel color keep, cel smoother and smoother
2, watercolour, cel boil, cel edge lines, print process, cel color expand, cel color key,
cel boundary blur, flow displace, dot screen, motion lines and burst lines). Seven of
those draw seeded randomness (`replay_class` `seeded_stateless`, `seed_parameters`
`["seed"]`): a seed is an integer at its native range with constant keys only (another
interpolation is `UNSUPPORTED_PARAMETER`, at most 64 keys), the same seed gives the same
pixels on one platform identity and a different seed a different pattern, and every
render's `fx_provenance` row names the replay class and the seeds (`{"seed": 4}`, or
`{"seed": [[frame, value], ...]}` when keyed). A `hold` (watercolour, dot screen, motion
and burst lines) holds the pattern for that many frames. Cel boundary blur keeps
`amount` times its rounded `repeats` at most 128 (`PARAMETER_CONSTRAINT`,
`boundary_blur_support`). The fourteen are detached-only: the live FX tools refuse them
(`type_not_live`).
The catalog also admits eleven gradient, level and palette-aware effects (diamond, square, multi-linear and
multi-radial gradients, clouds, star glow, adjust levels, colour override, out
border, calligraphic line and palette filter). Their colours are `spectrum` parameters and
adjust levels' ins and outs are `range` parameters; the `Noise` of out border and
calligraphic line is pinned (0), and clouds keep `min` below `max` at every frame
(`PARAMETER_CONSTRAINT`, `clouds_min_below_max`). The four palette-aware effects act only on
a Toonz raster or vector level: until their Source chain reaches such a level column,
`fx.graph` reports `TOONZ_LEVEL_SOURCE_REQUIRED` on the node and the image passes through
unchanged. Spiral is not admitted: its pixels change with the tiling of a frame. Text and
Time Code draw titles and a running timecode with the host's font rasterizer (a layout claim
only across hosts). Text takes a `text` and a `font`; its `targetType` is pinned to Input
Text (2) and its column index is hidden. Fonts are never files: a family or style that is not
installed is `FONT_UNAVAILABLE` before any change, a package records the family and style
only, and a render whose Text font is not installed on the host is refused by preflight
(`fx_preflight_failed`, reason `missing_font`); `fx.graph` reports `FONT_UNAVAILABLE` on the
node. Time Code draws with a fixed family (Helvetica, Arial on Windows); where the host draws
another, `fx.graph` reports `FONT_SUBSTITUTED` with the family used. These thirteen are
detached-only: the live FX tools refuse them (`type_not_live`).
The catalog also admits the colour effects 3D LUT bake, EXR AOV and reference colour match.
The catalog also admits fourteen procedural background, distortion and cel motion blur effects
(checker board, spin gradient, four-point gradient, ino clouds, fractal noise, kaleidoscope, alpha
distance gradient, warp, ripple, random wave, linear wave, Perlin noise, cel directional blur and
cel radial blur). Fractal noise admits the fractal types 0, 1, 2, 3, 6 and 7 and keeps its
conical option off (`OUT_OF_RANGE` for another value). Warp reports `REQUIRED_INPUT_MISSING` in
`fx.graph` until its `warper` input is connected. The two cel blurs are `seeded_stateless`
(`noiseSeed` and `seed`: an integer from 1 to 1,000, constant keys only). Tile
(`STD_iwa_TileFx`) is not admitted: it places its tiles from the tile that renders it, which
differs between renders of the same frame. The fourteen are detached-only: the live FX tools
refuse them (`type_not_live`).
The catalog also admits twenty-nine compositing modes: the 22 ino blends (add, color burn,
color dodge, cross dissolve, darken, darker color, divide, hard light, hard mix, lighten, lighter
color, linear burn, linear dodge, linear light, multiply, over, overlay, pin light, screen, soft
light, subtract and vivid light) and the core add, atop, color burn, color dodge, max, min and
subtract. An ino blend needs its `Back` input: `fx.graph` reports `REQUIRED_INPUT_MISSING` on it
and a render with `Back` open is refused (`fx_preflight_failed`, reason `missing_input`), because
the native blends `Fore` onto an uncleared tile. Opacity and gamma adjust keep their native ranges
(add's opacity 0 to 10); add's `value` is 0 to 100. Every combination but atop takes a `Source`
group of 2 to 64 ports (`fx.port_group.set`); atop has an `Up` and a `Down`. The 29 are
detached-only: the live FX tools refuse them (`type_not_live`).
The catalog admits particles (`STD_particlesFx`), a generator with one `Texture1` port (the
`Texture` group takes one port, `Control` none: `fx.connect` of `Control1` is `PORT_NOT_ADMITTED`
and every `*_ctrl` parameter, `multi_source`, `source_gradation`, `speeda_use_gradient`,
`scale_ctrl_all`, `pick_color_for_every_frame`, `perspective_distribution` and `motion_blur` is pinned
to 0 or off). The birth rate times the longest lifetime stays within 5,000 live particles and
those times their trail draws within 20,000 (`PARAMETER_CONSTRAINT`, `particle_live_budget` and
`particle_draw_budget`). A particle node renders only when Texture1 is a visible level column with at
most 10,000 rows of exposure, its first rendered frame replays at most 2,000 ticks from
`starting_frame`, its sprites stay within 1,024 px and its placement is nonsingular: otherwise
`fx_preflight_failed` with reason `missing_input` (cause `unconnected`, `hidden`, `empty` or
`not_a_column`), `artwork_unbounded` (a generator or over 10,000 rows), `simulation_range`,
`extent` or `singular_transform`. The replay class is derived per node and never stored. A node is
`random_access` when `top_layer` is Older, `trail` is [0, 0], `scale` is one static value,
`scale_step` is [0, 0], `depth_layers` is 1 and no Control port is connected (a fractional or keyed
`birth_rate` does not matter): its frame N has the same pixels in a
preview, in any job that contains N and after a reopen. Every other node is `sequential`:
`fx.graph` reports `PARTICLE_SEQUENTIAL_REPLAY` naming the failed `conditions`, a preview is a cold
replay, and a job's later frames continue the simulation from the job's first frame; rerunning the
same request gives the same pixels, and nothing more is claimed. A render result carries
`particles`, one block per particle node (`fx_id`, `random_seed`, `starting_frame`, `step`,
`replay_mode`, `history` `cold` or `warm_from_job_start`, `history_start`, `simulated_ticks`,
`camera`, `artwork` and `determinant_range`; every frame field is an integer), and `fx_provenance`
records the seed and the derived class. Pixels are exact within one platform identity; nothing is
claimed across platforms. Particles compute sprites at 32 bits: a float render names the effect as
`fx_integer_intermediate`. Recipes `rain`, `snow` and `dust-motes` list their seeds. Particles are
detached-only: the live FX tools refuse them (`type_not_live`).
The catalog also admits 35 filters: fifteen from the ino set (blur, channel selector, density,
level master, level rgba, max min, median filter, median, motion blur, negate, warp h/v, and the
HLS and HSV adds and adjusts) and auto matte, cast shadow, color emboss, colour
script, corner pin, edge extend, fade, HSV key, directional blur (iwa), rainbow (a generator),
spectrum (iwa), local transparency, multi tone, nothing, RGB key, RGBM cut, RGBM fade, RGBM
scale, tile and tone highlight. Light shading is not admitted yet (it waits for the two-tiling
probe), nor is auto patch (no input was shown to change its output). Bounds that the native ranges leave open are narrowed (a blur radius is 0 to 50, the
adjusts' scales 0 to 10, the RGBM scales 0 to 1,000, the tile margin -100 to 100). Colour
script and corner pin act on palette data and report `TOONZ_LEVEL_SOURCE_REQUIRED` until
their first input reaches a Toonz raster or vector level; colour script's `keepPrefix` is text of
0 to 64 units. Cast shadow and corner pin keep their two quads non-degenerate (edges of at least
1 unit, no collinear corners, no destination edge over 4 times its source edge) at every frame,
and their corners keep linear keys (`PARAMETER_CONSTRAINT`). The ino blur does not admit its
`Reference` input: `fx.connect`, `fx.port_group.set` and `live.fx.connect` refuse a link to it
(`PORT_NOT_ADMITTED`, `details.reason` `port_not_admitted`, `port`, `type`), and a render of a
scene that already links it is refused (`fx_preflight_failed`, reason `port_not_admitted`). A render whose Source box passes 4 megapixels is refused for auto matte
and tile (reason `source_box`). The 36 are detached-only: the live FX tools refuse them
(`type_not_live`).
Deformer points and lengths are admitted within 1,000 inches of the origin (in the
native `fxLength` units, 53.33333 per inch) and pin angles within one turn. A deformer
stack layer keeps the parameters of the types it does not use at their defaults, since
the native file saves only the active type's (`PARAMETER_CONSTRAINT`,
`inactive_layer_parameters_default`); its weight paintings (`a_paint`, `b_paint`,
`c_paint`) are not `fx.parameter.*` parameters. Consult the running
catalog for exact native type, port and parameter names, ranges and versions. Many
admitted ranges are narrower than the native ones: blur and glow radii are limited
to 0–200, HSV percentage scales to 0–400 and multiply offsets to −255–255; multiply
truncates fractional offsets toward zero in its native integer kernel. Parameters
with native menu choices accept integers only, and a color without a native matte
requires alpha 255. Every admitted effect uses its catalog `native_fx_version`; its curves
hold constant, linear, ease or speed keys whose values, and the handle points of every speed
segment, stay inside these bounds (the start and end points of the linear gradient keep
linear keys with step 1, since their separation constraint is checked on linear segments).
`fx.parameter.set_key` writes one linear key to every channel of a parameter and is refused
inside a speed or ease segment; `fx.parameter.set_key` on a parameter that cannot
animate (a menu choice or a switch) is `NOT_ANIMATABLE`: use `fx.parameter.set`. These
bounds also apply to presets, macro members, scene packages and render snapshots, so a
scene saved with a value outside them does not reopen. A connection the native graph
does not take is undone: the port keeps its previous source and `fx.connect` fails with
`NATIVE_FAILURE`, `reason: silent_refusal`, `restored` and `previous_source_fx_id`,
never turning the link into a disconnection. Each catalog entry also lists `extent_parameters`, `constraints`,
`required_inputs`, `seed_parameters`, `replay_class`, `profile_version`, `origin`
(`kind: builtin` and the native `plugin_id`) and `hidden`; `menu_categories` is
`not_reported` (the editor's menu layout is not in the worker's runtime). Each parameter of
the catalog and of `fx.parameter.get`, `set` and `set_key` describes its `kind` (`number`,
`integer_choice`, `integer`, `enum`, `boolean`, `color`, `point`, `range`, `spectrum`,
`text`, `font`, `style_index_list` or `unsupported`), its
`default` (color components 0 to 255), `bounds` with `admitted` (what the worker accepts),
`native` and `slider` ranges (a null side is unbounded) and their `source`, its `measure`
and `unit` (as `animation.channels` names it), and for menus `choices` of `{id, label}`
where the id is the value. `fx.parameter.get` also gives the result's `revision`, `type` and
`native_fx_version`, and per parameter `sample {frame, value}`, `animated` and
`edit_constraint`: null, `locked_column` (via the column), `outside_profile`,
`unsupported_type`, or `linked_parameters` (via the group: a write changes every member).
The titles and particles kinds take these values: a `range` is `[minimum, maximum]`, ordered at
every frame, and a key sets both ends at its frame; a `spectrum` is 2 to 16 stops
`{position, color}` with positions from 0 to 1 that never decrease, and is static (a key is
`NOT_ANIMATABLE`); `text` is 1 to 1,000 UTF-16 units with at least one non-whitespace
character and no control character other than a line feed; a `font` is
`{family, style, pixel_size}` with a pixel size from 4 to 512, and the family and style must
already be installed on the worker host (`text.fonts` lists them; otherwise
`FONT_UNAVAILABLE`, before any change; no font file is ever loaded); a `style_index_list` is 1
to 256 palette style indexes from 0 to 4,095 or `[first, last]` ranges, stored as the native
comma list.
Parameters still carry `value` and `keyframes`; their removal waits for the next protocol
version. A call to `fx.catalog` without `types` returns summary entries (type, origin, `hidden`,
`parameter_count`, `replay_class`, `seed_parameters`, `parameters_listed: false`), 64 a page
(`limit` up to 64, `offset`), with `next_offset` null on the last page; `types` (up to 64 type
names, not combined with `offset` or `limit`) returns those entries in full: ports, authoring
operations, every parameter and the profile's rules. `fx.parameter.get` returns 64 parameters a page by default (`limit` up to
512, `offset`), with `next_offset` null on the last page. There is no live editor connection or undo history in this profile.

A linear gradient's start and end points must be equal or at least 0.001 apart at
every frame, keys included. A violation fails with `PARAMETER_CONSTRAINT`, naming
the constraint, effect, parameters and frame. Before a render starts,
`render.preview` and `render.submit` scale each extent parameter by the largest
render scale its effect can receive at each requested frame: the output size over
the camera size, the camera placement and the placement of every column upstream.
A job whose padding would pass the parameter's `max_px` (1024 pixels for most) fails
with `fx_preflight_failed` and details `{reason, fx_id, parameter, frame, extent_px,
max_px}`; erode/dilate also refuses a placement that would reach it mirrored or singular
within its 0.001 isotropic tolerance (`positive_determinant`); an ordinary flip renders.
A render job that is still running ten minutes after submission is stopped as
cancellation would stop it and ends with status `deadline_exceeded`: its writers are
closed, it publishes no artifacts, and the worker keeps serving. A job stops between
frames and tiles, so the status can read `cancellation_requested` for a while first.
Render jobs report `fx_provenance`: the type, native version, replay class and seeds
of every effect the output renders. `fx.graph` reports `REQUIRED_INPUT_MISSING` while
backlit has no Light, light wrap no Background or local blur no Reference input.

`fx.recipe.list`, in the `fx-finishing` toolset, returns static recipes in the categories
of the FX recipes (light wrap, backlit rim light, exposure grade, cross dissolve, iris
wipe; cel edge boil and watercolour wash in `cel_finishing`; comic speed lines and halftone
print in `stylization`) and `shot` (dolly shot assembly), `rig` (pendulum rig), `delivery` (frame
sequence delivery), `background` (spectrum backdrop), `color` (palette recolor, which
names a Toonz level column in `required_sources`) and `titles` (title card, timecode
burn-in). A recipe lists its brief, its required effect types and whether they
are available, its `required_capabilities` (the tools its steps call, their toolsets and
the grants they need: compare them with `automation.capabilities`, since the list does not
know your session), its inputs with defaults, preconditions, ownership (what it creates and
edits), steps as ordinary tool calls, controls, seeds (each seeded effect's seed: the
input that sets it, its default, and the step and parameter it sets) and frame units, deliverables each
labelled `editable`, `approximated` or `baked`, checks, a `review` and `limits`, what it
does not do. An argument whose whole value is `${input.<name>}` or `${steps.<id>.<path>}`
(dotted field names and array indexes) takes that JSON value; a step with `poll` is
repeated until its field is terminal. Supply `expected_revision` and `operation_id`
wherever a tool asks for them. A recipe never runs on the worker: run its steps yourself,
so a recipe that stops halfway leaves identifiable committed operations. A review of kind
`preview` names the render and the steps that read it: do not report the recipe done until
you have run them and looked at the image; the worker cannot see what you read. The
delivery recipe stops at rendered frames held as job artifacts, because nothing publishes
them to a project or shared folder yet.

Every file an effect reads enters the document through `resource.import`, also in the
`fx-finishing` toolset: a `lut` (`.cube` or `.3dl`, 3D only, at most 8 MiB), an
`exr_sequence` (one `.exr`, or a name with one run of `#` plus `first_frame` and
`last_frame`, at most 240 frames of 256 MiB and 2 GiB in all), a `particle_cache` (a package
folder holding its cache.otpc manifest and its `frames` and `assets` folders, at most 2 GiB) or a
`reference_image` (PNG, JPEG, TIFF or EXR, at most 64 MiB and 16 megapixels). Name it by its
absolute path in the workspace or an input root, spelled as stored: a relative path, a `.` or
repeated separator, a case variant (`path_denied`, reason `alias`), `..` (`invalid_path`) or a
symbolic link in any component (`path_denied`, reason `link`) is refused. The worker copies
the bytes once into a read-only, content-addressed store in the workspace
(`.groundzero-resources`), hashes them, and parses its copy in a helper process under the
parse bounds: a damaged or out-of-profile file is `invalid_asset` (`details.cause` `rejected`,
`crashed`, `timeout` or `memory`) or `resource_limit` (`out_of_bounds`), and the worker keeps
serving. The same bytes, kind and name return the existing row unchanged; the same bytes or
the same name otherwise is `name_conflict`. A document holds at most 64 resources and 4 GiB.
`resource.list` pages the rows (`resource_id`, kind, name, SHA-256, bytes, frames, the
effects using each, `status`); `detail: "full"` with a `resource_id` adds what the helper read
(EXR parts, layers, channels with pixel type and sampling, deep parts; LUT format, mesh and
domain; particle cache frames each `ok` or `missing_attribute`, motion and baked appearance;
image size), and `verify: true` re-hashes the store copies (`ok`, `changed`, `missing`).
`resource.remove` refuses a resource an effect uses (`in_use`). A store entry is kept only
while something holds it: an open document of any live worker of the workspace (each worker
lists its documents' entries in `.groundzero-resources/.holds/<worker instance>`; the file of a
worker that has died holds nothing and is removed) or a render, export or particle job folder
whose snapshot manifest (`renders/<job>/snapshot/manifest.json`) names it with location `store`
(a finished job keeps its manifest, and so its hold, until `job.discard` or the end of its
worker). Nothing else keeps an entry, and no caller removes one: `resource.remove`,
`scene.discard` of a document that listed resources, `job.discard`, a render or particle job
that ends without keeping its folder, and every worker start retire the entries nothing holds.
A sweep takes an exclusive lock on `.groundzero-resources/.lock`, renames each unheld entry to
`.retired-<entry>-<uuid>`, releases the lock and then removes the renamed folders; a worker
that dies in between leaves folders the next sweep removes, never a half-removed entry under
its own name. An import or package open pins its entries under the same lock before it
publishes or reads them, so a sweep never retires what another worker just admitted.
`resource.list` and `scene.summary` read only the document's own registry, never the store.
A saved package carries every resource under `resources/` with its hashes in the manifest;
reopening it hashes each file again (`invalid_package` with `resource_id`, `file` and `cause` `changed` or `missing`
otherwise), and the scene file's paths are never trusted: effects are pointed at the
worker's own verified store copy. Before every render job and preview the files of each
resource an effect reads are checked again; a changed one fails the render as
`fx_preflight_failed`, reason `dependency_changed`, before any job exists.

Three colour effects read resources. `STD_lut3DBakeFx` applies a 3D LUT (`lutFile`) to its
Source; `STD_openExrAovFx` is a generator showing an EXR pass or layer (`exrFile`, frame +
`frameOffset` of a sequence; `interpretation` 0 scene-linear colour, 1 raw data such as normals
or depth); `STD_referenceColorMatchFx` matches its Source to a reference with a `profile`.
A file parameter takes `{"resource_id": ...}` of a resource of the document and of its kind
(`lut`, `exr_sequence`); a path is `UNSUPPORTED_PARAMETER`, another kind `INVALID_PARAMS`, and
`fx.parameter.get` reads back `{resource_id}`. The AOV's `part`, `layer`, `channel`,
`redChannel` to `alphaChannel` and `slot1Layer` to `slot4Layer` must name what
`resource.list` `detail: "full"` lists for that resource; a deep part or a subsampled channel is
refused (`PARAMETER_CONSTRAINT` `exr_selection_in_resource`), and a frame the sequence lacks
fails the render preflight (`fx_preflight_failed`, reason `resource_frame_missing`). Three
avoidable conversions guard colour: `hdr_source_quantized` (an AOV in an 8 or 16-bit pipeline),
`raw_data_as_display` (raw data reaching a PNG or MP4) and `lut_sdr_clip` (a LUT in a float
pipeline clips what exceeds 1); each refuses the render until listed in `accept_conversions`.
`effective.color.output.display_lut` is always `never_applied`: no render applies the editor's
display LUT. An AOV's `fx_provenance` row adds its interpretation, output mode, resource and
the resource frames the range reads. `color.match.analyze` builds a `profile` from a source and
a reference sample, each a `reference_image` resource or `{job_id, frame}` of a completed PNG
render job of the document, with an optional `mask_resource_id` and normalized `crop`; the
helper decodes each sample, scales it to the native 1024 x 1024 bound (`scaled`) and returns
both statistics and the sample digests the profile carries. A profile is a plain value: the
samples are not render dependencies. The three effects are not live (`type_not_live`).

A particle node can be baked into a cache that renders from any frame (the `fx-finishing`
toolset). `particles.bake.submit` (job kind `particle_bake`, no document change) records an
admitted `STD_particlesFx` node over at most 120 whole frames at the camera's size in pixels, the
`width` and `height` you give, from a private snapshot of the document: the node must pass the
render preflight of its row, and every frame is a cold replay, so their order does not matter.
With no `bounds` the bake captures the camera frame and keeps every sprite. `bounds` (`x0`, `y0`,
`x1`, `y1`, all four, in the camera's pixels at that width and height, origin at the camera's
centre, y up; the camera frame is `-width/2, -height/2, width/2, height/2`) makes it capture that
rectangle instead and keep only the sprites whose box overlaps it and the particles whose
position lies in it (or that have such a sprite). A rectangle may lie partly or wholly outside
the camera frame: one no particle reaches gives a valid cache that draws nothing, and the job
says so (the `draws` count of its `particle_cache` is 0). Each of the four is within 1,000,000
pixels of the centre, `x1 > x0` and `y1 > y0` (`INVALID_PARAMS`, reason `not_positive`), and the
rectangle is at most 16384 pixels a side and 512 MiB of raster (`RESOURCE_LIMIT`). The job
record and result
carry `framing` (`camera` or `custom`) and `bounds`, the package's manifest carries them as
`captureFraming` and `captureBounds`, each baked frame's pixel domain is the rectangle's origin
and rounded-up size, and `resource.list` detail `full` shows them as `capture`. A node whose
column has multiplane depth effects takes no bounds: the job fails `bounds_unsupported`. The
package is written whole into the job's own directory and published atomically; a canceled or
failed job leaves none. The job is a render-lane job (one at a time: `render_busy`) that runs on a
thread of its own from a private snapshot of the document, so the worker keeps answering every
request while it works; `job.cancel` is honoured between frames. `job.result` pages the package's files and the job records the source
digest: the SHA-256 of the node's type, version, parameters and keys and its Texture1 column
(each exposed drawing's level and frame, and the column's placement). `particles.cache.replace`
takes a completed bake of this document whose digest still matches (`INVALID_PARAMS`, reason
`source_changed`, otherwise) or a `particle_cache` resource, admits the package into the resource
store, and in one revision creates a `STD_particleCacheFx` generator column with the node's
placement and exposure, writes its `cacheFile` (a `resource_ref`), mapping and start frame,
connects the node's artwork to its Artwork1 port, rewires every consumer and Xsheet terminal link
of the node to the cache and disables the node, which stays in the document. A cache is
stateless: every frame renders the same in a preview, in any job and after a reopen. While the
disabled node's digest differs from the one the cache was baked from, `fx.graph` reports
`PARTICLE_CACHE_STALE` on the cache and every render is refused (`fx_preflight_failed`, reason
`cache_stale`, with `fx_id`, `source_fx_id`, `baked_digest` and `current_digest`): bake and replace
again, or remove the cache. `resource.list` detail `full` shows the cache's frames (`ok`,
`missing_attribute`), motion, baked appearance and `source`. `particles.cache.export` (job kind
`particle_export`) writes a cache resource in a format the installed Partio writers write (`bgeo`,
`geo`, `pdb`, `ptc`, `prt`, `pda`, `pdc`, `bin`, `rib`; `unsupported_format` otherwise) into the
job's own directory; a write that would lose attributes fails the job with
`lossy_write_not_allowed` unless `allow_lossy` is true, and RenderMan points always need it.
`delivery.publish` publishes the export's files (role `particles`) like a render's.

The SeExpr generator and colour effects (`STD_seexprGeneratorFx`, `STD_seexprColorFx`) are
procedures: effect class `procedure`, admitted in an editable document when their program
validates under procedure policy 1, and not live. A program is a JSON document the effect stores
as `seexprDocument` (a private parameter: only `fx.seexpr.apply` writes it). Policy 1 runs the
interpreter only (`backend: llvm` is `UNAVAILABLE_BACKEND`), takes the 99 builtins of the pinned
function registry plus `animCurve`, `sample_rgb` and `sample_alpha` (the worker hashes its live
registry, each function with its fewest and most arguments, at first use, so a function that
changes its arity is a changed registry too; a changed registry answers `UNAVAILABLE_BACKEND` with
`details.cause: "registry_changed"` and admits no SeExpr effect: `fx.create` of either type
answers `UNAVAILABLE_FX` with the same cause, as does `scene.open` of a package that holds one,
and `fx.catalog` and `fx.recipe.list` report the types unavailable), refuses `printf` (`sprintf` is
allowed), and bounds the document to 256 KiB, a channel's source to 64 KiB, 128 active and 512
stored controls, and a string control that names a file or a directory is refused. `width` and
`height` are 1 to 4096, `fps` 1 to 240, `samplingRadius` 0 to 256 and `seed` an integer with
constant keys (replay class `seeded_stateless`). `fx.seexpr.inspect` returns the stored program
whole with its SHA-256, version, backend, the registry hash, the active and archived controls,
the limits and the builtins by family, on a read-only scene too (`read_only_render:
"blocked_external_code"`: a read-only scene's SeExpr effect blocks renders as external code until
it is imported, and the import keeps the effect when its program validates; a program of a
version, engine or function policy the worker cannot run is kept as written too, shown with
`evaluable: false`, refused by render preflight (`fx_preflight_failed`, `details.reason:
"program_unsupported_version"`) and replaced by applying a program policy 1 runs).
`fx.seexpr.validate` runs exactly apply's checks without storing anything and may evaluate the
draft at up to 64 frames with u = v = 0.5 and no source pixels; a draft that fails is `valid:
false` with positioned diagnostics (field, begin, end, line, column). `fx.seexpr.apply` checks
`expected_source_sha256` (`DOCUMENT_CHANGED`), then the policy (`INVALID_DOCUMENT`,
`RESOURCE_LIMIT`, `UNSUPPORTED_DOCUMENT_VERSION`, `UNAVAILABLE_BACKEND`) before any change, sets
the program once as one revision, and validates what the effect holds (a failure then is
`partially_applied`). A control keeps its id and type: a changed type needs a new id and the old
control goes to `archive` with its keys. Colour controls take `[r, g, b]` as three doubles
(kind `seexpr_rgb`, never scaled by 255), string controls are part of the program (kind
`seexpr_string`, changed only by apply), a curve's stops increase strictly with linear keys
(`PARAMETER_CONSTRAINT`, `seexpr_curve_stops`). `fx.duplicate` rebuilds the controls with the
effect's own clone, and a macro takes no SeExpr effect. A render gives every SeExpr effect a
budget of 2000 steps for each output pixel and channel program; a frame that spends it, gives a
nonfinite colour, samples beyond the radius or holds a program that no longer compiles ends the
job as `expression_failed` (the failure's `details` hold `fx_id`, `channel` rgb, alpha or document,
`cause` budget, frame_budget, nonfinite, sample_radius, compile or unsupported_document,
`frame`, `message`), read from the failure's kind and never from message text. The render's
`fx_provenance` row adds `document_sha256` and `function_policy`. The recipe
`procedural-texture` adds a generator with a seeded noise program.

`cast.list`, `cast.usage`, `scene.dependencies`, and `scene.validate` read the
current detached document. Supply its `document_id` and latest `expected_revision`
on every page, with optional `offset` and `limit`; every paged read returns a null
`next_offset` (`next_index` for `rig.inspect`) on its last page. Check `traversal_complete` and
`reasons`: paging an incomplete result cannot finish the omitted traversal or
establish that omitted artwork is unused. Reads inspect at most 100,000 root-sheet
cells and retain at most 4096 records; each response is limited to one MiB.
Dependency reads inspect authorized file metadata without loading images or
expanding sequences, sidecars, or nested sheets. A dependency's `availability` is
`present` (with `size_bytes`), `missing`, `unreadable` (the file exists but cannot
be opened for reading, or a folder on its path denies access; no size is
reported), `forbidden`, `unsupported`, `not_checked`, `unresolved` or `unsaved`. Linked Library origins are outside
this profile. These checks do not certify package or render compatibility.

`fx.macro.create` groups 2–64 connected over, blur, or glow effects into a native
macro. Members must be top-level effects with one output root and no non-root
consumers or terminal links outside the selection. Generators, nested macros,
and linked parameter groups are rejected. Creation retires the selected handles;
`fx.macro.expand` returns fresh handles for the members. Exact retries retain the
original mappings, including after those handles retire.

`fx.graph` reports macro members and exposed input mappings. Connect, disconnect,
and terminal operations can edit the macro boundary; expand before editing member
parameters, names, enable state, presets, or deleting the macro. A macro exposes
at most 128 inputs, and its container and members count toward the 4096-node graph
limit. Scene packages and render snapshots verify member parameter state and
boundary connections through native save/reopen before publication.

An effect created without a `name` gets the editor's default name and saved id: the effect's
name from the FX string table shipped with this build (`stuff/config/current.txt`), without
spaces or punctuation, and a two-digit count (`Glow01`, `ErodeDilate01`, `ColorCard02`). The
worker never reads the table from the user's settings folder, so an editor whose installed
table is older or edited may name new effects differently. Scenes saved by earlier workers,
whose effects are named after their type (`STDglowFx01`), open unchanged.

The other defaults a tool leaves unsaid are the editor's too, so a scene made by tools reads like
one made by hand. An output node (`fx.create type: "output"`) saves an empty fx id and number id
(the editor's Create Output; the effects above get their ids from the table). A group made
without a `name` is `Group <n>` from the schematic's own counter, which keeps rising after an
ungroup (a group's number is not reused) and is raised past the numbers a loaded scene already
uses. The new column of `intake.import` is unnamed, which the sheet shows as `Col<n>` (`column.create`
takes the caller's name), and the cell tools keep a column's name whatever the editor's Link
Column Name with Level preference says; the editor leaves that preference off. A new vector or
Toonz raster level (`level.create`) takes the default palette of its type that the editor would
load (the project's `palettes/Toonz_Vector_Palette.tpl` or `Toonz_Raster_Palette.tpl`, else the
studio's Default Palettes, else a bare palette of `color_0`, `color_1` on a page named `colors`)
and the palette is named after the level. Pegbars, cameras, motion paths, macros, styles and
levels have no default: their tools take the name.

Every FX write (`fx.create`, `fx.delete`, `fx.connect`, `fx.disconnect`, `fx.terminal.set`,
`fx.output.select`, `fx.parameter.set`, `fx.parameter.set_key`, `fx.rename`, `fx.enabled.set`,
`fx.duplicate`, `fx.preset.apply`, `fx.macro.*`, the `fx-graph` tools, and the animation key
writes that can address an effect channel: `animation.set_keys`, `delete_keys`, `move_keys`,
`duplicate_keys`, `insert_breakdown`, `retime_curve` and `copy_curve`) returns
`graph_delta`: `null` when the call changed nothing and kept the revision, otherwise what its
step changed in the top sheet's graph, from the worker's own before-and-after snapshots
rather than from the tool's description of itself. Entries are `current_output`, `node`
(`created`, `removed` or `changed` with `aspects` and `parameters_changed`), `edge`,
`terminal`, `linked_group` and `group`, each with `cause` `requested` (named by the call) or
`implicit` (for example the terminal link `fx.delete` clears or `fx.macro.create` moves); at
most 512, with `truncated` and `total_entries`. An exact retry returns the recorded delta.
`fx.graph.delta {document_id, from_revision}` returns the net change from that revision to
the current one, paged with `offset`, `limit` (≤512) and `expected_revision`; an effect
created and removed inside the range is listed as `transient`. The worker keeps the last
1024 steps and 2 MiB per document (`fx.graph`'s `delta_window` says how far back); older
revisions, sub-sheets and one step over 256 KiB answer `delta_unavailable` with the reason,
and `fx.graph` stays the fallback. Every result names `evidence_kind: "structural"`: a delta
says what changed in the graph, not what a render looks like.

`fx.graph` lists effects in creation order, 64 a page by default (`limit` up to 512, page
at most 1 MiB): repeat with `offset` set to `next_offset` and `expected_revision` set to the
first page's `revision` until `next_offset` is null; a changed document answers
`stale_revision`. Each page reports `total_effects`, `node_count` and `limits`. Effects
carry `position` (`null` when the editor places the node itself), `group_ids` (innermost
first), `linked_group_id` and `edit_constraints` (`locked_column`, `outside_profile`), and
the page lists the `groups` (id, name, members, member count, enclosing group) and
`linked_groups` that have a member on it. The `fx-graph`
toolset edits the schematic: `fx.group.create` makes a new outermost group of 2–512 effects
(a macro brings its members) with the editor's default name `Group <n>`, refusing
duplicates, the Xsheet node and outputs, a selection that would split an existing group
(`invalid_group` with `reason`), stacks deeper than 16 and more than 1024 groups;
`fx.group.remove` ungroups and `fx.group.rename` renames one group everywhere it is
carried; `fx.layout.set` sets up to 256 positions within ±1,000,000, or `null` to unplace,
keeping six significant digits as the scene file does. None of them changes a connection or
a render. Packages record positions, group stacks and names, parameter links and grown port
groups with the macro fingerprint, so `scene.save_copy` and `scene.open` refuse a scene that
would not read back the same. A grouped
effect cannot join a macro (`INVALID_MACRO`, `reason: grouped_member`); `fx.rename` also
renames a macro, and a new macro takes its root's position.

`fx.link.add {fx_id, linked_to_fx_id}` links an effect's parameters to another effect of the
same type, version and parameters, as the editor's linked effects: it takes that group's
values and keys (`overwritten_parameters` names the ones that differed), keeps its own
connections, name and placement, and refuses an effect already in another group
(`already_linked`), a different type (`link_incompatible`), the Xsheet node, outputs, macros
and level columns (`unsupported_link`) and groups over 64. Every parameter edit of a member
(`fx.parameter.set`, `fx.parameter.set_key`, `fx.preset.apply`, and the animation key writes
on an effect channel) then changes them all, is
refused when any member's column is locked, and reports `affected_fx_ids` and
`linked_group_id`. `fx.link.remove` gives one member its own copy with equal values;
deleting a member unlinks it first; `fx.duplicate` always makes an independent copy. Links
survive save and reopen. A parameter whose curve the editor locked refuses every write with
`locked` (`reason: curve_locked`, naming the channel).

Over, multiply, screen and blend have a dynamic `Source` port group (catalog and graph
`port_groups`: prefix, minimum 2, maximum 64; each port names its `group` and position).
`fx.port_group.set {fx_id, group, sources}` sets its sources in order, index 0 being the
first port, the top of an over's stack; the group takes the editor's form, one empty port
after the sources and at least the minimum, adding ports named `Source<n>` and removing
them from the end. `fx.connect` to a port the group no longer has is `UNKNOWN_PORT` with
`port_group` and `use: fx.port_group.set`. A grown group copies into macros and reopens in
order.

PNG inputs support up to 8 bits per channel, 8192 pixels per axis, and 16,777,216
pixels per image. Vector drawings are limited to 4096 strokes and 32768 control
points, with coordinates within ±32768 and radii up to 255 native units. Palettes
support up to 4096 unlinked styles of the `styles-v1` profile, without reference images
or studio palette links. Style names cannot contain NUL or start with `|`. Palette keyframes
use frames 0–65535 for vector levels and 0–999999 for Toonz raster levels. Consult
the running catalog for the remaining operation-specific bounds.

The `styles` toolset animates palette styles. `palette.style.sample` evaluates up to 64 styles
at up to 256 zero-based palette frames (4096 pairs) without changing the palette: each sample
has the value, whether the frame is a key, and the segment in use between two keys (null on a
key and outside the keys). Keys name their timing by effect, `linear`, `hold`, `slow_start`
(t²), `slow_end` (t(2−t)) or `slow_both` (t²(3−2t)), and their color space, `palette_rgb` or
`linear_light`; `palette.inspect` reports them the same way, with each key's `value` and each
style's `animated` and `static_value` (null while it has keys). `palette.keys.set` adds or
changes up to 256 keys of one solid or gradient style: a new key needs `value` (a color, or
`sample_at_frame` of the animation before the edit), `timing` and `color_space`, an existing
key keeps what the request omits, and identical keys keep the revision. `palette.keys.delete`
removes keys; removing the last one requires `when_last_key_removed`, the value of one deleted
key or an explicit value, because the native command would keep whatever the palette's current
frame evaluated. `palette.keys.retime` moves keys at once (swaps allowed; a destination held by
a key that stays is `already_exists`). `palette.keys.copy` copies keys between styles of one
kind in the document with a `frame_offset` and a mode (`merge_reject_conflicts`,
`merge_replace_conflicts`, `replace_all`); copies keep the target's name. Linked studio palette
styles and styles other than solid and gradient are `unsupported_style`; a frame that is no key is
`missing_key`. `palette.style.sample` also runs on read-only documents in their scene host.

`palette.create_style` and `palette.style.replace_type` make linear and radial gradient styles
(kind `linear_gradient`, `radial_gradient`) in vector level palettes; `palette.style.set_params`
leaves them to `palette.gradient.set`, and `palette.studio.load` refuses a studio palette's
gradient styles (`unsupported_style`, reason `not_solid`). Linear and radial gradient styles are
values with both colors (`main_color`, `point_color`)
and four named native parameters: linear `angle_deg` (−180..180), `x_percent`, `y_percent`
(−100..100, percent of half the region box) and `size` (1..500 drawing units); radial
`x_percent`, `y_percent`, `radius_percent` (percent of half the longer box side) and
`smooth_percent` (0.01..100). Key values, samples and `palette.inspect` use the same form, and
gradient values in `palette.keys.set` and `palette.keys.delete` need `param_policy:
"native_roundtrip"` and `max_param_error`. `palette.gradient.set` edits a gradient for every
user of the style (`style_scope: "all_users_of_style"`), either as native parameters
(`space: native_linear`/`native_radial`) or as handle positions, `center` then `head` or `tail`
(linear) or `outer` and `inner` (radial), in the box of the region a `vector.regions` handle
names (`region_handles_linear`/`region_handles_radial`); an animated style needs a `key`
target. Out-of-range results are `invalid_params` with the parameter and its range, never
clamped, and a box without extent along a needed axis is `unsupported_geometry` with
`cause: degenerate_region_bounds`. Values are stored as a vector level stores them (16.16 fixed
point, truncated toward zero), and a larger change than `max_param_error` is refused. The result has the
stored value, the region box with the resulting handles, the regions of that drawing using the
style, and `level_usage`: `not_computed`, or the totals of the `usage_job_id` style_usage
analysis, which must be complete, of this level and of the expected revision (`stale_target`
otherwise). `vector.region.isolate_style` (a vector drawing write, so in the `vector` toolset)
gives the region a `vector.regions` handle names its own copy of its style with an explicit
`name`, `page_index` and `animation` (`copy` the keys or `appearance_only`); it returns both
style ids, the region counts before and after, and the vector plan (`dry_run`, `plan_digest`, `accept_losses` as for `vector.edit`).

The `intake` toolset brings images in with every choice stated. Sources come from one
directory in a granted root (`source_directory`): either `file_names` (1 to 4096 plain
names, drawings 1, 2, 3 … in that order) or a numbered sequence `<prefix>.<digits>.<ext>`
(`sequence_prefix`, `sequence_extension`; drawing numbers are the frame numbers, 1 to
999999, one padding width per sequence). All files of one level share one format and size.

Admitted formats: PNG with 1 to 16 bits per sample, uncompressed TIFF (8 or 16 bits, one
page, chunky, not CMYK), baseline or progressive JPEG (8-bit, grey or colour), BMP and
TGA. 8-bit PNG is decoded by the worker; every other admitted file is decoded by the
native reader in a short-lived contained helper (10 s, 1 GiB), which hands back 8-bit
premultiplied pixels. Everything else is refused by name with `unsupported_format`
(compressed or multi-page TIFF with the reason `tiff_compression` or `multi_page`),
32-bit samples with `unsupported_precision`. A header that disagrees with its file is
`invalid_asset`: pixel rows missing from an uncompressed BMP, TGA or TIFF
(`truncated_pixels`), a JPEG without its end marker (`truncated_data`), or a decoded size
that differs from the header (`header_mismatch`). The native JPEG reader ignores libjpeg's
warnings, so the helper first decodes each JPEG again with the application's turbojpeg,
stopping at the first warning: a damaged entropy stream ("Corrupt JPEG data", "Premature
end of data segment") is refused as `invalid_asset` with the reason `corrupt_data`.

- `intake.preflight` reads headers, decodes no pixels and changes nothing. Each file
  row gives its format from the file's signature (PNG, JPEG, TIFF, GIF, BMP, WebP, PSD,
  OpenEXR, SVG, MP4 and others by name), size, sample depth, pixel format, alpha
  (`channel`, `transparency_chunk` or `none`), DPI (`pHYs`, TIFF resolution, JFIF density,
  BMP pixels per metre), colour metadata (`gamma`, `srgb`, `icc_profile`: reported, never
  applied) and a `status`: `supported` or the code an import would answer. The report
  adds the sequence's first and last frame, gaps and repeated numbers, a summary (uniform
  size and DPI, alpha count), the frame-rate handling (images carry no rate; one source
  frame is one row at the scene's rate), the destination name's collision, whether a link
  is possible, `execution` (`inline` or `job`), the blockers and a `plan_digest`. Rows are
  paged with `offset` and `limit` (default 64). A PSD row also carries `psd`: its layer
  table, read by the contained decoder from a private copy (at most eight PSD files a call;
  the others say `reason: probe_limit`), with each layer's `id`, `name`, bounds (`left`,
  `top`, `width`, `height`), `opacity` (0 to 255) and `visible`, topmost first and at most
  256, as the editor's Reference panel lists them. A PSD the decoder cannot read is
  `invalid_asset`. `psd_layer` is checked against the table: a layer the file lacks is a
  blocker `psd_layer_missing`, and `psd_layer` with a file that is not a PSD is
  `psd_layer_not_psd`.
- `intake.import` makes one RGBA8 level. Every choice the editor asks in a dialog is an
  argument: `storage` (`copy` writes a byte-identical private copy of each file and
  returns the manifest of copies with their SHA-256; `link` copies nothing and keeps the
  level's native path on the source sequence, for sequences only), `on_existing`
  (`refuse`, or `reuse_identical`, which returns the existing level with
  `outcome: reused` and no revision change when its recorded sources have the same
  SHA-256, and `name_conflict` listing the differences otherwise), `dpi_policy` (`source`,
  which needs one density in every file, or `value` with `dpi`), `on_gap` (`refuse` by
  default, `hold` or `blank` for missing frames) and `exposure` (`none`, or `new_column`
  from `start_frame`; the new column keeps the editor's default name, as after the
  editor's own Load). Each drawing row names its `decoder` and its `conversion` steps:
  `depth_16_to_8_rounded`, `expanded_to_rgba8`, `opaque_alpha_added`, `lossy_source`,
  `fourth_byte_ignored` (32-bit BMP), `straight_alpha_premultiplied` (TGA and 16-bit TIFF,
  whose native readers return straight alpha), and reports what the source was:
  `source_format` (`container`, `pixel_format`, `bit_depth`), `frames_in_source` and
  `frame_selected` (always 1 and 0: multi-page files are refused with reason
  `multi_page`), and `palette_mapping`, null or `{kind: "expanded_to_rgba8", entries,
  transparent_entries}` for an indexed PNG, BMP, TIFF or TGA (records saved by older
  builds lack these four fields). PLI, TLV, TPL, TZP and TZL files are refused with
  `unsupported_format`, reason `palette_bearing_source` and `owner_tool:
  "scene.import_editable"`, which imports a scene holding them with its palettes.
  Passing the preflight's `plan_digest`
  refuses the import with `source_changed` when a file changed since. Nothing is ever
  overwritten.
- A PSD (8 or 16 bit greyscale or RGB; CMYK, indexed, bitmap and 32-bit files and the large
  document format are `unsupported_format` with reason `psd_color_mode`, `psd_depth` or
  `psb_large_document`) imports through the contained decoder, always as a job, and shows
  its merged image, or with `psd_layer` the layer of that id as the layer is drawn on the
  canvas, transparent elsewhere. A layer's own opacity, visibility and blend mode are
  reported by the preflight and not applied. The private copy is the decoded PNG, not the
  PSD, so a package carries pixels and no PSD parser is needed to reopen it; the record keeps
  the PSD's size and SHA-256 as the source's, and `psd_layer`. A PSD has no density, so
  `dpi_policy` is `value`. `straight_alpha_premultiplied` and, for a layer,
  `psd_layer_on_canvas` join the conversion steps. `on_existing: reuse_identical` treats a
  different `psd_layer` as a difference, and `intake.refresh` decodes the same layer again.
  `storage: link` is refused for a PSD (`psd_requires_copy`).
- `exposure: reference_column` makes the level's column a reference: native preview off,
  camera stand on, so it shows in the viewer and never renders. It needs `reference_opacity`
  (0 to 255, the native camera-stand opacity byte) and `frame_count` (1 to 100,000 frames
  from `start_frame`) and refuses them otherwise; the column shows the first member (the
  lowest drawing number) over the span, and `storage: link` is refused
  (`reference_requires_copy`) so a package always carries the copies. The result's
  `exposure` gives `kind`, `opacity`, `preview_visible` and `camstand_visible`. Which member
  shows, the span, opacity, lock, viewer visibility and placement are the ordinary
  `cells.*`, `column.update` and `object.*` tools; `reference.list` reads them back. Text,
  layout and groups of a board stay in PureRef; the pan, zoom, rotation and flip of the
  editor's Reference panel are live session state (`live.session.get` and
  `live.session.set`, `reference_panel`), not reachable from the detached worker.
- `source_kind: pureref_snapshot` reads a folder the editor's PureRef import saved:
  `source_directory` holds `manifest.json` (version 1, at most 16 MiB; `generation` named
  `import-<letters or digits>`, `includeImages`, and `items` of 1 to 4096 `{file, label}`
  with the board `overview.png` first and PNG files directly under `images/`) beside the
  generation folder it names. The reader is strict: an unsafe member path, a repeated
  member, a missing overview or a label with control characters is `invalid_asset` with a
  `reason`; another version is `unsupported_format`; a manifest that still differs after
  two readings and one retry is `revision_conflict` (`manifest_moving`). Members are
  numbered from 1 in manifest order and keep the sizes they were exported at (the one-size
  rule of other imports does not apply); each label and export name goes into the level's
  intake record (`source_kind`, `snapshot`: `generation`, `include_images`,
  `manifest_sha256`). PureRef is never started and no `.pur` file is read.
- `intake.refresh` (`level_id`, `removed_policy` `keep` or `drop`, optional
  `expected_source_digest` from `intake.preflight` with the level's name) re-reads the
  source a copy-storage record names. A member whose size and modified time match the
  record is not read; the others are hashed, and a changed one replaces its drawing, a new
  one is added (sequence members keep their frame number, others take the next free one).
  Members the source no longer lists are dropped under `drop` unless a sheet still exposes
  the drawing (`kept`, reason `in_use`; `policy_keep` under `keep`). Every changed or added
  copy is staged first (at most 64, 8 decoded by the helper, 64 megapixels); then the
  level's files move to a new private store path and the drawings change as one document
  change, so a failure before it leaves the document and its files as they were. An absent
  source folder is `not_found` and changes nothing; a level that links its source is
  `invalid_params` (`storage_link`). The result lists `members_changed`, `added`,
  `removed`, `kept` and the `source_digest`; a refresh that finds nothing to change is
  `outcome: unchanged` and keeps the revision. The live twin has no refresh.
- Up to 64 8-bit PNG files and 64 megapixels import in the call. Anything longer, and
  every helper-decoded format, returns `outcome: job_started` with the job record: a job
  of kind `intake_import` on the analysis lane (`analysis_busy` while another runs),
  up to 4096 files within the document's limits and 512 MiB of private copies. It decodes
  one file per slice off the application thread, publishes its record after each one
  (`progress.unit: files`) and cancels promptly. At its end it applies the import as one
  change of the document, which advances the revision by one, and only if the document is
  still at the submitted revision; otherwise it fails with `revision_changed`. A canceled
  or failed job leaves no level, copy or staging folder. `job.result` pages the drawing
  rows (`copy_name` included) and returns the import result as `summary`.
- `intake.provenance` reads a level's import record (with `source_kind` and a
  snapshot's `snapshot` facts, each member's `label`): storage, source directory, each
  drawing's source name, size, SHA-256, decoder and conversion, and whether each source
  still has the size and modification time it had (`unchanged`, `modified`, `missing`,
  `unreachable`). `relinked_from` and `made_local` are null, or the record `cast.level.relink`
  and `cast.level.make_local` keep. The drawings are decoded at import, so a later change of a
  source never changes the document. Records travel with `scene.save_copy` (manifest key `intake`) and
  come back with `scene.open`, where `level_path` reads `package`.

`vector.export_svg` writes one vector drawing to a new `.svg` path through the native
writer, as filled outlines or centerline strokes (`stroke_mode`). Only the verified
subset is exported: solid styles and strokes without an opacity envelope; anything
else is refused with `unsupported_content` before a file is written. The file is read
back and its path count checked against the drawing. The result's `verified_subset`
lists the losses: coordinates rounded to 0.1 units, zero-thickness strokes omitted,
and averaged thickness in centerline mode.

The `vector` toolset (`--toolsets vector`) holds every vector drawing write:
`vector.edit`, `vector.transform`, `vector.fill`, `vector.text.create`,
`vector.opacity.set`, `vector.opacity.profile.set`, the group and order writes
(`vector.group.create`, `vector.group.remove`, `vector.order.move`) and the W5
additions below. `core` holds no drawing writes; it keeps the vector reads
(`vector.inspect`, `vector.structure`, `vector.select`, `vector.opacity.inspect`) and
`vector.export_svg`.

Every vector write publishes the drawing exactly as its saved PLI file reopens: the
result passes through the native PLI writer and reader until a round trip changes
nothing, so coordinates and radii are those the file keeps (positions in steps of
1/16384, radii in 255 steps of each stroke's largest radius). `drawing.inspect`
returns `content_digest`, the canonical drawing digest (strokes, outline options,
opacity, groups and regions of vector drawings; size, savebox and pixels of raster
drawings, and the DPI of Toonz raster drawings, whose file keeps it per drawing), and
for vector drawings `gap_tolerance_centi`. Raster drawings are saved and reopened with
exactly the pixels the document holds, semi-transparent ones included. A saved package
records each drawing's digest and `scene.open` refuses a package whose drawing reads
back differently (`invalid_package`, `details.section: drawings`).

`vector.edit` returns its plan with every call: regions restyled, lost and created,
derived art-role changes, strokes hidden or revealed in renders, strokes newly covered
by a painted region drawn above them, and the plan's `unrequested` list, the kinds of
consequence the edit did not ask for (`painted_region_lost`,
`painted_region_restyled`, `stroke_hidden`, `stroke_revealed`, `role_shift`,
`other_group_regions_changed`, `newly_covered`). Deleting a boundary of a painted
region or changing an existing stroke's role is refused with `losses_not_accepted`
(its details carry `missing`, `plan` and `plan_digest`) until the call quotes
`plan_digest` and lists each kind in `accept_losses`; a different plan is
`plan_changed`. `dry_run: true` returns the plan without changing anything. Results
also carry the drawing's `content_digest` and `topology_digest` (region boundaries
and the shape of the strokes that bound them; fills, opacity and palette edits keep it).

`vector.edit` also takes an `outline` (`cap` butt, round or projecting; `join` miter,
round or bevel; `miter_lower`, `miter_upper`) on `add` (default round, round, 0, 4) and
`update` (default: kept), and the action `set_width` with a `width` of `uniform_radius`
or a `profile` of 2 to 256 `{position, radius}` knots: absolute radii at normalized arc
positions, mapped onto the control points by the editor's width-profile arithmetic.
Opacity and its envelope are left as they are. Line Art never goes below a radius of
0.05 and a Colour Art stroke refuses `set_width` (`unsupported_target`,
`colour_art_width`), so a width write never changes a role. A closed stroke needs the
same radius at positions 0 and 1. `vector.inspect` returns each stroke's `outline` and
`length`, with `include_width` its `width_samples` (position and radius at every
control point), and in its summary the drawing's `gap_tolerance_centi` and
`viewer_role_hiding: editor_view_state_not_in_documents` (hidden roles are view state of
the editor, never part of a document). When `vector.export_svg` refuses an opacity
envelope, `details.owner_tool` names the conversion tool planned to write rasterized SVG
with a loss report (conversion.svg_export).

`vector.shape.add` and `vector.stroke.edit` follow the same plan, `dry_run`,
`plan_digest` and `accept_losses` rules. `vector.shape.add` appends a rectangle (`width`, `height`),
ellipse (`radius_x`, `radius_y`) or regular polygon (`radius`, `sides` 3 to 64) as one
closed native stroke built by the Geometric tool's own builders, rotated by
`rotation_degrees` about its `center`, with an explicit `winding`, `outline`, stroke
`style_id` and `role` (`colour_art` takes radius 0, `line_art` at least 0.05).
`auto_group` makes the stroke its own group, and `fill_style_id` (which needs
`auto_group`) paints its region as the tool's Auto Fill does; the result names the new
stroke, its pivot and start point and the filled region's handle. `vector.stroke.edit`
makes one structural edit: `split` a stroke at up to 64 normalized arc `positions` (a
closed stroke opens at the first one), `join` two stroke ends (`first`, `second`,
`smooth`, `keep_properties_of` names the stroke whose style and outline the result keeps;
a plain join, `smooth: false`, bridges the ends where they are, and a smooth join, as the
Tape tool's Smooth option, moves both ends to one joint and rounds the corner there), `close`
an open stroke on itself or `reverse` its direction. Strokes of different groups are not
joined (`unsupported_grouping`, `cross_group_join`), and strokes of nested or entered
groups are not edited (`nested_content`). The result gives the resulting indices, a full
`index_map` from every previous index, the group, how `opacity` (`kept`, `sliced`,
`concatenated`, `reversed`, `folded_into_profile`), `width` and outline travelled, and
for `close` how far the end points moved. A smooth join names each end point it moved in
`moved_end_points` (the stroke, its previous index and end, where it was and the joint it
now stands at, in drawing-native units; a dry run names them too) and gives the farthest
move as `endpoint_moved_by`; any other join, split or reverse lists none. Fills follow the
native colour transfer.

`vector.regions` reads a vector drawing's native regions on a detached clone as
`region_id` handles: nesting (`parent_region_id`, `depth`), group, style, bounds,
an internal point, boundary stroke indices and whether a gap closure forms the region.
`query` is `all`, `unfilled`, `style` (`style_id`), `area` (a `rect` or a simple
`polygon`, with `include_nested`) or `point`; a point query also resolves the point:
the regions that hold it innermost first, the strokes whose outline holds it, the groups
whose regions overlap there and an `outcome` of `region`, `on_boundary`,
`overlapping_groups`, `outside_all_regions` or `open_contour` (with
`required_gap_tolerance_centi`, the least tolerance that would enclose the point, found
on clones and never applied). A handle is bound to the drawing's `topology_digest` and
dies with its boundaries (`stale_handle`, `details.reason` `boundary_changed`,
`other_drawing` or `evicted`; `invalid_handle` for an id the worker never issued); fills,
palette edits and edits of other drawings keep it. At most 1024 handles stay valid per
document.

`vector.fill` keeps its `x`, `y` form (the native topmost region) and adds `targets`
(up to 128 of `{point}`, `{region_id}` or `{area}`) with `kind` (`areas`, `lines` or
`lines_and_areas`), `empty_only`, `include_nested` (needed with an area), `on_overlap`
(`refuse` or `topmost`), `on_boundary` (`refuse` or `region`) and the drawing's stored
`gap_tolerance_centi`. Every target is resolved on one clone before anything changes, so
a stale handle, an ambiguous point (`unsupported_target`, `details.reason` `on_boundary`
or `overlapping_groups`, with the point's resolution), a point in no region (`not_found`;
`details.required_gap_tolerance_centi` for an open contour), a style of the wrong kind
(`unsupported_style`) or a locked drawing refuses the whole batch and names the failing
`target_index`. A fill never changes the gap tolerance: another value than the stored one
is `stale_target` (`details.reason` `gap_tolerance`). Style 0 removes paint from regions
and never touches strokes. The result lists what each target filled (`filled`) and
returns the plan; `dry_run` and `accept_losses` work as for `vector.edit` (strokes of
another group that the new paint covers are listed in `covered_by_fill`). `vector.gap_tolerance.set` changes the
tolerance in hundredths with the editor's Maximum Gap sequence and returns the regions it
created and lost; losing a painted region needs the plan accepted.

`vector.structure` reports stroke order and native group spans, including nested
groups, with at most 4096 strokes/groups, depth 16, and 1 MiB of metadata. Each span
carries the `content_digest` of its strokes, unchanged wherever the span moves (the
group writes below return the same spans). Spans
expire when the document revision changes; native stroke IDs are not persistent
across reopening PLI files. `vector.group.create`, `vector.group.remove`, and
`vector.order.move` edit the children of one container: `parent_depth` 0 (the
default) is the drawing root, and `k` names the group at depth `k` that holds
`first_index`. A child is a whole child group or one of the container's own strokes;
a root group over whole groups nests them. Writes inside a group are built from the
editor's own root calls (ungroup the ancestors, act, regroup them), checked against
the expected tree and order, and leave groups at most 8 deep (`write_depth_limit`).
They require explicit `all_exposures` ownership and refuse, with
`unsupported_grouping` and `details.reason`, a range that is not whole children
(`partial_group`, with `container_depth` to send), a group of every child of its
container (`single_child_group`), a result whose container's own strokes are not one
run (`interleaved_strokes`), a destination outside the container (`cross_group_move`)
or inside another group (`split_destination`), and a change of painted boundaries
(`painted_boundary`); deeper results are `resource_limit` with `depth_limit`. A
drawing an editor move left with a split group or interleaved strokes reports them
in `unsupported_reasons` and refuses writes. A move's `before_index` refers to the
original order; the stroke count means the front/end. Exact no-ops preserve the
revision. An entered group (`inside_group_depth`) comes back after a write by its
member strokes: the same group, else its nearest surviving ancestor, else the root,
as `entered_context` reports. These detached tools do not change editor selection or
create native undo entries.

`vector.role.set` and `vector.strokes.copy` work on art roles. Art roles are
derived, never stored: Colour Art is a stroke with radius 0 everywhere (renders skip
it, fills keep its regions), and Line Art below the first or above the last Colour Art
stroke is Underlay or Overlay once Line Art lies between two Colour Art strokes.
`vector.role.set` makes `stroke_indices` or a `selection_id` Colour Art, makes Colour
Art Line Art with a `width` (`uniform_radius`, or `profile` radii by normalized arc
position, never below 0.05), moves complete flat groups or ungrouped Line Art below
the first or above the last Colour Art stroke, or adds the editor's Colour Art copies
of every Line Art stroke below everything. Its plan follows the rules of `vector.edit`:
the targets' own role and visibility are requested; other strokes' shifted roles,
region changes and new coverage need the plan accepted. The native copies remove the
regions their originals bound, so copying painted art needs `painted_region_lost`
accepted. Viewer-only role hiding is editor view state; no tool offers it.
`vector.strokes.copy` copies complete flat groups or ungrouped strokes, with their
groups, outline, width, opacity and paint, to the top, the bottom or a root boundary
of the same or another vector drawing, optionally offset; from another level every
used style must map to an existing destination style (`style_map` or the same id),
and the palette never changes. `vector.transform` also takes a `pivot`, `space:
stage` with a `stage_reference` (the matrix acts on the stage around that exposure's
placement, `other_exposure_placements_differ` counts exposures placed elsewhere), a
stroke subset (whose region changes need the plan accepted), and `sharing:
duplicate_for_cells`, which transforms a new drawing that the listed cells then show.

The `brushes` toolset (`--toolsets brushes`) replays a gesture through the editor's
own brush and eraser engines. `brush.stroke` (vector drawings) and
`brush.stroke.raster` (Toonz raster and RGBA8 drawings) take one gesture, `samples` of
`{x, y, t_ms, pressure?}` (1 to 8192, times in milliseconds that never decrease;
`pressure_input` says whether every sample carries pressure or none does), and every
option explicitly; nothing comes from a viewer, a preference or the current tool.
The brush's `engine` must match the drawing:

- `vector` (`brush.stroke`) works in `drawing_native` units: `size` in camera pixels (scaled by the
  scene camera's DPI, as the Brush does), `accuracy`, `smooth`, `fluid_width`, `cap`,
  `join`, `miter_limit`, `paint_mode` (`normal`, `paint_fills`, `paint_behind`,
  `paint_inside`, `paint_selection` with a `selection_id` from `vector.select`),
  `draw_order`, `auto_close`, `auto_fill`, `auto_group`, `art_layer`, and
  the `pixel_size` of `fitting`, which stands in for the viewer's pixel size
  (segmentation step and fit error). The result is published after the PLI round trip.
- `toonz_raster` (`brush.stroke.raster`, a palette `style_id`, `size`, `hardness`, `smooth`, `pencil`,
  `draw_order`, `lock_alpha`) and `fullcolor` (`color`, whole-pixel `size`, `hardness`,
  `opacity`, `lock_alpha`, a round tip) work in raster pixels from the lower-left
  corner, the pointer position the editor would have had; the Toonz raster engine
  centres it on a pixel as the tool does. A Toonz raster drawing's savebox becomes
  the bounding box of what it holds, as the editor's default preference leaves it.
  Toonz raster `lock_alpha` behaves as the editor's Lock Alpha: no tone changes, so
  paint without ink looks the same, yet every dab of the stroke still writes the brush
  style's ink id (at full tone, invisible) into the non-empty pixels it covers, and
  `changed_pixels` counts them.

`brush.erase` (vector) and `brush.erase.raster` (`toonz_raster`, `fullcolor`) take the
eraser's `engine` and `mode`: `normal` drags a round eraser of the tool's `size` along `samples`, erasing at
every sample but the release as the tools do (vector: throttled by the
`pixel_size` of `fitting`; Toonz raster: `hardness`, `pencil`, `target` `lines`, `areas` or
`lines_and_areas`; full colour: `hardness`, `opacity`); `area` erases inside a polygon
of 3 to 1024 points, or outside it with `invert`. `selective_style_id` limits vector
and Toonz raster erasing to one style. The native erasers have one size and no
pressure. A vector result counts `strokes_removed` (strokes the eraser took out, whole
or cut) and `strokes_split` (the pieces of cut strokes it left).

`assistance` is `{mode: off}` or a frozen inline set given with the stroke, never
read from the scene: `{mode: inline, objects, magnetism, guide_screen_scale}` in the
samples' coordinate space. `objects` holds up to 8 replicators (`mirror`, `grid`,
`affine`, `star`) and 16 assistants (`line`, `ellipse`, `vanishing_point`,
`perspective`, `fisheye`), each naming its points and fields with the native names
(`a`, `b`, `center`, `restrictA`, `count`, `skipFirst`, ...); `magnetism` applies to
every assistant. Each object is built as `assistants.edit` builds one, with the type's
own normalization; coincident defining points or a flat cell, an unknown point or
field, a value outside its native range, the `jitter` replicator (`unsupported_kind`)
and a chain emitting more than 32 copies (`resource_limit`, never silently shortened)
are refused, naming the object by its index. The result's
`assistance` reports the mode, the multiplier and a `fingerprint` of the inline set.

`brush.stroke.range` draws a vector Frame Range stroke: its `range` object takes the
vector `brush` (no `paint_selection`), `first` and `last` (`{drawing_id, samples}` on
two distinct drawings), `curve` (`linear`, `slow_start`, `slow_end`, `slow_both`),
`include_first`, `include_last` and `pressure_input`. Every drawing between the two in
level order (at most 256) gets the stroke interpolated for it, as the Brush's Frame
Range does; every destination is planned before any changes, so one refusal (a stroke
Paint Inside cannot start in a filled region, an interpolation that fails) changes
nothing. The result lists each drawing with its `t`, strokes added and
`content_digest`, published as one revision.

One request is one gesture and one revision: the engine runs on a copy, and nothing
changes on a refusal (decreasing times, missing or unexpected pressure, a style that
cannot draw or fill, an engine that does not match the drawing, a polygon without
three distinct points, more than 262144 generated points, the 10 s deadline) or when
nothing was drawn or erased. Results carry `content_digest`, `inputs_digest` (the
request without document, revision, operation and `dry_run`) and `output_digest`
(what the engine made: the added strokes, or the changed rectangle and its pixels);
raster results add `changed_rect`, `changed_pixels` and `engine_version` (the engine
and the build). `brush.stroke` and `brush.stroke.raster` with `dry_run: true` return what the write
would give, the same `output_digest` included, keep the revision and record no
receipt. The same request gives the same output on the same build and
platform (`determinism` `same_build_and_platform`); no claim is made across platforms.

The `assistants` toolset handles the perspective assistants and stroke replicators of
META levels (`.tzm`, the editor's "Assistants Level") as drawing content, not as a
viewer overlay. `assistants.types` lists the types this build registers (line,
vanishing point, ellipse, fisheye and perspective assistants; mirror, grid, affine,
star and jitter replicators) with their named points, default positions and typed
properties with ranges and defaults; the jitter replicator seeds from a process-wide
counter, so it is listed with refusal `nondeterministic` and never created.
`level.create` and `drawing.create` take format `meta` (no palette, size or DPI; no
level setting applies). `assistants.inspect` reads a META drawing's objects in order,
each with `index` and `object_digest` (a reference valid only while that object is
unchanged), type, family, enabled, points in drawing space, properties, the copies a
replicator emits, whether the worker can edit it and how many fields it keeps without
understanding them; `chain_multiplier` counts the copies the replicators emit together,
skipping one that would pass 256 as the editor does. `assistants.edit` applies up to 32
`add`, `update`, `remove` and `move` operations, all or nothing; references are checked
against the drawing before the batch (`stale_target` names the current digest), and
`at_index` and `to_index` count the list as it stands when the operation runs. It
refuses an unknown or uncreatable type (`unsupported_kind`), a value outside its
property's range (the editor would drop the whole drawing when loading it), coincident
defining points or a flat grid cell (`unsupported_geometry`), more than 256 emitted
copies, 64 objects or 64 KiB (`resource_limit`), and edits of objects it does not
understand (`unsupported_content`), which it keeps and can only move or remove. Objects
are stored as their `.tzm` file reopens them (numbers with 12 significant digits), so a
saved package reopens to the same `content_digest`. META columns are never rendered: an
edit does not change a render. `drawing.clone`, `drawing.renumber`, `drawing.remove`,
`level.rename`, `level.duplicate` (an independent copy of the objects) and `level.remove`
take META levels; `cast.list` reports them as kind and format `meta`, and
`level.settings.set` refuses them, since no level setting applies. A `.tzm` file of a
read-only user scene is checked by the parse helper before the editor's reader sees it
(at most 4 MiB, nesting 16, 4096 frames and 64 objects per frame; finite numbers only;
type `tzm`, version 0; no `\u` escapes, which the editor's reader decodes wrongly; and,
for registered types, values the editor's loader would not drop the drawing for). A file
that fails is reported as content row `unsupported_meta` and is never loaded or rewritten;
`assistants.inspect` reads META drawings of read-only documents through their scene host.
`assistants.preview` applies a META drawing's replicators to a polyline (at most 4096
points and 65536 points in all copies) and its assistants' guidelines to up to 64 sample
points, with each object's own geometry and no editor tool: copies come in the editor's
order, each with `replicator_path`, the indices of the replicators that made it; a
replicator past 256 copies is skipped as the editor skips it, and disabled or uneditable
objects take no part. It returns points, not strokes.

The `brush-presets` toolset (`--toolsets brush-presets`, with `--shared-root
brush_presets=DIR`) reads the editor's brush preset files in that root:
`brush_vector.txt`, `brush_toonzraster.txt` and `brush_raster.txt`. Each file is read
once, hashed and parsed by the native serializer in the parse helper.
`brush.preset.list` reports each file's `file_revision` and `parse` (`lossless` when
the editor would write it back byte for byte, `normalizable`, `failed` with its
`cause`, or `absent`) and each preset's `engine`, `name`, `occurrence` (presets of one
name are all kept, in file order) and `record_digest`, paged with `offset` and `limit`.
`brush.preset.inspect` returns one preset's typed `parameters`, its style snapshot and
each resource it names, resolved inside the `library` root (`found`, `missing`,
`outside_root`, `non_ascii_lossy`, `unreadable`); a name held by several presets needs
`occurrence` (`name_conflict` otherwise). `brush.resource.list` lists the brush
resources of the `library` root where the editor looks for them (`mypaint brushes`,
`textures`, `vector brushes`, `brushtips`), and `brush.resource.inspect` returns one
resource's `file_revision`, a summary of a MyPaint brush parsed in the helper, and the
presets that name it (`used_by`, with `used_by_complete` false when the presets root is
missing or a preset file could not be read). Nothing in either root is written.

With `--shared-write brush_presets`, `brush.preset.create` (from `parameters`, or
`duplicate_of` a preset), `brush.preset.update` (`rename`, `parameters`),
`brush.preset.delete` and `brush.preset.import` (from a preset file in an input root,
every preset or the `names` given) change a preset file. Each is pinned by
`expected_file_revision` (`absent` for a file that does not exist yet;
`revision_conflict` otherwise), an update or delete also by the preset's
`record_digest` (`stale_target`), and a name the file already holds is
`name_conflict`. The edit is made by the editor's own preset manager in the parse
helper, so the file is what the editor itself would write: a file it would not write
back unchanged needs `normalize`. The result is read back before it replaces the file
under the root's `.groundzero.lock`, and the replaced bytes stay in
`.groundzero-recovery` (`recovery_path`). A running editor writes the file from its own
memory when it next saves presets.

`brush.preset.apply` (a document write, pinned by the preset's `record_digest`) picks
the palette style a preset paints with: `overwrite_style` keeps a solid style that is
not animated, `create_style` adds one with a `name` and `color`, `match_existing` takes
the lowest solid style as the editor matches presets (colours ignored), creating one
with `on_no_match: create`. It returns the preset's settings as the `brush` object
`brush.stroke` or `brush.stroke.raster` takes, the options a preset does not store
listed in `defaults`. Presets whose style is not a solid colour are
`unsupported_style`.

With `--shared-write library`, `brush.resource.import` copies a MyPaint brush,
texture, vector brush or tip from an input root into the folder of its kind
(`mypaint brushes`, `textures`, `vector brushes`, `brushtips`), and
`brush.tip.import_abr` turns the sampled tips of a Photoshop `.abr` file (versions 1,
2 and 6 to 10) into PNG images in `brushtips`, each named after its tip with an
optional `prefix`. Neither replaces a file (`already_exists`); computed brushes and
samples the parser cannot decode are counted, not imported.

`text.fonts` lists installed font families and styles on the worker host.
`vector.text.create` creates one new drawing of editable native vector outlines,
using the application's plain-text layout and converter. Supply an exact installed
family/style, point size, native baseline and existing solid palette style. The
operation does not overwrite drawings or add exposures. It rejects font fallback,
missing or bitmap-only glyphs, and outlines whose native regions cannot be classified.
Text is bounded to 1024 UTF-16 units and 32 lines, plus the drawing geometry limits.
The result includes resolved font runs, bounds and a source recipe; saved PLI contains
ordinary strokes, groups and style references, not a semantic text object. These
detached tools have been qualified on macOS ARM64; installed fonts and accepted
outlines can differ on other hosts.

`vector.text.create` options: `format` `markdown` lays the text out as GitHub-flavoured
Markdown (no HTML, resources never loaded) on the same layout: every run must be a face
of the selected family, so bold and italic work; code is refused (`font_fallback`,
`details.reason` `code_font`) and images are refused (`unsupported_outline`,
`markdown_image`); `preserve_line_breaks` keeps the source line breaks.
`markdown_elements` counts what the Markdown became. `orientation` `vertical` is the
formatted layout's lines turned a quarter turn (`vertical_layout` `rotated_lines`); the
interactive tool's stacked vertical mode is not offered. `y_axis` states the conversion
from the layout's downward Y to the drawing's upward Y with its matrix. `placement`
`append_group` adds the outlines to an existing drawing as one flat group on top, also
for a single stroke, and returns the plan of the change (strokes newly covered by the
text are `newly_covered` and need `plan_digest` and `accept_losses` like any plan);
`dry_run` returns the plan and changes nothing. The result's `owned` is the drawing, or
the appended group, with its `content_digest`: `replace` regenerates it, and needs the
digest the target has now (`current_content_digest`, else `stale_target`
`content_changed`) and the digest the earlier result returned
(`generated_content_digest`). A result the artist has changed since is refused
(`unsupported_target`, `modified_since_generated`) under `refuse_if_modified` and
replaced, with `replaced_modified_content` reported, under `replace_modified`. `text.fonts`
reports `capabilities`: the formats and orientations offered, vector outlines as the only
target, Toonz raster text not offered, and full-colour text as a separate raster-composite
capability that is not offered and is not Type-tool parity.

Palette pages can be inspected, created, renamed, reordered, and removed when
empty. A palette admits up to 128 pages; page zero and transparent style zero
stay first. Style moves preserve numeric IDs and artwork references. Style
renames and copies preserve all animation keys; a copy receives a new ID.
Page names use 1–128 characters without NUL; vector page zero cannot begin with
`refimage`, which the native PLI reader reserves. `palette.style.remap` is the only way
to delete a style (below).

The `styles` toolset holds `palette.style_types`, `palette.style.set_params`,
`palette.style.replace_type`, `palette.style.remap` and `palette.texture_style.create`;
`palette.create_style` and `palette.inspect` stay in `core` and take and report the new
fields.

`palette.style_types` lists every color style class the build registers (no document
needed): native tag, kind name, the palettes it suits, whether it refers to a file,
typed parameters (index, untranslated native name, type, range, enum items, default,
whether it is writable) and color parameters, and the profile `styles-v1` decision:
`admitted`, or `refused` with a named `refusal` (`library_resource`,
`reserved_brush_resources`, `not_offered_by_editor`, `cleanup_palette_only`,
`not_in_profile`, `probe_failed`). A registered class the table does not know is
counted in `unregistered_tags_seen`, never omitted silently. `palette.inspect` adds the
same view to each style: `kind`, `type {tag, admission}`, current `params` and `colors`,
`paged`, `removed` (an unpaged slot) and `texture`.

`palette.create_style` takes `kind` (solid by default, or a procedural kind), `params`
and `colors` for a procedural kind, and an optional `page_index`; `color` is the style's
first color. `palette.style.set_params` sets typed parameters and colors of one
procedural style, statically or at an existing key. Every entry names its native index
and untranslated `native_name`; a wrong name, type, index, duplicate or a value outside
the native range refuses the whole call with the first 64 offending entries in the
error's `entries` detail, and nothing is clamped. The stored value is what the native palette
file keeps, so the result may differ from the request in its last digits (a double is
kept in steps of 1/65536). `palette.style.replace_type` changes a style's class and keeps
its id, name, page and main color; it is not a recolor. Animation keys cannot move to
another class: the plan lists them as `discarded_keys`, which a commit must accept
(`dry_run`, `plan_digest`, `accept_losses`). Linked styles, solid styles
(`palette.update_style`), gradients and classes outside `styles-v1` are refused by name.
Saved packages record each style's class, parameters and colors, and `scene.open` refuses
a package whose reopened palette differs.

`palette.texture_style.create` copies one PNG (at most 8 bits per channel, 4096 pixels per
axis, 64 MiB) from an input root into the document and appends a texture style that refers
to the copy by `$scenefolder/assets/textures/<sha256>.png`; a draft keeps the copy in the
`assets/textures` folder of the workspace. `color` is the pattern color and `params` set
the texture's own parameters; the file parameter (index 7) is never set by a caller.
BMP, JPEG, TIFF and GIF files are refused by name (`unsupported_format`), not converted,
and library textures are never referenced. Texture styles are admitted in vector palettes
only: a Toonz raster paints them as flat color. `scene.save_copy` collects each texture
file into the package and `scene.open` refuses a package whose texture file is missing or
differs from its name (`invalid_package`, `details.section: textures`).

`palette.style.remap` moves every stroke, region and Toonz raster pixel that uses up to 64
source styles to one target style, then optionally removes the sources; deleting an unused
style, merging two and remapping are the same call. It needs `usage_job_id`, a finished
`drawing.analysis.submit` job of check `style_usage` on this level at the document's
current revision, covering every drawing and every source style; otherwise the call is
refused as `stale_analysis` with a reason (`revision`, `incomplete`, `drawings`, `styles`,
`level`, `check`, `recount_differs`). The plan recounts on clones, lists the affected
drawings (`affected`, at most 256 rows, each with the drawing's `content_digest` after the
change) and states `scope: whole_level`, `usage_complete: true` and
`external_consumers: none_document_owned_copy`. A null target is admitted only for unused
sources (`in_use` otherwise). Styles 0 and 1, linked styles, removed styles and a target
that cannot draw a use of a source (a stroke-only target for a region) are refused by name.
`remove_sources` plans the loss `removed_style`, and `discarded_keys` for an animated
source; the commit quotes `plan_digest` and lists each kind in `accept_losses`. A removed
style keeps its id as an unpaged solid placeholder of the native deleted color (255, 0, 0,
255), which `palette.inspect` reports as `removed: true`; ids are never renumbered or
reused, the placeholder survives save and reopen, and a drawing that still refers to one
refuses the save.

The `rigging` toolset holds the hook, handle, pivot, offset-layer and rig tools below;
the `object.parent`, `animation.*` and `drawing.*` behavior they rely on is in `core`.
`rig.inspect` and `rig.evaluate` read the actual stage hierarchy: parents, handles,
stored pivots, hook bindings for each exposed level, offset-layer summaries, and stage
placements in inches at integer frames. Supply the latest `expected_revision`.
`rig.inspect` pages at most 512 objects or 1 MiB; `rig.evaluate` takes at most 512
object-frame pairs. Every scene is limited to 4096 stage objects and 64 parent edges.

`hook.inspect`, `hook.set`, and `hook.delete` edit level hooks `H1`–`H99`. Hooks belong
to the level, so an edit moves every column that exposes it: results list
`columns_affected` and `users`, and edits are refused while any of those columns is
locked. Positions are inches on unsuffixed drawings within ±1000 inches; vector levels
use 53.33333 native units per inch and raster levels use pixels at the level DPI.
Native hook files keep about six significant digits, so `hook.set` canonicalizes
through the native writer and rejects a displacement above `max_coordinate_error_inch`.
A `b` within one native unit of `a` is rejected rather than snapped. A level holds at
most 99 hooks and 8192 keys, a scene 65,536 keys. Removing a hook's last key is refused
while objects use it. `drawing.renumber` moves hook keys with their drawings and refuses
suffixed IDs for them, `drawing.remove` removes them, and `drawing.clone` does not copy
them; each reports the count. Scene packages carry each level's native
`<level>_hooks.xml` sidecar in the manifest, and reopening compares it with the source.

Hook tracking follows the editor's Tracker. `tracker.regions.set` replaces a level's
tracker regions as one list of up to 30 `{hook_number, width_inch, height_inch}` entries:
each region is on a hook with keys, its tracker object id is its place in the list (ids
stay dense from 0, as the native tracker needs), each side is 0.01 to 4 inches, and the
sizes go through the native hooks file; an empty list removes every region.
`hook.inspect` reports each hook's `region` (or null), and packages carry the regions in
the hooks sidecar. `tracker.analyze` starts a job (`tracker_analysis`, analysis lane, one
active job) that tracks every region of the level through `start_row` to `end_row` of one
column, from the hook positions at `start_row`'s drawing, with the native tracker and the
Tracker popup's parameters: `threshold` 0 to 1, `sensitivity` 0 to 1,000 (divided by 1,000
as natively), `variable_region_size`; occlusion and the popup's unused "Include
Background" are off. Rows read raw cells: every row must show the next drawing number of
the level (held, sparse or suffixed drawings are `unsupported_drawing_id`), a column with
an active time remap is refused, at most 1,000 rows, and frames above 1,024 by 768 are
downsampled as the popup does (`downsample_scale`). Regions outside the image, a cost
above 2e9 comparisons per frame or 1e12 per job, and vector drawings of more than 2,048
strokes are refused before the job. Vector frames are rasterized inside the worker
through offscreen OpenGL (the `offscreen_gl` entry of `graphics` in `runtime.inspect`;
without it they are `render_unavailable`). `job.status` reports the frames done and the
`last_row`; `job.result` pages the proposals, one per row after `start_row` and region:
`state` `tracked`, `warning` or `lost`, and a `position` in inches, null when lost (no
position is predicted). `job.cancel` keeps the frames already tracked. `tracker.apply`
writes selected proposals (`selections` of `{hook_number, rows}`) of a finished job of
this worker, with the job's `source_digest`, as hook A positions with the native rule: B
follows A where they were equal, and A within one native unit of B snaps onto it. A lost
proposal is refused, and a selected drawing changed since the job is `stale_target`. A job
of an earlier worker is `result_unavailable`, as for `job.result`. These tools have no
undo; reopen a saved package to go back.

`object.handles.set` sets an object's own handle (its pivot origin) and parent handle
(its attachment point) to a peg-hole letter or a column hook, without compensation. As
in the editor, an own hook handle resets the stored center and offset; `pivot_reset`
reports their previous values. `object.pivot.set` sets the stored center in inches and
either preserves stage placement at one frame or keeps the offset; center and offset
are canonicalized like hooks. Both return `world_changes` for up to 64 `report_frames`,
where `preserved` means within 1e-6 inch and 1e-9 in the linear terms. `object.parent`
requires a `placement_policy`. `preserve_local` keeps local keys, so the object may
move. `preserve_world` keeps the object where it is by rewriting its own channels: when
everything between the old and new parent and their common ancestor is static and the
change is a translation, or a rotation and uniform scale of a static position, it adds
constants to the curves (and scales the global scale curve), which is exact at every
frame (`world_preservation.method: "exact_rewrite"`). Otherwise it is refused with
`unsupported_target`, a `reason`, and a `bake_proposal` you can send back as
`world_policy: {kind: "bake", start_frame, end_frame, new_key_interpolation}` to key x,
y, rotation and scale (and z or stacking order where they change) at every frame of
that range of at most 10,000 frames; a bake is exact at those integer frames only, keeps
keys outside the range, and refuses objects with offset layers, shear or tilt. Both
verify the result and report the measured deviation. `object.parent` also accepts an
optional `parent_handle` and `report_frames`, and refuses a hook handle under a parent
that is not a column.

`object.duplicate` copies a pegbar (`scope: "object"`), or a pegbar or level column
with everything below it (`scope: "subtree"` with `level_sharing: "shared"`), as the
stage schematic's copy and paste does: curves and offset layers are independent, copied
columns are appended to the sheet and show the same levels and cells, effects fed only by
the copied columns are cloned, and the copy keeps the source's parent and handles. The
result maps every source object to its copy and, in `control_map`, every source control to
the copy's, whose weight controls use the copy's own layers (`independent: true`). Objects
that follow a motion path, cameras
and non-level columns are refused. `object.rename` renames a pegbar or column; names
need not be unique. `rig.dependents` lists what depends on an object (children, the hook
parent handles they hold, motion paths evaluated in its space, pose entries), a hook (its
users), a layer (its weight controls) or a control (nothing in this profile reads one). `object.delete` removes a pegbar after the same scan:
`children_policy: "refuse"` refuses any child, `"reattach_to_parent"` moves the children
to its parent with their local keys and reports their `world_changes`; pose entries
always refuse. Columns are deleted with `column.delete`. `object.group`,
`object.group.rename`, `object.ungroup` and `object.groups` manage the stage schematic's
named groups by `group_number`: grouping changes no parent or placement, only whole
existing groups can be grouped again, and only an outermost group can be dissolved.
Groups and their names are saved in the scene.

`offset_layer.create`, `offset_layer.update`, and `offset_layer.delete` manage additive
layers on pegbars, columns, and cameras that do not follow a path: at most 16 per object
and 1024 per scene, with unique names and weights within ±10. An enabled layer adds
weight × curve to each channel; scale offsets add to the scale factors. Edit layer curves
with `animation.keys`, `animation.set_keys`, and `animation.delete_keys` by passing
`layer_id`, using channel `weight` for the layer weight. `animation.sample` reports
`base_value`, `offset_value`, and the effective `value`; with `layer_id` it reports the
curve value and `weighted_value`, which is 0 while the layer is disabled. Layer handles
survive renames and reordering, expire on deletion, and are reissued when a package is
reopened. Whole-curve copy and retime still refuse objects with layers.
`offset_layer.duplicate` copies a layer with independent curves under a new unique name,
onto its object or another one; never between a camera and another object (their z offsets
use different measures, `reason: "camera_measure"`); controls are not copied.
`offset_layer.bake` adds an enabled layer into its object's base curves and clears the
layer's curves, keeping the layer and its weight (a disabled layer is refused: the
editor's bake ignores the switch). `sampling` is `native_keys` (the editor's rule: the
summed value is written at the union of the base, layer and weight keys; with nothing
keyed the constant folds into the base default, `default_folded`) or `every_frame` with a
`start_frame` and `end_frame` at most 10,000 frames apart; new keys take the stated
`new_key_interpolation`. Each baked channel returns a `bake_report`: the deviation
between the effective value before and the base after, measured at every integer frame
from the first to the last sampled or key frame, `exact_at`
(`all_integer_frames_in_range` only when it is 0), and the interpolation kinds lost. A
base or layer with an expression, file or similar-shape segment, or a cyclic base, is
refused with `unsupported_interpolation` (`non_keyframe_segment`, `cyclic_base`).
`source_copy: {kind: "disabled_copy", name}` keeps a disabled copy of the layer first.
`offset_layer.train` adds a layer at weight 0 that repeats the base keys of the seven
exposed channels as offsets from their value at frame 0, with the same refusals.

`control.publish` publishes a named control (the Rig view's published channel) on an
object: one of the seven base channels or the weight of one of its offset layers, at most
32 per object and 1024 per scene, with unique names. `focus_z` and `aperture` are refused
by name (`unsupported_channel`, `reason: "multiplane_depth_not_exposed"`), as are saved
scenes with controls or non-default base curves on them. A weight control finds its layer
by name: renaming the layer with `offset_layer.update` moves the control with it
(`rebound_controls`), and `offset_layer.delete` refuses with `has_dependents` while a weight
control names the layer, unless `dependent_controls: "unpublish"` removes them too
(`unpublished_controls`). `control.update` renames a control or changes its target and keeps
its place in the list; `control.unpublish` removes it and leaves the curve. `rig.inspect`
lists each object's `controls` with their targets and whether they resolve. Control handles
follow renames and are reissued when a package is reopened.

`rig.skeleton.inspect`, `rig.pin.set`, `rig.pin.clear` and `rig.ik.apply` work on the
Skeleton tool's column skeletons: the columns below one top column, which is the root.
`rig.skeleton.inspect` lists the bones with their joints in stage inches, whether each is
`pinned`, `free` or the `root_implicit` pin (the root, when no bone is pinned at the frame),
their pinned ranges, `ik_enabled` and `ik_cover`. `rig.pin.set` pins a bone from a frame as
the tool does: it keys the seven channels of every bone there (with the stated
`new_key_interpolation`; cyclic curves and curves with expression, file or similar-shape
segments are refused), cuts the range of another bone pinned at that frame (`shortened`),
and otherwise runs to the frame before the next pin or to frame 1,000,000; only a pin at
frame 0 captures the bone's placement and turns IK on for the root. Pinning a bone that is
pinned at the frame does nothing. Roots with offset layers or a motion path are refused.
While a root is in IK, its skeleton must have exactly one pinned bone at every frame from 0
to 1,000,000 (otherwise the editor switches the root back to XY when it evaluates an
uncovered frame); scenes that break this are refused with `reason: "ik_cover"`.
`rig.pin.clear` with `scope: {kind: "skeleton"}` is the editor's Reset Pinned Center (every
range cleared, IK off) and also clears a skeleton that lost its cover;
`{kind: "range", frame}` removes the range holding the frame, and under IK the previous pin
takes its frames (`extended`); the range from frame 0 is cleared only with the skeleton
(`reason: "first_pin"`). `rig.ik.apply` drags a grab point on the effector column (its
joint, `handle`, or a `local` point in inches) toward a stage `target` with the editor's IK
engine, keeping pinned bones still, up to `max_drags` (1–8, each one mouse move of 250
solver steps), and keys the rotations of the chain's joints at the frame; on the first frame
of a pin it corrects the captured placement as the tool does (`foot_correction`). Joints
have no limits (`joint_limits: "none"`). The result reports each joint's rotation before and
after, `residual_inch` and `converged` (at most 0.001 inch); an unreachable target or a
zero-length bone stays unconverged. `dry_run: true` returns the plan and `plan_digest`
without changing anything; a commit quoting a different digest is `plan_changed`, and one
whose residual exceeds `max_residual_inch` is refused (`reason: "residual"`). `rig.inspect`
reports status `ik`, each object's `pinned_ranges` and `pins_inert` (pins on a skeleton
whose root is not in IK do nothing). Joints with offset layers are refused.

Plastic deformation and hook tracker regions are outside this profile, and these tools have
no live-editor or undo counterpart.

The `poses` toolset holds the scene's pose library, as the editor's Poses pane edits it, on
the top sheet's objects. `pose.base.set` stores the base pose: the values of the native pose
channels (`x y z so sx sy sc rot pos shx shy`, read from the base curves) of up to 256
objects at a frame; a base that changes or leaves out a value some pose names would give the
pose another meaning, so it is refused with `revision_conflict`, `details.reason`
`base_changed` and the `poses` it would break (delete or update them first; a base that
only adds objects or repeats the current values is accepted). `pose.capture` stores the pose at a frame as offsets from the base
(changes above 1e-9) under a unique name, with no thumbnail; it is refused without a base
(`no_base`) or without a difference (`no_difference`), and `offset_layers_ignored` names
objects whose enabled offset layers add to their channels at that frame. `pose.inspect`
lists the poses and the base, or one pose's entries; `pose.update` renames a pose or
replaces its entries; `pose.delete` removes it. `pose.apply` keys current + weight × offset
at a frame (`weight` from -10 to 10, not 0; `mode: {kind: "keys",
new_key_interpolation}`), or with `mode: {kind: "offset_layer", layer_name}` adds a new
layer with that name on each object and keys weight × offset there (linear keys). The result
lists each channel's exact `before` and `after` and whether a key was created; `pos`, `so`,
`shx` and `shy` entries are `skipped` with their reason. A retry with the same
`operation_id` replays the recorded result and never adds the offset twice. A pose whose
object is gone is refused with `stale_target`; the editor's own column insert, move and
delete keep the entries on their objects (a deleted column's entries go with it). Saved
poses need a base, unique names, existing top-sheet objects, native stage channel names and
values within ±1,000,000. Pose sets (`.tposes`) are the Library's, not these tools'.

The `cast` toolset organizes the cast as the editor's Cast window does. `cast.organization`
reads the folder tree (each folder's opaque `folder_id`, which survives renames, its `kind`
`default`, `audio` or `user`, parent, native path and levels), every level's folder, tags,
cover drawing, collections and `role` (`sound`; `reference` for a drawing level shown only
in columns with preview off and camera stand on; `drawing`; `other` for sub-xsheet, palette
and annotation levels), and the collections with their members and the count of dormant
members (identities of levels no longer in the cast). It reports `complete: false` with its
reasons instead of truncating past 256 levels or 258 folders, or when the role walk of every
sheet stops at 1,000,000 cells or 128 sheets; it also runs on read-only documents.
`cast.list` rows gain `folder_id`, `collection_ids` and `role`.

`cast.folder.create` adds an empty folder under a folder other than Audio: names are 1 to
64 characters without controls, dots, `/` or `\` and without white space at either end (the
native save keeps only the text before a dot), unique among siblings
ignoring case (`name_conflict`), at most 8 deep and 256 user folders. `cast.folder.rename`
renames a user folder (its sub-folders and levels follow, handles stay); the default and
Audio folders, and a folder that holds the default one, are `unsupported_target`.
`cast.folder.remove` removes a user folder and its sub-folders: `levels: "refuse_if_any"`
answers `in_use` with the level ids, `move_to_default` moves them to the default folder (a
sound level to Audio). `cast.levels.update` moves 1 to 256 levels to a folder, replaces their
tags (0 to 32 of 1 to 80 characters, no commas, controls or white space at either end, unique
ignoring case) or sets or clears one level's `cover` drawing; sound levels stay in Audio and
only they go there, and a sub-xsheet level stays in the default folder (the native load
places it nowhere else). `cast.collection.create`, `cast.collection.update` (rename;
`members` with `mode` `replace`, `add` or `remove`; add and remove keep dormant members,
replace drops them) and `cast.collection.delete` keep at most 128 collections with names of 1 to 80 characters unique ignoring case;
members are cast identities, so a level whose identity another level shares is refused. The
native setters drop or change such values silently, so every value is checked first and the
stored state compared after. Every write returns `previous` (what it replaced, for the
inverse call) and `consumers` (`scope: this_document`, whether the usage walk was
complete, and `unopened_or_external: unknown_for_linked_sources` when a level links to a
source in an input root). There is no undo: the way back is the inverse call with
`previous`, or the last saved package.

`cast.removal.plan` (optional `level_ids`, `include_keep_tagged`) runs the native usage
index of the editor's Cast over the top sheet with every exposed sub-xsheet instance, then
over each sub-xsheet definition of the cast the top sheet does not reach, within 2,000,000
cells. Each level gets its `blockers` (`exposed`, `reference_column` when only reference
columns show it, `locked_column`, `keep_tag` unless `include_keep_tagged`,
`unsupported_level` for sub-xsheet, palette and annotation levels, `inventory_incomplete`),
its collection memberships and a `removal_digest` over its identity, every exposure with
its column's reference and lock state, its keep tag and its collections; `blocked` lists
each blocker with the first exposing top-sheet column and frame. An inventory stopped by
its budget or a cycle gives no removable level and null digests; `plan_digest` covers the
levels' digests. It never changes the document.

`reference.list` (`expected_revision`, optional `offset`, `limit`) lists the top sheet's
reference columns, those whose native flags are preview off and camera stand on, with the
column's name, lock, `opacity` and `opacity_byte`, `render_excluded` (read back from the
flag: always true), the first and last frame and cell count, the runs of cells it shows
(`shown`: frame range, level and drawing; 64 at most), and for each level it shows the
level's intake record (`recorded`, `storage`, `source_kind`, `source_directory` and up to 64
`members` with their SHA-256 and label). It states `scope: scene`,
`user_profile_reference_panel: not_accessible_from_worker` (the editor Reference panel's
view is not reachable here),
`board_editing: external_pureref_only`, the `view_operations` that change a reference
(`cells.set` for the member, `cells.*` for the span, `column.update` for opacity, viewer
visibility and lock, `object.*` for placement, and `panel_view`: `live.session.set` for the
Reference panel's pan, zoom, rotation and flip, live only) and `external_only` (text,
layout, groups and board editing). There is no registry: `column.update` turning
preview on makes the column ordinary artwork and `reference.list` stops listing it.

`level.remove` takes the plan's per-level `removal_digest` (optional): it is recomputed for
that level, and a change in its exposures, column locks or reference flags, keep tag or
collections is `revision_conflict` with `scope: plan`; an inventory that cannot be completed
is `resource_limit` (`reason: inventory_incomplete`). A level in a collection needs
`collection_policy`: `drop` removes its identity from every collection
(`collection_memberships_dropped`), `keep_dormant` leaves the memberships dormant; without it
the call is `invalid_params` (`reason: collection_policy_required`). Remove several unused
levels with one call each, each bound to its own digest.

`cast.duplicates.submit` (optional `level_ids`, `deadline_ms` 1,000 to 600,000, default
120,000) starts a `cast_duplicates` job on the analysis lane bound to the document's
revision: each vector, Toonz raster or raster level is written twice with the native level
writer into a private folder and hashed (a level whose two writes differ is
`digest_stable: false` and no candidate). `job.result` rows give each level's
`content_sha256`, its `group` (levels with an equal stable digest; null alone) and, against
the group's first, `compatible_with_group_first` by the native Consolidate rule and the
`differences` (`type`, `drawing_ids`, `options`, `dpi`, `resolution`, `depth`, `palette`,
`metadata`). Rows are candidates only; nothing changes. A later write ends the job failed
(`revision_changed`). `cast.consolidation.plan` (`job_id`, `survivor_level_id`,
`duplicate_level_ids`) reads a completed search of the current revision (an older one is
`revision_conflict` with `scope: job`) and lists every blocker (`not_identical`,
`digest_unstable`, `incompatible`, `ambiguous_identity`, `locked_column`,
`reference_column`, `inventory_incomplete`, `tag_limit`), the effects (cells rewritten,
columns, collections remapped, levels removed, merged tags) and a `plan_digest`, null while
blocked. `cast.consolidate` recomputes the plan (`revision_conflict` with `scope: plan` when
the digest differs, `unsupported_target` with the blockers when it is blocked), then moves
every exposure of the duplicates in every sheet to the survivor with the same drawing ids,
merges the tags, remaps collection members and removes the duplicates from the cast; files
are never deleted. Its `previous` names each duplicate's name, identity, folder and tags,
the survivor's tags and the collections before the change.

`cast.relink.probe` and `cast.level.relink` replace a drawing level's art with a file from an
input root, in two steps, and read the input root once. The probe (`level_id`,
`source_directory` and either `file_names` or `sequence_prefix` with `sequence_extension`
`png`) takes one `.pli`; one `.tlv` with its `.tpl` of the same name; or PNG files, which are
drawings 1, 2, ... in the order given or the numbers of the sequence. It starts a
`relink_probe` job on the analysis lane bound to the document's revision. Each file is copied
through a pinned descriptor into a private folder of the job and hashed as it is copied (a
file that changes while copied is `source_changed`; a `.pli` or `.tlv` is at most 256 MiB, a
PNG 64 MiB, the copies together 1 GiB). The full mode of the media helper then decodes every
drawing in a contained process (256 drawings, 60 seconds, 1 GiB, no input root, no network): a
crash, a hang or memory growth ends the job failed with the file named (`invalid_asset`, or
`resource_limit` with the bound), never the worker. `job.result` lists, against the level,
the `covered` drawings, the `exposed_missing` drawings (every sheet and sub-xsheet is
scanned; a blocker), the `unexposed_missing` ones, the `added` ones, the source's `palette`
(styles, pages, `admitted` by the persistence profile), `size` and `dpi` of the level and the
source with `same`, `type_match`, the `blockers` (`type_change`, `exposed_missing`,
`source_corrupt`, `palette_not_admitted`, `mixed_sizes`, `profile_exceeded`,
`inventory_incomplete`), the `sources` with their SHA-256 and a `probe_digest`. A later write
ends the job failed (`revision_changed`); `job.cancel` removes the private folder and leaves
nothing.

`cast.level.relink` (`level_id`, `probe_job_id`, `probe_digest`) applies a completed probe of
the same revision (`revision_conflict` with `scope: plan` for an older one) from its private
copies; the input root is not read again, and a copy that no longer matches its hash is
`artifacts_unavailable` (`reason: copy_changed`). A blocker refuses it by name:
`incompatible_level` for `type_change`, `missing_drawing`, `unsupported_level`, `invalid_asset`
or `resource_limit`; a locked exposing column is `locked`; a drawing it would drop that an
object's hook depends on is `has_dependents`. The level keeps its handle, name, cast identity,
tags, folder, collections and exposures; its drawings (and, for a `.pli` or `.tlv`, its
palette) are the source's. It lists `drawings_replaced`, `drawings_dropped` (unexposed
drawings the source lacks), `drawings_added` and `previous_sources` (the level's intake record
before the call). The way back is a probe of the previous source or the last saved package;
no file under any root is written or deleted. A level made by `intake.import` has its intake
record rewritten to the new copies (`storage: copy`, the new source and members) with
`relinked_from {source_directory, sources, at_revision}`, where `at_revision` is the revision
the call was applied to; `intake.provenance` reports it.

`cast.level.make_local` (`level_id`) turns a level imported with `storage: link` into one
that reads a private copy. It lists the source folder again and requires every recorded source
to be unchanged by size, modified time and SHA-256 (`source_changed` lists each that differs
with its reason: `missing`, `unreadable`, `size_or_modified`, `sha256`,
`changed_during_copy`), copies each file through a pinned descriptor into the private level
store, then switches the level's path in one change and records `storage: copy` and
`made_local {from: link, at_revision}`. The input root is only read; any Library origin of
the level is left as it is. A level that is already local, or has no import record, answers
`changed: false`; a locked exposing column is `locked`.

The `inbetween` toolset makes vector inbetweens as the editor's Inbetween command does, with
every choice explicit. `inbetween.review` reads two drawings of one vector level and returns
the stroke correspondence the native engine uses: manual pairs first, then zone hints (the
strokes whose control-point centroid lies in a rectangle of each drawing, nearest first), then
automatic matching (`auto_match`, at most 512 unpaired strokes per drawing), then index order;
each pair names its `source` (`manual`, `zone`, `automatic`, `index_diagonal` for (i, i),
`index_leftover` for the leftovers paired in order). Manual pairs out of range or naming a
stroke twice are refused with `invalid_params` listing each, where the editor skips them. It
also reports the unmatched strokes, `fade_blocked_by_painted_boundaries`, whether fills
transfer, and `review_digest`. `inbetween.generate` takes the same inputs, the
`review_digest` (a changed key drawing or matching is `stale_target`), a curve named by its
effect (`slow_start` t², `slow_end` t(2 − t), `slow_both` t²(3 − 2t), `linear`, or `custom`
with `slow_start` and `slow_end` strengths: the native Ease In and Ease Out names are the
other way round), an unmatched policy (`omit`, `hold`, `collapse`, `fade`) and 1 to 64
targets, each a drawing id with 0 < t < 1. A target that exists is refused (`already_exists`)
unless `on_existing` is `replace_if_unchanged` and the target carries its current
`expected_content_digest` (otherwise `stale_target`); a replaced drawing shown in a locked
column is `locked`, and the result lists the columns and rows that show it and the hook keys
it keeps. Fade over strokes that bound painted regions is `unsupported_geometry`. Blended
opacity and envelope knots are rounded to per-mille (`opacity_quantized`), every target is
made canonical through the PLI writer and reader (`max_quantization_error` for coordinates and
thickness), and a generated drawing must pass the group checks. Every target is computed
before any is published; a refusal, or the 10 s compute deadline, changes nothing. The key
drawings are never written.
One call generates at most 32,768 strokes (targets times the larger key drawing's strokes).

`inbetween.hints.list` and `inbetween.hints.set` read and write the morph hints a vector level
keeps in the scene (the level's `morphHintsV1` attribute), the stroke pairs and zones the
editor's Inbetween reads. `inbetween.hints.set` replaces the records of one drawing pair by
stroke index: pair records, and zone records with their two rectangles and member strokes; an
empty list clears the pair and the records of other pairs are kept. Each stroke is anchored by
nine samples taken from the drawing as its saved package reopens it, so the hint still resolves
after a reopen; a stroke with an identical twin cannot be anchored (`unsupported_geometry`,
`ambiguous_anchor`) and two records on one stroke conflict. `inbetween.hints.list` reports
every record, or with a drawing pair only that pair's records turned to it, as `resolved`,
`stale` (no stroke matches), `ambiguous` or `drawing_missing`, with `reversed` for a record
stored the other way round; hints that do not decode are reported (`decoded: false`) and never
rewritten. `use_saved_hints` in the `matching` of `inbetween.review` and `inbetween.generate` adds the
pair's saved records to the manual pairs (source `saved_hint`) and zone hints; a record that
no longer resolves is `stale_target`, where the editor would skip it. `drawing.renumber`
carries the records to the new drawing ids. A level's hints are admitted up to 2 MiB.
The `deformers` toolset reads and bakes deformer chains; the deformer effects themselves
(envelope, envelope plus, curve, free-form, bone, shape-aware and the deformer stack) are
created, connected, reordered, enabled and removed with the `fx.*` tools.
`deformer.chain.inspect` follows a level column's effect through Source ports, lists the
chain with each node's `enabled` and `deform_strokes`, says whether it is `branched` (a node
also rendered by the xsheet, or with two outputs) and whether the column's time remap is
active, and gives for each requested frame the drawing the render reads (the remapped cell)
and its mode: `live_vector` when every enabled node up to the last deforming deformer is a
deformer with Deform Strokes on and the cell is a vector drawing; `raster_warp` with the
first reason that is not so (`non_vector_drawing`, `subxsheet`, `plastic_parented`,
`depth_blur`, `intervening_fx`, `deform_strokes_off`, `intervening_deformer_strokes_off`);
or `no_active_deformer` (`rest_equals_deformed`, `empty_cell`, `no_enabled_deformer`,
`source_disconnected`). Disabled nodes are transparent, as in the render.
`deformer.weights.get` and `deformer.weights.set` read and write a Deformer Stack layer's
painted weights (`layer` `a`, `b` or `c`) as a grid of 0–255 cells, at most 256 per side,
listed row by row from the bottom, over a rectangle in inches (`rect` `inch`, or
`editor_default`: the Source's box at a frame plus a quarter of its long side, as the
editor's painter starts); `{"kind": "clear"}` removes them. Painted weights multiply the
layer's own weight. The grid is written as the native writer writes it and read back by
the native parser before it is stored; a grid the parser would not read back is refused.
A painting the editor made with more than 256 cells on a side reads as `resource_limit`.
`deformer.bake` bakes a column's live vector deformation into its drawings over
`start_row`..`end_row` (at most 10,000 rows): each drawing takes the deformation of the
first row that shows it, and the result lists for each the source and output drawing,
`row_used`, every other exposure in the sheet, `inverted_cells` (of a 16 by 16 grid over the
drawing, from a fold check the native code does not make), `hooks_kept` and the
`content_digest` of the published drawing. It is refused before any change for a branched
chain, an enabled effect that is not a deformer, a deformer with Deform Strokes off, an
active time remap, any row in the range that does not render as `live_vector` (raster and
sub-xsheet cells, Plastic-parented columns, multiplane depth blur), a fold with
`fold_policy: "reject"`, an output point outside the drawing range, or a range the
deformers leave unchanged. `output` `new_drawings` writes drawings numbered from
`first_number` (refused when one exists) and points the range's cells at them, copying hook
positions; `overwrite_drawings` replaces the drawings in place, for every exposure.
`fx_policy` `disable_baked_deformers` disables the deformers that changed a baked drawing
and lists in `unbaked_rows_changed` the rows of the column outside the range whose render
that changes. It follows the consequence protocol: `dry_run` returns the plan and its
`plan_digest`; the losses `overwritten_drawings`, `unbaked_rows_changed` and `folded_cells`
must be quoted with the digest and listed in `accept_losses`. The drawings, the cells and
the effects' enabled state change in one write (`graph_delta`); there is no undo, so
recovery is the previous saved package.

The `deformers` toolset also builds Plastic rigs. `plastic.mesh.create` meshes the drawings a
level column shows (raster, Toonz raster, or vector drawings, which are rasterized through
offscreen OpenGL inside the worker and refused `render_unavailable` without it; sub-xsheets
are `unsupported_level`) into a new mesh level named `name`, as the editor's Create Mesh
does: `edge_length_inch` (0.01–1), `margin_px` (2–64), `rasterization_dpi` for vector
drawings (1–600, default 300, at most 2,048 pixels a side) and `max_vertices` (16–1,000),
which the built mesh must not exceed (`resource_limit`, `vertex_budget`; the native builder
can overshoot its target). A mesh column is inserted right of the column, takes its parent
and parent handle, shows the mesh drawings at the column's rows, and the column becomes its
child, keeping its own parent handle. Refused before any change: a column with an active time
remap, a hook parent handle (`hook_parent_handle`: Plastic would never deform it), several
levels, one that is already a mesh column's texture (`already_meshed`), raster drawings over
2,048 pixels a side and drawings with nothing to mesh (`unsupported_geometry`, `empty_mesh`).
Mesh coordinates and DPI are kept to six significant digits, as the mesh writer saves them.
`plastic.mesh.inspect` reads a mesh drawing's meshes: vertices in inches with their
rigidity and triangles as vertex indices. `plastic.rigidity.set` sets vertices `flexible`
(1) or `rigid` (10,000), the two values the editor's rigidity tool paints; vertices already
at the value change nothing. `plastic.mesh.remesh` rebuilds mesh drawings from the drawing
the texture column shows over each, with new options: rigidity resets to flexible and the
skeleton vertices no new mesh contains are listed; a rebuild equal to the stored mesh changes
nothing. Every mesh edit releases the native
deformer caches of the mesh it replaces. Packages save mesh levels as `.mesh` files whose
drawings the manifest records by a mesh digest, checked on reopen; mesh drawings sit only in
mesh columns.
`plastic.skeleton.create` adds a skeleton (`skeleton_id` 1–64, at most 256 vertices) to a mesh
column: vertex 0 is the root (`parent` -1), every other vertex names an earlier one, names are
unique; positions are in inches (the meshes' DPI converts them) and kept to six significant
digits as the scene writer saves them; `min_angle`, `max_angle` and `interpolate` are the
editor's per-vertex settings. The column's first skeleton becomes the active one.
`plastic.skeleton.inspect` reads every skeleton, rest and deformed at `frame`, with each vertex's
hook number, the skeleton active there and the dependent objects (`child_object`, and
`plastic_vertex_handle` for a child hanging from a vertex hook). `plastic.skeleton.edit` applies
one edit: `add_vertex`, `move_rest`, `set_limits`, `remove_vertex` (never the root,
`root_vertex`; refused while a child hangs from its hook) or `rename_vertex`. A rename onto a
name that already has a vertex or its animation is `name_conflict` (the native rename would
join them); a name whose animation other skeletons share is refused (`has_dependents`,
`shared_animation`) unless `shared_animation_policy` is `move_channels`, which gives the
renamed vertex its own copy of the angle, distance and stacking-order channels
(`moved_channels`); children hanging from the vertex's hook are refused, or with
`handle_policy: "retarget_child_handles"` re-pointed at the new name's hook
(`retargeted_handles`; `H0:<name>` handles follow the new name, `H<n>` handles its hook
number), only when no other skeleton keeps the old name.
`plastic.skeleton.delete` removes a skeleton; skeleton-id keys that select it are refused or
removed (`keys_policy`); the last one removes the deformation. `plastic.deformation.detach`
removes every skeleton and its animation. Both release the native deformer data before
detaching, as the editor does, and refuse while a child hangs from a vertex hook. Admission
of a saved or imported rig refuses what the native load keeps: vertex animation for a name no
skeleton has (`orphan_vertex_deformation`), Skeleton Id values naming no skeleton, unpacked or
misordered vertices, duplicate names or hook numbers, a deformation off a mesh column, a
cycled mesh column and a texture column with a hook parent handle.

`animation.insert_breakdown` is the editor's Set Breakdown Key on a stage base channel
(not `path_position`, weights or offset layers) or an effect channel: it adds a key at an integer `frame`
strictly between two keys, with either `favour_percent` (-100 to 200) of the way from the
previous key's value to the next one's, or an explicit `value`. The new key takes the
segment's interpolation and step. A speed segment is cut so its shape is kept before the
value is applied; an ease segment gives the new key no ease and clamps its neighbours' eases
to the new span. Only the two segment ends' facing handles can change; every other key and
every sample outside the split segment is bit-identical. A frame that is already a key, lies
outside the keys, or sits on a curve with expression, file, similar-shape or cyclic content
is refused and nothing changes.

`animation.move_keys` and `animation.duplicate_keys` take `frames` (existing key frames),
`frame_offset` (whole frames, negative allowed) and `value_offset` on a stage base channel
or an effect channel.
A move keeps every moved key's interpolation, step and handles and changes only its frame
and value; it keeps the key order, so it is refused when a key would land on or cross
another key (`key_exists`, `order_changed`), leave its frames or values out of bounds, or
leave a handle outside its changed segment (`controls`). A duplicate writes verbatim copies
of the named keys; it never replaces a key, and it is refused with `incoming_kind_changed`
when a copy or the key after it would read an incoming handle of a different kind than it
has now (use `animation.set_keys` to state such a segment). Both tools leave every other
key bit-identical, and the samples of every segment that touches no moved or created key
are bit-identical before and after, and after `scene.save_copy` and `scene.open`. The
reason is in the `reason` detail of the error.

`animation.set_cycle` turns the editor's Cycle on or off for a stage base channel curve
(not `path_position`, weights or offset layers). A cyclic curve repeats its key span past
its last key and adds the last key's value minus the first key's each repeat; `cycle`
appears in `animation.keys`, the edit results and the `animation.channels` descriptors
(with `cycle_supported`). On those channels `animation.set_keys`, `animation.delete_keys`,
`animation.insert_breakdown`, `animation.move_keys`, `animation.duplicate_keys`,
`animation.copy_curve` (which copies the flag with the curve) and `animation.retime_curve`
accept a cyclic curve and keep its flag; samples at the endpoints, at subframes, before the
first key and past the last key match the native evaluator after `scene.save_copy` and
`scene.open`. `animation.sample` on a cyclic curve refuses with `resource_limit` when its
requested frames would need more than 2000000 repeats in total. Cyclic offset-layer,
weight and path curves are still refused as before.

`animation.retime_curve` maps every key exactly or refuses: a scale that would put a key or
a step between frames is refused with `invalid_params`, reason `inexact_map`. Pass
`bake_policy: {kind: "bake", start_row, end_row, new_key_interpolation}` (`linear` or
`constant`) to bake such a retime instead: every integer row of the range (at most 10000)
gets a key holding the retimed curve's value there, the default value stays and the cycle
is dropped. The range must contain every retimed key (`range_short_of_keys` names the rows
otherwise), so the curve is unchanged before and after it. The result's `bake_report`
gives the sampled range, the largest difference at its integer frames (`max_abs_deviation`,
`exact_at`) and the interpolation kinds lost between them; it is null when the retime was
exact, which `bake_policy` never changes. A curve with expression, similar-shape or file
segments is never moved exactly: it is refused with reason `non_keyframe_segment` unless
`bake_policy` bakes it, within the expression evaluation budget, and the report then has
`live_link_lost` true.

`motion_path.update` replaces the geometry every consumer of a path shares. With
`percentage_keys: "keep"` (the default) every `path_position` key keeps its value. With
`"follow_control_points"` each key (or the default of a curve without keys) is rewritten so
the object stays between the same two on-curve control points, at the same fraction of the
arc length between them; `percentage_keys_rewritten` lists each consumer's keys before and
after (at most 1024 keys, then `percentage_keys_truncated`). It needs the same number of
control points: a different count is refused with `unsupported_target`, reason
`topology_changed`. The editor's Update Position Keyframes mode is never switched on.

Camera `focus_z` and `aperture` act only through Multiplane Depth, which no tool exposes:
`animation.channels` does not list them, and the curve tools refuse them on every object
with `unsupported_channel`, reason `multiplane_depth_not_exposed`.

The curve reads (`animation.channels`, `animation.keys`, `animation.sample`) are in `core`;
the eight curve writes (`animation.set_keys`, `.delete_keys`, `.move_keys`,
`.duplicate_keys`, `.insert_breakdown`, `.set_cycle`, `.copy_curve`, `.retime_curve`) and
their live tools are in the `animation` toolset (`--toolsets animation`).
`animation.set_keys` is also a starter tool.

`animation.channels` publishes every curve target with its `kind`, a `target` record to pass
back, and `edit_via`, the tool that edits it. Name exactly one of `object_id` (stage
channels; with `layer_id` that offset layer's channels and weight), `fx_id` (every numeric
parameter component of the effect, named parameter-dot-component for pixel and point
parameters, such as the Red component of a color), or `column_id` (the `time_remap`
curve of a level column, with `remap_enabled`). `animation.keys` and `animation.sample`
read the same targets by passing `fx_id` or `column_id` with the descriptor's `channel` and
`unit`. Remap keys are not written key by key (`writable` false): `edit_via` is
`column.remap.set`, `value_meaning` is `source_row_one_based`, and each sample of a remap
gains `effective_source_row`, the zero-based row the render shows (-1 for none).

`column.remap.set` (in `sheet`) replaces a level column's render-time remap in one call:
`remap` is `{kind: "preset", preset: "hold", row, length, source_row}`, `{kind: "preset",
preset: "loop" | "reverse", start_row, length}` (a run inside the column's cells),
`{kind: "keys", keys: [{row, source_row, interpolation}], cycle}` (1 to 1024 constant or
linear keys, rows strictly increasing) or `{kind: "clear"}`. Rows are zero-based; the
worker stores `source_row + 1`, the editor's frame number. Rows before the first key and,
unless cycled, after the last show their own cell. Raw cells and the scene length never
change (`raw_cells_changed: 0`); the result lists `rows_changed` and `rows_showing_empty` as
runs (at most 256) and gives `previous`, which sent back restores the column. A sound,
generator or other non-level column is `unsupported_target`, a locked one `locked`, an empty
held row `empty_source`, a run outside the cells `outside_cells`. `column.cells` reads raw
cells unless `evaluation: "remapped"`, which shows each row's rendered cell and its
`source_row`. `cells.retime` refuses a remapped column (`time_remap_active`) unless
`remap_policy: "keep_curve"`, which retimes the raw cells under the same curve and lists
`remapped_rows_changed`; `live.cells.retime` always refuses it. Reopen admits a remap only
active (enabled, keyed as above, default 1) or cleared.

`timeline.retime` (in `sheet`) shifts or stretches one interval across the tracks of the
current sheet (or of `sheet_path`) in one write. `interval` is `{start_row, length}`;
`operation` is `{kind: "shift", rows}` (positive rows insert blank rows at `start_row`, whose
`length` is then ignored; negative rows remove the interval, whose `length` must equal
`-rows`) or `{kind: "stretch", new_length}`. `tracks` is `{kind: "all"}` or `{kind: "listed",
column_ids, include_camera, include_objects}`; `curve_policy` is `exact_only` or
`bake_inexact` with `new_key_interpolation`; `sound_policy` is `exclude` or `shift_only`;
`annotation_policy` gives `notes`, `cell_marks` and `tags` each `move_with_rows` or
`keep_rows`. Every policy is required. The plan lists each track the operation changes
(cells, nested instances, stage, effect and offset-layer curves, remaps, sound, pins,
notes, cell marks, tags) with its treatment (`exact`, `bake`, `blocked`, `excluded`) and
reasons, its losses (`baked_curves`, `excluded_tracks`, `dropped_cell_marks`), budgets,
`plan_digest` and `inverse`, the call that undoes an all-exact plan (null otherwise).
Keys move with their rows; a curve whose keys do not land on whole rows, that loses a key
in a removed span, or whose step would not stay whole is baked at every row of its moved
span under `bake_inexact` (with the shared bake report) and blocked otherwise; a curve
whose expression reads the frame, a file key, a cyclic curve that would need a bake, a
remap under a stretch or whose rendered rows would change, pins under a stretch
(`pin_stretch`) and a sound clip crossing the edit are blocked. Sound clips move by whole
rows under `shift_only` and are excluded under a stretch (`sound_stretch`). Nested instance
columns are retimed as cells; their definition's own time never changes
(`nested_definition`). A blocked track refuses the write with `timing_conflict` and the
plan; a locked track that would change refuses it with `locked` and every target; two tags
on one row are `already_exists`. `dry_run` returns the plan and changes nothing; a plan
with losses runs only with its `plan_digest` and each loss kind in `accept_losses`.

Effect channels take the same key edits as stage channels: `animation.set_keys`,
`delete_keys`, `move_keys`, `duplicate_keys`, `insert_breakdown`, `retime_curve` and
`copy_curve` (on either side) accept `fx_id` with a `channel` and `unit` that
`animation.channels` lists, in place of `object_id` (naming both is `invalid_params`; macros
are `unsupported_target`; `animation.set_cycle` stays on stage channels). A channel's
descriptor gives `edit_via` `animation.set_keys`, `writable`, its `interpolations` and its
admitted `value_bounds` (color channels are native fractions 0 to 1). Every key value, and
both handle points of every speed segment, must lie in those bounds, or the write is
`OUT_OF_RANGE` with `fx_id`, `parameter`, `channel` and `frame` and nothing changes; an ease
or constant segment stays between its keys and a speed segment inside the hull of its
points, so the curve stays in bounds at every frame. Each result adds `affected_fx_ids`
(every member of the effect's linked group) and `linked_group_id`, and the write is refused
when a member's column or the curve is locked (`locked`, `reason: curve_locked`). Deleting
an effect's keys leaves its other channels and its default value unchanged. A curve with
expression, file or similar-shape keys is listed with its keys marked unsupported, without
their text, and `animation.sample` refuses it with `unsupported_interpolation`.

### Expression keys

`animation.set_keys` writes two more key kinds on the `x`, `y`, `rotation`, `scale_x`,
`scale_y` and `scale` base channels of a stage object (not on offset-layer curves, weights,
`path_position`, `z` or effect channels, which refuse them with `unsupported_interpolation`,
`reason: expression_target`). An `expression` key `{frame, interpolation: "expression",
expression: {text, unit}}` drives its segment, up to the next key, with a text in the editor's
own expression language; `unit` is the unit the text's result is in, one of the channel's
`expression_units` in `animation.channels` (`inch`, `cm` or `mm` for x and y, `degree` for
rotation, `percent` or `factor` for the scales). A `similar_shape` key `{frame, value,
interpolation: "similar_shape", expression: {text}, offset_frames}` gives its segment the shape
of the text between the two key values. Each record takes only the fields of its kind; another
kind's field is `invalid_params` naming it. `$name` in a text stands for the native token of the
object `bindings: [{name, object_id}]` names, so a caller passes handles; the stored text and
`animation.keys` hold the native tokens (`table`, `col<n>`, `peg<n>`, `cam<n>`), and each key read
back lists its `expression.references` with their handles.

The worker checks every text with its own scanner before the editor's parser sees it: 1 to 4,096
bytes of printable ASCII, at most 1,024 tokens, 24 levels of nesting and 32 references, no text
after a complete expression (`parse_error`, `reason: trailing_tokens`), the editor's math
functions without `random*` (`invalid_params`, `reason: function_not_admitted`), `cycle(n)` with
an integer literal `n` of at least 1 and at most 32 folds in its segment, `pulse` lengths as
non-zero literals. References name `rotation`, the scales or `path_position` of an object that
exists in the sheet, `col<n>.cell` (lowercase, a column that exists: the number of the drawing
the column shows at that frame, which counts as reading the frame), or a curve of an effect,
`fx.<id>.<parameter>[.<leaf>][(frame)]`, which the editor's own checker for the sheet resolves
(the id is the effect's saved id, which is its default name; an effect or parameter the sheet
lacks, or a parameter that is no curve, is `unsupported_reference`, `reason: fx_reference`, and
an effect an expression names cannot be deleted: `has_dependents`); references to `x` and `y`
(whose value follows the user's length unit preference), `z`, shear, tilt, focus, aperture,
`volume` and `vertex(...)` are `unsupported_reference` with the reason. A similar-shape key
records the channel's first unit (`inch` on `x` and `y`) when it is written, so `cycle()` inside
its text is admitted; a key read from a scene that records none is `unsupported_function`,
`reason: unit_not_recorded`, until it is written again. The references of all expression curves
of a document
form a graph: a cycle is refused with `cycle` and `details.path` (the curves in order) before
anything is evaluated, a chain deeper than 8 curves or a curve whose one sample costs more than
100,000 nodes is `resource_limit`, and a document holds at most 1,024 expression curves. A written
segment must end at a following key, span at most 10,000 frames, and have a finite value at every
integer frame (`invalid_params`, `reason: non_finite`, with the frame). `animation.sample` on an
expression curve refuses more than 20,000,000 node evaluations (`resource_limit`) and stops after
2 seconds (`deadline_exceeded`). Reopening a package re-checks every expression and refuses
`invalid_package` with the cause. `render.preflight` adds the check `expression_evaluation`,
which evaluates every expression curve at every rendered frame within 50,000,000 node
evaluations and 10 seconds. A read-only scene's expressions are never parsed or evaluated by
the worker: its render report lists a curve outside the profile as
`expression_outside_profile` (blocking renders that reach its column, or every render for
another object), a file curve as `external_file_reference` and a SeExpr key as `external_code`.
The live twin `live.animation.set_keys` takes no expression keys and refuses them with
`unsupported_interpolation`, `reason: expression_keys_not_live`.

The `expressions` toolset (`--toolsets expressions`) adds two reads, which scene hosts also
answer for read-only documents. `expression.validate` takes the `keys` (and `bindings`) of an
`animation.set_keys` call on one channel and changes nothing: one diagnostic per key with its
`status` (`ok`, `parse_error`, `unresolved_reference`, `unsupported_reference`,
`unsupported_function`, `cycle`, `limit`, `non_finite`, `invalid_unit`, `missing_end_key`), the
native text, its references, the cycle path, depth, cost and `sampled` (the minimum and maximum
at every integer frame of the segment, and the first frame without a finite value; null for a
read-only document), plus `reference_units` (`length` mm, `angle` degree, `scale` and
`path_position` percent). `expression.dependencies` reports the reference edges of the sheet, an
object, a column or one channel (`direction` `incoming`, `outgoing` or `both`; paged by `offset`
and `limit`, at most 512) and each expression curve's `status`, `reason`, `depth` and `cost`;
`ignored` is always empty and `complete` always true.

Two writes of the `expressions` toolset change expression curves. `expression.bake` replaces the
expression and similar-shape segments of up to 64 channels (`targets`) inside `range`
(`start_frame` to `end_frame`, at most 10,000 frames) with keys sampled every `step` frames
(1 to 100) and interpolated `linear` or `constant`. Each baked segment must lie in the range
from its key to the next (`invalid_params`, `reason: segment_crosses_range`). Each `baked` row
lists the `segments_removed` with their text, `keys_created`, `sampled_frames` and the shared
`bake_report` (`sampled_range`, `max_abs_deviation` measured at every integer frame,
`exact_at`, `interpolation_lost`, `live_link_lost`, which is true for a baked expression: the
channel stops following what its text referenced). A channel with nothing to bake keeps the
revision. `expression.rebind` rewrites every reference to the object or column `from` so it
names `to`, in every expression curve of the sheet (`scope: {kind: "sheet"}`) or in listed
curves (`kind: "curves"`), and checks the result as `animation.set_keys` does (a rebind that
would close a reference cycle is `cycle`); `rewritten` lists each key's text before and after.
Rebind the dependents of an object before deleting it. The four expression tools take
`sheet_path` like the other scoped tools: references are local to their sheet, so each works on
the expression curves of the sheet it names. Reopen and `render.preflight` check the expression
curves of every sheet; a sub-xsheet's curves are evaluated at every frame of its own sheet.

File curves drive a stage channel from a numeric table, one row per frame (row k is frame k;
frames past the table read the channel default, as natively). `curve_data.import` reads one
file from the workspace or an input root (`not_found`; `invalid_asset` for a directory, pipe
or other non-regular file; `path_denied`): UTF-8
or ASCII text of at most 4 MiB, at most 100,000 data rows of the same 1 to 64 fields separated
by the declared `separator` of `format` (`comma`, `semicolon` or `tab`), its `header_rows` (0 or
1) skipped, `#` and empty lines skipped, each value `-?digits[.digits]` with at most 12
fractional digits and magnitude at most 1e6; anything else is `parse_error` with its `reason`,
`row` and `column`. The worker writes a canonical copy (content-addressed by SHA-256) in
private storage and never reads the source again; a document holds at most 64 curve data and
1,000,000 values, under unique names. An `animation.set_keys` key with `interpolation: "file"`
names `file: {curve_data_id, field, unit}` (field 0-based; `animation.keys` adds the 1-based
`field_number`); it is admitted where expression keys are, with the same units, and needs an
end key. `curve_data.inspect` lists each curve data's shape, field ranges, provenance (root,
path inside it, source digest and size), the file keys using it, whether its copy is intact
(`copy`), and on request a window of one field's values. `curve_data.remove` refuses curve data
a file key uses (`in_use`, with the users). Packages carry the copies as
`assets/curves/<sha256>.csv` under the manifest's `curves`; the scene file names
`$scenefolder/assets/curves/<sha256>.csv`, which a worker's reopen rebases onto its copy and
the editor decodes as it decodes level paths, so the package opens in the editor with its file
curves. Renders read every file key once before their render threads start.
`expression.bake` bakes file segments like expression segments.

`scene.properties.inspect` reports the stored output and preview blocks (range,
effective range at the current frame count, step, shrink, bpp, aspect export, frame rate),
the color-settings sync flag, column filters, background color, field guide, markers and
ruler guides in inches, and one `settings_scope` row per setting: whether it is scene data,
a project default, machine tuning or editor view state (safe area, viewer aspect guides,
camera box), and which tool edits it. `scene.output.set` changes only the blocks named in
`apply_to`; 128 bpp and linear color are not settable. Worker renders take their own
explicit settings and never read these stored ones: `render.preview`, `render.submit` and
`render.preflight` take `aspect_export` (`none`, or `letterbox`/`crop` with a ratio and an
optional fill color), and the preflight reports the written `output_width` and
`output_height`. `scene.guides.set` replaces the field
guide, markers or each ruler guide list; guides change no rendered pixel. `scene.create`
and `scene.settings` take an explicit `background_color`. Guides, the field guide ratio
and the aspect export ratio are saved at full precision.

`camera.list` pages through the sheet's cameras with their output and preview roles;
`camera.inspect` and `camera.update` take an optional `camera_id` (the output camera
otherwise) and report DPI per axis, square pixels and the interest rectangle. A
resolution change while an interest rectangle is set needs `interest_rect` (null clears
it), since the native resolution setter would drop it. `camera.create` takes an explicit
name, resolution and size; names are unique and never `Camera<digits>`, which native
code ties to the camera number. `camera.duplicate` copies curves, cycle flags and offset
layers independently. `camera.select` sets the output (render) and preview roles.
`camera.remove` refuses the last camera, needs a replacement for each role the camera
holds and `children_policy: "reattach_to_parent"` for stage children, and keeps camera
numbers packed: higher cameras are renumbered with their handles, curves and children,
and one with no stored name keeps the name it showed. Without packing, a gap reloads as
a phantom camera.

`column.create` appends a column or inserts it before `position`; `column.move` moves a
block of columns, in their current order, before a position of the original order. In
both, every column keeps its handle, stage object, parent, curves and FX links.
`column.update` sets `visible` (both flags) or `preview_visible` (renders) and
`camstand_visible` (viewer) separately, and `color_filter_id` (one of the scene's
filters). `column.delete` refuses a column whose FX feeds an effect until `fx_policy` is
`delete_exclusive` (removes the effects fed only by the column) or `disconnect` (keeps
them with an empty port), and a column with stage children until `children_policy` is
`reattach_to_parent` (children move to the column's parent with their local keys;
`report_frames` returns their world change). `column.duplicate` copies a level column in
its sheet: cells share the same levels, the stage object, its curves and offset layers
are copied independently, the parent is kept or set to the table, and
`fx_policy: "exclusive_branch"` also copies the effects fed only by the source; a macro
among those effects is refused with `unsupported_target` (expand it first), for
`delete_exclusive` too.
`column.kinds` lists every native column kind with the tools that create and delete it.

The cell tools are the `sheet` toolset (start the adapter with `--toolsets sheet`, or
enable it with `toolsets.enable`). They edit up to 64 level columns per call, all or nothing; rows are
zero-based frames valid at the call's `expected_revision`. `cells.set` writes explicit
runs of drawings and blanks without shifting (`overwrite: false` refuses occupied rows
with `occupied_cells`). `cells.clear` blanks an interval and keeps later frame numbers;
`cells.remove` deletes the interval and moves later cells up; `cells.insert` adds blank
rows and moves later cells down, leaving a column with nothing at or after the frame
unchanged. `cells.copy` copies exposure references (never drawings) to as many
destination columns, inserting or replacing, and `source_after: "clear"` makes it a move.
`cells.retime` applies one native timing function to the same interval of each column
(reverse, swing, step, each, reframe, increase, decrease or reset step, repeat, roll up or
down, time stretch); later cells of a column move with it. `cells.replace` swaps one level
for another, or explicit drawing pairs, inside an interval without changing timing. Rows
0 to 999999 are admitted everywhere, the native sheet's 1,000,000 rows: `column.expose`,
`column.cells` and the cell tools refuse a later row with `invalid_params` and
`details.reason: "frame_range"`, and a package saves any exposure inside it. Each call checks every column first: a locked, sound,
generator or sub-xsheet column, a missing drawing, a cell past frame 999999 or more than
1,000,000 stored cells refuses the whole call. The worker computes the result with its
own cell model, applies it natively, and compares every touched column with the model; a
difference is `partially_applied`. Results list each column's `cells_changed`,
`rows_delta` and cell range before and after. A `sheet_path` edits a sub-xsheet's own
sheet (see the `subxsheets` toolset). `column.expose` uses the same service.

`level.inspect` reports a vector, Toonz raster or RGBA level's interpretation `settings`:
`dpi_policy`, the image size, the native `dirty` flag, `hook_keys`, and for each of `dpi`,
`premultiply`, `white_transparent`, `antialias_softness`, `subsampling` and
`color_space_gamma` its `value`, whether it is `applicable` to the format, whether it is
`writable` now, and the `reason` when not (`not_applicable_to_format`,
`linear_raster_only`, `unsaved_level`, `read_only_level`, `locked_exposure`,
`read_only_document`). The rules are those of the editor's Level Settings: DPI, antialias
and subsampling for raster and Toonz raster, premultiply and white transparency for RGBA
only, colour-space gamma for linear (EXR) raster only, which no worker level is;
subsampling and gamma only on a level with no unsaved changes. With `include_usage: true`
it also lists the level's exposures in every sheet, nested sub-xsheets included: `cells`,
`columns`, `sheets` and up to 256 rows (`sheet_level_id` null for the top sheet, the
column, its lock and its first and last frame). The scan stops at 1,000,000 cells or 128
sheets and then says `complete: false`; no write relies on an incomplete scan.

The level lifecycle tools are in the `sheet` toolset. `level.settings.set` changes
settings all or nothing. A setting outside the format or the dirty rule is refused with
`unsupported_target` and `details {setting, format, reason}`, a read-only level with
`locked`, and any change while a column of any sheet that exposes the level is locked with
`locked`, listing those columns. Premultiply and white transparency are never both on:
turning one on while the other is on needs `coupling: "clear_other"` (`invalid_params`,
`coupling_required` otherwise; asking for both is `both_on`), and the result names it in
`coupled_cleared`. A DPI is always a custom DPI; it changes the level's size on stage
(`stage_size_in_before` and `_after`), never its pixels or the camera (`pixels_resampled`
and `camera_changed` are false); the result also gives the settings before and after,
`changed`, the `exposures` count and exposing `columns`. Setting the values a level has
changes nothing and keeps the revision. `level.rename` keeps the level's handle, cast id
and exposures, needs a name no other level has (`name_conflict`; matching is exact), and is
admitted under a locked exposure since no picture changes; renaming a level to its own name
keeps the revision. `level.duplicate` makes an
independent level: every drawing copied, the palette cloned, every setting, the hooks,
tags and cover copied, a new cast id, no collection, exposed nowhere (retarget exposures
with `cells.replace`); unlike the editor's Clone Level it loses no setting.
`level.remove` takes a required `exposure_policy`: `refuse` removes only a level nothing
exposes and otherwise answers `in_use` with the usage in its details; `clear` blanks every exposure
in every sheet without moving later cells; `replace` shows the same drawings of
`replacement_level_id` there, keeping timing, and refuses a replacement that lacks an
exposed drawing (`missing_drawing`) or has another format unless `allow_type_change` is
true (`unsupported_target`, reason `type_change`). Locked exposures refuse with `locked`,
and an object attached to a hook of an exposing column refuses `clear`, or a replacement
without that hook, with `has_dependents`. Removal takes the level out of the cast only:
no file is deleted (`files_deleted` is 0), collection memberships stay dormant as in the
editor, and its handle stops resolving. A sound source is removed the same way:
`refuse` answers `in_use` while any clip in any sheet plays it (each column's clip frames
are rows of the usage), `clear` removes those whole clips first (other sources' clips stay,
a locked column refuses with `locked`), and `replace` is `invalid_params` (reason
`sound_level`). A lip-sync analysis linked to the removed source answers `stale_analysis`
at `lipsync.apply`. `drawing.remove` takes the same kind of plan:
`exposure_policy` `{kind: "refuse"}` (the default), `{kind: "clear"}`, or
`{kind: "remap", drawing_id}` naming another drawing of the same level; the result lists
the exposures it rewrote and their columns. In short: `cells.clear` keeps
frame numbers and `cells.remove` shifts them; `drawing.renumber` renames drawings and moves
their exposures (`exposures: "follow"`, the default), while `exposures: "stay"` reorders: the
mapping must be a permutation of existing ids (`invalid_params`, reason `not_permutation`),
the artwork and hooks move among those ids and every cell keeps its id, so the sheet shows
the moved artwork (`exposures_now_showing_moved_artwork`), as the Level Strip drag does;
showing other drawings at some frames is `cells.replace`;
`level.remove` removes a cast entry, never a file; `level.duplicate` and `drawing.clone`
copy, while repeated exposures share one level.

`drawing.merge` (toolset `sheet`) merges up to 16 source drawings into one destination
drawing of the same format and never changes the destination's id, suffix, hooks or
exposures, the sources or any palette. `mode` `over` puts each source, in list order, above
the result so far; `under` puts each below it; `replace` (exactly one source) replaces the
content with a copy of the source's. Vector merges keep groups and paint and answer the
plan protocol of `vector.edit` (`dry_run`, `plan_digest`, `accept_losses`); a source of
another level keeps its style ids or maps them with `style_map` to existing destination
styles, and a style that would be missing is `unsupported_style` (reason
`missing_in_destination`, the styles listed). rgba8 sources must have the destination's
size, DPI and offset (`unsupported_target`, reason `raster_geometry_differs`) and are
composited with the native premultiplied over; they have no plan (`plan`, `plan_digest` and
`topology_digest` are null). Toonz raster is refused (`unsupported_type`, reason
`toonz_raster_merge`), because the editor's Merge Tlv Levels renumbers and loses suffixes.

The `raster` toolset edits rgba8 and Toonz raster drawings in place; every call is computed
on a copy, publishes only when a pixel changes (`changed: false` keeps the revision) and
returns `changed_rect`, `changed_pixels`, the `savebox` (computed for Toonz raster, the full
raster for rgba8) and the `content_digest`. Masks select pixels by their centres: a `rect`,
a `polygon` (even-odd, up to 1024 points) or, for Toonz raster, `styles` by `ink`, `paint`
or `ink_or_paint`, optionally `within` a rectangle. `raster.fill` with `mode: point` runs
the native flood fill: Toonz raster `target` `areas`, `lines` or `lines_and_areas` with
`empty_only`, `fill_depth`, `prevailing` and `region_defined_by_paint` all given (paint
prevails under the pure ink at the ends of each filled row, as in the editor; style 0
fills areas only), rgba8 a straight `color` written premultiplied with `fill_depth` and
`empty_only`. `mode: area` fills a mask: paint on every masked pixel that is not pure ink
(`empty_only`: unpainted ones), ink on masked inked pixels, or the colour behind the masked
rgba8 pixels. The options of the other format must be null (`invalid_params`, reason
`options_format`). `raster.area.clear` clears a mask as the Selection tool's Delete does,
by `channels`: `all`, or for Toonz raster `paint_only` or `ink_only` (ink 0, tone 255,
paint kept). 16-bit and float rasters are `unsupported_precision`; a drawing a locked
column shows is `locked`. Neither is a brush or eraser.
`raster.area.copy` copies a source drawing's masked pixels into a target drawing through
`transform` (target = transform x source, pixel units; determinant at least 1/256, each
column at most 16 long, else `unsupported_transform`): a move (`source_after: clear`, same
drawing only), a duplicate, a paste between drawings or, with `compose: over`, the native
over. Each target pixel whose centre maps into a selected source pixel takes it:
`closest_pixel`, or `triangle` (rgba8 channels interpolated; Toonz raster tone
interpolated with the ink and paint of the nearest pixel); an integer translation is
`exact`. `palette_mapping` is `identity` (Toonz raster in one palette), `explicit` (a map
covering every style the selection uses, to paged target styles; `unsupported_style`
reason `missing_in_map` lists the rest), `flatten` (Toonz raster into rgba8 at
`palette_frame`, solid styles only) or `none` (rgba8); rgba8 into Toonz raster is refused.
The target's size and palette never change: selected pixels that land outside are the
loss `clipped_pixels`, previewed with `dry_run` and accepted with `plan_digest` and
`accept_losses`. The result reports `selected_pixels`, `clipped_pixels`, `target_rect`,
`styles_used` and the changed drawing's digest and savebox.

`level.canvas.resize` (toolset `sheet`) changes the canvas of every drawing of an rgba8 or
Toonz raster level to `width` by `height`: each drawing gets a new raster of the empty pixel
with the old one copied in at the `anchor` (nine points, as the editor's Canvas Size)
plus a pixel `offset`, never resampled. DPI, drawing ids, exposures, the palette and the
camera stay; `camera_fit` is what the editor's Set Camera would write, for
`camera.update`, and `artwork_offset_in` is how far the artwork moves on the stage, for
the object tools. `hook_policy` is required: `follow_artwork` moves every hook key with the
artwork, `keep_coordinates` leaves them (the loss `hooks_left_behind` when the artwork
moves). Non-empty pixels outside the new canvas are the loss `cropped_pixels`, counted
per drawing. Every replacement is prepared before the first change, so an allocation
failure or the 10 s deadline changes nothing; `dry_run` returns the plan, whose digest
also covers each resized drawing's digest, so a drawing edited since the preview is
`plan_changed`. A failure after the first replacement is `partially_applied` with
`committed_drawings`. Vector levels are `unsupported_level`, 16-bit and float levels
`unsupported_precision`, drawings of another size `unsupported_level` (reason
`mixed_size`).

`scene.save_copy` writes a new package directory containing `scene.tnz`, its
artwork, and a hash manifest. It checks every saved drawing through the native
reader and compares palette styles, pages, and keys before publishing. Existing
destinations are rejected. Each artwork level must contain at least one drawing;
an empty scene is allowed. Packages are limited to 256 MiB; before artwork grows,
the worker checks limits of 256 levels, 4096 drawings, and a separate 256 MiB
aggregate estimate covering raster and vector frames plus conservative overhead
for frames, palette pages, styles, and keyframes. This estimate is an admission limit,
not a bound on process memory.
The manifest also records the saved sheet: each saved column's kind, name,
preview and camstand flags, lock, opacity, colour filter, parent and a digest of
its cell runs; every camera's size, resolution, interest rectangle, parent,
output and preview roles and a digest of its curves; the output and preview
settings, background, field guide, markers, ruler guides and colour filters; and
each level's interpretation settings. The package is reopened before it is
published and any difference is refused with `invalid_package`, whose details
name the `section` and the first differing `path`. The native saver writes no
empty column after the last used one; `trailing_empty_columns_dropped` lists the
handles of those columns, which the reopened scene does not have. Camera sizes in
inches are written at full double precision, so a size set through `scene.settings` or
`camera.update` reads back exactly after a reopen.
Native PLI encoding quantizes stroke coordinates and widths, and PNG encoding
can change premultiplied RGB values by one code value. These files are editable
native representations, not bitwise copies of in-memory drawings. Saved raster
levels use explicit custom DPI to preserve authored physical size, including
fractional DPI that PNG metadata alone cannot represent exactly.

`scene.save_preflight` plans the same save without writing anything. It takes
`document_id`, `expected_revision`, `directory` (a workspace path, or a path relative
to an output root named by `root`) and `offset`/`limit` (default 64, at most 128) for
the dependency page. All ten checks run, in order, each `{name, state: pass | fail |
unknown, code, detail}`: `document` (the save's scene validation), `root`, `path` (no
link or case variant on the way), `parent` (exists, is a directory, writable),
`collision` (the destination is absent now), `filesystem` (whether the volume renames
without replacing: `unknown` when not known in advance, a failure after a refused
publication on that volume, and a failure for a workspace destination on another
volume), `space` (free bytes at least the upper bound plus 64 MiB), `size` (at most
8,192 files; `unknown` when only the upper bound exceeds 256 MiB), `journal` (the package
will be registered) and `external_paths` (no dependency keeps a path outside the
package). A failing check is a result: `ready` is false and `first_failure` names it.
`plan` gives the `location`, `staging` (`private_rename` in the workspace,
`private_then_copy` in an output root), `save_mode: self_contained`, `files_estimate`,
`bytes_estimate {upper_bound, known_bytes, encoded_bytes_bound}`, `free_bytes` and
`same_volume_as_workspace`. The bound adds the copied sound files' sizes to the native
drawing estimate plus 4 KiB per file and allowances for the scene file, hooks and
manifest; it is never below what the save writes. `items` lists each dependency with
its `package_path` and `source` (`memory`, `private_copy` or `not_packaged`), and
`not_contained` the fixed list of what a package never holds. The preflight does not
reserve the destination: the save checks the revision and refuses a destination that
appeared since. A read-only document is refused as `unsupported_target`
(`details.reason: read_only_document`, `details.next: scene.import_plan`).

The `shared-library` toolset reads granted shared roots and never writes to them.
`shared.roots` reports each role's grant, availability and native layout.
`studio_palette.list` pages one folder (at most 8192 entries, 256 per page):
subfolders, then `.tpl` palettes with the palette id read from the first 64 KiB.
`studio_palette.inspect` reports a palette's id, `sha256:` file revision,
lock and read-only state, pages and up to 128 styles per page with their link
state (`source`, `on`, `off` or `malformed`). `studio_palette.find` scans the
palette roots for an id within 20,000 entries, depth 16, 8192 files, 256 MiB and
30 seconds; a scan that hits a bound or skips a symlink reports `partial`, and
duplicate ids are listed rather than resolved. `library.list` and
`library.inspect` report each template or pose set's sidecar identity:
`not_recorded` when there is none, never an invented id; `malformed`,
`kind_mismatch` and `duplicate_id` otherwise. `library.inspect` lists every
dependency file with its location (`item_folder`, `library`, `outside_library`
or `unresolved`) and digest, plus a `dependency_digest`; files outside the
Library are never read. `library.thumbnail` returns a template icon or one pose
thumbnail re-encoded as PNG of at most 512 pixels. Listings carry a
`listing:` revision; folders that change while listed return
`revision_conflict` with `details.scope: "listing"`. Names and paths are
root-relative with forward slashes, NFC, and segments of 1–120 characters;
hidden entries, symlinks and junctions are skipped and counted, never followed.

Every studio palette, template and pose-set file is hashed, copied privately and
parsed by a short-lived helper process of the same executable, never in the
worker. Palettes are limited to 4 MiB, 4096 styles and 128 pages; templates to
16 MiB and 256 levels; pose sets to 4 MiB and 1024 poses. A helper that crashes,
runs past 10 seconds or exceeds 1 GiB of memory is stopped; the call returns
`unsupported_palette` or `invalid_library_item` with `details.cause` set to
`crashed`, `timeout` or `memory`, and the worker and its documents remain
available. A file the native parser rejects returns the same code with
`details.cause: "rejected"`. Each parse adds about half a second.

Five `shared-library` tools bring studio palettes into level palettes and manage
the native links of level styles; they change only the document, never a shared
file. `palette.studio.load` takes a pinned source (`root`, `path`,
`expected_file_revision`; a changed file returns `revision_conflict` with
`details.scope: "shared_file"`) and a `mode`: `merge` appends the source's styles
and pages as the editor's Merge does (a page named `colors` takes the palette's
file name), `replace` assigns them by style id as Load into Current Palette does
and is refused when the level palette has more styles than the source or either
palette is animated. `link: "on"` binds every copied style to the source as
`+<palette id>-<style id>` (the editor refreshes such styles whenever it loads the
level, and the id must name exactly the pinned file in a complete scan of the
palette roots, otherwise `duplicate_identity`), `off` as `-<palette id>-<style
id>`, and `none` makes an isolated copy without link names. Sources must hold
only native solid styles and are never cleanup palettes. `palette.links` reports
each style's link and resolves up to 16 palette ids per page against the roots
(`resolved`, `missing`, `duplicate`, `style_missing`, `source_not_solid`,
`root_unavailable`, `scan_incomplete`, `unreadable`), with the source color and
whether it differs. `palette.link.set` switches styles `on`, `off` or `none`
(animated styles cannot be switched on); `palette.link.update` copies the colors
of linked styles from pinned sources, every linked palette id pinned exactly
once. `palette.reference_colors.apply` sets the RGB of unlinked solid styles in
one step and keeps their ids and alpha. `palette.update_style` refuses a style
linked `on` and marks an `off` copy as edited; `palette.clone_style` makes an
unlinked copy. Saved packages keep link names, original names and the edited
flag.

Four core tools manage a level palette's colour model, the reference image the
editor's Load Color Model attaches. `palette.color_model.set` takes a PNG from the
workspace or an input root (at most 16 MiB and 8192 pixels a side), keeps a private
copy named by its hash, and runs the editor's own loader: `behavior: "keep_palette"`
only attaches the image, `replace_palette` makes the palette from the image's
colours (refused for an animated palette), `add_colors` adds them on a new
`color model` page; `pick` is `every_color`, `integrate_similar` or `chip_grid`
(with the grid colour, line width and chip order; the grid must not touch the
image's edges). `palette.color_model.repick` re-reads the colour under each picked
position of `frame`, `palette.color_model.remove` detaches the image and keeps the
styles, and `palette.color_model.inspect` reports the image's `asset_revision`
(null when it cannot be read), size and picked styles. A missing or non-PNG image is
`asset_unavailable` before any change. A saved package carries the image as
`assets/level-<n>-color-model.png`, which its palette names through
`$scenefolder`, and the reopened palette is checked against the image's hash. The
native commands run on a private palette handle and leave no undo steps.

Three tools add files to a studio palette root and never replace one; they need
the role granted with `--shared-write` (otherwise `path_denied` with
`details.reason: "write_not_granted"`) and the `file` grant.
`studio_palette.publish` writes a document level palette and
`studio_palette.import` a `.tpl` palette or a vector `.pli` level's palette
(from the workspace or an input root) as `<folder>/<name>.tpl` with a new palette
id `<unix seconds>_<19 random digits>`; every style becomes a source style of
that id and any link it had is reported in `dropped_links`. Only solid,
unanimated, non-cleanup palettes are written. `on_collision: "reject"` refuses an
existing or case-folded name with `already_exists`; `suffix` counts up trailing
digits as the editor does (`Hero` becomes `Hero2`). The file is written natively
in a `.gz-stage-*` folder beside the target, reloaded by the parse helper and
compared, then moved to a name that did not exist. `studio_palette.folder.create`
makes one folder; an existing folder of that name returns `created: false`. Each
write holds `<root>/.groundzero.lock` (created exclusively) while it commits;
another holder returns `locked` with `details.kind: "shared_lock"` and the
holder, and a lock is reclaimed only when it names this host and a process that
no longer runs. `shared.consumers` lists the open documents whose styles link
to a palette id (or, for `kind: "library_item"`, scene files that record an
item id) and scans the shared roots, the workspace and the input roots for
`.tpl` files that link to it; its completeness is always `partial`, because
unopened scenes elsewhere and `.pli` palettes are not seen.

In-place studio palette writes are previewed first. `studio_palette.preview`
takes a `request` (`operation` plus the write's own arguments) and returns the
`plan` (targets with current and planned revisions, the recovery entry, style
changes, the known consumers with their digest, required acknowledgements and
warnings) and its `plan_digest`; it changes nothing and refuses whatever the
write would refuse. `studio_palette.update` replaces a studio palette with a
level palette, keeping its id (every style becomes a source style of it) and
refusing a level palette with fewer styles; `studio_palette.reference_colors.apply`
sets the RGB of the file's own solid styles and keeps alpha;
`studio_palette.move` renames or moves a palette or folder within its root
(`expected_revision` is the file's `sha256:` or the folder's `tree:` revision,
which a preview with a wrong value reports as the `revision` detail) and never
replaces a name; `studio_palette.delete` moves the file into recovery and, with
`on_known_consumers: "reject"`, refuses a palette that open documents or scanned
files link to (`in_use`). Each takes `write_policy: "write_through"` and the
preview's `plan_digest`; a plan that no longer holds returns `revision_conflict`
with `details.scope: "plan"`. Replaced and deleted bytes are kept as
`.groundzero-recovery/<UTC>-<op8>/<path>.gzrecovery` in the root, never purged
by the worker and invisible to palette listings. A running editor that holds the
palette in memory can still overwrite the change when it saves.
`studio_palette.folder.delete` removes an empty folder (only the .DS_Store,
Thumbs.db or desktop.ini files of the system may be in it), never `Global Palettes`.

Library templates are written the same way, under `--shared-write library`.
`library.publish` writes a document's root sheet as `templates/<name>.tnz` with
its sidecar `<name>.libinfo` and, with `thumbnail_artifact_id` (a PNG frame of a
render job this worker still holds; `artifacts_unavailable` after `job.discard`),
the icon `templates/sceneIcons/<name> .png`. The document is first saved and
verified as a private package; its files go into a level folder
`<name>_r<revision>` (the name in ASCII letters, digits, space, dash and
underscore) that the scene names as `$scenefolder/<folder>/...`, so no template
refers to anything outside the Library. Before any Library file changes, the
staged template is reopened from its private copy in a scene host and must load
every level with the document's sheets, levels, frames, effects and drawings
(`reopened` in the result); otherwise the call returns `invalid_package` with
`details.stage: "reopen"`. `target.mode: "new"` creates an item with
a new id at revision 1 (`on_collision` `reject` or `suffix`, the native numbering)
and never overwrites; the item becomes visible last, when its `.tnz` appears.
`target.mode: "new_revision"` takes the `item_id`, `expected_item_revision`,
`expected_file_revision`, `write_policy: "write_through"` and the `plan_digest` of
`library.preview`: the new revision gets a fresh level folder, the earlier ones
stay for scenes that still read them (listed in the sidecar as
`supersededLevelFolder` elements, which the editor skips), and the previous
`.tnz`, sidecar and icon are kept in recovery. `library.rename` moves the sidecar,
icon and template to a new name, keeping id, revision and level folder;
`library.delete` moves the template, sidecar, icon and the level folder into
recovery, except a folder another item's sidecar claims, which stays and is
reported, and refuses an item a scanned scene names unless
`on_known_consumers: "proceed"`. Every result lists the files it touched with
their revisions (`shared_files` in `effects`), the recovery entries and the known
consumers, whose completeness is always `partial` (`unconfigured_projects`: other
projects are never scanned). A failing step undoes the earlier ones and returns
`partially_applied` with `outcome: "rolled_back"` (or `partial` with the files
that could not be restored).

Pose sets follow the same rules in `poses/`. `library.pose_set.publish` writes the
document's pose library as `poses/<name>.tposes` with its sidecar (kind `poseSet`),
reloaded in a parse helper before the commit; `target.mode: "new_revision"` takes the
plan of `library.preview` (`operation: "library.pose_set.publish"`) and keeps the
previous file in recovery. Worker poses carry no thumbnails. `library.rename` and
`library.delete` take `kind: "pose_set"` for a pose set (the default is `template`).
`library.pose_set.load` merges a pose set, read at `expected_file_revision` and parsed
in a parse helper, into the document's pose library as the editor's Load Pose Set
pairs poses: the k-th pose named N of the set with the k-th scene pose named N.
`collision_policy` `refuse` returns `name_conflict` with the paired names,
`replace_same_name` replaces them in place and `skip_existing` keeps the scene's;
unpaired poses are added at the end. A document without a base pose needs
`base_policy: "adopt_when_missing"`, which takes the set's base. Thumbnails in the set
are dropped and counted (`thumbnails_dropped`); the merged library is admitted like
any pose library or the document is left unchanged.

A template is inserted in three steps that reuse the import path.
`scene.open_read_only` takes `library_item` (`kind: "template"`, `name`,
`expected_file_revision` and `expected_dependency_digest` from `library.inspect`)
instead of `path`: every file of the item is copied into the scene host's private
folder, each checked against its pinned revision (`revision_conflict` with
`details.scope` `shared_file` or `dependencies` otherwise), and the copy opens with
`library_origin` (item id, kind, name, revision, file revision, dependency digest) in
the result. `scene.import_plan` and `scene.import_editable` make an editable document
whose import provenance names the item (`library_origin` in its `source`); external-code and
file-resource effects are the accepted loss `fx_not_admitted`. `library.insert` takes
that document as `source_document_id` (with `source_revision`) and inserts a private
verified copy of its scene as a new sub-xsheet `name` at `column_index` and
`start_frame` of the root sheet or of `sheet_path`, with `camera` `keep_source` or
`match_parent` and `level_collision` `rename` or `reject`; levels are copied under new
ids, never linked. The definition records the item as a snapshot and its levels as
local copies (saved as the native `libraryOrigin` attribute). The result lists
`level_map`, `dropped_source_data`, `copied_file_residues` (always empty) and
`item_current_revision`, the item's revision in the Library now, for information.

Every shared write (studio palettes, Library, brush presets and brush resources)
records a journal intent before its first file effect: the root's role, each path it
may change with the revision expected before and planned after, and the recovery
folder. `operation.status` of such a write reports a `verdict` in any state, judged
from the files as they are now: `applied` when every path holds its planned
revision, `not_applied` when every path holds its expected one, `mixed` otherwise,
with each path's `found` (`planned_revision`, `expected_revision`, `other` or
`absent`) in the verdict's `shared_files`; a worker that does not hold the root
reports `not_checked` and leaves the operation for one that does.
Each staging folder or file such a write makes in the shared root (`.gz-stage-`,
`.groundzero-stage-` for brush writes) is recorded as it is made; when the writer is
lost, the next worker granted `--shared-write` on the root removes those still
there, never through a link, and lists them in the verdict's `staging_removed` (or
`staging_left` when one cannot be removed); until then the operation stays
unreconciled.

User scenes open read-only in the `core` toolset. `project.list` lists the read
roots (the workspace and each `--input-root`) and the native projects under them,
at most depth 4, 20,000 entries and 10 seconds per call, paged at 64. A folder is
a project when the native project-file search finds a file in it; the row names
that file, its format (`otprj`, `prj63ml`, `prj6`, `prj` or `tahoma`), a `sha256:`
revision (files over 1 MiB are listed unhashed with `status: "too_large"`) and up
to 8 `alternates`. Project files are never parsed by the listing. Hidden entries
and symlinks are skipped and counted, and the workspace's runtime, render and
worker project folders are not listed. `project_id` hashes the canonical project
file path; a worker accepts only ids it returned. Listings carry a `listing:`
revision and refuse a stale `expected_listing_revision` with `revision_conflict`.
The editor's project roots and `TOONZPROJECTS` are never consulted.

`scene.open_read_only` opens a `.tnz` of at most 64 MiB from a read root with an
explicit `project_id`, or `standalone` for none. It finds the scene's `scenes.xml`
by walking up to, never beyond, the read root that holds the scene. By default the
selected project must match that native binding (`standalone` matches when there
is no `scenes.xml` within the roots); otherwise the call returns
`project_mismatch` with `details.native_binding` (`differs`, `outside_roots`,
`unresolved_name`, `unreadable` or `none_within_roots`) and the native project's id
when there is one. `project_binding: "override"` opens with the selected project
anyway and reports `binding: "override"`. The scene is copied and loaded in its own
scene host process: the same executable, holding only that document, with the
project's file-path rules, no media tools and no shared roots. The result reports
the source revision and `source_fingerprint`, the project folders with their
resolved paths (`null` with `authority: "outside_roots"` for a folder outside the
roots, which is never read), counts, every unsupported item in `content` and the
render admission in `render`. The motion-path and rig checks `scene.import_plan` runs
also classify the scene: a refusal (a closed spline or one with thickness, a path
consumer with offset layers) is a `scene` row with reason `motion_path_outside_profile` or
`rig_outside_profile` that blocks every render. A worker holds at most 4 read-only documents; each
also counts toward the 32-document limit. Opening is a write: retry with the same
`operation_id` to get the same document.

The host loads each level itself and records why one did not load: `missing`,
`forbidden` (outside the roots), `partial`, `unsupported_samples`, `failed` (a
reader error or a first frame over 16,384 pixels per axis or 268,435,456 pixels),
`creator_forbidden`, or `not_applicable` for formats this profile does not load
(PSD, movies, EXR, SVG and mesh levels). A scene is refused with `scene_limit` past
16 nested sub-xsheets, 1024 sheets, 9999 columns per sheet, 4096 levels,
1,000,000 drawings, 4096 effects per sheet or 16,384 per scene (column FX are bounded
by the column limit instead), 16,384 stage objects per sheet or 65,536 files read;
`invalid_scene` with `details.cause: "rejected"` carries the native parser's message,
for example for a cell past row 999,999 or an effect id this build does not know.
Scene loading has one known performance limit: the native reader lists a sequence
level's whole folder for every such level, so thousands of sequence levels sharing
one folder load in quadratic time (about 4000 of them pass the 60 second open
deadline, while the same levels in folders of their own open in seconds). A host that
crashes, takes more than 60 seconds to open or 30 seconds to answer a read, or
exceeds 2 GiB of memory is stopped: an open returns `invalid_scene` with
`details.cause` `crashed`, `timeout` or `memory`; afterwards the document stays
listed with `host_state: "lost"` and every call on it returns `scene_host_failed`
until `scene.discard` removes it. The worker and its other documents keep serving.
A host ends with its worker: on macOS and Linux it exits when its parent process
goes, and on Windows the worker holds it in a job object that closes with the worker.

A read-only document's revision is always `"0"`. `scene.summary` (with optional
`include_drawings: false` and paging, see below), `camera.inspect`, `level.inspect`, `cast.list`,
`cast.usage`, `cast.organization`, `scene.dependencies`, `scene.validate`, `fx.graph`, `scene.inventory`,
`scene.source_status`, `column.cells`, `drawing.inspect`, `palette.inspect`,
`palette.pages`, `palette.style.sample`, `fx.parameter.get`, `animation.channels`, `animation.keys`,
`animation.sample`, `expression.validate`, `expression.dependencies`, `vector.inspect`, `vector.structure`, `vector.opacity.inspect`,
`raster.read_pixels`, `render.preview`, `render.submit` and `drawing.analysis.submit`
run in its host; the job and
artifact tools follow the job. Reads that decode drawings first re-check that level's
pinned files and return `source_changed` if one changed.
Production reads report `profile: "native-read-only-v1"`; cast rows add `kind`,
`load_status` and `cover_status`, dependency rows add `pinned`, and `scene.validate`
adds `unsupportedColumn`, `externalCodeFx`, `fileResourceFx`, `missingDependency`,
`forbiddenDependency`, `levelLoadFailed`, `unrecognizedSceneData`, and the info
advisories `authoringRangeExceeded`, `frameRateMismatch` and `resolutionMismatch`
(the scene's frame rate or camera differs from its project's scene defaults).
`scene.dependencies` also lists sound files (`sound`), hook files (`hook_sidecar`),
texture images (`texture`; shipped library textures are `unsupported`), the project's
raster drawing palette (`raster_drawing_palette`) and FX file resources
(`fx_file_resource`). `fx.graph` gives every effect an `admission`:
`class` (`internal` for the eight hidden types the scene builder and renderer make,
such as `affineFx` and `timeShuffleFx`), whether it renders, and the authoring ranges
a builtin effect exceeds;
effects outside `builtin-2d-v2` are described without parameters; `sheet_path`
describes a sub-xsheet instance. Every other tool returns `read_only_document` before
it reaches the host: `details.reason` is `mutation` for writes, including
`scene.save_copy`, and `not_qualified` for reads not yet available, with
`details.slice`.

`scene.import_plan` plans importing a read-only document as an editable package,
in its host, decoding and writing nothing. It re-checks the pinned sources first
(`source_changed`) and refuses an editable document with `unsupported_target`
(`details.reason: "editable_document"`). Every item the editable profile cannot hold
falls into one loss kind with its `effect`, a `count` and up to `sample_limit` (1-16,
default 8) samples naming its level, column or effect handle: `unrecognized_scene_tag`
(dropped: a top-level tag past the editor's 256-tag or 64 MiB keeping limits), `sub_xsheet` (its cells are cleared and
its sheet is not imported; what lies inside goes with it), `fx_not_admitted` (an
effect outside `builtin-2d-v2`, external code or a file resource, removed with its
links bridged from its first input), `fx_value_out_of_range` (values clamped into the
authoring ranges), `level_not_admitted` (removed and its cells cleared; `detail`
starts with the reason: `format`, `drawing_limit`, `raster_size` or
`palette_limit`), `level_load_failed`, `empty_level`, `raster_depth_reduced` (16-bit
and float rasters become 8-bit RGBA), `style_not_admitted` (linked styles and
classes outside `styles-v1` become solid styles of their main colour), `column_not_admitted` (palette,
mesh and sound-text columns), `exposure_not_admitted` (cells naming a drawing the
level lacks) and `library_origin` (Linked Library and studio palette links).
`kept_opaque` lists what the import does not lose and does not interpret: a
`scene_tag` is a top-level scene tag the editor does not know (`kept_in: "scene"`, with
its `bytes`), which the editable scene holds verbatim and every save writes back
unchanged; a `nested_tag` is a tag a native loader skipped below the top level, named by
its path from the root tag (`kept_in: "source_copy"`): the editable scene does not hold
it, the attached source scene holds it byte for byte. The same list is in the job
record's `import`, in the provenance (nested tags) and in `scene.summary`
(`kept_opaque`, for an open read-only document `source_file`); a package records the
digest of its kept scene tags as `opaque_sha256` and `scene.open` refuses one whose
scene does not match it. No loss kind covers it, so `accept_losses` never names it.
`left_in_source_copy` is the other half, what the import does lose from the editable
scene and keeps only in the attached source copy: `{count, truncated, items, recover}`,
one item `{node, id, name, loss, detail}` for every effect, column or level the
editable profile does not admit (`node` is `effect`, `column`, `level` or `scene_tag`;
`loss` the loss kind above that removes it: `fx_not_admitted`, `column_not_admitted`,
`sub_xsheet`, `level_not_admitted`, `level_load_failed`, `empty_level` or
`unrecognized_scene_tag`; `name` is null for a column, `id` for scene data; `detail` is
the plan's own reason, such as the effect's type), at most 512 of the `count` (then
`truncated` is true). `recover` gives `source_copy`, the file inside the package that
holds every listed node unchanged (`provenance/source-scene.tnz`), and the two ways to
get a node back: open that file in the OpenToonz editor (`open_in_editor`), or import
the original scene again once the node can be admitted (`reimport`). `id` is the handle
the classified source document gave the node: the read-only document's own in the
plan, the import's own snapshot in the job record, the provenance and `scene.summary`,
so a node is found by its `name` and `detail` in the source copy. The same record is in
the job record's `import` (null until it completed), in the provenance of the adopted
document and of every package saved from it, and in `scene.summary`
(`left_in_source_copy`, null for a document that is not an imported package).
`palette_mappings` states per kept vector or Toonz raster level what the import does
to its palette: `styles`, `kept`, `converted_to_solid` (each `{style_id, kind,
native_tag}`, `kind` one of `non_solid`, `studio_linked`, `animated_non_solid`; at
most 256 rows over all levels, `converted_total` counts every one) and
`studio_links_dropped` (the palette's own studio palette link).
`blockers` refuse the import whatever the consent: `profile_limit` when the kept
content would pass 256 levels, 4096 drawings, 4096 columns, 1,000,000 cells or
256 MiB (never truncated), and `unclassified` for anything no rule names, including
a refusal of the motion path, rig, hook, storyboard or sound checks. `conversions`
counts the lossless changes, `estimate` sizes the result, `source_copy` is always
`attach` (the original scene file goes into the package), and `plan_digest` covers
the source fingerprint and every item's handles, so a changed source or plan reads
as a different digest.

`scene.inventory` pages through a document's `sheets`, `columns` or `stage_objects`,
128 rows a page and at most 65,536 rows a section (`reasons: ["row_limit"]` past
that). Every row carries `sheet_path`, the instance path of `{column_id, level_id}`
steps from the top sheet; a sub-xsheet exposed twice is two sheet rows with one
`level_id` and `instance_count: 2`. With `sheet_path` the columns and stage objects of
that instance are listed, and the sheets below it. Names repeated within a sheet are
`duplicate_name`. Child-sheet column handles name inventory rows; column tools accept
top-sheet columns only. It works on editable documents too and never creates objects.

Every tool that takes a name states its limit in its input schema, and the dispatcher refuses
a longer or malformed name as `invalid_params` before the tool runs: 1 to 128 Unicode
characters without NUL for scenes, levels, columns, pegs and sound sources (as for palette
pages and styles); 1 to 256 without NUL or control characters for effects, macros and offset
layers; 1 to 256 without NUL for motion paths. The native level set can list one level twice
when a scene repeats a level's name; `cast.list`, `scene.dependencies`, `cast.usage` and the
counts of `scene.open_read_only` list each level once, by its handle, and two levels may share
a name.
`scene.source_status` re-checks every file pinned at open and reports each change as
`modified`, `replaced` (a new file in its place), `missing` or `unreadable`, with
`state: "missing"` when the scene file itself is gone; editable documents return
`unsupported_target`. Its `verification` says what was compared:
`content_checked_files` were compared by content as well, `metadata_only_files` by size,
time and file id only, with the first 64 `metadata_only_paths`. On volumes with coarse
timestamps (HFS+: one second, exFAT: ten milliseconds) a same-size rewrite in place
within one tick is detected for content-checked files only.

`project.inspect` with a `project_id` from `project.list` parses that project file in
a parse helper (10 seconds, 1 GiB) and returns its format, version, file-path rules,
scene defaults, alternates and folders with `authority` (`workspace`, `input_root`,
`outside_roots` with no path, `unresolved`, or `scene_dependent`); the file is hashed
before and after. `project.scenes` lists the folders and `.tnz` files under the
project's scenes folder, or a `folder` inside it, at most depth 8, 20,000 entries and
10 seconds, 128 a page, with a `listing:` revision. A scenes folder that is
scene-dependent, outside the roots or missing gives `scenes_folder: null` and an empty
page with `reasons: ["unreadable"]`. `standalone` has no project file and returns
`invalid_params` from both.

Read-only renders produce PNG only (MP4 returns `render_unavailable`). A render is
refused with `render_blocked` (by `render.preview` and `render.submit` alike), listing at
most 64 `blockers`, when the scene holds an external program, an effect that reads files,
or a texture outside the roots anywhere, or when the current output reaches an unsupported level, column or effect,
or a shipped library texture; a camera without a finite positive size and DPI also
blocks. An effect is built in when the application's own code declares it, whatever its
identifier is called; one declared at run time (a plug-in or shader effect), an identifier
the application does not register, an effect that runs a program the scene supplies (a
SeExpr document, Neural Style) and an external-program effect are `external_code`. A
rendered level whose file is missing or did not load fails the
`dependencies` check first and returns `missing_dependency`. `render.preflight`
reports all of these for a read-only document, with the worker's own lane and
retention checks. Every file the scene reads is pinned at open by size, nanosecond
modification time and file id; each regular file up to 64 MiB is also pinned by a
SHA-256 of its content while the scene's content-pinned total stays within 512 MiB (the
open result's `content_pinned_file_count`). A render re-checks the pins before it starts
and before it publishes, and a read that decodes drawings re-checks that level's pins;
each returns or fails with `source_changed` when a source changed. Results report
`snapshot_inputs: "linked-source-stat-pinned"` and the `source_fingerprint`.
`scene.discard` stops the host and removes its private copy and outputs; it is
refused with `render_busy` while one of the document's jobs is running.
`automation.list_documents` reports each document's `access` and `host_state`.

`scene.save_copy` registers each package in the workspace journal by the SHA-256
of its exact `manifest.json` (`package_id: "package:<hex>"`, `registered`). `scene.open`
and `scene.package_info` admit a package by that registered content, wherever it
now lies inside the workspace or an input root and whichever worker of the
workspace saved it: the manifest must hash to a registered id, and every file must
match the registered manifest. There is no other admission and no per-worker
package count. `scene.open` copies the files into the worker's private storage,
checking each while copying, and loads only the copy, which goes with the
document; this holds for a package the same worker just saved. Results and the
journal name a package's place as `location {root, path, input_index,
root_sha256}`: `root` is `workspace` or `input` (with the input root's index and
the SHA-256 of its canonical path), `path` is relative to it, and no absolute path
is recorded. The result says how it was admitted (`admission`: `this_worker`, saved
by this worker, or `workspace_registry`), `location`, `package_id`, `relocated`
(moved since it was saved),
`published_by {worker_instance_id, current}` and `provenance`. Editing the
manifest cannot authorize a changed scene. Refusals are `unregistered_package`
with `details.reason` `not_registered` (another workspace, or never saved),
`manifest_changed` (another manifest is registered at that place) or
`registry_expired` (beyond the newest 4,096 registrations), `details.next:
"scene.import_editable"` and `details.hint: "scene.open_read_only"`; a changed,
missing or unlisted file is `invalid_package`. Saved files remain available for
normal application use after the worker exits. Render jobs use separate copies
of the scene and artwork. This process isolation is not an operating system
sandbox for native image readers, and the workspace must not be modified
concurrently by another process.

`scene.import_editable` turns a read-only document into an editable copy. It takes
the `plan_digest` of `scene.import_plan` and `accept_losses`, the loss kinds the
caller consents to, and refuses before any job exists: `plan_changed` (with the
current `details.plan_digest`) when the source or the plan moved, `import_blocked`
(with `details.blockers`) when the plan has a blocker, and `losses_not_accepted`
(with `details.missing`) unless every loss kind of the plan is accepted. It then
starts a `scene_import` job in the document's host on the render lane (one active
render or import job per worker, hosts included; `render_busy`, `render_limit`).
The job loads a fresh snapshot from the private scene copy, classifies it again
(a different result fails it with `import_verification_failed`), applies the
losses, checks the editable profile (a refusal is also
`import_verification_failed`), writes and verifies the package in the host's
private storage with the source scene attached at `provenance/source-scene.tnz`,
re-checks every pinned source (`source_changed` fails it) and only then places the
package under the host's directory. A failed or canceled job leaves nothing behind;
cancel takes effect at the next drawing or step. Its record carries `import
{plan_digest, package_id, package_bytes, levels, drawings, losses_applied,
source_copy, adopted_documents}`; progress counts drawings written, then verified.
A retry with the same `operation_id` returns the same job.
`scene.open {import_job_id}` (instead of `path`) adopts a completed import of this
worker as a new editable document: the package is copied in against the
`package_id` the job reported (`import_not_ready` with `details.status` before it
completed, `unknown_job` for another id), `admission` is `import_job`, `location`
is null and `provenance` names the source by root and relative path, its revision
and fingerprint, the importer, the plan digest and the losses applied. One job can
be adopted more than once. The package registers when the document is saved:
every `scene.save_copy` of an imported document, and of a package reopened from
it, writes the same `provenance` into the manifest and the original scene file
byte for byte, and reports `provenance` in its result (null otherwise). The
user's scene and its files are never written.

The `audio` toolset imports sound and places it on the timeline. `audio.import`
copies a WAV or AIFF file into the workspace as a sound source after checking its
structure without the native reader: 8-, 16- or 24-bit PCM or 32-bit float WAV, 8-,
16- or 24-bit AIFF, mono or stereo, 8000–96000 Hz, at most 160 MiB, 600 seconds and
128 MiB decoded. Float samples must be finite and within ±2.0. AIFC with
uncompressed samples (`NONE`, `sowt` or `fl32`), extensible WAV whose subformat is
PCM or IEEE float with every container bit valid, and 32-bit integer WAV and AIFF are
admitted by canonicalization: the worker stores the same samples as plain WAV (signed
8-bit samples as plain AIFF), and 32-bit integers become float `x / 2^31`. Every
source reports `origin {kind, container, source_sha256, conversion, lossy}`: `kind`
is `file` or `canonicalized`, `container` and `source_sha256` name the file that was
imported, `conversion` is `none` or `int32_to_float32`, and `lossy` is true when a
32-bit sample does not convert back to itself; packages keep the origin in their
`sounds` rows. Compressed AIFC, float64, more than two channels, other WAV encodings
and other containers return `unsupported_format` (a compressed file adds
`details.next: audio.decode`); damaged files return `invalid_asset`. Give exactly one
of `path` and `decoded_job_id`, a completed `audio.decode` job of this worker: the
stored asset is that job's WAV and the source's `origin` is `{kind: "decoded",
container, codec, source_sha256, decoder_sha256, lossy_source}`, with `decoded_by`
`ffmpeg` and `lossy_source` set for MP3, Vorbis, Opus and AAC. A document admits 64 sources, 32 sound
columns and 1024 clips (256 per column). Imports, clip placement and mixdown
require a frame rate that the scene file stores exactly, such as 23.976, 24 or
29.97, and return `timing_conflict` otherwise. `scene.settings` refuses a frame
rate change while any clip exists, because the native change rounds clip
positions.

`audio.decode` decodes MP3, OGG (`.ogg`, `.oga`, `.opus`), FLAC, M4A and AAC audio
with the configured FFmpeg as a job on the `audio` lane (one active, `audio_busy`
otherwise), and needs `--media-tools`, a contained worker and an FFmpeg with the
container's demuxer and decoder: otherwise it returns `decoder_unavailable` with
`details.reason` (`not_configured`, `missing`, `tool_layout`, `tool_permissions`,
`invalid_signature`, `quarantined`, `hash_mismatch`, `changed`,
`unsupported_containment`, `probe_failed` or `decoder_missing`). The file (at most
160 MiB) is copied into the job's directory, its signature is checked, ffprobe reads
its first audio stream (admitted codecs: MP3; Vorbis, Opus or FLAC in Ogg; FLAC; AAC
or ALAC in M4A; AAC; 8,000–192,000 Hz, 1–8 channels, at most 600 seconds), and FFmpeg
decodes that stream with a named decoder to 16-bit stereo 44,100 Hz, the editor's own
parameters. The worker writes `decoded.wav` itself and reads it back through the WAV
parser before the job completes. `job.result` reports the source and decoded
formats, digests, `lossy_source`, `resampled`, `downmixed`, the decoder and a short
standard error excerpt. A job record names no document (`document_id` is null). Bad
input fails the job as `decoder_failed` with a `cause`: `rejected`, `exit_status`,
`crashed`, `timeout`, `memory`, `output_limit`, `malformed_output` or
`sandbox_failed`; a breach of the `deadline_ms` budget (10,000–600,000, default
120,000) ends it `deadline_exceeded`. `job.cancel` kills FFmpeg, waits for its exit and
removes the job directory before the job reports `canceled`; `job.discard` removes
the files of a finished job.

`audio.column.create` appends a sound column with an explicit `volume_permille`
(0–1000); `audio.column.set_volume` changes it. `audio.clip.place` puts source
frames `[source_start_frame, source_start_frame + frame_count)` at
`timeline_start_frame`. A clip is addressed by `{column_id, timeline_start_frame}`
at the current revision. Overlaps return `audio_overlap` with the conflicting
clip keys; nothing is trimmed. A clip that would continue an adjacent clip of the
same source is refused, because the native column would join the two.
`audio.clip.update` replaces a clip's placement and `audio.clip.remove` keeps the
source in the cast. `column.update` mutes a sound column with `visible: false`
and `column.delete` removes it with its clips; sound columns have no opacity.
`column.cells` and `column.expose` refuse sound columns and sources.
`scene.summary` pages its `columns`, `levels` and `objects`: at most `limit` records of
each (default 256, at most 1024) and 256 KiB per call. `pages` gives each list's
`offset`, `total` and `next_offset`, null on its last page, to pass back as
`columns_offset`, `levels_offset` or `objects_offset`; a single record above 1 MiB is
`resource_limit` (use `include_drawings: false`). The writes that return a summary
return its first page. A draft created with `scene.create` and a `project_id` reports
`project {project_id, name, file_revision, file_path_rules_applied: false}`; every
other document reports `project: null`. A package saved from a bound draft records
`project {project_id, root_sha256}` in its manifest, never a path, and `scene.open`
restores the binding. A worker that has not listed that project (`project.list`), cannot
read it or finds it in another folder refuses the open as `project_unavailable` with
`details.reason` `not_listed`, `unreadable` or `folder_changed`.

`project.create` writes a native project definition in a new workspace folder (its last
component is the project name) from explicit `folders`, `file_path_rules` and
`scene_defaults`, never from the editor's current project; it reads the definition back
through a parse helper, publishes the folder without replacing anything and returns the
`project.inspect` record with a `project_id`. An existing folder is `already_exists`, a
name a listed or created project already has is `name_conflict`, and a failure before
publication leaves nothing behind (`details.published: false`). `project.duplicate`
copies a project's definition the same way: no scene or asset is copied
(`assets_copied: false`) and folders still pointing outside the copy are listed in
`shared_folders`. `scene.create` with a `project_id` uses the project's scene defaults
unless settings are given; the draft's files are still written only as worker packages,
never into the project's folders, and the editor's current project is never changed.

`scene.summary` reports each column's `kind` and sound sources as format `sound`.
`audio.inspect` reports sources with their format, digests and native frame
count, columns with clips and source sample ranges, and the columns a mix
includes or excludes.

`audio.mixdown` writes the native mix of frames `[start_frame, end_frame]` to a
new `.wav` file in the workspace without using an audio device. The first
included column's first clip sets the format, 8-bit mixes are written as 16-bit,
integer samples saturate and float samples can exceed full scale (see `peak`).
Muted and empty columns, later columns at zero volume, and columns whose clips
span a single frame (empty natively) are excluded. A clip ending at the first
mixed frame, or starting just after the last one, can contribute one boundary
sample, as in the native mix. Mixdowns are limited to 600 seconds and 64 MiB of
PCM, and a worker writes at most 128 files and 256 MiB. The written file is
decoded again and compared with the mix before it is published.

`audio.gain.set` replaces a sound column's gain curve, applied over its volume:
0–4096 keys `{frame, value, interpolation}` at strictly increasing frames, values
0–1, `constant` (hold until the next key) or `linear` (ramp to it); `[]` clears the
curve. The native mix scales each block of 256 samples by the curve at the block's
middle frame. The result returns `previous_keys`, the curve before the write:
setting them again undoes it. A curve with keys makes `older_reader_compatible`
false in the result and in `audio.inspect`, whose columns report `gain_keys` and
`gain_sha256`, since builds without animated gain cannot read it. Expression, ease
and speed keys are outside the profile: a document holding them is refused as
`unsupported_level`. Saving refuses gain keys on a column without clips.

`audio.waveform` reads the per-bucket minimum and maximum of each channel of a
source (`target_kind: "source"`, `level_id`) or of the offline mix of frames
`[start_frame, end_frame]` (`target_kind: "mix"`, the mix `audio.mixdown` writes),
in per-mille of full scale rounded half away from zero (float samples can exceed
±1000). `bucket_count` (1–4096, default 512, never more than the samples) splits
the samples evenly: bucket b holds samples `[b·N/B, (b+1)·N/B)`. The result names
the `pcm_sha256` it measured; `include_image: true` (at most 2048 buckets) adds a PNG
`bucket_count` pixels wide and `image_height` (32–512, default 128) tall, one band
per channel.

Packages store each sound source as a byte-exact copy, and `scene.open` checks
every source, clip, volume, mute and lock state and the frame rate. Saving refuses
an empty sound column that is locked or muted, and a last sound column whose clips
span a single frame, since native scene files drop them. Trailing empty columns
are not saved. Renders mute sound columns, so movies stay video-only, unless
`render.submit` asks for `audio: "scene_mix"`.

The `subxsheets` toolset makes and times sub-xsheets. `subxsheet.create` adds an empty
definition (its camera matches the parent sheet's current camera) and one instance
column showing its frame 0 at `start_row`; `parent_sheet_path` nests it inside another
definition. `subxsheet.instance.set` writes which zero-based child frame each parent row
of an interval shows: `play_once` (holds the last frame after the end), `loop` (repeats
`start_frame`..`end_frame`), `hold` or `explicit` (a frame or null per row), into a new
column or an existing level column (`overwrite` to replace other levels).
`subxsheet.inspect` reads a definition, its sheet and every instance run as segments
(`play`, `hold`, `reverse`) in the parent's rows. `subxsheet.rename` renames it;
`subxsheet.clone` copies it (columns, stage objects and curves, nested definitions shared
or cloned) and rebinds every copied curve to the copy's own sheet, so its expressions
never read the source; `retarget` points an instance at the copy. `subxsheet.delete`
refuses `in_use`, listing every instance, while any cell shows the definition.

`subxsheet.collapse` moves level columns of a sheet into a new definition shown by one
instance column at the leftmost selected position, playing its frames from row 0;
`subxsheet.explode` replaces one instance column with a copy of its definition's columns.
Both take the consequence protocol: `dry_run` returns the plan (`admissible`, `blocking`,
expression rewrites and breaks, `render_equivalence`, moves, `losses`) and keeps the
revision; the write quotes the plan's `plan_digest` (`plan_changed` otherwise) and lists
each loss kind in `accept_losses` (`baked_expressions`; explode also `dropped_notes`,
`dropped_tags`, `dropped_cell_marks`). Every policy is required. Collapse takes
`peg_policy` (`bring_parent_pegbars` copies the pegbar chains into the child,
`columns_only` parents the columns to the child table) and `expression_policy`
(`refuse_breaking`, or `bake_breaking` with `bake_range`: a curve whose expression names
an object on the other side of the write is baked to keys at every frame). Effects fed
only by the selection move with it; notes and cell marks on moved columns go into the
child. Explode takes `peg_policy` (`bring_pegbars`, `columns_only`), `placement_policy`
(`require_identity`, or `carry_instance_transform`: a new pegbar takes the instance
column's own placement), `timing_policy` (`require_identity`, or `shift` for an instance
that plays its whole definition once from a later row), `expression_policy` and
`annotation_policy` (`refuse_if_present`, `drop`). The definition is never changed; when its
last instance goes, `definition_orphaned` says so and it must be deleted before a save, or
`delete_definition: true` removes it with that instance (`definition_deleted`).
Refused rather than lost: a parent chain that reaches a camera, objects outside the
selection parented to it, locked columns, motion paths, pins and IK, offset layers and
Plastic skeletons, effects that also feed something outside the selection, pose entries on
a moved column, a definition holding effects or a camera unlike the parent's, an instance
column with its own opacity, color filter, effects or time remap, and holds, loops or
partial runs of the definition (`timing_conflict`).

`subxsheet.export_package` publishes one definition as a new verified package whose root
sheet is the definition's sheet (its levels and nested definitions only), through the same
staging, no-replace publication and registry as `scene.save_copy`, with `directory` and
optional `root` the same way; the document is unchanged. The whole document must pass the
save check, and a definition that plays sound is refused (`unsupported_target`,
`definition_has_sound`). `subxsheet.create` with `source` `{kind: "package", path, root,
camera, level_collision}` nests a registered package as a new definition: its root sheet
becomes the definition's sheet, its levels are moved into the document under their own
names or, with `level_collision` `rename`, the first free `<name>_<n>` (`reject` refuses
`name_conflict`), and `camera` `keep_source` keeps the package's camera. Its frames are
shown once from `start_row`. The result lists `level_map` and the scene data a child sheet
cannot carry (`dropped_source_data`). Packages with sound, or with texture styles whose file
this document does not hold, are refused (`unsupported_target`).

The column, cell, camera, `object.create`, `.parent`, `.rename` and `animation.*` tools
take `sheet_path`, the `{column_id, level_id}` steps `scene.inventory` reports, to edit
inside a definition: the worker opens that sheet for the one request and closes it
again, so no current sheet survives a call. Handles of another sheet are
`invalid_handle`. Writes report `scope`: the path, the definition, how many instance
columns show it and `shared`, true when the edit reaches more than one. Limits: 16 deep,
64 definitions, 4,096 expanded instances, checked without recursion; containment cycles
are refused (`cycle`). Packages save every definition and record a digest of each
definition's sheet that `scene.open` compares; a definition no instance shows is refused
at save (`unsupported_level`, `orphan_definition`). `scene.summary` reports `definitions`,
`nesting_depth` and `expanded_instances`; level records of a sub-xsheet have format
`subxsheet` and `frame_count`; `column.cells` adds `subxsheet_frame`, the zero-based child
frame a cell shows; `column.delete` lists the `orphaned_definitions` no instance path reaches
any more (the definition whose last instance went and the ones only it showed). For an
editable document, `cast.usage` and `scene.validate` walk every child sheet once along its
first instance path (`scope` `all_sheets`, rows carry `sheet_path`), and `render.preflight`'s
`fx_graph` check applies the save check of nested sheets (their FX profile, the nesting
bounds and orphans).

The `annotations` toolset holds a sheet's sticky notes, the text of annotation columns and
cell marks. `note.create` and `note.update` take a plain text (up to 4,096 characters) or typed
runs (up to 256: bold, italic, underline, color, point size); the worker writes the note's HTML
itself and never accepts HTML, so an image or link in the text stays text. `note.list` returns
each note's `note_id`, color (0 to 6), anchor, plain text, runs (null when an editor note uses
markup outside the run model) and the HTML's size and SHA-256. A sheet holds 256 notes of up to
64 KiB of HTML. Notes keep their `note_id` when another is deleted and stay with their column
when columns are inserted, moved or removed by any tool (a note on a deleted column keeps its
position); results of the column tools count them in `notes_reanchored`. An annotation column is
made with `column.create` and `kind: "annotation"`; `annotation_column.set_text` sets or clears
the text of row intervals (a held note is one run; `occupied_cells` unless `overwrite`; a null
text clears), and `column.cells` returns its `text_runs`. It is never rendered and not audio;
`column.delete` removes it like any column. `cell_mark.list`, `.set` and `.define` read and write
the 12 scene-wide cell-mark definitions and the marks of a column's rows; a mark belongs to its
row and does not move with cells. These tools take `sheet_path` (except `cell_mark.define`).
A scene file with more than seven note colors or twelve cell marks fails to load.

The `storyboard` toolset edits storyboard panels, which are the root sheet's
navigation tags. A panel starts at `panel_frame` and runs to the frame before the
next panel; the last runs to the scene's last frame or its own frame, whichever is
later. `storyboard.panels` lists each panel's span, caption, notes, color, and the
drawing it shows: the topmost visible level column's drawing at the panel frame.
Render that frame with `render.preview` for a thumbnail. `storyboard.panel.create`
adds a panel; a frame that already starts one returns `already_exists`.
`storyboard.panel.update` changes the caption, notes or color, or moves where the
panel starts with `new_panel_frame`; cells and timing do not move.
`storyboard.panel.delete` removes the boundary only. A document admits 4096
panels, 256-character captions and 4096-character notes. Captions cannot contain
control characters; notes can contain line feeds but no other control characters.
Panel colors are stored per panel and do not change the editor's default tag
color. Notes need a newer reader: `older_reader_compatible` is false whenever any
panel has notes. Packages record a digest of the panels and `scene.open` compares
it.

`storyboard.move_plan` and `storyboard.move_range` move the frames `first_frame` to
`last_frame` before `insertion_frame` on the root sheet with everything that keeps time:
cells (a sub-xsheet instance is cells, its local time never changes), sound clips, pinned
ranges, panels and every animated curve the Function Editor lists (stage channels, offset
layers, Plastic, sound gain, FX parameters). `move_plan` reads the plan under one
`plan_digest`: `admissible`, `blocking` items (locked columns, objects and channels,
budgets, a clip across a cut under `sound_clip_policy: reject`, curves that need a bake),
the permutation as runs, the columns, each clip split with its `cut_frame`, the panels that
move, the budgets, the `inverse` move and the curves in pages (`offset`, `limit` up to 512).
Each curve names its owner (`stage_object`, `fx_parameter`, `sound_gain`, `other_native`),
its treatment (`exact`, `bake`, `blocked`) and the reasons it cannot move exactly
(`expression`, `cycle`, `time_remap`, `non_keyframe_segment`, `step_not_one`,
`unrepresentable_cut`, `offset_layer`). A curve moves exactly when every cut keeps its
interpolation; `timing_policy: bake` samples the others at every integer frame and reports
what that loses (`loss`: expression, cycle, time remap, subframe keys). `move_range` takes
the same inputs and the `plan_digest`, recomputes the plan and applies it only for the same
digest (`revision_conflict` with `details.scope: plan` otherwise), so a bake touches only
the curves the caller reviewed. A locked column, object (the camera included) or channel
refuses the call as `locked` with its targets; a plan that is not admissible, as
`timing_conflict`; a budget (2,000,000 exposure snapshots or bake samples, 4096 clip
splits), as `resource_limit`. The result returns the `inverse` move: moving again with it
restores the rows, the clips, the panels and every curve value at every integer frame;
baked curves keep their sampled keys, and notes and marks follow only when the same
`annotation_policy` is given again. A request that leaves every row in place changes
nothing. `annotation_policy` `{notes, cell_marks}`, each `move_with_rows` or `keep_rows`, is
required (`invalid_params`, `details.reason: annotation_policy_required`) when the moved rows
hold sticky notes or cell marks; the plan counts both under `annotations`. Panels always move
with their rows. A block move permutes rows, so two panels never land on one frame: the plan
lists `tag_collisions` (empty) and a collision would refuse the call as `already_exists`.

The `maintenance` toolset previews what the editor keeps and cleans up, and changes
nothing. `recovery.list` reads the folder the editor's recovery mode writes its copies to
(`<profile>/recovery`), which the person grants as an input root: the worker never reads the
editor's profile and takes no option for it. Each `<date>_<time>_<scene>` folder with a
`recovery.ini` is one copy, listed newest first (`offset`, `limit` up to 64, at most 256
folders; `complete: false` with `reasons` when a bound cut the listing). A copy's `state` is
`complete`, `partial` (levels with unsaved changes the editor could not copy, listed in
`uncopied` and, with `copy` and `level_offset`, `level_limit`, in `levels`) or `unreadable` with
`details.reason` (`manifest_missing`, `manifest_too_large` over 64 KiB, `manifest_format`,
`manifest_section`, `manifest_version`, `scene_file_missing` and the other reasons the editor's
own reader would refuse for). `saved_at` and `expires_at` (14 days later: when the editor
removes it) are UTC. `original_scene` names the saved scene the copy came from, with its
granted `root` and the `path` below it, and `exists` only when a granted root holds it: a path
outside the roots is never probed. `rollback_point` is always false: a copy is a recovery
source, never a rollback point. `recovery.ini` is copied into the worker's private runtime and
decoded there with `QSettings`, so nothing in the granted folder is touched. A copy opens as
any read-only scene: `scene.open_read_only` on its `scene_file`, `scene.import_plan` (levels the
copy refers to by absolute path outside the roots come out as `level_load_failed` losses) and
`scene.import_editable` into a new draft; the original scene is never replaced. The editor
deletes recovery copies, the worker never does. `session_marker` says whether the editor's
`session.lock` is there: an editor is running, or the last session did not end normally.

`media_cache.preview` shows what the editor's own media-cache cleanup would do to its FFmpeg
import cache, a folder the person grants as an input root (`cache_directory`). It lists the
generations (`import-v2-*` folders and their `.partial-*` extraction folders) in the order the
cleanup visits them (last access, then name; `offset`, `limit` up to 256) with `bytes`,
`last_access` and `lease`: `active` (a reader holds it), `stale` (the process that held it is
gone), `foreign_host` (another machine's reader: never removed) or `none`. Lease files are read
without taking the lock and the cache's `.manage.lock` and `.cleanup.lock` are never created, so
a reader may start after the snapshot (`advisory: true`); `gate` is `free`, `held` or `stale`.
`target_bytes` (default: the budget in `.policy.json`, shown as `budget_bytes`; none when there
is none) names the size to evict down to, and `would_remove` lists, in cleanup order, the
retired folders whose removal lock is free and the inactive generations that would go, with
their bytes, `would_remove_total`, `would_remove_bytes` and `bytes_after`. Active and
foreign-host generations are never listed. Entries the cache never writes are only counted
(`foreign_entries`, with up to 16 names) and never sized. Sizing stops at 4,096 generations,
200,000 files or 30 seconds: `complete: false` with `reasons`, and no plan. `execution` is
always `editor_only`: the worker removes nothing, the editor's cleanup does.

The `lipsync` toolset applies mouth timing to a drawing column. `lipsync.import`
reads a Papagayo `.dat` file (`MohoSwitch1` header, `<frame> <shape>` lines with
1-based, strictly increasing frames, Preston Blair shapes with `other` as `etc`) or
a Rhubarb TSV or JSON file (seconds with at most six decimals, shapes A–F, or A–H
and X for `rhubarb_extended`). Parsing is strict: any other line, a decreasing
time, a gap between JSON cues or an unknown shape returns `invalid_asset` with the
line. A DAT import needs its `frame_rate`; Rhubarb imports must not give one. Files
are limited to 1 MiB and 20,000 cues, and a worker keeps 64 immutable analyses.
`source_link` binds an analysis to a sound source's PCM digest; `lipsync.inspect`
pages its cues.

`lipsync.analyze` runs the Rhubarb the person configured with `--lipsync-tools DIR`
(`rhubarb` and its `res/` directory, version 1.13) on a sound source or on the offline
mix of a frame range as a job on the `audio` lane, bound to the document revision. The
worker writes the audio as `input.wav` and the `dialog_text` (0 to 65,536 bytes) as
`dialog.txt` into the job's directory, runs `rhubarb` with a fixed argument list
(`recognizer` `pocketsphinx` or `phonetic`, `shape_set` `rhubarb_basic` or
`rhubarb_extended`), and reads `output.json` only through the strict Rhubarb JSON
parser (at most 1 MiB and 20,000 cues). A completed job registers an analysis with a
`source_link` to the audio's PCM digest; `job.result` gives its `analysis_id`, digest,
cue count, shapes, the Rhubarb and `res/` digests and the PCM and dialog digests, and
`lipsync.apply` revalidates the link. Without the tools, with a quarantined, changed
or unqualified Rhubarb, or in a worker that cannot contain its helpers, it returns
`recognizer_unavailable` with `details.reason`. Failures end the job as
`recognizer_failed` with a `cause`, as for `audio.decode`. `runtime.inspect` reports
`lipsync` (state, `rhubarb` and `res` digests, version and recognizers; `probes:
["lipsync"]` probes it again) and `automation.capabilities` reports
`lipsync_tools_configured` and `authority.lipsync_tools`.

`lipsync.apply` replaces the cells of one unlocked level column with drawings of a
vector, Toonz raster or RGBA level, mapped per shape. `expected_frame_rate` must
equal the scene rate, and a DAT applies only at its own rate (`timing_conflict`).
DAT frame `f` lands on `start_frame + f - 1`. A Rhubarb cue at `t` microseconds
lands on `start_frame + floor(t * fps / 1e6)`, computed exactly from the decimal
rate the scene file stores, such as 23.976. Each cue runs until the next one; the
last runs to its end time, for one frame without one, or to `hold_until_frame`.
Cues that collapse to no frame are dropped and listed. Unmapped shapes return
`invalid_params` with `unmapped_shapes` unless `use_drawing` names a fallback,
missing drawings return `missing_drawing`, and a changed or closed linked source
returns `stale_analysis`. An application writes at most 100,000 frames, and the
result reports the range, runs and their digest.

To inspect an image, start `render.preview`, poll `job.status` until completed,
read `job.result`, and pass an artifact ID to `artifact.read`. The final call
returns MCP image content and source metadata. Inline PNG images are limited to
4 MiB and 2048 pixels per dimension. Job failure and cancellation are reported
explicitly; an artifact is available only after successful writer finalization.

Every job tool works on any job kind. `render.preview`, `render.submit` and
`assistance.neural.preview` return the job record; `job.status` returns it again,
`job.list` lists the worker's retained jobs newest first (filter by `document_id`,
`kind` and `state` `active`, `terminal` or `any`; `offset` and `limit` up to 64),
`job.cancel` requests cancellation, and `job.result` returns `{job, artifacts}` for a
completed render job. A record carries `job_id`, `kind`, `lane` (`render`,
`analysis`, `conversion` or `audio`), `executor` (`worker`, `scene_host`,
`conversion_helper`, or `configured_program` for a job whose work is a program you
configured, such as FFmpeg or Rhubarb), `status` and `terminal`, the
owning `worker` (`instance_id` and build identity), `plugin_policy`
(`builtin_only`), `limits`, `inputs` (the request as admitted, the snapshot
package's manifest SHA-256, and a read-only document's source fingerprint),
`progress`, `cancellation` (`requested`, `requested_ms`, `effective`),
`termination` (`mode` and `forced_processes`), `failure` (`null` or `{code, phase,
message}`), `stalled`, `timing` in milliseconds since the worker started, and
`outputs`, plus the render settings and the `effective` output that `render.preflight`
reports. Statuses are `preparing`, `running`,
`cancellation_requested` and `finalizing`, then terminal `completed`, `failed`,
`canceled` or `deadline_exceeded`. A stopped job's termination `mode` is `forced`
when its encoder, movie probe, Neural helper or scene host was killed, and
`forced_processes` names which; otherwise it is `cooperative`. Each lane runs one job
at a time and retains at most 32 (`job.list` `limits`); a second job on a busy lane is
refused with the lane's busy code (`render_busy`, `analysis_busy`, `conversion_busy`,
`audio_busy`). The audio lane, for decoding and lip-sync analysis by configured programs,
also holds at most 1 GiB of job storage, 256 MiB for each running job (`resource_limit`
with the limit `lane_storage_bytes`). A job whose writers
are still open 30 seconds after a stop request reports `stalled: true` and stays
non-terminal while native work may still run; `job.status` and `job.cancel` keep
answering, and a new worker is the recovery. `job.status`, and `job.cancel` for a
job in a read-only document's scene host, answer without waiting for the process's
main thread: the record is as fresh as the job's state when that thread last went
idle or answered a request, and a cancellation reaches the render threads at once.
When a read-only document's scene host ends, its running jobs read `failed` with
failure `code` `scene_host_failed` and a forced `scene_host`. A render that finds no
usable OpenGL context in the worker fails with failure `code` `gl_unavailable`. Each
lane runs one job at a time: a second
render while one runs is refused with `render_busy` and creates nothing, and a
worker retains at most 32 jobs per lane (`render_limit` for renders). A job id
names the worker that issued it; an id a worker does not hold is refused with
`unknown_job` and `details.reason` `other_worker`, `expired` (its read-only
document was discarded) or `not_issued`. An exact retry of a job-starting call
returns the same job, in a later worker too (from the journal, with a `receipt`),
and starts nothing. A job of an earlier worker that the journal records is answered
by `job.status` and `job.list` with `observed_by: "journal"`: its last recorded
state, or `unknown` with `worker_loss {cause: "worker_exit_unobserved",
outputs_present}` when its worker died first; `job.result` for it is
`artifacts_unavailable` or `result_unavailable` with `details.reason`
`previous_worker`.

A worker keeps every finished job, with its files and its results, until the client
releases it: call `job.discard` (`job_id`, `operation_id`) once you no longer need a
job's result or artifacts. It works on any job kind, but only on a terminal job: a running
one is refused with `in_use`, `details.reason` `not_terminal` and `details.next`
`job.cancel`. It removes the job's private directory (for a render, the frames or movie
and the snapshot manifest), frees its slot in the lane, and returns `job_id`, `kind`,
`final_status`, `discarded: true`, `freed_bytes` and `retained_jobs {render, analysis, conversion, audio}`;
an exact retry returns the same result, in a later worker too. Afterwards `job.status`,
`job.result`, `job.cancel`, `job.discard` and `artifact.read` of the job or its artifacts
answer `job_discarded` (`details.job_id`, `kind`, `final_status`,
`discarded_by_operation_id`), also after a worker restart, and `job.list` no longer lists
it. Nothing is released without this call: at 32 retained jobs a lane refuses the next one
(`render_limit`, or `resource_limit` for analysis) with `details.releasable`, the oldest
finished jobs (at most 8: `job_id`, `kind`, `status`, `document_id`, `ended_ms`),
`releasable_count`, `retained`, `lane`, `limit` and `next: "job.discard"`; discard the jobs
you are done with and submit again. A job of a read-only document is released through its
scene host the same way; one whose host has ended is released with the document's
`scene.discard`. Jobs of an earlier worker cannot be discarded (`unknown_job`,
`other_worker`): their files are removed when the next worker starts.

A render job of an editable draft renders from a private snapshot of the draft's scene and
artwork. The snapshot exists while the job runs, even if the draft is discarded meanwhile.
When the job ends, whatever its outcome, the scene and artwork are removed; only
`snapshot/manifest.json`, whose SHA-256 the record names, stays with the artifacts that
`job.result` serves until the job is discarded or the worker ends. A job that failed or was
canceled keeps nothing. A later worker removes everything a dead worker left.

`vector.inspect` returns each stroke's art `role` (`line_art`, `colour_art`, `underlay`
or `overlay`, derived with the editor's rule: a stroke whose control points all have
thickness 0 is Colour Art, and Line Art below the first or above the last Colour Art
stroke is Underlay or Overlay only when Line Art lies between them), `zero_thickness`,
`opacity_per_mille` and `opacity_knots`, and a `summary` of the whole drawing on every
page: `style_usage` (strokes per style, `defined` false for a style the palette lacks),
`roles`, `colour_range` and `regions: "not_computed"`; it never builds regions. An optional
`expected_revision` that is stale returns `stale_revision`. `vector.select` adds a `lasso`
query (3 to 256 points; the closed polygon is refused with `invalid_params` and
`details.reason` `self_intersecting` or `degenerate`), a `roles` filter and a
`selection_id` handle with the `rule` applied; `contained` follows the editor's freehand
selection, so it compares each stroke's thick bounding box. A handle is valid until the
document's revision changes or 256 newer selections exist (`stale_selection` with
`details.reason` `revision_changed`, `evicted` or `other_drawing`; `unknown_selection`
for an id this document never issued). `vector.opacity.set` and
`vector.opacity.profile.set` take `selection_id` instead of `stroke_indices`, never both.
`drawing.analysis.submit` starts a `drawing_analysis` job on the analysis lane: `check`
`style_usage` (strokes, regions and, on Toonz raster levels, ink and paint pixels per
style), `regions` or `roles`. The record's `analysis` reports the `estimate`, the running
`cost`, the `budget` and `complete` with its `reasons`; `job.result` pages the rows (up
to 256 per page, 65,536 per job) with `next_offset` null on the last page. Regions are
built on detached clones, copied and built on a worker thread, so the document is never
changed and the application thread keeps answering: its slices (one drawing's style count,
a batch of at most two million raster pixels, or some milliseconds of the size estimate)
stay under 50 ms apart from image loading. Submit estimates at most 32 drawings; the job
estimates the rest first and ends `failed` with `resource_limit` if the whole estimate is
over budget. A cancellation ends the job at once and a rebuild in flight is abandoned; the
worker does not wait for it at exit. A write
to the document ends the job `failed` with `revision_changed`; `job.cancel` ends it
`canceled` with the rows gathered so far. A second analysis while one runs is refused with
`analysis_busy`. On a read-only document the analysis runs in its scene host and fails
with `source_changed` when a pinned source file changed while it ran.

`scene.check.submit` starts one scene check as an analysis job (`kind` `scene_check`,
`lane` `analysis`). `check: "unused_styles"` lists the palette styles that no drawing of
the used vector and Toonz raster levels uses (optionally only for `level_ids`); the first
two styles of the first page and style 0 are never listed, and vector regions are built
on a copy of each drawing. `check: "inventory"` lists every row of `scene.dependencies`,
each with the `sheet_path` of the first sheet that exposes its level, up to 65,536 rows.
`check: "compatibility"` lists what a legacy OpenToonz reader drops, may refuse or may not
support: one row per finding of the native compatibility report, with a `code` naming
which of its 19 rules fired, a `certainty` (`confirmed_loss`, `refusal_risk` or
`unknown_support`), `severity`, `message`, `sheet_path`, `level_id`, `column_index` and
`frame`. It loads every vector drawing, so `scene.validate` does not report it.
`check: "media_decode"` (read-only documents only; an editable one is refused with
`details.reason: editable_document`) decodes every image, level and sound file the scene
uses, each frame of a sequence included: the worker copies each file it may read and
starts parse helpers (10 seconds and 1 GiB each, up to 64 files) on the copies, so a
crashing decoder ends one helper, and the files a failed helper did not answer are
decoded again one per helper to name the file. One row per file gives `result`
(`decoded`, `corrupt`, `unreadable`, `unsupported_format` for movies, PSD and every
format without a decoder in the check, `too_large` above
256 MiB, `missing`, `outside_roots`, `crashed`, `timeout`, `memory` or
`skipped_budget`), with `frames_checked`, `width`, `height` and `message`. A PNG must
have every chunk and its CRC, WAV and AIFF files the sample length their headers declare
and two other image formats their end marker or declared length; the remaining formats
are as strict as their native decoders. `max_files` (default 4096) and `max_bytes` (default 2 GiB) end
the check incomplete with `file_budget` or `byte_budget`.
`job.result` pages the rows (up to 256 per page) with a `summary`, `complete` and
`reasons`. The work runs on the worker's main thread in steps that stop once 20 ms have
passed, after the drawing or level in progress; `job.cancel` ends a check at once and
keeps its rows with `complete: false` and `reasons: ["canceled"]`, and a check that
reaches `deadline_ms` (default 300,000) keeps them with `["deadline"]`. A write to the
document fails a running check with `revision_changed`; a read-only document's check runs
in its scene host and fails with `source_changed` when a pinned source file changed. One
analysis job runs at a time per worker and its hosts (`analysis_busy`), and a worker
retains 32 (`resource_limit`, `details.limit: retained_analysis_jobs`).

`render.submit` takes an output `profile`: `rgba8-png` (the default; 8-bit straight
alpha), `opaque8-mp4` when the configured media tools and native movie writer are
available, `rgba-half-exr` or `rgba-float-exr` (OpenEXR scanline files, ZIP, RGBA,
premultiplied alpha, linear light), `rgba16-png` (16-bit RGBA PNG, straight alpha, the
64-bit pipeline by default) or `rgba16-tiff` (16-bit RGBA TIFF, uncompressed and
little-endian, associated alpha declared in its ExtraSamples tag). A 16-bit profile written
from a float pipeline lists `quantize_to_16bit` and `clip_hdr`, and from an 8-bit pipeline
`widen_8bit_pipeline`, as avoidable conversions to accept. MP4 requires even dimensions up
to 2048 pixels, `step: 1`, at most 120 frames and a scene frame rate from 1 to 240
(`unsupported_render_settings`, `details.reason: mp4_frame_rate`; a rate such as 23.976 or
24000/1001 is carried as the fraction it reduces to, 2997/125 or 24000/1001). Its output has
no alpha; transparent areas use a black matte. It has no audio unless the request says
`audio: "scene_mix"`.

Every artifact of `job.result` (and the same artifact from `artifact.read`) and the result
of a structured export carry a `fidelity` object saying what the file keeps: `format`,
`profile`, `sample` and `bit_depth`, `color_space` (transfer, gamma, range, whether tagged),
`alpha` (`straight`, `premultiplied`, `opaque`, `none`), `frame_rate` as `numerator` and
`denominator` (a movie's is the one ffprobe decoded), `frame_count` of the whole export,
`audio` (`codec`, `sample_rate`, `channels`, `sample_count` of the mix the encoder was
given, and a movie's decoded `duration_seconds`) or `null`, and what it gave up:
`conversions` (the kinds applied) and `omissions` (the scene output settings not applied,
or an export's typed loss codes).

`render.submit` and `render.preflight` take `audio`: `none` (the default) or
`scene_mix`. `scene_mix` mixes the audible sound columns of the submitted revision over
frames `start_frame` to `end_frame` (continuous whatever the `step`), as `audio.mixdown`
does, and the job writes the mix as `audio.wav`, the last artifact of `job.result`
(`kind: "audio"`, `pcm_sha256`, `sample_count`, `format`). An `opaque8-mp4` movie also
carries the mix as its audio stream, in the media tools' default audio codec for the mp4
muxer; the movie's `audio` then reports `{codec, sample_rate, channels, duration_seconds,
encoder_input_pcm_sha256}`, the digest of the samples the encoder was given, which equals
`audio.mixdown`'s `pcm_sha256` for the range (a movie without audio reports `audio:
false`). The `audio` check refuses a frame rate the scene file does not store exactly
(`timing_conflict`), a scene with no audible sound column (`invalid_params`,
`details.reason: no_audible_columns`), a mix beyond the mixdown limits (`render_limit`,
`details.reason: audio_mix_limit`), a read-only document (`render_unavailable`) and, for
MP4, media tools with no encoder for the muxer's audio codec (`render_unavailable`,
`details.cause: audio_encoder_unavailable`). `job.result` returns a movie's or an EXR frame's
`workspace_relative_path`, SHA-256, size and dimensions after verification (an EXR
frame's header, channels, sample type, compression and chunk table are checked).
Those bytes stay in the workspace file; `artifact.read` serves 8-bit PNG images only and
rejects movie, EXR, 16-bit PNG and TIFF ids with `unsupported_artifact_kind` and
`details.hint: "job.result"`.

`pipeline` chooses the channel depth and color space the render computes in:
`profile_default` (8-bit nonlinear for PNG and MP4, float nonlinear for EXR, gamma 2.2)
or `scene`, the scene's stored `bpp`, linear setting and color space gamma. Every
render reports, in its `effective` output, `color` (the pipeline, the written output and the
scene's stored settings), `conversions` and `omissions`. Conversions are
`inherent` (`depremultiply_truncation` for PNG; `yuv420_subsampling`,
`lossy_video_codec`, `alpha_flattened_black` for MP4; `half_float_range` for half EXR)
or `avoidable`: `quantize_to_8bit` and `clip_hdr` (a deeper pipeline written to 8 bits),
`linearize_quantized` (an integer pipeline written to EXR),
`fx_integer_intermediate` (one row per effect that cannot compute in float, in a float
pipeline) and `output_setting_ignored` (under `pipeline: "scene"`, one row per stored
setting the worker does not apply). An avoidable conversion refuses the job with
`unaccepted_conversion` unless its kind is listed in `accept_conversions`; the job
records each one with `accepted`. Omissions name the stored output settings a render
does not apply (time stretch, stereoscopic, field rendering, shrink, multimedia,
clapperboard, render gamma, a different aspect export, and the scene's audio), each
with the scene's value. A job may reserve 2 GiB of render storage
(`count × (width × height × bytes per pixel + 64 KiB)`, 4 bytes per pixel for PNG and
MP4, 8 for half and 16 for float EXR), a worker 4 GiB, and the workspace volume must
keep 1 GiB free beyond the reservation.

`review.compare.submit` starts an `image_review` job on the analysis lane that compares
pairs of 8-bit PNG render frames: `pairs` (1-120, each side an `artifact` or a
`job_frame` of a completed render job) or `range` (two jobs paired by frame number;
`frame_mismatch` lists the frames either lacks). The comparison uses stored code values
with no color management, in `premultiplied` (default) or `straight` mode, over `rgba`
or `rgb`, in an optional `region`, against a `tolerance` profile (`exact`, `rounding`,
`straight_alpha_roundtrip`, `native_fx_regression`) or explicit integers. Each pair
row reports both sides (job, revision, frame, digests, size, DPI, camera, fit scale,
crop, color settings), every condition that differs between them, per-channel
integer sums with binary64 mean and RMSE, a 256-bin histogram, nearest-rank
percentiles, changed pixels and their box, a grid and the largest 4-connected changed
regions, a verdict, and a difference image (`changed`, `all` or `none`; at most 16 per
job). Sizes that differ are `size_mismatch` and never resampled. `sheet: true` adds
one review sheet (reference, candidate and difference per pair, at most 16 rows,
reduced by one integer factor to fit 2048 pixels). Images are job artifacts read with
`artifact.read`; the summary row names the evidence as visual. Review storage is
64 MiB per job and 128 MiB per worker.

`runtime.inspect` reports what this worker can actually run: its identity (the
`instance_id` and build that job records carry) and platform (operating system and version, the machine's and the build's CPU
architecture, whether the process runs translated, Qt versions), graphics readiness, the granted media tools, native and admitted
formats, the built-in-only plugin policy, the private empty stuff folder (its `state` is
`present`, or `missing` with `missing` naming the folders the worker made at start that
are gone), fonts and toolsets. Each capability has `compiled`, `installed`, `configured`, `loaded`,
`verified` and `usable` states, an `activation` that names what enables it
(`--media-tools` for MP4, `toolsets.enable` for a disabled toolset) and short
`reasons`. Without `probes` it starts no process and never-run probes report
`verified: "not_run"`. `probes: ["graphics"]` runs a helper process that builds the
offscreen OpenGL context renders use, clears and reads back a framebuffer, and
reports `GL_VENDOR`, `GL_RENDERER`, `GL_VERSION` and a `renderer_class`;
`probes: ["media"]` hashes the granted `ffmpeg` and `ffprobe`, reads their version
lines, the mp4 muxer's default video codec and whether an encoder for it is
listed. Only the files in the `--media-tools` directory ever run; `PATH` is never
searched. Probe results are cached for the worker's life, except a graphics probe
that does not finish within 20 seconds: that is no verdict, so graphics stays
`verified: "not_run"` with reason `probe_timeout`, the probe's result is `timeout`, and
the next render, preflight or probe request tries again. A graphics helper that dies
while the runtime volume has less than 64 MiB free is no verdict either: the result
is `disk_full`, the reason `disk_full`, and the render preflight's `graphics` check
fails `io_error` with `details.cause: "disk_full"` instead of reporting missing OpenGL.
A graphics helper that ends in a crash runs once more before `crashed` is cached; the probe's
`endings` lists how each run that did not end cleanly ended (`how`, `exit_code`, the `signal` the
helper noted before dying, `elapsed_ms`, `peak_memory_bytes`, the last bytes of its standard error),
and `render_unavailable` carries them as `details.probe_endings`, so a pass after a crash stays
visible.
`sandbox` reports how this worker contains its helpers: `mode` (`profile` on macOS, `app_container`
on Windows, `none` elsewhere), whether it is `enforced`, `helpers_contained` (lifetime containment and
an operating-system sandbox), the `contained_kinds` and the recorded `excluded` starts (the Neural
helper, which starts outside the launcher; on Windows also the scene host).
A contained helper reads file contents only from the system, the application, its own staging
folder, the worker's input roots and the files and folders its start names, writes only its staging
folder, opens no network connection, signals no other process and executes nothing but its own
program; one that cannot apply its profile ends with the cause `sandbox_failed`, never `crashed`.
The FFmpeg and ffprobe that the movie writers, video import and the audio decoders start inside the
worker run as the kinds `native:ffmpeg` and `native:ffprobe`: the worker gives each start the files
and folders its arguments name (an `-i` input, the folder of its output), and `native:ffmpeg` alone
may write the folder of its output, which is the render's destination or the media cache.
The `offscreen_gl` entry of `graphics` is a check the worker runs in its own process, on its
application thread: it rasterizes a fixed vector drawing through the native
offscreen GL path (`TOfflineGL`, as the tracker reads a vector frame) and compares
the pixels. It reports `status` (`qualified`, `unavailable`, or `not_run` until
`probes: ["graphics"]` or a tool that needs it runs it), a `reason`
(`no_context`, `readback_mismatch`) and `elapsed_ms`, and is cached for the worker's
life. Its `plastic_render` has the same shape: the worker renders a fixed Plastic
rig (a raster bar, its mesh and a two-vertex skeleton bent 60 degrees at frame 1)
through its render jobs' path on the application thread and compares the frames;
reasons are `render_failed`, `cleared_tile` and `undeformed`. A render whose frames
reach a Plastic deformation runs it first and fails the preflight's `graphics` check
with `render_unavailable` (`details.cause: "plastic_render_unavailable"`) unless it
is `qualified`: a Plastic frame is never returned blank. Native format lists are not
admissions: `formats.admitted` names what each tool accepts.

Every render requires usable graphics. `render.preflight` takes the arguments of
`render.preview` (`kind: "preview"`, `frame`) or `render.submit`
(`kind: "sequence"`, `start_frame`, `end_frame`, `step`, `profile`, `pipeline`,
`accept_conversions`), plus `expected_revision`, and runs all 17 checks the job tools
apply, in order: `frame_range`, `dimensions`, `scene_numbering`, `fx_graph`,
`fx_extent`, `expression_evaluation`, `graphics`, `writer`, `media_tools`, `encoder`, `audio`,
`conversions`, `dependencies`, `storage`, `lane`, `retention`, `render_admission` and
`source_pins`.
Every check runs and reports its status, code and details, so one call lists every
problem; `effective` describes the output (size, preview fit scale, frames, rate,
profile, color pipeline and output, conversions, omissions, alpha, audio, camera
resolution, size and DPI, and a full-camera crop). `render.preview`, `render.submit` and
`assistance.neural.preview` refuse with the first failing check's code and
`details.check` before any job, directory or snapshot exists; an `end_frame`
before `start_frame` is `invalid_params` with `details.reason:
"end_before_start"`. Unavailable graphics, writer, media tools and encoder are
`render_unavailable` with `details.cause` `gl_unavailable`,
`png_writer_unavailable`, `exr_writer_unavailable`, `mp4_writer_unregistered`,
`media_tools_not_configured`, `media_tools_changed`, `codec_unavailable` or
`runtime_folder_missing` (the `writer` check, with `details.missing`, when a folder the worker
made in its private runtime directory at start is gone). A
granted media tool replaced after its first probe refuses MP4 with
`media_tools_changed`. A sound source whose private copy is missing or changed
fails `dependencies` with `missing_dependency`. Job records carry the same
`effective` object. `render.capabilities` runs the graphics and media probes once,
reports `graphics` and the mp4 `encoder`, `encoder_available` and
`muxer_default_video_codec`, lists no profile when graphics is unusable and lists
`opaque8-mp4` only when the media tools are usable with an encoder.

Call `job.cancel` to request job cancellation, then poll `job.status` until
the job reaches a terminal status. Cancelling an MCP request never cancels native
work: the call is abandoned, and a job it started keeps running and appears in
`job.list` with `origin_request_cancelled: true`, so it can be found and cancelled
with `job.cancel`. Treat an abandoned write as having an unknown outcome and inspect
state before retrying; completed changes are retained.

The adapter records each job it sees, at most 256 per session, evicting the oldest
finished one first. After the worker is lost, `job.status` and `job.list` answer
from that record: jobs last seen running read `unknown`, terminal, with
`worker_loss` `{cause, adapter_killed_worker, exit_code, signal}` (cause
`worker_exit`, `request_timeout`, `client_disconnect` or `protocol_failure`) and,
when the adapter killed the worker, a forced `worker` termination, and
`worker_loss.reconcile_with: "operation.status"`; `job.list` rows say
`observed_by: "adapter_ledger"`. Finished jobs keep their status. Every other
tool returns `WORKER_UNAVAILABLE`, whose details list the writes that were sent and
not answered as `pending_operations [{tool, operation_id}]`.

The worker allows at most 16 pending calls, 256 KiB per request, and 8 MiB per
response. MCP responses are limited to 9 MiB including envelope headroom. Metadata above
64 KiB uses a brief text summary and remains complete in `structuredContent`;
image content retains its original bytes. A response timeout after 120 seconds,
malformed output, or worker exit closes the worker and fails pending calls.
A lost response can have an unknown outcome: do not replay writes in that session;
start a new session on the same workspace and call `operation.status` for each
pending `operation_id`.
Diagnostics go to stderr; stdout is reserved for MCP. No network listener is used.

Each MCP connection gets one native worker, started when the client first lists or
calls tools rather than during protocol negotiation. If it cannot start, that call
and every later one that needs it fail with `WORKER_UNAVAILABLE`, and the reason is
written to stderr. An input line that is not JSON is answered with JSON-RPC error
`-32700` and an invalid request with `-32600`, both without an `id` unless the
request carries a valid one; invalid notifications and responses get no reply. A
line over 10 MiB closes the connection without a reply. The adapter declares no
tasks capability, so a tool call carrying a `task` field is processed normally and
the field is ignored.

On POSIX systems, every adapter-launched worker uses a private process-group
supervisor. The native worker verifies its parent socket credentials and a bounded
startup handshake. A separate native guardian terminates its current group when
that channel disappears or receives unexpected data, including after supervisor
loss. When the MCP connection closes, the worker's input ends, so it cancels its
renders and removes their partial output as when run directly. A worker whose
input has ended exits within 3 seconds: it cancels render jobs and closes their
writers (unfinished output removed, finished output kept), ends its scene hosts
together and clears its image cache, each within its own budget, and a request
still running when input ends gets only what remains of those 3 seconds. Past the
deadline it ends itself with exit code 3, leaving what a killed worker leaves,
which the next worker in that workspace sweeps away. Group cleanup follows if it
is still running four seconds after its input ended. Timeouts trigger group
cleanup at once. Windows startup requires an owned kill-on-close Job Object before
accepting requests. Raw POSIX workers remain usable for existing operations but
have no verified helper containment.

## Live editor sessions

The simplest way: in the editor, open **Windows > Live Automation**, choose Inspect only
or Edit, add the folders the agent may open and save, and press **Connect**. Live
automation is off at every launch until you do. The panel shows the attached clients
(with a Revoke button each), the agent's steps and whether each is still in the
editor's history, what the agent may do, and two buttons that copy the setup line for
Claude Code and for Codex. Both start the same server:

```sh
claude mcp add --scope user groundzero-live -- node /path/to/dist/cli.js \
  --executable /path/to/Groundzero --live-discover
codex mcp add groundzero-live -- node /path/to/dist/cli.js \
  --executable /path/to/Groundzero --live-discover
```

With `--live-discover` the connector finds the editor in a per-user private folder
(`/private/tmp/gz-live-<uid>` on macOS, `/tmp/gz-live-<uid>` on Linux); the adapter never
reads the session file. With one editor listening it attaches at once. With none or
several, only `live.status` (which lists up to eight editors: `instance_id`, `pid`,
`mode`, `connected_since`, `build_matches`) and `live.attach` (`instance_id`) are listed;
after an attach the tool list changes and the client is told. Revoke closes that
client, refuses its queued calls, replaces the session token and refuses new clients
(`admission_closed`) until you press Allow New Clients. Disconnect ends the session.

A launcher can still start live automation explicitly with an existing private directory:

```sh
/opt/groundzero/bin/Groundzero --automation-live inspect \
  --automation-live-session /work/private/editor-session.json
```

Use `edit` in place of `inspect` to permit the two qualified native edits. The
directory and grant must belong to the current user: POSIX requires directory
mode `0700` and file mode `0600`; Windows requires protected ACLs allowing only
the user and SYSTEM. The application creates the grant exclusively. Treat this
file as a secret; do not paste its contents into a prompt or log.

Attach the MCP host using the trusted application executable and that file:

```sh
node /opt/groundzero-mcp/dist/cli.js \
  --executable /opt/groundzero/bin/Groundzero \
  --live-session /work/private/editor-session.json
```

The adapter starts a non-GUI connector to the selected editor. Native code checks
the session-file security and operating-system peer identity before authenticating.
Live attachment excludes `--workspace`, `--input-root`, `--media-tools`,
`--shared-root`, `--shared-write`, `--output-root`, `--output-modify`,
`--grants` and `--domains`; the
editor's own `inspect` or `edit` mode is the live grant.

A live session lists every live tool the editor advertises unless `--toolsets` narrows it.
`--toolsets sheet,rigging` lists the `core` live tools and those of the named toolsets;
`--toolsets core` lists the `core` ones alone, and `--toolsets all` is the default. A live
tool is in the toolset of the detached tool it is named after (`live.cells.set` with
`cells.set`); the tools only the live editor has (`live.status`, `live.inspect`,
`live.capabilities`, `live.receipt`, `live.history.*`, `live.session.*`, `live.document.*`,
`live.attach`) are in `core`. The live toolsets are `core`, `animation`, `sheet`, `rigging`,
`fx-graph`, `intake`, `brushes`, `vector`, `raster` and `shared-library`; any other name stops the adapter at startup with `Unknown toolset`. The
`starter` view belongs to the detached `core` toolset: a live session has no
`toolsets.enable` to reach the rest with, so `starter` is an unknown toolset there. Calling a
live tool outside the selected toolsets returns `TOOLSET_DISABLED`, with the toolset in
`details.toolset`, and nothing reaches the editor. The selection is fixed for the session:
a live session has no `toolsets.enable`. The editor's catalog is still checked whole.

The editor and the connector must be the same build. The session file, the
authentication and the editor's hello carry the bridge protocol
(`groundzero-live-v2`) and a build identity: `application`, a `version` label,
and `build_digest`, which identifies the native code that runs. It is the
SHA-256 of a manifest with one line per file, `<name>\t<sha256>\n`: first
`executable` and the SHA-256 of the main executable, then, in name order, each
library this project builds (`colorfx`, `image`, `sound`, `tfarm`, `tnzbase`,
`tnzcore`, `tnzext`, `tnzstdfx`, `tnztools`, `toonzlib`, `toonzqt`), read from
where the dynamic loader loaded it. A project library that is not loaded is an
error. Third-party and system libraries are not part of it. `Groundzero
--automation-build-manifest` prints the manifest as one JSON line,
`{"build_digest", "files": [{"name", "path", "sha256"}]}`, so a runner can
recompute the digest over the same files. The editor computes the identity on a
background thread when live automation is configured; the connector computes it
before it reads the session file, about 0.4 s for the 61 MB macOS build. The
connector compares the session file before it connects, so a mismatched pair never sends
the token. A mismatch fails attachment with `LIVE_INCOMPATIBLE`; its details
name the `cause` (`protocol_mismatch` or `build_mismatch`) and the `connector`
and `editor` identities. Start the editor and the adapter from one build. Any
other failure before the hello is `LIVE_UNAVAILABLE` with the connector's refusal
code as `cause`. `live.status` and `live.capabilities` also report `protocol`
and `build`.

Without `--automation-live-session` the session file goes into the per-user discovery
folder. `--automation-live-root DIR` (repeatable) grants a folder for the live file
tools, as the panel's folder list does.

Both permission modes advertise `live.status`, `live.inspect`, `live.receipt`,
`live.capabilities`, `live.history.undo`, `live.history.redo`, `live.session.get`,
`live.session.set`, the live domain tools below, and `live.document.save`,
`live.document.open` and `live.document.hash` when a folder is granted.
Inspect mode rejects writes with `permission_denied`.
Edit mode runs the live domain writes (keys go through `live.animation.set_keys` and the other
`live.animation.*` tools, on stage channels and, with `fx_id`, on effect channels). A write that
changes the scene creates one native undo entry; one that changes nothing preserves history.
Writes carry the `document_fingerprint` of `live.inspect` as `expected_fingerprint` rather than
detached revision fields. Fingerprints cover the qualified document; pixels, palette content,
and asset bytes are excluded.

Fingerprints also follow the native undo history, so an edit prepared before an
undo or redo is refused with `stale_target` even when the undo restored the
earlier values. The refusal's details give a `reason` and the
`current_fingerprint`: `content_changed` (the qualified metadata differs from
what the fingerprint covered, also used for a fingerprint the editor did not
issue) or `history_changed` (the metadata is the same but the history moved). Check the
current value with `live.inspect`, then retry with `current_fingerprint` under a
new operation UUID.

Every edit that changes the scene is exactly one step in the editor's own history, named
"Live Automation: ..." in the History panel. Write results carry `history`:
`index_before`, `index_after`, `count_before`, `count_after`, `entries_added`,
`entry_id` (the agent's step, or null), `redo_discarded` (redo steps of the person the
edit dropped), `trimmed` and `token`. `live.status` and `live.inspect` carry `history`
(`token`, `index`, `count`, `head_entry_id`, `redo_entry_id`; an id is null when that
step is not the agent's), and `live.inspect` a `document_fingerprint`.

`live.inspect` lists every stage object's 15 channel defaults in `channel_defaults`
and a full record in `curves` only for a channel with keys, an editor lock or a cycle;
a channel without one is its default at every frame. A key lists `frame`, `value` and
`type`, and any other field only when it differs from its default. The fingerprint
covers the same data. A root scene can be inspected up to the limits the hello
advertises: 64 columns with 4096 exposures, 128 stage objects, 256 levels, 64 effect
nodes (plus the column, xsheet and output nodes), 2048 effect parameters and 4096
curve keys; one past any of them is `resource_limit`. Stage objects the editor creates
for columns the sheet does not have are not part of the document and are not listed.

`live.history.undo` and `live.history.redo` take an `entry_id` and the `history_token`
last read. They reverse one step this client added, only while it is the newest step
(or the next redo step) and nothing moved: a person's step in the way is
`history_not_owned`, any other movement or another client's step is `history_changed`,
and a step no longer in the history is `history_trimmed` (its `state` detail: `discarded`,
`trimmed`, `reset` or `unknown`). They never undo the person's work and never loop.
The person's own Undo and Redo work on agent steps as on any other, also after the
session ends. A route that processes events during a commit is refused (`gui_busy`,
reason `event_loop_during_commit`). While the person is inside a sub-xsheet every live
write is `gui_busy` (`sub_xsheet_open`).

The live sheet tools are the detached tools of the same name run in the open editor, on its
root sheet: cells (`live.cells.set`, `live.cells.insert`, `live.cells.remove`,
`live.cells.replace`, `live.cells.retime`), columns (`live.column.create`,
`live.column.move`, `live.column.update`, `live.column.delete`, `live.column.duplicate`),
scene settings (`live.scene.settings`, `live.scene.output.set`), stage objects
(`live.object.create`, `live.object.rename`, `live.object.parent`, `live.object.delete`,
`live.object.group`, `live.object.pivot.set`, `live.object.handles.set`), cameras
(`live.camera.create`, `live.camera.update`, `live.camera.select`, `live.camera.duplicate`,
`live.camera.remove`) and curves (`live.animation.set_keys`, `live.animation.delete_keys`,
`live.animation.move_keys`, `live.animation.duplicate_keys`,
`live.animation.insert_breakdown`, `live.animation.set_cycle`). Each takes the detached
tool's arguments without `document_id`, `expected_revision` and `sheet_path`, plus
`instance_id`, `scene_epoch`, `operation_id` and the document's `expected_fingerprint`, with
handles from `live.inspect`. It refuses what the detached tool refuses before anything
changes, is one history step the person's Undo restores exactly, and leaves the saved scene
equal to the detached tool's and to the editor's own command. The result adds `changed`,
`undo_entry_added`, `before_fingerprint`, `after_fingerprint`, `observation_serial` and
`history` to the detached result's fields, and `context_reset` when the edit removed what
the person had current (a deleted pegbar, column or camera: the editor falls back as it
does for its own command). The person's frame, selection and current column, object, level
and effect are kept, following a target the edit renumbers. `live.inspect` lists exposures
as runs (`start`, `length`, `level_id`, `drawing_id`; at most 1024 runs in the scene) and at
most 3072 curve keys. `live.column.delete` deletes level columns only; `live.camera.duplicate`
refuses a camera with offset layers; the curve tools address the base channels of root
stage objects (no offset layers, weights or `path_position`). `live.scene.settings` and
`live.scene.output.set` change what the detached tools of those names change. An edit the
person is in the middle of (a drag in the Xsheet, the timeline, the schematic or the
function editor, an open cell editor or settings window) is `gui_busy` with its `reasons`.

The live FX tools are the detached FX tools of the same name run in the open editor:
`live.fx.parameter.set`, `live.fx.parameter.set_key`, `live.fx.connect`,
`live.fx.disconnect`, `live.fx.terminal.set`, `live.fx.create`, `live.fx.delete`,
`live.fx.output.select` and `live.fx.link.remove`. Each takes the detached tool's
arguments without `document_id` and `expected_revision`, plus `instance_id`,
`scene_epoch`, `operation_id` and the document's `expected_fingerprint`, with effect
handles from `live.inspect`. It refuses what the detached tool refuses, with the same
codes and details, before anything changes, and returns the detached result's fields
with the live ones and a `graph_delta` (the W3 delta format without revisions, cut to
fit the 4096-byte receipt: compare `entries` with `total_entries`). Each edit is one
history step, the person's Undo restores it exactly, and the saved scene equals the
detached tool's and the editor's own command's. A key is linear with step 1 whatever
the editor's keyframe preferences. Connecting a source whose only output was its
Xsheet link keeps that link; deleting an effect leaves its consumers disconnected.
Live inspection admits the detached FX profile, linked effects included: each effect
reports `linked_group_id` (`fxlink_` and the handle of the group's first member in
sheet order, or null) and its dynamic `port_groups`. Not live: output creation and
deletion of the current output (`unsupported_target`, reasons
`output_creation_not_live` and `current_output`), unlinking a generator
(`generator_unlink_undo`), and creating or setting a parameter of an admitted type the
profile does not mark live (`type_not_live`, with `type`; every type admitted from W7 on
is detached-only until a live variant is qualified). A drag in the FX Schematic or a held button in FX Settings
is `gui_busy` (`fx_schematic_drag`, `fx_settings_drag`).

With at least one granted folder the catalog adds `live.document.save` (`mode`:
`scene_only` or `save_all`, with the document's `expected_fingerprint`). It saves the
live scene in place and asks the person nothing: a question the editor would ask (broken
expression references, an overwrite) stops the save with a reason in `failures`. Every
file it would write must lie inside a granted folder, else `permission_denied` before
anything is written; an untitled scene is `unsupported_target`. The result gives
`outcome` (`saved`, `partially_saved`, `not_saved`), `written`, `unchanged`, `failed`,
`manifest_sha256`, `document` (`root`, `path` relative to it, `sha256`, `name`,
`project`) and `dirty_after`. A save adds no undo step.

`live.document.save` with `mode: save_as`, `root` and `path` writes a new scene file
inside a granted folder (never replacing a file: `already_exists`); the editor's document
becomes that file, its assets referenced where they are, and the scene epoch stays.

`live.document.open` (also only with a granted folder) opens a scene (`source: path`
with `root`, `path` and the file's `expected_sha256`) or reverts the current one
(`source: revert`, nothing else). It never discards the person's unsaved work:
`unsaved_policy` `cancel_if_dirty` returns `outcome: cancelled`, `reason:
unsaved_changes`; `save_scene` and `save_all` save first under the same folder rule
(a failed save cancels with `save_failed`); `ask_person` asks the person in the Live
Automation panel (Save All, Save Scene, Discard, Cancel) and replies `state: pending`,
`outcome: awaiting_person`. Every live write is then `gui_busy` (`awaiting_person`)
until they answer; `live.receipt` with the open's `operation_id` gives the final
result: the transition they chose, or `cancelled` with `person_cancelled`,
`question_expired` (10 minutes, Disconnect or Stop) or `scene_changed`. A revert takes
`cancel_if_dirty` or `ask_person`.
Before anything changes, the scene is read privately and every file it uses must exist
inside a granted folder and not be a draft's private file, else `handoff_unqualified`
with counts and up to 8 paths; a wrong digest is `handoff_unqualified` too. A scene of
another project is `cancelled`/`other_project`, with the project's name as `project`,
unless `project_policy: switch`, which makes its project current first. The editor asks nothing. An open resets the history
and starts a new `scene_epoch` (also for a scene of the same name): every earlier
handle, fingerprint and history token is refused, so inspect again. The result gives
`outcome` (`opened`, `reverted`, `cancelled`), `scene_epoch` (the new epoch once opened or
reverted), `previous_epoch`, `history_reset`, `saved`, `document` and `resources` (`count`
and `manifest_sha256`).

`live.inspect` also has `document`: the scene's `name`, `dirty`, its `file` and each file
it uses (`resources`, at most 256, with `resource_count`), each with `root` and `path`,
`inside_root`, `exists`, `size`, `modified` and `content_sha256`. Inspect never reads a
file: a digest is reported (`hash_state: cached`) only when one computed earlier is still
valid for that size and time, else it is null (`not_computed`). Opening and saving compute
the digests of the files they read; `live.document.hash` (with a granted folder) computes
them for up to 16 named files (`root` and `path` each) off the editor's thread within one
second, reporting `hash_state` `computed`, `cached`, `too_large` (over 64 MiB), `deadline`,
`unreadable`, `denied` or `invalid`.
`live.level.settings.set` changes a level's `dpi`, `premultiply`, `white_transparent`,
`antialias_softness`, `subsampling` or `color_space_gamma` (handle from `live.inspect`,
whose levels list these settings as `properties`) with `level.settings.set`'s rules:
turning premultiply or white transparency on while the other is on needs `coupling`
`clear_other`, and subsampling and gamma are refused (`unsupported_target`, reason
`unsaved_level`) on a level with unsaved drawings, where the Level Settings popup skips
them silently. The change is one history step made of the popup's own undo entries; the
same settings again change nothing. The result gives `settings_before`, `settings`,
`changed_settings`, `coupled_cleared`, the stage size before and after, `exposures` and
up to 16 exposing root `columns`.

With a granted folder the catalog also adds `live.intake.import`: a contiguous 8-bit PNG
sequence of 1 to 32 frames (`sequence_prefix`, `sequence_extension` `png`) or one PNG file
(`file_names`, copy only) from `source_directory` inside the granted folder named by
`root` (its label), as one new level and one undo step. It runs `intake.import`'s own
source checks, then the editor's own Load with every question answered (load in place,
never rename or convert), so no dialog opens. `storage` `copy` publishes the hashed bytes
into the scene's import folder, which must also be granted, never replacing a file
(`already_exists`); `link` keeps the sequence where it is. `exposure` `new_column` needs
`start_frame` and appends one column; `none` adds the level to the cast only. A level of
that name (dirty or not) or of that file is `name_conflict` (details `level_id`,
`dirty`); other formats are `unsupported_format` (reason `live_format`: use
`intake.import`). `exposure: reference_column` and `source_kind: pureref_snapshot` are
`invalid_params` (reasons `reference_column_not_live`, `pureref_snapshot_not_live`). The result gives `level_id`, `exposure` (`column_id`, `start_frame`,
`length`), for a copy `copied_files` (`root`, `directory` relative to it, `entries` of
`number` and `sha256`), `drawings`, `conversion` and `files_kept_on_undo` (Undo removes the
level and its column; copied files stay). The editor's own History and recent-files
lists record the import as they do for the person's.

Seven drawing edits have live variants, each with its detached tool's input on a live
level handle, its limits and its refusals, and each one undo step: `live.brush.stroke`
(the vector brush; assistance `off` only, no `paint_selection`), `live.vector.fill`
(points and areas, no region handles), `live.raster.patch`, `live.palette.update_style`
(a locked palette is `locked`, a linked style `unsupported_style`, an animated style
needs its `keyframe` and keeps its other keys), and `live.vector.group.create`,
`live.vector.group.remove` and `live.vector.order.move` (with `parent_depth` for nested
groups). The editor copies the drawing and its palette, runs the detached tool itself on
the copy on a worker thread while the person keeps working, then checks the document
fingerprint again and puts the result into the open drawing: the undo keeps the whole
vector drawing, the changed raster tile or the edited style. The call returns after
that commit; an edit the person made meanwhile makes it `stale_target` with nothing
changed. The person's entered group and stroke selection on that drawing are kept by
stroke identity (`selection_followed`: `same`, `partial`, `lost` or null). While the
person holds the mouse in an editor widget, or another drawing write is computing, a
drawing write is `gui_busy` (`pointer_held`, `drawing_compute`). Results over the
4096-byte receipt give their largest lists as `{omitted, count, sha256}`.
`live.raster.patch` is listed in the `raster` toolset and `live.palette.update_style` in
`shared-library`, since their detached tools are in core and core takes no new tools.

`live.session.get` reads the frame, frame type, selection (by live handle; members that
left the scene are counted as `gone`), current column, object, FX and level, onion skin,
open panels and the Reference panel, with a `session_token`. `reference_panel` gives
`open`, the shown `image` (`name`, the file name only, and `layer_id`, 0 for a flattened
image) and its `view`: `fit` (the panel fits the image to its size until a zoom or pan is
set), `zoom`, `pan` (`x`, `y` in panel pixels from the centre), `rotation_degrees`,
`flip_horizontal` and `flip_vertical`; `image` and `view` are null while the panel is
closed or empty. `live.session.set` sets the frame, a `none`, `cells` or `columns`
selection, the onion skin, open or raised panels, a viewer fit, or the open Reference
panel's view (`reference_panel`: any of `zoom` 0.01 to 64, `pan`, `rotation_degrees` 0, 90,
180 or 270, the two flips, or `fit: true`; `fit` is not given with `zoom` or `pan`) only if
the person changed nothing since that token (`session_changed` otherwise). A closed panel
or one with no image is `unsupported_target`, a value out of range is `invalid_params` and
nothing changes. The panel keeps the view with the image in the person's user settings,
as when they set it by hand. It never touches the document: no history step, no
dirty flag, the same fingerprint. No other live tool reads or sets the selection,
frame or clipboard.

`live.recovery.status` reads the editor's recovery-copy status for its current scene: `state`
(`disabled`, `pending`, `saving`, `complete`, `partial`, `failed`), `attempted_at`, `saved_at`,
`folder` as `{root, path}` only when a folder the person granted holds it (else null),
`missing_resources` (the levels the copy could not hold) and `recovery_mode_enabled`. It writes
nothing and changes no preference. `live.recovery.retry` makes the editor write its recovery copy
again while recovery mode is on; with the mode off it is `unsupported_target` with
`details.reason` `recovery_mode_disabled`, and it never turns the mode on. It returns whether the
copy is `complete` and the `status` after the attempt (at most 8 missing resources), adds no undo
step and leaves the document's digest as it was (`native_error` and a stopped write session if it
did not). The retry is the editor's own synchronous save on its application thread, so it takes
as long as that save does; only the status read is held to the 17 ms step limit.

The editor accepts two authenticated clients sharing handles and operation
receipts. Each connection permits four pending requests, with 64 KiB requests
and 1 MiB native responses. Busy GUI work is rejected with `gui_busy`;
`live.status` and `live.receipt` remain available with their documented cached
semantics. There is no live rendering or filesystem operation.

Disconnecting an adapter leaves the editor and admitted edits running. After a
lost reply, reconnect to the same instance and query `live.receipt` with the
original operation UUID. Exact retries return the retained outcome; changed
arguments conflict. Receipts expire when the editor stops live automation or
exits, and a new instance requires fresh inspection. Use the editor's visible
`Stop Live Automation` action to revoke the session and close its connections.

A live edit that has started runs to completion on the editor's GUI thread and is never
canceled: a disconnect, a revoke, Stop Live Automation or the adapter giving up on its call
does not interrupt it, and no live tool cancels one. Only work still queued can be canceled.
A call that is waiting for the GUI thread is refused when its client disconnects
(`gui_busy`), when the grant is revoked or stopped (`gui_busy`) and after 2 seconds
(`deadline_exceeded`), and it never runs later; read `live.receipt` for its outcome. An edit
that fails after the editor began changing the scene is undone with the edit's own inverse
when the edit has built one: the error is the failure's own, its `details` carry `restored`
true, the scene and its history are as they were and live writes stay on. Which edits have an
inverse is not part of the contract; read `restored`. An edit that could not be undone
(`restored` false, or none built) is not rolled back. The error is `partially_applied`
(`details.cause_code` names the failure, its `outcome` is `unknown`), live writes stop until
the session is restarted, and its `history` says whether a step was added: a compound edit's
native steps are kept as the one step the person's Undo reverses together (`entries_added` 1),
and with `entries_added` 0 the changes made so far stay in the scene without a step of their
own, so inspect the document before going on.

## Tool index

<!-- tool-index:begin (generated by ci-scripts/mcp_census.py) -->
Every tool a session can advertise. Worker tools belong to the toolset named here;
the adapter and the live editor bridge add the rest.

- `core` toolset (114):
  `animation.channels`, `animation.keys`, `animation.sample`, `artifact.read`,
  `assistance.inspect`, `assistance.neural.preview`, `automation.capabilities`,
  `automation.list_documents`, `camera.inspect`, `camera.update`, `cast.list`, `cast.usage`,
  `column.cells`, `column.create`, `column.delete`, `column.expose`, `column.update`,
  `drawing.analysis.submit`, `drawing.clone`, `drawing.create`, `drawing.inspect`,
  `drawing.remove`, `drawing.renumber`, `fx.catalog`, `fx.connect`, `fx.create`, `fx.delete`,
  `fx.disconnect`, `fx.duplicate`, `fx.enabled.set`, `fx.graph`, `fx.graph.delta`,
  `fx.macro.create`, `fx.macro.expand`, `fx.output.select`, `fx.parameter.get`,
  `fx.parameter.set`, `fx.parameter.set_key`, `fx.preset.apply`, `fx.preset.save`, `fx.rename`,
  `fx.terminal.set`, `job.cancel`, `job.discard`, `job.list`, `job.result`, `job.status`,
  `journal.status`, `level.create`, `level.import`, `level.inspect`, `motion_path.create`,
  `motion_path.delete`, `motion_path.duplicate`, `motion_path.inspect`, `motion_path.list`,
  `motion_path.rename`, `motion_path.update`, `object.create`, `object.parent`,
  `object.path.attach`, `object.path.detach`, `operation.list`, `operation.status`,
  `package.remove`, `palette.clone_style`, `palette.create_style`, `palette.inspect`,
  `palette.page.create`, `palette.page.move`, `palette.page.remove`, `palette.page.rename`,
  `palette.pages`, `palette.rename_style`, `palette.style.move`, `palette.update_style`,
  `project.create`, `project.duplicate`, `project.inspect`, `project.list`, `project.scenes`,
  `raster.export_png`, `raster.import_png`, `raster.patch`, `raster.read_pixels`,
  `render.capabilities`, `render.preflight`, `render.preview`, `render.submit`,
  `review.compare.submit`, `runtime.inspect`, `scene.check.submit`, `scene.create`,
  `scene.dependencies`, `scene.discard`, `scene.import_editable`, `scene.import_plan`,
  `scene.inventory`, `scene.open`, `scene.open_read_only`, `scene.package_info`,
  `scene.save_copy`, `scene.save_preflight`, `scene.settings`, `scene.source_status`,
  `scene.summary`, `scene.validate`, `text.fonts`, `tool.describe`, `vector.export_svg`,
  `vector.inspect`, `vector.opacity.inspect`, `vector.select`, `vector.structure`
- `animation` toolset (8):
  `animation.copy_curve`, `animation.delete_keys`, `animation.duplicate_keys`,
  `animation.insert_breakdown`, `animation.move_keys`, `animation.retime_curve`,
  `animation.set_cycle`, `animation.set_keys`
- `annotations` toolset (8):
  `annotation_column.set_text`, `cell_mark.define`, `cell_mark.list`, `cell_mark.set`,
  `note.create`, `note.delete`, `note.list`, `note.update`
- `assistants` toolset (4):
  `assistants.edit`, `assistants.inspect`, `assistants.preview`, `assistants.types`
- `audio` toolset (11):
  `audio.clip.place`, `audio.clip.remove`, `audio.clip.update`, `audio.column.create`,
  `audio.column.set_volume`, `audio.decode`, `audio.gain.set`, `audio.import`, `audio.inspect`,
  `audio.mixdown`, `audio.waveform`
- `brush-presets` toolset (11):
  `brush.preset.apply`, `brush.preset.create`, `brush.preset.delete`, `brush.preset.import`,
  `brush.preset.inspect`, `brush.preset.list`, `brush.preset.update`, `brush.resource.import`,
  `brush.resource.inspect`, `brush.resource.list`, `brush.tip.import_abr`
- `brushes` toolset (5):
  `brush.erase`, `brush.erase.raster`, `brush.stroke`, `brush.stroke.range`,
  `brush.stroke.raster`
- `cast` toolset (16):
  `cast.collection.create`, `cast.collection.delete`, `cast.collection.update`,
  `cast.consolidate`, `cast.consolidation.plan`, `cast.duplicates.submit`, `cast.folder.create`,
  `cast.folder.remove`, `cast.folder.rename`, `cast.level.make_local`, `cast.level.relink`,
  `cast.levels.update`, `cast.organization`, `cast.relink.probe`, `cast.removal.plan`,
  `reference.list`
- `conversion` toolset (9):
  `cleanup.preview`, `cleanup.submit`, `conversion.capabilities`, `conversion.publish`,
  `conversion.rasterize`, `conversion.svg_export`, `conversion.svg_import`,
  `conversion.to_toonz_raster`, `conversion.vectorize`
- `deformers` toolset (13):
  `deformer.bake`, `deformer.chain.inspect`, `deformer.weights.get`, `deformer.weights.set`,
  `plastic.deformation.detach`, `plastic.mesh.create`, `plastic.mesh.inspect`,
  `plastic.mesh.remesh`, `plastic.rigidity.set`, `plastic.skeleton.create`,
  `plastic.skeleton.delete`, `plastic.skeleton.edit`, `plastic.skeleton.inspect`
- `delivery` toolset (4):
  `delivery.preflight`, `delivery.publish`, `export.preflight`, `export.submit`
- `expressions` toolset (7):
  `curve_data.import`, `curve_data.inspect`, `curve_data.remove`, `expression.bake`,
  `expression.dependencies`, `expression.rebind`, `expression.validate`
- `fx-finishing` toolset (11):
  `color.match.analyze`, `fx.recipe.list`, `fx.seexpr.apply`, `fx.seexpr.inspect`,
  `fx.seexpr.validate`, `particles.bake.submit`, `particles.cache.export`,
  `particles.cache.replace`, `resource.import`, `resource.list`, `resource.remove`
- `fx-graph` toolset (7):
  `fx.group.create`, `fx.group.remove`, `fx.group.rename`, `fx.layout.set`, `fx.link.add`,
  `fx.link.remove`, `fx.port_group.set`
- `inbetween` toolset (4):
  `inbetween.generate`, `inbetween.hints.list`, `inbetween.hints.set`, `inbetween.review`
- `intake` toolset (4):
  `intake.import`, `intake.preflight`, `intake.provenance`, `intake.refresh`
- `lipsync` toolset (4):
  `lipsync.analyze`, `lipsync.apply`, `lipsync.import`, `lipsync.inspect`
- `maintenance` toolset (2):
  `media_cache.preview`, `recovery.list`
- `poses` toolset (8):
  `pose.apply`, `pose.base.set`, `pose.capture`, `pose.delete`, `pose.inspect`, `pose.update`,
  `retarget.apply`, `retarget.propose`
- `raster` toolset (3):
  `raster.area.clear`, `raster.area.copy`, `raster.fill`
- `rigging` toolset (31):
  `control.publish`, `control.unpublish`, `control.update`, `hook.delete`, `hook.inspect`,
  `hook.set`, `object.delete`, `object.duplicate`, `object.group`, `object.group.rename`,
  `object.groups`, `object.handles.set`, `object.pivot.set`, `object.rename`, `object.ungroup`,
  `offset_layer.bake`, `offset_layer.create`, `offset_layer.delete`, `offset_layer.duplicate`,
  `offset_layer.train`, `offset_layer.update`, `rig.dependents`, `rig.evaluate`, `rig.ik.apply`,
  `rig.inspect`, `rig.pin.clear`, `rig.pin.set`, `rig.skeleton.inspect`, `tracker.analyze`,
  `tracker.apply`, `tracker.regions.set`
- `shared-library` toolset (33):
  `library.delete`, `library.insert`, `library.inspect`, `library.list`,
  `library.pose_set.load`, `library.pose_set.publish`, `library.preview`, `library.publish`,
  `library.rename`, `library.thumbnail`, `palette.color_model.inspect`,
  `palette.color_model.remove`, `palette.color_model.repick`, `palette.color_model.set`,
  `palette.link.set`, `palette.link.update`, `palette.links`, `palette.reference_colors.apply`,
  `palette.studio.load`, `shared.consumers`, `shared.roots`, `studio_palette.delete`,
  `studio_palette.find`, `studio_palette.folder.create`, `studio_palette.folder.delete`,
  `studio_palette.import`, `studio_palette.inspect`, `studio_palette.list`,
  `studio_palette.move`, `studio_palette.preview`, `studio_palette.publish`,
  `studio_palette.reference_colors.apply`, `studio_palette.update`
- `sheet` toolset (26):
  `camera.create`, `camera.duplicate`, `camera.list`, `camera.remove`, `camera.select`,
  `cells.clear`, `cells.copy`, `cells.insert`, `cells.remove`, `cells.replace`, `cells.retime`,
  `cells.set`, `column.duplicate`, `column.kinds`, `column.move`, `column.remap.set`,
  `drawing.merge`, `level.canvas.resize`, `level.duplicate`, `level.remove`, `level.rename`,
  `level.settings.set`, `scene.guides.set`, `scene.output.set`, `scene.properties.inspect`,
  `timeline.retime`
- `storyboard` toolset (6):
  `storyboard.move_plan`, `storyboard.move_range`, `storyboard.panel.create`,
  `storyboard.panel.delete`, `storyboard.panel.update`, `storyboard.panels`
- `styles` toolset (11):
  `palette.gradient.set`, `palette.keys.copy`, `palette.keys.delete`, `palette.keys.retime`,
  `palette.keys.set`, `palette.style.remap`, `palette.style.replace_type`,
  `palette.style.sample`, `palette.style.set_params`, `palette.style_types`,
  `palette.texture_style.create`
- `subxsheets` toolset (9):
  `subxsheet.clone`, `subxsheet.collapse`, `subxsheet.create`, `subxsheet.delete`,
  `subxsheet.explode`, `subxsheet.export_package`, `subxsheet.inspect`,
  `subxsheet.instance.set`, `subxsheet.rename`
- `vector` toolset (16):
  `vector.edit`, `vector.fill`, `vector.gap_tolerance.set`, `vector.group.create`,
  `vector.group.remove`, `vector.opacity.profile.set`, `vector.opacity.set`,
  `vector.order.move`, `vector.region.isolate_style`, `vector.regions`, `vector.role.set`,
  `vector.shape.add`, `vector.stroke.edit`, `vector.strokes.copy`, `vector.text.create`,
  `vector.transform`
- Adapter:
  `toolsets.disable`, `toolsets.enable`, `toolsets.list`
- Live editor bridge:
  `live.animation.delete_keys`, `live.animation.duplicate_keys`,
  `live.animation.insert_breakdown`, `live.animation.move_keys`, `live.animation.set_cycle`,
  `live.animation.set_keys`, `live.attach`, `live.brush.stroke`, `live.camera.create`,
  `live.camera.duplicate`, `live.camera.remove`, `live.camera.select`, `live.camera.update`,
  `live.capabilities`, `live.cells.insert`, `live.cells.remove`, `live.cells.replace`,
  `live.cells.retime`, `live.cells.set`, `live.column.create`, `live.column.delete`,
  `live.column.duplicate`, `live.column.move`, `live.column.update`, `live.document.hash`,
  `live.document.open`, `live.document.save`, `live.fx.connect`, `live.fx.create`,
  `live.fx.delete`, `live.fx.disconnect`, `live.fx.link.remove`, `live.fx.output.select`,
  `live.fx.parameter.set`, `live.fx.parameter.set_key`, `live.fx.terminal.set`,
  `live.history.redo`, `live.history.undo`, `live.inspect`, `live.intake.import`,
  `live.level.settings.set`, `live.object.create`, `live.object.delete`, `live.object.group`,
  `live.object.handles.set`, `live.object.parent`, `live.object.pivot.set`,
  `live.object.rename`, `live.palette.update_style`, `live.raster.patch`, `live.receipt`,
  `live.recovery.retry`, `live.recovery.status`, `live.scene.output.set`, `live.scene.settings`,
  `live.session.get`, `live.session.set`, `live.status`, `live.vector.fill`,
  `live.vector.group.create`, `live.vector.group.remove`, `live.vector.order.move`
<!-- tool-index:end -->

## Repository checks

Repository checks run in CI: `pnpm lint`, `pnpm format:check`, `pnpm typecheck`,
`pnpm test`, and `pnpm build`. `pnpm test:native` requires a built native executable
in `GROUNDZERO_EXECUTABLE` and a canonical media directory in
`GROUNDZERO_MEDIA_TOOLS`. It exercises legacy and MCP 2026-07-28 stdio connections,
document creation, revision rejection, decoded color-card preview pixels, and MP4
metadata and file hashes. The PNG cases launch without a media grant. These tests
establish SDK interoperability on the CI platform; host-specific display behavior
still depends on the MCP application.

The client configurations under "Connect a client" are tested from this file: the
unit tests read the marked snippets, start the server exactly as written with
example paths replaced, list its tools and call a read tool, with no client
installed. `pnpm test:native` also checks the full catalog against the limits both
clients document: qualified tool names stay distinct and within 64 characters, and
each input schema is a plain object at its root, with no `oneOf`, `anyOf`, `allOf`,
`not` or `$ref` there. The adapter refuses a native catalog that breaks this rule.

To try the installed clients themselves, run `node fixtures/real-clients.mjs
--executable /opt/groundzero/bin/Groundzero` after `pnpm build`. It is a local
opt-in check and is never run by CI. For Claude Code (`--claude FILE`) and Codex
(`--codex FILE`), each found on `PATH` unless named, it writes the README's
configuration into a throwaway home, so your own configuration is untouched, and
starts the client with it. Claude Code must report the server as connected. Codex
must list its tools through its app server; `--call-tool` also calls
`automation.list_documents`. Neither client is asked for a model response, so Claude
Code's tool list is checked by hand with `/mcp`.
