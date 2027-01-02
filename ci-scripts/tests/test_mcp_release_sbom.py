"""Qualify the release bill of materials without an application, Homebrew or a build.

The macOS and Windows application folders here are made of a few files: a Mach-O file is any
file that starts with the Mach-O magic number, and the Homebrew prefix is a small Cellar.
"""

from __future__ import annotations

import base64
import hashlib
import json
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_release_components as components
import mcp_release_libraries as libraries
import mcp_release_sbom as sbom

REPOSITORY = Path(__file__).resolve().parents[2]
MAGIC = b"\xcf\xfa\xed\xfe"
NODE = sbom.NodeRelease("22.23.5", "node-v22.23.5-darwin-arm64.tar.gz", "ab" * 32)
TIMESTAMP = "2026-11-27T00:00:00Z"
GPL3_TEXT = "GNU GENERAL PUBLIC LICENSE\nVersion 3, 29 June 2007\ngpl3 text\n"
FFMPEG_BUILD = libraries.FfmpegRelease("9.0.2", "ffmpeg-9.0.2-essentials_build.7z", "ef" * 32)


def write(path: Path, content: str | bytes = "x") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    if isinstance(content, str):
        path.write_text(content, encoding="utf-8")
    else:
        path.write_bytes(content)
    return path


def image(path: Path, name: str) -> Path:
    """A Mach-O stand-in; its content, and so its fake UUID, is made from a name."""
    return write(path, MAGIC + name.encode())


def fake_uuid(path: Path) -> frozenset[str]:
    return frozenset({hashlib.sha256(path.read_bytes()).hexdigest()})


def lockfile_text(snapshots: dict[str, list[str]], roots: dict[str, str]) -> str:
    """A pnpm lockfile with an environment document first, as pnpm 12 writes it."""
    lines = [
        "---",
        "lockfileVersion: '9.0'",
        "",
        "importers:",
        "  .:",
        "    configDependencies: {}",
    ]
    lines += ["", "packages:", "", "  'pnpm@12.21.0':", "    resolution: {integrity: sha512-AAAA}"]
    lines += [
        "",
        "---",
        "lockfileVersion: '9.0'",
        "",
        "importers:",
        "",
        "  .:",
        "    dependencies:",
    ]
    for name, version in roots.items():
        lines += [
            f"      '{name}':",
            f"        specifier: {version}",
            f"        version: {version}",
        ]
    lines += ["    devDependencies:", "      vitest:", "        specifier: 5.1.0"]
    lines += ["        version: 5.1.0(vite@8.3.8)", "", "packages:", ""]
    digest = base64.b64encode(b"\x01" * 64).decode()
    for key in snapshots:
        bare = key.split("(", 1)[0]
        lines += [f"  '{bare}':", f"    resolution: {{integrity: sha512-{digest}}}", ""]
    lines += ["snapshots:", ""]
    for key, dependencies in snapshots.items():
        if not dependencies:
            lines += [f"  '{key}': {{}}", ""]
            continue
        lines += [f"  '{key}':", "    dependencies:"]
        lines += [f"      {item}" for item in dependencies]
        lines.append("")
    return "\n".join(lines) + "\n"


SNAPSHOTS = {
    "@scope/server@2.0.0": ["'@scope/core': 2.0.0", "zod: 4.6.7(peer@1.0.0)"],
    "@scope/core@2.0.0": ["zod: 4.6.7(peer@1.0.0)"],
    "zod@4.6.7(peer@1.0.0)": [],
    "vitest@5.1.0(vite@8.3.8)": ["zod: 4.6.7(peer@1.0.0)"],
}


def install_package(modules: Path, name: str, version: str, license_: object = "MIT") -> Path:
    """Install a fake package, with a licence text, below node_modules."""
    folder = modules / name
    record = {"name": name, "version": version, "license": license_}
    write(folder / "package.json", json.dumps(record))
    write(folder / "LICENSE", f"Licence text of {name}\n")
    return folder


def fake_adapter(mcp: Path, lockfile: Path) -> None:
    """Install exactly the lockfile's production closure, the way the package does."""
    problems = components.Problems()
    closure = sbom.production_closure(
        sbom.parse_lockfile(lockfile.read_text(encoding="utf-8")), problems
    )
    for item in closure:
        install_package(mcp / "node_modules", item.name, item.version)
    write(mcp / "node" / "LICENSE", "Node.js is licensed as follows\n")
    write(mcp / "release.json", json.dumps({"version": "1.8"}))


class LicenseTests(unittest.TestCase):
    def test_accepted_expressions(self) -> None:
        """Single identifiers, operators, brackets and an exception are accepted."""
        for expression in (
            "MIT",
            "GPL-3.0-or-later WITH GCC-exception-3.1",
            "(BSD-3-Clause OR GPL-2.0-only) AND BSD-2-Clause AND MIT",
            "LicenseRef-GLUT-3.7.6",
        ):
            self.assertIsNone(components.license_problem(expression), expression)

    def test_rejected_expressions_say_why(self) -> None:
        """An unknown, empty, unbalanced or malformed licence is an error, never a blank."""
        cases = {
            "": "not an SPDX expression",
            "NOASSERTION": "not an accepted licence identifier",
            "SEE LICENSE IN LICENSE.md": "not an accepted licence identifier",
            "MIT Apache-2.0": "operand follows an operand",
            "MIT AND": "operand is missing",
            "(MIT": "unbalanced",
            "MIT)": "unbalanced",
            "GPL-2.0-only WITH Foo": "not an accepted exception",
        }
        for expression, reason in cases.items():
            self.assertIn(reason, components.license_problem(expression) or "", expression)

    def test_a_component_missing_a_field_a_licence_or_a_text_is_reported_for_each(self) -> None:
        problems = components.Problems()
        components.check_component(
            components.Component("a", "", "MIT", "u", texts=(("L", "t"),)), problems
        )
        components.check_component(
            components.Component("b", "1", "Weird-1.0", "u", texts=(("L", "t"),)), problems
        )
        components.check_component(components.Component("c", "1", "MIT", "u"), problems)
        self.assertEqual(len(problems.found), 3, problems.found)
        self.assertIn("no version", problems.found[0])
        self.assertIn("Weird-1.0", problems.found[1])
        self.assertIn("no licence text", problems.found[2])
        with self.assertRaisesRegex(components.SbomError, "3 problem"):
            problems.raise_any()


