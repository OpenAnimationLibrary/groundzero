"""Prove the live core's static rules find context reads and TUndoManager::skip callers."""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_live_rules as rules

LIVE = "toonz/sources/toonz"


def source(root: Path, name: str, text: str) -> None:
    path = root / LIVE / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


class LiveRules(unittest.TestCase):
    def setUp(self) -> None:
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name)

    def tearDown(self) -> None:
        self.directory.cleanup()

    def test_the_checkout_keeps_every_rule(self) -> None:
        self.assertEqual(rules.live_rule_violations(Path(__file__).resolve().parents[2]), [])

    def test_a_domain_file_reading_the_current_frame_fails(self) -> None:
        source(self.root, "automation_live_cells.cpp", "int f = app->getCurrentFrame()->x();\n")
        found = rules.context_violations(self.root)
        self.assertEqual(
            [(entry[0], entry[1]) for entry in found], [(f"{LIVE}/automation_live_cells.cpp", 1)]
        )

    def test_the_session_file_and_the_busy_probe_may_read_context(self) -> None:
        for name in rules.CONTEXT_ALLOWED:
            source(self.root, name, "app->getCurrentSelection(); app->getCurrentTool();\n")
        self.assertEqual(rules.context_violations(self.root), [])

    def test_notifications_and_comments_are_allowed(self) -> None:
        text = "app->getCurrentFx()->notifyFxChanged();\n// getCurrentFrame()\n"
        source(self.root, "automation_live_scene.cpp", text)
        self.assertEqual(rules.context_violations(self.root), [])

    def test_a_notify_only_grant_admits_only_notifications_in_its_file(self) -> None:
        grant = {"automation_live_drawing.cpp": frozenset({"getCurrentPalette"})}
        notify = "app->getCurrentPalette()->notifyPaletteChanged();\n"
        source(self.root, "automation_live_drawing.cpp", notify)
        self.assertEqual(rules.context_violations(self.root, grant), [])
        self.assertEqual(len(rules.context_violations(self.root, {})), 1)
        source(
            self.root,
            "automation_live_drawing.cpp",
            notify + "app->getCurrentPalette()->getPalette();\n",
        )
        self.assertEqual(len(rules.context_violations(self.root, grant)), 1)
        source(self.root, "automation_live_drawing.cpp", notify)
        source(self.root, "automation_live_cells.cpp", notify)
        self.assertEqual(len(rules.context_violations(self.root, grant)), 1)

    def test_skip_outside_the_undo_manager_fails(self) -> None:
        source(
            self.root, "someundo.cpp", "void X::undo() const { TUndoManager::manager()->skip(); }\n"
        )
        owner = self.root / rules.SKIP_OWNER
        owner.parent.mkdir(parents=True, exist_ok=True)
        owner.write_text(
            "void TUndoManager::skip() { m_imp->m_skipped = true; }\n", encoding="utf-8"
        )
        found = rules.skip_violations(self.root)
        self.assertEqual([entry[0] for entry in found], [f"{LIVE}/someundo.cpp"])


if __name__ == "__main__":
    unittest.main()
