"""Select independent PR suites from both sides of the merge-base diff."""
import os
import re
import subprocess
import sys
from pathlib import Path

# Multiple matches are intentional. Keep broad integration and performance
# runs out of this table. Unknown source paths still build Windows.
RULES = {
    "native": r"integrationtest|/run_native_ui_test|/functiontree|/tstageobject|/txsheet|/brush|/mainwindow|/main\.cpp$",
    "ui": r"/(tnztools|toonzqt|include/(tools|toonzqt))/|/toonz/(tests/)?(ui_|.*(?:viewer|popup|panel|tool|window|timeline|xsheet|schematic|function|workflow|selection))|/tstageobject|/txsheet",
    "mcp": r"^tools/mcp/|/(automation|mcp[_./]|mcp[a-z]+integration|fixtures/corpus|qtofflinegl|tcodec)",
    "external": r"/(texternfx|externfx|external_image|external-fx/|addfxcontextmenu|insertfxpopup)",
    "seexpr": r"seexpr",
    "particle": r"particle|referencecolormatch",
    "cadmium": r"cadmium",
    "neural": r"neural[-_]?style|neural[-_]?temporal",
    "glb": r"/(glb|amlevel|ammodel|t3drender|amtoolprojection)",
    "repeat": r"repeat|toonzqt/tests/cmakelists",
    "plugin": r"pluginmanager",
    "pureref": r"pureref",
    "style": r"stuff/config/qss/|compile_qss|style-toolchain/",
    "wiki": r"doc/production-journal/|style-toolchain/",
    "notes": r"release_notes|changelog",
    "ci": r"^\.github/workflows/|^ci-scripts/",
    "package": r"(^|/)(packag|installer|deploy|macos_bundle|mcp_release_package|release\.yml|seexpr-package-smoke|workflow_windows\.yml|workflow_macos\.yml|recorder/)|^thirdparty/",
    "linux": r"linux|appimage|\.desktop$|cmakelists\.txt$|\.cmake$",
    "reliability": r"imagecache|rastercache|/t(raster(?!fx)|image)|/common/(timage|traster|tcache)|/tests/.*(save|load|reliability)|/brush|/selection",
    "ffmpeg": r"ffmpeg|tiio_gif|/gif",
    "exr": r"openexr|/[^/]*exr",
    "psd": r"psd",
    "stream": r"tstream|tiostream",
    "deformer": r"deform|plastic",
    "autopatch": r"autopatch",
    "fxrender": r"fxrender|/tvrender/|/trasterfx|/tfx\.",
    "lut": r"lut3d|3dlut",
}

# Keys are also used in the workflow conditions. Test hooks for native MCP
# live in the UI target. Reference color match shares the LUT target.
FLAGS = {
    "native": "UI_PORT", "ui": "UI_PORT", "mcp": "UI_PORT", "external": "EXTERNAL_FX",
    "cel": "CELFX", "seexpr": "SEEXPR", "cadmium": "CADMIUM",
    "particle": "PARTICLE_CACHE LUT3D", "neural": "LUT3D", "lut": "LUT3D",
    "reliability": "RELIABILITY", "deformer": "DEFORMER",
    "autopatch": "AUTOPATCH", "stream": "STREAM", "fxrender": "FXRENDER",
    "ffmpeg": "FFMPEG", "exr": "EXR", "psd": "PSD",
}
# The PR label runner sees only the CTest targets enabled by FLAGS for this
# diff. Never pass the unrestricted matrix (None) for a PR or push.
REGRESSION = {"external", "reliability", "deformer", "autopatch", "stream",
              "fxrender", "ffmpeg", "exr", "psd"}
LINUX = {"linux", "mcp", "external", "glb", "repeat", "plugin", "pureref",
         "style", "wiki", "notes", "neural", "seexpr", "lut"}


# Platform selection is separate from test selection. In particular, editing a
# Windows workflow matches "ci" but should not start a Linux or Apple build.
APPLE = re.compile(r"macos|darwin|osx|cocoa|apple|coregraphics|metalview|"
                   r"(^|[/_.-])mac([/_.-]|$)|\.(m|mm|plist|entitlements|dmg)$")
LINUX_PATH = re.compile(r"linux|appimage|ubuntu|wayland|x11|\.desktop$")
SHARED = re.compile(r"(^|/)(thirdparty|cmake|unix|posix|dependencies|packaging|deploy)/"
                    r"|cmakelists\.txt$|\.cmake$|(^|/)(vcpkg|conanfile)\."
                    r"|^\.github/workflows/(nightly|release)\.yml$"
                    r"|^ci-scripts/(pr_suites|run_regression_tests)\.py$")
WINDOWS = re.compile(r"(^|[/_.-])(windows|win32|win64|msvc|wintab)([/_.-]|$)|\.(bat|cmd|ps1)$")


