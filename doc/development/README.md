# Groundzero development plans

Published planning snapshot: 6 December 2026. These plans describe proposed work, not completed ports or a promise of release readiness.

| Order | Plan | Result |
| --- | --- | --- |
| 1 | [Selective OpenToonz-master synchronization](opentoonz-sync.md) | Bring useful current OpenToonz fixes into Groundzero while advancing Qt 6 and native Apple silicon. |
| 2 | [Ztoryc improvements and separate workflows](ztoryc-workflows.md) | Port useful workspace improvements without putting storyboard UI or services into ordinary drawing startup. |
| 3 | [Native storyboard alignment with Ztoryc](native-storyboarding.md) | Extend Groundzero's Xsheet/Timeline-based storyboarding through a shared native scene model and explicit interchange. |

## Direction

- Prioritize reliable, responsive, AI-independent 2D work.
- Make Qt 6 and native Apple silicon the modernization targets. Keep the Qt 5 compatibility needed for existing builds and sensible upstream ports until the Qt 6 candidates are qualified.
- Keep fresh launch simple: open the ordinary drawing workspace promptly. Workflow selection belongs in the Workflow menu, without a compulsory setup wizard.
- Existing users retain their chosen workspace. Optional storyboarding must not add startup scans, services, thumbnails, prompts or controls for people who do not use it.
- Preserve native scenes and edits. A workspace selection never converts a scene, changes its role or rewrites its timing.
- Use small, reviewable implementation batches with explicit completion criteria. Run the deciding checks once; expand only for a failure or a newly affected surface.

## Pinned sources

| Source | Planning revision |
| --- | --- |
| [Groundzero edition](https://github.com/OpenAnimationLibrary/groundzero/commit/cd5390d7af7a7111d2346a498d7e7a53ee7befb0) | cd5390d7af7a7111d2346a498d7e7a53ee7befb0 |
| [OpenToonz master](https://github.com/opentoonz/opentoonz/commit/c0366e92a5704ac27f57ac7b500110193b74c78b) | c0366e92a5704ac27f57ac7b500110193b74c78b |
| [Ztoryc master](https://github.com/matitanimata/ztoryc/commit/eb8b93a2b556e88c8b2b776aadd97d46bb65c40f) | eb8b93a2b556e88c8b2b776aadd97d46bb65c40f |

Refresh the inventory against later source revisions before each implementation batch; do not silently move these planning baselines.

## First implementation queue

1. Finish review of the existing [macOS arm64 Qt 6 foundation, PR #210](https://github.com/OpenAnimationLibrary/groundzero/pull/210). It is an opt-in candidate, currently unqualified, not a second implementation to recreate.
2. Port the small upstream Timeline redo and Linux SVN fixes, followed by folder rename consistency and MyPaint responsiveness.
3. Adapt fractional DPI as one coherent Qt 5/6 coordinate-system change; reconcile already-shared FX features instead of importing them twice.
4. Establish normal packaged-startup measurements and workflow activation boundaries.
5. Repair existing native storyboard data/undo reliability, then build the shared storyboard adapter before adding richer Ztoryc-style editing.

Plans 2 and 3 may be designed alongside synchronization. Large Ztoryc imports should wait for stable Qt 6/build and scene-data boundaries.

## Completion and attribution

Each batch records its source SHA, Groundzero result SHA, disposition (imported, adapted, already present or deferred), acceptance result and remaining limits. Preserve source provenance and applicable copyright/license notices. Use public source references and the repository owner's authorized GitHub commit metadata; attribution must not become an obstacle to publication. Public source maintainers remain authoritative for their published attribution; link their canonical project/commit pages and refresh the record when they update it. Do not invent identities or expose credentials, private sessions or unrelated private data.

[PR #209](https://github.com/OpenAnimationLibrary/groundzero/pull/209) supplies proposed reusable agent profiles and a compatibility ledger. These plans remain usable independently of that PR. Repository builds/tests and failure diagnosis follow [CLAUDE.md](../../CLAUDE.md); proposed validation is not evidence that a port already passes.
