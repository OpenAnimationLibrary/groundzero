"""The test-only programs live outside the application and are found from its executable."""

from __future__ import annotations

import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from mcp_worker import FIXTURE_FOLDER, fixture_program

PROGRAM = "mcp_fake_rhubarb"
FILE = f"{PROGRAM}.exe" if os.name == "nt" else PROGRAM


def touch(path: Path) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b"")
    return path


class FixtureProgramTest(unittest.TestCase):
    def setUp(self) -> None:
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.build = Path(self.directory.name).resolve() / "build"

    def test_the_program_is_found_above_a_macos_bundle_executable(self) -> None:
        program = touch(self.build / FIXTURE_FOLDER / FILE)
        executable = touch(self.build / "toonz" / "OpenToonz.app" / "Contents" / "MacOS" / "app")
        self.assertEqual(fixture_program(executable, PROGRAM), program)

    def test_the_program_is_found_above_an_executable_in_a_sibling_folder(self) -> None:
        program = touch(self.build / FIXTURE_FOLDER / FILE)
        executable = touch(self.build / "bin" / "OpenToonz")
        self.assertEqual(fixture_program(executable, PROGRAM), program)

    def test_the_nearest_folder_wins(self) -> None:
        touch(self.build / FIXTURE_FOLDER / FILE)
        near = touch(self.build / "toonz" / FIXTURE_FOLDER / FILE)
        executable = touch(self.build / "toonz" / "bin" / "OpenToonz")
        self.assertEqual(fixture_program(executable, PROGRAM), near)

    def test_a_program_beside_the_executable_is_not_the_fixture(self) -> None:
        executable = touch(self.build / "toonz" / "OpenToonz.app" / "Contents" / "MacOS" / "app")
        touch(executable.parent / FILE)
        with self.assertRaises(FileNotFoundError) as caught:
            fixture_program(executable, PROGRAM)
        self.assertIn(FIXTURE_FOLDER, str(caught.exception))
        self.assertIn(str(executable), str(caught.exception))

    def test_a_missing_program_names_the_fix(self) -> None:
        touch(self.build / FIXTURE_FOLDER / "another_program")
        executable = touch(self.build / "bin" / "OpenToonz")
        with self.assertRaises(FileNotFoundError) as caught:
            fixture_program(executable, PROGRAM)
        self.assertIn("build the OpenToonz target", str(caught.exception))


if __name__ == "__main__":
    unittest.main()
