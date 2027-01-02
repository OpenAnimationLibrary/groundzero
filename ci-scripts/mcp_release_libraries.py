"""The native programs and libraries of a release application, as bill-of-materials components.

macOS: every Mach-O file the archive holds below Frameworks and PlugIns is traced to the
Homebrew keg it was copied from (by file name and Mach-O UUID, which install-name rewriting
keeps), and the keg's own sbom.spdx.json gives the version, licence and source it was installed
with. Windows: every DLL is matched to a component by name (WINDOWS_PREBUILT), and the programs
of the ffmpeg folder are the FFmpeg component of the pinned release. A file that neither
platform can place is a problem, not a skipped file.

Code that is compiled into the application's own libraries (the thirdparty folder) cannot be
found by scanning, so STATIC lists it; test_mcp_release_sbom.py checks that every thirdparty
folder is either listed or named in NOT_SHIPPED with the reason.
"""

from __future__ import annotations

import fnmatch
import json
import os
from collections.abc import Callable, Iterable
from dataclasses import dataclass, field, replace
from pathlib import Path

from mcp_release_components import (
    Component,
    Problems,
    SbomError,
    fallback_text,
    is_gpl,
    is_only_gpl,
    license_files,
    load_texts,
)

SOURCE = Path(__file__).resolve().parents[1]
REPOSITORY_URL = "https://github.com/OpenAnimationLibrary/groundzero"
MACHO_MAGIC = frozenset(
    {
        b"\xfe\xed\xfa\xce",
        b"\xce\xfa\xed\xfe",
        b"\xfe\xed\xfa\xcf",
        b"\xcf\xfa\xed\xfe",
        b"\xca\xfe\xba\xbe",
        b"\xbe\xba\xfe\xca",
    }
)
# The programs and libraries the application's own build makes; Windows names their DLLs.
OWN_LIBRARIES = (
    "colorfx",
    "image",
    "sound",
    "tfarm",
    "tnzbase",
    "tnzcore",
    "tnzext",
    "tnzstdfx",
    "tnztools",
    "toonzlib",
    "toonzpreview",
    "toonzqt",
)
# Qt 5.15.19 is distributed here under the LGPL v3 (stuff/doc/LICENSE/LICENSE_qt.txt); Homebrew
# lists every licence Qt is offered under, and its keg also holds the commercial agreement.
KEG_OVERRIDES = {
    "qt@5": ("LGPL-3.0-only", ("LICENSE.LGPLv3",)),
}
# What the release leaves out of the package: (a fragment of a lowercase path component, why).
# mcp_release_package.py removes every path that has such a component, and the bill of materials
# refuses an application that holds one. Qt Virtual Keyboard is offered under the GPL v3 or a
# commercial licence only, never the LGPL, and the application does not use it: macdeployqt and
# windeployqt copy it because the Qt installation has it. windeployqt also copies Microsoft's
# Direct3D shader compiler beside the application; Windows has had that DLL in System32 since
# 8.1, and the archive carries no licence for a copy of its own.
LEFT_OUT = (
    (
        "virtualkeyboard",
        "Qt Virtual Keyboard is GPL-3.0 or commercial only and the application does not use it",
    ),
    (
        "d3dcompiler_47.dll",
        "the Direct3D shader compiler is part of Windows and is loaded from there",
    ),
)
QT_PLUGIN_FOLDERS = (
    "audio",
    "bearer",
    "iconengines",
    "imageformats",
    "mediaservice",
    "platforminputcontexts",
    "platforms",
    "playlistformats",
    "printsupport",
    "qmltooling",
    "scenegraph",
    "styles",
)
# Every thirdparty folder no component of STATIC or WINDOWS_PREBUILT accounts for, and why.
NOT_SHIPPED = {
    "boost": "holds only the copy instructions; Windows Boost is listed from the stuff licence",
    "canon": "Canon SDK support is off (WITH_CANON)",
    "libusb": "libusb is not linked on Windows, and macOS links Homebrew's",
    "litert": "the neural style host is not part of the archive",
    "quicktime": "QuickTime support is not built",
}


