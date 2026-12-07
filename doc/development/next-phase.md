# Next phase: common 2D improvements and continuing fork adoption

Planning snapshot: 6 December 2026. This is an execution sequence for the
[existing development plans](README.md), not a replacement roadmap or a release
readiness assessment. Product changes are proposed separately.

## Starting point

Reviewed Groundzero edition at
[5a097b3c](https://github.com/OpenAnimationLibrary/groundzero/commit/5a097b3c079f5219b13d42306fe4f59a0ddefb5c).

| Topic | Observed state | Next action |
| --- | --- | --- |
| Timeline redo / Linux SVN | [#212](https://github.com/OpenAnimationLibrary/groundzero/pull/212) merged into edition. | Carry forward; do not schedule another import. |
| Hide Line | [#214](https://github.com/OpenAnimationLibrary/groundzero/pull/214) merged into edition. | Preserve masks, opacity and fill semantics during vector updates. |
| Vector Actions | [#215](https://github.com/OpenAnimationLibrary/groundzero/pull/215) merged into a feature branch; [#219](https://github.com/OpenAnimationLibrary/groundzero/pull/219) is open to integrate it into edition. | Confirm the destination branch contains the implementation before basing Shape Tweens on it or listing it in a release. |
| Optional batch renderer | [#218](https://github.com/OpenAnimationLibrary/groundzero/pull/218) merged. | Keep the main renderer the standard tcomposer.exe; retain the optional local Tasks override. |
| Focused tooling CI | [#216](https://github.com/OpenAnimationLibrary/groundzero/pull/216) merged. | Use existing routing; keep broad MCP qualification off routine adoption work. |
| macOS arm64 Qt 6 | [#210](https://github.com/OpenAnimationLibrary/groundzero/pull/210) remains an opt-in packaging candidate. | Continue separately; preserve Qt 5/6 source compatibility and native arm64 dependencies. |
| Screen Recorder reopening | Owner reports the closed panel is missing from the Windows menu. [#220](https://github.com/OpenAnimationLibrary/groundzero/pull/220) proposes the fix. | Review Windows > Screen Recorder, saved room menus and visibility synchronization in the Windows package. |

A merged PR badge alone does not establish that code reached edition. Record the
destination commit for each batch. Refresh these statuses when implementation
starts; this table is a dated observation.

## Immediate release handoff

The Windows release assessment and publication already underway remain a
separate task. Carry #219 and #220 into that assessment when available; do not
automatically expand the release to include the next feature batch.

The recorder fix reuses the existing panel-visibility command. Closing the dock,
using the Windows entry, changing rooms and restarting with the panel hidden
should leave a direct reopening route. Opening the panel must not start or
resume capture. Recording remains explicitly initiated.

The next phase can begin before every experimental feature is fully qualified.
A known defect or untried path is recorded honestly and improved in a follow-up;
it does not trigger a mandatory full product qualification campaign.

## Published immediate queue

The first implementation queue now has separate code proposals against edition:

| Queue item | Proposal | State |
| --- | --- | --- |
| Shape Tweens initial slice | [#224](https://github.com/OpenAnimationLibrary/groundzero/pull/224) | Open; initial live ranges with documented follow-ups. |
| TabBar pixmap guard | [#225](https://github.com/OpenAnimationLibrary/groundzero/pull/225) | Open; independent small correctness port. |
| Folder rename consistency | [#226](https://github.com/OpenAnimationLibrary/groundzero/pull/226) | Open; model/view/child-creation changes kept together. |
| MyPaint selection responsiveness | [#227](https://github.com/OpenAnimationLibrary/groundzero/pull/227) | Open; lazy parameter pages and palette-churn correction together. |
| First common Tahoma2D/Ztoryc improvement | [Structured custom-panel command drops](adoptions/tahoma-custom-panel-command-drops.md) | Proposed in this branch, with a bounded missing/equivalent/partial inventory. |

These are proposed implementations, not completed merges or runtime qualification.
Use the topic records under `adoptions/` for pinned sources and untried behavior.
The larger workflow/storyboard, Viewer Scrub, Preview, Type and DPI topics below
remain follow-on work; opening this batch does not claim they are implemented.

## First implementation batches

Each row is a bounded topic. The order is a priority queue, not a requirement to
complete all earlier work before beginning independent source review.

| Order | Proposed PR / outcome | Source and dependency | Focused Windows evidence |
| --- | --- | --- | --- |
| 1 | Adopt OpenToonz's Shape Tweens: initial live ranges | [OpenToonz #7315](https://github.com/opentoonz/opentoonz/pull/7315), head c90e9cee259f1b684c3c1b85df98a66df9de6ee6. Build on the actual #219 integration result. | Two keys and a live range; endpoint edits update the result; source drawings remain intact; save/reopen, undo and a rendered intermediate frame. |
| 2 | Adopt OpenToonz's TabBar pixmap guard | [#7277](https://github.com/opentoonz/opentoonz/pull/7277), reviewed head 00c430c7163d16d6404be11d028e8563b0409bcf. Recheck the current delta before importing. | Affected tab interactions with empty/missing pixmaps; ordinary populated tabs retain behavior. |
| 3 | Adopt OpenToonz's folder rename consistency fix | [#7276](https://github.com/opentoonz/opentoonz/pull/7276), source topic f9d4f400 in Plan 1. | Rename an expanded folder, create a child immediately, inspect descendant paths/selection; cancellation and failure retain valid paths. |
| 4 | Adopt OpenToonz's MyPaint selection responsiveness changes | [#7318](https://github.com/opentoonz/opentoonz/pull/7318), source topic 9000a398 in Plan 1. Keep widget lifetime and palette corrections together. | Repeated style changes retain parameter values and selection; Groundzero Save As/Revert still works; report responsiveness without inventing a speedup. |
| 5 | Adopt a missing Tahoma2D/Ztoryc common editor improvement | Select the first bounded missing delta from the inventory below. Pin its original source range before creating a code PR. | The chosen command works without a storyboard model; cancellation, undo and scene state remain correct. |

The TabBar guard, browser and brush changes remain separate PRs. For source
topics with abbreviated SHAs above, resolve the full topic SHA from the already
pinned [Plan 1](opentoonz-sync.md) source tree before publication. Refresh moving
proposal heads explicitly and preserve author credit.

### Shape Tweens: useful first slice

Follow the detailed [vector integration plan at the reviewed #219 head](https://github.com/OpenAnimationLibrary/groundzero/blob/28cdb5dd358ae6d8288d74127c021fb4a23764a5/doc/development/vector-animation.md).

- Bring the range model, bounded scene persistence, cached pose evaluation and
  necessary frame consumers together with the commands actually exposed.
- Include write/conversion guards and corresponding undo before allowing tools
  to edit generated poses; a tool must not silently modify held key A.
- Preserve Groundzero matching, Hide Line masks, opacity, time remap and the
  recent Timeline redo correction. Include masks/opacity in cache identity.
- Action/tween composition may initially remain unsupported when generated
  topology differs. Keep Action tracks intact and report the unsupported case.
- Later slices extend matching/connection retention, combined baking and Plastic
  Viewer behavior. These are follow-ups, not admission gates for a useful slice.

This is live native inbetweening, not order-independent morphing.

## Concentrated adoption track: Tahoma2D and Ztoryc

Start the inventory alongside the vector work, then make this the next
concentrated adoption track. Use the checkpoints and update discipline in
[Plan 2](ztoryc-workflows.md#next-track-tahoma2d-and-ztoryc-adoption).
Do not add a new general porting framework or repeat an exhaustive history audit.

| Inventory area | Concrete next review | Deliverable |
| --- | --- | --- |
| General editor commands | Compare command IDs, handlers, clipboard/selection semantics and undo in all three trees. | A short missing/equivalent/partial/conflicting table and one selected missing behavior. |
| Workflow/Room Sets | Compare later Ztoryc changes with the already adopted 53cf5860 room-set baseline. | One missing switch/focus/layout safeguard, if found, independent of storyboard services. |
| Native storyboarding | Review stable panel/shot identity, notes and native timing mapping using Plan 3. | A small widget-independent adapter slice; no separate timing database. |
| Continuing sync | Record original origin, inherited equivalents, source base/head and local adaption. | Extend the current compatibility/provenance records; later updates compare against that head. |

### Confirmed duplicate: Save and Render

Source review found Save and Render already present in Groundzero. It is not a
new adoption candidate:

| Source | Reviewed implementation |
| --- | --- |
| [Tahoma2D render command](https://github.com/tahoma2d/tahoma2d/blob/0ca33cb8af95d8b1648889d336e50e23dd9cfb2b/toonz/sources/toonz/rendercommand.cpp#L836) | Save all; stop on failure/cancellation; otherwise render. |
| [Groundzero render command](https://github.com/OpenAnimationLibrary/groundzero/blob/5a097b3c079f5219b13d42306fe4f59a0ddefb5c/toonz/sources/toonz/rendercommand.cpp#L937) | The same save-before-render command behavior is already implemented. |
| [Groundzero Output Settings](https://github.com/OpenAnimationLibrary/groundzero/blob/5a097b3c079f5219b13d42306fe4f59a0ddefb5c/toonz/sources/toonz/outputsettingspopup.cpp#L264) | Save and Render button invokes the existing command. |
| [Groundzero action registration](https://github.com/OpenAnimationLibrary/groundzero/blob/5a097b3c079f5219b13d42306fe4f59a0ddefb5c/toonz/sources/toonz/mainwindow.cpp#L3067) | The action is registered. |

This establishes an existing source-level equivalent, not historical origin,
all UI variants matching, or runtime parity. Preserve Groundzero's additional
ordinary-Render save handling. The earlier adoption-title example remains a
naming example; do not open a duplicate implementation PR.

## Follow-on queue and limits

After the first useful adoption slices, continue Viewer Scrub, Preview for
drawing and precise Type placement from [Plan 4](related-forks.md). Coordinate
fractional DPI as one Qt 5/6 migration. Treat Windows pen/display behavior as
hardware evidence to collect, not something source inspection establishes.

Keep optional OT3D model/lighting work available as a separate lane. It does not
hold up common 2D improvements. Ordinary launch remains simple, with optional
storyboard/production services activated only when requested.

Keep [#206](https://github.com/OpenAnimationLibrary/groundzero/issues/206) and
[#207](https://github.com/OpenAnimationLibrary/groundzero/issues/207) as separate
macOS findings. #207 remains a low-priority MCP comparison investigation; it is
not evidence to replace tcomposer or expand this phase into broad MCP work.

## Evidence and completion

Builds and tests run in CI under CLAUDE.md. Use the existing affected behavior
fixtures and a brief Windows package check where relevant. This planning change
needs documentation/privacy review only; it introduces no product or workflow
change and claims no new runtime results.

Each implementation PR records source base/head, original authorship, Groundzero
result, local adaption, implemented subset, known failures and untried paths.
Keep native file readability, editable interchange, rendered output and plugin
binary compatibility as separate claims.

This phase has a useful handoff when the initial Shape Tween slice is published,
the small correctness topics have an implemented or explicitly deferred outcome,
and the first genuinely missing Tahoma2D/Ztoryc topic has a bounded implementation
PR. Full storyboard parity, all 3D ports and Qt 6 release-default promotion are
later milestones.
