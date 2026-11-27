"""Prove the load generator spins for the length of a block and leaves nothing behind."""

from __future__ import annotations

import subprocess
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from mcp_cpu_load import cpu_load


REAL_POPEN = subprocess.Popen


class Spy:
    """Record every process the load generator starts."""

    def __init__(self) -> None:
        self.started: list[subprocess.Popen[bytes]] = []

    def __call__(self, *arguments: object, **options: object) -> subprocess.Popen[bytes]:
        process = REAL_POPEN(*arguments, **options)  # type: ignore[call-overload]
        self.started.append(process)
        return process


class CpuLoadTest(unittest.TestCase):
    def test_burners_run_during_the_block_and_end_after_it(self) -> None:
        spy = Spy()
        with mock.patch("mcp_cpu_load.subprocess.Popen", spy):
            with cpu_load(2) as count:
                self.assertEqual(count, 2)
                self.assertEqual([process.poll() for process in spy.started], [None, None])
        self.assertEqual(len(spy.started), 2)
        self.assertTrue(all(process.poll() is not None for process in spy.started))

    def test_burners_end_when_the_block_fails(self) -> None:
        spy = Spy()
        with mock.patch("mcp_cpu_load.subprocess.Popen", spy):
            with self.assertRaises(RuntimeError):
                with cpu_load(1):
                    raise RuntimeError("the block failed")
        self.assertTrue(all(process.poll() is not None for process in spy.started))

    def test_one_burner_per_core_by_default(self) -> None:
        spy = Spy()
        with (
            mock.patch("mcp_cpu_load.subprocess.Popen", spy),
            mock.patch("mcp_cpu_load.os.cpu_count", return_value=3),
            cpu_load() as count,
        ):
            self.assertEqual(count, 3)
        self.assertEqual(len(spy.started), 3)


if __name__ == "__main__":
    unittest.main()
