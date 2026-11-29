"""Plant secrets and private places in a session and read every log byte for them (QLT-13).

The cases start the worker, directly or behind the adapter, with a private home folder and
secrets in its environment, put more of them in scene names, file names and scene content, and
then read every log the session left: the worker's standard error, which behind the adapter is
what the adapter relayed, and the adapter's own logs: in the private per-user folder for a
session in the default workspace, in the workspace's `.groundzero-logs` for a named one.
"""

from __future__ import annotations

import json
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_failure_cases import _fault_worker
from mcp_runtime_cases import _environment

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

HOME_NAME = "gzq-sentinel-home"
# Planted only in the environment: nothing the caller sent can explain finding one anywhere.
ENVIRONMENT_SECRETS = {
    "GZQ_FARM_SECRET": "gzq-env-farm-secret-sentinel-4f9c2e71",
    "GROUNDZERO_LIVE_TOKEN": "ef56ab78" * 8,
    "ANTHROPIC_API_KEY": "sk-ant-api03-GZQenvKEY0123456789abcdefgh",
}
# Planted in inputs: a scene name, a file name and scene content.
INPUT_SECRETS = {
    "token": "ab12cd34" * 8,
    "key": "sk-ant-api03-GZQinputKEY0123456789abcdef",
    "mail": "gzq.sentinel@example.org",
    "farm": "farm secret: gzq-input-farm-secret-sentinel-5d8e3a02",
}
# A scene or column name is bounded at 128 characters, so the planted values are spread over the
# names: the e-mail address and token in the scene name, the key and farm secret in a column name.
SCENE_PLANT = f"{INPUT_SECRETS['mail']} {INPUT_SECRETS['token']}"
COLUMN_PLANT = f"{INPUT_SECRETS['key']} {INPUT_SECRETS['farm']}"
# The bounds the adapter documents: a session log and one backup, the sessions kept, the failure
# record and one backup, and what one child may pass on to standard error.
SESSION_LOG_BYTES = 512 * 1024
SESSION_LOGS_KEPT = 8
FAILURE_LOG_BYTES = 64 * 1024
RELAY_BYTES = 1024 * 1024
REFUSALS = 3000
LOG_PATTERNS = ("*.log", "*.log.1")
WORKSPACE_LOGS = ".groundzero-logs"


def _private_home(case: NativeAcceptance) -> Path:
    """Make a home folder whose name a leak would give away, and every place a platform looks."""
    home = case.directory / HOME_NAME
    for folder in (home, home / "AppData" / "Local", home / ".local" / "share"):
        folder.mkdir(parents=True, exist_ok=True)
    return home


def _start_private_session(case: NativeAcceptance, home: Path) -> None:
    """Replace the case's worker with one that runs in the private home with planted secrets."""
    places = {
        "HOME": str(home),
        "USERPROFILE": str(home),
        "LOCALAPPDATA": str(home / "AppData" / "Local"),
        "XDG_DATA_HOME": str(home / ".local" / "share"),
    }
    with _environment(**places, **ENVIRONMENT_SECRETS):
        _fault_worker(case, "diagnostics")


def _log_files(case: NativeAcceptance, home: Path, *patterns: str) -> list[Path]:
    """The adapter's log files matching `patterns`, wherever the session kept them.

    A session in the default workspace keeps them in the private per-user folder; one whose
    workspace was named keeps them in that workspace's `.groundzero-logs`.
    """
    found: list[Path] = []
    for folder in (home, case.workspace / WORKSPACE_LOGS):
        for pattern in patterns:
            found += sorted(folder.rglob(pattern))
    return found


def _logs(case: NativeAcceptance, home: Path) -> dict[str, bytes]:
    """Every log the session left: the worker's standard error and the adapter's logs."""
    found = {"the worker's standard error": case.worker.log_path.read_bytes()}
    for log in _log_files(case, home, *LOG_PATTERNS):
        found[str(log.relative_to(case.directory))] = log.read_bytes()
    return found


def _scan(label: str, text: str, sentinels: dict[str, str]) -> list[str]:
    return [f"{label} holds the {what}" for what, sentinel in sentinels.items() if sentinel in text]


@acceptance_case
def logs_hold_no_planted_secret_or_private_place(case: NativeAcceptance) -> None:
    """A token, an API key, a farm secret, an e-mail address and a home path planted in the
    environment, in names and in scene content reach no log and no response."""
    home = _private_home(case)
    _start_private_session(case, home)
    planted = " ".join(INPUT_SECRETS.values())
    name = f"{INPUT_SECRETS['mail']}-{INPUT_SECRETS['token']}.tnz"
    outside = str(case.directory / "outside-everything" / name)
    document = case.create(f"Scene {SCENE_PLANT}")
    responses = [
        case.worker.call("scene.open", case.write_params(None, {"path": outside})),
        case.worker.call("scene.save_copy", case.write_params(document, {"directory": outside})),
        case.worker.call("column.create", case.write_params(document, {"name": COLUMN_PLANT})),
        case.worker.call("scene.open", {"path": planted}),
        case.worker.call("no.such.tool", {"value": planted}),
    ]
    case.worker.close()
    private = {**ENVIRONMENT_SECRETS, "private home folder": str(home), "home name": HOME_NAME}
    problems: list[str] = []
    for index, response in enumerate(responses):
        text = json.dumps(response, ensure_ascii=False).replace(outside, "").replace(planted, "")
        problems += _scan(f"response {index}", text, private)
    everything = {**private, **{f"planted {name}": text for name, text in INPUT_SECRETS.items()}}
    for label, data in _logs(case, home).items():
        problems += _scan(label, data.decode("utf-8", errors="replace"), everything)
    case.assertEqual(problems, [], "\n".join(problems[:20]))


