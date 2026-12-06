"""The maintenance routing must reject product or workflow execution changes."""

import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from pr_maintenance import qualifies, scope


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
        old = "packages:\n\n  vitest@5.1.0:\n    resolution: old\n\n  cross-spawn@7.1.2:\n    resolution: safe\n"
        new = old.replace("vitest@5.1.0", "vitest@5.1.1").replace("resolution: old", "resolution: new")
        path = "tools/mcp/pnpm-lock.yaml"
        self.assertTrue(qualifies({path: (old, new)}))
        self.assertFalse(qualifies({path: (old, new.replace("7.1.2", "7.0.6"))}))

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


if __name__ == "__main__":
    unittest.main()