class LockfileTests(unittest.TestCase):
    def test_the_closure_follows_production_dependencies_and_leaves_development_ones(self) -> None:
        """Roots and everything they reach are listed once, with peers stripped; vitest is not."""
        lock = sbom.parse_lockfile(lockfile_text(SNAPSHOTS, {"@scope/server": "2.0.0"}))
        problems = components.Problems()
        closure = sbom.production_closure(lock, problems)
        self.assertEqual(
            [(item.name, item.version) for item in closure],
            [("@scope/core", "2.0.0"), ("@scope/server", "2.0.0"), ("zod", "4.6.7")],
        )
        self.assertEqual(problems.found, [])
        self.assertTrue(all(item.integrity.startswith("sha512-") for item in closure))

    def test_the_repository_lockfile_closure_is_what_the_adapter_needs(self) -> None:
        lock = sbom.parse_lockfile(sbom.LOCKFILE.read_text(encoding="utf-8"))
        problems = components.Problems()
        names = {item.name for item in sbom.production_closure(lock, problems)}
        self.assertIn("@modelcontextprotocol/server", names)
        self.assertIn("zod", names)
        self.assertFalse(names & {"typescript", "vitest", "vite", "oxlint"})
        self.assertEqual(problems.found, [])

    def test_a_dependency_with_no_snapshot_is_a_problem(self) -> None:
        lock = sbom.parse_lockfile(lockfile_text({"a@1.0.0": ["b: 1.0.0"]}, {"a": "1.0.0"}))
        problems = components.Problems()
        sbom.production_closure(lock, problems)
        self.assertEqual(len(problems.found), 1)
        self.assertIn("b@1.0.0", problems.found[0])

    def test_integrity_becomes_a_hex_hash(self) -> None:
        digest = base64.b64encode(b"\x01" * 64).decode()
        self.assertEqual(sbom.integrity_hash(f"sha512-{digest}"), (("SHA-512", "01" * 64),))
        self.assertEqual(sbom.integrity_hash("md5-AAAA"), ())


class NpmTests(unittest.TestCase):
    def setUp(self) -> None:
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name)
        self.lockfile = write(
            self.root / "pnpm-lock.yaml", lockfile_text(SNAPSHOTS, {"@scope/server": "2.0.0"})
        )
        self.modules = self.root / "node_modules"

    def tearDown(self) -> None:
        self.directory.cleanup()

    def install_all(self) -> None:
        for name, version in (
            ("@scope/server", "2.0.0"),
            ("@scope/core", "2.0.0"),
            ("zod", "4.6.7"),
        ):
            install_package(self.modules, name, version)

    def test_every_production_package_is_listed_with_licence_text_source_and_hash(self) -> None:
        self.install_all()
        problems = components.Problems()
        found = sbom.npm_components(self.lockfile, self.modules, problems)
        self.assertEqual(problems.found, [])
        self.assertEqual([c.name for c in found], ["@scope/core", "@scope/server", "zod"])
        server = found[1]
        self.assertEqual(server.license, "MIT")
        self.assertEqual(server.purl, "pkg:npm/%40scope/server@2.0.0")
        self.assertEqual(
            server.source, "https://registry.npmjs.org/@scope/server/-/server-2.0.0.tgz"
        )
        self.assertEqual(server.texts, (("LICENSE", "Licence text of @scope/server\n"),))
        self.assertEqual(server.hashes[0][0], "SHA-512")

    def test_a_locked_package_that_is_not_installed_is_a_problem(self) -> None:
        self.install_all()
        for child in (self.modules / "zod").iterdir():
            child.unlink()
        (self.modules / "zod").rmdir()
        problems = components.Problems()
        sbom.npm_components(self.lockfile, self.modules, problems)
        self.assertEqual(len(problems.found), 1)
        self.assertIn("zod@4.6.7: locked for production, not installed", problems.found[0])

    def test_an_installed_package_that_is_not_locked_is_a_problem(self) -> None:
        self.install_all()
        install_package(self.modules, "typescript", "7.0.2")
        problems = components.Problems()
        sbom.npm_components(self.lockfile, self.modules, problems)
        self.assertEqual(len(problems.found), 1)
        self.assertIn(
            "typescript@7.0.2: installed in the archive, not in the production", problems.found[0]
        )

    def test_nested_packages_are_found(self) -> None:
        self.install_all()
        install_package(self.modules / "zod" / "node_modules", "inner", "1.0.0")
        self.assertIn(("inner", "1.0.0"), sbom.installed_packages(self.modules))

    def test_licence_declarations_of_each_package_json_shape(self) -> None:
        self.assertEqual(sbom.package_license({"license": "MIT"}), "MIT")
        self.assertEqual(sbom.package_license({"license": {"type": "ISC"}}), "ISC")
        listed = {"licenses": [{"type": "MIT"}, {"type": "Apache-2.0"}]}
        self.assertEqual(sbom.package_license(listed), "MIT OR Apache-2.0")
        self.assertEqual(sbom.package_license({}), "")


class MacosFixture(unittest.TestCase):
    """A packaged application folder, a Homebrew prefix with its Cellar, and an adapter."""

    def setUp(self) -> None:
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name)
        self.app = self.root / "GroundZero.app"
        self.build = self.root / "build"
        write(self.build / "licenses" / "Partio-LICENSE.txt", "partio licence\n")
        self.brew = self.root / "brew"
        contents = self.app / "Contents"
        image(contents / "MacOS" / "OpenToonz", "opentoonz")
        image(contents / "MacOS" / "libtnzcore.dylib", "tnzcore")
        image(contents / "Resources" / "mcp" / "node" / "bin" / "node", "node")
        image(contents / "Frameworks" / "libpng16.16.dylib", "png")
        image(contents / "Frameworks" / "QtCore.framework" / "Versions" / "5" / "QtCore", "qt5core")
        image(contents / "PlugIns" / "platforms" / "libqcocoa.dylib", "qcocoa")
        write(contents / "Resources" / "stuff-template" / "note.txt", "not a binary")
        self.lockfile = write(
            self.root / "pnpm-lock.yaml", lockfile_text(SNAPSHOTS, {"@scope/server": "2.0.0"})
        )
        fake_adapter(contents / "Resources" / "mcp", self.lockfile)
        self.png = self.keg("libpng", "1.6.58", "libpng-2.0", {"LICENSE": "png licence\n"})
        self.qt = self.keg(
            "qt@5",
            "5.15.19",
            "GFDL-1.3-only AND GPL-2.0-only AND GPL-3.0-only AND LGPL-2.1-only AND LGPL-3.0-only",
            {
                "LICENSE.LGPLv3": "lgpl3\n",
                "LICENSE.GPLv3": "gpl3\n",
                "LICENSE.QT-LICENSE-AGREEMENT": "paid\n",
            },
        )
        self.link_library(self.png, "libpng16.16.dylib", "png")
        image(self.qt / "lib" / "QtCore.framework" / "Versions" / "5" / "QtCore", "qt5core")
        image(self.qt / "plugins" / "platforms" / "libqcocoa.dylib", "qcocoa")
        (self.brew / "opt").mkdir(parents=True, exist_ok=True)
        (self.brew / "opt" / "qt@5").symlink_to(self.qt)

    def tearDown(self) -> None:
        self.directory.cleanup()

    def keg(
        self,
        formula: str,
        version: str,
        license_: str,
        texts: dict[str, str],
        location: str | None = None,
    ) -> Path:
        keg = self.brew / "Cellar" / formula / version
        record = {
            "packages": [
                {
                    "licenseConcluded": license_,
                    "downloadLocation": location
                    or f"https://example.org/{formula}-{version}.tar.xz",
                    "checksums": [{"algorithm": "SHA256", "checksumValue": "cd" * 32}],
                }
            ]
        }
        write(keg / "sbom.spdx.json", json.dumps(record))
        for name, text in texts.items():
            write(keg / name, text)
        return keg

    def link_library(self, keg: Path, name: str, content: str) -> None:
        image(keg / "lib" / name, content)
        (self.brew / "lib").mkdir(parents=True, exist_ok=True)
        (self.brew / "lib" / name).symlink_to(keg / "lib" / name)

    def generate(self) -> sbom.Documents:
        return sbom.generate(
            self.app,
            "macos",
            version="1.8",
            node=NODE,
            build_tree=self.build,
            library_roots=[self.brew / "lib", self.brew / "opt" / "qt@5" / "lib"],
            lockfile=self.lockfile,
            timestamp=TIMESTAMP,
            uuid_of=fake_uuid,
        )


