"""What a break-check run records: one outcome per guard, saved as it finishes.

`Store` keeps `run.json`, `results/<guard>.json` and `logs/<guard>.log` in the output folder, so
a run that is stopped (or times out) continues with `--resume`: a guard whose result is final and
whose definition is unchanged is not run again.
"""

from __future__ import annotations

import hashlib
import json
import os
import re
import subprocess
import time
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Any

# A result that more running would not change; the others (error, not run) are tried again.
FINAL_STATUSES = ("killed", "survived", "invalid")


@dataclass
class Outcome:
    """What happened to one guard."""

    guard: str
    status: str
    detail: str = ""
    killed_by: str = ""
    seconds: float = 0.0
    build_seconds: float = 0.0
    lane: int = 0


def git(repo: Path, *arguments: str) -> str:
    """Run git in a repository and return its output."""
    done = subprocess.run(
        ["git", "-C", str(repo), *arguments], capture_output=True, text=True, check=True
    )
    return done.stdout


def apply_patch(text: str, guard: dict[str, Any]) -> str:
    """Return the text with the guard broken; fail unless the guard's text occurs once."""
    count = text.count(guard["find"])
    if count != 1:
        raise ValueError(
            f"{guard['id']}: the text to replace occurs {count} times in {guard['file']}; "
            "update mcp_break_guards.json"
        )
    return text.replace(guard["find"], guard["replace"], 1)


def write_atomic(path: Path, text: str) -> None:
    """Replace a file's content in one step, so a reader never sees half of it."""
    temporary = path.with_name(path.name + ".tmp")
    temporary.write_text(text, encoding="utf-8")
    os.replace(temporary, path)


def guard_digest(guard: dict[str, Any]) -> str:
    """A short digest of a guard's definition; a changed guard is not resumed."""
    return hashlib.sha256(json.dumps(guard, sort_keys=True).encode()).hexdigest()[:16]


class Store:
    """The output folder of one run of one commit."""

    def __init__(self, output: Path, commit: str, resume: bool) -> None:
        self.output = output
        self.commit = commit
        self.results = output / "results"
        self.logs = output / "logs"
        output.mkdir(parents=True, exist_ok=True)
        self.check_run(resume)
        self.results.mkdir(exist_ok=True)
        self.logs.mkdir(exist_ok=True)

    def check_run(self, resume: bool) -> None:
        """Start the run record, or continue the one of the same commit."""
        record = self.output / "run.json"
        if record.is_file():
            previous = json.loads(record.read_text(encoding="utf-8"))
            if not resume:
                raise SystemExit(
                    f"break_checks: {self.output} holds an earlier run; pass --resume or "
                    "choose another --output"
                )
            if previous["commit"] != self.commit:
                raise SystemExit(
                    f"break_checks: {self.output} is a run of {previous['commit'][:9]}, "
                    f"not of {self.commit[:9]}"
                )
            return
        started = time.strftime("%Y-%m-%d %H:%M:%S")
        write_atomic(record, json.dumps({"commit": self.commit, "started": started}) + "\n")

    @staticmethod
    def stem(guard_id: str) -> str:
        """A file name for a guard id."""
        return re.sub(r"[^A-Za-z0-9._-]", "_", guard_id)

    def log(self, guard_id: str) -> Path:
        """The log of one guard's build and tests."""
        return self.logs / f"{self.stem(guard_id)}.log"

    def save(self, guard: dict[str, Any], outcome: Outcome) -> None:
        """Record an outcome the moment it is known."""
        row = {"digest": guard_digest(guard), "commit": self.commit, "outcome": asdict(outcome)}
        write_atomic(self.results / f"{self.stem(guard['id'])}.json", json.dumps(row) + "\n")

    def load(self, guard: dict[str, Any]) -> Outcome | None:
        """The recorded final outcome of this guard, as defined now, or None."""
        path = self.results / f"{self.stem(guard['id'])}.json"
        if not path.is_file():
            return None
        row = json.loads(path.read_text(encoding="utf-8"))
        outcome = Outcome(**row["outcome"])
        current = row["digest"] == guard_digest(guard) and row["commit"] == self.commit
        return outcome if current and outcome.status in FINAL_STATUSES else None

    def baseline_path(self) -> Path:
        """Where the names that fail unpatched are kept."""
        return self.output / "baseline.json"

    def load_baseline(self) -> set[str] | None:
        """The names recorded as failing unpatched by this run, or None if it did not get far."""
        path = self.baseline_path()
        if not path.is_file():
            return None
        return set(json.loads(path.read_text(encoding="utf-8"))["red"])

    def save_baseline(self, red: set[str]) -> None:
        """Record which names failed unpatched."""
        write_atomic(self.baseline_path(), json.dumps({"red": sorted(red)}) + "\n")
