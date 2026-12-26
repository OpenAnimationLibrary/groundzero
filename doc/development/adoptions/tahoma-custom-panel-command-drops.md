# Adopt Tahoma2D structured command drops for custom panels

Source: [manongjohn's Tahoma2D #2225](https://github.com/tahoma2d/tahoma2d/pull/2225).
Topic base: `c8badf8fc0a79c3eaded3e07e0bfde4e71edea05`.
Topic head: `812e1fd44fea6d936a7f99ea10a9d16db50926c9`.
Merged source: `12bfbf89634150c9432856df3f524fc6d7bd003a`.
Groundzero base: `29c4bf607639e6516bea441fcbde518794b18fc6`.

## Behavior and local adaption

Accept `application/vnd.toonz.commandlist` in command fields and the panel
preview, selecting the first command as Tahoma2D does, with plain-text fallback.
Groundzero's existing text producers and panel reordering remain in place.
This fills a missing input-protocol path; it is not a claim that current native
text drags were broken or that external applications share a process/clipboard.

Decode at most 64 KiB and 256 entries, with at most 256 UTF-16 code units per
command ID. Check each encoded length against the available stream before
QString allocation. Malformed/truncated/oversized data falls back to text; a
field still validates the result against registered native command IDs.
No command is executed by accepting a drop.

The native custom-panel fixture now sends real text/list drag/drop events and
checks first-command selection, truncated/count/length failures, unchanged
bindings after refusal and text fallback. These cases are included in existing
CI qualification; they have not been run locally. Manual field/preview copying,
panel reordering and Qt 6 behavior remain unqualified.

## Bounded common-editor inventory

Source checkpoints: Tahoma2D `0ca33cb8af95d8b1648889d336e50e23dd9cfb2b`,
Ztoryc `eb8b93a2b556e88c8b2b776aadd97d46bb65c40f` and the Groundzero base above.
The complete custom-panel editor files are identical at the two fork checkpoints;
this is inherited Tahoma behavior, rather than a separate Ztoryc invention.

| Candidate | Groundzero finding | Disposition |
| --- | --- | --- |
| Custom panel text drags | Existing command tree and panel fields use text/plain successfully at source level. | Existing equivalent retained. |
| Custom panel structured command lists | Tahoma/Ztoryc decode the first list entry; Groundzero fields/preview only read text. | Missing input path adopted here with bounded parsing and text fallback. |
| Save and Render | Existing handler, action and Output Settings button already recorded in the next-phase plan. | Equivalent; no duplicate adoption. |
| Cleanup settings save, Tahoma `898b0efdabae01b489cd1ab96b65e3dd61b9eb65` | Groundzero already restores cleanup settings without replacing the palette object, but has a separate autosave policy. | Partial/different; defer any autosave change for explicit save/recovery review. |
| Workflow/Room Sets | Groundzero already adopted the Ztoryc `53cf5860c8aa64f53908b5fbea608f6be795fd21` layout baseline. | Later switch/focus/layout safeguards still need a bounded delta review. |
| Native storyboard metadata and timing | Plan 3 requires native Xsheet timing plus explicit identity/persistence mapping. | Separate adapter work; no model activation, sidecar or second timing store added here. |

This inventory is limited to these selected paths and prior recorded equivalents;
it is not a whole-fork or runtime parity audit. Continue with later room safeguards
or a missing command, retaining original source base/head and local boundaries.

## Evidence and compatibility

Static source/API review, changed-line clang-format 18 and whitespace/privacy
checks are the available evidence. Builds and product tests run in CI under
CLAUDE.md; none were run locally. No scene schema, native command ID, renderer,
startup workflow, external dependency or production service is changed.
Original source authorship and BSD notices are retained. AI assistance:
OpenAI Codex (GPT-6).
