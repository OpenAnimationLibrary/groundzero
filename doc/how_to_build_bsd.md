# Setting up the development environment for BSD operating systems such as NetBSD, FreeBSD, Dragonfly BSD, or OpenBSD

No CI job builds on BSD, and the package names below are not checked. CMake has a BSD
configuration (`BUILD_TARGET_BSD`).

## Required software

Building GroundZero from source requires the following dependencies:
- Git
- GCC or Clang
- CMake (3.14 or newer)
- Python 3.10 or newer, Bison 3.8.2 and Flex 2.6.4 (SeExpr is always built; the SeExpr
  build step fails with another Bison or Flex version)
- Qt 5.15 (CMake requires 5.14 or newer; the modules are listed in the Linux guide)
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
- OpenCV 4.1 or newer

The first CMake configuration needs internet access and `git`. It downloads the pinned
OpenEXR 3.5.0 and Imath 3.2.3 sources (linked statically) and the Partio and SeExpr
sources, clones spdlog, and fetches Qt's `qttranslations` when the Qt installation lacks the
`qtbase_<locale>.qm` catalogs (with `WITH_TRANSLATION=ON`, the default). To use an installed
OpenEXR 3.5 or newer instead, configure with `-DOT_USE_SYSTEM_OPENEXR=ON`.

Qt 5.15 is what builds and releases use. `-DOT_QT_MAJOR_VERSION=6` is experimental and not
expected to build the application yet.

## OpenBSD example
```
# pkg_add git cmake pkgconf bison flex python3 boost qt5 lz4 usb lzo2 png jpeg glew freeglut freetype json-c mypaint opencv
```
For programs such as SuperLU or Jpeg-Turbo, you might need to compile from source.

Notes:
* It's possible we also need `libgsl2` (Called gsl in BSD systems or maybe `libopenblas-dev` (called just blas in BSD.))
* We may also need `libegl1-mesa-dev libgles2-mesa-dev libglib2.0-dev liblzma-dev` Install the BSD equivilency to those GNU/Linux packages. They might not be available as precompiled packages, so compiling from source might be required.
* If your BSD operating system doesn't have the up to date packages such as gsl, you may install them by compiling from source.
* SeExpr needs exactly Bison 3.8.2 and Flex 2.6.4. Check `bison --version` and
  `flex --version`.

Continue the instructions as stated in [the linux guide](how_to_build_linux.md) to finish the
compilation, except the "Building LibTIFF" step: on BSD, CMake does not compile the TIFF and
`tzp` level readers and writers of the image module and does not look for the modified
libtiff in `thirdparty`, so those formats are not available in a BSD build.

## Translation workflow

See [Contributing and maintaining translations](../toonz/sources/translations/README.md)
for editing/submitting `.ts` files, explicit extraction targets, manual `lrelease`,
and package/runtime paths. Translation-only edits may not refresh catalogs through
an otherwise no-op application build; confirm the affected `.qm` was regenerated.
