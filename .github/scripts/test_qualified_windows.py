"""Offline fixtures for reusing a qualified Windows release archive."""

import unittest
from unittest.mock import patch

import qualified_windows as windows


SHA = "a" * 40
REPO = "OpenAnimationLibrary/groundzero"


class WindowsQualificationTests(unittest.TestCase):
    def setUp(self):
        self.run = {
            "id": 18, "repository": {"full_name": REPO}, "head_repository": {"full_name": REPO},
            "path": ".github/workflows/release.yml", "event": "workflow_dispatch",
            "head_branch": "edition", "head_sha": SHA, "status": "completed",
            "conclusion": "failure",
        }
        self.jobs = [
            {"name": name, "run_id": 18, "head_sha": SHA, "status": "completed",
             "conclusion": "success"}
            for name in (
                "Windows x64 archive",
                "Full regression / Windows Build / CadmiumRuntime / windows-runtime",
                "Full regression / Windows Build / Windows",
                "Full regression / Windows Build / InstalledApplication / windows installed application",
                "Full regression / SeExpr Windows interpreter",
                "Full regression / SeExpr Windows LLVM 14",
            )
        ]
        self.archives = [{
            "name": f"groundzero-release-win-x64-{SHA}", "expired": False, "size_in_bytes": 42,
            "workflow_run": {"id": 18, "head_sha": SHA},
        }]

    def read(self, endpoint, *, pages=False):
        root = f"repos/{REPO}/actions/runs/18"
        if endpoint == root and not pages:
            return self.run
        if endpoint == f"{root}/jobs?filter=latest&per_page=100" and pages:
            return [{"jobs": self.jobs[:2]}, {"jobs": self.jobs[2:]}]
        if endpoint == f"{root}/artifacts?name=groundzero-release-win-x64-{SHA}&per_page=100" and pages:
            return [{"artifacts": self.archives}]
        raise AssertionError(f"Unexpected request: {endpoint}")

    def check(self):
        with patch.object(windows, "request", self.read):
            windows.qualify(REPO, "18", SHA)

    def test_unrelated_failures_do_not_block_windows(self):
        self.jobs.extend([
            {"name": "Full regression / macOS Build / macOS", "conclusion": "cancelled"},
            {"name": "Full regression / Linux tests", "conclusion": "failure"},
        ])
        self.check()
        for job in self.jobs:
            job["name"] = job["name"].replace("Full regression / ", "Windows regression / ")
        self.check()

    def test_invalid_inputs_stop_before_reading(self):
        with patch.object(windows, "request") as read:
            for args in (("fork/repo", "18", SHA), (REPO, "0", SHA), (REPO, "../18", SHA),
                         (REPO, "18", SHA[:7]), (REPO, "18", "x" * 40)):
                with self.subTest(args=args), self.assertRaises(ValueError):
                    windows.qualify(*args)
            read.assert_not_called()

    def test_only_the_requested_completed_edition_release_is_eligible(self):
        for key, value in (("id", 19), ("repository", {"full_name": "fork/repo"}),
                           ("head_repository", None), ("event", "pull_request"),
                           ("path", ".github/workflows/workflow_windows.yml"),
                           ("head_branch", "feature"), ("head_sha", "b" * 40),
                           ("status", "in_progress")):
            with self.subTest(key=key), patch.dict(self.run, {key: value}), self.assertRaises(ValueError):
                self.check()

    def test_every_windows_job_must_pass(self):
        for job in self.jobs:
            for conclusion in ("skipped", "failure", "cancelled"):
                with self.subTest(job=job["name"], conclusion=conclusion):
                    with patch.dict(job, conclusion=conclusion), self.assertRaises(ValueError):
                        self.check()
        self.jobs.pop()
        with self.assertRaises(ValueError):
            self.check()

    def test_reject_missing_duplicate_expired_empty_or_unrelated_archives(self):
        archive = self.archives[0]
        for files in ([], [archive, archive], [dict(archive, expired=True)],
                      [dict(archive, size_in_bytes=0)], [dict(archive, name="branch-build")],
                      [dict(archive, workflow_run={"id": 19, "head_sha": SHA})]):
            self.archives = files
            with self.subTest(files=files), self.assertRaises(ValueError):
                self.check()


if __name__ == "__main__":
    unittest.main()
