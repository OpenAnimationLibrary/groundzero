# Releases

One GitHub Actions workflow makes GroundZero downloads: **Release**
(`.github/workflows/release.yml`). It is started by hand (Actions > Release > Run workflow)
with a release tag, `v` followed by the version, for example `v0.1.0`. Nothing publishes a
release by itself: there is no daily or nightly prerelease.

The workflow builds the application without any test target, on macOS for Apple silicon
(arm64) and on Windows for x64, and packages each with `ci-scripts/mcp_release_package.py` into

- `GroundZero-<version>-macOS-arm64.dmg`, a compressed read-only disk image that holds
  `GroundZero.app` and a link to `/Applications` to drag it onto, and
- `GroundZero-<version>-Windows-x64.zip`,

each with a `.sha256` file beside it (`ci-scripts/mcp_release_archive.py` names, makes and
installs both). It then runs `ci-scripts/mcp_install_cases.py` and
`ci-scripts/mcp_installed_faults.py` on each archive, which install it the way a person does
(the disk image attached read-only, the application copied out with `ditto`, the image
detached; the zip unpacked), uploads the reports as workflow
artifacts (`groundzero-install-cases-...` and `groundzero-installed-faults-...`), and
attaches the two archives and their `.sha256` files to the release. A failed build or a
failed case attaches nothing.

The release is created as a **draft** when it does not exist, pointing at the built commit,
with the changelog below. The workflow never publishes it: review the draft, then publish it
in GitHub. A release that already exists keeps its notes and receives the archives, and a
file of the same name is replaced. Only the last job receives release write permission, using
GitHub's provided token; no additional secret is required.

The archives are neither signed nor notarized. For how to install them, see
[Install](../tools/mcp/README.md#install). Linux has no release archive.

## Automatic changelog

A new draft release gets a **Changes since <previous tag>** section with GitHub's generated
merged pull request list and a full source comparison link, below a short introduction with
the commit and the build run. Direct commits can be found through the full comparison link.

The baseline is the most recently published stable `v<version>` release whose tagged commit
is an ancestor of the built commit. Drafts, prereleases, unrelated tags and the current
release are excluded. The release list is paginated and sorted by publication time. Tags are
resolved through GitHub; moving branch names recorded in release metadata are not comparison
boundaries.

The generated notes record the baseline tag and target SHA in an HTML comment. A rerun for a
draft keeps the original notes and baseline, even if another release has since appeared, and
stops if the draft describes another commit. A draft that a maintainer created by hand keeps
its introduction and receives the changelog once; its target must be the built commit. Notes
of an already published release are left unchanged.

If there is no previous release, the notes identify it as the initial release and link to the
source commit. They do not generate a changelog spanning imported history. If previous
releases exist but none is an ancestor, or any required API request fails, the workflow stops
rather than using an unrelated or incomplete comparison.

The helper (`.github/scripts/release_notes.py`) uses the GitHub CLI and the existing Actions
token, with no additional dependencies or secrets. Its tests run as a step of **Linux Build**
(on pull requests and on pushes to `edition`):

```sh
python3 -m unittest discover -s .github/scripts -p 'test_release_notes.py' -v
```