# LZO is GPL-2.0-or-later and is compiled into these two programs and nothing else: the
# application starts them as separate programs (toonz/sources/common/trasterimage/tcodec.cpp).
LZO_PROGRAMS = ("lzocompress", "lzodecompress")
# The licence of the static Windows FFmpeg build (gyan.dev "essentials": --enable-gpl and
# --enable-version3), and where its builds are published.
WINDOWS_FFMPEG_LICENSE = "GPL-3.0-or-later"
WINDOWS_FFMPEG_BUILDS = "https://www.gyan.dev/ffmpeg/builds/"
# The ffmpeg and ffprobe programs of a package, in this folder: Contents/Resources/ffmpeg on macOS,
# ffmpeg beside OpenToonz.exe on Windows (where the programs are ffmpeg.exe and ffprobe.exe). The
# editor starts them for movie and sound formats (its FFmpeg Path preference defaults to this
# folder), and the MCP server's worker starts them for MP4 output.
FFMPEG_FOLDER = "ffmpeg"
FFMPEG_PROGRAMS = ("ffmpeg", "ffprobe")
# The licence text of the Windows FFmpeg build, which the package keeps beside the programs.
FFMPEG_LICENSE_FILE = "LICENSE"
# A GPL component's source must be exact: Homebrew's record names an archive for most formulae,
# but x264 is built from a git revision, so its record names only the repository. The archive of
# that revision, by (formula, version): the `revision` of the formula's stable URL, from
# `brew info --json=v2 x264`.
GIT_SOURCES = {
    ("x264", "r3222"): (
        "https://code.videolan.org/videolan/x264/-/archive/"
        "b35605ace3ddf7c1a5d67a2eb553f034aef41d55/"
        "x264-b35605ace3ddf7c1a5d67a2eb553f034aef41d55.tar.gz"
    ),
}
# What NOTICES says about a component beyond its licence, by lowercase name: where it is in the
# package and how the application uses it. A GPL component also gets a paragraph that names
# the licence and the exact source (component_notes).
NOTES = {
    "otlut": (
        "The OTLUT core is linked into the editor's palette-to-LUT generator "
        "and the bundled otlut command-line helper. The integrated source "
        "and local changes are in thirdparty/otlut in " + REPOSITORY_URL,
    ),
    "stb_image": (
        "stb_image is compiled into the otlut helper for image-pair input. "
        "The MIT licence alternative is used.",
    ),
    "lzo": (
        "LZO is compiled into the programs listed for this entry and into no other file of this "
        "package. The application starts them as separate programs and passes data through their "
        "standard input and output (toonz/sources/common/trasterimage/tcodec.cpp); it does not "
        "link LZO. The source of the two programs is thirdparty/lzo/driver in " + REPOSITORY_URL,
    ),
    "ffmpeg": (
        "The FFmpeg libraries listed for this entry are loaded through OpenCV's video module "
        "(libopencv_videoio), which the editor uses for webcam capture. The application starts "
        "the programs ffmpeg and ffprobe listed for this entry, in Contents/Resources/ffmpeg, "
        "for movie and sound formats, each as its own process. They are built from this FFmpeg "
        "source, load these same libraries, and are used unless a person names another FFmpeg "
        "in Preferences (FFmpeg Path).",
    ),
    "x264": ("x264 is loaded by FFmpeg's libavcodec, which uses it to encode H.264 video.",),
    "x265": ("x265 is loaded by FFmpeg's libavcodec, which uses it to encode H.265 (HEVC) video.",),
}


@dataclass(frozen=True)
class Scan:
    """What a scan of an application folder found.

    Attributes:
        own: Files the application's own build made.
        node: Files of the bundled Node.js.
        lzo: The programs LZO is compiled into (LZO_PROGRAMS).
        components: The third-party components, dynamic and static.
    """

    own: list[str] = field(default_factory=list)
    node: list[str] = field(default_factory=list)
    lzo: list[str] = field(default_factory=list)
    components: list[Component] = field(default_factory=list)


@dataclass(frozen=True)
class FfmpegRelease:
    """The pinned FFmpeg build the Windows package carries.

    Attributes:
        version: The FFmpeg release, such as "9.0.2".
        archive: The file name of the build's archive.
        sha256: The archive's SHA-256, which the workflow checks before it extracts the programs.
    """

    version: str
    archive: str
    sha256: str


@dataclass(frozen=True)
class Prebuilt:
    """A component the repository vendors or the Windows build brings in.

    Attributes:
        name: The component's name.
        version: Its version.
        license: Its SPDX licence expression.
        source: Where its source is, a URL.
        texts: Licence files, relative to the repository.
        patterns: fnmatch patterns of the archive files it accounts for (lowercase, relative to
            the application folder); none when it is compiled into other files.
        platforms: "macos" and/or "windows".
        folder: The thirdparty folder it comes from, when it does.
        built: Whether texts are relative to the build tree (a licence fetched by CMake)
            instead of the repository.
    """

    name: str
    version: str
    license: str
    source: str
    texts: tuple[str, ...]
    patterns: tuple[str, ...] = ()
    platforms: tuple[str, ...] = ("macos", "windows")
    folder: str = ""
    built: bool = False


