# Plan 5: experimental ports of active OpenToonz PRs

Status: proposed execution queue for still-unmerged OpenToonz work. This is separate from [accepted-master synchronization](opentoonz-sync.md) and [OT-Dev/OT3D ports](related-forks.md).

Groundzero is continually work in progress. A useful upstream proposal may be added before upstream acceptance, before every function works, and before comprehensive validation. Record incomplete, broken and untried behavior honestly and improve it incrementally. Draft status, upstream CI delays or a conflicted upstream merge are not automatic reasons to reject a Groundzero port.

## First pilot: Hide Line Tool

[OpenToonz #6973](https://github.com/opentoonz/opentoonz/pull/6973), by Ahl76, is the first experimental feature port. Pin its reviewed production delta to **c548e09a1debad859787391d75e8732622f716af** in [Ahl76/opentoonz](https://github.com/Ahl76/opentoonz/tree/c548e09a1debad859787391d75e8732622f716af).

At this snapshot it is an open draft with upstream merge conflicts, touching 46 files. That does not prevent adapting it to Groundzero. Extract the feature delta at the recorded head; do not merge the contributor's moving master branch.

The change has no CI files, standalone test suites or test assets to strip. Its icons and translations are production resources. Preserve appropriate public author/co-author attribution and source links.

### What the feature adds

Hide or reveal parts of a vector stroke without deleting its geometry:

- **Invisible:** suppress ink but retain the fill barrier.
- **Hidden:** suppress ink and let fill pass through.
- An editing overlay distinguishes the two states; the overlay is not final rendered ink.
- The current proposal also contains Frame Range, paired-guide, Lasso and Follow Ink work. These are existing source capabilities to bring across progressively, not features to invent from scratch.

### Groundzero-specific adaptation map

| Area | Incremental port work |
| --- | --- |
| Stroke ranges | Add range state to VIStroke and preserve it through copies, split/join, erase and rebuilding. Keep Groundzero stroke opacity, opacity envelopes and groups; range visibility and opacity are complementary data. |
| PLI persistence | Admit the new segment tag in Groundzero's hardened stroke-group child allowlist. Reconcile count/payload/endpoints/mode handling with its existing bounds checks before allocating. Keep the current upstream dynamic-width writer correction. |
| Inbetweening | Groundzero uses matched stroke pairs. Map mask interpolation through both pair.first and pair.second, rather than upstream's raw stroke index, and retain opacity interpolation. |
| Rendering / fill | Preserve the separate Invisible and Hidden fill semantics through the current opacity-aware vector path. Integrate editing indicators with the existing Viewer and export behavior as each part becomes available. |
| Qt 6 / native Apple silicon | Use Groundzero's existing event, cursor, property and menu conventions. The legacy GL overlay needs adaptation/review; the patch introduces no new architecture-specific dependency. |
| Undo and editing integration | Retain masks and ordinary style/geometry state through native undo. Existing past discussion reports were subsequently fixed/confirmed; do not label historical crashes or save failures as current blockers without new evidence. |

These are implementation notes for an experimental landing, not a prerequisite for a full validation campaign.

### Landing sequence

1. **Core and tool:** bring across current-frame hide/unhide, the two visibility modes, overlay command, storage and undo integration. An incomplete first port is acceptable when its usable and missing parts are described.
2. **Editing integration:** refine split/join/erase, copying, opacity, fill and matched-stroke inbetween behavior as follow-up deltas.
3. **Expanded interaction:** carry across Frame Range, paired guides, Lasso and Follow Ink, resolving local input/DPI overlaps.
4. **Conversion and compatibility follow-ups:** record actual outcomes and improve them without treating completion of every route as permission to add the tool.

Known limitation: conversion to Toonz Raster may turn masked parts back into ordinary ink. Older vector readers may reject or lose the new persistent data. Preserve the original and describe any explicit compatible-copy or baking behavior. Do not imply that a non-destructive tool guarantees a lossless old-reader/export round trip.

## Initial active-PR queue

All entries were open/unmerged when reviewed on 6 December 2026. Source-gap notes come from code inspection, not proof of Groundzero runtime readiness.

| Priority | Proposal | Pinned head | Initial scope |
| --- | --- | --- | --- |
| First pilot | [#6973 Hide Line](https://github.com/opentoonz/opentoonz/pull/6973) | c548e09a1debad859787391d75e8732622f716af | Experimental vector tool and supporting data/render integration above. |
| Small parallel fix | [#7277 TabBar pixmap guard](https://github.com/opentoonz/opentoonz/pull/7277) | 00c430c7163d16d6404be11d028e8563b0409bcf | Groundzero still has unchecked pixmap indexing; adapt the narrow guard. |
| Small parallel fix | [#7284 reentrant drag-tool lifetime](https://github.com/opentoonz/opentoonz/pull/7284) | a7b98c5c75e09982380442c7bad29ea857192101 | Proposed deferred release/leave mechanism is absent; reconcile with current local lifetime handling. |
| Usability | [#7268 folder selection before opening](https://github.com/opentoonz/opentoonz/pull/7268) | 9838188af4fb758e0772f5a20ece8c8e3c3ff2a1 | Adapt selection behavior after Plan 1's folder rename fix; preserve resource aliases and cancellation. |
| Usability | [#6979 collapsible Style Editor bottom](https://github.com/opentoonz/opentoonz/pull/6979) | b829fd90da0dbccabeb83cb6ec77348a2f87f2a0 | Integrate missing splitter/state behavior without replacing Groundzero's expanded Style Editor. |
| Next vector addition after OT3D Vector Actions | [#7315 Shape Tweens](https://github.com/opentoonz/opentoonz/pull/7315) | c90e9cee259f1b684c3c1b85df98a66df9de6ee6 | Follow the [dedicated vector plan](vector-animation.md): shared evaluated poses, topology ownership, matched pairs, opacity/Hide Line, cache identity and conversion. This is native inbetween ranges, not a promise of order-independent morphing. |

Other active proposals can be added as they become useful. Cel FX proposals need a semantic-delta check first because Groundzero already contains related FX. Compiler-warning proposals may mix platform/legacy changes; import useful diagnostics corrections without restoring Qt 5-only or unrelated scanner/build assumptions.

## Source tracking and updates

For each topic record the source PR and pinned head, original author/co-authors, production delta, local conflicts/adaptations, implemented subset, known gaps and Groundzero commit/PR.

Use one topic branch per feature and small follow-up commits where practical. Source authors may change or force-push their proposals; compare the new source tree/patch against the recorded head and retain local fixes. Do not blindly reset Groundzero to the source branch.

If upstream later merges, revises or declines a proposal, update the ledger. Upstream rejection does not automatically remove a useful Groundzero feature; assess the actual reason. If Plan 1 later reaches the same code through master, recognize the existing port and reconcile only new deltas.

All upstream submissions remain separate and go through OT-Dev staging. Importing a proposal into Groundzero does not imply upstream approval or permission to modify the author's branch.

## Evidence without blocking progress

Describe evidence as source-reviewed, builds, operation tried, known failure or not yet tried. Historical upstream CI is useful context, not Groundzero Qt 6/arm64 qualification.

Use focused existing checks when they help the next implementation decision. Do not require a full platform/feature matrix, repeated artist/MCP runs or proof of complete functionality before a port can land. Keep ordinary launch and native scene behavior isolated from optional experimental services, preserve source data, and document exceptions rather than concealing them.

Initial Hide Line implementation is published on the feature/hide-line-experimental branch, using the pinned source delta and the local adaptations above. See the [experimental user guide](../hide_line.md) for controls and known limitations. Native runtime, conversion and Qt 6/arm64 behavior remain unqualified. The follow-up vector sequence is [OT3D Vector Actions, then #7315 Shape Tweens](vector-animation.md); the small TabBar and drag-lifetime fixes remain independent topics.
