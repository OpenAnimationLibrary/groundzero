"""Exercise the same selector and build flags as PR Checks, without a native build."""
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SCRIPTS))
from pr_suites import LINUX, flags, select


class PullRequestSuites(unittest.TestCase):
    def test_animate_tool(self):
        suites = select(["toonz/sources/tnztools/edittool.cpp",
                         "toonz/sources/include/tools/tooloptions.h"])
        self.assertEqual(suites, {"ui"})
        self.assertFalse(suites & LINUX)
        self.assertEqual(flags(suites, "windows"), "-DBUILD_UI_PORT_TESTS=ON")

    def test_automation_does_not_request_fx(self):
        suites = select(["toonz/sources/toonz/automation_live_scene.cpp"])
        self.assertEqual(suites, {"mcp"})
        self.assertEqual(flags(suites, "linux"), "-DBUILD_UI_PORT_TESTS=ON")

    def test_external_process_is_independent(self):
        suites = select(["toonz/sources/tnzbase/texternfx.cpp"])
        self.assertEqual(suites, {"external", "regression"})
        self.assertEqual(flags(suites, "linux"), "-DBUILD_EXTERNAL_FX_TESTS=ON")

    def test_fx_suites_are_independent(self):
        root = "toonz/sources/stdfx/"
        self.assertEqual(select([root + "celcolorkeep.cpp"]), {"cel"})
        self.assertEqual(select([root + "seexpr3dfx.inc"]), {"seexpr"})
        self.assertEqual(select([root + "particlecache.cpp"]), {"particle"})
        self.assertEqual(flags({"cel"}, "macos"), "")

    def test_multicomponent_union(self):
        suites = select(["toonz/sources/toonz/automation_live_scene.cpp",
                         "toonz/sources/stdfx/glbmodelfx.cpp",
                         "toonz/sources/stdfx/seexprattributefx.cpp"])
        self.assertEqual(suites, {"mcp", "cel", "seexpr", "glb"})
        self.assertTrue(suites & LINUX)
        self.assertNotIn("PARTICLE", flags(suites, "linux"))

    def test_native_hooks(self):
        suites = select(["toonz/sources/toonzlib/tstageobject.cpp"])
        self.assertTrue({"ui", "native"} <= suites)
        self.assertIn("UI_PORT", flags(suites, "macos"))

    def test_package_lifecycle(self):
        suites = select([".github/workflows/release.yml"])
        self.assertIn("package", suites)
        self.assertEqual(flags(suites, "windows"), "-DBUILD_PACKAGE_SMOKE_TESTS=ON")
        self.assertEqual(flags(suites, "linux"), "")
        self.assertEqual(flags(suites | {"seexpr"}, "macos"), "-DBUILD_SEEXPR_TESTS=ON")

    def test_unmapped_code_keeps_build_without_test_targets(self):
        self.assertEqual(flags(select(["toonz/sources/newcomponent.cpp"]), "windows"), "")
        self.assertIn("SCENEBENCH", flags(None, "linux"))
        self.assertNotIn("SCENEBENCH", flags({"ui", "mcp", "cel"}, "linux"))

    def test_rename_uses_both_paths_and_only_emits_known_tokens(self):
        with tempfile.TemporaryDirectory() as tmp:
            def git(*args):
                return subprocess.check_output(["git", *args], cwd=tmp)

            git("init", "-q")
            before = "sources/stdfx/seexpr.cpp"
            after = "sources/stdfx/cel\ninjected=false.cpp"
            Path(tmp, "sources/stdfx").mkdir(parents=True)
            Path(tmp, before).write_text("fixture")
            git("add", ".")
            for message in ("before", "after"):
                if message == "after":
                    git("mv", before, after)
                git("-c", "user.name=CI", "-c", "user.email=ci@example.org",
                    "commit", "-qm", message)
            output = Path(tmp, "plan")
            subprocess.run([sys.executable, str(SCRIPTS / "pr_suites.py"), "HEAD^", "HEAD"],
                           env=dict(os.environ, GITHUB_OUTPUT=str(output)), cwd=tmp, check=True)
            self.assertEqual(output.read_text().splitlines(),
                             ["suites=,cel,seexpr,", "linux=true"])