STATIC = (
    Prebuilt(
        "OTLUT",
        "abb684e8af7c1ed712eaed6b5ac986d5af039999",
        "BSD-3-Clause",
        "https://github.com/OpenAnimationLibrary/otlut/tree/abb684e8af7c1ed712eaed6b5ac986d5af039999",
        ("thirdparty/otlut/LICENSE",),
        folder="otlut",
    ),
    Prebuilt(
        "stb_image",
        "2.30",
        "MIT",
        "https://github.com/nothings/stb/tree/31c1ad37456438565541f4919958214b6e762fb4",
        ("thirdparty/otlut/STB-LICENSE",),
    ),
    Prebuilt(
        "kiss_fft",
        "131.1.0",
        "BSD-3-Clause",
        "https://github.com/mborgerding/kissfft",
        ("thirdparty/kiss_fft/COPYING", "thirdparty/kiss_fft/LICENSES/BSD-3-Clause"),
        folder="kiss_fft",
    ),
    Prebuilt(
        "cgltf",
        "1.15",
        "MIT",
        "https://github.com/jkuhlmann/cgltf",
        ("thirdparty/cgltf/LICENSE",),
        folder="cgltf",
    ),
    Prebuilt(
        "SuperLU",
        "4.1",
        "BSD-3-Clause",
        "https://portal.nersc.gov/project/sparse/superlu/",
        ("stuff/doc/LICENSE/LICENSE_superlu.txt",),
        folder="superlu",
    ),
    Prebuilt(
        "OpenEXR",
        "3.5.0",
        "BSD-3-Clause",
        "https://github.com/AcademySoftwareFoundation/openexr",
        ("stuff/doc/LICENSE/LICENSE_openexr_imath.txt",),
    ),
    Prebuilt(
        "Imath",
        "3.2.3",
        "BSD-3-Clause",
        "https://github.com/AcademySoftwareFoundation/Imath",
        ("stuff/doc/LICENSE/LICENSE_openexr_imath.txt",),
    ),
    Prebuilt(
        "OpenJPH",
        "0.32.0",
        "BSD-2-Clause",
        "https://github.com/aous72/OpenJPH",
        ("stuff/doc/LICENSE/LICENSE_openexr_imath.txt",),
    ),
    Prebuilt(
        "libdeflate",
        "1.26",
        "MIT",
        "https://github.com/ebiggers/libdeflate",
        ("stuff/doc/LICENSE/LICENSE_openexr_imath.txt",),
    ),
    Prebuilt(
        "SeExpr",
        "8f8c8f2",
        "Apache-2.0",
        "https://github.com/wdas/SeExpr",
        ("stuff/doc/LICENSE/LICENSE_seexpr.txt",),
    ),
    Prebuilt(
        "Partio",
        "cb91fd7",
        "BSD-3-Clause",
        "https://github.com/wdas/partio",
        ("licenses/Partio-LICENSE.txt",),
        built=True,
    ),
)
# The LZO the Windows build links into the two programs: the library the repository keeps.
# macOS links the Homebrew keg that the build tree's CMakeCache.txt names (lzo_component).
LZO_BUNDLED = Prebuilt(
    "LZO",
    "2.03",
    "GPL-2.0-or-later",
    "https://www.oberhumer.com/opensource/lzo/download/lzo-2.03.tar.gz",
    ("thirdparty/lzo/2.03/COPYING",),
    platforms=("windows",),
    folder="lzo",
)
WINDOWS_PREBUILT = (
    Prebuilt(
        "Qt",
        "5.15.2",
        "LGPL-3.0-only",
        "https://github.com/shun-iwasawa/qt5/releases/tag/v5.15.2_wintab",
        ("stuff/doc/LICENSE/LICENSE_qt.txt",),
        (
            "qt5*.dll",
            "libegl.dll",
            "libglesv2.dll",
            *(f"{folder}/*.dll" for folder in QT_PLUGIN_FOLDERS),
        ),
        ("windows",),
    ),
    Prebuilt(
        "OpenCV",
        "4.13.0",
        "Apache-2.0",
        "https://github.com/opencv/opencv/releases/tag/4.13.0",
        ("stuff/doc/LICENSE/LICENSE_opencv.txt",),
        ("opencv_world*.dll",),
        ("windows",),
    ),
    Prebuilt(
        "GLEW",
        "1.9.0",
        "BSD-3-Clause AND MIT",
        "https://glew.sourceforge.net/",
        ("thirdparty/glew/glew-1.9.0/LICENSE.txt",),
        ("glew32.dll",),
        ("windows",),
        folder="glew",
    ),
    Prebuilt(
        "GLUT for Win32",
        "3.7.6",
        "LicenseRef-GLUT-3.7.6",
        "https://www.opengl.org/resources/libraries/glut/",
        ("thirdparty/glut/3.7.6/README-win32.txt",),
        ("glut64.dll",),
        ("windows",),
        folder="glut",
    ),
    Prebuilt(
        "libmypaint",
        "1.4.0",
        "ISC",
        "https://github.com/mypaint/libmypaint",
        ("thirdparty/libmypaint/license/libmypaint/COPYING",),
        ("libmypaint-1-4-0.dll",),
        ("windows",),
        folder="libmypaint",
    ),
    Prebuilt(
        "libiconv",
        "1.15",
        "LGPL-2.1-or-later",
        "https://ftp.gnu.org/pub/gnu/libiconv/libiconv-1.15.tar.gz",
        ("thirdparty/libmypaint/license/libiconv-1.15/COPYING_LIB",),
        ("libiconv-2.dll",),
        ("windows",),
        folder="libmypaint",
    ),
    Prebuilt(
        "gettext (libintl)",
        "0.19.7",
        "LGPL-2.1-or-later",
        "https://ftp.gnu.org/pub/gnu/gettext/gettext-0.19.7.tar.gz",
        ("thirdparty/libmypaint/license/gettext-0.19.7/gettext-runtime/intl/COPYING_LIB",),
        ("libintl-8.dll",),
        ("windows",),
        folder="libmypaint",
    ),
    Prebuilt(
        "json-c",
        "0.12.1",
        "MIT",
        "https://s3.amazonaws.com/json-c_releases/releases/json-c-0.12.1.tar.gz",
        ("thirdparty/libmypaint/license/json-c-0.12.1/COPYING",),
        ("libjson-c-2.dll",),
        ("windows",),
        folder="libmypaint",
    ),
    Prebuilt(
        "zlib",
        "1.2.8",
        "Zlib",
        "https://zlib.net/fossils/zlib-1.2.8.tar.gz",
        ("thirdparty/zlib-1.2.8/README",),
        platforms=("windows",),
        folder="zlib-1.2.8",
    ),
    Prebuilt(
        "libpng",
        "1.6.21",
        "libpng-2.0",
        "https://sourceforge.net/projects/libpng/files/libpng16/1.6.21/",
        ("thirdparty/libpng-1.6.21/LICENSE",),
        platforms=("windows",),
        folder="libpng-1.6.21",
    ),
    Prebuilt(
        "libjpeg-turbo",
        "2.0.6",
        "IJG AND Zlib AND BSD-3-Clause",
        "https://github.com/libjpeg-turbo/libjpeg-turbo/releases/tag/2.0.6",
        ("thirdparty/libjpeg-turbo/libjpeg-turbo-2.0.6/LICENSE.md",),
        platforms=("windows",),
        folder="libjpeg-turbo",
    ),
    Prebuilt(
        "libtiff",
        "4.0.3",
        "libtiff",
        "https://download.osgeo.org/libtiff/tiff-4.0.3.tar.gz",
        ("thirdparty/tiff-4.0.3/COPYRIGHT",),
        platforms=("windows",),
        folder="tiff-4.0.3",
    ),
    Prebuilt(
        "LZ4",
        "1.3.1",
        "BSD-2-Clause",
        "https://github.com/lz4/lz4/releases/tag/r131",
        ("thirdparty/Lz4/Lz4_131/lib/LICENSE",),
        platforms=("windows",),
        folder="Lz4",
    ),
    Prebuilt(
        "OpenBLAS",
        "e6e87a2",
        "BSD-3-Clause",
        "https://github.com/OpenMathLib/OpenBLAS/commit/e6e87a2",
        ("thirdparty/openblas/xianyi-OpenBLAS-e6e87a2/LICENSE",),
        platforms=("windows",),
        folder="openblas",
    ),
    Prebuilt(
        "Boost",
        "1.87.0",
        "BSL-1.0",
        "https://www.boost.org/users/history/version_1_87_0.html",
        ("stuff/doc/LICENSE/LICENSE_boost.txt",),
        platforms=("windows",),
    ),
)


