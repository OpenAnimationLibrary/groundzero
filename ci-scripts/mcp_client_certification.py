"""Certify an installed GroundZero with Claude Code, by hand, and keep the evidence (brief item 8).

Usage:
  mcp_client_certification.py --archive GroundZero-<version>-<platform>.zip --output DIR
      [--config isolated|mine] [--claude PATH] [--keep]
  mcp_client_certification.py --checklist

A person runs this at the Phase 2 close, on the archive the release workflow made, on a desktop
with the real Claude Code CLI installed and signed in. It refuses to run in CI (CI or
GITHUB_ACTIONS set) and without a terminal. Nothing is sent anywhere by this script: it starts
the installed editor and adapter, and the local `claude` program, which talks to its service
as it always does for a prompt.

The steps run in this order and stop at the first that fails (later ones are recorded as
skipped). Each is recorded in DIR/evidence.json as it ends:

  install             the archive's checksum matches; it unpacks (the install suite's unpacking)
                      into a temporary folder; the application, adapter and Node.js are there
  connect_line        the installed editor starts with a temporary home folder; the person opens
                      Windows > Live Automation, chooses Edit, presses Connect, presses "Copy for
                      Claude Code" and pastes the line here
  line_matches        the pasted line is `claude mcp add --scope user groundzero-live -- ...`
                      and names this installation's Node.js, adapter and editor, and nothing else
  mcp_add             the pasted line is run word for word
  claude_version      `claude --version`, recorded exactly as printed
  mcp_list            `claude mcp list` shows the server connected
  live_edit           `claude -p` with a fixed prompt makes one edit through the live tools
  live_confirm        the person confirms the editor shows it, then a second prompt reads it
                      back through live.inspect
  headless_edit       the editor is closed; `doctor` of the installed adapter prints the
                      headless line, which is checked and run; `claude -p` makes a worker edit
                      and reads it back

Where Claude Code's configuration goes (--config):
  isolated (default)  CLAUDE_CONFIG_DIR and HOME are temporary folders, so the lines are run
                      with `--scope user` into a configuration that is deleted at the end and
                      the person's own is never touched (the script checks that the server is
                      not in ~/.claude.json). That configuration has no login: set
                      ANTHROPIC_API_KEY or CLAUDE_CODE_OAUTH_TOKEN (from `claude setup-token`).
  mine                the lines are run into the person's own user configuration, after they
                      type "yes", and removed at the end. A server of the same name stops it.

Every prompt runs with no built-in tools (`--tools ""`) and only the server's tools allowed, so
the edit can only have been made through the server. The evidence is the tool calls Claude Code
reports, the reply's sentinel line, the person's confirmation and the read-back.
"""

from __future__ import annotations

import argparse
import json
import os
import platform
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
import traceback
from collections.abc import Callable
from dataclasses import dataclass, field
from datetime import UTC, datetime
from pathlib import Path
from typing import Any

from mcp_install_cases import (
    STATE_FILE,
    CaseFailure,
    adapter,
    editor_program,
    environment,
    installed_template_id,
    live_sessions,
    log_tail,
    node_program,
    remove,
    require,
    run_doctor,
    stop,
    stuff_is_ready,
    unpack,
    user_root,
)
from mcp_release_package import sha256_file

