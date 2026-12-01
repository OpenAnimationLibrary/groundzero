"""Read the machine's process table for the acceptance cases: ps, or CIM on Windows."""

from __future__ import annotations

import ctypes
import json
import os
import signal
import subprocess
import sys
import time
from dataclasses import dataclass
from pathlib import PureWindowsPath

# What ends a process outright: os.kill with SIGTERM is TerminateProcess on Windows.
KILL = signal.SIGTERM if os.name == "nt" else signal.SIGKILL
PS = ["ps", "-A", "-ww", "-o", "pid=,ppid=,rss=,lstart=,command="]
STARTED = "%a %b %d %H:%M:%S %Y"
WINDOWS_TABLE = (
    "[Console]::OutputEncoding = [Text.Encoding]::UTF8; "
    "Get-CimInstance Win32_Process | ForEach-Object { [pscustomobject]@{ "
    "ProcessId = $_.ProcessId; ParentProcessId = $_.ParentProcessId; Name = $_.Name; "
    "CommandLine = $_.CommandLine; WorkingSetSize = $_.WorkingSetSize; "
    "StartedMs = $(if ($_.CreationDate) "
    "{ [DateTimeOffset]::new($_.CreationDate).ToUnixTimeMilliseconds() }) } } | "
    "ConvertTo-Json -Compress"
)
WINDOWS_SYNCHRONIZE = 0x100000
WINDOWS_INVALID_PARAMETER = 87
WINDOWS_SIGNALED, WINDOWS_TIMEOUT = 0, 258


@dataclass(frozen=True)
class Process:
    """One process: its identifiers, command line, start (epoch seconds) and resident memory."""

    pid: int
    parent: int
    command: str
    started: float | None
    resident_bytes: int


def parse_ps(text: str) -> list[Process]:
    """Read the output of the `PS` command; a row it cannot read is left out.

    Args:
        text: The output: pid, parent, resident KiB, the five fields of lstart, the command.
    """
    rows = []
    for line in text.splitlines():
        fields = line.split(None, 8)
        if len(fields) < 8 or not all(field.isdigit() for field in fields[:3]):
            continue
        try:
            started = time.mktime(time.strptime(" ".join(fields[3:8]), STARTED))
        except ValueError:
            started = None
        command = fields[8] if len(fields) == 9 else ""
        rows.append(
            Process(int(fields[0]), int(fields[1]), command, started, int(fields[2]) * 1024)
        )
    return rows


def parse_windows(text: str) -> list[Process]:
    """Read the JSON `WINDOWS_TABLE` prints; one process prints an object, several a list.

    A process whose command line the caller may not read is listed under its image name, so
    it still has its place in the tree.

    Args:
        text: The output of the PowerShell command.
    """
    parsed = json.loads(text) if text.strip() else []
    rows = []
    for entry in parsed if isinstance(parsed, list) else [parsed]:
        started = entry.get("StartedMs")
        rows.append(
            Process(
                int(entry["ProcessId"]),
                int(entry["ParentProcessId"] or 0),
                entry.get("CommandLine") or entry.get("Name") or "",
                None if started is None else int(started) / 1000,
                int(entry.get("WorkingSetSize") or 0),
            )
        )
    return rows


def table() -> list[Process]:
    """Every process of the machine."""
    if sys.platform == "win32":
        shown = subprocess.run(
            ["powershell", "-NoProfile", "-NonInteractive", "-Command", WINDOWS_TABLE],
            capture_output=True,
            encoding="utf-8",
            errors="replace",
            check=True,
            timeout=120,
        )
        return parse_windows(shown.stdout)
    # lstart is read as English names, whatever language the machine shows its dates in.
    shown = subprocess.run(
        PS,
        capture_output=True,
        text=True,
        check=True,
        timeout=60,
        env={**os.environ, "LC_TIME": "C"},
    )
    return parse_ps(shown.stdout)


def find(pid: int) -> Process | None:
    """The live process of this identifier, or None once it has ended."""
    return next((row for row in table() if row.pid == pid), None)


def tree(rows: list[Process], root: int) -> list[int]:
    """The root and every process under it, parents first.

    Args:
        rows: A process table.
        root: The identifier the tree starts at; it is listed even when it has ended.

    A process that started before the process its parent identifier names is not that
    process's child: Windows never re-parents an orphan, so the identifier of a parent that
    ended stays on its children and can be taken by a later, unrelated process.
    """
    started = {row.pid: row.started for row in rows}
    children: dict[int, list[int]] = {}
    for row in rows:
        parent_started = started.get(row.parent)
        if row.started is not None and parent_started is not None:
            if row.started < parent_started:
                continue
        children.setdefault(row.parent, []).append(row.pid)
    found, index = [root], 0
    while index < len(found):
        found.extend(child for child in children.get(found[index], []) if child not in found)
        index += 1
    return found


def program(command: str) -> str:
    """The name of the program a command line starts, without `.exe`.

    A POSIX command line is split at its first space, as ps prints it; a Windows one may quote
    the program.

    Args:
        command: A command line from the process table.
    """
    if os.name != "nt":
        return command.split(" ", 1)[0].rpartition("/")[2]
    first = command.split('"')[1] if command.startswith('"') else command.split(" ", 1)[0]
    name = PureWindowsPath(first).name
    return name[:-4] if name.lower().endswith(".exe") else name


def runs(command: str, name: str) -> bool:
    """Whether a command line starts the program of this name; Windows ignores its case."""
    if os.name == "nt":
        return program(command).casefold() == name.casefold()
    return program(command) == name


def has_argument(command: str, flag: str, value: object) -> bool:
    """Whether a command line passes `flag value`, bare or quoted as Windows quotes spaces."""
    return f"{flag} {value}" in command or f'{flag} "{value}"' in command


def _windows_alive(pid: int) -> bool:
    if sys.platform != "win32":
        raise OSError("Windows process observation requires Windows")
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.argtypes = [ctypes.c_uint32, ctypes.c_int32, ctypes.c_uint32]
    kernel.OpenProcess.restype = ctypes.c_void_p
    kernel.WaitForSingleObject.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    kernel.WaitForSingleObject.restype = ctypes.c_uint32
    kernel.CloseHandle.argtypes = [ctypes.c_void_p]
    kernel.CloseHandle.restype = ctypes.c_int32
    handle = kernel.OpenProcess(WINDOWS_SYNCHRONIZE, False, pid)
    if not handle:
        error = ctypes.get_last_error()
        if error == WINDOWS_INVALID_PARAMETER:
            return False
        raise OSError(error, f"Cannot inspect process {pid}")
    try:
        status = kernel.WaitForSingleObject(handle, 0)
        if status not in (WINDOWS_SIGNALED, WINDOWS_TIMEOUT):
            raise OSError(f"Cannot inspect process {pid}: wait result {status}")
        return status == WINDOWS_TIMEOUT
    finally:
        kernel.CloseHandle(handle)


def alive(pid: int) -> bool:
    """Whether a process of this identifier is running.

    On Windows `os.kill(pid, 0)` is not a probe: signal 0 there is a console control event.
    """
    if os.name == "nt":
        return _windows_alive(pid)
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    return True
