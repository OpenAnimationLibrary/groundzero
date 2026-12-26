"""Offline release-range and retry fixtures; no builds or GitHub writes."""

import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import release_notes as notes


SHA = "a" * 40
OTHER_SHA = "b" * 40
REPO = "OpenAnimationLibrary/groundzero"
ROOT = f"repos/{REPO}"


def release(tag, *, draft=False, prerelease=True, published="2026-10-26T00:00:00Z", body=""):
    return {
        "tag_name": tag, "draft": draft, "prerelease": prerelease,
        "published_at": None if draft else published, "body": body,
        "target_commitish": SHA,
    }


class FakeGitHub:
    def __init__(self, releases=(), statuses=None, generated="* Fix drawing by @artist in #42",
                 missing_refs=()):
        self.pages = [list(releases)]
        self.statuses = statuses or {}
        self.generated = generated
        self.missing_refs = set(missing_refs)
        self.calls = []

    def request(self, endpoint, *, data=None, paginate=False):
        self.calls.append((endpoint, data, paginate))
        if endpoint == f"{ROOT}/releases?per_page=100":
            if not paginate:
                raise AssertionError("Release listing must paginate")
            return self.pages
        if endpoint.startswith(f"{ROOT}/commits/"):
            if endpoint.split("/commits/", 1)[1] in self.missing_refs:
                # gh api exits with an error on a 404
                raise subprocess.CalledProcessError(1, ["gh", "api", endpoint])
            return {"sha": SHA}
        if endpoint.startswith(f"{ROOT}/compare/"):
            base = endpoint.split("/compare/", 1)[1].split("...", 1)[0]
            return {"status": self.statuses.get(base, "ahead")}
        if endpoint == f"{ROOT}/releases/generate-notes":
            return {"body": self.generated}
        raise AssertionError(f"Unexpected request: {endpoint}")


