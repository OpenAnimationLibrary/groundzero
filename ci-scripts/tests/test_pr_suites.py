"""Exercise the same selector and build flags as PR Checks, without a native build."""
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SCRIPTS))
from pr_suites import LINUX, build_plan, flags, platforms, select


class PullRequestSuites(unittest.TestCase):
    def test_windows_default_and_platform_union(self):
        cases = [
            (["toonz/sources/tnztools/rasterselection.cpp",
              "toonz/sources/include/tools/rasterselection.h"], set()),
            (["toonz/sources/newcomponent.cpp", "doc/macos.md"], set()),
            ([".github/workflows/workflow_windows.yml", "installer/windows/setup.ps1"], set()),
            (["toonz/sources/stdfx/celcolor.cpp"], set()),
            (["toonz/sources/qt/cocoa.mm", "stuff/Info.plist"], {"macos"}),
            ([".github/workflows/workflow_macos.yml"], {"macos"}),
            ([".github/workflows/workflow_linux.yml"], {"linux"}),
            (["stuff/application.desktop", "src/x11/display.cpp"], {"linux"}),
            (["toonz/sources/glb/model.cpp"], {"linux"}),
            (["toonz/sources/CMakeLists.txt"], {"linux", "macos"}),
            (["thirdparty/library/src/foo.cpp"], {"linux", "macos"}),
            (["src/darwin/window.cpp", "src/linux/window.cpp"], {"linux", "macos"}),
        ]
        for paths, expected in cases:
            with self.subTest(paths=paths):
                self.assertEqual(platforms(paths), expected)

    def test_otlut_changes_reuse_native_tests(self):
        for path in ("thirdparty/otlut/src/palette_fit.cpp",
                     "toonz/sources/otlut/tests/test_lut_task.cpp",
                     "toonz/sources/toonzqt/lutgenerator.cpp"):
            with self.subTest(path=path):
                suites = select([path])
                self.assertIn("otlut", suites)
                self.assertIn("linux", platforms([path]))
                for platform in ("linux", "macos", "windows"):
                    self.assertIn("-DBUILD_OTLUT_TESTS=ON", flags(suites, platform))
        self.assertNotIn("OTLUT", flags({"ui"}, "windows"))
        self.assertIn("OTLUT", flags(None, "linux"))

    def test_only_full_manual_or_release_dispatch_enables_all_targets(self):
        for event, baseline in [("push", False), ("workflow_dispatch", True)]:
            suites = build_plan(event, "", baseline)
            self.assertEqual(suites, {"ui", "package"})
            self.assertNotIn("SCENEBENCH", flags(suites, "windows"))
        self.assertIsNone(build_plan("workflow_dispatch", "", False))
        self.assertEqual(build_plan("pull_request", ",ui,", True), {"ui"})
        self.assertEqual(build_plan("pull_request", ",,", True), set())
        with self.assertRaises(SystemExit):
            build_plan("pull_request", "", True)

    def test_component_lists_and_test_registration(self):
        with tempfile.TemporaryDirectory() as tmp:
            def git(*args):
                subprocess.run(["git", "-c", "user.name=CI", "-c", "user.email=ci@example.org",
                                *args], cwd=tmp, check=True)

            git("init", "-q")
            root = Path(tmp, "toonz/sources")
            component = root / "am/CMakeLists.txt"
            component.parent.mkdir(parents=True)
            before = ("add_library(otam STATIC\n    ammodel.cpp ammodel.h\n)\n"
                      "if(BUILD_AM_TESTS)\nendif()\n"
                      "if(APPLE)\nset(SOURCES\n    view.cpp\n)\nendif()\n")
            component.write_text(before)
            git("add", ".")
            git("commit", "-qm", "base")
            git("tag", "base")
            output = Path(tmp, "plan")
            source = before.replace("ammodel.h", "ammodel.h amselection.h")
            test = ("    add_executable(amselection_test tests/amselection_test.cpp)\n"
                    "    target_link_libraries(amselection_test PRIVATE otam)\n"
                    "    add_test(NAME amselection COMMAND amselection_test)\n"
                    "    set_tests_properties(amselection PROPERTIES LABELS regression)\n")
            registered = source.replace("endif()", test + "endif()", 1)
            cases = [
                (source, None, False),
                (registered, None, False),
                (source.replace("amselection.h", "macosview.cpp"), None, True),
                (source.replace("view.cpp", "other.cpp"), None, True),
                (source + "target_link_libraries(otam Qt5::Svg)\n", None, True),
                (registered.replace("PRIVATE otam", "PRIVATE Other::Lib"), None, True),
                (source, ("common.cpp", "#ifdef __APPLE__\n#endif\n"), True),
                (source, ("other/CMakeLists.txt", "set(SOURCES\n    new.cpp\n)\n"), True),
                (source, ("CMakeLists.txt", "project(Test)\n"), True),
                (None, None, True),
            ]
            for text, extra, mac in cases:
                with self.subTest(text=text, extra=extra):
                    git("reset", "--hard", "-q", "base")
                    if text is None:
                        component.unlink()
                    else:
                        component.write_text(text)
                    if extra:
                        path = root / extra[0]
                        path.parent.mkdir(parents=True, exist_ok=True)
                        path.write_text(extra[1])
                    git("add", "toonz")
                    git("commit", "-qm", "component")
                    output.unlink(missing_ok=True)
                    subprocess.run([sys.executable, str(SCRIPTS / "pr_suites.py"), "base", "HEAD"],
                                   env=dict(os.environ, GITHUB_OUTPUT=str(output)), cwd=tmp,
                                   stdout=subprocess.PIPE, check=True)
                    result = output.read_text().splitlines()
                    self.assertIn("linux=true", result)
                    self.assertIn("macos=" + str(mac).lower(), result)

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

    def test_retained_svg_selects_cast_workflow_independently(self):
        for path in ("toonzlib/tests/castworkflow_test.cpp", "toonzlib/txshsvglevel.cpp",
                     "include/toonz/txshsvglevel.h"):
            with self.subTest(path=path):
                suites = select(["toonz/sources/" + path])
                self.assertEqual(suites, {"castworkflow", "regression"})
                self.assertEqual(flags(suites, "windows"), "-DBUILD_CASTWORKFLOW_TESTS=ON")

    def test_environment_generators_use_native_am_fx(self):
        for path in ("stdfx/environmentfx.h", "am/tests/amfx_test.cpp"):
            with self.subTest(path=path):
                suites = select(["toonz/sources/" + path])
                self.assertEqual(suites, {"amfx", "regression"})
                self.assertEqual(flags(suites, "windows"), "-DBUILD_AM_LEVEL_TESTS=ON")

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

    def test_release_helpers_run_the_publication_fixtures(self):
        for path in (".github/scripts/attach_release.sh", ".github/scripts/qualified_windows.py",
                     ".github/scripts/test_qualified_windows.py", ".github/workflows/release.yml"):
            self.assertIn("notes", select([path]), path)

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
                             ["suites=,cel,seexpr,", "linux=true", "macos=false"])
            # A guarded change in a common file must also request a Mac.
            Path(tmp, "portable.cpp").write_text("#ifdef __APPLE__\n#endif\n")
            git("add", "portable.cpp")
            git("-c", "user.name=CI", "-c", "user.email=ci@example.org",
                "commit", "-qm", "platform guard")
            output.unlink()
            subprocess.run([sys.executable, str(SCRIPTS / "pr_suites.py"), "HEAD^", "HEAD"],
                           env=dict(os.environ, GITHUB_OUTPUT=str(output)), cwd=tmp, check=True)
            self.assertEqual(output.read_text().splitlines(),
                             ["suites=,,", "linux=false", "macos=true"])
