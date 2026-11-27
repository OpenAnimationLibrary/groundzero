"""Qualify the release package script's own logic without building or running an application."""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import plistlib
import sys
import tarfile
import tempfile
import unittest
import zipfile
from collections.abc import Callable, Mapping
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
            line = archive.with_name(archive.name + ".sha256").read_text(encoding="ascii")
            self.assertEqual(line, f"{package.sha256_file(archive)}  {archive.name}\n")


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


if __name__ == "__main__":
    unittest.main()
