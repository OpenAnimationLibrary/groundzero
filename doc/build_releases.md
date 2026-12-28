# Releases

Open **Actions > Release > Run workflow** (`.github/workflows/release.yml`). Enter a tag
starting with `v` and choose `windows` (the default), `macos` or `macos-and-windows`.
Leave `source_run_id` and `source_sha` blank for a new build.

**Windows alphas publish automatically.** Use a new tag of the form `vX.Y.Z-alpha.N`,
for example `v1.8.3-alpha.1`. Once the Windows checks pass, the workflow publishes a
GitHub prerelease without marking it **Latest**. This works even if macOS is unavailable.
Other tags, including stable versions, and new macOS-only releases remain drafts. The
workflow never publishes a draft created by a maintainer. Review those drafts in
**GitHub Releases**, then choose **Publish release** when ready.

To add macOS later, run **Release** with `macos` and the same tag. Select the exact source
commit used for Windows. Both archives must come from that commit.

## Checks and downloads

Each platform qualifies independently. Its full regression suite includes the SeExpr
interpreter and LLVM 14 backends. A separate clean build excludes test targets.
`ci-scripts/mcp_release_package.py` packages the application for the selected systems.

- Windows x64 uses `GroundZero-<version>-Windows-x64.zip`.
- macOS on Apple silicon uses `GroundZero-<version>-macOS-arm64.dmg`, a read-only disk
  image with `GroundZero.app` and a link to `/Applications`.

The Windows build and release workflows use the same list of application programs
in `.github/scripts/package_windows.py`. Native test drivers and examples stay in
the CTest build tree. The SeExpr calculator and grapher are command-line utilities
and remain available. When adding a runtime executable, register its package path
and update the Windows packaging tests. The portable folder is checked before
upload and the release ZIP is checked before publication, including recovered
archives. If a previous archive contains test programs, build a fresh ZIP.

The workflow runs `ci-scripts/mcp_install_cases.py` and `ci-scripts/mcp_installed_faults.py`
on each archive and saves their reports as workflow artifacts. It verifies the SHA-256
checksum before attaching the archive and its `.sha256` file. A failed check blocks that
platform. Run **Actions > Full regression** directly for all platforms, including Linux.

The archives are neither signed nor notarized. For how to install them, see
[Install](../tools/mcp/README.md#install). Linux has no release archive.

## Recover a Windows archive

If another platform was unavailable, you can reuse the exact Windows archive that passed
all Windows checks in a completed manual **Release** run on `edition`. Run **Release**
with `windows`, enter the original run ID in `source_run_id` and its full 40-character
commit SHA in `source_sha`. The ZIP and checksum must belong to that run and commit.

## Automatic changelog

A new release gets a **Changes since `<previous tag>`** section with GitHub's generated
merged pull request list and a full source comparison link, below a short introduction with
the commit and the build run. Direct commits can be found through the full comparison link.

The baseline is the most recently published stable `v<version>` release whose tagged commit
is an ancestor of the built commit. Drafts, prereleases, unrelated tags and the current
release are excluded. The release list is paginated and sorted by publication time. Tags are
resolved through GitHub. Moving branch names in release metadata do not set comparison
boundaries.

The generated notes record the baseline tag and target SHA in an HTML comment. A rerun for a
draft keeps the original notes and baseline, even if another release has since appeared, and
stops if the draft describes another commit. A draft that a maintainer created by hand keeps
its introduction and receives the changelog once. Its target must be the built commit. Notes
of an already published release are left unchanged.

If there is no previous release, the notes identify it as the initial release and link to the
source commit. They do not generate a changelog spanning imported history. If previous
releases exist but none is an ancestor, or any required API request fails, the workflow stops
before attaching the archive.

The helper (`.github/scripts/release_notes.py`) uses the GitHub CLI and the existing Actions
token, with no additional dependencies or secrets. **Linux Build** runs its tests with
the following command.

```sh
python3 -m unittest discover -s .github/scripts -p 'test_*.py' -v
```