EVIDENCE_SCHEMA = 1
LIVE_SERVER = "groundzero-live"
HEADLESS_SERVER = "groundzero"
HEAD = ("claude", "mcp", "add", "--scope", "user")
CLAUDE_TIMEOUT = 900
SHORT_TIMEOUT = 120
BUDGET_USD = "2"
OUTPUT_TAIL = 4000
CLAUDE_LOCATIONS = (
    "~/.claude/local/claude",
    "~/.local/bin/claude",
    "/opt/homebrew/bin/claude",
    "/usr/local/bin/claude",
)
TOKEN_VARIABLES = ("ANTHROPIC_API_KEY", "CLAUDE_CODE_OAUTH_TOKEN")
LIVE_OBJECT = "GZ-CERT-LIVE"
LIVE_PROMPT = (
    f"Use only the {LIVE_SERVER} MCP server, which is attached to a running GroundZero editor. "
    "Step 1: call live.inspect and note how many stage objects the scene has. "
    f"Step 2: create exactly one new stage object named {LIVE_OBJECT} with live.object.create "
    "(a pegbar), passing the fingerprint from step 1. "
    f"Step 3: call live.inspect again and check that {LIVE_OBJECT} is listed. "
    "Reply with one line only: CERT-LIVE-OK <objects before> <objects after>, or "
    "CERT-LIVE-FAIL <reason>."
)
READBACK_PROMPT = (
    f"Use only the {LIVE_SERVER} MCP server. Call live.inspect and list the names of the "
    "scene's stage objects. Reply with one line only: CERT-READBACK <names separated by commas>."
)
HEADLESS_COLUMN = "GZ-CERT-HEADLESS"
HEADLESS_PROMPT = (
    f"Use only the {HEADLESS_SERVER} MCP server. Step 1: create a new 320x180 scene with "
    f"scene.create. Step 2: add one column named {HEADLESS_COLUMN} with column.create. "
    "Step 3: read the scene back with scene.summary and check the column is listed. "
    "Reply with one line only: CERT-HEADLESS-OK <the column's name as the summary shows it>, "
    "or CERT-HEADLESS-FAIL <reason>."
)
CHECKLIST = f"""Claude Code certification of the installed GroundZero: what you do, what is kept

 1. Start from a release archive (GroundZero-<version>-<platform>.zip with its .sha256). The
    script unpacks it into a temporary folder; nothing is installed on your computer.
 2. The installed editor opens. In it: Windows > Live Automation, mode Edit, press Connect.
 3. Press "Copy for Claude Code" and paste the line into this terminal. The script checks that
    it names this installation's Node.js, adapter and editor, then runs it (claude mcp add).
 4. The script records `claude --version` and `claude mcp list` (the server must be connected).
 5. A fixed prompt (claude -p) makes one edit through the live tools: a new stage object named
    {LIVE_OBJECT}. You confirm the editor shows it (the object and a History step "Live
    Automation: ..."), and a second prompt reads it back through live.inspect.
 6. The editor is closed. `doctor` of the installed adapter prints the headless line, which is
    checked and run; a prompt creates a scene and a column through the worker and reads them
    back.
 7. Everything is recorded in the output folder's evidence.json: versions, the lines, each
    command's output, the tool calls Claude Code reported, your answers.

Where Claude Code's configuration goes: --config isolated (default) uses a temporary one and
needs ANTHROPIC_API_KEY or CLAUDE_CODE_OAUTH_TOKEN in the environment; --config mine adds the
server to your own configuration after you type "yes" and removes it at the end.
"""


class Refusal(RuntimeError):
    """The run must not start; the message says why and what to change."""


class Prompter:
    """The person at the terminal: what they are told and what they answer."""

    def say(self, text: str) -> None:
        """Show a line to the person.

        Args:
            text: What to show.
        """
        print(text, flush=True)

    def ask(self, prompt: str) -> str:
        """Return one line the person types.

        Args:
            prompt: What to show before they type.
        """
        return input(prompt)

    def confirm(self, question: str) -> bool:
        """Return whether the person answers yes.

        Args:
            question: A yes or no question.
        """
        return self.ask(f"{question} [y/n] ").strip().lower() in {"y", "yes"}


@dataclass
class Session:
    """What the steps share: the archive, the installation, the editor, Claude Code."""

    archive: Path
    work: Path
    home: Path
    config: str
    claude: Path
    claude_env: dict[str, str]
    config_dir: Path
    prompter: Prompter
    app: Path | None = None
    editor: subprocess.Popen[bytes] | None = None
    pasted: str = ""
    added: list[str] = field(default_factory=list)

    @property
    def installed(self) -> Path:
        """The installed application, once the install step has run."""
        require(self.app is not None, "the install step has not run")
        assert self.app is not None
        return self.app


@dataclass(frozen=True)
class Reply:
    """What one `claude -p` run reported.

    Attributes:
        text: The reply's text.
        is_error: Whether Claude Code marked the run as an error.
        tool_calls: The names of the tools it called, in order.
        tool_errors: How many tool results were errors.
    """

    text: str
    is_error: bool
    tool_calls: tuple[str, ...]
    tool_errors: int


# --- the line the editor shows ----------------------------------------------------------------


