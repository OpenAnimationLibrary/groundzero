"""Guard the standard Windows recorder wiring and portable layout."""
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]


class RecorderIntegration(unittest.TestCase):
    def test_native_sources(self):
        src = ROOT / "toonz/sources/toonz"
        cmake = (src / "CMakeLists.txt").read_text(encoding="utf-8")
        for name in ("otdevrecorder.cpp", "otdevrecorderapp.cpp", "otdevrecorder.h"):
            self.assertTrue((src / "recorder" / name).is_file())
            self.assertIn("recorder/" + name, cmake)
        main = (src / "main.cpp").read_text(encoding="utf-8")
        self.assertEqual(main.count("new OtDevRecorder("), 1)
        self.assertIn("QDir(portable).exists() ? portable : userDir", main)
        self.assertIn("otdev-recorder/ffmpeg.exe", main)
        prefs = (src / "preferencespopup.cpp").read_text(encoding="utf-8")
        self.assertIn("OtDevRecorder::addInterfacePreference(lay)", prefs)

    def test_packages(self):
        for name in ("workflow_windows.yml", "release.yml"):
            workflow = (ROOT / ".github/workflows" / name).read_text(encoding="utf-8")
            self.assertNotIn("recorder/enable.py", workflow)
            self.assertIn("otdev-recorder", workflow)
            self.assertIn("recorder-encoder", workflow)
