"""The maintenance routing must reject product or workflow execution changes."""

import json
import re
import sys
import unittest
from copy import deepcopy
from pathlib import Path
from unittest.mock import mock_open, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from pr_maintenance import DEV_TOOLS, qualifies, scope, verify_macos_shortage


def lock_fixture():
    """A tool shares a transitive dependency with the production server."""
    return {
        "lockfileVersion": "9.0",
        "settings": {"autoInstallPeers": True},
        "importers": {".": {
            "dependencies": {"server": {"specifier": "1.0.0", "version": "1.0.0"}},
            "devDependencies": {
                "vite": {"specifier": "8.3.8", "version": "8.3.8"},
                "@modelcontextprotocol/client": {"specifier": "2.4.0", "version": "2.4.0"},
            },
        }},
        "packages": {key: {"resolution": {"integrity": "original"}} for key in (
            "server@1.0.0", "shared@1.0.0", "vite@8.3.8", "rolldown@1.2.19",
            "optional@1.0.0", "@modelcontextprotocol/client@2.4.0",
        )},
        "snapshots": {
            "server@1.0.0": {
                "dependencies": {"shared": "1.0.0"},
                "optionalDependencies": {"optional": "1.0.0"},
            },
            "shared@1.0.0": {},
            "optional@1.0.0": {},
            "@modelcontextprotocol/client@2.4.0": {},
            "vite@8.3.8": {"dependencies": {"rolldown": "1.2.19", "shared": "1.0.0"}},
            "rolldown@1.2.19": {},
        },
    }


def bump_tool_in_lock(lock: str, name: str, old: str, new: str) -> str:
    """Update a tool and references to it without changing coincidental versions.

    A version can belong to a completely unrelated runtime package. Change
    package identities, dependency edges and the tool's own importer fields,
    including peer references in snapshot keys. Keep other packages intact.
    """
    package = re.escape(name)
    version = re.escape(old)
    key = rf"(?:'{package}'|{package})"
    lock = re.sub(rf"(?<![\w/@.-])({package}@){version}(?![\w.-])",
                  lambda match: match[1] + new, lock)
    lock = re.sub(rf"(?m)^([ \t]+{key}:[ \t]+){version}(?=\(|[ \t]*$)",
                  lambda match: match[1] + new, lock)
    return re.sub(
        rf"(?m)^([ \t]+{key}:\n[ \t]+specifier: ){version}"
        rf"(\n[ \t]+version: ){version}(?=\(|[ \t]*$)",
        lambda match: match[1] + new + match[2] + new, lock)


