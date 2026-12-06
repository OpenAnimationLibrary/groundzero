# Plan 4: compatible OT-Dev and OT3D ports

Status: an experimental integration plan. Groundzero is continually work in progress. Ports may land with incomplete functionality, known defects and untested paths; full validation is not an admission requirement. Record what is present, missing, broken or not yet tried, then continue improving it.

This is separate from [accepted OpenToonz-master synchronization](opentoonz-sync.md), [active upstream PR ports](active-opentoonz-prs.md), [Ztoryc workspaces](ztoryc-workflows.md) and [native storyboarding](native-storyboarding.md).

## Sources and ownership

| Repository / branch | Pinned revision |
| --- | --- |
| Groundzero edition | 24af19dac20d595c2b850b399b4854f6b34466d5 |
| [OT-Dev edition](https://github.com/OpenAnimationLibrary/opentoonz-dev/commit/959a941bd47530767aef186a9c91d7ac2833d05f) | 959a941bd47530767aef186a9c91d7ac2833d05f |
| [OT3D main](https://github.com/OpenAnimationLibrary/ot3d/commit/e0a91b25472d3edd66c87727dd65fe580244db31) | e0a91b25472d3edd66c87727dd65fe580244db31 |

OT-Dev's open proposal branches are a separate source from its edition branch. Their heads are pinned below. A merged badge also needs its target checked: a merge into an upstream staging branch is not a release-branch import.

Trace original source and semantic equivalents before adding code. A topic may travel Groundzero → OT-Dev staging → OpenToonz master → OT-Dev edition. Different commit IDs do not make it a new feature. Credit authors and source commits using the owner's authorized commit metadata; preserve applicable notices without blocking publication over attribution mechanics.

Keep Groundzero's Qt-major wrappers, native arm64 dependencies, source hardening, automation/lifecycle fixes and scene extensions. Port behavior rather than replacing shared files or copying another fork's build environment.

## OT-Dev stream: common 2D improvements first

Most of the following are unmerged proposals, not claims about OT-Dev edition. They are eligible experimental sources without waiting for their original PRs to merge.

| Candidate / pinned proposal | Groundzero source finding | Initial port scope |
| --- | --- | --- |
| [#284 Paint Brush shortcut guard](https://github.com/OpenAnimationLibrary/opentoonz-dev/pull/284), 20e1db404d1461ffcc8fa21bb68ee19605a43750 | Lines-mode guard absent. | Small correction for unavailable shortcuts, preserving stored settings, Pick/Pressure and other tools. |
| [#289 native macOS shortcut labels](https://github.com/OpenAnimationLibrary/opentoonz-dev/pull/289), 898093f7c45883d5b1a9e123f6a55e2f05a1324c | Examined display sites still use unspecified string format. | Display native labels; retain portable strings for saved shortcuts, comparisons and lookup. |
| [#271 precise Type placement / Stamp](https://github.com/OpenAnimationLibrary/opentoonz-dev/pull/271), c2c290701e06a4bd3ee85cb0310e1ade361af9ee | History and Unicode handling exist; placement/Stamp delta is absent. | Add placement/Stamp only. Keep existing text history and the source's same-drawing/undo-identity checks: Shift+Stamp must safely refuse replacement after unrelated edits or frame changes. Record any unported parts. |
| [#297 Viewer Scrub popover](https://github.com/OpenAnimationLibrary/opentoonz-dev/pull/297), 630be35f67aa568a720c101e71f19041cf2dd3ac | Groundzero retains legacy mouseScrub; popup is absent. | Adapt the popover and interaction settings through Qt 5/6 event and DPI helpers. Preserve the ordinary frame-scrub default. #298 is another extraction of this topic, not a second feature. |
| [#292 Preview for drawing](https://github.com/OpenAnimationLibrary/opentoonz-dev/pull/292), 32910501636f8a133b410f2da9b03deed4ff7aa4 | Current scheduler retains its 300 ms delay and lacks these options. | Add opt-in bypass/drawing scheduling in a separate batch. Regional Preview and continuous live drawing feedback are not implemented by this source revision. |
| [#295 macOS pen/fullscreen](https://github.com/OpenAnimationLibrary/opentoonz-dev/pull/295), 3dd9df48716fd9184820e8f213e6196bf72503cb | Proposed event/release/menu cleanup absent. | Adapt to Groundzero's Qt 6 event wrappers; log physical pen behavior as tried or untried rather than claiming the crash fixed from source inspection. |
| [#293 Repeat Command](https://github.com/OpenAnimationLibrary/opentoonz-dev/pull/293), a989218e63d3776dda417ac1f3d9535f6c13e65c | Generic repeat machinery absent; Cells Repeat is a different operation. | Later coordinated command/undo integration, without replacing Groundzero handlers wholesale. |

The first two correctness fixes and Type placement are useful small starting batches. Viewer Scrub and Preview can proceed independently; larger Repeat and constraint work should not hold them up.

Record existing equivalents rather than porting them again: rapid-undo hardening (#95), text history, Table Color, optimized GIF, GLB Model FX, vector alignment and several FX/parameter improvements already exist. Browser/viewer synchronization, negative Shrink and other stock-origin deltas belong to Plan 1. Timeline redo/Linux SVN are already in [Groundzero #212](https://github.com/OpenAnimationLibrary/groundzero/pull/212).

Optional custom splash/About work (#296) is lower priority and must retain Groundzero branding and startup behavior. Do not import #294's Qt 5/QtScript dependency workflow. #311's adaptive Radial Blur was merged only into an upstream staging branch; extract its actual missing algorithm/cache delta rather than reimporting the FX.

Constraints (#212), Modern Bones (#248) and optional Bullet (#249) represent different proposals, not interchangeable implementations. They may enter an experimental lane, but use explicit mappings for hierarchy, identities, cycles, locks, frame windows and baking. Do not promise full IK, collisions or bone interchange from a partial slice.

## OT3D stream: reconcile native contracts before shared-header imports

Groundzero already has GLB Model FX, 3D Plane/Transformer, Three-Point Light and OpenEXR/AOV foundations. OT3D has broader native model levels and editing. Compare exact missing behavior.

Two source-level conflicts need explicit local adaptations even in an incomplete port:

- **Stage-channel identities collide.** Groundzero's slots after shear are RotX, RotY, camera FocusZ and Aperture; OT3D uses RotationX, RotationY, model ScaleZ and CenterZ. Copying the enum would reinterpret camera channels. Preserve every Groundzero identifier, map equivalent rotations and append new model-only channels after existing ones. Check the associated arrays, curves, expressions, undo and persistence incrementally.
- **The 3D source protocol has diverged.** Groundzero's T3DRenderSource includes dryCompute3D/hasSurface3D forecasting. OT3D adds native-level, material, ink and smoothing adapters. Combine the internal contracts while preserving forecasting, cancellation, ownership and render-session behavior. Do not expand the generic external plugin ABI just to move an internal interface.

Sources: [Groundzero channels](https://github.com/OpenAnimationLibrary/groundzero/blob/24af19dac20d595c2b850b399b4854f6b34466d5/toonz/sources/include/toonz/tstageobject.h#L126), [OT3D channels](https://github.com/OpenAnimationLibrary/ot3d/blob/e0a91b25472d3edd66c87727dd65fe580244db31/toonz/sources/include/toonz/tstageobject.h#L122), [Groundzero 3D source](https://github.com/OpenAnimationLibrary/groundzero/blob/24af19dac20d595c2b850b399b4854f6b34466d5/toonz/sources/stdfx/t3dsource.h), [OT3D source protocol](https://github.com/OpenAnimationLibrary/ot3d/blob/e0a91b25472d3edd66c87727dd65fe580244db31/toonz/sources/include/toonz/t3drendersource.h).

| Batch | Source / scope | Groundzero treatment |
| --- | --- | --- |
| F3D-1 | Chained Three-Point Light, [OT3D #13](https://github.com/OpenAnimationLibrary/ot3d/pull/13), e5cc8d8d9ae12c1487fef5c1a14edea2c8b83cac | Small optional 3D starting topic: accumulate geometry/light rigs through the combined source interface and retain the saved GLB port key. |
| F3D-2 | Standalone otam library: model/patches, normals, material, action, bones, cage and ink helpers | Import portable C++17/PIC components first. This core does not require Qt, Python, GPU or the Hash SDK; native application integration is a separate step. |
| F3D-3 | Native A:M/GLB levels and CPU render adapters | Adapt level IDs, source retention, bounds, scene persistence, instance ownership and resource collection. Groundzero's GLB FX is not equivalent to native model levels. |
| F3D-4 | 3D Merge, Point Light, smoothing, material/environment/IBL, ink/toon/cage | Add missing graph topics individually against the shared geometry contract. Retain existing FX IDs/defaults and document unsupported input combinations. |
| F3D-5 | CP/bias editing, compact actions, native bones and selected Plastic hooks | Incremental model-specific tools, preserving ordinary vector/rig/Plastic behavior. The source's action/bone support is limited; it is not full A:M animation interchange. |
| F3D-6 | Optional 3D workspace, Hybrid Viewer and Live Render | Separate opt-in factory/profile. Do not replace every ordinary/Combo Viewer or prepend a 3D room to fresh Default layouts as the original OT3D integration did. |
| F3D-7 | EXR document/typed transport and later deep capabilities | Keep Groundzero's existing OpenEXR foundation, whose reviewed CMake file already matches OT3D. Document/transport helpers do not establish a deep decoder, editor or writer. |

Useful source contracts: [A:M levels/actions/bones](https://github.com/OpenAnimationLibrary/ot3d/blob/e0a91b25472d3edd66c87727dd65fe580244db31/doc/ot3d/AM_MODEL_LEVEL.md), [3D Merge](https://github.com/OpenAnimationLibrary/ot3d/blob/e0a91b25472d3edd66c87727dd65fe580244db31/doc/ot3d/3D_MERGE.md), [Live Render](https://github.com/OpenAnimationLibrary/ot3d/blob/e0a91b25472d3edd66c87727dd65fe580244db31/doc/ot3d/LIVE_RENDER.md), [EXR scope](https://github.com/OpenAnimationLibrary/ot3d/blob/e0a91b25472d3edd66c87727dd65fe580244db31/doc/ot3d/EXR_DOCUMENT_AND_DEEP.md).

OT3D's application build still requires Qt 5, integration targets use Qt5 names, and its Hybrid Viewer contains legacy immediate-mode GL. Those are adaptation notes, not a claim that the code cannot enter Groundzero. Use Groundzero's Qt 6/native arm64 build abstractions and rebuild components from source; do not copy Windows binaries or replace the current dependency setup.

## Incremental landing and ongoing evidence

A port can enter as partial code, an optional build component or an experimental capability with clearly recorded gaps. Build/operation checks are useful evidence when available, not a demand to prove the entire feature or application fully working before landing. Keep unaffected 2D startup and native document behavior intact where possible; isolate unfinished activation rather than silently taking over the ordinary workflow.

For each landed slice record source repository/PR/head, origin and duplicate checks, local adaptations, enabled/disabled behavior, known failures, work not tried and next follow-up. Preserve external model/material/texture/action originals; scene-local edits and working copies remain scene-owned. Describe missing resource collection, unsupported rigs or lossy exchange plainly.

Use existing parser, native UI, render and undo fixtures where they help; avoid another test framework or a full matrix per port. Qt 6/Apple silicon execution evidence accumulates during development. Broad qualification remains a separate integration/release activity, not permission to begin.

The first deliverables are the small OT-Dev correctness/placement slices and a narrow Three-Point Light or portable A:M core slice. Optional model UI, live rendering and production work can continue afterward without blocking common 2D improvements.