def is_macho(path: Path) -> bool:
    """Return whether a regular file (not a link) starts with a Mach-O magic number.

    Args:
        path: The file to test.
    """
    if path.is_symlink() or not path.is_file():
        return False
    with path.open("rb") as stream:
        return stream.read(4) in MACHO_MAGIC


def left_out_reason(relative: str) -> str | None:
    """Return why the release leaves a path out, or None when it may ship.

    Args:
        relative: A path below the application folder, with "/" separators.
    """
    for component in relative.lower().split("/"):
        for fragment, reason in LEFT_OUT:
            if fragment in component:
                return reason
    return None


def left_out_paths(application: Path) -> list[Path]:
    """Return the files and folders of an application folder the release leaves out.

    A folder that is left out is returned once, without what is inside it.

    Args:
        application: The application folder.
    """
    found = []
    for current, folders, files in os.walk(application):
        for name in sorted(folders + files):
            path = Path(current) / name
            if left_out_reason(path.relative_to(application).as_posix()):
                found.append(path)
        folders[:] = [f for f in folders if not left_out_reason(f)]
    return found


def mach_o_uuids(path: Path) -> frozenset[str]:
    """Return the LC_UUID values of a Mach-O file, read with otool.

    Args:
        path: The Mach-O file.
    """
    from macos_bundle import command, parse_image

    return parse_image(command(["/usr/bin/otool", "-l", str(path)])).uuids


def static_components(
    platform: str, build_tree: Path | None, problems: Problems
) -> list[Component]:
    """Return the vendored and prebuilt components of one platform that no scan can find.

    Args:
        platform: "macos" or "windows".
        build_tree: The CMake build tree, which holds the licences CMake fetched.
        problems: Where a missing licence file is recorded.
    """
    found = []
    for item in (*STATIC, *WINDOWS_PREBUILT):
        if platform in item.platforms and not item.patterns:
            found.append(_prebuilt(item, (), "static", build_tree, problems))
    return found


def _prebuilt(
    item: Prebuilt,
    files: Iterable[str],
    linkage: str,
    build_tree: Path | None,
    problems: Problems,
) -> Component:
    """Make a component from a table entry, reading its licence files from the repository."""
    root = build_tree if item.built else SOURCE
    paths = [root / relative for relative in item.texts] if root else []
    absent = [relative for relative in item.texts if not root or not (root / relative).is_file()]
    if absent:
        where = "the build tree" if item.built else "the repository"
        problems.add(f"{item.name} {item.version}: licence file not in {where}: {absent}")
    return Component(
        name=item.name,
        version=item.version,
        license=item.license,
        source=item.source,
        files=tuple(sorted(files)),
        texts=load_texts([p for p in paths if p.is_file()], root),
        linkage=linkage,
        notes=component_notes(item.name, item.version, item.license),
    )


def application_component(version: str, files: Iterable[str], problems: Problems) -> Component:
    """Return the application itself: BSD-3-Clause, with its own files.

    Args:
        version: The version the packaged application reports.
        files: The archive files the application's own build made.
        problems: Where a missing LICENSE.txt is recorded.
    """
    path = SOURCE / "LICENSE.txt"
    if not path.is_file():
        problems.add("GroundZero: LICENSE.txt is missing from the repository")
    return Component(
        name="GroundZero",
        version=version,
        license="BSD-3-Clause",
        source=REPOSITORY_URL,
        kind="application",
        files=tuple(sorted(files)),
        texts=load_texts([path], SOURCE) if path.is_file() else (),
    )


GPL3_MARKERS = ("GNU GENERAL PUBLIC LICENSE", "Version 3, 29 June 2007")


def gpl3_holder(components: Iterable[Component]) -> str | None:
    """Return "name version (file)" for the first licence file that is the GPL-3.0's full text.

    Args:
        components: The components whose licence texts are searched.
    """
    for component in components:
        for label, text in component.texts:
            if all(marker in text for marker in GPL3_MARKERS):
                return f"{component.label} ({label})"
    return None