def split_words(line: str, windows: bool) -> list[str]:
    """Split a setup line into the words a shell would give a program.

    The editor and doctor quote a word only when it needs it: POSIX single quotes, or double
    quotes with \\" for a quote on Windows.

    Args:
        line: The pasted line.
        windows: Whether the line follows the Windows quoting.

    Raises:
        CaseFailure: When a quote is not closed.
    """
    if windows:
        return split_windows_words(line)
    try:
        return shlex.split(line)
    except ValueError as error:
        raise CaseFailure(f"the line has an unclosed quote: {error}") from error


def split_windows_words(line: str) -> list[str]:
    """Split a line quoted the Windows way: "..." around a word, \\" for a quote inside.

    Args:
        line: The pasted line.
    """
    words: list[str] = []
    current: list[str] = []
    quoted = started = False
    index = 0
    while index < len(line):
        character = line[index]
        if quoted and line.startswith('\\"', index):
            current.append('"')
            index += 1
        elif character == '"':
            quoted, started = not quoted, True
        elif character.isspace() and not quoted:
            if started:
                words.append("".join(current))
            current, started = [], False
        else:
            current.append(character)
            started = True
        index += 1
    require(not quoted, "the line has an unclosed quote")
    if started:
        words.append("".join(current))
    return words


def same_path(first: str, second: Path) -> bool:
    """Return whether two paths name the same file, links and case rules applied."""
    return os.path.normcase(os.path.realpath(first)) == os.path.normcase(os.path.realpath(second))


def command_problems(command: list[str], app: Path, live: bool) -> list[str]:
    """Return how the command after `--` differs from this installation's server.

    Args:
        command: The words after `--`: Node.js, the adapter's cli.js, then the options.
        app: The installed application.
        live: Whether the line is the live one (`--executable EDITOR --live-discover`).
    """
    wanted = 5 if live else 2
    problems = []
    if len(command) != wanted:
        problems.append(f"expected {wanted} words after --, found {len(command)}: {command}")
    if command[:1] and not same_path(command[0], node_program(app)):
        problems.append(f"{command[0]} is not the installed Node.js {node_program(app)}")
    cli = adapter(app) / "dist" / "cli.js"
    if command[1:2] and not same_path(command[1], cli):
        problems.append(f"{command[1]} is not the installed adapter {cli}")
    if live and len(command) == wanted:
        editor_ok = command[2] == "--executable" and (
            same_path(command[3], editor_program(app)) or same_path(command[3], app)
        )
        if not editor_ok:
            problems.append(f"{command[2:4]} does not name the installed editor")
        if command[4] != "--live-discover":
            problems.append(f"the last word is {command[4]}, not --live-discover")
    return problems


def line_problems(words: list[str], app: Path, server: str, live: bool) -> list[str]:
    """Return every way a setup line differs from what this installation prints.

    Args:
        words: The line, split.
        app: The installed application.
        server: The name the line gives the server.
        live: Whether it is the live line.
    """
    head = [*HEAD, server, "--"]
    problems = []
    if words[: len(head)] != head:
        problems.append(f"it should start with `{' '.join(head)}`, not {words[: len(head)]}")
    return problems + command_problems(words[len(head) :], app, live)


def find_line(output: str, server: str) -> str:
    """Return the `claude mcp add` line for a server that doctor printed.

    Args:
        output: doctor's output.
        server: The server's name.
    """
    prefix = " ".join([*HEAD, server, "--"])
    lines = [raw.strip() for raw in output.splitlines() if raw.strip().startswith(prefix)]
    require(lines, f"doctor printed no line that starts with `{prefix}`:\n{output[-2000:]}")
    return lines[0]


# --- Claude Code's output ---------------------------------------------------------------------


def content_blocks(event: dict[str, Any]) -> list[dict[str, Any]]:
    """Return the content blocks of a stream event's message, or none."""
    message = event.get("message")
    content = message.get("content") if isinstance(message, dict) else None
    return (
        [block for block in content if isinstance(block, dict)] if isinstance(content, list) else []
    )


def parse_stream(output: str) -> Reply:
    """Read `claude -p --output-format stream-json --verbose` output.

    Args:
        output: The program's standard output.

    Raises:
        CaseFailure: When it holds no final result.
    """
    calls: list[str] = []
    errors = 0
    result: dict[str, Any] | None = None
    for raw in output.splitlines():
        try:
            event = json.loads(raw)
        except ValueError:
            continue
        if not isinstance(event, dict):
            continue
        if event.get("type") == "result":
            result = event
        for block in content_blocks(event):
            if block.get("type") == "tool_use":
                calls.append(str(block.get("name", "")))
            elif block.get("type") == "tool_result" and block.get("is_error"):
                errors += 1
    require(result is not None, f"Claude Code reported no result:\n{output[-2000:]}")
    assert result is not None
    return Reply(str(result.get("result", "")), bool(result.get("is_error")), tuple(calls), errors)


