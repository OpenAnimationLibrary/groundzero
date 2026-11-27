# Setting up the development environment for GNU/Linux

The steps below follow the Linux CI (`.github/workflows/workflow_linux.yml`), which builds on
Ubuntu 22.04 with GCC. Ubuntu 22.04 is the only distribution CI builds on; the package names
for the other distributions below are not checked by CI. The application target and the
executable are named `OpenToonz`: the build produces `toonz/build/bin/OpenToonz`.

## Required software

Building GroundZero from source requires the following dependencies:
- Git
- GCC or Clang
- CMake (3.14 or newer)
- Python 3.10 or newer, Bison 3.8.2 and Flex 2.6.4 (SeExpr is always built; the SeExpr
  build step fails with another Bison or Flex version)
- Qt 5.15 (CMake requires 5.14 or newer) with the modules Core, Gui, Network, OpenGL, Svg,
  Xml, Qml, Widgets, PrintSupport, LinguistTools, Multimedia, MultimediaWidgets, SerialPort
  and UiTools
- Boost (1.55 or newer)
- LibPNG
- SuperLU
- Lzo2
- LZ4
- libusb-1.0
- GLEW, and GLU/GLUT (freeglut)
- zlib
- FreeType
- json-c (a LibMyPaint dependency)
- LibMyPaint (1.3 or newer)
- Jpeg-Turbo (1.4 or newer)
- OpenCV 4.1 or newer (CMake checks the version only on Windows and macOS)

The first CMake configuration needs internet access and `git`. It downloads the pinned
OpenEXR 3.5.0 and Imath 3.2.3 sources (linked statically) and the Partio and SeExpr
sources, clones spdlog, and fetches Qt's `qttranslations` when the Qt installation lacks the
`qtbase_<locale>.qm` catalogs (with `WITH_TRANSLATION=ON`, the default). To use an installed
OpenEXR 3.5 or newer instead, configure with `-DOT_USE_SYSTEM_OPENEXR=ON`.
`OT_SEEXPR_WITH_LLVM` is off by default (it needs LLVM 14) and is not needed.

Qt 5.15 is what builds and releases use. `-DOT_QT_MAJOR_VERSION=6` is experimental: only the
manual `workflow_linux_qt6.yml` and a nightly job in `tests_linux.yml` build it, the build is
not expected to succeed yet, and no release uses it.

### Installing Dependencies on Debian / Ubuntu

```
$ sudo apt-get install build-essential git cmake pkg-config bison flex python3-dev libboost-all-dev qtbase5-dev qt5-qmake libqt5svg5-dev qtdeclarative5-dev qtdeclarative5-dev-tools qttools5-dev qttools5-dev-tools qttranslations5-l10n libqt5opengl5-dev qtmultimedia5-dev libqt5multimedia5-plugins libqt5serialport5-dev qtwayland5 libsuperlu-dev liblz4-dev libusb-1.0-0-dev liblzo2-dev libpng-dev libjpeg-dev libglew-dev freeglut3-dev libfreetype6-dev libjson-c-dev libmypaint-dev libopencv-dev libturbojpeg-dev libomp-dev
```

CI also installs `ninja-build` and `ccache`; they are optional.

Notes:
* On Ubuntu 22.04 `libmypaint-dev` is in the repository; there is no need to build libmypaint
  from source.
* Check `bison --version` and `flex --version`: the SeExpr build step requires exactly 3.8.2
  and 2.6.4.
* For Qt, MyPaint and OpenCV, you can alternatively build and install from source.

### Installing Dependencies on Fedora

```
$ sudo dnf install gcc gcc-c++ automake libtool make git cmake ninja-build bison flex python3-devel boost boost-devel SuperLU SuperLU-devel lz4-devel xz-devel libusb1-devel lzo-devel libjpeg-turbo-devel turbojpeg-devel glew glew-devel freeglut freeglut-devel freetype-devel libpng-devel blas blas-devel json-c-devel opencv-devel libmypaint-devel qt5-qtbase-devel qt5-qtsvg qt5-qtsvg-devel qt5-qtdeclarative qt5-qtdeclarative-devel qt5-qttools qt5-qttools-devel qt5-qttools-static qt5-qtmultimedia qt5-qtmultimedia-devel qt5-qtserialport-devel qt5-qtwayland pkgconf-pkg-config
```

`libmypaint-devel` is included above, so there is no need to build libmypaint
from source on Fedora.


### Installing Dependencies on ArchLinux

```
$ sudo pacman -S base-devel git cmake bison flex python boost boost-libs qt5-base qt5-svg qt5-declarative qt5-tools qt5-multimedia qt5-serialport lz4 libusb lzo libjpeg-turbo glew freeglut freetype2 opencv json-c
$ sudo pacman -S blas cblas
```
`superlu` and `libmypaint` come from your repositories or, if they are not there, from the AUR.

Notes:
* ArchLinux has `blas` split into `blas` and `cblas`.

### Installing Dependencies on openSUSE

```
$ zypper in boost-devel cmake git bison flex python3-devel freeglut-devel freetype2-devel gcc-c++ glew-devel libQt5OpenGL-devel libjpeg-devel liblz4-devel libpng16-compat-devel libqt5-linguist-devel libqt5-qtbase-devel libqt5-qtmultimedia-devel libqt5-qtdeclarative-devel libqt5-qtserialport-devel libqt5-qtsvg-devel libtiff-devel libusb-devel lzo-devel openblas-devel opencv-devel pkgconfig sed superlu-devel zlib-devel json-c-devel libqt5-qtmultimedia
```