class ReleaseNotesTests(unittest.TestCase):
    def generate(self, api, tag="build-3", **kwargs):
        return notes.generate_notes(api, REPO, tag, **kwargs)

    def test_build_uses_latest_published_prerelease_and_exact_sha(self):
        api = FakeGitHub([
            release("build-2"),
            release("v0.0.0", prerelease=False, published="2026-10-25T00:00:00Z"),
        ])
        result = self.generate(api, target=SHA, intro="Platform and build details\n")
        self.assertIn("Platform and build details\n\n## Changes since build-2", result)
        self.assertIn("#42", result)
        self.assertIn(f"/compare/build-2...{SHA}", result)
        self.assertIn((f"{ROOT}/releases/generate-notes", {
            "tag_name": "build-3", "target_commitish": SHA,
            "previous_tag_name": "build-2",
        }, False), api.calls)

    def test_squash_merge_titles_are_kept_from_github(self):
        api = FakeGitHub([release("build-2")], generated="* Squashed PR title in #55\n* Merge PR in #56")
        result = self.generate(api, target=SHA)
        self.assertIn("* Squashed PR title in #55\n* Merge PR in #56", result)

    def test_drafts_current_release_and_unrelated_tags_are_excluded(self):
        api = FakeGitHub([
            release("build-3", draft=True), release("build-4", draft=True),
            release("unrelated", published="2026-10-28T00:00:00Z"),
            release("build-2"),
        ])
        result = self.generate(api, target=SHA)
        self.assertIn("Changes since build-2", result)

    def test_stable_compares_with_previous_stable(self):
        api = FakeGitHub([
            release("build-2"), release("v0.2.0-rc1"),
            release("v0.1.0", prerelease=False, published="2026-10-25T00:00:00Z"),
        ])
        self.assertIn("Changes since v0.1.0", self.generate(api, "v0.2.0", target=SHA))

    def test_build_can_fall_back_to_stable(self):
        api = FakeGitHub([release("v0.0.0", prerelease=False)])
        self.assertIn("Changes since v0.0.0", self.generate(api, target=SHA))

    def test_all_pages_and_publication_time_are_used(self):
        api = FakeGitHub()
        api.pages = [[release("build-1")], [release("build-2", published="2026-10-27T00:00:00Z")]]
        self.assertIn("Changes since build-2", self.generate(api, target=SHA))

    def test_non_ancestor_releases_are_skipped(self):
        for status in ("behind", "diverged"):
            with self.subTest(status=status):
                api = FakeGitHub([
                    release("build-2", published="2026-10-27T00:00:00Z"), release("build-1"),
                ], statuses={"build-2": status})
                self.assertIn("Changes since build-1", self.generate(api, target=SHA))

    def test_no_compatible_baseline_fails(self):
        api = FakeGitHub([release("build-2")], statuses={"build-2": "diverged"})
        with self.assertRaisesRegex(ValueError, "ancestor"):
            self.generate(api, target=SHA)

    def test_identical_source_does_not_call_generator(self):
        api = FakeGitHub([release("build-2")], statuses={"build-2": "identical"})
        result = self.generate(api, target=SHA)
        self.assertIn("No source changes", result)
        self.assertIn("Full comparison", result)
        self.assertFalse(any(data is not None for _, data, _ in api.calls))

    def test_initial_release_does_not_use_an_implicit_github_baseline(self):
        for releases in ([], [release("build-2")]):
            api = FakeGitHub(releases)
            result = self.generate(api, "v0.0.0", target=SHA)
            self.assertIn("Initial release in this channel", result)
            self.assertFalse(any(data is not None for _, data, _ in api.calls))

    def test_manual_publication_resolves_tag_not_edition(self):
        api = FakeGitHub([release("v0.1.0", draft=True), release("v0.0.0", prerelease=False)])
        self.generate(api, "v0.1.0", existing_only=True)
        self.assertIn((f"{ROOT}/commits/v0.1.0", None, False), api.calls)
        self.assertNotIn((f"{ROOT}/commits/edition", None, False), api.calls)

    def test_manual_publication_of_untagged_draft_uses_pinned_commit(self):
        draft = release("v0.1.0", draft=True)
        draft["target_commitish"] = OTHER_SHA
        api = FakeGitHub([draft, release("v0.0.0", prerelease=False)], missing_refs={"v0.1.0"})
        self.generate(api, "v0.1.0", existing_only=True)
        self.assertNotIn((f"{ROOT}/commits/edition", None, False), api.calls)
        self.assertTrue(any(OTHER_SHA in str(call) for call in api.calls))

    def test_manual_publication_of_untagged_branch_draft_is_refused(self):
        draft = release("v0.1.0", draft=True)
        draft["target_commitish"] = "edition"
        api = FakeGitHub([draft, release("v0.0.0", prerelease=False)], missing_refs={"v0.1.0"})
        with self.assertRaisesRegex(ValueError, "has no tag yet"):
            self.generate(api, "v0.1.0", existing_only=True)

    def test_legacy_draft_introduction_is_preserved(self):
        api = FakeGitHub([release("build-3", draft=True, body="Maintainer's notes"), release("build-2")])
        result = self.generate(api, target=SHA, intro="New default introduction")
        self.assertTrue(result.startswith("Maintainer's notes\n\n"))
        self.assertNotIn("New default introduction", result)

    def test_draft_retry_reuses_notes_without_reselecting_baseline(self):
        original = self.generate(FakeGitHub([release("build-1")]), target=SHA)
        api = FakeGitHub([release("build-3", draft=True, body=original), release("build-2")])
        self.assertEqual(original, self.generate(api, target=SHA, existing_only=True))
        self.assertEqual(len(api.calls), 1)

    def test_retry_rejects_different_build_commit(self):
        original = self.generate(FakeGitHub(), target=SHA)
        api = FakeGitHub([release("build-3", draft=True, body=original)])
        with self.assertRaisesRegex(ValueError, "different build commit"):
            self.generate(api, target=OTHER_SHA)

    def test_legacy_draft_rejects_different_target(self):
        api = FakeGitHub([release("build-3", draft=True)])
        with self.assertRaisesRegex(ValueError, "different build commit"):
            self.generate(api, target=OTHER_SHA)

    def test_published_release_body_is_returned_unchanged(self):
        api = FakeGitHub([release("build-3", body="Already published\n")])
        self.assertEqual("Already published\n", self.generate(api, target=SHA))
        self.assertEqual(len(api.calls), 1)

    def test_missing_existing_release_fails(self):
        with self.assertRaisesRegex(ValueError, "does not exist"):
            self.generate(FakeGitHub(), target=SHA, existing_only=True)

    def test_empty_generated_body_fails(self):
        with self.assertRaisesRegex(ValueError, "empty"):
            self.generate(FakeGitHub([release("build-2")], generated=""), target=SHA)

    def test_only_exact_sha_is_accepted_for_a_build(self):
        for target in ("edition", SHA[:7]):
            with self.subTest(target=target), self.assertRaisesRegex(ValueError, "full commit SHA"):
                self.generate(FakeGitHub(), target=target)

    def test_unknown_release_channel_fails(self):
        with self.assertRaisesRegex(ValueError, "release tag"):
            self.generate(FakeGitHub(), "other-tag", target=SHA)

    def test_gh_request_uses_json_stdin_and_paginated_arrays(self):
        api = notes.GitHub()
        with patch("release_notes.subprocess.run", return_value=subprocess.CompletedProcess([], 0, "[[{}]]")) as run:
            self.assertEqual([[{}]], api.request("repos/o/r/releases", paginate=True))
            self.assertEqual(run.call_args.args[0], ["gh", "api", "repos/o/r/releases", "--paginate", "--slurp"])
        payload = {"previous_tag_name": "v0.0.0", "target_commitish": SHA}
        with patch("release_notes.subprocess.run", return_value=subprocess.CompletedProcess([], 0, '{"body":"notes"}')) as run:
            api.request("repos/o/r/releases/generate-notes", data=payload)
            self.assertEqual(json.loads(run.call_args.kwargs["input"]), payload)
            self.assertIn("--input", run.call_args.args[0])
            self.assertTrue(run.call_args.kwargs["check"])

    def test_cli_api_failure_keeps_existing_file_intact(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "notes.md"
            output.write_text("Existing introduction\n", encoding="utf-8")
            argv = ["release_notes.py", "--repo", REPO, "--tag", "build-3", "--target", SHA,
                    "--intro-file", str(output), "--output", str(output)]
            error = subprocess.CalledProcessError(1, ["gh"], stderr="API unavailable")
            with patch.object(sys, "argv", argv), patch.object(notes.GitHub, "request", side_effect=error):
                with self.assertRaises(subprocess.CalledProcessError):
                    notes.main()
            self.assertEqual(output.read_text(encoding="utf-8"), "Existing introduction\n")


class WorkflowTests(unittest.TestCase):
    FAKE_GH = '''#!/usr/bin/env python3
import json, os, pathlib, sys
p = pathlib.Path(os.environ["FAKE_STATE"])
state = json.loads(p.read_text())
a = sys.argv[1:]
state["calls"].append(a)
p.write_text(json.dumps(state))
releases = state["releases"]
tag = os.environ["RELEASE_TAG"]
current = next((r for r in releases if r["tag_name"] == tag), None)
if a[0] == "api":
    endpoint = a[1]
    if "releases?" in endpoint: print(json.dumps([releases]))
    elif "/git/matching-refs/tags/" in endpoint:
        if state.get("tag_sha") or (current and not current["draft"]):
            print("refs/tags/" + tag)
    elif "/commits/" in endpoint:
        sha = state.get("tag_sha", os.environ["BUILD_SHA"])
        print(sha if "--jq" in a else json.dumps({"sha": sha}))
    elif "/compare/" in endpoint: print(json.dumps({"status": "ahead"}))
    elif endpoint.endswith("generate-notes"):
        if state.get("notes_failure"): sys.exit(1)
        print(json.dumps({"body": "* Merged drawing fix in #42"}))
    else: sys.exit(2)
elif a[:2] == ["release", "view"]:
    if state.get("view_failure"):
        print("HTTP 502: Bad Gateway", file=sys.stderr)
        sys.exit(1)
    if current is None:
        print("release not found", file=sys.stderr)
        sys.exit(1)
    managed = "<!-- groundzero-auto-alpha:v1 -->" in current["body"]
    print(str(current["draft"]).lower(), current["target_commitish"], str(managed).lower(), sep=chr(9))
elif a[:2] == ["release", "create"]:
    body = pathlib.Path(a[a.index("--notes-file") + 1]).read_text()
    releases.append({"tag_name": tag, "draft": "--draft" in a, "body": body,
                     "target_commitish": os.environ["BUILD_SHA"],
                     "prerelease": False, "published_at": None})
elif a[:2] == ["release", "edit"]:
    if "--target" in a:
        current["target_commitish"] = a[a.index("--target") + 1]
    if "--draft=false" in a:
        if not current.get("assets") or "--latest=false" not in a:
            sys.exit(1)
        current["draft"] = False
        current["prerelease"] = "--prerelease" in a
    if "--notes-file" in a:
        current["body"] = pathlib.Path(a[a.index("--notes-file") + 1]).read_text()
elif a[:2] == ["release", "upload"]:
    if state.get("upload_failure"): sys.exit(1)
    assets = current.setdefault("assets", [])
    for name in a[3:]:
        if name == "--clobber": continue
        if name in assets and "--clobber" not in a: sys.exit(1)
        if name not in assets: assets.append(name)
else: sys.exit(2)
p.write_text(json.dumps(state))
'''

    @staticmethod
    def attach_script():
        """The shell of the step that attaches the archives to the release."""
        root = Path(__file__).resolve().parents[1]
        return (root / "scripts/attach_release.sh").read_text(encoding="utf-8")

    @staticmethod
    def fake_tools(directory, state):
        """A gh that keeps its state in a file, and a sleep that does not wait."""
        state["calls"] = []
        state_file = directory / "state.json"
        state_file.write_text(json.dumps(state), encoding="utf-8")
        for name, text in (("gh", WorkflowTests.FAKE_GH), ("sleep", "#!/bin/sh\n")):
            tool = directory / name
            tool.write_text(text, encoding="utf-8")
            tool.chmod(0o755)
        return state_file

    ARCHIVE = "out/GroundZero-1.0.0-macOS-arm64.dmg"

    @staticmethod
    def publish(directory, script, state, platform, tag="v0.1.0", bad_sum=False):
        """Run the attach step in a folder with one archive; its result and the fake's state."""
        root = Path(__file__).resolve().parents[1]
        archive = WorkflowTests.ARCHIVE
        if platform == "windows":
            archive = archive.replace("macOS-arm64.dmg", "Windows-x64.zip")
        state_file = WorkflowTests.fake_tools(directory, state)
        (directory / ".github/scripts").mkdir(parents=True)
        (directory / ".github/scripts/release_notes.py").write_text(
            (root / "scripts/release_notes.py").read_text(encoding="utf-8"), encoding="utf-8")
        (directory / "out").mkdir()
        (directory / archive).write_text("package", encoding="utf-8")
        digest = hashlib.sha256(b"package").hexdigest()
        filename = "other.zip" if bad_sum else Path(archive).name
        (directory / f"{archive}.sha256").write_text(f"{digest}  {filename}\n", encoding="ascii")
        env = dict(os.environ, PATH=f"{directory}:{os.environ['PATH']}",
                   FAKE_STATE=str(state_file), RELEASE_TAG=tag, BUILD_SHA=SHA,
                   GH_REPO=REPO, GITHUB_SERVER_URL="https://github.com",
                   GITHUB_REPOSITORY=REPO, BUILD_RUN="7", PLATFORM=platform,
                   GITHUB_STEP_SUMMARY=str(directory / "summary.md"))
        result = subprocess.run(["bash", "-c", script], cwd=directory, env=env,
                                text=True, capture_output=True)
        return result, json.loads(state_file.read_text(encoding="utf-8"))

    def test_windows_alpha_only_after_verified_upload(self):
        tag = "v1.8.3-alpha.1"
        for platform, version, automatic in (
            ("windows", tag, True), ("macos", tag, False), ("windows", "v1.8.3", False),
            ("windows", "v1.8.3-alpha.1.extra", False),
        ):
            with self.subTest(platform=platform, version=version), tempfile.TemporaryDirectory() as d:
                result, final = self.publish(Path(d), self.attach_script(), {"releases": []}, platform, version)
                self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
                current = final["releases"][0]
                self.assertEqual(current["draft"], not automatic)
                self.assertEqual(current["prerelease"], automatic)
                self.assertIn("actions/runs/7", current["body"])
                self.assertIn("Windows-x64.zip" if platform == "windows" else "macOS-arm64.dmg",
                              current["assets"][0])

    def test_late_platform_preserves_the_first_release(self):
        for first, second in (("windows", "macos"), ("macos", "windows")):
            state = {"releases": []}
            for platform in (first, second):
                with tempfile.TemporaryDirectory() as d:
                    result, state = self.publish(Path(d), self.attach_script(), state, platform, "v1.8.3-alpha.1")
                    self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
            self.assertEqual(len(state["releases"]), 1)
            self.assertTrue(state["releases"][0]["prerelease"])
            self.assertFalse(state["releases"][0]["draft"])
            files = [self.ARCHIVE, self.ARCHIVE.replace("macOS-arm64.dmg", "Windows-x64.zip")]
            self.assertCountEqual(state["releases"][0]["assets"], files + [f + ".sha256" for f in files])
            if first == "windows":
                self.assertNotIn("--clobber", state["calls"][-1])

    def test_manual_alpha_draft_stays_private_and_failures_do_not_publish(self):
        tag = "v1.8.3-alpha.1"
        private = release(tag, draft=True, body="Private draft")
        private["target_commitish"] = "edition"
        for case, state in (
            ("manual", {"releases": [private]}),
            ("tag", {"releases": [], "tag_sha": OTHER_SHA}),
            ("checksum", {"releases": []}),
            ("upload", {"releases": [], "upload_failure": True}),
        ):
            with self.subTest(case=case), tempfile.TemporaryDirectory() as d:
                result, final = self.publish(Path(d), self.attach_script(), state, "windows", tag,
                                             bad_sum=(case == "checksum"))
                self.assertEqual(result.returncode == 0, case == "manual", result.stderr + result.stdout)
                self.assertFalse(any("--draft=false" in a for a in final["calls"]))
                if case in ("tag", "checksum"):
                    self.assertFalse(any(a[0] == "release" for a in final["calls"]))
                else:
                    self.assertTrue(final["releases"][0]["draft"])
                    self.assertEqual(final["releases"][0]["target_commitish"], SHA)

    def test_workflow_publication_with_fake_github(self):
        """Exercise the actual publisher shell and real helper against a fake gh."""
        script = self.attach_script()
        original = notes.generate_notes(
            FakeGitHub([release("v0.0.1", prerelease=False)]), REPO, "v0.1.0", target=SHA)
        previous = release("v0.0.9", prerelease=False)
        cases = {
            "new": {"releases": [previous]},
            "legacy_draft": {"releases": [release("v0.1.0", draft=True, body="Keep introduction"),
                                          previous]},
            "retry": {"releases": [release("v0.1.0", draft=True, body=original), previous]},
            "published": {"releases": [release("v0.1.0", prerelease=False, body="Published notes")]},
            "notes_failure": {"releases": [previous], "notes_failure": True},
            "upload_failure": {"releases": [previous], "upload_failure": True},
            "lookup_failure": {"releases": [previous], "view_failure": True},
        }
        for name, state in cases.items():
            with self.subTest(name=name), tempfile.TemporaryDirectory() as directory:
                result, final = self.publish(Path(directory), script, state, "macos")
                failed = name in ("notes_failure", "upload_failure", "lookup_failure")
                self.assertEqual(result.returncode == 0, not failed, result.stderr + result.stdout)
                current = next((r for r in final["releases"] if r["tag_name"] == "v0.1.0"), None)
                created = [a for a in final["calls"] if a[:2] == ["release", "create"]]
                uploaded = [a for a in final["calls"] if a[:2] == ["release", "upload"]]
                self.assertFalse(any("--draft=false" in a for a in final["calls"]))
                if name == "notes_failure":
                    self.assertIsNone(current)
                    self.assertFalse(uploaded)
                elif name == "lookup_failure":
                    self.assertIsNone(current)
                    self.assertFalse(created or uploaded)
                    self.assertIn("HTTP 502", result.stderr)
                elif name == "upload_failure":
                    self.assertTrue(current["draft"])
                elif name == "published":
                    self.assertEqual(current["body"], "Published notes")
                    self.assertFalse(created)
                    self.assertEqual(len(uploaded), 1)
                else:
                    self.assertTrue(current["draft"])
                    self.assertIn("Changes since", current["body"])
                    self.assertEqual(len(uploaded), 1)
                    self.assertEqual(len(created), 1 if name == "new" else 0)
                    if name == "retry":
                        self.assertEqual(current["body"], original)
                    if name == "legacy_draft":
                        self.assertTrue(current["body"].startswith("Keep introduction\n"))
                    if name == "new":
                        self.assertTrue(current["body"].startswith("GroundZero v0.1.0"))
                    archive = self.ARCHIVE
                    self.assertEqual(current["assets"], [archive, f"{archive}.sha256"])
                    self.assertIn("--clobber", uploaded[0])


if __name__ == "__main__":
    unittest.main()