def tool_called(reply: Reply, tool: str) -> bool:
    """Return whether a reply called a tool of an MCP server (dots in names become `_`).

    Args:
        reply: A parsed run.
        tool: The MCP tool name, such as live.inspect.
    """
    wanted = tool.replace(".", "_")
    return any(call.replace(".", "_").endswith(f"__{wanted}") for call in reply.tool_calls)


def sentinel(reply: Reply, prefix: str) -> str:
    """Return the reply's last line that starts with a sentinel, requiring that it exists.

    Args:
        reply: A parsed run.
        prefix: The sentinel, such as CERT-LIVE-OK.
    """
    lines = [line.strip() for line in reply.text.splitlines() if line.strip().startswith(prefix)]
    failed = [line for line in reply.text.splitlines() if "-FAIL" in line]
    require(not reply.is_error, f"Claude Code marked the run as an error: {reply.text[-1500:]}")
    require(
        lines, f"the reply has no {prefix} line (a -FAIL line: {failed}):\n{reply.text[-1500:]}"
    )
    return lines[-1]


def server_connected(output: str, server: str) -> tuple[bool, str]:
    """Return whether `claude mcp list` shows a server connected, and its line.

    Args:
        output: The command's output.
        server: The server's name.
    """
    for line in output.splitlines():
        if line.strip().startswith(f"{server}:"):
            return "Connected" in line.rsplit(" - ", 1)[-1], line.strip()
    return False, ""


# --- running Claude Code ----------------------------------------------------------------------


def run_claude(
    session: Session, arguments: list[str], timeout: int = SHORT_TIMEOUT
) -> subprocess.CompletedProcess[str]:
    """Run the claude program with the session's environment, no input and a time limit.

    Args:
        session: The run.
        arguments: What follows `claude`.
        timeout: Seconds to wait.
    """
    return subprocess.run(
        [str(session.claude), *arguments],
        env=session.claude_env,
        stdin=subprocess.DEVNULL,
        capture_output=True,
        text=True,
        timeout=timeout,
        check=False,
    )


def summary(done: subprocess.CompletedProcess[str]) -> dict[str, Any]:
    """Return what the evidence keeps of a finished command."""
    return {
        "arguments": done.args[1:] if isinstance(done.args, list) else done.args,
        "returncode": done.returncode,
        "stdout": done.stdout[-OUTPUT_TAIL:],
        "stderr": done.stderr[-OUTPUT_TAIL:],
    }


def prompt_arguments(prompt: str, server: str) -> list[str]:
    """Return the arguments of one `claude -p` run: no built-in tools, only the server's.

    The variadic options come last so they cannot take another option's value.

    Args:
        prompt: The fixed prompt.
        server: The MCP server whose tools are allowed.
    """
    return [
        "-p",
        prompt,
        "--output-format",
        "stream-json",
        "--verbose",
        "--max-budget-usd",
        BUDGET_USD,
        "--no-session-persistence",
        "--permission-prompts",
        "none",
        "--tools",
        "",
        "--allowedTools",
        f"mcp__{server}",
    ]


def run_prompt(session: Session, prompt: str, server: str) -> tuple[Reply, dict[str, Any]]:
    """Run one prompt and return its parsed reply and the evidence of the run.

    Args:
        session: The run.
        prompt: The fixed prompt.
        server: The MCP server whose tools are allowed.
    """
    done = run_claude(session, prompt_arguments(prompt, server), CLAUDE_TIMEOUT)
    require(done.returncode == 0, f"claude -p exited {done.returncode}: {done.stderr[-1500:]}")
    reply = parse_stream(done.stdout)
    shown = {"text": reply.text, "tool_calls": list(reply.tool_calls)}
    return reply, {**shown, "tool_errors": reply.tool_errors, "returncode": done.returncode}


