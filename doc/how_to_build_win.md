# Building on Windows

GroundZero builds on Windows with Visual Studio, CMake and Qt 5.15 (64-bit). The steps
below follow the Windows CI (`.github/workflows/workflow_windows.yml`). The application
target and the executable are named `OpenToonz`: the build produces
`toonz/build/RelWithDebInfo/OpenToonz.exe`.

## Required Software

### Visual Studio
- https://visualstudio.microsoft.com
- Install a current Visual Studio with the "Desktop development with C++" workload.
- CI uses Visual Studio 2026 on `windows-2025` (CMake generator `Visual Studio 18 2026`,
  platform `x64`) and builds the `RelWithDebInfo` configuration.

### CMake
- https://cmake.org/download/
- The project requires CMake 3.14 or newer. The Visual Studio generator you choose must
  exist in your CMake version, so use a recent release.
- The first configuration needs internet access and `git`. It downloads the pinned OpenEXR
  3.5.5 and Imath 3.2.3 sources (linked statically), the Partio and SeExpr sources, and
  spdlog, and it fetches Qt's `qttranslations` when the Qt installation lacks the
  `qtbase_<locale>.qm` catalogs (with `WITH_TRANSLATION=ON`). Set `OT_USE_SYSTEM_OPENEXR=ON`
  only when an installed OpenEXR 3.5 or newer should be used instead.

### Python, Bison and Flex
- SeExpr is always built. Configuring needs Python 3.10 or newer (CI uses 3.12; pass
  `-DPython3_EXECUTABLE=<path to python.exe>` when CMake does not find it).
