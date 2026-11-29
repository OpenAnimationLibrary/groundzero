# Testing Pull Requests (PRs)

Every pull request runs **PR Checks** (`.github/workflows/pr_checks.yml`), which builds
GroundZero on Linux, macOS and Windows. Each build job uploads a package at its end, so you
can download and run the change before it is merged. A job that failed before its upload step
has no package.

## Pre-Testing Notes
- A package is self-contained: it carries its own `portablestuff` folder with the settings,
  library and projects the application uses, and it does not use the stuff folder of an
  installed application. Do not uninstall or overwrite your installed application, and
  extract each package into a separate folder.
- A test build can open and save any scene you give it. Use new scenes that you can throw
  away. If you decide to test on an existing scene, back it up first!
- The packages are not signed with a developer certificate, and the macOS package is not
  notarized.
- The Windows package also has an experimental Screen Recorder panel. It records nothing until
  you start a recording and agree to the consent prompt; see the
  [recorder notes](../.github/ot-dev/recorder/README.md).

## Downloading a build

1. On the pull request page, click **Details** next to a **PR Checks** line in the list of
   checks at the bottom, or open the **Checks** tab.
2. Click **Summary** in the left column and scroll to **Artifacts** at the bottom of the page.
3. Download the artifact for your system. GitHub sends it as a `.zip` file, and you must be
   signed in to GitHub to download it.

| System | Artifact | Inside |
| --- | --- | --- |
| Windows x64 | `Groundzero-PR-<number>-Windows-<sha>-<run_id>` | The application folder: `OpenToonz.exe`, its DLLs and `portablestuff` |
| macOS, Apple silicon (arm64) | `Opentoonz-macOS-<sha>` | `OpenToonz.dmg` |
| Linux x86_64 | `Opentoonz-Linux-gcc-<sha>` | A `.tar.gz` with `OpenToonz.AppImage` and `portablestuff` |

`<number>` is the pull request number and `<run_id>` the number of the workflow run. `<sha>` is
the commit the run built; for a pull request, that is GitHub's merge of the pull request into
its base branch.

## Running a build

- **Windows:** extract the `.zip` into a new folder and double-click `OpenToonz.exe`. Windows
  may warn before it starts an unsigned download.
- **macOS:** extract the `.zip`, open `OpenToonz.dmg` and drag `OpenToonz.app` to a new
  folder. The application is not notarized, so macOS blocks the first start of a downloaded
  copy. Once, right-click `OpenToonz.app`, choose Open and confirm, or remove the quarantine
  mark: `xattr -dr com.apple.quarantine <folder>/OpenToonz.app`. The application carries its
  `portablestuff` folder inside the bundle.
- **Linux:** extract the `.zip`, then the `.tar.gz` (`tar xzf Opentoonz-Linux-gcc-<sha>.tar.gz`).
  In the folder it creates, make the AppImage executable (`chmod +x OpenToonz.AppImage`) and
  run `./OpenToonz.AppImage`. Running an AppImage needs `libfuse2`. Keep `portablestuff`
  next to the AppImage.

Test away! Report any suggestions or issues related to the change in the PR comments. You can
safely delete the `.zip` file and the folder you created when you are done.

## Testing translation changes

Follow the [translation guide](../toonz/sources/translations/README.md) to check
which configuration directory the test executable loads. In a package, that is the
`config` folder of its `portablestuff`. Verify the changed
`config/loc/<UI language name>/<module>.qm` is present there and current; an executable-only
update does not establish this. Select the language, restart, and inspect the
changed UI. Report the language, commit/build, catalog path, and observed wording.
