# Plan 3: align native Xsheet/Timeline storyboarding with Ztoryc

Status: dedicated proposed plan. The [general Ztoryc workflow plan](ztoryc-workflows.md) owns activation and fast launch; this plan owns storyboard data, editing and interchange. Use the [pinned source revisions](README.md#pinned-sources).

> Groundzero is continually work in progress. Experimental ports may land with incomplete or untested behavior and documented defects. The validation and completion targets below guide subsequent work; they are not prerequisites for adding a port or requirements for a full qualification campaign.

## Outcome and invariant

Extend Groundzero's native storyboarding toward Ztoryc's broader Board, Animatic and Shot Editor capabilities while keeping a single scene-editing system.

The Xsheet/Timeline owns exposures, timing, audio, camera/rig/FX animation and nested scene timing. Native cards and richer storyboard views project that same scene. Optional descriptive metadata adds meaning; it must not become a second editable timing database that silently overrides native edits.

Storyboarding remains selectable through the Workflow menu. Users who do not select it retain the ordinary drawing/animation UI and incur no storyboard startup work.

## What already exists

The [native Storyboard pane](../storyboard.md) derives a card from each navigation-tag interval, ending at the next tag or scene end. It supports captions, notes, bounded animatic playback, optional camera thumbnails and timing-aware reorder.

Groundzero's shared [StoryboardTiming planner/transaction](https://github.com/OpenAnimationLibrary/groundzero/blob/cd5390d7af7a7111d2346a498d7e7a53ee7befb0/toonz/sources/toonz/storyboardtimingcore.h) already handles native track movement, locks, sound source offsets, keyframes and explicit bake decisions. Reuse it across views.

Ztoryc uses [PanelData and ShotData](https://github.com/matitanimata/ztoryc/blob/eb8b93a2b556e88c8b2b776aadd97d46bb65c40f/toonz/sources/toonz/ztorymodel.h#L60), including multiple panels in a shot bound to a child-scene column and an immutable identifier. This differs from Groundzero's arbitrary whole-Xsheet tag intervals. One native tag is not automatically one Ztoryc shot, and one sub-xsheet is not automatically a shot either.

## Feature and data mapping

| Area | Native Groundzero basis | Ztoryc capability | Proposed alignment |
| --- | --- | --- | --- |
| Panel range | Tag-to-next-tag interval over the native Xsheet | Panel start frame and duration inside a shot | Derive timing from native data; explicitly map native intervals to panels. |
| Shot structure | Ordinary columns and optional nested xsheets | UUID-bound child-scene shot containing multiple panels | Explicit, previewed grouping/binding; no automatic restructuring of existing scenes. |
| Caption / numbering | Free tag label | Sequence, shot and panel labels plus IDs | Keep captions separate from numbering and stable identity. |
| Notes / dialogue / action | Existing tag notes, currently one-line GUI | Distinct panel dialogue, action and notes; shot/VFX notes | Preserve existing text verbatim; add richer fields without conflation or truncation. |
| Color | Navigation-tag display color | Lighting annotation color; no matching panel tag-color field | Preserve tag color independently; never map it to lightColor. |
| Camera | Native camera keys and optional first-frame render | Start/end framing overlays, movement classification and annotations | Derive movement from native camera animation; store descriptive overlays separately, with explicit child/global frame mapping. |
| Reorder / retime | Shared native planner and transaction | Board/Animatic resequencing, split/merge/ripple operations | One native command layer, with locks, audio, keys, rollback and explicit baking. |
| Copy / clone / delete | Xsheet/level/cast ownership and native undo | Shared versus deep copies, shot IDs and metadata restoration | Selectively adapt operation semantics; views delegate to shared commands. |
| Output / script | Native scene and existing media output | Script import, storyboard PDF, annotated animatic, per-shot audio/layouts | On-demand adapters after the scene mapping and loss reporting are reliable. |
| Production | No equivalent full production model | Project shots, tasks, assets, assignees and external bindings | Separate later integration consuming stable IDs, with no automatic network/role changes. |

The upstream README describes broader capabilities; each proposed port still needs a code-level dependency audit. A feature listed here is not a claim of current Groundzero support.

## Design boundaries

### One scene model and undo history

Create a widget-independent storyboard adapter over the native Xsheet. Expose panel intervals, explicit shot grouping, child-scene bindings, labels, annotations and camera-derived previews.

Route changes from native cards, rich cards and Animatic back through common commands. Prevent recursive notifications and duplicate undo entries. Undo must work with every storyboard pane closed and after switching workflows.

Reuse the existing exact-move versus explicit-bake distinction. Baking expressions, cycles, remaps or unsupported interpolation loses editability; it requires a disclosed choice and must never masquerade as a lossless round trip.

Learn from Ztoryc's [shared shot operations](https://github.com/matitanimata/ztoryc/blob/eb8b93a2b556e88c8b2b776aadd97d46bb65c40f/toonz/sources/toonz/ztoryshotops.h) and [widget-independent undo/audio snapshots](https://github.com/matitanimata/ztoryc/blob/eb8b93a2b556e88c8b2b776aadd97d46bb65c40f/toonz/sources/toonz/ztoryundo.h). Preserve Groundzero's native planner instead of transplanting another resequencer.

### Stable identity and explicit mapping

Frame numbers, column indices and labels are presentation/location, not durable identities. Allocate rich-data IDs only during explicit authoring or confirmed import; merely opening a legacy scene remains read-only.

The mapping records document identity/revision, panel and shot IDs, native tag binding, child-scene identity, local/global frame basis, rational frame rate and range boundaries. Detect duplicate IDs, duplicate labels, moved/deleted targets and ambiguous bindings; never guess silently.

A duration edit is a planned native timeline operation. Cached board timing is refreshed from the resulting scene. Transitions must be represented by supported native compositing/timing or reported as unsupported.

### Compatibility and persistence before richer fields

Current native notes append a value to the tag payload. The [native format guide](../storyboard.md#file-format-and-compatibility) explicitly states that older OpenToonz readers reject a tag containing notes. Existing tag-only scenes are a different compatibility case from scenes using notes.

Do not append further rich fields to the legacy tag tuple. Design versioned optional bridge metadata outside ordinary portable tag payloads, with a sidecar schema and association/recovery rules reviewed before implementation. Preserve existing native notes and original files; do not silently migrate them.

Scene and metadata save/recovery must identify the same revision. Define interrupted-write recovery, Save As, project copying, missing sidecars, unknown versions/fields, read-only targets and stale-source detection. Preserve unknown source metadata opaquely where possible; refuse destructive writeback when it cannot be retained.

An explicit stock-compatible copy may omit unsupported metadata only after showing its capability/loss report. Keep the native original untouched. A visually baked export is not proof that expressions, rigs, notes or production metadata remain editable.

### Separate workspace, scene role and production

Do not import Ztoryc's global role/save hooks as part of a room layout. Its [scene-class contract](https://github.com/matitanimata/ztoryc/blob/eb8b93a2b556e88c8b2b776aadd97d46bb65c40f/toonz/sources/toonz/ztorysceneclass.h), first-save workflow-derived role and workflow-specific audio restrictions express Ztoryc product semantics.

Groundzero choosing Storyboard must not classify a scene, rename columns, convert child scenes, restrict ordinary audio import, write sidecars, publish production status or activate synchronization. Production features require their own explicit activation.

## Implementation milestones

| Milestone | Deliverable | Evidence and follow-up target |
| --- | --- | --- |
| SB0 — native reliability | Finish the existing Remove Frame full-tag undo work; preserve caption, notes, original color and default-color preference. Add stale-editor/scene-switch checks where warranted. | Remove → undo → redo → undo with tagged/untagged frames, neighbors and save/reopen; no duplicate/sentinel tags or changes to the user's color preference. |
| SB1 — read-only adapter | Native interval/shot-binding projection independent of all storyboard widgets. | Native cards, adapter and Timeline agree after ordinary edits, nested-scene navigation and undo. Opening legacy content writes nothing. |
| SB2 — metadata and shared commands | Stable IDs, richer text/annotations, save/recovery and coherent undo. | Save As/recovery/unknown-field cases are explicit; edits remain undoable with the board closed. |
| SB3 — optional rich views | Board/Animatic/Shot Editor surfaces selected from the Storyboard workflow, backed by the same adapter. | Editing one surface updates the others; no duplicate clock, scene restructuring or UI dependency in undo. Workflow-off startup remains unchanged within its measured budget. |
| SB4 — editing operations | Multi-panel grouping, copy versus deep clone, split/merge/reorder/retime and reviewed camera/linked-audio behavior. | Existing native timing transactions preserve cast ownership, locks, offsets, keys and rollback. Unsupported cuts/bakes report their losses. |
| SB5 — output and interchange | On-demand PDF/animatic/shot-layout/audio exports, then previewed Ztoryc import/export; stage script formats separately. | Mapping and capability/loss preview before applying; cancellation or failure leaves source scene, assets and history unchanged. Reimporting the same snapshot is idempotent. |
| SB6 — production adapters | Optional local production summaries and, later, separately enabled external synchronization. | No production/network startup merely from opening a storyboard; stable shot IDs do not change native timing. |

Reuse already assigned work for SB0; do not launch a duplicate implementation simply because its draft has not appeared.

## Deciding acceptance scenarios

Use existing native UI, editor-command and storyboard/timing fixtures. Add cases to those paths rather than another test framework.

- Legacy tag-only scene; notes-bearing native scene; duplicate labels; Unicode and multiline rich text; missing or ambiguous bindings.
- One multi-panel shot, ordinary multi-column intervals, shared subscene, deep clone and changed column order.
- Audio crossing cuts, source offsets, camera keys, rigs/FX, nested xsheets, remaps/expressions, locks and explicit bake losses.
- Native edit → save/reopen → bridge export → Ztoryc edit → import preview → commit → undo/redo → save/reopen.
- Unknown metadata, missing assets, unsupported transitions/camera spaces, frame-rate conversion, Save As and interrupted paired saves.
- Workflow off → Storyboard → workflow off, including floating panes, pending thumbnail cancellation and undo after panes close.

Measure normal startup and workflow-entry latency under Plan 2. The hard isolation gate is zero inactive storyboard service activation, project scans/watchers, thumbnail jobs and network requests; durable scene metadata and undo state may remain resident. Choose numeric budgets from matched baseline measurements; do not claim an unmeasured startup gain.

Run the focused deciding checks per milestone on affected supported Qt/platform paths. Reserve the broader installed-package and stock-target scene comparisons for the appropriate integration/release checkpoint. Completion means a dependable native workflow with explicitly qualified capabilities, not feature parity inferred from a similar interface.
