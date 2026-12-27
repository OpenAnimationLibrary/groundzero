# Plan 2: Ztoryc improvements with separate workflows and fast launch

Status: proposed follow-up to [selective OpenToonz synchronization](opentoonz-sync.md). Rich storyboard data/editing belongs to the separate [native storyboard alignment plan](native-storyboarding.md).

> Groundzero is continually work in progress. Experimental ports may land with incomplete or untested behavior and documented defects. The validation and completion targets below guide subsequent work; they are not prerequisites for adding a port or requirements for a full qualification campaign.

## Outcome

Bring useful Ztoryc improvements into Groundzero without turning ordinary drawing, animation, cutout or stop-motion use into a storyboard application. Workflow selection remains available through the Workflow menu. Fresh launch stays simple and prompt; users who never choose storyboarding should not encounter its controls, prompts or background work.

Adopt the shared implementation as directly as possible and retain its source/update history. Use focused adaption where Groundzero's scene model, startup or optional production/workflow boundaries require different integration.

## Next track: Tahoma2D and Ztoryc adoption

After the current sync/vector plans are moving forward, concentrate on adopting useful Tahoma2D and Ztoryc code with maximum practical compatibility and simple future updates. Follow the shared [adoption, adaption and continuing sync](README.md#adoption-adaption-and-continuing-sync) policy.

Source checkpoints reviewed on 6 December 2026:

| Source | Revision | Role |
| --- | --- | --- |
| [Tahoma2D master](https://github.com/tahoma2d/tahoma2d/commit/0ca33cb8af95d8b1648889d336e50e23dd9cfb2b) | 0ca33cb8af95d8b1648889d336e50e23dd9cfb2b | Common animation/editor source stream. |
| [Ztoryc master](https://github.com/matitanimata/ztoryc/commit/eb8b93a2b556e88c8b2b776aadd97d46bb65c40f) | eb8b93a2b556e88c8b2b776aadd97d46bb65c40f | Tahoma-derived improvements and Ztoryc-specific workflows/storyboarding. |
| [Groundzero edition](https://github.com/OpenAnimationLibrary/groundzero/commit/143da52a2daae528c01c1114f0245728de192783) | 143da52a2daae528c01c1114f0245728de192783 | Destination snapshot for this planning addendum. |

GitHub identifies Tahoma2D as Ztoryc's parent, and Ztoryc's README describes that relationship. These checkpoints establish source identity, not a completed common-ancestor or feature audit. Determine the actual inherited range before each adoption batch; refresh the checkpoints explicitly when taking later source changes.

### Keep the shared implementation easy to update

| Source relationship | Preferred action | Local boundary |
| --- | --- | --- |
| Tahoma behavior also inherited by Ztoryc | Adopt the missing common implementation from its original source; record both paths. | Reconcile existing OT-master/Groundzero equivalents before adding code. |
| Ztoryc-only general editor improvement | Adopt independently when useful outside storyboarding. | Common selection, commands, clipboard and undo remain usable without a ZtoryModel. |
| Ztoryc workflow or storyboard behavior | Adopt progressively through the existing workflow factories and Plan 3's native adapter. | Native Xsheet timing stays authoritative; activation remains optional and lazy. |
| Groundzero compatibility difference | Keep a small, documented adaption alongside the adopted source. | Reuse Qt compatibility, scene-ID and resource/command abstractions; retain Qt 6 and native arm64 foundations. |
| Later source update | Review from the recorded source head and adopt the new delta. | Reconcile local changes without overwriting them or duplicating a feature adopted through another fork. |

Avoid gratuitous renaming, file movement or reformatting of adopted code. Follow source interfaces where they fit, and keep local mappings at the boundary where contracts diverge. Introduce an adapter only for a concrete mismatch; a general porting framework is not a prerequisite for the first adoption.

Do not replace established serialized IDs, enum/channel ordering, effect IDs/defaults, shortcut persistence or resource aliases merely to make a patch apply. Preserve unknown metadata and source originals during explicit interchange. Record what can be read, edited, saved/reopened or rendered in each application separately, using the existing [compatibility ledger](../compatibility_ledger.md). Rebuilding source against the target host remains separate from any binary-plugin compatibility claim.

### First adoption batches and update records

1. Inventory Tahoma-derived versus Ztoryc-specific changes in the existing workflow/menu, selection/clipboard and command paths. Record useful candidates as missing, equivalent, partial or conflicting; do not delay a small useful adoption for an exhaustive fork audit.
2. Choose one bounded general 2D/editor behavior for the first implementation PR, with its source commit range and a short compatibility note. The Save and Render title in the shared policy is illustrative until its actual source and Groundzero equivalent are inspected.
3. Adopt later room/workflow safeguards and independent common commands, then richer storyboard work through the shared native adapter. Production integration remains separately activated.
4. For each topic retain the source base/head, last-reviewed source revision, Groundzero PR/result, inherited equivalents, local adaption commits, known gaps and next upstream delta to review. Extend the existing records before introducing another tracking system.

An implementation PR should lead with the behavior and source, such as **Adopt Tahoma2D's Save and Render option**. Its body identifies what is adopted, the necessary adaption, compatibility consequences and evidence still missing. Partial work is described plainly and can continue in follow-up PRs.

## Starting point

The [current Workflow guide](../workflows.md) already documents immediate Room Set switching for 2D Tradigital, Cutout Digital, Stop-Motion, Characters, Default Rooms and Studio Ghibli Edition. The non-storyboard workspace import came from Ztoryc 53cf5860c8aa64f53908b5fbea608f6be795fd21; compare later changes against that baseline before porting them again.

Groundzero already defaults lazyLoadRooms to true and CurrentRoomChoice to Default, defers inactive-room GUI loading and creates the Storyboard pane through a factory. Preserve these foundations; hidden panels are not sufficient isolation if their models/watchers/render jobs still start.

Review against [Ztoryc master eb8b93a2](https://github.com/matitanimata/ztoryc/tree/eb8b93a2b556e88c8b2b776aadd97d46bb65c40f). Pin a new source revision explicitly when implementation begins.

## Product contract

1. A fresh profile opens the ordinary drawing workspace with no compulsory workflow chooser or onboarding wizard. Existing users retain their explicitly selected workspace and layouts.
2. The Workflow menu is the primary selector. Preferences and menu checkmarks reflect the same successful choice. Cancelled or rejected changes do not save a different next-launch choice.
3. Non-storyboard workspaces contain no storyboard-specific toolbars, docks, production panels or automatic notifications. Keep optional entry points in their selected workflow.
4. Merely choosing a workspace does not create a sidecar, classify a document, dirty/save a scene, convert sub-xsheets, rename columns or change timing/audio rules.
5. Selecting Storyboard activates the requested UI and services lazily. Leaving it detaches observers and retires pending work safely; scene data and undo remain valid with all storyboard widgets closed.
6. Opening an ordinary scene does not scan a production folder, parse scripts, generate an entire board's thumbnails, contact a service or launch another application.
7. Optional features may be restored when explicitly selected, but restoration must not construct every feature before the first usable drawing window.

Do not transplant Ztoryc's startup call that initializes its global model from the saved workspace. Its [MainWindow](https://github.com/matitanimata/ztoryc/blob/eb8b93a2b556e88c8b2b776aadd97d46bb65c40f/toonz/sources/toonz/mainwindow.cpp#L524) and [model initialization](https://github.com/matitanimata/ztoryc/blob/eb8b93a2b556e88c8b2b776aadd97d46bb65c40f/toonz/sources/toonz/ztorymodel.cpp#L183) couple UI selection with listeners, classification, timers and a filesystem watcher. Adapt activation boundaries before considering those components.

## Port inventory and ownership

| Area | Planned treatment | Owner / dependency |
| --- | --- | --- |
| Room templates, menu consistency, focus and switch safeguards | Compare later upstream changes; port only missing useful behavior. Adapt templates to registered Groundzero panels. | This plan, first. |
| General copy/paste, selection, thumbnail scheduling or UI reliability | Extract reusable improvements into common commands/services, without requiring a storyboard model. | This plan where general; storyboard semantics go to Plan 3. |
| Storyboard, Animatic and Shot Editor workspaces | Optional profile with lazy panels. Shared native editing/model work is required before richer UI. | Activation here; data and behavior in Plan 3. |
| Script import, PDF/animatic output and annotations | On-demand components; no eager importer/exporter initialization. | Plan 3, after native mapping. |
| Project/production management and external synchronization | Independent later adapter; disabled unless explicitly enabled. | Not a prerequisite for basic storyboard editing. |
| External Ztoryc / OT3D launch | Retain configured-path launchers as separate commands, not workspace identities or scene conversion. | Existing behavior; extend only for a demonstrated gap. |

## Implementation sequence

### W0 — measure normal startup and establish feature ownership

Inventory code constructed before first paint and first editable viewer frame. Mark each panel, singleton, observer, timer, watcher, importer and renderer as core, active-workflow or explicitly requested. Record which components remain resident after leaving a workflow.

Measure normal packaged launch, not native-UI test mode: that mode suppresses several normal startup behaviors. Existing paired render benchmarks explicitly exclude startup, so they cannot certify a launch improvement.

Record process start, first window paint and first editable viewer frame separately. Record build, Qt major/version, architecture, settings profile, plugins and preload choices. Use one fresh-profile launch and three alternating warm launches per build on the same machine; report raw samples and median, not a small-sample p95.

Before implementation, freeze a measured regression budget. A proposed starting budget is a warm-median increase no greater than the larger of 250 ms or 10% against the matched current build. That is a proposed gate, not a measured capability or a target launch time. Compare workflow-off and workflow-on cost separately.

#### Measuring time to the first stroke

For a direct-to-drawing profile, turn off **Show Startup Window when OpenToonz
Starts** under **Preferences > General**. Under **Preferences > Tools**, set
**Default Startup and New Scene Tool** to **Brush Tool**. Use a room with a
visible Viewer and an editable cell. Keep the same tablet settings and level
type across runs. These choices remain under the artist's control.

For a diagnostic launch, set `GROUNDZERO_STARTUP_TIMING=1` in the launching
terminal's environment, then start the packaged application from that terminal.
The `groundzero-startup` lines report elapsed milliseconds from entry into the
GUI launch path. The clock excludes executable and library loading before
`main`. The trace prints fixed stage names and timings only. Unset the variable
for ordinary use.

| Marker | What to compare |
| --- | --- |
| First main window paint | The shell has painted. A saved scene may still be loading. |
| First visible scene viewer draw | A visible viewer completed its drawing path. GPU presentation may follow. |
| Entering native application event loop | Tool selection, tablet setup, requested scene loading and recovery prompts have run. |
| First Brush press dispatched and returned | The enabled Brush received mouse or pen input. The interval between the markers includes processing the initial press. |
| Checking optional startup services | The normal launch path has passed both window paint and setup. A busy tool postpones the check. |

Time to dispatch includes the operator's reaction. Pair the trace with an
external observation from launching the executable to the first visible ink.
Check a short tap and a continuous stroke across the delayed service check.
Repeat with the startup window enabled, many scenes, a slow project root,
an already open Storyboard and Cadmium set to each startup mode. Also switch
projects and close the startup window during a preview read. Earlier results
must never appear in the new project.

#### What waits for the editor

The splash closes after the main window is shown. Opening the project selector
or resolving a recent scene can still search project roots synchronously.
The startup window lists scene files and decodes visible previews on pool
threads. The UI inserts rows in small batches and owns all widgets and pixmaps.
Changing folders or hiding the list discards its outstanding replies.

Automatic update checks and an explicitly requested Cadmium preload get a
1.5 second grace period after both setup and first paint. They retry after
active input. Model verification and inference use the existing worker paths.
Off and Load when needed skip automatic preload. Opening settings can create
the controller without initializing networking. Immediate manual requests
take precedence.

Format registration, plug-in discovery needed for commands and scenes,
saved tool selection, tablet setup and crash recovery still run during launch.
The changes preserve the saved workspace, startup window and tool preferences.
No measured speedup or launch budget has been established for this build.

### W1 — make activation explicit

Use the existing room/panel factories with a small capability/activation layer. Lightweight profile registration is allowed at launch; expensive model construction, directory discovery and thumbnail rendering require activation.

Saved layout restoration, including floating docks, must honor profile ownership. Keep a missing/disabled optional pane from forcing a workflow change or a blank first window. Provide a recoverable fallback to the ordinary workspace without deleting the saved layout.

A workflow switch is validated and deferred until its originating menu returns. Preserve scene, frame, current column, dirty state, undo history and playback/capture safeguards.

### W2 — port general improvements first

Review common UI/selection/command changes against the current source and shared Qt compatibility layer. Port one coherent behavior at a time. Keep workflow-specific actions discoverable inside that workflow; do not add storyboard controls to every room's toolbar.

### W3 — connect the optional Storyboard workflow

Attach richer views progressively to Plan 3's native adapter; incomplete prototypes may land while that adapter develops. Do not introduce an independent timing model merely to display imported panels. Document entry latency and cancellation; load visible thumbnails first and cancel obsolete requests.

### W4 — optional production and external tools

Enable production integrations, project watchers and network synchronization independently. Opening Storyboard alone must not activate them. Existing related-application launchers keep their explicit configured paths and cleaned Qt/stuff environment.

Measure external launch as dispatch, process created and target ready separately. startDetached success is not proof that another application has finished startup. Keep scene transfer/conversion as a separate explicit command.

## Acceptance and stop conditions

| Scenario | Required result |
| --- | --- |
| Fresh non-storyboard launch | Ordinary usable drawing window; no workflow wizard, board prompts or storyboard controls. |
| Workflow inactive | Zero storyboard model activation, project scans/watchers, thumbnail jobs or production/network requests attributable to the optional feature set. |
| Switch and switch back | Menu/Preferences agree; scene, frame, column, dirty state and undo survive; capture/playback guards remain effective. |
| Board closed / workflow left | Pending work and observers detach safely; undo and document save remain usable. |
| Saved layouts / missing optional panel | Restore only selected capabilities; recover gracefully without changing scene data. |
| Qt 6 / native Apple silicon | Selected features use the common Qt adapters and matching native dependencies; no Qt 5-only imports hidden in UI code. |
| Measured launch | Raw samples and matched median meet the agreed budget; first usable input is not delayed by optional background preload. |

Extend existing room-switch and ui_externalapplications fixtures. Add only the minimal startup instrumentation needed to distinguish core and optional work. Do not build another testing framework or run the entire artist/MCP suite for a menu/layout change.

This milestone is complete when profile ownership and lazy activation are enforced, selected general improvements are recorded, workflow-off startup meets its measured budget, and the optional storyboard entry is ready for the separate native feature plan. No production integration or feature-complete Ztoryc clone is needed to close this phase.
