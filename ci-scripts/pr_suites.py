"""Select independent PR suites from both sides of the merge-base diff."""
import os
import re
import subprocess
import sys
from pathlib import Path

# Multiple matches are intentional. Keep broad integration and performance
# runs out of this table. Unknown source paths still build Windows and macOS.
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
REGRESSION = {"external", "reliability", "deformer", "autopatch", "stream",
              "fxrender", "ffmpeg", "exr", "psd"}
LINUX = {"linux", "ci", "mcp", "external", "glb", "repeat", "plugin", "pureref",
         "style", "wiki", "notes", "neural", "seexpr", "cel", "lut"}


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
    if suites is None:  # Preserve the original platform matrix outside PRs.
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


def main():
    if sys.argv[1] == "configure":
        raw = os.environ.get("PR_SUITES", "")
        if os.environ.get("GITHUB_EVENT_NAME") == "pull_request" and not raw:
            raise SystemExit("Missing pull request test plan")
        selected = set(raw.strip(",").split(",")) if raw else None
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
    suites = select(os.fsdecode(diff).split("\0"))
    plan = "," + ",".join(sorted(suites)) + ","
    linux = bool(suites & LINUX)
    print("Selected PR suites:", ", ".join(sorted(suites)) or "build only")
    with Path(os.environ["GITHUB_OUTPUT"]).open("a", encoding="utf-8") as out:
        print(f"suites={plan}", file=out)
        print(f"linux={str(linux).lower()}", file=out)


if __name__ == "__main__":
    main()
