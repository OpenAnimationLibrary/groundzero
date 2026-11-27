# Uninstall, disable and roll back

The archive installs nothing outside its own folder and registers nothing with any client, so
there is no uninstaller and nothing to undo in a client you did not set up yourself. What is
left after you delete the application is your own data, listed below.

## Disable without uninstalling

Pick the smallest step that does what you need.

| To | Do this |
| --- | --- |
| Stop an agent now, in the editor | Press *Disconnect* in Windows > Live Automation, or *Stop Live Automation* in the status bar. *Revoke* on one client closes only that client and refuses new ones until you press *Allow New Clients*. |
| Keep the editor and stop all MCP use | Remove the server from each client: delete its entry from `.mcp.json` or `~/.codex/config.toml`, or use the client's own command for removing a server (for example `claude mcp remove groundzero-live`, `codex mcp remove groundzero`). |
| Never start live automation | Do not press Connect. Live automation is off at every start of the editor. |
| Limit what a server may do | Start it with `--grants`, `--domains` or `--toolsets` (README, [Defaults](../README.md#defaults)); with none of the folder options a session reaches only its own workspace. |
| Take the bridge out of the application | Delete the `mcp` folder inside the application (`GroundZero.app/Contents/Resources/mcp` on macOS, `<install folder>\mcp` on Windows). The install cases check that the editor then starts the same way as with it: the same files in your per-user folder, no live session, no listening socket. The Live Automation panel then says the copy has no adapter. |

## Uninstall

1. Quit the editor and remove the server from your clients (above).
2. Delete the application: move `GroundZero.app` to the Trash on macOS, delete the unzipped
   `GroundZero` folder on Windows. The application folder never holds your work.
3. Decide what to do with your per-user data. Deleting the application does not touch it:

| System | Location | What it holds |
| --- | --- | --- |
| macOS | `~/Library/Application Support/GroundZero/stuff` | your copy of the editor's settings, library and projects; scenes you saved in its projects are here |
| macOS | `~/Library/Application Support/GroundZero/mcp-workspace` | the default MCP workspace: renders, saved scenes and packages, and the journal (`.groundzero`) of sessions that did not name `--folder` |
| macOS | `~/Library/Application Support/GroundZero/mcp-logs` | the adapter's logs |
| macOS | `~/Library/Application Support/OpenToonz`, `~/Library/Caches/OpenToonz` | the editor's local data (its diagnostic logs if you turned them on) and caches |
| macOS | the editor's `.plist` file in `~/Library/Preferences` and its folder in `~/Library/Saved Application State` | the editor's settings and saved window state |
| Windows | `%LOCALAPPDATA%\GroundZero` | `stuff`, `mcp-workspace` and `mcp-logs`, as above |
| Windows | `%LOCALAPPDATA%\OpenToonz`, `%APPDATA%\OpenToonz` | the editor's local data and caches |
| Windows | the registry key `HKEY_CURRENT_USER\Software\OpenToonz` | a few editor settings Qt keeps, such as the Live Automation folder list |

Copy out any scene, project or render you want to keep before you delete a folder. A folder you
gave with `--folder`, scenes you saved elsewhere, and anything in your own projects outside
`stuff` are never touched by the application or by this list. Removing the `GroundZero` folder
also removes the logs; reinstalling later makes a fresh copy from the template.

The install cases check this list: they remove the application, require that the only files
left are in the per-user places above, remove those places, and require that no file is left.
The registry key is not covered by that check.

## Roll back to the previous release

Keep the previous archive. To go back:

1. Quit the editor and every client session that uses the server.
2. Delete the whole current application folder and unpack the previous archive in its place.
   Never copy single files between releases: the adapter, the application and the native
   worker must all come from one release, and a mixed folder is refused with
   `INCOMPATIBLE_WORKER`.
3. Run `doctor` from the previous release (see [Install](install.md)) and, if the application
   moved, add the server to your client again from the lines it prints or from the panel.

What the install cases check for a downgrade: your own files in the stuff folder are
byte-identical afterwards, template files you did not change return to the previous release's
version, a file only the newer template had is removed if you never changed it, files in the
default workspace are still there, and `doctor` still exits 0.

What a rollback does not decide for you:

- **Scenes and packages.** Install, update and rollback never touch a scene. Whether the
  previous release opens a scene the newer one saved is that release's own rule; this build
  stamps the scenes it saves as scene version 71.1 and projects as project version 70.1 (see
  [Schema compatibility](compatibility.md)). Before you roll back, keep a copy of the scenes
  you edited with the newer release.
- **The workspace journal.** A build that does not read the journal's format refuses writes
  in that workspace (`journal_unavailable`, reason `newer_format`) and still answers reads.
  Give the rolled-back build a workspace of its own (`--folder`) or return to the release
  that wrote it.
- **Client entries.** The lines you pasted name absolute paths; if the folder changed,
  replace them.

To move forward again, unpack the newer archive the same way. Your stuff folder, workspace
and logs carry over in both directions.