class MacosTests(MacosFixture):
    def test_every_bundled_image_is_accounted_for_by_a_licensed_component(self) -> None:
        """No Mach-O file of the application is left out, and none is listed twice."""
        documents = self.generate()
        self.assertEqual(sbom.unaccounted_files(documents.sbom, self.app), [])
        listed = [
            place["location"]
            for entry in [documents.sbom["metadata"]["component"], *documents.sbom["components"]]
            for place in entry.get("evidence", {}).get("occurrences", [])
        ]
        self.assertEqual(len(listed), len(set(listed)))
        self.assertEqual(len(listed), len(libraries.application_binaries(self.app)))
        for entry in documents.sbom["components"]:
            self.assertTrue(entry["licenses"] and entry["version"] and entry["externalReferences"])

    def test_components_come_from_the_keg_that_was_copied_from(self) -> None:
        by_name = {c["name"]: c for c in self.generate().sbom["components"]}
        png = by_name["libpng"]
        self.assertEqual(png["version"], "1.6.58")
        self.assertEqual(png["licenses"], [{"license": {"id": "libpng-2.0"}}])
        self.assertEqual(png["hashes"], [{"alg": "SHA-256", "content": "cd" * 32}])
        self.assertEqual(
            [o["location"] for o in png["evidence"]["occurrences"]],
            ["Contents/Frameworks/libpng16.16.dylib"],
        )
        self.assertEqual(
            sorted(o["location"] for o in by_name["qt@5"]["evidence"]["occurrences"]),
            [
                "Contents/Frameworks/QtCore.framework/Versions/5/QtCore",
                "Contents/PlugIns/platforms/libqcocoa.dylib",
            ],
        )
        self.assertEqual(
            by_name["Node.js"]["evidence"]["occurrences"][0]["location"],
            "Contents/Resources/mcp/node/bin/node",
        )

    def test_qt_is_listed_under_the_licence_it_is_distributed_under(self) -> None:
        """The keg offers Qt under five licences and holds the commercial agreement."""
        documents = self.generate()
        qt = next(c for c in documents.sbom["components"] if c["name"] == "qt@5")
        self.assertEqual(qt["licenses"], [{"license": {"id": "LGPL-3.0-only"}}])
        self.assertIn("--- LICENSE.LGPLv3 ---", documents.notices)
        self.assertNotIn("LICENSE.GPLv3", documents.notices)
        self.assertNotIn("LICENSE.QT-LICENSE-AGREEMENT", documents.notices)

    def test_a_package_that_holds_qt_virtual_keyboard_is_refused(self) -> None:
        """Qt Virtual Keyboard is GPL v3 or commercial only: it is left out, never listed."""
        held = (
            "Frameworks/QtVirtualKeyboard.framework/Versions/5/QtVirtualKeyboard",
            "PlugIns/platforminputcontexts/libqtvirtualkeyboardplugin.dylib",
            "PlugIns/virtualkeyboard/libqtvirtualkeyboard_pinyin.dylib",
        )
        for name in held:
            image(self.app / "Contents" / name, "vk")
        with self.assertRaises(components.SbomError) as raised:
            self.generate()
        message = str(raised.exception)
        for name in held:
            self.assertIn(f"Contents/{name}: Qt Virtual Keyboard is GPL-3.0 or commercial", message)
        self.assertIn("mcp_release_package.py removes it", message)

    def test_the_bill_of_a_package_without_qt_virtual_keyboard_names_none_of_it(self) -> None:
        documents = self.generate()
        self.assertNotIn("Virtual Keyboard", documents.notices)
        self.assertNotIn("irtualkeyboard", json.dumps(documents.sbom))
        self.assertNotIn("LICENSE.GPLv3", documents.notices)

    def test_a_copy_with_another_uuid_is_not_taken_for_the_origin(self) -> None:
        """Qt 5 and Qt 6 both have QtCore.framework; the UUID tells them apart."""
        qt6 = self.keg("qtbase", "6.11.1", "LGPL-3.0-only", {"LICENSE": "qt6\n"})
        image(qt6 / "lib" / "QtCore.framework" / "Versions" / "5" / "QtCore", "qt6core")
        decoy = self.brew / "lib" / "QtCore.framework"
        decoy.symlink_to(qt6 / "lib" / "QtCore.framework")
        names = {c["name"] for c in self.generate().sbom["components"]}
        self.assertIn("qt@5", names)
        self.assertNotIn("qtbase", names)

    def test_a_library_with_no_origin_and_a_licence_that_is_unknown_are_reported_together(
        self,
    ) -> None:
        image(self.app / "Contents" / "Frameworks" / "libmystery.1.dylib", "mystery")
        write(
            self.png / "sbom.spdx.json",
            json.dumps({"packages": [{"licenseConcluded": "NOASSERTION"}]}),
        )
        with self.assertRaises(components.SbomError) as raised:
            self.generate()
        message = str(raised.exception)
        self.assertIn("Contents/Frameworks/libmystery.1.dylib", message)
        self.assertIn("libpng 1.6.58: licence 'NOASSERTION'", message)
        self.assertIn("libpng 1.6.58: no source", message)

    def test_a_keg_with_no_licence_file_is_a_problem_unless_the_repository_holds_the_text(
        self,
    ) -> None:
        (self.png / "LICENSE").unlink()
        with self.assertRaisesRegex(components.SbomError, "libpng 1.6.58: no licence text"):
            self.generate()

    def test_the_repository_text_stands_in_for_a_keg_without_one(self) -> None:
        keg = self.keg("glib", "2.88.2", "LGPL-2.1-or-later", {"README.md": "a readme\n"})
        self.link_library(keg, "libglib-2.0.0.dylib", "glib")
        image(self.app / "Contents" / "Frameworks" / "libglib-2.0.0.dylib", "glib")
        documents = self.generate()
        self.assertIn("GNU LESSER GENERAL PUBLIC LICENSE", documents.notices)

    def test_a_keg_only_library_is_found_in_the_opt_folder(self) -> None:
        keg = self.keg("openssl@3", "3.6.2", "Apache-2.0", {"LICENSE.txt": "apache\n"})
        image(keg / "lib" / "libssl.3.dylib", "ssl")
        (self.brew / "opt" / "openssl@3").symlink_to(keg)
        image(self.app / "Contents" / "Frameworks" / "libssl.3.dylib", "ssl")
        names = {c["name"] for c in self.generate().sbom["components"]}
        self.assertIn("openssl@3", names)

    def test_a_mach_o_file_in_an_unexpected_place_is_a_problem(self) -> None:
        image(self.app / "Contents" / "Resources" / "stuff-template" / "tool", "tool")
        with self.assertRaisesRegex(components.SbomError, "stuff-template/tool"):
            self.generate()

    def test_the_licence_cmake_fetched_comes_from_the_build_tree(self) -> None:
        documents = self.generate()
        partio = next(c for c in documents.sbom["components"] if c["name"] == "Partio")
        self.assertEqual(partio["properties"], [{"name": "groundzero:linkage", "value": "static"}])
        self.assertIn("partio licence", documents.notices)

    def test_a_build_tree_without_the_fetched_licence_is_a_problem(self) -> None:
        (self.build / "licenses" / "Partio-LICENSE.txt").unlink()
        with self.assertRaisesRegex(components.SbomError, "Partio cb91fd7: licence file not in"):
            self.generate()

    def test_a_locked_package_missing_from_the_archive_fails_the_whole_bill(self) -> None:
        zod = self.app / "Contents" / "Resources" / "mcp" / "node_modules" / "zod"
        for child in zod.iterdir():
            child.unlink()
        zod.rmdir()
        with self.assertRaisesRegex(components.SbomError, "zod@4.6.7: locked for production"):
            self.generate()