def package_statement(
    platform: str, version: str, components: Iterable[Component], problems: Problems
) -> tuple[str, ...]:
    """Return the paragraphs NOTICES opens with about the licence of the package as a whole.

    The macOS package loads GPL libraries (FFmpeg, x264, x265) into the application's process, so
    it is distributed under GPL-3.0 terms while the source in the repository stays BSD-3-Clause.
    A package with no such library gets no statement. One that does must carry the GPL-3.0's
    full text, which Homebrew's FFmpeg keg installs as COPYING.GPLv3.

    Args:
        platform: "macos" or "windows".
        version: The version the packaged application reports.
        components: Every third-party component of the package.
        problems: Where a missing GPL-3.0 text is recorded.
    """
    items = list(components)
    # Only a library whose every licence is the GPL's makes the package GPL. A mixed licence
    # (xz and zstd, whose tools or alternative are GPL) and one with an exception (the compiler's
    # runtime libraries) lets the library be used without the GPL's terms.
    loaded = [c for c in items if c.linkage == "dynamic" and is_only_gpl(c.license)]
    if platform != "macos" or not loaded:
        return ()
    holder = gpl3_holder(items)
    if holder is None:
        problems.add(
            "the package loads GPL libraries and is distributed under the GPL-3.0, but no "
            "component carries its full text. Fix: install FFmpeg's COPYING.GPLv3 with its keg"
        )
        holder = "a component below"
    named = ", ".join(f"{c.label} ({c.license})" for c in loaded)
    return (
        "Licence of this package. The source code of GroundZero stays under the BSD-3-Clause "
        f"licence in its repository, {REPOSITORY_URL}. This macOS package as a whole, the "
        "application together with the libraries it loads, is distributed under the terms of "
        "the GNU General Public License, version 3 (GPL-3.0), because GPL-licensed libraries are "
        f"loaded into the application's process: {named}. The full text of the GPL-3.0 is "
        f"reproduced in this file, in {holder}.",
        f"The corresponding source of this package is the commit of {REPOSITORY_URL} that the "
        f"GroundZero {version} release is tagged at, together with the source archive named "
        "under Source in the entry of each third-party component below.",
    )


# --- macOS ----------------------------------------------------------------------------------


@dataclass(frozen=True)
class Keg:
    """A Homebrew keg: Cellar/<formula>/<version>."""

    path: Path
    formula: str
    version: str


def keg_of(path: Path) -> Keg | None:
    """Return the Homebrew keg a file lives in, following links, or None.

    Args:
        path: A file inside a keg or linked to one.
    """
    parts = path.resolve().parts
    if "Cellar" not in parts:
        return None
    index = len(parts) - 1 - parts[::-1].index("Cellar")
    if len(parts) < index + 3:
        return None
    return Keg(Path(*parts[: index + 3]), parts[index + 1], parts[index + 2])


def keg_record(keg: Keg) -> dict[str, str]:
    """Return the licence, source and checksum Homebrew recorded for an installed keg.

    Args:
        keg: The keg; its sbom.spdx.json is read.

    Raises:
        SbomError: When the keg has no readable SPDX document with a package.
    """
    path = keg.path / "sbom.spdx.json"
    try:
        packages = json.loads(path.read_text(encoding="utf-8"))["packages"]
        package = packages[0]
    except (OSError, ValueError, KeyError, IndexError) as error:
        raise SbomError(f"{keg.formula} {keg.version}: no readable {path}: {error}") from error
    checksums = {c["algorithm"]: c["checksumValue"] for c in package.get("checksums", [])}
    return {
        "license": str(package.get("licenseConcluded") or "NOASSERTION"),
        "source": str(package.get("downloadLocation") or ""),
        "sha256": checksums.get("SHA256", ""),
    }


def component_notes(
    name: str, version: str, expression: str, sha256: str = "", formula: str = ""
) -> tuple[str, ...]:
    """Return the paragraphs NOTICES prints for a component: the GPL's, then its own.

    Args:
        name: The component's name or Homebrew formula.
        version: The version in the package.
        expression: The component's SPDX licence expression.
        sha256: The SHA-256 of its source archive, when known.
        formula: The Homebrew formula that built it, when one did.
    """
    notes = list(NOTES.get(name.lower(), ()))
    if is_gpl(expression):
        checked = f" (SHA-256 {sha256})" if sha256 else ""
        built = f" Homebrew's formula {formula} built it at that version." if formula else ""
        notes.insert(
            0,
            f"{name} {version} is distributed under the {expression}. The complete source of "
            f"this version is the archive named under Source{checked}.{built}",
        )
    return tuple(notes)


def exact_source(keg: Keg, location: str, expression: str, problems: Problems) -> str:
    """Return the link to the source a GPL keg was built from, exact to its version.

    Args:
        keg: The keg.
        location: The download location Homebrew recorded.
        expression: The keg's SPDX licence expression.
        problems: Where a git repository with no pinned revision is recorded.
    """
    if not is_gpl(expression) or not location.endswith(".git"):
        return location
    pinned = GIT_SOURCES.get((keg.formula, keg.version))
    if pinned is None:
        problems.add(
            f"{keg.formula} {keg.version}: a GPL component whose source is the repository "
            f"{location}, which names no revision. Fix: add the archive of the revision the "
            "formula builds to GIT_SOURCES"
        )
        return location
    return pinned


def keg_component(keg: Keg, files: list[str], problems: Problems) -> Component:
    """Make the component of one Homebrew keg.

    Args:
        keg: The keg.
        files: The archive files copied from it.
        problems: Where an unreadable record is noted.
    """
    try:
        record = keg_record(keg)
    except SbomError as error:
        problems.add(str(error))
        record = {"license": "", "source": "", "sha256": ""}
    expression, names = KEG_OVERRIDES.get(keg.formula, (record["license"], ()))
    chosen = [keg.path / n for n in names] or license_files(keg.path)
    texts = load_texts([p for p in chosen if p.is_file()])
    if not texts and (found := fallback_text(expression)):
        texts = (found,)
    hashes = (("SHA-256", record["sha256"]),) if record["sha256"] else ()
    source = exact_source(keg, record["source"], expression, problems)
    if source != record["source"]:
        hashes = ()
    sha256 = hashes[0][1] if hashes else ""
    return Component(
        name=keg.formula,
        version=keg.version,
        license=expression,
        source=source,
        files=tuple(sorted(files)),
        texts=texts,
        hashes=hashes,
        linkage="dynamic",
        notes=component_notes(keg.formula, keg.version, expression, sha256, formula=keg.formula),
    )