def add_server(session: Session, line: str, server: str) -> dict[str, Any]:
    """Run a setup line word for word and check where Claude Code put the server.

    Args:
        session: The run.
        line: The line, already checked against the installation.
        server: The name it gives the server.
    """
    words = split_words(line, sys.platform == "win32")
    before = own_mentions(server)
    if session.config == "mine":
        known = run_claude(session, ["mcp", "get", server])
        require(known.returncode != 0, f"your configuration already has a server {server!r}")
    done = run_claude(session, words[1:])
    require(done.returncode == 0, f"claude mcp add exited {done.returncode}: {done.stderr}")
    session.added.append(server)
    found: dict[str, Any] = {"command": summary(done)}
    if session.config == "isolated":
        saved = session.config_dir / ".claude.json"
        require(
            saved.is_file() and server in saved.read_text(encoding="utf-8"),
            f"Claude Code did not write the server to {saved}: it ignored CLAUDE_CONFIG_DIR, "
            f"so your own configuration may hold it. Remove it with `claude mcp remove "
            f"--scope user {server}`",
        )
        require(own_mentions(server) == before, "your own configuration changed: isolation failed")
        found["written_to_temporary_configuration"] = True
    return found


def own_mentions(server: str) -> int:
    """Return how often the person's own ~/.claude.json names a server as a key.

    Args:
        server: The server's name.
    """
    own = Path.home() / ".claude.json"
    if not own.is_file():
        return 0
    return own.read_text(encoding="utf-8", errors="replace").count(f'"{server}"')


def wait_connected(session: Session, server: str) -> dict[str, Any]:
    """Run `claude mcp list` until a server shows connected, up to three times.

    Args:
        session: The run.
        server: The server's name.
    """
    tries: list[dict[str, Any]] = []
    for attempt in range(3):
        done = run_claude(session, ["mcp", "list"], 180)
        connected, line = server_connected(done.stdout, server)
        tries.append({**summary(done), "line": line})
        if connected:
            return {"line": line, "attempts": attempt + 1, "runs": tries}
        time.sleep(3)
    raise CaseFailure(f"claude mcp list never showed {server} connected: {tries[-1]}")


# --- the steps --------------------------------------------------------------------------------


def step_install(session: Session) -> dict[str, Any]:
    """Check the archive's checksum, unpack it, and find the application's parts."""
    archive = session.archive
    recorded = archive.with_name(archive.name + ".sha256").read_text(encoding="ascii")
    digest = sha256_file(archive)
    require(recorded == f"{digest}  {archive.name}\n", "the .sha256 file does not match")
    app = unpack(archive, session.work / "install")
    session.app = app
    release = json.loads((adapter(app) / "release.json").read_text(encoding="utf-8"))
    parts = (node_program(app), adapter(app) / "dist" / "cli.js", editor_program(app))
    missing = [str(part) for part in parts if not part.is_file()]
    require(not missing, f"the archive lacks {missing}")
    return {"archive_sha256": digest, "release": release}


def start_editor(session: Session) -> subprocess.Popen[bytes]:
    """Start the installed editor with the temporary home and wait until its stuff is ready."""
    log = session.work / "editor.log"
    with log.open("wb") as stream:
        process = subprocess.Popen(
            [str(editor_program(session.installed))],
            env=environment(session.home),
            stdout=stream,
            stderr=subprocess.STDOUT,
            start_new_session=sys.platform != "win32",
        )
    session.editor = process
    state = user_root(session.home) / "stuff" / STATE_FILE
    template = installed_template_id(session.installed)
    deadline = time.monotonic() + 120
    while not stuff_is_ready(state, template):
        require(process.poll() is None, f"the editor exited {process.returncode}:\n{log_tail(log)}")
        require(time.monotonic() < deadline, f"no stuff in 120 s:\n{log_tail(log)}")
        time.sleep(0.5)
    return process


def step_connect_line(session: Session) -> dict[str, Any]:
    """Start the editor and take the line the person copies from the Live Automation panel."""
    process = start_editor(session)
    say = session.prompter.say
    say("\nThe installed editor is open. In it:")
    say("  1. Windows > Live Automation")
    say("  2. choose the mode Edit")
    say("  3. press Connect")
    say('  4. press "Copy for Claude Code"')
    pasted = session.prompter.ask("Paste the line here and press Return:\n").strip()
    require(pasted, "no line was pasted")
    session.pasted = pasted
    sessions = live_sessions(process.pid)
    require(
        sys.platform == "win32" or sessions,
        "the editor shows no live session: was Connect pressed?",
    )
    return {"line": pasted, "editor_pid": process.pid, "session_files": sessions}


