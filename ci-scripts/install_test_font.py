"""Install the acceptance cases' bundled font where the runner's applications find it.

The text cases draw with GroundZero Test Sans (ci-scripts/fixtures/fonts), so their glyphs are
the same on every runner instead of each host's own sans-serif. Linux and macOS take it in the
user's font folder; Windows takes it in the system font folder and its registry list, which both
the native and the offscreen Qt platform read.
"""

from __future__ import annotations

import os
import platform
import shutil
import subprocess
import sys
from pathlib import Path

FONTS = Path(__file__).resolve().parent / "fixtures" / "fonts"
FAMILY = "GroundZero Test Sans"
FILES = ("GroundZeroTestSans-Regular.ttf",)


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


def install_macos() -> None:
    """Copy into the user's font folder, which Core Text reads for every new process."""
    target = Path.home() / "Library" / "Fonts"
    target.mkdir(parents=True, exist_ok=True)
    for name in FILES:
        shutil.copyfile(FONTS / name, target / name)


def install_windows() -> None:
    """Copy into the system font folder and add it to the registry's font list."""
    import winreg  # noqa: PLC0415 - Windows only

    target = Path(os.environ["WINDIR"]) / "Fonts"
    key = r"SOFTWARE\Microsoft\Windows NT\CurrentVersion\Fonts"
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, key, 0, winreg.KEY_SET_VALUE) as fonts:
        for name in FILES:
            shutil.copyfile(FONTS / name, target / name)
            winreg.SetValueEx(fonts, f"{FAMILY} (TrueType)", 0, winreg.REG_SZ, name)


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
