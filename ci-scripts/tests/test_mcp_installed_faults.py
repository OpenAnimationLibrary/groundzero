"""Qualify the installed-fault harness's own parts without an application or a desktop session.

The fault cases cannot run before the one CI or release run; these tests check what the cases
stand on: the journal reader, the package check, the lock hold, the window classifier, the
process-table filter, the MCP client against a stand-in adapter, and the matrix itself.
"""

from __future__ import annotations

import hashlib
import json
import stat
import sys
import tempfile
import unittest
import zlib
from pathlib import Path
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
            self.workspace(root, "admit", "intent", "outcome")
            self.assertEqual(rig.classify(root, "op", target), "committed")

    def test_every_window_has_an_expectation_and_the_table_is_consistent(self) -> None:
        windows = {
            "not_admitted",
            "staging_partial",
            "staging_complete",
            "intent_recorded",
            "renamed",
            "committed",
        }
        self.assertEqual(set(rig.EXPECTED), windows)
        for window, (op_state, kind, retry) in rig.EXPECTED.items():
            if op_state == "interrupted":
                self.assertIn(kind, {"not_published", "published"}, window)
                self.assertEqual(retry, "operation_interrupted", window)
            else:
                self.assertIsNone(kind, window)

    def test_a_cut_tail_is_allowed_only_on_the_last_segment(self) -> None:
        before = {"seg-1": b"a" * 10, "seg-2": b"b" * 10, "seg-3": b"c" * 10}
        self.assertEqual(rig.torn_allowance(before, 4), {"seg-1": 10, "seg-2": 10, "seg-3": 6})
        self.assertEqual(rig.torn_allowance({}, 4), {})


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


if __name__ == "__main__":
    unittest.main()