def step_line_matches(session: Session) -> dict[str, Any]:
    """Require the pasted line to name this installation's server and nothing else."""
    words = split_words(session.pasted, sys.platform == "win32")
    problems = line_problems(words, session.installed, LIVE_SERVER, live=True)
    require(not problems, "the copied line is not this installation's: " + "; ".join(problems))
    return {"words": words}


def step_mcp_add(session: Session) -> dict[str, Any]:
    """Run the copied line, after the person agrees where it goes."""
    if session.config == "mine":
        session.prompter.say(
            f"\nThis adds the servers {LIVE_SERVER} and {HEADLESS_SERVER} to YOUR Claude Code "
            "user configuration, one after the other, and removes them at the end. The adapter "
            "also keeps its workspace in your own GroundZero folder."
        )
        answer = session.prompter.ask('Type "yes" to go on: ').strip()
        require(answer == "yes", "not confirmed: your configuration was not touched")
    return add_server(session, session.pasted, LIVE_SERVER)


def step_claude_version(session: Session) -> dict[str, Any]:
    """Record `claude --version` exactly as printed."""
    done = run_claude(session, ["--version"])
    require(done.returncode == 0 and done.stdout.strip(), f"claude --version: {summary(done)}")
    return {"version": done.stdout.rstrip("\r\n"), "program": str(session.claude)}


def step_mcp_list(session: Session) -> dict[str, Any]:
    """Require `claude mcp list` to show the live server connected."""
    return wait_connected(session, LIVE_SERVER)


def step_live_edit(session: Session) -> dict[str, Any]:
    """Make one edit through the live tools with the fixed prompt."""
    reply, found = run_prompt(session, LIVE_PROMPT, LIVE_SERVER)
    line = sentinel(reply, "CERT-LIVE-OK")
    for tool in ("live.inspect", "live.object.create"):
        require(tool_called(reply, tool), f"Claude Code never called {tool}: {reply.tool_calls}")
    return {**found, "sentinel": line}


def step_live_confirm(session: Session) -> dict[str, Any]:
    """Ask the person to confirm the edit in the editor, then read it back through live.inspect."""
    asked = (
        f"Does the editor show a stage object named {LIVE_OBJECT} (Stage Schematic) and a new "
        'History step that starts "Live Automation:"?'
    )
    seen = session.prompter.confirm(asked)
    require(seen, "the person did not see the edit in the editor")
    reply, found = run_prompt(session, READBACK_PROMPT, LIVE_SERVER)
    line = sentinel(reply, "CERT-READBACK")
    require(LIVE_OBJECT in line, f"live.inspect does not list {LIVE_OBJECT}: {line}")
    require(tool_called(reply, "live.inspect"), f"live.inspect was not called: {reply.tool_calls}")
    return {**found, "person_confirmed": True, "question": asked, "sentinel": line}


def close_editor(session: Session) -> None:
    """End the editor and every process it started."""
    if session.editor is not None:
        stop(session.editor)
        session.editor = None


def step_headless(session: Session) -> dict[str, Any]:
    """With no editor, add the headless server and make and read back a worker edit."""
    close_editor(session)
    gone = run_claude(session, ["mcp", "remove", "--scope", "user", LIVE_SERVER])
    require(gone.returncode == 0, f"could not remove {LIVE_SERVER}: {summary(gone)}")
    session.added.remove(LIVE_SERVER)
    doctor = run_doctor(session.installed, session.home)
    printed = doctor.stdout + doctor.stderr
    require(doctor.returncode == 0, f"doctor exited {doctor.returncode}:\n{printed[-2000:]}")
    line = find_line(printed, HEADLESS_SERVER)
    words = split_words(line, sys.platform == "win32")
    problems = line_problems(words, session.installed, HEADLESS_SERVER, live=False)
    require(not problems, "doctor's line is not this installation's: " + "; ".join(problems))
    added = add_server(session, line, HEADLESS_SERVER)
    listed = wait_connected(session, HEADLESS_SERVER)
    reply, found = run_prompt(session, HEADLESS_PROMPT, HEADLESS_SERVER)
    result = sentinel(reply, "CERT-HEADLESS-OK")
    for tool in ("scene.create", "column.create", "scene.summary"):
        require(tool_called(reply, tool), f"Claude Code never called {tool}: {reply.tool_calls}")
    require(HEADLESS_COLUMN in result, f"the read-back lacks {HEADLESS_COLUMN}: {result}")
    return {"line": line, "add": added, "list": listed, **found, "sentinel": result}


