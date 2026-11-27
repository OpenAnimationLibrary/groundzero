# Troubleshooting

Start with `doctor`. If it cannot explain the problem, write a diagnostic bundle and read it
before you share it. Nothing in this guide asks you to send a scene, a project or a
workspace: the bundle holds none of them.

## 1. Run doctor

```sh
node /path/to/mcp/dist/cli.js doctor
```

With an installed release use the Node.js and the adapter inside the application (the paths
are in [Install](install.md)). Give `doctor` the options your client passes to the server
(`--folder`, `--executable`, `--media-tools` and so on): it checks that launch. It prints one
line per check, `ok`, `note` or `FAIL`, and exits 0 when no check failed and 1 otherwise.

| Check | A failure usually means | What to do |
| --- | --- | --- |
| Node.js | Node.js is older than 22.12 | Use the Node.js in the application's `mcp/node` folder, or install Node.js 22 |
| Setup | An option is wrong, no application was found or the one named does not run, the workspace folder is refused, or you gave a live option | The line names the cause. Pass `--executable` with `GroundZero.app` or the editor's executable (README, [Defaults](../README.md#defaults)); pass `--folder` with an existing absolute folder that is not your home folder; leave out `--live-session`, since `doctor` checks detached sessions |
| Release | The adapter's `release.json` is damaged, or the application's build is not the release the adapter shipped with | Reinstall from one archive; do not mix files of two releases |
| Server | The server did not start or list its tools | The message and the server's own standard error follow the line |
| Worker | The native worker started but did not answer | Reinstall; if it repeats, make a bundle (below) |
| Render | The server works but the test render failed | The message says why; rendering needs a logged-in desktop session |

`note` lines are information: where the logs are, that MP4 output is off until you give
`--media-tools`, and what files the session may read and write.

## 2. Write a diagnostic bundle

```sh
node /path/to/mcp/dist/cli.js doctor --bundle ./gz-bundle [--editor-logs FOLDER] [options]
```

`--bundle` takes a folder that does not exist yet, inside one that does. It is created with
owner-only access, and nothing is written over an existing folder. If the bundle cannot be
finished, the folder is removed again. The bundle holds:

- `doctor.txt`, what `doctor` printed;
- `versions.json`: the release record, the Node.js and operating-system versions and the
  worker's build;
- `settings.json`: the launch settings without paths or secrets, and the names (never the
  values) of any `GROUNDZERO_` environment variables;
- `runtime.json`: what the worker reports it can run (graphics, media tools, lip-sync);
- `server-stderr.txt`, what the server wrote to standard error during the run;
- `logs/adapter/`: the adapter's logs, the failure record first, each cut to its newest
  1 MiB and the whole set to 8 MiB;
- `logs/editor/`: the editor's diagnostic logs, only when you pass `--editor-logs`;
- `manifest.json`, which lists every file with its size and SHA-256, what was left out and
  the redaction rules.

It never holds scene, project, drawing, image or media files, anything in the workspace
(the journal included), environment values, crash dumps, the arguments or results of a tool
call, or the live session file. Every line passes the redactor, which removes home folders,
the folders you named, values after names such as token, secret or password, Authorization
values, URL credentials, API-key shapes, e-mail addresses and long hexadecimal or mixed-case
strings; it errs toward hiding too much. Nothing is sent anywhere: read the bundle, zip the
folder yourself and attach it to the report.

The editor writes diagnostic logs only if you turn them on: Preferences, Diagnostics, *Save
local diagnostic logs* (off by default). Turn it on before you reproduce the problem. *Open
Log Folder* opens the folder to pass as `--editor-logs`. The editor keeps one 5 MiB file and
three backups, and *Delete Saved Logs* removes them.

## 3. Logs and where they are

| What | Where | Kept |
| --- | --- | --- |
| Adapter, one file per session | `mcp-logs` in the per-user GroundZero folder, named `session-<date>-<time>-<process id>.log` | 512 KiB and one `.1` backup per session; the last 8 sessions |
| Adapter failure record | `failures.log` in the same folder | 64 KiB and one `.1` backup, shared by all sessions |
| Editor diagnostics | the folder *Open Log Folder* opens | 5 MiB and three backups; off until you turn it on |

