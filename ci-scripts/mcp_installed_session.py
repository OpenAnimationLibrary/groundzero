"""A client of the installed adapter, and the means to strike the processes behind it.

`Session` is the smallest MCP client that can do what the cases need: start the installed
Node.js with the installed adapter exactly as a client's configuration would, call tools,
leave a call unanswered, cancel it, hang up in the middle of it, or kill the adapter. It is the
same framing the adapter's own doctor uses (newline-delimited JSON-RPC on standard input and
output). The process tools find the native worker among the processes of the machine by its
command line, so a case can kill it from outside, as a crash or an administrator would, or
suspend it between short runs (`Stepper`), as a debugger or the system does.
"""

from __future__ import annotations

import json
import os
import queue
import signal
import subprocess
import sys
import threading
import time
from collections.abc import Callable, Sequence
from dataclasses import dataclass
from pathlib import Path
from types import TracebackType
from typing import Any

from mcp_install_cases import (
    CaseFailure,
    adapter,
    editor_program,
    environment,
    node_program,
    require,
)

if sys.platform == "win32":
    import ctypes

PROTOCOL = "2025-06-18"
CALL_SECONDS = 120.0
CLOSE_SECONDS = 20.0
STDERR_TAIL = 6000
ENDED: dict[str, Any] = {"ended": True}


class AdapterEnded(AssertionError):
    """The adapter's output ended before it answered."""


@dataclass(frozen=True)
class Reply:
    """What one tool call answered: its structured result, or its structured error."""

    data: dict[str, Any]
    error: dict[str, Any] | None

    @property
    def code(self) -> str | None:
        """The error's code, or None for a result."""
        return None if self.error is None else str(self.error.get("code"))

    def require_data(self, what: str) -> dict[str, Any]:
        """Return the result; fail the case with the error's text when there is none.

        Args:
            what: The call, for the message.
        """
        require(self.error is None, f"{what} failed: {self.error}")
        return self.data

    def require_error(self, what: str, code: str) -> dict[str, Any]:
        """Return the error after requiring a given code.

        Args:
            what: The call, for the message.
            code: The code the call must have failed with.
        """
        require(self.error is not None, f"{what} succeeded, expected {code}: {self.data}")
        assert self.error is not None
        require(self.error.get("code") == code, f"{what} failed with {self.error}, expected {code}")
        return self.error


