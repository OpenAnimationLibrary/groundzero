# Contributing to GroundZero

GroundZero is developed by Open Animation Library on top of OpenToonz. Bug reports, fixes,
features, translations and documentation are welcome.

## Reporting a problem

Open an issue in [this repository](https://github.com/OpenAnimationLibrary/groundzero/issues).
Say which release or commit you use, your operating system, the steps that show the problem and
what you expected. A small scene that reproduces it helps. For a problem with the MCP server or
Live Automation, follow [Troubleshooting](tools/mcp/README.md#troubleshooting) and attach the
diagnostic bundle it describes.

A problem that also happens in stock OpenToonz can be reported to
[opentoonz/opentoonz](https://github.com/opentoonz/opentoonz/issues) as well.

## Pull requests

1. Branch from `edition`, the default and integration branch, and keep one topic per branch.
2. Build and test as described in the [build guides](doc/README.md#building-and-testing).
   Builds and tests also run in CI on every pull request; read a failed check's log before
   pushing a fix.
3. Format C++ with `clang-format` and `toonz/sources/.clang-format`
   (`toonz/sources/beautification.sh` formats the tree). After editing a LESS stylesheet,
   regenerate the `.qss` files ([stylesheet guide](doc/how_to_stylesheet.md)).
4. Open the pull request against `edition`. Say what changed and why, how you tested it, and
   what still needs testing in the application.
5. Keep the original authors, co-authors and licence notices of any code you adapt, and name
   its source in the description.

### What a change must keep

These rules come from the OpenToonz development policy and apply here too:

- **Existing use keeps working.** A change must not break how people already work. When two
  workflows want different behaviour, make the new one optional (a preference, a tool option
  or a user profile setting).
- **Existing scenes render the same.** A change to an existing effect or to rendering must not
  change the result of a scene saved before it. New behaviour that would change it goes in a
  new option or a new effect.
- **Files stay readable.** Data a change adds to scenes or levels must not stop older files from
  opening. Say in the guide whether stock OpenToonz can read what the change saves.
- **Licences are compatible.** Code, libraries, assets or algorithms that might conflict with
  the BSD licence of the source tree need review before they are merged.

### AI-assisted contributions

AI tools may help with any part of the work. The person who opens the pull request is
responsible for it: be able to explain the change and its design, test it, say what is untested,
and check that nothing it produced copies code under an incompatible licence. Say in the
description that AI assistance was used and, when you can, which model.

## Contributing upstream

A change that suits stock OpenToonz can also be proposed to
[opentoonz/opentoonz](https://github.com/opentoonz/opentoonz). Extract it onto current
OpenToonz `master` as one topic, without GroundZero branding, build infrastructure or unrelated
changes, and keep its contributor history. Submitting here does not submit anything upstream.

## Translations

Translation sources (`.ts`) are in `toonz/sources/translations`. Edit them with Qt Linguist and
open a pull request, or attach the updated files to an issue for a maintainer to merge. A full
build is not needed to contribute wording; share the `.ts` files, not compiled `.qm` files.
[Contributing and maintaining translations](toonz/sources/translations/README.md) describes both
workflows.

## Keep personal data out

Don't put e-mail addresses (other than no-reply ones), private links such as AI assistant session
links, tokens, local paths or hostnames in commits, pull requests, issues or files. The `No PII`
check fails pull requests that do; [CLAUDE.md](CLAUDE.md) has the details.