The per-user GroundZero folder is `~/Library/Application Support/GroundZero` on macOS,
`%LOCALAPPDATA%\GroundZero` on Windows, and `$XDG_DATA_HOME/groundzero` (or
`~/.local/share/groundzero`) elsewhere. The adapter logs are JSON lines. They record what a
session did (start, end, failures, what the worker and connector reported), never what a call
carried: no arguments, scene names or file contents. What the worker and the live connector
write to standard error is relayed to your client's server log and to the session log after
redaction, with each line cut at 4,096 characters, repeats counted, and at most 1 MiB passed
on per process. A log that cannot be written turns itself off and says why (`doctor` prints
where the log is); it never stops a session. Removing the per-user folder removes the logs.

Your client keeps its own server log too, and shows a server that failed to start; see its
documentation for where.

## 4. Common refusals

| Code or message | Where | What it means and what to do |
| --- | --- | --- |
| `INCOMPATIBLE_WORKER` | start-up, first tool call, `doctor` | The application and the adapter are from different releases, or `release.json` is damaged. The message names both builds and both paths. Reinstall from one archive. |
| `WORKER_UNAVAILABLE: Native worker exited` | first tool call | The file named by `--executable` is not the GroundZero application, or it could not start. Run `doctor`. |
| `GroundZero application not found` | start-up | Nothing named or installed was found; the message lists each place it looked. Pass `--executable`. |
| `path_denied` | file tools | The path is outside the workspace and the input roots, or is reserved (`.groundzero`). Name the folder with `--folder` or `--input-root`. |
| `TOOLSET_DISABLED` | a tool outside the listed toolsets | Enable the toolset (`toolsets.enable`), or start the server with `--toolsets`. A live session cannot enable one later. |
| `render_unavailable` with `media_tools_not_configured` | MP4 renders, movie import | Start the server with `--media-tools` naming the folder that holds `ffmpeg` and `ffprobe`. |
| `journal_unavailable` | any write | The workspace journal cannot be written (a network volume is `unsupported_volume`; a journal format this build does not read is `newer_format` or `unknown_format`). Reads still work. Use a workspace on a local volume or the build that wrote it. |
| `operation_interrupted` | retry of a write | The worker died before it recorded the outcome and the write is never run again; the `verdict` says whether the change was published. Inspect, then act. |
| `invalid_scene` with cause `newer_version` or `unknown_version` | opening a scene | The scene was saved by a newer format than this build reads, or carries no readable version. See [Schema compatibility](compatibility.md). |
| `LIVE_UNAVAILABLE` (cause `no_instance`) | live session | No editor is listening: open Windows > Live Automation and press Connect. With several editors, choose one with `live.attach`. |
| `LIVE_UNAVAILABLE` (cause `admission_closed`) | live session | You revoked a client and have not pressed *Allow New Clients*. |
| `LIVE_INCOMPATIBLE` | live attach | The editor and the connector differ in protocol or build. Start both from one release. |
| `permission_denied` | live write | The panel is in *Inspect only*, or the scene file or folder is not one you added in the panel. |
| `gui_busy`, `deadline_exceeded` | live call | The editor's main thread is busy. A call that is still queued is refused with `gui_busy` when its client disconnects or its grant is revoked or stopped, and with `deadline_exceeded` after 2 seconds; it never runs later. Read `live.receipt` for the outcome before you retry. |
| `partially_applied` | live write | The edit failed after the editor began changing the scene and could not be undone. Live writes stop until the session is restarted; inspect the document first. An edit that was undone reports the failure itself with `details.restored` true instead. |

The README names the start-up messages in full under
[Connect a client](../README.md#connect-a-client), and the journal and live codes under
[The workspace journal](../README.md#the-workspace-journal-and-durable-receipts) and
[Live editor sessions](../README.md#live-editor-sessions).

## 5. When you report a problem

Say what you did and what you expected, the output of `doctor`, and attach the bundle
(step 2). Do not attach scenes, projects or renders unless a maintainer asks and you have
checked them yourself. Keep the failing client's exact message: tool errors carry a stable
`code` that identifies the cause whatever language the client shows.