@acceptance_case
def adapter_logs_are_bounded_and_say_what_happened(case: NativeAcceptance) -> None:
    """Behind the adapter a session leaves a session log within its bounds that records the
    worker's launch and end, and nothing that was sent."""
    if not case.through_sdk:
        case.skipTest("the adapter keeps no log when the worker is driven directly")
    home = _private_home(case)
    _start_private_session(case, home)
    document = case.create(f"Scene {SCENE_PLANT}")
    case.worker.call("scene.discard", case.write_params(document, {}))
    case.worker.close()
    in_workspace = sorted((case.workspace / WORKSPACE_LOGS).glob("session-*.log*"))
    case.assertTrue(in_workspace, "the adapter wrote no session log in the session's workspace")
    sessions = _log_files(case, home, "session-*.log*")
    case.assertLessEqual(len({log.name.removesuffix(".1") for log in sessions}), SESSION_LOGS_KEPT)
    for log in sessions:
        case.assertLessEqual(log.stat().st_size, SESSION_LOG_BYTES, log.name)
    events = [
        json.loads(line)["event"]
        for log in sessions
        if not log.name.endswith(".1")
        for line in log.read_text(encoding="utf-8").splitlines()
    ]
    for expected in ("session.start", "worker.launch", "worker.closed", "worker.exit"):
        case.assertIn(expected, events)
    for failure in _log_files(case, home, "failures.log*"):
        case.assertLessEqual(failure.stat().st_size, FAILURE_LOG_BYTES, failure.name)


CALL_FIELDS = {"t", "level", "event", "request_id", "tool", "duration_ms", "state", "error"}


def _call_records(case: NativeAcceptance, home: Path) -> list[dict[str, Any]]:
    """The call records of the session log, in the order they were written."""
    calls = []
    for log in _log_files(case, home, "session-*.log*"):
        for line in log.read_text(encoding="utf-8").splitlines():
            record = json.loads(line)
            if record["event"] == "call":
                calls.append(record)
    return calls


@acceptance_case
def adapter_log_records_each_call_by_request_without_what_it_carried(
    case: NativeAcceptance,
) -> None:
    """Behind the adapter each tool call leaves one record that names its request, the tool,
    how long it took, how it ended and the error code, and holds nothing the call carried."""
    if not case.through_sdk:
        case.skipTest("the adapter keeps no log when the worker is driven directly")
    home = _private_home(case)
    _start_private_session(case, home)
    planted = " ".join(INPUT_SECRETS.values())
    document = case.create(f"Scene {SCENE_PLANT}")
    case.worker.call("column.create", case.write_params(document, {"name": COLUMN_PLANT}))
    case.worker.call("scene.open", {"path": planted})
    case.worker.call("no.such.tool", {"value": planted})
    case.worker.close()
    calls = _call_records(case, home)
    for record in calls:
        case.assertEqual(set(record), CALL_FIELDS, record)
        case.assertIn(record["state"], {"ok", "error", "cancelled"}, record)
        case.assertIsInstance(record["duration_ms"], int, record)
        case.assertGreaterEqual(record["duration_ms"], 0, record)
        case.assertEqual(record["error"] is None, record["state"] == "ok", record)
    case.assertEqual(len({record["request_id"] for record in calls}), len(calls), "request ids")
    by_tool = {(record["tool"], record["state"], record["error"]) for record in calls}
    case.assertIn(("scene.create", "ok", None), by_tool)
    case.assertIn(("column.create", "ok", None), by_tool)
    case.assertTrue(
        any(tool == "scene.open" and state == "error" and error for tool, state, error in by_tool),
        f"the refused scene.open left no failed call record: {sorted(by_tool, key=str)}",
    )
    case.assertIn(("(unknown)", "error", "UNKNOWN_TOOL"), by_tool)
    written = json.dumps(calls, ensure_ascii=False)
    everything = {**ENVIRONMENT_SECRETS, "home name": HOME_NAME}
    everything |= {f"planted {name}": text for name, text in INPUT_SECRETS.items()}
    case.assertEqual(_scan("the call records", written, everything), [])
    case.assertNotIn("no.such.tool", written)


@acceptance_case
def repeated_refusals_do_not_grow_the_logs(case: NativeAcceptance) -> None:
    """Thousands of refused calls leave the worker's standard error and every adapter log within
    their bounds, so a loop of errors cannot fill a disk."""
    home = _private_home(case)
    _start_private_session(case, home)
    missing = str(case.directory / "outside-everything" / "missing.tnz")
    for _ in range(REFUSALS):
        case.worker.call("scene.open", case.write_params(None, {"path": missing}))
    case.worker.close()
    standard_error = case.worker.log_path.stat().st_size
    case.assertLess(standard_error, RELAY_BYTES + 4096, "standard error is not bounded")
    total = sum(len(data) for data in _logs(case, home).values())
    bound = RELAY_BYTES + 2 * SESSION_LOG_BYTES + 2 * FAILURE_LOG_BYTES + 4096
    case.assertLess(total, bound, "the logs grew with the number of refusals")
