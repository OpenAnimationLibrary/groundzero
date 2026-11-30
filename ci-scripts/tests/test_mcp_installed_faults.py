"""Qualify the installed-fault harness's own parts without an application or a desktop session.

The fault cases cannot run before the one CI or release run; these tests check what the cases
stand on: the journal reader, the package check, the lock hold, the window classifier, the
process-table filter, the stepping of a process, the MCP client against a stand-in adapter, and
the matrix itself.
"""

from __future__ import annotations

import contextlib
import hashlib
import io
import json
import stat
import subprocess
import sys
import tempfile
import time
import unittest
import zlib
from pathlib import Path
from typing import Any
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_install_cases as installed
import mcp_installed_faults as faults
import mcp_installed_rig as rig
import mcp_installed_session as session
import mcp_installed_state as state


def record_line(**fields: object) -> bytes:
    """One journal line as the worker writes it: the hash of the JSON, a space, the JSON."""
    body = json.dumps(fields, separators=(",", ":")).encode()
    return hashlib.sha256(body).hexdigest().encode() + b" " + body + b"\n"


def journal(workspace: Path, *lines: bytes) -> Path:
    """Write one journal segment of the given lines and return its path."""
    folder = state.journal_directory(workspace)
    folder.mkdir(parents=True, exist_ok=True)
    path = folder / ("seg-" + "1".zfill(20) + ".jsonl")
    path.write_bytes(b"".join(lines))
    return path


