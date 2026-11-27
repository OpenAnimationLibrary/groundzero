# Releases

Three GitHub Actions workflows make GroundZero downloads:

- **Build and Release** (`.github/workflows/build_release.yml`) publishes daily and manual
  development prereleases for Windows x64, macOS Intel x86_64 and Linux x86_64.
- **Publish Release** (`.github/workflows/publish_release.yml`) attaches the packages of
  given runs to an existing release.
- **Release Archive** (`.github/workflows/workflow_release.yml`) builds the unsigned install
  archives for macOS arm64 and Windows x64.

## Daily and manual releases

The **Build and Release** workflow builds Windows x64, macOS Intel x86_64, and Linux x86_64
using the existing platform workflows (**Windows Build**, **MacOS Build** and
**Linux Build**). All three build the same commit. A successful run publishes a development
prerelease with a Windows ZIP, macOS DMG, Linux AppImage tarball, and SHA-256 checksums.

- **Daily:** 08:17 UTC, from the latest commit on the default branch (`edition`).
  GitHub may delay scheduled runs during busy periods.
- **Manual:** Actions > Build and Release > Run workflow. Select a branch and
  leave **Publish a prerelease after all three builds succeed** checked. Clear
  it to build downloadable Actions artifacts without publishing a release.

Scheduled and manual runs skip all three platform builds if a published
`build-<run ID>` prerelease already points to the exact commit. Drafts and
artifact-only runs do not count as published builds.

Each published run receives a unique `build-<run ID>` tag pointing to the
built commit.
Download filenames omit the redundant `build-` prefix, for example
`OpenToonz-groundzero-40809511313-Windows-x64.zip`. The macOS
(`-macOS-x86_64.dmg`), Linux (`-Linux-x86_64.tar.gz`), and checksum
(`-SHA256SUMS.txt`) files use the same shorter prefix. The manual **Publish Release**
workflow follows this naming for build tags and retains stable version tags
such as `v0.0.0` in filenames.
Releases remain prereleases and do not replace the latest stable release.
Earlier releases are retained. Failed or cancelled builds publish no release;
an interrupted upload can leave a draft, which a rerun resumes. Rerunning an
already published run leaves its release intact.

Release runs do not interrupt one another. Their Linux builds use a separate
concurrency group from the existing Linux pull request and branch checks.
Only the publishing job receives release write permission, using GitHub's
provided token; no additional secret is required.

## Publish Release

**Publish Release** is started by hand with a release tag (for example `v0.0.0`) and a
space-separated list of IDs of successful build runs. The release must already exist. The
workflow downloads the artifacts of those runs, zips the Windows one and copies the macOS DMG
and the Linux tarball, names them as above, adds a SHA-256 checksum file and uploads all of
them to the release, replacing files of the same name. It skips artifacts whose name contains
`recorder` and warns about names it does not recognize. It adds the changelog to a draft
release (see below) and leaves a draft unpublished.

## Release archives

**Release Archive** (`workflow_release.yml`) is started by hand. It builds the application
without any test target, on macOS for Apple silicon (arm64) and on Windows for x64, and
packages each with `ci-scripts/mcp_release_package.py` into

- `GroundZero-<version>-macOS-arm64.zip` and
- `GroundZero-<version>-Windows-x64.zip`,

each with a `.sha256` file beside it. It then runs `ci-scripts/mcp_install_cases.py` and
`ci-scripts/mcp_installed_faults.py` on each archive and uploads the archive, its checksum and
the two reports as workflow artifacts (`groundzero-release-macos-arm64-<sha>`,
`groundzero-release-win-x64-<sha>` and the matching `groundzero-install-cases-...` and
`groundzero-installed-faults-...` artifacts). The artifact names avoid the words `macOS`,
`Windows` and `Linux`, so **Publish Release** does not take them for its own packages.

The workflow does not create a GitHub release; publishing the archives is a manual step. The
archives are neither signed nor notarized. For how to install them, see
[Install](../tools/mcp/README.md#install).

## Automatic changelog

Each new release includes a **Changes since <previous tag>** section with
GitHub's generated merged pull request list and a full source comparison link.
The existing commit, platform, and build information remains above it. Direct
commits can be found through the full comparison link.

For `build-<run ID>` releases, the baseline is the most recently published
Groundzero build or stable `v<version>` release whose tagged commit is an
ancestor of the exact build commit. Daily prereleases are included; drafts,
unrelated tags, and the current release are excluded. The release list is
paginated and sorted by publication time. Tags are resolved through GitHub;
moving branch names recorded in release metadata are not comparison boundaries.

For stable `v<version>` releases, only earlier published stable versions are
eligible, so the notes cover changes since the previous stable version rather
than the last daily build. The manual **Publish Release** workflow adds these
notes to an existing draft using its tagged source commit, preserving any
maintainer-written introduction. It still only uploads assets and does not
publish the draft. Already published release text is left unchanged.

The generated notes record the baseline tag and target SHA in an HTML comment.
Draft retries retain the original notes and baseline, even if another release
has since appeared. Legacy drafts receive a changelog once. An already published
Build and Release run remains unchanged on rerun.

If there is no previous release in that channel, the notes identify it as the
initial release and link to the source commit. They do not generate a changelog
spanning imported history.
If previous releases exist but none is an ancestor, or any required API request
fails, publication stops rather than using an unrelated or incomplete comparison.

The helper (`.github/scripts/release_notes.py`) uses the GitHub CLI and the existing Actions
token, with no additional dependencies or secrets. Both publication workflows share a
concurrency group to serialize baseline selection and publication. The changelog tests run as
a step of **Linux Build** (on pull requests and on pushes to `edition`) and in the **Release
Changelog Checks** workflow (`release_changelog.yml`) on pushes to `edition` that change the
release scripts or workflows:

```sh
python3 -m unittest discover -s .github/scripts -p 'test_release_notes.py' -v
```