def platforms(paths):
    """Union the requirements of both sides of renames and mixed changes."""
    result = set()
    for path in paths:
        path = path.lower()
        if not path or path.endswith((".md", ".rst")):
            continue
        apple, linux = APPLE.search(path), LINUX_PATH.search(path)
        if apple:
            result.add("macos")
        if linux:
            result.add("linux")
        if apple or linux or WINDOWS.search(path):
            continue
        if SHARED.search(path):
            result.update(("macos", "linux"))
        # Keep jobs that own a distinct Linux-only test or CI contract.
        if path.startswith(("ci-scripts/", ".github/workflows/")) or select([path]) & LINUX:
            result.add("linux")
    return result


def select(paths):
    suites = set()
    for path in paths:
        path = path.lower()
        matches = {key for key, pattern in RULES.items() if re.search(pattern, path)}
        if ("/stdfx/" in path or "/layouts/fxs/" in path or "/celcolor" in path
                or "/t3drender" in path) and not matches.intersection(
                    {"seexpr", "particle", "neural", "lut", "autopatch", "fxrender"}):
            matches.add("cel")
        if "native" in matches:
            matches.add("ui")
        suites.update(matches)
    if suites & REGRESSION:
        suites.add("regression")
    return suites


def flags(suites, platform):
    if suites is None:  # Full qualification (release or manual).
        targets = set("UI_PORT LUT3D PARTICLE_CACHE RELIABILITY DEFORMER AUTOPATCH "
                      "STREAM SCENEBENCH FXRENDER FFMPEG PSD EXR SEEXPR CADMIUM CELFX".split())
    else:
        targets = {flag for key in suites for flag in FLAGS.get(key, "").split()}
    # The installed application smoke test calls --test-seexpr-native.
    # Build just its entry point when no language/FX tests were requested.
    if suites and "package" in suites and platform != "linux" and "seexpr" not in suites:
        targets.add("PACKAGE_SMOKE")
    if platform == "macos":
        targets -= {"CADMIUM", "CELFX"}
    return " ".join(f"-DBUILD_{target}_TESTS=ON" for target in sorted(targets))


def build_plan(event, raw, baseline):
    if event == "pull_request":
        if not raw:
            raise SystemExit("Missing pull request test plan")
        return set(raw.strip(",").split(",")) - {""}
    if event == "workflow_dispatch" and not baseline:
        # Full regression is called by the manual release workflow or directly.
        return None
    return {"ui", "package"}


def main():
    if sys.argv[1] == "configure":
        selected = build_plan(os.environ.get("GITHUB_EVENT_NAME"),
                              os.environ.get("PR_SUITES", ""),
                              os.environ.get("BASELINE_ONLY") == "true")
        args = flags(selected, sys.argv[2])
        print("CMake tests:", args or "(none)")
        with Path(os.environ["GITHUB_ENV"]).open("a", encoding="utf-8") as out:
            print(f"TEST_FLAGS={args}", file=out)
        return

    base, head = sys.argv[1:]
    # --no-renames includes deleted as well as added names. NUL delimiters
    # preserve unusual filenames and avoid the API's 3,000-file limit.
    diff = subprocess.check_output(
        ["git", "diff", "--name-only", "-z", "--no-renames", f"{base}...{head}"])
    paths = os.fsdecode(diff).split("\0")
    suites = select(paths)
    extra = platforms(paths)
    # A platform guard may change inside an otherwise portable source file.
    # Inspect added/deleted lines only, never print diff content in CI.
    guards = {"macos": "__APPLE__|Q_OS_(MAC|DARWIN)|TARGET_OS_OSX|MACOSX",
              "linux": "__linux__|Q_OS_LINUX|__gnu_linux__",
              "unix": "Q_OS_UNIX|__unix__|_POSIX_VERSION"}
    for platform, pattern in guards.items():
        if extra == {"macos", "linux"}:
            break
        if platform in extra:
            continue
        changed = subprocess.check_output(
            ["git", "diff", "--no-renames", "--name-only", "-z", "-G", pattern,
             f"{base}...{head}", "--", "*.cpp", "*.c", "*.h", "*.hpp", "*.cc", "*.cxx"])
        if changed:
            extra.update({"macos", "linux"} if platform == "unix" else {platform})
    plan = "," + ",".join(sorted(suites)) + ","
    print("Additional native platforms:", ", ".join(sorted(extra)) or "none")
    print("Selected PR suites:", ", ".join(sorted(suites)) or "build only")
    with Path(os.environ["GITHUB_OUTPUT"]).open("a", encoding="utf-8") as out:
        print(f"suites={plan}", file=out)
        for platform in ("linux", "macos"):
            print(f"{platform}={str(platform in extra).lower()}", file=out)


if __name__ == "__main__":
    main()