class GplComponentTests(MacosFixture):
    """LZO, FFmpeg, x264 and x265: their notices, their exact sources and where they sit."""

    def add_lzo(self, *, cache: bool = True) -> Path:
        for name in ("lzocompress", "lzodecompress"):
            image(self.app / "Contents" / "MacOS" / name, name)
        keg = self.keg("lzo", "2.10", "GPL-2.0-or-later", {"COPYING": "lzo copying text\n"})
        write(keg / "lib" / "liblzo2.a", "archive")
        (self.brew / "opt" / "lzo").symlink_to(keg)
        if cache:
            library = self.brew / "opt" / "lzo" / "lib" / "liblzo2.a"
            write(self.build / "CMakeCache.txt", f"OTHER:BOOL=ON\nLZO_LIBRARY:FILEPATH={library}\n")
        return keg

    def add_ffmpeg(self, x264_version: str = "r3222") -> None:
        ffmpeg = self.keg(
            "ffmpeg",
            "8.1.2",
            "GPL-3.0-or-later",
            {"COPYING.GPLv3": GPL3_TEXT, "LICENSE.md": "ffmpeg licence\n"},
            location="https://ffmpeg.org/releases/ffmpeg-8.1.2.tar.xz",
        )
        x264 = self.keg(
            "x264",
            x264_version,
            "GPL-2.0-or-later",
            {"COPYING": "gpl2 text\n"},
            location="https://code.videolan.org/videolan/x264.git",
        )
        x265 = self.keg(
            "x265",
            "4.2",
            "GPL-2.0-or-later",
            {"COPYING": "x265 text\n"},
            location="https://bitbucket.org/multicoreware/x265_git/downloads/x265_4.2.tar.gz",
        )
        for keg, name in (
            (ffmpeg, "libavcodec.62.dylib"),
            (x264, "libx264.165.dylib"),
            (x265, "libx265.216.dylib"),
        ):
            self.link_library(keg, name, name)
            image(self.app / "Contents" / "Frameworks" / name, name)
        for program in libraries.FFMPEG_PROGRAMS:
            image(ffmpeg / "bin" / program, program)
            (self.brew / "bin").mkdir(parents=True, exist_ok=True)
            (self.brew / "bin" / program).symlink_to(ffmpeg / "bin" / program)
            image(self.app / "Contents" / "Resources" / "ffmpeg" / program, program)

    def components(self) -> dict[str, dict]:
        return {c["name"]: c for c in self.generate().sbom["components"]}

    def test_lzo_is_listed_for_the_two_programs_it_is_compiled_into_and_for_nothing_else(
        self,
    ) -> None:
        keg = self.add_lzo()
        documents = self.generate()
        by_name = {c["name"]: c for c in documents.sbom["components"]}
        lzo = by_name["LZO"]
        self.assertEqual(
            (lzo["version"], lzo["licenses"]), ("2.10", [{"license": {"id": "GPL-2.0-or-later"}}])
        )
        self.assertEqual(
            [o["location"] for o in lzo["evidence"]["occurrences"]],
            ["Contents/MacOS/lzocompress", "Contents/MacOS/lzodecompress"],
        )
        self.assertEqual(lzo["properties"], [{"name": "groundzero:linkage", "value": "static"}])
        self.assertEqual(
            lzo["externalReferences"],
            [{"type": "distribution", "url": "https://example.org/lzo-2.10.tar.xz"}],
        )
        own = documents.sbom["metadata"]["component"]["evidence"]["occurrences"]
        self.assertNotIn("Contents/MacOS/lzocompress", [o["location"] for o in own])
        self.assertEqual(sbom.unaccounted_files(documents.sbom, self.app), [])
        text = " ".join(documents.notices.split())
        self.assertIn("lzo copying text", documents.notices)
        gpl = "LZO 2.10 is distributed under the GPL-2.0-or-later. The complete source of "
        self.assertIn(
            gpl + f"this version is the archive named under Source (SHA-256 {'cd' * 32}).", text
        )
        self.assertIn("thirdparty/lzo/driver in " + libraries.REPOSITORY_URL, text)
        self.assertIn("it does not link LZO", text)
        self.assertTrue(keg.is_dir())

    def test_a_package_without_the_lzo_programs_lists_no_lzo(self) -> None:
        self.assertNotIn("LZO", self.components())

    def test_lzo_programs_whose_library_cannot_be_traced_are_a_problem(self) -> None:
        self.add_lzo(cache=False)
        with self.assertRaisesRegex(components.SbomError, "LZO: cannot tell.*CMakeCache.txt"):
            self.generate()
        write(self.build / "CMakeCache.txt", "LZO_LIBRARY:FILEPATH=/usr/lib/liblzo2.a\n")
        with self.assertRaisesRegex(components.SbomError, "is in no Homebrew keg"):
            self.generate()

    def test_ffmpeg_and_its_encoders_get_the_gpl_source_and_what_loads_them(self) -> None:
        self.add_ffmpeg()
        documents = self.generate()
        by_name = {c["name"]: c for c in documents.sbom["components"]}
        self.assertEqual(
            by_name["ffmpeg"]["externalReferences"],
            [{"type": "distribution", "url": "https://ffmpeg.org/releases/ffmpeg-8.1.2.tar.xz"}],
        )
        self.assertEqual(by_name["x265"]["version"], "4.2")
        text = " ".join(documents.notices.split())
        self.assertIn("ffmpeg 8.1.2 is distributed under the GPL-3.0-or-later", text)
        self.assertIn(f"archive named under Source (SHA-256 {'cd' * 32}). Homebrew's formula", text)
        self.assertIn("loaded through OpenCV's video module (libopencv_videoio)", text)
        self.assertIn("x264 r3222 is distributed under the GPL-2.0-or-later", text)
        self.assertIn("x264 is loaded by FFmpeg's libavcodec", text)
        self.assertIn("x265 4.2 is distributed under the GPL-2.0-or-later", text)
        self.assertIn("gpl3 text", documents.notices)

    def test_the_bundled_programs_are_listed_with_the_libraries_of_their_keg(self) -> None:
        self.add_ffmpeg()
        documents = self.generate()
        ffmpeg = {c["name"]: c for c in documents.sbom["components"]}["ffmpeg"]
        listed = [o["location"] for o in ffmpeg["evidence"]["occurrences"]]
        self.assertEqual(
            listed,
            [
                "Contents/Frameworks/libavcodec.62.dylib",
                "Contents/Resources/ffmpeg/ffmpeg",
                "Contents/Resources/ffmpeg/ffprobe",
            ],
        )
        self.assertEqual(sbom.unaccounted_files(documents.sbom, self.app), [])
        text = " ".join(documents.notices.split())
        self.assertIn("programs ffmpeg and ffprobe listed for this entry", text)
        self.assertIn("in Contents/Resources/ffmpeg", text)

    def test_a_program_that_is_not_the_keg_s_is_a_problem(self) -> None:
        self.add_ffmpeg()
        image(self.app / "Contents" / "Resources" / "ffmpeg" / "ffprobe", "another build")
        with self.assertRaisesRegex(
            components.SbomError, "Resources/ffmpeg/ffprobe: no copy with the same Mach-O UUID"
        ):
            self.generate()

    def test_the_package_states_its_licence_and_where_the_source_and_gpl_text_are(self) -> None:
        self.add_ffmpeg()
        notices = self.generate().notices
        text = " ".join(notices.split())
        self.assertIn("Licence of this package.", text)
        self.assertIn(
            f"stays under the BSD-3-Clause licence in its repository, {libraries.REPOSITORY_URL}.",
            text,
        )
        self.assertIn(
            "is distributed under the terms of the GNU General Public License, version 3", text
        )
        self.assertIn(
            "loaded into the application's process: ffmpeg 8.1.2 (GPL-3.0-or-later), "
            "x264 r3222 (GPL-2.0-or-later), x265 4.2 (GPL-2.0-or-later).",
            text,
        )
        self.assertIn("reproduced in this file, in ffmpeg 8.1.2 (COPYING.GPLv3).", text)
        self.assertIn("GroundZero 1.8 release is tagged at, together with the source archive", text)
        self.assertLess(notices.index("Licence of this package."), notices.index("=" * 78))

    def test_the_statement_leaves_out_what_is_not_loaded_under_the_gpl(self) -> None:
        self.add_ffmpeg()
        self.add_lzo()
        gcc = self.keg(
            "gcc", "15.2.0", "GPL-3.0-or-later WITH GCC-exception-3.1", {"COPYING3": "gcc\n"}
        )
        self.link_library(gcc, "libgcc_s.1.1.dylib", "gcc")
        image(self.app / "Contents" / "Frameworks" / "libgcc_s.1.1.dylib", "gcc")
        xz = self.keg("xz", "5.8.4", "0BSD AND GPL-2.0-or-later", {"COPYING": "xz\n"})
        self.link_library(xz, "liblzma.5.dylib", "xz")
        image(self.app / "Contents" / "Frameworks" / "liblzma.5.dylib", "xz")
        text = " ".join(self.generate().notices.split())
        statement = text.split("loaded into the application's process: ", 1)[1].split(
            ". The full", 1
        )[0]
        self.assertNotIn("gcc", statement, "a runtime-exception licence is not GPL-only")
        self.assertNotIn("xz", statement, "a library whose tools are GPL is not a GPL library")
        self.assertNotIn("LZO", statement, "LZO is compiled into two separate programs")

    def test_a_package_that_loads_no_gpl_library_has_no_statement(self) -> None:
        self.assertNotIn("Licence of this package.", self.generate().notices)

    def test_gpl_libraries_without_the_gpl_3_text_are_a_problem(self) -> None:
        self.add_ffmpeg()
        (self.brew / "Cellar" / "ffmpeg" / "8.1.2" / "COPYING.GPLv3").write_text("gpl3 text\n")
        with self.assertRaisesRegex(components.SbomError, "no component carries its full text"):
            self.generate()

    def test_x264_names_the_archive_of_its_revision_not_the_repository(self) -> None:
        self.add_ffmpeg()
        x264 = self.components()["x264"]
        (reference,) = x264["externalReferences"]
        self.assertEqual(reference["type"], "distribution")
        self.assertTrue(reference["url"].startswith("https://code.videolan.org/videolan/x264/-/"))
        self.assertIn("b35605ace3ddf7c1a5d67a2eb553f034aef41d55", reference["url"])
        self.assertNotIn("hashes", x264, "the keg's checksum is not the archive's")
        text = " ".join(self.generate().notices.split())
        gpl = "x264 r3222 is distributed under the GPL-2.0-or-later. The complete source of "
        self.assertIn(
            gpl + "this version is the archive named under Source. Homebrew's formula", text
        )

    def test_a_gpl_component_built_from_an_unpinned_revision_is_a_problem(self) -> None:
        self.add_ffmpeg(x264_version="r9999")
        with self.assertRaisesRegex(
            components.SbomError, "x264 r9999.*names no revision.*GIT_SOURCES"
        ):
            self.generate()

    def test_a_component_that_is_not_gpl_may_name_a_repository_as_its_source(self) -> None:
        aom = self.keg(
            "aom", "3.13.1", "BSD-2-Clause", {"LICENSE": "aom\n"}, "https://example.org/aom.git"
        )
        self.link_library(aom, "libaom.3.dylib", "aom")
        image(self.app / "Contents" / "Frameworks" / "libaom.3.dylib", "aom")
        self.assertEqual(
            self.components()["aom"]["externalReferences"][0]["url"], "https://example.org/aom.git"
        )


