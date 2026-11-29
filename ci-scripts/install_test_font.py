"""Install the acceptance cases' bundled font where the runner's applications find it.

The text cases draw with GroundZero Test Sans (ci-scripts/fixtures/fonts), so their glyphs are
the same on every runner instead of each host's own sans-serif. Linux and macOS take it in the
user's font folder; Windows takes it in the system font folder and its registry list, which both
the native and the offscreen Qt platform read, and in the running session's font table.
"""

from __future__ import annotations

import ctypes
import os
import platform
import shutil
import subprocess
import sys
from pathlib import Path

FONTS = Path(__file__).resolve().parent / "fixtures" / "fonts"
FAMILY = "GroundZero Test Sans"
FILES = ("GroundZeroTestSans-Regular.ttf",)
WINDOWS_BROADCAST, WINDOWS_FONT_CHANGE, WINDOWS_ABORT_IF_HUNG = 0xFFFF, 0x001D, 0x0002


def install_linux() -> None:
    """Copy into the user's fontconfig folder and rebuild the cache."""
    target = Path.home() / ".local" / "share" / "fonts"
    target.mkdir(parents=True, exist_ok=True)
    for name in FILES:
        shutil.copyfile(FONTS / name, target / name)
    subprocess.run(["fc-cache", "-f", str(target)], check=True)
    listed = subprocess.run(
        ["fc-list", ":", "family"], check=True, capture_output=True, text=True
    ).stdout
    if FAMILY not in listed:
        raise SystemExit(f"fontconfig does not list {FAMILY} after installing it in {target}")


CORE_TEXT_USER_SCOPE = 2
CORE_TEXT_ALREADY_REGISTERED = 105
CF_UTF8 = 0x08000100


def _frameworks() -> tuple[ctypes.CDLL, ctypes.CDLL]:
    """Core Foundation and Core Text, with the signatures used here."""
    if sys.platform != "darwin":
        raise SystemExit("Core Text needs macOS")
    foundation = ctypes.CDLL("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation")
    text = ctypes.CDLL("/System/Library/Frameworks/CoreText.framework/CoreText")
    pointer, index = ctypes.c_void_p, ctypes.c_long
    foundation.CFURLCreateFromFileSystemRepresentation.argtypes = [
        pointer,
        ctypes.c_char_p,
        index,
        ctypes.c_bool,
    ]
    foundation.CFURLCreateFromFileSystemRepresentation.restype = pointer
    foundation.CFErrorGetCode.argtypes, foundation.CFErrorGetCode.restype = [pointer], index
    foundation.CFArrayGetCount.argtypes, foundation.CFArrayGetCount.restype = [pointer], index
    foundation.CFArrayGetValueAtIndex.argtypes = [pointer, index]
    foundation.CFArrayGetValueAtIndex.restype = pointer
    foundation.CFStringGetCString.argtypes = [pointer, ctypes.c_char_p, index, ctypes.c_uint32]
    foundation.CFStringGetCString.restype = ctypes.c_bool
    foundation.CFRelease.argtypes = [pointer]
    text.CTFontManagerRegisterFontsForURL.argtypes = [
        pointer,
        ctypes.c_uint32,
        ctypes.POINTER(pointer),
    ]
    text.CTFontManagerRegisterFontsForURL.restype = ctypes.c_bool
    text.CTFontManagerCopyAvailableFontFamilyNames.restype = pointer
    return foundation, text


def _macos_lists(family: str) -> bool:
    """Whether Core Text, which Qt reads its fonts from, lists a font of this family."""
    foundation, text = _frameworks()
    names = text.CTFontManagerCopyAvailableFontFamilyNames()
    try:
        buffer = ctypes.create_string_buffer(1024)
        for position in range(foundation.CFArrayGetCount(names)):
            name = foundation.CFArrayGetValueAtIndex(names, position)
            if foundation.CFStringGetCString(name, buffer, len(buffer), CF_UTF8):
                if buffer.value.decode() == family:
                    return True
        return False
    finally:
        foundation.CFRelease(names)