def homebrew_prefixes(library_roots: Iterable[Path]) -> list[Path]:
    """Return the Homebrew prefixes (the folders that hold a Cellar) above some library roots.

    Args:
        library_roots: Folders such as /opt/homebrew/lib.
    """
    roots = [root for root in library_roots if root.is_dir()]
    found = {p for root in roots for p in root.parents if (p / "Cellar").is_dir()}
    return sorted(found)


def ffmpeg_program_paths(library_roots: Iterable[Path]) -> dict[str, Path]:
    """Return the real files of ffmpeg and ffprobe in the Homebrew FFmpeg, by program name.

    That FFmpeg is the one whose libraries the application loads through OpenCV, so the programs
    are built from the same release. An empty result means no prefix above the roots has both.

    Args:
        library_roots: The roots the build copies libraries from (--library-root).
    """
    for prefix in homebrew_prefixes(library_roots):
        folder = prefix / "opt" / "ffmpeg" / "bin"
        if all((folder / name).is_file() for name in FFMPEG_PROGRAMS):
            return {name: (folder / name).resolve(strict=True) for name in FFMPEG_PROGRAMS}
    return {}


def library_candidates(library_roots: Iterable[Path]) -> tuple[list[Path], list[Path]]:
    """Return the folders libraries and Qt plugins may have been copied from.

    The given roots come first; the opt folders of every Homebrew prefix above them follow,
    for keg-only formulae (OpenSSL, libomp, OpenBLAS) that are not linked into lib.

    Args:
        library_roots: The roots the build used (--library-root).
    """
    libraries = [root for root in library_roots if root.is_dir()]
    plugins: list[Path] = []
    for prefix in homebrew_prefixes(libraries):
        libraries += sorted((prefix / "opt").glob("*/lib"))
        plugins += sorted((prefix / "opt").glob("*/plugins"))
    return list(dict.fromkeys(libraries)), list(dict.fromkeys(plugins))


def origin_of(
    relative: str,
    roots: list[Path],
    uuid_of: Callable[[Path], frozenset[str]],
    own: frozenset[str],
) -> Keg | None:
    """Return the keg whose copy of a file has the packaged file's UUID, or None.

    Args:
        relative: The file's path below Frameworks or PlugIns.
        roots: The folders to look in, in order.
        uuid_of: Reads a Mach-O file's UUIDs.
        own: The packaged file's UUIDs.
    """
    for root in roots:
        candidate = root / relative
        if candidate.is_file() and own & uuid_of(candidate):
            return keg_of(candidate)
    return None


def _origin_or_problem(
    relative: str,
    below: str,
    roots: list[Path],
    own: frozenset[str],
    uuid_of: Callable[[Path], frozenset[str]],
    problems: Problems,
) -> Keg | None:
    """Return the keg a bundled image was copied from, or record that none was found."""
    keg = origin_of(below, roots, uuid_of, own)
    if keg is None:
        problems.add(
            f"{relative}: no copy with the same Mach-O UUID in the library roots or "
            "the Homebrew opt folders. Fix: pass its folder with --library-root"
        )
    return keg


def _macos_place(top: str, below: str) -> str:
    """Classify a Mach-O file: a Scan list ("own", "node", "lzo"), "ffmpeg", its folder, or "".

    Args:
        top: The first folder below Contents.
        below: The path below that folder.
    """
    if top == "MacOS":
        return "lzo" if below in LZO_PROGRAMS else "own"
    if top == "Resources" and below.startswith("mcp/node/"):
        return "node"
    if top == "Resources" and below.startswith(f"{FFMPEG_FOLDER}/"):
        return "ffmpeg"
    return top if top in {"Frameworks", "PlugIns"} else ""


OPENCV_REVISION = "0654a42e19215ef25b1d367d822f3c630447e7c7"


def _source_opencv(libraries: list[Path]) -> Path | None:
    """Find the pinned AVFoundation build installed by the release workflow."""
    for folder in libraries:
        marker = folder.parent / "opencv-revision"
        if marker.is_file() and marker.read_text().strip() == OPENCV_REVISION:
            return folder
    return None


def _add_native_libraries(
    scan: Scan,
    opencv: Path | None,
    native_files: list[str],
    groups: dict[Keg, list[str]],
    problems: Problems,
) -> None:
    """Record UUID-matched source builds separately from Homebrew kegs."""
    if native_files and opencv:
        scan.components.append(
            Component(
                name="OpenCV",
                version="4.14.0",
                license="Apache-2.0",
                source=f"https://github.com/opencv/opencv/archive/{OPENCV_REVISION}.tar.gz",
                files=tuple(native_files),
                texts=load_texts([opencv.parent / "LICENSE"]),
                linkage="dynamic",
            )
        )
    for keg, files in groups.items():
        scan.components.append(keg_component(keg, files, problems))


