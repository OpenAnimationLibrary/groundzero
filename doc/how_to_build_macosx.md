# Setting Up the Development Environment on macOS

The steps below follow the macOS CI (`.github/workflows/workflow_macos.yml`, an Intel
x86_64 build with Ninja) and the release workflow (`.github/workflows/workflow_release.yml`,
an Apple silicon arm64 build). The application target and the bundle are named `OpenToonz`:
the build produces `toonz/build/toonz/OpenToonz.app`.

## Necessary Software

- git
- Homebrew
- Xcode (or at least the command line tools)
- cmake (3.14 or later)
- Qt 5.15 (CMake requires 5.14 or later; CI uses 5.15 from Homebrew's `qt@5`)
- boost (1.55.0 or later)
- OpenCV 4.1 or later (CI uses Homebrew's `opencv@4`)
- Python 3.10 or later, Bison 3.8.2 and Flex 2.6.4 (SeExpr is always built)

Qt 5.15 is what builds and releases use. `-DOT_QT_MAJOR_VERSION=6` is experimental: only the
manual `workflow_linux_qt6.yml` and a nightly job in `tests_linux.yml` build it, and no
release uses it.

## Building on macOS

### Download and install Xcode from Apple

When downloading Xcode, you should use the appropriate version for your OS version.  You can refer to the Version Comparison Table on https://en.wikipedia.org/wiki/Xcode to find out which version you should use.

Apple Store usually provides for the most recent macOS version.  For older versions, you will need to go to the Apple Developer site.

After installing the application, you will need to start it in order to complete the installation.

### Install Homebrew from https://brew.sh

Check the site for the current installation command.

### Install required software using brew

In a Terminal window, execute the following statement:
```sh
brew install bison flex pkg-config cmake glew lz4 libjpeg libpng lzo boost libusb libmypaint jpeg-turbo opencv@4 qt@5 ninja ccache ffmpeg
```

`ninja` and `ccache` speed up the build and are optional; CI installs `ffmpeg` for the FFmpeg
export tests (`BUILD_FFMPEG_TESTS`). Git LFS is not needed on macOS.

The system Bison on macOS is version 2.3, which is too old. Put the Homebrew copies of Bison
and Flex first on `PATH` in the shell where you run CMake:
```sh
export PATH="$(brew --prefix bison)/bin:$(brew --prefix flex)/bin:$PATH"
```

CMake needs Python 3.10 or later for SeExpr. CI passes `-DPython3_EXECUTABLE=<path to
python3>`.

The first CMake configuration needs internet access and `git`. It downloads the pinned OpenEXR
3.5.0 and Imath 3.2.3 sources (linked statically), the Partio and SeExpr sources, and
spdlog, and it fetches Qt's `qttranslations` when the Qt installation lacks the
`qtbase_<locale>.qm` catalogs (with `WITH_TRANSLATION=ON`). Configure with
`-DOT_USE_SYSTEM_OPENEXR=ON` only when an installed OpenEXR 3.5 or newer should be used
instead.

If you cannot use Homebrew's `qt@5`, download the online installer from https://www.qt.io/download and install the `macOS` Qt 5.15.

### Remove incompatible symbolic directory
Check to see if this symbolic glew directory exists. If so, remove it:
```sh
ls -l /usr/local/lib/cmake/glew
rm /usr/local/lib/cmake/glew
```

### Set up the repository

These steps put the repository under `~/Documents`.
```sh
cd ~/Documents   #or where you want to store the repository#
git clone https://github.com/OpenAnimationLibrary/groundzero
cd groundzero
```

If you downloaded boost from https://boost.org instead of using Homebrew, extract it under
`thirdparty/boost`. CMake looks there for the folders `boost_1_72_0`, `boost_1_73_0`,
`boost_1_74_0`, `boost_1_75_0`, `boost_1_85_0`, `boost_1_86_0`, `boost_1_87_0` and
`boost_1_89_0`.

### Build libtiff (Intel)

The application links the modified libtiff 4.0.3 in `thirdparty`, which CMake finds at
`thirdparty/tiff-4.0.3/libtiff/.libs/libtiff.a` after this build:
```sh
cd thirdparty/tiff-4.0.3
CFLAGS='-fPIC' CXXFLAGS='-fPIC' ./configure --disable-lzma
make -j "$(sysctl -n hw.ncpu)"
cd ../..
```

The SuperLU library in `thirdparty/superlu` (`libsuperlu_4.1.a`) is built for i386 and
x86_64, so an Intel Mac needs nothing more. On Apple silicon, follow
[Apple silicon (arm64)](#apple-silicon-arm64) instead of this step.

### Configure environment and Build (Intel)

These are the steps for an Intel (x86_64) build, as in the PR CI. On Apple silicon, use the
commands under [Apple silicon (arm64)](#apple-silicon-arm64) instead.

1. Create the build directory with the following:
```sh
cd toonz
mkdir build
cd build
```
2. Include the libjpeg-turbo path in `PKG_CONFIG_PATH`:

```sh
export PKG_CONFIG_PATH="$(brew --prefix jpeg-turbo)/lib/pkgconfig:$PKG_CONFIG_PATH"
```

3. Set up the build environment and build from the command line:
```sh
cmake ../sources -G Ninja \
  -DQT_PATH="$(brew --prefix qt@5)/lib" \
  -DQt5_DIR="$(brew --prefix qt@5)/lib/cmake/Qt5" \
  -DCMAKE_PREFIX_PATH="$(brew --prefix qt@5)/lib/cmake/Qt5" \
  -DOpenCV_DIR="$(brew --prefix opencv@4)/lib/cmake/opencv4" \
  -DPython3_EXECUTABLE="$(command -v python3)"
ninja
```
- Without `-G Ninja`, CMake generates Makefiles; build them with `make`.
- If you installed Qt with the Qt installer instead of Homebrew, use a `QT_PATH` such as `~/Qt/5.15.2/clang_64/lib` and the matching `Qt5_DIR`.

To build using Xcode, do the following:
```sh
sudo xcode-select -s /Applications/Xcode.app/Contents/Developer
cmake -G Xcode ../sources -B. -DQT_PATH="$(brew --prefix qt@5)/lib" -DOpenCV_DIR="$(brew --prefix opencv@4)/lib/cmake/opencv4" -DPython3_EXECUTABLE="$(command -v python3)" -DWITH_TRANSLATION=OFF
```
- Xcode builds are not covered by CI. They need `-DWITH_TRANSLATION=OFF` to avoid an error
  with Xcode 12 and later, which does not allow the same source in several targets.
  Translation-enabled Xcode builds are not supported.
- Open the Xcode app and open the project `toonz/build/OpenToonz.xcodeproj`.
- Change `ALL_BUILD` to `OpenToonz`
- Start build with: Product -> Build

    - NOTE about rebuilding in Xcode: the initial build succeeds. Later builds succeed too,
      but report `install_name_tool` errors that say adding an `-add_rpath` would duplicate
      a path the file already has as `LC_RPATH`, followed by "Command /bin/sh emitted
      errors but did not return a nonzero exit code". Those can be ignored.

Side note: If you want the option to build by command line and Xcode, create a separate build directory for each.

### CMake options
Add them to the `cmake` command as `-D<name>=<value>`; defaults are in parentheses.
- `WITH_TRANSLATION` (ON): generate the translation targets and compile the `.qm` catalogs.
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

### Apple silicon (arm64)

`thirdparty/superlu/libsuperlu_4.1.a` has no arm64 code, so for an arm64 application the
release workflow builds libtiff 4.0.3 and SuperLU 4.1 for arm64 from the sources in
`thirdparty` and passes them to CMake. The compiler flags only quieten diagnostics of these
old C sources. From the root of the clone:
```sh
root="$PWD"
deps="$HOME/groundzero-arm64-deps"   # any folder outside the repository
flags=(-arch arm64 -fPIC -w -Wno-implicit-function-declaration -Wno-int-conversion
  -Wno-incompatible-function-pointer-types)

cd thirdparty/tiff-4.0.3
CFLAGS="${flags[*]}" CXXFLAGS="${flags[*]}" ./configure --disable-lzma \
  --build=aarch64-apple-darwin
make -j "$(sysctl -n hw.ncpu)"

cd ../superlu/SuperLU_4.1
mkdir -p "$deps/objects" "$deps/superlu/include/superlu" "$deps/superlu/lib"
for source in SRC/*.c; do
  clang "${flags[@]}" -std=gnu89 -O2 -DAdd_ -DUSE_VENDOR_BLAS -DPRNTlevel=0 -ISRC \
    -c "$source" -o "$deps/objects/$(basename "$source" .c).o"
done
ar cr "$deps/superlu/lib/libsuperlu_4.1.a" "$deps"/objects/*.o
ranlib "$deps/superlu/lib/libsuperlu_4.1.a"
cp SRC/*.h "$deps/superlu/include/superlu/"
```
Then configure with the arm64 architecture and the two libraries (the `/superlu` part of the
include path is added by CMake):
```sh
cd "$root/toonz" && mkdir -p build && cd build
cmake ../sources -G Ninja \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_POLICY_DEFAULT_CMP0144=NEW \
  -DCMAKE_POLICY_DEFAULT_CMP0169=OLD \
  -DQT_PATH="$(brew --prefix qt@5)/lib" \
  -DQt5_DIR="$(brew --prefix qt@5)/lib/cmake/Qt5" \
  -DCMAKE_PREFIX_PATH="$(brew --prefix qt@5)/lib/cmake/Qt5" \
  -DOpenCV_DIR="$(brew --prefix opencv@4)/lib/cmake/opencv4" \
  -DTIFF_INCLUDE_DIR="$root/thirdparty/tiff-4.0.3/libtiff" \
  -DTIFF_LIBRARY="$root/thirdparty/tiff-4.0.3/libtiff/.libs/libtiff.a" \
  -DSUPERLU_INCLUDE_DIR="$deps/superlu/include" \
  -DSUPERLU_LIBRARY="$deps/superlu/lib/libsuperlu_4.1.a" \
  -DPython3_EXECUTABLE="$(command -v python3)"
ninja
```
Run the `export` lines for `PATH` and `PKG_CONFIG_PATH` above first. `lipo -archs` on the two
`.a` files shows `arm64` when they are built correctly. The release workflow checks this and
builds without the test targets.

### Create the stuff Directory

The application needs a stuff folder. The simplest way is the one CI uses: copy `stuff` into a
`portablestuff` folder inside the application bundle (for an Xcode build, the bundle is in the
`Debug` folder, see below).
```sh
cd ~/Documents/groundzero
cp -pr stuff toonz/build/toonz/OpenToonz.app/portablestuff
```

Without `portablestuff`, the build reads the stuff folder named in
`OpenToonz.app/Contents/Resources/SystemVar.ini`, which the build copies from
`toonz/install/SystemVar.ini`. Its default is `/Applications/OpenToonz/OpenToonz_stuff`:
```sh
cd ~/Documents/groundzero
sudo mkdir /Applications/OpenToonz
sudo cp -r stuff /Applications/OpenToonz/OpenToonz_stuff
sudo chmod -R 777 /Applications/OpenToonz
```

### Running the build

- If built using the command line, run the following:
```sh
open ~/Documents/groundzero/toonz/build/toonz/OpenToonz.app
```

- If built using Xcode, do the following:

    - Open Scheme editor for OpenToonz: Product -> Scheme -> Edit Scheme
    - Uncheck: Run -> Options -> Document Versions
    - Run in Debug mode: Product -> Run

    - To open with command line or from Finder window, the application is found in `~/Documents/groundzero/toonz/build/toonz/Debug/OpenToonz.app`

## Translation workflow

See [Contributing and maintaining translations](../toonz/sources/translations/README.md)
for contributor and maintainer workflows. Xcode builds use `-DWITH_TRANSLATION=OFF` (see
above), which disables this build's translation generation; do not assume bundled catalogs
were updated. Qt Linguist and manual `lrelease` remain available for catalog testing.