For newest versions of OS you may install libmypaint from repository and don't need to build it from source:

```
$ zypper install libmypaint-devel
```

## Build libmypaint dependency

If your linux distributions does not have libmypaint package, then build it from the source:

```
$ git clone https://github.com/mypaint/libmypaint.git -b v1.3.0
$ cd libmypaint
$ ./autogen.sh
$ ./configure
$ make
$ sudo make install
$ sudo ldconfig
$ cd ..
```

## Build instructions

### Cloning the GIT Tree

```
$ git clone https://github.com/OpenAnimationLibrary/groundzero
```

### Building LibTIFF

The build uses the modified libtiff 4.0.3 in `thirdparty`, not the system libtiff. CMake finds
it at `thirdparty/tiff-4.0.3/libtiff/.libs/libtiff.a` after this build:

```
$ cd groundzero/thirdparty/tiff-4.0.3
$ CFLAGS='-fPIC' CXXFLAGS='-fPIC' ./configure --disable-jbig
$ make -j$(nproc)
$ cd ../../
```

### Building GroundZero

```
$ cd toonz
$ mkdir build
$ cd build
$ cmake ../sources
$ make -j$(nproc)
```

CI configures with `-G Ninja` and builds with `ninja`. The build takes a lot of time, be
patient.

CMake may not pick up all the required dependencies. If SuperLU is not found,
point CMake at it explicitly:
```
$ cmake ../sources/ -DSUPERLU_INCLUDE_DIR=/usr/include/SuperLU
```
On current Fedora this is not needed; SuperLU is detected automatically.

### CMake options
Add them to the `cmake` command as `-D<name>=<value>`; defaults are in parentheses.
- `WITH_TRANSLATION` (ON): generate the translation targets and compile the `.qm` catalogs.
- `WITH_PYTHON` (OFF): the Python scripting (Python Console, Run Python Script); needs
  Python 3 and pybind11 (CMake downloads pybind11 2.13.6 when it finds no pybind11 2.11 or
  newer).
- `WITH_SYSTEM_LZO`, `WITH_SYSTEM_SUPERLU` (ON on Linux and BSD): use the system libraries
  instead of the copies in `thirdparty`.
- `OT_USE_SYSTEM_OPENEXR` (OFF): use an installed OpenEXR 3.5 or newer instead of the pinned
  build.
- `OT_QT_MAJOR_VERSION` (5): the Qt major version; 6 is experimental.
- `BUILD_TESTS` (OFF): build every regression test (each has its own `BUILD_*_TESTS`
  option, which follows `BUILD_TESTS`).

### Troubleshooting Build Errors

If something doesn't compile or link, please run `make` this way to help spot the problem:
```
$ LANG=C make VERBOSE=1
```

#### Debug Build
If you need to debug the application, you should be able to use `cmake -DCMAKE_BUILD_TYPE=Debug`.

### The stuff folder

The `~/.config/OpenToonz/` directory contains your settings, work and other files. The
application keeps its stuff folder (profiles, layouts, library and projects) in
`~/.config/OpenToonz/stuff`.

- After `sudo make install` (below), the application creates `~/.config/OpenToonz/stuff` itself
  on its first start, from the `stuff` folder it installed under `share/opentoonz`.
- To run from the build tree, there is no installed copy to start from. Either create the
  stuff folder by hand:

```
$ mkdir -p $HOME/.config/OpenToonz
$ cp -r groundzero/stuff $HOME/.config/OpenToonz/
```

  or copy `stuff` to a folder named `portablestuff` next to the executable, which the
  application then uses instead:

```
$ cp -r groundzero/stuff groundzero/toonz/build/bin/portablestuff
```

### Running GroundZero

You can now run the application from the build directory:

```
$ cd groundzero/toonz/build
$ ./bin/OpenToonz
```

### Performing a System Installation

The steps above show how to run the application from the build directory,
however you may wish to install it onto your system.

The build installs to `/opt/opentoonz` by default. To do this run:

```
$ sudo make install
```

Then you can launch it by running `/opt/opentoonz/bin/OpenToonz` (or the lowercase link
`/opt/opentoonz/bin/opentoonz`).

You can change the installation path by modifying the `CMAKE_INSTALL_PREFIX` CMake variable.

----

# Packaging

The CI builds a portable AppImage in the "Create Artifact" step of
`.github/workflows/workflow_linux.yml`; it is the reference for packaging:

1. `ninja install` into `/opt/opentoonz`, then copy that tree to `appdir/usr` and the
   `.desktop` file and icons to `appdir`.
2. Run `linuxdeploy` with its Qt plugin and `--output appimage`, with a custom `AppRun` that
   runs `usr/bin/OpenToonz`, and the helper programs (`lzocompress`, `lzodecompress`,
   `tcleanup`, `tcomposer`, `tconverter`, `tfarmcontroller`, `tfarmserver`) as extra
   executables.
3. The artifact `Opentoonz-Linux-gcc-<sha>.tar.gz` unpacks to a folder with
   `OpenToonz.AppImage` and a `portablestuff` folder (a copy of `stuff`) beside it. Running
   an AppImage needs `libfuse2`.

## Translation workflow

See [Contributing and maintaining translations](../toonz/sources/translations/README.md)
for editing/submitting `.ts` files, explicit extraction targets, manual `lrelease`,
and package/runtime paths. Translation-only edits may not refresh catalogs through
an otherwise no-op application build; confirm the affected `.qm` was regenerated.
