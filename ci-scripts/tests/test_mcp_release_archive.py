"""Qualify how each platform's release archive is named, made and installed, without hdiutil."""

from __future__ import annotations

import io
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile
from contextlib import redirect_stderr
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_release_archive as archive


def write(path: Path, content: bytes = b"x") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(content)
    return path


def can_link() -> bool:
    """Whether this machine lets the test make a symbolic link (Windows may not)."""
    with tempfile.TemporaryDirectory() as name:
        try:
            os.symlink("/Applications", Path(name) / "link")
        except OSError:
            return False
    return True


def done(argv: list[str], code: int = 0, stderr: str = "") -> subprocess.CompletedProcess[str]:
    return subprocess.CompletedProcess(argv, code, "", stderr)


class KindTests(unittest.TestCase):
    def test_macos_ships_a_disk_image_and_windows_a_zip(self) -> None:
        self.assertEqual(archive.MACOS.name("1.8"), "GroundZero-1.8-macOS-arm64.dmg")
        self.assertEqual(archive.WINDOWS.name("1.8"), "GroundZero-1.8-Windows-x64.zip")
        self.assertEqual(archive.MACOS.pattern, "GroundZero-*-macOS-arm64.dmg")
        self.assertEqual(archive.MACOS.application, "GroundZero.app")
        self.assertEqual(archive.WINDOWS.application, "GroundZero")
        self.assertIs(archive.archive_kind("macos"), archive.MACOS)
        self.assertIs(archive.archive_kind("windows"), archive.WINDOWS)
        with self.assertRaisesRegex(archive.ArchiveError, "linux"):
            archive.archive_kind("linux")

    def test_this_machine_installs_the_disk_image_only_on_macos(self) -> None:
        for platform, kind in (("darwin", archive.MACOS), ("win32", archive.WINDOWS)):
            with mock.patch.object(archive.sys, "platform", platform):
                self.assertIs(archive.local_kind(), kind)

    def test_the_checksum_is_one_line_feed_ended_line_of_the_digest_and_name(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            image = write(Path(name) / "GroundZero-1.8-macOS-arm64.dmg", b"image")
            checksum = archive.write_checksum(image)
            self.assertEqual(checksum.name, "GroundZero-1.8-macOS-arm64.dmg.sha256")
            wanted = f"{archive.sha256_file(image)}  {image.name}\n".encode("ascii")
            self.assertEqual(checksum.read_bytes(), wanted)

    def test_an_archive_of_the_other_kind_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            with self.assertRaisesRegex(archive.ArchiveError, r"macos archive is a \.dmg"):
                archive.make_archive_file(archive.MACOS, root, root / "a.zip")
            with self.assertRaisesRegex(archive.ArchiveError, r"windows release is a \.zip"):
                archive.install_archive(archive.WINDOWS, root / "a.dmg", root / "out")


class ZipTests(unittest.TestCase):
    def test_the_zip_holds_the_folder_and_installs_into_a_new_folder_only(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            app = root / "made" / "GroundZero"
            write(app / "OpenToonz.exe", b"program")
            write(app / "mcp" / "release.json", b"{}")
            zipped = root / "GroundZero-1.8-Windows-x64.zip"
            archive.make_archive_file(archive.WINDOWS, app, zipped)
            with zipfile.ZipFile(zipped) as bundle:
                self.assertEqual({n.split("/")[0] for n in bundle.namelist()}, {"GroundZero"})
            installed = archive.install_archive(archive.WINDOWS, zipped, root / "person")
            self.assertEqual(installed, root / "person" / "GroundZero")
            self.assertEqual((installed / "OpenToonz.exe").read_bytes(), b"program")
            with self.assertRaisesRegex(archive.ArchiveError, "exists"):
                archive.install_archive(archive.WINDOWS, zipped, root / "person")


class DiskImageInstallTests(unittest.TestCase):
    """A person's install: attach read-only, copy the application out with ditto, detach."""

    def volume(self, mount: Path, extra: tuple[str, ...] = (), link: str = "/Applications") -> None:
        """Fill a mount point as hdiutil attach would show the release's volume."""
        write(mount / "GroundZero.app" / "Contents" / "MacOS" / "OpenToonz", b"program")
        os.symlink(link, mount / "Applications")
        for name in extra:
            write(mount / name)

    def install(
        self, root: Path, extra: tuple[str, ...] = (), link: str = "/Applications"
    ) -> tuple[list[list[str]], Path | BaseException]:
        """Install a fake image whose attach fills the mount point; the commands and result."""
        image = write(root / "GroundZero-1.8-macOS-arm64.dmg", b"image")
        commands: list[list[str]] = []

        def tool(argv: list[str], **_: object) -> subprocess.CompletedProcess[str]:
            commands.append(argv)
            if argv[1] == "attach":
                self.volume(Path(argv[argv.index("-mountpoint") + 1]), extra, link)
            elif argv[1] == "detach":
                # The volume goes and leaves the empty mount point.
                for entry in Path(argv[2]).iterdir():
                    if entry.is_dir() and not entry.is_symlink():
                        shutil.rmtree(entry)
                    else:
                        entry.unlink()
            elif argv[0] == archive.DITTO:
                write(Path(argv[2]) / "Contents" / "MacOS" / "OpenToonz", b"copied")
            return done(argv)

        with (
            mock.patch.object(archive.subprocess, "run", side_effect=tool),
            mock.patch.object(archive.time, "sleep"),
        ):
            try:
                result: Path | BaseException = archive.install_archive(
                    archive.MACOS, image, root / "person"
                )
            except archive.ArchiveError as error:
                result = error
        return commands, result

    @unittest.skipUnless(can_link(), "needs symbolic links")
    def test_the_application_is_copied_out_of_a_read_only_volume_that_is_then_detached(
        self,
    ) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            commands, app = self.install(root, extra=(".fseventsd/x",))
            self.assertEqual(app, root / "person" / "GroundZero.app")
            attach, copy, detach = commands
            self.assertEqual(attach[:2], [archive.HDIUTIL, "attach"])
            for option in ("-nobrowse", "-readonly", "-noautoopen"):
                self.assertIn(option, attach)
            mount = attach[attach.index("-mountpoint") + 1]
            self.assertEqual(attach[-1], str(root / "GroundZero-1.8-macOS-arm64.dmg"))
            self.assertEqual(copy, [archive.DITTO, str(Path(mount) / "GroundZero.app"), str(app)])
            self.assertEqual(detach, [archive.HDIUTIL, "detach", mount])
            self.assertFalse(Path(mount).exists(), "the mount point is removed once detached")

    @unittest.skipUnless(can_link(), "needs symbolic links")
    def test_a_volume_with_anything_else_a_person_sees_is_refused_and_still_detached(
        self,
    ) -> None:
        with tempfile.TemporaryDirectory() as name:
            commands, error = self.install(Path(name), extra=("README.txt",))
            self.assertIsInstance(error, archive.ArchiveError)
            self.assertIn("README.txt", str(error))
            self.assertEqual([c[1] for c in commands], ["attach", "detach"])

    @unittest.skipUnless(can_link(), "needs symbolic links")
    def test_an_applications_link_that_points_elsewhere_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            _, error = self.install(Path(name), link="/tmp")
            self.assertIsInstance(error, archive.ArchiveError)
            self.assertIn("not a link to /Applications", str(error))

    def test_an_image_that_does_not_attach_is_tried_again_then_reported(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            image = write(Path(name) / "GroundZero-1.8-macOS-arm64.dmg")
            failed = done([], 1, "hdiutil: attach failed - Resource busy")
            with (
                mock.patch.object(archive.subprocess, "run", return_value=failed) as run,
                mock.patch.object(archive.time, "sleep"),
                redirect_stderr(io.StringIO()),
                self.assertRaisesRegex(archive.ArchiveError, "hdiutil attach.*Resource busy"),
            ):
                archive.install_archive(archive.MACOS, image, Path(name) / "person")
            self.assertEqual(run.call_count, archive.ATTACH_ATTEMPTS)
            self.assertFalse((Path(name) / "person" / "GroundZero.app").exists())


class DetachTests(unittest.TestCase):
    def test_a_busy_volume_is_waited_for_with_a_growing_wait(self) -> None:
        results = [done([], 16), done([], 16), done([], 0)]
        with (
            mock.patch.object(archive.subprocess, "run", side_effect=results) as run,
            mock.patch.object(archive.time, "sleep") as sleep,
        ):
            self.assertTrue(archive.detach(Path("/Volumes/x")))
        self.assertEqual(run.call_count, 3)
        self.assertEqual([c.args[0] for c in sleep.call_args_list], [2.0, 4.0])
        self.assertNotIn("-force", run.call_args.args[0])

    def test_a_volume_that_stays_busy_is_forced_and_then_reported_not_raised(self) -> None:
        busy = done([], 16, "Resource busy")
        stderr = io.StringIO()
        with (
            mock.patch.object(archive.subprocess, "run", return_value=busy) as run,
            mock.patch.object(archive.time, "sleep"),
            redirect_stderr(stderr),
        ):
            self.assertFalse(archive.detach(Path("/Volumes/x")))
        self.assertEqual(run.call_count, archive.DETACH_ATTEMPTS + 1)
        self.assertEqual(run.call_args.args[0][-1], "-force")
        self.assertIn("::warning title=Disk image left mounted::", stderr.getvalue())


class DiskImageMakeTests(unittest.TestCase):
    @unittest.skipUnless(can_link(), "needs symbolic links")
    def test_the_staging_folder_holds_the_application_and_the_applications_link(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            app = write(root / "GroundZero.app" / "Contents" / "MacOS" / "OpenToonz").parents[2]
            image = root / "GroundZero-1.8-macOS-arm64.dmg"
            staged: list[tuple[str, ...]] = []

            def tool(argv: list[str], **_: object) -> subprocess.CompletedProcess[str]:
                if argv[0] == archive.DITTO:
                    write(Path(argv[2]) / "Contents" / "MacOS" / "OpenToonz")
                else:
                    staging = Path(argv[argv.index("-srcfolder") + 1])
                    staged.append(tuple(sorted(p.name for p in staging.iterdir())))
                    self.assertEqual(os.readlink(staging / "Applications"), "/Applications")
                    image.write_bytes(b"image")
                return done(argv)

            with mock.patch.object(archive.subprocess, "run", side_effect=tool):
                archive.make_archive_file(archive.MACOS, app, image)
            self.assertEqual(staged, [("Applications", "GroundZero.app")])
            self.assertTrue(image.is_file())

    def test_a_create_that_leaves_no_image_is_an_error(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            with (
                mock.patch.object(archive.subprocess, "run", side_effect=lambda a, **_: done(a)),
                mock.patch.object(archive.os, "symlink"),
                self.assertRaisesRegex(archive.ArchiveError, "left no"),
            ):
                archive.make_disk_image(root / "GroundZero.app", root / "a.dmg")


if __name__ == "__main__":
    unittest.main()
