# Plan 1: selective synchronization with OpenToonz master

Status: proposed implementation plan, based on the [pinned revisions](README.md#pinned-sources) reviewed on 6 December 2026.

> Groundzero is continually work in progress. Experimental ports may land with incomplete or untested behavior and documented defects. The validation and completion targets below guide subsequent work; they are not prerequisites for adding a port or requirements for a full qualification campaign.

## Outcome and boundary

Bring Groundzero into reasonable functional sync with useful accepted OpenToonz-master changes, preserving Groundzero features while advancing Qt 6 and native Apple silicon. Reasonable sync means every reviewed upstream topic has a recorded disposition; it does not mean identical commit history, identical infrastructure or removal of fork-specific behavior.

Use accepted master changes as the initial source. Review unmerged upstream proposals separately. Do not blanket-merge master, copy whole source files over local extensions or import upstream build policy merely because it accompanies a feature.

This plan precedes the [Ztoryc workflow plan](ztoryc-workflows.md) and the separate [native storyboard plan](native-storyboarding.md).

## Establish the real import history

The changelog's fd1dd94f5969aab3c98ce80879e671d532db068e boundary is historical evidence, not proof of present parity.

- [Groundzero #54](https://github.com/OpenAnimationLibrary/groundzero/pull/54) explicitly records a batch of upstream cherry-picks through b2ebe16b6 after rewritten LFS history. It is not a full upstream-history merge.
- [Groundzero #130](https://github.com/OpenAnimationLibrary/groundzero/pull/130) selectively imported OpenToonz #7226, #7228 and #7222 while comparing through 572d59ac5. It excluded #7229, #7210 and #7169 at that time because of conflicts.
- Current master contains topic commits and corresponding merge commits. Count the underlying change once. The Timeline redo references below, for example, have the same patch.
- Compare source behavior and patch identity as well as commit messages. Earlier omission is not proof that an equivalent feature remains absent today.

Create a compact import ledger while implementing, with upstream topic/SHA, affected files, current equivalent, disposition, local adaptation, result SHA and deciding check. Do not make an exhaustive historical reconstruction a prerequisite to the first verified small fixes.

## Initial source-audited queue

These statuses come from source inspection at the pinned Groundzero revision. They are not runtime qualifications.

| Priority | Upstream topic / source | Groundzero finding | Planned treatment and finish condition |
| --- | --- | --- | --- |
| 1 | [Timeline cell-move redo, #7313](https://github.com/opentoonz/opentoonz/pull/7313), 317ee813 / 1e07b05e | Horizontal move still shadows the outer column variables. | Import once. Move, undo, redo and undo must use the intended columns in both Xsheet and Timeline orientations. |
| 1 | [Linux SVN detection, #7316](https://github.com/opentoonz/opentoonz/pull/7316), 51dc602e / 42b62429 | Non-macOS builds currently select svn.exe, including Linux. | Small platform fix: Windows keeps svn.exe; other platforms use svn. Check the affected platform only. |
| 2 | [Folder rename consistency, #7276](https://github.com/opentoonz/opentoonz/pull/7276), f9d4f400 / 84af20af | Active rename is not committed before child creation; cached descendant paths are not updated. | Adapt the complete related model/view changes. Expanded descendants, selection, aliases and immediate child creation must stay consistent; failed/cancelled renames must not invent paths. |
| 2 | [MyPaint selection lag, #7318](https://github.com/opentoonz/opentoonz/pull/7318), 9000a398 / c0366e92 | Parameter widgets are still rebuilt synchronously; the palette/level-update guard is absent. | Adapt cached/lazy settings pages and the palette-churn correction together. Preserve Groundzero Save As/Revert, TrailStyles, parameter values, widget lifetime and palette selection. |
| 3 | [Fractional DPI, #7288](https://github.com/opentoonz/opentoonz/pull/7288), 7ccd773e | Device-ratio helpers still return integers. | One coordinated logical/device-coordinate migration across the 48-file upstream family, adapted for Qt 5/6. Verify mixed screens, picking, pen placement, previews and captures. |
| 4 | [Browser selection, #7223](https://github.com/opentoonz/opentoonz/pull/7223), 004e55e3; [viewer sync, #7237](https://github.com/opentoonz/opentoonz/pull/7237), c003fb8c | The corresponding new selection/view synchronization APIs are absent. | Separate usability topics after browser correctness. Preserve room restoration, command focus and existing preferences; decide new preference defaults explicitly. |
| 5 | [Negative render Shrink, #7267](https://github.com/opentoonz/opentoonz/pull/7267), 91550c40 | The shared render-scale header is absent and Output Settings still clamps below 1. | Optional feature port covering Preview, final/task render and relevant region paths together. Existing positive Shrink output must remain unchanged. |
| 6 | [Vector-region performance, #7314](https://github.com/opentoonz/opentoonz/pull/7314), 7dc55461 | New region/grid/parallel algorithms are absent; atomic stroke IDs are already present. | Isolated algorithm adaptation. Preserve fills, style identity, tiny regions, autoclose, groups, opacity and copy/undo behavior. Demonstrate measured improvement; do not promise the upstream title's speedup. |

Source anchors include [Timeline move](https://github.com/OpenAnimationLibrary/groundzero/blob/cd5390d7af7a7111d2346a498d7e7a53ee7befb0/toonz/sources/toonz/xshcellmover.cpp#L426), [SVN detection](https://github.com/OpenAnimationLibrary/groundzero/blob/cd5390d7af7a7111d2346a498d7e7a53ee7befb0/toonz/sources/toonz/versioncontrol.cpp#L639), [Style Editor](https://github.com/OpenAnimationLibrary/groundzero/blob/cd5390d7af7a7111d2346a498d7e7a53ee7befb0/toonz/sources/toonzqt/styleeditor.cpp#L2590), and [DPI wrapper](https://github.com/OpenAnimationLibrary/groundzero/blob/cd5390d7af7a7111d2346a498d7e7a53ee7befb0/toonz/sources/include/toonzqt/glwidget_for_highdpi.h#L30).

## Reconcile existing equivalents

Do not re-add Windows WIA scanning: the reviewed WIA implementation matches the stock source. This does not imply scanner support on macOS.

Optimized GIF, slider ranges/keyable choices, native source grids, precise FX parameters, indexed color/group controls, Cel Color Keep/Expand and Tone/Highlight already have Groundzero equivalents. Compare deltas, defaults, saved parameter versions and registrations; do not duplicate their FX IDs or overwrite Groundzero variants.

Precise Spectrum needs an adaptation audit: Groundzero has its own precision undo support but lacks upstream's retained-stop setKeyParams API. Check stop insertion/removal, animated keys, structural undo and old-scene output before choosing deltas.

Revisit previously excluded Drop Shadow, Color Matrix and Full Clone only after current-source comparison. Traditional Chinese translation updates are a separate optional import. Upstream CI/AppVeyor, v142 deployment policy and standalone-test removal are excluded from this feature sync unless separately justified for Groundzero.

## Qt 6 and native Apple silicon checkpoints

### S0 — reuse the platform foundation

Review [PR #210](https://github.com/OpenAnimationLibrary/groundzero/pull/210), which already proposes selectable macOS arm64 Qt 5/6 builds, matching deployment tools/plugins, distinct cache/artifact identity, Qt metadata and translations ON. The Qt 6 candidate is not yet built or installed-package qualified. Preserve #203's bounded CI policy.

Resolve a single selected Qt prefix for configure, translation tools, deployment, plugins and package inventory. Preserve explicit arm64 architecture, native TIFF/SuperLU handling, matched SuperLU headers/library ABI, dependency closure and Mach-O architecture checks. An arm64 app with Intel-only libraries is not a native package.

Keep the current release default until the candidate's deciding checks pass. After that, propose Qt 6 promotion explicitly rather than leaving the project permanently at an experimental selector. Windows Qt 6 packaging/input is the next platform milestone; do not pretend the existing customized Qt 5 WinTab path establishes Qt 6 pen support.

### S1–S2 — correctness and responsiveness

Complete the small fixes and MyPaint/browser topics above in behavior-sized commits. Preserve public source provenance. Keep unrelated dependency upgrades and product features out of each topic.

### S3 — coordinate-system migration

Preserve Groundzero's guarded framebuffer capture and paint-event handling while adding fractional device sizing/viewport changes. Insert any startup DPI policy before the existing Groundzero application construction; do not replace its automation-aware application class with upstream's main function.

Route Qt-version event differences through existing compatibility helpers. Preserve Qt 6 multimedia branches, camera guards and offline-GL lifetime handling. Qt 6 migration does not itself establish a different rendering backend.

### S4 — reconcile rendering and performance

Audit shared FX deltas, then isolate the vector-region work. Preserve Groundzero opacity/envelope behavior and group notifications. Remove shared mutable scratch state where required before parallel execution; verify deterministic output and nested concurrency. A visual match alone does not prove editable scene preservation.

## Validation and follow-up evidence

| Change family | Deciding gate |
| --- | --- |
| Plans, provenance and documentation | Relevant documentation/privacy checks; no application build. |
| Small portable correctness fix | A supported build and the focused existing behavior fixture; affected-platform checks for platform-only fixes. |
| Qt API / DPI / packaging | macOS arm64 Qt 6 build/package plus focused startup/input/render checks; a Qt 5 compile sentinel for retained compatibility. |
| Native dependencies | Architecture and dependency closure plus the affected operation; keep unrelated library upgrades separate. |
| Rendering / serialization | A small representative old-scene and changed-feature open/edit/save/reopen/render comparison, with existing diagnostic tolerances. |
| Release candidate | One installed native macOS Qt 6 package, supported Windows baseline, physical pen/display checks and the selected compatibility corpus. |

Run the deciding gate once per coherent batch. Broaden or repeat only after a failure, a relevant change or an unresolved concern. Broad MCP, neural, unrelated sanitizer and full artist suites remain scheduled/manual. Never weaken a comparator to clear an unrelated maintenance PR.

Existing compat_regression compares Groundzero edition with a candidate; the scheduled job compares edition with itself. It is not proof of parity with the pinned stock OpenToonz master. A claim of stock compatibility needs an actual stock-target comparison. Known macOS audio and bicolor findings remain tracked in [#206](https://github.com/OpenAnimationLibrary/groundzero/issues/206) and [#207](https://github.com/OpenAnimationLibrary/groundzero/issues/207).

## Stop condition and upstream route

This synchronization milestone is complete when every initial queue topic has a recorded outcome, the Qt 6/arm64 candidate meets its declared gates, retained native scene behavior is documented, and no unresolved blocker is hidden as a passing check. Deferred features need a reason and a separate next action, not another automatic matrix.

General fixes developed here may later be extracted onto current stock master through OpenAnimationLibrary/opentoonz-dev. Keep that staging separate from Groundzero integration; never submit an adapted Groundzero branch directly upstream.