def step_start(session: Session) -> dict[str, Any]:
    """Wait for the person to start, so an interrupt here is recorded and cleaned up."""
    session.prompter.ask("Press Return to start: ")
    return {}


STEPS: tuple[tuple[str, Callable[[Session], dict[str, Any]]], ...] = (
    ("install", step_install),
    ("connect_line", step_connect_line),
    ("line_matches", step_line_matches),
    ("mcp_add", step_mcp_add),
    ("claude_version", step_claude_version),
    ("mcp_list", step_mcp_list),
    ("live_edit", step_live_edit),
    ("live_confirm", step_live_confirm),
    ("headless_edit", step_headless),
)


# --- evidence and the run ---------------------------------------------------------------------


class Evidence:
    """DIR/evidence.json, rewritten whole after every step so a stopped run keeps what it did."""

    def __init__(self, path: Path, header: dict[str, Any]) -> None:
        self.path = path
        self.document: dict[str, Any] = {
            "schema": EVIDENCE_SCHEMA,
            "tool": "mcp_client_certification.py",
            "started": now(),
            **header,
            "steps": {},
            "status": "running",
        }
        self.write()

    def write(self) -> None:
        """Replace the file with the current document."""
        scratch = self.path.with_name(self.path.name + ".tmp")
        scratch.write_text(json.dumps(self.document, indent=2) + "\n", encoding="utf-8")
        scratch.replace(self.path)

    def record(self, name: str, outcome: dict[str, Any]) -> None:
        """Keep one step's outcome and write the file.

        Args:
            name: The step's name.
            outcome: Its status, evidence or error, and seconds.
        """
        self.document["steps"][name] = outcome
        self.write()

    def finish(self, passed: bool, extra: dict[str, Any]) -> None:
        """Close the document with its status and what the cleanup did.

        Args:
            passed: Whether every step passed.
            extra: More keys for the document.
        """
        self.document.update(extra)
        self.document.update(finished=now(), status="passed" if passed else "failed")
        self.write()


def now() -> str:
    """Return the current UTC time, to the second."""
    return datetime.now(UTC).strftime("%Y-%m-%dT%H:%M:%SZ")


def run_steps(
    session: Session,
    evidence: Evidence,
    steps: tuple[tuple[str, Callable[[Session], dict[str, Any]]], ...] = STEPS,
) -> bool:
    """Run the steps in order, recording each; the first failure skips the rest.

    Args:
        session: The run.
        evidence: Where each step is recorded.
        steps: Name and function of each step.

    Returns:
        Whether every step passed.
    """
    failed = False
    for name, step in steps:
        if failed:
            evidence.record(name, {"status": "skipped"})
            continue
        started = time.monotonic()
        try:
            outcome: dict[str, Any] = {"status": "passed", "evidence": step(session)}
        except (
            AssertionError,
            OSError,
            subprocess.SubprocessError,
            ValueError,
            KeyError,
            EOFError,
            KeyboardInterrupt,
        ):
            outcome = {"status": "failed", "error": traceback.format_exc()[-6000:]}
            failed = True
        outcome["seconds"] = round(time.monotonic() - started, 1)
        evidence.record(name, outcome)
        session.prompter.say(f"{name}: {outcome['status']} ({outcome['seconds']} s)")
        if failed:
            session.prompter.say(outcome["error"])
    return not failed


def clean_up(session: Session) -> dict[str, Any]:
    """End the editor and remove the servers this run added to a configuration that stays.

    Args:
        session: The run.
    """
    close_editor(session)
    removed = []
    if session.config == "mine":
        for server in list(session.added):
            done = run_claude(session, ["mcp", "remove", "--scope", "user", server])
            removed.append({"server": server, "returncode": done.returncode})
    return {"cleanup": {"removed_from_your_configuration": removed}}


# --- starting ---------------------------------------------------------------------------------


def refuse_in_ci(environ: dict[str, str]) -> None:
    """Raise Refusal when the run is in CI: this certification is a person's.

    Args:
        environ: The environment.
    """
    if environ.get("CI") or environ.get("GITHUB_ACTIONS"):
        raise Refusal("this certification is run by a person at a desktop, never in CI")