class Session:
    """One MCP session with the installed adapter, over its standard input and output."""

    def __init__(
        self, app: Path, home: Path, arguments: Sequence[str], log: Path, path: str | None = None
    ) -> None:
        """Start the installed adapter. The worker starts with the first call that needs it.

        Args:
            app: The installed application folder.
            home: The temporary home folder this person runs under.
            arguments: The adapter's launch options.
            log: Where the adapter's standard error is kept.
            path: The person's PATH, when it is not the machine's own.
        """
        command = [str(node_program(app)), str(adapter(app) / "dist" / "cli.js"), *arguments]
        self.log = log
        self.stderr_tail = ""
        self.ended = False
        self.number = 0
        self.methods: dict[int, str] = {}
        self.waiting: dict[int, queue.Queue[dict[str, Any]]] = {}
        self.guard = threading.Lock()
        self.process = subprocess.Popen(
            command,
            env=environment(home, path),
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        self.readers = [
            threading.Thread(target=self.read_output, daemon=True),
            threading.Thread(target=self.read_errors, daemon=True),
        ]
        for reader in self.readers:
            reader.start()

    def read_output(self) -> None:
        """Hand each answer to the call that waits for it; at the end, wake every call."""
        assert self.process.stdout is not None
        for line in iter(self.process.stdout.readline, b""):
            try:
                message = json.loads(line)
            except ValueError:
                continue
            identifier = message.get("id") if isinstance(message, dict) else None
            if isinstance(identifier, int) and ("result" in message or "error" in message):
                with self.guard:
                    waiter = self.waiting.get(identifier)
                if waiter is not None:
                    waiter.put(message)
        with self.guard:
            self.ended = True
            for waiter in self.waiting.values():
                waiter.put(ENDED)

    def read_errors(self) -> None:
        """Keep the adapter's standard error in the log and its tail for failure messages."""
        assert self.process.stderr is not None
        with self.log.open("wb") as stream:
            for line in iter(self.process.stderr.readline, b""):
                stream.write(line)
                stream.flush()
                self.stderr_tail = (self.stderr_tail + line.decode("utf-8", "replace"))[
                    -STDERR_TAIL:
                ]

    def diagnostics(self) -> str:
        """Return what the adapter last wrote to its standard error."""
        return self.stderr_tail.strip()

    def write(self, message: dict[str, Any]) -> None:
        """Send one JSON-RPC message; a closed adapter is a failure of the case."""
        assert self.process.stdin is not None
        data = json.dumps({"jsonrpc": "2.0", **message}).encode("utf-8") + b"\n"
        try:
            self.process.stdin.write(data)
            self.process.stdin.flush()
        except OSError as error:
            raise AdapterEnded(f"cannot write to the adapter: {error!r}") from error

    def start(self, method: str, params: dict[str, Any]) -> int:
        """Send a request without waiting for its answer; return its identifier.

        Args:
            method: The JSON-RPC method.
            params: Its parameters.
        """
        with self.guard:
            self.number += 1
            identifier = self.number
            self.methods[identifier] = method
            self.waiting[identifier] = queue.Queue()
            if self.ended:
                self.waiting[identifier].put(ENDED)
        self.write({"id": identifier, "method": method, "params": params})
        return identifier

    def answer(self, identifier: int, seconds: float = CALL_SECONDS) -> dict[str, Any]:
        """Wait for the answer to a request; fail when none comes.

        Args:
            identifier: What `start` returned.
            seconds: How long to wait.

        Raises:
            AdapterEnded: The adapter's output ended first.
        """
        method = self.methods[identifier]
        try:
            message = self.waiting[identifier].get(timeout=seconds)
        except queue.Empty as error:
            raise CaseFailure(
                f"no answer to {method} within {seconds} s; adapter said: {self.diagnostics()}"
            ) from error
        if message is ENDED:
            raise AdapterEnded(f"the adapter ended before it answered {method}")
        return message

    def request(self, method: str, params: dict[str, Any], seconds: float = CALL_SECONDS) -> Any:
        """Send a request and return its result; a JSON-RPC error fails the case."""
        message = self.answer(self.start(method, params), seconds)
        require("error" not in message, f"{method} was refused: {message.get('error')}")
        return message["result"]

    def notify(self, method: str, params: dict[str, Any] | None = None) -> None:
        """Send a notification, which has no answer."""
        message: dict[str, Any] = {"method": method}
        if params is not None:
            message["params"] = params
        self.write(message)

    def initialize(self) -> None:
        """Open the session as a client does: initialize, then say it is initialized."""
        self.request(
            "initialize",
            {
                "protocolVersion": PROTOCOL,
                "capabilities": {},
                "clientInfo": {"name": "groundzero-installed-faults", "version": "1"},
            },
        )
        self.notify("notifications/initialized")

    def send_call(self, tool: str, arguments: dict[str, Any]) -> int:
        """Send a tool call without waiting for its answer; return its identifier."""
        return self.start("tools/call", {"name": tool, "arguments": arguments})

    @staticmethod
    def reply_of(result: dict[str, Any]) -> Reply:
        """Read a tool call's result as a structured result or a structured error."""
        structured = result.get("structuredContent")
        if not isinstance(structured, dict):
            raise CaseFailure(f"a tool answered without structured data: {result}")
        if result.get("isError") is True:
            return Reply({}, structured.get("error"))
        return Reply(structured, None)

    def finish_call(self, identifier: int, seconds: float = CALL_SECONDS) -> Reply:
        """Wait for a tool call's answer and read it.

        Args:
            identifier: What `send_call` returned.
            seconds: How long to wait.
        """
        message = self.answer(identifier, seconds)
        require("error" not in message, f"a tool call was refused: {message.get('error')}")
        return self.reply_of(message["result"])

    def call(self, tool: str, arguments: dict[str, Any], seconds: float = CALL_SECONDS) -> Reply:
        """Call a tool and wait for its answer."""
        return self.finish_call(self.send_call(tool, arguments), seconds)

    def abandon(self, identifier: int, reason: str = "the client gave up") -> None:
        """Cancel a request through MCP, as a client does when its user stops a call."""
        self.notify("notifications/cancelled", {"requestId": identifier, "reason": reason})

    def disconnect(self) -> None:
        """Hang up: close the adapter's standard input and say nothing more."""
        assert self.process.stdin is not None
        try:
            self.process.stdin.close()
        except OSError:
            return

    def kill_adapter(self) -> None:
        """Kill the adapter process only, as a crash or a task manager would."""
        self.process.kill()

    def wait_for_exit(self, seconds: float) -> bool:
        """Whether the adapter process has ended, within a time."""
        try:
            self.process.wait(timeout=seconds)
        except subprocess.TimeoutExpired:
            return False
        return True

    def close(self) -> None:
        """End the session the way a client does, then make sure nothing of it is left."""
        self.disconnect()
        if not self.wait_for_exit(CLOSE_SECONDS):
            self.process.kill()
            self.process.wait(timeout=CLOSE_SECONDS)
        for reader in self.readers:
            reader.join(timeout=CLOSE_SECONDS)
        if any(reader.is_alive() for reader in self.readers):
            return
        for stream in (self.process.stdout, self.process.stderr):
            if stream is not None:
                stream.close()


@dataclass(frozen=True)
class ProcessRow:
    """One process of the machine: its identifier, its parent and its command line."""

    pid: int
    parent: int
    command: str


def parse_process_table(text: str) -> list[ProcessRow]:
    """Read `ps -A -ww -o pid=,ppid=,command=` output.

    Args:
        text: The output of the command.
    """
    rows = []
    for line in text.splitlines():
        fields = line.split(None, 2)
        if len(fields) == 3 and fields[0].isdigit() and fields[1].isdigit():
            rows.append(ProcessRow(int(fields[0]), int(fields[1]), fields[2]))
    return rows


def parse_windows_table(text: str) -> list[ProcessRow]:
    """Read the JSON PowerShell prints for `Get-CimInstance Win32_Process`.

    Args:
        text: The output of the command; one process prints an object, several print a list.
    """
    parsed = json.loads(text) if text.strip() else []
    entries = parsed if isinstance(parsed, list) else [parsed]
    return [
        ProcessRow(int(entry["ProcessId"]), int(entry["ParentProcessId"]), entry["CommandLine"])
        for entry in entries
        if entry.get("CommandLine")
    ]


def process_table() -> list[ProcessRow]:
    """Return every process of the machine with its command line."""
    if sys.platform == "win32":
        # PowerShell writes the console's code page unless told otherwise, and a command line
        # of the machine may hold a character that page or Python's own does not.
        script = (
            "[Console]::OutputEncoding = [Text.Encoding]::UTF8; "
            "Get-CimInstance Win32_Process | "
            "Select-Object ProcessId,ParentProcessId,CommandLine | ConvertTo-Json -Compress"
        )
        shown = subprocess.run(
            ["powershell", "-NoProfile", "-NonInteractive", "-Command", script],
            capture_output=True,
            encoding="utf-8",
            errors="replace",
            check=True,
            timeout=120,
        )
        return parse_windows_table(shown.stdout)
    # Another process's arguments need not be text in this encoding; they must not fail a case.
    shown = subprocess.run(
        ["ps", "-A", "-ww", "-o", "pid=,ppid=,command="],
        capture_output=True,
        text=True,
        errors="replace",
        check=True,
        timeout=60,
    )
    return parse_process_table(shown.stdout)


def worker_rows(rows: Sequence[ProcessRow], app: Path, workspace: Path) -> list[ProcessRow]:
    """Pick the installed editor's worker processes of one workspace from a process table.

    The supervisor that starts a worker on macOS has the same arguments but is Node.js; only
    a command that starts with the installed editor's program is a worker.

    Args:
        rows: A process table.
        app: The installed application.
        workspace: The workspace the worker serves.
    """
    program = str(editor_program(app))
    return [
        row
        for row in rows
        if row.command.lstrip('"').startswith(program)
        and "--automation-worker" in row.command
        and str(workspace) in row.command
    ]


def native_workers(app: Path, workspace: Path) -> list[int]:
    """Return the identifiers of the installed worker processes serving a workspace."""
    return [row.pid for row in worker_rows(process_table(), app, workspace)]


def kill_process(pid: int) -> None:
    """Kill a process outright: SIGKILL, or TerminateProcess on Windows."""
    if sys.platform == "win32":
        # os.kill with SIGTERM is TerminateProcess. Starting taskkill takes tens of
        # milliseconds, longer than the windows the cases strike; a process that has ended
        # refuses it with an error of its own, and the callers wait for the process to be gone.
        try:
            os.kill(pid, signal.SIGTERM)
        except OSError:
            pass
        return
    try:
        os.kill(pid, signal.SIGKILL)
    except ProcessLookupError:
        return


if sys.platform == "win32":
    PROCESS_SUSPEND_RESUME = 0x0800
    KERNEL = ctypes.WinDLL("kernel32")
    NTDLL = ctypes.WinDLL("ntdll")
    KERNEL.OpenProcess.restype = ctypes.c_void_p
    KERNEL.OpenProcess.argtypes = (ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32)
    KERNEL.CloseHandle.argtypes = (ctypes.c_void_p,)
    NTDLL.NtSuspendProcess.argtypes = (ctypes.c_void_p,)
    NTDLL.NtResumeProcess.argtypes = (ctypes.c_void_p,)

    def set_suspended(pid: int, suspended: bool) -> None:
        """Suspend or resume every thread of a process; a process that is gone is left alone."""
        handle = KERNEL.OpenProcess(PROCESS_SUSPEND_RESUME, 0, pid)
        if not handle:
            return
        try:
            (NTDLL.NtSuspendProcess if suspended else NTDLL.NtResumeProcess)(handle)
        finally:
            KERNEL.CloseHandle(handle)

else:

    def set_suspended(pid: int, suspended: bool) -> None:
        """Stop or continue a process; a process that is gone is left alone."""
        try:
            os.kill(pid, signal.SIGSTOP if suspended else signal.SIGCONT)
        except ProcessLookupError:
            return


def run_for(seconds: float) -> None:
    """Let the time of one step pass; below a millisecond a sleep is too coarse, so it spins."""
    if seconds >= 0.001:
        time.sleep(seconds)
        return
    end = time.perf_counter() + seconds
    while time.perf_counter() < end:
        pass


class Stepper:
    """Run processes in short steps and look at what they wrote only while they are suspended.

    A moment that lasts less than a millisecond in the worker cannot be met by watching its
    files and then killing it: by the time the watcher has read them the worker is past it.
    Suspended between steps, the worker cannot move while the files are read, so a kill decided
    from them lands in the state that was read. A call into the system that was under way when
    the worker was suspended still completes; nothing after it runs.

    Leaving the block resumes whatever is still suspended.
    """

    def __init__(self, pids: Sequence[int]) -> None:
        self.pids = list(pids)
        self.held = False
        self.steps = 0

    def __enter__(self) -> Stepper:
        return self

    def __exit__(
        self,
        kind: type[BaseException] | None,
        error: BaseException | None,
        trace: TracebackType | None,
    ) -> None:
        self.release()

    def hold(self) -> None:
        """Suspend the processes, once however often it is asked."""
        if not self.held:
            for pid in self.pids:
                set_suspended(pid, True)
            self.held = True

    def release(self) -> None:
        """Resume the processes if this suspended them."""
        if self.held:
            for pid in self.pids:
                set_suspended(pid, False)
            self.held = False

    def run_until(self, arrived: Callable[[], bool], seconds: float, step: float) -> bool:
        """Run the processes a step at a time until a condition holds.

        Args:
            arrived: Read-only check of what the processes wrote, called while they are suspended.
            seconds: How long to keep stepping.
            step: How long the processes run between two checks, in seconds.

        Returns:
            True with the processes still suspended in the state `arrived` saw; False, with them
            running, when the time passed first.
        """
        deadline = time.monotonic() + seconds
        while True:
            self.hold()
            if arrived():
                return True
            self.release()
            if time.monotonic() > deadline:
                return False
            self.steps += 1
            run_for(step)


def wait_for(condition: Callable[[], bool], seconds: float, interval: float = 0.001) -> bool:
    """Poll until a condition holds; whether it did within a time.

    Args:
        condition: Read-only check, called often.
        seconds: How long to wait.
        interval: Seconds between checks.
    """
    deadline = time.monotonic() + seconds
    while not condition():
        if time.monotonic() > deadline:
            return False
        time.sleep(interval)
    return True


def wait_until(condition: Callable[[], bool], seconds: float, what: str) -> None:
    """Poll until a condition holds; fail the case when it does not within a time."""
    require(wait_for(condition, seconds), f"{what} did not happen within {seconds} s")


def descendants(rows: Sequence[ProcessRow], pid: int) -> set[int]:
    """Return every process below `pid` in a process table, so a leftover helper is visible."""
    children: dict[int, list[int]] = {}
    for row in rows:
        children.setdefault(row.parent, []).append(row.pid)
    found: set[int] = set()
    pending = [pid]
    while pending:
        for child in children.get(pending.pop(), []):
            if child not in found:
                found.add(child)
                pending.append(child)
    return found


def lineage(rows: Sequence[ProcessRow], ancestor: int, pid: int) -> set[int]:
    """Return a process and the processes between it and an ancestor that started it.

    Args:
        rows: A process table.
        ancestor: The process the chain must lead up to; it is not part of the result.
        pid: The process the chain starts at.

    Returns:
        The chain, or nothing when `pid` does not descend from `ancestor`.
    """
    parents = {row.pid: row.parent for row in rows}
    found: set[int] = set()
    while pid in parents and pid != ancestor and pid not in found:
        found.add(pid)
        pid = parents[pid]
    return found if pid == ancestor else set()


def workers_gone(app: Path, workspace: Path, seconds: float) -> bool:
    """Whether no installed worker serves the workspace any more, within a time."""
    return wait_for(lambda: not native_workers(app, workspace), seconds, 0.2)
