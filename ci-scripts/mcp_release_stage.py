"""The parts the release run is built from: the person's environment, the installed adapter staged
for the MCP SDK client, the acceptance log reader and the journey report reader.

The SDK client of the journeys and of the acceptance suite (`tools/mcp/fixtures/native-client.mjs`)
is a development tool: it needs `@modelcontextprotocol/client`, which the archive does not carry,
and it starts the adapter that sits beside it (`../dist/cli.js`). `stage_adapter` builds a folder
in which the client and its library come from the checkout while `dist` is the installed
adapter's own, so the adapter that runs is byte for byte the one a person installed, with its own
dependencies and its own `release.json`. The client also reads `ci-scripts/mcp_census.json` three
folders above itself, so the staged folder keeps the checkout's layout (`tools/mcp` and
`ci-scripts` under one root).
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
from collections.abc import Generator
from contextlib import contextmanager
from pathlib import Path
from typing import Any

from mcp_install_cases import adapter, environment, require

SDK_CLIENT_FOLDER = "fixtures"
ADAPTER_FOLDER = Path("tools") / "mcp"
CENSUS = Path("ci-scripts") / "mcp_census.json"
RESULT = re.compile(
    r"^(test_\w+) \([^)]*\)\n?[^\n]*? \.\.\. (ok|FAIL|ERROR|skipped '(.*)')$", re.MULTILINE
)
FAILURE_WORDS = frozenset({"FAIL", "ERROR"})


@contextmanager
def as_person(home: Path) -> Generator[None]:
    """Run with the environment of one person at their own home folder, then put it back.

    The loader and Qt overrides are removed so the installed application runs on its own
    libraries (`mcp_install_cases.environment`).

    Args:
        home: The temporary home folder.
    """
    saved = dict(os.environ)
    person = environment(home)
    os.environ.clear()
    os.environ.update(person)
    try:
        yield
    finally:
        os.environ.clear()
        os.environ.update(saved)


def link_directory(target: Path, link: Path) -> None:
    """Make `link` a directory link to `target`; on Windows without the privilege, a junction.

    Args:
        target: The directory to point at.
        link: The new link.
    """
    try:
        os.symlink(target, link, target_is_directory=True)
    except OSError:
        if os.name != "nt":
            raise
        subprocess.run(
            ["cmd", "/c", "mklink", "/J", str(link), str(target)], check=True, capture_output=True
        )


def stage_adapter(app: Path, source: Path, root: Path) -> Path:
    """Build the adapter folder the SDK client runs against: the installed `dist`, the client.

    The result, `<root>/tools/mcp`, has `dist` (a link to the installed adapter's), `fixtures` (a
    copy of the checkout's), `node_modules` (a link to the checkout's, which holds the SDK
    client) and `package.json`; the checkout's census is copied to `<root>/ci-scripts`, where the
    client looks for it. The journeys take the folder as `--adapter`.

    Args:
        app: The installed application.
        source: The checkout's `tools/mcp`, with its fixtures and installed dependencies.
        root: A new folder.

    Returns:
        The staged adapter folder.
    """
    census = source.parents[1] / CENSUS
    for needed in (source / "fixtures" / "native-client.mjs", source / "node_modules"):
        require(needed.exists(), f"{needed} is missing: install the adapter's dependencies")
    require(census.is_file(), f"{census} is missing: --adapter-source is a checkout's tools/mcp")
    installed = adapter(app)
    require((installed / "dist" / "cli.js").is_file(), "the archive has no installed adapter")
    destination = root / ADAPTER_FOLDER
    destination.mkdir(parents=True)
    (root / CENSUS).parent.mkdir()
    shutil.copy2(census, root / CENSUS)
    link_directory(installed / "dist", destination / "dist")
    link_directory(source / "node_modules", destination / "node_modules")
    shutil.copytree(source / "fixtures", destination / SDK_CLIENT_FOLDER)
    shutil.copy2(source / "package.json", destination / "package.json")
    return destination


def parse_results(text: str) -> dict[str, tuple[str, str]]:
    """Read the result of each test from the verbose output of the unittest runner.

    Args:
        text: The output of `mcp_acceptance.py`, a line for each test.

    Returns:
        For each test name, `passed`, `failed` or `skipped` with the skip reason.
    """
    found: dict[str, tuple[str, str]] = {}
    for name, outcome, reason in RESULT.findall(text):
        if outcome == "ok":
            found[name] = ("passed", "")
        elif outcome in FAILURE_WORDS:
            found[name] = ("failed", "")
        else:
            found[name] = ("skipped", reason)
    return found


def case_record(results: dict[str, tuple[str, str]]) -> dict[str, Any]:
    """The passed, failed and skipped tests of one client mode, as a run stores them."""
    return {
        "passed": sorted(name for name, (status, _) in results.items() if status == "passed"),
        "failed": sorted(name for name, (status, _) in results.items() if status == "failed"),
        "skipped": {
            name: reason
            for name, (status, reason) in sorted(results.items())
            if status == "skipped"
        },
    }


def read_results(output: Path) -> dict[str, tuple[str, str]]:
    """Merge the results of every shard's `acceptance.txt` below a folder."""
    merged: dict[str, tuple[str, str]] = {}
    for log in sorted(output.rglob("acceptance.txt")):
        merged.update(parse_results(log.read_text(encoding="utf-8", errors="replace")))
    return merged


def condense_journey(script: str, report: dict[str, Any]) -> dict[str, Any]:
    """The part of a journey script's report a run keeps: each mode's status and its steps.

    `mcp_shot.py` writes one proof for the worker mode; the other scripts write a report with a
    `modes` object whose entries list their steps, a step with a `failed` key having failed.

    Args:
        script: The journey script's file name.
        report: The parsed `report.json` (`proof.json` for `mcp_shot.py`).
    """
    if script == "mcp_shot.py":
        status = "passed" if report.get("status") == "passed" else "failed"
        return {"modes": {"worker": {"status": status, "steps": {}}}}
    modes: dict[str, Any] = {}
    for mode, entry in report.get("modes", {}).items():
        steps = {
            step["step"]: "failed" if step.get("failed") else "passed"
            for step in entry.get("steps", [])
        }
        status = "passed" if entry.get("status") == "passed" else "failed"
        modes[mode] = {"status": status, "steps": steps}
    return {"modes": modes}
