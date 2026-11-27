# Schema compatibility

This is what this build reads, what it refuses and how a refusal looks. The rule is the same
everywhere: a file or record whose version this build does not read is refused with a stable
code, a reason and the versions found and supported, before anything is changed. It is never
read as an older format, and an error never asks you to edit the file.

A build always writes the current version: a scene it saves carries scene version 71.1 and
a project carries project version 70.1. Older files are read by the same loaders the editor
uses.

## What is refused

| Content | This build reads | Refused | Error |
| --- | --- | --- | --- |
| Scene file | scene versions up to 71.1 (older stamps, and the older root tag, are read) | a version newer than 71.1, or a stamp that is not a version | `invalid_scene`, `details.cause` `newer_version` or `unknown_version`, with `scene_version` and `supported_version` |
| Project file | project versions up to 70.1 | a version newer than 70.1 | `invalid_project`, `details.cause` `newer_version`, with `project_version` and `supported_version` |
| Package manifest | manifest version 1 | any other version, or a version that is not a number | `invalid_package`, `details.reason` `manifest_version`, with `manifest_version` and `supported_version` |
| Workspace journal | the journal format this build writes | a format version that is not an integer of 1 or more, or one newer than this build reads | `journal_unavailable`, `details.reason` `unknown_format` or `newer_format`; every write is refused and reads still answer |
| Vector level (PLI) | versions 5.5 to 150.1 | an older or a newer version | the level fails to load and its row (`level_load_failed`) names the version |
| Intake snapshot manifest | manifest version 1 | any other version | `unsupported_format`, `details.reason` `manifest_version` |
| Recovery copy (`recovery.list`) | a recovery manifest of version 1 | any other version | the copy is listed as unreadable with the reason `manifest_version` |
| Release record (`mcp/release.json`) | schema 1, exactly the fields it names | a damaged record, another schema, or other fields | `INCOMPATIBLE_WORKER`, naming the file |
| Application, adapter and worker | the same version, build digest and native protocol | any difference | `INCOMPATIBLE_WORKER`, naming both builds and both paths |
| Live editor and connector | the same live protocol (`groundzero-live-v2`) and build digest | a difference in either | `LIVE_INCOMPATIBLE`, `details.cause` `protocol_mismatch` or `build_mismatch` |

A source checkout has no `release.json`; there the adapter checks the native protocol only.

## Older scenes

Opening an older scene read-only does what the editor and the batch renderer do: a PNG level
whose Premultiply option is on in a scene older than 71.1 has it turned off, because PNG
files are premultiplied on loading since 71.1. `scene.open_read_only` lists those levels in
`source.legacy_png_premultiply_reset`, so that an old scene renders as it does in the editor.

The repository holds no scene saved by an older release, so the compatibility check uses
scenes rewritten, by text, into the forms older releases saved (older stamps, the `tab` root
tag, the older port names of combination effects, PNG levels with Premultiply on), together
with the twins they are compared with: seven scenes in all. They show that the forms the
loaders still accept open, render and save as the scene they were rewritten from; they are not
scenes an older release saved. `ci-scripts/mcp_corpus_old_build.py` writes them, and their
manifest records where each comes from.

## When you hit a refusal

- A newer scene, project, package or journal: open it with the release that wrote it, or save
  a copy there in a format this build reads. Do not edit the version by hand.
- A PLI level outside 5.5 to 150.1: this build cannot read it; its row names the version it
  found. A level older than 5.5 would otherwise load as an empty level without an error.
- `INCOMPATIBLE_WORKER` or `LIVE_INCOMPATIBLE`: install one release and start everything from
  it ([Install](install.md)).

Refusal codes are fixed ASCII; the messages and the translated editor text may change
between releases, so key your scripts on the code and the `details` fields.