class MaintenanceScope(unittest.TestCase):
    def test_dev_tools_update_but_runtime_and_scripts_do_not(self):
        package = {
            "dependencies": {"runtime": "1.0.0"},
            "devDependencies": {"oxfmt": "0.78.0", "oxlint": "1.93.0", "vitest": "5.1.0"},
            "scripts": {"test": "vitest run"},
        }
        old = json.dumps(package)
        package["devDependencies"]["vitest"] = "5.1.1"
        self.assertTrue(qualifies({"tools/mcp/package.json": (old, json.dumps(package))}))
        for key, value in [("dependencies", {"runtime": "2.0.0"}), ("scripts", {"test": "true"})]:
            changed = dict(package, **{key: value})
            self.assertFalse(qualifies({"tools/mcp/package.json": (old, json.dumps(changed))}))

    def test_pins_do_not_allow_commands_inputs_or_other_actions(self):
        old = "- uses: owner/action@" + "a" * 40 + " # v1.0.0\n  with:\n    version: '22'\n"
        pin = old.replace("a" * 40, "b" * 40).replace("v1.0.0", "v1.1.0")
        path = ".github/workflows/build.yml"
        self.assertTrue(qualifies({path: (old, pin)}))
        self.assertFalse(qualifies({path: (old, pin.replace("'22'", "'26'"))}))
        self.assertFalse(qualifies({path: (old, pin.replace("owner/action", "other/action"))}))
        self.assertFalse(qualifies({path: (old, pin + "- run: changed-command\n")}))

    def test_lock_changes_cannot_hide_shared_runtime_updates(self):
        old = json.dumps(lock_fixture())
        new = old.replace("8.3.8", "8.4.0").replace("1.2.19", "1.3.4")
        path = "tools/mcp/pnpm-lock.yaml"
        self.assertTrue(qualifies({path: (old, new)}))
        changed = json.loads(new)
        changed["packages"]["windows-helper@0.1.0"] = {"os": ["win32"]}
        changed["snapshots"]["windows-helper@0.1.0"] = {"optional": True}
        changed["snapshots"]["vite@8.4.0"]["optionalDependencies"] = {"windows-helper": "0.1.0"}
        self.assertTrue(qualifies({path: (old, json.dumps(changed))}))
        shared_update = new.replace("shared@1.0.0", "shared@1.0.1").replace(
            '"shared": "1.0.0"', '"shared": "1.0.1"'
        )
        self.assertFalse(qualifies({path: (old, shared_update)}))
        for name in ("server", "shared", "optional", "@modelcontextprotocol/client"):
            with self.subTest(name=name):
                changed = json.loads(new)
                key = next(key for key in changed["packages"] if key.startswith(name + "@"))
                changed["packages"][key]["resolution"]["integrity"] = "changed"
                self.assertFalse(qualifies({path: (old, json.dumps(changed))}))

    def test_all_known_tools_allow_only_pinned_same_major_updates(self):
        for name in DEV_TOOLS:
            with self.subTest(name=name):
                old = json.dumps({"devDependencies": {name: "22.1.0"}})
                for version, expected in (("22.2.0", True), ("23.0.0", False), ("^22.2.0", False)):
                    new = json.dumps({"devDependencies": {name: version}})
                    self.assertEqual(qualifies({"tools/mcp/package.json": (old, new)}), expected)
                self.assertFalse(qualifies({"tools/mcp/package.json": (old, "{}")}))
        for name in ("@modelcontextprotocol/client", "new-tool"):
            old = json.dumps({"devDependencies": {name: "1.0.0"}})
            new = old.replace("1.0.0", "1.0.1")
            self.assertFalse(qualifies({"tools/mcp/package.json": (old, new)}))

    def test_tool_bump_preserves_unrelated_runtime_at_same_version(self):
        lock = """  typescript:
    specifier: 7.1.2
    version: 7.1.2
  typescript@7.1.2: {}
  cross-spawn@7.1.2: {}
    typescript: 7.1.2
    cross-spawn: 7.1.2
"""
        changed = bump_tool_in_lock(lock, "typescript", "7.1.2", "7.1.3")
        self.assertIn("typescript@7.1.3", changed)
        self.assertIn("specifier: 7.1.3", changed)
        self.assertIn("version: 7.1.3", changed)
        self.assertIn("typescript: 7.1.3", changed)
        self.assertIn("cross-spawn@7.1.2", changed)
        self.assertIn("cross-spawn: 7.1.2", changed)

    def test_real_repository_grouped_tool_update_uses_focused_checks(self):
        root = Path(__file__).resolve().parents[2]
        package = json.loads((root / "tools/mcp/package.json").read_text())
        lock = (root / "tools/mcp/pnpm-lock.yaml").read_text()
        updated = deepcopy(package)
        new_lock = lock
        for name in sorted(DEV_TOOLS):
            old = package["devDependencies"][name]
            major, minor, patch_version = map(int, old.split("."))
            new = f"{major}.{minor}.{patch_version + 1}"
            updated["devDependencies"][name] = new
            new_lock = bump_tool_in_lock(new_lock, name, old, new)
        changes = {
            "tools/mcp/package.json": (json.dumps(package), json.dumps(updated)),
            "tools/mcp/pnpm-lock.yaml": (lock, new_lock),
        }
        self.assertEqual(scope(changes), {"maintenance": True, "docs": False, "tooling": True})
        self.assertFalse(scope({**changes, "tools/mcp/src/server.ts": ("old", "new")})["maintenance"])

    def test_runtime_edges_bootstrap_and_lock_policy_stay_protected(self):
        original = lock_fixture()
        old = json.dumps(original)
        path = "tools/mcp/pnpm-lock.yaml"
        for edit in ("edge", "settings", "runtime-importer", "major", "remove-tool", "other-importer"):
            with self.subTest(edit=edit):
                changed = deepcopy(original)
                if edit == "edge":
                    changed["snapshots"]["server@1.0.0"]["dependencies"] = {}
                elif edit == "settings":
                    changed["settings"]["autoInstallPeers"] = False
                elif edit == "runtime-importer":
                    changed["importers"]["."]["dependencies"]["server"]["specifier"] = "^1.0.0"
                elif edit == "major":
                    tool = changed["importers"]["."]["devDependencies"]["vite"]
                    tool.update(specifier="9.0.0", version="9.0.0")
                elif edit == "remove-tool":
                    del changed["importers"]["."]["devDependencies"]["vite"]
                else:
                    changed["importers"]["other"] = {"devDependencies": {"vite": {"specifier": "8.3.8", "version": "8.3.8"}}}
                self.assertFalse(scope({path: (old, json.dumps(changed))})["maintenance"])
        bootstrap = {
            "lockfileVersion": "9.0",
            "importers": {".": {"packageManagerDependencies": {"pnpm": {"version": "12.21.0"}}}},
            "packages": {"pnpm@12.21.0": {"resolution": {"integrity": "original"}}},
            "snapshots": {},
        }
        stream = json.dumps(bootstrap) + "\n---\n" + old
        self.assertTrue(qualifies({path: (stream, stream.replace("8.3.8", "8.4.0"))}))
        self.assertFalse(qualifies({path: (stream, stream.replace("12.21.0", "12.22.0"))}))
        self.assertFalse(qualifies({path: (stream, stream.replace('"integrity": "original"', '"integrity": "changed"', 1))}))

    def test_peer_resolutions_cycles_and_missing_graph_edges(self):
        document = lock_fixture()
        document["importers"]["."]["dependencies"]["server"]["version"] = "1.0.0(shared@1.0.0)"
        snapshot = document["snapshots"].pop("server@1.0.0")
        document["snapshots"]["server@1.0.0(shared@1.0.0)"] = snapshot
        document["snapshots"]["shared@1.0.0"]["dependencies"] = {"shared": "1.0.0"}
        old = json.dumps(document)
        path = "tools/mcp/pnpm-lock.yaml"
        self.assertTrue(qualifies({path: (old, old.replace("8.3.8", "8.4.0"))}))
        del document["snapshots"]["shared@1.0.0"]
        self.assertFalse(scope({path: (old, json.dumps(document))})["maintenance"])

    def test_unreadable_locks_or_unavailable_yaml_parser_fall_back(self):
        path = "tools/mcp/pnpm-lock.yaml"
        old = json.dumps(lock_fixture())
        for invalid in ("not: [valid", "null", "{}", old.replace('"9.0"', '"10.0"')):
            self.assertFalse(scope({path: (old, invalid)})["maintenance"])
        with patch("pr_maintenance.subprocess.run", side_effect=FileNotFoundError):
            self.assertFalse(scope({path: (old, old)})["maintenance"])

    def test_native_source_mixed_with_a_pin_still_needs_native_checks(self):
        self.assertFalse(qualifies({"toonz/sources/toonz/automation.cpp": ("old", "new")}))
        self.assertFalse(qualifies({"tools/mcp/src/server.ts": ("old", "new")}))

    def test_new_or_removed_runtime_files_fall_back(self):
        self.assertFalse(qualifies({"tools/mcp/package.json": (None, "{}")}))
        self.assertFalse(qualifies({".github/workflows/build.yml": ("old", None)}))

    def test_docs_and_routing_alone_are_cheap_but_mixed_product_is_not(self):
        docs = {"doc/guide.md": (None, "A new guide")}
        self.assertEqual(scope(docs), {"maintenance": True, "docs": True, "tooling": False})
        routing = {
            ".github/workflows/pr_checks.yml": ("old", "new"),
            "ci-scripts/pr_maintenance.py": (None, "classifier"),
            "ci-scripts/tests/test_pr_maintenance.py": (None, "fixtures"),
        }
        self.assertTrue(qualifies(routing))
        self.assertEqual(scope(routing), {"maintenance": True, "docs": False, "tooling": False})
        self.assertFalse(
            qualifies({**docs, **routing, "toonz/sources/toonz/automation.cpp": ("old", "new")})
        )

    def test_orchestration_fields_do_not_hide_commands_or_input_fields(self):
        old = (
            "jobs:\n  build:\n    runs-on: ubuntu-24.04\n    steps:\n"
            "    - name: Check\n      if: always()\n      timeout-minutes: 10\n"
            "      run: |\n        echo same\n"
            "    - uses: owner/action@" + "a" * 40 + "\n"
            "      with:\n        if: original\n      env:\n        timeout-minutes: original\n"
        )
        changed = old.replace("if: always()", "if: >-\n        ${{ !inputs.baseline_only }}").replace(
            "timeout-minutes: 10", "timeout-minutes: 5"
        )
        path = ".github/workflows/workflow_linux.yml"
        self.assertTrue(qualifies({path: (old, changed)}))
        self.assertFalse(qualifies({path: (old, changed.replace("echo same", "echo other"))}))
        self.assertFalse(qualifies({path: (old, changed.replace("if: original", "if: changed"))}))
        self.assertFalse(
            qualifies({path: (old, changed.replace("timeout-minutes: original", "timeout-minutes: changed"))})
        )

    def test_push_baseline_selector_keeps_the_same_host_command(self):
        old = "jobs:\n  build:\n    steps:\n    - run: python host.py ${{ inputs.baseline_only && '--package-only' || '' }}\n"
        changed = old.replace("inputs.baseline_only", "(inputs.baseline_only || github.event_name == 'push')")
        path = ".github/workflows/workflow_linux.yml"
        self.assertTrue(qualifies({path: (old, changed)}))
        self.assertFalse(qualifies({path: (old, changed.replace("--package-only", "--other"))}))


