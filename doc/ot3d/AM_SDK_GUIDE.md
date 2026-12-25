# OT3D and Animation:Master development guide

**For artists, plugin authors and AI assistants** · Reviewed 24 December 2026 against [OT3D c713135](https://github.com/OpenAnimationLibrary/ot3d/tree/c71313557144f6e7d263018e4b95ab4d84faf1e8). This is a living reference. Feature availability depends on the build. The examples below are test recipes unless explicitly identified as recorded results.

## Start a new session

Give the assistant the GitHub link to this file, or attach the Markdown if it cannot browse. Include the target application build, a small shareable input and the expected visible result. A fresh session has no access to another person's local files or prior conversations.

> Read this guide and follow its links for the task at hand. My goal is ___ in A:M version ___ and/or OT3D build ___. My example is ___ and success looks like ___. Check the actual source revision and find the nearest working example. Identify which application owns the change, what must survive save/reopen, and how to reproduce the result. Verify SDK signatures in the target headers. Distinguish documented behavior, source findings, proposals and tests you actually ran. Report missing access or evidence and give the smallest remaining host test. Preserve original assets.

**Jump to** [Choosing a route](#choose-a-route) · [SDK resources](#sdk-resource-map) · [Plugin development](#build-an-am-command-plugin) · [SDK recipes](#sdk-recipes) · [OT3D workflows](#use-am-assets-in-ot3d) · [Source and tests](#extend-ot3d) · [Troubleshooting](#diagnose-a-failure) · [Maintenance](#keep-this-guide-current)

## Choose a route

| Desired result | Start here | Why |
| --- | --- | --- |
| Inspect the active selection, edit spline bias, build bones or assign groups in A:M | A:M command plugin, usually a Windows HXT for the examples here | The host supplies live object context and evaluation |
| Generate a reusable asset offline | A small A:M-saved text example and a generator or converter | Requires no host at generation time. Validate in A:M before claiming compatibility |
| See A:M content in the Xsheet, edit poses or render through FX | OT3D native level, importer or FX | Scene state, undo, playback and rendering belong in OT3D |
| Transfer evaluated results that a file reader cannot reconstruct | A:M exporter plus a narrowly defined reader | Bake only the required channels or samples. Document what becomes non-editable |
| Export a choreography to an external renderer | ChorPOV example below | Separates scene extraction, translation, file writing and renderer launch |
| Exchange a tessellated model | [GLB workflow](../glb_model_fx.md) | Useful for mesh exchange. Preserve the original spline model for CP editing |

A:M means Hash Animation:Master. CP means control point. An **occurrence** is a point's place on a particular spline. Several occurrences can share a position yet have different tangents. A **level** in OT3D owns shared source geometry. A **column** places an instance over time. An **Action** carries animation whose interpretation depends on the receiving code.

For example, to round selected corners permanently in A:M, use a bias command. To adjust the same silhouette only in an OT3D shot, edit a level in that scene. To animate it independently in two columns, use per-column Actions. Decide this before designing a file format or UI.

## SDK resource map

The [online SDK reference](https://openanimationlibrary.github.io/amsdk/) preserves **v12** Doxygen material. Use it for concepts and search terms. For the **19.5 x64** command plugin workflow, use the matching extracted headers, libraries, project settings and host. Never infer current compiler requirements from the historical introduction.

| Resource | What to retrieve |
| --- | --- |
| [SDK repository](https://github.com/OpenAnimationLibrary/amsdk) and [branches](https://github.com/OpenAnimationLibrary/amsdk/branches) | Check which branch actually contains the project. The default docs branch and example branches can differ |
| [Class index A](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/docs/annotated__00.md), [class index B](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/docs/annotated__01.md), [file index](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/docs/files.md) | Follow split pages through all parts. Search inherited members as well as the named class |
| [19.5 development guide](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/docs/plugin-development.md) · [automation runbook](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/docs/plugin-automation.md) | Project contract, configuration, workflow dispatch, artifact checks |
| [Diagnostic project](https://github.com/OpenAnimationLibrary/amsdk/tree/326aa76058c7f1e37317a9d7e98bff53a8317111/tools/am-cloud/plugins/AMBuildSmoke) · [builder](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/tools/am-cloud/build.py) · [workflow](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/.github/workflows/am-plugin-windows.yml) | Minimal command, resource loading, build and audit implementation |
| [SDK lock](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/tools/am-cloud/sdk.lock.json) · [toolchain lock](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/tools/am-cloud/toolchain.lock.json) | Check provenance and exact inputs before diagnosing compiler or linker failures |
| [Host procedure](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/tools/am-cloud/HOST-TEST.md) · [validation history](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/docs/plugin-build-validation.md) | Installation, rollback and evidence. The recorded v2 success covers Group in A:M 19.5g |
| [ChorPOV source](https://github.com/OpenAnimationLibrary/amsdk/tree/82914b2ce1319bb6648277d9507a3fed409a2ea3/tools/am-cloud/plugins/ChorPOV) · [usage](https://github.com/OpenAnimationLibrary/amsdk/blob/82914b2ce1319bb6648277d9507a3fed409a2ea3/tools/am-cloud/plugins/ChorPOV/README.md) · [workflow](https://github.com/OpenAnimationLibrary/amsdk/blob/82914b2ce1319bb6648277d9507a3fed409a2ea3/.github/workflows/chorpov.yml) | Real choreography command, dialogs, output files and frame selection. This example has its own build script |
| [Hash](https://www.hash.com/animation-master-features) · [community forums](https://forums.hash.com/) | Host terminology, example projects and user reports. Record version and reproduction steps when citing a report |

The builder links pin revision 326aa76 from `build/am-plugins-sdk195`. ChorPOV links pin 82914b2 from `build/chorpov-01`. Compare newer branches before copying a fix. Check permissions and notices before distributing SDK components, third-party models or binaries. A repository link conveys no redistribution rights.

## Build an A:M command plugin

### 1. Prove the menu context

Use the diagnostic project unchanged first. Right-click a real target in A:M and inspect **Plugins → Wizards** for the context label. Record which object was supplied. A click in empty space can produce a different menu. The diagnostic registers these contexts separately.

| Target | Registration | First read-only check |
| --- | --- | --- |
| Model or named group | `HOT_MODEL`, `HOT_GROUP` | Report the model or group name and selection count |
| CP or its instance | `HOT_CP`, `HOT_CPINSTANCE` | Identify the occurrence, attachment head and coordinate space |
| Action | `HOT_ACTION` | Identify the target rig and time range |
| Choreography | `HOT_CHOR` | Report current time, project FPS and instance count |

If the command needs information unavailable in the chosen context, change registration or obtain it through a verified SDK relationship. Never guess the runtime type from the active window.

### 2. Make a separate project

On a branch containing the reviewed builder, create `tools/am-cloud/plugins/<Name>/`. Adapt the diagnostic's project, C++ source, resource file and precompiled-header inputs. Assign a fresh stable project GUID. Update resource IDs, project references, filenames, dialog text and logs. Keep the diagnostic intact. Exclude generated output and private settings.

For this builder retain x64, dynamic MFC, MultiByte and C++20. Set TargetExt after Microsoft.Cpp.props and link to `$(TargetPath)`. Use the locked SDK archive under `tools/am-cloud/vendor/sdk195.zip`. Keep historical top-level Include and Lib trees out of this build.

| Configuration | Runtime and libraries | Expected file |
| --- | --- | --- |
| Release | /MD and matching _64 libraries | `<Name>_64.hxt` |
| Debug | /MDd and matching _64d libraries | `<Name>_64d.hxtd` |

### 3. Keep the host interface small

Read [ChorPOV.cpp](https://github.com/OpenAnimationLibrary/amsdk/blob/82914b2ce1319bb6648277d9507a3fed409a2ea3/tools/am-cloud/plugins/ChorPOV/ChorPOV.cpp) beside the SDK declarations. Preserve the exact exported names, calling conventions, parameter types and return semantics for the plugin type.

1. **HxtLoadCommandEntry** maps each supported index to its object type. End enumeration for unknown indices. ChorPOV registers two entries for HOT_CHOR.
2. **HxtOnAddCommandMenu** supplies the label, category and disabled state. Keep menu construction free of edits and expensive traversal. ChorPOV chooses MC_WIZARD or MC_EXPORT and checks busy/network rendering state.
3. **HxtOnCommand** rechecks index, object and state. Establish MFC module state before using resources where required. Validate project and time, show an owned dialog, run the operation and handle exceptions inside the plugin boundary.

Treat host pointers as borrowed unless the header documents ownership. Copy values into plain records for calculations and tests. Avoid carrying host pointers across callbacks or worker threads. Revalidate the target after a modal dialog. For destructive commands, validate all changes first, verify the host's undo mechanism, and use a duplicate asset if atomic rollback is unavailable.

### 4. Build, inspect and test separately

From the SDK repository root on the builder revision, run the helper tests. For an authorized manual build, supply a reachable branch and the actual project path to the workflow. Check that the workflow is available for dispatch in the target repository first.

```powershell
python -m unittest discover -s tools/am-cloud/tests -v
$Repo = "OpenAnimationLibrary/amsdk"
$Branch = "REPLACE-WITH-BRANCH"
$Project = "tools/am-cloud/plugins/AMBuildSmoke/AMBuildSmoke.vcxproj"
gh workflow run am-plugin-windows.yml --repo $Repo --ref $Branch -f configuration=Both -f "project=$Project"
```

Replace the diagnostic path when building a new plugin. ChorPOV uses its own workflow and build.cmd. Do not assume every project accepts the same inputs.

- **Compiled and audited** — record the checked-out commit, configuration and run URL. Inspect `dumpbin /exports` for the three entry points and `dumpbin /dependents` for unexpected runtime dependencies.
- **Package verified** — extract to a clean folder. Compare the exact binary's SHA-256 with its receipt using `Get-FileHash`. Check the archive for unintended SDK files or old builds.
- **Host tested** — close A:M, back up the prior plugin outside HXT, install one matching Release plugin in HXT, restart and invoke the documented context. Test Cancel, one valid selection, an invalid target, repeated invocation and save/reopen on a copy. Record host version and binary hash. To roll back, close A:M, remove the candidate and restore the backup.

A Windows CI job can prove compilation without ever opening A:M. Keep these three results separate in release notes.

## SDK recipes

These are implementation patterns. The linked class pages describe historical names. For each method, check the 19.5 declaration, return type, units, ownership and an example call before writing code. Search the extracted SDK and the plugin sources together. If the headers are unavailable, label any proposed calls as pseudocode.

### Inspect a spline before modifying it

Start with [HModel](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/docs/classHModel.md), [HSpline](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/docs/classHSpline.md), [HCP](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/docs/classHCP__00.md), [HGroup](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/docs/classHGroup.md) and [HPatch](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/docs/classHPatch.md). In the HCP reference, look up GetSpline, GetNext, GetPrev, GetHead and GetNextAttached. Distinguish walking along a curve from walking the attachments at a junction.

1. Make a tiny example with two crossing splines joined at one point, plus a closed loop. Capture a reference image and save the model.
2. Enumerate each spline with a visited set and a traversal bound. Stop on a null endpoint or return to the start. Report unexpected cycles. Record occurrence identity separately from the shared position.
3. Compare GetPosition, GetModelPosition, GetWorldPosition and GetScreenPosition. Use one declared space for each calculation. Translate the model instance and check which values change.
4. For a **Setbiaser-style** command, read GetInGamma, GetInAlpha, GetInMagnitude and their outgoing equivalents. Display current values or a mixed-selection indicator. Modify only the chosen side and component through verified setters. Preserve the other spline's handles.
5. Cancel once, apply once, undo and redo where supported, then save and reopen. Compare position, tangent direction and magnitude independently. A change visible only after reopening suggests a refresh problem. Inspect host notifications before rewriting geometry.

A point at the origin can be intentional. If a generated asset collapses there, inspect unresolved IDs, attachment chains and omitted tangent defaults before moving or deleting any CP. Include a hook and a five-point patch in a second fixture. A polygon count alone cannot prove correct spline topology.

### Peaked and Smooth control points

Choose interpolation for each control point (CP) **on its spline**. A Peaked CP lets the incoming and outgoing segments meet at a corner. A Smooth CP carries the tangent direction through the point. Two splines sharing a position can need different settings. For example, keep a window arch smooth along its curve and peak the corners of its cross section.

In an A:M plugin, inspect `HCP::IsPeaked()` and `IsSmooth()` before changing bias. Use `SetPeaked()` or `SetSmooth()` on the intended occurrence. The [SDK SVG importer](https://github.com/OpenAnimationLibrary/amsdk/blob/ee3dd9fb82bf80de8cdd75e00273e2eeab925e33/Plugin/HXT/SVG/Import.cpp) demonstrates both setters. Recheck the state and bias after saving and reopening.

**A:M 19.5 text models.** Comparing `spline_ring_peaked.mdl` and `spline_ring_smoothed.mdl` with identical coordinates and IDs gives these first-field values inside `<SPLINE>`.

| CP record in the four-point loop | Peaked | Smooth |
| --- | ---: | ---: |
| First three points | 262144 | 262145 |
| Final point, closes the loop | 262148 | 262149 |

For this record layout, bit 0 (`0x01`) selects Smooth when set. Bit 2 (`0x04`) marks loop closure independently. Preserve every other bit when editing an existing record.

```cpp
// flags is the unsigned first field of the CP record.
flags = smooth ? (flags | 0x01u) : (flags & ~0x01u);
```

These decimal values describe the sample files. Other flags can be present. Verify unfamiliar formats with a paired save before applying the mask. Leave IDs, attachments, coordinates, bias fields and patch references intact.

**Briar House example.** Smooth four-point wall outlines bowed past the corner posts even though the CPs were correctly positioned. For a wall that should be rectangular, peak all four corners, including the closing CP. Keep the loop continuous. Apply the same rule to shutter edges and chimney sections. Keep Smooth along the roof sweep, dormer curves and arches. Inspect both the silhouette and the roof-to-gable joint in shaded view.

**Calibration test.** Draw three identical square loops side by side with default bias. Peak all four corners on the left, smooth only the top two in the middle and smooth all four on the right. Compare the corners in A:M wireframe, save, reopen and check the flags. Then compare the same loops in OT3D to test whether the importer and viewer reproduce the distinction.

### Build a bone or group tool

For a **MakeaBone-style** command, inspect [HBone](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/docs/classHBone.md) and [HAction](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/docs/classHAction.md). Start with a parent and a child in a saved model. Record rest pivot, endpoint, parent space, roll and ownership. Define whether XYZ means an endpoint, a delta or Euler angles. Reject a zero-length direction. Test an off-axis parent and a 90-degree rotation before adding multi-bone creation.

For a **patch painter**, select one patch and one named group. Compare membership before and after a single color change. Check overlap with another group, duplicate names, ordering and the project tree after reopening. Keep topology, membership and color changes as separate operations. For OT3D interoperability, compare the imported palette and rendered patch with the A:M reference. These recipes describe design targets, not bundled commands.

### Export evaluated choreography

Read [HChor](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/docs/classHChor.md) and [HObject](https://github.com/OpenAnimationLibrary/amsdk/blob/326aa76058c7f1e37317a9d7e98bff53a8317111/docs/classHObject.md) alongside ChorPOV. Distinguish reusable source objects from placed instances. Use GetHProject and GetFPS to check project timing, then inspect GetTime and GetTotalTime on the choreography. Preserve the precise playhead for a single frame. For a sequence, define inclusive endpoints, step, duplicates and cancellation. Restore any host state changed during sampling, including on error.

**Try the example** with ChorPOV 0.5.1 for A:M 19.5 x64. Right-click a Choreography and choose **Export → POV-Ray Scene** to inspect the exported scene without installing a renderer. For **Wizards → Render with POV-Ray**, select the installed Windows pvengine64.exe. The renderer path persists for that Windows account. Use an asymmetric object with a colored mark on its left, one light and a known camera. Compare an unlit frame first, then add diffuse shading, shine, transparency and gradients one at a time. Inspect the material report before tuning lights.

For a new exporter, keep sampling, conversion and process launch separate. Store instance ID, source ID, time, transform, geometry and material assignments in plain records. Test two instances of one model. Write a manifest of omissions. Avoid silently baking a constraint twice by applying both evaluated transforms and original controls.

## Use A:M assets in OT3D

Check the [release](https://github.com/OpenAnimationLibrary/ot3d/releases) or development artifact against the required commit. Use a copy of the scene. Keep linked models, textures and materials together. Record FPS before importing.

### Load a model and edit its silhouette

1. Use **File → Load Level** for a text `.mdl`, or drop it in the Xsheet. With Auto Expose off, use Scene Cast → Expose. Extend model exposure 1 across the shot.
2. Expose it again in another column. Use the Animate Tool to change placement, Rx, Ry, Rz, scale or pivot on just one column. The [native model guide](AM_MODEL_LEVEL.md) explains the experimental centimeter calibration, Y up and positive Z toward the camera. Check scale with a measured reference object.
3. Select an exposed cell in the top Xsheet, turn Preview off and choose **Control Point Editor**. Shift-click or box-select, then drag. Orbit to change the editing plane. For one selected point, use the incoming or outgoing handle. Alt-click cycles attached spline occurrences.
4. Verify that both instances share base geometry and retain independent placement. Save and reopen the scene. Edits live in the scene. A changed external source can suspend them. Restore the original bytes to recover the matching revision. Use **Save Repaired Copy** when offered for mixed compact and custom tangent records.

### Animate a point or a bone

**Muscle Action test.** Right-click an exposed cell and choose **Action → Create Action** or **Load Action**. The clicked frame establishes time zero. Set a neutral position key and move a CP one second later. At 24 fps, starting on frame 1 puts that key on frame 25. Check halfway interpolation at frame 13 and the hold after frame 25. Save the scene for the working copy and **Save Action** for a reusable external file. Load it into the second column and change its start.

Standalone [Action handling](../../toonz/sources/am/amaction.cpp) accepts a compact text muscle-position subset. Tracks represent model-space offsets relative to the edited base. IDs and spline references must match. Preserve fractional timing at 135,000 ticks per second. Do not infer general bone, bias or stride support from the .act extension.

**Bone test.** With Preview off on a rigged model, choose **Animate Tool → A:M Bones**. Set a rest key, move forward and rotate one bone. Check the pivot, child motion and unaffected CPs. Save and reopen. The documented rigid path uses NONSKINNEDCPS. Weighted deformation, IK and A:M relationships require independent verification. Scene bone keys, standalone muscle Actions and project-imported bone tracks take different paths.

### Import a layout or project

| Input | Procedure and expected result | Boundary test |
| --- | --- | --- |
| Text `.cho` | **File → Import → Import A:M Choreography** in the top Xsheet. Each MODELSHORTCUT creates a column with initial transforms. Extend the single exposure. Repeated models share a level | Place one model twice. Check independent placement, missing-file relocation, cancel and undo. Embedded models go under +extras/AM-Choreography. Undo can leave extracted files |
| Embedded `.prj` | Stop playback, return to the top scene Xsheet and use the A:M Project import command. The importer reads embedded models and Actions and tries to bind supported bone tracks at the scene rate and insertion row | Use one embedded rig with a distinctive pose on each of 12 frames. Scrub all 12, compare against A:M and check warnings. Repeat with a mismatched DefaultModel. External-only references cannot supply embedded models |

[Choreography import](AM_CHOREOGRAPHY.md) is a static layout operation. Check cameras, lights, hierarchy and animation separately. The [project parser](../../toonz/sources/am/amproject.cpp) uses an Action window hint then DefaultModel for binding. An extracted Action can exist even when binding failed. [ImportAMProject](../../toonz/sources/toonz/iocommand.cpp) creates generated paths under +extras/AM-Projects. Preserve the rule against resolving project-supplied paths.

### Light and render a diagnostic shot

Choose one named group with an [A:M Material node](AM_MATERIAL_NODE.md). Start with a [Point Light](../point_light_fx.md) and vary shine. Connect the model chain to Source on [Environment Reflections](../environment_reflections_fx.md). Feed Color Card into Environment for a uniform test, then Checkerboard to reveal curvature and seams. Compare with a 2:1 panorama. Inspect [image-based lighting](../image_based_lighting_fx.md) separately from reflection. Compare the same frame in the Viewer, [Live Render](LIVE_RENDER.md) and final output. Record the first stage where the appearance diverges.

## Extend OT3D

Start with [compatibility](COMPATIBILITY.md), [roadmap](ROADMAP.md), [Windows build](../how_to_build_win.md) and [upstream policy](UPSTREAM.md). OT3D's [otam library](../../toonz/sources/am/CMakeLists.txt) builds separately from A:M. Keep file parsing independent of the plugin runtime.

| Change | Read first under [toonz/sources/am](../../toonz/sources/am) |
| --- | --- |
| Splines, patch generation, normals, selection | ammodel.cpp, amnormals.cpp, amselection.h |
| Framing and orientation | amframing.cpp, amorientation.cpp |
| Actions, rigging and deformation | amaction.cpp, ambones.cpp, amcage.cpp |
| Scene or project ingestion | amchoreography.cpp, amproject.cpp, then the menu handler in toonz/sources/toonz/iocommand.cpp |
| Surface response and lines | ammaterial.cpp, amink.cpp, then [environmentfx.h](../../toonz/sources/stdfx/environmentfx.h) for environment sampling |

From the OT3D root, use a C++17 compiler and CMake for the standalone tests.

```sh
cmake -S toonz/sources/am -B build/otam -DBUILD_AM_TESTS=ON
cmake --build build/otam --config Release
ctest --test-dir build/otam -C Release --output-on-failure
```

Check that tests were discovered. Use CTest's `-R "amproject|amaction"` for a focused rerun. Full level, FX and camera integration tests need the application build and corresponding test options. Standalone success leaves Viewer interaction and persistence unverified.

**Method for adding one feature.** Save two tiny A:M files differing in exactly one property. Diff them and confirm the meaning through an SDK readback or host inspection. Add a failing parser test and a malformed counterpart. Bound record counts, validate references and preserve unknown data where round-tripping is promised. Implement parsing before UI, then test cancel, undo, redo, save/reopen and rendering. Keep old scenes and 2D-only behavior in the regression set.

## Diagnose a failure

| Symptom | First discriminating check |
| --- | --- |
| Plugin absent | Try the known diagnostic on the same object. Check HXT directory, architecture, exports and runtime dependencies |
| Command visible but inert | Log the index, context, object presence and busy state. Check resource IDs and dialog ownership |
| Model disappears after frame one | Extend exposure 1 before changing animation data |
| Pose missing | Identify the import path, inspect warnings and verify model identity, rest pose, start row and FPS |
| Model mirrored or tiny | Compare a labeled asymmetric reference with measured axes and pivot before compensating with camera distance |
| One edit changes two objects | Check whether both columns share a level. Use independent source levels for distinct base shapes |
| Material differs | Compare group membership, normals, unlit output, direct light and environment in that order |

## Keep this guide current

Update the relevant section when behavior changes. Append a short evidence record below or link a focused feature document. Prefer permanent source links for historical results and relative links for current OT3D instructions. For outside readers, share a GitHub permalink to the tested revision or a branch link for the latest edits.

```text
Date / contributor / feature:
Repository, commit, PR or workflow run:
Host version, platform, build configuration, artifact hash:
Input fixture and permission to share:
Steps, expected result and observed result:
Evidence: source reviewed / compiled / package checked / host tested
Unsupported cases, regressions and next check:
Supersedes or relates to:
```

**2026-12-24 · Initial guide.** Source and documentation review, with AI assistance. The historical Group diagnostic result is linked above. No new A:M or OT3D runtime validation was performed for this entry.
