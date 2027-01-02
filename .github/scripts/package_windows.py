"""Stage Windows application files separately from the native test suite."""

import argparse
from pathlib import Path
import shutil
import zipfile


# Only these programs come from the shared MSBuild output. New test targets,
# including ones without a _test suffix, stay available to CTest by default.
REQUIRED = {
    "opentoonz.exe", "tcleanup.exe", "tcomposer.exe", "tconverter.exe",
    "tfarmcontroller.exe", "tfarmserver.exe", "lzocompress.exe", "lzodecompress.exe",
    "otlut.exe",
}
PROGRAMS = REQUIRED | {"seexpr-calc.exe", "seexpr-graph.exe"}
# Workers and encoders are deployed by later steps, at these exact paths.
RECORDER = "otdev-recorder/ffmpeg.exe"
MEDIA = {"ffmpeg/ffmpeg.exe", "ffmpeg/ffprobe.exe", "mcp/node/node.exe"}
WORKERS = {"cadmium-sidecar.exe", "neural-style/groundzero-style-worker.exe"}
TEST_DLLS = {"seexprsdkfixture.dll", "seexprinvalidfixture.dll", "opengl32.dll",
             "libgallium_wgl.dll"}
BUILD_FILES = (".lib", ".exp", ".pdb", ".ilk", ".iobj", ".ipdb")


def require_programs(names, required):
    missing = required - names
    if missing:
        raise ValueError("Missing Windows programs: " + ", ".join(sorted(missing)))


def stage(source, destination):
    """Create a fresh application directory without modifying the build tree."""
    files = {p.name.casefold(): p for p in source.iterdir() if p.is_file()}
    require_programs(set(files), REQUIRED)
    destination.mkdir()
    for name, path in files.items():
        if (name.removesuffix(".manifest") in PROGRAMS or
                (name.endswith(".dll") and name not in TEST_DLLS)):
            shutil.copy2(path, destination / path.name)
    skipped = sum(name.endswith(".exe") and name not in PROGRAMS for name in files)
    print(f"Left {skipped} non-application executables in the build tree")


def verify(package):
    """Check the portable artifact or release ZIP, including files added after staging."""
    required = REQUIRED | {RECORDER}
    allowed = PROGRAMS | {RECORDER}
    if package.is_dir():
        allowed |= WORKERS
        names = [p.relative_to(package).as_posix() for p in package.rglob("*") if p.is_file()]
    else:
        required |= MEDIA
        allowed |= MEDIA
        with zipfile.ZipFile(package) as archive:
            names = []
            for entry in archive.infolist():
                if not entry.filename.startswith("GroundZero/"):
                    raise ValueError(f"File outside GroundZero folder: {entry.filename}")
                if not entry.is_dir():
                    names.append(entry.filename.removeprefix("GroundZero/"))

    paths = {name.casefold() for name in names}
    unexpected = set()
    for path in paths:
        filename = path.rsplit("/", 1)[-1]
        if (path.endswith((".exe", ".exe.manifest")) and
                path.removesuffix(".manifest") not in allowed):
            unexpected.add(path)
        if filename in TEST_DLLS or path.endswith(".exe.local"):
            unexpected.add(path)
        # Separate SDK folders may carry their own debug symbols.
        if "/" not in path and path.endswith(BUILD_FILES):
            unexpected.add(path)
    if unexpected:
        raise ValueError("Unexpected Windows package files: " + ", ".join(sorted(unexpected)))
    require_programs(paths, required)
    print("Windows package programs:", ", ".join(sorted(paths & allowed)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    copy = commands.add_parser("stage")
    copy.add_argument("source", type=Path)
    copy.add_argument("destination", type=Path)
    check = commands.add_parser("verify")
    check.add_argument("package", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "stage":
            stage(args.source, args.destination)
        else:
            verify(args.package)
    except (OSError, ValueError, zipfile.BadZipFile) as error:
        parser.exit(1, f"Windows packaging failed: {error}\n")


if __name__ == "__main__":
    main()
