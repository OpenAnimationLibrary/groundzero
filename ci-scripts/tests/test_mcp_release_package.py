"""Qualify the release package script's own logic without building or running an application."""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import plistlib
import re
import sys
import tarfile
import tempfile
import unittest
import zipfile
from collections.abc import Callable, Mapping
from contextlib import redirect_stderr
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_release_package as package
import mcp_release_sbom as sbom


def write(path: Path, content: bytes = b"x") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(content)
    return path


class TemplateTests(unittest.TestCase):
    def test_identifier_follows_content_and_paths_not_order(self) -> None:
        """The id changes with a file's bytes, a rename or a new file, and nothing else."""
        with tempfile.TemporaryDirectory() as name:
            first = Path(name) / "first"
            write(first / "a" / "one.txt", b"1")
            write(first / "two.txt", b"2")
            baseline = package.template_identifier(first)
            second = Path(name) / "second"
            write(second / "two.txt", b"2")
            write(second / "a" / "one.txt", b"1")
            self.assertEqual(package.template_identifier(second), baseline)
            write(second / "a" / "one.txt", b"changed")
            self.assertNotEqual(package.template_identifier(second), baseline)
            write(second / "a" / "one.txt", b"1")
            (second / "a" / "one.txt").rename(second / "a" / "uno.txt")
            self.assertNotEqual(package.template_identifier(second), baseline)

    def test_install_writes_the_id_of_what_it_copied_and_leaves_junk_out(self) -> None:
        """stuff-template.id is the identifier of the installed template, without OS junk."""
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            write(root / "source" / "stuff" / "config" / "current.txt", b"strings")
            write(root / "source" / "stuff" / "config" / ".DS_Store", b"junk")
            write(root / "source" / "stuff" / "projects" / ".gitkeep", b"")
            resources = root / "Resources"
            resources.mkdir()
            with patch.object(package, "SOURCE", root / "source"):
                identifier = package.install_template(resources)
            template = resources / "stuff-template"
            self.assertTrue((template / "config" / "current.txt").is_file())
            self.assertTrue((template / "projects" / ".gitkeep").is_file())
            self.assertFalse((template / "config" / ".DS_Store").exists())
            self.assertEqual(identifier, package.template_identifier(template))
            recorded = (resources / "stuff-template.id").read_text(encoding="ascii")
            self.assertEqual(recorded, identifier + "\n")

    def test_a_link_in_the_template_is_refused(self) -> None:
        """An archive holds files only, so a link in stuff stops the package."""
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            write(root / "source" / "stuff" / "real.txt")
            (root / "source" / "stuff" / "link.txt").symlink_to("real.txt")
            (root / "Resources").mkdir()
            with patch.object(package, "SOURCE", root / "source"):
                with self.assertRaisesRegex(package.PackageError, "is a link"):
                    package.install_template(root / "Resources")


class NodeTests(unittest.TestCase):
    def test_an_archive_that_is_not_the_pinned_one_is_refused(self) -> None:
        """The SHA-256 pin decides: wrong bytes fail and name both digests."""
        with tempfile.TemporaryDirectory() as name:
            archive = write(Path(name) / "node.tar.gz", b"not node")
            with self.assertRaisesRegex(package.PackageError, "not the pinned Node.js"):
                package.verified_node_archive("macos", archive, Path(name))

    def test_the_pinned_archive_is_accepted(self) -> None:
        """An archive whose SHA-256 is the pin is returned as it is."""
        with tempfile.TemporaryDirectory() as name:
            archive = write(Path(name) / "node.tar.gz", b"pinned bytes")
            pin = {"macos": ("node.tar.gz", hashlib.sha256(b"pinned bytes").hexdigest())}
            with patch.dict(package.NODE_ARCHIVES, pin):
                found = package.verified_node_archive("macos", archive, Path(name))
            self.assertEqual(found, archive)

    def test_both_platforms_pin_a_sha256(self) -> None:
        """Each platform's pin is a 64-digit hexadecimal SHA-256 of a named archive."""
        for name, digest in package.NODE_ARCHIVES.values():
            self.assertIn(package.NODE_VERSION, name)
            self.assertRegex(digest, r"^[0-9a-f]{64}$")

    def test_a_tarball_unpacks_to_its_one_folder(self) -> None:
        """extract_node returns the single folder of the archive, links kept inside it."""
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            archive = root / "node.tar.gz"
            with tarfile.open(archive, "w:gz") as bundle:
                info = tarfile.TarInfo("node-v1/bin/node")
                info.size = 3
                bundle.addfile(info, io.BytesIO(b"bin"))
            found = package.extract_node(archive, root / "out")
            self.assertEqual(found.name, "node-v1")
            self.assertEqual((found / "bin" / "node").read_bytes(), b"bin")

    def test_an_archive_with_two_folders_is_refused(self) -> None:
        """Node's archives hold one folder; anything else is not what was pinned."""
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            archive = root / "node.zip"
            with zipfile.ZipFile(archive, "w") as bundle:
                bundle.writestr("one/a", b"a")
                bundle.writestr("two/b", b"b")
            with self.assertRaisesRegex(package.PackageError, "one Node.js folder"):
                package.extract_node(archive, root / "out")


class SealTests(unittest.TestCase):
    def test_the_macos_bundle_is_signed_as_a_whole_then_verified_as_a_download_is(self) -> None:
        application = Path("/tmp/GroundZero.app")
        with patch.object(package, "run") as run:
            package.seal_macos_bundle(application)
        commands = [call.args[0] for call in run.call_args_list]
        self.assertEqual(len(commands), 2)
        self.assertEqual(commands[0][:2], ["/usr/bin/codesign", "--force"])
        self.assertIn("--deep", commands[0])
        self.assertEqual(commands[0][commands[0].index("--sign") + 1], "-")
        self.assertEqual(commands[0][-1], str(application))
        self.assertEqual(
            commands[1], ["/usr/bin/codesign", "--verify", "--deep", "--strict", str(application)]
        )

    def test_the_bundle_is_sealed_after_everything_is_in_it_and_before_it_is_zipped(self) -> None:
        source = Path(package.__file__).read_text(encoding="utf-8")
        body = source[source.index("def package(") :]
        self.assertLess(body.index("write_release("), body.index("seal_macos_bundle("))
        self.assertLess(body.index("seal_macos_bundle("), body.index("make_archive("))


class LayoutTests(unittest.TestCase):
    def test_layouts_put_node_and_the_adapter_where_the_adapter_looks(self) -> None:
        """The adapter finds its application from mcp/dist/cli.js; node sits under mcp/node."""
        root = Path("/archive")
        mac = package.macos_layout(root)
        self.assertEqual(mac.root, root / "GroundZero.app")
        self.assertEqual(mac.mcp, root / "GroundZero.app/Contents/Resources/mcp")
        self.assertEqual(mac.node_target, mac.mcp / "node" / "bin" / "node")
        self.assertEqual(mac.executable.name, "OpenToonz")
        windows = package.windows_layout(root)
        self.assertEqual(windows.mcp, root / "GroundZero" / "mcp")
        self.assertEqual(windows.node_target, windows.mcp / "node" / "node.exe")
        self.assertEqual(windows.executable, root / "GroundZero" / "OpenToonz.exe")
        self.assertEqual(windows.resources, windows.root)