def macos_scan(
    application: Path,
    library_roots: Iterable[Path],
    build_tree: Path | None,
    problems: Problems,
    uuid_of: Callable[[Path], frozenset[str]] = mach_o_uuids,
) -> Scan:
    """Scan a macOS application folder: its own images, Node.js, and the libraries it bundles.

    Args:
        application: The GroundZero.app folder.
        library_roots: The roots the build copied libraries from.
        build_tree: The CMake build tree.
        problems: Where every file that cannot be placed is recorded.
        uuid_of: Reads a Mach-O file's UUIDs; replaceable for a test.
    """
    libraries, plugins = library_candidates(library_roots)
    programs = [root.parent / "bin" for root in libraries if (root.parent / "bin").is_dir()]
    contents = application / "Contents"
    scan = Scan()
    groups: dict[Keg, list[str]] = {}
    opencv = _source_opencv(libraries)
    native_files: list[str] = []
    for path in (p for p in sorted(contents.rglob("*")) if is_macho(p)):
        relative = path.relative_to(application).as_posix()
        top, _, below = path.relative_to(contents).as_posix().partition("/")
        place = _macos_place(top, below)
        if reason := left_out_reason(relative):
            problems.add(f"{relative}: {reason}. Fix: mcp_release_package.py removes it")
        elif place in {"own", "node", "lzo"}:
            getattr(scan, place).append(relative)
        elif place:
            roots = {"PlugIns": plugins, "ffmpeg": programs}.get(place, libraries)
            name = Path(below).name if place == "ffmpeg" else below
            if (
                opencv
                and place == "Frameworks"
                and name.startswith("libopencv_")
                and (opencv / name).is_file()
                and uuid_of(path) & uuid_of(opencv / name)
            ):
                native_files.append(relative)
                continue
            keg = _origin_or_problem(relative, name, roots, uuid_of(path), uuid_of, problems)
            if keg is not None:
                groups.setdefault(keg, []).append(relative)
        else:
            problems.add(f"{relative}: a Mach-O file in a place the bill of materials omits")
    _add_native_libraries(scan, opencv, native_files, groups, problems)
    if scan.lzo and (found := lzo_component("macos", scan.lzo, build_tree, problems)):
        scan.components.append(found)
    scan.components.extend(static_components("macos", build_tree, problems))
    return scan


def linked_keg(build_tree: Path | None, variable: str) -> tuple[Keg | None, str]:
    """Return the Homebrew keg a CMake cache variable's library lives in, and why not when none.

    Args:
        build_tree: The CMake build tree.
        variable: The cache variable that names the library, such as LZO_LIBRARY.
    """
    if build_tree is None:
        return None, "no build tree was given"
    cache = build_tree / "CMakeCache.txt"
    try:
        lines = cache.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError as error:
        return None, f"cannot read {cache}: {error}"
    for line in lines:
        if line.startswith(f"{variable}:"):
            value = line.partition("=")[2]
            keg = keg_of(Path(value)) if value else None
            return keg, f"{variable} is {value or 'empty'}, which is in no Homebrew keg"
    return None, f"{cache} has no {variable}"


def lzo_component(
    platform: str, files: list[str], build_tree: Path | None, problems: Problems
) -> Component | None:
    """Return the LZO component for the programs it is compiled into, or None with a problem.

    macOS: the keg whose static library CMake linked into them. Windows: LZO_BUNDLED.

    Args:
        platform: "macos" or "windows".
        files: The programs, relative to the application folder.
        build_tree: The CMake build tree.
        problems: Where a library that cannot be traced is recorded.
    """
    if platform == "windows":
        return _prebuilt(LZO_BUNDLED, files, "static", build_tree, problems)
    keg, why = linked_keg(build_tree, "LZO_LIBRARY")
    if keg is None:
        problems.add(
            f"LZO: cannot tell which Homebrew library {files} were linked with: {why}. "
            "Fix: pass the build tree that built them (--build-tree)"
        )
        return None
    found = keg_component(keg, files, problems)
    sha256 = dict(found.hashes).get("SHA-256", "")
    notes = component_notes("LZO", found.version, found.license, sha256, formula=keg.formula)
    return replace(found, name="LZO", linkage="static", notes=notes)


# --- Windows --------------------------------------------------------------------------------


def windows_scan(
    application: Path,
    build_tree: Path | None,
    problems: Problems,
    ffmpeg: FfmpegRelease | None = None,
) -> Scan:
    """Scan a Windows application folder: its own files, Node.js, FFmpeg and the DLLs it bundles.

    Args:
        application: The GroundZero folder.
        build_tree: The CMake build tree.
        problems: Where every DLL that cannot be placed is recorded.
        ffmpeg: The pinned FFmpeg build whose programs the folder holds; none when it holds none.
    """
    scan = Scan()
    matched: dict[str, list[str]] = {item.name: [] for item in WINDOWS_PREBUILT}
    for path in sorted(application.rglob("*")):
        relative = path.relative_to(application).as_posix()
        place = _windows_place(relative.lower()) if path.is_file() else ""
        if place:
            _windows_file(scan, matched, place, relative, problems)
    for item in WINDOWS_PREBUILT:
        if matched[item.name]:
            scan.components.append(
                _prebuilt(item, matched[item.name], "dynamic", build_tree, problems)
            )
    if scan.lzo and (found := lzo_component("windows", scan.lzo, build_tree, problems)):
        scan.components.append(found)
    if found := windows_ffmpeg_component(application, ffmpeg, problems):
        scan.components.append(found)
    scan.components.extend(_recorder_components(application))
    scan.components.extend(static_components("windows", build_tree, problems))
    return scan


