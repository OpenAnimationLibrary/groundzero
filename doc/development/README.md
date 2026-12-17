# Groundzero development plans

Published planning snapshot: 6 December 2026. These plans describe proposed work, not completed ports or a promise of release readiness.

Current execution sequence: [next phase — common 2D improvements and continuing fork adoption](next-phase.md). It records landed work, the pending Vector Actions integration, Screen Recorder menu recovery, Shape Tweens and the next Tahoma2D/Ztoryc inventory. The source checkpoints below remain the original planning baselines.

| Order | Plan | Result |
| --- | --- | --- |
| 1 | [Selective OpenToonz-master synchronization](opentoonz-sync.md) | Bring useful current OpenToonz fixes into Groundzero while advancing Qt 6 and native Apple silicon. |
| 2 | [Ztoryc improvements and separate workflows](ztoryc-workflows.md) | Port useful workspace improvements without putting storyboard UI or services into ordinary drawing startup. |
| 3 | [Native storyboard alignment with Ztoryc](native-storyboarding.md) | Extend Groundzero's Xsheet/Timeline-based storyboarding through a shared native scene model and explicit interchange. |
| 4 | [Compatible OT-Dev and OT3D ports](related-forks.md) | Add missing common 2D and optional 3D capabilities without duplicating shared code or replacing Groundzero's Qt/scene contracts. |
| 5 | [Active OpenToonz PR ports](active-opentoonz-prs.md) | Bring useful still-unmerged proposals into Groundzero experimentally, starting with Hide Line Tool. |
| 6 | [Vector Actions, then live Shape Tweens](vector-animation.md) | Follow Hide Line with OT3D control point Actions; add konero's #7315 next while retaining Groundzero's vector data and timing. |

## Direction

- Prioritize reliable, responsive, AI-independent 2D work.
- Make Qt 6 and native Apple silicon the modernization targets. Keep the Qt 5 compatibility needed for existing builds and sensible upstream ports until the Qt 6 candidates are qualified.
- Keep fresh launch simple: open the ordinary drawing workspace promptly. Workflow selection belongs in the Workflow menu, without a compulsory setup wizard.
- Existing users retain their chosen workspace. Optional storyboarding must not add startup scans, services, thumbnails, prompts or controls for people who do not use it.
- Preserve native scenes and edits. A workspace selection never converts a scene, changes its role or rewrites its timing.
- Use small, reviewable implementation batches with explicit completion criteria. Run the deciding checks once; expand only for a failure or a newly affected surface.

## Experimental integration policy

Groundzero is continually work in progress. Ports may land with incomplete functionality, known defects or paths not yet tried. Full validation, complete feature parity and upstream acceptance are not prerequisites to adding useful code. Record the implemented subset, known gaps and next work; do not describe unrun behavior as working.

The checks and completion targets in these plans guide ongoing improvement and later release decisions. They are not a requirement to finish every function or execute a full matrix before an experimental port can land. Use targeted evidence where it helps; avoid repeated or unrelated testing.

Accepted-master fixes, OT-Dev/OT3D ports and active upstream proposals are parallel source streams with one shared duplicate/provenance ledger. Hide Line is the first active-PR pilot and need not wait for the entire accepted-master backlog or Ztoryc work.

## Adoption, adaption and continuing sync

The goal is to keep Groundzero in sync as far as practical with OT-master, Tahoma2D, Ztoryc, OT-Dev and OT3D. Prefer adopting shared implementation and subsequent fixes directly. Use adaption for demonstrated differences in Groundzero's Qt 5/6 support, native Apple silicon, scene contracts or optional workflows, and keep those adjustments small and explicit.

Use source history where available and preserve source authorship. A shared fix may reach several forks under different commit IDs; record the original source and semantic equivalents once, then reconcile the missing delta. Do not treat a shared ancestor as proof that current behavior or file formats are interchangeable.

For each adopted topic:

1. Record the source repository, PR/commit range, source base/head, dependencies and Groundzero result. Classify it as adopted unchanged, adopted with adaption, already present, partial or deferred.
2. Keep the source change and local adaption in separate commits where practical. Reuse existing compatibility helpers and shared commands instead of scattering fork-specific conditions through copied code.
3. Retain a last-reviewed source revision. On the next sync, inspect the source range/diff, bring forward relevant fixes and new behavior, then reapply only the necessary local adjustments. Keep local hardening and credit intact.
4. Record source compatibility, editable interchange, rendering and binary/plugin compatibility separately. Mark evidence as reviewed, tried, failing or untried; source adoption alone proves none of them.
5. Use focused checks for the affected behavior. Incomplete experimental adoption may land with documented gaps; broad qualification remains a later integration/release activity.

