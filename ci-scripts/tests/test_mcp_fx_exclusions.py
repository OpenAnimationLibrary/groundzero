"""Prove the exclusions check fails for each way an effect type could escape a decision."""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_fx_exclusions as exclusions

TOONZ = Path("toonz/sources/toonz")
ROWS = [
    {"type": "STD_oldFx", "status": "excluded", "reason": "Slow.", "source": "contract"},
    {"type": "affineFx", "status": "internal", "reason": "Hidden.", "source": "class table"},
    {"type": "macroFx", "status": "internal", "reason": "Macro node.", "source": "class table"},
]


class ExclusionsTest(unittest.TestCase):
    """Each case builds a three-type source tree, breaks one input and expects a message."""

    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.rows = [dict(row) for row in ROWS]
        self.write_tree(admitted=["STD_newFx"], registered=["newFx", "oldFx"])
        self.write_rows()

    def put(self, relative: Path | str, text: str) -> None:
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def write_tree(self, admitted: list[str], registered: list[str], count: int = 1) -> None:
        registrations = "".join(f'FX_PLUGIN_IDENTIFIER(Fx{i}, "{i}")\n' for i in registered)
        self.put(
            "toonz/sources/stdfx/fx.cpp",
            registrations + '// FX_PLUGIN_IDENTIFIER(Gone, "gone")\n',
        )
        self.put("toonz/sources/stdfx/CMakeLists.txt", "set(SOURCES fx.cpp)\n")
        self.put(
            "toonz/sources/common/tfx/unary.cpp",
            'FX_IDENTIFIER(Macro, "macroFx")\nFX_IDENTIFIER_IS_HIDDEN(Affine, "affineFx")\n',
        )
        self.put("toonz/sources/tnzbase/placeholder.txt", "")
        rows = "".join(f'Row("{kind}", 1, Float::Float, Platform::Arith)\n' for kind in admitted)
        self.put(TOONZ / "automation_fx_family_core.cpp", rows)
        self.put(
            TOONZ / "automation_scene_content.cpp",
            'static const QStringList files = {"STD_cache"};\n'
            'static const QStringList types = {"affineFx"};\n',
        )
        self.put(
            TOONZ / "automation_fx_profile_types.h",
            f"constexpr int kAutomationFxAdmittedTypes = {count};\n",
        )
        self.put("ci-scripts/mcp_census.json", json.dumps({"claims": {"fx_builtins": count}}))
        for library in ("toonzlib", "toonz"):
            (self.root / "toonz/sources" / library).mkdir(parents=True, exist_ok=True)

    def write_rows(self) -> None:
        self.put("ci-scripts/mcp_fx_exclusions.json", json.dumps(self.rows))

    def problems(self) -> str:
        self.write_rows()
        return "\n".join(exclusions.check(self.root))

    def test_a_complete_tree_passes(self) -> None:
        self.assertEqual(self.problems(), "")

    def test_a_registered_type_without_a_row_fails(self) -> None:
        self.put(
            "toonz/sources/stdfx/fx.cpp",
            'FX_PLUGIN_IDENTIFIER(A, "newFx")\n'
            'FX_PLUGIN_IDENTIFIER(B, "oldFx")\nFX_PLUGIN_IDENTIFIER(C, "freshFx")\n',
        )
        self.assertIn("STD_freshFx: registered, neither admitted nor listed", self.problems())

    def test_a_row_for_an_admitted_type_fails(self) -> None:
        self.rows.append({**ROWS[0], "type": "STD_newFx"})
        self.assertIn("STD_newFx: has a row but is admitted", self.problems())

    def test_a_row_for_an_unregistered_type_fails(self) -> None:
        self.rows.append({**ROWS[0], "type": "STD_ghostFx"})
        self.assertIn("STD_ghostFx: has a row but no source registers it", self.problems())

    def test_a_commented_out_registration_is_not_registered(self) -> None:
        self.assertNotIn("STD_gone", exclusions.registered_types(self.root))

    def test_a_row_without_a_reason_fails(self) -> None:
        self.rows[0]["reason"] = " "
        self.assertIn("the reason and the source must not be empty", self.problems())

    def test_an_unknown_status_fails(self) -> None:
        self.rows[0]["status"] = "someday"
        self.assertIn("status 'someday' is not one of", self.problems())

    def test_a_duplicate_row_fails(self) -> None:
        self.rows.append(dict(self.rows[0]))
        self.assertIn("STD_oldFx: more than one row", self.problems())

    def test_internal_rows_must_match_the_class_table(self) -> None:
        self.rows.append({**ROWS[1], "type": "STD_newPlumbingFx"})
        self.put(
            "toonz/sources/stdfx/fx.cpp",
            'FX_PLUGIN_IDENTIFIER(A, "newFx")\n'
            'FX_PLUGIN_IDENTIFIER(B, "oldFx")\nFX_PLUGIN_IDENTIFIER(P, "newPlumbingFx")\n',
        )
        self.assertIn("internal rows", self.problems())

    def test_a_census_count_that_differs_from_the_table_fails(self) -> None:
        self.put("ci-scripts/mcp_census.json", json.dumps({"claims": {"fx_builtins": 2}}))
        self.assertIn("census fx_builtins is 2; the profile table has 1 rows", self.problems())

    def test_the_document_is_written_where_asked_and_names_every_decision(self) -> None:
        document = self.root / "elsewhere" / "exclusions.md"
        document.parent.mkdir()
        self.write_rows()
        self.assertEqual(exclusions.check(self.root, document), [])
        text = document.read_text(encoding="utf-8")
        for expected in ("`STD_newFx`", "`STD_oldFx`", "Slow.", "## Excluded (1)"):
            self.assertIn(expected, text)

    def test_no_document_is_written_unless_asked(self) -> None:
        self.assertEqual(self.problems(), "")
        self.assertFalse((self.root / "doc").exists())


if __name__ == "__main__":
    unittest.main()
