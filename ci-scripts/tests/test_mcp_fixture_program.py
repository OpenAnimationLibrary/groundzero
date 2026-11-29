"""The test-only programs live outside the application and are found from its executable."""

from __future__ import annotations

import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_acceptance
import mcp_shards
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

    def test_a_named_folder_serves_an_application_outside_any_build(self) -> None:
        program = touch(self.build / FIXTURE_FOLDER / FILE)
        installed = touch(Path(self.directory.name).resolve() / "installed" / "OpenToonz")
        with self.assertRaises(FileNotFoundError):
            fixture_program(installed, PROGRAM)
        self.assertEqual(fixture_program(installed, PROGRAM, program.parent), program)

    def test_a_named_folder_wins_over_the_one_above_the_executable(self) -> None:
        touch(self.build / FIXTURE_FOLDER / FILE)
        named = touch(self.build / "elsewhere" / FILE)
        executable = touch(self.build / "bin" / "OpenToonz")
        self.assertEqual(fixture_program(executable, PROGRAM, named.parent), named)

    def test_a_named_folder_without_the_program_is_named_in_the_error(self) -> None:
        touch(self.build / FIXTURE_FOLDER / FILE)
        empty = self.build / "empty"
        empty.mkdir()
        executable = touch(self.build / "bin" / "OpenToonz")
        with self.assertRaises(FileNotFoundError) as caught:
            fixture_program(executable, PROGRAM, empty)
        self.assertIn(str(empty), str(caught.exception))

    def test_a_missing_program_names_the_fix(self) -> None:
        touch(self.build / FIXTURE_FOLDER / "another_program")
        executable = touch(self.build / "bin" / "OpenToonz")
        with self.assertRaises(FileNotFoundError) as caught:
            fixture_program(executable, PROGRAM)
        self.assertIn("build the OpenToonz target", str(caught.exception))


class AcceptanceFixturesTest(unittest.TestCase):
    """`mcp_acceptance.py --fixtures` reaches the cases, in the shards as in a single process."""

    def setUp(self) -> None:
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.base = Path(self.directory.name).resolve()
        self.fixtures = touch(self.base / "build" / FIXTURE_FOLDER / FILE).parent
        self.installed = touch(self.base / "installed" / "OpenToonz")
        for name in ("executable", "fixtures"):
            patcher = mock.patch.object(mcp_acceptance.NativeAcceptance, name, None, create=True)
            patcher.start()
            self.addCleanup(patcher.stop)

    def test_a_case_finds_the_program_in_the_named_folder_beside_an_installed_application(
        self,
    ) -> None:
        mcp_acceptance.NativeAcceptance.executable = self.installed
        mcp_acceptance.NativeAcceptance.fixtures = None
        with self.assertRaises(FileNotFoundError):
            mcp_acceptance.NativeAcceptance().program_fixture(PROGRAM)
        mcp_acceptance.NativeAcceptance.fixtures = self.fixtures
        self.assertEqual(
            mcp_acceptance.NativeAcceptance().program_fixture(PROGRAM), self.fixtures / FILE
        )

    def test_the_shards_are_started_with_the_fixtures_folder(self) -> None:
        commands: list[list[str]] = []
        timed: list[frozenset[str]] = []

        def record(
            _names: list[str],
            _count: int,
            _output: Path,
            command: list[str],
            timed_names: frozenset[str],
        ) -> int:
            commands.append(command)
            timed.append(timed_names)
            return 0

        argv = ["mcp_acceptance.py", "--executable", str(self.installed)]
        argv += ["--output", str(self.base / "out"), "--shards", "2"]
        argv += ["--fixtures", str(self.fixtures)]
        with mock.patch.object(sys, "argv", argv), mock.patch.object(mcp_shards, "run", record):
            self.assertEqual(mcp_acceptance.main(), 0)
        self.assertEqual(commands[0][commands[0].index("--fixtures") + 1], str(self.fixtures))
        self.assertEqual(mcp_acceptance.NativeAcceptance.fixtures, self.fixtures)
        self.assertEqual(timed, [mcp_acceptance.timed_test_names()])
        self.assertIn("test_journal_at_its_full_limits_stays_within_budget", timed[0])


if __name__ == "__main__":
    unittest.main()
