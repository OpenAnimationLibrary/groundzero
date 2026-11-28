"""Qualify the release workflow's wiring by reading it; it cannot run before the one CI run."""

from __future__ import annotations

import re
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_release_package as package


class ReleaseWorkflowTests(unittest.TestCase):
    def text(self, name: str = "workflow_release.yml") -> str:
        return (package.SOURCE / ".github" / "workflows" / name).read_text(encoding="utf-8")

    def jobs(self) -> dict[str, str]:
        text = self.text()
        macos = text.index("\n  macos:\n")
        windows = text.index("\n  windows:\n")
        return {"macos": text[macos:windows], "windows": text[windows:]}

    def test_it_runs_only_when_asked_so_the_pull_request_budget_is_untouched(self) -> None:
        text = self.text()
        triggers = text.split("\non:\n", 1)[1].split("\npermissions:", 1)[0]
        self.assertEqual(triggers.split(), ["workflow_dispatch:"])

    def test_the_application_is_built_without_any_test_target(self) -> None:
        for name, job in self.jobs().items():
            self.assertNotIn("-DBUILD_", job, name)
            self.assertIn("cmake", job, name)

    def test_each_job_packages_then_qualifies_then_keeps_the_archive(self) -> None:
        for name, job in self.jobs().items():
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
        for name, job in self.jobs().items():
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
        for name, job in self.jobs().items():
            step = job.split("- name: Run the installed fault cases on the archive", 1)[1]
            step = step.split("- name: Retain", 1)[0]
            self.assertNotIn("if:", step, name)
            self.assertLess(
                job.index("mcp_install_cases.py"), job.index("mcp_installed_faults.py"), name
            )

    def test_the_jobs_look_for_the_archives_the_package_names(self) -> None:
        jobs = self.jobs()
        suffixes = {
            "macos": package.macos_layout(Path("x")).archive_suffix,
            "windows": package.windows_layout(Path("x")).archive_suffix,
        }
        for name, suffix in suffixes.items():
            self.assertIn(f"GroundZero-*-{suffix}.zip", jobs[name], name)

    def test_artifact_names_stay_clear_of_the_words_publish_release_sorts_by(self) -> None:
        """publish_release.yml treats an artifact named for a platform as its own package."""
        names = re.findall(r"^\s+name: (groundzero-[^\n]+)$", self.text(), re.MULTILINE)
        self.assertEqual(len(names), 6)
        for name in names:
            for word in ("macOS", "Windows", "Linux", "recorder"):
                self.assertNotIn(word, name)

    def test_every_action_is_pinned_to_a_commit(self) -> None:
        used = re.findall(r"^\s+(?:- )?uses: (\S+)", self.text(), re.MULTILINE)
        self.assertGreaterEqual(len(used), 8)
        for action in used:
            self.assertRegex(action, r"^[\w.-]+/[\w./-]+@[0-9a-f]{40}$")

    def pin(self, name: str, variable: str) -> str:
        found = re.search(rf'^\s+{variable}: "([^"]+)"', self.text(name), re.MULTILINE)
        self.assertIsNotNone(found, f"{name} has no {variable}")
        return found.group(1) if found else ""

    def test_the_windows_archive_carries_the_ffmpeg_the_windows_workflow_tests_with(self) -> None:
        """One release and one SHA-256 in both workflows and in the package's own pin."""
        pinned = package.FFMPEG_WINDOWS
        for name in ("workflow_windows.yml", "workflow_release.yml"):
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

    def test_the_macos_job_takes_its_ffmpeg_from_homebrew_and_passes_no_folder(self) -> None:
        job = self.jobs()["macos"]
        self.assertNotIn("--ffmpeg-folder", job)
        self.assertIn("opencv@4 ffmpeg", job)

    def test_the_upstream_release_workflows_never_call_it(self) -> None:
        for name in ("build_release.yml", "publish_release.yml"):
            self.assertNotRegex(self.text(name), r"uses: \S*workflow_release", name)
        self.assertNotIn("workflow_release", self.text("build_release.yml"))

    def test_publish_release_attaches_its_archives_by_their_own_names(self) -> None:
        """Publish Release attaches the archives of a Release Archive run it is given, each with
        its .sha256, under their own names; it repackages the platform builds only."""
        publish = self.text("publish_release.yml")
        self.assertIn("groundzero-release-macos-arm64-*|groundzero-release-win-x64-*)", publish)
        self.assertIn("-name 'GroundZero-*.zip*' -exec cp {} out/", publish)
        for name in re.findall(r"^\s+name: (groundzero-release-[^\n]+)$", self.text(), re.M):
            self.assertRegex(name, r"^groundzero-release-(macos-arm64|win-x64)-")


if __name__ == "__main__":
    unittest.main()