class ReleaseTests(unittest.TestCase):
    def test_release_json_has_exactly_the_agreed_keys_from_the_reported_identity(self) -> None:
        """schema, version, build_digest, protocol_version and adapter_version, nothing else."""
        with tempfile.TemporaryDirectory() as name:
            layout = package.macos_layout(Path(name))
            write(layout.mcp / "package.json", json.dumps({"version": "0.1.0"}).encode())
            identity = {"version": "1.8", "build_digest": "ab" * 32, "protocol_version": 6}
            package.write_release(layout, identity)
            record = json.loads((layout.mcp / "release.json").read_text(encoding="utf-8"))
        self.assertEqual(
            record,
            {
                "schema": 1,
                "version": "1.8",
                "build_digest": "ab" * 32,
                "protocol_version": 6,
                "adapter_version": "0.1.0",
            },
        )

    def test_release_json_records_the_minimum_macos_and_the_file_that_sets_it(self) -> None:
        """The macOS package adds minimum_system beside the five release facts."""
        with tempfile.TemporaryDirectory() as name:
            layout = package.macos_layout(Path(name))
            write(layout.mcp / "package.json", json.dumps({"version": "0.1.0"}).encode())
            identity = {"version": "1.8", "build_digest": "ab" * 32, "protocol_version": 6}
            minimum = package.MinimumSystem("27.2", "Contents/Frameworks/liblz4.1.dylib")
            package.write_release(layout, identity, minimum)
            record = json.loads((layout.mcp / "release.json").read_text(encoding="utf-8"))
        self.assertEqual(
            record,
            {
                "schema": 1,
                "version": "1.8",
                "build_digest": "ab" * 32,
                "protocol_version": 6,
                "adapter_version": "0.1.0",
                "minimum_system": {"version": "27.2", "file": "Contents/Frameworks/liblz4.1.dylib"},
            },
        )

    def test_zip_and_checksum_name_the_version_and_verify(self) -> None:
        """The Windows-style zip is named from the version; the .sha256 matches its bytes."""
        with tempfile.TemporaryDirectory() as name:
            layout = package.windows_layout(Path(name))
            write(layout.root / "OpenToonz.exe", b"exe")
            write(layout.mcp / "release.json", b"{}")
            with patch.object(package.sys, "platform", "win32"):
                archive = package.make_archive(layout, "1.8", Path(name))
            self.assertEqual(archive.name, "GroundZero-1.8-Windows-x64.zip")
            with zipfile.ZipFile(archive) as bundle:
                self.assertIn("GroundZero/OpenToonz.exe", bundle.namelist())
                self.assertIn("GroundZero/mcp/release.json", bundle.namelist())
            line = archive.with_name(archive.name + ".sha256").read_bytes()
            wanted = f"{package.sha256_file(archive)}  {archive.name}\n"
            self.assertEqual(line, wanted.encode("ascii"))

    def test_the_macos_archive_is_a_disk_image_made_from_a_copy_of_the_sealed_bundle(
        self,
    ) -> None:
        """ditto copies the bundle into a staging folder; hdiutil images that, never the bundle."""
        with tempfile.TemporaryDirectory() as name:
            layout = package.macos_layout(Path(name))
            write(layout.executable, b"program")
            commands: list[list[str]] = []

            def tool(argv: list[str], **_: object) -> package.subprocess.CompletedProcess[str]:
                commands.append(argv)
                if argv[1] == "create":
                    Path(argv[-1]).write_bytes(b"disk image")
                return package.subprocess.CompletedProcess(argv, 0, "", "")

            with (
                patch("mcp_release_archive.subprocess.run", side_effect=tool),
                patch("mcp_release_archive.os.symlink") as link,
            ):
                archive = package.make_archive(layout, "1.8", Path(name))
            self.assertEqual(archive.name, "GroundZero-1.8-macOS-arm64.dmg")
            copy, create = commands
            self.assertEqual(copy[0], "/usr/bin/ditto")
            self.assertEqual(copy[1], str(layout.root))
            self.assertEqual(Path(copy[2]).name, "GroundZero.app")
            self.assertNotEqual(Path(copy[2]).parent, layout.root.parent)
            self.assertEqual(create[:2], ["/usr/bin/hdiutil", "create"])
            self.assertEqual(create[create.index("-format") + 1], "UDZO")
            # HFS+ decomposes names, so stuff/doc/español fell out of the bundle's seal.
            self.assertEqual(create[create.index("-fs") + 1], "APFS")
            self.assertEqual(create[create.index("-volname") + 1], "GroundZero")
            self.assertEqual(Path(create[create.index("-srcfolder") + 1]), Path(copy[2]).parent)
            self.assertEqual(create[-1], str(archive))
            self.assertNotIn(str(layout.root), create, "hdiutil reads the copy, not the bundle")
            self.assertEqual(link.call_args.args[0], "/Applications")
            self.assertEqual(Path(link.call_args.args[1]).name, "Applications")
            self.assertEqual(Path(link.call_args.args[1]).parent, Path(copy[2]).parent)
            line = archive.with_name(archive.name + ".sha256").read_bytes()
            self.assertEqual(line, f"{package.sha256_file(archive)}  {archive.name}\n".encode())
            self.assertEqual(layout.executable.read_bytes(), b"program")

    def test_a_disk_image_that_cannot_be_made_stops_the_package(self) -> None:
        """hdiutil create is tried as often as the macOS workflow tries it, then packaging stops."""
        with tempfile.TemporaryDirectory() as name:
            layout = package.macos_layout(Path(name))
            write(layout.executable, b"program")

            def tool(argv: list[str], **_: object) -> package.subprocess.CompletedProcess[str]:
                code = 1 if argv[1] == "create" else 0
                return package.subprocess.CompletedProcess(argv, code, "", "Resource busy")

            with (
                patch("mcp_release_archive.subprocess.run", side_effect=tool) as run,
                patch("mcp_release_archive.os.symlink"),
                patch("mcp_release_archive.time.sleep") as sleep,
                redirect_stderr(io.StringIO()),
                self.assertRaisesRegex(package.PackageError, "hdiutil create.*Resource busy"),
            ):
                package.make_archive(layout, "1.8", Path(name))
            creates = [c for c in run.call_args_list if c.args[0][1] == "create"]
            self.assertEqual(len(creates), 10)
            self.assertEqual(sleep.call_count, 9)
            self.assertFalse((Path(name) / "GroundZero-1.8-macOS-arm64.dmg.sha256").exists())


class LinkTests(unittest.TestCase):
    def test_reject_links_names_the_link(self) -> None:
        """A link anywhere below the folder stops the package, naming it."""
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            write(root / "real.txt")
            package.reject_links(root)
            (root / "link").symlink_to("real.txt")
            with self.assertRaisesRegex(package.PackageError, "link"):
                package.reject_links(root)