def package(folder: Path, files: dict[str, bytes]) -> None:
    """Write a package folder: the files and a manifest that lists them as the worker does."""
    folder.mkdir(parents=True)
    listed = []
    for relative, data in files.items():
        (folder / relative).parent.mkdir(parents=True, exist_ok=True)
        (folder / relative).write_bytes(data)
        listed.append(
            {"path": relative, "size_bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        )
    (folder / "manifest.json").write_text(json.dumps({"files": listed}), encoding="utf-8")


class JournalReaderTests(unittest.TestCase):
    def test_only_lines_with_the_right_hash_and_a_newline_are_records(self) -> None:
        """A wrong hash is skipped and a last line without its newline is not a record yet."""
        good = record_line(type="admit", operation_id="a")
        wrong = b"0" * 64 + b" " + b'{"type":"outcome","operation_id":"a"}\n'
        torn = record_line(type="outcome", operation_id="a")[:-9]
        found = state.parse_segment(good + wrong + torn)
        self.assertEqual([record["type"] for record in found], ["admit"])

    def test_operation_types_follow_one_operation_across_the_journal(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            workspace = Path(name)
            journal(
                workspace,
                record_line(type="segment"),
                record_line(type="admit", operation_id="a"),
                record_line(type="admit", operation_id="b"),
                record_line(type="intent", operation_id="a"),
                record_line(type="outcome", operation_id="a"),
            )
            self.assertEqual(state.operation_types(workspace, "a"), ["admit", "intent", "outcome"])
            self.assertEqual(state.operation_types(workspace, "b"), ["admit"])
            self.assertEqual(state.operation_types(workspace, "c"), [])

    def test_a_workspace_without_a_journal_has_no_records(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            self.assertEqual(state.journal_records(Path(name)), [])
            self.assertEqual(state.segment_bytes(Path(name)), {})


class JournalTailTests(unittest.TestCase):
    def test_only_what_is_appended_after_it_was_made_is_read(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            workspace = Path(name)
            path = journal(workspace, record_line(type="admit", operation_id="a"))
            tail = state.JournalTail(workspace, "a")
            self.assertEqual(tail.read(), [])
            with path.open("ab") as stream:
                stream.write(record_line(type="intent", operation_id="a"))
                stream.write(record_line(type="intent", operation_id="b"))
            self.assertEqual(tail.read(), ["intent"])
            self.assertEqual(tail.read(), ["intent"])

    def test_a_line_counts_once_its_newline_is_written(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            workspace = Path(name)
            path = journal(workspace, record_line(type="admit", operation_id="a"))
            tail = state.JournalTail(workspace, "a")
            line = record_line(type="package", operation_id="a")
            with path.open("ab") as stream:
                stream.write(line[:40])
            self.assertEqual(tail.read(), [])
            with path.open("ab") as stream:
                stream.write(line[40:])
            self.assertEqual(tail.read(), ["package"])

    def test_a_segment_started_later_is_read_from_its_first_line(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            workspace = Path(name)
            first = journal(workspace, record_line(type="admit", operation_id="a"))
            tail = state.JournalTail(workspace, "a")
            later = first.with_name("seg-" + "2".zfill(20) + ".jsonl")
            later.write_bytes(
                record_line(type="segment") + record_line(type="outcome", operation_id="a")
            )
            self.assertEqual(tail.read(), ["outcome"])


COUNTER = """
import sys, time
with open(sys.argv[1], "ab", buffering=0) as stream:
    while True:
        stream.write(b"x")
        time.sleep(0.001)
"""


class StepperTests(unittest.TestCase):
    def start(self, root: Path) -> tuple[subprocess.Popen[bytes], Path]:
        """Start a process that appends a byte to a file every millisecond."""
        written = root / "written"
        written.write_bytes(b"")
        process = subprocess.Popen([sys.executable, "-c", COUNTER, str(written)])
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        return process, written

    def test_a_process_stands_still_where_the_condition_was_seen(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            process, written = self.start(Path(name))
            with session.Stepper([process.pid]) as stepper:
                arrived = stepper.run_until(lambda: written.stat().st_size >= 20, 30, 0.001)
                self.assertTrue(arrived)
                self.assertTrue(stepper.held)
                # A write under way when the process was suspended may still land.
                time.sleep(0.05)
                size = written.stat().st_size
                time.sleep(0.2)
                self.assertEqual(written.stat().st_size, size)
            self.assertTrue(session.wait_for(lambda: written.stat().st_size > size, 30))

    def test_time_running_out_leaves_the_process_running(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            process, written = self.start(Path(name))
            with session.Stepper([process.pid]) as stepper:
                self.assertFalse(stepper.run_until(lambda: False, 0.05, 0.001))
                self.assertFalse(stepper.held)
                size = written.stat().st_size
                self.assertTrue(session.wait_for(lambda: written.stat().st_size > size, 30))

    def test_a_suspended_process_can_be_killed_and_a_dead_one_is_left_alone(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            process, written = self.start(Path(name))
            with session.Stepper([process.pid]) as stepper:
                self.assertTrue(stepper.run_until(lambda: written.stat().st_size >= 1, 30, 0.001))
                session.kill_process(process.pid)
                process.wait(timeout=30)
            session.set_suspended(process.pid, True)
            session.set_suspended(process.pid, False)

    def test_a_step_shorter_than_a_millisecond_still_takes_its_time(self) -> None:
        started = time.perf_counter()
        session.run_for(0.0002)
        self.assertGreaterEqual(time.perf_counter() - started, 0.0002)


SAVER = """
import hashlib, sys, time
from pathlib import Path
root, segment, intent = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3]).read_bytes()
while not (root / "go").exists():
    time.sleep(0.001)
staging = root / "runtime_a" / "package-1"
staging.mkdir(parents=True)
(staging / "manifest.json").write_bytes(b"{}")
time.sleep(0.05)
(segment.parent / "blobs" / hashlib.sha256(b"{}").hexdigest()).write_bytes(b"{}")
time.sleep(0.05)
with segment.open("ab") as stream:
    stream.write(intent)
time.sleep(600)
"""


class StrikeTests(unittest.TestCase):
    """The stepped strike against a stand-in that saves as the worker does, then waits."""

    def strike(self, root: Path) -> tuple[rig.Attempt, Path]:
        segment = journal(root, record_line(type="admit", operation_id="op"))
        (segment.parent / "blobs").mkdir()
        intent = root / "intent"
        intent.write_bytes(record_line(type="intent", operation_id="op"))
        command = [sys.executable, "-c", SAVER, str(root), str(segment), str(intent)]
        process = subprocess.Popen(command)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        nobody: Any = None
        attempt = rig.Attempt(nobody, {}, root / "copy", "op", [process.pid])

        class Person:
            workspace = root

            def kill_worker(self, pids: list[int]) -> None:
                for pid in pids:
                    session.kill_process(pid)
                process.wait(timeout=30)

        person: Any = Person()
        with mock.patch.object(attempt, "send", lambda: (root / "go").write_bytes(b"")):
            faults.strike_after_intent(person, attempt)
        return attempt, root / "copy"

    def test_the_worker_is_killed_where_the_intent_was_read(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            attempt, target = self.strike(Path(name))
            self.assertEqual(rig.classify(Path(name), "op", target), "intent_recorded")
            self.assertGreater(attempt.stepping["approach_steps"], 0)
            self.assertEqual(attempt.stepping["first_step_us"], rig.FINE_STEP * 1e6)

    def test_a_step_that_gets_nowhere_in_time_is_doubled(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            with mock.patch.object(faults, "PATIENCE_SECONDS", 0.01):
                attempt, _target = self.strike(Path(name))
            self.assertEqual(rig.classify(Path(name), "op", _target), "intent_recorded")
            self.assertGreater(attempt.stepping["last_step_us"], attempt.stepping["first_step_us"])
            self.assertLessEqual(attempt.stepping["last_step_us"], faults.LONGEST_STEP * 1e6)

    def test_a_step_is_doubled_no_further_than_its_longest(self) -> None:
        class Never:
            steps: list[float] = []

            def run_until(self, arrived: Any, seconds: float, step: float) -> bool:
                self.steps.append(step)
                return len(self.steps) > 6

        never: Any = Never()
        arrived, last = faults.advance(never, lambda: False, 0.001, 0.004)
        self.assertEqual((arrived, last), (True, 0.004))
        self.assertEqual(never.steps, [0.001, 0.002, 0.004, 0.004, 0.004, 0.004, 0.004])
        stuck = mock.Mock(**{"run_until.return_value": False})
        with mock.patch.object(faults, "STRIKE_SECONDS", -1.0):
            self.assertEqual(faults.advance(stuck, lambda: False, 0.001, 0.004), (False, 0.001))


class PackageCheckTests(unittest.TestCase):
    def test_a_whole_package_has_no_problems(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            folder = Path(name) / "pkg"
            package(folder, {"scene.tnz": b"scene", "levels/a.png": b"image"})
            self.assertEqual(state.package_problems(folder), [])

    def test_each_way_a_package_can_be_half_written_is_named(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            package(root / "short", {"a.bin": b"abcd"})
            (root / "short" / "a.bin").write_bytes(b"ab")
            package(root / "altered", {"a.bin": b"abcd"})
            (root / "altered" / "a.bin").write_bytes(b"abce")
            package(root / "missing", {"a.bin": b"abcd"})
            (root / "missing" / "a.bin").unlink()
            package(root / "extra", {"a.bin": b"abcd"})
            (root / "extra" / "stray.txt").write_bytes(b"x")
            package(root / "no-manifest", {"a.bin": b"abcd"})
            (root / "no-manifest" / "manifest.json").unlink()
            package(root / "bad-manifest", {"a.bin": b"abcd"})
            (root / "bad-manifest" / "manifest.json").write_text("{ no", encoding="utf-8")
            wanted = {
                "short": "has 2 bytes",
                "altered": "differs from the manifest",
                "missing": "is missing",
                "extra": "stray.txt is not in the manifest",
                "no-manifest": "manifest.json is missing",
                "bad-manifest": "cannot be read",
            }
            for folder, text in wanted.items():
                problems = state.package_problems(root / folder)
                self.assertTrue(any(text in item for item in problems), (folder, problems))

    def test_the_noise_image_is_a_valid_uncompressed_png_of_the_size_asked(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            path = Path(name) / "noise.png"
            state.write_noise_png(path, 16, 3)
            data = path.read_bytes()
            self.assertEqual(data[:8], state.PNG_SIGNATURE)
            self.assertEqual(data[12:16], b"IHDR")
            self.assertEqual(int.from_bytes(data[16:20], "big"), 16)
            start = data.index(b"IDAT") + 4
            pixels = zlib.decompress(data[start : data.index(b"IEND") - 8])
            self.assertEqual(len(pixels), 16 * (16 * 4 + 1))
            again = Path(name) / "again.png"
            state.write_noise_png(again, 16, 3)
            self.assertEqual(again.read_bytes(), data)


class WorkspaceListingTests(unittest.TestCase):
    def test_staging_is_seen_only_inside_a_workers_private_folder(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            workspace = Path(name)
            self.assertFalse(state.staging_has_files(workspace))
            staging = workspace / "runtime_a" / "package-123"
            staging.mkdir(parents=True)
            (workspace / "package-elsewhere").mkdir()
            self.assertEqual(state.staging_folders(workspace), [staging])
            self.assertFalse(state.staging_has_files(workspace))
            self.assertFalse(state.staging_is_whole(workspace))
            (staging / "levels").mkdir()
            (staging / "levels" / "a.png").write_bytes(b"x")
            self.assertTrue(state.staging_has_files(workspace))
            self.assertFalse(state.staging_is_whole(workspace))
            (staging / "manifest.json").write_bytes(b"{}")
            self.assertTrue(state.staging_is_whole(workspace))
            self.assertFalse(state.staged_manifest_is_stored(workspace))
            blobs = state.journal_directory(workspace) / "blobs"
            blobs.mkdir(parents=True)
            (blobs / hashlib.sha256(b"other").hexdigest()).write_bytes(b"other")
            self.assertFalse(state.staged_manifest_is_stored(workspace))
            (blobs / hashlib.sha256(b"{}").hexdigest()).write_bytes(b"{}")
            self.assertTrue(state.staged_manifest_is_stored(workspace))

    def test_new_names_ignore_what_is_known_and_the_workers_folders(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            workspace = Path(name)
            for entry in (".groundzero", "runtime_x", "kept", "stray"):
                (workspace / entry).mkdir()
            self.assertEqual(state.new_names(workspace, {".groundzero", "kept"}), ["stray"])


class ClassifyTests(unittest.TestCase):
    def workspace(self, root: Path, *types: str) -> Path:
        journal(root, *(record_line(type=kind, operation_id="op") for kind in types))
        return root

    def test_each_window_is_named_from_what_the_worker_left(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            target = root / "copy"
            staging = root / "runtime_a" / "package-1"
            staging.mkdir(parents=True)
            self.workspace(root)
            self.assertEqual(rig.classify(root, "op", target), "not_admitted")
            self.workspace(root, "admit")
            self.assertEqual(rig.classify(root, "op", target), "staging_partial")
            (staging / "manifest.json").write_bytes(b"{}")
            self.assertEqual(rig.classify(root, "op", target), "staging_complete")
            self.workspace(root, "admit", "intent")
            self.assertEqual(rig.classify(root, "op", target), "intent_recorded")
            target.mkdir()
            self.assertEqual(rig.classify(root, "op", target), "renamed")
            self.workspace(root, "admit", "intent", "package")
            self.assertEqual(rig.classify(root, "op", target), "registered")
            self.workspace(root, "admit", "intent", "package", "outcome")
            self.assertEqual(rig.classify(root, "op", target), "committed")

    def test_every_window_has_an_expectation_and_the_table_is_consistent(self) -> None:
        windows = {
            "not_admitted",
            "staging_partial",
            "staging_complete",
            "intent_recorded",
            "renamed",
            "registered",
            "committed",
        }
        self.assertEqual(set(rig.EXPECTED), windows)
        self.assertLess(rig.PUBLISHED, windows)
        for window, (op_state, kind, retry) in rig.EXPECTED.items():
            if op_state == "interrupted":
                self.assertEqual(kind == "published", window in rig.PUBLISHED, window)
                self.assertEqual(retry, "operation_interrupted", window)
            else:
                self.assertIsNone(kind, window)

    def test_strikes_go_on_with_half_the_step_until_one_hits_the_window(self) -> None:
        reached = iter(["committed", "renamed", "renamed", "renamed", "intent_recorded"])
        steps = []
        nobody: Any = None

        class Person:
            name = "person"

            def begin(self, label: str, levels: int, side: int) -> rig.Attempt:
                return rig.Attempt(nobody, {}, Path(label), "op")

            def settle(
                self, attempt: rig.Attempt, *, reply_expected: bool
            ) -> tuple[str, dict[str, Any]]:
                steps.append(attempt.step)
                return next(reached), {"state": "interrupted"}

        person: Any = Person()
        found = rig.reach_window(person, "intent_recorded", lambda person, attempt: None)
        self.assertEqual(found["window"], "intent_recorded")
        self.assertEqual(found["strikes"], 5)
        self.assertEqual(found["seen"][-2:], ["renamed", "intent_recorded"])
        self.assertEqual(steps, [rig.FINE_STEP / part for part in (1, 2, 4, 8, 8)])

    def test_a_window_no_strike_hit_fails_the_case_naming_what_was_hit(self) -> None:
        nobody: Any = None

        class Person:
            name = "person"

            def begin(self, label: str, levels: int, side: int) -> rig.Attempt:
                return rig.Attempt(nobody, {}, Path(label), "op")

            def settle(
                self, attempt: rig.Attempt, *, reply_expected: bool
            ) -> tuple[str, dict[str, Any]]:
                return "committed", {}

        person: Any = Person()
        with self.assertRaises(installed.CaseFailure) as raised:
            rig.reach_window(person, "intent_recorded", lambda person, attempt: None, attempts=2)
        self.assertIn("['committed', 'committed']", str(raised.exception))

    def test_a_cut_tail_is_allowed_only_on_the_last_segment(self) -> None:
        before = {"seg-1": b"a" * 10, "seg-2": b"b" * 10, "seg-3": b"c" * 10}
        self.assertEqual(rig.torn_allowance(before, 4), {"seg-1": 10, "seg-2": 10, "seg-3": 6})
        self.assertEqual(rig.torn_allowance({}, 4), {})


WRITER = "worker-1"
PACKAGE_ID = "package:" + "ab" * 32


class Recovered:
    """A session of the worker that recovered: it answers for one published package."""

    def __init__(self, **changes: Any) -> None:
        self.calls: list[str] = []
        self.info = {
            "package_id": PACKAGE_ID,
            "admission": "workspace_registry",
            "relocated": False,
            "published_by": {"worker_instance_id": WRITER, "current": False},
            **changes,
        }

    def call(self, tool: str, arguments: dict[str, Any]) -> session.Reply:
        self.calls.append(tool)
        if tool == "scene.open":
            return session.Reply({"package_id": self.info["package_id"], "document_id": "d"}, None)
        return session.Reply(self.info, None)


class RegistrationTests(unittest.TestCase):
    """Who must have registered a package, for each window a killed save can be left in."""

    def person(self, root: Path, *types: str, published: bool = True) -> tuple[Any, rig.Attempt]:
        (root / "work").mkdir()
        person = rig.Rig(rig.Context(root, root / "work", root / "app"), "p")
        person.workspace.mkdir(parents=True)
        lines = []
        for kind in types:
            fields: dict[str, Any] = {"type": kind, "operation_id": "op", "w": WRITER}
            if kind == "package":
                fields.update(package_id=PACKAGE_ID, published_by=WRITER, location={"path": "c"})
            lines.append(record_line(**fields))
        journal(person.workspace, *lines)
        target = person.workspace / "copy"
        if published:
            package(target, {"scene.tnz": b"scene"})
        nobody: Any = None
        return person, rig.Attempt(nobody, {}, target, "op")

    def check(self, window: str, recovered: int, *types: str, **changes: Any) -> dict[str, Any]:
        with tempfile.TemporaryDirectory() as name:
            published = window in rig.PUBLISHED
            person, attempt = self.person(Path(name), *types, published=published)
            answers: Any = Recovered(**changes)
            recovery = {"registered_packages": recovered}
            found = person.require_publication(answers, attempt, window, recovery)
            self.assertEqual("scene.open" in answers.calls, published)
            return found

    def test_a_package_renamed_and_not_registered_is_registered_by_the_recovery(self) -> None:
        found = self.check("renamed", 1, "admit", "intent", "package")
        self.assertEqual(found, {"registered_by": "recovery"})
        with self.assertRaisesRegex(installed.CaseFailure, "recovery registered 0 packages"):
            self.check("renamed", 0, "admit", "intent", "package")
        with self.assertRaisesRegex(installed.CaseFailure, "registers the package 0 times"):
            self.check("renamed", 1, "admit", "intent")

    def test_a_package_the_worker_registered_is_not_registered_again(self) -> None:
        for window in ("registered", "committed"):
            found = self.check(window, 0, "admit", "intent", "package")
            self.assertEqual(found, {"registered_by": "worker"})
            with self.assertRaisesRegex(installed.CaseFailure, "recovery registered 1 packages"):
                self.check(window, 1, "admit", "intent", "package")
            with self.assertRaisesRegex(installed.CaseFailure, "registers the package 2 times"):
                self.check(window, 0, "admit", "intent", "package", "package")

    def test_a_save_that_did_not_publish_registers_nothing(self) -> None:
        self.assertEqual(self.check("intent_recorded", 0, "admit", "intent"), {})
        with self.assertRaisesRegex(installed.CaseFailure, "recovery registered 1 packages"):
            self.check("intent_recorded", 1, "admit", "intent")
        with self.assertRaisesRegex(installed.CaseFailure, "registers the package 1 times"):
            self.check("staging_complete", 0, "admit", "package")

    def test_the_registry_must_admit_the_package_as_this_save_registered_it(self) -> None:
        wrong: dict[str, Any] = {
            "package_id": "package:" + "cd" * 32,
            "admission": "this_worker",
            "relocated": True,
            "published_by": {"worker_instance_id": "worker-2", "current": False},
        }
        for key, value in wrong.items():
            with self.assertRaises(installed.CaseFailure, msg=key):
                self.check("registered", 0, "admit", "intent", "package", **{key: value})

    def test_a_package_that_does_not_open_as_itself_fails_the_case(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            person, attempt = self.person(Path(name), "admit", "intent", "package")

            class Other(Recovered):
                def call(self, tool: str, arguments: dict[str, Any]) -> session.Reply:
                    if tool == "scene.open":
                        return session.Reply({}, {"code": "unregistered_package"})
                    return super().call(tool, arguments)

            answers: Any = Other()
            with self.assertRaisesRegex(installed.CaseFailure, "scene.open failed"):
                person.require_publication(
                    answers, attempt, "registered", {"registered_packages": 0}
                )

    def test_every_image_of_a_person_differs_so_no_two_packages_share_a_manifest(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            person, _attempt = self.person(Path(name), "admit")
            answers: Any = Recovered(document_id="d", revision="1", level_id="l", column_id="c")
            person.scene(answers, levels=2, side=4)
            person.scene(answers, levels=1, side=4)
            images = sorted(person.inputs.iterdir())
            self.assertEqual(len(images), 3)
            self.assertEqual(len({path.read_bytes() for path in images}), 3)


class JournalHoldTests(unittest.TestCase):
    def test_a_held_lock_stops_a_second_taker_until_it_is_released(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            workspace = Path(name)
            lock = state.journal_directory(workspace) / "lock"
            lock.parent.mkdir(parents=True)
            lock.write_bytes(b"\0")
            with state.JournalHold(workspace):
                other = state.JournalHold(workspace)
                with self.assertRaises(installed.CaseFailure):
                    other.acquire(seconds=0.05)
            again = state.JournalHold(workspace)
            again.acquire(seconds=1)
            again.release()
            again.release()


STAND_IN = r"""
import json, sys
for line in sys.stdin:
    message = json.loads(line)
    method = message.get("method")
    if method == "notifications/cancelled":
        sys.stderr.write("cancelled %s\n" % message["params"]["requestId"])
        sys.stderr.flush()
        continue
    if "id" not in message:
        continue
    answer = {"protocolVersion": "stand-in"}
    if method == "tools/call":
        name = message["params"]["name"]
        if name == "hang":
            continue
        if name == "die":
            sys.exit(3)
        answer = {"structuredContent": {"echo": message["params"]["arguments"]}}
        if name == "fail":
            answer = {
                "isError": True,
                "structuredContent": {"error": {"code": "operation_interrupted"}},
            }
    sys.stdout.write(json.dumps({"jsonrpc": "2.0", "id": message["id"], "result": answer}) + "\n")
    sys.stdout.flush()
"""


@unittest.skipIf(sys.platform == "win32", "the stand-in adapter is started through a shell script")
class SessionTests(unittest.TestCase):
    def start(self, root: Path) -> session.Session:
        app = root / installed.APPLICATION
        node = installed.node_program(app)
        node.parent.mkdir(parents=True)
        node.write_text('#!/bin/sh\nexec python3 "$@"\n', encoding="utf-8")
        node.chmod(node.stat().st_mode | stat.S_IXUSR)
        cli = installed.adapter(app) / "dist" / "cli.js"
        cli.parent.mkdir(parents=True)
        cli.write_text(STAND_IN, encoding="utf-8")
        home = root / "home"
        home.mkdir()
        client = session.Session(app, home, ["--toolsets", "core"], root / "adapter.log")
        client.initialize()
        return client

    def test_calls_are_answered_by_id_and_errors_are_structured(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            client = self.start(Path(name))
            first = client.send_call("echo", {"n": 1})
            second = client.send_call("echo", {"n": 2})
            self.assertEqual(client.finish_call(second).data, {"echo": {"n": 2}})
            self.assertEqual(client.finish_call(first).data, {"echo": {"n": 1}})
            failed = client.call("fail", {})
            self.assertEqual(failed.code, "operation_interrupted")
            with self.assertRaises(installed.CaseFailure):
                failed.require_data("fail")
            failed.require_error("fail", "operation_interrupted")
            with self.assertRaises(installed.CaseFailure):
                failed.require_error("fail", "other")
            client.close()

    def test_a_cancel_is_sent_as_a_notification_with_the_request_id(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            client = self.start(root)
            identifier = client.send_call("hang", {})
            client.abandon(identifier)
            session.wait_until(lambda: "cancelled" in client.diagnostics(), 10, "the cancel")
            self.assertIn(f"cancelled {identifier}", client.diagnostics())
            with self.assertRaises(installed.CaseFailure):
                client.answer(identifier, 0.1)
            client.close()

    def test_an_adapter_that_ends_wakes_the_call_it_never_answered(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            client = self.start(Path(name))
            identifier = client.send_call("die", {})
            with self.assertRaises(session.AdapterEnded):
                client.finish_call(identifier, 10)
            with self.assertRaises(session.AdapterEnded):
                client.call("echo", {}, 10)
            client.close()

    def test_hanging_up_ends_the_adapter(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            client = self.start(Path(name))
            client.disconnect()
            self.assertTrue(client.wait_for_exit(10))
            client.close()


class ProcessTableTests(unittest.TestCase):
    def test_a_ps_listing_is_read_with_spaces_in_the_command(self) -> None:
        text = (
            "  10     1 /Applications/Group Zero/OpenToonz --workspace /a b\n  11 10 node x\nbad\n"
        )
        rows = session.parse_process_table(text)
        self.assertEqual([row.pid for row in rows], [10, 11])
        self.assertEqual(rows[0].command, "/Applications/Group Zero/OpenToonz --workspace /a b")

    def test_a_listing_with_bytes_that_are_not_text_is_still_read(self) -> None:
        listing = b"  10     1 /bin/tool \xff\xfe argument\n  11    10 /bin/other\n"
        done = subprocess.CompletedProcess(["ps"], 0, listing.decode("utf-8", "replace"), "")
        with mock.patch.object(session.subprocess, "run", return_value=done) as run:
            with mock.patch.object(session.sys, "platform", "darwin"):
                rows = session.process_table()
        self.assertEqual(run.call_args.kwargs["errors"], "replace")
        self.assertEqual([row.pid for row in rows], [10, 11])

    def test_a_powershell_listing_may_be_one_object_or_a_list(self) -> None:
        one = '{"ProcessId":4,"ParentProcessId":1,"CommandLine":"a.exe x"}'
        many = '[{"ProcessId":4,"ParentProcessId":1,"CommandLine":"a.exe"},{"ProcessId":5,'
        many += '"ParentProcessId":4,"CommandLine":null}]'
        self.assertEqual([row.pid for row in session.parse_windows_table(one)], [4])
        self.assertEqual([row.pid for row in session.parse_windows_table(many)], [4])
        self.assertEqual(session.parse_windows_table(""), [])

    def test_only_the_installed_program_serving_the_workspace_is_a_worker(self) -> None:
        app = Path("/x") / installed.APPLICATION
        program = str(installed.editor_program(app))
        workspace = Path("/data/My Workspace")
        rows = [
            session.ProcessRow(1, 0, f"{program} --automation-worker --workspace {workspace} --g"),
            session.ProcessRow(
                2, 0, f"node supervisor.js {program} --automation-worker {workspace}"
            ),
            session.ProcessRow(3, 0, f"{program} --automation-worker --workspace /data/other"),
            session.ProcessRow(4, 0, f"{program} --other {workspace}"),
            session.ProcessRow(5, 0, f'"{program}" --automation-worker --workspace {workspace}'),
        ]
        picked = session.worker_rows(rows, app, workspace)
        self.assertEqual([row.pid for row in picked], [1, 5])

    def test_descendants_follow_every_generation(self) -> None:
        rows = [
            session.ProcessRow(2, 1, "a"),
            session.ProcessRow(3, 2, "b"),
            session.ProcessRow(4, 3, "c"),
            session.ProcessRow(9, 8, "d"),
        ]
        self.assertEqual(session.descendants(rows, 1), {2, 3, 4})
        self.assertEqual(session.descendants(rows, 4), set())

    def test_a_lineage_is_the_chain_from_a_process_up_to_the_one_that_started_it(self) -> None:
        rows = [
            session.ProcessRow(2, 1, "adapter"),
            session.ProcessRow(3, 2, "supervisor"),
            session.ProcessRow(4, 3, "worker"),
            session.ProcessRow(5, 2, "console"),
            session.ProcessRow(9, 8, "other"),
        ]
        self.assertEqual(session.lineage(rows, 2, 4), {3, 4})
        self.assertEqual(session.lineage(rows, 2, 5), {5})
        self.assertEqual(session.lineage(rows, 2, 9), set())
        self.assertEqual(session.lineage(rows, 2, 77), set())
        self.assertEqual(session.lineage([session.ProcessRow(6, 6, "loop")], 2, 6), set())

    def test_the_launchers_of_a_worker_have_ended_when_none_is_listed(self) -> None:
        tables = iter([[session.ProcessRow(3, 2, "supervisor")], [session.ProcessRow(7, 1, "x")]])
        with mock.patch.object(faults, "process_table", lambda: next(tables)):
            self.assertTrue(faults.launchers_ended({3}, 5))
        with mock.patch.object(faults, "process_table", lambda: [session.ProcessRow(3, 2, "s")]):
            self.assertFalse(faults.launchers_ended({3}, 0.05))
        self.assertTrue(faults.launchers_ended(set(), 0.05))

    def test_the_launchers_are_what_lies_between_the_adapter_and_its_worker(self) -> None:
        app = Path("/x") / installed.APPLICATION
        program = str(installed.editor_program(app))

        class Person:
            workspace = Path("/data/ws")

        person: Any = Person()
        person.app = app
        client: Any = mock.Mock()
        client.process.pid = 2
        worker = f"{program} --automation-worker --workspace /data/ws"
        supervised = [
            session.ProcessRow(2, 1, "node cli.js"),
            session.ProcessRow(3, 2, f"node supervisor.js {worker}"),
            session.ProcessRow(4, 3, worker),
        ]
        with mock.patch.object(faults, "process_table", lambda: supervised):
            self.assertEqual(faults.worker_launchers(person, client), {3})
        direct = [session.ProcessRow(2, 1, "node cli.js"), session.ProcessRow(4, 2, worker)]
        with mock.patch.object(faults, "process_table", lambda: direct):
            self.assertEqual(faults.worker_launchers(person, client), set())

    def test_waiting_gives_up_after_its_time(self) -> None:
        self.assertTrue(session.wait_for(lambda: True, 1))
        self.assertFalse(session.wait_for(lambda: False, 0.02))
        with self.assertRaises(installed.CaseFailure):
            session.wait_until(lambda: False, 0.02, "nothing")


class WindowsTests(unittest.TestCase):
    """What the cases do differently on Windows, checked without one."""

    def test_a_process_is_ended_at_once_and_one_that_is_gone_is_no_error(self) -> None:
        with (
            mock.patch.object(session.sys, "platform", "win32"),
            mock.patch.object(
                session.os, "kill", side_effect=PermissionError(13, "denied")
            ) as kill,
            mock.patch.object(session.subprocess, "run") as run,
        ):
            session.kill_process(77)
        kill.assert_called_once_with(77, session.signal.SIGTERM)
        run.assert_not_called()

    def test_the_process_table_is_read_as_utf_8_whatever_the_code_page(self) -> None:
        listing = '{"ProcessId":4,"ParentProcessId":1,"CommandLine":"\u52d5\u753b.exe x"}'
        shown = mock.Mock(stdout=listing)
        with (
            mock.patch.object(session.sys, "platform", "win32"),
            mock.patch.object(session.subprocess, "run", return_value=shown) as run,
        ):
            rows = session.process_table()
        self.assertEqual(rows[0].command, "\u52d5\u753b.exe x")
        self.assertIn("[Console]::OutputEncoding", run.call_args.args[0][-1])
        self.assertEqual(run.call_args.kwargs["encoding"], "utf-8")

    def refusal(self, details: dict[str, str]) -> mock.Mock:
        error = {"code": "root_unavailable", "details": details}
        return mock.Mock(call=mock.Mock(return_value=session.Reply({}, error)))

    def test_a_build_without_output_roots_is_held_to_the_refusal_it_declares(self) -> None:
        declared = session.Reply({"unavailable_areas": ["output_roots"]}, None)
        asked = mock.Mock(call=mock.Mock(return_value=declared))
        self.assertEqual(faults.unavailable_areas(asked), ["output_roots"])
        none = mock.Mock(call=mock.Mock(return_value=session.Reply({}, None)))
        self.assertEqual(faults.unavailable_areas(none), [])
        person = mock.Mock(finish=mock.Mock(return_value={"next_package": "next-3"}))
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            attempt = mock.Mock(session=self.refusal({"unavailable_area": "output_roots"}))
            evidence = faults.output_root_unavailable(person, attempt, root)
            self.assertEqual(
                evidence,
                {
                    "refused": "root_unavailable",
                    "unavailable_area": "output_roots",
                    "next_package": "next-3",
                },
            )
            unnamed = mock.Mock(session=self.refusal({}))
            with self.assertRaisesRegex(installed.CaseFailure, "does not name the missing area"):
                faults.output_root_unavailable(person, unnamed, root)
            (root / "pkg").mkdir()
            with self.assertRaisesRegex(installed.CaseFailure, "wrote into the root"):
                faults.output_root_unavailable(person, attempt, root)
            accepted = mock.Mock(session=mock.Mock(call=mock.Mock(return_value=declared)))
            with self.assertRaisesRegex(installed.CaseFailure, "succeeded"):
                faults.output_root_unavailable(person, accepted, root)


class MatrixTests(unittest.TestCase):
    def test_every_window_names_its_fault_injection_and_check_once(self) -> None:
        names = [fault.name for fault in faults.FAULTS]
        self.assertEqual(len(names), len(set(names)))
        for fault in faults.FAULTS:
            for text in (fault.window, fault.fault, fault.injection, fault.checked):
                self.assertTrue(text.strip(), fault.name)
            self.assertTrue(callable(fault.run), fault.name)
            self.assertTrue((fault.run.__doc__ or "").strip(), f"{fault.name} states no proof")

    def test_the_windows_the_brief_names_each_have_a_case(self) -> None:
        names = {fault.name for fault in faults.FAULTS}
        for wanted in (
            "kill_before_admit",
            "kill_after_staging",
            "kill_after_intent",
            "kill_after_rename",
            "kill_after_registration",
            "kill_after_outcome",
            "torn_journal_tail",
            "disk_full",
            "read_only_destination",
            "read_only_journal",
            "adapter_killed",
            "client_hangs_up",
            "cancel_before_commit",
            "cancel_at_commit",
            "cancel_after_commit",
            "no_test_hooks",
        ):
            self.assertIn(wanted, names)

    def test_no_helper_is_named_like_a_module_the_acceptance_suite_collects(self) -> None:
        """mcp_acceptance.py adds every marked function of an mcp_*_cases.py module as a test."""
        scripts = Path(__file__).resolve().parents[1]
        for path in scripts.glob("mcp_installed_*.py"):
            self.assertFalse(path.name.endswith("_cases.py"), path.name)

    def test_a_skipped_case_is_neither_a_pass_nor_a_failure(self) -> None:
        self.assertEqual(faults.exit_code("passed"), 0)
        self.assertEqual(faults.exit_code("incomplete"), 3)
        self.assertEqual(faults.exit_code("failed"), 1)


class ReportTests(unittest.TestCase):
    """report.json holds every case's row whatever a case or the run itself did."""

    def fault(self, name: str, run: Any) -> faults.Fault:
        return faults.Fault(name, "window", "fault", "injection", "checked", run)

    def run_matrix(self, root: Path, rows: list[faults.Fault], **patched: Any) -> Any:
        archive = root / "archive.zip"
        archive.write_bytes(b"")
        patches = {"unpack": lambda archive, destination: destination, **patched}
        quiet = io.StringIO()
        with contextlib.ExitStack() as stack:
            stack.enter_context(mock.patch.object(faults, "FAULTS", tuple(rows)))
            stack.enter_context(mock.patch.object(faults, "snapshot", lambda root: {}))
            stack.enter_context(mock.patch.object(installed, "make_writable", lambda folder: None))
            for name, replacement in patches.items():
                stack.enter_context(mock.patch.object(faults, name, replacement))
            stack.enter_context(contextlib.redirect_stdout(quiet))
            stack.enter_context(contextlib.redirect_stderr(quiet))
            code = faults.main(["--archive", str(archive), "--output", str(root / "out")])
        return code, json.loads((root / "out" / "report.json").read_text(encoding="utf-8"))

    def test_a_failed_case_keeps_its_row_and_the_rows_of_the_cases_around_it(self) -> None:
        def refuse(context: rig.Context) -> dict[str, Any]:
            raise installed.CaseFailure("recovery did not register")

        def crash(context: rig.Context) -> dict[str, Any]:
            raise RuntimeError("not a kind of error the case expected")

        def skip(context: rig.Context) -> dict[str, Any]:
            raise faults.Unsupported("no small disk here")

        rows = [
            self.fault("first", lambda context: {"proved": 1}),
            self.fault("refused", refuse),
            self.fault("crashed", crash),
            self.fault("skipped", skip),
            self.fault("last", lambda context: {"proved": 2}),
        ]
        with tempfile.TemporaryDirectory() as name:
            code, report = self.run_matrix(Path(name), rows)
        self.assertEqual(code, 1)
        self.assertEqual(report["status"], "failed")
        statuses = {name: row["status"] for name, row in report["cases"].items()}
        wanted = ["passed", "failed", "failed", "skipped", "passed"]
        self.assertEqual(list(statuses.values()), wanted)
        self.assertEqual(report["cases"]["last"]["evidence"], {"proved": 2})
        self.assertIn("recovery did not register", report["cases"]["refused"]["error"])
        self.assertIn("RuntimeError", report["cases"]["crashed"]["error"])
        self.assertEqual(report["cases"]["skipped"]["reason"], "no small disk here")

    def test_the_report_on_disk_has_every_case_that_has_ended(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            written = Path(name) / "out" / "report.json"

            def read(context: rig.Context) -> dict[str, Any]:
                report = json.loads(written.read_text(encoding="utf-8"))
                return {"status": report["status"], "ended": sorted(report["cases"])}

            rows = [self.fault("first", lambda context: {}), self.fault("second", read)]
            code, report = self.run_matrix(Path(name), rows)
        self.assertEqual(code, 0)
        self.assertEqual(report["status"], "passed")
        seen = report["cases"]["second"]["evidence"]
        self.assertEqual(seen, {"status": "failed", "ended": ["first"]})

    def test_a_run_that_fails_outside_a_case_still_writes_its_report(self) -> None:
        def unpack(archive: Path, destination: Path) -> Path:
            raise OSError("the archive cannot be unpacked")

        with tempfile.TemporaryDirectory() as name:
            rows = [self.fault("first", lambda context: {})]
            code, report = self.run_matrix(Path(name), rows, unpack=unpack)
        self.assertEqual(code, 1)
        self.assertEqual((report["status"], report["cases"]), ("failed", {}))
        self.assertIn("the archive cannot be unpacked", report["error"])

    def test_an_application_that_changed_fails_a_run_whose_cases_passed(self) -> None:
        trees = iter([{"a": "file:1"}, {"a": "file:2"}])
        with tempfile.TemporaryDirectory() as name:
            rows = [self.fault("first", lambda context: {})]
            code, report = self.run_matrix(Path(name), rows, snapshot=lambda root: next(trees))
        self.assertEqual((code, report["status"]), (1, "failed"))
        self.assertIs(report["application_unchanged"], False)


if __name__ == "__main__":
    unittest.main()