def _recorder_components(application: Path) -> list[Component]:
    """Inventory the separate recorder executable and its statically linked codec."""
    folder = application / "otdev-recorder"
    if not (folder / "ffmpeg.exe").is_file():
        return []
    recipe = (folder / "build-ffmpeg.sh").read_text(encoding="utf-8").splitlines()
    files = ("otdev-recorder/ffmpeg.exe",)
    items = []
    for key, repo, name, licence in (
        ("revision", "FFmpeg/FFmpeg", "Recorder FFmpeg", "COPYING.GPLv2"),
        ("x264_revision", "mirror/x264", "Recorder x264", "COPYING.x264"),
    ):
        revision = next(line.split("=")[1] for line in recipe if line.startswith(key + "="))
        items.append(
            Component(
                name=name,
                version=revision,
                license="GPL-2.0-or-later",
                source=f"https://github.com/{repo}/archive/{revision}.tar.gz",
                files=files,
                texts=load_texts([folder / licence], application),
                notes=("The separate recorder encoder ships with both sources in otdev-recorder.",),
            )
        )
    return items


def windows_ffmpeg_component(
    application: Path, release: FfmpegRelease | None, problems: Problems
) -> Component | None:
    """Return the FFmpeg component for the programs of the ffmpeg folder, or None.

    The two programs are a static build that the application starts as separate processes, so
    the component is the programs and the licence text kept beside them, not a library.

    Args:
        application: The GroundZero folder.
        release: The pinned build; None when the package is meant to hold no FFmpeg.
        problems: Where programs with no release, a release with missing programs and a missing
            licence text are recorded.
    """
    programs = [f"{FFMPEG_FOLDER}/{name}.exe" for name in FFMPEG_PROGRAMS]
    held = [name for name in programs if (application / name).is_file()]
    if release is None:
        if held:
            problems.add(
                f"{held[0]}: FFmpeg programs the bill names no release for. Fix: pass the "
                "pinned release (mcp_release_package.FFMPEG_WINDOWS)"
            )
        return None
    if held != programs:
        problems.add(f"ffmpeg {release.version}: the package holds {held}, not all of {programs}")
        return None
    licence = application / FFMPEG_FOLDER / FFMPEG_LICENSE_FILE
    if not licence.is_file():
        problems.add(f"ffmpeg {release.version}: {licence} is missing from the application")
    return Component(
        name="ffmpeg",
        version=release.version,
        license=WINDOWS_FFMPEG_LICENSE,
        source=f"https://ffmpeg.org/releases/ffmpeg-{release.version}.tar.xz",
        files=tuple(programs),
        texts=load_texts([licence], application) if licence.is_file() else (),
        notes=windows_ffmpeg_notes(release),
    )


def windows_ffmpeg_notes(release: FfmpegRelease) -> tuple[str, ...]:
    """Return the paragraphs NOTICES prints for the Windows FFmpeg programs.

    Args:
        release: The pinned build.
    """
    return (
        f"ffmpeg {release.version} is distributed under the {WINDOWS_FFMPEG_LICENSE}. The source "
        "of this FFmpeg release is the archive named under Source.",
        "The programs ffmpeg.exe and ffprobe.exe listed for this entry, in the ffmpeg folder "
        f"beside OpenToonz.exe, come from the static Windows build {release.archive} (SHA-256 "
        f"{release.sha256}) published at {WINDOWS_FFMPEG_BUILDS}, which is licensed as the GPL "
        "v3 and ships the licence text reproduced below. The application starts them for movie "
        "and sound formats, each as its own process, and does not link FFmpeg. They are used "
        "unless a person names another FFmpeg in Preferences (FFmpeg Path).",
    )


def _windows_file(
    scan: Scan, matched: dict[str, list[str]], place: str, relative: str, problems: Problems
) -> None:
    """Record one classified file of a Windows application folder in the scan."""
    if reason := left_out_reason(relative):
        problems.add(f"{relative}: {reason}. Fix: mcp_release_package.py removes it")
    elif place in {"node", "own", "lzo"}:
        getattr(scan, place).append(relative)
    elif (owner := _windows_owner(relative.lower())) is None:
        problems.add(f"{relative}: a DLL no entry of WINDOWS_PREBUILT accounts for")
    else:
        matched[owner].append(relative)


def _windows_place(lowered: str) -> str:
    """Classify a file path: "node", "lzo", "own" (the application's build), "dll" or ""."""
    if lowered.startswith("mcp/node/"):
        return "node"
    if lowered in {f"{name}.exe" for name in LZO_PROGRAMS}:
        return "lzo"
    if _windows_own(lowered):
        return "own"
    return "dll" if lowered.endswith(".dll") else ""


def _windows_own(lowered: str) -> bool:
    """Return whether a path is a program or library of the application's own build."""
    if "/" in lowered:
        return False
    stem, _, suffix = lowered.rpartition(".")
    return suffix == "exe" or (suffix == "dll" and stem in OWN_LIBRARIES)


def _windows_owner(lowered: str) -> str | None:
    """Return the name of the WINDOWS_PREBUILT entry whose pattern matches a DLL path."""
    for item in WINDOWS_PREBUILT:
        if any(fnmatch.fnmatchcase(lowered, pattern) for pattern in item.patterns):
            return item.name
    return None


def is_dll_or_macho(path: Path) -> bool:
    """Return whether a file is a Mach-O image or a DLL, the files the bill must account for.

    Args:
        path: A file of the application folder.
    """
    return path.suffix.lower() == ".dll" or is_macho(path)


def application_binaries(application: Path) -> list[str]:
    """Return the Mach-O images and DLLs of an application folder, relative and sorted.

    Args:
        application: The GroundZero.app or GroundZero folder.
    """
    return sorted(
        p.relative_to(application).as_posix() for p in application.rglob("*") if is_dll_or_macho(p)
    )
