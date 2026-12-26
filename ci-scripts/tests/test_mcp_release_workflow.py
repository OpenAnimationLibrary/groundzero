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
        chunks = re.split(r"^  (\w+):\n", self.text().split("\njobs:\n", 1)[1], flags=re.MULTILINE)
        return dict(zip(chunks[1::2], chunks[2::2]))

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

    def test_each_publisher_waits_only_for_its_own_platform(self) -> None:
        jobs = self.jobs()
        self.assertIn("default: windows", self.text())
        self.assertIn("- macos-and-windows", self.text())
        for platform, peer, suffix in (("windows", "macos", "win-x64"), ("macos", "windows", "macos-arm64")):
            tests = jobs[f"{platform}_regression"]
            self.assertIn("uses: ./.github/workflows/nightly.yml", tests)
            self.assertIn(f"platform: {platform}", tests)
            for job in (tests, jobs[platform]):
                self.assertIn(f"inputs.platforms != '{peer}'", job)
            publish = jobs[f"publish_{platform}"]
            self.assertIn(f"needs: [check, {platform}, {platform}_regression]", publish)
            self.assertIn(f"needs.{platform}.result == 'success'", publish)
            self.assertIn(f"needs.{platform}_regression.result == 'success'", publish)
            self.assertIn("needs.check.result == 'success'", publish)
            self.assertNotIn(f"needs.{peer}", publish)
            self.assertIn("group: release-assets-${{ inputs.tag }}", publish)
            self.assertIn(f"PLATFORM: {platform}", publish)
            prefix = f"name: groundzero-release-{suffix}-"
            self.assertIn(prefix + "${{ github.sha }}", jobs[platform])
            self.assertIn(prefix + "${{ env.BUILD_SHA }}", publish)
            self.assertNotIn("pattern:", publish)
            self.assertIn("run: bash .github/scripts/attach_release.sh", publish)

    def test_reuse_requires_the_checked_windows_source(self) -> None:
        jobs = self.jobs()
        self.assertIn("python3 .github/scripts/qualified_windows.py", jobs["check"])
        self.assertIn('"$PLATFORMS" != windows ||', jobs["check"])
        for key in ("windows", "windows_regression"):
            self.assertIn("inputs.source_run_id == ''", jobs[key])
        publisher = jobs["publish_windows"]
        self.assertIn("inputs.source_run_id != '' && needs.windows.result == 'skipped'", publisher)
        self.assertIn("needs.windows_regression.result == 'skipped'", publisher)
        self.assertIn("BUILD_SHA: ${{ inputs.source_sha || github.sha }}", publisher)
        self.assertIn("BUILD_RUN: ${{ inputs.source_run_id || github.run_id }}", publisher)
        self.assertIn("run-id: ${{ env.BUILD_RUN }}", publisher)
        self.assertNotIn("inputs.source_", jobs["publish_macos"])

    def test_manual_regression_keeps_all_platforms_and_release_calls_are_scoped(self) -> None:
        text = self.text("nightly.yml")
        self.assertIn("  workflow_dispatch:", text)
        self.assertIn("default: all", text)
        self.assertIn("-${{ inputs.platform || 'all' }}", text)
        for platform, peer in (("macos", "windows"), ("windows", "macos")):
            job = text.split(f"\n  {platform}:\n", 1)[1].split("\n\n", 1)[0]
            self.assertIn(f"inputs.platform != '{peer}'", job)
            self.assertIn("baseline_only: false", job)
        self.assertEqual(text.count("inputs.platform != 'windows' && inputs.platform != 'macos'"), 5)
        self.assertIn("""inputs.platform == 'windows' && '["windows-2025"]'""", text)
        self.assertIn("""inputs.platform == 'macos' && '["macos-15"]'""", text)
        self.assertIn('["ubuntu-22.04","windows-2025","macos-15"]', text)
        self.assertIn("backend: [interpreter, llvm14]", text)

    def test_publishers_verify_each_platform_archive_kind_before_upload(self) -> None:
        script = (package.SOURCE / ".github/scripts/attach_release.sh").read_text(encoding="utf-8")
        for kind in (archive.MACOS, archive.WINDOWS):
            self.assertIn(f"{kind.suffix}{kind.extension}", script, kind.platform)
        self.assertLess(script.index("sha256sum --"), script.index("gh release upload"))
        self.assertIn('cmp - "${archive#out/}.sha256"', script)
        self.assertIn('"$archive" "$archive.sha256"', script)

    def test_every_action_is_pinned_to_a_commit(self) -> None:
        used = re.findall(r"^\s+(?:- )?uses: (\S+)", self.text(), re.MULTILINE)
        self.assertGreaterEqual(len(used), 8)
        local = "./.github/workflows/nightly.yml"
        self.assertEqual(used.count(local), 2)
        for action in used:
            if action != local:
                self.assertRegex(action, r"^[\w.-]+/[\w./-]+@[0-9a-f]{40}$")

    def test_only_the_two_publishers_may_write_to_the_repository(self) -> None:
        self.assertIn("\npermissions:\n  contents: read\n", self.text())
        self.assertEqual(self.text().count("contents: write"), 2)
        for name in ("publish_windows", "publish_macos"):
            self.assertIn("contents: write", self.jobs()[name])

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
