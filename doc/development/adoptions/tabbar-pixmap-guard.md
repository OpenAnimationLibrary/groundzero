# Adopt OpenToonz #7277: tabbar pixmap guard

Source: [OpenToonz #7277](https://github.com/opentoonz/opentoonz/pull/7277), by Chantology.
Source base: `35f17defecab11bd9af69d24ea44eaf66b5a67f9`.
Source head: `00c430c7163d16d6404be11d028e8563b0409bcf`.
Groundzero base: `29c4bf607639e6516bea441fcbde518794b18fc6`.

Guard custom icon painting when a tab has no pixmap pair and populate icon
pairs before addTab can trigger a repaint. Use explicit QPixmap::isNull()
for Qt 5/6. A missing icon leaves native tab painting in place.

This does not establish the original reporter's exact crash trigger or change
tab reorder/removal semantics. Check affected Style Editor, FX and Cleanup tabs
with normal and missing resources; native compilation and UI behavior are
pending CI/application testing.

This topic changes no scene schema, renderer, workflow activation or external
dependency. Original source authorship and BSD notices are retained.

Validation: source/API integration review and static formatting/whitespace/privacy
checks. Builds and product tests run in CI under CLAUDE.md; none were run locally.
Runtime compatibility, hardware behavior and performance are separate claims.

For continuing sync, compare later source changes against the head above and
retain the Groundzero-specific adaption instead of copying whole files.
AI assistance: OpenAI Codex (GPT-6).
