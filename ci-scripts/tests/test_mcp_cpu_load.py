"""Prove the load generator spins for the length of a block and leaves nothing behind."""

from __future__ import annotations

import os
import signal
import subprocess
import sys
import time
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

    def test_burners_end_when_their_owner_is_killed(self) -> None:
        owner = subprocess.Popen(
            [sys.executable, "-I", "-c", OWNER_SCRIPT, str(Path(__file__).resolve().parents[1])],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            text=True,
        )
        assert owner.stdout is not None
        try:
            burners = [int(owner.stdout.readline()) for _ in range(2)]
        finally:
            owner.kill()
            owner.wait(timeout=10)
            owner.stdout.close()
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline and any(alive(pid) for pid in burners):
            time.sleep(0.1)
        left = [pid for pid in burners if alive(pid)]
        for pid in left:
            os.kill(pid, signal.SIGKILL)
        self.assertEqual(left, [], "burners outlived the process that started them")


OWNER_SCRIPT = """
import subprocess, sys, time
sys.path.insert(0, sys.argv[1])
import mcp_cpu_load
real = subprocess.Popen
def started(*arguments, **options):
    process = real(*arguments, **options)
    print(process.pid, flush=True)
    return process
mcp_cpu_load.subprocess.Popen = started
with mcp_cpu_load.cpu_load(2):
    time.sleep(60)
"""


def alive(pid: int) -> bool:
    """Say whether a process still runs; a burner left to launchd is reaped by it once it ends."""
    if os.name == "nt":
        # Signal 0 is not a probe on Windows: ask for the process and whether it has ended.
        import ctypes

        kernel = ctypes.WinDLL("kernel32")
        kernel.OpenProcess.restype = ctypes.c_void_p
        kernel.WaitForSingleObject.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
        kernel.CloseHandle.argtypes = [ctypes.c_void_p]
        handle = kernel.OpenProcess(0x00100000, False, pid)  # SYNCHRONIZE
        if not handle:
            return False
        try:
            return kernel.WaitForSingleObject(handle, 0) == 0x102  # still running
        finally:
            kernel.CloseHandle(handle)
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    return True


if __name__ == "__main__":
    unittest.main()