class MacRunnerPolicy(unittest.TestCase):
    def setUp(self):
        self.build = {"name": "macOS Build / macOS", "conclusion": "cancelled",
                      "runner_id": 0, "runner_name": "", "labels": ["macos-15"],
                      "steps": [], "id": 123}
        self.install = {"name": "macOS Build / InstalledApplication",
                        "conclusion": "skipped"}

    def verify(self, result="abandoned", reason=None):
        env = {"MACOS": result, "GITHUB_REPOSITORY": "owner/repo",
               "GITHUB_RUN_ID": "44", "GITHUB_RUN_ATTEMPT": "2",
               "GITHUB_STEP_SUMMARY": "summary"}
        jobs = {"total_count": 2, "jobs": [self.build, self.install]}
        annotations = [{"annotation_level": "failure", "message": reason or
                        "The job was not acquired by Runner of type hosted even after multiple attempts"}]
        with patch("pr_maintenance.subprocess.check_output",
                   side_effect=[json.dumps(jobs), json.dumps(annotations)]), \
                patch("builtins.open", mock_open()) as output:
            verify_macos_shortage(env)
            output().write.assert_called()

    def test_confirmed_shortage_on_either_job(self):
        self.verify()
        self.install = dict(self.build, name=self.install["name"] +
                            " / macos installed application")
        self.build = {"name": self.build["name"], "conclusion": "success"}
        self.verify("cancelled")

    def test_other_errors_still_block(self):
        with self.assertRaises(SystemExit):
            self.verify("failure")
        with self.assertRaises(SystemExit):
            self.verify(reason="Cancelled by user")
        original = self.build
        for change in ({"runner_id": 1}, {"steps": [{"name": "Build"}]},
                       {"conclusion": "failure"}, {"labels": ["ubuntu-24.04"]}):
            self.build = dict(original, **change)
            with self.assertRaises(SystemExit):
                self.verify()


if __name__ == "__main__":
    unittest.main()
