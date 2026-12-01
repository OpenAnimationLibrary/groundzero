"""Bounded NDJSON client for acceptance tests of the native automation worker."""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import tempfile
import time
from collections.abc import Callable, Generator
from contextlib import contextmanager
from pathlib import Path
from queue import Empty, Queue
from threading import Thread
from typing import Any, BinaryIO, ClassVar

import mcp_processes
from mcp_platform_areas import skip_declared_refusal
from mcp_shared_guard import SharedGuard

MAX_RESPONSE_BYTES = 16 * 1024 * 1024
SDK_CLIENT = "native-client.mjs"
DESCRIBE_BATCH = 16
# What `overlap` adds to a call's time for a request that the worker holds on purpose.
OVERLAP_HOLD_SECONDS = 30.0
FULL_GRANTS = "inspect,draft,file,job"
# A folder of the system that holds a `hosts` file: outside every root a worker is given.
SYSTEM_FOLDER = (
    Path(os.environ["SystemRoot"]) / "System32" / "drivers" / "etc"
    if os.name == "nt"
    else Path("/etc")
)
FULL_AUTHORITY = ("--grants", FULL_GRANTS, "--domains", "all")
KEEPS_REVISION = {"none", "reads", "opens_read_only"}
FIXTURE_FOLDER = "mcp-fixtures"
TYPES: dict[str, tuple[type, ...]] = {
    "object": (dict,),
    "array": (list,),
    "string": (str,),
    "boolean": (bool,),
    "null": (type(None),),
    "number": (int, float),
    "integer": (int, float),
}


def short_scratch(chosen: Path | None = None) -> Path:
    """The folder a recording run keeps its worker's files in, made when it is missing.

    The worker's socket paths have a length limit, so the folder is the one given or, when none
    is, a short one in the system's temporary folder (/tmp where there is one). It is returned
    canonical, as the worker compares canonical paths and /tmp is a link on macOS.

    Args:
        chosen: A folder the caller asked for, or None for the default.

    Returns:
        The folder, resolved and existing.
    """
    if chosen is None:
        short = Path("/tmp")
        chosen = (short if short.is_dir() else Path(tempfile.gettempdir())) / "gzq"
    folder = chosen.resolve()
    folder.mkdir(parents=True, exist_ok=True)
    return folder


def fixture_program(executable: Path, name: str, fixtures: Path | None = None) -> Path:
    """The test-only program `name`, built outside the application.

    The build puts mcp_ffprobe_fixture and mcp_fake_rhubarb in an `mcp-fixtures` folder at the
    root of the build tree, a folder above the application on every platform, and never in the
    application, so a copy of the application carries none of them. An installed application has
    no such folder above it, so a run against one names the build's folder.

    Args:
        executable: The application executable the tests run.
        name: The program's name, without the `.exe` Windows adds.
        fixtures: The folder that holds the programs, when the application is not in the build.

    Returns:
        The program in `fixtures`, or in the nearest `mcp-fixtures` folder above the executable.

    Raises:
        FileNotFoundError: `fixtures`, or no such folder above the executable, lacks the program.
    """
    file = f"{name}.exe" if os.name == "nt" else name
    if fixtures is not None:
        if not (fixtures / file).is_file():
            raise FileNotFoundError(
                f"{file} is not in the fixtures folder {fixtures}. "
                "Fix: name the mcp-fixtures folder of a build that built the test programs."
            )
        return fixtures / file
    start = Path(os.path.abspath(executable))
    for folder in start.parents:
        candidate = folder / FIXTURE_FOLDER / file
        if candidate.is_file():
            return candidate
    raise FileNotFoundError(
        f"{file} is not in an {FIXTURE_FOLDER} folder above {start}. "
        "Fix: build the OpenToonz target, which builds the test programs outside the application."
    )


class SchemaViolation(AssertionError):
    """A value outside a published schema, with the path of the first offending field."""


def _has_type(value: Any, kind: str) -> bool:
    if kind in ("number", "integer") and isinstance(value, bool):
        return False
    if not isinstance(value, TYPES[kind]):
        return False
    return kind != "integer" or float(value).is_integer()


