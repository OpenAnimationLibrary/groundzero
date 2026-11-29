"""A journey run with some of its modes exits by the modes it was asked for (W8-76).

The release journeys run with `--modes worker,sdk` (the editor mode needs a display). Each
journey script used to demand all three modes whatever it was asked for, so a run in which both
modes passed still reported `failed` and exited 1. The scripts' own drivers run here with the modes
stubbed.
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import tempfile
import unittest
from collections.abc import Callable
from pathlib import Path
from typing import Any
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_drawing_journey
import mcp_w6_journey
import mcp_w7_journey_base


def compose(_journey: Any) -> None:
    """A journey with no steps: its modes are stubbed."""


def stub_mode(failing: set[str]) -> Callable[..., dict[str, Any]]:
    def run(*arguments: Any) -> dict[str, Any]:
        mode = arguments[1]
        return {"status": "failed" if mode in failing else "passed", "steps": []}

    return run


def live_result(failing: set[str]) -> Callable[..., dict[str, Any]]:
    def run(*_arguments: Any) -> dict[str, Any]:
        return {"status": "failed" if "live" in failing else "passed", "steps": []}

    return run


class JourneyModesTest(unittest.TestCase):
    def setUp(self) -> None:
        self.scratch = tempfile.TemporaryDirectory()
        self.addCleanup(self.scratch.cleanup)
        root = Path(self.scratch.name)
        self.executable = root / "app" / "Contents" / "MacOS" / "OpenToonz"
        self.executable.parent.mkdir(parents=True)
        self.executable.write_bytes(b"binary")
        self.root = root
        self.runs = 0

    def arguments(self, modes: str) -> argparse.Namespace:
        self.runs += 1
        output = self.root / f"run-{self.runs}"
        output.mkdir()
        return argparse.Namespace(executable=self.executable, modes=modes, output=output)

    def drive(self, script: str, modes: str, failing: set[str]) -> tuple[int, str]:
        """Run one script's driver with the modes in `failing` failing; return exit and status."""
        arguments = self.arguments(modes)
        with mock.patch.dict(os.environ, {}, clear=False):
            if script == "w7":
                with (
                    mock.patch.object(
                        mcp_w7_journey_base, "parse_arguments", return_value=arguments
                    ),
                    mock.patch.object(mcp_w7_journey_base, "run_mode", stub_mode(failing)),
                ):
                    code = mcp_w7_journey_base.drive(
                        "w7", "test", compose, live_result(failing), compose
                    )
            else:
                module = {"w6": mcp_w6_journey, "drawing": mcp_drawing_journey}[script]
                with (
                    mock.patch.object(module, "parse_arguments", return_value=arguments),
                    mock.patch.object(module, "run_mode", stub_mode(failing)),
                    mock.patch.object(module, "run_live", live_result(failing)),
                ):
                    code = module.main()
        report = json.loads((arguments.output / "report.json").read_text(encoding="utf-8"))
        return code, report["status"]

    def test_the_modes_that_were_asked_for_decide(self) -> None:
        for script in ("w6", "drawing", "w7"):
            with self.subTest(script=script):
                self.assertEqual(self.drive(script, "worker,sdk", set()), (0, "passed"))
                self.assertEqual(self.drive(script, "worker", set()), (0, "passed"))

    def test_all_three_modes_by_default_pass_together(self) -> None:
        for script in ("w6", "drawing", "w7"):
            with self.subTest(script=script):
                self.assertEqual(self.drive(script, "worker,sdk,live", set()), (0, "passed"))
                self.assertEqual(self.drive(script, "worker,sdk,live", {"live"}), (1, "failed"))

    def test_a_failing_mode_that_was_asked_for_fails_the_run(self) -> None:
        for script in ("w6", "drawing", "w7"):
            with self.subTest(script=script):
                self.assertEqual(self.drive(script, "worker,sdk", {"sdk"}), (1, "failed"))

    def test_a_mode_that_was_not_asked_for_does_not_decide(self) -> None:
        for script in ("w6", "drawing", "w7"):
            with self.subTest(script=script):
                self.assertEqual(self.drive(script, "worker,sdk", {"live"}), (0, "passed"))


if __name__ == "__main__":
    unittest.main()
