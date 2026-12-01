"""Qualify the install cases' own helpers without an application or a desktop session."""

from __future__ import annotations

import contextlib
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
import zipfile
from contextlib import redirect_stdout
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_install_cases as cases
import mcp_release_archive as release_archive
from mcp_release_package import template_identifier


def write(path: Path, content: str = "x") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content, encoding="utf-8")
    return path


def fake_archive(root: Path) -> Path:
    """A small archive laid out like a release: a program and a stuff template in one folder."""
    app = root / "fake" / cases.APPLICATION
    write(cases.editor_program(app), "program")
    template = cases.resources(app) / "stuff-template"
    for relative in (cases.UPDATED, cases.EDITED, cases.RETIRED, "library/keep.txt"):
        write(template / relative, f"original {relative}\n")
    write(cases.resources(app) / "stuff-template.id", template_identifier(template) + "\n")
    archive = root / "fake.zip"
    with zipfile.ZipFile(archive, "w") as bundle:
        for path in sorted(app.rglob("*")):
            bundle.write(path, path.relative_to(app.parent).as_posix())
    return archive


class TreeTests(unittest.TestCase):
    def test_snapshot_difference_sees_added_removed_changed_and_mode(self) -> None:
        """The before and after comparison catches every way a tree can change."""
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            write(root / "keep.txt", "same")
            write(root / "change.txt", "one")
            write(root / "remove.txt")
            write(root / "mode.txt")
            before = cases.snapshot(root)
            self.assertEqual(cases.tree_digest(before), cases.tree_digest(cases.snapshot(root)))
            write(root / "change.txt", "two")
            (root / "remove.txt").unlink()
            write(root / "dir" / "added.txt")
            os.chmod(root / "mode.txt", 0o600)
            changes = cases.difference(before, cases.snapshot(root))
            self.assertEqual(changes["added"], ["dir", "dir/added.txt"])
            self.assertEqual(changes["removed"], ["remove.txt"])
            self.assertEqual(changes["changed"], ["change.txt", "mode.txt"])

    def test_the_owner_marker_is_described_without_being_read(self) -> None:
        """A live worker's locked marker cannot be read on Windows; its size still counts."""
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            write(root / "frames" / "0001.png", "frame")
            write(root / cases.OWNER_MARKER, "claim")
            with mock.patch.object(cases, "sha256_file", wraps=cases.sha256_file) as digest:
                before = cases.snapshot(root)
            self.assertEqual([call.args[0].name for call in digest.call_args_list], ["0001.png"])
            self.assertTrue(before[cases.OWNER_MARKER].startswith("marker:"))
            (root / cases.OWNER_MARKER).unlink()
            changes = cases.difference(before, cases.snapshot(root))
            self.assertEqual(changes["removed"], [cases.OWNER_MARKER])

    def test_files_outside_the_documented_locations_are_named(self) -> None:
        """Only the per-user locations may hold files; anything else is reported."""
        with tempfile.TemporaryDirectory() as name:
            home = Path(name)
            inside = cases.USER_LOCATIONS[0]
            write(home / inside / "stuff" / "a.txt")
            write(home / "tmp" / "ignored.txt")
            self.assertEqual(cases.outside_user_locations(home), [])
            write(home / "Desktop" / "stray.txt")
            write(home / (inside + "-lookalike") / "b.txt")
            self.assertEqual(
                cases.outside_user_locations(home),
                sorted(["Desktop/stray.txt", inside + "-lookalike/b.txt"]),
            )