def _check_choices(value: Any, schema: dict[str, Any], path: str) -> None:
    if "type" in schema and not _has_type(value, schema["type"]):
        raise SchemaViolation(f"{path}: expected type {schema['type']}")
    if "enum" in schema and value not in schema["enum"]:
        raise SchemaViolation(f"{path}: {value!r} is not in the enumeration")
    if "const" in schema and value != schema["const"]:
        raise SchemaViolation(f"{path}: {value!r} is not the constant {schema['const']!r}")


def _check_object(value: dict[str, Any], schema: dict[str, Any], path: str) -> None:
    properties = schema.get("properties", {})
    for key in schema.get("required", []):
        if key not in value:
            raise SchemaViolation(f"{path}: missing field {key}")
    for key, item in value.items():
        if key in properties:
            check_schema(item, properties[key], f"{path}.{key}")
        elif schema.get("additionalProperties") is False:
            raise SchemaViolation(f"{path}: unknown field {key}")


def _check_array(value: list[Any], schema: dict[str, Any], path: str) -> None:
    if not schema.get("minItems", 0) <= len(value) <= schema.get("maxItems", len(value)):
        raise SchemaViolation(f"{path}: {len(value)} items is outside the bounds")
    for index, item in enumerate(value):
        if "items" in schema:
            check_schema(item, schema["items"], f"{path}[{index}]")


def _check_scalar(value: Any, schema: dict[str, Any], path: str) -> None:
    if isinstance(value, str):
        if not schema.get("minLength", 0) <= len(value) <= schema.get("maxLength", len(value)):
            raise SchemaViolation(f"{path}: string length {len(value)} is outside the bounds")
        if "pattern" in schema and not re.fullmatch(schema["pattern"], value):
            raise SchemaViolation(f"{path}: string does not match {schema['pattern']}")
    elif isinstance(value, int | float) and not isinstance(value, bool):
        if not schema.get("minimum", value) <= value <= schema.get("maximum", value):
            raise SchemaViolation(f"{path}: {value} is outside the bounds")


def check_schema(value: Any, schema: dict[str, Any], path: str = "result") -> None:
    """Require a value to satisfy a schema in the worker's dialect.

    Args:
        value: Decoded JSON.
        schema: A schema using only the keywords the worker publishes.
        path: Where the value sits, for the message.
    Raises:
        SchemaViolation: Naming the first field outside the schema.
    """
    if "oneOf" in schema:
        matches = 0
        for branch in schema["oneOf"]:
            try:
                check_schema(value, branch, path)
                matches += 1
            except SchemaViolation:
                pass
        if matches != 1:
            raise SchemaViolation(f"{path}: matches {matches} of the oneOf shapes, not exactly one")
    _check_choices(value, schema, path)
    if isinstance(value, dict):
        _check_object(value, schema, path)
    elif isinstance(value, list):
        _check_array(value, schema, path)
    else:
        _check_scalar(value, schema, path)


def check_revision_effect(
    tool: dict[str, Any], params: dict[str, Any], result: dict[str, Any]
) -> None:
    """Require a tool declared not to write its document to keep the expected revision."""
    document = tool.get("effects", {}).get("document")
    expected = params.get("expected_revision")
    if expected is None or document not in KEEPS_REVISION or "revision" not in result:
        return
    if result["revision"] != expected:
        raise AssertionError(
            f"{tool['name']} declares document {document!r} but moved the revision "
            f"from {expected} to {result['revision']}"
        )


def require_declared_error(tool: dict[str, Any], code: Any, message: str = "") -> None:
    """Require a raw worker's error code to be one the tool declares.

    Raises:
        AssertionError: Naming the code, the worker's message and where to declare the code.
    """
    if code not in tool["errors"]:
        raise AssertionError(
            f"{tool['name']} returned undeclared error code {code!r} ({message[:600]}): add it "
            "to the tool's row in toolDeclarations (automation_effects.cpp)"
        )