class WindowsTests(unittest.TestCase):
    def setUp(self) -> None:
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name)
        self.app = self.root / "GroundZero"
        self.build = self.root / "build"
        write(self.build / "licenses" / "Partio-LICENSE.txt", "partio licence\n")
        for name in (
            "OpenToonz.exe",
            "tnzcore.dll",
            "toonzlib.dll",
            "Qt5Core.dll",
            "platforms/qwindows.dll",
            "imageformats/qjpeg.dll",
            "qmltooling/qmldbg_tcp.dll",
            "scenegraph/qsgd3d12backend.dll",
            "opencv_world4130.dll",
            "glew32.dll",
            "glut64.dll",
            "libmypaint-1-4-0.dll",
            "libiconv-2.dll",
            "libintl-8.dll",
            "libjson-c-2.dll",
        ):
            write(self.app / name, "binary")
        write(self.app / "mcp" / "node" / "node.exe", "node")
        self.lockfile = write(
            self.root / "pnpm-lock.yaml", lockfile_text(SNAPSHOTS, {"@scope/server": "2.0.0"})
        )
        fake_adapter(self.app / "mcp", self.lockfile)

    def tearDown(self) -> None:
        self.directory.cleanup()

    def generate(self, ffmpeg: libraries.FfmpegRelease | None = None) -> sbom.Documents:
        node = sbom.NodeRelease("22.23.5", "node-v22.23.5-win-x64.zip", "cd" * 32)
        return sbom.generate(
            self.app,
            "windows",
            version="1.8",
            node=node,
            build_tree=self.build,
            lockfile=self.lockfile,
            timestamp=TIMESTAMP,
            ffmpeg=ffmpeg,
        )

    def add_ffmpeg(self, *, leave_out: str = "") -> None:
        """The ffmpeg folder of the Windows package: the two programs and the build's LICENSE."""
        for name in ("ffmpeg.exe", "ffprobe.exe", "LICENSE"):
            if name != leave_out:
                write(self.app / "ffmpeg" / name, GPL3_TEXT if name == "LICENSE" else "program")

    def test_every_dll_is_accounted_for_and_the_prebuilt_libraries_are_listed(self) -> None:
        documents = self.generate()
        self.assertEqual(sbom.unaccounted_files(documents.sbom, self.app), [])
        by_name = {c["name"]: c for c in documents.sbom["components"]}
        self.assertEqual(
            sorted(o["location"] for o in by_name["Qt"]["evidence"]["occurrences"]),
            [
                "Qt5Core.dll",
                "imageformats/qjpeg.dll",
                "platforms/qwindows.dll",
                "qmltooling/qmldbg_tcp.dll",
                "scenegraph/qsgd3d12backend.dll",
            ],
        )
        for name in ("OpenCV", "GLEW", "GLUT for Win32", "libmypaint", "zlib", "libpng", "Boost"):
            self.assertIn(name, by_name)
        own = documents.sbom["metadata"]["component"]["evidence"]["occurrences"]
        self.assertEqual(
            sorted(o["location"] for o in own), ["OpenToonz.exe", "tnzcore.dll", "toonzlib.dll"]
        )

    def test_qt_virtual_keyboard_dlls_and_plugin_folders_are_refused(self) -> None:
        held = (
            "Qt5VirtualKeyboard.dll",
            "platforminputcontexts/qtvirtualkeyboardplugin.dll",
            "virtualkeyboard/qtvirtualkeyboard_hangul.dll",
        )
        for name in held:
            write(self.app / name)
        with self.assertRaises(components.SbomError) as raised:
            self.generate()
        message = str(raised.exception)
        for name in held:
            self.assertIn(f"{name}: Qt Virtual Keyboard is GPL-3.0 or commercial", message)
        self.assertNotIn("a DLL no entry", message)

    def test_lzo_is_listed_for_the_two_programs_with_the_version_the_repository_keeps(self) -> None:
        for name in ("lzocompress.exe", "lzodecompress.exe"):
            write(self.app / name)
        documents = self.generate()
        by_name = {c["name"]: c for c in documents.sbom["components"]}
        lzo = by_name["LZO"]
        self.assertEqual(lzo["version"], "2.03")
        self.assertEqual(lzo["licenses"], [{"license": {"id": "GPL-2.0-or-later"}}])
        self.assertEqual(
            [o["location"] for o in lzo["evidence"]["occurrences"]],
            ["lzocompress.exe", "lzodecompress.exe"],
        )
        self.assertEqual(
            lzo["externalReferences"],
            [
                {
                    "type": "distribution",
                    "url": "https://www.oberhumer.com/opensource/lzo/download/lzo-2.03.tar.gz",
                }
            ],
        )
        own = documents.sbom["metadata"]["component"]["evidence"]["occurrences"]
        self.assertNotIn("lzocompress.exe", [o["location"] for o in own])
        text = " ".join(documents.notices.split())
        self.assertIn("LZO 2.03 is distributed under the GPL-2.0-or-later", text)
        self.assertIn("it does not link LZO", text)
        self.assertIn("GNU GENERAL PUBLIC LICENSE", documents.notices)

    def test_a_package_without_the_lzo_programs_lists_no_lzo(self) -> None:
        names = {c["name"] for c in self.generate().sbom["components"]}
        self.assertNotIn("LZO", names)

    def test_ffmpeg_is_listed_with_its_programs_licence_text_and_source(self) -> None:
        self.add_ffmpeg()
        documents = self.generate(FFMPEG_BUILD)
        by_name = {c["name"]: c for c in documents.sbom["components"]}
        ffmpeg = by_name["ffmpeg"]
        self.assertEqual(ffmpeg["version"], "9.0.2")
        self.assertEqual(ffmpeg["licenses"], [{"license": {"id": "GPL-3.0-or-later"}}])
        self.assertEqual(
            ffmpeg["externalReferences"],
            [{"type": "distribution", "url": "https://ffmpeg.org/releases/ffmpeg-9.0.2.tar.xz"}],
        )
        self.assertEqual(
            [o["location"] for o in ffmpeg["evidence"]["occurrences"]],
            ["ffmpeg/ffmpeg.exe", "ffmpeg/ffprobe.exe"],
        )
        own = documents.sbom["metadata"]["component"]["evidence"]["occurrences"]
        self.assertNotIn("ffmpeg/ffmpeg.exe", [o["location"] for o in own])
        self.assertIn("--- ffmpeg/LICENSE ---\nGNU GENERAL PUBLIC LICENSE", documents.notices)
        self.assertEqual(sbom.unaccounted_files(documents.sbom, self.app), [])

    def test_the_notice_names_the_build_the_licence_and_how_the_programs_are_used(self) -> None:
        self.add_ffmpeg()
        text = " ".join(self.generate(FFMPEG_BUILD).notices.split())
        self.assertIn("ffmpeg 9.0.2 is distributed under the GPL-3.0-or-later", text)
        self.assertIn("the archive named under Source", text)
        self.assertIn(f"{FFMPEG_BUILD.archive} (SHA-256 {FFMPEG_BUILD.sha256})", text)
        self.assertIn("published at https://www.gyan.dev/ffmpeg/builds/", text)
        self.assertIn("in the ffmpeg folder beside OpenToonz.exe", text)
        self.assertIn("each as its own process, and does not link FFmpeg", text)
        self.assertIn("Preferences (FFmpeg Path)", text)

    def test_the_windows_package_makes_no_whole_package_gpl_statement(self) -> None:
        """FFmpeg runs as its own process here; nothing GPL is loaded into the application."""
        self.add_ffmpeg()
        self.assertNotIn("Licence of this package.", self.generate(FFMPEG_BUILD).notices)

    def test_a_package_without_the_programs_and_without_a_release_lists_no_ffmpeg(self) -> None:
        names = {c["name"] for c in self.generate().sbom["components"]}
        self.assertNotIn("ffmpeg", names)

    def test_programs_with_no_release_to_name_are_a_problem(self) -> None:
        self.add_ffmpeg()
        with self.assertRaisesRegex(
            components.SbomError, r"ffmpeg/ffmpeg\.exe: FFmpeg programs the bill names no release"
        ):
            self.generate()

    def test_a_release_with_a_program_missing_is_a_problem_whichever_it_is(self) -> None:
        wanted = "ffmpeg 9.0.2: the package holds"
        for held in ((), ("ffmpeg.exe",), ("ffprobe.exe",)):
            with self.subTest(held=held):
                shutil.rmtree(self.app / "ffmpeg", ignore_errors=True)
                for name in (*held, "LICENSE"):
                    write(self.app / "ffmpeg" / name, GPL3_TEXT)
                with self.assertRaisesRegex(components.SbomError, wanted):
                    self.generate(FFMPEG_BUILD)

    def test_programs_without_the_licence_text_are_a_problem(self) -> None:
        self.add_ffmpeg(leave_out="LICENSE")
        with self.assertRaises(components.SbomError) as raised:
            self.generate(FFMPEG_BUILD)
        message = str(raised.exception)
        self.assertIn("ffmpeg/LICENSE is missing from the application", message)
        self.assertIn("ffmpeg 9.0.2: no licence text found for GPL-3.0-or-later", message)

    def test_unknown_dlls_are_all_named_in_one_error(self) -> None:
        write(self.app / "mystery.dll")
        write(self.app / "other" / "strange.dll")
        with self.assertRaises(components.SbomError) as raised:
            self.generate()
        self.assertIn("mystery.dll", str(raised.exception))
        self.assertIn("other/strange.dll", str(raised.exception))