- The SeExpr build step also needs Bison 3.8.2 and Flex 2.6.4, exactly these versions. CI uses
  [win_flex_bison 2.5.25](https://github.com/lexxmark/winflexbison/releases/tag/v2.5.25);
  unpack it and put the folder with `win_bison.exe` and `win_flex.exe` on `PATH`.
- `OT_SEEXPR_WITH_LLVM` is off by default (it needs LLVM 14) and is not needed.

### Qt
- https://www.qt.io/download-open-source/
- Install Qt 5.15 (64-bit, MSVC 2019: the `msvc2019_64` folder; CI uses 5.15.2) with the
  Qt Online Installer. CMake requires Qt 5.14 or newer and the modules Core, Gui, Network,
  OpenGL, Svg, Xml, Qml, Widgets, PrintSupport, LinguistTools, Multimedia,
  MultimediaWidgets, SerialPort and UiTools.
- The default `QT_PATH` is `C:/Qt/5.15.2/msvc2019_64`. Pass `-DQT_PATH=<folder>` for another
  location.
- Qt 5.15 is what builds and releases use. `-DOT_QT_MAJOR_VERSION=6` is experimental: only
  the `qt6` job of `nightly.yml` builds it, and no release uses it.

#### Customized Qt 5.15.2 with WinTab support
- Qt has supported Windows Ink since 5.12. Unlike the WinTab API used until Qt 5.9, the
  tablet behavior differs and is problematic for the application.
- The customized Qt 5.15.2 has the WinTab feature that Qt introduced officially in 6.0
  cherry-picked into it.
- CI and the releases build with it. Download the MSVC 2019 x64 package from the
  [v5.15.2_wintab release](https://github.com/shun-iwasawa/qt5/releases/tag/v5.15.2_wintab)
  (CI extracts it to `thirdparty\qt\5.15.2_wintab\msvc2019_64`), point `QT_PATH` at its
  `msvc2019_64` folder and configure with `-DWITH_WINTAB=Y`. `WITH_WINTAB` is off by
  default and works with Qt 5 only.

### Boost
- Boost 1.55.0 or newer. CI uses 1.87.0 (the `boost-msvc-14.3` Chocolatey package, which
  installs to `C:\local\boost_1_87_0`).
- Pass `-DBOOST_ROOT=<folder>`, or extract the Boost source archive into `thirdparty/boost`:
  CMake looks there for `boost_1_72_0`, `boost_1_73_0`, `boost_1_74_0`, `boost_1_75_0`,
  `boost_1_85_0`, `boost_1_86_0`, `boost_1_87_0` and `boost_1_89_0`.
- https://www.boost.org/users/history/

### OpenCV
- OpenCV 4.1 or newer. CI uses 4.13.0 (the `opencv` Chocolatey package, which installs to
  `C:\tools\opencv`).
- https://opencv.org/
- Pass `-DOpenCV_DIR=<folder>` (or set the environment variable) to the `build` folder of
  the OpenCV installation, for example `C:/tools/opencv/build`.

## Acquiring the Source Code
- You can also run these commands with the GitHub Desktop client.
- Clone the repository. In the rest of this guide, `$groundzero` is the folder of the clone.

```
git clone https://github.com/OpenAnimationLibrary/groundzero
```

### lib and dll

- In this repository the `.lib` and `.dll` files under `thirdparty` are placeholders: each
  is a short text file reading "Git LFS object not mirrored in groundzero", and
  `git lfs pull` does not replace them. Without the real files the build fails to link.
- Extract the archive the Windows CI uses into the root of the repository (the "Install
  third-party prebuilt libs" step of `.github/workflows/workflow_windows.yml`):
  `https://github.com/andeon/opentoonz-thirdparty-libs/releases/download/prebuilt-libs-v1/thirdparty-libs.zip`
- Alternatively, clone `OpenAnimationLibrary/opentoonz-dev` with Git LFS and copy its
  `thirdparty` `lib` and `dll` files over the placeholders.

### Using CMake to Create a Visual Studio Project
- `toonz/build` is ignored by git (`build*` in `.gitignore`). For another build folder, use
  that folder wherever `toonz/build` appears below.
- On the command line, from `$groundzero`:

```
cd toonz
mkdir build
cd build
cmake ..\sources -G "Visual Studio 18 2026" -A x64 -DQT_PATH="<Qt>\msvc2019_64" -DBOOST_ROOT="<Boost folder>" -DOpenCV_DIR="<OpenCV>\build" -DPython3_EXECUTABLE="<python.exe>"
```

  Add `-DWITH_WINTAB=Y` when `QT_PATH` is the customized Qt. Use the generator name of your
  Visual Studio (`cmake --help` lists them).
- With the CMake GUI: set `Where is the source code` to `$groundzero/toonz/sources` and
  `Where to build the binaries` to `$groundzero/toonz/build`, click Configure, select your
  Visual Studio version and the x64 platform, set the variables above, then click Generate.
- If the error "Specify QT_PATH properly" appears, set `QT_PATH` to the `msvc2019_64`
  folder of your Qt installation and configure again.
- The first configuration copies `tif_config.vc.h`, `tiffconf.vc.h` and
  `pnglibconf.h.prebuilt` to the file names the build uses (in `thirdparty/tiff-4.0.3` and
  `thirdparty/libpng-1.6.21`). No manual renaming is needed.
- Red lines in the CMake GUI output can be ignored. After `CMakeLists.txt` changes, there
  is no need to run CMake again by hand.

### CMake options
Add them to the `cmake` command as `-D<name>=<value>`; defaults are in parentheses.
- `WITH_TRANSLATION` (ON): generate the translation targets and compile the `.qm` catalogs.
- `WITH_WINTAB` (OFF): build with the customized Qt with WinTab support (Qt 5 only).
- `WITH_CANON` (OFF): Canon DSLR support; needs the Canon SDK.
- `WITH_PYTHON` (OFF): the Python scripting (Python Console, Run Python Script); needs
  Python 3 and pybind11 (CMake downloads pybind11 2.13.6 when it finds no pybind11 2.11 or
  newer).
- `WITH_SYSTEM_LZO`, `WITH_SYSTEM_SUPERLU` (OFF): with OFF, the libraries in `thirdparty` are
  used instead of system copies.
- `OT_USE_SYSTEM_OPENEXR` (OFF): use an installed OpenEXR 3.5 or newer instead of the pinned
  build.
- `OT_QT_MAJOR_VERSION` (5): the Qt major version; 6 is experimental.
- `BUILD_TESTS` (OFF): build every regression test (each has its own `BUILD_*_TESTS`
  option, which follows `BUILD_TESTS`).

## Building
- Open `$groundzero/toonz/build/OpenToonz.sln`, select a configuration (CI builds
  `RelWithDebInfo`) and build `ALL_BUILD`.
- From a Developer Command Prompt, the same build is:

```
cd $groundzero\toonz\build
msbuild /p:Configuration=RelWithDebInfo /m ALL_BUILD.vcxproj
```

- The output is in the folder named after the configuration in `$groundzero/toonz/build/`,
  for example `toonz/build/RelWithDebInfo/OpenToonz.exe`.

## Building with Canon DSLR camera support
You need the Canon SDK. This requires applying for the Canon developer program and
downloading the SDK.

- Copy the Header and library folders from the Canon SDK to `$groundzero/thirdparty/canon`.
  - Use the library from the `EDSDK_64` folder.

Configure with `-DWITH_CANON=ON` (or check `WITH_CANON` in the CMake GUI).

To run the program with Canon DSLR camera support, copy the `.dll` files from the Canon SDK
into the folder where the application runs.

## Running the Program
### Setting up the program folder
1. From the repository root, stage the application and its helpers in a new folder.
   The script creates the destination and refuses to overwrite an existing folder.

   ```bat
   python .github\scripts\package_windows.py stage toonz\build\RelWithDebInfo toonz\build\Opentoonz
   ```

   The native test suite runs from the build tree. Leave its executables, test
   fixtures, linker files and debug symbols there. For a build with tests enabled,
   CI puts the deployed runtime and Qt on PATH and runs the selected tests with
   CTest. The application folder is independent of those test programs.

2. Copy these files to the same folder as `OpenToonz.exe` (CI does the same):
   - `$groundzero/thirdparty/glut/3.7.6/lib/glut64.dll`
   - `$groundzero/thirdparty/glew/glew-1.9.0/bin/64bit/glew32.dll`
   - `libiconv-2.dll`, `libintl-8.dll`, `libjson-c-2.dll` and `libmypaint-1-4-0.dll` from
     `$groundzero/thirdparty/libmypaint/dist/64`
   - `opencv_world<version>.dll` from the OpenCV package (for OpenCV 4.13.0:
     `C:\tools\opencv\build\x64\vc16\bin\opencv_world4130.dll`)

   `turbojpeg.dll` is not needed: libjpeg-turbo is linked statically.

3. Open a Command Prompt and run the Qt deployment tool on the copied executable. It copies
   the Qt DLLs and plugins next to it:

```
<Qt>\msvc2019_64\bin\windeployqt.exe <program folder>\OpenToonz.exe --opengl
```

### The stuff folder
Copy the contents of `$groundzero/stuff` to a folder named `portablestuff` next to
`OpenToonz.exe`. The application uses `portablestuff` as its stuff folder when it finds it
there, as in the CI packages, and keeps its settings, library and projects in it.

Without `portablestuff`, the application of a build tree reads the stuff folder from the
registry value `HKEY_LOCAL_MACHINE\SOFTWARE\OpenToonz\OpenToonz\TOONZROOT`.

### Running
Start `OpenToonz.exe` from the program folder.

## Debugging
1. In the Solution Explorer, select the OpenToonz project within the OpenToonz solution.
2. In the Project menu, choose Set as StartUp Project.

## 32-bit helper and QuickTime
CMake still has a 32-bit configuration with a `t32bitsrv` helper that links the QuickTime
SDK (`thirdparty/quicktime`). No CI job builds it, the release packages do not contain it,
and this guide does not cover it.

## Creating Translation Files

See [Contributing and maintaining translations](../toonz/sources/translations/README.md)
for contributor submissions and maintainer integration. Qt Linguist editing and
manual `lrelease` compilation remain supported.

With `WITH_TRANSLATION=ON`, explicitly build a `translate_update_*` project in
Visual Studio to extract source strings. For example, from the repository root:

```sh
cmake --build toonz/build --config Release --target translate_update_toonz
```

Use the configuration and build directory you actually configured. Extraction
updates source catalogs and can affect all registered languages for the module;
review the diff before committing. Application targets compile `.qm`
files after linking, but a translation-only edit may not trigger a relink.
Explicitly release the affected catalogs or confirm their outputs were refreshed.
The shared guide explains output paths and testing in installed/portable builds.
