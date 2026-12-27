# Workflow workspaces

The **Workflow** menu switches **Room Sets** without restarting Groundzero. A room
set is a collection of rooms. The menu and Preferences share one setting (the
**Room Sets / Workflows** selector in Preferences). The menu offers:

- **2D Tradigital**: drawing, timing, FX and browsing.
- **Cutout Digital**: drawing, FX/rigging, cutout animation, timing and export
  preparation.
- **Stop-Motion**: capture, camera, audio/lip sync, lighting, motion path and
  browsing.
- **Characters**: cutout rooms with the Library, Poses and Drawing Substitution
  panels in a dedicated Character room.
- **Default Rooms** and **Studio Ghibli Edition**: the Default and Studio Ghibli
  room sets.

Both controls switch immediately, without a restart. An open Preferences selector
follows changes made in the menu. If a switch is unavailable or rejected, the
loaded set stays selected and no different startup choice is saved.

The active choice has a checkmark. The Workflow commands can be assigned
shortcuts or added to command bars. Stop-Motion requires a build with the Stop
Motion controls. Stop playback before switching; an active capture live view is
stopped before its panels are retired.

Each room's menu bar has the Workflow menu; it is added to a room whose saved
menu bar has none. The room loader and settings remember the profile and the room
arrangements.

Switching runs after the menu or panel that invoked it has returned. A switch does
not change the open scene, the current frame or column, the dirty state or the
undo history. Workspace selection does not assign a scene role, convert a scene,
restructure cells or change animation timing. Characters uses Groundzero's own
character tools; it does not import Ztoryc's separate character or
production-management systems.

## Timeline shortcuts

You can add and remove navigation tags before moving the pointer into an
Xsheet or Timeline. Next Tag and Previous Tag use the scene's current frame.
These commands do not open a panel or load another room.

To shift selected keyframes, move the pointer into the timeline that owns the
selection. If that timeline is closed or another timeline is active, the
shortcut leaves the clipboard and undo history alone.

## Launch related applications

**Workflow > Launch Ztoryc** and **Launch OT3D** open a separately configured
application. These entries are launch commands, not Room Sets; they do not have
an active-set checkmark and do not change Groundzero's rooms.

Set each executable path in **Preferences > Addons > Related Applications**.
Use an executable on Windows/Linux (including an executable AppImage on Linux),
or an application bundle/executable on macOS. Relative paths resolve against
Groundzero's application directory. Paths are saved in the Preferences.

A blank or invalid path leaves its command disabled. There is no installation
search, background polling, download or automatic fallback. Groundzero checks
only supplied paths when settings change, when Workflow opens, and at launch.
Removing or clearing a configured executable disables its entry at the next
check. The running Groundzero executable cannot be selected as its own target.

The other application starts independently with its own working directory and
without Groundzero's Qt-plugin/stuff-root environment overrides. No scene is
automatically saved, converted, transferred or opened. A failure to start is
reported; a successful start does not imply that the other build has completed
its own startup. Groundzero does not close the launched application on exit.

## Provenance

Adapted from Ztoryc's non-storyboard Workflow commands, switching safeguards and
shipped room templates at
[`53cf5860c8aa64f53908b5fbea608f6be795fd21`](https://github.com/matitanimata/ztoryc/tree/53cf5860c8aa64f53908b5fbea608f6be795fd21).
The original copyright and BSD-3-Clause notices are retained in
[`stuff/doc/Ztoryc-LICENSE.txt`](../stuff/doc/Ztoryc-LICENSE.txt).
Templates are adapted to Groundzero's registered panels. The duplicate capture
room is omitted from the 2D profile; export-preparation rooms use Scene Check
instead of Ztoryc's unsupported Output Settings panel.

The timeline safeguards adapt changes by Franco Bianco and Claude Opus 5.5
in the Open Animation Library fork of Ztoryc,
[`9d97abc0`](https://github.com/OpenAnimationLibrary/ztoryc/commit/9d97abc0efe9c5e66161d8695e8320425d2f42d5)
and [`0e1f8665`](https://github.com/OpenAnimationLibrary/ztoryc/commit/0e1f8665ac767b30e267152d6efd65afdc7762f4).