def _request(worker: Worker, method: str, params: dict[str, Any]) -> dict[str, Any]:
    payload = json.dumps({"id": "declarations", "method": method, "params": params}).encode()
    response = worker.exchange(payload)
    if "result" not in response:
        raise AssertionError(f"{method} failed while reading declarations: {response}")
    return response["result"]


def _described(worker: Worker) -> list[dict[str, Any]]:
    catalog = joined_capabilities(
        lambda params: _request(worker, "automation.capabilities", params)
    )
    names = [tool["name"] for tool in catalog["tools"]]
    described = []
    for start in range(0, len(names), DESCRIBE_BATCH):
        batch = names[start : start + DESCRIBE_BATCH]
        described.extend(_request(worker, "tool.describe", {"names": batch})["tools"])
    return described


def joined_capabilities(fetch: Callable[[dict[str, Any]], dict[str, Any]]) -> dict[str, Any]:
    """Return automation.capabilities with every page of tool descriptors joined.

    The descriptors carry their declarations (effects, errors, output schema), which a
    default page leaves out.

    Args:
        fetch: Calls automation.capabilities with the given paging arguments and returns its
            result.
    """
    result = fetch({"limit": 64, "declarations": True})
    tools = list(result["tools"])
    page = result
    while page["next_offset"] is not None:
        page = fetch({"limit": 64, "offset": page["next_offset"], "declarations": True})
        tools.extend(page["tools"])
    return {**result, "tools": tools, "next_offset": None}


def joined_fx_catalog(
    fetch: Callable[[dict[str, Any]], dict[str, Any]], *, full: bool = False
) -> dict[str, Any]:
    """Return fx.catalog with every page of summaries joined, or with full entries.

    Without types the catalog is summaries, 64 a page. With `full` every type is then named,
    64 at a time, and its full entry (ports, authoring operations, parameter descriptors,
    profile rules) replaces its summary.

    Args:
        fetch: Calls fx.catalog with the given arguments and returns its result.
        full: Whether to return the full entry of every type.
    """
    page = fetch({})
    effects = list(page["effects"])
    while page["next_offset"] is not None:
        page = fetch({"offset": page["next_offset"]})
        effects.extend(page["effects"])
    if full:
        names = [entry["type"] for entry in effects]
        effects = []
        for start in range(0, len(names), 64):
            effects.extend(fetch({"types": names[start : start + 64]})["effects"])
    return {**page, "effects": effects, "next_offset": None}


def _await_exit(pids: list[int], seconds: float) -> None:
    """Wait for processes to end: Windows cannot remove a folder a process still has open."""
    deadline = time.monotonic() + seconds
    while any(mcp_processes.alive(pid) for pid in pids) and time.monotonic() < deadline:
        time.sleep(0.05)