Use **Adopt** in a PR title when bringing another project's feature or fix into Groundzero. For example: **Adopt Tahoma2D's Save and Render option**. That is a naming example, not a claim that this feature has been audited or adopted. Explain any required adaption, omissions and follow-up source fixes in the body. Reserve **Sync** for an actual synchronization batch and **Adapt** for a change whose primary purpose is compatibility work.

Once the current implementation batch is moving, the next concentrated adoption track is Tahoma2D and Ztoryc through [Plan 2](ztoryc-workflows.md#next-track-tahoma2d-and-ztoryc-adoption). Plans 1, 4 and 5 continue to share the same provenance/update discipline.

## Pinned sources

| Source | Planning revision |
| --- | --- |
| [Groundzero edition](https://github.com/OpenAnimationLibrary/groundzero/commit/24af19dac20d595c2b850b399b4854f6b34466d5) | 24af19dac20d595c2b850b399b4854f6b34466d5 |
| [OpenToonz master](https://github.com/opentoonz/opentoonz/commit/c0366e92a5704ac27f57ac7b500110193b74c78b) | c0366e92a5704ac27f57ac7b500110193b74c78b |
| [Ztoryc master](https://github.com/matitanimata/ztoryc/commit/eb8b93a2b556e88c8b2b776aadd97d46bb65c40f) | eb8b93a2b556e88c8b2b776aadd97d46bb65c40f |
| [Tahoma2D master](https://github.com/tahoma2d/tahoma2d/commit/0ca33cb8af95d8b1648889d336e50e23dd9cfb2b) | 0ca33cb8af95d8b1648889d336e50e23dd9cfb2b |
| [OT-Dev edition](https://github.com/OpenAnimationLibrary/opentoonz-dev/commit/959a941bd47530767aef186a9c91d7ac2833d05f) | 959a941bd47530767aef186a9c91d7ac2833d05f |
| [OT3D main](https://github.com/OpenAnimationLibrary/ot3d/commit/e0a91b25472d3edd66c87727dd65fe580244db31) | e0a91b25472d3edd66c87727dd65fe580244db31 |

Plans 1–3 retain source anchors from cd5390d7; the intervening edition change through 24af19da contains the plans/policy documentation, not new product code. Plans 4–5 use the later edition snapshot.

The Tahoma2D checkpoint was added for Plan 2's adoption/sync addendum; the earlier planning baselines remain unchanged.

Refresh the inventory against later source revisions before each implementation batch; do not silently move these planning baselines.

## Initial implementation queue (historical)

Timeline redo/Linux SVN (#212) and Hide Line (#214) have since merged into edition. Vector Actions requires the integration tracked in #219; #218 adds the optional batch renderer selector. Follow [the next-phase sequence](next-phase.md) for current priorities rather than repeating these initial imports.

1. Finish review of the existing [macOS arm64 Qt 6 foundation, PR #210](https://github.com/OpenAnimationLibrary/groundzero/pull/210). It is an opt-in candidate, currently unqualified, not a second implementation to recreate.
2. [The Timeline redo/Linux SVN batch, PR #212](https://github.com/OpenAnimationLibrary/groundzero/pull/212) is merged; continue folder rename consistency and MyPaint responsiveness.
3. Follow [Hide Line's experimental port, PR #214](https://github.com/OpenAnimationLibrary/groundzero/pull/214) with [Vector Actions](../vector_actions.md), then **OpenToonz #7315 Shape Tweens as the next vector addition**, under the [dedicated integration plan](vector-animation.md). Small independent fixes may proceed alongside this sequence. Specialized 3D pieces remain optional.
4. Adapt fractional DPI as one coherent Qt 5/6 coordinate-system change; reconcile already-shared FX features instead of importing them twice.
5. Establish normal packaged-startup measurements and workflow activation boundaries.
6. Repair existing native storyboard data/undo reliability, then build the shared storyboard adapter before adding richer Ztoryc-style editing.

Plans 2 and 3 may be designed alongside synchronization. Large Ztoryc imports should wait for stable Qt 6/build and scene-data boundaries.

## Completion and attribution

Each batch records its source SHA, Groundzero result SHA, disposition (imported, adapted, already present or deferred), acceptance result and remaining limits. Preserve source provenance and applicable copyright/license notices. Use public source references and the repository owner's authorized GitHub commit metadata; attribution must not become an obstacle to publication. Public source maintainers remain authoritative for their published attribution; link their canonical project/commit pages and refresh the record when they update it. Do not invent identities or expose credentials, private sessions or unrelated private data.

[PR #209](https://github.com/OpenAnimationLibrary/groundzero/pull/209) supplies proposed reusable agent profiles and a compatibility ledger. These plans remain usable independently of that PR. Repository builds/tests and failure diagnosis follow [CLAUDE.md](../../CLAUDE.md); proposed validation is not evidence that a port already passes.
