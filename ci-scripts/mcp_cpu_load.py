"""Keep the machine busy for the length of a block, to show what only appears under load."""

from __future__ import annotations

import os
import subprocess
import sys
from collections.abc import Generator
from contextlib import contextmanager

# A burner spins until the process that started it is gone, so a load whose owner is killed by a
# signal (and never reaches its cleanup) does not keep the machine busy for every later timed run.
BUSY_LOOP = (
    "import os, sys\n"
    "owner = int(sys.argv[1])\n"
    "while os.getppid() == owner:\n"
    "    for _ in range(200000):\n"
    "        pass\n"
)


@contextmanager
def cpu_load(burners: int | None = None) -> Generator[int]:
    """Run processes that spin until the block ends.

    Args:
        burners: How many processes to run; one per core by default.

    Yields:
        The number of processes running.
    """
    count = burners if burners is not None else (os.cpu_count() or 1)
    processes = [
        subprocess.Popen(
            [sys.executable, "-I", "-c", BUSY_LOOP, str(os.getpid())],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        for _ in range(count)
    ]
    try:
        yield count
    finally:
        for process in processes:
            process.kill()
        for process in processes:
            process.wait(timeout=10)
