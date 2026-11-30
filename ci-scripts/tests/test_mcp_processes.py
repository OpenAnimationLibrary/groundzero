"""Prove the process table reads ps and the Windows CIM listing the same way."""

from __future__ import annotations

import json
import os
import subprocess
import sys
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_processes as processes

PS = """\
    1     0   9000 Thu Nov 26 09:00:01 2026 /sbin/launchd
  410     1  20480 Sat Oct 31 05:13:53 2026 /apps/OpenToonz --automation-worker --workspace /w/a b
  411   410   1024 Sun Nov  1 05:13:54 2026 /apps/OpenToonz --scene-host document_1
  412   411      0 Sun Nov 29 05:13:55 2026
 garbage row
  413   410     12 not a date at all here /bin/odd
"""
WINDOWS = [
    {
        "ProcessId": 4,
        "ParentProcessId": 0,
        "Name": "System",
        "CommandLine": None,
        "WorkingSetSize": 4096,
        "StartedMs": None,
    },
    {
        "ProcessId": 900,
        "ParentProcessId": 4,
        "Name": "OpenToonz.exe",
        "CommandLine": '"D:\\pkg dir\\OpenToonz.exe" --automation-worker --workspace "D:\\w\\a b"',
        "WorkingSetSize": 20971520,
        "StartedMs": 1795929233500,
    },
    {
        "ProcessId": 901,
        "ParentProcessId": 900,
        "Name": "OpenToonz.exe",
        "CommandLine": "D:\\pkg\\opentoonz.EXE --scene-host document_1 --workspace D:\\w\\c",
        "WorkingSetSize": 1048576,
        "StartedMs": 1795929234000,
    },
]


class PsTable(unittest.TestCase):
    def test_rows_are_read_with_start_and_resident_bytes(self) -> None:
        rows = processes.parse_ps(PS)
        self.assertEqual([row.pid for row in rows], [1, 410, 411, 412, 413])
        worker = rows[1]
        self.assertEqual(
            (worker.parent, worker.resident_bytes, worker.command),
            (1, 20480 * 1024, "/apps/OpenToonz --automation-worker --workspace /w/a b"),
        )
        wanted = time.mktime(time.strptime("Sat Oct 31 05:13:53 2026", processes.STARTED))
        self.assertEqual(worker.started, wanted)

    def test_a_single_digit_day_is_read(self) -> None:
        started = processes.parse_ps(PS)[2].started
        self.assertEqual(time.localtime(started).tm_mday, 1)

    def test_a_row_without_a_command_keeps_its_place_in_the_tree(self) -> None:
        rows = processes.parse_ps(PS)
        self.assertEqual(rows[3].command, "")
        self.assertEqual(processes.tree(rows, 410), [410, 411, 413, 412])

    def test_an_unreadable_start_is_none_and_garbage_is_left_out(self) -> None:
        rows = processes.parse_ps(PS)
        self.assertIsNone(rows[4].started)
        self.assertEqual(processes.parse_ps(""), [])

    def test_this_process_is_in_the_real_table(self) -> None:
        row = processes.find(os.getpid())
        assert row is not None
        self.assertEqual(row.parent, os.getppid())
        self.assertGreater(row.resident_bytes, 0)
        assert row.started is not None
        self.assertLess(abs(row.started - time.time()), 3600)
        self.assertIsNone(processes.find(2**22 + 12345))


class WindowsTable(unittest.TestCase):
    def test_rows_are_read_with_start_and_resident_bytes(self) -> None:
        rows = processes.parse_windows(json.dumps(WINDOWS))
        self.assertEqual([(row.pid, row.parent) for row in rows], [(4, 0), (900, 4), (901, 900)])
        self.assertEqual((rows[1].started, rows[1].resident_bytes), (1795929233.5, 20971520))

    def test_a_process_without_a_command_line_is_listed_by_its_image_name(self) -> None:
        system = processes.parse_windows(json.dumps(WINDOWS))[0]
        self.assertEqual((system.command, system.started), ("System", None))

    def test_one_process_prints_an_object_and_none_prints_nothing(self) -> None:
        self.assertEqual(
            [row.pid for row in processes.parse_windows(json.dumps(WINDOWS[1]))], [900]
        )
        self.assertEqual(processes.parse_windows(""), [])

    def test_the_tree_is_parents_first(self) -> None:
        rows = processes.parse_windows(json.dumps(WINDOWS))
        self.assertEqual(processes.tree(rows, 900), [900, 901])
        self.assertEqual(processes.tree(rows, 5000), [5000])

    def test_a_reused_parent_identifier_does_not_adopt_an_older_process(self) -> None:
        # 902's parent ended; the worker 900 later took its identifier.
        orphan = {**WINDOWS[2], "ProcessId": 902, "StartedMs": 1795929000000}
        unknown = {**WINDOWS[2], "ProcessId": 903, "StartedMs": None}
        rows = processes.parse_windows(json.dumps([*WINDOWS, orphan, unknown]))
        self.assertEqual(processes.tree(rows, 900), [900, 901, 903])


class CommandLines(unittest.TestCase):
    def test_a_posix_command_names_its_program_up_to_the_first_space(self) -> None:
        with mock.patch.object(processes.os, "name", "posix"):
            self.assertTrue(processes.runs("/apps/OpenToonz --automation-worker", "OpenToonz"))
            self.assertFalse(processes.runs("/apps/opentoonz --automation-worker", "OpenToonz"))
            self.assertFalse(processes.runs("/usr/bin/node /apps/OpenToonz", "OpenToonz"))

    def test_a_windows_command_may_quote_its_program_and_change_its_case(self) -> None:
        rows = processes.parse_windows(json.dumps(WINDOWS))
        with mock.patch.object(processes.os, "name", "nt"):
            self.assertTrue(processes.runs(rows[1].command, "OpenToonz"))
            self.assertTrue(processes.runs(rows[2].command, "OpenToonz"))
            self.assertFalse(processes.runs("C:\\node.exe D:\\pkg\\OpenToonz.exe", "OpenToonz"))

    def test_an_argument_is_found_bare_or_quoted(self) -> None:
        rows = processes.parse_windows(json.dumps(WINDOWS))
        self.assertTrue(processes.has_argument(rows[1].command, "--workspace", "D:\\w\\a b"))
        self.assertTrue(processes.has_argument(rows[2].command, "--workspace", Path("D:\\w\\c")))
        self.assertFalse(processes.has_argument(rows[2].command, "--workspace", "D:\\w\\a b"))


class Liveness(unittest.TestCase):
    def test_this_process_is_alive_and_an_ended_one_is_not(self) -> None:
        self.assertTrue(processes.alive(os.getpid()))
        child = subprocess.Popen([sys.executable, "-c", ""])
        child.wait()
        self.assertFalse(processes.alive(child.pid))


if __name__ == "__main__":
    unittest.main()
