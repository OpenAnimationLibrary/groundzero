"""Exercise Windows staging and both distribution formats without a native build."""

from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
import zipfile

import package_windows as windows


class WindowsPackageTests(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        root = Path(directory.name)
        self.source = root / "RelWithDebInfo"
        self.source.mkdir()
        self.application = root / "Opentoonz"
        self.archive = root / "release.zip"
        self.programs = {
            "OpenToonz.exe", "tcleanup.exe", "tcomposer.exe", "tconverter.exe",
            "tfarmcontroller.exe", "tfarmserver.exe", "lzocompress.exe", "lzodecompress.exe",
            "otlut.exe",
        }
        for name in self.programs:
            (self.source / name).write_bytes(b"runtime")

    def test_native_suite_stays_in_the_build_tree(self):
        kept = {"image.dll", "OpenToonz.exe.manifest", "seexpr-calc.exe", "seexpr-graph.exe"}
        excluded = {
            "brushstroke_test.exe", "future_driver.EXE", "seexpr_host_example.exe",
            "seexpr_batch_fixture.exe", "particlecache_demo.exe", "mcp_fake_rhubarb.exe",
            "compat_regression.exe", "SeExprSdkFixture.dll", "seexprinvalidfixture.DLL",
            "future_driver.exe.manifest", "future_driver.lib", "future_driver.exp",
            "groundzero_seexpr_core.lib", "OpenToonz.pdb", "OpenToonz.exe.local",
        }
        for name in kept | excluded:
            (self.source / name).write_bytes(b"fixture")
        windows.stage(self.source, self.application)
        self.assertEqual({p.name for p in self.application.iterdir()}, self.programs | kept)
        for name in excluded:
            self.assertEqual((self.source / name).read_bytes(), b"fixture")
        with self.assertRaises(FileExistsError):
            windows.stage(self.source, self.application)

    def test_missing_runtime_helper_stops_packaging(self):
        (self.source / "lzodecompress.exe").unlink()
        with self.assertRaisesRegex(ValueError, "lzodecompress.exe"):
            windows.stage(self.source, self.application)

    def test_portable_application_checks_late_additions(self):
        windows.stage(self.source, self.application)
        for name in ("otdev-recorder/ffmpeg.exe", "neural-style/groundzero-style-worker.exe",
                     "cadmium-sidecar.exe", "sdk/python/SeExprPy/_core.pdb"):
            path = self.application / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()
        windows.verify(self.application)
        for name in ("new_test.EXE", "neural-style/probe.exe", "OpenToonz.lib",
                     "ui_check.exe.manifest", "SeExprInvalidFixture.dll", "tconverter.exe.local"):
            with self.subTest(name=name):
                path = self.application / name
                path.touch()
                with self.assertRaisesRegex(ValueError, "Unexpected Windows package"):
                    windows.verify(self.application)
                path.unlink()

    def test_release_checks_the_zip_including_nested_programs(self):
        programs = self.programs | {"ffmpeg/ffmpeg.exe", "ffmpeg/ffprobe.exe",
                                    "otdev-recorder/ffmpeg.exe", "mcp/node/node.exe"}
        with zipfile.ZipFile(self.archive, "w") as archive:
            for name in programs:
                archive.writestr("GroundZero/" + name, b"runtime")
        windows.verify(self.archive)
        with zipfile.ZipFile(self.archive, "a") as archive:
            archive.writestr("GroundZero/seexpr_host_example.exe", b"example")
        with self.assertRaisesRegex(ValueError, "seexpr_host_example.exe"):
            windows.verify(self.archive)


if __name__ == "__main__":
    unittest.main()
