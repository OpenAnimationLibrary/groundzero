# Adopt OpenToonz #7318: mypaint selection responsiveness

Source: [OpenToonz #7318](https://github.com/opentoonz/opentoonz/pull/7318), by konero.
Source base: `42b62429cdbd7fffff98df34fda1252df471eff2`.
Source head: `9000a3981c2aef37ae959e898f3cfb36579269f2`.
Groundzero base: `29c4bf607639e6516bea441fcbde518794b18fc6`.

Create parameter pages lazily when Settings is visible, cache them by style
type and parameter count, and reject signals from inactive pages. Avoid the
intermediate null palette during updateXshLevel. Keep Save As/Revert,
TrailStyles controls and Groundzero's empty-raster-cell palette selection.

Local adaption uses scoped rollback for palette/style refresh flags and drops
parameter writes during refresh/hide/show signals, including switches between
styles with the same schema. Pages remain owned by the Settings widget.
The previous level palette is retained through updateXshLevel(): setLevel()
can release its last owning level before tool listeners read the palette handle.
This fixes the Linux native application's raster-paste/New Scene SIGSEGV
reported by PR #227's initial CI run; the existing integration check covers
that transition. The fix still requires a new CI run.
No Groundzero speedup is claimed. Native compilation, repeated brush/style
changes, parameter retention, Save As/Revert and late focus-out signals remain
for CI/application testing.

This topic changes no scene schema, renderer, workflow activation or external
dependency. Original source authorship and BSD notices are retained.

Validation: source/API integration review and static formatting/whitespace/privacy
checks. Builds and product tests run in CI under CLAUDE.md; none were run locally.
Runtime compatibility, hardware behavior and performance are separate claims.

For continuing sync, compare later source changes against the head above and
retain the Groundzero-specific adaption instead of copying whole files.
AI assistance: OpenAI Codex (GPT-6).