def _register_for_user(path: Path) -> None:
    """Register a font file with Core Text for the user, so every new process lists it.

    A file copied into the user's font folder is listed only once the font server has scanned
    the folder, which a runner's session may not do before the tests start.
    """
    foundation, text = _frameworks()
    encoded = os.fsencode(path)
    url = foundation.CFURLCreateFromFileSystemRepresentation(None, encoded, len(encoded), False)
    if not url:
        raise SystemExit(f"Core Text cannot name the font file {path}")
    error = ctypes.c_void_p()
    try:
        registered = text.CTFontManagerRegisterFontsForURL(
            url, CORE_TEXT_USER_SCOPE, ctypes.byref(error)
        )
    finally:
        foundation.CFRelease(url)
    if registered:
        return
    code = foundation.CFErrorGetCode(error) if error else None
    if error:
        foundation.CFRelease(error)
    if code != CORE_TEXT_ALREADY_REGISTERED:
        raise SystemExit(f"Core Text did not register {path.name} (error {code})")


def install_macos() -> None:
    """Copy into the user's font folder and register it there with Core Text.

    Core Text must then list the family, as it will for the worker.
    """
    target = Path.home() / "Library" / "Fonts"
    target.mkdir(parents=True, exist_ok=True)
    for name in FILES:
        shutil.copyfile(FONTS / name, target / name)
        if not _macos_lists(FAMILY):
            _register_for_user(target / name)
    if not _macos_lists(FAMILY):
        raise SystemExit(f"Core Text does not list {FAMILY} after installing it in {target}")


def _load_for_this_session(path: Path) -> None:
    """Add a font file to the session's font table and tell running windows about it.

    The registry list is only read at sign-in, so a font installed in a running session is not
    drawn with until it is added to that session.
    """
    if sys.platform != "win32":
        raise SystemExit("a Windows font table needs Windows")
    gdi = ctypes.WinDLL("gdi32", use_last_error=True)
    gdi.AddFontResourceW.argtypes = [ctypes.c_wchar_p]
    gdi.AddFontResourceW.restype = ctypes.c_int
    if gdi.AddFontResourceW(str(path)) == 0:
        raise SystemExit(f"Windows did not load the font file {path.name}")
    user = ctypes.WinDLL("user32", use_last_error=True)
    user.SendMessageTimeoutW.argtypes = [
        ctypes.c_void_p,
        ctypes.c_uint,
        ctypes.c_size_t,
        ctypes.c_ssize_t,
        ctypes.c_uint,
        ctypes.c_uint,
        ctypes.c_void_p,
    ]
    user.SendMessageTimeoutW(
        WINDOWS_BROADCAST, WINDOWS_FONT_CHANGE, 0, 0, WINDOWS_ABORT_IF_HUNG, 1000, None
    )


def _windows_lists(family: str) -> bool:
    """Whether GDI, which Qt reads its fonts from, enumerates a font of this family."""
    if sys.platform != "win32":
        raise SystemExit("a Windows font table needs Windows")
    found = []
    callback_type = ctypes.WINFUNCTYPE(
        ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_ssize_t
    )

    def seen(*_font: object) -> int:
        found.append(True)
        return 0

    callback = callback_type(seen)
    user = ctypes.WinDLL("user32", use_last_error=True)
    user.GetDC.argtypes, user.GetDC.restype = [ctypes.c_void_p], ctypes.c_void_p
    user.ReleaseDC.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    gdi = ctypes.WinDLL("gdi32", use_last_error=True)
    gdi.EnumFontFamiliesW.argtypes = [
        ctypes.c_void_p,
        ctypes.c_wchar_p,
        callback_type,
        ctypes.c_ssize_t,
    ]
    screen = user.GetDC(None)
    try:
        gdi.EnumFontFamiliesW(screen, family, callback, 0)
    finally:
        user.ReleaseDC(None, screen)
    return bool(found)


def install_windows() -> None:
    """Copy into the system font folder, list it in the registry and load it for this session.

    GDI must then enumerate the family, as it will for the worker.
    """
    import winreg  # noqa: PLC0415 - Windows only

    target = Path(os.environ["WINDIR"]) / "Fonts"
    key = r"SOFTWARE\Microsoft\Windows NT\CurrentVersion\Fonts"
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, key, 0, winreg.KEY_SET_VALUE) as fonts:
        for name in FILES:
            shutil.copyfile(FONTS / name, target / name)
            winreg.SetValueEx(fonts, f"{FAMILY} (TrueType)", 0, winreg.REG_SZ, name)
            _load_for_this_session(target / name)
    if not _windows_lists(FAMILY):
        raise SystemExit(f"Windows does not list {FAMILY} after installing it in {target}")


def main() -> int:
    """Install the bundled font for this operating system."""
    system = platform.system()
    installers = {"Linux": install_linux, "Darwin": install_macos, "Windows": install_windows}
    if system not in installers:
        raise SystemExit(f"no font installation for {system}")
    installers[system]()
    print(f"installed {FAMILY} for {system}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