class DocumentTests(MacosFixture):
    def test_the_bill_is_a_cyclonedx_1_5_document_with_the_application_as_its_subject(self) -> None:
        document = self.generate().sbom
        self.assertEqual((document["bomFormat"], document["specVersion"]), ("CycloneDX", "1.5"))
        subject = document["metadata"]["component"]
        self.assertEqual(
            (subject["name"], subject["version"], subject["type"]),
            ("GroundZero", "1.8", "application"),
        )
        self.assertEqual(subject["licenses"], [{"license": {"id": "BSD-3-Clause"}}])
        refs = [c["bom-ref"] for c in document["components"]]
        self.assertEqual(len(refs), len(set(refs)))
        self.assertTrue(document["serialNumber"].startswith("urn:uuid:"))

    def test_one_release_built_in_and_as_a_library_file_is_two_components(self) -> None:
        built_in = components.Component(
            "libdeflate", "1.26", "MIT", "https://example.org/a", linkage="static"
        )
        beside = components.Component(
            "libdeflate",
            "1.26",
            "MIT",
            "https://example.org/b",
            files=("Contents/Frameworks/libdeflate.0.dylib",),
            linkage="dynamic",
        )
        self.assertEqual(sbom.repeated([built_in, beside]), [])
        self.assertEqual(sbom.repeated([beside, built_in, beside]), ["libdeflate 1.26"])
        root = components.Component("GroundZero", "1.8", "BSD-3-Clause", "u", kind="application")
        other = components.Component("zlib", "1", "Zlib", "u", linkage="dynamic")
        document = sbom.cyclonedx(root, [built_in, beside, other], "2026-01-01T00:00:00Z")
        refs = [entry["bom-ref"] for entry in document["components"]]
        self.assertEqual(refs, ["libdeflate@1.26#static", "libdeflate@1.26#dynamic", "zlib@1"])

    def test_notes_follow_the_source_line_inside_the_entry_and_keep_links_whole(self) -> None:
        link = "https://example.org/" + "a/" * 30 + "end"
        part = components.Component(
            "zlib",
            "1",
            "Zlib",
            "https://example.org/zlib-1.tar.gz",
            texts=(("COPYING", "zlib text"),),
            notes=(f"{'word ' * 30}{link}", "second paragraph"),
        )
        root = components.Component("GroundZero", "1.8", "BSD-3-Clause", "u", kind="application")
        lines = sbom.notices_text(root, [part]).splitlines()
        start = lines.index("zlib 1")
        self.assertEqual(
            lines[start + 1 : start + 3],
            ["License: Zlib", "Source: https://example.org/zlib-1.tar.gz"],
        )
        self.assertEqual(lines[start + 3], "")
        self.assertIn(link, lines)
        self.assertTrue(all(len(line) <= 78 or line == link for line in lines[start + 3 :]))
        end = lines.index("second paragraph")
        self.assertEqual(lines[end - 1], "")
        self.assertEqual(lines[end + 1], "=" * 78)
        self.assertEqual(lines[end + 3], "--- COPYING ---")

    def test_an_entry_without_notes_is_laid_out_as_before(self) -> None:
        part = components.Component("zlib", "1", "Zlib", "u", texts=(("COPYING", "zlib text"),))
        root = components.Component("GroundZero", "1.8", "BSD-3-Clause", "u", kind="application")
        lines = sbom.notices_text(root, [part]).splitlines()
        start = lines.index("zlib 1")
        self.assertEqual(lines[start + 1 : start + 4], ["License: Zlib", "Source: u", "=" * 78])

    def test_the_same_inputs_make_the_same_document(self) -> None:
        self.assertEqual(self.generate().sbom, self.generate().sbom)

    def test_notices_names_every_component_and_reproduces_its_text(self) -> None:
        documents = self.generate()
        for entry in [documents.sbom["metadata"]["component"], *documents.sbom["components"]]:
            self.assertIn(f"{entry['name']} {entry['version']}", documents.notices)
        self.assertIn("png licence", documents.notices)
        self.assertIn("Licence text of zod", documents.notices)
        self.assertIn("Node.js is licensed as follows", documents.notices)
        self.assertIn("Redistribution and use in source and binary forms", documents.notices)

    def test_compound_licences_are_expressions_and_single_ones_are_identifiers(self) -> None:
        self.assertEqual(sbom._licenses("MIT"), [{"license": {"id": "MIT"}}])
        self.assertEqual(sbom._licenses("MIT OR ISC"), [{"expression": "MIT OR ISC"}])


