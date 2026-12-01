"""Prove the shared-file guard catches every undeclared change and costs little when none occurs."""

from __future__ import annotations

import os
import shutil
import sys
import tempfile
import time
import unittest
from pathlib import Path
from typing import Any
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_shared_guard as guard

READ = {"effects": {"files": ["reads_shared_roots"], "job": "none"}}
WRITE_SHARED = {"effects": {"files": ["reads_shared_roots", "writes_shared_roots"], "job": "none"}}
WRITE_OUTPUT = {"effects": {"files": ["writes_output_roots"], "job": "none"}}
SUBMIT = {"effects": {"files": ["writes_output_roots"], "job": "starts"}}
STATUS = {"effects": {"files": [], "job": "reads"}}


class WorkerWiringTest(unittest.TestCase):
    """`Worker.call` brackets every call, so a worker that grants a root cannot skip the guard."""

    def worker(self, root: Path, write: Any) -> Any:
        import mcp_worker

        worker = object.__new__(mcp_worker.Worker)
        worker.sequence = 0
        found = guard.SharedGuard.from_arguments(["app", "--output-root", f"deliveries={root}"])
        assert found is not None
        worker.guard = found
        tool = {"name": "export.preflight", "effects": {"files": [], "document": "none"}}
        tool["errors"] = []
        worker._catalog = lambda: {"export.preflight": tool}

        def exchange(payload: bytes, *, timeout: float = 30) -> dict[str, Any]:
            write()
            return {"id": "acceptance-1", "result": {}}

        worker.exchange = exchange
        return worker

    def test_an_undeclared_write_during_a_call_fails_that_call(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            worker = self.worker(root, lambda: (root / "stray.png").write_bytes(b"x"))
            with self.assertRaisesRegex(guard.SharedFileViolation, "export.preflight"):
                worker.call("export.preflight", {})

    def test_a_call_that_writes_nothing_passes(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            worker = self.worker(Path(directory), lambda: None)
            self.assertEqual(worker.call("export.preflight", {})["result"], {})


class GuardTest(unittest.TestCase):
    def setUp(self) -> None:
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.shared = Path(directory.name, "shared")
        self.output = Path(directory.name, "output")
        self.shared.mkdir()
        self.output.mkdir()
        self.shared_file = self.shared / "item.txt"
        self.shared_file.write_text("first")
        arguments = [
            "app",
            "--shared-root",
            f"library={self.shared}",
            "--shared-write",
            "library",
            "--output-root",
            f"deliveries={self.output}",
        ]
        found = guard.SharedGuard.from_arguments(arguments)
        assert found is not None
        self.guard = found

    def reset(self) -> None:
        """Put both roots back as setUp left them and let the guard see that."""
        for root in (self.shared, self.output):
            for child in root.iterdir():
                if child.is_dir() and not child.is_symlink():
                    shutil.rmtree(child)
                else:
                    child.unlink()
        self.shared_file.write_text("first")
        self.call(READ)

    def call(
        self,
        tool: dict[str, Any],
        change: Any = None,
        response: dict[str, Any] | None = None,
        method: str = "tool.under.test",
    ) -> None:
        ticket = self.guard.before(method, tool)
        if change:
            change()
        self.guard.after(ticket, tool, response or {"result": {}})

    def test_a_path_swap_hook_means_no_guard(self) -> None:
        arguments = ["app", "--shared-root", f"library={self.shared}", "--test-path-swap", "a", "b"]
        self.assertIsNone(guard.SharedGuard.from_arguments(arguments))

    def test_no_roots_means_no_guard(self) -> None:
        self.assertIsNone(guard.SharedGuard.from_arguments(["app", "--input-root", "x=y"]))
        roots = [(root.kind, root.label) for root in self.guard.roots]
        self.assertEqual(roots, [("shared", "library"), ("output", "deliveries")])

    def test_a_call_that_changes_nothing_hashes_nothing_once_the_files_have_settled(self) -> None:
        later = time.time_ns() + 10 * guard.SETTLE_NS
        with mock.patch.object(guard, "_clock_ns", lambda: later):
            self.call(READ)
            hashed = [root.hashed for root in self.guard.roots]
            for _ in range(3):
                self.call(READ)
            self.assertEqual([root.hashed for root in self.guard.roots], hashed)

    def test_what_macos_writes_at_the_top_of_a_volume_is_not_a_change(self) -> None:
        def mount_bookkeeping() -> None:
            (self.output / ".fseventsd").mkdir()
            (self.output / ".fseventsd" / "fseventsd-uuid").write_text("id")

        self.call(READ, mount_bookkeeping)

    def test_the_same_names_below_the_top_of_a_root_are_a_change(self) -> None:
        def stray() -> None:
            (self.output / "shot").mkdir()
            (self.output / "shot" / ".fseventsd").write_text("x")

        with self.assertRaises(guard.SharedFileViolation):
            self.call(READ, stray)

    def test_a_file_younger_than_the_settle_time_is_hashed_again(self) -> None:
        self.call(READ)
        hashed = self.guard.roots[0].hashed
        self.call(READ)
        self.assertGreater(self.guard.roots[0].hashed, hashed)

    def test_an_undeclared_change_fails_naming_the_tool_the_root_and_the_file(self) -> None:
        with self.assertRaisesRegex(guard.SharedFileViolation, "tool.under.test") as raised:
            self.call(READ, lambda: self.shared_file.write_text("second"))
        text = str(raised.exception)
        self.assertIn("shared root library", text)
        self.assertIn("changed item.txt: content", text)
        self.assertIn("writes_shared_roots", text)

    def test_a_workers_first_call_may_see_its_start_up_remove_staging(self) -> None:
        staging = self.shared / ".gz-stage-abc123"
        staging.mkdir()
        (staging / "palette.tpl").write_text("x")
        fresh = guard.SharedGuard.from_arguments(
            ["app", "--shared-root", f"library={self.shared}", "--shared-write", "library"]
        )
        assert fresh is not None
        ticket = fresh.before("operation.status", READ)
        shutil.rmtree(staging)
        fresh.after(ticket, READ, {"result": {}})
        staging.mkdir()
        ticket = fresh.before("operation.status", READ)
        shutil.rmtree(staging)
        with self.assertRaisesRegex(guard.SharedFileViolation, r"removed \.gz-stage-abc123"):
            fresh.after(ticket, READ, {"result": {}})

    def test_start_up_may_remove_staging_inside_a_folder_and_names_use_slashes(self) -> None:
        staging = self.shared / "templates" / ".gz-stage-abc123"
        staging.mkdir(parents=True)
        (staging / "Hero.tnz").write_text("x")
        fresh = guard.SharedGuard.from_arguments(["app", "--shared-root", f"library={self.shared}"])
        assert fresh is not None
        ticket = fresh.before("operation.status", READ)
        self.assertIn("templates/.gz-stage-abc123/Hero.tnz", ticket.before[0])
        shutil.rmtree(staging)
        fresh.after(ticket, READ, {"result": {}})

    def test_a_named_pipe_is_listed_and_never_opened(self) -> None:
        os.mkfifo(self.shared / "pipe.tpl")
        self.call(READ, change=None)
        with self.assertRaisesRegex(guard.SharedFileViolation, "removed pipe.tpl"):
            self.call(READ, lambda: (self.shared / "pipe.tpl").unlink())

    def test_a_workers_first_call_may_not_remove_anything_else(self) -> None:
        fresh = guard.SharedGuard.from_arguments(
            ["app", "--shared-root", f"library={self.shared}", "--shared-write", "library"]
        )
        assert fresh is not None
        ticket = fresh.before("operation.status", READ)
        self.shared_file.unlink()
        with self.assertRaisesRegex(guard.SharedFileViolation, "removed item.txt"):
            fresh.after(ticket, READ, {"result": {}})

    def test_every_kind_of_change_is_seen(self) -> None:
        changes = {
            "added new.txt": lambda: (self.shared / "new.txt").write_text("x"),
            "removed item.txt": self.shared_file.unlink,
            "changed item.txt: mode": lambda: self.shared_file.chmod(0o600),
            "added link": lambda: os.symlink("item.txt", self.shared / "link"),
            "added sub": lambda: (self.shared / "sub").mkdir(),
            "added out.png": lambda: (self.output / "out.png").write_bytes(b"png"),
        }
        for expected, change in changes.items():
            with self.subTest(expected):
                self.reset()
                with self.assertRaisesRegex(guard.SharedFileViolation, expected):
                    self.call(READ, change)

    def test_a_declared_write_passes_only_under_its_own_kind(self) -> None:
        self.call(WRITE_SHARED, lambda: self.shared_file.write_text("second"))
        self.call(WRITE_OUTPUT, lambda: (self.output / "a.png").write_bytes(b"a"))
        with self.assertRaisesRegex(guard.SharedFileViolation, "output root deliveries"):
            self.call(WRITE_SHARED, lambda: (self.output / "b.png").write_bytes(b"b"))
        with self.assertRaisesRegex(guard.SharedFileViolation, "shared root library"):
            self.call(WRITE_OUTPUT, lambda: self.shared_file.write_text("third"))

    def test_a_rewrite_with_the_same_bytes_is_not_a_change(self) -> None:
        self.call(READ)
        before = self.guard.roots[0].hashed
        self.call(READ, lambda: self.shared_file.write_text("first"))
        self.assertGreater(self.guard.roots[0].hashed, before)

    def test_a_change_that_restores_size_and_time_is_still_seen(self) -> None:
        self.call(READ)
        stat = self.shared_file.stat()

        def tamper() -> None:
            self.shared_file.write_text("FIRST")
            os.utime(self.shared_file, ns=(stat.st_atime_ns, stat.st_mtime_ns))

        with self.assertRaisesRegex(guard.SharedFileViolation, "changed item.txt: content"):
            self.call(READ, tamper)

    def test_a_tool_that_is_not_declared_may_change_nothing(self) -> None:
        with self.assertRaises(guard.SharedFileViolation):
            ticket = self.guard.before("unknown.method", None)
            self.shared_file.write_text("second")
            self.guard.after(ticket, None, {"error": {"code": "unknown_method"}})

    def test_a_job_may_write_until_it_is_seen_ending(self) -> None:
        started = {"result": {"job_id": "job-1", "status": "queued"}}
        self.call(SUBMIT, None, started)
        self.call(STATUS, lambda: (self.output / "frame.png").write_bytes(b"1"))
        running = {"result": {"job_id": "job-1", "status": "running"}}
        self.call(STATUS, lambda: (self.output / "frame2.png").write_bytes(b"2"), running)
        done = {"result": {"job_id": "job-1", "status": "completed"}}
        self.call(STATUS, lambda: (self.output / "last.png").write_bytes(b"3"), done)
        with self.assertRaisesRegex(guard.SharedFileViolation, "added late.png"):
            self.call(STATUS, lambda: (self.output / "late.png").write_bytes(b"4"))

    def test_a_job_started_by_a_reader_is_no_writer(self) -> None:
        reader = {"effects": {"files": [], "job": "starts"}}
        self.call(reader, None, {"result": {"job_id": "job-2", "status": "queued"}})
        with self.assertRaises(guard.SharedFileViolation):
            self.call(STATUS, lambda: (self.output / "x.png").write_bytes(b"x"))

    def test_an_overlapping_bracket_is_skipped_not_blamed(self) -> None:
        first = self.guard.before("first", READ)
        other = guard.SharedGuard.from_arguments(["app", "--shared-root", f"library={self.shared}"])
        assert other is not None
        ticket = other.before("second", WRITE_SHARED)
        self.shared_file.write_text("by the second")
        other.after(ticket, WRITE_SHARED, {"result": {}})
        self.guard.after(first, READ, {"result": {}})
        self.assertEqual(self.guard.skipped, 1)

    def test_a_missing_root_lists_as_empty(self) -> None:
        index = guard.RootIndex("shared", "gone", self.shared / "absent")
        self.assertEqual(index.walk(), {})


if __name__ == "__main__":
    unittest.main()