class Worker:
    """Own one native process and retain its stderr for CI failure diagnosis.

    Every response is checked against the tool's published declarations: a result or error
    must match its outputSchema, and a raw worker's error code must be one of the tool's
    declared errors (through the SDK client the fixture checks the adapter's list).
    """

    declarations: ClassVar[dict[Path, dict[str, dict[str, Any]]]] = {}
    # Seconds a call waits for its answer; `patient` raises it for a block of slow calls.
    call_timeout: float = 30.0
    # Seconds a process may take to start before it can answer at all: the build digest, the
    # journal, the first event-loop pass and, through the SDK client, three Node processes.
    # On a machine at load 20 to 30 that took over 30 s; the first call and a close before
    # any answer get this on top of their own bound.
    startup_allowance: float = 30.0

    def __init__(
        self,
        executable: Path,
        workspace: Path,
        inputs: Path,
        log: Path,
        *,
        media_tools: Path | None = None,
        lipsync_tools: Path | None = None,
        shared_roots: dict[str, Path] | None = None,
        shared_write: tuple[str, ...] = (),
        test_arguments: tuple[str, ...] = (),
        grants: str = FULL_GRANTS,
        domains: str = "all",
    ) -> None:
        self.sequence = 0
        self.executable = executable
        self.log_path = log
        # The native worker ends itself within 3 s of its input ending; the adapter in front
        # of it signals after 4 s and kills 2 s later, so an SDK client gets longer.
        self.exit_deadline = 8 if executable.name == SDK_CLIENT else 5
        # Whether the process has answered a call, so it is past its start-up; and why its
        # answers no longer match the calls (a call that got none leaves its late answer
        # queued for the next).
        self.answered = False
        self.out_of_step = ""
        self.errors = log.open("wb")
        self.responses: Queue[bytes | Exception] = Queue()
        arguments = [
            str(executable),
            "--automation-worker",
            "--workspace",
            str(workspace),
            "--input-root",
            str(inputs),
            "--grants",
            grants,
            "--domains",
            domains,
        ]
        if media_tools is not None:
            arguments.extend(["--media-tools", str(media_tools)])
        if lipsync_tools is not None:
            arguments.extend(["--lipsync-tools", str(lipsync_tools)])
        for role, root in (shared_roots or {}).items():
            arguments.extend(["--shared-root", f"{role}={root}"])
        for role in shared_write:
            arguments.extend(["--shared-write", role])
        arguments.extend(test_arguments)
        self.guard = SharedGuard.from_arguments(arguments)
        self.process = subprocess.Popen(
            arguments,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=self.errors,
        )
        assert self.process.stdout is not None
        self.reader = Thread(target=self._read, args=(self.process.stdout,), daemon=True)
        self.reader.start()

    def _read(self, stream: BinaryIO) -> None:
        try:
            while True:
                line = stream.readline(MAX_RESPONSE_BYTES + 1)
                if not line:
                    raise EOFError("Native worker closed stdout")
                if len(line) > MAX_RESPONSE_BYTES:
                    raise ValueError("Native worker exceeded the response size bound")
                self.responses.put(line)
        except (OSError, ValueError, EOFError) as error:
            self.responses.put(error)

    @contextmanager
    def patient(self, seconds: float) -> Generator[None]:
        """Wait up to `seconds` for each call inside the block, for a step that is slow by
        nature (a drawing of 1,600 strokes filled, a 65,536-row inventory) on a busy machine."""
        held, self.call_timeout = self.call_timeout, seconds
        try:
            yield
        finally:
            self.call_timeout = held

    def exchange(self, payload: bytes, *, timeout: float = 30) -> dict[str, Any]:
        """Send one line and require one bounded JSON object within the deadline."""
        assert self.process.stdin is not None
        if self.out_of_step:
            raise RuntimeError(f"Worker answers are out of step with the calls: {self.out_of_step}")
        self._write(payload)
        if not self.answered:
            timeout += self.startup_allowance
        try:
            response = self.responses.get(timeout=timeout)
        except Empty as error:
            self.out_of_step = f"a call got no answer within {timeout}s"
            raise TimeoutError(
                f"Native worker did not respond within {timeout}s: {self._diagnostic_tail()}"
            ) from error
        if isinstance(response, Exception):
            raise RuntimeError(f"Worker transport failed: {response}; {self._diagnostic_tail()}")
        self.answered = True
        result = json.loads(response)
        if not isinstance(result, dict):
            raise AssertionError(f"Worker response must be an object: {result!r}")
        if ("result" in result) == ("error" in result):
            raise AssertionError(f"Worker response must contain exactly one outcome: {result!r}")
        return result

    def _write(self, payload: bytes) -> None:
        """Write one request line, reporting a worker that no longer reads its input as gone.

        A pipe whose reading end has closed refuses the write: POSIX raises BrokenPipeError,
        Windows an OSError with EINVAL. Either way the failure is the worker's exit, so it is
        raised as the transport failure a closed stdout gives, with the exit code and the log.
        """
        assert self.process.stdin is not None
        try:
            self.process.stdin.write(payload + b"\n")
            self.process.stdin.flush()
        except OSError as error:
            raise RuntimeError(
                "Worker transport failed: the native worker no longer reads its input "
                f"({self._exit_text()}; {error}); {self._diagnostic_tail()}"
            ) from error

    def _exit_text(self) -> str:
        """How the native process ended, waiting briefly for one that is still ending."""
        try:
            return f"exit code {self.process.wait(timeout=2)}"
        except subprocess.TimeoutExpired:
            return "the process is still running"

    def _diagnostic_tail(self) -> str:
        with self.log_path.open("rb") as log:
            log.seek(0, 2)
            log.seek(max(0, log.tell() - 4096))
            return log.read().decode("utf-8", errors="replace")

    def call(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        """Call a native operation and require its matching request identifier."""
        self.sequence += 1
        identifier = f"acceptance-{self.sequence}"
        payload = json.dumps({"id": identifier, "method": method, "params": params}).encode()
        tool = self._catalog().get(method)
        ticket = self.guard.before(method, tool) if self.guard else None
        response = self.exchange(payload, timeout=self.call_timeout)
        if response.get("id") != identifier:
            raise AssertionError(f"Worker returned an unrelated request id: {response!r}")
        if self.guard and ticket is not None:
            self.guard.after(ticket, tool, response)
        if tool is not None:
            self._check_declared(tool, response)
            if "result" in response:
                check_revision_effect(tool, params, response["result"])
        skip_declared_refusal(response, self._unavailable_areas)
        return response

    def _unavailable_areas(self) -> list[str]:
        """The areas this worker's build declares it lacks, from automation.capabilities."""
        return _request(self, "automation.capabilities", {}).get("unavailable_areas", [])

    def send(self, method: str, params: dict[str, Any]) -> str:
        """Write one request without waiting for its answer; returns its identifier.

        Use it only for a request the worker answers after later ones (a publication's copy
        runs on a thread of its own), with `overlap` or at the end of input.
        """
        assert self.process.stdin is not None
        if self.out_of_step:
            raise RuntimeError(f"Worker answers are out of step with the calls: {self.out_of_step}")
        self.sequence += 1
        identifier = f"acceptance-{self.sequence}"
        payload = json.dumps({"id": identifier, "method": method, "params": params}).encode()
        self._write(payload)
        return identifier

    def overlap(
        self, slow: tuple[str, dict[str, Any]], quick: list[tuple[str, dict[str, Any]]]
    ) -> list[tuple[str, float, dict[str, Any]]]:
        """Send `slow`, then each of `quick` without waiting, and read every answer.

        Returns (method, seconds since `slow` was sent, response) in the order the worker
        answered. A worker answers in the order of its requests unless a write finishes after
        its handler returned (a publication into an output root copies on a thread of its
        own); this call exists to observe that order and its timing. Each answer is checked
        against the tool's published declarations and a declared area's refusal skips the
        case, as `call` does; the shared-root guard is not run, since another request is meant
        to overlap the publication's own file work.
        """
        sent = time.monotonic()
        methods = {self.send(*slow): slow[0]}
        for method, params in quick:
            methods[self.send(method, params)] = method
        # The slow request is one that is held on purpose (ten seconds) and then finishes its
        # work; it gets that hold on top of the time of an ordinary call.
        timeout = (
            self.call_timeout
            + OVERLAP_HOLD_SECONDS
            + (0 if self.answered else self.startup_allowance)
        )
        deadline = sent + timeout
        answers: list[tuple[str, float, dict[str, Any]]] = []
        while methods:
            try:
                line = self.responses.get(timeout=max(0.1, deadline - time.monotonic()))
            except Empty as error:
                self.out_of_step = f"{len(methods)} calls got no answer within {timeout}s"
                raise TimeoutError(
                    f"Native worker did not answer within {timeout}s: {self._diagnostic_tail()}"
                ) from error
            if isinstance(line, Exception):
                raise RuntimeError(f"Worker transport failed: {line}; {self._diagnostic_tail()}")
            elapsed = time.monotonic() - sent
            response = json.loads(line)
            method = methods.pop(response.get("id"), None)
            if method is None:
                raise AssertionError(f"Worker returned an unrelated request id: {response!r}")
            self.answered = True
            tool = self._catalog().get(method)
            if tool is not None:
                self._check_declared(tool, response)
            answers.append((method, elapsed, response))
        # As `call` does, once every answer is read: a refusal of an area the build declares
        # it lacks (output roots on Windows) skips the case instead of failing its timing.
        for _method, _elapsed, response in answers:
            skip_declared_refusal(response, self._unavailable_areas)
        return answers

    def knows(self, method: str) -> bool:
        """Whether the executable publishes a tool of this name."""
        return method in self._catalog()

    def descendants(self) -> list[int]:
        """The started process and every process under it, parents first."""
        return mcp_processes.tree(mcp_processes.table(), self.process.pid)

    def _check_declared(self, tool: dict[str, Any], response: dict[str, Any]) -> None:
        method = tool["name"]
        if "error" in response:
            content = {"error": response["error"]}
            error = response["error"]
            require_declared_error(tool, error.get("code"), str(error.get("message", "")))
        else:
            content = {key: value for key, value in response["result"].items() if key != "image"}
        if "outputSchema" in tool:
            try:
                check_schema(content, tool["outputSchema"])
            except SchemaViolation as error:
                raise SchemaViolation(f"{method} broke its outputSchema: {error}") from None
        details = response["error"]["details"] if "error" in response else content
        if "rollback" in details:
            raise AssertionError(f"{method} claims a rollback, which no tool declares")

    def _catalog(self) -> dict[str, dict[str, Any]]:
        """Read every tool's published declaration once per executable from a private worker.

        The names come from the capabilities and the declarations from tool.describe, so
        through the SDK client the error lists include the adapter's own codes.
        """
        if self.executable not in Worker.declarations:
            with tempfile.TemporaryDirectory(prefix="declarations-") as directory:
                root = Path(directory).resolve(strict=True)
                (root / "workspace").mkdir()
                (root / "inputs").mkdir()
                probe = Worker(self.executable, root / "workspace", root / "inputs", root / "log")
                try:
                    tools = _described(probe)
                finally:
                    under = probe.descendants() if os.name == "nt" else []
                    probe.close()
                    _await_exit(under, 10)
            Worker.declarations[self.executable] = {tool["name"]: tool for tool in tools}
        return Worker.declarations[self.executable]

    def _record_stalled_exit(self) -> None:
        """Save a stack sample of every process under a worker that did not exit.

        Through the SDK client the started process is the client, so the adapter, its
        supervisor and the native worker under them are sampled too.
        """
        sampler = shutil.which("sample")
        if sampler is None:
            # The shard runner counts these files; without a sampler the file says so.
            report = self.log_path.with_suffix(".stalled-exit.txt")
            report.write_text(f"process {self.process.pid} missed its exit deadline; no sampler\n")
            return
        for pid in self.descendants():
            suffix = "" if pid == self.process.pid else f".{pid}"
            report = self.log_path.with_suffix(f".stalled-exit{suffix}.txt")
            subprocess.run(
                [sampler, str(pid), "2", "-file", str(report)],
                capture_output=True,
                check=False,
                timeout=30,
            )

    def close(self) -> None:
        """Close the transport and reap the original native process.

        The exit deadline runs from the end of input once the process has started; a process
        that has not answered yet may still be starting, so it first gets the start-up
        allowance.
        """
        if self.process.stdin is not None:
            try:
                self.process.stdin.close()
            except OSError:
                # Closing flushes what is still buffered, which a worker that already exited
                # refuses (BrokenPipeError; EINVAL on Windows). The pipe is closed all the
                # same; the exit is judged below and by the call that met it first.
                pass
        deadline = self.exit_deadline + (0 if self.answered else self.startup_allowance)
        try:
            self.process.wait(timeout=deadline)
        except subprocess.TimeoutExpired:
            self._record_stalled_exit()
            self.process.kill()
            self.process.wait(timeout=5)
        self.reader.join(timeout=5)
        if self.process.stdout is not None:
            self.process.stdout.close()
        self.errors.close()
