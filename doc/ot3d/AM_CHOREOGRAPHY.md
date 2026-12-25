# Animation:Master choreography layout import

Use **File > Import > Import A:M Choreography…** and choose a text `.cho`.
The command is also available in Configure Shortcuts and the menu editor.
Existing customized menubars can add `MI_ImportAMChoreography` there.
Import from the top scene Xsheet, at the selected frame and column.

Each `MODELSHORTCUT` creates a new column with the instance name, XYZ
translation, Euler or quaternion rotation, and independent XYZ scale.
Columns are inserted before existing content and expose model frame 1 once;
extend the exposure to keep the model visible over additional scene frames.
Repeated references share one native A:M level and preview mesh. One Undo
removes the imported columns; Redo restores their names and transforms.
The command deliberately creates columns regardless of Auto Expose.

External `.mdl` references resolve relative to the choreography, or at their
original absolute location. A model beside the choreography is also tried
when an old absolute path no longer exists. Missing files open a Locate Model
dialog once per unique reference. Canceling that dialog leaves columns
unchanged. External sources stay linked; Collect Assets can gather them later.

Embedded `MODEL` objects are extracted as native `.mdl` resources under the
project's `+extras/AM-Choreography` folder, using a content hash for each file.
Identical sources are reused and changed extracted files are never overwritten.
The original `.cho` is unchanged. Extracted resources remain after Undo, like
other imported assets. Save the scene to retain the model links and columns.

## Scope

This is a **static layout import**, with the same geometry/material support
as loading the model directly. It imports each transform channel's first key
and reports when animation is present. It does not import cameras, lighting,
action clips, skeletal poses, constraints, parented model hierarchies, decals,
or choreography output settings. Unsupported root transforms are rejected
instead of guessing placement. The file must contain one choreography.
It does not yet handle `.prj`, binary files or UTF-16 source files.

Model-load errors report how many instances were imported; successfully loaded
instances remain in a single undo group. A failed shared source is attempted
once. The progress dialog permits cancellation between model instances.

## Dense models

All source control points, spline occurrences and explicit patches remain
native. Preview tessellation reduces subdivisions when the requested mesh
would exceed the 500,000-triangle per-model budget. It keeps every supported
patch, with a diagnostic describing the reduced preview quality. The same
choice applies during reload, control-point edits and animation evaluation.
Sources remain bounded at 64 MiB; the record budget is raised to 4,000,000
to accommodate dense models and their repeated group memberships.
A model exceeding the budget even at one subdivision reports an explicit
error. This does not promise unlimited memory or full Hash surface fidelity.

## Validation

`amchoreography_test` covers shared references, independent transforms,
embedded models, Euler/quaternion rotation, percentage scale, animated-channel
diagnostics, malformed inputs and a dense 80,000-CP / 40,000-spline /
10,000-patch model with every patch present in the preview.

The test executable also accepts an optional private choreography path:

```
amchoreography_test /path/to/Village_72m_Lite.cho
```

This parses the layout and builds native preview meshes once per referenced
model. The supplied village assembly passed with 49 instances, 19 unique
models, 714,728 CP occurrences, 357,364 splines and 89,341 patches. The
largest model was Courtyard Inn with 122,768 CP occurrences, 61,384 splines
and 15,346 patches. Its preview uses four subdivisions and 491,072 triangles.
User assets are not included in the repository.

The full `Village_72m.cho` also passed with 49 instances and 19 unique models,
containing 1,473,632 CP occurrences, 736,816 splines and 184,204 patches.
Its 43 MiB street model contains 565,464 CP occurrences, 282,732 splines
and 70,683 patches, plus 1,696,392 group memberships. It now fits the raised
record budget and generates a complete 141,366-triangle preview at one
subdivision.

This smoke test validates source parsing and mesh generation. Windows UI
placement, visual comparison with A:M, Undo/Redo, and scene save/reopen still
need application testing.
