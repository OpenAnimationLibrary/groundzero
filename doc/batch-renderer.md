# Optional local batch renderer

**The main renderer remains the standard `tcomposer.exe`** (`tcomposer` on
macOS/Linux). This option selects an alternate executable for local Tasks/batch
rendering only. It does not replace the bundled executable or change standard
Render, Fast Render, Preview, MCP rendering, or network farm workers.

In **Preferences > Preview/Render > Render > Batch Renderer**, browse to a full
executable path. An empty field uses the existing standard renderer. **Reset**
clears the override; **Test** requests renderer metadata, falling back to the
standard version probe for workers without metadata support. The probe reports
identity/startup information, not scene compatibility or a render-parity result.

Each submitted local task captures the selected renderer and its environment.
Changing the preference affects later submissions, including after Reset; it
does not redirect queued tasks. Cleanup tasks keep their existing executable.
A missing executable, failed start, crash, or nonzero custom-renderer exit aborts
the task with an error instead of silently using the standard renderer.

An alternate renderer uses its own runtime directory first in PATH. Inherited
Qt plugin/import and library-loader paths are removed to avoid mixing runtimes.
The current stuff directory and existing task arguments are passed to the
worker. Choose a renderer and runtime compatible with the scene's formats,
effects and plugins; stock OpenToonz may not implement Groundzero-specific
features or command-line options. The preference belongs to the local user and
is not saved into scenes or task lists. Scene/level formats are unchanged.

## Provenance and current limits

Adopted from [OT-Dev PR #257](https://github.com/OpenAnimationLibrary/opentoonz-dev/pull/257),
source head `f0b8df48a0ae6394159447543135aa556f3152b0`, by Rodney Baker
([RodneyBaker](https://github.com/RodneyBaker)). The UI and helper are retained;
launch handling is adapted to Groundzero's immutable task plans and cancellable
process runner instead of importing OT-Dev's older task runner.

Native build and UI/runtime validation are pending CI. Existing batch fixtures
have focused additions for selection captured at submission, unchanged cleanup
and default commands, Reset, strict custom-renderer failure, and a missing
executable. No new renderer binary or Qt6 worker is included.
