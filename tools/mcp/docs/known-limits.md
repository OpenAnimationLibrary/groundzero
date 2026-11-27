# Known limits

What this release does not do, or does only in part, stated so that nothing here reads as
supported. A row marked *next release* is a decided deferral. The row for a platform or a
tool family says what was built and checked; the release's capability matrix has the counts.

## Platforms and packaging

| Limit | Detail |
| --- | --- |
| Archives | macOS on Apple silicon and Windows x64 only. There is no archive for Intel Macs or Linux. |
| Qualification | The capability census records the detached tools as qualified on macOS only; nothing is recorded for Windows or Linux. The Windows archive is built by the release workflow and put through the same install cases as the macOS one. Renders are exact within one platform and build; nothing is claimed across platforms. |
| Signing | The archives are neither signed nor notarized. macOS needs the quarantine step in [Install](install.md); Windows may warn. |
| FFmpeg | Not in the archive. MP4 output, video import and compressed audio need an FFmpeg you install and name (`--media-tools` for MCP, Preferences for the editor). |
| Neural Style | The archive does not carry the Neural Style host. |
| Network volumes | The workspace journal refuses a network file system (`unsupported_volume`): every write is refused there and reads still answer. |

## Scenes and drawings

| Limit | Detail |
| --- | --- |
| Content the editable profile does not admit (W8-41, *next release*) | Importing a scene as an editable package cannot hold every effect, column or level. What it cannot hold is kept byte for byte only in the package's source copy (`provenance/source-scene.tnz`), not in the editable scene. The import names every such node in `left_in_source_copy`, with two ways back: open the source copy in the editor, or import the original scene again once the node can be admitted. Unknown top-level scene tags are kept in the editable scene. |
| Create Colour Art and deleting the Line Art stroke (M34) | Create Colour Art keeps the painted regions. If you then delete the Line Art stroke that a copy lies on, the copy's region comes back unpainted. |
| Removed palette styles (M47) | A deleted style keeps its slot. In a saved vector level it reads back with the name `color` (the worker writes that placeholder name), and the editor paints the slot red. New strokes, fills and brush strokes that name such a style are refused (`unsupported_style`, reason `not_paged`); strokes that already carry it still load. |
| Old scenes | The old-format check uses scenes rewritten into older forms, not scenes an older release saved. See [Schema compatibility](compatibility.md). |

## Live editor sessions

| Limit | Detail |
| --- | --- |
| Edits cannot be cancelled once started | A live edit that has begun runs to completion on the editor's main thread; a disconnect, a revoke or *Stop Live Automation* does not interrupt it. Only queued work is refused. An edit that fails after it began changing the scene is undone with its own inverse when it has one (`details.restored`); one that cannot be undone is not rolled back (`partially_applied`) and live writes stop until the session restarts. |
| No live rendering or file operations | A live session edits the open scene. Render and file work happen in a detached session. |
| Folders | Open and save in a live session reach only the folders you added in the panel. |

## Recovery after a crash

The installed release is exercised with 19 fault cases (`ci-scripts/mcp_installed_faults.py`)
that fail a worker or its surroundings from outside the process: kills timed from the
journal's own records and the staging folder, a held journal lock, a full or read-only disk,
a killed adapter, a client that hangs up, and request and job cancels. What the cases check:
after a kill in the admit, staging, intent, rename and outcome windows the journal recovers
with its history intact and reports the operation as completed or interrupted, a package
folder is whole or absent, an exact retry is never run twice, the next call works, and your
files and earlier packages are untouched. The limits of that evidence:

| Limit | Detail |
| --- | --- |
| Timing windows | A window that timing can miss is struck up to five times; a case passes when one strike hit the window it is named for. |
| The torn journal line | It is constructed (written while no worker runs), because a crash in the middle of an append cannot be timed from outside. |
| A full disk | A journal append on a completely full disk is not injected. |
| Power loss | Power loss and the order of disk flushes are not tested. |
| The shipped binary | It has no test hooks and refuses the `--test-*` options; the cases do not use any. |

## Accessibility and language

| Limit | Detail |
| --- | --- |
| Keyboard and assistive technology | The Live Automation panel is made of standard Qt controls and the status bar has a *Stop Live Automation* button and a status label with an accessible name. Keyboard-only use, focus order, screen-reader labels, high contrast and language switching of the panel have not been tested. |
| Language | The editor's own text is translatable. The adapter's and the worker's messages are English only. Error codes, tool names and the fields of `details` are fixed ASCII and do not change with the language. |