class QtSettingsTests(unittest.TestCase):
    EDITOR = "Library/Preferences/com.opentoonz.OpenToonz.plist"
    WORKER = "Library/Preferences/com.groundzeroautomation.GroundzeroAutomationWorker.plist"

    def test_the_plists_of_the_editor_and_the_worker_are_found_by_the_names_qt_gives_them(
        self,
    ) -> None:
        with tempfile.TemporaryDirectory() as name:
            home = Path(name)
            organisation = "Library/Preferences/com.opentoonz.plist"
            for relative in (self.EDITOR, self.WORKER, organisation):
                write(home / relative)
            write(home / "Library/Preferences/com.apple.finder.plist")
            write(home / "Library/Preferences/opentoonz.txt")
            self.assertEqual(cases.qt_plists(home), {self.EDITOR, self.WORKER, organisation})

    def test_settings_the_uninstall_steps_do_not_name_fail_the_case(self) -> None:
        with mock.patch.object(cases, "MAC", True):
            cases.require_documented_settings({self.EDITOR})
            with self.assertRaisesRegex(cases.CaseFailure, "worker wrote Qt settings"):
                cases.require_documented_settings({self.EDITOR, self.WORKER})
            elsewhere = "Library/Application Support/com.opentoonz.OpenToonz.plist"
            with self.assertRaisesRegex(cases.CaseFailure, "no step names.*Application Support"):
                cases.require_documented_settings({elsewhere})

    def test_the_documented_removal_deletes_the_editors_plist_and_nothing_else(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            home = Path(name)
            write(home / self.EDITOR)
            other = write(home / "Library/Preferences/com.apple.finder.plist")
            with mock.patch.object(cases, "MAC", True):
                written = cases.qt_settings(home)
                self.assertEqual(written, {self.EDITOR})
                cases.remove_qt_settings(home, written)
                self.assertEqual(cases.qt_settings(home), set())
            self.assertTrue(other.is_file())

    @unittest.skipIf(sys.platform == "win32", "the registry exists on Windows")
    def test_the_registry_is_read_only_on_windows(self) -> None:
        with self.assertRaisesRegex(OSError, "only on Windows"):
            cases.qt_registry_keys()
        with self.assertRaisesRegex(OSError, "only on Windows"):
            cases.delete_registry_key("Software\\OpenToonz")


class NextReleaseTests(unittest.TestCase):
    def test_next_release_changes_only_the_template_and_its_id(self) -> None:
        """N+1 differs from N by one edit, one addition, one removal and a new template id."""
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            archive = fake_archive(root)
            following = cases.stamp_next_release(archive, root / "scratch")
            app = cases.unpack(following, root / "installed")
            template = cases.resources(app) / "stuff-template"
            self.assertIn("# next version", (template / cases.UPDATED).read_text(encoding="utf-8"))
            self.assertTrue((template / cases.ADDED).is_file())
            self.assertFalse((template / cases.RETIRED).exists())
            self.assertEqual(
                (template / "library/keep.txt").read_text(encoding="utf-8"),
                "original library/keep.txt\n",
            )
            self.assertEqual(cases.installed_template_id(app), template_identifier(template))
            original = cases.unpack(archive, root / "original")
            self.assertNotEqual(
                cases.installed_template_id(app), cases.installed_template_id(original)
            )

    def test_the_macos_next_release_is_sealed_again_and_shipped_as_a_disk_image(self) -> None:
        """The changed template breaks the bundle's seal; the next release is sealed as N is."""
        calls: list[tuple[str, object]] = []
        with (
            mock.patch.object(cases, "MAC", True),
            mock.patch.object(cases, "ARCHIVE", release_archive.MACOS),
            mock.patch.object(cases, "seal_macos_bundle", lambda app: calls.append(("seal", app))),
            mock.patch.object(
                cases,
                "make_archive_file",
                lambda kind, app, result: calls.append(("make", (kind, app, result))),
            ),
        ):
            cases.pack_application(Path("next/GroundZero.app"), Path("next-a.dmg"))
        self.assertEqual(
            calls,
            [
                ("seal", Path("next/GroundZero.app")),
                ("make", (release_archive.MACOS, Path("next/GroundZero.app"), Path("next-a.dmg"))),
            ],
        )

    def test_an_archive_that_does_not_install_fails_the_case_with_the_reason(self) -> None:
        """A disk image where a zip is expected, or a folder already there, is a case failure."""
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            wrong = write(root / "GroundZero-1.8-macOS-arm64.dmg")
            with mock.patch.object(cases, "ARCHIVE", release_archive.WINDOWS):
                with self.assertRaisesRegex(cases.CaseFailure, "did not install.*is a .zip"):
                    cases.extract(wrong, root / "installed")
                archive = fake_archive(root)
                cases.extract(archive, root / "twice")
                with self.assertRaisesRegex(cases.CaseFailure, "exists"):
                    cases.extract(archive, root / "twice")


class RendererTests(unittest.TestCase):
    """The Mesa renderer a Windows run is given goes into the copies that run, never further."""

    def given(self, root: Path) -> contextlib.ExitStack:
        """A run that was given a renderer folder holding the two DLLs."""
        for name in cases.RENDERER_FILES:
            write(root / "mesa" / name, f"mesa {name}")
        stack = contextlib.ExitStack()
        stack.enter_context(mock.patch.object(cases.RENDERER, "folder", root / "mesa"))
        return stack

    def test_a_run_without_a_renderer_adds_nothing_to_a_copy_or_to_the_environment(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            app = cases.unpack(fake_archive(root), root / "installed")
            self.assertEqual(cases.stage_renderer(app), [])
            self.assertFalse(set(cases.RENDERER_ENVIRONMENT) & set(cases.environment(root)))

    def test_the_renderer_goes_beside_the_programs_that_are_there(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            program = cases.editor_program(root / "app")
            write(program)
            write(program.with_name("OpenToonz.exe"))
            with self.given(root):
                added = cases.stage_renderer(root / "app")
            self.assertEqual(added, [*cases.RENDERER_FILES, "OpenToonz.exe.local"])
            for name in added:
                self.assertTrue((program.parent / name).is_file(), name)
            self.assertEqual(
                (program.parent / "opengl32.dll").read_text(encoding="utf-8"), "mesa opengl32.dll"
            )
            self.assertFalse((program.parent / "tconverter.exe.local").exists())

    def test_a_copy_that_already_holds_a_renderer_file_fails_the_case(self) -> None:
        """An archive that shipped an opengl32.dll must not be covered by the test's own."""
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            program = cases.editor_program(root / "app")
            write(program.with_name("opengl32.dll"), "shipped")
            with self.given(root), self.assertRaisesRegex(cases.CaseFailure, "opengl32.dll"):
                cases.stage_renderer(root / "app")
            self.assertEqual(
                program.with_name("opengl32.dll").read_text(encoding="utf-8"), "shipped"
            )

    def test_a_copy_to_run_gets_the_renderer_and_a_copy_to_read_does_not(self) -> None:
        """archive_verifies and the next version's archive read the archive as it unpacks."""
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            archive = fake_archive(root)
            with self.given(root):
                read = cases.extract(archive, root / "read")
                run = cases.unpack(archive, root / "run")
                following = cases.stamp_next_release(archive, root / "scratch")
            for app in (read, cases.extract(following, root / "next")):
                held = [p.name for p in app.rglob("*") if p.name in cases.RENDERER_FILES]
                self.assertEqual(held, [], app)
            folder = cases.editor_program(run).parent
            self.assertEqual(
                sorted(p.name for p in folder.iterdir() if p.name in cases.RENDERER_FILES),
                sorted(cases.RENDERER_FILES),
            )

    def test_the_renderer_s_variables_survive_the_removal_of_the_machine_s_qt_ones(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            machine = {"QT_OPENGL": "angle", "QT_PLUGIN_PATH": "/elsewhere"}
            with self.given(root), mock.patch.dict(os.environ, machine):
                env = cases.environment(root)
            self.assertEqual(env["QT_OPENGL"], "desktop")
            self.assertEqual(env["GALLIUM_DRIVER"], "llvmpipe")
            self.assertNotIn("QT_PLUGIN_PATH", env)

    def test_the_option_is_refused_off_windows_and_for_a_folder_without_the_files(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            with self.assertRaisesRegex(cases.argparse.ArgumentTypeError, "for Windows"):
                cases.renderer_folder(str(root))
            with mock.patch.object(cases.sys, "platform", "win32"):
                with self.assertRaisesRegex(cases.argparse.ArgumentTypeError, "libgallium_wgl"):
                    write(root / "opengl32.dll")
                    cases.renderer_folder(str(root))
                write(root / "libgallium_wgl.dll")
                self.assertEqual(cases.renderer_folder(str(root)), root.resolve())


class ReadOnlyFolderTests(unittest.TestCase):
    def test_windows_denies_writing_without_denying_the_right_every_open_needs(self) -> None:
        """icacls' W includes SYNCHRONIZE: denied, no file of the folder opens or runs."""
        with (
            mock.patch.object(cases, "MAC", False),
            mock.patch.dict(os.environ, {"USERNAME": "person"}),
            mock.patch.object(cases.subprocess, "run") as run,
        ):
            cases.make_read_only(Path("folder"))
        command = run.call_args.args[0]
        self.assertEqual(command[:3], ["icacls", "folder", "/deny"])
        user, _, rights = command[3].partition(":")
        self.assertEqual(user, "person")
        self.assertTrue(rights.startswith("(OI)(CI)("), rights)
        denied = set(rights.removeprefix("(OI)(CI)(").removesuffix(")").split(","))
        self.assertEqual(denied, {"WD", "AD", "WEA", "WA", "DC", "DE"})
        self.assertFalse(denied & {"W", "M", "F", "S", "GW", "GA"})


class ChecksumFileTests(unittest.TestCase):
    def test_the_checksum_file_is_one_line_feed_ended_line_of_the_archive_s_digest(self) -> None:
        """Text mode on Windows would end the line in CR LF, which the publish job checks."""
        with tempfile.TemporaryDirectory() as name:
            archive = Path(name) / "GroundZero-1.8-Windows-x64.zip"
            archive.write_bytes(b"archive")
            line = f"{cases.sha256_file(archive)}  {archive.name}"
            checksum = archive.with_name(archive.name + ".sha256")
            checksum.write_bytes(line.encode("ascii") + b"\n")
            cases.require_checksum_file(archive)
            for wrong in (line + "\r\n", line, line.replace("  ", " ") + "\n", "0" + line[1:]):
                checksum.write_bytes(wrong.encode("ascii"))
                with self.assertRaisesRegex(cases.CaseFailure, "sha256 file is"):
                    cases.require_checksum_file(archive)


class EditorExitTests(unittest.TestCase):
    def test_an_editor_that_ended_fails_the_case_with_its_status_and_output(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            log = write(Path(name) / "editor.log", "last words\n")
            running = mock.Mock(poll=mock.Mock(return_value=None))
            cases.require_running(running, log)
            crashed = mock.Mock(poll=mock.Mock(return_value=3221225477))
            with self.assertRaisesRegex(
                cases.CaseFailure, r"exited 3221225477 \(0xc0000005\):\nlast words"
            ):
                cases.require_running(crashed, log)


def finished(code: int, output: str) -> subprocess.CompletedProcess[str]:
    return subprocess.CompletedProcess([], code, output, "")


class DoctorTests(unittest.TestCase):
    def test_a_passing_doctor_needs_exit_zero_a_render_and_its_own_application(self) -> None:
        """Each of the three conditions is required on its own."""
        good = "Render ok\nApplication: x (the application that carries this adapter)"
        cases.require_doctor_passes(finished(0, good))
        for result in (
            finished(1, good),
            finished(0, "carries this adapter"),
            finished(0, "Render ok"),
        ):
            with self.assertRaises(cases.CaseFailure):
                cases.require_doctor_passes(result)

    def test_a_refusal_must_name_the_code_and_both_sides(self) -> None:
        """INCOMPATIBLE_WORKER, a failing exit, and each version or digest asked for."""
        text = "INCOMPATIBLE_WORKER: adapter 0.0 digest aaaa, application 1.8 digest bbbb"
        cases.require_refused(finished(1, text), "0.0", "1.8", "aaaa", "bbbb")
        for result, needles in (
            (finished(0, text), ("0.0",)),
            (finished(1, "some other failure 0.0"), ("0.0",)),
            (finished(1, text), ("cccc",)),
        ):
            with self.assertRaises(cases.CaseFailure):
                cases.require_refused(result, *needles)

    def test_stamped_release_changes_only_the_named_fields(self) -> None:
        """Stamping rewrites the given keys and returns the record it replaced."""
        with tempfile.TemporaryDirectory() as name:
            app = Path(name) / cases.APPLICATION
            record = {"schema": 1, "version": "1.8", "build_digest": "ab" * 32}
            path = write(cases.adapter(app) / "release.json", json.dumps(record))
            self.assertEqual(cases.stamped(app, version="0.0"), record)
            after = json.loads(path.read_text(encoding="utf-8"))
            self.assertEqual(after, {**record, "version": "0.0"})


class RegistryTests(unittest.TestCase):
    def test_cases_are_named_once_and_cover_the_documented_scenarios(self) -> None:
        """The scenarios of the lane's list each have a case, and no name repeats."""
        names = [name for name, _ in cases.CASES]
        self.assertEqual(len(names), len(set(names)))
        for wanted in (
            "location_spaces",
            "location_unicode",
            "location_read_only",
            "long_workspace",
            "update_then_downgrade",
            "version_mismatch_refused",
            "uninstall_leaves_user_folder",
            "bridge_disabled",
            "qt_virtual_keyboard_absent",
            "bundled_ffmpeg",
        ):
            self.assertIn(wanted, names)
        self.assertEqual(cases.UNICODE_FOLDER, "Ünïcødé 動画")

    def test_the_long_workspace_is_exactly_as_long_as_asked(self) -> None:
        """The folder's path has the length asked for and a name Windows can create."""
        base = Path(tempfile.gettempdir()) / "home-long" / "Documents"
        for units in (len(str(base)) + 2, cases.LONG_WORKSPACE_UNITS):
            folder = cases.long_folder(base, units)
            self.assertEqual(len(str(folder)), units)
            self.assertEqual(folder.parent, base)
            self.assertFalse(folder.name.endswith((" ", ".")))
        with self.assertRaises(cases.CaseFailure):
            cases.long_folder(base, len(str(base)))

    def test_stuff_readiness_follows_the_template_id(self) -> None:
        """The editor counts as seeded only once the record names this template."""
        with tempfile.TemporaryDirectory() as name:
            state = Path(name) / "state.json"
            self.assertFalse(cases.stuff_is_ready(state, "v1"))
            state.write_text(json.dumps({"template_id": "v1"}), encoding="utf-8")
            self.assertTrue(cases.stuff_is_ready(state, "v1"))
            self.assertFalse(cases.stuff_is_ready(state, "v2"))
            state.write_text("{ not json", encoding="utf-8")
            self.assertFalse(cases.stuff_is_ready(state, "v1"))


class BundledFfmpegTests(unittest.TestCase):
    def test_a_person_s_path_replaces_the_machine_s_and_none_leaves_it(self) -> None:
        home = Path("/home/person")
        self.assertEqual(cases.environment(home, "/usr/bin:/bin")["PATH"], "/usr/bin:/bin")
        with mock.patch.dict(os.environ, {"PATH": "/opt/homebrew/bin:/usr/bin"}):
            self.assertEqual(cases.environment(home)["PATH"], "/opt/homebrew/bin:/usr/bin")

    def test_the_bare_path_names_no_package_manager_folder(self) -> None:
        for folder in cases.BARE_PATH.split(os.pathsep):
            self.assertFalse(folder.startswith(("/opt/homebrew", "/usr/local")), folder)

    def test_a_windows_person_s_path_names_only_the_system_folders(self) -> None:
        with (
            mock.patch.object(cases.sys, "platform", "win32"),
            mock.patch.dict(os.environ, {"SystemRoot": r"D:\Win"}),
        ):
            path = cases.bare_path()
        self.assertEqual(path, os.pathsep.join([r"D:\Win\System32", r"D:\Win"]))

    def test_the_case_runs_on_windows_too_and_stops_when_an_ffmpeg_is_on_the_path(self) -> None:
        """The Windows archive carries ffmpeg now, so the case is no longer skipped there."""
        context = cases.Context(Path("unused.zip"), Path("unused"), 1)
        with (
            mock.patch.object(cases, "MAC", False),
            mock.patch.object(cases.shutil, "which", return_value="C:/tools/ffmpeg.exe"),
            self.assertRaisesRegex(cases.CaseFailure, "an ffmpeg is on"),
        ):
            cases.case_bundled_ffmpeg(context)

    def test_a_worker_that_cannot_write_mp4_is_quoted_on_its_media_and_graphics(self) -> None:
        """The failure carries the worker's own account; nothing else of the run is kept."""
        report = {"media": {"failure": "probe_failed"}, "graphics": {"probe": {}}, "fonts": 3}
        answered = mock.Mock(error=None, data=report)
        session = mock.Mock(
            call=mock.Mock(return_value=answered),
            diagnostics=mock.Mock(return_value="ffmpeg.exe ended with status 0xc0000142"),
        )
        told = cases.media_evidence(session, {"mp4": {"writer_registered": False}})
        session.call.assert_called_once_with("runtime.inspect", {"probes": ["media"]})
        for part in ("probe_failed", '"graphics"', "writer_registered", "0xc0000142"):
            self.assertIn(part, told)
        self.assertNotIn("fonts", told)
        session.call.side_effect = cases.CaseFailure("no answer to tools/call")
        self.assertIn("runtime.inspect was not answered", cases.media_evidence(session, {}))

    def windows_programs(self, root: Path) -> Path:
        """An unpacked Windows application whose ffmpeg folder holds two programs that run."""
        app = root / "GroundZero"
        for name in ("ffmpeg", "ffprobe"):
            script = f"#!/bin/sh\necho '{name} version 9.0.2'\n"
            write(app / "ffmpeg" / f"{name}.exe", script).chmod(0o777)
        write(app / "ffmpeg" / "LICENSE", "GNU GENERAL PUBLIC LICENSE\n")
        return app

    def windows(self) -> contextlib.ExitStack:
        stack = contextlib.ExitStack()
        stack.enter_context(mock.patch.object(cases, "MAC", False))
        stack.enter_context(mock.patch.object(cases, "PROGRAM_SUFFIX", ".exe"))
        stack.enter_context(mock.patch.object(cases.sys, "platform", "win32"))
        return stack

    def test_the_windows_programs_are_run_and_their_licence_must_be_beside_them(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            app = self.windows_programs(root)
            with self.windows():
                versions = cases.require_bundled_programs(app, root)
            self.assertEqual(
                versions, {"ffmpeg": "ffmpeg version 9.0.2", "ffprobe": "ffprobe version 9.0.2"}
            )
            (app / "ffmpeg" / "LICENSE").unlink()
            with self.windows(), self.assertRaisesRegex(cases.CaseFailure, "LICENSE is missing"):
                cases.require_bundled_programs(app, root)

    def test_a_windows_program_that_is_missing_fails_the_case_by_name(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            app = self.windows_programs(root)
            (app / "ffmpeg" / "ffprobe.exe").unlink()
            with self.windows(), self.assertRaisesRegex(cases.CaseFailure, "ffprobe.exe is not"):
                cases.require_bundled_programs(app, root)

    def test_a_movie_that_is_not_an_mp4_or_has_no_file_fails_the_case(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            with self.assertRaisesRegex(cases.CaseFailure, "not an MP4"):
                cases.require_movie_reads_back(root, root, root, {"container": "gif"})
            artifact = {"container": "mp4", "workspace_relative_path": "renders/j/movie.mp4"}
            with self.assertRaisesRegex(cases.CaseFailure, "no movie file"):
                cases.require_movie_reads_back(root, root, root, artifact)

    def test_a_program_that_is_a_link_or_writable_by_others_fails_the_case(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            app = root / cases.APPLICATION
            folder = cases.resources(app) / "ffmpeg"
            write(folder / "real")
            (folder / "ffmpeg").symlink_to(folder / "real")
            with self.assertRaisesRegex(cases.CaseFailure, "not a plain file"):
                cases.require_bundled_programs(app, root)
            (folder / "ffmpeg").unlink()
            program = write(folder / "ffmpeg")
            program.chmod(0o777)
            with self.assertRaisesRegex(cases.CaseFailure, "ffmpeg has mode 777"):
                cases.require_bundled_programs(app, root)


class VirtualKeyboardTests(unittest.TestCase):
    def application(self, root: Path, *, bill: str = "{}", heading: str = "zlib 1") -> Path:
        """An unpacked application with a bill and a NOTICES file of one entry."""
        app = root / cases.APPLICATION
        write(app / "Qt5Gui.dll", "binary")
        write(cases.resources(app) / "sbom.json", bill)
        notices = f"intro\n{'=' * 78}\n{heading}\nLicense: Zlib\nSource: u\n{'=' * 78}\n"
        write(cases.resources(app) / "NOTICES", notices)
        return app

    def test_an_application_without_it_passes_and_reports_what_it_looked_at(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            found = cases.require_no_virtual_keyboard(self.application(Path(name)))
        self.assertEqual(found["notices_entries"], 1)
        self.assertGreaterEqual(found["paths_checked"], 3)

    def test_a_framework_a_plugin_or_a_dll_of_it_fails_the_case_naming_the_path(self) -> None:
        held = (
            "Contents/Frameworks/QtVirtualKeyboard.framework/QtVirtualKeyboard",
            "Contents/PlugIns/virtualkeyboard/libqtvirtualkeyboard_pinyin.dylib",
            "Qt5VirtualKeyboard.dll",
        )
        for relative in held:
            with tempfile.TemporaryDirectory() as name:
                app = self.application(Path(name))
                write(app / relative)
                with self.assertRaisesRegex(cases.CaseFailure, "holds what the release leaves out"):
                    cases.require_no_virtual_keyboard(app)

    def test_a_bill_or_a_notices_entry_that_names_it_fails_the_case(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            app = self.application(
                Path(name), bill='{"components": [{"name": "QtVirtualKeyboard"}]}'
            )
            with self.assertRaisesRegex(cases.CaseFailure, "sbom.json names"):
                cases.require_no_virtual_keyboard(app)
        with tempfile.TemporaryDirectory() as name:
            app = self.application(Path(name), heading="qt@5 (Qt Virtual Keyboard) 5.15.19")
            with self.assertRaisesRegex(cases.CaseFailure, "NOTICES has an entry"):
                cases.require_no_virtual_keyboard(app)


class BillOfMaterialsTests(unittest.TestCase):
    def application(self, root: Path, *, listed: bool = True, notices: bool = True) -> Path:
        """An unpacked application with one DLL, a bill that lists it, and NOTICES."""
        app = root / cases.APPLICATION
        write(app / "a.dll", "binary")
        subject = {
            "name": "GroundZero",
            "version": "1.8",
            "licenses": [{"license": {"id": "BSD-3-Clause"}}],
        }
        if listed:
            subject["evidence"] = {"occurrences": [{"location": "a.dll"}]}
        bill = {
            "bomFormat": "CycloneDX",
            "specVersion": "1.5",
            "metadata": {"component": subject},
            "components": [
                {"name": "zlib", "version": "1", "licenses": [{"license": {"id": "Zlib"}}]}
            ],
        }
        write(cases.resources(app) / "sbom.json", json.dumps(bill))
        if notices:
            write(cases.resources(app) / "NOTICES", "licences")
        return app

    def test_a_complete_bill_passes_and_reports_how_many_components_it_names(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            app = self.application(Path(name))
            self.assertEqual(cases.require_bill_of_materials(app, "1.8"), {"sbom_components": 2})

    def test_each_way_a_bill_can_be_wrong_fails_the_case(self) -> None:
        wrong = {
            "a missing NOTICES": (lambda root: self.application(root, notices=False), "1.8"),
            "a binary no component names": (
                lambda root: self.application(root, listed=False),
                "1.8",
            ),
            "another version": (self.application, "1.9"),
        }
        for label, (make, version) in wrong.items():
            with tempfile.TemporaryDirectory() as name:
                app = make(Path(name))
                with self.assertRaises(cases.CaseFailure, msg=label):
                    cases.require_bill_of_materials(app, version)

    def test_a_component_with_no_licence_fails_the_case(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            app = self.application(Path(name))
            path = cases.resources(app) / "sbom.json"
            bill = json.loads(path.read_text(encoding="utf-8"))
            bill["components"][0]["licenses"] = []
            path.write_text(json.dumps(bill), encoding="utf-8")
            with self.assertRaisesRegex(cases.CaseFailure, "no licence.*zlib"):
                cases.require_bill_of_materials(app, "1.8")

    def test_a_failed_case_is_shown_as_an_annotation_only_on_github(self) -> None:
        shown = io.StringIO()
        with mock.patch.dict(os.environ, {"GITHUB_ACTIONS": "true"}), redirect_stdout(shown):
            cases.annotate("bridge_disabled", "100% wrong\nsecond line")
        self.assertEqual(
            shown.getvalue(),
            "::error title=Install case bridge_disabled::100%25 wrong%0Asecond line\n",
        )
        quiet = io.StringIO()
        with mock.patch.dict(os.environ, {"GITHUB_ACTIONS": ""}), redirect_stdout(quiet):
            cases.annotate("bridge_disabled", "wrong")
        self.assertEqual(quiet.getvalue(), "")


class ReportTests(unittest.TestCase):
    """report.json holds every case's row whatever a case or the run itself did."""

    def run_cases(self, root: Path, rows: tuple, archive: str = "archive.zip") -> tuple:
        (root / "archive.zip").write_bytes(b"")
        quiet = io.StringIO()
        with contextlib.ExitStack() as stack:
            stack.enter_context(mock.patch.object(cases, "CASES", rows))
            stack.enter_context(mock.patch.object(cases, "make_writable", lambda folder: None))
            stack.enter_context(redirect_stdout(quiet))
            stack.enter_context(contextlib.redirect_stderr(quiet))
            code = cases.main(["--archive", str(root / archive), "--output", str(root / "out")])
        return code, json.loads((root / "out" / "report.json").read_text(encoding="utf-8"))

    def test_a_failed_case_keeps_its_row_and_the_rows_of_the_cases_around_it(self) -> None:
        def refuse(context: cases.Context) -> dict:
            raise cases.CaseFailure("doctor exited 1")

        def crash(context: cases.Context) -> dict:
            raise RuntimeError("not a kind of error the case expected")

        rows = (
            ("first", lambda context: {"proved": 1}),
            ("refused", refuse),
            ("crashed", crash),
            ("last", lambda context: {"proved": 2}),
        )
        with tempfile.TemporaryDirectory() as name:
            code, report = self.run_cases(Path(name), rows)
        self.assertEqual((code, report["status"]), (1, "failed"))
        statuses = [row["status"] for row in report["cases"].values()]
        self.assertEqual(statuses, ["passed", "failed", "failed", "passed"])
        self.assertIn("doctor exited 1", report["cases"]["refused"]["error"])
        self.assertIn("RuntimeError", report["cases"]["crashed"]["error"])
        self.assertEqual(report["cases"]["last"]["evidence"], {"proved": 2})

    def test_the_report_on_disk_has_every_case_that_has_ended(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            written = Path(name) / "out" / "report.json"

            def read(context: cases.Context) -> dict:
                report = json.loads(written.read_text(encoding="utf-8"))
                return {"status": report["status"], "ended": sorted(report["cases"])}

            code, report = self.run_cases(
                Path(name), (("first", lambda context: {}), ("second", read))
            )
        self.assertEqual((code, report["status"]), (0, "passed"))
        seen = report["cases"]["second"]["evidence"]
        self.assertEqual(seen, {"status": "failed", "ended": ["first"]})

    def test_a_run_that_fails_outside_a_case_still_writes_its_report(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            rows = (("first", lambda context: {}),)
            code, report = self.run_cases(Path(name), rows, archive="missing.zip")
        self.assertEqual((code, report["status"], report["cases"]), (1, "failed", {}))
        self.assertIn("missing.zip", report["error"])

    def test_a_working_folder_that_cannot_be_made_writable_does_not_stop_the_run(self) -> None:
        def refuse(folder: Path) -> None:
            raise subprocess.CalledProcessError(1, ["chmod"])

        with tempfile.TemporaryDirectory() as name:
            work = Path(name) / "work"
            work.mkdir()
            quiet = io.StringIO()
            with mock.patch.object(cases, "make_writable", refuse), redirect_stdout(quiet):
                with contextlib.redirect_stderr(quiet):
                    cases.remove_work(work, keep=False)
            self.assertFalse(work.exists())
            self.assertIn("cannot make", quiet.getvalue())


if __name__ == "__main__":
    unittest.main()