class LeaveOutTests(unittest.TestCase):
    """Qt Virtual Keyboard is GPL v3 or commercial only: the package leaves it out."""

    MAC = (
        "Contents/Frameworks/QtVirtualKeyboard.framework/Versions/5/QtVirtualKeyboard",
        "Contents/PlugIns/platforminputcontexts/libqtvirtualkeyboardplugin.dylib",
        "Contents/PlugIns/virtualkeyboard/libqtvirtualkeyboard_pinyin.dylib",
        "Contents/PlugIns/virtualkeyboard/libqtvirtualkeyboard_thai.dylib",
    )
    KEPT = (
        "Contents/MacOS/OpenToonz",
        "Contents/Frameworks/QtGui.framework/Versions/5/QtGui",
        "Contents/PlugIns/platforms/libqcocoa.dylib",
    )
    WINDOWS = (
        "Qt5VirtualKeyboard.dll",
        "platforminputcontexts/qtvirtualkeyboardplugin.dll",
        "virtualkeyboard/qtvirtualkeyboard_hangul.dll",
        "virtualkeyboard/qtvirtualkeyboard_pinyin.dll",
    )

    def test_the_framework_the_plugin_and_the_plugin_folders_are_removed_and_nothing_else(
        self,
    ) -> None:
        with tempfile.TemporaryDirectory() as name:
            app = Path(name) / "GroundZero.app"
            for relative in (*self.MAC, *self.KEPT):
                write(app / relative)
            framework = app / "Contents/Frameworks/QtVirtualKeyboard.framework"
            (framework / "QtVirtualKeyboard").symlink_to("Versions/5/QtVirtualKeyboard")
            removed = package.leave_out(app)
            self.assertEqual(
                sorted(removed),
                [
                    "Contents/Frameworks/QtVirtualKeyboard.framework",
                    "Contents/PlugIns/platforminputcontexts/libqtvirtualkeyboardplugin.dylib",
                    "Contents/PlugIns/virtualkeyboard",
                ],
            )
            for relative in self.KEPT:
                self.assertTrue((app / relative).is_file(), relative)
            self.assertFalse((app / "Contents/PlugIns/platforminputcontexts").exists())
            self.assertFalse((app / "Contents/PlugIns/virtualkeyboard").exists())
            self.assertFalse(framework.exists())
            package.require_left_out_absent(app)

    def test_the_dlls_and_plugin_folders_of_windows_are_removed_and_nothing_else(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            app = Path(name) / "GroundZero"
            for relative in (
                *self.WINDOWS,
                "OpenToonz.exe",
                "Qt5Gui.dll",
                "platforms/qwindows.dll",
            ):
                write(app / relative)
            package.leave_out(app)
            self.assertEqual(
                sorted(p.relative_to(app).as_posix() for p in app.rglob("*") if p.is_file()),
                ["OpenToonz.exe", "Qt5Gui.dll", "platforms/qwindows.dll"],
            )
            self.assertFalse((app / "virtualkeyboard").exists())
            self.assertFalse((app / "platforminputcontexts").exists())
            package.require_left_out_absent(app)

    def test_a_plugin_folder_that_holds_another_plugin_stays(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            app = Path(name) / "GroundZero"
            write(app / "platforminputcontexts" / "qtvirtualkeyboardplugin.dll")
            write(app / "platforminputcontexts" / "other.dll")
            package.leave_out(app)
            self.assertEqual(
                [p.name for p in (app / "platforminputcontexts").iterdir()], ["other.dll"]
            )

    def test_a_link_is_removed_and_what_it_points_to_is_not_followed(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            app = Path(name) / "GroundZero"
            outside = write(Path(name) / "outside" / "keep.txt")
            app.mkdir()
            (app / "virtualkeyboard").symlink_to(outside.parent)
            self.assertEqual(package.leave_out(app), ["virtualkeyboard"])
            self.assertFalse((app / "virtualkeyboard").is_symlink())
            self.assertTrue(outside.is_file())

    def test_a_package_that_still_holds_it_is_refused_with_the_paths_and_the_reason(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            app = Path(name) / "GroundZero"
            write(app / "OpenToonz.exe")
            write(app / "Qt5VirtualKeyboard.dll")
            with self.assertRaisesRegex(package.PackageError, "Qt Virtual Keyboard.*Qt5Virtual"):
                package.require_left_out_absent(app)

    def test_the_macos_package_leaves_it_out_between_the_deployment_and_the_closure(self) -> None:
        """The framework's dependencies must not be rewritten, verified or copied back."""
        source = Path(package.__file__).read_text(encoding="utf-8")
        body = source.split("def prepare_macos", 1)[1].split("\ndef ", 1)[0]
        self.assertLess(body.index("run(deploy)"), body.index("leave_out(layout.root)"))
        self.assertLess(body.index("leave_out(layout.root)"), body.index("for step in (rewrite"))
        windows = source.split("def prepare_windows", 1)[1].split("\ndef ", 1)[0]
        self.assertIn("leave_out(layout.root)", windows)
        whole = source.split("def package(", 1)[1].split("\ndef ", 1)[0]
        self.assertLess(whole.index("require_left_out_absent"), whole.index("read_identity"))


class UnlinkedFrameworkTests(unittest.TestCase):
    """Qt Quick and Qt QML Models go when nothing but the left-out keyboard linked them."""

    MACH_O = b"\xcf\xfa\xed\xfe"
    FRAMEWORKS = "Contents/Frameworks"

    def bundle(self, root: Path, links: dict[str, tuple[str, ...]]) -> Path:
        """An application whose images are the keys of `links`, each linking what its value says."""
        app = root / "GroundZero.app"
        for relative in links:
            write(app / relative, self.MACH_O)
        return app

    @staticmethod
    def reader(
        links: Mapping[str, tuple[str, ...]], app: Path
    ) -> Callable[[Path], tuple[str, ...]]:
        """A reader of the dylib names an image links, answered from the table."""

        def dependencies(image: Path) -> tuple[str, ...]:
            return links[image.relative_to(app).as_posix()]

        return dependencies

    def own(self, name: str) -> str:
        return f"@executable_path/../Frameworks/{name}.framework/Versions/5/{name}"

    def links(self, plugin: tuple[str, ...] = ()) -> dict[str, tuple[str, ...]]:
        """An application that links Qt QML and not Qt Quick, with a plugin that links `plugin`."""
        table = {
            "Contents/MacOS/OpenToonz": (self.own("QtQml"), self.own("QtCore")),
            f"{self.FRAMEWORKS}/QtQml.framework/Versions/5/QtQml": (self.own("QtQml"),),
            f"{self.FRAMEWORKS}/QtQuick.framework/Versions/5/QtQuick": (
                self.own("QtQuick"),
                self.own("QtQmlModels"),
                self.own("QtQml"),
            ),
            f"{self.FRAMEWORKS}/QtQmlModels.framework/Versions/5/QtQmlModels": (
                self.own("QtQmlModels"),
                self.own("QtQml"),
            ),
        }
        if plugin:
            table["Contents/PlugIns/platforms/libqwebgl.dylib"] = plugin
        return table

    def test_frameworks_nothing_links_are_removed_in_the_order_of_their_chain(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            links = self.links()
            app = self.bundle(Path(name), links)
            removed = package.drop_unlinked_frameworks(app, dependencies=self.reader(links, app))
            self.assertEqual(
                removed,
                [
                    f"{self.FRAMEWORKS}/QtQuick.framework",
                    f"{self.FRAMEWORKS}/QtQmlModels.framework",
                ],
            )
            self.assertFalse((app / self.FRAMEWORKS / "QtQuick.framework").exists())
            self.assertFalse((app / self.FRAMEWORKS / "QtQmlModels.framework").exists())
            self.assertTrue((app / self.FRAMEWORKS / "QtQml.framework").is_dir())

    def test_a_plugin_that_links_them_keeps_both(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            plugin = (self.own("QtQuick"), self.own("QtQmlModels"), self.own("QtQml"))
            links = self.links(plugin)
            app = self.bundle(Path(name), links)
            removed = package.drop_unlinked_frameworks(app, dependencies=self.reader(links, app))
            self.assertEqual(removed, [])
            self.assertTrue((app / self.FRAMEWORKS / "QtQuick.framework").is_dir())
            self.assertTrue((app / self.FRAMEWORKS / "QtQmlModels.framework").is_dir())

    def test_a_framework_that_only_the_other_one_links_goes_with_it(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            links = self.links((self.own("QtQmlModels"),))
            app = self.bundle(Path(name), links)
            removed = package.drop_unlinked_frameworks(app, dependencies=self.reader(links, app))
            self.assertEqual(removed, [f"{self.FRAMEWORKS}/QtQuick.framework"])
            self.assertTrue((app / self.FRAMEWORKS / "QtQmlModels.framework").is_dir())

    def test_an_application_without_them_is_left_alone(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            links: dict[str, tuple[str, ...]] = {"Contents/MacOS/OpenToonz": (self.own("QtCore"),)}
            app = self.bundle(Path(name), links)
            self.assertEqual(
                package.drop_unlinked_frameworks(app, dependencies=self.reader(links, app)), []
            )

    def test_the_macos_package_drops_them_between_the_leaving_out_and_the_closure(self) -> None:
        source = Path(package.__file__).read_text(encoding="utf-8")
        body = source.split("def prepare_macos", 1)[1].split("\ndef ", 1)[0]
        self.assertLess(
            body.index("leave_out(layout.root)"),
            body.index("drop_unlinked_frameworks(layout.root)"),
        )
        self.assertLess(
            body.index("drop_unlinked_frameworks(layout.root)"), body.index("for step in (rewrite")
        )


class FfmpegTests(unittest.TestCase):
    """The ffmpeg and ffprobe programs of the macOS package, without Homebrew or an application."""

    VERSION_OUTPUT = (
        "ffmpeg version 8.1.2 Copyright (c) 2000-2026 the FFmpeg developers\n"
        "built with Apple clang version 21.0.0\n"
        "libavutil      60. 26.102 / 60. 26.102\n"
        "libavcodec     62. 28.102 / 62. 28.102\n"
        "libavformat    62. 12.102 / 62. 12.102\n"
        "libswscale      9.  5.102 /  9.  5.102\n"
    )
    BUNDLED = {
        "libavutil": "60.26.102",
        "libavcodec": "62.28.102",
        "libavformat": "62.12.102",
        "libswscale": "9.5.102",
    }

    def bundle(self, root: Path) -> Path:
        """An application folder whose Frameworks hold the libraries the version report names and
        whose Resources/ffmpeg holds the two programs."""
        app = root / "GroundZero.app"
        for name, major in (
            ("libavutil", 60),
            ("libavcodec", 62),
            ("libavformat", 62),
            ("libswscale", 9),
        ):
            write(app / "Contents" / "Frameworks" / f"{name}.{major}.dylib")
        for name in package.FFMPEG_PROGRAMS:
            write(app / "Contents" / "Resources" / "ffmpeg" / name)
        return app

    def version_of(self, dylib: Path) -> str:
        return self.BUNDLED[dylib.name.split(".")[0]]

    def keg(self, root: Path, release: str = "8.1.2") -> Path:
        """A Homebrew prefix with the FFmpeg keg linked into opt, and its lib folder."""
        brew = root / "brew"
        for name in package.FFMPEG_PROGRAMS:
            write(brew / "Cellar" / "ffmpeg" / release / "bin" / name, b"program " + name.encode())
        (brew / "opt").mkdir(parents=True)
        (brew / "opt" / "ffmpeg").symlink_to(brew / "Cellar" / "ffmpeg" / release)
        (brew / "lib").mkdir()
        return brew

    def test_the_report_reads_the_release_and_each_library_as_built_and_loaded(self) -> None:
        report = package.parse_ffmpeg_report(self.VERSION_OUTPUT)
        self.assertEqual(report.version, "8.1.2")
        self.assertEqual(report.libraries["libswscale"], ("9.5.102", "9.5.102"))
        probe = package.parse_ffmpeg_report("ffprobe version 8.1.2 Copyright\n")
        self.assertEqual((probe.version, probe.libraries), ("8.1.2", {}))

    def test_output_with_no_version_line_is_refused(self) -> None:
        with self.assertRaisesRegex(package.PackageError, "no version line"):
            package.parse_ffmpeg_report("command not found\n")

    def test_both_programs_are_copied_from_the_keg_the_libraries_come_from(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            brew = self.keg(root, "8.1.2_1")
            resources = root / "Resources"
            resources.mkdir()
            layout = package.Layout("x", root, resources, root / "exe", root / "node", "x")
            arguments = argparse.Namespace(library_roots=[brew / "lib"])
            release = package.add_ffmpeg(layout, arguments)
            self.assertEqual(release, "8.1.2", "the keg's revision suffix is not the release")
            for program in package.FFMPEG_PROGRAMS:
                copied = resources / package.FFMPEG_FOLDER / program
                self.assertEqual(copied.read_bytes(), b"program " + program.encode())
                self.assertTrue(copied.stat().st_mode & 0o100, "the program is not executable")
                self.assertFalse(copied.is_symlink())

    def test_a_host_without_the_homebrew_programs_is_refused_with_the_fix(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            resources = root / "Resources"
            resources.mkdir()
            layout = package.Layout("x", root, resources, root / "exe", root / "node", "x")
            arguments = argparse.Namespace(library_roots=[root / "nowhere" / "lib"])
            with self.assertRaisesRegex(package.PackageError, "brew install ffmpeg"):
                package.add_ffmpeg(layout, arguments)
            self.assertFalse((resources / package.FFMPEG_FOLDER).exists())

    def test_a_program_that_still_points_at_the_build_host_is_refused(self) -> None:
        folder = Path("/unused")
        for host in (
            "/opt/homebrew/opt/ffmpeg/lib/libavcodec.62.dylib",
            "/usr/local/lib/libx.dylib",
        ):
            links = {
                "ffmpeg": (
                    "@loader_path/../../Frameworks/libavcodec.62.dylib",
                    "/usr/lib/libz.1.dylib",
                ),
                "ffprobe": (host,),
            }
            with self.assertRaisesRegex(package.PackageError, f"ffprobe.*{host}"):
                package.require_ffmpeg_closed(folder, lambda path, links=links: links[path.name])

    def test_programs_that_link_only_the_bundle_and_the_system_pass(self) -> None:
        links = (
            "@loader_path/../../Frameworks/libavcodec.62.dylib",
            "/System/Library/X",
            "/usr/lib/a",
        )
        package.require_ffmpeg_closed(Path("/unused"), lambda path: links)

    def check(self, app: Path, release: str = "8.1.2", output: str | None = None) -> dict:
        report = package.parse_ffmpeg_report(output or self.VERSION_OUTPUT)
        return package.require_matching_ffmpeg(
            app,
            release,
            report_of=lambda program: report,
            version_of=self.version_of,
            dependencies=lambda program: ("@loader_path/../../Frameworks/libavcodec.62.dylib",),
        )

    def test_programs_of_the_release_and_the_bundled_library_versions_pass(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            proven = self.check(self.bundle(Path(name)))
        self.assertEqual(proven["ffmpeg_release"], "8.1.2")
        self.assertIn("libavcodec", proven["ffmpeg_libraries"])

    def test_a_program_of_another_release_than_its_libraries_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            with self.assertRaisesRegex(package.PackageError, "reports release 8.1.2.*are 8.0"):
                self.check(self.bundle(Path(name)), release="8.0")

    def test_a_library_bundled_at_another_version_than_the_program_loads_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            app = self.bundle(Path(name))
            output = self.VERSION_OUTPUT.replace(
                "62. 28.102 / 62. 28.102", "62. 27.100 / 62. 27.100"
            )
            with self.assertRaisesRegex(package.PackageError, "libavcodec.*62.27.100.*62.28.102"):
                self.check(app, output=output)

    def test_a_program_built_against_other_headers_than_it_loads_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            app = self.bundle(Path(name))
            output = self.VERSION_OUTPUT.replace(
                "60. 26.102 / 60. 26.102", "60. 25.100 / 60. 26.102"
            )
            with self.assertRaisesRegex(package.PackageError, "built against 60.25.100"):
                self.check(app, output=output)

    def test_a_reported_library_the_bundle_does_not_hold_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            app = self.bundle(Path(name))
            output = self.VERSION_OUTPUT + "libavfilter    11. 14.102 / 11. 14.102\n"
            with self.assertRaisesRegex(package.PackageError, "libavfilter.*Frameworks holds"):
                self.check(app, output=output)

    def test_a_report_with_no_libraries_proves_nothing_and_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            with self.assertRaisesRegex(package.PackageError, "proved nothing"):
                self.check(self.bundle(Path(name)), output="ffmpeg version 8.1.2 Copyright\n")

    def test_the_package_adds_the_programs_before_the_closure_and_proves_them_after(self) -> None:
        source = Path(package.__file__).read_text(encoding="utf-8")
        body = source.split("def prepare_macos", 1)[1].split("\ndef ", 1)[0]
        self.assertLess(
            body.index("drop_unlinked_frameworks(layout.root)"),
            body.index("add_ffmpeg(layout, arguments)"),
        )
        self.assertLess(
            body.index("add_ffmpeg(layout, arguments)"), body.index("for step in (rewrite")
        )
        whole = source.split("def package(", 1)[1].split("\ndef ", 1)[0]
        self.assertLess(whole.index('"--verify"'), whole.index("require_matching_ffmpeg"))
        self.assertLess(whole.index("require_matching_ffmpeg"), whole.index("read_identity"))
        self.assertNotIn(
            "add_ffmpeg(", source.split("def prepare_windows", 1)[1].split("\ndef ", 1)[0]
        )


class MinimumSystemTests(unittest.TestCase):
    """The application declares the highest macOS its bundled Mach-O files need (W8-89)."""

    MACH_O = b"\xcf\xfa\xed\xfe"
    FAT = b"\xca\xfe\xba\xbe"
    ID_DYLIB = (
        "      cmd LC_ID_DYLIB\n  cmdsize 48\n         name @rpath/lib.dylib (offset 24)\n"
        "   time stamp 1 Thu Jan  1 01:00:01 1970\n      current version 5.0.0\n"
        "compatibility version 1.0.0\n"
    )
    SOURCE_VERSION = "      cmd LC_SOURCE_VERSION\n  cmdsize 16\n  version 0.0\n"

    @staticmethod
    def build_version(minos: str, platform: str = "1") -> str:
        return (
            "      cmd LC_BUILD_VERSION\n  cmdsize 32\n"
            f" platform {platform}\n    minos {minos}\n      sdk 27.2\n   ntools 1\n"
            "     tool 3\n  version 27106.1\n"
        )

    @staticmethod
    def legacy(version: str) -> str:
        return f"      cmd LC_VERSION_MIN_MACOSX\n  cmdsize 16\n  version {version}\n  sdk 11.0\n"

    def listing(self, *commands: str) -> str:
        """The text of otool -l for one slice, around the load commands given."""
        body = (self.ID_DYLIB, *commands, self.SOURCE_VERSION)
        return "".join(f"Load command {n}\n{text}" for n, text in enumerate(body))

    def universal(self, **slices: str) -> str:
        """The text of otool -l for a universal file: each slice under its architecture."""
        return "".join(f"lib.dylib (architecture {a}):\n{text}" for a, text in slices.items())

    def bundle(self, root: Path, files: dict[str, str | bytes]) -> tuple[Path, dict[str, str]]:
        """An application holding the files; a str is a Mach-O file whose otool -l is that text."""
        app = root / "GroundZero.app"
        output: dict[str, str] = {}
        for relative, content in files.items():
            if isinstance(content, str):
                write(app / relative, self.MACH_O)
                output[relative] = content
            else:
                write(app / relative, content)
        return app, output

    @staticmethod
    def reader(app: Path, output: dict[str, str]) -> Callable[[Path], str]:
        """A reader of otool -l that knows the Mach-O files only: any other file would fail."""

        def load_commands(image: Path) -> str:
            return output[image.relative_to(app).as_posix()]

        return load_commands

    def info(self, **values: object) -> bytes:
        return plistlib.dumps(
            {"CFBundleName": "GroundZero", "NSHighResolutionCapable": True, **values}
        )

    def test_each_kind_of_declaration_is_read_and_nothing_else(self) -> None:
        """LC_BUILD_VERSION minos and LC_VERSION_MIN_MACOSX version count; other versions do not."""
        read = package.parse_minimum_systems
        self.assertEqual(read(self.listing(self.build_version("27.2"))), ["27.2"])
        self.assertEqual(read(self.listing(self.build_version("26.0.1"))), ["26.0.1"])
        self.assertEqual(read(self.listing(self.legacy("10.15"))), ["10.15"])
        self.assertEqual(read(self.listing()), [])
        self.assertEqual(read(self.listing(self.build_version("17.0", platform="2"))), [])
        self.assertEqual(read("notes.txt: is not an object file\n"), [])

    def test_a_universal_file_counts_its_arm64_slices_only(self) -> None:
        """The archive is arm64: an x86_64 slice, however new, says nothing about it."""
        read = package.parse_minimum_systems
        both = self.universal(
            x86_64=self.listing(self.build_version("99.0")),
            arm64=self.listing(self.build_version("26.5")),
        )
        self.assertEqual(read(both), ["26.5"])
        three = self.universal(
            arm64=self.listing(self.build_version("26.5")),
            arm64e=self.listing(self.build_version("27.0")),
            x86_64=self.listing(self.legacy("10.9")),
        )
        self.assertEqual(read(three), ["26.5", "27.0"])
        self.assertEqual(read(self.universal(x86_64=self.listing(self.build_version("14.0")))), [])

    def test_the_highest_of_the_files_wins_and_names_the_file(self) -> None:
        """Files at 26.0 and 27.2, a universal one and files that are not Mach-O give 27.2."""
        files: dict[str, str | bytes] = {
            "Contents/MacOS/OpenToonz": self.listing(self.build_version("26.0")),
            "Contents/Frameworks/libB.dylib": self.listing(self.build_version("27.2")),
            "Contents/Frameworks/libA.dylib": self.listing(self.build_version("27.2")),
            "Contents/Frameworks/libFat.dylib": self.universal(
                arm64=self.listing(self.build_version("26.5")),
                x86_64=self.listing(self.build_version("99.0")),
            ),
            "Contents/Resources/mcp/package.json": b'{"version": "0.1.0"}',
            "Contents/Resources/NOTICES": b"licences",
            "Contents/Info.plist": self.info(),
        }
        with tempfile.TemporaryDirectory() as name:
            app, output = self.bundle(Path(name), files)
            (app / "Contents/Frameworks/libLink.dylib").symlink_to("libA.dylib")
            found = package.bundled_minimum_system(app, self.reader(app, output))
        self.assertEqual(found, package.MinimumSystem("27.2", "Contents/Frameworks/libA.dylib"))

    def test_versions_compare_as_numbers_not_as_text(self) -> None:
        """10.15 is newer than 10.9, and 27.2 equals 27.2.0."""
        files: dict[str, str | bytes] = {
            "Contents/MacOS/a": self.listing(self.legacy("10.9")),
            "Contents/MacOS/b": self.listing(self.legacy("10.15")),
            "Contents/MacOS/c": self.listing(self.legacy("10.15.0")),
        }
        with tempfile.TemporaryDirectory() as name:
            app, output = self.bundle(Path(name), files)
            found = package.bundled_minimum_system(app, self.reader(app, output))
        self.assertEqual(found, package.MinimumSystem("10.15", "Contents/MacOS/b"))

    def test_the_bundled_node_and_the_adapters_addons_count(self) -> None:
        """Files added after the deployment, such as Node.js, are read like the rest."""
        files: dict[str, str | bytes] = {
            "Contents/MacOS/OpenToonz": self.listing(self.build_version("27.0")),
            "Contents/Resources/mcp/node/bin/node": self.listing(self.build_version("28.1")),
            "Contents/Resources/mcp/node_modules/x/build/x.node": self.listing(
                self.build_version("27.2")
            ),
        }
        with tempfile.TemporaryDirectory() as name:
            app, output = self.bundle(Path(name), files)
            found = package.bundled_minimum_system(app, self.reader(app, output))
        self.assertEqual(found.file, "Contents/Resources/mcp/node/bin/node")
        self.assertEqual(found.version, "28.1")

    def test_a_bundle_that_declares_no_minimum_is_refused(self) -> None:
        """Nothing to read proves nothing: the package stops instead of keeping the old value."""
        files: dict[str, str | bytes] = {
            "Contents/MacOS/OpenToonz": self.listing(),
            "Contents/Frameworks/libFat.dylib": self.universal(x86_64=self.listing()),
        }
        with tempfile.TemporaryDirectory() as name:
            app, output = self.bundle(Path(name), files)
            with self.assertRaisesRegex(package.PackageError, "declares a minimum macOS"):
                package.bundled_minimum_system(app, self.reader(app, output))

    def test_a_declaration_that_is_not_a_version_is_refused(self) -> None:
        for bad in ("27", "next", "27.2-beta"):
            with self.subTest(bad=bad), self.assertRaisesRegex(package.PackageError, "not a macOS"):
                package.parse_minimum_systems(self.listing(self.build_version(bad)))
        with self.assertRaisesRegex(package.PackageError, "no minos field"):
            package.parse_minimum_systems(
                self.listing("      cmd LC_BUILD_VERSION\n  cmdsize 32\n platform 1\n")
            )

    def prepared(
        self, root: Path, info: bytes | None, highest: str = "27.2"
    ) -> tuple[Path, Callable[[Path], str]]:
        """An application with files at 26.0 and `highest`, and the reader of their otool -l."""
        files: dict[str, str | bytes] = {
            "Contents/MacOS/OpenToonz": self.listing(self.build_version("26.0")),
            "Contents/Frameworks/liblz4.1.dylib": self.listing(self.build_version(highest)),
        }
        if info is not None:
            files["Contents/Info.plist"] = info
        app, output = self.bundle(root, files)
        return app, self.reader(app, output)

    def raised(self, info: bytes | None) -> tuple[package.MinimumSystem, bytes]:
        """Raise the minimum of a prepared application; return the result and the plist."""
        with tempfile.TemporaryDirectory() as name:
            app, load_commands = self.prepared(Path(name), info)
            found = package.raise_minimum_system(app, load_commands)
            return found, (app / "Contents/Info.plist").read_bytes()

    def test_a_plist_without_a_minimum_gets_the_highest_and_keeps_its_other_keys(self) -> None:
        found, written = self.raised(self.info())
        self.assertEqual(found, package.MinimumSystem("27.2", "Contents/Frameworks/liblz4.1.dylib"))
        self.assertEqual(
            plistlib.loads(written),
            {
                "CFBundleName": "GroundZero",
                "NSHighResolutionCapable": True,
                "LSMinimumSystemVersion": "27.2",
            },
        )

    def test_a_lower_minimum_is_raised_and_a_binary_plist_stays_binary(self) -> None:
        for fmt in (plistlib.FMT_XML, plistlib.FMT_BINARY):
            with self.subTest(fmt=fmt):
                info = plistlib.dumps({"LSMinimumSystemVersion": "26.0"}, fmt=fmt)
                found, written = self.raised(info)
                self.assertEqual(found.version, "27.2")
                self.assertEqual(plistlib.loads(written), {"LSMinimumSystemVersion": "27.2"})
                self.assertEqual(written.startswith(b"bplist"), fmt == plistlib.FMT_BINARY)

    def test_a_higher_minimum_is_kept_and_the_plist_names_itself(self) -> None:
        info = self.info(LSMinimumSystemVersion="28.0")
        found, written = self.raised(info)
        self.assertEqual(found, package.MinimumSystem("28.0", "Contents/Info.plist"))
        self.assertEqual(written, info)

    def test_a_plist_that_cannot_be_read_or_raised_stops_the_package(self) -> None:
        """A lower minimum the packager cannot raise would start the app on a macOS too old."""
        for broken in (None, b"not a plist"):
            with (
                self.subTest(info=broken),
                self.assertRaisesRegex(
                    package.PackageError, r"cannot be read as an Info\.plist.*27\.2.*liblz4"
                ),
            ):
                self.raised(broken)
        for odd, message in ((26, "not text"), ("soon", "not a macOS version")):
            with self.subTest(declared=odd), self.assertRaisesRegex(package.PackageError, message):
                self.raised(self.info(LSMinimumSystemVersion=odd))
        with tempfile.TemporaryDirectory() as name:
            info = self.info(LSMinimumSystemVersion="26.0")
            app, load_commands = self.prepared(Path(name), info)
            with patch.object(Path, "write_bytes", side_effect=OSError("read-only")):
                with self.assertRaisesRegex(
                    package.PackageError, r"declares 26\.0.*cannot be raised to 27\.2.*liblz4"
                ):
                    package.raise_minimum_system(app, load_commands)
            self.assertEqual((app / "Contents/Info.plist").read_bytes(), info)

    def test_a_plist_that_does_not_keep_the_value_stops_the_package(self) -> None:
        """The value is read back from the file; a write that changed nothing is not accepted."""
        with tempfile.TemporaryDirectory() as name:
            app, load_commands = self.prepared(Path(name), self.info())
            same = self.info()
            with patch.object(package.plistlib, "dumps", return_value=same):
                with self.assertRaisesRegex(
                    package.PackageError, "reads LSMinimumSystemVersion None"
                ):
                    package.raise_minimum_system(app, load_commands)

    def test_the_package_reads_every_file_after_the_bundle_is_complete_on_macos_only(self) -> None:
        """Node.js is added after the deployment, so the files are read after install_adapter."""
        source = Path(package.__file__).read_text(encoding="utf-8")
        whole = source.split("def package(", 1)[1].split("\ndef ", 1)[0]
        self.assertLess(whole.index("install_adapter"), whole.index("raise_minimum_system"))
        self.assertLess(whole.index('"--verify"'), whole.index("raise_minimum_system"))
        self.assertLess(whole.index("raise_minimum_system"), whole.index("read_identity"))
        self.assertLess(whole.index("read_identity"), whole.index("write_release"))
        self.assertIn("write_release(layout, identity, minimum)", whole)
        macos = whole.split('if platform == "macos":\n            closure', 1)[1]
        self.assertLess(macos.index("raise_minimum_system"), macos.index("require_left_out_absent"))
        for other in ("prepare_windows", "make_archive"):
            self.assertNotIn("minimum", source.split(f"def {other}", 1)[1].split("\ndef ", 1)[0])

    @unittest.skipUnless(Path("/usr/bin/otool").exists(), "needs the macOS otool")
    def test_the_real_otool_output_is_read(self) -> None:
        """A system program lists a minimum in the format the parser reads."""
        found = package.parse_minimum_systems(package.otool_load_commands(Path("/usr/bin/true")))
        self.assertTrue(found)
        for version in found:
            self.assertRegex(version, r"^\d+\.\d+(\.\d+)?$")


class TestOnlyProgramTests(unittest.TestCase):
    def test_the_macos_workflow_fails_when_the_application_holds_a_test_only_program(self) -> None:
        """The build keeps these programs out of the application; the disk image step checks it."""
        workflow = package.SOURCE / ".github" / "workflows" / "workflow_macos.yml"
        text = workflow.read_text(encoding="utf-8")
        step = text.split("- name: Create Artifact", 1)[1].split("hdiutil", 1)[0]
        for name in package.TEST_ONLY:
            self.assertIn(name, step, f"{name} is not checked before the disk image is made")
        self.assertNotIn("rm -f", step, "the step must fail on a test-only program, not hide it")


class BundleInfoTests(unittest.TestCase):
    def test_the_application_is_named_for_the_product_and_keeps_its_executable(self) -> None:
        """Finder and the menu bar show GroundZero; the executable, which tools find, stays."""
        template = package.SOURCE / "toonz" / "cmake" / "BundleInfo.plist.in"
        info = plistlib.loads(template.read_bytes())
        self.assertEqual(info["CFBundleName"], "GroundZero")
        self.assertEqual(info["CFBundleDisplayName"], "GroundZero")
        self.assertEqual(info["CFBundleExecutable"], "OpenToonz")
        for key in ("NSCameraUsageDescription", "NSMicrophoneUsageDescription"):
            self.assertTrue(info[key].startswith("GroundZero "), key)


class BillOfMaterialsTests(unittest.TestCase):
    build = Path(tempfile.gettempdir())

    def arguments(self, notices: Path | None, bill: Path | None) -> argparse.Namespace:
        return argparse.Namespace(
            notices=notices, sbom=bill, library_roots=None, build_tree=Path(self.build)
        )

    def layout(self, root: Path) -> package.Layout:
        resources = root / "Resources"
        resources.mkdir()
        return package.Layout("x", root, resources, root / "exe", root / "node", "x")

    def test_both_documents_are_made_when_none_is_given(self) -> None:
        made = sbom.Documents("made notices\n", {"bomFormat": "CycloneDX"})
        with tempfile.TemporaryDirectory() as name:
            layout = self.layout(Path(name))
            with patch.object(package, "generate", return_value=made) as call:
                package.add_extras(layout, self.arguments(None, None), "macos", "1.8")
            self.assertEqual((layout.resources / "NOTICES").read_text(), "made notices\n")
            written = json.loads((layout.resources / "sbom.json").read_text())
            self.assertEqual(written, {"bomFormat": "CycloneDX"})
        self.assertEqual(call.call_args.kwargs["version"], "1.8")
        self.assertEqual(call.call_args.kwargs["node"].version, package.NODE_VERSION)
        self.assertEqual(call.call_args.kwargs["build_tree"], self.build.resolve())

    def test_given_documents_are_copied_and_nothing_is_made(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            given = write(root / "mine.txt", b"my notices")
            bill = write(root / "mine.json", b"{}")
            layout = self.layout(root)
            with patch.object(package, "generate") as call:
                package.add_extras(layout, self.arguments(given, bill), "macos", "1.8")
            self.assertEqual((layout.resources / "NOTICES").read_text(), "my notices")
            self.assertEqual((layout.resources / "sbom.json").read_text(), "{}")
        call.assert_not_called()

    def test_only_the_missing_document_is_made(self) -> None:
        made = sbom.Documents("made notices\n", {"bomFormat": "CycloneDX"})
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            bill = write(root / "mine.json", b"{}")
            layout = self.layout(root)
            with patch.object(package, "generate", return_value=made):
                package.add_extras(layout, self.arguments(None, bill), "windows", "1.8")
            self.assertEqual((layout.resources / "NOTICES").read_text(), "made notices\n")
            self.assertEqual((layout.resources / "sbom.json").read_text(), "{}")

    def test_the_package_pins_the_node_the_bill_names(self) -> None:
        """The bill's Node.js release is read from the package's own pins, per platform."""
        self.assertEqual(set(package.NODE_ARCHIVES), {"macos", "windows"})
        for platform, (archive, digest) in package.NODE_ARCHIVES.items():
            self.assertIn(package.NODE_VERSION, archive, platform)
            self.assertEqual(len(digest), 64)


class WindowsFfmpegTests(unittest.TestCase):
    """The Windows package carries the pinned FFmpeg build beside OpenToonz.exe (W8-113)."""

    GYAN_OUTPUT = (
        "{name} version 9.0.2-essentials_build-www.gyan.dev Copyright (c) 2000-2025 the FFmpeg "
        "developers\nbuilt with gcc 14.2.0 (Rev1, Built by MSYS2 project)\n"
    )

    def folder(self, root: Path, *, leave_out: str = "") -> Path:
        """What the workflow extracts from the pinned archive: the two programs and LICENSE."""
        folder = root / "ffmpeg-package"
        for name in ("ffmpeg.exe", "ffprobe.exe", "LICENSE"):
            if name != leave_out:
                write(folder / name, f"content of {name}".encode())
        return folder

    def report_of(self, program: Path) -> package.FfmpegReport:
        stem = program.stem
        return package.parse_ffmpeg_report(self.GYAN_OUTPUT.format(name=stem))

    def test_the_pin_names_one_release_and_its_archive_and_digest(self) -> None:
        pinned = package.FFMPEG_WINDOWS
        self.assertEqual(pinned.archive, f"ffmpeg-{pinned.version}-essentials_build.7z")
        self.assertRegex(pinned.version, r"^\d+(\.\d+)+$")
        self.assertRegex(pinned.sha256, r"^[0-9a-f]{64}$")

    def test_the_programs_and_the_licence_go_beside_the_executable(self) -> None:
        """Where the adapter (installedMediaTools) and the editor's default (./ffmpeg) look."""
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            layout = package.windows_layout(root / "out")
            layout.root.mkdir(parents=True)
            package.add_windows_ffmpeg(layout, self.folder(root))
            target = layout.executable.parent / "ffmpeg"
            self.assertEqual(
                sorted(entry.name for entry in target.iterdir()),
                ["LICENSE", "ffmpeg.exe", "ffprobe.exe"],
            )
            for entry in target.iterdir():
                self.assertEqual(entry.read_bytes(), f"content of {entry.name}".encode())

    def test_an_application_folder_that_already_has_one_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            layout = package.windows_layout(root / "out")
            (layout.root / "ffmpeg").mkdir(parents=True)
            with self.assertRaisesRegex(package.PackageError, "exists before FFmpeg is added"):
                package.add_windows_ffmpeg(layout, self.folder(root))

    def test_the_windows_package_step_adds_them_and_the_macos_one_does_not(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            build = root / "build"
            write(build / "Opentoonz" / "OpenToonz.exe", b"exe")
            write(build / "Opentoonz" / "tnzcore.dll", b"dll")
            write(build / "Opentoonz" / "lzocompress.pdb", b"debug")
            layout = package.windows_layout(root / "out")
            package.prepare_windows(layout, build, self.folder(root))
            for relative in ("OpenToonz.exe", "ffmpeg/ffmpeg.exe", "ffmpeg/ffprobe.exe"):
                self.assertTrue((layout.root / relative).is_file(), relative)
            self.assertTrue((layout.root / "ffmpeg" / "LICENSE").is_file())
            self.assertFalse((layout.root / "lzocompress.pdb").exists())

    def test_no_folder_is_refused_on_windows_with_the_fix(self) -> None:
        wanted = r"no --ffmpeg-folder was given.*LICENSE of ffmpeg-.*essentials_build"
        with self.assertRaisesRegex(package.PackageError, wanted):
            package.require_ffmpeg_folder(None, "windows")

    def test_a_folder_that_is_not_one_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            nowhere = Path(name) / "nowhere"
            with self.assertRaisesRegex(package.PackageError, "is not a folder.*Fix: extract"):
                package.require_ffmpeg_folder(nowhere, "windows")

    def test_each_missing_file_is_refused_by_name(self) -> None:
        for missing in ("ffmpeg.exe", "ffprobe.exe", "LICENSE"):
            with tempfile.TemporaryDirectory() as name:
                folder = self.folder(Path(name), leave_out=missing)
                with self.assertRaisesRegex(
                    package.PackageError, rf"lacks \['{missing}'\].*Fix: extract"
                ):
                    package.require_ffmpeg_folder(folder, "windows")

    def test_a_folder_with_all_three_is_accepted(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            package.require_ffmpeg_folder(self.folder(Path(name)), "windows")

    def test_the_macos_package_takes_no_folder(self) -> None:
        package.require_ffmpeg_folder(None, "macos")
        with self.assertRaisesRegex(package.PackageError, "is for the Windows package"):
            package.require_ffmpeg_folder(Path("/somewhere"), "macos")

    def test_packaging_on_windows_without_the_folder_stops_before_anything_is_made(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            output = Path(name) / "release"
            arguments = argparse.Namespace(output=output, ffmpeg_folder=None)
            with patch.object(package, "host_platform", return_value="windows"):
                with self.assertRaisesRegex(package.PackageError, "no --ffmpeg-folder"):
                    package.package(arguments)
            self.assertFalse(output.exists())

    def test_both_programs_reporting_the_pinned_release_pass(self) -> None:
        proven = package.require_pinned_ffmpeg(Path("/unused"), report_of=self.report_of)
        self.assertEqual(proven, {"ffmpeg_release": package.FFMPEG_WINDOWS.version})

    def test_a_bare_release_number_is_the_release_too(self) -> None:
        def report_of(program: Path) -> package.FfmpegReport:
            return package.parse_ffmpeg_report(f"{program.stem} version 9.0.2 Copyright\n")

        package.require_pinned_ffmpeg(Path("/app"), report_of=report_of)

    def test_each_program_is_run_from_the_packaged_folder(self) -> None:
        seen: list[Path] = []

        def report_of(program: Path) -> package.FfmpegReport:
            seen.append(program)
            return self.report_of(program)

        package.require_pinned_ffmpeg(Path("/app"), report_of=report_of)
        self.assertEqual(seen, [Path("/app/ffmpeg/ffmpeg.exe"), Path("/app/ffmpeg/ffprobe.exe")])

    def test_a_program_of_another_release_is_refused_with_the_pin_and_the_fix(self) -> None:
        for reported in (
            "9.1-essentials_build-www.gyan.dev",
            "9.0.21",
            "9.0.2rc1",
            "N-123456-gabcdef0",
            "9",
        ):
            output = f"{{name}} version {reported} Copyright\n"

            def report_of(program: Path, output: str = output) -> package.FfmpegReport:
                return package.parse_ffmpeg_report(output.format(name=program.stem))

            with self.assertRaisesRegex(
                package.PackageError,
                rf"ffmpeg.exe reports version {re.escape(reported)}.*pins FFmpeg "
                rf"{re.escape(package.FFMPEG_WINDOWS.version)}.*FFMPEG_SHA256",
            ):
                package.require_pinned_ffmpeg(Path("/app"), report_of=report_of)

    def test_only_the_second_program_of_another_release_is_refused_too(self) -> None:
        def report_of(program: Path) -> package.FfmpegReport:
            version = "9.0.2" if program.stem == "ffmpeg" else "8.0"
            return package.parse_ffmpeg_report(f"{program.stem} version {version} Copyright\n")

        with self.assertRaisesRegex(package.PackageError, "ffprobe.exe reports version 8.0"):
            package.require_pinned_ffmpeg(Path("/app"), report_of=report_of)

    def test_the_package_checks_the_folder_first_and_proves_the_copy_in_a_clean_environment(
        self,
    ) -> None:
        source = Path(package.__file__).read_text(encoding="utf-8")
        whole = source.split("def package(", 1)[1].split("\ndef ", 1)[0]
        order = [
            whole.index("require_ffmpeg_folder"),
            whole.index("output.mkdir"),
            whole.index("prepare_windows(layout, build_tree, arguments.ffmpeg_folder)"),
            whole.index("with clean_environment()"),
            whole.index("require_pinned_ffmpeg"),
            whole.index("read_identity"),
        ]
        self.assertEqual(order, sorted(order))
        windows = source.split("def prepare_windows", 1)[1].split("\ndef ", 1)[0]
        self.assertIn("add_windows_ffmpeg(layout, ffmpeg_folder)", windows)

    def test_the_bill_of_the_windows_package_is_given_the_pinned_build_and_macos_none(self) -> None:
        made = sbom.Documents("made notices\n", {"bomFormat": "CycloneDX"})
        for platform, wanted in (("windows", package.FFMPEG_WINDOWS), ("macos", None)):
            with tempfile.TemporaryDirectory() as name:
                root = Path(name)
                resources = root / "Resources"
                resources.mkdir()
                layout = package.Layout("x", root, resources, root / "exe", root / "node", "x")
                arguments = argparse.Namespace(
                    notices=None, sbom=None, library_roots=None, build_tree=Path(name)
                )
                with patch.object(package, "generate", return_value=made) as call:
                    package.add_extras(layout, arguments, platform, "1.8")
                self.assertEqual(call.call_args.kwargs["ffmpeg"], wanted, platform)


if __name__ == "__main__":
    unittest.main()