def find_claude(given: Path | None) -> Path:
    """Return the claude program: the one given, else the one on PATH, else the usual places.

    Args:
        given: --claude, or None.
    """
    if given is not None:
        require(given.is_file(), f"--claude {given} is not a file")
        return given.resolve()
    found = shutil.which("claude")
    candidates = [Path(found)] if found else []
    candidates += [Path(place).expanduser() for place in CLAUDE_LOCATIONS]
    for candidate in candidates:
        if candidate.is_file():
            return candidate.resolve()
    raise Refusal("the claude program was not found. Fix: install Claude Code or pass --claude")


def claude_environment(
    config: str, home: Path, config_dir: Path, environ: dict[str, str]
) -> dict[str, str]:
    """Return the environment of the claude program for a configuration mode.

    Args:
        config: "isolated" or "mine".
        home: The temporary home folder.
        config_dir: The temporary Claude Code configuration folder.
        environ: The person's environment.

    Raises:
        Refusal: When the isolated configuration would have no login.
    """
    if config == "mine":
        return dict(environ)
    if not any(environ.get(name) for name in TOKEN_VARIABLES):
        raise Refusal(
            "--config isolated has no Claude Code login of its own. Fix: set "
            f"{' or '.join(TOKEN_VARIABLES)} (`claude setup-token` makes the second), "
            "or use --config mine, which uses and then restores your own configuration"
        )
    env = environment(home)
    env.update({name: environ[name] for name in TOKEN_VARIABLES if environ.get(name)})
    env["CLAUDE_CONFIG_DIR"] = str(config_dir)
    return env


def parse_arguments(argv: list[str] | None) -> argparse.Namespace:
    """Parse the command line.

    Args:
        argv: The arguments after the program name, or None for sys.argv.
    """
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--archive", type=Path)
    parser.add_argument("--output", type=Path, help="a new folder for evidence.json")
    parser.add_argument("--config", choices=("isolated", "mine"), default="isolated")
    parser.add_argument("--claude", type=Path, help="the claude program, when not on PATH")
    parser.add_argument("--keep", action="store_true", help="keep the working folder")
    parser.add_argument("--checklist", action="store_true", help="print the checklist and stop")
    arguments = parser.parse_args(argv)
    if not arguments.checklist and (arguments.archive is None or arguments.output is None):
        parser.error("--archive and --output are required")
    return arguments


def start(arguments: argparse.Namespace, prompter: Prompter) -> tuple[Session, Evidence]:
    """Check that the run may start, make the temporary folders and open the evidence file.

    Args:
        arguments: The parsed command line.
        prompter: The person at the terminal.

    Raises:
        Refusal: When it may not.
    """
    refuse_in_ci(dict(os.environ))
    if not sys.stdin.isatty():
        raise Refusal("this is a guided run: start it from a terminal")
    archive = arguments.archive.resolve(strict=True)
    claude = find_claude(arguments.claude)
    work = Path(tempfile.mkdtemp(prefix="gz-cert-")).resolve()
    home, config_dir = work / "home", work / "claude-config"
    try:
        for folder in (home / "tmp", config_dir):
            folder.mkdir(parents=True)
        env = claude_environment(arguments.config, home, config_dir, dict(os.environ))
        arguments.output.mkdir(parents=True, exist_ok=False)
    except (Refusal, OSError):
        remove(work)
        raise
    header = {
        "archive": archive.name,
        "config": arguments.config,
        "platform": {"system": sys.platform, "machine": platform.machine()},
    }
    evidence = Evidence(arguments.output / "evidence.json", header)
    session = Session(archive, work, home, arguments.config, claude, env, config_dir, prompter)
    return session, evidence


def main(argv: list[str] | None = None) -> int:
    """Print the checklist, run the steps and write evidence.json.

    Returns:
        0 when every step passed, 1 when one failed, 2 when the run was refused.
    """
    arguments = parse_arguments(argv)
    print(CHECKLIST)
    if arguments.checklist:
        return 0
    prompter = Prompter()
    try:
        session, evidence = start(arguments, prompter)
    except (Refusal, CaseFailure, OSError) as error:
        print(f"Refused: {error}", file=sys.stderr)
        return 2
    try:
        passed = run_steps(session, evidence, (("start", step_start),) + STEPS)
    finally:
        extra = clean_up(session)
        if not arguments.keep:
            remove(session.work)
    evidence.finish(passed, extra)
    print(f"Evidence: {evidence.path} ({evidence.document['status']})")
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
