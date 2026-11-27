# Set up and connect a client

This walks one path from a fresh install to an agent editing in the editor, then the same
without the editor. It uses Claude Code; Codex works the same way with the lines named
below. The adapter is a local stdio server that the client starts itself, so any client that
can launch a stdio server can use it; the README's
[Connect a client](../README.md#connect-a-client) section shows the configuration files.

## 1. Install

Install GroundZero from its archive: [Install](install.md). The archive carries the adapter
and a Node.js, so nothing else needs to be installed first.

## 2. Open the Live Automation panel and press Connect

In the editor open **Windows > Live Automation**. Live automation is off at every start
until you press Connect, and nothing is listening before that.

1. Choose the mode. *Inspect only* lets the agent read; *Edit* lets it change the open
   scene. An agent in Inspect mode that tries to write is refused with `permission_denied`.
2. Under *Folders the agent may open and save*, press *Add Folder...* for each folder the
   agent may use. With no folder, the agent can still read and edit the scene that is open;
   opening or saving a scene needs a folder here.
3. Press **Connect**. The status line changes from *Off* to *Listening* (and then shows the
   number of attached clients). The mode and folder
   list are fixed while it listens; press *Disconnect* to change them.

## 3. Copy the line for your client and run it

At the bottom of the panel, *Set up a client* shows the lines that add the server, each with
a copy button:

| Button | What it copies |
| --- | --- |
| Copy for Claude Code | `claude mcp add --scope user groundzero-live -- ...` |
| Copy for Codex | `codex mcp add groundzero-live -- ...` |
| Copy Codex config | a `[mcp_servers.groundzero-live]` block for `~/.codex/config.toml`, with Codex's start-up and tool time limits |

The panel says *Copied. Paste it in a terminal.* Paste the line into a terminal and run it
once. The line names the Node.js and the adapter inside the application, then
`--executable` with the editor's own path and `--live-discover`, so it works right after an
install and needs no Node.js of yours. If the panel shows a message instead of lines, the
application has no adapter or no Node.js where it expected them; the message names the path
and says to reinstall from the archive.

The lines hold absolute paths. If you move or reinstall the application, copy the lines
again and replace the entry in your client.

## 4. Prompt a live edit and see it in the editor

Start Claude Code. `claude mcp list` should show `groundzero-live` as connected, and `/mcp`
inside a session lists its tools. Then ask for an edit, for example "Add a column to the open
scene and expose a drawing in the first ten cells."

What you should see in the editor:

- the panel's *Clients* list names the client, and *Agent steps* lists each step with whether
  it is still in the editor's history;
- the change appears in the scene, and the History panel shows an entry named
  *Live Automation: ...* for it. One agent edit is one undo step, so your own Undo reverses it;
- if you open several editors, or none is listening, only `live.status` and `live.attach` are
  listed until the client attaches to one.

You stay in control: *Revoke* on a client closes it and refuses new ones until you press
*Allow New Clients*, *Disconnect* ends the session, and *Stop Live Automation* in the status
bar does the same from the main window. A live edit that has already started is never cut
short; see [Live editor sessions](../README.md#live-editor-sessions).

## 5. The same without the editor (headless)

A detached session needs no editor window. It starts its own native worker and works in a
workspace of its own. Run `doctor` (step 6), paste the `claude mcp add --scope user groundzero
...` line it prints, start Claude Code, and ask for something that needs no open scene: "Create
a 1920x1080 scene with a blue color card and render frame 1." The render lands in the
workspace's `renders` folder. Add `--folder DIR` to the doctor command and to the line to
work in your own folder instead.

The two modes can live side by side: `groundzero` (detached) and `groundzero-live` (the
open editor).

## 6. Check the setup with doctor

`doctor` starts the server the way a client starts it and checks, in order, the Node.js version,
that the application is found, the workspace, the adapter's release record, that the server
starts and lists its tools, the native worker, that the application's build is the release the
adapter shipped with, and a one-frame test render. It then prints the lines for Claude Code and
Codex. It exits 0 when everything passed and 1 otherwise, and each failed check says what to
change.

```sh
/Applications/GroundZero.app/Contents/Resources/mcp/node/bin/node \
  /Applications/GroundZero.app/Contents/Resources/mcp/dist/cli.js doctor
```

(on Windows, `<install folder>\mcp\node\node.exe <install folder>\mcp\dist\cli.js doctor`).
`doctor` takes the same options as the server, so give it the options you plan to use
(`--folder`, `--input-root`, `--media-tools`, `--toolsets`); the lines it prints repeat them.
Its test render needs a logged-in desktop session.

If something fails, go to [Troubleshooting](troubleshooting.md).
