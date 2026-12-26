"""Qualify the release workflow's wiring by reading it; it cannot run before the one CI run."""

from __future__ import annotations

import re
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_install_cases as cases
import mcp_release_archive as archive
import mcp_release_package as package
import native_windows_bundle as bundle


class ReleaseWorkflowTests(unittest.TestCase):
    def text(self, name: str = "release.yml") -> str:
        return (package.SOURCE / ".github" / "workflows" / name).read_text(encoding="utf-8")

    def jobs(self) -> dict[str, str]:
        text = self.text()
        macos = text.index("\n  macos:\n")
        windows = text.index("\n  windows:\n")
        publish = text.index("\n  publish:\n")
        return {
            "macos": text[macos:windows],
            "windows": text[windows:publish],
            "publish": text[publish:],
        }

    def archive_jobs(self) -> dict[str, str]:
        jobs = self.jobs()
        return {name: jobs[name] for name in ("macos", "windows")}

    def test_it_runs_only_when_asked_so_the_pull_request_budget_is_untouched(self) -> None:
        text = self.text()
        triggers = text.split("\non:\n", 1)[1].split("\npermissions:", 1)[0]
        events = re.findall(r"^  (\w+):", triggers, re.MULTILINE)
        self.assertEqual(events, ["workflow_dispatch"])
        self.assertRegex(triggers, r"(?m)^      tag:\n(?:        .*\n)*?        required: true")

    def test_the_tag_is_checked_before_either_build_starts(self) -> None:
        text = self.text()
        check = text[text.index("\n  check:\n") : text.index("\n  macos:\n")]
        self.assertIn("^v[0-9]", check)
        self.assertIn("OpenAnimationLibrary/groundzero", check)
        for name in ("macos", "windows"):
            self.assertIn("needs: check", self.jobs()[name], name)

    def test_the_application_is_built_without_any_test_target(self) -> None:
        for name, job in self.archive_jobs().items():
            # OpenCV has its own BUILD_LIST and BUILD_TESTS=OFF flags.
            application = job.split("- name: Build the application", 1)[1]
            self.assertNotIn("-DBUILD_", application, name)
            self.assertIn("cmake", job, name)

    def test_each_job_packages_then_qualifies_then_keeps_the_archive(self) -> None:
        for name, job in self.archive_jobs().items():
            order = [
                job.index("mcp_release_package.py"),
                job.index("mcp_install_cases.py"),
                job.index("mcp_installed_faults.py"),
                job.index("Retain the install case report"),
                job.index("Retain the installed fault report"),
                job.index("Retain the release archive"),
            ]
            self.assertEqual(order, sorted(order), name)
            self.assertIn("--build-tree toonz/build", job, name)

    def test_the_installed_faults_run_on_the_same_archive_and_keep_their_report(self) -> None:
        """The step has the shape of the install cases step; the report is kept on a failure."""
        outputs = {
            "macos": "installed-faults/report.json",
            "windows": "installed-faults\\report.json",
        }
        for name, job in self.archive_jobs().items():
            step = job.split("- name: Run the installed fault cases on the archive", 1)[1]
            step = step.split("- name: Retain", 1)[0]
            self.assertIn("mcp_installed_faults.py", step, name)
            self.assertIn("--archive", step, name)
            self.assertIn("--output", step, name)
            self.assertIn("installed-faults", step, name)
            kept = job.split("- name: Retain the installed fault report", 1)[1]
            kept = kept.split("- name:", 1)[0]
            self.assertIn("if: always()", kept, name)
            self.assertIn(outputs[name], kept, name)

    def test_the_installed_faults_run_after_the_install_cases_and_only_when_they_passed(
        self,
    ) -> None:
        """No `if:` on the step: after a failed install case the faults are not run on it."""
        for name, job in self.archive_jobs().items():
            step = job.split("- name: Run the installed fault cases on the archive", 1)[1]
            step = step.split("- name: Retain", 1)[0]
            self.assertNotIn("if:", step, name)
            self.assertLess(
                job.index("mcp_install_cases.py"), job.index("mcp_installed_faults.py"), name
            )

    def test_the_jobs_look_for_the_archives_the_package_names(self) -> None:
        """macOS looks for the disk image and Windows for the zip, never the other's kind."""
        jobs = self.archive_jobs()
        patterns = {
            "macos": package.macos_layout(Path("x")).archive.pattern,
            "windows": package.windows_layout(Path("x")).archive.pattern,
        }
        self.assertEqual(patterns["macos"], "GroundZero-*-macOS-arm64.dmg")
        self.assertEqual(patterns["windows"], "GroundZero-*-Windows-x64.zip")
        for name, pattern in patterns.items():
            self.assertIn(pattern, jobs[name], name)
        self.assertNotIn("macOS-arm64.zip", self.text())
        self.assertNotIn("Windows-x64.dmg", self.text())

    def test_the_publish_job_checks_each_platform_s_archive_kind(self) -> None:
        """The check before the upload looks for the .dmg of macOS and the .zip of Windows."""
        step = self.jobs()["publish"].split("- name: Check the archives", 1)[1]
        step = step.split("- name:", 1)[0]
        for kind in (archive.MACOS, archive.WINDOWS):
            self.assertIn(f"{kind.suffix}{kind.extension}", step, kind.platform)
        self.assertIn('archives=(GroundZero-*-"$kind")', step)
        self.assertIn('sha256sum -c "${archives[0]}.sha256"', step)

    def test_the_archives_are_kept_under_the_names_the_publish_job_downloads(self) -> None:
        names = re.findall(r"^\s+name: (groundzero-[^\n]+)$", self.text(), re.MULTILINE)
        self.assertEqual(len(names), 6)
        archives = [name for name in names if name.startswith("groundzero-release-")]
        self.assertEqual(len(archives), 2)
        self.assertIn("pattern: groundzero-release-*", self.jobs()["publish"])

    def test_every_action_is_pinned_to_a_commit(self) -> None:
        used = re.findall(r"^\s+(?:- )?uses: (\S+)", self.text(), re.MULTILINE)
        self.assertGreaterEqual(len(used), 8)
        # The local workflow runs from the release commit itself.
        local = "./.github/workflows/nightly.yml"
        self.assertEqual(used.count(local), 1)
        regression = self.text().split("\n  regression:\n", 1)[1].split("\n  macos:\n", 1)[0]
        self.assertIn(f"\n    uses: {local}", regression)
        used.remove(local)
        for action in used:
            self.assertRegex(action, r"^[\w.-]+/[\w./-]+@[0-9a-f]{40}$")

    def test_the_publish_job_waits_for_both_archives_and_attaches_them_to_a_draft(self) -> None:
        job = self.jobs()["publish"]
        self.assertIn("needs: [macos, windows, regression]", job)
        self.assertIn("needs.regression.result == 'success'", job)
        self.assertIn("contents: write", job)
        self.assertEqual(job.count("contents: write"), 1)
        self.assertIn("gh release create", job)
        self.assertIn("--draft", job)
        self.assertIn('gh release upload "$RELEASE_TAG" out/* --clobber', job)
        self.assertNotIn("--draft=false", job, "publishing the release is left to a person")
        for suffix in ("macOS-arm64", "Windows-x64"):
            self.assertIn(suffix, job)
        self.assertIn("sha256sum -c", job)

    def test_a_run_for_macos_alone_skips_windows_and_still_attaches_its_archive(self) -> None:
        text = self.text()
        self.assertIn("          - macos-and-windows\n          - macos\n", text)
        self.assertIn("default: macos-and-windows", text)
        jobs = self.jobs()
        self.assertIn("if: ${{ inputs.platforms != 'macos' }}", jobs["windows"])
        self.assertIn("if: ${{ inputs.platforms != 'windows' }}", jobs["macos"])
        publish = jobs["publish"]
        self.assertIn("needs.macos.result == 'success'", publish)
        self.assertIn("(inputs.platforms == 'macos' && needs.windows.result == 'skipped')", publish)
        self.assertIn("(inputs.platforms == 'windows' && needs.macos.result == 'skipped')", publish)
        self.assertIn('if [ "$PLATFORMS" != windows ]; then kinds+=(macOS-arm64.dmg); fi', publish)
        self.assertIn('if [ "$PLATFORMS" != macos ]; then kinds+=(Windows-x64.zip); fi', publish)
        self.assertIn("The Windows x64 archive is not part of this release yet.", publish)

    def test_only_the_publish_job_may_write_to_the_repository(self) -> None:
        text = self.text()
        self.assertEqual(text.count("contents: write"), 1)
        self.assertIn("\npermissions:\n  contents: read\n", text)

    def pin(self, name: str, variable: str) -> str:
        found = re.search(rf'^\s+{variable}: "([^"]+)"', self.text(name), re.MULTILINE)
        self.assertIsNotNone(found, f"{name} has no {variable}")
        return found.group(1) if found else ""

    def test_the_windows_archive_carries_the_ffmpeg_the_windows_workflow_tests_with(self) -> None:
        """One release and one SHA-256 in both workflows and in the package's own pin."""
        pinned = package.FFMPEG_WINDOWS
        for name in ("workflow_windows.yml", "release.yml"):
            self.assertEqual(self.pin(name, "FFMPEG_VERSION"), pinned.version, name)
            self.assertEqual(self.pin(name, "FFMPEG_SHA256"), pinned.sha256, name)
        self.assertEqual(pinned.archive, f"ffmpeg-{pinned.version}-essentials_build.7z")

    def test_the_windows_job_verifies_the_archive_before_it_extracts_and_passes_the_folder(
        self,
    ) -> None:
        job = self.jobs()["windows"]
        self.assertIn("key: ffmpeg-windows-${{ env.FFMPEG_SHA256 }}", job)
        install = job.split("- name: Install pinned FFmpeg for the archive", 1)[1]
        install = install.split("- name:", 1)[0]
        self.assertLess(install.index("Get-FileHash"), install.index("7z e "))
        self.assertIn("-eq $env:FFMPEG_SHA256", install)
        for member in ("bin/ffmpeg.exe", "bin/ffprobe.exe", "$name/LICENSE"):
            self.assertIn(member, install)
        folder = 'Join-Path $env:RUNNER_TEMP "ffmpeg-package"'
        self.assertIn(folder, install)
        step = job.split("- name: Package the archive", 1)[1].split("- name:", 1)[0]
        self.assertIn(f"--ffmpeg-folder ({folder})", step)
        order = ("Install pinned FFmpeg", "- name: Package the archive")
        self.assertLess(*(job.index(heading) for heading in order))

    def test_the_windows_cases_run_on_the_pinned_mesa_and_the_package_never_sees_it(self) -> None:
        """The runner has no graphics card; the renderer is the one the Windows workflow pins."""
        job = self.jobs()["windows"]
        install = job.split("- name: Prepare pinned Mesa renderer", 1)[1].split("- name:", 1)[0]
        self.assertIn(f"mesa-dist-win/releases/download/{bundle.MESA_VERSION}/", install)
        self.assertIn(f'$expected = "{bundle.MESA_ARCHIVE_SHA256}"', install)
        self.assertLess(install.index("Get-FileHash"), install.index("7z x "))
        for name in bundle.MESA_FILES:
            self.assertIn(f'"x64/{name}"', install)
        folder = '--windows-mesa (Join-Path $env:RUNNER_TEMP "release-mesa/x64")'
        for script in ("mcp_install_cases.py", "mcp_installed_faults.py"):
            step = job.split(f"ci-scripts/{script}", 1)[1].split("- name:", 1)[0]
            self.assertIn(folder, step, script)
        package_step = job.split("- name: Package the archive", 1)[1].split("- name:", 1)[0]
        self.assertNotIn("mesa", package_step.lower())
        self.assertNotIn("mesa", self.jobs()["macos"].lower())
        self.assertEqual(sorted(bundle.MESA_FILES), sorted(cases.RENDERER_FILES))

    def test_the_macos_job_takes_its_ffmpeg_from_homebrew_and_passes_no_folder(self) -> None:
        job = self.jobs()["macos"]
        self.assertNotIn("--ffmpeg-folder", job)
        self.assertIn("opencv@4 ffmpeg", job)

    def test_each_archive_is_kept_with_its_sha256_file(self) -> None:
        for name, job in self.archive_jobs().items():
            kept = job.split("- name: Retain the release archive", 1)[1]
            pattern = re.escape(archive.archive_kind(name).pattern)
            self.assertRegex(kept, pattern + r"\n", name)
            self.assertRegex(kept, pattern + r"\.sha256\n", name)


if __name__ == "__main__":
    unittest.main()