class TableTests(unittest.TestCase):
    ALL = (*libraries.STATIC, *libraries.WINDOWS_PREBUILT, libraries.LZO_BUNDLED)

    def test_every_entry_has_an_accepted_licence_and_texts_that_exist(self) -> None:
        for item in self.ALL:
            self.assertIsNone(components.license_problem(item.license), item.name)
            self.assertTrue(item.texts, item.name)
            for text in item.texts:
                if not item.built:
                    self.assertTrue((REPOSITORY / text).is_file(), f"{item.name}: {text}")

    def test_every_thirdparty_folder_is_listed_or_excused(self) -> None:
        folders = {p.name for p in (REPOSITORY / "thirdparty").iterdir() if p.is_dir()}
        listed = {item.folder for item in self.ALL if item.folder}
        excused = set(libraries.NOT_SHIPPED)
        self.assertEqual(folders - listed - excused, set(), "a thirdparty folder with no entry")
        self.assertEqual(listed - folders, set(), "an entry for a folder that is not there")
        self.assertEqual(excused - folders, set(), "an excuse for a folder that is not there")
        self.assertEqual(listed & excused, set())

    def test_otlut_and_its_image_decoder_have_separate_notices(self) -> None:
        entries = {item.name: item for item in libraries.STATIC}
        for name, license_id, license_path in (
            ("OTLUT", "BSD-3-Clause", "thirdparty/otlut/LICENSE"),
            ("stb_image", "MIT", "thirdparty/otlut/STB-LICENSE"),
        ):
            with self.subTest(name=name):
                item = entries[name]
                self.assertEqual(item.license, license_id)
                self.assertEqual(item.texts, (license_path,))
                self.assertEqual(set(item.platforms), {"macos", "windows"})
                self.assertTrue((REPOSITORY / license_path).is_file())

    def test_the_licence_of_the_windows_ffmpeg_build_is_accepted_and_is_the_gpl(self) -> None:
        self.assertIsNone(components.license_problem(libraries.WINDOWS_FFMPEG_LICENSE))
        self.assertTrue(components.is_only_gpl(libraries.WINDOWS_FFMPEG_LICENSE))

    def test_the_keg_override_names_an_accepted_licence(self) -> None:
        for expression, names in libraries.KEG_OVERRIDES.values():
            self.assertIsNone(components.license_problem(expression))
            self.assertTrue(names)

    def test_notes_and_pinned_sources_are_well_formed(self) -> None:
        for name, notes in libraries.NOTES.items():
            self.assertEqual(name, name.lower())
            self.assertTrue(notes, name)
        for (formula, version), url in libraries.GIT_SOURCES.items():
            self.assertIn(formula, libraries.NOTES)
            self.assertTrue(url.startswith("https://") and url.endswith(".tar.gz"), url)
            self.assertRegex(url, r"/[0-9a-f]{40}/", f"{formula} {version}")

    def test_gpl_licences_are_told_from_the_lgpl_ones(self) -> None:
        for expression in (
            "GPL-2.0-or-later",
            "MIT AND GPL-3.0-only",
            "(BSD-3-Clause OR GPL-2.0-only)",
        ):
            self.assertTrue(components.is_gpl(expression), expression)
        for expression in ("LGPL-2.1-or-later", "LGPL-3.0-only AND MIT", "BSD-3-Clause"):
            self.assertFalse(components.is_gpl(expression), expression)

    def test_only_a_licence_that_is_the_gpl_throughout_is_told_from_a_mixed_one(self) -> None:
        for expression in ("GPL-3.0-or-later", "GPL-2.0-only OR GPL-3.0-only", "(GPL-2.0-only)"):
            self.assertTrue(components.is_only_gpl(expression), expression)
        for expression in (
            "0BSD AND GPL-2.0-or-later",
            "(BSD-3-Clause OR GPL-2.0-only) AND MIT",
            "GPL-3.0-or-later WITH GCC-exception-3.1",
            "LGPL-2.1-or-later",
            "MIT",
            "",
        ):
            self.assertFalse(components.is_only_gpl(expression), expression)

    def test_no_qt_plugin_folder_of_the_table_is_one_the_release_leaves_out(self) -> None:
        for folder in libraries.QT_PLUGIN_FOLDERS:
            self.assertIsNone(libraries.left_out_reason(f"{folder}/x.dll"), folder)

    def test_a_path_is_left_out_when_one_of_its_components_names_qt_virtual_keyboard(self) -> None:
        left_out = (
            "Contents/Frameworks/QtVirtualKeyboard.framework/Versions/5/QtVirtualKeyboard",
            "Contents/PlugIns/virtualkeyboard/libqtvirtualkeyboard_thai.dylib",
            "Qt5VirtualKeyboard.dll",
            "VirtualKeyboard/x",
        )
        for relative in left_out:
            reason = libraries.left_out_reason(relative)
            self.assertIn("Qt Virtual Keyboard", reason or "", relative)
        kept = ("Contents/Frameworks/QtGui.framework/QtGui", "virtual/keyboard/x.dll", "a.dll")
        for relative in kept:
            self.assertIsNone(libraries.left_out_reason(relative), relative)

    def test_the_direct3d_compiler_windeployqt_copies_is_left_out_in_any_case(self) -> None:
        for relative in ("D3Dcompiler_47.dll", "d3dcompiler_47.dll"):
            self.assertIn("part of Windows", libraries.left_out_reason(relative) or "", relative)
        self.assertIsNone(libraries.left_out_reason("d3dcompiler.txt"))

    def test_the_fallback_text_is_a_text_the_repository_keeps(self) -> None:
        found = components.fallback_text("LGPL-2.1-or-later")
        self.assertIn("Version 2.1, February 1999", (found or ("", ""))[1])


if __name__ == "__main__":
    unittest.main()
