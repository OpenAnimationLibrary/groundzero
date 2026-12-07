# Adopt OpenToonz #7276: folder rename consistency

Source: [OpenToonz #7276](https://github.com/opentoonz/opentoonz/pull/7276), by Chantology.
Source base: `35f17defecab11bd9af69d24ea44eaf66b5a67f9`.
Source head: `f9d4f40036ffa1efbb626595b60e54903277a40f`.
Groundzero base: `29c4bf607639e6516bea441fcbde518794b18fc6`.

Commit and close an active tree rename before New Folder resolves its parent.
After a successful disk rename, update cached descendant paths recursively
without rebuilding nodes or invalidating their model indexes. Failed renames
return before changing cached paths.

Groundzero's tree has intervening selection/command methods, so the helper is
placed beside them. A QPointer protects the editor across synchronous commit
notifications. Existing model dataChanged wiring refreshes the browser path.
Check New Folder twice, expanded descendants, cancellation and failed renames
in Save Scene As. Native compilation and these UI scenarios remain pending.

This topic changes no scene schema, renderer, workflow activation or external
dependency. Original source authorship and BSD notices are retained.

Validation: source/API integration review and static formatting/whitespace/privacy
checks. Builds and product tests run in CI under CLAUDE.md; none were run locally.
Runtime compatibility, hardware behavior and performance are separate claims.

For continuing sync, compare later source changes against the head above and
retain the Groundzero-specific adaption instead of copying whole files.
AI assistance: OpenAI Codex (GPT-6).
